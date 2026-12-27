#include "builtin.h"
#include "bytecode.h"
#include "os.h"
#include "jit.h"
#include <stdlib.h>

/**
 * Round to the nearest integer, halves towards +Infinity, keeping -0.
 * @param x (f64)
 * @return (f64)
 */
static f64 js_round(f64 x) {
    f64 f = floor(x);
    return isfinite(x) && x != 0 ? copysign(x - f >= 0.5 ? f + 1 : f, x) : x;
}

/**
 * Return 1 or -1 by sign; NaN and zeros are returned as they are.
 * @param x (f64)
 * @return (f64)
 */
static f64 js_sign(f64 x) { return isnan(x) || x == 0 ? x : x > 0 ? 1 : -1; }

/**
 * Round to single precision.
 * @param x (f64)
 * @return (f64)
 */
static f64 js_fround(f64 x) { return (f64)(f32)x; }

/**
 * Round to half precision.
 * @param x (f64)
 * @return (f64)
 */
static f64 js_f16round(f64 x) { return (f64)(_Float16)x; }

/**
 * Return the cube root. One step of Newton's method makes up for C libraries that are off by a bit
 * or two, so that the root of 27 is 3 everywhere.
 * @param x (f64)
 * @return (f64)
 */
static f64 js_cbrt(f64 x) {
    f64 r = cbrt(x);
    return isfinite(r) && r != 0 ? r - (r - x / (r * r)) / 3 : r;
}

static f64 (*const unary[])(f64) = {fabs,      acos,        acosh, asin,  asinh, atan,  atanh,
                                    js_cbrt,   ceil,        cos,   cosh,  exp,   expm1, floor,
                                    js_fround, js_f16round, log,   log1p, log10, log2,  js_round,
                                    js_sign,   sin,         sinh,  sqrt,  tan,   tanh,  trunc};

static const char* const unary_names[] = {
    "abs",   "acos", "acosh", "asin",  "asinh",  "atan",     "atanh", "cbrt",  "ceil",  "cos",
    "cosh",  "exp",  "expm1", "floor", "fround", "f16round", "log",   "log1p", "log10", "log2",
    "round", "sign", "sin",   "sinh",  "sqrt",   "tan",      "tanh",  "trunc"};

/**
 * Implement every Math function of one argument; magic is its index in unary.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue unary_fn(JSCall* c) {
    f64 d;
    return jv_to_num(c->cx, ARG(0), &d) ? js_number(unary[c->magic](d)) : JS_EXCEPTION;
}

/**
 * Implement Math.max and Math.min; all arguments are converted even after a NaN.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue extreme(JSCall* c) {
    f64 r = c->magic ? -INFINITY : INFINITY, d;
    for (int i = 0; i < c->argc; i++) {
        if (!jv_to_num(c->cx, c->argv[i], &d))
            return JS_EXCEPTION;
        if (isnan(d) || isnan(r))
            r = NAN;
        else if (c->magic ? d > r || (d == r && !signbit(d)) : d < r || (d == r && signbit(d)))
            r = d;
    }
    return js_number(r);
}

/**
 * Implement Math.pow with the rules of the ** operator.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pow_(JSCall* c) {
    f64 a, b;
    return jv_to_num(c->cx, ARG(0), &a) && jv_to_num(c->cx, ARG(1), &b)
               ? jv_arith(c->cx, OP_EXP, js_number(a), js_number(b))
               : JS_EXCEPTION;
}

/**
 * Implement Math.atan2.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue atan2_(JSCall* c) {
    f64 a, b;
    return jv_to_num(c->cx, ARG(0), &a) && jv_to_num(c->cx, ARG(1), &b) ? js_number(atan2(a, b))
                                                                        : JS_EXCEPTION;
}

/**
 * Implement Math.imul: the low 32 bits of the product.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue imul(JSCall* c) {
    i32 a, b;
    return js_to_i32(c->cx, ARG(0), &a) && js_to_i32(c->cx, ARG(1), &b)
               ? js_int((i32)((u32)a * (u32)b))
               : JS_EXCEPTION;
}

/**
 * Implement Math.clz32: leading zero bits of a 32-bit integer.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue clz32(JSCall* c) {
    u32 a;
    return js_to_u32(c->cx, ARG(0), &a) ? js_int(a ? __builtin_clz(a) : 32) : JS_EXCEPTION;
}

/**
 * Implement Math.hypot, scaled by the largest argument to avoid overflow.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue hypot_(JSCall* c) {
    f64 max = 0, sum = 0, comp = 0, d, *v = xcalloc((size_t)c->argc + 1, 8);
    bool nan = false, inf = false, ok = true;
    for (int i = 0; ok && i < c->argc; i++) {
        ok = jv_to_num(c->cx, c->argv[i], &d);
        if (!ok)
            break;
        v[i] = d = fabs(d);
        nan |= isnan(d);
        inf |= isinf(d);
        if (d > max)
            max = d;
    }
    for (int i = 0; ok && i < c->argc && max > 0 && !nan && !inf; i++) {
        f64 q = v[i] / max, y = q * q - comp, t = sum + y;
        comp = (t - sum) - y;
        sum  = t;
    }
    free(v);
    return !ok ? JS_EXCEPTION : js_number(inf ? INFINITY : nan ? NAN : sqrt(sum) * max);
}

#define SUM_DIGITS 68

/**
 * Move the excess of every digit to the next, leaving digits of 32 bits below the top one.
 * @param a (i64*)
 * @return (void)
 */
