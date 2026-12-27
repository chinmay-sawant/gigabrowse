#include "kit.h"
#include "window_priv.h"

#define LONGER_MS 1500

/**
 * Page host: a page wants the pointer, or no longer.
 * @param ud (void*) the tab
 * @param on (bool)
 * @return (bool) false when it cannot have it
 */
bool pointer_host(void* ud, bool on) {
    Tab* t = ud;
    Win* w = t->win;
    if (!on) {
        if (w && w->lock == t) {
            w->lock = NULL;
            plat_hold_pointer(w, false);
        }
        return true;
    }
    if (!w || win_tab(w) != t || !w->key || w->focus != FOCUS_PAGE || w->lock || t->reader)
        return false;
    if (!plat_hold_pointer(w, true))
        return false;
    w->lock = t;
    win_toast(w, "The page has your pointer. Press Escape to get it back", 0);
    w->toast.until += LONGER_MS;
    return true;
}

/**
 * Give the pointer back to the user. Script does not run in here, so it can be called at any time.
 * @param w (Win*)
 * @return (bool) false when no page had it
 */
bool pointer_back(Win* w) {
    Tab* t = w->lock;
    if (!t)
        return false;
    page_take_pointer(t->page);
    pointer_host(t, false);
    return true;
}
