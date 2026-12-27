#include "dev.h"
#include "pages_priv.h"
#include "power.h"
#include "same.h"
#include "window_priv.h"
#include <math.h>
#include <stdio.h>

#define MINUTE 6e4
#define PRESSED_MS (5 * MINUTE)
#define SPARED_MS (10 * MINUTE)
#define AGAIN_MS (10 * MINUTE)
#define TRAIL_MAX 10
#define TRAIL_URL_MAX 8000

/**
 * Tell a page whether its tab is on screen, if that has changed. Its scripts run: not while a frame
 * is painted.
 * @param t (Tab*)
 * @return (void)
 */
void tab_see(Tab* t) {
    bool on = win_layer(t) != L__N || dev_drives(t);
    t->drowsy &= !on;
    if (!t->page || t->shown == on || app.in_page)
        return;
    t->shown  = on;
    Page* web = tab_web_page(t);
    if (web != t->page)
        PG(page_show(t->page, on));
    PG(page_show(web, on));
}

/**
 * Tell whether the tabs of a site are never put to sleep.
 * @param url (Str) of one of its pages
 * @return (bool)
 */
bool sleep_never(Str url) {
    Str host = url_host_of(url);
    return host.n && map_has(&app.prof.set.awake, host);
}

/**
 * Keep the tabs of a site awake from now on, or no longer.
 * @param url (Str) of one of its pages
 * @param on (bool)
 * @return (void)
 */
void sleep_set_never(Str url, bool on) {
    Str host = url_host_of(url);
    if (!host.n)
        return;
    if (on)
        map_set(&app.prof.set.awake, host, (void*)1);
    else
        map_del(&app.prof.set.awake, host);
    app.sleep_due = 0;
    profile_save_settings(&app.prof);
}

/**
 * Tell whether a download that a tab has started is under way.
 * @param t (const Tab*)
 * @return (bool)
 */
static bool downloads(const Tab* t) {
    for (size_t i = 0; i < app.prof.dls.n; i++)
        if (app.prof.dls.p[i]->tab == t->id && app.prof.dls.p[i]->state == DL_ACTIVE)
            return true;
    return false;
}

/**
 * Tell whether one of our own pages still offers to bring back what was removed there.
 * @param t (const Tab*)
 * @return (bool)
 */
static bool can_undo(const Tab* t) {
    return str_starts(str_c(t->url), S("about:")) && library_undo(t->page) != NULL;
}

/**
 * Tell whether a tab is out of sight and does nothing that would end with its page.
 * @param t (Tab*)
 * @return (bool)
 */
static bool idle(Tab* t) {
    if (!t->win || app.in_page || t->print || win_layer(t) != L__N || t->pending || t->leaving ||
        t->addr_dirty || t->src_req || player_live(t) || downloads(t) || dev_holds(t))
        return false;
    bool ok = true;
    if (t->page && can_undo(t))
        return false;
    if (t->page)
        PG(ok = page_may_sleep(tab_web_page(t)));
    return ok && t->win;
}

/**
 * Tell whether a tab and all others in its view, awake or not, can be closed without anybody
 * asking: a sleeping one can still hold what the user has typed, and one behind a lock is the one
 * that its window shows next.
 * @param t (Tab*)
 * @return (bool)
 */
bool tab_may_go(Tab* t) {
    for (int i = 0; i < split_count(t); i++) {
        Tab* m = same_home(split_tab(t, i));
        if (!idle(m) || m == win_behind(m->win) || page_state_typed(m->memo) ||
            (m->page && page_typed(tab_web_page(m))))
            return false;
    }
    return true;
}

/**
 * Tell whether a tab and all others in its view can go to sleep now and lose nothing.
 * @param t (Tab*)
 * @return (bool)
 */
bool tab_may_sleep(Tab* t) {
    bool any = false;
    for (int i = 0; i < split_count(t); i++) {
        Tab* m = split_tab(t, i);
        if (m->page && (sleep_never(str_c(m->url)) || !idle(m)))
            return false;
        any |= m->page != NULL;
    }
    return any;
}

/**
 * Free the page of a tab that may sleep. One in the reader has its page there again first, at the
 * same place of the text, and returns to the reader when it wakes up.
 * @param t (Tab*)
 * @return (void)
 */
static void put_to_sleep(Tab* t) {
    if (t->reader) {
        reader_close(t);
        t->read_again = true;
        if (!tab_may_sleep(t))
            return;
    }
    t->article_doc = NULL;
    t->counted     = 0;
    player_gone(t);
    PG(t->memo = page_sleep(t->page));
    t->page    = NULL;
    t->loading = t->drowsy = false;
    t->bar = t->bar_a = 0;
    set_z(&t->status, S(""));
    app.trim_due = now_ms() + 700;
    session_touch();
    win_dirty(t->win, DIRTY(L_CHROME));
}

/**
 * Free the pages of a view that may sleep.
 * @param t (Tab*) one of its tabs
 * @return (void)
 */
void tab_sleep(Tab* t) {
    for (int i = 0; i < split_count(t); i++)
        if (split_tab(t, i)->page)
            put_to_sleep(split_tab(t, i));
}

