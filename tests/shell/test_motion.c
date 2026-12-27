#define FAKE_ENGINE_NO_MAIN
#include "../scratch.h"
#include "fake_engine.c"
#include "../../src/shell/kit.h"
#include "../../src/shell/motion.h"
#include "../../src/shell/window_priv.h"
#include "../test.h"

#define STEP (1000. / 120)
#define LONGEST_MS 400

static f64 g_now;

/**
 * Let a frame of the window pass.
 * @param w (Win*)
 * @return (void)
 */
static void frame(Win* w) {
    g_now += STEP;
    win_frame(w, g_now);
    w->dirty = 0;
}

/**
 * Let time pass until nothing moves.
 * @param w (Win*)
 * @return (f64) how long that took, in ms; -1 when it does not end
 */
static f64 rest(Win* w) {
    frame(w);
    for (int i = 1; i < 240; i++) {
        if (!(w->last_anim > 0))
            return i * STEP;
        frame(w);
    }
    return -1;
}

/**
 * Check the ways themselves: never past the end, never back, and over in time at any pace of the
 * screen.
 * @return (void)
 */
static void ways(void) {
    for (int hz = 30; hz <= 240; hz *= 2)
        for (int kind = 0; kind < MOTION__N; kind++) {
            const f32 dt = 1000.f / (f32)hz;
            f32 v = 0, t = 0;
            while (v < 1 && t < 1000) {
                const f32 was = v;
                CHECK(motion_go(&v, 1, (MotionKind)kind, dt, .02f) && v > was && v <= 1);
                t += dt;
            }
            CHECK(v == 1 && t >= motion_ms[kind] - 2 * dt && t <= motion_ms[kind] + 2 * dt);
            CHECK(!motion_go(&v, 1, (MotionKind)kind, dt, .02f));
        }
    f32 at = 0, speed = 0, t = 0;
    while (motion_spring(&at, &speed, 200, 8) && t < 1000) {
        CHECK(at <= 200.3f && speed >= -.01f);
        t += 8;
    }
    CHECK(at == 200 && t < 300);
    at = 0, speed = 0;
    for (int i = 0; i < 5; i++)
        motion_spring(&at, &speed, 200, 8);
    const f32 half = at, fast = speed;
    motion_spring(&at, &speed, 0, 1);
    CHECK(half > 5 && fast > 0 && fabsf(at - half) < 2 * fast && at > half - 1);
    for (t = 0; motion_spring(&at, &speed, 0, 8) && t < 1000;)
        t += 8;
    CHECK(at == 0 && t < 300);
}

/**
 * A card fades in, is closed half way, and goes from there; what is below it is free at once.
 * @param w (Win*)
 * @return (void)
 */
static void cards(Win* w) {
    win_command(w, CMD_BAR);
    frame(w);
    const Rect card = w->g.card;
    LayerLook k     = motion_look(w, L_POPUP);
    CHECK(!rect_empty(card) && k.a > 0 && k.a < 1 && !k.going);
    CHECK(k.r.y < chrome_layer_rect(w, L_POPUP).y);
    CHECK(chrome_hit(w, card.x + 40, card.y + 10).kind != H_PAGE);
    win_insert_text(w, S("x"));
    CHECK(str_eq(buf_str(&w->cmd.text), S("x")));
    frame(w);
    const f32 half = motion_look(w, L_POPUP).a;
    CHECK(half > k.a && half < 1);
    win_focus(w, FOCUS_PAGE);
    frame(w);
    k = motion_look(w, L_POPUP);
    CHECK(rect_empty(chrome_layer_rect(w, L_POPUP)) && k.going && k.a > 0 && k.a < half);
    CHECK(half - k.a < .4f);
    CHECK(chrome_hit(w, card.x + 40, card.y + 10).kind == H_PAGE);
    win_command(w, CMD_BAR);
    frame(w);
    CHECK(motion_look(w, L_POPUP).a > k.a && !motion_look(w, L_POPUP).going);
    const f64 ms = rest(w);
    CHECK(ms > 0 && ms < LONGEST_MS && motion_look(w, L_POPUP).a == 1);
    win_focus(w, FOCUS_PAGE);
    CHECK(rest(w) > 0 && rect_empty(motion_look(w, L_POPUP).r));
}

