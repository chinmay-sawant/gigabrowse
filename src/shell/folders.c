#include "shelf.h"
#include "foldtree.h"
#include "kit.h"
#include "pick.h"
#include "live.h"
#include "window_priv.h"
#include "motion.h"
#include <limits.h>
#include <stdio.h>

#define INDENT 14.f
#define NAME_ROOM 110.f
#define NEW_NAME "New Folder"

enum { PICK_NEW = 100, PICK_OUT, PICK_WHERE, PICK_INTO, PICK_INTO_MAX = 8 };

/**
 * Tell whether a tab shows although its folder is closed: it is on screen, or was when another one
 * was pressed, as no row may move away from under the pointer.
 * @param w (const Win*)
 * @param t (const Tab*)
 * @return (bool)
 */
static bool stays_out(const Win* w, const Tab* t) {
    return win_layer(t) != L__N ||
           (w->press.kind == H_TAB && !(t->folder->share * t->folder->a > 0) && t->tw > 0);
}

/**
 * Tell whether a tab is left out: its folder is closed and it is not on screen, or it is an entry
 * of a feed that is not loaded and the tabs are along the top.
 * @param t (const Tab*)
 * @return (bool)
 */
bool tab_folded(const Tab* t) {
    if (!app.prof.set.sidebar)
        return live_unopened(t);
    return folder_hidden(t->folder) && !stays_out(t->win, t);
}

/**
 * Open the folders around a folder and scroll the sidebar so that its row shows.
 * @param w (Win*)
 * @param f (Folder*)
 * @return (void)
 */
void folder_show(Win* w, Folder* f) {
    if (w->closing)
        return;
    for (Folder* up = f->up; up; up = up->up)
        up->shut = false;
    chrome_layout(w);
    Rect l = w->g.list;
    if (f->y - FADE < l.y)
        w->tab_scroll -= l.y + FADE - f->y;
    else if (f->y + SIDE_STEP + FADE > l.y + l.h)
        w->tab_scroll += f->y + SIDE_STEP + FADE - l.y - l.h;
    chrome_layout(w);
}

/**
 * Return the folder whose name is being edited, or NULL.
 * @param w (const Win*)
 * @return (Folder*)
 */
Folder* folder_renaming(const Win* w) {
    return w->focus == FOCUS_FOLDER ? w->folders.renaming : NULL;
}

/**
 * Edit the name of a folder in its row.
 * @param w (Win*)
 * @param f (Folder*)
 * @return (void)
 */
void folder_rename(Win* w, Folder* f) {
    w->folders.renaming = f;
    w->folders.naming   = 0;
    set_z(&w->folders.old_name, str_c(f->name));
    field_set(&w->folders.name, str_c(f->name), true);
    if (win_tucked(w)) {
        w->side_open  = true;
        w->side_close = in(w->g.side, w->mx, w->my) ? 0 : now_ms() + 500;
    }
    win_focus(w, FOCUS_FOLDER);
    folder_show(w, f);
}

/**
 * Give the folder the name in the field, or the one it had while the field is empty; or the tab.
 * @param w (Win*)
 * @return (void)
 */
void folder_edited(Win* w) {
    Str s  = folder_fit_name(buf_str(&w->folders.name.text));
    Tab* t = tab_naming(w);
    if (t)
        tab_named(w, t);
    if (!folder_renaming(w))
        return;
    set_z(&w->folders.renaming->name, s.n ? s : str_c(w->folders.old_name));
    session_touch();
    win_dirty(w, DIRTY(L_CHROME));
}

/**
 * Run a command that ends the editing of a name: Escape brings the old one back. Those who go
 * around by keyboard are at the folder then, others in the page.
 * @param w (Win*)
 * @param cmd (Str)
 * @return (bool) false for all others
 */
bool folder_command(Win* w, Str cmd) {
    static const char* const done[] = {
        "cancelOperation", "cancel",        "insertNewline", "insertNewlineIgnoringFieldEditor",
        "insertLineBreak", "insertBacktab", "insertTab"};
    for (size_t i = 0; i < ARRAY_LEN(done); i++)
        if (str_eq(cmd, str_c(done[i]))) {
            Tab* t = tab_naming(w);
            if (i < 2 && t)
                tab_name_back(w, t);
            else if (i < 2) {
                field_set(&w->folders.name, S(""), false);
                folder_edited(w);
            }
            if ((app.all_keys || app.voiceover) && w->folders.renaming)
                access_enter(w, (HitId){H_FOLDER, folder_index(w, w->folders.renaming)});
            else if ((app.all_keys || app.voiceover) && t)
                access_enter(w, (HitId){H_TAB, tabs_find(w, t)});
            else
                win_focus(w, FOCUS_PAGE);
            return true;
        }
    return false;
}

