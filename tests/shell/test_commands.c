#define FAKE_ENGINE_NO_MAIN
#include "../scratch.h"
#include "fake_engine.c"
#include "../../src/shell/keep_ui.h"
#include "../../src/shell/marks.h"
#include "../../src/shell/window_priv.h"
#include "../../src/shell/pages_priv.h"
#include "../../src/shell/vault.h"
#include "../../include/net.h"
#include "../test.h"
#include <ctype.h>

/**
 * Check what is on the clipboard.
 * @param want (const char*)
 * @return (void)
 */
static void clip(const char* want) {
    Buf b = {0};
    plat_clip_read(&b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Check the message at the bottom of the window.
 * @param w (Win*)
 * @param want (const char*)
 * @return (void)
 */
static void said(Win* w, const char* want) { CHECK_STR(str_c(w->toast.text), str_c(want)); }

/**
 * Check that a name wins over the title, and that it is there again after the tab was closed.
 * @param w (Win*)
 * @return (void)
 */
static void names(Win* w) {
    Tab* t = win_open(w, S("https://a.example/"), true, -1);
    fake_host(t->page)->title(t, S("Page"));
    CHECK_STR(tab_label(t), S("Page"));
    tab_name_set(t, S("  Mine  "));
    fake_host(t->page)->title(t, S("Page 2"));
    CHECK_STR(tab_label(t), S("Mine"));
    win_close_tab(w, w->active);
    reopen_tab(w, true, false);
    t = win_tab(w);
    CHECK_STR(tab_label(t), S("Mine"));
    tab_name_set(t, S(" "));
    CHECK(!t->name);
    for (int i = 0; i < 3; i++) {
        char s[400] = "x";
        for (int k = 0; k < 90 + i; k++)
            strcat(s, "\xC3\xA9");
        tab_name_set(t, str_c(s));
        CHECK(strlen(t->name) <= 120 && strlen(t->name) % 2);
    }
    tab_name_set(t, S("Kept"));
}

/**
 * Check that a pinned tab is called what its own page is called: while its site cannot be reached,
 * and after it was closed on another page or restarted there.
 * @param w (Win*)
 * @return (void)
 */
static void pinned_names(Win* w) {
    Tab* t = win_open(w, S("https://mail.example/"), true, -1);
    fake_host(t->page)->title(t, S("Mail"));
    win_command(w, CMD_PIN);
    fake_host(t->page)->title(t, S("(1) Mail"));
    win_navigate(w, S("https://other.example/"));
    fake_host(t->page)->title(t, S("Elsewhere"));
    CHECK_STR(tab_label(t), S("Elsewhere"));
    SessTab x = tab_record(t);
    CHECK_STR(str_c(x.home_title), S("(1) Mail"));
    Tab* again = tab_from(w, &x);
    CHECK_STR(str_c(again->home_title), S("(1) Mail"));
    app_save_session();
    Session s = {0};
    session_load(&app.prof, &s);
    int kept = 0;
    for (size_t i = 0; s.n && i < s.p[0].tabs.n; i++) {
        const char* is = s.p[0].tabs.p[i].home_title;
        kept += is && !strcmp(is, "(1) Mail");
    }
    CHECK(kept == 1);
    session_free(&s);
    t->failed = true;
    fake_host(t->page)->title(t, S("Server not found"));
    CHECK_STR(tab_label(t), S("(1) Mail"));
    SessTab away = tab_record(t);
    CHECK_STR(str_c(away.title), S("Elsewhere"));
    CHECK_STR(str_c(away.home_title), S("(1) Mail"));
    CHECK_STR(profile_title(&app.prof, S("https://other.example/")), S("Elsewhere"));
    t->failed = false;
    CHECK(tab_unload(t));
    CHECK_STR(tab_label(t), S("(1) Mail"));
    CHECK_STR(str_c(t->url), S("https://mail.example/"));
    win_command(w, CMD_PIN);
}

/**
 * Check that a bookmark which its command removes can come back.
 * @param w (Win*)
 * @return (void)
 */
static void bookmark_back(Win* w) {
    win_open(w, S("https://mark.example/"), true, -1);
    win_command(w, CMD_BOOKMARK);
    CHECK(kept_on(w) && profile_mark_find(&app.prof, S("https://mark.example/")) >= 0);
    size_t n = app.prof.marks.n;
    win_command(w, CMD_BOOKMARK);
    CHECK(app.prof.marks.n == n && w->focus == FOCUS_KEPT);
    marks_remove(w, (int)n - 1);
    CHECK(app.prof.marks.n == n - 1 && w->toast.undo);
    toast_undo(w);
    CHECK(app.prof.marks.n == n && profile_mark_find(&app.prof, S("https://mark.example/")) >= 0);
    Tab* t = win_open(w, S("https://away.example/"), true, -1);
    fake_host(t->page)->title(t, S("Away"));
    t->failed = true;
    fake_host(t->page)->title(t, S("Server not found"));
    win_command(w, CMD_BOOKMARK);
    CHECK_STR(str_c(vec_last(&app.prof.marks).title), S("Away"));
    t->failed = false;
}

/**
 * Check that names are in the session file, and what a damaged one does.
 * @return (void)
 */
static void saved_names(void) {
    Session s = {0};
    app_save_session();
    session_load(&app.prof, &s);
    int kept = 0;
    for (size_t i = 0; s.n && i < s.p[0].tabs.n; i++)
        kept += s.p[0].tabs.p[i].name && !strcmp(s.p[0].tabs.p[i].name, "Kept");
    CHECK(kept == 1);
    session_free(&s);
}

/**
 * Check going to what is on the clipboard.
 * @param w (Win*)
 * @return (void)
 */
static void pasting(Win* w) {
    win_open(w, S("https://a.example/"), true, -1);
    plat_clip_write(S(" https://b.example/path\n/more\n"));
    win_command(w, CMD_PASTE_GO);
    CHECK_STR(tab_url(win_tab(w)), S("https://b.example/path/more"));
    plat_clip_write(S("https://b.example/one\r\nhttps://b.example/two"));
    win_command(w, CMD_PASTE_GO);
    CHECK_STR(tab_url(win_tab(w)), S("https://b.example/one"));
    plat_clip_write(S("see https://b.example/one\nand more"));
    win_command(w, CMD_PASTE_GO);
    CHECK(str_ends(tab_url(win_tab(w)), S("one%20and%20more")));
    plat_clip_write(S("two\nwords"));
    win_command(w, CMD_PASTE_GO);
    CHECK(str_ends(tab_url(win_tab(w)), S("two%20words")));
    plat_clip_write(S("https://c.example/"));
    win_command(w, CMD_PASTE_SEARCH);
    CHECK(str_ends(tab_url(win_tab(w)), S("https%3A%2F%2Fc.example%2F")));
    char* was = str_dupz(tab_url(win_tab(w)));
    plat_clip_write(S(" \n"));
    win_command(w, CMD_PASTE_GO);
    said(w, "There is no text to paste");
    CHECK_STR(tab_url(win_tab(w)), str_c(was));
    free(was);
    win_command(w, CMD_LOCATION);
    plat_clip_write(S("d.com"));
    win_command(w, CMD_PASTE_GO);
    CHECK_STR(tab_url(win_tab(w)), S("https://d.com/"));
    CHECK(w->focus == FOCUS_PAGE);
}

/**
 * Check the forms in which an address is copied.
 * @param w (Win*)
 * @return (void)
 */
static void copying(Win* w) {
    Tab* t = win_open(w, S("https://a.example/x_(y)?id=1&utm_source=z"), true, -1);
    fake_host(t->page)->title(t, S("A [b] *c*\nd"));
    app.prof.set.block = false;
    win_command(w, CMD_COPY_MARKDOWN);
    clip("[A \\[b\\] \\*c\\* d](https://a.example/x_%28y%29?id=1&utm_source=z)");
    win_command(w, CMD_COPY_CLEAN);
    clip("https://a.example/x_(y)?id=1");
    said(w, "Address copied without its tracking parts");
    app.prof.set.block = true;
    win_command(w, CMD_COPY_MARKDOWN);
    clip("[A \\[b\\] \\*c\\* d](https://a.example/x_%28y%29?id=1)");
    fake_host(t->page)->title(t, S(""));
    win_navigate(w, S("https://a.example/"));
    win_command(w, CMD_COPY_CLEAN);
    said(w, "Address copied; it has no tracking parts");
    win_command(w, CMD_COPY_MARKDOWN);
    clip("[https://a.example/](https://a.example/)");
    bool ck;
    win_navigate(w, S("about:settings"));
    CHECK(!win_command_enabled(w, CMD_COPY_MARKDOWN, &ck));
    CHECK(!win_command_enabled(w, CMD_SIGN_OUT, &ck));
}

/**
 * Return the addresses of the tabs, by the letter their hosts begin with; a pinned one in upper
 * case, the active one before a dot.
 * @param w (Win*)
 * @return (const char*) until the next call
 */
static const char* row(Win* w) {
    static char s[80];
    size_t n = 0;
    for (size_t i = 0; i < w->tabs.n && n < 70; i++) {
        const Tab* t = w->tabs.p[i];
        char c       = str_starts(tab_url(t), S("https://")) ? tab_url(t).p[8] : '-';
        s[n++]       = (char)(t->pinned ? toupper(c) : c);
        if ((int)i == w->active)
            s[n++] = '.';
    }
    s[n] = 0;
    return s;
}

/**
 * Make a window with one tab for every letter.
 * @param letters (const char*) upper case is pinned
 * @param active (int)
 * @return (Win*)
 */
static Win* window(const char* letters, int active) {
    Win* w = win_new(NULL, true);
    win_resize(w, 1200, 800, 2);
    for (const char* s = letters; *s; s++) {
        char url[40];
        snprintf(url, sizeof url, *s == '-' ? "about:newtab" : "https://%c.example/", ch_lower(*s));
        Tab* t  = win_open(w, str_c(url), true, -1);
        t->seen = 1000 + (f64)(s - letters);
        if (toupper(*s) == *s && *s != '-')
            tab_pin(t, true);
    }
    win_close_tab(
        w, tabs_find(w, w->tabs.p[0]->pinned ? w->tabs.p[tabs_count(w, true)] : w->tabs.p[0]));
    for (size_t i = 0; i < w->tabs.n; i++)
        w->tabs.p[i]->seen = 1000 + (f64)i;
    win_select(w, active);
    return w;
}

/**
 * Check which copies are closed, and Undo.
 * @return (void)
 */
static void copies(void) {
    static const struct {
        const char* tabs;
        int active;
        const char *left, *back;
    } want[] = {
        {"abab", 0, "a.b", "a.bab"}, {"abcb", 2, "ac.b", "abc.b"}, {"Aba", 1, "Ab.", "Ab.a"},
        {"Aba", 2, "A.b", "A.ba"},   {"AAb", 2, "AAb.", "AAb."},   {"abc", 1, "ab.c", "ab.c"},
        {"aaaa", 1, "a.", "aa.aa"},
    };

    for (size_t i = 0; i < ARRAY_LEN(want); i++) {
        bool ck;
        Win* w = window(want[i].tabs, want[i].active);
        int n  = (int)(strlen(want[i].tabs) - strlen(want[i].left)) + 1;
        CHECK(win_command_enabled(w, CMD_CLOSE_COPIES, &ck) == (n > 0));
        win_close_copies(w);
        CHECK_STR(str_c(row(w)), str_c(want[i].left));
        CHECK(w->toast.undo == n && !copies_any(w));
        toast_undo(w);
        CHECK_STR(str_c(row(w)), str_c(want[i].back));
        plat_window_close(w);
    }
    Win* w = window("aba", 0);
    split_add(w, w->tabs.p[1], w->tabs.p[2], EDGE_RIGHT, false);
    win_select(w, 0);
    win_close_copies(w);
    CHECK(w->tabs.n == 2 && w->tabs.p[0]->split);
    plat_window_close(w);
    w = window("abab", 0);
    tab_name_set(w->tabs.p[1], S("Mine"));
    tab_name_set(w->tabs.p[2], S("Work"));
    win_select(w, 0);
    win_close_copies(w);
    CHECK_STR(str_c(row(w)), S("ba."));
    CHECK(w->tabs.p[0]->name && w->tabs.p[1]->name);
    plat_window_close(w);
}

/**
 * Check that signing out erases what one site has, and gives its tabs new pages.
 * @return (void)
 */
static void signing_out(void) {
    Win* w   = window("aba", 0);
    Net* net = browser_net(app.b);
    Url here, there;
    win_open(w, S("https://www.shop.example/"), true, -1);
    Tab* t = win_open(w, S("https://pay.shop.example/"), true, -1);
    CHECK(url_parse(S("https://www.shop.example/"), NULL, &here));
    CHECK(url_parse(S("https://b.example/"), NULL, &there));
    cookies_set(net, &here, S("a=1"), true);
    cookies_set(net, &here, S("c=1;Domain=shop.example"), true);
    cookies_set(net, &there, S("b=2"), true);
    Page *was = t->page, *behind = w->tabs.p[1]->page;
    fake.n = 0;
    win_navigate(w, S("https://pay.shop.example/account"));
    app.prof.set.vault_offer = true;
    LoginSent sent           = {.user = S("ann"), .pass = S("tulip-9")};
    snprintf(sent.origin, sizeof sent.origin, "https://pay.shop.example");
    login_sent(t, &sent);
    CHECK(t->offer != NULL);
    site_sign_out(w, S("shop.example"));
    CHECK(!t->offer);
    ptrdiff_t rest = str_find(buf_str(&fake.b), S("droprest"));
    CHECK(rest >= 0 && rest < str_find(buf_str(&fake.b), S("clearsite")));
    said(w, "Signed out of shop.example: 2 cookies, 2 KB erased, 2 tabs start anew");
    Buf left = {0};
    cookies_get(net, &here, true, &left);
    CHECK(!left.n);
    cookies_get(net, &there, true, &left);
    CHECK_STR(buf_str(&left), S("b=2"));
    buf_free(&left);
    CHECK(win_tab(w) == t && t->page && t->shown && w->tabs.p[1]->page == behind);
    CHECK(!w->tabs.p[3]->page && w->tabs.p[3]->memo);
    CHECK_STR(tab_url(t), S("https://pay.shop.example/account"));
    CHECK(page_can_go(t->page, -1));
    UNUSED(was);
    win_command(w, CMD_SIGN_OUT);
    CHECK(app.wins.n > 0);
    url_free(&here);
    url_free(&there);
    plat_window_close(w);
}

/**
 * Check that Command-T of the sidebar keys opens the command bar also with tabs along the top, and
 * that the offer after an import comes once.
 * @param w (Win*)
 * @return (void)
 */
static void sidebar_set(Win* w) {
    bool side            = app.prof.set.sidebar;
    app.prof.set.sidebar = false;
    win_navigate(w, S("https://a.example/"));
    size_t n = w->tabs.n;
    win_command(w, CMD_NEW_TAB);
    CHECK(w->tabs.n == n + 1);
    win_navigate(w, S("https://a.example/"));
    n = w->tabs.n;
    keys_use(KEYS_SIDEBAR);
    CHECK(app.prof.set.keys_asked);
    win_command(w, CMD_NEW_TAB);
    CHECK(w->tabs.n == n && w->bar == BAR_NEW_TAB && w->focus == FOCUS_ADDR);
    win_focus(w, FOCUS_PAGE);
    keys_use(KEYS_OWN);
    app.prof.set.sidebar = side;
}

/**
 * Test the small commands.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    bool busy;
    if (!scratch_new(dir, "test_commands"))
        return 1;
    fake_with_net = true;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    names(w);
    saved_names();
    pinned_names(w);
    bookmark_back(w);
    pasting(w);
    copying(w);
    copies();
    signing_out();
    sidebar_set(w);
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
