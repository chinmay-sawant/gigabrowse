#include "internal.h"
#include "typed.h"

enum { P_PENDING, P_FULFILLED, P_REJECTED };

/**
 * Queue a microtask with copies of its arguments and tell the host about it.
 * @param cx (JSContext*)
 * @param fn (JobFn)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (void)
 */
void jp_enqueue(JSContext* cx, JobFn fn, int argc, const JSValue* argv) {
    JSRuntime* rt = cx->rt;
    ValArray* a   = valarray_new(rt, (u32)MAX(argc, 1));
    if (argc)
        memcpy(a->v, argv, (size_t)argc * 8);
    if (rt->job_n == rt->job_cap) {
        u32 nc  = rt->job_cap ? rt->job_cap * 2 : 64;
        Job* nj = xmalloc(nc * sizeof(Job));
        for (u32 i = 0; i < rt->job_n; i++)
            nj[i] = rt->jobs[(rt->job_head + i) & (rt->job_cap - 1)];
        free(rt->jobs);
        rt->jobs     = nj;
        rt->job_cap  = nc;
        rt->job_head = 0;
    }
    rt->jobs[(rt->job_head + rt->job_n++) & (rt->job_cap - 1)] = (Job){fn, cx, a, argc};
    if (rt->hooks.job_enqueued)
        rt->hooks.job_enqueued(cx);
}

/**
 * Run microtasks until none is left; false when the interrupt hook stopped the script.
 * @param rt (JSRuntime*)
 * @return (bool)
 */
bool js_run_jobs(JSRuntime* rt) {
    if (rt->running_jobs)
        return true;
    rt->running_jobs = true;
    while (rt->job_n || (rt->async_waits && jatomics_poll(rt))) {
        if (!rt->job_n)
            continue;
        Job j        = rt->jobs[rt->job_head];
        rt->job_head = (rt->job_head + 1) & (rt->job_cap - 1);
        rt->job_n--;
        JSContext* volatile cx  = j.cx;
        ValArray* volatile args = j.args;
        if (cx->halted)
            continue;
        if (rt->hooks.job_begins)
            rt->hooks.job_begins(cx);
        const bool go = --rt->budget >= 0 || jerr_interrupt(cx);
        if (!go || j.fn(cx, j.argc, args->v) == JS_EXCEPTION || rt->has_exc) {
            bool stop = rt->terminating;
            JSValue e = js_take_exception(cx);
            if (stop) {
                rt->running_jobs = false;
                return false;
            }
            if (rt->job_error)
                rt->job_error(cx, e, rt->job_error_ud);
        }
        rt->nkept      = 0;
        rt->kept_alive = NULL;
    }
    rt->nkept        = 0;
    rt->kept_alive   = NULL;
    rt->running_jobs = false;
    return true;
}

/**
 * Job that calls the function argv[0] with the remaining arguments.
 * @param cx (JSContext*)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
static JSValue call_job(JSContext* cx, int argc, const JSValue* argv) {
    return jv_call(cx, argv[0], JS_UNDEFINED, argc - 1, argv + 1);
}

/**
 * Queue a microtask that calls fn, as queueMicrotask does.
 * @param cx (JSContext*)
 * @param fn (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (void)
 */
void js_enqueue_job(JSContext* cx, JSValue fn, int argc, const JSValue* argv) {
    JList l = {0};
    jlist_push(cx, &l, fn);
    for (int i = 0; i < argc; i++)
        jlist_push(cx, &l, argv[i]);
    jp_enqueue(cx, call_job, (int)l.n, l.a->v);
}

