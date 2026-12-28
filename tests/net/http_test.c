#include "apart.h"
#include "http_server.h"
#include "image.h"

static Srv S1, S2;
static Net* N;
#define A "http://web-platform.test"
#define A_SUB "http://www.web-platform.test"
#define B "http://not-web-platform.test"
#define SITE S("http://web-platform.test:")

/**
 * Return the origin of the first server.
 * @return (Str)
 */
static Str origin_a(void) { return U(A ":%d", S1.port); }

/**
 * Describe a navigation with cookies.
 * @param url (Str)
 * @return (NetFetch)
 */
static NetFetch nav(Str url) {
    return (NetFetch){
        .url = url, .mode = MODE_NAVIGATE, .cred = CRED_INCLUDE, .dest = S("document")};
}

/**
 * Describe a CORS request from the first server's origin.
 * @param url (Str)
 * @return (NetFetch)
 */
static NetFetch cors(Str url) {
    return (NetFetch){.url        = url,
                      .mode       = MODE_CORS,
                      .cred       = CRED_SAME_ORIGIN,
                      .origin     = origin_a(),
                      .top_origin = origin_a()};
}

#define BODY(r, s) CHECK_STR(buf_str(&(r).body), S(s))
#define ERR(r, s)                                                                                  \
    do {                                                                                           \
        if (!str_starts(str_c((r).err), S(s))) {                                                   \
            fprintf(stderr, "error is \"%s\"\n", (r).err);                                         \
            CHECK(!"error " s);                                                                    \
        } else                                                                                     \
            CHECK(true);                                                                           \
    } while (0)
#define OK(r)                                                                                      \
    do {                                                                                           \
        if ((r).err[0]) {                                                                          \
            fprintf(stderr, "%s:%d unexpected error \"%s\"\n", __FILE__, __LINE__, (r).err);       \
            CHECK(!"no error");                                                                    \
        } else                                                                                     \
            CHECK(true);                                                                           \
    } while (0)

/**
 * Return a URL that answers with exactly these bytes; valid until the next call.
 * @param bytes (const char*)
 * @return (Str)
 */
static Str raw(const char* bytes) {
    static Buf b;
    b.n = 0;
    buf_puts(&b, U(A ":%d/raw?d=", S1.port));
    url_percent_encode(str_c(bytes), "component", &b);
    return buf_str(&b);
}

/**
 * Return a raw() URL with more query parameters; valid until the next call.
 * @param bytes (const char*)
 * @param more (const char*)
 * @return (Str)
 */
static Str raw_more(const char* bytes, const char* more) {
    raw(bytes);
    static Buf b;
    b.n = 0;
    buf_puts(&b, raw(bytes));
    buf_puts(&b, str_c(more));
    return buf_str(&b);
}

/**
 * Check HTTP/1.x message framing, whole and trickled, and malformed answers.
 * @return (void)
 */
static void test_framing(void) {
    Res r = get(N, nav(U(A ":%d/resp?id=f1&body=hello&h=X-A:1&h=X-A:2", S1.port)));
    OK(r);
    BODY(r, "hello");
    CHECK(r.status == 200 && r.type == RESP_BASIC && !r.redirected && !r.cached);
    Buf j = {0};
    headers_get_all(&r.h, S("x-a"), &j);
    CHECK_STR(buf_str(&j), S("1, 2"));
    buf_free(&j);
    res_free(&r);

    static const struct {
        const char *in, *more, *body, *err;
    } t[] = {
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nWiki\r\n5\r\npedia\r\n0\r\nT: "
         "x\r\n\r\n",
         "", "Wikipedia", ""},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nWiki\r\n5\r\npedia\r\n0\r\nT: "
         "x\r\n\r\n",
         "&slow=5", "Wikipedia", ""},
        {"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello", "&slow=5", "hello", ""},
        {"HTTP/1.0 200 OK\r\n\r\nuntil close", "", "until close", ""},
        {"HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 103 Early Hints\r\nLink: x\r\n\r\nHTTP/1.1 200 "
         "OK\r\nContent-Length: 2\r\n\r\nok",
         "", "ok", ""},
        {"HTTP/1.1 200 OK\r\nContent-Length: 50\r\n\r\nshort", "", "short",
         "http: connection closed before"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nWiki\r\n", "", "Wiki",
         "http: connection closed before"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n", "", "",
         "http: malformed chunked"},
        {"HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Length: 6\r\n\r\nhello!", "", "",
         "http: conflicting"},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip, foo\r\n\r\nx", "", "",
         "http: unsupported transfer"},
        {"HTTP/1.1 200 OK\r\nBad\r\n\r\n", "&hang=1", NULL, ""},
        {"SSH-2.0-OpenSSH\r\n", "", "", "http: malformed response"},
        {"", "", "", "http: connection closed without"},
        {"HTTP/1.1 101 Switching\r\n\r\n", "", "", "http: unexpected protocol"},
        {"HTTP/1.1 200 OK\r\nX: a\rb\r\n\r\n", "", "", "http: malformed response"},
        {"HTTP/1.1 204 None\r\nContent-Length: 5\r\n\r\nhello", "", "", ""},
        {"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: "
         "3\r\n\r\n2\r\nhi\r\n0\r\n\r\n",
         "", "hi", ""},
    };

    for (size_t i = 0; i < ARRAY_LEN(t); i++) {
        if (!t[i].body)
            continue;
        r = get(N, nav(raw_more(t[i].in, t[i].more)));
        if (t[i].err[0] ? !str_starts(str_c(r.err), str_c(t[i].err)) : r.err[0] != 0) {
            fprintf(stderr, "framing case %zu: \"%s\"\n", i, r.err);
            CHECK(!"framing");
        }
        CHECK_STR(buf_str(&r.body), str_c(t[i].body));
        res_free(&r);
    }
    r = get(N, (NetFetch){.url = U(A ":%d/resp?body=hello", S1.port), .method = S("head")});
    OK(r);
    BODY(r, "");
    CHECK_STR(headers_get(&r.h, S("content-length")), S("5"));
    res_free(&r);
    r = get(N, nav(U(A ":%d/resp?body=0123456789abcdef&repeat=2000000", S1.port)));
    OK(r);
    CHECK(r.body.n == 32000000 && !memcmp(r.body.p + 31999984, "0123456789abcdef", 16));
    res_free(&r);
}

/**
 * Check the bytes of a request, forbidden headers and methods, and large uploads.
 * @return (void)
 */
static void test_request(void) {
    Headers h = {0};
    headers_add(&h, S("X-Mine"), S(" v "));
    headers_add(&h, S("Host"), S("evil"));
    headers_add(&h, S("Content-Length"), S("99"));
    headers_add(&h, S("X-Bad"), S("a\r\nInjected: 1"));
    headers_add(&h, S("Bad Name"), S("1"));
    NetFetch f = nav(U(A ":%d/echo?a=b#frag", S1.port));
    f.method   = S("post");
    f.body     = S("k=v");
    f.headers  = &h;
    Res r      = get(N, f);
    Str b      = buf_str(&r.body);
    OK(r);
    CHECK(str_starts(b, S("POST /echo?a=b HTTP/1.1\n")));
    CHECK(str_find(b, S("\nX-Mine: v\n")) > 0);
    CHECK(str_find(b, S("\nContent-Length: 3\n")) > 0);
    CHECK(str_find(b, S("evil")) < 0);
    CHECK(str_find(b, S("Length: 99")) < 0);
    CHECK(str_find(b, S("Injected")) < 0);
    CHECK(str_find(b, S("Bad Name")) < 0);
    CHECK(str_ends(b, S("\n\nk=v")));
    CHECK(str_find(b, str_c(net_default_user_agent())) > 0 && str_find(b, S("CBrowser")) < 0);
    CHECK(str_find(b, S("\nAccept-Encoding: gzip, deflate\n")) > 0);
    CHECK_STR(buf_str(&r.url), U(A ":%d/echo?a=b#frag", S1.port));
    res_free(&r);
    headers_free(&h);
    static const char* const bad[] = {"TRACE", "connect", "A B", "G\nET"};
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        f        = nav(origin_a());
        f.method = str_c(bad[i]);
        r        = get(N, f);
        ERR(r, "http: method");
        res_free(&r);
    }
    Buf big = {0};
    buf_reserve(&big, 5 << 20);
    memset(big.p, 'u', 5 << 20);
    big.n    = 5 << 20;
    f        = nav(U(A ":%d/echo", S1.port));
    f.method = S("PUT");
    f.body   = buf_str(&big);
    r        = get(N, f);
    OK(r);
    CHECK(r.body.n > big.n && r.sent == big.n && r.body.p[r.body.n - 1] == 'u');
    res_free(&r);
    buf_free(&big);
    int c0 = atomic_load(&S1.conns);
    for (int i = 0; i < 20; i++) {
        r = get(N, nav(U(A ":%d/resp?body=x&n=%d", S1.port, i)));
        OK(r);
        res_free(&r);
    }
    CHECK(atomic_load(&S1.conns) - c0 <= 1);
    Res rs[30] = {0};
    for (int i = 0; i < 30; i++)
        res_start(N, nav(U("http://pool.localhost:%d/resp?body=%d&delay=20", S1.port, i)), &rs[i]);
    CHECK(net_active(N) == 30);
    c0 = atomic_load(&S1.conns);
    for (int i = 0; i < 30; i++) {
        CHECK(res_spin(N, &rs[i].done, 10000));
        OK(rs[i]);
        CHECK_STR(buf_str(&rs[i].body), U("%d", i));
    }
    CHECK(net_active(N) == 0 && atomic_load(&S1.conns) - c0 <= 6);
    for (int i = 0; i < 30; i++)
        res_free(&rs[i]);
    for (int i = 0; i < 5; i++) {
        r = get(N, nav(raw("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok")));
        OK(r);
        BODY(r, "ok");
        res_free(&r);
    }
}

