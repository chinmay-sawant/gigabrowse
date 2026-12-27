#include "builtin.h"

/**
 * Iteration callback: pass an entry [key, value] to the adder; ud is {target, adder}.
 * @param cx (JSContext*)
 * @param item (JSValue)
 * @param ud (void*)
 * @return (bool)
 */
static bool add_pair(JSContext* cx, JSValue item, void* ud) {
    JSValue* t = ud;
    if (!v_obj(item)) {
        jerr_value(cx, JS_TYPE_ERROR, "Iterator value %s is not an entry object", item);
        return false;
    }
    JSValue kv[2] = {jo_get(cx, as_obj(item), KEY_INDEX(0), item), JS_UNDEFINED};
    if (kv[0] == JS_EXCEPTION)
        return false;
    kv[1] = jo_get(cx, as_obj(item), KEY_INDEX(1), item);
    return kv[1] != JS_EXCEPTION && jv_call(cx, t[1], t[0], 2, kv) != JS_EXCEPTION;
}

/**
 * Iteration callback: pass an item to the adder; ud is {target, adder}.
 * @param cx (JSContext*)
 * @param item (JSValue)
 * @param ud (void*)
 * @return (bool)
 */
static bool add_one(JSContext* cx, JSValue item, void* ud) {
    JSValue* t = ud;
    return jv_call(cx, t[1], t[0], 1, &item) != JS_EXCEPTION;
}

static const struct {
    const char* name;
    ObjClass cls;
    Intrinsic ctor, proto;
    bool map, weak;
} kinds[] = {
    {"Map", C_MAP, I_Map, I_MapPrototype, true, false},
    {"Set", C_SET, I_Set, I_SetPrototype, false, false},
    {"WeakMap", C_WEAKMAP, I_WeakMap, I_WeakMapPrototype, true, true},
    {"WeakSet", C_WEAKSET, I_WeakSet, I_WeakSetPrototype, false, true},
};

/**
 * Implement the constructors Map, Set, WeakMap and WeakSet.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ctor(JSCall* c) {
    JSContext* cx = c->cx;
    int m         = c->magic;
    JSValue proto = TRY(jo_create_from_ctor(cx, c->new_target, kinds[m].proto));
    JSObject* o =
        jo_new_class(cx, kinds[m].cls, kinds[m].weak ? sizeof(JSWeakMap) : sizeof(JSMap), proto);
    if (!kinds[m].weak)
        ((JSMap*)o)->t = hash_new(cx->rt);
    if (js_is_nullish(ARG(0)))
        return vcell(o);
    JSValue t[2] = {vcell(o), TRY(jo_get(cx, o, kinds[m].map ? AK(set) : AK(add), vcell(o)))};
    if (!jv_is_callable(t[1]))
        return jerr_value(
            cx, JS_TYPE_ERROR,
            kinds[m].map ? "'%s' returned for property 'set' of object '#<Map>' is not a function"
                         : "'%s' returned for property 'add' of object '#<Set>' is not a function",
            t[1]);
    return js_iterate(cx, ARG(0), kinds[m].map ? add_pair : add_one, t) ? vcell(o) : JS_EXCEPTION;
}

/**
 * Make an empty Map or Set of the realm, whatever a page has put in the place of its constructor.
 * @param cx (JSContext*)
 * @param set (bool) or else a Map
 * @return (JSValue)
 */
JSValue js_map_new(JSContext* cx, bool set) {
    JSObject* o    = jo_new_class(cx, set ? C_SET : C_MAP, sizeof(JSMap),
                                  cx->in[set ? I_SetPrototype : I_MapPrototype]);
    ((JSMap*)o)->t = hash_new(cx->rt);
    return vcell(o);
}

/**
 * Put an entry into a Map without the methods that a page can replace.
 * @param cx (JSContext*)
 * @param map (JSValue) of js_map_new
 * @param k (JSValue)
 * @param v (JSValue)
 * @return (void)
 */
void js_map_put(JSContext* cx, JSValue map, JSValue k, JSValue v) {
    JSMap* m = (JSMap*)vptr(map);
    m->t     = hash_set(cx->rt, m->t, k, v);
}

enum {
    M_GET,
    M_SET,
    M_HAS,
    M_DELETE,
    M_CLEAR,
    M_ADD,
    M_SIZE,
    M_FOREACH,
    M_GETORINSERT,
    M_GETORCOMPUTE
};

