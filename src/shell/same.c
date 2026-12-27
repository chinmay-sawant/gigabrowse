#include "same.h"
#include "foldtree.h"
#include "kit.h"
#include "pick.h"
#include "window_priv.h"
#include <stdlib.h>

#define ROUNDS 4

#define SWAP(a, b)                                                                                 \
    do {                                                                                           \
        __typeof__(a) swap_ = (a);                                                                 \
        (a)                 = (b);                                                                 \
        (b)                 = swap_;                                                               \
    } while (0)

/**
 * Note that something has changed which other windows may show.
 * @return (void)
 */
void same_touch(void) {
    app.same.touched = true;
    plat_wake();
}

/**
 * Tell whether a window shows, or is about to show, the same tabs as others.
 * @param w (const Win*)
 * @return (bool)
 */
static bool member(const Win* w) {
    return app.prof.set.same_tabs && !app.prof.incognito && !w->quick && !w->closing &&
           !order_empty(w);
}

/**
 * Return the place of a tab in a window.
 * @param w (const Win*)
 * @param key (int) Tab.same
 * @param hint (int) where it most likely is
 * @return (int) or -1
 */
static int place_of(const Win* w, int key, int hint) {
    if (hint >= 0 && (size_t)hint < w->tabs.n && w->tabs.p[hint]->same == key)
        return hint;
    for (size_t i = 0; i < w->tabs.n; i++)
        if (w->tabs.p[i]->same == key)
            return (int)i;
    return -1;
}

/**
 * Return the Tab that has the page of a tab.
 * @param t (Tab*)
 * @param hint (int) its place in the list, or that in most windows
 * @return (Tab*) t itself when it is not away, or nobody has it
 */
static Tab* home_of(Tab* t, int hint) {
    for (size_t i = 0; t->away && t->same && i < app.wins.n; i++) {
        const Win* o = app.wins.p[i];
        int k        = place_of(o, t->same, hint);
        if (k >= 0 && !o->tabs.p[k]->away)
            return o->tabs.p[k];
    }
    return t;
}

/**
 * Return the Tab that has the page of a tab.
 * @param t (Tab*)
 * @return (Tab*) t itself when it is not away
 */
Tab* same_home(Tab* t) { return home_of(t, t->away && t->win ? tabs_find(t->win, t) : -1); }

/**
 * Return the Tab that a window has for one of another window.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (Tab*) t itself when it has none
 */
Tab* same_here(Win* w, Tab* t) {
    int i = t->same && t->win != w ? place_of(w, t->same, -1) : -1;
    return i >= 0 ? w->tabs.p[i] : t;
}

/**
 * Tell whether two windows show the same tabs, so that nothing can be moved between them.
 * @param w (Win*)
 * @param to (Win*) NULL for a new one
 * @return (bool)
 */
bool same_window(Win* w, Win* to) { return w->same_in && (!to || to->same_in); }

/**
 * Tell whether another window has the tabs of a window too, so that they stay when it closes.
 * @param w (const Win*)
 * @return (bool)
 */
bool same_shared(const Win* w) {
    for (size_t i = 0; w->same_in && i < app.wins.n; i++)
        if (app.wins.p[i] != w && app.wins.p[i]->same_in)
            return true;
    return false;
}

/**
 * Take a tab out of all other windows, as it leaves its own.
 * @param t (Tab*)
 * @return (void)
 */
void same_closed(Tab* t) {
    static int hint;
    for (size_t i = 0; t->same && i < app.wins.n; i++) {
        Win* o = app.wins.p[i];
        int k  = o != t->win ? place_of(o, t->same, hint) : -1;
        if (k < 0)
            continue;
        o->tabs.p[k]->gone = true;
        hint               = k + 1;
        same_touch();
    }
    t->same = 0;
    t->away = HERE;
}

/**
 * Have the other windows look for the icon of a tab again.
 * @param t (const Tab*) with a new one, which the profile has
 * @return (void)
 */
void same_icon(const Tab* t) {
    for (size_t i = 0; t->same && i < app.wins.n; i++) {
        Win* o = app.wins.p[i];
        int k  = o->same_in && o != t->win ? place_of(o, t->same, -1) : -1;
        if (k < 0)
            continue;
        surface_free(o->tabs.p[k]->icon);
        o->tabs.p[k]->icon        = NULL;
        o->tabs.p[k]->icon_sought = false;
        win_dirty(o, DIRTY(L_CHROME));
    }
}

/**
 * Drop the pictures that other windows have of the page of a tab, as what it shows was erased.
 * @param t (const Tab*)
 * @return (void)
 */
