#include "event.h"

typedef struct XWin {
    Page* page;
    Web* from;
    bool location;
    u32 serial;
} XWin;

typedef struct XEnt {
    Page* page;
    JSValue win, loc;
    u32 serial;
} XEnt;

/**
 * Return the realm that is now in the page, or NULL; p is only compared, it may be freed.
 * @param rt (WebRT*)
 * @param p (Page*)
 * @return (Web*)
 */
static Web* live(WebRT* rt, Page* p) {
    for (size_t i = rt->webs.n; i-- > 0;)
        if (rt->webs.p[i]->page == p && !rt->webs.p[i]->dead && !rt->webs.p[i]->home &&
            !rt->webs.p[i]->resting)
            return page_is_away(p) ? NULL : rt->webs.p[i];
    return NULL;
}

/**
 * Return the realm now behind a stand-in, NULL if its page is gone.
 * @param rt (WebRT*)
 * @param x (const XWin*)
 * @return (Web*)
 */
static Web* live_x(WebRT* rt, const XWin* x) {
    Web* t = live(rt, x->page);
    return t && page_serial(t->page) == x->serial ? t : NULL;
}

/**
 * Return the page behind a stand-in, also when its document is in another process.
 * @param w (Web*) that looks
 * @param x (const XWin*)
 * @return (Page*) NULL: it is gone
 */
static Page* page_x(Web* w, const XWin* x) {
    const Web* t = live_x(w->rt, x);
    if (t)
        return t->page;
    Page* p = w->page ? browser_page(page_browser(w->page), x->serial) : NULL;
    return p && page_is_away(p) ? p : NULL;
}

/**
 * Return the page whose window v stands for when it is of another origin or gone, else NULL.
 * @param rt (WebRT*)
 * @param v (JSValue)
 * @return (Page*)
 */
Page* web_xwin_page(WebRT* rt, JSValue v) {
    const XWin* x = js_opaque(v, rt->xwin_class);
    const Web* t  = x ? live_x(rt, x) : NULL;
    return t ? t->page : NULL;
}

/**
 * Create a cross-origin stand-in for the window or location of a page.
 * @param from (Web*)
 * @param p (Page*)
 * @param loc (bool)
 * @return (JSValue)
 */
static JSValue stand_in(Web* from, Page* p, bool loc) {
    XWin* x   = xcalloc(1, sizeof *x);
    *x        = (XWin){p, from, loc, page_serial(p)};
    JSValue v = js_object_class(from->cx, from->rt->xwin_class, x, JS_NULL);
    if (!loc)
        js_set_identity(v, page_serial(p));
    return v;
}

/**
 * Return the stand-in that from sees for the window or location of p, always the same one.
 * @param from (Web*)
 * @param p (Page*)
 * @param loc (bool)
 * @return (JSValue)
 */
static JSValue xwin_for(Web* from, Page* p, bool loc) {
    for (size_t i = 0; i < from->xwins.n; i++)
        if (from->xwins.p[i].page == p && from->xwins.p[i].serial == page_serial(p)) {
            if (loc && !from->xwins.p[i].loc) {
                JSValue v            = stand_in(from, p, true);
                from->xwins.p[i].loc = v;
            }
            return loc ? from->xwins.p[i].loc : from->xwins.p[i].win;
        }
    JSValue v = stand_in(from, p, false);
    vec_push(&from->xwins, (XEnt){p, v, 0, page_serial(p)});
    return loc ? xwin_for(from, p, true) : v;
}

/**
 * Return the window of p as from sees it: the real one if same-origin, else a stand-in.
 * @param from (Web*)
 * @param p (Page*)
 * @return (JSValue)
 */
JSValue web_window_for(Web* from, Page* p) {
    if (!p)
        return JS_NULL;
    if (page_is_away(p))
        return xwin_for(from, p, false);
    if (from->page)
        page_web(p);
    Web* t = live(from->rt, p);
    if (t && web_same_origin(from, t))
        return web_window(from->home ? web_world(t, from->world_key, from->world_eval) : t);
    return xwin_for(from, p, false);
}

/**
 * Mark the stand-ins that a realm made.
 * @param t (JSTracer*)
 * @param w (Web*)
 * @return (void)
 */
void web_xwin_trace(JSTracer* t, Web* w) {
    for (size_t i = 0; i < w->xwins.n; i++) {
        js_trace(t, w->xwins.p[i].win);
        js_trace(t, w->xwins.p[i].loc);
    }
}