#define MG(set, op) ((set) << 8 | (op))

/**
 * Implement getOrInsertComputed: call f for the value of a missing key.
 * @param cx (JSContext*)
 * @param m (JSMap*)
 * @param k (JSValue)
 * @param f (JSValue)
 * @return (JSValue)
 */
static JSValue get_or_compute(JSContext* cx, JSMap* m, JSValue k, JSValue f) {
    if (!jv_is_callable(f))
        return jerr_value(cx, JS_TYPE_ERROR, "%s is not a function", f);
    JSValue v = hash_get(cx->rt, m->t, k);
    if (v)
        return v;
    if (js_is_number(k) && js_as_number(k) == 0)
        k = js_int(0);
    v    = TRY(jv_call(cx, f, JS_UNDEFINED, 1, &k));
    m->t = hash_set(cx->rt, m->t, k, v);
    return v;
}

/**
 * Implement forEach of Map and Set, which sees entries added while it runs.
 * @param c (JSCall*)
 * @param set (bool)
 * @return (JSValue)
 */
static JSValue for_each(JSCall* c, bool set) {
    JSContext* cx = c->cx;
    JSValue f     = ARG(0);
    if (!jv_is_callable(f))
        return jerr_value(cx, JS_TYPE_ERROR, "%s is not a function", f);
    HashTab* t = ((JSMap*)vptr(c->this_val))->t;
    JSCallback cb;
    callback_begin(&cb, cx, f, ARG(1), 3);
    for (u32 i = 0;;) {
        t = hash_follow(t, &i);
        if (i >= t->used)
            return JS_UNDEFINED;
        HashEnt e = t->e[i++];
        if (!e.key)
            continue;
        cb.args[0] = set ? e.key : e.val;
        cb.args[1] = e.key;
        cb.args[2] = c->this_val;
        TRY(callback_run(&cb));
    }
}

/**
 * Throw for a method of Map or Set that was called on something else.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static __attribute__((noinline)) JSValue wrong_this(JSCall* c) {
    static const char* const names[] = {
        "get", "set",  "has",     "delete",      "clear",
        "add", "size", "forEach", "getOrInsert", "getOrInsertComputed"};
    int set = c->magic >> 8, op = c->magic & 255;
    char nm[48];
    snprintf(nm, sizeof nm, op == M_SIZE ? "get %s.prototype.%s" : "%s.prototype.%s",
             set ? "Set" : "Map", names[op]);
    return jb_incompatible(c->cx, nm, c->this_val);
}

/**
 * Implement the methods of Map and Set; magic is MG(set, M_*).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue method(JSCall* c) {
    JSContext* cx = c->cx;
    JSRuntime* rt = cx->rt;
    int set = c->magic >> 8, op = c->magic & 255;
    if (!v_class(c->this_val, set ? C_SET : C_MAP))
        return wrong_this(c);
    JSMap* m  = (JSMap*)vptr(c->this_val);
    JSValue k = ARG(0);
    switch (op) {
    case M_GET: {
        JSValue v = hash_get(rt, m->t, k);
        return v ? v : JS_UNDEFINED;
    }
    case M_SET:
        m->t = hash_set(rt, m->t, k, ARG(1));
        return c->this_val;
    case M_ADD:
        m->t = hash_set(rt, m->t, k, k);
        return c->this_val;
    case M_HAS:
        return js_bool(hash_find(rt, m->t, k) != NULL);
    case M_DELETE:
        return js_bool(hash_del(rt, m->t, k));
    case M_CLEAR:
        if (m->t->used)
            m->t = hash_clear(rt, m->t);
        return JS_UNDEFINED;
    case M_SIZE:
        return js_int((i32)m->t->n);
    case M_GETORINSERT: {
        JSValue v = hash_get(rt, m->t, k);
        if (v)
            return v;
        m->t = hash_set(rt, m->t, k, ARG(1));
        return ARG(1);
    }
    case M_GETORCOMPUTE:
        return get_or_compute(cx, m, k, ARG(1));
    default:
        return for_each(c, set);
    }
}

/**
 * Implement keys, values, entries and @@iterator of Map and Set.
 * The iterator holds v = table (0 when exhausted), kind and position.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue make_iter(JSCall* c) {
    static const char* const names[] = {"keys", "values", "entries"};
    JSContext* cx                    = c->cx;
    int set                          = c->magic >> 8;
    char nm[48];
    if (!v_class(c->this_val, set ? C_SET : C_MAP)) {
        snprintf(nm, sizeof nm, "%s.prototype.%s", set ? "Set" : "Map", names[c->magic & 3]);
        return jb_incompatible(cx, nm, c->this_val);
    }
    JSBoxObj* b =
        (JSBoxObj*)jo_new_class(cx, set ? C_SET_ITER : C_MAP_ITER, sizeof(JSBoxObj),
                                cx->in[set ? I_SetIteratorPrototype : I_MapIteratorPrototype]);
    b->v    = vcell(((JSMap*)vptr(c->this_val))->t);
    b->kind = (u32)c->magic & 3;
    return vcell(b);
}

/**
 * Implement next() of Map and Set iterators.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue iter_next(JSCall* c) {
    JSContext* cx = c->cx;
    JSBoxObj* b   = (JSBoxObj*)jb_this(c, c->magic ? C_SET_ITER : C_MAP_ITER,
                                     c->magic ? "Set Iterator.prototype.next"
                                                : "Map Iterator.prototype.next");
    if (!b)
        return JS_EXCEPTION;
    while (b->v) {
        HashTab* t = hash_follow((HashTab*)vptr(b->v), &b->pos);
        b->v       = vcell(t);
        if (b->pos >= t->used) {
            b->v = JS_EMPTY;
            break;
        }
        HashEnt e = t->e[b->pos++];
        if (!e.key)
            continue;
        if (b->kind == 2) {
            JSValue p[2] = {e.key, c->magic ? e.key : e.val};
            return vm_iter_result(cx, js_array(cx, p, 2), false);
        }
        return vm_iter_result(cx, b->kind == 0 || c->magic ? e.key : e.val, false);
    }
    return vm_iter_result(cx, JS_UNDEFINED, true);
}

/**
 * Return a new table with the live keys of t.
 * @param rt (JSRuntime*)
 * @param t (HashTab*)
 * @return (HashTab*)
 */