void same_unsee(const Tab* t) {
    for (size_t i = 0; t->same && i < app.wins.n; i++) {
        Win* o = app.wins.p[i];
        int k  = o->same_in && o != t->win ? place_of(o, t->same, -1) : -1;
        if (k < 0 || !o->tabs.p[k]->still)
            continue;
        surface_free(o->tabs.p[k]->still);
        o->tabs.p[k]->still = NULL;
        win_dirty(o, DIRTY_PAGES);
    }
}

/**
 * Have the other windows know at once that a tab is on a screen, before one of them looks for a tab
 * to show itself.
 * @param w (const Win*)
 * @param i (int) the tab there
 * @return (void)
 */
void same_shown(const Win* w, int i) {
    for (size_t k = 0; w->same_in && w->tabs.p[i]->same && k < app.wins.n; k++) {
        Win* o = app.wins.p[k];
        int at = o->same_in && o != w ? place_of(o, w->tabs.p[i]->same, i) : -1;
        if (at < 0 || !o->tabs.p[at]->away)
            continue;
        o->tabs.p[at]->away = AWAY_SHOWN;
        win_dirty(o, DIRTY(L_CHROME));
    }
}

/**
 * Keep a copy of the last frame of a page.
 * @param t (Tab*)
 * @param s (const Surface*)
 * @return (void)
 */
static void keep_still(Tab* t, const Surface* s) {
    surface_free(t->still);
    t->still = surface_new(s->w, s->h);
    for (int y = 0; t->still && y < s->h; y++)
        memcpy(t->still->px + (ptrdiff_t)y * t->still->stride, s->px + (ptrdiff_t)y * s->stride,
               (size_t)s->w * 4);
}

/**
 * Get a window ready for the page of a tab on its screen to go.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (void)
 */
static void let_go(Win* w, Tab* t) {
    if (t->page)
        plat_last_frame(t, keep_still);
    if (t != win_tab(w))
        return;
    print_forget(t);
    find_close(w);
    if (w->boost.mode != BOOST_OFF)
        boost_open(w, BOOST_OFF);
    if (w->focus == FOCUS_SITE)
        win_focus(w, FOCUS_PAGE);
    win_close_popups(w);
    stage_leave(w);
    w->page_down = false;
    w->buttons   = 0;
    if (t->page && !app.in_page)
        PG(page_mouse_leave(t->page); page_focus(t->page, false));
}

/**
 * Let a tab take the place of another one in a view.
 * @param s (Split*) or NULL
 * @param was (const Tab*)
 * @param now (Tab*)
 * @return (void)
 */
static void stand_for(Split* s, const Tab* was, Tab* now) {
    for (int i = 0; s && i < s->plan.panes; i++)
        s->tab[i] = s->tab[i] == was ? now : s->tab[i];
    if (s && s->lead == was)
        s->lead = now;
}

/**
 * Exchange what two Tabs for the same tab have from their windows. The number stays with the page:
 * downloads, extensions and cards know it by that.
 * @param a (Tab*)
 * @param b (Tab*) in another window
 * @return (void)
 */
static void trade(Tab* a, Tab* b) {
    SWAP(a->win, b->win);
    SWAP(a->pinned, b->pinned);
    SWAP(a->home, b->home);
    SWAP(a->home_title, b->home_title);
    SWAP(a->space, b->space);
    SWAP(a->folder, b->folder);
    SWAP(a->seen, b->seen);
    SWAP(a->split, b->split);
    SWAP(a->view, b->view);
    SWAP(a->picked, b->picked);
    SWAP(a->leaving, b->leaving);
    SWAP(a->still, b->still);
    SWAP(a->tx, b->tx);
    SWAP(a->ty, b->ty);
    SWAP(a->tw, b->tw);
    SWAP(a->vx, b->vx);
    SWAP(a->vy, b->vy);
    SWAP(a->vw, b->vw);
    SWAP(a->veil, b->veil);
    SWAP(a->share, b->share);
    stand_for(a->split, b, a);
    stand_for(b->split, a, b);
}

/**
 * Have what a window keeps about a tab be about the one that stands in its place now.
 * @param w (Win*)
 * @param was (const Tab*)
 * @param now (Tab*)
 * @return (void)
 */
static void follow_place(Win* w, const Tab* was, Tab* now) {
    HitId* const kept[] = {&w->kbd, &w->pick.from, &w->folders.asked};
    for (size_t i = 0; i < ARRAY_LEN(kept); i++)
        if (kept[i]->kind == H_TAB && kept[i]->i == was->id)
            kept[i]->i = now->id;
    for (int i = 0; i < w->sw.n; i++)
        w->sw.ids[i] = w->sw.ids[i] == was->id ? now->id : w->sw.ids[i];
    Tab** const held[] = {&w->drag.from, &w->drag.tab, &w->panes.at, &w->panes.lift};
    for (size_t i = 0; i < ARRAY_LEN(held); i++)
        *held[i] = *held[i] == was ? now : *held[i];
}

