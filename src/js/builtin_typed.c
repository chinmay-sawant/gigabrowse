#include "builtin.h"
#include "typed.h"

/**
 * Create a typed array or DataView on a buffer; `track` makes it follow the buffer's length.
 * @param cx (JSContext*)
 * @param type (int)
 * @param b (JSBuffer*)
 * @param off (size_t)
 * @param len (size_t)
 * @param track (bool)
 * @param proto (JSValue)
 * @return (JSTyped*)
 */
JSTyped* jt_view(JSContext* cx, int type, JSBuffer* b, size_t off, size_t len, bool track,
                 JSValue proto) {
    JSTyped* t = (JSTyped*)jo_new_class(cx, type == JS_DATAVIEW ? C_DATAVIEW : C_TYPEDARRAY,
                                        sizeof(JSTyped), proto);
    t->buf     = b;
    t->off     = off;
    t->type    = (u8)type;
    t->shift   = jt_shifts[type];
    t->track   = track;
    t->len     = track ? 0 : len;
    t->end     = track ? SIZE_MAX : off + (len << t->shift);
    return t;
}

/**
 * Create a zeroed typed array with its own buffer; NULL with a RangeError pending.
 * @param cx (JSContext*)
 * @param type (int)
 * @param len (size_t)
 * @param proto (JSValue)
 * @return (JSTyped*)
 */
static JSTyped* new_with_proto(JSContext* cx, int type, size_t len, JSValue proto) {
    if (len > JBUF_MAX >> jt_shifts[type]) {
        jerr_range(cx, "Array buffer allocation failed");
        return NULL;
    }
    JSBuffer* b = jbuf_new(cx, len << jt_shifts[type], cx->in[I_ArrayBufferPrototype]);
    return b ? jt_view(cx, type, b, 0, len, false, proto) : NULL;
}

/**
 * Create a zeroed typed array of a type; NULL with a RangeError pending.
 * @param cx (JSContext*)
 * @param type (int)
 * @param len (size_t)
 * @return (JSTyped*)
 */
JSTyped* jt_new(JSContext* cx, int type, size_t len) {
    return new_with_proto(cx, type, len, cx->in[I_Int8ArrayPrototype + type]);
}

/**
 * Read element i, undefined when it is out of bounds.
 * @param cx (JSContext*)
 * @param t (JSTyped*)
 * @param i (u64)
 * @return (JSValue)
 */
static inline JSValue elem(JSContext* cx, JSTyped* t, u64 i) {
    JSValue v;
    if (LIKELY(i < UINT32_MAX && jt_get_fast(t, (u32)i, &v)))
        return v;
    return i < jt_len(t) ? jt_load(cx, t->type, jt_at(t, i)) : JS_UNDEFINED;
}

/**
 * Implement TypedArraySetElement: convert v, then store it if i is still in bounds.
 * @param cx (JSContext*)
 * @param t (JSTyped*)
 * @param i (u64)
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool set_elem(JSContext* cx, JSTyped* t, u64 i, JSValue v) {
    if (LIKELY(i < UINT32_MAX && jt_put_fast(t, (u32)i, v)))
        return true;
    v = jt_coerce(cx, jt_is_big(t), v);
    if (v == JS_EXCEPTION)
        return false;
    if (i < jt_len(t))
        jt_store(t->type, jt_at(t, i), v);
    return true;
}

/**
 * Classify a key: 0 no number, 1 the integer index *i, 2 a number that is never valid.
 * @param cx (JSContext*)
 * @param k (PropKey)
 * @param i (u64*)
 * @return (int)
 */
int jt_key(JSContext* cx, PropKey k, u64* i) {
    if (key_is_index(k)) {
        *i = (u32)k;
        return 1;
    }
    if (vptr(k)->type != T_STRING)
        return 0;
    JSString* s = as_str(k);
    u32 n       = jstr_len(s);
    if (!n || n > 32 || jstr_wide(s))
        return 0;
    const u8* p = jstr_l(s);
    if (!ch_digit(p[0]) && p[0] != '-' && p[0] != 'I' && p[0] != 'N')
        return 0;
    if (n == 2 && p[0] == '-' && p[1] == '0')
        return 2;
    f64 d = jstr_to_number(cx->rt, s);
    char b[NUM_BUF];
    int m = num_to_str(d, 10, b);
    if ((u32)m != n || memcmp(b, p, n))
        return 0;
    if (!(d >= 0 && d <= 9007199254740991.0 && d == trunc(d)))
        return 2;
    *i = (u64)d;
    return 1;
}

#define KEY(k)                                                                                     \
    u64 i    = UINT64_MAX;                                                                         \
    int kind = jt_key(cx, (k), &i);                                                                \
    bool ok  = kind == 1 && i < jt_len((JSTyped*)o)

/**
 * Implement [[GetOwnProperty]] of typed arrays.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (PropDesc*)
 * @return (int)
 */
static int ta_get_own(JSContext* cx, JSObject* o, PropKey k, PropDesc* d) {
    KEY(k);
    if (!kind)
        return jo_ordinary_get_own(cx, o, k, d);
    if (ok)
        *d = PD_DATA(elem(cx, (JSTyped*)o, i), PA_WEC);
    return ok;
}

/**
 * Implement [[HasProperty]] of typed arrays.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (int)
 */
static int ta_has(JSContext* cx, JSObject* o, PropKey k) {
    KEY(k);
    return kind ? ok : jo_ordinary_has(cx, o, k);
}

/**
 * Implement [[DefineOwnProperty]] of typed arrays; -1 with an error pending.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (const PropDesc*)
 * @return (int)
 */
static int ta_define(JSContext* cx, JSObject* o, PropKey k, const PropDesc* d) {
    KEY(k);
    if (!kind)
        return jo_ordinary_define(cx, o, k, d);
    if (!ok || PD_IS_ACC(d))
        return 0;
    if ((d->flags & PD_HAS_C && !(d->flags & PA_C)) ||
        (d->flags & PD_HAS_E && !(d->flags & PA_E)) || (d->flags & PD_HAS_W && !(d->flags & PA_W)))
        return 0;
    if (d->flags & PD_HAS_VALUE && !set_elem(cx, (JSTyped*)o, i, d->value))
        return -1;
    return 1;
}

/**
 * Implement [[Get]] of typed arrays.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param receiver (JSValue)
 * @return (JSValue)
 */
static JSValue ta_get(JSContext* cx, JSObject* o, PropKey k, JSValue receiver) {
    KEY(k);
    if (kind)
        return ok ? elem(cx, (JSTyped*)o, i) : JS_UNDEFINED;
    return jo_ordinary_get(cx, o, k, receiver);
}

/**
 * Implement [[Set]] of typed arrays; -1 with an error pending.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param v (JSValue)
 * @param receiver (JSValue)
 * @return (int)
 */
static int ta_set(JSContext* cx, JSObject* o, PropKey k, JSValue v, JSValue receiver) {
    KEY(k);
    if (kind) {
        if (receiver == vcell(o))
            return set_elem(cx, (JSTyped*)o, i, v) ? 1 : -1;
        if (!ok)
            return 1;
    }
    return jo_ordinary_set(cx, o, k, v, receiver);
}

/**
 * Implement [[Delete]] of typed arrays.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (int)
 */
static int ta_del(JSContext* cx, JSObject* o, PropKey k) {
    KEY(k);
    return kind ? !ok : jo_ordinary_delete(cx, o, k);
}

/**
 * Implement [[OwnPropertyKeys]] of typed arrays; false with a RangeError pending.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param out (JList*)
 * @return (bool)
 */
static bool ta_keys(JSContext* cx, JSObject* o, JList* out) {
    size_t n = jt_len((JSTyped*)o);
    if (n > 1u << 27 || !gc_fits(cx->rt, n * 8)) {
        jerr_range(cx, "Invalid array length");
        return false;
    }
    for (size_t i = 0; i < n; i++)
        jlist_push(cx, out, KEY_INDEX(i));
    return jo_ordinary_own_keys(cx, o, out);
}

/**
 * Implement [[PreventExtensions]], which fails while the length may change.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (int)
 */
static int ta_prevent_ext(JSContext* cx, JSObject* o) {
    JSTyped* t = (JSTyped*)o;
    if (t->track || (t->buf->resizable && !t->buf->shared))
        return 0;
    o->h.flags |= OF_NOEXT;
    return 1;
}

static const ExoticOps ta_ops = {.get_own     = ta_get_own,
                                 .has         = ta_has,
                                 .define      = ta_define,
                                 .get         = ta_get,
                                 .set         = ta_set,
                                 .del         = ta_del,
                                 .own_keys    = ta_keys,
                                 .prevent_ext = ta_prevent_ext};

/**
 * Throw the TypeError for a detached or out-of-bounds buffer.
 * @param cx (JSContext*)
 * @param method (const char*)
 * @return (JSValue)
 */