/**
 * Free the list of stand-ins.
 * @param w (Web*)
 * @return (void)
 */
void web_xwin_free(Web* w) { vec_free(&w->xwins); }

/**
 * Throw the SecurityError for a cross-origin access.
 * @param from (Web*)
 * @return (JSValue)
 */
static JSValue denied(Web* from) {
    Buf o = {0};
    web_origin(from, &o);
    buf_putc(&o, 0);
    web_throw_dom(from->cx, "SecurityError",
                  "Blocked a frame with origin \"%s\" from accessing a cross-origin frame.", o.p);
    buf_free(&o);
    return JS_EXCEPTION;
}

/**
 * Return the data of a stand-in or of the window of a dead realm, else NULL.
 * @param w (Web*)
 * @param v (JSValue)
 * @return (XWin*)
 */
static XWin* opaque(Web* w, JSValue v) {
    XWin* x = js_opaque(v, w->rt->xwin_class);
    return x || !w->rt->retired_class ? x : js_opaque(v, w->rt->retired_class);
}

enum {
    X_CLOSE,
    X_FOCUS,
    X_BLUR,
    X_POST,
    X_SELF,
    X_LOCATION,
    X_CLOSED,
    X_LENGTH,
    X_TOP,
    X_OPENER,
    X_PARENT,
    X_HREF,
    X_REPLACE
};

enum { M_CALL, M_GET, M_SET };

typedef struct XProp {
    const char* name;
    u8 op, length;
    bool loc, method, get, set;
} XProp;

static const XProp props[] = {
    {"window", X_SELF, .get = true},
    {"self", X_SELF, .get = true},
    {"location", X_LOCATION, .get = true, .set = true},
    {"close", X_CLOSE, .method = true},
    {"closed", X_CLOSED, .get = true},
    {"focus", X_FOCUS, .method = true},
    {"blur", X_BLUR, .method = true},
    {"frames", X_SELF, .get = true},
    {"length", X_LENGTH, .get = true},
    {"top", X_TOP, .get = true},
    {"opener", X_OPENER, .get = true},
    {"parent", X_PARENT, .get = true},
    {"postMessage", X_POST, 1, .method = true},
    {"href", X_HREF, .loc = true, .set = true},
    {"replace", X_REPLACE, 1, .loc = true, .method = true},
};

/**
 * Return the cross-origin property of a window or location with this name, or NULL.
 * @param s (Str)
 * @param loc (bool)
 * @return (const XProp*)
 */
static const XProp* prop_named(Str s, bool loc) {
    for (size_t i = 0; i < ARRAY_LEN(props); i++)
        if (props[i].loc == loc && str_eq(s, str_c(props[i].name)))
            return &props[i];
    return NULL;
}

/**
 * Navigate t to url, resolved in w; throws if the URL is invalid or it may not.
 * @param w (Web*)
 * @param t (Page*) or NULL
 * @param url (JSValue)
 * @param replace (bool)
 * @return (JSValue)
 */
static JSValue go(Web* w, Page* t, JSValue url, bool replace) {
    Arena a   = {0};
    Buf b     = {0};
    Str s     = js_to_str(w->cx, url, &a);
    JSValue r = JS_UNDEFINED;
    if (!s.p)
        r = JS_EXCEPTION;
    else if (w->doc && web_resolve_url(w->doc, s, &b)) {
        if (t && !page_may_navigate(t, w->page, buf_str(&b)))
            r = web_throw_dom(w->cx, "SecurityError",
                              "This document may not navigate that window.");
        else if (t)
            page_navigate_from(t, w->page, buf_str(&b), replace);
    } else
        r = web_throw_dom(w->cx, "SyntaxError", "'" STR_FMT "' is not a valid URL.", STR_ARG(s));
    buf_free(&b);
    arena_free(&a);
    return r;
}

