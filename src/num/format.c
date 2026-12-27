#include "num.h"
#include "num_internal.h"

static const char DIGITS[] = "0123456789abcdefghijklmnopqrstuvwxyz";

/**
 * Copy n characters to out and return n.
 * @param out (char*)
 * @param s (const char*)
 * @param n (int)
 * @return (int)
 */
static int put(char* out, const char* s, int n) {
    memcpy(out, s, (size_t)n);
    return n;
}

/**
 * Write v in decimal and return the number of digits.
 * @param out (char*)
 * @param v (u64)
 * @return (int)
 */
static int put_u64(char* out, u64 v) {
    char tmp[20];
    int i = 20;
    do
        tmp[--i] = (char)('0' + v % 10);
    while (v /= 10);
    return put(out, tmp + i, 20 - i);
}

/**
 * NaN, infinities. Returns 0 for finite values.
 * @param v (f64)
 * @param out (char*)
 * @return (int)
 */
static int put_nonfinite(f64 v, char* out) {
    if (v != v)
        return put(out, "NaN", 3);
    if (v == __builtin_inf())
        return put(out, "Infinity", 8);
    if (v == -__builtin_inf())
        return put(out, "-Infinity", 9);
    return 0;
}

/**
 * floor(g * cp / 2^128) with every discarded nonzero bit folded into bit 0. g exceeds the true
 * power by less than one unit, so a middle word of 1 can be pure error and does not count as
 * nonzero.
 * @param g (Pow10)
 * @param cp (u64)
 * @return (u64)
 */
static u64 round_to_odd(Pow10 g, u64 cp) {
    unsigned __int128 x = (unsigned __int128)g.lo * cp,
                      y = (unsigned __int128)g.hi * cp + (u64)(x >> 64);
    return (u64)(y >> 64) | ((u64)y > 1);
}

/**
 * Return floor(log10(2^e)).
 * @param e (int)
 * @return (int)
 */
static int floor_log10_pow2(int e) { return (e * 1262611) >> 22; }

/**
 * Return floor(log10(3/4 * 2^e)).
 * @param e (int)
 * @return (int)
 */
static int floor_log10_3_4_pow2(int e) { return (e * 1262611 - 524031) >> 22; }

/**
 * v > 0 and finite. v is the value closest to dec * 10^*k10 among the shortest round-tripping
 * decimals.
 * @param v (f64)
 * @param k10 (int*)
 * @return (u64)
 */
static u64 shortest(f64 v, int* k10) {
    int q;
    u64 c = num_decompose(v, &q);
    if (q <= 0 && q > -53 && !(c & ((1ull << -q) - 1))) {
        *k10 = 0;
        return c >> -q;
    }
    bool odd = c & 1, irregular = c == 1ull << 52 && q > -1074;
    int k   = irregular ? floor_log10_3_4_pow2(q) : floor_log10_pow2(q);
    int h   = q + num_log2_pow10(-k) + 1;
    Pow10 g = num_pow10[-k - POW10_MIN];
    if (!num_pow10_exact(-k))
        g.hi += ++g.lo == 0;
    u64 lo  = round_to_odd(g, (4 * c - 2 + irregular) << h) + odd;
    u64 mid = round_to_odd(g, 4 * c << h);
    u64 hi  = round_to_odd(g, (4 * c + 2) << h) - odd;
    u64 s   = mid / 4;
    if (s >= 10) {
        u64 t     = s / 10;
        bool down = lo <= 40 * t, up = 40 * t + 40 <= hi;
        if (down != up) {
            *k10 = k + 1;
            return t + up;
        }
    }
    *k10      = k;
    bool down = lo <= 4 * s, up = 4 * s + 4 <= hi;
    if (down != up)
        return s + up;
    u64 half = 4 * s + 2;
    return s + (mid > half || (mid == half && (s & 1)));
}

/**
 * Shortest digits of v > 0 without trailing zeros; value = 0.d1d2... * 10^*point.
 * @param v (f64)
 * @param d (char*)
 * @param point (int*)
 * @return (int)
 */
