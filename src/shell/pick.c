#include "pick.h"
#include "access.h"
#include "foldtree.h"
#include "kit.h"
#include "window_priv.h"
#include <limits.h>
#include <stdio.h>

/**
 * Choose a tab with all that is in its view, or let go of it.
 * @param t (Tab*)
 * @param on (bool) not for a favorite
 * @return (void)
 */
void pick_mark(Tab* t, bool on) {
    for (int k = 0; k < split_count(t); k++)
        split_tab(t, k)->picked = on && !t->fav;
}

/**
 * Take the marks from all tabs and folders.
 * @param w (Win*)
 * @return (void)
 */
static void unmark(Win* w) {
    for (size_t i = 0; i < w->tabs.n; i++)
        w->tabs.p[i]->picked = false;
    for (size_t i = 0; i < w->folders.list.n; i++)
        w->folders.list.p[i]->picked = w->folders.list.p[i]->chosen = false;
}

/**
 * Let go of all chosen tabs.
 * @param w (Win*)
 * @return (void)
 */
void pick_clear(Win* w) {
    step_free(w->pick.dragged);
    w->pick.dragged = NULL;
    if (!w->pick.on)
        return;
    w->pick.on = w->pick.held = false;
    w->pick.from              = (HitId){0, 0};
    unmark(w);
    win_dirty(w, DIRTY(L_CHROME));
}

/**
 * Tell whether tabs are chosen: no longer when the keyboard has gone to a page or a field, or when
 * the space is locked.
 * @param w (const Win*)
 * @return (bool)
 */
bool pick_live(const Win* w) { return w->pick.on && w->focus == FOCUS_CHROME && !w->cover; }

/**
 * Tell whether a tab is one of the chosen ones, or stands for a view that is.
 * @param w (const Win*)
 * @param t (const Tab*)
 * @return (bool)
 */
bool pick_has(const Win* w, const Tab* t) {
    return t->picked && !t->fav && tab_shown(w, t) && pick_live(w);
}

/**
 * Count the pages of the chosen tabs.
 * @param w (const Win*)
 * @return (int)
 */
int pick_count(const Win* w) {
    int n = 0;
    for (size_t i = 0; pick_live(w) && i < w->tabs.n; i++)
        n += pick_has(w, w->tabs.p[i]) ? split_count(w->tabs.p[i]) : 0;
    return n;
}

/**
 * List the chosen tabs in the order of the sidebar or the tab strip, with all pages of views.
 * @param w (const Win*)
 * @param out (Tabs*)
 * @return (void)
 */
void pick_tabs(const Win* w, Tabs* out) {
    for (size_t i = 0; i < w->tabs.n; i++)
        for (int k = 0; pick_has(w, w->tabs.p[i]) && k < split_count(w->tabs.p[i]); k++)
            vec_push(&out->v, split_tab(w->tabs.p[i], k));
}

/**
 * Say how many tabs are chosen.
 * @param w (Win*)
 * @return (void)
 */
void pick_say(Win* w) {
    int n = pick_count(w);
    if (n)
        access_say(w, trn((u64)n, "%d tab selected", "%d tabs selected"), n);
    else
        access_say(w, tr("No tab selected"));
}

/**
 * Begin a choice, or go on with the one there is, and give the keyboard to a row of it.
 * @param w (Win*)
 * @param h (HitId) with the index of a tab or a folder
 * @param mouse (bool)
 * @return (bool) false when the page that lost the focus has closed itself, or the window with it
 */
static bool hold(Win* w, HitId h, bool mouse) {
    size_t n = w->tabs.n;
    access_enter(w, h);
    if (w->closing || !w->tabs.n)
        return false;
    w->pick.on    = true;
    w->pick.mouse = mouse;
    win_dirty(w, DIRTY(L_CHROME));
    return w->focus == FOCUS_CHROME && w->tabs.n == n;
}

/**
 * Choose a tab and no other one, as if by pointer.
 * @param w (Win*)
 * @param t (Tab*) not a favorite
 * @return (void)
 */
void pick_only(Win* w, Tab* t) {
    pick_clear(w);
    if (hold(w, (HitId){H_TAB, tabs_find(w, split_head(t))}, true))
        pick_mark(t, true);
}

/**
 * Choose a folder with all that is in it, or let go of it.
 * @param w (Win*)
 * @param f (const Folder*)
 * @param on (bool)
 * @return (void)
 */
static void set_folder(Win* w, const Folder* f, bool on) {
    for (size_t i = 0; i < w->folders.list.n; i++)
        if (folder_within(w->folders.list.p[i], f))
            w->folders.list.p[i]->picked = on;
    for (size_t i = 0; i < w->tabs.n; i++)
        if (w->tabs.p[i]->folder && folder_within(w->tabs.p[i]->folder, f))
            pick_mark(w->tabs.p[i], on);
}

