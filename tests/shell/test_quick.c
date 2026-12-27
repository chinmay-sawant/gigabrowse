#define plat_menu answer_menu
#include "../scratch.h"
#include "../../src/shell/window.c"
#undef plat_menu
#define FAKE_ENGINE_NO_MAIN
#include "fake_engine.c"
#include "../test.h"

static const char* answer;
static bool answered;

/**
 * Stand in for plat_menu: choose the item that is wanted, if it can be.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param it (const MenuItem*)
 * @param n (int)
 * @return (int)
 */
int answer_menu(Win* w, f32 x, f32 y, const MenuItem* it, int n) {
    int id = 0;
    for (int i = 0; i < n; i++)
        if (answer && it[i].title && !it[i].disabled && !strcmp(it[i].title, answer))
            id = it[i].id;
    answered = true;
    return id;
}

/**
 * Return the quick window opened last.
 * @return (Win*) or NULL
 */
static Win* quick(void) {
    for (size_t i = app.wins.n; i-- > 0;)
        if (app.wins.p[i]->quick)
            return app.wins.p[i];
    return NULL;
}

/**
 * Give the keyboard to a window, as the system does.
 * @param w (Win*)
 * @return (void)
 */
static void to_front(Win* w) {
    for (size_t i = 0; i < app.wins.n; i++)
        if (app.wins.p[i] != w && app.wins.p[i]->key)
            win_set_key(app.wins.p[i], false);
    win_set_key(w, true);
}

/**
 * Open a quick window with a page, of a usual size and with the keyboard.
 * @param url (Str)
 * @return (Win*)
 */
static Win* with_page(Str url) {
    Win* q = quick_open(url);
    win_resize(q, 960, 700, 2);
    to_front(q);
    return q;
}

/**
 * Check what a new quick window is, and what the key for it does the next time.
 * @param w (Win*) the ordinary window
 * @return (void)
 */
static void summoning(Win* w) {
    size_t tabs = w->tabs.n;
    quick_summon();
    Win* q = quick();
    CHECK(q && app.wins.n == 2 && q->tabs.n == 1 && w->tabs.n == tabs);
    if (!q)
        return;
    win_resize(q, 960, 700, 2);
    to_front(q);
    CHECK(q->focus == FOCUS_ADDR && win_main() == w);
    chrome_layout(q);
    CHECK(rect_empty(q->g.side) && !rect_empty(q->g.keep) && !rect_empty(q->g.addr));
    CHECK(q->g.chrome_h == 40 && q->g.page.y == 40 && q->g.page.w == 960);
    quick_summon();
    CHECK(app.wins.n == 1);
    q = with_page(S("https://a.example/"));
    CHECK(q->focus == FOCUS_PAGE);
    quick_summon();
    CHECK(app.wins.n == 2 && q->focus == FOCUS_ADDR);
    win_command(q, CMD_CLOSE_TAB);
    app_pump(1);
    CHECK(app.wins.n == 1);
}

/**
 * Check that Escape first does what it does in any window, and asks before typed text is lost.
 * @return (void)
 */
static void escape(void) {
    Win* q = with_page(S(""));
    win_insert_text(q, S("hello"));
    CHECK(q->omni.n > 0 && win_tab(q)->addr.text.n == 5);
    win_edit(q, "cancelOperation");
    if (quick() && win_tab(q)->addr.text.n)
        win_edit(q, "cancelOperation");
    CHECK(quick() == q && !win_tab(q)->addr.text.n);
    win_edit(q, "cancelOperation");
    app_pump(1);
    CHECK(!quick());
    q = with_page(S("https://a.example/form"));
    win_command(q, CMD_LOCATION);
    win_edit(q, "cancelOperation");
    CHECK(quick() == q && q->focus == FOCUS_PAGE);
    win_command(q, CMD_FIND);
    win_edit(q, "cancelOperation");
    CHECK(quick() == q && !q->find_open);
    fake.typed = true;
    win_edit(q, "cancelOperation");
    CHECK(quick() == q && q->toast.text && strstr(q->toast.text, "Press Escape again"));
    win_edit(q, "cancelOperation");
    app_pump(1);
    CHECK(!quick());
    fake.typed = false;
    q          = with_page(S("https://a.example/form"));
    win_edit(q, "cancelOperation");
    app_pump(1);
    CHECK(!quick());
    win_edit(app.wins.p[0], "cancelOperation");
    app_pump(1);
    CHECK(app.wins.n == 1);
}

