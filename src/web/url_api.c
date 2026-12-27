#include "fetch.h"

/**
 * Mark the searchParams object of a URL.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void url_trace(JSTracer* t, void* p) { js_trace(t, ((WebUrl*)p)->params); }

/**
 * Free the parsed URL of a dead URL object.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void url_done(JSRuntime* rt, void* p) { url_free(&((WebUrl*)p)->u); }

WEB_CLASS(URL, .trace = url_trace, .finalize = url_done);

/**
 * Mark the URL object that the parameters belong to.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void params_trace(JSTracer* t, void* p) { js_trace(t, ((UrlParams*)p)->url); }

/**
 * Free the strings of a pair.
 * @param x (Pair*)
 * @return (void)
 */
static void pair_free(Pair* x) {
    free((char*)x->k.p);
    free((char*)x->v.p);
}

/**
 * Remove all pairs.
 * @param p (UrlParams*)
 * @return (void)
 */
static void params_clear(UrlParams* p) {
    for (size_t i = 0; i < p->l.n; i++)
        pair_free(&p->l.p[i]);
    p->l.n = 0;
}

/**
 * Free the list of a dead URLSearchParams.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void params_free(JSRuntime* rt, void* p) {
    params_clear(p);
    vec_free(&((UrlParams*)p)->l);
}

/**
 * Iteration callback: return pair i as key and value, false past the end.
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @param k (JSValue*)
 * @param v (JSValue*)
 * @return (bool)
 */
static bool params_pair(Web* w, void* self, u32 i, JSValue* k, JSValue* v) {
    UrlParams* p = self;
    if (i >= p->l.n)
        return false;
    *k = web_str(w, p->l.p[i].k);
    *v = web_str(w, p->l.p[i].v);
    return true;
}

WEB_CLASS(URLSearchParams, .trace = params_trace, .finalize = params_free, .pair = params_pair);

/**
 * Return an owned, NUL-terminated copy of s.
 * @param s (Str)
 * @return (Str)
 */
static Str own(Str s) { return (Str){str_dupz(s), s.n}; }

/**
 * Append a pair with copied strings.
 * @param p (UrlParams*)
 * @param k (Str)
 * @param v (Str)
 * @return (void)
 */
static void add(UrlParams* p, Str k, Str v) { vec_push(&p->l, (Pair){own(k), own(v)}); }

/**
 * Append a pair that the form parser found to the URLSearchParams in ud.
 * @param ud (void*)
 * @param k (Str)
 * @param v (Str)
 * @return (void)
 */
static void on_pair(void* ud, Str k, Str v) { add(ud, k, v); }

/**
 * Replace the pairs by those of the urlencoded string q.
 * @param p (UrlParams*)
 * @param q (Str)
 * @return (void)
 */
static void params_parse(UrlParams* p, Str q) {
    params_clear(p);
    url_form_parse(q, on_pair, p);
}

/**
 * Append the pairs to out in application/x-www-form-urlencoded form.
 * @param p (const UrlParams*)
 * @param out (Buf*)
 * @return (void)
 */
void web_params_string(const UrlParams* p, Buf* out) {
    for (size_t i = 0; i < p->l.n; i++)
        url_form_append(out, p->l.p[i].k, p->l.p[i].v);
}

/**
 * Write the pairs back to the query of the URL they belong to, if any.
 * @param p (UrlParams*)
 * @return (void)
 */
