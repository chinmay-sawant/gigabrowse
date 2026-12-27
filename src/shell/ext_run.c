#include "cosmetic.h"
#include "ext_far.h"
#include "release.h"
#include "window_priv.h"
#include "os.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>

enum {
    WORKER_IDLE_MS  = 30000,
    WORKER_STUCK_MS = 300000,
    IDLE_MS         = 200,
    PAGE_W          = 1024,
    PAGE_H          = 768,
    QUEUE_MAX       = 5000
};

ExtPeers peers;
static u32 next_ctx = 1;
static bool ext_begun;

static struct {
    pthread_mutex_t mu;
    VEC(ExtWire*) q;
    Net* net;
} up = {.mu = PTHREAD_MUTEX_INITIALIZER};

typedef struct Hired {
    char key[48];
    u32 ctx;
    ExtShared* sh;
    WebInbox* in;
} Hired;

static struct {
    pthread_mutex_t mu;
    VEC(Hired) list;
} hired = {.mu = PTHREAD_MUTEX_INITIALIZER};

typedef struct Idler {
    u32 page, doc;
    f64 due;
} Idler;

static VEC(Idler) idlers;

/**
 * Send a message to the browser. Any thread may.
 * @param m (ExtWire*) taken
 * @return (void)
 */
static void wire_up(ExtWire* m) {
    pthread_mutex_lock(&up.mu);
    vec_push(&up.q, m);
    if (up.net)
        net_nudge(up.net);
    pthread_mutex_unlock(&up.mu);
}

/**
 * Have ext_pump run soon.
 * @return (void)
 */
void ext_nudge(void) {
    pthread_mutex_lock(&up.mu);
    if (up.net)
        net_nudge(up.net);
    pthread_mutex_unlock(&up.mu);
}

/**
 * Take a message that a renderer has passed on.
 * @param m (const ExtWire*)
 * @return (void)
 */
void ext_take(const ExtWire* m) {
    ExtWire* own = wire_new((WireKind)m->kind, m->ctx, m->n, m->name, m->body);
    own->only    = m->only;
    wire_up(own);
}

/**
 * Return a number for a new context.
 * @return (u32)
 */
u32 ext_next_ctx(void) { return next_ctx++; }

/**
 * Send a message to a context; it waits when the script of a worker has not run yet.
 * @param p (ExtPeer*)
 * @param m (ExtWire*) taken
 * @return (void)
 */
void peer_send(ExtPeer* p, ExtWire* m) {
    m->ctx = p->id;
    if (p->far) {
        far_wire(p, m);
        return;
    }
    const bool early = p->role == ROLE_WORKER && !p->e->back.ready;
    const bool asked = m->kind == WIRE_REPLY || m->kind == WIRE_FAIL;
    if (p->in && (!early || asked))
        web_inbox_post(p->in, 0, ctx_wire, free, m);
    else if (early && p->e->back.queue.n < QUEUE_MAX)
        vec_push(&p->e->back.queue, m);
    else
        free(m);
}

/**
 * Find a context.
 * @param id (u32)
 * @return (ExtPeer*) or NULL
 */
ExtPeer* peer_find(u32 id) {
    for (size_t i = 0; i < peers.n; i++)
        if (peers.p[i]->id == id)
            return peers.p[i];
    return NULL;
}

/**
 * Return the page of a context.
 * @param p (const ExtPeer*)
 * @return (Page*) NULL for a worker, or when it shows another document
 */
Page* peer_page(const ExtPeer* p) {
    Page* page = p->far ? NULL : browser_page(app.b, p->page);
    return page && page_document_id(page) == p->doc ? page : NULL;
}

/**
 * Describe the document that a page of this process shows.
 * @param p (Page*)
 * @return (ExtDoc) borrows from it
 */
ExtDoc doc_near(Page* p) {
    Page* at = p;
    while (page_parent(at) && str_eq(page_url(at)->scheme, S("about")))
        at = page_parent(at);
    return (ExtDoc){.p      = p,
                    .blank  = str_eq(page_url(p)->scheme, S("about")),
                    .failed = page_failed(p),
                    .frame  = frame_id(p),
                    .parent = page_parent(p) ? frame_id(page_parent(p)) : -1,
                    .id     = page_document_id(p),
                    .url    = page_url(p)->href,
                    .counts = page_url(at)->href};
}

/**
 * Describe the document that a context is in.
 * @param p (const ExtPeer*)
 * @param out (ExtDoc*)
 * @return (bool) false for a worker, or when the document is gone
 */
bool peer_doc(const ExtPeer* p, ExtDoc* out) {
    if (p->far)
        return far_doc(p->doc, out);
    Page* page = peer_page(p);
    if (page)
        *out = doc_near(page);
    return page != NULL;
}

/**
 * Return the first listener of a context for an event.
 * @param p (const ExtPeer*)
 * @param event (Str)
 * @return (ExtListener*) or NULL
 */
