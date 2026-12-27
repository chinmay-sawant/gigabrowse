#include "internal.h"

/**
 * Hash a property key by address or index.
 * @param k (PropKey)
 * @return (u32)
 */
static inline u32 key_hash(PropKey k) { return (u32)((k >> 4) * 0x9E3779B1u); }

static void table_rehash(PropTable* t);

/**
 * Make a table with a copy of n packed properties and room for cap; hashed above 8.
 * @param rt (JSRuntime*)
 * @param src (const u64*)
 * @param n (u32)
 * @param cap (u32)
 * @return (PropTable*)
 */
static PropTable* table_new(JSRuntime* rt, const u64* src, u32 n, u32 cap) {
    PropTable* t = gc_alloc(rt, sizeof(PropTable), T_PROPTABLE);
    t->cap       = MAX(cap, 4u);
    t->props     = xmalloc((size_t)t->cap * 8);
    if (n)
        memcpy(t->props, src, (size_t)n * 8);
    t->count = n;
    if (t->cap > 8)
        table_rehash(t);
    return t;
}

/**
 * Enter property i in the hash, which must have a free slot.
 * @param t (PropTable*)
 * @param i (u32)
 * @return (void)
 */
static void table_hash_put(PropTable* t, u32 i) {
    u32 b = key_hash(PROP_KEY(t->props[i])) & (t->hashcap - 1);
    while (t->hash[b])
        b = (b + 1) & (t->hashcap - 1);
    t->hash[b] = i + 1;
}

/**
 * Rebuild the hash for the present capacity, skipping deleted properties.
 * @param t (PropTable*)
 * @return (void)
 */
static void table_rehash(PropTable* t) {
    u32 c = 16;
    while (c < t->cap * 2)
        c *= 2;
    free(t->hash);
    t->hash    = xcalloc(c, 4);
    t->hashcap = c;
    for (u32 i = 0; i < t->count; i++)
        if (PROP_KEY(t->props[i]))
            table_hash_put(t, i);
}

/**
 * Append a packed property, growing the table and its hash when full.
 * @param rt (JSRuntime*)
 * @param t (PropTable*)
 * @param prop (u64)
 * @return (void)
 */
static void table_push(JSRuntime* rt, PropTable* t, u64 prop) {
    if (t->count == t->cap) {
        t->cap *= 2;
        t->props = xreallocarray(t->props, t->cap, 8);
        gc_external(rt, (ptrdiff_t)t->cap * 8);
        t->props[t->count++] = prop;
        if (t->cap > 8)
            table_rehash(t);
        return;
    }
    t->props[t->count++] = prop;
    if (t->hash)
        table_hash_put(t, t->count - 1);
}

/**
 * Return the slot of a named property and its attributes, or -1 when absent.
 * @param s (const Shape*)
 * @param k (PropKey)
 * @param attrs (u32*)
 * @return (i32)
 */
i32 jshape_find(const Shape* s, PropKey k, u32* attrs) {
    const PropTable* t = s->table;
    if (!t)
        return -1;
    if (!t->hash) {
        for (u32 i = 0; i < s->n; i++)
            if (PROP_KEY(t->props[i]) == k) {
                *attrs = PROP_ATTRS(t->props[i]);
                return (i32)i;
            }
        return -1;
    }
    for (u32 b = key_hash(k) & (t->hashcap - 1); t->hash[b]; b = (b + 1) & (t->hashcap - 1)) {
        u32 i = t->hash[b] - 1;
        if (PROP_KEY(t->props[i]) == k) {
            if (i >= s->n)
                return -1;
            *attrs = PROP_ATTRS(t->props[i]);
            return (i32)i;
        }
    }
    return -1;
}

/**
 * Hash a transition: parent shape and packed property (or root key).
 * @param parent (const void*)
 * @param key (u64)
 * @return (u32)
 */
static u32 trans_hash(const void* parent, u64 key) {
    return (u32)((((u64)(uintptr_t)parent >> 4) * 31 ^ (key >> 4) ^ key >> 56) *
                     0x9E3779B97F4A7C15ull >>
                 32);
}

#define EXO_ROOT ((u64)1 << 60)
#define TYPED_ROOT ((u64)1 << 61)

/**
 * Return the key a shape is filed under: its last property, or for roots proto and kind.
 * @param s (const Shape*)
 * @return (u64)
 */