/**
 * Make a folder in another one, or beside the outermost ones, and let the user name it.
 * @param w (Win*)
 * @param up (Folder*) that it goes into, or NULL
 * @param t (Tab*) that it is put around, in the place of the tab, or NULL: it is the last one
 * @return (void)
 */
static void make_folder(Win* w, Folder* up, Tab* t) {
    int space = up ? up->space : w->space;
    if (w->folders.list.n >= FOLDER_LIMIT || level_in(up) >= FOLDER_DEPTH) {
        win_toast(w,
                  level_in(up) >= FOLDER_DEPTH ? "Folders cannot go any deeper"
                                               : "There is no room for more folders",
                  0);
        return;
    }
    Rows r = {0};
    rows_list(w, space, &r);
    size_t at = t ? rows_find(&r, NULL, t) : up ? rows_end(&r, rows_find(&r, up, NULL)) : r.n;
    Folder* f = folder_add(w, S(NEW_NAME), up, space, INT_MAX, false);
    vec_insert(&r, at, (Row){f, NULL});
    if (t)
        r.p[at + 1].f = f;
    rows_apply(w, space, &r);
    vec_free(&r);
    folder_show(w, f);
    f->vx = f->x;
    f->vy = f->y;
    folder_rename(w, f);
}

/**
 * Make a folder and let the user name it: around a tab, in its place, or empty after the pinned
 * ones. A tab that is alone in a folder without a name of its own keeps that one.
 * @param w (Win*)
 * @param t (Tab*) a tab of the space on show, or NULL
 * @return (void)
 */
void folder_new(Win* w, Tab* t) {
    if (w->closing)
        return;
    t = t && !t->fav ? split_head(t) : NULL;
    if (t && !t->pinned)
        tabs_place(w, t, true, INT_MAX);
    Rows r = {0};
    rows_list(w, w->space, &r);
    vec_free(&r);
    Folder* in = t ? t->folder : NULL;
    if (in && in->n + in->inside == 1 && str_eq(str_c(in->name), S(NEW_NAME)))
        folder_rename(w, in);
    else
        make_folder(w, in, t);
}

/**
 * Make a folder inside another one, at its end, and let the user name it.
 * @param w (Win*)
 * @param i (int)
 * @return (void)
 */
void folder_new_inside(Win* w, int i) {
    if ((size_t)i < w->folders.list.n && !w->closing)
        make_folder(w, w->folders.list.p[i], NULL);
}

/**
 * Open a closed folder or close an open one.
 * @param w (Win*)
 * @param i (int)
 * @return (void)
 */
void folder_toggle(Win* w, int i) {
    if ((size_t)i >= w->folders.list.n)
        return;
    Folder* f = w->folders.list.p[i];
    HitId kbd = access_at(w);
    f->shut   = !f->shut;
    if ((kbd.kind == H_TAB && tab_folded(w->tabs.p[kbd.i])) ||
        (kbd.kind == H_FOLDER && folder_hidden(w->folders.list.p[kbd.i]->up)))
        access_enter(w, (HitId){H_FOLDER, i});
    session_touch();
    win_dirty(w, DIRTY(L_CHROME));
    access_say(w, f->shut ? tr("%s, folder closed") : tr("%s, folder open"), f->name);
    plat_wake();
}

/**
 * Open or close a folder with all the folders in it, or all folders of the space on show.
 * @param w (Win*)
 * @param in (Folder*) NULL for the space
 * @param shut (bool)
 * @return (void)
 */