ExtListener* peer_listens(const ExtPeer* p, Str event) {
    for (size_t i = 0; i < p->listeners.n; i++)
        if (str_eq(p->listeners.p[i]->event, event))
            return p->listeners.p[i];
    return NULL;
}

/**
 * Tell whether extensions may hear of a tab: they run with the first sign-ins only, and what is in
 * a locked space is in no list.
 * @param t (const Tab*) or NULL
 * @return (bool)
 */
bool ext_knows(const Tab* t) {
    return t && !t->jar && !t->away && !(t->win && t == t->win->cover) && !tab_shut(t);
}

/**
 * Find a tab that extensions know by its number.
 * @param id (int)
 * @param w (Win**) gets its window; may be NULL
 * @return (Tab*) or NULL
 */
Tab* tab_by_id(int id, Win** w) {
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++)
            if (app.wins.p[i]->tabs.p[k]->id == id && ext_knows(app.wins.p[i]->tabs.p[k])) {
                if (w)
                    *w = app.wins.p[i];
                return app.wins.p[i]->tabs.p[k];
            }
    return NULL;
}

/**
 * Return the number of a frame as extensions know it.
 * @param p (Page*)
 * @return (int) 0 for the page of a tab
 */
int frame_id(Page* p) { return page_parent(p) ? (int)page_serial(p) : 0; }

/**
 * Find a frame of a tab.
 * @param top (Page*) may be NULL
 * @param id (int)
 * @return (Page*) or NULL
 */
Page* page_by_frame(Page* top, int id) {
    Page* p = top && id ? browser_page(app.b, (u32)id) : top;
    return p && page_top(p) == top ? p : NULL;
}

/**
 * Give the windows of the pages of an extension that run on this thread.
 * @param id (const char*)
 * @param type (Str) "tab", "popup", "background", or empty for all
 * @param out (Web**)
 * @param cap (int)
 * @return (int) how many
 */
static int ext_windows(const char* id, Str type, Web** out, int cap) {
    int n = 0;
    for (size_t i = 0; i < peers.n && n < cap; i++) {
        const ExtPeer* p = peers.p[i];
        if (!p->ctx || p->role == ROLE_SCRIPT || strcmp(p->e->id, id) != 0 || !peer_page(p))
            continue;
        const char* is = p->role == ROLE_BACK    ? "background"
                         : p->role == ROLE_POPUP ? "popup"
                         : p->role == ROLE_TAB   ? "tab"
                                                 : "offscreen";
        if (!type.n || str_eq(type, str_c(is)))
            out[n++] = page_web(peer_page(p));
    }
    return n;
}

/**
 * Free a listener.
 * @param l (ExtListener*)
 * @return (void)
 */
static void listener_free(ExtListener* l) {
    vec_free(&l->urls);
    arena_free(&l->a);
    free(l);
}

/**
 * Remove a context that has ended, or end it.
 * @param p (ExtPeer*)
 * @return (void)
 */
void peer_end(ExtPeer* p) {
    for (size_t i = 0; i < peers.n; i++)
        if (peers.p[i] == p) {
            vec_remove(&peers, i);
            break;
        }
    peer_gone(p);
    if (p->far)
        far_peer_end(p);
    if (p->ctx)
        ctx_close(p->ctx);
    while (p->listeners.n)
        listener_free(vec_pop(&p->listeners));
    vec_free(&p->listeners);
    if (p->in)
        web_inbox_unref(p->in);
    free(p);
}

/**
 * Make a context in a window.
 * @param e (Ext*)
 * @param p (Page*)
 * @param w (Web*) its window or a world of it
 * @param role (ExtRole)
 * @param host (const char*) what its addresses begin with
 * @return (ExtPeer*)
 */
static ExtPeer* peer_new(Ext* e, Page* p, Web* w, ExtRole role, const char* host) {
    ExtPeer* x     = xcalloc(1, sizeof *x);
    const Tab* tab = role == ROLE_BACK || role == ROLE_OFFSCREEN ? NULL : tab_of_page(p);
    char base[64];
    *x = (ExtPeer){.id   = next_ctx++,
                   .e    = e,
                   .role = (u8)role,
                   .page = page_serial(p),
                   .doc  = page_document_id(p),
                   .tab  = tab ? tab->id : 0,
                   .in   = web_inbox_ref(web_inbox(w))};
    snprintf(base, sizeof base, "chrome-extension://%s", host);
    x->ctx = ctx_new(w, e->sh, x->id, role == ROLE_SCRIPT ? CTX_SCRIPT : CTX_PAGE, str_c(base));
    vec_push(&peers, x);
    return x;
}

/**
 * Read what came after the function in addListener, for events about addresses.
 * @param l (ExtListener*)
 * @return (void)
 */
