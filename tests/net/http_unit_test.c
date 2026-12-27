#include "../../src/net/http.h"
#include "../test.h"
#include <stdlib.h>
#include <unistd.h>

/**
 * Decode hexadecimal digits, spaces allowed, into b and return its text.
 * @param h (const char*)
 * @param b (Buf*)
 * @return (Str)
 */
static Str unhex(const char* h, Buf* b) {
    b->n = 0;
    for (; *h; h++)
        if (*h != ' ') {
            buf_putc(b, (char)(ch_hex(h[0]) << 4 | ch_hex(h[1])));
            h++;
        }
    return buf_str(b);
}

static u32 seed = 12345;

/**
 * Return the next pseudo-random number (xorshift).
 * @return (u32)
 */
static u32 rnd(void) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

/**
 * Parse a response head given whole; returns its length, 0 or -1.
 * @param s (const char*)
 * @param h (H1Head*)
 * @return (ptrdiff_t)
 */
static ptrdiff_t head(const char* s, H1Head* h) {
    size_t scan = 0;
    return h1_parse_head(str_c(s), &scan, h);
}

/**
 * Check status lines, header folding, line ends and arrival byte by byte.
 * @return (void)
 */
static void test_h1_head(void) {
    H1Head h;
    CHECK(head("HTTP/1.1 200 OK\r\nA: b\r\n c\r\nD:e \r\nbad line\r\n\r\nBODY", &h) > 0);
    CHECK(h.status == 200 && h.minor == 1 && h.h.n == 2);
    CHECK_STR(h.reason, S("OK"));
    CHECK_STR(headers_get(&h.h, S("a")), S("b c"));
    CHECK_STR(headers_get(&h.h, S("d")), S("e"));
    h1_head_free(&h);
    CHECK(head("\r\n\nHTTP/1.0 404\n\n", &h) > 0 && h.status == 404 && !h.reason.n);
    h1_head_free(&h);
    const char* msg = "HTTP/1.1 206 Partial\r\nX: 1\r\nY: 2\r\n\r\n";
    size_t n = strlen(msg), scan = 0;
    for (size_t i = 0; i < n; i++)
        CHECK(h1_parse_head(str_n(msg, i), &scan, &h) == 0);
    CHECK(h1_parse_head(str_n(msg, n), &scan, &h) == (ptrdiff_t)n && h.h.n == 2);
    h1_head_free(&h);

    static const struct {
        const char* in;
        int st;
        const char* text;
    } sc[] = {{"", -1, ""},
              {"BLAH", -1, ""},
              {"0 OK", 0, "OK"},
              {"1 OK", 1, "OK"},
              {"99 NOT OK", 99, "NOT OK"},
              {"077 77", 77, "77"},
              {"099 HELLO", 99, "HELLO"},
              {"200", 200, ""},
              {"999 DOES IT MATTER", 999, "DOES IT MATTER"},
              {"1000 BOO", -1, ""},
              {"0200 BOO", -1, ""},
              {"65736 NOT 200 OR SOME SUCH", -1, ""},
              {"131072 HI", -1, ""},
              {"-200 TEST", -1, ""},
              {"0xA", -1, ""},
              {"C8", -1, ""}};

    for (size_t i = 0; i < ARRAY_LEN(sc); i++) {
        Buf b = {0};
        buf_printf(&b, "HTTP/1.1 %s\nheader-parsing: is sad\n\n", sc[i].in);
        buf_putc(&b, 0);
        ptrdiff_t r = head(b.p, &h);
        CHECK(sc[i].st < 0 ? r == -1 : r > 0 && h.status == sc[i].st);
        if (r > 0)
            CHECK_STR(h.reason, str_c(sc[i].text));
        h1_head_free(&h);
        buf_free(&b);
    }
    static const char* const cr[] = {"HTTP/1.1\r200 OK\n\nBODY",
                                     "HTTP/1.1 200\rOK\n\nBODY",
                                     "HTTP/1.1 200 OK\n\rHeader: Value\n\nBODY",
                                     "HTTP/1.1 200 OK\nHeader\r: Value\n\nBODY",
                                     "HTTP/1.1 200 OK\nHeader:\r Value\n\nBODY",
                                     "HTTP/1.1 200 OK\nHeader: Value\r\r\n\nBODY",
                                     "HTTP/1.1 200 OK\nHeader: Value\rHeader2: Value2\n\nBODY"};
    for (size_t i = 0; i < ARRAY_LEN(cr); i++)
        CHECK(head(cr[i], &h) == -1);
    size_t s0 = 0;
    Str nul   = S("HTTP/1.1 200 OK\nA: b\0c\n\n");
    CHECK(h1_parse_head(nul, &s0, &h) == -1);
    CHECK(head("<html>", &h) == -1);
    CHECK(head("HTT", &h) == 0);
    CHECK(head("ICY 200 OK\n\n", &h) == -1);
    Buf big = {0};
    buf_puts(&big, S("HTTP/1.1 200 OK\nA: "));
    while (big.n < 300 * 1024)
        buf_putc(&big, 'x');
    s0 = 0;
    CHECK(h1_parse_head(buf_str(&big), &s0, &h) == -1);
    buf_free(&big);
}

