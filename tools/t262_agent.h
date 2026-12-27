#ifndef T262_AGENT_H
#define T262_AGENT_H
#include "js.h"
#include "os.h"
#include <math.h>
#include <pthread.h>

typedef struct Agent {
    struct Agent* next;
    pthread_t th;
    char* src;
    JSCloned* sab;
    f64 num;
    char* big;
    bool started, running, waiting, wake;
} Agent;

typedef struct Report {
    struct Report* next;
    char s[];
} Report;

static pthread_mutex_t ag_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ag_cond  = PTHREAD_COND_INITIALIZER;
static Agent* agents;
static Report *reports, **reports_end = &reports;
static Agent main_agent;
static _Atomic bool ag_stop;
static _Thread_local Agent* self = &main_agent;

/**
 * Wake the agent ud: one of its waitAsync promises can settle. Any thread may call it.
 * @param ud (void*)
 * @return (void)
 */
static void ag_wake(void* ud) {
    pthread_mutex_lock(&ag_lock);
    ((Agent*)ud)->wake = true;
    pthread_cond_broadcast(&ag_cond);
    pthread_mutex_unlock(&ag_lock);
}

/**
 * Tell the engine to stop script once the test has ended.
 * @param ud (void*)
 * @return (bool)
 */
static bool ag_interrupt(void* ud) { return ag_stop; }

/**
 * Wait for a signal for up to ms milliseconds, with the lock held; INFINITY: no limit.
 * @param ms (f64)
 * @return (void)
 */
static void ag_wait(f64 ms) {
    if (isinf(ms)) {
        pthread_cond_wait(&ag_cond, &ag_lock);
        return;
    }
    os_cond_wait(&ag_cond, &ag_lock, ms);
}

typedef struct Timer {
    JSContext* cx;
    JSValue* fn;
    f64 at;
} Timer;

static VEC(Timer) timers;

/**
 * Queue a function to run after some milliseconds: setTimeout() of async tests.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ag_set_timeout(JSCall* c) {
    f64 ms;
    if (!js_to_number(c->cx, js_argn(c, 1), &ms))
        return JS_EXCEPTION;
    vec_push(&timers, (Timer){c->cx, js_root(js_runtime(c->cx), js_argn(c, 0)),
                              now_ms() + (ms > 1 ? ms : 1)});
    return js_int((i32)timers.n);
}

/**
 * Run the next timer if it is due; returns the milliseconds until it is, -1 for none.
 * @param rt (JSRuntime*)
 * @return (f64)
 */
static f64 ag_run_timer(JSRuntime* rt) {
    size_t k = 0;
    if (!timers.n)
        return -1;
    for (size_t i = 1; i < timers.n; i++)
        if (timers.p[i].at < timers.p[k].at)
            k = i;
    Timer t = timers.p[k];
    if (t.at > now_ms())
        return t.at - now_ms();
    vec_remove(&timers, k);
    if (js_is_exception(js_call(t.cx, *t.fn, JS_UNDEFINED, 0, NULL)))
        js_take_exception(t.cx);
    js_unroot(rt, t.fn);
    return 0;
}

/**
 * Run jobs and timers until neither is pending or *done is set.
 * @param rt (JSRuntime*)
 * @param done (const int*)
 * @return (void)
 */
static void ag_run_jobs(JSRuntime* rt, const int* done) {
    for (;;) {
        js_run_jobs(rt);
        if (ag_stop || (done && *done))
            return;
        f64 t = self == &main_agent ? ag_run_timer(rt) : -1;
        if (t == 0)
            continue;
        f64 ms = js_async_wait_ms(rt);
        if (t > 0 && !(ms >= 0 && ms < t))
            ms = t;
        if (ms < 0)
            return;
        pthread_mutex_lock(&ag_lock);
        if (!self->wake && !ag_stop)
            ag_wait(ms);
        self->wake = false;
        pthread_mutex_unlock(&ag_lock);
    }
}

