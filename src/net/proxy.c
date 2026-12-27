#include "http.h"
#include <openssl/crypto.h>
#include <openssl/evp.h>

typedef enum { USE_SYSTEM, USE_NONE, USE_OWN } ProxyUse;

struct NetGate {
    atomic_int refs, use;
};

static struct {
    bool set;
    char how[512], login[2048];
} g_start;

/**
 * Read the address of a proxy: "http://host:port", "socks5://host:port", or without a scheme, which
 * is http.
 * @param text (Str)
 * @param p (Proxy*) gets kind, host and port; the host is malloc'd
 * @return (bool)
 */
static bool read_proxy(Str text, Proxy* p) {
    static const struct {
        const char* scheme;
        u8 kind;
        int port;
    } kinds[] = {{"http", OS_PROXY_HTTP, 80},
                 {"socks5", OS_PROXY_SOCKS5, 1080},
                 {"socks5h", OS_PROXY_SOCKS5, 1080},
                 {"socks", OS_PROXY_SOCKS5, 1080}};

    const ptrdiff_t at = str_find(text, S("://"));
    const Str scheme   = at < 0 ? S("http") : str_sub(text, 0, (size_t)at);
    Buf b              = {0};
    Url u;
    size_t k = 0;
    while (k < ARRAY_LEN(kinds) && !str_ieq(scheme, str_c(kinds[k].scheme)))
        k++;
    buf_puts(&b, S("ftp://"));
    buf_puts(&b, at < 0 ? text : str_sub(text, (size_t)at + 3, text.n));
    bool ok = k < ARRAY_LEN(kinds) && url_parse(buf_str(&b), NULL, &u);
    if (ok) {
        ok = u.host.n && u.host.n < 254 && u.path.n <= 1 && !u.has_query && !u.has_fragment &&
             !u.username.n && !u.password.n;
        if (ok)
            *p = (Proxy){.kind = kinds[k].kind,
                         .host = str_own(u.host),
                         .port = u.port >= 0                ? u.port
                                 : str_ends(text, S(":21")) ? 21
                                                            : kinds[k].port};
        url_free(&u);
    }
    buf_free(&b);
    return ok;
}

/**
 * Tell whether a text is the address of a proxy that can be used.
 * @param text (Str)
 * @return (bool)
 */
bool net_proxy_ok(Str text) {
    Proxy p;
    if (!read_proxy(text, &p))
        return false;
    str_free(&p.host);
    return true;
}

/**
 * Choose what every Net uses from the start that is made from now on.
 * @param how (Str) as in net_set_proxy
 * @param login (Str) "name:password", or empty
 * @return (void)
 */
void net_proxy_start(Str how, Str login) {
    g_start.set = true;
    snprintf(g_start.login, sizeof g_start.login, STR_FMT, STR_ARG(login));
    snprintf(g_start.how, sizeof g_start.how, STR_FMT, STR_ARG(how));
}

/**
 * Choose what requests go through from now on. What is under way another way is ended.
 * @param n (Net*)
 * @param how (Str) empty: as the system does; "direct": nothing; else the address of a proxy
 * @return (void)
 */
void net_set_proxy(Net* n, Str how) {
    Buf b = {0};
    buf_puts(&b, how);
    atomic_store(&n->gate->use, !how.n                     ? USE_SYSTEM
                                : str_eq(how, S("direct")) ? USE_NONE
                                                           : USE_OWN);
    post_cmd(n, (Cmd){.type = CMD_PROXY, .data = b});
}

/**
 * Say what a proxy is told that asks who we are.
 * @param n (Net*)
 * @param address (Str) of the proxy
 * @param user (Str)
 * @param password (Str)
 * @return (void)
 */
void net_proxy_login(Net* n, Str address, Str user, Str password) {
    Buf b = {0};
    if (str_find_ch(address, '\n') >= 0 || str_find_ch(user, '\n') >= 0)
        return;
    buf_reserve(&b, address.n + user.n + password.n + 3);
    buf_printf(&b, STR_FMT "\n" STR_FMT "\n", STR_ARG(address), STR_ARG(user));
    buf_puts(&b, password);
    post_cmd(n, (Cmd){.type = CMD_PROXY_LOGIN, .data = b});
}

/**
 * Tell whether a request has failed for want of a login since this was asked last.
 * @param n (Net*)
 * @param address (Buf*) gets that of the proxy
 * @return (bool)
 */
bool net_proxy_asks(Net* n, Buf* address) {
    pthread_mutex_lock(&n->mu);
    const bool asks = n->proxy_asks.n > 0;
    buf_puts(address, buf_str(&n->proxy_asks));
    n->proxy_asks.n = 0;
    pthread_mutex_unlock(&n->mu);
    return asks;
}

/**
 * Return what tells whether connections may go past a Net.
 * @param n (Net*)
 * @return (NetGate*) for net_gate_drop; it may outlive the Net
 */
