#include "http.h"
#include <math.h>

enum { HEADERS_MAX = 2000 };

/**
 * Find a request that is under way.
 * @param n (Net*)
 * @param id (u64)
 * @return (NetRequest*) or NULL
 */
static NetRequest* find(Net* n, u64 id) {
    NetRequest* r = n->live;
    while (id && r && r->id != id)
        r = r->next;
    return id ? r : NULL;
}

/**
 * Queue an event for a request.
 * @param r (NetRequest*)
 * @param e (Event)
 * @return (void)
 */
static void queue(NetRequest* r, Event e) {
    Event* p = xmalloc(sizeof *p);
    *p       = e;
    p->r     = r;
    post_event(r->net, p);
}

/**
 * Look up a blob: address.
 * @param n (Net*)
 * @param url (Str)
 * @param body (Buf*)
 * @param type (Buf*)
 * @return (bool)
 */
bool net_blob(Net* n, Str url, Buf* body, Buf* type) {
    const ptrdiff_t hash = str_find_ch(url, '#');
    return n->blob_fn &&
           n->blob_fn(n->blob_ud, hash < 0 ? url : str_sub(url, 0, (size_t)hash), body, type);
}

/**
 * Answer a request for a blob: address, which only this process knows.
 * @param n (Net*)
 * @param r (NetRequest*)
 * @param url (Str)
 * @return (void)
 */
static void answer_blob(Net* n, NetRequest* r, Str url) {
    Buf body = {0}, type = {0};
    if (!net_blob(n, url, &body, &type)) {
        net_feed_done(n, r->id, S("blob: there is nothing at this address"));
    } else {
        char length[32];
        NetResponse a = {.status = 200, .raw_status = 200, .type = RESP_BASIC, .protocol = ""};
        snprintf(length, sizeof length, "%zu", body.n);
        a.status_text = str_own(S("OK"));
        url_parse(url, NULL, &a.url);
        url_parse(url, NULL, &a.raw_url);
        for (int i = 0; i < 2; i++) {
            Headers* h = i ? &a.raw_headers : &a.headers;
            headers_add(h, S("Content-Type"), buf_str(&type));
            headers_add(h, S("Content-Length"), str_c(length));
        }
        net_feed_headers(n, r->id, &a);
        net_feed_data(n, r->id, buf_str(&body));
        net_feed_done(n, r->id, S(""));
    }
    buf_free(&body);
    buf_free(&type);
}

/**
 * Pass a new request on.
 * @param n (Net*)
 * @param r (NetRequest*)
 * @param f (const NetFetch*)
 * @return (void)
 */
void away_fetch(Net* n, NetRequest* r, const NetFetch* f) {
    r->id = ++n->away_ids;
    if (str_starts(f->url, S("blob:")))
        answer_blob(n, r, f->url);
    else
        n->away->fetch(n->away->ud, r->id, f);
}

/**
 * Do with a command what the network thread does.
 * @param n (Net*)
 * @param c (Cmd)
 * @return (void)
 */
void away_cmd(Net* n, Cmd c) {
    if (c.type == CMD_CANCEL) {
        if (c.r->id) {
            n->away->cancel(n->away->ud, c.r->id);
            req_unref(c.r);
        }
        req_unref(c.r);
    } else if (c.w) {
        ws_away(n, &c);
        if (c.type == CMD_WS_FREE)
            ws_unref(c.w);
        ws_unref(c.w);
    }
    buf_free(&c.data);
}

/**
 * Take in the head of a response.
 * @param n (Net*)
 * @param id (u64)
 * @param r (NetResponse*) emptied
 * @return (void)
 */
void net_feed_headers(Net* n, u64 id, NetResponse* r) {
    NetRequest* to = find(n, id);
    if (to) {
        NetResponse* own = xmalloc(sizeof *own);
        *own             = *r;
        queue(to, (Event){.type = EV_HEADERS, .resp = own});
    } else {
        net_response_clear(r);
    }
    *r = (NetResponse){0};
}

/**
 * Take in a part of a body.
 * @param n (Net*)
 * @param id (u64)
 * @param chunk (Str)
 * @return (void)
 */
void net_feed_data(Net* n, u64 id, Str chunk) {
    NetRequest* to = find(n, id);
    if (to && chunk.n)
        post_data(to, chunk);
}

/**
 * Take in how much of a request has been sent.
 * @param n (Net*)
 * @param id (u64)
 * @param sent (u64)
 * @param total (u64)
 * @return (void)
 */
void net_feed_sent(Net* n, u64 id, u64 sent, u64 total) {
    NetRequest* to = find(n, id);
    if (to)
        queue(to, (Event){.type = EV_SENT, .a = sent, .b = total});
}

/**
 * Take in the end of a request.
 * @param n (Net*)
 * @param id (u64)
 * @param error (Str)
 * @return (void)
 */
void net_feed_done(Net* n, u64 id, Str error) {
    NetRequest* to = find(n, id);
    if (!to)
        return;
    queue(to, (Event){.type = EV_DONE, .text = error.n ? str_dupz(error) : NULL, .t = now_ms()});
    to->id = 0;
    req_unref(to);
}

/**
 * Free what a response holds.
 * @param r (NetResponse*)
 * @return (void)
 */
