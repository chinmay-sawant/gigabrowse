#include "foldtree.h"
#include "live.h"
#include "window_priv.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#define NAME_MAX_BYTES 80

typedef struct Slot {
    Row row;
    int next;
} Slot;

typedef VEC(Slot) Slots;

/**
 * Tell whether a tab has a row among the pinned tabs of a space: one stands for a view of several.
 * @param t (const Tab*)
 * @param space (int)
 * @return (bool)
 */
bool is_pin(const Tab* t, int space) { return t->pinned && t->space == space && split_leads(t); }

/**
 * Tell whether a folder is another one or somewhere inside it.
 * @param f (const Folder*)
 * @param in (const Folder*) NULL for the top, which everything is in
 * @return (bool)
 */
bool folder_within(const Folder* f, const Folder* in) {
    while (f && f != in)
        f = f->up;
    return f == in;
}

/**
 * Tell whether a folder or one around it is closed.
 * @param f (const Folder*) or NULL
 * @return (bool)
 */
bool folder_hidden(const Folder* f) {
    while (f && !f->shut)
        f = f->up;
    return f != NULL;
}

/**
 * Return the outermost closed folder around what is in a folder, or that folder when all are open:
 * the one whose row shows.
 * @param f (Folder*)
 * @return (Folder*)
 */
Folder* folder_outside(Folder* f) {
    Folder* out = f;
    for (; f; f = f->up)
        out = f->shut ? f : out;
    return out;
}

/**
 * Order folders for qsort by their places, those at the same one as they were.
 * @param a (const void*) Folder**
 * @param b (const void*)
 * @return (int)
 */
static int by_place(const void* a, const void* b) {
    const Folder *x = *(Folder* const*)a, *y = *(Folder* const*)b;
    return x->at != y->at ? (x->at > y->at) - (x->at < y->at) : x->order - y->order;
}

/**
 * Append a row to what is in its folder.
 * @param v (Slots*)
 * @param top (Folder*) stands for the space
 * @param r (Row)
 * @return (void)
 */
static void link_row(Slots* v, Folder* top, Row r) {
    Folder* up = row_up(r) ? row_up(r) : top;
    vec_push(v, (Slot){r, 0});
    if (up->last)
        v->p[up->last - 1].next = (int)v->n;
    else
        up->first = (int)v->n;
    up->last = (int)v->n;
}

/**
 * Append the rows of a folder in their order, and count what is in it.
 * @param v (const Slots*)
 * @param i (int) the first of them
 * @param pins (int*) tabs before it
 * @param out (Rows*)
 * @return (void)
 */
static void emit(const Slots* v, int i, int* pins, Rows* out) {
    for (; i; i = v->p[i - 1].next) {
        Row r      = v->p[i - 1].row;
        Folder* up = row_up(r);
        vec_push(out, r);
        if (r.t) {
            ++*pins;
            if (up)
                up->n++;
            continue;
        }
        r.f->at    = *pins;
        r.f->level = level_in(up);
        emit(v, r.f->first, pins, out);
        if (up) {
            up->n += r.f->n;
            up->inside += r.f->inside + 1;
        }
    }
}

/**
 * Append the rows of a space from top to bottom, those in closed folders included. A folder stands
 * where the first tab in it is, an empty one where it was put.
 * @param w (Win*)
 * @param space (int)
 * @param out (Rows*)
 * @return (void)
 */