/**
 * Give the page of a tab to another window.
 * @param w (Win*) gets it
 * @param i (int) the tab there
 * @param o (Win*) has it
 * @param k (int) the tab there
 * @return (void)
 */
static void hand_over(Win* w, int i, Win* o, int k) {
    Tab *t = w->tabs.p[i], *h = o->tabs.p[k];
    if (o->lock == h)
        pointer_back(o);
    trade(t, h);
    w->tabs.p[i] = h;
    o->tabs.p[k] = t;
    follow_place(w, t, h);
    follow_place(o, h, t);
    h->away = HERE;
    t->away = AWAY_AWAKE;
    surface_free(h->still);
    h->still = NULL;
    h->shown = false;
    win_dirty(w, DIRTY_UI | DIRTY_PAGES);
    win_dirty(o, DIRTY_UI | DIRTY_PAGES);
    same_touch();
}

/**
 * Bring the page of a tab to a window, as it is and without loading it again. Where it was, a
 * picture stays.
 * @param w (Win*)
 * @param t (Tab*) of that window
 * @return (Tab*) that has its place there from now on; NULL when it is gone
 */
Tab* same_take(Win* w, Tab* t) {
    if (!t || t->gone)
        return NULL;
    if (!t->away)
        return t;
    Tab* h = same_home(t);
    if (h == t) {
        t->away = HERE;
        return t;
    }
    Win* o = h->win;
    if (win_layer(h) != L__N)
        let_go(o, h);
    int at = tabs_find(w, t), k = h->win == o ? tabs_find(o, h) : -1;
    if (at < 0 || w->closing || t->gone)
        return NULL;
    if (k >= 0)
        hand_over(w, at, o, k);
    return w->tabs.p[at];
}

/**
 * Bring the pages of the view of a tab to a window.
 * @param w (Win*)
 * @param t (Tab**) of that window; gets the one that has its place there from now on
 * @return (bool) false when it is gone
 */
bool same_take_view(Win* w, Tab** t) {
    int at = split_pane(*t);
    for (int k = 0; *t && k < split_count(*t); k++) {
        Tab* m = same_take(w, split_tab(*t, k));
        *t     = m ? split_tab(m, MIN(at, split_count(m) - 1)) : NULL;
    }
    return *t && (*t)->win == w;
}

/**
 * Bring the page of the active tab here, if a command is about it.
 * @param w (Win*)
 * @param cmd (int)
 * @return (void)
 */
void same_command(Win* w, int cmd) {
    static const int need[] = {CMD_RELOAD,    CMD_RELOAD_HARD,   CMD_STOP,         CMD_FIND,
                               CMD_FIND_NEXT, CMD_FIND_PREV,     CMD_ZOOM_IN,      CMD_ZOOM_OUT,
                               CMD_SAVE_PAGE, CMD_ZOOM_RESET,    CMD_STYLE_SITE,   CMD_HIDE_ELEMENT,
                               CMD_READER,    CMD_PAGE_MARKDOWN, CMD_SAVE_MARKDOWN};
    const Tab* t            = win_tab(w);
    for (size_t i = 0; t && t->away && i < ARRAY_LEN(need); i++)
        if (cmd == need[i]) {
            win_select(w, w->active);
            return;
        }
}

/**
 * Mix a number into a sum.
 * @param sum (u64)
 * @param v (u64)
 * @return (u64)
 */
static u64 mix(u64 sum, u64 v) { return (sum ^ v) * 0x100000001b3ull + (sum >> 47); }

/**
 * Return a number for the order of the tabs and folders of a window; the same in windows that show
 * the same.
 * @param w (Win*)
 * @return (u64) never 0
 */
static u64 sum_of(Win* w) {
    u64 sum = 14695981039346656037ull;
    Order l = {0};
    order_take(w, &l);
    for (size_t i = 0; i < l.items.n; i++) {
        const Item* x = &l.items.p[i];
        sum           = mix(sum, (u64)(u32)x->folder << 32 | (u64)(u32)x->up);
        sum           = mix(sum, (u64)(u32)x->live << 32 ^ (u64)x->till);
        sum = mix(sum, (u64)(u32)x->space << 8 | (u64)x->n << 2 | (u64)x->pinned << 1 | x->shut);
        if (x->folder)
            sum = mix(sum, str_hash(str_c(x->name)));
        for (int k = 0; k < x->n; k++) {
            sum = mix(sum, (u64)(u32)x->page[k].t->same);
            sum = mix(sum, str_hash(str_c(x->page[k].home ? x->page[k].home : "")));
        }
        if (x->n > 1) {
            Buf b = {0};
            split_write(&x->plan, &b);
            sum = mix(sum, str_hash(buf_str(&b)));
            buf_free(&b);
        }
    }
    order_free(&l);
    return sum ? sum : 1;
}

