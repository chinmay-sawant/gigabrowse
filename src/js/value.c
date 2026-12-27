#include "internal.h"
#include "bytecode.h"

/**
 * Tell whether a value is a primitive string.
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_string(JSValue v) { return v_str(v); }

/**
 * Tell whether a value is a primitive symbol.
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_symbol(JSValue v) { return v_is(v, T_SYMBOL); }

/**
 * Tell whether a value is a primitive BigInt.
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_bigint(JSValue v) { return v_is(v, T_BIGINT); }

/**
 * Tell whether a value is an object, functions included.
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_object(JSValue v) { return v_obj(v); }

/**
 * Tell whether a value can be called.
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_function(JSValue v) { return jv_is_callable(v); }

/**
 * Tell whether a value can be used with new.
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_constructor(JSValue v) { return jv_is_ctor(v); }

/**
 * Tell whether a value is an array or a proxy for one; revoked proxies count as false.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_array(JSContext* cx, JSValue v) {
    int r = jv_is_array(cx, v);
    if (r < 0)
        js_take_exception(cx);
    return r > 0;
}

/**
 * Tell whether a value is a native Error object; host objects are not.
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_error(JSValue v) { return v_class(v, C_ERROR); }

/**
 * Tell whether a value is a native promise, of any realm.
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_promise(JSValue v) { return v_class(v, C_PROMISE); }

/**
 * Tell whether a value is a Date object, of any realm.
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_date(JSValue v) { return v_class(v, C_DATE); }

/**
 * Tell whether a value is a RegExp object, of any realm.
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_regexp(JSValue v) { return v_class(v, C_REGEXP); }

/**
 * Tell whether a value is a Map object, of any realm.
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_map(JSValue v) { return v_class(v, C_MAP); }

/**
 * Tell whether a value is a Set object, of any realm.
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_set(JSValue v) { return v_class(v, C_SET); }

/**
 * Implement IsCallable.
 * @param v (JSValue)
 * @return (bool)
 */
bool jv_is_callable(JSValue v) { return v_obj(v) && (vptr(v)->flags & OF_CALLABLE); }

/**
 * Implement IsConstructor.
 * @param v (JSValue)
 * @return (bool)
 */
bool jv_is_ctor(JSValue v) { return v_obj(v) && (vptr(v)->flags & OF_CTOR); }

/**
 * Implement IsArray: 1, 0, or -1 with a TypeError for a revoked proxy.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (int)
 */
int jv_is_array(JSContext* cx, JSValue v) {
    while (v_class(v, C_PROXY)) {
        JSProxy* p = (JSProxy*)vptr(v);
        if (js_is_null(p->handler)) {
            jerr_type(cx, "Cannot perform 'IsArray' on a proxy that has been revoked");
            return -1;
        }
        v = p->target;
    }
    return v_class(v, C_ARRAY);
}

/**
 * Make a number value, stored as an integer when exact; -0 stays a double.
 * @param d (f64)
 * @return (JSValue)
 */
JSValue js_number(f64 d) {
    i32 i = (i32)(d >= -2147483648.0 && d <= 2147483647.0 ? d : 0.5);
    if ((f64)i == d && (i || !signbit(d)))
        return js_int(i);
    if (d != d)
        d = NAN;
    u64 b;
    memcpy(&b, &d, 8);
    if (d != d)
        b = 0x7FF8000000000000ull;
    return b + JS_DOUBLE_OFFSET;
}

/**
 * Make a number value from a 64-bit integer, rounded beyond 2^53.
 * @param n (i64)
 * @return (JSValue)
 */
JSValue jv_i64(i64 n) {
    return n >= INT32_MIN && n <= INT32_MAX ? js_int((i32)n) : js_number((f64)n);
}

/**
 * Implement ToInt32 for a number: truncate modulo 2^32.
 * @param d (f64)
 * @return (i32)
 */
