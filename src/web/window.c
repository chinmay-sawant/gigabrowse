#include "event.h"

/**
 * The engine knows who made about:blank and srcdoc documents and which are sandboxed: guessing from
 * URLs would let a page that navigated itself to about:blank pass for its opener.
 * @param w (Web*)
 * @param out (Buf*)
 * @return (void)
 */
void web_origin(Web* w, Buf* out) {
    if (!w || !web_worker_origin(w, out))
        buf_puts(out, w && w->page ? page_origin(w->page) : S("null"));
}

/**
 * Return where a window keeps the document.domain it was given: a blank or srcdoc frame has the
 * origin of the page around it, and that one's domain with it.
 * @param w (Web*)
 * @return (Str*) NULL without a document
 */
Str* web_domain(Web* w) {
    for (Page* up; w && w->doc && w->page && str_starts(w->doc->url, S("about:"));
         w = page_web(up)) {
        up = page_parent(w->page);
        if (!up || !page_same_origin(w->page, up))
            break;
    }
    return w && w->doc ? &web_doc(w->doc)->domain : NULL;
}

/**
 * Return true if both documents set document.domain to the same value.
 * @param a (Web*)
 * @param b (Web*)
 * @return (bool)
 */
static bool same_domain(Web* a, Web* b) {
    const Str *at = web_domain(a), *bt = web_domain(b);
    if (!at || !bt || page_sandboxed_origin(a->page) || page_sandboxed_origin(b->page))
        return false;
    Str p = *at, q = *bt, x = page_origin(a->page), y = page_origin(b->page);
    ptrdiff_t i = str_find_ch(x, ':'), j = str_find_ch(y, ':');
    return p.p && q.p && str_eq(p, q) && i > 0 && i == j && !memcmp(x.p, y.p, (size_t)i);
}

/**
 * Return true if two realms are same origin-domain; either may be NULL.
 * @param a (Web*)
 * @param b (Web*)
 * @return (bool)
 */
bool web_same_origin(Web* a, Web* b) {
    if (a == b || !a || !b || !a->page || !b->page)
        return a == b;
    const Str *at = web_domain(a), *bt = web_domain(b);
    if ((at && at->p) || (bt && bt->p))
        return same_domain(a, b);
    return page_same_origin(a->page, b->page);
}

/**
 * Report an exception that escaped from a microtask.
 * @param cx (JSContext*)
 * @param err (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void job_error(JSContext* cx, JSValue err, void* ud) {
    Web* w = web_of(cx);
    if (w && !w->dead)
        web_report_exception(w, err);
}

/**
 * Return true if a URL is potentially trustworthy: https, file, about or this machine.
 * @param s (Str)
 * @return (bool)
 */
bool web_url_secure(Str s) {
    if (str_starts(s, S("https:")) || str_starts(s, S("wss:")) || str_starts(s, S("file:")) ||
        str_starts(s, S("about:")) || str_starts(s, S("chrome-extension:")))
        return true;
    Url u;
    if (str_starts(s, S("blob:http")))
        return web_url_secure(str_sub(s, 5, s.n));
    if (!url_parse(s, NULL, &u))
        return false;
    const bool ok = host_is_local(u.host);
    url_free(&u);
    return ok;
}

void web_worker_inbox(Web* w, WorkerThread* th);

/**
 * Point w at the current document of its page, if it has one, and tell whether that is secure.
 * @param w (Web*)
 * @return (void)
 */
static void set_document(Web* w) {
    w->doc    = w->page ? page_document(w->page) : NULL;
    w->secure = w->doc && web_url_secure(w->doc->url);
    for (Page* up = w->page ? page_parent(w->page) : NULL; up; up = page_parent(up))
        if (page_web(up) && page_web(up) != w)
            w->secure &= page_web(up)->secure;
}

/**
 * Create the realm of a page or of a worker thread, one of which is NULL.
 * @param p (Page*)
 * @param jrt (JSRuntime*)
 * @param worker (WorkerThread*)
 * @param home (Web*) the window of the page when this is an isolated world, or NULL
 * @return (Web*)
 */
