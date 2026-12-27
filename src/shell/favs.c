#include "kit.h"
#include "same.h"
#include "window_priv.h"
#include "motion.h"
#include <limits.h>
#include <stdio.h>

#define PAD 8.f
#define GAP 6.f
#define TILE (app.prof.set.compact ? 30.f : 38.f)
#define STRIP_TILE 38.f

/**
 * Return the place of the favorite that a tab stands for.
 * @param t (const Tab*)
 * @return (int) -1 for other tabs
 */
int fav_place(const Tab* t) {
    for (size_t i = 0; t->fav && i < app.prof.set.favs.n; i++)
        if (app.prof.set.favs.p[i].id == t->fav)
            return (int)i;
    return -1;
}

/**
 * Append a favorite to the settings, unless there is no room or it is there already.
 * @param s (Settings*)
 * @param url (Str)
 * @param title (Str)
 * @param jar (int) its sign-ins, -1 for those of the space on show
 * @return (Fav*) or NULL
 */
Fav* fav_push(Settings* s, Str url, Str title, int jar) {
    static int ids;
    for (size_t i = 0; i < s->favs.n; i++)
        if (str_eq(str_c(s->favs.p[i].url), url) && s->favs.p[i].jar == jar)
            return NULL;
    if (s->favs.n >= FAV_MAX || !is_web_url(url) || url.n > 100000)
        return NULL;
    vec_push(&s->favs, (Fav){.id    = ++ids,
                             .url   = str_dupz(url),
                             .title = str_dupz(str_sub(title, 0, 1000)),
                             .jar   = jar});
    return &vec_last(&s->favs);
}

/**
 * Take a favorite off the list.
 * @param s (Settings*)
 * @param i (int)
 * @return (void)
 */
void fav_cut(Settings* s, int i) {
    free(s->favs.p[i].url);
    free(s->favs.p[i].title);
    vec_remove(&s->favs, (size_t)i);
}

/**
 * Save the list and bring all windows up to date.
 * @return (void)
 */
static void changed(void) {
    profile_save_settings(&app.prof);
    favs_fit();
    session_touch();
}

/**
 * Count the tabs that stand for favorites, which come first in a window.
 * @param w (const Win*)
 * @param shown (bool) only those with the sign-ins of the space on show, or fixed ones
 * @return (int)
 */
int favs_count(const Win* w, bool shown) {
    int n = 0;
    for (size_t i = 0; i < w->tabs.n && w->tabs.p[i]->fav; i++)
        n += !shown || tab_shown(w, w->tabs.p[i]);
    return n;
}

/**
 * Find the tab of a favorite with some sign-ins.
 * @param w (const Win*)
 * @param id (int) Fav.id
 * @param jar (int)
 * @return (Tab*) or NULL
 */
static Tab* twin(const Win* w, int id, int jar) {
    for (size_t i = 0; i < w->tabs.n; i++)
        if (w->tabs.p[i]->fav == id && w->tabs.p[i]->jar == jar)
            return w->tabs.p[i];
    return NULL;
}

/**
 * Make a tab without a page for a favorite.
 * @param w (Win*)
 * @param f (const Fav*)
 * @param jar (int)
 * @return (Tab*)
 */
static Tab* twin_new(Win* w, const Fav* f, int jar) {
    Tab* t    = tab_make(w, str_c(f->url), str_c(f->title));
    t->fresh  = false;
    t->fav    = f->id;
    t->pinned = true;
    t->home   = str_dupz(str_c(f->url));
    set_z(&t->home_title, str_c(f->title));
    t->space  = -1;
    t->jar    = jar;
    t->seen   = 1;
    t->behind = true;
    return t;
}

/**
 * Make an ordinary tab of one that stands for a favorite, in a space that has its sign-ins.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (void)
 */
static void release(Win* w, Tab* t) {
    t->fav    = 0;
    t->pinned = false;
    t->space  = w->space;
    for (int i = 0; i < space_count() && space_jar(t->space) != t->jar; i++)
        if (space_jar(i) == t->jar)
            t->space = i;
    if (w->cover && t == win_behind(w))
        t->space = w->space;
    t->jar_own = t->jar != space_jar(t->space);
    app.fit_due |= t->jar_own;
    free(t->home);
    t->home = NULL;
    set_z(&t->home_title, S(""));
    if (t == win_base(w) && t->space != w->space) {
        w->space = t->space;
        plat_backdrop(w);
    }
}