i32 jv_f64_to_i32(f64 d) {
#ifdef __ARM_FEATURE_JCVT
    return __builtin_arm_jcvt(d);
#else
    if (d >= -2147483648.0 && d <= 2147483647.0)
        return (i32)d;
    if (!isfinite(d))
        return 0;
    u64 b;
    memcpy(&b, &d, 8);
    int e = (int)(b >> 52 & 0x7FF) - 1075;
    u64 m = (b & 0xFFFFFFFFFFFFFull) | 1ull << 52;
    if (e >= 32)
        return 0;
    u32 r = e >= 0 ? (u32)(m << e) : e > -64 ? (u32)(m >> -e) : 0;
    return (i32)(b >> 63 ? 0u - r : r);
#endif
}

/**
 * Tell whether a code unit is white space for StringToNumber.
 * @param c (u32)
 * @return (bool)
 */
static bool str_ws(u32 c) {
    if (c < 128)
        return c == ' ' || (c >= 9 && c <= 13);
    return c == 0xA0 || c == 0xFEFF || c == 0x2028 || c == 0x2029 ||
           (c > 0xFF && c <= 0xFFFF && uc_white_space(c) && c != 0x85);
}

/**
 * Copies the trimmed string as ASCII; non-ASCII chars become 0xFF bytes so no parser accepts them.
 * @param rt (JSRuntime*)
 * @param s (JSString*)
 * @param buf (char*)
 * @param cap (size_t)
 * @param n (size_t*)
 * @return (char*)
 */
static char* trimmed_ascii(JSRuntime* rt, JSString* s, char* buf, size_t cap, size_t* n) {
    jstr_flat(rt, s);
    u32 a = 0, b = jstr_len(s);
    while (a < b && str_ws(jstr_at(s, a)))
        a++;
    while (b > a && str_ws(jstr_at(s, b - 1)))
        b--;
    char* p = b - a < cap ? buf : xmalloc(b - a + 1);
    for (u32 i = a; i < b; i++) {
        u32 c    = jstr_at(s, i);
        p[i - a] = c < 128 ? (char)c : '\xFF';
    }
    p[b - a] = 0;
    *n       = b - a;
    return p;
}

/**
 * Implement StringToNumber; NaN when the text is no number.
 * @param rt (JSRuntime*)
 * @param s (JSString*)
 * @return (f64)
 */
f64 jstr_to_number(JSRuntime* rt, JSString* s) {
    char buf[64];
    size_t n, used;
    u32 len = jstr_len(s);
    if (len == 1 && !(s->h.flags & SF_ROPE)) {
        u32 c = jstr_at(s, 0);
        if (c - '0' <= 9)
            return c - '0';
    }
    char* p = trimmed_ascii(rt, s, buf, sizeof buf, &n);
    f64 r   = NAN;
    if (!n)
        r = 0;
    else if (n > 2 && p[0] == '0' && !ch_digit(p[1]) && p[1] != '.' && p[1] != 'e' && p[1] != 'E') {
        int radix = p[1] == 'x' || p[1] == 'X'   ? 16
                    : p[1] == 'o' || p[1] == 'O' ? 8
                    : p[1] == 'b' || p[1] == 'B' ? 2
                                                 : 0;
        if (radix) {
            r = num_parse_radix(p + 2, n - 2, radix, &used);
            if (used != n - 2)
                r = NAN;
        }
    } else {
        r = num_parse(p, n, true, &used);
        if (used != n)
            r = NAN;
    }
    if (p != buf)
        free(p);
    return r;
}

/**
 * Implement Number::toString in radix 10.
 * @param rt (JSRuntime*)
 * @param d (f64)
 * @return (JSValue)
 */
JSValue jv_num_to_str(JSRuntime* rt, f64 d) {
    if (d >= 0 && d < 4294967295.0 && d == (f64)(u32)d)
        return key_to_value(rt, KEY_INDEX((u32)d));
    char b[NUM_BUF];
    int n = num_to_str(d, 10, b);
    return vcell(jstr_latin1(rt, (u8*)b, (u32)n));
}

/**
 * Implement ToPrimitive; hint 0 default, 1 number, 2 string.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param hint (int)
 * @return (JSValue)
 */
