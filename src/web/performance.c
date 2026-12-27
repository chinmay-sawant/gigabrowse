#include "event.h"

/**
 * Return the milliseconds since the time origin, rounded down to 0.1 ms.
 * @param w (Web*)
 * @return (f64)
 */
f64 web_perf_now(Web* w) { return floor((now_ms() - w->time_origin) * 10) / 10; }

typedef struct Entry {
    WebObj o;
    JSValue name, detail;
    f64 start, duration;
    const char* type;
} Entry;

/**
 * Mark the name and detail values of a PerformanceEntry for the collector.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void entry_trace(JSTracer* t, void* p) {
    js_trace(t, ((Entry*)p)->name);
    js_trace(t, ((Entry*)p)->detail);
}

WEB_CLASS(PerformanceEntry, .trace = entry_trace);

typedef struct Watcher {
    WebObj o;
    JSValue fn;
    u32 types;
    bool registered, multi;
    VEC(JSValue) queue;
} Watcher;

typedef struct Perf {
    WebTarget t;
} Perf;

typedef struct EntryList {
    WebObj o;
    JSValue arr;
} EntryList;

struct WebPerf {
    JSValue obj, timing, nav, nav_entry;
    VEC(JSValue) entries, late;
    VEC(Watcher*) watchers;
    bool queued, painted, contentful, full_queued;
    u32 nres, max_res;
    int nav_type, redirects;
};

#define ENT ((Entry*)w->self)

enum { PT_MARK = 1, PT_MEASURE = 2, PT_NAV = 4, PT_PAINT = 8, PT_RESOURCE = 16 };

static const char* const type_names[] = {"mark", "measure", "navigation", "paint", "resource"};
#define MAX_ENTRIES 100000

/**
 * Return the performance state of w, created at the first use.
 * @param w (Web*)
 * @return (struct WebPerf*)
 */
static struct WebPerf* perf(Web* w) {
    if (!w->perf) {
        w->perf          = xcalloc(1, sizeof *w->perf);
        w->perf->max_res = 250;
    }
    return w->perf;
}

/**
 * Mark every object that the performance state of w keeps alive.
 * @param t (JSTracer*)
 * @param w (Web*)
 * @return (void)
 */
void web_perf_trace(JSTracer* t, Web* w) {
    struct WebPerf* p = w->perf;
    if (!p)
        return;
    js_trace(t, p->obj);
    js_trace(t, p->timing);
    js_trace(t, p->nav);
    js_trace(t, p->nav_entry);
    for (size_t i = 0; i < p->late.n; i++)
        js_trace(t, p->late.p[i]);
    for (size_t i = 0; i < p->entries.n; i++)
        js_trace(t, p->entries.p[i]);
    for (size_t i = 0; i < p->watchers.n; i++)
        js_trace(t, p->watchers.p[i]->o.self);
}

/**
 * Free the performance state of w; the entries belong to the collector.
 * @param w (Web*)
 * @return (void)
 */
void web_perf_free(Web* w) {
    if (!w->perf)
        return;
    vec_free(&w->perf->entries);
    vec_free(&w->perf->late);
    vec_free(&w->perf->watchers);
    free(w->perf);
    w->perf = NULL;
}

/**
 * Forget the timeline of w: its window goes on with another document.
 * @param w (Web*)
 * @return (void)
 */
void web_perf_restart(Web* w) {
    memset(w->stamps, 0, sizeof w->stamps);
    struct WebPerf* p = w->perf;
    if (!p)
        return;
    p->entries.n  = 0;
    p->nav_entry  = 0;
    p->nres       = 0;
    p->painted    = false;
    p->contentful = false;
}

WEB_CLASS(Performance, .trace = NULL);

WEB_GET(WindowOrWorkerGlobalScope, performance) {
    struct WebPerf* p = perf(w->w);
    if (!p->obj)
        p->obj = ((Perf*)web_obj_new(w->w, WI_Performance, sizeof(Perf)))->t.o.self;
    return p->obj;
}

WEB_OP(Performance, now) { return js_number(web_perf_now(w->w)); }

WEB_GET(Performance, timeOrigin) { return js_number(floor(w->w->wall_origin * 10) / 10); }

WEB_GET(PerformanceEntry, name) { return ENT->name; }

WEB_GET(PerformanceEntry, entryType) { return web_atom(w->w, atom(str_c(ENT->type))); }

WEB_GET(PerformanceEntry, startTime) { return js_number(ENT->start); }

WEB_GET(PerformanceEntry, duration) {
    Web* o = ENT->o.w;
    return js_number(!strcmp(ENT->type, "navigation") && w->w->perf
                         ? (o->stamps[5] ? floor((o->stamps[5] - o->time_origin) * 10) / 10 : 0)
                         : ENT->duration);
}

WEB_GET(PerformanceMark, detail) { return ENT->detail; }

WEB_GET(PerformanceMeasure, detail) { return ENT->detail; }