/**
 * Check methods, bodies, URLs, credentials and modes of redirects.
 * @return (void)
 */
static void test_redirects(void) {
    Res r = get(
        N, nav(U(A ":%d/resp?status=302&h=Location:/resp%%3Fbody%%3Dend&body=zz#top", S1.port)));
    OK(r);
    BODY(r, "end");
    CHECK(r.redirected);
    CHECK_STR(buf_str(&r.url), U(A ":%d/resp?body=end#top", S1.port));
    res_free(&r);

    static const struct {
        int st;
        const char *m, *want;
        bool body;
    } t[] = {{301, "POST", "GET", false}, {302, "POST", "GET", false},  {303, "POST", "GET", false},
             {307, "POST", "POST", true}, {308, "POST", "POST", true},  {301, "PUT", "PUT", true},
             {303, "PUT", "GET", false},  {303, "HEAD", "HEAD", false}, {302, "GET", "GET", false}};

    for (size_t i = 0; i < ARRAY_LEN(t); i++) {
        Headers h = {0};
        headers_add(&h, S("Content-Type"), S("text/x"));
        headers_add(&h, S("X-Keep"), S("1"));
        NetFetch f = nav(U(A ":%d/resp?status=%d&h=Location:/resp%%3Fid%%3Drm", S1.port, t[i].st));
        f.method   = str_c(t[i].m);
        f.headers  = &h;
        if (!strcmp(t[i].m, "POST") || !strcmp(t[i].m, "PUT"))
            f.body = S("payload");
        r = get(N, f);
        OK(r);
        pthread_mutex_lock(&S1.mu);
        Buf* l = map_get(&S1.last, S("rm"));
        CHECK(str_starts(buf_str(l), str_c(t[i].want)));
        CHECK(str_ends(buf_str(l), S("payload")) == t[i].body);
        pthread_mutex_unlock(&S1.mu);
        CHECK(!srv_last(&S1, "rm", "Content-Type").n ==
              !(t[i].body || !strcmp(t[i].m, "GET") || !strcmp(t[i].m, "HEAD")));
        CHECK_STR(srv_last(&S1, "rm", "X-Keep"), S("1"));
        res_free(&r);
        headers_free(&h);
    }
    NetFetch f =
        nav(U(A ":%d/resp?id=loop&status=302&h=Location:%%23x&h=Cache-Control:no-store", S1.port));
    r = get(N, f);
    ERR(r, "http: too many redirects");
    CHECK(srv_count(&S1, "loop") == 21);
    res_free(&r);
    static const char* const bad[] = {"data:,x", "file:///etc/passwd", "http://[", "about:blank",
                                      "javascript:1"};
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        Buf e = {0};
        url_percent_encode(str_c(bad[i]), "component", &e);
        r = get(N,
                nav(U(A ":%d/resp?status=302&h=Location:" STR_FMT, S1.port, STR_ARG(buf_str(&e)))));
        ERR(r, "http: ");
        res_free(&r);
        buf_free(&e);
    }
    r = get(N, nav(U(A ":%d/resp?status=302&body=noloc", S1.port)));
    OK(r);
    BODY(r, "noloc");
    CHECK(r.status == 302);
    res_free(&r);
    f          = cors(U(A ":%d/resp?status=302&h=Location:/x", S1.port));
    f.redirect = REDIR_ERROR;
    r          = get(N, f);
    ERR(r, "http: redirect");
    res_free(&r);
    f.redirect = REDIR_MANUAL;
    r          = get(N, f);
    OK(r);
    CHECK(r.type == RESP_OPAQUE_REDIRECT && r.status == 0 && r.raw == 302 && r.h.n == 0);
    res_free(&r);
    r = get(N, nav(raw_more("HTTP/1.1 302 F\r\nLocation: /echo?\xe2\x98\x83\r\nTransfer-Encoding: "
                            "chunked\r\n\r\n5\r\nhel",
                            "&hang=1")));
    OK(r);
    CHECK(str_starts(buf_str(&r.body), S("GET /echo?%E2%98%83 ")));
    res_free(&r);
    Headers h = {0};
    headers_add(&h, S("Authorization"), S("secret"));
    f = nav(U(A
              ":%d/resp?status=307&h=Location:http%%3A//not-web-platform.test:%d/resp%%3Fid%%3Dau",
              S1.port, S2.port));
    f.headers = &h;
    r         = get(N, f);
    OK(r);
    CHECK_STR(srv_last(&S2, "au", "Authorization"), S(""));
    res_free(&r);
    headers_free(&h);
}

/**
 * Check CORS answers, exposed headers and credentials.
 * @return (void)
 */
static void test_cors(void) {
    Res r = get(N, cors(U(B ":%d/resp?body=x", S2.port)));
    ERR(r, "cors: no Access");
    CHECK(!r.got);
    res_free(&r);
    r = get(N, cors(U(B ":%d/"
                        "resp?id=c1&body=x&h=Access-Control-Allow-Origin:*&h=X-S:1&h=X-E:2&h="
                        "Access-Control-Expose-Headers:x-e&h=Set-Cookie:a%%3Db",
                      S2.port)));
    OK(r);
    BODY(r, "x");
    CHECK(r.type == RESP_CORS && !headers_get(&r.h, S("X-S")).p && headers_get(&r.h, S("X-E")).p &&
          headers_get(&r.h, S("Content-Length")).p && !headers_get(&r.h, S("Set-Cookie")).p);
    CHECK_STR(srv_last(&S2, "c1", "Origin"), origin_a());
    CHECK_STR(srv_last(&S2, "c1", "Sec-Fetch-Site"), S(""));
    res_free(&r);
    NetFetch f = cors(U(B ":%d/resp?body=x&h=Access-Control-Allow-Origin:*", S2.port));
    f.cred     = CRED_INCLUDE;
    r          = get(N, f);
    ERR(r, "cors: wildcard");
    res_free(&r);
    f.url =
        U(B ":%d/resp?body=x&h=Access-Control-Allow-Origin:" STR_FMT, S2.port, STR_ARG(origin_a()));
    r = get(N, f);
    ERR(r, "cors: credentials");
    res_free(&r);
    f.url = U(B ":%d/"
                "resp?body=x&h=Access-Control-Allow-Credentials:true&h=Access-Control-Allow-"
                "Origin:" STR_FMT,
              S2.port, STR_ARG(origin_a()));
    r     = get(N, f);
    OK(r);
    res_free(&r);
}

/**
 * Check preflights: what is asked, what must be allowed, and how long that is remembered.
 * @return (void)
 */