JSValue jv_to_primitive(JSContext* cx, JSValue v, int hint) {
    if (!v_obj(v))
        return v;
    JSValue f = TRY(jv_get_method(cx, v, cx->rt->atoms[SYM_toPrimitive]));
    if (!js_is_undefined(f)) {
        JSValue h = hint == 0 ? AK(dflt) : hint == 1 ? AK(number) : AK(string);
        JSValue r = TRY(jv_call(cx, f, v, 1, &h));
        return v_obj(r) ? jerr_type(cx, "Cannot convert object to primitive value") : r;
    }
    for (int i = 0; i < 2; i++) {
        f = TRY(jo_get(cx, as_obj(v), (i == 0) == (hint == 2) ? AK(toString) : AK(valueOf), v));
        if (jv_is_callable(f)) {
            JSValue r = TRY(jv_call(cx, f, v, 0, NULL));
            if (!v_obj(r))
                return r;
        }
    }
    return jerr_type(cx, "Cannot convert object to primitive value");
}

/**
 * Implement ToNumeric: a number, a BigInt or JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jv_to_numeric(JSContext* cx, JSValue v) {
    if (js_is_number(v))
        return v;
    if (js_is_cell(v)) {
        switch (vptr(v)->type) {
        case T_STRING:
            return js_number(jstr_to_number(cx->rt, as_str(v)));
        case T_BIGINT:
            return v;
        case T_SYMBOL:
            return jerr_type(cx, "Cannot convert a Symbol value to a number");
        default:
            v = TRY(jv_to_primitive(cx, v, 1));
            return jv_to_numeric(cx, v);
        }
    }
    return js_is_undefined(v) ? js_number(NAN) : js_int(v == JS_TRUE);
}

/**
 * Implement ToNumber; false on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param d (f64*)
 * @return (bool)
 */
bool jv_to_num(JSContext* cx, JSValue v, f64* d) {
    if (js_is_int(v)) {
        *d = js_as_int(v);
        return true;
    }
    v = jv_to_numeric(cx, v);
    if (v == JS_EXCEPTION)
        return false;
    if (js_is_bigint(v)) {
        jerr_type(cx, "Cannot convert a BigInt value to a number");
        return false;
    }
    *d = js_as_number(v);
    return true;
}

/**
 * Implement ToIntegerOrInfinity, never -0; false on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param d (f64*)
 * @return (bool)
 */
bool jv_to_integer(JSContext* cx, JSValue v, f64* d) {
    if (!jv_to_num(cx, v, d))
        return false;
    *d = isnan(*d) ? 0 : trunc(*d) + 0.0;
    return true;
}

/**
 * Implement ToIndex; false with a RangeError outside 0 to 2^53-1.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param d (f64*)
 * @return (bool)
 */
bool jv_to_index(JSContext* cx, JSValue v, f64* d) {
    if (js_is_undefined(v)) {
        *d = 0;
        return true;
    }
    if (!jv_to_integer(cx, v, d))
        return false;
    if (*d < 0 || *d > 9007199254740991.0) {
        jerr_range(cx, "Invalid index");
        return false;
    }
    return true;
}

/**
 * Implement ToLength; false on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param n (i64*)
 * @return (bool)
 */
bool jv_to_length(JSContext* cx, JSValue v, i64* n) {
    f64 d;
    if (!jv_to_integer(cx, v, &d))
        return false;
    *n = d <= 0 ? 0 : d >= 9007199254740991.0 ? 9007199254740991ll : (i64)d;
    return true;
}

/**
 * Implement LengthOfArrayLike; false on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param n (i64*)
 * @return (bool)
 */
bool jv_length(JSContext* cx, JSObject* o, i64* n) {
    if (o->h.cls == C_ARRAY) {
        *n = o->len;
        return true;
    }
    JSValue v = jo_get(cx, o, AK(length), vcell(o));
    return v != JS_EXCEPTION && jv_to_length(cx, v, n);
}

/**
 * Read a relative index, negative from the end, clamped to [0, len]; dflt for undefined.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param len (i64)
 * @param dflt (i64)
 * @param out (i64*)
 * @return (bool)
 */