static void listener_read(ExtListener* l) {
    const Json* j    = json_parse(&l->a, l->rest);
    const Json* f    = j && j->type == JSON_ARRAY ? j->child : NULL;
    const Json* spec = f ? f->next : NULL;
    l->tab           = (int)CLAMP(json_num(f, "tabId", -1), -1, 2e9);
    l->filtered      = json_get(f, "urls") != NULL;
    patterns_read(json_get(f, "urls"), &l->urls);
    const Json* types = json_get(f, "types");
    for (const Json* t = types && types->type == JSON_ARRAY ? types->child : NULL; t; t = t->next)
        for (int k = 0; kind_names[k]; k++)
            if (str_eq(str_c(kind_names[k]), t->text))
                l->kinds |= 1u << k;
    for (const Json* x = spec && spec->type == JSON_ARRAY ? spec->child : NULL; x; x = x->next) {
        l->blocking |= str_eq(x->text, S("blocking"));
        l->headers |= str_eq(x->text, S("requestHeaders")) || str_eq(x->text, S("responseHeaders"));
        l->body |= str_eq(x->text, S("requestBody"));
    }
}

/**
 * A context listens to an event from now on.
 * @param p (ExtPeer*)
 * @param m (const ExtWire*)
 * @return (void)
 */
static void listen_add(ExtPeer* p, const ExtWire* m) {
    if (p->listeners.n > 2000)
        return;
    ExtListener* l = xcalloc(1, sizeof *l);
    l->n           = (u32)m->n;
    l->tab         = -1;
    l->event       = arena_str(&l->a, m->name);
    l->rest        = arena_str(&l->a, m->body);
    if (m->body.n > 2)
        listener_read(l);
    vec_push(&p->listeners, l);
    if (p->role == ROLE_WORKER && !map_has(&p->e->wants, m->name)) {
        map_set(&p->e->wants, m->name, p->e);
        ext_save(p->e);
    }
    if (str_starts(m->name, S("webRequest.")))
        net_start();
}

/**
 * Return the inbox of a worker that has begun.
 * @param ctx (u32)
 * @return (WebInbox*) with a reference, or NULL
 */
static WebInbox* hired_inbox(u32 ctx) {
    WebInbox* in = NULL;
    pthread_mutex_lock(&hired.mu);
    for (size_t i = 0; i < hired.list.n; i++)
        if (hired.list.p[i].ctx == ctx && hired.list.p[i].in)
            in = web_inbox_ref(hired.list.p[i].in);
    pthread_mutex_unlock(&hired.mu);
    return in;
}

/**
 * Take a message of a context.
 * @param m (const ExtWire*)
 * @return (void)
 */
static void take(const ExtWire* m) {
    ExtPeer* p = peer_find(m->ctx);
    if (!p && m->kind == WIRE_ANSWER)
        ext_message(NULL, m);
    if (!p)
        return;
    if (p->role == ROLE_WORKER) {
        p->e->back.used = now_ms();
        if (!p->in && !(p->in = hired_inbox(p->id)))
            return;
    }
    switch (m->kind) {
    case WIRE_LISTEN:
        listen_add(p, m);
        break;
    case WIRE_UNLISTEN:
        for (size_t i = 0; i < p->listeners.n; i++)
            if (p->listeners.p[i]->n == m->n) {
                listener_free(p->listeners.p[i]);
                vec_remove(&p->listeners, i);
                break;
            }
        break;
    case WIRE_READY:
        p->e->back.ready = true;
        for (size_t i = 0; i < p->e->back.queue.n; i++)
            peer_send(p, p->e->back.queue.p[i]);
        vec_free(&p->e->back.queue);
        break;
    case WIRE_GONE:
        peer_end(p);
        break;
    default:
        ext_message(p, m);
    }
}

/**
 * Hook of the threads of workers: give ours their chrome object.
 * @param w (Web*)
 * @param name (Str)
 * @param url (Str)
 * @return (void*) the context, or NULL
 */
static void* worker_begin(Web* w, Str name, Str url) {
    ExtCtx* c = NULL;
    UNUSED(url);
    pthread_mutex_lock(&hired.mu);
    for (size_t i = 0; i < hired.list.n && !c; i++) {
        Hired* h = &hired.list.p[i];
        char base[64];
        if (h->in || !str_eq(str_c(h->key), name))
            continue;
        h->in = web_inbox_ref(web_inbox(w));
        snprintf(base, sizeof base, "chrome-extension://%s", h->sh->id);
        c = ctx_new(w, h->sh, h->ctx, CTX_WORKER, str_c(base));
    }
    pthread_mutex_unlock(&hired.mu);
    return c;
}

/**
 * Hook of the threads of workers: the script has run, and its listeners are known.
 * @param c (void*)
 * @return (void)
 */
static void worker_ran(void* c) { wire_up(wire_new(WIRE_READY, ctx_id(c), 0, S(""), S(""))); }

/**
 * Hook of the threads of workers: the end.
 * @param c (void*)
 * @return (void)
 */
