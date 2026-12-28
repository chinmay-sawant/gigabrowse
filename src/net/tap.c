#include "http.h"

struct TapNote {
    u64 id;
    u32 from;
    int hops;
    bool started, ask_done, ask_body, held;
    ReqMode mode;
    Url url;
    Str method, dest, origin, top;
    NetSieve sieve;
};

/**
 * Set the function that decides about requests; NULL ends that.
 * @param n (Net*)
 * @param fn (void (*)(void*, NetTap*))
 * @param ud (void*)
 * @return (void)
 */
void net_set_tap(Net* n, void (*fn)(void*, NetTap*), void* ud) {
    n->tap_fn = fn;
    n->tap_ud = ud;
}

/**
 * Set the function that has the files of extensions; it runs on the thread that calls net_fetch.
 * @param n (Net*)
 * @param fn (NetFiles) false: there is no such file for who asks
 * @param ud (void*)
 * @return (void)
 */
void net_set_files(Net* n, NetFiles fn, void* ud) {
    n->files_fn = fn;
    n->files_ud = ud;
}

/**
 * Add a change of headers.
 * @param e (HeaderEdits*)
 * @param op (HeaderOp)
 * @param name (Str)
 * @param value (Str)
 * @return (void)
 */
void header_edit(HeaderEdits* e, HeaderOp op, Str name, Str value) {
    value = http_trim(value);
    if (header_name_ok(name) && header_value_ok(value) && !request_header_stripped(name))
        vec_push(e, (HeaderEdit){op, str_own(name), str_own(value)});
}

/**
 * Carry out changes of headers in the order they were asked for.
 * @param h (Headers*)
 * @param e (const HeaderEdits*)
 * @return (void)
 */
void header_edits_apply(Headers* h, const HeaderEdits* e) {
    for (size_t i = 0; i < e->n; i++)
        if (e->p[i].op == HEADER_APPEND)
            headers_add(h, e->p[i].name, e->p[i].value);
        else {
            headers_del(h, e->p[i].name);
            if (e->p[i].op == HEADER_SET)
                headers_add(h, e->p[i].name, e->p[i].value);
        }
}

/**
 * Free a list of header changes.
 * @param e (HeaderEdits*)
 * @return (void)
 */
static void edits_free(HeaderEdits* e) {
    for (size_t i = 0; i < e->n; i++) {
        str_free(&e->p[i].name);
        str_free(&e->p[i].value);
    }
    vec_free(e);
}

/**
 * Free a verdict; NULL is allowed.
 * @param v (Verdict*)
 * @return (void)
 */
void verdict_free(Verdict* v) {
    if (!v)
        return;
    buf_free(&v->to);
    buf_free(&v->body);
    buf_free(&v->reason);
    buf_free(&v->method);
    buf_free(&v->post);
    headers_free(&v->h);
    edits_free(&v->send);
    edits_free(&v->answer);
    free(v);
}

/**
 * Tell whether an address belongs to an extension.
 * @param u (const Url*)
 * @return (bool)
 */
bool url_is_extension(const Url* u) { return str_eq(u->scheme, S("chrome-extension")); }

/**
 * Look up a file of an extension for a verdict, whose found, body and h say what came of it.
 * @param n (Net*)
 * @param u (const Url*)
 * @param origin (Str)
 * @param top (Str)
 * @param v (Verdict*)
 * @return (void)
 */
static void look_up(Net* n, const Url* u, Str origin, Str top, Verdict* v) {
    v->local = url_is_extension(u);
    v->found = v->local && n->files_fn && n->files_fn(n->files_ud, u, origin, top, &v->body, &v->h);
}

/**
 * Look up a file of an extension that is asked for by its address; NULL for other addresses.
 * @param n (Net*)
 * @param u (const Url*)
 * @param f (const NetFetch*)
 * @return (Verdict*)
 */
Verdict* tap_local(Net* n, const Url* u, const NetFetch* f) {
    if (!url_is_extension(u))
        return NULL;
    Verdict* v = xcalloc(1, sizeof *v);
    look_up(n, u, f->origin, f->top_origin, v);
    return v;
}

/**
 * Put the answers of the host about an address into a verdict.
 * @param n (Net*)
 * @param q (NetTap*) its lists are taken over
 * @param note (struct TapNote*)
 * @return (Verdict*)
 */
