#pragma clang diagnostic ignored "-Wunused-function"
#include "../../src/shell/cocoa.c"
#include "hidden.h"
#define FAKE_ENGINE_NO_MAIN
#include "fake_engine.c"
#include "../test.h"
#include <dlfcn.h>

/**
 * Have macOS deliver the event of a pressed hot key, but to this process alone.
 * @return (bool) false when nobody took it
 */
static bool press_hot_key(void) {
    i32 (*make)(CFAllocatorRef, u32, u32, f64, u32, void**) = dlsym(RTLD_DEFAULT, "CreateEvent");
    i32 (*post)(void*, void*) = dlsym(RTLD_DEFAULT, "SendEventToEventTarget");
    void (*drop)(void*)       = dlsym(RTLD_DEFAULT, "ReleaseEvent");
    void* (*target)(void)     = dlsym(RTLD_DEFAULT, "GetApplicationEventTarget");
    void* event               = NULL;
    if (!make || !post || !drop || !target || make(NULL, 'keyb', 5, 0, 0, &event))
        return false;
    bool taken = !post(event, target());
    drop(event);
    return taken;
}

/**
 * Hand links over as macOS does when another program has them opened.
 * @param urls (const char* const*)
 * @param n (int)
 * @return (void)
 */
static void hand_over(const char* const* urls, int n) {
    id list = MSG(id, CLS("NSMutableArray"), "array");
    for (int i = 0; i < n; i++)
        MSG(void, list, "addObject:", MSG(id, CLS("NSURL"), "URLWithString:", ns(urls[i])));
    MSG(void, delegate, "application:openURLs:", ns_app, list);
}

/**
 * Check that links wait for the start and open then, and that only the allowed ones do.
 * @param w (Win*)
 * @return (void)
 */
static void links(Win* w) {
    static const char *const first[]       = {"https://early.example/a", "about:settings",
                                              "javascript:alert(1)", "data:text/html,x"},
                             *const next[] = {"https://quick.example/", "file:///tmp/none.html"};
    size_t tabs                            = w->tabs.n;
    hand_over(first, 4);
    CHECK(w->tabs.n == tabs);
    links_start();
    CHECK(tabs == 1 && w->tabs.n == tabs);
    CHECK_STR(tab_url(win_tab(w)), S("https://early.example/a"));
    link_site_place(w, S("https://quick.example/"), LINK_QUICK, 0);
    hand_over(next, 2);
    CHECK(app.wins.n == 2 && w->tabs.n == tabs + 1);
    CHECK_STR(tab_url(win_tab(w)), S("file:///tmp/none.html"));
    Win* q = app.wins.p[1];
    CHECK(q->quick && str_eq(tab_url(win_tab(q)), S("https://quick.example/")));
    win_command(q, CMD_CLOSE_WINDOW);
    hid_run(30);
}

/**
 * Check the panel of a quick window: what it is, how large and where, and its bar.
 * @param q (Win*)
 * @return (void)
 */
static void panel(Win* q) {
    PWin* p = q->plat;
    id win  = p->window;
    CHECK(MSG(BOOL, win, "isKindOfClass:", CLS("NSPanel")) && MSG(BOOL, win, "canBecomeKeyWindow"));
    CHECK(MSG(unsigned long, win, "styleMask") & QUICK_MASK);
    CHECK(!MSG(BOOL, win, "hidesOnDeactivate") && !MSG(BOOL, win, "isVisible"));
    unsigned long how = MSG(unsigned long, win, "collectionBehavior");
    CHECK((how & 1UL << 8) && (how & 1UL << 1) && !(how & 1UL << 7));
    CGRect r = MSG_RECT(win, "frame"),
           s = MSG_RECT(MSG(id, CLS("NSScreen"), "mainScreen"), "frame");
    CHECK(r.size.width <= app.prof.set.quick_w && r.size.width >= MIN(400, s.size.width / 2));
    quick_level(win, true);
    CHECK(MSG(long, win, "level") == 3);
    quick_level(win, false);
    CHECK(MSG(long, win, "level") == 0);
    render(p);
    Surface* bar = hid_layer(q, L_CHROME);
    CHECK(bar && bar->px[0] >> 24 == 255);
    surface_free(bar);
    for (int i = 0; i < 3; i++)
        CHECK(hid_light(q, i).x > 0 && hid_light(q, i).x < 80 && fabsf(hid_light(q, i).y - 20) < 2);
}

/**
 * Return the title that the menu item for Command-O has now.
 * @return (Str)
 */
