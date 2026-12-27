#include "internal.h"
#include <stdarg.h>
#include <stdio.h>

enum { MACRO_DEPTH = 64, IF_DEPTH = 64, PARAMS_MAX = 64 };

typedef struct Macro {
    Str name;
    Toks body;
    Str params[PARAMS_MAX];
    int nparams;
    bool busy, fixed;
} Macro;

typedef struct Pre {
    Compiler* c;
    Toks in;
    size_t at;
    size_t made;
    bool started;

    struct {
        bool on, taken, last;
    } ifs[IF_DEPTH];

    int nifs, depth;
} Pre;

/**
 * Append a message about a line to the log.
 * @param c (Compiler*)
 * @param kind (const char*)
 * @param line (i32)
 * @param near (Str)
 * @param fmt (const char*)
 * @param ap (va_list)
 * @return (void)
 */
static void say(Compiler* c, const char* kind, i32 line, Str near, const char* fmt, va_list ap) {
    char text[512];
    vsnprintf(text, sizeof text, fmt, ap);
    buf_printf(c->log, "%s: 0:%d: '" STR_FMT "' : %s\n", kind, line, STR_ARG(str_cut(near, 100)),
               text);
}

/**
 * Report an error and give the compilation up.
 * @param c (Compiler*)
 * @param line (i32)
 * @param near (Str)
 * @param fmt (const char*)
 * @return (void)
 */
_Noreturn void glsl_fail(Compiler* c, i32 line, Str near, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    say(c, "ERROR", line, near, fmt, ap);
    va_end(ap);
    longjmp(c->out, 1);
}

/**
 * Report something that is not an error.
 * @param c (Compiler*)
 * @param line (i32)
 * @param near (Str)
 * @param text (const char*)
 * @return (void)
 */
void glsl_warn(Compiler* c, i32 line, Str near, const char* text) {
    if (c->log->n < 4096)
        buf_printf(c->log, "WARNING: 0:%d: '" STR_FMT "' : %s\n", line, STR_ARG(str_cut(near, 100)),
                   text);
}

/**
 * Tell whether a character may be part of a name.
 * @param ch (int)
 * @return (bool)
 */
static bool word_char(int ch) { return ch_alpha(ch) || ch_digit(ch) || ch == '_'; }

/**
 * Return the end of digits.
 * @param p (const char*)
 * @param end (const char*)
 * @return (const char*)
 */
static const char* digits(const char* p, const char* end) {
    while (p < end && ch_digit(*p))
        p++;
    return p;
}

/**
 * Return the end of a decimal number, which may turn out to be a float or nothing right.
 * @param p (const char*)
 * @param end (const char*)
 * @param kind (u8*)
 * @return (const char*)
 */
static const char* scan_decimal(const char* p, const char* end, u8* kind) {
    p = digits(p, end);
    if (p < end && *p == '.') {
        *kind = TK_FLOAT;
        p     = digits(p + 1, end);
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        p++;
        if (p < end && (*p == '+' || *p == '-'))
            p++;
        *kind = p < end && ch_digit(*p) ? TK_FLOAT : TK_BAD;
        p     = digits(p, end);
    }
    if (p < end && (*p == 'f' || *p == 'F') && *kind == TK_FLOAT)
        p++;
    return p;
}

/**
 * Return the end of the number that begins at p, and its kind.
 * @param p (const char*)
 * @param end (const char*)
 * @param kind (u8*)
 * @return (const char*)
 */
static const char* scan_number(const char* p, const char* end, u8* kind) {
    *kind = TK_INT;
    if (end - p > 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        for (p += 2; p < end && ch_hex(*p) >= 0;)
            p++;
    } else {
        p = scan_decimal(p, end, kind);
    }
    if (p < end && (*p == 'u' || *p == 'U') && *kind == TK_INT) {
        *kind = TK_UINT;
        p++;
    }
    if (p < end && word_char(*p)) {
        *kind = TK_BAD;
        while (p < end && word_char(*p))
            p++;
    }
    return p;
}

/**
 * Return the length of the longest operator at p.
 * @param p (const char*)
 * @param end (const char*)
 * @return (size_t)
 */
