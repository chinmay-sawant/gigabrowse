#include "../../src/shell/feed.h"
#include "../test.h"
#include "net.h"
#include <math.h>
#include <stdlib.h>

#define NOW 1.7e12
#define RSS(x)                                                                                     \
    "<?xml version=\"1.0\"?><rss version=\"2.0\"><channel><title>T</title>" x "</channel></rss>"
#define ITEM(x) "<item><title>" x "</title><link>https://a.example/" x "</link></item>"

static Feed g_feed;

/**
 * Read a feed from https://site.example/dir/feed.
 * @param s (Str)
 * @param type (const char*)
 * @return (FeedKind)
 */
static FeedKind read_as(Str s, const char* type) {
    feed_free(&g_feed);
    return feed_parse(s, false, str_c(type), S("https://site.example/dir/feed"), NOW, &g_feed);
}

/**
 * Read a feed.
 * @param z (const char*)
 * @return (FeedKind)
 */
static FeedKind feed(const char* z) { return read_as(str_c(z), ""); }

/**
 * Return the title of an entry, or a text that no test wants.
 * @param i (size_t)
 * @return (Str)
 */
static Str title(size_t i) {
    return i < g_feed.items.n ? str_c(g_feed.items.p[i].title) : S("(no such entry)");
}

/**
 * Return the address of an entry.
 * @param i (size_t)
 * @return (Str)
 */
static Str url(size_t i) {
    return i < g_feed.items.n ? str_c(g_feed.items.p[i].url) : S("(no such entry)");
}

/**
 * Check the kinds of feeds.
 * @return (void)
 */
static void kinds(void) {
    CHECK(feed(RSS("<link>https://a.example/</link><image><title>No</title></image>"
                   "<item><title>One</title><link>/1</link><guid isPermaLink=\"false\">x1</guid>"
                   "<pubDate>Wed, 02 Oct 2002 13:00:00 GMT</pubDate></item>"
                   "<item><title>Two</title><guid>https://a.example/2</guid>"
                   "<pubDate>Thu, 03 Oct 2002 15:00:00 +0200</pubDate></item>")) == FEED_OK);
    CHECK_STR(str_c(g_feed.title), S("T"));
    CHECK(g_feed.items.n == 2 && g_feed.items.p[0].when == 1033650000000.0);
    CHECK_STR(title(0), S("Two"));
    CHECK_STR(url(0), S("https://a.example/2"));
    CHECK_STR(url(1), S("https://a.example/1"));

    CHECK(feed("<feed xmlns=\"http://www.w3.org/2005/Atom\" xml:base=\"https://b.example/x/\">"
               "<title type=\"html\">A &amp;amp; B</title><link rel=\"self\" href=\"no\"/>"
               "<entry><title>a &lt;b&gt; c</title><link rel=\"edit\" href=\"e\"/>"
               "<link href=\"y\"/><id>urn:1</id><updated>2023-01-02T03:04:05.5Z</updated>"
               "<source><title>Other</title><id>urn:9</id></source></entry>"
               "<entry><title type=\"xhtml\"><div>Two <b>bold</b></div></title><id>urn:2</id>"
               "<link rel=\"alternate\" href=\"/z\"></link></entry></feed>") == FEED_OK);
    CHECK_STR(str_c(g_feed.title), S("A & B"));
    CHECK_STR(title(0), S("a <b> c"));
    CHECK_STR(url(0), S("https://b.example/x/y"));
    CHECK_STR(title(1), S("Two bold"));
    CHECK_STR(url(1), S("https://b.example/z"));

    CHECK(feed("<atom:feed xmlns:atom=\"http://www.w3.org/2005/Atom\"><atom:entry><atom:title>P"
               "</atom:title><atom:link href='https://c.example/'/></atom:entry></atom:feed>") ==
          FEED_OK);
    CHECK_STR(title(0), S("P"));

    CHECK(feed("<rdf:RDF><channel rdf:about=\"x\"><title>R</title></channel>"
               "<item rdf:about=\"https://d.example/1\"><title>One</title>"
               "<link>https://d.example/1</link><dc:date>2020-05-06</dc:date></item></rdf:RDF>") ==
          FEED_OK);
    CHECK(g_feed.items.n == 1 && g_feed.items.p[0].when == 1588723200000.0);

    CHECK(feed("{\"version\":\"https://jsonfeed.org/version/1.1\",\"title\":\"J\",\"items\":["
               "{\"id\":7,\"url\":\"/a\",\"title\":\"\",\"content_html\":\"<p>Hello <i>you</i>\"},"
               "{\"id\":\"8\",\"external_url\":\"https://e.example/\",\"title\":\"Eight\"}]}") ==
          FEED_OK);
    CHECK_STR(title(0), S("Hello you"));
    CHECK_STR(url(0), S("https://site.example/a"));
    CHECK_STR(url(1), S("https://e.example/"));

    CHECK(feed("<!doctype html><title>x</title><script>'<link rel=alternate type=x>'</script>"
               "<link rel=alternate type=application/rss+xml href=/rss title='The &amp; news'>"
               "<link rel=\"stylesheet\" type=\"application/atom+xml\" href=\"/no\">"
               "<link rel=alternate type=application/atom+xml href='javascript:1'>") == FEED_PAGE);
    CHECK(g_feed.links.n == 1);
    CHECK_STR(str_c(g_feed.links.p[0].url), S("https://site.example/rss"));
    CHECK_STR(str_c(g_feed.links.p[0].title), S("The & news"));

    static const char* const none[] = {"",
                                       " ",
                                       "<",
                                       "<a>",
                                       "x",
                                       "{}",
                                       "[]",
                                       "{\"items\":[]}",
                                       "{\"items\":[{\"html_url\":\"https://github.com/a\"}]}",
                                       "<svg/>",
                                       "<?xml",
                                       "<!--",
                                       "<rssx/>"};
    for (size_t i = 0; i < ARRAY_LEN(none); i++)
        CHECK(feed(none[i]) == FEED_NONE);
}

