#include "kit.h"
#include "window_priv.h"

/**
 * Return the tab whose name is being edited in its row.
 * @param w (const Win*)
 * @return (Tab*) or NULL
 */
Tab* tab_naming(const Win* w) {
    if (w->focus != FOCUS_FOLDER || !w->folders.naming)
        return NULL;
    for (size_t i = 0; i < w->tabs.n; i++)
        if (w->tabs.p[i]->id == w->folders.naming)
            return w->tabs.p[i];
    return NULL;
}

/**
 * Return where a tab has a row with its name now.
 * @param w (Win*)
 * @param t (const Tab*) or NULL
 * @return (Rect) empty when it has none
 */
static Rect row_of(Win* w, const Tab* t) {
    const int i = t ? tabs_find(w, t) : -1;
    return i < 0 || t->fav || !win_side(w) || w->cover ? (Rect){0}
                                                       : chrome_rect(w, (HitId){H_TAB, i});
}

/**
 * Edit the name of a tab in its row, or ask for it where there is no row.
 * @param w (Win*)
 * @param t (Tab*) of that window
 * @return (void)
 */
void tab_rename(Win* w, Tab* t) {
    const bool row = win_side(w) && !t->fav && !w->cover && t->space == w->space;
    if (row && win_tucked(w)) {
        w->side_open  = true;
        w->side_close = in(w->g.side, w->mx, w->my) ? 0 : now_ms() + 500;
    }
    if (row) {
        w->show_active |= t == win_base(w);
        chrome_layout(w);
    }
    if (!row || rect_empty(row_of(w, t))) {
        tab_name_ask(w, t);
        return;
    }
    set_z(&w->folders.old_name, t->name ? str_c(t->name) : S(""));
    field_set(&w->folders.name, tab_label(t), true);
    win_focus(w, FOCUS_FOLDER);
    if (w->closing || tabs_find(w, t) < 0)
        return;
    w->folders.renaming = NULL;
    w->folders.naming   = t->id;
    win_dirty(w, DIRTY_UI);
    plat_ax_changed(w);
}

/**
 * Give the tab the name in the field. An empty one, and the title of its page, mean that it has no
 * name and follows the page.
 * @param w (Win*)
 * @param t (Tab*) from tab_naming
 * @return (void)
 */
void tab_named(Win* w, Tab* t) {
    free(t->name);
    t->name    = NULL;
    char* name = tab_name_new(buf_str(&w->folders.name.text));
    if (name && str_eq(str_c(name), tab_label(t))) {
        free(name);
        name = NULL;
    }
    t->name = name;
    if (win_tab(w) == t)
        win_update_title(w);
    session_touch();
    win_dirty(w, DIRTY(L_CHROME));
}

/**
 * Bring back the name that the tab had.
 * @param w (Win*)
 * @param t (Tab*) from tab_naming
 * @return (void)
 */
void tab_name_back(Win* w, Tab* t) { tab_name_set(t, str_c(w->folders.old_name)); }

/**
 * Give the keyboard back to the page when the tab, or its row, went away under the field.
 * @param w (Win*)
 * @return (void)
 */
void tab_name_tick(Win* w) {
    if (w->focus == FOCUS_FOLDER && !folder_renaming(w) && rect_empty(tab_name_box(w)))
        win_focus(w, FOCUS_PAGE);
}

/**
 * Return the place of the text while a tab is renamed.
 * @param w (Win*)
 * @return (Rect) empty when none is
 */
Rect tab_name_box(Win* w) {
    const Tab* t = tab_naming(w);
    if (!t)
        return (Rect){0};
    const Rect r = row_of(w, t);
    const f32 x  = 34 + panes_icons_w(t);
    return rect_empty(r) ? r : (Rect){r.x + x, r.y + 4, r.w - x - 8, SIDE_ROW - 8};
}
