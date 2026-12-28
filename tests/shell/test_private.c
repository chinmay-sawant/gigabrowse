#define plat_menu answer_menu
#include "os.h"
#include "../../src/shell/window.c"
#undef plat_menu
#include "../../src/shell/danger.h"
#include "../../src/shell/kit.h"
#include "../../src/shell/pages_priv.h"
#include "../engine/server.h"
#include "../test.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/xattr.h>
#endif

#define NAME "quokka"

#define PAGE(title, value)                                                                         \
    "<title>-</title><link rel=icon href=/" value ".png><script>const had = [localStorage." NAME   \
    ", document.cookie].join('|'); localStorage." NAME " = '" value "'; document.cookie = '" NAME  \
    "=" value "; max-age=9999'; document.title = '" title " ' + had</script><a href=/" value ">"

static const Route routes[] = {
    {"/home", "text/html", PAGE("Home", "ordinary"), 0, 0, NULL, 0},
    {"/" NAME, "text/html", PAGE("Title " NAME, NAME "value"), 0, 0, NULL, 0},
    {"/" NAME "2", "text/html", PAGE("Title " NAME, NAME "other"), 0, 0, NULL, 0},
    {"/" NAME "rests", "text/html", PAGE("Rests", NAME "rests"), 0, 0,
     "Cache-Control: max-age=60\r\n", 0},
    {"/" NAME ".txt", "text/plain", "words", 300, 0, "Content-Disposition: attachment\r\n", 0},
    {"/" NAME ".command", "application/octet-stream", "#!/bin/sh\necho\n", 0, 0, NULL, 0},
    {.path = NULL},
};

static const char* answer;

/**
 * Stand in for plat_menu: choose the item that is wanted.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param it (const MenuItem*)
 * @param n (int)
 * @return (int) 0 when it is not there
 */
int answer_menu(Win* w, f32 x, f32 y, const MenuItem* it, int n) {
    for (int i = 0; i < n; i++)
        if (it[i].title && !it[i].disabled && !strcmp(it[i].title, answer))
            return it[i].id;
    return 0;
}

/**
 * Write the address of a page of the server.
 * @param path (const char*)
 * @param out (char[64])
 * @return (Str)
 */
static Str at(const char* path, char out[64]) {
    return str_n(out, (size_t)snprintf(out, 64, "http://localhost:%d%s", srv_port, path));
}

/**
 * Let all windows run until the page of a tab has said something, or for 20 seconds.
 * @param t (Tab*)
 * @param title (const char*) what it is to say
 * @return (bool)
 */
static bool says(Tab* t, const char* title) {
    for (f64 end = now_ms() + 20000; now_ms() < end && strcmp(t->title, title);) {
        apps_pump(5);
        os_sleep(2);
    }
    if (strcmp(t->title, title))
        fprintf(stderr, "got %s, want %s\n", t->title, title);
    return !strcmp(t->title, title);
}

/**
 * Open a page in a private window and return the window; the App of the private ones is at work.
 * @param path (const char*)
 * @return (Win*)
 */
static Win* private_at(const char* path) {
    char u[64];
    private_window(at(path, u));
    app_enter(app_private());
    return app_front();
}

/**
 * Count the files below a folder that have a word in their name or their content.
 * @param dir (const char*)
 * @param word (const char*)
 * @param files (int*) grows by all that were read
 * @return (int)
 */
static int traces(const char* dir, const char* word, int* files) {
    int n   = 0;
    DIR* d  = opendir(dir);
    Str has = str_c(word);
    for (struct dirent* e; d && (e = readdir(d));) {
        char path[1024];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        Buf b    = {0};
        bool hit = str_find(str_c(e->d_name), has) >= 0;
        if (e->d_type == DT_DIR)
            n += traces(path, word, files);
        else if (file_read(path, &b)) {
            hit |= str_find(buf_str(&b), has) >= 0;
            ++*files;
        }
        if (hit)
            fprintf(stderr, "%s has %s\n", path, word);
        n += hit;
        buf_free(&b);
    }
    if (d)
        closedir(d);
    return n;
}

