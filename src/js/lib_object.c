#include "builtin.h"

/**
 * Implement the Object constructor: convert to an object or create one.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue object_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    if (!js_is_undefined(c->new_target) && c->new_target != c->callee) {
        JSValue p = TRY(jo_create_from_ctor(cx, c->new_target, I_ObjectPrototype));
        return vcell(jo_new(cx, p));
    }
    return js_is_nullish(ARG(0)) ? js_object(cx) : js_to_object(cx, ARG(0));
}

#define OBJ(v)                                                                                     \
    ({                                                                                             \
        JSValue o_ = js_to_object(cx, (v));                                                        \
        if (o_ == JS_EXCEPTION)                                                                    \
            return JS_EXCEPTION;                                                                   \
        as_obj(o_);                                                                                \
    })

/**
 * Turn an internal method's 1, 0 or -1 into true, false or JS_EXCEPTION.
 * @param r (int)
 * @return (JSValue)
 */
static JSValue bool_or_throw(int r) { return r < 0 ? JS_EXCEPTION : js_bool(r); }

/**
 * Implement Object.getPrototypeOf.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue get_proto_of(JSCall* c) {
    JSContext* cx = c->cx;
    return jo_get_proto(cx, OBJ(ARG(0)));
}

/**
 * Implement Object.setPrototypeOf, saying why a change was refused.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue set_proto_of(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue o = ARG(0), p = ARG(1);
    if (js_is_nullish(o))
        return jerr_type(cx, "Object.setPrototypeOf called on null or undefined");
    if (!v_obj(p) && !js_is_null(p))
        return jerr_value(cx, JS_TYPE_ERROR, "Object prototype may only be an Object or null: %s",
                          p);
    if (!v_obj(o))
        return o;
    int r = jo_set_proto(cx, as_obj(o), p);
    if (r < 0)
        return JS_EXCEPTION;
    if (r)
        return o;
    if (vptr(o)->cls == C_PROXY)
        return jerr_type(
            cx, "'setPrototypeOf' on proxy: trap returned falsish for property 'undefined'");
    if (as_obj(o)->h.flags2 & OF2_IMMUTABLE_PROTO)
        return jerr_value(cx, JS_TYPE_ERROR,
                          "Immutable prototype object '%s' cannot have their prototype set", o);
    if (as_obj(o)->h.flags & OF_NOEXT)
        return jerr_value(cx, JS_TYPE_ERROR, "%s is not extensible", o);
    return jerr_type(cx, "Cyclic __proto__ value");
}

/**
 * Implement ObjectDefineProperties; false on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param props (JSValue)
 * @return (bool)
 */
static bool define_all(JSContext* cx, JSObject* o, JSValue props) {
    JSValue pv = js_to_object(cx, props);
    if (pv == JS_EXCEPTION)
        return false;
    JSObject* p = as_obj(pv);
    JList keys = {0}, descs = {0};
    if (!jo_own_keys(cx, p, &keys))
        return false;
    u32 n = 0;
    PropDesc d;
    for (u32 i = 0; i < keys.n; i++) {
        int r = jo_get_own(cx, p, keys.a->v[i], &d);
        if (r < 0)
            return false;
        if (!r || !(d.flags & PA_E))
            continue;
        JSValue v = jo_get(cx, p, keys.a->v[i], pv);
        if (v == JS_EXCEPTION || !jo_to_desc(cx, v, &d))
            return false;
        JSValue parts[5] = {keys.a->v[i], d.value, d.get, d.set, js_int(d.flags)};
        for (int j = 0; j < 5; j++)
            jlist_push(cx, &descs, parts[j]);
        n++;
    }
    for (u32 i = 0; i < n; i++) {
        JSValue* v = &descs.a->v[i * 5];
        d          = (PropDesc){v[1], v[2], v[3], (u16)js_as_int(v[4])};
        if (!jo_define_or_throw(cx, o, v[0], &d))
            return false;
    }
    return true;
}

