#define FAKE_ENGINE_NO_MAIN
#include "../scratch.h"
#include "fake_engine.c"
#include "../../src/shell/kit.h"
#include "../../src/shell/window_priv.h"
#include "../test.h"

static const Mods CTRL = {.ctrl = true};

/**
 * Go to a tab, some time after the one before.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (void)
 */
static void visit(Win* w, Tab* t) {
    win_select(w, tabs_find(w, t));
    os_sleep(2);
}

/**
 * Tap Tab with Control and let go of both.
 * @param w (Win*)
 * @param by (int)
 * @return (Tab*) the active tab after it
 */
static Tab* tap(Win* w, int by) {
    switch_step(w, by, false);
    switch_end(w, true);
    return win_base(w);
}

/**
 * Hold Control after Tab until the card is there.
 * @param w (Win*)
 * @return (void)
 */
static void hold(Win* w) {
    switch_step(w, 1, false);
    CHECK(w->sw.on && !w->sw.shown && rect_empty(chrome_layer_rect(w, L_POPUP)));
    CHECK(switch_due(w, now_ms()) <= now_ms() + 200);
    switch_due(w, now_ms() + 1000);
    CHECK(w->sw.shown && !rect_empty(chrome_layer_rect(w, L_POPUP)));
}

/**
 * Check where taps go, by last use and by the list.
 * @param w (Win*)
 * @param t (Tab**) four tabs, in the order of the list
 * @return (void)
 */
static void taps(Win* w, Tab** t) {
    for (int i = 0; i < 4; i++)
        visit(w, t[i]);
    CHECK(tap(w, 1) == t[2]);
    CHECK(tap(w, 1) == t[3]);
    CHECK(tap(w, 1) == t[2]);
    CHECK(tap(w, -1) == t[0]);
    Tab* behind = win_open(w, S("https://behind.example/"), false, 0);
    CHECK(behind && behind->behind && win_base(w) == t[0]);
    CHECK(tap(w, 1) == t[2]);
    CHECK(tap(w, -1) == behind && !behind->behind);
    win_close_tab(w, tabs_find(w, behind));
    app.prof.set.tab_recent = false;
    visit(w, t[1]);
    CHECK(tap(w, 1) == t[2]);
    CHECK(tap(w, 1) == t[3] && !w->sw.on);
    CHECK(tap(w, -1) == t[2]);
    app.prof.set.tab_recent = true;
}

/**
 * Check the keys and what ends a switch.
 * @param w (Win*) 1200 by 800
 * @param t (Tab**)
 * @return (void)
 */
static void card(Win* w, Tab** t) {
    for (int i = 0; i < 4; i++)
        visit(w, t[i]);
    hold(w);
    CHECK(w->sw.n == 4 && w->sw.sel == 1);
    CHECK(switch_key(w, S("ArrowRight")) && w->sw.sel == 2);
    CHECK(switch_key(w, S("ArrowLeft")) && switch_key(w, S("ArrowLeft")) && w->sw.sel == 0);
    switch_step(w, -1, true);
    CHECK(w->sw.sel == 0);
    switch_step(w, -1, false);
    CHECK(w->sw.sel == 3);
    CHECK(switch_key(w, S("x")) && w->sw.on);
    CHECK(switch_key(w, S("Escape")) && !w->sw.on && win_base(w) == t[3]);
    CHECK(!switch_key(w, S("Escape")));
    switch_end(w, true);
    CHECK(win_base(w) == t[3]);

    hold(w);
    win_set_key(w, false);
    CHECK(!w->sw.on && win_base(w) == t[3]);
    win_set_key(w, true);

    hold(w);
    win_close_tab(w, tabs_find(w, t[2]));
    chrome_layout(w);
    CHECK(w->sw.n == 3 && w->sw.sel == 1);
    switch_end(w, true);
    CHECK(win_base(w) == t[1]);

    Tab* used = win_open(w, S("https://used.example/"), true, -1);
    os_sleep(2);
    visit(w, t[1]);
    hold(w);
    switch_step(w, 1, false);
    CHECK(w->sw.n == 4 && w->sw.ids[w->sw.sel] == t[3]->id);
    win_close_tab(w, tabs_find(w, used));
    chrome_layout(w);
    CHECK(w->sw.n == 3 && w->sw.ids[w->sw.sel] == t[3]->id);
    switch_end(w, true);
    CHECK(win_base(w) == t[3]);
}

/**
 * Check that a split view has one place, and that a tap leaves it.
 * @param w (Win*) with four tabs
 * @return (void)
 */
