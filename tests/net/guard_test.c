#include "apart.h"
#include "http_server.h"

#define A "http://web-platform.test"
#define OK(r) CHECK_STR(str_c((r).err), S(""))
#define ERR(r, s) CHECK_STR(str_sub(str_c((r).err), 0, sizeof(s) - 1), S(s))

static Srv S1;
static Net* N;
static atomic_int asked, tops;

/**
 * Describe the opening of a page.
 * @param url (Str)
 * @return (NetFetch)
 */
static NetFetch nav(Str url) {
    return (NetFetch){
        .url = url, .mode = MODE_NAVIGATE, .cred = CRED_INCLUDE, .dest = S("document")};
}

/**
 * Refuse addresses with "bad" in them. Runs on the network thread.
 * @param url (Str)
 * @param top (bool)
 * @param why (Buf*)
 * @return (bool)
 */
static bool guard(Str url, bool top, Buf* why) {
    asked++;
    tops += top;
    if (str_find(url, S("bad")) < 0)
        return false;
    buf_puts(why, S("phishing bad.example"));
    return true;
}

/**
 * Check what is asked, and that redirects do not lead past the guard.
 * @return (void)
 */
static void test_guard(void) {
    net_set_guard(N, guard);
    Res r = get(N, nav(U(A ":%d/resp?body=x", S1.port)));
    OK(r);
    CHECK(asked == 1 && tops == 1);
    res_free(&r);
    r = get(N, nav(U(A ":%d/bad", S1.port)));
    CHECK_STR(str_c(r.err), S("danger: phishing bad.example"));
    res_free(&r);
    r = get(N, nav(U(A ":%d/resp?status=302&h=Location:/bad", S1.port)));
    ERR(r, "danger: phishing bad.example");
    CHECK(!srv_count(&S1, "/bad"));
    res_free(&r);
    asked      = 0;
    tops       = 0;
    NetFetch f = nav(U(A ":%d/bad", S1.port));
    f.dest     = S("iframe");
    r          = get(N, f);
    ERR(r, "danger: ");
    CHECK(asked == 1 && tops == 0);
    res_free(&r);
    r = get(N, nav(S("data:text/plain,bad")));
    OK(r);
    CHECK(asked == 1);
    res_free(&r);
}

/**
 * Check which files a page may have saved.
 * @return (void)
 */
static void test_save(void) {
    NetFetch f = nav(U(A ":%d/resp?body=x", S1.port));
    f.origin   = S("https://a.test");
    Res r      = get(N, f);
    OK(r);
    res_free(&r);
    f.save = true;
    r      = get(N, f);
    ERR(r, "blocked: insecure");
    res_free(&r);
    f.origin = S("http://a.test");
    r        = get(N, f);
    OK(r);
    res_free(&r);
    f.origin = S("");
    r        = get(N, f);
    OK(r);
    res_free(&r);
    f.origin = S("https://a.test");
    f.url    = U("http://127.0.0.1:%d/resp?status=302&h=Location:" A ":%d/resp", S1.port, S1.port);
    r        = get(N, f);
    ERR(r, "blocked: insecure");
    res_free(&r);
}

/**
 * Check that a request for the outside reaches neither this computer nor the network it is in.
 * @return (void)
 */
static void test_outside(void) {
    static const char* const in[] = {
        "localhost",  "printer",         "nas.local",         "10.1.2.3", "192.168.0.1",
        "172.16.0.1", "169.254.169.254", "100.64.0.1",        "0.0.0.0",  "[::1]",
        "[fe80::1]",  "[fd00::1]",       "[::ffff:127.0.0.1]"};
    static const char* const out[] = {"example.com", "8.8.8.8", "172.32.0.1", "[2606:4700::1111]"};
    for (size_t i = 0; i < ARRAY_LEN(in); i++)
        CHECK(host_is_inside(str_c(in[i])));
    for (size_t i = 0; i < ARRAY_LEN(out); i++)
        CHECK(!host_is_inside(str_c(out[i])));
    NetFetch f = nav(U(A ":%d/resp?body=inside", S1.port));
    f.mode     = MODE_NO_CORS;
    Res r      = get(N, f);
    OK(r);
    res_free(&r);
    int before = srv_count(&S1, "/resp");
    f.outside  = NEAR_ALL;
    r          = get(N, f);
    ERR(r, "blocked: the address is this computer");
    res_free(&r);
    f.url = U("http://127.0.0.1:%d/resp?body=x", S1.port);
    r     = get(N, f);
    ERR(r, "blocked: ");
    res_free(&r);
    CHECK(srv_count(&S1, "/resp") == before);
}

static struct {
    int asked;
    u8 what, answer;
} door;