static void worker_end(void* c) {
    wire_up(wire_new(WIRE_GONE, ctx_id(c), 0, S(""), S("")));
    ctx_close(c);
}

/**
 * Forget a worker.
 * @param ctx (u32)
 * @return (void)
 */
static void hired_drop(u32 ctx) {
    pthread_mutex_lock(&hired.mu);
    for (size_t i = 0; i < hired.list.n; i++)
        if (hired.list.p[i].ctx == ctx) {
            web_inbox_unref(hired.list.p[i].in);
            shared_unref(hired.list.p[i].sh);
            vec_remove(&hired.list, i);
            break;
        }
    if (!hired.list.n)
        vec_free(&hired.list);
    pthread_mutex_unlock(&hired.mu);
}

/**
 * Start the worker of an extension from its hidden page.
 * @param e (Ext*)
 * @param p (Page*)
 * @param cx (JSContext*)
 * @return (void)
 */
static void worker_make(Ext* e, Page* p, JSContext* cx) {
    Buf url = {0};
    Hired h = {.sh = shared_ref(e->sh), .ctx = e->back.ctx};
    u64 key[2];
    os_random(key, sizeof key);
    snprintf(h.key, sizeof h.key, "%016llx%016llx", (unsigned long long)key[0],
             (unsigned long long)key[1]);
    pthread_mutex_lock(&hired.mu);
    vec_push(&hired.list, h);
    pthread_mutex_unlock(&hired.mu);
    buf_printf(&url, "chrome-extension://%s/" STR_FMT, e->id, STR_ARG(e->m->worker));
    JSValue opt = js_object(cx);
    js_put(cx, opt, S("name"), js_string(cx, str_c(h.key)));
    if (e->m->module)
        js_put(cx, opt, S("type"), js_string(cx, S("module")));
    const JSValue args[] = {js_string(cx, buf_str(&url)), opt};
    if (js_is_exception(js_construct(cx, js_get(cx, js_global(cx), S("Worker")), 2, args)))
        web_dispatch_error(page_web(p), js_take_exception(cx));
    buf_free(&url);
}

typedef struct Hidden {
    char id[33];
} Hidden;

typedef struct Dying {
    Page* page;
    void* host;
} Dying;

static VEC(Dying) dying;

/**
 * PageHost: a hidden page opens a window.
 * @param ud (void*)
 * @param url (Str)
 * @param target (Str)
 * @param foreground (bool)
 * @return (Page*)
 */
static Page* hidden_open(void* ud, Str url, Str target, bool foreground) {
    UNUSED(ud);
    UNUSED(target);
    Tab* t = app.wins.n ? win_open(app_front(), url, foreground, -1) : NULL;
    return t ? t->page : NULL;
}

/**
 * PageHost: a hidden page or its worker writes to the console. The last error is kept for the page
 * about extensions.
 * @param ud (void*)
 * @param level (int)
 * @param text (Str)
 * @param file (Str)
 * @param line (int)
 * @return (void)
 */
static void hidden_console(void* ud, int level, Str text, Str file, int line) {
    Ext* e = ext_find(str_c(((Hidden*)ud)->id));
    LOGI("ext", "%s: " STR_FMT " (" STR_FMT ":%d)", ((Hidden*)ud)->id, STR_ARG(str_cut(text, 2000)),
         STR_ARG(file), line);
    if (!e || level < 3)
        return;
    free(e->note);
    e->note = str_dupz(str_cut(text, 300));
}

/**
 * Make a hidden page.
 * @param e (Ext*)
 * @param b (ExtBack*)
 * @param path (Str) of a file of the extension
 * @return (void)
 */
void ext_page_open(Ext* e, ExtBack* b, Str path) {
    PageHost h = {.open = hidden_open, .console = hidden_console};
    Buf url    = {0};
    Hidden* x  = xcalloc(1, sizeof *x);
    memcpy(x->id, e->id, sizeof x->id);
    h.ud     = x;
    b->host  = x;
    b->page  = page_new(app.b, &h, PAGE_W, PAGE_H, 1);
    b->ready = false;
    b->used  = now_ms();
    buf_printf(&url, "chrome-extension://%s/" STR_FMT, e->id, STR_ARG(path));
    PG(page_navigate(b->page, buf_str(&url)));
    buf_free(&url);
}

/**
 * Close a hidden page, and with it the worker that it owns. The page itself goes with the next
 * pump.
 * @param b (ExtBack*)
 * @return (void)
 */
void ext_back_close(ExtBack* b) {
    if (!b->page)
        return;
    vec_push(&dying, (Dying){b->page, b->host});
    const u32 serial = page_serial(b->page);
    for (size_t i = peers.n; i-- > 0;)
        if (i < peers.n && (peers.p[i]->page == serial ||
                            (peers.p[i]->role == ROLE_WORKER && peers.p[i]->id == b->ctx)))
            peer_end(peers.p[i]);
    hired_drop(b->ctx);
    for (size_t i = 0; i < b->queue.n; i++)
        free(b->queue.p[i]);
    vec_free(&b->queue);
    *b = (ExtBack){.failed = b->failed};
}