/**
 * Close all private windows, as the user does, and let the browser forget them.
 * @return (void)
 */
static void close_private(void) {
    app_enter(app_private());
    while (app_private() && app.wins.n)
        win_command(vec_last(&app.wins), CMD_CLOSE_WINDOW);
    for (int i = 0; i < 100 && app_private(); i++)
        apps_pump(1);
    CHECK(!app_private() && app_now == app_home());
}

/**
 * Let all windows run until the last download of the App at work has another state than before.
 * @param was (u8)
 * @return (u8) the state
 */
static u8 download_after(u8 was) {
    const Download* d = vec_last(&app.prof.dls);
    for (f64 end = now_ms() + 20000; now_ms() < end && d->state == was; usleep(2000))
        apps_pump(5);
    return d->state;
}

/**
 * Count the unfinished files of private downloads of this profile.
 * @return (int)
 */
static int parts(void) {
    int n     = 0;
    char* one = parts_new(app_home()->prof.dir);
    if (!one)
        return -1;
    *strrchr(one, '/') = 0;
    DIR* d             = opendir(one);
    for (struct dirent* e; d && (e = readdir(d));)
        n += e->d_name[0] != '.' && strcmp(e->d_name, "away");
    if (d)
        closedir(d);
    free(one);
    return n;
}

/**
 * Check that a file that cannot be kept with the others, as on another disk, is deleted too, once
 * its disk is there.
 * @return (void)
 */
static void test_away(void) {
    Buf dir = {0}, to = {0};
    buf_printf(&dir, "%s/away", app_home()->prof.dir);
    buf_putc(&dir, 0);
    buf_printf(&to, "%s/file", dir.p);
    buf_putc(&to, 0);
    char* part = parts_new(to.p);
    CHECK(part && str_starts(str_c(part), str_c(dir.p)) && strcmp(part, to.p));
    if (part) {
        parts_clear();
        CHECK(os_make_dir(dir.p) && file_write(part, S("half")));
        parts_clear();
        CHECK(!os_exists(part) && os_remove_dir(dir.p));
    }
    free(part);
    buf_free(&dir);
    buf_free(&to);
}

/**
 * Die like a browser that crashes, with a private window open and everything else saved.
 * @param dir (const char*) of the profile
 * @return (void) it does not
 */
static void crash(const char* dir) {
    bool busy;
    if (app_init(dir, false, &busy)) {
        app_open_initial(NULL, 0);
        Win* w = private_at("/" NAME);
        if (says(win_tab(w), "Title " NAME " |")) {
            win_open(w, S("about:blank"), true, -1);
            win_command(w, CMD_CLOSE_TAB);
            app_save_session();
            app_enter(app_home());
            app_save_session();
            profile_save_settings(&app.prof);
            for (int i = 0; i < 300; i++) {
                apps_pump(5);
                os_sleep(5);
            }
            char u[64];
            app_enter(app_private());
            app_download(0, at("/" NAME ".command", u), S(""), NULL);
            if (download_after(DL_ACTIVE) != DL_HELD || parts() != 1)
                _exit(2);
            kill(getpid(), SIGKILL);
        }
    }
    _exit(1);
}

/**
 * Test that a private window opened right after the last one has closed starts afresh.
 * @return (void)
 */
static void test_quick(void) {
    CHECK(says(win_tab(private_at("/" NAME)), "Title " NAME " |"));
    while (app.wins.n)
        win_command(vec_last(&app.wins), CMD_CLOSE_WINDOW);
    app_enter(app_home());
    CHECK(app_private() != NULL);
    CHECK(says(win_tab(private_at("/" NAME)), "Title " NAME " |"));
    close_private();
}

/**
 * Test what private windows share and what they do not.
 * @param home (Win*) an ordinary window
 * @return (void)
 */
