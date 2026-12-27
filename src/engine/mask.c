#include "internal.h"
#include "os.h"
#include <openssl/evp.h>

/**
 * Append what tells the top-level site of a tab from all others: its registrable domain or host, or
 * the serial number of an origin that has neither, such as that of an empty window in a sandbox.
 * @param top (Page*)
 * @param out (Buf*)
 * @return (bool) false: the user wants this site to see things as they are
 */
static bool site_key(Page* top, Buf* out) {
    Url u;
    const Url* own = &top->v->url;
    bool parsed    = url_parse(top->v->site->ser, NULL, &u);
    if (parsed && u.host.n)
        own = &u;
    Str site = psl_registrable_domain(own->host);
    if (own->host.n)
        buf_puts(out, site.n ? site : own->host);
    else
        buf_printf(out, "/%llu", (unsigned long long)page_origin_serial(top));
    bool hidden = top->h.discreet && top->h.discreet(top->h.ud, own->href);
    if (parsed)
        url_free(&u);
    return hidden;
}

/**
 * Draw the number for a site. It is the same until the browser quits, and says nothing about other
 * sites.
 * @param b (const Browser*)
 * @param site (Str) from site_key
 * @return (u64) not 0
 */
u64 mask_of(const Browser* b, Str site) {
    u8 hash[EVP_MAX_MD_SIZE] = {0};
    Buf all                  = {0};
    u64 mask;
    buf_put(&all, b->secret, sizeof b->secret);
    buf_puts(&all, site);
    EVP_Digest(all.p, all.n, hash, NULL, EVP_sha256(), NULL);
    memcpy(&mask, hash, sizeof mask);
    buf_free(&all);
    return mask | 1;
}

/**
 * Draw the number for the document that a tab shows from now on. It is the same for one site until
 * the browser quits, and says nothing about other sites.
 * @param p (Page*) nothing happens for a frame, which has what its tab has
 * @return (void)
 */
void mask_draw(Page* p) {
    if (is_inner(p) || !p->h.discreet)
        return;
    Buf b   = {0};
    p->mask = !site_key(top_of(p), &b) ? 0
              : p->mask_told           ? p->mask_told
                                       : mask_of(p->b, buf_str(&b));
    buf_free(&b);
}

/**
 * Draw all that is made up for sites anew, for documents that open from now on: a site whose data
 * was erased would know the visitor again by the noise it saw before.
 * @param b (Browser*)
 * @return (void)
 */
void browser_mask_anew(Browser* b) {
    os_random(b->secret, sizeof b->secret);
    map_free(&b->iconless);
}

/**
 * Append what names given out in p may be hashed with, so that they say nothing elsewhere: it is
 * another one for each top-level site, for private windows and in each run. Not for scripts.
 * @param p (Page*)
 * @param out (Buf*)
 * @return (void)
 */
void page_salt(Page* p, Buf* out) {
    buf_put(out, p->b->secret, sizeof p->b->secret);
    site_key(top_of(p), out);
    buf_putc(out, 0);
}

/**
 * Return the number from which all that is made up for p and the frames around it is drawn.
 * @param p (Page*)
 * @return (u64) 0: nothing is made up
 */
u64 page_mask(Page* p) { return root_of(p)->mask; }

/**
 * Return the size of the window that scripts see: the page with the frame of a common browser.
 * @param p (Page*)
 * @return (Point)
 */
Point page_outer(Page* p) {
    const Page* top = top_of(p);
    return (Point){(f32)top->w, (f32)top->hgt + PAGE_TOOLBAR};
}

/**
 * Return the size of the screen that scripts and media queries see: the smallest one of a Mac that
 * the window fits on. It says nothing that the window does not, and is the same every day, as pages
 * choose layouts and pictures by it.
 * @param p (Page*)
 * @return (Point)
 */
Point page_screen(Page* p) {
    static const Point common[] = {{1440, 900},  {1512, 982},  {1728, 1117},
                                   {1920, 1080}, {2560, 1440}, {3840, 2160}};
    Point win                   = page_outer(p);
    win.y += PAGE_MENU_BAR;
    for (size_t i = 0; i < ARRAY_LEN(common); i++)
        if (win.x <= common[i].x && win.y <= common[i].y)
            return common[i];
    return win;
}

/**
 * Compare a header that names one policy, perhaps with parameters.
 * @param h (const Headers*)
 * @param name (Str)
 * @param policy (Str)
 * @return (bool)
 */
