#include "../scratch.h"
#include "../test.h"
#include "../../src/net/internal.h"

static CookieJar* jar;

/**
 * Store a Set-Cookie line for a URL in a context; false when it is refused.
 * @param url (const char*)
 * @param line (Str)
 * @param c (CookieCtx)
 * @return (bool)
 */
static bool set_ctx(const char* url, Str line, CookieCtx c) {
    Url u;
    CHECK(url_parse(str_c(url), NULL, &u));
    c.url   = &u;
    bool ok = cookie_jar_set(jar, &c, line);
    url_free(&u);
    return ok;
}

static char got[70000];

/**
 * Return the Cookie header for a URL in a context; valid until the next call.
 * @param url (const char*)
 * @param c (CookieCtx)
 * @return (Str)
 */
static Str get_ctx(const char* url, CookieCtx c) {
    Url u;
    Buf b = {0};
    CHECK(url_parse(str_c(url), NULL, &u));
    c.url = &u;
    cookie_jar_get(jar, &c, &b);
    url_free(&u);
    Str r = str_n(got, MIN(b.n, sizeof got));
    if (r.n)
        memcpy(got, b.p, r.n);
    buf_free(&b);
    return r;
}

#define HTTP                                                                                       \
    (CookieCtx) { .http_api = true, .safe_method = true }
#define DOM (CookieCtx){0}

/**
 * Store a Set-Cookie line from a same-site HTTP response.
 * @param url (const char*)
 * @param line (const char*)
 * @return (bool)
 */
static bool set(const char* url, const char* line) { return set_ctx(url, str_c(line), HTTP); }

/**
 * Return the Cookie header of a same-site HTTP request; valid until the next call.
 * @param url (const char*)
 * @return (Str)
 */
static Str get(const char* url) { return get_ctx(url, HTTP); }

/**
 * Start with an empty cookie jar.
 * @return (void)
 */
static void reset(void) {
    cookie_jar_free(jar);
    jar = cookie_jar_new(NULL);
}

#define U "http://web.test/cookies/resources/cookie.py"

/**
 * `lines` are separated by newlines and set in order on a fresh jar.
 * @param lines (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void expect(const char* lines, const char* want) {
    reset();
    for (const char* p = lines; p;) {
        const char* e = strchr(p, '\n');
        set_ctx(U, e ? str_n(p, (size_t)(e - p)) : str_c(p), HTTP);
        p = e ? e + 1 : NULL;
    }
    Str g = get(U);
    if (!str_eq(g, str_c(want)))
        fprintf(stderr, "for %s\n", lines);
    CHECK_STR(g, str_c(want));
}

/**
 * Check names, values, attributes and dates of Set-Cookie lines.
 * @return (void)
 */
