#include "internal.h"

struct Preload {
    View* v;
    Str url, dest;
    ReqMode mode;
    CredMode cred;
    Req* q;
    bool done;
    Str err, type, final;
    int status;
    bool nosniff;
    Buf body;
    NetResponse* resp;
    VEC(Req*) waiting;
    Element* el;
};

#define MAX_PRELOADS 256
#define SCAN_AHEAD (1u << 20)
#define HAND_OUT_MS 8.0

/**
 * Append copies of all headers.
 * @param from (const Headers*)
 * @param to (Headers*)
 * @return (void)
 */
static void headers_copy(const Headers* from, Headers* to) {
    for (size_t i = 0; i < from->n; i++)
        headers_add(to, from->p[i].name, from->p[i].value);
}

/**
 * Copy a response head; free it with resp_free.
 * @param r (const NetResponse*)
 * @return (NetResponse*)
 */
NetResponse* resp_copy(const NetResponse* r) {
    NetResponse* c = xcalloc(1, sizeof *c);
    *c             = *r;
    c->status_text = own(r->status_text);
    c->url = c->raw_url = (Url){0};
    c->headers = c->raw_headers = (Headers){0};
    if (r->url.href.p)
        url_copy(&r->url, &c->url);
    if (r->raw_url.href.p)
        url_copy(&r->raw_url, &c->raw_url);
    headers_copy(&r->headers, &c->headers);
    headers_copy(&r->raw_headers, &c->raw_headers);
    return c;
}

/**
 * Free a copy made by resp_copy; NULL is allowed.
 * @param r (NetResponse*)
 * @return (void)
 */
void resp_free(NetResponse* r) {
    if (!r)
        return;
    drop_own(&r->status_text);
    url_free(&r->url);
    url_free(&r->raw_url);
    headers_free(&r->headers);
    headers_free(&r->raw_headers);
    free(r);
}

/**
 * Forget a preload: cancel its request and free the answer.
 * @param v (View*)
 * @param p (Preload*)
 * @return (void)
 */
static void drop(View* v, Preload* p) {
    for (size_t i = 0; i < v->preloads.n; i++)
        if (v->preloads.p[i] == p) {
            vec_remove(&v->preloads, i);
            break;
        }
    if (p->q) {
        Req* q = p->q;
        p->q   = NULL;
        req_cancel(q);
    }
    if (p->el)
        p->el->n.pins--;
    drop_own(&p->url);
    drop_own(&p->dest);
    drop_own(&p->err);
    drop_own(&p->type);
    drop_own(&p->final);
    resp_free(p->resp);
    buf_free(&p->body);
    vec_free(&p->waiting);
    free(p);
}

/**
 * Free all preloads of a document.
 * @param v (View*)
 * @return (void)
 */
void preloads_free(View* v) {
    while (v->preloads.n)
        drop(v, vec_last(&v->preloads));
    vec_free(&v->preloads);
}

/**
 * Return a URL without its fragment; data: URLs stay whole.
 * @param u (Str)
 * @return (Str)
 */
static Str no_hash(Str u) {
    ptrdiff_t h = str_starts(u, S("data:")) ? -1 : str_find_ch(u, '#');
    return h < 0 ? u : str_sub(u, 0, (size_t)h);
}

/**
 * Return the preload for the same URL, destination and modes, or NULL.
 * @param v (View*)
 * @param url (Str)
 * @param dest (Str)
 * @param mode (ReqMode)
 * @param cred (CredMode)
 * @return (Preload*)
 */
static Preload* find(View* v, Str url, Str dest, ReqMode mode, CredMode cred) {
    url = no_hash(url);
    for (size_t i = 0; i < v->preloads.n; i++) {
        Preload* p = v->preloads.p[i];
        if (p->mode == mode && p->cred == cred && str_eq(p->url, url) && str_eq(p->dest, dest))
            return p;
    }
    return NULL;
}

/**
 * Keep the answer of a preload, fire load or error at its element and wake who waits.
 * @param q (Req*)
 * @param err (const char*)
 * @return (void)
 */