static void test_preflight(void) {
    Headers h = {0};
    headers_add(&h, S("X-Custom"), S("1"));
    headers_add(&h, S("Authorization"), S("z"));
    NetFetch f = cors(
        U(B ":%d/"
            "resp?id=p1&h=Access-Control-Allow-Origin:*&h=Access-Control-Allow-Methods:PATCH&h="
            "Access-Control-Allow-Headers:x-custom,authorization&h=Access-Control-Max-Age:100",
          S2.port));
    f.method  = S("PATCH");
    f.headers = &h;
    Res r     = get(N, f);
    OK(r);
    CHECK(srv_count(&S2, "p1") == 2);
    res_free(&r);
    r = get(N, f);
    OK(r);
    CHECK(srv_count(&S2, "p1") == 3);
    res_free(&r);
    f.url = U(B ":%d/"
                "resp?id=p2&h=Access-Control-Allow-Origin:*&h=Access-Control-Allow-Methods:*&h="
                "Access-Control-Allow-Headers:*",
              S2.port);
    r     = get(N, f);
    ERR(r, "cors: request header");
    CHECK(srv_count(&S2, "p2") == 1);
    CHECK_STR(srv_last(&S2, "p2", "Access-Control-Request-Headers"), S("authorization,x-custom"));
    CHECK_STR(srv_last(&S2, "p2", "Access-Control-Request-Method"), S("PATCH"));
    CHECK_STR(srv_last(&S2, "p2", "Authorization"), S(""));
    res_free(&r);
    f.headers = NULL;
    r         = get(N, f);
    OK(r);
    res_free(&r);
    f.method = S("PUT");
    f.url    = U(B ":%d/resp?h=Access-Control-Allow-Origin:*", S2.port);
    r        = get(N, f);
    ERR(r, "cors: method");
    res_free(&r);
    f.url = U(
        B ":%d/resp?status=404&h=Access-Control-Allow-Origin:*&h=Access-Control-Allow-Methods:PUT",
        S2.port);
    r = get(N, f);
    ERR(r, "cors: preflight");
    res_free(&r);
    f.url = U(B ":%d/resp?status=302&h=Location:/"
                "&h=Access-Control-Allow-Origin:*&h=Access-Control-Allow-Methods:PUT",
              S2.port);
    r     = get(N, f);
    ERR(r, "cors: preflight");
    res_free(&r);
    f                 = cors(U(B ":%d/resp?id=p3&h=Access-Control-Allow-Origin:*", S2.port));
    f.force_preflight = true;
    r                 = get(N, f);
    OK(r);
    CHECK(srv_count(&S2, "p3") == 2);
    res_free(&r);
    headers_free(&h);
}

/**
 * Check redirects between origins, same-origin mode, and data: and file: URLs.
 * @return (void)
 */
static void test_cross_origin(void) {
    NetFetch f = cors(
        U(B ":%d/resp?status=302&h=Access-Control-Allow-Origin:*&h=Location:http%%3A//"
            "www.web-platform.test:%d/resp%%3Fid%%3Dtaint%%26h%%3DAccess-Control-Allow-Origin:*",
          S2.port, S1.port));
    Res r = get(N, f);
    OK(r);
    CHECK_STR(srv_last(&S1, "taint", "Origin"), S("null"));
    res_free(&r);
    f.url = U(A ":%d/resp?status=302&h=Location:http%%3A//u:p%%40not-web-platform.test:%d/",
              S1.port, S2.port);
    r     = get(N, f);
    ERR(r, "cors: redirect");
    res_free(&r);
    f      = cors(U(A ":%d/resp?status=302&h=Location:http%%3A//not-web-platform.test:%d/", S1.port,
                    S2.port));
    f.mode = MODE_SAME_ORIGIN;
    r      = get(N, f);
    ERR(r, "blocked: cross-origin");
    res_free(&r);
    f = cors(S("data:text/plain,hi"));
    r = get(N, f);
    OK(r);
    BODY(r, "hi");
    CHECK_STR(headers_get(&r.h, S("Content-Type")), S("text/plain"));
    res_free(&r);
    f = cors(S("file:///etc/hosts"));
    r = get(N, f);
    ERR(r, "blocked: file");
    res_free(&r);
    f.mode = MODE_NO_CORS;
    r      = get(N, f);
    ERR(r, "blocked: file");
    res_free(&r);
    f.mode = MODE_NAVIGATE;
    r      = get(N, f);
    ERR(r, "blocked: file");
    res_free(&r);
}

/**
 * Describe a no-cors request for a kind of subresource.
 * @param url (Str)
 * @param dest (Str)
 * @return (NetFetch)
 */
static NetFetch sub(Str url, Str dest) {
    NetFetch f = cors(url);
    f.mode     = MODE_NO_CORS;
    f.cred     = CRED_INCLUDE;
    f.dest     = dest;
    return f;
}

/**
 * Check opaque responses, ORB and Cross-Origin-Resource-Policy.
 * @return (void)
 */
static void test_opaque(void) {
    Res r = get(N, sub(U(B ":%d/resp?body=IMG&h=Content-Type:image/png", S2.port), S("image")));
    OK(r);
    BODY(r, "IMG");
    CHECK(r.type == RESP_OPAQUE && r.status == 0 && r.raw == 200 && r.h.n == 0 && r.url.n == 0);
    res_free(&r);
    r = get(N, sub(U(B ":%d/resp?body=IMG&h=Content-Type:image/png", S2.port), S("")));
    OK(r);
    BODY(r, "");
    CHECK(r.got);
    res_free(&r);

    static const struct {
        const char* q;
        bool blocked;
    } t[] = {{"h=Content-Type:text/html&body=<html>secret", true},
             {"h=Content-Type:text/html&body=var a%3D1", false},
             {"h=Content-Type:application/json&body={\"a\":1}", true},
             {"h=Content-Type:application/json&h=X-Content-Type-Options:nosniff&body=x", true},
             {"h=Content-Type:text/plain&h=X-Content-Type-Options:nosniff&body=x", true},
             {"h=Content-Type:application/pdf&body=x", true},
             {"h=Content-Type:text/html&body=%20", false},
             {"h=Cross-Origin-Resource-Policy:same-origin&body=x", true},
             {"h=Cross-Origin-Resource-Policy:same-site&body=x", true},
             {"h=Cross-Origin-Resource-Policy:cross-origin&body=x", false},
             {"h=Content-Type:text/csv&body=x", true}};

    for (size_t i = 0; i < ARRAY_LEN(t); i++) {
        r = get(N, sub(U(B ":%d/resp?%s", S2.port, t[i].q), S("script")));
        if (t[i].blocked) {
            ERR(r, "blocked");
            CHECK(!r.got && !r.body.n);
        } else
            OK(r);
        res_free(&r);
    }
    static const char* const says[] = {"", "maybe", "cross-origin"};
    for (size_t i = 0; i < ARRAY_LEN(says) * 2; i++) {
        const bool agreed = i % 2;
        NetFetch f        = sub(
            U(B ":%d/resp?h=Cross-Origin-Resource-Policy:%s&body=x&n=%zu", S2.port, says[i / 2], i),
            S("script"));
        f.embed = agreed ? EMBED_AGREED : EMBED_UNSIGNED;
        r       = get(N, f);
        if (agreed && i / 2 < 2)
            ERR(r, "blocked");
        else
            OK(r);
        res_free(&r);
    }
    r = get(N, sub(U(A_SUB ":%d/resp?h=Cross-Origin-Resource-Policy:same-site&body=x", S2.port),
                   S("script")));
    OK(r);
    res_free(&r);
    r = get(N, sub(U(A ":%d/resp?h=Content-Type:text/plain&h=X-Content-Type-Options:nosniff&body=x",
                     S1.port),
                   S("script")));
    ERR(r, "blocked: MIME");
    res_free(&r);
    r = get(N, sub(U(A ":%d/resp?h=Content-Type:text/plain&body=x", S1.port), S("script")));
    OK(r);
    res_free(&r);
    r = get(N, sub(U(A ":%d/resp?h=Content-Type:image/png&body=x", S1.port), S("script")));
    ERR(r, "blocked: MIME");
    res_free(&r);
    NetFetch f  = cors(U(A ":%d/resp?body=abc", S1.port));
    f.integrity = S("sha256-ungWv48Bz+pBQUDeXa4iI7ADYaOWF3qctBD/YfIAFa0=");
    r           = get(N, f);
    OK(r);
    BODY(r, "abc");
    res_free(&r);
    f.url = U(A ":%d/resp?body=abd", S1.port);
    r     = get(N, f);
    ERR(r, "integrity:");
    CHECK(!r.got && !r.body.n);
    res_free(&r);
    f           = sub(U(B ":%d/resp?body=abc", S2.port), S("script"));
    f.integrity = S("sha256-ungWv48Bz+pBQUDeXa4iI7ADYaOWF3qctBD/YfIAFa0=");
    r           = get(N, f);
    ERR(r, "integrity:");
    res_free(&r);
}

