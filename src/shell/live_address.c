#include "live.h"
#include "dom.h"
#include <string.h>

#define GITHUB_SEARCH "https://api.github.com/search/issues?q="
#define NODES 20000

/**
 * Tell whether a string can be the name of an owner or of a repository on GitHub.
 * @param s (Str)
 * @param owner (bool)
 * @return (bool)
 */
static bool github_name(Str s, bool owner) {
    if (!s.n || s.n > 100 || s.p[0] == '.' || s.p[0] == '-')
        return false;
    for (size_t i = 0; i < s.n; i++)
        if (!ch_alpha(s.p[i]) && !ch_digit(s.p[i]) && s.p[i] != '-' &&
            (owner || (s.p[i] != '.' && s.p[i] != '_')))
            return false;
    return true;
}

/**
 * Tell whether a first part of a path on GitHub is a page of GitHub and no owner.
 * @param s (Str)
 * @return (bool)
 */
static bool github_page(Str s) {
    static const char* const pages[] = {
        "about",      "apps",        "collections", "customer-stories", "dashboard",
        "enterprise", "explore",     "features",    "issues",           "join",
        "login",      "marketplace", "new",         "notifications",    "organizations",
        "orgs",       "pricing",     "pulls",       "readme",           "search",
        "security",   "sessions",    "settings",    "sponsors",         "stars",
        "topics",     "trending",    "users"};
    for (size_t i = 0; i < ARRAY_LEN(pages); i++)
        if (str_ieq(s, str_c(pages[i])))
            return true;
    return false;
}

/**
 * Add a search among the issues and pull requests of GitHub.
 * @param out (Feed*)
 * @param q (Str) in the words of that search
 * @param title (Str)
 * @return (void)
 */
static void add_search(Feed* out, Str q, Str title) {
    Buf url = {0};
    buf_puts(&url, S(GITHUB_SEARCH));
    url_percent_encode(q, "component", &url);
    buf_puts(&url, S("&sort=created&order=desc"));
    feed_add_link(out, buf_str(&url), title);
    buf_free(&url);
}

/**
 * Add what can be followed of a repository.
 * @param out (Feed*)
 * @param repo (Str) "owner/name"
 * @param what (Str) the part of the site that was asked for: "pulls", "issues", "releases", or
 * another one, which stands for all
 * @param q (Str) the search on that page, or empty
 * @return (void)
 */
static void add_repo(Feed* out, Str repo, Str what, Str q) {
    static const char* const kinds[][3] = {{"pulls", "is:pr", "Pull requests of "},
                                           {"issues", "is:issue", "Issues of "}};
    bool one = str_eq(what, S("pulls")) || str_eq(what, S("issues")) || str_eq(what, S("releases"));
    Buf b = {0}, title = {0};
    for (size_t i = 0; i < ARRAY_LEN(kinds); i++) {
        if (one && !str_eq(what, str_c(kinds[i][0])))
            continue;
        b.n = title.n = 0;
        buf_printf(&b, "repo:" STR_FMT " ", STR_ARG(repo));
        if (q.n)
            buf_puts(&b, q);
        else
            buf_printf(&b, "%s is:open", kinds[i][1]);
        buf_printf(&title, "%s" STR_FMT, tr(kinds[i][2]), STR_ARG(repo));
        add_search(out, buf_str(&b), buf_str(&title));
    }
    if (!one || str_eq(what, S("releases"))) {
        b.n = title.n = 0;
        buf_printf(&b, "https://github.com/" STR_FMT "/releases.atom", STR_ARG(repo));
        buf_printf(&title, tr("Releases of " STR_FMT), STR_ARG(repo));
        feed_add_link(out, buf_str(&b), buf_str(&title));
    }
    buf_free(&b);
    buf_free(&title);
}

typedef struct Asked {
    Buf q, type;
} Asked;

/**
 * Query callback: keep the search and the kind of what is searched for.
 * @param ud (void*) Asked*
 * @param k (Str)
 * @param v (Str)
 * @return (void)
 */
static void on_asked(void* ud, Str k, Str v) {
    Asked* a = ud;
    Buf* to  = str_eq(k, S("q")) ? &a->q : str_eq(k, S("type")) ? &a->type : NULL;
    if (to && !to->n && v.n <= 1000)
        buf_puts(to, str_trim(v));
}

/**
 * Return the next part of a path.
 * @param path (Str*) what comes after it stays
 * @return (Str) empty at the end
 */
static Str part(Str* path) {
    if (path->n && path->p[0] == '/')
        *path = str_sub(*path, 1, path->n);
    ptrdiff_t at = str_find_ch(*path, '/');
    Str s        = at < 0 ? *path : str_sub(*path, 0, (size_t)at);
    *path        = str_sub(*path, s.n, path->n);
    return s;
}

/**
 * Add what can be followed at an address of GitHub.
 * @param u (const Url*)
 * @param out (Feed*)
 * @return (const char*) why there is nothing, or NULL
 */
