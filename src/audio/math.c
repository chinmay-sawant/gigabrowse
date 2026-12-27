#include "internal.h"

#define LN2_HI 6.93147180369123816490e-01
#define LN2_LO 1.90821492927058770002e-10
#define PIO2_HI 1.57079632673412561417e+00
#define PIO2_LO 6.07710050650619224932e-11

/**
 * Return 2 to a whole power, 0 or infinity where that does not fit.
 * @param k (int)
 * @return (f64)
 */
static f64 two_to(int k) {
    if (k < -1022)
        return 0;
    if (k > 1023)
        return INFINITY;
    const u64 bits = (u64)(k + 1023) << 52;
    f64 d;
    memcpy(&d, &bits, sizeof d);
    return d;
}

/**
 * Return a sum of powers of x by Horner's rule.
 * @param c (const f64*) highest power first
 * @param n (int)
 * @param x (f64)
 * @return (f64)
 */
static f64 horner(const f64* c, int n, f64 x) {
    f64 v = c[0];
    for (int i = 1; i < n; i++)
        v = v * x + c[i];
    return v;
}

/**
 * Return e to a power.
 * @param x (f64)
 * @return (f64)
 */
f64 audio_exp(f64 x) {
    static const f64 c[] = {1.0 / 6227020800,
                            1.0 / 479001600,
                            1.0 / 39916800,
                            1.0 / 3628800,
                            1.0 / 362880,
                            1.0 / 40320,
                            1.0 / 5040,
                            1.0 / 720,
                            1.0 / 120,
                            1.0 / 24,
                            1.0 / 6,
                            0.5,
                            1,
                            1};
    if (!(x > -745))
        return x != x ? x : 0;
    if (x > 709.7)
        return INFINITY;
    const f64 k = floor(x * 1.44269504088896340736 + 0.5);
    const f64 r = (x - k * LN2_HI) - k * LN2_LO;
    return horner(c, ARRAY_LEN(c), r) * two_to((int)k);
}

/**
 * Return the natural logarithm of a positive number.
 * @param x (f64)
 * @return (f64)
 */
f64 audio_log(f64 x) {
    static const f64 c[] = {1.0 / 23, 1.0 / 21, 1.0 / 19, 1.0 / 17, 1.0 / 15, 1.0 / 13,
                            1.0 / 11, 1.0 / 9,  1.0 / 7,  1.0 / 5,  1.0 / 3,  1};
    if (!(x > 0))
        return x == 0 ? -INFINITY : NAN;
    if (isinf(x))
        return x;
    int k = 0;
    if (x < 2.2250738585072014e-308) {
        x *= 18014398509481984.0;
        k = -54;
    }
    u64 bits;
    memcpy(&bits, &x, sizeof bits);
    k += (int)(bits >> 52) - 1023;
    bits = (bits & 0xFFFFFFFFFFFFFull) | 0x3FF0000000000000ull;
    f64 m;
    memcpy(&m, &bits, sizeof m);
    if (m > 1.41421356237309504880) {
        m /= 2;
        k++;
    }
    const f64 s = (m - 1) / (m + 1);
    return k * LN2_HI + (2 * s * horner(c, ARRAY_LEN(c), s * s) + k * LN2_LO);
}

/**
 * Return x to the power of y, for x not below 0.
 * @param x (f64)
 * @param y (f64)
 * @return (f64)
 */
f64 audio_pow(f64 x, f64 y) {
    if (y == 0 || x == 1)
        return 1;
    if (x == 0)
        return y > 0 ? 0 : INFINITY;
    return audio_exp(y * audio_log(x));
}

/**
 * Return the sine of an angle and a number of quarter turns.
 * @param x (f64)
 * @param quarter (i64)
 * @return (f64)
 */
static f64 turned(f64 x, i64 quarter) {
    static const f64 s[] = {1.0 / 355687428096000,
                            -1.0 / 1307674368000,
                            1.0 / 6227020800,
                            -1.0 / 39916800,
                            1.0 / 362880,
                            -1.0 / 5040,
                            1.0 / 120,
                            -1.0 / 6,
                            1};
    static const f64 c[] = {1.0 / 20922789888000,
                            -1.0 / 87178291200,
                            1.0 / 479001600,
                            -1.0 / 3628800,
                            1.0 / 40320,
                            -1.0 / 720,
                            1.0 / 24,
                            -0.5,
                            1};
    if (!(fabs(x) < 1e9))
        return isfinite(x) ? 0 : NAN;
    const f64 k = floor(x / (PI / 2) + 0.5), r = (x - k * PIO2_HI) - k * PIO2_LO;
    quarter     = (quarter + (i64)k) & 3;
    const f64 v = quarter & 1 ? horner(c, ARRAY_LEN(c), r * r) : r * horner(s, ARRAY_LEN(s), r * r);
    return quarter & 2 ? -v : v;
}

