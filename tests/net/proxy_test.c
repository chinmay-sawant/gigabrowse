#include "apart.h"
#include "proxy_server.h"
#include <netdb.h>
#include <signal.h>
#ifdef __APPLE__
#define Point MacPoint
#define Rect MacRect
#include <SystemConfiguration/SystemConfiguration.h>
#undef Point
#undef Rect
#endif

static atomic_int system_asked;
static Srv web, tls, sockets, names;
static atomic_int datagrams;
static int udp_port;

/**
 * Find nothing, and count, in the place of the function of the system.
 * @param host (const char*)
 * @param service (const char*)
 * @param hints (const struct addrinfo*)
 * @param res (struct addrinfo**)
 * @return (int)
 */
int getaddrinfo(const char* host, const char* service, const struct addrinfo* hints,
                struct addrinfo** res) {
    atomic_fetch_add(&system_asked, 1);
    return EAI_NONAME;
}

typedef struct Setting {
    int web, tls, socks;
    const char* except;
    bool script;
} Setting;

#ifdef __APPLE__
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static Setting g_setting;

/**
 * Say that the settings may have changed, in the place of the function of the system.
 * @param token (int)
 * @param check (int*)
 * @return (uint32_t)
 */
uint32_t notify_check(int token, int* check) {
    *check = 1;
    return 0;
}

/**
 * Add one proxy to settings.
 * @param d (CFMutableDictionaryRef)
 * @param on (CFStringRef)
 * @param host (CFStringRef)
 * @param port (CFStringRef)
 * @param number (int) 0: it is off
 * @return (void)
 */
static void put_proxy(CFMutableDictionaryRef d, CFStringRef on, CFStringRef host, CFStringRef port,
                      int number) {
    const int yes = number > 0;
    CFNumberRef a = CFNumberCreate(NULL, kCFNumberIntType, &yes),
                b = CFNumberCreate(NULL, kCFNumberIntType, &number);
    CFDictionarySetValue(d, on, a);
    CFDictionarySetValue(d, host, CFSTR("127.0.0.1"));
    CFDictionarySetValue(d, port, b);
    CFRelease(a);
    CFRelease(b);
}

/**
 * Give our settings in the place of those of the system.
 * @param store (SCDynamicStoreRef)
 * @return (CFDictionaryRef)
 */
CFDictionaryRef SCDynamicStoreCopyProxies(SCDynamicStoreRef store) {
    pthread_mutex_lock(&g_lock);
    const Setting s = g_setting;
    pthread_mutex_unlock(&g_lock);
    CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                                         &kCFTypeDictionaryValueCallBacks);
    put_proxy(d, kSCPropNetProxiesHTTPEnable, kSCPropNetProxiesHTTPProxy, kSCPropNetProxiesHTTPPort,
              s.web);
    put_proxy(d, kSCPropNetProxiesHTTPSEnable, kSCPropNetProxiesHTTPSProxy,
              kSCPropNetProxiesHTTPSPort, s.tls);
    put_proxy(d, kSCPropNetProxiesSOCKSEnable, kSCPropNetProxiesSOCKSProxy,
              kSCPropNetProxiesSOCKSPort, s.socks);
    if (s.script)
        CFDictionarySetValue(d, kSCPropNetProxiesProxyAutoConfigEnable, kCFBooleanTrue);
    if (s.except) {
        CFStringRef all = CFStringCreateWithCString(NULL, s.except, kCFStringEncodingUTF8);
        CFArrayRef list = CFStringCreateArrayBySeparatingStrings(NULL, all, CFSTR(","));
        CFDictionarySetValue(d, kSCPropNetProxiesExceptionsList, list);
        CFRelease(list);
        CFRelease(all);
    }
    return d;
}

/**
 * Change the settings of the system, as far as this program sees them.
 * @param s (Setting)
 * @return (void)
 */
static void set_system(Setting s) {
    pthread_mutex_lock(&g_lock);
    g_setting = s;
    pthread_mutex_unlock(&g_lock);
}
#endif

/**
 * Accept a WebSocket, say one thing and wait for its end.
 * @param p (Peer*)
 * @return (void)
 */
