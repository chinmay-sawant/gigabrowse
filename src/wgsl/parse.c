#include "internal.h"

static Expr* expression(WgslModule* m);
static Stmt* block(WgslModule* m);
static Stmt* statement(WgslModule* m);

/**
 * Return the token at hand.
 * @param m (const WgslModule*)
 * @return (const Tok*)
 */
static const Tok* cur(const WgslModule* m) { return &m->toks.p[m->at]; }

/**
 * Return the text of a token.
 * @param m (const WgslModule*)
 * @param tok (u32)
 * @return (Str)
 */
static Str text(const WgslModule* m, u32 tok) {
    const Tok* t = &m->toks.p[tok];
    return str_n(m->src.p + t->at, t->n);
}

/**
 * Tell whether the token at hand is this punctuation.
 * @param m (const WgslModule*)
 * @param op (u32)
 * @return (bool)
 */
static bool is(const WgslModule* m, u32 op) { return cur(m)->kind == TOK_OP && cur(m)->op == op; }

/**
 * Tell whether the token at hand is this word.
 * @param m (const WgslModule*)
 * @param word (const char*)
 * @return (bool)
 */
static bool is_word(const WgslModule* m, const char* word) {
    return cur(m)->kind == TOK_NAME && str_eq(text(m, m->at), str_c(word));
}

/**
 * Step over this punctuation if it is there.
 * @param m (WgslModule*)
 * @param op (u32)
 * @return (bool)
 */
static bool take(WgslModule* m, u32 op) {
    const bool yes = is(m, op);
    m->at += yes;
    return yes;
}

/**
 * Step over this word if it is there.
 * @param m (WgslModule*)
 * @param word (const char*)
 * @return (bool)
 */
static bool take_word(WgslModule* m, const char* word) {
    const bool yes = is_word(m, word);
    m->at += yes;
    return yes;
}

/**
 * Step over this punctuation, which has to be there.
 * @param m (WgslModule*)
 * @param op (u32)
 * @return (void)
 */
static void want(WgslModule* m, u32 op) {
    if (take(m, op))
        return;
    const char name[4] = {(char)op, (char)(op >> 8), 0, 0};
    const Str s        = text(m, m->at);
    if (cur(m)->kind == TOK_END)
        wgsl_fail(m, m->at, "expected '%s' before the end", name);
    wgsl_fail(m, m->at, "expected '%s', found '" STR_FMT "'", name, STR_ARG(str_cut(s, 40)));
}

/**
 * Go one level deeper, or fail when that is too deep.
 * @param m (WgslModule*)
 * @return (void)
 */
static void deeper(WgslModule* m) {
    if (++m->depth > DEPTH_MAX)
        wgsl_fail(m, m->at, "this is nested too deeply");
}

/**
 * Tell whether a word has a meaning in the language or is kept for later.
 * @param s (Str)
 * @return (bool)
 */
static bool reserved(Str s) {
    static const char words[] =
        " alias break case const const_assert continue continuing default diagnostic discard else "
        "enable false fn for if let loop override requires return struct switch true var while "
        "NULL Self abstract active alignas alignof as asm asm_fragment async attribute auto await "
        "become cast catch class co_await co_return co_yield coherent column_major common compile "
        "compile_fragment concept const_cast consteval constexpr constinit crate debugger decltype "
        "delete demote demote_to_helper do dynamic_cast enum explicit export extends extern "
        "external fallthrough filter final finally friend from fxgroup get goto groupshared highp "
        "impl implements import inline instanceof interface layout lowp macro macro_rules match "
        "mediump meta mod module move mut mutable namespace new nil noexcept noinline "
        "nointerpolation non_coherent noncoherent noperspective null nullptr of operator package "
        "packoffset partition pass patch pixelfragment precise precision premerge priv protected "
        "pub public "
        "readonly ref regardless register reinterpret_cast require resource restrict self set "
        "shared sizeof smooth snorm static static_assert static_cast std subroutine super target "
        "template this thread_local throw trait try type typedef typeid typename typeof union "
        "unless unorm unsafe unsized use using varying virtual volatile wgsl where with writeonly "
        "yield ";
    char key[40];
    if (s.n > 30)
        return false;
    key[0] = ' ';
    memcpy(key + 1, s.p, s.n);
    key[s.n + 1] = ' ';
    return str_find(str_n(words, sizeof words - 1), str_n(key, s.n + 2)) >= 0;
}

/**
 * Read a name that is declared or belongs to something.
 * @param m (WgslModule*)
 * @return (Str)
 */