/**
 * Give the page of a favorite an ordinary tab, as when it comes into a view with other pages. The
 * favorite keeps its place, without a page.
 * @param t (Tab*)
 * @return (void)
 */
void fav_part(Tab* t) {
    int i = fav_place(t);
    if (i < 0)
        return;
    Win* w        = t->win;
    Tab* next     = twin_new(w, &app.prof.set.favs.p[i], t->jar);
    next->jar_own = t->jar_own;
    size_t at = (size_t)tabs_find(w, t), end = at;
    Tab* active   = win_behind(w);
    w->tabs.p[at] = next;
    while (end < w->tabs.n && w->tabs.p[end]->pinned)
        end++;
    vec_insert(&w->tabs, end, t);
    w->active = tabs_find(w, active);
    release(w, t);
    win_dirty(w, DIRTY_UI);
    session_touch();
}

typedef VEC(Tab*) Tabs;

/**
 * List the tabs that a window needs for the favorites, making those that are missing.
 * @param w (Win*)
 * @param out (Tabs*)
 * @return (void)
 */
static void wanted(Win* w, Tabs* out) {
    int jars[SPACE_MAX], n = jars_list(jars);
    for (size_t i = 0; i < app.prof.set.favs.n; i++) {
        Fav* f = &app.prof.set.favs.p[i];
        if (f->jar >= 0 && !jar_used(f->jar))
            f->jar = -1;
        for (int k = 0; k < (f->jar < 0 ? n : 1); k++) {
            int jar    = f->jar < 0 ? jars[k] : f->jar;
            Tab* t     = twin(w, f->id, jar);
            t          = t ? t : twin_new(w, f, jar);
            t->jar_own = f->jar >= 0;
            vec_push(out, t);
        }
    }
}

/**
 * Give a window the tabs that the favorites need, before the pinned and the other ones. A page of
 * a favorite that is gone goes on in an ordinary tab.
 * @param w (Win*) with tabs
 * @return (void)
 */
static void fit(Win* w) {
    Tabs all = {0}, rest = {0};
    Tab* active = w->tabs.p[w->active];
    wanted(w, &all);
    size_t nfavs = all.n;
    for (int pinned = 1; pinned >= 0; pinned--)
        for (size_t i = 0; i < w->tabs.n; i++) {
            Tab* t    = w->tabs.p[i];
            bool kept = false;
            for (size_t k = 0; t->fav && k < nfavs && !kept; k++)
                kept = all.p[k] == t;
            if (kept || (t->fav ? pinned : t->pinned != pinned))
                continue;
            if (t->fav && !t->page && !t->memo && t != active) {
                tab_bury(t);
                continue;
            }
            if (t->fav)
                release(w, t);
            vec_push(&rest, t);
        }
    for (size_t i = 0; i < rest.n; i++)
        vec_push(&all, rest.p[i]);
    w->tabs.n = 0;
    for (size_t i = 0; i < all.n; i++)
        vec_push(&w->tabs, all.p[i]);
    vec_free(&all);
    vec_free(&rest);
    w->active  = MAX(0, tabs_find(w, active));
    w->drag.on = w->drag.on && tabs_find(w, w->drag.tab) >= 0;
    w->press = w->hover = (HitId){0, 0};
    win_dirty(w, DIRTY_UI);
    Tab* here = w->tabs.p[w->active];
    if (here->fav && !w->cover && !tab_shown(w, here))
        win_select(w, tabs_find(w, twin(w, here->fav, space_jar(w->space))));
}

/**
 * Bring the tabs of all windows in line with the list of favorites and the sign-ins of the spaces.
 * @return (void)
 */
void favs_fit(void) {
    for (size_t i = 0; i < app.wins.n && !app.prof.incognito; i++) {
        Win* w = app.wins.p[i];
        if (w->tabs.n && !w->quick && (app.prof.set.favs.n || w->tabs.p[0]->fav))
            fit(w);
    }
}

/**
 * Tell whether a tab can become a favorite.
 * @param t (const Tab*)
 * @return (bool)
 */
bool fav_can(const Tab* t) {
    return !t->fav && t->win && !app.prof.incognito && app.prof.set.favs.n < FAV_MAX &&
           is_web_url(str_c(t->home ? t->home : t->url));
}

/**
 * Make a tab a favorite; it keeps its page. A pinned one keeps the address it returns to.
 * @param t (Tab*)
 * @param at (int) its place, a large number for the last one
 * @return (bool)
 */
