#include "../../src/net/internal.h"
#include "../scratch.h"
#include "../test.h"
#include <math.h>

#define DAY 86400e3

static CookieJar* jar;
static f64 now;

/**
 * Return the cookies that a page gets.
 * @param url (const char*)
 * @return (Str) until the next call
 */
static Str get(const char* url) {
    static char out[70000];
    Url u;
    Buf b = {0};
    CHECK(url_parse(str_c(url), NULL, &u));
    CookieCtx c = {.url = &u, .http_api = true, .safe_method = true};
    cookie_jar_get(jar, &c, &b);
    const size_t n = MIN(b.n, sizeof out);
    if (n)
        memcpy(out, b.p, n);
    buf_free(&b);
    url_free(&u);
    return str_n(out, n);
}

/**
 * Have a page set a cookie, as its server.
 * @param url (const char*)
 * @param line (const char*)
 * @return (void)
 */
static void set(const char* url, const char* line) {
    Url u;
    CHECK(url_parse(str_c(url), NULL, &u));
    CookieCtx c = {.url = &u, .http_api = true, .safe_method = true};
    CHECK(cookie_jar_set(jar, &c, str_c(line)));
    url_free(&u);
}

/**
 * Describe a cookie that is fine.
 * @param domain (const char*) with a dot for all hosts below it
 * @param name (const char*)
 * @param value (const char*)
 * @return (CookieBring)
 */
static CookieBring good(const char* domain, const char* name, const char* value) {
    const bool wide = *domain == '.';
    return (CookieBring){.c       = {.name       = str_c(name),
                                     .value      = str_c(value),
                                     .domain     = str_c(domain + wide),
                                     .path       = S("/"),
                                     .expires    = now + 100 * DAY,
                                     .persistent = true,
                                     .host_only  = !wide,
                                     .secure     = true,
                                     .http_only  = true},
                         .created = now - 9 * DAY,
                         .set     = now + DAY,
                         .used    = now - DAY};
}

/**
 * Check what is refused, and that the store does not change by it.
 * @return (void)
 */
static void refused(void) {
    jar               = cookie_jar_new(NULL);
    CookieBring v[]   = {good(".com", "a", "1"),          good("", "a", "1"),
                         good("A.test", "a", "1"),        good("a.test/x", "a", "1"),
                         good(".1.2.3.4", "a", "1"),      good("a.test", "", ""),
                         good("a.test", "a", "1;x"),      good("a.test", "a;b", "1"),
                         good("a.test", "a=b", "1"),      good("a.test", "a", "1\n2"),
                         good("a.test", " a", "1"),       good(".a.test", "__Host-a", "1"),
                         good("a.test", "__Host-a", "1"), good("a.test", "__Secure-a", "1"),
                         good("a.test", "a", "1"),        good("a.test", "a", "1"),
                         good("a.test", "a", "1"),        good("a.test", "a", "1"),
                         good("a.test", "a", "1"),        good("a.test", "a", "1"),
                         good("a@b.test", "a", "1"),      good("a.test:81", "a", "1")};
    v[12].c.path      = S("/x");
    v[13].c.secure    = false;
    v[14].c.path      = S("x");
    v[15].c.expires   = now - 1;
    v[16].c.partition = S("https://www.top.test");
    v[17].c.partition = S("null 1");
    v[18].c.same_site = 1;
    v[18].c.secure    = false;
    v[19].c.path      = S("/a;b");
    cookie_jar_bring(jar, v, ARRAY_LEN(v));
    for (size_t i = 0; i < ARRAY_LEN(v); i++)
        if (v[i].fate != BRING_BAD) {
            printf("case %d\n", (int)i);
            CHECK(!"refused");
        }
    CHECK(!cookie_jar_count(jar) && !cookie_jar_unbring(jar));
    cookie_jar_free(jar);
}

/**
 * Check what comes over with which properties, also after a restart.
 * @param dir (const char*)
 * @return (void)
 */
static void taken(const char* dir) {
    jar             = cookie_jar_new(dir);
    CookieBring v[] = {good(".a.test", "sid", "s1"),    good("www.a.test", "__Host-h", "h1"),
                       good("a.test", "plain", "p"),    good("frame.test", "chip", "c"),
                       good("a.test", "session", "x"),  good("127.0.0.1", "ip", "1"),
                       good("localhost", "local", "1"), good("a.test", "far", "f")};
    v[2].c.secure = v[2].c.http_only = false;
    v[3].c.partition                 = S("https://a.test");
    v[4].c.persistent                = false;
    v[7].c.expires                   = now + 4000 * DAY;
    cookie_jar_bring(jar, v, ARRAY_LEN(v));
    for (size_t i = 0; i < ARRAY_LEN(v); i++)
        CHECK(v[i].fate == BRING_TAKEN);
    CHECK_STR(get("https://www.a.test/"), S("sid=s1; __Host-h=h1"));
    CHECK_STR(get("http://a.test/"), S("plain=p"));
    CHECK_STR(get("https://a.test/"), S("sid=s1; plain=p; session=x; far=f"));
    CHECK_STR(get("https://frame.test/"), S(""));
    CHECK_STR(get("http://127.0.0.1/"), S("ip=1"));
    CHECK(cookie_jar_kept(jar, S("a.test")));
    cookie_jar_free(jar);
    jar = cookie_jar_new(dir);
    CHECK_STR(get("https://a.test/"), S("sid=s1; plain=p; far=f"));
    CHECK(cookie_jar_count(jar) == 7 && !cookie_jar_unbring(jar));
    cookie_jar_clear(jar);
    cookie_jar_free(jar);
}

