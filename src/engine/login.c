#include "internal.h"

/**
 * Keep the realm of a page that wants a name and a password.
 * @param n (Nav*)
 * @param h (const Headers*) of its answer
 * @return (void)
 */
void login_note(Nav* n, const Headers* h) {
    n->login = false;
    if (n->status != 401 || n->p->parent)
        return;
    for (size_t i = 0; i < h->n; i++) {
        Str v = h->p[i].value;
        if (!str_ieq(h->p[i].name, S("www-authenticate")) || v.n < 5 ||
            !str_ieq(str_sub(v, 0, 5), S("basic")))
            continue;
        n->login        = true;
        ptrdiff_t open  = str_find(v, S("realm=\""));
        Str realm       = open < 0 ? S("") : str_sub(v, (size_t)open + 7, v.n);
        ptrdiff_t close = str_find_ch(realm, '"');
        Buf text        = {0};
        latin1_to_utf8((const u8*)realm.p, close < 0 ? realm.n : (size_t)close, &text);
        set_own(&n->realm, str_cut(buf_str(&text), 200));
        buf_free(&text);
        return;
    }
}

/**
 * Remove the name and the password from an address that is going to be shown.
 * @param url (Str)
 * @param out (Buf*)
 * @return (void)
 */
void login_hide(Str url, Buf* out) {
    Url u;
    if (!url_parse(url, NULL, &u)) {
        buf_puts(out, url);
        return;
    }
    if (u.username.n)
        url_set(&u, URL_USERNAME, S(""));
    if (u.password.n)
        url_set(&u, URL_PASSWORD, S(""));
    buf_puts(out, u.href);
    url_free(&u);
}

/**
 * Tell whether the answer came from another address than the one the request was for.
 * @param n (const Nav*)
 * @return (bool)
 */
static bool was_redirected(const Nav* n) {
    Buf asked = {0};
    login_hide(n->url, &asked);
    bool other = n->final_url.p && !str_eq(buf_str(&asked), n->final_url);
    buf_free(&asked);
    return other;
}

/**
 * Tell the host what the user has answered; page_login_result says what came of it.
 * @param p (Page*)
 * @param u (const Url*) of the page that asked
 * @param user (Str)
 * @param pass (Str)
 * @return (void)
 */
static void tell(Page* p, const Url* u, Str user, Str pass) {
    LoginSent s = {.doc = p->v->id, .user = user, .pass = pass, .http = true};
    Buf origin  = {0};
    url_origin(u, &origin);
    if (p->h.login_sent && pass.n && origin.n < sizeof s.origin) {
        memcpy(s.origin, origin.p, origin.n);
        p->h.login_sent(p->h.ud, &s);
    }
    buf_free(&origin);
}

/**
 * Ask for the name and the password that a page wants, and send its request again with them.
 * @param n (Nav*)
 * @return (bool) false: show the answer of the server
 */
bool login_ask(Nav* n) {
    Page* p = n->p;
    Url u;
    if (!n->login || !p->h.dialog || !url_parse(n->final_url.p ? n->final_url : n->url, NULL, &u))
        return false;
    Buf answer = {0};
    bool ok    = page_ask(p, DIALOG_LOGIN, n->realm, u.href, &answer) != 0;
    bool gone  = p->dead || n->dead || p->nav != n;
    if (!gone && ok) {
        Str both       = buf_str(&answer);
        ptrdiff_t e    = str_find_ch(both, '\n');
        size_t end     = e < 0 ? both.n : (size_t)e;
        const Str user = str_sub(both, 0, end), pass = str_sub(both, end + 1, both.n);
        tell(p, &u, user, pass);
        url_set(&u, URL_USERNAME, user);
        url_set(&u, URL_PASSWORD, pass);
        if (was_redirected(n)) {
            set_own(&n->method, S("GET"));
            drop_own(&n->body);
            drop_own(&n->ctype);
        }
        nav_again(n, u.href);
    }
    url_free(&u);
    buf_free(&answer);
    return ok || gone;
}
