#include "far.h"
#include "os.h"
#include <stdio.h>

enum {
    PUSH_MS      = 40000,
    NOTICE_MS    = 3600000,
    CLICK_MS     = 10000,
    NOTICES_MOST = 20,
    BEGIN_MS     = 15000,
    FILE_MOST    = 90 << 20,
    LIST_MOST    = 32 << 20
};

struct FarSwFile {
    Str key, scope;
    bool serves;
    Buf bytes;
};

/**
 * Free what is known of a file.
 * @param x (FarSwFile*)
 * @return (void)
 */
static void file_free(FarSwFile* x) {
    free((char*)x->key.p);
    free((char*)x->scope.p);
    buf_free(&x->bytes);
    free(x);
}

/**
 * Note a file by what it begins with.
 * @param ud (void*) Browser
 * @param head (Str)
 * @return (void)
 */
static void note_file(void* ud, Str head) {
    Browser* b = ud;
    WebSwFile f;
    if (!web_sw_read(head, &f))
        return;
    FarSwFile* x = xcalloc(1, sizeof *x);
    x->key       = own(f.key);
    x->scope     = own(f.scope);
    x->serves    = f.serves;
    vec_push(&b->far_sw, x);
}

/**
 * Read once which service workers there are.
 * @param b (Browser*)
 * @return (void)
 */
static void begin(Browser* b) {
    if (b->far_sw_read)
        return;
    b->far_sw_read = true;
    web_sw_files(net_profile_dir(b->net), note_file, b);
}

/**
 * Find a file.
 * @param b (Browser*)
 * @param key (Str) without the number of the browser
 * @param scope (Str)
 * @return (size_t) SIZE_MAX: there is none
 */
static size_t file_at(Browser* b, Str key, Str scope) {
    begin(b);
    for (size_t i = 0; i < b->far_sw.n; i++)
        if (str_eq(b->far_sw.p[i]->key, key) && str_eq(b->far_sw.p[i]->scope, scope))
            return i;
    return SIZE_MAX;
}

/**
 * Append the heads of all files that a renderer may read now, each after its length.
 * @param pr (const FarProcess*)
 * @param dir (Str) of the profile
 * @param out (Buf*)
 * @return (void)
 */
static void list_files(const FarProcess* pr, Str dir, Buf* out) {
    const Browser* b = pr->b;
    Buf path         = {0};
    for (size_t i = 0; i < b->far_sw.n && out->n < LIST_MOST; i++) {
        const FarSwFile* x = b->far_sw.p[i];
        Buf one = {0}, key = {0};
        const bool own_one = far_own_key(pr, x->key, &key);
        buf_free(&key);
        if (!own_one)
            continue;
        if (x->bytes.n)
            buf_puts(&one, buf_str(&x->bytes));
        else if (web_sw_path(dir, x->key, x->scope, &path))
            file_read(path.p, &one);
        path.n      = 0;
        const u32 n = (u32)web_sw_head(buf_str(&one));
        buf_put(out, &n, sizeof n);
        buf_put(out, one.p, n);
        buf_free(&one);
    }
    buf_free(&path);
}

/**
 * Give a renderer the files of its service workers, or write them.
 * @param pr (FarProcess*)
 * @param q (const FmAsk*)
 * @param out (Buf*)
 * @return (bool) false when only one that was taken over would ask
 */
static bool files(FarProcess* pr, const FmAsk* q, Buf* out) {
    Browser* b    = pr->b;
    const Str dir = net_profile_dir(b->net), key = q->a, scope = q->top;
    Buf path = {0}, own_key = {0};
    begin(b);
    if (q->what == FAR_SW_LIST) {
        pr->sw_listed = true;
        list_files(pr, dir, out);
        return true;
    }
    const bool ok = far_own_key(pr, key, &own_key) && far_speaks_for(pr, scope);
    if (!ok) {
        buf_free(&own_key);
        return false;
    }
    const size_t at = file_at(b, key, scope);
    FarSwFile* had  = at < SIZE_MAX ? b->far_sw.p[at] : NULL;
    const bool disk = dir.n && web_sw_path(dir, key, scope, &path);
    if (q->what == FAR_SW_READ) {
        if (had && had->bytes.n)
            buf_puts(out, buf_str(&had->bytes));
        else if (had && disk)
            file_read(path.p, out);
    } else {
        WebSwFile f;
        buf_puts(&pr->now, q->b);
        const Str all = buf_str(&pr->now);
        if (had) {
            vec_remove(&b->far_sw, at);
            file_free(had);
        }
        if (q->what == FAR_SW_DROP) {
            web_sw_shadow(b, key, scope, S(""));
            if (disk)
                os_remove(path.p);
        }
        const bool good = q->what == FAR_SW_WRITE && all.n < FILE_MOST && web_sw_read(all, &f) &&
                          str_eq(f.key, key) && str_eq(f.scope, scope);
        if (good) {
            note_file(b, all);
            web_sw_shadow(b, key, scope, all);
            if (disk && net_site_kept(b->net, buf_str(&own_key)))
                web_sw_write(path.p, all);
            else
                buf_puts(&vec_last(&b->far_sw)->bytes, all);
        }
    }
    buf_free(&path);
    buf_free(&own_key);
    return true;
}