static Str name(WgslModule* m) {
    const Str s = text(m, m->at);
    if (cur(m)->kind != TOK_NAME)
        wgsl_fail(m, m->at, "expected a name");
    if (reserved(s))
        wgsl_fail(m, m->at, "'" STR_FMT "' is a reserved word", STR_ARG(s));
    if (str_eq(s, S("_")) || str_starts(s, S("__")))
        wgsl_fail(m, m->at, "'" STR_FMT "' cannot be a name", STR_ARG(str_cut(s, 60)));
    m->at++;
    return s;
}

/**
 * Make an expression that begins at a token.
 * @param m (WgslModule*)
 * @param kind (ExprKind)
 * @param tok (u32)
 * @return (Expr*)
 */
static Expr* ex_new(WgslModule* m, ExprKind kind, u32 tok) {
    Expr* e = arena_new(&m->mem, Expr);
    e->kind = (u8)kind;
    e->tok  = tok;
    return e;
}

/**
 * Note that an expression has a part. Sums can be long without brackets, and whoever walks through
 * the tree goes as deep as they are long.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @param part (const Expr*)
 * @return (void)
 */
static void grow(WgslModule* m, Expr* e, const Expr* part) {
    enum { HEIGHT_MAX = 1200 };

    e->height = MAX(e->height, part->height + 1);
    if (e->height > HEIGHT_MAX)
        wgsl_fail(m, e->tok, "this expression is too long");
}

/**
 * Read expressions up to a closing token. A failure leaves nothing behind.
 * @param m (WgslModule*)
 * @param close (u32) 0: the end of a template
 * @param n (u32*)
 * @return (Expr**)
 */
static Expr** list(WgslModule* m, u32 close, u32* n) {
    Expr* head = NULL;
    Expr** at  = &head;
    *n         = 0;
    while (close ? !is(m, close) : cur(m)->kind != TOK_CLOSE) {
        Expr* e    = expression(m);
        Expr* link = arena_new(&m->mem, Expr);
        link->a    = e;
        *at        = link;
        at         = &link->b;
        ++*n;
        if (!take(m, ','))
            break;
    }
    if (close)
        want(m, close);
    else if (cur(m)->kind != TOK_CLOSE)
        wgsl_fail(m, m->at, "expected '>'");
    else
        m->at++;
    Expr** out = arena_array(&m->mem, Expr*, *n + 1);
    for (u32 i = 0; i < *n; i++, head = head->b)
        out[i] = head->a;
    return out;
}

/**
 * Read a name with the list of its template, which may be a type.
 * @param m (WgslModule*)
 * @return (Expr*)
 */
static Expr* templated_name(WgslModule* m) {
    Expr* e = ex_new(m, EX_NAME, m->at);
    e->name = name(m);
    if (cur(m)->kind != TOK_OPEN)
        return e;
    m->at++;
    deeper(m);
    e->templated = true;
    e->targs     = list(m, 0, &e->ntargs);
    m->depth--;
    if (!e->ntargs)
        wgsl_fail(m, e->tok, "the list of the template is empty");
    return e;
}

/**
 * Read a number, a name, a call, or something in parentheses.
 * @param m (WgslModule*)
 * @return (Expr*)
 */
static Expr* primary(WgslModule* m) {
    const u32 tok = m->at;
    const Tok* t  = cur(m);
    if (t->kind == TOK_NUMBER) {
        m->at++;
        return ex_new(m, EX_NUMBER, tok);
    }
    if (take(m, '(')) {
        Expr* e = expression(m);
        want(m, ')');
        return e;
    }
    if (is_word(m, "true") || is_word(m, "false")) {
        Expr* e = ex_new(m, EX_BOOL, tok);
        e->op   = is_word(m, "true");
        m->at++;
        return e;
    }
    if (t->kind != TOK_NAME)
        wgsl_fail(m, tok, "expected an expression");
    Expr* e = templated_name(m);
    if (!take(m, '('))
        return e;
    e->kind = EX_CALL;
    e->args = list(m, ')', &e->nargs);
    for (u32 i = 0; i < e->nargs; i++)
        grow(m, e, e->args[i]);
    return e;
}

/**
 * Read what follows a primary expression: members and elements.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (Expr*)
 */
static Expr* postfix(WgslModule* m, Expr* e) {
    for (;;) {
        const u32 tok = m->at;
        if (take(m, '[')) {
            Expr* x = ex_new(m, EX_INDEX, tok);
            x->a    = e;
            x->b    = expression(m);
            want(m, ']');
            grow(m, x, e);
            grow(m, x, x->b);
            e = x;
        } else if (take(m, '.')) {
            Expr* x = ex_new(m, EX_MEMBER, m->at);
            x->a    = e;
            x->name = name(m);
            grow(m, x, e);
            e = x;
        } else {
            return e;
        }
    }
}

