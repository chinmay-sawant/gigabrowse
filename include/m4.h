#ifndef M4_H
#define M4_H
#include "base.h"

typedef struct M4 {
    f64 m[16];
} M4;

/**
 * Multiply two column-major 4x4 matrices into r: a applied after b. r may be a or b.
 * @param r (f64*)
 * @param a (const f64*)
 * @param b (const f64*)
 * @return (void)
 */
static inline void m4_mul_arr(f64* r, const f64* a, const f64* b) {
    f64 t[16];
    for (int c = 0; c < 4; c++)
        for (int i = 0; i < 4; i++) {
            f64 v = 0;
            for (int k = 0; k < 4; k++)
                v += a[k * 4 + i] * b[c * 4 + k];
            t[c * 4 + i] = v;
        }
    memcpy(r, t, sizeof t);
}

/**
 * Return the matrix that applies b first, then a.
 * @param a (const M4*)
 * @param b (const M4*)
 * @return (M4)
 */
static inline M4 m4_mul(const M4* a, const M4* b) {
    M4 r;
    m4_mul_arr(r.m, a->m, b->m);
    return r;
}

#endif
