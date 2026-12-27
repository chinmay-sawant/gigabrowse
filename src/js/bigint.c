#include "internal.h"
#include "bytecode.h"

/**
 * Allocate a BigInt of n zeroed digits, padded to an even count, without a size check.
 * @param cx (JSContext*)
 * @param n (u32)
 * @return (JSBigInt*)
 */
JSBigInt* jbig_alloc(JSContext* cx, u32 n) {
    JSBigInt* b = gc_alloc(cx->rt, sizeof(JSBigInt) + (((size_t)n + 1) & ~(size_t)1) * 4, T_BIGINT);
    b->n        = n;
    return b;
}

/**
 * Allocate a BigInt of n digits; NULL with a RangeError pending above the size limit.
 * @param cx (JSContext*)
 * @param n (u32)
 * @return (JSBigInt*)
 */
static JSBigInt* big_alloc(JSContext* cx, u32 n) {
    if (n > BIG_MAX_DIGITS + 1) {
        jerr_range(cx, "Maximum BigInt size exceeded");
        return NULL;
    }
    return jbig_alloc(cx, n);
}

/**
 * Strip leading zero digits and the sign of zero, and return b as a value.
 * @param b (JSBigInt*)
 * @return (JSValue)
 */
JSValue jbig_norm(JSBigInt* b) {
    while (b->n && !b->d[b->n - 1])
        b->n--;
    if (!b->n)
        b->neg = false;
    return vcell(b);
}

/**
 * Create a BigInt from an unsigned 64-bit integer.
 * @param cx (JSContext*)
 * @param v (u64)
 * @return (JSValue)
 */
JSValue jbig_from_u64(JSContext* cx, u64 v) {
    JSBigInt* b = big_alloc(cx, 2);
    b->d[0]     = (u32)v;
    b->d[1]     = (u32)(v >> 32);
    return jbig_norm(b);
}

/**
 * Create a BigInt from a signed 64-bit integer.
 * @param cx (JSContext*)
 * @param v (i64)
 * @return (JSValue)
 */
JSValue jbig_from_i64(JSContext* cx, i64 v) {
    JSValue r      = jbig_from_u64(cx, v < 0 ? 0 - (u64)v : (u64)v);
    as_big(r)->neg = v < 0;
    return r;
}

/**
 * Create a BigInt value from a signed 64-bit integer, for embedders.
 * @param cx (JSContext*)
 * @param v (i64)
 * @return (JSValue)
 */
JSValue js_bigint_i64(JSContext* cx, i64 v) { return jbig_from_i64(cx, v); }

/**
 * Create a BigInt value from an unsigned 64-bit integer, for embedders.
 * @param cx (JSContext*)
 * @param v (u64)
 * @return (JSValue)
 */
JSValue js_bigint_u64(JSContext* cx, u64 v) { return jbig_from_u64(cx, v); }

/**
 * Convert a finite double to a BigInt exactly; the caller has checked that it is integral.
 * @param cx (JSContext*)
 * @param d (f64)
 * @return (JSValue)
 */
JSValue jbig_from_f64(JSContext* cx, f64 d) {
    int e;
    f64 m = frexp(fabs(d), &e);
    if (d == 0)
        return jbig_from_u64(cx, 0);
    u64 mant = (u64)ldexp(m, 53);
    int sh   = e - 53;
    if (sh < 0) {
        mant >>= -sh;
        sh = 0;
    }
    u32 w = (u32)sh / 32, s = (u32)sh % 32;
    JSBigInt* b   = big_alloc(cx, w + 3);
    __uint128_t v = (__uint128_t)mant << s;
    b->d[w]       = (u32)v;
    b->d[w + 1]   = (u32)(v >> 32);
    b->d[w + 2]   = (u32)(v >> 64);
    b->neg        = d < 0;
    return jbig_norm(b);
}

/**
 * Reduce a BigInt modulo 2^64 (two's complement for negative values).
 * @param b (JSBigInt*)
 * @return (u64)
 */
u64 jbig_to_u64(JSBigInt* b) {
    u64 v = b->n ? b->d[0] : 0;
    if (b->n > 1)
        v |= (u64)b->d[1] << 32;
    return b->neg ? 0 - v : v;
}

