#include "internal.h"

#define H_NONE 0xFFFFFFFFu

/**
 * Make an empty table; storage is allocated at the first insertion.
 * @param rt (JSRuntime*)
 * @return (HashTab*)
 */
HashTab* hash_new(JSRuntime* rt) { return gc_alloc(rt, sizeof(HashTab), T_HASH); }

/**
 * Spread the bits of a word over a hash.
 * @param h (u64)
 * @return (u32)
 */
static inline u32 mix_key(u64 h) { return (u32)(h * 0x9E3779B97F4A7C15ull >> 32); }

/**
 * Hash a key by SameValueZero, replacing *k by the one representation of its number.
 * @param rt (JSRuntime*)
 * @param k (JSValue*)
 * @return (u32)
 */
static inline u32 value_hash(JSRuntime* rt, JSValue* k) {
    JSValue v = *k;
    if (LIKELY(js_is_int(v)))
        return mix_key(v);
    if (js_is_double(v)) {
        v  = js_number(js_as_double(v));
        *k = v;
    }
    if (v == js_number(-0.0))
        *k = v = js_int(0);
    u64 h = v;
    if (js_is_cell(v)) {
        if (vptr(v)->type == T_STRING)
            return jstr_hash(rt, as_str(v));
        if (vptr(v)->type == T_BIGINT) {
            h = as_big(v)->n;
            for (u32 i = 0; i < as_big(v)->n; i++)
                h = h * 31 + as_big(v)->d[i];
        } else if (vptr(v)->type == T_OBJECT && vptr(v)->flags2 & OF2_IDENTITY)
            h = as_host(v)->identity;
        else
            h >>= 4;
    }
    return mix_key(h);
}

/**
 * Return the live entry of a key that value_hash has normalized, or NULL.
 * @param t (const HashTab*)
 * @param k (JSValue)
 * @param h (u32)
 * @return (HashEnt*)
 */
static inline HashEnt* find_hashed(const HashTab* t, JSValue k, u32 h) {
    if (!t->nbuckets)
        return NULL;
    bool deep = js_is_cell(k) && (vptr(k)->type != T_OBJECT || vptr(k)->flags2 & OF2_IDENTITY);
    for (u32 i = t->buckets[h & (t->nbuckets - 1)]; i != H_NONE; i = t->e[i].next) {
        HashEnt* e = &t->e[i];
        if (e->key == k)
            return e;
        if (deep && e->hash == h && js_is_cell(e->key) && jv_strict_eq(e->key, k))
            return e;
    }
    return NULL;
}

/**
 * Return the live entry of a key, or NULL; the pointer is stale after the next insertion.
 * @param rt (JSRuntime*)
 * @param t (HashTab*)
 * @param k (JSValue)
 * @return (HashEnt*)
 */
HashEnt* hash_find(JSRuntime* rt, HashTab* t, JSValue k) {
    u32 h = value_hash(rt, &k);
    return find_hashed(t, k, h);
}

/**
 * Return the value of a key, or JS_EMPTY when absent; the table may be NULL.
 * @param rt (JSRuntime*)
 * @param t (HashTab*)
 * @param k (JSValue)
 * @return (JSValue)
 */
JSValue hash_get(JSRuntime* rt, HashTab* t, JSValue k) {
    HashEnt* e = t ? hash_find(rt, t, k) : NULL;
    return e ? e->val : JS_EMPTY;
}

/**
 * Move live entries to a new table; the old one keeps a position map for running iterators.
 * @param rt (JSRuntime*)
 * @param t (HashTab*)
 * @return (HashTab*)
 */
static HashTab* rebuild(JSRuntime* rt, HashTab* t) {
    HashTab* n = hash_new(rt);
    u32 cap    = 8;
    while (cap < t->n * 2)
        cap *= 2;
    n->e        = xmalloc((size_t)cap * sizeof(HashEnt));
    n->cap      = cap;
    n->nbuckets = cap;
    n->buckets  = xmalloc((size_t)cap * 4);
    memset(n->buckets, 0xFF, (size_t)cap * 4);
    gc_external(rt, (ptrdiff_t)(cap * (sizeof(HashEnt) + 4)));
    if (t->used)
        t->remap = xmalloc((size_t)t->used * 4);
    for (u32 i = 0; i < t->used; i++) {
        t->remap[i] = n->used;
        if (!t->e[i].key)
            continue;
        HashEnt* e = &n->e[n->used];
        *e         = t->e[i];
        u32* b     = &n->buckets[e->hash & (cap - 1)];
        e->next    = *b;
        *b         = n->used++;
    }
    n->n        = t->n;
    t->next_tab = n;
    free(t->e);
    free(t->buckets);
    t->e        = NULL;
    t->buckets  = NULL;
    t->nbuckets = t->cap = 0;
    return n;
}

/**
 * Insert or update a key; return the table to store back, which is new after growth.
 * @param rt (JSRuntime*)
 * @param t (HashTab*)
 * @param k (JSValue)
 * @param v (JSValue)
 * @return (HashTab*)
 */
HashTab* hash_set(JSRuntime* rt, HashTab* t, JSValue k, JSValue v) {
    u32 h      = value_hash(rt, &k);
    HashEnt* e = find_hashed(t, k, h);
    if (e) {
        e->val = v;
        return t;
    }
    if (t->used == t->cap)
        t = rebuild(rt, t);
    u32* b        = &t->buckets[h & (t->nbuckets - 1)];
    t->e[t->used] = (HashEnt){k, v, *b, h};
    *b            = t->used++;
    t->n++;
    return t;
}