static JSValue err_oob(JSContext* cx, const char* method) {
    return jerr_type(cx, "Cannot perform %s%s on a detached or out-of-bounds ArrayBuffer",
                     strcmp(method, "Construct") ? "%TypedArray%.prototype." : "", method);
}

/**
 * Implement ValidateTypedArray; NULL with a TypeError pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param method (const char*)
 * @return (JSTyped*)
 */
static JSTyped* valid(JSContext* cx, JSValue v, const char* method) {
    if (!v_class(v, C_TYPEDARRAY)) {
        jerr_type(cx, "this is not a typed array.");
        return NULL;
    }
    if (jt_oob(as_typed(v))) {
        err_oob(cx, method);
        return NULL;
    }
    return as_typed(v);
}

#define THIS_TA(name)                                                                              \
    ({                                                                                             \
        JSTyped* t_ = valid(cx, c->this_val, name);                                                \
        if (!t_)                                                                                   \
            return JS_EXCEPTION;                                                                   \
        t_;                                                                                        \
    })
#define FN_OR_THROW(v)                                                                             \
    do {                                                                                           \
        if (!jv_is_callable(v))                                                                    \
            return jerr_value(cx, JS_TYPE_ERROR, "%s is not a function", (v));                     \
    } while (0)

/**
 * Implement TypedArrayCreateFromCtor; NULL with an error pending.
 * @param cx (JSContext*)
 * @param ctor (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @param method (const char*)
 * @return (JSTyped*)
 */
static JSTyped* create_from(JSContext* cx, JSValue ctor, int argc, const JSValue* argv,
                            const char* method) {
    for (int t = 0; argc == 1 && t < JS_DATAVIEW; t++)
        if (ctor == cx->in[I_Int8Array + t])
            return jt_new(cx, t, (size_t)js_as_number(argv[0]));
    JSValue v  = jv_construct(cx, ctor, argc, argv, ctor);
    JSTyped* t = v == JS_EXCEPTION ? NULL : valid(cx, v, method);
    if (t && argc == 1 && (f64)jt_len(t) < js_as_number(argv[0])) {
        jerr_type(cx, "Derived TypedArray constructor created an array which was too small");
        return NULL;
    }
    return t;
}

/**
 * Throw the TypeError for mixing BigInt and Number elements.
 * @param cx (JSContext*)
 * @return (JSValue)
 */
static JSValue err_mix(JSContext* cx) {
    return jerr_type(cx, "Cannot mix BigInt and other types, use explicit conversions");
}

/**
 * Implement TypedArraySpeciesCreate; NULL with an error pending.
 * @param cx (JSContext*)
 * @param ex (JSTyped*)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @param method (const char*)
 * @return (JSTyped*)
 */
static JSTyped* species_create(JSContext* cx, JSTyped* ex, int argc, const JSValue* argv,
                               const char* method) {
    JSValue ctor = jo_species_ctor(cx, vcell(ex), cx->in[I_Int8Array + ex->type]);
    JSTyped* t   = ctor == JS_EXCEPTION ? NULL : create_from(cx, ctor, argc, argv, method);
    if (t && jt_is_big(t) != jt_is_big(ex)) {
        err_mix(cx);
        return NULL;
    }
    return t;
}

/**
 * Throw the RangeError for an invalid length.
 * @param cx (JSContext*)
 * @param n (f64)
 * @return (JSValue)
 */
static JSValue err_len(JSContext* cx, f64 n) {
    char b[NUM_BUF];
    b[num_to_str(n, 10, b)] = 0;
    return jerr_range(cx, "Invalid typed array length: %s", b);
}

/**
 * Implement ToIndex with the error message of a bad length.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param n (f64*)
 * @return (bool)
 */
static bool to_len(JSContext* cx, JSValue v, f64* n) {
    if (!jv_to_integer(cx, v, n))
        return false;
    if (*n >= 0 && *n <= 9007199254740991.0)
        return true;
    err_len(cx, *n);
    return false;
}

/**
 * Copy n elements between arrays of the same content type.
 * Overlap is fine when the types match.
 * @param cx (JSContext*)
 * @param dt (int)
 * @param d (u8*)
 * @param st (int)
 * @param s (const u8*)
 * @param n (size_t)
 * @return (void)
 */
static void convert(JSContext* cx, int dt, u8* d, int st, const u8* s, size_t n) {
    int ds = 1 << jt_shifts[dt], ss = 1 << jt_shifts[st];
    if (dt == st || (ds == 1 && ss == 1 && dt != JS_U8C) || (ds == ss && dt >= JS_BI64) ||
        (ds == ss && dt < JS_F16 && st < JS_F16 && ds > 1)) {
        memmove(d, s, n * (size_t)ds);
        return;
    }
    for (size_t i = 0; i < n; i++)
        jt_store(dt, d + i * (size_t)ds, jt_load(cx, st, s + i * (size_t)ss));
}

/**
 * Create a typed array from the values of a list.
 * @param cx (JSContext*)
 * @param type (int)
 * @param l (const JList*)
 * @param proto (JSValue)
 * @return (JSValue)
 */
static JSValue from_list(JSContext* cx, int type, const JList* l, JSValue proto) {
    JSTyped* t = new_with_proto(cx, type, l->n, proto);
    if (!t)
        return JS_EXCEPTION;
    for (u32 i = 0; i < l->n; i++)
        if (!set_elem(cx, t, i, l->a->v[i]))
            return JS_EXCEPTION;
    return vcell(t);
}

/**
 * Create a typed array from the elements of an array-like object.
 * @param cx (JSContext*)
 * @param type (int)
 * @param src (JSObject*)
 * @param proto (JSValue)
 * @return (JSValue)
 */
static JSValue from_array_like(JSContext* cx, int type, JSObject* src, JSValue proto) {
    i64 n;
    if (!jv_length(cx, src, &n))
        return JS_EXCEPTION;
    JSTyped* t = new_with_proto(cx, type, (size_t)n, proto);
    if (!t)
        return JS_EXCEPTION;
    for (i64 i = 0; i < n; i++) {
        PropKey k;
        jv_to_key(cx, jv_i64(i), &k);
        if (!set_elem(cx, t, (u64)i, TRY(jo_get(cx, src, k, vcell(src)))))
            return JS_EXCEPTION;
    }
    return vcell(t);
}

/**
 * Implement InitializeTypedArrayFromArrayBuffer.
 * @param cx (JSContext*)
 * @param type (int)
 * @param b (JSBuffer*)
 * @param offset (JSValue)
 * @param length (JSValue)
 * @param proto (JSValue)
 * @return (JSValue)
 */
static JSValue from_buffer(JSContext* cx, int type, JSBuffer* b, JSValue offset, JSValue length,
                           JSValue proto) {
    int size         = 1 << jt_shifts[type];
    const char* name = jt_names[type];
    f64 off = 0, n = 0;
    if (!jv_to_integer(cx, offset, &off))
        return JS_EXCEPTION;
    if (off < 0 || off > 9007199254740991.0)
        return jerr_range(cx, "Start offset is too large:");
    if (fmod(off, size) != 0)
        return jerr_range(cx, "start offset of %s should be a multiple of %d", name, size);
    if (!js_is_undefined(length) && !to_len(cx, length, &n))
        return JS_EXCEPTION;
    if (b->detached)
        return jerr_type(cx, "Cannot perform Construct on a detached ArrayBuffer");
    f64 blen   = (f64)jbuf_len(b);
    bool track = js_is_undefined(length) && b->resizable;
    if (js_is_undefined(length)) {
        if (!track && fmod(blen, size) != 0)
            return jerr_range(cx, "byte length of %s should be a multiple of %d", name, size);
        if (off > blen)
            return jerr_range(cx, "Start offset %lld is outside the bounds of the buffer",
                              (long long)off);
        n = (blen - off) / size;
    } else if (off + n * size > blen)
        return err_len(cx, n);
    return vcell(jt_view(cx, type, b, (size_t)off, (size_t)n, track, proto));
}

