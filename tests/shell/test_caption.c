#define FAKE_ENGINE_NO_MAIN
#include "../scratch.h"
#include "fake_engine.c"
#include "../../src/shell/kit.h"
#include "../../src/shell/window_priv.h"
#include "../test.h"

/**
 * Return what is hit in the middle of a rectangle.
 * @param w (Win*)
 * @param r (Rect)
 * @return (HitId)
 */
static HitId middle(Win* w, Rect r) { return chrome_hit(w, r.x + r.w / 2, r.y + r.h / 2); }

/**
 * Tell whether an element of the interface has a name.
 * @param w (Win*)
 * @param h (HitId)
 * @param want (const char*)
 * @return (bool)
 */
static bool named(Win* w, HitId h, const char* want) {
    Buf b = {0};
    ax_name(w, h, &b);
    bool ok = str_eq(buf_str(&b), str_c(want));
    buf_free(&b);
    return ok;
}

/**
 * Check that the buttons end at the corner, are hit, and that nothing else is under them.
 * @param w (Win*)
 * @return (void)
 */
static void corner(Win* w) {
    const Geom* g = &w->g;
    chrome_layout(w);
    CHECK(fabsf(g->caption[CAPTION_CLOSE].x + g->caption[CAPTION_CLOSE].w - w->w) < .01f);
    for (int i = 0; i < CAPTION_N; i++) {
        HitId h = middle(w, g->caption[i]);
        CHECK(h.kind == H_CAPTION && h.i == i);
        CHECK(i == 0 || g->caption[i].x >= g->caption[i - 1].x + g->caption[i - 1].w - .01f);
        CHECK(rect_empty(rect_intersect(g->caption[i], g->menu)));
        CHECK(rect_empty(rect_intersect(g->caption[i], g->page)));
        CHECK(rect_empty(rect_intersect(g->caption[i], g->addr)));
    }
    CHECK(middle(w, g->menu).kind == H_MENU);
    CHECK(fabsf(chrome_layer_rect(w, L_CAPTION).w - caption_width(w)) < .01f);
}

/**
 * Check the names that are read out.
 * @param w (Win*)
 * @return (void)
 */
static void names(Win* w) {
    CHECK(named(w, (HitId){H_CAPTION, CAPTION_MAX}, "Maximize"));
    w->zoomed = true;
    CHECK(named(w, (HitId){H_CAPTION, CAPTION_MAX}, "Restore"));
    w->zoomed = false;
    CHECK(named(w, (HitId){H_CAPTION, CAPTION_MIN}, "Minimize"));
}

/**
 * Check that a session says which windows were maximized.
 * @param w (Win*)
 * @return (void)
 */
static void session(Win* w) {
    Session s = {0};
    w->zoomed = true;
    app_save_session();
    session_load(&app.prof, &s);
    CHECK(s.n == 1 && s.p[0].zoomed);
    session_free(&s);
    w->zoomed = false;
    app_save_session();
    s = (Session){0};
    session_load(&app.prof, &s);
    CHECK(s.n == 1 && !s.p[0].zoomed);
    session_free(&s);
}

/**
 * Run the tests with a profile of their own.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    if (!scratch_new(dir, "cbcaption"))
        return 1;
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    chrome_layout(w);
    CHECK(rect_empty(w->g.menu) && rect_empty(w->g.caption[0]) && !caption_width(w));
    app.own_frame = true;
    for (int side = 0; side < 2; side++) {
        app.prof.set.sidebar = side;
        for (int i = 0; i < 9; i++)
            win_open(w, S("https://example.com/"), false, -1);
        corner(w);
        win_resize(w, 420, 400, 1);
        corner(w);
        win_resize(w, 1200, 800, 2);
    }
    names(w);
    w->fullscreen = true;
    chrome_layout(w);
    CHECK(rect_empty(w->g.caption[0]) && rect_empty(chrome_layer_rect(w, L_CAPTION)));
    w->fullscreen = false;
    session(w);
    app.own_frame = false;
    app_free();
    scratch_free(dir);
    TEST_DONE();
}
