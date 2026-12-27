#include "searches.h"
#include "window_priv.h"
#include <stdio.h>

#define DESCRIPTION_MAX (256 << 10)

static struct {
    NetRequest* req;
    Net* net;
    Url* from;
    Buf body;
    char* host;
    bool ok;
} g_find;

/**
 * Find the link of a page to its OpenSearch description.
 * @param d (Document*)
 * @return (Str) the address as the page has it; empty when there is none
 */
static Str linked(Document* d) {
    for (Node* n = &d->n; n; n = node_next(n, &d->n)) {
        if (!el_is(n, T_link))
            continue;
        const Element* e = (Element*)n;
        if (str_has_word(el_get(e, A_rel), S("search")) &&
            str_ieq(str_trim(el_get(e, A_type)), S("application/opensearchdescription+xml")) &&
            el_get(e, A_href).n)
            return el_get(e, A_href);
    }
    return S("");
}

/**
 * Tell whether a field looks like one for words to search for.
 * @param e (const Element*)
 * @return (bool)
 */
static bool is_search_field(const Element* e) {
    static const char* const names[] = {"q", "query", "search", "search_query", "keywords", "s"};
    Str type = el_get(e, A_type), name = el_get(e, A_name);
    if (!el_is(&e->n, T_input) || !name.n)
        return false;
    if (str_ieq(type, S("search")))
        return true;
    if (type.n && !str_ieq(type, S("text")))
        return false;
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (str_ieq(name, str_c(names[i])))
            return true;
    return false;
}

/**
 * Make the address that sending a search form leads to. Only what a page needs to understand the
 * search goes with the words: short hidden fields.
 * @param form (Element*)
 * @param field (const Element*) for the words
 * @param from (const Url*) the page
 * @param out (Buf*)
 * @return (bool)
 */
static bool form_url(Element* form, const Element* field, const Url* from, Buf* out) {
    Url u;
    Str action = el_get(form, A_action);
    if (!url_parse(action.n ? action : from->href, from, &u))
        return false;
    ptrdiff_t end = str_find_ch(u.href, '?');
    ptrdiff_t cut = str_find_ch(u.href, '#');
    size_t n      = u.href.n;
    if (end >= 0)
        n = (size_t)end;
    else if (cut >= 0)
        n = (size_t)cut;
    buf_puts(out, str_sub(u.href, 0, n));
    url_free(&u);
    buf_putc(out, '?');
    for (Node* k = &form->n; k; k = node_next(k, &form->n)) {
        const Element* e = as_el(k);
        if (!e || !el_is(k, T_input) || e == field)
            continue;
        Str name = el_get(e, A_name), value = el_get(e, A_value);
        if (!str_ieq(el_get(e, A_type), S("hidden")) || !name.n || !value.n || value.n > 16)
            continue;
        url_percent_encode(name, "component", out);
        buf_putc(out, '=');
        url_percent_encode(value, "component", out);
        buf_putc(out, '&');
    }
    url_percent_encode(el_get(field, A_name), "component", out);
    buf_puts(out, S("=%s"));
    return searches_template(buf_str(out));
}

/**
 * Find a form of the page that searches, and the address it leads to.
 * @param d (Document*)
 * @param from (const Url*)
 * @param out (Buf*) or NULL, when only an answer is wanted
 * @return (bool)
 */
static bool searched_by_form(Document* d, const Url* from, Buf* out) {
    for (Node* n = &d->n; n; n = node_next(n, &d->n)) {
        if (!is_el(n) || !is_search_field((Element*)n))
            continue;
        Node* up = n->parent;
        while (up && !el_is(up, T_form))
            up = up->parent;
        Str method = up ? el_get((Element*)up, A_method) : S("");
        if (!up || (method.n && !str_ieq(method, S("get"))))
            continue;
        if (!out)
            return true;
        out->n = 0;
        if (form_url((Element*)up, (Element*)n, from, out))
            return true;
    }
    return false;
}

/**
 * Tell whether the page of a tab says how it is searched.
 * @param t (const Tab*)
 * @return (bool)
 */