/**
 * Tabs that open and close at once, one before the other has come to rest.
 * @param w (Win*)
 * @return (void)
 */
static void tabs(Win* w) {
    const size_t n = w->tabs.n;
    Tab* t         = win_open(w, S("https://new.example/"), false, 1);
    chrome_layout(w);
    CHECK(t->veil == 1);
    frame(w);
    const Tab* below = w->tabs.p[2];
    CHECK(t->veil > 0 && t->veil < 1 && below->vy < below->ty);
    const f32 half = below->vy;
    win_close_tab(w, 1);
    chrome_layout(w);
    CHECK(w->tabs.n == n && below->vy == half);
    frame(w);
    CHECK(fabsf(below->vy - half) < 6);
    const f64 ms = rest(w);
    CHECK(ms > 0 && ms < LONGEST_MS && below->vy == below->ty);
    win_close_tab(w, 1);
    int left = 0;
    for (size_t i = 0; i < ARRAY_LEN(w->ghosts); i++)
        left += w->ghosts[i].pic != NULL;
    CHECK(left == 1);
    for (int i = 0; i < 12; i++) {
        win_open(w, S("https://more.example/"), false, 1);
        chrome_layout(w);
        chrome_settle(w);
    }
    while (w->tabs.n > 4)
        win_close_tab(w, 1);
    CHECK(rest(w) > 0);
    for (size_t i = 0; i < ARRAY_LEN(w->ghosts); i++)
        CHECK(!w->ghosts[i].pic);
}

/**
 * The light under the pointer passes from row to row without a gap, and a press is seen at once.
 * @param w (Win*)
 * @return (void)
 */
static void lights(Win* w) {
    chrome_layout(w);
    const Rect a = chrome_rect(w, (HitId){H_TAB, 1}), b = chrome_rect(w, (HitId){H_TAB, 2});
    win_mouse_move(w, a.x + 40, a.y + 8, (Mods){0}, 0, 0);
    CHECK(rest(w) > 0 && glow_of(w, H_TAB, 1) == 1);
    win_mouse_move(w, b.x + 40, b.y + 8, (Mods){0}, 0, 0);
    for (int i = 0; i < 6; i++) {
        frame(w);
        const f32 sum = glow_of(w, H_TAB, 1) + glow_of(w, H_TAB, 2);
        CHECK(sum > .97f && sum < 1.03f);
    }
    rest(w);
    CHECK(glow_of(w, H_TAB, 1) == 0 && glow_of(w, H_TAB, 2) == 1);
    const Rect r = w->g.reload;
    win_mouse_move(w, r.x + 5, r.y + 5, (Mods){0}, 0, 0);
    win_mouse_down(w, r.x + 5, r.y + 5, 0, 1, (Mods){0}, 0, 0);
    CHECK(glow_pressed(w, H_RELOAD, 0) == 1);
    frame(w);
    win_mouse_move(w, 600, 400, (Mods){0}, 0, 0);
    win_mouse_up(w, 600, 400, 0, 1, (Mods){0}, 0, 0);
    frame(w);
    CHECK(glow_pressed(w, H_RELOAD, 0) > 0 && glow_pressed(w, H_RELOAD, 0) < 1);
    CHECK(rest(w) > 0 && glow_pressed(w, H_RELOAD, 0) == 0);
}

/**
 * Spaces and the sidebar: chosen at once, turned round half way.
 * @param w (Win*)
 * @return (void)
 */
