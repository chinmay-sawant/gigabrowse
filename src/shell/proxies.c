#include "dev.h"
#include "net.h"
#include "os.h"
#include "pages_priv.h"
#include "vault.h"
#include "window_priv.h"
#include <stdio.h>
#include <stdlib.h>

#define PART "proxy"
#define DIRECT "direct"

enum { AS_USUAL, NONE, OTHER, WAYS };

bool proxy_fixed;

static int typing = -1;
static bool bad;
static char typed[256];

static struct {
    Buf address, both;
    const Tab* by;
    const App* in;
    int tries;
} given;

/**
 * Return what was chosen for some sign-ins.
 * @param p (const Profile*)
 * @param jar (int) 0: for all that have no choice of their own
 * @return (const char*) empty: as usual; "direct"; or an address
 */
static const char* chosen(const Profile* p, int jar) {
    char key[16];
    snprintf(key, sizeof key, "%d", jar);
    const char* own = jar ? map_get(&p->set.jar_proxies, str_c(key)) : p->set.proxy;
    return own ? own : "";
}

/**
 * Keep a choice.
 * @param s (Settings*)
 * @param jar (int)
 * @param how (Str) empty: none
 * @return (void)
 */
void proxy_choose(Settings* s, int jar, Str how) {
    char key[16];
    if (how.n >= sizeof s->proxy)
        return;
    if (!jar) {
        snprintf(s->proxy, sizeof s->proxy, STR_FMT, STR_ARG(how));
        return;
    }
    snprintf(key, sizeof key, "%d", jar);
    free(map_get(&s->jar_proxies, str_c(key)));
    if (how.n)
        map_set(&s->jar_proxies, str_c(key), str_dupz(how));
    else
        map_del(&s->jar_proxies, str_c(key));
}

/**
 * Forget the choices of single spaces.
 * @param s (Settings*)
 * @return (void)
 */
void proxies_free(Settings* s) {
    for (size_t i = 0; i < s->jar_proxies.cap; i++)
        if (s->jar_proxies.ents[i].used)
            free(s->jar_proxies.ents[i].val);
    map_free(&s->jar_proxies);
}

/**
 * Hold a browser of the App at work to the proxy for its sign-ins.
 * @param b (Browser*) or NULL
 * @param jar (int)
 * @return (void)
 */
void proxy_hold(Browser* b, int jar) {
    const char* own = chosen(&app.prof, jar);
    if (b && browser_net(b) && !proxy_fixed)
        net_set_proxy(browser_net(b), str_c(*own ? own : app.prof.set.proxy));
}

/**
 * The same for all browsers.
 * @return (void)
 */
void proxies_apply(void) {
    proxy_hold(app.b, 0);
    for (size_t i = 0; i < app.jars.n; i++)
        proxy_hold(app.jars.p[i].b, app.jars.p[i].id);
}

/**
 * Connect without a proxy from now on, wherever nothing else was chosen.
 * @return (void)
 */
void proxy_go_without(void) {
    proxy_choose(&app.prof.set, 0, S(DIRECT));
    proxies_apply();
    profile_save_settings(&app.prof);
}

/**
 * A page of a tab could not be loaded: note whether the proxy wants to know who we are and the user
 * is the one to ask, which on a tab that a tool drives they are not.
 * @param t (Tab*)
 * @param err (Str)
 * @return (void)
 */
void proxy_failed(Tab* t, Str err) {
    t->proxy_asks = str_eq(err, S(NET_PROXY_ASKS)) && !dev_drives(t);
    if (t->proxy_asks)
        plat_wake();
}

/**
 * Tell whether a tab shows, or is about to show, that the proxy wants a login.
 * @param t (const Tab*)
 * @return (bool)
 */
static bool waits(const Tab* t) { return t->proxy_asks && (t->failed || t->failing); }

/**
 * Return a tab that waits for the login of a proxy.
 * @return (Tab*) or NULL
 */
static Tab* waiting_tab(void) {
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++)
            if (waits(app.wins.p[i]->tabs.p[k]))
                return app.wins.p[i]->tabs.p[k];
    return NULL;
}