static size_t scan_punct(const char* p, const char* end) {
    static const char* const ops[] = {
        "<<=", ">>=", "++", "--", "<=", ">=", "==", "!=", "&&", "||", "^^",
        "+=",  "-=",  "*=", "/=", "%=", "<<", ">>", "&=", "|=", "^="};
    for (size_t i = 0; i < ARRAY_LEN(ops); i++) {
        const size_t n = strlen(ops[i]);
        if ((size_t)(end - p) >= n && !memcmp(p, ops[i], n))
            return n;
    }
    return 1;
}

/**
 * Return the end of a comment that goes to the end of its line.
 * @param p (const char*)
 * @param end (const char*)
 * @param line (i32*)
 * @return (const char*)
 */
static const char* skip_line(const char* p, const char* end, i32* line) {
    while (p < end && *p != '\n' && *p != '\r')
        p += *p == '\\' && p + 1 < end && p[1] == '\n' ? (++*line, 2) : 1;
    return p;
}

/**
 * Return the end of a comment that has one of its own.
 * @param c (Compiler*)
 * @param p (const char*)
 * @param end (const char*)
 * @param line (i32*)
 * @return (const char*)
 */
static const char* skip_comment(Compiler* c, const char* p, const char* end, i32* line) {
    const i32 from = *line;
    for (p += 2; p + 1 < end && !(p[0] == '*' && p[1] == '/'); p++)
        *line += *p == '\n';
    if (p + 1 >= end)
        glsl_fail(c, from, S("/*"), "comment without an end");
    return p + 2;
}

/**
 * Skip white space and comments. Sets whether there was a line end and white space.
 * @param c (Compiler*)
 * @param p (const char*)
 * @param end (const char*)
 * @param line (i32*)
 * @param first (bool*)
 * @param gap (bool*)
 * @return (const char*)
 */
static const char* skip_space(Compiler* c, const char* p, const char* end, i32* line, bool* first,
                              bool* gap) {
    while (p < end) {
        if (*p == '\n' || *p == '\r') {
            p += *p == '\r' && p + 1 < end && p[1] == '\n' ? 2 : 1;
            ++*line;
            *first = true;
        } else if (*p == '\\' && p + 1 < end && (p[1] == '\n' || p[1] == '\r')) {
            p += p[1] == '\r' && p + 2 < end && p[2] == '\n' ? 3 : 2;
            ++*line;
        } else if (ch_ws(*p) || *p == '\v') {
            p++;
        } else if (*p == '/' && p + 1 < end && p[1] == '/') {
            p = skip_line(p, end, line);
        } else if (*p == '/' && p + 1 < end && p[1] == '*') {
            p = skip_comment(c, p, end, line);
        } else {
            break;
        }
        *gap = true;
    }
    return p;
}

/**
 * Append a token to a list in the arena, which an error can leave behind.
 * @param pre (Pre*)
 * @param out (Toks*)
 * @param t (Tok)
 * @return (void)
 */
static void put(Pre* pre, Toks* out, Tok t) {
    if (++pre->made > TOKENS_MAX)
        glsl_fail(pre->c, t.line, t.s, "the shader is too long once its macros are expanded");
    if (out->n == out->cap) {
        const size_t cap = out->cap ? out->cap * 2 : 8;
        Tok* p           = arena_array(pre->c->mem, Tok, cap);
        if (out->n)
            memcpy(p, out->p, out->n * sizeof *p);
        out->p   = p;
        out->cap = cap;
    }
    out->p[out->n++] = t;
}

/**
 * Cut the source into tokens.
 * @param pre (Pre*)
 * @param src (Str)
 * @return (void)
 */
static void tokenize(Pre* pre, Str src) {
    const char *p = src.p, *end = src.p + src.n;
    i32 line   = 1;
    bool first = true, gap = false;
    for (;;) {
        p = skip_space(pre->c, p, end, &line, &first, &gap);
        if (p >= end)
            break;
        const char* from = p;
        u8 kind          = TK_PUNCT;
        if (ch_digit(*p) || (*p == '.' && p + 1 < end && ch_digit(p[1]))) {
            p = scan_number(p, end, &kind);
        } else if (word_char(*p)) {
            kind = TK_WORD;
            while (p < end && word_char(*p))
                p++;
        } else if (strchr("(){}[].,;:?+-*/%<>=!&|^~#", *p)) {
            p += scan_punct(p, end);
        } else {
            kind = TK_BAD;
            p++;
        }
        put(pre, &pre->in,
            (Tok){.s     = str_n(from, (size_t)(p - from)),
                  .line  = line,
                  .kind  = kind,
                  .first = first,
                  .gap   = gap});
        first = gap = false;
    }
    put(pre, &pre->in, (Tok){.s = S("end of file"), .line = line, .kind = TK_END, .first = true});
}