static Web* make(Page* p, JSRuntime* jrt, WorkerThread* worker, Web* home) {
    WebIfaceId global = !worker                         ? WI_Window
                        : web_worker_is_worklet(worker) ? WI_AudioWorkletGlobalScope
                        : web_worker_service(worker)    ? WI_ServiceWorkerGlobalScope
                        : web_worker_shared(worker)     ? WI_SharedWorkerGlobalScope
                                                        : WI_DedicatedWorkerGlobalScope;
    WebRT* rt         = web_rt(jrt);
    Web* w            = xcalloc(1, sizeof *w);
    w->rt             = rt;
    w->page           = p;
    w->home           = home;
    w->cx             = js_context_new(jrt);
    w->protos         = xcalloc(WI_COUNT, sizeof(JSValue));
    w->ctors          = xcalloc(WI_COUNT, sizeof(JSValue));
    w->t.o.w          = w;
    w->t.o.iface      = global;
    w->t.o.self       = js_global(w->cx);
    set_document(w);
    if (worker)
        web_worker_inbox(w, worker);
    w->time_origin = now_ms();
    w->wall_origin = wall_ms();
    w->status      = js_string(w->cx, S(""));
    if (!rt->webs.n) {
        js_set_job_error_handler(jrt, job_error, NULL);
        web_script_hooks(rt);
        if (!worker) {
            control_hooks.nonce = web_nonce_slot;
            web_install_control_hooks(rt);
        }
    }
    vec_push(&rt->webs, w);
    JSContext* cx = w->cx;
    js_set_context_opaque(cx, w);
    JSValue ap = js_get(cx, js_get(cx, js_global(cx), S("Array")), S("prototype"));
    static const char* const names[] = {"entries", "keys", "values", "forEach"};
    for (int i = 0; i < 4; i++)
        w->array_fns[i] = js_get(cx, ap, str_c(names[i]));
    JSValue it    = js_call(cx, w->array_fns[2], js_array(cx, NULL, 0), 0, NULL);
    w->iter_proto = js_get_proto(cx, js_get_proto(cx, it));
    js_set_global_class(cx, web_class(rt, global), w, JS_UNDEFINED);
    w->resolving++;
    JSValue proto = web_proto(w, global);
    js_set_global_class(cx, web_class(rt, global), w, proto);
    if (!worker)
        web_window_unforgeables(w);
    web_wasm_install(w);
    web_put_mask(w);
    if (p && !home)
        js_set_identity(js_global(cx), page_serial(p));
    w->resolving--;
    if (home)
        return w;
    if (w->doc)
        web_observe_document(w, w->doc);
    if (w->doc)
        web_update_base(w->doc);
    if (p)
        web_session_copy(w);
    return w;
}

/**
 * Create the window realm of a page and attach it to the page's document.
 * @param p (Page*)
 * @param rt (JSRuntime*)
 * @return (Web*)
 */
Web* web_new(Page* p, JSRuntime* rt) { return make(p, rt, NULL, NULL); }

/**
 * Tell whether the page of w has a document now that may have the realm of the one before: the two
 * are alike in what they get of shared memory.
 * @param w (Web*)
 * @return (bool)
 */
bool web_window_fits(Web* w) {
    return w->apart == page_apart(w->page) && w->isolated == page_isolated(w->page);
}

/**
 * The initial about:blank of w's page gave its place to a same-origin document: move w, with
 * everything script put on its window, over to that one.
 * @param w (Web*)
 * @return (void)
 */
void web_window_reuse(Web* w) {
    web_worlds_free(w);
    web_modules_free(w);
    web_layers_free(w);
    web_grants_free(w);
    web_sw_free(w);
    web_perf_restart(w);
    w->current_script = NULL;
    w->fullscreen     = 0;
    w->pads           = 0;
    w->time_origin    = now_ms();
    w->wall_origin    = wall_ms();
    set_document(w);
    web_observe_document(w, w->doc);
    web_update_base(w->doc);
}

/**
 * A document whose realm went on to the next one is about to be freed: wrappers become inert.
 * @param jrt (JSRuntime*)
 * @param d (Document*)
 * @return (void)
 */
void web_document_gone(JSRuntime* jrt, Document* d) {
    NodeX* x = nodex_get(&d->n);
    if (x && x->doc && x->doc->w)
        web_drop_document(web_rt(jrt), d, false);
}

/**
 * Create the global scope of a worker on its own thread.
 * @param rt (JSRuntime*)
 * @param th (WorkerThread*)
 * @return (Web*)
 */
Web* web_new_worker(JSRuntime* rt, WorkerThread* th) { return make(NULL, rt, th, NULL); }

/**
 * Create an isolated world over the document of a window; web_world() enters it there.
 * @param home (Web*)
 * @return (Web*)
 */
Web* web_world_make(Web* home) { return make(home->page, home->rt->rt, NULL, home); }

/**
 * Shut a realm down; the struct lives on until its global object is collected.
 * @param w (Web*)
 * @return (void)
 */
void web_free(Web* w) {
    if (!w || w->dead)
        return;
    WebRT* rt = w->rt;
    web_worlds_free(w);
    if (rt->world == w)
        rt->world = NULL;
    web_storage_flush(w);
    web_messaging_shutdown(w);
    web_modules_free(w);
    web_net_shutdown(w);
    web_av_shutdown(w);
    web_webgl_shutdown(w);
    web_webgpu_shutdown(w);
    web_audio_shutdown(w);
    web_audio_world_over(w);
    web_idb_shutdown(w);
    web_locks_shutdown(w);
    web_grants_free(w);
    web_sw_free(w);
    web_authn_shutdown(w);
    web_workers_stop(w);
    web_relays_stop(w);
    web_socks_stop(w);
    web_inbox_close(w);
    w->dead = true;
    for (size_t i = rt->docs.n; i-- > 0;)
        if (web_doc(rt->docs.p[i])->w == w) {
            Document* d = rt->docs.p[i];
            vec_remove(&rt->docs, i);
            web_drop_document(rt, d, true);
        }
    if (w->doc && !w->home)
        web_drop_document(rt, w->doc, false);
    w->doc = NULL;
    for (size_t i = 0; i < rt->webs.n; i++)
        if (rt->webs.p[i] == w) {
            vec_remove(&rt->webs, i);
            break;
        }
    for (u32 i = w->task_head; i < w->tasks.n; i++)
        w->tasks.p[i].data = JS_UNDEFINED;
    w->keep.n = 0;
    if (w->page && !w->left && !w->home)
        web_window_retire(w);
    w->page = NULL;
    if (!rt->webs.n)
        vec_free(&rt->atom_strs);
    js_context_free(w->cx);
}