/**
 * Implement Object.create.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue create(JSCall* c) {
    JSContext* cx = c->cx;
    if (!v_obj(ARG(0)) && !js_is_null(ARG(0)))
        return jerr_value(cx, JS_TYPE_ERROR, "Object prototype may only be an Object or null: %s",
                          ARG(0));
    JSObject* o = jo_new(cx, ARG(0));
    return js_is_undefined(ARG(1)) || define_all(cx, o, ARG(1)) ? vcell(o) : JS_EXCEPTION;
}

/**
 * Implement Object.defineProperties.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue define_properties(JSCall* c) {
    if (!v_obj(ARG(0)))
        return jerr_type(c->cx, "Object.defineProperties called on non-object");
    return define_all(c->cx, as_obj(ARG(0)), ARG(1)) ? ARG(0) : JS_EXCEPTION;
}

/**
 * Implement Object.defineProperty.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue define_property(JSCall* c) {
    PropKey k;
    PropDesc d;
    if (!v_obj(ARG(0)))
        return jerr_type(c->cx, "Object.defineProperty called on non-object");
    if (!jv_to_key(c->cx, ARG(1), &k) || !jo_to_desc(c->cx, ARG(2), &d) ||
        !jo_define_or_throw(c->cx, as_obj(ARG(0)), k, &d))
        return JS_EXCEPTION;
    return ARG(0);
}

/**
 * Implement Object.getOwnPropertyDescriptor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue get_own_desc(JSCall* c) {
    JSContext* cx = c->cx;
    JSObject* o   = OBJ(ARG(0));
    PropKey k;
    PropDesc d;
    if (!jv_to_key(cx, ARG(1), &k))
        return JS_EXCEPTION;
    int r = jo_get_own(cx, o, k, &d);
    return r < 0 ? JS_EXCEPTION : r ? jo_from_desc(cx, &d) : JS_UNDEFINED;
}

/**
 * Implement Object.getOwnPropertyDescriptors.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue get_own_descs(JSCall* c) {
    JSContext* cx = c->cx;
    JSObject *o = OBJ(ARG(0)), *res = jo_new_plain(cx, 4);
    JList keys = {0};
    if (!jo_own_keys(cx, o, &keys))
        return JS_EXCEPTION;
    for (u32 i = 0; i < keys.n; i++) {
        PropDesc d;
        int r = jo_get_own(cx, o, keys.a->v[i], &d);
        if (r < 0)
            return JS_EXCEPTION;
        if (r && !jo_create_data(cx, res, keys.a->v[i], jo_from_desc(cx, &d)))
            return JS_EXCEPTION;
    }
    return vcell(res);
}

/**
 * Implement Object.getOwnPropertyNames and getOwnPropertySymbols.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue own_names(JSCall* c) {
    JSContext* cx = c->cx;
    JSObject* o   = OBJ(ARG(0));
    JList keys = {0}, out = {0};
    if (!jo_own_keys(cx, o, &keys))
        return JS_EXCEPTION;
    for (u32 i = 0; i < keys.n; i++) {
        if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
            return JS_EXCEPTION;
        if (key_is_symbol(keys.a->v[i]) == (bool)c->magic)
            jlist_push(cx, &out, key_to_value(cx->rt, keys.a->v[i]));
    }
    return jo_array_from_list(cx, &out);
}

/**
 * Object.keys, values and entries of an object without elements, accessors and special behaviour.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param what (int) 0 keys, 1 values, 2 entries
 * @return (JSValue) 0 for other objects
 */
static JSValue plain_entries(JSContext* cx, JSObject* o, int what) {
    ValArray* names = jo_plain_names(cx, o);
    if (!names)
        return 0;
    u32 n = names->h.aux, k = 0;
    const Shape* s = o->shape;
    JSObject* out  = jo_new_array(cx, n);
    if (!what && n)
        memcpy(out->elems, names->v, (size_t)n * 8);
    for (u32 i = 0; what && i < s->n; i++) {
        u64 p = s->table->props[i];
        if (!(PROP_ATTRS(p) & PA_E) || vptr(PROP_KEY(p))->type != T_STRING)
            continue;
        JSValue v = o->slots[i];
        if (PROP_ATTRS(p) & PA_ACC || !v)
            return 0;
        out->elems[k++] = what == 1 ? v : js_array(cx, (JSValue[]){PROP_KEY(p), v}, 2);
    }
    out->nelems = out->len = n;
    return vcell(out);
}

