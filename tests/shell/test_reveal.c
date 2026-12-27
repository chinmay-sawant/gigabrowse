#define FAKE_ENGINE_NO_MAIN
#include "os.h"
#include "fake_engine.c"
#include "../../src/shell/cocoa.c"
#pragma clang diagnostic ignored "-Wunused-function"
#include "hidden.h"
#include "../../src/shell/window_priv.h"
#include "../test.h"
#include <time.h>

#if __has_feature(address_sanitizer)
#define FRAME_120 40
#else
#define FRAME_120 8.33
#endif

/**
 * Return the processor time that this thread has used.
 * @return (f64) ms
 */
static f64 thread_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return (f64)t.tv_sec * 1e3 + (f64)t.tv_nsec / 1e6;
}

/**
 * Sort times in rising order (qsort).
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int rising(const void* a, const void* b) {
    f64 x = *(const f64*)a, y = *(const f64*)b;
    return (x > y) - (x < y);
}

/**
 * Slide the sidebar in or out frame by frame, and check that its picture is painted once and the
 * page not at all.
 * @param w (Win*)
 * @param open (bool)
 * @return (f64) the processor time of the longest frame
 */
static f64 slide(Win* w, bool open) {
    PWin* p = w->plat;
    f64 t[400];
    int n = 0, painted = 0, pages = 0, pw, ph, qw, qh;
    f32 dpr;
    render(p);
    fake_size(win_tab(w)->page, &pw, &ph, &dpr);
    w->side_open  = open;
    w->side_close = 0;
    win_dirty(w, DIRTY(L_CHROME));
    while (n < 400 && (!n || w->side_a != (open ? 1 : 0))) {
        int chrome = p->buf[L_CHROME].cur, page = p->buf[L_PAGE].cur;
        f64 from = thread_ms();
        render(p);
        t[n++] = thread_ms() - from;
        painted += p->buf[L_CHROME].cur != chrome || n == 1;
        pages += p->buf[L_PAGE].cur != page;
        os_sleep(8);
    }
    fake_size(win_tab(w)->page, &qw, &qh, &dpr);
    CHECK(pages == 0 && pw == qw && ph == qh);
    CHECK(painted == 1);
    f64 first = t[0];
    qsort(t, (size_t)n, sizeof *t, rising);
    printf("%s: %d frames of processor time: first %.2f ms, middle %.2f ms, longest %.2f ms\n",
           open ? "in " : "out", n, first, t[n / 2], t[n - 1]);
    return t[n - 1];
}

/**
 * Measure the slide in a large window with many tabs.
 * @param w (Win*)
 * @return (void)
 */
static void cost(Win* w) {
    f64 best[2] = {INFINITY, INFINITY};
    for (int i = 0; i < 60; i++) {
        char url[40];
        snprintf(url, sizeof url, "https://site%d.example/", i);
        Tab* t = win_open(w, str_c(url), false, -1);
        set_z(&t->title, S("A page with a title that is longer than its row"));
        if (i < 8)
            tab_pin(t, true);
    }
    for (size_t i = 0; i < w->tabs.n; i++)
        w->tabs.p[i]->loading = false;
    hid_resize(w, 1728, 1080);
    hid_run(400);
    for (int i = 0; i < 6; i++) {
        f64 ms      = slide(w, i % 2 == 0);
        best[i % 2] = MIN(best[i % 2], ms);
    }
#ifdef __OPTIMIZE__
    CHECK(best[0] < FRAME_120 && best[1] < FRAME_120);
#endif
}

/**
 * Move the pointer and let the time pass that it takes until something is due.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param ms (f64) from now
 * @return (bool) the sidebar is there then
 */
static bool at(Win* w, f32 x, f32 y, f64 ms) {
    win_mouse_move(w, x, y, (Mods){0}, x, y);
    reveal_tick(w, now_ms() + ms);
    return w->side_open;
}

/**
 * Bring the sidebar in with the pointer.
 * @param w (Win*)
 * @return (void)
 */
static void bring(Win* w) {
    at(w, 600, 300, 0);
    CHECK(!at(w, 2, 300, 50) && at(w, 2, 302, 200));
    w->side_a = 1;
    chrome_layout(w);
    CHECK(w->g.side.x == 0 && w->g.side.w > 200);
}

/**
 * Send it away with the pointer.
 * @param w (Win*)
 * @return (void)
 */
static void send(Win* w) {
    CHECK(at(w, 700, 300, 50) && !at(w, 700, 300, 400));
    w->side_a = 0;
    chrome_layout(w);
}

/**
 * Check when the sidebar comes, and when not.
 * @param w (Win*)
 * @return (void)
 */
static void coming(Win* w) {
    CHECK(!at(w, 2, 300, 0) && !at(w, 40, 300, 500));
    CHECK(!at(w, 2, 300, 0) && !at(w, 2, 380, 100));
    CHECK(!at(w, 2, 460, 139));
    at(w, 600, 300, 0);
    at(w, 2, 300, 0);
    win_mouse_leave(w);
    reveal_tick(w, now_ms() + 500);
    CHECK(!w->side_open);
    w->page_down = true;
    CHECK(!at(w, 2, 300, 0) && !at(w, 2, 300, 500));
    w->page_down = false;
    bring(w);
    send(w);
    app.prof.set.side_hidden = false;
    CHECK(!at(w, 2, 300, 0) && !at(w, 2, 300, 500));
    app.prof.set.side_hidden = true;
}

