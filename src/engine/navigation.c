#include "internal.h"
#include "os.h"

/**
 * Return a random UUID.
 * @return (Str) the caller's
 */
Str navigation_uuid(void) {
    u8 b[16];
    Buf s = {0};
    os_random(b, sizeof b);
    b[6] = (b[6] & 0x0F) | 0x40;
    b[8] = (b[8] & 0x3F) | 0x80;
    for (int i = 0; i < 16; i++)
        buf_printf(&s, i == 4 || i == 6 || i == 8 || i == 10 ? "-%02x" : "%02x", b[i]);
    const Str r = own(buf_str(&s));
    buf_free(&s);
    return r;
}

/**
 * Give an entry its key and its id, unless it has them.
 * @param e (Entry*)
 * @return (void)
 */
void navigation_name(Entry* e) {
    if (!e->key.n)
        e->key = navigation_uuid();
    if (!e->id.n)
        e->id = navigation_uuid();
}

/**
 * Tell whether a history entry is of the origin of a document.
 * @param v (const View*)
 * @param e (const Entry*)
 * @return (bool)
 */
bool navigation_of_origin(const View* v, const Entry* e) {
    if (e->doc == v->id)
        return true;
    if (e->site)
        return site_same(e->site, v->site);
    Url u;
    if (!url_parse(e->url, NULL, &u))
        return false;
    Site* s         = site_of_url(&u);
    const bool same = site_same(s, v->site);
    site_unref(s);
    url_free(&u);
    return same;
}

/**
 * Find the first and the last entry a document may know of.
 * @param p (const Page*)
 * @param from (int*)
 * @param to (int*)
 * @return (bool) false when it may know of none, not even its own
 */
static bool range(const Page* p, int* from, int* to) {
    const View* v = p->v;
    if (p->dead || v->initial || v->is_error || str_eq(v->site->ser, S("null")))
        return false;
    *from = *to = p->cur;
    while (*from > 0 && navigation_of_origin(v, &p->hist.p[*from - 1]))
        --*from;
    while (*to + 1 < (int)p->hist.n && navigation_of_origin(v, &p->hist.p[*to + 1]))
        ++*to;
    return true;
}

/**
 * Return how many places a document may know of.
 * @param p (Page*)
 * @param now (int*) the current one
 * @return (int) 0: not even that
 */
int page_places(Page* p, int* now) {
    int from, to;
    if (!range(p, &from, &to))
        return 0;
    *now = p->cur - from;
    return to - from + 1;
}

/**
 * Return the entry of a place, or NULL.
 * @param p (Page*)
 * @param i (int)
 * @return (Entry*)
 */
static Entry* place(Page* p, int i) {
    int from, to;
    return i >= 0 && range(p, &from, &to) && i <= to - from ? &p->hist.p[from + i] : NULL;
}

/**
 * Describe a place.
 * @param p (Page*)
 * @param i (int)
 * @param out (PagePlace*) borrowed until the history changes
 * @return (bool) false when there is none
 */
bool page_place(Page* p, int i, PagePlace* out) {
    Entry* e = place(p, i);
    if (!e)
        return false;
    navigation_name(e);
    const bool here = e->doc == p->v->id;
    *out =
        (PagePlace){e->unsaid && !here ? (Str){0} : e->url, e->key, e->id, i, here, e->api_state};
    return true;
}

/**
 * Set what getState() of the current place returns.
 * @param p (Page*)
 * @param state (JSCloned*) owned by the entry from now on; may be NULL
 * @return (void)
 */
void page_place_state(Page* p, JSCloned* state) {
    Entry* e = page_entry(p);
    if (e->api_state)
        js_clone_free(e->api_state);
    e->api_state = state;
}

/**
 * Go to a place, as a task of its own.
 * @param p (Page*)
 * @param i (int)
 * @return (bool)
 */
bool page_go_place(Page* p, int i) {
    const Entry* e = place(p, i);
    return e && history_go_step(p, e->step, e + 1 < p->hist.p + p->hist.n ? e[1].step : UINT32_MAX);
}

/**
 * Remember which entry a document comes after, for navigation.activation; before the history knows
 * of the document.
 * @param p (Page*)
 * @param v (View*) the new one
 * @param mode (HistMode)
 * @return (void)
 */
void navigation_came(Page* p, View* v, HistMode mode) {
    Entry* e     = page_entry(p);
    v->came.mode = (u8)mode;
    if (v->is_error || !navigation_of_origin(v, e) || str_eq(e->url, S("about:blank")))
        return;
    navigation_name(e);
    v->came.url = e->unsaid ? (Str){0} : own(e->url);
    v->came.key = own(e->key);
    v->came.id  = own(e->id);
}

