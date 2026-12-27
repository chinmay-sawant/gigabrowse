#define FAKE_ENGINE_NO_MAIN
#include "../scratch.h"
#include "fake_engine.c"
#include "../../src/shell/pages_priv.h"
#include "../../src/shell/window_priv.h"
#include "../test.h"
#include <time.h>

/**
 * Replace all rules by none.
 * @return (void)
 */
static void clear_rules(void) {
    while (app.prof.set.rules.n)
        link_rule_remove(0);
}

/**
 * Add a rule at the end of the list, as the page about links would.
 * @param typed (const char*) what it is about, as a person types it
 * @param from (const char*)
 * @param place (u8)
 * @param space (int)
 * @return (bool)
 */
static bool rule(const char* typed, const char* from, u8 place, int space) {
    Buf what = {0};
    bool ok  = !*typed || link_pattern(str_c(typed), &what);
    buf_putc(&what, 0);
    LinkRule r = {what.p, (char*)from, (char*)(*from ? "Some Program" : ""), place, space};
    ok         = ok && link_rule_put(-1, &r);
    for (int i = 0; ok && i + 1 < (int)app.prof.set.rules.n; i++)
        link_rule_move(i, 1);
    buf_free(&what);
    return ok;
}

/**
 * Tell whether a rule typed as `typed` is about an address.
 * @param typed (const char*)
 * @param url (const char*)
 * @return (bool)
 */
static bool fits(const char* typed, const char* url) {
    Buf what = {0};
    Url u;
    CHECK(link_pattern(str_c(typed), &what));
    CHECK(url_parse(str_c(url), NULL, &u));
    bool yes = link_matches(buf_str(&what), &u);
    buf_free(&what);
    url_free(&u);
    return yes;
}

/**
 * Check what patterns are about.
 * @return (void)
 */
static void patterns(void) {
    static const struct {
        const char *typed, *url;
        bool want;
    } cases[] = {
        {"github.com", "https://github.com/", true},
        {"github.com", "http://github.com/a/b?c#d", true},
        {"GitHub.com", "https://www.GITHUB.com/x", true},
        {"https://www.github.com/", "https://gist.github.com/x", true},
        {"*.github.com", "https://github.com/", true},
        {"github.com", "https://github.com./x", true},
        {"github.com", "https://github.com:8443/x", true},
        {"github.com:8443", "https://github.com:8443/x", true},
        {"github.com:8443", "https://github.com/x", false},
        {"github.com:443", "https://github.com/x", true},
        {"github.com:443", "http://github.com/x", false},
        {"https://github.com:443", "https://github.com/x", true},
        {"github.com", "https://notgithub.com/", false},
        {"github.com", "https://github.com.evil.example/", false},
        {"github.com", "https://evil.example/github.com", false},
        {"github.com", "https://github.com@evil.example/", false},
        {"github.com", "https://github.com:pw@evil.example/", false},
        {"github.com", "https://evil.example/?u=https://github.com/", false},
        {"github.com", "https://evil.example/#github.com", false},
        {"github.com", "https://evil.example\\@github.com/", false},
        {"github.com", "https://user@github.com/", true},
        {"github.com", "https://githu\xC4\xB1.com/", false},
        {"github.com", "https://\xD0\xB3ithub.com/", false},
        {"m\xC3\xBCnchen.example", "https://xn--mnchen-3ya.example/", true},
        {"m\xC3\xBCnchen.example", "https://munchen.example/", false},
        {"github.com/acme", "https://github.com/acme", true},
        {"github.com/acme", "https://github.com/acme/x", true},
        {"github.com/acme", "https://github.com/ACME?tab=1", true},
        {"github.com/acme", "https://github.com/acme2", false},
        {"github.com/acme/*", "https://github.com/acme/x", true},
        {"github.com/acme", "https://github.com/other/../acme/x", true},
        {"github.com/acme", "https://github.com/acme/../other", false},
        {"github.com/a?tab=1", "https://github.com/a?tab=12", true},
        {"localhost:3000", "http://localhost:3000/x", true},
        {"localhost:3000", "http://localhost:3001/x", false},
        {"localhost", "http://localhost:3001/x", true},
        {"127.0.0.1", "http://127.1/", true},
        {"127.0.0.1", "http://2130706433/", true},
        {"[::1]:80", "http://[::1]/", true},
        {"[::1]", "http://[0:0::1]:9/", true},
        {"[::1]:81", "http://[::1]/", false},
        {"*invoice", "https://shop.example/INVOICE/7", true},
        {"invoice", "https://shop.example/a?b=invoice", true},
        {"invoice", "https://invoice.example/", true},
        {"invoice", "https://shop.example/#invoice", true},
        {"invoice", "https://invoice@shop.example/", false},
        {"invoice", "https://x:invoice@shop.example/", false},
        {"invoice", "file:///tmp/invoice", false},
        {"http://intranet/", "https://intranet/x", true},
        {"http://intranet/", "https://other.example/intranet/x", false},
        {"two words", "https://shop.example/two%20words", true},
        {"github.com", "file://github.com/x", false},
        {"github.com", "data:text/html,github.com", false},
        {"github.com", "ftp://github.com/x", false},
    };

    for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
        bool got = fits(cases[i].typed, cases[i].url);
        if (got != cases[i].want)
            fprintf(stderr, "%s on %s: %d\n", cases[i].typed, cases[i].url, got);
        CHECK(got == cases[i].want);
    }
}