NetGate* net_gate(Net* n) { return net_gate_share(n->gate); }

/**
 * Take another reference to a gate.
 * @param g (NetGate*) or NULL
 * @return (NetGate*) g
 */
NetGate* net_gate_share(NetGate* g) {
    if (g)
        atomic_fetch_add(&g->refs, 1);
    return g;
}

/**
 * Tell whether there is a proxy, so that nothing may connect by itself.
 * @param g (const NetGate*) or NULL
 * @return (bool)
 */
bool net_gate_shut(const NetGate* g) {
    const int use = g ? atomic_load(&g->use) : USE_NONE;
    OsProxy web = {0}, tls = {0};
    if (use != USE_SYSTEM)
        return use == USE_OWN;
    os_proxy(true, "", &tls);
    os_proxy(false, "", &web);
    return tls.kind || web.kind;
}

/**
 * Tell whether a name is the proxy's to look up, so that the system must not be asked for it.
 * @param n (Net*)
 * @param host (Str)
 * @return (bool)
 */
bool proxy_has_names(Net* n, Str host) {
    const int use = atomic_load(&n->gate->use);
    OsProxy web, tls;
    char name[256];
    if (use == USE_NONE || net_host_near(n, host) == NEAR_COMPUTER)
        return false;
    snprintf(name, sizeof name, STR_FMT, STR_ARG(host));
    os_proxy(false, name, &web);
    os_proxy(true, name, &tls);
    return use == USE_OWN || web.kind || tls.kind;
}

/**
 * Let go of a gate.
 * @param g (NetGate*)
 * @return (void)
 */
void net_gate_drop(NetGate* g) {
    if (g && atomic_fetch_sub(&g->refs, 1) == 1)
        free(g);
}

/**
 * Return the entry for a proxy, which stays there until the Net is gone.
 * @param n (Net*)
 * @param p (const Proxy*) kind, host and port
 * @return (Proxy*)
 */
Proxy* proxy_entry(Net* n, const Proxy* p) {
    Proxy* e = n->proxies;
    while (e && !(e->kind == p->kind && e->port == p->port && str_eq(e->host, p->host)))
        e = e->next;
    if (e)
        return e;
    e          = xmalloc(sizeof *e);
    *e         = (Proxy){.next   = n->proxies,
                         .number = n->proxies ? n->proxies->number + 1 : 1,
                         .kind   = p->kind,
                         .port   = p->port,
                         .host   = str_own(p->host)};
    n->proxies = e;
    return e;
}

/**
 * Overwrite and free a secret.
 * @param s (Str*)
 * @return (void)
 */
static void secret_drop(Str* s) {
    if (s->n)
        OPENSSL_cleanse((char*)s->p, s->n);
    str_free(s);
}

/**
 * Keep the login for a proxy, and tell it to the process that connects.
 * @param n (Net*)
 * @param p (Proxy*)
 * @param user (Str)
 * @param password (Str)
 * @return (void)
 */
void proxy_login(Net* n, Proxy* p, Str user, Str password) {
    secret_drop(&p->user);
    secret_drop(&p->password);
    if (user.n > PROXY_LOGIN_MOST || password.n > PROXY_LOGIN_MOST)
        return;
    p->user     = str_own(user);
    p->password = str_own(password);
    if (n->wire)
        netwire_proxy_login(n, p);
}

/**
 * Take over a login.
 * @param n (Net*)
 * @param text (Str) address, name and password, with line feeds between
 * @return (void)
 */
void proxy_login_text(Net* n, Str text) {
    const size_t a = (size_t)str_find_ch(text, '\n');
    const Str rest = str_sub(text, a + 1, text.n);
    const size_t b = (size_t)str_find_ch(rest, '\n');
    Proxy p;
    if (!read_proxy(str_sub(text, 0, a), &p))
        return;
    proxy_login(n, proxy_entry(n, &p), str_sub(rest, 0, b), str_sub(rest, b + 1, rest.n));
    str_free(&p.host);
}

/**
 * Tell whether a challenge offers the Basic scheme.
 * @param h (const Headers*)
 * @param name (Str) WWW-Authenticate or Proxy-Authenticate
 * @return (bool)
 */
bool basic_wanted(const Headers* h, Str name) {
    for (size_t i = 0; i < h->n; i++)
        if (str_ieq(h->p[i].name, name)) {
            Str v = h->p[i].value;
            for (size_t k = 0; k + 5 <= v.n; k++)
                if ((!k || v.p[k - 1] == ' ' || v.p[k - 1] == ',') &&
                    str_ieq(str_sub(v, k, k + 5), S("basic")))
                    return true;
        }
    return false;
}

/**
 * Append what says to a proxy of HTTP who we are (RFC 7617).
 * @param p (const Proxy*) with a login
 * @param out (Buf*)
 * @return (void)
 */
