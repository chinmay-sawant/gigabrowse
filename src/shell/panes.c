#include "window_priv.h"
#include <limits.h>

/**
 * Return the active tab in the list of a window, also while a lock covers it.
 * @param w (const Win*)
 * @return (Tab*) or NULL
 */
Tab* win_behind(const Win* w) {
    return w && w->tabs.n ? w->tabs.p[CLAMP(w->active, 0, (int)w->tabs.n - 1)] : NULL;
}

/**
 * Return the active tab, also when a preview covers it, or what stands in for one that is locked.
 * @param w (Win*)
 * @return (Tab*) NULL without tabs
 */
Tab* win_base(Win* w) { return w && w->cover ? w->cover : win_behind(w); }

/**
 * Return the tab that has the input: the preview if there is one, or the active tab.
 * @param w (Win*)
 * @return (Tab*) NULL without tabs
 */
Tab* win_tab(Win* w) { return w && w->peek ? w->peek : win_base(w); }

/**
 * Return the tab that a page layer shows.
 * @param w (Win*)
 * @param l (LayerId)
 * @return (Tab*) or NULL
 */
Tab* win_shown(Win* w, LayerId l) {
    Tab* base = win_base(w);
    if (!base || l > L_PAGE || l < L_PAGE6 || l == L_PEEK)
        return NULL;
    if (l == L_PAGE)
        return win_tab(w);
    int left = L_PAGE2 - (int)l;
    if (w->peek && !left--)
        return base;
    for (int i = 0; i < split_count(base); i++)
        if (split_tab(base, i) != base && !left--)
            return split_tab(base, i);
    return NULL;
}

/**
 * Return the page layer a tab is on.
 * @param t (const Tab*)
 * @return (LayerId) L__N when it is not shown
 */
LayerId win_layer(const Tab* t) {
    for (int l = L_PAGE; t->win && l >= L_PAGE6; l--)
        if (win_shown(t->win, (LayerId)l) == t)
            return (LayerId)l;
    return L__N;
}

/**
 * Return how many pages the view of a tab has.
 * @param t (const Tab*)
 * @return (int) 1 when it is alone
 */
int split_count(const Tab* t) { return t->split ? t->split->plan.panes : 1; }

/**
 * Return a tab of the same view.
 * @param t (const Tab*)
 * @param i (int) the pane
 * @return (Tab*) NULL when there are fewer
 */
Tab* split_tab(const Tab* t, int i) {
    if (t->split)
        return i >= 0 && i < t->split->plan.panes ? t->split->tab[i] : NULL;
    return i ? NULL : (Tab*)t;
}

/**
 * Return the pane that a tab has in its view.
 * @param t (const Tab*)
 * @return (int)
 */
int split_pane(const Tab* t) {
    int i = 0;
    while (t->split && t->split->tab[i] != t)
        i++;
    return i;
}

/**
 * Tell whether a tab stands for its view in lists: it is alone, or was used last there.
 * @param t (const Tab*)
 * @return (bool)
 */
bool split_leads(const Tab* t) { return !t->split || t->split->lead == t; }

/**
 * Let a tab stand for its view from now on, with the row and the folder of the one that did.
 * @param t (Tab*)
 * @return (void)
 */
void split_lead(Tab* t) {
    if (split_leads(t))
        return;
    Tab* was       = t->split->lead;
    t->split->lead = t;
    t->folder      = was->folder;
    was->folder    = NULL;
    t->tx          = was->tx;
    t->ty          = was->ty;
    t->tw          = was->tw;
    t->vx          = was->vx;
    t->vy          = was->vy;
    t->vw          = was->vw;
    t->veil        = was->veil;
    was->tw = was->veil = 0;
}

/**
 * Return the tab that stands for the view of a tab.
 * @param t (const Tab*)
 * @return (Tab*)
 */
Tab* split_head(const Tab* t) { return t->split ? t->split->lead : (Tab*)t; }

/**
 * Put the tabs of each view next to the one that stands for it in the list of a window, in the
 * order of their panes and also those that are missing.
 * @param w (Win*)
 * @return (void)
 */
