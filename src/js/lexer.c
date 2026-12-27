#include "parser.h"
#include <ctype.h>
#include <stdarg.h>

/**
 * Report a syntax error at a source offset and leave the parser by longjmp; the first error wins.
 * @param P (Parser*)
 * @param pos (u32)
 * @param fmt (const char*)
 * @return (void)
 */
void perr(Parser* P, u32 pos, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(P->err, sizeof P->err, fmt, ap);
    va_end(ap);
    P->err_pos = pos;
    longjmp(P->jb, 1);
}

/**
 * Return the source spelling of a punctuator or keyword token, or "" for other tokens.
 * @param t (int)
 * @return (const char*)
 */
const char* tok_name(int t) {
    static const char* const names[] = {
#define X(n, s) [TK_##n] = s,
        PUNCTS(X)
#undef X
    };
    static const char* const kws[] = {
#define Y(n, s) [A_##n] = s,
        KEYWORDS(Y)
#undef Y
    };
    return t >= TK_KW ? kws[t - TK_KW] : t < (int)ARRAY_LEN(names) && names[t] ? names[t] : "";
}

/**
 * Return the source text of the current token, borrowed from the source.
 * @param P (Parser*)
 * @return (Str)
 */
Str tok_text(Parser* P) { return str_n(P->src + P->tok.pos, P->tok.end - P->tok.pos); }

/**
 * Report the current token as unexpected, in the wording that scripts expect for its kind; does not
 * return.
 * @param P (Parser*)
 * @return (void)
 */
void perr_tok(Parser* P) {
    Token* t = &P->tok;
    Str s    = tok_text(P);
    if (s.n > 60)
        s.n = 60;
    switch (t->type) {
    case TK_EOF:
        perr(P, t->pos, "Unexpected end of input");
    case TK_NUM:
    case TK_BIGINT:
        perr(P, t->pos, "Unexpected number");
    case TK_STR:
        perr(P, t->pos, "Unexpected string");
    case TK_TEMPLATE:
        perr(P, t->pos, "Unexpected template string");
    case TK_IDENT:
        if (P->strict && t->kw >= A_yield_ && t->kw != A_await_)
            perr(P, t->pos, "Unexpected strict mode reserved word");
        perr(P, t->pos, "Unexpected identifier '" STR_FMT "'", STR_ARG(s));
    default:
        perr(P, t->pos, "Unexpected token '" STR_FMT "'", STR_ARG(s));
    }
}

/**
 * Tell whether U+2028 or U+2029 starts at p, in UTF-8.
 * @param p (const char*)
 * @param e (const char*)
 * @return (bool)
 */
static bool is_ls_ps(const char* p, const char* e) {
    return e - p >= 3 && (u8)p[0] == 0xE2 && (u8)p[1] == 0x80 && ((u8)p[2] & 0xFE) == 0xA8;
}

/**
 * Tell whether a code point is an IdentifierStartChar.
 * @param c (u32)
 * @return (bool)
 */
static bool id_start(u32 c) {
    return c < 128 ? ch_alpha((int)c) || c == '$' || c == '_' : uc_id_start(c);
}

/**
 * Tell whether a code point is an IdentifierPartChar, joiners included.
 * @param c (u32)
 * @return (bool)
 */
static bool id_part(u32 c) {
    return c < 128 ? ch_alpha((int)c) || ch_digit((int)c) || c == '$' || c == '_'
                   : uc_id_continue(c) || c == 0x200C || c == 0x200D;
}

/**
 * Advance to the next line terminator, which is left unread, or to the end.
 * @param P (Parser*)
 * @return (void)
 */
static void skip_line(Parser* P) {
    while (P->p < P->end && *P->p != '\n' && *P->p != '\r' && !is_ls_ps(P->p, P->end))
        P->p++;
}

/**
 * `//# sourceURL=name`: the last one names the script in stack traces.
 * @param P (Parser*)
 * @param p (const char*)
 * @return (void)
 */