static void sum_carry(i64* a) {
    for (int i = 0; i < SUM_DIGITS - 1; i++) {
        i64 c = a[i] >> 32;
        a[i] -= c * ((i64)1 << 32);
        a[i + 1] += c;
    }
}

/**
 * Round the accumulator to the nearest double, ties to even; its digits are changed.
 * @param a (i64*)
 * @return (f64)
 */
static f64 sum_round(i64* a) {
    sum_carry(a);
    bool neg = a[SUM_DIGITS - 1] < 0;
    if (neg) {
        for (int i = 0; i < SUM_DIGITS; i++)
            a[i] = -a[i];
        sum_carry(a);
    }
    int top = SUM_DIGITS - 1;
    while (top >= 0 && !a[top])
        top--;
    if (top < 0)
        return 0;
    int hi = top * 32 + 63 - __builtin_clzll((u64)a[top]), lo = MAX(hi - 52, 0);
    u64 m = 0;
#define SUM_BIT(k) ((u64)a[(k) / 32] >> ((k) % 32) & 1)
    for (int k = hi; k >= lo; k--)
        m = m << 1 | SUM_BIT(k);
    if (lo && SUM_BIT(lo - 1)) {
        bool sticky = m & 1;
        for (int k = lo - 2; k >= 0 && !sticky; k--)
            sticky = SUM_BIT(k);
        m += sticky;
    }
    f64 r = ldexp((f64)m, lo - 1074);
    return neg ? -r : r;
}