static void serve_socket_once(Peer* p) {
    Buf carry = {0}, b = {0};
    SReq r;
    u8 md[EVP_MAX_MD_SIZE], text[64];
    unsigned n = 0;
    char junk[64];
    if (!peer_request(p, &r, &carry))
        return;
    buf_puts(&b, headers_get(&r.h.h, S("Sec-WebSocket-Key")));
    buf_puts(&b, S("258EAFA5-E914-47DA-95CA-C5AB0DC85B11"));
    EVP_Digest(b.p, b.n, md, &n, EVP_sha1(), NULL);
    EVP_EncodeBlock(text, md, (int)n);
    b.n = 0;
    buf_printf(&b,
               "HTTP/1.1 101 Go\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
               "Sec-WebSocket-Accept: %s\r\n\r\n\x81\x02hi",
               text);
    peer_write(p, buf_str(&b));
    while (peer_read(p, junk, sizeof junk) > 0) {
    }
    buf_free(&b);
    buf_free(&carry);
    sreq_free(&r);
}

/**
 * Be a name server over HTTPS for which every name is this computer.
 * @param p (Peer*)
 * @return (void)
 */
static void serve_names(Peer* p) {
    Buf carry = {0};
    SReq r;
    for (bool on = true; on && peer_request(p, &r, &carry);) {
        const u8* q = (const u8*)r.body.p;
        size_t end  = 12;
        Buf o = {0}, a = {0};
        while (end < r.body.n && q[end])
            end += q[end] + 1u;
        const bool v4 = q[end + 2] == 1;
        buf_put(&a, (u8[]){0, 0, 0x81, 0x80, 0, 1, 0, v4, 0, 0, 0, 0}, 12);
        buf_put(&a, q + 12, end + 5 - 12);
        if (v4)
            buf_put(&a, (u8[]){0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 127, 0, 0, 1}, 16);
        buf_printf(&o, "HTTP/1.1 200 Yes\r\nContent-Length: %zu\r\n\r\n", a.n);
        buf_puts(&o, buf_str(&a));
        on = peer_write(p, buf_str(&o));
        buf_free(&a);
        buf_free(&o);
        sreq_free(&r);
    }
    buf_free(&carry);
}

/**
 * Thread: count datagrams.
 * @param ud (void*) the socket
 * @return (void*)
 */
static void* count_datagrams(void* ud) {
    const int fd = (int)(intptr_t)ud;
    char b[2048];
    while (recv(fd, b, sizeof b, 0) > 0)
        atomic_fetch_add(&datagrams, 1);
    return NULL;
}

typedef struct Count {
    int servers, out, asked;
} Count;

/**
 * Return how many connections there have been, how many of them the proxy made, and how many names
 * were looked up here.
 * @return (Count)
 */
static Count count(void) {
    return (Count){atomic_load(&web.conns) + atomic_load(&tls.conns) + atomic_load(&sockets.conns) +
                       atomic_load(&names.conns),
                   atomic_load(&g_proxy.out), atomic_load(&system_asked)};
}

/**
 * Check that what has come to the servers since a count came from the proxy.
 * @param since (Count)
 * @param through (int) so many connections, or -1: one at least
 * @return (void)
 */
static void check_through(Count since, int through) {
    const Count now = count();
    CHECK(now.servers - since.servers == now.out - since.out);
    CHECK(through < 0 ? now.out > since.out : now.out - since.out == through);
    CHECK(now.asked == since.asked);
}

/**
 * Load an address as an image of a page.
 * @param n (Net*)
 * @param url (Str)
 * @return (Res)
 */
static Res load(Net* n, Str url) {
    return get(n, (NetFetch){.url        = url,
                             .top_origin = S("http://top.example"),
                             .cache      = CACHE_NO_STORE,
                             .mode       = MODE_NO_CORS,
                             .dest       = S("image")});
}

/**
 * Load an address and check how that ends.
 * @param n (Net*)
 * @param url (Str)
 * @param error (const char*) how it has to begin; empty: none
 * @return (void)
 */
static void check_load(Net* n, Str url, const char* error) {
    Res r         = load(n, url);
    const bool ok = *error ? str_starts(str_c(r.err), str_c(error)) : !r.err[0] && r.status == 200;
    CHECK(ok);
    if (!ok)
        fprintf(stderr, "  " STR_FMT ": \"%s\", status %d\n", STR_ARG(url), r.err, r.status);
    res_free(&r);
}

typedef struct Talk {
    bool open, heard, failed, closed;
} Talk;