/**
 * Number of significant bits of the magnitude, 0 for zero.
 * @param b (const JSBigInt*)
 * @return (u32)
 */
static u32 bit_length(const JSBigInt* b) {
    return b->n ? b->n * 32 - (u32)__builtin_clz(b->d[b->n - 1]) : 0;
}

/**
 * Convert to the nearest double, ties to even; infinity beyond 1024 bits.
 * @param b (JSBigInt*)
 * @return (f64)
 */
f64 jbig_to_f64(JSBigInt* b) {
    u32 bits = bit_length(b);
    if (!bits)
        return 0;
    if (bits > 1024)
        return b->neg ? -INFINITY : INFINITY;
    u64 top = 0;

    i32 lo = (i32)bits - 64;
    for (int i = 0; i < 64; i++) {
        i32 p = lo + i;
        if (p >= 0 && (b->d[p / 32] >> (p % 32) & 1))
            top |= 1ull << i;
    }
    bool sticky = false;
    for (i32 p = 0; p < lo && !sticky; p++)
        if (b->d[p / 32] >> (p % 32) & 1)
            sticky = true;
    u64 m = top >> 11, rest = top & 0x7FF;
    if (rest > 0x400 || (rest == 0x400 && (sticky || (m & 1))))
        m++;
    f64 r = ldexp((f64)m, lo + 11);
    return b->neg ? -r : r;
}

/**
 * Compare two normalized magnitudes; returns -1, 0 or 1.
 * @param a (const u32*)
 * @param an (u32)
 * @param b (const u32*)
 * @param bn (u32)
 * @return (int)
 */
static int mag_cmp(const u32* a, u32 an, const u32* b, u32 bn) {
    if (an != bn)
        return an < bn ? -1 : 1;
    for (u32 i = an; i-- > 0;)
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    return 0;
}

/**
 * Compare two BigInts by value; returns -1, 0 or 1.
 * @param a (JSBigInt*)
 * @param b (JSBigInt*)
 * @return (int)
 */
int jbig_cmp(JSBigInt* a, JSBigInt* b) {
    if (a->neg != b->neg)
        return a->neg ? -1 : 1;
    int c = mag_cmp(a->d, a->n, b->d, b->n);
    return a->neg ? -c : c;
}

/**
 * Whether two BigInts have the same value.
 * @param a (JSBigInt*)
 * @param b (JSBigInt*)
 * @return (bool)
 */
bool jbig_eq(JSBigInt* a, JSBigInt* b) { return jbig_cmp(a, b) == 0; }

/**
 * Compare a BigInt with a double exactly; returns -1, 0, 1, or 2 when d is NaN.
 * @param a (JSBigInt*)
 * @param d (f64)
 * @return (int)
 */
int jbig_cmp_f64(JSBigInt* a, f64 d) {
    if (d != d)
        return 2;
    if (isinf(d))
        return d > 0 ? -1 : 1;
    bool dn = d < 0;
    if (a->neg != dn)
        return !a->n && d == 0 ? 0 : a->neg ? -1 : (a->n || d < 0) ? 1 : d > 0 ? -1 : 0;
    f64 t = trunc(fabs(d)), frac = fabs(d) - t;
    u32 dg[34] = {0}, n = 0;
    int e;
    f64 m = frexp(t, &e);
    if (t > 0) {
        u64 mant = (u64)ldexp(m, 53);
        int sh   = e - 53;
        if (sh < 0) {
            mant >>= -sh;
            sh = 0;
        }
        __uint128_t v = (__uint128_t)mant << (sh % 32);
        n             = (u32)sh / 32;
        dg[n]         = (u32)v;
        dg[n + 1]     = (u32)(v >> 32);
        dg[n + 2]     = (u32)(v >> 64);
        n += 3;
        while (n && !dg[n - 1])
            n--;
    }
    int c = mag_cmp(a->d, a->n, dg, n);
    if (!c && frac > 0)
        c = -1;
    return a->neg ? -c : c;
}

/**
 * Add the magnitudes of a and b and give the sum the sign `neg`.
 * @param cx (JSContext*)
 * @param a (JSBigInt*)
 * @param b (JSBigInt*)
 * @param neg (bool)
 * @return (JSValue)
 */