/**
 * Free the hidden pages that were closed.
 * @return (void)
 */
static void bury(void) {
    while (dying.n) {
        const Dying x = vec_pop(&dying);
        PG(page_free(x.page));
        free(x.host);
    }
    vec_free(&dying);
}

/**
 * Start the background page or worker unless it is there.
 * @param e (Ext*)
 * @return (void)
 */
void back_wake(Ext* e) {
    ExtBack* b = &e->back;
    b->used    = now_ms();
    if (b->page || b->failed || !e->on || !e->m->has_back)
        return;
    ext_page_open(e, b, e->m->back_page.n ? e->m->back_page : S("_generated_background_page.html"));
    if (!e->m->worker.n)
        return;
    ExtPeer* x = xcalloc(1, sizeof *x);
    b->ctx     = next_ctx++;
    *x         = (ExtPeer){.id = b->ctx, .e = e, .role = ROLE_WORKER};
    vec_push(&peers, x);
}

/**
 * Put the scripts of a manifest into the background page, which is made of nothing else.
 * @param e (Ext*)
 * @param p (Page*)
 * @return (void)
 */
static void back_scripts(Ext* e, Page* p) {
    Document* d   = page_document(p);
    Element* body = doc_body(d);
    for (size_t i = 0; body && i < e->m->back_scripts.n; i++) {
        Element* s = el_new(d, NS_HTML, T_script);
        el_set(s, A_src, e->m->back_scripts.p[i]);
        node_append(&body->n, &s->n);
        page_prepare_script(p, s, false);
    }
}

/**
 * Tell whether this version of an extension has not run yet.
 * @param e (const Ext*)
 * @return (bool)
 */
static bool is_changed(const Ext* e) { return !e->last || !str_eq(str_c(e->last), e->m->number); }

/**
 * Tell an extension that the browser has started, or that it was installed.
 * @param e (Ext*)
 * @return (void)
 */
static void tell_start(Ext* e) {
    Buf b = {0};
    if (e->boots)
        ext_fire(e, S("runtime.onStartup"), S("[]"));
    e->boots = false;
    if (!is_changed(e))
        return;
    buf_printf(&b, "[{\"reason\":\"%s\"", e->last ? "update" : "install");
    if (e->last)
        json_field(&b, "previousVersion", str_c(e->last));
    buf_puts(&b, S("}]"));
    free(e->last);
    e->last = str_dupz(e->m->number);
    ext_save(e);
    ext_fire(e, S("runtime.onInstalled"), buf_str(&b));
    buf_free(&b);
}

/**
 * Tell whether scripts of an extension may be in a document.
 * @param e (const Ext*)
 * @param d (const ExtDoc*)
 * @return (bool)
 */
bool doc_open_to(const Ext* e, const ExtDoc* d) {
    return !d->failed && !str_starts(d->counts, S("chrome-extension:")) &&
           !str_starts(d->counts, S("about:")) && ext_allowed(e, page_url(page_top(d->p))->href);
}

/**
 * Return the context of the content scripts of an extension in a page.
 * @param e (Ext*)
 * @param p (Page*)
 * @param make (bool) when there is none yet
 * @return (ExtPeer*) or NULL
 */
ExtPeer* script_peer(Ext* e, Page* p, bool make) {
    char host[33];
    for (size_t i = 0; i < peers.n; i++)
        if (peers.p[i]->e == e && peers.p[i]->role == ROLE_SCRIPT &&
            peers.p[i]->page == page_serial(p) && peers.p[i]->doc == page_document_id(p))
            return peers.p[i];
    Web* w = make ? web_world(page_web(p), e, e->m->version < 3) : NULL;
    if (!w)
        return NULL;
    ext_disguise(e, page_url(page_top(p))->href, host);
    return peer_new(e, p, w, ROLE_SCRIPT, host);
}

/**
 * Return a sheet of an extension. It is parsed once, unless it names files of the extension, which
 * every site knows by another host.
 * @param e (Ext*)
 * @param path (Str)
 * @param user (bool)
 * @param p (Page*) where it is for
 * @return (Sheet*) with a reference, or NULL
 */
