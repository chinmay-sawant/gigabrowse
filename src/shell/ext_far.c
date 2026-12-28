#include "ext_far.h"
#include "window_priv.h"
#include <stdio.h>

enum { DOCS_MAX = 500, FIRST_ID = 1u << 31 };

typedef struct FarDoc {
    ExtDoc d;
    u32 top, view;
    u32 around;
} FarDoc;

static VEC(FarDoc*) g_docs;
static u32 g_next;

/**
 * Return the page of the tab of a document while it still shows that.
 * @param x (const FarDoc*)
 * @return (Page*) or NULL
 */
static Page* top_of_doc(const FarDoc* x) {
    Page* p = browser_page(app.b, x->top);
    return p && page_is_far(p) && page_document_id(p) == x->view ? p : NULL;
}

/**
 * Forget a document, with the contexts in it.
 * @param i (size_t)
 * @return (void)
 */
static void doc_drop(size_t i) {
    FarDoc* x    = g_docs.p[i];
    const u32 id = x->d.id;
    vec_remove(&g_docs, i);
    for (size_t k = peers.n; k-- > 0;)
        if (k < peers.n && peers.p[k]->far && peers.p[k]->doc == id)
            peer_end(peers.p[k]);
    doc_gone(id);
    script_doc_gone(id);
    free((char*)x->d.url.p);
    free((char*)x->d.counts.p);
    free(x);
}

/**
 * Describe a document of a renderer.
 * @param id (u32)
 * @param out (ExtDoc*) borrows its strings
 * @return (bool)
 */
bool far_doc(u32 id, ExtDoc* out) {
    for (size_t i = 0; i < g_docs.n; i++) {
        Page* p = g_docs.p[i]->d.id == id ? top_of_doc(g_docs.p[i]) : NULL;
        if (!p)
            continue;
        *out   = g_docs.p[i]->d;
        out->p = p;
        return true;
    }
    return false;
}

/**
 * Collect the documents of a tab that is in a renderer.
 * @param top (Page*)
 * @param out (ExtDocs*)
 * @return (void)
 */
void far_docs(Page* top, ExtDocs* out) {
    for (int frames = 0; frames < 2; frames++)
        for (size_t i = 0; i < g_docs.n; i++) {
            const Page* of = top_of_doc(g_docs.p[i]);
            if (of && (g_docs.p[i]->d.frame != 0) == frames && page_top((Page*)of) == top) {
                vec_push(out, g_docs.p[i]->d);
                out->p[out->n - 1].p = (Page*)of;
            }
        }
}

/**
 * Forget the documents of tabs that show something else, or nothing.
 * @return (void)
 */
void far_docs_pump(void) {
    for (size_t i = g_docs.n; i-- > 0;)
        if (i < g_docs.n && !top_of_doc(g_docs.p[i]))
            doc_drop(i);
}

/**
 * Forget all of them.
 * @return (void)
 */
void far_docs_end(void) {
    while (g_docs.n)
        doc_drop(g_docs.n - 1);
    vec_free(&g_docs);
}

/**
 * Find a document by its numbers in the renderer.
 * @param top (const Page*)
 * @param page (u32)
 * @param doc (u32)
 * @return (size_t) SIZE_MAX: there is none
 */
static size_t doc_find(const Page* top, u32 page, u32 doc) {
    for (size_t i = 0; i < g_docs.n; i++)
        if (g_docs.p[i]->top == page_serial(top) && g_docs.p[i]->d.page == page &&
            g_docs.p[i]->d.doc == doc)
            return i;
    return SIZE_MAX;
}

/**
 * Return the number that extensions know a frame by.
 * @param top (Page*) the page of the renderer that has it
 * @param page (u32) as that calls it
 * @return (int)
 */
static int frame_number(Page* top, u32 page) {
    enum { BITS = 15, MASK = (1 << BITS) - 1 };

    if (!page_parent(top))
        return (int)(page & ((1u << 2 * BITS) - 1));
    return (int)(1u << 2 * BITS | (page_serial(top) & MASK) << BITS | (page & MASK));
}

/**
 * Take in a document that begins.
 * @param top (Page*)
 * @param t (const ExtTold*)
 * @return (FarDoc*) NULL: the renderer may not have it
 */
