#include "event.h"

typedef struct Observer {
    JSValue flow, next, error, complete;
} Observer;

typedef struct Subscriber {
    WebObj o;
    bool active;
    VEC(Observer) obs;
    VEC(JSValue) teardowns;
    JSValue signal;
} Subscriber;

typedef enum {
    SRC_SCRIPT,
    SRC_ASYNC_ITER,
    SRC_ITER,
    SRC_PROMISE,
    SRC_EVENTS,
    OP_TAKE_UNTIL,
    OP_MAP,
    OP_FILTER,
    OP_TAKE,
    OP_DROP,
    OP_FLAT_MAP,
    OP_SWITCH_MAP,
    OP_INSPECT,
    OP_CATCH,
    OP_FINALLY,
    OP_TO_ARRAY,
    OP_FOR_EACH,
    OP_EVERY,
    OP_FIRST,
    OP_LAST,
    OP_FIND,
    OP_SOME,
    OP_REDUCE,
    IN_NOTIFIER,
    IN_PASS,
    IN_FLAT,
    IN_SWITCH
} Kind;

typedef struct Observable {
    WebObj o;
    Kind kind;
    JSValue src, fn, cb[5];
    f64 count;
    bool capture;
    int passive;
    JSWeak* sub;
} Observable;

typedef struct Flow {
    JSValue self;
    Web* w;
    Kind kind;
    JSValue sub, promise, fn, cb[5], acc, control, outer, iter, iter_next;
    f64 left;
    u64 idx;
    bool has, busy, over, done, from_sync;
    VEC(JSValue) queue;
    u32 abort_id;
} Flow;

#define SUBR(v) ((Subscriber*)web_unwrap(v, WI_Subscriber))

/**
 * Tracer of Subscriber: observers, teardowns and signal.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void subscriber_trace(JSTracer* t, void* p) {
    Subscriber* s = p;
    js_trace(t, s->signal);
    for (size_t i = 0; i < s->obs.n; i++) {
        Observer* o = &s->obs.p[i];
        js_trace(t, o->flow);
        js_trace(t, o->next);
        js_trace(t, o->error);
        js_trace(t, o->complete);
    }
    for (size_t i = 0; i < s->teardowns.n; i++)
        js_trace(t, s->teardowns.p[i]);
}

/**
 * Finalizer of Subscriber: free the lists.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void subscriber_free(JSRuntime* rt, void* p) {
    Subscriber* s = p;
    vec_free(&s->obs);
    vec_free(&s->teardowns);
}

WEB_CLASS(Subscriber, .trace = subscriber_trace, .finalize = subscriber_free);

/**
 * Tracer of Observable: source and callbacks.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void observable_trace(JSTracer* t, void* p) {
    Observable* o = p;
    js_trace(t, o->src);
    js_trace(t, o->fn);
    for (int i = 0; i < 5; i++)
        js_trace(t, o->cb[i]);
}

/**
 * Finalizer of Observable: free the weak reference to its subscriber.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void observable_free(JSRuntime* rt, void* p) {
    Observable* o = p;
    if (o->sub)
        js_weak_free(rt, o->sub);
}

WEB_CLASS(Observable, .trace = observable_trace, .finalize = observable_free);

/**
 * Tracer of Flow.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void flow_trace(JSTracer* t, void* p) {
    Flow* f = p;
    js_trace(t, f->sub);
    js_trace(t, f->promise);
    js_trace(t, f->fn);
    js_trace(t, f->acc);
    js_trace(t, f->control);
    js_trace(t, f->outer);
    js_trace(t, f->iter);
    js_trace(t, f->iter_next);
    for (int i = 0; i < 5; i++)
        js_trace(t, f->cb[i]);
    for (size_t i = 0; i < f->queue.n; i++)
        js_trace(t, f->queue.p[i]);
}

/**
 * Finalizer of Flow: free it and its queue.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void flow_free(JSRuntime* rt, void* p) {
    Flow* f = p;
    js_forget_native(rt, f);
    vec_free(&f->queue);
    free(f);
}

static const JSClassDef flow_class = {.name = "Flow", .trace = flow_trace, .finalize = flow_free};

/**
 * Make a Flow that passes on to subscriber sub, 0 for one that settles a promise.
 * @param w (Web*)
 * @param kind (Kind)
 * @param sub (JSValue)
 * @return (Flow*)
 */
static Flow* flow_new(Web* w, Kind kind, JSValue sub) {
    WebRT* rt = w->rt;
    if (!rt->flow_class)
        rt->flow_class = js_new_class(rt->rt, &flow_class);
    Flow* f = xcalloc(1, sizeof *f);
    f->w    = w;
    f->kind = kind;
    f->sub  = sub;
    f->self = js_object_class(w->cx, rt->flow_class, f, JS_NULL);
    js_note_native(rt->rt, f);
    return f;
}

/**
 * Return the Flow behind v, or NULL.
 * @param w (Web*)
 * @param v (JSValue)
 * @return (Flow*)
 */
static Flow* flow_of(Web* w, JSValue v) { return js_opaque(v, w->rt->flow_class); }

/**
 * Tell whether script of w may still run: its document is active, or it is a worker.
 * @param w (Web*)
 * @return (bool)
 */
static bool alive(Web* w) { return !w->dead && (w->worker || web_active(w)); }

/**
 * A callback of which nobody hears: what it throws is reported.
 * @param w (Web*)
 * @param fn (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (void)
 */
