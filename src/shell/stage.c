#include "kit.h"
#include "window_priv.h"
#include <stdio.h>

#define AGAIN_MS 250
#define SAID_MS 4500

/**
 * Return the tab whose page is in full screen.
 * @param w (const Win*)
 * @return (Tab*) NULL when it is gone, or none is
 */
static Tab* staged(const Win* w) {
    for (size_t i = 0; w->stage.tab && i < w->tabs.n; i++)
        if (w->tabs.p[i]->id == w->stage.tab)
            return w->tabs.p[i];
    return NULL;
}

/**
 * Append which site has the screen, while that is being said: no other message takes its place, as
 * the page could have caused that to stay unknown.
 * @param w (const Win*)
 * @param out (Buf*)
 * @return (bool) false: it is not
 */
bool stage_says(const Win* w, Buf* out) {
    const Tab* t = now_ms() < w->stage.note ? staged(w) : NULL;
    if (!t)
        return false;
    const Str host = url_host_of(str_c(t->url));
    buf_printf(out, tr(STR_FMT " is in full screen. Press Escape to leave"),
               STR_ARG(host.n ? host_tail(host, 100) : tr_text(S("This page"))));
    return true;
}

/**
 * Give a page the window and the screen, and tell the user which site has them.
 * @param w (Win*)
 * @param t (Tab*) the active one
 * @return (void)
 */
static void enter(Win* w, Tab* t) {
    w->stage.tab  = t->id;
    w->stage.bare = !w->bare.on;
    if (w->stage.bare)
        fullpage_set(w, true);
    if (!w->fullscreen && !w->quick) {
        w->stage.screen = true;
        plat_fullscreen(w);
    }
    w->stage.note = now_ms() + SAID_MS;
    win_toast(w, "", 0);
    if (w->stage.bare)
        w->bare.note = w->toast.until;
}

/**
 * Take the page out of full screen because the user or the window wants to.
 * @param w (Win*)
 * @return (bool) false when none is
 */
bool stage_leave(Win* w) {
    Tab* t = staged(w);
    if (!t || app.in_page || !t->page || !page_filled(t->page))
        return false;
    PG(page_leave_fullscreen(t->page));
    stage_tick(w, now_ms());
    return true;
}

/**
 * Follow the page in front into full screen and out of it.
 * @param w (Win*)
 * @param now (f64)
 * @return (f64) when to look again
 */
f64 stage_tick(Win* w, f64 now) {
    Tab* t    = win_tab(w);
    bool here = t && t->page && page_filled(t->page);
    if (w->stage.tab && t && t->id != w->stage.tab && !app.in_page) {
        Tab* was = staged(w);
        if (was && was->page)
            PG(page_leave_fullscreen(was->page));
    }
    if (here && !w->stage.tab)
        enter(w, t);
    if (w->stage.tab && (!here || !t || t->id != w->stage.tab)) {
        w->stage.tab  = 0;
        w->stage.note = 0;
        if (w->stage.bare)
            fullpage_set(w, false);
        w->stage.bare = false;
    }
    if (!w->stage.screen || w->stage.tab)
        return INFINITY;
    if (!w->fullscreen) {
        w->stage.screen = false;
        return INFINITY;
    }
    if (now >= w->stage.again) {
        w->stage.again = now + AGAIN_MS;
        plat_fullscreen(w);
    }
    return w->stage.again;
}

/**
 * The window has left the whole screen, by its button perhaps: so does the page.
 * @param w (Win*)
 * @return (void)
 */
void stage_shrunk(Win* w) {
    if (!w->stage.screen)
        return;
    w->stage.screen = false;
    stage_leave(w);
}
