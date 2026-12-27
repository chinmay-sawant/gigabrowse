#include "builtin.h"

typedef struct Trap {
    JSObject* t;
    JSValue target, handler, fn;
} Trap;

/**
 * Look up a trap; false with a TypeError when the proxy is revoked or it is not callable.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param name (AtomId)
 * @param r (Trap*)
 * @return (bool)
 */
static bool get_trap(JSContext* cx, JSObject* o, AtomId name, Trap* r) {
    JSProxy* p = (JSProxy*)o;
    CHECK_STACK(cx, false);
    if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
        return false;
    PropKey k = cx->rt->atoms[name];
    if (js_is_null(p->handler)) {
        jerr_key(cx, JS_TYPE_ERROR, "Cannot perform '%s' on a proxy that has been revoked", k);
        return false;
    }
    *r        = (Trap){.t = as_obj(p->target), .target = p->target, .handler = p->handler};
    JSValue f = r->fn = jo_get(cx, as_obj(p->handler), k, p->handler);
    if (f == JS_EXCEPTION)
        return false;
    if (js_is_nullish(f)) {
        r->fn = JS_UNDEFINED;
        return true;
    }
    if (jv_is_callable(f))
        return true;
    Buf fb = {0}, hb = {0};
    if (v_str(f))
        jstr_to_buf(cx->rt, as_str(f), &fb);
    else
        jv_describe(cx, f, &fb);
    jv_describe(cx, p->handler, &hb);
    jerr_type(cx,
              "'" STR_FMT "' returned for property '" STR_FMT "' of object '" STR_FMT
              "' is not a function",
              STR_ARG(buf_str(&fb)), STR_ARG(js_str_atomic(cx, k)), STR_ARG(buf_str(&hb)));
    buf_free(&fb);
    buf_free(&hb);
    return false;
}

