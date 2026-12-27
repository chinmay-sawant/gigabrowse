#include "streams.h"

typedef struct NavEntry {
    WebTarget t;
    Str key, id, url;
} NavEntry;

typedef struct NavPromise {
    JSValue info, committed, finished;
    JSCloned* state;
    Str key;
} NavPromise;

typedef struct Destination {
    WebObj o;
    Str url, key, id;
    i32 at;
    bool same_doc;
    JSCloned* state;
} Destination;

typedef struct NavTransition {
    WebObj o;
    u8 type;
    JSValue from, to, committed, finished;
} NavTransition;

typedef struct NavActivation {
    WebObj o;
    u8 type;
    JSValue from, entry;
} NavActivation;

typedef struct NavController {
    WebObj o;
    JSValue event;
} NavController;

typedef struct Going {
    WebEvent* event;
    WebSignal* signal;
    NavPromise* promise;
    VEC(JSValue) handlers, early;

    enum { EARLY_NONE, EARLY_RUN, EARLY_DONE } stage;

    Navigate later;
    u8 type;
    int waiting;
    bool dispatching, intercepted, committed, keep_focus, keep_scroll, scrolled;
    u32 focus;
} Going;

typedef struct Navigation {
    WebTarget t;
    VEC(NavEntry*) entries;
    JSValue current;
    JSValue transition, activation;
    JSValue event_js, signal_js;
    Going going;
    NavPromise* next;
    VEC(NavPromise*) moves;
    VEC(NavPromise*)
    made;
} Navigation;

/**
 * Free the strings of an entry, and take it off the list.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void entry_finalize(JSRuntime* rt, void* p) {
    NavEntry* e = p;
    UNUSED(rt);
    free((char*)e->key.p);
    free((char*)e->id.p);
    free((char*)e->url.p);
}

/**
 * Mark what window.navigation keeps alive.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void navigation_trace(JSTracer* t, void* p) {
    const Navigation* n = p;
    for (size_t i = 0; i < n->entries.n; i++)
        js_trace(t, n->entries.p[i]->t.o.self);
    js_trace(t, n->current);
    js_trace(t, n->transition);
    js_trace(t, n->activation);
    js_trace(t, n->event_js);
    js_trace(t, n->signal_js);
    for (size_t i = 0; i < n->going.handlers.n; i++)
        js_trace(t, n->going.handlers.p[i]);
    for (size_t i = 0; i < n->going.early.n; i++)
        js_trace(t, n->going.early.p[i]);
    for (size_t i = 0; i < n->made.n; i++) {
        js_trace(t, n->made.p[i]->info);
        js_trace(t, n->made.p[i]->committed);
        js_trace(t, n->made.p[i]->finished);
    }
}

/**
 * Free a promise of this API; NULL is allowed.
 * @param n (Navigation*)
 * @param p (NavPromise*)
 * @return (void)
 */
static void promise_free(Navigation* n, NavPromise* p) {
    if (!p)
        return;
    for (size_t i = n->made.n; i-- > 0;)
        if (n->made.p[i] == p)
            vec_remove(&n->made, i);
    if (p->state)
        js_clone_free(p->state);
    free((char*)p->key.p);
    free(p);
}

/**
 * Free what belongs to the navigation that goes on.
 * @param n (Navigation*) its `going` is empty afterwards
 * @return (void)
 */
static void going_free(Navigation* n) {
    Going* g = &n->going;
    promise_free(n, g->promise);
    vec_free(&g->handlers);
    vec_free(&g->early);
    free((char*)g->later.url.p);
    if (g->later.classic)
        js_clone_free(g->later.classic);
    if (g->later.api)
        js_clone_free(g->later.api);
    *g = (Going){0};
}

/**
 * Mark the event that a controller belongs to.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void controller_trace(JSTracer* t, void* p) { js_trace(t, ((NavController*)p)->event); }

/**
 * Free the lists of window.navigation.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void navigation_finalize(JSRuntime* rt, void* p) {
    Navigation* n = p;
    UNUSED(rt);
    n->going.promise = NULL;
    going_free(n);
    while (n->made.n)
        promise_free(n, vec_last(&n->made));
    vec_free(&n->entries);
    vec_free(&n->moves);
    vec_free(&n->made);
}

/**
 * Free the strings of a destination.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void destination_finalize(JSRuntime* rt, void* p) {
    Destination* d = p;
    UNUSED(rt);
    free((char*)d->url.p);
    free((char*)d->key.p);
    free((char*)d->id.p);
    if (d->state)
        js_clone_free(d->state);
}

/**
 * Mark what a transition keeps alive.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void transition_trace(JSTracer* t, void* p) {
    const NavTransition* x = p;
    js_trace(t, x->from);
    js_trace(t, x->to);
    js_trace(t, x->committed);
    js_trace(t, x->finished);
}

/**
 * Mark what an activation keeps alive.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void activation_trace(JSTracer* t, void* p) {
    js_trace(t, ((NavActivation*)p)->from);
    js_trace(t, ((NavActivation*)p)->entry);
}

WEB_CLASS(Navigation, .trace = navigation_trace, .finalize = navigation_finalize);
WEB_CLASS(NavigationHistoryEntry, .finalize = entry_finalize);
WEB_CLASS(NavigationDestination, .finalize = destination_finalize);
WEB_CLASS(NavigationPrecommitController, .trace = controller_trace);
WEB_CLASS(NavigationTransition, .trace = transition_trace);
WEB_CLASS(NavigationActivation, .trace = activation_trace);
#define WIN ((Web*)w->self)
#define NAVIGATION ((Navigation*)w->self)
#define ENTRY ((NavEntry*)w->self)
#define DEST ((Destination*)w->self)

/**
 * Return the navigation object of a window, making it when there is none yet.
 * @param w (Web*)
 * @return (Navigation*) lives as long as the window
 */
static Navigation* navigation_of(Web* w) {
    static const char k;
    if (!w->navigation) {
        Navigation* n                  = web_obj_new(w, WI_Navigation, sizeof *n);
        n->current                     = JS_NULL;
        *web_same(w, w, WI_Window, &k) = n->t.o.self;
        w->navigation                  = n;
    }
    return w->navigation;
}

WEB_GET(Window, navigation) { return navigation_of(WIN)->t.o.self; }

/**
 * Return the page whose history a realm may see, or NULL.
 * @param w (Web*)
 * @return (Page*)
 */
