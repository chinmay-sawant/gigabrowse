#ifndef AV1_SYM_H
#define AV1_SYM_H
#include "av1.h"

/**
 * Take bytes until the window is full; behind the end come zeros, which are ones when inverted.
 * @param s (Av1Symbols*)
 * @return (void)
 */
static inline void sym_fill(Av1Symbols* s) {
    while (s->count <= 40) {
        const bool there = s->p < s->end;
        const u64 byte   = there ? (u8) ~*s->p : 0xFF;
        s->window |= byte << (40 - s->count);
        s->p += there;
        s->over += !there;
        s->count += 8;
    }
}

/**
 * Take a symbol off that lies between low and high in the range.
 * @param s (Av1Symbols*)
 * @param low (u32)
 * @param high (u32)
 * @return (void)
 */
static inline void sym_take(Av1Symbols* s, u32 low, u32 high) {
    const u32 range = high - low;
    const int bits  = 15 - floor_log2(range);
    s->window       = (s->window - ((u64)low << 48)) << bits;
    s->range        = range << bits;
    s->count -= bits;
    if (s->count < 0)
        sym_fill(s);
}

/**
 * Read a symbol of n values and adapt its distribution.
 * @param s (Av1Symbols*)
 * @param cdf (u16*)
 * @param n (int)
 * @return (int)
 */
static inline int sym_read(Av1Symbols* s, u16* cdf, int n) {
    const u32 value = (u32)(s->window >> 48), scale = s->range >> 8;
    u32 high, low                                   = s->range;
    int symbol = -1;
    do {
        symbol++;
        high = low;
        low  = (scale * (cdf[symbol] >> 6) >> 1) + 4 * (u32)(n - symbol - 1);
    } while (value < low);
    sym_take(s, low, high);
    if (s->fixed)
        return symbol;
    const int rate = 3 + (cdf[n] > 15) + (cdf[n] > 31) + (n > 3 ? 2 : 1);
    for (int i = 0; i < n - 1; i++)
        cdf[i] =
            (u16)(i < symbol ? cdf[i] + ((32768 - cdf[i]) >> rate) : cdf[i] - (cdf[i] >> rate));
    cdf[n] += cdf[n] < 32;
    return symbol;
}

/**
 * Read a symbol of two values.
 * @param s (Av1Symbols*)
 * @param cdf (u16*)
 * @return (bool)
 */
static inline bool sym_flag(Av1Symbols* s, u16* cdf) {
    const u32 low  = ((s->range >> 8) * (cdf[0] >> 6) >> 1) + 4;
    const bool one = (u32)(s->window >> 48) < low;
    sym_take(s, one ? 0 : low, one ? low : s->range);
    if (s->fixed)
        return one;
    const int rate = 4 + (cdf[2] > 15) + (cdf[2] > 31);
    cdf[0]         = (u16)(one ? cdf[0] + ((32768 - cdf[0]) >> rate) : cdf[0] - (cdf[0] >> rate));
    cdf[2] += cdf[2] < 32;
    return one;
}

/**
 * Read a bit that is 1 as often as low / range.
 * @param s (Av1Symbols*)
 * @param low (u32)
 * @return (bool)
 */
static inline bool sym_below(Av1Symbols* s, u32 low) {
    const bool one = (u32)(s->window >> 48) < low;
    sym_take(s, one ? 0 : low, one ? low : s->range);
    return one;
}

/**
 * Read a bit without a distribution.
 * @param s (Av1Symbols*)
 * @return (bool)
 */
static inline bool sym_bit(Av1Symbols* s) { return sym_below(s, ((s->range >> 8) << 7) + 4); }

/**
 * Read a number of n bits, the highest first.
 * @param s (Av1Symbols*)
 * @param n (int)
 * @return (int)
 */
static inline int sym_bits(Av1Symbols* s, int n) {
    int x = 0;
    while (n-- > 0)
        x = x << 1 | sym_bit(s);
    return x;
}

/**
 * Read a number below n, the smaller ones in a bit less.
 * @param s (Av1Symbols*)
 * @param n (int)
 * @return (int)
 */
static inline int sym_uniform(Av1Symbols* s, int n) {
    const int w = floor_log2((u32)n) + 1, m = (1 << w) - n, v = sym_bits(s, w - 1);
    return v < m ? v : (v << 1) - m + sym_bit(s);
}
#endif