/**
 * WsCallbacks.open.
 * @param ud (void*)
 * @param protocol (Str)
 * @param extensions (Str)
 * @return (void)
 */
static void on_open(void* ud, Str protocol, Str extensions) { ((Talk*)ud)->open = true; }

/**
 * WsCallbacks.message.
 * @param ud (void*)
 * @param data (Str)
 * @param binary (bool)
 * @return (void)
 */
static void on_message(void* ud, Str data, bool binary) {
    ((Talk*)ud)->heard = str_eq(data, S("hi"));
}

/**
 * WsCallbacks.closed.
 * @param ud (void*)
 * @param code (int)
 * @param reason (Str)
 * @param clean (bool)
 * @return (void)
 */
static void on_closed(void* ud, int code, Str reason, bool clean) { ((Talk*)ud)->closed = true; }

/**
 * WsCallbacks.error.
 * @param ud (void*)
 * @return (void)
 */
static void on_error(void* ud) { ((Talk*)ud)->failed = true; }

/**
 * Open a WebSocket.
 * @param n (Net*)
 * @param url (Str)
 * @param t (Talk*)
 * @return (WsConn*)
 */
static WsConn* talk(Net* n, Str url, Talk* t) {
    *t = (Talk){0};
    return ws_connect(n, url, NULL, 0, S("http://top.example"),
                      &(WsCallbacks){t, on_open, on_message, on_closed, on_error});
}

/**
 * Load all kinds of things through the proxy.
 * @param n (Net*)
 * @param socks (bool)
 * @return (void)
 */
static void test_through(Net* n, bool socks) {
    Count c     = count();
    const int s = atomic_load(&g_proxy.socks), a = atomic_load(&g_proxy.asks),
              t = atomic_load(&g_proxy.connects);
    Talk k;
    check_load(n, U("http://plain.t.example:%d/resp?id=p&body=x", web.port), "");
    CHECK_STR(proxy_last(), U("plain.t.example:%d", web.port));
    check_load(n, U("http://plain.t.example:%d/resp?id=p&body=y", web.port), "");
    check_through(c, -1);
    c = count();
    check_load(n, U("https://safe.t.example:%d/resp?body=x", tls.port), "");
    CHECK_STR(proxy_last(), U("safe.t.example:%d", tls.port));
    check_load(n, U("https://safe.t.example:%d/resp?body=x", tls.port), "");
    check_through(c, 1);
    c = count();
    check_load(n, U("http://192.0.2.7:%d/resp?body=x", web.port), "");
    CHECK_STR(proxy_last(), U("192.0.2.7:%d", web.port));
    WsConn* w = talk(n, U("ws://talk.t.example:%d/", sockets.port), &k);
    CHECK(res_spin(n, &k.heard, 5000));
    CHECK_STR(proxy_last(), U("talk.t.example:%d", sockets.port));
    ws_free(w);
    check_through(c, 2);
    CHECK((atomic_load(&g_proxy.socks) > s) == socks);
    CHECK((atomic_load(&g_proxy.asks) > a) == !socks);
    CHECK((atomic_load(&g_proxy.connects) > t) == !socks);
}

/**
 * Check that a proxy that fails, in whatever way, is not gone around.
 * @param n (Net*)
 * @param socks (bool)
 * @return (void)
 */
static void test_failures(Net* n, bool socks) {
    static const struct {
        ProxyMode mode;
        const char *tls, *web;
    } all[] = {{PROXY_HANGS_UP, "proxy: ", "http: "},
               {PROXY_ASKS, NET_PROXY_ASKS, NET_PROXY_ASKS},
               {PROXY_REFUSES, "proxy: ", NULL},
               {PROXY_NO_SERVER, "connect: the proxy", NULL}};

    Talk k;
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        const Count c = count();
        atomic_store(&g_proxy.mode, all[i].mode);
        check_load(n, U("https://f%zu.t.example:%d/", i, tls.port), all[i].tls);
        if (socks || all[i].web)
            check_load(n, U("http://f%zu.t.example:%d/", i, web.port),
                       socks ? all[i].tls : all[i].web);
        WsConn* w = talk(n, U("ws://f%zu.t.example:%d/", i, sockets.port), &k);
        CHECK(res_spin(n, &k.closed, 5000) && k.failed && !k.open);
        ws_free(w);
        check_through(c, 0);
    }
    atomic_store(&g_proxy.mode, PROXY_WORKS);
}