static Page* page_of(Web* w) { return web_active(w) && !w->resting ? w->page : NULL; }

/**
 * Copy s into a NUL-terminated string that the caller frees.
 * @param s (Str)
 * @return (Str)
 */
static Str keep(Str s) { return s.p ? (Str){str_dupz(s), s.n} : s; }

/**
 * Make the object of an entry.
 * @param w (Web*)
 * @param key (Str)
 * @param id (Str)
 * @param url (Str)
 * @return (NavEntry*)
 */
static NavEntry* entry_new(Web* w, Str key, Str id, Str url) {
    NavEntry* e = web_obj_new(w, WI_NavigationHistoryEntry, sizeof *e);
    e->key      = keep(key);
    e->id       = keep(id);
    e->url      = keep(url);
    return e;
}

/**
 * Return the object of a place of the history, the same one each time.
 * @param n (Navigation*)
 * @param at (const PagePlace*)
 * @return (JSValue)
 */
static JSValue entry_js(Navigation* n, const PagePlace* at) {
    for (size_t i = 0; i < n->entries.n; i++)
        if (str_eq(n->entries.p[i]->id, at->id))
            return n->entries.p[i]->t.o.self;
    NavEntry* e = entry_new(n->t.o.w, at->key, at->id, at->url);
    vec_push(&n->entries, e);
    return e->t.o.self;
}

/**
 * Return the object of the current place, or null.
 * @param n (Navigation*)
 * @return (JSValue)
 */
static JSValue current_js(Navigation* n) {
    Page* p = page_of(n->t.o.w);
    int now;
    PagePlace at;
    return p && page_places(p, &now) && page_place(p, now, &at) ? entry_js(n, &at) : JS_NULL;
}

/**
 * Find the place of an entry in the history.
 * @param e (const NavEntry*)
 * @param at (PagePlace*)
 * @return (bool) false when it is gone
 */
static bool find(const NavEntry* e, PagePlace* at) {
    Page* p = page_of(e->t.o.w);
    int now;
    for (int i = p ? page_places(p, &now) : 0; i-- > 0;)
        if (page_place(p, i, at) && str_eq(at->id, e->id))
            return true;
    return false;
}

/**
 * Read a state that was cloned; undefined without one.
 * @param w (Web*)
 * @param c (JSCloned*) may be NULL
 * @return (JSValue)
 */
static JSValue read_state(Web* w, JSCloned* c) { return c ? web_state_read(w, c) : JS_UNDEFINED; }

WEB_GET(NavigationHistoryEntry, url) {
    PagePlace at;
    if (!page_of(ENTRY->t.o.w))
        return web_str(w->w, S(""));
    return web_nstr(w->w, find(ENTRY, &at) ? at.url : ENTRY->url);
}

WEB_GET(NavigationHistoryEntry, key) {
    return web_str(w->w, page_of(ENTRY->t.o.w) ? ENTRY->key : S(""));
}

WEB_GET(NavigationHistoryEntry, id) {
    return web_str(w->w, page_of(ENTRY->t.o.w) ? ENTRY->id : S(""));
}

WEB_GET(NavigationHistoryEntry, index) {
    PagePlace at;
    return js_int(find(ENTRY, &at) ? at.at : -1);
}

WEB_GET(NavigationHistoryEntry, sameDocument) {
    PagePlace at;
    return js_bool(find(ENTRY, &at) && at.same_doc);
}

WEB_OP(NavigationHistoryEntry, getState) {
    PagePlace at;
    return find(ENTRY, &at) ? read_state(w->w, at.state) : JS_UNDEFINED;
}

WEB_OP(Navigation, entries) {
    Page* p     = page_of(NAVIGATION->t.o.w);
    JSValue out = js_array(w->cx, NULL, 0);
    int now, n = p ? page_places(p, &now) : 0;
    PagePlace at;
    for (int i = 0; i < n; i++)
        if (page_place(p, i, &at))
            js_array_push(w->cx, out, entry_js(NAVIGATION, &at));
    return out;
}

WEB_GET(Navigation, currentEntry) { return current_js(NAVIGATION); }

/**
 * Tell whether a page may go some places back or forth without leaving its origin.
 * @param n (const Navigation*)
 * @param by (int)
 * @return (bool)
 */
static bool can_go(const Navigation* n, int by) {
    Page* p = page_of(n->t.o.w);
    int now, all = p ? page_places(p, &now) : 0;
    return all && now + by >= 0 && now + by < all;
}

WEB_GET(Navigation, canGoBack) { return js_bool(can_go(NAVIGATION, -1)); }

WEB_GET(Navigation, canGoForward) { return js_bool(can_go(NAVIGATION, 1)); }

WEB_GET(Navigation, transition) {
    return NAVIGATION->transition ? NAVIGATION->transition : JS_NULL;
}

/**
 * Return the name of a NAVIGATE_* type.
 * @param w (Web*)
 * @param type (int)
 * @return (JSValue)
 */
static JSValue type_js(Web* w, int type) {
    static const char* const names[] = {"push", "replace", "traverse", "reload"};
    return web_str(w, str_c(names[type]));
}

/**
 * Tell script that another entry is current, and those that are gone that they are.
 * @param n (Navigation*)
 * @param type (int) NAVIGATE_*, or -1 when only its state is another
 * @param from (JSValue)
 * @return (void)
 */
static void tell_current(Navigation* n, int type, JSValue from) {
    Web* w = n->t.o.w;
    if (js_is_object(from)) {
        WebEvent* e = web_event_new(w, WI_NavigationCurrentEntryChangeEvent,
                                    S("currententrychange"), (EventInit){0});
        web_event_set(e, "navigationType", type < 0 ? JS_NULL : type_js(w, type));
        web_event_set(e, "from", from);
        web_dispatch(w, n->t.o.self, e);
    }
    for (size_t i = 0; i < n->entries.n && page_of(w);) {
        PagePlace at;
        if (find(n->entries.p[i], &at)) {
            i++;
            continue;
        }
        const JSValue gone = n->entries.p[i]->t.o.self;
        vec_remove(&n->entries, i);
        web_fire(w, gone, S("dispose"), (EventInit){0});
    }
}

/**
 * Mark a promise as handled and settle it.
 * @param w (Web*)
 * @param p (JSValue)
 * @param ok (bool)
 * @param v (JSValue)
 * @return (void)
 */