/**
 * Read an expression with the operators before it.
 * @param m (WgslModule*)
 * @return (Expr*)
 */
static Expr* unary(WgslModule* m) {
    static const struct {
        u32 op;
        u8 kind;
    } rows[] = {{'-', EX_NEG}, {'!', EX_NOT}, {'~', EX_BITNOT}, {'*', EX_DEREF}, {'&', EX_ADDRESS}};

    const u32 tok = m->at;
    deeper(m);
    for (size_t i = 0; i < ARRAY_LEN(rows); i++) {
        if (!take(m, rows[i].op))
            continue;
        Expr* e = ex_new(m, rows[i].kind, tok);
        e->a    = unary(m);
        grow(m, e, e->a);
        m->depth--;
        return e;
    }
    Expr* e = postfix(m, primary(m));
    m->depth--;
    return e;
}

/**
 * Return the operator at hand that stands between two values, joined where > was cut off, and how
 * many tokens it has; 0: none.
 * @param m (const WgslModule*)
 * @param n (u32*)
 * @return (u32)
 */
static u32 between(const WgslModule* m, u32* n) {
    const Tok* t = cur(m);
    *n           = 1;
    if (t->kind != TOK_OP)
        return 0;
    if (t->op != '>')
        return t->op;
    const Tok* u = t + 1;
    if (u->kind != TOK_OP || u->at != t->at + 1)
        return '>';
    *n = 2;
    if (u->op == '=')
        return OP2('>', '=');
    if (u->op != '>') {
        *n = 1;
        return '>';
    }
    if (u[1].kind == TOK_OP && u[1].op == '=' && u[1].at == u->at + 1) {
        *n = 3;
        return OP3('>', '>', '=');
    }
    return OP2('>', '>');
}

typedef enum Level {
    L_NONE,
    L_OR_OR,
    L_AND_AND,
    L_BITS,
    L_RELATION,
    L_SHIFT,
    L_SUM,
    L_PRODUCT
} Level;

/**
 * Return how tightly an operator binds.
 * @param op (u32)
 * @return (Level)
 */
static Level level_of(u32 op) {
    switch (op) {
    case OP2('|', '|'):
        return L_OR_OR;
    case OP2('&', '&'):
        return L_AND_AND;
    case '|':
    case '&':
    case '^':
        return L_BITS;
    case '<':
    case '>':
    case OP2('<', '='):
    case OP2('>', '='):
    case OP2('=', '='):
    case OP2('!', '='):
        return L_RELATION;
    case OP2('<', '<'):
    case OP2('>', '>'):
        return L_SHIFT;
    case '+':
    case '-':
        return L_SUM;
    case '*':
    case '/':
    case '%':
        return L_PRODUCT;
    default:
        return L_NONE;
    }
}

/**
 * Tell whether an expression may stand beside an operator without parentheses. The language wants
 * them wherever the order could be mistaken.
 * @param op (u32)
 * @param inner (u32) the operator of the operand; 0: none
 * @param left (bool)
 * @return (bool)
 */
static bool may_mix(u32 op, u32 inner, bool left) {
    const Level l = level_of(op), k = level_of(inner);
    if (!inner)
        return true;
    if (l == L_BITS || k == L_BITS)
        return left && op == inner;
    if (l == L_SHIFT)
        return false;
    if (l == L_RELATION)
        return k > L_RELATION;
    if ((l == L_OR_OR && k == L_AND_AND) || (l == L_AND_AND && k == L_OR_OR))
        return false;
    return true;
}

/**
 * Read operands and operators that bind at least as tightly as a level.
 * @param m (WgslModule*)
 * @param least (Level)
 * @param bare (u32*) the operator on top if it has no parentheses around it, else 0
 * @return (Expr*)
 */
static Expr* operation(WgslModule* m, Level least, u32* bare) {
    Expr* a  = unary(m);
    u32 last = 0, n;
    for (;;) {
        const u32 op = between(m, &n), tok = m->at;
        const Level l = level_of(op);
        if (l == L_NONE || l < least)
            break;
        m->at += n;
        u32 right     = 0;
        Expr* b       = operation(m, l + 1, &right);
        const bool ok = may_mix(op, last, true) && may_mix(op, right, false);
        if (!ok)
            wgsl_fail(m, tok, "mixing these operators needs parentheses");
        Expr* e = ex_new(m, EX_BINARY, tok);
        e->op   = op;
        e->a    = a;
        e->b    = b;
        grow(m, e, a);
        grow(m, e, b);
        a    = e;
        last = op;
    }
    *bare = last;
    return a;
}