/**
 * Append the address under which the login of a proxy is among the saved passwords.
 * @param address (Str) "socks5://host:port"
 * @param out (Buf*)
 * @return (void)
 */
static void saved_as(Str address, Buf* out) {
    buf_puts(out, S("http://"));
    buf_puts(out, str_sub(address, (size_t)str_find(address, S("://")) + 3, address.n));
}

/**
 * Forget the login that was given last.
 * @return (void)
 */
static void given_forget(void) {
    secret_free(&given.both);
    given.by = NULL;
}

/**
 * Tell all browsers what the proxy at an address is to be told.
 * @param address (Str)
 * @param both (Str) name, line feed, password
 * @return (void)
 */
static void tell_all(Str address, Str both) {
    const ptrdiff_t at = str_find_ch(both, '\n');
    const Str user     = at < 0 ? both : str_sub(both, 0, (size_t)at),
              pass     = at < 0 ? S("") : str_sub(both, (size_t)at + 1, both.n);
    for (size_t i = 0; i <= app.jars.n; i++) {
        Browser* b = i ? app.jars.p[i - 1].b : app.b;
        if (b && browser_net(b))
            net_proxy_login(browser_net(b), address, user, pass);
    }
}

/**
 * Get a name and a password for a proxy: the saved ones, once the user has proven that they are
 * theirs, else what they type.
 * @param w (Win*)
 * @param address (Str)
 * @param again (bool) it did not take the last ones
 * @param both (Buf*)
 * @return (bool)
 */
static bool get_login(Win* w, Str address, bool again, Buf* both) {
    Buf head = {0}, more = {0}, origin = {0};
    saved_as(address, &origin);
    const Str host = url_host_of(buf_str(&origin));
    buf_printf(&head, tr("Log in to " STR_FMT), STR_ARG(host));
    buf_putc(&head, 0);
    buf_puts(&more, tr_text(S("Your connections go through this proxy, and it asks for a name and "
                              "a password.")));
    buf_putc(&more, '\n');
    if (again)
        buf_puts(&more, tr_text(S("It did not take the last ones.\n")));
    if (!host_is_local(host))
        buf_puts(&more, tr_text(S("The password will be sent without encryption.")));
    bool ok = !again && login_saved(w, buf_str(&origin), both);
    if (!ok && !w->closing)
        ok = login_dialog(w, head.p, str_trim(buf_str(&more)), buf_str(&origin), both) == 1;
    buf_free(&head);
    buf_free(&more);
    buf_free(&origin);
    return ok;
}

/**
 * Load the tabs again that wait for a login.
 * @param go (bool) false: they go on showing that there is none
 * @return (void)
 */
static void answer_tabs(bool go) {
    EACH_TAB(t) {
        const bool did = waits(t);
        t->proxy_asks  = false;
        if (did && go)
            tab_reload(t);
    }
}

/**
 * Ask the user for the login of the proxy that a tab could not get through.
 * @param w (Win*)
 * @param t (Tab*) may be gone when this returns
 * @return (void)
 */
static void ask(Win* w, Tab* t) {
    Buf address = {0}, both = {0};
    if (!net_proxy_asks(browser_net(tab_browser(t)), &address)) {
        t->proxy_asks = false;
        return;
    }
    const bool again = given.tries && str_eq(buf_str(&address), buf_str(&given.address));
    const bool ok    = get_login(w, buf_str(&address), again, &both);
    given_forget();
    given.address.n = 0;
    given.tries     = ok ? given.tries + 1 : 0;
    if (ok) {
        buf_puts(&given.address, buf_str(&address));
        given.both = both;
        given.by   = t;
        given.in   = app_now;
        tell_all(buf_str(&address), buf_str(&both));
    } else
        secret_free(&both);
    answer_tabs(ok);
    buf_free(&address);
}

/**
 * Offer to save a login that has worked.
 * @param w (Win*)
 * @return (void)
 */