/**
 * Implement Object.keys, values and entries.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue entries(JSCall* c) {
    JSContext* cx = c->cx;
    JSObject* o   = OBJ(ARG(0));
    JList keys = {0}, out = {0};
    JSValue plain = plain_entries(cx, o, c->magic);
    if (plain)
        return plain;
    if (!jo_own_keys(cx, o, &keys))
        return JS_EXCEPTION;
    for (u32 i = 0; i < keys.n; i++) {
        PropKey k = keys.a->v[i];
        PropDesc d;
        if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
            return JS_EXCEPTION;
        if (key_is_symbol(k))
            continue;
        int r = jo_get_own(cx, o, k, &d);
        if (r < 0)
            return JS_EXCEPTION;
        if (!r || !(d.flags & PA_E))
            continue;
        if (c->magic == 0) {
            jlist_push(cx, &out, key_to_value(cx->rt, k));
            continue;
        }
        JSValue v = d.value;
        if (d.flags & PA_ACC || o->h.flags & OF_EXOTIC)
            v = TRY(jo_get(cx, o, k, vcell(o)));
        if (c->magic == 2) {
            JSValue pair[2] = {key_to_value(cx->rt, k), v};
            v               = js_array(cx, pair, 2);
        }
        jlist_push(cx, &out, v);
    }
    return jo_array_from_list(cx, &out);
}

/**
 * Implement Object.assign.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue assign(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue to    = TRY(js_to_object(cx, ARG(0)));
    for (int i = 1; i < c->argc; i++) {
        if (js_is_nullish(c->argv[i]))
            continue;
        JSValue from = TRY(js_to_object(cx, c->argv[i]));
        JList keys   = {0};
        if (!jo_own_keys(cx, as_obj(from), &keys))
            return JS_EXCEPTION;
        for (u32 j = 0; j < keys.n; j++) {
            PropDesc d;
            PropKey k = keys.a->v[j];
            int r     = jo_get_own(cx, as_obj(from), k, &d);
            if (r < 0)
                return JS_EXCEPTION;
            if (!r || !(d.flags & PA_E))
                continue;
            JSValue v = d.value;
            if (d.flags & PA_ACC || vptr(from)->flags & OF_EXOTIC)
                v = TRY(jo_get(cx, as_obj(from), k, from));
            if (jv_set(cx, to, k, v, true) < 0)
                return JS_EXCEPTION;
        }
    }
    return to;
}

/**
 * Implement Object.seal, freeze and preventExtensions.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue integrity(JSCall* c) {
    JSValue v = ARG(0);
    if (!v_obj(v))
        return v;
    int r = c->magic == 2 ? jo_prevent_ext(c->cx, as_obj(v))
                          : jo_set_integrity(c->cx, as_obj(v), c->magic);
    if (r == 0 && as_obj(v)->h.cls == C_PROXY)
        return jerr_type(c->cx, "'preventExtensions' on proxy: trap returned falsish");
    if (r == 0)
        return jerr_type(c->cx, c->magic == 1 ? "Cannot freeze"
                                : c->magic    ? "Cannot prevent extensions"
                                              : "Cannot seal");
    return r < 0 ? JS_EXCEPTION : v;
}

/**
 * Implement Object.isSealed, isFrozen and isExtensible.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue test_integrity(JSCall* c) {
    if (!v_obj(ARG(0)))
        return js_bool(c->magic != 2);
    JSObject* o = as_obj(ARG(0));
    return bool_or_throw(c->magic == 2 ? jo_is_extensible(c->cx, o)
                                       : jo_test_integrity(c->cx, o, c->magic));
}

/**
 * Implement Object.is.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue is(JSCall* c) { return js_bool(jv_same_value(ARG(0), ARG(1))); }

/**
 * Implement Object.hasOwn and Object.prototype.hasOwnProperty.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue has_own(JSCall* c) {
    JSContext* cx = c->cx;
    PropKey k;
    PropDesc d;
    JSObject* o = NULL;
    if (c->magic)
        o = OBJ(ARG(0));
    if (!jv_to_key(cx, ARG(c->magic), &k))
        return JS_EXCEPTION;
    if (!o)
        o = OBJ(c->this_val);
    return bool_or_throw(jo_get_own(cx, o, k, &d));
}

typedef struct FromEntries {
    JSObject* o;
} FromEntries;

/**
 * Define one [key, value] item on the object that ud holds; false on exception.
 * @param cx (JSContext*)
 * @param item (JSValue)
 * @param ud (void*)
 * @return (bool)
 */