static JSValue mag_add(JSContext* cx, JSBigInt* a, JSBigInt* b, bool neg) {
    if (a->n < b->n) {
        JSBigInt* t = a;
        a           = b;
        b           = t;
    }
    JSBigInt* r = big_alloc(cx, a->n + 1);
    if (!r)
        return JS_EXCEPTION;
    u64 c = 0;
    for (u32 i = 0; i < a->n; i++) {
        c += (u64)a->d[i] + (i < b->n ? b->d[i] : 0);
        r->d[i] = (u32)c;
        c >>= 32;
    }
    r->d[a->n] = (u32)c;
    r->neg     = neg;
    return jbig_norm(r);
}

/**
 * Return |a| - |b|, with the sign `neg` when |a| >= |b| and the opposite one otherwise.
 * @param cx (JSContext*)
 * @param a (JSBigInt*)
 * @param b (JSBigInt*)
 * @param neg (bool)
 * @return (JSValue)
 */
static JSValue mag_sub(JSContext* cx, JSBigInt* a, JSBigInt* b, bool neg) {
    int c = mag_cmp(a->d, a->n, b->d, b->n);
    if (c < 0) {
        JSBigInt* t = a;
        a           = b;
        b           = t;
        neg         = !neg;
    }
    JSBigInt* r = big_alloc(cx, a->n);
    if (!r)
        return JS_EXCEPTION;
    i64 bw = 0;
    for (u32 i = 0; i < a->n; i++) {
        i64 x   = (i64)a->d[i] - (i < b->n ? b->d[i] : 0) + bw;
        r->d[i] = (u32)x;
        bw      = x >> 32;
    }
    r->neg = neg;
    return jbig_norm(r);
}

/**
 * Add a and b, taking bneg as the sign of b, so that it also subtracts.
 * @param cx (JSContext*)
 * @param a (JSBigInt*)
 * @param b (JSBigInt*)
 * @param bneg (bool)
 * @return (JSValue)
 */
static JSValue add_signed(JSContext* cx, JSBigInt* a, JSBigInt* b, bool bneg) {
    return a->neg == bneg ? mag_add(cx, a, b, a->neg) : mag_sub(cx, a, b, a->neg);
}

/**
 * Multiply two BigInts; throws a RangeError when the product would pass the size limit.
 * @param cx (JSContext*)
 * @param a (JSBigInt*)
 * @param b (JSBigInt*)
 * @return (JSValue)
 */
static JSValue mul(JSContext* cx, JSBigInt* a, JSBigInt* b) {
    if (!a->n || !b->n)
        return jbig_from_u64(cx, 0);
    if ((u64)bit_length(a) + bit_length(b) > (u64)BIG_MAX_DIGITS * 32 + 1)
        return jerr_range(cx, "Maximum BigInt size exceeded");
    u32 an = (a->n + 1) & ~1u, bn = (b->n + 1) & ~1u;
    JSBigInt* r = jbig_alloc(cx, an + bn);
    if (an == 2 && bn == 2) {
        u64 x = a->d[0] | (u64)a->d[1] << 32, y = b->d[0] | (u64)b->d[1] << 32;
        __uint128_t p = (__uint128_t)x * y;
        memcpy(r->d, &p, 16);
    } else
        jmag_mul(r->d, a->d, an, b->d, bn);
    r->neg = a->neg != b->neg;
    return jbig_norm(r);
}

/**
 * Divide truncating towards zero; returns the quotient, or the remainder with want_mod.
 * @param cx (JSContext*)
 * @param a (JSBigInt*)
 * @param b (JSBigInt*)
 * @param want_mod (bool)
 * @return (JSValue)
 */
static JSValue divmod(JSContext* cx, JSBigInt* a, JSBigInt* b, bool want_mod) {
    if (!b->n)
        return jerr_range(cx, "Division by zero");
    if (mag_cmp(a->d, a->n, b->d, b->n) < 0)
        return want_mod ? vcell(a) : jbig_from_u64(cx, 0);
    if (a->n <= 2) {
        u64 x     = a->d[0] | (u64)(a->n > 1 ? a->d[1] : 0) << 32,
            y     = b->d[0] | (u64)(b->n > 1 ? b->d[1] : 0) << 32;
        JSValue r = jbig_from_u64(cx, want_mod ? x % y : x / y);
        if (as_big(r)->n)
            as_big(r)->neg = want_mod ? a->neg : a->neg != b->neg;
        return r;
    }
    u32 an = (a->n + 1) & ~1u, bn = (b->n + 1) & ~1u;
    JSBigInt* r = jbig_alloc(cx, want_mod ? bn : an - bn + 2);
    jmag_divmod(want_mod ? NULL : r->d, want_mod ? r->d : NULL, a->d, an, b->d, bn);
    r->neg = want_mod ? a->neg : a->neg != b->neg;
    return jbig_norm(r);
}

