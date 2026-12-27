#include "reader_page.h"
#include <math.h>
#include <stdio.h>

enum { EARLY_MS = 400, LATER_MS = 900, TRIES = 3, REST = 40 };

typedef struct Watched {
    Browser* b;
    u32 page, doc;
    int tries;
    u64 seen;
    f64 due;
    bool is;
} Watched;

static VEC(Watched) g_tabs;
static VEC(ReaderPage*) g_readers;

/**
 * Find the reader that has a page.
 * @param p (const Page*) a reader page
 * @return (ReaderPage*) or NULL
 */
static ReaderPage* reader_of(const Page* p) {
    for (size_t i = 0; i < g_readers.n; i++)
        if (g_readers.p[i]->page == p)
            return g_readers.p[i];
    return NULL;
}

/**
 * Forget a tab.
 * @param page (u32) page_serial
 * @return (void)
 */
static void unwatch(u32 page) {
    for (size_t i = g_tabs.n; i-- > 0;)
        if (g_tabs.p[i].page == page)
            vec_remove(&g_tabs, i);
}

/**
 * Something happened to a document: look at it in a while.
 * @param b (Browser*)
 * @param p (Page*)
 * @param phase (DocPhase)
 * @param doc (u32)
 * @return (void)
 */
void reader_far_phase(Browser* b, Page* p, DocPhase phase, u32 doc) {
    if (page_parent(p) || reader_of(p))
        return;
    if (phase == DOC_STARTED) {
        unwatch(page_serial(p));
        if (!page_failed(p))
            vec_push(&g_tabs, ((Watched){.b = b, .page = page_serial(p), .doc = doc}));
    }
    for (size_t i = 0; i < g_tabs.n; i++) {
        Watched* t = &g_tabs.p[i];
        if (t->page != page_serial(p) || t->doc != doc || phase == DOC_LEFT || phase == DOC_GOING)
            continue;
        t->due   = now_ms();
        t->tries = 0;
    }
}

/**
 * Look for an article in the page of a tab.
 * @param t (Watched*)
 * @param p (Page*)
 * @param now (f64)
 * @return (void)
 */
static void look(Watched* t, Page* p, f64 now) {
    Document* d       = page_document(p);
    const Str state   = page_ready_state(p);
    const bool coming = str_eq(state, S("loading")), done = str_eq(state, S("complete"));
    const bool was = t->is;
    if (d->version != t->seen && !coming) {
        ArtScan s = {0};
        art_scan(&s, d);
        t->is = art_is_article(&s);
        art_scan_free(&s);
        t->seen = d->version;
    }
    const f64 took = now_ms() - now;
    t->due         = !done                ? now + MAX(EARLY_MS, took * REST)
                     : t->tries++ < TRIES ? now + LATER_MS * t->tries
                                          : INFINITY;
    if (was != t->is)
        page_article(p, t->is);
}

/**
 * Look at the tabs whose turn it is.
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 reader_far_pump(f64 now) {
    f64 next = INFINITY;
    for (size_t i = 0; i < g_tabs.n; i++) {
        Watched* t = &g_tabs.p[i];
        Page* p    = browser_page(t->b, t->page);
        if (!p || page_document_id(p) != t->doc || page_rests(p))
            continue;
        if (t->due <= now)
            look(t, p, now);
        next = MIN(next, t->due);
    }
    return next;
}

/**
 * RendererHost.reader.
 * @param p (Page*) the reader page
 * @param under (Page*) with the article, for READER_OPEN
 * @param what (ReaderDo)
 * @param look (Str)
 * @return (ReaderGot)
 */
ReaderGot reader_far_do(Page* p, Page* under, ReaderDo what, Str look) {
    ReaderPage* r = reader_of(p);
    if (what == READER_OPEN && !r) {
        r  = xcalloc(1, sizeof *r);
        *r = (ReaderPage){.under = under, .page = p};
        snprintf(r->look, sizeof r->look, STR_FMT, STR_ARG(look));
        vec_push(&g_readers, r);
        page_update_rendering(under);
        return !reader_page_open(r) ? READER_NONE : r->part ? READER_PART : READER_WHOLE;
    }
    if (!r || !r->pairs.n)
        return READER_NONE;
    if (what == READER_LOOK)
        reader_page_look(r, look);
    else if (what == READER_BACK)
        reader_page_back(r);
    return READER_WHOLE;
}

/**
 * RendererHost.reader_build.
 * @param p (Page*)
 * @param d (Document*)
 * @return (bool)
 */
bool reader_far_build(Page* p, Document* d) {
    ReaderPage* r = reader_of(p);
    return r && r->under && reader_page_build(r, p, d);
}

/**
 * RendererHost.reader_follow.
 * @param p (Page*)
 * @param url (Str)
 * @param go (Buf*)
 * @return (bool)
 */
bool reader_far_follow(Page* p, Str url, Buf* go) {
    const ReaderPage* r = reader_of(p);
    return r && reader_page_follow(r, url, go);
}

/**
 * RendererHost.gone: a page is about to be freed.
 * @param p (Page*)
 * @return (void)
 */
void reader_far_gone(Page* p) {
    unwatch(page_serial(p));
    for (size_t i = g_readers.n; i-- > 0;) {
        ReaderPage* r = g_readers.p[i];
        if (r->under == p)
            r->under = NULL;
        if (r->page != p)
            continue;
        vec_remove(&g_readers, i);
        art_pairs_free(&r->pairs);
        free(r);
    }
}
