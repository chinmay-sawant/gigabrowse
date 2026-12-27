#include "internal.h"

typedef unsigned __int128 u128;

enum { KARA = 28, NTT = 1600, BZ = 48, TEXT = 24 };

/**
 * r = a + b over n limbs; returns the carry out.
 * @param r (u64*)
 * @param a (const u64*)
 * @param b (const u64*)
 * @param n (size_t)
 * @return (u64)
 */
static u64 add_n(u64* r, const u64* a, const u64* b, size_t n) {
    u64 c = 0;
    for (size_t i = 0; i < n; i++) {
        u128 t = (u128)a[i] + b[i] + c;
        r[i]   = (u64)t;
        c      = (u64)(t >> 64);
    }
    return c;
}

/**
 * r = a - b over n limbs; returns the borrow out.
 * @param r (u64*)
 * @param a (const u64*)
 * @param b (const u64*)
 * @param n (size_t)
 * @return (u64)
 */
static u64 sub_n(u64* r, const u64* a, const u64* b, size_t n) {
    u64 c = 0;
    for (size_t i = 0; i < n; i++) {
        u128 t = (u128)a[i] - b[i] - c;
        r[i]   = (u64)t;
        c      = (u64)(t >> 64) & 1;
    }
    return c;
}

/**
 * Add the single limb c to r in place; returns the carry out.
 * @param r (u64*)
 * @param n (size_t)
 * @param c (u64)
 * @return (u64)
 */
static u64 add_1(u64* r, size_t n, u64 c) {
    for (size_t i = 0; c && i < n; i++) {
        r[i] += c;
        c = r[i] < c;
    }
    return c;
}

/**
 * Subtract the single limb c from r in place; returns the borrow out.
 * @param r (u64*)
 * @param n (size_t)
 * @param c (u64)
 * @return (u64)
 */
static u64 sub_1(u64* r, size_t n, u64 c) {
    for (size_t i = 0; c && i < n; i++) {
        u64 t = r[i];
        r[i]  = t - c;
        c     = t < c;
    }
    return c;
}

/**
 * r = a * b + c for a one-limb b; returns the high limb.
 * @param r (u64*)
 * @param a (const u64*)
 * @param n (size_t)
 * @param b (u64)
 * @param c (u64)
 * @return (u64)
 */
static u64 mul_1(u64* r, const u64* a, size_t n, u64 b, u64 c) {
    for (size_t i = 0; i < n; i++) {
        u128 t = (u128)a[i] * b + c;
        r[i]   = (u64)t;
        c      = (u64)(t >> 64);
    }
    return c;
}

/**
 * r += a * b for a one-limb b; returns the carry limb.
 * @param r (u64*)
 * @param a (const u64*)
 * @param n (size_t)
 * @param b (u64)
 * @return (u64)
 */
static u64 addmul_1(u64* r, const u64* a, size_t n, u64 b) {
    u64 c = 0;
    for (size_t i = 0; i < n; i++) {
        u128 t = (u128)a[i] * b + r[i] + c;
        r[i]   = (u64)t;
        c      = (u64)(t >> 64);
    }
    return c;
}

/**
 * r -= a * b for a one-limb b; returns the borrow limb.
 * @param r (u64*)
 * @param a (const u64*)
 * @param n (size_t)
 * @param b (u64)
 * @return (u64)
 */
static u64 submul_1(u64* r, const u64* a, size_t n, u64 b) {
    u64 c = 0;
    for (size_t i = 0; i < n; i++) {
        u128 t = (u128)a[i] * b + c;
        u64 lo = (u64)t;
        c      = (u64)(t >> 64) + (r[i] < lo);
        r[i] -= lo;
    }
    return c;
}

/**
 * Compare two numbers of n limbs; returns -1, 0 or 1.
 * @param a (const u64*)
 * @param b (const u64*)
 * @param n (size_t)
 * @return (int)
 */
static int cmp_n(const u64* a, const u64* b, size_t n) {
    while (n--)
        if (a[n] != b[n])
            return a[n] < b[n] ? -1 : 1;
    return 0;
}