static int shortest_digits(f64 v, char* d, int* point) {
    int k;
    u64 m  = shortest(v, &k);
    int n  = put_u64(d, m);
    *point = n + k;
    while (n > 1 && d[n - 1] == '0')
        n--;
    return n;
}

/**
 * Write the exponent as in "e+21" and return its length.
 * @param out (char*)
 * @param e (int)
 * @return (int)
 */
static int put_exponent(char* out, int e) {
    out[0] = 'e';
    out[1] = e < 0 ? '-' : '+';
    return 2 + put_u64(out + 2, (u64)abs(e));
}

/**
 * d.ddde+x from n digits and the decimal exponent of the first.
 * @param out (char*)
 * @param d (const char*)
 * @param n (int)
 * @param e (int)
 * @return (int)
 */
static int put_scientific(char* out, const char* d, int n, int e) {
    int o    = 0;
    out[o++] = d[0];
    if (n > 1) {
        out[o++] = '.';
        o += put(out + o, d + 1, n - 1);
    }
    return o + put_exponent(out + o, e);
}

/**
 * Plain positional notation; pads with zeros on either side of the digits as needed.
 * @param out (char*)
 * @param d (const char*)
 * @param n (int)
 * @param point (int)
 * @return (int)
 */
static int put_positional(char* out, const char* d, int n, int point) {
    int o = 0;
    if (point <= 0) {
        out[o++] = '0';
        out[o++] = '.';
        memset(out + o, '0', (size_t)-point);
        o -= point;
        return o + put(out + o, d, n);
    }
    if (point >= n) {
        o += put(out, d, n);
        memset(out + o, '0', (size_t)(point - n));
        return o + point - n;
    }
    o += put(out, d, point);
    out[o++] = '.';
    return o + put(out + o, d + point, n - point);
}

/**
 * Write a finite nonzero number as ECMAScript does in radix 10; return the length.
 * @param v (f64)
 * @param out (char*)
 * @return (int)
 */
static int to_decimal(f64 v, char* out) {
    int o = 0;
    if (v < 0) {
        out[o++] = '-';
        v        = -v;
    }
    char d[20];
    int point, n = shortest_digits(v, d, &point);
    if (point > -6 && point <= 21)
        return o + put_positional(out + o, d, n, point);
    return o + put_scientific(out + o, d, n, point - 1);
}

/**
 * Return the next larger double of a v >= 0.
 * @param v (f64)
 * @return (f64)
 */
static f64 next_up(f64 v) { return num_from_bits(num_bits(v) + 1); }

/**
 * The spec leaves other radices open. So: emit fraction digits until the remainder is
 * within half an ulp, and zero the low integer digits until one more division would leave under 53
 * bits. Capacity: 1074 fraction bits.
 * @param v (f64)
 * @param radix (int)
 * @param out (char*)
 * @return (int)
 */
static int to_radix(f64 v, int radix, char* out) {
    char buf[2200];
    const int mid = 1100;
    int o         = 0;
    if (v < 0) {
        out[o++] = '-';
        v        = -v;
    }
    f64 ip = __builtin_floor(v), frac = v - ip;
    f64 delta = MAX(0.5 * (next_up(v) - v), next_up(0.0));
    int f = mid, i = mid;
    if (frac >= delta) {
        do {
            frac *= radix;
            delta *= radix;
            int digit = (int)frac;
            buf[f++]  = (char)digit;
            frac -= digit;
            if ((frac > 0.5 || (frac == 0.5 && (digit & 1))) && frac + delta > 1) {
                while (f > mid && buf[f - 1] == radix - 1)
                    f--;
                if (f == mid)
                    ip += 1;
                else
                    buf[f - 1]++;
                break;
            }
        } while (frac >= delta);
    }
    while (ip >= radix * 0x1p53) {
        ip /= radix;
        buf[--i] = 0;
    }
    do {
        f64 rem  = __builtin_fmod(ip, radix);
        buf[--i] = (char)rem;
        ip       = (ip - rem) / radix;
    } while (ip > 0);
    for (; i < mid; i++)
        out[o++] = DIGITS[(int)buf[i]];
    if (f > mid)
        out[o++] = '.';
    for (; i < f; i++)
        out[o++] = DIGITS[(int)buf[i]];
    return o;
}

