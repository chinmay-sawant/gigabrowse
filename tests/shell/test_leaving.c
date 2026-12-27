#define FAKE_ENGINE_NO_MAIN
#include "rows.h"
#include "../scratch.h"
#include "../../src/shell/links.h"
#include <unistd.h>

/**
 * Open another window with one page.
 * @return (Win*)
 */
static Win* other(void) {
    Win* w = win_new(NULL, false);
    win_resize(w, 1200, 800, 2);
    win_open(w, S("https://only.example/"), true, -1);
    settle(w);
    mouse(w, 'm', 700, 400, 0);
    return w;
}

/**
 * Bury what was closed, and check that the first window is the only one left and in order.
 * @param w (Win*)
 * @return (void)
 */
static void over(Win* w) {
    fake.closer = NULL;
    app_pump(1);
    app_pump(1);
    settle(w);
    CHECK(app.wins.n == 1 && app.wins.p[0] == w && sound(w));
}

/**
 * Click the address, and open the menu of a page, as the only page of a window closes itself.
 * @param w (Win*) a window that stays
 * @return (void)
 */
static void only_page(Win* w) {
    for (int side = 0; side < 2; side++) {
        app.prof.set.sidebar = side;
        Win* o               = other();
        Rect r               = side ? o->g.pill : o->g.addr_text;
        fake.closer          = win_tab(o)->page;
        mouse(o, 'd', r.x + 5, r.y + r.h / 2, 1);
        CHECK(o->closing);
        over(w);
    }

    Win* o            = other();
    const PageHost* h = fake_host(win_tab(o)->page);
    ContextInfo menu  = {.x = 10, .y = 10};
    win_focus(o, FOCUS_ADDR);
    h->context_menu(h->ud, &menu);
    fake.closer = win_tab(o)->page;
    win_mouse_down(o, 700, 400, 2, 1, (Mods){0}, 0, 0);
    CHECK(o->closing);
    over(w);
}

/**
 * Show a preview and turn it into a tab as one of the two pages closes itself.
 * @param w (Win*) a window that stays
 * @return (void)
 */
static void previews(Win* w) {
    Win* o      = other();
    fake.closer = win_tab(o)->page;
    peek_show(o, tab_make(o, S("https://peek.example/"), S("Peek")));
    CHECK(o->closing && !o->peek);
    over(w);
    for (int below = 0; below < 2; below++) {
        o = other();
        peek_show(o, tab_make(o, S("https://peek.example/"), S("Peek")));
        settle(o);
        size_t n    = o->tabs.n;
        fake.closer = below ? win_base(o)->page : o->peek->page;
        peek_expand(o, false);
        CHECK(o->closing || (!o->peek && o->tabs.n == n));
        fake.closer = NULL;
        app_pump(1);
        if (app.wins.n > 1)
            win_command(o, CMD_CLOSE_WINDOW);
        over(w);
    }
    o = other();
    peek_show(o, tab_make(o, S("https://peek.example/"), S("Peek")));
    fake.closer = win_base(o)->page;
    win_select(o, 0);
    CHECK(o->closing);
    over(w);
}

/**
 * Move a page into another window as it closes itself, and one whose neighbor does.
 * @param w (Win*) a window that stays
 * @return (void)
 */
static void moves(Win* w) {
    size_t n    = w->tabs.n;
    Win* q      = quick_open(S("https://quick.example/"));
    fake.closer = win_tab(q)->page;
    quick_keep(q, 0);
    CHECK(w->tabs.n == n && !win_tab(q));
    over(w);

    Win* o      = other();
    Tab* t      = win_open(o, S("https://moved.example/"), true, -1);
    fake.closer = o->tabs.p[0]->page;
    win_command(o, CMD_MOVE_TAB_WINDOW);
    fake.closer = NULL;
    app_pump(1);
    CHECK(o->tabs.n == 1 && win_tab(o) && win_tab(o) != t && sound(o) && t->win && t->win != o);
    while (app.wins.n > 1) {
        win_command(app.wins.p[1], CMD_CLOSE_WINDOW);
        app_pump(1);
    }
    over(w);
}

/**
 * Drag a tab over the page that was shown before and back, as the page of the tab closes itself.
 * @param w (Win*)
 * @return (void)
 */
static void dragged(Win* w) {
    win_open(w, S("https://a.example/"), true, -1);
    Tab* t = win_open(w, S("https://b.example/"), true, -1);
    win_select(w, tabs_find(w, t) - 1);
    settle(w);
    f32 y = t->ty + 16;
    mouse(w, 'm', 100, y, 0);
    mouse(w, 'd', 100, y, 1);
    CHECK(win_tab(w) == t);
    for (int i = 0; i < 30; i++)
        mouse(w, 'm', 100 + 25 * (f32)i, y, 0);
    CHECK(w->drag.on && win_tab(w) != t);
    fake.closer = t->page;
    mouse(w, 'm', 100, y, 0);
    CHECK(!t->win && !w->drag.on);
    mouse(w, 'u', 100, y, 1);
    over(w);

    t = win_open(w, S("https://b.example/"), true, -1);
    win_select(w, tabs_find(w, t) - 1);
    settle(w);
    y = t->ty + 16;
    mouse(w, 'm', 100, y, 0);
    mouse(w, 'd', 100, y, 1);
    const Rect a = w->g.area;
    mouse(w, 'm', 150, y, 0);
    mouse(w, 'm', a.x + a.w / 2, a.y + a.h / 2, 0);
    CHECK(w->drag.on && win_tab(w) != t && !w->panes.at);
    const Tab* stays = win_tab(w);
    fake.closer      = t->page;
    mouse(w, 'u', a.x + a.w / 2, a.y + a.h / 2, 1);
    CHECK(!t->win && stays->win == w);
    over(w);
}

/**
 * Remove a space while a page is previewed in one after it, and keep that page.
 * @param w (Win*)
 * @return (void)
 */
static void removed_space(Win* w) {
    while (space_count() < 3)
        vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Another"))});
    spaces_changed();
    space_select(w, 2);
    peek_show(w, tab_make(w, S("https://peek.example/"), S("Peek")));
    CHECK(w->peek->space == 2);
    space_drop(w, 1);
    CHECK(space_count() == 2 && w->space == 1 && w->peek->space == 1);
    peek_expand(w, false);
    settle(w);
    CHECK(sound(w));
}

/**
 * Keep the page of a quick window as a tab when there is no other window and it closes itself.
 * @return (void)
 */
static void kept_alone(void) {
    Win* q = quick_open(S("https://quick.example/"));
    while (app.wins.n > 1)
        win_command(app.wins.p[app.wins.p[0] == q], CMD_CLOSE_WINDOW);
    app_pump(1);
    fake.closer = win_tab(q)->page;
    quick_keep(q, 0);
    fake.closer = NULL;
    app_pump(1);
    CHECK(!app.wins.n);
}

/**
 * Drive a window.
 * @return (int)
 */
int main(void) {
    char dir[] = "/tmp/cbleaveXXXXXX";
    bool busy;
    CHECK(mkdtemp(dir) && app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    settle(w);
    only_page(w);
    previews(w);
    moves(w);
    dragged(w);
    removed_space(w);
    kept_alone();
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
