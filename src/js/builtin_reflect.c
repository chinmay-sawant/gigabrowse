#include "builtin.h"

enum {
    R_DEFINE,
    R_DELETE,
    R_GET,
    R_SET,
    R_HAS,
    R_GET_OWN,
    R_KEYS,
    R_GET_PROTO,
    R_SET_PROTO,
    R_EXTENSIBLE,
    R_PREVENT
};

/**
 * Convert the result of an internal method (1, 0, -1 for an exception) to a value.
 * @param r (int)
 * @return (JSValue)
 */
static JSValue flag(int r) { return r < 0 ? JS_EXCEPTION : js_bool(r); }

/**
 * Implement Reflect.apply.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue apply(JSCall* c) {
    JList l = {0};
    if (!jv_is_callable(ARG(0)))
        return lib_not_applicable(c->cx, ARG(0));
    if (!lib_list_from_array(c->cx, ARG(2), &l))
        return JS_EXCEPTION;
    return jv_call(c->cx, ARG(0), ARG(1), (int)l.n, l.n ? l.a->v : NULL);
}

/**
 * Implement Reflect.construct.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue construct(JSCall* c) {
    JList l    = {0};
    JSValue nt = c->argc > 2 ? ARG(2) : ARG(0);
    if (!jv_is_ctor(ARG(0)))
        return jerr_value(c->cx, JS_TYPE_ERROR, "%s is not a constructor", ARG(0));
    if (!jv_is_ctor(nt))
        return jerr_value(c->cx, JS_TYPE_ERROR, "%s is not a constructor", nt);
    if (!lib_list_from_array(c->cx, ARG(1), &l))
        return JS_EXCEPTION;
    return jv_construct(c->cx, ARG(0), (int)l.n, l.n ? l.a->v : NULL, nt);
}

/**
 * Implement Reflect.ownKeys: an array of the strings and symbols.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (JSValue)
 */
static JSValue own_keys(JSContext* cx, JSObject* o) {
    JList keys = {0}, out = {0};
    if (!jo_own_keys(cx, o, &keys))
        return JS_EXCEPTION;
    for (u32 i = 0; i < keys.n; i++) {
        if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
            return JS_EXCEPTION;
        jlist_push(cx, &out, key_to_value(cx->rt, keys.a->v[i]));
    }
    return jo_array_from_list(cx, &out);
}

/**
 * Implement the functions of Reflect that take the target object first.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue method(JSCall* c) {
    static const char* const names[] = {"defineProperty",
                                        "deleteProperty",
                                        "get",
                                        "set",
                                        "has",
                                        "getOwnPropertyDescriptor",
                                        "ownKeys",
                                        "getPrototypeOf",
                                        "setPrototypeOf",
                                        "isExtensible",
                                        "preventExtensions"};
    JSContext* cx                    = c->cx;
    JSValue t                        = ARG(0);
    if (!v_obj(t))
        return jerr_type(cx, "Reflect.%s called on non-object", names[c->magic]);
    JSObject* o = as_obj(t);
    PropKey k   = 0;
    PropDesc d;
    if (c->magic <= R_GET_OWN && !jv_to_key(cx, ARG(1), &k))
        return JS_EXCEPTION;
    switch (c->magic) {
    case R_DEFINE:
        return jo_to_desc(cx, ARG(2), &d) ? flag(jo_define(cx, o, k, &d)) : JS_EXCEPTION;
    case R_DELETE:
        return flag(jo_delete(cx, o, k));
    case R_GET:
        return jo_get(cx, o, k, c->argc > 2 ? ARG(2) : t);
    case R_SET:
        return flag(jo_set(cx, o, k, ARG(2), c->argc > 3 ? ARG(3) : t));
    case R_HAS:
        return flag(jo_has(cx, o, k));
    case R_GET_OWN: {
        int r = jo_get_own(cx, o, k, &d);
        return r < 0 ? JS_EXCEPTION : r ? jo_from_desc(cx, &d) : JS_UNDEFINED;
    }
    case R_KEYS:
        return own_keys(cx, o);
    case R_GET_PROTO:
        return jo_get_proto(cx, o);
    case R_SET_PROTO:
        if (!v_obj(ARG(1)) && !js_is_null(ARG(1)))
            return jerr_value(cx, JS_TYPE_ERROR,
                              "Object prototype may only be an Object or null: %s", ARG(1));
        return flag(jo_set_proto(cx, o, ARG(1)));
    case R_EXTENSIBLE:
        return flag(jo_is_extensible(cx, o));
    default:
        return flag(jo_prevent_ext(cx, o));
    }
}

/**
 * Create the Reflect object.
 * @param cx (JSContext*)
 * @return (void)
 */
void js_init_reflect(JSContext* cx) {
    static const JSPropDef defs[] = {
        JS_METHOD("defineProperty", method, 3, R_DEFINE),
        JS_METHOD("deleteProperty", method, 2, R_DELETE),
        JS_METHOD("apply", apply, 3, 0),
        JS_METHOD("construct", construct, 2, 0),
        JS_METHOD("get", method, 2, R_GET),
        JS_METHOD("getOwnPropertyDescriptor", method, 2, R_GET_OWN),
        JS_METHOD("getPrototypeOf", method, 1, R_GET_PROTO),
        JS_METHOD("has", method, 2, R_HAS),
        JS_METHOD("isExtensible", method, 1, R_EXTENSIBLE),
        JS_METHOD("ownKeys", method, 1, R_KEYS),
        JS_METHOD("preventExtensions", method, 1, R_PREVENT),
        JS_METHOD("set", method, 3, R_SET),
        JS_METHOD("setPrototypeOf", method, 2, R_SET_PROTO),
        JS_STRC("@@toStringTag", "Reflect"),
    };
    JSValue r = js_object(cx);
    JB_PROPS(cx, r, defs);
    jb_global(cx, "Reflect", r);
}
