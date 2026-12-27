#include "../../src/shell/ext.h"
#include "../test.h"

/**
 * Compile rules that have to be right.
 * @param json (const char*)
 * @return (Rules*)
 */
static Rules* rules_of(const char* json) {
    Buf why  = {0};
    Rules* r = rules_compile(str_c(json), true, &why);
    if (!r)
        fprintf(stderr, STR_FMT "\n", STR_ARG(buf_str(&why)));
    CHECK(r != NULL);
    buf_free(&why);
    return r;
}

/**
 * Ask rules about a request.
 * @param r (Rules*)
 * @param url (const char*)
 * @param from (const char*) a host
 * @param kind (ExtKind)
 * @param method (const char*)
 * @param tab (int)
 * @param out (RuleHits*) overwritten
 * @return (void)
 */
static void ask(Rules* r, const char* url, const char* from, ExtKind kind, const char* method,
                int tab, RuleHits* out) {
    Url u;
    RuleAsk q;
    *out = (RuleHits){0};
    CHECK(url_parse(str_c(url), NULL, &u));
    Str site = psl_registrable_domain(u.host);
    ask_start(&q, &u, str_c(from), 1u << kind, str_c(method),
              !str_eq(site.n ? site : u.host, psl_registrable_domain(str_c(from))), tab);
    rules_ask(r, &q, out);
    ask_free(&q);
    url_free(&u);
}

/**
 * Return the identifier of the rule that counts for a request of a script.
 * @param r (Rules*)
 * @param url (const char*)
 * @param from (const char*)
 * @return (u32) 0 for none
 */
static u32 winner(Rules* r, const char* url, const char* from) {
    RuleHits h;
    ask(r, url, from, KIND_SCRIPT, "GET", 1, &h);
    vec_free(&h.headers);
    return h.best.id;
}

/**
 * Patterns, one rule each.
 * @return (void)
 */
static void test_patterns(void) {
    static const struct {
        const char *pattern, *url;
        bool fits;
    } t[] = {
        {"||ads.example^", "https://ads.example/x.js", true},
        {"||ads.example^", "https://a.b.ads.example/x.js", true},
        {"||ads.example^", "https://bads.example/x.js", false},
        {"||ads.example^", "https://ads.example.net/x.js", false},
        {"||ads.example^", "https://x.net/?ads.example", false},
        {"||ads.example", "https://ads.example.net/x.js", true},
        {"||ads", "https://ads-x.net/", true},
        {"||ads.example/a*b^", "https://ads.example/axxb/c", true},
        {"||ads.example/a*b^", "https://ads.example/axxbc", false},
        {"||ads.example/a*b^", "https://ads.example/axxb", true},
        {"/banner/*/img^", "http://example.com/banner/foo/img?param", true},
        {"/banner/*/img^", "http://example.com/banner/img", false},
        {"|https://a.example/x|", "https://a.example/x", true},
        {"|https://a.example/x|", "https://a.example/xy", false},
        {"swf|", "https://a.example/annoying.swf", true},
        {"swf|", "https://a.example/swf/index", false},
        {"BANNER", "https://a.example/a-Banner.js", true},
        {"^ad^", "https://a.example/ad?x", true},
        {"^ad^", "https://a.example/bad?x", false},
        {"^ad_x", "https://a.example/ad_xy", true},
        {"a*a*a*a*z|", "https://a.example/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", false},
        {"*", "https://a.example/", true},
        {"||a.example:8080^", "https://a.example:8080/x", true},
    };

    for (size_t i = 0; i < ARRAY_LEN(t); i++) {
        char json[256];
        snprintf(
            json, sizeof json,
            "[{\"id\":3,\"action\":{\"type\":\"block\"},\"condition\":{\"urlFilter\":\"%s\"}}]",
            t[i].pattern);
        Rules* r = rules_of(json);
        if ((winner(r, t[i].url, "p.example") == 3) != t[i].fits) {
            fprintf(stderr, "%s %s\n", t[i].pattern, t[i].url);
            CHECK(false);
        }
        rules_free(r);
    }
}

/**
 * Conditions beside the pattern, and which rule wins.
 * @return (void)
 */
