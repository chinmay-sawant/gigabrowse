#include "apart.h"
#include "h3_server.h"

enum { SOON_MS = 1000, HANDSHAKE_MS = 8000 };

typedef struct Origin3 {
    Srv tcp;
    SSL_CTX* ctx;
    H3Srv h3;
    Relay way;
    Net* n;
} Origin3;

/**
 * Start an origin and a client that knows nothing of it.
 * @param o (Origin3*)
 * @param c (const Cert*)
 * @param insecure (bool) test mode: certificates of localhost are not checked
 * @return (void)
 */
static void open_origin(Origin3* o, const Cert* c, bool insecure) {
    o->ctx = srv_ctx(c, NULL);
    srv_start(&o->tcp, serve_http, o->ctx);
    h3_start_server(&o->h3, c);
    relay_start(&o->way, o->h3.port);
    o->n = net_new(&(NetConfig){.insecure_test_mode = insecure});
}

/**
 * Stop all of it.
 * @param o (Origin3*)
 * @return (void)
 */
static void close_origin(Origin3* o) {
    net_free(o->n);
    usleep(100000);
    relay_stop(&o->way);
    h3_stop_server(&o->h3);
    srv_stop(&o->tcp);
    SSL_CTX_free(o->ctx);
}

/**
 * Ask the origin for a path.
 * @param o (Origin3*)
 * @param path (Str)
 * @param body (Str) sent with POST when there is one
 * @return (Res)
 */
static Res ask(Origin3* o, Str path, Str body) {
    return get(o->n,
               (NetFetch){.method = body.n ? S("POST") : S("GET"),
                          .url    = U("https://localhost:%d" STR_FMT, o->tcp.port, STR_ARG(path)),
                          .body   = body,
                          .cache  = CACHE_NO_STORE,
                          .cred   = CRED_INCLUDE,
                          .mode   = MODE_NAVIGATE});
}

/**
 * Have the client told about HTTP/3, and wait until it speaks it.
 * @param o (Origin3*)
 * @param ms (int) for so long; TCP serves meanwhile
 * @return (bool)
 */
static bool switch_over(Origin3* o, int ms) {
    char path[128];
    snprintf(path, sizeof path, "/resp?body=tcp&h=Alt-Svc:h3=%%22:%d%%22;%%20ma=60", o->way.port);
    Res r = ask(o, str_c(path), S(""));
    CHECK(!r.err[0]);
    CHECK_STR(buf_str(&r.body), S("tcp"));
    res_free(&r);
    for (f64 end = now_ms() + ms; now_ms() < end;) {
        r = ask(o, S("/resp?body=tcp"), S(""));
        CHECK_STR(str_c(r.err), S(""));
        bool over = str_eq(headers_get(&r.h, S("x-over")), S("h3"));
        res_free(&r);
        if (over)
            return true;
        usleep(20000);
    }
    return false;
}

/**
 * Check that a body is the one of /big/N.
 * @param b (const Buf*)
 * @param n (size_t)
 * @return (bool)
 */
static bool is_big(const Buf* b, size_t n) {
    for (size_t i = 0; i < b->n; i++)
        if (b->p[i] != (char)(i * 7 + (i >> 8)))
            return false;
    return b->n == n;
}

/**
 * Exchange small and large bodies in both directions.
 * @param o (Origin3*)
 * @param size (size_t)
 * @return (void)
 */
static void exchange(Origin3* o, size_t size) {
    char path[64];
    Buf up = {0};
    snprintf(path, sizeof path, "/big/%zu", size);
    Res r = ask(o, str_c(path), S(""));
    CHECK_STR(str_c(r.err), S(""));
    CHECK(is_big(&r.body, size));
    res_free(&r);
    for (size_t i = 0; i < size; i++)
        buf_putc(&up, (char)(i * 31 >> 3));
    r = ask(o, S("/echo"), buf_str(&up));
    CHECK_STR(str_c(r.err), S(""));
    CHECK(str_eq(buf_str(&r.body), buf_str(&up)));
    CHECK_STR(headers_get(&r.h, S("x-over")), S("h3"));
    res_free(&r);
    buf_free(&up);
}

/**
 * Speak HTTP/3 over a network that does no harm.
 * @param c (const Cert*)
 * @return (void)
 */
static void test_plain(const Cert* c) {
    Origin3 o;
    open_origin(&o, c, true);
    CHECK(switch_over(&o, SOON_MS));
    exchange(&o, 3000);
    exchange(&o, 20 << 20);
    Res r = ask(&o, S("/head"), S(""));
    CHECK(str_starts(buf_str(&r.body), S(":method: GET\n:authority: localhost:")));
    CHECK(str_find(buf_str(&r.body), S("\npriority: u=0, i\n")) > 0);
    CHECK(str_find(buf_str(&r.body), S("\naccept-encoding: gzip, deflate, br, zstd\n")) > 0);
    res_free(&r);
    r = ask(&o, S("/reset"), S(""));
    CHECK_STR(str_c(r.err), S("http: stream reset by the server"));
    res_free(&r);
    Res many[40] = {0};
    for (size_t i = 0; i < ARRAY_LEN(many); i++)
        res_start(o.n,
                  (NetFetch){.method = S("GET"),
                             .url    = U("https://localhost:%d/big/%zu", o.tcp.port, i * 9000),
                             .cache  = CACHE_NO_STORE,
                             .cred   = CRED_INCLUDE,
                             .mode   = MODE_NAVIGATE},
                  &many[i]);
    for (size_t i = 0; i < ARRAY_LEN(many); i++) {
        CHECK(res_spin(o.n, &many[i].done, 15000));
        CHECK(!many[i].err[0] && is_big(&many[i].body, i * 9000));
        res_free(&many[i]);
    }
    CHECK(atomic_load(&o.h3.conns) == 1);
    close_origin(&o);
}