/**
 * Check that Command-O moves the live page into the window used last, and nothing of it is lost.
 * @param w (Win*) the ordinary window
 * @return (void)
 */
static void keeping(Win* w) {
    size_t tabs = w->tabs.n, closed = app.closed.n;
    Win* q  = with_page(S("https://keep.example/"));
    Tab* t  = win_tab(q);
    Page* p = t->page;
    int id  = t->id;
    win_command(q, CMD_QUICK_KEEP);
    app_pump(1);
    CHECK(app.wins.n == 1 && w->tabs.n == tabs + 1 && app.closed.n == closed);
    CHECK(win_tab(w) == t && t->page == p && t->id == id && t->win == w);
    CHECK(!strcmp(t->url, "https://keep.example/"));
    q = with_page(S("https://keep2.example/"));
    win_command(q, CMD_OPEN_FILE);
    app_pump(1);
    CHECK(app.wins.n == 1 && !strcmp(win_tab(w)->url, "https://keep2.example/"));
    while (space_count() < 3)
        vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Another")), .color = 0});
    q = with_page(S("https://keep3.example/"));
    chrome_layout(q);
    CHECK(!rect_empty(q->g.keep_menu));
    Buf b = {0};
    quick_label(q, &b);
    CHECK(str_starts(buf_str(&b), S("Open in ")));
    buf_free(&b);
    quick_keep(q, 2);
    app_pump(1);
    CHECK(app.wins.n == 1 && w->space == 2 && win_tab(w)->space == 2);
    q = with_page(S("https://keep4.example/"));
    win_command(w, CMD_CLOSE_WINDOW);
    app_pump(1);
    CHECK(app.wins.n == 1 && quick() == q && !win_main());
    quick_keep(q, 1);
    app_pump(1);
    CHECK(app.wins.n == 1 && !app.wins.p[0]->quick && app.wins.p[0]->tabs.n == 1);
}

/**
 * Check what commands and pages that open others do in a quick window.
 * @return (void)
 */
static void commands(void) {
    Win *w = app.wins.p[0], *q = with_page(S("https://a.example/"));
    win_resize(w, 1200, 800, 2);
    bool ck;
    size_t tabs = w->tabs.n;
    CHECK(win_command_enabled(q, CMD_BACK, &ck) == win_command_enabled(w, CMD_BACK, &ck));
    win_command(q, CMD_NEW_TAB);
    CHECK(q->tabs.n == 1 && w->tabs.n + (w->bar == BAR_NEW_TAB) == tabs + 1);
    win_edit(w, "cancelOperation");
    tabs = w->tabs.n;
    win_open(q, S("https://b.example/"), false, -1);
    CHECK(q->tabs.n == 1 && w->tabs.n == tabs + 1);
    win_open(q, S("https://c.example/"), true, -1);
    CHECK(app.wins.n == 3 && quick() != q && q->tabs.n == 1);
    for (int c = 1; c < CMD_MARK_0; c++)
        if (c != CMD_QUIT && c != CMD_CLOSE_WINDOW && c != CMD_CLOSE_TAB && c != CMD_QUICK_KEEP &&
            c != CMD_OPEN_FILE && c != CMD_COPY_URL && tabs_find(q, win_tab(q)) == 0) {
            win_command(q, c);
            app_pump(1);
            CHECK(app.wins.n && q->tabs.n == 1);
        }
    while (app.wins.n > 1)
        win_command(app.wins.p[app.wins.p[0] == w], CMD_CLOSE_WINDOW);
}

/**
 * Check that closed quick windows are among the recently closed, but never among the windows that
 * a restart brings back.
 * @param dir (const char*)
 * @return (void)
 */