/**
 * Run a cross-origin operation on what the stand-in stands for; magic is operation * 4 + M_*.
 * @param w (Web*)
 * @param x (XWin*)
 * @param self (JSValue)
 * @param magic (int)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
static JSValue perform(Web* w, XWin* x, JSValue self, int magic, int argc, const JSValue* argv) {
    Web* t      = live_x(w->rt, x);
    Page *q     = page_x(w, x), *p;
    JSValue arg = argc ? argv[0] : JS_UNDEFINED;
    switch (magic >> 2) {
    case X_CLOSE:
        if (t && !page_parent(q))
            page_close(q);
        return JS_UNDEFINED;
    case X_POST:
        return t ? web_post_to_window(w, t, argc, argv) : web_post_away(w, q, argc, argv);
    case X_SELF:
        return self;
    case X_LOCATION:
        return (magic & 3) == M_SET ? go(w, q, arg, false) : xwin_for(w, x->page, true);
    case X_CLOSED:
        return js_bool(!q || page_closed(q));
    case X_LENGTH:
        return js_int(q ? page_nframes(q) : 0);
    case X_TOP:
        return q ? web_window_for(w, page_top(q)) : JS_NULL;
    case X_PARENT:
        p = q ? page_parent(q) : NULL;
        return !q ? JS_NULL : p ? web_window_for(w, p) : self;
    case X_OPENER:
        p = q ? page_opener(q) : NULL;
        return p ? web_window_for(w, p) : JS_NULL;
    case X_HREF:
        return go(w, q, arg, false);
    case X_REPLACE:
        return go(w, q, arg, true);
    }
    return JS_UNDEFINED;
}

/**
 * Function behind all cross-origin properties; on a same-origin window it uses the real member.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue call(JSCall* c) {
    Web* w = web_of(c->cx);
    if (!w || w->dead)
        return JS_UNDEFINED;
    JSValue self    = js_is_nullish(c->this_val) ? js_global(c->cx) : c->this_val;
    const XProp* pr = c->data;
    XWin* x         = opaque(w, self);
    if (x && x->location == pr->loc)
        return perform(w, x, self, c->magic, c->argc, c->argv);
    if (!x && web_unwrap(self, pr->loc ? WI_Location : WI_Window))
        switch (c->magic & 3) {
        case M_CALL: {
            JSValue f = js_get(c->cx, self, str_c(pr->name));
            return js_is_exception(f) ? f : js_call(c->cx, f, self, c->argc, c->argv);
        }
        case M_GET:
            return js_get(c->cx, self, str_c(pr->name));
        case M_SET:
            return js_set(c->cx, self, str_c(pr->name), js_argn(c, 0)) ? JS_UNDEFINED
                                                                       : JS_EXCEPTION;
        }
    return js_throw_error(c->cx, JS_TYPE_ERROR, "Illegal invocation");
}

/**
 * Getter of a property that only can be set: throw SecurityError.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue unreadable(JSCall* c) {
    Web* w = web_of(c->cx);
    return w && !w->dead ? denied(w) : JS_UNDEFINED;
}

/**
 * Return a method, or an array of getter and setter; the same objects for each realm.
 * @param w (Web*)
 * @param pr (const XProp*)
 * @return (JSValue)
 */
static JSValue prop_value(Web* w, const XProp* pr) {
    JSValue v = *web_fn_slot(w, pr);
    if (v)
        return v;
    char name[32];
    void* data = (void*)(uintptr_t)pr;
    if (pr->method)
        v = js_function(w->cx, str_c(pr->name), call, pr->length, pr->op * 4 + M_CALL, data);
    else {
        JSValue fn[2] = {JS_UNDEFINED, JS_UNDEFINED};
        if (pr->get) {
            snprintf(name, sizeof name, "get %s", pr->name);
            fn[0] = js_function(w->cx, str_c(name), call, 0, pr->op * 4 + M_GET, data);
        }
        if (pr->set) {
            snprintf(name, sizeof name, "set %s", pr->name);
            fn[1] = js_function(w->cx, str_c(name), call, 1, pr->op * 4 + M_SET, data);
        }
        if (pr->get)
            v = js_array(w->cx, fn, 2);
        else {
            JSValue all[3] = {fn[0], fn[1], js_function(w->cx, S(""), unreadable, 0, 0, NULL)};
            v              = js_array(w->cx, all, 3);
        }
    }
    *web_fn_slot(w, pr) = v;
    return v;
}

/**
 * A platform member was called on v. 0: v is no window of another origin. Else the result: what the
 * member does across origins, or a SecurityError.
 * @param w (Web*)
 * @param v (JSValue)
 * @param name (const char*)
 * @param kind (int)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
JSValue web_xwin_member(Web* w, JSValue v, const char* name, int kind, int argc,
                        const JSValue* argv) {
    if (!w || w->dead)
        return 0;
    XWin* x = opaque(w, v);
    if (!x || !page_x(w, x))
        return 0;
    if (js_has_exception(w->cx))
        js_take_exception(w->cx);
    const XProp* pr = prop_named(str_c(name), x->location);
    if (pr && (kind == M_CALL ? pr->method : kind == M_GET ? pr->get : pr->set))
        return perform(w, x, v, pr->op * 4 + kind, argc, argv);
    return denied(w);
}

/**
 * HTML "document-tree child navigable target name": the first frame of that name, if its container
 * gave it the name or it is of p's origin.
 * @param p (Page*)
 * @param name (Str)
 * @return (Page*)
 */
