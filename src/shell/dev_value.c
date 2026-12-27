#include "dev.h"
#include <math.h>

enum { DEEP = 1000, NAMES = 1000000 };

#define SIZE_MAX_ ((size_t)256 << 20)

typedef struct Writer {
    JSContext* cx;
    Buf* out;
    int depth;
    const char* why;
} Writer;

static void put(Writer* w, JSValue v);

/**
 * Take what a getter has thrown and go on with undefined.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue calm(JSContext* cx, JSValue v) {
    if (!js_is_exception(v))
        return v;
    js_take_exception(cx);
    return JS_UNDEFINED;
}

/**
 * Tell whether a value has a place in JSON.
 * @param v (JSValue)
 * @return (bool)
 */
static bool has_json(JSValue v) { return !js_is_undefined(v) && !js_is_symbol(v); }

/**
 * Write an array.
 * @param w (Writer*)
 * @param v (JSValue)
 * @return (void)
 */
static void put_list(Writer* w, JSValue v) {
    const JSValue n = calm(w->cx, js_get(w->cx, v, S("length")));
    const f64 count = js_is_number(n) ? js_as_number(n) : 0;
    buf_putc(w->out, '[');
    for (u32 i = 0; (f64)i < count && !w->why; i++) {
        const JSValue x = calm(w->cx, js_get_index(w->cx, v, i));
        if (i)
            buf_putc(w->out, ',');
        if (has_json(x))
            put(w, x);
        else
            buf_puts(w->out, S("null"));
    }
    buf_putc(w->out, ']');
}

typedef struct Names {
    JSContext* cx;
    Arena mem;
    VEC(Str) keys;
} Names;

/**
 * Note the name of a property that counts.
 * @param ud (void*) Names
 * @param q (const JSDebugProp*)
 * @return (void)
 */
static void note(void* ud, const JSDebugProp* q) {
    Names* all = ud;
    if (!(q->attrs & JS_ENUMERABLE) || js_is_symbol(q->key))
        return;
    const Str name = js_to_str(all->cx, q->key, &all->mem);
    if (name.p)
        vec_push(&all->keys, arena_str(&all->mem, name));
}

/**
 * Write an object: its own properties that can be enumerated.
 * @param w (Writer*)
 * @param v (JSValue)
 * @return (void)
 */
static void put_members(Writer* w, JSValue v) {
    Names all = {.cx = w->cx};
    int n     = 0;
    js_debug_props(w->cx, v, NAMES, note, &all);
    buf_putc(w->out, '{');
    for (size_t i = 0; i < all.keys.n && !w->why; i++) {
        const JSValue x = calm(w->cx, js_get(w->cx, v, all.keys.p[i]));
        if (has_json(x)) {
            dev_put(w->out, "%r%s:", n++ ? S(",") : S(""), all.keys.p[i]);
            put(w, x);
        }
    }
    buf_putc(w->out, '}');
    vec_free(&all.keys);
    arena_free(&all.mem);
}

/**
 * Write a value.
 * @param w (Writer*)
 * @param v (JSValue)
 * @return (void)
 */
static void put(Writer* w, JSValue v) {
    const char* kind = js_is_object(v) ? js_debug_kind(v) : NULL;
    if (w->depth >= DEEP)
        w->why = "Object reference chain is too long";
    else if (js_is_bigint(v) || w->out->n > SIZE_MAX_)
        w->why = "Object couldn't be returned by value";
    if (w->why)
        return;
    w->depth++;
    if (js_is_null(v))
        buf_puts(w->out, S("null"));
    else if (js_is_bool(v))
        buf_puts(w->out, v == JS_TRUE ? S("true") : S("false"));
    else if (js_is_number(v) && !isfinite(js_as_number(v)))
        buf_puts(w->out, S("null"));
    else if (js_is_number(v)) {
        Arena a = {0};
        buf_puts(w->out, js_to_str(w->cx, v, &a));
        arena_free(&a);
    } else if (js_is_string(v))
        json_quote(w->out, js_str_atomic(w->cx, v));
    else if (kind && !strcmp(kind, "array"))
        put_list(w, v);
    else if (js_is_function(v))
        buf_puts(w->out, S("{}"));
    else
        put_members(w, v);
    w->depth--;
}

/**
 * Append a value as JSON.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param out (Buf*)
 * @return (const char*) why it cannot be done, or NULL
 */
const char* dev_value(JSContext* cx, JSValue v, Buf* out) {
    Writer w = {.cx = cx, .out = out};
    put(&w, v);
    return w.why;
}