struct FarSwStay {
    FarProcess* pr;
    f64 until;
    u32 here, there;
    f64 clicked;
};

/**
 * Keep a renderer for some time.
 * @param pr (FarProcess*)
 * @param ms (f64)
 * @return (FarSwStay*)
 */
static FarSwStay* stay(FarProcess* pr, f64 ms) {
    FarSwStay* s = xcalloc(1, sizeof *s);
    s->pr        = pr;
    s->until     = now_ms() + ms;
    far_hold(pr, true);
    vec_push(&pr->b->sw_stays, s);
    return s;
}

/**
 * Let go of a renderer.
 * @param b (Browser*)
 * @param i (size_t)
 * @return (void)
 */
static void stay_end(Browser* b, size_t i) {
    FarSwStay* s = b->sw_stays.p[i];
    vec_remove(&b->sw_stays, i);
    far_hold(s->pr, false);
    free(s);
}

/**
 * Tell whether the user has just clicked on a notification of a renderer.
 * @param pr (const FarProcess*)
 * @return (bool)
 */
static bool was_clicked(const FarProcess* pr) {
    for (size_t i = 0; i < pr->b->sw_stays.n; i++) {
        const FarSwStay* s = pr->b->sw_stays.p[i];
        if (s->pr == pr && s->clicked > 0 && now_ms() - s->clicked < CLICK_MS)
            return true;
    }
    return false;
}

/**
 * Give a push message to the service worker that it is for, in its renderer.
 * @param b (Browser*)
 * @param key (Str)
 * @param scope (Str)
 * @param has (bool) there are data
 * @param data (Str)
 * @return (bool) false: there is no such process
 */
bool far_sw_push(Browser* b, Str key, Str scope, bool has, Str data) {
    Buf site = {0};
    FarProcess* pr =
        sandbox_site(key, &site) && data.n <= 64 << 10 ? far_process(b, buf_str(&site)) : NULL;
    buf_free(&site);
    if (!pr)
        return false;
    stay(pr, PUSH_MS);
    net_key_serial(&key);
    return far_send_process(pr, FM_SW_PUSH, 0, &(FmSwPush){key, scope, data, has});
}

/**
 * Tell all renderers that the user has changed what sites may do.
 * @param b (Browser*)
 * @return (void)
 */
void far_sw_permits(Browser* b) {
    for (FarProcess* pr = b->renderers; pr; pr = pr->next)
        if (!pr->lost)
            far_send_process(pr, FM_SW_PERMITS, 0, &(FmNothing){0});
}

/**
 * Have a renderer ask again for the files of its service workers, as it may read more of them now.
 * @param pr (FarProcess*)
 * @return (void)
 */
void far_sw_more(FarProcess* pr) {
    if (pr->sw_listed && !pr->lost)
        far_send_process(pr, FM_SW_MORE, 0, &(FmNothing){0});
}

/**
 * Something became of a notification.
 * @param b (Browser*)
 * @param id (u32)
 * @param e (NoticeEvent)
 * @return (bool) false: no renderer has it
 */
bool far_sw_noticed(Browser* b, u32 id, NoticeEvent e) {
    for (size_t i = 0; id && i < b->sw_stays.n; i++) {
        FarSwStay* s = b->sw_stays.p[i];
        if (s->here != id)
            continue;
        far_send_process(s->pr, FM_SW_NOTICED, 0, &(FmSwNoticed){s->there, e});
        if (e == NOTICE_CLICKED)
            s->clicked = now_ms();
        if (e == NOTICE_CLICKED || e == NOTICE_CLOSED || e == NOTICE_FAILED)
            s->until = MIN(s->until, now_ms() + PUSH_MS);
        return true;
    }
    return false;
}

