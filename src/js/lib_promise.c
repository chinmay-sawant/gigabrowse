#include "builtin.h"

/**
 * Implement the Promise constructor; an executor that throws rejects the promise.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue promise_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    if (js_is_undefined(c->new_target))
        return jerr_type(cx, "Promise constructor cannot be invoked without 'new'");
    if (!jv_is_callable(ARG(0)))
        return jerr_value(cx, JS_TYPE_ERROR, "Promise resolver %s is not a function", ARG(0));
    JSValue proto = TRY(jo_create_from_ctor(cx, c->new_target, I_PromisePrototype));
    JSPromise* p  = (JSPromise*)jo_new_class(cx, C_PROMISE, sizeof(JSPromise), proto);
    p->result     = JS_UNDEFINED;
    JSValue f[2];
    jp_make_resolvers(cx, p, &f[0], &f[1]);
    if (jv_call(cx, ARG(0), JS_UNDEFINED, 2, f) == JS_EXCEPTION) {
        if (cx->rt->terminating)
            return JS_EXCEPTION;
        JSValue e = js_take_exception(cx);
        TRY(jv_call(cx, f[1], JS_UNDEFINED, 1, &e));
    }
    return vcell(p);
}

/**
 * Implement Promise.prototype.then.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue then(JSCall* c) {
    if (!js_is_promise(c->this_val))
        return jb_incompatible(c->cx, "Promise.prototype.then", c->this_val);
    return jp_then(c->cx, c->this_val, ARG(0), ARG(1));
}

/**
 * Implement Promise.prototype.catch by calling then.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue catch_(JSCall* c) {
    JSValue a[2] = {JS_UNDEFINED, ARG(0)};
    return jv_invoke(c->cx, c->this_val, c->cx->rt->atoms[A_then], 2, a);
}

/**
 * Return the captured value, or throw it when magic is set.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue value_thunk(JSCall* c) {
    JSValue v = js_closure_get(c->callee, 0);
    return c->magic ? js_throw(c->cx, v) : v;
}

/**
 * Handler made by finally(): call onFinally, await its result, then pass the outcome on.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue finally_step(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue r = TRY(jv_call(cx, js_closure_get(c->callee, 0), JS_UNDEFINED, 0, NULL)), v = ARG(0);
    JSValue p  = TRY(jp_promise_resolve(cx, js_closure_get(c->callee, 1), r));
    JSValue th = js_closure(cx, S(""), value_thunk, 0, c->magic, &v, 1);
    return jv_invoke(cx, p, AK(then), 1, &th);
}

/**
 * Implement Promise.prototype.finally by calling then with two wrapped handlers.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue finally_(JSCall* c) {
    JSContext* cx = c->cx;
    if (!v_obj(c->this_val))
        return jb_incompatible(cx, "Promise.prototype.finally", c->this_val);
    JSValue ctor = TRY(jo_species_ctor(cx, c->this_val, cx->in[I_Promise])),
            a[2] = {ARG(0), ARG(0)};
    if (jv_is_callable(ARG(0))) {
        JSValue caps[2] = {ARG(0), ctor};
        a[0]            = js_closure(cx, S(""), finally_step, 1, 0, caps, 2);
        a[1]            = js_closure(cx, S(""), finally_step, 1, 1, caps, 2);
    }
    return jv_invoke(cx, c->this_val, AK(then), 2, a);
}

/**
 * Implement Promise.resolve for any constructor as this.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue resolve(JSCall* c) {
    if (!v_obj(c->this_val))
        return jerr_type(c->cx, "PromiseResolve called on non-object");
    return jp_promise_resolve(c->cx, c->this_val, ARG(0));
}

/**
 * Implement Promise.reject for any constructor as this.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue reject(JSCall* c) {
    PromiseCap cap;
    JSValue v = ARG(0);
    if (!v_obj(c->this_val))
        return jerr_type(c->cx, "PromiseResolve called on non-object");
    if (c->this_val == c->cx->in[I_Promise]) {
        JSPromise* p = jp_new(c->cx);
        jp_reject(c->cx, p, v);
        return vcell(p);
    }
    if (!jp_new_cap(c->cx, c->this_val, &cap))
        return JS_EXCEPTION;
    TRY(jv_call(c->cx, cap.reject, JS_UNDEFINED, 1, &v));
    return cap.promise;
}

/**
 * Implement Promise.withResolvers.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue with_resolvers(JSCall* c) {
    JSContext* cx = c->cx;
    PromiseCap cap;
    if (!jp_new_cap(cx, c->this_val, &cap))
        return JS_EXCEPTION;
    JSObject* o = jo_new_plain(cx, 4);
    jo_add(cx, o, AK(promise), cap.promise, PA_WEC);
    jo_add(cx, o, AK(resolve), cap.resolve, PA_WEC);
    jo_add(cx, o, AK(reject), cap.reject, PA_WEC);
    return vcell(o);
}

/**
 * Implement Promise.try: call the function now and turn its outcome into a promise.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue try_(JSCall* c) {
    JSContext* cx = c->cx;
    PromiseCap cap;
    if (!v_obj(c->this_val))
        return jerr_type(cx, "Promise.try called on non-object");
    JSValue r =
        jv_call(cx, ARG(0), JS_UNDEFINED, MAX(c->argc - 1, 0), c->argc ? c->argv + 1 : NULL);
    if (r != JS_EXCEPTION)
        return jp_promise_resolve(cx, c->this_val, r);
    if (cx->rt->terminating)
        return r;
    r = js_take_exception(cx);
    if (!jp_new_cap(cx, c->this_val, &cap))
        return JS_EXCEPTION;
    TRY(jv_call(cx, cap.reject, JS_UNDEFINED, 1, &r));
    return cap.promise;
}

enum { K_ALL, K_ALLSETTLED, K_ANY, K_RACE };

/**
 * Make the AggregateError with which Promise.any rejects.
 * @param cx (JSContext*)
 * @param errors (JSValue)
 * @return (JSValue)
 */