static void parsing(void) {
    static const char* t[][2] = {
        {"test1=;  path = /", "test1="},
        {"=test=2", "test=2"},
        {"===test=2b", "==test=2b"},
        {"=test2c", "test2c"},
        {"test =3", "test=3"},
        {"   test=4", "test=4"},
        {"\"test=5\"=test\n\"test=5", "\"test=5"},
        {"test6;cool=dude", "test6"},
        {"$Version=1; test=7", "$Version=1"},
        {"test test=8", "test test=8"},
        {"\"test9;test\"=9", "\"test9"},
        {"=test=11\ntest11", "test11"},
        {"test11\ntest11a\n=test11b\ntest=11c", "test11b; test=11c"},
        {"test12=11\ntest12=12", "test12=12"},
        {"z=1\na=2\nz=3", "z=3; a=2"},
        {"testA=16\n=test16\ntestB=16", "testA=16; test16; testB=16"},
        {"=__Secure-abc=123\n=__Host-abc=123\n=__SeCuRe-abc=123\n__Host-abc\n__http-x\n=__Host-"
         "Http-a",
         ""},
        {"=", ""},
        {"", ""},
        {"%74=20", "%74=20"},
        {"a\tb=1", "a\tb=1"},
        {"a\x01"
         "b=1",
         ""},
        {"a=1; x\x7f", ""},
        {"a=\xE4\xB8\xAD", "a=\xE4\xB8\xAD"},

        {"test=1; Expires=Fri, 01 Jan 2038 00:00:00 GMT", "test=1"},
        {"test=2; Expires=Fri 01 Jan 2038 00:00:00 GMT, baz=qux", "test=2"},
        {"test=5; expires=Thu, 10 Apr 1980 16:33:12 GMT", ""},
        {"test=7; Expires=Thu Apr 10 1980 16:33:12 GMT", ""},
        {"test=8; Expires=Apr 10 1980 16:33:12 GMT", ""},
        {"test=9; Expires=Thu Apr 10 1980 16:33:12 GMT-0700 (Pacific Daylight Time)", ""},
        {"test=10; Expires=Thu Apr 10 1980 16:33:12 GMT; Max-Age=1000", "test=10"},
        {"test=12; Expires=Fri Jan 01 03:14:07 2038", "test=12"},
        {"a=1; Expires=Fri, 30 Feb 1980 00:00:00 GMT", "a=1"},
        {"a=1; Expires=Fri, 29 Feb 1980 00:00:00 GMT", ""},
        {"a=1; expires=Mon, 10-Dec-79 20:15:03 GMT", ""},
        {"a=1; expires=10 Dec 1979", "a=1"},
        {"a=1; expires=10 Dec 1979 24:00:00", "a=1"},

        {"test=1; Max-Age=50,399", "test=1"},
        {"test=3; max-age=0", ""},
        {"test=5; max-age=-20", ""},
        {"testA=7; max-age=60\ntestB=7; max-age=60\ntestA=x; max-age=0", "testB=7"},
        {"test=11; max-age=+0", "test=11"},
        {"test=13; expires=Thu, 01 Jan 1970 00:00:00 GMT; max-age=+60", ""},
        {"test=14; max-age=", "test=14"},
        {"a=1; max-age=--0", "a=1"},
        {"a=1; max-age=99999999999999999999999999999", "a=1"},

        {"a=1; path=/cookies", "a=1"},
        {"a=1; path=/cookie", ""},
        {"a=1; path=/cookies/", "a=1"},
        {"a=1; path=/x; path=/cookies", "a=1"},
        {"a=1; path=/x; path=", "a=1"},
        {"a=1; path=/x; path=nope", "a=1"},
        {"a=1; path=/; path=/z\xE4", ""},
        {"a=1; path=/z\xE4; path=/", "a=1"},
        {"a=1; path=/cookies/resources/cookie.py", "a=1"},
        {"a=1; path=/\nb=2; path=/cookies\nc=3; path=/", "b=2; a=1; c=3"},

        {"a=1; domain=web.test", "a=1"},
        {"a=1; domain=.WEB.test", "a=1"},
        {"a=1; domain=..web.test", ""},
        {"a=1; domain=test", ""},
        {"a=1; domain=other.test", ""},
        {"a=1; domain=x.web.test", ""},
        {"a=1; domain=eb.test", ""},
        {"a=1; domain=", "a=1"},
        {"a=1; domain=other.test; domain=", "a=1"},
        {"a=1; domain=\xC3\xA9.test", ""},

        {"a=1; secure", ""},
        {"__Secure-a=1", ""},
        {"a=1; samesite=none", ""},
        {"a=1; partitioned", ""},
        {"a=1; samesite=bogus", "a=1"},
    };
    for (size_t i = 0; i < ARRAY_LEN(t); i++)
        expect(t[i][0], t[i][1]);

    Buf b = {0};
    for (int k = 0; k < 2; k++) {
        b.n = 0;
        buf_puts(&b, S("a="));
        for (int i = 0; i < 4095 + k; i++)
            buf_putc(&b, 'x');
        reset();
        CHECK(set_ctx(U, buf_str(&b), HTTP) == !k);
        b.n = 0;
        buf_puts(&b, S("a=1; path=/"));
        for (int i = 0; i < 1023 + k; i++)
            buf_putc(&b, 'x');
        set_ctx(U, buf_str(&b), HTTP);
        CHECK(str_eq(get(U), S("a=1")) == !!k);
    }
    buf_free(&b);
}

/**
 * Check domains, public suffixes, paths, Secure, HttpOnly and name prefixes.
 * @return (void)
 */