/**
 * Write v as Number::toString does and return the length. See num.h.
 * @param v (f64)
 * @param radix (int)
 * @param out (char*)
 * @return (int)
 */
int num_to_str(f64 v, int radix, char* out) {
    int n = put_nonfinite(v, out);
    if (n)
        return n;
    if (v == 0) {
        out[0] = '0';
        return 1;
    }
    i64 iv = v > -0x1p53 && v < 0x1p53 ? (i64)v : 0;
    if (radix == 10) {
        if ((f64)iv != v)
            return to_decimal(v, out);
        if (iv < 0)
            out[0] = '-';
        return (iv < 0) + put_u64(out + (iv < 0), (u64)(iv < 0 ? -iv : iv));
    }
    return to_radix(v, radix, out);
}

#define EXACT_MAX 1100

/**
 * Write the digits of m * 2^sh, by repeated division by 10^9, and return their number.
 * @param m (u64)
 * @param sh (int)
 * @param d (char*)
 * @return (int)
 */
static int integer_digits(u64 m, int sh, char* d) {
    u32 w[36] = {0};
    u32 chunk[40];
    int len = 0, n = 0;
    unsigned __int128 x = (unsigned __int128)m << (sh & 31);
    for (len = sh / 32; x; x >>= 32)
        w[len++] = (u32)x;
    int nc = 0;
    while (len) {
        u64 r = 0;
        for (int i = len; i--;) {
            r    = r << 32 | w[i];
            w[i] = (u32)(r / 1000000000);
            r %= 1000000000;
        }
        chunk[nc++] = (u32)r;
        while (len && !w[len - 1])
            len--;
    }
    if (nc)
        n = put_u64(d, chunk[--nc]);
    while (nc) {
        u32 c = chunk[--nc];
        for (int i = 9; i--; c /= 10)
            d[n + i] = (char)('0' + c % 10);
        n += 9;
    }
    return n;
}

/**
 * Write all decimal digits of v >= 0, with value 0.d1d2... * 10^*point; return the count.
 * @param v (f64)
 * @param d (char*)
 * @param point (int*)
 * @return (int)
 */
static int exact_digits(f64 v, char* d, int* point) {
    int e;
    u64 m = num_decompose(v, &e);
    if (!m) {
        d[0]   = '0';
        *point = 1;
        return 1;
    }
    int n = 0;
    if (e > -53)
        n = integer_digits(e < 0 ? m >> -e : m, e > 0 ? e : 0, d);
    *point = n;
    if (e < 0) {
        int bits = -e, len = (bits + 31) / 32, pad = len * 32 - bits;
        u64 fm              = bits < 53 ? m & ((1ull << bits) - 1) : m;
        unsigned __int128 x = (unsigned __int128)fm << pad;
        u32 w[36]           = {0};
        for (int i = 0; x; x >>= 32)
            w[i++] = (u32)x;
        int lo = 0;
        while (lo < len && !w[lo])
            lo++;
        while (lo < len) {
            u64 carry = 0;
            for (int i = lo; i < len; i++) {
                carry += (u64)w[i] * 1000000000;
                w[i] = (u32)carry;
                carry >>= 32;
            }
            while (lo < len && !w[lo])
                lo++;
            u32 c = (u32)carry;
            if (!n && !c) {
                *point -= 9;
                continue;
            }
            char t[9];
            for (int i = 9; i--; c /= 10)
                t[i] = (char)('0' + c % 10);
            int skip = 0;
            if (!n)
                while (t[skip] == '0') {
                    skip++;
                    --*point;
                }
            n += put(d + n, t + skip, 9 - skip);
        }
    }
    return n;
}

