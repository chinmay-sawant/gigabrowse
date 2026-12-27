#include "../test.h"
#include "../../src/net/internal.h"

/**
 * Check public suffixes and registrable domains.
 * @return (void)
 */
static void psl(void) {
    static const struct {
        Str host, suffix, reg;
    } t[] = {
        {S("com"), S("com"), S("")},
        {S("example.com"), S("com"), S("example.com")},
        {S("sub.www.example.com"), S("com"), S("example.com")},
        {S("example.com."), S("com."), S("example.com.")},
        {S("github.io"), S("github.io"), S("")},
        {S("whatwg.github.io"), S("github.io"), S("whatwg.github.io")},
        {S("example.xn--kgbechtv"), S("xn--kgbechtv"), S("example.xn--kgbechtv")},
        {S("sub.example.xn--kgbechtv"), S("xn--kgbechtv"), S("example.xn--kgbechtv")},
        {S("[2001:db8:85a3::8a2e:370:7334]"), S(""), S("")},
        {S("127.0.0.1"), S(""), S("")},
        {S(""), S(""), S("")},
        {S("."), S(""), S("")},
        {S("localhost"), S("localhost"), S("")},
        {S("ck"), S("ck"), S("")},
        {S("test.ck"), S("test.ck"), S("")},
        {S("b.test.ck"), S("test.ck"), S("b.test.ck")},
        {S("www.ck"), S("ck"), S("www.ck")},
        {S("a.www.ck"), S("ck"), S("www.ck")},
        {S("kobe.jp"), S("jp"), S("kobe.jp")},
        {S("c.kobe.jp"), S("c.kobe.jp"), S("")},
        {S("b.c.kobe.jp"), S("c.kobe.jp"), S("b.c.kobe.jp")},
        {S("x.city.kobe.jp"), S("kobe.jp"), S("city.kobe.jp")},
        {S("www.b.c.co.uk"), S("co.uk"), S("c.co.uk")},
        {S("xn--85x722f.com.cn"), S("com.cn"), S("xn--85x722f.com.cn")},
        {S("a.xn--55qx5d.cn"), S("xn--55qx5d.cn"), S("a.xn--55qx5d.cn")},
        {S("a..com"), S("com"), S("")},
        {S(".example.com"), S("com"), S("")},
    };

    for (size_t i = 0; i < ARRAY_LEN(t); i++) {
        CHECK_STR(psl_public_suffix(t[i].host), t[i].suffix);
        CHECK_STR(psl_registrable_domain(t[i].host), t[i].reg);
    }
}

/**
 * Check same-origin and same-site for pairs of URLs.
 * @return (void)
 */
static void origins(void) {
    static const struct {
        const char *a, *b;
        bool origin, site;
    } t[] = {
        {"https://a.x.com/1", "https://a.x.com:443/2", 1, 1},
        {"https://a.x.com", "https://b.x.com:8080", 0, 1},
        {"http://a.x.com", "https://a.x.com", 0, 0},
        {"wss://a.x.com", "https://b.x.com", 0, 1},
        {"https://a.github.io", "https://b.github.io", 0, 0},
        {"http://127.0.0.1", "http://127.0.0.1:1", 0, 1},
        {"http://127.0.0.1", "http://1.0.0.1", 0, 0},
        {"file:///a", "file:///a", 0, 0},
        {"data:,x", "data:,x", 0, 0},
        {"blob:https://x.com/uuid", "https://x.com", 1, 1},
        {"blob:ftp://x.com/uuid", "ftp://x.com", 0, 0},
        {"http://localhost", "http://localhost:81", 0, 1},
        {"http://com", "http://x.com", 0, 0},
    };

    for (size_t i = 0; i < ARRAY_LEN(t); i++) {
        Url a, b;
        CHECK(url_parse(str_c(t[i].a), NULL, &a) && url_parse(str_c(t[i].b), NULL, &b));
        if (url_same_origin(&a, &b) != t[i].origin || url_same_site(&a, &b) != t[i].site)
            fprintf(stderr, "for %s and %s\n", t[i].a, t[i].b);
        CHECK(url_same_origin(&a, &b) == t[i].origin && url_same_site(&a, &b) == t[i].site);
        CHECK(url_same_origin(&b, &a) == t[i].origin && url_same_site(&b, &a) == t[i].site);
        url_free(&a);
        url_free(&b);
    }
}