/**
 * wpt fetch/content-length/resources/content-lengths.json: 42 = until close (null) or 42, 30 = that
 * length, null = network error
 * @return (void)
 */
static void test_content_length(void) {
    Buf f     = {0};
    int cases = 0;
    if (!file_read("third_party/wpt/fetch/content-length/resources/content-lengths.json", &f)) {
        CHECK(!"wpt data");
        return;
    }
    Str s = buf_str(&f);
    ptrdiff_t at;
    while ((at = str_find(s, S("\"input\": \""))) >= 0) {
        s        = str_sub(s, (size_t)at + 10, s.n);
        Buf in   = {0};
        size_t i = 0;
        buf_puts(&in, S("HTTP/1.1 200 OK\r\n"));
        for (; s.p[i] != '"'; i++)
            if (s.p[i] == '\\') {
                i++;
                buf_putc(&in, s.p[i] == 'r'   ? '\r'
                              : s.p[i] == 'n' ? '\n'
                              : s.p[i] == 't' ? '\t'
                                              : s.p[i]);
            } else
                buf_putc(&in, s.p[i]);
        buf_puts(&in, S("\r\n\r\n"));
        at       = str_find(s, S("\"output\": "));
        s        = str_sub(s, (size_t)at + 10, s.n);
        i64 want = str_starts(s, S("null")) ? LEN_BAD : str_starts(s, S("30")) ? 30 : 42;
        H1Head h;
        size_t scan = 0;
        CHECK(h1_parse_head(buf_str(&in), &scan, &h) > 0);
        i64 got = h1_content_length(&h.h);
        CHECK(want == 42 ? got == 42 || got == LEN_NONE : got == want);
        h1_head_free(&h);
        buf_free(&in);
        cases++;
    }
    CHECK(cases > 30);
    buf_free(&f);
}

/**
 * Decode chunked data that arrives step bytes at a time; returns the last result.
 * @param in (Str)
 * @param out (Buf*)
 * @param step (size_t)
 * @return (int)
 */
static int unchunk(Str in, Buf* out, size_t step) {
    Chunked c  = {0};
    size_t off = 0, have = 0;
    Str d;
    int r = 0;
    while (have < in.n || !have) {
        have = MIN(in.n, have + step);
        while ((r = chunked_next(&c, str_n(in.p, have), &off, &d)) == 1)
            buf_puts(out, d);
        if (r)
            return r;
        if (have == in.n)
            break;
    }
    return r;
}

/**
 * Check the chunked coding at every split, and malformed chunk sizes.
 * @return (void)
 */
static void test_chunked(void) {
    Str ok = S("4\r\nWiki\r\n5;ext=\"a\"\r\npedia\r\nA \n in chunks\r\n0\r\nTrailer: x\r\n\r\n");
    for (size_t step = 1; step <= ok.n; step++) {
        Buf b = {0};
        CHECK(unchunk(ok, &b, step) == 2);
        CHECK_STR(buf_str(&b), S("Wikipedia in chunks"));
        buf_free(&b);
    }
    static const char* const bad[] = {"x\r\n",  "\r\n",   "4\r\nWikiX",     "10000000000000000\r\n",
                                      "4 junk", "-1\r\n", "0x4\r\nWiki\r\n"};
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        Buf b = {0};
        int r = unchunk(str_c(bad[i]), &b, 100);
        if (i == 4) {
            CHECK(r == 0);
        } else
            CHECK(r == -1);
        buf_free(&b);
    }
}

