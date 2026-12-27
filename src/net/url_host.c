#include "internal.h"

/**
 * Return bits: 1 forbidden host code point, 2 additionally forbidden in domains.
 * @param c (u8)
 * @return (int)
 */
static int forbidden(u8 c) {
    if (c >= 0x80)
        return 0;
    if (c == 0 || c == 9 || c == 10 || c == 13 || c == ' ' || strchr("#/:<>?@[\\]^|", c))
        return 1;
    return c < 0x20 || c == '%' || c == 0x7F ? 2 : 0;
}

/**
 * Run the IPv4 number parser; false on failure. Saturates at 2^33, which every caller rejects.
 * @param s (Str)
 * @param out (u64*)
 * @return (bool)
 */
static bool ipv4_number(Str s, u64* out) {
    int radix = 10;
    if (!s.n)
        return false;
    if (s.n >= 2 && s.p[0] == '0' && (s.p[1] | 32) == 'x') {
        s.p += 2;
        s.n -= 2;
        radix = 16;
    } else if (s.n >= 2 && s.p[0] == '0') {
        s.p++;
        s.n--;
        radix = 8;
    }
    u64 v = 0;
    for (size_t i = 0; i < s.n; i++) {
        int d = ch_hex((u8)s.p[i]);
        if (d < 0 || d >= radix)
            return false;
        v = MIN(v * (u64)radix + (u64)d, 1ull << 33);
    }
    *out = v;
    return true;
}

/**
 * Run the "ends in a number checker" of the URL standard: such a host must parse as IPv4.
 * @param h (Str)
 * @return (bool)
 */
static bool ends_in_number(Str h) {
    if (h.n && h.p[h.n - 1] == '.')
        h.n--;
    size_t i = h.n;
    while (i > 0 && h.p[i - 1] != '.')
        i--;
    Str last    = str_sub(h, i, h.n);
    bool digits = last.n > 0;
    for (size_t k = 0; k < last.n; k++)
        digits &= ch_digit((u8)last.p[k]);
    u64 v;
    return digits || ipv4_number(last, &v);
}

/**
 * Run the IPv4 parser: append the dotted form of 1 to 4 decimal, octal or hex numbers.
 * @param h (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool ipv4_parse(Str h, Buf* out) {
    u64 num[4];
    int n = 0;
    if (h.n > 1 && h.p[h.n - 1] == '.')
        h.n--;
    for (size_t i = 0;; i++) {
        size_t j = i;
        while (j < h.n && h.p[j] != '.')
            j++;
        if (n == 4 || !ipv4_number(str_sub(h, i, j), &num[n++]))
            return false;
        i = j;
        if (j >= h.n)
            break;
    }
    for (int i = 0; i < n - 1; i++)
        if (num[i] > 255)
            return false;
    if (num[n - 1] >= 1ull << (8 * (5 - n)))
        return false;
    u64 ip = num[n - 1];
    for (int i = 0; i < n - 1; i++)
        ip += num[i] << (8 * (3 - i));
    buf_printf(out, "%u.%u.%u.%u", (u32)(ip >> 24) & 255, (u32)(ip >> 16) & 255,
               (u32)(ip >> 8) & 255, (u32)ip & 255);
    return true;
}

/**
 * Parse the dotted IPv4 address that ends an IPv6 one into two pieces; false when malformed.
 * @param s (Str)
 * @param a (u16*)
 * @return (bool)
 */
static bool ipv6_tail(Str s, u16* a) {
    size_t i = 0;
    for (int seen = 0; seen < 4; seen++) {
        if (seen && (i >= s.n || s.p[i++] != '.'))
            return false;
        int q = -1;
        for (; i < s.n && ch_digit((u8)s.p[i]); i++) {
            if (q == 0)
                return false;
            q = MAX(q, 0) * 10 + (s.p[i] - '0');
            if (q > 255)
                return false;
        }
        if (q < 0)
            return false;
        a[seen / 2] = (u16)(a[seen / 2] * 256 + q);
    }
    return i == s.n;
}

/**
 * Run the IPv6 parser, without brackets; a must be zeroed. False when malformed.
 * @param s (Str)
 * @param a (u16[8])
 * @return (bool)
 */