/**
 * Show a notification of a service worker.
 * @param pr (FarProcess*)
 * @param q (const FmAsk*)
 * @return (bool)
 */
static bool notify(FarProcess* pr, const FmAsk* q) {
    Browser* b  = pr->b;
    WebNotice n = {.origin = q->a, .url = q->a};
    int shown   = 0;
    for (size_t i = 0; i < b->sw_stays.n; i++)
        shown += b->sw_stays.p[i]->pr == pr && b->sw_stays.p[i]->here;
    if (shown >= NOTICES_MOST || !far_is_top(pr, q->a) ||
        browser_service_permission(b, q->a, PERM_NOTIFY) != PERM_ALLOW)
        return false;
    far_notice_read(q->b, q->n, &n);
    const u32 here = browser_service_notify(b, &n);
    if (!here)
        return false;
    FarSwStay* s = stay(pr, NOTICE_MS);
    s->here      = here;
    s->there     = (u32)strtoul(q->top.n ? q->top.p : "0", NULL, 10);
    return true;
}

/**
 * Do what the service workers of a renderer want.
 * @param pr (FarProcess*)
 * @param number (u32) of a page, or 0
 * @param q (const FmAsk*)
 * @param out (Buf*)
 * @return (bool) false: only one that was taken over wants that
 */
bool far_sw_serve(FarProcess* pr, u32 number, const FmAsk* q, Buf* out) {
    Browser* b = pr->b;
    Far* f     = far_of(pr, number);
    switch (q->what) {
    case FAR_SW_MAY:
        if (!far_speaks_for(pr, q->a) || q->n >= PERM__N)
            return false;
        buf_printf(out, "%d", (int)browser_service_permission(b, q->a, (Permission)q->n));
        return true;
    case FAR_SW_NOTIFY:
        buf_putc(out, notify(pr, q) ? '1' : '0');
        return true;
    case FAR_SW_UNNOTIFY:
        for (size_t i = b->sw_stays.n; i-- > 0;)
            if (b->sw_stays.p[i]->pr == pr && b->sw_stays.p[i]->there == q->n &&
                b->sw_stays.p[i]->here) {
                browser_service_unnotify(b, b->sw_stays.p[i]->here);
                b->sw_stays.p[i]->here  = 0;
                b->sw_stays.p[i]->until = now_ms() + PUSH_MS;
            }
        return true;
    case FAR_SW_OPEN:
        if (was_clicked(pr) && str_starts(q->a, S("http")))
            browser_service_open(b, NULL, q->a);
        return true;
    case FAR_SW_FRONT:
        if (f && was_clicked(pr))
            browser_service_open(b, f->p, S(""));
        return true;
    default:
        return files(pr, q, out);
    }
}

/**
 * Write the files whose sites may keep things from now on.
 * @param b (Browser*)
 * @return (void)
 */
void far_sw_keep(Browser* b) {
    const Str dir = net_profile_dir(b->net);
    for (size_t i = 0; dir.n && i < b->far_sw.n; i++) {
        FarSwFile* x = b->far_sw.p[i];
        Buf path     = {0};
        if (x->bytes.n && net_site_kept(b->net, x->key) &&
            web_sw_path(dir, x->key, x->scope, &path)) {
            web_sw_write(path.p, buf_str(&x->bytes));
            buf_free(&x->bytes);
        }
        buf_free(&path);
    }
}

/**
 * Forget what the user has erased; the files are gone already.
 * @param b (Browser*)
 * @param site (Str) empty: all
 * @return (void)
 */
void far_sw_forget(Browser* b, Str site) {
    for (size_t i = b->far_sw.n; i-- > 0;)
        if (!site.n || net_key_of_site(b->far_sw.p[i]->key, site)) {
            file_free(b->far_sw.p[i]);
            vec_remove(&b->far_sw, i);
        }
}

/**
 * Forget everything at the end.
 * @param b (Browser*)
 * @return (void)
 */
void far_sw_free(Browser* b) {
    while (b->sw_stays.n)
        stay_end(b, b->sw_stays.n - 1);
    vec_free(&b->sw_stays);
    while (b->far_sw.n)
        file_free(vec_pop(&b->far_sw));
    vec_free(&b->far_sw);
}