/**
 * Read an expression.
 * @param m (WgslModule*)
 * @return (Expr*)
 */
static Expr* expression(WgslModule* m) {
    u32 bare;
    deeper(m);
    Expr* e = operation(m, L_OR_OR, &bare);
    m->depth--;
    return e;
}

/**
 * Read the name in an attribute, which is a word of the language's own.
 * @param m (WgslModule*)
 * @return (Str)
 */
static Str plain_word(WgslModule* m) {
    if (cur(m)->kind != TOK_NAME)
        wgsl_fail(m, m->at, "expected a word");
    return text(m, m->at++);
}

/**
 * Read what is in the parentheses of @diagnostic, which changes nothing here.
 * @param m (WgslModule*)
 * @return (void)
 */
static void diagnostic(WgslModule* m) {
    want(m, '(');
    const u32 tok      = m->at;
    const Str severity = plain_word(m);
    if (!SAME(severity, "off") && !SAME(severity, "info") && !SAME(severity, "warning") &&
        !SAME(severity, "error"))
        wgsl_fail(m, tok, "expected off, info, warning or error");
    want(m, ',');
    plain_word(m);
    if (take(m, '.'))
        plain_word(m);
    take(m, ',');
    want(m, ')');
}

/**
 * Read an attribute whose name was read and which may take a word or two in parentheses.
 * @param m (WgslModule*)
 * @param s (Str)
 * @param a (Attrs*)
 * @return (bool) whether it is one of these
 */
static bool wordy_attribute(WgslModule* m, Str s, Attrs* a) {
    if (SAME(s, "vertex") || SAME(s, "fragment") || SAME(s, "compute")) {
        if (a->stage >= 0)
            wgsl_fail(m, m->at - 1, "a function has only one stage");
        a->stage = SAME(s, "vertex")     ? WGSL_VERTEX
                   : SAME(s, "fragment") ? WGSL_FRAGMENT
                                         : WGSL_COMPUTE;
    } else if (SAME(s, "must_use")) {
        a->must_use = true;
    } else if (SAME(s, "invariant")) {
        a->invariant = true;
    } else if (SAME(s, "diagnostic")) {
        diagnostic(m);
    } else if (SAME(s, "builtin") || SAME(s, "interpolate")) {
        want(m, '(');
        if (SAME(s, "builtin"))
            a->builtin = plain_word(m);
        else
            a->interpolation = plain_word(m);
        if (take(m, ',') && SAME(s, "interpolate") && !is(m, ')')) {
            a->sampling = plain_word(m);
            take(m, ',');
        }
        want(m, ')');
    } else {
        return false;
    }
    return true;
}

enum {
    AT_STAGE      = 1,
    AT_WORKGROUP  = 2,
    AT_MUST_USE   = 4,
    AT_DIAGNOSTIC = 8,
    AT_IO         = 16,
    AT_LAYOUT     = 1 << 10,
    AT_BINDING    = 1 << 12,
    AT_ID         = 1 << 14,
    AT_ANY_IO     = 31 * AT_IO,
    AT_FUNCTION   = AT_STAGE | AT_WORKGROUP | AT_MUST_USE | AT_DIAGNOSTIC,
    AT_ANY_LAYOUT = 3 * AT_LAYOUT,
    AT_ANY_BIND   = 3 * AT_BINDING
};

/**
 * Return the bit of an attribute, or 0 for one that does not exist.
 * @param s (Str)
 * @return (u32)
 */
static u32 attribute_bit(Str s) {
    static const struct {
        const char* name;
        u32 bit;
    } rows[] = {{"vertex", AT_STAGE},        {"fragment", AT_STAGE},
                {"compute", AT_STAGE},       {"workgroup_size", AT_WORKGROUP},
                {"must_use", AT_MUST_USE},   {"diagnostic", AT_DIAGNOSTIC},
                {"builtin", AT_IO},          {"location", AT_IO << 1},
                {"interpolate", AT_IO << 2}, {"invariant", AT_IO << 3},
                {"blend_src", AT_IO << 4},   {"align", AT_LAYOUT},
                {"size", AT_LAYOUT << 1},    {"binding", AT_BINDING},
                {"group", AT_BINDING << 1},  {"id", AT_ID}};

    for (size_t i = 0; i < ARRAY_LEN(rows); i++)
        if (str_eq(s, str_c(rows[i].name)))
            return rows[i].bit;
    return 0;
}

/**
 * Read all attributes that stand here.
 * @param m (WgslModule*)
 * @param fine (u32) bits: which ones may
 * @return (Attrs*)
 */