static void restarting(const char* dir) {
    size_t closed = app.closed.n;
    Win* q        = with_page(S("https://gone.example/"));
    win_command(q, CMD_CLOSE_TAB);
    app_pump(1);
    CHECK(app.closed.n == closed + 1);
    CHECK(!strcmp(app.closed.p[app.closed.n - 1].url, "https://gone.example/"));
    CHECK(app.closed.n && app.closed.p[app.closed.n - 1].space >= 0);
    win_command(app.wins.p[0], CMD_REOPEN);
    CHECK(app.wins.n == 1 && !strcmp(win_tab(app.wins.p[0])->url, "https://gone.example/"));
    q = with_page(S("https://never.example/"));
    win_resize(q, 700, 500, 2);
    app_save_session();
    Session s = {0};
    session_load(&app.prof, &s);
    CHECK(s.n == 1);
    for (size_t i = 0; i < s.n; i++)
        for (size_t k = 0; k < s.p[i].tabs.n; k++)
            CHECK(!strstr(s.p[i].tabs.p[k].url, "never.example"));
    session_free(&s);
    app_free();
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 1 && !app.wins.p[0]->quick);
}

/**
 * Choose an item of the menu that a link in the page of a window has.
 * @param w (Win*)
 * @param title (const char*)
 * @return (void)
 */
static void choose(Win* w, const char* title) {
    answer   = title;
    answered = false;
    win_mouse_move(w, 200, 200, (Mods){0}, 0, 0);
    win_mouse_down(w, 200, 200, 2, 1, (Mods){0}, 0, 0);
    app_pump(1);
    win_mouse_up(w, 200, 200, 2, 1, (Mods){0}, 0, 0);
    app_pump(1);
    CHECK(answered);
    answer = NULL;
}

/**
 * Check that a link in a quick window never brings a second page into it, not even in a preview.
 * @return (void)
 */
static void one_page(void) {
    Win *w = win_main(), *q = with_page(S("https://one.example/"));
    size_t tabs = w->tabs.n;
    choose(q, "Preview Link");
    choose(q, "Open Link Beside This Page");
    CHECK(!q->peek && q->tabs.n == 1 && w->tabs.n == tabs);
    choose(q, "Open Link in New Tab");
    CHECK(!q->peek && q->tabs.n == 1 && w->tabs.n == tabs + 1);
    choose(w, "Preview Link");
    CHECK(w->peek);
    peek_close(w);
    win_command(q, CMD_CLOSE_WINDOW);
}

/**
 * Check that Escape in the page closes the search, the downloads and the question about a password
 * before the window.
 * @return (void)
 */
static void escape_bars(void) {
    Win* q = with_page(S("https://bars.example/"));
    win_command(q, CMD_FIND);
    win_focus(q, FOCUS_PAGE);
    win_edit(q, "cancelOperation");
    CHECK(quick() == q && !q->find_open);
    q->dl_open = true;
    win_edit(q, "cancelOperation");
    CHECK(quick() == q && !q->dl_open);
    Tab* t   = win_tab(q);
    t->offer = xcalloc(1, sizeof *t->offer);
    snprintf(t->offer->sent.origin, sizeof t->offer->sent.origin, "https://bars.example");
    t->offer->ready = true;
    login_frame(q);
    CHECK(login_mode(q) == LOGIN_SAVE);
    win_edit(q, "cancelOperation");
    CHECK(quick() == q && login_mode(q) == LOGIN_OFF && !t->offer);
    win_edit(q, "cancelOperation");
    app_pump(1);
    CHECK(!quick());
}

/**
 * Check that an empty quick window has one field for addresses, the one in its bar, and that its
 * page gets the usual one when it becomes a tab beside a sidebar.
 * @return (void)
 */
static void one_field(void) {
    bool side            = app.prof.set.sidebar;
    app.prof.set.sidebar = true;
    Win *w = win_main(), *q = with_page(S(""));
    Tab* t = win_tab(q);
    CHECK(str_find(fake_html(t->page), S("id=\"find\"")) < 0);
    quick_keep(q, 0);
    CHECK(win_tab(w) == t && t->stale);
    f64 end = now_ms() + 2000;
    while (t->stale && now_ms() < end)
        app_pump(10);
    CHECK(str_find(fake_html(t->page), S("id=\"find\"")) >= 0);
    app.prof.set.sidebar = side;
}

