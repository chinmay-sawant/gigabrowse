#include "internal.h"

static int own_index(JSObject* o, u32 i, JSValue* v, u32* attrs);

/**
 * Allocate an object of a class struct; inl slots lie inline at inline_off, 0 for none.
 * @param cx (JSContext*)
 * @param c (ObjClass)
 * @param size (size_t)
 * @param shape (Shape*)
 * @param inl (u32)
 * @param inline_off (size_t)
 * @return (JSObject*)
 */
JSObject* jo_alloc(JSContext* cx, ObjClass c, size_t size, Shape* shape, u32 inl,
                   size_t inline_off) {
    JSObject* o = gc_alloc(cx->rt, size, T_OBJECT);
    o->h.cls    = (u8)c;
    o->shape    = shape;
    if (UNLIKELY(js_classes[c].finalize))
        gc_finalized(o);
    if (inl) {
        o->h.flags      = OF_INLINE;
        o->h.inline_cap = (u8)inl;
        o->slots        = (JSValue*)((char*)o + inline_off);
    }
    return o;
}

/**
 * Create an object of a built-in class, with its exotic hooks if the class has any.
 * @param cx (JSContext*)
 * @param c (ObjClass)
 * @param size (size_t)
 * @param proto (JSValue)
 * @return (JSObject*)
 */
JSObject* jo_new_class(JSContext* cx, ObjClass c, size_t size, JSValue proto) {
    JSObject* o = jo_alloc(
        cx, c, size,
        jshape_root_x(cx->rt, proto, c == C_TYPEDARRAY ? 2 : js_classes[c].ops || c == C_ARRAY), 0,
        0);
    if (js_classes[c].ops)
        o->h.flags |= OF_EXOTIC;
    return o;
}

/**
 * Create an ordinary object with room for inl properties, at most 32.
 * @param cx (JSContext*)
 * @param inl (u32)
 * @return (JSObject*)
 */
JSObject* jo_new_plain(JSContext* cx, u32 inl) {
    if (inl > 32)
        inl = 32;
    return jo_alloc(cx, C_OBJECT, sizeof(JSObject) + inl * 8, cx->sh_object, inl, sizeof(JSObject));
}

/**
 * Create an ordinary object with the given prototype, an object or null.
 * @param cx (JSContext*)
 * @param proto (JSValue)
 * @return (JSObject*)
 */
JSObject* jo_new(JSContext* cx, JSValue proto) {
    if (proto == cx->in[I_ObjectPrototype])
        return jo_new_plain(cx, 4);
    return jo_alloc(cx, C_OBJECT, sizeof(JSObject) + 32, jshape_root(cx->rt, proto), 4,
                    sizeof(JSObject));
}

/**
 * Create an empty array with room for cap elements.
 * @param cx (JSContext*)
 * @param cap (u32)
 * @return (JSObject*)
 */
JSObject* jo_new_array(JSContext* cx, u32 cap) {
    JSObject* o = jo_alloc(cx, C_ARRAY, sizeof(JSObject), cx->sh_array, 0, 0);
    if (cap) {
        ValArray* a = valarray_new(cx->rt, cap);
        o->elems    = a->v;
    }
    return o;
}

/**
 * Create an array with the values of a list.
 * @param cx (JSContext*)
 * @param l (const JList*)
 * @return (JSValue)
 */
JSValue jo_array_from_list(JSContext* cx, const JList* l) {
    JSObject* o = jo_new_array(cx, l->n);
    if (l->n)
        memcpy(o->elems, l->a->v, (size_t)l->n * 8);
    o->nelems = o->len = l->n;
    return vcell(o);
}

/**
 * Return how many named property values fit without growing.
 * @param o (const JSObject*)
 * @return (u32)
 */
static inline u32 slots_cap(const JSObject* o) {
    return o->h.flags & OF_INLINE ? o->h.inline_cap : o->slots ? VALARRAY_OF(o->slots)->h.aux : 0;
}

/**
 * Make room for n named property values; o->slots may move.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param n (u32)
 * @return (void)
 */
void jo_reserve_slots(JSContext* cx, JSObject* o, u32 n) {
    u32 cap = slots_cap(o);
    if (n <= cap)
        return;
    u32 nc      = MAX(n, cap < 8 ? cap * 2 + 2 : cap + cap / 2);
    ValArray* a = valarray_new(cx->rt, nc);
    if (cap)
        memcpy(a->v, o->slots, (size_t)MIN(cap, o->shape->n) * 8);
    o->slots = a->v;
    o->h.flags &= (u8)~OF_INLINE;
}

/**
 * Make room for n dense elements; o->elems may move. Always returns true.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param n (u32)
 * @return (bool)
 */
bool jo_elems_reserve(JSContext* cx, JSObject* o, u32 n) {
    u32 cap = elems_cap(o);
    if (n <= cap)
        return true;
    u32 nc = MAX(n, cap < 8 ? cap * 2 + 4 : cap + cap / 2);
    if (!gc_fits(cx->rt, (size_t)nc * 8)) {
        cx->rt->out_of_memory = true;
        cx->rt->budget        = 0;
    }
    ValArray* a = valarray_grow(cx->rt, o->elems ? VALARRAY_OF(o->elems) : NULL, nc);
    o->elems    = a->v;
    return true;
}

/**
 * Append to a dense array that the engine owns, without any checks.
 * @param cx (JSContext*)
 * @param a (JSObject*)
 * @param v (JSValue)
 * @return (void)
 */
void jo_array_push(JSContext* cx, JSObject* a, JSValue v) {
    if (UNLIKELY(a->nelems == elems_cap(a)))
        jo_elems_reserve(cx, a, a->nelems + 1);
    a->elems[a->nelems++] = v;
    if (a->len < a->nelems)
        a->len = a->nelems;
}

#define SP_FREE 0xFFFFFFFFu
#define SP_DELETED 0xFFu

/**
 * Hash an element index for the sparse table.
 * @param i (u32)
 * @return (u32)
 */
static u32 sp_hash(u32 i) { return i * 0x9E3779B1u >> 7; }

/**
 * Return the sparse entry of an index, or NULL.
 * @param s (Sparse*)
 * @param idx (u32)
 * @return (SparseEnt*)
 */
static SparseEnt* sp_find(Sparse* s, u32 idx) {
    if (!s->cap)
        return NULL;
    for (u32 b = sp_hash(idx) & (s->cap - 1); s->e[b].idx != SP_FREE; b = (b + 1) & (s->cap - 1))
        if (s->e[b].idx == idx && s->e[b].attrs != SP_DELETED)
            return &s->e[b];
    return NULL;
}

/**
 * Insert an index that is absent, growing the table and dropping deleted entries when needed.
 * @param rt (JSRuntime*)
 * @param s (Sparse*)
 * @param idx (u32)
 * @param v (JSValue)
 * @param attrs (u32)
 * @return (void)
 */
static void sp_put(JSRuntime* rt, Sparse* s, u32 idx, JSValue v, u32 attrs) {
    if ((s->used + 1) * 4 > s->cap * 3) {
        u32 oc = s->cap, nc = 16;
        SparseEnt* old = s->e;
        while (nc < (s->live + 1) * 2)
            nc *= 2;
        SparseEnt* ne = xmalloc((size_t)nc * sizeof(SparseEnt));
        for (u32 i = 0; i < nc; i++)
            ne[i] = (SparseEnt){SP_FREE, 0, 0};
        gc_external(rt, (ptrdiff_t)(nc * sizeof(SparseEnt)));
        s->e    = ne;
        s->cap  = nc;
        s->used = s->live = 0;
        for (u32 i = 0; i < oc; i++)
            if (old[i].idx != SP_FREE && old[i].attrs != SP_DELETED)
                sp_put(rt, s, old[i].idx, old[i].v, old[i].attrs);
        free(old);
    }
    u32 b = sp_hash(idx) & (s->cap - 1);
    while (s->e[b].idx != SP_FREE)
        b = (b + 1) & (s->cap - 1);
    s->e[b] = (SparseEnt){idx, attrs, v};
    s->used++;
    s->live++;
}

/**
 * Return the attributes shared by all dense elements of the object.
 * @param o (const JSObject*)
 * @return (u32)
 */
static u32 dense_attrs(const JSObject* o) {
    return o->h.flags2 & OF2_ELEMS_FROZEN   ? PA_E
           : o->h.flags2 & OF2_ELEMS_SEALED ? PA_E | PA_W
                                            : PA_WEC;
}

/**
 * Move the elements to a hash table, where each has attributes of its own.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (void)
 */
void jo_to_sparse(JSContext* cx, JSObject* o) {
    if (o->h.flags & OF_SPARSE)
        return;
    Sparse* s = gc_alloc(cx->rt, sizeof(Sparse), T_SPARSE);
    for (u32 i = 0; i < o->nelems; i++)
        if (o->elems[i])
            sp_put(cx->rt, s, i, o->elems[i], dense_attrs(o));
    o->elems  = (JSValue*)(void*)s;
    o->nelems = 0;
    o->h.flags |= OF_SPARSE;
    o->h.flags2 &= (u16) ~(OF2_ELEMS_FROZEN | OF2_ELEMS_SEALED);
    jshape_mutated(cx->rt, o);
}

/**
 * Order unsigned integers, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_u32(const void* a, const void* b) {
    u32 x = *(const u32*)a, y = *(const u32*)b;
    return x < y ? -1 : x > y;
}

/**
 * Return the indices of a sparse table in ascending order, malloc'd.
 * @param s (Sparse*)
 * @param n (u32*)
 * @return (u32*)
 */
