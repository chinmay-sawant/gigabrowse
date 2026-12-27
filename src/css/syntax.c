#include "syntax.h"
#include <math.h>
#include <stdio.h>

enum { C_IDS = 1, C_ID = 2, C_NL = 4, C_WS = 8, C_HEX = 16, C_DIG = 32 };

static u8 cls[256];

/**
 * Fill the character class table before main() runs.
 * @return (void)
 */
__attribute__((constructor)) static void init_classes(void) {
    for (int c = 0; c < 256; c++) {
        u8 v = 0;
        if (ch_alpha(c) || c == '_' || c >= 0x80 || c == 0)
            v |= C_IDS | C_ID;
        if (ch_digit(c))
            v |= C_ID | C_DIG;
        if (c == '-')
            v |= C_ID;
        if (ch_hex(c) >= 0)
            v |= C_HEX;
        if (c == '\n' || c == '\r' || c == '\f')
            v |= C_NL;
        if (ch_ws(c))
            v |= C_WS;
        cls[c] = v;
    }
}

#define IS(c, k) ((c) >= 0 && (cls[(u8)(c)] & (k)))

/**
 * Report whether a byte can be part of an identifier.
 * @param c (int)
 * @return (bool)
 */
bool css_ident_char(int c) { return IS(c, C_ID); }

/**
 * Make a lexer over `src`, which must outlive the tokens; escaped text goes to the arena.
 * @param src (Str)
 * @param arena (Arena*)
 * @return (Lex)
 */
Lex lex_new(Str src, Arena* arena) {
    if (src.n > UINT32_MAX - 16)
        src.n = UINT32_MAX - 16;
    return (Lex){.base = src.p, .p = src.p, .end = src.p + src.n, .arena = arena};
}

/**
 * Return the byte at offset `i` from the read position, or -1 past the end.
 * @param l (const Lex*)
 * @param i (ptrdiff_t)
 * @return (int)
 */
static inline int at(const Lex* l, ptrdiff_t i) { return l->end - l->p > i ? (u8)l->p[i] : -1; }

/**
 * Report whether two characters start a valid escape.
 * @param a (int)
 * @param b (int)
 * @return (bool)
 */
static bool valid_escape(int a, int b) { return a == '\\' && b >= 0 && !IS(b, C_NL); }

/**
 * Report whether an escape starts at offset `i`; inside a name a final `\` is one too.
 * @param l (const Lex*)
 * @param i (ptrdiff_t)
 * @return (bool)
 */
static bool escape_at(const Lex* l, ptrdiff_t i) {
    return at(l, i) == '\\' && !IS(at(l, i + 1), C_NL);
}

/**
 * Report whether an identifier starts at offset `i`.
 * @param l (const Lex*)
 * @param i (ptrdiff_t)
 * @return (bool)
 */
static bool starts_ident(const Lex* l, ptrdiff_t i) {
    int c = at(l, i);
    if (c == '-') {
        int d = at(l, i + 1);
        return d == '-' || IS(d, C_IDS) || (d == '\\' && valid_escape(d, at(l, i + 2)));
    }
    return IS(c, C_IDS) || valid_escape(c, at(l, i + 1));
}

/**
 * Report whether a number starts at the read position.
 * @param l (const Lex*)
 * @return (bool)
 */
static bool starts_number(const Lex* l) {
    int c = at(l, 0);
    if (c == '+' || c == '-')
        return ch_digit(at(l, 1)) || (at(l, 1) == '.' && ch_digit(at(l, 2)));
    if (c == '.')
        return ch_digit(at(l, 1));
    return ch_digit(c);
}

/**
 * Skip comments; an unclosed one runs to the end.
 * @param l (Lex*)
 * @return (void)
 */
static void skip_comments(Lex* l) {
    while (at(l, 0) == '/' && at(l, 1) == '*') {
        const char* q = memmem(l->p + 2, (size_t)(l->end - l->p - 2), "*/", 2);
        l->p          = q ? q + 2 : l->end;
    }
}

/**
 * p is just past the backslash
 * @param l (Lex*)
 * @return (u32)
 */