/**
 * Implement Math.sumPrecise: the exact sum of an iterable of numbers, rounded once.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue sum_precise(JSCall* c) {
    JSContext* cx       = c->cx;
    i64 acc[SUM_DIGITS] = {0};
    bool nan = false, pinf = false, ninf = false, zero = true;
    Iter it;
    JSValue v;
    if (js_is_nullish(ARG(0)))
        return jerr_value(cx, JS_TYPE_ERROR, "%s is not iterable", ARG(0));
    if (!iter_open(cx, ARG(0), false, &it))
        return JS_EXCEPTION;
    int r;
    for (u32 n = 1; (r = iter_step(cx, &it, &v)) > 0; n++) {
        if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
            return JS_EXCEPTION;
        if (!js_is_number(v)) {
            jerr_value(cx, JS_TYPE_ERROR, "%s is not a number", v);
            return iter_close(cx, &it, JS_EXCEPTION);
        }
        f64 d = js_as_number(v);
        if (d == 0) {
            if (!signbit(d))
                zero = false;
            continue;
        }
        zero = false;
        if (isnan(d))
            nan = true;
        else if (isinf(d)) {
            if (d > 0)
                pinf = true;
            else
                ninf = true;
        } else {
            int e;
            u64 m  = (u64)ldexp(frexp(fabs(d), &e), 53);
            int sh = e - 53 + 1074;
            if (sh < 0) {
                m >>= -sh;
                sh = 0;
            }
            unsigned __int128 w = (unsigned __int128)m << (sh % 32);
            for (int k = sh / 32; w; k++, w >>= 32)
                acc[k] += d < 0 ? -(i64)(u32)w : (i64)(u32)w;
        }
        if (!(n & 0x3FFFFFFF))
            sum_carry(acc);
    }
    if (r < 0)
        return JS_EXCEPTION;
    if (nan || (pinf && ninf))
        return js_number(NAN);
    return js_number(pinf ? INFINITY : ninf ? -INFINITY : zero ? -0.0 : sum_round(acc));
}

/**
 * Implement Math.random; not suited to cryptography.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue random_(JSCall* c) {
    u64 *s = c->cx->math_rng, a = s[0], b = s[1];
    s[0] = b;
    a ^= a << 23;
    s[1] = a ^ b ^ (a >> 17) ^ (b >> 26);
    return js_number((f64)((s[1] + b) >> 11) * 0x1p-53);
}

/**
 * Install Math and seed the realm's random generator.
 * @param cx (JSContext*)
 * @return (void)
 */
void lib_math(JSContext* cx) {
    JSValue m = js_object(cx);
    os_random(cx->math_rng, sizeof cx->math_rng);
    cx->math_rng[0] |= 1;
    for (size_t i = 0; i < ARRAY_LEN(unary); i++)
        jb_method(cx, m, unary_names[i], unary_fn, 1, (int)i);
    static const JSPropDef d[] = {
        JS_METHOD("atan2", atan2_, 2, 0),
        JS_METHOD("max", extreme, 2, 1),
        JS_METHOD("min", extreme, 2, 0),
        JS_METHOD("imul", imul, 2, 0),
        JS_METHOD("clz32", clz32, 1, 0),
        JS_METHOD("hypot", hypot_, 2, 0),
        JS_METHOD("pow", pow_, 2, 0),
        JS_METHOD("random", random_, 0, 0),
        JS_METHOD("sumPrecise", sum_precise, 1, 0),
        JS_STRC("@@toStringTag", "Math"),
        JS_NUMC("E", 2.718281828459045),
        JS_NUMC("LN10", 2.302585092994046),
        JS_NUMC("LN2", 0.6931471805599453),
        JS_NUMC("LOG10E", 0.4342944819032518),
        JS_NUMC("LOG2E", 1.4426950408889634),
        JS_NUMC("PI", 3.141592653589793),
        JS_NUMC("SQRT1_2", 0.7071067811865476),
        JS_NUMC("SQRT2", 1.4142135623730951),
    };
    JB_PROPS(cx, m, d);

    static const struct {
        const char* name;
        JitIntrinsic id;
    } in_place[] = {{"sqrt", JI_SQRT},   {"abs", JI_ABS}, {"floor", JI_FLOOR}, {"ceil", JI_CEIL},
                    {"trunc", JI_TRUNC}, {"max", JI_MAX}, {"min", JI_MIN},     {"imul", JI_IMUL}};

    for (size_t i = 0; i < ARRAY_LEN(in_place); i++)
        as_native(js_get(cx, m, str_c(in_place[i].name)))->intrinsic = in_place[i].id;
    jb_global(cx, "Math", m);
}
