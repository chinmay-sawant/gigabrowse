#include "../../src/shell/cut.h"
#include "../test.h"

#define WHAT "var:ytInitialPlayerResponse|var:other|ads|slots|entries[].params.isAd"

static u32 g_seed = 7;

/**
 * Return a pseudo-random number below n.
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    g_seed = g_seed * 1103515245u + 12345u;
    return (g_seed >> 9) % n;
}

/**
 * Pass a text through a cutter in pieces.
 * @param in (Str)
 * @param piece (size_t) bytes in each; 0: random ones
 * @param out (Buf*) replaced
 * @return (void)
 */
static void run(Str in, size_t piece, Buf* out) {
    Cut* c = cut_new(S(WHAT));
    out->n = 0;
    for (size_t at = 0; at < in.n;) {
        const size_t some = piece ? piece : 1 + rnd(9), n = MIN(some, in.n - at);
        char* copy = xmalloc(n);
        memcpy(copy, in.p + at, n);
        cut_put(c, str_n(copy, n), false, out);
        free(copy);
        at += n;
    }
    cut_put(c, S(""), true, out);
    cut_free(c);
}

/**
 * Check a text in pieces of all sizes.
 * @param in (Str)
 * @param want (Str)
 * @return (void)
 */
static void check(Str in, Str want) {
    Buf b = {0};
    for (size_t piece = 1; piece < in.n + 2 && piece < 200; piece++) {
        run(in, piece, &b);
        if (!str_eq(buf_str(&b), want)) {
            CHECK_STR(buf_str(&b), want);
            fprintf(stderr, "in pieces of %zu\n", piece);
            break;
        }
    }
    buf_free(&b);
}

static const struct {
    const char *in, *want;
} cases[] = {
    {"{\"ads\":[1,{\"a\":\"]}\\\"\"}],\"a\":1}", "{\"a\":1}"},
    {"{\"a\":1,\"ads\":{},\"b\":2}", "{\"a\":1,\"b\":2}"},
    {"{\"a\":1,\"ads\":null}", "{\"a\":1}"},
    {"{\"ads\":1}", "{}"},
    {"{\"ads\":1,\"slots\":[2],\"b\":3,\"ads\":4}", "{\"b\":3}"},
    {" [ {\"p\":{\"x\":[1, 2], \"ads\" : [ ] , \"v\":\"\\u00e9\\\\\"} }, 3 ] ",
     " [ {\"p\":{\"x\":[1, 2], \"v\":\"\\u00e9\\\\\"} }, 3 ] "},
    {"\xef\xbb\xbf)]}'\n{\"ads\":1,\"b\":1e-5}", "\xef\xbb\xbf)]}'\n{\"b\":1e-5}"},
    {"{\"a\":\"ads\",\"adsx\":1,\"x\":[\"ads\",\"slots\"]}", NULL},
    {"{\"a\":\"\\\"ads\\\":1,\"}", NULL},
    {"\"ads\"", NULL},
    {"", NULL},
    {"null", NULL},
    {"{\"entries\":[{\"c\":{\"params\":{\"isAd\":true}}},{\"c\":1},{\"params\":{\"isAd\":true}},"
     "{\"params\":{\"isAd\":false}}],\"z\":1}",
     "{\"entries\":[{\"c\":1},{\"params\":{\"isAd\":false}}],\"z\":1}"},
    {"{\"entries\":[{\"ads\":1,\"params\":{\"isAd\": true}}]}", "{\"entries\":[]}"},
    {"{\"entries\":[{\"ads\":1,\"b\":2},{\"entries\":[{\"params\":{\"isAd\":true}}]}, 5]}",
     "{\"entries\":[{\"b\":2}, 5]}"},
    {"{\"entries\":[{\"isAd\":true},{\"params\":{\"x\":{\"isAd\":true}}},{\"params\":[true]}]}",
     NULL},
    {"{\"entries\":[],\"params\":{\"isAd\":true}}", NULL},
    {"{\"ads\":[1,2", NULL},
    {"{\"ads\":\"abc", NULL},
    {"{\"ads\":'x',\"b\":1}", NULL},
    {"{\"a\":1,\"ads\"", NULL},
    {"{\"a\":1,\"ads\",\"b\":1}", NULL},
    {"{\"a\":[1},\"ads\":1}", NULL},
    {"{\"a\" \"b\":1,\"ads\":1}", NULL},
    {"{\"a\":\"x\ny\",\"ads\":1}", NULL},
    {"[1,,\"ads\":1]", NULL},
    {"{,\"ads\":1}", NULL},
    {"<html>{\"ads\":1}</html>", NULL},
    {"PNG{'\"ads\":1}", NULL},
    {"\n\x12\x08{\"ads\":1}", NULL},
    {"<script>var ytInitialPlayerResponse = {\"ads\":[1],\"v\":{\"slots\":1}};var x = "
     "{\"ads\":1};</script>",
     "<script>var ytInitialPlayerResponse = {\"v\":{}};var x = {\"ads\":1};</script>"},
    {" <p>it's \"</p>window[\"other\"]={\"ads\":1};ytInitialPlayerResponse={\"ads\":1};",
     " <p>it's \"</p>window[\"other\"]={};ytInitialPlayerResponse={};"},
    {"<if (ytInitialPlayerResponse) {\"ads\":1} ytInitialPlayerResponse == {\"ads\":1}", NULL},
    {"<ytInitialPlayerResponse = null;ytInitialPlayerResponse {\"ads\":1};ytInitialPlayerRes",
     NULL},
    {"<other = {a: 'x', \"ads\":1}; other = {\"ads\":1,\"b\":[]}",
     "<other = {a: 'x', \"ads\":1}; other = {\"b\":[]}"},
    {"<other = {\"ads\":[</script><p>film</p>", NULL},
};