/**
 * Return the JavaScript context of the realm.
 * @param w (Web*)
 * @return (JSContext*)
 */
JSContext* web_context(Web* w) { return w->cx; }

/**
 * Mark everything that a realm keeps alive.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
void web_window_trace(JSTracer* t, void* p) {
    Web* w    = p;
    WebRT* rt = w->rt;
    web_same_trace(t, &w->t.o.same);
    web_same_trace(t, &w->fns);
    web_listeners_trace(t, &w->t.ls);
    for (int i = 0; i < WI_COUNT; i++) {
        js_trace(t, w->protos[i]);
        if (w->ctors[i] != w->protos[i])
            js_trace(t, w->ctors[i]);
    }
    for (int i = 0; i < 5; i++)
        js_trace(t, w->array_fns[i]);
    js_trace(t, w->iter_proto);
    js_trace(t, w->event);
    js_trace(t, w->opener);
    js_trace(t, w->status);
    for (size_t i = 0; i < rt->atom_strs.n; i++)
        js_trace(t, rt->atom_strs.p[i]);
    if (w->dead)
        return;
    web_timers_trace(t, w);
    for (size_t i = 0; i < w->keep.n; i++)
        js_trace(t, w->keep.p[i]->self);
    for (size_t i = 0; i < w->rejected.n; i++)
        js_trace(t, w->rejected.p[i]);
    for (size_t i = 0; i < w->reported.n; i++)
        js_trace(t, w->reported.p[i]);
    web_registry_trace(t, w);
    web_modules_trace(t, w);
    web_console_trace(t, w);
    web_perf_trace(t, w);
    web_xwin_trace(t, w);
    web_layers_trace(t, w);
    web_grants_trace(t, w);
    web_sw_trace(t, w);
    js_trace(t, w->fullscreen);
    js_trace(t, w->pads);
    for (size_t i = 0; i < w->worlds.n; i++)
        js_trace(t, js_global(w->worlds.p[i]->cx));
    if (w->doc) {
        web_trace_node(t, &w->doc->n);
        web_trace_pinned(t, w->doc);
    }
    for (size_t i = 0; i < rt->docs.n; i++)
        if (web_doc(rt->docs.p[i])->w == w)
            web_trace_pinned(t, rt->docs.p[i]);
    web_ce_trace_queues(t, rt);
    web_mo_trace_pending(t, rt);
    for (size_t i = 0; i < rt->signal_slots.n; i++)
        web_trace_node(t, rt->signal_slots.p[i]);
}

/**
 * Free a realm whose global object was collected.
 * @param jrt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
void web_window_finalize(JSRuntime* jrt, void* p) {
    Web* w    = p;
    WebRT* rt = web_rt(jrt);
    for (size_t i = 0; i < rt->webs.n; i++)
        if (rt->webs.p[i] == w) {
            vec_remove(&rt->webs, i);
            break;
        }
    web_timers_free(w);
    web_console_free(w);
    web_perf_free(w);
    web_inbox_unref(w->inbox);
    vec_free(&w->workers);
    web_xwin_free(w);
    map_free(&w->muted);
    web_layers_free(w);
    vec_free(&w->keep);
    vec_free(&w->rejected);
    vec_free(&w->reported);
    vec_free(&w->fns);
    vec_free(&w->t.o.same);
    web_listeners_free(&w->t.ls);
    vec_free(&w->worlds);
    free(w->protos);
    if (w->ctors != w->protos)
        free(w->ctors);
    free(w);
}

/**
 * Return true if script may act here: the page and all its frame elements are attached.
 * @param w (Web*)
 * @return (bool)
 */
bool web_active(Web* w) {
    if (w && w->worker)
        return !w->dead;
    if (!w || w->dead || !w->page)
        return false;
    for (Page *p = w->page, *up; (up = page_parent(p)); p = up) {
        Element* e = page_frame_element(p);
        if (!e || !e->n.in_document)
            return false;
    }
    return true;
}

/**
 * Keep an object alive until web_unkeep or the end of the realm; keeping it twice is harmless.
 * @param w (Web*)
 * @param obj (void*)
 * @return (void)
 */
void web_keep(Web* w, void* obj) {
    for (size_t i = 0; i < w->keep.n; i++)
        if (w->keep.p[i] == obj)
            return;
    if (!w->dead)
        vec_push(&w->keep, (WebObj*)obj);
}

/**
 * Let go of an object that web_keep kept.
 * @param w (Web*)
 * @param obj (void*)
 * @return (void)
 */