static void scoping(void) {
    reset();
    CHECK(set("https://a.example.co.uk/", "d=1; domain=example.co.uk"));
    CHECK(set("https://a.example.co.uk/", "h=2"));
    CHECK(!set("https://a.example.co.uk/", "x=1; domain=co.uk"));
    CHECK_STR(get("https://a.example.co.uk/"), S("d=1; h=2"));
    CHECK_STR(get("https://b.a.example.co.uk/"), S("d=1"));
    CHECK_STR(get("https://example.co.uk/"), S("d=1"));
    CHECK_STR(get("https://badexample.co.uk/"), S(""));
    CHECK(set("https://github.io/", "own=1; domain=github.io"));
    CHECK_STR(get("https://github.io/"), S("own=1"));
    CHECK_STR(get("https://x.github.io/"), S(""));
    CHECK(set("http://127.0.0.1/", "ip=1; domain=127.0.0.1"));
    CHECK(!set("http://127.0.0.1/", "ip=1; domain=0.0.1"));
    CHECK_STR(get("http://127.0.0.1:8080/x"), S("ip=1"));
    CHECK(!set("ftp://a.test/", "a=1"));
    CHECK_STR(get("wss://a.example.co.uk/"), S("d=1; h=2"));

    reset();
    CHECK(set("https://s.test/", "s=1; secure; path=/login"));
    CHECK_STR(get("https://s.test/login"), S("s=1"));
    CHECK_STR(get("http://s.test/login"), S(""));
    CHECK(!set("http://s.test/", "s=2; path=/login/en"));
    CHECK(set("http://s.test/", "s=2; path=/"));
    CHECK(set("http://localhost/", "l=1; secure"));
    CHECK(set("https://s.test/", "ho=1; httponly"));
    CHECK_STR(get_ctx("https://s.test/", DOM), S("s=2"));
    CHECK(!set_ctx("https://s.test/", S("ho=2"), DOM));
    CHECK(!set_ctx("https://s.test/", S("new=2; httponly"), DOM));
    CHECK_STR(get("https://s.test/"), S("s=2; ho=1"));

    reset();

    static const struct {
        const char* line;
        bool dom, http;
    } p[] = {
        {"__Secure-a=1; secure", 1, 1},
        {"__secure-a=1", 0, 0},
        {"__Host-a=1; secure; path=/", 1, 1},
        {"__Host-a=1; secure", 0, 0},
        {"__Host-a=1; secure; path=", 0, 0},
        {"__Host-a=1; path=/", 0, 0},
        {"__Host-a=1; secure; path=/x", 0, 0},
        {"__HOST-a=1; secure; path=/; domain=p.test", 0, 0},
        {"__Http-a=1; secure", 0, 0},
        {"__Http-a=1; secure; httponly", 0, 1},
        {"__Http-a=1; httponly", 0, 0},
        {"__Host-Http-a=1; secure; path=/", 0, 0},
        {"__Host-Http-a=1; secure; path=/; httponly", 0, 1},
        {"__Host-Http-a=1; secure; path=/c/; httponly", 0, 0},
    };

    for (size_t i = 0; i < ARRAY_LEN(p); i++) {
        reset();
        bool d = set_ctx("https://p.test/", str_c(p[i].line), DOM);
        reset();
        bool h = set("https://p.test/", p[i].line);
        if (d != p[i].dom || h != p[i].http)
            fprintf(stderr, "for %s\n", p[i].line);
        CHECK(d == p[i].dom && h == p[i].http);
    }
}

/**
 * Check SameSite rules and partitioned cookies.
 * @return (void)
 */