/**
 * Return the sine of an angle; angles beyond 1e9 give 0.
 * @param x (f64)
 * @return (f64)
 */
f64 audio_sin(f64 x) { return turned(x, 0); }

/**
 * Return the cosine of an angle; angles beyond 1e9 give 0.
 * @param x (f64)
 * @return (f64)
 */
f64 audio_cos(f64 x) { return turned(x, 1); }

/**
 * Return the arc tangent of a number from 0 to 1.
 * @param x (f64)
 * @return (f64)
 */
static f64 arc(f64 x) {
    const bool far = x > 0.41421356237309503;
    const f64 r = far ? (x - 1) / (x + 1) : x, q = r * r;
    f64 v = 0;
    for (int k = 41; k >= 1; k -= 2)
        v = 1.0 / k - q * v;
    return (far ? PI / 4 : 0) + r * v;
}

/**
 * Return the angle of a point as seen from the origin.
 * @param y (f64)
 * @param x (f64)
 * @return (f64) -pi to pi
 */
f64 audio_atan2(f64 y, f64 x) {
    const f64 ax = fabs(x), ay = fabs(y);
    if (ax == 0 && ay == 0)
        return 0;
    f64 v = ay <= ax ? arc(ay / ax) : PI / 2 - arc(ax / ay);
    if (x < 0)
        v = PI - v;
    return y < 0 ? -v : v;
}

struct AudioFft {
    int n;
    u32* swap;
    f64 *re, *im;
};

/**
 * Return the tables for transforms of n numbers.
 * @param n (int) a power of 2
 * @return (const AudioFft*) shared, never freed
 */
const AudioFft* audio_fft(int n) {
    static _Atomic(const AudioFft*) made[17];
    int bits = 0;
    while (1 << bits < n)
        bits++;
    const AudioFft* have = atomic_load(&made[bits]);
    if (have)
        return have;
    AudioFft* f = xcalloc(1, sizeof *f);
    f->n        = n;
    f->swap     = xcalloc((size_t)n, sizeof *f->swap);
    f->re       = xcalloc((size_t)n / 2 + 1, sizeof *f->re);
    f->im       = xcalloc((size_t)n / 2 + 1, sizeof *f->im);
    for (int i = 0; i < n; i++)
        f->swap[i] = f->swap[i >> 1] >> 1 | (i & 1 ? (u32)n >> 1 : 0);
    for (int i = 0; i < n / 2; i++) {
        f->re[i] = audio_cos(2 * PI * i / n);
        f->im[i] = -audio_sin(2 * PI * i / n);
    }
    if (atomic_compare_exchange_strong(&made[bits], &have, f))
        return f;
    free(f->swap);
    free(f->re);
    free(f->im);
    free(f);
    return have;
}

/**
 * Transform complex numbers in place.
 * @param f (const AudioFft*)
 * @param re (f64* restrict)
 * @param im (f64* restrict)
 * @param inverse (bool) back again, n times too large
 * @return (void)
 */
void audio_fft_run(const AudioFft* f, f64* restrict re, f64* restrict im, bool inverse) {
    const int n = f->n;
    if (inverse) {
        audio_fft_run(f, im, re, false);
        return;
    }
    for (int i = 0; i < n; i++) {
        const int k = (int)f->swap[i];
        if (k > i) {
            const f64 a = re[i], b = im[i];
            re[i] = re[k];
            im[i] = im[k];
            re[k] = a;
            im[k] = b;
        }
    }
    for (int half = 1; half < n; half *= 2) {
        const int step = n / 2 / half;
        for (int at = 0; at < n; at += 2 * half)
            for (int i = 0; i < half; i++) {
                const f64 wr = f->re[i * step], wi = f->im[i * step];
                const int p = at + i, q = p + half;
                const f64 a = re[q] * wr - im[q] * wi, b = re[q] * wi + im[q] * wr;
                re[q] = re[p] - a;
                im[q] = im[p] - b;
                re[p] += a;
                im[p] += b;
            }
    }
}
