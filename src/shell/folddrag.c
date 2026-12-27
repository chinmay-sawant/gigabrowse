#include "foldtree.h"
#include "kit.h"
#include "window_priv.h"
#include <limits.h>

#define STICKY .3f
#define INTO_EDGE .2f
#define SPRING_MS 700
#define SIDEWAYS 10

/**
 * Tell whether a row takes room in the sidebar once nothing moves any more.
 * @param r (Row)
 * @return (bool)
 */
static bool row_shown(Row r) { return r.t ? !tab_folded(r.t) : !folder_hidden(r.f->up); }

/**
 * List the rows of the pinned tabs and folders of the space on show, but for what a closed folder
 * hides.
 * @param w (Win*)
 * @param out (HitIds*)
 * @return (void)
 */
void folders_rows(Win* w, HitIds* out) {
    Rows r = {0};
    rows_list(w, folders_space(w), &r);
    for (size_t i = 0; i < w->tabs.n; i++)
        w->tabs.p[i]->row = (int)i;
    for (size_t i = 0; i < w->folders.list.n; i++)
        w->folders.list.p[i]->order = (int)i;
    for (size_t i = 0; i < r.n; i++)
        if (row_shown(r.p[i]))
            vec_push(out,
                     r.p[i].t ? (HitId){H_TAB, r.p[i].t->row} : (HitId){H_FOLDER, r.p[i].f->order});
    vec_free(&r);
}

typedef struct Spot {
    size_t to;
    Folder* in;
} Spot;

/**
 * Tell whether a row can go into an open folder that it stands beside.
 * @param r (const Rows*)
 * @param own (size_t)
 * @param head (size_t)
 * @return (bool)
 */
static bool lets_in(const Rows* r, size_t own, size_t head) {
    Row to = r->p[head];
    return !to.t && !to.f->shut &&
           (r->p[own].t || level_in(to.f) + folder_height(r, own) < FOLDER_DEPTH);
}

/**
 * Find the place one step up or down for a row: past a tab or a closed folder, into an open folder
 * or out of the one it is in.
 * @param r (const Rows*)
 * @param own (size_t)
 * @param by (int) 1 or -1
 * @param out (Spot*)
 * @return (bool) false when there is none
 */
static bool step_place(const Rows* r, size_t own, int by, Spot* out) {
    Folder *up = row_up(r->p[own]), *shut = folder_hidden(up) ? folder_outside(up) : NULL;
    size_t end = rows_end(r, own), k = own;
    if (shut) {
        size_t head = rows_find(r, shut, NULL);
        *out        = (Spot){by > 0 ? rows_end(r, head) : head, shut->up};
        return true;
    }
    if (by > 0 && end < r->n && row_up(r->p[end]) == up)
        *out = lets_in(r, own, end) ? (Spot){end + 1, r->p[end].f} : (Spot){rows_end(r, end), up};
    else if (by > 0 || !own || (up && r->p[own - 1].f == up && !r->p[own - 1].t)) {
        if (!up)
            return false;
        *out = (Spot){by > 0 ? end : own - 1, up->up};
    } else {
        while (row_up(r->p[--k]) != up)
            ;
        *out = lets_in(r, own, k) ? (Spot){own, r->p[k].f} : (Spot){k, up};
    }
    return true;
}

/**
 * Move a pinned tab or a folder with all that is in it one step up or down, as by keyboard.
 * @param w (Win*)
 * @param h (HitId) H_TAB or H_FOLDER, in the space on show
 * @param by (int) 1 or -1
 * @param go (bool) false: only tell whether it can
 * @return (bool)
 */
bool folders_step(Win* w, HitId h, int by, bool go) {
    Tab* t    = h.kind == H_TAB ? split_head(w->tabs.p[h.i]) : NULL;
    Row own   = {t ? t->folder : w->folders.list.p[h.i], t};
    int space = own.t ? own.t->space : own.f->space;
    Rows r    = {0};
    Spot s;
    rows_list(w, space, &r);
    size_t from = rows_find(&r, own.f, own.t);
    bool can    = step_place(&r, from, by, &s);
    if (can && go) {
        rows_move(&r, from, s.to, s.in);
        rows_apply(w, space, &r);
    }
    vec_free(&r);
    return can;
}