/**
 * Tell whether a token has exactly this text.
 * @param t (const Tok*)
 * @param s (const char*)
 * @return (bool)
 */
static bool is(const Tok* t, const char* s) { return str_eq(t->s, str_c(s)); }

/**
 * Return the macro of a name, or NULL.
 * @param pre (const Pre*)
 * @param t (const Tok*)
 * @return (Macro*)
 */
static Macro* macro_of(const Pre* pre, const Tok* t) {
    return t->kind == TK_WORD ? map_get(&pre->c->macros, t->s) : NULL;
}

static void expand(Pre* pre, const Tok* t, size_t n, Toks* out);

/**
 * Find the arguments of a call: args[i] to args[i+1]-1 are the tokens of the i-th. Returns the
 * place after ')', or 0 when that is missing.
 * @param t (const Tok*)
 * @param n (size_t)
 * @param at (size_t)
 * @param args (size_t*)
 * @param count (int*)
 * @return (size_t)
 */
static size_t find_args(const Tok* t, size_t n, size_t at, size_t* args, int* count) {
    int depth = 0;
    *count    = 0;
    args[0]   = at + 1;
    for (size_t i = at; i < n && t[i].kind != TK_END; i++) {
        if (is(&t[i], "("))
            depth++;
        else if (is(&t[i], ")") && --depth == 0) {
            args[++*count] = i + 1;
            return i + 1;
        } else if (depth == 1 && is(&t[i], ",")) {
            if (*count >= PARAMS_MAX - 1)
                return 0;
            args[++*count] = i + 1;
        }
    }
    return 0;
}

/**
 * Expand the call of a macro with parameters at t[at], the '('. Returns the place after it.
 * @param pre (Pre*)
 * @param m (Macro*)
 * @param t (const Tok*)
 * @param n (size_t)
 * @param at (size_t)
 * @param out (Toks*)
 * @return (size_t)
 */
static size_t expand_call(Pre* pre, Macro* m, const Tok* t, size_t n, size_t at, Toks* out) {
    size_t args[PARAMS_MAX + 1];
    int count;
    const i32 line = t[at].line;
    size_t end     = find_args(t, n, at, args, &count);
    if (end && count == 1 && args[1] - 1 == args[0] && m->nparams == 0)
        count = 0;
    if (!end || count != m->nparams)
        glsl_fail(pre->c, line, m->name, "wrong number of arguments for a macro");
    Toks body = {0};
    Toks done[PARAMS_MAX];
    for (int i = 0; i < count; i++) {
        done[i] = (Toks){0};
        expand(pre, t + args[i], args[i + 1] - 1 - args[i], &done[i]);
    }
    for (size_t i = 0; i < m->body.n; i++) {
        int hit = -1;
        for (int k = 0; k < count && m->body.p[i].kind == TK_WORD; k++)
            if (str_eq(m->params[k], m->body.p[i].s))
                hit = k;
        if (hit < 0)
            put(pre, &body, m->body.p[i]);
        for (size_t k = 0; hit >= 0 && k < done[hit].n; k++)
            put(pre, &body, done[hit].p[k]);
    }
    for (size_t i = 0; i < body.n; i++)
        body.p[i].line = line;
    m->busy = true;
    expand(pre, body.p, body.n, out);
    m->busy = false;
    return end;
}

/**
 * Append tokens with their macros replaced.
 * @param pre (Pre*)
 * @param t (const Tok*)
 * @param n (size_t)
 * @param out (Toks*)
 * @return (void)
 */