/**
 * r = a << s for s below 64.
 * @param r (u64*)
 * @param a (const u64*)
 * @param n (size_t)
 * @param s (unsigned)
 * @return (void)
 */
static void shl(u64* r, const u64* a, size_t n, unsigned s) {
    if (!s) {
        memmove(r, a, n * 8);
        return;
    }
    for (size_t i = n; i-- > 1;)
        r[i] = a[i] << s | a[i - 1] >> (64 - s);
    if (n)
        r[0] = a[0] << s;
}

/**
 * r = a >> s for s below 64; r may be a.
 * @param r (u64*)
 * @param a (const u64*)
 * @param n (size_t)
 * @param s (unsigned)
 * @return (void)
 */
static void shr(u64* r, const u64* a, size_t n, unsigned s) {
    if (!s) {
        memmove(r, a, n * 8);
        return;
    }
    for (size_t i = 0; i + 1 < n; i++)
        r[i] = a[i] >> s | a[i + 1] << (64 - s);
    if (n)
        r[n - 1] = a[n - 1] >> s;
}

/**
 * Count the limbs of a without its leading zero limbs.
 * @param a (const u64*)
 * @param n (size_t)
 * @return (size_t)
 */
static size_t trim(const u64* a, size_t n) {
    while (n && !a[n - 1])
        n--;
    return n;
}

/**
 * Multiply by the schoolbook method; r gets an + bn limbs and bn is at least 1.
 * @param r (u64*)
 * @param a (const u64*)
 * @param an (size_t)
 * @param b (const u64*)
 * @param bn (size_t)
 * @return (void)
 */
static void mul_base(u64* r, const u64* a, size_t an, const u64* b, size_t bn) {
    r[an] = mul_1(r, a, an, b[0], 0);
    for (size_t j = 1; j < bn; j++)
        r[an + j] = addmul_1(r + j, a, an, b[j]);
}

/**
 * Multiply two numbers of n limbs by Karatsuba's method; t needs 4n + 128 limbs.
 * @param r (u64*)
 * @param a (const u64*)
 * @param b (const u64*)
 * @param n (size_t)
 * @param t (u64*)
 * @return (void)
 */
static void mul_kara(u64* r, const u64* a, const u64* b, size_t n, u64* t) {
    if (n < KARA) {
        mul_base(r, a, n, b, n);
        return;
    }
    size_t h = n / 2, g = n - h, m = g + 1;
    mul_kara(r, a, b, h, t);
    mul_kara(r + 2 * h, a + h, b + h, g, t);
    u64 *sa = t, *sb = t + m, *p = t + 2 * m;
    memcpy(sa, a + h, g * 8);
    memcpy(sb, b + h, g * 8);
    sa[g] = add_1(sa + h, g - h, add_n(sa, sa, a, h));
    sb[g] = add_1(sb + h, g - h, add_n(sb, sb, b, h));
    mul_kara(p, sa, sb, m, t + 4 * m);
    sub_1(p + 2 * h, 2 * m - 2 * h, sub_n(p, p, r, 2 * h));
    sub_1(p + 2 * g, 2 * m - 2 * g, sub_n(p, p, r + 2 * h, 2 * g));
    size_t pn = MIN(2 * m, 2 * n - h);
    add_1(r + h + pn, 2 * n - h - pn, add_n(r + h, r + h, p, pn));
}

#define P 0xFFFFFFFF00000001ull
#define EPS 0xFFFFFFFFull

/**
 * Reduce a 128-bit value modulo p, using 2^64 = 2^32 - 1 and 2^96 = -1.
 * @param x (u128)
 * @return (u64)
 */
static inline u64 p_reduce(u128 x) {
    u64 lo = (u64)x, hi = (u64)(x >> 64), hh = hi >> 32, t = lo - hh, r;
    if (lo < hh)
        t -= EPS;
    u64 m = (hi & EPS) * EPS;
    r     = t + m;
    if (r < m)
        r += EPS;
    return r >= P ? r - P : r;
}