/**
 * Note where a tab or a folder is pressed that may be dragged.
 * @param w (Win*)
 * @param in (const Folder*) that it is in, or NULL
 * @param x (f32)
 * @return (void)
 */
void folder_grab(Win* w, const Folder* in, f32 x) {
    w->folders.start_x = w->folders.drag_x = x;
    w->folders.base                        = level_in(in);
}

/**
 * Tell whether what is dragged is over the row of a folder that it can be dropped on, one that is
 * closed or empty, and mark that folder when it is near enough to the middle.
 * @param w (Win*)
 * @param own (Row) what is dragged
 * @param mid (f32) middle of its row
 * @param was (const Folder*) the marked one so far, or NULL
 * @return (bool) false when it should get another place
 */
static bool over_head(Win* w, Row own, f32 mid, const Folder* was) {
    for (size_t i = 0; i < w->folders.list.n; i++) {
        Folder* f = w->folders.list.p[i];
        f32 share = (mid - f->y) / SIDE_STEP;
        if (share < 0 || share >= 1 || f->space != folders_space(w) || folder_hidden(f->up) ||
            !(f->shut || !(f->n + f->inside) || f == was) || row_up(own) == f ||
            (!own.t && !folder_fits(w, own.f, f)))
            continue;
        if (share >= INTO_EDGE && share <= 1 - INTO_EDGE) {
            w->folders.into = f;
            if (f != was)
                w->folders.open_at = now_ms() + SPRING_MS;
            return true;
        }
        return ((own.t ? own.t->ty : own.f->y) < f->y) == (share < .5f);
    }
    return false;
}

/**
 * Open a closed folder that something has been held over for long enough.
 * @param w (Win*)
 * @param now (f64)
 * @return (f64) when to look again
 */
f64 folder_spring(Win* w, f64 now) {
    Folder* f = w->folders.into;
    if (!f || !f->shut)
        return folder_pair_wait(w, now);
    if (now < w->folders.open_at)
        return w->folders.open_at;
    f->shut = false;
    session_touch();
    win_dirty(w, DIRTY(L_CHROME));
    return INFINITY;
}

/**
 * Choose the folder for a row that comes after the last one of some folders: it may be in any of
 * them or in none. Near the upper row it is in the innermost, further down in the outermost, and in
 * between it stays what it is; moved to the side it goes in or out by a level for each step.
 * @param w (const Win*)
 * @param inner (Folder*) or NULL
 * @param outer (const Folder*) around inner, or the same one
 * @param cur (Folder*) that the row is in now
 * @param at (f32) how far below the upper row it is, 0 to 1
 * @param most (int) the level it can have
 * @return (Folder*)
 */
static Folder* choose_level(const Win* w, Folder* inner, const Folder* outer, Folder* cur, f32 at,
                            int most) {
    int lo = level_in(outer), hi = level_in(inner), want = hi;
    f32 aside  = w->folders.drag_x - w->folders.start_x;
    f32 beyond = MAX(0, fabsf(aside) - SIDEWAYS);
    int by     = (int)(beyond / MAX(1, w->folders.indent)) * (aside < 0 ? -1 : 1);
    bool stays = folder_within(inner, cur) && folder_within(cur, outer);
    if (by)
        want = w->folders.base + by;
    else if (at >= STICKY)
        want = at < 1 - STICKY && stays ? level_in(cur) : lo;
    want = MAX(lo, MIN(want, MIN(hi, most)));
    while (level_in(inner) > want)
        inner = inner->up;
    return inner;
}

/**
 * Find the place among the rows where the pointer is.
 * @param w (Win*)
 * @param r (const Rows*) without what is dragged
 * @param cur (Folder*) that this is in now, or NULL
 * @param mid (f32) middle of its row
 * @param most (int) the level it can have
 * @param out (Spot*)
 * @return (bool) false when it stays where it is
 */