void split_gather(Win* w) {
    Tab* active   = win_behind(w);
    VEC(Tab*) all = {0};
    bool any      = false;
    for (size_t i = 0; i < w->tabs.n; i++) {
        Tab* lead = w->tabs.p[i];
        any |= lead->split != NULL;
        for (int k = 0; split_leads(lead) && k < split_count(lead); k++) {
            Tab* t = split_tab(lead, k);
            if (lead->pinned && !t->home) {
                t->home = str_dupz(tab_url(t));
                set_z(&t->home_title, t->failed ? S("") : str_c(t->title));
            }
            t->pinned = lead->pinned;
            t->space  = lead->space;
            vec_push(&all, t);
        }
    }
    if (any) {
        w->tabs.n = 0;
        for (size_t i = 0; i < all.n; i++)
            vec_push(&w->tabs, all.p[i]);
        w->active = tabs_find(w, active);
    }
    vec_free(&all);
}

/**
 * Take the other tabs of a view out of the list of a window, so that the one that stands for them
 * can be moved; split_gather puts them beside it.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (void)
 */
void split_scatter(Win* w, Tab* t) {
    for (int i = 0; i < split_count(t); i++)
        if (split_tab(t, i) != t)
            vec_remove(&w->tabs, (size_t)tabs_find(w, split_tab(t, i)));
}

/**
 * Return each tab to the pinned ones that was there before it came into a view that is not, and
 * that is alone now.
 * @param w (Win*)
 * @return (void)
 */
static void give_back(Win* w) {
    for (size_t i = 0; i < w->tabs.n; i++)
        if (w->tabs.p[i]->home && !w->tabs.p[i]->pinned && !w->tabs.p[i]->split)
            tabs_place(w, w->tabs.p[i], true, INT_MAX);
}

/**
 * Give the pages on show the size of their places after a change of the view.
 * @param w (Win*)
 * @return (void)
 */
void split_refit(Win* w) {
    give_back(w);
    Tab* base = win_base(w);
    for (int i = 0; base && !app.in_page && i < split_count(base); i++) {
        Tab* t = split_tab(base, i);
        tab_ensure(t);
        tab_fit(t);
    }
    win_dirty(w, DIRTY_UI | DIRTY_PAGES);
    session_touch();
    plat_ax_changed(w);
}

/**
 * Return what the view of a tab would be with another tab in it.
 * @param beside (const Tab*)
 * @param t (const Tab*) may be in it already; NULL for a new one
 * @param edge (PaneEdge)
 * @param all (bool) beside the whole view, not that one pane
 * @param at (int*) the pane it would have
 * @return (SplitPlan)
 */
SplitPlan split_with(const Tab* beside, const Tab* t, PaneEdge edge, bool all, int* at) {
    SplitPlan p = beside->split ? beside->split->plan : split_plan(1);
    int pane    = split_pane(beside);
    if (t && t->split && t->split == beside->split) {
        int from = split_pane(t);
        split_remove(&p, from);
        pane -= pane > from;
    }
    *at = split_insert(&p, all ? -1 : pane, edge);
    return p;
}

/**
 * Return a number no other view of this run has.
 * @return (int)
 */
static int new_id(void) {
    static int ids;
    return ++ids;
}

/**
 * Give a tab that is in no view a place in one.
 * @param s (Split*)
 * @param t (Tab*)
 * @param at (int)
 * @param plan (const SplitPlan*) with this place in it
 * @return (void)
 */
static void enter(Split* s, Tab* t, int at, const SplitPlan* plan) {
    for (int i = plan->panes - 1; i > at; i--)
        s->tab[i] = s->tab[i - 1];
    s->tab[at] = t;
    s->plan    = *plan;
    t->split   = s;
    t->view    = s->id;
}

/**
 * Take a tab out of its view, whose other pages get its room.
 * @param t (Tab*) not the active one, unless that is to be alone; its place in the list stays
 * @return (void)
 */
void split_leave(Tab* t) {
    Split* s = t->split;
    if (!s)
        return;
    int at = split_pane(t), n = s->plan.panes;
    if (s->lead == t)
        split_lead(s->tab[at ? at - 1 : 1]);
    split_remove(&s->plan, at);
    for (int i = at; i < n - 1; i++)
        s->tab[i] = s->tab[i + 1];
    t->split = NULL;
    if (n > 2)
        return;
    s->tab[0]->split = NULL;
    free(s);
}

/**
 * Make a tab of a view one of its own, after that view.
 * @param t (Tab*)
 * @return (void)
 */