static void settle(Web* w, JSValue p, bool ok, JSValue v) {
    if (ok)
        js_resolve(w->cx, p, v);
    else
        js_reject(w->cx, p, v);
}

/**
 * Forget the navigation that went on.
 * @param n (Navigation*)
 * @return (void)
 */
static void going_over(Navigation* n) {
    going_free(n);
    n->event_js  = 0;
    n->signal_js = 0;
}

/**
 * Settle navigation.transition.finished, and forget the transition unless there is another one.
 * @param n (Navigation*)
 * @param tr (JSValue) the transition, or 0
 * @param ok (bool)
 * @param v (JSValue)
 * @return (void)
 */
static void transition_over(Navigation* n, JSValue tr, bool ok, JSValue v) {
    if (!tr)
        return;
    const NavTransition* t = web_unwrap(tr, WI_NavigationTransition);
    if (!ok)
        settle(n->t.o.w, t->committed, false, v);
    settle(n->t.o.w, t->finished, ok, v);
    if (n->transition == tr)
        n->transition = 0;
}

/**
 * Settle what waits for the entry of a navigation to be the current one.
 * @param n (Navigation*)
 * @return (void)
 */
static void settle_committed(Navigation* n) {
    Web* w              = n->t.o.w;
    const NavPromise* p = n->going.promise;
    if (p)
        js_resolve(w->cx, p->committed, n->current);
    if (n->transition)
        js_resolve(
            w->cx,
            ((const NavTransition*)web_unwrap(n->transition, WI_NavigationTransition))->committed,
            JS_UNDEFINED);
}

/**
 * End the navigation that goes on, as it failed.
 * @param n (Navigation*)
 * @param why (JSValue)
 * @return (void)
 */
static void fail(Navigation* n, JSValue why) {
    Web* w = n->t.o.w;
    if (!n->going.event)
        return;
    if (n->going.committed)
        settle_committed(n);
    Going g          = n->going;
    const JSValue tr = n->transition;
    if (g.dispatching)
        g.event->canceled = true;
    n->going.promise = NULL;
    going_over(n);
    web_signal_abort(g.signal, why);
    web_dispatch(w, n->t.o.self, web_error_event(w, S("navigateerror"), why));
    if (g.promise) {
        settle(w, g.promise->committed, false, why);
        settle(w, g.promise->finished, false, why);
        promise_free(n, g.promise);
    }
    transition_over(n, tr, false, why);
}

/**
 * Return the exception for a navigation that came to nothing.
 * @param w (Web*)
 * @return (JSValue)
 */
static JSValue aborted(Web* w) {
    return web_dom_exception(w, S("AbortError"), S("Navigation was aborted"));
}

/**
 * Scroll as the listeners of a navigation that is over have left it to the browser.
 * @param n (Navigation*)
 * @return (void)
 */
static void do_scroll(Navigation* n) {
    n->going.scrolled = true;
    if (page_of(n->t.o.w))
        page_navigate_scroll(n->t.o.w->page, n->going.type == NAVIGATE_TRAVERSE);
}

/**
 * Give the focus back to the page, as after a new one has come, unless the listeners of the
 * navigation have moved it or said that they would.
 * @param n (Navigation*)
 * @return (void)
 */
static void reset_focus(Navigation* n) {
    Page* p = page_of(n->t.o.w);
    if (!p || !n->going.intercepted || n->going.keep_focus || page_focus_moves(p) != n->going.focus)
        return;
    page_set_focus(p, NULL, false);
    page_autofocus(p, NULL);
}

/**
 * One of the things that a navigation waited for is done, and when it was the last, so is it.
 * @param w (Web*)
 * @param event (JSValue) its navigate event
 * @param unused (JSValue)
 * @return (JSValue)
 */
static JSValue one_done(Web* w, JSValue event, JSValue unused) {
    Navigation* n = w->navigation;
    UNUSED(unused);
    if (!n || n->event_js != event || w->dead || --n->going.waiting > 0)
        return JS_UNDEFINED;
    reset_focus(n);
    if (n->event_js != event)
        return JS_UNDEFINED;
    if (n->going.intercepted && !n->going.keep_scroll && !n->going.scrolled)
        do_scroll(n);
    NavPromise* p    = n->going.promise;
    const JSValue tr = n->transition;
    n->going.promise = NULL;
    going_over(n);
    web_fire(w, n->t.o.self, S("navigatesuccess"), (EventInit){0});
    if (p) {
        js_resolve(w->cx, p->finished, n->current);
        promise_free(n, p);
    }
    transition_over(n, tr, true, JS_UNDEFINED);
    return JS_UNDEFINED;
}

/**
 * Something that a navigation waited for has failed.
 * @param w (Web*)
 * @param event (JSValue) its navigate event
 * @param why (JSValue)
 * @return (JSValue)
 */
static JSValue one_failed(Web* w, JSValue event, JSValue why) {
    Navigation* n = w->navigation;
    if (!n || n->event_js != event || w->dead)
        return JS_UNDEFINED;
    reset_focus(n);
    if (n->event_js == event)
        fail(n, why);
    return JS_UNDEFINED;
}

/**
 * Call a handler of a navigation.
 * @param w (Web*)
 * @param f (JSValue)
 * @param arg (JSValue) 0: none
 * @return (JSValue) a promise that counts as handled
 */
static JSValue call_handler(Web* w, JSValue f, JSValue arg) {
    JSValue r = js_call(w->cx, f, JS_UNDEFINED, arg ? 1 : 0, &arg);
    r         = js_is_exception(r) ? web_rejected(w, js_take_exception(w->cx))
                                   : js_promise_resolve(w->cx, r);
    if (js_is_exception(r))
        r = web_rejected(w, js_take_exception(w->cx));
    web_handled(w, r);
    return r;
}

/**
 * Call the handlers of a navigation, and go on when all their promises are settled.
 * @param n (Navigation*)
 * @return (void)
 */
static void run_handlers(Navigation* n) {
    Web* w              = n->t.o.w;
    const JSValue event = n->event_js, all = js_array(w->cx, NULL, 0);
    const u32 count = (u32)n->going.handlers.n;
    for (size_t i = 0; i < n->going.handlers.n; i++) {
        const JSValue r = call_handler(w, n->going.handlers.p[i], 0);
        if (n->event_js != event)
            return;
        js_array_push(w->cx, all, r);
    }
    if (n->going.type == NAVIGATE_TRAVERSE)
        settle_committed(n);
    if (!count)
        js_array_push(w->cx, all, js_promise_resolve(w->cx, JS_UNDEFINED));
    n->going.waiting = (int)MAX(count, 1);
    for (u32 i = 0; i < MAX(count, 1); i++)
        web_react(w, js_get_index(w->cx, all, i), one_done, one_failed, event);
}