/**
 * Check that a proxy is told who we are, and that it is known which one asks.
 * @param how (Str) the proxy
 * @param odd (const char*) the error when it wants a kind of login that we do not know
 * @return (void)
 */
static void test_login(Str how, const char* odd) {
    Net* n        = net_new(&(NetConfig){0});
    Buf at        = {0};
    const Count c = count();
    Talk k;
    net_set_proxy(n, how);
    atomic_store(&g_proxy.mode, PROXY_ASKS);
    CHECK(!net_proxy_asks(n, &at));
    check_load(n, U("https://l.t.example:%d/resp?body=x", tls.port), NET_PROXY_ASKS);
    CHECK(net_proxy_asks(n, &at) && !net_proxy_asks(n, &at));
    CHECK_STR(buf_str(&at), how);
    net_proxy_login(n, buf_str(&at), S("me"), S("wrong"));
    check_load(n, U("https://l.t.example:%d/resp?body=x", tls.port), NET_PROXY_ASKS);
    check_load(n, U("http://l.t.example:%d/resp?body=x", web.port), NET_PROXY_ASKS);
    at.n = 0;
    CHECK(net_proxy_asks(n, &at));
    check_through(c, 0);
    net_proxy_login(n, S("http://127.0.0.1:1"), S("x"), S("y"));
    net_proxy_login(n, buf_str(&at), S("me"), S("a b:c"));
    check_load(n, U("https://l.t.example:%d/resp?body=x&id=lt", tls.port), "");
    check_load(n, U("http://l.t.example:%d/resp?body=x&id=lw", web.port), "");
    check_load(n, U("http://l.t.example:%d/resp?body=x&id=lw", web.port), "");
    WsConn* w = talk(n, U("ws://l.t.example:%d/", sockets.port), &k);
    CHECK(res_spin(n, &k.heard, 5000));
    ws_free(w);
    check_through(c, -1);
    CHECK(!net_proxy_asks(n, &at));
    if (odd) {
        atomic_store(&g_proxy.mode, PROXY_ASKS_ODD);
        check_load(n, U("https://m.t.example:%d/", tls.port), odd);
        CHECK(!net_proxy_asks(n, &at));
    }
    atomic_store(&g_proxy.mode, PROXY_WORKS);
    buf_free(&at);
    net_free(n);
}

/**
 * Check proxies that are not there, and addresses that are none.
 * @param n (Net*)
 * @return (void)
 */
static void test_nowhere(Net* n) {
    static const char* const bad[] = {"",
                                      "ftp://a.example:1",
                                      "https://a.example:1",
                                      "socks4://a.example:1",
                                      "http://a.example:1/path",
                                      "http://a:b@a.example:1",
                                      "http://",
                                      "a b:1",
                                      "direct:x:y"};
    const Count c                  = count();
    for (size_t i = 0; i < ARRAY_LEN(bad); i++)
        CHECK(!net_proxy_ok(str_c(bad[i])));
    CHECK(net_proxy_ok(S("proxy.example:3128")) && net_proxy_ok(S("socks5://[::1]:9")));
    CHECK(net_proxy_ok(S("http://proxy.example")));
    net_set_proxy(n, S("http://127.0.0.1:1"));
    check_load(n, U("https://a.t.example:%d/", tls.port), "proxy: it cannot be reached");
    check_load(n, U("http://a.t.example:%d/", web.port), "proxy: it cannot be reached");
    net_set_proxy(n, S("socks5://127.0.0.1:1"));
    check_load(n, U("https://a.t.example:%d/", tls.port), "proxy: it cannot be reached");
    net_set_proxy(n, S("nonsense://x"));
    check_load(n, U("https://a.t.example:%d/", tls.port), "proxy: its name was not found");
    check_through((Count){c.servers, c.out, atomic_load(&system_asked)}, 0);
    net_set_proxy(n, S("http://missing.example:80"));
    check_load(n, U("https://b.t.example:%d/", tls.port), "proxy: its name was not found");
    check_through((Count){c.servers, c.out, atomic_load(&system_asked)}, 0);
}

/**
 * Check what never goes to a proxy, and what pages may not reach through it.
 * @param n (Net*)
 * @return (void)
 */
