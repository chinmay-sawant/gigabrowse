#include "builtin.h"
#include "typed.h"
#include "wasm.h"

const u8 jt_shifts[]         = {0, 0, 0, 1, 1, 2, 2, 1, 2, 3, 3, 3, 0};
const char* const jt_names[] = {
    "Int8Array",     "Uint8Array",     "Uint8ClampedArray", "Int16Array",   "Uint16Array",
    "Int32Array",    "Uint32Array",    "Float16Array",      "Float32Array", "Float64Array",
    "BigInt64Array", "BigUint64Array", "DataView"};

/**
 * Convert a value for storing: ToBigInt when `big`, otherwise ToNumber.
 * @param cx (JSContext*)
 * @param big (bool)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jt_coerce(JSContext* cx, bool big, JSValue v) {
    if (big)
        return jv_to_bigint(cx, v);
    if (js_is_number(v))
        return v;
    f64 d;
    return jv_to_num(cx, v, &d) ? jnum(d) : JS_EXCEPTION;
}

#define LOAD(T)                                                                                    \
    ({                                                                                             \
        T x_;                                                                                      \
        memcpy(&x_, p, sizeof x_);                                                                 \
        x_;                                                                                        \
    })

/**
 * Read the element of the given JSArrayType at p, which need not be aligned.
 * @param cx (JSContext*)
 * @param type (int)
 * @param p (const u8*)
 * @return (JSValue)
 */
JSValue jt_load(JSContext* cx, int type, const u8* p) {
    switch (type) {
    case JS_I8:
        return js_int((i8)*p);
    case JS_U8:
    case JS_U8C:
        return js_int(*p);
    case JS_I16:
        return js_int(LOAD(i16));
    case JS_U16:
        return js_int(LOAD(u16));
    case JS_I32:
        return js_int(LOAD(i32));
    case JS_U32:
        return jnum(LOAD(u32));
    case JS_F16:
        return jnum((f64)LOAD(_Float16));
    case JS_F32:
        return jnum(LOAD(f32));
    case JS_F64:
        return jnum(LOAD(f64));
    case JS_BI64:
        return jbig_from_i64(cx, LOAD(i64));
    default:
        return jbig_from_u64(cx, LOAD(u64));
    }
}

#define STORE(T, v)                                                                                \
    do {                                                                                           \
        T x_ = (T)(v);                                                                             \
        memcpy(p, &x_, sizeof x_);                                                                 \
    } while (0)

/**
 * Write v, already converted by jt_coerce(), as an element at p, which need not be aligned.
 * @param type (int)
 * @param p (u8*)
 * @param v (JSValue)
 * @return (void)
 */
void jt_store(int type, u8* p, JSValue v) {
    if (type == JS_BI64 || type == JS_BU64) {
        STORE(u64, jbig_to_u64(as_big(v)));
        return;
    }
    if (type == JS_U8C) {
        *p = jt_clamp(js_as_number(v));
        return;
    }
    if (type >= JS_F16) {
        f64 d = js_as_number(v);
        if (type == JS_F16)
            STORE(_Float16, d);
        else if (type == JS_F32)
            STORE(f32, d);
        else
            STORE(f64, d);
        return;
    }
    u32 x = (u32)(js_is_int(v) ? js_as_int(v) : jv_f64_to_i32(js_as_double(v)));
    if (jt_shifts[type] == 0)
        *p = (u8)x;
    else if (jt_shifts[type] == 1)
        STORE(u16, x);
    else
        STORE(u32, x);
}

/**
 * Allocate n zeroed bytes with malloc's allocator; NULL with a RangeError pending.
 * @param cx (JSContext*)
 * @param n (size_t)
 * @return (u8*)
 */
static u8* bytes_new(JSContext* cx, size_t n) {
    u8* p = n <= JBUF_MAX && gc_fits(cx->rt, n) ? calloc(MAX(n, 1), 1) : NULL;
    if (!p)
        jerr_range(cx, "Array buffer allocation failed");
    return p;
}

/**
 * Create the buffer object around malloc'd data, which it takes over.
 * @param cx (JSContext*)
 * @param shared (bool)
 * @param proto (JSValue)
 * @param data (u8*)
 * @param len (size_t)
 * @param max (size_t)
 * @param resizable (bool)
 * @return (JSBuffer*)
 */
