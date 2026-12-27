#define FAKE_ENGINE_NO_MAIN
#include "../scratch.h"
#include "fake_engine.c"
#include "../../src/shell/filter.h"
#include "../../src/shell/shell.h"
#include "../../src/shell/scriptlets.h"
#include "../test.h"

static u32 seed = 5;

/**
 * Return a pseudo-random number below n.
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    seed = seed * 1103515245u + 12345u;
    return (seed >> 9) % n;
}

#define PICK(a) (a)[rnd(ARRAY_LEN(a))]

/**
 * Compile a list.
 * @param text (Str)
 * @return (Filters*)
 */
static Filters* compile(Str text) {
    Filters* f = filters_new();
    filters_add(f, text);
    filters_build(f);
    return f;
}

/**
 * Ask a list one question.
 * @param list (const char*)
 * @param page (const char*)
 * @param url (const char*)
 * @param dest (const char*)
 * @return (char) 'b' refused, 'a' an exception, '-' unknown
 */
static char asked(const char* list, const char* page, const char* url, const char* dest) {
    Filters* f = compile(str_c(list));
    FilterPage p;
    filters_page(f, str_c(page), &p);
    char a = "-ba"[filters_ask(f, &p, str_c(url), str_c(dest))];
    filters_free(f);
    return a;
}

typedef struct Case {
    const char *list, *page, *url, *dest;
    char want;
} Case;

#define PAGE "https://www.news.co.uk/x"

static const Case cases[] = {
    {"||ads.com^", PAGE, "https://ads.com/a.js", "script", 'b'},
    {"||ads.com^", PAGE, "https://x.ADS.com:8080/a.js", "script", 'b'},
    {"||ads.com^", PAGE, "https://ads.com", "image", 'b'},
    {"||ads.com^", PAGE, "https://badads.com/", "image", '-'},
    {"||ads.com^", PAGE, "https://ads.com.evil.org/", "image", '-'},
    {"||ads.com^", PAGE, "https://e.org/?u=https://ads.com/", "image", '-'},
    {"||ads.com/track/*.gif", PAGE, "https://ads.com/track/9/x.gif?1", "image", 'b'},
    {"||ads.com/track/*.gif|", PAGE, "https://ads.com/track/9/x.gif?1", "image", '-'},
    {"||ads.", PAGE, "https://img.ads.example.net/", "image", 'b'},
    {"/banner/*/img^", PAGE, "https://e.org/banner/foo/img", "image", 'b'},
    {"/banner/*/img^", PAGE, "https://e.org/banner/foo/bar/img?x", "image", 'b'},
    {"/banner/*/img^", PAGE, "https://e.org/banner/foo/imgx", "image", '-'},
    {"/Banner_ad.", PAGE, "https://e.org/banner_AD.png", "image", 'b'},
    {"|https://e.org/a", PAGE, "https://e.org/abc", "image", 'b'},
    {"|https://e.org/a", PAGE, "https://f.org/?https://e.org/abc", "image", '-'},
    {"swf|", PAGE, "https://e.org/a.swf", "image", 'b'},
    {"swf|", PAGE, "https://e.org/swf.html", "image", '-'},
    {"||a.com^$script", PAGE, "https://a.com/x", "image", '-'},
    {"||a.com^$script,image", PAGE, "https://a.com/x", "image", 'b'},
    {"||a.com^$~script", PAGE, "https://a.com/x", "script", '-'},
    {"||a.com^$~script", PAGE, "https://a.com/x", "image", 'b'},
    {"||a.com^$xmlhttprequest", PAGE, "https://a.com/x", "", 'b'},
    {"||a.com^$websocket", PAGE, "wss://a.com/x", "", 'b'},
    {"||a.com^$websocket", PAGE, "https://a.com/x", "", '-'},
    {"||a.com^$subdocument", PAGE, "https://a.com/x", "iframe", 'b'},
    {"||a.com^$stylesheet", PAGE, "https://a.com/x", "style", 'b'},
    {"||a.com^$third-party", PAGE, "https://a.com/x", "image", 'b'},
    {"/ad.js$third-party", PAGE, "https://cdn.news.co.uk/ad.js", "script", '-'},
    {"/ad.js$~third-party", PAGE, "https://cdn.news.co.uk/ad.js", "script", 'b'},
    {"/ad.js$~third-party", PAGE, "https://a.com/ad.js", "script", '-'},
    {"/ad.js$domain=news.co.uk", PAGE, "https://a.com/ad.js", "script", 'b'},
    {"/ad.js$domain=news.co.uk|~www.news.co.uk", PAGE, "https://a.com/ad.js", "script", '-'},
    {"/ad.js$domain=~news.co.uk", PAGE, "https://a.com/ad.js", "script", '-'},
    {"/ad.js$domain=~other.org", PAGE, "https://a.com/ad.js", "script", 'b'},
    {"/ad.js$domain=ews.co.uk", PAGE, "https://a.com/ad.js", "script", '-'},
    {"/ad.js$domain=news.*", PAGE, "https://a.com/ad.js", "script", 'b'},
    {"*$script,domain=news.co.uk", PAGE, "https://a.com/q", "script", 'b'},
    {"||a.com^\n@@||a.com/ok^", PAGE, "https://a.com/ok/1", "script", 'a'},
    {"||a.com^\n@@||a.com/ok^", PAGE, "https://a.com/no/1", "script", 'b'},
    {"||a.com^$important\n@@||a.com/ok^", PAGE, "https://a.com/ok/1", "script", 'b'},
    {"@@||news.co.uk^$document\n||a.com^", PAGE, "https://a.com/x", "script", 'a'},
    {"||a.com^$script\n||a.com^$script,badfilter", PAGE, "https://a.com/x", "script", '-'},
    {"||a.com^$image\n||a.com^$script,badfilter", PAGE, "https://a.com/x", "image", 'b'},
    {"||a.com^$popup", PAGE, "https://a.com/x", "script", '-'},
    {"||a.com^$csp=x", PAGE, "https://a.com/x", "script", '-'},
    {"||a.com^$script,redirect=noop.js", PAGE, "https://a.com/x", "script", 'b'},
    {"||a.com^$script,redirect-rule=noop.js", PAGE, "https://a.com/x", "script", '-'},
    {"||a.com^$script,redirect=noop.js\n@@||a.com^$redirect", PAGE, "https://a.com/x", "script",
     'b'},
    {"||a.com^$removeparam=x", PAGE, "https://a.com/?x=1", "script", '-'},
    {"||a.com^$popup", PAGE, "https://a.com/x", "popup", 'b'},
    {"||a.com^$popup\n@@||a.com/ok^$popup", PAGE, "https://a.com/ok", "popup", 'a'},
    {"||a.com^", PAGE, "https://a.com/x", "popup", '-'},
    {"||a.com^$all", PAGE, "https://a.com/x", "popup", 'b'},
    {"/ad[0-9]+\\.js/", PAGE, "https://e.org/AD12.js", "script", 'b'},
    {"/ad[0-9]+\\.js/", PAGE, "https://e.org/ad.js", "script", '-'},
    {"/^https:\\/\\/e\\.org\\/(a|b)\\/[a-z]{3}$/", PAGE, "https://e.org/b/xyz", "script", 'b'},
    {"/^https:\\/\\/e\\.org\\/(a|b)\\/[a-z]{3}$/", PAGE, "https://e.org/c/xyz", "script", '-'},
    {"/\\/track\\/|\\/count\\//", PAGE, "https://e.org/count/", "image", 'b'},
    {"/\\/x\\/a{2,3}$/$image,domain=news.co.uk", PAGE, "https://e.org/x/aaa", "image", 'b'},
    {"/\\/x\\/a{2,3}$/$image,domain=other.org", PAGE, "https://e.org/x/aaa", "image", '-'},
    {"/Ad\\.js/$match-case", PAGE, "https://e.org/ad.js", "script", '-'},
    {"/Ad\\.js/$match-case", PAGE, "https://e.org/Ad.js", "script", 'b'},
    {"/AdBox/*$match-case", PAGE, "https://e.org/AdBox/1", "script", 'b'},
    {"/AdBox/*$match-case", PAGE, "https://e.org/adbox/1", "script", '-'},
    {"/(a/", PAGE, "https://e.org/(a", "script", '-'},
    {"/^(a+)+$|(x+x+)+y/", PAGE,
     "https://e.org/xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", "script", '-'},
    {"/x.js$to=a.com|~b.a.com", PAGE, "https://c.a.com/x.js", "script", 'b'},
    {"/x.js$to=a.com|~b.a.com", PAGE, "https://b.a.com/x.js", "script", '-'},
    {"*$script,3p,denyallow=a.com|b.com,domain=news.co.uk", PAGE, "https://x.a.com/q", "script",
     '-'},
    {"*$script,3p,denyallow=a.com|b.com,domain=news.co.uk", PAGE, "https://c.com/q", "script", 'b'},
    {"||a.com^$script,to=b.com\n||a.com^$script,to=b.com,badfilter", PAGE, "https://a.com/x",
     "script", '-'},
    {"||a.com^$ipaddress=1.1.1.1", PAGE, "https://a.com/x", "script", '-'},
    {"*", PAGE, "https://a.com/x", "script", '-'},
    {"! ||a.com^", PAGE, "https://a.com/x", "script", '-'},
    {"!#if env_other\n||a.com^\n!#endif", PAGE, "https://a.com/x", "script", '-'},
    {"!#if !env_mobile\n||a.com^\n!#endif", PAGE, "https://a.com/x", "script", 'b'},
    {"!#if ext_ublock && !(env_firefox || cap_html_filtering)\n||a.com^\n!#else\n||b.com^\n!#endif",
     PAGE, "https://a.com/x", "script", 'b'},
    {"!#if env_mobile\n||a.com^\n!#else\n||b.com^\n!#endif", PAGE, "https://b.com/x", "script",
     'b'},
    {"!#if env_x\n!#if true\n||a.com^\n!#endif\n!#endif", PAGE, "https://a.com/x", "script", '-'},
    {"0.0.0.0 a.com", PAGE, "https://a.com/x", "script", '-'},
    {"||a.com^", PAGE, "data:text/plain,||a.com", "image", '-'},
    {"||1.2.3.4^", PAGE, "http://1.2.3.4/x", "image", 'b'},
    {"\xEF\xBB\xBF||a.com^\r\n||b.com^\r\n", PAGE, "https://b.com/x", "image", 'b'},
};