static u32* sp_sorted(Sparse* s, u32* n) {
    u32 *r = xmalloc((size_t)(s->live + 1) * 4), k = 0;
    for (u32 i = 0; i < s->cap; i++)
        if (s->e[i].idx != SP_FREE && s->e[i].attrs != SP_DELETED)
            r[k++] = s->e[i].idx;
    qsort(r, k, 4, cmp_u32);
    *n = k;
    return r;
}

/**
 * Read an own element: 1 with value (or Accessor) and attributes, 0 when absent.
 * @param o (JSObject*)
 * @param i (u32)
 * @param v (JSValue*)
 * @param attrs (u32*)
 * @return (int)
 */
static int own_index(JSObject* o, u32 i, JSValue* v, u32* attrs) {
    if (!(o->h.flags & OF_SPARSE)) {
        if (i >= o->nelems || !o->elems[i])
            return 0;
        *v     = o->elems[i];
        *attrs = dense_attrs(o);
        return 1;
    }
    SparseEnt* e = sp_find(obj_sparse(o), i);
    if (!e)
        return 0;
    *v     = e->v;
    *attrs = e->attrs;
    return 1;
}

/**
 * Samples the dense storage, so that x[2^k] or x[1000 * i] does not allocate far more than it
 * stores.
 * @param o (const JSObject*)
 * @return (bool)
 */
static bool mostly_holes(const JSObject* o) {
    u32 used = 0;
    for (u32 k = 0; k < 64; k++)
        used += o->elems[(u64)o->nelems * k / 64] != 0;
    return used < 8;
}

/**
 * Add an absent element, choosing between dense and sparse storage; updates array length.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param i (u32)
 * @param v (JSValue)
 * @param attrs (u32)
 * @return (void)
 */
static void add_index(JSContext* cx, JSObject* o, u32 i, JSValue v, u32 attrs) {
    if (!(o->h.flags & OF_SPARSE)) {
        bool near = i <= o->nelems ||
                    ((i <= o->nelems + 1024 || i / 2 <= o->nelems) &&
                     (o->nelems < 4096 || !mostly_holes(o))) ||
                    (o->h.cls == C_ARRAY && i < o->len && o->len <= 1u << 20);
        if (attrs == PA_WEC && near) {
            jo_elems_reserve(cx, o, i + 1);
            o->elems[i] = v;
            if (i >= o->nelems)
                o->nelems = i + 1;
        } else
            jo_to_sparse(cx, o);
    }
    if (o->h.flags & OF_SPARSE)
        sp_put(cx->rt, obj_sparse(o), i, v, attrs);
    if (o->h.cls == C_ARRAY && i >= o->len)
        o->len = i + 1;
    if (o->h.flags & OF_ISPROTO)
        jshape_new_epoch(cx->rt);
}

/**
 * Overwrite an existing element and its attributes.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param i (u32)
 * @param v (JSValue)
 * @param attrs (u32)
 * @return (void)
 */
static void set_index_at(JSContext* cx, JSObject* o, u32 i, JSValue v, u32 attrs) {
    if (!(o->h.flags & OF_SPARSE)) {
        if (attrs == dense_attrs(o)) {
            o->elems[i] = v;
            return;
        }
        jo_to_sparse(cx, o);
    }
    SparseEnt* e = sp_find(obj_sparse(o), i);
    e->v         = v;
    e->attrs     = attrs;
}

/**
 * Add an absent property without any checks; v is an Accessor cell when attrs has PA_ACC.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param v (JSValue)
 * @param attrs (u32)
 * @return (void)
 */
void jo_add(JSContext* cx, JSObject* o, PropKey k, JSValue v, u32 attrs) {
    if (key_is_index(k)) {
        add_index(cx, o, (u32)k, v, attrs);
        return;
    }
    JSRuntime* rt = cx->rt;
    if (UNLIKELY(o->shape->n >= 512) && !(o->shape->h.flags & SHAPE_DICT))
        jshape_make_dict(rt, o);
    u32 n = o->shape->n;
    jo_reserve_slots(cx, o, n + 1);
    if (o->shape->h.flags & SHAPE_DICT)
        jshape_dict_add(rt, o, k, attrs);
    else
        o->shape = jshape_add(rt, o->shape, k, attrs);
    o->slots[n] = v;
    jshape_mutated(rt, o);
}

/**
 * Create the prototype property of a function at its first use.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param slot (u32)
 * @return (void)
 */
void jo_lazy_slot(JSContext* cx, JSObject* o, u32 slot) {
    if (o->h.cls == C_FUNCTION) {
        JSFunction* f  = (JSFunction*)o;
        JSContext* rcx = f->code->script->cx;
        JSObject* p;
        if (f->code->fflags & FN_GEN)
            p = jo_new(rcx, rcx->in[f->code->fflags & FN_ASYNC ? I_AsyncGeneratorPrototype
                                                               : I_GeneratorPrototype]);
        else {
            p           = jo_alloc(rcx, C_OBJECT, sizeof(JSObject) + 32, rcx->sh_fn_proto, 4,
                                   sizeof(JSObject));
            p->slots[0] = vcell(o);
        }
        o->slots[slot] = vcell(p);
    } else
        o->slots[slot] = JS_UNDEFINED;
}

/**
 * 1 found. The value may be an Accessor (PA_ACC). Array length is synthesized.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param v (JSValue*)
 * @param attrs (u32*)
 * @return (int)
 */
static int own_raw(JSContext* cx, JSObject* o, PropKey k, JSValue* v, u32* attrs) {
    if (key_is_index(k))
        return own_index(o, (u32)k, v, attrs);
    if (o->h.cls == C_ARRAY && k == AK(length)) {
        *v     = jv_i64(o->len);
        *attrs = o->h.flags2 & OF2_LENGTH_RO ? 0 : PA_W;
        return 1;
    }
    i32 s = jshape_find(o->shape, k, attrs);
    if (s < 0)
        return 0;
    if (UNLIKELY(!o->slots[s]))
        jo_lazy_slot(cx, o, (u32)s);
    *v = o->slots[s];
    return 1;
}

/**
 * Return the hooks of an object, all NULL when it is ordinary.
 * @param o (const JSObject*)
 * @return (const ExoticOps*)
 */
const ExoticOps* jo_ops(const JSObject* o) {
    static const ExoticOps none;
    if (!(o->h.flags & OF_EXOTIC))
        return &none;
    const ExoticOps* ops = js_classes[o->h.cls].ops;
    return ops ? ops : &none;
}

#define EXO(o, m) (UNLIKELY((o)->h.flags & OF_EXOTIC) && js_classes[(o)->h.cls].ops->m)

/**
 * Fill in a complete property descriptor from a stored value and attributes.
 * @param d (PropDesc*)
 * @param v (JSValue)
 * @param attrs (u32)
 * @return (void)
 */
static void fill_desc(PropDesc* d, JSValue v, u32 attrs) {
    d->flags = (u16)((attrs & (PA_WEC | PA_ACC)) | PD_HAS_E | PD_HAS_C);
    d->value = d->get = d->set = JS_UNDEFINED;
    if (attrs & PA_ACC) {
        d->get   = as_acc(v)->get;
        d->set   = as_acc(v)->set;
        d->flags = (u16)((d->flags & ~PA_W) | PD_HAS_GET | PD_HAS_SET);
    } else {
        d->value = v;
        d->flags |= PD_HAS_VALUE | PD_HAS_W;
    }
}

/**
 * Implement OrdinaryGetOwnProperty: 1 with *d set, 0 when absent.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (PropDesc*)
 * @return (int)
 */
int jo_ordinary_get_own(JSContext* cx, JSObject* o, PropKey k, PropDesc* d) {
    JSValue v;
    u32 a;
    if (!own_raw(cx, o, k, &v, &a))
        return 0;
    fill_desc(d, v, a);
    return 1;
}

/**
 * Implement [[GetOwnProperty]]: 1 with *d set, 0 when absent, -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (PropDesc*)
 * @return (int)
 */
int jo_get_own(JSContext* cx, JSObject* o, PropKey k, PropDesc* d) {
    if (EXO(o, get_own))
        return jo_ops(o)->get_own(cx, o, k, d);
    return jo_ordinary_get_own(cx, o, k, d);
}

/**
 * Implement [[GetPrototypeOf]]: an object, null or JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (JSValue)
 */
JSValue jo_get_proto(JSContext* cx, JSObject* o) {
    return EXO(o, get_proto)                        ? jo_ops(o)->get_proto(cx, o)
           : UNLIKELY(o->h.flags2 & OF2_PROTO_HOOK) ? jhost_proto(cx, o)
                                                    : o->shape->proto;
}

/**
 * Implement [[IsExtensible]]: 1, 0, or -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (int)
 */
int jo_is_extensible(JSContext* cx, JSObject* o) {
    return EXO(o, is_extensible) ? jo_ops(o)->is_extensible(cx, o) : !(o->h.flags & OF_NOEXT);
}

/**
 * Implement [[PreventExtensions]]: 1, 0 when refused, -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (int)
 */
int jo_prevent_ext(JSContext* cx, JSObject* o) {
    if (EXO(o, prevent_ext))
        return jo_ops(o)->prevent_ext(cx, o);
    o->h.flags |= OF_NOEXT;
    return 1;
}

/**
 * Implement [[SetPrototypeOf]]: 1, 0 when refused, -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param proto (JSValue)
 * @return (int)
 */
int jo_set_proto(JSContext* cx, JSObject* o, JSValue proto) {
    if (EXO(o, set_proto))
        return jo_ops(o)->set_proto(cx, o, proto);
    if ((o->h.flags2 & OF2_PROTO_HOOK ? jhost_proto(cx, o) : o->shape->proto) == proto)
        return 1;
    if (o->h.flags & OF_NOEXT || o->h.flags2 & OF2_IMMUTABLE_PROTO)
        return 0;
    for (JSValue p = proto; v_obj(p); p = jo_proto(as_obj(p))) {
        if (as_obj(p) == o)
            return 0;
        if (EXO(as_obj(p), get_proto))
            break;
    }
    jshape_set_proto(cx->rt, o, proto);
    return 1;
}