/**
 * Check the headers in an HPACK block given in hexadecimal.
 * @param d (HpDecoder*)
 * @param hex (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void check_block(HpDecoder* d, const char* hex, const char* want) {
    Buf b = {0}, got = {0};
    Headers h = {0};
    bool big;
    CHECK(hpack_decode(d, unhex(hex, &b), &h, &big) && !big);
    for (size_t i = 0; i < h.n; i++) {
        buf_puts(&got, h.p[i].name);
        buf_putc(&got, '=');
        buf_puts(&got, h.p[i].value);
        buf_putc(&got, '\n');
    }
    CHECK_STR(buf_str(&got), str_c(want));
    headers_free(&h);
    buf_free(&b);
    buf_free(&got);
}

/**
 * Check HPACK with the examples of RFC 7541 and malformed blocks.
 * @return (void)
 */
static void test_hpack(void) {
    HpDecoder d;
    hpack_decoder_init(&d, 4096);
    check_block(&d, "8286 8441 8cf1 e3c2 e5f2 3a6b a0ab 90f4 ff",
                ":method=GET\n:scheme=http\n:path=/\n:authority=www.example.com\n");
    CHECK(d.t.size == 57);
    check_block(
        &d, "8286 84be 5886 a8eb 1064 9cbf",
        ":method=GET\n:scheme=http\n:path=/\n:authority=www.example.com\ncache-control=no-cache\n");
    check_block(&d, "8287 85bf 4088 25a8 49e9 5ba9 7d7f 8925 a849 e95b b8e8 b4bf",
                ":method=GET\n:scheme=https\n:path=/"
                "index.html\n:authority=www.example.com\ncustom-key=custom-value\n");
    CHECK(d.t.size == 164);
    hp_table_free(&d.t);
    hpack_decoder_init(&d, 4096);
    hp_table_resize(&d.t, 256);
    check_block(&d,
                "4882 6402 5885 aec3 771a 4b61 96d0 7abe 9410 54d4 44a8 2005 9504 0b81 66e0 82a6 "
                "2d1b ff6e 919d 29ad 1718 63c7 8f0b 97c8 e9ae 82ae 43d3",
                ":status=302\ncache-control=private\ndate=Mon, 21 Oct 2013 20:13:21 "
                "GMT\nlocation=https://www.example.com\n");
    CHECK(d.t.size == 222);
    check_block(&d, "4883 640e ffc1 c0bf",
                ":status=307\ncache-control=private\ndate=Mon, 21 Oct 2013 20:13:21 "
                "GMT\nlocation=https://www.example.com\n");
    check_block(&d,
                "88c1 6196 d07a be94 1054 d444 a820 0595 040b 8166 e084 a62d 1bff c05a 839b d9ab "
                "77ad 94e7 821d d7f2 e6c7 b335 dfdf cd5b 3960 d5af 2708 7f36 72c1 ab27 0fb5 291f "
                "9587 3160 65c0 03ed 4ee5 b106 3d50 07",
                ":status=200\ncache-control=private\ndate=Mon, 21 Oct 2013 20:13:22 "
                "GMT\nlocation=https://"
                "www.example.com\ncontent-encoding=gzip\nset-cookie=foo="
                "ASDJKHQKBZXOQWEOPIUAXQWEOIU; max-age=3600; version=1\n");
    CHECK(d.t.size == 215);
    hp_table_free(&d.t);
    static const char* const bad[] = {
        "80",        "ff80808080808080", "be",   "3fe11f 3fe21f",
        "82 20",     "0085f1e3c2",       "4001", "418cf1e3c2e5f23a6ba0ab90f400",
        "0082ffff00"};
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        Buf b     = {0};
        Headers h = {0};
        bool big;
        hpack_decoder_init(&d, 4096);
        CHECK(!hpack_decode(&d, unhex(bad[i], &b), &h, &big));
        headers_free(&h);
        buf_free(&b);
        hp_table_free(&d.t);
    }
    HpEncoder e;
    hpack_encoder_init(&e);
    hpack_decoder_init(&d, 4096);
    for (int round = 0; round < 3000; round++) {
        Buf block = {0}, raw = {0}, huff = {0}, back = {0};
        Headers in = {0}, out = {0};
        bool big;
        for (u32 i = 0, n = rnd() % 60; i < n; i++)
            buf_putc(&raw, (char)rnd());
        huffman_encode(buf_str(&raw), &huff);
        CHECK(huff.n == huffman_length(buf_str(&raw)) && huffman_decode(buf_str(&huff), &back) &&
              str_eq(buf_str(&raw), buf_str(&back)));
        if (rnd() % 50 == 0) {
            hpack_encoder_limit(&e, rnd() % 5000);
            if (rnd() % 2)
                hpack_encoder_limit(&e, rnd() % 5000);
        }
        for (u32 i = 0, n = rnd() % 8; i < n; i++) {
            char name[16], value[16];
            snprintf(name, sizeof name, "h%u", rnd() % 40);
            snprintf(value, sizeof value, "v%u", rnd() % 9);
            headers_add(&in, rnd() % 4 ? str_c(name) : S("cookie"),
                        rnd() % 9 ? str_c(value) : buf_str(&raw));
            hpack_encode(&e, in.p[in.n - 1].name, in.p[in.n - 1].value, rnd() % 5 == 0, &block);
        }
        bool ok = hpack_decode(&d, buf_str(&block), &out, &big) && out.n == in.n;
        for (size_t i = 0; ok && i < in.n; i++)
            ok = str_eq(in.p[i].name, out.p[i].name) && str_eq(in.p[i].value, out.p[i].value);
        CHECK(ok);
        headers_free(&in);
        headers_free(&out);
        buf_free(&block);
        buf_free(&raw);
        buf_free(&huff);
        buf_free(&back);
        if (!ok)
            break;
    }
    hp_table_free(&e.t);
    hp_table_free(&d.t);
    Buf bomb  = {0};
    Headers h = {0};
    bool big  = false;
    hpack_decoder_init(&d, 65536);
    unhex("3fe1ff03 4001 61", &bomb);
    buf_puts(&bomb, S("\x7f\x81\x7e"));
    for (int i = 0; i < 16384; i++)
        buf_putc(&bomb, 'v');
    for (int i = 0; i < 20000; i++)
        buf_putc(&bomb, (char)0xbe);
    CHECK(hpack_decode(&d, buf_str(&bomb), &h, &big) && big && h.n <= MAX_HEADERS);
    headers_free(&h);
    buf_free(&bomb);
    hp_table_free(&d.t);
}

