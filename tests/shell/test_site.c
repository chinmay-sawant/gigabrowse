#define FAKE_ENGINE_NO_MAIN
#include "../scratch.h"
#include "fake_engine.c"
#include "../../src/shell/kit.h"
#include "../../src/shell/motion.h"
#include "../../src/shell/window_priv.h"
#include "../test.h"

/**
 * Click a point with the left button.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
static void click_at(Win* w, f32 x, f32 y) {
    win_mouse_move(w, x, y, (Mods){0}, x, y);
    win_mouse_down(w, x, y, 0, 1, (Mods){0}, x, y);
    win_mouse_up(w, x, y, 0, 1, (Mods){0}, x, y);
    chrome_layout(w);
}

/**
 * Click the middle of a control.
 * @param w (Win*)
 * @param kind (u8)
 * @param i (int)
 * @return (void)
 */
static void press(Win* w, u8 kind, int i) {
    chrome_layout(w);
    Rect r = chrome_rect(w, (HitId){kind, i});
    CHECK(!rect_empty(r));
    click_at(w, r.x + r.w / 2, r.y + r.h / 2);
}

/**
 * Let time pass until nothing moves any more.
 * @param w (Win*)
 * @return (void)
 */
static void rest(Win* w) {
    for (int i = 0; i < 60; i++) {
        os_sleep(12);
        app_pump(1);
        win_frame(w, now_ms());
    }
}

/**
 * Tell whether the name of a part of the card contains a text.
 * @param w (Win*)
 * @param item (int)
 * @param text (const char*)
 * @return (bool)
 */
static bool says(Win* w, int item, const char* text) {
    Buf b = {0};
    site_name(w, item, &b);
    bool found = str_find(buf_str(&b), str_c(text)) >= 0;
    if (!found)
        fprintf(stderr, "got: " STR_FMT "\n", STR_ARG(buf_str(&b)));
    buf_free(&b);
    return found;
}

/**
 * Check that a click opens the card, that it fits, and what closes it.
 * @param w (Win*)
 * @return (void)
 */
static void opening(Win* w) {
    win_navigate(w, S("https://news.example.co.uk/x"));
    rest(w);
    press(w, H_SECURITY, 0);
    CHECK(w->focus == FOCUS_SITE && !w->site.ring && w->site.at == SITE_CARD);
    Rect r = w->g.site;
    CHECK(!rect_empty(r) && r.x >= 8 && r.y >= w->g.pill.y + w->g.pill.h);
    rest(w);
    CHECK(w->floats[L_POPUP].a == 1 && w->last_anim == 0);
    CHECK(says(w, SITE_CARD, "The connection is secure"));
    press(w, H_SECURITY, 0);
    CHECK(w->focus == FOCUS_PAGE && motion_look(w, L_POPUP).going);
    CHECK(chrome_hit(w, r.x + r.w - 10, r.y + 100).kind == H_PAGE);
    rest(w);
    CHECK(rect_empty(w->g.site) && rect_empty(chrome_layer_rect(w, L_POPUP)));
    press(w, H_SHIELD, 0);
    CHECK(w->focus == FOCUS_SITE && w->site.at == SITE_BLOCK);
    click_at(w, w->g.page.x + w->g.page.w - 30, 700);
    CHECK(w->focus == FOCUS_PAGE);
    win_command(w, CMD_SITE);
    CHECK(w->focus == FOCUS_SITE && w->site.ring);
    win_command(w, CMD_NEW_TAB);
    CHECK(w->focus == FOCUS_ADDR && w->bar == BAR_NEW_TAB);
    win_edit(w, "cancelOperation");
    win_command(w, CMD_SITE);
    win_open(w, S("https://other.example/"), true, -1);
    CHECK(w->focus == FOCUS_PAGE);
    chrome_layout(w);
    CHECK(rect_empty(w->g.site));
    win_close_tab(w, w->active);
    win_open(w, S(""), true, -1);
    bool ck;
    CHECK(!win_command_enabled(w, CMD_SITE, &ck));
    site_open(w, H_SECURITY);
    CHECK(w->focus == FOCUS_ADDR);
    win_edit(w, "cancelOperation");
    win_close_tab(w, w->active);
}

/**
 * Check that the keyboard reaches every control, and nothing of it reaches the page.
 * @param w (Win*)
 * @return (void)
 */