static Attrs* attributes(WgslModule* m, u32 fine) {
    Attrs* a  = arena_new(&m->mem, Attrs);
    u32 given = 0;
    a->stage  = -1;
    a->tok    = m->at;
    while (take(m, '@')) {
        const u32 tok = m->at;
        const Str s   = plain_word(m);
        const u32 bit = attribute_bit(s);
        if (bit && !(bit & fine))
            wgsl_fail(m, tok, "this attribute has no meaning here");
        if (bit != AT_DIAGNOSTIC && given & bit)
            wgsl_fail(m, tok, "this attribute is there twice");
        given |= bit;
        Expr** to = SAME(s, "align")            ? &a->align
                    : SAME(s, "size")           ? &a->size
                    : SAME(s, "location")       ? &a->location
                    : SAME(s, "binding")        ? &a->binding
                    : SAME(s, "group")          ? &a->group
                    : SAME(s, "id")             ? &a->id
                    : SAME(s, "blend_src")      ? &a->blend_src
                    : SAME(s, "workgroup_size") ? &a->workgroup[0]
                                                : NULL;
        if (!to) {
            if (!wordy_attribute(m, s, a))
                wgsl_fail(m, tok, "there is no attribute '" STR_FMT "'", STR_ARG(str_cut(s, 40)));
            continue;
        }
        u32 n;
        want(m, '(');
        Expr** args = list(m, ')', &n);
        if (!n || n > (SAME(s, "workgroup_size") ? 3u : 1u))
            wgsl_fail(m, tok, "wrong number of arguments");
        for (u32 i = 0; i < n; i++)
            to[i] = args[i];
        if (SAME(s, "blend_src") && !m->dual_source)
            wgsl_fail(m, tok, "blend_src needs 'enable dual_source_blending;'");
    }
    return a;
}

/**
 * Make a statement that begins at a token.
 * @param m (WgslModule*)
 * @param kind (StmtKind)
 * @param tok (u32)
 * @return (Stmt*)
 */
static Stmt* st_new(WgslModule* m, StmtKind kind, u32 tok) {
    Stmt* s = arena_new(&m->mem, Stmt);
    s->kind = (u8)kind;
    s->tok  = tok;
    return s;
}

/**
 * Make a declaration of a name.
 * @param m (WgslModule*)
 * @param kind (DeclKind)
 * @return (Decl*)
 */
static Decl* decl_new(WgslModule* m, DeclKind kind) {
    Decl* d     = arena_new(&m->mem, Decl);
    d->kind     = (u8)kind;
    d->tok      = m->at;
    d->id       = ++m->ids;
    d->given_id = -1;
    d->only     = 7;
    return d;
}

/**
 * Read var<space, access>.
 * @param m (WgslModule*)
 * @param d (Decl*)
 * @return (void)
 */
static void var_template(WgslModule* m, Decl* d) {
    u32 n;
    if (cur(m)->kind != TOK_OPEN)
        return;
    m->at++;
    Expr** a = list(m, 0, &n);
    if (!n || n > 2)
        wgsl_fail(m, d->tok, "var takes an address space and an access mode");
    d->space_arg  = a[0];
    d->access_arg = a[1];
}

/**
 * Read a declaration of a value: const, let, var or override, without the semicolon.
 * @param m (WgslModule*)
 * @param kind (DeclKind)
 * @return (Decl*)
 */
static Decl* value_decl(WgslModule* m, DeclKind kind) {
    Decl* d = decl_new(m, kind);
    if (kind == D_VAR || kind == D_LOCAL)
        var_template(m, d);
    d->tok  = m->at;
    d->name = name(m);
    if (take(m, ':'))
        d->type = templated_name(m);
    if (take(m, '='))
        d->init = expression(m);
    if (!d->init && (kind == D_CONST || kind == D_LET))
        wgsl_fail(m, d->tok, "'" STR_FMT "' needs a value", STR_ARG(str_cut(d->name, 60)));
    if (!d->init && !d->type && kind != D_OVERRIDE)
        wgsl_fail(m, d->tok, "'" STR_FMT "' needs a type", STR_ARG(str_cut(d->name, 60)));
    return d;
}

/**
 * Read what may stand in the head of for: a declaration, an assignment or a call.
 * @param m (WgslModule*)
 * @param decls (bool)
 * @return (Stmt*)
 */
