#include "range.h"

typedef struct Highlight {
    WebObj o;
    JSValue set;
    VEC(WebRange*) ranges;
    i32 priority;
    i32 type;
} Highlight;

typedef struct Registered {
    Str name;
    Highlight* highlight;
} Registered;

typedef struct WebHighlights {
    WebObj o;
    JSValue map;
    VEC(Registered) list;
} WebHighlights;

#define HIGHLIGHT ((Highlight*)w->self)

/**
 * Mark the Set of a Highlight and the ranges that are painted.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void highlight_trace(JSTracer* t, void* p) {
    Highlight* h = p;
    js_trace(t, h->set);
    for (size_t i = 0; i < h->ranges.n; i++)
        js_trace(t, h->ranges.p[i]->o.self);
}

/**
 * Free the range list of a dead Highlight.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void highlight_finalize(JSRuntime* rt, void* p) { vec_free(&((Highlight*)p)->ranges); }

/**
 * Return the slot of the Set of a Highlight.
 * @param p (void*)
 * @return (JSValue*)
 */
static JSValue* highlight_set(void* p) { return &((Highlight*)p)->set; }

/**
 * Ask for a frame in which the lists are read anew.
 * @param w (Web*)
 * @param self (void*)
 * @return (void)
 */
static void changed(Web* w, void* self) { web_highlights_changed(w); }

WEB_CLASS(Highlight, .trace = highlight_trace, .finalize = highlight_finalize,
          .backing = highlight_set, .backing_changed = changed);

/**
 * Empty the list of a registry.
 * @param r (WebHighlights*)
 * @return (void)
 */
static void registry_clear(WebHighlights* r) {
    for (size_t i = 0; i < r->list.n; i++)
        free((char*)r->list.p[i].name.p);
    r->list.n = 0;
}

/**
 * Mark the Map of a registry and the highlights that are painted.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void registry_trace(JSTracer* t, void* p) {
    WebHighlights* r = p;
    js_trace(t, r->map);
    for (size_t i = 0; i < r->list.n; i++)
        js_trace(t, r->list.p[i].highlight->o.self);
}

/**
 * Free the list of a dead registry.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void registry_finalize(JSRuntime* rt, void* p) {
    registry_clear(p);
    vec_free(&((WebHighlights*)p)->list);
}

/**
 * Return the slot of the Map of a registry.
 * @param p (void*)
 * @return (JSValue*)
 */
static JSValue* registry_map(void* p) { return &((WebHighlights*)p)->map; }

WEB_CLASS(HighlightRegistry, .trace = registry_trace, .finalize = registry_finalize,
          .backing = registry_map, .backing_changed = changed);

WEB_CTOR(Highlight) {
    JSValue set  = js_map_new(w->cx, true);
    Highlight* h = web_obj_new(w->w, WI_Highlight, sizeof *h);
    h->set       = set;
    h->type      = WE_HighlightType_highlight;
    JSValue add  = js_get(w->cx, set, S("add"));
    for (int i = 0; i < w->argc; i++)
        if (js_is_exception(js_call(w->cx, add, set, 1, &w->a[i].v)))
            return JS_EXCEPTION;
    return h->o.self;
}

WEB_GET(Highlight, priority) { return js_int(HIGHLIGHT->priority); }

WEB_SET(Highlight, priority) {
    HIGHLIGHT->priority = w->a[0].i;
    web_highlights_changed(w->w);
    return JS_UNDEFINED;
}

WEB_GET(Highlight, type) {
    static const char* const names[] = {[WE_HighlightType_highlight]      = "highlight",
                                        [WE_HighlightType_spelling_error] = "spelling-error",
                                        [WE_HighlightType_grammar_error]  = "grammar-error"};
    return web_str(w->w, str_c(names[HIGHLIGHT->type]));
}

WEB_SET(Highlight, type) {
    HIGHLIGHT->type = w->a[0].e;
    return JS_UNDEFINED;
}

static const char registry_key;

WEB_GET(CSS, highlights) {
    WebHighlights* r = w->w->highlights;
    if (r)
        return r->o.self;
    JSValue map = js_map_new(w->cx, false);
    r           = web_obj_new(w->w, WI_HighlightRegistry, sizeof *r);
    r->map      = map;
    *web_same(w->w, w->w, WI_Window, &registry_key) = r->o.self;
    w->w->highlights                                = r;
    return r->o.self;
}

/**
 * Remember that a highlight changed, or a range that may be part of one.
 * @param w (Web*)
 * @return (void)
 */
void web_highlights_changed(Web* w) {
    if (w->highlights_stale || !w->page || !w->highlights)
        return;
    w->highlights_stale = true;
    page_mark_dirty(w->page);
}

/**
 * js_iterate callback: collect a range of a Highlight.
 * @param cx (JSContext*)
 * @param item (JSValue)
 * @param ud (void*)
 * @return (bool)
 */
static bool add_range(JSContext* cx, JSValue item, void* ud) {
    WebRange* r = web_unwrap(item, WI_AbstractRange);
    if (r)
        vec_push(&((Highlight*)ud)->ranges, r);
    return true;
}

/**
 * js_iterate callback: put a [name, highlight] pair into the list, behind its equals in priority.
 * @param cx (JSContext*)
 * @param item (JSValue)
 * @param ud (void*)
 * @return (bool)
 */
static bool add_registered(JSContext* cx, JSValue item, void* ud) {
    WebHighlights* r = ud;
    JSValue name     = js_get_v(cx, item, js_int(0));
    Highlight* h     = web_unwrap(js_get_v(cx, item, js_int(1)), WI_Highlight);
    if (h && js_is_string(name)) {
        Str s     = js_str_atomic(cx, name);
        size_t at = r->list.n;
        while (at && r->list.p[at - 1].highlight->priority > h->priority)
            at--;
        vec_insert(&r->list, at, ((Registered){{str_dupz(s), s.n}, h}));
    }
    return true;
}

/**
 * Bring what is painted up to date with the collections; runs script if a page replaced their
 * iterators.
 * @param w (Web*)
 * @return (void)
 */
void web_highlights_sync(Web* w) {
    WebHighlights* r = w->highlights;
    if (!w->highlights_stale || !r)
        return;
    w->highlights_stale = false;
    registry_clear(r);
    bool ok = js_iterate(w->cx, r->map, add_registered, r);
    for (size_t i = 0; ok && i < r->list.n; i++) {
        Highlight* h = r->list.p[i].highlight;
        h->ranges.n  = 0;
        ok           = js_iterate(w->cx, h->set, add_range, h);
    }
    if (js_has_exception(w->cx))
        js_take_exception(w->cx);
}

/**
 * Report the ranges of all registered highlights, what is painted on top last. Runs no script.
 * @param w (Web*)
 * @param add (WebHighlightFn)
 * @param ud (void*)
 * @return (void)
 */
void web_highlights_each(Web* w, WebHighlightFn add, void* ud) {
    WebHighlights* r = w->dead ? NULL : w->highlights;
    for (size_t i = 0; r && i < r->list.n; i++) {
        const Highlight* h = r->list.p[i].highlight;
        for (size_t k = 0; k < h->ranges.n; k++) {
            const WebRange* g = h->ranges.p[k];
            if (g->s.n && g->e.n && g->s.n->doc == w->doc && g->s.n->in_document &&
                g->e.n->in_document && g->s.off <= web_node_length(g->s.n) &&
                g->e.off <= web_node_length(g->e.n) && web_bound_cmp(g->s, g->e) < 0)
                add(ud, r->list.p[i].name, g->s.n, g->s.off, g->e.n, g->e.off);
        }
    }
}