/**
 * Return an array of the entries with this name and type (NULL: any), by start time, stable.
 * @param w (Web*)
 * @param v (const JSValue*)
 * @param n (size_t)
 * @param name (const Str*)
 * @param type (const Str*)
 * @return (JSValue)
 */
static JSValue select_entries(Web* w, const JSValue* v, size_t n, const Str* name,
                              const Str* type) {
    JSValue out     = js_array(w->cx, NULL, 0);
    VEC(JSValue) in = {0};
    for (size_t i = 0; i < n; i++) {
        Entry* e = web_unwrap(v[i], WI_PerformanceEntry);
        if ((type && !str_eq(str_c(e->type), *type)) ||
            (name && !str_eq(js_str_atomic(w->cx, e->name), *name)))
            continue;
        vec_push(&in, v[i]);
    }
    JSValue *a = in.p, *tmp = xreallocarray(NULL, in.n + 1, sizeof *tmp);
#define START(x) (((Entry*)web_unwrap(x, WI_PerformanceEntry))->start)
    for (size_t wd = 1; wd < in.n; wd *= 2) {
        for (size_t lo = 0; lo < in.n; lo += 2 * wd) {
            size_t mid = MIN(lo + wd, in.n), hi = MIN(lo + 2 * wd, in.n), i = lo, j = mid;
            for (size_t k = lo; k < hi; k++)
                tmp[k] = j >= hi || (i < mid && START(a[i]) <= START(a[j])) ? a[i++] : a[j++];
        }
        JSValue* s = a;
        a          = tmp;
        tmp        = s;
    }
    for (size_t i = 0; i < in.n; i++)
        js_array_push(w->cx, out, a[i]);
    free(a);
    free(tmp);
    return out;
}

#define ALL perf(w->w)->entries.p, perf(w->w)->entries.n

WEB_OP(Performance, getEntries) { return select_entries(w->w, ALL, NULL, NULL); }

WEB_OP(Performance, getEntriesByType) { return select_entries(w->w, ALL, NULL, &w->a[0].s); }

WEB_OP(Performance, getEntriesByName) {
    return select_entries(w->w, ALL, &w->a[0].s, w->a[1].has ? &w->a[1].s : NULL);
}

/**
 * Mark the entry array of a PerformanceObserverEntryList.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void list_trace(JSTracer* t, void* p) { js_trace(t, ((EntryList*)p)->arr); }

WEB_CLASS(PerformanceObserverEntryList, .trace = list_trace);

/**
 * Select entries from this PerformanceObserverEntryList; a NULL name or type matches any.
 * @param w (WCall*)
 * @param name (const Str*)
 * @param type (const Str*)
 * @return (JSValue)
 */
static JSValue from_list(WCall* w, const Str* name, const Str* type) {
    JSValue arr = ((EntryList*)w->self)->arr;
    u32 n       = (u32)js_length(w->cx, arr);
    JSValue* v  = arena_array(&w->ar, JSValue, n + 1);
    for (u32 i = 0; i < n; i++)
        v[i] = js_get_index(w->cx, arr, i);
    return select_entries(w->w, v, n, name, type);
}

WEB_OP(PerformanceObserverEntryList, getEntries) { return from_list(w, NULL, NULL); }

WEB_OP(PerformanceObserverEntryList, getEntriesByType) { return from_list(w, NULL, &w->a[0].s); }

WEB_OP(PerformanceObserverEntryList, getEntriesByName) {
    return from_list(w, &w->a[0].s, w->a[1].has ? &w->a[1].s : NULL);
}

/**
 * Mark the callback and the queued entries of a PerformanceObserver.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void watcher_trace(JSTracer* t, void* p) {
    Watcher* x = p;
    js_trace(t, x->fn);
    for (size_t i = 0; i < x->queue.n; i++)
        js_trace(t, x->queue.p[i]);
}

/**
 * Free the entry queue of a dead PerformanceObserver.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void watcher_finalize(JSRuntime* rt, void* p) { vec_free(&((Watcher*)p)->queue); }

WEB_CLASS(PerformanceObserver, .trace = watcher_trace, .finalize = watcher_finalize);
#define WATCH ((Watcher*)w->self)

/**
 * Return the bit of an entry type in Watcher.types, 0 for an unknown type.
 * @param s (Str)
 * @return (u32)
 */
static u32 type_bit(Str s) {
    for (u32 i = 0; i < ARRAY_LEN(type_names); i++)
        if (str_eq(s, str_c(type_names[i])))
            return 1u << i;
    return 0;
}

/**
 * Return the queued entries of x as an array and empty the queue.
 * @param w (Web*)
 * @param x (Watcher*)
 * @return (JSValue)
 */
static JSValue take(Web* w, Watcher* x) {
    JSValue a  = js_array(w->cx, x->queue.p, (u32)x->queue.n);
    x->queue.n = 0;
    return a;
}