static void tell(Web* w, JSValue fn, int argc, const JSValue* argv) {
    if (!js_is_function(fn))
        return;
    Web* lw = web_fn_realm(w, fn);
    if (js_is_exception(js_call(lw->cx, fn, JS_UNDEFINED, argc, argv)))
        web_report_pending(lw);
}

/**
 * false: it threw, and *out is what.
 * @param w (Web*)
 * @param fn (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @param out (JSValue*)
 * @return (bool)
 */
static bool ask(Web* w, JSValue fn, int argc, const JSValue* argv, JSValue* out) {
    JSValue r = js_call(w->cx, fn, JS_UNDEFINED, argc, argv);
    if (!js_is_exception(r)) {
        *out = r;
        return true;
    }
    *out = js_take_exception(w->cx);
    return false;
}

/**
 * Make an error object without throwing it.
 * @param w (Web*)
 * @param t (JSErrorType)
 * @param msg (const char*)
 * @return (JSValue)
 */
static JSValue make_error(Web* w, JSErrorType t, const char* msg) {
    js_throw_error(w->cx, t, "%s", msg);
    return js_take_exception(w->cx);
}

static void flow_next(Flow* f, JSValue v);
static void flow_error(Flow* f, JSValue e);
static void flow_complete(Flow* f);

/**
 * "Close a subscription": abort its signal and run the teardowns, the last one first.
 * @param s (Subscriber*)
 * @param reason (JSValue)
 * @return (void)
 */
static void close_sub(Subscriber* s, JSValue reason) {
    Web* w = s->o.w;
    if (!s->active)
        return;
    s->active = false;
    web_signal_abort(web_unwrap(s->signal, WI_AbortSignal), reason);
    while (s->teardowns.n) {
        if (!alive(w))
            return;
        JSValue fn = s->teardowns.p[--s->teardowns.n];
        tell(w, fn, 0, NULL);
    }
}

/**
 * The observers as they are now: they may unsubscribe while they are told.
 * @param s (Subscriber*)
 * @return (JSValue)
 */
static JSValue snapshot(Subscriber* s) {
    JSContext* cx = s->o.w->cx;
    JSValue l     = js_array(cx, NULL, 0);
    for (size_t i = 0; i < s->obs.n; i++) {
        Observer* o = &s->obs.p[i];
        JSValue v[] = {o->flow ? o->flow : JS_NULL, o->next ? o->next : JS_NULL,
                       o->error ? o->error : JS_NULL, o->complete ? o->complete : JS_NULL};
        for (int k = 0; k < 4; k++)
            js_array_push(cx, l, v[k]);
    }
    return l;
}

enum { TELL_NEXT = 1, TELL_ERROR, TELL_COMPLETE };

/**
 * Pass a value, an error or the end on to all observers of a subscriber.
 * @param s (Subscriber*)
 * @param what (int)
 * @param v (JSValue)
 * @return (void)
 */
static void broadcast(Subscriber* s, int what, JSValue v) {
    Web* w        = s->o.w;
    JSContext* cx = w->cx;
    JSValue l     = snapshot(s);
    for (u32 i = 0, n = (u32)js_length(cx, l); i < n; i += 4) {
        Flow* f    = flow_of(w, js_get_index(cx, l, i));
        JSValue fn = js_get_index(cx, l, i + (u32)what);
        if (f) {
            if (what == TELL_NEXT)
                flow_next(f, v);
            else if (what == TELL_ERROR)
                flow_error(f, v);
            else
                flow_complete(f);
        } else if (js_is_function(fn))
            tell(w, fn, what == TELL_COMPLETE ? 0 : 1, &v);
        else if (what == TELL_ERROR)
            web_report_exception(w, v);
    }
}

/**
 * Do what Subscriber.next() does.
 * @param s (Subscriber*)
 * @param v (JSValue)
 * @return (void)
 */
static void sub_next(Subscriber* s, JSValue v) {
    if (s->active && alive(s->o.w))
        broadcast(s, TELL_NEXT, v);
}

/**
 * Do what Subscriber.error() does; reports e when the subscription is closed.
 * @param s (Subscriber*)
 * @param e (JSValue)
 * @return (void)
 */
static void sub_error(Subscriber* s, JSValue e) {
    if (!s->active) {
        web_report_exception(s->o.w, e);
        return;
    }
    if (!alive(s->o.w))
        return;
    close_sub(s, e);
    broadcast(s, TELL_ERROR, e);
}

/**
 * Do what Subscriber.complete() does.
 * @param s (Subscriber*)
 * @return (void)
 */
static void sub_complete(Subscriber* s) {
    if (!s->active || !alive(s->o.w))
        return;
    close_sub(s, JS_UNDEFINED);
    broadcast(s, TELL_COMPLETE, JS_UNDEFINED);
}

/**
 * Do what Subscriber.addTeardown() does; calls fn at once when already closed.
 * @param s (Subscriber*)
 * @param fn (JSValue)
 * @return (void)
 */
static void add_teardown(Subscriber* s, JSValue fn) {
    if (!alive(s->o.w))
        return;
    if (s->active)
        vec_push(&s->teardowns, fn);
    else
        tell(s->o.w, fn, 0, NULL);
}

#define SUB ((Subscriber*)w->self)

WEB_OP(Subscriber, next) {
    sub_next(SUB, w->a[0].v);
    return JS_UNDEFINED;
}

