#include "internal.h"

/**
 * Tell whether a box scrolls its content along an axis of the page.
 * @param b (const LBox*)
 * @param x (bool)
 * @return (bool)
 */
static bool scrolls_along(const LBox* b, bool x) {
    const u8 o = x == !b->wm ? b->ovf_x : b->ovf_y;
    return b->b.kind == BOX_VIEWPORT || o == OVF_HIDDEN || o >= OVF_SCROLL;
}

/**
 * Tell whether an axis is horizontal in a box.
 * @param b (const LBox*)
 * @param axis (u8) SCROLL_*
 * @return (bool)
 */
static bool horizontal(const LBox* b, u8 axis) {
    return axis == SCROLL_X || (axis != SCROLL_Y && (axis == SCROLL_INLINE) == !b->wm);
}

/**
 * Find the scroll container that drives an animation.
 * @param L (const Layout*)
 * @param q (const TimelineQuery*)
 * @param b (const LBox*) of the element or pseudo-element
 * @return (const LBox*) or NULL
 */
static const LBox* source(const Layout* L, const TimelineQuery* q, const LBox* b) {
    if (q->scroller == SCROLLER_ROOT ||
        (q->scroller == SCROLLER_SELF && &q->e->n == &doc_element(L->doc)->n))
        return L->root;
    if (q->scroller == SCROLLER_SELF)
        return scrolls_along(b, horizontal(b, q->axis)) ? b : NULL;
    const LBox* s = ly_scroller_of(b);
    while (s && !scrolls_along(s, horizontal(s, q->axis)))
        s = ly_scroller_of(s);
    return s;
}

/**
 * Return the box that a timeline goes by.
 * @param L (const Layout*)
 * @param q (const TimelineQuery*)
 * @return (const LBox*) or NULL
 */
static const LBox* subject(const Layout* L, const TimelineQuery* q) {
    return !L->laid_out || q->e->n.doc != L->doc ? NULL
           : q->pseudo >= 0                      ? ly_pseudo_box(q->e, q->pseudo)
                                                 : q->e->n.box;
}

/**
 * Return how far sticky boxes move the subject of a view timeline when it is scrolled to an offset.
 * @param L (const Layout*)
 * @param q (const TimelineQuery*)
 * @param at (f64) counted as in layout_scroll_span()
 * @return (f64) likewise
 */
f64 layout_scroll_shift(const Layout* L, const TimelineQuery* q, f64 at) {
    const LBox *b = subject(L, q), *s = b ? source(L, q, b) : NULL;
    if (!s)
        return 0;
    const bool x = horizontal(s, q->axis), rev = x ? ly_scrolls_left(s) : ly_scrolls_up(s);
    const f64 d = (f64)(ly_stuck_at(b, s, !x, (f32)(rev ? -at : at)) - ly_stuck_at(s, s, !x, 0));
    return rev ? -d : d;
}

/**
 * Tell whether something sticky is between a box and its scroll container.
 * @param b (const LBox*)
 * @param s (const LBox*)
 * @return (bool)
 */
static bool sticks(const LBox* b, const LBox* s) {
    for (; b && b != s; b = ly_parent(b))
        if (b->b.cs->position == POS_STICKY)
            return true;
    return false;
}

/**
 * Answer how far a scroll container is scrolled and, for a view timeline, where its subject is.
 * Offsets count from where scrolling starts, which may be the right or the lower end.
 * @param L (const Layout*)
 * @param q (const TimelineQuery*)
 * @param o (ScrollSpan*)
 * @return (bool) false: there is no such scroll container, or no box
 */
bool layout_scroll_span(const Layout* L, const TimelineQuery* q, ScrollSpan* o) {
    const LBox* b = subject(L, q);
    const LBox* s = b ? source(L, q, b) : NULL;
    if (!s)
        return false;
    const bool x = horizontal(s, q->axis), rev = x ? ly_scrolls_left(s) : ly_scrolls_up(s);
    const Element* own      = s == L->root ? doc_element(L->doc) : NULL;
    const ComputedStyle* cs = own && own->style ? own->style : s->b.cs;
    Box* box                = (Box*)(uintptr_t)&s->b;
    const Rect p            = box_padding_rect(box);
    const f32 low = x ? s->ax + p.x : s->ay + p.y, port = x ? p.w : p.h, at = x ? b->ax : b->ay,
              size   = x ? b->pw : b->ph;
    const Len *first = &cs->scroll_padding[x ? SIDE_LEFT : SIDE_TOP],
              *last  = &cs->scroll_padding[x ? SIDE_RIGHT : SIDE_BOTTOM];
    f32 mx, my;
    box_scroll_range(box, &mx, &my);
    *o        = (ScrollSpan){.at     = (f64)fabsf(x ? s->b.scroll_x : s->b.scroll_y),
                             .max    = (f64)(x ? mx : my),
                             .port   = (f64)port,
                             .pad    = {(f64)len_resolve(rev ? *last : *first, port),
                                        (f64)len_resolve(rev ? *first : *last, port)},
                             .from   = (f64)(rev ? low + port - (at + size) : at - low),
                             .size   = (f64)size,
                             .source = own ? doc_element(L->doc) : (Element*)s->b.node};
    o->sticky = q->view && sticks(b, s);
    return true;
}