/**
 * Append a form field as "[name|value]" to the Buf at ud.
 * @param ud (void*)
 * @param k (Str)
 * @param v (Str)
 * @return (void)
 */
static void collect(void* ud, Str k, Str v) {
    buf_printf(ud, "[" STR_FMT "|" STR_FMT "]", STR_ARG(k), STR_ARG(v));
}

/**
 * Check form encoding, percent-encode sets and display of international hosts.
 * @return (void)
 */
static void encoding(void) {
    Buf b = {0};
    url_form_parse(S("a=1&&b=2=3&c&=d&%zz+%41=%C3%A9%FF&"), collect, &b);
    CHECK_STR(buf_str(&b), S("[a|1][b|2=3][c|][|d][%zz A|\xC3\xA9\xEF\xBF\xBD]"));
    b.n = 0;
    url_form_append(&b, S("a b&=*-._~"), S("\xC3\xA9'()!\xED\xA0\x80"));
    url_form_append(&b, S(""), S(""));
    CHECK_STR(buf_str(&b), S("a+b%26%3D*-._%7E=%C3%A9%27%28%29%21%EF%BF%BD&="));

    static const struct {
        const char* set;
        Str want;
    } t[] = {
        {"component",
         S("%20!%22%23%24%25%26'()*%2B%2C-.%2F%3A%3B%3C%3D%3E%3F%40%5B%5C%5D%5E_%60%7B%7C%7D~%7F")},
        {"form", S("+%21%22%23%24%25%26%27%28%29*%2B%2C-.%2F%3A%3B%3C%3D%3E%3F%40%5B%5C%5D%5E_%60%"
                   "7B%7C%7D%7E%7F")},
        {"userinfo",
         S("%20!%22%23$%&'()*+,-.%2F%3A%3B%3C%3D%3E%3F%40%5B%5C%5D%5E_%60%7B%7C%7D~%7F")},
        {"path", S("%20!%22%23$%&'()*+,-./:;%3C=%3E%3F@[\\]%5E_%60%7B|%7D~%7F")},
        {"query", S("%20!%22%23$%&'()*+,-./:;%3C=%3E?@[\\]^_`{|}~%7F")},
        {"special-query", S("%20!%22%23$%&%27()*+,-./:;%3C=%3E?@[\\]^_`{|}~%7F")},
        {"fragment", S("%20!%22#$%&'()*+,-./:;%3C=%3E?@[\\]^_%60{|}~%7F")},
    };

    for (size_t i = 0; i < ARRAY_LEN(t); i++) {
        b.n = 0;
        url_percent_encode(S(" !\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~\x7F"), t[i].set, &b);
        CHECK_STR(buf_str(&b), t[i].want);
    }
    b.n = 0;
    url_percent_decode(S("%25%s%1G%41%4"), &b);
    CHECK_STR(buf_str(&b), S("%%s%1GA%4"));
    b.n = 0;
    idna_to_unicode(S("xn--mnchen-3ya.xn--a.example"), &b);
    CHECK_STR(buf_str(&b), S("xn--mnchen-3ya.xn--a.example"));
    b.n = 0;
    idna_to_unicode(S("xn--mnchen-3ya.example"), &b);
    CHECK_STR(buf_str(&b), S("m\xC3\xBCnchen.example"));
    Arena a = {0};
    CHECK_STR(url_resolve(&a, S("http://a/b/c?q#f"), S("../d")), S("http://a/d"));
    CHECK_STR(url_resolve(&a, S(""), S(" HTTP://A ")), S("http://a/"));
    CHECK(!url_resolve(&a, S(""), S("x")).p && !url_resolve(&a, S("x"), S("http://a/")).p);
    arena_free(&a);
    buf_free(&b);
}

static u32 rng = 12345;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng % n;
}

/**
 * Add the length of a form field to the size at ud.
 * @param ud (void*)
 * @param k (Str)
 * @param v (Str)
 * @return (void)
 */