static void changed(UrlParams* p) {
    WebUrl* u = p->url ? OP(p->url) : NULL;
    if (!u)
        return;
    Buf b = {0};
    web_params_string(p, &b);
    url_set(&u->u, URL_SEARCH, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
}

#define URLO ((WebUrl*)w->self)

/**
 * Parse a[0] against the optional base a[1]; true if out is set, which the caller frees.
 * @param a (const WVal*)
 * @param out (Url*)
 * @return (bool)
 */
static bool parse(const WVal* a, Url* out) {
    Url base;
    if (!a[1].has)
        return url_parse(a[0].s, NULL, out);
    if (!url_parse(a[1].s, NULL, &base))
        return false;
    bool ok = url_parse(a[0].s, &base, out);
    url_free(&base);
    return ok;
}

WEB_CTOR(URL) {
    Url u;
    if (!parse(w->a, &u))
        return web_type_error(w, "Invalid URL");
    WebUrl* x = web_obj_new_ctor(w, sizeof *x);
    if (!x) {
        url_free(&u);
        return JS_EXCEPTION;
    }
    x->u = u;
    return x->o.self;
}

WEB_OP(URL, parse) {
    Url u;
    if (!parse(w->a, &u))
        return JS_NULL;
    WebUrl* x = web_obj_new(w->w, WI_URL, sizeof *x);
    x->u      = u;
    return x->o.self;
}

WEB_OP(URL, canParse) {
    Url u;
    bool ok = parse(w->a, &u);
    if (ok)
        url_free(&u);
    return js_bool(ok);
}

/**
 * Return the string pre + s + post.
 * @param w (Web*)
 * @param pre (const char*)
 * @param s (Str)
 * @param post (const char*)
 * @return (JSValue)
 */
static JSValue joined(Web* w, const char* pre, Str s, const char* post) {
    Buf b = {0};
    buf_puts(&b, str_c(pre));
    buf_puts(&b, s);
    buf_puts(&b, str_c(post));
    JSValue v = web_str(w, buf_str(&b));
    buf_free(&b);
    return v;
}

WEB_GET(URL, href) { return web_str(w->w, URLO->u.href); }

WEB_OP(URL, toJSON) { return web_str(w->w, URLO->u.href); }

WEB_GET(URL, origin) {
    Buf b = {0};
    url_origin(&URLO->u, &b);
    JSValue v = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return v;
}

WEB_GET(URL, protocol) { return joined(w->w, "", URLO->u.scheme, ":"); }

WEB_GET(URL, username) { return web_str(w->w, URLO->u.username); }

WEB_GET(URL, password) { return web_str(w->w, URLO->u.password); }

WEB_GET(URL, hostname) { return web_str(w->w, URLO->u.host); }

WEB_GET(URL, host) {
    char port[16] = "";
    if (URLO->u.port >= 0)
        snprintf(port, sizeof port, ":%d", URLO->u.port);
    return joined(w->w, "", URLO->u.host, port);
}

WEB_GET(URL, port) {
    char port[16] = "";
    if (URLO->u.port >= 0)
        snprintf(port, sizeof port, "%d", URLO->u.port);
    return web_str(w->w, str_c(port));
}

WEB_GET(URL, pathname) { return web_str(w->w, URLO->u.path); }

WEB_GET(URL, search) {
    return URLO->u.query.n ? joined(w->w, "?", URLO->u.query, "") : web_str(w->w, S(""));
}

WEB_GET(URL, hash) {
    return URLO->u.fragment.n ? joined(w->w, "#", URLO->u.fragment, "") : web_str(w->w, S(""));
}

/**
 * Read the pairs of searchParams anew after the query of the URL changed.
 * @param x (WebUrl*)
 * @return (void)
 */
static void requery(WebUrl* x) {
    if (x->params)
        params_parse(OP(x->params), x->u.query);
}

WEB_SET(URL, href) {
    if (!url_set(&URLO->u, URL_HREF, w->a[0].s))
        return web_type_error(w, "Invalid URL");
    requery(URLO);
    return JS_UNDEFINED;
}

WEB_SET(URL, protocol) {
    url_set(&URLO->u, URL_PROTOCOL, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_SET(URL, username) {
    url_set(&URLO->u, URL_USERNAME, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_SET(URL, password) {
    url_set(&URLO->u, URL_PASSWORD, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_SET(URL, host) {
    url_set(&URLO->u, URL_HOST, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_SET(URL, hostname) {
    url_set(&URLO->u, URL_HOSTNAME, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_SET(URL, port) {
    url_set(&URLO->u, URL_PORT, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_SET(URL, pathname) {
    url_set(&URLO->u, URL_PATHNAME, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_SET(URL, search) {
    url_set(&URLO->u, URL_SEARCH, w->a[0].s);
    requery(URLO);
    return JS_UNDEFINED;
}

WEB_SET(URL, hash) {
    url_set(&URLO->u, URL_HASH, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(URL, searchParams) {
    WebUrl* x = URLO;
    if (!x->params) {
        UrlParams* p = web_obj_new(w->w, WI_URLSearchParams, sizeof *p);
        x->params    = p->o.self;
        p->url       = w->this_val;
        params_parse(p, x->u.query);
    }
    return x->params;
}

#define PARAMS ((UrlParams*)w->self)

WEB_CTOR(URLSearchParams) {
    const WVal* a = &w->a[0];
    if (a->kind == WT_SEQ)
        for (u32 i = 0; i < a->seq.n; i++)
            if (a->seq.v[i].seq.n != 2)
                return web_type_error(w, "Failed to construct 'URLSearchParams': Sequence "
                                         "initializer must only contain pair elements");
    UrlParams* p = web_obj_new_ctor(w, sizeof *p);
    if (!p)
        return JS_EXCEPTION;
    if (a->kind == WT_SEQ)
        for (u32 i = 0; i < a->seq.n; i++)
            add(p, a->seq.v[i].seq.v[0].s, a->seq.v[i].seq.v[1].s);
    else if (a->kind == WT_RECORD)
        for (u32 i = 0; i < a->seq.n; i++)
            add(p, a->seq.v[2 * i].s, a->seq.v[2 * i + 1].s);
    else
        params_parse(p, a->s.n && a->s.p[0] == '?' ? str_sub(a->s, 1, a->s.n) : a->s);
    return p->o.self;
}

WEB_GET(URLSearchParams, size) { return js_number((f64)PARAMS->l.n); }

WEB_OP(URLSearchParams, append) {
    add(PARAMS, w->a[0].s, w->a[1].s);
    changed(PARAMS);
    return JS_UNDEFINED;
}

/**
 * Removes pairs from index `from` on.
 * @param p (UrlParams*)
 * @param from (size_t)
 * @param k (Str)
 * @param v (const Str*)
 * @return (void)
 */
static void drop(UrlParams* p, size_t from, Str k, const Str* v) {
    size_t n = from;
    for (size_t i = from; i < p->l.n; i++)
        if (str_eq(p->l.p[i].k, k) && (!v || str_eq(p->l.p[i].v, *v)))
            pair_free(&p->l.p[i]);
        else
            p->l.p[n++] = p->l.p[i];
    p->l.n = n;
}

WEB_OP(URLSearchParams, delete) {
    drop(PARAMS, 0, w->a[0].s, w->a[1].has ? &w->a[1].s : NULL);
    changed(PARAMS);
    return JS_UNDEFINED;
}

WEB_OP(URLSearchParams, get) {
    for (size_t i = 0; i < PARAMS->l.n; i++)
        if (str_eq(PARAMS->l.p[i].k, w->a[0].s))
            return web_str(w->w, PARAMS->l.p[i].v);
    return JS_NULL;
}

WEB_OP(URLSearchParams, getAll) {
    JSValue a = js_array(w->w->cx, NULL, 0);
    for (size_t i = 0; i < PARAMS->l.n; i++)
        if (str_eq(PARAMS->l.p[i].k, w->a[0].s))
            js_array_push(w->w->cx, a, web_str(w->w, PARAMS->l.p[i].v));
    return a;
}

WEB_OP(URLSearchParams, has) {
    for (size_t i = 0; i < PARAMS->l.n; i++)
        if (str_eq(PARAMS->l.p[i].k, w->a[0].s) &&
            (!w->a[1].has || str_eq(PARAMS->l.p[i].v, w->a[1].s)))
            return JS_TRUE;
    return JS_FALSE;
}

WEB_OP(URLSearchParams, set) {
    UrlParams* p = PARAMS;
    for (size_t i = 0; i < p->l.n; i++)
        if (str_eq(p->l.p[i].k, w->a[0].s)) {
            free((char*)p->l.p[i].v.p);
            p->l.p[i].v = own(w->a[1].s);
            drop(p, i + 1, w->a[0].s, NULL);
            changed(p);
            return JS_UNDEFINED;
        }
    add(p, w->a[0].s, w->a[1].s);
    changed(p);
    return JS_UNDEFINED;
}

/**
 * Compare two UTF-8 strings by UTF-16 code units: negative, 0 or positive.
 * @param a (Str)
 * @param b (Str)
 * @return (int)
 */
static int cmp16(Str a, Str b) {
    const char *p = a.p, *q = b.p, *pe = p + a.n, *qe = q + b.n;
    while (p < pe && q < qe) {
        u32 x = utf8_next(&p, pe), y = utf8_next(&q, qe);
        if (x == y)
            continue;
        u32 hx = x > 0xFFFF ? 0xD7C0 + (x >> 10) : x, hy = y > 0xFFFF ? 0xD7C0 + (y >> 10) : y;
        return hx != hy ? (hx < hy ? -1 : 1) : x < y ? -1 : 1;
    }
    return p < pe ? 1 : q < qe ? -1 : 0;
}

/**
 * Sort n pairs by name, stable; tmp has room for n pairs.
 * @param p (Pair*)
 * @param tmp (Pair*)
 * @param n (size_t)
 * @return (void)
 */
static void merge_sort(Pair* p, Pair* tmp, size_t n) {
    if (n < 2)
        return;
    size_t m = n / 2, i = 0, j = m, k = 0;
    merge_sort(p, tmp, m);
    merge_sort(p + m, tmp, n - m);
    while (i < m && j < n)
        tmp[k++] = cmp16(p[j].k, p[i].k) < 0 ? p[j++] : p[i++];
    while (i < m)
        tmp[k++] = p[i++];
    memcpy(p, tmp, k * sizeof *p);
}

WEB_OP(URLSearchParams, sort) {
    UrlParams* p = PARAMS;
    Pair* tmp    = xmalloc((p->l.n + 1) * sizeof *tmp);
    merge_sort(p->l.p, tmp, p->l.n);
    free(tmp);
    changed(p);
    return JS_UNDEFINED;
}

WEB_OP(URLSearchParams, toString) {
    Buf b = {0};
    web_params_string(PARAMS, &b);
    JSValue v = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return v;
}
