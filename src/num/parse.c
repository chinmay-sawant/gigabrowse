#include "num.h"
#include "num_internal.h"

typedef struct Big {
    u32 n, w[200];
} Big;

/**
 * Compute b = b * mul + add; panics beyond the capacity.
 * @param b (Big*)
 * @param mul (u32)
 * @param add (u32)
 * @return (void)
 */
static void big_mul_add(Big* b, u32 mul, u32 add) {
    u64 c = add;
    for (u32 i = 0; i < b->n; i++) {
        c += (u64)b->w[i] * mul;
        b->w[i] = (u32)c;
        c >>= 32;
    }
    if (!c)
        return;
    if (b->n == ARRAY_LEN(b->w))
        panic("num: bignum overflow");
    b->w[b->n++] = (u32)c;
}

/**
 * Return a big number with this value.
 * @param v (u64)
 * @return (Big)
 */
static Big big_from(u64 v) {
    return (Big){.n = v >> 32 ? 2 : v != 0, .w = {(u32)v, (u32)(v >> 32)}};
}

/**
 * Multiply by 5^e, e >= 0.
 * @param b (Big*)
 * @param e (int)
 * @return (void)
 */
static void big_mul_pow5(Big* b, int e) {
    for (; e >= 13; e -= 13)
        big_mul_add(b, 1220703125, 0);
    u32 p = 1;
    while (e-- > 0)
        p *= 5;
    big_mul_add(b, p, 0);
}

/**
 * Shift left by s bits.
 * @param b (Big*)
 * @param s (int)
 * @return (void)
 */
static void big_shl(Big* b, int s) {
    u32 words = (u32)s / 32;
    if (b->n + words > ARRAY_LEN(b->w))
        panic("num: bignum overflow");
    big_mul_add(b, 1u << (s & 31), 0);
    memmove(b->w + words, b->w, b->n * sizeof *b->w);
    memset(b->w, 0, words * sizeof *b->w);
    b->n += words;
}

/**
 * Compare two big numbers; -1, 0 or 1.
 * @param a (const Big*)
 * @param b (const Big*)
 * @return (int)
 */
static int big_cmp(const Big* a, const Big* b) {
    if (a->n != b->n)
        return a->n < b->n ? -1 : 1;
    for (u32 i = a->n; i--;)
        if (a->w[i] != b->w[i])
            return a->w[i] < b->w[i] ? -1 : 1;
    return 0;
}

/**
 * Bits of the double nearest (hi:mid:rest) * 2^e2, ties to even. The top bit of hi must be set.
 * @param hi (u64)
 * @param mid (u64)
 * @param rest (bool)
 * @param e2 (int)
 * @return (u64)
 */
static u64 round_192(u64 hi, u64 mid, bool rest, int e2) {
    int exp = e2 + 191;
    if (exp > 1023)
        return 0x7FFull << 52;
    int drop = 11;
    if (exp < -1022)
        drop += -1022 - exp;
    if (drop > 64)
        return 0;
    u64 m = drop == 64 ? 0 : hi >> drop, half = hi >> (drop - 1) & 1;
    bool sticky = (hi & ((1ull << (drop - 1)) - 1)) || mid || rest;
    m += half && (sticky || (m & 1));
    return exp < -1022 ? m : ((u64)(exp + 1022) << 52) + m;
}

/**
 * Bits of w * (t:u) * 2^e2 rounded to nearest; w != 0.
 * @param w (u64)
 * @param t (u64)
 * @param u (u64)
 * @param e2 (int)
 * @return (u64)
 */
static u64 round_product(u64 w, u64 t, u64 u, int e2) {
    int lz = __builtin_clzll(w);
    w <<= lz;
    unsigned __int128 a = (unsigned __int128)w * u, b = (unsigned __int128)w * t + (u64)(a >> 64);
    u64 hi = (u64)(b >> 64), mid = (u64)b, lo = (u64)a;
    e2 -= lz;
    if (!(hi >> 63)) {
        hi  = hi << 1 | mid >> 63;
        mid = mid << 1 | lo >> 63;
        lo <<= 1;
        e2--;
    }
    return round_192(hi, mid, lo != 0, e2);
}

/**
 * The text's value lies between adjacent doubles a and a+1 (as bits). Decide against their
 * midpoint. p points at the first significant digit; exp10 is the exponent of that digit.
 * @param p (const char*)
 * @param end (const char*)
 * @param exp10 (i64)
 * @param a (u64)
 * @return (u64)
 */
static u64 decide_exact(const char* p, const char* end, i64 exp10, u64 a) {
    Big x     = {.n = 0};
    int nd    = 0;
    bool more = false;
    for (; p < end; p++) {
        if (*p == '.')
            continue;
        if (nd < 800) {
            big_mul_add(&x, 10, (u32)(*p - '0'));
            nd++;
        } else if (*p != '0') {
            more = true;
            break;
        }
    }
    if (more) {
        big_mul_add(&x, 10, 1);
        nd++;
    }
    int e5 = (int)exp10 - (nd - 1), e2;
    Big y  = big_from(num_decompose(num_from_bits(a), &e2) * 2 + 1);
    int sh = e5 - (e2 - 1);
    if (e5 >= 0)
        big_mul_pow5(&x, e5);
    else
        big_mul_pow5(&y, -e5);
    if (sh >= 0)
        big_shl(&x, sh);
    else
        big_shl(&y, -sh);
    int c = big_cmp(&x, &y);
    return a + (c > 0 || (c == 0 && (a & 1)));
}