/**
 * Rules that make sense, and those that do not.
 * @return (void)
 */
static void test_rules(void) {
    static const char* const good[] = {"a", "a|b", "var:x|a", "a[].b.c", "a|b[].c.d|e"};
    static const char* const bad[]  = {
        "", "|", "a|", "var:", "a[].b", "a[].b.", "[].b.c", "a[].b.c|d[].e.f", "a[]..b|", "a||b"};
    for (size_t i = 0; i < ARRAY_LEN(good); i++) {
        Cut* c = cut_new(str_c(good[i]));
        CHECK(c != NULL);
        cut_free(c);
    }
    for (size_t i = 0; i < ARRAY_LEN(bad); i++)
        CHECK(!cut_new(str_c(bad[i])));
}

typedef struct Both {
    Buf in, want;
} Both;

/**
 * Append a text.
 * @param b (Both*)
 * @param stays (bool) also to what should come out
 * @param s (Str)
 * @return (void)
 */
static void put(Both* b, bool stays, Str s) {
    buf_puts(&b->in, s);
    if (stays)
        buf_puts(&b->want, s);
}

/**
 * Append a string with quotes, brackets, escapes and characters of several bytes.
 * @param b (Both*)
 * @param stays (bool)
 * @return (void)
 */
static void put_string(Both* b, bool stays) {
    static const Str bits[] = {S("ads"),
                               S("\\\""),
                               S("\\\\"),
                               S("{"),
                               S("]"),
                               S(","),
                               S("\\u0022"),
                               S("é"),
                               S("😀"),
                               S(":"),
                               S("</b>"),
                               S("'"),
                               S("ytInitialPlayerResponse = {")};
    put(b, stays, S("\""));
    for (u32 n = rnd(5); n--;)
        put(b, stays, bits[rnd(ARRAY_LEN(bits))]);
    put(b, stays, S("\""));
}

/**
 * Append a value with ads in it.
 * @param b (Both*)
 * @param stays (bool) the value itself does
 * @param deep (int) levels that may follow
 * @return (void)
 */
static void put_value(Both* b, bool stays, int deep) {
    static const Str plain[] = {S("1"), S("true"), S("null"), S("-1.5e+7"), S("[]"), S("{ }")};
    static const Str names[] = {S("a"), S("list"), S("Ads"), S("adsx"), S("params"), S("isAd")};
    static const Str gone[]  = {S("\"ads\""), S("\"slots\"")};
    static const Str gaps[]  = {S(""), S(""), S(" "), S("\n\t")};
    const u32 kind           = deep ? rnd(5) : rnd(2);
    if (kind < 2) {
        if (kind)
            put_string(b, stays);
        else
            put(b, stays, plain[rnd(ARRAY_LEN(plain))]);
        return;
    }
    const bool array = kind == 2;
    bool filled      = false;
    put(b, stays, array ? S("[") : S("{"));
    for (u32 n = rnd(6), i = 0; i < n; i++) {
        const bool kept = array || rnd(4);
        if (i)
            put(b, stays && kept && filled, S(","));
        put(b, stays && kept, gaps[rnd(4)]);
        if (!array) {
            if (kept) {
                put(b, stays, S("\""));
                put(b, stays, names[rnd(ARRAY_LEN(names))]);
                put(b, stays, S("\""));
            } else
                put(b, false, gone[rnd(2)]);
            put(b, stays && kept, gaps[rnd(4)]);
            put(b, stays && kept, S(":"));
        }
        put_value(b, stays && kept, deep - 1);
        filled |= kept;
    }
    put(b, stays, array ? S("]") : S("}"));
}

/**
 * Made-up answers: what comes out is what was meant; then the same with damage, which must not
 * hurt.
 * @return (void)
 */