void rows_list(Win* w, int space, Rows* out) {
    VEC(Tab*) pins     = {0};
    VEC(Folder*) heads = {0};
    Slots v            = {0};
    Folder top         = {0};
    bool sorted        = true;
    for (size_t i = 0; i < w->folders.list.n; i++) {
        Folder* f = w->folders.list.p[i];
        if (f->space != space)
            continue;
        f->n = f->inside = f->first = f->last = 0;
        f->listed                             = false;
        f->order                              = (int)i;
        vec_push(&heads, f);
    }
    for (size_t i = 0; i < w->tabs.n; i++) {
        Tab* t = w->tabs.p[i];
        if (!is_pin(t, space))
            continue;
        for (Folder* f = t->folder; f && !f->listed; f = f->up) {
            f->listed = true;
            f->at     = (int)pins.n;
        }
        vec_push(&pins, t);
    }
    for (size_t i = 1; i < heads.n; i++)
        sorted &= heads.p[i - 1]->at <= heads.p[i]->at;
    if (!sorted)
        qsort(heads.p, heads.n, sizeof *heads.p, by_place);
    vec_reserve(&v, pins.n + heads.n + 1);
    vec_reserve(out, out->n + pins.n + heads.n + 1);
    for (size_t k = 0, h = 0; k <= pins.n; k++) {
        for (; h < heads.n && (k == pins.n || heads.p[h]->at <= (int)k); h++)
            link_row(&v, &top, (Row){heads.p[h], NULL});
        if (k < pins.n)
            link_row(&v, &top, (Row){pins.p[k]->folder, pins.p[k]});
    }
    int n = 0;
    emit(&v, top.first, &n, out);
    vec_free(&pins);
    vec_free(&heads);
    vec_free(&v);
}

/**
 * Put the pinned tabs and the folders of a space in the order of rows, which have to be all of
 * them.
 * @param w (Win*)
 * @param space (int)
 * @param rows (const Rows*)
 * @return (void)
 */
void rows_apply(Win* w, int space, const Rows* rows) {
    Tab* active = win_behind(w);
    size_t tab = 0, head = 0;
    int pins = 0;
    for (size_t i = 0; i < rows->n; i++) {
        Row r = rows->p[i];
        if (r.t) {
            while (!is_pin(w->tabs.p[tab], space))
                tab++;
            w->tabs.p[tab++] = r.t;
            r.t->folder      = r.f;
            pins++;
        } else {
            while (w->folders.list.p[head]->space != space)
                head++;
            w->folders.list.p[head++] = r.f;
            r.f->at                   = pins;
            r.f->level                = level_in(r.f->up);
        }
    }
    split_gather(w);
    if (active)
        w->active = tabs_find(w, active);

    session_touch();
    win_dirty(w, DIRTY_UI);
}

/**
 * Return the index of the row of a tab, or of the head of a folder when t is NULL.
 * @param rows (const Rows*)
 * @param f (const Folder*)
 * @param t (const Tab*)
 * @return (size_t) rows->n when it is not there
 */
size_t rows_find(const Rows* rows, const Folder* f, const Tab* t) {
    size_t i = 0;
    while (i < rows->n && (t ? rows->p[i].t != t : rows->p[i].t || rows->p[i].f != f))
        i++;
    return i;
}

/**
 * Return the index after a row and all that is in it.
 * @param rows (const Rows*) as rows_list gave them
 * @param i (size_t)
 * @return (size_t)
 */
size_t rows_end(const Rows* rows, size_t i) {
    if (i >= rows->n || rows->p[i].t)
        return MIN(i + 1, rows->n);
    const Folder* f = rows->p[i].f;
    for (i++; i < rows->n && level_in(row_up(rows->p[i])) > f->level; i++)
        ;
    return i;
}

/**
 * Return how many levels of folders are inside the folder of a row.
 * @param rows (const Rows*) as rows_list gave them
 * @param i (size_t)
 * @return (int) 0 for a tab too
 */
int folder_height(const Rows* rows, size_t i) {
    int most = 0;
    if (i >= rows->n || rows->p[i].t)
        return 0;
    for (size_t k = i + 1, end = rows_end(rows, i); k < end; k++)
        if (!rows->p[k].t)
            most = MAX(most, rows->p[k].f->level - rows->p[i].f->level);
    return most;
}

/**
 * Move a row with all that is in it to another place and folder.
 * @param rows (Rows*) as rows_list gave them; their levels are out of date afterwards
 * @param from (size_t)
 * @param to (size_t) in front of what is there now; not inside of what is moved
 * @param in (Folder*) that this place is in, or NULL
 * @return (void)
 */
