#include "far.h"
#include "input.h"

/**
 * Do something with the reader page of a page that is far.
 * @param p (Page*) the reader page: a new one for READER_OPEN, else one that was opened
 * @param under (Page*) for READER_OPEN: the page with the article, which is far
 * @param what (ReaderDo)
 * @param look (Str) the classes of its root
 * @return (ReaderGot) READER_NONE also when its renderer does not answer
 */
ReaderGot page_reader(Page* p, Page* under, ReaderDo what, Str look) {
    enum { WAIT_MS = 5000 };

    if (what == READER_OPEN) {
        if (!page_is_far(under) || under->far->pr->lost || p->far)
            return READER_NONE;
        Far* f   = far_enter(under->far->pr, p, 0);
        f->reads = true;
        f->doc   = 1;
        far_view(p);
    }
    FmResult r;
    const FmCall q = {
        .what = FAR_READER, .a = what, .b = under ? under->far->number : 0, .text = look};
    return page_is_far(p) && far_call(p, q, &r, NULL, WAIT_MS) ? (ReaderGot)MIN(r.a, READER_PART)
                                                               : READER_NONE;
}

/**
 * Take over what a renderer says about readers: that there is an article, or where the user goes
 * from one.
 * @param f (Far*)
 * @param m (const FmAsk*)
 * @return (void)
 */
void far_reader_said(Far* f, const FmAsk* m) {
    if (far_up(f))
        return;
    PageHost* h      = &f->p->h;
    const bool local = str_starts(m->a, S("about:reader?t="));
    if (m->what == FAR_ARTICLE) {
        if (h->article && !f->reads && m->n >> 1 == f->doc)
            h->article(h->ud, m->n & 1);
    } else if (h->follow && f->reads && far_acted(f) && (local || far_may_go(f, m->a)))
        h->follow(h->ud, m->a);
}

/**
 * Have the host look at the words of a text that the user writes in a page.
 * @param f (Far*)
 * @param m (const FmAsk*)
 * @return (void)
 */
void far_spell_asked(Far* f, const FmAsk* m) {
    enum { TEXT_MOST = 64 << 10 };

    static u32 last;
    const PageHost* h = far_host(f);
    buf_puts(&f->pr->now, m->b);
    if (!h->spell || !m->n || f->p->hidden || f->pr->now.n > TEXT_MOST)
        return;
    f->spell_of = m->n;
    f->spell_as = ++last | 1u << 31;
    h->spell(h->ud, f->spell_as, buf_str(&f->pr->now));
}

/**
 * Give a renderer the answer about a text of its page.
 * @param p (Page*) one that is far
 * @param ticket (u32)
 * @param bad (const SpellSpan*)
 * @param n (size_t)
 * @return (bool) false: this page has not asked
 */
bool far_spelled(Page* p, u32 ticket, const SpellSpan* bad, size_t n) {
    Far* f = p->far;
    if (!ticket || f->spell_as != ticket) {
        bool ok = false;
        for (size_t i = 0; i < p->frames.n && !ok; i++)
            ok = p->frames.p[i]->far && far_spelled(p->frames.p[i], ticket, bad, n);
        return ok;
    }
    f->spell_as    = 0;
    const FmCall q = {
        .what = FAR_SPELLED, .a = f->spell_of, .text = {(const char*)bad, n * sizeof *bad}};
    far_call(p, q, NULL, NULL, 0);
    return true;
}

/**
 * PageHost.build_page of a reader page.
 * @param ud (void*) FarView
 * @param p (Page*)
 * @param d (Document*)
 * @param url (Str)
 * @param err (Str)
 * @return (bool)
 */
static bool h_build(void* ud, Page* p, Document* d, Str url, Str err) {
    return str_eq(url, S("about:reader")) && far_child.host->reader_build(p, d);
}

/**
 * PageHost.follow of a reader page.
 * @param ud (void*) FarView
 * @param url (Str)
 * @return (bool)
 */
static bool h_follow(void* ud, Str url) {
    const FarView* v = ud;
    Buf go           = {0};
    const bool on    = far_child.host->reader_follow(v->p, url, &go);
    if (on)
        far_child_tell(v, FAR_FOLLOW, 0, buf_str(&go), S(""));
    buf_free(&go);
    return on;
}

/**
 * Do what page_reader of the browser calls for.
 * @param v (FarView*) the reader page
 * @param q (const FmCall*)
 * @param look (Str)
 * @return (u32) ReaderGot
 */
u32 far_reader_called(FarView* v, const FmCall* q, Str look) {
    const FarView* under = q->a == READER_OPEN ? far_view_of(q->b) : NULL;
    if (!far_child.host || !far_child.host->reader || q->a > READER_BACK ||
        (q->a == READER_OPEN && (!under || !under->p || under == v || !v->p->v->initial)))
        return READER_NONE;
    if (under) {
        PageHost* h     = &v->p->h;
        h->build_page   = h_build;
        h->follow       = h_follow;
        h->user_sheets  = NULL;
        h->common_sheet = NULL;
        v->next_doc     = 1;
    }
    return far_child.host->reader(v->p, under ? under->p : NULL, (ReaderDo)q->a, look);
}

/**
 * Tell the browser whether a tab shows an article.
 * @param p (Page*)
 * @param is (bool)
 * @return (void)
 */
void page_article(Page* p, bool is) {
    const FarView* v = far_view_at(p);
    if (v)
        far_child_tell(v, FAR_ARTICLE, v->doc << 1 | is, S(""), S(""));
}