/**
 * Call the handlers of a traversal, whose entry is current now.
 * @param w (Web*)
 * @param event (JSValue) its navigate event
 * @param unused (JSValue)
 * @return (JSValue)
 */
static JSValue traversed(Web* w, JSValue event, JSValue unused) {
    Navigation* n = w->navigation;
    UNUSED(unused);
    if (n->event_js != event || w->dead)
        return JS_UNDEFINED;
    run_handlers(n);
    return JS_UNDEFINED;
}

/**
 * The same document has another entry: tell script, and those who wait for it. After a traversal
 * that comes behind popstate, unless it was held up.
 * @param w (Web*)
 * @param type (int) NAVIGATE_*
 * @return (void)
 */
void web_navigated(Web* w, int type) {
    Navigation* n = w->navigation;
    if (!n)
        return;
    const JSValue from = n->current, event = n->event_js;
    n->current         = current_js(n);
    n->going.committed = true;
    if (type != NAVIGATE_TRAVERSE)
        settle_committed(n);
    tell_current(n, type, js_is_object(from) ? from : n->current);
    if (type != NAVIGATE_TRAVERSE || !event || n->event_js != event)
        return;
    if (n->going.stage == EARLY_NONE) {
        web_microtask(w, traversed, event, JS_UNDEFINED);
        return;
    }
    web_enter(w);
    run_handlers(n);
    web_leave(w);
}

/**
 * Take the promise that belongs to a navigation that begins.
 * @param n (Navigation*)
 * @param i (const Navigate*)
 * @param key (Str) of the place it goes to, for a traversal
 * @return (NavPromise*) or NULL
 */
static NavPromise* promise_for(Navigation* n, const Navigate* i, Str key) {
    if (i->type != NAVIGATE_TRAVERSE) {
        NavPromise* p = n->next;
        n->next       = NULL;
        return p;
    }
    for (size_t k = 0; k < n->moves.n; k++)
        if (str_eq(n->moves.p[k]->key, key)) {
            NavPromise* p = n->moves.p[k];
            vec_remove(&n->moves, k);
            return p;
        }
    return NULL;
}

/**
 * Make the destination that a navigate event tells about.
 * @param w (Web*)
 * @param i (const Navigate*)
 * @param p (NavPromise*) or NULL
 * @return (Destination*)
 */
static Destination* destination_new(Web* w, const Navigate* i, NavPromise* p) {
    Destination* d = web_obj_new(w, WI_NavigationDestination, sizeof *d);
    int now;
    PagePlace at;
    JSCloned* from = NULL;
    d->url         = keep(i->url);
    d->at          = -1;
    d->same_doc    = i->same_doc;
    if (i->type == NAVIGATE_TRAVERSE && page_place(w->page, i->place, &at)) {
        d->key = keep(at.key);
        d->id  = keep(at.id);
        d->at  = at.at;
        from   = at.state;
    } else if (p && p->state)
        from = p->state;
    else if ((i->type == NAVIGATE_RELOAD || (i->same_doc && !i->is_state && !p)) &&
             page_places(w->page, &now) && page_place(w->page, now, &at))
        from = at.state;
    const JSValue v = read_state(w, from);
    if (js_is_exception(v))
        js_take_exception(w->cx);
    else if (from)
        d->state = web_state_write(w, v);
    return d;
}

/**
 * Make the navigate event of a navigation.
 * @param n (Navigation*)
 * @param i (Navigate*)
 * @return (WebEvent*)
 */
static WebEvent* event_new(Navigation* n, Navigate* i) {
    Web* w         = n->t.o.w;
    NavPromise* p  = n->going.promise;
    Destination* d = destination_new(w, i, p);
    WebEvent* e =
        web_event_new(w, WI_NavigateEvent, S("navigate"), (EventInit){.cancelable = i->can_cancel});
    if (d->state && !p && i->same_doc && !i->is_state && i->type != NAVIGATE_TRAVERSE) {
        const JSValue v = read_state(w, d->state);
        i->api          = js_is_exception(v) ? NULL : web_state_write(w, v);
        if (js_has_exception(w->cx))
            js_take_exception(w->cx);
    }
    n->event_js     = e->o.self;
    n->going.event  = e;
    n->going.signal = web_signal_new(w);
    n->signal_js    = ((WebObj*)n->going.signal)->self;
    web_event_set(e, "navigationType", type_js(w, i->type));
    web_event_set(e, "destination", d->o.self);
    web_event_set(e, "canIntercept", js_bool(i->can_intercept));
    web_event_set(e, "userInitiated", js_bool(i->user || (i->from && i->from->navigate_user)));
    web_event_set(e, "hashChange", js_bool(i->hash));
    web_event_set(e, "signal", n->signal_js);
    web_event_set(e, "formData",
                  i->from && i->from->navigate_form ? i->from->navigate_form : JS_NULL);
    web_event_set(e, "downloadRequest", web_nstr(w, i->download));
    web_event_set(e, "info", p ? p->info : JS_UNDEFINED);
    web_event_set(e, "sourceElement",
                  i->source                         ? web_outermost(w, i->source)
                  : i->from && i->from->navigate_by ? i->from->navigate_by
                                                    : JS_NULL);
    return e;
}

/**
 * Make navigation.transition for a navigation that script sees to.
 * @param n (Navigation*)
 * @param type (int)
 * @return (void)
 */
static void begin_transition(Navigation* n, int type) {
    Web* w           = n->t.o.w;
    NavTransition* t = web_obj_new(w, WI_NavigationTransition, sizeof *t);
    t->type          = (u8)type;
    t->from          = current_js(n);
    t->to            = web_event_get(n->going.event, "destination");
    t->committed     = js_promise_new(w->cx);
    t->finished      = js_promise_new(w->cx);
    web_handled(w, t->committed);
    web_handled(w, t->finished);
    n->transition = t->o.self;
}

/**
 * Nothing comes of a navigation that somebody was promised.
 * @param w (Web*)
 * @param p (NavPromise*) NULL is allowed; freed
 * @return (void)
 */