WEB_OP(Subscriber, error) {
    sub_error(SUB, w->a[0].v);
    return JS_UNDEFINED;
}

WEB_OP(Subscriber, complete) {
    sub_complete(SUB);
    return JS_UNDEFINED;
}

WEB_OP(Subscriber, addTeardown) {
    add_teardown(SUB, w->a[0].v);
    return JS_UNDEFINED;
}

WEB_GET(Subscriber, active) { return js_bool(SUB->active); }

WEB_GET(Subscriber, signal) { return SUB->signal; }

static void start(Observable* o, Subscriber* s);

typedef struct Leave {
    JSValue self, sub;
    Observer ob;
} Leave;

/**
 * Tracer of Leave: subscriber and observer.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void leave_trace(JSTracer* t, void* p) {
    Leave* l = p;
    js_trace(t, l->sub);
    js_trace(t, l->ob.flow);
    js_trace(t, l->ob.next);
    js_trace(t, l->ob.error);
    js_trace(t, l->ob.complete);
}

/**
 * Finalizer of Leave.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void leave_free(JSRuntime* rt, void* p) { free(p); }

static const JSClassDef leave_class = {
    .name = "Leave", .trace = leave_trace, .finalize = leave_free};

/**
 * Abort algorithm: remove one observer and close the subscription when it was the last.
 * @param w (Web*)
 * @param ud (void*)
 * @param keep (JSValue)
 * @return (void)
 */
static void leave(Web* w, void* ud, JSValue keep) {
    Leave* l      = js_opaque(keep, w->rt->leave_class);
    Subscriber* s = l ? SUBR(l->sub) : NULL;
    if (!s || !s->active)
        return;
    for (size_t i = 0; i < s->obs.n; i++)
        if (!memcmp(&s->obs.p[i], &l->ob, sizeof l->ob)) {
            vec_remove(&s->obs, i);
            break;
        }
    if (!s->obs.n)
        close_sub(s, web_signal_reason(ud));
}

/**
 * "Subscribe to an Observable", sharing its active subscriber; sig ends it, may be NULL.
 * @param o (Observable*)
 * @param ob (Observer)
 * @param sig (WebSignal*)
 * @return (void)
 */
static void subscribe(Observable* o, Observer ob, WebSignal* sig) {
    Web* w = o->o.w;
    if (!alive(w))
        return;
    JSValue sv    = o->sub ? js_weak_get(o->sub) : JS_UNDEFINED;
    Subscriber* s = SUBR(sv);
    bool shared   = s && s->active;
    if (!shared) {
        s         = web_obj_new(w, WI_Subscriber, sizeof *s);
        s->signal = web_obj_js(web_signal_new(w));
        s->active = true;
        if (o->sub)
            js_weak_free(w->rt->rt, o->sub);
        o->sub = js_weak_new(w->rt->rt, s->o.self);
        sv     = s->o.self;
    }
    vec_push(&s->obs, ob);
    if (sig && web_signal_aborted(sig)) {
        if (shared)
            s->obs.n--;
        else
            close_sub(s, web_signal_reason(sig));
    } else if (sig) {
        if (!w->rt->leave_class)
            w->rt->leave_class = js_new_class(w->rt->rt, &leave_class);
        Leave* l = xcalloc(1, sizeof *l);
        l->sub   = sv;
        l->ob    = ob;
        web_signal_add(sig, leave, sig, js_object_class(w->cx, w->rt->leave_class, l, JS_NULL));
    }
    if (!shared)
        start(o, s);
}

/**
 * Subscribe with a Flow as the observer.
 * @param o (Observable*)
 * @param f (Flow*)
 * @param sig (WebSignal*)
 * @return (void)
 */
static void subscribe_flow(Observable* o, Flow* f, WebSignal* sig) {
    subscribe(o, (Observer){.flow = f->self}, sig);
}

/**
 * Return the signal of a subscriber.
 * @param sub (JSValue)
 * @return (WebSignal*)
 */
static WebSignal* sub_signal(JSValue sub) { return web_unwrap(SUBR(sub)->signal, WI_AbortSignal); }

/**
 * Make an Observable of this kind; what src and fn mean depends on it.
 * @param w (Web*)
 * @param kind (Kind)
 * @param src (JSValue)
 * @param fn (JSValue)
 * @return (Observable*)
 */
static Observable* observable_new(Web* w, Kind kind, JSValue src, JSValue fn) {
    Observable* o = web_obj_new(w, WI_Observable, sizeof *o);
    o->kind       = kind;
    o->src        = src;
    o->fn         = fn;
    return o;
}

/**
 * "Convert to an Observable" from any value; NULL when it threw.
 * @param w (Web*)
 * @param v (JSValue)
 * @return (Observable*)
 */
static Observable* convert(Web* w, JSValue v) {
    JSContext* cx = w->cx;
    if (!js_is_object(v)) {
        js_throw_error(cx, JS_TYPE_ERROR,
                       "Cannot convert this value to an Observable: it is not an object.");
        return NULL;
    }
    Observable* o = web_unwrap(v, WI_Observable);
    if (o)
        return o;
    static const char* const sym[] = {"asyncIterator", "iterator"};
    for (int i = 0; i < 2; i++) {
        JSValue m = js_get_v(cx, v, js_well_known(cx, str_c(sym[i])));
        if (js_is_exception(m))
            return NULL;
        if (js_is_nullish(m))
            continue;
        if (!js_is_function(m)) {
            js_throw_error(cx, JS_TYPE_ERROR, "The object's Symbol.%s property is not a function.",
                           sym[i]);
            return NULL;
        }
        return observable_new(w, i ? SRC_ITER : SRC_ASYNC_ITER, v, 0);
    }
    if (js_is_promise(v))
        return observable_new(w, SRC_PROMISE, v, 0);
    js_throw_error(cx, JS_TYPE_ERROR,
                   "Cannot convert this value to an Observable: it is no Observable, async "
                   "iterable, iterable or Promise.");
    return NULL;
}

