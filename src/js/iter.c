#include "internal.h"

/**
 * Return the slot of an own data property, or -1 when it is absent or an accessor.
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (i32)
 */
static i32 own_slot(JSObject* o, PropKey k) {
    u32 a;
    i32 s = jshape_find(o->shape, k, &a);
    return s >= 0 && !(a & PA_ACC) ? s : -1;
}

/**
 * Tell whether a named property exists on an object or its prototypes, ignoring exotic hooks.
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (bool)
 */
static bool chain_has(JSObject* o, PropKey k) {
    for (; o; o = v_obj(jo_proto(o)) ? as_obj(jo_proto(o)) : NULL) {
        u32 a;
        if (jshape_find(o->shape, k, &a) >= 0)
            return true;
    }
    return false;
}

/**
 * Tell whether iterating the array runs no script, so that it may be indexed directly.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (bool)
 */
bool iter_array_pristine(JSContext* cx, JSValue v) {
    if (!v_class(v, C_ARRAY))
        return false;
    JSObject* o = as_obj(v);
    u32 a;
    if (o->shape != cx->sh_array && (jo_proto(o) != cx->in[I_ArrayPrototype] ||
                                     jshape_find(o->shape, cx->rt->atoms[SYM_iterator], &a) >= 0))
        return false;
    JSObject *ap = as_obj(cx->in[I_ArrayPrototype]), *ip = as_obj(cx->in[I_ArrayIteratorPrototype]);
    typeof(cx->iter_cache)* c = &cx->iter_cache;
    if (c->epoch != cx->rt->epoch || c->ap != ap->shape || c->ip != ip->shape || !c->ap) {
        i32 s = own_slot(ap, cx->rt->atoms[SYM_iterator]), n = own_slot(ip, AK(next));
        c->epoch   = cx->rt->epoch;
        c->ap      = ap->shape;
        c->ip      = ip->shape;
        c->ok      = s >= 0 && n >= 0 && !chain_has(ip, AK(return_));
        c->ap_slot = (u32)MAX(s, 0);
        c->ip_slot = (u32)MAX(n, 0);
    }
    return c->ok && ap->slots[c->ap_slot] == cx->in[I_ArrayProto_values] &&
           ip->slots[c->ip_slot] == cx->in[I_ArrayIteratorNext];
}

/**
 * Call an @@iterator method that was looked up already and fetch next; false on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param method (JSValue)
 * @param r (Iter*)
 * @return (bool)
 */
bool iter_open_method(JSContext* cx, JSValue v, JSValue method, Iter* r) {
    r->done = false;
    r->it   = jv_call(cx, method, v, 0, NULL);
    if (r->it == JS_EXCEPTION)
        return false;
    if (!v_obj(r->it)) {
        jerr_type(cx, "Result of the Symbol.iterator method is not an object");
        return false;
    }
    r->next = jo_get(cx, as_obj(r->it), AK(next), r->it);
    return r->next != JS_EXCEPTION;
}

/**
 * Throw the TypeError for a value that has no iterator.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param async (bool)
 * @return (JSValue)
 */
static JSValue not_iterable(JSContext* cx, JSValue v, bool async) {
    Buf b = {0};
    if (!js_is_nullish(v)) {
        jstr_to_buf(cx->rt, as_str(jv_typeof(cx, v)), &b);
        if (!v_obj(v))
            buf_putc(&b, ' ');
    }
    if (!v_obj(v))
        jv_describe(cx, v, &b);
    jerr_type(cx,
              async ? STR_FMT " is not async iterable"
                    : STR_FMT " is not iterable (cannot read property Symbol(Symbol.iterator))",
              STR_ARG(buf_str(&b)));
    buf_free(&b);
    return JS_EXCEPTION;
}

/**
 * Implement GetIterator, wrapping a sync iterator when async needs it; false on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param async (bool)
 * @param r (Iter*)
 * @return (bool)
 */
bool iter_open(JSContext* cx, JSValue v, bool async, Iter* r) {
    JSRuntime* rt = cx->rt;
    if (js_is_nullish(v)) {
        not_iterable(cx, v, async);
        return false;
    }
    JSValue m = JS_UNDEFINED;
    if (async) {
        m = jv_get_method(cx, v, rt->atoms[SYM_asyncIterator]);
        if (m == JS_EXCEPTION)
            return false;
    }
    if (js_is_undefined(m)) {
        m = jv_get(cx, v, rt->atoms[SYM_iterator]);
        if (m == JS_EXCEPTION)
            return false;
        if (!jv_is_callable(m)) {
            not_iterable(cx, v, async);
            return false;
        }
        if (!iter_open_method(cx, v, m, r))
            return false;
        if (!async)
            return true;
        r->it   = iter_async_from_sync(cx, r->it, r->next);
        r->next = jo_get(cx, as_obj(r->it), AK(next), r->it);
        return r->next != JS_EXCEPTION;
    }
    return iter_open_method(cx, v, m, r);
}

/**
 * Implement IteratorStepValue: 1 with *v set, 0 when done, -1 on exception.
 * @param cx (JSContext*)
 * @param r (Iter*)
 * @param v (JSValue*)
 * @return (int)
 */