/**
 * Call the getter of an Accessor cell, or return undefined when it has none.
 * @param cx (JSContext*)
 * @param acc (JSValue)
 * @param receiver (JSValue)
 * @return (JSValue)
 */
static JSValue call_getter(JSContext* cx, JSValue acc, JSValue receiver) {
    JSValue g = as_acc(acc)->get;
    return js_is_undefined(g) ? JS_UNDEFINED : jv_call(cx, g, receiver, 0, NULL);
}

/**
 * Implement [[Get]] from o upwards, looping over ordinary objects.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param receiver (JSValue)
 * @return (JSValue)
 */
static JSValue get_from(JSContext* cx, JSObject* o, PropKey k, JSValue receiver) {
    for (;;) {
        if (UNLIKELY(o->h.flags & OF_EXOTIC)) {
            const ExoticOps* ops = jo_ops(o);
            if (ops->get)
                return ops->get(cx, o, k, receiver);
            if (ops->get_own) {
                PropDesc d;
                int r = ops->get_own(cx, o, k, &d);
                if (r < 0)
                    return JS_EXCEPTION;
                if (r) {
                    if (!(d.flags & PA_ACC))
                        return d.value;
                    if (js_is_undefined(d.get))
                        d.get = d.value;
                    return js_is_undefined(d.get) ? JS_UNDEFINED
                                                  : jv_call(cx, d.get, receiver, 0, NULL);
                }
                goto up;
            }
        }
        JSValue v;
        u32 a;
        if (own_raw(cx, o, k, &v, &a))
            return a & PA_ACC ? call_getter(cx, v, receiver) : v;
    up:;
        JSValue p = EXO(o, get_proto) ? jo_ops(o)->get_proto(cx, o) : o->shape->proto;
        if (p == JS_EXCEPTION)
            return p;
        if (!v_obj(p))
            return JS_UNDEFINED;
        o = as_obj(p);
    }
}

/**
 * Implement [[Get]]; JS_EXCEPTION when it threw.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param receiver (JSValue)
 * @return (JSValue)
 */
JSValue jo_get(JSContext* cx, JSObject* o, PropKey k, JSValue receiver) {
    return get_from(cx, o, k, receiver);
}

/**
 * Ordinary [[Get]] on an exotic object's own storage, then up the chain.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param receiver (JSValue)
 * @return (JSValue)
 */
JSValue jo_ordinary_get(JSContext* cx, JSObject* o, PropKey k, JSValue receiver) {
    PropDesc d;
    int r = jo_get_own(cx, o, k, &d);
    if (r < 0)
        return JS_EXCEPTION;
    if (r) {
        if (!(d.flags & PA_ACC))
            return d.value;
        return js_is_undefined(d.get) ? JS_UNDEFINED : jv_call(cx, d.get, receiver, 0, NULL);
    }
    JSValue p = TRY(jo_get_proto(cx, o));
    return v_obj(p) ? get_from(cx, as_obj(p), k, receiver) : JS_UNDEFINED;
}

/**
 * Implement OrdinaryHasProperty: 1, 0, or -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (int)
 */
int jo_ordinary_has(JSContext* cx, JSObject* o, PropKey k) {
    PropDesc d;
    int r = jo_get_own(cx, o, k, &d);
    if (r)
        return r;
    JSValue p = jo_get_proto(cx, o);
    if (p == JS_EXCEPTION)
        return -1;
    return v_obj(p) ? jo_has(cx, as_obj(p), k) : 0;
}

/**
 * Implement [[HasProperty]]: 1, 0, or -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (int)
 */
int jo_has(JSContext* cx, JSObject* o, PropKey k) {
    for (;;) {
        if (EXO(o, has)) {
            CHECK_STACK(cx, -1);
            return jo_ops(o)->has(cx, o, k);
        }
        if (o->h.flags & OF_EXOTIC)
            return jo_ordinary_has(cx, o, k);
        JSValue v;
        u32 a;
        if (own_raw(cx, o, k, &v, &a))
            return 1;
        if (!v_obj(o->shape->proto))
            return 0;
        o = as_obj(o->shape->proto);
    }
}

/**
 * Write an existing, writable own data property: 1, 0 when refused, -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param v (JSValue)
 * @param attrs (u32)
 * @return (int)
 */
static int write_own(JSContext* cx, JSObject* o, PropKey k, JSValue v, u32 attrs) {
    if (key_is_index(k)) {
        set_index_at(cx, o, (u32)k, v, attrs);
        return 1;
    }
    if (o->h.cls == C_ARRAY && k == AK(length)) {
        PropDesc d = {.value = v, .get = JS_UNDEFINED, .set = JS_UNDEFINED, .flags = PD_HAS_VALUE};
        return jo_define(cx, o, k, &d);
    }
    u32 a;
    i32 s       = jshape_find(o->shape, k, &a);
    o->slots[s] = v;
    return 1;
}

/**
 * Implement the last part of OrdinarySet: write or create the property on the receiver.
 * @param cx (JSContext*)
 * @param k (PropKey)
 * @param v (JSValue)
 * @param receiver (JSValue)
 * @return (int)
 */
static int set_on_receiver(JSContext* cx, PropKey k, JSValue v, JSValue receiver) {
    if (!v_obj(receiver))
        return 0;
    JSObject* r = as_obj(receiver);
    PropDesc cur;
    int f = jo_get_own(cx, r, k, &cur);
    if (f < 0)
        return -1;
    if (f) {
        if (PD_IS_ACC(&cur) || !(cur.flags & PA_W))
            return 0;
        PropDesc d = {.value = v, .get = JS_UNDEFINED, .set = JS_UNDEFINED, .flags = PD_HAS_VALUE};
        return jo_define(cx, r, k, &d);
    }
    return jo_define(cx, r, k, &PD_DATA(v, PA_WEC));
}

/**
 * Call a setter: 1, 0 when it is undefined, -1 on exception.
 * @param cx (JSContext*)
 * @param setter (JSValue)
 * @param receiver (JSValue)
 * @param v (JSValue)
 * @return (int)
 */
static int call_setter(JSContext* cx, JSValue setter, JSValue receiver, JSValue v) {
    if (js_is_undefined(setter))
        return 0;
    return jv_call(cx, setter, receiver, 1, &v) == JS_EXCEPTION ? -1 : 1;
}

/**
 * Implement [[Set]] from o upwards: 1, 0 when refused, -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param v (JSValue)
 * @param receiver (JSValue)
 * @return (int)
 */
static int set_from(JSContext* cx, JSObject* o, PropKey k, JSValue v, JSValue receiver) {
    for (;;) {
        if (UNLIKELY(o->h.flags & OF_EXOTIC)) {
            const ExoticOps* ops = jo_ops(o);
            if (ops->set) {
                CHECK_STACK(cx, -1);
                return ops->set(cx, o, k, v, receiver);
            }
            if (ops->get_own || ops->get_proto)
                return jo_ordinary_set(cx, o, k, v, receiver);
        }
        JSValue cur;
        u32 a;
        if (own_raw(cx, o, k, &cur, &a)) {
            if (a & PA_ACC)
                return call_setter(cx, as_acc(cur)->set, receiver, v);
            if (!(a & PA_W))
                return 0;
            if (receiver == vcell(o))
                return write_own(cx, o, k, v, a);
            return set_on_receiver(cx, k, v, receiver);
        }
        JSValue p = o->shape->proto;
        if (!v_obj(p))
            break;
        o = as_obj(p);
    }
    if (v_obj(receiver) && !(vptr(receiver)->flags & OF_EXOTIC)) {
        JSObject* r = as_obj(receiver);
        JSValue cur;
        u32 a;
        if (!own_raw(cx, r, k, &cur, &a)) {
            if (r->h.flags & OF_NOEXT)
                return 0;
            if (r->h.cls == C_ARRAY && key_is_index(k) && (u32)k >= r->len &&
                r->h.flags2 & OF2_LENGTH_RO)
                return 0;
            jo_add(cx, r, k, v, PA_WEC);
            return 1;
        }
    }
    return set_on_receiver(cx, k, v, receiver);
}

/**
 * Implement [[Set]]: 1, 0 when refused, -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param v (JSValue)
 * @param receiver (JSValue)
 * @return (int)
 */
int jo_set(JSContext* cx, JSObject* o, PropKey k, JSValue v, JSValue receiver) {
    return set_from(cx, o, k, v, receiver);
}

/**
 * Implement OrdinarySet, for exotic objects whose hooks need it as a fallback.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param v (JSValue)
 * @param receiver (JSValue)
 * @return (int)
 */
int jo_ordinary_set(JSContext* cx, JSObject* o, PropKey k, JSValue v, JSValue receiver) {
    PropDesc d;
    int r = jo_get_own(cx, o, k, &d);
    if (r < 0)
        return -1;
    if (!r) {
        JSValue p = jo_get_proto(cx, o);
        if (p == JS_EXCEPTION)
            return -1;
        if (v_obj(p))
            return set_from(cx, as_obj(p), k, v, receiver);
        return set_on_receiver(cx, k, v, receiver);
    }
    if (d.flags & PA_ACC)
        return call_setter(cx, d.set, receiver, v);
    if (!(d.flags & PA_W))
        return 0;
    return set_on_receiver(cx, k, v, receiver);
}

/**
 * Implement OrdinaryDelete: 1, or 0 when the property is not configurable.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (int)
 */