void rows_move(Rows* rows, size_t from, size_t to, Folder* in) {
    size_t n = rows_end(rows, from) - from;
    Row* own = xmalloc(n * sizeof *own);
    memcpy(own, rows->p + from, n * sizeof *own);
    if (own[0].t)
        own[0].f = in;
    else
        own[0].f->up = in;
    if (to > from) {
        memmove(rows->p + from, rows->p + from + n, (to - from - n) * sizeof *own);
        to -= n;
    } else
        memmove(rows->p + to + n, rows->p + to, (from - to) * sizeof *own);
    memcpy(rows->p + to, own, n * sizeof *own);
    free(own);
}

/**
 * Return a name without spaces around it, cut to what a row can use, at the end of a character.
 * @param s (Str)
 * @return (Str)
 */
Str folder_fit_name(Str s) { return str_cut(str_trim(s), NAME_MAX_BYTES); }

/**
 * Return the index of a folder in the list of its window.
 * @param w (const Win*)
 * @param f (const Folder*)
 * @return (int) -1 when it is not there
 */
int folder_index(const Win* w, const Folder* f) {
    int i = (int)w->folders.list.n - 1;
    while (i >= 0 && w->folders.list.p[i] != f)
        i--;
    return i;
}

/**
 * Append the names of a folder and of those around it, the outermost first.
 * @param f (const Folder*)
 * @param out (Buf*)
 * @return (void)
 */
void folder_path(const Folder* f, Buf* out) {
    if (f->up) {
        folder_path(f->up, out);
        buf_puts(out, S(" \xE2\x80\xBA "));
    }
    buf_puts(out, str_c(f->name));
}

/**
 * Return a number that no folder had in this run.
 * @return (int)
 */
int folder_new_id(void) {
    static int ids;
    return ++ids;
}

/**
 * Add a folder to a window, before its place among the others is known.
 * @param w (Win*)
 * @param name (Str)
 * @param up (Folder*) that it is in, of the same space, or NULL
 * @param space (int)
 * @param at (int) pinned tabs of the space before it
 * @param shut (bool)
 * @return (Folder*)
 */
Folder* folder_add(Win* w, Str name, Folder* up, int space, int at, bool shut) {
    Folder* f = xcalloc(1, sizeof *f);
    *f        = (Folder){.id    = folder_new_id(),
                         .name  = str_dupz(name),
                         .up    = up,
                         .level = level_in(up),
                         .space = space,
                         .at    = at,
                         .shut  = shut,
                         .a     = shut ? 0 : 1};
    vec_push(&w->folders.list, f);
    return f;
}

/**
 * Take a folder that nothing is in any more from its window and free it.
 * @param w (Win*)
 * @param f (Folder*)
 * @return (void)
 */
void folder_free(Win* w, Folder* f) {
    if (folder_renaming(w) == f)
        win_focus(w, FOCUS_PAGE);
    vec_remove(&w->folders.list, (size_t)folder_index(w, f));
    if (w->folders.renaming == f)
        w->folders.renaming = NULL;
    w->folders.into = w->folders.lifted = NULL;
    w->folders.moved                    = false;
    w->press = w->hover = (HitId){0, 0};
    free(f->name);
    free(f);
}

/**
 * Tell whether the window has a folder in the space on show.
 * @param w (const Win*)
 * @return (bool)
 */
bool folders_here(const Win* w) {
    for (size_t i = 0; i < w->folders.list.n; i++)
        if (w->folders.list.p[i]->space == folders_space(w))
            return true;
    return false;
}

/**
 * Take a tab that is about to leave the pinned ones of its space out of its folder.
 * @param t (Tab*)
 * @return (Folder*) the folder it was in, or NULL
 */
Folder* folder_leave(Tab* t) {
    Folder* was = t->folder;
    Win* w      = t->win;
    if (!t->pinned || !w || !w->folders.list.n)
        return NULL;
    int rank = 0;
    for (size_t i = 0; i < w->tabs.n && w->tabs.p[i] != t; i++)
        rank += is_pin(w->tabs.p[i], t->space);
    Rows r = {0};
    rows_list(w, t->space, &r);
    vec_free(&r);
    t->folder = NULL;
    for (size_t i = 0; i < w->folders.list.n; i++) {
        Folder* f = w->folders.list.p[i];
        f->at -= f->space == t->space && f->at > rank;
    }
    return was;
}