/**
 * What a callback returned, as an Observable; an error for the subscriber otherwise.
 * @param s (Subscriber*)
 * @param v (JSValue)
 * @return (Observable*)
 */
static Observable* convert_for(Subscriber* s, JSValue v) {
    Observable* o = convert(s->o.w, v);
    if (!o)
        sub_error(s, js_take_exception(s->o.w->cx));
    return o;
}

static const char no_object[] = "The iterator's return() did not return an Object.";

/**
 * Promise reaction: throw a TypeError unless return() gave an object.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue returned(JSCall* c) {
    return js_is_object(js_argn(c, 0)) ? JS_UNDEFINED
                                       : js_throw_error(c->cx, JS_TYPE_ERROR, "%s", no_object);
}

/**
 * Abort algorithm: call return() of the iterator, unless it has ended.
 * @param w (Web*)
 * @param ud (void*)
 * @param keep (JSValue)
 * @return (void)
 */
static void close_iterator(Web* w, void* ud, JSValue keep) {
    Flow* f       = flow_of(w, keep);
    JSContext* cx = w->cx;
    bool async    = f && f->kind == SRC_ASYNC_ITER;
    if (!f || f->done)
        return;
    f->done   = true;
    JSValue r = js_get(cx, f->iter, S("return"));
    if (!js_is_exception(r)) {
        if (js_is_nullish(r))
            return;
        JSValue arg = async ? web_signal_reason(sub_signal(f->sub)) : JS_UNDEFINED;
        r           = js_call(cx, r, f->iter, async, &arg);
    }
    if (async) {
        if (!js_is_exception(r))
            r = js_promise_resolve(cx, r);
        if (js_is_exception(r))
            web_rejected(w, js_take_exception(cx));
        else
            js_promise_then(cx, r, js_closure(cx, S(""), returned, 1, 0, NULL, 0), JS_UNDEFINED);
    } else if (js_is_exception(r))
        web_report_pending(w);
    else if (!js_is_object(r))
        web_report_exception(w, make_error(w, JS_TYPE_ERROR, no_object));
}

static void react(Flow* f, JSValue promise);

/**
 * Get the iterator of src and its next(); false when that failed and the subscriber was told.
 * @param f (Flow*)
 * @param src (JSValue)
 * @return (bool)
 */
static bool open_iterator(Flow* f, JSValue src) {
    Web* w        = f->w;
    JSContext* cx = w->cx;
    Subscriber* s = SUBR(f->sub);
    JSValue m     = f->kind == SRC_ITER ? JS_UNDEFINED
                                        : js_get_v(cx, src, js_well_known(cx, S("asyncIterator")));
    if (f->kind == SRC_ITER || js_is_nullish(m)) {
        f->from_sync = f->kind != SRC_ITER;
        m            = js_get_v(cx, src, js_well_known(cx, S("iterator")));
    }
    JSValue it = js_is_exception(m) ? m
                 : !js_is_function(m)
                     ? js_throw_error(cx, JS_TYPE_ERROR, "The object is not iterable.")
                     : js_call(cx, m, src, 0, NULL);
    if (!js_is_exception(it) && !js_is_object(it))
        it = js_throw_error(cx, JS_TYPE_ERROR, "The iterator method did not return an object.");
    if (!js_is_exception(it)) {
        f->iter      = it;
        f->iter_next = js_get(cx, it, S("next"));
        if (js_is_exception(f->iter_next)) {
            f->iter_next = 0;
            it           = JS_EXCEPTION;
        }
    }
    if (!js_is_exception(it))
        return true;
    if (f->iter && f->kind == SRC_ASYNC_ITER)
        react(f, web_rejected(w, js_take_exception(cx)));
    else
        sub_error(s, js_take_exception(cx));
    return false;
}

/**
 * 1: *v is the next value. 0: at the end. -1: threw.
 * @param cx (JSContext*)
 * @param r (JSValue)
 * @param v (JSValue*)
 * @return (int)
 */
static int step(JSContext* cx, JSValue r, JSValue* v) {
    if (js_is_exception(r))
        return -1;
    if (!js_is_object(r)) {
        js_throw_error(cx, JS_TYPE_ERROR, "The iterator result is not an object.");
        return -1;
    }
    JSValue d = js_get(cx, r, S("done"));
    if (js_is_exception(d))
        return -1;
    if (js_to_bool(cx, d))
        return 0;
    *v = js_get(cx, r, S("value"));
    return js_is_exception(*v) ? -1 : 1;
}

/**
 * Subscribe to an iterable: pass on its values until the end or the subscription closes.
 * @param f (Flow*)
 * @param src (JSValue)
 * @return (void)
 */
