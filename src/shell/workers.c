#include "permit.h"
#include "window_priv.h"
#include <math.h>
#include <stdlib.h>

/**
 * Service host: refuse ads and trackers as in a page of the site.
 * @param ud (void*) Browser*
 * @param top (Str)
 * @param url (Str)
 * @param dest (Str)
 * @return (bool)
 */
static bool s_block(void* ud, Str top, Str url, Str dest) {
    return block_on(top) && block_wants(top, url, dest);
}

/**
 * Service host: find a tab to open another one beside, in a window of the same sign-ins, and open
 * it in front. When all windows are closed there is a new one.
 * @param ud (void*) Browser*
 * @param url (Str)
 * @return (Page*) or NULL when no tab has these sign-ins
 */
static Page* s_open(void* ud, Str url) {
    Win* front = app_front();
    for (size_t i = 0; i <= app.wins.n; i++) {
        Win* w = i ? app.wins.p[i - 1] : front;
        for (size_t k = 0; w && k < w->tabs.n; k++) {
            Tab* t = w->tabs.p[k];
            if (jar_open(t->jar) != ud)
                continue;
            Tab* n = win_open_from(w, t, url, true, (int)k + 1);
            plat_window_front(w);
            return n && jar_open(n->jar) == ud ? n->page : NULL;
        }
    }
    if (app.wins.n || ud != app.b)
        return NULL;
    Win* w = win_new(NULL, false);
    Tab* t = w ? win_open(w, url, true, -1) : NULL;
    if (t)
        plat_window_front(w);
    return t ? t->page : NULL;
}

/**
 * Service host: bring the tab of a page to the front.
 * @param ud (void*) Browser*
 * @param p (Page*)
 * @return (bool)
 */
static bool s_front(void* ud, Page* p) {
    for (size_t i = 0; i < app.wins.n; i++) {
        Win* w = app.wins.p[i];
        for (size_t k = 0; k < w->tabs.n; k++)
            if (w->tabs.p[k]->page == p) {
                win_select(w, (int)k);
                plat_window_front(w);
                return true;
            }
    }
    return false;
}

/**
 * Give the service workers of a browser what they need of the shell.
 * @param b (Browser*) or NULL
 * @return (void)
 */
void workers_host(Browser* b) {
    ServiceHooks h = {
        .ud = b, .block = s_block, .discreet = address_discreet, .open = s_open, .front = s_front};
    permit_service(&h);
    if (b)
        browser_set_service_hooks(b, &h);
}

/**
 * Let the service workers of all browsers of the App at work do what they wait for: their pages may
 * be gone, or never have been there.
 * @return (f64) when the first of them wants to go on, or INFINITY
 */
f64 workers_step(void) {
    f64 next = INFINITY;
    if (app.b)
        PG(next = browser_service_step(app.b));
    for (size_t i = 0; i < app.jars.n; i++) {
        f64 t = INFINITY;
        if (app.jars.p[i].b)
            PG(t = browser_service_step(app.jars.p[i].b));
        next = MIN(next, t);
    }
    return next;
}

/**
 * End what sites were allowed and are no longer, in all browsers of the App at work.
 * @return (void)
 */
void workers_permits(void) {
    if (app.b)
        PG(browser_service_permits(app.b));
    for (size_t i = 0; i < app.jars.n; i++)
        if (app.jars.p[i].b)
            PG(browser_service_permits(app.jars.p[i].b));
}

/**
 * Return the origin of the push service. There is none until one of our own runs, as every other
 * would learn the address of the user; a run by a script can name a test server.
 * @return (const char*)
 */
const char* push_service_url(void) { return drive_file ? getenv("DRIVE_PUSH") : NULL; }