static FarDoc* doc_add(Page* top, const ExtTold* t) {
    far_docs_pump();
    size_t n = 0;
    for (size_t i = g_docs.n; i-- > 0;)
        if (i < g_docs.n && g_docs.p[i]->top == page_serial(top)) {
            if (g_docs.p[i]->d.page == t->page)
                doc_drop(i);
            else
                n++;
        }
    const bool own = t->blank ? str_starts(t->url, S("about:")) : str_eq(t->url, t->counts);
    if (n >= DOCS_MAX || !t->page || !own || !page_host_speaks_for(top, t->counts))
        return NULL;
    const bool inner = t->parent || page_parent(top);
    FarDoc* x        = xcalloc(1, sizeof *x);
    *x               = (FarDoc){.top    = page_serial(top),
                                .view   = page_document_id(top),
                                .around = t->parent,
                                .d      = {.far    = true,
                                           .blank  = t->blank,
                                           .failed = t->failed,
                                           .frame  = inner ? frame_number(top, t->page) : 0,
                                           .parent = -1,
                                           .id     = FIRST_ID | (++g_next & INT32_MAX),
                                           .page   = t->page,
                                           .doc    = t->doc,
                                           .url    = str_c(str_dupz(t->url)),
                                           .counts = str_c(str_dupz(t->counts))}};
    for (size_t i = 0; t->parent && i < g_docs.n; i++)
        if (g_docs.p[i]->top == x->top && g_docs.p[i]->d.page == t->parent)
            x->d.parent = g_docs.p[i]->d.frame;
    if (inner && x->d.parent < 0)
        x->d.parent = 0;
    vec_push(&g_docs, x);
    return x;
}

/**
 * Return a number that is another one when the package of an extension is.
 * @param e (const Ext*)
 * @return (u64)
 */
static u64 key_of(const Ext* e) {
    return str_hash(e->m->text) ^ (u64)(uintptr_t)e->sh ^ (u64)e->m->messages.n;
}

/**
 * Make the context of an extension in a document of a renderer.
 * @param e (Ext*)
 * @param d (const ExtDoc*)
 * @return (u32) its number
 */
static u32 far_peer(Ext* e, const ExtDoc* d) {
    for (size_t i = 0; i < peers.n; i++)
        if (peers.p[i]->far && peers.p[i]->e == e && peers.p[i]->doc == d->id)
            return peers.p[i]->id;
    const Tab* tab = tab_of_page(d->p);
    ExtPeer* x     = xcalloc(1, sizeof *x);
    *x             = (ExtPeer){.id   = ext_next_ctx(),
                               .e    = e,
                               .role = ROLE_SCRIPT,
                               .page = page_serial(d->p),
                               .doc  = d->id,
                               .far  = true,
                               .tab  = tab ? tab->id : 0};
    vec_push(&peers, x);
    return x->id;
}

/**
 * Append what an extension runs in a document.
 * @param e (Ext*)
 * @param d (const ExtDoc*)
 * @param out (Buf*)
 * @return (bool) false: nothing
 */
static bool plan_for(Ext* e, const ExtDoc* d, Buf* out) {
    Url u;
    char host[33];
    VEC(ExtScript) fit = {0};
    bool isolated      = false;
    if (!e->on || !doc_open_to(e, d) || !url_parse(d->counts, NULL, &u))
        return false;
    for (size_t k = 0; k < e->m->scripts.n + e->added.n; k++) {
        const bool own     = k < e->m->scripts.n;
        const ExtScript* s = own ? &e->m->scripts.p[k] : &e->added.p[k - e->m->scripts.n]->s;
        if (!script_fits(s, d, &u) || !(own || ext_may(e, &u)))
            continue;
        vec_push(&fit, *s);
        isolated |= s->js.n && !s->main_world;
    }
    url_free(&u);
    if (fit.n) {
        ext_disguise(e, page_url(page_top(d->p))->href, host);
        ExtPlan x = {.id   = str_c(e->id),
                     .host = str_c(host),
                     .key  = key_of(e),
                     .ctx  = isolated ? far_peer(e, d) : 0,
                     .n    = (u32)fit.n,
                     .s    = fit.p};
        ext_pack_plan(&(Pack){.out = out}, &x);
    }
    const bool any = fit.n > 0;
    vec_free(&fit);
    return any;
}

/**
 * A document begins: answer with what extensions want to run in it.
 * @param top (Page*)
 * @param t (const ExtTold*)
 * @param out (Buf*)
 * @return (void)
 */