static void test_apart(Win* home) {
    char u[64];
    win_navigate(home, at("/home", u));
    CHECK(says(win_tab(home), "Home |"));
    Win* a = private_at("/" NAME);
    CHECK(app.prof.incognito && !app.prof.dir && a->owner == app_now && home->owner == app_home());
    CHECK(says(win_tab(a), "Title " NAME " |"));
    Win* b = private_at("/" NAME "2");
    CHECK(b != a && says(win_tab(b), "Title " NAME " " NAME "value|" NAME "=" NAME "value"));
    CHECK(app.wins.n == 2 && app_home()->wins.n == 1);
    CHECK(app.prof.hist.n == 0 && app_home()->prof.hist.n == 1);

    win_open(b, S("about:newtab"), true, -1);
    win_command(b, CMD_PREV_TAB);
    win_command(b, CMD_MOVE_TAB_WINDOW);
    CHECK(app.wins.n == 3 && app_home()->wins.n == 1);
    for (size_t i = 0; i < app.wins.n; i++)
        CHECK(app.wins.p[i]->owner == app_private());
    win_open(a, at("/" NAME, u), true, -1);
    win_command(a, CMD_CLOSE_TAB);
    CHECK(app.closed.n == 0 && app_home()->closed.n == 0);
    CHECK(tidy_count(a) == 0);
    size_t tabs = a->tabs.n;
    folder_new(a, win_open(a, at("/" NAME, u), true, -1));
    CHECK(a->folders.list.n == 1 && a->tabs.n == tabs + 1);
    folder_delete(a, 0);
    CHECK(!a->folders.list.n && a->tabs.n == tabs && a->toast.text && !a->toast.undo);
    CHECK(app.closed.n == 0 && app_home()->closed.n == 0);
    Win* c = win_new(NULL, true);
    tab_pin(win_open(c, at("/" NAME, u), true, -1), true);
    folder_new(c, NULL);
    win_command(c, CMD_CLOSE_WINDOW);
    CHECK(!app.kept.n && !app_home()->kept.n && !a->folders.list.n && a->tabs.n == tabs);

    app_enter(app_home());
    win_navigate(home, at("/home", u));
    CHECK(says(win_tab(home), "Home ordinary|" NAME "=ordinary"));
}

/**
 * Test which commands and pages belong to which windows.
 * @param home (Win*)
 * @return (void)
 */
static void test_commands(Win* home) {
    app_enter(app_private());
    Win* a = app.wins.p[0];
    bool ck;
    CHECK(!win_command_enabled(a, CMD_SPACE_NEW, &ck) && !win_command_enabled(a, CMD_REOPEN, &ck));
    size_t tabs = a->tabs.n, before = home->tabs.n;
    win_command(a, CMD_SETTINGS);
    CHECK(app_now == app_private() && a->tabs.n == tabs && home->tabs.n == before + 1);
    CHECK_STR(str_c(win_tab(home)->url), S("about:settings"));
    win_command(a, CMD_NEW_WINDOW);
    CHECK(app.wins.n == 3 && app_home()->wins.n == 2);
    win_command(a, CMD_NEW_PRIVATE);
    CHECK(app.wins.n == 4 && app_front() != a);
    win_command(a, CMD_PASSWORDS);
    CHECK(app_now == app_private());
    bool there = false;
    for (f64 end = now_ms() + 20000; !there && now_ms() < end; apps_pump(5))
        for (size_t i = 0; i < app_home()->wins.n; i++)
            there |= !strcmp(win_tab(app_home()->wins.p[i])->url, "about:passwords");
    CHECK(there);
    static const char* const other[] = {"about:history", "about:passwords", "about:crashes",
                                        "about:links", "about:passkeys"};
    for (size_t i = 0; i < ARRAY_LEN(other); i++) {
        win_navigate(a, str_c(other[i]));
        CHECK(says(win_tab(a), "Not in a private window"));
        win_navigate(a, S("about:blank"));
    }
}

