#include "dragout.h"
#include "kit.h"
#include "same.h"
#include "window_priv.h"

/**
 * List the tabs that are being dragged, once the pointer has left the window with them.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param out (Tabs*)
 * @return (bool) false when nothing is dragged that far, or only a favorite
 */
bool dragout_tabs(Win* w, f32 x, f32 y, Tabs* out) {
    if (!w->drag.on || !w->drag.moved || w->drag.tab->fav || in((Rect){0, 0, w->w, w->h}, x, y))
        return false;
    if (w->pick.held)
        pick_tabs(w, out);
    else
        for (int k = 0; k < split_count(w->drag.tab); k++)
            vec_push(&out->v, split_tab(w->drag.tab, k));
    return out->v.n > 0;
}

/**
 * Move the tabs that are being dragged to another window; one that shows the same tabs shows the
 * dragged one.
 * @param w (Win*)
 * @param to (Win*) of the same App
 * @return (void)
 */
void dragout_to(Win* w, Win* to) {
    if (!w->drag.on || w->drag.tab->fav || to == w || to->closing || to->quick)
        return;
    Tab* t = w->drag.tab;
    win_drag_cancel(w);
    if (w->closing || tabs_find(w, t) < 0)
        return;
    if (same_window(w, to)) {
        Tab* there = same_here(to, t);
        pick_clear(w);
        win_select(to, tabs_find(to, there));
        return;
    }
    if (!pick_has(w, split_head(t)))
        pick_only(w, t);
    pick_to_window(w, to);
}