static void test_near(Net* n) {
    const int before = atomic_load(&g_proxy.s.conns), direct = atomic_load(&web.conns);
    check_load(n, U("http://localhost:%d/resp?body=x&h=Connection:close", web.port), "");
    check_load(n, U("http://127.0.0.1:%d/resp?body=x&h=Connection:close", web.port), "");
    CHECK(atomic_load(&g_proxy.s.conns) == before && atomic_load(&web.conns) == direct + 2);
    static const char* const inside[] = {"192.168.0.9", "printer", "nas.local"};
    for (size_t i = 0; i < ARRAY_LEN(inside); i++) {
        const int out = atomic_load(&g_proxy.out);
        Res r         = get(n, (NetFetch){.url     = U("http://%s:%d/", inside[i], web.port),
                                          .origin  = S("http://top.example"),
                                          .outside = NEAR_ALL,
                                          .mode    = MODE_NO_CORS});
        CHECK(str_starts(str_c(r.err), S("blocked: ")));
        CHECK(atomic_load(&g_proxy.out) == out);
        res_free(&r);
    }
}

/**
 * Check that a server that offers HTTP/3 is not asked over UDP behind a proxy, but is without one.
 * @param n (Net*)
 * @param how (Str) the proxy
 * @return (void)
 */
static void test_udp(Net* n, Str how) {
    net_set_proxy(n, how);
    const Count c = count();
    for (int i = 0; i < 3; i++)
        check_load(
            n, U("https://three.t.example:%d/resp?h=Alt-Svc:h3%%3D%%22:%d%%22", tls.port, udp_port),
            "");
    os_sleep(100);
    CHECK(!atomic_load(&datagrams));
    check_through(c, 1);
    net_set_proxy(n, S("direct"));
    for (int i = 0; i < 3; i++)
        check_load(
            n, U("https://localhost:%d/resp?h=Alt-Svc:h3%%3D%%22:%d%%22", tls.port, udp_port), "");
    CHECK(atomic_load(&datagrams) > 0);
}

/**
 * Check that what is under way ends when the proxy is another one.
 * @param n (Net*)
 * @param how (Str) the proxy
 * @return (void)
 */
static void test_change(Net* n, Str how) {
    Talk k;
    Res slow = {0};
    net_set_proxy(n, S("direct"));
    WsConn* w = talk(n, U("ws://localhost:%d/", sockets.port), &k);
    CHECK(res_spin(n, &k.heard, 5000));
    net_set_proxy(n, how);
    os_sleep(50);
    net_poll(n);
    CHECK(!k.closed);
    ws_free(w);
    w = talk(n, U("ws://talk.t.example:%d/", sockets.port), &k);
    CHECK(res_spin(n, &k.heard, 5000));
    res_start(n,
              (NetFetch){.url  = U("http://slow.t.example:%d/raw?hang=1&d=HTTP/1.1%%20200%%20A%%0A"
                                    "Content-Length:9%%0A%%0Aabc",
                                   web.port),
                         .mode = MODE_NAVIGATE},
              &slow);
    CHECK(res_spin(n, &slow.got, 5000) && !slow.done);
    net_set_proxy(n, S("direct"));
    CHECK(res_spin(n, &k.closed, 5000) && res_spin(n, &slow.done, 5000));
    CHECK_STR(str_c(slow.err), S("proxy: the settings have changed"));
    ws_free(w);
    res_free(&slow);
}

/**
 * Check that a document that is tried over https first does not go another way when the proxy
 * fails.
 * @param how (Str) the proxy
 * @return (void)
 */
static void test_trial(Str how) {
    Net* n = net_new(&(NetConfig){.insecure_test_mode = true});
    net_set_proxy(n, how);
    static const ProxyMode ways[] = {PROXY_HANGS_UP, PROXY_ASKS, PROXY_WORKS};
    for (size_t i = 0; i < ARRAY_LEN(ways); i++) {
        const Count c = count();
        atomic_store(&g_proxy.mode, ways[i]);
        Res r = get(n, (NetFetch){.url      = U("http://doc.t.example:%d/resp?body=doc", web.port),
                                  .mode     = MODE_NAVIGATE,
                                  .dest     = S("document"),
                                  .discreet = true});
        if (ways[i] == PROXY_WORKS)
            CHECK(!r.err[0] && str_eq(buf_str(&r.body), S("doc")));
        else
            CHECK(str_starts(str_c(r.err), S("proxy: ")));
        check_through(c, ways[i] == PROXY_WORKS ? -1 : 0);
        res_free(&r);
    }
    net_free(n);
}

