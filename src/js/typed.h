#ifndef JS_TYPED_H
#define JS_TYPED_H
#include "internal.h"
#include <stdatomic.h>

typedef struct SharedMem {
    _Atomic u32 refs;
    _Atomic size_t len;
    size_t max;
    u8* data;
    size_t mapped;
} SharedMem;

typedef struct JSBuffer {
    JSObject o;
    u8* data;
    size_t len;
    size_t max;
    bool resizable, detached;
    SharedMem* shared;
    JSValue owner;
} JSBuffer;

#define as_buf(v) ((JSBuffer*)vptr(v))

typedef struct JSTyped {
    JSObject o;
    JSBuffer* buf;
    size_t off;
    size_t len;
    size_t end;
    u8 type, shift;
    bool track;
} JSTyped;

#define as_typed(v) ((JSTyped*)vptr(v))

/**
 * Return the byte length now; growable shared memory may have grown on another thread.
 * @param b (JSBuffer*)
 * @return (size_t)
 */
static inline size_t jbuf_len(JSBuffer* b) {
    if (UNLIKELY(b->shared && b->resizable))
        b->len = atomic_load_explicit(&b->shared->len, memory_order_seq_cst);
    return b->len;
}

/**
 * Out of bounds: the buffer was detached or shrunk under the view.
 * @param t (JSTyped*)
 * @return (bool)
 */
static inline bool jt_oob(JSTyped* t) {
    size_t n = jbuf_len(t->buf);
    return t->buf->detached || (t->track ? t->off : t->end) > n;
}

/**
 * Return the view's length in elements, or 0 when it is out of bounds.
 * @param t (JSTyped*)
 * @return (size_t)
 */
static inline size_t jt_len(JSTyped* t) {
    if (jt_oob(t))
        return 0;
    return t->track ? (t->buf->len - t->off) >> t->shift : t->len;
}

/**
 * Return the address of element i; bounds are not checked.
 * @param t (const JSTyped*)
 * @param i (size_t)
 * @return (u8*)
 */
static inline u8* jt_at(const JSTyped* t, size_t i) {
    return t->buf->data + t->off + (i << t->shift);
}

/**
 * Tell whether the elements are 64-bit integers, read and written as BigInt.
 * @param t (const JSTyped*)
 * @return (bool)
 */
static inline bool jt_is_big(const JSTyped* t) { return t->type == JS_BI64 || t->type == JS_BU64; }

/**
 * Convert as ToUint8Clamp: 0 for NaN and negatives, 255 at most, halves to even.
 * @param d (f64)
 * @return (u8)
 */
static inline u8 jt_clamp(f64 d) { return d >= 255 ? 255 : d > 0 ? (u8)lrint(d) : 0; }

/**
 * Element access that needs neither checks nor allocation; false sends the caller to the generic
 * path.
 * @param t (const JSTyped*)
 * @param i (u32)
 * @param out (JSValue*)
 * @return (bool)
 */
__attribute__((always_inline)) static inline bool jt_get_fast(const JSTyped* t, u32 i,
                                                              JSValue* out) {
    if (UNLIKELY(i >= t->len || t->end > t->buf->len))
        return false;
    const u8* p = t->buf->data + t->off;
    switch (t->type) {
    case JS_I8:
        *out = js_int(((const i8*)p)[i]);
        return true;
    case JS_U8:
    case JS_U8C:
        *out = js_int(p[i]);
        return true;
    case JS_I16:
        *out = js_int(((const i16*)(const void*)p)[i]);
        return true;
    case JS_U16:
        *out = js_int(((const u16*)(const void*)p)[i]);
        return true;
    case JS_I32:
        *out = js_int(((const i32*)(const void*)p)[i]);
        return true;
    case JS_U32: {
        u32 v = ((const u32*)(const void*)p)[i];
        *out  = LIKELY(v <= INT32_MAX) ? js_int((i32)v) : jnum(v);
        return true;
    }
    case JS_F32:
        *out = jnum(((const f32*)(const void*)p)[i]);
        return true;
    case JS_F64:
        *out = jnum(((const f64*)(const void*)p)[i]);
        return true;
    default:
        return false;
    }
}

/**
 * Store a number in range without calling script; false sends the caller to the generic path.
 * @param t (const JSTyped*)
 * @param i (u32)
 * @param v (JSValue)
 * @return (bool)
 */
__attribute__((always_inline)) static inline bool jt_put_fast(const JSTyped* t, u32 i, JSValue v) {
    if (UNLIKELY(i >= t->len || t->end > t->buf->len || !js_is_number(v)))
        return false;
    u8* p = t->buf->data + t->off;
    if (t->type >= JS_F16 || t->type == JS_U8C) {
        f64 d = js_as_number(v);
        switch (t->type) {
        case JS_U8C:
            p[i] = jt_clamp(d);
            return true;
        case JS_F32:
            ((f32*)(void*)p)[i] = (f32)d;
            return true;
        case JS_F64:
            ((f64*)(void*)p)[i] = d;
            return true;
        default:
            return false;
        }
    }
    i32 x = LIKELY(js_is_int(v)) ? js_as_int(v) : jv_f64_to_i32(js_as_double(v));
    switch (t->shift) {
    case 0:
        p[i] = (u8)x;
        return true;
    case 1:
        ((u16*)(void*)p)[i] = (u16)x;
        return true;
    default:
        ((u32*)(void*)p)[i] = (u32)x;
        return true;
    }
}

#define JBUF_MAX ((size_t)1 << 36)
JSBuffer* jbuf_new(JSContext* cx, size_t len, JSValue proto);
JSBuffer* jbuf_take(JSContext* cx, u8* data, size_t len, size_t max, bool resizable);
JSBuffer* jbuf_from_shared(JSContext* cx, SharedMem* m, bool growable);
void jbuf_detach(JSBuffer* b);
bool wasm_buffer_resize(JSContext* cx, JSBuffer* b, size_t n);
void shared_release(SharedMem* m);
int jatomics_wait(JSContext* cx, const u8* at, bool wide, i64 want, f64 ms);
u32 jatomics_notify(const u8* at, f64 count);
extern const u8 jt_shifts[];
extern const char* const jt_names[];
JSValue jt_load(JSContext* cx, int type, const u8* p);
void jt_store(int type, u8* p, JSValue num);
JSValue jt_coerce(JSContext* cx, bool big, JSValue v);
void js_init_buffers(JSContext* cx);

void jatomics_init(JSContext* cx);
bool jatomics_poll(JSRuntime* rt);
void jatomics_forget(JSRuntime* rt);

JSTyped* jt_view(JSContext* cx, int type, JSBuffer* b, size_t off, size_t len, bool track,
                 JSValue proto);
JSTyped* jt_new(JSContext* cx, int type, size_t len);
JSValue jt_length_getter(JSCall* c);
int jt_key(JSContext* cx, PropKey k, u64* i);
#endif
