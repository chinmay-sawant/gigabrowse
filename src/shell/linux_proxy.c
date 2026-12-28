#include "linux_app.h"
#include "linux_bus.h"
#include "os.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

enum { ASK_MS = 5000, HOLDS_MS = 10000, AGAIN_MS = 3000, HOSTS_MOST = 4000 };

#define ANYWHERE "example.com"

typedef struct DeskAnswer {
    OsProxy is;
    bool known, asked;
    f64 until;
} DeskAnswer;

typedef struct Wish {
    struct Wish* next;
    char key[260];
} Wish;

static struct {
    pthread_mutex_t lock;
    pthread_cond_t more;
    bool runs;
    Map found;
    Wish *head, *tail;
    OsProxy any;
    u32 round;
} g = {.lock = PTHREAD_MUTEX_INITIALIZER, .more = PTHREAD_COND_INITIALIZER};

static bool has_bus;
static DBusConnection* bus;
static f64 silent_until;

/**
 * Return the value of a key in the part of a file that is about proxies.
 * @param file (Str)
 * @param key (Str)
 * @return (Str) empty when it is not there
 */
static Str kde_value(Str file, Str key) {
    bool inside = false;
    while (file.n) {
        const ptrdiff_t end = str_find_ch(file, '\n');
        const Str line      = str_trim(end < 0 ? file : str_sub(file, 0, (size_t)end));
        file                = end < 0 ? S("") : str_sub(file, (size_t)end + 1, file.n);
        const ptrdiff_t eq  = str_find_ch(line, '=');
        if (line.n && line.p[0] == '[')
            inside = str_starts(line, S("[Proxy Settings]"));
        else if (inside && eq > 0) {
            Str name             = str_sub(line, 0, (size_t)eq);
            const ptrdiff_t mark = str_find_ch(name, '[');
            if (mark >= 0)
                name = str_sub(name, 0, (size_t)mark);
            if (str_eq(str_trim(name), key))
                return str_trim(str_sub(line, (size_t)eq + 1, line.n));
        }
    }
    return S("");
}

/**
 * Take the proxy for a host out of KDE's settings.
 * @param file (Str)
 * @param tls (bool)
 * @param host (const char*)
 * @param out (OsProxy*) zeroed
 * @return (bool) false: nothing is said there
 */
static bool kde_read(Str file, bool tls, const char* host, OsProxy* out) {
    const Str type = kde_value(file, S("ProxyType"));
    if (!type.n)
        return false;
    if (str_eq(type, S("0")) || str_eq(type, S("4")))
        return true;
    out->script = true;
    if (str_eq(type, S("2"))) {
        const Str at = kde_value(file, S("Proxy Config Script"));
        snprintf(out->url, sizeof out->url, "%s" STR_FMT, at.n && at.p[0] == '/' ? "file://" : "",
                 STR_ARG(at));
    }
    if (!str_eq(type, S("1")))
        return true;
    Buf url  = {0};
    Str name = kde_value(file, tls ? S("httpsProxy") : S("httpProxy"));
    name     = name.n ? name : kde_value(file, S("socksProxy"));
    for (size_t i = 0; i < name.n; i++)
        buf_putc(&url, name.p[i] == ' ' ? ':' : name.p[i]);
    const bool listed = os_proxy_except(kde_value(file, S("NoProxyFor")), str_c(host));
    const bool turned = str_ieq(kde_value(file, S("ReversedException")), S("true"));
    *out              = (OsProxy){0};
    if (url.n && listed == turned)
        os_proxy_parse(buf_str(&url), out);
    buf_free(&url);
    return true;
}

/**
 * Look into the settings of KDE, those of the user before those of the computer.
 * @param tls (bool)
 * @param host (const char*)
 * @param out (OsProxy*)
 * @return (bool) false: it is another desktop, or nothing is said there
 */
static bool kde_ask(bool tls, const char* host, OsProxy* out) {
    const char *desk = getenv("XDG_CURRENT_DESKTOP"), *dir = getenv("XDG_CONFIG_HOME"),
               *home = getenv("HOME");
    char own[1024];
    bool said = false;
    if (!desk || !strstr(desk, "KDE"))
        return false;
    snprintf(own, sizeof own, "%s%s/kioslaverc",
             dir && *dir ? dir
             : home      ? home
                         : "",
             dir && *dir ? "" : "/.config");
    const char* const files[] = {own, "/etc/xdg/kioslaverc"};
    for (size_t i = 0; i < ARRAY_LEN(files) && !said; i++) {
        Buf file = {0};
        said     = file_read(files[i], &file) && kde_read(buf_str(&file), tls, host, out);
        buf_free(&file);
    }
    return said;
}