/**
 * Let the start of the server's hello come after what is locked with the keys it brings, and never
 * say that again.
 * @param c (const Cert*)
 * @return (void)
 */
static void test_overtaken(const Cert* c) {
    for (int i = 1; i <= 3; i++) {
        Origin3 o;
        open_origin(&o, c, true);
        atomic_store(&o.way.late, i);
        atomic_store(&o.way.once, 1);
        CHECK(switch_over(&o, SOON_MS));
        close_origin(&o);
    }
}

/**
 * Lose and turn around datagrams.
 * @param c (const Cert*)
 * @return (void)
 */
static void test_lossy(const Cert* c) {
    Origin3 o;
    open_origin(&o, c, true);
    atomic_store(&o.way.swap, 50);
    for (int to_server = 0; to_server < 2; to_server++)
        atomic_store(&o.way.drops[to_server], 1);
    CHECK(switch_over(&o, HANDSHAKE_MS));
    atomic_store(&o.way.lose, 30);
    for (int i = 0; i < 5; i++)
        exchange(&o, 300000);
    close_origin(&o);
}

/**
 * Upload over a network that is gone for a moment now and then, also at the end.
 * @param c (const Cert*)
 * @return (void)
 */
static void test_gaps(const Cert* c) {
    Origin3 o;
    open_origin(&o, c, true);
    CHECK(switch_over(&o, SOON_MS));
    atomic_store(&o.way.gaps, 1);
    exchange(&o, 4 << 20);
    close_origin(&o);
}

/**
 * Go on over TCP where no datagram gets through, and ask there no more.
 * @param c (const Cert*)
 * @return (void)
 */
static void test_blocked(const Cert* c) {
    Origin3 o;
    open_origin(&o, c, true);
    atomic_store(&o.way.mute, 1);
    f64 before = now_ms();
    CHECK(!switch_over(&o, SOON_MS));
    CHECK(now_ms() - before < 4000);
    close_origin(&o);
}

/**
 * Ask over TCP again when the server shakes hands and then answers nothing.
 * @param c (const Cert*)
 * @param resets (bool) it breaks off each request, or hangs up
 * @return (void)
 */
static void test_deaf(const Cert* c, bool resets) {
    Origin3 o;
    open_origin(&o, c, true);
    atomic_store(resets ? &o.h3.resets : &o.h3.deaf, 1);
    CHECK(!switch_over(&o, SOON_MS));
    CHECK(atomic_load(&o.h3.conns) == 1);
    close_origin(&o);
}

/**
 * Do not believe a server whose certificate nobody vouches for.
 * @param ca (const Cert*)
 * @param c (const Cert*)
 * @return (void)
 */
static void test_stranger(const Cert* ca, const Cert* c) {
    char path[256];
    Origin3 o;
    snprintf(path, sizeof path, "%s/ca.pem", temp_dir());
    FILE* f = fopen(path, "w");
    PEM_write_X509(f, ca->x);
    fclose(f);
    setenv("SSL_CERT_FILE", path, 1);
    Cert other = make_cert("localhost", "DNS:localhost", NULL, -3600, 3600);
    for (int right = 0; right < 2; right++) {
        open_origin(&o, c, false);
        if (!right) {
            relay_stop(&o.way);
            h3_stop_server(&o.h3);
            h3_start_server(&o.h3, &other);
            relay_start(&o.way, o.h3.port);
        }
        CHECK(switch_over(&o, SOON_MS) == (bool)right);
        CHECK(atomic_load(&o.h3.requests) > 0 == (bool)right);
        close_origin(&o);
    }
    cert_free(&other);
    unsetenv("SSL_CERT_FILE");
    remove(path);
}

/**
 * Open another connection when the server says that it will take no more on this one.
 * @param c (const Cert*)
 * @return (void)
 */
static void test_goaway(const Cert* c) {
    Origin3 o;
    open_origin(&o, c, true);
    CHECK(switch_over(&o, SOON_MS));
    atomic_store(&o.h3.goaway_after, atomic_load(&o.h3.requests) + 1);
    for (int i = 0; i < 100 && atomic_load(&o.h3.requests) < 10; i++) {
        Res r = ask(&o, S("/x"), S(""));
        CHECK_STR(str_c(r.err), S(""));
        CHECK(r.status == 200);
        res_free(&r);
        usleep(10000);
    }
    CHECK(atomic_load(&o.h3.requests) >= 10);
    CHECK(atomic_load(&o.h3.conns) == 2);
    close_origin(&o);
}

/**
 * Run all tests of HTTP/3 as a whole.
 * @return (int)
 */
int main(void) {
    apart_begin();
    signal(SIGPIPE, SIG_IGN);
    Cert ca = make_cert("ca", NULL, NULL, -3600, 3600);
    Cert c  = make_cert("localhost", "DNS:localhost", &ca, -3600, 3600);
    test_plain(&c);
    test_overtaken(&c);
    test_lossy(&c);
    test_gaps(&c);
    test_blocked(&c);
    test_deaf(&c, false);
    test_deaf(&c, true);
    test_stranger(&ca, &c);
    test_goaway(&c);
    cert_free(&c);
    cert_free(&ca);
    SRV_CHECKS();
    TEST_DONE();
}
