#include "internal.h"
#include "num.h"

/**
 * Return an attribute as a number, or a default when it is missing or no finite number.
 * @param e (const Element*)
 * @param name (Atom)
 * @param dflt (f64)
 * @return (f64)
 */
static f64 number_attr(const Element* e, Atom name, f64 dflt) {
    const Str s = str_trim(el_get(e, name));
    size_t used = 0;
    const f64 v = num_parse(s.p, s.n, false, &used);
    return used && isfinite(v) ? v : dflt;
}

/**
 * Return where a slider stands by its attributes alone, from 0 to 1.
 * @param e (const Element*)
 * @return (f32)
 */
f32 slider_attr_value(const Element* e) {
    const f64 lo = number_attr(e, A_min, 0), hi = MAX(lo, number_attr(e, A_max, 100)),
              v = number_attr(e, A_value, (lo + hi) / 2);
    return hi > lo ? (f32)CLAMP((v - lo) / (hi - lo), 0, 1) : 0;
}

/**
 * Tell whether the content of a control is centred even when it is higher than the control: that of
 * a slider, whose knob may be larger, and of a drop-down.
 * @param b (const LBox*)
 * @return (bool)
 */
bool ly_centers_all(const LBox* b) {
    const LBox* track = LB(b->b.first);
    return el_is(b->b.node, T_select) || (track && track->b.pseudo == PSEUDO_SLIDER_TRACK + 1);
}

/**
 * Move the knob from the start of its track to where the value of the slider puts it.
 * @param L (Layout*)
 * @param track (LBox*) just laid out; nothing happens to boxes that are no track
 * @param room (f32) the width of its content box
 * @return (void)
 */
void ly_slide_thumb(Layout* L, LBox* track, f32 room) {
    LBox* thumb = LB(track->b.first);
    Element* e  = (Element*)track->b.node;
    if (track->b.pseudo != PSEUDO_SLIDER_TRACK + 1 || !thumb || thumb->b.oof)
        return;
    const f32 at = L->hooks.slider ? L->hooks.slider(L->hooks.ud, e) : slider_attr_value(e),
              by = at * (room - thumb->w);
    thumb->x += ly_rtl(track) ? -by : by;
}