/**
 * Keep `want` digits (may be <= 0), rounding half up on the exact value, zero-padding when short.
 * Returns the digit count: want, or want+1 when the carry adds a digit (then *point has grown).
 * @param d (char*)
 * @param n (int)
 * @param want (int)
 * @param point (int*)
 * @return (int)
 */
static int round_digits(char* d, int n, int want, int* point) {
    if (want >= n) {
        memset(d + n, '0', (size_t)(want - n));
        return want;
    }
    bool up = want >= 0 && d[want] >= '5';
    if (want < 0)
        want = 0;
    if (!up)
        return want;
    int i = want;
    while (i > 0 && d[i - 1] == '9')
        d[--i] = '0';
    if (i > 0) {
        d[i - 1]++;
        return want;
    }
    memmove(d + 1, d, (size_t)want);
    d[0] = '1';
    ++*point;
    return want + 1;
}

/**
 * Write v with exactly digits fraction digits (toFixed) and return the length.
 * @param v (f64)
 * @param digits (int)
 * @param out (char*)
 * @return (int)
 */
int num_to_fixed(f64 v, int digits, char* out) {
    int o = put_nonfinite(v, out);
    if (o)
        return o;
    if (__builtin_fabs(v) >= 1e21)
        return num_to_str(v, 10, out);
    if (v < 0) {
        out[o++] = '-';
        v        = -v;
    }
    int e, n, point;
    u64 m = num_decompose(v, &e);
    char d[EXACT_MAX + 128];
    if (digits <= 19 && e <= 0) {
        u64 p = 1;
        for (int i = 0; i < digits; i++)
            p *= 10;
        unsigned __int128 x = (unsigned __int128)m * p;
        x      = e <= -128 ? 0 : e ? (x + ((unsigned __int128)1 << (-e - 1))) >> -e : x;
        u64 ip = (u64)(x / p), fp = (u64)(x % p);
        o += put_u64(out + o, ip);
        if (digits)
            out[o++] = '.';
        for (int i = digits; i--; fp /= 10)
            out[o + i] = (char)('0' + fp % 10);
        return o + digits;
    }
    n = exact_digits(v, d, &point);
    n = round_digits(d, n, point + digits, &point);
    if (point <= 0) {
        out[o++] = '0';
        if (!digits)
            return o;
        out[o++] = '.';
        memset(out + o, '0', (size_t)(digits - n));
        return o + digits - n + put(out + o + digits - n, d, n);
    }
    o += put(out + o, d, point);
    if (digits) {
        out[o++] = '.';
        o += put(out + o, d + point, digits);
    }
    return o;
}

/**
 * Write v with digits fraction digits, or as many as needed for -1 (toExponential).
 * @param v (f64)
 * @param digits (int)
 * @param out (char*)
 * @return (int)
 */
int num_to_exponential(f64 v, int digits, char* out) {
    int o = put_nonfinite(v, out);
    if (o)
        return o;
    if (v < 0) {
        out[o++] = '-';
        v        = -v;
    }
    char d[EXACT_MAX + 128];
    int point, n;
    if (digits < 0) {
        if (v == 0)
            return o + put(out + o, "0e+0", 4);
        n = shortest_digits(v, d, &point);
    } else {
        round_digits(d, exact_digits(v, d, &point), digits + 1, &point);
        n = digits + 1;
    }
    return o + put_scientific(out + o, d, n, point - 1);
}

/**
 * Write v with prec significant digits (toPrecision) and return the length.
 * @param v (f64)
 * @param prec (int)
 * @param out (char*)
 * @return (int)
 */
int num_to_precision(f64 v, int prec, char* out) {
    int o = put_nonfinite(v, out);
    if (o)
        return o;
    if (v < 0) {
        out[o++] = '-';
        v        = -v;
    }
    char d[EXACT_MAX + 128];
    int point, n = exact_digits(v, d, &point);
    round_digits(d, n, prec, &point);
    int e = point - 1;
    if (e < -6 || e >= prec)
        return o + put_scientific(out + o, d, prec, e);
    return o + put_positional(out + o, d, prec, point);
}