Page* web_frame_named(Page* p, Str name) {
    if (name.n)
        for (int i = 0, n = page_nframes(p); i < n; i++) {
            Page* f = page_frame(p, i);
            if (!f || !str_eq(page_name(f), name))
                continue;
            Element* e = page_frame_element(f);
            return page_same_origin(p, f) || (e && str_eq(el_get(e, A_name), name)) ? f : NULL;
        }
    return NULL;
}

/**
 * Return the realm that runs now, or the one the stand-in was made for.
 * @param cx (JSContext*)
 * @param x (XWin*)
 * @return (Web*)
 */
static Web* caller(JSContext* cx, XWin* x) {
    Web* w = web_of(cx);
    return w && !w->dead ? w : x->from;
}

/**
 * Return the real window or location behind a stand-in.
 * @param x (XWin*)
 * @param t (Web*)
 * @return (JSValue)
 */
static JSValue current(XWin* x, Web* t) { return x->location ? web_location(t) : web_window(t); }

static const char* const symbols[] = {"toStringTag", "hasInstance", "isConcatSpreadable"};

/**
 * Property hook of a stand-in: 1 found, 0 not found, -1 threw.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @param key (JSValue)
 * @param out (JSValue*)
 * @param attrs (int*)
 * @return (int)
 */
static int get(JSContext* cx, JSValue obj, void* self, JSValue key, JSValue* out, int* attrs) {
    XWin* x   = self;
    Web *from = caller(cx, x), *t = live_x(from->rt, x);
    Page* q = page_x(from, x);
    if (t && web_same_origin(from, t)) {
        JSValue o = current(x, t);
        *attrs    = JS_WEC;
        *out      = js_get_v(cx, o, key);
        return js_is_exception(*out) ? -1 : js_is_undefined(*out) ? 0 : 1;
    }
    *attrs = JS_CONFIGURABLE;
    *out   = JS_UNDEFINED;
    if (js_is_int(key) && !x->location && q && js_as_int(key) >= 0 &&
        js_as_int(key) < page_nframes(q)) {
        *out   = web_window_for(from, page_frame(q, js_as_int(key)));
        *attrs = JS_CONFIGURABLE | JS_ENUMERABLE;
        return 1;
    }
    if (js_is_symbol(key))
        for (size_t i = 0; i < ARRAY_LEN(symbols); i++)
            if (js_well_known(cx, str_c(symbols[i])) == key)
                return 1;
    if (js_is_string(key)) {
        Str s           = js_str_atomic(cx, key);
        const XProp* pr = prop_named(s, x->location);
        if (pr) {
            *out = prop_value(from, pr);
            if (!pr->method)
                *attrs |= JS_ACCESSOR_PAIR;
            return 1;
        }
        Page* f = q && !x->location ? web_frame_named(q, s) : NULL;
        if (f) {
            *out = web_window_for(from, f);
            return 1;
        }
        if (str_eq(s, S("then")))
            return 1;
    }
    if (!q)
        return 0;
    denied(from);
    return -1;
}

/**
 * Assignment hook of a stand-in: 1 done, -1 threw.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @param key (JSValue)
 * @param v (JSValue)
 * @return (int)
 */
static int set(JSContext* cx, JSValue obj, void* self, JSValue key, JSValue v) {
    XWin* x   = self;
    Web *from = caller(cx, x), *t = live_x(from->rt, x);
    if (!page_x(from, x))
        return 1;
    if (t && web_same_origin(from, t))
        return js_set_v(cx, current(x, t), key, v) ? 1 : -1;
    const XProp* pr = js_is_string(key) ? prop_named(js_str_atomic(cx, key), x->location) : NULL;
    if (pr && pr->set)
        return js_is_exception(perform(from, x, obj, pr->op * 4 + M_SET, 1, &v)) ? -1 : 1;
    denied(from);
    return -1;
}

/**
 * Deletion hook of a stand-in: 1 done, 2 refused, -1 threw.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @param key (JSValue)
 * @return (int)
 */
