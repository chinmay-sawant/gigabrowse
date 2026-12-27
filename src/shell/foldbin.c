#include "shelf.h"
#include "foldtree.h"
#include "window_priv.h"
#include <stdio.h>
#include <stdlib.h>

/**
 * Free what is remembered of a deleted folder.
 * @param c (ClosedFolder*) or NULL
 * @return (void)
 */
void folder_forget(ClosedFolder* c) {
    if (!c)
        return;
    session_free(&c->s);
    free(c);
}

/**
 * Tell whether a live folder is among what was deleted.
 * @param c (const ClosedFolder*)
 * @param live (int) its id
 * @return (bool)
 */
bool folder_had(const ClosedFolder* c, int live) {
    for (size_t i = 0; i < c->s.p[0].folders.n; i++)
        if (c->s.p[0].folders.p[i].live == live)
            return true;
    return false;
}

/**
 * Return the index of the folder with an id.
 * @param w (const Win*)
 * @param id (int)
 * @return (int) -1 when it is gone
 */
static int by_id(const Win* w, int id) {
    int i = (int)w->folders.list.n - 1;
    while (i >= 0 && w->folders.list.p[i]->id != id)
        i--;
    return i;
}

/**
 * Ask the pages in a folder with unsaved work whether they may be closed.
 * @param w (Win*)
 * @param id (int) of the folder
 * @return (bool) false when one may not, or the window or the folder went in the meantime
 */
static bool may_leave(Win* w, int id) {
    for (size_t i = 0; i < w->tabs.n; i++) {
        Tab* t     = w->tabs.p[i];
        Folder* in = split_head(t)->folder;
        int f      = t->page && in ? by_id(w, id) : -1;
        if (f >= 0 && folder_within(in, w->folders.list.p[f]) && !tab_may_leave(t))
            return false;
    }
    return !w->closing && by_id(w, id) >= 0;
}

/**
 * Write down a folder with what is in it, so that it can be brought back.
 * @param w (Win*)
 * @param f (const Folder*)
 * @param r (const Rows*) of its space
 * @param from (size_t) its own row
 * @param end (size_t) after the last row in it
 * @return (void)
 */
static void keep(Win* w, const Folder* f, const Rows* r, size_t from, size_t end) {
    ClosedFolder* c = xcalloc(1, sizeof *c);
    SessWin sw      = {0};
    folder_records(w, f, &sw);
    for (size_t i = 0; i < w->tabs.n; i++)
        w->tabs.p[i]->row = -1;
    for (size_t i = from; i < end; i++)
        for (int k = 0; r->p[i].t && k < split_count(r->p[i].t); k++) {
            Tab* t = split_tab(r->p[i].t, k);
            t->row = (int)sw.tabs.n;
            vec_push(&sw.tabs, tab_record(t));
        }
    split_save(w, &sw);
    vec_push(&c->s, sw);
    c->up  = f->up ? f->up->id : 0;
    c->row = from;
    closed_push((ClosedTab){.url    = str_dupz(S("")),
                            .title  = str_dupz(str_c(f->name)),
                            .space  = f->space,
                            .at     = -1,
                            .path   = folder_lines(f->up),
                            .folder = c});
}

/**
 * Take the rows of a folder out of the window and close its tabs.
 * @param w (Win*)
 * @param r (Rows*) of its space; those of the folder are taken out
 * @param from (size_t)
 * @param end (size_t)
 * @return (void)
 */
static void remove_rows(Win* w, Rows* r, size_t from, size_t end) {
    Tab* active = win_behind(w);
    int space   = r->p[from].f->space;
    Rows gone   = {0};
    for (size_t i = from; i < end; i++) {
        Tab* t = r->p[i].t;
        for (int k = 0; t && k < split_count(t); k++) {
            vec_push(&gone, (Row){NULL, split_tab(t, k)});
            split_tab(t, k)->leaving = true;
        }
        if (!t)
            vec_push(&gone, r->p[i]);
    }
    memmove(r->p + from, r->p + end, (r->n - end) * sizeof *r->p);
    r->n -= end - from;
    size_t n = 0;
    for (size_t i = 0; i < w->tabs.n; i++)
        if (!w->tabs.p[i]->leaving)
            w->tabs.p[n++] = w->tabs.p[i];
    w->tabs.n = n;
    w->active = tabs_find(w, active);
    for (size_t i = 0; i < gone.n; i++)
        if (gone.p[i].t) {
            gone.p[i].t->folder  = NULL;
            gone.p[i].t->leaving = false;
            tab_bury(gone.p[i].t);
        }
    for (size_t i = 0; i < gone.n; i++)
        if (!gone.p[i].t)
            folder_free(w, gone.p[i].f);
    vec_free(&gone);
    rows_apply(w, space, r);
}

/**
 * Show another tab when the active one is in a folder that goes.
 * @param w (Win*)
 * @param f (const Folder*)
 * @return (void)
 */