static u64 trans_key(const Shape* s) {
    return s->parent ? s->last
                     : s->proto | (s->h.flags & SHAPE_EXO ? EXO_ROOT : 0) |
                           (s->h.flags & SHAPE_TYPED ? TYPED_ROOT : 0);
}

/**
 * Return the table slot of a transition; it holds NULL when there is no such shape yet.
 * @param rt (JSRuntime*)
 * @param parent (Shape*)
 * @param key (u64)
 * @return (Shape**)
 */
static Shape** trans_slot(JSRuntime* rt, Shape* parent, u64 key) {
    u32 i = trans_hash(parent, key) & (rt->trans_cap - 1);
    for (;; i = (i + 1) & (rt->trans_cap - 1)) {
        Shape* c = rt->trans[i].child;
        if (!c || (c->parent == parent && trans_key(c) == key))
            return &rt->trans[i].child;
    }
}

/**
 * Resize the transition table to its contents, dropping dead shapes when only_marked.
 * @param rt (JSRuntime*)
 * @param only_marked (bool)
 * @return (void)
 */
static void trans_rebuild(JSRuntime* rt, bool only_marked) {
    TransEnt* old = rt->trans;
    u32 oc = rt->trans_cap, live = 0;
    for (u32 i = 0; i < oc; i++)
        if (old[i].child && (!only_marked || gc_is_marked(rt, old[i].child)))
            live++;
    u32 nc = 1024;
    while (nc < live * 3)
        nc *= 2;
    rt->trans     = xcalloc(nc, sizeof(TransEnt));
    rt->trans_cap = nc;
    rt->trans_n   = live;
    for (u32 i = 0; i < oc; i++) {
        Shape* c = old[i].child;
        if (c && (!only_marked || gc_is_marked(rt, c)))
            *trans_slot(rt, c->parent, trans_key(c)) = c;
    }
    free(old);
}

/**
 * Drop the transitions to shapes the collection did not reach; call before sweeping.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void jshape_sweep(JSRuntime* rt) { trans_rebuild(rt, true); }

/**
 * File a new shape in the transition table, growing it when half full.
 * @param rt (JSRuntime*)
 * @param s (Shape*)
 * @return (void)
 */
static void trans_add(JSRuntime* rt, Shape* s) {
    if (rt->trans_n * 2 >= rt->trans_cap)
        trans_rebuild(rt, false);
    *trans_slot(rt, s->parent, trans_key(s)) = s;
    rt->trans_n++;
}

/**
 * Return the shared empty shape of ordinary objects with this prototype.
 * @param rt (JSRuntime*)
 * @param proto (JSValue)
 * @return (Shape*)
 */
Shape* jshape_root(JSRuntime* rt, JSValue proto) { return jshape_root_x(rt, proto, false); }

/**
 * Return the empty shape for a prototype; exotic 0 ordinary, 1 arrays and exotic, 2 typed arrays.
 * @param rt (JSRuntime*)
 * @param proto (JSValue)
 * @param exotic (int)
 * @return (Shape*)
 */
Shape* jshape_root_x(JSRuntime* rt, JSValue proto, int exotic) {
    if (!rt->trans_cap)
        trans_rebuild(rt, false);
    Shape* s = *trans_slot(rt, NULL, proto | (exotic == 2 ? TYPED_ROOT : exotic ? EXO_ROOT : 0));
    if (s)
        return s;
    s        = gc_alloc(rt, sizeof(Shape), T_SHAPE);
    s->proto = proto;
    if (exotic)
        s->h.flags = exotic == 2 ? SHAPE_TYPED : SHAPE_EXO;
    if (v_obj(proto))
        vptr(proto)->flags |= OF_ISPROTO;
    trans_add(rt, s);
    return s;
}

/**
 * Return the shared shape with one more property in the next slot; the key must be absent.
 * @param rt (JSRuntime*)
 * @param s (Shape*)
 * @param k (PropKey)
 * @param attrs (u32)
 * @return (Shape*)
 */
Shape* jshape_add(JSRuntime* rt, Shape* s, PropKey k, u32 attrs) {
    u64 prop = PROP_MAKE(k, attrs);
    Shape* c = *trans_slot(rt, s, prop);
    if (c)
        return c;
    PropTable* t = s->table;
    if (!t || t->count != s->n)
        t = table_new(rt, t ? t->props : NULL, s->n, s->n + 4);
    c = gc_alloc(rt, sizeof(Shape), T_SHAPE);
    table_push(rt, t, prop);
    c->n      = s->n + 1;
    c->proto  = s->proto;
    c->parent = s;
    c->table  = t;
    c->last   = prop;
    trans_add(rt, c);
    return c;
}