static JSBuffer* buf_obj(JSContext* cx, bool shared, JSValue proto, u8* data, size_t len,
                         size_t max, bool resizable) {
    JSBuffer* b  = (JSBuffer*)jo_new_class(cx, shared ? C_SHARED_ARRAYBUFFER : C_ARRAYBUFFER,
                                           sizeof(JSBuffer), proto);
    b->data      = data;
    b->len       = len;
    b->max       = max;
    b->resizable = resizable;
    gc_external(cx->rt, (ptrdiff_t)len);
    return b;
}

/**
 * Create an ArrayBuffer of len zeroed bytes; NULL with a RangeError pending.
 * @param cx (JSContext*)
 * @param len (size_t)
 * @param proto (JSValue)
 * @return (JSBuffer*)
 */
JSBuffer* jbuf_new(JSContext* cx, size_t len, JSValue proto) {
    u8* p = bytes_new(cx, len);
    return p ? buf_obj(cx, false, proto, p, len, len, false) : NULL;
}

/**
 * Create an ArrayBuffer that takes over malloc'd data.
 * @param cx (JSContext*)
 * @param data (u8*)
 * @param len (size_t)
 * @param max (size_t)
 * @param resizable (bool)
 * @return (JSBuffer*)
 */
JSBuffer* jbuf_take(JSContext* cx, u8* data, size_t len, size_t max, bool resizable) {
    return buf_obj(cx, false, cx->in[I_ArrayBufferPrototype], data, len, max, resizable);
}

/**
 * Create a SharedArrayBuffer over m and add a reference to it.
 * @param cx (JSContext*)
 * @param m (SharedMem*)
 * @param growable (bool)
 * @return (JSBuffer*)
 */
JSBuffer* jbuf_from_shared(JSContext* cx, SharedMem* m, bool growable) {
    JSBuffer* b = buf_obj(cx, true, cx->in[I_SharedArrayBufferPrototype], m->data,
                          atomic_load(&m->len), m->max, growable);
    atomic_fetch_add(&m->refs, 1);
    b->shared = m;
    return b;
}

/**
 * Drop one reference to shared memory and free it with the last one; NULL is allowed.
 * @param m (SharedMem*)
 * @return (void)
 */
void shared_release(SharedMem* m) {
    if (m && atomic_fetch_sub(&m->refs, 1) == 1) {
        if (m->mapped)
            wasm_space_free(m->data, m->mapped);
        else
            free(m->data);
        free(m);
    }
}

/**
 * Mark a buffer as detached; the caller has taken or freed its data.
 * @param b (JSBuffer*)
 * @return (void)
 */
void jbuf_detach(JSBuffer* b) {
    b->data = NULL;
    b->len = b->max = 0;
    b->detached     = true;
}

/**
 * Finalizer of buffer objects: release the shared memory or free the bytes.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @return (void)
 */
static void buf_free_cell(JSRuntime* rt, JSObject* o) {
    JSBuffer* b = (JSBuffer*)o;
    if (b->shared)
        shared_release(b->shared);
    else if (!b->owner)
        free(b->data);
}

/**
 * Tracer of buffer objects: count their bytes towards the external memory of the heap.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void buf_trace(JSTracer* t, JSObject* o) {
    JSBuffer* b = (JSBuffer*)o;
    if (b->owner)
        gc_mark_value(t, b->owner);
    else
        t->rt->ext_bytes += b->len;
}

/**
 * Tracer of typed arrays and DataViews: keep the buffer alive.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void view_trace(JSTracer* t, JSObject* o) { gc_mark_cell(t, ((JSTyped*)o)->buf); }

/**
 * Whether v is an ArrayBuffer or a SharedArrayBuffer.
 * @param v (JSValue)
 * @return (bool)
 */
static bool is_buf(JSValue v) {
    return v_class(v, C_ARRAYBUFFER) || v_class(v, C_SHARED_ARRAYBUFFER);
}

enum { SHARED = 256 };

/**
 * Name of the constructor that a method's magic belongs to.
 * @param magic (int)
 * @return (const char*)
 */
static const char* cls_name(int magic) {
    return magic & SHARED ? "SharedArrayBuffer" : "ArrayBuffer";
}

/**
 * Return the receiver; NULL with a TypeError pending when it has the wrong class.
 * @param c (JSCall*)
 * @param method (const char*)
 * @param prefix (const char*)
 * @return (JSBuffer*)
 */