bool jv_rel_index(JSContext* cx, JSValue v, i64 len, i64 dflt, i64* out) {
    if (js_is_undefined(v)) {
        *out = dflt;
        return true;
    }
    f64 d;
    if (!jv_to_integer(cx, v, &d))
        return false;
    if (d < 0)
        d = MAX(d + (f64)len, 0.0);
    *out = (i64)MIN(d, (f64)len);
    return true;
}

/**
 * Implement ToString; JS_EXCEPTION when it threw.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jv_to_str(JSContext* cx, JSValue v) {
    if (js_is_int(v)) {
        i32 i = js_as_int(v);
        if (i >= 0)
            return key_to_value(cx->rt, v);
    }
    if (js_is_number(v))
        return jv_num_to_str(cx->rt, js_as_number(v));
    if (js_is_cell(v))
        switch (vptr(v)->type) {
        case T_STRING:
            return v;
        case T_SYMBOL:
            return jerr_type(cx, "Cannot convert a Symbol value to a string");
        case T_BIGINT:
            return jbig_to_string(cx, as_big(v), 10);
        default:
            v = TRY(jv_to_primitive(cx, v, 2));
            return jv_to_str(cx, v);
        }
    return js_is_undefined(v) ? AK(undefined)
           : js_is_null(v)    ? AK(null_)
           : v == JS_TRUE     ? AK(true_)
                              : AK(false_);
}

/**
 * Implement ToBoolean, for which document.all is false.
 * @param v (JSValue)
 * @return (bool)
 */
bool jv_truthy(JSValue v) {
    if (js_is_int(v))
        return js_as_int(v) != 0;
    if (js_is_double(v)) {
        f64 d = js_as_double(v);
        return d == d && d != 0;
    }
    if (js_is_cell(v)) {
        Cell* c = vptr(v);
        return c->type == T_STRING   ? c->aux != 0
               : c->type == T_BIGINT ? as_big(v)->n != 0
                                     : !jv_is_undetectable(v);
    }
    return v == JS_TRUE;
}

/**
 * Convert to a boolean, which never fails.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (bool)
 */
bool js_to_bool(JSContext* cx, JSValue v) { return jv_truthy(v); }

/**
 * Convert to a number; false on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param out (f64*)
 * @return (bool)
 */
bool js_to_number(JSContext* cx, JSValue v, f64* out) { return jv_to_num(cx, v, out); }

/**
 * Convert to a 32-bit integer modulo 2^32 (WebIDL long); false on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param out (i32*)
 * @return (bool)
 */
bool js_to_i32(JSContext* cx, JSValue v, i32* out) {
    f64 d;
    if (!jv_to_num(cx, v, &d))
        return false;
    *out = jv_f64_to_i32(d);
    return true;
}

/**
 * Convert to an unsigned 32-bit integer modulo 2^32; false on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param out (u32*)
 * @return (bool)
 */
bool js_to_u32(JSContext* cx, JSValue v, u32* out) { return js_to_i32(cx, v, (i32*)out); }

/**
 * Convert to a 64-bit integer modulo 2^64 (WebIDL long long); false on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param out (i64*)
 * @return (bool)
 */
bool js_to_i64(JSContext* cx, JSValue v, i64* out) {
    f64 d;
    if (!jv_to_num(cx, v, &d))
        return false;
    if (!isfinite(d)) {
        *out = 0;
        return true;
    }
    d    = fmod(trunc(d), 18446744073709551616.0);
    *out = d < 0 ? (i64)(0 - (u64)-d) : (i64)(u64)d;
    return true;
}