static void step_aside(Win* w, const Folder* f) {
    if (!win_base(w)->folder || !folder_within(win_base(w)->folder, f))
        return;
    VEC(Tab*) in = {0};
    for (size_t i = 0; i < w->tabs.n; i++) {
        Tab* t = w->tabs.p[i];
        if (split_head(t)->folder && folder_within(split_head(t)->folder, f)) {
            t->leaving = true;
            vec_push(&in, t);
        }
    }
    win_step_off(w, true);
    for (size_t i = 0; i < in.n; i++)
        in.p[i]->leaving = false;
    vec_free(&in);
}

/**
 * Put a folder with all that is in it into the archive; nothing is asked or said.
 * @param w (Win*) none of its active tabs is in the folder
 * @param i (int)
 * @return (void)
 */
void folder_bin(Win* w, int i) {
    const Folder* f = w->folders.list.p[i];
    Rows r          = {0};
    rows_list(w, f->space, &r);
    size_t from = rows_find(&r, f, NULL), end = rows_end(&r, from);
    keep(w, f, &r, from, end);
    remove_rows(w, &r, from, end);
    vec_free(&r);
}

/**
 * Delete a folder with all that is in it, and offer to bring it back unless it is private.
 * @param w (Win*)
 * @param i (int)
 * @return (void)
 */
void folder_delete(Win* w, int i) {
    if ((size_t)i >= w->folders.list.n || app.in_page)
        return;
    int id = w->folders.list.p[i]->id;
    if (!may_leave(w, id))
        return;
    w->drag.on = false;
    step_aside(w, w->folders.list.p[by_id(w, id)]);
    i = w->closing ? -1 : by_id(w, id);
    if (i < 0)
        return;
    Buf b  = {0};
    Rows r = {0};
    rows_list(w, w->folders.list.p[i]->space, &r);
    vec_free(&r);
    const Folder* f = w->folders.list.p[i];
    buf_puts(&b, str_c(f->name));
    if (f->n) {
        buf_puts(&b, tr_text(S(" and ")));
        buf_printf(&b, trn((u64)f->n, "%d tab", "%d tabs"), f->n);
    }
    buf_putc(&b, ' ');
    buf_puts(&b, app.prof.incognito ? tr_text(S("deleted"))
                 : f->n             ? tr_text(S("are in the archive"))
                                    : tr_text(S("is in the archive")));
    buf_putc(&b, 0);
    folder_bin(w, i);
    win_toast(w, b.p, !app.prof.incognito);
    buf_free(&b);
}

/**
 * Move the row of a folder that came back to where it was, or to the end of the first folder that
 * ends after that.
 * @param w (Win*)
 * @param f (Folder*)
 * @param row (size_t)
 * @return (void)
 */
static void put_back(Win* w, Folder* f, size_t row) {
    Rows r = {0};
    rows_list(w, f->space, &r);
    size_t own = rows_find(&r, f, NULL), size = rows_end(&r, own) - own, to = 0, end = r.n;
    if (f->up) {
        to  = rows_find(&r, f->up, NULL);
        end = rows_end(&r, to);
        to++;
    }
    while (to < end && (to < row || to == own))
        to = rows_end(&r, to);
    if (to != own && to != own + size)
        rows_move(&r, own, to, f->up);
    rows_apply(w, f->space, &r);
    vec_free(&r);
}

/**
 * Make a folder that was deleted again, with all that was in it, where it was.
 * @param w (Win*)
 * @param c (const ClosedTab*) with a folder; its space exists
 * @param show (bool) go there
 * @return (void)
 */
void folder_back(Win* w, const ClosedTab* c, bool show) {
    SessWin* sw    = &c->folder->s.p[0];
    int in         = by_id(w, c->folder->up);
    Folder* up     = in >= 0 && w->folders.list.p[in]->space == c->space ? w->folders.list.p[in]
                     : c->folder->up                                     ? NULL
                                     : folder_at(w, c->space, c->path);
    size_t old     = w->folders.list.n;
    int pins       = 0;
    VEC(Tab*) made = {0};
    for (size_t i = 0; i < w->tabs.n; i++)
        pins += is_pin(w->tabs.p[i], c->space);
    for (size_t i = 0, by = (size_t)sw->folders.p[0].at; i < sw->folders.n; i++)
        sw->folders.p[i].at += pins - (int)by;
    for (size_t i = 0; i < sw->tabs.n; i++) {
        Tab* t   = tab_from(w, &sw->tabs.p[i]);
        t->space = c->space;
        vec_push(&made, t);
    }
    tabs_take(w, made.p, made.n);
    split_restore(w, sw, made.p);
    folder_rebuild(w, sw, up, c->space, made.p);
    if (w->folders.list.n > old) {
        Folder* f = w->folders.list.p[old];
        if (f->till > 0)
            f->till = MAX(f->till, day_end(wall_ms(), 1));
        put_back(w, f, c->folder->row);
        if (show || w->space == c->space)
            folder_show(w, f);
    }
    for (size_t i = 0; i < made.n; i++) {
        made.p[i]->vx   = made.p[i]->tx;
        made.p[i]->vy   = made.p[i]->ty;
        made.p[i]->vw   = made.p[i]->tw;
        made.p[i]->veil = app.prof.set.sidebar;
    }
    vec_free(&made);
    session_touch();
    win_dirty(w, DIRTY_UI);
}