/**
 * Block this agent for some milliseconds: $262.agent.sleep().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ag_sleep(JSCall* c) {
    f64 ms, until;
    if (!js_to_number(c->cx, js_argn(c, 0), &ms))
        return JS_EXCEPTION;
    pthread_mutex_lock(&ag_lock);
    for (until = now_ms() + (ms > 0 ? ms : 0); !ag_stop && now_ms() < until;)
        ag_wait(until - now_ms());
    pthread_mutex_unlock(&ag_lock);
    return JS_UNDEFINED;
}

/**
 * Return the monotonic time in milliseconds: $262.agent.monotonicNow().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ag_now(JSCall* c) { return js_number(now_ms()); }

/**
 * Note that this agent will take no more broadcasts: $262.agent.leaving().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ag_leaving(JSCall* c) {
    pthread_mutex_lock(&ag_lock);
    self->running = false;
    pthread_cond_broadcast(&ag_cond);
    pthread_mutex_unlock(&ag_lock);
    return JS_UNDEFINED;
}

/**
 * Queue a string for the main agent: $262.agent.report().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ag_report(JSCall* c) {
    Arena a = {0};
    Str s   = js_to_str(c->cx, js_argn(c, 0), &a);
    if (js_has_exception(c->cx)) {
        arena_free(&a);
        return JS_EXCEPTION;
    }
    Report* r = xcalloc(1, sizeof *r + s.n + 1);
    memcpy(r->s, s.p, s.n);
    arena_free(&a);
    pthread_mutex_lock(&ag_lock);
    *reports_end = r;
    reports_end  = &r->next;
    pthread_mutex_unlock(&ag_lock);
    return JS_UNDEFINED;
}

/**
 * Return the oldest report, or null when there is none: $262.agent.getReport().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ag_get_report(JSCall* c) {
    pthread_mutex_lock(&ag_lock);
    Report* r = reports;
    if (r && !(reports = r->next))
        reports_end = &reports;
    pthread_mutex_unlock(&ag_lock);
    if (!r)
        return JS_NULL;
    JSValue s = js_string(c->cx, str_c(r->s));
    free(r);
    return s;
}

/**
 * Block until a broadcast arrives and pass it on: $262.agent.receiveBroadcast().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ag_receive(JSCall* c) {
    Agent* me = self;
    pthread_mutex_lock(&ag_lock);
    me->waiting = true;
    pthread_cond_broadcast(&ag_cond);
    while (!me->sab && !ag_stop)
        pthread_cond_wait(&ag_cond, &ag_lock);
    JSCloned* m = me->sab;
    char* big   = me->big;
    f64 num     = me->num;
    me->sab     = NULL;
    me->big     = NULL;
    me->waiting = false;
    pthread_cond_broadcast(&ag_cond);
    pthread_mutex_unlock(&ag_lock);
    if (!m)
        return JS_UNDEFINED;
    JSValue a[2] = {js_clone_read(c->cx, m, NULL), js_number(num)};
    js_clone_free(m);
    if (big) {
        JSValue s = js_string(c->cx, str_c(big));
        a[1] = js_call(c->cx, js_get(c->cx, js_global(c->cx), S("BigInt")), JS_UNDEFINED, 1, &s);
        free(big);
    }
    return js_is_exception(a[0]) || js_is_exception(a[1])
               ? JS_EXCEPTION
               : js_call(c->cx, js_argn(c, 0), JS_UNDEFINED, 2, a);
}

/**
 * Hand a buffer and a number to every running agent: $262.agent.broadcast().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ag_broadcast(JSCall* c) {
    JSContext* cx = c->cx;
    f64 num       = 0;
    char* big     = NULL;
    JSValue id = js_argn(c, 1), err = JS_UNDEFINED;
    if (js_is_bigint(id)) {
        Arena a = {0};
        big     = str_dupz(js_to_str(cx, id, &a));
        arena_free(&a);
    } else if (!js_is_undefined(id) && !js_to_number(cx, id, &num))
        return JS_EXCEPTION;
    pthread_mutex_lock(&ag_lock);
    for (Agent* a = agents; a && !js_is_exception(err); a = a->next) {
        while (a->running && !a->waiting)
            pthread_cond_wait(&ag_cond, &ag_lock);
        if (!a->running)
            continue;
        JSValue v = js_argn(c, 0);
        a->sab    = js_clone_write(cx, v, NULL, 0, NULL);
        if (!a->sab) {
            err = JS_EXCEPTION;
            break;
        }
        a->num = num;
        a->big = big ? str_dupz(str_c(big)) : NULL;
        pthread_cond_broadcast(&ag_cond);
        while (a->sab && a->running)
            pthread_cond_wait(&ag_cond, &ag_lock);
    }
    pthread_mutex_unlock(&ag_lock);
    free(big);
    return err;
}

/**
 * Run an agent on its thread: its script, then its jobs until none can come.
 * @param arg (void*)
 * @return (void*)
 */