/**
 * Convert to a string value; JS_EXCEPTION when it threw.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue js_to_string(JSContext* cx, JSValue v) { return jv_to_str(cx, v); }

/**
 * Convert to a primitive with the default hint; JS_EXCEPTION when it threw.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue js_to_primitive(JSContext* cx, JSValue v) { return jv_to_primitive(cx, v, 0); }

/**
 * Implement ToObject; TypeError for undefined and null.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue js_to_object(JSContext* cx, JSValue v) {
    if (v_obj(v))
        return v;
    if (js_is_nullish(v))
        return jerr_type(cx, "Cannot convert undefined or null to object");
    if (js_is_number(v))
        return jo_wrap_primitive(cx, C_NUMBER, v, cx->in[I_NumberPrototype]);
    if (js_is_bool(v))
        return jo_wrap_primitive(cx, C_BOOLEAN, v, cx->in[I_BooleanPrototype]);
    switch (vptr(v)->type) {
    case T_STRING:
        return jo_wrap_primitive(cx, C_STRING, v, cx->in[I_StringPrototype]);
    case T_SYMBOL:
        return jo_wrap_primitive(cx, C_SYMBOL, v, cx->in[I_SymbolPrototype]);
    default:
        return jo_wrap_primitive(cx, C_BIGINT, v, cx->in[I_BigIntPrototype]);
    }
}

/**
 * Implement IsStrictlyEqual (===); host objects with one identity are equal.
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (bool)
 */
bool jv_strict_eq(JSValue a, JSValue b) {
    if (js_is_number(a) && js_is_number(b))
        return js_as_number(a) == js_as_number(b);
    if (a == b)
        return true;
    if (js_is_cell(a) && js_is_cell(b) && vptr(a)->type == vptr(b)->type) {
        if (vptr(a)->type == T_STRING) {
            if (jstr_len(as_str(a)) != jstr_len(as_str(b)))
                return false;
            return jstr_eq(NULL, as_str(a), as_str(b));
        }
        if (vptr(a)->type == T_BIGINT)
            return jbig_eq(as_big(a), as_big(b));
        if (vptr(a)->type == T_OBJECT)
            return same_identity(a, b);
    }
    return false;
}

/**
 * Implement SameValueZero: like ===, but NaN equals itself.
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (bool)
 */
bool jv_same_value_zero(JSValue a, JSValue b) {
    if (js_is_number(a) && js_is_number(b)) {
        f64 x = js_as_number(a), y = js_as_number(b);
        return x == y || (x != x && y != y);
    }
    return jv_strict_eq(a, b);
}

/**
 * Implement SameValue: NaN equals itself and the zeros differ.
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (bool)
 */
bool jv_same_value(JSValue a, JSValue b) {
    if (js_is_number(a) && js_is_number(b)) {
        f64 x = js_as_number(a), y = js_as_number(b);
        return x == y ? signbit(x) == signbit(y) : x != x && y != y;
    }
    return jv_strict_eq(a, b);
}

/**
 * Compare as === does.
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (bool)
 */
bool js_strict_equals(JSValue a, JSValue b) { return jv_strict_eq(a, b); }

/**
 * Compare as Object.is does.
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (bool)
 */
bool js_same_value(JSValue a, JSValue b) { return jv_same_value(a, b); }

/**
 * Compare values of which exactly one is a BigInt, the other a string or number; -1 on exception.
 * @param cx (JSContext*)
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (int)
 */
static int bigint_loose_eq(JSContext* cx, JSValue a, JSValue b) {
    if (js_is_bigint(b)) {
        JSValue t = a;
        a         = b;
        b         = t;
    }
    if (!v_str(b))
        return jbig_cmp_f64(as_big(a), js_as_number(b)) == 0;
    b = jbig_from_string(cx, as_str(b));
    if (b == JS_EXCEPTION)
        return -1;
    return !js_is_undefined(b) && jbig_eq(as_big(a), as_big(b));
}

/**
 * Implement IsLooselyEqual (==): 1, 0, or -1 on exception.
 * @param cx (JSContext*)
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (int)
 */