static Stmt* simple(WgslModule* m, bool decls) {
    static const u32 assigns[] = {
        '=',           OP2('+', '='),      OP2('-', '='),     OP2('*', '='),
        OP2('/', '='), OP2('%', '='),      OP2('&', '='),     OP2('|', '='),
        OP2('^', '='), OP3('<', '<', '='), OP3('>', '>', '=')};
    const u32 tok       = m->at;
    const DeclKind kind = is_word(m, "var")     ? D_LOCAL
                          : is_word(m, "let")   ? D_LET
                          : is_word(m, "const") ? D_CONST
                                                : D_FN;
    if (kind != D_FN) {
        if (!decls)
            wgsl_fail(m, tok, "nothing can be declared here");
        m->at++;
        Stmt* s = st_new(m, ST_DECL, tok);
        s->d    = value_decl(m, kind);
        return s;
    }
    Stmt* s = st_new(m, ST_ASSIGN, tok);
    if (take_word(m, "_")) {
        want(m, '=');
        s->op = '=';
        s->b  = expression(m);
        return s;
    }
    s->a = unary(m);
    if (is(m, OP2('+', '+')) || is(m, OP2('-', '-'))) {
        s->kind = ST_STEP;
        s->op   = cur(m)->op;
        m->at++;
        return s;
    }
    u32 n;
    const u32 op = between(m, &n);
    for (size_t i = 0; i < ARRAY_LEN(assigns); i++) {
        if (op != assigns[i])
            continue;
        m->at += n;
        s->op = op;
        s->b  = expression(m);
        return s;
    }
    if (s->a->kind != EX_CALL)
        wgsl_fail(m, m->at, "expected an assignment");
    s->kind = ST_CALL;
    return s;
}

/**
 * Read an if with all its elses.
 * @param m (WgslModule*)
 * @param tok (u32)
 * @return (Stmt*)
 */
static Stmt* if_statement(WgslModule* m, u32 tok) {
    Stmt* s   = st_new(m, ST_IF, tok);
    Stmt* top = s;
    for (;;) {
        s->a    = expression(m);
        s->body = block(m);
        if (!take_word(m, "else"))
            return top;
        if (!is_word(m, "if")) {
            s->other = block(m);
            return top;
        }
        s->other = st_new(m, ST_IF, m->at++);
        s        = s->other;
    }
}

/**
 * Read a switch.
 * @param m (WgslModule*)
 * @param tok (u32)
 * @return (Stmt*)
 */
static Stmt* switch_statement(WgslModule* m, u32 tok) {
    Stmt* s   = st_new(m, ST_SWITCH, tok);
    s->a      = expression(m);
    Stmt** at = &s->body;
    attributes(m, AT_DIAGNOSTIC);
    want(m, '{');
    while (!take(m, '}')) {
        Stmt* c      = st_new(m, ST_CASE, m->at);
        const u32 ct = m->at;
        if (take_word(m, "default")) {
            c->is_default = true;
        } else if (take_word(m, "case")) {
            u32 n       = 0;
            Expr* chain = NULL;
            Expr** slot = &chain;
            while (!is(m, ':') && !is(m, '{') && !is(m, '@')) {
                if (take_word(m, "default")) {
                    if (c->is_default)
                        wgsl_fail(m, ct, "default is there twice");
                    c->is_default = true;
                } else {
                    Expr* link = arena_new(&m->mem, Expr);
                    link->a    = expression(m);
                    *slot      = link;
                    slot       = &link->b;
                    n++;
                }
                if (!take(m, ','))
                    break;
            }
            if (!n && !c->is_default)
                wgsl_fail(m, ct, "a case needs a value");
            c->nsel = n;
            c->sel  = arena_array(&m->mem, Expr*, n + 1);
            for (u32 i = 0; i < n; i++, chain = chain->b)
                c->sel[i] = chain->a;
        } else {
            wgsl_fail(m, m->at, "expected case or default");
        }
        take(m, ':');
        c->body = block(m);
        *at     = c;
        at      = &c->next;
    }
    return s;
}

/**
 * Read the head of a for and its body.
 * @param m (WgslModule*)
 * @param tok (u32)
 * @return (Stmt*)
 */
static Stmt* for_statement(WgslModule* m, u32 tok) {
    Stmt* s = st_new(m, ST_FOR, tok);
    want(m, '(');
    if (!is(m, ';'))
        s->init = simple(m, true);
    want(m, ';');
    if (!is(m, ';'))
        s->a = expression(m);
    want(m, ';');
    if (!is(m, ')'))
        s->step = simple(m, false);
    want(m, ')');
    s->body = block(m);
    return s;
}

/**
 * Read the statements of a block up to its end, or up to the continuing part of a loop.
 * @param m (WgslModule*)
 * @param loop (Stmt*) NULL: no such part can come
 * @param continuing (bool) this is that part, which may end with break if
 * @return (Stmt*)
 */