static bool add_entry(JSContext* cx, JSValue item, void* ud) {
    PropKey k;
    if (!v_obj(item)) {
        jerr_value(cx, JS_TYPE_ERROR, "Iterator value %s is not an entry object", item);
        return false;
    }
    JSValue kv = jo_get(cx, as_obj(item), KEY_INDEX(0), item);
    if (kv == JS_EXCEPTION)
        return false;
    JSValue v = jo_get(cx, as_obj(item), KEY_INDEX(1), item);
    return v != JS_EXCEPTION && jv_to_key(cx, kv, &k) &&
           jo_create_data(cx, ((FromEntries*)ud)->o, k, v);
}

/**
 * Implement Object.fromEntries.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue from_entries(JSCall* c) {
    FromEntries f = {jo_new_plain(c->cx, 4)};
    if (js_is_nullish(ARG(0)))
        return jerr_value(c->cx, JS_TYPE_ERROR, "%s is not iterable", ARG(0));
    return js_iterate(c->cx, ARG(0), add_entry, &f) ? vcell(f.o) : JS_EXCEPTION;
}

/**
 * Shared by Object.groupBy and Map.groupBy: groups in first-seen order.
 * @param c (JSCall*)
 * @param map (bool)
 * @return (JSValue)
 */
JSValue lib_group_by(JSCall* c, bool map) {
    JSContext* cx = c->cx;
    if (js_is_nullish(ARG(0)))
        return jerr_value(cx, JS_TYPE_ERROR, "%s is not iterable", ARG(0));
    if (!jv_is_callable(ARG(1)))
        return jerr_value(cx, JS_TYPE_ERROR, "%s is not a function", ARG(1));
    Iter it;
    JSValue x;
    if (!iter_open(cx, ARG(0), false, &it))
        return JS_EXCEPTION;
    HashTab* t = hash_new(cx->rt);
    int r;
    for (i32 i = 0; (r = iter_step(cx, &it, &x)) > 0; i++) {
        JSValue a[2] = {x, js_int(i)}, key = jv_call(cx, ARG(1), JS_UNDEFINED, 2, a);
        PropKey k;
        if (key == JS_EXCEPTION || (!map && !jv_to_key(cx, key, &k)))
            return iter_close(cx, &it, JS_EXCEPTION);
        if (!map)
            key = k;
        JSValue g = hash_get(cx->rt, t, key);
        if (!g) {
            g = vcell(jo_new_array(cx, 0));
            t = hash_set(cx->rt, t, key, g);
        }
        jo_array_push(cx, as_obj(g), x);
    }
    if (r < 0)
        return JS_EXCEPTION;
    if (map) {
        JSMap* m = (JSMap*)jo_new_class(cx, C_MAP, sizeof(JSMap), cx->in[I_MapPrototype]);
        m->t     = t;
        return vcell(m);
    }
    JSObject* o = jo_new(cx, JS_NULL);
    for (u32 i = 0; i < t->used; i++)
        if (t->e[i].key)
            jo_create_data(cx, o, t->e[i].key, t->e[i].val);
    return vcell(o);
}

