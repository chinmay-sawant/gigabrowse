#include "builtin.h"

/**
 * Group the digits of z in threes; z is an optional sign, digits and an optional fraction.
 * @param cx (JSContext*)
 * @param z (const char*)
 * @param n (size_t)
 * @return (JSValue)
 */
static JSValue grouped(JSContext* cx, const char* z, size_t n) {
    StrBuild b = {0};
    if (n && *z == '-') {
        sb_put(&b, '-');
        z++;
        n--;
    }
    const char* dot = memchr(z, '.', n);
    size_t whole    = dot ? (size_t)(dot - z) : n;
    if (dot) {
        while (z[n - 1] == '0')
            n--;
        if (z[n - 1] == '.')
            n--;
    }
    for (size_t i = 0; i < whole; i++) {
        if (i && (whole - i) % 3 == 0)
            sb_put(&b, ',');
        sb_put(&b, (u8)z[i]);
    }
    if (n > whole)
        sb_putn(&b, z + whole, n - whole);
    return sb_done(cx, &b);
}

/**
 * Format a BigInt with grouped digits.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue grouped_bigint(JSContext* cx, JSValue v) {
    JSString* s = as_str(TRY(jbig_to_string(cx, as_big(v), 10)));
    return grouped(cx, (const char*)jstr_l(s), jstr_len(s));
}

/**
 * Implement Number.prototype.toLocaleString for en-US.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue number_locale(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue v     = v_class(c->this_val, C_NUMBER) ? as_box(c->this_val)->v : c->this_val;
    if (!js_is_number(v))
        return jerr_type(cx, "Number.prototype.toLocaleString requires that 'this' be a Number");
    f64 d = js_as_number(v);
    if (isnan(d))
        return AK(NaN);
    if (isinf(d))
        return js_string(cx, d < 0 ? S("-\xE2\x88\x9E") : S("\xE2\x88\x9E"));
    if (fabs(d) >= 1e21)
        return grouped_bigint(cx, jbig_from_f64(cx, d));
    char b[NUM_BUF];
    int n = num_to_fixed(fabs(d), 3, b + 1);
    b[0]  = '-';
    return signbit(d) ? grouped(cx, b, (size_t)n + 1) : grouped(cx, b + 1, (size_t)n);
}

/**
 * Implement BigInt.prototype.toLocaleString for en-US.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue bigint_locale(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue v     = v_class(c->this_val, C_BIGINT) ? as_box(c->this_val)->v : c->this_val;
    if (!js_is_bigint(v))
        return jerr_type(cx, "BigInt.prototype.toLocaleString requires that 'this' be a BigInt");
    return grouped_bigint(cx, v);
}

/**
 * Add toLocaleString to the prototypes of Number and BigInt.
 * @param cx (JSContext*)
 * @return (void)
 */
void js_init_number(JSContext* cx) {
    jb_method(cx, cx->in[I_NumberPrototype], "toLocaleString", number_locale, 0, 0);
    jb_method(cx, cx->in[I_BigIntPrototype], "toLocaleString", bigint_locale, 0, 0);
}