static JSBuffer* this_buf(JSCall* c, const char* method, const char* prefix) {
    if (v_class(c->this_val, c->magic & SHARED ? C_SHARED_ARRAYBUFFER : C_ARRAYBUFFER))
        return as_buf(c->this_val);
    char nm[80];
    snprintf(nm, sizeof nm, "%s%s.prototype.%s", prefix, cls_name(c->magic), method);
    jb_incompatible(c->cx, nm, c->this_val);
    return NULL;
}

/**
 * Throw the TypeError for using a detached buffer in `what`.
 * @param cx (JSContext*)
 * @param what (const char*)
 * @return (JSValue)
 */
static JSValue err_detached(JSContext* cx, const char* what) {
    return jerr_type(cx, "Cannot perform %s on a detached ArrayBuffer", what);
}

/**
 * Implement ToIndex with the operation's own error message.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param d (f64*)
 * @param msg (const char*)
 * @return (bool)
 */
static bool to_index(JSContext* cx, JSValue v, f64* d, const char* msg) {
    if (js_is_undefined(v)) {
        *d = 0;
        return true;
    }
    if (!jv_to_integer(cx, v, d))
        return false;
    if (*d >= 0 && *d <= 9007199254740991.0)
        return true;
    jerr_range(cx, "%s", msg);
    return false;
}