static void keyboard(Win* w) {
    win_command(w, CMD_SITE);
    static const u8 order[] = {SITE_ZOOM_OUT, SITE_ZOOM_RESET, SITE_ZOOM_IN,
                               SITE_CLEAR,    SITE_PERMITS,    SITE_FOLLOW,
                               SITE_LINKS,    SITE_BLOCK,      SITE_COPY};
    fake.n                  = 0;
    for (size_t i = 0; i < ARRAY_LEN(order); i++) {
        win_edit(w, i % 2 ? "insertTab" : "moveDown");
        CHECK(w->site.at == order[i]);
    }
    win_edit(w, "insertBacktab");
    CHECK(w->site.at == SITE_BLOCK);
    win_insert_text(w, S("x"));
    win_mark_text(w, S("y"), 0, 0);
    win_edit(w, "paste");
    CHECK(!fake.n && w->focus == FOCUS_SITE);
    for (int i = 0; i < 5; i++)
        win_edit(w, "moveUp");
    win_edit(w, "insertNewline");
    CHECK(w->site.at == SITE_ZOOM_IN && fabsf(page_zoom(win_tab(w)->page) - 1.1f) < .001f);
    CHECK(says(w, SITE_ZOOM_RESET, "110%"));
    press(w, H_SITE, SITE_ZOOM_RESET);
    CHECK(page_zoom(win_tab(w)->page) == 1 && !w->site.ring);
    win_edit(w, "cancelOperation");
    CHECK(w->focus == FOCUS_PAGE);
}

/**
 * Check that the count is that of the document alone, however it was loaded.
 * @param w (Win*)
 * @return (void)
 */
static void counting(Win* w) {
    Tab* t            = win_tab(w);
    const PageHost* h = fake_host(t->page);
    Str ad            = S("https://x.doubleclick.net/a");
    CHECK(h->block(t, ad, S("script")) && h->block(t, ad, S("script")) && t->blocked == 2);
    h->url(t, S("https://news.example.co.uk/moved"));
    h->loading(t, true, .1f);
    CHECK(h->block(t, ad, S("image")) && t->blocked == 3 && t->refused[0].n == 3);
    u32 first = page_document_id(t->page), second = first + 1000;
    for (int i = 0; i < 9; i++) {
        fake_show_document(t->page, second);
        CHECK(h->block(t, ad, S("script")) && t->blocked == i + 1);
        fake_show_document(t->page, first);
        CHECK(h->block(t, ad, S("script")) && t->blocked == i + 4);
    }
    win_command(w, CMD_RELOAD);
    CHECK(t->blocked == 0 && h->block(t, ad, S("script")) && t->refused[0].n == 1);
    win_navigate(w, S("https://news.example.co.uk/next"));
    CHECK(t->loading && t->blocked == 0);
    rest(w);
}

/**
 * Return how many requests to a host were refused on the page of a tab.
 * @param t (const Tab*)
 * @param host (const char*)
 * @return (int)
 */
static int refused_by(const Tab* t, const char* host) {
    const BlockedHost* v;
    int n;
    block_count(t, &v, &n);
    for (int i = 0; i < n; i++)
        if (!strcmp(v[i].host, host))
            return v[i].n;
    return 0;
}

/**
 * Check what is remembered of refused requests, and the switch.
 * @param w (Win*)
 * @return (void)
 */
static void blocking(Win* w) {
    Tab* t            = win_tab(w);
    const PageHost* h = fake_host(t->page);
    char url[128];
    CHECK(shield_width(w) == 26);
    for (int i = 0; i < 40; i++) {
        snprintf(url, sizeof url, "https://ads%d.doubleclick.net/x", i % 20 < 5 ? 0 : i % 20);
        CHECK(h->block(t, str_c(url), S("script")));
    }
    CHECK(t->blocked == 40);
    CHECK(refused_by(t, "ads0.doubleclick.net") == 10);
    CHECK(shield_width(w) > 26 && shield_width(w) < 50);
    press(w, H_SHIELD, 0);
    CHECK(w->g.site_lines == 6);
    f32 full = w->site.to_h;
    Rect it  = w->g.site_item[SITE_BLOCK];
    press(w, H_SITE, SITE_BLOCK);
    CHECK(!block_on(tab_url(t)) && w->focus == FOCUS_SITE);
    CHECK(t->loading && t->blocked == 0);
    CHECK(!w->toast.text || str_find(str_c(w->toast.text), S("rackers")) < 0);
    rest(w);
    CHECK(w->site.h < full && w->site.knob == 0 && shield_width(w) == 26);
    CHECK(!memcmp(&it, &w->g.site_item[SITE_BLOCK], sizeof it));
    press(w, H_SITE, SITE_BLOCK);
    CHECK(block_on(tab_url(t)));
    rest(w);
    memset(url, 'a', sizeof url);
    snprintf(url, sizeof url, "https://%060d.%020d.doubleclick.net/", 1, 2);
    block_note(t, str_c(url));
    CHECK(str_ends(str_c(t->refused[0].host), S(".doubleclick.net")) && t->refused[0].n == 1);
    app.prof.set.block = false;
    chrome_layout(w);
    CHECK(rect_empty(w->g.site_item[SITE_BLOCK]));
    app.prof.set.block = true;
    win_focus(w, FOCUS_PAGE);
}

