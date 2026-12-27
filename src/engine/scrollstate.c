#include "internal.h"

enum { ALONG_X = 1, ALONG_Y = 2 };

/**
 * Note that a scroller was moved by a distance, not to a place.
 * @param v (View*)
 * @param e (Element*) NULL: the document
 * @param dx (f32)
 * @param dy (f32)
 * @return (void)
 */
void scrolled_by(View* v, Element* e, f32 dx, f32 dy) {
    const Box* b = e ? box_of(&e->n) : layout_root(v->l);
    if (!b)
        return;
    const Rect in = box_scroll_area((Box*)(uintptr_t)b);
    dx            = CLAMP(b->scroll_x + dx, in.x, in.x + in.w) - b->scroll_x;
    dy            = CLAMP(b->scroll_y + dy, in.y, in.y + in.h) - b->scroll_y;
    ScrollWay* at = NULL;
    for (size_t i = 0; i < v->ways.n && !at; i++)
        if (v->ways.p[i].el == e)
            at = &v->ways.p[i];
    if (!at) {
        vec_push(&v->ways, ((ScrollWay){.el = e}));
        at = &vec_last(&v->ways);
    }
    if (dx != 0)
        at->x = dx < 0 ? 1 << SIDE_LEFT : 1 << SIDE_RIGHT;
    if (dy != 0)
        at->y = dy < 0 ? 1 << SIDE_TOP : 1 << SIDE_BOTTOM;
}

/**
 * Return along which axes a scroller around an element has snapped to it.
 * @param v (View*)
 * @param e (Element*)
 * @param b (const Box*) of it
 * @return (u8)
 */
static u8 snapped_along(View* v, Element* e, const Box* b) {
    u8 r = 0;
    while ((b = b->parent)) {
        const ElX* x             = is_el(b->node) ? elx(v, (Element*)b->node, false) : NULL;
        const Element* const* to = b->kind == BOX_VIEWPORT ? v->snapped : x ? x->snapped : NULL;
        for (int axis = 0; to && axis < 2; axis++)
            if (to[axis] == e)
                r |= axis ? ALONG_Y : ALONG_X;
    }
    return r;
}

/**
 * Style hook: tell how an element stands in its scroller, and what it scrolls itself.
 * @param ud (void*)
 * @param e (Element*)
 * @return (ScrollState)
 */
ScrollState scroll_state_of(void* ud, Element* e) {
    View* v       = ud;
    ScrollState s = {0};
    Box* b        = layout_root(v->l) ? box_of(&e->n) : NULL;
    if (!b)
        return s;
    s.stuck         = box_stuck_sides(b);
    s.snapped       = snapped_along(v, e, b);
    const bool root = e == doc_element(v->doc);
    Box* q          = root ? layout_root(v->l) : b;
    if (!root && !box_is_scroller(b))
        return s;
    const Rect in  = box_scroll_area(q);
    const f32 near = 0.5f;
    s.scrollable   = (u8)((q->scroll_y - in.y >= near) << SIDE_TOP |
                        (in.x + in.w - q->scroll_x >= near) << SIDE_RIGHT |
                        (in.y + in.h - q->scroll_y >= near) << SIDE_BOTTOM |
                        (q->scroll_x - in.x >= near) << SIDE_LEFT);
    for (size_t i = 0; i < v->ways.n; i++)
        if (v->ways.p[i].el == (root ? NULL : e))
            s.scrolled = v->ways.p[i].x | v->ways.p[i].y;
    return s;
}

/**
 * Bring style and layout up to date in a frame, with how containers stand in their scrollers now.
 * @param v (View*)
 * @return (void)
 */
void scroll_states_update(View* v) {
    view_update(v);
    if (live(v) && style_scroll_states_changed(v->se))
        view_update(v);
}

/**
 * The same for the observers of sizes, which look at the page after every layout of a frame.
 * @param p (Page*)
 * @return (void)
 */
void page_update_frame(Page* p) {
    page_update_rendering(p);
    if (p && !p->dead && live(p->v) && style_scroll_states_changed(p->v->se))
        page_update_rendering(p);
}

/**
 * Forget an element that goes away.
 * @param v (View*)
 * @param e (const Element*)
 * @return (void)
 */
void scroll_state_drop(View* v, const Element* e) {
    for (size_t i = v->ways.n; i-- > 0;)
        if (v->ways.p[i].el == e)
            vec_remove(&v->ways, i);
}