/**
 * Implement the constructors of the concrete types; magic is the type.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue typed_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    int type      = c->magic;
    JSValue a     = ARG(0);
    if (!v_obj(a)) {
        f64 n = 0;
        if (!to_len(cx, a, &n))
            return JS_EXCEPTION;
        JSValue proto = TRY(jo_create_from_ctor(cx, c->new_target, I_Int8ArrayPrototype + type));
        JSTyped* t    = new_with_proto(cx, type, (size_t)n, proto);
        return t ? vcell(t) : JS_EXCEPTION;
    }
    JSValue proto = TRY(jo_create_from_ctor(cx, c->new_target, I_Int8ArrayPrototype + type));
    if (v_class(a, C_ARRAYBUFFER) || v_class(a, C_SHARED_ARRAYBUFFER))
        return from_buffer(cx, type, as_buf(a), ARG(1), ARG(2), proto);
    if (v_class(a, C_TYPEDARRAY)) {
        JSTyped* s = as_typed(a);
        if (jt_oob(s))
            return err_oob(cx, "Construct");
        bool mix   = jt_is_big(s) != (type >= JS_BI64);
        size_t n   = jt_len(s);
        JSTyped* t = new_with_proto(cx, type, n, proto);
        if (!t)
            return JS_EXCEPTION;
        if (mix)
            return err_mix(cx);
        convert(cx, type, t->buf->data, s->type, jt_at(s, 0), n);
        return vcell(t);
    }
    JList l = {0};
    if (iter_array_pristine(cx, a))
        return iter_to_list(cx, a, &l) ? from_list(cx, type, &l, proto) : JS_EXCEPTION;
    JSValue m = TRY(jv_get_method(cx, a, cx->rt->atoms[SYM_iterator]));
    if (js_is_undefined(m))
        return from_array_like(cx, type, as_obj(a), proto);
    Iter it;
    JSValue x;
    int r;
    if (!iter_open_method(cx, a, m, &it))
        return JS_EXCEPTION;
    while ((r = iter_step(cx, &it, &x)) > 0)
        jlist_push(cx, &l, x);
    return r < 0 ? JS_EXCEPTION : from_list(cx, type, &l, proto);
}

/**
 * Implement the %TypedArray% constructor, which always throws.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue abstract_ctor(JSCall* c) {
    return jerr_type(c->cx, "Abstract class TypedArray not directly constructable");
}

/**
 * Set element i as a strict assignment does; false with an error pending.
 * @param cx (JSContext*)
 * @param t (JSTyped*)
 * @param i (i64)
 * @param v (JSValue)
 * @return (bool)
 */
static bool put_new(JSContext* cx, JSTyped* t, i64 i, JSValue v) {
    PropKey k;
    return jv_to_key(cx, jv_i64(i), &k) && jv_set(cx, vcell(t), k, v, true) >= 0;
}

/**
 * Implement %TypedArray%.from.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ta_from(JSCall* c) {
    JSContext* cx = c->cx;
    if (!jv_is_ctor(c->this_val))
        return jerr_value(cx, JS_TYPE_ERROR, "%s is not a constructor", c->this_val);
    JSValue map = ARG(1);
    if (!js_is_undefined(map))
        FN_OR_THROW(map);
    JList l       = {0};
    JSObject* src = NULL;
    i64 n;
    if (js_is_nullish(ARG(0))) {
        Iter it;
        iter_open(cx, ARG(0), false, &it);
        return JS_EXCEPTION;
    }
    JSValue m = TRY(jv_get_method(cx, ARG(0), cx->rt->atoms[SYM_iterator]));
    if (!js_is_undefined(m)) {
        Iter it;
        JSValue x;
        int r;
        if (iter_array_pristine(cx, ARG(0))) {
            if (!iter_to_list(cx, ARG(0), &l))
                return JS_EXCEPTION;
        } else {
            if (!iter_open_method(cx, ARG(0), m, &it))
                return JS_EXCEPTION;
            while ((r = iter_step(cx, &it, &x)) > 0)
                jlist_push(cx, &l, x);
            if (r < 0)
                return JS_EXCEPTION;
        }
        n = l.n;
    } else {
        src = as_obj(TRY(js_to_object(cx, ARG(0))));
        if (!jv_length(cx, src, &n))
            return JS_EXCEPTION;
    }
    JSValue a  = jv_i64(n);
    JSTyped* t = create_from(cx, c->this_val, 1, &a, "from");
    if (!t)
        return JS_EXCEPTION;
    for (i64 i = 0; i < n; i++) {
        JSValue v;
        if (src) {
            PropKey k;
            jv_to_key(cx, jv_i64(i), &k);
            v = TRY(jo_get(cx, src, k, vcell(src)));
        } else
            v = l.a->v[i];
        if (!js_is_undefined(map)) {
            JSValue args[2] = {v, jv_i64(i)};
            v               = TRY(jv_call(cx, map, ARG(2), 2, args));
        }
        if (!put_new(cx, t, i, v))
            return JS_EXCEPTION;
    }
    return vcell(t);
}

/**
 * Implement %TypedArray%.of.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ta_of(JSCall* c) {
    JSContext* cx = c->cx;
    if (!jv_is_ctor(c->this_val))
        return jerr_value(cx, JS_TYPE_ERROR, "%s is not a constructor", c->this_val);
    JSValue a  = js_int(c->argc);
    JSTyped* t = create_from(cx, c->this_val, 1, &a, "of");
    if (!t)
        return JS_EXCEPTION;
    for (int i = 0; i < c->argc; i++)
        if (!put_new(cx, t, i, c->argv[i]))
            return JS_EXCEPTION;
    return vcell(t);
}

/**
 * Implement the length getter of typed arrays.
 * @param c (JSCall*)
 * @return (JSValue)
 */
JSValue jt_length_getter(JSCall* c) {
    if (!v_class(c->this_val, C_TYPEDARRAY))
        return jb_incompatible(c->cx, "get TypedArray.prototype.length", c->this_val);
    return jv_i64((i64)jt_len(as_typed(c->this_val)));
}

/**
 * Implement the getters buffer, byteLength and byteOffset (magic 0, 1 and 2).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ta_prop(JSCall* c) {
    static const char* const names[] = {"get TypedArray.prototype.buffer",
                                        "get TypedArray.prototype.byteLength",
                                        "get TypedArray.prototype.byteOffset"};
    JSTyped* t                       = (JSTyped*)jb_this(c, C_TYPEDARRAY, names[c->magic]);
    if (!t)
        return JS_EXCEPTION;
    if (c->magic == 0)
        return vcell(t->buf);
    return jv_i64((i64)(c->magic == 1 ? jt_len(t) << t->shift : jt_oob(t) ? 0 : t->off));
}

/**
 * Implement the @@toStringTag getter: the name of the type or undefined.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ta_tag(JSCall* c) {
    JSContext* cx = c->cx;
    return v_class(c->this_val, C_TYPEDARRAY) ? CSTR(jt_names[as_typed(c->this_val)->type])
                                              : JS_UNDEFINED;
}

/**
 * Implement %TypedArray%.prototype.at.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue at(JSCall* c) {
    JSContext* cx = c->cx;
    JSTyped* t    = THIS_TA("at");
    f64 n         = (f64)jt_len(t), i;
    if (!jv_to_integer(cx, ARG(0), &i))
        return JS_EXCEPTION;
    if (i < 0)
        i += n;
    return i < 0 || i >= n ? JS_UNDEFINED : elem(cx, t, (u64)i);
}

/**
 * Implement %TypedArray%.prototype.copyWithin.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue copy_within(JSCall* c) {
    JSContext* cx = c->cx;
    JSTyped* t    = THIS_TA("copyWithin");
    i64 n         = (i64)jt_len(t), to, from, fin;
    if (!jv_rel_index(cx, ARG(0), n, 0, &to) || !jv_rel_index(cx, ARG(1), n, 0, &from) ||
        !jv_rel_index(cx, ARG(2), n, n, &fin))
        return JS_EXCEPTION;
    i64 count = MIN(fin - from, n - to);
    if (count <= 0)
        return c->this_val;
    if (jt_oob(t))
        return err_oob(cx, "copyWithin");
    n     = (i64)jt_len(t);
    count = MIN(count, MIN(n - from, n - to));
    if (count > 0)
        memmove(jt_at(t, (size_t)to), jt_at(t, (size_t)from), (size_t)count << t->shift);
    return c->this_val;
}

/**
 * Implement %TypedArray%.prototype.fill.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue fill(JSCall* c) {
    JSContext* cx = c->cx;
    JSTyped* t    = THIS_TA("fill");
    i64 n         = (i64)jt_len(t), a, b;
    JSValue v     = TRY(jt_coerce(cx, jt_is_big(t), ARG(0)));
    if (!jv_rel_index(cx, ARG(1), n, 0, &a) || !jv_rel_index(cx, ARG(2), n, n, &b))
        return JS_EXCEPTION;
    if (jt_oob(t))
        return err_oob(cx, "fill");
    b = MIN(b, (i64)jt_len(t));
    if (a >= b)
        return c->this_val;
    u8* p       = jt_at(t, (size_t)a);
    size_t size = (size_t)1 << t->shift, total = (size_t)(b - a) << t->shift;
    jt_store(t->type, p, v);
    if (size == 1)
        memset(p, *p, total);
    else
        for (size_t done = size; done < total; done *= 2)
            memcpy(p + done, p, MIN(done, total - done));
    return c->this_val;
}

/**
 * Reverse n elements of 1 << shift bytes in place.
 * @param shift (int)
 * @param p (u8*)
 * @param n (size_t)
 * @return (void)
 */