/**
 * Page host: stand in for the question of a page, during which the user closes its window.
 * @param ud (void*)
 * @param kind (int)
 * @param msg (Str)
 * @param deflt (Str)
 * @param out (Buf*)
 * @return (int) 0: stay
 */
static int close_meanwhile(void* ud, int kind, Str msg, Str deflt, Buf* out) {
    plat_window_close(((Tab*)ud)->win);
    return 0;
}

/**
 * Check that a link for the tab of its site takes nothing that was typed there, and is not lost
 * with the window of that tab.
 * @return (void)
 */
static void into_tabs(void) {
    Win* w = win_main();
    link_site_place(w, S("https://typed.example/"), LINK_TAB, 0);
    Tab* t      = win_open(w, S("https://typed.example/form"), true, -1);
    size_t tabs = w->tabs.n;
    fake.typed  = true;
    link_arrived(S("https://typed.example/other"), S(""));
    fake.typed = false;
    CHECK(!strcmp(t->url, "https://typed.example/form") && w->tabs.n == tabs + 1);
    Win* other = win_new(NULL, false);
    to_front(other);
    link_site_place(other, S("https://asks.example/"), LINK_TAB, 0);
    t                 = win_open(other, S("https://asks.example/"), true, -1);
    t->page->h.dialog = close_meanwhile;
    fake.holds        = true;
    link_arrived(S("https://asks.example/other"), S(""));
    fake.holds = false;
    CHECK(app.wins.n == 1 && !strcmp(win_tab(w)->url, "https://asks.example/other"));
    app_pump(1);
}

/**
 * Check that a program which sends many links at once does not cover the screen with windows.
 * @return (void)
 */
static void crowd(void) {
    Win* w      = win_main();
    size_t tabs = w->tabs.n;
    link_site_place(w, S("https://crowd.example/"), LINK_QUICK, 0);
    for (int i = 0; i < 20; i++)
        link_arrived(S("https://crowd.example/"), S(""));
    CHECK(quick_count() == QUICK_WINDOWS && w->tabs.n == tabs + 20 - QUICK_WINDOWS);
    while (quick())
        win_command(quick(), CMD_CLOSE_WINDOW);
}

static u32 seed = 11;

/**
 * Return a random number, the same in every run.
 * @param n (int)
 * @return (int) from 0 to n - 1
 */
static int any(int n) {
    seed = seed * 1103515245u + 12345u;
    return (int)((seed >> 12) % (u32)n);
}

/**
 * Do something at random to a window, as a user or a page would.
 * @param w (Win*)
 * @return (void)
 */
static void poke(Win* w) {
    static const char* const keys[]  = {"cancelOperation", "insertNewline",  "insertTab",
                                        "moveDown",        "deleteBackward", "selectAll",
                                        "insertBacktab"};
    static const char* const items[] = {"Open Link in New Tab", "Preview Link",
                                        "Open Link Beside This Page", "Open Link in New Window"};
    f32 x = (f32)any((int)w->w + 40) - 20, y = (f32)any(any(3) ? 60 : (int)w->h);
    int cmd = 1 + any(CMD_LINKS);
    switch (any(9)) {
    case 0:
        win_mouse_down(w, x, y, 0, 1, (Mods){0}, 0, 0);
        break;
    case 1:
        win_mouse_move(w, x, y, (Mods){0}, 0, 0);
        break;
    case 2:
        win_mouse_up(w, x, y, 0, 1, (Mods){.shift = !any(3)}, 0, 0);
        break;
    case 3:
        win_edit(w, keys[any((int)ARRAY_LEN(keys))]);
        break;
    case 4:
        win_insert_text(w, any(2) ? S("a.example/") : S("\xD7\xA2\xD7\x91"));
        break;
    case 5:
        answer = items[any((int)ARRAY_LEN(items))];
        win_mouse_down(w, 200, 200, 2, 1, (Mods){0}, 0, 0);
        app_pump(1);
        answer = NULL;
        break;
    case 6:
        win_resize(w, 100.f + (f32)any(1500), 60.f + (f32)any(900), 2);
        break;
    default:
        if (cmd != CMD_QUIT && cmd != CMD_COPY_URL && cmd != CMD_OPEN_FILE && cmd != CMD_SAVE_PAGE)
            win_command(w, cmd);
    }
}