/**
 * Task: call each PerformanceObserver that has queued entries.
 * @param w (Web*)
 * @param d (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void deliver(Web* w, JSValue d, void* ud) {
    struct WebPerf* p = perf(w);
    p->queued         = false;
    JSValue hold      = js_array(w->cx, NULL, 0);
    for (size_t i = 0; i < p->watchers.n; i++)
        js_array_push(w->cx, hold, p->watchers.p[i]->o.self);
    for (i64 i = 0, n = js_length(w->cx, hold); i < n && !w->dead; i++) {
        Watcher* x = web_unwrap(js_get_index(w->cx, hold, (u32)i), WI_PerformanceObserver);
        if (!x->queue.n)
            continue;
        EntryList* l = web_obj_new(w, WI_PerformanceObserverEntryList, sizeof *l);
        l->arr       = take(w, x);
        JSValue opts = js_object(w->cx);
        js_set(w->cx, opts, S("droppedEntriesCount"), js_int(0));
        JSValue a[3] = {l->o.self, x->o.self, opts};
        web_call_report(w, x->fn, x->o.self, 3, a);
    }
}

/**
 * Queue the task that calls the observers, unless it is queued already.
 * @param w (Web*)
 * @return (void)
 */
static void wake(Web* w) {
    if (!perf(w)->queued) {
        perf(w)->queued = true;
        web_post_task(w, deliver, JS_UNDEFINED, NULL, 0);
    }
}

/**
 * Queue e for each observer of its type and wake them; full queues drop it.
 * @param w (Web*)
 * @param e (Entry*)
 * @return (void)
 */
static void tell_watchers(Web* w, Entry* e) {
    struct WebPerf* p = perf(w);
    u32 bit           = type_bit(str_c(e->type));
    for (size_t i = 0; i < p->watchers.n; i++)
        if (p->watchers.p[i]->types & bit && p->watchers.p[i]->queue.n < MAX_ENTRIES) {
            vec_push(&p->watchers.p[i]->queue, e->o.self);
            wake(w);
        }
}

/**
 * Tell the observers about e and add it to the timeline, unless that is full.
 * @param w (Web*)
 * @param e (Entry*)
 * @return (void)
 */
static void queue_entry(Web* w, Entry* e) {
    struct WebPerf* p = perf(w);
    tell_watchers(w, e);
    if (p->entries.n < MAX_ENTRIES)
        vec_push(&p->entries, e->o.self);
}

WEB_CTOR(PerformanceObserver) {
    Watcher* x = web_obj_new_ctor(w, sizeof *x);
    if (!x)
        return JS_EXCEPTION;
    x->fn = w->a[0].v;
    return x->o.self;
}

/**
 * Remove x from the observers that are registered with w.
 * @param w (Web*)
 * @param x (Watcher*)
 * @return (void)
 */
static void leave_list(Web* w, Watcher* x) {
    struct WebPerf* p = perf(w);
    for (size_t i = 0; i < p->watchers.n; i++)
        if (p->watchers.p[i] == x) {
            vec_remove(&p->watchers, i);
            return;
        }
}

WEB_OP(PerformanceObserver, observe) {
    const WVal* o        = w->a[0].dict;
    const WVal *types    = &o[WD_PerformanceObserverInit_entryTypes],
               *type     = &o[WD_PerformanceObserverInit_type],
               *buffered = &o[WD_PerformanceObserverInit_buffered];
    if (!types->has && !type->has)
        return web_type_error(
            w, "An observe() call must include either entryTypes or type arguments.");
    if (types->has && (type->has || buffered->has))
        return web_type_error(
            w, "An observe() call must not include both entryTypes and type arguments.");
    if (WATCH->registered && WATCH->multi == type->has)
        return web_fail(w, "InvalidModificationError",
                        "This PerformanceObserver has performed observe({%s}), therefore it cannot "
                        "perform observe({%s}).",
                        type->has ? "entryTypes:[...]" : "type:...",
                        type->has ? "type:..." : "entryTypes:[...]");
    u32 bits = 0;
    if (types->has)
        for (u32 i = 0; i < types->seq.n; i++)
            bits |= type_bit(types->seq.v[i].s);
    else
        bits = type_bit(type->s);
    if (!bits)
        return JS_UNDEFINED;
    WATCH->types = types->has ? bits : WATCH->types | bits;
    WATCH->multi = types->has;
    if (!WATCH->registered) {
        WATCH->registered = true;
        vec_push(&perf(w->w)->watchers, WATCH);
    }
    if (type->has && buffered->has && buffered->b) {
        struct WebPerf* p = perf(w->w);
        for (size_t i = 0; i < p->entries.n; i++)
            if (type_bit(str_c(((Entry*)web_unwrap(p->entries.p[i], WI_PerformanceEntry))->type)) &
                bits)
                vec_push(&WATCH->queue, p->entries.p[i]);
        if (WATCH->queue.n)
            wake(w->w);
    }
    return JS_UNDEFINED;
}