/**
 * Delete a key, leaving a tombstone; false when it was absent.
 * @param rt (JSRuntime*)
 * @param t (HashTab*)
 * @param k (JSValue)
 * @return (bool)
 */
bool hash_del(JSRuntime* rt, HashTab* t, JSValue k) {
    HashEnt* e = hash_find(rt, t, k);
    if (!e)
        return false;
    e->key = JS_EMPTY;
    e->val = JS_EMPTY;
    t->n--;
    return true;
}

/**
 * Return a new empty table; iterators of the old one continue there from the start.
 * @param rt (JSRuntime*)
 * @param t (HashTab*)
 * @return (HashTab*)
 */
HashTab* hash_clear(JSRuntime* rt, HashTab* t) {
    HashTab* n  = hash_new(rt);
    t->next_tab = n;
    t->cleared  = true;
    free(t->e);
    free(t->buckets);
    t->e       = NULL;
    t->buckets = NULL;
    t->n = t->used = t->cap = t->nbuckets = 0;
    return n;
}

/**
 * Return the live table behind an old one and translate an iterator position to it.
 * @param t (HashTab*)
 * @param pos (u32*)
 * @return (HashTab*)
 */
HashTab* hash_follow(HashTab* t, u32* pos) {
    while (t->next_tab) {
        if (t->cleared)
            *pos = 0;
        else
            *pos = *pos < t->used ? t->remap[*pos] : t->n;
        t = t->next_tab;
    }
    return t;
}

/**
 * Hash a cell address for the weak tables.
 * @param c (const Cell*)
 * @return (u32)
 */
static u32 whash(const Cell* c) {
    return (u32)(((u64)(uintptr_t)c >> 4) * 0x9E3779B97F4A7C15ull >> 32);
}

/**
 * Return the entry of a weak key, or NULL; also for keys that cannot be weak.
 * @param m (JSWeakMap*)
 * @param k (JSValue)
 * @return (WeakEnt*)
 */
static WeakEnt* weak_find(JSWeakMap* m, JSValue k) {
    if (!m->cap || !js_is_cell(k))
        return NULL;
    Cell* c = vptr(k);
    for (u32 i = whash(c) & (m->cap - 1); m->e[i].key; i = (i + 1) & (m->cap - 1))
        if (m->e[i].key == c)
            return &m->e[i];
    return NULL;
}

/**
 * Return the value of a weak key, or JS_EMPTY when absent.
 * @param m (JSWeakMap*)
 * @param k (JSValue)
 * @return (JSValue)
 */
JSValue weak_get(JSWeakMap* m, JSValue k) {
    WeakEnt* e = weak_find(m, k);
    return e ? e->val : JS_EMPTY;
}

/**
 * Insert or update a weak key, which must be a cell; the map does not keep it alive.
 * @param rt (JSRuntime*)
 * @param m (JSWeakMap*)
 * @param k (JSValue)
 * @param v (JSValue)
 * @return (void)
 */
void weak_set(JSRuntime* rt, JSWeakMap* m, JSValue k, JSValue v) {
    WeakEnt* e = weak_find(m, k);
    if (e) {
        e->val = v;
        return;
    }
    if ((m->used + 1) * 4 > m->cap * 3) {
        WeakEnt* old = m->e;
        u32 oc = m->cap, nc = 8;
        while (nc < (m->live + 1) * 2)
            nc *= 2;
        m->e    = xcalloc(nc, sizeof(WeakEnt));
        m->cap  = nc;
        m->used = 0;
        gc_external(rt, (ptrdiff_t)(nc * sizeof(WeakEnt)));
        for (u32 i = 0; i < oc; i++) {
            if ((uintptr_t)old[i].key <= 1)
                continue;
            u32 j = whash(old[i].key) & (nc - 1);
            while (m->e[j].key)
                j = (j + 1) & (nc - 1);
            m->e[j] = old[i];
            m->used++;
        }
        free(old);
    }
    Cell* c = vptr(k);
    c->mark |= MARK_WEAKKEY;
    u32 j = whash(c) & (m->cap - 1);
    while ((uintptr_t)m->e[j].key > 1)
        j = (j + 1) & (m->cap - 1);
    if (!m->e[j].key)
        m->used++;
    m->e[j] = (WeakEnt){c, v};
    m->live++;
}

/**
 * Delete a weak key; false when it was absent.
 * @param m (JSWeakMap*)
 * @param k (JSValue)
 * @return (bool)
 */
bool weak_del(JSWeakMap* m, JSValue k) {
    WeakEnt* e = weak_find(m, k);
    if (!e)
        return false;
    e->key = (Cell*)1;
    e->val = JS_EMPTY;
    m->live--;
    return true;
}

/**
 * Implement CanBeHeldWeakly: objects and all symbols that are not registered.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (bool)
 */
bool jv_can_be_weak(JSContext* cx, JSValue v) {
    return v_obj(v) || (js_is_symbol(v) && as_sym(v)->kind != SYM_REGISTERED);
}

/**
 * Implement AddToKeptObjects: hold a WeakRef target until the current job ends.
 * @param rt (JSRuntime*)
 * @param v (JSValue)
 * @return (void)
 */
void rt_keep_alive(JSRuntime* rt, JSValue v) {
    JList l = {rt->kept_alive, rt->nkept};
    for (u32 i = l.n; i-- > 0 && i + 8 > l.n;)
        if (l.a->v[i] == v)
            return;
    jlist_push_rt(rt, &l, v);
    rt->kept_alive = l.a;
    rt->nkept      = l.n;
}