static void same_site(void) {
    reset();
    const char* u = "https://a.test/";
    CHECK(set(u, "strict=1; samesite=strict"));
    CHECK(set(u, "lax=1; samesite=LAX"));
    CHECK(set(u, "def=1"));
    CHECK(set(u, "none=1; samesite=none; secure"));
    CHECK_STR(get(u), S("strict=1; lax=1; def=1; none=1"));
    CookieCtx nav = {
        .http_api = true, .cross_site = true, .top_level_nav = true, .safe_method = true};
    CHECK_STR(get_ctx(u, nav), S("lax=1; def=1; none=1"));
    nav.safe_method = false;
    CHECK_STR(get_ctx(u, nav), S("none=1"));
    CHECK(set_ctx(u, S("strict=2; samesite=strict"), nav));
    CookieCtx sub = {.http_api = true, .cross_site = true, .safe_method = true};
    CHECK_STR(get_ctx(u, sub), S("none=1"));
    CHECK(!set_ctx(u, S("lax=2; samesite=lax"), sub) && !set_ctx(u, S("def=2"), sub));
    CHECK(set_ctx(u, S("none=2; samesite=none; secure"), sub));
    CHECK_STR(get_ctx(u, (CookieCtx){.cross_site = true}), S("none=2"));
    CHECK_STR(get(u), S("strict=2; lax=1; def=1; none=2"));

    reset();
    CookieCtx in_a = {.http_api    = true,
                      .cross_site  = true,
                      .safe_method = true,
                      .partition   = S("https://www.top.test")},
              in_b = in_a;
    in_b.partition = S("https://other.test");
    CHECK(set_ctx(u, S("p=a; secure; samesite=none; partitioned"), in_a));
    CHECK(set_ctx(u, S("p=b; secure; samesite=none; partitioned"), in_b));
    CHECK(set(u, "p=0"));
    CHECK_STR(get(u), S("p=0"));
    CHECK_STR(get_ctx(u, in_b), S("p=b"));
    in_a.partition = S("https://sub.top.test:8443");
    CHECK_STR(get_ctx(u, in_a), S("p=a"));
    in_a.partition = S("http://top.test");
    CHECK_STR(get_ctx(u, in_a), S(""));
}

/**
 * Check that a flood of cookies evicts neither other sites nor secure cookies.
 * @return (void)
 */
static void limits(void) {
    reset();
    char url[64], line[64];
    set("https://victim.test/", "keep=1");
    set("https://flood.test/", "sec=1; secure");
    for (int i = 0; i < 1000; i++) {
        snprintf(url, sizeof url, "https://h%d.flood.test/", i % 100);
        snprintf(line, sizeof line, "n%d=1", i);
        set(url, line);
    }
    CHECK(cookie_jar_count(jar) <= 181);
    CHECK_STR(get("https://victim.test/"), S("keep=1"));
    CHECK_STR(get("https://flood.test/"), S("sec=1"));
    for (int i = 0; i < 5000; i++) {
        snprintf(url, sizeof url, "https://site%d.test/", i);
        set(url, "a=1");
    }
    CHECK(cookie_jar_count(jar) <= 3300);
}

/**
 * Check that a service on many sites keeps its cookies on each: what it has below one site does
 * not push out what it has below another, and below one there is still a limit.
 * @return (void)
 */
static void limits_apart(void) {
    CookieCtx below = {
        .http_api = true, .cross_site = true, .third_party = true, .safe_method = true};
    char site[64], line[96];
    reset();
    for (int i = 0; i < 100; i++)
        for (int k = 0; k < 4; k++) {
            snprintf(site, sizeof site, "https://s%d.test", i);
            snprintf(line, sizeof line, "c%d=1; secure; samesite=none; partitioned", k);
            below.partition = str_c(site);
            CHECK(set_ctx("https://service.test/", str_c(line), below));
        }
    below.partition = S("https://s0.test");
    CHECK_STR(get_ctx("https://service.test/", below), S("c0=1; c1=1; c2=1; c3=1"));
    for (int i = 0; i < 400; i++) {
        snprintf(line, sizeof line, "f%d=1; secure; samesite=none; partitioned", i);
        set_ctx("https://service.test/", str_c(line), below);
    }
    CHECK(cookie_jar_count(jar) <= 99 * 4 + 180);
}

/**
 * Check that third parties have nothing but Partitioned cookies.
 * @return (void)
 */
