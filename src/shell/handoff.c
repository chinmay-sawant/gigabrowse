#include "window_priv.h"

static char* told;

/**
 * Write the address of the page in front, if other devices may have it.
 * @param out (Buf*)
 * @return (bool)
 */
bool handoff_page(Buf* out) {
    const App* a = app_ahead();
    const Win* w = a->front ? a->front : a->wins.n ? vec_last(&a->wins) : NULL;
    if (a->prof.incognito || !app_home()->prof.set.handoff || !w || w->closing || !w->tabs.n)
        return false;
    const Tab* t = win_tab((Win*)w);
    Url u;
    if (!t || tab_quiet(t) || !t->url || !url_parse(str_c(t->url), NULL, &u))
        return false;
    const bool may = url_of_web(u.href) && !u.username.n && !u.password.n;
    if (may)
        buf_puts(out, u.href);
    url_free(&u);
    return may;
}

/**
 * Tell the system when another page is in front, or none that it may know of.
 * @return (void)
 */
void handoff_look(void) {
    Buf b          = {0};
    const bool any = handoff_page(&b);
    if (any ? !told || !str_eq(buf_str(&b), str_c(told)) : told != NULL) {
        free(told);
        told = any ? str_dupz(buf_str(&b)) : NULL;
        plat_handoff(told);
    }
    buf_free(&b);
}
