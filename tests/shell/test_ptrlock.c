#define FAKE_ENGINE_NO_MAIN
#include "fake_engine.c"
#include "../../src/shell/cocoa.c"
#pragma clang diagnostic ignored "-Wunused-function"
#include "hidden.h"
#include "../../src/shell/window_priv.h"
#include "../test.h"

/**
 * Let the page of the active tab ask for the pointer.
 * @param w (Win*)
 * @return (bool)
 */
static bool ask(Win* w) {
    Page* p   = win_tab(w)->page;
    p->locked = p->h.pointer_lock(p->h.ud, true);
    return p->locked;
}

/**
 * Press a key.
 * @param w (Win*)
 * @param name (const char*)
 * @return (bool) whether the shell kept it
 */
static bool press(Win* w, const char* name) {
    return win_key(w, &(KeyInfo){.key = str_c(name), .code = str_c(name)}, true);
}

/**
 * Tell whether nobody has the pointer, for the window and for the page.
 * @param w (Win*)
 * @param p (const Page*)
 * @return (bool)
 */
static bool free_again(Win* w, const Page* p) { return !w->lock && !p->locked; }

/**
 * Moves and presses go to the page wherever they are, and Escape ends it.
 * @param w (Win*)
 * @return (void)
 */
static void events(Win* w) {
    Page* p = win_tab(w)->page;
    CHECK(ask(w) && w->lock == win_tab(w));
    CHECK(str_find(str_c(w->toast.text), S("Escape")) >= 0);
    CHECK(!ask(w));
    p->locked = true;
    win_mouse_move(w, 2, 2, (Mods){0}, 2, 2);
    CHECK(fake.mx == 2 - w->g.page.x && fake.my == 2 - w->g.page.y);
    fake.b.n = 0;
    win_mouse_down(w, 2, 2, 0, 1, (Mods){0}, 2, 2);
    win_mouse_up(w, 2, 2, 0, 1, (Mods){0}, 2, 2);
    CHECK_STR(buf_str(&fake.b), S("down up"));
    CHECK(!press(w, "a") && w->lock);
    CHECK(press(w, "Escape") && free_again(w, p));
    CHECK(!press(w, "Escape"));
}

/**
 * All that takes the keyboard from the page takes the pointer too.
 * @param w (Win*)
 * @return (void)
 */
static void ways_out(Win* w) {
    Page* p = win_tab(w)->page;
    CHECK(ask(w));
    win_set_key(w, false);
    CHECK(free_again(w, p));
    CHECK(!ask(w));
    win_set_key(w, true);
    win_focus(w, FOCUS_ADDR);
    CHECK(!ask(w));
    win_focus(w, FOCUS_PAGE);
    CHECK(ask(w));
    p->h.pointer_lock(p->h.ud, false);
    p->locked = false;
    CHECK(free_again(w, p));
    CHECK(ask(w));
    win_open(w, S("https://b.example/"), true, -1);
    CHECK(win_tab(w)->page != p && free_again(w, p));
    CHECK(!p->h.pointer_lock(p->h.ud, true));
    CHECK(ask(w));
    win_focus(w, FOCUS_ADDR);
    CHECK(free_again(w, win_tab(w)->page));
    win_focus(w, FOCUS_PAGE);
    CHECK(ask(w));
    win_command(w, CMD_CLOSE_TAB);
    CHECK(!w->lock);
}

/**
 * A page puts an element into full screen: it gets the window, and all is as before afterwards.
 * @param w (Win*)
 * @return (void)
 */
static void stage(Win* w) {
    Page* p        = win_tab(w)->page;
    const Rect was = w->g.page;
    CHECK(was.x > 0 || was.y > 0);
    p->fullscreen = true;
    stage_tick(w, now_ms());
    chrome_layout(w);
    CHECK(w->bare.on && w->g.page.w == w->w && w->g.page.h == w->h);
    CHECK(str_find(str_c(w->toast.text), S("a.example")) >= 0);
    toast_popup(w, S("https://x.example/"), S("https://a.example"));
    CHECK(str_find(str_c(w->toast.text), S("a.example is in full")) >= 0);
    CHECK(str_find(str_c(w->toast.text), S("Pop-up")) >= 0);
    CHECK(ask(w));
    CHECK(str_find(str_c(w->toast.text), S("a.example is in full")) >= 0);
    CHECK(press(w, "Escape") && !w->lock && p->fullscreen);
    CHECK(press(w, "Escape") && !p->fullscreen && !w->bare.on);
    chrome_layout(w);
    CHECK(!memcmp(&was, &w->g.page, sizeof was));
    CHECK(!press(w, "Escape"));
    p->fullscreen = true;
    stage_tick(w, now_ms());
    p->fullscreen = false;
    stage_tick(w, now_ms());
    CHECK(!w->bare.on);
    p->fullscreen = true;
    stage_tick(w, now_ms());
    win_open(w, S("https://c.example/"), true, -1);
    stage_tick(w, now_ms());
    CHECK(!p->fullscreen && !w->bare.on);
    win_command(w, CMD_CLOSE_TAB);
    fullpage_set(w, true);
    p->fullscreen = true;
    stage_tick(w, now_ms());
    CHECK(press(w, "Escape") && !p->fullscreen && w->bare.on);
    fullpage_set(w, false);
    p->fullscreen = true;
    stage_tick(w, now_ms());
    w->stage.screen = true;
    stage_shrunk(w);
    CHECK(!p->fullscreen && !w->bare.on);
    toast_popup(w, S("https://x.example/"), S("https://a.example"));
    CHECK(str_find(str_c(w->toast.text), S("full screen")) < 0);
    CHECK_STR(host_tail(S("www.bank.example.evil.test"), 9), S("evil.test"));
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    bool busy;
    CHECK(app_init(NULL, false, &busy));
    hid_start();
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_set_key(w, true);
    hid_run(100);
    hid_resize(w, 1000, 700);
    win_open(w, S("https://a.example/"), true, -1);
    win_focus(w, FOCUS_PAGE);
    events(w);
    stage(w);
    ways_out(w);
    app_free();
    TEST_DONE();
}