bool fav_add(Tab* t, int at) {
    if (!fav_can(t))
        return false;
    t = same_take(t->win, t);
    if (!t)
        return false;
    int jar = t->jar_own ? t->jar : -1;
    if (!t->home && !t->failed)
        set_z(&t->home_title, str_c(t->title));
    const Str title = t->home_title && *t->home_title ? str_c(t->home_title) : tab_called(t);
    const Fav* in   = fav_push(&app.prof.set, str_c(t->home ? t->home : t->url), title, jar);
    if (!in) {
        win_toast(t->win, "This is a favorite already", 0);
        return false;
    }
    same_closed(t);
    split_end(t);
    t->view = 0;
    folder_leave(t);
    if (!t->home)
        t->home = str_dupz(str_c(t->url));
    t->fav    = in->id;
    t->pinned = true;
    t->space  = -1;
    Fav f     = vec_pop(&app.prof.set.favs);
    vec_insert(&app.prof.set.favs, (size_t)CLAMP(at, 0, (int)app.prof.set.favs.n), f);
    changed();
    return true;
}

/**
 * Take the favorite of a tab off the list. Open pages of it stay, in ordinary tabs.
 * @param t (Tab*)
 * @return (void)
 */
void fav_remove(Tab* t) {
    int i = fav_place(t);
    if (i < 0)
        return;
    fav_cut(&app.prof.set, i);
    changed();
}

/**
 * Take the favorite of a tab off the list and keep this tab in the space on show.
 * @param t (Tab*)
 * @param pin (bool) as a pinned one
 * @return (void)
 */
void fav_leave(Tab* t, bool pin) {
    int i  = fav_place(t);
    Win* w = t->win;
    if (i < 0 || !w)
        return;
    t->fav     = 0;
    t->space   = w->space;
    t->jar_own = t->jar != space_jar(t->space);
    tabs_place(w, t, pin, pin ? INT_MAX : 0);
    fav_cut(&app.prof.set, i);
    changed();
}

/**
 * Give a favorite another place in the grid.
 * @param t (Tab*) that stands for it
 * @param to (int) clamped
 * @return (void)
 */
void fav_move(Tab* t, int to) {
    int i = fav_place(t);
    to    = CLAMP(to, 0, (int)app.prof.set.favs.n - 1);
    if (i < 0 || i == to)
        return;
    Fav f = app.prof.set.favs.p[i];
    vec_remove(&app.prof.set.favs, (size_t)i);
    vec_insert(&app.prof.set.favs, (size_t)to, f);
    favs_fit();
}

/**
 * Tell or do whether a favorite moves by one place, as by keyboard.
 * @param t (Tab*)
 * @param by (int) 1 or -1
 * @param go (bool) do it
 * @return (bool) false at the end of the list
 */
bool fav_step(Tab* t, int by, bool go) {
    int to = fav_place(t) + by;
    if (to < 0 || to >= (int)app.prof.set.favs.n)
        return false;
    if (go) {
        fav_move(t, to);
        changed();
        access_say(t->win, tr("Moved to place %d of %d"), to + 1, (int)app.prof.set.favs.n);
    }
    return true;
}

/**
 * Fix the sign-ins that a favorite opens with. Its open page loads again with them.
 * @param t (Tab*)
 * @param jar (int) -1: those of the space on show
 * @return (void)
 */
static void fav_set_jar(Tab* t, int jar) {
    int i  = fav_place(t);
    Win* w = t->win;
    if (i < 0 || app.prof.set.favs.p[i].jar == jar || !tab_may_leave(t) || t->win != w)
        return;
    int to                     = jar < 0 ? space_jar(w->space) : jar;
    bool had                   = t->page || t->memo;
    Tab* other                 = t->jar == to ? NULL : twin(w, t->fav, to);
    app.prof.set.favs.p[i].jar = jar;
    if (other) {
        other->jar_own = jar >= 0;
        if (t == win_base(w))
            win_select(w, tabs_find(w, other));
        tab_unload(t);
    } else if (t->jar != to && had) {
        tab_set_jar(t, to);
        win_toast(w, "The page loads again, with the other sign-ins", 0);
    }
    changed();
}

enum { M_DUP = 1, M_BESIDE, M_RELOAD, M_SLEEP, M_CLOSE, M_PIN, M_REMOVE, M_FOLLOW, M_JAR = 100 };

