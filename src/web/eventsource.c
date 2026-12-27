#include "fetch.h"

enum { CONNECTING, OPEN, CLOSED };

enum { MAX_LINE = 64 << 20 };

typedef struct Es {
    WebTarget t;
    WebOp op;
    NetRequest* r;
    u8 state;
    bool cred, cr, started;
    f64 delay;
    u32 gen;
    Str url, last_id;
    Buf origin, line, data, type, id;
} Es;

/**
 * Mark the listeners of an EventSource.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void es_trace(JSTracer* t, void* p) { web_listeners_trace(t, &((WebTarget*)p)->ls); }

/**
 * Free the buffers and strings of a collected EventSource.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void es_free(JSRuntime* rt, void* p) {
    Es* x = p;
    web_listeners_free(&x->t.ls);
    free((char*)x->url.p);
    free((char*)x->last_id.p);
    buf_free(&x->origin);
    buf_free(&x->line);
    buf_free(&x->data);
    buf_free(&x->type);
    buf_free(&x->id);
}

WEB_CLASS(EventSource, .trace = es_trace, .finalize = es_free);
#define ES ((Es*)w->self)

/**
 * Close the connection because its realm goes away.
 * @param op (WebOp*)
 * @return (void)
 */
static void kill(WebOp* op) {
    Es* x = (Es*)((char*)op - offsetof(Es, op));
    if (x->r)
        web_fetch_cancel(op->w, x->r);
    x->r     = NULL;
    x->state = CLOSED;
    x->gen++;
}

/**
 * Close the connection and let the object be collected.
 * @param x (Es*)
 * @return (void)
 */
static void stop(Es* x) {
    NetRequest* r = x->r;
    x->r          = NULL;
    x->state      = CLOSED;
    x->gen++;
    if (r)
        web_fetch_cancel(x->op.w, r);
    web_op_remove(&x->op);
}

/**
 * HTML "fail the connection": close for good and fire error.
 * @param x (Es*)
 * @return (void)
 */
static void fail(Es* x) {
    JSValue self = SELF(x);
    stop(x);
    web_fire(x->op.w, self, S("error"), (EventInit){0});
    HOLD(self);
}

/**
 * End of an event block: take over the last event ID and fire the message, if any.
 * @param x (Es*)
 * @return (void)
 */
static void dispatch(Es* x) {
    Web* w = x->op.w;
    free((char*)x->last_id.p);
    Str id     = x->id.n ? buf_str(&x->id) : S("");
    x->last_id = (Str){str_dupz(id), id.n};
    if (!x->data.n) {
        x->type.n = 0;
        return;
    }
    Str d = buf_str(&x->data);
    d.n--;
    WebEvent* e = web_event_new(w, WI_MessageEvent, x->type.n ? buf_str(&x->type) : S("message"),
                                (EventInit){0});
    Buf t       = {0};
    web_decode_utf8(d, &t);
    web_event_set(e, "data", web_str(w, t.n ? buf_str(&t) : S("")));
    web_event_set(e, "origin", web_str(w, buf_str(&x->origin)));
    web_event_set(e, "lastEventId", web_str(w, x->last_id));
    web_event_set(e, "ports", web_frozen(w, js_array(w->cx, NULL, 0)));
    web_event_set(e, "source", JS_NULL);
    buf_free(&t);
    x->data.n = x->type.n = 0;
    web_dispatch(w, SELF(x), e);
}

/**
 * Process one line of the stream, without its line end.
 * @param x (Es*)
 * @param l (Str)
 * @return (void)
 */
static void line(Es* x, Str l) {
    if (!l.n) {
        dispatch(x);
        return;
    }
    ptrdiff_t c = str_find_ch(l, ':');
    if (!c)
        return;
    Str f = c < 0 ? l : str_sub(l, 0, (size_t)c),
        v = c < 0 ? S("") : str_sub(l, (size_t)c + 1, l.n);
    if (v.n && v.p[0] == ' ')
        v = str_sub(v, 1, v.n);
    if (str_eq(f, S("event"))) {
        x->type.n = 0;
        web_decode_utf8_keep(v, &x->type);
    } else if (str_eq(f, S("data"))) {
        if (x->data.n + v.n > MAX_LINE)
            return;
        buf_puts(&x->data, v);
        buf_putc(&x->data, '\n');
    } else if (str_eq(f, S("id"))) {
        if (v.n && memchr(v.p, 0, v.n))
            return;
        x->id.n = 0;
        web_decode_utf8_keep(v, &x->id);
    } else if (str_eq(f, S("retry")) && v.n) {
        f64 n = 0;
        for (size_t i = 0; i < v.n; i++) {
            if (!ch_digit(v.p[i]))
                return;
            n = n * 10 + (v.p[i] - '0');
        }
        x->delay = MIN(n, 1e9);
    }
}

/**
 * Check status and MIME type of the response, then open or fail the connection.
 * @param ud (void*)
 * @param n (const NetResponse*)
 * @return (void)
 */
static void on_headers(void* ud, const NetResponse* n) {
    Es* x  = ud;
    Web* w = x->op.w;
    MimeType m;
    bool ok = n->status == 200 && headers_extract_mime(&n->headers, &m);
    if (ok) {
        ok = str_eq(m.essence, S("text/event-stream"));
        mime_free(&m);
    }
    web_enter(w);
    if (!ok)
        fail(x);
    else {
        x->origin.n = 0;
        url_origin(&n->url, &x->origin);
        x->state   = OPEN;
        x->started = x->cr = false;
        web_fire(w, SELF(x), S("open"), (EventInit){0});
    }
    web_leave(w);
}