static HashTab* copy_set(JSRuntime* rt, HashTab* t) {
    HashTab* r = hash_new(rt);
    for (u32 i = 0; i < t->used; i++)
        if (t->e[i].key)
            r = hash_set(rt, r, t->e[i].key, t->e[i].key);
    return r;
}

typedef struct SetRec {
    JSValue obj, has, keys;
    f64 size;
    JSMap* fast;
} SetRec;

/**
 * Implement GetSetRecord; false with an error pending when v is not set-like.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param r (SetRec*)
 * @return (bool)
 */
static bool set_record(JSContext* cx, JSValue v, SetRec* r) {
    if (!v_obj(v)) {
        jerr_value(cx, JS_TYPE_ERROR, "%s is not an object", v);
        return false;
    }
    r->obj    = v;
    r->fast   = NULL;
    JSValue s = jo_get(cx, as_obj(v), AK(size), v);
    f64 d;
    if (s == JS_EXCEPTION || !jv_to_num(cx, s, &d))
        return false;
    if (isnan(d)) {
        jerr_value(cx, JS_TYPE_ERROR, "The 'size' property must be a number, not %s", s);
        return false;
    }
    r->size = trunc(d);
    if (r->size < 0) {
        jerr_value(cx, JS_RANGE_ERROR, "'%s' is an invalid size", s);
        return false;
    }
    r->has = jo_get(cx, as_obj(v), AK(has), v);
    if (r->has == JS_EXCEPTION)
        return false;
    if (!jv_is_callable(r->has)) {
        jerr_type(cx, "The 'has' property must be a function");
        return false;
    }
    r->keys = jo_get(cx, as_obj(v), AK(keys), v);
    if (r->keys == JS_EXCEPTION)
        return false;
    if (!jv_is_callable(r->keys)) {
        jerr_type(cx, "The 'keys' property must be a function");
        return false;
    }
    return true;
}

/**
 * Call has(v) of a set record; 1, 0, or -1 with an exception pending.
 * @param cx (JSContext*)
 * @param r (SetRec*)
 * @param v (JSValue)
 * @return (int)
 */
static int rec_has(JSContext* cx, SetRec* r, JSValue v) {
    JSValue x = jv_call(cx, r->has, r->obj, 1, &v);
    return x == JS_EXCEPTION ? -1 : jv_truthy(x);
}