void split_end(Tab* t) {
    Win* w = t->win;
    if (!t->split)
        return;
    Tab* active = win_behind(w);
    Tab* last   = split_tab(t, split_count(t) - 1);
    if (last == t)
        last = split_tab(t, split_count(t) - 2);
    Folder* f = t->split->lead->folder;
    if (win_layer(t) != L__N)
        t->seen = wall_ms();
    split_leave(t);
    const Tab* row = split_head(last);
    t->vx          = row->vx;
    t->vy          = row->vy;
    t->vw          = row->vw;
    t->view        = 0;
    vec_remove(&w->tabs, (size_t)tabs_find(w, t));
    vec_insert(&w->tabs, (size_t)tabs_find(w, last) + 1, t);
    w->active = tabs_find(w, active);
    if (t->pinned)
        folder_join(t, f);
    split_refit(w);
}

/**
 * Make tabs of their own of all pages of a view.
 * @param t (Tab*)
 * @return (void)
 */
void split_apart(Tab* t) {
    while (t->split) {
        Split* s = t->split;
        Tab* one = s->tab[s->plan.panes - 1];
        split_end(one == s->lead ? s->tab[s->plan.panes - 2] : one);
    }
    t->view = 0;
}

/**
 * Show a tab in the same view as another one, in a given plan. The caller selects one of them.
 * @param w (Win*)
 * @param beside (Tab*)
 * @param t (Tab*) alone, or in the same view
 * @param plan (const SplitPlan*)
 * @param at (int) the pane it gets in it
 * @return (void)
 */
static void put(Win* w, Tab* beside, Tab* t, const SplitPlan* plan, int at) {
    Split* s = beside->split;
    if (t->split) {
        for (int i = split_pane(t); i < s->plan.panes - 1; i++)
            s->tab[i] = s->tab[i + 1];
    } else {
        folder_leave(t);
        t->folder = NULL;
        t->pinned = t->pinned && beside->pinned;
    }
    if (!s) {
        s             = xcalloc(1, sizeof *s);
        *s            = (Split){.tab = {beside}, .lead = beside};
        s->id         = beside->view ? beside->view : new_id();
        beside->split = s;
        beside->view  = s->id;
    }
    enter(s, t, at, plan);
    split_gather(w);
    split_refit(w);
}

/**
 * Show a tab in the same view as another one, or at another place of the view it is in.
 * @param w (Win*)
 * @param beside (Tab*) or NULL
 * @param t (Tab*) or NULL
 * @param edge (PaneEdge) where it goes
 * @param all (bool) beside the whole view, not that one pane
 * @return (bool) false when there is no room
 */
bool split_add(Win* w, Tab* beside, Tab* t, PaneEdge edge, bool all) {
    if (!beside || !t || (beside == t && !(all && t->split)) || tabs_find(w, beside) < 0 ||
        tabs_find(w, t) < 0)
        return false;
    bool here = t->split && t->split == beside->split;
    if (!here && split_count(beside) >= PANE_MAX) {
        win_toast(w, "Five pages fit in one view", 0);
        return false;
    }
    if (!here)
        split_end(t);
    fav_part(beside);
    fav_part(t);
    if (!here && t->space != beside->space)
        t->jar_own = t->jar_own && t->jar != space_jar(beside->space);
    int at;
    SplitPlan plan  = split_with(beside, t, edge, all, &at);
    const bool seen = win_layer(t) != L__N;
    put(w, beside, t, &plan, at);
    t->pale = !seen;
    win_select(w, tabs_find(w, t));
    return true;
}

/**
 * Show a tab beside another one; a tab of another view brings that view along, its pages in a line
 * from where the first one goes.
 * @param w (Win*)
 * @param beside (Tab*)
 * @param t (Tab*)
 * @param edge (PaneEdge) where it goes
 * @param all (bool) beside the whole view, not that one pane
 * @return (bool) false when there is no room
 */
bool split_join(Win* w, Tab* beside, Tab* t, PaneEdge edge, bool all) {
    const int n = split_count(t);
    if (n < 2 || t->split == beside->split)
        return split_add(w, beside, t, edge, all);
    if (split_count(beside) + n > PANE_MAX) {
        win_toast(w, "Five pages fit in one view", 0);
        return false;
    }
    Tab* v[PANE_MAX];
    for (int i = 0; i < n; i++)
        v[i] = split_tab(t, i);
    split_apart(t);
    if (!split_add(w, beside, v[0], edge, all))
        return false;
    for (int i = 1; i < n; i++)
        split_add(w, v[i - 1], v[i], edge <= EDGE_RIGHT ? EDGE_RIGHT : EDGE_BOTTOM, false);
    win_select(w, tabs_find(w, t));
    return true;
}

