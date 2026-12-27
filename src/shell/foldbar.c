#include "foldtree.h"
#include "match.h"
#include "window_priv.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#define GO_ROWS 3
#define GO_SCORE 80

typedef struct Asked {
    Tab* t;
    Folder* f;
} Asked;

/**
 * Return the tab or the folder that is to be moved.
 * @param w (const Win*)
 * @return (Asked)
 */
static Asked asked(const Win* w) {
    HitId h = w->folders.asked;
    Asked a = {0};
    for (size_t i = 0; h.kind == H_TAB && i < w->tabs.n; i++)
        if (w->tabs.p[i]->id == h.i && !w->tabs.p[i]->fav)
            a.t = w->tabs.p[i];
    for (size_t i = 0; h.kind == H_FOLDER && i < w->folders.list.n; i++)
        if (w->folders.list.p[i]->id == h.i)
            a.f = w->folders.list.p[i];
    return a;
}

/**
 * Open the command bar to choose the folder that a tab or a folder goes into.
 * @param w (Win*)
 * @param h (HitId) H_TAB or H_FOLDER
 * @return (void)
 */
void folder_ask(Win* w, HitId h) {
    if (h.kind == H_TAB && w->tabs.p[h.i]->fav)
        return;
    w->folders.asked =
        (HitId){h.kind, h.kind == H_TAB ? w->tabs.p[h.i]->id : w->folders.list.p[h.i]->id};
    bar_open(w, BAR_FOLDER);
}

/**
 * Offer a folder, with the names of those around it.
 * @param w (Win*)
 * @param f (const Folder*)
 * @param score (f64)
 * @return (void)
 */
static void offer(Win* w, const Folder* f, f64 score) {
    Buf b = {0};
    buf_printf(&b, "folder:%d ", f->id);
    if (f->space != w->space) {
        buf_puts(&b, space_name(f->space));
        buf_puts(&b, f->up ? S(" \xE2\x80\xBA ") : S(""));
    }
    if (f->up)
        folder_path(f->up, &b);
    omni_offer(&w->omni, SUG_FOLDER, str_c(f->name), buf_str(&b), f->id, score);
    buf_free(&b);
}

/**
 * Offer a row that is no folder yet, as the last one.
 * @param w (Win*)
 * @param title (Str)
 * @param id (int) FOLDER_TO_NEW or FOLDER_TO_TOP
 * @param name (Str) of a new folder
 * @return (void)
 */
static void offer_other(Win* w, Str title, int id, Str name) {
    const Omnibox* o = &w->omni;
    f64 score        = OMNI_FIRST;
    Buf b            = {0};
    if (o->n == SUG_MAX)
        score = (o->s[SUG_MAX - 2].score + o->s[SUG_MAX - 1].score) / 2;
    buf_printf(&b, "folder:%d ", id);
    buf_puts(&b, name);
    omni_offer(&w->omni, SUG_FOLDER, title, buf_str(&b), id, score);
    buf_free(&b);
}

/**
 * Offer the folders whose names match what was typed: a few to go to among other rows, or all that
 * what is to be moved fits into.
 * @param w (Win*)
 * @param q (Str)
 * @return (void)
 */
void folders_offer(Win* w, Str q) {
    bool put = w->bar == BAR_FOLDER, exact = false;
    Asked a      = put ? asked(w) : (Asked){0};
    Folder* from = a.t ? a.t->folder : a.f ? a.f->up : NULL;
    int height = 0, n = 0;
    Words words;
    if (a.f) {
        Rows r = {0};
        rows_list(w, a.f->space, &r);
        height = folder_height(&r, rows_find(&r, a.f, NULL));
        vec_free(&r);
    }
    words_parse(&words, q);
    for (size_t i = 0; i < w->folders.list.n; i++) {
        const Folder* f = w->folders.list.p[i];
        f32 score       = q.n ? words_score(&words, str_c(f->name), S("")) : 1;
        exact |= str_ieq(str_c(f->name), q);
        if (!(score > 0) || space_shut(f->space) ||
            (put && (f == from ||
                     (a.f && (folder_within(f, a.f) || level_in(f) + height >= FOLDER_DEPTH)))))
            continue;
        f64 rank = score + (f->space == w->space ? 5 : 0) - 1e-4 * (f64)i;
        if (put)
            offer(w, f, OMNI_FIRST + 1 + rank);
        else if (n++ < GO_ROWS)
            offer(w, f, GO_SCORE + rank);
    }
    words_free(&words);
    if (put && q.n && !exact) {
        Buf b = {0};
        buf_puts(&b, tr_text(S("New Folder \xE2\x80\x9C")));
        buf_puts(&b, folder_fit_name(q));
        buf_puts(&b, S("\xE2\x80\x9D"));
        offer_other(w, buf_str(&b), FOLDER_TO_NEW, folder_fit_name(q));
        buf_free(&b);
    }
    if (put && !q.n && from)
        offer_other(w, S("Take Out of All Folders"), FOLDER_TO_TOP, S(""));
}