static void test_conditions(void) {
    Rules* r = rules_of(
        "[{\"id\":1,\"priority\":1,\"action\":{\"type\":\"block\"},\"condition\":{\"urlFilter\":"
        "\"tracker\",\"domainType\":\"thirdParty\"}},"
        "{\"id\":2,\"priority\":1,\"action\":{\"type\":\"allow\"},\"condition\":{\"urlFilter\":"
        "\"tracker\",\"initiatorDomains\":[\"good.example\"]}},"
        "{\"id\":3,\"priority\":2,\"action\":{\"type\":\"block\"},\"condition\":{\"urlFilter\":"
        "\"tracker/evil\",\"excludedInitiatorDomains\":[\"best.good.example\"]}},"
        "{\"id\":4,\"action\":{\"type\":\"block\"},\"condition\":{\"requestDomains\":"
        "[\"b.example\",\"c.example\"],\"excludedRequestDomains\":[\"ok.c.example\"],"
        "\"requestMethods\":[\"post\"]}},"
        "{\"id\":5,\"action\":{\"type\":\"block\"},\"condition\":{\"regexFilter\":"
        "\"^https://r[0-9]+\\\\.example/\",\"resourceTypes\":[\"main_frame\"]}},"
        "{\"id\":6,\"action\":{\"type\":\"block\"},\"condition\":{\"urlFilter\":\"tab\","
        "\"tabIds\":[7]}},"
        "{\"id\":7,\"action\":{\"type\":\"modifyHeaders\",\"requestHeaders\":[{\"header\":\"x\","
        "\"operation\":\"remove\"}]},\"condition\":{\"urlFilter\":\"tracker\"}}]");
    CHECK(rules_count(r) == 7);
    CHECK(winner(r, "https://x.net/tracker.js", "p.example") == 1);
    CHECK(winner(r, "https://p.example/tracker.js", "p.example") == 0);
    CHECK(winner(r, "https://x.net/tracker.js", "www.good.example") == 2);
    CHECK(winner(r, "https://x.net/tracker/evil.js", "good.example") == 3);
    CHECK(winner(r, "https://x.net/tracker/evil.js", "best.good.example") == 2);
    RuleHits h;

    static const struct {
        const char *url, *method;
        ExtKind kind;
        int tab;
        u32 id;
    } t[] = {{"https://a.b.example/", "POST", KIND_XHR, 1, 4},
             {"https://a.b.example/", "GET", KIND_XHR, 1, 0},
             {"https://a.b.example/", "POST", KIND_MAIN, 1, 0},
             {"https://ok.c.example/", "POST", KIND_XHR, 1, 0},
             {"https://r12.example/", "GET", KIND_MAIN, 1, 5},
             {"https://r12.example/", "GET", KIND_SUB, 1, 0},
             {"https://a.example/tab", "GET", KIND_SUB, 7, 6},
             {"https://a.example/tab", "GET", KIND_SUB, 8, 0}};

    for (size_t i = 0; i < ARRAY_LEN(t); i++) {
        ask(r, t[i].url, "p.example", t[i].kind, t[i].method, t[i].tab, &h);
        CHECK(h.best.id == t[i].id && !h.headers.n);
        vec_free(&h.headers);
    }
    ask(r, "https://x.net/tracker", "p.example", KIND_IMAGE, "GET", 1, &h);
    CHECK(h.headers.n == 1 && h.headers.p[0].id == 7 && h.best.id == 1);
    vec_free(&h.headers);
    const u32 off[] = {3, 1};
    rules_disable(r, off, 2);
    CHECK(winner(r, "https://x.net/tracker/evil.js", "good.example") == 2);
    Buf copy = {0};
    buf_puts(&copy, rules_bytes(r));
    Rules* again = rules_load(&copy);
    CHECK(again && winner(again, "https://x.net/tracker/evil.js", "good.example") == 3);
    rules_free(again);
    for (size_t i = 0; i < rules_bytes(r).n; i += 5) {
        copy = (Buf){0};
        buf_puts(&copy, rules_bytes(r));
        copy.p[i] ^= 4;
        CHECK(!rules_load(&copy));
    }
    rules_free(r);
}

/**
 * Where rules send requests.
 * @return (void)
 */