static void pre_done(Req* q, const char* err) {
    Preload* p = q->ud;
    View* v    = p->v;
    p->q       = NULL;
    p->done    = true;
    p->err     = own(str_c(err));
    p->status  = q->status;
    p->nosniff = q->nosniff;
    p->body    = q->body;
    q->body    = (Buf){0};
    p->type    = q->type;
    q->type    = (Str){0};
    p->final   = q->url;
    q->url     = (Str){0};
    p->resp    = q->resp;
    q->resp    = NULL;
    if (live(v) && p->el)
        view_fire(v, p->el, req_ok(q, err) ? "load" : "error");
    v->preload_due |= p->waiting.n > 0;
}

/**
 * Request a preload unless there is one like it; el, which may be NULL, gets the events.
 * @param v (View*)
 * @param o (const ReqOpts*)
 * @param el (Element*)
 * @return (void)
 */
static void start(View* v, const ReqOpts* o, Element* el) {
    if (v->preloads.n >= MAX_PRELOADS || find(v, o->url, o->dest, o->mode, o->cred))
        return;
    Preload* p = xcalloc(1, sizeof *p);
    *p         = (Preload){.v    = v,
                           .url  = own(no_hash(o->url)),
                           .dest = own(o->dest),
                           .mode = o->mode,
                           .cred = o->cred,
                           .el   = el};
    if (el)
        el->n.pins++;
    vec_push(&v->preloads, p);
    ReqOpts q = *o;
    q.url     = p->url;
    q.keep    = true;
    p->q      = req_start(v, &q, pre_done, p);
}

/**
 * q is about to go out as f: is the answer already here, or on its way?
 * @param v (View*)
 * @param q (Req*)
 * @param f (const NetFetch*)
 * @return (bool)
 */
bool preload_take(View* v, Req* q, const NetFetch* f) {
    if (!v->preloads.n || !str_eq(f->method, S("GET")) || (f->headers && f->headers->n) ||
        (f->cache != CACHE_DEFAULT && f->cache != CACHE_FORCE) || f->redirect != REDIR_FOLLOW)
        return false;
    Preload* p = find(v, f->url, f->dest, f->mode, f->cred);
    if (!p || p->q == q || (p->done && p->err.p))
        return false;
    q->from      = p;
    q->integrity = own(f->integrity);
    vec_push(&p->waiting, q);
    v->preload_due |= p->done;
    return true;
}

/**
 * Stop a request from waiting for its preload.
 * @param q (Req*)
 * @return (void)
 */
void preload_leave(Req* q) {
    Preload* p = q->from;
    if (!p)
        return;
    q->from = NULL;
    for (size_t i = 0; i < p->waiting.n; i++)
        if (p->waiting.p[i] == q) {
            vec_remove(&p->waiting, i);
            break;
        }
}

/**
 * Tell whether q still waits for p; a callback may have cancelled it.
 * @param p (const Preload*)
 * @param q (const Req*)
 * @return (bool)
 */
static bool waits(const Preload* p, const Req* q) {
    for (size_t i = 0; i < p->waiting.n; i++)
        if (p->waiting.p[i] == q)
            return true;
    return false;
}

/**
 * Hand finished preloads to the requests waiting for them; true when any was due.
 * @param v (View*)
 * @return (bool)
 */
bool preloads_run(View* v) {
    if (!v->preload_due || !live(v))
        return false;
    v->preload_due  = false;
    const f64 until = now_ms() + HAND_OUT_MS;
    for (size_t i = 0; i < v->preloads.n && live(v); i++) {
        Preload* p = v->preloads.p[i];
        if (!p->done || !p->waiting.n)
            continue;
        while (p->waiting.n && live(v)) {
            Req* q  = p->waiting.p[0];
            Str err = p->err;
            if (!err.p && q->integrity.n && !net_digest_matches(q->integrity, buf_str(&p->body)))
                err = S("integrity: digest does not match");
            if (!q->pass) {
                q->status  = p->status;
                q->nosniff = p->nosniff;
                set_own(&q->type, p->type);
                set_own(&q->url, p->final);
                if (!err.p)
                    buf_puts(&q->body, buf_str(&p->body));
            } else {
                engine_enter(v->b);
                if (p->resp && q->cb.headers)
                    q->cb.headers(q->cb.ud, p->resp);
                if (waits(p, q) && !err.p && p->body.n && q->cb.data)
                    q->cb.data(q->cb.ud, buf_str(&p->body));
                engine_leave(v->b);
                if (!waits(p, q))
                    continue;
            }
            preload_leave(q);
            req_finish(q, err.p);
        }
        if (!live(v))
            return true;
        drop(v, p);
        i--;
        if (now_ms() > until) {
            v->preload_due = true;
            break;
        }
    }
    return true;
}

