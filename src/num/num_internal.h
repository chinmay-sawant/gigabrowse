#ifndef NUM_INTERNAL_H
#define NUM_INTERNAL_H
#include "base.h"

typedef struct Pow10 {
    u64 hi, lo;
} Pow10;

#define POW10_MIN (-342)
#define POW10_MAX 324
extern const Pow10 num_pow10[POW10_MAX - POW10_MIN + 1];

/**
 * Return floor(log2(10^q)).
 * @param q (int)
 * @return (int)
 */
static inline int num_log2_pow10(int q) { return (q * 217706) >> 16; }

/**
 * Tell whether the table entry of 10^q is exact.
 * @param q (int)
 * @return (bool)
 */
static inline bool num_pow10_exact(int q) { return q >= 0 && q <= 55; }

/**
 * Return the bit pattern of a double.
 * @param v (f64)
 * @return (u64)
 */
static inline u64 num_bits(f64 v) {
    u64 b;
    memcpy(&b, &v, 8);
    return b;
}

/**
 * Return the double with this bit pattern.
 * @param b (u64)
 * @return (f64)
 */
static inline f64 num_from_bits(u64 b) {
    f64 v;
    memcpy(&v, &b, 8);
    return v;
}

/**
 * |v| = m * 2^e for finite v.
 * @param v (f64)
 * @param e (int*)
 * @return (u64)
 */
static inline u64 num_decompose(f64 v, int* e) {
    u64 b = num_bits(v), m = b & ((1ull << 52) - 1);
    int be = (int)(b >> 52 & 0x7FF);
    *e     = (be ? be : 1) - 1075;
    return be ? m | 1ull << 52 : m;
}
#endif