static void source_url(Parser* P, const char* p) {
    static const char key[] = "sourceURL=";
    const char* e           = P->p;
    if (*p != ' ' && *p != '\t')
        return;
    while (p < e && (*p == ' ' || *p == '\t'))
        p++;
    if (e - p < (ptrdiff_t)sizeof key || memcmp(p, key, sizeof key - 1))
        return;
    p += sizeof key - 1;
    while (p < e && (*p == ' ' || *p == '\t'))
        p++;
    while (e > p && (e[-1] == ' ' || e[-1] == '\t'))
        e--;
    for (const char* q = p; q < e; q++)
        if (*q == ' ' || *q == '\t' || *q == '"' || *q == '\'')
            return;
    Str* u = &P->script->source_url;
    if (p == e || (u->n == (size_t)(e - p) && !memcmp(u->p, p, u->n)))
        return;
    free((char*)u->p);
    *u = (Str){str_dupz(str_n(p, (size_t)(e - p))), (size_t)(e - p)};
}

/**
 * Skip a comment at the current position, HTML-like ones in scripts included; false if none.
 * @param P (Parser*)
 * @param nl (bool*)
 * @return (bool)
 */
static bool skip_comment(Parser* P, bool* nl) {
    const char* p = P->p;
    size_t left   = (size_t)(P->end - p);
    if (left >= 2 && p[0] == '/' && p[1] == '/') {
        P->p += 2;
        skip_line(P);
        if (P->p - p > 14 && (p[2] == '#' || p[2] == '@'))
            source_url(P, p + 3);
        return true;
    }
    if (left >= 2 && p[0] == '/' && p[1] == '*') {
        const char* q = p + 2;
        for (;; q++) {
            if (q + 1 >= P->end)
                perr(P, (u32)(p - P->src), "Invalid or unexpected token");
            if (*q == '*' && q[1] == '/')
                break;
            if (*q == '\n' || *q == '\r' || is_ls_ps(q, P->end))
                *nl = true;
        }
        P->p = q + 2;
        return true;
    }
    if (P->module)
        return false;
    bool open  = left >= 4 && !memcmp(p, "<!--", 4);
    bool close = *nl && left >= 3 && !memcmp(p, "-->", 3);
    if (!open && !close)
        return false;
    P->p += open ? 4 : 3;
    skip_line(P);
    return true;
}

/**
 * Skip white space and comments, HTML-like ones in scripts too; tok.nl tells if a line ended.
 * @param P (Parser*)
 * @return (void)
 */
static void skip_space(Parser* P) {
    bool nl = P->tok.nl;
    while (P->p < P->end) {
        const char* p = P->p;
        u8 c          = (u8)*p;
        if (c == ' ' || c == '\t' || c == 11 || c == 12) {
            P->p++;
            continue;
        }
        if (c == '\n' || c == '\r') {
            nl = true;
            P->p++;
            continue;
        }
        if ((c == '/' || c == '<' || c == '-') && skip_comment(P, &nl))
            continue;
        if (c < 128)
            break;
        u32 cp = utf8_next(&p, P->end);
        if (cp == 0x2028 || cp == 0x2029)
            nl = true;
        else if (cp != 0xFEFF && cp != 0xA0 && (cp <= 0xFF || !uc_white_space(cp)))
            break;
        P->p = p;
    }
    P->tok.nl = nl;
}

/**
 * Read the hex digits after \u, plain or in braces; sets *bad when malformed or too large.
 * @param P (Parser*)
 * @param bad (bool*)
 * @return (u32)
 */
static u32 unicode_escape(Parser* P, bool* bad) {
    u32 v = 0;
    if (P->p < P->end && *P->p == '{') {
        P->p++;
        int n = 0;
        for (; P->p < P->end && ch_hex((u8)*P->p) >= 0; P->p++, n++) {
            v = v * 16 + (u32)ch_hex((u8)*P->p);
            if (v > 0x10FFFF) {
                *bad = true;
                return 0;
            }
        }
        if (!n || P->p >= P->end || *P->p != '}') {
            *bad = true;
            return 0;
        }
        P->p++;
        return v;
    }
    for (int i = 0; i < 4; i++) {
        if (P->p >= P->end || ch_hex((u8)*P->p) < 0) {
            *bad = true;
            return 0;
        }
        v = v * 16 + (u32)ch_hex((u8)*P->p++);
    }
    return v;
}