/**
 * Return the request options that the element for a URL will use later.
 * @param v (View*)
 * @param url (Str)
 * @param dest (Str)
 * @param module (bool)
 * @param cors (bool)
 * @param crossorigin (Str)
 * @return (ReqOpts)
 */
static ReqOpts opts_for(View* v, Str url, Str dest, bool module, bool cors, Str crossorigin) {
    ReqOpts o = {.url      = url,
                 .dest     = dest,
                 .blocks   = true,
                 .priority = str_eq(dest, S("style"))    ? 9
                             : str_eq(dest, S("font"))   ? 7
                             : str_eq(dest, S("script")) ? 6
                                                         : 1};
    bool any  = cors || module || str_eq(dest, S("font"));
    o.mode    = any ? MODE_CORS : MODE_NO_CORS;
    o.cred = !any || str_ieq(crossorigin, S("use-credentials")) ? CRED_INCLUDE : CRED_SAME_ORIGIN;
    if (str_eq(v->url.scheme, S("file")) && str_starts(url, S("file:")))
        o.mode = MODE_NO_CORS;
    return o;
}

/**
 * Store the destination an `as` attribute names; false when it is none.
 * @param as (Str)
 * @param dest (Str*)
 * @return (bool)
 */
static bool dest_of(Str as, Str* dest) {
    static const char* const ok[] = {"script", "style", "font", "image", "track", "audio", "video"};
    if (str_ieq(as, S("fetch"))) {
        *dest = S("");
        return true;
    }
    for (size_t i = 0; i < ARRAY_LEN(ok); i++)
        if (str_ieq(as, str_c(ok[i]))) {
            *dest = str_c(ok[i]);
            return true;
        }
    return false;
}

typedef struct Tag {
    Str name, rel, href, src, as, crossorigin, type, media, srcset, sizes, nonce, integrity,
        loading, equiv, fetchpriority;
    bool async, defer, nomodule, has_cors, disabled;
} Tag;

/**
 * Tell whether a rel attribute has a keyword, ignoring case.
 * @param rel (Str)
 * @param want (Str)
 * @return (bool)
 */
static bool rel_has(Str rel, Str want) {
    for (size_t i = 0; i + want.n <= rel.n; i++)
        if (str_ieq(str_sub(rel, i, i + want.n), want) && (!i || ch_ws((u8)rel.p[i - 1])) &&
            (i + want.n == rel.n || ch_ws((u8)rel.p[i + want.n])))
            return true;
    return false;
}

/**
 * Tell whether a link may have its address fetched, as csp_peek does. Another site gets no prefetch
 * from a discreet page: nobody asked for the next page yet, and its site would know.
 * @param v (View*)
 * @param t (const Tag*)
 * @param el (const Element*) or NULL
 * @param dest (Str)
 * @param u (Str)
 * @return (int)
 */
static int hint_allowed(View* v, const Tag* t, const Element* el, Str dest, Str u) {
    if (str_starts(u, S("data:")))
        return 0;
    if (rel_has(t->rel, S("prefetch")) && page_discreet(v->p, v->url.href) && view_foreign(v, u))
        return 0;
    return el ? 1 : csp_peek(v, dest, u, t->nonce, t->integrity);
}

/**
 * Open a connection to the server that a <link rel=preconnect> names; does nothing for others. A
 * discreet page gets none to another site: that would hear of the visit even if it is never asked.
 * @param v (View*)
 * @param t (const Tag*)
 * @return (void)
 */