struct FarSwAsk {
    u64 id;
    Browser* b;
    FarProcess* pr;
    NetRequest* r;
    Arena ar;
    Headers h;
    NetFetch f;
    f64 until;
};

/**
 * Forget a question.
 * @param a (FarSwAsk*) freed
 * @param tell (bool) the renderer need not go on with it
 * @return (void)
 */
static void ask_free(FarSwAsk* a, bool tell) {
    Browser* b = a->b;
    for (size_t i = 0; i < b->sw_asks.n; i++)
        if (b->sw_asks.p[i] == a)
            vec_remove(&b->sw_asks, i--);
    if (tell)
        far_send_process(a->pr, FM_SW_LEFT, 0, &(FmId){a->id});
    far_hold(a->pr, false);
    headers_free(&a->h);
    arena_free(&a->ar);
    free(a);
}

/**
 * NetSource.left: the navigation is off.
 * @param ud (void*) FarSwAsk
 * @return (void)
 */
static void left(void* ud) { ask_free(ud, true); }

/**
 * Let the network answer.
 * @param a (FarSwAsk*) freed
 * @param tell (bool)
 * @return (void)
 */
static void to_network(FarSwAsk* a, bool tell) {
    net_outside_send(a->r, &a->f);
    ask_free(a, tell);
}

/**
 * Tell whether a service worker may answer for an address in a tab.
 * @param b (Browser*)
 * @param u (const Url*)
 * @return (bool)
 */
static bool is_served(Browser* b, const Url* u) {
    Buf key  = {0};
    bool any = false;
    begin(b);
    if (!b->far_sw.n)
        return false;
    url_origin(u, &key);
    for (size_t i = 0; i < b->far_sw.n && !any; i++)
        any = b->far_sw.p[i]->serves && str_eq(b->far_sw.p[i]->key, buf_str(&key)) &&
              str_starts(u->href, b->far_sw.p[i]->scope);
    buf_free(&key);
    return any;
}

/**
 * Ask a service worker for the document that a tab goes to.
 * @param p (Page*)
 * @param f (const NetFetch*)
 * @param how (int) 1: it is loaded again, 2: back or forward
 * @param client (Str) the id of the page that is to come
 * @param cb (const NetCallbacks*)
 * @return (NetRequest*) NULL: there is none for it
 */
NetRequest* far_sw_go(Page* p, const NetFetch* f, int how, Str client, const NetCallbacks* cb) {
    Browser* b = p->b;
    Url u;
    Buf site = {0}, headers = {0};
    if (!url_parse(f->url, NULL, &u))
        return NULL;
    const bool yes = far_wants(p, &u, DOC_HTML) && !net_warns(b->net, u.href, true) &&
                     is_served(b, &u) && sandbox_site(u.href, &site);
    url_free(&u);
    FarProcess* pr = yes ? far_process(b, buf_str(&site)) : NULL;
    buf_free(&site);
    if (!pr)
        return NULL;
    static u64 last;
    FarSwAsk* a = xcalloc(1, sizeof *a);
    a->id       = ++last;
    a->b        = b;
    a->pr       = pr;
    a->f        = net_fetch_copy(&a->ar, f, &a->h);
    a->until    = now_ms() + BEGIN_MS;
    a->r        = net_outside(b->net, cb, &(NetSource){.ud = a, .left = left});
    far_hold(pr, true);
    vec_push(&b->sw_asks, a);
    for (size_t i = 0; i < a->h.n; i++)
        buf_printf(&headers, STR_FMT ": " STR_FMT "\n", STR_ARG(a->h.p[i].name),
                   STR_ARG(a->h.p[i].value));
    const Str body = far_send_parts(sandbox_channel(pr->process), f->body);
    NetRequest* r  = a->r;
    far_send_process(pr, FM_SW_GO, 0,
                     &(FmSwGo){.id       = a->id,
                               .url      = f->url,
                               .method   = f->method,
                               .headers  = str_sub(buf_str(&headers), 0, 60000),
                               .referrer = f->referrer,
                               .policy   = f->referrer_policy,
                               .client   = client,
                               .origin   = f->origin,
                               .how      = (u32)how,
                               .body     = body});
    buf_free(&headers);
    return r;
}