/**
 * Implement NewPromiseReactionJob, or resume the coroutine that awaited the promise.
 * @param cx (JSContext*)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
static JSValue reaction_job(JSContext* cx, int argc, const JSValue* argv) {
    Reaction* r = (Reaction*)vptr(argv[0]);
    JSValue v   = argv[1];
    bool ok     = argv[2] == JS_TRUE;
    if (r->co) {
        vm_await_settled(cx, r->co, ok, v);
        return cx->rt->terminating ? JS_EXCEPTION : JS_UNDEFINED;
    }
    JSValue h = ok ? r->on_ok : r->on_err;
    if (jv_is_callable(h)) {
        v  = jv_call(cx, h, JS_UNDEFINED, 1, &v);
        ok = v != JS_EXCEPTION;
        if (!ok) {
            if (cx->rt->terminating)
                return JS_EXCEPTION;
            v = js_take_exception(cx);
        }
    }
    if (js_is_undefined(r->promise))
        return JS_UNDEFINED;
    if (js_is_undefined(r->resolve)) {
        if (ok)
            jp_resolve(cx, as_promise(r->promise), v);
        else
            jp_reject(cx, as_promise(r->promise), v);
        return JS_UNDEFINED;
    }
    return jv_call(cx, ok ? r->resolve : r->reject, JS_UNDEFINED, 1, &v);
}

/**
 * Queue the job of one reaction, in the realm of its handler.
 * @param cx (JSContext*)
 * @param r (Reaction*)
 * @param v (JSValue)
 * @param ok (bool)
 * @return (void)
 */
static void trigger(JSContext* cx, Reaction* r, JSValue v, bool ok) {
    JSValue a[3]   = {vcell(r), v, js_bool(ok)};
    JSValue h      = ok ? r->on_ok : r->on_err;
    JSContext* jcx = r->co                                ? r->co->cx
                     : v_obj(h) && v_class(h, C_FUNCTION) ? as_fn(h)->code->script->cx
                                                          : cx;
    jp_enqueue(jcx, reaction_job, 3, a);
}

/**
 * Settle a promise and queue its reactions; reports rejections that nobody handles.
 * @param cx (JSContext*)
 * @param p (JSPromise*)
 * @param state (u8)
 * @param v (JSValue)
 * @return (void)
 */
static void settle(JSContext* cx, JSPromise* p, u8 state, JSValue v) {
    Reaction* r         = p->reactions;
    p->reactions        = NULL;
    p->state            = state;
    p->result           = v;
    p->already_resolved = true;
    if (state == P_REJECTED && !p->handled && cx->rt->hooks.promise_rejection)
        cx->rt->hooks.promise_rejection(cx, vcell(p), v, false);
    for (; r; r = r->next)
        trigger(cx, r, v, state == P_FULFILLED);
}

/**
 * Append a reaction, or queue it at once for a settled promise, and mark it as handled.
 * @param cx (JSContext*)
 * @param p (JSPromise*)
 * @param r (Reaction*)
 * @return (void)
 */
static void add_reaction(JSContext* cx, JSPromise* p, Reaction* r) {
    if (p->state == P_PENDING) {
        Reaction** t = &p->reactions;
        while (*t)
            t = &(*t)->next;
        *t = r;
    } else {
        if (p->state == P_REJECTED && !p->handled && cx->rt->hooks.promise_rejection) {
            p->handled = true;
            cx->rt->hooks.promise_rejection(cx, vcell(p), p->result, true);
        }
        trigger(cx, r, p->result, p->state == P_FULFILLED);
    }
    p->handled = true;
}

/**
 * Implement PerformPromiseThen; result is a promise to settle with the outcome, or undefined.
 * @param cx (JSContext*)
 * @param p (JSPromise*)
 * @param on_ok (JSValue)
 * @param on_err (JSValue)
 * @param result (JSValue)
 * @return (void)
 */
void jp_then_internal(JSContext* cx, JSPromise* p, JSValue on_ok, JSValue on_err, JSValue result) {
    Reaction* r = gc_alloc(cx->rt, sizeof(Reaction), T_REACTION);
    r->on_ok    = on_ok;
    r->on_err   = on_err;
    r->promise  = result;
    r->resolve = r->reject = JS_UNDEFINED;
    add_reaction(cx, p, r);
}