/**
 * Give a tab that has got a place among the pinned ones the folder that this place is in: the
 * innermost one around both of its neighbors.
 * @param t (Tab*)
 * @param was (Folder*) its folder so far, which it keeps at either end of it; or NULL
 * @return (void)
 */
void folder_join(Tab* t, Folder* was) {
    Win* w    = t->win;
    Tab *prev = NULL, *next = NULL;
    int rank = 0;
    size_t i = 0;
    for (; w->tabs.p[i] != t; i++)
        if (is_pin(w->tabs.p[i], t->space)) {
            prev = w->tabs.p[i];
            rank++;
        }
    for (i++; i < w->tabs.n && !next; i++)
        if (is_pin(w->tabs.p[i], t->space))
            next = w->tabs.p[i];
    Folder *a = prev ? prev->folder : NULL, *b = next ? next->folder : NULL, *both = a;
    while (both && !folder_within(b, both))
        both = both->up;
    bool stays =
        was && folder_within(was, both) && (folder_within(a, was) || folder_within(b, was));
    t->folder = stays ? was : both;
    for (i = 0; i < w->folders.list.n; i++) {
        Folder* f = w->folders.list.p[i];
        f->at += f->space == t->space && f->at > rank;
    }
}

/**
 * Move a tab to another space of its window, a pinned one after the pinned tabs that are there.
 * @param t (Tab*)
 * @param space (int)
 * @return (void)
 */
void tab_set_space(Tab* t, int space) {
    Win* w = t->win;
    t      = split_head(t);
    if (t->space == space || t->fav)
        return;
    folder_leave(t);
    t->space = space;
    split_gather(w);
    if (!t->pinned)
        return;
    Tab* active = win_behind(w);
    size_t to   = 0;
    split_scatter(w, t);
    vec_remove(&w->tabs, (size_t)tabs_find(w, t));
    while (to < w->tabs.n && w->tabs.p[to]->pinned)
        to++;
    vec_insert(&w->tabs, to, t);
    split_gather(w);
    w->active = tabs_find(w, active);
}

/**
 * Put the pinned tabs and folders of a space after those of the space before it.
 * @param w (Win*)
 * @param lo (int) the space before; folders of later ones move down by one, as tabs have to
 * @return (void)
 */
void folders_merge(Win* w, int lo) {
    Rows r = {0};
    rows_list(w, lo, &r);
    rows_list(w, lo + 1, &r);
    for (size_t i = 0; i < w->tabs.n; i++)
        if (w->tabs.p[i]->space == lo + 1)
            w->tabs.p[i]->space = lo;
    for (size_t i = 0; i < w->folders.list.n; i++)
        w->folders.list.p[i]->space -= w->folders.list.p[i]->space > lo;
    rows_apply(w, lo, &r);
    vec_free(&r);
}

/**
 * Put a tab at the end of a folder of its space, pinning it if it is not.
 * @param w (Win*)
 * @param f (Folder*)
 * @param t (Tab*)
 * @return (void)
 */
void folder_put(Win* w, Folder* f, Tab* t) {
    t = split_head(t);
    if (t->folder == f || t->space != f->space)
        return;
    if (!t->pinned)
        tabs_place(w, t, true, INT_MAX);
    Rows r = {0};
    rows_list(w, f->space, &r);
    rows_move(&r, rows_find(&r, NULL, t), rows_end(&r, rows_find(&r, f, NULL)), f);
    rows_apply(w, f->space, &r);
    vec_free(&r);
}

/**
 * Take a tab or a folder with all that is in it out of the folder it is in, to the place after it.
 * @param w (Win*)
 * @param x (Row)
 * @return (void)
 */
static void row_out(Win* w, Row x) {
    Folder* in = row_up(x);
    if (!in)
        return;
    Rows r = {0};
    rows_list(w, in->space, &r);
    rows_move(&r, rows_find(&r, x.f, x.t), rows_end(&r, rows_find(&r, in, NULL)), in->up);
    rows_apply(w, in->space, &r);
    vec_free(&r);
}