/**
 * Multiply modulo p.
 * @param a (u64)
 * @param b (u64)
 * @return (u64)
 */
static inline u64 p_mul(u64 a, u64 b) { return p_reduce((u128)a * b); }

/**
 * Add modulo p.
 * @param a (u64)
 * @param b (u64)
 * @return (u64)
 */
static inline u64 p_add(u64 a, u64 b) {
    u64 r = a + b;
    return r < a || r >= P ? r - P : r;
}

/**
 * Subtract modulo p.
 * @param a (u64)
 * @param b (u64)
 * @return (u64)
 */
static inline u64 p_sub(u64 a, u64 b) { return a >= b ? a - b : a - b + P; }

/**
 * Raise a to the power e modulo p.
 * @param a (u64)
 * @param e (u64)
 * @return (u64)
 */
static u64 p_pow(u64 a, u64 e) {
    u64 r = 1;
    for (; e; e >>= 1, a = p_mul(a, a))
        if (e & 1)
            r = p_mul(r, a);
    return r;
}

/**
 * Fill w[h + j] = (primitive 2h-th root)^j for every power of two h below n.
 * @param w (u64*)
 * @param n (size_t)
 * @param inverse (bool)
 * @return (void)
 */
static void ntt_roots(u64* w, size_t n, bool inverse) {
    u64 g = p_pow(7, (P - 1) / n);
    if (inverse)
        g = p_pow(g, P - 2);
    size_t h = n / 2;
    w[h]     = 1;
    for (size_t j = 1; j < h; j++)
        w[h + j] = p_mul(w[h + j - 1], g);
    while (h > 1) {
        h /= 2;
        for (size_t j = 0; j < h; j++)
            w[h + j] = w[2 * h + 2 * j];
    }
}

/**
 * Transform n coefficients (a power of two) in place, decimation in frequency.
 * @param a (u64*)
 * @param n (size_t)
 * @param w (const u64*)
 * @return (void)
 */
static void ntt_fwd(u64* a, size_t n, const u64* w) {
    if (n == 1)
        return;
    size_t h = n / 2;
    for (size_t j = 0; j < h; j++) {
        u64 x = a[j], y = a[j + h];
        a[j]     = p_add(x, y);
        a[j + h] = p_mul(p_sub(x, y), w[h + j]);
    }
    ntt_fwd(a, h, w);
    ntt_fwd(a + h, h, w);
}

/**
 * Undo ntt_fwd() in place with the inverse roots, up to the factor n.
 * @param a (u64*)
 * @param n (size_t)
 * @param w (const u64*)
 * @return (void)
 */
static void ntt_inv(u64* a, size_t n, const u64* w) {
    if (n == 1)
        return;
    size_t h = n / 2;
    ntt_inv(a, h, w);
    ntt_inv(a + h, h, w);
    for (size_t j = 0; j < h; j++) {
        u64 x = a[j], y = p_mul(a[j + h], w[h + j]);
        a[j]     = p_add(x, y);
        a[j + h] = p_sub(x, y);
    }
}

/**
 * Split n limbs into 4n coefficients of 16 bits.
 * @param t (u64*)
 * @param a (const u64*)
 * @param n (size_t)
 * @return (void)
 */
static void spread(u64* t, const u64* a, size_t n) {
    for (size_t i = 0; i < n; i++)
        for (int k = 0; k < 4; k++)
            t[4 * i + (size_t)k] = a[i] >> (16 * k) & 0xFFFF;
}

/**
 * Multiply by a number theoretic transform.
 * It has 16 bits per coefficient, so that sums stay below 2^32 * 2^22 < p.
 * @param r (u64*)
 * @param a (const u64*)
 * @param an (size_t)
 * @param b (const u64*)
 * @param bn (size_t)
 * @return (void)
 */