/**
 * Check HTTP dates in all three formats and by round trips.
 * @return (void)
 */
static void test_dates(void) {
    CHECK(http_date(S("Sun, 06 Nov 1994 08:49:37 GMT")) == 784111777000.0);
    CHECK(http_date(S("Sunday, 06-Nov-94 08:49:37 GMT")) == 784111777000.0);
    CHECK(http_date(S("Sun Nov  6 08:49:37 1994")) == 784111777000.0);
    CHECK(http_date(S("Thu, 29 Feb 2024 23:59:59 GMT")) == 1709251199000.0);
    CHECK(isnan(http_date(S("0"))) && isnan(http_date(S(""))) && isnan(http_date(S("-1"))) &&
          isnan(http_date(S("Sun, 06 Nov 1994"))));
    for (int i = 0; i < 2000; i++) {
        f64 t = (f64)(rnd() % 4000000000u) * 1000;
        Buf b = {0};
        http_date_put(t, &b);
        CHECK(http_date(buf_str(&b)) == t);
        buf_free(&b);
    }
    Buf b = {0};
    http_date_put(784111777000.0, &b);
    CHECK_STR(buf_str(&b), S("Sun, 06 Nov 1994 08:49:37 GMT"));
    buf_free(&b);
}

/**
 * Return the freshness of a response, elapsed seconds after it was received.
 * @param resp (const char*)
 * @param req (const char*)
 * @param status (int)
 * @param elapsed (f64)
 * @return (Freshness)
 */