/**
 * Say how the document came to be shown.
 * @param p (Page*)
 * @param from (PagePlace*) the place before it, borrowed; its url is empty when that is unknown
 * @return (int) NAVIGATE_*
 */
int page_came(Page* p, PagePlace* from) {
    const View* v = p->v;
    int now       = 0;
    PagePlace at;
    *from = (PagePlace){.url = v->came.url, .key = v->came.key, .id = v->came.id, .at = -1};
    for (int i = page_places(p, &now); i-- > 0;)
        if (page_place(p, i, &at) && from->id.n && str_eq(at.id, from->id))
            from->at = i;
    return v->came.mode;
}

/**
 * Free the states of a navigation that nobody has stored.
 * @param n (Navigate*)
 * @return (void)
 */
void navigate_free(Navigate* n) {
    if (n->classic)
        js_clone_free(n->classic);
    if (n->api)
        js_clone_free(n->api);
    n->classic = n->api = NULL;
}

/**
 * Tell whether a document may take another URL without loading.
 * @param p (Page*)
 * @param url (Str)
 * @return (bool)
 */
bool page_may_rewrite(Page* p, Str url) {
    Url u;
    if (!url_parse(url, NULL, &u))
        return false;
    const bool ok = history_can_rewrite(p->v, &u);
    url_free(&u);
    return ok;
}

/**
 * Tell script that a page is about to go somewhere, unless it is none of its business: what the
 * user types, and what other origins want.
 * @param p (Page*)
 * @param from (Page*) who wants it, NULL: the user, by the browser's own means
 * @param n (Navigate*)
 * @return (bool) false: the page does not go, or script sees to it
 */
bool navigation_ask(Page* p, Page* from, Navigate* n) {
    View* v = p->v;
    int now;
    if (!from || !live(v) || !v->web || !page_same_origin(p, from) || !page_places(p, &now))
        return true;
    n->user |= from->by_user;
    n->source = n->source ? n->source : from->by_element;
    if (n->type != NAVIGATE_TRAVERSE && n->type != NAVIGATE_RELOAD) {
        n->can_intercept = page_may_rewrite(p, n->url);
        n->hash          = n->same_doc && !n->is_state;
    }
    n->from         = from->v->web;
    v->scrolls_then = v->scrolls;
    const Str url = n->url, kept = own(url);
    n->url        = kept;
    const bool go = web_navigate(v->web, n);
    n->url        = url;
    free((char*)kept.p);
    if (n->scrolls && !p->dead && p->nav && !nav_is_users(p, from)) {
        nav_drop(p->nav);
        p->nav = NULL;
        page_loading(p, p->v->stage != ST_LOADED, 1);
    }
    return go && !p->dead && p->v == v;
}

/**
 * Tell whether the document of a page gets its unload events now.
 * @param p (const Page*)
 * @return (bool)
 */
bool page_unloads(const Page* p) { return p->v->in_unload > 0; }

/**
 * Send a page where its script wants, with what it says about the history.
 * @param p (Page*)
 * @param url (Str)
 * @param replace (bool) the current entry
 * @param push (bool) an entry of its own, whatever the address is
 * @return (void)
 */
void page_navigate_api(Page* p, Str url, bool replace, bool push) {
    p->pushes = push;
    page_navigate_from(p, p, url, replace);
    p->pushes = false;
}

/**
 * Put the URL and state of a navigation that script sees to into the history.
 * @param p (Page*)
 * @param url (Str)
 * @param replace (bool)
 * @param n (Navigate*) its states go to the entry
 * @return (void)
 */
void page_navigate_commit(Page* p, Str url, bool replace, Navigate* n) {
    JSCloned* classic = n->classic;
    n->classic        = NULL;
    history_store(p->v, classic, url, replace, &n->api);
}

/**
 * Scroll as after a navigation: to the fragment, to the top, or to where the user was, unless the
 * document was scrolled since.
 * @param p (Page*)
 * @param back (bool) the place was there before
 * @return (void)
 */
void page_navigate_scroll(Page* p, bool back) {
    View* v        = p->v;
    const Entry* e = page_entry(p);
    if (back) {
        if (v->scrolls == v->scrolls_then)
            view_scroll(v, e->sx, e->sy);
        return;
    }
    view_fragment(v, true);
    if (!v->target)
        view_scroll(v, 0, 0);
}