/**
 * Take a tab out of its folder; it stays pinned, below the folder.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (void)
 */
void folder_take_out(Win* w, Tab* t) { row_out(w, (Row){t->folder, t}); }

/**
 * Tell whether a folder can go into another one: not into itself, nor deeper than FOLDER_DEPTH.
 * @param w (Win*)
 * @param f (Folder*)
 * @param in (const Folder*)
 * @return (bool)
 */
bool folder_fits(Win* w, Folder* f, const Folder* in) {
    if (folder_within(in, f))
        return false;
    Rows r = {0};
    rows_list(w, f->space, &r);
    int height = folder_height(&r, rows_find(&r, f, NULL));
    vec_free(&r);
    return level_in(in) + height < FOLDER_DEPTH;
}

/**
 * Put a folder with all that is in it at the end of another one, or take it out of the one around
 * it.
 * @param w (Win*)
 * @param f (Folder*)
 * @param in (Folder*) NULL: out of the one it is in
 * @return (bool) false when it does not fit there
 */
bool folder_nest(Win* w, Folder* f, Folder* in) {
    if (in == f->up)
        return true;
    if (!in) {
        row_out(w, (Row){f, NULL});
        return true;
    }
    if (!folder_fits(w, f, in))
        return false;
    folder_to_space(w, f, in->space);
    Rows r = {0};
    rows_list(w, f->space, &r);
    rows_move(&r, rows_find(&r, f, NULL), rows_end(&r, rows_find(&r, in, NULL)), in);
    rows_apply(w, f->space, &r);
    vec_free(&r);
    return true;
}

/**
 * Move a folder with all that is in it to the end of the pinned ones of another space, and show
 * that space if the active tab is among them.
 * @param w (Win*)
 * @param f (Folder*)
 * @param space (int)
 * @return (void)
 */
void folder_to_space(Win* w, Folder* f, int space) {
    int was = f->space;
    if (was == space || space < 0 || space >= space_count())
        return;
    Rows rest = {0}, to = {0};
    rows_list(w, was, &rest);
    rows_list(w, space, &to);
    size_t from = rows_find(&rest, f, NULL), end = rows_end(&rest, from);
    for (size_t i = from; i < end; i++) {
        vec_push(&to, rest.p[i]);
        if (rest.p[i].t)
            rest.p[i].t->space = space;
        else
            rest.p[i].f->space = space;
    }
    memmove(rest.p + from, rest.p + end, (rest.n - end) * sizeof *rest.p);
    rest.n -= end - from;
    f->up = NULL;

    rows_apply(w, was, &rest);
    rows_apply(w, space, &to);
    vec_free(&rest);
    vec_free(&to);
    if (win_base(w)->space != w->space) {
        w->space       = space;
        w->show_active = true;
        plat_backdrop(w);
    }
}

/**
 * Take a folder apart: what is in it stays where it is.
 * @param w (Win*)
 * @param i (int)
 * @return (void)
 */
void folder_remove(Win* w, int i) {
    if ((size_t)i >= w->folders.list.n)
        return;
    Folder* f = w->folders.list.p[i];
    Rows r    = {0};
    rows_list(w, f->space, &r);
    for (size_t k = 0; k < r.n; k++)
        if (r.p[k].t && r.p[k].f == f)
            r.p[k].t->folder = f->up;
        else if (!r.p[k].t && r.p[k].f->up == f)
            r.p[k].f->up = f->up;
    vec_free(&r);
    folder_free(w, f);
    session_touch();
    win_dirty(w, DIRTY_UI);
}

/**
 * Append the folders of a window to a record of it, each after the one that it is in, and note
 * their numbers there.
 * @param w (const Win*) its rows are up to date
 * @param only (const Folder*) this one and what is in it; NULL for all
 * @param out (SessWin*)
 * @return (void)
 */