/**
 * Check the switch that keeps other sites apart: on at first, for one site, and off for all.
 * @param w (Win*)
 * @return (void)
 */
static void following(Win* w) {
    Tab* t   = win_tab(w);
    Net* net = browser_net(app.b);
    CHECK(app.prof.set.no_follow && follow_barred(t));
    press(w, H_SECURITY, 0);
    CHECK(site_switch(w, SITE_FOLLOW));
    press(w, H_SITE, SITE_FOLLOW);
    CHECK(!net_protection(net, S("https://www.example.co.uk/")) && t->loading);
    CHECK(net_protection(net, S("https://example.org/")));
    CHECK(!site_switch(w, SITE_FOLLOW) && w->focus == FOCUS_SITE);
    rest(w);
    CHECK(w->site.bar == 0);
    press(w, H_SITE, SITE_FOLLOW);
    CHECK(follow_barred(t));
    app.prof.set.no_follow = false;
    follow_apply();
    chrome_layout(w);
    bool ck;
    CHECK(rect_empty(w->g.site_item[SITE_FOLLOW]) && !win_command_enabled(w, CMD_FOLLOW_SITE, &ck));
    CHECK(!net_protection(net, S("https://example.org/")));
    app.prof.set.no_follow = true;
    follow_apply();
    CHECK(net_protection(net, S("https://example.org/")));
    f32 high = w->h;
    win_resize(w, w->w, 320, 2);
    chrome_layout(w);
    CHECK(rect_empty(w->g.site_item[SITE_FOLLOW]) && !rect_empty(w->g.site_item[SITE_BLOCK]));
    win_resize(w, w->w, high, 2);
    win_focus(w, FOCUS_PAGE);
    rest(w);
}

/**
 * Check that clearing takes two presses in a row and spares other sites.
 * @param w (Win*)
 * @return (void)
 */
static void clearing(Win* w) {
    Net* net = browser_net(app.b);
    Url here, there;
    CHECK(url_parse(S("https://shop.example.co.uk/"), NULL, &here));
    CHECK(url_parse(S("https://example.org/"), NULL, &there));
    cookies_set(net, &here, S("a=1"), true);
    cookies_set(net, &there, S("b=2"), true);
    press(w, H_SECURITY, 0);
    CHECK(w->site.cookies == 1 && w->site.bytes + w->site.stored == 2050);
    CHECK(says(w, SITE_CLEAR, "1 cookie, 2 KB"));
    fake.n = 0;
    press(w, H_SITE, SITE_CLEAR);
    press(w, H_SITE, SITE_CLEAR);
    CHECK(w->site.sure > 0 && !fake.n);
    press(w, H_SITE, SITE_ZOOM_RESET);
    CHECK(w->site.sure == 0);
    press(w, H_SITE, SITE_CLEAR);
    rest(w);
    fake_host(win_tab(w)->page)->url(win_tab(w), S("https://other.example/"));
    chrome_layout(w);
    CHECK(w->site.sure == 0);
    fake_host(win_tab(w)->page)->url(win_tab(w), S("https://news.example.co.uk/x"));
    press(w, H_SITE, SITE_CLEAR);
    rest(w);
    win_key(w, &(KeyInfo){.key = S(" "), .repeat = true}, true);
    win_insert_text(w, S(" "));
    CHECK(w->site.sure > 0 && !fake.n);
    press(w, H_SITE, SITE_CLEAR);
    CHECK(w->site.sure == 0 && !w->site.cookies && !w->site.stored);
    CHECK(says(w, SITE_CLEAR, "Nothing stored"));
    ptrdiff_t dropped = str_find(buf_str(&fake.b), S("droprest"));
    CHECK(dropped >= 0 && str_find(buf_str(&fake.b), S("clearsite")) > dropped);
    Buf left = {0};
    cookies_get(net, &here, true, &left);
    CHECK(!left.n);
    cookies_get(net, &there, true, &left);
    CHECK_STR(buf_str(&left), S("b=2"));
    buf_free(&left);
    url_free(&here);
    url_free(&there);
    win_focus(w, FOCUS_PAGE);
}