static void preconnect(View* v, const Tag* t) {
    enum { MAX_CONNECTS = 16 };

    if (!t->href.n || !rel_has(t->rel, S("preconnect")))
        return;
    Arena a             = {0};
    Str u               = view_url_of(v, &a, t->href);
    Page* host          = root_of(v->p);
    const bool discreet = page_discreet(v->p, v->url.href);
    if (v->preconnects < MAX_CONNECTS && u.p && str_starts(u, S("http")) &&
        !(discreet && view_foreign(v, u)) &&
        !(host->h.block && host->h.block(host->h.ud, u, S("preconnect"))) &&
        !(v->b->hooks.connect && v->b->hooks.connect(v->b->hooks.ud, v->p, u))) {
        ReqOpts o = opts_for(v, u, S(""), false, t->has_cors, t->crossorigin);
        v->preconnects++;
        net_preconnect(v->b->net, &(NetFetch){.url        = u,
                                              .origin     = v->site->ser,
                                              .top_origin = page_top_origin(v->p),
                                              .mode       = o.mode,
                                              .cred       = o.cred,
                                              .discreet   = discreet,
                                              .outside    = v->beyond});
    }
    arena_free(&a);
}

/**
 * Tell whether the media attribute of a tag, if it has one, matches now.
 * @param v (View*)
 * @param t (const Tag*)
 * @return (bool)
 */
static bool media_fits(View* v, const Tag* t) {
    return !t->media.n || media_matches(t->media, style_env(v->se));
}

/**
 * el: NULL when it is a guess from the text.
 * @param v (View*)
 * @param t (const Tag*)
 * @param el (Element*)
 * @return (void)
 */
static void link_hint(View* v, const Tag* t, Element* el) {
    bool pre = rel_has(t->rel, S("preload")), mod = rel_has(t->rel, S("modulepreload")),
         fetch = rel_has(t->rel, S("prefetch"));
    preconnect(v, t);
    if ((!pre && !mod && !fetch) || (!t->href.n && !t->srcset.n))
        return;
    Str dest = S("script");
    if (pre && !dest_of(t->as, &dest))
        return;
    if (fetch)
        dest = S("");
    if (!media_fits(v, t))
        return;
    if (pre && str_eq(dest, S("font")) && t->type.n && str_find(t->type, S("font")) < 0)
        return;
    Arena a = {0};
    f32 density;
    Str pick = str_eq(dest, S("image")) && t->srcset.n
                   ? srcset_choose(v, t->srcset, t->sizes, t->href, &density)
                   : t->href;
    Str u    = pick.n ? view_url_of(v, &a, pick) : (Str){0};
    int may  = u.p ? hint_allowed(v, t, el, dest, u) : 0;
    if (may) {
        ReqOpts o = opts_for(v, u, dest, mod, t->has_cors, t->crossorigin);
        if (!el)
            o.guess = may;
        if (fetch) {
            o.blocks   = false;
            o.priority = -1;
        }
        o.el = el;
        start(v, &o, el);
    }
    arena_free(&a);
}

/**
 * Start the preload a <link> asks for.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
void preload_link(View* v, Element* e) {
    if (!live(v) || !e->n.in_document)
        return;
    Tag t = {.rel         = el_get(e, A_rel),
             .href        = el_get(e, A_href),
             .as          = el_get(e, ATOM("as")),
             .crossorigin = el_get(e, A_crossorigin),
             .has_cors    = el_has(e, A_crossorigin),
             .type        = el_get(e, A_type),
             .media       = el_get(e, A_media),
             .srcset      = el_get(e, ATOM("imagesrcset")),
             .sizes       = el_get(e, ATOM("imagesizes"))};
    link_hint(v, &t, e);
}

/**
 * Replace &amp; in an attribute value, copying it into the arena if needed.
 * @param a (Arena*)
 * @param s (Str*)
 * @return (void)
 */
