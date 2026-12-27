#include "idb.h"
#include <math.h>

enum { K_END, K_NUM = 0x10, K_DATE = 0x20, K_STR = 0x30, K_BIN = 0x40, K_ARR = 0x50 };

/**
 * Append a double as 8 bytes that sort by value; -0 becomes 0.
 * @param out (Buf*)
 * @param d (f64)
 * @return (void)
 */
static void put_num(Buf* out, f64 d) {
    u64 u;
    if (d == 0)
        d = 0;
    memcpy(&u, &d, 8);
    u = u >> 63 ? ~u : u | (u64)1 << 63;
    for (int i = 56; i >= 0; i -= 8)
        buf_putc(out, (char)(u >> i));
}

/**
 * Append a UTF-16 unit as bytes that sort alike: 1 byte below 0x7F, else 3; the first is never 0.
 * @param out (Buf*)
 * @param u (u32)
 * @return (void)
 */
static void put_unit(Buf* out, u32 u) {
    if (u < 0x7F) {
        buf_putc(out, (char)(u + 1));
        return;
    }
    buf_putc(out, (char)(0x80 | u >> 14));
    buf_putc(out, (char)(u >> 7 & 127));
    buf_putc(out, (char)(u & 127));
}

/**
 * "Convert a value to a key", appended to out; false when it is none or an exception is pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param out (Buf*)
 * @param depth (int)
 * @return (bool)
 */
bool idb_key(JSContext* cx, JSValue v, Buf* out, int depth) {
    u8* p;
    size_t n;
    JSArrayType t;
    bool view;
    if (js_is_number(v) || js_is_date(v)) {
        f64 d = js_is_number(v) ? js_as_number(v) : js_date_value(v);
        if (isnan(d))
            return false;
        buf_putc(out, js_is_number(v) ? K_NUM : K_DATE);
        put_num(out, d);
        return true;
    }
    if (js_is_string(v)) {
        Str s = js_str_atomic(cx, v);
        buf_putc(out, K_STR);
        for (const char *q = s.p, *end = s.p + s.n; q < end;) {
            u32 c = utf8_next(&q, end);
            if (c > 0xFFFF) {
                put_unit(out, 0xD800 + ((c - 0x10000) >> 10));
                put_unit(out, 0xDC00 + (c & 0x3FF));
            } else
                put_unit(out, c);
        }
        buf_putc(out, 0);
        return true;
    }
    if (js_buffer_bytes(v, &p, &n, &t, &view)) {
        buf_putc(out, K_BIN);
        for (size_t i = 0; i < n; i++) {
            if (p[i] < 2)
                buf_putc(out, 1);
            buf_putc(out, (char)(p[i] < 2 ? p[i] + 1 : p[i]));
        }
        buf_putc(out, 0);
        return true;
    }
    if (!js_is_object(v) || !js_is_array(cx, v) || depth > 200)
        return false;
    i64 len = js_length(cx, v);
    if (len < 0)
        return false;
    buf_putc(out, K_ARR);
    for (i64 i = 0; i < len; i++) {
        char at[24];
        snprintf(at, sizeof at, "%lld", (long long)i);
        JSValue x = js_has_own(cx, v, str_c(at)) <= 0 ? JS_EXCEPTION : js_get_index(cx, v, (u32)i);
        if (js_is_exception(x) || js_is_undefined(x) || out->n > 64u << 20 ||
            !idb_key(cx, x, out, depth + 1))
            return false;
    }
    buf_putc(out, K_END);
    return true;
}

/**
 * Append a UTF-16 unit to b as UTF-8, joining surrogate pairs.
 * @param b (Buf*)
 * @param u (u32)
 * @param high (u32*) the high surrogate that waits for its other half, or 0
 * @return (void)
 */
static void put_utf16(Buf* b, u32 u, u32* high) {
    char c[4];
    if (*high && u >= 0xDC00 && u < 0xE000) {
        buf_put(b, c, (size_t)utf8_put(c, 0x10000 + ((*high - 0xD800) << 10) + (u - 0xDC00)));
        *high = 0;
        return;
    }
    if (*high)
        buf_put(b, c, (size_t)utf8_put(c, *high));
    *high = u >= 0xD800 && u < 0xDC00 ? u : 0;
    if (!*high)
        buf_put(b, c, (size_t)utf8_put(c, u));
}

/**
 * Decode the 8 bytes that put_num() wrote.
 * @param p (const u8*)
 * @return (f64)
 */
static f64 read_num(const u8* p) {
    u64 u = 0;
    f64 d;
    for (int i = 0; i < 8; i++)
        u = u << 8 | p[i];
    u = u >> 63 ? u & ~((u64)1 << 63) : ~u;
    memcpy(&d, &u, 8);
    return d;
}