/**
 * Check Origin, Referer and Sec-Fetch-* headers, also after redirects.
 * @return (void)
 */
static void test_origin_referrer(void) {
    NetFetch f = cors(U(A ":%d/resp?id=o1", S1.port));
    f.method   = S("POST");
    f.referrer = U(A ":%d/page?x#y", S1.port);
    Res r      = get(N, f);
    CHECK_STR(srv_last(&S1, "o1", "Origin"), origin_a());
    CHECK_STR(srv_last(&S1, "o1", "Referer"), U(A ":%d/page?x", S1.port));
    CHECK_STR(srv_last(&S1, "o1", "Content-Length"), S("0"));
    res_free(&r);
    f = cors(U(A ":%d/resp?id=o2", S1.port));
    r = get(N, f);
    CHECK_STR(srv_last(&S1, "o2", "Origin"), S(""));
    res_free(&r);
    f                 = nav(U(B ":%d/resp?id=o3", S2.port));
    f.origin          = origin_a();
    f.method          = S("POST");
    f.referrer        = U(A ":%d/page?x#y", S1.port);
    f.referrer_policy = S("no-referrer");
    r                 = get(N, f);
    CHECK_STR(srv_last(&S2, "o3", "Origin"), S("null"));
    CHECK_STR(srv_last(&S2, "o3", "Referer"), S(""));
    res_free(&r);
    f.referrer_policy = S("");
    r                 = get(N, f);
    CHECK_STR(srv_last(&S2, "o3", "Origin"), origin_a());
    CHECK_STR(srv_last(&S2, "o3", "Referer"), U(A ":%d/", S1.port));
    res_free(&r);
    f = nav(U(A ":%d/resp?status=302&h=Referrer-Policy:no-referrer&h=Location:/resp%%3Fid%%3Do4",
              S1.port));
    f.referrer = U(A ":%d/page", S1.port);
    r          = get(N, f);
    OK(r);
    CHECK_STR(srv_last(&S1, "o4", "Referer"), S(""));
    res_free(&r);
    f = nav(U("http://localhost:%d/resp?id=m1", S1.port));
    r = get(N, f);
    CHECK_STR(srv_last(&S1, "m1", "Sec-Fetch-Site"), S("none"));
    CHECK_STR(srv_last(&S1, "m1", "Sec-Fetch-Mode"), S("navigate"));
    CHECK_STR(srv_last(&S1, "m1", "Sec-Fetch-Dest"), S("document"));
    res_free(&r);
}

/**
 * Check which requests carry cookies, clearing them, and HTTP Basic credentials.
 * @return (void)
 */
static void test_cookies(void) {
    Res r = get(N, nav(U(A ":%d/"
                           "resp?h=Set-Cookie:lax%%3D1;SameSite%%3DLax&h=Set-Cookie:strict%%3D1;"
                           "SameSite%%3DStrict&h=Set-Cookie:ho%%3D1;HttpOnly;SameSite%%3DLax&h=X:y",
                         S1.port)));
    OK(r);
    CHECK(!headers_get(&r.h, S("Set-Cookie")).p);
    res_free(&r);
    Url u;
    Buf b = {0};
    CHECK(url_parse(origin_a(), NULL, &u));
    cookies_get(N, &u, false, &b);
    CHECK_STR(buf_str(&b), S("lax=1; strict=1"));
    b.n = 0;
    cookies_get(N, &u, true, &b);
    CHECK_STR(buf_str(&b), S("lax=1; strict=1; ho=1"));
    buf_free(&b);
    url_free(&u);
    r = get(N, nav(U(A ":%d/resp?id=ck", S1.port)));
    CHECK_STR(srv_last(&S1, "ck", "Cookie"), S("lax=1; strict=1; ho=1"));
    res_free(&r);
    NetFetch f = nav(U(A ":%d/resp?id=ck", S1.port));
    f.origin   = U(B ":%d", S1.port);
    r          = get(N, f);
    CHECK_STR(srv_last(&S1, "ck", "Cookie"), S("lax=1; ho=1"));
    res_free(&r);
    f        = cors(U(A ":%d/resp?id=ck&h=Access-Control-Allow-Origin:*", S1.port));
    f.origin = f.top_origin = U(B ":%d", S1.port);
    f.mode                  = MODE_NO_CORS;
    f.cred                  = CRED_INCLUDE;
    f.dest                  = S("image");
    r                       = get(N, f);
    CHECK_STR(srv_last(&S1, "ck", "Cookie"), S(""));
    res_free(&r);
    f = cors(U(A ":%d/resp?id=ck", S1.port));
    r = get(N, f);
    CHECK_STR(srv_last(&S1, "ck", "Cookie"), S("lax=1; strict=1; ho=1"));
    res_free(&r);
    f.cred = CRED_OMIT;
    r      = get(N, f);
    CHECK_STR(srv_last(&S1, "ck", "Cookie"), S(""));
    res_free(&r);
    r = get(N,
            nav(U(A_SUB ":%d/resp?status=302&h=Set-Cookie:hop%%3D1&h=Location:/resp%%3Fid%%3Dhop",
                  S1.port)));
    OK(r);
    CHECK_STR(srv_last(&S1, "hop", "Cookie"), S("hop=1"));
    res_free(&r);
    net_clear_data(N, true, false);
    r = get(N, nav(U(A ":%d/resp?id=ck", S1.port)));
    CHECK_STR(srv_last(&S1, "ck", "Cookie"), S(""));
    res_free(&r);
    Url here;
    CHECK(url_parse(origin_a(), NULL, &here));
    for (int i = 0; i < 20; i++) {
        net_clear_data(N, true, false);
        cookies_set(N, &here, S("after=1"), false);
        r = get(N, nav(U(A ":%d/resp?id=ck", S1.port)));
        CHECK_STR(srv_last(&S1, "ck", "Cookie"), S("after=1"));
        res_free(&r);
    }
    url_free(&here);
    net_clear_data(N, true, false);
    r = get(N, nav(U("http://us%%65r:p%%40ss@web-platform.test:%d/"
                     "resp?id=ba&status=401&h=WWW-Authenticate:Basic realm%%3Dx",
                     S1.port)));
    OK(r);
    CHECK(r.status == 401 && srv_count(&S1, "ba") == 2);
    CHECK_STR(srv_last(&S1, "ba", "Authorization"), S("Basic dXNlcjpwQHNz"));
    res_free(&r);
    static const char* const forget[] = {"", "not-web-platform.test", "web-platform.test"};
    for (int i = 0; i < 3; i++) {
        if (i)
            net_forget_site(N, str_c(forget[i]));
        r = get(N, nav(U(A ":%d/resp?id=bb", S1.port)));
        CHECK_STR(srv_last(&S1, "bb", "Authorization"), i < 2 ? S("Basic dXNlcjpwQHNz") : S(""));
        res_free(&r);
    }
    for (int i = 0; i < 2; i++) {
        r = get(N, nav(U("http://us%%65r:p%%40ss@web-platform.test:%d/"
                         "resp?id=bc%d&status=401&h=WWW-Authenticate:Basic realm%%3Dx",
                         S1.port, i)));
        res_free(&r);
        if (i)
            net_clear_data(N, true, false);
        r = get(N, nav(U(A ":%d/resp?id=bd%d", S1.port, i)));
        CHECK_STR(srv_last(&S1, i ? "bd1" : "bd0", "Authorization"),
                  i ? S("") : S("Basic dXNlcjpwQHNz"));
        res_free(&r);
    }
}