void net_response_clear(NetResponse* r) {
    str_free(&r->status_text);
    headers_free(&r->headers);
    headers_free(&r->raw_headers);
    url_free(&r->url);
    url_free(&r->raw_url);
    str_free(&r->raw_via);
    *r = (NetResponse){0};
}

/**
 * Tell whether an engine has to know a header of a response that no script of the page may read.
 * @param name (Str)
 * @return (bool)
 */
static bool for_loaders(Str name) {
    static const char* const names[] = {"accept-ranges",       "access-control-allow-origin",
                                        "content-encoding",    "content-length",
                                        "content-range",       "content-type",
                                        "timing-allow-origin", "x-content-type-options"};
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (str_ieq(name, str_c(names[i])))
            return true;
    return false;
}

/**
 * Append headers, without cookies.
 * @param h (const Headers*)
 * @param all (bool) false: only those the engine loads by
 * @param out (Buf*)
 * @return (void)
 */
static void put_headers(const Headers* h, bool all, Buf* out) {
    Buf b = {0};
    u32 n = 0;
    for (size_t i = 0; i < h->n && n < HEADERS_MAX; i++) {
        const Str name = h->p[i].name;
        if (str_ieq(name, S("set-cookie")) || str_ieq(name, S("set-cookie2")) ||
            (!all && !for_loaders(name)))
            continue;
        ser_str(&b, name);
        ser_str(&b, h->p[i].value);
        n++;
    }
    ser_u32(out, n);
    buf_puts(out, buf_str(&b));
    buf_free(&b);
}

/**
 * Append a response as bytes.
 * @param r (const NetResponse*)
 * @param full (bool)
 * @param out (Buf*)
 * @return (void)
 */
void net_response_put(const NetResponse* r, bool full, Buf* out) {
    const u32 flags = r->redirected | r->from_cache << 1 | r->raw_crossed << 2 | r->raw_mixed << 3 |
                      r->raw_redirected << 4 | r->raw_served << 5;
    ser_u32(out, (u32)r->status);
    ser_u32(out, (u32)r->raw_status);
    ser_u32(out, r->type);
    ser_u32(out, flags);
    ser_f64(out, r->t_start);
    ser_f64(out, r->t_headers);
    ser_str(out, r->status_text);
    ser_str(out, r->url.href);
    ser_str(out, r->raw_url.href);
    ser_str(out, r->raw_via);
    ser_str(out, r->protocol ? str_c(r->protocol) : S(""));
    put_headers(&r->headers, true, out);
    put_headers(&r->raw_headers, full, out);
}

/**
 * Read headers.
 * @param r (Reader*)
 * @param h (Headers*)
 * @return (void)
 */
static void get_headers(Reader* r, Headers* h) {
    const u32 n = rd_u32(r);
    r->bad |= n > HEADERS_MAX;
    for (u32 i = 0; i < n && !r->bad; i++) {
        const Str name = rd_str(r), value = rd_str(r);
        if (!r->bad)
            headers_add(h, name, value);
    }
}

/**
 * Read a URL, which may be empty.
 * @param r (Reader*)
 * @param u (Url*)
 * @return (void)
 */
static void get_url(Reader* r, Url* u) {
    const Str s = rd_str(r);
    if (!r->bad && s.n)
        r->bad = !url_parse(s, NULL, u);
}

/**
 * Read a response; false, and an empty one, when it is damaged.
 * @param bytes (Str)
 * @param out (NetResponse*)
 * @return (bool)
 */
bool net_response_get(Str bytes, NetResponse* out) {
    static const char* const protocols[] = {"", "http/1.0", "http/1.1", "h2", "h3"};
    Reader r                             = {.s = bytes};
    *out                                 = (NetResponse){.protocol = ""};
    const u32 status = rd_u32(&r), raw_status = rd_u32(&r), type = rd_u32(&r), flags = rd_u32(&r);
    out->status         = (int)MIN(status, 999);
    out->raw_status     = (int)MIN(raw_status, 999);
    out->type           = (RespType)MIN(type, RESP_ERROR);
    out->redirected     = flags & 1;
    out->from_cache     = flags >> 1 & 1;
    out->raw_crossed    = flags >> 2 & 1;
    out->raw_mixed      = flags >> 3 & 1;
    out->raw_redirected = flags >> 4 & 1;
    out->raw_served     = flags >> 5 & 1;
    out->t_start        = rd_f64(&r);
    out->t_headers      = rd_f64(&r);
    out->status_text    = str_own(rd_str(&r));
    get_url(&r, &out->url);
    get_url(&r, &out->raw_url);
    out->raw_via       = str_own(rd_str(&r));
    const Str protocol = rd_str(&r);
    for (size_t i = 0; i < ARRAY_LEN(protocols); i++)
        if (str_eq(protocol, str_c(protocols[i])))
            out->protocol = protocols[i];
    get_headers(&r, &out->headers);
    get_headers(&r, &out->raw_headers);
    if (!r.bad)
        return true;
    net_response_clear(out);
    return false;
}

/**
 * Tell whether another process has the network, the cookies and the store.
 * @param n (const Net*)
 * @return (bool)
 */
bool net_is_elsewhere(const Net* n) { return n && n->away; }