void web_unkeep(Web* w, void* obj) {
    for (size_t i = 0; i < w->keep.n; i++)
        if (w->keep.p[i] == obj) {
            vec_remove(&w->keep, i);
            return;
        }
}

/**
 * Named properties object: look up a frame or named element; 1 if found.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @param key (JSValue)
 * @param out (JSValue*)
 * @param attrs (int*)
 * @return (int)
 */
static int props_get(JSContext* cx, JSValue obj, void* self, JSValue key, JSValue* out,
                     int* attrs) {
    Web* w = self;
    if (w->dead || w->resolving || js_is_symbol(key))
        return 0;
    char tmp[128], num[16];
    Str s   = js_is_string(key)
                  ? js_str_atomic(cx, key)
                  : str_n(num, (size_t)snprintf(num, sizeof num, "%.0f", js_as_number(key)));
    char* p = s.n <= sizeof tmp ? tmp : xmalloc(s.n);
    if (s.n)
        memcpy(p, s.p, s.n);
    JSValue v = web_name_pending(w, (Str){p, s.n}) ? 0 : web_window_named(w, (Str){p, s.n});
    if (p != tmp)
        free(p);
    if (!v)
        return 0;
    *out   = v;
    *attrs = JS_WRITABLE | JS_CONFIGURABLE;
    return 1;
}

/**
 * Named properties object: refuse every deletion.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @param key (JSValue)
 * @return (int)
 */
static int props_del(JSContext* cx, JSValue obj, void* self, JSValue key) { return 2; }

/**
 * Named properties object: refuse definitions once the global is built.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @param key (JSValue)
 * @param v (const JSValue*)
 * @return (int)
 */
static int props_define(JSContext* cx, JSValue obj, void* self, JSValue key, const JSValue* v) {
    return ((Web*)self)->resolving ? 0 : 2;
}

const JSClassDef web_winprops_class = {.name              = "WindowProperties",
                                       .get_own           = props_get,
                                       .del               = props_del,
                                       .define            = props_define,
                                       .named_after_own   = true,
                                       .immutable_proto   = true,
                                       .index_is_name     = true,
                                       .always_extensible = true};

#define WIN ((Web*)w->self)
WEB_CLASS(Window, .trace = NULL);

WEB_GET(Window, window) { return web_window(WIN); }

WEB_GET(Window, self) { return web_window(WIN); }

WEB_GET(Window, frames) { return web_window(WIN); }

WEB_GET(Window, document) { return web_wrap_node(WIN, WIN->doc ? &WIN->doc->n : NULL); }

WEB_GET(Window, name) { return web_str(w->w, WIN->page ? page_name(WIN->page) : S("")); }