#define TRAP(name, fail)                                                                           \
    Trap p;                                                                                        \
    if (!get_trap(cx, o, A_##name, &p))                                                            \
    return fail
#define FORWARD js_is_undefined(p.fn)
#define CALL(...)                                                                                  \
    ({                                                                                             \
        JSValue args_[] = {p.target, __VA_ARGS__};                                                 \
        jv_call(cx, p.fn, p.handler, (int)ARRAY_LEN(args_), args_);                                \
    })
#define KEYV key_to_value(cx->rt, k)
#define BAD(msg) return jerr_type(cx, msg), -1
#define BAD_KEY(msg) return jerr_key(cx, JS_TYPE_ERROR, msg, k), -1

/**
 * Convert a trap's result to 1 or 0, or -1 for an exception.
 * @param v (JSValue)
 * @return (int)
 */
static int truthy(JSValue v) { return v == JS_EXCEPTION ? -1 : jv_truthy(v); }

/**
 * Implement [[GetPrototypeOf]] of a proxy.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (JSValue)
 */
static JSValue px_get_proto(JSContext* cx, JSObject* o) {
    TRAP(getPrototypeOf, JS_EXCEPTION);
    if (FORWARD)
        return jo_get_proto(cx, p.t);
    JSValue r = TRY(jv_call(cx, p.fn, p.handler, 1, &p.target));
    if (!v_obj(r) && !js_is_null(r))
        return jerr_type(cx, "'getPrototypeOf' on proxy: trap returned neither object nor null");
    int e = jo_is_extensible(cx, p.t);
    if (e)
        return e < 0 ? JS_EXCEPTION : r;
    JSValue tp = TRY(jo_get_proto(cx, p.t));
    return tp == r ? r
                   : jerr_type(cx, "'getPrototypeOf' on proxy: proxy target is non-extensible but "
                                   "the trap did not return its actual prototype");
}

/**
 * Implement [[SetPrototypeOf]] of a proxy: 1, 0, or -1 with an exception pending.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param proto (JSValue)
 * @return (int)
 */
static int px_set_proto(JSContext* cx, JSObject* o, JSValue proto) {
    TRAP(setPrototypeOf, -1);
    if (FORWARD)
        return jo_set_proto(cx, p.t, proto);
    int r = truthy(CALL(proto));
    if (r <= 0)
        return r;
    int e = jo_is_extensible(cx, p.t);
    if (e)
        return e;
    JSValue tp = jo_get_proto(cx, p.t);
    if (tp == JS_EXCEPTION)
        return -1;
    if (tp != proto)
        BAD("'setPrototypeOf' on proxy: trap returned truish for setting a new prototype on the "
            "non-extensible proxy target");
    return 1;
}

/**
 * Implement [[IsExtensible]] of a proxy: 1, 0, or -1 with an exception pending.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (int)
 */
static int px_is_extensible(JSContext* cx, JSObject* o) {
    TRAP(isExtensible, -1);
    if (FORWARD)
        return jo_is_extensible(cx, p.t);
    int r = truthy(jv_call(cx, p.fn, p.handler, 1, &p.target)), e;
    if (r < 0 || (e = jo_is_extensible(cx, p.t)) < 0)
        return -1;
    if (r != e)
        return jerr_type(cx,
                         "'isExtensible' on proxy: trap result does not reflect extensibility of "
                         "proxy target (which is '%s')",
                         e ? "true" : "false"),
               -1;
    return r;
}

/**
 * Implement [[PreventExtensions]] of a proxy: 1, 0, or -1 with an exception pending.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (int)
 */
static int px_prevent_ext(JSContext* cx, JSObject* o) {
    TRAP(preventExtensions, -1);
    if (FORWARD)
        return jo_prevent_ext(cx, p.t);
    int r = truthy(jv_call(cx, p.fn, p.handler, 1, &p.target));
    if (r <= 0)
        return r;
    int e = jo_is_extensible(cx, p.t);
    if (e < 0)
        return -1;
    if (e)
        BAD("'preventExtensions' on proxy: trap returned truish but the proxy target is "
            "extensible");
    return 1;
}

/**
 * Implement [[GetOwnProperty]] of a proxy: 1 with *d filled in, 0, or -1 on an exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (PropDesc*)
 * @return (int)
 */
static int px_get_own(JSContext* cx, JSObject* o, PropKey k, PropDesc* d) {
    if (!key_is_index(k) && key_is_private(k))
        return jo_ordinary_get_own(cx, o, k, d);
    TRAP(getOwnPropertyDescriptor, -1);
    if (FORWARD)
        return jo_get_own(cx, p.t, k, d);
    JSValue v = CALL(KEYV);
    if (v == JS_EXCEPTION)
        return -1;
    if (!v_obj(v) && !js_is_undefined(v))
        BAD_KEY("'getOwnPropertyDescriptor' on proxy: trap returned neither object nor undefined "
                "for property '%s'");
    PropDesc cur;
    int f = jo_get_own(cx, p.t, k, &cur), e;
    if (f < 0)
        return -1;
    if (js_is_undefined(v)) {
        if (!f)
            return 0;
        if (!(cur.flags & PA_C))
            BAD_KEY("'getOwnPropertyDescriptor' on proxy: trap returned undefined for property "
                    "'%s' which is non-configurable in the proxy target");
        if ((e = jo_is_extensible(cx, p.t)) < 0)
            return -1;
        if (!e)
            BAD_KEY("'getOwnPropertyDescriptor' on proxy: trap returned undefined for property "
                    "'%s' which exists in the non-extensible proxy target");
        return 0;
    }
    if ((e = jo_is_extensible(cx, p.t)) < 0 || !jo_to_desc(cx, v, d))
        return -1;
    d->flags |= PD_HAS_E | PD_HAS_C;
    d->flags |= PD_IS_ACC(d) ? PD_HAS_GET | PD_HAS_SET : PD_HAS_VALUE | PD_HAS_W;
    if (!jo_compatible_desc(e, d, f ? &cur : NULL))
        BAD_KEY("'getOwnPropertyDescriptor' on proxy: trap returned descriptor for property '%s' "
                "that is incompatible with the existing property in the proxy target");
    if (!(d->flags & PA_C)) {
        if (!f || cur.flags & PA_C)
            BAD_KEY(
                "'getOwnPropertyDescriptor' on proxy: trap reported non-configurability for "
                "property '%s' which is either non-existent or configurable in the proxy target");
        if (d->flags & PD_HAS_W && !(d->flags & PA_W) && cur.flags & PA_W)
            BAD_KEY(
                "'getOwnPropertyDescriptor' on proxy: trap reported non-configurable and writable "
                "for property '%s' which is non-configurable, non-writable in the proxy target");
    }
    return 1;
}

/**
 * Implement [[DefineOwnProperty]] of a proxy: 1, 0, or -1 with an exception pending.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (const PropDesc*)
 * @return (int)
 */
static int px_define(JSContext* cx, JSObject* o, PropKey k, const PropDesc* d) {
    TRAP(defineProperty, -1);
    if (FORWARD)
        return jo_define(cx, p.t, k, d);
    int r = truthy(CALL(KEYV, jo_from_desc(cx, d)));
    if (r <= 0)
        return r;
    PropDesc cur;
    int f = jo_get_own(cx, p.t, k, &cur), e;
    if (f < 0 || (e = jo_is_extensible(cx, p.t)) < 0)
        return -1;
    bool fixed = d->flags & PD_HAS_C && !(d->flags & PA_C);
    if (!f) {
        if (!e)
            BAD_KEY("'defineProperty' on proxy: trap returned truish for adding property '%s'  to "
                    "the non-extensible proxy target");
        if (fixed)
            BAD_KEY(
                "'defineProperty' on proxy: trap returned truish for defining non-configurable "
                "property '%s' which is either non-existent or configurable in the proxy target");
        return 1;
    }
    if (!jo_compatible_desc(e, d, &cur))
        BAD_KEY("'defineProperty' on proxy: trap returned truish for adding property '%s'  that is "
                "incompatible with the existing property in the proxy target");
    if (fixed && cur.flags & PA_C)
        BAD_KEY("'defineProperty' on proxy: trap returned truish for defining non-configurable "
                "property '%s' which is either non-existent or configurable in the proxy target");
    if (!(cur.flags & (PA_ACC | PA_C)) && cur.flags & PA_W && d->flags & PD_HAS_W &&
        !(d->flags & PA_W))
        BAD_KEY("'defineProperty' on proxy: trap returned truish for defining non-configurable "
                "property '%s' which cannot be non-writable, unless there exists a corresponding "
                "non-configurable, non-writable own property of the target object.");
    return 1;
}

/**
 * Implement [[HasProperty]] of a proxy: 1, 0, or -1 with an exception pending.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (int)
 */
static int px_has(JSContext* cx, JSObject* o, PropKey k) {
    TRAP(has, -1);
    if (FORWARD)
        return jo_has(cx, p.t, k);
    int r = truthy(CALL(KEYV));
    if (r)
        return r;
    PropDesc cur;
    int f = jo_get_own(cx, p.t, k, &cur);
    if (f <= 0)
        return f;
    if (!(cur.flags & PA_C))
        BAD_KEY("'has' on proxy: trap returned falsish for property '%s' which exists in the proxy "
                "target as non-configurable");
    int e = jo_is_extensible(cx, p.t);
    if (e < 0)
        return -1;
    if (!e)
        BAD_KEY("'has' on proxy: trap returned falsish for property '%s' but the proxy target is "
                "not extensible");
    return 0;
}

/**
 * Implement [[Get]] of a proxy.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param receiver (JSValue)
 * @return (JSValue)
 */
static JSValue px_get(JSContext* cx, JSObject* o, PropKey k, JSValue receiver) {
    TRAP(get, JS_EXCEPTION);
    if (FORWARD)
        return jo_get(cx, p.t, k, receiver);
    JSValue v = TRY(CALL(KEYV, receiver));
    PropDesc cur;
    int f = jo_get_own(cx, p.t, k, &cur);
    if (f < 0)
        return JS_EXCEPTION;
    if (!f || cur.flags & (PA_C | PA_W))
        return v;
    if (cur.flags & PA_ACC ? !js_is_undefined(cur.get) || js_is_undefined(v)
                           : jv_same_value(v, cur.value))
        return v;
    Buf got = {0}, want = {0}, key = {0};
    jv_describe(cx, v, &got);
    if (key_is_symbol(k))
        jv_describe(cx, k, &key);
    else
        jstr_to_buf(cx->rt, as_str(KEYV), &key);
    if (cur.flags & PA_ACC)
        jerr_type(cx,
                  "'get' on proxy: property '" STR_FMT
                  "' is a non-configurable accessor property on the proxy target and does not have "
                  "a getter function, but the trap did not return 'undefined' (got '" STR_FMT "')",
                  STR_ARG(buf_str(&key)), STR_ARG(buf_str(&got)));
    else {
        jv_describe(cx, cur.value, &want);
        jerr_type(cx,
                  "'get' on proxy: property '" STR_FMT
                  "' is a read-only and non-configurable data property on the proxy target but the "
                  "proxy did not return its actual value (expected '" STR_FMT "' but got '" STR_FMT
                  "')",
                  STR_ARG(buf_str(&key)), STR_ARG(buf_str(&want)), STR_ARG(buf_str(&got)));
    }
    buf_free(&got);
    buf_free(&want);
    buf_free(&key);
    return JS_EXCEPTION;
}

/**
 * Implement [[Set]] of a proxy: 1, 0, or -1 with an exception pending.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param v (JSValue)
 * @param receiver (JSValue)
 * @return (int)
 */
static int px_set(JSContext* cx, JSObject* o, PropKey k, JSValue v, JSValue receiver) {
    TRAP(set, -1);
    if (FORWARD)
        return jo_set(cx, p.t, k, v, receiver);
    int r = truthy(CALL(KEYV, v, receiver));
    if (r <= 0)
        return r;
    PropDesc cur;
    int f = jo_get_own(cx, p.t, k, &cur);
    if (f < 0)
        return -1;
    if (!f || cur.flags & (PA_C | PA_W))
        return 1;
    if (cur.flags & PA_ACC) {
        if (js_is_undefined(cur.set))
            BAD_KEY(
                "'set' on proxy: trap returned truish for property '%s' which exists in the proxy "
                "target as a non-configurable and non-writable accessor property without a setter");
    } else if (!jv_same_value(v, cur.value))
        BAD_KEY(
            "'set' on proxy: trap returned truish for property '%s' which exists in the proxy "
            "target as a non-configurable and non-writable data property with a different value");
    return 1;
}

/**
 * Implement [[Delete]] of a proxy: 1, 0, or -1 with an exception pending.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (int)
 */
static int px_del(JSContext* cx, JSObject* o, PropKey k) {
    TRAP(deleteProperty, -1);
    if (FORWARD)
        return jo_delete(cx, p.t, k);
    int r = truthy(CALL(KEYV));
    if (r <= 0)
        return r;
    PropDesc cur;
    int f = jo_get_own(cx, p.t, k, &cur);
    if (f <= 0)
        return f < 0 ? -1 : 1;
    if (!(cur.flags & PA_C))
        BAD_KEY("'deleteProperty' on proxy: trap returned truish for property '%s' which is "
                "non-configurable in the proxy target");
    int e = jo_is_extensible(cx, p.t);
    if (e < 0)
        return -1;
    if (!e)
        BAD_KEY("'deleteProperty' on proxy: trap returned truish for property '%s' but the proxy "
                "target is non-extensible");
    return 1;
}

/**
 * Read the result of the ownKeys trap into keys and the set `seen`; false on an exception.
 * @param cx (JSContext*)
 * @param r (JSValue)
 * @param keys (JList*)
 * @param seen (HashTab**)
 * @return (bool)
 */
static bool read_own_keys(JSContext* cx, JSValue r, JList* keys, HashTab** seen) {
    i64 n;
    if (!v_obj(r)) {
        jerr_type(cx, "CreateListFromArrayLike called on non-object");
        return false;
    }
    if (!jv_length(cx, as_obj(r), &n))
        return false;
    for (i64 i = 0; i < n; i++) {
        PropKey ik, k;
        if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
            return false;
        if (!jv_to_key(cx, jv_i64(i), &ik))
            return false;
        JSValue v = jo_get(cx, as_obj(r), ik, r);
        if (v == JS_EXCEPTION)
            return false;
        if (!v_str(v) && !v_is(v, T_SYMBOL)) {
            jerr_value(cx, JS_TYPE_ERROR, "%s is not a valid property name", v);
            return false;
        }
        if (!jv_to_key(cx, v, &k))
            return false;
        if (hash_find(cx->rt, *seen, k)) {
            jerr_type(cx, "'ownKeys' on proxy: trap returned duplicate entries");
            return false;
        }
        *seen = hash_set(cx->rt, *seen, k, JS_TRUE);
        jlist_push(cx, keys, k);
    }
    return true;
}

/**
 * Check n keys reported by the trap against the target's own; false with an error pending.
 * @param cx (JSContext*)
 * @param target (JSObject*)
 * @param seen (HashTab*)
 * @param n (u32)
 * @return (bool)
 */
static bool check_own_keys(JSContext* cx, JSObject* target, HashTab* seen, u32 n) {
    int e    = jo_is_extensible(cx, target);
    JList tk = {0};
    if (e < 0 || !jo_own_keys(cx, target, &tk))
        return false;
    u32 nfixed = 0;
    for (u32 i = 0; i < tk.n; i++) {
        PropDesc d;
        int f = jo_get_own(cx, target, tk.a->v[i], &d);
        if (f < 0)
            return false;
        if (f && !(d.flags & PA_C)) {
            JSValue t         = tk.a->v[i];
            tk.a->v[i]        = tk.a->v[nfixed];
            tk.a->v[nfixed++] = t;
        }
    }
    u32 need = e ? nfixed : tk.n;
    for (u32 i = 0; i < need; i++)
        if (!hash_find(cx->rt, seen, tk.a->v[i])) {
            jerr_key(cx, JS_TYPE_ERROR, "'ownKeys' on proxy: trap result did not include '%s'",
                     tk.a->v[i]);
            return false;
        }
    if (!e && n != tk.n) {
        jerr_type(
            cx, "'ownKeys' on proxy: trap returned extra keys but proxy target is non-extensible");
        return false;
    }
    return true;
}

/**
 * Implement [[OwnPropertyKeys]] of a proxy, appending to out; false on an exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param out (JList*)
 * @return (bool)
 */
static bool px_own_keys(JSContext* cx, JSObject* o, JList* out) {
    TRAP(ownKeys, false);
    if (FORWARD)
        return jo_own_keys(cx, p.t, out);
    JSValue r = jv_call(cx, p.fn, p.handler, 1, &p.target);
    if (r == JS_EXCEPTION)
        return false;
    HashTab* seen = hash_new(cx->rt);
    JList keys    = {0};
    if (!read_own_keys(cx, r, &keys, &seen) || !check_own_keys(cx, p.t, seen, keys.n))
        return false;
    if (!out->n)
        *out = keys;
    else
        for (u32 i = 0; i < keys.n; i++)
            jlist_push(cx, out, keys.a->v[i]);
    return true;
}

/**
 * Implement [[Call]] of a proxy.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param this_val (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
static JSValue px_call(JSContext* cx, JSObject* o, JSValue this_val, int argc,
                       const JSValue* argv) {
    TRAP(apply, JS_EXCEPTION);
    if (FORWARD)
        return jv_call(cx, p.target, this_val, argc, argv);
    return CALL(this_val, js_array(cx, argc ? argv : NULL, (u32)argc));
}

/**
 * Implement [[Construct]] of a proxy.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @param nt (JSValue)
 * @return (JSValue)
 */
static JSValue px_construct(JSContext* cx, JSObject* o, int argc, const JSValue* argv, JSValue nt) {
    TRAP(construct, JS_EXCEPTION);
    if (FORWARD)
        return jv_construct(cx, p.target, argc, argv, nt);
    JSValue r = TRY(CALL(js_array(cx, argc ? argv : NULL, (u32)argc), nt));
    if (v_obj(r))
        return r;
    static const char msg[] = "'construct' on proxy: trap returned non-object ('%s')";
    return v_str(r) ? jerr_key(cx, JS_TYPE_ERROR, msg, r) : jerr_value(cx, JS_TYPE_ERROR, msg, r);
}

static const ExoticOps ops = {
    .get_own       = px_get_own,
    .define        = px_define,
    .has           = px_has,
    .get           = px_get,
    .set           = px_set,
    .del           = px_del,
    .own_keys      = px_own_keys,
    .get_proto     = px_get_proto,
    .set_proto     = px_set_proto,
    .is_extensible = px_is_extensible,
    .prevent_ext   = px_prevent_ext,
    .call          = px_call,
    .construct     = px_construct,
};

/**
 * Implement ProxyCreate; it is callable and a constructor as far as the target is.
 * @param cx (JSContext*)
 * @param target (JSValue)
 * @param handler (JSValue)
 * @return (JSValue)
 */
static JSValue create(JSContext* cx, JSValue target, JSValue handler) {
    if (!v_obj(target) || !v_obj(handler))
        return jerr_type(cx, "Cannot create proxy with a non-object as target or handler");
    JSProxy* p = (JSProxy*)jo_new_class(cx, C_PROXY, sizeof(JSProxy), JS_NULL);
    p->target  = target;
    p->handler = handler;
    p->o.h.flags |= vptr(target)->flags & (OF_CALLABLE | OF_CTOR);
    return vcell(p);
}

/**
 * Implement the Proxy constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ctor(JSCall* c) { return create(c->cx, ARG(0), ARG(1)); }

/**
 * The revoker function of Proxy.revocable; its proxy is in capture 0 until used.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue revoke(JSCall* c) {
    ValArray* a = as_native(c->callee)->caps;
    if (js_is_null(a->v[0]))
        return JS_UNDEFINED;
    JSProxy* p = (JSProxy*)vptr(a->v[0]);
    a->v[0] = p->target = p->handler = JS_NULL;
    return JS_UNDEFINED;
}

/**
 * Implement Proxy.revocable.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue revocable(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue p     = TRY(create(cx, ARG(0), ARG(1)));
    JSObject* r   = jo_new_plain(cx, 2);
    jo_add(cx, r, AK(proxy), p, PA_WEC);
    jo_add(cx, r, AK(revoke), js_closure(cx, S(""), revoke, 0, 0, &p, 1), PA_WEC);
    return vcell(r);
}

/**
 * Create the Proxy constructor.
 * @param cx (JSContext*)
 * @return (void)
 */
void js_init_proxy(JSContext* cx) {
    JSValue f = js_function(cx, S("Proxy"), ctor, 2, 0, NULL);
    vptr(f)->flags |= OF_CTOR;
    as_native(f)->kind = NK_CTOR_ONLY;
    cx->in[I_Proxy]    = f;
    jb_global(cx, "Proxy", f);
    jb_method(cx, f, "revocable", revocable, 2, 0);
}

/**
 * Fill in the class table before any thread starts, as every runtime reads it.
 * @return (void)
 */
__attribute__((constructor)) static void set_proxy_class(void) { js_classes[C_PROXY].ops = &ops; }