/**
 * Shift the magnitude left by sh bits, keeping the sign; RangeError when it grows too large.
 * @param cx (JSContext*)
 * @param a (JSBigInt*)
 * @param sh (u64)
 * @return (JSValue)
 */
static JSValue shl_mag(JSContext* cx, JSBigInt* a, u64 sh) {
    if (!a->n)
        return vcell(a);
    if (sh / 32 + a->n + 1 > BIG_MAX_DIGITS)
        return jerr_range(cx, "Maximum BigInt size exceeded");
    u32 w = (u32)(sh / 32), s = (u32)(sh % 32);
    JSBigInt* r = big_alloc(cx, a->n + w + 1);
    for (u32 i = 0; i < a->n; i++) {
        u64 v = (u64)a->d[i] << s;
        r->d[i + w] |= (u32)v;
        r->d[i + w + 1] = (u32)(v >> 32);
    }
    r->neg = a->neg;
    return jbig_norm(r);
}

/**
 * Shift right by sh bits, rounding towards negative infinity.
 * @param cx (JSContext*)
 * @param a (JSBigInt*)
 * @param sh (u64)
 * @return (JSValue)
 */
static JSValue shr_floor(JSContext* cx, JSBigInt* a, u64 sh) {
    u32 w = (u32)MIN(sh / 32, (u64)UINT32_MAX), s = (u32)(sh % 32);
    if (w >= a->n)
        return jbig_from_i64(cx, a->neg ? -1 : 0);
    JSBigInt* r = jbig_alloc(cx, a->n - w + 1);
    bool lost   = false;
    for (u32 i = 0; i < w; i++)
        lost |= a->d[i] != 0;
    if (s)
        lost |= (a->d[w] & ((1u << s) - 1)) != 0;
    for (u32 i = w; i < a->n; i++)
        r->d[i - w] = (u32)((((u64)(i + 1 < a->n ? a->d[i + 1] : 0) << 32) | a->d[i]) >> s);
    r->neg = a->neg;
    if (a->neg && lost)
        for (u32 i = 0; i < r->n; i++)
            if (++r->d[i])
                break;
    return jbig_norm(r);
}

/**
 * Implement << and >>; a negative count shifts the other way.
 * @param cx (JSContext*)
 * @param a (JSBigInt*)
 * @param b (JSBigInt*)
 * @param left (bool)
 * @return (JSValue)
 */
static JSValue shift(JSContext* cx, JSBigInt* a, JSBigInt* b, bool left) {
    if (b->neg)
        left = !left;
    u64 n = b->n > 2 ? UINT64_MAX : (b->n ? b->d[0] : 0) | (u64)(b->n > 1 ? b->d[1] : 0) << 32;
    return left ? shl_mag(cx, a, n) : shr_floor(cx, a, n);
}

typedef struct Twos {
    const JSBigInt* b;
    u64 carry;
} Twos;

/**
 * Return digit i of the two's complement form; call it with i = 0, 1, 2 and so on in order.
 * @param t (Twos*)
 * @param i (u32)
 * @return (u32)
 */
static u32 twos_next(Twos* t, u32 i) {
    u32 x = i < t->b->n ? t->b->d[i] : 0;
    if (!t->b->neg)
        return x;
    t->carry += (u32)~x;
    x = (u32)t->carry;
    t->carry >>= 32;
    return x;
}

/**
 * Turn two's complement digits into sign and magnitude in place when `neg` is set.
 * @param r (JSBigInt*)
 * @param neg (bool)
 * @return (void)
 */
static void from_twos(JSBigInt* r, bool neg) {
    if (!neg)
        return;
    u64 c = 1;
    for (u32 i = 0; i < r->n; i++) {
        c += (u32)~r->d[i];
        r->d[i] = (u32)c;
        c >>= 32;
    }
    r->neg = true;
}