/**
 * List the windows that show the same tabs.
 * @param in (bool) only those that do already
 * @param out (Wins*)
 * @return (void)
 */
static void list_members(bool in, Wins* out) {
    for (size_t i = 0; i < app.wins.n; i++)
        if (in ? app.wins.p[i]->same_in && !app.wins.p[i]->closing : member(app.wins.p[i]))
            vec_push(out, app.wins.p[i]);
}

/**
 * Remove the tabs from a window that were closed elsewhere.
 * @param w (Win*)
 * @return (bool) whether there were any
 */
static bool drop_gone(Win* w) {
    bool any = false;
    for (size_t i = 0; i < w->tabs.n; i++) {
        w->tabs.p[i]->leaving = w->tabs.p[i]->gone;
        any |= w->tabs.p[i]->gone;
    }
    if (!any)
        return false;
    if (win_behind(w)->gone)
        step_other(w);
    if (w->closing)
        return true;
    Tabs old   = {0};
    Order gone = {0}, l = {0};
    for (size_t i = 0; i < w->tabs.n; i++)
        if (w->tabs.p[i]->gone) {
            vec_push(&old.v, w->tabs.p[i]);
            vec_push(&gone.items, (Item){.n = 1, .page = {{.id = w->tabs.p[i]->id}}});
        }
    order_take(w, &l);
    order_drop(&l, &gone, NULL);
    order_apply(w, &l);
    order_free(&l);
    order_free(&gone);
    for (size_t i = 0; i < old.v.n; i++) {
        old.v.p[i]->same    = 0;
        old.v.p[i]->leaving = false;
        tab_bury(old.v.p[i]);
    }
    vec_free(&old.v);
    step_show(w);
    return true;
}

/**
 * Tell whether the page of a tab adds nothing to that of another one for the same address.
 * @param t (Tab*)
 * @param o (const Tab*)
 * @return (bool)
 */
static bool spare(Tab* t, const Tab* o) {
    if (tab_off(t))
        return true;
    return str_eq(str_c(t->url), str_c(o->url)) && (!t->page || tab_may_sleep(t));
}

/**
 * Let a pinned tab of a window that joins stand for one that the others have, if they are the same
 * and one of them has nothing to lose.
 * @param t (Tab*)
 * @param l (const Order*) that of the others
 * @return (bool) false when there is none
 */
static bool match_pin(Tab* t, const Order* l) {
    for (size_t i = 0; i < l->items.n && l->items.p[i].pinned; i++) {
        Tab* q = l->items.p[i].n == 1 ? l->items.p[i].page[0].t : NULL;
        if (!q || q->space != t->space || q->win == t->win || t->split || q->jar != t->jar ||
            strcmp(q->home ? q->home : "", t->home ? t->home : "") ||
            place_of(t->win, q->same, -1) >= 0)
            continue;
        Tab* h   = same_home(q);
        Tab* off = spare(t, h) ? t : !h->split && spare(h, t) ? h : NULL;
        if (!off || !tab_unload(off))
            continue;
        off->away = AWAY_AWAKE;
        t->same   = q->same;
        return true;
    }
    return false;
}

/**
 * Add the tabs of a window that the others do not know yet, and the folders of one that joins.
 * @param w (Win*)
 * @param l (Order*) that of the others; NULL: there is none, the tabs only get their numbers
 * @return (bool) whether there were any
 */
static bool absorb(Win* w, Order* l) {
    static int keys;
    bool any = false;
    Order x  = {0};
    order_take(w, &x);
    for (size_t i = 0; i < x.items.n; i++) {
        Item* p = &x.items.p[i];
        for (int k = p->n; k-- > 0;) {
            Tab* t   = p->page[k].t;
            bool now = !t->same && !(l && p->pinned && match_pin(t, l));
            if (now)
                t->same = ++keys;
            else if (l)
                order_drop_page(p, k);
            any |= now;
        }
    }
    if (l && (any || !w->same_in)) {
        order_strip(&x, w->same_in);
        order_add(l, &x);
    }
    order_free(&x);
    return any;
}

/**
 * Order Tab pointers by Tab.same, for qsort and bsearch.
 * @param a (const void*) Tab**
 * @param b (const void*) Tab**
 * @return (int)
 */
static int by_same(const void* a, const void* b) {
    int x = (*(Tab* const*)a)->same, y = (*(Tab* const*)b)->same;
    return (x > y) - (x < y);
}

/**
 * Tell a Tab how long its tab is kept, and which entry of a feed it is.
 * @param t (Tab*)
 * @param h (const Tab*) that knows
 * @return (void)
 */