/**
 * Return the byte offset of the read position in the source.
 * @param P (Parser*)
 * @return (u32)
 */
static u32 pos_of(Parser* P) { return (u32)(P->p - P->src); }

/**
 * Identifier starting at P->p. Fast path for plain ASCII.
 * @param P (Parser*)
 * @param escaped (bool*)
 * @return (JSValue)
 */
static JSValue lex_ident(Parser* P, bool* escaped) {
    const char *s = P->p, *p = s;
    while (p < P->end && (u8)*p < 128 && id_part((u8)*p))
        p++;
    if (p >= P->end || ((u8)*p < 128 && *p != '\\')) {
        P->p = p;
        return vcell(jstr_intern_utf8(P->rt, str_n(s, (size_t)(p - s))));
    }
    Buf b = {0};
    buf_put(&b, s, (size_t)(p - s));
    P->p     = p;
    bool bad = false;
    while (P->p < P->end) {
        u32 c;
        u32 at = pos_of(P);
        if (*P->p == '\\') {
            P->p++;
            if (P->p >= P->end || *P->p != 'u')
                bad = true;
            else {
                P->p++;
                c = unicode_escape(P, &bad);
            }
            *escaped = true;
            if (bad || !(b.n ? id_part(c) : id_start(c))) {
                buf_free(&b);
                perr(P, at, "Invalid Unicode escape sequence");
            }
        } else {
            const char* q = P->p;
            c             = utf8_next(&q, P->end);
            if (!(b.n ? id_part(c) : id_start(c)))
                break;
            P->p = q;
        }
        buf_put_cp(&b, c);
    }
    JSValue v = vcell(jstr_intern_utf8(P->rt, buf_str(&b)));
    buf_free(&b);
    return v;
}

/**
 * Decode an escape that begins with digit c: NUL or, in strings only, a legacy octal one.
 * @param P (Parser*)
 * @param b (StrBuild*)
 * @param c (u8)
 * @param tmpl (bool)
 * @return (bool)
 */
static bool lex_digit_escape(Parser* P, StrBuild* b, u8 c, bool tmpl) {
    Token* t = &P->tok;
    if (c == '0' && !(P->p < P->end && ch_digit((u8)*P->p))) {
        sb_put(b, 0);
        return true;
    }
    if (tmpl)
        return false;
    t->legacy_octal = true;
    if (c >= '8') {
        t->noctal89 = true;
        sb_put(b, c);
        return true;
    }
    u32 v = (u32)(c - '0');
    for (int i = 0;
         i < 2 && P->p < P->end && *P->p >= '0' && *P->p <= '7' && v * 8 + (u32)(*P->p - '0') < 256;
         i++)
        v = v * 8 + (u32)(*P->p++ - '0');
    sb_put(b, v);
    return true;
}

/**
 * Shared by strings and templates. Returns false for an escape that is invalid in templates.
 * @param P (Parser*)
 * @param b (StrBuild*)
 * @param tmpl (bool)
 * @return (bool)
 */
static bool lex_escape(Parser* P, StrBuild* b, bool tmpl) {
    static const char names[] = "ntrbfv", values[] = "\n\t\r\b\f\v";
    u8 c              = (u8)*P->p++;
    const char* named = c ? strchr(names, c) : NULL;
    if (named) {
        sb_put(b, (u8)values[named - names]);
        return true;
    }
    if (ch_digit(c))
        return lex_digit_escape(P, b, c, tmpl);
    switch (c) {
    case '\r':
        if (P->p < P->end && *P->p == '\n')
            P->p++;
        return true;
    case '\n':
        return true;
    case 'x': {
        int h = P->p < P->end ? ch_hex((u8)P->p[0]) : -1,
            l = P->p + 1 < P->end ? ch_hex((u8)P->p[1]) : -1;
        if (h < 0 || l < 0)
            return false;
        P->p += 2;
        sb_put(b, (u32)(h * 16 + l));
        return true;
    }
    case 'u': {
        bool bad = false;
        u32 v    = unicode_escape(P, &bad);
        if (bad)
            return false;
        sb_put_cp(b, v);
        return true;
    }
    default:
        P->p--;
        if (is_ls_ps(P->p, P->end)) {
            P->p += 3;
            return true;
        }
        sb_put_cp(b, utf8_next(&P->p, P->end));
        return true;
    }
}