/**
 * Find out which folders are chosen: those that were, unless a tab in them is not any more.
 * @param w (Win*)
 * @return (void)
 */
void pick_frame(Win* w) {
    bool live = pick_live(w);
    for (size_t i = 0; i < w->folders.list.n; i++) {
        Folder* f = w->folders.list.p[i];
        f->chosen = live && f->picked && f->space == w->space;
    }
    for (size_t i = 0; live && i < w->tabs.n; i++)
        for (Folder* f = w->tabs.p[i]->picked ? NULL : w->tabs.p[i]->folder; f; f = f->up)
            f->chosen = false;
}

/**
 * Choose a row or let go of it, as with Command. The active tab is chosen with the first other one.
 * @param w (Win*)
 * @param h (HitId) a tab or a folder
 * @return (void)
 */
static void toggle(Win* w, HitId h) {
    bool fresh = !pick_live(w);
    Tab* t     = h.kind == H_TAB ? w->tabs.p[h.i] : NULL;
    if (!hold(w, h, true) || (t && t->win != w))
        return;
    if (fresh && t != split_head(win_base(w)))
        pick_mark(win_base(w), true);
    if (t)
        pick_mark(t, !t->picked);
    else {
        Folder* f = w->folders.list.p[h.i];
        pick_frame(w);
        set_folder(w, f, !f->chosen);
    }
    w->pick.from = (HitId){h.kind, row_id(w, h)};
    int n        = pick_count(w);
    if (t) {
        char many[96];
        snprintf(many, sizeof many, trn((u64)n, "%d tab selected", "%d tabs selected"), n);
        access_say(w, t->picked ? tr(STR_FMT " added. %s") : tr(STR_FMT " removed. %s"),
                   STR_ARG(tab_label(t)), many);
    } else
        pick_say(w);
    if (!n)
        pick_clear(w);
}

/**
 * List the rows of tabs and folders as they are shown.
 * @param w (Win*)
 * @param out (HitIds*)
 * @return (void)
 */
static void list_shown(Win* w, HitIds* out) {
    bool side = win_side(w);
    if (side)
        folders_rows(w, out);
    for (int i = 0; i < (int)w->tabs.n; i++)
        if (tab_shown(w, w->tabs.p[i]) && !w->tabs.p[i]->fav && !(side && w->tabs.p[i]->pinned))
            vec_push(out, (HitId){H_TAB, i});
}

/**
 * Return the place of a row in a list, or that of the active tab when it is not there.
 * @param w (const Win*)
 * @param v (const HitIds*)
 * @param h (HitId) with an id
 * @return (int)
 */
static int row_place(const Win* w, const HitIds* v, HitId h) {
    int at = 0, want = h.kind == H_TAB || h.kind == H_FOLDER ? row_index(w, h.kind, h.i) : -1;
    for (size_t i = 0; i < v->n; i++) {
        if (want >= 0 && v->p[i].kind == h.kind && v->p[i].i == want)
            return (int)i;
        if (v->p[i].kind == H_TAB && v->p[i].i == w->active)
            at = (int)i;
    }
    return at;
}

/**
 * Choose all rows between two; a closed folder counts with all that is in it.
 * @param w (Win*)
 * @param to (HitId) a tab or a folder
 * @param add (bool) to those that are chosen already
 * @param mouse (bool)
 * @return (void)
 */
static void range(Win* w, HitId to, bool add, bool mouse) {
    HitId from = pick_live(w) && w->pick.from.kind ? w->pick.from : (HitId){H_TAB, win_base(w)->id};
    if (!hold(w, to, mouse))
        return;
    HitIds v = {0};
    list_shown(w, &v);
    int a = row_place(w, &v, from), b = row_place(w, &v, (HitId){to.kind, row_id(w, to)});
    if (!add)
        unmark(w);
    for (int i = MIN(a, b); i <= MAX(a, b) && i < (int)v.n; i++) {
        Folder* f = v.p[i].kind == H_FOLDER ? w->folders.list.p[v.p[i].i] : NULL;
        if (!f)
            pick_mark(w->tabs.p[v.p[i].i], true);
        else if (f->shut)
            set_folder(w, f, true);
        else
            f->picked = true;
    }
    vec_free(&v);
    w->pick.from = from;
    pick_say(w);
}

/**
 * Choose every tab and folder of the space, also what is in closed ones.
 * @param w (Win*)
 * @return (void)
 */