/**
 * Implement the ArrayBuffer and SharedArrayBuffer constructors; magic is 0 or SHARED.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue buffer_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    bool shared = c->magic & SHARED, resizable = false;
    f64 len, max                               = 0;
    if (!to_index(cx, ARG(0), &len, "Invalid array buffer length"))
        return JS_EXCEPTION;
    if (v_obj(ARG(1))) {
        JSValue m = TRY(jo_get(cx, as_obj(ARG(1)), AK(maxByteLength), ARG(1)));
        resizable = !js_is_undefined(m);
        if (!to_index(cx, m, &max, "Invalid array buffer max length"))
            return JS_EXCEPTION;
        if (resizable && len > max)
            return jerr_range(cx, "Invalid array buffer max length");
    }
    JSValue proto = TRY(jo_create_from_ctor(
        cx, c->new_target, shared ? I_SharedArrayBufferPrototype : I_ArrayBufferPrototype));
    if (!resizable)
        max = len;
    if (max > (f64)JBUF_MAX)
        return jerr_range(cx, "Array buffer allocation failed");
    size_t n = (size_t)len, mx = (size_t)max;
    u8* p = bytes_new(cx, shared ? mx : n);
    if (!p)
        return JS_EXCEPTION;
    JSBuffer* b = buf_obj(cx, shared, proto, p, n, mx, resizable);
    if (shared) {
        b->shared       = xcalloc(1, sizeof(SharedMem));
        b->shared->refs = 1;
        b->shared->len  = n;
        b->shared->max  = mx;
        b->shared->data = p;
    }
    return vcell(b);
}

/**
 * Implement ArrayBuffer.isView.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue is_view(JSCall* c) {
    return js_bool(v_class(ARG(0), C_TYPEDARRAY) || v_class(ARG(0), C_DATAVIEW));
}

enum { B_LENGTH, B_MAX, B_RESIZABLE, B_DETACHED };

/**
 * Implement the accessors of both buffer prototypes; magic is B_* with SHARED.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue buffer_get(JSCall* c) {
    static const char* const names[] = {"byteLength", "maxByteLength", "resizable", "detached"};
    int op                           = c->magic & 255;
    JSBuffer* b =
        this_buf(c, op == B_RESIZABLE && c->magic & SHARED ? "growable" : names[op], "get ");
    if (!b)
        return JS_EXCEPTION;
    switch (op) {
    case B_LENGTH:
        return jv_i64((i64)jbuf_len(b));
    case B_MAX:
        return jv_i64((i64)(b->resizable ? b->max : jbuf_len(b)));
    case B_RESIZABLE:
        return js_bool(b->resizable);
    default:
        return js_bool(b->detached);
    }
}

/**
 * Implement ArrayBuffer.prototype.resize; memory is given back below half the old length.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue resize(JSCall* c) {
    JSContext* cx = c->cx;
    JSBuffer* b   = this_buf(c, "resize", "");
    if (!b)
        return JS_EXCEPTION;
    if (!b->resizable)
        return jb_incompatible(cx, "ArrayBuffer.prototype.resize", c->this_val);
    static const char* const bad = "ArrayBuffer.prototype.resize: Invalid length parameter";
    f64 d;
    if (!to_index(cx, ARG(0), &d, bad))
        return JS_EXCEPTION;
    if (b->detached)
        return err_detached(cx, "ArrayBuffer.prototype.resize");
    if (d > (f64)b->max)
        return jerr_range(cx, "%s", bad);
    size_t n = (size_t)d;
    if (b->owner)
        return wasm_buffer_resize(cx, b, n) ? JS_UNDEFINED : jerr_range(cx, "%s", bad);
    if (n > b->len) {
        u8* p = gc_fits(cx->rt, n - b->len) ? realloc(b->data, MAX(n, 1)) : NULL;
        if (!p)
            return jerr_range(cx, "Array buffer allocation failed");
        memset(p + b->len, 0, n - b->len);
        b->data = p;
        gc_external(cx->rt, (ptrdiff_t)(n - b->len));
    } else if (n < b->len / 2) {
        u8* p = realloc(b->data, MAX(n, 1));
        if (p)
            b->data = p;
    }
    b->len = n;
    return JS_UNDEFINED;
}

/**
 * Implement SharedArrayBuffer.prototype.grow, atomically among agents.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue grow(JSCall* c) {
    JSContext* cx = c->cx;
    JSBuffer* b   = this_buf(c, "grow", "");
    if (!b)
        return JS_EXCEPTION;
    if (!b->resizable)
        return jb_incompatible(cx, "SharedArrayBuffer.prototype.grow", c->this_val);
    static const char* const bad = "SharedArrayBuffer.prototype.grow: Invalid length parameter";
    f64 d;
    if (!to_index(cx, ARG(0), &d, bad))
        return JS_EXCEPTION;
    if (b->owner)
        return d <= (f64)b->max && wasm_buffer_resize(cx, b, (size_t)d) ? JS_UNDEFINED
                                                                        : jerr_range(cx, "%s", bad);
    size_t cur = atomic_load(&b->shared->len);
    do
        if (d > (f64)b->max || d < (f64)cur)
            return jerr_range(cx, "%s", bad);
    while (!atomic_compare_exchange_weak(&b->shared->len, &cur, (size_t)d));
    jbuf_len(b);
    return JS_UNDEFINED;
}

/**
 * Implement ArrayBuffer.prototype.slice and SharedArrayBuffer.prototype.slice.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue slice(JSCall* c) {
    JSContext* cx = c->cx;
    bool shared   = c->magic & SHARED;
    JSBuffer* b   = this_buf(c, "slice", "");
    if (!b)
        return JS_EXCEPTION;
    if (b->detached)
        return err_detached(cx, "ArrayBuffer.prototype.slice");
    i64 len = (i64)jbuf_len(b), first, fin;
    if (!jv_rel_index(cx, ARG(0), len, 0, &first) || !jv_rel_index(cx, ARG(1), len, len, &fin))
        return JS_EXCEPTION;
    i64 n        = MAX(fin - first, 0);
    JSValue ctor = TRY(jo_species_ctor(cx, c->this_val,
                                       cx->in[shared ? I_SharedArrayBuffer : I_ArrayBuffer])),
            a    = jv_i64(n);
    JSValue nv   = TRY(jv_construct(cx, ctor, 1, &a, ctor));
    JSCall nc    = *c;
    nc.this_val  = nv;
    JSBuffer* nb = this_buf(&nc, "slice", "");
    if (!nb)
        return JS_EXCEPTION;
    if (nb->detached)
        return err_detached(cx, "ArrayBuffer.prototype.slice");
    if (nb == b || (shared && nb->shared == b->shared))
        return jerr_type(cx, "ArrayBuffer subclass returned this from species constructor");
    if (jbuf_len(nb) < (size_t)n)
        return jerr_type(cx, "Species constructor returned a too small ArrayBuffer");
    if (b->detached)
        return err_detached(cx, "ArrayBuffer.prototype.slice");
    len = (i64)jbuf_len(b);
    if (first < len)
        memcpy(nb->data, b->data + first, (size_t)MIN(n, len - first));
    return nv;
}

/**
 * Implement ArrayBuffer.prototype.transfer and transferToFixedLength.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue transfer(JSCall* c) {
    JSContext* cx  = c->cx;
    const char* nm = c->magic ? "transferToFixedLength" : "transfer";
    JSBuffer* b    = this_buf(c, nm, "");
    if (!b)
        return JS_EXCEPTION;
    f64 d = (f64)b->len;
    if (!js_is_undefined(ARG(0)) && !to_index(cx, ARG(0), &d, "Invalid array buffer length"))
        return JS_EXCEPTION;
    if (b->detached) {
        char m[64];
        snprintf(m, sizeof m, "ArrayBuffer.prototype.%s", nm);
        return err_detached(cx, m);
    }
    if (b->owner)
        return jerr_type(cx, "ArrayBuffer is not detachable and could not be cloned.");
    bool keep = b->resizable && !c->magic;
    if (keep && d > (f64)b->max)
        return jerr_range(cx, "Invalid array buffer length");
    if (d > (f64)JBUF_MAX || (d > (f64)b->len && !gc_fits(cx->rt, (size_t)d - b->len)))
        return jerr_range(cx, "Array buffer allocation failed");
    size_t n = (size_t)d, old = b->len;
    u8* p = b->data;
    if (n != old) {
        p = realloc(p, MAX(n, 1));
        if (!p)
            return jerr_range(cx, "Array buffer allocation failed");
        if (n > old)
            memset(p + old, 0, n - old);
    }
    size_t max = keep ? b->max : n;
    jbuf_detach(b);
    return vcell(jbuf_take(cx, p, n, max, keep));
}

/**
 * Implement the DataView constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dataview_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    if (!is_buf(ARG(0)))
        return jerr_type(cx, "First argument to DataView constructor must be an ArrayBuffer");
    JSBuffer* b = as_buf(ARG(0));
    f64 off = 0, vl = 0;
    if (!jv_to_integer(cx, ARG(1), &off))
        return JS_EXCEPTION;
    char num[NUM_BUF];
#define NUM(d) (num[num_to_str((d), 10, num)] = 0, num)
    if (off < 0 || off > 9007199254740991.0)
        return jerr_range(cx, "Start offset %s is outside the bounds of the buffer", NUM(off));
    if (b->detached)
        return err_detached(cx, "DataView constructor");
    if (off > (f64)jbuf_len(b))
        return jerr_range(cx, "Start offset %s is outside the bounds of the buffer", NUM(off));
    bool track = js_is_undefined(ARG(2)) && b->resizable;
    f64 blen   = (f64)b->len;
    if (js_is_undefined(ARG(2)))
        vl = blen - off;
    else {
        if (!jv_to_integer(cx, ARG(2), &vl))
            return JS_EXCEPTION;
        if (vl < 0 || vl > 9007199254740991.0 || off + vl > blen)
            return jerr_range(cx, "Invalid DataView length %s", NUM(vl));
    }
    JSValue proto = TRY(jo_create_from_ctor(cx, c->new_target, I_DataViewPrototype));
    if (b->detached)
        return err_detached(cx, "DataView constructor");
    if (off > (f64)jbuf_len(b))
        return jerr_range(cx, "Start offset %s is outside the bounds of the buffer", NUM(off));
    if (!js_is_undefined(ARG(2)) && off + vl > (f64)b->len)
        return jerr_range(cx, "Invalid DataView length %s", NUM(vl));
    return vcell(jt_view(cx, JS_DATAVIEW, b, (size_t)off, (size_t)vl, track, proto));
}

/**
 * Implement the buffer, byteLength and byteOffset accessors of DataView.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dataview_prop(JSCall* c) {
    static const char* const names[] = {"get DataView.prototype.buffer",
                                        "get DataView.prototype.byteLength",
                                        "get DataView.prototype.byteOffset"};
    JSTyped* t                       = (JSTyped*)jb_this(c, C_DATAVIEW, names[c->magic]);
    if (!t)
        return JS_EXCEPTION;
    if (c->magic == 0)
        return vcell(t->buf);
    return jv_i64(jt_oob(t) ? 0 : (i64)(c->magic == 1 ? jt_len(t) : t->off));
}

static const char* const dv_names[] = {"Int8",    "Uint8",   "",         "Int16",
                                       "Uint16",  "Int32",   "Uint32",   "Float16",
                                       "Float32", "Float64", "BigInt64", "BigUint64"};

/**
 * Implement DataView.prototype.getX and setX for all element types.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dataview_access(JSCall* c) {
    JSContext* cx = c->cx;
    int type      = c->magic & 255;
    bool set      = c->magic & 256;
    if (UNLIKELY(!v_class(c->this_val, C_DATAVIEW))) {
        char nm[64];
        snprintf(nm, sizeof nm, "DataView.prototype.%s%s", set ? "set" : "get", dv_names[type]);
        return jb_incompatible(cx, nm, c->this_val);
    }
    JSTyped* t = as_typed(c->this_val);
    f64 at;
    if (LIKELY(js_is_int(ARG(0)) && js_as_int(ARG(0)) >= 0))
        at = js_as_int(ARG(0));
    else if (!to_index(cx, ARG(0), &at, "Offset is outside the bounds of the DataView"))
        return JS_EXCEPTION;
    JSValue v = set ? TRY(jt_coerce(cx, type >= JS_BI64, ARG(1))) : JS_UNDEFINED;
    bool swap = !jv_truthy(ARG(set ? 2 : 1));
    if (UNLIKELY(jt_oob(t))) {
        if (!t->buf->detached)
            return jerr_type(cx, "Invalid DataView: the view is out of bounds of its buffer");
        char nm[64];
        snprintf(nm, sizeof nm, "DataView.prototype.%s%s", set ? "set" : "get", dv_names[type]);
        return err_detached(cx, nm);
    }
    int size = 1 << jt_shifts[type];
    if (at + size > (f64)jt_len(t))
        return jerr_range(cx, "Offset is outside the bounds of the DataView");
    u8 *p = t->buf->data + t->off + (size_t)at, b[8];
    if (set) {
        jt_store(type, b, v);
        for (int i = 0; i < size; i++)
            p[i] = b[swap ? size - 1 - i : i];
        return JS_UNDEFINED;
    }
    for (int i = 0; i < size; i++)
        b[i] = p[swap ? size - 1 - i : i];
    return jt_load(cx, type, b);
}

/**
 * Create an ArrayBuffer with a copy of n bytes, or zeroes when data is NULL.
 * @param cx (JSContext*)
 * @param data (const void*)
 * @param n (size_t)
 * @return (JSValue)
 */
