#include "foldtree.h"
#include "kit.h"
#include "live.h"
#include "window_priv.h"
#include <math.h>
#include <stdio.h>

#define EDGE .2f
#define ARMED_MS 350
#define ADD_ROOM 130.f

enum { NEW_FOLDER = 1, NEW_WITH_TAB, NEW_INSIDE, NEW_SPACE };

/**
 * Show what can be made new in the sidebar, and make what is chosen.
 * @param w (Win*)
 * @return (void)
 */
void sidebar_new_menu(Win* w) {
    Folder* in = win_base(w)->folder;
    char inside[200];
    MenuItem it[6];
    int n   = 0;
    it[n++] = (MenuItem){"New Folder", NEW_FOLDER, false, false};
    it[n++] = (MenuItem){"New Folder with This Tab", NEW_WITH_TAB, win_base(w)->fav, false};
    if (in && in->space == folders_space(w) && level_in(in) < FOLDER_DEPTH) {
        snprintf(inside, sizeof inside, tr("New Folder Inside \xE2\x80\x9C%s\xE2\x80\x9D"),
                 in->name);
        it[n++] = (MenuItem){inside, NEW_INSIDE, false, false};
    }
    if (!app.prof.incognito) {
        it[n++] = (MenuItem){0};
        it[n++] = (MenuItem){"New Space\xE2\x80\xA6", NEW_SPACE, false, false};
    }
    const int id = in ? in->id : 0;
    Rect b       = w->g.space_add;
    int r        = plat_menu(w, b.x, b.y, it, n);
    if (!r || w->closing || !win_tab(w))
        return;
    if (r == NEW_SPACE)
        win_command(w, CMD_SPACE_NEW);
    else if (r != NEW_INSIDE)
        win_command(w, r == NEW_FOLDER ? CMD_FOLDER_NEW : CMD_FOLDER_TAB);
    else
        for (size_t i = 0; i < w->folders.list.n; i++)
            if (w->folders.list.p[i]->id == id) {
                folder_new_inside(w, (int)i);
                return;
            }
}

/**
 * Return the button for a folder inside a folder, which its row has while the mouse is on it.
 * @param w (Win*)
 * @param i (int)
 * @return (Rect) empty when it has none
 */
Rect folder_add_rect(Win* w, int i) {
    Rect r = folder_rect(w, i);
    if (rect_empty(r) || r.w < ADD_ROOM || app.touch)
        return (Rect){0};
    const Folder* f = w->folders.list.p[i];
    if (level_in(f) >= FOLDER_DEPTH || live_of(f) || f == folder_renaming(w))
        return (Rect){0};
    f32 arrow = f->n + f->inside > 0 ? 22 : 0;
    return (Rect){r.x + r.w - 5 - 22 - arrow, r.y + (r.h - 22) / 2, 22, 22};
}

/**
 * Tell whether the dragged tab and another one can be put into a new folder.
 * @param w (const Win*)
 * @param t (const Tab*)
 * @param on (const Tab*)
 * @return (bool)
 */
static bool can_pair(const Win* w, const Tab* t, const Tab* on) {
    return !w->pick.held && !live_state(t) && !live_state(on) &&
           !(on->folder && live_of(on->folder)) && level_in(on->folder) < FOLDER_DEPTH &&
           w->folders.list.n < FOLDER_LIMIT;
}

/**
 * Forget the tab that the dragged one was held over.
 * @param w (Win*)
 * @return (void)
 */
void folder_unpair(Win* w) {
    w->folders.onto  = 0;
    w->folders.armed = false;
}

/**
 * Tell whether the dragged tab stays in its place for now, as it is over the row of another one. A
 * while later that one offers a folder for both.
 * @param w (Win*)
 * @param t (const Tab*)
 * @param mid (f32) middle of the dragged row
 * @return (bool)
 */
bool folder_over_tab(Win* w, const Tab* t, f32 mid) {
    for (size_t i = 0; i < w->tabs.n; i++) {
        const Tab* on = w->tabs.p[i];
        f32 share     = (mid - on->ty) / SIDE_STEP;
        if (on == t || on->fav || !(on->tw > 0) || share < 0 || share >= 1 || tab_share(on) < 1 ||
            !can_pair(w, t, on))
            continue;
        if (share < EDGE || share > 1 - EDGE) {
            folder_unpair(w);
            return (t->ty < on->ty) == (share < .5f);
        }
        if (w->folders.onto != on->id) {
            w->folders.onto    = on->id;
            w->folders.armed   = false;
            w->folders.onto_at = now_ms() + ARMED_MS;
        }
        return true;
    }
    folder_unpair(w);
    return false;
}

/**
 * Offer a folder once a tab has been held over another one for long enough.
 * @param w (Win*)
 * @param now (f64)
 * @return (f64) when to look again
 */
f64 folder_pair_wait(Win* w, f64 now) {
    if (!w->folders.onto || w->folders.armed)
        return INFINITY;
    if (now < w->folders.onto_at)
        return w->folders.onto_at;
    w->folders.armed = true;
    win_dirty(w, DIRTY(L_CHROME));
    return INFINITY;
}

/**
 * Tell whether letting go of the dragged tab makes a folder with this one.
 * @param w (const Win*)
 * @param on (const Tab*)
 * @return (bool)
 */
bool folder_pairs(const Win* w, const Tab* on) {
    return w->folders.armed && w->folders.onto == on->id;
}

/**
 * Put a tab and the one that it was dropped on into a new folder, in the place of the latter, and
 * let the user name it.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (bool) false when no folder is offered
 */
bool folder_pair(Win* w, Tab* t) {
    Tab* on = NULL;
    for (size_t i = 0; i < w->tabs.n; i++)
        if (folder_pairs(w, w->tabs.p[i]))
            on = w->tabs.p[i];
    folder_unpair(w);
    if (!on || on == t)
        return false;
    folder_new(w, on);
    if (!w->closing && on->folder)
        folder_put(w, on->folder, t);
    return true;
}