static void started(Page* top, const ExtTold* t, Buf* out) {
    const FarDoc* x = doc_add(top, t);
    ExtDoc d;
    Buf plans = {0};
    u32 n     = 0;
    if (x && far_doc(x->d.id, &d)) {
        nav_phase(&d, DOC_STARTED, d.url);
        if (!d.frame)
            net_page_started(top);
        for (size_t i = 0; i < exts.n; i++)
            n += plan_for(exts.p[i], &d, &plans);
    }
    pack_u32(&(Pack){.out = out}, n, UINT32_MAX);
    buf_puts(out, buf_str(&plans));
    buf_free(&plans);
}

/**
 * Something else has happened to a document.
 * @param top (Page*)
 * @param t (const ExtTold*)
 * @return (void)
 */
static void phase(Page* top, const ExtTold* t) {
    const size_t i = doc_find(top, t->page, t->doc);
    if (i == SIZE_MAX)
        return;
    if (t->phase == DOC_LEFT) {
        doc_drop(i);
        return;
    }
    FarDoc* x = g_docs.p[i];
    if (t->phase == DOC_MOVED && page_host_speaks_for(top, t->url)) {
        free((char*)x->d.url.p);
        x->d.url = str_c(str_dupz(t->url));
        if (!x->d.blank) {
            free((char*)x->d.counts.p);
            x->d.counts = str_c(str_dupz(t->url));
        }
    }
    ExtDoc d;
    if (t->phase > DOC_STARTED && far_doc(x->d.id, &d))
        nav_phase(&d, (DocPhase)t->phase, d.url);
}

/**
 * Append a file of an extension for the scripts of a page.
 * @param top (Page*)
 * @param f (const ExtFileAsk*)
 * @param out (Buf*)
 * @return (void)
 */
static void file_give(Page* top, const ExtFileAsk* f, Buf* out) {
    static const Str mark = S("__MSG_@@extension_id__");
    Ext* e                = ext_find(f->id);
    char host[33];
    if (!e || !e->on || !ext_allowed(e, page_url(page_top(top))->href))
        return;
    Str text = ext_file(e, f->path);
    if (f->css && str_find(text, mark) >= 0) {
        ext_disguise(e, page_url(page_top(top))->href, host);
        for (ptrdiff_t at; (at = str_find(text, mark)) >= 0;) {
            buf_puts(out, str_sub(text, 0, (size_t)at));
            buf_puts(out, str_c(host));
            text = str_sub(text, (size_t)at + mark.n, text.n);
        }
    }
    buf_puts(out, text);
}

/**
 * Take a message of a content script.
 * @param top (Page*)
 * @param p (Pack*)
 * @return (void)
 */
static void wire_take(Page* top, Pack* p) {
    ExtWire m = {0};
    ext_pack_wire(p, &m);
    const bool answer = m.kind == WIRE_ANSWER;
    if (p->bad || m.kind == WIRE_READY || m.kind == WIRE_GONE)
        return;
    const ExtPeer* x = peer_find(m.ctx);
    ExtDoc d;
    const bool own = x ? x->far && x->page == page_serial(top)
                       : answer && !m.ctx && far_doc(question_doc(m.n), &d) && d.p == top;
    if (own)
        ext_take(&m);
}

/**
 * PageHost.of_renderer with HOST_EXT.
 * @param top (Page*) the page of a tab
 * @param bytes (Str)
 * @param out (Buf*) or NULL
 * @return (void)
 */
void ext_far_said(Page* top, Str bytes, Buf* out) {
    Arena a       = {0};
    Pack p        = {.in = bytes, .mem = &a};
    ExtTold t     = {0};
    ExtFileAsk f  = {0};
    const u32 say = pack_u32(&p, 0, EXT_SAYS - 1);
    if (p.bad || app.prof.incognito || !tab_of_page(top) || page_browser(top) != app.b) {
        arena_free(&a);
        return;
    }
    if (say == EXT_WIRE)
        wire_take(top, &p);
    else if (say == EXT_STARTED || say == EXT_PHASE)
        ext_pack_told(&p, &t);
    else if (say == EXT_FILE)
        ext_pack_file(&p, &f);
    else if (say == EXT_SHARED)
        pack_text(&p, &f.id);
    if (!p.bad && say == EXT_STARTED && out)
        started(top, &t, out);
    else if (!p.bad && say == EXT_PHASE)
        phase(top, &t);
    else if (!p.bad && say == EXT_FILE && out)
        file_give(top, &f, out);
    else if (!p.bad && say == EXT_SHARED && out) {
        Ext* e = ext_find(f.id);
        if (e && e->on)
            ext_pack_shared(&(Pack){.out = out}, e->sh);
    }
    arena_free(&a);
}