static void test_made(void) {
    const char* env          = getenv("FUZZ");
    const int rounds         = env ? atoi(env) : 20000;
    static const char bits[] = "\"\\{}[],:<' t\n\0x";
    Buf out = {0}, again = {0};
    Both b = {0};
    for (int r = 0; r < rounds; r++) {
        b.in.n = b.want.n = 0;
        if (r % 2)
            put(&b, true, S("<p>it's</p><script>var ytInitialPlayerResponse = {\"x\":"));
        put_value(&b, true, 5);
        if (r % 2)
            put(&b, true, S("};</script><p>\"the end\"</p>"));
        run(buf_str(&b.in), 0, &out);
        if (!str_eq(buf_str(&out), buf_str(&b.want))) {
            fprintf(stderr, "round %d, %zu in, %zu out, %zu wanted: " STR_FMT "\n", r, b.in.n,
                    out.n, b.want.n, STR_ARG(buf_str(&b.in)));
            CHECK_STR(buf_str(&out), buf_str(&b.want));
            break;
        }
        for (u32 k = rnd(4) + 1; k-- && b.in.n;)
            b.in.p[rnd((u32)b.in.n)] = bits[rnd(sizeof bits - 1)];
        run(buf_str(&b.in), 0, &out);
        run(buf_str(&b.in), b.in.n + 1, &again);
        CHECK(str_eq(buf_str(&out), buf_str(&again)) && out.n <= b.in.n);
    }
    buf_free(&out);
    buf_free(&again);
    buf_free(&b.in);
    buf_free(&b.want);
}

/**
 * Append a text n times.
 * @param b (Buf*)
 * @param s (Str)
 * @param n (int)
 * @return (void)
 */
static void repeat(Buf* b, Str s, int n) {
    while (n-- > 0)
        buf_puts(b, s);
}

/**
 * Very deep, very long.
 * @return (void)
 */
static void test_huge(void) {
    static const struct {
        Str head, each, tail;
        int n;
        bool same;
    } all[] = {
        {S("{\"ads\":1,\"a\":"), S("["), S(""), 100000, false},
        {S("{\"a\":"), S("["), S("{\"ads\":1}"), 100000, true},
        {S("{\"ads\":"), S("["), S(""), 100000, true},
        {S("{\""), S("a"), S("\":1}"), 5000000, true},
        {S("{\"entries\":["), S("{\"b\":[1,2,3]},"), S("0]}"), 400000, true},
        {S("{\"entries\":[{\"a\":\""), S("abcdefgh"), S("\",\"params\":{\"isAd\":true}}]}"), 900000,
         true},
        {S("<"), S("ytInitialPlayerResponse={};"), S(""), 200000, true},
        {S("<"), S("ytInitialPlayerResponse"), S(""), 200000, true},
        {S("{\"ads\":["), S("{\"a\":\"b\"},"), S("0],\"b\":1}"), 200000, false},
    };

    Buf in = {0}, out = {0};
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        in.n = 0;
        buf_puts(&in, all[i].head);
        repeat(&in, all[i].each, all[i].n);
        buf_puts(&in, all[i].tail);
        const f64 from = cpu_ms();
        run(buf_str(&in), 16384, &out);
        const f64 took = cpu_ms() - from;
        CHECK(str_eq(buf_str(&in), buf_str(&out)) == all[i].same);
        CHECK(took < 4000);
        if (took > 100)
            printf("huge %zu: %.0f ms for %zu KB\n", i, took, in.n >> 10);
    }
    CHECK_STR(buf_str(&out), S("{\"b\":1}"));
    buf_free(&in);
    buf_free(&out);
}

/**
 * Say what an answer of the size that players get costs.
 * @return (void)
 */
static void cost(void) {
    Both b  = {0};
    Buf out = {0};
    put(&b, true, S("{\"streamingData\":{\"formats\":["));
    for (int i = 0; b.in.n < 1 << 20; i++) {
        char text[700];
        snprintf(text, sizeof text,
                 "%s{\"itag\":%d,\"url\":\"https://r%d.example/videoplayback?expire=1766&ei=%0200d&"
                 "sig=%0200d\",\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d401f\\\"\",\"bitrate\":"
                 "1234567,\"width\":1280,\"height\":720,\"initRange\":{\"start\":\"0\",\"end\":"
                 "\"739\"}}",
                 i ? "," : "", i, i, i, i);
        put(&b, true, str_c(text));
    }
    put(&b, true, S("]}"));
    put(&b, false, S(",\"ads\":[{\"adPlacementRenderer\":{\"kind\":\"START\"}}]"));
    put(&b, true, S(",\"videoDetails\":{\"title\":\"Cats\"}}"));
    const f64 from = cpu_ms();
    for (int i = 0; i < 50; i++)
        run(buf_str(&b.in), 16384, &out);
    printf("an answer of 1 MB costs %.2f ms\n", (cpu_ms() - from) / 50);
    CHECK(str_eq(buf_str(&out), buf_str(&b.want)));
    buf_free(&b.in);
    buf_free(&b.want);
    buf_free(&out);
}

/**
 * Run all checks.
 * @return (int)
 */
int main(void) {
    test_rules();
    for (size_t i = 0; i < ARRAY_LEN(cases); i++)
        check(str_c(cases[i].in), str_c(cases[i].want ? cases[i].want : cases[i].in));
    test_made();
    test_huge();
    cost();
    TEST_DONE();
}
