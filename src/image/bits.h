#ifndef IMAGE_BITS_H
#define IMAGE_BITS_H
#include "base.h"

typedef struct Bits {
    const u8 *p, *end;
    u64 b;
    int n;
    size_t fake;
} Bits;

/**
 * Start reading n bytes at p, which must outlive the reader; NULL is an empty input.
 * @param r (Bits*)
 * @param p (const void*)
 * @param n (size_t)
 * @return (void)
 */
static inline void bits_init(Bits* r, const void* p, size_t n) {
    *r = (Bits){.p = p, .end = p ? (const u8*)p + n : NULL};
}

/**
 * Guarantees at least 56 readable bits (real or virtual).
 * @param r (Bits*)
 * @return (void)
 */
static inline void bits_fill(Bits* r) {
    if (LIKELY(r->end - r->p >= 8)) {
        u64 v;
        memcpy(&v, r->p, 8);
        r->b |= v << r->n;
        r->p += (63 - r->n) >> 3;
        r->n |= 56;
        return;
    }
    while (r->n <= 56) {
        if (r->p < r->end)
            r->b |= (u64)*r->p++ << r->n;
        else
            r->fake += 8;
        r->n += 8;
    }
}

/**
 * Return the next n buffered bits without consuming them.
 * @param r (const Bits*)
 * @param n (int)
 * @return (u32)
 */
static inline u32 bits_peek(const Bits* r, int n) { return (u32)(r->b & ((1ull << n) - 1)); }

/**
 * Consume n buffered bits.
 * @param r (Bits*)
 * @param n (int)
 * @return (void)
 */
static inline void bits_drop(Bits* r, int n) {
    r->b >>= n;
    r->n -= n;
}

/**
 * n <= 32, no refill.
 * @param r (Bits*)
 * @param n (int)
 * @return (u32)
 */
static inline u32 bits_take(Bits* r, int n) {
    u32 v = bits_peek(r, n);
    bits_drop(r, n);
    return v;
}

/**
 * Read n bits (at most 32), refilling the buffer when needed.
 * @param r (Bits*)
 * @param n (int)
 * @return (u32)
 */
static inline u32 bits_get(Bits* r, int n) {
    if (r->n < n)
        bits_fill(r);
    return bits_take(r, n);
}

/**
 * Tell whether bits past the end of the input were consumed.
 * @param r (const Bits*)
 * @return (bool)
 */
static inline bool bits_over(const Bits* r) { return r->fake > (size_t)r->n; }

/**
 * Drops to a byte boundary and returns buffered whole bytes to the input. False past the end.
 * @param r (Bits*)
 * @param zero_pad (bool*)
 * @return (bool)
 */
static inline bool bits_align(Bits* r, bool* zero_pad) {
    if (bits_over(r))
        return false;
    int part = r->n & 7;
    bool z   = bits_take(r, part) == 0;
    if (zero_pad)
        *zero_pad = z;
    if (r->fake > (size_t)r->n)
        return false;
    r->p -= (r->n - (int)r->fake) >> 3;
    r->b    = 0;
    r->n    = 0;
    r->fake = 0;
    return true;
}

typedef struct HuffEnt {
    u16 v;
    u8 bits, sub;
} HuffEnt;

typedef struct HuffPool {
    HuffEnt* p;
    size_t n, cap;
} HuffPool;

typedef struct Huff {
    u32 off;
    u8 root;
} Huff;

#define HUFF_BAD 0xFFFFu

enum { HUFF_STRICT, HUFF_DEFLATE };

bool huff_build(HuffPool* pool, const u8* lens, int n, int root, int mode, Huff* out);
void huff_single(HuffPool* pool, u16 sym, Huff* out);

/**
 * Needs 15 buffered bits.
 * @param r (Bits*)
 * @param pool (const HuffPool*)
 * @param h (Huff)
 * @return (u32)
 */
static inline u32 huff_get(Bits* r, const HuffPool* pool, Huff h) {
    const HuffEnt* t = pool->p + h.off;
    HuffEnt e        = t[r->b & ((1u << h.root) - 1)];
    if (UNLIKELY(e.sub)) {
        bits_drop(r, h.root);
        e = t[e.v + (r->b & ((1u << e.sub) - 1))];
    }
    bits_drop(r, e.bits);
    return e.v;
}
#endif