/**
 * Decode a string key, whose units put_unit() wrote, and move *pp to its end mark.
 * @param cx (JSContext*)
 * @param pp (const u8**)
 * @param end (const u8*)
 * @return (JSValue)
 */
static JSValue read_string(JSContext* cx, const u8** pp, const u8* end) {
    const u8* p = *pp;
    Buf b       = {0};
    u32 high    = 0;
    while (p < end && *p) {
        if (*p < 0x80)
            put_utf16(&b, *p++ - 1u, &high);
        else if (end - p >= 3) {
            put_utf16(&b, (u32)(p[0] & 3) << 14 | (u32)p[1] << 7 | p[2], &high);
            p += 3;
        } else
            break;
    }
    if (high) {
        char c[4];
        buf_put(&b, c, (size_t)utf8_put(c, high));
    }
    JSValue r = js_string(cx, buf_str(&b));
    buf_free(&b);
    *pp = p;
    return r;
}

/**
 * Decode a binary key into an ArrayBuffer and move *pp to its end mark.
 * @param cx (JSContext*)
 * @param pp (const u8**)
 * @param end (const u8*)
 * @return (JSValue)
 */
static JSValue read_binary(JSContext* cx, const u8** pp, const u8* end) {
    const u8* p = *pp;
    Buf b       = {0};
    while (p < end && *p) {
        if (*p == 1 && p + 1 < end) {
            buf_putc(&b, (char)(p[1] - 1));
            p += 2;
        } else
            buf_putc(&b, (char)*p++);
    }
    JSValue r = js_arraybuffer(cx, b.p ? b.p : "", b.n);
    buf_free(&b);
    *pp = p;
    return r;
}

/**
 * Decode the key at *pp into a JS value and move *pp past it; undefined for damaged bytes.
 * @param w (Web*)
 * @param pp (const u8**)
 * @param end (const u8*)
 * @return (JSValue)
 */
static JSValue read_key(Web* w, const u8** pp, const u8* end) {
    JSContext* cx = w->cx;
    const u8* p   = *pp;
    int tag       = p < end ? *p++ : 0;
    JSValue r     = JS_UNDEFINED;
    if ((tag == K_NUM || tag == K_DATE) && end - p >= 8) {
        f64 d = read_num(p);
        r     = tag == K_NUM ? js_number(d) : js_date(cx, d);
        p += 8;
    } else if (tag == K_STR || tag == K_BIN || tag == K_ARR) {
        if (tag == K_STR)
            r = read_string(cx, &p, end);
        else if (tag == K_BIN)
            r = read_binary(cx, &p, end);
        else {
            r = js_array(cx, NULL, 0);
            while (p < end && *p)
                js_array_push(cx, r, read_key(w, &p, end));
        }
        p += p < end;
    }
    *pp = p;
    return r;
}

/**
 * Return the JS value of an encoded key.
 * @param w (Web*)
 * @param k (Str)
 * @return (JSValue)
 */
JSValue idb_key_js(Web* w, Str k) {
    const u8* p = (const u8*)k.p;
    return read_key(w, &p, p + k.n);
}

/**
 * Return the length in bytes of the first key in s.
 * @param s (Str)
 * @return (size_t)
 */
size_t idb_key_len(Str s) {
    size_t i = 0, depth = 0;
    do {
        int tag = i < s.n ? (u8)s.p[i++] : 0;
        if (tag == K_NUM || tag == K_DATE)
            i += 8;
        else if (tag == K_STR) {
            while (i < s.n && s.p[i])
                i += (u8)s.p[i] < 0x80 ? 1 : 3;
            i++;
        } else if (tag == K_BIN) {
            while (i < s.n && s.p[i])
                i++;
            i++;
        } else if (tag == K_ARR)
            depth++;
        else if (depth)
            depth--;
        else
            break;
    } while (depth && i < s.n);
    return MIN(i, s.n);
}

/**
 * Tell whether s can be a part of a key path (an identifier, checked loosely past ASCII).
 * @param s (Str)
 * @return (bool)
 */
static bool ident(Str s) {
    if (!s.n || (s.p[0] >= '0' && s.p[0] <= '9'))
        return false;
    for (const char *p = s.p, *end = s.p + s.n; p < end;) {
        u32 c = utf8_next(&p, end);
        if (c < 128 ? !((c | 32) >= 'a' && (c | 32) <= 'z') && !(c >= '0' && c <= '9') &&
                          c != '_' && c != '$'
                    : c == 0xA0 || (c >= 0x2000 && c <= 0x206F && c != 0x200C && c != 0x200D) ||
                          c == 0x3000 || c == 0xFEFF)
            return false;
    }
    return true;
}