/**
 * Split received bytes into lines, which may span chunks, and process them.
 * @param ud (void*)
 * @param s (Str)
 * @return (void)
 */
static void on_data(void* ud, Str s) {
    Es* x        = ud;
    Web* w       = x->op.w;
    JSValue self = SELF(x);
    u32 gen      = x->gen;
    web_enter(w);
    while (s.n && gen == x->gen) {
        if (x->cr && s.p[0] == '\n') {
            s     = str_sub(s, 1, s.n);
            x->cr = false;
            continue;
        }
        x->cr    = false;
        size_t i = 0;
        while (i < s.n && s.p[i] != '\n' && s.p[i] != '\r')
            i++;
        if (x->line.n + i > MAX_LINE) {
            fail(x);
            break;
        }
        buf_put(&x->line, s.p, i);
        if (i == s.n)
            break;
        x->cr   = s.p[i] == '\r';
        s       = str_sub(s, i + 1, s.n);
        Buf l   = x->line;
        x->line = (Buf){0};
        Str t   = l.n ? buf_str(&l) : S("");
        if (!x->started && t.n >= 3 && !memcmp(t.p, "\xEF\xBB\xBF", 3))
            t = str_sub(t, 3, t.n);
        x->started = true;
        line(x, t);
        buf_free(&l);
    }
    web_leave(w);
    HOLD(self);
}

static void connect_to(Web* w, Es* x);

/**
 * Task after the reconnection delay: connect, unless something happened meanwhile.
 * @param w (Web*)
 * @param v (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void again(Web* w, JSValue v, void* ud) {
    Es* x = OP(v);
    if (x->gen == (u32)(uintptr_t)ud && x->state == CONNECTING)
        connect_to(w, x);
}

/**
 * Reconnect after the stream ended or broke; fail when the request itself was refused.
 * @param ud (void*)
 * @param err (const char*)
 * @return (void)
 */
static void on_done(void* ud, const char* err) {
    Es* x  = ud;
    Web* w = x->op.w;
    x->r   = NULL;
    if (x->state == CLOSED)
        return;
    JSValue self = SELF(x);
    web_enter(w);
    if (err && x->state == CONNECTING &&
        (str_starts(str_c(err), S("cors")) || str_starts(str_c(err), S("blocked")) ||
         str_starts(str_c(err), S("url"))))
        fail(x);
    else {
        x->state  = CONNECTING;
        x->line.n = x->data.n = x->type.n = 0;
        u32 gen                           = ++x->gen;
        web_fire(w, self, S("error"), (EventInit){0});
        if (gen == x->gen && x->state == CONNECTING)
            web_post_task(w, again, self, (void*)(uintptr_t)gen, x->delay);
    }
    web_leave(w);
    HOLD(self);
}

/**
 * Task: fail a connection that could not be started.
 * @param w (Web*)
 * @param v (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void refused(Web* w, JSValue v, void* ud) {
    Es* x = OP(v);
    if (x->state != CLOSED)
        fail(x);
}

/**
 * Send the request, with the last event ID when there is one.
 * @param w (Web*)
 * @param x (Es*)
 * @return (void)
 */
static void connect_to(Web* w, Es* x) {
    Headers h = {0};
    headers_add(&h, S("Accept"), S("text/event-stream"));
    if (x->last_id.n)
        headers_add(&h, S("Last-Event-ID"), x->last_id);
    x->id.n = 0;
    buf_puts(&x->id, x->last_id);
    NetFetch f      = {.method   = S("GET"),
                       .url      = x->url,
                       .headers  = &h,
                       .mode     = MODE_CORS,
                       .cred     = x->cred ? CRED_INCLUDE : CRED_SAME_ORIGIN,
                       .cache    = CACHE_NO_STORE,
                       .priority = -1};
    NetCallbacks cb = {.ud = x, .headers = on_headers, .data = on_data, .done = on_done};
    x->r            = web_fetch(w, &f, &cb);
    if (!x->r)
        web_post_task(w, refused, SELF(x), NULL, 0);
    headers_free(&h);
}

WEB_CTOR(EventSource) {
    Url u;
    Buf full  = {0};
    bool good = w->w->doc ? web_resolve_url(w->w->doc, w->a[0].s, &full) &&
                                url_parse(buf_str(&full), NULL, &u)
                          : web_url_parse(w->w, w->a[0].s, &u);
    buf_free(&full);
    if (!good)
        return web_fail(w, "SyntaxError",
                        "Cannot open an EventSource to '" STR_FMT "'. The URL is invalid.",
                        STR_ARG(w->a[0].s));
    Es* x = web_obj_new_ctor(w, sizeof *x);
    if (!x) {
        url_free(&u);
        return JS_EXCEPTION;
    }
    JSValue v  = SELF(x);
    x->url     = (Str){str_dupz(u.href), u.href.n};
    x->last_id = (Str){str_dupz(S("")), 0};
    x->delay   = 3000;
    x->cred    = w->a[1].dict[WD_EventSourceInit_withCredentials].b;
    url_free(&u);
    web_op_add(w->w, &x->op, v, kill);
    connect_to(w->w, x);
    return v;
}

WEB_GET(EventSource, url) { return web_str(w->w, ES->url); }

WEB_GET(EventSource, withCredentials) { return js_bool(ES->cred); }

WEB_GET(EventSource, readyState) { return js_int(ES->state); }

WEB_OP(EventSource, close) {
    if (ES->state != CLOSED)
        stop(ES);
    return JS_UNDEFINED;
}