static Freshness fresh(const char* resp, const char* req, int status, f64 elapsed) {
    H1Head a, b;
    Buf s       = {0};
    size_t scan = 0;
    f64 now     = 1700000000000.0;
    Buf date    = {0};
    http_date_put(now, &date);
    buf_printf(&s, "HTTP/1.1 %d X\nDate: " STR_FMT "\n%s\n\n", status, STR_ARG(buf_str(&date)),
               resp);
    CHECK(h1_parse_head(buf_str(&s), &scan, &a) > 0);
    s.n  = 0;
    scan = 0;
    buf_printf(&s, "HTTP/1.1 200 X\n%s\n\n", req);
    CHECK(h1_parse_head(buf_str(&s), &scan, &b) > 0);
    CacheEnt e  = {.status = status, .h = a.h, .t_req = now, .t_resp = now};
    Freshness f = cache_freshness(&e, &b.h, now + elapsed * 1000);
    h1_head_free(&a);
    h1_head_free(&b);
    buf_free(&s);
    buf_free(&date);
    return f;
}

/**
 * Check cache freshness from response and request headers.
 * @return (void)
 */
static void test_freshness(void) {
    CHECK(fresh("Cache-Control: max-age=3600", "", 200, 10) == FRESH);
    CHECK(fresh("Cache-Control: max-age=3600", "", 200, 3601) == STALE);
    CHECK(fresh("Cache-Control: max-age=0\nExpires: Fri, 01 Jan 2100 00:00:00 GMT", "", 200, 0) ==
          STALE);
    CHECK(fresh("Expires: Fri, 01 Jan 2100 00:00:00 GMT", "", 200, 10) == FRESH);
    CHECK(fresh("Expires: 0\nLast-Modified: Sun, 06 Nov 1994 08:49:37 GMT", "", 200, 0) == STALE);
    CHECK(fresh("Cache-Control: max-age=1, s-maxage=3600", "", 200, 3) == STALE);
    CHECK(fresh("Cache-Control: max-age=3600\nAge: 12000", "", 200, 0) == STALE);
    CHECK(fresh("Cache-Control: max-age=10000, no-cache", "", 200, 0) == STALE);
    CHECK(fresh("Last-Modified: Sun, 06 Nov 1994 08:49:37 GMT", "", 200, 100) == FRESH);
    CHECK(fresh("Last-Modified: Sun, 06 Nov 1994 08:49:37 GMT", "", 201, 100) == STALE);
    CHECK(fresh("Last-Modified: Sun, 06 Nov 1994 08:49:37 GMT\nCache-Control: public", "", 299,
                100) == FRESH);
    CHECK(fresh("Cache-Control: max-age=3600", "Cache-Control: max-age=0", 200, 3) == STALE);
    CHECK(fresh("Cache-Control: max-age=3600\nAge: 1800", "Cache-Control: max-age=600", 200, 0) ==
          STALE);
    CHECK(fresh("Cache-Control: max-age=1", "Cache-Control: max-stale=1000", 200, 3) == FRESH);
    CHECK(fresh("Cache-Control: max-age=1, must-revalidate", "Cache-Control: max-stale=1000", 200,
                3) == STALE);
    CHECK(fresh("Cache-Control: max-age=1500\nAge: 2000", "Cache-Control: max-stale=1000", 200,
                0) == FRESH);
    CHECK(fresh("Cache-Control: max-age=1500", "Cache-Control: min-fresh=2000", 200, 0) == STALE);
    CHECK(fresh("Cache-Control: max-age=1500\nAge: 1000", "Cache-Control: min-fresh=1000", 200,
                0) == STALE);
    CHECK(fresh("Cache-Control: max-age=3600", "Pragma: no-cache", 200, 0) == STALE);
    CHECK(fresh("Cache-Control: max-age=1, stale-while-revalidate=60", "", 200, 5) == STALE_OK);
    CHECK(fresh("Cache-Control: max-age=1, stale-while-revalidate=60", "", 200, 65) == STALE);
    CHECK(fresh("Cache-Control: max-age=\"100\"", "", 200, 5) == FRESH);
}

