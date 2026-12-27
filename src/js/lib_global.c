#include "builtin.h"

/**
 * Implement the eval function when called indirectly: the text runs in the global scope.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue eval_(JSCall* c) { return jeval_indirect(c->cx, ARG(0)); }

/**
 * ASCII prefix after leading white space, in b.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param b (Buf*)
 * @return (bool)
 */
static bool number_text(JSContext* cx, JSValue v, Buf* b) {
    v = jv_to_str(cx, v);
    if (v == JS_EXCEPTION)
        return false;
    JSString* s = jstr_flat(cx->rt, as_str(v));
    u32 i = 0, n = jstr_len(s);
    while (i < n && lib_ws(jstr_at(s, i)))
        i++;
    for (; i < n; i++) {
        u32 u = jstr_at(s, i);
        if (u > 126 || u < 33)
            break;
        buf_putc(b, (char)u);
    }
    return true;
}

/**
 * Implement parseFloat.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue parse_float(JSCall* c) {
    if (js_is_int(ARG(0)))
        return ARG(0);
    Buf b = {0};
    size_t used;
    if (!number_text(c->cx, ARG(0), &b))
        return JS_EXCEPTION;
    f64 d = num_parse(b.p ? b.p : "", b.n, true, &used);
    buf_free(&b);
    return js_number(used ? d : NAN);
}

/**
 * Return the value of a digit or letter in radix 36, or 99 for other characters.
 * @param ch (char)
 * @return (int)
 */
static int digit_of(char ch) {
    return ch >= '0' && ch <= '9'                 ? ch - '0'
           : (ch | 32) >= 'a' && (ch | 32) <= 'z' ? (ch | 32) - 'a' + 10
                                                  : 99;
}

/**
 * Implement parseInt.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue parse_int(JSCall* c) {
    if (js_is_int(ARG(0)) && c->argc < 2)
        return ARG(0);
    Buf b = {0};
    i32 r;
    if (!number_text(c->cx, ARG(0), &b))
        return JS_EXCEPTION;
    if (!js_to_i32(c->cx, ARG(1), &r)) {
        buf_free(&b);
        return JS_EXCEPTION;
    }
    size_t i = 0, used, e;
    bool neg = b.n && b.p[0] == '-';
    if (b.n && (b.p[0] == '-' || b.p[0] == '+'))
        i++;
    f64 d = NAN;
    if (r == 0 || (r >= 2 && r <= 36)) {
        if ((r == 0 || r == 16) && b.n > i + 1 && b.p[i] == '0' && (b.p[i + 1] | 32) == 'x') {
            r = 16;
            i += 2;
        }
        if (r == 0)
            r = 10;
        for (e = i; e < b.n && digit_of(b.p[e]) < r; e++) {
        }
        if (e > i)
            d = r == 10 ? num_parse(b.p + i, e - i, false, &used)
                        : num_parse_radix(b.p + i, e - i, r, &used);
    }
    buf_free(&b);
    return js_number(neg ? -d : d);
}

/**
 * Implement the global isNaN, which converts its argument.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue is_nan(JSCall* c) {
    f64 d;
    return jv_to_num(c->cx, ARG(0), &d) ? js_bool(isnan(d)) : JS_EXCEPTION;
}

/**
 * Implement the global isFinite, which converts its argument.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue is_finite(JSCall* c) {
    f64 d;
    return jv_to_num(c->cx, ARG(0), &d) ? js_bool(isfinite(d)) : JS_EXCEPTION;
}

/**
 * Free the output so far and throw the URIError.
 * @param cx (JSContext*)
 * @param b (StrBuild*)
 * @return (JSValue)
 */
static JSValue malformed(JSContext* cx, StrBuild* b) {
    sb_free(b);
    return js_throw_error(cx, JS_URI_ERROR, "URI malformed");
}

#define THIS_STR_ARG() jstr_flat(cx->rt, as_str(TRY(jv_to_str(cx, ARG(0)))))

/**
 * Implement encodeURI, encodeURIComponent and escape.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue encode(JSCall* c) {
    JSContext* cx    = c->cx;
    JSString* s      = THIS_STR_ARG();
    const char* keep = c->magic == 2 ? "@*_+-./" : c->magic ? "-_.!~*'()" : "-_.!~*'();/?:@&=+$,#";
    StrBuild b       = {0};
    for (u32 i = 0, n = jstr_len(s); i < n; i++) {
        u32 u = jstr_at(s, i);
        if (u < 128 && ((digit_of((char)u) < 36) || (u && strchr(keep, (int)u)))) {
            sb_put(&b, u);
            continue;
        }
        char t[8];
        if (c->magic == 2) {
            snprintf(t, sizeof t, u < 256 ? "%%%02X" : "%%u%04X", u);
            sb_puts(&b, t);
            continue;
        }
        if (u >= 0xDC00 && u < 0xE000)
            return malformed(cx, &b);
        if (u >= 0xD800 && u < 0xDC00) {
            u32 lo = i + 1 < n ? jstr_at(s, i + 1) : 0;
            if (lo < 0xDC00 || lo > 0xDFFF)
                return malformed(cx, &b);
            u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
            i++;
        }
        char enc[4];
        int m = utf8_put(enc, u);
        for (int j = 0; j < m; j++) {
            snprintf(t, sizeof t, "%%%02X", (u8)enc[j]);
            sb_puts(&b, t);
        }
    }
    return sb_done(cx, &b);
}

/**
 * Return the value of exactly digits hex digits at i, or -1 when they are not there.
 * @param s (JSString*)
 * @param i (u32)
 * @param digits (int)
 * @return (int)
 */