static void tell_kept(Tab* t, const Tab* h) {
    t->till        = h->till;
    t->live        = h->live;
    t->entry       = h->entry;
    t->entry_state = h->entry_state;
}

/**
 * Make a Tab for one whose page is in another window.
 * @param w (Win*)
 * @param of (const Tab*)
 * @return (Tab*)
 */
static Tab* stand_in(Win* w, const Tab* of) {
    Tab* t     = tab_make(w, str_c(of->url), str_c(of->title));
    t->same    = of->same;
    t->away    = AWAY_AWAKE;
    t->fresh   = false;
    t->jar     = of->jar;
    t->jar_own = of->jar_own;
    t->sync    = of->sync;
    tell_kept(t, of);
    t->name = of->name ? str_dupz(str_c(of->name)) : NULL;
    addr_sync(t);
    return t;
}

/**
 * Give a window the tabs and folders of a list, with Tabs of its own. What it has beyond that goes,
 * unless its page is here: that is new, then. The caller has to call step_show; no page runs
 * before, as it could close a tab of the list.
 * @param w (Win*)
 * @param l (const Order*)
 * @return (void)
 */
static void follow(Win* w, const Order* l) {
    Tabs own = {0}, fresh = {0};
    Order x = {0};
    for (size_t i = 0; i < w->tabs.n; i++)
        if (!w->tabs.p[i]->fav)
            vec_push(&own.v, w->tabs.p[i]);
    if (own.v.n)
        qsort(own.v.p, own.v.n, sizeof *own.v.p, by_same);
    order_copy(l, &x);
    for (size_t i = 0; i < x.items.n; i++)
        for (int k = 0; k < x.items.p[i].n; k++) {
            RowPage* p = &x.items.p[i].page[k];
            Tab** have =
                own.v.n ? bsearch(&p->t, own.v.p, own.v.n, sizeof *own.v.p, by_same) : NULL;
            if (!have)
                vec_push(&fresh.v, stand_in(w, p->t));
            p->t       = have ? *have : vec_last(&fresh.v);
            p->t->gone = true;
        }
    for (size_t i = 0; i < own.v.n; i++) {
        Tab* t = own.v.p[i];
        if (t->gone || t->away)
            continue;
        t->same = 0;
        t->gone = true;
        vec_push(&x.items, (Item){.space = t->space,
                                  .n     = 1,
                                  .plan  = split_plan(1),
                                  .page  = {{.id = t->id, .t = t}}});
        same_touch();
    }
    order_apply(w, &x);
    for (size_t i = 0; i < own.v.n; i++)
        if (!own.v.p[i]->gone) {
            own.v.p[i]->same = 0;
            tab_bury(own.v.p[i]);
        }
    for (size_t i = 0; i < w->tabs.n; i++)
        w->tabs.p[i]->gone = false;
    order_free(&x);
    vec_free(&own.v);
    chrome_layout(w);
    for (size_t i = 0; i < fresh.v.n; i++) {
        Tab* t = fresh.v.p[i];
        t->vx  = t->tx;
        t->vy  = t->ty;
        t->vw  = t->tw;
    }
    vec_free(&fresh.v);
}

/**
 * Return the window that the others follow: one that was changed, the front one first; or else one
 * that shows what all do.
 * @param all (const Wins*)
 * @return (Win*) NULL when nothing has changed
 */
static Win* find_leader(const Wins* all) {
    Win *changed = NULL, *in = NULL;
    bool joins = false;
    for (size_t i = 0; i < all->n; i++) {
        Win* w = all->p[i];
        joins |= !w->same_in;
        if (!w->same_in)
            continue;
        in = in ? in : w;
        if (sum_of(w) != w->same_sum && (!changed || w == app.front))
            changed = w;
    }
    if (changed || !joins)
        return changed;
    for (size_t i = 0; !in && i < all->n; i++)
        in = all->p[i] == app.front ? app.front : NULL;
    return in ? in : all->p[0];
}

/**
 * Tell whether a window has a tab that the others cannot know, as it has no number.
 * @param w (const Win*)
 * @return (bool)
 */
static bool has_news(const Win* w) {
    for (size_t i = 0; i < w->tabs.n; i++)
        if (!w->tabs.p[i]->fav && !w->tabs.p[i]->same)
            return true;
    return false;
}

/**
 * Give all windows the tabs, the folders and the order of one of them, and what others have added.
 * @param all (const Wins*)
 * @return (bool) false when nothing has changed
 */