/**
 * Implement Object.groupBy.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue group_by(JSCall* c) { return lib_group_by(c, false); }

/**
 * Implement Object.prototype.toString.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue to_string(JSCall* c) {
    JSContext* cx = c->cx;
    if (js_is_undefined(c->this_val))
        return CSTR("[object Undefined]");
    if (js_is_null(c->this_val))
        return CSTR("[object Null]");
    JSObject* o = OBJ(c->this_val);
    int arr     = jv_is_array(cx, vcell(o));
    if (arr < 0) {
        if (cx->rt->terminating)
            return JS_EXCEPTION;
        js_take_exception(cx);
        return jerr_type(
            cx, "Cannot perform 'Object.prototype.toString' on a proxy that has been revoked");
    }
    JSValue tag = TRY(jo_get(cx, o, cx->rt->atoms[SYM_toStringTag], vcell(o)));
    if (!v_str(tag)) {
        const char* n = "Object";
        if (arr)
            n = "Array";
        else if (o->h.flags & OF_CALLABLE)
            n = "Function";
        else
            switch (o->h.cls) {
            case C_ERROR:
            case C_BOOLEAN:
            case C_NUMBER:
            case C_STRING:
            case C_ARGUMENTS:
            case C_MAPPED_ARGS:
            case C_DATE:
            case C_REGEXP:
                n = js_classes[o->h.cls].name;
                break;
            default:
                break;
            }
        if (n[0] == 'O')
            return AK(obj_Object);
        char b[40];
        snprintf(b, sizeof b, "[object %s]", n);
        return CSTR(b);
    }
    JSValue r = TRY(jstr_concat(cx, as_str(CSTR("[object ")), as_str(tag)));
    return jstr_concat(cx, as_str(r), as_str(CSTR("]")));
}

/**
 * Implement Object.prototype.toLocaleString.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue to_locale_string(JSCall* c) {
    return jv_invoke(c->cx, c->this_val, c->cx->rt->atoms[A_toString], 0, NULL);
}

/**
 * Implement Object.prototype.valueOf.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue value_of(JSCall* c) { return js_to_object(c->cx, c->this_val); }

/**
 * Implement Object.prototype.isPrototypeOf.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue is_prototype_of(JSCall* c) {
    JSContext* cx = c->cx;
    if (!v_obj(ARG(0)))
        return JS_FALSE;
    JSObject* o = OBJ(c->this_val);
    for (JSValue v = ARG(0);;) {
        v = TRY(jo_get_proto(cx, as_obj(v)));
        if (!v_obj(v))
            return JS_FALSE;
        if (as_obj(v) == o)
            return JS_TRUE;
    }
}

/**
 * Implement Object.prototype.propertyIsEnumerable.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue property_is_enumerable(JSCall* c) {
    JSContext* cx = c->cx;
    PropKey k;
    PropDesc d;
    if (!jv_to_key(cx, ARG(0), &k))
        return JS_EXCEPTION;
    int r = jo_get_own(cx, OBJ(c->this_val), k, &d);
    return r < 0 ? JS_EXCEPTION : js_bool(r && d.flags & PA_E);
}

/**
 * Getter of Object.prototype.__proto__.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue proto_get(JSCall* c) {
    JSContext* cx = c->cx;
    return jo_get_proto(cx, OBJ(c->this_val));
}

/**
 * Setter of Object.prototype.__proto__, which ignores values that are no prototype.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue proto_set(JSCall* c) {
    JSValue o = c->this_val, p = ARG(0);
    if (js_is_nullish(o))
        return jerr_type(c->cx, "Object.prototype.__proto__ called on null or undefined");
    if ((!v_obj(p) && !js_is_null(p)) || !v_obj(o))
        return JS_UNDEFINED;
    int r = jo_set_proto(c->cx, as_obj(o), p);
    if (r)
        return r < 0 ? JS_EXCEPTION : JS_UNDEFINED;
    if (as_obj(o)->h.flags2 & OF2_IMMUTABLE_PROTO)
        return jerr_value(c->cx, JS_TYPE_ERROR,
                          "Immutable prototype object '%s' cannot have their prototype set", o);
    return as_obj(o)->h.flags & OF_NOEXT
               ? jerr_value(c->cx, JS_TYPE_ERROR, "%s is not extensible", o)
               : jerr_type(c->cx, "Cyclic __proto__ value");
}

/**
 * Implement __defineGetter__ and __defineSetter__.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue define_getter(JSCall* c) {
    JSContext* cx = c->cx;
    JSObject* o   = OBJ(c->this_val);
    PropKey k;
    if (!jv_is_callable(ARG(1)))
        return jerr_type(cx, "Object.prototype.%s: Expecting function",
                         c->magic ? "__defineSetter__" : "__defineGetter__");
    PropDesc d = {.value = JS_UNDEFINED,
                  .get   = ARG(1),
                  .set   = ARG(1),
                  .flags = (u16)(PA_E | PA_C | PA_ACC | PD_HAS_E | PD_HAS_C |
                                 (c->magic ? PD_HAS_SET : PD_HAS_GET))};
    return jv_to_key(cx, ARG(0), &k) && jo_define_or_throw(cx, o, k, &d) ? JS_UNDEFINED
                                                                         : JS_EXCEPTION;
}

/**
 * Implement __lookupGetter__ and __lookupSetter__ (magic 1).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue lookup_getter(JSCall* c) {
    JSContext* cx = c->cx;
    JSObject* o   = OBJ(c->this_val);
    PropKey k;
    if (!jv_to_key(cx, ARG(0), &k))
        return JS_EXCEPTION;
    for (;;) {
        PropDesc d;
        int r = jo_get_own(cx, o, k, &d);
        if (r < 0)
            return JS_EXCEPTION;
        if (r)
            return !PD_IS_ACC(&d) ? JS_UNDEFINED : c->magic ? d.set : d.get;
        JSValue p = TRY(jo_get_proto(cx, o));
        if (!v_obj(p))
            return JS_UNDEFINED;
        o = as_obj(p);
    }
}

static const JSPropDef statics[] = {
    JS_METHOD("assign", assign, 2, 0),
    JS_METHOD("getOwnPropertyDescriptor", get_own_desc, 2, 0),
    JS_METHOD("getOwnPropertyDescriptors", get_own_descs, 1, 0),
    JS_METHOD("getOwnPropertyNames", own_names, 1, 0),
    JS_METHOD("getOwnPropertySymbols", own_names, 1, 1),
    JS_METHOD("hasOwn", has_own, 2, 1),
    JS_METHOD("is", is, 2, 0),
    JS_METHOD("preventExtensions", integrity, 1, 2),
    JS_METHOD("seal", integrity, 1, 0),
    JS_METHOD("create", create, 2, 0),
    JS_METHOD("defineProperties", define_properties, 2, 0),
    JS_METHOD("defineProperty", define_property, 3, 0),
    JS_METHOD("freeze", integrity, 1, 1),
    JS_METHOD("getPrototypeOf", get_proto_of, 1, 0),
    JS_METHOD("setPrototypeOf", set_proto_of, 2, 0),
    JS_METHOD("isExtensible", test_integrity, 1, 2),
    JS_METHOD("isFrozen", test_integrity, 1, 1),
    JS_METHOD("isSealed", test_integrity, 1, 0),
    JS_METHOD("keys", entries, 1, 0),
    JS_METHOD("entries", entries, 1, 2),
    JS_METHOD("fromEntries", from_entries, 1, 0),
    JS_METHOD("values", entries, 1, 1),
    JS_METHOD("groupBy", group_by, 2, 0),
};
static const JSPropDef protos[] = {
    JS_METHOD("__defineGetter__", define_getter, 2, 0),
    JS_METHOD("__defineSetter__", define_getter, 2, 1),
    JS_METHOD("hasOwnProperty", has_own, 1, 0),
    JS_METHOD("__lookupGetter__", lookup_getter, 1, 0),
    JS_METHOD("__lookupSetter__", lookup_getter, 1, 1),
    JS_METHOD("isPrototypeOf", is_prototype_of, 1, 0),
    JS_METHOD("propertyIsEnumerable", property_is_enumerable, 1, 0),
    JS_METHOD("valueOf", value_of, 0, 0),
    {.name   = "__proto__",
     .kind   = JS_DEF_ACCESSOR,
     .attrs  = JS_CONFIGURABLE,
     .fn     = proto_get,
     .setter = proto_set},
    JS_METHOD("toLocaleString", to_locale_string, 0, 0),
};

/**
 * Install Object and the methods of Object.prototype.
 * @param cx (JSContext*)
 * @return (void)
 */
void lib_object(JSContext* cx) {
    JSValue p = cx->in[I_ObjectPrototype],
            f = jb_class(cx, "Object", object_ctor, 1, 0, JB_CTOR, I_Object, I_ObjectPrototype, p,
                         JS_UNDEFINED);
    JB_PROPS(cx, f, statics);
    JB_PROPS(cx, p, protos);
    cx->in[I_ObjProto_toString] = jb_method(cx, p, "toString", to_string, 0, 0);
}