/**
 * Call keys() of a set record and set up `it` over the result; false with an error pending.
 * @param cx (JSContext*)
 * @param r (SetRec*)
 * @param it (Iter*)
 * @return (bool)
 */
static bool rec_keys(JSContext* cx, SetRec* r, Iter* it) {
    it->done = false;
    it->it   = jv_call(cx, r->keys, r->obj, 0, NULL);
    if (it->it == JS_EXCEPTION)
        return false;
    if (!v_obj(it->it)) {
        jerr_value(cx, JS_TYPE_ERROR, "%s is not an object", it->it);
        return false;
    }
    it->next = jo_get(cx, as_obj(it->it), AK(next), it->it);
    return it->next != JS_EXCEPTION;
}

enum { SO_UNION, SO_INTERSECTION, SO_DIFFERENCE, SO_SYMDIFF, SO_SUBSET, SO_SUPERSET, SO_DISJOINT };

/**
 * Run a set operation by asking `other` about each element of the set.
 * Returns true or false when that settles the operation, JS_EMPTY when all elements were seen.
 * @param cx (JSContext*)
 * @param self (JSMap*)
 * @param r (SetRec*)
 * @param op (int)
 * @param res (HashTab**)
 * @return (JSValue)
 */
static JSValue walk_self(JSContext* cx, JSMap* self, SetRec* r, int op, HashTab** res) {
    JSRuntime* rt = cx->rt;
    HashTab* t    = op == SO_DIFFERENCE ? *res : self->t;
    for (u32 i = 0;;) {
        t = hash_follow(t, &i);
        if (i >= t->used)
            return JS_EMPTY;
        JSValue k = t->e[i++].key;
        if (!k)
            continue;
        int has = rec_has(cx, r, k);
        if (has < 0)
            return JS_EXCEPTION;
        if ((op == SO_SUBSET && !has) || (op == SO_DISJOINT && has))
            return JS_FALSE;
        if (op == SO_INTERSECTION && has)
            *res = hash_set(rt, *res, k, k);
        if (op == SO_DIFFERENCE && has)
            hash_del(rt, *res, k);
    }
}

/**
 * Run a set operation by iterating over the keys of `other`; returns as walk_self() does.
 * @param cx (JSContext*)
 * @param self (JSMap*)
 * @param r (SetRec*)
 * @param op (int)
 * @param res (HashTab**)
 * @return (JSValue)
 */
static JSValue walk_other(JSContext* cx, JSMap* self, SetRec* r, int op, HashTab** res) {
    JSRuntime* rt = cx->rt;
    Iter it;
    JSValue k;
    int s;
    if (!rec_keys(cx, r, &it))
        return JS_EXCEPTION;
    if (op == SO_UNION || op == SO_SYMDIFF)
        *res = copy_set(rt, self->t);
    while ((s = iter_step(cx, &it, &k)) > 0) {
        if (js_is_number(k) && js_as_number(k) == 0)
            k = js_int(0);
        bool in = hash_find(rt, self->t, k) != NULL;
        if ((op == SO_SUPERSET && !in) || (op == SO_DISJOINT && in))
            return iter_close(cx, &it, JS_FALSE);
        if (op == SO_UNION || (op == SO_INTERSECTION && in) ||
            (op == SO_SYMDIFF && !in && !hash_find(rt, *res, k)))
            *res = hash_set(rt, *res, k, k);
        if (op == SO_DIFFERENCE || (op == SO_SYMDIFF && in))
            hash_del(rt, *res, k);
    }
    return s < 0 ? JS_EXCEPTION : JS_EMPTY;
}