/**
 * Turn collected code units into a string, interned when short, and free the buffer.
 * @param P (Parser*)
 * @param b (StrBuild*)
 * @return (JSValue)
 */
static JSValue finish_str(Parser* P, StrBuild* b) {
    JSString* s;
    if (b->overflow) {
        sb_free(b);
        perr(P, P->tok.pos, "Invalid string length");
    }
    s = b->wide ? jstr_utf16(P->rt, (u16*)(void*)b->p, b->n) : jstr_latin1(P->rt, b->p, b->n);
    sb_free(b);
    u32 i;
    if (jstr_len(s) < 64 && !jstr_is_index(s, &i))
        s = jstr_atomize(P->rt, s);
    return vcell(s);
}

/**
 * Decode the escape sequence at a backslash in a string literal; frees b before any error.
 * @param P (Parser*)
 * @param b (StrBuild*)
 * @return (void)
 */
static void lex_string_escape(Parser* P, StrBuild* b) {
    u32 at = pos_of(P);
    P->p++;
    if (P->p >= P->end) {
        sb_free(b);
        perr(P, P->tok.pos, "Invalid or unexpected token");
    }
    bool hex      = *P->p == 'x';
    const char* e = P->p + 2;
    if (P->p[0] == 'u' && P->p[1] == '{')
        while (e < P->end && isxdigit((u8)*e))
            e++;
    if (lex_escape(P, b, false))
        return;
    sb_free(b);
    bool too_big = e[-1] != '{' && *e == '}' && e > P->src + at + 3;
    perr(P, at,
         hex       ? "Invalid hexadecimal escape sequence"
         : too_big ? "Undefined Unicode code-point"
                   : "Invalid Unicode escape sequence");
}

/**
 * Read a string literal closed by the quote q into tok.val.
 * @param P (Parser*)
 * @param q (char)
 * @return (void)
 */
static void lex_string(Parser* P, char q) {
    Token* t      = &P->tok;
    const char* s = ++P->p;
    while (P->p < P->end && *P->p != q && *P->p != '\\' && *P->p != '\n' && *P->p != '\r' &&
           (u8)*P->p < 128)
        P->p++;
    t->type = TK_STR;
    if (P->p < P->end && *P->p == q) {
        size_t n = (size_t)(P->p++ - s);
        t->val   = n < 64 ? vcell(jstr_intern_utf8(P->rt, str_n(s, n)))
                          : vcell(jstr_utf8(P->rt, str_n(s, n)));
        return;
    }
    StrBuild b = {0};
    sb_putn(&b, s, (size_t)(P->p - s));
    for (;;) {
        if (P->p >= P->end || *P->p == '\n' || *P->p == '\r') {
            sb_free(&b);
            perr(P, t->pos, "Invalid or unexpected token");
        }
        if (*P->p == q)
            break;
        if (*P->p == '\\')
            lex_string_escape(P, &b);
        else
            sb_put_cp(&b, utf8_next(&P->p, P->end));
    }
    P->p++;
    t->val = finish_str(P, &b);
}

/**
 * Read a template piece up to ` or ${ into tok.val (undefined if badly escaped) and tok.raw.
 * @param P (Parser*)
 * @return (void)
 */
