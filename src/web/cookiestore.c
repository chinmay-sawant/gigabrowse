#include "fetch.h"

typedef struct Store {
    WebTarget t;
    Str seen;
} Store;

/**
 * Free the remembered cookie string.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void store_finalize(JSRuntime* rt, void* p) { free((char*)((Store*)p)->seen.p); }

WEB_CLASS(CookieStore, .finalize = store_finalize);
WEB_EXPOSE(CookieChangeEvent)
static const char slot_key;

/**
 * Append the cookies visible to script, in the form of document.cookie.
 * @param w (Web*)
 * @param out (Buf*)
 * @return (void)
 */
static void read_jar(Web* w, Buf* out) { web_cookies(w, out, (Str){0}); }

WEB_GET(Window, cookieStore) {
    Web* me   = w->self;
    JSValue v = *web_same(me, me, WI_Window, &slot_key);
    if (v)
        return v;
    Store* s = web_obj_new(me, WI_CookieStore, sizeof *s);
    v        = SELF(s);
    Buf b    = {0};
    read_jar(me, &b);
    s->seen = str_n(str_dupz(buf_str(&b)), b.n);
    buf_free(&b);
    return *web_same(me, me, WI_Window, &slot_key) = v;
}

/**
 * Take the first pair off a list like "a=1; b=2"; false when the list is empty.
 * @param all (Str*)
 * @param name (Str*)
 * @param value (Str*)
 * @return (bool)
 */
static bool next(Str* all, Str* name, Str* value) {
    if (!all->n)
        return false;
    ptrdiff_t e = str_find(*all, S("; "));
    Str c       = e < 0 ? *all : str_sub(*all, 0, (size_t)e);
    *all        = e < 0 ? S("") : str_sub(*all, (size_t)e + 2, all->n);
    ptrdiff_t q = str_find_ch(c, '=');
    *name       = q < 0 ? S("") : str_sub(c, 0, (size_t)q);
    *value      = q < 0 ? c : str_sub(c, (size_t)q + 1, c.n);
    return true;
}

/**
 * Create a CookieListItem; value NULL leaves it undefined, as for deleted cookies.
 * @param w (Web*)
 * @param name (Str)
 * @param value (const Str*)
 * @return (JSValue)
 */
static JSValue item(Web* w, Str name, const Str* value) {
    JSValue o = js_object(w->cx);
    js_set(w->cx, o, S("name"), web_str(w, name));
    js_set(w->cx, o, S("value"), value ? web_str(w, *value) : JS_UNDEFINED);
    return o;
}

/**
 * Tell whether the realm may use cookies; throws a SecurityError otherwise.
 * @param w (WCall*)
 * @return (bool)
 */
static bool usable(WCall* w) {
    Buf o = {0};
    web_origin(w->w, &o);
    bool ok = !str_eq(buf_str(&o), S("null")) && w->w->page && web_active(w->w);
    buf_free(&o);
    if (!ok)
        web_fail(w, "SecurityError", "Access to the CookieStore API is denied in this context.");
    return ok;
}

/**
 * Implement get() and getAll(): a promise of the first match, or null, or of all.
 * @param w (WCall*)
 * @param all (bool)
 * @return (JSValue)
 */
static JSValue get(WCall* w, bool all) {
    if (!usable(w))
        return JS_EXCEPTION;
    bool by_name = w->overload == 0;
    Str want     = by_name ? w->a[0].s : S("");
    if (!by_name) {
        const WVal *n = &w->a[0].dict[WD_CookieStoreGetOptions_name],
                   *u = &w->a[0].dict[WD_CookieStoreGetOptions_url];
        if (!all && !n->has && !u->has)
            return web_type_error(w, "CookieStoreGetOptions must not be empty");
        if (u->has) {
            Buf b   = {0};
            bool ok = web_resolve(w->w, u->s, &b);
            Str x = buf_str(&b), d = web_url(w->w);
            ptrdiff_t hx = str_find_ch(x, '#'), hd = str_find_ch(d, '#');
            if (hx >= 0)
                x.n = (size_t)hx;
            if (hd >= 0)
                d.n = (size_t)hd;
            ok &= str_eq(x, d);
            buf_free(&b);
            if (!ok)
                return web_type_error(w, "URL must match the document URL");
        }
        if (n->has) {
            by_name = true;
            want    = n->s;
        }
    }
    if (by_name)
        want = str_trim(want);
    Buf b = {0};
    read_jar(w->w, &b);
    JSValue list = js_array(w->cx, NULL, 0), first = JS_NULL;
    for (Str rest = b.n ? buf_str(&b) : S(""), k, v; next(&rest, &k, &v);) {
        if (by_name && !str_eq(k, want))
            continue;
        JSValue x = item(w->w, k, &v);
        if (js_is_null(first))
            first = x;
        js_array_push(w->cx, list, x);
    }
    buf_free(&b);
    return web_resolved(w->w, all ? list : first);
}