static u32 take_escape(Lex* l) {
    int c = at(l, 0);
    if (c < 0)
        return CP_BAD;
    if (IS(c, C_HEX)) {
        u32 v = 0;
        for (int i = 0; i < 6 && IS(at(l, 0), C_HEX); i++)
            v = v * 16 + (u32)ch_hex((u8)*l->p++);
        if (at(l, 0) == '\r' && at(l, 1) == '\n')
            l->p += 2;
        else if (IS(at(l, 0), C_WS))
            l->p++;
        return v == 0 || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF) ? CP_BAD : v;
    }
    u32 cp = utf8_next(&l->p, l->end);
    return cp ? cp : CP_BAD;
}

/**
 * Move a buffer's content into the lexer's arena, freeing the buffer.
 * @param l (Lex*)
 * @param b (Buf*)
 * @return (Str)
 */
static Str keep(Lex* l, Buf* b) {
    Str s = arena_str(l->arena, buf_str(b));
    buf_free(b);
    return s;
}

/**
 * Consume an identifier; the text is borrowed from the source unless it has escapes.
 * @param l (Lex*)
 * @return (Str)
 */
static Str take_ident(Lex* l) {
    const char* s = l->p;
    while (l->p < l->end && (cls[(u8)*l->p] & C_ID) && *l->p)
        l->p++;
    if (l->p >= l->end || (*l->p && !escape_at(l, 0)))
        return str_n(s, (size_t)(l->p - s));
    Buf b = {0};
    buf_put(&b, s, (size_t)(l->p - s));
    for (;;) {
        int c = at(l, 0);
        if (c == 0) {
            l->p++;
            buf_put_cp(&b, CP_BAD);
        } else if (IS(c, C_ID))
            buf_putc(&b, *l->p++);
        else if (c == '\\' && escape_at(l, 0)) {
            l->p++;
            buf_put_cp(&b, take_escape(l));
        } else
            break;
    }
    return keep(l, &b);
}

/**
 * Consume a number, noting in `flags` whether it is an integer or has a sign.
 * @param l (Lex*)
 * @param flags (u8*)
 * @return (f64)
 */