static void mul_ntt(u64* r, const u64* a, size_t an, const u64* b, size_t bn) {
    size_t n = 1;
    while (n < 4 * (an + bn))
        n *= 2;
    bool square = a == b && an == bn;
    u64 *w = xmalloc(n * 8), *x = xcalloc(n, 8), *y = square ? x : xcalloc(n, 8);
    ntt_roots(w, n, false);
    spread(x, a, an);
    ntt_fwd(x, n, w);
    if (!square) {
        spread(y, b, bn);
        ntt_fwd(y, n, w);
    }
    u64 scale = p_pow(n, P - 2);
    for (size_t i = 0; i < n; i++)
        x[i] = p_mul(p_mul(x[i], y[i]), scale);
    ntt_roots(w, n, true);
    ntt_inv(x, n, w);
    u128 c = 0;
    for (size_t i = 0; i < an + bn; i++) {
        u64 v = 0;
        for (int k = 0; k < 4; k++) {
            c += x[4 * i + (size_t)k];
            v |= (u64)(c & 0xFFFF) << (16 * k);
            c >>= 16;
        }
        r[i] = v;
    }
    free(w);
    free(x);
    if (!square)
        free(y);
}

/**
 * Multiply by the method that suits the sizes.
 * r gets an + bn limbs and must not overlap the inputs.
 * @param r (u64*)
 * @param a (const u64*)
 * @param an (size_t)
 * @param b (const u64*)
 * @param bn (size_t)
 * @return (void)
 */
static void mul(u64* r, const u64* a, size_t an, const u64* b, size_t bn) {
    if (an < bn) {
        const u64* t = a;
        a            = b;
        b            = t;
        size_t n     = an;
        an           = bn;
        bn           = n;
    }
    if (!bn) {
        memset(r, 0, an * 8);
        return;
    }
    if (bn < KARA) {
        mul_base(r, a, an, b, bn);
        return;
    }
    if (bn >= NTT && an <= 8 * bn) {
        mul_ntt(r, a, an, b, bn);
        return;
    }
    size_t step = bn >= NTT ? 4 * bn : bn;
    u64* t      = bn >= NTT ? NULL : xmalloc((4 * bn + 128) * 8);
    if (an == bn) {
        mul_kara(r, a, b, bn, t);
        free(t);
        return;
    }
    u64* p = xmalloc((step + bn) * 8);
    memset(r, 0, (an + bn) * 8);
    for (size_t i = 0; i < an; i += step) {
        size_t m = MIN(step, an - i);
        if (m == bn && t)
            mul_kara(p, a + i, b, bn, t);
        else
            mul(p, a + i, m, b, bn);
        add_1(r + i + m + bn, an - i - m, add_n(r + i, r + i, p, m + bn));
    }
    free(p);
    free(t);
}

/**
 * Return the reciprocal div_2by1() needs for the divisor d.
 * @param d (u64)
 * @return (u64)
 */
static u64 inverse_of(u64 d) { return (u64)(~(u128)0 / d); }

/**
 * Divide hi:lo by d with its reciprocal v (Moller and Granlund); returns the quotient.
 * @param hi (u64)
 * @param lo (u64)
 * @param d (u64)
 * @param v (u64)
 * @param rem (u64*)
 * @return (u64)
 */
static inline u64 div_2by1(u64 hi, u64 lo, u64 d, u64 v, u64* rem) {
    u128 q = (u128)v * hi + ((u128)hi << 64 | lo);
    u64 q1 = (u64)(q >> 64) + 1, r = lo - q1 * d;
    if (r > (u64)q) {
        q1--;
        r += d;
    }
    if (UNLIKELY(r >= d)) {
        q1++;
        r -= d;
    }
    *rem = r;
    return q1;
}

/**
 * Divide n limbs by one limb d; q may be a. Returns the remainder.
 * @param q (u64*)
 * @param a (const u64*)
 * @param n (size_t)
 * @param d (u64)
 * @return (u64)
 */
static u64 div_1(u64* q, const u64* a, size_t n, u64 d) {
    unsigned s = (unsigned)__builtin_clzll(d);
    u64 v, r = 0;
    d <<= s;
    v = inverse_of(d);
    if (s && n)
        r = a[n - 1] >> (64 - s);
    for (size_t i = n; i-- > 0;)
        q[i] = div_2by1(r, a[i] << s | (s && i ? a[i - 1] >> (64 - s) : 0), d, v, &r);
    return r >> s;
}