/**
 * Check what the card says about pages that did not come over an encrypted connection.
 * @param w (Win*)
 * @return (void)
 */
static void arrivals(Win* w) {
    static const struct {
        const char *url, *says;
    } pages[] = {{"http://plain.example/", "The connection is not secure"},
                 {"http://localhost:8000/", "A server on this device"},
                 {"https://fail.example/", "The page did not load"},
                 {"http://127.0.0.1/", "A server on this device"},
                 {"http://127.example.com/", "The connection is not secure"},
                 {"file:///tmp/x.html", "A file on this device"},
                 {"about:blank", "A page without an address of its own"},
                 {"about:settings", "A page of this browser"}};

    for (size_t i = 0; i < ARRAY_LEN(pages); i++) {
        win_navigate(w, str_c(pages[i].url));
        rest(w);
        win_command(w, CMD_SITE);
        rest(w);
        CHECK(says(w, SITE_CARD, pages[i].says));
        Buf lock = {0};
        chrome_name(w, (HitId){H_SECURITY, 0}, &lock);
        CHECK_STR(buf_str(&lock), str_c(pages[i].says));
        buf_free(&lock);
        CHECK(w->site.at == (rect_empty(w->g.site_item[SITE_COPY]) ? SITE_ZOOM_OUT : SITE_COPY));
        bool web = str_starts(str_c(pages[i].url), S("http"));
        CHECK(web == !rect_empty(w->g.site_item[SITE_BLOCK]));
        win_focus(w, FOCUS_PAGE);
    }
    win_navigate(w, S("https://fail.example/"));
    rest(w);
    set_z(&win_tab(w)->danger, S("phishing fail.example"));
    win_command(w, CMD_SITE);
    rest(w);
    CHECK(says(w, SITE_CARD, "The page was not opened"));
    win_focus(w, FOCUS_PAGE);
    win_navigate(w, S("https://news.example.co.uk/x"));
    rest(w);
    for (fake_refused = 2; fake_refused < 4; fake_refused++) {
        win_command(w, CMD_SITE);
        rest(w);
        CHECK(says(w, SITE_CARD, "This site keeps checking or refusing you") == (fake_refused > 2));
        CHECK(!rect_empty(w->g.site_item[SITE_BLOCK]));
        win_focus(w, FOCUS_PAGE);
        rest(w);
    }
    fake_refused = 1;
    for (int by = 0; by < 2; by++) {
        block_note(win_tab(w), by ? S("https://js.datadome.co/tags.js")
                                  : S("https://www.google-analytics.com/a.js"));
        win_command(w, CMD_SITE);
        rest(w);
        CHECK(says(w, SITE_CARD, "Your lists may block the check of this site") == (by == 1));
        win_focus(w, FOCUS_PAGE);
        rest(w);
    }
    fake_refused = 0;
}

/**
 * Check that a download that begins does not put its panel over the card.
 * @param w (Win*)
 * @return (void)
 */
static void download(Win* w) {
    ScratchPath dir, path;
    CHECK(scratch_new(dir, "test_site"));
    snprintf(path, sizeof path, "%s/file", dir);
    CHECK(file_write(path, S("")));
    win_command(w, CMD_SITE);
    app_download(0, S("http://127.0.0.1:1/x"), S("x"), path);
    chrome_layout(w);
    CHECK(app.prof.dls.n == 1 && rect_empty(w->g.dlp) && !rect_empty(w->g.site));
    press(w, H_DOWNLOADS, 0);
    CHECK(w->focus == FOCUS_PAGE && !rect_empty(w->g.dlp));
    CHECK(win_key(w, &(KeyInfo){.key = S("Escape")}, true));
    chrome_layout(w);
    CHECK(rect_empty(w->g.dlp));
    CHECK(!win_key(w, &(KeyInfo){.key = S("Escape")}, true));
    rest(w);
    CHECK(scratch_free(dir));
}

