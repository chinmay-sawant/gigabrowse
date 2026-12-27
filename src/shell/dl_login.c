#include "vault.h"
#include "window_priv.h"
#include <openssl/crypto.h>
#include <openssl/evp.h>

struct DlLogin {
    u32 number;
    char *url, *origin, *realm;
    Buf auth;
    int tries;
    bool waits;
};

enum { TRIES = 5 };

/**
 * Forget what was sent, and that a server asked.
 * @param d (Download*)
 * @return (void)
 */
void dl_login_free(Download* d) {
    DlLogin* g = d->login;
    if (!g)
        return;
    secret_free(&g->auth);
    free(g->url);
    free(g->origin);
    free(g->realm);
    free(g);
    d->login = NULL;
}

/**
 * Return the challenge of an answer that a name and a password are right for.
 * @param h (const Headers*)
 * @param realm (Buf*) gets what the server calls the place
 * @return (bool)
 */
static bool challenge(const Headers* h, Buf* realm) {
    for (size_t i = 0; i < h->n; i++) {
        const Str v = h->p[i].value;
        if (!str_ieq(h->p[i].name, S("WWW-Authenticate")) || v.n < 5 ||
            !str_ieq(str_sub(v, 0, 5), S("basic")))
            continue;
        const ptrdiff_t open = str_find(v, S("realm=\""));
        const Str rest       = open < 0 ? S("") : str_sub(v, (size_t)open + 7, v.n);
        const ptrdiff_t end  = str_find_ch(rest, '"');
        latin1_to_utf8((const u8*)rest.p, end < 0 ? rest.n : (size_t)end, realm);
        return true;
    }
    return false;
}

/**
 * Take an answer that asks for a name and a password: the download waits for the user.
 * @param d (Download*) active
 * @param r (const NetResponse*) in d->req, which is ended
 * @return (bool) false: it is no such answer, or there is nobody to ask
 */
bool dl_login_wants(Download* d, const NetResponse* r) {
    static u32 numbers;
    Buf realm = {0}, origin = {0};
    if (d->login && r->status < 400)
        d->login->tries = 0;
    if (r->status != 401 || !str_starts(r->raw_url.href, S("http")) || !app_front() ||
        (d->login && d->login->tries >= TRIES) || !challenge(&r->headers, &realm)) {
        buf_free(&realm);
        return false;
    }
    url_origin(&r->raw_url, &origin);
    if (d->login && !str_eq(str_c(d->login->origin), buf_str(&origin)))
        dl_login_free(d);
    if (!d->login)
        d->login = xcalloc(1, sizeof *d->login);
    DlLogin* g = d->login;
    g->number  = ++numbers;
    g->waits   = true;
    set_z(&g->url, r->raw_url.href);
    set_z(&g->origin, buf_str(&origin));
    set_z(&g->realm, str_cut(buf_str(&realm), 200));
    buf_free(&realm);
    buf_free(&origin);
    net_cancel(d->req);
    d->req = NULL;
    plat_wake();
    return true;
}

/**
 * Tell whether a download waits for a name and a password.
 * @param d (const Download*)
 * @return (bool)
 */
bool dl_login_waits(const Download* d) { return d->login && d->login->waits; }

/**
 * Return the address to ask for: that of the server which has asked for the password, as a redirect
 * to it would not take the password along.
 * @param d (const Download*)
 * @return (Str)
 */
Str dl_login_url(const Download* d) {
    return str_c(d->login && d->login->auth.n ? d->login->url : d->url);
}

/**
 * Add the name and the password to a request, if it goes to the origin that they are for.
 * @param d (const Download*)
 * @param url (Str)
 * @param h (Headers*)
 * @return (void)
 */
void dl_login_add(const Download* d, Str url, Headers* h) {
    Url u;
    Buf origin = {0};
    if (!d->login || !d->login->auth.n || !url_parse(url, NULL, &u))
        return;
    url_origin(&u, &origin);
    if (str_eq(buf_str(&origin), str_c(d->login->origin)))
        headers_set(h, S("Authorization"), buf_str(&d->login->auth));
    buf_free(&origin);
    url_free(&u);
}