/**
 * Divide by Knuth's algorithm D.
 * b is normalized with n >= 2 limbs; the top n limbs of a[0, m + n) are below b.
 * q gets m limbs, the remainder is left in a[0, n) and what is above becomes zero.
 * @param q (u64*)
 * @param a (u64*)
 * @param m (size_t)
 * @param b (const u64*)
 * @param n (size_t)
 * @return (void)
 */
static void div_base(u64* q, u64* a, size_t m, const u64* b, size_t n) {
    u64 d = b[n - 1], e = b[n - 2], v = inverse_of(d);
    for (size_t j = m; j-- > 0;) {
        u64 *u       = a + j, qh, rh;
        bool settled = false;
        if (u[n] >= d) {
            qh      = ~0ull;
            rh      = u[n - 1] + d;
            settled = rh < d;
        } else
            qh = div_2by1(u[n], u[n - 1], d, v, &rh);
        while (!settled && (u128)qh * e > ((u128)rh << 64 | u[n - 2])) {
            qh--;
            rh += d;
            settled = rh < d;
        }
        u64 c = submul_1(u, b, n, qh);
        if (u[n] < c) {
            qh--;
            add_n(u, u, b, n);
        }
        u[n] = 0;
        q[j] = qh;
    }
}

static void div_3h2h(u64* q, u64* a, const u64* b, size_t h, u64* t);

/**
 * Divide a[0, 2n) by b[0, n) recursively, where the upper half of a is below b.
 * q gets n limbs; the remainder is left in a[0, n) with zeros above. t has n limbs.
 * @param q (u64*)
 * @param a (u64*)
 * @param b (const u64*)
 * @param n (size_t)
 * @param t (u64*)
 * @return (void)
 */
static void div_2n1n(u64* q, u64* a, const u64* b, size_t n, u64* t) {
    if (n <= BZ || n & 1) {
        div_base(q, a, n, b, n);
        return;
    }
    div_3h2h(q + n / 2, a + n / 2, b, n / 2, t);
    div_3h2h(q, a, b, n / 2, t);
}

/**
 * Divide the 3h limbs of a by the 2h limbs of b; q gets h limbs, a keeps the remainder.
 * @param q (u64*)
 * @param a (u64*)
 * @param b (const u64*)
 * @param h (size_t)
 * @param t (u64*)
 * @return (void)
 */
static void div_3h2h(u64* q, u64* a, const u64* b, size_t h, u64* t) {
    if (cmp_n(a + 2 * h, b + h, h) < 0)
        div_2n1n(q, a + h, b + h, h, t);
    else {
        memset(q, 0xFF, h * 8);
        memset(a + 2 * h, 0, h * 8);
        a[2 * h] = add_n(a + h, a + h, b + h, h);
    }
    mul(t, q, h, b, h);
    i64 top = (i64)a[2 * h] - (i64)sub_n(a, a, t, 2 * h);
    while (top < 0) {
        top += (i64)add_n(a, a, b, 2 * h);
        sub_1(q, h, 1);
    }
    a[2 * h] = 0;
}

/**
 * Divide a by b, which has no leading zero limb and is no longer than a.
 * q gets an - bn + 1 limbs, r gets bn; either may be NULL.
 * @param q (u64*)
 * @param r (u64*)
 * @param a (const u64*)
 * @param an (size_t)
 * @param b (const u64*)
 * @param bn (size_t)
 * @return (void)
 */
