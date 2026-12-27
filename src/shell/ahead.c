#include "shell.h"
#include "net.h"
#include "release.h"
#include "spaces.h"

/**
 * Tell whether a page in any space has the sign-ins that all share, and no lock before it: which
 * space an address from outside opens in is known only when the windows are there.
 * @return (bool)
 */
static bool spaces_alike(void) {
    for (int i = 0; i < space_count(); i++)
        if (space_jar(i) || space_shut(i))
            return false;
    return true;
}

/**
 * Get the address of the page that a saved session will show first, if it is to be loaded with the
 * sign-ins that all share and no lock is before it.
 * @param s (const Session*)
 * @param out (Buf*)
 * @return (void)
 */
static void first_of_session(const Session* s, Buf* out) {
    const SessWin* w = s->n ? &s->p[s->n - 1] : NULL;
    if (!w || !w->tabs.n)
        return;
    const SessTab* t = &w->tabs.p[CLAMP(w->active, 0, (int)w->tabs.n - 1)];
    const int space  = CLAMP(t->space, 0, space_count() - 1);
    if (!t->jar && !space_jar(space) && !space_shut(space) &&
        !space_shut(CLAMP(w->space, 0, space_count() - 1)))
        buf_puts(out, str_c(t->url));
}

/**
 * Get the address that a start with these arguments will show first; empty when none is known or
 * nothing is to be loaded unasked, or it opens in a private window, which has its own connections.
 * @param urls (const Str*) as the user wrote them
 * @param n (int)
 * @param out (Buf*)
 * @return (void)
 */
void ahead_address(const Str* urls, int n, Buf* out) {
    out->n = 0;
    if (ext_decides() || start_private)
        return;
    if (n) {
        Buf given = {0};
        file_address(urls[n - 1], &given);
        if (!spaces_alike() ||
            omni_classify(buf_str(&given), app.prof.set.engine, out) == OMNI_EMPTY)
            out->n = 0;
        buf_free(&given);
        return;
    }
    if (crash_careful() || !(app.prof.set.restore || release_restoring))
        return;
    Session s = {0};
    session_load(&app.prof, &s);
    first_of_session(&s, out);
    session_free(&s);
}

/**
 * Open the connection for the page that the first window will show. A tab that comes back shows
 * what the cache has, however old; then no server is asked.
 * @param urls (const Str*)
 * @param n (int)
 * @return (void)
 */
void ahead_connect(const Str* urls, int n) {
    Buf raw = {0}, url = {0};
    ahead_address(urls, n, &raw);
    const bool discreet = address_discreet(NULL, buf_str(&raw));
    if (discreet)
        address_tidy(buf_str(&raw), &url);
    const Str u = buf_str(discreet ? &url : &raw);
    if (str_starts(u, S("http")))
        net_preconnect(browser_net(app.b), &(NetFetch){.url      = u,
                                                       .mode     = MODE_NAVIGATE,
                                                       .cred     = CRED_INCLUDE,
                                                       .cache    = n ? CACHE_DEFAULT : CACHE_FORCE,
                                                       .dest     = S("document"),
                                                       .discreet = address_discreet(NULL, u)});
    buf_free(&raw);
    buf_free(&url);
}