static void expand(Pre* pre, const Tok* t, size_t n, Toks* out) {
    if (++pre->depth > MACRO_DEPTH)
        glsl_fail(pre->c, n ? t[0].line : 0, S("#define"), "macros are nested too deeply");
    for (size_t i = 0; i < n;) {
        Tok one        = t[i];
        Macro* m       = macro_of(pre, &one);
        const bool own = m && !m->busy && !one.plain;
        if (one.kind == TK_WORD && str_eq(one.s, S("__LINE__"))) {
            one.s    = arena_printf(pre->c->mem, "%d", one.line);
            one.kind = TK_INT;
        }
        if (own && m->nparams >= 0 && i + 1 < n && is(&t[i + 1], "(")) {
            i = expand_call(pre, m, t, n, i + 1, out);
            continue;
        }
        if (own && m->nparams < 0) {
            Toks body = {0};
            for (size_t k = 0; k < m->body.n; k++) {
                put(pre, &body, m->body.p[k]);
                vec_last(&body).line = one.line;
            }
            m->busy = true;

            const bool calls = body.n && i + 1 < n && is(&t[i + 1], "(") &&
                               macro_of(pre, &vec_last(&body)) &&
                               macro_of(pre, &vec_last(&body))->nparams >= 0;
            if (calls) {
                int depth = 0;
                do {
                    i++;
                    depth += is(&t[i], "(") - is(&t[i], ")");
                    put(pre, &body, t[i]);
                } while (depth && i + 1 < n);
            }
            expand(pre, body.p, body.n, out);
            m->busy = false;
            i++;
            continue;
        }
        one.plain |= m && m->busy;
        put(pre, out, one);
        i++;
    }
    pre->depth--;
}

/**
 * Read the parameters of a macro, whose '(' is the second token; returns what comes after them.
 * @param pre (Pre*)
 * @param m (Macro*)
 * @param t (const Tok*)
 * @param n (size_t)
 * @return (size_t)
 */
static size_t macro_params(Pre* pre, Macro* m, const Tok* t, size_t n) {
    size_t i   = 2;
    m->nparams = 0;
    for (; i < n && !is(&t[i], ")"); i++) {
        if (m->nparams && !is(&t[i++], ","))
            break;
        if (i >= n || t[i].kind != TK_WORD || m->nparams >= PARAMS_MAX - 1)
            glsl_fail(pre->c, t->line, t->s, "bad parameters of a macro");
        m->params[m->nparams++] = t[i].s;
    }
    if (i >= n)
        glsl_fail(pre->c, t->line, t->s, "bad parameters of a macro");
    return i + 1;
}

/**
 * Read #define.
 * @param pre (Pre*)
 * @param t (const Tok*)
 * @param n (size_t)
 * @return (void)
 */
static void define(Pre* pre, const Tok* t, size_t n) {
    const Tok* name = &t[0];
    if (!n || name->kind != TK_WORD)
        glsl_fail(pre->c, t[0].line, S("#define"), "a name is missing");
    for (size_t i = 0; i < n; i++)
        if (t[i].kind == TK_WORD && t[i].s.n > (pre->c->s->caps.webgl2 ? 1024u : 256u))
            glsl_fail(pre->c, t[i].line, str_cut(t[i].s, 30), "the name is too long");
    Macro* old = map_get(&pre->c->macros, name->s);
    if (str_starts(name->s, S("GL_")) || str_eq(name->s, S("defined")) || (old && old->fixed))
        glsl_fail(pre->c, name->line, name->s, "this name is reserved");
    Macro* m = arena_new(pre->c->mem, Macro);
    *m       = (Macro){.name = name->s, .nparams = -1};
    size_t i = 1;
    if (i < n && is(&t[i], "(") && !t[i].gap)
        i = macro_params(pre, m, t, n);
    bool same = old && old->nparams == m->nparams && old->body.n == n - i;
    for (size_t k = i; k < n; k++)
        same = same && str_eq(old->body.p[k - i].s, t[k].s);
    if (old && !same)
        glsl_fail(pre->c, name->line, name->s, "macro redefined");
    m->body.p = arena_array(pre->c->mem, Tok, n - i + 1);
    m->body.n = n - i;
    memcpy(m->body.p, t + i, (n - i) * sizeof *t);
    map_set(&pre->c->macros, name->s, m);
}

typedef struct Calc {
    Pre* pre;
    const Tok* t;
    size_t n, at;
    int depth;
} Calc;

static i64 calc(Calc* k, int level, bool skip);

/**
 * Read a number, a name, an operator before a value or something in parentheses.
 * @param k (Calc*)
 * @param skip (bool)
 * @return (i64)
 */