/**
 * Answer the question whether a request may go into the local network.
 * @param ud (void*)
 * @param q (const NetNear*)
 * @return (void)
 */
static void at_door(void* ud, const NetNear* q) {
    door.asked++;
    door.what = q->what;
    CHECK(q->from == 7 && str_starts(q->url, S("http")));
    net_near_answer(N, q->id, door.answer);
}

/**
 * Tell whether an address belongs to the server that a document came from.
 * @param from (const char*) origin
 * @param to (const char*)
 * @return (bool)
 */
static bool own(const char* from, const char* to) {
    Origin o = {0};
    Url u;
    origin_parse(str_c(from), &o);
    CHECK(url_parse(str_c(to), NULL, &u));
    const bool is = near_own(&o, &u);
    url_free(&u);
    origin_free(&o);
    return is;
}

/**
 * Check requests that wait at the door of the local network for an answer.
 * @return (void)
 */
static void test_near(void) {
    CHECK(host_near(S("127.8.8.8")) == NEAR_COMPUTER && host_near(S("0.0.0.0")) == NEAR_COMPUTER);
    CHECK(host_near(S("[::1]")) == NEAR_COMPUTER && host_near(S("[::]")) == NEAR_COMPUTER);
    CHECK(host_near(S("[::ffff:127.0.0.1]")) == NEAR_COMPUTER);
    CHECK(host_near(S("a.localhost")) == NEAR_COMPUTER && host_near(S("10.1.2.3")) == NEAR_NETWORK);
    CHECK(host_near(S("nas.local")) == NEAR_NETWORK && host_near(S("[fe80::1]")) == NEAR_NETWORK);
    CHECK(!host_near(S("8.8.8.8")) && !host_near(S("example.com")));
    NetFetch f  = nav(U(A ":%d/resp?body=near", S1.port));
    f.mode      = MODE_CORS;
    f.dest      = S("");
    f.origin    = S("https://a.test");
    f.method    = S("PUT");
    f.outside   = NEAR_ALL;
    f.near_ask  = NEAR_COMPUTER;
    f.near_from = 7;
    f.url       = U("http://localhost:%d/cors?body=near", S1.port);
    int before  = srv_count(&S1, "/cors");
    Res r       = get(N, f);
    ERR(r, "blocked: ");
    res_free(&r);
    net_set_near(N, at_door, NULL);
    r = get(N, f);
    ERR(r, "blocked: ");
    res_free(&r);
    CHECK(door.asked == 1 && door.what == NEAR_COMPUTER && srv_count(&S1, "/cors") == before);
    door.answer = NEAR_COMPUTER;
    r           = get(N, f);
    CHECK(door.asked == 2 && srv_count(&S1, "/cors") > before);
    res_free(&r);
    f.near_ask = NEAR_NETWORK;
    r          = get(N, f);
    ERR(r, "blocked: the address is this computer");
    CHECK(door.asked == 2);
    res_free(&r);
    f        = nav(U("http://localhost:%d/resp?body=kept&h=Cache-Control:max-age=99", S1.port));
    f.mode   = MODE_NO_CORS;
    f.dest   = S("image");
    f.origin = S("http://localhost");
    r        = get(N, f);
    OK(r);
    CHECK(!headers_get(&r.h, S(":near")).p);
    res_free(&r);
    f.outside = NEAR_ALL;
    r         = get(N, f);
    ERR(r, "blocked: ");
    res_free(&r);
    const int asked = door.asked;
    f.url           = U("http://0.0.0.0:%d/resp", S1.port);
    f.near_ask      = NEAR_ALL;
    r               = get(N, f);
    ERR(r, "blocked: the name leads nowhere");
    CHECK(door.asked == asked);
    res_free(&r);
    CHECK(own("https://a.test", "https://a.test:443/x") && own("https://a.test", "wss://a.test/x"));
    CHECK(!own("http://a.test", "http://a.test/x") && !own("https://a.test", "http://a.test/x"));
    CHECK(!own("https://a.test", "https://a.test:8443/x") && !own("null", "https://a.test/x"));
    CHECK(!own("https://a.test", "https://b.a.test/x") && !own("", "https://a.test/x"));
    f.origin = S("https://a.test");
    f.url    = U("http://127.0.0.1:%d/resp", 1);
    CHECK(near_beyond(0) == NEAR_ALL && near_beyond(NEAR_NETWORK) == NEAR_COMPUTER);
    net_set_near(N, NULL, NULL);
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    apart_begin();
    srv_start(&S1, serve_http, NULL);
    N = net_new(&(NetConfig){.insecure_test_mode = true});
    test_save();
    test_guard();
    test_outside();
    test_near();
    net_free(N);
    srv_stop(&S1);
    SRV_CHECKS();
    TEST_DONE();
}