static void places(Win* w) {
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("One"))});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Two")), .color = 2});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Three")), .color = 3});
    rest(w);
    win_command(w, CMD_SPACE_1 + 2);
    CHECK(w->space == 2 && w->swipe.pic[0] && w->swipe.pic[1]);
    int from = -1;
    CHECK(swipe_share(w, &from) == 1 && from == 0);
    frame(w);
    frame(w);
    CHECK(swipe_share(w, &from) < 1);
    const f32 there_x = -w->swipe.x, wide_x = w->g.side.w;
    win_command(w, CMD_SPACE_1);
    CHECK(w->space == 0 && fabsf(-w->swipe.x - (there_x - wide_x)) < .5f);
    f64 ms = rest(w);
    swipe_run(w, g_now);
    CHECK(ms > 0 && ms < LONGEST_MS && !w->swipe.pic[0] && !w->swipe.pic[1] && !w->swipe.pic[2]);

    const f32 wide = w->g.side.w;
    win_command(w, CMD_SIDEBAR);
    frame(w);
    frame(w);
    const f32 there = w->side_a;
    CHECK(there > 0 && there < 1 && w->g.page.x < wide);
    win_command(w, CMD_SIDEBAR);
    CHECK(fabsf(w->side_away - (1 - there)) < .01f && w->g.page.x >= wide);
    frame(w);
    CHECK(motion_look(w, L_CHROME).r.x < 0 && w->side_away < 1 - there);
    ms = rest(w);
    CHECK(ms > 0 && ms < LONGEST_MS && motion_look(w, L_CHROME).r.x == 0);
}

/**
 * With Reduce Motion nothing travels; what comes and goes fades, and sooner.
 * @param w (Win*)
 * @return (void)
 */
static void reduced(Win* w) {
    app.reduce_motion = true;
    win_open(w, S("https://r.example/"), false, 1);
    frame(w);
    for (size_t i = 0; i < w->tabs.n; i++)
        CHECK(w->tabs.p[i]->vy == w->tabs.p[i]->ty && w->tabs.p[i]->vx == w->tabs.p[i]->tx);
    win_command(w, CMD_BAR);
    frame(w);
    const LayerLook k = motion_look(w, L_POPUP);
    CHECK(k.r.y == chrome_layer_rect(w, L_POPUP).y && k.a > 0 && k.a < 1);
    win_focus(w, FOCUS_PAGE);
    win_command(w, CMD_SPACE_1 + 1);
    CHECK(w->space == 1 && !w->swipe.pic[0]);
    win_command(w, CMD_SIDEBAR);
    frame(w);
    CHECK(w->side_a == 0);
    win_command(w, CMD_SIDEBAR);
    frame(w);
    CHECK(w->side_away == 0);
    const f64 ms = rest(w);
    CHECK(ms > 0 && ms < 170);
    app.reduce_motion = false;
}

/**
 * When nothing moves nothing runs: no frame is wanted, and one that comes all the same paints
 * nothing.
 * @param w (Win*)
 * @return (void)
 */
static void quiet(Win* w) {
    for (size_t i = 0; i < w->tabs.n; i++)
        w->tabs.p[i]->loading = false;
    win_mouse_leave(w);
    CHECK(rest(w) > 0);
    w->spun = false;
    for (int i = 0; i < 120; i++) {
        CHECK(!w->dirty && !(w->last_anim > 0));
        g_now += STEP;
        win_frame(w, g_now);
    }
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    alarm(120);
    bool busy;
    CHECK(app_init(NULL, false, &busy));
    app.reduce_motion = false;
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1280, 800, 2);
    for (int i = 0; i < 5; i++)
        win_open(w, S("https://t.example/"), false, -1);
    win_select(w, 1);
    win_focus(w, FOCUS_PAGE);
    g_now = now_ms();
    ways();
    rest(w);
    cards(w);
    tabs(w);
    lights(w);
    places(w);
    reduced(w);
    quiet(w);
    app_free();
    TEST_DONE();
}
