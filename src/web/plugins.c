#include "internal.h"

typedef struct Shelf {
    WebObj o;
    Str name;
    u32 n;
    JSValue v[5];
} Shelf;

typedef struct Kind {
    WebObj o;
    Str type;
    JSValue plugin;
} Kind;

static const Str viewers[] = {S("PDF Viewer"), S("Chrome PDF Viewer"), S("Chromium PDF Viewer"),
                              S("Microsoft Edge PDF Viewer"), S("WebKit built-in PDF")};
static const Str kinds[]   = {S("application/pdf"), S("text/pdf")};

_Static_assert(ARRAY_LEN(viewers) == ARRAY_LEN(((Shelf*)0)->v), "a shelf holds all plugins");

/**
 * Trace hook of the lists.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void shelf_trace(JSTracer* t, void* p) {
    const Shelf* s = p;
    for (u32 i = 0; i < s->n; i++)
        js_trace(t, s->v[i]);
}

/**
 * Trace hook of a MimeType.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void kind_trace(JSTracer* t, void* p) { js_trace(t, ((Kind*)p)->plugin); }

/**
 * WebLegacy.length of the lists.
 * @param w (Web*)
 * @param self (void*)
 * @return (u32)
 */
static u32 shelf_length(Web* w, void* self) { return ((Shelf*)self)->n; }

/**
 * WebLegacy.item of the lists.
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @return (JSValue) JS_EMPTY when out of range
 */
static JSValue shelf_item(Web* w, void* self, u32 i) {
    const Shelf* s = self;
    return i < s->n ? s->v[i] : JS_EMPTY;
}

/**
 * Return the name of an entry: five entries are viewers, two are types.
 * @param s (const Shelf*)
 * @param i (u32)
 * @return (Str)
 */
static Str name_at(const Shelf* s, u32 i) {
    return s->n == ARRAY_LEN(viewers) ? viewers[i] : kinds[i];
}

/**
 * WebLegacy.named of the lists.
 * @param w (Web*)
 * @param self (void*)
 * @param name (Str)
 * @return (JSValue) JS_EMPTY when there is none
 */
static JSValue shelf_named(Web* w, void* self, Str name) {
    const Shelf* s = self;
    for (u32 i = 0; i < s->n; i++)
        if (str_eq(name_at(s, i), name))
            return s->v[i];
    return JS_EMPTY;
}

/**
 * WebLegacy.names of the lists.
 * @param w (Web*)
 * @param self (void*)
 * @param add (WebNameSink)
 * @param ud (void*)
 * @return (void)
 */
static void shelf_names(Web* w, void* self, WebNameSink add, void* ud) {
    const Shelf* s = self;
    for (u32 i = 0; i < s->n; i++)
        add(ud, name_at(s, i));
}

static const WebLegacy shelf = {
    .length = shelf_length, .item = shelf_item, .named = shelf_named, .names = shelf_names};
WEB_CLASS(PluginArray, .legacy = &shelf, .trace = shelf_trace);
WEB_CLASS(MimeTypeArray, .legacy = &shelf, .trace = shelf_trace);
WEB_CLASS(Plugin, .legacy = &shelf, .trace = shelf_trace);
WEB_CLASS(MimeType, .trace = kind_trace);

/**
 * Return the plugins of a navigator with their types, made on the first call. Each object hangs on
 * the one before from the start, as the collector may run whenever another is made.
 * @param w (WCall*) a getter of the navigator
 * @return (Shelf*)
 */
static Shelf* plugins_of(WCall* w) {
    static const char k;
    const WebIfaceId id = web_iface_of(w->this_val);
    const JSValue had   = *web_same(w->w, w->self, id, &k);
    if (had)
        return js_opaque_any(had, NULL);
    Shelf* all                       = web_obj_new(w->w, WI_PluginArray, sizeof *all);
    *web_same(w->w, w->self, id, &k) = all->o.self;
    Shelf* first                     = NULL;
    for (u32 i = 0; i < ARRAY_LEN(viewers); i++) {
        Shelf* p         = web_obj_new(w->w, WI_Plugin, sizeof *p);
        p->name          = viewers[i];
        all->v[all->n++] = p->o.self;
        if (!first)
            first = p;
        for (; p->n < ARRAY_LEN(kinds); p->n++) {
            if (p == first) {
                Kind* m    = web_obj_new(w->w, WI_MimeType, sizeof *m);
                m->type    = kinds[p->n];
                m->plugin  = first->o.self;
                p->v[p->n] = m->o.self;
            } else
                p->v[p->n] = first->v[p->n];
        }
    }
    return all;
}

WEB_GET(NavigatorPlugins, plugins) { return plugins_of(w)->o.self; }

WEB_GET(NavigatorPlugins, mimeTypes) {
    static const char k;
    const WebIfaceId id = web_iface_of(w->this_val);
    const JSValue had   = *web_same(w->w, w->self, id, &k);
    if (had)
        return had;
    const Shelf* first = js_opaque_any(plugins_of(w)->v[0], NULL);
    Shelf* types       = web_obj_new(w->w, WI_MimeTypeArray, sizeof *types);
    for (; types->n < first->n; types->n++)
        types->v[types->n] = first->v[types->n];
    return *web_same(w->w, w->self, id, &k) = types->o.self;
}

WEB_GET(NavigatorPlugins, pdfViewerEnabled) { return JS_TRUE; }

WEB_OP(NavigatorPlugins, javaEnabled) { return JS_FALSE; }

/**
 * Return a value, or null for none.
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue or_null(JSValue v) { return v ? v : JS_NULL; }

WEB_OP(PluginArray, refresh) { return JS_UNDEFINED; }

WEB_GET(PluginArray, length) { return js_int((i32)shelf_length(w->w, w->self)); }

WEB_OP(PluginArray, item) { return or_null(shelf_item(w->w, w->self, w->a[0].u)); }

WEB_OP(PluginArray, namedItem) { return or_null(shelf_named(w->w, w->self, w->a[0].s)); }

WEB_GET(MimeTypeArray, length) { return js_int((i32)shelf_length(w->w, w->self)); }

WEB_OP(MimeTypeArray, item) { return or_null(shelf_item(w->w, w->self, w->a[0].u)); }

WEB_OP(MimeTypeArray, namedItem) { return or_null(shelf_named(w->w, w->self, w->a[0].s)); }

WEB_GET(Plugin, length) { return js_int((i32)shelf_length(w->w, w->self)); }

WEB_OP(Plugin, item) { return or_null(shelf_item(w->w, w->self, w->a[0].u)); }

WEB_OP(Plugin, namedItem) { return or_null(shelf_named(w->w, w->self, w->a[0].s)); }

WEB_GET(Plugin, name) { return web_str(w->w, ((Shelf*)w->self)->name); }

WEB_GET(Plugin, description) { return web_str(w->w, S("Portable Document Format")); }

WEB_GET(Plugin, filename) { return web_str(w->w, S("internal-pdf-viewer")); }

WEB_GET(MimeType, type) { return web_str(w->w, ((Kind*)w->self)->type); }

WEB_GET(MimeType, description) { return web_str(w->w, S("Portable Document Format")); }

WEB_GET(MimeType, suffixes) { return web_str(w->w, S("pdf")); }

WEB_GET(MimeType, enabledPlugin) { return ((Kind*)w->self)->plugin; }