/**
 * Have the caches of a function match no epoch.
 * @param ud (void*)
 * @param cell (void*) a FnCode
 * @return (void)
 */
static void forget_epoch(void* ud, void* cell) {
    FnCode* c = cell;
    UNUSED(ud);
    for (u32 i = 0; i < c->nics; i++)
        c->ics[i].epoch = 0;
}

/**
 * Invalidate all that was learned about prototypes. After 2^32 times, which a script reaches within
 * minutes, the numbers begin again, and no cache may still hold one of the first round.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void jshape_new_epoch(JSRuntime* rt) {
    if (LIKELY(++rt->epoch))
        return;
    rt->epoch = 1;
    gc_each(rt, T_CODE, forget_epoch, NULL);
    memset(rt->lookup, 0, LOOKUP_CACHE * sizeof(LookupEnt));
    for (JSContext* cx = rt->contexts; cx; cx = cx->next_ctx)
        cx->iter_cache.epoch = cx->re_cache.epoch = 0;
}

/**
 * Invalidate the inline caches that look through o, if o is a prototype.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @return (void)
 */
void jshape_mutated(JSRuntime* rt, JSObject* o) {
    if (o->h.flags & OF_ISPROTO)
        jshape_new_epoch(rt);
}

/**
 * Give a dictionary object a new shape cell, so that caches on the old one cannot match.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @return (void)
 */
static void fresh_identity(JSRuntime* rt, JSObject* o) {
    Shape *s = o->shape, *n = gc_alloc(rt, sizeof(Shape), T_SHAPE);
    n->h.flags = SHAPE_DICT;
    n->n       = s->n;
    n->proto   = s->proto;
    n->table   = s->table;
    o->shape   = n;
}

/**
 * Give the object a dictionary shape of its own, to be mutated in place.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @return (void)
 */
void jshape_make_dict(JSRuntime* rt, JSObject* o) {
    Shape* s = o->shape;
    if (s->h.flags & SHAPE_DICT)
        return;
    PropTable* t = table_new(rt, s->table ? s->table->props : NULL, s->n, s->n + s->n / 2 + 4);
    Shape* n     = gc_alloc(rt, sizeof(Shape), T_SHAPE);
    n->h.flags   = SHAPE_DICT;
    n->n         = s->n;
    n->proto     = s->proto;
    n->table     = t;
    o->shape     = n;
}

/**
 * Append a property to a dictionary shape; the key must be absent.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param attrs (u32)
 * @return (void)
 */
void jshape_dict_add(JSRuntime* rt, JSObject* o, PropKey k, u32 attrs) {
    if (o->shape->dict_seen_miss)
        fresh_identity(rt, o);
    table_push(rt, o->shape->table, PROP_MAKE(k, attrs));
    o->shape->n++;
}

typedef struct Remap {
    i32 slot;
    u32 attrs;
    bool restrict_all, freeze;
    JSValue proto;
} Remap;

/**
 * Return the new attributes of property i, packed as p, under a remap.
 * @param r (const Remap*)
 * @param i (u32)
 * @param p (u64)
 * @return (u32)
 */
static u32 remap_attrs(const Remap* r, u32 i, u64 p) {
    u32 a = PROP_ATTRS(p);
    if (r->restrict_all) {
        if (vptr(PROP_KEY(p))->type == T_SYMBOL && as_sym(PROP_KEY(p))->kind == SYM_PRIVATE)
            return a;
        a &= ~(u32)PA_C;
        if (r->freeze && !(a & PA_ACC))
            a &= ~(u32)PA_W;
    } else if ((i32)i == r->slot)
        a = r->attrs;
    return a;
}

/**
 * Apply new attributes or a new prototype to an object's shape, keeping slot numbers.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @param r (const Remap*)
 * @return (void)
 */