int jo_ordinary_delete(JSContext* cx, JSObject* o, PropKey k) {
    JSValue v;
    u32 a;
    if (!own_raw(cx, o, k, &v, &a))
        return 1;
    if (!(a & PA_C))
        return 0;
    if (key_is_index(k)) {
        u32 i = (u32)k;
        if (o->h.flags & OF_SPARSE) {
            Sparse* s    = obj_sparse(o);
            SparseEnt* e = sp_find(s, i);
            e->attrs     = SP_DELETED;
            e->v         = JS_EMPTY;
            s->live--;
        } else {
            o->elems[i] = JS_EMPTY;
            if (i + 1 == o->nelems)
                o->nelems--;
        }
        jshape_mutated(cx->rt, o);
        return 1;
    }
    u32 at;
    i32 s = jshape_find(o->shape, k, &at);
    if (s >= 0)
        jshape_delete(cx->rt, o, (u32)s);
    return 1;
}

/**
 * Implement [[Delete]]: 1, 0 when refused, -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (int)
 */
int jo_delete(JSContext* cx, JSObject* o, PropKey k) {
    return EXO(o, del) ? jo_ops(o)->del(cx, o, k) : jo_ordinary_delete(cx, o, k);
}

/**
 * Implement IsCompatiblePropertyDescriptor; cur is NULL when the property is absent.
 * @param ext (bool)
 * @param d (const PropDesc*)
 * @param cur (const PropDesc*)
 * @return (bool)
 */
bool jo_compatible_desc(bool ext, const PropDesc* d, const PropDesc* cur) {
    if (!cur)
        return ext;
    if (!(cur->flags & PA_C)) {
        if ((d->flags & PD_HAS_C) && (d->flags & PA_C))
            return false;
        if ((d->flags & PD_HAS_E) && ((d->flags ^ cur->flags) & PA_E))
            return false;
        bool d_acc = PD_IS_ACC(d), d_data = d->flags & (PD_HAS_VALUE | PD_HAS_W),
             c_acc = cur->flags & PA_ACC;
        if (d_acc ? !c_acc : d_data && c_acc)
            return false;
        if (c_acc) {
            if ((d->flags & PD_HAS_GET) && d->get != cur->get)
                return false;
            if ((d->flags & PD_HAS_SET) && d->set != cur->set)
                return false;
        } else if (!(cur->flags & PA_W)) {
            if ((d->flags & PD_HAS_W) && (d->flags & PA_W))
                return false;
            if ((d->flags & PD_HAS_VALUE) && !js_same_value(d->value, cur->value))
                return false;
        }
    }
    return true;
}

/**
 * Create an Accessor cell; absent functions are undefined.
 * @param cx (JSContext*)
 * @param get (JSValue)
 * @param set (JSValue)
 * @return (JSValue)
 */
static JSValue new_accessor(JSContext* cx, JSValue get, JSValue set) {
    Accessor* a = gc_alloc(cx->rt, sizeof(Accessor), T_ACCESSOR);
    a->get      = get;
    a->set      = set;
    return vcell(a);
}

/**
 * Set an array's length, deleting elements; 0 when one cannot be deleted.
 * @param cx (JSContext*)
 * @param a (JSObject*)
 * @param len (u32)
 * @return (int)
 */
int jo_array_set_length(JSContext* cx, JSObject* a, u32 len) {
    int ok = 1;
    if (len < a->len) {
        if (a->h.flags & OF_SPARSE) {
            u32 n, *idx = sp_sorted(obj_sparse(a), &n);
            while (n && idx[n - 1] >= len) {
                if (!jo_ordinary_delete(cx, a, KEY_INDEX(idx[n - 1]))) {
                    len = idx[n - 1] + 1;
                    ok  = 0;
                    break;
                }
                n--;
            }
            free(idx);
        } else if (a->nelems > len) {
            if (a->h.flags2 & (OF2_ELEMS_SEALED | OF2_ELEMS_FROZEN)) {
                len = a->nelems;
                ok  = 0;
            } else {
                memset(a->elems + len, 0, (size_t)(a->nelems - len) * 8);
                a->nelems = len;
            }
        }
    }
    a->len = len;
    return ok;
}

/**
 * Implement ArraySetLength: 1, 0 when refused, -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param d (const PropDesc*)
 * @return (int)
 */
static int define_array_length(JSContext* cx, JSObject* o, const PropDesc* d) {
    u32 len     = o->len;
    PropDesc nd = *d;
    if (d->flags & PD_HAS_VALUE) {
        f64 n, m;
        if (js_is_int(d->value) && js_as_int(d->value) >= 0)
            len = (u32)js_as_int(d->value);
        else {
            if (!jv_to_num(cx, d->value, &n))
                return -1;
            len = (u32)jv_f64_to_i32(n);
            if (!jv_to_num(cx, d->value, &m))
                return -1;
            if ((f64)len != m) {
                jerr_range(cx, "Invalid array length");
                return -1;
            }
        }
        nd.value = jv_i64(len);
    }
    PropDesc cur;
    fill_desc(&cur, jv_i64(o->len), o->h.flags2 & OF2_LENGTH_RO ? 0 : PA_W);
    if (!jo_compatible_desc(true, &nd, &cur))
        return 0;
    int ok = 1;
    if (d->flags & PD_HAS_VALUE && len != o->len)
        ok = jo_array_set_length(cx, o, len);
    if ((d->flags & PD_HAS_W) && !(d->flags & PA_W))
        o->h.flags2 |= OF2_LENGTH_RO;
    return ok;
}

/**
 * Add a property that does not exist yet, with defaults for what the descriptor leaves out.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (const PropDesc*)
 * @return (void)
 */
static void add_from_desc(JSContext* cx, JSObject* o, PropKey k, const PropDesc* d) {
    u32 attrs = d->flags & (PA_E | PA_C);
    if (PD_IS_ACC(d))
        jo_add(cx, o, k,
               new_accessor(cx, d->flags & PD_HAS_GET ? d->get : JS_UNDEFINED,
                            d->flags & PD_HAS_SET ? d->set : JS_UNDEFINED),
               attrs | PA_ACC);
    else
        jo_add(cx, o, k, d->flags & PD_HAS_VALUE ? d->value : JS_UNDEFINED,
               attrs | (d->flags & PA_W));
}

/**
 * Apply d to a property with raw value v and attributes *attrs; returns the new raw value.
 * @param cx (JSContext*)
 * @param d (const PropDesc*)
 * @param cur (const PropDesc*)
 * @param v (JSValue)
 * @param attrs (u32*)
 * @return (JSValue)
 */
static JSValue merge_desc(JSContext* cx, const PropDesc* d, const PropDesc* cur, JSValue v,
                          u32* attrs) {
    u32 na       = *attrs;
    bool was_acc = na & PA_ACC;
    if (d->flags & PD_HAS_E)
        na = (na & ~(u32)PA_E) | (d->flags & PA_E);
    if (d->flags & PD_HAS_C)
        na = (na & ~(u32)PA_C) | (d->flags & PA_C);
    if (PD_IS_ACC(d)) {
        JSValue get = was_acc ? cur->get : JS_UNDEFINED, set = was_acc ? cur->set : JS_UNDEFINED;
        v  = new_accessor(cx, d->flags & PD_HAS_GET ? d->get : get,
                         d->flags & PD_HAS_SET ? d->set : set);
        na = (na & ~(u32)PA_W) | PA_ACC;
    } else if (d->flags & (PD_HAS_VALUE | PD_HAS_W)) {
        if (was_acc) {
            na &= ~(u32)(PA_ACC | PA_W);
            v = JS_UNDEFINED;
        }
        if (d->flags & PD_HAS_W)
            na = (na & ~(u32)PA_W) | (d->flags & PA_W);
        if (d->flags & PD_HAS_VALUE)
            v = d->value;
    }
    *attrs = na;
    return v;
}

/**
 * Implement OrdinaryDefineOwnProperty, for arrays too: 1, 0 refused, -1 exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (const PropDesc*)
 * @return (int)
 */
int jo_ordinary_define(JSContext* cx, JSObject* o, PropKey k, const PropDesc* d) {
    if (o->h.cls == C_ARRAY) {
        if (k == AK(length))
            return define_array_length(cx, o, d);
        if (key_is_index(k) && (u32)k >= o->len && o->h.flags2 & OF2_LENGTH_RO)
            return 0;
    }
    JSValue v;
    u32 a;
    if (!own_raw(cx, o, k, &v, &a)) {
        if (o->h.flags & OF_NOEXT)
            return 0;
        add_from_desc(cx, o, k, d);
        return 1;
    }
    PropDesc cur;
    fill_desc(&cur, v, a);
    if (!jo_compatible_desc(true, d, &cur))
        return 0;
    u32 na     = a;
    JSValue nv = merge_desc(cx, d, &cur, v, &na);
    if (key_is_index(k)) {
        set_index_at(cx, o, (u32)k, nv, na);
        if (na != a)
            jshape_mutated(cx->rt, o);
        return 1;
    }
    u32 at;
    i32 s = jshape_find(o->shape, k, &at);
    jshape_set_attrs(cx->rt, o, (u32)s, na);
    if (na & PA_ACC)
        jshape_mutated(cx->rt, o);
    o->slots[s] = nv;
    return 1;
}

/**
 * Implement [[DefineOwnProperty]]: 1, 0 when refused, -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (const PropDesc*)
 * @return (int)
 */
int jo_define(JSContext* cx, JSObject* o, PropKey k, const PropDesc* d) {
    return EXO(o, define) ? jo_ops(o)->define(cx, o, k, d) : jo_ordinary_define(cx, o, k, d);
}

/**
 * Implement DefinePropertyOrThrow; false on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (const PropDesc*)
 * @return (bool)
 */