/**
 * Test where links of both kinds of windows can be opened.
 * @param home (Win*)
 * @return (void)
 */
static void test_links(Win* home) {
    char u[64];
    App* p              = app_private();
    const size_t before = p->wins.n, homes = app_home()->wins.n;
    app_enter(app_home());
    set_z(&home->ctx[0], at("/" NAME "2", u));
    answer = "Open Link in New Private Window";
    show_context(home);
    CHECK(app_now == app_home() && p->wins.n == before + 1 && app_home()->wins.n == homes);
    app_enter(p);
    Win* w = app_front();
    CHECK_STR(str_c(win_tab(w)->url), str_c(u));
    set_z(&w->ctx[0], at("/home", u));
    show_context(w);
    CHECK(p->wins.n == before + 2);
    answer = "Open Link in New Window";
    show_context(w);
    CHECK(p->wins.n == before + 2 && app_home()->wins.n == homes);
}

/**
 * Count the ordinary tabs of ordinary windows that are at an address.
 * @param url (Str)
 * @return (int)
 */
static int tabs_at(Str url) {
    int n = 0;
    for (size_t i = 0; i < app_home()->wins.n; i++) {
        const Win* w = app_home()->wins.p[i];
        for (size_t k = 0; !w->quick && k < w->tabs.n; k++)
            n += str_eq(str_c(w->tabs.p[k]->url), url);
    }
    return n;
}

/**
 * Test that links from other programs, the quick window and the rules for links leave private
 * windows alone, whichever is in front.
 * @return (void)
 */
static void test_arriving(void) {
    char u[64];
    app_enter(app_private());
    Win* a              = app.wins.p[0];
    const size_t before = app.wins.n, homes = app_home()->wins.n, tabs = a->tabs.n;
    win_set_key(a, true);
    CHECK(app_ahead() == app_private());
    links_start();
    const int there = tabs_at(at("/home", u));
    link_arrived(str_c(u), S("com.example.mail"));
    CHECK(app_now == app_private() && app.wins.n == before && a->tabs.n == tabs);
    CHECK(app_home()->wins.n == homes && tabs_at(str_c(u)) == there + 1);

    win_set_key(a, true);
    win_command(a, CMD_QUICK);
    CHECK(app_now == app_private() && app.wins.n == before && app_home()->wins.n == homes + 1);
    Win* q = vec_last(&app_home()->wins);
    CHECK(q->quick && q->owner == app_home() && app_ahead() == app_home());
    win_set_key(q, false);
    win_set_key(a, true);
    quick_summon();
    CHECK(app_now == app_private() && app_home()->wins.n == homes + 1 && app.wins.n == before);

    app_enter(app_home());
    win_command(q, CMD_NEW_PRIVATE);
    CHECK(app_now == app_home() && app_private()->wins.n == before + 1 && q->tabs.n == 1);
    win_command(q, CMD_CLOSE_WINDOW);
    CHECK(app.wins.n == homes);

    LinkRule r = {"rule.example/", "", "", LINK_SPACE, 1};
    CHECK(link_rule_put(-1, &r) && app.prof.set.rules.n == 1);
    app_enter(app_private());
    CHECK(app.prof.set.rules.n == 0);
    link_space_gone(1, 0);
    CHECK(app_home()->prof.set.rules.p[0].space == 1);
    app_enter(app_home());
    link_rule_remove(0);
}

/**
 * Test that open settings follow what a private window changes, and are not built again for as long
 * as nothing changes: each kind of window counts its own changes.
 * @return (void)
 */
