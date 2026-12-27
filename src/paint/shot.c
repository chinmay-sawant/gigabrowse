#include "internal.h"

/**
 * Return the element whose own box a layer is, or NULL for those of pseudo-elements.
 * @param l (const Layer*)
 * @return (const Element*)
 */
static const Element* owner(const Layer* l) {
    const Box* b = l->q->b;
    return b->pseudo || b->anonymous ? NULL : as_el(b->node);
}

/**
 * Tell whether the pictures of a view transition show a layer, so that it is not painted here. That
 * of the root element shows all of the page but the pictures.
 * @param p (const Painter*)
 * @param l (const Layer*)
 * @return (bool)
 */
bool pt_shown_elsewhere(const Painter* p, const Layer* l) {
    const Element *e = owner(l), *html = p->t->html ? as_el(p->t->html->node) : NULL;
    if (l == p->shot)
        return false;
    if (e && e->state & EL_OVERLAY)
        return p->shot != NULL;
    if (html && html->state & EL_CAPTURED && l->ctx == p->t->root)
        return !p->shot || (e != html && e && e->state & EL_CAPTURED);
    return e && e->state & EL_CAPTURED;
}

/**
 * Return the layer that a picture of an element shows: that of the page for the root element.
 * @param t (const PTree*)
 * @param e (const Element*)
 * @return (const Layer*) NULL when it has none
 */
static const Layer* layer_of(const PTree* t, const Element* e) {
    const Box* b = e->n.box;
    if (!b || !pt_box(b))
        return NULL;
    for (const Box* up = b->parent; up; up = up->parent)
        if (box_skips_contents(up))
            return NULL;
    const Layer* l = b == t->html ? t->root : pt_box(b)->layer;
    return l && l->real ? l : NULL;
}

/**
 * Return the bounds of all that a layer and those inside it paint, in its own space.
 * @param t (const PTree*)
 * @param l (const Layer*)
 * @return (Rect)
 */
static Rect all_ink(const PTree* t, const Layer* l) {
    const PBox* q = l->q;
    Rect r        = q->ink;
    bool cx, cy;
    Mat back;
    if (!mat_invert(pt_layer_space(t, l, NULL, 0, 0), &back))
        return r;
    for (const PBox *k = q + 1, *end = t->v + q->end; k < end; k++)
        if (k->flags & PB_LAYER && !rect_empty(k->ink)) {
            const Rect i = mat_rect(mat_mul(back, pt_layer_space(t, k->layer, NULL, 0, 0)), k->ink);
            const f32 x = MIN(r.x, i.x), y = MIN(r.y, i.y);
            r = rect_empty(r)
                    ? i
                    : (Rect){x, y, MAX(r.x + r.w, i.x + i.w) - x, MAX(r.y + r.h, i.y + i.h) - y};
        }
    if (pt_used_overflow(q->b, &cx, &cy)) {
        const Rect in = rect_intersect(r, pt_clip_rect(q->b, cx, cy));
        const f32 x = MIN(in.x, q->ink.x), y = MIN(in.y, q->ink.y);
        r = rect_empty(q->ink) ? in
                               : (Rect){x, y, MAX(in.x + in.w, q->ink.x + q->ink.w) - x,
                                        MAX(in.y + in.h, q->ink.y + q->ink.h) - y};
    }
    return q->b->cs->nfilter ? pt_grow(r, 64) : r;
}

/**
 * Find where an element is and how large, for a picture of it.
 * @param l (Layout*)
 * @param e (const Element*)
 * @param o (const PaintOpts*) the scroll position, and as clip what is in sight
 * @param out (ElementShot*)
 * @return (bool) false when there is no box to take a picture of
 */
bool paint_shot_of(Layout* l, const Element* e, const PaintOpts* o, ElementShot* out) {
    const PTree* t = e->n.doc == layout_document(l) ? pt_tree(l) : NULL;
    const Layer* k = t ? layer_of(t, e) : NULL;
    if (!k)
        return false;
    if (k == t->root) {
        *out = (ElementShot){o->clip.w, o->clip.h, MAT_ID, {0, 0, o->clip.w, o->clip.h}};
        return true;
    }
    const Rect box = pt_ref_box(k);
    const Mat m    = mat_mul(
        pt_translate(-o->scroll_x, -o->scroll_y),
        mat_mul(pt_layer_space(t, k, NULL, o->scroll_x, o->scroll_y), pt_translate(box.x, box.y)));
    *out = (ElementShot){box.w, box.h, m, pt_at(all_ink(t, k), -box.x, -box.y)};
    return isfinite(box.w) && isfinite(box.h);
}

/**
 * Paint an element alone, without its transform and what clips it.
 * @param l (Layout*)
 * @param c (Canvas*) the corner of the border box is at 0,0
 * @param e (const Element*)
 * @param o (const PaintOpts*)
 * @return (void)
 */
void paint_shot(Layout* l, Canvas* c, const Element* e, const PaintOpts* o) {
    PTree* t       = e->n.doc == layout_document(l) ? pt_tree(l) : NULL;
    const Layer* k = t ? layer_of(t, e) : NULL;
    Mat back;
    if (!k)
        return;
    const Rect box = k == t->root ? o->clip : pt_ref_box(k);
    const Mat m    = k == t->root ? MAT_ID : pt_layer_space(t, k, NULL, o->scroll_x, o->scroll_y);
    if (!mat_invert(m, &back))
        return;
    Painter p = {.t = t, .l = l, .shot = k};
    p.base    = mat_mul(canvas_transform(c), mat_mul(pt_translate(-box.x, -box.y), back));
    pt_paint_as(&p, c, o, false);
}

/**
 * Visit every element that has a view-transition-name and a layer, in painting order.
 * @param t (const PTree*)
 * @param l (const Layer*)
 * @param each (void (*)(void* ud, Element* e))
 * @param ud (void*)
 * @return (void)
 */
static void visit(const PTree* t, const Layer* l, void (*each)(void* ud, Element* e), void* ud) {
    const Element* e = owner(l);
    if (e && !e->transition && l->real && pt_in_transition(l->q->b->cs))
        each(ud, (Element*)(uintptr_t)e);
    for (u32 i = 0; i < l->nkids; i++)
        visit(t, l->kids[i], each, ud);
}

/**
 * Call each with every element that has a view-transition-name and a layer, in painting order.
 * @param l (Layout*)
 * @param each (void (*)(void* ud, Element* e))
 * @param ud (void*)
 * @return (void)
 */
void paint_named(Layout* l, void (*each)(void* ud, Element* e), void* ud) {
    const PTree* t = pt_tree(l);
    if (t && t->root)
        visit(t, t->root, each, ud);
}