int jv_loose_eq(JSContext* cx, JSValue a, JSValue b) {
    for (;;) {
        if ((js_is_number(a) && js_is_number(b)) || a == b)
            return jv_strict_eq(a, b);
        if (js_is_nullish(a) || js_is_nullish(b)) {
            if (js_is_nullish(a) && js_is_nullish(b))
                return 1;
            return jv_is_undetectable(a) || jv_is_undetectable(b);
        }
        if (js_is_bool(a)) {
            a = js_int(a == JS_TRUE);
            continue;
        }
        if (js_is_bool(b)) {
            b = js_int(b == JS_TRUE);
            continue;
        }
        int ta = js_is_cell(a) ? vptr(a)->type : 0, tb = js_is_cell(b) ? vptr(b)->type : 0;
        if (ta == tb)
            return jv_strict_eq(a, b);
        if (ta == T_OBJECT) {
            a = jv_to_primitive(cx, a, 0);
            if (a == JS_EXCEPTION)
                return -1;
            continue;
        }
        if (tb == T_OBJECT) {
            b = jv_to_primitive(cx, b, 0);
            if (b == JS_EXCEPTION)
                return -1;
            continue;
        }
        if (ta == T_SYMBOL || tb == T_SYMBOL)
            return 0;
        if (ta == T_BIGINT || tb == T_BIGINT)
            return bigint_loose_eq(cx, a, b);
        if (ta == T_STRING)
            a = js_number(jstr_to_number(cx->rt, as_str(a)));
        else
            b = js_number(jstr_to_number(cx->rt, as_str(b)));
    }
}

/**
 * Convert both operands to primitives, or to numeric values, first before second.
 * @param cx (JSContext*)
 * @param first (JSValue*)
 * @param second (JSValue*)
 * @param numeric (bool)
 * @return (bool)
 */
static bool convert_operands(JSContext* cx, JSValue* first, JSValue* second, bool numeric) {
    *first = numeric ? jv_to_numeric(cx, *first) : jv_to_primitive(cx, *first, 1);
    if (*first == JS_EXCEPTION)
        return false;
    *second = numeric ? jv_to_numeric(cx, *second) : jv_to_primitive(cx, *second, 1);
    return *second != JS_EXCEPTION;
}

/**
 * Implement IsLessThan: 1, 0, 2 when undefined, -1 on exception; swap converts b first.
 * @param cx (JSContext*)
 * @param a (JSValue)
 * @param b (JSValue)
 * @param swap (bool)
 * @return (int)
 */
int jv_less(JSContext* cx, JSValue a, JSValue b, bool swap) {
    JSValue *first = swap ? &b : &a, *second = swap ? &a : &b;
    if (!convert_operands(cx, first, second, false))
        return -1;
    if (v_str(a) && v_str(b))
        return jstr_cmp(cx->rt, as_str(a), as_str(b)) < 0;
    if (js_is_bigint(a) && v_str(b)) {
        b = jbig_from_string(cx, as_str(b));
        return b == JS_EXCEPTION ? -1 : js_is_undefined(b) ? 2 : jbig_cmp(as_big(a), as_big(b)) < 0;
    }
    if (v_str(a) && js_is_bigint(b)) {
        a = jbig_from_string(cx, as_str(a));
        return a == JS_EXCEPTION ? -1 : js_is_undefined(a) ? 2 : jbig_cmp(as_big(a), as_big(b)) < 0;
    }
    if (!convert_operands(cx, first, second, true))
        return -1;
    bool ba = js_is_bigint(a), bb = js_is_bigint(b);
    if (ba && bb)
        return jbig_cmp(as_big(a), as_big(b)) < 0;
    if (ba) {
        int c = jbig_cmp_f64(as_big(a), js_as_number(b));
        return c == 2 ? 2 : c < 0;
    }
    if (bb) {
        int c = jbig_cmp_f64(as_big(b), js_as_number(a));
        return c == 2 ? 2 : c > 0;
    }
    f64 x = js_as_number(a), y = js_as_number(b);
    return x != x || y != y ? 2 : x < y;
}

/**
 * Implement the + operator.
 * @param cx (JSContext*)
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (JSValue)
 */