/**
 * Check that the card stays in the window and near the address in all layouts.
 * @param w (Win*)
 * @return (void)
 */
static void places(Win* w) {
    static const Rect sizes[] = {{0, 0, 1200, 800}, {0, 0, 800, 600}, {0, 0, 420, 300}};
    for (int mode = 0; mode < 3; mode++) {
        app.prof.set.sidebar     = mode < 2;
        app.prof.set.side_hidden = mode == 1;
        for (size_t i = 0; i < ARRAY_LEN(sizes); i++) {
            win_resize(w, sizes[i].w, sizes[i].h, 2);
            win_mouse_leave(w);
            rest(w);
            site_open(w, i % 2 ? H_SHIELD : H_NONE);
            rest(w);
            Rect r = w->g.site, from = mode < 2 ? w->g.pill : w->g.addr;
            CHECK(r.x >= 8 && r.y >= 8 && r.x + r.w <= w->w - 8 && r.y + r.h <= w->h - 8);
            CHECK(r.x < from.x + from.w && r.x + r.w > from.x && from.x >= 0);
            CHECK(mode != 1 || w->side_a == 1);
            CHECK(mode != 1 || w->g.side.x == 0);
            win_focus(w, FOCUS_PAGE);
            rest(w);
            CHECK(mode != 1 || w->side_a == 0);
        }
    }
    app.prof.set.sidebar     = true;
    app.prof.set.side_hidden = false;
}

/**
 * Check the card together with the tabs used last, a folder that is being named and the preview of
 * a row.
 * @param w (Win*)
 * @return (void)
 */
static void together(Win* w) {
    Tab* a = win_tab(w);
    Tab* b = win_open(w, S("https://b.example/"), true, -1);
    rest(w);
    press(w, H_SECURITY, 0);
    switch_step(w, 1, false);
    switch_due(w, now_ms() + 1000);
    chrome_layout(w);
    CHECK(w->sw.shown && w->focus == FOCUS_SITE);
    Rect p = chrome_layer_rect(w, L_POPUP);
    CHECK(p.x < w->sw.card.x && p.w > w->sw.card.w);
    switch_end(w, false);
    CHECK(win_tab(w) == b && w->focus == FOCUS_SITE);
    switch_step(w, 1, false);
    switch_end(w, true);
    chrome_layout(w);
    CHECK(win_tab(w) == a && w->focus == FOCUS_PAGE && rect_empty(w->g.site));

    win_command(w, CMD_SITE);
    int row = tabs_find(w, b);
    Rect r  = w->g.site;
    win_resize(w, 1200, 1100, 2);
    w->hover   = (HitId){H_TAB, row};
    w->hover_t = now_ms() - 5000;
    app_pump(1);
    CHECK(!w->tip_on && !rect_empty(r));
    win_focus(w, FOCUS_PAGE);

    folder_new(w, a);
    CHECK(folder_renaming(w) != NULL);
    press(w, H_SHIELD, 0);
    CHECK(!folder_renaming(w) && w->focus == FOCUS_SITE);
    win_press(w, (HitId){H_DOWNLOADS, 0});
    CHECK(w->focus == FOCUS_PAGE);
    win_close_popups(w);
    folder_remove(w, 0);

    win_resize(w, 1200, 800, 2);
    rest(w);
}

/**
 * Press random places and keys and run random commands around the card; nothing may break. Copying
 * is left out, as there is only one clipboard.
 * @param w (Win*)
 * @return (void)
 */