/**
 * Check that an answer under way when its site is signed out of leaves neither a cookie nor a file.
 * @return (void)
 */
static void late_answers(void) {
    static const char* const forget[] = {"not-web-platform.test", "web-platform.test"};
    for (int i = 0; i < 2; i++) {
        Res r = {0};
        Url u;
        Buf b = {0};
        CHECK(url_parse(U(A ":%d/", S1.port), NULL, &u));
        NetFetch f = nav(U(A ":%d/resp?id=late%d&delay=300&h=Set-Cookie:late%%3D1&"
                             "h=Cache-Control:max-age%%3D600",
                           S1.port, i));
        char* url  = str_dupz(f.url);
        f.url      = str_c(url);
        res_start(N, f, &r);
        for (int k = 0; k < 500 && !srv_count(&S1, i ? "late1" : "late0"); k++)
            os_sleep(10);
        net_forget_site(N, str_c(forget[i]));
        CHECK(res_spin(N, &r.done, 15000) && r.status == 200);
        cookies_get(N, &u, true, &b);
        CHECK_STR(buf_str(&b), i ? S("") : S("late=1"));
        buf_free(&b);
        res_free(&r);
        r = get(N, f);
        CHECK(srv_count(&S1, i ? "late1" : "late0") == 1 + i);
        res_free(&r);
        net_clear_data(N, true, true);
        url_free(&u);
        free(url);
    }
}

#define COUNT(r)                                                                                   \
    (atoi(headers_get(&(r).h, S("X-Count")).p ? headers_get(&(r).h, S("X-Count")).p : "0"))

/**
 * Fetch a scripted resource with a cache mode and an optional extra header.
 * @param q (const char*)
 * @param m (CacheMode)
 * @param hn (const char*)
 * @param hv (const char*)
 * @return (Res)
 */
static Res again(const char* q, CacheMode m, const char* hn, const char* hv) {
    Headers h = {0};
    if (hn)
        headers_add(&h, str_c(hn), str_c(hv));
    NetFetch f = cors(U(A ":%d/resp?%s", S1.port, q));
    f.cache    = m;
    f.headers  = &h;
    if (m == CACHE_ONLY)
        f.mode = MODE_SAME_ORIGIN;
    Res r = get(N, f);
    headers_free(&h);
    return r;
}

#define HIT(q, m, hn, hv, n)                                                                       \
    do {                                                                                           \
        r = again(q, m, hn, hv);                                                                   \
        OK(r);                                                                                     \
        if (COUNT(r) != (n)) {                                                                     \
            fprintf(stderr, "%s:%d count %d want %d\n", __FILE__, __LINE__, COUNT(r), n);          \
            CHECK(!"cache");                                                                       \
        } else                                                                                     \
            CHECK(true);                                                                           \
    } while (0)

/**
 * Check that a compressed body from the cache, asked about again or not, comes decoded.
 * @return (void)
 */
static void cache_of_encoded(void) {
    static const CacheMode modes[] = {CACHE_DEFAULT, CACHE_DEFAULT, CACHE_FORCE, CACHE_NO_CACHE,
                                      CACHE_ONLY};
    for (size_t i = 0; i < ARRAY_LEN(modes); i++) {
        NetFetch f =
            nav(U("http://localhost:%d/resp?id=packed&etag=\"p\"&h=Cache-Control:max-age%%3D"
                  "3600&h=Content-Encoding:br&body=%%0B%%02%%80hello%%03",
                  S1.port));
        f.cache = modes[i];
        Res r   = get(N, f);
        OK(r);
        BODY(r, "hello");
        CHECK(r.cached == (i > 0));
        res_free(&r);
    }
    CHECK(srv_count(&S1, "packed") == 2);
}

/**
 * Check that an entry is used, validated or bypassed as the cache mode asks.
 * @return (void)
 */
static void cache_modes(void) {
    Res r;
    const char* q = "id=k1&body=v&h=Cache-Control:max-age%3D3600&etag=\"e\"";
    HIT(q, CACHE_DEFAULT, NULL, NULL, 1);
    CHECK(!r.cached);
    res_free(&r);
    HIT(q, CACHE_DEFAULT, NULL, NULL, 1);
    CHECK(r.cached);
    BODY(r, "v");
    res_free(&r);
    HIT(q, CACHE_FORCE, NULL, NULL, 1);
    res_free(&r);
    HIT(q, CACHE_ONLY, NULL, NULL, 1);
    res_free(&r);
    HIT(q, CACHE_NO_CACHE, NULL, NULL, 2);
    CHECK_STR(srv_last(&S1, "k1", "If-None-Match"), S("\"e\""));
    CHECK_STR(srv_last(&S1, "k1", "Cache-Control"), S("max-age=0"));
    CHECK(r.cached && r.status == 200);
    BODY(r, "v");
    res_free(&r);
    HIT(q, CACHE_NO_STORE, NULL, NULL, 3);
    CHECK_STR(srv_last(&S1, "k1", "If-None-Match"), S(""));
    CHECK_STR(srv_last(&S1, "k1", "Pragma"), S("no-cache"));
    res_free(&r);
    HIT(q, CACHE_DEFAULT, NULL, NULL, 2);
    res_free(&r);
    HIT(q, CACHE_RELOAD, NULL, NULL, 4);
    res_free(&r);
    HIT(q, CACHE_DEFAULT, NULL, NULL, 4);
    res_free(&r);
    HIT(q, CACHE_DEFAULT, "If-None-Match", "\"zz\"", 5);
    res_free(&r);
    HIT(q, CACHE_DEFAULT, "Cache-Control", "no-cache", 6);
    res_free(&r);
    r = again(q, CACHE_DEFAULT, "If-None-Match", "\"e\"");
    OK(r);
    CHECK(r.status == 304);
    res_free(&r);
}

/**
 * Check a range from a stored response, and a 304 that refreshes stored headers.
 * @return (void)
 */
static void cache_ranges_and_304(void) {
    Res r;
    const char* q = "id=k2&body=01234567890&h=Cache-Control:max-age%3D3600";
    HIT(q, CACHE_DEFAULT, NULL, NULL, 1);
    res_free(&r);
    HIT(q, CACHE_DEFAULT, "Range", "bytes=0-1", 1);
    CHECK(r.status == 206);
    BODY(r, "01");
    CHECK_STR(headers_get(&r.h, S("Content-Range")), S("bytes 0-1/11"));
    res_free(&r);
    HIT(q, CACHE_DEFAULT, "Range", "bytes=-1", 1);
    BODY(r, "0");
    res_free(&r);
    q = "id=k3&body=v&h=Cache-Control:no-cache&etag=\"q\"&h=T:1";
    HIT(q, CACHE_DEFAULT, NULL, NULL, 1);
    res_free(&r);
    HIT(q, CACHE_DEFAULT, NULL, NULL, 2);
    CHECK(r.cached);
    BODY(r, "v");
    res_free(&r);
}

/**
 * Check what is never stored, only-if-cached, and heuristic freshness.
 * @return (void)
 */
static void cache_storable_cases(void) {
    Res r;
    static const char* const no[] = {
        "id=n1&h=Cache-Control:no-store&etag=\"q\"",
        "id=n2&body=x",
        "id=n3&h=Cache-Control:max-age%3D60&h=Vary:*",
        "id=n4&h=Cache-Control:max-age%3D60&status=206",
        "id=n5&h=Expires:0",
        "id=n6&status=403&h=Last-Modified:Sun, 06 Nov 1994 08:49:37 GMT"};
    for (size_t i = 0; i < ARRAY_LEN(no); i++) {
        r = again(no[i], CACHE_DEFAULT, NULL, NULL);
        res_free(&r);
        HIT(no[i], CACHE_DEFAULT, NULL, NULL, 2);
        res_free(&r);
    }
    r = again("id=n2&body=x", CACHE_ONLY, NULL, NULL);
    ERR(r, "cache: not stored");
    res_free(&r);
    r = again("id=n9", CACHE_DEFAULT, "Cache-Control", "only-if-cached");
    CHECK(r.status == 504);
    res_free(&r);
    HIT("id=k4&h=Last-Modified:Sun, 06 Nov 1994 08:49:37 GMT&status=410", CACHE_DEFAULT, NULL, NULL,
        1);
    res_free(&r);
    HIT("id=k4&h=Last-Modified:Sun, 06 Nov 1994 08:49:37 GMT&status=410", CACHE_DEFAULT, NULL, NULL,
        1);
    CHECK(r.status == 410);
    res_free(&r);
}