WEB_OP(CookieStore, get) { return get(w, false); }

WEB_OP(CookieStore, getAll) { return get(w, true); }

/**
 * Tell whether a cookie list holds name, with this value unless value is NULL.
 * @param all (Str)
 * @param name (Str)
 * @param value (const Str*)
 * @return (bool)
 */
static bool has(Str all, Str name, const Str* value) {
    for (Str k, v; next(&all, &k, &v);)
        if (str_eq(k, name) && (!value || str_eq(v, *value)))
            return true;
    return false;
}

/**
 * Task: fire "change" at store d[0] with d[1] changed and d[2] deleted.
 * @param w (Web*)
 * @param d (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void changed_task(Web* w, JSValue d, void* ud) {
    WebEvent* e = web_event_new(w, WI_CookieChangeEvent, S("change"), (EventInit){0});
    JSValue ev  = SELF(e);
    web_event_set(e, "changed", web_frozen(w, js_get_index(w->cx, d, 1)));
    web_event_set(e, "deleted", web_frozen(w, js_get_index(w->cx, d, 2)));
    web_dispatch(w, js_get_index(w->cx, d, 0), e);
    HOLD(ev);
}

/**
 * Compare the jar with what script was last told, and queue a change event if it differs.
 * @param w (Web*)
 * @param sv (JSValue)
 * @return (void)
 */
static void compare(Web* w, JSValue sv) {
    Store* s = OP(sv);
    Buf b    = {0};
    read_jar(w, &b);
    Str now = b.n ? buf_str(&b) : S(""), was = s->seen;
    if (str_eq(now, was)) {
        buf_free(&b);
        return;
    }
    JSValue v[3] = {sv, js_array(w->cx, NULL, 0), js_array(w->cx, NULL, 0)};
    for (Str rest = now, k, x; next(&rest, &k, &x);)
        if (!has(was, k, &x))
            js_array_push(w->cx, v[1], item(w, k, &x));
    for (Str rest = was, k, x; next(&rest, &k, &x);)
        if (!has(now, k, NULL))
            js_array_push(w->cx, v[2], item(w, k, NULL));
    s->seen = str_n(str_dupz(now), now.n);
    free((char*)was.p);
    buf_free(&b);
    if (js_length(w->cx, v[1]) || js_length(w->cx, v[2]))
        web_post_task(w, changed_task, js_array(w->cx, v, 3), NULL, 0);
}

/**
 * Let every window of the runtime check whether its cookies have changed.
 * @param w (Web*)
 * @return (void)
 */
void web_cookies_changed(Web* w) {
    for (size_t i = 0; i < w->rt->webs.n; i++) {
        Web* x    = w->rt->webs.p[i];
        JSValue s = x->dead || x->resting || !x->page ? 0 : *web_same(x, x, WI_Window, &slot_key);
        if (s)
            compare(x, s);
    }
}

/**
 * Tell whether s has a semicolon or a control character other than tab.
 * @param s (Str)
 * @return (bool)
 */
static bool control(Str s) {
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        if (c == ';' || c == 0x7F || (c < 0x20 && c != '\t'))
            return true;
    }
    return false;
}

/**
 * Trim spaces and tabs from both ends.
 * @param s (Str)
 * @return (Str)
 */
static Str bare(Str s) {
    while (s.n && (s.p[0] == ' ' || s.p[0] == '\t'))
        s = str_sub(s, 1, s.n);
    while (s.n && (s.p[s.n - 1] == ' ' || s.p[s.n - 1] == '\t'))
        s.n--;
    return s;
}