static f64 take_number(Lex* l, u8* flags) {
    static const f64 p10[] = {1,    1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                              1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                              1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    const char* s          = l->p;
    bool neg = false, isint = true;
    if (*l->p == '+' || *l->p == '-') {
        neg = *l->p++ == '-';
        *flags |= TF_SIGN;
    }
    u64 m  = 0;
    int nd = 0, exp = 0;
    for (; ch_digit(at(l, 0)); l->p++) {
        if (nd < 18) {
            m = m * 10 + (u64)(*l->p - '0');
            if (m)
                nd++;
        } else
            exp++;
    }
    if (at(l, 0) == '.' && ch_digit(at(l, 1))) {
        isint = false;
        l->p++;
        for (; ch_digit(at(l, 0)); l->p++)
            if (nd < 18) {
                m = m * 10 + (u64)(*l->p - '0');
                if (m)
                    nd++;
                exp--;
            }
    }
    int c = at(l, 0), sg = 0;
    if ((c == 'e' || c == 'E') &&
        (ch_digit(at(l, 1)) || (((sg = at(l, 1)) == '+' || sg == '-') && ch_digit(at(l, 2))))) {
        isint = false;
        l->p += sg == '+' || sg == '-' ? 2 : 1;
        int e = 0;
        for (; ch_digit(at(l, 0)); l->p++)
            if (e < 100000)
                e = e * 10 + (*l->p - '0');
        exp += sg == '-' ? -e : e;
    }
    if (isint)
        *flags |= TF_INT;
    f64 v;
    if (m <= (1ull << 53) && exp >= -22 && exp <= 22)
        v = exp < 0 ? (f64)m / p10[-exp] : (f64)m * p10[exp];
    else {
        size_t n = (size_t)(l->p - s);
        char tmp[64], *q = n < sizeof tmp ? tmp : xmalloc(n + 1);
        memcpy(q, s, n);
        q[n] = 0;
        v    = fabs(strtod(q, NULL));
        if (q != tmp)
            free(q);
    }
    return neg ? -v : v;
}

/**
 * Consume a quoted string; a newline in it makes a TK_BADSTR.
 * @param l (Lex*)
 * @param t (Tok*)
 * @return (void)
 */
static void take_string(Lex* l, Tok* t) {
    char quote    = *l->p++;
    const char* s = l->p;
    t->type       = TK_STR;
    while (l->p < l->end && *l->p != quote && *l->p != '\\' && *l->p && !(cls[(u8)*l->p] & C_NL))
        l->p++;
    if (l->p < l->end && *l->p == quote) {
        t->s = str_n(s, (size_t)(l->p - s));
        l->p++;
        return;
    }
    Buf b = {0};
    buf_put(&b, s, (size_t)(l->p - s));
    for (;;) {
        int c = at(l, 0);
        if (c < 0) {
            t->flags |= TF_EOF;
            break;
        }
        if (c == quote) {
            l->p++;
            break;
        }
        if (IS(c, C_NL)) {
            t->type = TK_BADSTR;
            break;
        }
        l->p++;
        if (c == 0)
            buf_put_cp(&b, CP_BAD);
        else if (c != '\\')
            buf_putc(&b, (char)c);
        else if (at(l, 0) < 0)
            continue;
        else if (at(l, 0) == '\r' && at(l, 1) == '\n')
            l->p += 2;
        else if (IS(at(l, 0), C_NL))
            l->p++;
        else
            buf_put_cp(&b, take_escape(l));
    }
    t->s = keep(l, &b);
}

/**
 * Consume the rest of an unquoted url(); bad content makes a TK_BADURL.
 * @param l (Lex*)
 * @param t (Tok*)
 * @return (void)
 */
static void take_url(Lex* l, Tok* t) {
    t->type = TK_URL;
    while (IS(at(l, 0), C_WS))
        l->p++;
    const char* s = l->p;
    Buf b         = {0};
    bool copied   = false;
    for (;;) {
        int c = at(l, 0);
        if (c < 0 || c == ')' || IS(c, C_WS)) {
            t->s = copied ? keep(l, &b) : str_n(s, (size_t)(l->p - s));
            while (IS(at(l, 0), C_WS))
                l->p++;
            if (at(l, 0) < 0) {
                t->flags |= TF_EOF;
                return;
            }
            if (at(l, 0) == ')') {
                l->p++;
                return;
            }
            break;
        }
        if (c == '"' || c == '\'' || c == '(' || (c && c < 0x20) || c == 0x7F ||
            (c == '\\' && at(l, 1) >= 0 && !valid_escape(c, at(l, 1)))) {
            buf_free(&b);
            break;
        }
        if ((c == '\\' || c == 0) && !copied) {
            copied = true;
            buf_put(&b, s, (size_t)(l->p - s));
        }
        l->p++;
        if (c == '\\')
            buf_put_cp(&b, take_escape(l));
        else if (c == 0)
            buf_put_cp(&b, CP_BAD);
        else if (copied)
            buf_putc(&b, (char)c);
    }
    t->type = TK_BADURL;
    while (l->p < l->end) {
        int c = (u8)*l->p++;
        if (c == ')')
            return;
        if (valid_escape(c, at(l, 0)))
            take_escape(l);
    }
}

/**
 * Consume a unicode-range such as U+0-7F or U+4??; false when there is none.
 * @param l (Lex*)
 * @param t (Tok*)
 * @return (bool)
 */
static bool take_urange(Lex* l, Tok* t) {
    if (at(l, 1) != '+' || !(IS(at(l, 2), C_HEX) || at(l, 2) == '?'))
        return false;
    l->p += 2;
    u32 a = 0, b;
    int n = 0, q = 0;
    for (; n < 6 && IS(at(l, 0), C_HEX); n++)
        a = a * 16 + (u32)ch_hex((u8)*l->p++);
    b = a;
    for (; n + q < 6 && at(l, 0) == '?'; q++) {
        a = a * 16;
        b = b * 16 + 15;
        l->p++;
    }
    if (!q && at(l, 0) == '-' && IS(at(l, 1), C_HEX)) {
        l->p++;
        b = 0;
        for (n = 0; n < 6 && IS(at(l, 0), C_HEX); n++)
            b = b * 16 + (u32)ch_hex((u8)*l->p++);
    }
    t->type  = TK_URANGE;
    t->num   = a;
    t->match = b;
    return true;
}

/**
 * Read the next token by css-syntax-3, skipping comments; TK_EOF at the end.
 * @param l (Lex*)
 * @param t (Tok*)
 * @return (void)
 */
void css_lex_next(Lex* l, Tok* t) {
    *t = (Tok){0};
    skip_comments(l);
    t->start = (u32)(l->p - l->base);
    int c    = at(l, 0);
    if (c < 0) {
        t->type = TK_EOF;
        t->end  = t->start;
        return;
    }
    const char* s = l->p;
    switch (c) {
    case ' ':
    case '\t':
    case '\n':
    case '\r':
    case '\f':
        while (IS(at(l, 0), C_WS))
            l->p++;
        t->type = TK_WS;
        break;
    case '"':
    case '\'':
        take_string(l, t);
        break;
    case '#':
        if (IS(at(l, 1), C_ID) || valid_escape(at(l, 1), at(l, 2))) {
            l->p++;
            if (starts_ident(l, 0))
                t->flags |= TF_ID;
            t->type = TK_HASH;
            t->s    = take_ident(l);
        } else
            goto delim;
        break;
    case '@':
        if (!starts_ident(l, 1))
            goto delim;
        l->p++;
        t->type = TK_AT;
        t->s    = take_ident(l);
        break;
    case '(':
        t->type = TK_LPAREN;
        l->p++;
        break;
    case ')':
        t->type = TK_RPAREN;
        l->p++;
        break;
    case '[':
        t->type = TK_LBRACK;
        l->p++;
        break;
    case ']':
        t->type = TK_RBRACK;
        l->p++;
        break;
    case '{':
        t->type = TK_LBRACE;
        l->p++;
        break;
    case '}':
        t->type = TK_RBRACE;
        l->p++;
        break;
    case ',':
        t->type = TK_COMMA;
        l->p++;
        break;
    case ':':
        t->type = TK_COLON;
        l->p++;
        break;
    case ';':
        t->type = TK_SEMI;
        l->p++;
        break;
    case '<':
        if (at(l, 1) != '!' || at(l, 2) != '-' || at(l, 3) != '-')
            goto delim;
        t->type = TK_CDO;
        l->p += 4;
        break;
    default:
        if (ch_digit(c) || ((c == '+' || c == '-' || c == '.') && starts_number(l))) {
            t->num = take_number(l, &t->flags);
            if (at(l, 0) == '%') {
                l->p++;
                t->type = TK_PCT;
            } else if (starts_ident(l, 0)) {
                t->type = TK_DIM;
                t->s    = take_ident(l);
            } else
                t->type = TK_NUM;
            break;
        }
        if (c == '-' && at(l, 1) == '-' && at(l, 2) == '>') {
            t->type = TK_CDC;
            l->p += 3;
            break;
        }
        if (l->urange && (c == 'u' || c == 'U') && take_urange(l, t))
            break;
        if (starts_ident(l, 0)) {
            t->s = take_ident(l);
            if (at(l, 0) != '(') {
                t->type = TK_IDENT;
                break;
            }
            l->p++;
            t->type = TK_FUNC;
            if (t->s.n == 3 && str_ieq(t->s, S("url"))) {
                ptrdiff_t i = 0;
                while (IS(at(l, i), C_WS))
                    i++;
                if (at(l, i) != '"' && at(l, i) != '\'')
                    take_url(l, t);
            }
            break;
        }
    delim:
        t->type = TK_DELIM;
        if (c == 0) {
            l->p++;
            t->s = S("\xEF\xBF\xBD");
            break;
        }
        utf8_next(&l->p, l->end);
        t->s = str_n(s, (size_t)(l->p - s));
    }
    t->end = (u32)(l->p - l->base);
}

/**
 * Set keyword ids and link brackets; an unclosed one matches the end of the list.
 * @param t (Toks*)
 * @return (void)
 */
void toks_link(Toks* t) {
    VEC(u32) st = {0};
    for (u32 i = 0; i < t->n; i++) {
        Tok* k = &t->p[i];
        if (k->type == TK_IDENT || k->type == TK_FUNC)
            k->kw = kw_id(k->s);
        switch (k->type) {
        case TK_FUNC:
        case TK_LPAREN:
        case TK_LBRACK:
        case TK_LBRACE:
            k->match = (u32)t->n;
            vec_push(&st, i);
            break;
        case TK_RPAREN:
        case TK_RBRACK:
        case TK_RBRACE:
            if (st.n) {
                u8 o = t->p[vec_last(&st)].type;
                if (k->type == (o == TK_FUNC || o == TK_LPAREN ? TK_RPAREN
                                : o == TK_LBRACK               ? TK_RBRACK
                                                               : TK_RBRACE))
                    t->p[vec_pop(&st)].match = i;
            }
            break;
        default:
            break;
        }
    }
    vec_free(&st);
}

/**
 * Append all tokens of a string and link them; dropped whitespace is noted in the flags.
 * @param src (Str)
 * @param arena (Arena*)
 * @param keep_ws (bool)
 * @param out (Toks*)
 * @return (void)
 */
void toks_collect(Str src, Arena* arena, bool keep_ws, Toks* out) {
    Lex l   = lex_new(src, arena);
    bool ws = false;
    for (Tok t;;) {
        css_lex_next(&l, &t);
        if (t.type == TK_EOF)
            break;
        if (t.type == TK_WS && !keep_ws) {
            ws = true;
            continue;
        }
        if (ws) {
            t.flags |= TF_WS_BEFORE;
            ws = false;
        }
        vec_push(out, t);
    }
    toks_link(out);
}

/**
 * Start parsing rules and declarations of `src`; end with syn_free().
 * @param src (Str)
 * @param arena (Arena*)
 * @return (Syn)
 */
Syn syn_new(Str src, Arena* arena) { return (Syn){.lex = lex_new(src, arena)}; }

/**
 * Free the tokens of the current declaration.
 * @param s (Syn*)
 * @return (void)
 */
void syn_free(Syn* s) { vec_free(&s->value); }

/**
 * t opened a bracket: skip to its partner. Mismatched closers inside are ignored, as the spec says.
 * @param l (Lex*)
 * @param open (u8)
 * @return (void)
 */
static void skip_balanced(Lex* l, u8 open) {
    VEC(u8) st = {0};
#define CLOSER(o) ((o) == TK_LBRACE ? TK_RBRACE : (o) == TK_LBRACK ? TK_RBRACK : TK_RPAREN)
    vec_push(&st, CLOSER(open));
    for (Tok t; st.n;) {
        css_lex_next(l, &t);
        if (t.type == TK_EOF)
            break;
        if (t.type == TK_FUNC || t.type == TK_LPAREN || t.type == TK_LBRACK || t.type == TK_LBRACE)
            vec_push(&st, CLOSER(t.type));
        else if (t.type == vec_last(&st))
            st.n--;
    }
    vec_free(&st);
}

/**
 * Skip the block just entered and return its content without the closing brace.
 * @param s (Syn*)
 * @return (Str)
 */
Str syn_skip_block(Syn* s) {
    const char* a = s->lex.p;
    skip_balanced(&s->lex, TK_LBRACE);
    const char* b = s->lex.p;
    if (b > a && b[-1] == '}')
        b--;
    return str_n(a, (size_t)(b - a));
}

/**
 * Report whether a token type opens a block.
 * @param t (u8)
 * @return (bool)
 */
static bool opens(u8 t) {
    return t == TK_FUNC || t == TK_LPAREN || t == TK_LBRACK || t == TK_LBRACE;
}

/**
 * Return the source text between two offsets, trimmed.
 * @param s (const Syn*)
 * @param a (u32)
 * @param b (u32)
 * @return (Str)
 */
static Str range(const Syn* s, u32 a, u32 b) {
    return str_trim(str_n(s->lex.base + a, b > a ? b - a : 0));
}

/**
 * Consumes a declaration's value up to `;`, the block's `}` or EOF. Returns false when it cannot be
 * a declaration.
 * @param s (Syn*)
 * @param nested (bool)
 * @param custom (bool)
 * @return (bool)
 */
static bool take_decl_value(Syn* s, bool nested, bool custom) {
    Lex* l     = &s->lex;
    s->value.n = 0;
    s->has_var = s->bad = s->important = false;
    bool ws = false, ok = true;
    VEC(u8) st = {0};
    u32 a = (u32)(l->p - l->base), b = a;
    for (Tok t;;) {
        const char* before = l->p;
        css_lex_next(l, &t);
        if (t.type == TK_EOF) {
            b = t.start;
            break;
        }
        if (t.type == TK_WS) {
            ws = true;
            continue;
        }
        if (!st.n) {
            if (t.type == TK_SEMI) {
                b = t.start;
                break;
            }
            if (t.type == TK_RBRACE && nested) {
                b    = t.start;
                l->p = before;
                break;
            }
            if (t.type == TK_LBRACE && !custom) {
                ok = false;
                break;
            }
        }
        if (opens(t.type)) {
            vec_push(&st, CLOSER(t.type));
            if (t.type == TK_FUNC && t.s.n >= 3 && t.s.n <= 4 &&
                (str_ieq(t.s, S("var")) || str_ieq(t.s, S("env")) || str_ieq(t.s, S("attr"))))
                s->has_var = true;
        } else if (t.type == TK_RPAREN || t.type == TK_RBRACK || t.type == TK_RBRACE) {
            if (st.n && vec_last(&st) == t.type)
                st.n--;
            else
                s->bad = true;
        } else if (t.type == TK_BADSTR || t.type == TK_BADURL)
            s->bad = true;
        if (ws) {
            t.flags |= TF_WS_BEFORE;
            ws = false;
        }
        vec_push(&s->value, t);
    }
    vec_free(&st);
    if (!ok)
        return false;
    size_t n = s->value.n;
    if (n >= 2 && s->value.p[n - 1].type == TK_IDENT && s->value.p[n - 2].type == TK_DELIM &&
        s->value.p[n - 2].s.p[0] == '!' && str_ieq(s->value.p[n - 1].s, S("important"))) {
        s->important = true;
        b            = s->value.p[n - 2].start;
        s->value.n   = n - 2;
    }
    s->value_text = range(s, a, b);
    if (s->value.n) {
        size_t e      = vec_last(&s->value).end;
        s->value_text = range(s, s->value.p[0].start, (u32)e);
    } else
        s->value_text = str_n(l->base + a, 0);
    toks_link(&s->value);
    return true;
}

/**
 * Skip to after the next semicolon, or to the closing brace of the block if nested.
 * @param s (Syn*)
 * @param nested (bool)
 * @return (void)
 */
static void skip_bad_decl(Syn* s, bool nested) {
    Lex* l = &s->lex;
    for (Tok t;;) {
        const char* before = l->p;
        css_lex_next(l, &t);
        if (t.type == TK_EOF || t.type == TK_SEMI)
            return;
        if (t.type == TK_RBRACE && nested) {
            l->p = before;
            return;
        }
        if (opens(t.type))
            skip_balanced(l, t.type);
    }
}

/**
 * Read the prelude of an at-rule; s->has_block tells whether a block follows.
 * @param s (Syn*)
 * @param nested (bool)
 * @param name (Str)
 * @return (SynItem)
 */
static SynItem take_at_rule(Syn* s, bool nested, Str name) {
    Lex* l       = &s->lex;
    u32 a        = (u32)(l->p - l->base);
    s->name      = name;
    s->has_block = false;
    for (Tok t;;) {
        const char* before = l->p;
        css_lex_next(l, &t);
        if (t.type == TK_LBRACE)
            s->has_block = true;
        else if (t.type == TK_RBRACE && nested)
            l->p = before;
        else if (t.type != TK_EOF && t.type != TK_SEMI) {
            if (opens(t.type))
                skip_balanced(l, t.type);
            continue;
        }
        s->prelude = range(s, a, t.start);
        return SYN_AT;
    }
}

/**
 * Read the prelude of a qualified rule up to its brace; SYN_ERROR when it is not a rule.
 * @param s (Syn*)
 * @param nested (bool)
 * @return (SynItem)
 */
static SynItem take_rule(Syn* s, bool nested) {
    Lex* l      = &s->lex;
    u32 a       = (u32)(l->p - l->base);
    int n       = 0;
    bool dashed = false, custom = false;
    for (Tok t;;) {
        const char* before = l->p;
        css_lex_next(l, &t);
        if (t.type == TK_EOF)
            return SYN_ERROR;
        if (t.type == TK_SEMI && nested)
            return SYN_ERROR;
        if (t.type == TK_RBRACE && nested) {
            l->p = before;
            return SYN_ERROR;
        }
        if (t.type == TK_LBRACE) {
            if (custom) {
                if (nested) {
                    skip_balanced(l, TK_LBRACE);
                    skip_bad_decl(s, true);
                } else
                    skip_balanced(l, TK_LBRACE);
                return SYN_ERROR;
            }
            s->prelude   = range(s, a, t.start);
            s->has_block = true;
            return SYN_RULE;
        }
        if (t.type != TK_WS) {
            if (n == 0)
                dashed = t.type == TK_IDENT && str_starts(t.s, S("--"));
            if (n == 1)
                custom = dashed && t.type == TK_COLON;
            n++;
        }
        if (opens(t.type))
            skip_balanced(l, t.type);
    }
}

/**
 * Read the next declaration or rule; the caller must parse or skip the block of a rule.
 * @param s (Syn*)
 * @param mode (SynMode)
 * @return (SynItem)
 */
SynItem syn_next(Syn* s, SynMode mode) {
    Lex* l      = &s->lex;
    bool nested = mode != SYN_TOP;
    for (Tok t;;) {
        const char* start = l->p;
        css_lex_next(l, &t);
        if (t.type == TK_WS || (t.type == TK_SEMI && nested))
            continue;
        if (s->bare && (t.type == TK_RBRACE || t.type == TK_LBRACE)) {
            l->p = start;
            skip_bad_decl(s, false);
            continue;
        }
        if (t.type == TK_EOF || (t.type == TK_RBRACE && nested))
            return SYN_END;
        if ((t.type == TK_CDO || t.type == TK_CDC) && mode == SYN_TOP)
            continue;
        if (t.type == TK_AT)
            return take_at_rule(s, nested, t.s);
        if (mode == SYN_BLOCK_DECLS && t.type == TK_IDENT) {
            Tok u;
            do
                css_lex_next(l, &u);
            while (u.type == TK_WS);
            if (u.type == TK_COLON) {
                bool custom = str_starts(t.s, S("--"));
                s->name     = t.s;
                if (take_decl_value(s, !s->bare, custom || str_ieq(s->name, S("initial-value"))))
                    return SYN_DECL;
            }
        }
        l->p = start;
        return take_rule(s, nested);
    }
}

/**
 * Append an identifier, escaped as CSSOM asks.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
void css_put_ident(Buf* b, Str s) {
    const char *p = s.p, *e = s.p + s.n;
    for (size_t i = 0; p < e; i++) {
        const char* q = p;
        u32 c         = utf8_next(&p, e);
        if (c == 0)
            buf_put_cp(b, CP_BAD);
        else if (c < 0x20 || c == 0x7F ||
                 (c >= '0' && c <= '9' && (i == 0 || (i == 1 && s.p[0] == '-'))))
            buf_printf(b, "\\%x ", c);
        else if (c == '-' && s.n == 1)
            buf_puts(b, S("\\-"));
        else if (c >= 0x80 || c == '-' || c == '_' || ch_digit((int)c) || ch_alpha((int)c))
            buf_put(b, q, (size_t)(p - q));
        else {
            buf_putc(b, '\\');
            buf_putc(b, (char)c);
        }
    }
}

/**
 * Append an identifier, escaped as CSS.escape() does.
 * @param s (Str)
 * @param b (Buf*)
 * @return (void)
 */
void css_escape_ident(Str s, Buf* b) { css_put_ident(b, s); }

/**
 * Append a double-quoted string, escaped as CSSOM asks.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
void css_put_string(Buf* b, Str s) {
    buf_putc(b, '"');
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        if (!c)
            buf_put_cp(b, CP_BAD);
        else if (c < 0x20 || c == 0x7F)
            buf_printf(b, "\\%x ", c);
        else {
            if (c == '"' || c == '\\')
                buf_putc(b, '\\');
            buf_putc(b, (char)c);
        }
    }
    buf_putc(b, '"');
}

/**
 * Append a number with at most six decimals and no trailing zeros.
 * @param b (Buf*)
 * @param v (f64)
 * @return (void)
 */
void css_put_num(Buf* b, f64 v) {
    if (isnan(v)) {
        buf_puts(b, S("NaN"));
        return;
    }
    if (isinf(v)) {
        buf_puts(b, v < 0 ? S("-infinity") : S("infinity"));
        return;
    }
    if (fabs(v) < 1e15 && v == (f64)(i64)v) {
        buf_printf(b, "%lld", (long long)v);
        return;
    }
    char t[400];
    f64 av     = fabs(v);
    int digits = av >= 1e6 ? 0 : av >= 1 ? 5 - (int)floor(log10(av)) : 6;
    int n      = snprintf(t, sizeof t, "%.*f", CLAMP(digits, 0, 6), v);
    if (memchr(t, '.', (size_t)n)) {
        while (t[n - 1] == '0')
            n--;
        if (t[n - 1] == '.')
            n--;
    }
    if (n == 2 && t[0] == '-' && t[1] == '0') {
        t[0] = '0';
        n    = 1;
    }
    buf_put(b, t, (size_t)n);
}