/**
 * Check that Vary keeps variants, and that only successful unsafe methods invalidate.
 * @return (void)
 */
static void cache_vary_and_invalidation(void) {
    Res r;
    const char* q = "id=v1&body=x&h=Cache-Control:max-age%3D60&h=Vary:Foo";
    HIT(q, CACHE_DEFAULT, "Foo", "1", 1);
    res_free(&r);
    HIT(q, CACHE_DEFAULT, "Foo", "2", 2);
    res_free(&r);
    HIT(q, CACHE_DEFAULT, "Foo", "1", 1);
    res_free(&r);
    HIT(q, CACHE_DEFAULT, "Foo", "2", 2);
    res_free(&r);
    HIT(q, CACHE_DEFAULT, NULL, NULL, 3);
    res_free(&r);
    q = "id=i1&h=Cache-Control:max-age%3D60";
    HIT(q, CACHE_DEFAULT, NULL, NULL, 1);
    res_free(&r);
    NetFetch f = cors(U(A ":%d/resp?%s", S1.port, q));
    f.method   = S("POST");
    r          = get(N, f);
    res_free(&r);
    HIT(q, CACHE_DEFAULT, NULL, NULL, 3);
    res_free(&r);
    f        = cors(U(A ":%d/resp?id=i2&status=500&h=Location:/"
                        "resp%%3Fid%%3Di1%%26h%%3DCache-Control:max-age%%253D60",
                      S1.port));
    f.method = S("POST");
    r        = get(N, f);
    res_free(&r);
    HIT(q, CACHE_DEFAULT, NULL, NULL, 3);
    res_free(&r);
    f        = cors(U(A ":%d/resp?id=i2&status=200&h=Location:/"
                        "resp%%3Fid%%3Di1%%26h%%3DCache-Control:max-age%%253D60",
                      S1.port));
    f.method = S("FOO");
    r        = get(N, f);
    res_free(&r);
    HIT(q, CACHE_DEFAULT, NULL, NULL, 4);
    res_free(&r);
}

/**
 * Check partitions by top-level site and credentials, revalidation behind the scenes, cached
 * redirects and clearing.
 * @return (void)
 */
static void cache_partitions_and_clearing(void) {
    Res r;
    const char* q = "id=t1&h=Cache-Control:max-age%3D60&h=Access-Control-Allow-Origin:*";
    HIT(q, CACHE_DEFAULT, NULL, NULL, 1);
    res_free(&r);
    NetFetch f   = cors(U(A ":%d/resp?%s", S1.port, q));
    f.top_origin = S("http://other.test");
    r            = get(N, f);
    CHECK(COUNT(r) == 2);
    res_free(&r);
    f      = cors(U(A ":%d/resp?%s", S1.port, q));
    f.cred = CRED_OMIT;
    r      = get(N, f);
    CHECK(COUNT(r) == 3);
    res_free(&r);
    static const char* const opaque[] = {"null http://a.test", "null http://b.test",
                                         "null http://a.test"};
    for (int i = 0; i < 3; i++) {
        f            = cors(U(A ":%d/resp?%s", S1.port, q));
        f.top_origin = str_c(opaque[i]);
        r            = get(N, f);
        CHECK(COUNT(r) == (i == 1 ? 5 : 4));
        res_free(&r);
    }
    q = "id=w1&h=Cache-Control:max-age%3D0,stale-while-revalidate%3D60";
    HIT(q, CACHE_DEFAULT, NULL, NULL, 1);
    res_free(&r);
    HIT(q, CACHE_DEFAULT, NULL, NULL, 1);
    res_free(&r);
    for (int i = 0; i < 100 && srv_count(&S1, "w1") < 2; i++)
        os_sleep(10);
    CHECK(srv_count(&S1, "w1") == 2);
    q = "id=r1&status=301&h=Cache-Control:max-age%3D60&h=Location:/resp?body%3Dtarget";
    r = again(q, CACHE_DEFAULT, NULL, NULL);
    BODY(r, "target");
    res_free(&r);
    r = again(q, CACHE_DEFAULT, NULL, NULL);
    BODY(r, "target");
    CHECK(srv_count(&S1, "r1") == 1);
    res_free(&r);
    HIT("id=k5&h=Cache-Control:max-age%3D60", CACHE_DEFAULT, NULL, NULL, 1);
    res_free(&r);
    net_clear_data(N, false, true);
    HIT("id=k5&h=Cache-Control:max-age%3D60", CACHE_DEFAULT, NULL, NULL, 2);
    res_free(&r);
}

/**
 * Cut every file of the cache off after 40 bytes.
 * @param dir (const char*) the profile
 * @return (void)
 */
static void cut_files(const char* dir) {
    char cache[700], path[1000];
    snprintf(cache, sizeof cache, "%s/cache", dir);
    OsDir* d = os_dir_open(cache);
    CHECK(d != NULL);
    for (const char* n; (n = os_dir_next(d));) {
        Buf b = {0};
        snprintf(path, sizeof path, "%s/%s", cache, n);
        if (file_read(path, &b))
            file_write(path, str_sub(buf_str(&b), 0, MIN(b.n, 40)));
        buf_free(&b);
    }
    os_dir_close(d);
}

/**
 * Check that the cache of one site can be cleared, in memory and in files, and only that.
 * @return (void)
 */
static void cache_of_a_site(void) {
    static const char* const q = "id=s%d&h=Cache-Control:max-age%%3D600";
    char* dir                  = str_dupz(str_c(temp_dir()));
    NetConfig c                = {.profile_dir = dir, .insecure_test_mode = true};
    Net* old                   = N;
    N                          = net_new(&c);
    for (int round = 0; round < 3; round++) {
        char id[60];
        snprintf(id, sizeof id, q, round);
        for (int k = 0; k < 2; k++) {
            Res r = again(id, CACHE_DEFAULT, NULL, NULL);
            CHECK(COUNT(r) == 1 && r.cached == (k == 1));
            res_free(&r);
        }
        if (round == 1) {
            net_free(N);
            N = net_new(&c);
        }
        Url u;
        CHECK(url_parse(origin_a(), NULL, &u));
        net_forget_site(N, round == 2 ? S("example.org") : u.host);
        Res r = again(id, CACHE_DEFAULT, NULL, NULL);
        CHECK(COUNT(r) == (round == 2 ? 1 : 2));
        res_free(&r);
        url_free(&u);
    }
    net_free(N);
    N = old;
    free(dir);
}

/**
 * Check that no server hears of a connection ahead of time for a page that comes from the cache.
 * @return (void)
 */
static void preconnect_of_cached(void) {
    char* dir   = str_dupz(str_c(temp_dir()));
    NetConfig c = {.profile_dir = dir, .insecure_test_mode = true};
    Net* n      = net_new(&c);
    char kept[200], old[200], other[200];
    snprintf(kept, sizeof kept, A ":%d/resp?id=pc1&body=v&h=Cache-Control:max-age%%3D600", S1.port);
    snprintf(old, sizeof old, A ":%d/resp?id=pc3&body=w&h=Cache-Control:max-age%%3D0", S1.port);
    snprintf(other, sizeof other, A ":%d/resp?id=pc2", S1.port);
    Res r = get(n, nav(str_c(kept)));
    OK(r);
    res_free(&r);
    r = get(n, nav(str_c(old)));
    OK(r);
    res_free(&r);
    net_free(n);
    n                = net_new(&c);
    const NetFetch f = nav(str_c(kept)), g = nav(str_c(other));
    NetFetch back    = nav(str_c(old));
    back.cache       = CACHE_FORCE;
    const int before = atomic_load(&S1.conns);
    net_preconnect(n, &f);
    net_preconnect(n, &back);
    r = get(n, f);
    OK(r);
    CHECK(r.cached);
    BODY(r, "v");
    res_free(&r);
    r = get(n, back);
    OK(r);
    CHECK(r.cached);
    res_free(&r);
    os_sleep(100);
    CHECK(atomic_load(&S1.conns) == before);
    net_preconnect(n, &g);
    for (int i = 0; i < 5000 && atomic_load(&S1.conns) == before; i++)
        os_sleep(1);
    CHECK(atomic_load(&S1.conns) == before + 1);
    net_free(n);
    free(dir);
}