static void test_settings_follow(void) {
    app_enter(app_home());
    Win* w = app.wins.p[0];
    Tab* t = win_open(w, S("about:settings"), true, -1);
    CHECK(says(t, "Settings"));
    for (int i = 0; i < 40 && (t->loading || t->stale); i++)
        apps_pump(5);
    profile_save_settings(&app_private()->prof);
    for (int i = 0; i < 6; i++) {
        app_enter(i % 2 ? app_home() : app_private());
        settings_stale(NULL);
        CHECK(!t->stale);
    }
    app_enter(app_private());
    win_command(app.wins.p[0], CMD_COMPACT);
    app_enter(app_home());
    settings_stale(NULL);
    CHECK(t->stale);
    win_command(w, CMD_COMPACT);
    win_close_tab(w, tabs_find(w, t));
}

/**
 * Test that settings and bookmarks are the same in all windows, but not what is about a site.
 * @return (void)
 */
static void test_shared(void) {
    app_enter(app_private());
    const Profile* own = &app_home()->prof;
    bool was           = own->set.compact;
    win_command(app.wins.p[0], CMD_COMPACT);
    CHECK(app.prof.set.compact == !was && own->set.compact == !was);
    app_enter(app_home());
    win_command(app.wins.p[0], CMD_COMPACT);
    app_enter(app_private());
    CHECK(app.prof.set.compact == was && own->set.compact == was);
    app_enter(app_home());
    Tab* start = win_open(app.wins.p[0], S("about:newtab"), true, -1);
    CHECK(says(start, "New Tab") && !start->stale);
    app_enter(app_private());
    win_command(app.wins.p[0], CMD_SIDEBAR_MODE);
    CHECK(!own->set.sidebar && start->stale);
    win_command(app.wins.p[0], CMD_SIDEBAR_MODE);
    block_set_site(S("http://" NAME ".example/"), false);
    Tab on = {.url = str_dupz(S("http://" NAME ".example/"))};
    follow_set_site(&on, false);
    CHECK(!follow_barred(&on));
    free(on.url);
    boost_remember(S(NAME ".example"));
    profile_set_zoom(&app.prof, S(NAME ".example"), 2);
    CHECK(app.prof.set.unblocked.n == 1 && own->set.unblocked.n == 0 && own->zoom.n == 0);
    profile_mark_add(&app.prof, S("http://kept.example/"), S("Kept"), -1);
    CHECK(own->marks.n == 1 && profile_mark_find(own, S("http://kept.example/")) == 0);
    app_enter(app_home());
    profile_mark_del(&app.prof, 0);
    CHECK(app_private()->prof.marks.n == 0);
    snprintf(app.prof.set.dns, sizeof app.prof.set.dns, "https://dns.example/");
    profile_save_settings(&app.prof);
    CHECK_STR(str_c(app_private()->prof.set.dns), S("https://dns.example/"));
    app.prof.set.dns[0] = 0;
    profile_save_settings(&app.prof);
    CHECK(!app_private()->prof.set.dns[0]);
}

/**
 * Wait until a page has said something and is loaded with all it needs, so that it may rest.
 * @param t (Tab*)
 * @param title (const char*)
 * @return (bool)
 */
static bool settles(Tab* t, const char* title) {
    bool said = says(t, title);
    for (f64 end = now_ms() + 5000, rest = 0; now_ms() < end && (!rest || now_ms() < rest);) {
        apps_pump(5);
        os_sleep(2);
        if (!rest && !t->loading)
            rest = now_ms() + 200;
    }
    return said;
}

/**
 * Test that Back shows a document of a private window as it was left, until what is blocked changes
 * in the settings, which an ordinary window shows.
 * @return (void)
 */
static void test_rest(void) {
    char u[64];
    Win* w = private_at("/" NAME "rests");
    Tab* t = win_tab(w);
    CHECK(settles(t, "Rests |"));
    win_navigate(w, at("/" NAME "2", u));
    CHECK(settles(t, "Title " NAME " " NAME "rests|" NAME "=" NAME "rests"));
    win_command(w, CMD_BACK);
    CHECK(settles(t, "Rests |"));
    win_command(w, CMD_FORWARD);
    CHECK(settles(t, "Title " NAME " " NAME "other|" NAME "=" NAME "other"));
    app_enter(app_home());
    block_rules_changed();
    app_enter(app_private());
    win_command(w, CMD_BACK);
    CHECK(settles(t, "Rests " NAME "other|" NAME "=" NAME "other"));
    close_private();
}

