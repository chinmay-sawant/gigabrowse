#include "../../src/shell/linux_app.h"
#include "../test.h"
#include "own_bus.h"
#include "os.h"
#include <sys/mman.h>
#include <sys/stat.h>

typedef struct Fake {
    bool up, silent, refuses;
    int asked;
    char says[200];
    char url[300];
} Fake;

static Fake* fake;

/**
 * Answer a question about an address.
 * @param c (DBusConnection*)
 * @param m (DBusMessage*)
 * @return (void)
 */
static void serve(DBusConnection* c, DBusMessage* m) {
    DBusIter in, out, list;
    char text[200], *rest = text;
    g_dbus.message_iter_init(m, &in);
    snprintf(fake->url, sizeof fake->url, "%s", bus_get_text(&in));
    fake->asked++;
    if (fake->silent)
        return;
    DBusMessage* r = fake->refuses ? g_dbus.message_new_error(m, "org.example.No", "no")
                                   : g_dbus.message_new_method_return(m);
    if (!fake->refuses) {
        snprintf(text, sizeof text, "%s",
                 strstr(fake->url, ".out.example/") ? "direct://" : fake->says);
        g_dbus.message_iter_init_append(r, &out);
        g_dbus.message_iter_open_container(&out, T_ARRAY, "s", &list);
        for (char* one; *text && (one = strsep(&rest, "|"));)
            bus_put_text(&list, one);
        g_dbus.message_iter_close_container(&out, &list);
    }
    g_dbus.connection_send(c, r, NULL);
    g_dbus.message_unref(r);
    g_dbus.connection_flush(c);
}

/**
 * Be the portal until the bus is gone.
 * @return (void)
 */
static void play(void) {
    DBusConnection* c = own_bus_name("org.freedesktop.portal.Desktop");
    fake->up          = true;
    while (g_dbus.connection_read_write(c, 1000))
        for (DBusMessage* m; (m = g_dbus.connection_pop_message(c)) != NULL;) {
            const char* call = g_dbus.message_get_member(m);
            if (g_dbus.message_get_type(m) == T_CALL && call && !strcmp(call, "Lookup"))
                serve(c, m);
            g_dbus.message_unref(m);
        }
    _exit(0);
}

/**
 * Ask until there is an answer.
 * @param tls (bool)
 * @param host (const char*)
 * @return (OsProxy)
 */
static OsProxy wait_for(bool tls, const char* host) {
    const f64 end = now_ms() + 15000;
    OsProxy p;
    os_proxy(tls, host, &p);
    CHECK(p.script || !p.pending);
    for (; p.pending && now_ms() < end; os_proxy(tls, host, &p))
        usleep(5000);
    CHECK(!p.pending);
    return p;
}

/**
 * Check what is made of the answers of a portal; each is about a host that is new.
 * @return (void)
 */
static void test_answers(void) {
    static const struct {
        const char* says;
        OsProxyKind kind;
        const char* host;
        int port;
        bool script;
    } all[] = {{"direct://", OS_PROXY_NONE, "", 0, false},
               {"http://p.example:3128", OS_PROXY_HTTP, "p.example", 3128, false},
               {"http://a:b@p.example:3128/", OS_PROXY_HTTP, "p.example", 3128, false},
               {"socks5://[::1]:1080|direct://", OS_PROXY_SOCKS5, "::1", 1080, false},
               {"https://p.example:1|http://q.example:2", OS_PROXY_HTTP, "q.example", 2, false},
               {"https://p.example:1|direct://", OS_PROXY_NONE, "", 0, true},
               {"socks4://p.example:1", OS_PROXY_NONE, "", 0, true},
               {"http://p.example:99999", OS_PROXY_NONE, "p.example", 0, true},
               {"nonsense", OS_PROXY_NONE, "", 0, true},
               {"", OS_PROXY_NONE, "", 0, true}};

    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        char host[32];
        snprintf(host, sizeof host, "h%zu.example", i);
        snprintf(fake->says, sizeof fake->says, "%s", all[i].says);
        const OsProxy p = wait_for(true, host);
        CHECK(p.kind == all[i].kind && p.script == all[i].script);
        if (p.kind)
            CHECK(!strcmp(p.host, all[i].host) && p.port == all[i].port);
    }
    snprintf(fake->says, sizeof fake->says, "direct://");
    wait_for(false, "::1");
    CHECK_STR(str_c(fake->url), S("http://[::1]/"));
}

/**
 * Check that a change is noticed and that an answer is used again.
 * @return (void)
 */