/**
 * Check that what is no site and no part of an address makes no pattern, and how patterns read.
 * @return (void)
 */
static void typing(void) {
    static const char* const bad[]     = {"",
                                          " ",
                                          "*",
                                          "javascript:alert(1)",
                                          "file:///x",
                                          "about:links",
                                          "data:text/html,x",
                                          "http://",
                                          "a\nb.com",
                                          "http://a b.com/"};
    static const char* const said[][2] = {{"https://www.github.com/", "github.com"},
                                          {"github.com/acme/", "github.com/acme/"},
                                          {"localhost:3000", "localhost:3000"},
                                          {"http://intranet/", "http://intranet"},
                                          {"http://intranet/a", "http://intranet/a"},
                                          {"two words", "\xE2\x80\x9Ctwo words\xE2\x80\x9D"}};
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        Buf b  = {0};
        bool y = link_pattern(str_c(bad[i]), &b);
        if (y)
            fprintf(stderr, "taken: %s as " STR_FMT "\n", bad[i], STR_ARG(buf_str(&b)));
        CHECK(!y);
        buf_free(&b);
    }
    for (size_t i = 0; i < ARRAY_LEN(said); i++) {
        Buf b = {0}, t = {0}, again = {0};
        CHECK(link_pattern(str_c(said[i][0]), &b));
        link_pattern_text(buf_str(&b), &t);
        CHECK_STR(buf_str(&t), str_c(said[i][1]));
        if (b.p[0] != '*') {
            CHECK(link_pattern(buf_str(&t), &again));
            CHECK_STR(buf_str(&again), buf_str(&b));
        }
        buf_free(&b);
        buf_free(&t);
        buf_free(&again);
    }
    Buf longer = {0}, b = {0};
    for (int i = 0; i < 400; i++)
        buf_putc(&longer, 'a');
    CHECK(!link_pattern(buf_str(&longer), &b));
    buf_free(&longer);
    buf_free(&b);
}

/**
 * Check that a part reads and is changed as it was typed, and that the settings file keeps the
 * longest patterns that are taken.
 * @return (void)
 */
static void whole(void) {
    static const char* const parts[] = {"two words", "a%2Fb",     "100%",
                                        "%41",       "m\xC3\xBC", "%0A",
                                        "%E9t",      "%",         "\xF0\x9F\x98\x80 %C3"};
    for (size_t i = 0; i < ARRAY_LEN(parts); i++) {
        Buf b = {0}, t = {0};
        CHECK(link_pattern(str_c(parts[i]), &b));
        link_part_text(buf_str(&b), &t);
        CHECK_STR(buf_str(&t), str_c(parts[i]));
        buf_free(&b);
        buf_free(&t);
    }
    int taken = 0;
    for (int kind = 0; kind < 3; kind++)
        for (int n = 90; n < 320; n++) {
            Buf typed = {0}, b = {0};
            buf_puts(&typed, kind ? S("a.example/") : S(""));
            for (int i = 0; i < n; i++)
                buf_puts(&typed, kind == 1 ? S("x") : S("\xC3\xA9"));
            if (link_pattern(buf_str(&typed), &b)) {
                Settings s = {0};
                link_load(&s, (Str[3]){S("link"), buf_str(&b), S("quick 0")});
                CHECK(s.rules.n == 1 && str_eq(str_c(s.rules.p[0].what), buf_str(&b)));
                link_rules_free(&s.rules);
                taken++;
            }
            buf_free(&typed);
            buf_free(&b);
        }
    CHECK(taken > 200);
}