void pick_all(Win* w) {
    HitId at = access_at(w);
    if (!hold(w, at.kind == H_TAB || at.kind == H_FOLDER ? at : (HitId){H_TAB, w->active}, false))
        return;
    for (size_t i = 0; i < w->tabs.n; i++)
        if (tab_shown(w, w->tabs.p[i]))
            pick_mark(w->tabs.p[i], true);
    for (size_t i = 0; i < w->folders.list.n; i++)
        w->folders.list.p[i]->picked = w->folders.list.p[i]->space == w->space;
    pick_say(w);
}

/**
 * Tell whether a press on a control leaves the choice as it is.
 * @param w (const Win*)
 * @param kind (u8)
 * @return (bool)
 */
bool pick_holds(const Win* w, u8 kind) {
    return (kind == H_TAB || kind == H_FOLDER || kind == H_TAB_CLOSE || kind == H_TOAST_ACT ||
            kind == H_TOAST) &&
           pick_live(w);
}

/**
 * Handle a press of the main button on the list of tabs: with Command it chooses the row or lets go
 * of it, with Shift all rows up to it. One on a chosen tab gets ready to drag all of them.
 * @param w (Win*)
 * @param h (HitId)
 * @param m (Mods)
 * @param x (f32)
 * @param y (f32)
 * @return (bool) false when it means what it always does
 */
bool pick_press(Win* w, HitId h, Mods m, f32 x, f32 y) {
    if (h.kind == H_TAB_CLOSE && (m.meta || m.shift))
        h.kind = H_TAB;
    bool row     = h.kind == H_TAB || h.kind == H_FOLDER;
    bool can     = row && !w->quick && !w->cover && !(h.kind == H_TAB && w->tabs.p[h.i]->fav);
    w->pick.held = false;
    if (can && (m.meta || m.shift) && !w->peek) {
        if (m.shift)
            range(w, h, m.meta, true);
        else
            toggle(w, h);
        w->press = (HitId){0, 0};
        return true;
    }
    if (!pick_live(w) || h.kind == H_TAB_CLOSE)
        return false;
    if (h.kind != H_TAB || !pick_has(w, w->tabs.p[h.i])) {
        if (row)
            pick_clear(w);
        return false;
    }
    w->pick.held = true;
    step_free(w->pick.dragged);
    w->pick.dragged = step_take(w);
    drag_start(w, w->tabs.p[h.i], x, y, NULL);
    return true;
}

/**
 * Note how the tabs stand when a drag of one that is not chosen begins to move.
 * @param w (Win*)
 * @return (void)
 */
void pick_lift(Win* w) {
    if (w->pick.held || w->drag.tab->fav)
        return;
    step_free(w->pick.dragged);
    w->pick.dragged = step_take(w);
}

/**
 * End the choice with a click on one of the chosen tabs, which is shown.
 * @param w (Win*)
 * @param i (int)
 * @return (bool) false when none was pressed
 */
bool pick_click(Win* w, int i) {
    if (!w->pick.held)
        return false;
    Tab* t = w->tabs.p[i];
    pick_clear(w);
    win_focus(w, FOCUS_PAGE);
    win_select(w, tabs_find(w, t));
    return true;
}

/**
 * Go on from the row with the keyboard and choose all rows between it and the first one.
 * @param w (Win*)
 * @param by (int) rows; it stops at the ends
 * @return (void)
 */
static void extend(Win* w, int by) {
    HitIds v = {0};
    HitId at = access_at(w);
    list_shown(w, &v);
    if (!v.n)
        return;
    if (!pick_live(w))
        w->pick.from = (HitId){at.kind, row_id(w, at)};
    HitId from = w->pick.from;
    int i      = row_place(w, &v, (HitId){at.kind, row_id(w, at)});
    HitId to =
        v.p[by < 0 ? MAX(0, i + MAX(by, -(int)v.n)) : MIN((int)v.n - 1, i + MIN(by, (int)v.n))];
    vec_free(&v);
    if (!hold(w, to, false))
        return;
    w->pick.from = from;
    range(w, to, false, false);
}

/**
 * Take back what was done to the chosen tabs, as long as the message about it is there, unless Undo
 * is for a text that is edited.
 * @param w (Win*)
 * @param t (const Tab*) the active one
 * @param f (const TextField*) has the keyboard; or NULL: the page has it
 * @param cmd (Str) an editing command, by its AppKit name
 * @return (bool) false when it is for the field or the page
 */
bool pick_text_key(Win* w, const Tab* t, const TextField* f, Str cmd) {
    Rect caret;
    if (!w->pick.step || app.in_page || !str_eq(cmd, S("undo")) ||
        (f ? f->undo.n > 0 : t->page && page_caret_rect(t->page, &caret)))
        return false;
    toast_undo(w);
    return true;
}

/**
 * Do what a key means for the chosen tabs while a row of the list has the keyboard.
 * @param w (Win*)
 * @param cmd (Str) an editing command, by its AppKit name
 * @return (bool) false when it means what it always does
 */