static void anything(Win* w) {
    static const int cmds[] = {CMD_SITE,    CMD_SITE,      CMD_SITE,         CMD_SPLIT,
                               CMD_SIDEBAR, CMD_CLOSE_TAB, CMD_SIDEBAR_MODE, CMD_FIND,
                               CMD_RELOAD,  CMD_DOWNLOADS, CMD_BLOCK_SITE,   CMD_FOLLOW_SITE};

    static const char* const keys[] = {"insertTab", "insertBacktab", "moveDown", "insertNewline",
                                       " ",         "insertNewline"};
    static const char* const urls[] = {"https://r.example/", "http://b.example/", "about:settings",
                                       ""};
    bool ok                         = true;
    int open                        = 0;
    srand(5);
    for (int i = 0; i < 6000 && ok; i++) {
        int k = rand() % 16;
        if (k < 3)
            win_command(w, cmds[(size_t)rand() % ARRAY_LEN(cmds)]);
        else if (k == 3 || w->tabs.n < 2)
            win_open(w, str_c(urls[rand() % 4]), rand() % 2, -1);
        else if (k == 4)
            peek_show(w, tab_make(w, S("https://p.example/"), S("")));
        else if (k == 5)
            win_resize(w, (f32)(420 + rand() % 900), (f32)(300 + rand() % 600), 2);
        else if (k < 12 && w->focus == FOCUS_SITE) {
            const char* key = keys[(size_t)rand() % ARRAY_LEN(keys)];
            if (w->site.at != SITE_COPY || key[0] == 'm' || strstr(key, "ab"))
                win_edit(w, key);
        } else {
            Rect in = w->focus == FOCUS_SITE && rand() % 3 ? w->g.site : (Rect){0, 0, w->w, w->h};
            f32 x   = in.x + (f32)(rand() % 100) / 100 * in.w,
                y   = in.y + (f32)(rand() % 100) / 100 * in.h;
            HitId h = chrome_hit(w, x, y);
            if (h.kind != H_SITE || h.i != SITE_COPY)
                click_at(w, x, y);
        }
        app_pump(1);
        win_frame(w, now_ms());
        Rect q = w->g.site;
        open += w->focus == FOCUS_SITE;
        ok = app.wins.n == 1 && w->tabs.n && w->site.at < SITE__N && w->floats[L_POPUP].a >= 0 &&
             w->floats[L_POPUP].a <= 1 && (rect_empty(q) || (q.x >= 0 && q.x + q.w <= w->w));
    }
    CHECK(ok && open > 600);
}

/**
 * Press beside the card when all pages close their tab as they get the keyboard back.
 * @param w (Win*) is gone after this
 * @return (void)
 */
static void closing(Win* w) {
    win_resize(w, 1200, 800, 2);
    win_open(w, S("https://a.example/"), true, -1);
    Tab* b = win_open(w, S("https://b.example/"), true, -1);
    win_command(w, CMD_SITE);
    chrome_layout(w);
    CHECK(w->focus == FOCUS_SITE);
    fake.closes_focused = true;
    win_mouse_down(w, w->w - 30, w->h - 30, 0, 1, (Mods){0}, 0, 0);
    fake.closes_focused = false;
    CHECK(tabs_find(w, b) < 0);
    app_pump(1);
}

/**
 * Check that the card does not wait for what is on disk, and that a search may outlive it.
 * @param w (Win*)
 * @return (void)
 */
static void looking(Win* w) {
    win_navigate(w, S("https://news.example.co.uk/x"));
    rest(w);
    press(w, H_SECURITY, 0);
    CHECK(w->site.look && !w->site.stored);
    CHECK(says(w, SITE_CLEAR, "Looking") && rect_empty(w->g.site_item[SITE_CLEAR]));
    rest(w);
    CHECK(!w->site.look && says(w, SITE_CLEAR, "2 KB of site data"));
    CHECK(!rect_empty(w->g.site_item[SITE_CLEAR]) && w->last_anim == 0);
    press(w, H_SITE, SITE_BLOCK);
    CHECK(w->site.look && says(w, SITE_CLEAR, "2 KB"));
    for (int i = 0; i < 5; i++)
        press(w, H_SECURITY, 0);
    CHECK(w->focus == FOCUS_PAGE && w->site.look);
}

/**
 * Test the card about the site.
 * @return (int)
 */
int main(void) {
    bool busy;
    fake_with_net = true;
    CHECK(app_init(NULL, false, &busy));
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 1);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    opening(w);
    keyboard(w);
    counting(w);
    blocking(w);
    following(w);
    clearing(w);
    arrivals(w);
    download(w);
    places(w);
    together(w);
    anything(w);
    closing(w);
    app_free();
    ScratchPath dir;
    CHECK(scratch_new(dir, "test_site") && app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    win_resize(app.wins.p[0], 1200, 800, 2);
    looking(app.wins.p[0]);
    app_free();
    os_sleep(400);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