static i64 calc_unary(Calc* k, bool skip) {
    if (k->at >= k->n || ++k->depth > DEPTH_MAX)
        glsl_fail(k->pre->c, k->t[0].line, S("#if"), "bad expression");
    const Tok* t = &k->t[k->at++];
    i64 v        = 0;
    if (t->kind == TK_INT) {
        char z[32];
        snprintf(z, sizeof z, STR_FMT, STR_ARG(str_cut(t->s, 30)));
        v = (i32)strtoull(z, NULL, 0);
    } else if (is(t, "(")) {
        v = calc(k, 0, skip);
        if (k->at >= k->n || !is(&k->t[k->at++], ")"))
            glsl_fail(k->pre->c, t->line, S("#if"), "')' is missing");
    } else if (is(t, "-")) {
        v = -calc_unary(k, skip);
    } else if (is(t, "+")) {
        v = calc_unary(k, skip);
    } else if (is(t, "!")) {
        v = !calc_unary(k, skip);
    } else if (is(t, "~")) {
        v = ~calc_unary(k, skip);
    } else if (!skip || t->kind != TK_WORD) {
        glsl_fail(k->pre->c, t->line, t->s, "bad expression in a directive");
    }
    k->depth--;
    return v;
}

/**
 * Apply an operator of an #if; false: divided by zero.
 * @param op (Op)
 * @param a (i64*)
 * @param b (i64)
 * @return (bool)
 */
static bool calc_apply(Op op, i64* a, i64 b) {
    switch (op) {
    case OP_LOR:
        *a = *a || b;
        return true;
    case OP_LAND:
        *a = *a && b;
        return true;
    case OP_OR:
        *a |= b;
        return true;
    case OP_XOR:
        *a ^= b;
        return true;
    case OP_AND:
        *a &= b;
        return true;
    case OP_EQ:
        *a = *a == b;
        return true;
    case OP_NE:
        *a = *a != b;
        return true;
    case OP_LT:
        *a = *a < b;
        return true;
    case OP_GT:
        *a = *a > b;
        return true;
    case OP_LE:
        *a = *a <= b;
        return true;
    case OP_GE:
        *a = *a >= b;
        return true;
    case OP_SHL:
        *a = (i32)((u64)*a << (b & 31));
        return true;
    case OP_SHR:
        *a >>= b & 31;
        return true;
    case OP_ADD:
        *a = (i32)(*a + b);
        return true;
    case OP_SUB:
        *a = (i32)(*a - b);
        return true;
    case OP_MUL:
        *a = (i32)(*a * b);
        return true;
    case OP_DIV:
        *a = b ? *a / b : 0;
        return b != 0;
    default:
        *a = b ? *a % b : 0;
        return b != 0;
    }
}

/**
 * Evaluate operators of at least this level.
 * @param k (Calc*)
 * @param level (int)
 * @param skip (bool)
 * @return (i64)
 */
static i64 calc(Calc* k, int level, bool skip) {
    static const struct {
        const char* s;
        u8 level, op;
    } ops[] = {{"||", 1, OP_LOR}, {"&&", 2, OP_LAND}, {"|", 3, OP_OR},  {"^", 4, OP_XOR},
               {"&", 5, OP_AND},  {"==", 6, OP_EQ},   {"!=", 6, OP_NE}, {"<", 7, OP_LT},
               {">", 7, OP_GT},   {"<=", 7, OP_LE},   {">=", 7, OP_GE}, {"<<", 8, OP_SHL},
               {">>", 8, OP_SHR}, {"+", 9, OP_ADD},   {"-", 9, OP_SUB}, {"*", 10, OP_MUL},
               {"/", 10, OP_DIV}, {"%", 10, OP_MOD}};

    i64 a = calc_unary(k, skip);
    while (k->at < k->n) {
        size_t i = 0;
        while (i < ARRAY_LEN(ops) && !is(&k->t[k->at], ops[i].s))
            i++;
        if (i == ARRAY_LEN(ops) || ops[i].level <= level)
            break;
        k->at++;
        const bool settled = (ops[i].op == OP_LOR && a) || (ops[i].op == OP_LAND && !a);
        const i64 b        = calc(k, ops[i].level, skip || settled);
        if (!calc_apply(ops[i].op, &a, b) && !skip)
            glsl_fail(k->pre->c, k->t[0].line, S("#if"), "division by zero");
    }
    return a;
}

