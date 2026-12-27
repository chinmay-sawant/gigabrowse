#include "internal.h"

/**
 * Tell whether the host wants a page to tell others no more than it must.
 * @param p (const Page*)
 * @param address (Str) of the document p shows or goes to; for a frame that of the tab counts
 * @return (bool)
 */
bool page_discreet(const Page* p, Str address) {
    const Page* top = p;
    while (top->parent)
        top = top->parent;
    return top->h.discreet && top->h.discreet(top->h.ud, p->parent ? top->v->url.href : address);
}

/**
 * Tell whether a document belongs to another site than a URL.
 * @param v (const View*)
 * @param url (Str)
 * @return (bool) true for a document without a site
 */
bool view_foreign(const View* v, Str url) {
    Url own, to;
    if (!url_parse(v->site->ser, NULL, &own))
        return true;
    bool foreign = false;
    if (url_parse(url, NULL, &to)) {
        foreign = !url_near(&own, &to);
        url_free(&to);
    }
    url_free(&own);
    return foreign;
}

/**
 * Tell whether a request that only reports something (a beacon, a keepalive fetch) is kept from its
 * receiver: another site gets none. The page is told that it went out.
 * @param p (Page*)
 * @param url (Str)
 * @param beacon (bool) the answer is of no use to anyone, so what a frame of another site tells its
 * own is kept back too
 * @return (bool)
 */
bool page_withholds(Page* p, Str url, bool beacon) {
    if (!p || p->dead || !page_discreet(p, p->v->url.href))
        return false;
    const Page* top = p;
    while (beacon && top->parent)
        top = top->parent;
    return view_foreign(p->v, url) || view_foreign(top->v, url);
}

/**
 * Tell whether two addresses are the same apart from the fragment.
 * @param a (Str)
 * @param b (Str)
 * @return (bool)
 */
static bool same_document(Str a, Str b) {
    ptrdiff_t x = str_find_ch(a, '#'), y = str_find_ch(b, '#');
    return str_eq(str_sub(a, 0, x < 0 ? a.n : (size_t)x), str_sub(b, 0, y < 0 ? b.n : (size_t)y));
}

/**
 * Take what follows people about out of the address a tab goes to. A page that puts it into its own
 * address keeps it: it would send us round in circles.
 * @param p (const Page*)
 * @param by_page (bool) a document asked for it, not the user
 * @param u (Url*)
 * @return (void)
 */
void nav_tidy(const Page* p, bool by_page, Url* u) {
    if (p->parent || !(u->has_query || u->has_fragment) || !page_discreet(p, u->href))
        return;
    Str here = p->v->url.href;
    Url to;
    url_copy(u, &to);
    bool did = url_unwrap(&to);
    did |= url_strip(&to);
    if (did && !(by_page && (same_document(u->href, here) || same_document(to.href, here)))) {
        url_free(u);
        *u = to;
    } else
        url_free(&to);
}

/**
 * Return the address that a tab really goes to when a link is followed.
 * @param p (const Page*) that the link opens in
 * @param url (Str) of the link
 * @param a (Arena*) for the result
 * @return (Str)
 */
Str nav_shown(const Page* p, Str url, Arena* a) {
    Url u;
    if (!url_parse(url, NULL, &u))
        return url;
    nav_tidy(p, true, &u);
    Str goes = arena_str(a, u.href);
    url_free(&u);
    return goes;
}