static void* ag_main(void* arg) {
    Agent* me = self = arg;
    JSRuntime* rt    = js_runtime_new();
    js_set_can_block(rt, true);
    js_set_interrupt(rt, ag_interrupt, NULL);
    js_set_wake(rt, ag_wake, me);
    JSContext* cx                = js_context_new(rt);
    static const JSPropDef fns[] = {
        JS_METHOD("receiveBroadcast", ag_receive, 1, 0), JS_METHOD("report", ag_report, 1, 0),
        JS_METHOD("sleep", ag_sleep, 1, 0), JS_METHOD("leaving", ag_leaving, 0, 0),
        JS_METHOD("monotonicNow", ag_now, 0, 0)};
    JSValue o = js_object(cx), a = js_object(cx);
    js_define_props(cx, a, fns, ARRAY_LEN(fns));
    js_set(cx, o, S("agent"), a);
    js_define(cx, js_global(cx), S("$262"), o, JS_WC);
    pthread_mutex_lock(&ag_lock);
    me->started = me->running = true;
    pthread_cond_broadcast(&ag_cond);
    pthread_mutex_unlock(&ag_lock);
    if (js_is_exception(js_eval(cx, str_c(me->src), S("agent"), 1, 0)) && !ag_stop) {
        Arena ar = {0};
        fprintf(stderr, "agent: " STR_FMT "\n", STR_ARG(js_to_str(cx, js_take_exception(cx), &ar)));
        arena_free(&ar);
    }
    ag_run_jobs(rt, NULL);
    js_runtime_free(rt);
    pthread_mutex_lock(&ag_lock);
    me->running = false;
    pthread_cond_broadcast(&ag_cond);
    pthread_mutex_unlock(&ag_lock);
    return NULL;
}

/**
 * Start an agent and return once it runs: $262.agent.start().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ag_start(JSCall* c) {
    Arena ar = {0};
    Str s    = js_to_str(c->cx, js_argn(c, 0), &ar);
    if (js_has_exception(c->cx))
        return JS_EXCEPTION;
    Agent* a = xcalloc(1, sizeof *a);
    a->src   = str_dupz(s);
    arena_free(&ar);
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 8u << 20);
    if (pthread_create(&a->th, &at, ag_main, a))
        panic("cannot start an agent");
    pthread_attr_destroy(&at);
    pthread_mutex_lock(&ag_lock);
    while (!a->started)
        pthread_cond_wait(&ag_cond, &ag_lock);
    a->next = agents;
    agents  = a;
    pthread_mutex_unlock(&ag_lock);
    return JS_UNDEFINED;
}

/**
 * Return a new $262.agent object for the main agent.
 * @param cx (JSContext*)
 * @return (JSValue)
 */
static JSValue ag_object(JSContext* cx) {
    static const JSPropDef fns[] = {
        JS_METHOD("start", ag_start, 1, 0), JS_METHOD("broadcast", ag_broadcast, 2, 0),
        JS_METHOD("getReport", ag_get_report, 0, 0), JS_METHOD("sleep", ag_sleep, 1, 0),
        JS_METHOD("monotonicNow", ag_now, 0, 0)};
    JSValue a = js_object(cx);
    js_define_props(cx, a, fns, ARRAY_LEN(fns));
    return a;
}

/**
 * End all agents of a test.
 * @param rt (JSRuntime*)
 * @return (void)
 */
static void ag_reset(JSRuntime* rt) {
    while (timers.n)
        js_unroot(rt, vec_pop(&timers).fn);
    pthread_mutex_lock(&ag_lock);
    ag_stop = true;
    pthread_cond_broadcast(&ag_cond);
    pthread_mutex_unlock(&ag_lock);
    for (Agent *a = agents, *n; a; a = n) {
        n = a->next;
        pthread_join(a->th, NULL);
        js_clone_free(a->sab);
        free(a->big);
        free(a->src);
        free(a);
    }
    agents = NULL;
    for (Report *r = reports, *n; r; r = n) {
        n = r->next;
        free(r);
    }
    reports     = NULL;
    reports_end = &reports;
    main_agent  = (Agent){0};
    ag_stop     = false;
}
#endif