static void lex_template(Parser* P) {
    Token* t        = &P->tok;
    StrBuild cooked = {0}, raw = {0};
    bool valid = true;
    t->type    = TK_TEMPLATE;
    for (;;) {
        if (P->p >= P->end) {
            sb_free(&cooked);
            sb_free(&raw);
            perr(P, t->pos, "Unterminated template literal");
        }
        u8 c = (u8)*P->p;
        if (c == '`') {
            P->p++;
            t->tail = true;
            break;
        }
        if (c == '$' && P->p + 1 < P->end && P->p[1] == '{') {
            P->p += 2;
            t->tail = false;
            break;
        }
        if (c == '\\') {
            const char* s = P->p++;
            if (P->p >= P->end)
                continue;
            if (!lex_escape(P, &cooked, true))
                valid = false;
            while (s < P->p) {
                if (*s == '\r') {
                    sb_put(&raw, '\n');
                    s++;
                    if (s < P->p && *s == '\n')
                        s++;
                    continue;
                }
                sb_put_cp(&raw, utf8_next(&s, P->end));
            }
            continue;
        }
        if (c == '\r') {
            P->p++;
            if (P->p < P->end && *P->p == '\n')
                P->p++;
            sb_put(&cooked, '\n');
            sb_put(&raw, '\n');
            continue;
        }
        u32 cp = utf8_next(&P->p, P->end);
        sb_put_cp(&cooked, cp);
        sb_put_cp(&raw, cp);
    }
    t->raw = finish_str(P, &raw);
    if (valid)
        t->val = finish_str(P, &cooked);
    else {
        sb_free(&cooked);
        t->val = JS_UNDEFINED;
    }
    t->end = pos_of(P);
}

/**
 * Read the current } token again as the continuation of a template literal.
 * @param P (Parser*)
 * @return (void)
 */
void lex_template_tail(Parser* P) {
    P->p      = P->src + P->tok.pos + 1;
    P->tok.nl = false;
    lex_template(P);
}

/**
 * Append digits of a radix to b, dropping numeric separators, whose placement is checked.
 * @param P (Parser*)
 * @param b (Buf*)
 * @param radix (int)
 * @return (void)
 */
static void digits(Parser* P, Buf* b, int radix) {
    bool any = false;
    for (;;) {
        if (P->p >= P->end)
            break;
        char c = *P->p;
        if (c == '_') {
            if (!any || P->p + 1 >= P->end || P->p[-1] == '_' || ch_hex((u8)P->p[1]) < 0 ||
                ch_hex((u8)P->p[1]) >= radix) {
                buf_free(b);
                perr(P, pos_of(P),
                     P->p + 1 < P->end && P->p[1] == '_'
                         ? "Only one underscore is allowed as numeric separator"
                         : "Numeric separators are not allowed at the end of numeric literals");
            }
            P->p++;
            continue;
        }
        int h = ch_hex((u8)c);
        if (h < 0 || h >= radix)
            break;
        any = true;
        buf_putc(b, c);
        P->p++;
    }
}

/**
 * Read the digits of a number with a leading zero into b; true if it is a legacy octal one.
 * @param P (Parser*)
 * @param b (Buf*)
 * @return (bool)
 */
static bool lex_leading_zero(Parser* P, Buf* b) {
    Token* t = &P->tok;
    if (P->p[1] == '_')
        perr(P, t->pos, "Numeric separator can not be used after leading 0.");
    t->legacy_octal = true;
    bool octal      = true;
    while (P->p < P->end && ch_digit((u8)*P->p)) {
        if (*P->p > '7')
            octal = false;
        buf_putc(b, *P->p++);
    }
    if (P->p < P->end && *P->p == '_') {
        buf_free(b);
        perr(P, pos_of(P), "Numeric separator can not be used after leading 0.");
    }
    t->noctal89 = !octal;
    return octal;
}

/**
 * Append the fraction and exponent of a decimal literal to b; false if it has neither.
 * @param P (Parser*)
 * @param b (Buf*)
 * @return (bool)
 */
static bool lex_fraction(Parser* P, Buf* b) {
    bool any = false;
    if (P->p < P->end && *P->p == '.') {
        any = true;
        buf_putc(b, '.');
        P->p++;
        if (P->p < P->end && *P->p == '_') {
            buf_free(b);
            perr(P, pos_of(P), "Numeric separators are not allowed here");
        }
        digits(P, b, 10);
    }
    if (P->p < P->end && (*P->p == 'e' || *P->p == 'E')) {
        any = true;
        buf_putc(b, 'e');
        P->p++;
        if (P->p < P->end && (*P->p == '+' || *P->p == '-'))
            buf_putc(b, *P->p++);
        size_t n = b->n;
        digits(P, b, 10);
        if (b->n == n) {
            buf_free(b);
            perr(P, P->tok.pos, "Invalid or unexpected token");
        }
    }
    return any;
}