/**
 * Check that a quick window has one page and no preview, and that tabs know their windows.
 * @return (bool)
 */
static bool sound(void) {
    for (size_t i = 0; i < app.wins.n; i++) {
        const Win* w = app.wins.p[i];
        if (!w->tabs.n || (w->quick && (w->tabs.n != 1 || w->peek ||
                                        (w->bar != BAR_EDIT && w->bar != BAR_NEW_TAB))))
            return false;
        for (size_t k = 0; k < w->tabs.n; k++)
            if (w->tabs.p[k]->win != w || w->tabs.p[k]->space >= space_count())
                return false;
    }
    return true;
}

/**
 * Do thousands of things in random order: windows, keys, clicks, links, moves between windows.
 * @return (void)
 */
static void anything(void) {
    static const char* const urls[] = {"https://crowd.example/", "https://typed.example/2",
                                       "https://asks.example/3", "https://fail.example/",
                                       "about:settings",         "file:///x"};
    link_site_place(win_main(), S("https://crowd.example/"), LINK_QUICK, 0);
    bool good = true;
    int kept  = 0;
    for (int i = 0; i < 6000 && good; i++) {
        Win* w     = app.wins.n ? app.wins.p[any((int)app.wins.n)] : NULL;
        fake.typed = !any(4);
        fake.holds = !any(6);
        if (w && any(5))
            to_front(w);
        int what = any(12);
        if (what == 0)
            quick_summon();
        else if (what == 1)
            link_arrived(str_c(urls[any((int)ARRAY_LEN(urls))]), S(""));
        else if (what == 2 && w && w->quick) {
            quick_keep(w, any(SPACE_MAX));
            kept++;
        } else if (what == 3)
            app_save_session();
        else if (w)
            poke(w);
        while (app.wins.n > 6)
            win_command(app.wins.p[any(6)], CMD_CLOSE_WINDOW), fake.holds = false;
        app_pump(1);
        good = sound();
        if (!good)
            fprintf(stderr, "not sound after step %d\n", i);
    }
    CHECK(good && kept > 50);
    fake.typed = fake.holds = false;
    if (!win_main())
        win_new(NULL, true);
}

/**
 * Check that links wait for the start, and that they find a window when there is none.
 * @return (void)
 */
static void arriving(void) {
    Win* w      = app.wins.p[0];
    size_t tabs = w->tabs.n;
    link_arrived(S("https://early.example/"), S(""));
    app_pump(1);
    CHECK(w->tabs.n == tabs);
    links_start();
    CHECK(w->tabs.n == tabs + 1 && !strcmp(win_tab(w)->url, "https://early.example/"));
    app.in_page++;
    link_arrived(S("https://busy.example/"), S(""));
    CHECK(w->tabs.n == tabs + 1);
    app.in_page--;
    app_pump(1);
    CHECK(w->tabs.n == tabs + 2);
    static const char* const no[] = {"about:settings", "javascript:alert(1)", "data:text/html,x"};
    for (size_t i = 0; i < ARRAY_LEN(no); i++)
        link_arrived(str_c(no[i]), S(""));
    CHECK(w->tabs.n == tabs + 2 && app.wins.n == 1);
    link_site_place(w, S("https://q.example/"), LINK_QUICK, 0);
    link_arrived(S("https://q.example/x"), S(""));
    CHECK(quick() && w->tabs.n == tabs + 2);
    win_command(quick(), CMD_CLOSE_WINDOW);
    Tab* t = w->tabs.p[tabs];
    link_site_place(w, S("https://early.example/"), LINK_TAB, 0);
    link_arrived(S("https://early.example/other"), S(""));
    CHECK(w->tabs.n == tabs + 2 && win_tab(w) == t);
    CHECK(!strcmp(t->url, "https://early.example/other"));
    win_select(w, 0);
    link_arrived(S("https://early.example/other"), S(""));
    CHECK(w->tabs.n == tabs + 2 && win_tab(w) == t);
    fake.holds = true;
    link_arrived(S("https://early.example/third"), S(""));
    fake.holds = false;
    CHECK(!strcmp(t->url, "https://early.example/other") && w->tabs.n == tabs + 3);
    link_site_place(w, S("https://s.example/"), LINK_SPACE, 2);
    link_arrived(S("https://s.example/"), S(""));
    CHECK(w->space == MIN(2, space_count() - 1) && win_tab(w)->space == w->space);
    win_command(w, CMD_CLOSE_WINDOW);
    app_pump(1);
    CHECK(!app.wins.n);
    link_arrived(S("https://none.example/"), S(""));
    CHECK(app.wins.n == 1 && !app.wins.p[0]->quick);
    CHECK(!strcmp(win_tab(app.wins.p[0])->url, "https://none.example/"));
    for (int i = 0; i < 5000; i++) {
        app.in_page = 1;
        link_arrived(S("https://flood.example/"), S(""));
    }
    app.in_page = 0;
    app_pump(1);
    CHECK(app.wins.p[0]->tabs.n <= 101);
}