/**
 * Check what GitHub answers.
 * @return (void)
 */
static void github(void) {
    Str s = S("{\"total_count\":3,\"items\":[{\"html_url\":\"https://github.com/a/b/pull/5\","
              "\"number\":5,\"title\":\"Fix <vector>\",\"created_at\":\"2023-01-01T00:00:00Z\"},"
              "{\"html_url\":\"https://evil.example/\",\"number\":6,\"title\":\"No\"},"
              "{\"html_url\":\"https://github.com/a/b/pull/7\",\"number\":7,\"title\":\"New\","
              "\"created_at\":\"2023-02-01T00:00:00Z\"}]}");
    feed_free(&g_feed);
    CHECK(feed_parse(s, false, S(""), S("https://api.github.com/search/issues?q=x"), NOW,
                     &g_feed) == FEED_OK);
    CHECK(g_feed.items.n == 2);
    CHECK_STR(title(0), S("New #7"));
    CHECK_STR(title(1), S("Fix <vector> #5"));
}

/**
 * Check addresses that must not become tabs.
 * @return (void)
 */
static void addresses(void) {
    static const char* const bad[] = {"javascript:alert(1)",
                                      "data:text/html,x",
                                      "file:///etc/passwd",
                                      "about:settings",
                                      "http://localhost/",
                                      "http://127.1/",
                                      "http://192.168.1.1/",
                                      "http://[::1]/",
                                      "http://router/",
                                      "http://0x7f000001",
                                      "http://a.local/",
                                      "https://",
                                      "http://10.0.0.1./",
                                      "view-source:https://a.example/",
                                      "http://[::ffff:127.0.0.1]/"};
    Buf b                          = {0};
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        CHECK(!text_address(str_c(bad[i]), S("https://a.example/"), false, &b) && !b.n);
        b.n = 0;
    }
    CHECK(text_address(S(" http://me:pw@a.example/x "), S(""), false, &b));
    CHECK_STR(buf_str(&b), S("http://a.example/x"));
    b.n = 0;
    CHECK(text_address(S("//b.example"), S("https://a.example/"), false, &b));
    CHECK_STR(buf_str(&b), S("https://b.example/"));
    buf_free(&b);
    CHECK(feed(RSS("<item><title>x</title><link>javascript:alert(1)</link>"
                   "<guid>javascript:2</guid></item>" ITEM("ok"))) == FEED_OK);
    CHECK(g_feed.items.n == 1);
    feed_free(&g_feed);
    CHECK(feed_parse(S("<rss><item><link>/a</link></item></rss>"), false, S(""),
                     S("http://192.168.1.5/f"), NOW, &g_feed) == FEED_OK);
    CHECK_STR(url(0), S("http://192.168.1.5/a"));
    CHECK(host_is_inside(S("fritz.box")) == false && host_is_inside(S("172.16.0.1")) &&
          !host_is_inside(S("172.32.0.1")) && host_is_inside(S("[fe80::1]")) &&
          !host_is_inside(S("[2606:4700::1111]")) && host_is_inside(S("100.100.1.1")));
}

/**
 * Check titles with markup, controls and nothing in them, and entries without an id.
 * @return (void)
 */