/**
 * Check that the first rule that fits counts, by address and by program, and Undo.
 * @return (void)
 */
static void order(void) {
    const Str mail = S("com.apple.mail"), none = S("");
    CHECK(link_goal(S("https://a.example/"), none).place == LINK_WINDOW);
    app.prof.set.links = LINK_QUICK;
    CHECK(link_goal(S("https://a.example/"), none).place == LINK_QUICK);
    CHECK(rule("a.example/work", "", LINK_TAB, 0) && rule("a.example", "", LINK_WINDOW, 0));
    CHECK(rule("", "com.apple.Mail", LINK_SPACE, 0));
    CHECK(!rule("", "", LINK_QUICK, 0));
    LinkGoal g = link_goal(S("https://a.example/work/1"), mail);
    CHECK(g.place == LINK_TAB && g.rule == 0);
    g = link_goal(S("https://a.example/x"), mail);
    CHECK(g.place == LINK_WINDOW && g.rule == 1);
    g = link_goal(S("https://b.example/x"), mail);
    CHECK(g.place == LINK_SPACE && g.rule == 2);
    g = link_goal(S("https://b.example/x"), S("com.apple.mail.evil"));
    CHECK(g.place == LINK_QUICK && g.rule == -1);
    link_rule_move(1, -1);
    CHECK(link_goal(S("https://a.example/work/1"), none).place == LINK_WINDOW);
    link_undo();
    CHECK(link_goal(S("https://a.example/work/1"), none).place == LINK_TAB);
    link_rule_remove(0);
    CHECK(app.prof.set.rules.n == 2);
    link_undo();
    CHECK(app.prof.set.rules.n == 3 && !strcmp(app.prof.set.rules.p[0].what, "a.example/work"));
    link_rule_move(0, -1);
    link_rule_move(2, 1);
    link_rule_remove(9);
    link_rule_remove(-1);
    CHECK(app.prof.set.rules.n == 3);
    CHECK(rule("a.example/work", "", LINK_QUICK, 0));
    CHECK(app.prof.set.rules.n == 3);
    app.prof.set.links = LINK_WINDOW;
    clear_rules();
}

/**
 * Check that a lot of rules and a very long address take no time worth a mention.
 * @return (void)
 */
static void many(void) {
    char z[40];
    for (int i = 0; i < LINK_RULES + 5; i++) {
        snprintf(z, sizeof z, "part%d", i);
        CHECK(rule(z, "", LINK_QUICK, 0) == (i < LINK_RULES));
    }
    Buf url = {0}, out = {0};
    buf_puts(&url, S("https://long.example/"));
    while (url.n < 900000)
        buf_puts(&url, S("par%20t"));
    f64 t = (f64)clock();
    for (int i = 0; i < 20; i++)
        CHECK(link_goal(buf_str(&url), S("")).rule == -1);
    f64 ms = ((f64)clock() - t) / (CLOCKS_PER_SEC / 1000) / 20;
    printf("a link of 900 KB against %d rules: %.2f ms\n", LINK_RULES, ms);
    t = (f64)clock();
    for (int i = 0; i < 2000; i++)
        link_goal(S("https://news.example/2026/some/story?id=5"), S("com.apple.mail"));
    printf("a common link: %.3f ms\n", ((f64)clock() - t) / (CLOCKS_PER_SEC / 1000) / 2000);
    CHECK(link_allowed(buf_str(&url), &out));
    while (url.n <= LINK_LONGEST)
        buf_putc(&url, 'a');
    CHECK(!link_allowed(buf_str(&url), &out));
    buf_free(&url);
    buf_free(&out);
    clear_rules();
}

/**
 * Check which addresses other programs can have opened at all.
 * @return (void)
 */
