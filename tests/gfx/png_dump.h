#ifndef PNG_DUMP_H
#define PNG_DUMP_H
#include "gfx.h"
#include <stdio.h>

/**
 * Return the CRC-32 of a byte range.
 * @param p (const u8*)
 * @param n (size_t)
 * @return (u32)
 */
static u32 crc_(const u8* p, size_t n) {
    u32 c = ~0u;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
    }
    return ~c;
}

/**
 * Append a 32-bit number, big end first.
 * @param b (Buf*)
 * @param v (u32)
 * @return (void)
 */
static void be32_(Buf* b, u32 v) {
    char t[4] = {(char)(v >> 24), (char)(v >> 16), (char)(v >> 8), (char)v};
    buf_put(b, t, 4);
}

/**
 * Append one PNG chunk with its length and checksum.
 * @param o (Buf*)
 * @param type (const char*)
 * @param d (const Buf*)
 * @return (void)
 */
static void chunk_(Buf* o, const char* type, const Buf* d) {
    Buf t = {0};
    buf_put(&t, type, 4);
    buf_put(&t, d->p, d->n);
    be32_(o, (u32)d->n);
    buf_put(o, t.p, t.n);
    be32_(o, crc_((u8*)t.p, t.n));
    buf_free(&t);
}

/**
 * Composited on white.
 * @param s (const Surface*)
 * @param path (const char*)
 * @return (void)
 */
static inline void png_dump(const Surface* s, const char* path) {
    Buf raw = {0}, z = {0}, o = {0}, h = {0}, e = {0};
    for (int y = 0; y < s->h; y++) {
        buf_putc(&raw, 0);
        for (int x = 0; x < s->w; x++) {
            u32 p = s->px[(size_t)y * (size_t)s->stride + (size_t)x], w = 255 - (p >> 24);
            char c[3] = {(char)((p >> 16 & 255) + w), (char)((p >> 8 & 255) + w),
                         (char)((p & 255) + w)};
            buf_put(&raw, c, 3);
        }
    }
    buf_put(&z, "\x78\x01", 2);
    u32 a = 1, b = 0;
    for (size_t i = 0; i < raw.n; i++) {
        a = (a + (u8)raw.p[i]) % 65521;
        b = (b + a) % 65521;
    }
    for (size_t i = 0; i < raw.n;) {
        size_t k   = MIN(raw.n - i, 65535);
        char hd[5] = {i + k == raw.n, (char)k, (char)(k >> 8), (char)~k, (char)(~k >> 8)};
        buf_put(&z, hd, 5);
        buf_put(&z, raw.p + i, k);
        i += k;
    }
    be32_(&z, b << 16 | a);
    buf_put(&o, "\x89PNG\r\n\x1a\n", 8);
    be32_(&h, (u32)s->w);
    be32_(&h, (u32)s->h);
    buf_put(&h, "\x08\x02\0\0\0", 5);
    chunk_(&o, "IHDR", &h);
    chunk_(&o, "IDAT", &z);
    chunk_(&o, "IEND", &e);
    file_write(path, buf_str(&o));
    buf_free(&raw);
    buf_free(&z);
    buf_free(&o);
    buf_free(&h);
}
#endif