static void unescape(Arena* a, Str* s) {
    if (!s->n || str_find_ch(*s, '&') < 0)
        return;
    char* z  = arena_alloc(a, s->n + 1);
    size_t n = 0;
    for (size_t i = 0; i < s->n; i++) {
        z[n++] = s->p[i];
        if (s->p[i] == '&' && str_ieq(str_sub(*s, i, i + 5), S("&amp;")))
            i += 4;
    }
    *s = str_n(z, n);
}

/**
 * Preload a sheet, script or image that a tag names, if the policy of the page lets it.
 * @param v (View*)
 * @param t (const Tag*)
 * @param dest (Str) style, script or image
 * @param module (bool)
 * @return (void)
 */
static void guess_file(View* v, const Tag* t, Str dest, bool module) {
    Arena a = {0};
    f32 density;
    bool image = str_eq(dest, S("image")), sheet = str_eq(dest, S("style"));
    Str from = sheet         ? t->href
               : t->srcset.n ? srcset_choose(v, t->srcset, t->sizes, t->src, &density)
                             : t->src;
    Str u    = from.n ? view_url_of(v, &a, from) : (Str){0};
    int may  = 0;
    if (u.p && !str_starts(u, S("data:")))
        may = csp_peek(v, dest, u, image ? S("") : t->nonce, image ? S("") : t->integrity);
    if (may) {
        ReqOpts o = opts_for(v, u, dest, module, t->has_cors, t->crossorigin);
        if (t->async && str_eq(dest, S("script")))
            o.priority = 3;
        if (sheet && !media_fits(v, t))
            o.priority = 2;
        if (image && str_ieq(t->fetchpriority, S("high")))
            o.priority = 5;
        o.guess = may;
        start(v, &o, NULL);
    }
    arena_free(&a);
}

/**
 * Preload what a tag found by the scanner will need; *held counts <picture> around it.
 * @param v (View*)
 * @param t (Tag*)
 * @param held (int*)
 * @return (void)
 */
static void guess(View* v, Tag* t, int* held) {
    Arena a = {0};
    unescape(&a, &t->href);
    unescape(&a, &t->src);
    unescape(&a, &t->srcset);
    if (str_ieq(t->name, S("link"))) {
        if (rel_has(t->rel, S("stylesheet")) && !rel_has(t->rel, S("alternate")) && t->href.n &&
            !t->disabled)
            guess_file(v, t, S("style"), false);
        else
            link_hint(v, t, NULL);
    } else if (str_ieq(t->name, S("script"))) {
        bool module = str_ieq(str_trim(t->type), S("module"));
        if (t->src.n && !t->nomodule &&
            (module || !t->type.n || str_find(t->type, S("javascript")) >= 0))
            guess_file(v, t, S("script"), module);
    } else if (str_ieq(t->name, S("img")) && (t->src.n || t->srcset.n) && !t->has_cors &&
               !str_ieq(t->loading, S("lazy")) && *held < 1)
        guess_file(v, t, S("image"), false);
    arena_free(&a);
}

/**
 * Move an index past white space.
 * @param s (Str)
 * @param k (size_t)
 * @return (size_t)
 */
static size_t skip_ws(Str s, size_t k) {
    while (k < s.n && ch_ws((u8)s.p[k]))
        k++;
    return k;
}

/**
 * Keep an attribute in the tag if the scanner uses it; the value is borrowed.
 * @param t (Tag*)
 * @param name (Str)
 * @param val (Str)
 * @return (void)
 */
static void set_attr(Tag* t, Str name, Str val) {
    const struct {
        Str n;
        Str* to;
    } at[] = {{S("rel"), &t->rel},
              {S("href"), &t->href},
              {S("src"), &t->src},
              {S("as"), &t->as},
              {S("crossorigin"), &t->crossorigin},
              {S("type"), &t->type},
              {S("media"), &t->media},
              {S("nonce"), &t->nonce},
              {S("integrity"), &t->integrity},
              {S("loading"), &t->loading},
              {S("fetchpriority"), &t->fetchpriority},
              {S("srcset"), &t->srcset},
              {S("imagesrcset"), &t->srcset},
              {S("sizes"), &t->sizes},
              {S("imagesizes"), &t->sizes},
              {S("http-equiv"), &t->equiv}};

    for (size_t j = 0; j < ARRAY_LEN(at); j++)
        if (str_ieq(name, at[j].n))
            *at[j].to = str_trim(val);
    t->has_cors |= str_ieq(name, S("crossorigin"));
    t->async |= str_ieq(name, S("async"));
    t->nomodule |= str_ieq(name, S("nomodule"));
    t->disabled |= str_ieq(name, S("disabled"));
}