static void reverse_bytes(int shift, u8* p, size_t n) {
#define REV(T)                                                                                     \
    do {                                                                                           \
        T* q = (T*)(void*)p;                                                                       \
        for (size_t i = 0, j = n; i + 1 < j; i++) {                                                \
            j--;                                                                                   \
            T x  = q[i];                                                                           \
            q[i] = q[j];                                                                           \
            q[j] = x;                                                                              \
        }                                                                                          \
    } while (0)
    switch (shift) {
    case 0:
        REV(u8);
        break;
    case 1:
        REV(u16);
        break;
    case 2:
        REV(u32);
        break;
    default:
        REV(u64);
    }
}

/**
 * Implement reverse, and toReversed for magic 1.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue reverse(JSCall* c) {
    JSContext* cx = c->cx;
    JSTyped* t    = THIS_TA(c->magic ? "toReversed" : "reverse");
    size_t n      = jt_len(t);
    if (c->magic) {
        JSTyped* r = jt_new(cx, t->type, n);
        if (!r)
            return JS_EXCEPTION;
        memcpy(r->buf->data, jt_at(t, 0), n << t->shift);
        t = r;
    }
    reverse_bytes(t->shift, jt_at(t, 0), n);
    return vcell(t);
}

/**
 * Implement %TypedArray%.prototype.set.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue set(JSCall* c) {
    JSContext* cx = c->cx;
    JSTyped* t    = (JSTyped*)jb_this(c, C_TYPEDARRAY, "%TypedArray%.prototype.set");
    if (!t)
        return JS_EXCEPTION;
    f64 off;
    if (!jv_to_integer(cx, ARG(1), &off))
        return JS_EXCEPTION;
    if (off < 0)
        return jerr_range(cx, "offset is out of bounds");
    if (jt_oob(t))
        return err_oob(cx, "set");
    f64 room = (f64)jt_len(t) - off;
    if (v_class(ARG(0), C_TYPEDARRAY)) {
        JSTyped* s = as_typed(ARG(0));
        if (jt_oob(s))
            return err_oob(cx, "set");
        size_t n = jt_len(s);
        if (jt_is_big(s) != jt_is_big(t))
            return err_mix(cx);
        if ((f64)n > room)
            return jerr_range(cx, "offset is out of bounds");
        if (!n)
            return JS_UNDEFINED;
        u8 *d = jt_at(t, (size_t)off), *p = jt_at(s, 0), *copy = NULL;
        size_t sb = n << s->shift, db = n << t->shift;
        if (s->type != t->type && p < d + db && d < p + sb) {
            copy = xmalloc(sb);
            memcpy(copy, p, sb);
            p = copy;
        }
        convert(cx, t->type, d, s->type, p, n);
        free(copy);
        return JS_UNDEFINED;
    }
    JSObject* src = as_obj(TRY(js_to_object(cx, ARG(0))));
    i64 n;
    if (!jv_length(cx, src, &n))
        return JS_EXCEPTION;
    if ((f64)n > room)
        return jerr_range(cx, "offset is out of bounds");
    for (i64 i = 0; i < n; i++) {
        PropKey k;
        jv_to_key(cx, jv_i64(i), &k);
        if (!set_elem(cx, t, (u64)off + (u64)i, TRY(jo_get(cx, src, k, vcell(src)))))
            return JS_EXCEPTION;
    }
    return JS_UNDEFINED;
}

/**
 * Implement %TypedArray%.prototype.slice.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue slice(JSCall* c) {
    JSContext* cx = c->cx;
    JSTyped* t    = THIS_TA("slice");
    i64 n         = (i64)jt_len(t), a, b;
    if (!jv_rel_index(cx, ARG(0), n, 0, &a) || !jv_rel_index(cx, ARG(1), n, n, &b))
        return JS_EXCEPTION;
    i64 count   = MAX(b - a, 0);
    JSValue arg = jv_i64(count);
    JSTyped* r  = species_create(cx, t, 1, &arg, "slice");
    if (!r)
        return JS_EXCEPTION;
    if (!count)
        return vcell(r);
    if (jt_oob(t))
        return err_oob(cx, "slice");
    count = MIN(MIN(b, (i64)jt_len(t)) - a, (i64)jt_len(r));
    if (count <= 0)
        return vcell(r);
    u8 *d = jt_at(r, 0), *s = jt_at(t, (size_t)a);
    if (r->type != t->type) {
        for (i64 i = 0; i < count; i++)
            jt_store(r->type, jt_at(r, (size_t)i), jt_load(cx, t->type, jt_at(t, (size_t)(a + i))));
        return vcell(r);
    }
    size_t bytes = (size_t)count << t->shift;
    if (d <= s || d >= s + bytes)
        memmove(d, s, bytes);
    else
        for (size_t i = 0; i < bytes; i++)
            d[i] = s[i];
    return vcell(r);
}

/**
 * Implement %TypedArray%.prototype.subarray.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue subarray(JSCall* c) {
    JSContext* cx = c->cx;
    JSTyped* t    = (JSTyped*)jb_this(c, C_TYPEDARRAY, "%TypedArray%.prototype.subarray");
    if (!t)
        return JS_EXCEPTION;
    i64 n = (i64)jt_len(t), a, b;
    if (!jv_rel_index(cx, ARG(0), n, 0, &a))
        return JS_EXCEPTION;
    bool follow = t->track && js_is_undefined(ARG(1));
    if (!jv_rel_index(cx, ARG(1), n, n, &b))
        return JS_EXCEPTION;
    JSValue args[3] = {vcell(t->buf), jv_i64((i64)t->off + (a << t->shift)), jv_i64(MAX(b - a, 0))};
    JSTyped* r      = species_create(cx, t, follow ? 2 : 3, args, "subarray");
    return r ? vcell(r) : JS_EXCEPTION;
}

/**
 * Implement %TypedArray%.prototype.with.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue with(JSCall* c) {
    JSContext* cx = c->cx;
    JSTyped* t    = THIS_TA("with");
    size_t n      = jt_len(t);
    f64 i;
    if (!jv_to_integer(cx, ARG(0), &i))
        return JS_EXCEPTION;
    if (i < 0)
        i += (f64)n;
    JSValue v = TRY(jt_coerce(cx, jt_is_big(t), ARG(1)));
    if (i < 0 || i >= (f64)jt_len(t))
        return jerr_range(cx, "Invalid typed array index");
    JSTyped* r = jt_new(cx, t->type, n);
    if (!r)
        return JS_EXCEPTION;
    size_t cur = MIN(n, jt_len(t));
    memcpy(r->buf->data, jt_at(t, 0), cur << t->shift);
    if (cur < n && t->type >= JS_F16)
        for (size_t k = cur; k < n; k++) {
            if (jt_is_big(t))
                return jt_coerce(cx, true, JS_UNDEFINED);
            jt_store(t->type, jt_at(r, k), jnum(NAN));
        }
    if (i < (f64)n)
        jt_store(t->type, jt_at(r, (size_t)i), v);
    return vcell(r);
}

/**
 * Implement keys, values and entries (magic 0, 1 and 2).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue iterate(JSCall* c) {
    static const char* const names[] = {"keys", "values", "entries"};
    JSContext* cx                    = c->cx;
    return valid(cx, c->this_val, names[c->magic]) ? iter_array(cx, c->this_val, c->magic)
                                                   : JS_EXCEPTION;
}

#define SCAN(T, v)                                                                                 \
    do {                                                                                           \
        const T* q = (const T*)(const void*)jt_at(t, 0);                                           \
        T x        = (T)(v);                                                                       \
        if (back) {                                                                                \
            for (i64 i = from; i >= 0; i--)                                                        \
                if (q[i] == x)                                                                     \
                    return i;                                                                      \
        } else                                                                                     \
            for (i64 i = from; i < n; i++)                                                         \
                if (q[i] == x)                                                                     \
                    return i;                                                                      \
        return -1;                                                                                 \
    } while (0)

/**
 * Find a value from index `from` in either direction; n is the current length. -1 if absent.
 * @param t (JSTyped*)
 * @param v (JSValue)
 * @param from (i64)
 * @param n (i64)
 * @param back (bool)
 * @return (i64)
 */
static i64 find_num(JSTyped* t, JSValue v, i64 from, i64 n, bool back) {
    if (from >= n)
        from = back ? n - 1 : n;
    if (jt_is_big(t)) {
        if (!v_is(v, T_BIGINT))
            return -1;
        JSBigInt* b = as_big(v);
        u64 u       = jbig_to_u64(b);
        if (b->n > 2 || (t->type == JS_BU64 ? b->neg : b->neg ? (i64)u >= 0 : (i64)u < 0))
            return -1;
        SCAN(u64, u);
    }
    if (!js_is_number(v))
        return -1;
    f64 d = js_as_number(v);
    if (d != d)
        return -1;
    switch (t->type) {
    case JS_F16:
        if ((f64)(_Float16)d != d)
            return -1;
        SCAN(_Float16, d);
    case JS_F32:
        if ((f64)(f32)d != d)
            return -1;
        SCAN(f32, d);
    case JS_F64:
        SCAN(f64, d);
    default:
        break;
    }
    if (d != trunc(d) || d < -2147483648.0 || d > 4294967295.0)
        return -1;
    i64 k = (i64)d;
#define INT(T)                                                                                     \
    do {                                                                                           \
        if ((i64)(T)k != k)                                                                        \
            return -1;                                                                             \
        SCAN(T, k);                                                                                \
    } while (0)
    switch (t->type) {
    case JS_I8:
        INT(i8);
    case JS_U8:
    case JS_U8C:
        INT(u8);
    case JS_I16:
        INT(i16);
    case JS_U16:
        INT(u16);
    case JS_I32:
        INT(i32);
    default:
        INT(u32);
    }
}