static void test_change(void) {
    snprintf(fake->says, sizeof fake->says, "http://p.example:3128");
    CHECK(wait_for(true, "a.example").kind == OS_PROXY_HTTP);
    CHECK(wait_for(true, "a.out.example").kind == OS_PROXY_NONE);
    const int asked = fake->asked;
    CHECK(wait_for(true, "a.example").kind == OS_PROXY_HTTP && fake->asked == asked);
    CHECK(wait_for(false, "").kind == OS_PROXY_HTTP);
    CHECK_STR(str_c(fake->url), S("http://example.com/"));
    const u32 round = os_proxy_round();
    snprintf(fake->says, sizeof fake->says, "socks5://q.example:1");
    OsProxy p = {0};
    for (const f64 end = now_ms() + 20000; p.kind != OS_PROXY_SOCKS5 && now_ms() < end;) {
        usleep(50000);
        os_proxy(true, "a.example", &p);
        CHECK(p.kind);
    }
    CHECK(p.kind == OS_PROXY_SOCKS5 && os_proxy_round() != round);
}

/**
 * Check a portal that fails or says nothing: a proxy that is not known, and nobody waits long.
 * @return (void)
 */
static void test_failures(void) {
    fake->refuses = true;
    CHECK(wait_for(true, "refused.example").script);
    fake->refuses = false;
    fake->silent  = true;
    const f64 t   = now_ms();
    CHECK(wait_for(true, "silent.example").script);
    CHECK(wait_for(true, "silent2.example").script && wait_for(true, "silent3.example").script);
    CHECK(now_ms() - t < 9000);
    fake->silent = false;
}

/**
 * Check the environment: it counts before the desktop.
 * @return (void)
 */
static void test_environment(void) {
    OsProxy p;
    setenv("https_proxy", "http://env.example:7", 1);
    os_proxy(true, "a.example", &p);
    CHECK(p.kind == OS_PROXY_HTTP && p.port == 7 && !p.pending);
    os_proxy(false, "a.example", &p);
    CHECK(!p.kind && !p.script && os_proxy_round() == 0);
    unsetenv("https_proxy");
}

/**
 * Check files of KDE.
 * @param dir (const char*) a folder
 * @return (void)
 */
static void test_kde(const char* dir) {
    static const struct {
        const char *text, *host;
        OsProxyKind kind;
        int port;
        bool script;
    } all[] = {{"[Proxy Settings]\nProxyType=0\n", "k0.example", OS_PROXY_NONE, 0, false},
               {"[Other]\nProxyType=2\n[Proxy Settings][$i]\nProxyType[$i]=1\n"
                "httpsProxy=http://k.example 81\nNoProxyFor=.no.example\n",
                "k1.example", OS_PROXY_HTTP, 81, false},
               {"[Proxy Settings]\nProxyType=1\nhttpsProxy=http://k.example 81\n"
                "NoProxyFor=.no.example\n",
                "b.no.example", OS_PROXY_NONE, 0, false},
               {"[Proxy Settings]\nProxyType=1\nsocksProxy=socks://k.example:82\n"
                "NoProxyFor=c.example\nReversedException=true\n",
                "c.example", OS_PROXY_SOCKS5, 82, false},
               {"[Proxy Settings]\nProxyType=2\nProxy Config Script=/etc/x.pac\n", "d.example",
                OS_PROXY_NONE, 0, true},
               {"[Proxy Settings]\nProxyType=3\n", "e.example", OS_PROXY_NONE, 0, true}};

    char path[200];
    snprintf(path, sizeof path, "%s/kioslaverc", dir);
    setenv("XDG_CURRENT_DESKTOP", "KDE", 1);
    setenv("XDG_CONFIG_HOME", dir, 1);
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        char host[64];
        FILE* f = fopen(path, "w");
        fputs(all[i].text, f);
        fclose(f);
        snprintf(host, sizeof host, "%s", all[i].host);
        const OsProxy p = wait_for(true, host);
        CHECK(p.kind == all[i].kind && p.port == all[i].port && p.script == all[i].script);
        CHECK_STR(str_c(p.url), i == 4 ? S("file:///etc/x.pac") : S(""));
    }
    unlink(path);
}

/**
 * Run all tests.
 * @return (int) the exit status
 */
int main(void) {
    static const char* const names[] = {"http_proxy",  "HTTP_PROXY",      "https_proxy",
                                        "HTTPS_PROXY", "all_proxy",       "ALL_PROXY",
                                        "DISPLAY",     "WAYLAND_DISPLAY", "XDG_CURRENT_DESKTOP"};
    OwnBus own;
    OsProxy p;
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        unsetenv(names[i]);
    if (!own_bus_start(&own))
        fprintf(stderr, "no dbus-daemon: the portal was not tested\n");
    desktop_proxy_start();
    os_proxy(true, "a.example", &p);
    CHECK(!p.kind && !p.script);
    setenv("XDG_CURRENT_DESKTOP", "test", 1);
    desktop_proxy_start();
    p = wait_for(true, "early.example");
    CHECK(!p.kind && !p.script);
    fake = mmap(NULL, sizeof *fake, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    pid_t portal = bus_load() ? fork() : -1;
    if (!portal)
        play();
    if (portal > 0 && own_bus_waits(&fake->up)) {
        test_answers();
        test_change();
        test_failures();
        test_environment();
        kill(portal, SIGKILL);
        waitpid(portal, NULL, 0);
    }
    test_kde(own.dir);
    own_bus_end(&own);
    TEST_DONE();
}