/**
 * Hear what a renderer says to a question for a document.
 * @param pr (FarProcess*)
 * @param m (const FmSwSays*) whose first bytes are in the `now` of the process
 * @return (bool) false: it was never asked, or says nonsense
 */
bool far_sw_said(FarProcess* pr, const FmSwSays* m) {
    FarSwAsk* a = NULL;
    for (size_t i = 0; i < pr->b->sw_asks.n && !a; i++)
        a = pr->b->sw_asks.p[i]->id == m->id && pr->b->sw_asks.p[i]->pr == pr ? pr->b->sw_asks.p[i]
                                                                              : NULL;
    if (!a)
        return true;
    buf_puts(&pr->now, m->bytes);
    const Str all = buf_str(&pr->now);
    if (m->what == FAR_SW_NONE) {
        if (isinf(a->until))
            return false;
        to_network(a, false);
        return true;
    }
    if (m->what == FAR_SW_HEAD) {
        NetResponse* h = xcalloc(1, sizeof *h);
        Url u;
        if (isinf(a->until) || !net_response_get(all, h)) {
            free(h);
            return false;
        }
        a->until      = INFINITY;
        h->raw_served = h->from_cache = true;
        h->raw_crossed = h->raw_mixed = false;

        for (int i = 0; i < 2 && url_parse(a->f.url, NULL, &u); i++) {
            Url* at = i ? &h->url : &h->raw_url;
            url_free(at);
            *at = u;
        }
        if (!net_outside_head(a->r, a->f.dest, h))
            ask_free(a, true);
        return true;
    }
    if (isinf(a->until) && m->what == FAR_SW_DATA) {
        net_outside_data(a->r, all);
        return true;
    }
    net_outside_end(a->r, all.n ? "http: the service worker gave no answer" : NULL);
    ask_free(a, false);
    return true;
}

/**
 * Take in what the renderers of questions say, and go on without those that say nothing.
 * @param b (Browser*)
 * @return (f64) when to call again
 */
f64 far_sw_turn(Browser* b) {
    f64 next = INFINITY;
    for (size_t i = b->sw_stays.n; i-- > 0;) {
        if (i >= b->sw_stays.n)
            continue;
        FarProcess* pr = b->sw_stays.p[i]->pr;
        if (!pr->pages.n) {
            far_flush(pr);
            while (!pr->lost && far_take(pr, 0) == IPC_GOT)
                ;
        }
        if (i < b->sw_stays.n && (pr->lost || now_ms() > b->sw_stays.p[i]->until))
            stay_end(b, i);
        else if (i < b->sw_stays.n)
            next = MIN(next, b->sw_stays.p[i]->until);
    }
    for (size_t i = b->sw_asks.n; i-- > 0;) {
        if (i >= b->sw_asks.n)
            continue;
        FarSwAsk* a    = b->sw_asks.p[i];
        FarProcess* pr = a->pr;
        const u64 id   = a->id;
        far_flush(pr);
        far_hold(pr, true);
        while (!pr->lost && far_take(pr, 0) == IPC_GOT)
            ;
        a = i < b->sw_asks.n && b->sw_asks.p[i]->id == id ? b->sw_asks.p[i] : NULL;
        if (a && !isinf(a->until) && (pr->lost || now_ms() > a->until)) {
            to_network(a, true);
            a = NULL;
        } else if (a && pr->lost) {
            net_outside_end(a->r, "http: the service worker stopped");
            ask_free(a, false);
            a = NULL;
        }
        far_hold(pr, false);
        next = a ? MIN(next, a->until) : next;
    }
    return next;
}

typedef struct Wanted {
    u64 id;
    NetRequest* r;
} Wanted;

static VEC(Wanted*) g_wanted;

/**
 * Say something about a document that is wanted.
 * @param w (const Wanted*)
 * @param what (FarSwSay)
 * @param bytes (Str)
 * @return (void)
 */
static void say(const Wanted* w, FarSwSay what, Str bytes) {
    const Str rest = far_send_parts(far_child.c, bytes);
    far_child_send(NULL, FM_SW_SAYS, &(FmSwSays){.id = w->id, .what = what, .bytes = rest});
}

/**
 * Forget a document that was wanted.
 * @param w (Wanted*) freed
 * @return (void)
 */
static void wanted_free(Wanted* w) {
    for (size_t i = 0; i < g_wanted.n; i++)
        if (g_wanted.p[i] == w)
            vec_remove(&g_wanted, i--);
    free(w);
}