static void titles(void) {
    CHECK(feed(RSS("<item><title><![CDATA[<img src=x onerror=alert(1)>A <b>bold</b> "
                   "&amp; <script>steal()</script>word]]></title><link>https://a.example/1</link>"
                   "</item><item><title>1 &lt; 2 &amp;amp; std::vector&lt;int&gt; &nbsp; x</title>"
                   "<link>https://a.example/2</link></item><item><title>\n a \xE2\x80\xAE\x01 b\t"
                   "</title><link>https://a.example/3</link></item><item><description>&lt;p>Only "
                   "text&lt;/p></description><link>https://a.example/4</link></item>"
                   "<item><title></title><link>https://a.example/5</link></item>")) == FEED_OK);
    CHECK_STR(title(0), S("A bold & word"));
    CHECK_STR(title(1), S("1 < 2 & std::vector<int> x"));
    CHECK_STR(title(2), S("a b"));
    CHECK_STR(title(3), S("Only text"));
    CHECK_STR(title(4), S("https://a.example/5"));
    CHECK(
        feed(RSS("<item><title>&#8203;&#8205;&#8207;</title><link>https://a.example/6</link></item>"
                 "<item><title>&#8206;a&#173;b\xE2\x80\x8D</title><link>https://a.example/7</link>"
                 "</item>")) == FEED_OK);
    CHECK_STR(title(0), S("https://a.example/6"));
    CHECK_STR(title(1), S("ab\xE2\x80\x8D"));
    CHECK(feed(RSS(ITEM("a") ITEM("a") ITEM("b"))) == FEED_OK && g_feed.items.n == 2);
    u64 a = g_feed.items.p[0].key;
    CHECK(a && feed(RSS(ITEM("b") ITEM("a"))) == FEED_OK && g_feed.items.p[1].key == a);
    Buf b = {0};
    buf_puts(&b, S("<rss><item><link>https://a.example/</link><title>"));
    for (int i = 0; i < 5000; i++)
        buf_puts(&b, S("\xC3\xA9"));
    CHECK(read_as(buf_str(&b), "") == FEED_OK && !g_feed.items.n);
    buf_puts(&b, S("</title></item>"));
    CHECK(read_as(buf_str(&b), "") == FEED_OK && title(0).n == 300);
    buf_free(&b);
}

/**
 * Check dates, those to come among them.
 * @return (void)
 */
static void dates(void) {
    static const struct {
        const char* s;
        f64 want;
    } d[] = {{"Sat, 07 Sep 2002 00:00:01 GMT", 1031356801e3},
             {"07 Sep 02 00:00:01 EST", 1031374801e3},
             {"2002-09-07T02:00:01+02:00", 1031356801e3},
             {"2002-09-07", 1031356800e3},
             {"2002-09-07T00:00:01.123456Z", 1031356801e3},
             {"yesterday", 0},
             {"", 0},
             {"99 Foo 2002", 0},
             {"2002-13-45", 0},
             {"0000-00-00T00:00:00Z", 0},
             {"Mon, 01 Jan 1970 00:00:00 +1400", 1}};

    for (size_t i = 0; i < ARRAY_LEN(d); i++)
        if (text_date(str_c(d[i].s)) != d[i].want) {
            fprintf(stderr, "  %s: %.0f\n", d[i].s, text_date(str_c(d[i].s)));
            CHECK(false);
        }
#define DATED(t, d)                                                                                \
    "<item><title>" t "</title><link>https://a.example/" t "</link><pubDate>" d "</pubDate></"     \
    "item>"
    CHECK(feed(RSS(DATED("old", "2020-01-01") DATED("later", "2099-01-01")
                       DATED("new", "2021-01-01") DATED("none", ""))) == FEED_OK);
    CHECK_STR(title(0), S("new"));
    CHECK_STR(title(1), S("none"));
    CHECK_STR(title(2), S("old"));
    CHECK_STR(title(3), S("later"));
}

/**
 * Check encodings that are right, wrong and missing.
 * @return (void)
 */