static JSValue aggregate(JSContext* cx, JSValue errors) {
    JSValue e = jerr_new(cx, JS_ERROR, CSTR("All promises were rejected"));
    jshape_set_proto(cx->rt, as_obj(e), cx->in[I_AggregateErrorPrototype]);
    jo_add(cx, as_obj(e), AK(errors), errors, PA_WC);
    return e;
}

/**
 * Count one input as settled; settle the result promise with values after the last one.
 * @param cx (JSContext*)
 * @param st (ValArray*)
 * @param values (JSValue)
 * @param kind (int)
 * @return (JSValue)
 */
static JSValue finish(JSContext* cx, ValArray* st, JSValue values, int kind) {
    st->v[0] = js_int(js_as_int(st->v[0]) - 1);
    if (js_as_int(st->v[0]))
        return JS_UNDEFINED;
    JSValue v = kind == K_ANY ? aggregate(cx, values) : values;
    return jv_call(cx, kind == K_ANY ? st->v[2] : st->v[1], JS_UNDEFINED, 1, &v);
}

/**
 * Handler of one input of a combinator: store its outcome in values, once only.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue element(JSCall* c) {
    JSContext* cx = c->cx;
    Box* used     = (Box*)vptr(js_closure_get(c->callee, 0));
    if (used->v)
        return JS_UNDEFINED;
    used->v        = JS_TRUE;
    JSValue values = js_closure_get(c->callee, 2), v = ARG(0);
    int kind = c->magic & 7;
    if (kind == K_ALLSETTLED) {
        JSObject* o = jo_new_plain(cx, 2);
        jo_add(cx, o, AK(status), c->magic & 8 ? AK(rejected) : AK(fulfilled), PA_WEC);
        jo_add(cx, o, c->magic & 8 ? AK(reason) : AK(value), v, PA_WEC);
        v = vcell(o);
    }
    as_obj(values)->elems[js_as_int(js_closure_get(c->callee, 1))] = v;
    return finish(cx, (ValArray*)vptr(js_closure_get(c->callee, 3)), values, kind);
}

/**
 * Subscribe to every input of a combinator; false on exception, with the iterator still open.
 * @param cx (JSContext*)
 * @param ctor (JSValue)
 * @param kind (int)
 * @param it (Iter*)
 * @param cap (const PromiseCap*)
 * @param res (JSValue)
 * @return (bool)
 */