static void divmod(u64* q, u64* r, const u64* a, size_t an, const u64* b, size_t bn) {
    if (bn == 1) {
        u64 *t = q ? q : xmalloc(an * 8), m = div_1(t, a, an, b[0]);
        if (r)
            r[0] = m;
        if (!q)
            free(t);
        return;
    }
    size_t n   = bn, blocks;
    unsigned s = (unsigned)__builtin_clzll(b[bn - 1]);
    if (bn >= BZ && an - bn >= BZ) {
        size_t k = 1;
        while (bn > k * BZ)
            k *= 2;
        n = (bn + k - 1) / k * k;
    }
    size_t pad = n - bn, un = an + pad + 1;
    u64* d = xcalloc(n, 8);
    shl(d + pad, b, bn, s);
    if (n == bn && !(bn >= BZ && an - bn >= BZ)) {
        u64 *u = xcalloc(un, 8), *qt = xmalloc((an - bn + 1) * 8);
        memcpy(u, a, an * 8);
        shl(u, u, un, s);
        div_base(qt, u, an - bn + 1, d, bn);
        if (q)
            memcpy(q, qt, (an - bn + 1) * 8);
        if (r)
            shr(r, u, bn, s);
        free(u);
        free(qt);
        free(d);
        return;
    }
    blocks = (un + n - 1) / n + 1;
    u64 *u = xcalloc(blocks * n, 8), *qt = xcalloc(blocks * n, 8), *t = xmalloc(n * 8);
    memcpy(u + pad, a, an * 8);
    shl(u + pad, u + pad, an + 1, s);
    for (size_t i = blocks - 1; i-- > 0;)
        div_2n1n(qt + i * n, u + i * n, d, n, t);
    if (q)
        memcpy(q, qt, (an - bn + 1) * 8);
    if (r)
        shr(r, u + pad, bn, s);
    free(u);
    free(qt);
    free(t);
    free(d);
}

#define LIMBS(n) (((size_t)(n) + 1) / 2)
#define AS_LIMBS(d) ((u64*)(void*)(d))

/**
 * Multiply digit arrays padded to an even count; r must not overlap the inputs.
 * @param r (u32*)
 * @param a (const u32*)
 * @param an (u32)
 * @param b (const u32*)
 * @param bn (u32)
 * @return (void)
 */
void jmag_mul(u32* r, const u32* a, u32 an, const u32* b, u32 bn) {
    mul(AS_LIMBS(r), AS_LIMBS(a), LIMBS(an), AS_LIMBS(b), LIMBS(bn));
}

/**
 * Divide digit arrays padded to an even count, an >= bn; q or r may be NULL.
 * @param q (u32*)
 * @param r (u32*)
 * @param a (const u32*)
 * @param an (u32)
 * @param b (const u32*)
 * @param bn (u32)
 * @return (void)
 */
void jmag_divmod(u32* q, u32* r, const u32* a, u32 an, const u32* b, u32 bn) {
    divmod(AS_LIMBS(q), AS_LIMBS(r), AS_LIMBS(a), LIMBS(an), AS_LIMBS(b), LIMBS(bn));
}

typedef struct Powers {
    u64* p[40];
    size_t n[40];
    int count;
    unsigned per;
    u64 unit;
    int radix;
} Powers;

/**
 * Start the table with the largest power of radix that fits a limb.
 * @param w (Powers*)
 * @param radix (int)
 * @return (void)
 */
static void powers_init(Powers* w, int radix) {
    *w = (Powers){.radix = radix, .per = 1, .unit = (u64)radix};
    while (w->unit <= UINT64_MAX / (u64)radix) {
        w->unit *= (u64)radix;
        w->per++;
    }
    w->p[0]    = xmalloc(8);
    w->p[0][0] = w->unit;
    w->n[0]    = 1;
    w->count   = 1;
}

/**
 * Append the square of the last power to the table.
 * @param w (Powers*)
 * @return (void)
 */
static void powers_grow(Powers* w) {
    int k    = w->count++;
    size_t n = w->n[k - 1];
    w->p[k]  = xmalloc(2 * n * 8);
    mul(w->p[k], w->p[k - 1], n, w->p[k - 1], n);
    w->n[k] = trim(w->p[k], 2 * n);
}

/**
 * Free the powers in the table, not the table itself.
 * @param w (Powers*)
 * @return (void)
 */