static Str title_of_open(void) {
    id bar  = MSG(id, ns_app, "mainMenu"),
       file = MSG(id, MSG(id, bar, "itemAtIndex:", 1L), "submenu");
    for (long i = 0, n = MSG(long, file, "numberOfItems"); i < n; i++) {
        id it = MSG(id, file, "itemAtIndex:", i);
        if (MSG(long, it, "tag") != CMD_OPEN_FILE)
            continue;
        validate(delegate, NULL, it);
        return from_ns(MSG(id, it, "title"));
    }
    return S("");
}

/**
 * Use the quick window with its key and with real keys: Escape, Command-W, Command-O.
 * @param w (Win*) the ordinary window
 * @return (void)
 */
static void keys(Win* w) {
    CHECK(!*app.prof.set.quick_key);
    CHECK(!press_hot_key());
    CHECK(app.wins.n == 1);
    CHECK(!quick_key_set(S("option space")) && press_hot_key());
    CHECK(app.wins.n == 2);
    if (app.wins.n < 2)
        return;
    Win* q = app.wins.p[1];
    win_set_key(q, true);
    panel(q);
    CHECK(q->focus == FOCUS_ADDR);
    CHECK_STR(title_of_open(), S("Open as Tab"));
    hid_key(q, 53, "\x1b", 0, false);
    hid_run(30);
    CHECK(app.wins.n == 1);
    CHECK_STR(title_of_open(), S("Open File\xE2\x80\xA6"));
    press_hot_key();
    q = app.wins.p[1];
    win_set_key(q, true);
    win_insert_text(q, S("live.example.net"));
    hid_key(q, 36, "\r", 0, false);
    CHECK_STR(tab_url(win_tab(q)), S("https://live.example.net/"));
    Page* page  = win_tab(q)->page;
    size_t tabs = w->tabs.n;
    hid_key(q, 31, "o", CM_, true);
    hid_run(30);
    CHECK(app.wins.n == 1 && w->tabs.n == tabs + 1 && win_tab(w)->page == page);
    render(w->plat);
    press_hot_key();
    q = app.wins.p[1];
    win_set_key(q, true);
    hid_key(q, 40, "k", CM_, true);
    CHECK(q->bar == BAR_COMMANDS && q->focus == FOCUS_ADDR);
    hid_key(q, 53, "\x1b", 0, false);
    CHECK(app.wins.n == 2 && !q->bar && q->focus == FOCUS_PAGE);
    win_navigate(q, S("https://first.example/"));
    hid_key(q, 40, "k", CM_, true);
    win_insert_text(q, S("closed.example.net"));
    hid_key(q, 36, "\r", 0, false);
    CHECK(app.wins.n == 2 && q->tabs.n == 1);
    hid_key(q, 13, "w", CM_, true);
    hid_run(30);
    CHECK(app.wins.n == 1 && w->tabs.n == tabs + 1);
    CHECK(!strcmp(vec_last(&app.closed).url, "https://closed.example.net/"));
    CHECK(!quick_key_set(S("")));
}

/**
 * Check shortcuts while another program is active: Command-Q closes the quick window and not the
 * browser, the others go to our menu.
 * @param w (Win*) the ordinary window
 * @return (void)
 */
static void over_others(Win* w) {
    static const struct {
        int vk;
        const char* chars;
        size_t more;
    } presses[] = {{12, "q", 0}, {13, "w", 0}, {31, "o", 1}};

    for (size_t i = 0; i < ARRAY_LEN(presses); i++) {
        size_t tabs = w->tabs.n;
        Win* q      = quick_open(S("https://over.example/"));
        win_set_key(q, true);
        CHECK(quick_shortcut(q, hid_key_event(q, presses[i].vk, presses[i].chars, CM_)));
        hid_run(30);
        CHECK(app.wins.n == 1 && !app.quitting && w->tabs.n == tabs + presses[i].more);
    }
}

/**
 * Check that the browser says what macOS has set, and never changes it by itself.
 * @return (void)
 */
static void standard(void) {
    CHECK(plat_default_browser() == -1);
    plat_default_browser_ask();
}

/**
 * Test quick windows with hidden windows and the fake engine.
 * @return (int)
 */
int main(void) {
    bool busy;
    CHECK(app_init(NULL, false, &busy));
    hid_start();
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_set_key(w, true);
    quick_begin(true);
    links(w);
    keys(w);
    over_others(w);
    standard();
    running = false;
    app_free();
    TEST_DONE();
}
