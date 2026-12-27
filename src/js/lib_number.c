#include "builtin.h"

/**
 * Implement Number as a conversion, and as a wrapper object with new.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue number_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue v     = js_int(0);
    if (c->argc) {
        v = TRY(jv_to_numeric(cx, ARG(0)));
        if (js_is_bigint(v))
            v = js_number(jbig_to_f64(as_big(v)));
    }
    if (js_is_undefined(c->new_target))
        return v;
    JSValue p = TRY(jo_create_from_ctor(cx, c->new_target, I_NumberPrototype));
    return jo_wrap_primitive(cx, C_NUMBER, v, p);
}

enum { T_FINITE, T_INTEGER, T_NAN, T_SAFE };

/**
 * Implement isFinite, isNaN, isInteger and isSafeInteger (T_*) of Number, without conversion.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue test(JSCall* c) {
    if (!js_is_number(ARG(0)))
        return JS_FALSE;
    f64 d = js_as_number(ARG(0));
    switch (c->magic) {
    case T_FINITE:
        return js_bool(isfinite(d));
    case T_NAN:
        return js_bool(isnan(d));
    case T_SAFE:
        if (fabs(d) > 9007199254740991.0)
            return JS_FALSE;
    }
    return js_bool(isfinite(d) && trunc(d) == d);
}

/**
 * Implement ThisNumberValue; false with a TypeError naming the method.
 * @param c (JSCall*)
 * @param name (const char*)
 * @param d (f64*)
 * @return (bool)
 */
static bool this_number(JSCall* c, const char* name, f64* d) {
    JSValue v = v_class(c->this_val, C_NUMBER) ? as_box(c->this_val)->v : c->this_val;
    if (js_is_number(v)) {
        *d = js_as_number(v);
        return true;
    }
    jerr_type(c->cx, "Number.prototype.%s requires that 'this' be a Number", name);
    return false;
}

/**
 * Implement Number.prototype.valueOf.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue num_value_of(JSCall* c) {
    f64 d;
    return this_number(c, "valueOf", &d) ? js_number(d) : JS_EXCEPTION;
}

/**
 * Implement Number.prototype.toString for radix 2 to 36.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue num_to_string(JSCall* c) {
    JSContext* cx = c->cx;
    f64 d, r = 10;
    if (!this_number(c, "toString", &d) ||
        (!js_is_undefined(ARG(0)) && !jv_to_integer(cx, ARG(0), &r)))
        return JS_EXCEPTION;
    if (r < 2 || r > 36)
        return jerr_range(cx, "toString() radix must be between 2 and 36");
    if (r == 10)
        return jv_num_to_str(cx->rt, d);
    if (d >= 0 && d < r && d == trunc(d))
        return jstr_char(cx->rt, (u8) "0123456789abcdefghijklmnopqrstuvwxyz"[(int)d]);
    char b[NUM_BUF];
    int n = num_to_str(d, (int)r, b);
    return vcell(jstr_latin1(cx->rt, (u8*)b, (u32)n));
}

enum { F_FIXED, F_EXP, F_PREC };

/**
 * Implement toFixed, toExponential and toPrecision.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue format(JSCall* c) {
    static const char* const names[] = {"toFixed", "toExponential", "toPrecision"};
    JSContext* cx                    = c->cx;
    f64 d, p;
    if (!this_number(c, names[c->magic], &d))
        return JS_EXCEPTION;
    if (c->magic == F_PREC && js_is_undefined(ARG(0)))
        return jv_num_to_str(cx->rt, d);
    if (!jv_to_integer(cx, ARG(0), &p))
        return JS_EXCEPTION;
    if (c->magic != F_FIXED && !isfinite(d))
        return jv_num_to_str(cx->rt, d);
    if (c->magic == F_FIXED && (p < 0 || p > 100))
        return jerr_range(cx, "toFixed() digits argument must be between 0 and 100");
    if (c->magic == F_EXP && (p < 0 || p > 100))
        return jerr_range(cx, "toExponential() argument must be between 0 and 100");
    if (c->magic == F_PREC && (p < 1 || p > 100))
        return jerr_range(cx, "toPrecision() argument must be between 1 and 100");
    if (c->magic == F_FIXED && !(fabs(d) < 1e21))
        return jv_num_to_str(cx->rt, d);
    char b[NUM_BUF];
    int n = c->magic == F_FIXED ? num_to_fixed(d, (int)p, b)
            : c->magic == F_EXP ? num_to_exponential(d, js_is_undefined(ARG(0)) ? -1 : (int)p, b)
                                : num_to_precision(d, (int)p, b);
    return vcell(jstr_latin1(cx->rt, (u8*)b, (u32)n));
}

/**
 * Implement BigInt(value), which refuses new and numbers that are no integers.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue bigint_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    if (!js_is_undefined(c->new_target))
        return jerr_type(cx, "BigInt is not a constructor");
    JSValue v = TRY(jv_to_primitive(cx, ARG(0), 1));
    if (!js_is_number(v))
        return jv_to_bigint(cx, v);
    f64 d = js_as_number(v);
    if (!isfinite(d) || trunc(d) != d)
        return jerr_value(
            cx, JS_RANGE_ERROR,
            "The number %s cannot be converted to a BigInt because it is not an integer", v);
    return jbig_from_f64(cx, d);
}

/**
 * Implement BigInt.asIntN and asUintN.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue as_n(JSCall* c) {
    f64 bits;
    if (!jv_to_index(c->cx, ARG(0), &bits))
        return JS_EXCEPTION;
    JSValue b = TRY(jv_to_bigint(c->cx, ARG(1)));
    return jbig_as_n(c->cx, bits, as_big(b), c->magic);
}

/**
 * Implement BigInt.prototype.toString and valueOf.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue big_to_string(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue v     = v_class(c->this_val, C_BIGINT) ? as_box(c->this_val)->v : c->this_val;
    if (!js_is_bigint(v))
        return jerr_type(cx, "BigInt.prototype.%s requires that 'this' be a BigInt",
                         c->magic ? "toString" : "valueOf");
    f64 r = 10;
    if (!c->magic)
        return v;
    if (!js_is_undefined(ARG(0)) && !jv_to_integer(cx, ARG(0), &r))
        return JS_EXCEPTION;
    if (r < 2 || r > 36)
        return jerr_range(cx, "toString() radix must be between 2 and 36");
    return jbig_to_string(cx, as_big(v), (int)r);
}

/**
 * Install Number and BigInt.
 * @param cx (JSContext*)
 * @return (void)
 */