static bool align(const Wins* all) {
    Win* w = find_leader(all);
    if (!w)
        return false;
    Order l = {0};
    absorb(w, NULL);
    order_take(w, &l);
    bool more = false;
    for (size_t i = 0; i < all->n; i++)
        if (all->p[i] != w)
            more |= absorb(all->p[i], &l) || !all->p[i]->same_in;
    for (size_t i = 0; i < all->n; i++) {
        if (all->p[i] != w || more)
            follow(all->p[i], &l);
        all->p[i]->same_in = true;
    }
    for (size_t i = 0; i < all->n; i++)
        all->p[i]->same_sum = has_news(all->p[i]) ? 0 : sum_of(all->p[i]);
    order_free(&l);
    return true;
}

/**
 * Tell whether a Tab knows what tell_kept tells.
 * @param t (const Tab*)
 * @param h (const Tab*)
 * @return (bool)
 */
static bool kept_alike(const Tab* t, const Tab* h) {
    return !(t->till < h->till) && !(t->till > h->till) && t->live == h->live &&
           t->entry == h->entry && t->entry_state == h->entry_state;
}

/**
 * Bring a Tab without the page up to date with the one that has it.
 * @param t (Tab*)
 * @param h (const Tab*)
 * @return (void)
 */
static void tell(Tab* t, const Tab* h) {
    u8 away    = win_layer(h) != L__N ? AWAY_SHOWN
                 : h->page            ? AWAY_AWAKE
                 : tab_off(h)         ? AWAY_OFF
                                      : AWAY_ASLEEP;
    bool moved = !str_eq(str_c(t->url), str_c(h->url)),
         named = !str_eq(str_c(t->title), str_c(h->title));
    if (t->away == away && !moved && !named && t->loading == h->loading && t->failed == h->failed &&
        t->security == h->security && t->jar == h->jar && kept_alike(t, h) &&
        str_eq(str_c(t->name ? t->name : ""), str_c(h->name ? h->name : "")))
        return;
    if (moved) {
        if (!str_eq(url_host_of(str_c(t->url)), url_host_of(str_c(h->url)))) {
            surface_free(t->icon);
            t->icon        = NULL;
            t->icon_sought = false;
        }
        set_z(&t->url, str_c(h->url));
        addr_sync(t);
    }
    if (named)
        set_z(&t->title, str_c(h->title));
    free(t->name);
    t->name    = h->name ? str_dupz(str_c(h->name)) : NULL;
    t->jar     = h->jar;
    t->jar_own = h->jar_own;
    tell_kept(t, h);
    t->away     = away;
    t->loading  = h->loading;
    t->t_load   = h->t_load;
    t->failed   = h->failed;
    t->security = h->security;
    if (t == win_tab(t->win))
        win_update_title(t->win);
    win_dirty(t->win, DIRTY(L_CHROME) | (win_layer(t) == L__N ? 0 : DIRTY_PAGES));
}

/**
 * Bring all Tabs without a page up to date, and drop pictures that are no longer shown.
 * @param all (const Wins*) that have the same tabs
 * @return (void)
 */
static void tell_all(const Wins* all) {
    for (size_t i = 0; i < all->n; i++)
        for (size_t k = 0; k < all->p[i]->tabs.n; k++) {
            Tab* t = all->p[i]->tabs.p[k];
            if (t->away) {
                const Tab* h = home_of(t, (int)k);
                if (h == t)
                    t->away = HERE;
                else
                    tell(t, h);
            }
            if (t->still && win_layer(t) == L__N) {
                surface_free(t->still);
                t->still = NULL;
            }
        }
}

/**
 * Give a window the pages of the tabs on its screen that no other window shows any more.
 * @param w (Win*)
 * @return (void)
 */
static void bring_back(Win* w) {
    for (int k = 0; !w->closing && k < split_count(win_base(w)); k++) {
        Tab* t = split_tab(win_base(w), k);
        if (!t->away || t->away == AWAY_SHOWN)
            continue;
        if (t->away == AWAY_OFF && t == win_base(w)) {
            win_step_off(w, true);
            return;
        }
        if (win_layer(same_home(t)) != L__N) {
            t->away = AWAY_SHOWN;
            continue;
        }
        t = same_take(w, t);
        if (!t)
            return;
        tab_ensure(t);
        tab_fit(t);
        if (t == win_base(w) && t->page && !w->peek)
            PG(page_focus(t->page, w->key && w->focus == FOCUS_PAGE));
    }
}

/**
 * Give every window tabs of its own again: what is on its screen stays there, and all the rest goes
 * to the front window.
 * @return (void)
 */