enum { S_INDEXOF, S_LASTINDEXOF, S_INCLUDES };

/**
 * Implement indexOf, lastIndexOf and includes; magic is S_*.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue search(JSCall* c) {
    static const char* const names[] = {"indexOf", "lastIndexOf", "includes"};
    JSContext* cx                    = c->cx;
    int op                           = c->magic;
    JSTyped* t                       = THIS_TA(names[op]);
    i64 n                            = (i64)jt_len(t), from;
    JSValue miss                     = op == S_INCLUDES ? JS_FALSE : js_int(-1);
    if (!n)
        return miss;
    if (op == S_LASTINDEXOF) {
        f64 d = (f64)n - 1;
        if (c->argc > 1 && !jv_to_integer(cx, ARG(1), &d))
            return JS_EXCEPTION;
        if (d < 0)
            d += (f64)n;
        if (d < 0)
            return miss;
        from = (i64)MIN(d, (f64)n - 1);
    } else if (!jv_rel_index(cx, ARG(1), n, 0, &from))
        return JS_EXCEPTION;
    i64 cur = MIN(n, (i64)jt_len(t));
    if (op == S_INCLUDES) {
        if (js_is_undefined(ARG(0)))
            return js_bool(MAX(from, cur) < n);
        if (js_is_double(ARG(0)) && isnan(js_as_double(ARG(0))) && t->type >= JS_F16 &&
            !jt_is_big(t)) {
            for (i64 i = from; i < cur; i++)
                if (isnan(js_as_number(jt_load(cx, t->type, jt_at(t, (size_t)i)))))
                    return JS_TRUE;
            return JS_FALSE;
        }
    }
    i64 r = cur ? find_num(t, ARG(0), from, cur, op == S_LASTINDEXOF) : -1;
    return op == S_INCLUDES ? js_bool(r >= 0) : jv_i64(r);
}

/**
 * Implement join, and toLocaleString for magic 1.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue join(JSCall* c) {
    JSContext* cx = c->cx;
    JSTyped* t    = THIS_TA(c->magic ? "toLocaleString" : "join");
    size_t n      = jt_len(t);
    JSValue sep   = AK(comma);
    if (!c->magic && !js_is_undefined(ARG(0)))
        sep = TRY(jv_to_str(cx, ARG(0)));
    StrBuild b = {0};
    char num[NUM_BUF];
    for (size_t i = 0; i < n && !b.overflow; i++) {
        if (i)
            sb_put_str(cx->rt, &b, as_str(sep));
        JSValue v = elem(cx, t, i);
        if (js_is_undefined(v)) {
            if (!c->magic && i >= jt_len(t) && !jstr_len(as_str(sep)))
                break;
            continue;
        }
        if (c->magic) {
            v = jv_invoke(cx, v, AK(toLocaleString), c->argc > 2 ? 2 : c->argc, c->argv);
            if (v != JS_EXCEPTION)
                v = jv_to_str(cx, v);
        } else if (js_is_number(v)) {
            sb_putn(&b, num, (size_t)num_to_str(js_as_number(v), 10, num));
            continue;
        } else
            v = jv_to_str(cx, v);
        if (v == JS_EXCEPTION) {
            sb_free(&b);
            return v;
        }
        sb_put_str(cx->rt, &b, as_str(v));
    }
    return sb_done(cx, &b);
}

enum {
    CB_EVERY,
    CB_SOME,
    CB_FOREACH,
    CB_FIND,
    CB_FINDINDEX,
    CB_FINDLAST,
    CB_FINDLASTINDEX,
    CB_MAP,
    CB_FILTER
};

/**
 * Create the result of filter from the elements that were kept.
 * @param cx (JSContext*)
 * @param t (JSTyped*)
 * @param kept (const JList*)
 * @return (JSValue)
 */
static JSValue filter_result(JSContext* cx, JSTyped* t, const JList* kept) {
    JSValue n    = jv_i64(kept->n);
    JSTyped* out = species_create(cx, t, 1, &n, "filter");
    if (!out)
        return JS_EXCEPTION;
    for (u32 i = 0; i < kept->n; i++)
        if (!put_new(cx, out, i, kept->a->v[i]))
            return JS_EXCEPTION;
    return vcell(out);
}

/**
 * Implement the methods that call a function for each element; magic is CB_*.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue callback(JSCall* c) {
    static const char* const names[] = {"every",         "some",      "forEach",
                                        "find",          "findIndex", "findLast",
                                        "findLastIndex", "map",       "filter"};
    JSContext* cx                    = c->cx;
    int op                           = c->magic;
    JSTyped *t = THIS_TA(names[op]), *out = NULL;
    JSValue f = ARG(0);
    FN_OR_THROW(f);
    i64 n      = (i64)jt_len(t);
    bool back  = op == CB_FINDLAST || op == CB_FINDLASTINDEX;
    JList kept = {0};
    if (op == CB_MAP) {
        JSValue a = jv_i64(n);
        if (!(out = species_create(cx, t, 1, &a, "map")))
            return JS_EXCEPTION;
    }
    JSCallback cb;
    callback_begin(&cb, cx, f, ARG(1), 3);
    for (i64 k = 0; k < n; k++) {
        i64 i      = back ? n - 1 - k : k;
        JSValue v  = elem(cx, t, (u64)i);
        cb.args[0] = v;
        cb.args[1] = jv_i64(i);
        cb.args[2] = c->this_val;
        JSValue r  = TRY(callback_run(&cb));
        if (op == CB_MAP) {
            if (!put_new(cx, out, i, r))
                return JS_EXCEPTION;
            continue;
        }
        if (op == CB_FOREACH || jv_truthy(r) == (op == CB_EVERY))
            continue;
        switch (op) {
        case CB_EVERY:
            return JS_FALSE;
        case CB_SOME:
            return JS_TRUE;
        case CB_FIND:
        case CB_FINDLAST:
            return v;
        case CB_FILTER:
            jlist_push(cx, &kept, v);
            break;
        default:
            return jv_i64(i);
        }
    }
    switch (op) {
    case CB_EVERY:
        return JS_TRUE;
    case CB_SOME:
        return JS_FALSE;
    case CB_FINDINDEX:
    case CB_FINDLASTINDEX:
        return js_int(-1);
    case CB_MAP:
        return vcell(out);
    case CB_FILTER:
        return filter_result(cx, t, &kept);
    default:
        return JS_UNDEFINED;
    }
}

/**
 * Implement reduce, and reduceRight for magic 1.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue reduce(JSCall* c) {
    JSContext* cx = c->cx;
    JSTyped* t    = THIS_TA(c->magic ? "reduceRight" : "reduce");
    FN_OR_THROW(ARG(0));
    i64 n = (i64)jt_len(t), k = 0;
    if (!n && c->argc < 2)
        return jerr_type(cx, "Reduce of empty array with no initial value");
    JSValue acc = c->argc > 1 ? c->argv[1] : elem(cx, t, c->magic ? (u64)(n - 1) : (k = 1, 0));
    if (c->argc < 2)
        k = 1;
    JSCallback cb;
    callback_begin(&cb, cx, ARG(0), JS_UNDEFINED, 4);
    for (; k < n; k++) {
        i64 i      = c->magic ? n - 1 - k : k;
        JSValue v  = elem(cx, t, (u64)i);
        cb.args[0] = acc;
        cb.args[1] = v;
        cb.args[2] = jv_i64(i);
        cb.args[3] = c->this_val;
        acc        = TRY(callback_run(&cb));
    }
    return acc;
}

#define KEYS(T, bits, is_float, is_signed, back)                                                   \
    do {                                                                                           \
        T* q      = p;                                                                             \
        const T s = (T)((T)1 << (bits - 1));                                                       \
        for (size_t i = 0; i < n; i++) {                                                           \
            T x = q[i];                                                                            \
            if (!(is_float))                                                                       \
                q[i] = is_signed ? (T)(x ^ s) : x;                                                 \
            else if (back)                                                                         \
                q[i] = x & s ? (T)(x ^ s) : (T)~x;                                                 \
            else                                                                                   \
                q[i] = (T)(x & (T)~s) > inf ? (T) ~(T)0 : x & s ? (T)~x : (T)(x | s);              \
        }                                                                                          \
    } while (0)

/**
 * Map elements to unsigned integers that sort in the right order, or `back` again.
 * @param type (int)
 * @param p (void*)
 * @param n (size_t)
 * @param back (bool)
 * @return (void)
 */