void folders_fold(Win* w, Folder* in, bool shut) {
    HitId kbd = access_at(w);
    int n     = 0;
    for (size_t i = 0; i < w->folders.list.n; i++) {
        Folder* f = w->folders.list.p[i];
        if (f->space != folders_space(w) || !folder_within(f, in))
            continue;
        f->shut = shut;
        n++;
    }
    Folder* f = kbd.kind == H_FOLDER ? w->folders.list.p[kbd.i]->up
                : kbd.kind == H_TAB  ? w->tabs.p[kbd.i]->folder
                                     : NULL;
    if (shut && f && folder_hidden(f))
        access_enter(w, (HitId){H_FOLDER, folder_index(w, folder_outside(f))});
    session_touch();
    win_dirty(w, DIRTY(L_CHROME));
    access_say(w,
               shut ? trn((u64)n, "%d folder closed", "%d folders closed")
                    : trn((u64)n, "%d folder open", "%d folders open"),
               n);
    plat_wake();
}

/**
 * Tell whether a command about the folders of the space makes sense now.
 * @param w (const Win*)
 * @param cmd (int)
 * @return (bool) false for other commands too
 */
bool folder_can(const Win* w, int cmd) {
    const Tab* t = w->tabs.p[w->active];
    if (!app.prof.set.sidebar)
        return false;
    switch (cmd) {
    case CMD_FOLDER_NEW:
    case CMD_FOLDER_TAB:
        return true;
    case CMD_FOLDER_OUT:
        return t->folder != NULL;
    case CMD_FOLDER_MOVE:
        return folders_here(w);
    case CMD_FOLDERS_OPEN:
    case CMD_FOLDERS_SHUT:
        for (size_t i = 0; i < w->folders.list.n; i++)
            if (w->folders.list.p[i]->space == folders_space(w) &&
                w->folders.list.p[i]->shut == (cmd == CMD_FOLDERS_OPEN))
                return true;
        return false;
    default:
        return false;
    }
}

/**
 * Carry out a command about folders.
 * @param w (Win*) with tabs
 * @param cmd (int)
 * @return (bool) false when it is another command
 */
bool folder_run(Win* w, int cmd) {
    Tab* t = win_base(w);
    switch (cmd) {
    case CMD_FOLDER_NEW:
        folder_new(w, NULL);
        return true;
    case CMD_FOLDER_TAB:
        folder_new(w, t);
        return true;
    case CMD_FOLDER_OUT:
        folder_take_out(w, t);
        return true;
    case CMD_FOLDER_MOVE:
        folder_ask(w, (HitId){H_TAB, w->active});
        return true;
    case CMD_FOLDERS_OPEN:
    case CMD_FOLDERS_SHUT:
        folders_fold(w, NULL, cmd == CMD_FOLDERS_SHUT);
        return true;
    default:
        return false;
    }
}

enum {
    FM_RENAME = 1,
    FM_TOGGLE,
    FM_NEW,
    FM_APART,
    FM_INSIDE,
    FM_OPEN_ALL,
    FM_SHUT_ALL,
    FM_WHERE,
    FM_OUT,
    FM_DELETE,
    FM_KEEP,
    FM_SPACE = 20
};

/**
 * Do what was chosen in the menu of a folder.
 * @param w (Win*)
 * @param i (int)
 * @param r (int) number of the item
 * @return (void)
 */
static void choose_for_folder(Win* w, int i, int r) {
    Folder* f = w->folders.list.p[i];
    if (live_folder_choice(w, f, r))
        return;
    switch (r) {
    case FM_RENAME:
        folder_rename(w, f);
        break;
    case FM_TOGGLE:
        folder_toggle(w, i);
        break;
    case FM_NEW:
        folder_new(w, NULL);
        break;
    case FM_APART:
        folder_remove(w, i);
        break;
    case FM_INSIDE:
        folder_new_inside(w, i);
        break;
    case FM_OPEN_ALL:
    case FM_SHUT_ALL:
        folders_fold(w, f, r == FM_SHUT_ALL);
        break;
    case FM_WHERE:
        folder_ask(w, (HitId){H_FOLDER, i});
        break;
    case FM_OUT:
        folder_nest(w, f, NULL);
        break;
    case FM_DELETE:
        folder_delete(w, i);
        break;
    default:
        if (r >= FM_SPACE)
            folder_to_space(w, f, r - FM_SPACE);
        break;
    }
}