/**
 * Add a decimal exponent at s, if there is one, to *exp and return the end of it.
 * @param s (const char*)
 * @param end (const char*)
 * @param exp (i64*)
 * @return (const char*)
 */
static const char* parse_exponent(const char* s, const char* end, i64* exp) {
    if (s >= end || (*s | 32) != 'e')
        return s;
    const char* q = s + 1;
    bool eneg     = false;
    if (q < end && (*q == '+' || *q == '-'))
        eneg = *q++ == '-';
    if (q >= end || !ch_digit(*q))
        return s;
    i64 x = 0;
    for (; q < end && ch_digit(*q); q++)
        if (x < (i64)1 << 58)
            x = x * 10 + (*q - '0');
    *exp += eneg ? -x : x;
    return q;
}

/**
 * Parse the longest decimal literal prefix, correctly rounded. See num.h.
 * @param p (const char*)
 * @param n (size_t)
 * @param allow_inf (bool)
 * @param used (size_t*)
 * @return (f64)
 */
f64 num_parse(const char* p, size_t n, bool allow_inf, size_t* used) {
    static const f64 P10[] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                              1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                              1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    const char *s = p, *end = p + n, *first = NULL, *dot = NULL;
    *used    = 0;
    bool neg = false;
    if (s < end && (*s == '+' || *s == '-'))
        neg = *s++ == '-';
    if (allow_inf && end - s >= 8 && !memcmp(s, "Infinity", 8)) {
        *used = (size_t)(s - p) + 8;
        return neg ? -__builtin_inf() : __builtin_inf();
    }
    u64 w    = 0;
    int nd   = 0;
    i64 exp  = 0;
    bool any = false, tail = false;
    for (; s < end; s++) {
        if (*s == '.' && !dot) {
            dot = s;
            continue;
        }
        if (!ch_digit(*s))
            break;
        any = true;
        if (first || *s != '0') {
            if (!first)
                first = s;
            if (nd < 19) {
                w = w * 10 + (u64)(*s - '0');
                nd++;
            } else {
                tail |= *s != '0';
                exp++;
            }
        }
        if (dot)
            exp--;
    }
    if (!any)
        return 0;
    const char* digits_end = s;
    s                      = parse_exponent(s, end, &exp);
    *used                  = (size_t)(s - p);
    f64 v;
    if (!w || exp < POW10_MIN)
        v = 0;
    else if (exp > 308)
        v = __builtin_inf();
    else if (!tail && w <= 1ull << 53 && exp >= -22 && exp <= 22)
        v = exp < 0 ? (f64)w / P10[-exp] : (f64)w * P10[exp];
    else {
        int q = (int)exp, e2 = num_log2_pow10(q) - 127;
        Pow10 g = num_pow10[q - POW10_MIN];
        u64 lo = round_product(w, g.hi, g.lo, e2), hi = lo;
        bool inexact = !num_pow10_exact(q);
        if (inexact || tail) {
            u64 l = g.lo + inexact;
            hi    = round_product(w + tail, g.hi + (l < g.lo), l, e2);
        }
        if (lo != hi)
            lo = decide_exact(first, digits_end, exp + nd - 1, lo);
        v = num_from_bits(lo);
    }
    return neg ? -v : v;
}

/**
 * Return the value of a digit in radix up to 36, or 99.
 * @param c (char)
 * @return (int)
 */
static int digit_value(char c) {
    return ch_digit(c) ? c - '0' : ch_alpha(c) ? ch_lower(c) - 'a' + 10 : 99;
}

/**
 * Parse the leading digits of a radix; *used is their number, 0 when there are none.
 * @param p (const char*)
 * @param n (size_t)
 * @param radix (int)
 * @param used (size_t*)
 * @return (f64)
 */
f64 num_parse_radix(const char* p, size_t n, int radix, size_t* used) {
    size_t i = 0;
    u64 w    = 0;
    int d;
    for (; i < n && w < 1ull << 58; i++) {
        if ((d = digit_value(p[i])) >= radix) {
            *used = i;
            return (f64)w;
        }
        w = w * (u64)radix + (u64)d;
    }
    if (i == n) {
        *used = n;
        return (f64)w;
    }
    Big b = big_from(w);
    for (; i < n; i++) {
        if ((d = digit_value(p[i])) >= radix)
            break;
        if (b.n <= 32)
            big_mul_add(&b, (u32)radix, (u32)d);
    }
    *used = i;
    if (b.n > 32)
        return __builtin_inf();
    if (b.n <= 2)
        return (f64)((u64)b.w[1] << 32 | b.w[0]);
    int lz = __builtin_clz(b.w[b.n - 1]);
    if (lz)
        big_mul_add(&b, 1u << lz, 0);
    bool rest = false;
    for (u32 j = 0; j + 2 < b.n; j++)
        rest |= b.w[j] != 0;
    u64 hi = (u64)b.w[b.n - 1] << 32 | b.w[b.n - 2];
    return num_from_bits(round_192(hi, 0, rest, (int)b.n * 32 - lz - 192));
}