/**
 * Do what was chosen in the menu of a favorite.
 * @param w (Win*)
 * @param t (Tab*)
 * @param r (int)
 * @param jars (const int*) that the menu listed
 * @return (void)
 */
static void jar_choice(Win* w, Tab* t, int r, const int* jars) {
    int i = tabs_find(w, t);
    if (i < 0)
        return;
    if (r == M_DUP)
        win_open_from(w, t, str_c(t->url), true, -1);
    else if (r == M_BESIDE)
        panes_join(w, t);
    else if (r == M_RELOAD)
        tab_reload(t);
    else if (r == M_SLEEP && tab_may_sleep(t))
        tab_sleep(t);
    else if (r == M_SLEEP)
        win_toast(w, "This tab is in use and stays awake", 0);
    else if (r == M_CLOSE)
        win_press(w, (HitId){H_TAB_CLOSE, i});
    else if (r == M_PIN)
        fav_leave(t, true);
    else if (r == M_REMOVE)
        fav_remove(t);
    else if (r == M_FOLLOW || r >= M_JAR)
        fav_set_jar(t, r == M_FOLLOW ? -1 : jars[r - M_JAR]);
}

/**
 * Open the menu of a favorite.
 * @param w (Win*)
 * @param i (int) index of its tab
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void fav_menu(Win* w, int i, f32 x, f32 y) {
    Tab* t = w->tabs.p[i];
    int jars[SPACE_MAX], njars = jars_list(jars), n = 0, at = fav_place(t);
    int fixed            = at < 0 ? -1 : app.prof.set.favs.p[at].jar;
    Buf names[SPACE_MAX] = {0};
    MenuItem it[SPACE_MAX + 14];
    it[n++] = (MenuItem){"Duplicate", M_DUP, false, false};
    it[n++] = (MenuItem){"Open Beside This Page", M_BESIDE, i == w->active, false};
    it[n++] = (MenuItem){"Reload", M_RELOAD, false, false};
    it[n++] = (MenuItem){"Put to Sleep", M_SLEEP, !t->page || win_layer(t) != L__N, false};
    it[n++] = (MenuItem){"Close Tab", M_CLOSE, tab_off(t), false};
    it[n++] = (MenuItem){0};
    if (njars > 1) {
        it[n++] = (MenuItem){"With the Sign-ins of the Space on Show", M_FOLLOW, false, fixed < 0};
        for (int k = 0; k < njars; k++) {
            buf_puts(&names[k], tr_text(S("Always with the Sign-ins of ")));
            jar_names(jars[k], -1, &names[k]);
            buf_putc(&names[k], 0);
            it[n++] = (MenuItem){names[k].p, M_JAR + k, false, fixed == jars[k]};
        }
        it[n++] = (MenuItem){0};
    }
    it[n++] = (MenuItem){"Pin in This Space Only", M_PIN, false, false};
    it[n++] = (MenuItem){"Remove from Favorites", M_REMOVE, false, false};
    int id = t->id, r = plat_menu(w, x, y, it, n);
    for (int k = 0; k < SPACE_MAX; k++)
        buf_free(&names[k]);
    for (size_t k = 0; r && k < w->tabs.n; k++)
        if (w->tabs.p[k]->id == id) {
            jar_choice(w, w->tabs.p[k], r, jars);
            return;
        }
}

/**
 * Append whose sign-ins a favorite always opens with, when the user has fixed that.
 * @param t (const Tab*)
 * @param b (Buf*)
 * @return (void)
 */
void fav_note(const Tab* t, Buf* b) {
    if (!t->fav || !t->jar_own)
        return;
    buf_puts(b, tr_text(S(", with the sign-ins of ")));
    jar_names(t->jar, -1, b);
}

/**
 * Return how many columns the grid has.
 * @param n (int) favorites
 * @return (int)
 */
static int columns(int n) { return n <= 3 || n == 5 || n == 6 || n == 9 ? 3 : 4; }

/**
 * Tell whether something that is being dragged could become the first favorite: it is held over
 * the address, as the place of the first pinned tab is easily overshot.
 * @param w (const Win*)
 * @return (bool)
 */
static bool invites(const Win* w) {
    return w->drag.on && w->drag.moved && !app.prof.set.favs.n && w->drag.y > w->g.pill.y &&
           w->drag.y < w->g.pill.y + w->g.pill.h - 8 && w->drag.x < w->g.side.w &&
           fav_can(w->drag.tab) && !w->drag.tab->split;
}

