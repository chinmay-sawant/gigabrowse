#ifndef UNICODE_U16BUF_H
#define UNICODE_U16BUF_H
#include "base.h"
typedef VEC(u16) U16Buf;

/**
 * Read the code point at *i and advance; a lone surrogate stands for itself.
 * @param p (const u16*)
 * @param n (size_t)
 * @param i (size_t*)
 * @return (u32)
 */
static inline u32 u16_next(const u16* p, size_t n, size_t* i) {
    u32 c = p[(*i)++];
    if ((c & 0xFC00) == 0xD800 && *i < n && (p[*i] & 0xFC00) == 0xDC00)
        c = 0x10000 + ((c & 0x3FF) << 10 | (p[(*i)++] & 0x3FF));
    return c;
}

/**
 * Read the code point before *i and step back; a lone surrogate stands for itself.
 * @param p (const u16*)
 * @param i (size_t*)
 * @return (u32)
 */
static inline u32 u16_prev(const u16* p, size_t* i) {
    u32 c = p[--*i];
    if ((c & 0xFC00) == 0xDC00 && *i && (p[*i - 1] & 0xFC00) == 0xD800)
        c = 0x10000 + ((u32)(p[--*i] & 0x3FF) << 10 | (c & 0x3FF));
    return c;
}

/**
 * Append a code point as UTF-16.
 * @param b (U16Buf*)
 * @param c (u32)
 * @return (void)
 */
static inline void u16_push(U16Buf* b, u32 c) {
    if (c < 0x10000) {
        vec_push(b, (u16)c);
        return;
    }
    vec_push(b, (u16)(0xD7C0 + (c >> 10)));
    vec_push(b, (u16)(0xDC00 | (c & 0x3FF)));
}

/**
 * Append n code units.
 * @param b (U16Buf*)
 * @param p (const u16*)
 * @param n (size_t)
 * @return (void)
 */
static inline void u16_append(U16Buf* b, const u16* p, size_t n) {
    vec_reserve(b, b->n + n);
    if (n)
        memcpy(b->p + b->n, p, n * sizeof *p);
    b->n += n;
}
#endif