/**
 * Tell whether d is a public suffix: a.d and b.d are then different sites.
 * @param a (Arena*)
 * @param d (Str)
 * @return (bool)
 */
static bool is_suffix(Arena* a, Str d) {
    Url x  = {.scheme = S("https"), .host = arena_printf(a, "a." STR_FMT, STR_ARG(d)), .port = -1},
        y  = x;
    y.host = arena_printf(a, "b." STR_FMT, STR_ARG(d));
    return !url_same_site(&x, &y);
}

typedef struct New {
    Str name, value, domain, path;
    f64 age;
    bool has_age, has_expires, partitioned;
    f64 expires;
    const char* same_site;
} New;

/**
 * Tell whether s starts with prefix, ASCII case ignored.
 * @param s (Str)
 * @param prefix (const char*)
 * @return (bool)
 */
static bool prefixed(Str s, const char* prefix) {
    return str_ieq(str_sub(s, 0, strlen(prefix)), str_c(prefix));
}

/**
 * Check name and value of a new cookie; throws a TypeError.
 * @param w (WCall*)
 * @param c (const New*)
 * @return (bool)
 */
static bool name_value_ok(WCall* w, const New* c) {
    const char* why = NULL;
    if (control(c->name) || control(c->value))
        why = "Cookie name or value contains invalid characters";
    else if (str_find_ch(c->name, '=') >= 0)
        why = "Cookie name cannot contain '='";
    else if (!c->name.n && !c->value.n)
        why = "Cookie with an empty name cannot have an empty value";
    else if (!c->name.n && str_find_ch(c->value, '=') >= 0)
        why = "Cookie with an empty name cannot have '=' in its value";
    else if (!c->name.n && (prefixed(c->value, "__Host-") || prefixed(c->value, "__Secure-") ||
                            prefixed(c->value, "__Http-")))
        why = "Cookie value looks like a prefixed name";
    else if (prefixed(c->name, "__Http-") || prefixed(c->name, "__Host-Http-"))
        why = "Only HTTP responses can set cookies with this prefix";
    else if (c->name.n + c->value.n > 4096)
        why = "Cookie name and value are too long";
    if (why)
        web_type_error(w, "%s", why);
    return !why;
}

/**
 * Check domain and path of a new cookie for a page on host; throws a TypeError.
 * @param w (WCall*)
 * @param c (const New*)
 * @param host (Str)
 * @return (bool)
 */
static bool scope_ok(WCall* w, const New* c, Str host) {
    const char* why = NULL;
    bool host_only  = prefixed(c->name, "__Host-");
    Str d           = c->domain;
    bool same       = d.p && str_ieq(host, d);
    bool above      = d.p && host.n > d.n && str_ieq(str_sub(host, host.n - d.n, host.n), d) &&
                 host.p[host.n - d.n - 1] == '.';
    if (d.p && host_only)
        why = "Cookies with the __Host- prefix cannot have a domain";
    else if (d.p && ((d.n && d.p[0] == '.') || !(same || above) || d.n > 1024))
        why = "Cookie domain must domain-match the current host";
    else if (d.p && !same && is_suffix(&w->ar, d))
        why = "Cookie domain is a public suffix";
    else if (c->path.p[0] != '/' || control(c->path))
        why = "Cookie path must start with '/'";
    else if (host_only && !str_eq(c->path, S("/")))
        why = "Cookies with the __Host- prefix cannot have a path other than '/'";
    else if (c->path.n > 1024)
        why = "Cookie path is too long";
    if (why)
        web_type_error(w, "%s", why);
    return !why;
}

/**
 * Append a time in ms as an Expires attribute, clamped to the years 1970 to 9999.
 * @param b (Buf*)
 * @param ms (f64)
 * @return (void)
 */