static void run_iterator(Flow* f, JSValue src) {
    Web* w        = f->w;
    Subscriber* s = SUBR(f->sub);
    if (!open_iterator(f, src) || !s->active)
        return;
    web_signal_add(sub_signal(f->sub), close_iterator, NULL, f->self);
    while (s->active) {
        JSValue v, r = js_call(w->cx, f->iter_next, f->iter, 0, NULL);
        int k = step(w->cx, r, &v);
        if (k > 0) {
            sub_next(s, v);
            continue;
        }
        f->done = true;
        if (k < 0)
            sub_error(s, js_take_exception(w->cx));
        else
            sub_complete(s);
    }
}

static void pull(Flow* f);

/**
 * Reaction to a promise or to next() of an async iterator; magic 1: it was rejected.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pulled(JSCall* c) {
    Web* w  = web_of(c->cx);
    Flow* f = w ? flow_of(w, js_closure_get(c->callee, 0)) : NULL;
    if (!f || w->dead)
        return JS_UNDEFINED;
    Subscriber* s = SUBR(f->sub);
    JSValue v     = JS_UNDEFINED;
    if (f->kind == SRC_PROMISE) {
        if (c->magic)
            sub_error(s, js_argn(c, 0));
        else {
            sub_next(s, js_argn(c, 0));
            sub_complete(s);
        }
        return JS_UNDEFINED;
    }
    if (c->magic) {
        f->done = true;
        sub_error(s, js_argn(c, 0));
        return JS_UNDEFINED;
    }
    int k = f->from_sync ? !f->over : step(c->cx, js_argn(c, 0), &v);
    if (f->from_sync)
        v = js_argn(c, 0);
    if (k <= 0)
        f->done = true;
    if (k < 0)
        sub_error(s, js_take_exception(c->cx));
    else if (!k)
        sub_complete(s);
    else if (s->active) {
        sub_next(s, v);
        pull(f);
    }
    return JS_UNDEFINED;
}

/**
 * Have pulled() called when the promise settles.
 * @param f (Flow*)
 * @param promise (JSValue)
 * @return (void)
 */
static void react(Flow* f, JSValue promise) {
    JSContext* cx = f->w->cx;
    js_promise_then(cx, promise, js_closure(cx, S(""), pulled, 1, 0, &f->self, 1),
                    js_closure(cx, S(""), pulled, 1, 1, &f->self, 1));
}

/**
 * Ask an async iterator for its next value.
 * @param f (Flow*)
 * @return (void)
 */
static void pull(Flow* f) {
    JSContext* cx = f->w->cx;
    if (!SUBR(f->sub)->active)
        return;
    JSValue v = JS_UNDEFINED, r = js_call(cx, f->iter_next, f->iter, 0, NULL);
    if (f->from_sync) {
        int k   = step(cx, r, &v);
        f->over = !k;
        r       = k < 0 ? JS_EXCEPTION : v;
    }
    if (js_is_exception(r))
        r = web_rejected(f->w, js_take_exception(cx));
    else
        r = js_promise_resolve(cx, r);
    if (js_is_exception(r))
        r = web_rejected(f->w, js_take_exception(cx));
    react(f, r);
}

/**
 * Event listener that passes the event on to the subscriber.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue arrived(JSCall* c) {
    Web* w        = web_of(c->cx);
    Subscriber* s = SUBR(js_closure_get(c->callee, 0));
    if (w && s)
        sub_next(s, js_argn(c, 0));
    return JS_UNDEFINED;
}

/**
 * Abort algorithm of inspect(): call its abort callback with the reason.
 * @param w (Web*)
 * @param ud (void*)
 * @param keep (JSValue)
 * @return (void)
 */
static void inspect_abort(Web* w, void* ud, JSValue keep) {
    Flow* f = flow_of(w, keep);
    if (!f)
        return;
    JSValue r = web_signal_reason(sub_signal(f->sub));
    tell(w, f->cb[4], 1, &r);
}

/**
 * Run the "subscribe callback" of an Observable for a new subscriber.
 * @param o (Observable*)
 * @param s (Subscriber*)
 * @return (void)
 */
static void start(Observable* o, Subscriber* s) {
    Web* w        = o->o.w;
    JSContext* cx = w->cx;
    JSValue sv    = s->o.self, out;
    if (o->kind == SRC_SCRIPT) {
        if (!ask(w, o->fn, 1, &sv, &out))
            sub_error(s, out);
        return;
    }
    WebSignal* sig = sub_signal(sv);
    if (o->kind == SRC_EVENTS) {
        if (s->active)
            web_listen(w, o->src, atom(js_str_atomic(cx, o->fn)),
                       js_closure(cx, S(""), arrived, 1, 0, &sv, 1), o->capture, o->passive, false,
                       sig);
        return;
    }
    Flow* f = flow_new(w, o->kind, sv);
    f->fn   = o->fn;
    f->left = o->count;
    memcpy(f->cb, o->cb, sizeof f->cb);
    switch (o->kind) {
    case SRC_ITER:
        if (s->active)
            run_iterator(f, o->src);
        return;
    case SRC_ASYNC_ITER:
        if (s->active && open_iterator(f, o->src) && s->active) {
            web_signal_add(sig, close_iterator, NULL, f->self);
            pull(f);
        }
        return;
    case SRC_PROMISE:
        react(f, o->src);
        return;
    case OP_TAKE_UNTIL: {
        Observable* notify = web_unwrap(o->fn, WI_Observable);
        subscribe_flow(notify, flow_new(w, IN_NOTIFIER, sv), sig);
        if (!s->active)
            return;
        break;
    }
    case OP_TAKE:
        if (o->count <= 0) {
            sub_complete(s);
            return;
        }
        break;
    case OP_FINALLY:
        add_teardown(s, o->fn);
        break;
    case OP_INSPECT:
        if (js_is_function(f->cb[3]) && !ask(w, f->cb[3], 0, NULL, &out)) {
            sub_error(s, out);
            return;
        }
        if (js_is_function(f->cb[4]))
            f->abort_id = web_signal_add(sig, inspect_abort, NULL, f->self);
        break;
    default:
        break;
    }
    subscribe_flow(web_unwrap(o->src, WI_Observable), f, sig);
}