/**
 * Read the value of an attribute, quoted or not; false when its end is still to come.
 * @param s (Str)
 * @param at (size_t*) after the "="; moved past the value
 * @param val (Str*)
 * @return (bool)
 */
static bool read_value(Str s, size_t* at, Str* val) {
    size_t k = skip_ws(s, *at);
    if (k >= s.n)
        return false;
    if (s.p[k] == '"' || s.p[k] == '\'') {
        const char* q = memchr(s.p + k + 1, s.p[k], s.n - k - 1);
        if (!q)
            return false;
        *val = str_sub(s, k + 1, (size_t)(q - s.p));
        *at  = (size_t)(q - s.p) + 1;
        return true;
    }
    size_t from = k;
    while (k < s.n && !ch_ws((u8)s.p[k]) && s.p[k] != '>')
        k++;
    *val = str_sub(s, from, k);
    *at  = k;
    return true;
}

/**
 * Read a tag from its name to its ">"; false when the end is still to come.
 * @param s (Str)
 * @param at (size_t*) at the name; moved past the ">"
 * @param t (Tag*)
 * @return (bool)
 */
static bool read_tag(Str s, size_t* at, Tag* t) {
    size_t k = *at;
    while (k < s.n && !ch_ws((u8)s.p[k]) && s.p[k] != '>' && s.p[k] != '/')
        k++;
    t->name = str_sub(s, *at, k);
    for (;;) {
        while (k < s.n && (ch_ws((u8)s.p[k]) || s.p[k] == '/'))
            k++;
        if (k >= s.n)
            return false;
        if (s.p[k] == '>') {
            *at = k + 1;
            return true;
        }
        size_t from = k++;
        while (k < s.n && !ch_ws((u8)s.p[k]) && s.p[k] != '=' && s.p[k] != '>' && s.p[k] != '/')
            k++;
        Str name = str_sub(s, from, k), val = S("");
        k = skip_ws(s, k);
        if (k < s.n && s.p[k] == '=') {
            k++;
            if (!read_value(s, &k, &val))
                return false;
        }
        set_attr(t, name, val);
    }
}

/**
 * Tell whether an element holds text in which "<" starts no tag we want to see.
 * @param name (Str)
 * @return (bool)
 */
static bool holds_raw_text(Str name) {
    static const char* const raw[] = {"script",   "style",  "textarea", "title",   "noscript",
                                      "template", "iframe", "xmp",      "noembed", "noframes"};
    for (size_t i = 0; i < ARRAY_LEN(raw); i++)
        if (str_ieq(name, str_c(raw[i])))
            return true;
    return false;
}

/**
 * Move an index to the "/" of the next end tag of an element; false when there is none yet.
 * @param s (Str)
 * @param at (size_t*)
 * @param name (Str)
 * @return (bool)
 */
static bool skip_raw_text(Str s, size_t* at, Str name) {
    for (size_t j = *at; j + 2 + name.n <= s.n;) {
        const char* q = memchr(s.p + j, '<', s.n - j);
        if (!q)
            return false;
        j = (size_t)(q - s.p) + 1;
        if (j < s.n && s.p[j] == '/' && str_ieq(str_sub(s, j + 1, j + 1 + name.n), name)) {
            *at = j;
            return true;
        }
    }
    return false;
}

/**
 * Tell whether urls after a tag mean something else or are judged differently.
 * @param t (const Tag*)
 * @return (bool)
 */
static bool changes_urls(const Tag* t) {
    if (str_ieq(t->name, S("svg")))
        return false;
    return str_ieq(t->name, S("base")) || str_ieq(t->name, S("plaintext")) ||
           str_ieq(t->equiv, S("content-security-policy"));
}