WEB_SET(Window, name) {
    if (WIN->page)
        page_set_name(WIN->page, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(Window, status) { return WIN->status; }

WEB_SET(Window, status) {
    WIN->status = web_str(w->w, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(Window, closed) { return js_bool(WIN->dead || !WIN->page || page_closed(WIN->page)); }

WEB_GET(Window, length) { return js_int(WIN->page ? page_nframes(WIN->page) : 0); }

WEB_GET(Window, parent) {
    Page* p = WIN->page ? page_parent(WIN->page) : NULL;
    return p ? web_window_for(WIN, p) : WIN->dead || !WIN->page ? JS_NULL : web_window(WIN);
}

WEB_GET(Window, top) {
    Page* p = WIN->page ? page_top(WIN->page) : NULL;
    return p ? web_window_for(WIN, p) : WIN->dead || !WIN->page ? JS_NULL : web_window(WIN);
}

WEB_GET(Window, opener) {
    if (WIN->opener)
        return WIN->opener;
    Page* p = WIN->page ? page_opener(WIN->page) : NULL;
    return p ? web_window_for(WIN, p) : JS_NULL;
}

WEB_SET(Window, opener) {
    JSValue v = w->a[0].v;
    if (js_is_null(v))
        WIN->opener = JS_NULL;
    else
        js_define(w->cx, w->this_val, S("opener"), v, JS_WEC);
    return JS_UNDEFINED;
}

WEB_GET(Window, frameElement) {
    Element* e = WIN->page ? page_frame_element(WIN->page) : NULL;
    Web* up    = e ? web_of_node(&e->n) : NULL;
    return up && web_same_origin(WIN, up) ? web_wrap_node(up, &e->n) : JS_NULL;
}

/**
 * Return the window of child frame i, JS_EMPTY if there is none.
 * @param w (Web*)
 * @param i (u32)
 * @return (JSValue)
 */
JSValue web_frame_at(Web* w, u32 i) {
    Page* f = w->page && i < (u32)page_nframes(w->page) ? page_frame(w->page, (int)i) : NULL;
    return f ? web_window_for(w, f) : JS_EMPTY;
}

WEB_OP(Window, close) {
    if (WIN->page && !page_parent(WIN->page))
        page_close(WIN->page);
    return JS_UNDEFINED;
}

WEB_OP(Window, stop) {
    if (WIN->page)
        page_stop(WIN->page);
    return JS_UNDEFINED;
}

WEB_OP(Window, print) {
    if (WIN->page && web_active(WIN))
        page_print(WIN->page);
    return JS_UNDEFINED;
}

WEB_OP(Window, focus) { return JS_UNDEFINED; }

WEB_OP(Window, blur) { return JS_UNDEFINED; }

WEB_OP(Window, captureEvents) { return JS_UNDEFINED; }

WEB_OP(Window, releaseEvents) { return JS_UNDEFINED; }

WEB_GET(Window, originAgentCluster) { return js_bool(!page_domain_relaxes(w->w->page)); }

/**
 * Implement window.open(); null with noopener or if the shell opened nothing.
 * @param w (Web*)
 * @param url (Str)
 * @param target (Str)
 * @param features (Str)
 * @return (JSValue)
 */
JSValue web_window_open(Web* w, Str url, Str target, Str features) {
    if (!w->page || !w->doc)
        return JS_NULL;
    Buf b = {0};
    if (url.n && !web_resolve_url(w->doc, url, &b)) {
        buf_free(&b);
        return web_throw_dom(w->cx, "SyntaxError",
                             "Failed to execute 'open' on 'Window': Unable to open a window with "
                             "invalid URL '" STR_FMT "'.",
                             STR_ARG(url));
    }
    bool created = false;
    Page* p = page_open_window(w->page, b.n ? buf_str(&b) : S(""), target.n ? target : S("_blank"),
                               features, &created);
    buf_free(&b);
    return p && !page_window_features(features).noopener ? web_window_for(w, p) : JS_NULL;
}

WEB_OP(Window, open) { return web_window_open(WIN, w->a[0].s, w->a[1].s, w->a[2].s); }

WEB_OP(Window, alert) {
    if (WIN->page)
        page_dialog(WIN->page, 0, w->overload ? w->a[0].s : S(""), S(""), NULL);
    return JS_UNDEFINED;
}

WEB_OP(Window, confirm) {
    return js_bool(WIN->page && page_dialog(WIN->page, 1, w->a[0].s, S(""), NULL));
}

WEB_OP(Window, prompt) {
    Buf b     = {0};
    JSValue v = WIN->page && page_dialog(WIN->page, 2, w->a[0].s, w->a[1].s, &b)
                    ? web_str(w->w, b.p ? buf_str(&b) : S(""))
                    : JS_NULL;
    buf_free(&b);
    return v;
}

typedef struct Bar {
    WebObj o;
} Bar;

WEB_CLASS(BarProp, .trace = NULL);

/**
 * Create a BarProp for one of the bars of the window.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue bar(WCall* w) {
    Bar* b = web_obj_new(WIN, WI_BarProp, sizeof *b);
    return b->o.self;
}

#define BAR(n)                                                                                     \
    WEB_GET(Window, n) {                                                                           \
        static const char k;                                                                       \
        JSValue v = *web_same(w->w, WIN, WI_Window, &k);                                           \
        if (!v) {                                                                                  \
            v                                   = bar(w);                                          \
            *web_same(w->w, WIN, WI_Window, &k) = v;                                               \
        }                                                                                          \
        return v;                                                                                  \
    }

// clang-format off
BAR(locationbar)
BAR(menubar)
BAR(personalbar)
BAR(scrollbars)
BAR(statusbar)
BAR(toolbar)
// clang-format on

WEB_GET(BarProp, visible) {
    Web* o = w->w;
    return js_bool(o->page && !page_is_popup(o->page));
}

typedef struct Ext {
    WebObj o;
} Ext;

WEB_CLASS(External, .trace = NULL);

WEB_GET(Window, external) {
    Ext* e = web_obj_new(WIN, WI_External, sizeof *e);
    return e->o.self;
}

WEB_OP(External, AddSearchProvider) { return JS_UNDEFINED; }

WEB_OP(External, IsSearchProviderInstalled) { return JS_UNDEFINED; }

WEB_GET(WindowOrWorkerGlobalScope, origin) {
    Buf b = {0};
    web_origin(w->w, &b);
    JSValue v = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return v;
}

WEB_GET(Window, credentialless) { return js_bool(w->w->page && page_bare(w->w->page)); }

WEB_GET(WindowOrWorkerGlobalScope, isSecureContext) { return js_bool(w->w->secure); }

WEB_GET(WindowOrWorkerGlobalScope, crossOriginIsolated) { return js_bool(w->w->isolated); }

WEB_GET(WindowOrWorkerGlobalScope, crossOriginEmbedderPolicy) {
    const Web* me  = w->w;
    const u8 embed = me->worker ? web_worker_rules(me->worker)->embed
                     : me->page ? (u8)page_embeds(me->page)
                                : EMBED_ALL;
    return web_str(w->w, embed == EMBED_AGREED     ? S("require-corp")
                         : embed == EMBED_UNSIGNED ? S("credentialless")
                                                   : S("unsafe-none"));
}

WEB_OP(WindowOrWorkerGlobalScope, reportError) {
    js_throw_error(w->cx, JS_ERROR, "");
    web_report_from(w->w, w->a[0].v, js_take_exception(w->cx));
    return JS_UNDEFINED;
}

static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

WEB_OP(WindowOrWorkerGlobalScope, btoa) {
    Str s  = w->a[0].s;
    Buf in = {0}, out = {0};
    for (const char *p = s.p, *end = s.p + s.n; p < end;) {
        u32 c = utf8_next(&p, end);
        if (c > 255) {
            buf_free(&in);
            return web_fail(
                w, "InvalidCharacterError",
                "The string to be encoded contains characters outside of the Latin1 range.");
        }
        buf_putc(&in, (char)c);
    }
    for (size_t i = 0; i < in.n; i += 3) {
        u32 v     = (u32)(u8)in.p[i] << 16 | (i + 1 < in.n ? (u32)(u8)in.p[i + 1] << 8 : 0) |
                    (i + 2 < in.n ? (u8)in.p[i + 2] : 0);
        char o[4] = {b64[v >> 18], b64[v >> 12 & 63], i + 1 < in.n ? b64[v >> 6 & 63] : '=',
                     i + 2 < in.n ? b64[v & 63] : '='};
        buf_put(&out, o, 4);
    }
    JSValue v = web_str(w->w, out.n ? buf_str(&out) : S(""));
    buf_free(&in);
    buf_free(&out);
    return v;
}

/**
 * Append the forgiving-base64 decoded bytes; false for invalid input.
 * @param s (Str)
 * @param out (Buf*)
 * @return (bool)
 */
bool web_base64_decode(Str s, Buf* out) {
    Buf t = {0};
    for (size_t i = 0; i < s.n; i++)
        if (!ch_ws((u8)s.p[i]))
            buf_putc(&t, s.p[i]);
    if (t.n % 4 == 0 && t.n && t.p[t.n - 1] == '=') {
        t.n--;
        if (t.p[t.n - 1] == '=')
            t.n--;
    }
    bool ok  = t.n % 4 != 1;
    u32 acc  = 0;
    int bits = 0;
    for (size_t i = 0; i < t.n && ok; i++) {
        const char* p = t.p[i] ? strchr(b64, t.p[i]) : NULL;
        if (!p) {
            ok = false;
            break;
        }
        acc = acc << 6 | (u32)(p - b64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            buf_putc(out, (char)(acc >> bits));
        }
    }
    buf_free(&t);
    return ok;
}

WEB_OP(WindowOrWorkerGlobalScope, atob) {
    Buf raw = {0}, out = {0};
    if (!web_base64_decode(w->a[0].s, &raw)) {
        buf_free(&raw);
        return web_fail(w, "InvalidCharacterError",
                        "The string to be decoded is not correctly encoded.");
    }
    latin1_to_utf8((const u8*)raw.p, raw.n, &out);
    JSValue v = web_str(w->w, out.n ? buf_str(&out) : S(""));
    buf_free(&raw);
    buf_free(&out);
    return v;
}

typedef struct Loc {
    WebObj o;
} Loc;

WEB_CLASS(Location, .trace = NULL);

/**
 * Return the Location object of w, always the same one.
 * @param w (Web*)
 * @return (JSValue)
 */
static JSValue location(Web* w) {
    static const char k;
    JSValue v = *web_same(w, w, WI_Window, &k);
    if (!v) {
        Loc* l                         = web_obj_new(w, WI_Location, sizeof *l);
        v                              = l->o.self;
        *web_same(w, w, WI_Window, &k) = v;
    }
    return v;
}

/**
 * Return the Location object of w, always the same one.
 * @param w (Web*)
 * @return (JSValue)
 */
JSValue web_location(Web* w) { return location(w); }

WEB_GET(Window, location) { return location(WIN); }

WEB_GET(Document, location) {
    Web* dw = web_of_node(NODE);
    return dw && dw->doc == DOC && dw->page ? location(dw) : JS_NULL;
}

#define LOCW (((WebObj*)w->self)->w)

/**
 * Parse the URL of the document that this Location belongs to; false without one.
 * @param w (WCall*)
 * @param u (Url*)
 * @return (bool)
 */
static bool loc_url(WCall* w, Url* u) {
    return LOCW->doc && !LOCW->dead && url_parse(LOCW->doc->url, NULL, u);
}

/**
 * Return a part of the URL as the Location getters define it.
 * @param w (WCall*)
 * @param part (int)
 * @return (JSValue)
 */
static JSValue loc_part(WCall* w, int part) {
    Url u;
    if (!loc_url(w, &u))
        return js_string(w->cx, S(""));
    Buf b = {0};
    url_part_text(&u, part, &b);
    JSValue v = web_str(w->w, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    url_free(&u);
    return v;
}

/**
 * Navigate to url, resolved against the document of the caller; throws if it may not.
 * @param w (WCall*)
 * @param url (Str)
 * @param replace (bool)
 * @return (JSValue)
 */
static JSValue loc_go(WCall* w, Str url, bool replace) {
    Buf b          = {0};
    Web* from      = web_caller(w);
    Document* base = from->doc;
    if (!base || !LOCW->page)
        return JS_UNDEFINED;
    if (!web_resolve_url(base, url, &b)) {
        buf_free(&b);
        return web_fail(w, "SyntaxError", "'" STR_FMT "' is not a valid URL.", STR_ARG(url));
    }
    if (!page_may_navigate(LOCW->page, from->page, buf_str(&b))) {
        buf_free(&b);
        return web_fail(w, "SecurityError", "This document may not navigate that window.");
    }
    page_navigate_from(LOCW->page, from->page ? from->page : LOCW->page, buf_str(&b), replace);
    buf_free(&b);
    return JS_UNDEFINED;
}

WEB_GET(Location, href) { return loc_part(w, URL_HREF); }

WEB_SET(Location, href) { return loc_go(w, w->a[0].s, false); }

WEB_GET(Location, origin) { return loc_part(w, -1); }

/**
 * Navigate to the current URL with one part replaced by argument 0.
 * @param w (WCall*)
 * @param part (UrlPart)
 * @return (JSValue)
 */
static JSValue loc_set(WCall* w, UrlPart part) {
    Url u;
    if (!loc_url(w, &u))
        return JS_UNDEFINED;
    Str v = w->a[0].s;
    if (part == URL_PROTOCOL) {
        if (!url_set(&u, part, v)) {
            url_free(&u);
            return web_fail(w, "SyntaxError", "'" STR_FMT "' is an invalid protocol.", STR_ARG(v));
        }
        if (!str_eq(u.scheme, S("http")) && !str_eq(u.scheme, S("https"))) {
            url_free(&u);
            return JS_UNDEFINED;
        }
    } else if (u.opaque_path && part != URL_HASH && part != URL_SEARCH) {
        url_free(&u);
        return JS_UNDEFINED;
    } else if (part == URL_HASH) {
        Str old  = u.fragment;
        Buf was  = {0};
        bool had = u.has_fragment;
        buf_puts(&was, old);
        url_set(&u, part, v.n ? v : S("#"));
        bool same = had == u.has_fragment && str_eq(buf_str(&was), u.fragment);
        buf_free(&was);
        if (same || (!had && !u.fragment.n)) {
            url_free(&u);
            return JS_UNDEFINED;
        }
    } else
        url_set(&u, part, v);
    Page* from = web_caller(w)->page;
    if (LOCW->page && !page_may_navigate(LOCW->page, from, u.href)) {
        url_free(&u);
        return web_fail(w, "SecurityError", "This document may not navigate that window.");
    }
    if (LOCW->page)
        page_navigate_from(LOCW->page, from ? from : LOCW->page, u.href, false);
    url_free(&u);
    return JS_UNDEFINED;
}

#define LOC(n, part)                                                                               \
    WEB_GET(Location, n) { return loc_part(w, part); }                                             \
    WEB_SET(Location, n) { return loc_set(w, part); }

// clang-format off
LOC(protocol, URL_PROTOCOL)
LOC(host, URL_HOST)
LOC(hostname, URL_HOSTNAME)
LOC(port, URL_PORT)
LOC(pathname, URL_PATHNAME)
LOC(search, URL_SEARCH)
LOC(hash, URL_HASH)
// clang-format on

WEB_OP(Location, assign) { return loc_go(w, w->a[0].s, false); }

WEB_OP(Location, replace) { return loc_go(w, w->a[0].s, true); }

WEB_OP(Location, reload) {
    if (LOCW->page)
        page_reload(LOCW->page, false);
    return JS_UNDEFINED;
}

typedef struct Strings {
    WebObj o;
    JSValue arr;
} Strings;

/**
 * Mark the array of a DOMStringList.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void strings_trace(JSTracer* t, void* p) { js_trace(t, ((Strings*)p)->arr); }

/**
 * Return the length of a DOMStringList.
 * @param w (Web*)
 * @param p (void*)
 * @return (u32)
 */
static u32 strings_len(Web* w, void* p) {
    i64 n = js_length(w->cx, ((Strings*)p)->arr);
    return n < 0 ? 0 : (u32)n;
}

/**
 * Return string i of a DOMStringList, JS_EMPTY past the end.
 * @param w (Web*)
 * @param p (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue strings_at(Web* w, void* p, u32 i) {
    return i < strings_len(w, p) ? js_get_index(w->cx, ((Strings*)p)->arr, i) : JS_EMPTY;
}

static const WebLegacy strings_legacy = {.length = strings_len, .item = strings_at};
WEB_CLASS(DOMStringList, .trace = strings_trace, .legacy = &strings_legacy);

/**
 * Create a DOMStringList over an array of strings.
 * @param w (Web*)
 * @param array (JSValue)
 * @return (JSValue)
 */
JSValue web_string_list(Web* w, JSValue array) {
    Strings* s = web_obj_new(w, WI_DOMStringList, sizeof *s);
    s->arr     = array;
    return s->o.self;
}

WEB_GET(DOMStringList, length) { return js_number(strings_len(w->w, w->self)); }

WEB_OP(DOMStringList, item) {
    JSValue v = strings_at(w->w, w->self, w->a[0].u);
    return v ? v : JS_NULL;
}

WEB_OP(DOMStringList, contains) {
    for (u32 i = 0, n = strings_len(w->w, w->self); i < n; i++)
        if (str_eq(js_str_atomic(w->cx, strings_at(w->w, w->self, i)), w->a[0].s))
            return JS_TRUE;
    return JS_FALSE;
}

WEB_GET(Location, ancestorOrigins) {
    static const char k;
    JSValue v = *web_same(w->w, w->self, WI_Location, &k);
    if (v)
        return v;
    JSValue a = js_array(w->cx, NULL, 0);
    for (Page* p = LOCW->page ? page_parent(LOCW->page) : NULL; p; p = page_parent(p)) {
        Buf b = {0};
        web_origin(page_web(p), &b);
        js_array_push(w->cx, a, web_str(w->w, buf_str(&b)));
        buf_free(&b);
    }
    v                                                = web_string_list(LOCW, a);
    return *web_same(w->w, w->self, WI_Location, &k) = v;
}

typedef struct Hist {
    WebObj o;
    bool manual;
} Hist;

WEB_CLASS(History, .trace = NULL);

WEB_GET(Window, history) {
    static const char k;
    JSValue v = *web_same(w->w, WIN, WI_Window, &k);
    if (!v) {
        Hist* h                             = web_obj_new(WIN, WI_History, sizeof *h);
        v                                   = h->o.self;
        *web_same(w->w, WIN, WI_Window, &k) = v;
    }
    return v;
}

#define HIST_PAGE                                                                                  \
    Page* p = ((WebObj*)w->self)->w->page;                                                         \
    if (!p)                                                                                        \
    return web_fail(                                                                               \
        w, "SecurityError",                                                                        \
        "May not use a History object associated with a Document that is not fully active")

WEB_GET(History, length) {
    HIST_PAGE;
    return js_int(page_history_length(p));
}

WEB_GET(History, state) {
    HIST_PAGE;
    return w->w->home ? web_world_view(w->w, page_history_state(p)) : page_history_state(p);
}

WEB_GET(History, scrollRestoration) {
    HIST_PAGE;
    UNUSED(p);
    return web_str(w->w, ((Hist*)w->self)->manual ? S("manual") : S("auto"));
}

WEB_SET(History, scrollRestoration) {
    ((Hist*)w->self)->manual = w->a[0].e == WE_ScrollRestoration_manual;
    return JS_UNDEFINED;
}

/**
 * Return true if script set history.scrollRestoration to "manual".
 * @param w (Web*)
 * @return (bool)
 */
bool web_scroll_restoration_manual(Web* w) {
    JSValue h = js_get(w->cx, web_window(w), S("history"));
    Hist* x   = web_unwrap(h, WI_History);
    return x && x->manual;
}

WEB_OP(History, go) {
    HIST_PAGE;
    if (w->a[0].i)
        page_go(p, w->a[0].i);
    else
        page_reload(p, false);
    return JS_UNDEFINED;
}

WEB_OP(History, back) {
    HIST_PAGE;
    page_go(p, -1);
    return JS_UNDEFINED;
}

WEB_OP(History, forward) {
    HIST_PAGE;
    page_go(p, 1);
    return JS_UNDEFINED;
}

/**
 * Implement pushState() and replaceState(); throws SecurityError for a URL it may not take.
 * @param w (WCall*)
 * @param replace (bool)
 * @return (JSValue)
 */
static JSValue state(WCall* w, bool replace) {
    HIST_PAGE;
    Web* me = ((WebObj*)w->self)->w;
    Buf b   = {0};

    JSValue v = web_value_save(w, w->a[0].v, &b) ? web_value_load(w->w, buf_str(&b)) : JS_EXCEPTION;
    b.n       = 0;
    if (js_is_exception(v)) {
        buf_free(&b);
        return v;
    }
    if (w->a[2].kind != WT_UNDEF && w->a[2].s.n) {
        Url now, to;
        bool ok = web_resolve_url(me->doc, w->a[2].s, &b) && url_parse(buf_str(&b), NULL, &to);
        if (ok) {
            if (url_parse(me->doc->url, NULL, &now)) {
                ok = str_eq(now.scheme, to.scheme) && str_eq(now.username, to.username) &&
                     str_eq(now.password, to.password) && str_eq(now.host, to.host) &&
                     now.port == to.port;
                if (ok && !str_starts(now.scheme, S("http")))
                    ok = str_eq(now.path, to.path) &&
                         (str_eq(now.scheme, S("file")) || str_eq(now.query, to.query));
                url_free(&now);
            } else
                ok = false;
            url_free(&to);
        }
        if (!ok) {
            Buf o = {0};
            web_origin(me, &o);
            buf_putc(&o, 0);
            web_fail(w, "SecurityError",
                     "A history state object with URL '" STR_FMT
                     "' cannot be created in a document with origin '%s' and URL '" STR_FMT "'.",
                     STR_ARG(buf_str(&b)), o.p, STR_ARG(me->doc->url));
            buf_free(&o);
            buf_free(&b);
            return JS_EXCEPTION;
        }
    }
    page_push_state(p, v, b.n ? buf_str(&b) : me->doc->url, replace);
    web_update_base(me->doc);
    buf_free(&b);
    return JS_UNDEFINED;
}

WEB_OP(History, pushState) { return state(w, false); }

WEB_OP(History, replaceState) { return state(w, true); }