static void remap(JSRuntime* rt, JSObject* o, const Remap* r) {
    Shape* s = o->shape;
    if (!(s->h.flags & SHAPE_DICT) && s->n <= 128) {
        Shape* n = jshape_root_x(
            rt, r->proto,
            o->h.cls == C_TYPEDARRAY ? 2 : o->h.cls == C_ARRAY || o->h.flags & OF_EXOTIC);
        for (u32 i = 0; i < s->n; i++) {
            u64 p = s->table->props[i];
            n     = jshape_add(rt, n, PROP_KEY(p), remap_attrs(r, i, p));
        }
        o->shape = n;
        return;
    }
    if (s->h.flags & SHAPE_DICT)
        fresh_identity(rt, o);
    else
        jshape_make_dict(rt, o);
    s = o->shape;
    if (s->proto != r->proto) {
        s->proto = r->proto;
        if (v_obj(r->proto))
            vptr(r->proto)->flags |= OF_ISPROTO;
    }
    for (u32 i = 0; i < s->n; i++) {
        u64 p = s->table->props[i];
        if (PROP_KEY(p))
            s->table->props[i] = PROP_MAKE(PROP_KEY(p), remap_attrs(r, i, p));
    }
}

/**
 * Change the attributes of the property in a slot.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @param slot (u32)
 * @param attrs (u32)
 * @return (void)
 */
void jshape_set_attrs(JSRuntime* rt, JSObject* o, u32 slot, u32 attrs) {
    if (PROP_ATTRS(o->shape->table->props[slot]) == attrs)
        return;
    remap(rt, o, &(Remap){.slot = (i32)slot, .attrs = attrs, .proto = o->shape->proto});
    jshape_mutated(rt, o);
}

/**
 * Make all named properties but private names non-configurable, and read-only to freeze.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @param freeze (bool)
 * @return (void)
 */
void jshape_restrict_all(JSRuntime* rt, JSObject* o, bool freeze) {
    if (!o->shape->n)
        return;
    remap(rt, o,
          &(Remap){.slot = -1, .restrict_all = true, .freeze = freeze, .proto = o->shape->proto});
    jshape_mutated(rt, o);
}

/**
 * Store a new prototype without any checks and invalidate caches that depend on it.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @param proto (JSValue)
 * @return (void)
 */
void jshape_set_proto(JSRuntime* rt, JSObject* o, JSValue proto) {
    if (o->shape->proto == proto)
        return;
    remap(rt, o, &(Remap){.slot = -1, .proto = proto});
    jshape_mutated(rt, o);
}

/**
 * Remove the property in a slot; slots of a dictionary may be renumbered.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @param slot (u32)
 * @return (void)
 */
void jshape_delete(JSRuntime* rt, JSObject* o, u32 slot) {
    Shape* s = o->shape;
    jshape_mutated(rt, o);
    if (!(s->h.flags & SHAPE_DICT) && slot == s->n - 1 && s->parent && s->parent->n == slot) {
        o->shape       = s->parent;
        o->slots[slot] = JS_EMPTY;
        return;
    }
    if (s->h.flags & SHAPE_DICT)
        fresh_identity(rt, o);
    else
        jshape_make_dict(rt, o);
    s              = o->shape;
    PropTable* t   = s->table;
    t->props[slot] = 0;
    o->slots[slot] = JS_EMPTY;
    t->holes++;
    if (t->holes > 16 && t->holes * 2 > t->count) {
        u32 w = 0;
        for (u32 i = 0; i < t->count; i++) {
            if (!t->props[i])
                continue;
            t->props[w]   = t->props[i];
            o->slots[w++] = o->slots[i];
        }
        for (u32 i = w; i < t->count; i++)
            o->slots[i] = JS_EMPTY;
        s->n = t->count = w;
        t->holes        = 0;
        table_rehash(t);
    }
}

/**
 * Whether for-in visits a property.
 * @param p (u64) packed property
 * @return (bool)
 */
static bool enumerable_name(u64 p) {
    return PROP_ATTRS(p) & PA_E && PROP_KEY(p) && vptr(PROP_KEY(p))->type == T_STRING;
}

/**
 * List the enumerable string keys of a shape that is no dictionary, and remember them for it.
 * @param rt (JSRuntime*)
 * @param s (const Shape*)
 * @return (ValArray*)
 */
ValArray* jshape_names(JSRuntime* rt, const Shape* s) {
    PropTable* t = s->table;
    if (t && t->names && t->names_n == s->n)
        return t->names;
    u32 n = 0, k = 0;
    for (u32 i = 0; i < s->n; i++)
        n += enumerable_name(t->props[i]);
    ValArray* a = valarray_new(rt, n);
    for (u32 i = 0; i < s->n; i++)
        if (enumerable_name(t->props[i]))
            a->v[k++] = PROP_KEY(t->props[i]);
    if (t) {
        t->names   = a;
        t->names_n = s->n;
    }
    return a;
}