static void offer(Win* w) {
    Buf origin         = {0};
    const Str both     = buf_str(&given.both);
    const ptrdiff_t at = str_find_ch(both, '\n');
    const Str user     = str_sub(both, 0, (size_t)MAX(at, 0)),
              pass     = str_sub(both, (size_t)(at + 1), both.n);
    saved_as(buf_str(&given.address), &origin);
    const VaultVerdict is = app.prof.incognito || !app.prof.set.vault_offer || !pass.n
                                ? VAULT_SAME
                                : vault_judge(buf_str(&origin), user, pass);
    given.tries           = 0;
    if ((is == VAULT_NEW || is == VAULT_CHANGED) &&
        plat_dialog(w, 1, tr("Save the password of the proxy?"),
                    tr_text(S("It is kept with your other passwords. The browser asks you before "
                              "it uses it.")),
                    S(""), NULL, NULL) == 1)
        vault_put(buf_str(&origin), user, pass);
    buf_free(&origin);
    given_forget();
}

/**
 * Tell whether the tab for which a login was given has got through.
 * @param gone (bool*) it is not there any more, or has failed
 * @return (bool)
 */
static bool got_through(bool* gone) {
    EACH_TAB(t) {
        if (t != given.by)
            continue;
        *gone = !t->loading && t->failed;
        return !t->loading && !t->failed;
    }
    *gone = true;
    return false;
}

/**
 * Ask for the login that a proxy wants, and offer to save one that has worked.
 * @return (void)
 */
void proxies_pump(void) {
    static bool busy;
    Win* w = app_front();
    if (busy || !w || app.in_page)
        return;
    busy   = true;
    Tab* t = waiting_tab();
    if (t)
        ask(w, t);
    else if (given.by && given.in == app_now) {
        bool gone = false;
        if (got_through(&gone))
            offer(w);
        else if (gone)
            given_forget();
    }
    busy = false;
}

/**
 * Do what the address of the settings page asks for.
 * @param p (Profile*)
 * @param q (const Query*)
 * @return (void)
 */
void proxy_action(Profile* p, const Query* q) {
    const Str v = query_get(q, "proxy"), url = str_trim(query_get(q, "proxyurl")),
              whose = query_get(q, "proxyfor");
    const int n     = v.n ? atoi(v.p) : -1;
    const int jar   = whose.n ? atoi(whose.p) : n / WAYS;
    typing          = n >= 0 && n % WAYS == OTHER ? jar : -1;
    bad             = false;
    if (jar < 0 || (n < 0 && !url.n))
        return;
    if (url.n) {
        const bool ok = url.n < sizeof p->set.proxy && net_proxy_ok(url);
        snprintf(typed, sizeof typed, STR_FMT, STR_ARG(url));
        bad    = !ok;
        typing = ok ? -1 : jar;
        if (!ok)
            return;
        proxy_choose(&p->set, jar, url);
    } else if (n % WAYS != OTHER)
        proxy_choose(&p->set, jar, n % WAYS == NONE ? S(DIRECT) : S(""));
    else
        return;
    proxies_apply();
}

/**
 * Append the field for the address of a proxy.
 * @param o (Doc*)
 * @param jar (int)
 * @param now (const char*) what it is to begin with
 * @return (void)
 */
static void put_field(Doc* o, int jar, const char* now) {
    char number[16];
    Element* f = add(o->main, T_form, NULL);
    el_set(f, A_action, S("about:settings"));
    act_form(f);
    Element* whose = add(f, T_input, NULL);
    snprintf(number, sizeof number, "%d", jar);
    el_set(whose, A_type, S("hidden"));
    el_set(whose, A_name, S("proxyfor"));
    el_set(whose, A_value, str_c(number));
    Element* in = add(f, T_input, NULL);
    el_set(in, A_name, S("proxyurl"));
    el_set(in, ATOM("aria-label"), tr_text(S("Address of the proxy")));
    el_set(in, A_placeholder, S("socks5://proxy.example:1080"));
    el_set(in, A_autocomplete, S("off"));
    el_set(in, ATOM("spellcheck"), S("false"));
    el_set(in, A_value, str_c(bad ? typed : now));
    say(o->main, T_p, "sub",
        bad ? S("No proxy can be at this address: it has to begin with http:// or socks5://, "
                "without a password. Nothing was changed.")
            : S("Write http:// or socks5://, the name of the proxy and its port, and press "
                "Return. If it wants a password, you are asked for it later."));
}

