#ifndef ENC_UTIL_H
#define ENC_UTIL_H
#include "dom.h"
#include "../test.h"
#define WPT "third_party/wpt/"

/**
 * Decode a whole input in replacement mode into out, and return its text.
 * @param enc (const char*)
 * @param in (Str)
 * @param out (Buf*)
 * @return (Str)
 */
static inline Str decode_all(const char* enc, Str in, Buf* out) {
    out->n        = 0;
    EncDecoder* d = enc_decoder_new(enc, false, false);
    enc_decode(d, in, true, out);
    enc_decoder_free(d);
    return buf_str(out);
}

/**
 * Parses a quoted JS string at *p into WTF-8.
 * @param p (const char**)
 * @param end (const char*)
 * @param out (Buf*)
 * @return (bool)
 */
static inline bool js_string(const char** p, const char* end, Buf* out) {
    const char* s = *p;
    out->n        = 0;
    if (s >= end || (*s != '"' && *s != '\'' && *s != '`'))
        return false;
    char q     = *s++;
    VEC(u16) u = {0};
    while (s < end && *s != q) {
        u32 cp;
        if (*s != '\\')
            cp = utf8_next(&s, end);
        else {
            char c = s[1];
            s += 2;
            int digits = c == 'x' ? 2 : c == 'u' && *s != '{' ? 4 : 0;
            if (digits) {
                cp = 0;
                while (digits--)
                    cp = cp * 16 + (u32)ch_hex(*s++);
            } else if (c == 'u') {
                cp = 0;
                for (s++; *s != '}'; s++)
                    cp = cp * 16 + (u32)ch_hex(*s);
                s++;
            } else
                cp = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == '0' ? 0 : (u8)c;
        }
        if (cp > 0xFFFF) {
            vec_push(&u, (u16)(0xD800 + ((cp - 0x10000) >> 10)));
            vec_push(&u, (u16)(0xDC00 + (cp & 0x3FF)));
        } else
            vec_push(&u, (u16)cp);
    }
    utf16_to_utf8(u.p, u.n, out);
    vec_free(&u);
    *p = s + 1;
    return true;
}

/**
 * Move past white space and commas of a script literal.
 * @param p (const char**)
 * @param end (const char*)
 * @return (void)
 */
static inline void js_skip(const char** p, const char* end) {
    while (*p < end && (ch_ws(**p) || **p == ','))
        (*p)++;
}

/**
 * Parses [1, 0x2, ...] into bytes.
 * @param p (const char**)
 * @param end (const char*)
 * @param out (Buf*)
 * @return (bool)
 */
static inline bool js_bytes(const char** p, const char* end, Buf* out) {
    out->n = 0;
    if (*p >= end || **p != '[')
        return false;
    (*p)++;
    for (;;) {
        js_skip(p, end);
        if (**p == ']') {
            (*p)++;
            return true;
        }
        char* e;
        unsigned long v = strtoul(*p, &e, 0);
        if (e == *p || v > 255)
            return false;
        buf_putc(out, (char)v);
        *p = e;
    }
}
#endif