/**
 * Show the menu of a folder and do what is chosen.
 * @param w (Win*)
 * @param i (int)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void folder_menu(Win* w, int i, f32 x, f32 y) {
    if ((size_t)i >= w->folders.list.n)
        return;
    const Folder* f = w->folders.list.p[i];
    char all[160];
    const bool gone = app.prof.incognito;
    if (f->n == 1)
        snprintf(all, sizeof all, "%s",
                 gone ? tr("Delete Folder and Its Tab") : tr("Archive Folder and Its Tab"));
    else if (f->n)
        snprintf(all, sizeof all,
                 gone ? tr("Delete Folder and %d Tabs") : tr("Archive Folder and %d Tabs"), f->n);
    else
        snprintf(all, sizeof all, "%s", gone ? tr("Delete Folder") : tr("Archive Folder"));
    const MenuItem own[] = {
        {"Rename", FM_RENAME, 0, 0},
        {f->shut ? "Expand" : "Collapse", FM_TOGGLE, 0, 0},
        {"Expand All Inside", FM_OPEN_ALL, !f->inside, 0},
        {"Collapse All Inside", FM_SHUT_ALL, !f->inside, 0},
        {0},
        {"New Folder Inside", FM_INSIDE, f->level + 1 >= FOLDER_DEPTH, 0},
        {"New Folder", FM_NEW, 0, 0},
        {0},
        {"Move to Folder\xE2\x80\xA6", FM_WHERE, 0, 0},
        {"Take Out of Folder", FM_OUT, !f->up, 0},
        {f->till > 0 ? "Change How Long It Is Kept\xE2\x80\xA6" : "Keep for a While\xE2\x80\xA6",
         FM_KEEP, app.prof.incognito, 0},
        {0},
        {"Remove Folder, Keep Its Tabs", FM_APART, 0, 0},
        {all, FM_DELETE, 0, 0}};
    MenuItem it[ARRAY_LEN(own) + LIVE_ITEMS + SPACE_MAX + 1];
    int n = live_folder_items(f, it);
    memcpy(it + n, own, sizeof own);
    n += (int)ARRAY_LEN(own);
    if (space_count() > 1)
        it[n++] = (MenuItem){0};
    for (int k = 0; k < space_count(); k++)
        if (k != w->space)
            it[n++] = (MenuItem){space_label(k), FM_SPACE + k, false, false};
    int r = plat_menu(w, x, y, it, n);
    if (!r || w->closing || (size_t)i >= w->folders.list.n)
        return;
    if (r == FM_KEEP)
        until_menu(w, (HitId){H_FOLDER, w->folders.list.p[i]->id}, x, y);
    else
        choose_for_folder(w, i, r);
}

/**
 * List what the menu of a tab offers about folders; the texts last until the next call. A few
 * folders are listed by name, of many it lets the user type one.
 * @param w (Win*)
 * @param t (const Tab*)
 * @param out (MenuItem*) room for FOLDER_ITEMS
 * @return (int) how many
 */
int folder_items(Win* w, const Tab* t, MenuItem* out) {
    static char text[PICK_INTO_MAX][160];
    int n = 0, into = 0, others = 0;
    if (!app.prof.set.sidebar)
        return 0;
    out[n++] = (MenuItem){0};
    out[n++] = (MenuItem){"New Folder with This Tab", PICK_NEW, false, false};
    for (size_t i = 0; i < w->folders.list.n; i++)
        others += w->folders.list.p[i]->space == t->space && w->folders.list.p[i] != t->folder;
    for (size_t i = 0; i < w->folders.list.n && others <= PICK_INTO_MAX; i++) {
        const Folder* f = w->folders.list.p[i];
        if (f->space != t->space || f == t->folder)
            continue;
        snprintf(text[into], sizeof text[into], tr("Move to \xE2\x80\x9C%s\xE2\x80\x9D"), f->name);
        out[n++] = (MenuItem){text[into++], PICK_INTO + (int)i, false, false};
    }
    if (others)
        out[n++] = (MenuItem){"Move to Folder\xE2\x80\xA6", PICK_WHERE, false, false};
    if (t->folder)
        out[n++] = (MenuItem){"Take Out of Folder", PICK_OUT, false, false};
    return n;
}

/**
 * Do what was chosen among the items of folder_items.
 * @param w (Win*)
 * @param t (Tab*)
 * @param r (int) number of the menu item
 * @return (bool) false when it is none of them
 */