Sheet* ext_sheet(Ext* e, Str path, bool user, Page* p) {
    static const Str mark = S("__MSG_@@extension_id__");
    Arena a               = {0};
    Str key               = arena_printf(&a, "%d" STR_FMT, user, STR_ARG(rooted(path)));
    Sheet* s              = map_get(&e->sheets, key);
    Str text              = s ? S("") : ext_file(e, path);
    if (s)
        sheet_ref(s);
    else if (str_find(text, mark) >= 0) {
        Buf b = {0};
        char host[33];
        ext_disguise(e, page_url(page_top(p))->href, host);
        for (ptrdiff_t at; (at = str_find(text, mark)) >= 0;) {
            buf_puts(&b, str_sub(text, 0, (size_t)at));
            buf_puts(&b, str_c(host));
            text = str_sub(text, (size_t)at + mark.n, text.n);
        }
        buf_puts(&b, text);
        s = sheet_parse(buf_str(&b), S(""), user ? ORIGIN_USER : ORIGIN_AUTHOR);
        buf_free(&b);
    } else if (text.n && (s = sheet_parse(text, S(""), user ? ORIGIN_USER : ORIGIN_AUTHOR))) {
        map_set(&e->sheets, key, s);
        sheet_ref(s);
    }
    arena_free(&a);
    return s;
}

/**
 * Tell whether a content script belongs into a document.
 * @param s (const ExtScript*)
 * @param d (const ExtDoc*)
 * @param u (const Url*) the address that counts
 * @return (bool)
 */
bool script_fits(const ExtScript* s, const ExtDoc* d, const Url* u) {
    if ((d->parent >= 0 && !s->all_frames) || (!s->about_blank && d->blank) ||
        !patterns_fit(&s->matches, u) || patterns_fit(&s->excludes, u))
        return false;
    bool fits = !s->globs.n;
    for (size_t i = 0; i < s->globs.n && !fits; i++)
        fits = glob_fits(s->globs.p[i], u->href, true);
    for (size_t i = 0; i < s->not_globs.n && fits; i++)
        fits = !glob_fits(s->not_globs.p[i], u->href, true);
    return fits;
}

/**
 * Run a content script in a page, or put its sheets there.
 * @param e (Ext*)
 * @param s (const ExtScript*)
 * @param p (Page*)
 * @param sheets (bool)
 * @return (void)
 */
static void script_put(Ext* e, const ExtScript* s, Page* p, bool sheets) {
    const u32 doc = page_document_id(p), serial = page_serial(p);
    for (size_t i = 0; sheets && i < s->css.n; i++) {
        Sheet* css = ext_sheet(e, s->css.p[i], s->user_css, p);
        if (css)
            page_inject_sheet(p, css, s->user_css);
        if (css)
            sheet_unref(css);
    }
    for (size_t i = 0; !sheets && i < s->js.n; i++) {
        if (browser_page(app.b, serial) != p || page_document_id(p) != doc || !page_web(p))
            return;
        Web* w = page_web(p);
        if (!s->main_world) {
            if (!script_peer(e, p, true))
                return;
            w = web_world(page_web(p), e, e->m->version < 3);
        }
        Str text = ext_file(e, s->js.p[i]);
        Buf url  = {0};
        buf_printf(&url, "chrome-extension://%s/" STR_FMT, e->id, STR_ARG(rooted(s->js.p[i])));
        web_run_script(w, text, buf_str(&url), 1, NULL);
        buf_free(&url);
    }
}

/**
 * Run what extensions want to run in a page at some time.
 * @param p (Page*)
 * @param at (ExtRunAt)
 * @return (void)
 */
static void scripts_run(Page* p, ExtRunAt at) {
    const u32 doc = page_document_id(p);
    for (size_t i = 0; i < exts.n; i++) {
        Ext* e         = exts.p[i];
        const ExtDoc d = doc_near(p);
        Url u;
        if (!e->on || !doc_open_to(e, &d) || !url_parse(d.counts, NULL, &u))
            continue;
        for (int sheets = at == RUN_START; sheets >= 0; sheets--)
            for (size_t k = 0; k < e->m->scripts.n + e->added.n && page_document_id(p) == doc;
                 k++) {
                const ExtScript* s =
                    k < e->m->scripts.n ? &e->m->scripts.p[k] : &e->added.p[k - e->m->scripts.n]->s;
                if ((sheets || s->run_at == at) && script_fits(s, &d, &u) &&
                    (k < e->m->scripts.n || ext_may(e, &u)))
                    script_put(e, s, p, sheets);
            }
        url_free(&u);
    }
}

/**
 * Give a page of an extension its chrome object.
 * @param p (Page*)
 * @return (void)
 */
static void own_page(Page* p) {
    bool disguised;
    Ext* e = ext_behind(page_url(p)->host, &disguised);
    if (!e || !e->on || page_sandboxed_origin(p) || !page_web(p))
        return;
    const Tab* t       = tab_of_page(p);
    const ExtRole role = e->back.page == p        ? ROLE_BACK
                         : e->offscreen.page == p ? ROLE_OFFSCREEN
                         : t && t->win && t->win->peek == t && !page_parent(p) && t->popup[0]
                             ? ROLE_POPUP
                             : ROLE_TAB;
    if (role == ROLE_BACK && e->m->worker.n) {
        worker_make(e, p, web_context(page_web(p)));
        return;
    }
    char host[33];
    snprintf(host, sizeof host, STR_FMT, STR_ARG(page_url(p)->host));
    peer_new(e, p, page_web(p), role, host);
}