/**
 * Begin with something for a renderer.
 * @param b (Buf*)
 * @param say (ExtSays)
 * @return (Pack)
 */
static Pack begin(Buf* b, ExtSays say) {
    Pack p = {.out = b};
    pack_u32(&p, say, UINT32_MAX);
    return p;
}

/**
 * Send bytes to the renderer of a page.
 * @param top (Page*) may be NULL
 * @param b (Buf*) freed
 * @return (void)
 */
static void post(Page* top, Buf* b) {
    if (top)
        page_host_call(top, HOST_EXT, buf_str(b), false, NULL);
    buf_free(b);
}

/**
 * Send a message to a content script.
 * @param p (ExtPeer*)
 * @param m (ExtWire*) taken
 * @return (void)
 */
void far_wire(ExtPeer* p, ExtWire* m) {
    ExtDoc d;
    Buf b = {0};
    if (far_doc(p->doc, &d)) {
        Pack to = begin(&b, EXT_WIRE);
        ext_pack_wire(&to, m);
        post(d.p, &b);
    }
    free(m);
}

/**
 * Run a script in a document; the answer to question n is what it gives.
 * @param e (Ext*)
 * @param d (const ExtDoc*)
 * @param main_world (bool)
 * @param n (u64)
 * @param code (Str)
 * @param url (Str)
 * @param function (bool)
 * @param args (Str)
 * @return (void)
 */
void far_run(Ext* e, const ExtDoc* d, bool main_world, u64 n, Str code, Str url, bool function,
             Str args) {
    char host[33];
    Buf b = {0};
    ext_disguise(e, page_url(d->p)->href, host);
    ExtRun r = {.id       = str_c(e->id),
                .host     = str_c(host),
                .key      = key_of(e),
                .n        = n,
                .ctx      = main_world ? 0 : far_peer(e, d),
                .page     = d->page,
                .doc      = d->doc,
                .function = function,
                .code     = code,
                .url      = url,
                .args     = args};
    Pack to  = begin(&b, EXT_RUN);
    ext_pack_run(&to, &r);
    post(d->p, &b);
}

/**
 * Put a sheet into a document, or take it out.
 * @param e (const Ext*)
 * @param d (const ExtDoc*)
 * @param what (u64) by which it is known when it is to go
 * @param css (Str)
 * @param user (bool)
 * @param on (bool)
 * @return (void)
 */
void far_sheet(const Ext* e, const ExtDoc* d, u64 what, Str css, bool user, bool on) {
    Buf b    = {0};
    Pack to  = begin(&b, EXT_SHEET);
    ExtPut s = {.id   = str_c(e->id),
                .css  = on ? css : S(""),
                .what = what,
                .page = d->page,
                .doc  = d->doc,
                .user = user,
                .on   = on};
    ext_pack_put(&to, &s);
    post(d->p, &b);
}

/**
 * A context of a content script ends.
 * @param p (const ExtPeer*)
 * @return (void)
 */
void far_peer_end(const ExtPeer* p) {
    ExtDoc d;
    Buf b = {0};
    if (!far_doc(p->doc, &d))
        return;
    Pack to = begin(&b, EXT_CLOSE);
    pack_u32(&to, p->id, UINT32_MAX);
    post(d.p, &b);
}

/**
 * Tell all renderers that have documents something about an extension.
 * @param e (const Ext*)
 * @param say (ExtSays)
 * @return (void)
 */
static void tell_all(const Ext* e, ExtSays say) {
    for (size_t i = 0; i < g_docs.n; i++) {
        Page* top = g_docs.p[i]->d.frame ? NULL : top_of_doc(g_docs.p[i]);
        Buf b     = {0};
        Str id    = str_c(e->id);
        u64 perms = atomic_load(&e->sh->perms);
        Pack to   = begin(&b, say);
        pack_text(&to, &id);
        if (say == EXT_PERMS)
            pack_raw(&to, &perms, sizeof perms);
        post(top, &b);
    }
}

/**
 * An extension is gone or switched off: its sheets leave the pages.
 * @param e (const Ext*)
 * @return (void)
 */
void far_ext_gone(const Ext* e) { tell_all(e, EXT_GONE); }

/**
 * An extension has other permissions.
 * @param e (const Ext*)
 * @return (void)
 */
void far_ext_perms(const Ext* e) { tell_all(e, EXT_PERMS); }