/**
 * Implement union, intersection, isSubsetOf and the other set algebra methods; magic is SO_*.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue set_op(JSCall* c) {
    static const char* const names[] = {
        "Set.prototype.union",         "Set.prototype.intersection",
        "Set.prototype.difference",    "Set.prototype.symmetricDifference",
        "Set.prototype.isSubsetOf",    "Set.prototype.isSupersetOf",
        "Set.prototype.isDisjointFrom"};
    JSContext* cx = c->cx;
    JSRuntime* rt = cx->rt;
    JSMap* self   = (JSMap*)jb_this(c, C_SET, names[c->magic]);
    SetRec r;
    if (!self || !set_record(cx, ARG(0), &r))
        return JS_EXCEPTION;
    int op       = c->magic;
    HashTab* res = op == SO_DIFFERENCE ? copy_set(rt, self->t) : hash_new(rt);
    if ((op == SO_SUBSET && self->t->n > r.size) || (op == SO_SUPERSET && self->t->n < r.size))
        return JS_FALSE;
    bool by_self =
        op == SO_SUBSET || ((op == SO_INTERSECTION || op == SO_DIFFERENCE || op == SO_DISJOINT) &&
                            self->t->n <= r.size);
    JSValue v = TRY((by_self ? walk_self : walk_other)(cx, self, &r, op, &res));
    if (v != JS_EMPTY)
        return v;
    if (op >= SO_SUBSET)
        return JS_TRUE;
    JSMap* m = (JSMap*)jo_new_class(cx, C_SET, sizeof(JSMap), cx->in[I_SetPrototype]);
    m->t     = res;
    return vcell(m);
}

/**
 * Implement the methods of WeakMap and WeakSet.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue weak_method(JSCall* c) {
    static const char* const names[] = {"get", "set", "has", "delete",      "",
                                        "add", "",    "",    "getOrInsert", "getOrInsertComputed"};
    JSContext* cx                    = c->cx;
    int set = c->magic >> 8, op = c->magic & 255;
    char nm[48];
    if (!v_class(c->this_val, set ? C_WEAKSET : C_WEAKMAP)) {
        snprintf(nm, sizeof nm, "%s.prototype.%s", set ? "WeakSet" : "WeakMap", names[op]);
        return jb_incompatible(cx, nm, c->this_val);
    }
    JSWeakMap* m = (JSWeakMap*)vptr(c->this_val);
    JSValue k = ARG(0), v = weak_get(m, k);
    switch (op) {
    case M_GET:
        return v ? v : JS_UNDEFINED;
    case M_HAS:
        return js_bool(v != 0);
    case M_DELETE:
        return js_bool(weak_del(m, k));
    case M_GETORCOMPUTE:
        if (!jv_is_callable(ARG(1)))
            return jerr_value(cx, JS_TYPE_ERROR, "%s is not a function", ARG(1));
    }
    if (!jv_can_be_weak(cx, k))
        return jerr_type(cx, set ? "Invalid value used in weak set"
                                 : "Invalid value used as weak map key");
    if (op == M_GETORINSERT || op == M_GETORCOMPUTE) {
        if (v)
            return v;
        v = op == M_GETORINSERT ? ARG(1) : TRY(jv_call(cx, ARG(1), JS_UNDEFINED, 1, &k));
        weak_set(cx->rt, m, k, v);
        return v;
    }
    weak_set(cx->rt, m, k, set ? JS_TRUE : ARG(1));
    return c->this_val;
}

/**
 * Implement the WeakRef constructor; the target stays alive until the job ends.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue weakref_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    if (!jv_can_be_weak(cx, ARG(0)))
        return jerr_type(cx, "WeakRef: target must be an object");
    JSValue p   = TRY(jo_create_from_ctor(cx, c->new_target, I_WeakRefPrototype));
    JSBoxObj* b = (JSBoxObj*)jo_new_class(cx, C_WEAKREF, sizeof(JSBoxObj), p);
    b->v        = ARG(0);
    rt_keep_alive(cx->rt, b->v);
    return vcell(b);
}

/**
 * Implement WeakRef.prototype.deref: the target, or undefined once collected.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue deref(JSCall* c) {
    JSBoxObj* b = (JSBoxObj*)jb_this(c, C_WEAKREF, "WeakRef.prototype.deref");
    if (!b)
        return JS_EXCEPTION;
    if (js_is_cell(b->v))
        rt_keep_alive(c->cx->rt, b->v);
    return b->v;
}

/**
 * Implement the FinalizationRegistry constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue finreg_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    if (!jv_is_callable(ARG(0)))
        return jerr_type(cx, "FinalizationRegistry: cleanup must be callable");
    JSValue p   = TRY(jo_create_from_ctor(cx, c->new_target, I_FinalizationRegistryPrototype));
    JSBoxObj* b = (JSBoxObj*)jo_new_class(cx, C_FINREG, sizeof(JSBoxObj), p);
    b->v2       = ARG(0);
    b->data     = cx;
    return vcell(b);
}

/**
 * Implement FinalizationRegistry.prototype.register; cells are (target, holdings, token).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue fr_register(JSCall* c) {
    JSContext* cx = c->cx;
    JSBoxObj* b   = (JSBoxObj*)jb_this(c, C_FINREG, "FinalizationRegistry.prototype.register");
    if (!b)
        return JS_EXCEPTION;
    if (!jv_can_be_weak(cx, ARG(0)))
        return jerr_type(cx, "FinalizationRegistry.prototype.register: invalid target");
    if (jv_same_value(ARG(0), ARG(1)))
        return jerr_type(
            cx, "FinalizationRegistry.prototype.register: target and holdings must not be same");
    if (!js_is_undefined(ARG(2)) && !jv_can_be_weak(cx, ARG(2)))
        return jerr_value(cx, JS_TYPE_ERROR, "Invalid unregisterToken ('%s')", ARG(2));
    ValArray* a = b->v ? (ValArray*)vptr(b->v) : NULL;
    if (!a || b->pos + 3 > a->h.aux) {
        a    = valarray_grow(cx->rt, a, b->pos ? b->pos * 2 : 12);
        b->v = vcell(a);
    }
    for (int i = 0; i < 3; i++)
        a->v[b->pos + (u32)i] = ARG(i);
    b->pos += 3;
    return JS_UNDEFINED;
}

/**
 * Implement FinalizationRegistry.prototype.unregister: true if any cell had the token.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue unregister(JSCall* c) {
    JSBoxObj* b = (JSBoxObj*)jb_this(c, C_FINREG, "FinalizationRegistry.prototype.unregister");
    if (!b)
        return JS_EXCEPTION;
    if (!jv_can_be_weak(c->cx, ARG(0)))
        return jerr_value(c->cx, JS_TYPE_ERROR, "Invalid unregisterToken ('%s')", ARG(0));
    if (!b->v)
        return JS_FALSE;
    ValArray* a = (ValArray*)vptr(b->v);
    u32 w = 0, n = b->pos;
    for (u32 i = 0; i < n; i += 3) {
        if (a->v[i + 2] == ARG(0))
            continue;
        if (w != i)
            memmove(&a->v[w], &a->v[i], 24);
        w += 3;
    }
    for (u32 i = w; i < n; i++)
        a->v[i] = JS_EMPTY;
    b->pos = w;
    return js_bool(w != n);
}

/**
 * Implement the @@species getters, which return `this`.
 * @param c (JSCall*)
 * @return (JSValue)
 */