void proxy_basic(const Proxy* p, Buf* out) {
    Buf both = {0};
    buf_reserve(&both, p->user.n + p->password.n + 2);
    buf_puts(&both, p->user);
    buf_putc(&both, ':');
    buf_puts(&both, p->password);
    buf_puts(out, S("Basic "));
    buf_reserve(out, out->n + (both.n + 2) / 3 * 4 + 1);
    out->n += (size_t)EVP_EncodeBlock((u8*)out->p + out->n, (const u8*)both.p, (int)both.n);
    OPENSSL_cleanse(both.p, both.n);
    buf_free(&both);
}

/**
 * Note that a proxy wants to know who we are.
 * @param n (Net*)
 * @param p (const Proxy*)
 * @return (void)
 */
void proxy_asked(Net* n, const Proxy* p) {
    pthread_mutex_lock(&n->mu);
    n->proxy_asks.n = 0;
    buf_printf(&n->proxy_asks, "%s://" STR_FMT ":%d", p->kind == OS_PROXY_HTTP ? "http" : "socks5",
               STR_ARG(p->host), p->port);
    pthread_mutex_unlock(&n->mu);
}

/**
 * Return the proxy for a request.
 * @param n (Net*) that decides, so not in the process that only connects
 * @param tls (bool)
 * @param host (Str) of a parsed URL
 * @return (const Proxy*) NULL: it goes to the server itself
 */
const Proxy* proxy_for(Net* n, bool tls, Str host) {
    OsProxy found;
    char name[256];
    if (n->proxy_use == USE_NONE || net_host_near(n, host) == NEAR_COMPUTER)
        return NULL;
    if (n->proxy_use == USE_OWN)
        return n->own_proxy;
    if (host.n > 2 && host.p[0] == '[')
        host = str_sub(host, 1, host.n - 1);
    snprintf(name, sizeof name, STR_FMT, STR_ARG(host));
    os_proxy(tls, name, &found);
    return found.kind ? proxy_entry(n, &(Proxy){.kind = (u8)found.kind,
                                                .host = str_c(found.host),
                                                .port = found.port})
                      : NULL;
}

/**
 * End what is under way another way than it would go now, and use no connection again: who sees
 * both ways could join them by it. Without a proxy before and after there is nothing to do.
 * @param n (Net*)
 * @return (void)
 */
static void end_others(Net* n) {
    const bool before = n->proxied;
    n->proxied        = net_gate_shut(n->gate);
    if (!before && !n->proxied)
        return;
    ws_proxy_changed(n);
    fetches_proxy_changed(n);
    if (n->wire)
        netwire_proxy_changed(n);
    else
        doh_proxy_changed(n);
    conns_forget(n);
}

/**
 * Take over a choice.
 * @param n (Net*)
 * @param how (Str)
 * @return (void)
 */
void proxy_use(Net* n, Str how) {
    Proxy p      = {.kind = OS_PROXY_HTTP};
    n->own_proxy = NULL;
    n->proxy_use = !how.n ? USE_SYSTEM : str_eq(how, S("direct")) ? USE_NONE : USE_OWN;
    if (n->proxy_use == USE_OWN) {
        read_proxy(how, &p);
        n->own_proxy = proxy_entry(n, &p);
        str_free(&p.host);
    } else if (n->proxy_use == USE_SYSTEM)
        n->proxy_round = os_proxy_round();
    end_others(n);
}

/**
 * Look whether the user has changed the settings of the system.
 * @param n (Net*)
 * @return (void)
 */
void proxy_turn(Net* n) {
    if (n->proxy_use != USE_SYSTEM)
        return;
    const u32 round = os_proxy_round();
    if (round == n->proxy_round)
        return;
    n->proxy_round = round;
    end_others(n);
}

/**
 * Make what a new Net needs.
 * @param n (Net*)
 * @return (void)
 */
void proxy_begin(Net* n) {
    n->gate = xcalloc(1, sizeof *n->gate);
    atomic_init(&n->gate->refs, 1);
    if (!g_start.set || n->away)
        return;
    const Str login       = str_c(g_start.login);
    const ptrdiff_t colon = str_find_ch(login, ':');
    net_set_proxy(n, str_c(g_start.how));
    if (atomic_load(&n->gate->use) == USE_NONE)
        n->proxy_use = USE_NONE;
    if (colon > 0)
        net_proxy_login(n, str_c(g_start.how), str_sub(login, 0, (size_t)colon),
                        str_sub(login, (size_t)colon + 1, login.n));
}

/**
 * Forget all proxies. No connection may be left.
 * @param n (Net*)
 * @return (void)
 */
void proxy_free(Net* n) {
    while (n->proxies) {
        Proxy* p   = n->proxies;
        n->proxies = p->next;
        str_free(&p->host);
        secret_drop(&p->user);
        secret_drop(&p->password);
        free(p);
    }
    buf_free(&n->proxy_asks);
    net_gate_drop(n->gate);
}