/**
 * Check parsing of Range headers.
 * @return (void)
 */
static void test_ranges(void) {
    size_t a = 0, b = 0;
    CHECK(range_parse(S("bytes=0-1"), 11, &a, &b) == 1 && a == 0 && b == 2);
    CHECK(range_parse(S("bytes=1-"), 11, &a, &b) == 1 && a == 1 && b == 11);
    CHECK(range_parse(S("bytes=-1"), 11, &a, &b) == 1 && a == 10 && b == 11);
    CHECK(range_parse(S("bytes=-50"), 11, &a, &b) == 1 && a == 0);
    CHECK(range_parse(S("bytes=5-99999999999999999999999"), 11, &a, &b) == 1 && b == 11);
    CHECK(range_parse(S("bytes=11-"), 11, &a, &b) == -1 &&
          range_parse(S("bytes=-0"), 11, &a, &b) == -1);
    CHECK(range_parse(S("bytes=1-2,4-5"), 11, &a, &b) == 0 &&
          range_parse(S("bytes=3-1"), 11, &a, &b) == 0 &&
          range_parse(S("items=0-1"), 11, &a, &b) == 0 &&
          range_parse(S("bytes=-"), 11, &a, &b) == 0);
}

/**
 * Check the referrer sent from src to a URL under a policy.
 * @param src (const char*)
 * @param policy (const char*)
 * @param to (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void ref(const char* src, const char* policy, const char* to, const char* want) {
    Url u;
    Buf b = {0};
    CHECK(url_parse(str_c(to), NULL, &u));
    referrer_compute(str_c(src), str_c(policy), &u, &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
    url_free(&u);
}

/**
 * Check referrer policies, safelisted CORS headers and potentially secure URLs.
 * @return (void)
 */
