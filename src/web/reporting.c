#include "fetch.h"
#include "web.h"

typedef struct Watcher {
    WebObj o;
    JSValue fn, reports;
    JSValue types;
    bool buffered;
} Watcher;

static const char watchers_key, past_key;

/**
 * Mark the function, the types and the waiting reports of an observer.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void watcher_trace(JSTracer* t, void* p) {
    const Watcher* x = p;
    js_trace(t, x->fn);
    js_trace(t, x->reports);
    js_trace(t, x->types);
}

WEB_CLASS(ReportingObserver, .trace = watcher_trace);
#define WATCHER ((Watcher*)w->self)

/**
 * Return an array that a realm keeps under a key.
 * @param w (Web*)
 * @param key (const char*)
 * @return (JSValue)
 */
static JSValue kept(Web* w, const char* key) {
    JSValue v = *web_same(w, w, WI_Window, key);
    if (!v) {
        v                               = js_array(w->cx, NULL, 0);
        *web_same(w, w, WI_Window, key) = v;
    }
    return v;
}

/**
 * Replace the array under a key by one without its first `skip` items and without `out`.
 * @param w (Web*)
 * @param key (const char*)
 * @param skip (u32)
 * @param out (JSValue)
 * @return (void)
 */
static void thin(Web* w, const char* key, u32 skip, JSValue out) {
    JSValue old = kept(w, key), left = js_array(w->cx, NULL, 0);
    for (u32 i = skip, n = (u32)js_length(w->cx, old); i < n; i++) {
        JSValue v = js_get_index(w->cx, old, i);
        if (v != out)
            js_array_push(w->cx, left, v);
    }
    *web_same(w, w, WI_Window, key) = left;
}

WEB_CTOR(ReportingObserver) {
    Watcher* x = web_obj_new_ctor(w, sizeof *x);
    if (!x)
        return JS_EXCEPTION;
    const WVal* o = w->a[1].dict;
    x->fn         = w->a[0].v;
    x->buffered   = o[WD_ReportingObserverOptions_buffered].b;
    if (o[WD_ReportingObserverOptions_types].has) {
        const WSeq s = o[WD_ReportingObserverOptions_types].seq;
        x->types     = js_array(w->cx, NULL, 0);
        for (u32 i = 0; i < s.n; i++)
            js_array_push(w->cx, x->types, web_str(w->w, s.v[i].s));
    }
    return x->o.self;
}

/**
 * Task: tell every observer the reports that wait for it.
 * @param w (Web*)
 * @param data (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void tell(Web* w, JSValue data, void* ud) {
    JSValue all = kept(w, &watchers_key), now = js_array(w->cx, NULL, 0);
    for (u32 i = 0, n = (u32)js_length(w->cx, all); i < n; i++)
        js_array_push(w->cx, now, js_get_index(w->cx, all, i));
    for (u32 i = 0, n = (u32)js_length(w->cx, now); i < n && !w->dead; i++) {
        Watcher* x = web_unwrap(js_get_index(w->cx, now, i), WI_ReportingObserver);
        if (!x || !x->reports)
            continue;
        JSValue argv[] = {x->reports, x->o.self};
        x->reports     = 0;
        web_call_report(w, x->fn, x->o.self, ARRAY_LEN(argv), argv);
    }
}

/**
 * Tell whether an observer wants reports of a type.
 * @param w (Web*)
 * @param x (const Watcher*)
 * @param type (JSValue)
 * @return (bool)
 */
static bool wanted(Web* w, const Watcher* x, JSValue type) {
    u32 n = x->types ? (u32)js_length(w->cx, x->types) : 0;
    for (u32 i = 0; i < n; i++)
        if (js_strict_equals(js_get_index(w->cx, x->types, i), type))
            return true;
    return !n;
}

/**
 * Hand a report to an observer; the first one that waits makes the task that tells it.
 * @param w (Web*)
 * @param x (Watcher*)
 * @param report (JSValue)
 * @return (void)
 */
static void hand(Web* w, Watcher* x, JSValue report) {
    if (!wanted(w, x, js_get(w->cx, report, S("type"))))
        return;
    if (!x->reports) {
        x->reports = js_array(w->cx, NULL, 0);
        web_post_task(w, tell, JS_UNDEFINED, NULL, 0);
    }
    js_array_push(w->cx, x->reports, report);
}