bool pick_key(Win* w, Str cmd) {
    static const struct {
        const char* cmd;
        bool side, top;
        int by;
    } keys[] = {{"moveUpAndModifySelection", true, false, -1},
                {"moveDownAndModifySelection", true, false, 1},
                {"moveLeftAndModifySelection", false, true, -1},
                {"moveRightAndModifySelection", false, true, 1},
                {"moveToBeginningOfDocumentAndModifySelection", true, true, -INT_MAX},
                {"moveToEndOfDocumentAndModifySelection", true, true, INT_MAX},
                {"moveToBeginningOfLineAndModifySelection", false, true, -INT_MAX},
                {"moveToEndOfLineAndModifySelection", false, true, INT_MAX},
                {"pageUpAndModifySelection", true, true, -10},
                {"pageDownAndModifySelection", true, true, 10}};

    static const char* const ends[] = {"moveUp",        "moveDown",  "moveLeft",     "moveRight",
                                       "insertNewline", "insertTab", "insertBacktab"};

    w->pick.mouse = false;
    if (str_eq(cmd, S("undo")) && w->pick.step) {
        toast_undo(w);
        return true;
    }
    u8 kind = access_at(w).kind;
    if ((kind != H_TAB && kind != H_FOLDER && kind != H_NEW_TAB) || w->quick || w->cover)
        return false;
    if (str_eq(cmd, S("selectAll"))) {
        pick_all(w);
        return true;
    }
    for (size_t i = 0; i < ARRAY_LEN(keys); i++)
        if (str_eq(cmd, str_c(keys[i].cmd))) {
            if (win_side(w) ? keys[i].side : keys[i].top)
                extend(w, keys[i].by);
            return true;
        }
    if (!pick_live(w))
        return false;
    if (str_eq(cmd, S("copy")) || str_eq(cmd, S("deleteBackward")) ||
        str_eq(cmd, S("deleteForward")))
        return pick_command(w, str_eq(cmd, S("copy")) ? CMD_COPY_URL : CMD_CLOSE_TAB);
    if (str_eq(cmd, S("cancelOperation"))) {
        pick_clear(w);
        access_say(w, tr("Selection ended"));
        return true;
    }
    for (size_t i = 0; i < ARRAY_LEN(ends); i++)
        if (str_eq(cmd, str_c(ends[i])))
            pick_clear(w);
    return false;
}

/**
 * Tell whether the row with the keyboard needs no ring: it was chosen by pointer.
 * @param w (const Win*)
 * @return (bool)
 */
bool pick_quiet(const Win* w) { return w->pick.mouse; }

/**
 * Tell whether a tab goes along with another chosen one that is being dragged.
 * @param w (const Win*)
 * @param t (const Tab*)
 * @return (bool)
 */
bool pick_moves(const Win* w, const Tab* t) {
    return w->pick.held && w->drag.on && w->drag.moved && t->picked && split_head(w->drag.tab) != t;
}

/**
 * Draw the tint of a chosen row over the ground that it has.
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param r (Rect)
 * @param active (bool)
 * @return (void)
 */
void pick_ground(Canvas* c, const Theme* t, Rect r, bool active) {
    ui_rrect(c, r, 8, chosen_color(t, false));
    if (active || app.more_contrast || app.no_color_only)
        ui_border(c, r, 8, active ? 1.5f : 1, col_a(t->accent, active ? .8f : .6f));
}

/**
 * Draw how many tabs are being dragged, at the end of the row under the pointer.
 * @param w (const Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param row (Rect)
 * @return (f32) the width it takes, 0 for a single tab
 */
f32 pick_badge(const Win* w, Canvas* c, const Theme* t, Rect row) {
    int n = w->pick.held ? pick_count(w) : 0;
    if (n < 2)
        return 0;
    char s[16];
    snprintf(s, sizeof s, "%d", n);
    TextStyle st = {11, 600, false};
    f32 bw       = MAX(20, ui_text_w(str_c(s), st) + 12);
    Rect b       = {row.x + row.w - bw - 7, row.y + (row.h - 18) / 2, bw, 18};
    ui_rrect(c, b, 9, t->fill);
    ui_text(c, b, str_c(s), st, t->on_accent, TX_CENTER | TX_CLIP);
    return bw + 6;
}

/**
 * Append that a tab is chosen, and with how many others.
 * @param w (const Win*)
 * @param t (const Tab*)
 * @param b (Buf*)
 * @return (void)
 */
void pick_note(const Win* w, const Tab* t, Buf* b) {
    if (pick_has(w, t))
        buf_printf(b, tr(", one of %d selected"), pick_count(w));
}
