#define FAKE_ENGINE_NO_MAIN
#include "fake_engine.c"
#include "../../src/shell/cocoa.c"
#pragma clang diagnostic ignored "-Wunused-function"
#include "hidden.h"
#include "../../src/shell/window_priv.h"
#include "../test.h"

#define ESCAPE "cancelOperation"

/**
 * Tell whether two rects are the same.
 * @param a (Rect)
 * @param b (Rect)
 * @return (bool)
 */
static bool same(Rect a, Rect b) { return !memcmp(&a, &b, sizeof a); }

/**
 * Lay out and draw the window now, with all loading over: the pages of this engine never end it.
 * @param w (Win*)
 * @return (void)
 */
static void draw(Win* w) {
    for (size_t i = 0; i < w->tabs.n; i++) {
        w->tabs.p[i]->loading = false;
        w->tabs.p[i]->bar_a   = 0;
    }
    chrome_layout(w);
    render(w->plat);
}

/**
 * Tell whether the page has the whole window and nothing of the frame is drawn.
 * @param w (Win*)
 * @return (bool)
 */
static bool whole(Win* w) {
    draw(w);
    return same(w->g.page, (Rect){0, 0, w->w, w->h}) && chrome_radius(w, L_PAGE) == 0 &&
           rect_empty(chrome_layer_rect(w, L_CHROME));
}

/**
 * Tell whether the window buttons are hidden.
 * @param w (Win*)
 * @return (bool)
 */
static bool no_lights(Win* w) {
    int n = 0;
    for (long i = 0; i < 3; i++)
        n += MSG(BOOL, MSG(id, ((PWin*)w->plat)->window, "standardWindowButton:", i), "isHidden");
    CHECK(n == 0 || n == 3);
    return n == 3;
}

/**
 * Move the pointer and let time pass.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param ms (f64)
 * @return (void)
 */
static void point(Win* w, f32 x, f32 y, f64 ms) {
    win_mouse_move(w, x, y, (Mods){0}, x, y);
    reveal_tick(w, now_ms() + ms);
    fullpage_tick(w, now_ms() + ms);
    draw(w);
}

/**
 * Tell whether a command has a check mark.
 * @param w (Win*)
 * @param cmd (int)
 * @return (bool)
 */
static bool ticked(Win* w, int cmd) {
    bool on;
    return win_command_enabled(w, cmd, &on) && on;
}

/**
 * Check that turning the view on and off leaves the sidebar, its width and the bars as they were.
 * @param w (Win*)
 * @return (void)
 */
static void there_and_back(Win* w) {
    for (int mode = 0; mode < 4; mode++) {
        app.prof.set.sidebar       = mode < 2;
        app.prof.set.side_hidden   = mode == 1;
        app.prof.set.side_w        = 260;
        app.prof.set.bookmarks_bar = mode == 3;
        w->side_a                  = 0;
        draw(w);
        const Rect page = w->g.page, side = w->g.side;
        CHECK(!same(page, (Rect){0, 0, w->w, w->h}) && !ticked(w, CMD_FULL_PAGE));
        win_command(w, CMD_FULL_PAGE);
        CHECK(ticked(w, CMD_FULL_PAGE) && whole(w) && no_lights(w));
        CHECK(strstr(w->toast.text, "Escape") && strstr(w->toast.text, "⌥⌘S"));
        win_command(w, CMD_FULL_PAGE);
        draw(w);
        CHECK(!w->bare.on && same(w->g.page, page) && same(w->g.side, side));
        CHECK(no_lights(w) == (mode == 1) && w->toast.until <= now_ms());
        CHECK(app.prof.set.sidebar == (mode < 2) && app.prof.set.side_hidden == (mode == 1));
    }
    app.prof.set.bookmarks_bar = app.prof.set.side_hidden = false;
}

/**
 * Check what the pointer does: nothing at the left edge, and the strip at the upper one.
 * @param w (Win*)
 * @return (void)
 */