static void test_redirect(void) {
    static const struct {
        const char *redirect, *url, *to;
    } t[] = {
        {"\"url\":\"https://b.example/\"", "https://a.example/x", "https://b.example/"},
        {"\"url\":\"nonsense\"", "https://a.example/x", NULL},
        {"\"extensionPath\":\"/w/a.js\"", "https://a.example/x", "chrome-extension://id/w/a.js"},
        {"\"transform\":{\"queryTransform\":{\"removeParams\":[\"utm\"]}}",
         "https://a.example/x?utm=1&b=2#f", "https://a.example/x?b=2#f"},
        {"\"transform\":{\"queryTransform\":{\"removeParams\":[\"utm\"]}}",
         "https://a.example/x?b=2", NULL},
        {"\"transform\":{\"queryTransform\":{\"addOrReplaceParams\":[{\"key\":\"b\",\"value\":"
         "\"& 3\"},{\"key\":\"c\",\"value\":\"4\"},{\"key\":\"d\",\"value\":\"5\",\"replaceOnly\":"
         "true}]}}",
         "https://a.example/x?b=2", "https://a.example/x?b=%26%203&c=4"},
        {"\"transform\":{\"scheme\":\"http\",\"host\":\"c.example\",\"port\":\"81\",\"path\":\"y\","
         "\"query\":\"?z\",\"fragment\":\"\"}",
         "https://a.example/x?b=2#f", "http://c.example:81/y?z"},
        {"\"regexSubstitution\":\"https://\\\\2.example/\\\\1\"", "https://a.example/x",
         "https://x.example/a"},
    };

    for (size_t i = 0; i < ARRAY_LEN(t); i++) {
        char json[512];
        snprintf(json, sizeof json,
                 "[{\"id\":1,\"action\":{\"type\":\"redirect\",\"redirect\":{%s}},\"condition\":"
                 "{\"%s\":\"%s\"}}]",
                 t[i].redirect, strstr(t[i].redirect, "regex") ? "regexFilter" : "urlFilter",
                 strstr(t[i].redirect, "regex") ? "^https://([a-z]+)\\\\.example/(.*)"
                                                : "a.example");
        Rules* r = rules_of(json);
        RuleHits h;
        Url u;
        Buf to = {0};
        url_parse(str_c(t[i].url), NULL, &u);
        ask(r, t[i].url, "p.example", KIND_SCRIPT, "GET", 1, &h);
        const bool other = rules_redirect(&h.best, &u, S("chrome-extension://id"), &to);
        CHECK(other == (t[i].to != NULL));
        if (t[i].to)
            CHECK_STR(buf_str(&to), str_c(t[i].to));
        vec_free(&h.headers);
        buf_free(&to);
        url_free(&u);
        rules_free(r);
    }
}

/**
 * Rules that are none: refused when strict, left out otherwise.
 * @return (void)
 */
static void test_wrong(void) {
    static const char* const bad[] = {
        "{}",
        "7",
        "null",
        "{\"id\":0,\"action\":{\"type\":\"block\"},\"condition\":{}}",
        "{\"id\":1,\"action\":{\"type\":\"explode\"},\"condition\":{}}",
        "{\"id\":1,\"action\":{\"type\":\"block\"}}",
        "{\"id\":1,\"action\":{\"type\":\"block\"},\"condition\":{\"resourceTypes\":[]}}",
        "{\"id\":1,\"action\":{\"type\":\"block\"},\"condition\":{\"resourceTypes\":[\"x\"]}}",
        "{\"id\":1,\"action\":{\"type\":\"block\"},\"condition\":{\"requestDomains\":[]}}",
        "{\"id\":1,\"action\":{\"type\":\"block\"},\"condition\":{\"requestDomains\":[{}]}}",
        "{\"id\":1,\"action\":{\"type\":\"block\"},\"condition\":{\"regexFilter\":\"(\"}}",
        "{\"id\":1,\"priority\":-1,\"action\":{\"type\":\"block\"},\"condition\":{}}",
        "{\"id\":1e300,\"action\":{\"type\":\"block\"},\"condition\":{}}",
    };
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        char json[400];
        Buf why = {0};
        snprintf(json, sizeof json, "[%s]", bad[i]);
        CHECK(!rules_compile(str_c(json), true, &why) && why.n);
        why.n    = 0;
        Rules* r = rules_compile(str_c(json), false, &why);
        CHECK(r && !rules_count(r) && why.n);
        rules_free(r);
        buf_free(&why);
    }
    Buf why = {0};
    CHECK(!rules_compile(S("{}"), false, &why) && !rules_compile(S("[{"), false, &why));
    buf_free(&why);
}

/**
 * Many rules at once say the same as each of them alone.
 * @return (void)
 */