/**
 * Have every tab of a window sleep that is not on screen, and say how many that are.
 * @param w (Win*)
 * @return (void)
 */
void sleep_others(Win* w) {
    int n = 0, up = 0;
    for (size_t i = 0; i < w->tabs.n; i++) {
        Tab* t = w->tabs.p[i];
        t      = t->away == AWAY_AWAKE ? same_take(w, t) : t;
        if (!t || !t->page || win_layer(t) != L__N)
            continue;
        t->drowsy = tab_may_sleep(t);
        n += t->drowsy;
        up += !t->drowsy;
    }
    app.sleep_due = 0;
    char m[200], more[96] = "";
    snprintf(m, sizeof m, "%s", tr("The other tabs are in use and stay awake"));
    if (up)
        snprintf(more, sizeof more, up == 1 ? tr(", one is in use") : tr(", %d are in use"), up);
    if (n == 1)
        snprintf(m, sizeof m, tr("Put one tab to sleep%s"), more);
    else if (n)
        snprintf(m, sizeof m, tr("Put %d tabs to sleep%s"), n, more);
    win_toast(w, m, 0);
}

/**
 * Tell whether a window has a tab with a page that is not on screen.
 * @param w (const Win*)
 * @return (bool)
 */
bool sleep_has_others(const Win* w) {
    for (size_t i = 0; i < w->tabs.n; i++)
        if (tab_awake(w->tabs.p[i]) && w->tabs.p[i]->away != AWAY_SHOWN &&
            win_layer(w->tabs.p[i]) == L__N)
            return true;
    return false;
}

/**
 * The system is short of memory: have the tabs sleep that were not seen for minutes, or all.
 * @param level (int) 1: soon, 2: at once
 * @return (void)
 */
void sleep_pressure(int level) {
    app.pressure  = MAX(app.pressure, level);
    app.sleep_due = 0;
    app.trim_due  = now_ms();
    plat_wake();
}

/**
 * Return how long a tab may be out of sight before it sleeps.
 * @return (f64) ms, INFINITY when tabs do not sleep
 */
static f64 patience(void) {
    static const f64 set[] = {INFINITY, 30 * MINUTE, 120 * MINUTE};
    f64 ms                 = set[MIN(app.prof.set.sleep, 2)];
    if (ms != INFINITY && power_saving())
        ms = SPARED_MS;
    if (!app.pressure || ms == INFINITY)
        return ms;
    return app.pressure > 1 ? 0 : PRESSED_MS;
}

/**
 * Put the first tab to sleep that was out of sight for long enough. One at a time: freeing a large
 * page takes a while.
 * @param now (f64) now_ms()
 * @return (f64) when to call again
 */
f64 sleep_run(f64 now) {
    if (now < app.sleep_due)
        return app.sleep_due;
    f64 wall = wall_ms(), wait = patience(), next = AGAIN_MS;
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++) {
            Tab* t = app.wins.p[i]->tabs.p[k];
            if (!t->page || win_layer(t) != L__N)
                continue;
            f64 left  = t->drowsy ? 0 : MAX(t->seen + wait, t->awake_till) - wall;
            t->drowsy = false;
            if (left <= 0 && tab_may_sleep(t)) {
                tab_sleep(t);
                return now;
            }
            if (left <= 0) {
                t->awake_till = wall + AGAIN_MS;
                left          = AGAIN_MS;
            }
            next = MIN(next, left);
        }
    app.pressure         = 0;
    return app.sleep_due = now + MAX(next, 1000);
}

/**
 * Copy the history of a tab, awake or asleep, for the session file.
 * @param t (const Tab*)
 * @param out (SessTab*)
 * @return (void)
 */
void sleep_trail(const Tab* t, SessTab* out) {
    PageStop s[TRAIL_MAX];
    int at = -1, n = 0;
    if (t->page)
        PG(n = page_trail(tab_web_page(t), s, TRAIL_MAX, &at));
    else if (t->memo)
        n = page_state_trail(t->memo, s, TRAIL_MAX, &at);
    if (at < 0 || !str_eq(s[at].url, str_c(t->url)))
        return;
    for (int i = 0; i < n; i++) {
        if (s[i].url.n > TRAIL_URL_MAX)
            continue;
        if (i == at)
            out->at = (int)out->trail.n;
        vec_push(&out->trail, ((PageStop){str_c(str_dupz(s[i].url)), s[i].x, s[i].y}));
    }
}

/**
 * Free the history that sleep_trail() copied.
 * @param t (SessTab*)
 * @return (void)
 */
void sleep_trail_free(SessTab* t) {
    for (size_t i = 0; i < t->trail.n; i++)
        free((char*)t->trail.p[i].url.p);
    vec_free(&t->trail);
}

/**
 * Give a tab that was made from the session file, or was closed, the history it had, as if it was
 * asleep since then.
 * @param t (Tab*)
 * @param from (const SessTab*)
 * @return (void)
 */
void sleep_restore(Tab* t, const SessTab* from) {
    if (from->at >= 0 && (size_t)from->at < from->trail.n &&
        str_eq(from->trail.p[from->at].url, str_c(t->url)))
        t->memo = page_state_new(jar_open(t->jar), from->trail.p, (int)from->trail.n, from->at);
}