/**
 * Test that what is written on a private window can be read, and that it looks like no other.
 * @return (void)
 */
static void test_look(void) {
    app_enter(app_private());
    Win* w = app.wins.p[0];
    for (int i = 0; i < 8; i++) {
        w->dark           = i & 1;
        w->key            = i & 2;
        app.more_contrast = i & 4;
        Theme t           = chrome_theme(w);
        const Theme usual = ui_palette(w->dark, w->key, app.accent);
        const f32 far =
            fabsf(t.bg.r - usual.bg.r) + fabsf(t.bg.g - usual.bg.g) + fabsf(t.bg.b - usual.bg.b);
        CHECK(color_contrast(t.text, t.bg) > (app.more_contrast ? 6.9f : 4.5f));
        CHECK(far > .2f);
    }
    app.more_contrast = false;
    for (int i = 0; i < 3; i++) {
        app.prof.set.sidebar     = i < 2;
        app.prof.set.side_hidden = i == 1;
        chrome_layout(w);
        const Rect tag = w->g.private_tag;
        CHECK(i == 1 ? w->g.area.y >= 20 && chrome_layer_rect(w, L_CHROME).h >= 20
                     : tag.w > 40 && tag.x >= 0 && tag.x + tag.w <= w->w);
    }
    app.prof.set.sidebar     = true;
    app.prof.set.side_hidden = false;
}

/**
 * Test that private windows are warned as others are, and that what was passed in one kind of
 * windows is not passed in the other, nor in private windows opened later.
 * @return (void)
 */
static void test_warnings(void) {
    char u[64];
    size_t bad;
    Str url = str_n(u, (size_t)snprintf(u, sizeof u, "http://127.0.0.1:%d/" NAME "2", srv_port));
    danger_use(0, danger_compile(str_c(u + 7), DANGER_PHISHING, 1, &bad, NULL));
    for (int i = 0; i < 2; i++) {
        Tab* t = private_window(url);
        app_enter(app_private());
        CHECK(says(t, "This address is known for stealing passwords"));
        CHECK(t->danger && !strncmp(t->danger, "phishing 127.0.0.1", 18));
        CHECK(danger_follow(t, S("about:danger?on")) && says(t, "Title " NAME " |"));
        Buf why = {0};
        CHECK(danger_guard(url, true, &why));
        buf_free(&why);
        close_private();
    }
    danger_use(0, NULL);
}

/**
 * Test that a download of a private window that waits for Keep or Delete keeps the window open, is
 * gone when private browsing ends all the same, and does not say where it came from.
 * @return (void)
 */
static void test_waiting(void) {
    char u[64], part[1024];
    Win* w = private_at("/home");
    app_download(0, at("/" NAME ".command", u), S(""), NULL);
    CHECK(app.prof.dls.n == 1);
    const Download* d = app.prof.dls.p[0];
    CHECK(download_after(DL_ACTIVE) == DL_HELD);
    snprintf(part, sizeof part, "%s", d->part);
    CHECK(access(part, F_OK) == 0 && !strstr(part, NAME) && !strstr(part, "Downloads"));
#ifdef __APPLE__
    CHECK(getxattr(part, "com.apple.quarantine", NULL, 0, 0, 0) > 0);
    CHECK(getxattr(part, "com.apple.metadata:kMDItemWhereFroms", NULL, 0, 0, 0) < 0);
#endif
    CHECK(app_home()->prof.dls.n == 0 && !private_may_end(w));
    private_end();
    CHECK(access(part, F_OK) != 0);
}