/**
 * Evaluate the condition of #if or #elif.
 * @param pre (Pre*)
 * @param t (const Tok*)
 * @param n (size_t)
 * @param line (i32)
 * @return (bool)
 */
static bool condition(Pre* pre, const Tok* t, size_t n, i32 line) {
    Toks known = {0}, full = {0};
    for (size_t i = 0; i < n; i++) {
        if (!is(&t[i], "defined")) {
            put(pre, &known, t[i]);
            continue;
        }
        const bool paren = i + 1 < n && is(&t[i + 1], "(");
        i += paren ? 2 : 1;
        if (i >= n || t[i].kind != TK_WORD || (paren && (i + 1 >= n || !is(&t[i + 1], ")"))))
            glsl_fail(pre->c, line, S("defined"), "a name is missing");
        put(pre, &known,
            (Tok){.s = macro_of(pre, &t[i]) ? S("1") : S("0"), .kind = TK_INT, .line = line});
        i += paren;
    }
    expand(pre, known.p, known.n, &full);
    if (!full.n)
        glsl_fail(pre->c, line, S("#if"), "a condition is missing");
    Calc k      = {.pre = pre, .t = full.p, .n = full.n};
    const i64 v = calc(&k, 0, false);
    if (k.at != k.n)
        glsl_fail(pre->c, line, full.p[k.at].s, "unexpected in a condition");
    return v != 0;
}

/**
 * Tell whether the lines here count.
 * @param pre (const Pre*)
 * @return (bool)
 */
static bool active(const Pre* pre) {
    for (int i = 0; i < pre->nifs; i++)
        if (!pre->ifs[i].on)
            return false;
    return true;
}

/**
 * Handle the directives that choose lines; false: t is none of them.
 * @param pre (Pre*)
 * @param t (const Tok*)
 * @param n (size_t)
 * @return (bool)
 */
static bool conditional(Pre* pre, const Tok* t, size_t n) {
    const bool on = active(pre), ifdef = is(t, "ifdef"), ifndef = is(t, "ifndef");
    if (ifdef || ifndef || is(t, "if")) {
        if (pre->nifs >= IF_DEPTH)
            glsl_fail(pre->c, t->line, t->s, "nested too deeply");
        if ((ifdef || ifndef) && on && (n != 2 || t[1].kind != TK_WORD))
            glsl_fail(pre->c, t->line, t->s, "a name is missing");
        const bool v               = !on      ? false
                                     : ifdef  ? macro_of(pre, &t[1]) != NULL
                                     : ifndef ? !macro_of(pre, &t[1])
                                              : condition(pre, t + 1, n - 1, t->line);
        pre->ifs[pre->nifs].on     = v;
        pre->ifs[pre->nifs].taken  = v || !on;
        pre->ifs[pre->nifs++].last = false;
        return true;
    }
    if (!is(t, "elif") && !is(t, "else") && !is(t, "endif"))
        return false;
    if (!pre->nifs || (!is(t, "endif") && pre->ifs[pre->nifs - 1].last))
        glsl_fail(pre->c, t->line, t->s, "without an #if");
    const int i = pre->nifs - 1;
    if (is(t, "endif")) {
        pre->nifs--;
        return true;
    }
    pre->ifs[i].last = is(t, "else");
    const bool v =
        !pre->ifs[i].taken && (pre->ifs[i].last || condition(pre, t + 1, n - 1, t->line));
    pre->ifs[i].on = v;
    pre->ifs[i].taken |= v;
    return true;
}

/**
 * Turn an extension, or all of them, on or off.
 * @param c (Compiler*)
 * @param t (const Tok*) the line: its second word is the name, its fourth what is wanted
 * @param on (bool)
 * @param all (bool)
 * @return (void)
 */