/**
 * Check how keys are read, refused and written.
 * @return (void)
 */
static void keys(void) {
    const struct {
        const char *typed, *kept, *signs, *words;
    } good[] = {
        {"Option Space", "alt+space", "\xE2\x8C\xA5Space", "Alt+Space"},
        {"ctrl+alt+b", "ctrl+alt+b",
         "\xE2\x8C\x83\xE2\x8C\xA5"
         "B",
         "Ctrl+Alt+B"},
        {"\xE2\x8C\x83\xE2\x87\xA7K", "ctrl+shift+k", "\xE2\x8C\x83\xE2\x87\xA7K", "Ctrl+Shift+K"},
        {"  shift  Command 7 ", "shift+cmd+7",
         "\xE2\x87\xA7\xE2\x8C\x98"
         "7",
         !strcmp(os_brand.hint, "Windows") ? "Shift+Win+7" : "Shift+Super+7"},
        {"F13", "f13", "F13", "F13"},
        {"ctrl-F5", "ctrl+f5",
         "\xE2\x8C\x83"
         "F5",
         "Ctrl+F5"}};

    static const char* const bad[] = {"",
                                      "b",
                                      "space",
                                      "shift space",
                                      "cmd c",
                                      "cmd space",
                                      "ctrl",
                                      "ctrl a b",
                                      "f21",
                                      "ctrl+alt+-",
                                      "ctrl alt tab",
                                      "f0",
                                      "command option",
                                      "ctrl\xE2",
                                      "\xE2\x8C",
                                      "ctrl alt \xC3\xA9"};
    QuickKey k;
    char out[40];
    for (size_t i = 0; i < ARRAY_LEN(good); i++) {
        CHECK(!quick_key_read(str_c(good[i].typed), &k));
        quick_key_write(&k, out);
        CHECK_STR(str_c(out), str_c(good[i].kept));
        Buf b = {0};
        quick_key_text(out, &b);
        CHECK_STR(buf_str(&b), str_c(os_brand.meta_keys ? good[i].signs : good[i].words));
        buf_free(&b);
    }
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        if (!quick_key_read(str_c(bad[i]), &k))
            fprintf(stderr, "taken: %s\n", bad[i]);
        CHECK(quick_key_read(str_c(bad[i]), &k));
    }
    CHECK(!*app.prof.set.quick_key);
}

/**
 * Check that the size of a quick window lasts when the user has changed it.
 * @return (void)
 */
static void sizes(void) {
    f32 width   = app.prof.set.quick_w;
    Win* q      = with_page(S("https://size.example/"));
    q->opened_w = 960;
    q->opened_h = 700;
    win_command(q, CMD_CLOSE_WINDOW);
    CHECK(app.prof.set.quick_w == width);
    q           = with_page(S("https://size.example/"));
    q->opened_w = 960;
    q->opened_h = 700;
    win_resize(q, 800, 600, 2);
    quick_size(q);
    CHECK(app.prof.set.quick_w == 800 && app.prof.set.quick_h == 600);
    win_command(q, CMD_CLOSE_WINDOW);
}

/**
 * Check that the bar works at any size and that its names and clicks fit it.
 * @return (void)
 */