void lib_number(JSContext* cx) {
    JSValue p = jo_wrap_primitive(cx, C_NUMBER, js_int(0), cx->in[I_ObjectPrototype]);
    JSValue f = jb_class(cx, "Number", number_ctor, 1, 0, JB_CTOR, I_Number, I_NumberPrototype, p,
                         JS_UNDEFINED);
    static const JSPropDef st[] = {
        JS_METHOD("isFinite", test, 1, T_FINITE),
        JS_METHOD("isInteger", test, 1, T_INTEGER),
        JS_METHOD("isNaN", test, 1, T_NAN),
        JS_METHOD("isSafeInteger", test, 1, T_SAFE),
        JS_NUMC("MAX_VALUE", 1.7976931348623157e308),
        JS_NUMC("MIN_VALUE", 5e-324),
        JS_NUMC("NaN", NAN),
        JS_NUMC("NEGATIVE_INFINITY", -INFINITY),
        JS_NUMC("POSITIVE_INFINITY", INFINITY),
        JS_NUMC("MAX_SAFE_INTEGER", 9007199254740991.0),
        JS_NUMC("MIN_SAFE_INTEGER", -9007199254740991.0),
        JS_NUMC("EPSILON", 2.220446049250313e-16),
    };
    static const JSPropDef pr[] = {
        JS_METHOD("toExponential", format, 1, F_EXP), JS_METHOD("toFixed", format, 1, F_FIXED),
        JS_METHOD("toPrecision", format, 1, F_PREC),  JS_METHOD("toString", num_to_string, 1, 0),
        JS_METHOD("valueOf", num_value_of, 0, 0),
    };
    JB_PROPS(cx, f, st);
    JB_PROPS(cx, p, pr);
    f = jb_class(cx, "BigInt", bigint_ctor, 1, 0, JB_CTOR, I_BigInt, I_BigIntPrototype,
                 JS_UNDEFINED, JS_UNDEFINED);
    static const JSPropDef bs[] = {JS_METHOD("asUintN", as_n, 2, 0),
                                   JS_METHOD("asIntN", as_n, 2, 1)};
    static const JSPropDef bp[] = {JS_METHOD("toString", big_to_string, 0, 1),
                                   JS_METHOD("valueOf", big_to_string, 0, 0),
                                   JS_STRC("@@toStringTag", "BigInt")};
    JB_PROPS(cx, f, bs);
    JB_PROPS(cx, cx->in[I_BigIntPrototype], bp);
}
