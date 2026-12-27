#pragma clang diagnostic ignored "-Wunused-function"
#include "../../src/shell/cocoa.c"
#include "hidden.h"
#undef CHECK
#include "../test.h"

#define MOVING                                                                                     \
    "<!doctype html><style>body{margin:0;height:3000px;background:linear-gradient(#fff,#37b)}div{" \
    "position:absolute}</style><div style='left:40px;top:40px;width:300px;height:200px;overflow:"  \
    "hidden;background:#fd9'><div id=a style='width:90px;height:60px;background:#c30;box-shadow:"  \
    "0 4px 9px #000'>Card</div></div><div style='left:60px;top:60px'>In front</div>"

static int g_unlike;

/**
 * Run a script in a page.
 * @param t (Tab*)
 * @param js (const char*)
 * @return (void)
 */
static void run(Tab* t, const char* js) {
    Buf out = {0};
    page_eval(t->page, str_c(js), &out);
    buf_free(&out);
}

/**
 * Show the page of the test in the tab in front.
 * @param w (Win*)
 * @return (Tab*)
 */
static Tab* moving_page(Win* w) {
    Tab* t = win_tab(w);
    page_load_html(t->page, S(MOVING), S("https://t.example/"));
    hid_run(100);
    render(w->plat);
    return t;
}

/**
 * Move the card for some frames.
 * @param w (Win*)
 * @param t (Tab*) in front
 * @param from (int)
 * @return (size_t) how many pictures lie on the page then
 */
static size_t move(Win* w, Tab* t, int from) {
    PWin* p = w->plat;
    for (int i = from; i < from + 6; i++) {
        char js[80];
        snprintf(js, sizeof js, "a.style.transform = 'translate(%dpx,%dpx)'", 3 * i, i);
        run(t, js);
        page_update_rendering(t->page);
        render(p);
    }
    return p->parts[L_PAGE].v.n;
}

/**
 * Count the pixels in which the page with its parts differs from a whole painting.
 * @param t (Tab*)
 * @param s (const Surface*)
 * @return (void)
 */
static void compare(Tab* t, const Surface* s) {
    Surface* whole = surface_new(s->w, s->h);
    page_paint(t->page, whole);
    g_unlike = 0;
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++) {
            const u32 a = s->px[y * s->stride + x], b = whole->px[y * whole->stride + x];
            for (int k = 0; k < 24; k += 8)
                if (abs((int)(a >> k & 255) - (int)(b >> k & 255)) > 2) {
                    g_unlike++;
                    break;
                }
        }
    surface_free(whole);
}

/**
 * Tell whether a tab is shown as a whole painting of it would be.
 * @param t (Tab*)
 * @return (bool)
 */
static bool true_to_page(Tab* t) {
    g_unlike = -1;
    plat_last_frame(t, compare);
    if (g_unlike)
        printf("  %d pixels differ\n", g_unlike);
    return !g_unlike;
}

/**
 * Tell whether the layers of all parts lie where the page has them, from below.
 * @param w (Win*)
 * @return (bool)
 */
static bool in_place(Win* w) {
    PWin* p       = w->plat;
    const f64 h   = MSG_RECT(p->face[L_PAGE], "bounds").size.height;
    bool ok       = p->parts[L_PAGE].v.n > 0;
    const f64 dpr = (f64)w->dpr;
    for (size_t i = 0; i < p->parts[L_PAGE].v.n; i++) {
        const PartLayer* l = &p->parts[L_PAGE].v.p[i];
        const CGRect r     = MSG_RECT(l->clip, "frame");
        const f64 top      = h - r.origin.y - r.size.height;
        ok &= fabs(top - (f64)l->part.clip.y / dpr) < .01 &&
              fabs(r.size.height - (f64)l->part.clip.h / dpr) < .01;
    }
    return ok;
}

/**
 * Move something in a window that is made larger, switched to another tab, to another page and
 * back, scrolled and made dark.
 * @param w (Win*)
 * @return (void)
 */
static void life(Win* w) {
    PWin* p = w->plat;
    Tab* t  = moving_page(w);
    CHECK(move(w, t, 0) == 2 && in_place(w) && true_to_page(t));
    hid_resize(w, w->w, w->h + 90);
    CHECK(move(w, t, 6) == 2 && in_place(w) && true_to_page(t));
    hid_resize(w, 420, 300);
    CHECK(move(w, t, 12) == 2 && in_place(w) && true_to_page(t));
    for (int i = 0; i < 8; i++) {
        run(t, "scrollBy(0, 7)");
        move(w, t, 18 + i);
        CHECK(true_to_page(t));
    }
    plat_apply_theme(THEME_DARK);
    move(w, t, 30);
    CHECK(true_to_page(t));
    plat_apply_theme(THEME_LIGHT);
    Tab* other = win_open(w, S("about:blank"), true, -1);
    hid_run(50);
    render(p);
    CHECK(win_tab(w) == other && !p->parts[L_PAGE].v.n);
    win_close_tab(w, (int)w->tabs.n - 1);
    CHECK(win_tab(w) == t);
    render(p);
    CHECK(move(w, t, 40) == 2 && true_to_page(t));
    hid_run(400);
    render(p);
    CHECK(!p->parts[L_PAGE].v.n && true_to_page(t));
    CHECK(move(w, t, 50) == 2);
    page_load_html(t->page, S("<p>Another page"), S("https://t.example/"));
    hid_run(100);
    render(p);
    CHECK(!p->parts[L_PAGE].v.n && true_to_page(t));
}

/**
 * Scroll a page on layers without a compositor: what is put together from the parts that are said
 * to have changed looks as if all of it was.
 * @param w (Win*)
 * @return (void)
 */
static void composed(Win* w) {
    Tab* t = moving_page(w);
    browser_parts(app.b, NULL);
    Layers k     = {0};
    const int pw = (int)(w->w * w->dpr), ph = (int)(w->h * w->dpr);
    Surface *part = surface_new(pw, ph), *whole = surface_new(pw, ph);
    const Rect all = {0, 0, w->w, w->h};
    Rect damage;
    layers_draw(w, &k, &damage);
    layers_compose(w, &k, part, all);
    for (int i = 0; i < 12; i++) {
        run(t, i % 3 ? "scrollBy(0, 9)" : "a.style.left = scrollY + 9 + 'px'");
        page_update_rendering(t->page);
        CHECK(layers_draw(w, &k, &damage));
        layers_compose(w, &k, part, damage);
        layers_compose(w, &k, whole, all);
        CHECK(!memcmp(part->px, whole->px, (size_t)part->stride * (size_t)ph * 4));
    }
    layers_free(&k);
    surface_free(part);
    surface_free(whole);
    browser_parts(app.b, app.part_host);
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    alarm(120);
    bool busy;
    CHECK(app_init(NULL, false, &busy));
    hid_start();
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_set_key(w, true);
    hid_run(200);
    life(w);
    composed(w);
    win_command(w, CMD_NEW_PRIVATE);
    App* q = app_private();
    CHECK(q && q->wins.n == 1);
    if (q) {
        Win* v = q->wins.p[0];
        app_enter(q);
        hid_run(100);
        life(v);
        CHECK(move(v, moving_page(v), 0) == 2);
        win_command(v, CMD_CLOSE_WINDOW);
        hid_run(100);
        CHECK(!app_private());
    }
    app_enter(app_home());
    CHECK(move(w, moving_page(w), 0) == 2);
    hid_stop();
    app_free();
    TEST_DONE();
}