static Verdict* verdict_of(Net* n, NetTap* q, struct TapNote* note) {
    Verdict* v = xcalloc(1, sizeof *v);
    *v         = (Verdict){.cancel  = q->cancel,
                           .granted = q->granted,
                           .ask     = q->ask_answer,
                           .sent    = q->ask_body,
                           .to      = q->to,
                           .send    = q->send,
                           .answer  = q->answer};
    note->ask_done |= q->ask_done;
    note->ask_body |= q->ask_body;
    note->held = v->hold =
        q->hold && (q->stage == TAP_SEND || q->stage == TAP_ANSWER) && !q->cancel;
    Url u;
    bool goes = v->to.n && !v->cancel && url_parse(buf_str(&v->to), NULL, &u);
    if (goes && str_eq(u.scheme, S("file"))) {
        url_free(&u);
        goes = false;
    }
    if (goes) {
        look_up(n, &u, note->origin, note->top, v);
        if (v->local)
            v->found = v->found ||
                       (n->files_fn && n->files_fn(n->files_ud, &u, S(""), S(""), &v->body, &v->h));
        url_free(&note->url);
        note->url = u;
    } else
        v->to.n = 0;
    return v;
}

/**
 * Take over what changes the body of an answer, in place of what an address before had.
 * @param g (struct TapNote*)
 * @param s (NetSieve) put NULL: nothing does
 * @return (void)
 */
static void sieve_set(struct TapNote* g, NetSieve s) {
    if (g->sieve.free)
        g->sieve.free(g->sieve.ud);
    g->sieve = s;
}

/**
 * Tell whether the body of an answer is changed on its way to the caller.
 * @param r (const NetRequest*)
 * @return (bool)
 */
bool tap_sieves(const NetRequest* r) { return r->note && r->note->sieve.put; }

/**
 * Return which page a request is from.
 * @param r (const NetRequest*) with a note
 * @return (u32) page_serial
 */
u32 tap_from(const NetRequest* r) { return r->note->from; }

/**
 * Pass a piece of a body through the sieve of its request.
 * @param r (NetRequest*) one that tap_sieves
 * @param in (Str)
 * @param end (bool)
 * @param out (Buf*)
 * @return (void)
 */
void tap_sieve(NetRequest* r, Str in, bool end, Buf* out) {
    r->note->sieve.put(r->note->sieve.ud, in, end, out);
}

/**
 * Ask the host about a request that is about to start; NULL when nobody has a say in it.
 * @param r (NetRequest*) gets the note for later
 * @param f (const NetFetch*)
 * @return (Verdict*)
 */
Verdict* tap_start(NetRequest* r, const NetFetch* f) {
    Net* n = r->net;
    Url u;
    if (!n->tap_fn || f->withheld || !url_parse(f->url, NULL, &u))
        return NULL;
    if (!url_is_http(&u)) {
        url_free(&u);
        return NULL;
    }
    const Str method  = f->method.n ? f->method : S("GET");
    struct TapNote* g = r->note = xcalloc(1, sizeof *g);
    *g                          = (struct TapNote){.id     = ++n->tap_seq,
                                                   .from   = f->from,
                                                   .mode   = f->mode,
                                                   .url    = u,
                                                   .method = str_own(method),
                                                   .dest   = str_own(f->dest),
                                                   .origin = str_own(f->origin),
                                                   .top    = str_own(f->top_origin)};
    NetTap q                    = {.stage   = TAP_SEND,
                                   .id      = g->id,
                                   .from    = g->from,
                                   .mode    = g->mode,
                                   .url     = &g->url,
                                   .method  = g->method,
                                   .dest    = g->dest,
                                   .origin  = g->origin,
                                   .top     = g->top,
                                   .headers = f->headers,
                                   .body    = f->body};
    Buf referrer                = {0};
    if (f->referrer.n)
        referrer_compute(f->referrer, f->referrer_policy, &g->url, &referrer);
    q.referrer = buf_str(&referrer);
    n->tap_fn(n->tap_ud, &q);
    buf_free(&referrer);
    sieve_set(g, q.sieve);
    return verdict_of(n, &q, g);
}

/**
 * Free the note of a request; NULL is allowed.
 * @param g (struct TapNote*)
 * @return (void)
 */
void tap_note_free(struct TapNote* g) {
    if (!g)
        return;
    sieve_set(g, (NetSieve){0});
    url_free(&g->url);
    str_free(&g->method);
    str_free(&g->dest);
    str_free(&g->origin);
    str_free(&g->top);
    free(g);
}

/**
 * Fill in a question from the note of a request.
 * @param g (const struct TapNote*)
 * @param stage (TapStage)
 * @param resp (const NetResponse*) or NULL
 * @return (NetTap)
 */
static NetTap question(const struct TapNote* g, TapStage stage, const NetResponse* resp) {
    return (NetTap){.stage       = stage,
                    .id          = g->id,
                    .from        = g->from,
                    .hops        = g->hops,
                    .mode        = g->mode,
                    .url         = &g->url,
                    .method      = g->method,
                    .dest        = g->dest,
                    .origin      = g->origin,
                    .top         = g->top,
                    .status_text = resp ? resp->status_text : (Str){0},
                    .headers     = resp ? &resp->raw_headers : NULL,
                    .sent        = resp && resp->raw_sent.n ? &resp->raw_sent : NULL,
                    .status      = resp ? resp->raw_status : 0,
                    .proxy       = resp ? resp->raw_proxy : NULL,
                    .protocol    = resp ? resp->protocol : NULL,
                    .cached      = resp && resp->from_cache};
}