static void allowed(void) {
    static const char* const no[] = {"about:settings",
                                     "about:links?t=0&all=quick",
                                     "ABOUT:blank",
                                     " about:settings",
                                     "a\tbout:settings",
                                     "javascript:alert(1)",
                                     "java\nscript:alert(1)",
                                     "data:text/html,<script>1</script>",
                                     "blob:https://a.example/1",
                                     "view-source:https://a.example/",
                                     "ftp://a.example/",
                                     "mailto:a@a.example",
                                     "https://",
                                     "https://a b/",
                                     "x",
                                     ""};
    for (size_t i = 0; i < ARRAY_LEN(no); i++) {
        Buf b = {0};
        CHECK(!link_allowed(str_c(no[i]), &b) && !b.n);
        link_arrived(str_c(no[i]), S(""));
        buf_free(&b);
    }
    Buf b = {0};
    CHECK(link_allowed(S(" HTTPS://\xD0\xB3ithub.com:443/a/../b "), &b));
    CHECK_STR(buf_str(&b), S("https://xn--ithub-mwe.com/b"));
    buf_free(&b);
    b = (Buf){0};
    CHECK(link_allowed(S("file:///tmp/a.html"), &b));
    buf_free(&b);
}

/**
 * Check that rules last in the settings file, and that damaged lines do no harm.
 * @param dir (const char*) of the profile
 * @return (void)
 */
static void lasting(const char* dir) {
    CHECK(rule("github.com/acme", "", LINK_SPACE, 1));
    CHECK(rule("http://intranet/", "", LINK_TAB, 0));
    CHECK(rule("two words", "com.apple.mail", LINK_QUICK, 0) && rule("", "org.chat", LINK_TAB, 0));
    app.prof.set.links = LINK_QUICK;
    CHECK(!quick_key_set(S("control option b")));
    profile_save_settings(&app.prof);
    ScratchPath copy;
    char from[sizeof copy + 20], to[sizeof copy + 20];
    Buf text = {0};
    snprintf(from, sizeof from, "%s/settings", dir);
    CHECK(scratch_new(copy, "test_links_copy"));
    snprintf(to, sizeof to, "%s/settings", copy);
    CHECK(file_read(from, &text) && file_write(to, buf_str(&text)));
    buf_free(&text);
    Profile p = {0};
    bool busy;
    CHECK(profile_open(&p, copy, &busy));
    CHECK(p.set.links == LINK_QUICK && !strcmp(p.set.quick_key, "ctrl+alt+b"));
    CHECK(p.set.rules.n == 4);
    for (size_t i = 0; i < p.set.rules.n && i < app.prof.set.rules.n; i++) {
        const LinkRule *a = &app.prof.set.rules.p[i], *b = &p.set.rules.p[i];
        CHECK(!strcmp(a->what, b->what) && !strcmp(a->from, b->from) && a->place == b->place);
        CHECK(!strcmp(a->program, b->program) && a->space == b->space);
    }
    static const char* const lines[][2] = {
        {"", "window 0"},        {"a.example/", ""},          {"a.example/", "nowhere 0"},
        {"\x01\xFF", "quick 0"}, {"javascript:x", "quick 0"}, {"*", "quick 0 x"},
        {"", "quick 0  Name"}};
    for (size_t i = 0; i < ARRAY_LEN(lines); i++)
        link_load(&p.set, (Str[3]){S("link"), str_c(lines[i][0]), str_c(lines[i][1])});
    CHECK(p.set.rules.n == 4);
    link_load(&p.set, (Str[3]){S("link"), S("a.example/"), S("space 999999999999")});
    link_load(&p.set, (Str[3]){S("link"), S("b.example/"), S("space")});
    link_load(&p.set, (Str[3]){S("link"), S("c.example/"), S("space 8")});
    CHECK(p.set.rules.n == 7 && !p.set.rules.p[4].space && !p.set.rules.p[5].space);
    profile_close(&p);
    CHECK(scratch_free(copy));
    CHECK(rule("d.example", "", LINK_SPACE, 8));
    CHECK(link_goal(S("https://d.example/"), S("")).space < space_count());
    app.prof.set.links = LINK_WINDOW;
    quick_key_set(S(""));
    clear_rules();
}

/**
 * Tell whether the page of the shown tab contains a text.
 * @param w (Win*)
 * @param s (const char*)
 * @return (bool)
 */