bool folder_choice(Win* w, Tab* t, int r) {
    if (r < PICK_NEW)
        return false;
    t = split_head(t);
    if (r == PICK_NEW)
        folder_new(w, t);
    else if (r == PICK_OUT)
        folder_take_out(w, t);
    else if (r == PICK_WHERE)
        folder_ask(w, (HitId){H_TAB, tabs_find(w, t)});
    else if ((size_t)(r - PICK_INTO) < w->folders.list.n)
        folder_put(w, w->folders.list.p[r - PICK_INTO], t);
    return true;
}

/**
 * Return how much of the row of a tab shows while a folder around it opens or closes.
 * @param t (const Tab*)
 * @return (f32) 0 to 1
 */
f32 tab_share(const Tab* t) { return t->folder ? t->share : 1; }

/**
 * Return the level that a row is drawn at: that of its folder, or the one of the closed folder that
 * it looks out of.
 * @param r (Row)
 * @return (int)
 */
static int drawn_level(Row r) {
    int level = level_in(row_up(r));
    for (const Folder* f = r.t ? r.f : NULL; f; f = f->up)
        level = f->shut ? f->level + 1 : level;
    return level;
}

/**
 * Find out how much of each row shows. Of a large folder that opens or closes only as many rows
 * take part as there is room for: the others would be below the end of the list anyway.
 * @param w (Win*)
 * @param r (const Rows*)
 * @return (int) the level of the deepest row that shows
 */
static int share_rows(Win* w, const Rows* r) {
    int deepest = 0, part = 0, most = (int)(w->g.list.h / SIDE_STEP) + 2;
    const Folder* lifted = folder_dragged(w);
    for (size_t i = 0; i < r->n; i++) {
        Tab* t     = r->p[i].t;
        Folder* up = row_up(r->p[i]);
        f32 share  = up ? up->share * up->a : 1;
        if (share < 1 && t && !(lifted && folder_within(up, lifted)) && stays_out(w, t))
            share = 1;
        if (share < 1 && share > 0 && ++part > most)
            share = 0;
        if (t)
            t->share = share;
        else
            r->p[i].f->share = share;
        if (share > 0)
            deepest = MAX(deepest, drawn_level(r->p[i]));
    }
    return deepest;
}

/**
 * Give the pinned tabs and the folders of the space on show their rows, from 0 down.
 * @param w (Win*)
 * @param x (f32) of a row, from the edge of the sidebar
 * @param width (f32)
 * @return (f32) the height of all
 */
f32 folders_layout(Win* w, f32 x, f32 width) {
    Rows r = {0};
    f32 y  = 0;
    rows_list(w, folders_space(w), &r);
    int deepest       = share_rows(w, &r);
    w->folders.indent = MIN(INDENT, MAX(0, width - NAME_ROOM) / (f32)MAX(1, deepest));
    for (size_t i = 0; i < r.n; i++) {
        Row q     = r.p[i];
        f32 in    = w->folders.indent * (f32)drawn_level(q);
        f32 share = q.t ? q.t->share : q.f->share;
        if (q.t) {
            q.t->tx = x + in;
            q.t->tw = share > 0 ? width - in : 0;
            q.t->ty = y;
        } else {
            q.f->x = x + in;
            q.f->y = y;
        }
        y += SIDE_STEP * share;
        for (Folder* up = share > 0 ? row_up(q) : NULL; up; up = up->up)
            up->end = y;
        if (!q.t)
            q.f->end = y;
    }
    vec_free(&r);
    return y;
}

/**
 * Put the row of every folder where the last layout wants it.
 * @param w (Win*)
 * @return (void)
 */
void folders_settle(Win* w) {
    for (size_t i = 0; i < w->folders.list.n; i++) {
        w->folders.list.p[i]->vx = w->folders.list.p[i]->x;
        w->folders.list.p[i]->vy = w->folders.list.p[i]->y;
        w->folders.list.p[i]->sx = w->folders.list.p[i]->sy = 0;
    }
}

/**
 * Open and close folders a bit further, and move their rows towards their places or the pointer.
 * @param w (Win*)
 * @param dt (f32) ms
 * @return (bool) true while something moves
 */