static void third_parties(void) {
    const char* u      = "https://b.test/";
    CookieCtx embedded = {.http_api    = true,
                          .safe_method = true,
                          .cross_site  = true,
                          .third_party = true,
                          .partition   = S("https://a.test")};
    reset();
    CHECK(set(u, "own=1; samesite=none; secure"));
    CHECK(!set_ctx(u, S("new=1; samesite=none; secure"), embedded));
    CHECK(!set_ctx(u, S("own=; samesite=none; secure; max-age=0"), embedded));
    CHECK(set_ctx(u, S("part=1; samesite=none; secure; partitioned"), embedded));
    CHECK_STR(get_ctx(u, embedded), S("part=1"));
    CHECK_STR(get(u), S("own=1"));
    embedded.partition = S("https://c.test");
    CHECK_STR(get_ctx(u, embedded), S(""));
    set("https://b.test/", "mine=1; samesite=none; secure; partitioned");
    embedded.partition = S("null");
    CHECK(!set_ctx(u, S("part=2; samesite=none; secure; partitioned"), embedded));
    CHECK_STR(get_ctx(u, embedded), S(""));
}

/**
 * Check what reaches the disk: nothing of sites that are not kept, and what script sets for a week.
 * @param dir (const char*)
 * @return (void)
 */
static void kept_sites(const char* dir) {
    CookieCtx below_a = {.http_api    = true,
                         .cross_site  = true,
                         .third_party = true,
                         .partition   = S("https://sub.a.test")};
    cookie_jar_free(jar);
    jar = cookie_jar_new(dir);
    set("https://a.test/", "a=1; max-age=1000");
    set("https://x.b.test/", "b=1; max-age=1000");
    set_ctx("https://b.test/", S("ba=1; max-age=1000; samesite=none; secure; partitioned"),
            below_a);
    CHECK(cookie_jar_keep(jar, S("a.test")) && !cookie_jar_keep(jar, S("a.test")));
    CHECK(cookie_jar_kept(jar, S("a.test")) && !cookie_jar_kept(jar, S("b.test")));
    cookie_jar_free(jar);
    jar = cookie_jar_new(dir);
    CHECK_STR(get("https://a.test/"), S("a=1"));
    CHECK_STR(get("https://x.b.test/"), S(""));
    CHECK_STR(get_ctx("https://b.test/", below_a), S("ba=1"));
    CHECK(cookie_jar_kept(jar, S("a.test")) && !cookie_jar_kept(jar, S("b.test")));
    cookie_jar_clear(jar);
    CHECK(!cookie_jar_kept(jar, S("a.test")));

    cookie_jar_keep(jar, S("a.test"));
    set("https://a.test/", "server=1; max-age=9999999");
    set_ctx("https://a.test/", S("script=1; max-age=9999999"), DOM);
    set_ctx("https://a.test/", S("short=1; max-age=1000"), DOM);
    set_ctx("https://a.test/", S("session=1"), DOM);
    CookieCtx unprotected  = DOM;
    unprotected.long_lived = true;
    set_ctx("https://a.test/", S("free=1; max-age=9999999"), unprotected);
    cookie_jar_flush(jar, true);
    char path[512];
    snprintf(path, sizeof path, "%s/cookies", dir);
    Buf b = {0};
    CHECK(file_read(path, &b));
    f64 now = wall_ms(), day = 86400e3;

    static const struct {
        const char* name;
        f64 lo, hi;
    } want[] = {{"\tserver\t", 100, 120},
                {"\tfree\t", 100, 120},
                {"\tscript\t", 6.9, 7.001},
                {"\tshort\t", 0, 0.02}};

    for (size_t i = 0; i < ARRAY_LEN(want); i++) {
        ptrdiff_t at = str_find(buf_str(&b), str_c(want[i].name));
        CHECK(at > 0);
        f64 expires = 0;
        if (at > 0)
            CHECK(sscanf(b.p + at + strlen(want[i].name), "1\t%*f\t%*f\t%lf", &expires) == 1);
        CHECK(expires > now + want[i].lo * day && expires <= now + want[i].hi * day + 1);
    }
    CHECK(str_find(buf_str(&b), S("session")) < 0);
    buf_free(&b);
}

/**
 * Check that session cookies outlive the run only when that is wanted, for the site of a tab that
 * comes back, and not those of sites that are not kept or of pages without a site.
 * @param dir (const char*)
 * @return (void)
 */