static void test_filing(void) {
    static const char* const piece[] = {"a", "bc", "ads", "^",  "*",  ".",
                                        "/", "||", "|",   "x1", "%2f"};
    u32 seed                         = 7;
    Buf all                          = {0};
    Rules* one[300];
    for (int i = 0; i < 300; i++) {
        Buf rule = {0}, why = {0};
        buf_printf(&rule,
                   "{\"id\":%d,\"priority\":%d,\"action\":{\"type\":\"block\"},"
                   "\"condition\":{\"urlFilter\":\"%s",
                   i + 1, i + 1, i % 3 ? "" : "||");
        for (int k = 0; k < 1 + i % 5; k++) {
            seed = seed * 1103515245 + 12345;
            buf_puts(&rule, str_c(piece[(seed >> 16) % ARRAY_LEN(piece)]));
        }
        buf_printf(&rule, "\"%s}}", i % 4 ? "" : ",\"initiatorDomains\":[\"p.example\"]");
        buf_puts(&all, i ? S(",") : S("["));
        buf_puts(&all, buf_str(&rule));
        buf_putc(&rule, ']');
        Buf json = {0};
        buf_putc(&json, '[');
        buf_puts(&json, buf_str(&rule));
        one[i] = rules_compile(buf_str(&json), true, &why);
        CHECK(one[i] != NULL);
        buf_free(&json);
        buf_free(&rule);
        buf_free(&why);
    }
    buf_puts(&all, S("]"));
    buf_putc(&all, 0);
    Rules* r = rules_of(all.p);
    for (int i = 0; i < 400; i++) {
        Buf url = {0};
        buf_puts(&url, S("https://a.bc.ads/"));
        for (int k = 0; k < i % 7; k++) {
            seed  = seed * 1103515245 + 12345;
            Str s = str_c(piece[(seed >> 16) % ARRAY_LEN(piece)]);
            buf_puts(&url, s.p[0] == '|' ? S("-ads-") : s);
        }
        buf_putc(&url, 0);
        const char* from = i % 2 ? "p.example" : "q.example";
        u32 best         = 0;
        for (int k = 0; k < 300; k++)
            best = MAX(best, winner(one[k], url.p, from));
        if (winner(r, url.p, from) != best) {
            fprintf(stderr, "%s\n", url.p);
            CHECK(false);
        } else
            CHECK(true);
        buf_free(&url);
    }
    for (int i = 0; i < 300; i++)
        rules_free(one[i]);
    rules_free(r);
    buf_free(&all);
}

/**
 * Say how long rule files take to compile, to load again and to ask.
 * @param paths (char**)
 * @param n (int)
 * @return (void)
 */
static void measure(char** paths, int n) {
    static const char* const urls[] = {
        "https://www.example.com/",
        "https://www.google-analytics.com/analytics.js",
        "https://cdn.example.com/assets/js/vendor/jquery-3.6.0.min.js?v=12345",
        "https://securepubads.g.doubleclick.net/tag/js/gpt.js",
        "https://images.example.org/photos/2024/05/17/large/holiday-in-the-mountains.jpg?w=1200",
        "https://api.example.com/v2/users/12345/items?limit=50&offset=100&sort=desc"};
    Rules* r[32] = {0};
    n            = MIN(n, 32);
    f64 t        = now_ms();
    int count    = 0;
    for (int i = 0; i < n; i++) {
        Buf text = {0}, why = {0};
        CHECK(file_read(paths[i], &text));
        r[i] = rules_compile(buf_str(&text), false, &why);
        printf("%s: %d rules, %zu bytes; " STR_FMT "\n", paths[i], rules_count(r[i]),
               rules_bytes(r[i]).n, STR_ARG(str_cut(buf_str(&why), 200)));
        count += rules_count(r[i]);
        buf_free(&text);
        buf_free(&why);
    }
    printf("compiled %d rules in %.1f ms\n", count, now_ms() - t);
    f64 load = 0, best = 1e9;
    for (int i = 0; i < n; i++) {
        Buf copy = {0};
        buf_puts(&copy, rules_bytes(r[i]));
        t        = now_ms();
        Rules* x = rules_load(&copy);
        load += now_ms() - t;
        rules_free(x);
    }
    for (int k = 0; k < 20; k++) {
        t = now_ms();
        for (int round = 0; round < 2000; round++) {
            Url u;
            RuleAsk q;
            RuleHits h = {0};
            url_parse(str_c(urls[round % (int)ARRAY_LEN(urls)]), NULL, &u);
            ask_start(&q, &u, S("www.example.com"), 1u << KIND_SCRIPT, S("GET"), true, 1);
            for (int i = 0; i < n; i++)
                rules_ask(r[i], &q, &h);
            vec_free(&h.headers);
            ask_free(&q);
            url_free(&u);
        }
        best = MIN(best, (now_ms() - t) / 2000);
    }
    printf("checked again in %.2f ms; a question takes %.2f us, best of 20\n", load, best * 1000);
    for (int i = 0; i < n; i++)
        rules_free(r[i]);
}

/**
 * Run all tests.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc > 1) {
        measure(argv + 1, argc - 1);
        return 0;
    }
    test_patterns();
    test_conditions();
    test_redirect();
    test_wrong();
    test_filing();
    TEST_DONE();
}