/**
 * Choose the first usable proxy of an answer, never none in the place of one that is not.
 * @param m (DBusMessage*)
 * @param out (OsProxy*)
 * @return (void)
 */
static void take_list(DBusMessage* m, OsProxy* out) {
    static const Str known[] = {S("http://"), S("socks5://"), S("socks://")};
    DBusIter it, list;
    *out = (OsProxy){.script = true};
    if (!g_dbus.message_iter_init(m, &it) || g_dbus.message_iter_get_arg_type(&it) != T_ARRAY)
        return;
    g_dbus.message_iter_recurse(&it, &list);
    for (bool first = true; g_dbus.message_iter_get_arg_type(&list) == T_STRING; first = false) {
        const Str one = str_c(bus_get_text(&list));
        OsProxy p     = {0};
        if (str_starts(one, S("direct:"))) {
            out->script = !first;
            return;
        }
        for (size_t i = 0; i < ARRAY_LEN(known); i++)
            if (str_starts(one, known[i]))
                os_proxy_parse(one, &p);
        if (p.kind) {
            *out = p;
            return;
        }
    }
}

/**
 * Tell whether an error says that there is no portal, or one that knows nothing of proxies.
 * @param name (const char*) or NULL
 * @return (bool)
 */
static bool no_portal(const char* name) {
    static const char* const all[] = {"ServiceUnknown", "NameHasNoOwner",
                                      "UnknownMethod",  "UnknownInterface",
                                      "UnknownObject",  "Spawn.ServiceNotFound"};
    static const char prefix[]     = "org.freedesktop.DBus.Error.";
    if (!name || strncmp(name, prefix, sizeof prefix - 1))
        return false;
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        if (!strcmp(name + sizeof prefix - 1, all[i]))
            return true;
    return false;
}

/**
 * Ask the portal.
 * @param url (const char*)
 * @param out (OsProxy*)
 * @return (bool) false: the connection to the bus was lost
 */
static bool portal_ask(const char* url, OsProxy* out) {
    DBusError e;
    DBusIter it;
    g_dbus.error_init(&e);
    if (!bus && !(bus = g_dbus.bus_get_private(0, &e))) {
        g_dbus.error_free(&e);
        return true;
    }
    g_dbus.connection_set_exit_on_disconnect(bus, 0);
    DBusMessage* m = g_dbus.message_new_method_call(
        "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.ProxyResolver", "Lookup");
    g_dbus.message_iter_init_append(m, &it);
    bus_put_text(&it, url);
    DBusMessage* r  = g_dbus.connection_send_with_reply_and_block(bus, m, ASK_MS, &e);
    const bool lost = !r && e.name && !strcmp(e.name, "org.freedesktop.DBus.Error.Disconnected");
    if (r) {
        take_list(r, out);
        g_dbus.message_unref(r);
    } else {
        out->script = !no_portal(e.name);
        if (e.name && !strcmp(e.name, "org.freedesktop.DBus.Error.NoReply"))
            silent_until = now_ms() + AGAIN_MS;
        LOGI("proxy", "%s: %s", e.name ? e.name : "?", e.message ? e.message : "");
    }
    g_dbus.message_unref(m);
    g_dbus.error_free(&e);
    while ((m = lost ? NULL : g_dbus.connection_pop_message(bus)))
        g_dbus.message_unref(m);
    if (lost) {
        g_dbus.connection_close(bus);
        g_dbus.connection_unref(bus);
        bus = NULL;
    }
    return !lost;
}

/**
 * Find out which way leads to a host.
 * @param key (const char*)
 * @param out (OsProxy*)
 * @return (void)
 */
static void ask(const char* key, OsProxy* out) {
    const char* host = key + 1;
    char url[300];
    *out = (OsProxy){0};
    if (kde_ask(*key == 's', host, out) || !has_bus)
        return;
    if (now_ms() < silent_until) {
        out->script = true;
        return;
    }
    const bool v6 = strchr(host, ':') != NULL;
    snprintf(url, sizeof url, "%s://%s%s%s/", *key == 's' ? "https" : "http", v6 ? "[" : "",
             *host ? host : ANYWHERE, v6 ? "]" : "");
    if (!portal_ask(url, out))
        portal_ask(url, out);
}