static void resumed(const char* dir) {
    CookieCtx below_a = {.http_api    = true,
                         .cross_site  = true,
                         .third_party = true,
                         .partition   = S("https://a.test")};
    CookieCtx bare    = {.http_api = true, .third_party = true, .partition = S(NET_BARE "7")};
    cookie_jar_clear(jar);
    for (int round = 0; round < 3; round++) {
        cookie_jar_set_resume(jar, round < 2);
        if (!round) {
            cookie_jar_keep(jar, S("a.test"));
            cookie_jar_keep(jar, S("b.test"));
            set("https://www.a.test/", "s=1; secure; httponly");
            set("https://a.test/", "old=1");
            set("https://b.test/", "s=2");
            set("https://c.test/", "s=3");
            set_ctx("https://w.test/", S("w=1; secure; samesite=none; partitioned"), below_a);
            CHECK(set_ctx("https://a.test/", S("bare=1; secure"), bare));
        }
        cookie_jar_free(jar);
        jar = cookie_jar_new(dir);
        CHECK(cookie_jar_count(jar) == 0);
        CHECK_STR(get("https://www.a.test/"), S(""));
        cookie_jar_set_resume(jar, round < 1);
        set("https://a.test/", "old=2");
        cookie_jar_resume(jar, S("a.test"));
        cookie_jar_resume(jar, S("c.test"));
        CHECK_STR(get("https://www.a.test/"), round ? S("") : S("s=1"));
        CHECK_STR(get_ctx("https://w.test/", below_a), round ? S("") : S("w=1"));
        CHECK_STR(get("https://a.test/"), S("old=2"));
        CHECK_STR(get("https://b.test/"), S(""));
        CHECK_STR(get("https://c.test/"), S(""));
    }
    u64 bytes = 0;
    cookie_jar_clear(jar);
    cookie_jar_set_resume(jar, true);
    cookie_jar_keep(jar, S("a.test"));
    set("https://a.test/", "s=1");
    cookie_jar_free(jar);
    jar = cookie_jar_new(dir);
    cookie_jar_set_resume(jar, true);
    CHECK(cookie_jar_site(jar, S("a.test"), true, &bytes) == 1 && bytes == 2);
    cookie_jar_resume(jar, S("a.test"));
    CHECK_STR(get("https://a.test/"), S(""));
    cookie_jar_clear(jar);
}

/**
 * Check saving to a private file, loading, and damaged lines.
 * @param dir (const char*)
 * @return (void)
 */
static void persistence(const char* dir) {
    char path[512];
    snprintf(path, sizeof path, "%s/cookies", dir);
    os_remove(path);
    cookie_jar_free(jar);
    jar           = cookie_jar_new(dir);
    const char* u = "https://a.test/";
    set(u, "session=1");
    set(u, "keep=a\tb%09; max-age=1000; secure; httponly; samesite=strict");
    set(u, "=nameless; max-age=1000");
    set(u, "wide=1; max-age=1000; domain=a.test; path=/p");
    cookie_jar_keep(jar, S("a.test"));
    cookie_jar_free(jar);
    CHECK(scratch_private(path));
    jar = cookie_jar_new(dir);
    CHECK_STR(get("https://a.test/p"), S("wide=1; keep=a\tb%09; nameless"));
    CHECK_STR(get("https://x.a.test/p"), S("wide=1"));
    CHECK_STR(get_ctx(u, DOM), S("nameless"));
    CHECK_STR(get_ctx(u, (CookieCtx){.http_api      = true,
                                     .cross_site    = true,
                                     .top_level_nav = true,
                                     .safe_method   = true}),
              S("nameless"));
    cookie_jar_clear(jar);
    cookie_jar_free(jar);
    jar = cookie_jar_new(dir);
    CHECK(cookie_jar_count(jar) == 0);

    f64 now = wall_ms();
    Buf b   = {0};
    buf_printf(
        &b,
        "browser-cookies "
        "1\na.test\t/\t\tok\t1\t1\t1\t%.0f\t1000\na.test\t/\t\tshort\t1\n\n\t/"
        "\t\tx\t1\t1\t1\t%.0f\t1000\na.test\t/\t\tflag\t1\t1\t1\t%.0f\t1009\n"
        "a.test\t/\t\told\t1\t1\t1\t5\t1000\na.test\t/\t\tnan\t1\tnan\t1\t%.0f\t1000\ntest\t/"
        "\t\tsuffix\t1\t1\t1\t%.0f\t0000\na.test\t/\t\tctl\t%%0A\t1\t1\t%.0f\t1000",
        now + 1e6, now + 1e6, now + 1e6, now + 1e6, now + 1e6, now + 1e6);
    cookie_jar_free(jar);
    CHECK(file_write(path, buf_str(&b)));
    jar = cookie_jar_new(dir);
    CHECK_STR(get(u), S("ok=1"));
    CHECK(cookie_jar_count(jar) == 1);
    u32 rng = 7;
    for (int i = 0; i < 300; i++) {
        Buf m = {0};
        buf_puts(&m, buf_str(&b));
        for (int k = 0; k < 6; k++) {
            rng                               = rng * 1664525 + 1013904223;
            m.p[18 + (rng >> 8) % (m.n - 18)] = "\t\n%01a/\xFF"[rng >> 29];
        }
        cookie_jar_free(jar);
        file_write(path, buf_str(&m));
        jar = cookie_jar_new(dir);
        get(u);
        buf_free(&m);
    }
    buf_free(&b);
    cookie_jar_free(jar);
    jar = NULL;
    os_remove(path);
}