static void encodings(void) {
#define ONE(x) "<rss><item><title>" x "</title><link>https://a.example/</link></item></rss>"
    CHECK(feed("<?xml version='1.0' encoding='iso-8859-1'?>" ONE("caf\xE9")) == FEED_OK);
    CHECK_STR(title(0), S("caf\xC3\xA9"));
    CHECK(feed("<?xml version='1.0' encoding='utf-8'?>" ONE("caf\xE9")) == FEED_OK);
    CHECK_STR(title(0), S("caf\xC3\xA9"));
    CHECK(feed("<?xml version='1.0' encoding='nonsense'?>" ONE("caf\xC3\xA9")) == FEED_OK);
    CHECK_STR(title(0), S("caf\xC3\xA9"));
    CHECK(feed("\xEF\xBB\xBF" ONE("x")) == FEED_OK);
    CHECK(read_as(S(ONE("\x83\x65\x83\x58\x83\x67")), "text/xml; charset=shift_jis") == FEED_OK);
    CHECK_STR(title(0), S("\xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88"));
    Buf b = {0};
    buf_put(&b, "\xFF\xFE", 2);
    for (const char* p = ONE("w"); *p; p++) {
        buf_putc(&b, *p);
        buf_putc(&b, 0);
    }
    CHECK(read_as(buf_str(&b), "") == FEED_OK);
    CHECK_STR(title(0), S("w"));
    buf_free(&b);
}

/**
 * Append a text a number of times.
 * @param b (Buf*)
 * @param s (Str)
 * @param n (int)
 * @return (void)
 */
static void repeat(Buf* b, Str s, int n) {
    for (int i = 0; i < n; i++)
        buf_puts(b, s);
}

/**
 * Check feeds that are made to exhaust the reader: each in little time and memory.
 * @return (void)
 */
static void bombs(void) {
    CHECK(feed("<?xml version=\"1.0\"?><!DOCTYPE rss [<!ENTITY a \"lol\"><!ENTITY b \"&a;&a;&a;\">"
               "<!ENTITY c SYSTEM \"file:///etc/passwd\">]><rss><item><title>&b;&c;</title>"
               "<link>https://a.example/</link></item></rss>") == FEED_OK);
    CHECK_STR(title(0), S("&b;&c;"));
    static const char* const parts[] = {
        "<a>", "<item>",     "<title>", "<!--",          "<![CDATA[",   "&",       "<a b='",
        "<",   "<item><id>", "&#x",     "<!DOCTYPE [",   "a='",         "<link ",  "\xFF",
        "]]>", "</item>",    "<item/>", "<title>&lt;b ", "&amp;lt;!--", "a=\"b\" "};
    static const char* const heads[] = {
        "<rss>",           "<feed><entry><title>", "<rss><item><link a='",
        "<!doctype html>", "{\"version\":\"",      "<rss><title x "};
    f64 worst = 0;
    for (size_t h = 0; h < ARRAY_LEN(heads); h++)
        for (size_t i = 0; i < ARRAY_LEN(parts); i++) {
            Buf b  = {0};
            int n  = (int)strlen(parts[i]);
            f64 t0 = cpu_ms();
            buf_puts(&b, str_c(heads[h]));
            repeat(&b, str_c(parts[i]), (int)FEED_BYTES / n - 10);
            read_as(buf_str(&b), "");
            CHECK(g_feed.items.n <= FEED_ITEMS);
            if (cpu_ms() - t0 > worst) {
                worst = cpu_ms() - t0;
                fprintf(stderr, "  %.0f ms for 2 MB of %s after %s\n", worst, parts[i], heads[h]);
            }
            buf_free(&b);
        }
    CHECK(worst < 1500);
    static const char* const json[] = {"[", "{\"items\":", "[1,", "\"\\u0000"};
    for (size_t i = 0; i < ARRAY_LEN(json); i++) {
        Buf b = {0};
        buf_puts(&b, S("{\"items\":["));
        repeat(&b, str_c(json[i]), (int)(FEED_BYTES / strlen(json[i])));
        CHECK(read_as(buf_str(&b), "") == FEED_NONE);
        buf_free(&b);
    }
    Buf b = {0};
    buf_puts(&b, S("<rss>"));
    for (int i = 0; i < 9000; i++)
        buf_printf(&b, "<item><title>%d</title><link>https://a.example/%d</link></item>", i, i);
    f64 t0 = cpu_ms();
    CHECK(read_as(buf_str(&b), "") == FEED_OK && g_feed.items.n == FEED_ITEMS);
    CHECK_STR(title(999), S("999"));
    fprintf(stderr, "  9000 entries, %zu KB: %.1f ms\n", b.n / 1024, cpu_ms() - t0);
    buf_free(&b);
}

/**
 * Change a feed at random.
 * @param b (Buf*)
 * @return (void)
 */