/**
 * Keep the header for a name and a password.
 * @param g (DlLogin*)
 * @param both (const Buf*) the name, a line feed, the password
 * @return (void)
 */
static void put_auth(DlLogin* g, const Buf* both) {
    Buf plain          = {0};
    const ptrdiff_t at = str_find_ch(buf_str(both), '\n');
    secret_free(&g->auth);
    buf_reserve(&plain, both->n + 2);
    buf_puts(&plain, buf_str(both));
    if (at >= 0)
        plain.p[at] = ':';
    else
        buf_putc(&plain, ':');
    buf_reserve(&g->auth, 8 + (plain.n + 2) / 3 * 4);
    buf_puts(&g->auth, S("Basic "));
    g->auth.n +=
        (size_t)EVP_EncodeBlock((u8*)g->auth.p + g->auth.n, (const u8*)plain.p, (int)plain.n);
    secret_free(&plain);
}

/**
 * Return the download that a question was about, if it still waits for the answer.
 * @param number (u32)
 * @return (Download*) or NULL
 */
static Download* still(u32 number) {
    for (size_t i = 0; i < app.prof.dls.n; i++) {
        Download* d = app.prof.dls.p[i];
        if (d->state == DL_ACTIVE && dl_login_waits(d) && d->login->number == number)
            return d;
    }
    return NULL;
}

/**
 * Get a name and a password for a download. The saved ones are taken without a question when they
 * go over an encrypted connection and were not refused; else the user decides in a dialog, which
 * offers them too.
 * @param w (Win*)
 * @param g (const DlLogin*) copied before anything is asked
 * @param both (Buf*)
 * @return (bool)
 */
static bool get_login(Win* w, const DlLogin* g, Buf* both) {
    Buf head = {0}, more = {0};
    char *origin = str_dupz(str_c(g->origin)), *url = str_dupz(str_c(g->url));
    const bool bare =
        !str_starts(str_c(origin), S("https:")) && !host_is_local(url_host_of(str_c(origin)));
    const bool again = g->tries > 0;
    buf_printf(&head, tr("Log in to " STR_FMT), STR_ARG(url_host_of(str_c(url))));
    buf_putc(&head, 0);
    buf_puts(&more, tr_text(S("The server of a download asks for a name and a password.")));
    buf_putc(&more, '\n');
    if (again)
        buf_puts(&more, tr_text(S("It did not take the last ones.\n")));
    if (*g->realm)
        buf_printf(&more, tr("The site says: " STR_FMT "\n"), STR_ARG(str_c(g->realm)));
    if (bare)
        buf_puts(&more, tr_text(S("The password will be sent without encryption.")));
    bool ok = !bare && !again && login_saved(w, str_c(origin), both);
    if (!ok && !w->closing)
        ok = login_dialog(w, head.p, str_trim(buf_str(&more)), str_c(url), both) == 1;
    buf_free(&head);
    buf_free(&more);
    free(origin);
    free(url);
    return ok;
}

/**
 * Ask the user for the downloads that wait for a name and a password, one after the other.
 * @return (void)
 */
void dl_login_pump(void) {
    static bool busy;
    if (busy)
        return;
    busy = true;
    for (size_t i = 0; i < app.prof.dls.n; i++) {
        Download* d = app.prof.dls.p[i];
        Win* w      = app_front();
        Buf both    = {0};
        if (d->state != DL_ACTIVE || !dl_login_waits(d) || !w || app.in_page)
            continue;
        const u32 number = d->login->number;
        const bool ok    = get_login(w, d->login, &both);
        d                = still(number);
        if (d) {
            d->login->waits = false;
            d->login->tries++;
            if (ok)
                put_auth(d->login, &both);
            download_login(d, ok);
        }
        secret_free(&both);
        break;
    }
    busy = false;
}
