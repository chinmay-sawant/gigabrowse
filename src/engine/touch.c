#include "input.h"

enum { PANS_ACROSS = 1, PANS_ALONG = 2, PANS_BOTH = 3 };

enum { ACTION_NONE = 1, ACTION_PAN_X = 2, ACTION_PAN_Y = 4, ACTION_PINCH = 8 };

/**
 * Tell in which directions an element lets a finger scroll.
 * @param e (const Element*)
 * @return (int) PANS_
 */
static int pans_of(const Element* e) {
    const ComputedStyle* cs = e->style;
    const int action        = cs ? cs->touch_action : 0;
    if (action & ACTION_NONE)
        return 0;
    if (action & (ACTION_PAN_X | ACTION_PAN_Y | ACTION_PINCH))
        return (action & ACTION_PAN_X ? PANS_ACROSS : 0) | (action & ACTION_PAN_Y ? PANS_ALONG : 0);
    if (e->ns == NS_HTML && e->tag == T_input && str_ieq(el_get(e, A_type), S("range")))
        return PANS_ALONG;
    return PANS_BOTH;
}

/**
 * Tell in which directions a finger that comes down at a point scrolls. What is around a scroller
 * has no say in how that one is scrolled.
 * @param p (Page*) of a tab
 * @param x (f32) as for page_mouse_move
 * @param y (f32)
 * @return (int) PANS_; both when the page is in another process, which would have to be asked
 */
int page_pans(Page* p, f32 x, f32 y) {
    if (!p || p->dead || p->far || is_inner(p))
        return PANS_BOTH;
    int pans = PANS_BOTH;
    engine_enter(p->b);
    const Spot s = spot_at(p, x / p->zoom, y / p->zoom);
    for (Node* n = s.el ? &s.el->n : NULL; n && pans; n = flat_parent(n))
        if (is_el(n)) {
            const Box* b = box_of(n);
            pans &= pans_of((const Element*)n);
            if (b && box_is_scroller(b))
                break;
        }
    engine_leave(p->b);
    return pans;
}

/**
 * Close the list of a drop-down or a picker without a choice, as the way back of a telephone does
 * first.
 * @param p (Page*) of a tab
 * @return (bool) false when none was open
 */
bool page_drop_popup(Page* p) {
    if (!p || p->dead || p->far || !popup_owner(p))
        return false;
    engine_enter(p->b);
    popup_close(p, false);
    engine_leave(p->b);
    return true;
}