static void splits(Win* w) {
    Tab* t[4] = {w->tabs.p[0], w->tabs.p[1], w->tabs.p[2]};
    t[3]      = win_open(w, S("https://fourth.example/"), true, -1);
    for (int i = 0; i < 4; i++)
        visit(w, t[i]);
    split_add(w, t[0], t[3], EDGE_RIGHT, false);
    os_sleep(2);
    visit(w, t[0]);
    visit(w, t[3]);
    CHECK(tap(w, 1) == t[2]);
    CHECK(tap(w, 1) == t[3]);
    CHECK(tap(w, 1) == t[2]);
    hold(w);
    CHECK(w->sw.n == 3 && w->sw.ids[1] == t[3]->id && w->sw.ids[2] == t[1]->id);
    Buf b = {0};
    free(t[0]->title);
    t[0]->title = str_dupz(S("Left"));
    switch_name(w, 1, &b);
    CHECK(str_find(buf_str(&b), S(", Left")) > 0);
    buf_free(&b);
    Surface* s = surface_new(2400, 1600);
    Canvas* c  = canvas_new(s);
    chrome_paint(w, L_POPUP, c);
    canvas_free(c);
    surface_free(s);
    switch_end(w, false);
    split_end(t[0]);
    peek_show(w, tab_make(w, S("https://peek.example/"), S("")));
    hold(w);
    CHECK(switch_key(w, S("Escape")) && w->peek);
    CHECK(tap(w, 1) == t[3] && !w->peek);
    win_close_tab(w, tabs_find(w, t[3]));
}

/**
 * Check that the pointer chooses once it moves, and that a press goes or cancels.
 * @param w (Win*)
 * @return (void)
 */
static void pointer(Win* w) {
    Tab* was = win_base(w);
    switch_step(w, 1, false);
    win_mouse_move(w, 700, 300, CTRL, 0, 0);
    CHECK(w->sw.on && !w->sw.shown);
    switch_due(w, now_ms() + 1000);
    Rect r = chrome_rect(w, (HitId){H_SWITCH, 2});
    f32 x = r.x + r.w / 2, y = r.y + r.h / 2;
    CHECK(!rect_empty(r) && chrome_hit(w, x, y).kind == H_SWITCH);
    win_mouse_move(w, 701, 300, CTRL, 0, 0);
    CHECK(w->sw.sel == 1);
    win_mouse_move(w, x, y, CTRL, 0, 0);
    CHECK(w->sw.sel == 2);
    int id = w->sw.ids[2];
    win_mouse_down(w, x, y, 2, 1, (Mods){0}, 0, 0);
    win_mouse_up(w, x, y, 2, 1, (Mods){0}, 0, 0);
    CHECK(!w->sw.on && win_base(w)->id == id && win_base(w) != was);
    was = win_base(w);
    hold(w);
    win_mouse_down(w, w->w - 20, w->h - 20, 2, 1, CTRL, 0, 0);
    CHECK(!w->sw.on && win_base(w) == was);
    hold(w);
    win_mouse_move(w, 700, 700, (Mods){0}, 0, 0);
    CHECK(!w->sw.on && win_base(w) != was);
}

/**
 * Check that the card stays inside windows of any size, with something to choose.
 * @param w (Win*)
 * @return (void)
 */
static void sizes(Win* w) {
    static const f32 size[][2] = {{1280, 800}, {800, 600}, {420, 240}, {2560, 1400}, {600, 300}};
    for (int i = 0; i < 14; i++)
        win_open(w, S("https://many.example/"), true, -1);
    for (size_t i = 0; i < ARRAY_LEN(size); i++) {
        win_resize(w, size[i][0], size[i][1], 2);
        hold(w);
        Rect c = w->sw.card, last = switch_rect(w, w->sw.n - 1);
        CHECK(w->sw.n >= 2 && w->sw.n <= SWITCH_MAX);
        CHECK(c.x >= 0 && c.y >= 0 && c.x + c.w <= w->w && c.y + c.h <= w->h);
        CHECK(last.x >= c.x && last.x + last.w <= c.x + c.w && last.y + last.h <= c.y + c.h);
        CHECK(switch_key(w, S("ArrowDown")) && switch_key(w, S("ArrowUp")) && w->sw.on);
        win_resize(w, 420, 240, 2);
        CHECK(w->sw.sel < w->sw.n);
        Surface* s = surface_new(840, 480);
        Canvas* k  = canvas_new(s);
        chrome_paint(w, L_POPUP, k);
        canvas_free(k);
        surface_free(s);
        switch_end(w, false);
    }
    win_resize(w, 1200, 800, 2);
}

/**
 * Check that a picture is of the upper part of the page, goes with its document, and that no more
 * than a few are kept.
 * @param w (Win*) with more than ten tabs
 * @return (void)
 */