/**
 * NetCallbacks.headers of what the service worker answers.
 * @param ud (void*) Wanted
 * @param r (const NetResponse*)
 * @return (void)
 */
static void on_headers(void* ud, const NetResponse* r) {
    Buf b     = {0};
    Wanted* w = ud;
    if (r->type == RESP_OPAQUE_REDIRECT && !headers_get(&r->raw_headers, S("location")).p) {
        say(w, FAR_SW_NONE, S(""));
        net_cancel(w->r);
        wanted_free(w);
        return;
    }
    net_response_put(r, true, &b);
    say(w, FAR_SW_HEAD, buf_str(&b));
    buf_free(&b);
}

/**
 * NetCallbacks.data of it.
 * @param ud (void*) Wanted
 * @param chunk (Str)
 * @return (void)
 */
static void on_data(void* ud, Str chunk) { say(ud, FAR_SW_DATA, chunk); }

/**
 * NetCallbacks.done of it.
 * @param ud (void*) Wanted
 * @param error (const char*)
 * @return (void)
 */
static void on_done(void* ud, const char* error) {
    Wanted* w = ud;
    if (error && !strcmp(error, web_sw_no_answer))
        say(w, FAR_SW_NONE, S(""));
    else
        say(w, FAR_SW_END, error ? str_c(error) : S(""));
    wanted_free(w);
}

/**
 * The browser wants a document of a service worker here, or no longer.
 * @param in (const IpcIncoming*)
 * @param parts (Str) what belongs before its block
 * @return (bool) false: it is something else
 */
bool far_sw_asked(const IpcIncoming* in, Str parts) {
    if (in->id == FM_SW_LEFT) {
        for (size_t i = 0; i < g_wanted.n; i++)
            if (g_wanted.p[i]->id == ((const FmId*)in->body)->id) {
                net_cancel(g_wanted.p[i]->r);
                wanted_free(g_wanted.p[i]);
                break;
            }
        return true;
    }
    if (in->id == FM_SW_PUSH) {
        const FmSwPush* push = in->body;
        web_sw_pushed(far_child.b, push->key, push->scope, push->has, push->data);
        return true;
    }
    if (in->id == FM_SW_PERMITS) {
        web_sw_permits(far_child.b);
        return true;
    }
    if (in->id == FM_SW_MORE) {
        web_sw_more(far_child.b);
        return true;
    }
    if (in->id == FM_SW_NOTICED) {
        const FmSwNoticed* n = in->body;
        web_sw_noticed(far_child.b, n->id, (NoticeEvent)n->event);
        return true;
    }
    if (in->id != FM_SW_GO)
        return false;
    const FmSwGo* m = in->body;
    Headers h       = {0};
    Buf body = {0}, key = {0};
    Url u;
    buf_puts(&body, parts);
    buf_puts(&body, m->body);
    for (Str left = m->headers; left.n;) {
        const ptrdiff_t end = str_find_ch(left, '\n');
        const Str line      = str_sub(left, 0, end < 0 ? left.n : (size_t)end);
        const ptrdiff_t at  = str_find(line, S(": "));
        if (at > 0)
            headers_add(&h, str_sub(line, 0, (size_t)at), str_sub(line, (size_t)at + 2, line.n));
        left = str_sub(left, line.n + 1, left.n);
    }
    if (url_parse(m->url, NULL, &u)) {
        url_origin(&u, &key);
        url_free(&u);
    }
    const NetFetch f = {.method          = m->method,
                        .url             = m->url,
                        .headers         = &h,
                        .body            = buf_str(&body),
                        .referrer        = m->referrer,
                        .referrer_policy = m->policy,
                        .mode            = MODE_NAVIGATE,
                        .cred            = CRED_INCLUDE,
                        .redirect        = REDIR_WEB,
                        .dest            = S("document"),
                        .origin          = m->origin};
    Wanted* w        = xcalloc(1, sizeof *w);
    w->id            = m->id;
    vec_push(&g_wanted, w);
    const NetCallbacks cb = {.ud = w, .headers = on_headers, .data = on_data, .done = on_done};
    w->r = web_sw_answer(far_child.b, buf_str(&key), &f, (int)m->how, m->client, &cb);
    if (!w->r) {
        say(w, FAR_SW_NONE, S(""));
        wanted_free(w);
    }
    headers_free(&h);
    buf_free(&body);
    buf_free(&key);
    return true;
}