static void powers_free(Powers* w) {
    for (int k = 0; k < w->count; k++)
        free(w->p[k]);
}

static const char digit_chars[] = "0123456789abcdefghijklmnopqrstuvwxyz";

/**
 * Write a, which is destroyed, as exactly `width` digits; false when interrupted.
 * @param cx (JSContext*)
 * @param w (Powers*)
 * @param a (u64*)
 * @param n (size_t)
 * @param out (char*)
 * @param width (size_t)
 * @return (bool)
 */
static bool put_digits(JSContext* cx, Powers* w, u64* a, size_t n, char* out, size_t width) {
    n = trim(a, n);
    if (n <= TEXT) {
        size_t at = width;
        while (n && at) {
            u64 r = div_1(a, a, n, w->unit);
            n     = trim(a, n);
            for (unsigned i = 0; i < w->per && at; i++) {
                out[--at] = digit_chars[r % (u64)w->radix];
                r /= (u64)w->radix;
            }
        }
        memset(out, '0', at);
        return true;
    }
    if (n > 2000 && !jerr_interrupt(cx))
        return false;
    int k = w->count - 1;
    while (k && (w->n[k] > (n + 1) / 2 + 1 || w->n[k] > n))
        k--;
    size_t pn = w->n[k], low = (size_t)w->per << k;
    u64 *q = xmalloc((n - pn + 1) * 8), *r = xmalloc(pn * 8);
    divmod(q, r, a, n, w->p[k], pn);
    bool ok = put_digits(cx, w, q, n - pn + 1, out, width - low) &&
              put_digits(cx, w, r, pn, out + width - low, low);
    free(q);
    free(r);
    return ok;
}

/**
 * Convert to a string in radix 2 to 36; JS_EXCEPTION when interrupted.
 * @param cx (JSContext*)
 * @param b (JSBigInt*)
 * @param radix (int)
 * @return (JSValue)
 */
JSValue jbig_to_string(JSContext* cx, JSBigInt* b, int radix) {
    if (!b->n)
        return jstr_char(cx->rt, '0');
    size_t bits = (size_t)b->n * 32 - (size_t)__builtin_clz(b->d[b->n - 1]), len;
    int shift   = radix & (radix - 1) ? 0 : __builtin_ctz((unsigned)radix);
    if (shift)
        len = (bits + (size_t)shift - 1) / (size_t)shift;
    else
        len = (size_t)((f64)bits / log2(radix)) + 2;
    char* out = xmalloc(len);
    if (shift) {
        for (size_t i = 0; i < len; i++) {
            size_t p = i * (size_t)shift, k = p / 32;
            u64 v            = b->d[k] | (u64)(k + 1 < b->n ? b->d[k + 1] : 0) << 32;
            out[len - 1 - i] = digit_chars[v >> (p % 32) & (u64)(radix - 1)];
        }
    } else {
        size_t n = LIMBS(b->n);
        Powers w;
        powers_init(&w, radix);
        while (2 * w.n[w.count - 1] < n)
            powers_grow(&w);
        u64* t = xmalloc(n * 8);
        memcpy(t, b->d, n * 8);
        bool ok = put_digits(cx, &w, t, n, out, len);
        free(t);
        powers_free(&w);
        if (!ok) {
            free(out);
            return JS_EXCEPTION;
        }
    }
    size_t skip = 0;
    while (skip < len && out[skip] == '0')
        skip++;
    JSString* s = jstr_alloc(cx->rt, (u32)(len - skip) + b->neg, false);
    if (b->neg)
        s->l[0] = '-';
    memcpy(s->l + b->neg, out + skip, len - skip);
    free(out);
    return vcell(s);
}

/**
 * Value of a digit character in radix 36, or 99 when it is none.
 * @param c (char)
 * @return (int)
 */
static int digit_value(char c) {
    return ch_digit(c) ? c - '0' : ch_alpha(c) ? ch_lower(c) - 'a' + 10 : 99;
}

/**
 * Number of limbs get_digits() needs for n digits.
 * @param w (const Powers*)
 * @param n (size_t)
 * @return (size_t)
 */