static int del(JSContext* cx, JSValue obj, void* self, JSValue key) {
    XWin* x   = self;
    Web *from = caller(cx, x), *t = live_x(from->rt, x);
    if (t && web_same_origin(from, t)) {
        Arena a = {0};
        Str s   = js_is_symbol(key) ? (Str){0} : js_to_str(cx, key, &a);
        bool ok = s.p && js_delete(cx, current(x, t), s);
        arena_free(&a);
        return ok ? 1 : 2;
    }
    denied(from);
    return -1;
}

/**
 * Definition hook of a stand-in: 1 done, 2 refused, -1 threw.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @param key (JSValue)
 * @param value (const JSValue*)
 * @return (int)
 */
static int define(JSContext* cx, JSValue obj, void* self, JSValue key, const JSValue* value) {
    XWin* x   = self;
    Web *from = caller(cx, x), *t = live_x(from->rt, x);
    if (t && web_same_origin(from, t))
        return value ? js_define_v(cx, current(x, t), key, *value, JS_WEC) ? 1 : -1 : 2;
    denied(from);
    return -1;
}

/**
 * Key list hook of a stand-in: append the keys that from may see.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @param out (JSValue)
 * @return (int)
 */
static int keys(JSContext* cx, JSValue obj, void* self, JSValue out) {
    XWin* x   = self;
    Web *from = caller(cx, x), *t = live_x(from->rt, x);
    if (t && web_same_origin(from, t)) {
        JSValue l = js_own_keys(cx, current(x, t));
        if (js_is_exception(l))
            return -1;
        for (i64 i = 0, n = js_length(cx, l); i < n; i++)
            js_array_push(cx, out, js_get_index(cx, l, (u32)i));
        return 1;
    }
    Page* q = page_x(from, x);
    if (!x->location)
        for (int i = 0, n = q ? page_nframes(q) : 0; i < n; i++)
            js_array_push(cx, out, js_int(i));
    for (size_t i = 0; i < ARRAY_LEN(props); i++)
        if (props[i].loc == x->location)
            js_array_push(cx, out, js_string(cx, str_c(props[i].name)));
    js_array_push(cx, out, js_string(cx, S("then")));
    for (size_t i = 0; i < ARRAY_LEN(symbols); i++)
        js_array_push(cx, out, js_well_known(cx, str_c(symbols[i])));
    return 1;
}

/**
 * Prototype hook of a stand-in: null across origins.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @return (JSValue)
 */
static JSValue proto(JSContext* cx, JSValue obj, void* self) {
    XWin* x   = self;
    Web *from = caller(cx, x), *t = live_x(from->rt, x);
    return t && web_same_origin(from, t) ? js_get_proto(cx, current(x, t)) : JS_NULL;
}

/**
 * Free a dead stand-in.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void finalize(JSRuntime* rt, void* p) { free(p); }

const JSClassDef web_xwin_class = {.name              = "Window",
                                   .get_own           = get,
                                   .set               = set,
                                   .del               = del,
                                   .define            = define,
                                   .all_keys          = keys,
                                   .get_proto         = proto,
                                   .finalize          = finalize,
                                   .immutable_proto   = true,
                                   .always_extensible = true};

typedef struct Retired {
    XWin x;
    Web* w;
} Retired;

/**
 * Mark what the realm of a retired window holds.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void retired_trace(JSTracer* t, void* p) { web_window_trace(t, ((Retired*)p)->w); }

/**
 * Free the realm of a retired window.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void retired_finalize(JSRuntime* rt, void* p) {
    web_window_finalize(rt, ((Retired*)p)->w);
    free(p);
}

/**
 * Property hook of a retired window: forward to the page's new window, if there is one.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @param key (JSValue)
 * @param out (JSValue*)
 * @param attrs (int*)
 * @return (int)
 */
static int retired_get(JSContext* cx, JSValue obj, void* self, JSValue key, JSValue* out,
                       int* attrs) {
    XWin* x = self;
    Web* w  = web_of(cx);
    if (!w || w->dead)
        return 0;
    if (page_x(w, x))
        return get(cx, obj, self, key, out, attrs);
    Str s           = js_is_string(key) ? js_str_atomic(cx, key) : (Str){0};
    const XProp* pr = s.n ? prop_named(s, false) : NULL;
    if (pr && pr->op != X_LOCATION) {
        *out   = prop_value(w, pr);
        *attrs = JS_CONFIGURABLE | (pr->method ? 0 : JS_ACCESSOR_PAIR);
        return 1;
    }
    if (str_eq(s, S("name")) || str_eq(s, S("document"))) {
        *out   = s.n == 4 ? js_string(cx, S("")) : JS_NULL;
        *attrs = JS_CONFIGURABLE;
        return 1;
    }
    return 0;
}