static void part(void) {
    Wins all = {0};
    list_members(true, &all);
    Win* f = all.n ? all.p[0] : NULL;
    for (size_t i = 0; i < all.n; i++)
        f = all.p[i] == app.front ? app.front : f;
    for (size_t i = 0; f && i < f->tabs.n; i++) {
        if (!f->tabs.p[i]->away)
            continue;
        Tab* h = same_home(f->tabs.p[i]);
        if (h->win != f && win_layer(h) == L__N)
            hand_over(f, (int)i, h->win, tabs_find(h->win, h));
    }
    for (size_t i = 0; i < all.n; i++) {
        all.p[i]->same_in = false;
        for (size_t k = 0; k < all.p[i]->tabs.n; k++) {
            Tab* t  = all.p[i]->tabs.p[k];
            t->gone = t->away != HERE;
            t->away = HERE;
            t->same = 0;
        }
    }
    for (size_t i = 0; i < all.n; i++) {
        Win* w = all.p[i];
        drop_gone(w);
        for (int k = (int)w->folders.list.n - 1; w != f && !w->closing && k >= 0; k--) {
            bool used = false;
            for (size_t j = 0; j < w->tabs.n; j++)
                used |= w->tabs.p[j]->folder &&
                        folder_within(w->tabs.p[j]->folder, w->folders.list.p[k]);
            if (!used)
                folder_remove(w, k);
        }
    }
    vec_free(&all);
}

/**
 * Go once through all windows that share: what is closed, the order, the pages.
 * @return (void)
 */
static void run_once(void) {
    Wins all  = {0};
    bool more = true;
    for (int i = 0; more && i < ROUNDS; i++) {
        more  = false;
        all.n = 0;
        list_members(false, &all);
        for (size_t k = 0; k < all.n; k++)
            more |= drop_gone(all.p[k]);
    }
    if (more)
        same_touch();
    else if (all.n) {
        bool changed     = align(&all);
        app.same.touched = false;
        for (size_t i = 0; i < all.n; i++)
            app.same.touched |= !all.p[i]->same_sum;
        for (size_t i = 0; changed && i < all.n; i++)
            step_show(all.p[i]);
        tell_all(&all);
        for (size_t i = 0; i < all.n; i++)
            bring_back(all.p[i]);
    }
    vec_free(&all);
}

/**
 * Bring all windows that show the same tabs up to date, and those in that begin or end to.
 * @return (void)
 */
void same_run(void) {
    if (!app.same.touched || app.in_page || app.quitting)
        return;
    if (!app.prof.set.same_tabs)
        part();
    for (int i = 0; app.prof.set.same_tabs && app.same.touched && i < ROUNDS; i++) {
        app.same.touched = false;
        run_once();
    }
    app.same.touched &= app.prof.set.same_tabs;
}

/**
 * Fill a new window with the tabs that all show, and show one of them there.
 * @param w (Win*) without tabs
 * @param of (const Tab*) of another window; or NULL: the i-th
 * @param i (int) counted without favorites
 * @param take (bool) also when another window shows it
 * @return (void)
 */
void same_open(Win* w, const Tab* of, int i, bool take) {
    Wins all = {0};
    int key  = of ? of->same : 0;
    same_touch();
    same_run();
    list_members(true, &all);
    if (all.n && order_empty(w)) {
        Order l = {0};
        absorb(all.p[0], NULL);
        order_take(all.p[0], &l);
        follow(w, &l);
        step_show(w);
        order_free(&l);
        w->same_in  = true;
        w->same_sum = sum_of(w);
        favs_fit();
        int at = key ? place_of(w, key, -1) : favs_count(w, false) + i;
        at     = CLAMP(at, 0, (int)w->tabs.n - 1);
        if (!take && win_layer(same_home(w->tabs.p[at])) != L__N) {
            w->active = at;
            w->space  = MAX(0, w->tabs.p[at]->space);
            at        = next_active(w, true);
        }
        chrome_layout(w);
        chrome_settle(w);
        plat_backdrop(w);
        if (at >= 0)
            win_select(w, at);
    }
    if (!w->closing && (!w->tabs.n || !(win_tab(w)->page || win_tab(w)->away)))
        win_open(w, S(""), true, -1);
    vec_free(&all);
    same_touch();
}

/**
 * Show a tab in a new window, where all others are too; this one shows another tab.
 * @param w (Win*)
 * @param t (const Tab*)
 * @return (void)
 */
void same_to_window(Win* w, const Tab* t) {
    int key = t->same;
    if (!key)
        return;
    if (split_head(win_behind(w))->same == key)
        win_step_off(w, true);
    int at = w->closing ? -1 : place_of(w, key, -1);
    if (at >= 0)
        same_open(window_beside(w), w->tabs.p[at], 0, true);
}

/**
 * Choose the window that gets the page of a tab when its own one closes.
 * @param all (const Wins*) without that one
 * @param t (const Tab*)
 * @param i (int) its place
 * @param shown (bool*) gets whether the window has it on screen
 * @return (Win*) or NULL
 */