static void pictures(Win* w) {
    Surface* s = surface_new(700, 2000);
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++)
            s->px[y * s->stride + x] = y < 400 ? 0xff204060 : 0xffffffff;
    Tab* t = w->tabs.p[0];
    CHECK(!thumb_of(t));
    thumb_take(t, s);
    const Surface* p = thumb_of(t);
    CHECK(p && p->w <= 360 && p->px[0] == 0xff204060);
    CHECK(p && p->px[(p->h - 1) * p->stride + p->w - 1] == 0xffffffff);
    char* url = t->url;
    t->url    = str_dupz(S("https://elsewhere.example/"));
    CHECK(!thumb_of(t));
    free(t->url);
    t->url = url;
    CHECK(thumb_of(t) == p);
    thumb_take(t, &(Surface){0});
    for (int i = 0; i < 20; i++)
        win_open(w, S("https://more.example/"), true, -1);
    int kept = 0;
    for (size_t i = 0; i < w->tabs.n; i++) {
        w->tabs.p[i]->seen = (f64)i;
        thumb_take(w->tabs.p[i], s);
    }
    for (size_t i = 0; i < w->tabs.n; i++)
        kept += w->tabs.p[i]->thumb != NULL;
    CHECK(w->tabs.n > 30 && kept == 24 && !w->tabs.p[0]->thumb && vec_last(&w->tabs)->thumb);
    surface_free(s);
}

/**
 * Put the pointer on the row of a tab.
 * @param w (Win*)
 * @param i (int)
 * @return (void)
 */
static void point_at(Win* w, int i) {
    chrome_layout(w);
    chrome_settle(w);
    Rect r = chrome_rect(w, (HitId){H_TAB, i});
    CHECK(!rect_empty(r));
    win_mouse_move(w, r.x + 60, r.y + 12, (Mods){0}, 0, 0);
}

/**
 * Check when a preview comes, that it moves along with the pointer, and what takes it away.
 * @param w (Win*)
 * @return (void)
 */
static void previews(Win* w) {
    while (w->tabs.n > 5)
        win_close_tab(w, (int)w->tabs.n - 1);
    app_pump(1);
    win_select(w, 4);
    win_focus(w, FOCUS_PAGE);
    win_set_key(w, true);
    free(w->tabs.p[1]->title);
    w->tabs.p[1]->title = str_dupz(
        S("A title that is much too long for the row of a tab and takes three lines of a preview"));
    point_at(w, 1);
    app_pump(1);
    CHECK(!w->tip_on);
    w->hover_t -= 650;
    app_pump(1);
    win_frame(w, now_ms());
    Rect one = w->g.tip;
    CHECK(w->tip_on && w->sw.preview && one.x >= w->g.side.w && one.y >= 0);
    point_at(w, 2);
    win_frame(w, now_ms());
    CHECK(w->tip_on && w->sw.preview && w->g.tip.y > one.y && w->g.tip.h < one.h);
    win_mouse_move(w, w->g.line.x + 40, w->g.line.y + 5, (Mods){0}, 0, 0);
    CHECK(!w->tip_on);
    point_at(w, 1);
    app_pump(1);
    CHECK(w->tip_on && w->sw.preview);
    Surface* s = surface_new(2400, 1600);
    Canvas* c  = canvas_new(s);
    chrome_paint(w, L_TIP, c);
    canvas_free(c);
    surface_free(s);
    f32 x = w->mx, y = w->my;
    win_mouse_down(w, x, y, 0, 1, (Mods){0}, 0, 0);
    win_mouse_up(w, x, y, 0, 1, (Mods){0}, 0, 0);
    os_sleep(1);
    app_pump(1);
    CHECK(!w->tip_on && w->active == 1);
    w->press = (HitId){0};
    point_at(w, 3);
    w->hover_t -= 650;
    app_pump(1);
    CHECK(w->tip_on);
    win_key(w, &(KeyInfo){.key = S("a"), .code = S("KeyA")}, true);
    app_pump(1);
    CHECK(!w->tip_on);
    point_at(w, 2);
    app_pump(1);
    CHECK(w->tip_on);
    win_select(w, 0);
    app_pump(1);
    CHECK(!w->tip_on);
}

/**
 * Run the tests with a profile of their own.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    if (!scratch_new(dir, "cbswitch"))
        return 1;
    bool busy;
    CHECK(app_init(dir, false, &busy) && app.prof.set.tab_recent);
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    switch_step(w, 1, false);
    CHECK(!w->sw.on);
    Tab* t[4];
    for (int i = 0; i < 4; i++) {
        char url[40];
        snprintf(url, sizeof url, "https://site%d.example/", i);
        t[i] = win_open(w, str_c(url), true, -1);
    }
    win_close_tab(w, 0);
    taps(w, t);
    card(w, t);
    splits(w);
    pointer(w);
    sizes(w);
    pictures(w);
    previews(w);
    app.prof.set.tab_recent = false;
    profile_save_settings(&app.prof);
    app_free();
    CHECK(app_init(dir, false, &busy) && !app.prof.set.tab_recent);
    app_free();
    scratch_free(dir);
    TEST_DONE();
}
