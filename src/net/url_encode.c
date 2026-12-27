#include "internal.h"

const u8 pe_sets[128] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFE, 0x80, 0xFE, 0xFC, 0xC0, 0xC0, 0xC0, 0x88, 0x80, 0x80, 0x00, 0xC0, 0xC0, 0x00, 0x00, 0xE0,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xE0, 0xE0, 0xFE, 0xE0, 0xFE, 0xF0,
    0xE0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xE0, 0xE0, 0xE0, 0xF0, 0x00,
    0xF2, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF0, 0xE0, 0xF0, 0x80, 0xFF,
};

/**
 * Append a byte as %XX.
 * @param out (Buf*)
 * @param c (u8)
 * @return (void)
 */
static void put_byte(Buf* out, u8 c) {
    static const char hex[] = "0123456789ABCDEF";
    char t[3]               = {'%', hex[c >> 4], hex[c & 15]};
    buf_put(out, t, 3);
}

/**
 * Append bytes, percent-encoding those in a PE_* set and all above 0x7F; form uses '+'.
 * @param s (Str)
 * @param set (u8)
 * @param out (Buf*)
 * @return (void)
 */
void pe_encode(Str s, u8 set, Buf* out) {
    size_t from = 0;
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        if (c < 0x80 && !(pe_sets[c] & set))
            continue;
        buf_put(out, s.p + from, i - from);
        from = i + 1;
        if (set == PE_FORM && c == ' ')
            buf_putc(out, '+');
        else
            put_byte(out, c);
    }
    if (s.n > from)
        buf_put(out, s.p + from, s.n - from);
}

/**
 * Append s encoded with the set of this name; an unknown name panics.
 * @param s (Str)
 * @param set (const char*)
 * @param out (Buf*)
 * @return (void)
 */
void url_percent_encode(Str s, const char* set, Buf* out) {
    static const struct {
        const char* name;
        u8 set;
    } names[] = {
        {"component", PE_COMPONENT},
        {"form", PE_FORM},
        {"path", PE_PATH},
        {"query", PE_QUERY},
        {"special-query", PE_SPECIAL_QUERY},
        {"fragment", PE_FRAGMENT},
        {"userinfo", PE_USERINFO},
        {"c0", PE_C0},
    };

    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (!strcmp(names[i].name, set)) {
            pe_encode(s, names[i].set, out);
            return;
        }
    panic("url_percent_encode: unknown set %s", set);
}

/**
 * Append s with every valid %XX decoded; other '%' stay.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
void url_percent_decode(Str s, Buf* out) {
    buf_reserve(out, s.n);
    for (size_t i = 0; i < s.n; i++) {
        int a, b;
        if (s.p[i] == '%' && i + 2 < s.n && (a = ch_hex((u8)s.p[i + 1])) >= 0 &&
            (b = ch_hex((u8)s.p[i + 2])) >= 0) {
            buf_putc(out, (char)(a << 4 | b));
            i += 2;
        } else
            buf_putc(out, s.p[i]);
    }
}

/**
 * Percent-decode s into out and run "UTF-8 decode without BOM" on it; tmp is scratch.
 * @param s (Str)
 * @param tmp (Buf*)
 * @param out (Buf*)
 * @return (void)
 */
static void form_decode(Str s, Buf* tmp, Buf* out) {
    tmp->n = out->n = 0;
    url_percent_decode(s, tmp);
    for (const char *p = tmp->p, *e = p + tmp->n; p < e;) {
        u32 cp = utf8_next(&p, e);
        buf_put_cp(out, cp >= 0xD800 && cp <= 0xDFFF ? CP_BAD : cp);
    }
}

/**
 * Parse application/x-www-form-urlencoded; cb gets each pair, borrowed for the call.
 * @param s (Str)
 * @param cb (void (*)(void*, Str k, Str v))
 * @param ud (void*)
 * @return (void)
 */
void url_form_parse(Str s, void (*cb)(void*, Str k, Str v), void* ud) {
    Buf in = {0}, tmp = {0}, k = {0}, v = {0};
    buf_puts(&in, s);
    for (size_t i = 0; i < in.n; i++)
        if (in.p[i] == '+')
            in.p[i] = ' ';
    for (size_t i = 0; i < in.n; i++) {
        size_t j = i, eq;
        while (j < in.n && in.p[j] != '&')
            j++;
        for (eq = i; eq < j && in.p[eq] != '=';)
            eq++;
        if (j > i) {
            form_decode(str_n(in.p + i, eq - i), &tmp, &k);
            form_decode(eq < j ? str_n(in.p + eq + 1, j - eq - 1) : S(""), &tmp, &v);
            cb(ud, buf_str(&k), buf_str(&v));
        }
        i = j;
    }
    buf_free(&in);
    buf_free(&tmp);
    buf_free(&k);
    buf_free(&v);
}

/**
 * Append a string in the form-urlencoded byte set.
 * @param out (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void form_encode(Buf* out, Str s) {
    size_t from = 0;
    for (size_t i = 0; i + 2 < s.n; i++)
        if ((u8)s.p[i] == 0xED && (u8)s.p[i + 1] >= 0xA0) {
            pe_encode(str_sub(s, from, i), PE_FORM, out);
            buf_puts(out, S("%EF%BF%BD"));
            i += 2;
            from = i + 1;
        }
    pe_encode(str_sub(s, from, s.n), PE_FORM, out);
}

/**
 * Append one form-urlencoded pair, with '&' in front unless out is empty.
 * @param out (Buf*)
 * @param k (Str)
 * @param v (Str)
 * @return (void)
 */
void url_form_append(Buf* out, Str k, Str v) {
    if (out->n)
        buf_putc(out, '&');
    form_encode(out, k);
    buf_putc(out, '=');
    form_encode(out, v);
}
