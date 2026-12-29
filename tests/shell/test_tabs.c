#define FAKE_ENGINE_NO_MAIN
#include "../scratch.h"
#include "fake_engine.c"
#include "../../src/shell/window_priv.h"
#include "../test.h"

/**
 * Open an address in a tab at the end and return the tab.
 * @param w (Win*)
 * @param url (const char*)
 * @return (Tab*)
 */
static Tab* open_tab(Win* w, const char* url) { return win_open(w, str_c(url), true, -1); }

/**
 * Lay the window out and run its animations to their end.
 * @param w (Win*)
 * @return (void)
 */
static void settle(Win* w) {
    chrome_layout(w);
    chrome_settle(w);
}

/**
 * Press, move or release the left button.
 * @param w (Win*)
 * @param what (char) 'd' down, 'm' move, 'u' up
 * @param x (f32)
 * @param y (f32)
 * @param m (Mods)
 * @return (void)
 */
static void mouse(Win* w, char what, f32 x, f32 y, Mods m) {
    if (what == 'd')
        win_mouse_down(w, x, y, 0, 1, m, x, y);
    else if (what == 'u')
        win_mouse_up(w, x, y, 0, 1, m, x, y);
    else
        win_mouse_move(w, x, y, m, x, y);
}

/**
 * Click the middle of a rectangle.
 * @param w (Win*)
 * @param r (Rect)
 * @return (void)
 */
static void press(Win* w, Rect r) {
    f32 x = r.x + r.w / 2, y = r.y + r.h / 2;
    mouse(w, 'm', x, y, (Mods){0});
    mouse(w, 'd', x, y, (Mods){0});
    mouse(w, 'u', x, y, (Mods){0});
}

/**
 * Drag a tab from its row to a point.
 * @param w (Win*)
 * @param t (Tab*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
static void drag(Win* w, Tab* t, f32 x, f32 y) {
    settle(w);
    f32 x0 = t->tx + 60, y0 = t->ty + 16;
    mouse(w, 'm', x0, y0, (Mods){0});
    mouse(w, 'd', x0, y0, (Mods){0});
    for (int i = 1; i <= 4; i++) {
        mouse(w, 'm', x0 + (x - x0) * (f32)i / 4, y0 + (y - y0) * (f32)i / 4, (Mods){0});
        win_frame(w, now_ms());
    }
    mouse(w, 'u', x, y, (Mods){0});
    settle(w);
}

/**
 * Let pages finish loading and what is due happen.
 * @param w (Win*)
 * @return (void)
 */
static void rest(Win* w) {
    os_sleep(60);
    app_pump(1);
    win_frame(w, now_ms());
    app_pump(1);
    settle(w);
}

/**
 * Close every tab but a new empty one.
 * @param w (Win*)
 * @return (void)
 */
static void start_over(Win* w) {
    Tab* keep = win_open(w, S(""), true, -1);
    for (int i = (int)w->tabs.n; i-- > 0;)
        if (w->tabs.p[i] != keep)
            win_close_tab(w, i);
    app_pump(1);
    settle(w);
    CHECK(w->tabs.n == 1 && w->tabs.p[0] == keep);
}

/**
 * Check that the page has all of the window beside the sidebar, and what hiding and widening do.
 * @param w (Win*) 1200 by 800
 * @return (void)
 */