WEB_OP(ReportingObserver, observe) {
    thin(w->w, &watchers_key, 0, WATCHER->o.self);
    js_array_push(w->cx, kept(w->w, &watchers_key), WATCHER->o.self);
    if (!WATCHER->buffered)
        return JS_UNDEFINED;
    WATCHER->buffered = false;
    JSValue past      = kept(w->w, &past_key);
    for (u32 i = 0, n = (u32)js_length(w->cx, past); i < n; i++)
        hand(w->w, WATCHER, js_get_index(w->cx, past, i));
    return JS_UNDEFINED;
}

WEB_OP(ReportingObserver, disconnect) {
    thin(w->w, &watchers_key, 0, WATCHER->o.self);
    return JS_UNDEFINED;
}

WEB_OP(ReportingObserver, takeRecords) {
    JSValue r        = WATCHER->reports;
    WATCHER->reports = 0;
    return r ? r : js_array(w->cx, NULL, 0);
}

/**
 * Tell the observers of a page that its Content Security Policy refused something, and keep the
 * last 100 reports for those that ask for what has been.
 * @param w (Web*)
 * @param event (JSValue) what the securitypolicyviolation event has, by name
 * @return (void)
 */
void web_report_violation(Web* w, JSValue event) {
    enum { MOST = 100 };

    static const char* const names[][2] = {
        {"documentURL", "documentURI"},       {"referrer", "referrer"},
        {"blockedURL", "blockedURI"},         {"effectiveDirective", "effectiveDirective"},
        {"originalPolicy", "originalPolicy"}, {"sample", "sample"},
        {"disposition", "disposition"},       {"statusCode", "statusCode"}};
    JSContext* cx = w->cx;
    JSValue body = js_object(cx), report = js_object(cx);
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        js_set(cx, body, str_c(names[i][0]), js_get(cx, event, str_c(names[i][1])));
    js_set(cx, report, S("type"), js_string(cx, S("csp-violation")));
    js_set(cx, report, S("url"), js_get(cx, event, S("documentURI")));
    js_set(cx, report, S("body"), body);
    JSValue past = kept(w, &past_key);
    if (js_length(cx, past) >= MOST)
        thin(w, &past_key, 1, 0);
    js_array_push(cx, kept(w, &past_key), report);
    JSValue all = kept(w, &watchers_key);
    for (u32 i = 0, n = (u32)js_length(cx, all); i < n; i++)
        hand(w, web_unwrap(js_get_index(cx, all, i), WI_ReportingObserver), report);
}

/**
 * Task: fire securitypolicyviolation at the global of a worker.
 * @param w (Web*)
 * @param props (JSValue) what the event has, by name
 * @param ud (void*) unused
 * @return (void)
 */
static void breach_fire(Web* w, JSValue props, void* ud) {
    UNUSED(ud);
    web_report_violation(w, props);
    web_dispatch_custom(w, NULL, S("SecurityPolicyViolationEvent"), S("securitypolicyviolation"),
                        (EventInit){.bubbles = true, .composed = true}, props);
    HOLD(props);
}

/**
 * Queue the event for a policy that a worker went against.
 * @param ud (void*) its Web
 * @param b (const CspBreach*)
 * @return (void)
 */
static void breach(void* ud, const CspBreach* b) {
    Web* w              = ud;
    JSContext* cx       = w->cx;
    JSValue o           = js_object(cx);
    const JSValue which = js_string(cx, str_c(b->directive));
    js_set(cx, o, S("documentURI"), js_string(cx, web_url(w)));
    js_set(cx, o, S("referrer"), js_string(cx, S("")));
    js_set(cx, o, S("sample"), js_string(cx, S("")));
    js_set(cx, o, S("blockedURI"), js_string(cx, b->blocked));
    js_set(cx, o, S("violatedDirective"), which);
    js_set(cx, o, S("effectiveDirective"), which);
    js_set(cx, o, S("originalPolicy"), js_string(cx, b->policy));
    js_set(cx, o, S("disposition"), js_string(cx, b->report_only ? S("report") : S("enforce")));
    js_set(cx, o, S("statusCode"), js_number(200));
    web_post_task(w, breach_fire, o, NULL, 0);
}

/**
 * Tell a worker which of its own policies a request that it is about to make goes against, or a
 * string that it is about to turn into code.
 * @param w (Web*)
 * @param dest (Str) as for csp_breaches
 * @param url (Str)
 * @return (void)
 */
void web_worker_breaches(Web* w, Str dest, Str url) {
    csp_breaches(web_worker_rules(w->worker), dest, url, breach, w);
}