/**
 * Reject a digit or identifier directly after a number literal.
 * @param P (Parser*)
 * @return (void)
 */
static void check_number_end(Parser* P) {
    if (P->p >= P->end)
        return;
    const char* q = P->p;
    u32 c         = utf8_next(&q, P->end);
    if (id_start(c) || c == '\\' || (c < 128 && ch_digit((int)c)))
        perr(P, P->tok.pos, "Invalid or unexpected token");
}

/**
 * Read a number or BigInt literal, legacy octal forms included, into tok.num or tok.val.
 * @param P (Parser*)
 * @return (void)
 */
static void lex_number(Parser* P) {
    Token* t = &P->tok;
    Buf b    = {0};
    size_t used;
    bool zero   = *P->p == '0';
    char c1     = P->p + 1 < P->end ? (char)ch_lower((u8)P->p[1]) : 0;
    int radix   = !zero ? 10 : c1 == 'x' ? 16 : c1 == 'o' ? 8 : c1 == 'b' ? 2 : 10;
    bool legacy = zero && (ch_digit((u8)c1) || c1 == '_');
    bool big_ok = !legacy;
    t->type     = TK_NUM;
    if (radix != 10) {
        P->p += 2;
        digits(P, &b, radix);
        if (!b.n)
            perr(P, t->pos, "Invalid or unexpected token");
        t->num = num_parse_radix(b.p, b.n, radix, &used);
    } else if (legacy && lex_leading_zero(P, &b))
        t->num = num_parse_radix(b.p + 1, b.n - 1, 8, &used);
    else {
        if (!legacy)
            digits(P, &b, 10);
        if (lex_fraction(P, &b))
            big_ok = false;
        if (!(big_ok && P->p < P->end && *P->p == 'n'))
            t->num = num_parse(b.p, b.n, false, &used);
    }
    if (big_ok && P->p < P->end && *P->p == 'n') {
        P->p++;
        t->type = TK_BIGINT;
        t->val  = jbig_parse(P->cx, b.p, b.n, radix);
        if (!js_is_bigint(t->val)) {
            js_take_exception(P->cx);
            buf_free(&b);
            perr(P, t->pos, "Maximum BigInt size exceeded");
        }
    }
    buf_free(&b);
    check_number_end(P);
}

/**
 * Read the longest punctuator; return its token kind, or -1 when there is none.
 * @param P (Parser*)
 * @return (int)
 */