/**
 * Test that both kinds of windows go by the same shortcuts, whose list is in an ordinary window,
 * and that a sign-out in one kind leaves the other signed in.
 * @param home (Win*)
 * @return (void)
 */
static void test_keys(Win* home) {
    bool ck;
    app_enter(app_private());
    Win* a         = app.wins.p[0];
    size_t tabs    = a->tabs.n;
    const bool mac = os_brand.meta_keys;
    CHECK_STR(str_c(command_keys(CMD_NEW_PRIVATE)),
              mac ? S("\xE2\x87\xA7\xE2\x8C\x98N") : S("Ctrl+Shift+N"));
    win_command(a, CMD_SHORTCUTS);
    CHECK(app_now == app_private() && a->tabs.n == tabs && private_page_elsewhere(S("shortcuts")));
    keys_use(KEYS_SIDEBAR);
    CHECK(app_now == app_private() && app_home()->prof.set.keys == KEYS_SIDEBAR);
    keys_forget();
    if (mac)
        CHECK_STR(str_c(command_keys(CMD_PIN)), S("\xE2\x8C\x98"
                                                  "D"));
    keys_use(KEYS_OWN);
    CHECK(!app_home()->prof.set.keys && !win_command_enabled(a, CMD_CLOSE_COPIES, &ck));
    Url u;
    CHECK(url_parse(S("https://shop.example/"), NULL, &u));
    app_enter(app_home());
    cookies_set(browser_net(app.b), &u, S("in=" NAME), true);
    app_enter(app_private());
    cookies_set(browser_net(app.b), &u, S("in=" NAME), true);
    site_sign_out(a, S("shop.example"));
    Buf left = {0};
    cookies_get(browser_net(app.b), &u, true, &left);
    CHECK(!left.n);
    app_enter(app_home());
    cookies_get(browser_net(app.b), &u, true, &left);
    CHECK_STR(buf_str(&left), S("in=" NAME));
    buf_free(&left);
    site_sign_out(home, S("shop.example"));
    url_free(&u);
}

/**
 * Test that private downloads get their place at once when whole, a name of their own if another
 * file or download has it, and the one that was chosen for them.
 * @param home (const char*) the folder of the user
 * @return (void)
 */
static void test_placed(const char* home) {
    char u[64], downloads[128], path[256];
    snprintf(downloads, sizeof downloads, "%s/Downloads", home);
    int files = 0;
    private_at("/home");
    for (int i = 0; i < 2; i++)
        app_download(0, at("/" NAME ".txt", u), S(""), NULL);
    CHECK(app.prof.dls.n == 2 && parts() == 2);
    CHECK(traces(downloads, NAME, &files) == 0);
    CHECK(download_after(DL_ACTIVE) == DL_DONE);
    while (app.prof.dls.p[0]->state == DL_ACTIVE)
        apps_pump(5);
    CHECK(app.prof.dls.p[0]->state == DL_DONE && parts() == 0);
    CHECK(strcmp(app.prof.dls.p[0]->path, app.prof.dls.p[1]->path) != 0);
    for (int i = 0; i < 2; i++)
        CHECK(access(app.prof.dls.p[i]->path, F_OK) == 0);
    snprintf(path, sizeof path, "%s/chosen.txt", downloads);
    app_download(0, at("/" NAME ".txt", u), S(""), path);
    CHECK(download_after(DL_ACTIVE) == DL_DONE && access(path, F_OK) == 0);
    app_download(0, at("/" NAME ".txt", u), S(""), "/nowhere/at/all.txt");
    CHECK(vec_last(&app.prof.dls)->state == DL_FAILED && parts() == 0);
    close_private();
    CHECK(access(path, F_OK) == 0);
}

/**
 * Test that a view of several pages in a private window is remembered nowhere: it cannot come back
 * in either kind of windows.
 * @return (void)
 */