static void sidebar(Win* w) {
    settle(w);
    Geom* g = &w->g;
    CHECK(w->mx < 0 && w->my < 0);
    CHECK(app.prof.set.sidebar && g->side.w == app.prof.set.side_w);
    CHECK(g->page.y == 6 && g->page.x >= g->side.w && g->page.x + g->page.w == 1194);
    int pw, ph;
    f32 dpr;
    fake_size(win_tab(w)->page, &pw, &ph, &dpr);
    CHECK(pw == (int)g->page.w && ph == (int)g->page.h);
    CHECK(chrome_hit(w, g->reload.x + 5, g->reload.y + 5).kind == H_RELOAD);
    CHECK(chrome_hit(w, g->page.x + 50, 300).kind == H_PAGE);
    f32 edge = g->side.w;
    mouse(w, 'm', edge, 400, (Mods){0});
    CHECK(w->hover.kind == H_SIDE_EDGE && w->cursor == CUR_COL_RESIZE);
    mouse(w, 'd', edge, 400, (Mods){0});
    mouse(w, 'm', 320, 400, (Mods){0});
    mouse(w, 'm', 9000, 400, (Mods){0});
    CHECK(app.prof.set.side_w == 400);
    mouse(w, 'm', 300, 400, (Mods){0});
    mouse(w, 'u', 300, 400, (Mods){0});
    CHECK(app.prof.set.side_w == 300);
    win_command(w, CMD_SIDEBAR);
    settle(w);
    CHECK(app.prof.set.side_hidden && g->page.x == 6);
    os_sleep(20);
    rest(w);
    CHECK(!w->side_open);
    mouse(w, 'm', 2, 400, (Mods){0});
    CHECK(!w->side_open);
    os_sleep(150);
    rest(w);
    CHECK(w->side_open);
    mouse(w, 'm', 700, 400, (Mods){0});
    os_sleep(290);
    rest(w);
    CHECK(!w->side_open);
    win_command(w, CMD_SIDEBAR);
    app.prof.set.side_w = 244;
    settle(w);
    CHECK(g->page.x == 244);
}

/**
 * Check pinning by command and by dragging, and that closing a pinned tab puts it to sleep.
 * @param w (Win*)
 * @return (void)
 */
static void pins(Win* w) {
    start_over(w);
    Tab *a = open_tab(w, "https://a.example/"), *b = open_tab(w, "https://b.example/"),
        *c = open_tab(w, "https://c.example/");
    win_command(w, CMD_PIN);
    CHECK(c->pinned && w->tabs.p[0] == c && win_tab(w) == c);
    CHECK_STR(str_c(c->home), S("https://c.example/"));
    settle(w);
    CHECK(c->ty < w->g.line.y && a->ty > w->g.line.y);
    drag(w, b, 100, c->ty + 40);
    CHECK(b->pinned && w->tabs.p[1] == b && tabs_count(w, true) == 2);
    CHECK(w->hover.kind == H_TAB && w->hover.i == 1);
    drag(w, b, 100, a->ty + 40);
    CHECK(!b->pinned && !b->home && tabs_count(w, true) == 1);
    win_select(w, 0);
    fake_host(c->page)->title(c, S("Home of C"));
    win_navigate(w, S("https://c.example/deep"));
    fake_host(c->page)->title(c, S("Deep inside"));
    win_command(w, CMD_CLOSE_TAB);
    CHECK(tabs_find(w, c) == 0 && !c->page && win_tab(w) != c);
    CHECK_STR(str_c(c->url), S("https://c.example/"));
    CHECK_STR(str_c(c->title), S("Home of C"));
    win_select(w, 0);
    CHECK(c->page != NULL);
    fake_host(c->page)->title(c, S("C as it is today"));
    win_navigate(w, S("https://else.example/"));
    fake_host(c->page)->title(c, S("Elsewhere"));
    win_command(w, CMD_CLOSE_TAB);
    CHECK_STR(str_c(c->url), S("https://c.example/"));
    CHECK_STR(str_c(c->title), S("C as it is today"));
    win_select(w, 0);
    win_command(w, CMD_PIN);
    CHECK(!c->pinned && tabs_count(w, true) == 0);
}

/**
 * Check what tidying up closes, that it spares pinned and active tabs, and that Undo restores all.
 * @param w (Win*)
 * @return (void)
 */