/**
 * Check what single rules mean.
 * @return (void)
 */
static void rules(void) {
    for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
        const Case* c = &cases[i];
        char got      = asked(c->list, c->page, c->url, c->dest);
        if (got != c->want)
            fprintf(stderr, "%s on %s: %c, want %c\n", c->list, c->url, got, c->want);
        CHECK(got == c->want);
    }
}

/**
 * Policy callback: append it.
 * @param ud (void*) Buf
 * @param csp (bool)
 * @param value (Str)
 * @return (void)
 */
static void policy_put(void* ud, bool csp, Str value) {
    buf_printf(ud, "%s" STR_FMT ";", csp ? "csp " : "pp ", STR_ARG(value));
}

/**
 * Rule callback: append what changes the body of an answer.
 * @param ud (void*) Buf
 * @param cut (bool)
 * @param value (Str)
 * @return (void)
 */
static void edit_name(void* ud, bool cut, Str value) {
    buf_printf(ud, "%s" STR_FMT ";", cut ? "cut " : "replace ", STR_ARG(value));
}

/**
 * Ask what a list changes about a request, as text: the file that stands in, the new address, the
 * policies.
 * @param list (const char*)
 * @param url (const char*)
 * @param dest (const char*)
 * @param out (Buf*)
 * @return (void)
 */
