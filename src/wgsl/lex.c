#include "internal.h"
#include "num.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>

enum { SOURCE_MAX = 8 << 20, NUMBER_MAX = 1100 };

/**
 * Note what is wrong at a token and give up on the module.
 * @param m (WgslModule*)
 * @param tok (u32)
 * @param fmt (const char*)
 * @return (void)
 */
_Noreturn void wgsl_fail(WgslModule* m, u32 tok, const char* fmt, ...) {
    char text[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    const Tok* t   = tok < m->toks.n ? &m->toks.p[tok] : NULL;
    const u32 at   = t ? t->at : (u32)m->src.n;
    u32 line_start = at;
    while (line_start && m->src.p[line_start - 1] != '\n')
        line_start--;
    u32 line = 1;
    for (u32 i = 0; i < line_start; i++)
        line += m->src.p[i] == '\n';
    m->error  = (WgslMessage){.line   = line,
                              .column = at - line_start + 1,
                              .offset = at,
                              .length = t ? t->n : 0,
                              .text   = arena_str(&m->mem, str_c(text))};
    m->failed = true;
    longjmp(m->out, 1);
}

/**
 * Fail at a place that has no token yet.
 * @param m (WgslModule*)
 * @param at (u32)
 * @param why (const char*)
 * @return (void)
 */
static _Noreturn void fail_at(WgslModule* m, u32 at, const char* why) {
    vec_push(&m->toks, (Tok){.kind = TOK_END, .at = MIN(at, (u32)m->src.n), .n = 1});
    wgsl_fail(m, (u32)m->toks.n - 1, "%s", why);
}

/**
 * Return the bytes of blank space at a place: 0 for none.
 * @param s (Str)
 * @param at (size_t)
 * @return (size_t)
 */
static size_t blank(Str s, size_t at) {
    const u8 c = (u8)s.p[at];
    if (c == ' ' || (c >= '\t' && c <= '\r'))
        return 1;
    if (c == 0xC2 && at + 1 < s.n && (u8)s.p[at + 1] == 0x85)
        return 2;
    if (c != 0xE2 || at + 2 >= s.n || (u8)s.p[at + 1] != 0x80)
        return 0;
    const u8 d = (u8)s.p[at + 2];
    return d == 0x8E || d == 0x8F || d == 0xA8 || d == 0xA9 ? 3 : 0;
}

/**
 * Return where the comment that begins at a place ends, or the same place.
 * @param m (WgslModule*)
 * @param at (size_t)
 * @return (size_t)
 */
static size_t comment(WgslModule* m, size_t at) {
    const Str s = m->src;
    if (at + 1 >= s.n || s.p[at] != '/')
        return at;
    if (s.p[at + 1] == '/') {
        size_t i = at + 2;
        while (i < s.n && (s.p[i] < '\n' || s.p[i] > '\r')) {
            const size_t b = blank(s, i);
            if (b > 1 && (u8)s.p[i + b - 1] != 0x8E && (u8)s.p[i + b - 1] != 0x8F)
                break;
            i++;
        }
        return i;
    }
    if (s.p[at + 1] != '*')
        return at;
    int deep = 1;
    for (size_t i = at + 2; i + 1 < s.n; i++) {
        if (s.p[i] == '/' && s.p[i + 1] == '*') {
            deep++;
            i++;
        } else if (s.p[i] == '*' && s.p[i + 1] == '/') {
            i++;
            if (!--deep)
                return i + 1;
        }
    }
    fail_at(m, (u32)at, "this comment does not end");
}

/**
 * Return the value of a hexadecimal number with a fraction or an exponent.
 * @param s (Str) after 0x, without suffix
 * @return (f64)
 */
static f64 hex_float(Str s) {
    f64 x         = 0;
    int e         = 0;
    size_t i      = 0;
    bool fraction = false;
    for (; i < s.n && s.p[i] != 'p' && s.p[i] != 'P'; i++) {
        if (s.p[i] == '.') {
            fraction = true;
            continue;
        }
        x = x * 16 + ch_hex(s.p[i]);
        e -= fraction ? 4 : 0;
    }
    if (i < s.n) {
        const bool minus = s.p[++i] == '-';
        int p            = 0;
        for (i += s.p[i] == '-' || s.p[i] == '+'; i < s.n && p < 100000; i++)
            p = p * 10 + (s.p[i] - '0');
        e += minus ? -p : p;
    }
    return ldexp(x, e);
}

/**
 * Find how far a number reaches, without its suffix.
 * @param s (Str)
 * @param hex (bool)
 * @param is_float (bool*)
 * @return (size_t)
 */
static size_t number_end(Str s, bool hex, bool* is_float) {
    size_t i   = hex ? 2 : 0;
    int digits = 0;
    for (; i < s.n; i++) {
        const char c = s.p[i];
        if (c == '.' && !*is_float)
            *is_float = true;
        else if (hex ? ch_hex(c) >= 0 : ch_digit(c))
            digits++;
        else
            break;
    }
    if (!digits)
        return 0;
    const char mark = i < s.n ? (char)ch_lower(s.p[i]) : 0;
    if (mark == (hex ? 'p' : 'e')) {
        size_t k = i + 1;
        k += k < s.n && (s.p[k] == '-' || s.p[k] == '+');
        if (k >= s.n || !ch_digit(s.p[k]))
            return 0;
        while (k < s.n && ch_digit(s.p[k]))
            k++;
        *is_float = true;
        i         = k;
    }
    return i;
}

/**
 * Return the value of a whole number.
 * @param m (WgslModule*)
 * @param at (u32) where it stands
 * @param digits (Str)
 * @param hex (bool) they begin with 0x
 * @return (i64)
 */
static i64 whole_number(WgslModule* m, u32 at, Str digits, bool hex) {
    const int base = hex ? 16 : 10;
    i64 x          = 0;
    if (!hex && digits.n > 1 && digits.p[0] == '0')
        fail_at(m, at, "a whole number does not begin with 0");
    for (size_t i = hex ? 2 : 0; i < digits.n; i++) {
        const int d = ch_hex(digits.p[i]);
        if (x > (INT64_MAX - d) / base)
            fail_at(m, at, "this number is too large");
        x = x * base + d;
    }
    return x;
}

/**
 * Read a number.
 * @param m (WgslModule*)
 * @param at (u32)
 * @return (u32) its length
 */
static u32 number(WgslModule* m, u32 at) {
    const Str s    = str_sub(m->src, at, at + NUMBER_MAX);
    const bool hex = s.n > 1 && s.p[0] == '0' && ch_lower(s.p[1]) == 'x';
    Tok t          = {.kind = TOK_NUMBER, .at = at, .is_hex = hex};
    size_t n       = number_end(s, hex, &t.is_float);
    if (!n || n >= NUMBER_MAX - 1)
        fail_at(m, at, "this is no number");
    const Str digits = str_sub(s, 0, n);
    const char c     = n < s.n ? s.p[n] : 0;
    if (((c == 'i' || c == 'u') && !t.is_float) || c == 'f' || c == 'h') {
        t.suffix = c;
        n++;
    }
    if (n < s.n && (ch_alpha(s.p[n]) || ch_digit(s.p[n]) || s.p[n] == '_'))
        fail_at(m, at, "this is no number");
    if (t.suffix == 'f' || t.suffix == 'h') {
        if (hex && !memchr(digits.p, 'p', digits.n) && !memchr(digits.p, 'P', digits.n))
            fail_at(m, at, "a hexadecimal number needs an exponent before its suffix");
        if (!t.is_float && !hex)
            whole_number(m, at, digits, false);
        t.is_float = true;
    }
    size_t used;
    if (t.is_float) {
        t.f = hex ? hex_float(str_sub(digits, 2, digits.n))
                  : num_parse(digits.p, digits.n, false, &used);
    } else {
        t.i = whole_number(m, at, digits, hex);
    }
    t.n = (u32)n;
    vec_push(&m->toks, t);
    return t.n;
}

/**
 * Tell whether a byte can be part of a name.
 * @param c (char)
 * @return (bool)
 */
static bool in_name(char c) { return ch_alpha(c) || ch_digit(c) || c == '_' || (u8)c >= 0x80; }

/**
 * Read an operator or other punctuation. > always stands alone: it may end a template.
 * @param m (WgslModule*)
 * @param at (u32)
 * @return (u32) its length
 */
static u32 punctuation(WgslModule* m, u32 at) {
    static const char* const long_ones[] = {"<<=", "->", "==", "!=", "<=", "&&", "||", "++", "--",
                                            "+=",  "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<"};
    const Str s                          = str_sub(m->src, at, at + 3);
    Tok t                                = {.kind = TOK_OP, .at = at, .n = 1, .op = (u8)s.p[0]};
    for (size_t i = 0; i < ARRAY_LEN(long_ones); i++) {
        const Str l = str_c(long_ones[i]);
        if (!str_starts(s, l))
            continue;
        t.n  = (u32)l.n;
        t.op = l.n == 3 ? OP3(l.p[0], l.p[1], l.p[2]) : OP2(l.p[0], l.p[1]);
        break;
    }
    if (!strchr("&!=:,.;%-+*/<>|^~()[]{}@", s.p[0]) || !s.p[0])
        fail_at(m, at, "this character has no meaning here");
    vec_push(&m->toks, t);
    return t.n;
}

typedef struct Candidate {
    u32 tok;
    int deep;
} Candidate;

typedef struct Finder {
    VEC(Candidate) open;
    int deep;
} Finder;

/**
 * Forget the candidates inside the innermost brackets.
 * @param f (Finder*)
 * @return (void)
 */
static void forget(Finder* f) {
    while (f->open.n && vec_last(&f->open).deep >= f->deep)
        f->open.n--;
}

/**
 * Find the lists of templates, as the standard describes it.
 * @param m (WgslModule*)
 * @return (void)
 */
static void find_templates(WgslModule* m) {
    Finder f = {0};
    for (u32 i = 0; i < m->toks.n; i++) {
        Tok* t = &m->toks.p[i];
        if (t->kind != TOK_OP)
            continue;
        switch (t->op) {
        case '<':
            if (i && m->toks.p[i - 1].kind == TOK_NAME)
                vec_push(&f.open, (Candidate){i, f.deep});
            break;
        case '>':
            if (f.open.n && vec_last(&f.open).deep == f.deep) {
                m->toks.p[vec_pop(&f.open).tok].kind = TOK_OPEN;
                t->kind                              = TOK_CLOSE;
            } else if (i + 1 < m->toks.n && t[1].at == t->at + 1 && t[1].op == '=') {
                i++;
            }
            break;
        case '(':
        case '[':
            f.deep++;
            break;
        case ')':
        case ']':
            forget(&f);
            f.deep = MAX(f.deep - 1, 0);
            break;
        case OP2('&', '&'):
        case OP2('|', '|'):
            forget(&f);
            break;
        case '=':
        case ';':
        case '{':
        case ':':
            f.deep   = 0;
            f.open.n = 0;
            break;
        default:
            break;
        }
    }
    vec_free(&f.open);
}

/**
 * Cut the source into tokens.
 * @param m (WgslModule*)
 * @return (void)
 */
void wgsl_lex(WgslModule* m) {
    const Str s = m->src;
    if (s.n > SOURCE_MAX)
        fail_at(m, 0, "the shader is too long");
    const char* zero = s.n ? memchr(s.p, 0, s.n) : NULL;
    if (zero)
        fail_at(m, (u32)(zero - s.p), "a shader has no null characters");
    for (u32 at = 0; at < s.n;) {
        const size_t b = blank(s, at), c = b ? at : comment(m, at);
        if (b || c > at) {
            at = b ? at + (u32)b : (u32)c;
            continue;
        }
        const char x = s.p[at];
        if (ch_digit(x) || (x == '.' && at + 1 < s.n && ch_digit(s.p[at + 1]))) {
            at += number(m, at);
        } else if (in_name(x)) {
            u32 n = 1;
            while (at + n < s.n && in_name(s.p[at + n]) && !blank(s, at + n))
                n++;
            vec_push(&m->toks, (Tok){.kind = TOK_NAME, .at = at, .n = n});
            at += n;
        } else {
            at += punctuation(m, at);
        }
    }
    vec_push(&m->toks, (Tok){.kind = TOK_END, .at = (u32)s.n});
    find_templates(m);
}