/**
 * Return what is shown beside the name of a suggested folder: where it is.
 * @param s (const Suggest*)
 * @return (Str)
 */
Str folder_note(const Suggest* s) {
    Str url  = str_c(s->url);
    size_t i = 0;
    while (i < url.n && url.p[i] != ' ')
        i++;
    return s->tab > 0 ? str_sub(url, MIN(i + 1, url.n), url.n) : S("");
}

/**
 * Show a folder: its space, its row, and what is in it; the keyboard goes there.
 * @param w (Win*)
 * @param f (Folder*)
 * @return (void)
 */
void folder_go(Win* w, Folder* f) {
    int id = f->id;
    space_select(w, f->space);
    for (size_t i = 0; i < w->folders.list.n; i++)
        if (w->folders.list.p[i]->id == id) {
            for (f = w->folders.list.p[i]; f; f = f->up)
                f->shut = false;
            session_touch();
            access_enter(w, (HitId){H_FOLDER, (int)i});
            return;
        }
}

/**
 * Put what is to be moved into a folder.
 * @param w (Win*)
 * @param a (Asked)
 * @param in (Folder*)
 * @return (bool)
 */
static bool put_into(Win* w, Asked a, Folder* in) {
    if (a.f)
        return folder_nest(w, a.f, in);
    if (a.t->space != in->space)
        tab_to_space(w, tabs_find(w, a.t), in->space);
    if (tabs_find(w, a.t) < 0 || folder_index(w, in) < 0)
        return false;
    folder_put(w, in, a.t);
    return true;
}

/**
 * Do what the chosen row says: go to a folder, or move there what was asked for.
 * @param w (Win*)
 * @param id (int) Suggest.tab
 * @param url (Str) Suggest.url
 * @param put (bool)
 * @return (void)
 */
void folder_picked(Win* w, int id, Str url, bool put) {
    Asked a    = put ? asked(w) : (Asked){0};
    Folder* in = NULL;
    for (size_t i = 0; i < w->folders.list.n; i++)
        if (w->folders.list.p[i]->id == id)
            in = w->folders.list.p[i];
    if (!put) {
        if (in)
            folder_go(w, in);
        return;
    }
    if ((!a.t && !a.f) || (id > 0 && !in))
        return;
    if (id == FOLDER_TO_TOP) {
        while (a.t && a.t->folder)
            folder_take_out(w, a.t);
        while (a.f && a.f->up)
            folder_nest(w, a.f, NULL);
        win_toast(w, "Taken out of all folders", 0);
        return;
    }
    if (id == FOLDER_TO_NEW && w->folders.list.n < FOLDER_LIMIT) {
        int space = a.t ? a.t->space : a.f->space;
        Str name  = str_sub(url, MIN(url.n, sizeof "folder:-1 " - 1), url.n);
        in        = folder_add(w, name, NULL, space, INT_MAX, false);
        Rows r    = {0};
        rows_list(w, space, &r);
        rows_apply(w, space, &r);
        vec_free(&r);
    }
    char* name = in ? str_dupz(str_c(in->name)) : NULL;
    if (in && put_into(w, a, in)) {
        Buf b = {0};
        buf_printf(&b, tr("Moved to %s"), name);
        buf_putc(&b, 0);
        win_toast(w, b.p, 0);
        buf_free(&b);
    } else
        plat_beep();
    free(name);
}