static bool ipv6_parse(Str s, u16 a[8]) {
    size_t i  = 0;
    int piece = 0, compress = -1;
#define C(k) ((k) < s.n ? (u8)s.p[k] : -1)
    if (C(0) == ':') {
        if (C(1) != ':')
            return false;
        i        = 2;
        compress = ++piece;
    }
    while (i < s.n) {
        if (piece == 8)
            return false;
        if (C(i) == ':') {
            if (compress >= 0)
                return false;
            i++;
            compress = ++piece;
            continue;
        }
        u32 v        = 0;
        size_t start = i;
        for (; i < start + 4 && C(i) >= 0 && ch_hex(C(i)) >= 0; i++)
            v = v * 16 + (u32)ch_hex(C(i));
        if (C(i) == '.') {
            if (i == start || piece > 6 || !ipv6_tail(str_sub(s, start, s.n), a + piece))
                return false;
            piece += 2;
            break;
        }
        if (C(i) == ':') {
            if (++i >= s.n)
                return false;
        } else if (i < s.n)
            return false;
        a[piece++] = (u16)v;
    }
#undef C
    if (compress < 0)
        return piece == 8;
    for (int swaps = piece - compress, p = 7; p && swaps > 0; p--, swaps--) {
        u16 t                   = a[p];
        a[p]                    = a[compress + swaps - 1];
        a[compress + swaps - 1] = t;
    }
    return true;
}

/**
 * Append an IPv6 address in brackets with its longest run of zeros compressed.
 * @param a (const u16[8])
 * @param out (Buf*)
 * @return (void)
 */
static void ipv6_serialize(const u16 a[8], Buf* out) {
    int best = -1, size = 1;
    for (int i = 0; i < 8; i++) {
        int j = i;
        while (j < 8 && !a[j])
            j++;
        if (j - i > size) {
            best = i;
            size = j - i;
        }
        if (j > i)
            i = j;
    }
    buf_putc(out, '[');
    for (int i = 0; i < 8; i++) {
        if (i == best) {
            buf_puts(out, i ? S(":") : S("::"));
            i += size - 1;
            continue;
        }
        buf_printf(out, i < 7 ? "%x:" : "%x", a[i]);
    }
    buf_putc(out, ']');
}

/**
 * Run domain to ASCII, appended to the empty buffer out; false when invalid or empty.
 * @param d (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool domain_parse(Str d, Buf* out) {
    bool ascii = true;
    for (size_t i = 0; i < d.n && ascii; i++)
        ascii = (u8)d.p[i] < 0x80;
    if (ascii)
        for (size_t i = 0; i < d.n; i++)
            buf_putc(out, (char)ch_lower((u8)d.p[i]));
    else if (!idna_to_ascii(d, out))
        return false;
    for (size_t i = 0; i < out->n; i++)
        if (forbidden((u8)out->p[i]))
            return false;
    return out->n > 0;
}

/**
 * Run the host parser: append the serialized host; opaque is for URLs that are not special.
 * @param in (Str)
 * @param opaque (bool)
 * @param out (Buf*)
 * @return (bool)
 */
bool host_parse(Str in, bool opaque, Buf* out) {
    if (in.n && in.p[0] == '[') {
        u16 a[8] = {0};
        if (in.n < 2 || in.p[in.n - 1] != ']' || !ipv6_parse(str_sub(in, 1, in.n - 1), a))
            return false;
        ipv6_serialize(a, out);
        return true;
    }
    if (opaque) {
        for (size_t i = 0; i < in.n; i++)
            if (forbidden((u8)in.p[i]) == 1)
                return false;
        pe_encode(in, PE_C0, out);
        return true;
    }
    Buf raw = {0}, utf = {0}, dom = {0};
    if (str_find_ch(in, '%') >= 0) {
        url_percent_decode(in, &raw);
        for (const char *p = raw.p, *e = p + raw.n; p < e;) {
            u32 cp = utf8_next(&p, e);
            buf_put_cp(&utf, cp >= 0xD800 && cp <= 0xDFFF ? CP_BAD : cp);
        }
        in = buf_str(&utf);
    }
    bool ok = domain_parse(in, &dom);
    if (ok) {
        if (ends_in_number(buf_str(&dom)))
            ok = ipv4_parse(buf_str(&dom), out);
        else
            buf_puts(out, buf_str(&dom));
    }
    buf_free(&raw);
    buf_free(&utf);
    buf_free(&dom);
    return ok;
}

/**
 * Tell whether a serialized host is an IPv4 address or a bracketed IPv6 one.
 * @param h (Str)
 * @return (bool)
 */
bool host_is_ip(Str h) { return h.n && (h.p[0] == '[' || ends_in_number(h)); }