static void sort_keys(int type, void* p, size_t n, bool back) {
    bool sg = type == JS_I8 || type == JS_I16 || type == JS_I32 || type == JS_BI64,
         fl = type >= JS_F16 && type <= JS_F64;
    if (!sg && !fl)
        return;
    u64 inf = type == JS_F16 ? 0x7C00 : type == JS_F32 ? 0x7F800000 : 0x7FF0000000000000ull;
    switch (jt_shifts[type]) {
    case 0:
        KEYS(u8, 8, fl, sg, back);
        break;
    case 1:
        KEYS(u16, 16, fl, sg, back);
        break;
    case 2:
        KEYS(u32, 32, fl, sg, back);
        break;
    default:
        KEYS(u64, 64, fl, sg, back);
    }
}

#define INSERTION(T)                                                                               \
    do {                                                                                           \
        T* q = p;                                                                                  \
        for (size_t i = 1; i < n; i++) {                                                           \
            T x      = q[i];                                                                       \
            size_t j = i;                                                                          \
            while (j && q[j - 1] > x) {                                                            \
                q[j] = q[j - 1];                                                                   \
                j--;                                                                               \
            }                                                                                      \
            q[j] = x;                                                                              \
        }                                                                                          \
    } while (0)
#define COUNTING(T, B)                                                                             \
    do {                                                                                           \
        T* q        = p;                                                                           \
        size_t *cnt = xcalloc((size_t)1 << B, sizeof(size_t)), w = 0;                              \
        for (size_t i = 0; i < n; i++)                                                             \
            cnt[q[i]]++;                                                                           \
        for (size_t v = 0; v < (size_t)1 << B; v++)                                                \
            for (size_t k = cnt[v]; k; k--)                                                        \
                q[w++] = (T)v;                                                                     \
        free(cnt);                                                                                 \
    } while (0)
#define RADIX(T)                                                                                   \
    do {                                                                                           \
        T *a = p, *tmp = xmalloc(n * sizeof(T)), *b = tmp;                                         \
        size_t (*cnt)[256] = xcalloc(sizeof(T), sizeof *cnt);                                      \
        for (size_t i = 0; i < n; i++)                                                             \
            for (size_t d = 0; d < sizeof(T); d++)                                                 \
                cnt[d][a[i] >> (d * 8) & 255]++;                                                   \
        for (size_t d = 0; d < sizeof(T); d++) {                                                   \
            size_t sum = 0;                                                                        \
            if (cnt[d][a[0] >> (d * 8) & 255] == n)                                                \
                continue;                                                                          \
            for (int v = 0; v < 256; v++) {                                                        \
                size_t k  = cnt[d][v];                                                             \
                cnt[d][v] = sum;                                                                   \
                sum += k;                                                                          \
            }                                                                                      \
            for (size_t i = 0; i < n; i++)                                                         \
                b[cnt[d][a[i] >> (d * 8) & 255]++] = a[i];                                         \
            T* x = a;                                                                              \
            a    = b;                                                                              \
            b    = x;                                                                              \
        }                                                                                          \
        if (a != p)                                                                                \
            memcpy(p, a, n * sizeof(T));                                                           \
        free(tmp);                                                                                 \
        free(cnt);                                                                                 \
    } while (0)

/**
 * Sort unsigned integers of 1 << shift bytes with a method that suits their number.
 * @param shift (int)
 * @param p (void*)
 * @param n (size_t)
 * @return (void)
 */
static void sort_uint(int shift, void* p, size_t n) {
    bool small = n < 64;
    switch (shift) {
    case 0:
        if (small)
            INSERTION(u8);
        else
            COUNTING(u8, 8);
        break;
    case 1:
        if (n < 200)
            INSERTION(u16);
        else
            COUNTING(u16, 16);
        break;
    case 2:
        if (small)
            INSERTION(u32);
        else
            RADIX(u32);
        break;
    default:
        if (small)
            INSERTION(u64);
        else
            RADIX(u64);
    }
}

/**
 * Sort n elements in ascending numeric order without a comparison function.
 * @param t (JSTyped*)
 * @param at (u8*)
 * @param n (size_t)
 * @return (void)
 */
static void sort_plain(JSTyped* t, u8* at, size_t n) {
    if (n < 2)
        return;

    size_t bytes = n << t->shift;
    u8* p        = t->buf->shared ? xmalloc(bytes) : at;
    if (p != at)
        memcpy(p, at, bytes);
    sort_keys(t->type, p, n, false);
    sort_uint(t->shift, p, n);
    sort_keys(t->type, p, n, true);
    if (p != at) {
        memcpy(at, p, bytes);
        free(p);
    }
}

/**
 * Sort values stably with a comparison function; false with an error pending.
 * @param cx (JSContext*)
 * @param cmp (JSValue)
 * @param a (JSValue*)
 * @param tmp (JSValue*)
 * @param n (size_t)
 * @return (bool)
 */
static bool merge_sort(JSContext* cx, JSValue cmp, JSValue* a, JSValue* tmp, size_t n) {
    if (n < 2)
        return true;
    size_t h = n / 2, i = 0, j = h, k = 0;
    if (!merge_sort(cx, cmp, a, tmp, h) || !merge_sort(cx, cmp, a + h, tmp, n - h))
        return false;
    while (i < h && j < n) {
        JSValue args[2] = {a[i], a[j]}, r = jv_call(cx, cmp, JS_UNDEFINED, 2, args);
        f64 d;
        if (r == JS_EXCEPTION || !jv_to_num(cx, r, &d))
            return false;
        tmp[k++] = d > 0 ? a[j++] : a[i++];
    }
    while (i < h)
        tmp[k++] = a[i++];
    memcpy(a, tmp, k * 8);
    return true;
}

/**
 * Implement sort, and toSorted for magic 1.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue sort(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue cmp   = ARG(0);
    if (!js_is_undefined(cmp) && !jv_is_callable(cmp))
        return jerr_value(cx, JS_TYPE_ERROR,
                          "The comparison function must be either a function or undefined: %s",
                          cmp);
    JSTyped* t = THIS_TA(c->magic ? "toSorted" : "sort");
    size_t n   = jt_len(t);
    if (c->magic) {
        JSTyped* r = jt_new(cx, t->type, n);
        if (!r)
            return JS_EXCEPTION;
        memcpy(r->buf->data, jt_at(t, 0), n << t->shift);
        t = r;
    }
    if (js_is_undefined(cmp)) {
        sort_plain(t, jt_at(t, 0), n);
        return vcell(t);
    }
    if (n > 1u << 28 || !gc_fits(cx->rt, n * 16))
        return jerr_range(cx, "Array buffer allocation failed");
    ValArray *a = valarray_new(cx->rt, (u32)n), *tmp = valarray_new(cx->rt, (u32)n);
    for (size_t i = 0; i < n; i++)
        a->v[i] = elem(cx, t, i);
    if (!merge_sort(cx, cmp, a->v, tmp->v, n))
        return JS_EXCEPTION;
    size_t cur = MIN(n, jt_len(t));
    for (size_t i = 0; i < cur; i++)
        jt_store(t->type, jt_at(t, i), a->v[i]);
    return vcell(t);
}

enum { LAST_LOOSE, LAST_STRICT, LAST_STOP };

/**
 * Read a property of an options object; undefined when there are no options.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param name (const char*)
 * @return (JSValue)
 */
static JSValue option(JSContext* cx, JSValue opts, const char* name) {
    return js_is_undefined(opts) ? JS_UNDEFINED
                                 : jo_get(cx, as_obj(opts), atom_c(cx->rt, name), opts);
}

/**
 * Read an option that must be one of the words; -1 with an error pending.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param name (const char*)
 * @param words (const char* const*)
 * @param n (int)
 * @return (int)
 */
static int option_word(JSContext* cx, JSValue opts, const char* name, const char* const* words,
                       int n) {
    JSValue v = option(cx, opts, name);
    if (v == JS_EXCEPTION)
        return -1;
    if (js_is_undefined(v))
        return 0;
    if (v_str(v))
        for (int i = 0; i < n; i++)
            if (key_eq_c(jstr_to_key(cx->rt, as_str(v)), words[i]))
                return i;
    if (v_str(v))
        jerr_type(cx, "invalid option " STR_FMT, STR_ARG(js_str_atomic(cx, v)));
    else
        jerr_value(cx, JS_TYPE_ERROR, "invalid option %s", v);
    return -1;
}

static const char *const alphabets[] = {"base64", "base64url"}, *const last_modes[] = {
                                                                    "loose", "strict",
                                                                    "stop-before-partial"};