static void pointer(Win* w) {
    win_command(w, CMD_FULL_PAGE);
    point(w, 600, 300, 0);
    point(w, 1, 300, 0);
    point(w, 1, 300, 5000);
    CHECK(!w->side_open && whole(w));
    CHECK(chrome_hit(w, 1, 300).kind == H_PAGE && chrome_hit(w, 300, 1).kind == H_PAGE);
    point(w, 600, 2, 0);
    point(w, 600, 90, 5000);
    CHECK(!w->bare.strip);
    w->page_down = true;
    point(w, 600, 2, 5000);
    CHECK(!w->bare.strip);
    w->page_down = false;
    point(w, 600, 2, 0);
    point(w, 600, 2, 500);
    CHECK(w->bare.strip && !no_lights(w) && same(w->g.page, (Rect){0, 0, w->w, w->h}));
    CHECK(chrome_hit(w, 600, 20).kind == H_TITLEBAR && chrome_hit(w, 600, 60).kind == H_PAGE);
    point(w, 600, 30, 5000);
    CHECK(w->bare.strip);
    point(w, 600, 300, 1000);
    CHECK(!w->bare.strip && whole(w) && no_lights(w));
    point(w, 600, 2, 0);
    point(w, 600, 2, 500);
    win_mouse_leave(w);
    fullpage_tick(w, now_ms() + 100);
    CHECK(w->bare.strip);
    fullpage_tick(w, now_ms() + 2000);
    CHECK(!w->bare.strip);
    w->fullscreen = true;
    point(w, 600, 2, 0);
    point(w, 600, 2, 5000);
    CHECK(!w->bare.strip && whole(w));
    w->fullscreen = false;
    point(w, 640, 2, 0);
    point(w, 640, 2, 500);
    Rect r = w->g.strip_leave;
    CHECK(chrome_hit(w, r.x + 5, r.y + 5).kind == H_FULL_LEAVE);
    win_mouse_down(w, r.x + 5, r.y + 5, 0, 1, (Mods){0}, 0, 0);
    win_mouse_up(w, r.x + 5, r.y + 5, 0, 1, (Mods){0}, 0, 0);
    draw(w);
    CHECK(!w->bare.on && rect_empty(w->g.strip) && !no_lights(w));
}

/**
 * Check that Escape leaves only when nothing else wants it.
 * @param w (Win*)
 * @return (void)
 */
static void escape(Win* w) {
    win_command(w, CMD_FULL_PAGE);
    win_command(w, CMD_NEW_TAB);
    draw(w);
    CHECK(w->focus == FOCUS_ADDR && !rect_empty(w->g.card) && w->bare.on);
    win_edit(w, ESCAPE);
    CHECK(w->focus == FOCUS_PAGE && w->bare.on);
    win_command(w, CMD_LOCATION);
    draw(w);
    CHECK(!rect_empty(w->g.card) && w->g.card.y > 0 && w->g.chrome_h == 0);
    win_focus(w, FOCUS_PAGE);
    win_command(w, CMD_FIND);
    draw(w);
    CHECK(!rect_empty(w->g.find) && w->g.find.y >= 0);
    win_edit(w, ESCAPE);
    CHECK(!w->find_open && w->bare.on);
    win_command(w, CMD_FIND);
    win_focus(w, FOCUS_PAGE);
    win_edit(w, ESCAPE);
    CHECK(!w->find_open && w->bare.on);
    win_tab(w)->loading = true;
    win_edit(w, ESCAPE);
    CHECK(w->bare.on);
    win_tab(w)->loading = false;
    w->site.held        = true;
    win_edit(w, ESCAPE);
    CHECK(w->bare.on);
    w->site.held = false;
    win_edit(w, "moveDown");
    CHECK(w->bare.on);
    win_edit(w, ESCAPE);
    CHECK(!w->bare.on);
}

/**
 * Check that the keyboard brings the sidebar or the bar over the page, and that commands for what
 * is hidden end the view.
 * @param w (Win*)
 * @param side (bool)
 * @return (void)
 */
static void keyboard(Win* w, bool side) {
    app.prof.set.sidebar = side;
    win_command(w, CMD_FULL_PAGE);
    point(w, 700, 500, 0);
    access_region(w, 1);
    CHECK(w->focus == FOCUS_CHROME && w->side_open);
    w->side_a = side;
    draw(w);
    CHECK(!rect_empty(chrome_layer_rect(w, L_CHROME)) && !no_lights(w));
    CHECK(same(w->g.page, (Rect){0, 0, w->w, w->h}));
    CHECK(chrome_hit(w, 120, side ? 400 : 10).kind != H_PAGE);
    win_edit(w, ESCAPE);
    for (int i = 0; i < 2; i++) {
        access_tick(w, now_ms());
        reveal_tick(w, now_ms() + 5000);
    }
    CHECK(!w->side_open && w->bare.on && w->focus == FOCUS_PAGE);
    w->side_a = 0;
    CHECK(whole(w));
    CHECK(!ticked(w, CMD_SIDEBAR));
    win_command(w, side ? CMD_SIDEBAR : CMD_FULL_PAGE);
    CHECK(!w->bare.on && app.prof.set.sidebar == side && !app.prof.set.side_hidden);
    app.prof.set.sidebar = true;
}

/**
 * Check a view of two pages: they meet at a line and fill the window.
 * @param w (Win*)
 * @return (void)
 */