static bool find_spot(Win* w, const Rows* r, Folder* cur, f32 mid, int most, Spot* out) {
    f32 at    = MAX(0, (mid - w->g.pins_y) / SIDE_STEP);
    Row prev  = {0};
    size_t to = 0;
    for (; to < r->n; to++) {
        if (!row_shown(r->p[to]))
            continue;
        if (at < 1)
            break;
        at -= 1;
        prev = r->p[to];
    }
    Folder *inner = prev.f, *shut = folder_hidden(inner) ? folder_outside(inner) : NULL;
    if (shut) {
        if (at < 1 - STICKY && folder_within(cur, shut) && cur)
            return false;
        to    = rows_end(r, rows_find(r, shut, NULL));
        inner = shut->up;
    }
    Folder* outer = to < r->n ? row_up(r->p[to]) : NULL;
    if (level_in(outer) > most)
        return false;
    *out = (Spot){to, choose_level(w, inner, outer, cur, at, most)};
    return true;
}

/**
 * Put what is dragged among the pinned tabs and folders where the pointer is.
 * @param w (Win*)
 * @param own (Row) with all that is in it
 * @param mid (f32) middle of its row
 * @return (void)
 */
static void drag_row(Win* w, Row own, f32 mid) {
    Folder *into = w->folders.into, *cur = row_up(own);
    w->folders.into = NULL;
    if (over_head(w, own, mid, into))
        return;
    if (cur && mid >= cur->y + SIDE_STEP * INTO_EDGE && mid < cur->y + SIDE_STEP)
        mid = cur->y + SIDE_STEP + 1;
    if (own.t && !own.t->pinned) {
        tabs_place(w, own.t, true, INT_MAX);
        own.f = cur = NULL;
    }
    Rows r = {0}, rest = {0};
    rows_list(w, w->space, &r);
    size_t from = rows_find(&r, own.f, own.t), end = rows_end(&r, from);
    int most = own.t ? FOLDER_DEPTH : FOLDER_DEPTH - 1 - folder_height(&r, from);
    for (size_t i = 0; i < r.n; i++)
        if (i < from || i >= end)
            vec_push(&rest, r.p[i]);
    Spot s;
    if (find_spot(w, &rest, cur, mid, most, &s) && (s.to != from || s.in != cur)) {
        rows_move(&r, from, s.to > from ? s.to + end - from : s.to, s.in);
        rows_apply(w, w->space, &r);
    }
    vec_free(&r);
    vec_free(&rest);
}

/**
 * Put a dragged tab among the pinned tabs and folders where the pointer is.
 * @param w (Win*)
 * @param t (Tab*)
 * @param mid (f32) middle of the dragged row
 * @return (void)
 */
void folders_drag_tab(Win* w, Tab* t, f32 mid) {
    w->folders.drag_x = w->drag.x;
    if (tab_shown(w, t))
        drag_row(w, (Row){t->folder, t}, mid);
    else
        w->folders.into = NULL;
}

/**
 * Get ready to drag a pressed folder.
 * @param w (Win*)
 * @param i (int)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void folder_press(Win* w, int i, f32 x, f32 y) {
    Folder* f          = w->folders.list.p[i];
    w->folders.lifted  = f;
    w->folders.moved   = false;
    w->folders.start_y = w->folders.drag_y = y;
    w->folders.grab_y                      = y - f->vy;
    folder_grab(w, f->up, x);
}

/**
 * Return the folder that is being dragged, or NULL.
 * @param w (const Win*)
 * @return (Folder*)
 */
Folder* folder_dragged(const Win* w) { return w->folders.moved ? w->folders.lifted : NULL; }

/**
 * Move the pressed folder with all that is in it to where the pointer is.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void folder_drag(Win* w, f32 x, f32 y) {
    Folder* f         = w->folders.lifted;
    w->folders.drag_x = x;
    w->folders.drag_y = y;
    w->folders.moved |= fabsf(y - w->folders.start_y) > 4;
    if (!w->folders.moved || f->space != folders_space(w))
        return;
    drag_row(w, (Row){f, NULL}, y - w->folders.grab_y + SIDE_ROW / 2);
    w->hover = w->press = (HitId){H_FOLDER, folder_index(w, f)};
    win_dirty(w, DIRTY(L_CHROME));
}

/**
 * Let go of a pressed folder, and put it into the one it is over.
 * @param w (Win*)
 * @return (bool) whether it was dragged
 */
bool folder_drop(Win* w) {
    Folder *f = folder_dragged(w), *into = w->folders.into;
    w->folders.lifted = NULL;
    w->folders.moved  = false;
    if (f) {
        w->folders.into = NULL;
        if (into)
            folder_nest(w, f, into);
    }
    return f != NULL;
}