#define CHECK_OPTS(v)                                                                              \
    do {                                                                                           \
        if (!js_is_undefined(v) && !v_obj(v))                                                      \
            return jerr_value(cx, JS_TYPE_ERROR, "Options must be an object: %s", (v));            \
    } while (0)

typedef struct Decoded {
    u8* p;
    size_t n, read;
    const char* err;
} Decoded;

/**
 * Index of the first character from i on that is not ASCII whitespace.
 * @param s (JSString*)
 * @param i (u32)
 * @return (u32)
 */
static u32 skip_ws(JSString* s, u32 i) {
    u32 n = jstr_len(s);
    while (i < n && ch_ws((int)jstr_at(s, i)))
        i++;
    return i;
}

/**
 * Value of a base64 digit of the chosen alphabet, or -1.
 * @param ch (u32)
 * @param url (bool)
 * @return (int)
 */
static int base64_digit(u32 ch, bool url) {
    return ch >= 'A' && ch <= 'Z'    ? (int)ch - 'A'
           : ch >= 'a' && ch <= 'z'  ? (int)ch - 'a' + 26
           : ch >= '0' && ch <= '9'  ? (int)ch - '0' + 52
           : ch == (url ? '-' : '+') ? 62
           : ch == (url ? '_' : '/') ? 63
                                     : -1;
}

static const char base64_char[] = "Found a character that cannot be part of a valid base64 string.";
static const char base64_single[] =
    "The base64 input terminates with a single character, excluding padding (=).";
static const char base64_partial[] = "Invalid base64: the last chunk is incomplete.";

/**
 * Finish decoding a chunk of 2 or 3 digits at the end of an input of n units.
 * @param d (Decoded*)
 * @param acc (u32)
 * @param have (int)
 * @param n (u32)
 * @return (void)
 */
static void put_last_chunk(Decoded* d, u32 acc, int have, u32 n) {
    d->p[d->n++] = (u8)(acc >> (have == 2 ? 4 : 10));
    if (have == 3)
        d->p[d->n++] = (u8)(acc >> 2);
    d->read = n;
}

/**
 * Handle the end of the input after `have` digits of a chunk that has no padding.
 * @param d (Decoded*)
 * @param acc (u32)
 * @param have (int)
 * @param last (int)
 * @param n (u32)
 * @return (void)
 */
static void base64_end(Decoded* d, u32 acc, int have, int last, u32 n) {
    if (!have)
        d->read = n;
    else if (last == LAST_STOP)
        return;
    else if (have == 1)
        d->err = base64_single;
    else if (last == LAST_STRICT)
        d->err = base64_partial;
    else
        put_last_chunk(d, acc, have, n);
}

/**
 * Handle padding whose first "=" is right before index i, after `have` digits of a chunk.
 * @param s (JSString*)
 * @param i (u32)
 * @param d (Decoded*)
 * @param acc (u32)
 * @param have (int)
 * @param last (int)
 * @return (void)
 */
static void base64_padding(JSString* s, u32 i, Decoded* d, u32 acc, int have, int last) {
    u32 n = jstr_len(s);
    if (have < 2) {
        d->err = base64_single;
        return;
    }
    i = skip_ws(s, i);
    if (have == 2) {
        if (i == n) {
            if (last != LAST_STOP)
                d->err = base64_partial;
            return;
        }
        if (jstr_at(s, i) == '=')
            i = skip_ws(s, i + 1);
    }
    if (i < n)
        d->err = base64_char;
    else if (last == LAST_STRICT && acc & (have == 2 ? 15 : 3))
        d->err = "The base64 input terminates with non-zero padding bits.";
    else
        put_last_chunk(d, acc, have, n);
}

/**
 * Implement FromBase64: decode at most max bytes into d.
 * d->p holds max bytes, or 3/4 of the input when that is less.
 * @param s (JSString*)
 * @param url (bool)
 * @param last (int)
 * @param max (size_t)
 * @param d (Decoded*)
 * @return (void)
 */
static void from_base64(JSString* s, bool url, int last, size_t max, Decoded* d) {
    u32 n = jstr_len(s), i = 0, acc = 0;
    int have = 0;
    while (d->n < max) {
        i = skip_ws(s, i);
        if (i == n) {
            base64_end(d, acc, have, last, n);
            return;
        }
        u32 ch = jstr_at(s, i++);
        if (ch == '=') {
            base64_padding(s, i, d, acc, have, last);
            return;
        }
        int v = base64_digit(ch, url);
        if (v < 0) {
            d->err = base64_char;
            return;
        }
        size_t left = max - d->n;
        if ((left == 1 && have == 2) || (left == 2 && have == 3))
            return;
        acc = acc << 6 | (u32)v;
        if (++have < 4)
            continue;
        d->p[d->n++] = (u8)(acc >> 16);
        d->p[d->n++] = (u8)(acc >> 8);
        d->p[d->n++] = (u8)acc;
        acc          = 0;
        have         = 0;
        d->read      = i;
    }
}

/**
 * Implement FromHex: decode at most max bytes into d; sets d->err on bad input.
 * @param s (JSString*)
 * @param max (size_t)
 * @param d (Decoded*)
 * @return (void)
 */
static void from_hex(JSString* s, size_t max, Decoded* d) {
    static const char* const bad = "Input string must contain hex characters in even length";
    u32 n                        = jstr_len(s);
    if (n & 1) {
        d->err = bad;
        return;
    }
    for (u32 i = 0; i < n && d->n < max; i += 2) {
        u32 a = jstr_at(s, i), b = jstr_at(s, i + 1);
        int x = a < 128 ? ch_hex((int)a) : -1, y = b < 128 ? ch_hex((int)b) : -1;
        if (x < 0 || y < 0) {
            d->err = bad;
            return;
        }
        d->p[d->n++] = (u8)(x << 4 | y);
        d->read      = i + 2;
    }
}

/**
 * Return `this` when it is a Uint8Array; NULL with a TypeError pending.
 * @param c (JSCall*)
 * @param method (const char*)
 * @return (JSTyped*)
 */
static JSTyped* this_u8(JSCall* c, const char* method) {
    if (v_class(c->this_val, C_TYPEDARRAY) && as_typed(c->this_val)->type == JS_U8)
        return as_typed(c->this_val);
    jb_incompatible(c->cx, method, c->this_val);
    return NULL;
}

/**
 * Implement fromBase64, fromHex, setFromBase64 and setFromHex; magic: 1 hex, 2 into this.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue decode(JSCall* c) {
    static const char* const names[] = {"", "", "Uint8Array.prototype.setFromBase64",
                                        "Uint8Array.prototype.setFromHex"};
    JSContext* cx                    = c->cx;
    bool hex = c->magic & 1, into = c->magic & 2;
    JSTyped* t = into ? this_u8(c, names[c->magic]) : NULL;
    if (into && !t)
        return JS_EXCEPTION;
    if (!v_str(ARG(0)))
        return jerr_type(cx, "input argument must be a string");
    int url = 0, last = 0;
    if (!hex) {
        CHECK_OPTS(ARG(1));
        if ((url = option_word(cx, ARG(1), "alphabet", alphabets, 2)) < 0 ||
            (last = option_word(cx, ARG(1), "lastChunkHandling", last_modes, 3)) < 0)
            return JS_EXCEPTION;
    }
    if (into && jt_oob(t))
        return jerr_type(cx, "Cannot perform %s on a detached or out-of-bounds ArrayBuffer",
                         names[c->magic]);
    JSString* s  = jstr_flat(cx->rt, as_str(ARG(0)));
    size_t bound = hex ? jstr_len(s) / 2 : (size_t)jstr_len(s) / 4 * 3 + 3,
           max   = into ? jt_len(t) : SIZE_MAX;
    Decoded d    = {.p = xmalloc(bound + 1)};
    if (hex)
        from_hex(s, max, &d);
    else
        from_base64(s, url, last, max, &d);
    if (into)
        memcpy(jt_at(t, 0), d.p, d.n);
    if (d.err) {
        free(d.p);
        return js_throw_error(cx, JS_SYNTAX_ERROR, "%s", d.err);
    }
    JSValue r = JS_EXCEPTION;
    if (into) {
        JSObject* o = jo_new_plain(cx, 2);
        jo_add(cx, o, atom_c(cx->rt, "read"), jv_i64((i64)d.read), PA_WEC);
        jo_add(cx, o, atom_c(cx->rt, "written"), jv_i64((i64)d.n), PA_WEC);
        r = vcell(o);
    } else {
        t = jt_new(cx, JS_U8, d.n);
        if (t) {
            memcpy(t->buf->data, d.p, d.n);
            r = vcell(t);
        }
    }
    free(d.p);
    return r;
}

/**
 * Implement toBase64, and toHex for magic 1.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue encode(JSCall* c) {
    JSContext* cx  = c->cx;
    const char* nm = c->magic ? "Uint8Array.prototype.toHex" : "Uint8Array.prototype.toBase64";
    JSTyped* t     = this_u8(c, nm);
    if (!t)
        return JS_EXCEPTION;
    int url  = 0;
    bool pad = true;
    if (!c->magic) {
        CHECK_OPTS(ARG(0));
        if ((url = option_word(cx, ARG(0), "alphabet", alphabets, 2)) < 0)
            return JS_EXCEPTION;
        pad = !jv_truthy(TRY(option(cx, ARG(0), "omitPadding")));
    }
    if (jt_oob(t))
        return jerr_type(cx, "Cannot perform %s on a detached or out-of-bounds ArrayBuffer", nm);
    size_t n = jt_len(t), len = c->magic ? n * 2 : pad ? (n + 2) / 3 * 4 : (n * 4 + 2) / 3;
    if (len > JSTR_MAX)
        return jerr_range(cx, "Invalid string length");
    JSString* s = jstr_alloc(cx->rt, (u32)len, false);
    const u8* p = jt_at(t, 0);
    u8* o       = s->l;
    if (c->magic) {
        for (size_t i = 0; i < n; i++) {
            *o++ = (u8) "0123456789abcdef"[p[i] >> 4];
            *o++ = (u8) "0123456789abcdef"[p[i] & 15];
        }
        return vcell(s);
    }
    const char* abc = url ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
                          : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (; n >= 3; n -= 3, p += 3) {
        u32 w = (u32)p[0] << 16 | (u32)p[1] << 8 | p[2];
        *o++  = (u8)abc[w >> 18];
        *o++  = (u8)abc[w >> 12 & 63];
        *o++  = (u8)abc[w >> 6 & 63];
        *o++  = (u8)abc[w & 63];
    }
    if (n) {
        u32 w = (u32)p[0] << 16 | (n == 2 ? (u32)p[1] << 8 : 0);
        *o++  = (u8)abc[w >> 18];
        *o++  = (u8)abc[w >> 12 & 63];
        if (n == 2)
            *o++ = (u8)abc[w >> 6 & 63];
        else if (pad)
            *o++ = '=';
        if (pad)
            *o++ = '=';
    }
    return vcell(s);
}

/**
 * Create a typed array or DataView, on a new buffer when `buffer` is undefined.
 * @param cx (JSContext*)
 * @param type (JSArrayType)
 * @param buffer (JSValue)
 * @param off (size_t)
 * @param len (size_t)
 * @return (JSValue)
 */
