#include "internal.h"

/**
 * Return the value of a base64 digit, or -1.
 * @param c (u8)
 * @return (int)
 */
static int b64(u8 c) {
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    return ch_digit(c) ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
}

/**
 * Run Infra's "forgiving-base64 decode", appending to out; false leaves out as it was.
 * @param in (Str)
 * @param out (Buf*)
 * @return (bool)
 */
bool base64_decode_forgiving(Str in, Buf* out) {
    size_t start = out->n, digits = 0, pad = 0;
    u32 acc = 0;
    buf_reserve(out, in.n / 4 * 3 + 3);
    for (size_t i = 0; i < in.n; i++) {
        u8 c = (u8)in.p[i];
        if (ch_ws(c))
            continue;
        if (c == '=') {
            pad++;
            continue;
        }
        int v = b64(c);
        if (v < 0 || pad)
            goto bad;
        acc = acc << 6 | (u32)v;
        if (++digits % 4)
            continue;
        char t[3] = {(char)(acc >> 16), (char)(acc >> 8), (char)acc};
        buf_put(out, t, 3);
        acc = 0;
    }
    size_t rest = digits % 4;
    if (rest == 1 || (pad && (pad > 2 || rest + pad != 4)))
        goto bad;
    if (rest)
        buf_putc(out, (char)(rest == 2 ? acc >> 4 : acc >> 10));
    if (rest == 3)
        buf_putc(out, (char)(acc >> 2));
    return true;
bad:
    out->n = start;
    return false;
}

/**
 * Fetch "data: URL processor": append MIME type and body; false on malformed input.
 * @param u (const Url*)
 * @param mime (Buf*)
 * @param body (Buf*)
 * @return (bool)
 */
bool data_url_process(const Url* u, Buf* mime, Buf* body) {
    Str in = u->href;
    if (u->has_fragment)
        in.n -= u->fragment.n + 1;
    ptrdiff_t comma = str_find_ch(in, ',');
    if (!str_starts(in, S("data:")) || comma < 0)
        return false;
    Str type = str_trim(str_sub(in, 5, (size_t)comma)), data = str_sub(in, (size_t)comma + 1, in.n);
    size_t n = type.n;
    if (n >= 6 && str_ieq(str_sub(type, n - 6, n), S("base64"))) {
        n -= 6;
        while (n && type.p[n - 1] == ' ')
            n--;
        if (n && type.p[n - 1] == ';') {
            Buf raw = {0};
            url_percent_decode(data, &raw);
            bool ok = base64_decode_forgiving(buf_str(&raw), body);
            buf_free(&raw);
            if (!ok)
                return false;
            type.n = n - 1;
            goto decoded;
        }
    }
    url_percent_decode(data, body);
decoded:;
    Buf full = {0};
    MimeType m;
    if (type.n && type.p[0] == ';')
        buf_puts(&full, S("text/plain"));
    buf_puts(&full, type);
    if (mime_parse(buf_str(&full), &m))
        mime_serialize(&m, mime);
    else
        buf_puts(mime, S("text/plain;charset=US-ASCII"));
    mime_free(&m);
    buf_free(&full);
    return true;
}