static void changes(const char* list, const char* url, const char* dest, Buf* out) {
    Filters* f = filters_new();
    FilterPage p;
    filters_trust(f, !str_starts(str_c(list), S("! any")));
    filters_add(f, str_c(list));
    filters_build(f);
    filters_page(f, str_c(PAGE), &p);
    out->n = 0;
    if (str_eq(str_c(dest), S("document")) || str_eq(str_c(dest), S("iframe")))
        filters_policies(f, &p, str_c(url), str_c(dest), policy_put, out);
    buf_puts(out, filters_redirect(f, &p, str_c(url), str_c(dest)));
    Buf to = {0};
    if (filters_params(f, &p, str_c(url), str_c(dest), &to))
        buf_puts(out, buf_str(&to));
    filters_edits(f, &p, str_c(url), str_c(dest), edit_name, out);
    buf_free(&to);
    filters_free(f);
}

/**
 * Check the rules that change something.
 * @return (void)
 */
static void changing(void) {
    static const struct {
        const char *list, *url, *dest, *want;
    } all[] = {
        {"||a.com^$script,redirect=noopjs", "https://a.com/x", "script", "noopjs"},
        {"||a.com^$script,redirect=noopjs:5\n||a.com^$script,redirect-rule=gpt:9",
         "https://a.com/x", "script", "gpt"},
        {"||a.com^$script,redirect=noopjs\n@@||a.com^$redirect=noopjs", "https://a.com/x", "script",
         ""},
        {"||a.com^$script,redirect=noopjs\n@@||a.com^$redirect=other", "https://a.com/x", "script",
         "noopjs"},
        {"||a.com^$removeparam=x", "https://a.com/?a=1&x=2&xx=3#f", "document",
         "https://a.com/?a=1&xx=3#f"},
        {"$removeparam=x", "https://b.com/?x=2", "image", "https://b.com/"},
        {"*$removeparam=/^utm_/", "https://b.com/?utm_a=2&b&utm_b=1", "document",
         "https://b.com/?b"},
        {"*$removeparam=~b", "https://b.com/?a=2&b=1", "document", "https://b.com/?b=1"},
        {"*$removeparam", "https://b.com/?a=2&b=1", "document", "https://b.com/"},
        {"*$removeparam=a\n@@||b.com^$removeparam", "https://b.com/?a=2&b=1", "document", ""},
        {"*$removeparam=a", "https://b.com/#?a=2", "document", ""},
        {"||a.com^$csp=script-src 'self' *.b.com", "https://a.com/", "document",
         "csp script-src 'self' *.b.com;"},
        {"||a.com^$csp=script-src 'self'; report-uri /x", "https://a.com/", "document", ""},
        {"||a.com^$csp=default-src 'none'\n@@||a.com^$csp", "https://a.com/", "iframe", ""},
        {"||a.com^$permissions=browsing-topics=()", "https://a.com/", "iframe",
         "pp browsing-topics=();"},
        {"||a.com^$inline-script", "https://a.com/", "document",
         "csp script-src 'unsafe-eval' * blob: data:;"},
        {"||a.com^$xhr,cut=x|y[].a.b", "https://a.com/", "", "cut x|y[].a.b;"},
        {"||a.com^$cut=x", "https://a.com/", "document", "cut x;"},
        {"||a.com^$cut=x", "https://a.com/", "script", ""},
        {"||a.com^$cut=x|", "https://a.com/", "", ""},
        {"/film.$cut=x", "https://a.com/film.a/film.b", "", "cut x;"},
        {"||a.com^$cut=x\n||a.com^$cut=y\n@@||a.com^$cut=x", "https://a.com/", "", "cut y;"},
        {"||a.com^$cut=x\n@@||a.com^$cut", "https://a.com/", "", ""},
        {"||a.com^$xhr,replace=/a b/$1\\, c/g,1p", "https://a.com/", "", ""},
        {"||a.com^$xhr,replace=/a b/$1\\, c/g,3p", "https://a.com/", "", "replace /a b/$1\\, c/g;"},
        {"||a.com^$replace=/a\\/b//", "https://a.com/", "", "replace /a\\/b//;"},
        {"||a.com^$replace=/a/b/", "https://a.com/", "document", ""},
        {"||a.com^$script,replace=/a/b/", "https://a.com/", "script", ""},
        {"||a.com^$replace=/a/b", "https://a.com/", "", ""},
        {"||a.com^$replace=ab", "https://a.com/", "", ""},
        {"! any list may cut\n||a.com^$cut=x\n||a.com^$replace=/a/b/", "https://a.com/", "",
         "cut x;"},
    };

    Buf b = {0};
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        changes(all[i].list, all[i].url, all[i].dest, &b);
        if (!str_eq(buf_str(&b), str_c(all[i].want)))
            fprintf(stderr, "%s: " STR_FMT "\n", all[i].list, STR_ARG(buf_str(&b)));
        CHECK_STR(buf_str(&b), str_c(all[i].want));
    }
    buf_free(&b);
}

/**
 * Append a selector to a list.
 * @param ud (void*) Buf
 * @param s (Str)
 * @return (void)
 */
static void collect(void* ud, Str s) {
    buf_puts(ud, s);
    buf_putc(ud, ' ');
}

/**
 * Check which selectors a list hides on a page; common ones come first, before a bar.
 * @param list (const char*)
 * @param page (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void hides(const char* list, const char* page, const char* want) {
    Filters* f = compile(str_c(list));
    FilterPage p;
    filters_page(f, str_c(page), &p);
    Buf b = {0};
    if (!p.hide_no_generic)
        filters_hide(f, NULL, HIDE_PLAIN, collect, &b);
    buf_puts(&b, S("| "));
    filters_hide(f, &p, HIDE_PLAIN, collect, &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
    filters_free(f);
}

/**
 * Check the rules that hide elements.
 * @return (void)
 */
