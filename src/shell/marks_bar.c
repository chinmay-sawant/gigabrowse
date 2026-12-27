#include "kit.h"
#include "marks.h"
#include "window_priv.h"
#include <stdio.h>

#define DRAG_FROM 5.f
#define INTO_EDGE .25f

static struct {
    Win* w;
    int n;
    u32 gen;
    f32 x;
    bool moved;
    int to;
    bool into;
} held;

/**
 * Tell the menu bar, the windows and the open pages that the bookmarks have changed.
 * @return (void)
 */
void marks_changed(void) {
    plat_marks_changed();
    pages_touch(LIB_BOOKMARKS);
    for (size_t i = 0; i < app.wins.n; i++)
        win_dirty(app.wins.p[i], DIRTY_UI);
}

/**
 * Show bookmarks as a menu and go to the chosen one.
 * @param w (Win*)
 * @param at (int) the first
 * @param end (int) after the last
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
static void show_menu(Win* w, int at, int end, f32 x, f32 y) {
    const u32 gen = app.prof.marks_gen;
    MarkMenu m    = {0};
    marks_menu(&app.prof, at, end, &m);
    int r = m.items.n ? plat_menu_tree(w, x, y, m.items.p, m.levels.p, (int)m.items.n) : 0;
    marks_menu_free(&m);
    if (r > 0 && app.prof.marks_gen == gen && !mark_is_folder(&app.prof.marks.p[r - 1])) {
        char* url = str_dupz(str_c(app.prof.marks.p[r - 1].url));
        win_navigate(w, str_c(url));
        free(url);
    }
}

/**
 * Go to a bookmark, or show what is in a folder.
 * @param w (Win*)
 * @param i (int)
 * @param x (f32) where the menu of a folder goes
 * @param y (f32)
 * @param behind (bool) in a new tab behind the active one
 * @return (void)
 */
void marks_open(Win* w, int i, f32 x, f32 y, bool behind) {
    if (i < 0 || i >= (int)app.prof.marks.n)
        return;
    if (mark_is_folder(&app.prof.marks.p[i])) {
        show_menu(w, i + 1, marks_end(&app.prof, i), x, y);
        return;
    }
    char* url = str_dupz(str_c(app.prof.marks.p[i].url));
    if (behind)
        win_open(w, str_c(url), false, w->active + 1);
    else
        win_navigate(w, str_c(url));
    free(url);
}

/**
 * Show the bookmarks that do not fit in the bar.
 * @param w (Win*)
 * @return (void)
 */
void marks_rest(Win* w) {
    int at = marks_top(&app.prof, w->g.marks_shown);
    if (at >= 0)
        show_menu(w, at, (int)app.prof.marks.n, w->g.marks_more.x, w->g.marks_more.y + 26);
}

enum {
    CM_OPEN = 1,
    CM_TAB,
    CM_COPY,
    CM_LEFT,
    CM_RIGHT,
    CM_OUT,
    CM_NEW,
    CM_RENAME,
    CM_REMOVE,
    CM_EDIT,
    CM_MOVE,
    CM_FOLDERS = 100
};

/**
 * Add an item to a menu with submenus.
 * @param m (MarkMenu*)
 * @param title (const char*) NULL: a separator
 * @param id (int)
 * @param off (bool)
 * @param level (int)
 * @return (void)
 */
static void put(MarkMenu* m, const char* title, int id, bool off, int level) {
    vec_push(&m->items, (MenuItem){title, id, off, false});
    vec_push(&m->levels, (u8)level);
}

/**
 * Add the folders that a bookmark can go to, those in others below them.
 * @param m (MarkMenu*)
 * @param i (int)
 * @return (void)
 */
static void put_folders(MarkMenu* m, int i) {
    const Profile* p = &app.prof;
    const int up = marks_up(p, i), end = marks_end(p, i);
    bool any = false;
    put(m, "Move To", CM_MOVE, false, 0);
    put(m, "Bookmarks Bar", CM_OUT, up < 0, 1);
    for (int k = 0; k < (int)p->marks.n; k++) {
        if (!mark_is_folder(&p->marks.p[k]) || (k >= i && k < end))
            continue;
        if (!any)
            put(m, NULL, 0, false, 1);
        any = true;
        put(m, p->marks.p[k].title, CM_FOLDERS + k, k == up, 1);
    }
}