/**
 * Check that a connection is not used again once its site is forgotten, and others are.
 * @return (void)
 */
static void connection_forgotten(void) {
    NetConfig c = {.insecure_test_mode = true};
    Net* n      = net_new(&c);
    char url[200];
    snprintf(url, sizeof url, A ":%d/resp?id=cf", S1.port);
    Url u;
    CHECK(url_parse(origin_a(), NULL, &u));
    const Str forget[] = {S(""), S("example.org"), u.host};
    int before         = 0;
    for (int i = 0; i < 3; i++) {
        if (forget[i].n)
            net_forget_site(n, forget[i]);
        Res r = get(n, nav(str_c(url)));
        OK(r);
        res_free(&r);
        CHECK(atomic_load(&S1.conns) - before == (i == 2) || !i);
        before = atomic_load(&S1.conns);
    }
    const int open = atomic_load(&S1.open);
    net_forget_site(n, u.host);
    for (int k = 0; k < 200 && atomic_load(&S1.open) >= open; k++) {
        net_poll(n);
        os_sleep(10);
    }
    CHECK(atomic_load(&S1.open) < open);
    url_free(&u);
    net_free(n);
}

/**
 * Check that cache, cookies and storage survive a restart with a profile directory.
 * @return (void)
 */
static void test_persistence(void) {
    char* dir     = str_dupz(str_c(temp_dir()));
    NetConfig c   = {.profile_dir = dir, .insecure_test_mode = true};
    Net* old      = N;
    N             = net_new(&c);
    const char* q = "id=d1&body=disk&h=Cache-Control:max-age%3D3600&h=Vary:Foo&h=Set-Cookie:keep%"
                    "3D1;Max-Age%3D1000";
    Res r         = again(q, CACHE_DEFAULT, "Foo", "a");
    CHECK(COUNT(r) == 1);
    res_free(&r);
    r = again(q, CACHE_DEFAULT, "Foo", "b");
    CHECK(COUNT(r) == 2);
    res_free(&r);
    Map m = {0};
    map_set(&m, S("k\0x"), store_value(S("v\0\xff")));
    map_set(&m, S(""), store_value(S("")));
    store_save(N, S("http://a"), &m);
    Url site;
    CHECK(url_parse(origin_a(), NULL, &site) && net_keep_site(N, &site));
    url_free(&site);
    net_free(N);
    N = net_new(&c);
    r = again(q, CACHE_DEFAULT, "Foo", "a");
    CHECK(COUNT(r) == 1 && r.cached);
    BODY(r, "disk");
    res_free(&r);
    r = again(q, CACHE_DEFAULT, "Foo", "b");
    CHECK(COUNT(r) == 2);
    res_free(&r);
    r = again("id=d2", CACHE_DEFAULT, NULL, NULL);
    CHECK_STR(srv_last(&S1, "d2", "Cookie"), S("keep=1"));
    res_free(&r);
    Map g = {0};
    CHECK(store_load(N, S("http://a"), &g) && g.n == 2 && !store_load(N, S("http://b"), &g));
    if (g.n == 2) {
        CHECK_STR(*(Str*)map_get(&g, S("k\0x")), S("v\0\xff"));
        CHECK_STR(*(Str*)map_get(&g, S("")), S(""));
    }
    Map* all[] = {&m, &g};
    for (int k = 0; k < 2; k++) {
        for (size_t i = 0; i < all[k]->cap; i++)
            if (all[k]->ents[i].used)
                free(all[k]->ents[i].val);
        map_free(all[k]);
    }
    net_free(N);
    cut_files(dir);
    N = net_new(&c);
    r = again(q, CACHE_DEFAULT, "Foo", "a");
    OK(r);
    CHECK(COUNT(r) == 3);
    res_free(&r);
    for (int i = 0; i < 3; i++) {
        if (i == 2) {
            net_free(N);
            N = net_new(&c);
        }
        net_forget_site(N, i ? S("web-platform.test") : S("not-web-platform.test"));
        r = again(q, CACHE_DEFAULT, "Foo", "a");
        CHECK(COUNT(r) == 3 + i);
        res_free(&r);
    }
    net_free(N);
    N = old;
    CHECK(scratch_free(dir));
    free(dir);
}

/**
 * Resolve the one blob URL of the tests (net_set_blob_resolver).
 * @param ud (void*)
 * @param url (Str)
 * @param body (Buf*)
 * @param type (Buf*)
 * @return (bool)
 */
static bool blob_fn(void* ud, Str url, Buf* body, Buf* type) {
    UNUSED(ud);
    if (!str_eq(url, S("blob:null/1")))
        return false;
    buf_puts(body, S("0123456789"));
    buf_puts(type, S("text/x"));
    return true;
}

/**
 * Close connections that nobody needs any more, and rest: the loop must not turn without end.
 * @return (void)
 */
static void test_rest(void) {
    Res r = get(N, (NetFetch){.url = U("http://127.0.0.1:%d/resp?body=rest", S1.port)});
    CHECK_STR(str_c(r.err), S(""));
    res_free(&r);
    int open = atomic_load(&S1.open);
    net_clear_data(N, true, false);
    os_sleep(200);
    f64 before = cpu_ms();
    os_sleep(300);
    CHECK(cpu_ms() - before < 100);
    CHECK(open > 0 && !atomic_load(&S1.open));
}

/**
 * Check about:, data: and blob: URLs, ranges of blobs, and unsupported schemes.
 * @return (void)
 */
static void test_schemes(void) {
    Res r = get(N, nav(S("about:blank")));
    OK(r);
    CHECK(r.status == 200);
    BODY(r, "");
    CHECK_STR(headers_get(&r.h, S("content-type")), S("text/html;charset=utf-8"));
    res_free(&r);
    r = get(N, nav(S("data:text/html;base64,PGI+")));
    OK(r);
    BODY(r, "<b>");
    res_free(&r);
    r = get(N, nav(S("data:text/html;base64,P")));
    ERR(r, "url:");
    res_free(&r);
    r = get(N, nav(S("mailto:a@b")));
    ERR(r, "url: unsupported");
    res_free(&r);
    r = get(N, nav(S("nonsense")));
    ERR(r, "url: invalid");
    res_free(&r);
    net_set_blob_resolver(N, blob_fn, NULL);
    NetFetch f = {.url = S("blob:null/1#x"), .origin = S("null"), .mode = MODE_CORS};
    Headers h  = {0};
    r          = get(N, f);
    OK(r);
    BODY(r, "0123456789");
    CHECK_STR(headers_get(&r.h, S("content-type")), S("text/x"));
    res_free(&r);
    headers_add(&h, S("Range"), S("bytes=2-4"));
    f.headers = &h;
    r         = get(N, f);
    OK(r);
    BODY(r, "234");
    CHECK(r.status == 206);
    CHECK_STR(headers_get(&r.h, S("content-range")), S("bytes 2-4/10"));
    res_free(&r);
    headers_set(&h, S("Range"), S("bytes=20-"));
    r = get(N, f);
    ERR(r, "blob: range");
    res_free(&r);
    headers_free(&h);
    f = (NetFetch){.url = S("blob:null/2"), .origin = S("null"), .mode = MODE_CORS};
    r = get(N, f);
    ERR(r, "blob: not found");
    res_free(&r);
    f.url    = S("blob:null/1");
    f.method = S("POST");
    r        = get(N, f);
    ERR(r, "http: method");
    res_free(&r);
    f.method = S("GET");
    f.origin = origin_a();
    r        = get(N, f);
    ERR(r, "cors:");
    res_free(&r);
    Buf here = {0};
    CHECK(os_full_path(".", &here));
    const char* cwd = here.p + (here.p[0] == '/');
    r               = get(N, nav(U("file:///%s/include/net.h", cwd)));
    OK(r);
    CHECK(str_starts(buf_str(&r.body), S("#ifndef NET_H")));
    CHECK_STR(headers_get(&r.h, S("content-type")), S("text/plain"));
    res_free(&r);
    r = get(N, nav(U("file:///%s/include/", cwd)));
    OK(r);
    CHECK(str_find(buf_str(&r.body), S("\0net.h\0")) > 0);
    CHECK_STR(headers_get(&r.h, S("content-type")), S("text/x-directory"));
    res_free(&r);
    r = get(N, nav(S("file:///no/such")));
    ERR(r, "file: not found");
    res_free(&r);
    f        = sub(U("file:///%s/include/net.h", cwd), S("script"));
    f.origin = f.top_origin = S("file://");
    r                       = get(N, f);
    OK(r);
    CHECK(r.type == RESP_OPAQUE);
    res_free(&r);
    f.mode = MODE_CORS;
    r      = get(N, f);
    ERR(r, "blocked: file");
    res_free(&r);
    f.origin = S("null");
    f.mode   = MODE_NO_CORS;
    r        = get(N, f);
    ERR(r, "blocked: file");
    res_free(&r);
    buf_free(&here);
    r = get(N, nav(S("http://web-platform.test:25/")));
    ERR(r, "blocked: port");
    res_free(&r);
    r = get(N, nav(S("http://nonexistent.web-platform.test/")));
    ERR(r, "dns: ");
    res_free(&r);
    r = get(N, nav(S("http://127.0.0.1:2/")));
    ERR(r, "connect: connection refused");
    res_free(&r);
    f        = sub(U(B ":%d/", S1.port), S("script"));
    f.origin = f.top_origin = S("https://a.test");
    r                       = get(N, f);
    ERR(r, "blocked: insecure");
    res_free(&r);
    f.url = U("http://127.0.0.1:%d/resp?body=x", S1.port);
    r     = get(N, f);
    OK(r);
    res_free(&r);
    f        = sub(U(B ":%d/", S1.port), S("image"));
    f.origin = f.top_origin = S("https://a.test");
    r                       = get(N, f);
    ERR(r, "tls: ");
    res_free(&r);
}