WEB_OP(PerformanceObserver, disconnect) {
    leave_list(w->w, WATCH);
    WATCH->registered = WATCH->multi = false;
    WATCH->types                     = 0;
    WATCH->queue.n                   = 0;
    return JS_UNDEFINED;
}

WEB_OP(PerformanceObserver, takeRecords) { return take(w->w, WATCH); }

WEB_GET(PerformanceObserver, supportedEntryTypes) {
    JSValue v[ARRAY_LEN(type_names)];
    u32 n = 0;
    for (u32 i = 0; i < ARRAY_LEN(type_names); i++)
        if (w->w->page || (1u << i) & (PT_MARK | PT_MEASURE | PT_RESOURCE))
            v[n++] = web_str(w->w, str_c(type_names[i]));
    return web_frozen(w->w, js_array(w->cx, v, n));
}

typedef struct Empty {
    WebObj o;
} Empty;

WEB_CLASS(PerformanceTiming, .trace = NULL);
WEB_CLASS(PerformanceNavigation, .trace = NULL);

enum { TM_INTERACTIVE, TM_DCL_START, TM_DCL_END, TM_COMPLETE, TM_LOAD_START, TM_LOAD_END };

WEB_GET(Performance, timing) {
    struct WebPerf* p = perf(w->w);
    if (!p->timing)
        p->timing = ((Empty*)web_obj_new(w->w, WI_PerformanceTiming, sizeof(Empty)))->o.self;
    return p->timing;
}

WEB_GET(Performance, navigation) {
    struct WebPerf* p = perf(w->w);
    if (!p->nav)
        p->nav = ((Empty*)web_obj_new(w->w, WI_PerformanceNavigation, sizeof(Empty)))->o.self;
    return p->nav;
}

WEB_GET(PerformanceNavigation, type) { return js_int(perf(((WebObj*)w->self)->w)->nav_type); }

WEB_GET(PerformanceNavigation, redirectCount) {
    return js_int(perf(((WebObj*)w->self)->w)->redirects);
}

/**
 * Convert a monotonic time to whole milliseconds since the Unix epoch; 0 stays 0.
 * @param w (Web*)
 * @param at (f64)
 * @return (f64)
 */
static f64 epoch(Web* w, f64 at) { return at ? floor(w->wall_origin + (at - w->time_origin)) : 0; }

/**
 * Return the monotonic time of a PerformanceTiming attribute, 0 when it has not happened.
 * @param w (Web*)
 * @param name (const char*)
 * @return (f64)
 */
static f64 stamp(Web* w, const char* name) {
    static const struct {
        const char* name;
        int at;
    } k[] = {{"domInteractive", TM_INTERACTIVE},       {"domContentLoadedEventStart", TM_DCL_START},
             {"domContentLoadedEventEnd", TM_DCL_END}, {"domComplete", TM_COMPLETE},
             {"loadEventStart", TM_LOAD_START},        {"loadEventEnd", TM_LOAD_END}};

    for (size_t i = 0; i < ARRAY_LEN(k); i++)
        if (!strcmp(name, k[i].name))
            return w->stamps[k[i].at];
    static const char* const never[] = {"unloadEventStart", "unloadEventEnd", "redirectStart",
                                        "redirectEnd", "secureConnectionStart"};
    for (size_t i = 0; i < ARRAY_LEN(never); i++)
        if (!strcmp(name, never[i]))
            return 0;
    return w->time_origin;
}

/**
 * The engine announces loading through events; the times of these are what the timing objects show.
 * @param w (Web*)
 * @param type (Str)
 * @param end (bool)
 * @return (void)
 */
void web_note_load_event(Web* w, Str type, bool end) {
    int at = str_eq(type, S("DOMContentLoaded")) ? TM_DCL_START + end
             : str_eq(type, S("load"))           ? TM_LOAD_START + end
                                                 : -1;
    if (str_eq(type, S("readystatechange")) && !end) {
        Str r = w->page ? page_ready_state(w->page) : S("");
        at    = str_eq(r, S("interactive")) ? TM_INTERACTIVE
                : str_eq(r, S("complete"))  ? TM_COMPLETE
                                            : -1;
    }
    if (at >= 0 && !w->stamps[at])
        w->stamps[at] = now_ms();
    if (at == TM_LOAD_END && perf(w)->nav_entry)
        tell_watchers(w, web_unwrap(perf(w)->nav_entry, WI_PerformanceEntry));
}

