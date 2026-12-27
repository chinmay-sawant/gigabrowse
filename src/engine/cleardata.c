#include "internal.h"

/**
 * Tell whether the header asks for a kind of data.
 * @param header (Str)
 * @param kind (Str) with its quotation marks
 * @return (bool)
 */
static bool asks_for(Str header, Str kind) {
    return str_find(header, kind) >= 0 || str_find(header, S("\"*\"")) >= 0;
}

/**
 * Return the registrable domain of a host, or the host itself when it has none.
 * @param host (Str)
 * @return (Str)
 */
static Str site_of(Str host) {
    Str site = psl_registrable_domain(host);
    return site.n ? site : host;
}

/**
 * Have Back show no document any more from before a site forgot its data: those that rest go, and
 * the open ones of the site will not rest.
 * @param b (Browser*)
 * @param site (Str)
 * @return (void)
 */
static void forget_documents(Browser* b, Str site) {
    browser_drop_resting(b);
    for (size_t i = 0; i < b->pages.n; i++) {
        View* v = b->pages.p[i]->v;
        if (v && str_eq(site_of(v->url.host), site))
            v->no_store = true;
    }
}

/**
 * Do what the header says for the site that sent it. "cache" only means the documents kept for
 * Back: the cache of the network cannot be emptied for one site alone. Only secure answers count,
 * and only those of the site in the tab.
 * @param v (const View*) the document in which the answer was asked for
 * @param r (const NetResponse*)
 * @param page (bool) it is the document itself
 * @return (void)
 */
void clear_site_data(const View* v, const NetResponse* r, bool page) {
    Str header = headers_get(&r->raw_headers, S("clear-site-data"));
    if (!header.n || !str_eq(r->raw_url.scheme, S("https")) || r->from_cache)
        return;
    Str site = site_of(r->raw_url.host);
    if (!page && !str_eq(site, site_of(top_of(v->p)->v->url.host)))
        return;
    if (asks_for(header, S("\"cookies\"")) || asks_for(header, S("\"storage\"")) ||
        asks_for(header, S("\"cache\"")))
        forget_documents(v->b, site);
    u64 bytes  = 0;
    Buf origin = {0};
    if (asks_for(header, S("\"cookies\"")))
        net_site_cookies(v->b->net, site, true, &bytes);
    url_origin(&r->raw_url, &origin);
    if (asks_for(header, S("\"storage\"")))
        web_site_data(v->b->rt, v->b->net, buf_str(&origin), true);
    buf_free(&origin);
}