/**
 * Settle the promise of a Flow; stop: reason to abort the source with, 0 when it has ended.
 * @param f (Flow*)
 * @param ok (bool)
 * @param v (JSValue)
 * @param stop (JSValue)
 * @return (void)
 */
static void settle(Flow* f, bool ok, JSValue v, JSValue stop) {
    if (ok)
        js_resolve(f->w->cx, f->promise, v);
    else
        js_reject(f->w->cx, f->promise, v);
    if (stop)
        web_signal_abort(web_unwrap(f->control, WI_AbortSignal), stop);
}

/**
 * Call the mapper of flatMap() or switchMap() on v and subscribe to what it returns.
 * @param f (Flow*)
 * @param v (JSValue)
 * @return (void)
 */
static void flat_run(Flow* f, JSValue v) {
    Subscriber* s   = SUBR(f->sub);
    JSValue args[2] = {v, js_number((f64)f->idx++)}, r;
    if (!ask(f->w, f->fn, 2, args, &r)) {
        sub_error(s, r);
        return;
    }
    Observable* in = convert_for(s, r);
    if (!in)
        return;
    Flow* i  = flow_new(f->w, f->kind == OP_FLAT_MAP ? IN_FLAT : IN_SWITCH, f->sub);
    i->outer = f->self;
    if (f->kind == OP_FLAT_MAP) {
        subscribe_flow(in, i, sub_signal(f->sub));
        return;
    }
    JSValue both[2] = {f->control, SUBR(f->sub)->signal};
    i->control      = f->control;
    subscribe_flow(in, i, web_unwrap(web_signal_any(f->w, both, 2), WI_AbortSignal));
}

/**
 * Remove the abort callback of inspect(), since the source ended.
 * @param f (Flow*)
 * @return (void)
 */
static void inspect_quit(Flow* f) {
    if (f->abort_id)
        web_signal_remove(sub_signal(f->sub), f->abort_id);
    f->abort_id = 0;
}

/**
 * Handle a value for an operator that settles a promise.
 * @param f (Flow*)
 * @param v (JSValue)
 * @return (void)
 */
static void consumer_next(Flow* f, JSValue v) {
    JSValue args[3] = {v, js_number((f64)f->idx)}, r;
    switch (f->kind) {
    case OP_TO_ARRAY:
        js_array_push(f->w->cx, f->acc, v);
        return;
    case OP_FOR_EACH:
        f->idx++;
        if (!ask(f->w, f->fn, 2, args, &r))
            settle(f, false, r, r);
        return;
    case OP_EVERY:
    case OP_SOME:
    case OP_FIND:
        f->idx++;
        if (!ask(f->w, f->fn, 2, args, &r)) {
            settle(f, false, r, r);
            return;
        }
        if (js_to_bool(f->w->cx, r) == (f->kind == OP_EVERY))
            return;
        settle(f, true, f->kind == OP_FIND ? v : js_bool(f->kind == OP_SOME), JS_UNDEFINED);
        return;
    case OP_FIRST:
        settle(f, true, v, JS_UNDEFINED);
        return;
    case OP_REDUCE:
        if (f->has) {
            args[0] = f->acc;
            args[1] = v;
            args[2] = js_number((f64)f->idx++);
            if (ask(f->w, f->fn, 3, args, &r))
                f->acc = r;
            else
                settle(f, false, r, r);
            return;
        }
        f->idx++;
        break;
    default:
        break;
    }
    f->acc = v;
    f->has = true;
}

/**
 * Settle the promise of an operator when its source has ended.
 * @param f (Flow*)
 * @return (void)
 */
static void consumer_complete(Flow* f) {
    switch (f->kind) {
    case OP_FOR_EACH:
    case OP_FIND:
        settle(f, true, JS_UNDEFINED, 0);
        return;
    case OP_EVERY:
    case OP_SOME:
        settle(f, true, js_bool(f->kind == OP_EVERY), 0);
        return;
    default:
        break;
    }
    if (f->has)
        settle(f, true, f->acc, 0);
    else if (f->kind == OP_REDUCE)
        settle(
            f, false,
            make_error(f->w, JS_TYPE_ERROR, "Reduce of an empty Observable with no initial value."),
            0);
    else
        settle(f, false,
               make_error(f->w, JS_RANGE_ERROR, "The Observable completed without a value."), 0);
}

/**
 * "Next steps" of the operator: handle a value from the source.
 * @param f (Flow*)
 * @param v (JSValue)
 * @return (void)
 */