/**
 * Place the grid below the address, and the tabs that are not in it nowhere.
 * @param w (Win*)
 * @param g (Geom*)
 * @param y (f32)
 * @return (f32) where the next part begins
 */
f32 favs_layout(Win* w, Geom* g, f32 y) {
    int n = favs_count(w, true), cols = columns(n), k = 0;
    f32 cw  = (g->side.w - 2 * PAD - GAP * (f32)(cols - 1)) / (f32)cols;
    g->favs = (Rect){0};
    for (size_t i = 0; i < w->tabs.n && w->tabs.p[i]->fav; i++) {
        Tab* t = w->tabs.p[i];
        t->tw  = tab_shown(w, t) ? cw : 0;
        if (!(t->tw > 0))
            continue;
        t->tx = PAD + (f32)(k % cols) * (cw + GAP);
        t->ty = y + (f32)(k / cols) * (TILE + GAP);
        k++;
    }
    if (!n)
        return y;
    f32 h   = (f32)((n + cols - 1) / cols) * (TILE + GAP) - GAP;
    g->favs = (Rect){g->side.x + PAD, y, g->side.w - 2 * PAD, h};
    return y + h + 8;
}

/**
 * Return where the icon of a favorite is drawn now.
 * @param w (const Win*)
 * @param i (int) index of its tab
 * @return (Rect)
 */
Rect fav_rect(const Win* w, int i) {
    const Tab* t = w->tabs.p[i];
    return (Rect){w->g.side.x + t->vx, t->vy, t->vw, TILE};
}

/**
 * Return the favorite at a point of the sidebar.
 * @param w (const Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (HitId) kind H_NONE: none
 */
HitId favs_hit(const Win* w, f32 x, f32 y) {
    for (int i = 0; i < (int)w->tabs.n && w->tabs.p[i]->fav; i++)
        if (w->tabs.p[i]->tw > 0 && in(grow(fav_rect(w, i), 1), x, y))
            return (HitId){H_TAB, i};
    return (HitId){0, 0};
}

/**
 * Append the favorites on show.
 * @param w (const Win*)
 * @param out (HitIds*)
 * @return (void)
 */
void favs_rows(const Win* w, HitIds* out) {
    for (int i = 0; i < (int)w->tabs.n && w->tabs.p[i]->fav; i++)
        if (tab_shown(w, w->tabs.p[i]))
            vec_push(out, (HitId){H_TAB, i});
}

/**
 * Return how far the arrow keys go from a favorite in the grid.
 * @param w (const Win*)
 * @param i (int) index of its tab
 * @param along (bool) up and down
 * @param by (int) 1 or -1
 * @return (int) rows of the sidebar to step over, counting every favorite as one
 */
int fav_arrow(const Win* w, int i, bool along, int by) {
    int n = favs_count(w, true), cols = columns(n), at = 0;
    for (int k = 0; k < i; k++)
        at += tab_shown(w, w->tabs.p[k]);
    if (!along)
        return by < 0 ? (at ? -1 : 0) : at + 1 < n;
    if (by < 0)
        return at >= cols ? -cols : 0;
    return at + cols < n ? cols : n - at;
}

/**
 * Return the place in the list that a point stands for.
 * @param w (const Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (int) -1 when it is not over the favorites
 */
static int slot_at(const Win* w, f32 x, f32 y) {
    const Geom* g = &w->g;
    int n = favs_count(w, true), cols = columns(n);
    if (!win_side(w)) {
        f32 step = STRIP_TILE + TAB_GAP, at = (x - g->tabs_x + w->tab_scroll) / step;
        return n && at < (f32)n + .3f && y < g->strip_h ? CLAMP((int)floorf(at), 0, n) : -1;
    }
    if (!n)
        return invites(w) ? 0 : -1;
    if (y > g->favs.y + g->favs.h + 2 || x > g->side.x + g->side.w)
        return -1;
    int col = CLAMP((int)floorf((x - g->favs.x) / (g->favs.w / (f32)cols)), 0, cols - 1);
    int row = MAX(0, (int)floorf((y - g->favs.y) / (TILE + GAP)));
    return MIN(row * cols + col, n);
}

/**
 * Follow a drag: a favorite takes the place that the pointer is over; another tab will become one
 * when it is let go here.
 * @param w (Win*)
 * @param t (Tab*) being dragged
 * @param x (f32)
 * @param y (f32)
 * @return (bool) false: this drag is about the tabs below
 */