JSValue jv_add(JSContext* cx, JSValue a, JSValue b) {
    if (js_is_number(a) && js_is_number(b))
        return js_number(js_as_number(a) + js_as_number(b));
    JSValue joined = jstr_join(cx->rt, a, b);
    if (joined)
        return joined;
    if (!(v_str(a) && v_str(b))) {
        a = TRY(jv_to_primitive(cx, a, 0));
        b = TRY(jv_to_primitive(cx, b, 0));
    }
    if (v_str(a) || v_str(b)) {
        a = TRY(jv_to_str(cx, a));
        b = TRY(jv_to_str(cx, b));
        return jstr_concat(cx, as_str(a), as_str(b));
    }
    a = TRY(jv_to_numeric(cx, a));
    b = TRY(jv_to_numeric(cx, b));
    if (js_is_number(a) && js_is_number(b))
        return js_number(js_as_number(a) + js_as_number(b));
    if (js_is_bigint(a) && js_is_bigint(b))
        return jbig_binary(cx, OP_ADD, as_big(a), as_big(b));
    return jerr_type(cx, "Cannot mix BigInt and other types, use explicit conversions");
}

/**
 * Implement Number::exponentiate, which differs from pow() for bases 1 and -1 and NaN.
 * @param a (f64)
 * @param b (f64)
 * @return (f64)
 */
static f64 js_pow(f64 a, f64 b) {
    if (b != b)
        return NAN;
    if (b == 0)
        return 1;
    if ((a == 1 || a == -1) && isinf(b))
        return NAN;
    return pow(a, b);
}

/**
 * Implement the arithmetic and bitwise operators other than + (OP_*).
 * @param cx (JSContext*)
 * @param op (int)
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (JSValue)
 */
JSValue jv_arith(JSContext* cx, int op, JSValue a, JSValue b) {
    a = TRY(jv_to_numeric(cx, a));
    b = TRY(jv_to_numeric(cx, b));
    if (js_is_bigint(a) || js_is_bigint(b)) {
        if (!js_is_bigint(a) || !js_is_bigint(b))
            return jerr_type(cx, "Cannot mix BigInt and other types, use explicit conversions");
        return jbig_binary(cx, op, as_big(a), as_big(b));
    }
    f64 x = js_as_number(a), y = js_as_number(b);
    switch (op) {
    case OP_SUB:
        return js_number(x - y);
    case OP_MUL:
        return js_number(x * y);
    case OP_DIV:
        return js_number(x / y);
    case OP_MOD:
        return js_number(isinf(y) && isfinite(x) ? x : fmod(x, y));
    case OP_EXP:
        return js_number(js_pow(x, y));
    case OP_BAND:
        return js_int(jv_f64_to_i32(x) & jv_f64_to_i32(y));
    case OP_BOR:
        return js_int(jv_f64_to_i32(x) | jv_f64_to_i32(y));
    case OP_BXOR:
        return js_int(jv_f64_to_i32(x) ^ jv_f64_to_i32(y));
    case OP_SHL:
        return js_int((i32)((u32)jv_f64_to_i32(x) << (jv_f64_to_i32(y) & 31)));
    case OP_SHR:
        return js_int(jv_f64_to_i32(x) >> (jv_f64_to_i32(y) & 31));
    case OP_USHR:
        return jv_i64((u32)jv_f64_to_i32(x) >> (jv_f64_to_i32(y) & 31));
    default:
        panic("bad operator %d", op);
    }
}

/**
 * Return the interned string that typeof gives.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jv_typeof(JSContext* cx, JSValue v) {
    if (js_is_number(v))
        return AK(number);
    if (js_is_cell(v))
        switch (vptr(v)->type) {
        case T_STRING:
            return AK(string);
        case T_SYMBOL:
            return AK(symbol);
        case T_BIGINT:
            return AK(bigint);
        default:
            return vptr(v)->flags & OF_HTMLDDA    ? AK(undefined)
                   : vptr(v)->flags & OF_CALLABLE ? AK(function_)
                                                  : AK(object);
        }
    return js_is_undefined(v) ? AK(undefined) : js_is_null(v) ? AK(object) : AK(boolean);
}

/**
 * Implement OrdinaryHasInstance: 1, 0, or -1 on exception.
 * @param cx (JSContext*)
 * @param c (JSValue)
 * @param v (JSValue)
 * @return (int)
 */