/**
 * Plan the scripts for document_idle of a page, or run them.
 * @param p (Page*)
 * @param now (bool)
 * @return (void)
 */
static void idle_plan(Page* p, bool now) {
    const u32 doc = page_document_id(p);
    size_t i      = 0;
    while (i < idlers.n && idlers.p[i].doc != doc)
        i++;
    if (!now && i == idlers.n)
        vec_push(&idlers, (Idler){page_serial(p), doc, now_ms() + IDLE_MS});
    if (now && i < idlers.n) {
        vec_remove(&idlers, i);
        scripts_run(p, RUN_IDLE);
    }
}

/**
 * DocumentHooks: something happened to a document.
 * @param ud (void*)
 * @param p (Page*)
 * @param phase (DocPhase)
 * @param doc (u32)
 * @param url (Str)
 * @return (void)
 */
static void on_phase(void* ud, Page* p, DocPhase phase, u32 doc, Str url) {
    UNUSED(ud);
    const bool own = phase != DOC_LEFT && url_is_extension(page_url(p));
    if (phase == DOC_LEFT) {
        for (size_t i = peers.n; i-- > 0;)
            if (i < peers.n && peers.p[i]->doc == doc && peers.p[i]->page == page_serial(p))
                peer_end(peers.p[i]);
        doc_gone(doc);
        script_doc_gone(doc);
        if (doc == page_document_id(p))
            net_page_left(page_serial(p));
        return;
    }
    const ExtDoc d = doc_near(p);
    nav_phase(&d, phase, url);
    if (phase == DOC_STARTED) {
        net_page_started(p);
        if (own)
            own_page(p);
        else
            scripts_run(p, RUN_START);
    } else if (phase == DOC_CONTENT && !own) {
        idle_plan(p, false);
        scripts_run(p, RUN_END);
    } else if (phase == DOC_COMPLETE && !own)
        idle_plan(p, true);
    for (size_t i = 0; own && i < exts.n; i++) {
        Ext* e = exts.p[i];
        if (e->offscreen.page == p && e->offscreen.call && phase == DOC_COMPLETE) {
            reply_done(e->offscreen.ctx, e->offscreen.call, S(""));
            e->offscreen.call = 0;
        }
        if (e->back.page != p || e->m->worker.n)
            continue;
        if (phase == DOC_CONTENT && !e->m->back_page.n)
            back_scripts(e, p);
        if (phase == DOC_COMPLETE) {
            e->back.ready = true;
            tell_start(e);
        }
    }
}

/**
 * DocumentHooks: tell whether an extension works in a document. Its scripts there, their ports and
 * what it knows of the tab would be about a page that is not shown.
 * @param ud (void*)
 * @param p (Page*)
 * @return (bool)
 */
static bool in_use(void* ud, Page* p) {
    UNUSED(ud);
    const Url* u = page_url(p);
    bool any     = url_is_extension(u);
    for (size_t i = 0; i < peers.n && !any; i++)
        any = peers.p[i]->page == page_serial(p) && peers.p[i]->doc == page_document_id(p);
    for (size_t i = 0; i < exts.n && !any; i++)
        any = exts.p[i]->on && ext_may(exts.p[i], u) && ext_allowed(exts.p[i], u->href);
    return any;
}

/**
 * Listen to documents and requests as long as there is an extension that is on.
 * @return (void)
 */
static void hooks_set(void) {
    bool any = false;
    for (size_t i = 0; i < exts.n; i++)
        any |= exts.p[i]->on;
    DocumentHooks h = {0};
    if (any)
        h = (DocumentHooks){
            .phase = on_phase, .socket = ext_refuses, .connect = ext_no_connect, .in_use = in_use};
    block_ext_hooks(&h);
    browser_drop_resting(app.b);
    net_start();
}

/**
 * An extension was installed or switched on.
 * @param e (Ext*)
 * @return (void)
 */
void ext_start(Ext* e) {
    e->back.failed = false;
    ext_rules_ready(e);
    hooks_set();
    back_wake(e);
    if (e->m->worker.n)
        tell_start(e);
}

/**
 * An extension is switched off or goes away: all that it runs ends.
 * @param e (Ext*)
 * @return (void)
 */
void ext_stop(Ext* e) {
    script_ext_gone(e);
    far_ext_gone(e);
    ext_back_close(&e->offscreen);
    ext_back_close(&e->back);
    for (size_t i = peers.n; i-- > 0;)
        if (i < peers.n && peers.p[i]->e == e)
            peer_end(peers.p[i]);
    const bool on = e->on;
    e->on         = false;
    hooks_set();
    e->on = on;
}