static void cosmetics(void) {
    hides("##.ad\n###top\nnews.co.uk##.own\nother.org##.not", PAGE, ".ad #top | .own ");
    hides("##.ad\nnews.co.uk#@#.ad", PAGE, "| ");
    hides("##.ad\nother.org#@#.ad", PAGE, "| .ad ");
    hides("##.ad\n#@#.ad", PAGE, "| ");
    hides("news.*##.ad\n~www.news.co.uk##.b\n~x.org##.c", PAGE, "| .c .ad ");
    hides("news.co.uk,~www.news.co.uk##.ad", PAGE, "| ");
    hides("##.ad\nnews.co.uk##.own\n@@||news.co.uk^$generichide", PAGE, "| .own ");
    hides("##.ad\nnews.co.uk##.own\n@@||news.co.uk^$elemhide", PAGE, "| ");
    hides("news.co.uk#?#.a:has-text(x)\nnews.co.uk##+js(x)\n##.b:upward(2)\nnews.co.uk#$#.a { x }",
          PAGE, "| ");
    hides("##.a{}\n##.b}\n##[c=\"\n##[c=\"\r\"]\n##.d\\\n##.e/*\n##:is(.f\n##.g)\n##@import\n##.ok",
          PAGE, ".ok | ");
    hides("###a:not([href=\"{\"]) > b", PAGE, "#a:not([href=\"{\"]) > b | ");
}

/**
 * Check which rules of a kind that no sheet hides with a list has for a page.
 * @param list (const char*)
 * @param kind (HideKind)
 * @param trusted (bool)
 * @param want (const char*)
 * @return (void)
 */
