#include "kit.h"
#include "window_priv.h"

#define EDGE_W 8.f
#define REST_MS 140
#define REST_MOVE 14.f
#define SLIP 28.f
#define SLIP_MS 280
#define LEAVE_MS 500

/**
 * Tell whether something goes on in the sidebar that would be cut off if it went.
 * @param w (Win*)
 * @return (bool)
 */
static bool in_use(Win* w) {
    return w->press.kind || w->drag.on || w->folders.lifted || w->focus == FOCUS_FOLDER ||
           w->focus == FOCUS_SITE || access_layer(w) == L_CHROME || plat_menu_open();
}

/**
 * Tell whether the pointer is on the open sidebar or bar, or just beside it.
 * @param w (const Win*)
 * @return (bool)
 */
static bool is_over(const Win* w) {
    return w->mx >= 0 &&
           (win_side(w) ? w->mx < w->g.side.w + SLIP : w->my >= 0 && w->my < w->g.chrome_h + SLIP);
}

/**
 * Follow the pointer, or something that is dragged over the window.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void reveal_move(Win* w, f32 x, f32 y) {
    fullpage_move(w, x, y);
    if (!win_tucked(w) || w->page_down || win_phone(w))
        return;
    f64 now = now_ms();
    w->mx   = x;
    w->my   = y;
    if (w->side_open) {
        w->side_due = 0;
        if (is_over(w))
            w->side_close = 0;
        else if (!(w->side_close > 0))
            w->side_close = now + SLIP_MS;
    } else if (x >= EDGE_W || w->bare.on)
        w->side_due = 0;
    else if (!(w->side_due > 0) || fabsf(y - w->side_rest) > REST_MOVE) {
        w->side_due  = now + REST_MS;
        w->side_rest = y;
    }
    if (w->side_due > 0 || w->side_close > 0)
        plat_wake();
}

/**
 * The pointer has left the window, or what was dragged has.
 * @param w (Win*)
 * @return (void)
 */
void reveal_leave(Win* w) {
    fullpage_leave(w);
    w->side_due = 0;
    if (win_phone(w))
        return;
    if (w->side_open && !(w->side_close > 0))
        w->side_close = now_ms() + LEAVE_MS;
}

/**
 * Show or hide the sidebar when it is time to.
 * @param w (Win*)
 * @param now (f64)
 * @return (f64) when to look again
 */
f64 reveal_tick(Win* w, f64 now) {
    if (!win_tucked(w) || (!w->side_open && !(w->side_due > 0) && w->focus != FOCUS_SITE))
        return INFINITY;
    if (win_phone(w) && w->focus != FOCUS_SITE)
        return INFINITY;
    bool was = w->side_open;
    if (w->focus == FOCUS_SITE)
        w->side_open = true;
    if (!w->side_open && now < w->side_due)
        return w->side_due;
    if (!w->side_open) {
        w->side_open  = true;
        w->side_close = 0;
    } else if (w->side_close > 0 && in_use(w))
        w->side_close = MAX(w->side_close, now + SLIP_MS);
    else if (w->side_close > 0 && now >= w->side_close) {
        w->side_open  = is_over(w);
        w->side_close = 0;
    }
    w->side_due = 0;
    if (was != w->side_open)
        win_dirty(w, DIRTY(L_CHROME));
    return w->side_close > 0 ? w->side_close : INFINITY;
}