/**
 * Resume co once v has settled; false on exception.
 * @param cx (JSContext*)
 * @param co (Coroutine*)
 * @param v (JSValue)
 * @return (bool)
 */
bool jp_await(JSContext* cx, Coroutine* co, JSValue v) {
    JSValue p = jp_promise_resolve(cx, cx->in[I_Promise], v);
    if (p == JS_EXCEPTION)
        return false;
    Reaction* r = gc_alloc(cx->rt, sizeof(Reaction), T_REACTION);
    r->on_ok = r->on_err = r->promise = r->resolve = r->reject = JS_UNDEFINED;
    r->co                                                      = co;
    add_reaction(cx, as_promise(p), r);
    return true;
}

/**
 * Create a pending promise.
 * @param cx (JSContext*)
 * @return (JSPromise*)
 */
JSPromise* jp_new(JSContext* cx) {
    JSPromise* p = (JSPromise*)jo_alloc(cx, C_PROMISE, sizeof(JSPromise), cx->sh_promise, 0, 0);
    p->result    = JS_UNDEFINED;
    return p;
}

/**
 * Resolving function of a promise; only the first call to either of the pair counts.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue resolver(JSCall* c) {
    Box* used    = (Box*)vptr(js_closure_get(c->callee, 1));
    JSPromise* p = as_promise(js_closure_get(c->callee, 0));
    if (used->v)
        return JS_UNDEFINED;
    used->v             = JS_TRUE;
    p->already_resolved = false;
    if (c->magic)
        jp_reject(c->cx, p, js_argn(c, 0));
    else
        jp_resolve(c->cx, p, js_argn(c, 0));
    return JS_UNDEFINED;
}

/**
 * Implement CreateResolvingFunctions.
 * @param cx (JSContext*)
 * @param p (JSPromise*)
 * @param res (JSValue*)
 * @param rej (JSValue*)
 * @return (void)
 */
void jp_make_resolvers(JSContext* cx, JSPromise* p, JSValue* res, JSValue* rej) {
    JSValue caps[2] = {vcell(p), vcell(gc_alloc(cx->rt, sizeof(Box), T_BOX))};
    *res            = js_closure(cx, S(""), resolver, 1, 0, caps, 2);
    *rej            = js_closure(cx, S(""), resolver, 1, 1, caps, 2);
}

/**
 * Implement NewPromiseResolveThenableJob: let the thenable settle the promise.
 * @param cx (JSContext*)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
static JSValue thenable_job(JSContext* cx, int argc, const JSValue* argv) {
    JSValue f[2];
    jp_make_resolvers(cx, as_promise(argv[0]), &f[0], &f[1]);
    JSValue r = jv_call(cx, argv[2], argv[1], 2, f);
    if (r != JS_EXCEPTION)
        return JS_UNDEFINED;
    if (cx->rt->terminating)
        return r;
    JSValue e = js_take_exception(cx);
    return jv_call(cx, f[1], JS_UNDEFINED, 1, &e);
}

/**
 * Resolve a promise with any value, following thenables; ignored when it is resolved already.
 * @param cx (JSContext*)
 * @param p (JSPromise*)
 * @param v (JSValue)
 * @return (void)
 */
void jp_resolve(JSContext* cx, JSPromise* p, JSValue v) {
    if (p->already_resolved)
        return;
    p->already_resolved = true;
    if (!v_obj(v)) {
        settle(cx, p, P_FULFILLED, v);
        return;
    }
    if (v == vcell(p)) {
        jerr_type(cx, "Chaining cycle detected for promise #<Promise>");
        jp_reject_pending(cx, p);
        return;
    }
    JSValue then = jo_get(cx, as_obj(v), AK(then), v);
    if (then == JS_EXCEPTION) {
        jp_reject_pending(cx, p);
        return;
    }
    if (!jv_is_callable(then)) {
        settle(cx, p, P_FULFILLED, v);
        return;
    }
    JSValue a[3] = {vcell(p), v, then};
    jp_enqueue(cx, thenable_job, 3, a);
}