/**
 * Give the client nonsense in place of a proxy: it ends each time, and nothing goes out.
 * @param n (Net*)
 * @return (void)
 */
static void test_noise(Net* n) {
    static const char* const starts[] = {"HTTP/1.1 200 Go\r\n\r\n", "HTTP/1.1 100 A\r\n\r\n",
                                         "\5\0\5\0\0\3", "\5\0\5\0\0\1\1\2\3\4\0\1",
                                         "HTTP/1.1 407"};
    static const size_t lens[]        = {19, 18, 6, 12, 12};
    const Count c                     = count();
    u32 s                             = 7;
    for (int i = 0; i < 200; i++) {
        const size_t k  = (size_t)i % ARRAY_LEN(starts);
        g_proxy.noise.n = 0;
        buf_put(&g_proxy.noise, starts[k], lens[k]);
        for (int j = 0; j < 40; j++) {
            s = s * 1664525 + 1013904223;
            if (j < i % 7)
                g_proxy.noise.p[(s >> 8) % g_proxy.noise.n] = (char)(s >> 24);
            else if (i % 3)
                buf_putc(&g_proxy.noise, (char)(s >> 16));
        }
        atomic_store(&g_proxy.mode, PROXY_TALKS);
        net_set_proxy(n, U("%s://127.0.0.1:%d", i % 2 ? "socks5" : "http", g_proxy.s.port));
        Res r = load(n, U("https://n%d.t.example:%d/", i, tls.port));
        CHECK(r.err[0]);
        res_free(&r);
    }
    atomic_store(&g_proxy.mode, PROXY_WORKS);
    check_through(c, 0);
}

#ifdef __APPLE__
/**
 * Check the settings of the system: which proxy is for what, and the exceptions.
 * @param n (Net*)
 * @return (void)
 */
static void test_system(Net* n) {
    const int port = g_proxy.s.port;
    net_set_proxy(n, S(""));
    set_system((Setting){.web = port, .tls = port});
    test_through(n, false);
    NetGate* g = net_gate(n);
    CHECK(net_gate_shut(g));
    set_system((Setting){.socks = port});
    test_through(n, true);
    CHECK(net_gate_shut(g));
    set_system((Setting){.script = true});
    CHECK(!net_gate_shut(g));
    net_gate_drop(g);
    OsProxy p;
    os_proxy(true, "", &p);
    CHECK(p.script && !p.kind);
    set_system((Setting){.web    = port,
                         .tls    = port,
                         .except = "*.near.example,*.near.t.example,"
                                   "10.0.0.0/8,169.254/16"});

    static const struct {
        const char* host;
        bool through;
    } all[] = {{"far.example", true}, {"a.near.example", false}, {"10.1.2.3", false},
               {"11.1.2.3", true},    {"169.254.7.7", false},    {"near.example", true}};

    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        os_proxy(true, all[i].host, &p);
        CHECK((p.kind == OS_PROXY_HTTP) == all[i].through);
    }
    CHECK(net_dns_hides(n, S("far.example")) && !net_dns_hides(n, S("a.near.example")));
    net_set_dns(n, U("https://names.t.example:%d/dns-query", names.port));
    const Count c = count();
    check_load(n, U("http://a.near.t.example:%d/resp?body=x", web.port), "");
    const Count d = count();
    CHECK(d.asked == c.asked && d.out > c.out && atomic_load(&names.conns) == d.out - c.out);
    CHECK(d.servers - c.servers == d.out - c.out + 1);
    CHECK_STR(proxy_last(), U("names.t.example:%d", names.port));
    net_set_dns(n, S(""));
    Talk k;
    WsConn* w = talk(n, U("ws://talk.t.example:%d/", sockets.port), &k);
    CHECK(res_spin(n, &k.heard, 5000));
    set_system((Setting){.socks = port});
    net_nudge(n);
    check_load(n, U("http://far.t.example:%d/resp?body=x", web.port), "");
    CHECK(res_spin(n, &k.closed, 5000));
    ws_free(w);
    Net* m = net_new(&(NetConfig){.insecure_test_mode = true});
    set_system((Setting){.tls = port});
    atomic_store(&g_proxy.mode, PROXY_SILENT);
    const Count e = count();
    Res r         = {0};
    res_start(m,
              (NetFetch){.url      = U("http://doc.t.example:%d/", web.port),
                         .mode     = MODE_NAVIGATE,
                         .dest     = S("document"),
                         .discreet = true},
              &r);
    CHECK(!res_spin(m, &r.done, 7000));
    check_through(e, 0);
    net_free(m);
    res_free(&r);
    atomic_store(&g_proxy.mode, PROXY_WORKS);
    set_system((Setting){0});
}
#endif