JSValue lib_species(JSCall* c) { return c->this_val; }

JSValue lib_group_by(JSCall* c, bool map);

/**
 * Implement Map.groupBy.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue map_group_by(JSCall* c) { return lib_group_by(c, true); }

#define CM(n, op, len) JS_METHOD(n, method, len, op)

/**
 * Create Map, Set, the weak collections, WeakRef and FinalizationRegistry.
 * @param cx (JSContext*)
 * @return (void)
 */
void lib_collections(JSContext* cx) {
    for (int i = 0; i < 4; i++) {
        JSValue f = jb_class(cx, kinds[i].name, ctor, 0, i, JB_CTOR_ONLY, kinds[i].ctor,
                             kinds[i].proto, JS_UNDEFINED, JS_UNDEFINED);
        if (!kinds[i].weak) {
            static const JSPropDef sp[] = {JS_GETTER("@@species", lib_species, 0)};
            JB_PROPS(cx, f, sp);
        }
        if (!i)
            jb_method(cx, f, "groupBy", map_group_by, 2, 0);
    }
    static const JSPropDef mp[] = {
        CM("get", M_GET, 1),
        CM("set", M_SET, 2),
        CM("has", M_HAS, 1),
        CM("delete", M_DELETE, 1),
        CM("clear", M_CLEAR, 0),
        JS_METHOD("entries", make_iter, 0, 2),
        CM("forEach", M_FOREACH, 1),
        JS_METHOD("keys", make_iter, 0, 0),
        JS_GETTER("size", method, M_SIZE),
        JS_METHOD("values", make_iter, 0, 1),
        JS_STRC("@@toStringTag", "Map"),
        CM("getOrInsert", M_GETORINSERT, 2),
        CM("getOrInsertComputed", M_GETORCOMPUTE, 2),
    };
    JSValue p = cx->in[I_MapPrototype];
    JB_PROPS(cx, p, mp);
    jo_define(cx, as_obj(p), cx->rt->atoms[SYM_iterator],
              &PD_DATA(jo_get(cx, as_obj(p), AK(entries), p), PA_WC));
#define SM(n, op, len) JS_METHOD(n, method, len, MG(1, op))
    static const JSPropDef sp[] = {
        SM("has", M_HAS, 1),
        SM("add", M_ADD, 1),
        SM("delete", M_DELETE, 1),
        SM("clear", M_CLEAR, 0),
        JS_METHOD("entries", make_iter, 0, MG(1, 2)),
        SM("forEach", M_FOREACH, 1),
        JS_GETTER("size", method, MG(1, M_SIZE)),
        JS_METHOD("values", make_iter, 0, MG(1, 1)),
        JS_STRC("@@toStringTag", "Set"),
        JS_METHOD("union", set_op, 1, SO_UNION),
        JS_METHOD("intersection", set_op, 1, SO_INTERSECTION),
        JS_METHOD("difference", set_op, 1, SO_DIFFERENCE),
        JS_METHOD("symmetricDifference", set_op, 1, SO_SYMDIFF),
        JS_METHOD("isSubsetOf", set_op, 1, SO_SUBSET),
        JS_METHOD("isSupersetOf", set_op, 1, SO_SUPERSET),
        JS_METHOD("isDisjointFrom", set_op, 1, SO_DISJOINT),
    };
    p = cx->in[I_SetPrototype];
    JB_PROPS(cx, p, sp);
    JSValue vals = jo_get(cx, as_obj(p), AK(values), p);
    jo_define(cx, as_obj(p), AK(keys), &PD_DATA(vals, PA_WC));
    jo_define(cx, as_obj(p), cx->rt->atoms[SYM_iterator], &PD_DATA(vals, PA_WC));
    for (int set = 0; set < 2; set++) {
        JSValue ip = jb_proto(cx, set ? I_SetIteratorPrototype : I_MapIteratorPrototype,
                              cx->in[I_IteratorPrototype]);
        cx->in[set ? I_SetIteratorNext : I_MapIteratorNext] =
            jb_method(cx, ip, "next", iter_next, 0, set);
        js_define_v(cx, ip, cx->rt->atoms[SYM_toStringTag],
                    CSTR(set ? "Set Iterator" : "Map Iterator"), PA_C);
    }
#define WM(n, op, len) JS_METHOD(n, weak_method, len, op)
    static const JSPropDef wm[] = {WM("delete", M_DELETE, 1),
                                   WM("get", M_GET, 1),
                                   WM("set", M_SET, 2),
                                   WM("has", M_HAS, 1),
                                   WM("getOrInsert", M_GETORINSERT, 2),
                                   WM("getOrInsertComputed", M_GETORCOMPUTE, 2),
                                   JS_STRC("@@toStringTag", "WeakMap")};
    static const JSPropDef ws[] = {WM("delete", MG(1, M_DELETE), 1), WM("has", MG(1, M_HAS), 1),
                                   WM("add", MG(1, M_ADD), 1), JS_STRC("@@toStringTag", "WeakSet")};
    JB_PROPS(cx, cx->in[I_WeakMapPrototype], wm);
    JB_PROPS(cx, cx->in[I_WeakSetPrototype], ws);
    jb_class(cx, "WeakRef", weakref_ctor, 1, 0, JB_CTOR_ONLY, I_WeakRef, I_WeakRefPrototype,
             JS_UNDEFINED, JS_UNDEFINED);
    static const JSPropDef wr[] = {JS_METHOD("deref", deref, 0, 0),
                                   JS_STRC("@@toStringTag", "WeakRef")};
    JB_PROPS(cx, cx->in[I_WeakRefPrototype], wr);
    jb_class(cx, "FinalizationRegistry", finreg_ctor, 1, 0, JB_CTOR_ONLY, I_FinalizationRegistry,
             I_FinalizationRegistryPrototype, JS_UNDEFINED, JS_UNDEFINED);
    static const JSPropDef fr[] = {JS_METHOD("register", fr_register, 2, 0),
                                   JS_METHOD("unregister", unregister, 1, 0),
                                   JS_STRC("@@toStringTag", "FinalizationRegistry")};
    JB_PROPS(cx, cx->in[I_FinalizationRegistryPrototype], fr);
}