bool jo_define_or_throw(JSContext* cx, JSObject* o, PropKey k, const PropDesc* d) {
    int r = jo_define(cx, o, k, d);
    if (r == 0 && o->h.cls == C_PROXY)
        jerr_key(cx, JS_TYPE_ERROR,
                 "'defineProperty' on proxy: trap returned falsish for property '%s'", k);
    else if (r == 0) {
        PropDesc cur;
        int f = jo_get_own(cx, o, k, &cur);
        if (f < 0)
            return false;
        if (f)
            jerr_key(cx, JS_TYPE_ERROR, "Cannot redefine property: %s", k);
        else
            jerr_key(cx, JS_TYPE_ERROR, "Cannot define property %s, object is not extensible", k);
    }
    return r > 0;
}

/**
 * Implement CreateDataPropertyOrThrow; false on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param v (JSValue)
 * @return (bool)
 */
bool jo_create_data(JSContext* cx, JSObject* o, PropKey k, JSValue v) {
    if (o->h.cls == C_ARRAY && key_is_index(k) && (u32)k == o->nelems &&
        !(o->h.flags & (OF_SPARSE | OF_NOEXT | OF_ISPROTO)) && !(o->h.flags2 & OF2_LENGTH_RO)) {
        jo_array_push(cx, o, v);
        return true;
    }
    return jo_define_or_throw(cx, o, k, &PD_DATA(v, PA_WEC));
}

/**
 * Append the own element indices in ascending order.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param out (JList*)
 * @return (void)
 */
static void own_index_keys(JSContext* cx, JSObject* o, JList* out) {
    if (o->h.flags & OF_SPARSE) {
        u32 n, *idx = sp_sorted(obj_sparse(o), &n);
        for (u32 i = 0; i < n; i++)
            jlist_push(cx, out, KEY_INDEX(idx[i]));
        free(idx);
    } else
        for (u32 i = 0; i < o->nelems; i++)
            if (o->elems[i])
                jlist_push(cx, out, KEY_INDEX(i));
}

/**
 * Append the own string keys, then the symbols, without private names.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param out (JList*)
 * @return (void)
 */
static void own_named_keys(JSContext* cx, JSObject* o, JList* out) {
    if (o->h.cls == C_ARRAY)
        jlist_push(cx, out, AK(length));
    PropTable* t = o->shape->table;
    u32 n        = o->shape->n;
    bool syms    = false;
    for (u32 i = 0; i < n; i++) {
        PropKey k = PROP_KEY(t->props[i]);
        if (!k)
            continue;
        if (vptr(k)->type == T_SYMBOL)
            syms = true;
        else
            jlist_push(cx, out, k);
    }
    if (syms)
        for (u32 i = 0; i < n; i++) {
            PropKey k = PROP_KEY(t->props[i]);
            if (k && vptr(k)->type == T_SYMBOL && as_sym(k)->kind != SYM_PRIVATE)
                jlist_push(cx, out, k);
        }
}

/**
 * Implement OrdinaryOwnPropertyKeys; always true.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param out (JList*)
 * @return (bool)
 */
bool jo_ordinary_own_keys(JSContext* cx, JSObject* o, JList* out) {
    own_index_keys(cx, o, out);
    own_named_keys(cx, o, out);
    return true;
}

/**
 * Append the own property keys ([[OwnPropertyKeys]]); false on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param out (JList*)
 * @return (bool)
 */
bool jo_own_keys(JSContext* cx, JSObject* o, JList* out) {
    return EXO(o, own_keys) ? jo_ops(o)->own_keys(cx, o, out) : jo_ordinary_own_keys(cx, o, out);
}

/**
 * List the enumerable own string keys of an object that has them in its shape only.
 * @param cx (JSContext*)
 * @param o (const JSObject*)
 * @return (ValArray*) NULL for other objects
 */
ValArray* jo_plain_names(JSContext* cx, const JSObject* o) {
    if (o->h.flags & (OF_EXOTIC | OF_SPARSE) || o->nelems || o->shape->h.flags & SHAPE_DICT)
        return NULL;
    return jshape_names(cx->rt, o->shape);
}

/**
 * Implement SetIntegrityLevel: 1, 0 when refused, -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param frozen (bool)
 * @return (int)
 */
int jo_set_integrity(JSContext* cx, JSObject* o, bool frozen) {
    int r = jo_prevent_ext(cx, o);
    if (r <= 0)
        return r;
    if (!(o->h.flags & OF_EXOTIC)) {
        if (o->h.cls == C_FUNCTION)
            for (u32 i = 0; i < o->shape->n; i++)
                if (!o->slots[i] && PROP_KEY(o->shape->table->props[i]))
                    jo_lazy_slot(cx, o, i);
        if (o->h.flags & OF_SPARSE) {
            Sparse* s = obj_sparse(o);
            for (u32 i = 0; i < s->cap; i++)
                if (s->e[i].idx != SP_FREE && s->e[i].attrs != SP_DELETED) {
                    s->e[i].attrs &= ~(u32)PA_C;
                    if (frozen && !(s->e[i].attrs & PA_ACC))
                        s->e[i].attrs &= ~(u32)PA_W;
                }
        } else
            o->h.flags2 |= frozen ? OF2_ELEMS_FROZEN | OF2_ELEMS_SEALED : OF2_ELEMS_SEALED;
        if (o->h.cls == C_ARRAY && frozen)
            o->h.flags2 |= OF2_LENGTH_RO;
        jshape_restrict_all(cx->rt, o, frozen);
        return 1;
    }
    JList keys = {0};
    if (!jo_own_keys(cx, o, &keys))
        return -1;
    for (u32 i = 0; i < keys.n; i++) {
        PropDesc d = {
            .value = JS_UNDEFINED, .get = JS_UNDEFINED, .set = JS_UNDEFINED, .flags = PD_HAS_C};
        if (frozen) {
            PropDesc cur;
            int f = jo_get_own(cx, o, keys.a->v[i], &cur);
            if (f < 0)
                return -1;
            if (!f)
                continue;
            if (!(cur.flags & PA_ACC))
                d.flags |= PD_HAS_W;
        }
        if (!jo_define_or_throw(cx, o, keys.a->v[i], &d))
            return -1;
    }
    return 1;
}

/**
 * Implement TestIntegrityLevel: 1, 0, or -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param frozen (bool)
 * @return (int)
 */
int jo_test_integrity(JSContext* cx, JSObject* o, bool frozen) {
    int e = jo_is_extensible(cx, o);
    if (e)
        return e < 0 ? -1 : 0;
    JList keys = {0};
    if (!jo_own_keys(cx, o, &keys))
        return -1;
    for (u32 i = 0; i < keys.n; i++) {
        PropDesc d;
        int f = jo_get_own(cx, o, keys.a->v[i], &d);
        if (f < 0)
            return -1;
        if (f && ((d.flags & PA_C) || (frozen && !(d.flags & PA_ACC) && (d.flags & PA_W))))
            return 0;
    }
    return 1;
}

/**
 * Implement FromPropertyDescriptor for a present property.
 * @param cx (JSContext*)
 * @param d (const PropDesc*)
 * @return (JSValue)
 */
JSValue jo_from_desc(JSContext* cx, const PropDesc* d) {
    JSObject* o = jo_new_plain(cx, 4);
    if (d->flags & PD_HAS_VALUE)
        jo_add(cx, o, AK(value), d->value, PA_WEC);
    if (d->flags & PD_HAS_W)
        jo_add(cx, o, AK(writable), js_bool(d->flags & PA_W), PA_WEC);
    if (d->flags & PD_HAS_GET)
        jo_add(cx, o, AK(get), d->get, PA_WEC);
    if (d->flags & PD_HAS_SET)
        jo_add(cx, o, AK(set), d->set, PA_WEC);
    if (d->flags & PD_HAS_E)
        jo_add(cx, o, AK(enumerable), js_bool(d->flags & PA_E), PA_WEC);
    if (d->flags & PD_HAS_C)
        jo_add(cx, o, AK(configurable), js_bool(d->flags & PA_C), PA_WEC);
    return vcell(o);
}

/**
 * Read an optional field of a descriptor object: 1, 0 when absent, -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param v (JSValue*)
 * @return (int)
 */
static int desc_field(JSContext* cx, JSObject* o, PropKey k, JSValue* v) {
    int h = jo_has(cx, o, k);
    if (h <= 0)
        return h;
    *v = jo_get(cx, o, k, vcell(o));
    return *v == JS_EXCEPTION ? -1 : 1;
}

/**
 * Implement ToPropertyDescriptor; false on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param d (PropDesc*)
 * @return (bool)
 */
bool jo_to_desc(JSContext* cx, JSValue v, PropDesc* d) {
    if (!v_obj(v)) {
        jerr_value(cx, JS_TYPE_ERROR, "Property description must be an object: %s", v);
        return false;
    }
    JSObject* o = as_obj(v);
    *d          = (PropDesc){JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED, 0};
    JSValue x;
    int r;
    if ((r = desc_field(cx, o, AK(enumerable), &x)) < 0)
        return false;
    if (r)
        d->flags |= PD_HAS_E | (jv_truthy(x) ? PA_E : 0);
    if ((r = desc_field(cx, o, AK(configurable), &x)) < 0)
        return false;
    if (r)
        d->flags |= PD_HAS_C | (jv_truthy(x) ? PA_C : 0);
    if ((r = desc_field(cx, o, AK(value), &x)) < 0)
        return false;
    if (r) {
        d->flags |= PD_HAS_VALUE;
        d->value = x;
    }
    if ((r = desc_field(cx, o, AK(writable), &x)) < 0)
        return false;
    if (r)
        d->flags |= PD_HAS_W | (jv_truthy(x) ? PA_W : 0);
    if ((r = desc_field(cx, o, AK(get), &x)) < 0)
        return false;
    if (r) {
        if (!js_is_undefined(x) && !jv_is_callable(x)) {
            jerr_value(cx, JS_TYPE_ERROR, "Getter must be a function: %s", x);
            return false;
        }
        d->flags |= PD_HAS_GET;
        d->get = x;
    }
    if ((r = desc_field(cx, o, AK(set), &x)) < 0)
        return false;
    if (r) {
        if (!js_is_undefined(x) && !jv_is_callable(x)) {
            jerr_value(cx, JS_TYPE_ERROR, "Setter must be a function: %s", x);
            return false;
        }
        d->flags |= PD_HAS_SET;
        d->set = x;
    }
    if (PD_IS_ACC(d)) {
        if (d->flags & (PD_HAS_VALUE | PD_HAS_W)) {
            jerr_type(cx, "Invalid property descriptor. Cannot both specify accessors and a value "
                          "or writable attribute");
            return false;
        }
        d->flags |= PA_ACC;
    }
    return true;
}