/**
 * Check lists of exceptions.
 * @return (void)
 */
static void test_lists(void) {
    static const struct {
        const char *list, *host;
        bool out;
    } all[] = {{"a.example", "a.example", true},   {"a.example", "b.a.example", true},
               {"a.example", "ba.example", false}, {".a.example, c.example", "x.c.example", true},
               {"*", "a.example", true},           {"", "a.example", false},
               {"10.0.0.0/8", "10.9.9.9", true},   {"10.0.0.0/8", "11.9.9.9", false},
               {"10.0.0.0/33", "10.0.0.0", false}, {"0.0.0.0/0", "8.8.8.8", true},
               {"0.0.0.0/0", "name", false},       {"fe80::/10", "[fe80::1]", true},
               {"fe80::/10", "fec0::1", false},    {"/8;10/", "10.0.0.1", false}};

    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        CHECK(os_proxy_except(str_c(all[i].list), str_c(all[i].host)) == all[i].out);
}

/**
 * Run all tests of proxies.
 * @return (int)
 */
int main(void) {
    apart_begin();
    signal(SIGPIPE, SIG_IGN);
    char path[256];
    Cert ca   = make_cert("ca", NULL, NULL, -3600, 3600);
    Cert cert = make_cert("site", "DNS:*.t.example,DNS:localhost", &ca, -3600, 3600);
    snprintf(path, sizeof path, "%s/ca.pem", temp_dir());
    FILE* f = fopen(path, "w");
    PEM_write_X509(f, ca.x);
    fclose(f);
    setenv("SSL_CERT_FILE", path, 1);
    SSL_CTX* ctx = srv_ctx(&cert, NULL);
    srv_start(&web, serve_http, NULL);
    srv_start(&tls, serve_http, ctx);
    srv_start(&sockets, serve_socket_once, NULL);
    srv_start(&names, serve_names, ctx);
    proxy_start();
    struct sockaddr_in at = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len         = sizeof at;
    const int udp         = socket(AF_INET, SOCK_DGRAM, 0);
    pthread_t counter;
    CHECK(!bind(udp, (struct sockaddr*)&at, len) && !getsockname(udp, (struct sockaddr*)&at, &len));
    udp_port = ntohs(at.sin_port);
    pthread_create(&counter, NULL, count_datagrams, (void*)(intptr_t)udp);
    Net* n    = net_new(&(NetConfig){0});
    Str http  = str_c(strdup(U("http://127.0.0.1:%d", g_proxy.s.port).p)),
        socks = str_c(strdup(U("socks5://localhost:%d", g_proxy.s.port).p));
    test_lists();
    net_set_proxy(n, S("direct"));
    CHECK(!net_dns_hides(n, S("a.example")));
    net_set_proxy(n, http);
    CHECK(net_dns_hides(n, S("a.example")) && !net_dns_hides(n, S("localhost")));
    test_through(n, false);
    test_failures(n, false);
    test_near(n);
    net_set_proxy(n, socks);
    test_through(n, true);
    test_failures(n, true);
    test_change(n, socks);
    test_udp(n, http);
    test_login(http, "proxy: it wants a kind of login");
    test_login(socks, NULL);
    test_nowhere(n);
    test_noise(n);
    test_trial(http);
#ifdef __APPLE__
    test_system(n);
#endif
    net_free(n);
    shutdown(udp, SHUT_RDWR);
    close(udp);
    srv_stop(&g_proxy.s);
    srv_stop(&web);
    srv_stop(&tls);
    srv_stop(&sockets);
    srv_stop(&names);
    buf_free(&g_proxy.noise);
    free((char*)http.p);
    free((char*)socks.p);
    SSL_CTX_free(ctx);
    cert_free(&cert);
    cert_free(&ca);
    remove(path);
    SRV_CHECKS();
    TEST_DONE();
}
