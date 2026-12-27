#include "internal.h"

/**
 * Set what the host does in every document.
 * @param b (Browser*)
 * @param h (const DocumentHooks*)
 * @return (void)
 */
void browser_set_document_hooks(Browser* b, const DocumentHooks* h) { b->hooks = *h; }

/**
 * Find a page or frame by page_serial().
 * @param b (Browser*)
 * @param serial (u32)
 * @return (Page*)
 */
Page* browser_page(Browser* b, u32 serial) {
    for (size_t i = 0; serial && i < b->pages.n; i++)
        if (b->pages.p[i]->serial == serial)
            return b->pages.p[i]->dead ? NULL : b->pages.p[i];
    return NULL;
}

/**
 * Tell whether a page shows an error instead of what was asked for.
 * @param p (const Page*)
 * @return (bool)
 */
bool page_failed(const Page* p) { return p->v && p->v->is_error; }

/**
 * Tell the host about a document. DOC_STARTED comes once, and before the others; what it runs sees
 * a document in which nothing happens meanwhile.
 * @param v (View*)
 * @param phase (DocPhase)
 * @return (void)
 */
void view_phase(View* v, DocPhase phase) {
    const DocumentHooks* h = &v->b->hooks;
    if (!h->phase || (v->started && phase == DOC_STARTED))
        return;
    if (phase == DOC_LEFT) {
        if (v->started)
            h->phase(h->ud, v->p, phase, v->id, v->url.href);
        return;
    }
    if (!live(v) || (!v->started && phase != DOC_STARTED))
        return;
    v->started = true;
    v->in_script++;
    h->phase(h->ud, v->p, phase, v->id, v->url.href);
    v->in_script--;
}

/**
 * Parser hook: the root element is there.
 * @param view (void*)
 * @return (void)
 */
void parser_root(void* view) {
    View* v = view;
    if (live(v) && v->p->v == v)
        view_phase(v, DOC_STARTED);
}

/**
 * Add a sheet to those of the document that a page shows.
 * @param p (Page*)
 * @param s (Sheet*)
 * @param user (bool) it was parsed as of user origin
 * @return (void)
 */
void page_inject_sheet(Page* p, Sheet* s, bool user) {
    if (!live(p->v))
        return;
    sheet_ref(s);
    vec_push(&p->v->injected, ((struct Injected){s, user}));
    page_sheets_changed(p, NULL);
    page_mark_dirty(p);
}

/**
 * Take a sheet out again.
 * @param p (Page*)
 * @param s (Sheet*)
 * @return (void)
 */
void page_eject_sheet(Page* p, Sheet* s) {
    if (!live(p->v))
        return;
    for (size_t i = 0; i < p->v->injected.n; i++)
        if (p->v->injected.p[i].s == s) {
            vec_remove(&p->v->injected, i);
            page_sheets_changed(p, NULL);
            page_mark_dirty(p);
            sheet_unref(s);
            return;
        }
}