static void test_views(void) {
    char u[64];
    bool ck;
    const size_t before = app_home()->closed.n;
    Win* w              = private_at("/" NAME);
    CHECK(says(win_tab(w), "Title " NAME " |"));
    Tab* first = win_tab(w);
    panes_join(w, win_open(w, at("/" NAME "2", u), false, -1));
    CHECK(first->split && split_count(first) == 2);
    CHECK(says(win_tab(w), "Title " NAME " " NAME "value|" NAME "=" NAME "value"));
    app_save_session();
    pane_close(win_tab(w));
    CHECK(w->tabs.n == 1 && !first->split && app.closed.n == 0);
    CHECK(!win_command_enabled(w, CMD_REOPEN, &ck));

    panes_join(w, win_open(w, at("/" NAME "2", u), false, -1));
    app_download(0, at("/" NAME ".command", u), S(""), NULL);
    const Download* d = app.prof.dls.p[0];
    for (f64 end = now_ms() + 20000; now_ms() < end && d->state == DL_ACTIVE; usleep(2000))
        apps_pump(5);
    CHECK(d->state == DL_HELD && !user_close(w, 0));
    CHECK(w->tabs.n == 2 && split_count(first) == 2 && !w->closing);
    app_download_delete(app.prof.dls.p[0]);
    CHECK(view_returns(first) == 0 && user_close(w, 0));
    CHECK(app.closed.n == 0 && app_home()->closed.n == before);
    close_private();
}

/**
 * Run all tests on a profile in a temporary folder.
 * @param argc (int) 2 in the process that crashes
 * @param argv (char**) then the folder of its profile
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc == 2) {
        srv_start(routes);
        crash(argv[1]);
    }
    char dir[] = "/tmp/private_test_XXXXXX", home_dir[] = "/tmp/private_home_XXXXXX", cmd[128];
    CHECK(mkdtemp(dir) != NULL && mkdtemp(home_dir) != NULL);
    snprintf(cmd, sizeof cmd, "%s/Downloads", home_dir);
    CHECK(!mkdir(cmd, 0700));
    setenv("HOME", home_dir, 1);
    srv_start(routes);
    int st = 0, files = 0;
    fflush(NULL);
    pid_t child = fork();
    if (!child) {
        execv(argv[0], (char*[]){argv[0], dir, NULL});
        _exit(3);
    }
    CHECK(waitpid(child, &st, 0) == child && WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL);
    CHECK(traces(dir, NAME, &files) == 0 && files >= 2);

    bool busy;
    CHECK(app_init(dir, false, &busy));
    CHECK(parts() == 0);
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 1 && app.wins.p[0]->tabs.n == 1 && !app_private());
    Win* home = app.wins.p[0];
    test_apart(home);
    test_commands(home);
    test_links(home);
    test_arriving();
    test_shared();
    test_keys(home);
    test_settings_follow();
    test_look();
    close_private();
    CHECK(app.wins.n == 2);
    char u[64];
    snprintf(cmd, sizeof cmd, "%s/running", dir);
    CHECK(!access(cmd, F_OK));
    const int there = tabs_at(at("/home", u));
    link_arrived(str_c(u), S(""));
    CHECK(tabs_at(str_c(u)) == there + 1);
    test_quick();
    test_away();
    test_warnings();
    test_waiting();
    test_placed(home_dir);
    test_views();
    test_rest();

    Win* w = private_at("/" NAME);
    CHECK(says(win_tab(w), "Title " NAME " |"));
    app_enter(app_home());
    app_save_session();
    app_free();
    CHECK(app_now == app_home() && !app_private());
    CHECK(access(cmd, F_OK));
    files = 0;
    CHECK(traces(dir, NAME "value", &files) == 0 && traces(dir, "Title", &files) == 0);
    CHECK(traces(dir, "/" NAME, &files) == 0 && files >= 6);
    CHECK(traces(dir, "ordinary", &files) > 0);
    snprintf(cmd, sizeof cmd, "rm -rf %s %s", dir, home_dir);
    CHECK(system(cmd) == 0);
    TEST_DONE();
}