static void ignore(void* ud, Str k, Str v) { *(size_t*)ud += k.n + v.n; }

static const char* seeds[] = {
    "https://user:pa@ss@ex\xC3\xA4mple.com:8080/a/../b/%2e%2E/c?q=1&r#frag",
    "file:///C|/x/../y",
    "file://host/C:/../z",
    "non-special:/..//p",
    "foo://[1:2::3:4]:9/x",
    "http://0x7f.1/",
    "http://[::1.2.3.4]/",
    "mailto:x y ?q #f",
    "//h/p",
    "\\\\h\\p",
    "?q",
    "#f",
    "../..",
    "data:text/plain;charset=\"a\\\"b\";base64,YWJj ZA==",
    "https://xn--mgba3a4f16a.xn--ls8h.\xD7\x90\xD6\xB7\xE2\x80\x8D/",
    "text/html;charset=\"utf-8\";x=y, */*, a/b;c=d",
    ("n=v; Path=/a; Domain=b.test; Expires=Fri, 01 Jan 2038 00:00:00 GMT; Max-Age=5; Secure; "
     "SameSite=None; Partitioned"),
    "https://\xF0\x9F\x92\xA9.\xEF\xBC\x8E\xE1\x84\x80\xE1\x85\xA1/",
    "blob:https://a.b/c",
};

/**
 * Return a random seed with up to five random pieces or bytes put in or written over it.
 * @return (Buf)
 */
static Buf damaged(void) {
    static const char* bits[] = {"/",
                                 "\\",
                                 ":",
                                 "@",
                                 "[",
                                 "]",
                                 "?",
                                 "#",
                                 "%",
                                 "%2e",
                                 ".",
                                 "..",
                                 "xn--",
                                 "0x",
                                 "|",
                                 "\t",
                                 "\xED\xA0\x80",
                                 "\xE2\x80\x8C",
                                 "\xCC\x81",
                                 ";",
                                 "=",
                                 "\"",
                                 ",",
                                 "\xFF",
                                 "C:",
                                 "//",
                                 " "};
    Buf s                     = {0};
    buf_puts(&s, str_c(seeds[rnd(ARRAY_LEN(seeds))]));
    for (u32 k = rnd(6); k--;) {
        size_t p = rnd((u32)s.n + 1);
        Str bit  = str_c(bits[rnd(ARRAY_LEN(bits))]);
        Buf m    = {0};
        buf_put(&m, s.p, p);
        if (rnd(4))
            buf_puts(&m, bit);
        else
            buf_putc(&m, (char)rnd(256));
        size_t skip = rnd(3);
        if (skip > s.n - p)
            skip = s.n - p;
        buf_put(&m, s.p + p + skip, s.n - p - skip);
        buf_free(&s);
        s = m;
    }
    return s;
}

/**
 * Parse in as a URL: it must reparse the same, also after setters; feed it to cookies and data:.
 * @param in (Str)
 * @param jar (CookieJar*)
 * @return (void)
 */
static void fuzz_url(Str in, CookieJar* jar) {
    Buf o = {0}, o2 = {0};
    Url base, u;
    bool has_base = url_parse(str_c(seeds[rnd(ARRAY_LEN(seeds))]), NULL, &base);
    if (url_parse(in, has_base ? &base : NULL, &u)) {
        Url v;
        bool ok = url_parse(u.href, NULL, &v);
        if (!ok || !str_eq(u.href, v.href))
            fprintf(stderr, "not idempotent: " STR_FMT "\n", STR_ARG(u.href));
        CHECK(ok && str_eq(u.href, v.href) && str_eq(u.path, v.path) && u.has_host == v.has_host);
        url_free(&v);
        for (int k = 0; k < 3; k++) {
            url_set(&u, (UrlPart)rnd(URL_HASH + 1), str_sub(in, rnd((u32)in.n + 1), in.n));
            ok = url_parse(u.href, NULL, &v);
            if (!ok || !str_eq(u.href, v.href))
                fprintf(stderr, "setter not idempotent: " STR_FMT "\n", STR_ARG(u.href));
            CHECK(ok && str_eq(u.href, v.href));
            url_free(&v);
        }
        url_origin(&u, &o);
        data_url_process(&u, &o, &o2);
        CookieCtx c = {.url = &u, .http_api = rnd(2), .cross_site = rnd(2), .partition = in};
        cookie_jar_set(jar, &c, in);
        cookie_jar_get(jar, &c, &o);
        url_free(&u);
    }
    if (has_base)
        url_free(&base);
    buf_free(&o);
    buf_free(&o2);
}