/**
 * Ask for the name of a folder.
 * @param w (Win*)
 * @param heading (const char*)
 * @param now (Str)
 * @param out (Buf*)
 * @return (bool) false when there is none
 */
static bool ask_name(Win* w, const char* heading, Str now, Buf* out) {
    char* was = str_dupz(now);
    bool ok   = plat_dialog(w, 2, heading, S("Name of the folder"), str_c(was), out, NULL) == 1;
    free(was);
    return ok && str_trim(buf_str(out)).n;
}

/**
 * Make a folder in the place of a bookmark, and put the bookmark into it.
 * @param w (Win*)
 * @param i (int)
 * @return (void)
 */
static void folder_around(Win* w, int i) {
    Buf name = {0};
    if (ask_name(w, "New Folder", S(""), &name) && i < (int)app.prof.marks.n) {
        int f = marks_folder_new(&app.prof, str_trim(buf_str(&name)), i, app.prof.marks.p[i].level);
        marks_put(&app.prof, f + 1, f, NULL);
    }
    buf_free(&name);
}

/**
 * Give a folder another name.
 * @param w (Win*)
 * @param i (int)
 * @return (void)
 */
static void rename_folder(Win* w, int i) {
    Buf name = {0};
    if (ask_name(w, "Rename Folder", str_c(app.prof.marks.p[i].title), &name) &&
        i < (int)app.prof.marks.n && mark_is_folder(&app.prof.marks.p[i])) {
        free(app.prof.marks.p[i].title);
        app.prof.marks.p[i].title = str_dupz(str_trim(buf_str(&name)));
        profile_save_marks(&app.prof);
    }
    buf_free(&name);
}

static MarkList gone;
static int gone_at;

/**
 * Bring back what was removed last (button of the message).
 * @param w (Win*)
 * @return (void)
 */
static void put_back(Win* w) {
    marks_restore(&app.prof, &gone, gone_at);
    marks_changed();
}

/**
 * Remove a bookmark or a folder with what is in it, with Undo.
 * @param w (Win*)
 * @param i (int)
 * @return (void)
 */
void marks_remove(Win* w, int i) {
    marks_free(&gone);
    gone_at = i;
    marks_take(&app.prof, i, &gone);
    if (!gone.n)
        return;
    Buf b = {0};
    buf_printf(&b, tr("Removed " STR_FMT), STR_ARG(str_cut(str_c(gone.p[0].title), 60)));
    if (gone.n > 1)
        buf_printf(&b, tr(" with %zu in it"), gone.n - 1);
    buf_putc(&b, 0);
    win_toast_call(w, b.p, "Undo", put_back);
    buf_free(&b);
}

/**
 * Do what the context menu of a bookmark says.
 * @param w (Win*)
 * @param i (int)
 * @param r (int)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
static void run(Win* w, int i, int r, f32 x, f32 y) {
    Profile* p = &app.prof;
    if (r == CM_OPEN || r == CM_TAB)
        marks_open(w, i, x, y, r == CM_TAB);
    else if (r == CM_COPY)
        address_copy(str_c(p->marks.p[i].url));
    else if (r == CM_LEFT || r == CM_RIGHT)
        marks_step(p, i, r == CM_LEFT ? -1 : 1, NULL);
    else if (r == CM_OUT)
        marks_put(p, i, -1, NULL);
    else if (r == CM_NEW)
        folder_around(w, i);
    else if (r == CM_RENAME)
        rename_folder(w, i);
    else if (r == CM_REMOVE)
        marks_remove(w, i);
    else if (r == CM_EDIT)
        win_command(w, CMD_BOOKMARKS);
    else if (r >= CM_FOLDERS)
        marks_put(p, i, r - CM_FOLDERS, NULL);
    if (r)
        marks_changed();
}

/**
 * Show the context menu of a bookmark or folder and do what is chosen.
 * @param w (Win*)
 * @param i (int)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void marks_context(Win* w, int i, f32 x, f32 y) {
    if (i < 0 || i >= (int)app.prof.marks.n)
        return;
    const u32 gen     = app.prof.marks_gen;
    const bool folder = mark_is_folder(&app.prof.marks.p[i]);
    MarkMenu m        = {0};
    put(&m, "Open", CM_OPEN, false, 0);
    if (!folder) {
        put(&m, "Open in New Tab", CM_TAB, false, 0);
        put(&m, NULL, 0, false, 0);
        put(&m, "Copy Address", CM_COPY, false, 0);
    }
    put(&m, NULL, 0, false, 0);
    put(&m, "Move Left", CM_LEFT, i == 0, 0);
    put(&m, "Move Right", CM_RIGHT, marks_end(&app.prof, i) == (int)app.prof.marks.n, 0);
    put_folders(&m, i);
    put(&m, "New Folder with This\xE2\x80\xA6", CM_NEW, false, 0);
    put(&m, NULL, 0, false, 0);
    if (folder)
        put(&m, "Rename\xE2\x80\xA6", CM_RENAME, false, 0);
    put(&m, "Remove", CM_REMOVE, false, 0);
    put(&m, NULL, 0, false, 0);
    put(&m, "Edit Bookmarks", CM_EDIT, false, 0);
    int r = plat_menu_tree(w, x, y, m.items.p, m.levels.p, (int)m.items.n);
    marks_menu_free(&m);
    if (app.prof.marks_gen == gen)
        run(w, i, r, x, y);
}

/**
 * Take note of a press on a bookmark, which may become a drag.
 * @param w (Win*)
 * @param n (int)
 * @param x (f32)
 * @return (void)
 */