static void tidying(Win* w) {
    start_over(w);
    Tab* pin = open_tab(w, "https://one.example/");
    win_command(w, CMD_PIN);
    Tab* old = open_tab(w, "https://old.example/");
    open_tab(w, "https://two.example/");
    open_tab(w, "https://keep.example/");
    Tab* two = open_tab(w, "https://two.example/");
    old->seen -= 25 * 36e5;
    pin->seen -= 90 * 36e5;
    rest(w);
    w->tidy_t = 0;
    CHECK(tidy_count(w) == 3);
    settle(w);
    CHECK(!rect_empty(w->g.tidy));
    press(w, w->g.tidy);
    CHECK(w->tabs.n == 3 && w->tabs.p[0] == pin && win_tab(w) == two);
    CHECK_STR(str_c(w->toast.text), S("Closed 3 tabs"));
    CHECK(w->toast.undo == 2);
    settle(w);
    win_frame(w, now_ms());
    win_frame(w, now_ms() + 400);
    settle(w);
    press(w, w->g.toast_act);
    CHECK(w->tabs.n == 5 && win_tab(w) == two);
    CHECK_STR(str_c(w->tabs.p[1]->url), S("https://old.example/"));
    CHECK_STR(str_c(w->tabs.p[2]->url), S("https://two.example/"));
    CHECK_STR(str_c(w->tabs.p[3]->url), S("https://keep.example/"));
    Tab* brought  = win_open(w, S("https://brought.example/"), false, -1);
    brought->seen = SEEN_NEVER;
    win_tidy(w);
    CHECK(tabs_find(w, brought) >= 0);
}

/**
 * Check that a space shows its own tabs only and remembers which one was used last.
 * @param w (Win*)
 * @return (void)
 */
static void spaces(Win* w) {
    start_over(w);
    Tab *a = open_tab(w, "https://home1.example/"), *b = open_tab(w, "https://home2.example/");
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Home")), .color = 0});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Work")), .color = 1});
    CHECK(space_count() == 2);
    win_select(w, tabs_find(w, a));
    win_command(w, CMD_SPACE_NEXT);
    CHECK(w->space == 1 && pages_is_new_tab(str_c(win_tab(w)->url)));
    Tab* c = open_tab(w, "https://work.example/");
    CHECK(c->space == 1 && tab_shown(w, c) && !tab_shown(w, a) && tabs_count(w, false) == 2);
    settle(w);
    win_frame(w, now_ms());
    CHECK(a->tw == 0 && c->tw > 0 && w->g.ndots == 2);
    press(w, w->g.dots[0]);
    CHECK(w->space == 0 && win_tab(w) == a);
    win_frame(w, now_ms());
    CHECK(a->tw > 0 && a->vw == a->tw && a->vy == a->ty && b->vy == b->ty);
    win_command(w, CMD_NEXT_TAB);
    CHECK(win_tab(w) == b);
    win_command(w, CMD_SPACE_PREV);
    CHECK(w->space == 1 && win_tab(w) == c);
    win_select(w, tabs_find(w, a));
    CHECK(w->space == 0);
}

/**
 * Check that a drag does not keep the tab that was in front of it when that tab is closed.
 * @param w (Win*)
 * @return (void)
 */
static void drag_after_close(Win* w) {
    start_over(w);
    Tab* a = w->tabs.p[0];
    Tab* b = win_open(w, S(""), true, -1);
    Tab* c = win_open(w, S(""), true, -1);
    drag_start(w, c, 100, 100, b);
    win_close_tab(w, tabs_find(w, b));
    CHECK(w->drag.from == NULL);
    CHECK(!w->drag.on || w->drag.tab == c);
    win_close_tab(w, tabs_find(w, c));
    CHECK(!w->drag.on);
    app_pump(1);
    settle(w);
    CHECK(tabs_find(w, a) >= 0);
}

/**
 * Check showing two tabs side by side: which has the input, moving the edge, ending it, dropping.
 * @param w (Win*)
 * @return (void)
 */