/**
 * WebSwFiles.list.
 * @param out (Buf*)
 * @return (void)
 */
static void files_list(Buf* out) { far_child_ask(NULL, (FmAsk){.what = FAR_SW_LIST}, out); }

/**
 * WebSwFiles.read.
 * @param key (Str)
 * @param scope (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void files_read(Str key, Str scope, Buf* out) {
    far_child_ask(NULL, (FmAsk){.what = FAR_SW_READ, .a = key, .top = scope}, out);
}

/**
 * WebSwFiles.write.
 * @param key (Str)
 * @param scope (Str)
 * @param bytes (Str) empty: it goes
 * @return (void)
 */
static void files_write(Str key, Str scope, Str bytes) {
    const Str rest = far_send_parts(far_child.c, bytes);
    far_child_send(
        NULL, FM_TELL,
        &(FmAsk){.what = bytes.n ? FAR_SW_WRITE : FAR_SW_DROP, .a = key, .top = scope, .b = rest});
}

/**
 * ServiceHooks.permission.
 * @param ud (void*)
 * @param origin (Str)
 * @param what (Permission)
 * @return (PermState)
 */
static PermState permission(void* ud, Str origin, Permission what) {
    Buf b = {0};
    UNUSED(ud);
    far_child_ask(NULL, (FmAsk){.what = FAR_SW_MAY, .n = what, .a = origin}, &b);
    const PermState is = b.n == 1 ? (PermState)CLAMP(b.p[0] - '0', 0, 2) : PERM_BLOCK;
    buf_free(&b);
    return is;
}

/**
 * ServiceHooks.notify.
 * @param ud (void*)
 * @param n (const WebNotice*)
 * @return (bool)
 */
static bool show_notice(void* ud, const WebNotice* n) {
    Buf text = {0}, b = {0};
    char number[12];
    UNUSED(ud);
    snprintf(number, sizeof number, "%u", n->id);
    buf_printf(&text, STR_FMT "\n" STR_FMT "\n" STR_FMT, STR_ARG(str_sub(n->tag, 0, 1000)),
               STR_ARG(str_sub(n->title, 0, 1000)), STR_ARG(str_sub(n->body, 0, 4000)));
    const FmAsk q = {.what = FAR_SW_NOTIFY,
                     .n    = n->silent | n->renotify << 1 | n->stay << 2,
                     .a    = n->origin,
                     .top  = str_c(number),
                     .b    = buf_str(&text)};
    far_child_ask(NULL, q, &b);
    const bool ok = b.n == 1 && b.p[0] == '1';
    buf_free(&text);
    buf_free(&b);
    return ok;
}

/**
 * ServiceHooks.unnotify.
 * @param ud (void*)
 * @param id (u32)
 * @return (void)
 */
static void unnotify(void* ud, u32 id) {
    UNUSED(ud);
    far_child_send(NULL, FM_TELL, &(FmAsk){.what = FAR_SW_UNNOTIFY, .n = id});
}

/**
 * ServiceHooks.open: the browser opens it, and the service worker hears nothing of the tab, which
 * may be in another process.
 * @param ud (void*)
 * @param url (Str)
 * @return (Page*) NULL
 */
static Page* open_tab(void* ud, Str url) {
    UNUSED(ud);
    far_child_send(NULL, FM_TELL, &(FmAsk){.what = FAR_SW_OPEN, .a = str_sub(url, 0, 64 << 10)});
    return NULL;
}

/**
 * ServiceHooks.front.
 * @param ud (void*)
 * @param p (Page*)
 * @return (bool)
 */
static bool front(void* ud, Page* p) {
    const FarView* v = far_view_at(p);
    UNUSED(ud);
    if (v)
        far_child_send(v, FM_TELL, &(FmAsk){.what = FAR_SW_FRONT});
    return v != NULL;
}

/**
 * Give the service workers of a renderer what they need of the browser.
 * @return (void)
 */
void far_sw_install(void) {
    static const WebSwFiles files = {files_list, files_read, files_write};
    static const ServiceHooks h   = {.permission = permission,
                                     .notify     = show_notice,
                                     .unnotify   = unnotify,
                                     .open       = open_tab,
                                     .front      = front};
    web_sw_elsewhere(&files);
    browser_set_service_hooks(far_child.b, &h);
}