JSValue js_arraybuffer(JSContext* cx, const void* data, size_t n) {
    JSBuffer* b = jbuf_new(cx, n, cx->in[I_ArrayBufferPrototype]);
    if (!b)
        return JS_EXCEPTION;
    if (data && n)
        memcpy(b->data, data, n);
    return vcell(b);
}

/**
 * Borrow the bytes of a buffer or view; false when v is neither or is detached.
 * @param v (JSValue)
 * @param p (u8**)
 * @param n (size_t*)
 * @param type (JSArrayType*)
 * @param view (bool*)
 * @return (bool)
 */
bool js_buffer_bytes(JSValue v, u8** p, size_t* n, JSArrayType* type, bool* view) {
    bool ok        = false;
    u8* d          = NULL;
    size_t len     = 0;
    JSArrayType ty = JS_U8;
    bool vw        = v_class(v, C_TYPEDARRAY) || v_class(v, C_DATAVIEW);
    if (is_buf(v)) {
        JSBuffer* b = as_buf(v);
        ok          = !b->detached;
        len         = jbuf_len(b);
        d           = b->data;
    } else if (vw) {
        JSTyped* t = as_typed(v);
        ty         = (JSArrayType)t->type;
        ok         = !jt_oob(t);
        if (ok) {
            len = jt_len(t) << t->shift;
            d   = t->buf->data + t->off;
        }
    }
    if (p)
        *p = ok ? d : NULL;
    if (n)
        *n = ok ? len : 0;
    if (type)
        *type = ty;
    if (view)
        *view = vw;
    return ok;
}

