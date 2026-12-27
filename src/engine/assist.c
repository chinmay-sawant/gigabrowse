#include "input.h"

/**
 * Tell whether a press at a point of the tab would go to an element or something in it.
 * @param top (Page*)
 * @param x (f32) CSS px in the view of the top page
 * @param y (f32)
 * @param e (const Element*)
 * @return (bool)
 */
bool page_press_reaches(Page* top, f32 x, f32 y, const Element* e) {
    f32 w, h, dpr;
    page_viewport(top, &w, &h, &dpr);
    if (!live(top->v) || x < 0 || y < 0 || x >= w || y >= h)
        return false;
    Spot s = spot_at(top, x, y);
    for (const Node* n = s.el ? &s.el->n : NULL; n; n = flat_parent((Node*)n))
        if (n == &e->n)
            return true;
    return false;
}

/**
 * Click an element as the keyboard would, one that cannot be seen too.
 * @param p (Page*) the one whose document has it
 * @param e (Element*)
 * @return (void)
 */
void page_click(Page* p, Element* e) {
    if (!live(p->v))
        return;
    engine_enter(p->b);
    click_on(p->v, e);
    engine_leave(p->b);
}