/**
 * Check what keeps the sidebar.
 * @param w (Win*)
 * @return (void)
 */
static void staying(Win* w) {
    bring(w);
    f32 edge = w->g.side.w;
    CHECK(at(w, edge + 20, 300, 5000));
    CHECK(at(w, edge + 90, 300, 100) && at(w, 100, 300, 5000));
    at(w, 700, 300, 0);
    w->press = (HitId){H_TAB, 0};
    reveal_tick(w, now_ms() + 9000);
    CHECK(w->side_open);
    w->press = (HitId){0, 0};
    CHECK(w->side_close > now_ms());
    reveal_tick(w, w->side_close);
    CHECK(!w->side_open);
    bring(w);
    folder_new(w, win_tab(w));
    folder_rename(w, w->folders.list.p[0]);
    at(w, 700, 300, 0);
    reveal_tick(w, now_ms() + 9000);
    CHECK(w->side_open && folder_renaming(w));
    win_focus(w, FOCUS_PAGE);
    reveal_tick(w, now_ms() + 20000);
    CHECK(!w->side_open);
    bring(w);
    win_drag_over(w, 100, 300, NULL, 0, S("https://a.example/"), false);
    reveal_tick(w, now_ms() + 9000);
    CHECK(w->side_open);
    win_drag_over(w, 700, 300, NULL, 0, S("https://a.example/"), false);
    reveal_tick(w, now_ms() + 9000);
    CHECK(!w->side_open);
    win_drag_over(w, 3, 300, NULL, 0, S("https://a.example/"), false);
    reveal_tick(w, now_ms() + 200);
    CHECK(w->side_open);
    win_drag_over(w, 3, 300, NULL, 0, S(""), true);
    reveal_tick(w, now_ms() + 9000);
    CHECK(w->side_open == (w->mx >= 0));
    send(w);
}

/**
 * Do something at random that may bring the sidebar, keep it or end it.
 * @param w (Win*)
 * @return (void)
 */
static void anything(Win* w) {
    f32 x  = rand() % 3 ? (f32)(rand() % 320) : (f32)(rand() % 1210) - 5;
    f32 y  = (f32)(rand() % 810) - 5;
    bool b = rand() % 2;
    switch (rand() % 12) {
    case 0:
        win_mouse_down(w, x, y, b && x > 320 ? 1 : 0, 1 + rand() % 2, (Mods){0}, x, y);
        break;
    case 1:
        win_mouse_up(w, x, y, 0, 1, (Mods){0}, x, y);
        break;
    case 2:
        win_mouse_leave(w);
        break;
    case 3:
        win_drag_over(w, x, y, NULL, 0, S("https://a.example/"), b);
        break;
    case 4:
        win_drop(w, x, y, NULL, 0, S("https://a.example/"));
        break;
    case 5:
        win_command(w, b ? CMD_SIDEBAR : CMD_REGION_NEXT);
        break;
    case 6:
        win_command(w, b ? CMD_SITE : CMD_FOLDER_TAB);
        break;
    case 7:
        win_command(w, b ? CMD_CLOSE_TAB : CMD_REOPEN);
        break;
    case 8:
        win_command(w, b ? CMD_LOCATION : CMD_CLOSE_COPIES);
        break;
    default:
        win_mouse_move(w, x, y, (Mods){0}, x, y);
    }
}

/**
 * Do things in any order, and check now and then that the sidebar goes once all is let go of, and
 * that it still comes.
 * @param w (Win*)
 * @return (void)
 */
static void any_order(Win* w) {
    srand(7);
    for (int i = 1; i <= 6000 && app.wins.n; i++) {
        w = app.wins.p[0];
        if (w->tabs.n < 2)
            win_open(w, S("https://a.example/"), true, -1);
        anything(w);
        if (!app.wins.n)
            break;
        w = app.wins.p[0];
        win_frame(w, now_ms());
        reveal_tick(w, now_ms() + rand() % 400);
        if (i % 40)
            continue;
        for (int k = 0; k < 2; k++)
            win_mouse_up(w, 900, 400, k, 1, (Mods){0}, 900, 400);
        win_focus(w, FOCUS_PAGE);
        app.prof.set.side_hidden = true;
        bool gone                = !at(w, 900, 400, 20000) && w->side_due == 0;
        bool back                = !at(w, 2, 400, 0) && at(w, 2, 400, 200);
        if (!gone || !back)
            printf("step %d: gone %d back %d open %d due %f close %f press %d drag %d focus %d "
                   "down %d tabs %zu\n",
                   i, gone, back, w->side_open, w->side_due, w->side_close, w->press.kind,
                   w->drag.on, w->focus, w->page_down, w->tabs.n);
        CHECK(gone && back);
    }
    CHECK(app.wins.n > 0);
}

/**
 * Test the hidden sidebar.
 * @return (int)
 */
int main(void) {
    bool busy;
    CHECK(app_init(NULL, false, &busy));
    app.prof.set.sidebar = app.prof.set.side_hidden = true;
    hid_start();
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_set_key(w, true);
    hid_run(200);
    hid_resize(w, 1200, 800);
    render(w->plat);
    coming(w);
    staying(w);
    cost(w);
    running = false;
    any_order(w);
    app_free();
    TEST_DONE();
}