/**
 * Implement the getters of PerformanceTiming: the member's time in epoch milliseconds.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue timing(WCall* w) { return js_number(epoch(w->w, stamp(w->w, w->m->name))); }

WEB_GET(PerformanceTiming, navigationStart) { return timing(w); }

WEB_GET(PerformanceTiming, unloadEventStart) { return timing(w); }

WEB_GET(PerformanceTiming, unloadEventEnd) { return timing(w); }

WEB_GET(PerformanceTiming, redirectStart) { return timing(w); }

WEB_GET(PerformanceTiming, redirectEnd) { return timing(w); }

WEB_GET(PerformanceTiming, fetchStart) { return timing(w); }

WEB_GET(PerformanceTiming, domainLookupStart) { return timing(w); }

WEB_GET(PerformanceTiming, domainLookupEnd) { return timing(w); }

WEB_GET(PerformanceTiming, connectStart) { return timing(w); }

WEB_GET(PerformanceTiming, connectEnd) { return timing(w); }

WEB_GET(PerformanceTiming, secureConnectionStart) { return timing(w); }

WEB_GET(PerformanceTiming, requestStart) { return timing(w); }

WEB_GET(PerformanceTiming, responseStart) { return timing(w); }

WEB_GET(PerformanceTiming, responseEnd) { return timing(w); }

WEB_GET(PerformanceTiming, domLoading) { return timing(w); }

WEB_GET(PerformanceTiming, domInteractive) { return timing(w); }

WEB_GET(PerformanceTiming, domContentLoadedEventStart) { return timing(w); }

WEB_GET(PerformanceTiming, domContentLoadedEventEnd) { return timing(w); }

WEB_GET(PerformanceTiming, domComplete) { return timing(w); }

WEB_GET(PerformanceTiming, loadEventStart) { return timing(w); }

WEB_GET(PerformanceTiming, loadEventEnd) { return timing(w); }

/**
 * Return true if s names an attribute of PerformanceTiming, which user marks may not use.
 * @param s (Str)
 * @return (bool)
 */
static bool timing_name(Str s) {
    const WebIface* t = &web_ifaces[WI_PerformanceTiming];
    for (int i = 0; i < t->nmembers; i++)
        if (t->members[i].kind == WM_ATTR && str_eq(str_c(t->members[i].name), s))
            return true;
    return false;
}

/**
 * Return a structured clone of the detail option, null without one, JS_EXCEPTION on failure.
 * @param w (WCall*)
 * @param v (const WVal*)
 * @return (JSValue)
 */
static JSValue detail(WCall* w, const WVal* v) {
    return v->has && !js_is_nullish(v->v) ? web_clone(w, w->w, v->v, NULL, NULL) : JS_NULL;
}

/**
 * Initialize e from the PerformanceMark arguments; returns the entry or JS_EXCEPTION.
 * @param w (WCall*)
 * @param e (Entry*)
 * @return (JSValue)
 */
static JSValue fill_mark(WCall* w, Entry* e) {
    const WVal *o = w->a[1].dict, *st = &o[WD_PerformanceMarkOptions_startTime];
    if (timing_name(w->a[0].s))
        return web_fail(
            w, "SyntaxError",
            "'" STR_FMT
            "' is part of the PerformanceTiming interface, and cannot be used as a mark name.",
            STR_ARG(w->a[0].s));
    if (st->has && st->d < 0)
        return web_type_error(w, "'" STR_FMT "' cannot have a negative start time.",
                              STR_ARG(w->a[0].s));
    e->name   = web_str(w->w, w->a[0].s);
    e->type   = "mark";
    e->start  = st->has ? st->d : web_perf_now(w->w);
    e->detail = detail(w, &o[WD_PerformanceMarkOptions_detail]);
    return js_is_exception(e->detail) ? JS_EXCEPTION : e->o.self;
}

WEB_CTOR(PerformanceMark) {
    Entry* e = web_obj_new_ctor(w, sizeof *e);
    return e ? fill_mark(w, e) : JS_EXCEPTION;
}

WEB_OP(Performance, mark) {
    Entry* e  = web_obj_new(w->w, WI_PerformanceMark, sizeof *e);
    JSValue r = fill_mark(w, e);
    if (!js_is_exception(r))
        queue_entry(w->w, e);
    return r;
}

/**
 * Convert a mark to a timestamp in *out: a number, a mark name or a timing name; false = threw.
 * @param w (WCall*)
 * @param v (const WVal*)
 * @param out (f64*)
 * @return (bool)
 */
static bool mark_time(WCall* w, const WVal* v, f64* out) {
    if (v->kind == WT_DOUBLE) {
        if (v->d < 0) {
            web_type_error(w, "The provided mark timestamp is negative.");
            return false;
        }
        *out = v->d;
        return true;
    }
    struct WebPerf* p = perf(w->w);
    for (size_t i = p->entries.n; i-- > 0;) {
        Entry* e = web_unwrap(p->entries.p[i], WI_PerformanceMark);
        if (e && str_eq(js_str_atomic(w->cx, e->name), v->s)) {
            *out = e->start;
            return true;
        }
    }
    if (timing_name(v->s)) {
        char name[64];
        snprintf(name, sizeof name, STR_FMT, STR_ARG(v->s));
        f64 at = stamp(w->w, name);
        if (!at) {
            web_fail(w, "InvalidAccessError",
                     "'" STR_FMT "' is empty: either the event hasn't happened yet, or it would "
                     "provide cross-origin timing information.",
                     STR_ARG(v->s));
            return false;
        }
        *out = at - w->w->time_origin;
        return true;
    }
    web_fail(w, "SyntaxError", "The mark '" STR_FMT "' does not exist.", STR_ARG(v->s));
    return false;
}