bool searches_offered(const Tab* t) {
    Page* p        = t ? tab_web_page(t) : NULL;
    Document* d    = p ? page_document(p) : NULL;
    const Url* url = p ? page_url(p) : NULL;
    return d && url && url->has_host && (linked(d).n || searched_by_form(d, url, NULL));
}

/**
 * Say that a search was added, or why not.
 * @param host (Str) of the site
 * @param name (Str)
 * @param url (Str)
 * @return (void)
 */
static void add_found(Str host, Str name, Str url) {
    Win* w  = app_front();
    Buf key = {0}, say = {0};
    const char* why = NULL;
    for (int i = 0; i < searches_count() && !why; i++)
        if (str_eq(str_c(searches_at(i)->url), url)) {
            buf_printf(&say, tr("It is there already: type \xE2\x80\x9C%s\xE2\x80\x9D and a space"),
                       searches_at(i)->key);
            why = "";
        }
    if (!why) {
        searches_free_key(host, &key);
        if (searches_put(-1, buf_str(&key), name.n ? name : host, url, &why)) {
            buf_printf(&say, tr("Type \xE2\x80\x9C" STR_FMT " \xE2\x80\x9D to search " STR_FMT),
                       STR_ARG(buf_str(&key)), STR_ARG(str_cut(name.n ? name : host, 40)));
            pages_touch(LIB_SEARCHES);
        } else
            buf_puts(&say, tr_text(S("This site cannot be searched from here")));
    }
    buf_putc(&say, 0);
    if (w)
        win_toast_call(w, say.p, "Edit", searches_show);
    buf_free(&key);
    buf_free(&say);
}

/**
 * Return the text of the first element with a name in an XML document.
 * @param d (Document*)
 * @param name (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void element_text(Document* d, Str name, Buf* out) {
    for (Node* n = &d->n; n; n = node_next(n, &d->n))
        if (is_el(n) && str_eq(atom_str(((Element*)n)->tag), name)) {
            node_text_content(n, out);
            Str s = str_trim(buf_str(out));
            if (s.n)
                memmove(out->p, s.p, s.n);
            out->n = s.n;
            return;
        }
}

/**
 * Put %s in the place of the words into an address template, and leave out what is optional.
 * @param t (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void fill_template(Str t, Buf* out) {
    for (size_t i = 0; i < t.n; i++) {
        ptrdiff_t end = t.p[i] == '{' ? str_find_ch(str_sub(t, i, t.n), '}') : -1;
        if (end < 0 && t.p[i] == '{') {
            buf_puts(out, str_sub(t, i, t.n));
            return;
        }
        if (end < 0) {
            buf_putc(out, t.p[i]);
            continue;
        }
        Str name = str_sub(t, i + 1, i + (size_t)end);
        if (str_eq(name, S("searchTerms")) || str_eq(name, S("searchTerms?")))
            buf_puts(out, S("%s"));
        else if (str_eq(name, S("inputEncoding")) || str_eq(name, S("outputEncoding")))
            buf_puts(out, S("UTF-8"));
        else if (str_eq(name, S("startIndex")) || str_eq(name, S("startPage")))
            buf_putc(out, '1');
        i += (size_t)end;
    }
}

/**
 * Read the name and the address to search with from an OpenSearch description.
 * @param xml (Str)
 * @param from (const Url*) where it is from
 * @param name (Buf*)
 * @param url (Buf*)
 * @return (bool)
 */
bool searches_read(Str xml, const Url* from, Buf* name, Buf* url) {
    Document* d = doc_new(false);
    Str err     = {0};
    bool ok     = xml_parse(d, xml, &err);
    free((char*)err.p);
    if (ok)
        element_text(d, S("ShortName"), name);
    for (Node* n = &d->n; ok && n && !url->n; n = node_next(n, &d->n)) {
        const Element* e = as_el(n);
        if (!e || !str_eq(atom_str(e->tag), S("Url")))
            continue;
        Str type = el_get(e, A_type), method = el_get(e, A_method);
        Str t = el_get(e, atom(S("template")));
        if (!str_ieq(type, S("text/html")) || (method.n && !str_ieq(method, S("get"))))
            continue;
        Buf filled = {0};
        fill_template(t, &filled);
        Url u;
        if (str_find(buf_str(&filled), S("://")) < 0 && url_parse(buf_str(&filled), from, &u)) {
            filled.n = 0;
            buf_puts(&filled, u.href);
            url_free(&u);
        }
        if (searches_template(buf_str(&filled)))
            buf_puts(url, buf_str(&filled));
        buf_free(&filled);
    }
    doc_free(d);
    return url->n > 0;
}