/**
 * Assignment hook of a retired window; with no window left some are swallowed.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @param key (JSValue)
 * @param v (JSValue)
 * @return (int)
 */
static int retired_set(JSContext* cx, JSValue obj, void* self, JSValue key, JSValue v) {
    XWin* x = self;
    Web* w  = web_of(cx);
    if (!w || w->dead)
        return 0;
    if (page_x(w, x))
        return set(cx, obj, self, key, v);
    Str s = js_is_string(key) ? js_str_atomic(cx, key) : (Str){0};
    return str_eq(s, S("name")) || str_eq(s, S("location")) || str_eq(s, S("opener")) ||
           str_starts(s, S("on"));
}

/**
 * Tell whether a retired window stands for the page's current one: when a live realm asks. The
 * leftovers of the dead realm see the old one.
 * @param cx (JSContext*)
 * @param x (XWin*)
 * @return (bool)
 */
static bool forwards(JSContext* cx, XWin* x) {
    Web* w = web_of(cx);
    return w && !w->dead && page_x(w, x);
}

/**
 * Deletion hook of a retired window: forward, or use its own properties.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @param key (JSValue)
 * @return (int)
 */
static int retired_del(JSContext* cx, JSValue obj, void* self, JSValue key) {
    return forwards(cx, self) ? del(cx, obj, self, key) : 0;
}

/**
 * Definition hook of a retired window: forward, or use its own properties.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @param key (JSValue)
 * @param v (const JSValue*)
 * @return (int)
 */
static int retired_define(JSContext* cx, JSValue obj, void* self, JSValue key, const JSValue* v) {
    return forwards(cx, self) ? define(cx, obj, self, key, v) : 0;
}

/**
 * Key list hook of a retired window: forward, or use its own properties.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @param out (JSValue)
 * @return (int)
 */
static int retired_keys(JSContext* cx, JSValue obj, void* self, JSValue out) {
    return forwards(cx, self) ? keys(cx, obj, self, out) : 0;
}

/**
 * Prototype hook of a retired window: forward, or use its own.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param self (void*)
 * @return (JSValue)
 */
static JSValue retired_proto(JSContext* cx, JSValue obj, void* self) {
    return forwards(cx, self) ? proto(cx, obj, self) : JS_EMPTY;
}

static const JSClassDef retired_class = {.name              = "Window",
                                         .get_own           = retired_get,
                                         .set               = retired_set,
                                         .del               = retired_del,
                                         .define            = retired_define,
                                         .all_keys          = retired_keys,
                                         .get_proto         = retired_proto,
                                         .immutable_proto   = true,
                                         .always_extensible = true,
                                         .trace             = retired_trace,
                                         .finalize          = retired_finalize};

/**
 * Turn the global of w, which ends, into a proxy for the page's next window.
 * @param w (Web*)
 * @return (void)
 */
void web_window_retire(Web* w) {
    if (!w->page)
        return;
    if (!w->rt->retired_class)
        w->rt->retired_class = js_new_class(w->rt->rt, &retired_class);
    Retired* r  = xcalloc(1, sizeof *r);
    r->x.page   = w->page;
    r->x.serial = page_serial(w->page);
    r->x.from   = w;
    r->w        = w;
    js_set_global_class(w->cx, w->rt->retired_class, r, JS_UNDEFINED);
}

/**
 * Return true if v is a retired window whose page is closed.
 * @param from (Web*)
 * @param v (JSValue)
 * @return (bool)
 */
bool web_window_gone(Web* from, JSValue v) {
    XWin* x = from->rt->retired_class ? js_opaque(v, from->rt->retired_class) : NULL;
    return x && !page_x(from, x);
}

/**
 * Return the real window behind a stand-in if it is now same-origin, else 0.
 * @param from (Web*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue web_xwin_current(Web* from, JSValue v) {
    XWin* x = opaque(from, v);
    Web* t  = x && !x->location ? live_x(from->rt, x) : NULL;
    return t && web_same_origin(from, t) ? web_window(t) : 0;
}

/**
 * w's page has a new realm. The old one is freed when the engine is idle again, but load handlers
 * that run before that must see the new window.
 * @param w (Web*)
 * @return (void)
 */
void web_window_left(Web* w) {
    if (w->page && !w->left && !w->dead) {
        w->left = true;
        web_window_retire(w);
    }
}