typedef struct {
    const WVal *start, *end, *duration, *detail;
} MeasureArgs;

/**
 * Read the start or options argument and the end mark of measure(); false = threw.
 * @param w (WCall*)
 * @param m (MeasureArgs*)
 * @return (bool)
 */
static bool measure_args(WCall* w, MeasureArgs* m) {
    const WVal* so = &w->a[1];
    *m             = (MeasureArgs){.end = w->a[2].has ? &w->a[2] : NULL};
    if (so->kind != WT_DICT) {
        m->start = so->has ? so : NULL;
        return true;
    }
    const WVal* d = so->dict;
#define OPT(n)                                                                                     \
    (d[WD_PerformanceMeasureOptions_##n].has ? &d[WD_PerformanceMeasureOptions_##n] : NULL)
    MeasureArgs o = {OPT(start), OPT(end), OPT(duration), OPT(detail)};
#undef OPT
    if (!o.start && !o.end && !o.duration && !o.detail)
        return true;
    const char* bad =
        m->end               ? "|end_mark| must not be passed."
        : !o.start && !o.end ? "at least one of its 'start' or 'end' properties must be present."
        : o.start && o.end && o.duration
            ? "it must not have all of its 'start', 'duration', and 'end' properties defined"
            : NULL;
    if (bad)
        web_type_error(w, "If a non-empty PerformanceMeasureOptions object was passed, %s", bad);
    *m = o;
    return !bad;
}

WEB_OP(Performance, measure) {
    MeasureArgs m;
    if (!measure_args(w, &m))
        return JS_EXCEPTION;
    f64 a = 0, b = web_perf_now(w->w), n = m.duration ? m.duration->d : 0;
    if (n < 0)
        return web_type_error(w, "The provided duration is negative.");
    if (m.end && !mark_time(w, m.end, &b))
        return JS_EXCEPTION;
    if (m.start && !mark_time(w, m.start, &a))
        return JS_EXCEPTION;
    if (!m.end && m.start && m.duration)
        b = a + n;
    if (!m.start && m.end && m.duration)
        a = b - n;
    Entry* e    = web_obj_new(w->w, WI_PerformanceMeasure, sizeof *e);
    e->name     = web_str(w->w, w->a[0].s);
    e->type     = "measure";
    e->start    = a;
    e->duration = b - a;
    e->detail   = m.detail ? detail(w, m.detail) : JS_NULL;
    if (js_is_exception(e->detail))
        return JS_EXCEPTION;
    queue_entry(w->w, e);
    return e->o.self;
}

/**
 * Remove the timeline entries of a type, only those named by argument 0 if it is given.
 * @param w (WCall*)
 * @param type (const char*)
 * @return (JSValue)
 */
static JSValue clear(WCall* w, const char* type) {
    struct WebPerf* p = perf(w->w);
    size_t k          = 0;
    for (size_t i = 0; i < p->entries.n; i++) {
        Entry* e = web_unwrap(p->entries.p[i], WI_PerformanceEntry);
        if (strcmp(e->type, type) || (w->m->nsigs && w->m->sigs[0].nargs && w->a[0].has &&
                                      !str_eq(js_str_atomic(w->cx, e->name), w->a[0].s)))
            p->entries.p[k++] = p->entries.p[i];
    }
    p->entries.n = k;
    return JS_UNDEFINED;
}

WEB_OP(Performance, clearMarks) { return clear(w, "mark"); }

WEB_OP(Performance, clearMeasures) { return clear(w, "measure"); }

typedef struct ResEntry {
    Entry e;
    const char* initiator;
    JSValue protocol, ctype, cenc;
    f64 headers, end;
    u64 transfer, encoded, decoded;
    int status;
    bool hidden, blocking, cached;
} ResEntry;

/**
 * Mark the values of a PerformanceResourceTiming entry.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void res_trace(JSTracer* t, void* p) {
    ResEntry* r = p;
    entry_trace(t, p);
    js_trace(t, r->protocol);
    js_trace(t, r->ctype);
    js_trace(t, r->cenc);
}

WEB_CLASS(PerformanceResourceTiming, .trace = res_trace);
WEB_CLASS(PerformanceNavigationTiming, .trace = res_trace);
WEB_CLASS(PerformancePaintTiming, .trace = entry_trace);

WEB_OP(PerformancePaintTiming, toJSON) { return web_default_tojson(w); }

WEB_GET(PaintTimingMixin, paintTime) { return js_number(ENT->start); }

WEB_GET(PaintTimingMixin, presentationTime) { return js_number(ENT->start); }

WEB_GET(PaintTimingMixin, renderTime) { return js_number(ENT->start); }

#define RES ((ResEntry*)w->self)

/**
 * Return at relative to the time origin in ms, rounded down to 0.1 ms and never negative.
 * @param w (Web*)
 * @param at (f64)
 * @return (f64)
 */
static f64 since(Web* w, f64 at) {
    f64 d = floor((at - w->time_origin) * 10) / 10;
    return d > 0 ? d : 0;
}

/**
 * Implement the time getters of PerformanceResourceTiming; hidden phases read 0.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue res_time(WCall* w) {
    static const char* const at_headers[] = {"responseStart", "finalResponseHeadersStart"};
    static const char* const never[]      = {"workerStart",
                                             "redirectStart",
                                             "redirectEnd",
                                             "firstInterimResponseStart",
                                             "workerRouterEvaluationStart",
                                             "workerCacheLookupStart"};
    const char* n                         = w->m->name;
    if (!strcmp(n, "fetchStart"))
        return js_number(RES->e.start);
    if (!strcmp(n, "responseEnd"))
        return js_number(RES->end);
    if (RES->hidden)
        return js_int(0);
    for (size_t i = 0; i < ARRAY_LEN(never); i++)
        if (!strcmp(n, never[i]))
            return js_int(0);
    for (size_t i = 0; i < ARRAY_LEN(at_headers); i++)
        if (!strcmp(n, at_headers[i]))
            return js_number(RES->headers);
    if (!strcmp(n, "secureConnectionStart") &&
        !str_starts(js_str_atomic(w->cx, RES->e.name), S("https:")))
        return js_int(0);
    return js_number(RES->e.start);
}

#define RT(n)                                                                                      \
    WEB_GET(PerformanceResourceTiming, n) { return res_time(w); }

// clang-format off
RT(workerStart)
RT(redirectStart)
RT(redirectEnd)
RT(fetchStart)
RT(domainLookupStart)
RT(domainLookupEnd)
RT(connectStart)
RT(connectEnd)
RT(secureConnectionStart)
RT(requestStart)
RT(finalResponseHeadersStart)
RT(firstInterimResponseStart)
RT(responseStart)
RT(responseEnd)
// clang-format on

WEB_GET(PerformanceResourceTiming, initiatorType) { return web_str(w->w, str_c(RES->initiator)); }

WEB_GET(PerformanceResourceTiming, deliveryType) {
    return web_str(w->w, RES->cached && !RES->hidden ? S("cache") : S(""));
}

WEB_GET(PerformanceResourceTiming, nextHopProtocol) { return RES->protocol; }

WEB_GET(PerformanceResourceTiming, transferSize) { return js_number((f64)RES->transfer); }

WEB_GET(PerformanceResourceTiming, encodedBodySize) { return js_number((f64)RES->encoded); }

WEB_GET(PerformanceResourceTiming, decodedBodySize) { return js_number((f64)RES->decoded); }

WEB_GET(PerformanceResourceTiming, responseStatus) { return js_int(RES->status); }

WEB_GET(PerformanceResourceTiming, renderBlockingStatus) {
    return web_str(w->w, RES->blocking ? S("blocking") : S("non-blocking"));
}

WEB_GET(PerformanceResourceTiming, contentType) { return RES->ctype; }

WEB_GET(PerformanceResourceTiming, contentEncoding) { return RES->cenc; }

/**
 * Implement the time getters of PerformanceNavigationTiming, relative to the time origin.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue nav_time(WCall* w) {
    Web* o = ((WebObj*)w->self)->w;
    f64 at = stamp(o, w->m->name);
    return js_number(at ? since(o, at) : 0);
}

#define NT(n)                                                                                      \
    WEB_GET(PerformanceNavigationTiming, n) { return nav_time(w); }

// clang-format off
NT(unloadEventStart)
NT(unloadEventEnd)
NT(domInteractive)
NT(domContentLoadedEventStart)
NT(domContentLoadedEventEnd)
NT(domComplete)
NT(loadEventStart)
NT(loadEventEnd)
// clang-format on

WEB_GET(PerformanceNavigationTiming, type) {
    static const char* const t[] = {"navigate", "reload", "back_forward"};
    return web_str(w->w, str_c(t[perf(((WebObj*)w->self)->w)->nav_type]));
}

WEB_GET(PerformanceNavigationTiming, redirectCount) {
    return js_int(perf(((WebObj*)w->self)->w)->redirects);
}

/**
 * Create a timing entry of interface id for r; an opaque response shows no sizes or status.
 * @param w (Web*)
 * @param id (WebIfaceId)
 * @param r (const WebResource*)
 * @return (ResEntry*)
 */
static ResEntry* res_new(Web* w, WebIfaceId id, const WebResource* r) {
    ResEntry* e   = web_obj_new(w, id, sizeof *e);
    bool show     = !r->hidden;
    e->e.name     = web_str(w, r->url);
    e->e.detail   = JS_NULL;
    e->e.start    = since(w, r->start);
    e->end        = since(w, r->end);
    e->e.duration = e->end - e->e.start;
    e->headers    = since(w, r->headers);
    e->initiator  = r->initiator;
    e->hidden     = r->hidden;
    e->blocking   = r->blocking;
    e->cached     = r->cached;
    e->status     = show ? r->status : 0;
    e->encoded    = show ? r->encoded : 0;
    e->decoded    = show ? r->decoded : 0;
    e->transfer   = !show || r->cached ? 0 : r->encoded + 300;
    e->protocol   = web_str(w, show ? r->protocol : S(""));
    e->ctype      = web_str(w, show ? r->content_type : S(""));
    e->cenc       = web_str(w, show ? r->content_encoding : S(""));
    return e;
}

/**
 * Task: fire a buffer full event, then move the late entries into the timeline.
 * @param w (Web*)
 * @param d (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void buffer_full(Web* w, JSValue d, void* ud) {
    struct WebPerf* p = perf(w);
    while (p->late.n && !w->dead) {
        size_t before = p->late.n;
        if (p->nres >= p->max_res)
            web_fire(w, js_get(w->cx, web_window(w), S("performance")),
                     S("resourcetimingbufferfull"), (EventInit){0});
        size_t k = 0;
        while (k < p->late.n && p->nres < p->max_res) {
            vec_push(&p->entries, p->late.p[k++]);
            p->nres++;
        }
        memmove(p->late.p, p->late.p + k, (p->late.n - k) * sizeof *p->late.p);
        p->late.n -= k;
        if (p->late.n >= before)
            p->late.n = 0;
    }
    p->full_queued = false;
}

/**
 * Record a finished HTTP load as a resource entry; one that does not fit waits in the late list.
 * @param w (Web*)
 * @param r (const WebResource*)
 * @return (void)
 */
void web_note_resource(Web* w, const WebResource* r) {
    if (w->dead || !str_starts(r->url, S("http")))
        return;
    struct WebPerf* p = perf(w);
    ResEntry* e       = res_new(w, WI_PerformanceResourceTiming, r);
    e->e.type         = "resource";
    tell_watchers(w, &e->e);
    if (p->nres < p->max_res && !p->full_queued) {
        vec_push(&p->entries, e->e.o.self);
        p->nres++;
        return;
    }
    if (p->late.n < MAX_ENTRIES)
        vec_push(&p->late, e->e.o.self);
    if (!p->full_queued) {
        p->full_queued = true;
        web_post_task(w, buffer_full, JS_UNDEFINED, NULL, 0);
    }
}

WEB_OP(Performance, clearResourceTimings) {
    clear(w, "resource");
    perf(w->w)->nres = 0;
    return JS_UNDEFINED;
}

WEB_OP(Performance, setResourceTimingBufferSize) {
    perf(w->w)->max_res = MIN(w->a[0].u, MAX_ENTRIES);
    return JS_UNDEFINED;
}

/**
 * Record the navigation entry of w once and move the time origin back to its start.
 * @param w (Web*)
 * @param r (const WebResource*)
 * @param type (int)
 * @param redirects (int)
 * @return (void)
 */
void web_note_navigation(Web* w, const WebResource* r, int type, int redirects) {
    struct WebPerf* p = perf(w);
    if (w->dead || p->nav_entry)
        return;
    f64 back = w->time_origin - r->start;
    if (back > 0) {
        w->time_origin -= back;
        w->wall_origin -= back;
    }
    p->nav_type  = CLAMP(type, 0, 2);
    p->redirects = redirects;
    ResEntry* e  = res_new(w, WI_PerformanceNavigationTiming, r);
    e->e.type    = "navigation";
    p->nav_entry = e->e.o.self;
    vec_push(&p->entries, p->nav_entry);
}

/**
 * Record first-paint and, if contentful, first-contentful-paint; each at most once.
 * @param w (Web*)
 * @param contentful (bool)
 * @return (void)
 */
void web_note_paint(Web* w, bool contentful) {
    struct WebPerf* p = perf(w);
    if (w->dead || (p->painted && (p->contentful || !contentful)))
        return;
    static const char* const names[] = {"first-paint", "first-contentful-paint"};
    for (int i = p->painted; i <= contentful; i++) {
        Entry* e  = web_obj_new(w, WI_PerformancePaintTiming, sizeof *e);
        e->name   = web_str(w, str_c(names[i]));
        e->detail = JS_NULL;
        e->type   = "paint";
        e->start  = web_perf_now(w);
        queue_entry(w, e);
    }
    p->painted = true;
    p->contentful |= contentful;
}