/**
 * Check that a site's cookies are counted and deleted without touching those of others.
 * @return (void)
 */
static void one_site(void) {
    jar = cookie_jar_new(NULL);
    set("https://a.shop.test/", "one=11");
    set("https://shop.test/", "two=2; domain=shop.test");
    set("https://myshop.test/", "near=1");
    set("http://localhost/", "host=1");
    CookieCtx inside = {.http_api    = true,
                        .cross_site  = true,
                        .safe_method = true,
                        .partition   = S("https://www.shop.test")};
    CHECK(set_ctx("https://ads.test/", S("p=1; secure; samesite=none; partitioned"), inside));
    CHECK(set_ctx("https://ads.test/", S("p=1; secure; samesite=none"), inside));
    u64 bytes = 0;
    CHECK(cookie_jar_site(jar, S("shop.test"), false, &bytes) == 3 && bytes == 5 + 4 + 2);
    CHECK(cookie_jar_site(jar, S("localhost"), false, &bytes) == 1);
    CHECK(cookie_jar_site(jar, S("test"), false, &bytes) == 0 && cookie_jar_count(jar) == 6);
    CHECK(cookie_jar_site(jar, S("shop.test"), true, &bytes) == 3 && cookie_jar_count(jar) == 3);
    CHECK_STR(get("https://a.shop.test/"), S(""));
    CHECK_STR(get("https://myshop.test/"), S("near=1"));
    CHECK_STR(get("https://ads.test/"), S("p=1"));
    CHECK(net_key_of_site(S("https://a.shop.test:81"), S("shop.test")));
    CHECK(net_key_of_site(S("https://ads.test^https://shop.test"), S("shop.test")));
    CHECK(!net_key_of_site(S("https://myshop.test"), S("shop.test")));
    CHECK(net_key_of_site(S("null https://shop.test"), S("shop.test")));
    CHECK(!net_key_of_site(S("null 5 1766650000000"), S("shop.test")));
    CHECK(!net_key_of_site(S("null"), S("shop.test")) && net_key_of_site(S("null"), S("")));
    cookie_jar_free(jar);
    jar = NULL;
}

/**
 * Test the cookie jar.
 * @return (int)
 */
int main(void) {
    parsing();
    scoping();
    same_site();
    cookie_jar_free(jar);
    one_site();
    jar = cookie_jar_new(NULL);
    limits();
    limits_apart();
    ScratchPath dir;
    CHECK(scratch_new(dir, "url_cookie"));
    log_level = LOG_ERROR;
    third_parties();
    kept_sites(dir);
    resumed(dir);
    persistence(dir);
    CHECK(os_remove_dir(dir));
    TEST_DONE();
}
