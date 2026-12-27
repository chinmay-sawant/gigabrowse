#include "input.h"

enum { MOST_WISHES = 256 };

/**
 * Tell whether the address of a view names a part of its document, which then is where the reader
 * wants to be, and not a field with autofocus.
 * @param v (View*)
 * @return (bool)
 */
static bool names_part(View* v) {
    const Str f = v->url.fragment;
    return v->target || (f.n && view_find_fragment(v, f));
}

/**
 * Note an element that has come into the document and asks for the focus. One that comes back
 * queues up again.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
void autofocus_wish(View* v, Element* e) {
    static u32 order;
    View* top = root_of(v->p)->v;
    if (top->dead || ui_of(top)->autofocus_done)
        return;
    autofocus_drop(v, e);
    if (ui_of(v)->wishes.n < MOST_WISHES)
        vec_push(&ui_of(v)->wishes, ((Wish){e, ++order}));
}

/**
 * Forget the wish of an element.
 * @param v (View*)
 * @param e (const Element*)
 * @return (void)
 */
void autofocus_drop(View* v, const Element* e) {
    Ui* u = ui_of(v);
    for (size_t i = u->wishes.n; i-- > 0;)
        if (u->wishes.p[i].e == e)
            vec_remove(&u->wishes, i);
}

/**
 * Find the oldest wish in a tab.
 * @param vs (const ViewList*) its documents
 * @param at (size_t*) its place in the list of the view
 * @return (View*) NULL: there is none
 */
static View* oldest(const ViewList* vs, size_t* at) {
    View* of  = NULL;
    u32 least = 0;
    for (size_t i = 0; i < vs->n; i++) {
        const Ui* u = live(vs->p[i]) ? ui_of(vs->p[i]) : NULL;
        for (size_t k = 0; u && k < u->wishes.n; k++)
            if (!of || u->wishes.p[k].order < least) {
                of    = vs->p[i];
                least = u->wishes.p[k].order;
                *at   = k;
            }
    }
    return of;
}

/**
 * Tell whether a document may take the focus by itself: it and all around it are of the origin of
 * the tab, and none was opened at a part of it.
 * @param v (View*)
 * @return (bool)
 */
static bool may_take(View* v) {
    Page* top = top_of(v->p);
    for (Page* p = v->p; p; p = p->parent)
        if (!live(p->v) || !page_same_origin(p, top) || names_part(p->v))
            return false;
    return true;
}

/**
 * Give an element the focus and bring it into view.
 * @param v (View*)
 * @param t (Element*)
 * @return (void)
 */
static void take(View* v, Element* t) {
    ui_of(root_of(v->p)->v)->autofocus_done = true;
    keep(t);
    focus_set(v, t, FOCUS_SCRIPT);
    if (live(v) && v->focus == t)
        page_scroll_into_view(v->p, t, S("nearest"), S("nearest"), false);
    drop(t);
}

/**
 * Before a frame: grant the oldest wish that can be granted. A document that still waits for its
 * style sheets keeps the others waiting.
 * @param top (Page*)
 * @return (void)
 */
void autofocus_flush(Page* top) {
    ViewList vs = {0};
    size_t at   = 0;
    views_of(top, &vs);
    for (View* v; live(top->v) && !ui_of(top->v)->autofocus_done && (v = oldest(&vs, &at));) {
        if (view_blocked(v))
            break;
        Element* e = ui_of(v)->wishes.p[at].e;
        if (top->v->focus || top->v->target) {
            ui_of(top->v)->autofocus_done = true;
            break;
        }
        vec_remove(&ui_of(v)->wishes, at);
        if (!e->n.in_document || !may_take(v))
            continue;
        view_update(v);
        Element* t = focus_target(v, e, FOCUS_SCRIPT);
        if (t)
            take(v, t);
    }
    vec_free(&vs);
}

/**
 * A dialog has taken the focus: no element of the tab gets it by itself any more.
 * @param p (Page*)
 * @return (void)
 */
void page_autofocus_over(Page* p) {
    if (p && !p->dead && live(root_of(p)->v))
        ui_of(root_of(p)->v)->autofocus_done = true;
}

/**
 * Focus the first element with autofocus that can have it, in root or the whole document.
 * @param p (Page*)
 * @param root (Element*)
 * @return (void)
 */
void page_autofocus(Page* p, Element* root) {
    if (!p || p->dead || !live(p->v))
        return;
    View* v = p->v;
    engine_enter(p->b);
    Node* r = root ? &root->n : &v->doc->n;
    for (Node* n = r; n && live(v); n = node_walk(n, r, false)) {
        if (!is_el(n) || !el_has((Element*)n, A_autofocus))
            continue;
        view_update(v);
        Element* t = focus_target(v, (Element*)n, FOCUS_SCRIPT);
        if (t) {
            take(v, t);
            break;
        }
    }
    engine_leave(p->b);
}