static void switch_extension(Compiler* c, const Tok* t, bool on, bool all) {
    const GlslCaps* can = &c->s->caps;

    const struct {
        const char* name;
        bool there;
        u32 bit;
    } known[] = {{"GL_OES_standard_derivatives", can->derivatives, EXT_DERIVATIVES},
                 {"GL_EXT_draw_buffers", can->draw_buffers, EXT_DRAW_BUFFERS},
                 {"GL_EXT_frag_depth", can->frag_depth, EXT_FRAG_DEPTH},
                 {"GL_EXT_shader_texture_lod", can->texture_lod, EXT_LOD},
                 {"GL_ANGLE_multi_draw", can->multi_draw, EXT_MULTI_DRAW}};

    for (size_t i = 0; i < ARRAY_LEN(known) && c->toks.n; i++)
        if (!on && (c->on_extensions & known[i].bit) && (all || is(&t[1], known[i].name)))
            glsl_fail(c, t->line, t[1].s, "an extension cannot be disabled this late");
    if (all && !on)
        c->on_extensions = 0;
    for (size_t i = 0; i < ARRAY_LEN(known); i++)
        if (is(&t[1], known[i].name) && known[i].there &&
            (!c->s->es3 || known[i].bit == EXT_MULTI_DRAW)) {
            c->on_extensions =
                on ? c->on_extensions | known[i].bit : c->on_extensions & ~known[i].bit;
            return;
        }
    if (is(&t[3], "require"))
        glsl_fail(c, t->line, t[1].s, "extension is not supported");
    if (!all)
        glsl_warn(c, t->line, t[1].s, "extension is not supported");
}

/**
 * Read #extension NAME : BEHAVIOUR.
 * @param pre (Pre*)
 * @param t (const Tok*)
 * @param n (size_t)
 * @return (void)
 */
static void extension(Pre* pre, const Tok* t, size_t n) {
    Compiler* c = pre->c;
    if (n != 4 || t[1].kind != TK_WORD || !is(&t[2], ":"))
        glsl_fail(c, t->line, S("#extension"), "bad syntax");
    const bool on  = is(&t[3], "enable") || is(&t[3], "require") || is(&t[3], "warn");
    const bool all = is(&t[1], "all");
    if ((!on && !is(&t[3], "disable")) || (all && on && !is(&t[3], "warn")))
        glsl_fail(c, t->line, t[3].s, "bad behaviour of an extension");
    if (c->toks.n && c->s->es3)
        glsl_fail(c, t->line, t[1].s, "#extension has to come before everything else");
    switch_extension(c, t, on, all);
}

/**
 * Read #version, which is only allowed at the very start.
 * @param pre (Pre*)
 * @param t (const Tok*)
 * @param n (size_t)
 * @return (void)
 */
static void version(Pre* pre, const Tok* t, size_t n) {
    Compiler* c    = pre->c;
    const bool es3 = n == 3 && is(&t[1], "300") && is(&t[2], "es");
    if (pre->started)
        glsl_fail(c, t->line, S("#version"), "#version has to be the first thing in a shader");
    if (!(es3 && c->s->caps.webgl2) && !(n == 2 && is(&t[1], "100")))
        glsl_fail(c, t->line, n > 1 ? t[1].s : S(""), "this version is not supported");
    if (es3 && t->line != 1)
        glsl_fail(c, t->line, S("#version"), "#version 300 es has to be on the first line");
    c->s->es3 = es3;
}

/**
 * Read #line N or #line N M; what follows is counted from there.
 * @param pre (Pre*)
 * @param t (const Tok*)
 * @param n (size_t)
 * @return (void)
 */
static void renumber(Pre* pre, const Tok* t, size_t n) {
    Toks full = {0};
    expand(pre, t + 1, n - 1, &full);
    if (full.n < 1 || full.n > 2 || full.p[0].kind != TK_INT)
        glsl_fail(pre->c, t->line, S("#line"), "bad line number");
    char z[16];
    snprintf(z, sizeof z, STR_FMT, STR_ARG(str_cut(full.p[0].s, 9)));
    const i32 shift = atoi(z) - (t->line + 1);
    for (size_t i = pre->at; i < pre->in.n; i++)
        pre->in.p[i].line += shift;
}

/**
 * Handle the directive that begins with t; n: its tokens, without '#'.
 * @param pre (Pre*)
 * @param t (const Tok*)
 * @param n (size_t)
 * @return (void)
 */