/**
 * Check content decoding for all codings, stacked ones and damaged data.
 * @return (void)
 */
static void test_encodings(void) {
    static const char text[] = "compressible compressible compressible compressible ";
    Buf z = {0}, e = {0};
    Str plain                = str_n(text, sizeof text - 1);
    void (*enc[])(Str, Buf*) = {deflate_gzip, deflate_zlib, deflate_raw};
    const char* const name[] = {"gzip", "deflate", "deflate"};
    for (size_t i = 0; i < 3; i++) {
        z.n = e.n = 0;
        enc[i](plain, &z);
        url_percent_encode(buf_str(&z), "component", &e);
        Res r = get(N, nav(U(A ":%d/resp?h=Content-Encoding:%s&body=" STR_FMT, S1.port, name[i],
                             STR_ARG(buf_str(&e)))));
        OK(r);
        CHECK_STR(buf_str(&r.body), plain);
        CHECK_STR(headers_get(&r.h, S("Content-Encoding")), str_c(name[i]));
        res_free(&r);
    }
    Buf zz = {0};
    z.n = e.n = 0;
    deflate_zlib(plain, &z);
    deflate_gzip(buf_str(&z), &zz);
    url_percent_encode(buf_str(&zz), "component", &e);
    Res r = get(N, nav(U(A ":%d/resp?h=Content-Encoding:deflate, gzip&body=" STR_FMT, S1.port,
                         STR_ARG(buf_str(&e)))));
    OK(r);
    CHECK_STR(buf_str(&r.body), plain);
    res_free(&r);

    static const struct {
        const char *n, *hex;
    } fixed[] = {{"br", "%0B%02%80hello%03"}, {"zstd", "%28%B5%2F%FD%20%05%29%00%00hello"}};

    for (size_t i = 0; i < 2; i++) {
        r = get(N, nav(U(A ":%d/resp?h=Content-Encoding:%s&body=%s", S1.port, fixed[i].n,
                         fixed[i].hex)));
        OK(r);
        BODY(r, "hello");
        res_free(&r);
    }
    r = get(N, nav(U(A ":%d/resp?h=Content-Encoding:gzip&body=notgzip", S1.port)));
    ERR(r, "http: corrupt");
    CHECK(r.got);
    res_free(&r);
    r = get(N, nav(U(A ":%d/resp?h=Content-Encoding:gzip", S1.port)));
    OK(r);
    BODY(r, "");
    res_free(&r);
    r = get(N, nav(U(A ":%d/resp?h=Content-Encoding:x-foo&body=raw", S1.port)));
    OK(r);
    BODY(r, "raw");
    res_free(&r);
    buf_free(&z);
    buf_free(&e);
    buf_free(&zz);
}

/**
 * Check cancelling at every stage, freeing Net with requests open, and sync waiting.
 * @return (void)
 */
static void test_cancel(void) {
    for (int when = 0; when < 3; when++)
        for (int i = 0; i < 40; i++) {
            Res r = {.cancel_at = when};
            res_start(N, nav(U(A ":%d/resp?body=abcdefgh&repeat=100000&delay=%d", S1.port, i % 3)),
                      &r);
            if (!when) {
                if (i % 2)
                    os_sleep((i * 100) / 1000.);
                net_poll(N);
                if (!r.done)
                    net_cancel(r.r);
            } else
                CHECK(res_spin(N, &r.done, 5000));
            CHECK(net_active(N) == 0);
            res_free(&r);
        }
    for (int i = 0; i < 10; i++)
        net_poll(N);
    NetConfig c      = {.insecure_test_mode = true};
    Net* n           = net_new(&c);
    Res rs[40]       = {0};
    WsCallbacks none = {0};
    for (int i = 0; i < 40; i++)
        res_start(n,
                  nav(i % 4 == 3 ? S("http://nosuchhost.invalid/")
                                 : U(A ":%d/resp?body=abcdefgh&repeat=%d&delay=%d", S1.port,
                                     i * 1000, i % 3)),
                  &rs[i]);
    ws_connect(n, U("ws://localhost:%d/echo", S1.port), NULL, 0, (Str){0}, &none);
    os_sleep(3);
    net_poll(n);
    net_free(n);
    for (int i = 0; i < 40; i++)
        res_free(&rs[i]);
    Res a = {0}, b = {0};
    res_start(N, nav(U(A ":%d/resp?body=a", S1.port)), &a);
    res_start(N, nav(U(A ":%d/resp?body=b&delay=30", S1.port)), &b);
    CHECK(net_wait(N, b.r, 5000) && b.done && !a.done);
    CHECK(res_spin(N, &a.done, 5000));
    BODY(a, "a");
    BODY(b, "b");
    res_free(&a);
    res_free(&b);
    Res t = {0};
    res_start(N, nav(raw_more("HTTP/1.1 200 OK\r\n\r\npart", "&hang=1")), &t);
    CHECK(!net_wait(N, t.r, 200));
    BODY(t, "part");
    net_cancel(t.r);
    res_free(&t);
    Res s = {0};
    res_start(N,
              nav(raw_more("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\ndata: 1\n\n",
                           "&hang=1")),
              &s);
    f64 until = now_ms() + 3000;
    while (!s.chunks && now_ms() < until) {
        os_bell_wait(net_fd(N), 50);
        net_poll(N);
    }
    CHECK(s.chunks && !s.done);
    BODY(s, "data: 1\n\n");
    net_cancel(s.r);
    res_free(&s);
}

/**
 * Test fetching over HTTP/1.1 against two local servers.
 * @return (int)
 */
int main(void) {
    apart_begin();
    srv_start(&S1, serve_http, NULL);
    srv_start(&S2, serve_http, NULL);
    N = net_new(&(NetConfig){.insecure_test_mode = true});
    test_framing();
    test_request();
    test_redirects();
    test_cors();
    test_preflight();
    test_cross_origin();
    test_opaque();
    test_origin_referrer();
    test_cookies();
    late_answers();
    cache_of_encoded();
    cache_modes();
    cache_ranges_and_304();
    cache_storable_cases();
    cache_vary_and_invalidation();
    cache_partitions_and_clearing();
    cache_of_a_site();
    preconnect_of_cached();
    connection_forgotten();
    test_persistence();
    test_rest();
    test_schemes();
    test_encodings();
    test_cancel();
    net_free(N);
    srv_stop(&S1);
    srv_stop(&S2);
    SRV_CHECKS();
    TEST_DONE();
}