static bool shows(Win* w, const char* s) {
    return str_find(fake_html(win_tab(w)->page), str_c(s)) >= 0;
}

/**
 * Follow a link of the page about links, or send one of its forms.
 * @param w (Win*)
 * @param ask (const char*) the part of the address after the proof that it is one of our pages
 * @return (void)
 */
static void ask(Win* w, const char* ask) {
    Buf b = {0};
    buf_puts(&b, S("about:links?t="));
    buf_puts(&b, page_nonce());
    buf_puts(&b, str_c(ask));
    win_navigate(w, buf_str(&b));
    buf_free(&b);
}

/**
 * Check the page about links: rules made, refused, changed, tested and taken back.
 * @param w (Win*)
 * @return (void)
 */
static void page(Win* w) {
    win_command(w, CMD_LINKS);
    CHECK(shows(w, "Links From Other Programs") && shows(w, "Where would this link go?"));
    ask(w, "&what=GitHub.com&from=&to=quick");
    CHECK(app.prof.set.rules.n == 1 && shows(w, ">github.com<") && shows(w, "Undo"));
    ask(w, "&what=&from=com.apple.mail+Mail&to=window");
    CHECK(app.prof.set.rules.n == 2 && shows(w, "From Mail"));
    ask(w, "&what=&from=&to=quick");
    CHECK(app.prof.set.rules.n == 2 && shows(w, "Write a site, or choose a program."));
    ask(w, "&what=javascript:alert(1)&from=&to=quick");
    CHECK(app.prof.set.rules.n == 2 && shows(w, "This is not a site"));
    ask(w, "&what=%22%3E%3Cimg+src=x%3E&from=&to=quick");
    CHECK(app.prof.set.rules.n == 3 && !shows(w, "<img src=x"));
    ask(w, "&undo=1");
    CHECK(app.prof.set.rules.n == 2);
    ask(w, "&try=https://gist.github.com/1&from=");
    CHECK(shows(w, "Quick Window</b>, by rule 2"));
    ask(w, "&try=gist.github.com:80&from=");
    CHECK(shows(w, "Quick Window</b>, by rule 2"));
    ask(w, "&try=https://other.example/&from=com.apple.mail+Mail");
    CHECK(shows(w, "Last Window</b>, by rule 1"));
    ask(w, "&try=about:settings&from=");
    CHECK(shows(w, "Nowhere: other programs"));
    ask(w, "&edit=1");
    CHECK(shows(w, "Save"));
    ask(w, "&what=github.com/acme&from=&to=tab&at=1");
    CHECK(app.prof.set.rules.n == 2 && app.prof.set.rules.p[1].place == LINK_TAB);
    ask(w, "&up=1");
    CHECK(!strcmp(app.prof.set.rules.p[0].what, "github.com/acme"));
    ask(w, "&remove=0");
    CHECK(app.prof.set.rules.n == 1);
    ask(w, "&all=quick");
    CHECK(app.prof.set.links == LINK_QUICK);
    ask(w, "&all=window");
    ask(w, "&key=x");
    CHECK(!*app.prof.set.quick_key && shows(w, "no longer write"));
    ask(w, "&key=alt%2Bspace");
    CHECK(!strcmp(app.prof.set.quick_key, "alt+space"));
    ask(w, "&key=");
    CHECK(!*app.prof.set.quick_key);
    win_navigate(w, S("about:links?t=0&all=quick"));
    CHECK(app.prof.set.links == LINK_WINDOW);
    win_navigate(w, S("about:links?t=0&what=evil.example&from=&to=quick"));
    CHECK(app.prof.set.rules.n == 1);
    clear_rules();
}

/**
 * Check that the page about links follows changes made elsewhere: its links have the numbers of
 * rules, and "Remove" must not take another one.
 * @param w (Win*)
 * @return (void)
 */
static void page_follows(Win* w) {
    CHECK(rule("first.example", "", LINK_QUICK, 0));
    win_command(w, CMD_LINKS);
    app_pump(1);
    CHECK(shows(w, "first.example") && !shows(w, "second.example"));
    link_site_place(w, S("https://second.example/"), LINK_QUICK, 0);
    app_pump(1);
    CHECK(shows(w, "second.example"));
    toast_undo(w);
    app_pump(1);
    CHECK(shows(w, "first.example") && !shows(w, "second.example"));
    ask(w, "&remove=0");
    app_pump(1);
    CHECK(shows(w, "The rules have changed."));
    clear_rules();
}