static void split_view(Win* w) {
    start_over(w);
    Tab *a = open_tab(w, "https://left.example/"), *b = open_tab(w, "https://right.example/");
    split_add(w, a, b, EDGE_RIGHT, false);
    settle(w);
    Geom* g = &w->g;
    CHECK(win_tab(w) == b && split_tab(b, 0) == a && split_pane(b) == 1);
    CHECK(win_shown(w, L_PAGE2) == a);
    CHECK(g->rest[0].x < g->page.x && fabsf(g->page.w - g->rest[0].w) < 2);
    int pw, ph;
    f32 dpr;
    fake_size(a->page, &pw, &ph, &dpr);
    CHECK(pw == (int)g->rest[0].w);
    press(w, (Rect){g->rest[0].x + 40, 300, 10, 10});
    CHECK(win_tab(w) == a);
    settle(w);
    CHECK(g->page.x < g->rest[0].x);
    f32 mid = g->panes.bar[0].r.x + g->panes.bar[0].r.w / 2;
    mouse(w, 'm', mid, 300, (Mods){0});
    CHECK(w->hover.kind == H_SPLIT_BAR);
    mouse(w, 'd', mid, 300, (Mods){0});
    mouse(w, 'm', mid + 150, 300, (Mods){0});
    mouse(w, 'u', mid + 150, 300, (Mods){0});
    settle(w);
    CHECK(g->page.w > g->rest[0].w + 200);
    win_command(w, CMD_PANES_APART);
    CHECK(!a->split && !b->split && !win_shown(w, L_PAGE2));
    drag(w, b, g->area.x + g->area.w * .9f, 300);
    CHECK(split_tab(a, 1) == b && win_tab(w) == b);
    win_command(w, CMD_CLOSE_TAB);
    CHECK(!a->split && win_tab(w) == a);
    app_pump(1);
}

/**
 * Check a preview: it is no tab, takes the input, and can be closed or become a tab.
 * @param w (Win*)
 * @return (void)
 */
static void preview(Win* w) {
    start_over(w);
    Tab* a   = open_tab(w, "https://list.example/");
    size_t n = w->tabs.n;
    CHECK(fake_host(a->page)->open != NULL);
    w->want_peek = true;
    fake_host(a->page)->open(a, S("https://item.example/"), S(""), true);
    w->want_peek = false;
    settle(w);
    Tab* p = w->peek;
    CHECK(p && w->tabs.n == n && win_tab(w) == p && win_base(w) == a);
    CHECK(w->g.peek.w < w->g.area.w && win_shown(w, L_PAGE) == p);
    press(w, (Rect){w->g.area.x + 4, 400, 4, 4});
    CHECK(!w->peek && win_tab(w) == a);
    app_pump(1);
    peek_show(w, tab_make(w, S("https://item.example/"), S("")));
    p = w->peek;
    win_command(w, CMD_PEEK_OPEN);
    CHECK(!w->peek && w->tabs.n == n + 1 && win_tab(w) == p && tabs_find(w, p) == w->active);
    peek_show(w, tab_make(w, S("https://other.example/"), S("")));
    win_command(w, CMD_CLOSE_TAB);
    CHECK(!w->peek && w->tabs.n == n + 1);
    app_pump(1);
}

/**
 * Tell whether the first suggestion is of a kind and has a title.
 * @param w (Win*)
 * @param kind (int)
 * @param title (const char*)
 * @return (bool)
 */
static bool first(Win* w, int kind, const char* title) {
    if (!w->omni.n || w->omni.s[0].kind != kind || strcmp(w->omni.s[0].title, title))
        fprintf(stderr, "  first of %d: %s\n", w->omni.n, w->omni.n ? w->omni.s[0].title : "");
    return w->omni.n && w->omni.s[0].kind == kind && !strcmp(w->omni.s[0].title, title);
}

/**
 * Check the command bar: open tabs and commands are found, and nothing happens before Return.
 * @param w (Win*)
 * @return (void)
 */