bool folders_animate(Win* w, f32 dt) {
    bool folding = false, moving = false;
    for (size_t i = 0; i < w->folders.list.n; i++) {
        Folder* f = w->folders.list.p[i];
        f32 to    = f->shut || f == folder_dragged(w) ? 0 : 1;
        if (f->space != folders_space(w))
            f->a = to;
        if (!motion_go(&f->a, to, MOTION_FOLD, dt, .01f))
            continue;
        folding = true;
    }
    if (folding && app.prof.set.sidebar) {
        chrome_layout(w);
        chrome_settle(w);
    }
    for (size_t i = 0; i < w->folders.list.n; i++) {
        Folder* f = w->folders.list.p[i];
        Rect l    = w->g.list;
        if (f == folder_dragged(w)) {
            f->vx = f->x;
            f->vy = CLAMP(w->folders.drag_y - w->folders.grab_y, l.y - 4, l.y + l.h - SIDE_ROW);
        } else if (f->space != folders_space(w) || !(f->share > 0)) {
            f->vx = f->x;
            f->vy = f->y;
            f->sx = f->sy = 0;
        } else {
            moving |= motion_spring(&f->vx, &f->sx, f->x, dt);
            moving |= motion_spring(&f->vy, &f->sy, f->y, dt);
        }
    }
    return folding || moving;
}

/**
 * Return the row of a folder as drawn.
 * @param w (Win*)
 * @param i (int)
 * @return (Rect) empty when it is in another space or in a closed folder
 */
Rect folder_rect(Win* w, int i) {
    if ((size_t)i >= w->folders.list.n)
        return (Rect){0};
    const Folder* f = w->folders.list.p[i];
    if (f->space != folders_space(w) || !(f->share > 0))
        return (Rect){0};
    f32 x = w->g.side.x + f->vx;
    return (Rect){x, f->vy, w->g.line.x + w->g.line.w - x, SIDE_ROW};
}

/**
 * Return the place of the text while a folder or a tab is renamed.
 * @param w (Win*)
 * @return (Rect) empty when none is
 */
Rect folder_name_box(Win* w) {
    if (tab_naming(w))
        return tab_name_box(w);
    Rect r = folder_rect(w, folder_index(w, folder_renaming(w)));
    return rect_empty(r) ? r : (Rect){r.x + 34, r.y + 4, r.w - 34 - 8, SIDE_ROW - 8};
}

/**
 * Return the folder at a point of the list of tabs.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (HitId) kind H_NONE when there is none
 */
HitId folder_hit(Win* w, f32 x, f32 y) {
    if (w->focus == FOCUS_FOLDER && in(grow(folder_name_box(w), 4), x, y))
        return (HitId){H_FOLDER_NAME, 0};
    for (int i = 0; i < (int)w->folders.list.n; i++) {
        Rect r = folder_rect(w, i);
        if (w->folders.list.p[i]->share >= 1 && in(folder_add_rect(w, i), x, y))
            return (HitId){H_FOLDER_ADD, i};
        r.h = r.h > 0 ? SIDE_STEP * w->folders.list.p[i]->share : 0;
        if (in(side_reach(w, r), x, y))
            return (HitId){H_FOLDER, i};
    }
    return (HitId){H_NONE, 0};
}

/**
 * Append the name of a folder with what it holds, for tooltips and VoiceOver.
 * @param w (const Win*)
 * @param i (int)
 * @param b (Buf*)
 * @return (void)
 */
void folder_label(const Win* w, int i, Buf* b) {
    if ((size_t)i >= w->folders.list.n)
        return;
    const Folder* f = w->folders.list.p[i];
    buf_printf(b, f->shut ? tr("%s, closed folder, ") : tr("%s, open folder, "), f->name);
    buf_printf(b, trn((u64)f->n, "%d tab", "%d tabs"), f->n);
    if (f->inside) {
        buf_puts(b, S(", "));
        buf_printf(b, trn((u64)f->inside, "%d folder", "%d folders"), f->inside);
    }
    if (f->up)
        buf_printf(b, tr(", level %d"), f->level + 1);
    live_folder_label(f, b);
    until_say(f->till, b);
}

/**
 * Draw the arrow of a folder, which points down when it is open and to the right when closed.
 * @param c (Canvas*)
 * @param open (f32) 0 to 1
 * @param x (f32) center
 * @param y (f32)
 * @param col (Color)
 * @return (void)
 */
static void paint_arrow(Canvas* c, f32 open, f32 x, f32 y, Color col) {
    f32 turn = (open - 1) * 1.5707964f, co = cosf(turn), si = sinf(turn);
    canvas_save(c);
    canvas_concat(c, (Mat){co, si, -si, co, x, y});
    ui_icon(c, IC_DOWN, 0, 0, 12, col);
    canvas_restore(c);
}