/**
 * Main thread: answer a fetch that waits, at a redirect (the event has the new address and method)
 * or with its response head.
 * @param e (Event*)
 * @return (void)
 */
void tap_asked(Event* e) {
    NetRequest* r     = e->r;
    Net* n            = r->net;
    struct TapNote* g = r->note;
    const bool moved  = e->data.n > 0;
    if (moved && n->tap_fn) {
        NetTap q = question(g, TAP_REDIRECT, e->resp);
        q.next   = buf_str(&e->data);
        n->tap_fn(n->tap_ud, &q);
    }
    Url u;
    if (moved && url_parse(buf_str(&e->data), NULL, &u)) {
        url_free(&g->url);
        g->url = u;
        g->hops++;
        str_free(&g->method);
        g->method = str_own(str_c(e->text));
    }
    NetTap q = question(g, moved ? TAP_SEND : TAP_ANSWER, moved ? NULL : e->resp);
    if (n->tap_fn)
        n->tap_fn(n->tap_ud, &q);
    if (moved)
        sieve_set(g, q.sieve);
    atomic_fetch_add(&r->refs, 1);
    post_cmd(n, (Cmd){.type = CMD_VERDICT, .r = r, .verdict = verdict_of(n, &q, g)});
}

/**
 * Main thread: tell the host what became of a request it wanted to hear about.
 * @param r (NetRequest*)
 * @param error (const char*) NULL: success, or the answer has only begun
 * @param over (bool)
 * @return (void)
 */
void tap_tell(NetRequest* r, const char* error, bool over) {
    struct TapNote* g = r->note;
    if (!g || !g->ask_done || !r->net->tap_fn)
        return;
    NetTap q = question(g, over ? TAP_DONE : TAP_STARTED, r->resp);
    q.error  = error;
    r->net->tap_fn(r->net->tap_ud, &q);
    verdict_free(verdict_of(r->net, &q, g));
}

/**
 * Main thread: show the host a part of a body that it wanted to see.
 * @param r (NetRequest*)
 * @param chunk (Str)
 * @return (void)
 */
void tap_data(NetRequest* r, Str chunk) {
    struct TapNote* g = r->note;
    if (!g || !g->ask_body || !r->net->tap_fn)
        return;
    NetTap q = question(g, TAP_DATA, r->resp);
    q.chunk  = chunk;
    r->net->tap_fn(r->net->tap_ud, &q);
}

/**
 * Main thread: send a request on that waits, with what was decided about it in the end.
 * @param r (NetRequest*) that is held
 * @param q (NetTap*) its lists are taken
 * @param fill (const NetFill*) or NULL
 * @return (void)
 */
static void go_on(NetRequest* r, NetTap* q, const NetFill* fill) {
    q->hold    = false;
    Verdict* v = verdict_of(r->net, q, r->note);
    buf_puts(&v->method, q->other);
    v->posts = q->posts;
    v->again = q->again;
    if (q->posts)
        buf_puts(&v->post, q->body);
    if (fill) {
        v->fill = fill->status;
        buf_puts(&v->reason, fill->reason);
        buf_puts(&v->body, fill->body);
        for (size_t i = 0; fill->headers && i < fill->headers->n; i++)
            headers_add(&v->h, fill->headers->p[i].name, fill->headers->p[i].value);
    }
    atomic_fetch_add(&r->refs, 1);
    post_cmd(r->net, (Cmd){.type = CMD_VERDICT, .r = r, .verdict = v});
}

/**
 * Main thread: let a request that is held go on, or answer it.
 * @param n (Net*)
 * @param id (u64) NetTap.id
 * @param q (NetTap*) what was decided; its lists are taken
 * @param fill (const NetFill*) or NULL
 * @return (bool) false when no such request waits
 */
bool net_tap_go(Net* n, u64 id, NetTap* q, const NetFill* fill) {
    for (NetRequest* r = n->live; r; r = r->next)
        if (r->note && r->note->id == id && r->note->held) {
            go_on(r, q, fill);
            return true;
        }
    return false;
}

/**
 * Main thread: let a request go on as it is if it is held, as the caller blocks until it is done.
 * @param r (NetRequest*)
 * @return (void)
 */
void tap_hurry(NetRequest* r) {
    NetTap q = {.stage = TAP_SEND};
    if (r->note && r->note->held)
        go_on(r, &q, NULL);
}