static void mutate(Buf* b) {
    static const char* const bits[] = {"<",
                                       ">",
                                       "&",
                                       ";",
                                       "\"",
                                       "'",
                                       "<item>",
                                       "</item>",
                                       "<entry>",
                                       "<title>",
                                       "]]>",
                                       "<![CDATA[",
                                       "&#x110000;",
                                       "&#0;",
                                       "{",
                                       "}",
                                       "[",
                                       "\\u",
                                       "\xFF",
                                       "\xE2\x80",
                                       "/>",
                                       "<!--",
                                       "=",
                                       "xml:base",
                                       "<!DOCTYPE",
                                       ":",
                                       "http://",
                                       "-",
                                       "99999999999999999999"};
    for (int k = 1 + rand() % 8; k-- > 0 && b->n;) {
        size_t at = (size_t)rand() % b->n, n = (size_t)rand() % 40;
        Str bit = str_c(bits[(size_t)rand() % ARRAY_LEN(bits)]);
        switch (rand() % 4) {
        case 0:
            b->p[at] = (char)rand();
            break;
        case 1:
            n = MIN(n, b->n - at);
            memmove(b->p + at, b->p + at + n, b->n - at - n);
            b->n -= n;
            break;
        case 2:
            memcpy(b->p + at, bit.p, MIN(bit.n, b->n - at));
            break;
        default: {
            Buf c = {0};
            buf_puts(&c, str_n(b->p, at));
            repeat(&c, bit, rand() % 9 ? 1 : 200);
            buf_puts(&c, str_sub(buf_str(b), at, b->n));
            buf_free(b);
            *b = c;
        }
        }
    }
}

/**
 * Read mutated feeds for a while; all that comes out has to be fit to show and to open.
 * @param ms (f64) of processor time
 * @return (void)
 */
static void fuzz(f64 ms) {
    static const char* const seeds[] = {
        "<?xml version=\"1.0\" encoding=\"utf-8\"?><!DOCTYPE rss [<!ENTITY a \"b\">]>"
        "<rss xmlns:atom=\"a\"><channel><title>T</title><link>https://a.example/</link>"
        "<atom:link href=\"x\"/><item><title><![CDATA[<b>x</b>]]></title><link>/1</link>"
        "<guid isPermaLink=\"false\">1</guid><pubDate>Wed, 02 Oct 2002 13:00:00 +0100</pubDate>"
        "<description>&lt;p&gt;Text&lt;/p&gt;</description></item>" ITEM("two") "</channel></rss>",
        "<feed xmlns=\"http://www.w3.org/2005/Atom\" xml:base=\"/b/\"><title "
        "type='html'>&amp;eacute;"
        "</title><entry><title type=\"xhtml\"><div>a<br/>b</div></title><id>1</id><link "
        "rel='enclosure' "
        "href=\"y\"/><link href=\"z\"/><updated>2023-01-02T03:04:05+05:30</updated></entry></feed>",
        "{\"version\":\"https://jsonfeed.org/version/"
        "1.1\",\"title\":\"J\",\"items\":[{\"id\":\"1\","
        "\"url\":\"/a\",\"title\":\"\\ud83d\\ude00\",\"date_published\":\"2023-01-01\"}]}",
        "<!doctype html><link rel=alternate type=\"application/rss+xml\" href=\"/f\" title=\"x\">"};
    f64 end = cpu_ms() + ms;
    long n = 0, good = 0;
    for (; cpu_ms() < end; n++) {
        Buf b = {0};
        buf_puts(&b, str_c(seeds[(size_t)rand() % ARRAY_LEN(seeds)]));
        mutate(&b);
        char* exact = xmalloc(b.n + 1);
        memcpy(exact, b.p, b.n);
        exact = xrealloc(exact, MAX(b.n, 1));
        good += read_as(str_n(exact, b.n), rand() % 9 ? "" : "text/xml;charset=gb18030") == FEED_OK;
        for (size_t i = 0; i < g_feed.items.n; i++) {
            Str u = url(i), t = title(i);
            bool web = str_starts(u, S("http://")) || str_starts(u, S("https://"));
            bool fit = t.n && t.n <= 4096 && !memchr(t.p, '\n', t.n) && !memchr(t.p, '\t', t.n);
            if (!web || !fit || !g_feed.items.p[i].key || !(g_feed.items.p[i].when <= NOW))
                CHECK(false);
        }
        free(exact);
        buf_free(&b);
    }
    fprintf(stderr, "  %ld mutated feeds, %ld still feeds\n", n, good);
    CHECK(good > n / 20);
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    const char* long_run = getenv("FEED_FUZZ");
    srand(7);
    kinds();
    github();
    addresses();
    titles();
    dates();
    encodings();
    bombs();
    fuzz(long_run ? atof(long_run) * 1000 : 2000);
    feed_free(&g_feed);
    TEST_DONE();
}