static int punct(Parser* P) {
    const char* p = P->p;
    size_t left   = (size_t)(P->end - p);
#define AT(i) ((size_t)(i) < left ? p[i] : 0)
#define RET(n, t)                                                                                  \
    do {                                                                                           \
        P->p += (n);                                                                               \
        return (t);                                                                                \
    } while (0)
    switch (*p) {
    case '{':
        RET(1, TK_LBRACE);
    case '}':
        RET(1, TK_RBRACE);
    case '(':
        RET(1, TK_LPAREN);
    case ')':
        RET(1, TK_RPAREN);
    case '[':
        RET(1, TK_LBRACK);
    case ']':
        RET(1, TK_RBRACK);
    case ';':
        RET(1, TK_SEMI);
    case ',':
        RET(1, TK_COMMA);
    case '~':
        RET(1, TK_BNOT);
    case ':':
        RET(1, TK_COLON);
    case '.':
        if (AT(1) == '.' && AT(2) == '.')
            RET(3, TK_ELLIPSIS);
        RET(1, TK_DOT);
    case '<':
        if (AT(1) == '<') {
            if (AT(2) == '=')
                RET(3, TK_SHL_A);
            RET(2, TK_SHL);
        }
        if (AT(1) == '=')
            RET(2, TK_LE);
        RET(1, TK_LT);
    case '>':
        if (AT(1) == '>') {
            if (AT(2) == '>') {
                if (AT(3) == '=')
                    RET(4, TK_USHR_A);
                RET(3, TK_USHR);
            }
            if (AT(2) == '=')
                RET(3, TK_SHR_A);
            RET(2, TK_SHR);
        }
        if (AT(1) == '=')
            RET(2, TK_GE);
        RET(1, TK_GT);
    case '=':
        if (AT(1) == '=') {
            if (AT(2) == '=')
                RET(3, TK_SEQ);
            RET(2, TK_EQ);
        }
        if (AT(1) == '>')
            RET(2, TK_ARROW);
        RET(1, TK_ASSIGN);
    case '!':
        if (AT(1) == '=') {
            if (AT(2) == '=')
                RET(3, TK_SNE);
            RET(2, TK_NE);
        }
        RET(1, TK_NOT);
    case '+':
        if (AT(1) == '+')
            RET(2, TK_INC);
        if (AT(1) == '=')
            RET(2, TK_ADD_A);
        RET(1, TK_ADD);
    case '-':
        if (AT(1) == '-')
            RET(2, TK_DEC);
        if (AT(1) == '=')
            RET(2, TK_SUB_A);
        RET(1, TK_SUB);
    case '*':
        if (AT(1) == '*') {
            if (AT(2) == '=')
                RET(3, TK_EXP_A);
            RET(2, TK_EXP);
        }
        if (AT(1) == '=')
            RET(2, TK_MUL_A);
        RET(1, TK_MUL);
    case '/':
        if (AT(1) == '=')
            RET(2, TK_DIV_A);
        RET(1, TK_DIV);
    case '%':
        if (AT(1) == '=')
            RET(2, TK_MOD_A);
        RET(1, TK_MOD);
    case '&':
        if (AT(1) == '&') {
            if (AT(2) == '=')
                RET(3, TK_ANDAND_A);
            RET(2, TK_ANDAND);
        }
        if (AT(1) == '=')
            RET(2, TK_BAND_A);
        RET(1, TK_BAND);
    case '|':
        if (AT(1) == '|') {
            if (AT(2) == '=')
                RET(3, TK_OROR_A);
            RET(2, TK_OROR);
        }
        if (AT(1) == '=')
            RET(2, TK_BOR_A);
        RET(1, TK_BOR);
    case '^':
        if (AT(1) == '=')
            RET(2, TK_BXOR_A);
        RET(1, TK_BXOR);
    case '?':
        if (AT(1) == '?') {
            if (AT(2) == '=')
                RET(3, TK_QQ_A);
            RET(2, TK_QQ);
        }
        if (AT(1) == '.' && !ch_digit((u8)AT(2)))
            RET(2, TK_QDOT);
        RET(1, TK_QUESTION);
    default:
        return -1;
    }
#undef AT
#undef RET
}

/**
 * Lex `#name` into a private name token, whose value includes the `#`.
 * @param P (Parser*)
 * @return (void)
 */
static void lex_private(Parser* P) {
    Token* t      = &P->tok;
    const char* q = ++P->p;
    if (q >= P->end || (*q != '\\' && !id_start(utf8_next(&q, P->end))))
        perr(P, t->pos, "Invalid or unexpected token");
    JSValue id = lex_ident(P, &t->escaped);
    Buf b      = {0};
    buf_putc(&b, '#');
    jstr_to_buf(P->rt, as_str(id), &b);
    t->val = vcell(jstr_intern_utf8(P->rt, buf_str(&b)));
    buf_free(&b);
    t->type = TK_PRIVATE;
}

/**
 * Read the next token into P->tok; / always becomes a division sign, see lex_regex.
 * @param P (Parser*)
 * @return (void)
 */