/**
 * Check that what is newer here stays, with all of its site, and what taking back does.
 * @param dir (const char*)
 * @return (void)
 */
static void beside_ours(const char* dir) {
    jar = cookie_jar_new(dir);
    set("https://www.a.test/", "sid=ours; Max-Age=9000");
    set("https://b.test/", "sid=old; Max-Age=9000; Secure");
    set("https://b.test/", "mine=1; Max-Age=9000");
    CookieBring v[] = {good(".a.test", "sid", "theirs"), good("a.test", "more", "1"),
                       good("b.test", "sid", "new"), good("b.test", "sid", "twice"),
                       good("c.test", "sid", "c")};
    v[0].set        = now - DAY;
    cookie_jar_bring(jar, v, ARRAY_LEN(v));
    CHECK(v[0].fate == BRING_NEWER && v[1].fate == BRING_NEWER && v[2].fate == BRING_TAKEN);
    CHECK_STR(get("https://www.a.test/"), S("sid=ours"));
    CHECK_STR(get("https://a.test/"), S(""));
    CHECK_STR(get("https://b.test/"), S("sid=new; mine=1"));
    set("https://b.test/", "sid=renewed; Max-Age=9000; Secure");
    set("https://c.test/", "sid=; Max-Age=0; Secure");
    set("https://c.test/", "sid=fresh; Max-Age=9000; Secure");
    CHECK(cookie_jar_unbring(jar));
    CHECK_STR(get("https://b.test/"), S("sid=old; mine=1"));
    CHECK_STR(get("https://c.test/"), S("sid=fresh"));
    CHECK_STR(get("https://www.a.test/"), S("sid=ours"));
    CHECK(!cookie_jar_unbring(jar) && !cookie_jar_kept(jar, S("c.test")));
    u64 bytes       = 0;
    CookieBring w[] = {good("b.test", "sid", "new"), good("d.test", "sid", "d")};
    cookie_jar_bring(jar, w, ARRAY_LEN(w));
    CHECK(cookie_jar_site(jar, S("b.test"), true, &bytes) == 2);
    CHECK(cookie_jar_unbring(jar));
    CHECK_STR(get("https://b.test/"), S(""));
    CHECK_STR(get("https://d.test/"), S(""));
    cookie_jar_bring(jar, w, ARRAY_LEN(w));
    cookie_jar_clear(jar);
    CHECK(!cookie_jar_unbring(jar) && !cookie_jar_count(jar));
    cookie_jar_free(jar);
}

/**
 * Check that a full store takes no more, and loses nothing.
 * @return (void)
 */
static void room(void) {
    static char names[4000][24];
    static CookieBring v[4000];
    jar = cookie_jar_new(NULL);
    set("https://ours.test/", "ours=1");
    size_t n = 0;
    for (int i = 0; i < 4000; i++) {
        snprintf(names[i], sizeof names[i], "s%d.test", i < 200 ? 0 : i);
        v[i] = good(names[i], "a", "1");
        v[i].c.path =
            i < 200
                ? str_n("/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                        (size_t)i + 1)
                : S("/");
    }
    const f64 t = cpu_ms();
    cookie_jar_bring(jar, v, 4000);
    CHECK(cpu_ms() - t < 3000);
    for (int i = 0; i < 4000; i++)
        n += v[i].fate == BRING_TAKEN;
    CHECK(v[149].fate == BRING_TAKEN && v[150].fate == BRING_FULL && v[3999].fate == BRING_FULL);
    CHECK(n == 2999 && cookie_jar_count(jar) == 3000);
    CHECK_STR(get("https://ours.test/"), S("ours=1"));
    CHECK(cookie_jar_unbring(jar) && cookie_jar_count(jar) == 1);
    cookie_jar_free(jar);
}

/**
 * Bring cookies made of random bytes: what is taken has to read the same from the file.
 * @param dir (const char*)
 * @return (void)
 */
static void random_ones(const char* dir) {
    static const char some[] = "a.b-_%\t;= /\n\x7f:@__Host-\xC3\xA9\0A1https://co.uk.test";
    srand(5);
    for (int round = 0; round < 300; round++) {
        char bytes[20][5][24];
        CookieBring v[20];
        jar = cookie_jar_new(dir);
        for (int i = 0; i < 20; i++) {
            Str s[5];
            for (int k = 0; k < 5; k++) {
                const size_t n = (size_t)rand() % 12, at = (size_t)rand() % (sizeof some - 12);
                for (size_t x = 0; x < n; x++)
                    bytes[i][k][x] = rand() % 4 ? some[at + x] : some[(size_t)rand() % sizeof some];
                s[k] = str_n(bytes[i][k], n);
            }
            v[i]             = good(rand() % 2 ? ".ok.test" : "ok.test", "n", "v");
            v[i].c.name      = s[0];
            v[i].c.value     = s[1];
            v[i].c.domain    = rand() % 2 ? s[2] : v[i].c.domain;
            v[i].c.path      = rand() % 2 ? s[3] : v[i].c.path;
            v[i].c.partition = rand() % 3 ? S("") : s[4];
            v[i].c.same_site = (u8)(rand() % 5);
        }
        cookie_jar_bring(jar, v, 20);
        const size_t n = cookie_jar_count(jar);
        cookie_jar_free(jar);
        jar = cookie_jar_new(dir);
        CHECK(cookie_jar_count(jar) == n);
        cookie_jar_clear(jar);
        cookie_jar_free(jar);
    }
}

/**
 * Run all.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    now = wall_ms();
    CHECK(scratch_new(dir, "bring"));
    refused();
    taken(dir);
    beside_ours(dir);
    room();
    random_ones(dir);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