/**
 * Move an index to the next of two characters outside of quotes, or to the end.
 * @param s (Str)
 * @param k (size_t)
 * @param a (char)
 * @param b (char)
 * @return (size_t)
 */
static size_t find_outside_quotes(Str s, size_t k, char a, char b) {
    for (bool quoted = false; k < s.n && (quoted || (s.p[k] != a && s.p[k] != b)); k++)
        quoted ^= s.p[k] == '"';
    return k;
}

/**
 * Do what the Link headers of a document ask for: `<url>; rel=preload; as=style, <url2>; ...`.
 * @param v (View*)
 * @param links (Str) all values, joined with commas
 * @return (void)
 */
void preload_header(View* v, Str links) {
    enum { MAX_LINKS = 64 };

    size_t k = 0;
    for (int i = 0; i < MAX_LINKS; i++) {
        while (k < links.n && links.p[k] != '<')
            k++;
        size_t end = k;
        while (end < links.n && links.p[end] != '>')
            end++;
        if (end >= links.n)
            return;
        Tag t = {.href = str_sub(links, k + 1, end)};
        for (k = end + 1; k < links.n && links.p[k] != ',';) {
            size_t to = find_outside_quotes(links, k, ';', ',');
            Str param = str_trim(str_sub(links, k, to));
            size_t eq = find_outside_quotes(param, 0, '=', '=');
            Str val   = str_trim(str_sub(param, MIN(eq + 1, param.n), param.n));
            if (val.n >= 2 && val.p[0] == '"' && val.p[val.n - 1] == '"')
                val = str_sub(val, 1, val.n - 1);
            set_attr(&t, str_trim(str_sub(param, 0, eq)), val);
            k = to + (to < links.n && links.p[to] == ';');
        }
        link_hint(v, &t, NULL);
    }
}

/**
 * Look at one comment or tag and load what it asks for; false when the scan has to stop here.
 * @param v (View*)
 * @param s (Str)
 * @param at (size_t*) at the "<"; moved past the markup, unless the scan stops
 * @param picture (int*) how many picture elements are open
 * @return (bool)
 */
static bool scan_markup(View* v, Str s, size_t* at, int* picture) {
    if (str_starts(str_sub(s, *at, s.n), S("<!--"))) {
        ptrdiff_t e = str_find(str_sub(s, *at + 4, s.n), S("-->"));
        if (e < 0)
            return false;
        *at += 4 + (size_t)e + 3;
        return true;
    }
    size_t k     = *at + 1;
    bool closing = k < s.n && s.p[k] == '/';
    k += closing;
    if (k >= s.n)
        return false;
    if (!ch_alpha(s.p[k])) {
        ++*at;
        return true;
    }
    Tag t = {0};
    if (!read_tag(s, &k, &t))
        return false;
    if (closing) {
        *picture -= str_ieq(t.name, S("picture")) && *picture;
        *at = k;
        return true;
    }
    if (changes_urls(&t)) {
        v->scan_off = true;
        return false;
    }
    *picture += str_ieq(t.name, S("picture"));
    guess(v, &t, picture);
    if (holds_raw_text(t.name) && !skip_raw_text(s, &k, t.name)) {
        v->scan_wait = v->in.n;
        return false;
    }
    *at = k;
    return true;
}

/**
 * Looks at what came since the last time. A rough tokenizer: it only has to be right about what is
 * markup and what is not.
 * @param v (View*)
 * @return (void)
 */
void preload_scan(View* v) {
    if (!live(v) || v->kind != DOC_HTML || v->scan_off || v->base_dirty)
        return;
    Str s       = str_sub(buf_str(&v->in), 0, MIN(v->in.n, v->at + SCAN_AHEAD));
    size_t i    = MAX(v->scan, v->at);
    int picture = 0;
    while (i < s.n) {
        const char* lt = memchr(s.p + i, '<', s.n - i);
        i              = lt ? (size_t)(lt - s.p) : s.n;
        if (lt && !scan_markup(v, s, &i, &picture))
            break;
    }
    v->scan = MAX(i, v->at);
}
