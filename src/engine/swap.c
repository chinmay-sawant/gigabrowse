#include "internal.h"

/**
 * Tell whether pictures of a document may be taken for the one that comes.
 * @param v (View*)
 * @param s (const Swap*)
 * @param types (Buf*) gets the types of the transition
 * @return (bool)
 */
static bool wants_pictures(View* v, const Swap* s, Buf* types) {
    if (!s->same_origin || !s->by_page || s->type == NAVIGATE_RELOAD || !v->se || page_hidden(v->p))
        return false;
    view_update(v);
    return live(v) && style_transition_across(v->se, types);
}

/**
 * Fire pageswap at the document of a page, and take pictures of it if it wants a transition. Its
 * scripts may do anything, even close the tab.
 * @param p (Page*)
 * @param s (const Swap*)
 * @param key (Str*) gets that of the new entry; NULL: the entry is there already
 * @param id (Str*) likewise
 * @return (void)
 */
void swap_out(Page* p, const Swap* s, Str* key, Str* id) {
    View* v      = p->v;
    const f64 t0 = now_ms();
    pictures_drop(p->carried);
    p->carried = NULL;
    pictures_drop(v->arrived);
    v->arrived = NULL;
    if (!live(v) || !v->web || v->initial || !v->revealed)
        return;
    Buf types  = {0};
    PageSwap w = {.type = s->type, .same_origin = s->same_origin, .url = s->url};
    Entry* e   = s->type == NAVIGATE_TRAVERSE ? &p->hist.p[s->entry] : page_entry(p);
    navigation_name(e);
    if (key) {
        const bool keeps = s->type == NAVIGATE_REPLACE && s->same_origin;
        *key             = keeps ? own(e->key) : navigation_uuid();
        *id              = navigation_uuid();
    }
    w.key        = key ? *key : e->key;
    w.id         = id ? *id : e->id;
    w.transition = wants_pictures(v, s, &types);
    w.types      = buf_str(&types);
    v->in_unload++;
    if (web_page_swap(v->web, &w) && !p->dead && p->v == v && live(v))
        p->carried = pictures_take(v, t0);
    v->in_unload--;
    buf_free(&types);
}

/**
 * Settle what script waits for in a document that has had its last events.
 * @param v (View*)
 * @return (void)
 */
void swap_left(View* v) {
    if (live(v) && v->web)
        web_page_left(v->web);
}

/**
 * The document of a page stays after all, although it has been told that another one comes.
 * @param p (Page*)
 * @return (void)
 */
void swap_stays(Page* p) {
    pictures_drop(p->carried);
    p->carried = NULL;
    swap_left(p->v);
}

/**
 * Give the pictures of the old document to the new one, if that is of the same origin.
 * @param p (Page*)
 * @return (void)
 */
void swap_in(Page* p) {
    Pictures* k = p->carried;
    p->carried  = NULL;
    if (k && live(p->v) && pictures_across(k, p->v->site))
        p->v->arrived = k;
    else
        pictures_drop(k);
}

/**
 * Tell whether a document has not had its first frame.
 * @param v (const View*)
 * @return (bool)
 */
bool swap_due(const View* v) { return !v->revealed && v->web && !v->initial; }

/**
 * Fire pagereveal at a document before its first frame, and begin the transition to it.
 * @param v (View*)
 * @return (void)
 */
void swap_reveal(View* v) {
    if (!swap_due(v))
        return;
    v->revealed = true;
    Buf types   = {0};
    Pictures* k = v->arrived;
    v->arrived  = NULL;
    if (k)
        view_update(v);
    bool on = k && live(v) && !page_hidden(v->p) && style_transition_across(v->se, &types);
    if (on)
        on = pictures_give(v, k);
    else
        pictures_drop(k);
    if (live(v))
        web_page_reveal(v->web, on, buf_str(&types));
    buf_free(&types);
}