static void bar(void) {
    static const f32 wide[] = {320, 480, 600, 640, 960, 2000};
    Win* q                  = with_page(S("https://bar.example/"));
    for (size_t i = 0; i < ARRAY_LEN(wide); i++) {
        win_resize(q, wide[i], 400, 2);
        chrome_layout(q);
        const Rect a = q->g.addr, k = q->g.keep, m = q->g.keep_menu;
        CHECK(a.x >= 80 && a.w >= 60 && a.x + a.w <= k.x && k.x + k.w + m.w <= wide[i]);
        CHECK(chrome_hit(q, k.x + 5, k.y + 5).kind == H_KEEP);
        CHECK(rect_empty(m) == (space_count() < 2));
    }
    Rect k = q->g.keep;
    win_mouse_move(q, k.x + 5, k.y + 5, (Mods){0}, 0, 0);
    win_mouse_down(q, k.x + 5, k.y + 5, 0, 1, (Mods){0}, 0, 0);
    win_mouse_up(q, k.x + 5, k.y + 5, 0, 1, (Mods){0}, 0, 0);
    app_pump(1);
    CHECK(!quick());
}

/**
 * Check that pinned tabs whose window is gone wait for an ordinary one, whatever quick windows come
 * and go meanwhile, and that they keep their folder and the name that the user gave them.
 * @return (void)
 */
static void pins_wait(void) {
    Win* w = win_main();
    win_open(w, S("https://pin.example/"), true, -1);
    Tab* t = win_tab(w);
    tab_pin(t, true);
    tab_name_set(t, S("  Mine  "));
    folder_new(w, t);
    size_t pins = 0;
    for (size_t i = 0; i < w->tabs.n; i++)
        pins += w->tabs.p[i]->pinned;
    with_page(S("https://over.example/"));
    while (win_main())
        plat_window_close(win_main());
    CHECK(app.kept.n == 1 && app.wins.n == 1 && quick()->tabs.n == 1);
    app_save_session();
    Session s = {0};
    session_load(&app.prof, &s);
    CHECK(s.n == 1 && s.p[0].tabs.n == pins + 1);
    session_free(&s);
    plat_window_close(quick());
    CHECK(app.kept.n == 1 && !app.wins.n);
    Win* q = with_page(S("https://moves.example/"));
    CHECK(app.kept.n == 1 && q->tabs.n == 1);
    win_command(q, CMD_OPEN_FILE);
    w = win_main();
    CHECK(w && !app.kept.n && w->tabs.n == pins + 1 && !quick());
    int at = -1;
    for (int i = 0; w && i < (int)w->tabs.n; i++)
        at = !strcmp(w->tabs.p[i]->url, "https://pin.example/") ? i : at;
    CHECK(at >= 0 && w->tabs.p[at]->pinned && w->tabs.p[at]->folder);
    CHECK_STR(tab_label(w->tabs.p[at]), S("Mine"));
}

/**
 * Check that the shortcuts of commands and the key of the quick window know of each other.
 * @return (void)
 */
static void shortcuts(void) {
    KeyCombo k;
    CHECK(combo_parse(S("\xE2\x8C\x98O"), &k) && keys_owner(k) == CMD_OPEN_FILE);
    CHECK(*command_keys(CMD_QUICK_KEEP));
    CHECK_STR(str_c(command_keys(CMD_QUICK_KEEP)), str_c(command_keys(CMD_OPEN_FILE)));
    CHECK(combo_parse(S("ctrl+alt+b"), &k) && !keys_fixed(k));
    CHECK(!quick_key_set(S("control option b")) && keys_fixed(k));
    keys_choose(CMD_HISTORY, (KeyCombo){'j', KEY_CTRL | KEY_ALT});
    CHECK(quick_key_set(S("control option j")));
    CHECK_STR(str_c(app.prof.set.quick_key), S("ctrl+alt+b"));
    keys_reset(CMD_HISTORY);
    CHECK(!quick_key_set(S("")) && !keys_fixed(k));
}

/**
 * Test quick windows.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    bool busy;
    CHECK(scratch_new(dir, "test_quick") && app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    to_front(w);
    keys();
    summoning(w);
    escape();
    keeping(w);
    commands();
    sizes();
    bar();
    one_page();
    escape_bars();
    one_field();
    restarting(dir);
    arriving();
    into_tabs();
    crowd();
    shortcuts();
    pins_wait();
    anything();
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