void lex_next(Parser* P) {
    Token* t    = &P->tok;
    P->prev_end = t->end;
    *t          = (Token){.val = JS_UNDEFINED, .raw = JS_UNDEFINED};
    if (P->p == P->src)
        t->nl = true;
    skip_space(P);
    t->pos = pos_of(P);
    if (P->p >= P->end) {
        t->type = TK_EOF;
        t->end  = t->pos;
        return;
    }
    u8 c = (u8)*P->p;
    if (ch_alpha(c) || c == '$' || c == '_' || c == '\\' || c >= 128) {
        const char* q = P->p;
        if (c >= 128 && !id_start(utf8_next(&q, P->end)))
            perr(P, t->pos, "Invalid or unexpected token");
        t->val  = lex_ident(P, &t->escaped);
        t->kw   = as_str(t->val)->h.cls;
        t->type = t->kw && t->kw <= A_with_ ? TK_KW + t->kw : TK_IDENT;
    } else if (ch_digit(c) || (c == '.' && P->p + 1 < P->end && ch_digit((u8)P->p[1])))
        lex_number(P);
    else if (c == '"' || c == '\'')
        lex_string(P, (char)c);
    else if (c == '`') {
        P->p++;
        lex_template(P);
    } else if (c == '#')
        lex_private(P);
    else {
        int p = punct(P);
        if (p < 0)
            perr(P, t->pos, "Invalid or unexpected token");
        t->type = p;
    }
    t->end = pos_of(P);
}

/**
 * Read regular expression flags from p on into RE_ bits and return the end of them.
 * @param P (Parser*)
 * @param p (const char*)
 * @param bits (int*)
 * @return (const char*)
 */
static const char* lex_regex_flags(Parser* P, const char* p, int* bits) {
    static const char names[] = "gimsuydv";
    static const int values[] = {RE_GLOBAL,  RE_ICASE,  RE_MULTILINE, RE_DOTALL,
                                 RE_UNICODE, RE_STICKY, RE_INDICES,   RE_SETS};
    *bits                     = 0;
    while (p < P->end) {
        const char* q = p;
        u32 c         = utf8_next(&q, P->end);
        if (c != '\\' && !id_part(c))
            break;
        const char* k = c && c < 128 ? strchr(names, (int)c) : NULL;
        int bit       = k ? values[k - names] : 0;
        if (!bit || *bits & bit)
            perr(P, P->tok.pos, "Invalid regular expression flags");
        *bits |= bit;
        p = q;
    }
    if ((*bits & RE_UNICODE) && (*bits & RE_SETS))
        perr(P, P->tok.pos, "Invalid regular expression flags");
    return p;
}

/**
 * Read the current / token as a regular expression literal, checking its pattern and flags.
 * @param P (Parser*)
 * @param pattern (JSValue*)
 * @param flags (JSValue*)
 * @return (void)
 */
void lex_regex(Parser* P, JSValue* pattern, JSValue* flags) {
    const char *s = P->src + P->tok.pos + 1, *p = s;
    bool cls = false;
    for (;; p++) {
        if (p < P->end && *p == '\\')
            p++;
        else if (p < P->end && *p == '/' && !cls)
            break;
        else if (p < P->end && (*p == '[' || *p == ']'))
            cls = *p == '[';
        if (p >= P->end || *p == '\n' || *p == '\r' || is_ls_ps(p, P->end))
            perr(P, P->tok.pos, "Invalid regular expression: missing /");
    }
    *pattern      = vcell(jstr_utf8(P->rt, str_n(s, (size_t)(p - s))));
    const char* f = ++p;
    int bits;
    p      = lex_regex_flags(P, f, &bits);
    *flags = vcell(jstr_intern_utf8(P->rt, str_n(f, (size_t)(p - f))));
    u16* tf;
    const u16* w    = jstr_u16(P->rt, as_str(*pattern), &tf);
    const char* err = NULL;
    Regexp* re      = re_compile(w, jstr_len(as_str(*pattern)), bits, &err);
    free(tf);
    if (!re)
        perr(P, P->tok.pos, "Invalid regular expression: /%.*s/%.*s: %s",
             (int)MIN((size_t)120, (size_t)(f - 1 - s)), s, (int)(p - f), f,
             err ? err : "Invalid pattern");
    re_free(re);
    P->p        = p;
    P->tok.end  = pos_of(P);
    P->prev_end = P->tok.end;
}