/**
 * Fetch: tell whether there is a description to come.
 * @param ud (void*)
 * @param r (const NetResponse*)
 * @return (void)
 */
static void on_headers(void* ud, const NetResponse* r) { g_find.ok = r->raw_status == 200; }

/**
 * End the request, if there is one, and forget all that was kept for it.
 * @return (void)
 */
static void drop_request(void) {
    net_cancel(g_find.req);
    g_find.req = NULL;
    buf_free(&g_find.body);
    url_free(g_find.from);
    free(g_find.from);
    g_find.from = NULL;
}

/**
 * Give up the description that is being fetched, before the network of the App at work ends.
 * @return (void)
 */
void searches_give_up(void) {
    if (g_find.req && app.b && browser_net(app.b) == g_find.net)
        drop_request();
}

/**
 * Fetch: read the description that has come.
 * @param ud (void*)
 * @param err (const char*)
 * @return (void)
 */
static void on_done(void* ud, const char* err) {
    Buf name = {0}, url = {0};
    if (!err && g_find.ok && searches_read(buf_str(&g_find.body), g_find.from, &name, &url))
        add_found(str_c(g_find.host), buf_str(&name), buf_str(&url));
    else if (app_front())
        win_toast(app_front(), "This site did not say how it is searched", 0);
    buf_free(&name);
    buf_free(&url);
    g_find.req = NULL;
    drop_request();
}

/**
 * Fetch: collect the description, up to a length none has.
 * @param ud (void*)
 * @param s (Str)
 * @return (void)
 */
static void on_data(void* ud, Str s) {
    if (g_find.ok && g_find.body.n + s.n <= DESCRIPTION_MAX) {
        buf_puts(&g_find.body, s);
        return;
    }
    net_cancel(g_find.req);
    on_done(ud, "too long");
}

/**
 * Fetch the description of how a site is searched.
 * @param href (Str)
 * @param page (const Url*)
 * @return (bool)
 */
static bool fetch_description(Str href, const Url* page) {
    Url u;
    if (!url_parse(href, page, &u))
        return false;
    if (!str_eq(u.scheme, S("https")) && !str_eq(u.scheme, S("http"))) {
        url_free(&u);
        return false;
    }
    Url* from = xcalloc(1, sizeof *from);
    *from     = u;
    set_z(&g_find.host, url_host_of(page->href));
    g_find.ok       = false;
    NetFetch f      = {.method   = S("GET"),
                       .url      = from->href,
                       .mode     = MODE_NAVIGATE,
                       .cred     = CRED_OMIT,
                       .dest     = S("document"),
                       .discreet = true};
    NetCallbacks cb = {.headers = on_headers, .data = on_data, .done = on_done};
    g_find.from     = from;
    g_find.net      = browser_net(app.b);
    g_find.req      = net_fetch(g_find.net, &f, &cb);
    return true;
}

/**
 * Add the search of the page that is shown, for the user who asked for it.
 * @param w (Win*)
 * @return (void)
 */
void searches_add_page(Win* w) {
    Tab* t         = win_tab(w);
    Page* p        = t ? tab_web_page(t) : NULL;
    Document* d    = p ? page_document(p) : NULL;
    const Url* url = p ? page_url(p) : NULL;
    if (!d || !url)
        return;
    if (g_find.req)
        drop_request();
    Str href = linked(d);
    if (href.n && fetch_description(href, url))
        return;
    Buf out = {0}, name = {0};
    Str host = url_host_of(url->href);
    if (str_starts(host, S("www.")))
        host = str_sub(host, 4, host.n);
    if (searched_by_form(d, url, &out))
        add_found(host, host, buf_str(&out));
    else
        win_toast(w, "This page does not say how it is searched", 0);
    buf_free(&out);
    buf_free(&name);
}