/**
 * Keep an answer.
 * @param key (const char*)
 * @param is (const OsProxy*)
 * @return (void)
 */
static void keep(const char* key, const OsProxy* is) {
    DeskAnswer* a = map_get(&g.found, str_c(key));
    if (!a)
        return;
    const bool other = a->known && (a->is.kind != is->kind || a->is.port != is->port ||
                                    a->is.script != is->script || strcmp(a->is.host, is->host) ||
                                    strcmp(a->is.url, is->url));
    const f64 until  = now_ms() + (is->script ? AGAIN_MS : HOLDS_MS);
    *a               = (DeskAnswer){.is = *is, .known = true, .until = until};
    g.any            = (OsProxy){0};
    g.round += other;
    for (size_t i = 0; i < g.found.cap; i++) {
        DeskAnswer* b = g.found.ents[i].used ? g.found.ents[i].val : NULL;
        if (b && other && b != a)
            b->until = 0;
        if (b && b->known && (b->is.kind || (b->is.script && !g.any.kind)))
            g.any = b->is;
    }
}

/**
 * Thread: ask what is wanted for as long as the program runs.
 * @param ud (void*)
 * @return (void*)
 */
static void* desk_main(void* ud) {
    os_thread_name("proxy of the desktop");
    pthread_mutex_lock(&g.lock);
    for (;;) {
        while (!g.head)
            pthread_cond_wait(&g.more, &g.lock);
        Wish* w = g.head;
        g.head  = w->next;
        pthread_mutex_unlock(&g.lock);
        OsProxy is;
        ask(w->key, &is);
        pthread_mutex_lock(&g.lock);
        keep(w->key, &is);
        free(w);
    }
    return NULL;
}

/**
 * Have the thread ask for a host; the lock is held.
 * @param key (const char*)
 * @return (void)
 */
static void wish(const char* key) {
    Wish* w = xcalloc(1, sizeof *w);
    snprintf(w->key, sizeof w->key, "%s", key);
    if (g.head)
        g.tail->next = w;
    else
        g.head = w;
    g.tail = w;
    if (!g.runs)
        g.runs = os_thread(desk_main, NULL, 0);
    pthread_cond_signal(&g.more);
}

/**
 * Say what is known about a host, and have it asked for when that is nothing or old.
 * @param tls (bool)
 * @param host (const char*) empty: hosts that are no exception, and a proxy that any host has
 * @param out (OsProxy*)
 * @return (void)
 */
static void find(bool tls, const char* host, OsProxy* out) {
    char key[260];
    snprintf(key, sizeof key, "%c%s", tls ? 's' : 'p', host);
    pthread_mutex_lock(&g.lock);
    DeskAnswer* a = map_get(&g.found, str_c(key));
    if (!a) {
        if (g.found.n >= HOSTS_MOST) {
            for (size_t i = 0; i < g.found.cap; i++)
                if (g.found.ents[i].used)
                    free(g.found.ents[i].val);
            map_free(&g.found);
        }
        map_set(&g.found, str_c(key), a = xcalloc(1, sizeof *a));
    }
    if (!a->asked && now_ms() >= a->until) {
        a->asked = true;
        wish(key);
    }
    *out = a->known ? a->is : (OsProxy){.script = true, .pending = true};
    if (!*host && !out->kind && !out->script)
        *out = g.any;
    pthread_mutex_unlock(&g.lock);
}

/**
 * Return a number that is another one after the desktop has changed its mind.
 * @return (u32)
 */
static u32 round_now(void) {
    OsProxy is;
    find(true, "", &is);
    pthread_mutex_lock(&g.lock);
    const u32 round = g.round;
    pthread_mutex_unlock(&g.lock);
    return round;
}

/**
 * Have the proxy of the desktop count from now on, if there is a desktop.
 * @return (void)
 */
void desktop_proxy_start(void) {
    static const OsDesktop how    = {find, round_now};
    static const char* const is[] = {"XDG_CURRENT_DESKTOP", "WAYLAND_DISPLAY", "DISPLAY"};
    bool there                    = false;
    for (size_t i = 0; i < ARRAY_LEN(is); i++)
        there |= getenv(is[i]) && *getenv(is[i]);
    if (!there)
        return;
    const char* at = getenv("DBUS_SESSION_BUS_ADDRESS");
    has_bus        = at && *at && bus_load();
    os_proxy_desktop(&how);
}