static int hex_at(JSString* s, u32 i, int digits) {
    int v = 0;
    if (i + (u32)digits > jstr_len(s))
        return -1;
    for (int j = 0; j < digits; j++) {
        u32 u = jstr_at(s, i + (u32)j);
        int d = u < 128 ? digit_of((char)u) : 99;
        if (d > 15)
            return -1;
        v = v << 4 | d;
    }
    return v;
}

/**
 * Decode the rest of a %-encoded UTF-8 sequence with the given lead byte; -1 if it is invalid.
 * *i goes from the last digit of the lead byte to the last digit of the sequence.
 * @param s (JSString*)
 * @param lead (u32)
 * @param i (u32*)
 * @return (i32)
 */
static i32 decode_utf8_tail(JSString* s, u32 lead, u32* i) {
    int more = lead >= 0xC2 && lead < 0xE0   ? 1
               : (lead & 0xF0) == 0xE0       ? 2
               : lead >= 0xF0 && lead < 0xF5 ? 3
                                             : 0;
    if (!more)
        return -1;
    u32 cp = lead & (0x3Fu >> more);
    for (int j = 0; j < more; j++) {
        bool escape = *i + 1 < jstr_len(s) && jstr_at(s, *i + 1) == '%';
        int x       = escape ? hex_at(s, *i + 2, 2) : -1;
        if (x < 0 || (x & 0xC0) != 0x80)
            return -1;
        cp = cp << 6 | ((u32)x & 0x3F);
        *i += 3;
    }
    bool overlong = (more == 2 && cp < 0x800) || (more == 3 && cp < 0x10000);
    return overlong || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000) ? -1 : (i32)cp;
}

/**
 * Implement decodeURI, which keeps escapes of reserved characters, and decodeURIComponent.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue decode(JSCall* c) {
    JSContext* cx = c->cx;
    JSString* s   = THIS_STR_ARG();
    StrBuild b    = {0};
    for (u32 i = 0, n = jstr_len(s); i < n; i++) {
        u32 u = jstr_at(s, i);
        if (u != '%') {
            sb_put(&b, u);
            continue;
        }
        int h = hex_at(s, i + 1, 2);
        if (h < 0)
            return malformed(cx, &b);
        i += 2;
        if (h >= 0x80) {
            i32 cp = decode_utf8_tail(s, (u32)h, &i);
            if (cp < 0)
                return malformed(cx, &b);
            sb_put_cp(&b, (u32)cp);
        } else if (!c->magic && h && strchr(";/?:@&=+$,#", h))
            sb_put_range(cx->rt, &b, s, i - 2, i + 1);
        else
            sb_put(&b, (u32)h);
    }
    return sb_done(cx, &b);
}

/**
 * Implement unescape; malformed escapes stay as they are.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue unescape(JSCall* c) {
    JSContext* cx = c->cx;
    JSString* s   = THIS_STR_ARG();
    StrBuild b    = {0};
    for (u32 i = 0, n = jstr_len(s); i < n; i++) {
        u32 u = jstr_at(s, i);
        int h = -1;
        if (u == '%') {
            if (i + 1 < n && jstr_at(s, i + 1) == 'u' && (h = hex_at(s, i + 2, 4)) >= 0)
                i += 5;
            else if ((h = hex_at(s, i + 1, 2)) >= 0)
                i += 2;
        }
        sb_put(&b, h >= 0 ? (u32)h : u);
    }
    return sb_done(cx, &b);
}

/**
 * Install the functions and constants of the global object; Number must exist already.
 * @param cx (JSContext*)
 * @return (void)
 */
void lib_global(JSContext* cx) {
    JSValue g                  = vcell(cx->global);
    static const JSPropDef d[] = {
        JS_NUMC("NaN", NAN),
        JS_NUMC("Infinity", INFINITY),
        JS_METHOD("parseFloat", parse_float, 1, 0),
        JS_METHOD("parseInt", parse_int, 2, 0),
        JS_METHOD("isNaN", is_nan, 1, 0),
        JS_METHOD("isFinite", is_finite, 1, 0),
        JS_METHOD("encodeURI", encode, 1, 0),
        JS_METHOD("encodeURIComponent", encode, 1, 1),
        JS_METHOD("escape", encode, 1, 2),
        JS_METHOD("decodeURI", decode, 1, 0),
        JS_METHOD("decodeURIComponent", decode, 1, 1),
        JS_METHOD("unescape", unescape, 1, 0),
    };
    JB_PROPS(cx, g, d);
    js_define(cx, g, S("undefined"), JS_UNDEFINED, 0);
    jb_global(cx, "globalThis", cx->global_this);
    cx->in[I_eval]                    = jb_method(cx, g, "eval", eval_, 1, 0);
    static const char* const shared[] = {"parseFloat", "parseInt"};
    for (int i = 0; i < 2; i++)
        js_define(cx, cx->in[I_Number], str_c(shared[i]), js_get(cx, g, str_c(shared[i])), JS_WC);
}