bool fav_drag(Win* w, Tab* t, f32 x, f32 y) {
    int at      = slot_at(w, x, y);
    w->drag.fav = 0;
    if (t->fav) {
        if (at >= 0)
            fav_move(t, at);
        w->hover = (HitId){H_TAB, tabs_find(w, t)};
        return true;
    }
    if (at < 0 || t->split || !fav_can(t))
        return false;
    w->drag.fav = at + 1;
    return true;
}

/**
 * End a drag over the favorites, or one that takes a favorite to the tabs below.
 * @param w (Win*)
 * @param t (Tab*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool) false: t, which may have been a favorite until now, belongs where the pointer is
 */
bool fav_drop(Win* w, Tab* t, f32 x, f32 y) {
    int at      = w->drag.fav;
    w->drag.fav = 0;
    if (at && !t->fav) {
        fav_add(t, at - 1);
        return true;
    }
    if (!t->fav)
        return true;
    if (slot_at(w, x, y) >= 0 || (!win_side(w) && y > w->g.strip_h)) {
        profile_save_settings(&app.prof);
        session_touch();
        return true;
    }
    fav_leave(t, false);
    return false;
}

/**
 * Draw the icon of a favorite on its ground.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int) index of its tab
 * @param now (f64)
 * @return (void)
 */
static void paint_tile(Win* w, Canvas* c, const Theme* t, int i, f64 now) {
    Tab* tab    = w->tabs.p[i];
    Rect r      = fav_rect(w, i);
    bool lifted = w->drag.on && w->drag.moved && w->drag.tab == tab, on = i == w->active;
    f32 px = 1 / w->dpr;
    if (on || lifted) {
        ui_shadow(c, r, 9, lifted ? 3 : .5f, lifted ? 6 : 1.2f,
                  col_a(t->shadow, lifted ? .9f : .45f));
        ui_rrect(c, r, 9, t->tab);
        ui_border(c, grow(r, t->dark ? 0 : px), 9, px, t->tab_edge);
    } else {
        ui_rrect(c, r, 9, pill_color(t));
        ui_rrect(c, r, 9, col_a(t->hover, (t->dark ? .6f : .4f) * glow_of(w, H_TAB, i)));
        if (win_layer(tab) != L__N)
            ui_rrect(c, r, 9, col_a(t->tab, .5f));
        if (app.more_contrast)
            ui_border(c, r, 9, px, t->field_edge);
    }
    paint_tab_icon(c, t, tab, r.x + r.w / 2, r.y + r.h / 2, now);
    if (tab->jar_own) {
        int k = 0;
        while (k + 1 < space_count() && space_jar(k) != tab->jar)
            k++;
        Color ground = color_over(theme_ground(t, r.y), on ? t->tab : pill_color(t));
        ui_rrect(c, (Rect){r.x + r.w - 11, r.y + 6, 5, 5}, 2.5f,
                 color_fit(space_color(space_tint(k)), &ground, 1, 3.1f));
    }
}

/**
 * Draw the grid, and where a dragged tab would go.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param now (f64)
 * @return (void)
 */
void favs_paint(Win* w, Canvas* c, const Theme* t, f64 now) {
    const Geom* g     = &w->g;
    const Tab* lifted = w->drag.on && w->drag.moved ? w->drag.tab : NULL;
    for (int i = 0; i < (int)w->tabs.n && w->tabs.p[i]->fav; i++)
        if (w->tabs.p[i]->tw > 0 && w->tabs.p[i] != lifted)
            paint_tile(w, c, t, i, now);
    if (w->drag.on && w->drag.moved && w->drag.fav) {
        if (rect_empty(g->favs)) {
            Rect z = {g->side.x + PAD, g->pill.y + g->pill.h + 6, g->side.w - 2 * PAD, 34};
            theme_fill(c, t, grow(z, 3));
            ui_rrect(c, z, 9, pill_color(t));
            ui_border(c, z, 9, 1.5f, t->accent);
            ui_text(c, z, S("Drop here for every space"), T_SMALL, t->text, TX_CENTER);
        } else
            ui_border(c, grow(g->favs, 3), 11, 1.5f, t->accent);
    }
}

/**
 * Draw the favorite that is being dragged, over everything else.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param now (f64)
 * @return (void)
 */
void favs_paint_lifted(Win* w, Canvas* c, const Theme* t, f64 now) {
    if (w->drag.on && w->drag.moved && w->drag.tab->fav)
        paint_tile(w, c, t, tabs_find(w, w->drag.tab), now);
}