static Win* heir(const Wins* all, const Tab* t, int i, bool* shown) {
    Win* w = NULL;
    *shown = false;
    for (size_t k = 0; k < all->n && !*shown; k++) {
        int at = place_of(all->p[k], t->same, i);
        if (at < 0)
            continue;
        *shown = win_layer(all->p[k]->tabs.p[at]) != L__N;
        w      = *shown || !w ? all->p[k] : w;
    }
    return w;
}

/**
 * Give what only a closing window has to another one: tabs that came since all were alike.
 * @param w (Win*) whose other pages were handed over
 * @param o (Win*)
 * @return (void)
 */
static void hand_rest(Win* w, Win* o) {
    Order rest = {0}, there = {0};
    order_take(w, &rest);
    for (size_t i = 0; i < rest.items.n; i++)
        for (int k = rest.items.p[i].n; k-- > 0;) {
            Tab* t     = rest.items.p[i].page[k].t;
            bool empty = pages_is_new_tab(str_c(t->url)) && !t->addr_dirty && !t->pinned;
            if (t->away || t->gone || t->leaving || empty)
                order_drop_page(&rest.items.p[i], k);
            else
                t->same = 0;
        }
    order_strip(&rest, true);
    if (rest.items.n) {
        Order left = {0};
        order_take(w, &left);
        order_drop(&left, &rest, NULL);
        order_take(o, &there);
        order_add(&there, &rest);
        order_apply(w, &left);
        order_apply(o, &there);
        order_free(&left);
        order_free(&there);
    }
    order_free(&rest);
}

/**
 * Hand the pages of a window that closes to the others that show the same tabs. An empty tab goes
 * with its window.
 * @param w (Win*) in no list any more
 * @return (bool) false when there are none: its tabs have to be kept for the next window
 */
bool same_leave(Win* w) {
    Wins all = {0};
    list_members(true, &all);
    bool any = w->same_in && all.n;
    for (size_t i = 0; any && i < w->tabs.n; i++) {
        Tab* t = w->tabs.p[i];
        bool shown, empty = pages_is_new_tab(str_c(t->url)) && !t->addr_dirty && !t->pinned;
        Win* o = t->same && !t->away ? heir(&all, t, (int)i, &shown) : NULL;
        if (!o)
            continue;
        if ((!shown && empty) || t->leaving)
            same_closed(t);
        else
            hand_over(o, place_of(o, t->same, (int)i), w, (int)i);
    }
    if (any)
        hand_rest(w, all.p[0]);
    for (size_t i = 0; i < w->tabs.n; i++) {
        w->tabs.p[i]->same = 0;
        w->tabs.p[i]->away = HERE;
    }
    w->same_in = false;
    vec_free(&all);
    same_touch();
    return any;
}

/**
 * Paint a place whose page is in another window: what it looked like last, and how to get it here.
 * @param w (Win*)
 * @param t (const Tab*)
 * @param out (Surface*) device pixels
 * @return (void)
 */
void same_paint(Win* w, const Tab* t, Surface* out) {
    Theme th  = chrome_theme(w);
    Canvas* c = canvas_new(out);
    f32 pw = (f32)out->w / w->dpr, ph = (f32)out->h / w->dpr;
    Rect all   = {0, 0, pw, ph};
    Paint base = paint_color(th.bg);
    canvas_set_transform(c, (Mat){w->dpr, 0, 0, w->dpr, 0, 0});
    canvas_fill_rect(c, all, &base);
    if (t->still) {
        f32 sw = (f32)t->still->w, sh = (f32)t->still->h, k = MAX(pw / sw, ph / sh);
        canvas_save(c);
        canvas_set_alpha(c, .45f);
        canvas_draw_image(c, t->still, (Rect){0, 0, sw, sh}, (Rect){0, 0, sw * k, sh * k}, true);
        canvas_restore(c);
    }
    TextStyle head = {13, 600, false}, note = {12, 400, false};
    Str a = S("Open in another window"), b = S("Click to bring it here");
    f32 bw = MIN(pw - 16, MAX(ui_text_w(a, head), ui_text_w(b, note)) + 40);
    Rect r = {(pw - bw) / 2, (ph - 62) / 2, bw, 62};
    if (r.w > 60 && ph > 80) {
        ui_shadow(c, r, 10, 2, 8, th.shadow);
        ui_rrect(c, r, 10, th.card);
        ui_border(c, r, 10, 1 / w->dpr, th.card_edge);
        ui_text(c, (Rect){r.x + 12, r.y + 11, r.w - 24, 20}, a, head, th.text, TX_CENTER | TX_CLIP);
        ui_text(c, (Rect){r.x + 12, r.y + 31, r.w - 24, 20}, b, note, th.dim, TX_CENTER | TX_CLIP);
    }
    canvas_free(c);
}