static void abandon(Web* w, NavPromise* p) {
    if (!p)
        return;
    const JSValue why = aborted(w);
    settle(w, p->committed, false, why);
    settle(w, p->finished, false, why);
    promise_free(w->navigation, p);
}

/**
 * Nothing comes of the ways back and forth that are still to be gone.
 * @param n (Navigation*)
 * @return (void)
 */
static void give_up_moves(Navigation* n) {
    while (n->moves.n) {
        NavPromise* p = vec_last(&n->moves);
        n->moves.n--;
        abandon(n->t.o.w, p);
    }
}

/**
 * End the navigation that goes on, as somebody stopped the page.
 * @param w (Web*)
 * @return (void)
 */
void web_navigation_stop(Web* w) {
    if (w->dead || !w->navigation || !w->navigation->going.event)
        return;
    web_enter(w);
    fail(w->navigation, aborted(w));
    web_leave(w);
}

/**
 * The window is gone: nothing comes of what it was promised. No script runs now, as the document
 * around it is being changed.
 * @param w (Web*)
 * @return (void)
 */
void web_navigation_gone(Web* w) {
    Navigation* n = w->navigation;
    if (w->dead || !n)
        return;
    NavPromise *p = n->going.promise, *next = n->next;
    const JSValue tr = n->transition;
    n->going.promise = n->next = NULL;
    going_over(n);
    transition_over(n, tr, false, aborted(w));
    abandon(w, p);
    abandon(w, next);
    give_up_moves(n);
}

/**
 * Nothing comes of a traversal: the user or the page wants to stay.
 * @param w (Web*)
 * @return (void)
 */
void web_traversal_over(Web* w) {
    Navigation* n = w->navigation;
    if (w->dead || !n)
        return;
    web_enter(w);
    if (n->going.type == NAVIGATE_TRAVERSE && !n->going.committed && n->going.stage != EARLY_RUN)
        fail(n, aborted(w));
    give_up_moves(n);
    web_leave(w);
}

/**
 * Put the state that navigate() or reload() was given where it belongs.
 * @param w (Web*)
 * @param i (Navigate*)
 * @param p (NavPromise*) or NULL
 * @return (void)
 */
static void take_state(Web* w, Navigate* i, NavPromise* p) {
    if (!p || !p->state || i->type == NAVIGATE_TRAVERSE)
        return;
    if (i->api)
        js_clone_free(i->api);
    i->api = NULL;
    if (i->type == NAVIGATE_RELOAD)
        page_place_state(w->page, p->state);
    else
        i->api = p->state;
    p->state = NULL;
}

/**
 * Commit a navigation that script sees to; a traversal is committed by the history.
 * @param n (Navigation*)
 * @param i (Navigate*)
 * @return (void)
 */
static void commit(Navigation* n, Navigate* i) {
    Web* w = n->t.o.w;
    take_state(w, i, n->going.promise);
    if (i->type == NAVIGATE_PUSH || i->type == NAVIGATE_REPLACE)
        page_navigate_commit(w->page, i->url, i->type == NAVIGATE_REPLACE, i);
    else if (i->type == NAVIGATE_RELOAD)
        web_navigated(w, NAVIGATE_RELOAD);
}

/**
 * Commit a navigation whose early handlers are done, and call the others.
 * @param n (Navigation*)
 * @return (void)
 */
static void commit_later(Navigation* n) {
    Web* w              = n->t.o.w;
    const JSValue event = n->event_js;
    PagePlace at;
    if (!page_of(w))
        return;
    n->going.stage = EARLY_DONE;
    if (n->going.type != NAVIGATE_TRAVERSE) {
        Navigate i     = n->going.later;
        n->going.later = (Navigate){0};
        commit(n, &i);
        free((char*)i.url.p);
        if (i.classic)
            js_clone_free(i.classic);
        if (i.api)
            js_clone_free(i.api);
        if (n->event_js == event && !w->dead)
            run_handlers(n);
        return;
    }
    const Destination* d =
        web_unwrap(web_event_get(n->going.event, "destination"), WI_NavigationDestination);
    int now, to = page_places(w->page, &now);
    while (--to >= 0 && !(page_place(w->page, to, &at) && str_eq(at.key, d->key)))
        ;
    if (to < 0 || !page_go_place(w->page, to))
        fail(n, aborted(w));
}

/**
 * One of the early handlers is done, and when it was the last, the navigation goes on.
 * @param w (Web*)
 * @param event (JSValue) its navigate event
 * @param unused (JSValue)
 * @return (JSValue)
 */
static JSValue early_done(Web* w, JSValue event, JSValue unused) {
    Navigation* n = w->navigation;
    UNUSED(unused);
    if (n && n->event_js == event && !w->dead && --n->going.waiting <= 0)
        commit_later(n);
    return JS_UNDEFINED;
}

/**
 * Call the handlers that run before the address changes.
 * @param n (Navigation*)
 * @param i (Navigate*) its states and what is needed of it are kept
 * @return (void)
 */
static void run_early(Navigation* n, Navigate* i) {
    Web* w              = n->t.o.w;
    const JSValue event = n->event_js, all = js_array(w->cx, NULL, 0);
    n->going.stage = EARLY_RUN;
    n->going.later =
        (Navigate){.type = i->type, .url = keep(i->url), .classic = i->classic, .api = i->api};
    i->classic = i->api = NULL;
    for (size_t k = 0; k < n->going.early.n; k++) {
        NavController* c = web_obj_new(w, WI_NavigationPrecommitController, sizeof *c);
        c->event         = event;
        js_array_push(w->cx, all, call_handler(w, n->going.early.p[k], c->o.self));
        if (n->event_js != event)
            return;
    }
    const u32 count  = (u32)n->going.early.n;
    n->going.waiting = (int)count;
    for (u32 k = 0; k < count; k++)
        web_react(w, js_get_index(w->cx, all, k), early_done, one_failed, event);
}

/**
 * Tell whether a traversal is the one whose early handlers are done.
 * @param n (const Navigation*)
 * @param i (const Navigate*)
 * @param key (Str) of the place it goes to
 * @return (bool)
 */
static bool goes_on(const Navigation* n, const Navigate* i, Str key) {
    if (i->type != NAVIGATE_TRAVERSE || n->going.type != NAVIGATE_TRAVERSE ||
        n->going.stage != EARLY_DONE || n->going.committed)
        return false;
    const Destination* d =
        web_unwrap(web_event_get(n->going.event, "destination"), WI_NavigationDestination);
    return i->same_doc && str_eq(d->key, key);
}