/**
 * Implement &, | and ^ on infinite two's complement operands.
 * @param cx (JSContext*)
 * @param op (int)
 * @param a (JSBigInt*)
 * @param b (JSBigInt*)
 * @return (JSValue)
 */
static JSValue bitop(JSContext* cx, int op, JSBigInt* a, JSBigInt* b) {
    u32 n       = MAX(a->n, b->n) + 1;
    JSBigInt* r = big_alloc(cx, n);
    if (!r)
        return JS_EXCEPTION;
    Twos x = {a, 1}, y = {b, 1};
    for (u32 i = 0; i < n; i++) {
        u32 p = twos_next(&x, i), q = twos_next(&y, i);
        r->d[i] = op == OP_BAND ? p & q : op == OP_BOR ? p | q : p ^ q;
    }
    from_twos(r, r->d[n - 1] >> 31);
    return jbig_norm(r);
}

/**
 * Raise a to the power b by squaring; RangeError for negative exponents and huge results.
 * @param cx (JSContext*)
 * @param a (JSBigInt*)
 * @param b (JSBigInt*)
 * @return (JSValue)
 */
static JSValue big_pow(JSContext* cx, JSBigInt* a, JSBigInt* b) {
    if (b->neg)
        return jerr_range(cx, "Exponent must be non-negative");
    if (!b->n)
        return jbig_from_u64(cx, 1);
    if (!a->n || (a->n == 1 && a->d[0] == 1))
        return a->neg && !(b->d[0] & 1) ? jbig_neg(cx, a) : vcell(a);
    if (b->n > 1 || (u64)b->d[0] * (bit_length(a) - 1) > (u64)BIG_MAX_DIGITS * 32)
        return jerr_range(cx, "Maximum BigInt size exceeded");
    JSValue r = jbig_from_u64(cx, 1), p = vcell(a);
    for (u32 e = b->d[0];;) {
        if (e & 1)
            r = TRY(mul(cx, as_big(r), as_big(p)));
        if (!(e >>= 1))
            return r;
        p = TRY(mul(cx, as_big(p), as_big(p)));
    }
}

/**
 * Apply the binary operator OP_* to two BigInts; JS_EXCEPTION on failure.
 * @param cx (JSContext*)
 * @param op (int)
 * @param a (JSBigInt*)
 * @param b (JSBigInt*)
 * @return (JSValue)
 */
JSValue jbig_binary(JSContext* cx, int op, JSBigInt* a, JSBigInt* b) {
    switch (op) {
    case OP_ADD:
        return add_signed(cx, a, b, b->neg);
    case OP_SUB:
        return add_signed(cx, a, b, !b->neg);
    case OP_MUL:
        return mul(cx, a, b);
    case OP_DIV:
        return divmod(cx, a, b, false);
    case OP_MOD:
        return divmod(cx, a, b, true);
    case OP_EXP:
        return big_pow(cx, a, b);
    case OP_BAND:
    case OP_BOR:
    case OP_BXOR:
        return bitop(cx, op, a, b);
    case OP_SHL:
        return shift(cx, a, b, true);
    case OP_SHR:
        return shift(cx, a, b, false);
    case OP_USHR:
        return jerr_type(cx, "BigInts have no unsigned right shift, use >> instead");
    default:
        panic("bad bigint operator %d", op);
    }
}

/**
 * Return -a, or a itself when it is zero.
 * @param cx (JSContext*)
 * @param a (JSBigInt*)
 * @return (JSValue)
 */
JSValue jbig_neg(JSContext* cx, JSBigInt* a) {
    if (!a->n)
        return vcell(a);
    JSBigInt* r = big_alloc(cx, a->n);
    memcpy(r->d, a->d, (size_t)a->n * 4);
    r->neg = !a->neg;
    return vcell(r);
}

/**
 * Return the bitwise complement, which is -a - 1.
 * @param cx (JSContext*)
 * @param a (JSBigInt*)
 * @return (JSValue)
 */
JSValue jbig_not(JSContext* cx, JSBigInt* a) {
    JSValue one = jbig_from_u64(cx, 1), n = jbig_neg(cx, a);
    return add_signed(cx, as_big(n), as_big(one), true);
}