static void flow_next(Flow* f, JSValue v) {
    if (f->promise) {
        consumer_next(f, v);
        return;
    }
    Subscriber* s   = SUBR(f->sub);
    JSValue args[2] = {v, js_number((f64)f->idx)}, r;
    switch (f->kind) {
    case IN_NOTIFIER:
        sub_complete(s);
        return;
    case OP_MAP:
        f->idx++;
        if (ask(f->w, f->fn, 2, args, &r))
            sub_next(s, r);
        else
            sub_error(s, r);
        return;
    case OP_FILTER:
        f->idx++;
        if (!ask(f->w, f->fn, 2, args, &r))
            sub_error(s, r);
        else if (js_to_bool(f->w->cx, r))
            sub_next(s, v);
        return;
    case OP_TAKE:
        f->left--;
        sub_next(s, v);
        if (f->left <= 0)
            sub_complete(s);
        return;
    case OP_DROP:
        if (f->left > 0)
            f->left--;
        else
            sub_next(s, v);
        return;
    case OP_FLAT_MAP:
        if (f->busy) {
            vec_push(&f->queue, v);
            return;
        }
        f->busy = true;
        flat_run(f, v);
        return;
    case OP_SWITCH_MAP:
        if (f->control)
            web_signal_abort(web_unwrap(f->control, WI_AbortSignal), JS_UNDEFINED);
        f->control = web_obj_js(web_signal_new(f->w));
        flat_run(f, v);
        return;
    case OP_INSPECT:
        if (js_is_function(f->cb[0]) && !ask(f->w, f->cb[0], 1, &v, &r)) {
            inspect_quit(f);
            sub_error(s, r);
            return;
        }
        sub_next(s, v);
        return;
    default:
        sub_next(s, v);
    }
}

/**
 * "Error steps" of the operator: handle an error from the source.
 * @param f (Flow*)
 * @param e (JSValue)
 * @return (void)
 */
static void flow_error(Flow* f, JSValue e) {
    Subscriber* s = f->sub ? SUBR(f->sub) : NULL;
    JSValue r;
    if (f->promise) {
        settle(f, false, e, 0);
        return;
    }
    if (f->kind == IN_NOTIFIER) {
        sub_complete(s);
        return;
    }
    if (f->kind == OP_INSPECT) {
        inspect_quit(f);
        if (js_is_function(f->cb[1]) && !ask(f->w, f->cb[1], 1, &e, &r))
            e = r;
    }
    if (f->kind == OP_CATCH) {
        if (!ask(f->w, f->fn, 1, &e, &r)) {
            sub_error(s, r);
            return;
        }
        Observable* in = convert_for(s, r);
        if (in)
            subscribe_flow(in, flow_new(f->w, IN_PASS, f->sub), sub_signal(f->sub));
        return;
    }
    sub_error(s, e);
}

/**
 * "Complete steps" of the operator: handle the end of the source.
 * @param f (Flow*)
 * @return (void)
 */
static void flow_complete(Flow* f) {
    if (f->promise) {
        consumer_complete(f);
        return;
    }
    Subscriber* s = SUBR(f->sub);
    Flow* out     = f->outer ? flow_of(f->w, f->outer) : NULL;
    JSValue r;
    switch (f->kind) {
    case IN_NOTIFIER:
        return;
    case OP_FLAT_MAP:
        f->over = true;
        if (!f->busy && !f->queue.n)
            sub_complete(s);
        return;
    case IN_FLAT:
        if (out->queue.n) {
            JSValue v = out->queue.p[0];
            vec_remove(&out->queue, 0);
            flat_run(out, v);
            return;
        }
        out->busy = false;
        if (out->over)
            sub_complete(s);
        return;
    case OP_SWITCH_MAP:
        f->over = true;
        if (!f->control)
            sub_complete(s);
        return;
    case IN_SWITCH:
        if (out->over)
            sub_complete(s);
        else if (out->control == f->control)
            out->control = 0;
        return;
    case OP_INSPECT:
        inspect_quit(f);
        if (js_is_function(f->cb[2]) && !ask(f->w, f->cb[2], 0, NULL, &r)) {
            sub_error(s, r);
            return;
        }
        sub_complete(s);
        return;
    default:
        sub_complete(s);
    }
}

#define OBS ((Observable*)w->self)

WEB_CTOR(Observable) {
    Observable* o = web_obj_new_ctor(w, sizeof *o);
    if (!o)
        return JS_EXCEPTION;
    o->kind = SRC_SCRIPT;
    o->fn   = w->a[0].v;
    return o->o.self;
}

/**
 * Return the function in an optional dictionary member, or 0.
 * @param v (const WVal*)
 * @return (JSValue)
 */
static JSValue callback_of(const WVal* v) { return v->has && js_is_function(v->v) ? v->v : 0; }

WEB_OP(Observable, subscribe) {
    Observer ob   = {0};
    const WVal *a = &w->a[0], *sig = &w->a[1].dict[WD_SubscribeOptions_signal];
    if (a->kind == WT_DICT) {
        ob.next     = callback_of(&a->dict[WD_SubscriptionObserver_next]);
        ob.error    = callback_of(&a->dict[WD_SubscriptionObserver_error]);
        ob.complete = callback_of(&a->dict[WD_SubscriptionObserver_complete]);
    } else
        ob.next = a->v;
    subscribe(OBS, ob, sig->has ? sig->p : NULL);
    return JS_UNDEFINED;
}

WEB_OP(Observable, from) {
    Observable* o = convert(w->w, w->a[0].v);
    return o ? o->o.self : JS_EXCEPTION;
}

WEB_OP(Observable, takeUntil) {
    Observable* o = convert(w->w, w->a[0].v);
    return o ? observable_new(w->w, OP_TAKE_UNTIL, w->this_val, o->o.self)->o.self : JS_EXCEPTION;
}