static bool header_is(const Headers* h, Str name, Str policy) {
    Str v         = headers_get(h, name);
    ptrdiff_t end = str_find_ch(v, ';');
    return str_eq(str_trim(str_sub(v, 0, end < 0 ? v.n : (size_t)end)), policy);
}

/**
 * Read what a document wants to have of other origins.
 * @param h (const Headers*) of its response
 * @return (EmbedMode)
 */
EmbedMode headers_embed(const Headers* h) {
    Str name = S("cross-origin-embedder-policy");
    return header_is(h, name, S("require-corp"))     ? EMBED_AGREED
           : header_is(h, name, S("credentialless")) ? EMBED_UNSIGNED
                                                     : EMBED_ALL;
}

/**
 * Tell whether a document asks to be kept apart from others, which is what earns it shared memory.
 * @param h (const Headers*) of its response
 * @return (bool)
 */
bool headers_isolate(const Headers* h) {
    return header_is(h, S("cross-origin-opener-policy"), S("same-origin")) && headers_embed(h);
}

/**
 * Tell whether a document and all around it came securely, those that no server sent aside; the
 * headers that are about isolation count for no others.
 * @param p (const Page*)
 * @return (bool)
 */
static bool all_secure(const Page* p) {
    while (p && (!str_starts(p->v->url.scheme, S("http")) || web_url_secure(p->v->url.href)))
        p = p->parent;
    return !p;
}

/**
 * Return what a document may have of other origins; one that no server sent, as of srcdoc, has the
 * policy of the page around it.
 * @param p (const Page*)
 * @return (EmbedMode)
 */
EmbedMode page_embeds(const Page* p) {
    const Page* by = p;
    while (by->parent && !by->v->embed && !str_starts(by->v->url.scheme, S("http")))
        by = by->parent;
    return all_secure(p) ? by->v->embed : EMBED_ALL;
}

/**
 * Tell whether what a frame loads now is to be bare: the element says credentialless, or the page
 * around it is.
 * @param p (const Page*)
 * @return (bool)
 */
bool frame_bare(const Page* p) {
    return p->parent && (p->parent->v->bare || (el_is(&p->frame_el->n, T_iframe) &&
                                                el_has(p->frame_el, ATOM("credentialless"))));
}

/**
 * Tell whether a document is in an <iframe credentialless>. It is a stranger to its own server:
 * cookies, storage and caches are others than elsewhere, and end with the document of the tab.
 * That is why it may be in a page that is careful about what others give.
 * @param p (const Page*)
 * @return (bool)
 */
bool page_bare(const Page* p) { return p->v->bare; }

/**
 * Return what the network keeps caches, cookies and connections of a document apart by.
 * @param p (Page*)
 * @param bare (bool) the document is, or will be
 * @return (Str) borrowed from the document of the tab
 */
Str partition_of(Page* p, bool bare) {
    View* top = top_of(p)->v;
    if (!bare)
        return site_partition(top->site, &top->url);
    if (!top->bare_part.n) {
        u64 name[2];
        Buf b = {0};
        os_random(name, sizeof name);
        buf_printf(&b, NET_BARE "%llu %llu", (unsigned long long)name[0],
                   (unsigned long long)name[1]);
        top->bare_part = (Str){str_dupz(buf_str(&b)), b.n};
        buf_free(&b);
    }
    return top->bare_part;
}

/**
 * Tell whether p is in a tab that asked to be kept apart, and asked itself to be careful about what
 * others give. Such a document has SharedArrayBuffer; page_isolated says whether other threads may
 * get one.
 * @param p (Page*)
 * @return (bool)
 */
bool page_apart(Page* p) { return top_of(p)->v->isolates && page_embeds(p); }

/**
 * Tell whether a document that is apart may share memory; frames of other origins may where the
 * page around them allows it.
 * @param p (Page*)
 * @return (bool)
 */
bool page_isolated(Page* p) { return page_apart(p) && page_feature(p, S("cross-origin-isolated")); }

/**
 * Tell whether a document takes part in document.domain: only one whose server asks for the old
 * way with Origin-Agent-Cluster: ?0 can lower the wall between hosts of a site.
 * @param p (const Page*)
 * @return (bool)
 */
bool page_domain_relaxes(const Page* p) {
    return p && !p->dead && p->v->site_keyed && !p->v->site->opaque;
}