/**
 * Draw what is under the text of a folder: raised, lit by the mouse, or tinted because a tab goes
 * into it or because it is chosen.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int)
 * @param r (Rect)
 * @return (void)
 */
static void paint_folder_ground(Win* w, Canvas* c, const Theme* t, int i, Rect r) {
    const Folder* f = w->folders.list.p[i];
    bool into = f == w->folders.into, dragged = f == folder_dragged(w);
    f32 px = 1 / w->dpr;
    if (dragged) {
        ui_shadow(c, r, 8, 3, 6, col_a(t->shadow, .9f));
        ui_rrect(c, r, 8, t->tab);
        ui_border(c, grow(r, t->dark ? 0 : px), 8, px, t->tab_edge);
    } else if (into) {
        ui_rrect(c, r, 8, chosen_color(t, false));
        ui_border(c, r, 8, 1.5f, col_a(t->accent, .75f));
    } else if (!w->drag.on)
        paint_warm(w, c, t, r, 8, H_FOLDER, H_FOLDER_ADD, i);
    if (!into && f->chosen && !(dragged && w->folders.into))
        pick_ground(c, t, r, false);
}

/**
 * Return what the field in a row is for.
 * @param w (const Win*)
 * @return (const char*)
 */
const char* folder_field_name(const Win* w) { return tab_naming(w) ? "Tab name" : "Folder name"; }

/**
 * Draw the field in the row of the folder or the tab that is renamed.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param now (f64)
 * @return (void)
 */
void folder_paint_name(Win* w, Canvas* c, const Theme* t, f64 now) {
    Rect box = folder_name_box(w), edge = {box.x - 5, box.y, box.w + 9, box.h};
    ui_rrect(c, edge, 6, t->field_hot);
    ui_border(c, grow(edge, 1.5f), 7.5f, 1.5f, col_a(t->accent, w->key ? .8f : .3f));
    paint_text_field(w, c, t, &w->folders.name, box, true,
                     tab_naming(w) ? "Title of the page" : "Folder name", now);
}

/**
 * Draw the end of the row of a folder: how many tabs are out of sight, or while the mouse is on it
 * its arrow and the button for a folder inside.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int)
 * @param r (Rect)
 * @return (f32) where the name has to end
 */
static f32 paint_folder_end(Win* w, Canvas* c, const Theme* t, int i, Rect r) {
    const Folder* f  = w->folders.list.p[i];
    const bool still = !w->drag.on && f != folder_dragged(w), into = f == w->folders.into;
    const bool over = hot(w, H_FOLDER, i) || hot(w, H_FOLDER_ADD, i);
    const Rect add  = over && still ? folder_add_rect(w, i) : (Rect){0};
    f32 end         = r.x + r.w - 10;
    char n[24];
    bool full = f->n + f->inside > 0, open = full && over;
    snprintf(n, sizeof n, "%d", f->n);
    const char* note = live_row_note(f, n);
    if (!note)
        note = !full ? "Empty" : f->shut && f->n ? n : "";
    Color ink = into ? chosen_text(t, false) : f == folder_dragged(w) ? t->rest : t->faint;
    if (open && !w->drag.on) {
        paint_arrow(c, f->a, end - 6, r.y + r.h / 2, t->dim);
        end -= 18;
    } else if (*note && (full || rect_empty(add)))
        end -= ui_text(c, (Rect){end - 90, r.y, 90, r.h}, str_c(note), T_SMALL, ink, TX_RIGHT) + 10;
    if (!rect_empty(add)) {
        paint_hot(w, c, t, add, 6, H_FOLDER_ADD, i);
        ui_icon(c, IC_PLUS, add.x + 11, r.y + r.h / 2, 12, t->dim);
        end = add.x - 4;
    } else if (!open)
        end -= until_paint(c, (Rect){end - 50, r.y, 50, r.h}, f->till, ink);
    return end;
}

/**
 * Draw the row of a folder: icon, name, and an arrow or how many tabs are out of sight.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int)
 * @param now (f64)
 * @return (void)
 */