/**
 * Parse in as a MIME type, which must serialize and reparse the same.
 * @param in (Str)
 * @return (void)
 */
static void fuzz_mime(Str in) {
    Buf o = {0}, o2 = {0};
    MimeType m;
    if (mime_parse(in, &m)) {
        MimeType m2;
        mime_serialize(&m, &o);
        CHECK(mime_parse(buf_str(&o), &m2));
        mime_serialize(&m2, &o2);
        CHECK_STR(buf_str(&o2), buf_str(&o));
        mime_free(&m2);
    }
    mime_free(&m);
    buf_free(&o);
    buf_free(&o2);
}

/**
 * Parse damaged input as everything here; URLs and MIME types must reparse the same.
 * @param rounds (int)
 * @return (void)
 */
static void fuzz(int rounds) {
    CookieJar* jar = cookie_jar_new(NULL);
    size_t sink    = 0;
    for (int i = 0; i < rounds; i++) {
        Buf s = damaged(), o = {0};

        char* exact = xmalloc(s.n);
        if (s.n)
            memcpy(exact, s.p, s.n);
        Str in = str_n(exact, s.n);
        fuzz_url(in, jar);
        fuzz_mime(in);
        static const char* ctx[] = {"document", "image", "video", "font", "script"};
        sink += net_mime_sniff(str_sub(in, 0, rnd(20)), in, rnd(2), ctx[rnd(5)]).n;
        url_form_parse(in, ignore, &sink);
        idna_to_unicode(in, &o);
        psl_registrable_domain(in);
        free(exact);
        buf_free(&s);
        buf_free(&o);
    }
    cookie_jar_free(jar);
    CHECK(sink > 0);
}

/**
 * Large hostile inputs have to stay linear. 60 kB is just below the cap on non-ASCII domains.
 * @return (void)
 */
static void large(void) {
    static const char* units[] = {"@",        ":",         "/..",  "a/", "%2e/", "\xC3\xA9",
                                  "a.",       "\xC3\xA9.", ";a=1", "&",  "=",    "\xE2\x80\x8C",
                                  "\xCC\x81", "xn--a.",    "?",    "\"", "[",    "0."};
    static const char* heads[] = {"http://", "http://h/", "foo:", "http://\xC3\xA9"};
    f64 worst                  = 0;
    for (size_t i = 0; i < ARRAY_LEN(units); i++)
        for (size_t h = 0; h < ARRAY_LEN(heads); h++)
            for (size_t size = 60000; size <= 1000000; size += 940000) {
                Buf b = {0};
                buf_puts(&b, str_c(heads[h]));
                while (b.n < size)
                    buf_puts(&b, str_c(units[i]));
                f64 t = cpu_ms();
                Url u;
                MimeType m;
                size_t n = 0;
                if (url_parse(buf_str(&b), NULL, &u)) {
                    psl_registrable_domain(u.host);
                    url_free(&u);
                }
                mime_parse(buf_str(&b), &m);
                mime_free(&m);
                url_form_parse(buf_str(&b), ignore, &n);
                t = cpu_ms() - t;
                if (t > worst)
                    worst = t;
                if (t > 1500)
                    fprintf(stderr, "slow: %s + %s: %.0f ms\n", heads[h], units[i], t);
                CHECK(t < 1500);
                buf_free(&b);
            }
    printf("  slowest input up to 1 MB: %.0f ms\n", worst);
}

/**
 * Test URL helpers; URL_FUZZ sets the number of random rounds.
 * @return (int)
 */
int main(void) {
    psl();
    origins();
    encoding();
    const char* n = getenv("URL_FUZZ");
    fuzz(n ? atoi(n) : 20000);
    large();
    TEST_DONE();
}
