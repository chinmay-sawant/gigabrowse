#include "forms.h"
#include "fetch.h"
#include <stdatomic.h>

typedef struct Origin {
    WebObj o;
    Str tuple;
    u64 id;
} WebOrigin;

/**
 * Finalizer of Origin: free the tuple.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void origin_free(JSRuntime* rt, void* p) {
    UNUSED(rt);
    free((char*)((WebOrigin*)p)->tuple.p);
}

WEB_CLASS(Origin, .finalize = origin_free);
WEB_EXPOSE(Origin);

/**
 * Return a new id for an opaque origin, unique in the process.
 * @return (u64)
 */
static u64 next_id(void) {
    static atomic_ullong n;
    return atomic_fetch_add(&n, 1) + 1;
}

/**
 * Return the opaque origin id of a window or worker, the same as long as it lives.
 * @param w (Web*)
 * @return (u64)
 */
u64 web_origin_id(Web* w) {
    if (!w->opaque_origin)
        w->opaque_origin = next_id();
    return w->opaque_origin;
}

/**
 * Return the number of the agent cluster of a window or worker. Windows that can get hold of each
 * other share one when they are of one site, and isolated ones when they are of one origin.
 * @param w (Web*)
 * @return (u64) not 0
 */
u64 web_cluster(Web* w) {
    if (w->worker)
        return web_worker_cluster(w->worker);
    if (!w->page)
        return 1;
    Page* p          = w->page;
    const bool apart = !web_unshared(w);
    Buf key          = {0};
    Url u;
    buf_printf(&key, "%llu %d ", (unsigned long long)page_group(p), apart);
    if (page_sandboxed_origin(p))
        buf_printf(&key, "%llu", (unsigned long long)page_origin_serial(p));
    else if (apart || !url_parse(page_origin(p), NULL, &u))
        buf_puts(&key, page_origin(p));
    else {
        url_site(&u, &key);
        url_free(&u);
    }
    u64 h = str_hash(buf_str(&key)) | 1;
    buf_free(&key);
    return h;
}

/**
 * Make an Origin from a serialized one; "null" is opaque and has this id, or a new one for 0.
 * @param w (Web*)
 * @param tuple (Str)
 * @param id (u64)
 * @return (JSValue)
 */
static JSValue make(Web* w, Str tuple, u64 id) {
    WebOrigin* x = web_obj_new(w, WI_Origin, sizeof *x);
    JSValue v    = SELF(x);
    if (str_eq(tuple, S("null")))
        x->id = id ? id : next_id();
    else
        x->tuple = (Str){str_dupz(tuple), tuple.n};
    return v;
}

/**
 * Make the Origin of a URL string; TypeError when it does not parse.
 * @param w (WCall*)
 * @param s (Str)
 * @return (JSValue)
 */
static JSValue of_url(WCall* w, Str s) {
    Url u;
    if (!url_parse(s, NULL, &u))
        return web_type_error(w, "Invalid URL");
    Buf b = {0};
    url_origin(&u, &b);
    url_free(&u);
    JSValue v = make(w->w, buf_str(&b), 0);
    buf_free(&b);
    return v;
}

/**
 * Make the Origin of the window or worker g.
 * @param w (Web*)
 * @param g (Web*)
 * @return (JSValue)
 */
static JSValue of_global(Web* w, Web* g) {
    Buf b = {0};
    web_origin(g, &b);
    JSValue v = make(w, buf_str(&b), web_origin_id(g));
    buf_free(&b);
    return v;
}

WEB_CTOR(Origin) {
    WebOrigin* x = web_obj_new_ctor(w, sizeof *x);
    if (!x)
        return JS_EXCEPTION;
    x->id = next_id();
    return SELF(x);
}

/**
 * Append the resolved URL of an HTML, SVG or MathML link; false when n is not a link.
 * @param n (Node*) may be NULL
 * @param out (Buf*)
 * @return (bool)
 */
static bool link_target(Node* n, Buf* out) {
    if (!n || !is_el(n))
        return false;
    Element* e = (Element*)n;
    bool svg = el_is_svg(n, T_a), math = e->ns == NS_MATHML && e->tag == T_a;
    if (!svg && !math && !el_is(n, T_a) && !el_is(n, T_area))
        return false;
    bool href = el_has(e, A_href);
    if (!href && !(svg && el_has(e, A_xlink_href)))
        return false;
    web_resolve_url(n->doc, el_get(e, href ? A_href : A_xlink_href), out);
    return true;
}

WEB_OP(Origin, from) {
    JSValue v     = w->a[0].v;
    JSContext* cx = w->cx;
    if (js_is_string(v))
        return of_url(w, js_to_str(cx, v, &w->ar));
    if (!js_is_object(v))
        return web_type_error(w, "The value has no origin");
    WebOrigin* o = web_unwrap(v, WI_Origin);
    if (o)
        return make(w->w, o->id ? S("null") : o->tuple, o->id);
    JSValue now = web_xwin_current(w->w, v);
    Web* g      = web_unwrap(now ? now : v, WI_Window);
    if (g)
        return web_same_origin(w->w, g) ? of_global(w->w, g)
                                        : web_type_error(w, "The window has another origin");
    if (v == web_window(w->w))
        return of_global(w->w, w->w);
    WebEvent* e = web_unwrap(v, WI_MessageEvent);
    if (e && e->from_origin.n)
        return make(w->w, e->from_origin, e->from_origin_id);
    WebUrl* u = web_unwrap(v, WI_URL);
    if (u)
        return of_url(w, u->u.href);
    Buf href = {0};
    if (!link_target(web_unwrap(v, WI_Node), &href))
        return web_type_error(w, "The value has no origin");
    JSValue r = of_url(w, buf_str(&href));
    buf_free(&href);
    return r;
}

WEB_GET(Origin, opaque) { return js_bool(((WebOrigin*)w->self)->id != 0); }

/**
 * Tell whether two origins are "same origin".
 * @param a (const WebOrigin*)
 * @param b (const WebOrigin*)
 * @return (bool)
 */
static bool same(const WebOrigin* a, const WebOrigin* b) {
    return a->id || b->id ? a->id == b->id : str_eq(a->tuple, b->tuple);
}

WEB_OP(Origin, isSameOrigin) { return js_bool(same(w->self, w->a[0].p)); }

WEB_OP(Origin, isSameSite) {
    WebOrigin *a = w->self, *b = w->a[0].p;
    if (a->id || b->id || same(a, b))
        return js_bool(same(a, b));
    Url x, y;
    bool r = false;
    if (!url_parse(a->tuple, NULL, &x))
        return JS_FALSE;
    if (url_parse(b->tuple, NULL, &y)) {
        r = str_eq(x.scheme, y.scheme) && url_same_site(&x, &y);
        url_free(&y);
    }
    url_free(&x);
    return js_bool(r);
}