/**
 * Make the Observable of an operator whose argument is a callback.
 * @param w (WCall*)
 * @param k (Kind)
 * @return (JSValue)
 */
static JSValue with_fn(WCall* w, Kind k) {
    return observable_new(w->w, k, w->this_val, w->a[0].v)->o.self;
}

WEB_OP(Observable, map) { return with_fn(w, OP_MAP); }

WEB_OP(Observable, filter) { return with_fn(w, OP_FILTER); }

WEB_OP(Observable, flatMap) { return with_fn(w, OP_FLAT_MAP); }

WEB_OP(Observable, switchMap) { return with_fn(w, OP_SWITCH_MAP); }

WEB_OP(Observable, catch) { return with_fn(w, OP_CATCH); }

WEB_OP(Observable, finally) { return with_fn(w, OP_FINALLY); }

/**
 * Make the Observable of an operator whose argument is a count.
 * @param w (WCall*)
 * @param k (Kind)
 * @return (JSValue)
 */
static JSValue with_count(WCall* w, Kind k) {
    Observable* o = observable_new(w->w, k, w->this_val, 0);
    o->count      = (f64)w->a[0].ul;
    return o->o.self;
}

WEB_OP(Observable, take) { return with_count(w, OP_TAKE); }

WEB_OP(Observable, drop) { return with_count(w, OP_DROP); }

WEB_OP(Observable, inspect) {
    Observable* o        = observable_new(w->w, OP_INSPECT, w->this_val, 0);
    const WVal* a        = &w->a[0];
    static const u8 at[] = {WD_ObservableInspector_next, WD_ObservableInspector_error,
                            WD_ObservableInspector_complete, WD_ObservableInspector_subscribe,
                            WD_ObservableInspector_abort};
    if (a->kind == WT_DICT)
        for (int i = 0; i < 5; i++)
            o->cb[i] = callback_of(&a->dict[at[i]]);
    else
        o->cb[0] = a->v;
    return o->o.self;
}

/**
 * Abort algorithm: reject the promise of a Flow with the reason of its signal.
 * @param w (Web*)
 * @param ud (void*)
 * @param keep (JSValue)
 * @return (void)
 */
static void given_up(Web* w, void* ud, JSValue keep) {
    Flow* f = flow_of(w, keep);
    if (f)
        js_reject(w->cx, f->promise, web_signal_reason(web_unwrap(f->outer, WI_AbortSignal)));
}

/**
 * Subscribe with an operator that returns a promise; acc and has are its first result.
 * @param w (WCall*)
 * @param k (Kind)
 * @param fn (JSValue)
 * @param opts (const WVal*)
 * @param acc (JSValue)
 * @param has (bool)
 * @return (JSValue)
 */
static JSValue consume(WCall* w, Kind k, JSValue fn, const WVal* opts, JSValue acc, bool has) {
    Web* me         = w->w;
    Flow* f         = flow_new(me, k, 0);
    WebSignal* user = opts->kind == WT_DICT && opts->dict[WD_SubscribeOptions_signal].has
                          ? opts->dict[WD_SubscribeOptions_signal].p
                          : NULL;
    f->promise      = js_promise_new(me->cx);
    f->fn           = fn;
    f->acc          = acc;
    f->has          = has;
    f->control      = web_obj_js(web_signal_new(me));
    if (user && web_signal_aborted(user)) {
        js_reject(me->cx, f->promise, web_signal_reason(user));
        return f->promise;
    }
    JSValue both[2] = {f->control, web_obj_js(user)};
    JSValue sig     = user ? web_signal_any(me, both, 2) : f->control;
    f->outer        = sig;
    web_signal_add(web_unwrap(sig, WI_AbortSignal), given_up, NULL, f->self);
    subscribe_flow(OBS, f, web_unwrap(sig, WI_AbortSignal));
    return f->promise;
}

WEB_OP(Observable, toArray) {
    return consume(w, OP_TO_ARRAY, 0, &w->a[0], js_array(w->cx, NULL, 0), true);
}

WEB_OP(Observable, forEach) { return consume(w, OP_FOR_EACH, w->a[0].v, &w->a[1], 0, false); }

WEB_OP(Observable, every) { return consume(w, OP_EVERY, w->a[0].v, &w->a[1], 0, false); }

WEB_OP(Observable, first) { return consume(w, OP_FIRST, 0, &w->a[0], 0, false); }

WEB_OP(Observable, last) { return consume(w, OP_LAST, 0, &w->a[0], 0, false); }

WEB_OP(Observable, find) { return consume(w, OP_FIND, w->a[0].v, &w->a[1], 0, false); }

WEB_OP(Observable, some) { return consume(w, OP_SOME, w->a[0].v, &w->a[1], 0, false); }

WEB_OP(Observable, reduce) {
    return consume(w, OP_REDUCE, w->a[0].v, &w->a[2], w->a[1].has ? w->a[1].v : 0, w->a[1].has);
}

WEB_OP(EventTarget, when) {
    Observable* o = observable_new(w->w, SRC_EVENTS, w->this_val, web_str(w->w, w->a[0].s));
    const WVal* d = w->a[1].dict;
    o->capture    = d[WD_ObservableEventListenerOptions_capture].b;
    o->passive    = d[WD_ObservableEventListenerOptions_passive].has
                        ? d[WD_ObservableEventListenerOptions_passive].b
                        : -1;
    return o->o.self;
}