static void command_bar(Win* w) {
    start_over(w);
    Tab* a = open_tab(w, "https://alpha.example/");
    open_tab(w, "https://beta.example/");
    size_t n = w->tabs.n;
    win_command(w, CMD_NEW_TAB);
    settle(w);
    CHECK(w->tabs.n == n && w->bar == BAR_NEW_TAB && !rect_empty(w->g.card));
    CHECK(w->omni.open && w->omni.n >= 1);
    win_insert_text(w, S("alpha"));
    CHECK(w->omni.s[0].tab == a->id || w->omni.s[1].tab == a->id);
    win_edit(w, "cancelOperation");
    win_edit(w, "cancelOperation");
    CHECK(w->bar == BAR_EDIT && w->focus == FOCUS_PAGE && w->tabs.n == n);
    win_command(w, CMD_NEW_TAB);
    win_insert_text(w, S("pin"));
    CHECK(first(w, SUG_SEARCH, "pin"));
    win_edit(w, "moveDown");
    CHECK(w->omni.s[1].kind == SUG_CMD && w->omni.s[1].tab == CMD_PIN);
    win_edit(w, "insertNewline");
    CHECK(win_tab(w)->pinned && w->tabs.n == n);
    win_command(w, CMD_NEW_TAB);
    win_insert_text(w, S("gamma.org"));
    win_edit(w, "insertNewline");
    CHECK(w->tabs.n == n + 1);
    CHECK_STR(str_c(win_tab(w)->url), S("https://gamma.org/"));
    win_command(w, CMD_SPLIT);
    CHECK(w->bar == BAR_SPLIT);
    win_insert_text(w, S("alpha"));
    CHECK(w->omni.s[0].tab == a->id);
    win_edit(w, "insertNewline");
    CHECK(w->tabs.n == n + 1 && split_count(a) == 2);
}

/**
 * Check what the blocker refuses, that it can be turned off for a site, and that it counts.
 * @param w (Win*)
 * @return (void)
 */
static void blocker(Win* w) {
    Str page = S("https://news.example.co.uk/x"), ad = S("https://ads.g.doubleclick.net/i.js");
    CHECK(block_wants(page, ad, S("script")));
    CHECK(!block_wants(page, ad, S("document")));
    CHECK(!block_wants(page, S("https://notdoubleclick.net/"), S("script")));
    CHECK(block_wants(page, S("https://ads.stickyadstv.com/user-matching"), S("script")));
    CHECK(!block_wants(page, S("https://cdn.example.co.uk/ads.js"), S("script")));
    CHECK(!block_wants(S("https://doubleclick.net/"), ad, S("script")));
    CHECK(!block_wants(page, S("data:text/plain,x"), S("image")));
    start_over(w);
    Tab* t            = open_tab(w, "https://news.example.co.uk/x");
    const PageHost* h = fake_host(t->page);
    CHECK(h->block(t, ad, S("script")) && h->block(t, ad, S("image")) && t->blocked == 2);
    Sheet* sheets[4];
    CHECK(h->common_sheet(t, page) && h->common_sheet(t, page) == lists_common_sheet(page));
    CHECK(h->user_sheets(t, page, true, sheets, 4) == 0);
    CHECK(h->user_sheets(t, S("about:newtab"), true, sheets, 4) == 0);
    win_command(w, CMD_BLOCK_SITE);
    CHECK(!block_on(page) && !block_on(S("https://other.example.co.uk/")) &&
          block_on(S("https://example.org/")));
    CHECK(!h->block(t, ad, S("script")) && !h->common_sheet(t, page));
    win_command(w, CMD_BLOCK_SITE);
    CHECK(block_on(page));
    app.prof.set.block = false;
    CHECK(!block_on(page));
    app.prof.set.block = true;
}

/**
 * Check that pins, spaces, a split view and settings are there after a restart.
 * @param w (Win*)
 * @param dir (const char*) profile directory
 * @return (void)
 */
static void restart(Win* w, const char* dir) {
    start_over(w);
    open_tab(w, "https://pin.example/");
    win_command(w, CMD_PIN);
    Tab *a = open_tab(w, "https://a.example/"), *b = open_tab(w, "https://b.example/");
    split_add(w, a, b, EDGE_RIGHT, false);
    win_command(w, CMD_SPACE_NEXT);
    open_tab(w, "about:history");
    open_tab(w, "https://work.example/");
    block_set_site(S("https://trusted.example/"), false);
    app.prof.set.side_w = 260;
    profile_save_settings(&app.prof);
    size_t n = w->tabs.n;
    app_save_session();
    app_free();
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 1);
    w = app.wins.p[0];
    CHECK(w->tabs.n == n && w->space == 1 && space_count() == 2);
    CHECK_STR(space_name(1), S("Work"));
    CHECK_STR(str_c(win_tab(w)->url), S("https://work.example/"));
    CHECK(w->tabs.p[0]->pinned && !w->tabs.p[0]->page && w->tabs.p[0]->home);
    CHECK(app.prof.set.side_w == 260 && !block_on(S("https://trusted.example/")));
    int pairs = 0;
    for (size_t i = 0; i < w->tabs.n; i++)
        pairs += split_count(w->tabs.p[i]) == 2;
    CHECK(pairs == 2);
    fake.b.n = 0;
    win_command(w, CMD_HISTORY);
    CHECK(w->tabs.n == n && win_tab(w)->page && str_find(buf_str(&fake.b), S("reload")) < 0);
    win_command(w, CMD_HISTORY);
    CHECK(w->tabs.n == n && str_find(buf_str(&fake.b), S("reload")) < 0);
    win_command(w, CMD_SETTINGS);
    win_command(w, CMD_SETTINGS);
    CHECK(str_find(buf_str(&fake.b), S("reload")) >= 0);
}