/**
 * Do what the listeners of a navigate event have left to do.
 * @param n (Navigation*)
 * @param i (Navigate*)
 * @return (bool) true: the browser goes there
 */
static bool go_on(Navigation* n, Navigate* i) {
    Web* w              = n->t.o.w;
    const JSValue event = n->event_js;
    const bool taken = n->going.intercepted, back = i->type == NAVIGATE_TRAVERSE;
    if (taken) {
        begin_transition(n, i->type);
        n->going.focus = page_focus_moves(w->page);
        i->scrolls     = true;
        if (n->going.early.n) {
            run_early(n, i);
            return false;
        }
        commit(n, i);
    } else
        take_state(w, i, n->going.promise);
    if (n->event_js == event && (taken || i->same_doc) && !back)
        run_handlers(n);
    return !taken || back;
}

/**
 * Fire a navigate event, and see to the navigation when a listener took it over.
 * @param w (Web*)
 * @param i (Navigate*)
 * @return (bool) false: it does not go, or is seen to
 */
bool web_navigate(Web* w, Navigate* i) {
    Navigation* n = w->navigation;
    PagePlace at  = {0};
    if (!n || w->dead)
        return true;
    if (i->type == NAVIGATE_TRAVERSE)
        page_place(w->page, i->place, &at);
    if (goes_on(n, i, at.key)) {
        i->scrolls = true;
        return true;
    }
    NavPromise* p = promise_for(n, i, at.key);
    for (int k = 0; n->going.event && k < 8; k++)
        fail(n, aborted(w));
    if (n->going.event || w->dead) {
        abandon(w, p);
        return false;
    }
    if (!js_is_object(n->current))
        n->current = current_js(n);
    n->going             = (Going){.promise = p, .type = i->type};
    WebEvent* e          = event_new(n, i);
    const JSValue event  = n->event_js;
    n->going.dispatching = true;
    web_enter(w);
    const bool go = web_dispatch(w, n->t.o.self, e);
    if (n->event_js != event || w->dead) {
        web_leave(w);
        return false;
    }
    n->going.dispatching = false;
    if (!go) {
        fail(n, aborted(w));
        web_leave(w);
        return false;
    }
    const bool goes = go_on(n, i);
    web_leave(w);
    return goes;
}

WEB_EXPOSE(NavigateEvent, NavigationCurrentEntryChangeEvent, PageSwapEvent, PageRevealEvent)

/**
 * Return the navigation that a navigate event is about, while it is dispatched, or throw.
 * @param w (WCall*)
 * @return (Navigation*) NULL: threw
 */
static Navigation* going_of(WCall* w) {
    WebEvent* e   = w->self;
    Navigation* n = e->o.w->navigation;
    if (!e->trusted || !n || web_event_get(e, "canIntercept") != JS_TRUE) {
        web_fail(w, "SecurityError", "This navigation cannot be intercepted.");
        return NULL;
    }
    if (n->going.event != e || e->canceled) {
        web_fail(w, "InvalidStateError", "The navigation is over.");
        return NULL;
    }
    return n;
}

WEB_OP(NavigateEvent, intercept) {
    const WVal* d = w->a[0].dict;
    Navigation* n = going_of(w);
    if (!n)
        return JS_EXCEPTION;
    if (!n->going.dispatching)
        return web_fail(w, "InvalidStateError", "The event is not being dispatched.");
    if (d[WD_NavigationInterceptOptions_precommitHandler].kind == WT_CALLBACK) {
        if (!n->going.event->cancelable)
            return web_fail(w, "InvalidStateError", "This navigation cannot be held up.");
        vec_push(&n->going.early, d[WD_NavigationInterceptOptions_precommitHandler].v);
    }
    n->going.intercepted = true;
    if (d[WD_NavigationInterceptOptions_handler].kind == WT_CALLBACK)
        vec_push(&n->going.handlers, d[WD_NavigationInterceptOptions_handler].v);
    if (d[WD_NavigationInterceptOptions_focusReset].has)
        n->going.keep_focus =
            d[WD_NavigationInterceptOptions_focusReset].e == WE_NavigationFocusReset_manual;
    if (d[WD_NavigationInterceptOptions_scroll].has)
        n->going.keep_scroll =
            d[WD_NavigationInterceptOptions_scroll].e == WE_NavigationScrollBehavior_manual;
    return JS_UNDEFINED;
}

WEB_OP(NavigateEvent, scroll) {
    Navigation* n = going_of(w);
    if (!n)
        return JS_EXCEPTION;
    if (!n->going.intercepted || !n->going.committed || n->going.scrolled)
        return web_fail(w, "InvalidStateError", "It is not the time to scroll.");
    do_scroll(n);
    return JS_UNDEFINED;
}

/**
 * Clone the state option of navigate() or reload().
 * @param w (Web*)
 * @param v (const WVal*)
 * @param out (JSCloned**) NULL without one
 * @return (JSValue) the exception, or 0
 */
static JSValue clone_state(Web* w, const WVal* v, JSCloned** out) {
    *out = NULL;
    if (!v->has || v->v == JS_UNDEFINED)
        return 0;
    *out = web_state_write(w, v->v);
    return *out ? 0 : js_take_exception(w->cx);
}

/**
 * Return the navigation whose early handlers run, for the controller of one of them, or throw.
 * @param w (WCall*)
 * @return (Navigation*) NULL: threw
 */
static Navigation* held_up(WCall* w) {
    const NavController* c = w->self;
    Navigation* n          = c->o.w->navigation;
    if (n && n->event_js == c->event && n->going.stage == EARLY_RUN && page_of(c->o.w))
        return n;
    web_fail(w, "InvalidStateError", "The navigation is over or has been committed.");
    return NULL;
}

WEB_OP(NavigationPrecommitController, addHandler) {
    Navigation* n = held_up(w);
    if (!n)
        return JS_EXCEPTION;
    vec_push(&n->going.handlers, w->a[0].v);
    return JS_UNDEFINED;
}

/**
 * Let a navigation that is held up go somewhere else.
 * @param n (Navigation*)
 * @param url (Str)
 * @param state (JSCloned*) what getState() returns there; NULL: as before
 * @return (void)
 */