static Stmt* block_rest(WgslModule* m, Stmt* loop, bool continuing) {
    Stmt* s   = st_new(m, ST_BLOCK, m->at);
    Stmt** at = &s->body;
    while (!take(m, '}')) {
        if (cur(m)->kind == TOK_END)
            wgsl_fail(m, m->at, "expected '}' before the end");
        if (loop && take_word(m, "continuing")) {
            attributes(m, AT_DIAGNOSTIC);
            want(m, '{');
            loop->step = block_rest(m, NULL, true);
            want(m, '}');
            return s;
        }
        if (continuing && is_word(m, "break")) {
            Stmt* b = st_new(m, ST_BREAK_IF, m->at++);
            if (!take_word(m, "if"))
                wgsl_fail(m, m->at, "expected 'if': a continuing block ends only that way");
            b->a = expression(m);
            want(m, ';');
            *at = b;
            want(m, '}');
            return s;
        }
        Stmt* one = statement(m);
        if (!one)
            continue;
        *at = one;
        at  = &one->next;
    }
    return s;
}

/**
 * Read a block.
 * @param m (WgslModule*)
 * @return (Stmt*)
 */
static Stmt* block(WgslModule* m) {
    deeper(m);
    attributes(m, AT_DIAGNOSTIC);
    want(m, '{');
    Stmt* s = block_rest(m, NULL, false);
    m->depth--;
    return s;
}

/**
 * Read a statement that is a word, or one that ends with a semicolon.
 * @param m (WgslModule*)
 * @param tok (u32)
 * @return (Stmt*)
 */
static Stmt* short_statement(WgslModule* m, u32 tok) {
    Stmt* s;
    if (take_word(m, "return")) {
        s = st_new(m, ST_RETURN, tok);
        if (!is(m, ';'))
            s->a = expression(m);
    } else if (take_word(m, "break")) {
        s = st_new(m, ST_BREAK, tok);
    } else if (take_word(m, "continue")) {
        s = st_new(m, ST_CONTINUE, tok);
    } else if (take_word(m, "discard")) {
        s = st_new(m, ST_DISCARD, tok);
    } else if (take_word(m, "const_assert")) {
        s    = st_new(m, ST_ASSERT, tok);
        s->a = expression(m);
    } else {
        s = simple(m, true);
    }
    want(m, ';');
    return s;
}

/**
 * Read a statement; NULL for a lone semicolon.
 * @param m (WgslModule*)
 * @return (Stmt*)
 */
static Stmt* statement(WgslModule* m) {
    const int depth = m->depth;
    Stmt* s;
    if (take(m, ';'))
        return NULL;
    attributes(m, AT_DIAGNOSTIC);
    const u32 tok = m->at;
    if (is(m, '{')) {
        s = block(m);
    } else if (take_word(m, "if")) {
        s = if_statement(m, tok);
    } else if (take_word(m, "switch")) {
        s = switch_statement(m, tok);
    } else if (take_word(m, "while")) {
        s       = st_new(m, ST_WHILE, tok);
        s->a    = expression(m);
        s->body = block(m);
    } else if (take_word(m, "for")) {
        s = for_statement(m, tok);
    } else if (take_word(m, "loop")) {
        s = st_new(m, ST_LOOP, tok);
        deeper(m);
        attributes(m, AT_DIAGNOSTIC);
        want(m, '{');
        s->body  = block_rest(m, s, false);
        m->depth = depth;
    } else {
        s = short_statement(m, tok);
    }
    return s;
}

/**
 * Read a struct.
 * @param m (WgslModule*)
 * @return (Decl*)
 */
static Decl* struct_decl(WgslModule* m) {
    Decl* d = decl_new(m, D_STRUCT);
    d->name = name(m);
    d->s    = arena_new(&m->mem, Struct);
    *d->s   = (Struct){.id = d->id, .name = d->name};
    want(m, '{');
    const u32 from = m->at;

    for (int pass = 0; pass < 2; pass++) {
        m->at = from;
        u32 n = 0;
        while (!is(m, '}')) {
            Attrs* a      = attributes(m, AT_ANY_IO | AT_ANY_LAYOUT);
            const u32 tok = m->at;
            const Str nm  = name(m);
            want(m, ':');
            Expr* t = templated_name(m);
            if (pass)
                d->s->m[n] = (Member){.name = nm, .type = t, .attrs = a, .tok = tok};
            n++;
            if (!take(m, ','))
                break;
        }
        if (!pass)
            d->s->m = arena_array(&m->mem, Member, n + 1);
        d->s->n = n;
    }
    want(m, '}');
    if (!d->s->n)
        wgsl_fail(m, d->tok, "a struct needs members");
    take(m, ';');
    return d;
}

/**
 * Read a function.
 * @param m (WgslModule*)
 * @param a (Attrs*)
 * @return (Decl*)
 */