static void directive(Pre* pre, const Tok* t, size_t n) {
    if (!n || conditional(pre, t, n) || !active(pre))
        return;
    if (is(t, "version")) {
        version(pre, t, n);
        return;
    }
    if (is(t, "define")) {
        define(pre, t + 1, n - 1);
    } else if (is(t, "undef")) {
        const Macro* m = n == 2 ? macro_of(pre, &t[1]) : NULL;
        if (n != 2 || t[1].kind != TK_WORD || (m && m->fixed) || str_starts(t[1].s, S("GL_")))
            glsl_fail(pre->c, t->line, S("#undef"), "this name cannot be undefined");
        map_del(&pre->c->macros, t[1].s);
    } else if (is(t, "error")) {
        glsl_fail(pre->c, t->line, n > 1 ? t[1].s : S(""), "#error");
    } else if (is(t, "extension")) {
        extension(pre, t, n);
    } else if (is(t, "line")) {
        renumber(pre, t, n);
    } else if (is(t, "pragma")) {
        pre->c->s->all_invariant |= n == 6 && is(&t[1], "STDGL") && is(&t[2], "invariant") &&
                                    is(&t[3], "(") && is(&t[4], "all");
    } else {
        glsl_fail(pre->c, t->line, t->s, "unknown directive");
    }
}

/**
 * Define a macro that the source cannot change.
 * @param pre (Pre*)
 * @param name (const char*)
 * @param value (const char*)
 * @return (void)
 */
static void fixed(Pre* pre, const char* name, const char* value) {
    Macro* m  = arena_new(pre->c->mem, Macro);
    Tok* t    = arena_new(pre->c->mem, Tok);
    *t        = (Tok){.s = str_c(value), .kind = TK_INT};
    *m        = (Macro){.name = str_c(name), .nparams = -1, .fixed = true};
    m->body.p = t;
    m->body.n = 1;
    map_set(&pre->c->macros, m->name, m);
}

/**
 * Take the lines up to the next directive and expand them as one piece.
 * @param pre (Pre*)
 * @return (void)
 */
static void lines(Pre* pre) {
    const size_t from = pre->at;
    while (pre->in.p[pre->at].kind != TK_END &&
           !(pre->in.p[pre->at].first && is(&pre->in.p[pre->at], "#")))
        pre->at++;
    if (pre->at == from || !active(pre))
        return;
    pre->started = true;
    expand(pre, pre->in.p + from, pre->at - from, &pre->c->toks);
}

/**
 * Turn the source into tokens without directives and macros, in c->toks.
 * @param c (Compiler*)
 * @param source (Str)
 * @return (void)
 */
void glsl_preprocess(Compiler* c, Str source) {
    Pre* pre            = arena_new(c->mem, Pre);
    pre->c              = c;
    const GlslCaps* can = &c->s->caps;
    if (source.n > SOURCE_MAX)
        glsl_fail(c, 1, S(""), "the shader is too long");
    tokenize(pre, source);
    const Tok* t = pre->in.p;
    c->s->es3    = can->webgl2 && pre->in.n > 3 && is(t, "#") && is(t + 1, "version") &&
                is(t + 2, "300") && is(t + 3, "es");
    fixed(pre, "GL_ES", "1");
    fixed(pre, "__VERSION__", c->s->es3 ? "300" : "100");
    fixed(pre, "__FILE__", "0");
    fixed(pre, "GL_FRAGMENT_PRECISION_HIGH", "1");
    if (can->derivatives && !c->s->es3)
        fixed(pre, "GL_OES_standard_derivatives", "1");
    if (can->draw_buffers && !c->s->es3)
        fixed(pre, "GL_EXT_draw_buffers", "1");
    if (can->frag_depth && !c->s->es3)
        fixed(pre, "GL_EXT_frag_depth", "1");
    if (can->texture_lod && !c->s->es3)
        fixed(pre, "GL_EXT_shader_texture_lod", "1");
    if (can->multi_draw)
        fixed(pre, "GL_ANGLE_multi_draw", "1");
    while (pre->in.p[pre->at].kind != TK_END) {
        lines(pre);
        if (pre->in.p[pre->at].kind == TK_END)
            break;
        const size_t from = ++pre->at;
        while (!pre->in.p[pre->at].first)
            pre->at++;
        if (from < pre->at)
            directive(pre, pre->in.p + from, pre->at - from);
        pre->started = true;
    }
    if (pre->nifs)
        glsl_fail(c, pre->in.p[pre->at].line, S("#if"), "#endif is missing");
    put(pre, &c->toks, vec_last(&pre->in));
}