/**
 * Load the extensions of the profile. Background pages that have to run begin with the first pump,
 * after the window is there.
 * @return (void)
 */
void ext_init(void) {
    static const WebWorkerHooks hooks = {worker_begin, worker_ran, worker_end};
    ext_load_all();
    web_set_worker_hooks(&hooks);
    ctx_host(&(CtxHost){wire_up, ext_windows});
    pthread_mutex_lock(&up.mu);
    up.net = browser_net(app.b);
    pthread_mutex_unlock(&up.mu);
    if (!exts.n)
        return;
    for (size_t i = 0; crash_careful() && i < exts.n; i++) {
        Ext* e = exts.p[i];
        if (!e->on)
            continue;
        e->on = false;
        free(e->note);
        e->note =
            str_dupz(tr_text(S("It was switched off because the browser stopped several times in a "
                               "row. You can switch it on again.")));
        ext_save(e);
    }
    for (size_t i = 0; i < exts.n; i++)
        ext_rules_ready(exts.p[i]);
    hooks_set();
    ext_begun = false;
}

/**
 * End everything; the tabs are gone, the browser is still there.
 * @return (void)
 */
void ext_free(void) {
    ext_page_end();
    for (size_t i = 0; i < exts.n; i++)
        ext_stop(exts.p[i]);
    native_end();
    pthread_mutex_lock(&up.mu);
    up.net = NULL;
    for (size_t i = 0; i < up.q.n; i++)
        free(up.q.p[i]);
    vec_free(&up.q);
    pthread_mutex_unlock(&up.mu);
    tabs_watch_end();
    net_end();
    far_docs_end();
    bury();
    vec_free(&peers);
    vec_free(&idlers);
    ext_free_all();
    ctx_end();
}

/**
 * Take what the scripts sent.
 * @return (void)
 */
static void drain(void) {
    pthread_mutex_lock(&up.mu);
    VEC(ExtWire*) q = {up.q.p, up.q.n, up.q.cap};
    memset(&up.q, 0, sizeof up.q);
    pthread_mutex_unlock(&up.mu);
    for (size_t i = 0; i < q.n; i++) {
        take(q.p[i]);
        free(q.p[i]);
    }
    vec_free(&q);
}

/**
 * Run the hidden pages of an extension, and end a worker that has nothing to do.
 * @param e (Ext*)
 * @param now (f64)
 * @param budget (f64)
 * @return (f64) when to call again
 */
static f64 back_run(Ext* e, f64 now, f64 budget) {
    f64 next         = INFINITY;
    ExtBack* both[2] = {&e->back, &e->offscreen};
    for (int i = 0; i < 2; i++) {
        if (!both[i]->page)
            continue;
        PG(page_step(both[i]->page, budget));
        next = MIN(next, both[i]->page ? page_next_wake(both[i]->page) : INFINITY);
    }
    if (!e->back.ctx)
        return next;
    const f64 limit = !e->back.ready || peer_busy(e->back.ctx) ? WORKER_STUCK_MS : WORKER_IDLE_MS;
    if (now - e->back.used <= limit)
        next = MIN(next, e->back.used + limit + 1);
    else if (limit == WORKER_IDLE_MS && native_talks(e->back.ctx))
        e->back.used = now;
    else
        ext_back_close(&e->back);
    return next;
}

/**
 * Do what extensions have to do now.
 * @param now (f64)
 * @param budget (f64)
 * @return (f64) when to call again
 */
f64 ext_pump(f64 now, f64 budget) {
    if (app.prof.incognito)
        return INFINITY;
    ext_page_pump();
    far_docs_pump();
    if (!exts.n && !dying.n)
        return INFINITY;
    if (!ext_begun && app.wins.n) {
        ext_begun = true;
        for (size_t i = 0; i < exts.n; i++) {
            Ext* e   = exts.p[i];
            e->boots = true;
            if (e->on && (!e->m->worker.n || is_changed(e)))
                back_wake(e);
            if (e->on && e->m->worker.n)
                tell_start(e);
        }
    }
    f64 next = INFINITY;
    bury();
    drain();
    for (size_t i = 0; i < idlers.n; i++) {
        const Idler x = idlers.p[i];
        next          = MIN(next, x.due);
        if (x.due > now)
            continue;
        Page* p = browser_page(app.b, x.page);
        if (p && page_document_id(p) == x.doc)
            PG(idle_plan(p, true));
        else
            vec_remove(&idlers, i);
        next = now;
        break;
    }
    for (size_t i = 0; i < exts.n; i++)
        next = MIN(next, back_run(exts.p[i], now, budget / 2));
    tabs_watch();
    next = MIN(next, MIN(native_pump(), MIN(alarms_run(wall_ms()), ext_popup_pump(now))));
    pthread_mutex_lock(&up.mu);
    next = up.q.n ? now : next;
    pthread_mutex_unlock(&up.mu);
    return MIN(next, ext_save_pump(now));
}