static void put_expires(Buf* b, f64 ms) {
    static const char *const days[]          = {"Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed"},
                             *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    f64 t = CLAMP(ms, 0, 253402300799000.0) / 1000, day = floor(t / 86400),
        s = floor(t - day * 86400);
    i64 z = (i64)day + 719468, era = z / 146097, doe = z - era * 146097,
        yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365,
        doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    int d = (int)(doy - (153 * mp + 2) / 5 + 1), m = (int)(mp < 10 ? mp + 3 : mp - 9);
    i64 y = yoe + era * 400 + (m <= 2);
    buf_printf(b, "; Expires=%s, %02d %s %04lld %02d:%02d:%02d GMT", days[(i64)day % 7], d,
               months[m - 1], (long long)y, (int)s / 3600, (int)s / 60 % 60, (int)s % 60);
}

/**
 * Validate a cookie and store it as a Set-Cookie line; returns a promise, or throws.
 * @param w (WCall*)
 * @param c (New)
 * @return (JSValue)
 */
static JSValue put(WCall* w, New c) {
    if (!usable(w))
        return JS_EXCEPTION;
    c.name  = bare(c.name);
    c.value = bare(c.value);
    if (!name_value_ok(w, &c))
        return JS_EXCEPTION;
    Url u;
    Browser* b = page_browser(w->w->page);
    if (!b || !w->w->doc || page_sandboxed_origin(w->w->page) ||
        !url_parse(w->w->doc->url, NULL, &u))
        return web_fail(w, "SecurityError",
                        "Access to the CookieStore API is denied in this context.");
    if (!c.path.n)
        c.path = S("/");
    bool ok = scope_ok(w, &c, u.host);
    url_free(&u);
    if (!ok)
        return JS_EXCEPTION;
    Buf line = {0};
    buf_printf(&line, STR_FMT "=" STR_FMT "; Path=" STR_FMT "; Secure; SameSite=%s",
               STR_ARG(c.name), STR_ARG(c.value), STR_ARG(c.path), c.same_site);
    if (c.domain.p)
        buf_printf(&line, "; Domain=" STR_FMT, STR_ARG(c.domain));
    if (c.partitioned)
        buf_puts(&line, S("; Partitioned"));
    if (c.has_age)
        buf_printf(&line, "; Max-Age=%.0f", c.age);
    else if (c.has_expires)
        put_expires(&line, c.expires);
    web_cookies(w->w, NULL, buf_str(&line));
    web_cookies_changed(w->w);
    buf_free(&line);
    return web_resolved(w->w, JS_UNDEFINED);
}

WEB_OP(CookieStore, set) {
    New c = {.path = S("/"), .same_site = "Strict"};
    if (w->overload == 0) {
        c.name  = w->a[0].s;
        c.value = w->a[1].s;
        return put(w, c);
    }
    const WVal* d                 = w->a[0].dict;
    static const char* const ss[] = {"Strict", "Lax", "None"};
    c.name                        = d[WD_CookieInit_name].s;
    c.value                       = d[WD_CookieInit_value].s;
    if (d[WD_CookieInit_domain].kind != WT_UNDEF)
        c.domain = d[WD_CookieInit_domain].s;
    c.path        = d[WD_CookieInit_path].s;
    c.same_site   = ss[d[WD_CookieInit_sameSite].e];
    c.partitioned = d[WD_CookieInit_partitioned].b;
    if (d[WD_CookieInit_expires].kind != WT_UNDEF) {
        c.has_expires = true;
        c.expires     = d[WD_CookieInit_expires].d;
    }
    if (d[WD_CookieInit_maxAge].kind != WT_UNDEF) {
        if (c.has_expires)
            return web_type_error(w, "Only one of expires and maxAge can be given");
        c.has_age = true;
        c.age     = (f64)d[WD_CookieInit_maxAge].l;
    }
    return put(w, c);
}

WEB_OP(CookieStore, delete) {
    New c = {.path = S("/"), .value = S("deleted"), .same_site = "Strict", .has_expires = true};
    if (w->overload == 0)
        c.name = w->a[0].s;
    else {
        const WVal* d = w->a[0].dict;
        c.name        = d[WD_CookieStoreDeleteOptions_name].s;
        if (d[WD_CookieStoreDeleteOptions_domain].kind != WT_UNDEF)
            c.domain = d[WD_CookieStoreDeleteOptions_domain].s;
        c.path        = d[WD_CookieStoreDeleteOptions_path].s;
        c.partitioned = d[WD_CookieStoreDeleteOptions_partitioned].b;
    }
    return put(w, c);
}