/**
 * Put a tab that was closed and opened again back into the view it was in, if that is still in the
 * window.
 * @param w (Win*)
 * @param t (Tab*)
 * @param c (const ClosedTab*) what is remembered of it
 * @return (void)
 */
void split_rejoin(Win* w, Tab* t, const ClosedTab* c) {
    Tab* beside = NULL;
    t->view     = c->view;
    for (size_t i = 0; i < w->tabs.n && !beside; i++)
        if (w->tabs.p[i] != t && w->tabs.p[i]->view == c->view)
            beside = split_head(w->tabs.p[i]);
    if (!beside || split_count(beside) >= PANE_MAX)
        return;
    bool active    = t == win_base(w);
    int at         = c->pane;
    SplitPlan plan = c->plan;
    if (plan.panes != split_count(beside) + 1)
        plan = split_with(beside, t, EDGE_RIGHT, false, &at);
    put(w, beside, t, &plan, at);
    if (active)
        win_select(w, tabs_find(w, t));
}

/**
 * Let two pages of a view change places.
 * @param a (Tab*)
 * @param b (Tab*)
 * @return (void)
 */
void split_swap(Tab* a, Tab* b) {
    if (!a->split || a->split != b->split || a == b)
        return;
    int i = split_pane(a), k = split_pane(b);
    a->split->tab[i] = b;
    a->split->tab[k] = a;
    split_gather(a->win);
    split_refit(a->win);
}

/**
 * Tell whether a command about the panes of a view can be carried out.
 * @param w (Win*)
 * @param cmd (int)
 * @return (bool) also true for other commands
 */
bool panes_fit(Win* w, int cmd) {
    if (cmd == CMD_SPLIT)
        return !w->peek && split_count(win_base(w)) < PANE_MAX;
    return cmd < CMD_PANE_NEXT || cmd > CMD_PANES_APART || (!w->peek && win_base(w)->split);
}

/**
 * Carry out a command about the panes of the view on show.
 * @param w (Win*)
 * @param cmd (int)
 * @return (bool) false when it is another command
 */
bool panes_command(Win* w, int cmd) {
    Tab* t = win_base(w);
    if (cmd == CMD_SPLIT) {
        bar_open(w, BAR_SPLIT);
        return true;
    }
    if (cmd < CMD_PANE_NEXT || cmd > CMD_PANES_APART || !t->split)
        return false;
    Tab* next = split_tab(t, (split_pane(t) + 1) % split_count(t));
    switch (cmd) {
    case CMD_PANE_NEXT:
        win_select(w, tabs_find(w, next));
        break;
    case CMD_PANE_SWAP:
        split_swap(t, next);
        break;
    case CMD_PANE_OUT:
        split_end(t);
        break;
    case CMD_PANE_CLOSE:
        pane_close(t);
        break;
    case CMD_PANES_TURN:
        split_turn(&t->split->plan);
        split_refit(w);
        break;
    case CMD_PANES_EVEN:
        split_even(&t->split->plan, -1);
        split_refit(w);
        break;
    default:
        split_apart(t);
    }
    return true;
}

/**
 * Add the views of a window to its session record, which has its tabs already, but for views of
 * which it does not have all.
 * @param w (const Win*) Tab.row is the place in the record, -1 when it is not there
 * @param out (SessWin*)
 * @return (void)
 */
void split_save(const Win* w, SessWin* out) {
    for (size_t i = 0; i < w->tabs.n; i++) {
        const Split* s = w->tabs.p[i]->split;
        if (!s || s->tab[0] != w->tabs.p[i])
            continue;
        SessSplit x = {.plan = s->plan};
        bool all    = true;
        for (int k = 0; k < s->plan.panes; k++) {
            x.tab[k] = s->tab[k]->row;
            all      = all && x.tab[k] >= 0;
        }
        if (!all)
            continue;
        vec_push(&out->splits, x);
        out->tabs.p[x.tab[0]].mate = x.tab[1];
    }
}

/**
 * Make a view of tabs that are in none.
 * @param v (Tab* const*) as many as the plan has, each alone
 * @param plan (const SplitPlan*)
 * @param lead (int) which one stands for it
 * @param id (int) Split.id, or 0 for a new one
 * @return (void)
 */