/**
 * Append a row with the choices for some sign-ins.
 * @param p (Profile*)
 * @param o (Doc*)
 * @param jar (int)
 * @param title (const char*)
 * @return (void)
 */
static void put_row(Profile* p, Doc* o, int jar, const char* title) {
    const char* now  = chosen(p, jar);
    const bool open  = typing == jar;
    const bool none  = !strcmp(now, DIRECT);
    const bool other = *now && !none;
    Element* s       = setting(o, title);
    choice_at(s, PART, "proxy", jar * WAYS + AS_USUAL, !*now && !open,
              jar ? "As Above" : "As the System");
    choice_at(s, PART, "proxy", jar * WAYS + NONE, none && !open, "No Proxy");
    choice_at(s, PART, "proxy", jar * WAYS + OTHER, open, "Another");
    if (other && !open)
        say(el_first_child(s->n.parent), T_span, "sub", str_c(now));
    if (open)
        put_field(o, jar, other ? now : "");
}

/**
 * Append what the choice for all means.
 * @param how (const char*) see chosen
 * @param b (Buf*)
 * @return (bool) there is a proxy
 */
static bool put_meaning(const char* how, Buf* b) {
    OsProxy tls, web;
    if (!strcmp(how, DIRECT)) {
        buf_puts(b, tr_text(S("The browser connects to sites itself, whatever your system says.")));
        return false;
    }
    if (*how) {
        buf_printf(b, tr("Everything that the browser loads goes through %s."), how);
        return true;
    }
    net_system_proxy(true, "", &tls);
    net_system_proxy(false, "", &web);
    const OsProxy* is = tls.kind ? &tls : &web;
    if (tls.pending || web.pending)
        buf_puts(b, tr_text(S("The browser is asking your system whether it has a proxy. Until it "
                              "knows, it connects to no site.")));
    else if (tls.url[0] && net_scripts_work())
        buf_puts(b,
                 tr_text(S("Your system finds its proxy with a script (PAC). The browser runs it "
                           "in a process that can do nothing else, and asks it for each site.")));
    else if (is->kind)
        buf_printf(b, tr("Your system has a proxy, and the browser uses it: %s."), is->host);
    else if (tls.script || web.script)
        buf_puts(b, tr_text(S("Your system finds its proxy in a way that the browser cannot "
                              "follow, so it connects to no site. Choose \"Another\" and write "
                              "the address of the proxy, or \"No Proxy\" to go without it.")));
    else
        buf_puts(b, tr_text(S("Your system has no proxy, so the browser connects to sites "
                              "itself.")));
    return is->kind || tls.script || web.script;
}

/**
 * Build the part of the settings about proxies.
 * @param p (Profile*)
 * @param o (Doc*)
 * @return (void)
 */
void proxy_settings(Profile* p, Doc* o) {
    int jars[SPACE_MAX];
    Buf b       = {0};
    const int n = p == &app.prof ? jars_list(jars) : 0;
    el_set(say(o->main, T_h2, NULL, S("Proxy")), A_id, S(PART));
    if (proxy_fixed) {
        say(o->main, T_p, "dim sub",
            S("Which proxy is used was said when the browser was started, and holds until it "
              "quits."));
        return;
    }
    put_row(p, o, 0, "Connect through");
    bool any = put_meaning(p->set.proxy, &b);
    for (int i = 0; i < n; i++) {
        Buf names = {0};
        if (!jars[i])
            continue;
        jar_names(jars[i], -1, &names);
        buf_putc(&names, 0);
        put_row(p, o, jars[i], names.p);
        const char* how = chosen(p, jars[i]);
        any |= *how && strcmp(how, DIRECT);
        buf_free(&names);
    }
    if (any) {
        buf_putc(&b, ' ');
        buf_puts(&b, tr_text(S("A proxy sees the names of the sites you open, and looks up their "
                               "addresses. If it does not answer, sites do not open: the browser "
                               "never goes around it. Behind it, HTTP/3 is off, and calls that "
                               "connect browsers directly do not work.")));
    }
    say(o->main, T_p, "dim sub", buf_str(&b));
    buf_free(&b);
    typing = -1;
    bad    = false;
}