static void redirect(Navigation* n, Str url, JSCloned* state) {
    Web* w      = n->t.o.w;
    Navigate* i = &n->going.later;
    Destination* d =
        web_unwrap(web_event_get(n->going.event, "destination"), WI_NavigationDestination);
    free((char*)i->url.p);
    free((char*)d->url.p);
    i->url = keep(url);
    d->url = keep(url);
    if (!state)
        return;
    const JSValue v = read_state(w, state);
    if (d->state)
        js_clone_free(d->state);
    d->state = web_state_write(w, v);
    if (n->going.promise->state)
        js_clone_free(n->going.promise->state);
    n->going.promise->state = state;
}

WEB_OP(NavigationPrecommitController, redirect) {
    Navigation* n = held_up(w);
    const WVal* d = w->a[1].dict;
    Buf url       = {0};
    if (!n)
        return JS_EXCEPTION;
    Web* x = n->t.o.w;
    if (n->going.type != NAVIGATE_PUSH && n->going.type != NAVIGATE_REPLACE)
        return web_fail(w, "InvalidStateError", "This navigation has a place to go to.");
    const char* wrong = !web_resolve_url(x->doc, w->a[0].s, &url)   ? "SyntaxError"
                        : !page_may_rewrite(x->page, buf_str(&url)) ? "SecurityError"
                                                                    : NULL;
    JSCloned* state   = NULL;
    const JSValue bad = wrong ? 0 : clone_state(x, &d[WD_NavigationNavigateOptions_state], &state);
    if (!wrong && !bad && held_up(w)) {
        const int how = d[WD_NavigationNavigateOptions_history].e;
        if (how != WE_NavigationHistoryBehavior_auto)
            n->going.type = n->going.later.type =
                how == WE_NavigationHistoryBehavior_push ? NAVIGATE_PUSH : NAVIGATE_REPLACE;
        const bool keeps = n->going.promise;
        redirect(n, buf_str(&url), keeps ? state : NULL);
        state = keeps ? NULL : state;
        if (d[WD_NavigationNavigateOptions_info].has)
            web_event_set(n->going.event, "info", d[WD_NavigationNavigateOptions_info].v);
    }
    if (state)
        js_clone_free(state);
    buf_free(&url);
    return wrong                     ? web_fail(w, wrong, "The document cannot have this URL.")
           : bad                     ? js_throw(x->cx, bad)
           : js_has_exception(x->cx) ? JS_EXCEPTION
                                     : JS_UNDEFINED;
}

WEB_GET(NavigationDestination, url) { return web_str(w->w, DEST->url); }

WEB_GET(NavigationDestination, key) { return web_str(w->w, DEST->key.n ? DEST->key : S("")); }

WEB_GET(NavigationDestination, id) { return web_str(w->w, DEST->id.n ? DEST->id : S("")); }

WEB_GET(NavigationDestination, index) { return js_int(DEST->at); }

WEB_GET(NavigationDestination, sameDocument) { return js_bool(DEST->same_doc); }

WEB_OP(NavigationDestination, getState) { return read_state(w->w, DEST->state); }

#define TRANSITION ((NavTransition*)w->self)

WEB_GET(NavigationTransition, navigationType) { return type_js(w->w, TRANSITION->type); }

WEB_GET(NavigationTransition, from) { return TRANSITION->from; }

WEB_GET(NavigationTransition, to) { return TRANSITION->to; }

WEB_GET(NavigationTransition, committed) { return TRANSITION->committed; }

WEB_GET(NavigationTransition, finished) { return TRANSITION->finished; }

WEB_GET(NavigationActivation, navigationType) {
    return type_js(w->w, ((NavActivation*)w->self)->type);
}

WEB_GET(NavigationActivation, from) { return ((NavActivation*)w->self)->from; }

WEB_GET(NavigationActivation, entry) { return ((NavActivation*)w->self)->entry; }

WEB_GET(Navigation, activation) {
    Navigation* n = NAVIGATION;
    Page* p       = page_of(n->t.o.w);
    if (n->activation)
        return n->activation;
    if (!p || js_is_null(current_js(n)))
        return JS_NULL;
    PagePlace from;
    NavActivation* a = web_obj_new(n->t.o.w, WI_NavigationActivation, sizeof *a);
    n->activation    = a->o.self;
    a->type          = (u8)page_came(p, &from);
    a->entry         = current_js(n);
    a->from          = from.id.n ? entry_js(n, &from) : JS_NULL;
    return n->activation;
}

/**
 * Tell a document that is about to go what comes after it.
 * @param w (Web*)
 * @param s (const PageSwap*)
 * @return (JSValue) a NavigationActivation, or null when it may not know
 */
JSValue web_swap_activation(Web* w, const PageSwap* s) {
    Navigation* n      = navigation_of(w);
    const JSValue from = current_js(n);
    if (!s->same_origin || js_is_null(from))
        return JS_NULL;
    NavActivation* a = web_obj_new(w, WI_NavigationActivation, sizeof *a);
    a->type          = s->type;
    a->from          = from;
    a->entry         = JS_NULL;
    a->entry         = s->type == NAVIGATE_TRAVERSE
                           ? entry_js(n, &(PagePlace){.url = s->url, .key = s->key, .id = s->id})
                           : entry_new(w, s->key, s->id, s->url)->t.o.self;
    return a->o.self;
}

/**
 * Tell whether a document is there and not on its way out: only then it can go somewhere.
 * @param w (Web*)
 * @return (bool)
 */
static bool may_leave(Web* w) {
    const Page* p = page_of(w);
    return p && !page_unloads(p);
}

/**
 * Return a NavigationResult of two promises.
 * @param w (Web*)
 * @param committed (JSValue)
 * @param finished (JSValue)
 * @return (JSValue)
 */
static JSValue result(Web* w, JSValue committed, JSValue finished) {
    JSValue o = js_object(w->cx);
    js_set(w->cx, o, S("committed"), committed);
    js_set(w->cx, o, S("finished"), finished);
    return o;
}

/**
 * Return a NavigationResult for what cannot be done.
 * @param w (Web*)
 * @param why (JSValue)
 * @return (JSValue)
 */
static JSValue refused(Web* w, JSValue why) {
    return result(w, web_rejected(w, why), web_rejected(w, why));
}

/**
 * The same with a DOMException.
 * @param w (Web*)
 * @param name (const char*)
 * @param text (const char*)
 * @return (JSValue)
 */
static JSValue refused_dom(Web* w, const char* name, const char* text) {
    return refused(w, web_dom_exception(w, str_c(name), str_c(text)));
}