/**
 * Tell whether the tabs of a window are in order: pins first, halves that agree, the right space.
 * @param w (Win*)
 * @return (bool)
 */
static bool sound(Win* w) {
    bool ok =
        w->tabs.n && win_tab(w) && w->active < (int)w->tabs.n && win_base(w)->space == w->space;
    for (size_t k = 0; k < w->tabs.n; k++) {
        Tab* t = w->tabs.p[k];
        ok     = ok && split_tab(t, split_pane(t)) == t &&
             (!k || !t->pinned || w->tabs.p[k - 1]->pinned);
    }
    return ok;
}

/**
 * Press random places and run random commands; nothing may break.
 * @param w (Win*)
 * @return (void)
 */
static void anything(Win* w) {
    static const int cmds[] = {
        CMD_PIN,        CMD_TIDY,         CMD_SPLIT,        CMD_PEEK_OPEN,
        CMD_SIDEBAR,    CMD_NEW_TAB,      CMD_CLOSE_TAB,    CMD_REOPEN,
        CMD_NEXT_TAB,   CMD_SPACE_NEXT,   CMD_SIDEBAR_MODE, CMD_LOCATION,
        CMD_BLOCK_SITE, CMD_SLEEP_OTHERS, CMD_STYLE_SITE,   CMD_HIDE_ELEMENT};
    char* seed = getenv("SEED");
    srand(seed ? (unsigned)atoi(seed) : 11);
    bool ok = true;
    for (int i = 0; i < 6000 && app.wins.n && !w->closing; i++) {
        f32 x = (f32)(rand() % 1200), y = (f32)(rand() % 800);
        int r = rand() % 12;
        if (r < 3)
            win_command(w, cmds[(size_t)rand() % ARRAY_LEN(cmds)]);
        else if (r == 3)
            win_open(w, S("https://r.example/"), rand() % 2, -1);
        else if (r == 4 && w->tabs.n && !w->peek)
            peek_show(w, tab_make(w, S("https://p.example/"), S("")));
        else if (r == 5)
            win_edit(w, rand() % 2 ? "insertNewline" : "cancelOperation");
        else {
            static const char what[] = {'d', 'm', 'u'};
            if (r < 9 && w->g.side.w > 0)
                x = (f32)(rand() % 240);
            mouse(w, what[r % 3], x, y, (Mods){0});
        }
        while (app.wins.n > 1)
            win_command(app.wins.p[app.wins.p[0] == w], CMD_CLOSE_WINDOW);
        app_pump(1);
        if (!app.wins.n)
            break;
        win_frame(w, now_ms());
        ok = ok && sound(w);
    }
    CHECK(ok);
}

/**
 * Drive a window with the sidebar.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    if (!scratch_new(dir, "cbtabs"))
        return 1;
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 1);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    sidebar(w);
    pins(w);
    tidying(w);
    spaces(w);
    split_view(w);
    drag_after_close(w);
    preview(w);
    command_bar(w);
    blocker(w);
    restart(w, dir);
    if (app.wins.n) {
        win_resize(app.wins.p[0], 1200, 800, 2);
        anything(app.wins.p[0]);
    }
    app_free();
    scratch_free(dir);
    TEST_DONE();
}