/**
 * Take the next part up to a dot off a key path; false when none is left.
 * @param rest (Str*)
 * @param part (Str*)
 * @return (bool)
 */
static bool step(Str* rest, Str* part) {
    if (!rest->p)
        return false;
    ptrdiff_t dot = str_find_ch(*rest, '.');
    *part         = dot < 0 ? *rest : str_sub(*rest, 0, (size_t)dot);
    *rest         = dot < 0 ? (Str){0} : str_sub(*rest, (size_t)dot + 1, rest->n);
    if (dot >= 0 && !rest->p)
        *rest = S("");
    return true;
}

/**
 * Tell whether p is a "valid key path" string.
 * @param p (Str)
 * @return (bool)
 */
bool idb_keypath_ok(Str p) {
    Str part;
    if (!p.n)
        return true;
    while (step(&p, &part))
        if (!ident(part))
            return false;
    return true;
}

/**
 * Return the keyPath attribute: null, a string or an array of strings.
 * @param w (Web*)
 * @param kp (const KeyPath*)
 * @return (JSValue)
 */
JSValue idb_keypath_js(Web* w, const KeyPath* kp) {
    if (!kp->set)
        return JS_NULL;
    if (!kp->array)
        return web_str(w, kp->p.p[0]);
    JSValue a = js_array(w->cx, NULL, 0);
    for (size_t i = 0; i < kp->p.n; i++)
        js_array_push(w->cx, a, web_str(w, kp->p.p[i]));
    return a;
}

/**
 * Evaluate one key path string on v: 1 found, 0 no such value, -1 threw.
 * @param w (Web*)
 * @param v (JSValue)
 * @param path (Str)
 * @param out (JSValue*)
 * @return (int)
 */
static int eval_one(Web* w, JSValue v, Str path, JSValue* out) {
    JSContext* cx = w->cx;
    Str part;
    if (path.n)
        while (step(&path, &part)) {
            WebBlob* b = js_is_object(v) ? web_unwrap(v, WI_Blob) : NULL;
            if (js_is_string(v) && str_eq(part, S("length")))
                v = js_number((f64)utf8_to_utf16_len(js_str_atomic(cx, v)));
            else if (!js_is_object(v))
                return 0;
            else if (b && str_eq(part, S("size")))
                v = js_number((f64)b->n);
            else if (b && str_eq(part, S("type")))
                v = web_str(w, b->type);
            else if (b && b->file && str_eq(part, S("name")))
                v = web_str(w, b->name);
            else if (b && b->file && str_eq(part, S("lastModified")))
                v = js_number(b->mtime);
            else {
                int has = js_has_own(cx, v, part);
                if (has <= 0)
                    return has;
                v = js_get(cx, v, part);
                if (js_is_exception(v))
                    return -1;
                if (js_is_undefined(v))
                    return 0;
            }
        }
    *out = v;
    return 1;
}

/**
 * "Evaluate a key path" on v into *out, an array for a sequence of paths.
 * @param w (Web*)
 * @param v (JSValue)
 * @param kp (const KeyPath*)
 * @param out (JSValue*)
 * @return (int)
 */
int idb_eval(Web* w, JSValue v, const KeyPath* kp, JSValue* out) {
    if (!kp->array)
        return eval_one(w, v, kp->p.p[0], out);
    *out = js_array(w->cx, NULL, 0);
    for (size_t i = 0; i < kp->p.n; i++) {
        JSValue x;
        int r = eval_one(w, v, kp->p.p[i], &x);
        if (r <= 0)
            return r;
        js_array_push(w->cx, *out, x);
    }
    return 1;
}

/**
 * "Check that a key could be injected into a value" at path.
 * @param w (Web*)
 * @param v (JSValue)
 * @param path (Str)
 * @return (bool)
 */
bool idb_can_inject(Web* w, JSValue v, Str path) {
    Str part;
    while (step(&path, &part)) {
        if (!js_is_object(v))
            return false;
        if (!path.p)
            return true;
        int has = js_has_own(w->cx, v, part);
        if (has <= 0)
            return !has;
        v = js_get(w->cx, v, part);
    }
    return true;
}

/**
 * "Inject a key into a value" at path, making the objects on the way; false when it threw.
 * @param w (Web*)
 * @param v (JSValue)
 * @param path (Str)
 * @param key (JSValue)
 * @return (bool)
 */
bool idb_inject(Web* w, JSValue v, Str path, JSValue key) {
    Str part;
    while (step(&path, &part)) {
        if (!path.p)
            return js_define(w->cx, v, part, key, JS_WC | JS_ENUMERABLE);
        if (js_has_own(w->cx, v, part) <= 0)
            js_define(w->cx, v, part, js_object(w->cx), JS_WC | JS_ENUMERABLE);
        v = js_get(w->cx, v, part);
    }
    return true;
}