/**
 * Check the rules that the card about a site and the menu of a tab make.
 * @param w (Win*)
 * @return (void)
 */
static void one_site(Win* w) {
    Str url = S("https://www.Shop.example/cart?x=1");
    link_site_place(w, url, LINK_QUICK, 0);
    CHECK(app.prof.set.rules.n == 1 && !strcmp(app.prof.set.rules.p[0].what, "shop.example/"));
    CHECK(w->toast.undo == UNDO_LINKS);
    CHECK(link_goal(S("https://pay.shop.example/"), S("x")).place == LINK_QUICK);
    link_site_place(w, url, LINK_SPACE, 0);
    CHECK(app.prof.set.rules.n == 1 && link_opens_in(url, 0) && !link_opens_in(url, 1));
    toast_undo(w);
    CHECK(link_goal(url, S("")).place == LINK_QUICK);
    link_site_usual(w, url);
    CHECK(!app.prof.set.rules.n);
    link_site_usual(w, url);
    link_site_place(w, S("about:settings"), LINK_QUICK, 0);
    link_site_place(w, S("file:///x"), LINK_QUICK, 0);
    link_site_place(w, S("data:text/html,x"), LINK_QUICK, 0);
    CHECK(!app.prof.set.rules.n);
}

/**
 * Check that rules follow the spaces when one of them goes.
 * @return (void)
 */
static void spaces(void) {
    while (space_count() < 3)
        vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Another")), .color = 0});
    CHECK(rule("one.example", "", LINK_SPACE, 1) && rule("two.example", "", LINK_SPACE, 2));
    link_space_gone(1, 0);
    LinkGoal a = link_goal(S("https://one.example/"), S("")),
             b = link_goal(S("https://two.example/"), S(""));
    CHECK(a.place == LINK_SPACE && a.space == 0 && b.space == 1);
    clear_rules();
    while (app.prof.set.spaces.n)
        free(vec_pop(&app.prof.set.spaces).name);
}

/**
 * Give damaged and random texts to everything that reads one.
 * @return (void)
 */
static void anything(void) {
    static const char bits[] = "ab.:/?#[]@*%\\ \t\n\x01\xC3\xA9\xFF-+0123httpsfiledata";
    u32 s                    = 7;
    for (int i = 0; i < 60000; i++) {
        char z[40];
        size_t n = 0;
        for (size_t want = s % 39; n < want; n++) {
            s    = s * 1103515245u + 12345u;
            z[n] = bits[(s >> 9) % (sizeof bits - 1)];
        }
        s     = s * 1103515245u + 12345u;
        Str t = str_n(z, n);
        Buf p = {0}, q = {0}, text = {0};
        if (link_pattern(t, &p)) {
            Url u;
            bool known = url_parse(S("https://ab.example/x?y"), NULL, &u);
            if (known) {
                link_matches(buf_str(&p), &u);
                url_free(&u);
            }
            if (*p.p != '*')
                buf_puts(&text, S("http://"));
            buf_puts(&text, buf_str(&p));
            bool again = link_pattern(buf_str(&text), &q);
            text.n     = 0;
            if (!again || !str_eq(buf_str(&p), buf_str(&q)))
                fprintf(stderr, "not stable: " STR_FMT "\n", STR_ARG(buf_str(&p)));
            CHECK(again && str_eq(buf_str(&p), buf_str(&q)));
            link_pattern_text(buf_str(&p), &text);
        }
        link_load(&app.prof.set, (Str[3]){S("link"), t, S("quick 0")});
        QuickKey k;
        quick_key_read(t, &k);
        buf_free(&p);
        buf_free(&q);
        buf_free(&text);
    }
    clear_rules();
}

/**
 * Test the rules for links.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    bool busy;
    CHECK(scratch_new(dir, "test_links") && app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    patterns();
    typing();
    whole();
    order();
    many();
    allowed();
    lasting(dir);
    page(w);
    page_follows(w);
    one_site(w);
    spaces();
    anything();
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