static void split(Win* w) {
    Tab* t = win_open(w, S("https://b.example/"), true, -1);
    win_open(w, S("https://c.example/"), false, -1);
    CHECK(panes_join(w, w->tabs.p[w->tabs.n - 1]) && t->split);
    draw(w);
    CHECK(w->g.panes.npanes == 2 && !rect_empty(panes_bar(&w->g, 0)));
    win_command(w, CMD_FULL_PAGE);
    draw(w);
    Rect a = w->g.pane_page[0], b = w->g.pane_page[1];
    CHECK(a.x == 0 && a.y == 0 && a.h == w->h && b.y == 0 && b.h == w->h && b.x + b.w == w->w);
    CHECK(b.x - a.w > 0 && b.x - a.w <= 2 && rect_empty(chrome_layer_rect(w, L_BAR1)));
    CHECK(rect_empty(panes_rect(&w->g, PP_CLOSE)) && chrome_radius(w, L_PAGE2) == 0);
    CHECK(chrome_hit(w, a.w + 1, 300).kind == H_SPLIT_BAR);
    win_command(w, CMD_FULL_PAGE);
    win_command(w, CMD_PANES_APART);
}

/**
 * Check that the question of a site shows over the page, with the site in it.
 * @param w (Win*)
 * @return (void)
 */
static void question(Win* w) {
    win_command(w, CMD_FULL_PAGE);
    Tab* t    = win_open(w, S("https://maps.example/"), true, -1);
    PageAsk a = {.ticket  = 1,
                 .what    = PERM_BIT(PERM_CAMERA),
                 .origin  = S("https://maps.example"),
                 .clicked = true};
    bool yes;
    PG(yes = fake_host(t->page)->ask(t, &a));
    draw(w);
    CHECK(yes && w->permit.on && w->bare.on);
    Rect r = w->g.permit;
    CHECK(!rect_empty(r) && r.x >= 0 && r.y >= 0 && r.x + r.w <= w->w && r.y + r.h <= w->h);
    Buf b = {0};
    chrome_name(w, (HitId){H_PERMIT, PERMIT_CARD}, &b);
    CHECK(str_find(buf_str(&b), S("maps.example")) >= 0);
    buf_free(&b);
    w->permit.since -= 1000;
    win_edit(w, ESCAPE);
    draw(w);
    CHECK(!w->permit.on && w->bare.on);
    win_command(w, CMD_CLOSE_TAB);
    win_command(w, CMD_FULL_PAGE);
}

/**
 * Check a space with a lock: shutting it keeps the view, which has a way out there, too.
 * @param w (Win*)
 * @return (void)
 */
static void locked(Win* w) {
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Home"))});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Work"))});
    spaces_changed();
    space_select(w, 1);
    win_open(w, S("https://secret.example/"), true, -1);
    locks_set(w, 1, 5);
    win_command(w, CMD_FULL_PAGE);
    win_command(w, CMD_LOCK_SPACE);
    CHECK(w->cover && w->bare.on && whole(w));
    w->cover->loading = false;
    win_edit(w, ESCAPE);
    CHECK(w->cover && !w->bare.on);
    win_command(w, CMD_FULL_PAGE);
    CHECK(w->cover && w->bare.on && ticked(w, CMD_FULL_PAGE));
    win_command(w, CMD_FULL_PAGE);
    space_select(w, 0);
}

/**
 * Check which windows have it: each for itself, a private one too, a quick one not, and none after
 * a restart.
 * @param w (Win*)
 * @return (void)
 */
static void windows(Win* w) {
    win_command(w, CMD_FULL_PAGE);
    Win* two = win_new(NULL, true);
    CHECK(!two->bare.on && w->bare.on);
    win_command(two, CMD_SIDEBAR);
    CHECK(app.prof.set.side_hidden && whole(w));
    win_command(two, CMD_SIDEBAR);
    CHECK(whole(w));
    KEEP_APP;
    Tab* t = private_window(S("https://p.example/"));
    app_enter(t->win->owner);
    win_command(t->win, CMD_FULL_PAGE);
    CHECK(t->win->bare.on && whole(t->win));
    point(t->win, 600, 2, 0);
    point(t->win, 600, 2, 500);
    CHECK(!rect_empty(t->win->g.strip) && !rect_empty(t->win->g.private_tag));
    app_enter(app_home());
    Win* q = win_make(NULL, true);
    win_open(q, S("https://q.example/"), true, -1);
    bool on;
    CHECK(!win_command_enabled(q, CMD_FULL_PAGE, &on));
    win_command(q, CMD_FULL_PAGE);
    CHECK(!q->bare.on);
}

/**
 * Test Full Page View.
 * @return (int)
 */
int main(void) {
    bool busy;
    CHECK(app_init(NULL, false, &busy));
    app.prof.set.sidebar = true;
    hid_start();
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_set_key(w, true);
    hid_run(100);
    hid_resize(w, 1200, 800);
    win_open(w, S("https://a.example/"), true, -1);
    profile_mark_add(&app.prof, S("https://m.example/"), S("Marked"), -1);
    there_and_back(w);
    for (int side = 0; side < 2; side++) {
        app.prof.set.sidebar = side;
        pointer(w);
        escape(w);
        keyboard(w, side);
    }
    question(w);
    split(w);
    locked(w);
    windows(w);
    app_free();
    TEST_DONE();
}