static void says(const char* list, HideKind kind, bool trusted, const char* want) {
    Filters* f = filters_new();
    filters_trust(f, trusted);
    filters_add(f, str_c(list));
    filters_build(f);
    FilterPage p;
    Buf b = {0};
    filters_page(f, str_c(PAGE), &p);
    filters_hide(f, &p, kind, collect, &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
    filters_free(f);
}

/**
 * Check that a list for cookie notices can say no and hide, but never yes.
 * @return (void)
 */
static void refuses(void) {
    static const struct {
        const char* call;
        bool fine;
    } rows[] = {{"set-cookie, consent, false", true},
                {"trusted-set-cookie, consent, 'Rejected', 1year", true},
                {"set-cookie, consent, true", false},
                {"set-cookie, consent", false},
                {"set-cookie-reload, consent, accepted", false},
                {"set-local-storage-item, ok, 1", false},
                {"set-local-storage-item, asked, $remove$", true},
                {"trusted-click-element, .reject-all", false},
                {"remove-class, no-scroll", true},
                {"cookie-remover, x", true}};

    for (size_t i = 0; i < ARRAY_LEN(rows); i++)
        CHECK(scriptlet_refuses(str_c(rows[i].call)) == rows[i].fine);
    Filters* f = filters_new();
    filters_refuse(f, true);
    CHECK(filters_add(f, S("a.com##+js(set-cookie, c, true)\na.com##+js(set-cookie, c, no)\n"
                           "a.com##.notice")) == 2);
    filters_free(f);
}

/**
 * Check the rules about elements that need more than a selector.
 * @return (void)
 */
static void special(void) {
    says("news.co.uk##.a:has-text(x)\nother.org##.b:upward(1)\nnews.co.uk##.c", HIDE_PROCEDURE,
         false, ".a:has-text(x) ");
    says("news.co.uk#?#.a:-abp-has(.b)\nnews.co.uk#?#.plain", HIDE_PROCEDURE, false,
         ".a:-abp-has(.b) ");
    says("news.co.uk##.a:has-text(x)\nnews.co.uk#@#.a:has-text(x)", HIDE_PROCEDURE, false, "");
    says("##.a:has-text(x)", HIDE_PROCEDURE, false, "");
    says("news.co.uk##.a:style(color: red !important; width: 1px)\nnews.co.uk#$#.b { x: y }",
         HIDE_STYLE, false, ".a{color: red !important; width: 1px} .b{x: y} ");
    says("news.co.uk##.a:style(background: url(https://x.org/i))\nnews.co.uk##.b:style(a:b}c{d:e)\n"
         "news.co.uk#$#.c { x: u\\72l(//a) }",
         HIDE_STYLE, false, "");
    says("news.co.uk##+js(set, a.b, true)\nnews.co.uk##+js(aopr, x)", HIDE_SCRIPT, false,
         "set, a.b, true aopr, x ");
    says("news.co.uk##+js(set, a.b, true)\nnews.co.uk#@#+js(set, a.b, true)", HIDE_SCRIPT, false,
         "");
    says("news.co.uk##+js(set, a.b, true)\nnews.co.uk#@#+js()", HIDE_SCRIPT, false, "");
    says("news.co.uk##+js(set, a.b, true)\n#@#+js(set, a.b, true)", HIDE_SCRIPT, false, "");
    says("##+js(set, a, true)\nnews.co.uk##+js(unheard-of, 1)\nnews.co.uk##+js()", HIDE_SCRIPT,
         false, "");
    says("news.co.uk##+js(trusted-set, a, 1)", HIDE_SCRIPT, false, "");
    says("news.co.uk##+js(trusted-set, a, 1)", HIDE_SCRIPT, true, "trusted-set, a, 1 ");
    says("news.co.uk##+js(set, a, 1)\n@@||news.co.uk^$elemhide", HIDE_SCRIPT, true, "set, a, 1 ");
    says("news.co.uk##+js(set, a, 1)\n@@||news.co.uk^$document", HIDE_SCRIPT, true, "");
}

/**
 * Say how much of the public lists is understood when LISTS names their files, with colons between
 * them, and what a request and a page cost with all of them.
 * @return (void)
 */
static void real_lists(void) {
    static const char* const urls[] = {
        "https://www.example.com/assets/js/main.min.js?v=20261225&x=1",
        "https://cdn.shop.example/img/a/b/c/640x480/photo-12.jpg",
        "https://securepubads.g.doubleclick.net/tag/js/gpt.js",
        "https://api.example.org/v2/items?limit=20&offset=40&sort=new",
        "https://fonts.gstatic.com/s/roboto/v30/KFOmCnqEu92Fr1Mu4mxK.woff2"};
    Str rest = str_c(getenv("LISTS")), one;
    if (!rest.n)
        return;
    Filters* f = filters_new();
    size_t n = 0, lines = 0;
    f64 t0 = cpu_ms();
    while (rest.n) {
        const ptrdiff_t colon = str_find_ch(rest, ':');
        one                   = colon < 0 ? rest : str_sub(rest, 0, (size_t)colon);
        rest                  = colon < 0 ? S("") : str_sub(rest, (size_t)colon + 1, rest.n);
        char* path            = str_dupz(one);
        Buf b                 = {0};
        CHECK(file_read(path, &b));
        size_t here = 0;
        for (size_t i = 0; i < b.n; i++)
            here += (!i || b.p[i - 1] == '\n') && b.p[i] != '!' && b.p[i] != '\n' && b.p[i] != '\r';
        filters_trust(f, strstr(path, "ubo") || strstr(path, "uAssets_filters"));
        const size_t known = filters_add(f, buf_str(&b));
        printf("%6zu of %6zu lines, %s\n", known, here,
               strrchr(path, '/') ? strrchr(path, '/') : path);
        n += known;
        lines += here;
        buf_free(&b);
        free(path);
    }
    filters_build(f);
    f64 t1 = cpu_ms();
    FilterPage p;
    for (int i = 0; i < 1000; i++)
        filters_page(f, str_c(PAGE), &p);
    f64 t2 = cpu_ms();
    for (int i = 0; i < 50000; i++)
        filters_ask(f, &p, str_c(urls[i % ARRAY_LEN(urls)]), i % 5 == 1 ? S("image") : S("script"));
    f64 t3  = cpu_ms();
    Buf out = {0};
    for (int i = 0; i < 10000; i++) {
        out.n = 0;
        filters_params(f, &p, str_c(urls[i % ARRAY_LEN(urls)]), S("script"), &out);
    }
    f64 t4 = cpu_ms();
    out.n  = 0;
    filters_page(f, S("https://www.youtube.com/watch?v=1"), &p);
    for (int k = 0; k < 4; k++)
        filters_hide(f, &p, (HideKind)k, collect, &out);
    f64 t5 = cpu_ms();
    printf("%zu of %zu lines, %.0f ms to read, %.1f MB; %.2f us a page, %.2f us a request, %.2f us "
           "for changes, %.2f ms for the rules of a site\n",
           n, lines, t1 - t0, (f64)filters_bytes(f) / 1048576, (t2 - t1), (t3 - t2) / 50,
           (t4 - t3) / 10, t5 - t4);
    buf_free(&out);
    filters_free(f);
}

/**
 * Tell in the plainest way whether a pattern matches from here on.
 * @param p (const char*)
 * @param t (const char*)
 * @param end (bool)
 * @return (bool)
 */
static bool plain(const char* p, const char* t, bool end) {
    if (!*p)
        return !end || !*t;
    if (*p == '*')
        return plain(p + 1, t, end) || (*t && plain(p, t + 1, end));
    if (*p == '^' && !*t)
        return plain(p + 1, t, end);
    bool sep = !ch_alpha(*t) && !ch_digit(*t) && !strchr("_-.%", *t);
    return *t && (*p == '^' ? sep : *p == *t) && plain(p + 1, t + 1, end);
}

/**
 * Tell in the plainest way whether a rule without options matches an address.
 * @param rule (const char*)
 * @param url (const char*)
 * @return (bool)
 */
static bool plain_rule(const char* rule, const char* url) {
    char r[64];
    snprintf(r, sizeof r, "%s", rule);
    size_t n = strlen(r);
    bool end = n && r[n - 1] == '|';
    if (end)
        r[n - 1] = 0;
    const char* host = strstr(url, "://") + 3;
    if (!strncmp(r, "||", 2)) {
        for (const char* h = host; *h && *h != '/'; h++)
            if ((h == host || h[-1] == '.') && plain(r + 2, h, end))
                return true;
        return false;
    }
    if (r[0] == '|')
        return plain(r + 1, url, end);
    for (const char* u = url; *u; u++)
        if (plain(r, u, end))
            return true;
    return false;
}

static const char* const bits[]   = {"a", "b",  "ad", "x1", ".", ".", "/", "-",  "_",
                                     "?", "ab", "=",  "^",  "*", "^", "/", ".a", "%"};
static const char* const starts[] = {"", "", "||", "|", "|http://", "||a.b", "||ad.a^"};

/**
 * Make a random rule without options.
 * @param rule (char*) empty when it is one of those that mean something else or nothing
 * @param cap (size_t)
 * @return (void)
 */
static void random_rule(char* rule, size_t cap) {
    snprintf(rule, cap, "%s", PICK(starts));
    for (u32 k = 1 + rnd(6); k--;)
        strlcat(rule, PICK(bits), cap);
    strlcat(rule, rnd(6) ? "b" : "|", cap);
    Str r = str_c(rule), body = r;
    while (body.n && (*body.p == '|' || *body.p == '*'))
        body = str_sub(body, 1, body.n);
    if (body.n < 5 || (*r.p == '/' && r.p[r.n - 1] == '/') || str_starts(r, S("|*")) ||
        str_starts(r, S("||*")) || str_ends(r, S("*|")))
        rule[0] = 0;
}

/**
 * Compare the index with a plain search over random rules and addresses.
 * @return (void)
 */
static void index_agrees(void) {
    int wrong = 0, hits = 0;
    for (int round = 0; round < 400; round++) {
        char rule[30][64];
        Buf list = {0};
        for (int i = 0; i < 30; i++) {
            random_rule(rule[i], sizeof rule[i]);
            if (rule[i][0])
                buf_printf(&list, "%s\n", rule[i]);
        }
        Filters* f = compile(buf_str(&list));
        FilterPage p;
        filters_page(f, S("https://page.org/"), &p);
        for (int k = 0; k < 40; k++) {
            char url[128];
            snprintf(url, sizeof url, "http://%s%s.b/", PICK(starts)[0] ? "a." : "",
                     rnd(2) ? "ad.a" : "b");
            for (u32 j = rnd(8); j--;) {
                const char* bit = PICK(bits);
                strlcat(url, *bit == '^' || *bit == '*' ? "&" : bit, sizeof url);
            }
            bool want = false;
            for (int i = 0; i < 30; i++)
                want |= rule[i][0] && plain_rule(rule[i], url);
            bool got = filters_ask(f, &p, str_c(url), S("image")) == FILTER_BLOCK;
            hits += got;
            if (got != want && !wrong++)
                fprintf(stderr, "%s: got %d in\n" STR_FMT, url, got, STR_ARG(buf_str(&list)));
        }
        filters_free(f);
        buf_free(&list);
    }
    CHECK(!wrong);
    CHECK(hits > 1000 && hits < 15000);
}

/**
 * Feed damaged lists; what comes out has to be closed in itself.
 * @param ud (void*) bool*, cleared when a selector is not
 * @param s (Str)
 * @return (void)
 */
static void still_closed(void* ud, Str s) {
    Buf b = {0};
    buf_puts(&b, s);
    buf_puts(&b, S("{display:none}.last{color:red}"));
    Sheet* sh = sheet_parse(buf_str(&b), S(""), ORIGIN_USER);
    int n     = sheet_nrules(sh);
    Buf last  = {0};
    if (n)
        rule_text(sheet_rule(sh, n - 1), &last);
    if (n > 2 || !str_starts(buf_str(&last), S(".last"))) {
        *(bool*)ud = false;
        fprintf(stderr, "not closed: " STR_FMT "\n", STR_ARG(s));
    }
    buf_free(&last);
    sheet_unref(sh);
    buf_free(&b);
}

/**
 * Rule callback: check that a style ends where it seems to, and that nothing in it loads anything.
 * @param ud (void*) bool, set to false otherwise
 * @param s (Str) "selector{declarations}"
 * @return (void)
 */
static void style_closed(void* ud, Str s) {
    Buf b = {0};
    buf_puts(&b, s);
    buf_puts(&b, S(".last{color:red}"));
    Sheet* sh = sheet_parse(buf_str(&b), S(""), ORIGIN_USER);
    int n     = sheet_nrules(sh);
    Buf last  = {0};
    if (n)
        rule_text(sheet_rule(sh, n - 1), &last);
    if (n > 2 || !str_starts(buf_str(&last), S(".last")) || str_find(s, S("url(")) >= 0) {
        *(bool*)ud = false;
        fprintf(stderr, "not closed: " STR_FMT "\n", STR_ARG(s));
    }
    buf_free(&last);
    sheet_unref(sh);
    buf_free(&b);
}

/**
 * Mutate a list that uses all of the syntax and ask what is left of it.
 * @return (void)
 */
static void hostile(void) {
    static const char* const parts[] = {
        "##",        "#@#",      "$",         "~",         ",",       "|",
        "||",        "^",        "*",         "\n",        "@@",      "domain=",
        "\\",        "\"",       "[",         ")",         "(",       "{",
        "!#if\n",    "$script,", "important", "badfilter", "\xff",    "/*",
        ":has(",     "#$#",      "+js(",      "redirect=", "csp=",    "removeparam=/",
        "!#else\n",  "&&",       "!",         "to=",       ":style(", ":upward(",
        "match-case"};
    Buf base = {0};
    for (size_t i = 0; i < ARRAY_LEN(cases); i++)
        buf_printf(&base, "%s\n", cases[i].list);
    buf_puts(&base, S("news.co.uk##.a:style(b: c)\nnews.co.uk##+js(set, a, 1)\n/a(b|c)+/$script\n"
                      "*$removeparam=/^x/\n||a.com^$csp=a b\n!#if a && !(b || c)\nx\n!#endif\n"));
    buf_puts(&base, S("##.ad\nnews.co.uk,~a.b##.x[a=\"b\"]\nnews.*#@#.ad\n###a:not(.b)\n"));
    char* env   = getenv("FUZZ");
    int rounds  = env ? atoi(env) : 1500;
    bool closed = true;
    for (int r = 0; r < rounds; r++) {
        Buf b = {0};
        buf_puts(&b, buf_str(&base));
        for (u32 k = 1 + rnd(30); k--;) {
            size_t at = rnd((u32)b.n);
            if (rnd(3)) {
                const char* bit = PICK(parts);
                size_t n        = MIN(strlen(bit), b.n - at);
                memcpy(b.p + at, bit, n);
            } else
                b.p[at] = (char)rnd(256);
        }
        b.n -= rnd((u32)b.n);
        Filters* f = compile(buf_str(&b));
        FilterPage p;
        filters_page(f, str_c(PAGE), &p);
        filters_hide(f, NULL, HIDE_PLAIN, still_closed, &closed);
        filters_hide(f, &p, HIDE_PLAIN, still_closed, &closed);
        filters_hide(f, &p, HIDE_STYLE, style_closed, &closed);
        for (int k = 0; k < 6; k++) {
            const Case* c = &PICK(cases);
            filters_ask(f, &p, str_c(c->url), str_c(c->dest));
            Buf to = {0};
            filters_params(f, &p, S("https://a.com/?x=1&y"), S("document"), &to);
            buf_free(&to);
        }
        filters_free(f);
        buf_free(&b);
    }
    CHECK(closed);
    buf_free(&base);
    char* odd[] = {"", "/", "://", "http://", "https://@", "https://[::1]:80/", "https://a..b/",
                   "x"};
    for (size_t i = 0; i < ARRAY_LEN(odd); i++)
        CHECK(asked("||a^\n/q/w$domain=a", odd[i], odd[i], "image") == '-');
}

/**
 * Measure 100,000 rules of the kinds and in the proportions of the public lists.
 * @return (void)
 */
static void speed(void) {
    Buf b = {0};
    for (int i = 0; i < 100000; i++) {
        u32 a = rnd(1u << 22), c = rnd(1u << 22);
        if (i % 20 < 13)
            buf_printf(&b, "||x%x-%x.com^%s\n", a, i, i % 3 ? "" : "$third-party");
        else if (i % 20 < 15)
            buf_printf(&b, "/ads%x/*/track%x.$script,domain=s%x.com|t%x.org\n", a, c, a, c);
        else
            buf_printf(&b, "%s##.ad-%x-%x\n", i % 2 ? "" : "site.com,other.org", a, i);
    }
    f64 t0     = cpu_ms();
    Filters* f = filters_new();
    size_t n   = filters_add(f, buf_str(&b));
    filters_build(f);
    f64 t1 = cpu_ms();
    FilterPage p;
    filters_page(f, str_c(PAGE), &p);
    int hit = 0;
    for (int i = 0; i < 20000; i++)
        hit += filters_ask(f, &p,
                           i % 2 ? S("https://cdn.site.com/assets/js/main.min.js?v=20261225&x=1")
                                 : S("https://i.example.org/img/a/b/c/640x480/photo-12.jpg"),
                           S("script"));
    f64 us = (cpu_ms() - t1) / 20;
    printf("%zu rules: %.1f ms to read, %.2f us a request, %.1f MB\n", n, t1 - t0, us,
           (f64)filters_bytes(f) / 1048576);
    CHECK(n == 100000 && !hit);
#if !__has_feature(address_sanitizer)
    CHECK(t1 - t0 < 300);
    CHECK(us < 20);
#endif
    CHECK(filters_bytes(f) < 10u << 20);
    filters_free(f);
    buf_free(&b);
}

/**
 * Tell whether the only rule of a sheet names a selector.
 * @param s (Sheet*)
 * @param sel (const char*)
 * @return (bool)
 */
static bool sheet_has(Sheet* s, const char* sel) {
    Buf b    = {0};
    bool has = false;
    rule_text(sheet_rule(s, 0), &b);
    buf_putc(&b, 0);
    char* rest = b.p;
    if (strchr(rest, '{'))
        *strchr(rest, '{') = 0;
    for (char* one; (one = strsep(&rest, ","));)
        has |= str_eq(str_trim(str_c(one)), str_c(sel));
    buf_free(&b);
    return has;
}

#define AD S("https://px.adhost.example/i.gif")
#define NEWS S("https://news.co.uk/x")

/**
 * Check the files in the profile: found, titled, switched off, changed, replaced.
 * @param dir (const char*) of the profile
 * @return (void)
 */
static void files(const char* dir) {
    int n;
    char path[200];
    lists_all(&n);
    CHECK(!n && !lists_ask(NEWS, AD, S("image")) && !lists_site_sheet(NEWS));
    Sheet *one = lists_common_sheet(NEWS), *two = lists_common_sheet(S("https://other.org/"));
    CHECK(one && one == two);
    CHECK(!lists_accept("easylist.txt", S("<html>please log in</html>")));
    CHECK(
        lists_accept("easylist.txt", S("[Adblock Plus 2.0]\n! Title: Easy\n||adhost.example^\n"
                                       "##.ad\n##.ok:nonsense(\n##.ok:nonsense\nnews.co.uk##.own\n"
                                       "news.co.uk#@#.ad-slot\n")));
    snprintf(path, sizeof path, "%s/filters/zz my list.txt", dir);
    CHECK(file_write(path, S("@@||px.adhost.example^$domain=trusted.org\n")));
    const FilterList* l = lists_all(&n);
    CHECK(n == 2 && l[0].on && l[0].rules == 5 && l[1].rules == 1 && l[0].when > 1e12);
    if (n != 2)
        return;
    CHECK_STR(str_c(l[0].title), S("Easy"));
    CHECK_STR(str_c(l[1].title), S("zz my list"));
    CHECK(lists_ask(NEWS, AD, S("image")) == 1);
    CHECK(lists_ask(S("https://trusted.org/"), AD, S("image")) == -1);
    Sheet* common = lists_common_sheet(NEWS);
    one           = lists_site_sheet(NEWS);
    CHECK(common && one && one != common && lists_site_sheet(NEWS) == one);
    CHECK(sheet_has(common, ".adsbygoogle") && sheet_has(common, ".ad"));
    CHECK(!sheet_has(common, ".ok:nonsense") && !sheet_has(common, ".ad-slot"));
    CHECK(sheet_has(one, ".own") && !sheet_has(one, ".ad-slot"));
    CHECK(sheet_has(lists_site_sheet(S("https://other.org/")), ".ad-slot"));
    CHECK(block_wants(NEWS, AD, S("image")) && !block_wants(NEWS, AD, S("document")));
    CHECK(block_wants(NEWS, S("https://ad.doubleclick.net/x"), S("script")));
    lists_switch(S("easylist.txt"), false);
    l = lists_all(&n);
    CHECK(n == 2 && !l[0].on && l[0].rules == 5 && l[1].on && !lists_ask(NEWS, AD, S("image")));
    common = lists_common_sheet(NEWS);
    CHECK(sheet_has(common, ".ad-slot") && !sheet_has(common, ".ad") && !lists_site_sheet(NEWS));
    lists_free();
    lists_expect();
    lists_expect();
    l = lists_all(&n);
    CHECK(n == 2 && !l[0].on);
    lists_free();
    lists_expect();
    lists_free();
    lists_switch(S("easylist.txt"), true);
    CHECK(lists_ask(NEWS, AD, S("image")) == 1);
    CHECK(file_write(path, S("||second.example^\n||third.example^\n")));
    l = lists_all(&n);
    CHECK(n == 2 && l[1].rules == 2 && lists_ask(NEWS, S("https://second.example/"), S("")) == 1);
    os_remove(path);
    lists_all(&n);
    CHECK(n == 1);
}

/**
 * Check what a list has to look like before it takes the place of an old one.
 * @param dir (const char*) of the profile
 * @return (void)
 */
static void accepting(const char* dir) {
    char path[200];
    int n;
    CHECK(lists_accept("region-ja.txt",
                       S("![Adblock Plus 2.0]\r\n! Checksum: iUz1k+iZzNSjEMeioTvRwg\r\n"
                         "! Title: T\r\n\r\n||a.com^\r\n")));
    CHECK(
        !lists_accept("region-ja.txt", S("![Adblock Plus 2.0]\n! Checksum: iUz1k+iZzNSjEMeioTvRwg\n"
                                         "! Title: T\n||b.com^\n")));
    CHECK(!lists_accept("region-ja.txt", S("![Adblock Plus 2.0]\n! Title: T\n||a.com^\n")));
    CHECK(!lists_accept("region-ja.txt", S("! Checksum: ")));
    CHECK(lists_accept("ublock-filters.txt",
                       S("! Title: uBlock\nnews.co.uk##+js(trusted-set, a, 1)\n")));
    CHECK(!lists_accept("ublock-filters.txt", S("<!doctype html><title>404</title>! Title:")));
    CHECK(!lists_accept("ublock-filters.txt", S("")));
    const FilterList* l = lists_all(&n);
    CHECK(n == 3 && l[1].rules == 1 && l[2].rules == 1);
    snprintf(path, sizeof path, "%s/filters/region-ja.txt", dir);
    unlink(path);
    snprintf(path, sizeof path, "%s/filters/ublock-filters.txt", dir);
    unlink(path);
    lists_want(LIST_REGION, S("region-ja.txt"), true);
    CHECK(lists_wanted(lists_source_of(S("region-ja.txt"))) &&
          !lists_wanted(lists_source_of(S("region-tr.txt"))) &&
          !lists_wanted(lists_source_of(S("cookies-ublock.txt"))));
    lists_want(LIST_REGION, S("region-ja.txt"), false);
    CHECK(!lists_wanted(lists_source_of(S("region-ja.txt"))));
    lists_switch(S("region-ja.txt"), true);
}

/**
 * Check what a tab remembers of the requests refused on its page.
 * @return (void)
 */
static void counting(void) {
    app_open_initial(NULL, 0);
    Tab* t = win_open(app.wins.p[0], NEWS, true, -1);
    const BlockedHost* last;
    int n;
    CHECK(block_count(t, &last, &n) == 0 && n == 0);
    const PageHost* h = fake_host(t->page);
    CHECK(h->block(t, AD, S("image")) && h->block(t, S("https://b.adhost.example/"), S("")) &&
          h->block(t, AD, S("image")) && !h->block(t, S("https://fine.example/"), S("image")));
    CHECK(block_count(t, &last, &n) == 3 && n == 2 && last[0].n == 2);
    CHECK_STR(str_c(last[0].host), S("px.adhost.example"));
    CHECK_STR(str_c(last[1].host), S("b.adhost.example"));
    for (int i = 0; i < 40; i++) {
        char url[160];
        snprintf(url, sizeof url, "https://%d-%090d.adhost.example/", i, i);
        h->block(t, str_c(url), S("image"));
    }
    CHECK(block_count(t, &last, &n) == 43 && n == BLOCKED_HOSTS);
    CHECK(str_ends(str_c(last[0].host), S("39.adhost.example")) && last[0].n == 1);
    CHECK(h->common_sheet(t, NEWS) && !h->common_sheet(t, S("about:settings")));
}

/**
 * Check what is said about a line of a list that is not used.
 * @param line (const char*)
 * @param want (FilterFault)
 * @param part (const char*) the option that is named, or ""
 * @return (void)
 */
static void fault(const char* line, FilterFault want, const char* part) {
    Str got;
    CHECK(filter_fault(str_c(line), &got) == want);
    CHECK_STR(got, str_c(part));
}

/**
 * Every kind of mistake is told apart, and what counts is not called one.
 * @return (void)
 */
static void faults(void) {
    static const char* const fine[] = {"",
                                       "  ",
                                       "! remark",
                                       "# remark",
                                       "[Adblock Plus 2.0]",
                                       "ads.example",
                                       "||ads.example^",
                                       "||ads.example^$script,third-party",
                                       "@@||cdn.example^$domain=a.example",
                                       "a.example##.banner",
                                       "##.banner",
                                       "a.example#@#.banner",
                                       "a.example##.card:has-text(Ad)",
                                       "/ads?[0-9]+/$image",
                                       "a.example##.x:style(color: red)",
                                       "*$script,domain=a.example"};
    for (size_t i = 0; i < ARRAY_LEN(fine); i++)
        fault(fine[i], FAULT_NONE, "");
    fault("||ads.example^$script,nonsense", FAULT_OPTION, "nonsense");
    fault("||ads.example^$domain=", FAULT_OPTION, "domain=");
    fault("@@||ads.example^$foo=bar,script", FAULT_OPTION, "foo=bar");
    fault("ab", FAULT_SHORT, "");
    fault("*$script", FAULT_SHORT, "");
    fault("/ads(/", FAULT_REGEX, "");
    fault("block this please", FAULT_SPACE, "");
    fault("a.example##.x[", FAULT_SELECTOR, "");
    fault("a.example##.ok:nonsense", FAULT_SELECTOR, "");
    fault("##.card:has-text(Ad)", FAULT_SITE, "");
    fault("a.example##^script", FAULT_KIND, "");
    fault("a.example#%#alert(1)", FAULT_KIND, "");
    fault("a.example##+js(no-such-thing)", FAULT_KIND, "");
}

/**
 * Rules of the user's own count at once, stay after a new start, and go when the field is empty.
 * @param dir (const char*) of the profile
 * @return (void)
 */
static void own_rules(const char* dir) {
    int n;
    char path[200];
    snprintf(path, sizeof path, "%s/filters/" OWN_RULES, dir);
    CHECK(!lists_ask(NEWS, AD, S("image")));
    CHECK(lists_write_own(S("||adhost.example^\nnot a rule")) && os_exists(path));
    CHECK(lists_ask(NEWS, AD, S("image")) == 1);
    lists_free();
    CHECK(lists_ask(NEWS, AD, S("image")) == 1);
    CHECK(lists_all(&n)->rules == 1 && n == 1);
    CHECK(lists_write_own(S("")) && !os_exists(path) && lists_write_own(S("")));
    CHECK(!lists_ask(NEWS, AD, S("image")));
}

/**
 * Run all checks with a profile of their own.
 * @return (int)
 */
int main(void) {
    rules();
    changing();
    cosmetics();
    special();
    faults();
    refuses();
    real_lists();
    index_agrees();
    hostile();
    speed();
    ScratchPath dir;
    bool busy;
    if (!scratch_new(dir, "cbfilters"))
        return 1;
    CHECK(app_init(dir, false, &busy));
    own_rules(dir);
    files(dir);
    accepting(dir);
    counting();
    app_free();
    scratch_free(dir);
    TEST_DONE();
}