static void test_policy(void) {
    const char *src = "https://u:p@a.com/x/y?q#f", *full = "https://a.com/x/y?q";
    ref(src, "", "https://a.com/z", full);
    ref(src, "", "https://b.com/", "https://a.com/");
    ref(src, "", "http://b.com/", "");
    ref(src, "no-referrer", "https://a.com/", "");
    ref(src, "unsafe-url", "http://b.com/", full);
    ref(src, "origin", "http://b.com/", "https://a.com/");
    ref(src, "strict-origin", "http://b.com/", "");
    ref(src, "same-origin", "https://b.com/", "");
    ref(src, "same-origin", "https://a.com/", full);
    ref(src, "origin-when-cross-origin", "http://b.com/", "https://a.com/");
    ref(src, "no-referrer-when-downgrade", "http://b.com/", "");
    ref(src, "no-referrer-when-downgrade", "https://b.com/", full);
    ref("data:,x", "unsafe-url", "http://b.com/", "");
    ref("http://a.com/x", "", "http://a.com/", "http://a.com/x");

    CHECK(cors_header_safelisted(S("Accept"), S("text/html")));
    CHECK(!cors_header_safelisted(S("Accept"), S("\"")));
    CHECK(cors_header_safelisted(S("content-type"), S("text/plain;charset=x")));
    CHECK(!cors_header_safelisted(S("content-type"), S("application/json")));
    CHECK(cors_header_safelisted(S("Range"), S("bytes=0-5")));
    CHECK(!cors_header_safelisted(S("Range"), S("bytes=-5")));
    CHECK(!cors_header_safelisted(S("Range"), S("bytes=5-1")));
    CHECK(cors_header_safelisted(S("Accept-Language"), S("en-US,en;q=0.9")));
    CHECK(!cors_header_safelisted(S("Accept-Language"), S("a@b")));
    CHECK(!cors_header_safelisted(S("X-A"), S("1")));
    Headers h = {0}, un = {0};
    headers_add(&h, S("X-B"), S("1"));
    headers_add(&h, S("Accept"), S("*/*"));
    headers_add(&h, S("X-A"), S("1"));
    headers_add(&h, S("x-b"), S("2"));
    cors_unsafe_names(&h, &un);
    CHECK(un.n == 2);
    CHECK_STR(un.p[0].name, S("x-a"));
    CHECK_STR(un.p[1].name, S("x-b"));
    headers_free(&h);
    headers_free(&un);

    static const char *const secure[]          = {"https://a.com/",      "http://localhost:80/",
                                                  "http://127.0.0.1/",   "http://[::1]/",
                                                  "http://x.localhost/", "file:///x"},
                             *const insecure[] = {"http://a.com/", "http://128.0.0.1/",
                                                  "ws://a.com/", "http://127.a.com/"};
    Url u;
    for (size_t i = 0; i < ARRAY_LEN(secure); i++) {
        CHECK(url_parse(str_c(secure[i]), NULL, &u) && url_trustworthy(&u));
        url_free(&u);
    }
    for (size_t i = 0; i < ARRAY_LEN(insecure); i++) {
        CHECK(url_parse(str_c(insecure[i]), NULL, &u) && !url_trustworthy(&u));
        url_free(&u);
    }

    CHECK(orb_sniff_blocks(S("  <!DOCTYPE HTML><p>")));
    CHECK(orb_sniff_blocks(S("<!-- a -->\n<html>")));
    CHECK(!orb_sniff_blocks(S("<!-- a --> <html>")));
    CHECK(!orb_sniff_blocks(S("<!-- a\nvar x = 1;")));
    CHECK(orb_sniff_blocks(S("{ \"a\\\"b\" : 1}")));
    CHECK(!orb_sniff_blocks(S("{ a: 1 }")));
    CHECK(orb_sniff_blocks(S(")]}'\n[1]")));
    CHECK(!orb_sniff_blocks(S("\x89PNG\r\n")));
    CHECK(!orb_sniff_blocks(S("<abc")));
    CHECK(!orb_sniff_blocks(S("")));

    CHECK(sri_check(S("sha256-ungWv48Bz+pBQUDeXa4iI7ADYaOWF3qctBD/YfIAFa0="), S("abc")));
    CHECK(!sri_check(S("sha256-ungWv48Bz+pBQUDeXa4iI7ADYaOWF3qctBD/YfIAFa0="), S("abd")));
    CHECK(sri_check(S("sha256-ungWv48Bz-pBQUDeXa4iI7ADYaOWF3qctBD_YfIAFa0=?opt"), S("abc")));
    CHECK(sri_check(S("md5-xx foo"), S("abc")));
    CHECK(
        !sri_check(S("sha256-ungWv48Bz+pBQUDeXa4iI7ADYaOWF3qctBD/YfIAFa0= sha512-AAAA"), S("abc")));
}

/**
 * Parse damaged response heads and HPACK blocks.
 * @return (void)
 */
static void fuzz(void) {
    Str seeds[] = {S("HTTP/1.1 200 OK\r\nContent-Length: 5\r\nVary: a,b\r\n x\r\n\r\nhello"),
                   S("HTTP/1.0 302 F\nLocation: /\n\n")};
    Buf wire    = {0};
    HpEncoder e;
    hpack_encoder_init(&e);
    hpack_encode(&e, S(":status"), S("200"), false, &wire);
    hpack_encode(&e, S("content-type"), S("text/html"), false, &wire);
    hpack_encode(&e, S("x-long-name"), S("some value here"), false, &wire);
    hpack_encode(&e, S("x-long-name"), S("some value here"), false, &wire);
    hp_table_free(&e.t);
    for (int i = 0; i < 60000; i++) {
        Buf b = {0};
        buf_puts(&b, i % 3 == 2 ? buf_str(&wire) : seeds[i % 3]);
        for (u32 k = rnd() % 6 + 1; k--;) {
            if (rnd() % 8)
                b.p[rnd() % b.n] = (char)rnd();
            else
                b.n = rnd() % b.n + 1;
        }
        char* exact = xmalloc(b.n);
        memcpy(exact, b.p, b.n);
        Str in = str_n(exact, b.n);
        if (i % 3 == 2) {
            HpDecoder d;
            Headers h = {0};
            bool big;
            hpack_decoder_init(&d, 4096);
            hpack_decode(&d, in, &h, &big);
            hpack_decode(&d, in, &h, &big);
            headers_free(&h);
            hp_table_free(&d.t);
        } else {
            H1Head h;
            size_t scan = 0;
            if (h1_parse_head(in, &scan, &h) > 0) {
                h1_content_length(&h.h);
                cache_storable(h.status, &h.h, &h.h);
                h1_head_free(&h);
            }
            Buf o = {0};
            unchunk(in, &o, 7);
            buf_free(&o);
            http_date(in);
            orb_sniff_blocks(in);
            sri_check(in, S("x"));
        }
        free(exact);
        buf_free(&b);
    }
    buf_free(&wire);
    CHECK(true);
}