static Decl* function_decl(WgslModule* m, Attrs* a) {
    enum { PARAMS_MAX = 255 };

    Decl* params[PARAMS_MAX];
    Decl* d  = decl_new(m, D_FN);
    d->name  = name(m);
    d->attrs = a;
    want(m, '(');
    while (!is(m, ')')) {
        Attrs* pa = attributes(m, AT_ANY_IO);
        Decl* p   = decl_new(m, D_PARAM);
        p->attrs  = pa;
        p->name   = name(m);
        want(m, ':');
        p->type = templated_name(m);
        if (d->nparams == PARAMS_MAX)
            wgsl_fail(m, p->tok, "too many parameters");
        params[d->nparams++] = p;
        if (!take(m, ','))
            break;
    }
    want(m, ')');
    d->params = arena_array(&m->mem, Decl*, d->nparams + 1);
    memcpy(d->params, params, d->nparams * sizeof *params);
    if (take(m, OP2('-', '>'))) {
        d->gives_attrs = attributes(m, AT_ANY_IO);
        d->gives_type  = templated_name(m);
    } else if (a->must_use) {
        wgsl_fail(m, d->tok, "a function that gives nothing cannot be must_use");
    }
    d->body = block(m);
    return d;
}

/**
 * Read enable, requires and diagnostic, which stand before everything else.
 * @param m (WgslModule*)
 * @return (void)
 */
static void directives(WgslModule* m) {
    static const char* const known[] = {
        "readonly_and_readwrite_storage_textures", "packed_4x8_integer_dot_product",
        "unrestricted_pointer_parameters", "pointer_composite_access"};
    for (;;) {
        if (take(m, ';'))
            continue;
        if (take_word(m, "diagnostic")) {
            diagnostic(m);
            want(m, ';');
            continue;
        }
        const bool enable = is_word(m, "enable");
        if (!enable && !is_word(m, "requires"))
            return;
        m->at++;
        do {
            const u32 tok = m->at;
            const Str s   = plain_word(m);
            bool ok       = false;
            for (size_t i = 0; !enable && i < ARRAY_LEN(known); i++)
                ok |= str_eq(s, str_c(known[i]));
            if (enable && SAME(s, "f16"))
                ok = m->f16 = m->caps.f16;
            if (enable && SAME(s, "dual_source_blending"))
                ok = m->dual_source = m->caps.dual_source;
            if (enable && SAME(s, "clip_distances"))
                ok = m->clip_distances = m->caps.clip_distances;
            if (!ok)
                wgsl_fail(m, tok, "'" STR_FMT "' is not available", STR_ARG(str_cut(s, 60)));
        } while (take(m, ',') && !is(m, ';'));
        want(m, ';');
    }
}

/**
 * Read one declaration of the module.
 * @param m (WgslModule*)
 * @return (Decl*)
 */
static Decl* global(WgslModule* m) {
    const u32 from = m->at;
    Attrs* a       = attributes(m, UINT32_MAX);
    const u32 fine = is_word(m, "fn")         ? AT_FUNCTION
                     : is_word(m, "var")      ? AT_ANY_BIND
                     : is_word(m, "override") ? AT_ID
                                              : 0;
    m->at          = from;
    attributes(m, fine);
    Decl* d;
    if (take_word(m, "struct"))
        return struct_decl(m);
    if (take_word(m, "fn"))
        return function_decl(m, a);
    if (take_word(m, "alias")) {
        d       = decl_new(m, D_ALIAS);
        d->name = name(m);
        want(m, '=');
        d->type = templated_name(m);
    } else if (take_word(m, "const_assert")) {
        d       = decl_new(m, D_ASSERT);
        d->init = expression(m);
    } else if (take_word(m, "const")) {
        d = value_decl(m, D_CONST);
    } else if (take_word(m, "override")) {
        d = value_decl(m, D_OVERRIDE);
    } else if (take_word(m, "var")) {
        d = value_decl(m, D_VAR);
    } else {
        wgsl_fail(m, m->at, "expected a declaration");
    }
    d->attrs = a;
    want(m, ';');
    return d;
}

/**
 * Read the whole module.
 * @param m (WgslModule*)
 * @return (void)
 */
void wgsl_parse_all(WgslModule* m) {
    directives(m);
    while (cur(m)->kind != TOK_END) {
        if (take(m, ';'))
            continue;
        Decl* d = global(m);
        if (d->kind != D_ASSERT) {
            if (map_has(&m->names, d->name))
                wgsl_fail(m, d->tok, "'" STR_FMT "' is declared twice",
                          STR_ARG(str_cut(d->name, 60)));
            map_set(&m->names, d->name, d);
        }
        vec_push(&m->decls, d);
    }
}