/**
 * Make the promises of a navigation that is to begin.
 * @param n (Navigation*)
 * @param info (JSValue)
 * @param state (JSCloned*) owned by it from now on; may be NULL
 * @return (NavPromise*)
 */
static NavPromise* promise_new(Navigation* n, JSValue info, JSCloned* state) {
    Web* w        = n->t.o.w;
    NavPromise* p = xcalloc(1, sizeof *p);
    vec_push(&n->made, p);
    p->info      = info;
    p->state     = state;
    p->committed = js_promise_new(w->cx);
    p->finished  = js_promise_new(w->cx);
    web_handled(w, p->finished);
    return p;
}

/**
 * Begin what the promises are for, and return them. When no event has taken them by then, nothing
 * comes of it.
 * @param n (Navigation*)
 * @param p (NavPromise*)
 * @param url (Str) where to; {NULL,0}: reload
 * @param how (int) WE_NavigationHistoryBehavior_*
 * @return (JSValue)
 */
static JSValue begin(Navigation* n, NavPromise* p, Str url, int how) {
    Web* w          = n->t.o.w;
    const JSValue r = result(w, p->committed, p->finished);
    int now;
    const bool told = page_places(w->page, &now) > 0;
    promise_free(n, n->next);
    n->next = p;
    if (url.p)
        page_navigate_api(w->page, url, how == WE_NavigationHistoryBehavior_replace,
                          how == WE_NavigationHistoryBehavior_push);
    else
        page_reload(w->page, false);
    if (n->next == p) {
        n->next = NULL;
        if (told)
            abandon(w, p);
        else
            promise_free(n, p);
    }
    return r;
}

WEB_OP(Navigation, navigate) {
    Navigation* n = NAVIGATION;
    Web* x        = n->t.o.w;
    const WVal* d = w->a[1].dict;
    const int how = d[WD_NavigationNavigateOptions_history].e;
    Page* p       = page_of(x);
    int now;
    Buf url = {0};
    JSCloned* state;
    if (!web_resolve_url(x->doc, w->a[0].s, &url)) {
        buf_free(&url);
        return refused_dom(x, "SyntaxError", "The URL is not valid.");
    }
    const char* why = str_starts(buf_str(&url), S("javascript:"))
                          ? "A script is not a place to go to."
                      : how == WE_NavigationHistoryBehavior_push && p && !page_places(p, &now)
                          ? "The initial document can only be replaced."
                          : NULL;
    if (why) {
        buf_free(&url);
        return refused_dom(x, "NotSupportedError", why);
    }
    const JSValue bad = clone_state(x, &d[WD_NavigationNavigateOptions_state], &state);
    if (bad || !may_leave(x)) {
        buf_free(&url);
        if (state)
            js_clone_free(state);
        return bad ? refused(x, bad)
                   : refused_dom(x, "InvalidStateError", "The document is not active.");
    }
    const JSValue r =
        begin(n, promise_new(n, d[WD_NavigationNavigateOptions_info].v, state), buf_str(&url), how);
    buf_free(&url);
    return r;
}

WEB_OP(Navigation, reload) {
    Navigation* n = NAVIGATION;
    Web* x        = n->t.o.w;
    const WVal* d = w->a[0].dict;
    JSCloned* state;
    const JSValue bad = clone_state(x, &d[WD_NavigationReloadOptions_state], &state);
    if (bad)
        return refused(x, bad);
    if (!may_leave(x)) {
        if (state)
            js_clone_free(state);
        return refused_dom(x, "InvalidStateError", "The document is not active.");
    }
    return begin(n, promise_new(n, d[WD_NavigationReloadOptions_info].v, state), (Str){0}, 0);
}

/**
 * Go to the place with a key.
 * @param n (Navigation*)
 * @param key (Str)
 * @param info (JSValue)
 * @return (JSValue) a NavigationResult
 */
static JSValue go_to(Navigation* n, Str key, JSValue info) {
    Web* w  = n->t.o.w;
    Page* p = page_of(w);
    int now, all = p ? page_places(p, &now) : 0, to = 0;
    PagePlace at = {0};
    if (!may_leave(w))
        return refused_dom(w, "InvalidStateError", "The document is not active.");
    while (to < all && !(page_place(p, to, &at) && str_eq(at.key, key)))
        to++;
    if (to >= all)
        return refused_dom(w, "InvalidStateError", "There is no entry with this key.");
    if (to == now)
        return result(w, js_promise_resolve(w->cx, current_js(n)),
                      js_promise_resolve(w->cx, current_js(n)));
    for (size_t i = 0; i < n->moves.n; i++)
        if (str_eq(n->moves.p[i]->key, key))
            return result(w, n->moves.p[i]->committed, n->moves.p[i]->finished);
    NavPromise* m   = promise_new(n, info, NULL);
    m->key          = keep(key);
    const JSValue r = result(w, m->committed, m->finished);
    vec_push(&n->moves, m);
    page_go_place(p, to);
    return r;
}

WEB_OP(Navigation, traverseTo) {
    return go_to(NAVIGATION, w->a[0].s, w->a[1].dict[WD_NavigationOptions_info].v);
}

/**
 * Go one place back or forth.
 * @param w (WCall*)
 * @param by (int)
 * @return (JSValue)
 */
static JSValue go_by(WCall* w, int by) {
    Navigation* n = NAVIGATION;
    Page* p       = page_of(n->t.o.w);
    int now;
    PagePlace at;
    if (!can_go(n, by) || !page_places(p, &now) || !page_place(p, now + by, &at))
        return refused_dom(n->t.o.w, "InvalidStateError", "There is no such entry.");
    return go_to(n, at.key, w->a[0].dict[WD_NavigationOptions_info].v);
}

WEB_OP(Navigation, back) { return go_by(w, -1); }

WEB_OP(Navigation, forward) { return go_by(w, 1); }

WEB_OP(Navigation, updateCurrentEntry) {
    Navigation* n    = NAVIGATION;
    Web* x           = n->t.o.w;
    const JSValue at = current_js(n);
    if (js_is_null(at))
        return web_fail(w, "InvalidStateError", "There is no current entry.");
    JSCloned* c = web_state_write(x, w->a[0].dict[WD_NavigationUpdateCurrentEntryOptions_state].v);
    if (!c)
        return JS_EXCEPTION;
    page_place_state(x->page, c);
    tell_current(n, -1, at);
    return JS_UNDEFINED;
}