int iter_step(JSContext* cx, Iter* r, JSValue* v) {
    if (r->done)
        return 0;
    r->done = true;
    if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
        return -1;
    JSValue x = jv_call(cx, r->next, r->it, 0, NULL);
    if (x == JS_EXCEPTION)
        return -1;
    if (!v_obj(x)) {
        jerr_value(cx, JS_TYPE_ERROR, "Iterator result %s is not an object", x);
        return -1;
    }
    JSObject* o = as_obj(x);
    if (o->shape == cx->sh_iter_result) {
        if (o->slots[1] == JS_TRUE)
            return 0;
        if (o->slots[1] == JS_FALSE) {
            *v      = o->slots[0];
            r->done = false;
            return 1;
        }
    }
    JSValue d = jo_get(cx, o, AK(done), x);
    if (d == JS_EXCEPTION)
        return -1;
    if (jv_truthy(d))
        return 0;
    *v = jo_get(cx, o, AK(value), x);
    if (*v == JS_EXCEPTION)
        return -1;
    r->done = false;
    return 1;
}

/**
 * Implement IteratorClose and return completion; pass JS_EXCEPTION to keep the pending error.
 * @param cx (JSContext*)
 * @param r (Iter*)
 * @param completion (JSValue)
 * @return (JSValue)
 */
JSValue iter_close(JSContext* cx, Iter* r, JSValue completion) {
    JSRuntime* rt = cx->rt;
    if (rt->terminating)
        return JS_EXCEPTION;
    r->done = true;
    if (completion == JS_EXCEPTION) {
        JSValue e = js_take_exception(cx);
        JSValue m = jv_get_method(cx, r->it, AK(return_));
        if (m != JS_EXCEPTION && !js_is_undefined(m))
            jv_call(cx, m, r->it, 0, NULL);
        if (rt->terminating)
            return JS_EXCEPTION;
        return js_throw(cx, e);
    }
    JSValue m = TRY(jv_get_method(cx, r->it, AK(return_)));
    if (js_is_undefined(m))
        return completion;
    JSValue x = TRY(jv_call(cx, m, r->it, 0, NULL));
    if (!v_obj(x))
        return jerr_value(cx, JS_TYPE_ERROR, "%s is not an object", x);
    return completion;
}

/**
 * Append all values of an iterable to a list; false on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param out (JList*)
 * @return (bool)
 */
bool iter_to_list(JSContext* cx, JSValue v, JList* out) {
    if (iter_array_pristine(cx, v)) {
        JSObject* a = as_obj(v);
        for (u32 i = 0; i < a->len; i++) {
            if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
                return false;
            JSValue x = jo_get(cx, a, KEY_INDEX(i), v);
            if (x == JS_EXCEPTION)
                return false;
            jlist_push(cx, out, x);
        }
        return true;
    }
    Iter it;
    JSValue x;
    int r;
    if (!iter_open(cx, v, false, &it))
        return false;
    while ((r = iter_step(cx, &it, &x)) > 0) {
        jlist_push(cx, out, x);
        if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
            return false;
    }
    return r == 0;
}

/**
 * Feed the remaining values to fn, closing the iterator when it stops; false on exception.
 * @param cx (JSContext*)
 * @param it (Iter*)
 * @param fn (bool (*)(JSContext*, JSValue, void*))
 * @param ud (void*)
 * @return (bool)
 */
static bool drain(JSContext* cx, Iter* it, bool (*fn)(JSContext*, JSValue, void*), void* ud) {
    JSValue x;
    int r;
    while ((r = iter_step(cx, it, &x)) > 0)
        if (!fn(cx, x, ud))
            return iter_close(cx, it, cx->rt->has_exc ? JS_EXCEPTION : JS_UNDEFINED) !=
                   JS_EXCEPTION;
    return r == 0;
}

/**
 * Call fn for each value of an iterable until it returns false; false on exception.
 * @param cx (JSContext*)
 * @param iterable (JSValue)
 * @param fn (bool (*)(JSContext*, JSValue, void*))
 * @param ud (void*)
 * @return (bool)
 */
bool js_iterate(JSContext* cx, JSValue iterable, bool (*fn)(JSContext*, JSValue, void*), void* ud) {
    Iter it;
    return iter_open(cx, iterable, false, &it) && drain(cx, &it, fn, ud);
}

/**
 * Iterate like js_iterate with an @@iterator method that was looked up already.
 * @param cx (JSContext*)
 * @param iterable (JSValue)
 * @param m (JSValue)
 * @param fn (bool (*)(JSContext*, JSValue, void*))
 * @param ud (void*)
 * @return (bool)
 */
bool js_iterate_method(JSContext* cx, JSValue iterable, JSValue m,
                       bool (*fn)(JSContext*, JSValue, void*), void* ud) {
    Iter it;
    return iter_open_method(cx, iterable, m, &it) && drain(cx, &it, fn, ud);
}

/**
 * v = the object (0 when exhausted), v2 = next index as a number, kind = 0 keys, 1 values, 2
 * entries
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param kind (int)
 * @return (JSValue)
 */
JSValue iter_array(JSContext* cx, JSValue obj, int kind) {
    JSBoxObj* b = (JSBoxObj*)jo_new_class(cx, C_ARRAY_ITER, sizeof(JSBoxObj),
                                          cx->in[I_ArrayIteratorPrototype]);
    b->v        = obj;
    b->v2       = js_int(0);
    b->kind     = (u32)kind;
    return vcell(b);
}

/**
 * v = sync iterator, v2 = its next method
 * @param cx (JSContext*)
 * @param sync_it (JSValue)
 * @param next (JSValue)
 * @return (JSValue)
 */
JSValue iter_async_from_sync(JSContext* cx, JSValue sync_it, JSValue next) {
    JSBoxObj* b = (JSBoxObj*)jo_new_class(cx, C_ASYNC_FROM_SYNC, sizeof(JSBoxObj),
                                          cx->in[I_AsyncFromSyncIteratorPrototype]);
    b->v        = sync_it;
    b->v2       = next;
    return vcell(b);
}