/**
 * Reject a pending promise; ignored when it is settled already.
 * @param cx (JSContext*)
 * @param p (JSPromise*)
 * @param err (JSValue)
 * @return (void)
 */
void jp_reject(JSContext* cx, JSPromise* p, JSValue err) {
    if (p->state == P_PENDING)
        settle(cx, p, P_REJECTED, err);
}

/**
 * Reject with the pending exception, unless the script is being terminated.
 * @param cx (JSContext*)
 * @param p (JSPromise*)
 * @return (void)
 */
void jp_reject_pending(JSContext* cx, JSPromise* p) {
    if (!cx->rt->terminating)
        jp_reject(cx, p, js_take_exception(cx));
}

/**
 * Executor of NewPromiseCapability: store the resolving functions, which may be given once.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue cap_executor(JSCall* c) {
    ValArray* a = (ValArray*)vptr(js_closure_get(c->callee, 0));
    if (!js_is_undefined(a->v[0]) || !js_is_undefined(a->v[1]))
        return jerr_type(c->cx,
                         "Promise executor has already been invoked with non-undefined arguments");
    a->v[0] = js_argn(c, 0);
    a->v[1] = js_argn(c, 1);
    return JS_UNDEFINED;
}

/**
 * Implement NewPromiseCapability; false on exception.
 * @param cx (JSContext*)
 * @param ctor (JSValue)
 * @param cap (PromiseCap*)
 * @return (bool)
 */
bool jp_new_cap(JSContext* cx, JSValue ctor, PromiseCap* cap) {
    if (ctor == cx->in[I_Promise]) {
        JSPromise* p = jp_new(cx);
        cap->promise = vcell(p);
        jp_make_resolvers(cx, p, &cap->resolve, &cap->reject);
        return true;
    }
    if (!jv_is_ctor(ctor)) {
        jerr_value(cx, JS_TYPE_ERROR, "%s is not a constructor", ctor);
        return false;
    }
    ValArray* a = valarray_new(cx->rt, 2);
    a->v[0] = a->v[1] = JS_UNDEFINED;
    JSValue av = vcell(a), ex = js_closure(cx, S(""), cap_executor, 2, 0, &av, 1);
    cap->promise = jv_construct(cx, ctor, 1, &ex, ctor);
    if (cap->promise == JS_EXCEPTION)
        return false;
    cap->resolve = a->v[0];
    cap->reject  = a->v[1];
    if (!jv_is_callable(cap->resolve) || !jv_is_callable(cap->reject)) {
        jerr_type(cx, "Promise resolve or reject function is not callable");
        return false;
    }
    return true;
}

/**
 * Implement PromiseResolve(ctor, v): v itself if it is a promise of ctor, else a new one.
 * @param cx (JSContext*)
 * @param ctor (JSValue)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jp_promise_resolve(JSContext* cx, JSValue ctor, JSValue v) {
    if (v_class(v, C_PROMISE)) {
        JSValue c = TRY(jo_get(cx, as_obj(v), AK(constructor), v));
        if (c == ctor)
            return v;
    }
    if (ctor == cx->in[I_Promise]) {
        JSPromise* p = jp_new(cx);
        jp_resolve(cx, p, v);
        return cx->rt->terminating ? JS_EXCEPTION : vcell(p);
    }
    PromiseCap cap;
    if (!jp_new_cap(cx, ctor, &cap))
        return JS_EXCEPTION;
    TRY(jv_call(cx, cap.resolve, JS_UNDEFINED, 1, &v));
    return cap.promise;
}

/**
 * Promise.prototype.then
 * @param cx (JSContext*)
 * @param pv (JSValue)
 * @param on_ok (JSValue)
 * @param on_err (JSValue)
 * @return (JSValue)
 */