/**
 * Implement GetFunctionRealm; NULL with a TypeError for a revoked proxy.
 * @param cx (JSContext*)
 * @param f (JSObject*)
 * @return (JSContext*)
 */
JSContext* jo_function_realm(JSContext* cx, JSObject* f) {
    for (;;)
        switch (f->h.cls) {
        case C_FUNCTION:
            return ((JSFunction*)f)->code->script->cx;
        case C_NATIVE:
            return ((JSNativeFn*)f)->cx;
        case C_BOUND:
            f = as_obj(((JSBound*)f)->target);
            break;
        case C_PROXY:
            if (js_is_null(((JSProxy*)f)->handler)) {
                jerr_type(cx, "Cannot perform 'get' on a proxy that has been revoked");
                return NULL;
            }
            f = as_obj(((JSProxy*)f)->target);
            break;
        default:
            return cx;
        }
}

/**
 * Return the realm of the innermost script function, or cx when no script runs.
 * @param cx (JSContext*)
 * @return (JSContext*)
 */
JSContext* js_caller_realm(JSContext* cx) {
    const Frame* f = cx->rt->fp;
    return f > cx->rt->frames ? f->code->script->cx : cx;
}

/**
 * Return the realm of a function, cx for other values, NULL for a revoked proxy.
 * @param cx (JSContext*)
 * @param fn (JSValue)
 * @return (JSContext*)
 */
JSContext* js_function_realm(JSContext* cx, JSValue fn) {
    return v_obj(fn) ? jo_function_realm(cx, as_obj(fn)) : cx;
}

/**
 * Implement GetPrototypeFromConstructor: the prototype object or JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param nt (JSValue)
 * @param dflt (Intrinsic)
 * @return (JSValue)
 */
JSValue jo_create_from_ctor(JSContext* cx, JSValue nt, Intrinsic dflt) {
    if (!v_obj(nt))
        return cx->in[dflt];
    JSValue p = TRY(jo_get(cx, as_obj(nt), AK(prototype), nt));
    if (v_obj(p))
        return p;
    JSContext* r = jo_function_realm(cx, as_obj(nt));
    return r ? r->in[dflt] : JS_EXCEPTION;
}

/**
 * Implement SpeciesConstructor.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param dflt (JSValue)
 * @return (JSValue)
 */
JSValue jo_species_ctor(JSContext* cx, JSValue o, JSValue dflt) {
    JSValue c = TRY(jo_get(cx, as_obj(o), AK(constructor), o));
    if (js_is_undefined(c))
        return dflt;
    if (!v_obj(c))
        return jerr_type(cx, "The .constructor property is not an object");
    JSValue s = TRY(jo_get(cx, as_obj(c), cx->rt->atoms[SYM_species], c));
    if (js_is_nullish(s))
        return dflt;
    if (jv_is_ctor(s))
        return s;
    return jerr_type(cx, "object.constructor[Symbol.species] is not a constructor");
}

/**
 * Copy the properties of an ordinary object that has nothing but ordinary ones; false when it has
 * others, before anything was copied. No script runs here.
 * @param cx (JSContext*)
 * @param to (JSObject*) an ordinary object
 * @param o (const JSObject*)
 * @param ex (const JList*) keys to leave out, or NULL
 * @return (bool)
 */
static bool copy_plain(JSContext* cx, JSObject* to, const JSObject* o, const JList* ex) {
    const Shape* s = o->shape;
    u32 n          = s->n;
    if (o->h.cls != C_OBJECT || o->h.flags & (OF_EXOTIC | OF_SPARSE) || o->nelems || s->h.flags)
        return false;
    for (u32 i = 0; i < n; i++) {
        u64 p = s->table->props[i];
        if (PROP_ATTRS(p) != PA_WEC || !PROP_KEY(p) || vptr(PROP_KEY(p))->type == T_SYMBOL)
            return false;
    }
    if (!ex && !to->shape->n && !to->shape->h.flags && jo_proto(to) == jo_proto(o) &&
        !(to->h.flags & (OF_NOEXT | OF_ISPROTO | OF_EXOTIC)) && to->h.cls == C_OBJECT) {
        if (!n)
            return true;
        jo_reserve_slots(cx, to, n);
        memcpy(to->slots, o->slots, (size_t)n * 8);
        to->shape = o->shape;
        return true;
    }
    for (u32 i = 0; i < n; i++) {
        PropKey k = PROP_KEY(s->table->props[i]);
        bool skip = false;
        for (u32 j = 0; ex && j < ex->n && !skip; j++)
            skip = ex->a->v[j] == k;
        if (!skip)
            jo_create_data(cx, to, k, o->slots[i]);
    }
    return true;
}

/**
 * Implement CopyDataProperties without the excluded keys; false on exception.
 * @param cx (JSContext*)
 * @param to (JSObject*)
 * @param from (JSValue)
 * @param ex (const JList*)
 * @return (bool)
 */
bool jo_copy_props(JSContext* cx, JSObject* to, JSValue from, const JList* ex) {
    if (js_is_nullish(from))
        return true;
    JSValue src = js_to_object(cx, from);
    if (src == JS_EXCEPTION)
        return false;
    JSObject* o = as_obj(src);
    JList keys  = {0};
    if (copy_plain(cx, to, o, ex))
        return true;
    if (!jo_own_keys(cx, o, &keys))
        return false;
    for (u32 i = 0; i < keys.n; i++) {
        PropKey k = keys.a->v[i];
        bool skip = false;
        for (u32 j = 0; ex && j < ex->n; j++)
            if (ex->a->v[j] == k) {
                skip = true;
                break;
            }
        if (skip)
            continue;
        PropDesc d;
        int r = jo_get_own(cx, o, k, &d);
        if (r < 0)
            return false;
        if (!r || !(d.flags & PA_E))
            continue;
        JSValue v = d.value;
        if ((d.flags & PA_ACC) || (o->h.flags & OF_EXOTIC))
            v = jo_get(cx, o, k, src);
        if (v == JS_EXCEPTION || !jo_create_data(cx, to, k, v))
            return false;
    }
    return true;
}

/**
 * Create a wrapper object such as Number or String around a primitive.
 * @param cx (JSContext*)
 * @param c (ObjClass)
 * @param v (JSValue)
 * @param proto (JSValue)
 * @return (JSValue)
 */
JSValue jo_wrap_primitive(JSContext* cx, ObjClass c, JSValue v, JSValue proto) {
    JSBoxObj* b = (JSBoxObj*)jo_new_class(cx, c, sizeof(JSBoxObj), proto);
    b->v        = v;
    return vcell(b);
}

/**
 * Implement ToPropertyKey; false on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param out (PropKey*)
 * @return (bool)
 */
bool jv_to_key(JSContext* cx, JSValue v, PropKey* out) {
    if (js_is_int(v) && js_as_int(v) >= 0) {
        *out = v;
        return true;
    }
    if (js_is_cell(v)) {
        if (vptr(v)->type == T_STRING) {
            *out = jstr_to_key(cx->rt, as_str(v));
            return true;
        }
        if (vptr(v)->type == T_SYMBOL) {
            *out = v;
            return true;
        }
        if (vptr(v)->type == T_OBJECT) {
            v = jv_to_primitive(cx, v, 2);
            return v != JS_EXCEPTION && jv_to_key(cx, v, out);
        }
    }
    if (js_is_double(v)) {
        f64 d = js_as_double(v);
        if (d >= 0 && d < 4294967295.0 && d == (f64)(u32)d) {
            *out = KEY_INDEX((u32)d);
            return true;
        }
    }
    v = jv_to_str(cx, v);
    if (v == JS_EXCEPTION)
        return false;
    *out = jstr_to_key(cx->rt, as_str(v));
    return true;
}

/**
 * Return the prototype object that a primitive other than undefined and null looks up in.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue proto_of_primitive(JSContext* cx, JSValue v) {
    if (js_is_number(v))
        return cx->in[I_NumberPrototype];
    if (js_is_bool(v))
        return cx->in[I_BooleanPrototype];
    switch (vptr(v)->type) {
    case T_STRING:
        return cx->in[I_StringPrototype];
    case T_SYMBOL:
        return cx->in[I_SymbolPrototype];
    default:
        return cx->in[I_BigIntPrototype];
    }
}

/**
 * Get a property of any value; TypeError for undefined and null.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param k (PropKey)
 * @return (JSValue)
 */