static const char* find_github(const Url* u, Feed* out) {
    Asked a  = {0};
    Str path = u->path, owner = part(&path), name = part(&path), what = part(&path);
    url_form_parse(str_starts(u->query, S("?")) ? str_sub(u->query, 1, u->query.n) : u->query,
                   on_asked, &a);
    Str q = buf_str(&a.q), type = buf_str(&a.type);
    bool lists      = str_eq(owner, S("pulls")) || str_eq(owner, S("issues"));
    bool search     = str_eq(owner, S("search"));
    const char* why = NULL;
    if (str_find(q, S("@me")) >= 0 || (lists && !q.n))
        why = "This list is about you, and GitHub only shows it to those who sign in. A live "
              "folder never does.";
    else if (lists ||
             (search && (str_ieq(type, S("issues")) || str_ieq(type, S("pullrequests"))))) {
        Buf b = {0}, title = {0};
        buf_puts(&b, q);
        if (search)
            buf_puts(&b, str_ieq(type, S("issues")) ? S(" is:issue") : S(" is:pr"));
        buf_printf(&title, "GitHub: " STR_FMT, STR_ARG(q));
        if (q.n)
            add_search(out, buf_str(&b), buf_str(&title));
        buf_free(&b);
        buf_free(&title);
    } else if (github_name(owner, true) && github_name(name, false) && !github_page(owner)) {
        Buf repo = {0};
        buf_printf(&repo, STR_FMT "/" STR_FMT, STR_ARG(owner), STR_ARG(name));
        if (!str_ends(name, S(".atom")) && !str_ends(what, S(".atom")))
            add_repo(out, buf_str(&repo), what, q);
        buf_free(&repo);
    }
    buf_free(&a.q);
    buf_free(&a.type);
    return why;
}

/**
 * Tell whether an address is one of the pages of GitHub.
 * @param u (const Url*)
 * @return (bool)
 */
static bool of_github(const Url* u) {
    return str_eq(u->host, S("github.com")) || str_eq(u->host, S("www.github.com"));
}

/**
 * Tell whether an address without a scheme is of this computer or its network, where a certificate
 * is rare.
 * @param s (Str)
 * @return (bool)
 */
static bool near(Str s) {
    size_t n = 0;
    while (n < s.n && s.p[n] != '/' && s.p[n] != ':' && s.p[n] != '?')
        n++;
    return (n == s.n || s.p[n] != ':' || (n + 1 < s.n && ch_digit(s.p[n + 1]))) &&
           host_is_inside(str_sub(s, 0, n));
}

/**
 * List what can be followed at an address that was typed: a feed, a site that names one, or lists
 * of GitHub, which "owner/repository" stands for as well.
 * @param typed (Str)
 * @param out (Feed*) its links
 * @return (const char*) why there is nothing, or NULL
 */
const char* live_find(Str typed, Feed* out) {
    Buf b = {0}, url = {0};
    typed           = str_trim(typed);
    ptrdiff_t slash = str_find_ch(typed, '/');
    const char* why = NULL;
    if (str_starts(typed, S("feed:")))
        typed = str_sub(typed, str_starts(typed, S("feed://")) ? 7 : 5, typed.n);
    if (slash > 0 && github_name(str_sub(typed, 0, (size_t)slash), true) &&
        github_name(str_sub(typed, (size_t)slash + 1, typed.n), false) &&
        !str_ieq(str_sub(typed, 0, (size_t)slash), S("localhost")))
        buf_puts(&b, S("https://github.com/"));
    else if (str_find(typed, S("://")) < 0)
        buf_puts(&b, near(typed) ? S("http://") : S("https://"));
    buf_puts(&b, typed);
    Url u;
    if (!typed.n)
        why = "Type an address.";
    else if (!text_address(buf_str(&b), S(""), true, &url) || !url_parse(buf_str(&url), NULL, &u))
        why = "This is not an address of the web.";
    else {
        url_set(&u, URL_HASH, S(""));
        if (of_github(&u))
            why = find_github(&u, out);
        if (!why && !out->links.n)
            feed_add_link(out, u.href,
                          str_starts(u.host, S("www.")) ? str_sub(u.host, 4, u.host.n) : u.host);
        url_free(&u);
    }
    buf_free(&b);
    buf_free(&url);
    return why;
}

/**
 * List what can be followed on a page that is open: the feeds that it names, and what there is of a
 * repository of GitHub.
 * @param d (const Document*)
 * @param url (Str) of the page
 * @param out (Feed*) its links
 * @return (void)
 */
void live_find_on(const Document* d, Str url, Feed* out) {
    Url u;
    if (url_parse(url, NULL, &u)) {
        if (of_github(&u))
            find_github(&u, out);
        url_free(&u);
    }
    const Node* root = &d->n;
    bool inside      = host_is_inside(url_host_of(url));
    int left         = NODES;
    for (Node* n = root->first; n && left-- > 0; n = node_next(n, root)) {
        const Element* e = as_el(n);
        Buf to           = {0};
        if (e && e->tag == T_link && str_ieq(str_trim(el_get(e, A_rel)), S("alternate")) &&
            feed_type(el_get(e, A_type)) &&
            text_address(el_get(e, A_href), d->base_url.n ? d->base_url : url, inside, &to)) {
            Str name = str_trim(el_get(e, A_title));
            feed_add_link(out, buf_str(&to), name.n ? name : url_host_of(buf_str(&to)));
        }
        buf_free(&to);
    }
}
