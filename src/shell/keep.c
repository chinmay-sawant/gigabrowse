#include "shelf.h"
#include "foldtree.h"
#include "window_priv.h"

/**
 * Put saved tabs and folders into a window, after those that it has, without loading any.
 * @param w (Win*)
 * @param sw (SessWin*) its folders get their new places
 * @return (void)
 */
void pins_add(Win* w, SessWin* sw) {
    int pins[SPACE_MAX] = {0};
    VEC(Tab*) made      = {0};
    for (size_t i = 0; i < w->tabs.n; i++)
        if (!w->tabs.p[i]->fav)
            pins[w->tabs.p[i]->space] += is_pin(w->tabs.p[i], w->tabs.p[i]->space);
    for (size_t i = 0; i < sw->folders.n; i++) {
        SessFolder* f = &sw->folders.p[i];
        f->at         = CLAMP(f->at, 0, 1 << 24) + pins[CLAMP(f->space, 0, SPACE_MAX - 1)];
    }
    for (size_t i = 0; i < sw->tabs.n; i++)
        vec_push(&made, tab_from(w, &sw->tabs.p[i]));
    tabs_take(w, made.p, made.n);
    split_restore(w, sw, made.p);
    folder_rebuild(w, sw, NULL, -1, made.p);
    folders_tidy(w);
    vec_free(&made);
}

/**
 * Tell whether a saved tab is one of the pinned ones, also when it is in a view with others that
 * are not, see Tab.home. It is a pinned one from now on.
 * @param t (SessTab*)
 * @return (bool)
 */
static bool to_keep(SessTab* t) {
    if (t->fav)
        return false;
    t->pinned = t->pinned || t->home;
    return t->pinned;
}

/**
 * Keep the pinned tabs and folders of a window that has just left the list of windows, but not
 * those of private windows; a quick window has none.
 * @param w (Win*)
 * @param all (bool) the other tabs too, for the next window
 * @return (void)
 */
void pins_keep(Win* w, bool all) {
    if (app.prof.incognito || app.quitting || w->quick)
        return;
    Win* to    = win_main();
    SessWin sw = {.frame = {0, 0, w->w, w->h}, .space = w->space};
    folders_save(w, &sw);
    for (size_t i = 0; i < w->tabs.n; i++) {
        Tab* t     = w->tabs.p[i];
        t->row     = -1;
        bool stays = t->pinned || t->home || (all && !pages_is_new_tab(str_c(t->url)));
        if (!stays || t->fav || t->leaving)
            continue;
        t->row = (int)sw.tabs.n;
        vec_push(&sw.tabs, tab_record(t));
        if (!all)
            to_keep(&vec_last(&sw.tabs));
    }
    split_save(w, &sw);
    vec_push(&app.kept, sw);
    if (!sw.tabs.n && !sw.folders.n)
        session_free(&app.kept);
    else if (to) {
        pins_give(to);
        win_toast(to, "The pinned tabs of the closed window are here now", 0);
    }
}

/**
 * Put the pinned tabs and folders that wait for a window into this one.
 * @param w (Win*)
 * @return (void)
 */
void pins_give(Win* w) {
    if (!app.kept.n)
        return;
    if (!w->tabs.n)
        w->space = CLAMP(app.kept.p[0].space, 0, space_count() - 1);
    if (space_shut(w->space) && !w->cover)
        w->space = MAX(0, locks_elsewhere(w->space));
    for (size_t i = 0; i < app.kept.n; i++)
        pins_add(w, &app.kept.p[i]);
    session_free(&app.kept);
    session_touch();
    win_dirty(w, DIRTY_UI);
}

/**
 * Give the views of a saved window the new places of its tabs; those that lost a tab are gone.
 * @param w (SessWin*)
 * @param to (const int*) the new place of each, -1 for none
 * @param n (size_t) how many it had
 * @return (void)
 */
void split_renumber(SessWin* w, const int* to, size_t n) {
    size_t left = 0;
    for (size_t i = 0; i < w->splits.n; i++) {
        SessSplit x = w->splits.p[i];
        bool all    = true;
        for (int k = 0; k < x.plan.panes; k++) {
            x.tab[k] = (size_t)x.tab[k] < n ? to[x.tab[k]] : -1;
            all      = all && x.tab[k] >= 0;
        }
        if (all)
            w->splits.p[left++] = x;
    }
    w->splits.n = left;
    for (size_t i = 0; i < w->tabs.n; i++) {
        int* mate = &w->tabs.p[i].mate;
        *mate     = (size_t)*mate < n ? to[*mate] : -1;
    }
}

/**
 * Take the pinned tabs and folders out of the last session, for one who does not want the rest,
 * which goes to the archive.
 * @param s (Session*) its windows are gone afterwards
 * @return (void)
 */
void pins_of(Session* s) {
    for (size_t i = 0; i < s->n; i++) {
        SessWin* w  = &s->p[i];
        VEC(int) to = {0};
        size_t n    = 0;
        if (w->same)
            continue;
        for (size_t k = 0; k < w->tabs.n; k++)
            if (to_keep(&w->tabs.p[k])) {
                vec_push(&to, (int)n);
                w->tabs.p[n++] = w->tabs.p[k];
            } else {
                vec_push(&to, -1);
                remember_record(&w->tabs.p[k]);
            }
        w->tabs.n = n;
        split_renumber(w, to.p, to.n);
        vec_free(&to);
        vec_push(&app.kept, *w);
    }
    vec_free(s);
}

/**
 * Save the session while no window is open: what waits for one comes with a new tab beside it.
 * @return (void)
 */
void pins_save(void) {
    for (size_t i = 0; i < app.kept.n; i++) {
        SessWin* w = &app.kept.p[i];
        w->active  = (int)w->tabs.n;
        vec_push(&w->tabs, (SessTab){.url   = str_dupz(S("about:newtab")),
                                     .title = str_dupz(S("")),
                                     .space = w->space,
                                     .mate  = -1,
                                     .at    = -1});
    }
    session_save(&app.prof, &app.kept);
    for (size_t i = 0; i < app.kept.n; i++) {
        SessTab t = vec_pop(&app.kept.p[i].tabs);
        free(t.url);
        free(t.title);
    }
}