/**
 * Tell whether the memory of a buffer or view is shared with other threads.
 * @param v (JSValue)
 * @return (bool)
 */
bool js_buffer_shared(JSValue v) {
    if (v_class(v, C_TYPEDARRAY) || v_class(v, C_DATAVIEW))
        return as_typed(v)->buf->shared != NULL;
    return is_buf(v) && as_buf(v)->shared != NULL;
}

/**
 * Detach an ArrayBuffer and free its bytes; false if v is none or already detached.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (bool)
 */
bool js_detach_arraybuffer(JSContext* cx, JSValue v) {
    if (!v_class(v, C_ARRAYBUFFER) || as_buf(v)->detached || as_buf(v)->owner)
        return false;
    free(as_buf(v)->data);
    jbuf_detach(as_buf(v));
    return true;
}

/**
 * Create ArrayBuffer, SharedArrayBuffer and DataView with their prototypes.
 * @param cx (JSContext*)
 * @return (void)
 */
void js_init_buffers(JSContext* cx) {
    static const JSPropDef species[] = {JS_GETTER("@@species", lib_species, 0)};
    JSValue f = jb_class(cx, "ArrayBuffer", buffer_ctor, 1, 0, JB_CTOR_ONLY, I_ArrayBuffer,
                         I_ArrayBufferPrototype, JS_UNDEFINED, JS_UNDEFINED);
    jb_method(cx, f, "isView", is_view, 1, 0);
    JB_PROPS(cx, f, species);
    static const JSPropDef ab[] = {
        JS_GETTER("byteLength", buffer_get, B_LENGTH),
        JS_METHOD("slice", slice, 2, 0),
        JS_GETTER("maxByteLength", buffer_get, B_MAX),
        JS_GETTER("resizable", buffer_get, B_RESIZABLE),
        JS_METHOD("resize", resize, 1, 0),
        JS_METHOD("transfer", transfer, 0, 0),
        JS_METHOD("transferToFixedLength", transfer, 0, 1),
        JS_GETTER("detached", buffer_get, B_DETACHED),
        JS_STRC("@@toStringTag", "ArrayBuffer"),
    };
    JB_PROPS(cx, cx->in[I_ArrayBufferPrototype], ab);
    f = jb_class(cx, "SharedArrayBuffer", buffer_ctor, 1, SHARED, JB_CTOR_ONLY, I_SharedArrayBuffer,
                 I_SharedArrayBufferPrototype, JS_UNDEFINED, JS_UNDEFINED);
    JB_PROPS(cx, f, species);
    static const JSPropDef sab[] = {
        JS_GETTER("byteLength", buffer_get, SHARED | B_LENGTH),
        JS_METHOD("slice", slice, 2, SHARED),
        JS_GETTER("maxByteLength", buffer_get, SHARED | B_MAX),
        JS_GETTER("growable", buffer_get, SHARED | B_RESIZABLE),
        JS_METHOD("grow", grow, 1, SHARED),
        JS_STRC("@@toStringTag", "SharedArrayBuffer"),
    };
    JB_PROPS(cx, cx->in[I_SharedArrayBufferPrototype], sab);
    jb_class(cx, "DataView", dataview_ctor, 1, 0, JB_CTOR_ONLY, I_DataView, I_DataViewPrototype,
             JS_UNDEFINED, JS_UNDEFINED);
    JSValue dp                  = cx->in[I_DataViewPrototype];
    static const JSPropDef dv[] = {
        JS_GETTER("buffer", dataview_prop, 0), JS_GETTER("byteLength", dataview_prop, 1),
        JS_GETTER("byteOffset", dataview_prop, 2), JS_STRC("@@toStringTag", "DataView")};
    JB_PROPS(cx, dp, dv);
    for (int t = 0; t < (int)ARRAY_LEN(dv_names); t++) {
        char nm[16];
        if (!dv_names[t][0])
            continue;
        snprintf(nm, sizeof nm, "get%s", dv_names[t]);
        jb_method(cx, dp, nm, dataview_access, 1, t);
        snprintf(nm, sizeof nm, "set%s", dv_names[t]);
        jb_method(cx, dp, nm, dataview_access, 2, t | 256);
    }
}

/**
 * Fill in the class table before any thread starts, as every runtime reads it.
 * @return (void)
 */
__attribute__((constructor)) static void buffer_classes(void) {
    js_classes[C_DATAVIEW].trace = js_classes[C_TYPEDARRAY].trace = view_trace;
    for (int c = C_ARRAYBUFFER; c <= C_SHARED_ARRAYBUFFER; c++) {
        js_classes[c].trace    = buf_trace;
        js_classes[c].finalize = buf_free_cell;
    }
}