static bool combine(JSContext* cx, JSValue ctor, int kind, Iter* it, const PromiseCap* cap,
                    JSValue res) {
    ValArray* st     = valarray_new(cx->rt, 4);
    st->v[0]         = js_int(1);
    st->v[1]         = cap->resolve;
    st->v[2]         = cap->reject;
    st->v[3]         = cap->promise;
    JSObject* values = jo_new_array(cx, 0);
    JSValue x;
    int r;
    for (i32 i = 0; (r = iter_step(cx, it, &x)) > 0; i++) {
        JSValue p = jv_call(cx, res, ctor, 1, &x), a[2] = {cap->resolve, cap->reject};
        if (p == JS_EXCEPTION)
            return false;
        if (kind != K_RACE) {
            jo_array_push(cx, values, JS_UNDEFINED);
            JSValue caps[4] = {vcell(gc_alloc(cx->rt, sizeof(Box), T_BOX)), js_int(i),
                               vcell(values), vcell(st)};
            if (kind != K_ANY)
                a[0] = js_closure(cx, S(""), element, 1, kind, caps, 4);
            if (kind != K_ALL)
                a[1] = js_closure(cx, S(""), element, 1, kind | 8, caps, 4);
            st->v[0] = js_int(js_as_int(st->v[0]) + 1);
        }
        if (jv_invoke(cx, p, AK(then), 2, a) == JS_EXCEPTION)
            return false;
    }
    if (r < 0)
        return false;
    return kind == K_RACE || finish(cx, st, vcell(values), kind) != JS_EXCEPTION;
}

/**
 * Tell whether a reaction belongs to a promise combinator, for async stack traces.
 * @param r (const Reaction*)
 * @param kind (int*)
 * @param index (int*)
 * @param promise (JSValue*)
 * @return (bool)
 */
bool jp_combinator_of(const Reaction* r, int* kind, int* index, JSValue* promise) {
    JSValue f =
        v_class(r->on_ok, C_NATIVE) && as_native(r->on_ok)->fn == element ? r->on_ok : r->on_err;
    if (!v_class(f, C_NATIVE) || as_native(f)->fn != element)
        return false;
    *kind    = as_native(f)->magic & 7;
    *index   = js_as_int(js_closure_get(f, 1));
    *promise = ((ValArray*)vptr(js_closure_get(f, 3)))->v[3];
    return true;
}

/**
 * Implement Promise.all, allSettled, any and race (K_*).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue combinator(JSCall* c) {
    JSContext* cx = c->cx;
    PromiseCap cap;
    if (!v_obj(c->this_val))
        return jerr_type(cx, "Promise combinator called on non-object");
    if (!jp_new_cap(cx, c->this_val, &cap))
        return JS_EXCEPTION;
    Iter it     = {.done = true};
    JSValue res = jo_get(cx, as_obj(c->this_val), AK(resolve), c->this_val);
    if (res != JS_EXCEPTION && !jv_is_callable(res))
        res = jerr_type(cx, "Promise resolve or reject function is not callable");
    bool ok = res != JS_EXCEPTION;
    if (ok && (ok = iter_open(cx, ARG(0), false, &it))) {
        ok = combine(cx, c->this_val, c->magic, &it, &cap, res);
        if (!ok && !it.done)
            iter_close(cx, &it, JS_EXCEPTION);
    }
    if (!ok) {
        if (cx->rt->terminating)
            return JS_EXCEPTION;
        JSValue e = js_take_exception(cx);
        TRY(jv_call(cx, cap.reject, JS_UNDEFINED, 1, &e));
    }
    return cap.promise;
}

/**
 * Install Promise and record the intrinsics that await compares with.
 * @param cx (JSContext*)
 * @return (void)
 */
void lib_promise(JSContext* cx) {
    JSValue f = jb_class(cx, "Promise", promise_ctor, 1, 0, JB_CTOR, I_Promise, I_PromisePrototype,
                         JS_UNDEFINED, JS_UNDEFINED),
            p = cx->in[I_PromisePrototype];
    static const JSPropDef st[] = {
        JS_METHOD("all", combinator, 1, K_ALL),
        JS_METHOD("allSettled", combinator, 1, K_ALLSETTLED),
        JS_METHOD("any", combinator, 1, K_ANY),
        JS_METHOD("race", combinator, 1, K_RACE),
        JS_METHOD("resolve", resolve, 1, 0),
        JS_METHOD("reject", reject, 1, 0),
        JS_METHOD("withResolvers", with_resolvers, 0, 0),
        JS_METHOD("try", try_, 1, 0),
        JS_GETTER("@@species", lib_species, 0),
    };
    static const JSPropDef pr[] = {JS_STRC("@@toStringTag", "Promise"),
                                   JS_METHOD("then", then, 2, 0), JS_METHOD("catch", catch_, 1, 0),
                                   JS_METHOD("finally", finally_, 1, 0)};
    JB_PROPS(cx, f, st);
    JB_PROPS(cx, p, pr);
    cx->sh_promise           = jshape_root(cx->rt, p);
    cx->in[I_PromiseThen]    = jo_get(cx, as_obj(p), AK(then), p);
    cx->in[I_PromiseResolve] = jo_get(cx, as_obj(f), AK(resolve), f);
}