/**
 * A site that names host after host fills its own share of the HSTS table and nobody else's.
 * @return (void)
 */
static void test_hsts_share(void) {
    Hsts* h = hsts_new(NULL);
    char name[64];
    hsts_note(h, S("bank.example"), S("max-age=1000"));
    hsts_note(h, S("evil.example"), S("max-age=9000; includeSubDomains"));
    for (int i = 0; i < 25000; i++) {
        snprintf(name, sizeof name, "h%d.evil.example", i);
        hsts_note(h, str_c(name), S("max-age=5000"));
    }
    CHECK(hsts_check(h, S("bank.example")));
    CHECK(hsts_check(h, S("evil.example")) && hsts_check(h, S("h1.evil.example")));
    hsts_note(h, S("evil.example"), S("max-age=0"));
    CHECK(!hsts_check(h, S("h1.evil.example")));
    CHECK(hsts_check(h, S("h24999.evil.example")));
    for (int i = 0; i < 20100; i++) {
        snprintf(name, sizeof name, "site%d.example", i);
        hsts_note(h, str_c(name), S("max-age=8000"));
        if (i >= 20000)
            CHECK(hsts_check(h, str_c(name)));
    }
    hsts_free(h);
}

/**
 * The shares hold for a table that was read from the profile, and a full one is read at once.
 * @return (void)
 */
static void test_hsts_kept(void) {
    char dir[] = "/tmp/cbhstsXXXXXX", path[64], name[64];
    CHECK(mkdtemp(dir) != NULL);
    snprintf(path, sizeof path, "%s/hsts", dir);
    Buf b = {0};
    for (int i = 0; i < 19000; i++)
        buf_printf(&b, "9999999999 0 site%d.example\n", i);
    for (int i = 0; i < 100; i++)
        buf_printf(&b, "%d 0 h%d.evil.example\n", 1999999900 + i, i);
    CHECK(file_write(path, buf_str(&b)));
    buf_free(&b);
    const f64 t0 = now_ms();
    Hsts* h      = hsts_new(dir);
    CHECK(now_ms() - t0 < 2000);
    CHECK(!hsts_check(h, S("h35.evil.example")) && hsts_check(h, S("h36.evil.example")));
    hsts_forget(h, S("site7.example"));
    CHECK(!hsts_check(h, S("site7.example")) && hsts_check(h, S("site8.example")));
    hsts_note(h, S("new.evil.example"), S("max-age=9000"));
    for (int i = 36; i < 100; i++) {
        snprintf(name, sizeof name, "h%d.evil.example", i);
        CHECK(hsts_check(h, str_c(name)) == (i > 36));
    }
    hsts_forget(h, S("evil.example"));
    for (int i = 0; i < 64; i++) {
        snprintf(name, sizeof name, "n%d.evil.example", i);
        hsts_note(h, str_c(name), S("max-age=9000"));
    }
    CHECK(hsts_check(h, S("n0.evil.example")));
    hsts_free(h);
    unlink(path);
    rmdir(dir);
}

/**
 * Test the parts of the HTTP stack that need no connection.
 * @return (int)
 */
int main(void) {
    test_hsts_share();
    test_hsts_kept();
    test_h1_head();
    test_content_length();
    test_chunked();
    test_hpack();
    test_dates();
    test_freshness();
    test_ranges();
    test_policy();
    fuzz();
    TEST_DONE();
}