void folder_records(const Win* w, const Folder* only, SessWin* out) {
    for (size_t i = 0; i < w->folders.list.n; i++) {
        Folder* f = w->folders.list.p[i];
        f->number = 0;
        if (!folder_within(f, only))
            continue;
        vec_push(&out->folders, (SessFolder){.name  = str_dupz(str_c(f->name)),
                                             .space = f->space,
                                             .at    = f->at,
                                             .shut  = f->shut,
                                             .up    = f == only || !f->up ? 0 : f->up->number,
                                             .till  = f->till,
                                             .live  = f->live,
                                             .id    = f->sync});
        f->number = (int)out->folders.n;
    }
}

/**
 * Add the folders of a window to its session record; folder_number is right after that.
 * @param w (Win*)
 * @param out (SessWin*)
 * @return (void)
 */
void folders_save(Win* w, SessWin* out) {
    for (int s = 0; s < space_count() && w->folders.list.n; s++) {
        Rows r = {0};
        rows_list(w, s, &r);
        vec_free(&r);
    }
    folder_records(w, NULL, out);
}

/**
 * Return the number that the last session record has for the folder of a tab.
 * @param t (const Tab*)
 * @return (int) counted from 1; 0 for no folder
 */
int folder_number(const Tab* t) { return t->folder ? t->folder->number : 0; }

/**
 * Make the folders of a record again and put its tabs in; what does not fit together is left out,
 * and a folder that would be too deep stands beside the one it was in.
 * @param w (Win*)
 * @param from (const SessWin*)
 * @param up (Folder*) that all of it goes into, or NULL
 * @param space (int) for all of it, or -1: as recorded
 * @param made (Tab* const*) the tabs of w in the order of the record
 * @return (void)
 */
void folder_rebuild(Win* w, const SessWin* from, Folder* up, int space, Tab* const* made) {
    size_t base = w->folders.list.n,
           n    = MIN(from->folders.n, FOLDER_LIMIT - MIN(base, FOLDER_LIMIT));
    for (size_t i = 0; i < n; i++) {
        const SessFolder* x = &from->folders.p[i];
        Str name            = folder_fit_name(str_c(x->name));
        int in              = space >= 0 ? space : CLAMP(x->space, 0, space_count() - 1);
        size_t k            = (size_t)x->up - 1;
        Folder* over        = x->up > 0 && k < i ? w->folders.list.p[base + k] : up;
        if (over && over->space != in)
            over = NULL;
        while (over && over->level >= FOLDER_DEPTH - 1)
            over = over->up;
        int live  = live_join(x->live);
        Folder* f = folder_add(w, name.n ? name : S("Folder"), over, in, MAX(0, x->at), x->shut);
        f->live   = live;
        f->sync   = x->id;
        f->till   = x->till;
    }
    for (size_t k = 0; k < from->tabs.n; k++) {
        size_t i = (size_t)from->tabs.p[k].folder - 1;
        Tab* t   = split_head(made[k]);
        if (i < n && is_pin(t, w->folders.list.p[base + i]->space))
            t->folder = w->folders.list.p[base + i];
    }
}

/**
 * Put the pinned tabs and folders of all spaces into the order of their rows.
 * @param w (Win*)
 * @return (void)
 */
void folders_tidy(Win* w) {
    for (int s = 0; s < space_count() && w->folders.list.n; s++) {
        Rows r = {0};
        rows_list(w, s, &r);
        rows_apply(w, s, &r);
        vec_free(&r);
    }
}

/**
 * Make the folders of a saved window again and put its tabs in.
 * @param w (Win*)
 * @param sw (const SessWin*)
 * @param made (Tab* const*) the tabs of w in the order of sw
 * @return (void)
 */
void folders_restore(Win* w, const SessWin* sw, Tab* const* made) {
    folder_rebuild(w, sw, NULL, -1, made);
    folders_tidy(w);
}

/**
 * Free the folders of a window whose tabs are gone.
 * @param w (Win*)
 * @return (void)
 */
void folders_free(Win* w) {
    for (size_t i = 0; i < w->folders.list.n; i++) {
        free(w->folders.list.p[i]->name);
        free(w->folders.list.p[i]);
    }
    vec_free(&w->folders.list);
    field_free(&w->folders.name);
    free(w->folders.old_name);
}