static void paint_folder(Win* w, Canvas* c, const Theme* t, int i, f64 now) {
    Folder* f = w->folders.list.p[i];
    Rect r    = folder_rect(w, i);
    r.y       = snap(r.y, w->dpr);
    bool into = f == w->folders.into, chip = false;
    if (f == folder_dragged(w)) {
        chip = w->folders.into;
        if (chip)
            r = (Rect){r.x + r.w - 36, r.y + 1, 34, r.h - 2};
    }
    paint_folder_ground(w, c, t, i, r);
    ui_icon(c, live_of(f) ? IC_FEED : IC_FOLDER, r.x + 17, r.y + r.h / 2, 16,
            into ? chosen_text(t, false) : t->dim);
    if (chip)
        return;
    if (f == folder_renaming(w)) {
        folder_paint_name(w, c, t, now);
        return;
    }
    f32 x = r.x + 34, end = paint_folder_end(w, c, t, i, r);
    ui_text(c, (Rect){x, r.y, end - x, r.h}, str_c(f->name), T_TAB_ON,
            into ? chosen_text(t, false) : t->rest, TX_FADE);
}

/**
 * Draw the lines that lead from open folders down to the last row in them.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
static void paint_guides(Win* w, Canvas* c, const Theme* t) {
    Rect l  = w->g.list;
    Paint p = paint_color(col_a(t->text, app.more_contrast ? .4f : .1f));
    for (int i = 0; i < (int)w->folders.list.n; i++) {
        const Folder* f = w->folders.list.p[i];
        Rect r          = folder_rect(w, i);
        f32 top = MAX(l.y, r.y + r.h - 3), end = MIN(l.y + l.h, f->end - 6 + f->vy - f->y);
        if (rect_empty(r) || !(f->a > 0) || end <= top || f == folder_dragged(w))
            continue;
        f32 x = snap(r.x + MIN(17, w->folders.indent + 4), w->dpr);
        canvas_fill_rect(c, (Rect){x, top, 1 / w->dpr, end - top}, &p);
    }
}

/**
 * Draw where the dragged tab or folder will be when it is let go of: a frame around its place, and
 * a line down from the folder that this is in.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
static void paint_landing(Win* w, Canvas* c, const Theme* t) {
    const Folder* f = folder_dragged(w);
    const Tab* tab  = w->drag.on && w->drag.moved ? w->drag.tab : NULL;
    if ((!f && !(tab && tab->pinned && tab->tw > 0)) || w->folders.into || w->folders.armed ||
        !folders_here(w))
        return;
    f32 x = w->g.side.x + (f ? f->x : tab->tx), y = f ? f->y : tab->ty;
    const Folder* in = f ? f->up : tab->folder;
    Rect r           = {x, snap(y, w->dpr), w->g.line.x + w->g.line.w - x, SIDE_ROW};
    ui_border(c, r, 8, 1, col_a(t->accent, .5f));
    if (!in || !(in->a > 0))
        return;
    Paint p  = paint_color(col_a(t->accent, .75f));
    f32 line = snap(w->g.side.x + in->vx + MIN(17, w->folders.indent + 4), w->dpr);
    f32 top  = in->vy + SIDE_ROW - 3;
    canvas_fill_rect(c, (Rect){line, top, 1.5f, MAX(0, in->end - 6 + in->vy - in->y - top)}, &p);
}

/**
 * Draw the folders of the space on show, but for the dragged one; or that one alone.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param lifted (bool)
 * @param now (f64)
 * @return (void)
 */
void folders_paint(Win* w, Canvas* c, const Theme* t, bool lifted, f64 now) {
    Rect l = w->g.list;
    if (!lifted) {
        paint_guides(w, c, t);
        paint_landing(w, c, t);
    }
    for (int i = 0; i < (int)w->folders.list.n; i++) {
        const Folder* f = w->folders.list.p[i];
        Rect r          = folder_rect(w, i);
        if (rect_empty(r) || r.y > l.y + l.h + 4 || r.y + r.h < l.y - 4 ||
            (f == folder_dragged(w)) != lifted)
            continue;
        if (f->share < 1) {
            canvas_save(c);
            canvas_clip_rect(c, (Rect){r.x - 3, r.y - 3, r.w + 6, SIDE_STEP * f->share + 3});
            canvas_set_alpha(c, f->share);
        }
        paint_folder(w, c, t, i, now);
        if (f->share < 1)
            canvas_restore(c);
    }
}