static size_t digits_limbs(const Powers* w, size_t n) { return n / w->per + 2; }

/**
 * Read n digits into r, which has digits_limbs(n) limbs; all of them are written.
 * @param cx (JSContext*)
 * @param w (Powers*)
 * @param p (const char*)
 * @param n (size_t)
 * @param r (u64*)
 * @return (bool)
 */
static bool get_digits(JSContext* cx, Powers* w, const char* p, size_t n, u64* r) {
    size_t rn = digits_limbs(w, n), used = 0;
    if (n <= (size_t)w->per * TEXT) {
        memset(r, 0, rn * 8);
        for (size_t i = 0; i < n;) {
            size_t m = (n - i) % w->per ? (n - i) % w->per : w->per;
            u64 v    = 0;
            for (size_t e = i + m; i < e; i++)
                v = v * (u64)w->radix + (u64)digit_value(p[i]);
            u64 c = mul_1(r, r, used, w->unit, v);
            if (c)
                r[used++] = c;
        }
        return true;
    }
    if (n > 40000 && !jerr_interrupt(cx))
        return false;
    int k = 0;
    while (((size_t)w->per << (k + 1)) < n)
        k++;
    while (w->count <= k)
        powers_grow(w);
    size_t low = (size_t)w->per << k, hn = digits_limbs(w, n - low), ln = digits_limbs(w, low),
           pn = w->n[k];
    u64 *h = xmalloc(hn * 8), *l = xmalloc(ln * 8), *t = xcalloc(hn + pn + ln, 8);
    bool ok = get_digits(cx, w, p, n - low, h) && get_digits(cx, w, p + n - low, low, l);
    if (ok) {
        size_t m = trim(h, hn);
        if (m)
            mul(t, h, m, w->p[k], pn);
        add_1(t + ln, hn + pn, add_n(t, t, l, ln));
        size_t tn = trim(t, hn + pn + ln);
        memset(r, 0, rn * 8);
        memcpy(r, t, MIN(tn, rn) * 8);
    }
    free(h);
    free(l);
    free(t);
    return ok;
}

/**
 * Parse n digits; undefined for a bad or missing digit, RangeError when too large.
 * @param cx (JSContext*)
 * @param p (const char*)
 * @param n (size_t)
 * @param radix (int)
 * @return (JSValue)
 */
JSValue jbig_parse(JSContext* cx, const char* p, size_t n, int radix) {
    if (!n)
        return JS_UNDEFINED;
    for (size_t i = 0; i < n; i++)
        if (digit_value(p[i]) >= radix)
            return JS_UNDEFINED;
    while (n > 1 && *p == '0') {
        p++;
        n--;
    }
    int shift = radix & (radix - 1) ? 0 : __builtin_ctz((unsigned)radix);
    if ((f64)n * log2(radix) > (f64)BIG_MAX_DIGITS * 32)
        return jerr_range(cx, "Maximum BigInt size exceeded");
    if (shift) {
        JSBigInt* b = jbig_alloc(cx, (u32)((n * (size_t)shift + 31) / 32));
        for (size_t i = 0; i < n; i++) {
            size_t at = i * (size_t)shift, k = at / 32;
            u64 v = (u64)digit_value(p[n - 1 - i]) << (at % 32);
            b->d[k] |= (u32)v;
            if (v >> 32 && k + 1 < b->n)
                b->d[k + 1] |= (u32)(v >> 32);
        }
        return jbig_norm(b);
    }
    Powers w;
    powers_init(&w, radix);
    size_t rn = digits_limbs(&w, n);
    u64* r    = xmalloc(rn * 8);
    bool ok   = get_digits(cx, &w, p, n, r);
    powers_free(&w);
    JSBigInt* b = NULL;
    if (ok) {
        rn = trim(r, rn);
        b  = jbig_alloc(cx, (u32)rn * 2);
        if (rn)
            memcpy(b->d, r, rn * 8);
    }
    free(r);
    return ok ? jbig_norm(b) : JS_EXCEPTION;
}