JSValue jp_then(JSContext* cx, JSValue pv, JSValue on_ok, JSValue on_err) {
    JSValue c   = TRY(jo_species_ctor(cx, pv, cx->in[I_Promise]));
    Reaction* r = gc_alloc(cx->rt, sizeof(Reaction), T_REACTION);
    r->on_ok    = on_ok;
    r->on_err   = on_err;
    if (c == cx->in[I_Promise]) {
        r->promise = vcell(jp_new(cx));
        r->resolve = r->reject = JS_UNDEFINED;
    } else {
        PromiseCap cap;
        if (!jp_new_cap(cx, c, &cap))
            return JS_EXCEPTION;
        r->promise = cap.promise;
        r->resolve = cap.resolve;
        r->reject  = cap.reject;
    }
    add_reaction(cx, as_promise(pv), r);
    return r->promise;
}

/**
 * Create a pending promise, to be settled with js_resolve or js_reject.
 * @param cx (JSContext*)
 * @return (JSValue)
 */
JSValue js_promise_new(JSContext* cx) { return vcell(jp_new(cx)); }

/**
 * Resolve a promise as its resolve function would; does nothing for other values.
 * @param cx (JSContext*)
 * @param p (JSValue)
 * @param v (JSValue)
 * @return (void)
 */
void js_resolve(JSContext* cx, JSValue p, JSValue v) {
    if (js_is_promise(p))
        jp_resolve(cx, as_promise(p), v);
}

/**
 * Reject a promise unless it was resolved before; does nothing for other values.
 * @param cx (JSContext*)
 * @param p (JSValue)
 * @param e (JSValue)
 * @return (void)
 */
void js_reject(JSContext* cx, JSValue p, JSValue e) {
    if (js_is_promise(p) && !as_promise(p)->already_resolved)
        jp_reject(cx, as_promise(p), e);
}

/**
 * Tell whether anything ever reacted to the promise; false for other values.
 * @param p (JSValue)
 * @return (bool)
 */
bool js_promise_handled(JSValue p) { return js_is_promise(p) && as_promise(p)->handled; }

/**
 * Return 0 pending, 1 fulfilled or 2 rejected, and the result unless that is NULL.
 * @param p (JSValue)
 * @param result (JSValue*)
 * @return (int)
 */
int js_promise_state(JSValue p, JSValue* result) {
    if (!js_is_promise(p))
        return 0;
    if (result)
        *result = as_promise(p)->result;
    return as_promise(p)->state;
}

/**
 * React to a promise without running an overridden then; returns the derived promise.
 * @param cx (JSContext*)
 * @param p (JSValue)
 * @param on_ok (JSValue)
 * @param on_err (JSValue)
 * @return (JSValue)
 */
JSValue js_promise_then(JSContext* cx, JSValue p, JSValue on_ok, JSValue on_err) {
    if (!js_is_promise(p))
        p = TRY(js_promise_resolve(cx, p));
    JSPromise* res = jp_new(cx);
    jp_then_internal(cx, as_promise(p), on_ok, on_err, vcell(res));
    return vcell(res);
}

/**
 * Convert a value to a promise of this realm, as Promise.resolve does.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue js_promise_resolve(JSContext* cx, JSValue v) {
    return jp_promise_resolve(cx, cx->in[I_Promise], v);
}

/**
 * Copy the hooks through which the engine calls its embedder; NULL removes them.
 * @param rt (JSRuntime*)
 * @param h (const JSHostHooks*)
 * @return (void)
 */
void js_set_host_hooks(JSRuntime* rt, const JSHostHooks* h) {
    rt->hooks = h ? *h : (JSHostHooks){0};
}

/**
 * Set what is called with exceptions that escape from microtasks.
 * @param rt (JSRuntime*)
 * @param fn (void (*)(JSContext*, JSValue, void*))
 * @param ud (void*)
 * @return (void)
 */
void js_set_job_error_handler(JSRuntime* rt, void (*fn)(JSContext*, JSValue, void*), void* ud) {
    rt->job_error    = fn;
    rt->job_error_ud = ud;
}