JSValue js_typed_array(JSContext* cx, JSArrayType type, JSValue buffer, size_t off, size_t len) {
    if (!v_class(buffer, C_ARRAYBUFFER) && !v_class(buffer, C_SHARED_ARRAYBUFFER)) {
        if (!js_is_undefined(buffer))
            return jerr_type(cx, "First argument must be an ArrayBuffer");
        if (type == JS_DATAVIEW)
            buffer = js_arraybuffer(cx, NULL, len);
        else {
            JSTyped* t = jt_new(cx, type, len);
            return t ? vcell(t) : JS_EXCEPTION;
        }
        if (buffer == JS_EXCEPTION)
            return buffer;
    }
    JSBuffer* b = as_buf(buffer);
    int sh      = jt_shifts[type];
    if (b->detached)
        return jerr_type(cx, "Cannot perform Construct on a detached ArrayBuffer");
    if (off > jbuf_len(b) || off & (((size_t)1 << sh) - 1) || len > (b->len - off) >> sh)
        return jerr_range(cx, "Invalid typed array length: %zu", len);
    return vcell(jt_view(cx, type, b, off, len, false,
                         type == JS_DATAVIEW ? cx->in[I_DataViewPrototype]
                                             : cx->in[I_Int8ArrayPrototype + type]));
}

/**
 * Get the length for an array iterator; false with a TypeError when out of bounds.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param n (i64*)
 * @return (bool)
 */
static bool iter_length(JSContext* cx, JSObject* o, i64* n) {
    JSTyped* t = (JSTyped*)o;
    if (jt_oob(t)) {
        jerr_type(cx, "Cannot perform %%ArrayIteratorPrototype%%.next on a detached ArrayBuffer");
        return false;
    }
    *n = (i64)jt_len(t);
    return true;
}

/**
 * Create %TypedArray% and all concrete typed array classes.
 * @param cx (JSContext*)
 * @return (void)
 */
void js_init_typed(JSContext* cx) {
    js_init_buffers(cx);
    jatomics_init(cx);
    cx->typedarray_length = iter_length;
    JSValue p             = vcell(jo_new(cx, cx->in[I_ObjectPrototype]));
    JSValue f = js_constructor(cx, S("TypedArray"), abstract_ctor, 0, 0, p, JS_UNDEFINED);
    cx->in[I_TypedArray]          = f;
    cx->in[I_TypedArrayPrototype] = p;
    static const JSPropDef st[]   = {JS_METHOD("of", ta_of, 0, 0), JS_METHOD("from", ta_from, 1, 0),
                                     JS_GETTER("@@species", lib_species, 0)};
    JB_PROPS(cx, f, st);
#define CB(n, op) JS_METHOD(n, callback, 1, op)
    static const JSPropDef pd[] = {
        JS_GETTER("buffer", ta_prop, 0),
        JS_GETTER("byteLength", ta_prop, 1),
        JS_GETTER("byteOffset", ta_prop, 2),
        JS_GETTER("length", jt_length_getter, 0),
        JS_METHOD("entries", iterate, 0, 2),
        JS_METHOD("keys", iterate, 0, 0),
        JS_METHOD("values", iterate, 0, 1),
        JS_METHOD("at", at, 1, 0),
        JS_METHOD("copyWithin", copy_within, 2, 0),
        CB("every", CB_EVERY),
        JS_METHOD("fill", fill, 1, 0),
        CB("filter", CB_FILTER),
        CB("find", CB_FIND),
        CB("findIndex", CB_FINDINDEX),
        CB("findLast", CB_FINDLAST),
        CB("findLastIndex", CB_FINDLASTINDEX),
        CB("forEach", CB_FOREACH),
        JS_METHOD("includes", search, 1, S_INCLUDES),
        JS_METHOD("indexOf", search, 1, S_INDEXOF),
        JS_METHOD("join", join, 1, 0),
        JS_METHOD("lastIndexOf", search, 1, S_LASTINDEXOF),
        CB("map", CB_MAP),
        JS_METHOD("reverse", reverse, 0, 0),
        JS_METHOD("reduce", reduce, 1, 0),
        JS_METHOD("reduceRight", reduce, 1, 1),
        JS_METHOD("set", set, 1, 0),
        JS_METHOD("slice", slice, 2, 0),
        CB("some", CB_SOME),
        JS_METHOD("sort", sort, 1, 0),
        JS_METHOD("subarray", subarray, 2, 0),
        JS_METHOD("toReversed", reverse, 0, 1),
        JS_METHOD("toSorted", sort, 1, 1),
        JS_METHOD("with", with, 2, 0),
        JS_METHOD("toLocaleString", join, 0, 1),
        JS_GETTER("@@toStringTag", ta_tag, 0),
    };
    JB_PROPS(cx, p, pd);
    jo_define(cx, as_obj(p), cx->rt->atoms[SYM_iterator],
              &PD_DATA(jo_get(cx, as_obj(p), AK(values), p), PA_WC));
    jo_define(cx, as_obj(p), AK(toString), &PD_DATA(cx->in[I_ArrayProto_toString], PA_WC));
    for (int t = 0; t < JS_DATAVIEW; t++) {
        JSValue tp = vcell(jo_new(cx, p)),
                tf = jb_class(cx, jt_names[t], typed_ctor, 3, t, JB_CTOR_ONLY,
                              (Intrinsic)(I_Int8Array + t), (Intrinsic)(I_Int8ArrayPrototype + t),
                              tp, f);

        const JSPropDef size[] = {JS_NUMC("BYTES_PER_ELEMENT", 1 << jt_shifts[t])};
        JB_PROPS(cx, tf, size);
        JB_PROPS(cx, tp, size);
    }
    static const JSPropDef us[] = {JS_METHOD("fromBase64", decode, 1, 0),
                                   JS_METHOD("fromHex", decode, 1, 1)};
    static const JSPropDef up[] = {
        JS_METHOD("setFromBase64", decode, 1, 2), JS_METHOD("setFromHex", decode, 1, 3),
        JS_METHOD("toBase64", encode, 0, 0), JS_METHOD("toHex", encode, 0, 1)};
    JB_PROPS(cx, cx->in[I_Uint8Array], us);
    JB_PROPS(cx, cx->in[I_Uint8ArrayPrototype], up);
}

/**
 * Fill in the class table before any thread starts, as every runtime reads it.
 * @return (void)
 */
__attribute__((constructor)) static void typed_class(void) {
    js_classes[C_TYPEDARRAY].ops = &ta_ops;
}