int jv_ordinary_has_instance(JSContext* cx, JSValue c, JSValue v) {
    if (!jv_is_callable(c))
        return 0;
    if (vptr(c)->cls == C_BOUND)
        return jv_instanceof(cx, v, ((JSBound*)vptr(c))->target);
    if (!v_obj(v))
        return 0;
    JSValue p = jo_get(cx, as_obj(c), AK(prototype), c);
    if (p == JS_EXCEPTION)
        return -1;
    if (!v_obj(p)) {
        jerr_value(cx, JS_TYPE_ERROR, "Function has non-object prototype '%s' in instanceof check",
                   p);
        return -1;
    }
    for (;;) {
        v = jo_get_proto(cx, as_obj(v));
        if (v == JS_EXCEPTION)
            return -1;
        if (!v_obj(v))
            return 0;
        if (v == p)
            return 1;
    }
}

/**
 * Implement InstanceofOperator: 1, 0, or -1 on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param c (JSValue)
 * @return (int)
 */
int jv_instanceof(JSContext* cx, JSValue v, JSValue c) {
    if (!v_obj(c)) {
        jerr_type(cx, "Right-hand side of 'instanceof' is not an object");
        return -1;
    }
    CHECK_STACK(cx, -1);
    JSValue h = jv_get_method(cx, c, cx->rt->atoms[SYM_hasInstance]);
    if (h == JS_EXCEPTION)
        return -1;
    if (v_class(h, C_NATIVE) && as_native(h)->fn == jfn_has_instance)
        return jv_ordinary_has_instance(cx, c, v);
    if (!js_is_undefined(h)) {
        JSValue r = jv_call(cx, h, c, 1, &v);
        return r == JS_EXCEPTION ? -1 : jv_truthy(r);
    }
    if (!jv_is_callable(c)) {
        jerr_type(cx, "Right-hand side of 'instanceof' is not callable");
        return -1;
    }
    return jv_ordinary_has_instance(cx, c, v);
}

/**
 * Append a short rendering of a value for messages, without running script.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param out (Buf*)
 * @return (void)
 */
void jv_describe(JSContext* cx, JSValue v, Buf* out) {
    if (v_str(v)) {
        buf_putc(out, '"');
        JSString* s = as_str(v);
        if (jstr_len(s) > 200)
            s = as_str(jstr_sub(cx, s, 0, 200));
        jstr_to_buf(cx->rt, s, out);
        buf_putc(out, '"');
        return;
    }
    if (js_is_symbol(v)) {
        buf_puts(out, S("Symbol("));
        if (v_str(as_sym(v)->desc))
            jstr_to_buf(cx->rt, as_str(as_sym(v)->desc), out);
        buf_putc(out, ')');
        return;
    }
    if (!v_obj(v)) {
        JSValue s = jv_to_str(cx, v);
        if (v_str(s))
            jstr_to_buf(cx->rt, as_str(s), out);
        return;
    }
    JSObject* o = as_obj(v);
    if (o->h.cls == C_ARRAY) {
        buf_puts(out, S("[object Array]"));
        return;
    }
    if (o->h.flags & OF_CALLABLE && (o->h.cls == C_FUNCTION || o->h.cls == C_NATIVE)) {
        JSValue s = jfn_to_string(cx, v);
        if (v_str(s)) {
            if (jstr_len(as_str(s)) > 200)
                s = jstr_sub(cx, as_str(s), 0, 200);
            jstr_to_buf(cx->rt, as_str(s), out);
        }
        return;
    }
    const char* fallback = js_classes[o->h.cls].name;
    for (JSObject* p = o; p; p = v_obj(jo_proto(p)) ? as_obj(jo_proto(p)) : NULL) {
        u32 a;
        i32 s = jshape_find(p->shape, AK(constructor), &a);
        if (s < 0 || a & PA_ACC || !v_obj(p->slots[s]))
            continue;
        JSObject* c = as_obj(p->slots[s]);
        i32 ns      = jshape_find(c->shape, AK(name), &a);
        if (ns < 0 || a & PA_ACC || !v_str(c->slots[ns]) || !jstr_len(as_str(c->slots[ns])))
            break;
        buf_puts(out, S("#<"));
        jstr_to_buf(cx->rt, as_str(c->slots[ns]), out);
        buf_putc(out, '>');
        return;
    }
    buf_printf(out, "#<%s>", fallback ? fallback : "Object");
}