void marks_press(Win* w, int n, f32 x) {
    held.w     = w;
    held.n     = n;
    held.gen   = app.prof.marks_gen;
    held.x     = x;
    held.moved = false;
    held.to    = n;
    held.into  = false;
}

/**
 * Forget the bookmark that is held in a window that closes.
 * @param w (const Win*)
 * @return (void)
 */
void marks_gone(const Win* w) {
    if (held.w == w)
        held.w = NULL;
}

/**
 * Follow the pointer with the bookmark that is held.
 * @param w (Win*)
 * @param x (f32)
 * @return (bool)
 */
bool marks_drag(Win* w, f32 x) {
    if (held.w != w)
        return false;
    if (!held.moved && fabsf(x - held.x) < DRAG_FROM)
        return true;
    held.moved = true;
    held.to    = (int)w->g.marks.n;
    held.into  = false;
    for (int k = 0; k < (int)w->g.marks.n; k++) {
        const Rect r = w->g.marks.p[k];
        if (x >= r.x + r.w)
            continue;
        const f32 part = (x - r.x) / r.w;
        const int i    = marks_top(&app.prof, k);
        held.into      = k != held.n && i >= 0 && mark_is_folder(&app.prof.marks.p[i]) &&
                    part > INTO_EDGE && part < 1 - INTO_EDGE;
        held.to = held.into || part < .5f ? k : k + 1;
        break;
    }
    win_dirty(w, DIRTY(L_CHROME));
    return true;
}

/**
 * Let go of the bookmark that is held.
 * @param w (Win*)
 * @return (bool) true: it was dragged, and is where it was dropped
 */
bool marks_drop(Win* w) {
    if (held.w != w)
        return false;
    const bool moved = held.moved;
    const int from = marks_top(&app.prof, held.n), to = marks_top(&app.prof, held.to);
    held.w = NULL;
    win_dirty(w, DIRTY(L_CHROME));
    if (!moved || from < 0 || held.gen != app.prof.marks_gen)
        return moved;
    if (held.into ? marks_put(&app.prof, from, to, NULL)
                  : marks_move(&app.prof, from, to < 0 ? (int)app.prof.marks.n : to, 0, NULL))
        marks_changed();
    return true;
}

/**
 * Show where the bookmark that is dragged would go: a line between two, or a folder lit up.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
void marks_paint_drop(Win* w, Canvas* c, const Theme* t) {
    const int n = (int)w->g.marks.n;
    if (held.w != w || !held.moved || !n)
        return;
    const Rect r = w->g.marks.p[MIN(held.to, n - 1)];
    if (held.into) {
        ui_rrect(c, r, 6, col_a(t->accent, .22f));
        ui_border(c, r, 6, 1.5f, t->accent);
        return;
    }
    const f32 x = held.to < n ? r.x - 2 : r.x + r.w;
    ui_rrect(c, (Rect){x, r.y + 3, 2, r.h - 6}, 1, t->accent);
}