/**
 * Implement BigInt.asIntN (is_signed) and BigInt.asUintN for a width of `bits`.
 * @param cx (JSContext*)
 * @param bits (f64)
 * @param a (JSBigInt*)
 * @param is_signed (bool)
 * @return (JSValue)
 */
JSValue jbig_as_n(JSContext* cx, f64 bits, JSBigInt* a, bool is_signed) {
    if (bits == 0)
        return jbig_from_u64(cx, 0);
    if (bits > (f64)(a->n + 1) * 32 && (is_signed || !a->neg))
        return vcell(a);
    if (bits > (f64)BIG_MAX_DIGITS * 32)
        return jerr_range(cx, "Maximum BigInt size exceeded");
    u32 nb = (u32)bits, n = (nb + 31) / 32;
    JSBigInt* r = big_alloc(cx, n);
    if (!r)
        return JS_EXCEPTION;
    Twos t = {a, 1};
    for (u32 i = 0; i < n; i++)
        r->d[i] = twos_next(&t, i);
    u32 top = nb % 32;
    if (top)
        r->d[n - 1] &= (1u << top) - 1;
    if (is_signed && r->d[(nb - 1) / 32] >> ((nb - 1) % 32) & 1) {
        if (top)
            r->d[n - 1] |= ~((1u << top) - 1);
        from_twos(r, true);
    }
    return jbig_norm(r);
}

/**
 * Implement StringToBigInt; undefined when the text is not a BigInt literal.
 * @param cx (JSContext*)
 * @param s (JSString*)
 * @return (JSValue)
 */
JSValue jbig_from_string(JSContext* cx, JSString* s) {
    Buf b = {0};
    jstr_to_buf(cx->rt, s, &b);
    const char *p = b.p, *e = b.p + b.n;
    while (p < e) {
        const char* q = p;
        u32 c         = utf8_next(&q, e);
        if (!(c == 0xFEFF || uc_white_space(c) || c == 0x2028 || c == 0x2029) || c == 0x85)
            break;
        p = q;
    }
    while (e > p) {
        const char* q = e - 1;
        while (q > p && ((u8)*q & 0xC0) == 0x80)
            q--;
        const char* t = q;
        u32 c         = utf8_next(&t, e);
        if (!(c == 0xFEFF || uc_white_space(c) || c == 0x2028 || c == 0x2029) || c == 0x85)
            break;
        e = q;
    }
    size_t n = (size_t)(e - p);
    JSValue r;
    if (!n)
        r = jbig_from_u64(cx, 0);
    else if (n > 2 && p[0] == '0' && strchr("xXoObB", p[1]))
        r = jbig_parse(cx, p + 2, n - 2,
                       ch_lower(p[1]) == 'x'   ? 16
                       : ch_lower(p[1]) == 'o' ? 8
                                               : 2);
    else {
        bool neg = *p == '-', sign = neg || *p == '+';
        r = jbig_parse(cx, p + sign, n - sign, 10);
        if (js_is_bigint(r) && as_big(r)->n)
            as_big(r)->neg = neg;
    }
    buf_free(&b);
    return r;
}

/**
 * Implement ToBigInt: SyntaxError for bad strings, TypeError for other types.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jv_to_bigint(JSContext* cx, JSValue v) {
    v = TRY(jv_to_primitive(cx, v, 1));
    if (js_is_bigint(v))
        return v;
    if (js_is_bool(v))
        return jbig_from_u64(cx, v == JS_TRUE);
    if (v_str(v)) {
        JSValue r = TRY(jbig_from_string(cx, as_str(v)));
        if (!js_is_undefined(r))
            return r;
        Buf b = {0};
        jstr_to_buf(cx->rt, as_str(v), &b);
        js_throw_error(cx, JS_SYNTAX_ERROR, "Cannot convert " STR_FMT " to a BigInt",
                       STR_ARG(buf_str(&b)));
        buf_free(&b);
        return JS_EXCEPTION;
    }
    Buf b = {0};
    jv_describe(cx, v, &b);
    jerr_type(cx, "Cannot convert " STR_FMT " to a BigInt", STR_ARG(buf_str(&b)));
    buf_free(&b);
    return JS_EXCEPTION;
}