JSValue jv_get(JSContext* cx, JSValue v, PropKey k) {
    if (v_obj(v))
        return get_from(cx, as_obj(v), k, v);
    if (js_is_nullish(v) && k == cx->rt->atoms[SYM_iterator])
        return jerr_type(cx, "%s is not iterable (cannot read property Symbol(Symbol.iterator))",
                         js_is_null(v) ? "object null" : "undefined");
    if (js_is_nullish(v))
        return jerr_key(cx, JS_TYPE_ERROR,
                        js_is_null(v) ? "Cannot read properties of null (reading '%s')"
                                      : "Cannot read properties of undefined (reading '%s')",
                        k);
    if (v_str(v)) {
        JSString* s = as_str(v);
        if (key_is_index(k)) {
            if ((u32)k < jstr_len(s)) {
                jstr_flat(cx->rt, s);
                return jstr_char(cx->rt, jstr_at(s, (u32)k));
            }
        } else if (k == AK(length))
            return js_int((i32)jstr_len(s));
    }
    JSValue p = proto_of_primitive(cx, v);
    return v_obj(p) ? get_from(cx, as_obj(p), k, v) : JS_UNDEFINED;
}

/**
 * Throw the TypeError that says why strict code could not set a property; always -1.
 * @param cx (JSContext*)
 * @param base (JSValue)
 * @param k (PropKey)
 * @return (int)
 */
static int set_refused(JSContext* cx, JSValue base, PropKey k) {
    JSObject* o = as_obj(base);
    PropDesc d;
    int r       = 0;
    JSObject* h = o;
    for (int depth = 0; depth < 1000 && h->h.cls != C_PROXY; depth++) {
        r = jo_get_own(cx, h, k, &d);
        if (r)
            break;
        JSValue p = jo_get_proto(cx, h);
        if (!v_obj(p))
            break;
        h = as_obj(p);
    }
    if (cx->rt->has_exc)
        return -1;
    Buf b = {0}, kb = {0};
    jv_describe(cx, base, &b);
    if (key_is_symbol(k)) {
        buf_puts(&kb, S("Symbol("));
        if (v_str(as_sym(k)->desc))
            jstr_to_buf(cx->rt, as_str(as_sym(k)->desc), &kb);
        buf_putc(&kb, ')');
    } else
        jstr_to_buf(cx->rt, as_str(key_to_value(cx->rt, k)), &kb);
    if (r > 0 && (d.flags & PA_ACC))
        jerr_type(cx, "Cannot set property " STR_FMT " of " STR_FMT " which has only a getter",
                  STR_ARG(buf_str(&kb)), STR_ARG(buf_str(&b)));
    else if (r > 0 && !(d.flags & PA_W))
        jerr_type(cx, "Cannot assign to read only property '" STR_FMT "' of object '" STR_FMT "'",
                  STR_ARG(buf_str(&kb)), STR_ARG(buf_str(&b)));
    else if (h->h.cls == C_PROXY)
        jerr_type(cx, "'set' on proxy: trap returned falsish for property '" STR_FMT "'",
                  STR_ARG(buf_str(&kb)));
    else
        jerr_type(cx, "Cannot add property " STR_FMT ", object is not extensible",
                  STR_ARG(buf_str(&kb)));
    buf_free(&b);
    buf_free(&kb);
    return -1;
}

/**
 * Set a property of any value: 1, 0 when refused (strict: throws), -1 on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param k (PropKey)
 * @param val (JSValue)
 * @param strict (bool)
 * @return (int)
 */
int jv_set(JSContext* cx, JSValue v, PropKey k, JSValue val, bool strict) {
    if (v_obj(v)) {
        int r = set_from(cx, as_obj(v), k, val, v);
        return r == 0 && strict ? set_refused(cx, v, k) : r;
    }
    if (js_is_nullish(v)) {
        jerr_key(cx, JS_TYPE_ERROR,
                 js_is_null(v) ? "Cannot set properties of null (setting '%s')"
                               : "Cannot set properties of undefined (setting '%s')",
                 k);
        return -1;
    }
    int r = 0;
    if (!(v_str(v) && (k == AK(length) || (key_is_index(k) && (u32)k < jstr_len(as_str(v)))))) {
        JSValue p = proto_of_primitive(cx, v);
        if (v_obj(p))
            r = set_from(cx, as_obj(p), k, val, v);
        if (r == 0 && strict) {
            Buf b = {0}, kb = {0};
            if (v_str(v))
                jstr_to_buf(cx->rt, as_str(v), &b);
            else
                jv_describe(cx, v, &b);
            if (key_is_symbol(k))
                buf_puts(&kb, S("Symbol()"));
            else
                jstr_to_buf(cx->rt, as_str(key_to_value(cx->rt, k)), &kb);
            const char* t = js_is_number(v) ? "number"
                            : js_is_bool(v) ? "boolean"
                            : v_str(v)      ? "string"
                                            : "symbol";
            jerr_type(cx, "Cannot create property '" STR_FMT "' on %s '" STR_FMT "'",
                      STR_ARG(buf_str(&kb)), t, STR_ARG(buf_str(&b)));
            buf_free(&b);
            buf_free(&kb);
            return -1;
        }
        return r;
    }
    if (strict) {
        Buf b = {0};
        jstr_to_buf(cx->rt, as_str(key_to_value(cx->rt, k)), &b);
        jerr_type(cx, "Cannot assign to read only property '" STR_FMT "' of string '" STR_FMT "'",
                  STR_ARG(buf_str(&b)), STR_ARG(js_str_atomic(cx, v)));
        buf_free(&b);
        return -1;
    }
    return 0;
}

/**
 * Implement GetMethod: a function, undefined when nullish, TypeError when not callable.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param k (PropKey)
 * @return (JSValue)
 */
JSValue jv_get_method(JSContext* cx, JSValue v, PropKey k) {
    JSValue f = TRY(jv_get(cx, v, k));
    if (js_is_nullish(f))
        return JS_UNDEFINED;
    if (!jv_is_callable(f))
        return jerr_value(cx, JS_TYPE_ERROR, "%s is not a function", f);
    return f;
}

/**
 * Implement Invoke: call the method k of a value.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param k (PropKey)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
JSValue jv_invoke(JSContext* cx, JSValue v, PropKey k, int argc, const JSValue* argv) {
    JSValue f = TRY(jv_get(cx, v, k));
    if (!jv_is_callable(f))
        return jerr_key(cx, JS_TYPE_ERROR, "%s is not a function", k);
    return jv_call(cx, f, v, argc, argv);
}

/**
 * Implement [[GetOwnProperty]] of String objects.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (PropDesc*)
 * @return (int)
 */
static int strobj_get_own(JSContext* cx, JSObject* o, PropKey k, PropDesc* d) {
    JSString* s = as_str(((JSBoxObj*)o)->v);
    if (key_is_index(k) && (u32)k < jstr_len(s)) {
        jstr_flat(cx->rt, s);
        fill_desc(d, jstr_char(cx->rt, jstr_at(s, (u32)k)), PA_E);
        return 1;
    }
    if (k == AK(length)) {
        fill_desc(d, js_int((i32)jstr_len(s)), 0);
        return 1;
    }
    return jo_ordinary_get_own(cx, o, k, d);
}

/**
 * Tell whether a key is the length or a character of a String object.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (bool)
 */
static bool strobj_owns(JSContext* cx, JSObject* o, PropKey k) {
    return k == AK(length) || (key_is_index(k) && (u32)k < jstr_len(as_str(((JSBoxObj*)o)->v)));
}

/**
 * Implement [[DefineOwnProperty]] of String objects.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (const PropDesc*)
 * @return (int)
 */
static int strobj_define(JSContext* cx, JSObject* o, PropKey k, const PropDesc* d) {
    if (!strobj_owns(cx, o, k))
        return jo_ordinary_define(cx, o, k, d);
    PropDesc cur;
    strobj_get_own(cx, o, k, &cur);
    return jo_compatible_desc(true, d, &cur);
}

/**
 * Implement [[Delete]] of String objects.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (int)
 */
static int strobj_del(JSContext* cx, JSObject* o, PropKey k) {
    return strobj_owns(cx, o, k) ? 0 : jo_ordinary_delete(cx, o, k);
}

/**
 * Implement [[OwnPropertyKeys]] of String objects: characters come first.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param out (JList*)
 * @return (bool)
 */
static bool strobj_keys(JSContext* cx, JSObject* o, JList* out) {
    u32 n = jstr_len(as_str(((JSBoxObj*)o)->v));
    for (u32 i = 0; i < n; i++)
        jlist_push(cx, out, KEY_INDEX(i));
    own_index_keys(cx, o, out);
    jlist_push(cx, out, AK(length));
    own_named_keys(cx, o, out);
    return true;
}

static const ExoticOps string_ops = {
    .get_own = strobj_get_own, .define = strobj_define, .del = strobj_del, .own_keys = strobj_keys};

/**
 * Return the parameter that a mapped arguments index stands for, or NULL.
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (JSValue*)
 */
static JSValue* args_slot(JSObject* o, PropKey k) {
    JSBoxObj* b = (JSBoxObj*)o;
    if (!key_is_index(k) || !b->v2)
        return NULL;
    ValArray* m = (ValArray*)vptr(b->v2);
    if ((u32)k >= m->h.aux || !m->v[(u32)k])
        return NULL;
    return &((Env*)vptr(b->v))->v[js_as_int(m->v[(u32)k])];
}

/**
 * Cut the link between a mapped index and its parameter.
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (void)
 */
static void args_unmap(JSObject* o, PropKey k) {
    ((ValArray*)vptr(((JSBoxObj*)o)->v2))->v[(u32)k] = JS_EMPTY;
}

/**
 * Implement [[GetOwnProperty]] of mapped arguments objects.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (PropDesc*)
 * @return (int)
 */
static int args_get_own(JSContext* cx, JSObject* o, PropKey k, PropDesc* d) {
    int r = jo_ordinary_get_own(cx, o, k, d);
    JSValue* s;
    if (r > 0 && (s = args_slot(o, k)))
        d->value = *s;
    return r;
}

/**
 * Implement [[DefineOwnProperty]] of mapped arguments objects.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (const PropDesc*)
 * @return (int)
 */