void split_make(Tab* const* v, const SplitPlan* plan, int lead, int id) {
    Split* s = xcalloc(1, sizeof *s);
    *s       = (Split){.id = id ? id : new_id(), .plan = *plan, .lead = v[lead]};
    for (int i = 0; i < plan->panes; i++) {
        s->tab[i]   = v[i];
        v[i]->split = s;
        v[i]->view  = s->id;
    }
}

/**
 * Take a view apart and leave its tabs where they are, for whoever puts all tabs in order next.
 * @param t (Tab*) one of them, or one that is alone
 * @return (void)
 */
void split_unmake(Tab* t) {
    Split* s = t->split;
    for (int i = 0; s && i < s->plan.panes; i++)
        s->tab[i]->split = NULL;
    free(s);
}

/**
 * Make a view of tabs of a saved window that are in none.
 * @param made (Tab* const*)
 * @param n (size_t) how many
 * @param x (const SessSplit*)
 * @return (void)
 */
static void restore_one(Tab* const* made, size_t n, const SessSplit* x) {
    Tab* v[PANE_MAX];
    int lead = 0;
    for (int i = 0; i < x->plan.panes; i++) {
        size_t at = (size_t)x->tab[i];
        if (at >= n || made[at]->split || made[at]->fav || (i && made[at]->space != v[0]->space))
            return;
        for (int k = 0; k < i; k++)
            if (x->tab[k] == x->tab[i])
                return;
        v[i] = made[at];
        lead = v[i]->seen > v[lead]->seen ? i : lead;
    }
    split_make(v, &x->plan, lead, 0);
}

/**
 * Make the views of a saved window again; what does not fit together is left out.
 * @param w (Win*)
 * @param sw (const SessWin*)
 * @param made (Tab* const*) the tabs of w in the order of sw
 * @return (void)
 */
void split_restore(Win* w, const SessWin* sw, Tab* const* made) {
    for (size_t i = 0; i < sw->splits.n; i++)
        restore_one(made, sw->tabs.n, &sw->splits.p[i]);
    for (size_t i = 0; i < sw->tabs.n; i++)
        restore_one(made, sw->tabs.n,
                    &(SessSplit){.tab = {(int)i, sw->tabs.p[i].mate}, .plan = split_plan(2)});
    split_gather(w);
    give_back(w);
}

/**
 * Show a tab that is in no list as a preview over the active one.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (void)
 */
void peek_show(Win* w, Tab* t) {
    if (w->peek)
        peek_close(w);
    win_mouse_leave(w);
    if (w->closing) {
        tab_bury(t);
        return;
    }
    w->peek       = t;
    t->pale       = 1;
    w->fresh_peek = true;
    win_close_popups(w);
    w->focus = FOCUS_PAGE;
    tab_ensure(t);
    if (w->peek != t)
        return;
    if (t->page)
        PG(page_focus(t->page, w->key));
    win_update_title(w);
    win_dirty(w, DIRTY_UI | DIRTY_PAGES);
    plat_ax_changed(w);
}

/**
 * Give the input back to the active tab after a preview.
 * @param w (Win*)
 * @return (void)
 */
static void peek_leave(Win* w) {
    w->peek      = NULL;
    w->find_open = false;
    w->focus     = FOCUS_PAGE;
    win_close_popups(w);
    Tab* b = win_base(w);
    if (b && b->page && !app.in_page)
        PG(page_focus(b->page, w->key));
    win_update_title(w);
    win_dirty(w, DIRTY_UI | DIRTY_PAGES);
    plat_ax_changed(w);
}

/**
 * Close the preview, if any.
 * @param w (Win*)
 * @return (void)
 */
void peek_close(Win* w) {
    Tab* t = w->peek;
    if (!t)
        return;
    peek_leave(w);
    tab_bury(t);
}

/**
 * Turn the preview into a tab after the active one.
 * @param w (Win*)
 * @param split (bool) beside the active tab
 * @return (void)
 */
void peek_expand(Win* w, bool split) {
    Tab* t = w->peek;
    if (!t)
        return;
    if (t->page && !app.in_page)
        PG(page_focus(t->page, false));
    if (w->peek != t)
        return;
    peek_leave(w);
    if (w->closing) {
        tab_bury(t);
        return;
    }
    tab_insert(w, t, w->active + 1);
    if (!split || !panes_join(w, t))
        win_select(w, tabs_find(w, t));
    session_touch();
}