static int args_define(JSContext* cx, JSObject* o, PropKey k, const PropDesc* d) {
    JSValue* s = args_slot(o, k);
    if (!s)
        return jo_ordinary_define(cx, o, k, d);
    PropDesc nd = *d;
    if (!PD_IS_ACC(d) && !(d->flags & PD_HAS_VALUE) && (d->flags & PD_HAS_W) &&
        !(d->flags & PA_W)) {
        nd.value = *s;
        nd.flags |= PD_HAS_VALUE;
    }
    int r = jo_ordinary_define(cx, o, k, &nd);
    if (r <= 0)
        return r;
    if (PD_IS_ACC(d))
        args_unmap(o, k);
    else {
        if (d->flags & PD_HAS_VALUE)
            *args_slot(o, k) = d->value;
        if ((d->flags & PD_HAS_W) && !(d->flags & PA_W))
            args_unmap(o, k);
    }
    return 1;
}

/**
 * Implement [[Set]] of mapped arguments objects, which writes the parameter too.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param v (JSValue)
 * @param receiver (JSValue)
 * @return (int)
 */
static int args_set(JSContext* cx, JSObject* o, PropKey k, JSValue v, JSValue receiver) {
    JSValue* s = receiver == vcell(o) ? args_slot(o, k) : NULL;
    if (s)
        *s = v;
    return jo_ordinary_set(cx, o, k, v, receiver);
}

/**
 * Implement [[Delete]] of mapped arguments objects.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (int)
 */
static int args_del(JSContext* cx, JSObject* o, PropKey k) {
    int r = jo_ordinary_delete(cx, o, k);
    if (r > 0 && args_slot(o, k))
        args_unmap(o, k);
    return r;
}

static const ExoticOps args_ops = {
    .get_own = args_get_own, .define = args_define, .set = args_set, .del = args_del};

/**
 * Mark the two values of a box object.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void trace_box(JSTracer* t, JSObject* o) {
    gc_mark_value(t, ((JSBoxObj*)o)->v);
    gc_mark_value(t, ((JSBoxObj*)o)->v2);
}

/**
 * Mark the code, environment, home object and field initializer of a function.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void trace_fn(JSTracer* t, JSObject* o) {
    JSFunction* f = (JSFunction*)o;
    gc_mark_cell(t, f->code);
    gc_mark_cell(t, f->env);
    gc_mark_cell(t, f->home);
    gc_mark_value(t, f->fields);
}

/**
 * Mark the realm and captured values of a native function.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void trace_native(JSTracer* t, JSObject* o) {
    gc_mark_cell(t, ((JSNativeFn*)o)->cx);
    gc_mark_cell(t, ((JSNativeFn*)o)->caps);
}

/**
 * Mark the target, this value and arguments of a bound function.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void trace_bound(JSTracer* t, JSObject* o) {
    JSBound* b = (JSBound*)o;
    gc_mark_value(t, b->target);
    gc_mark_value(t, b->this_val);
    gc_mark_cell(t, b->args);
}

/**
 * Mark the coroutine and request queue of a generator.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void trace_gen(JSTracer* t, JSObject* o) {
    gc_mark_cell(t, ((JSGenerator*)o)->co);
    gc_mark_cell(t, ((JSGenerator*)o)->queue);
}

/**
 * Mark the result and pending reactions of a promise.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void trace_promise(JSTracer* t, JSObject* o) {
    gc_mark_value(t, ((JSPromise*)o)->result);
    gc_mark_cell(t, ((JSPromise*)o)->reactions);
}

/**
 * Mark the table of a Map or Set.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void trace_map(JSTracer* t, JSObject* o) { gc_mark_cell(t, ((JSMap*)o)->t); }

/**
 * Register a weak map; its entries are looked at after marking.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void trace_weakmap(JSTracer* t, JSObject* o) { vec_push(&t->weakmaps, (JSWeakMap*)o); }

/**
 * Free the entries of a WeakMap or WeakSet.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @return (void)
 */
static void free_weakmap(JSRuntime* rt, JSObject* o) { free(((JSWeakMap*)o)->e); }

/**
 * Register a WeakRef, to be cleared after marking if its target is dead.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void trace_weakref(JSTracer* t, JSObject* o) { vec_push(&t->weakrefs, (JSBoxObj*)o); }

/**
 * Mark the callback and held values of a FinalizationRegistry, but not its targets.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void trace_finreg(JSTracer* t, JSObject* o) {
    JSBoxObj* b = (JSBoxObj*)o;
    gc_mark_value(t, b->v2);
    gc_mark_cell(t, b->data);
    if (b->v) {
        ValArray* a = (ValArray*)vptr(b->v);
        gc_mark_weak_holder(t, a);
        for (u32 i = 0; i < b->pos; i += 3)
            gc_mark_value(t, a->v[i + 1]);
    }
    vec_push(&t->finregs, b);
}

/**
 * Mark the source, flags, owner and group names of a RegExp.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void trace_regexp(JSTracer* t, JSObject* o) {
    gc_mark_value(t, ((JSRegExp*)o)->source);
    gc_mark_value(t, ((JSRegExp*)o)->flags);
    gc_mark_value(t, ((JSRegExp*)o)->owner);
    gc_mark_cell(t, ((JSRegExp*)o)->cx);
    gc_mark_cell(t, ((JSRegExp*)o)->names);
}

/**
 * Free the compiled pattern unless it belongs to another RegExp.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @return (void)
 */
static void free_regexp(JSRuntime* rt, JSObject* o) {
    if (((JSRegExp*)o)->re && !((JSRegExp*)o)->owner)
        re_free(((JSRegExp*)o)->re);
}

/**
 * Mark the target and handler of a proxy.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void trace_proxy(JSTracer* t, JSObject* o) {
    gc_mark_value(t, ((JSProxy*)o)->target);
    gc_mark_value(t, ((JSProxy*)o)->handler);
}

ClassInfo js_classes[C_COUNT] = {
    [C_OBJECT]                 = {"Object", 0, 0, 0},
    [C_ARRAY]                  = {"Array", 0, 0, 0},
    [C_FUNCTION]               = {"Function", trace_fn, 0, 0},
    [C_NATIVE]                 = {"Function", trace_native, 0, 0},
    [C_BOUND]                  = {"Function", trace_bound, 0, 0},
    [C_ERROR]                  = {"Error", trace_box, 0, 0},
    [C_BOOLEAN]                = {"Boolean", trace_box, 0, 0},
    [C_NUMBER]                 = {"Number", trace_box, 0, 0},
    [C_STRING]                 = {"String", trace_box, 0, &string_ops},
    [C_SYMBOL]                 = {"Symbol", trace_box, 0, 0},
    [C_BIGINT]                 = {"BigInt", trace_box, 0, 0},
    [C_ARGUMENTS]              = {"Arguments", trace_box, 0, 0},
    [C_MAPPED_ARGS]            = {"Arguments", trace_box, 0, &args_ops},
    [C_DATE]                   = {"Date", trace_box, 0, 0},
    [C_REGEXP]                 = {"RegExp", trace_regexp, free_regexp, 0},
    [C_MAP]                    = {"Map", trace_map, 0, 0},
    [C_SET]                    = {"Set", trace_map, 0, 0},
    [C_WEAKMAP]                = {"WeakMap", trace_weakmap, free_weakmap, 0},
    [C_WEAKSET]                = {"WeakSet", trace_weakmap, free_weakmap, 0},
    [C_WEAKREF]                = {"WeakRef", trace_weakref, 0, 0},
    [C_FINREG]                 = {"FinalizationRegistry", trace_finreg, 0, 0},
    [C_ARRAY_ITER]             = {"Array Iterator", trace_box, 0, 0},
    [C_MAP_ITER]               = {"Map Iterator", trace_box, 0, 0},
    [C_SET_ITER]               = {"Set Iterator", trace_box, 0, 0},
    [C_STRING_ITER]            = {"String Iterator", trace_box, 0, 0},
    [C_REGEXP_ITER]            = {"RegExp String Iterator", trace_box, 0, 0},
    [C_ASYNC_FROM_SYNC]        = {"Async-from-Sync Iterator", trace_box, 0, 0},
    [C_WRAP_ITER]              = {"Iterator", trace_box, 0, 0},
    [C_ITER_HELPER]            = {"Iterator Helper", trace_box, 0, 0},
    [C_GENERATOR]              = {"Generator", trace_gen, 0, 0},
    [C_ASYNC_GENERATOR]        = {"AsyncGenerator", trace_gen, 0, 0},
    [C_PROMISE]                = {"Promise", trace_promise, 0, 0},
    [C_PROXY]                  = {"Proxy", trace_proxy, 0, 0},
    [C_NAMESPACE]              = {"Module", trace_box, 0, 0},
    [C_ARRAYBUFFER]            = {"ArrayBuffer", 0, 0, 0},
    [C_SHARED_ARRAYBUFFER]     = {"SharedArrayBuffer", 0, 0, 0},
    [C_TYPEDARRAY]             = {"TypedArray", 0, 0, 0},
    [C_DATAVIEW]               = {"DataView", 0, 0, 0},
    [C_HOST]                   = {"Object", 0, 0, 0},
    [C_FORIN]                  = {"Object", trace_box, 0, 0},
    [C_DISPOSABLE_STACK]       = {"DisposableStack", trace_box, 0, 0},
    [C_ASYNC_DISPOSABLE_STACK] = {"AsyncDisposableStack", trace_box, 0, 0},
    [C_CALLSITE]               = {"Object", trace_box, 0, 0},
    [C_INTL]                   = {"Object", trace_box, 0, 0},
    [C_TEMPORAL]               = {"Object", trace_box, 0, 0},
};
