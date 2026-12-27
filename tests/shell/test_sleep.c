#define FAKE_ENGINE_NO_MAIN
#include "fake_engine.c"
#include "../../src/shell/power.h"
#include "../../src/shell/window_priv.h"
#include "../scratch.h"
#include "../test.h"

#define HOUR 36e5

/**
 * Let pages finish loading and what is due happen, tabs that fall asleep included.
 * @param w (Win*)
 * @return (void)
 */
static void rest(Win* w) {
    os_sleep(40);
    app.sleep_due = 0;
    for (int i = 0; i < 12; i++)
        app_pump(1);
    win_frame(w, now_ms());
}

/**
 * Open a page behind the active one, and one more in it.
 * @param w (Win*)
 * @param a (const char*)
 * @param b (const char*) or NULL
 * @return (Tab*)
 */
static Tab* open_two(Win* w, const char* a, const char* b) {
    Tab* t = win_open(w, str_c(a), false, -1);
    os_sleep(40);
    app_pump(1);
    if (b)
        PG(page_navigate(t->page, str_c(b)));
    rest(w);
    return t;
}

/**
 * On the battery, tabs sleep sooner and pages spare it, when the user has chosen that.
 * @param w (Win*)
 * @return (void)
 */
static void test_battery(Win* w) {
    static const struct {
        Power p;
        bool saves[3];
    } cases[] = {{{0}, {false, false, false}},
                 {{.low_power = true}, {true, true, true}},
                 {{true, false, false, 10}, {false, false, false}},
                 {{true, false, true, 90}, {true, true, true}},
                 {{true, true, false, 90}, {false, false, true}},
                 {{true, true, false, 20}, {false, false, true}},
                 {{true, true, false, 19}, {false, true, true}}};

    for (size_t i = 0; i < ARRAY_LEN(cases); i++)
        for (int k = 0; k < 3; k++)
            CHECK(power_saves(&cases[i].p, k) == cases[i].saves[k]);
    const Power plugged = {.battery = true, .percent = 80},
                away    = {.battery = true, .drains = true, .percent = 80};
    Tab* t              = open_two(w, "https://power.example/1", NULL);
    power_pretend(&away);
    CHECK(!power_saving() && !fake.spares);
    app.prof.set.save_energy = SAVE_ON_BATTERY;
    power_pretend(&plugged);
    t->seen -= .3 * HOUR;
    rest(w);
    CHECK(t->page && !power_saving());
    power_pretend(&away);
    CHECK(power_saving() && fake.spares);
    app.prof.set.sleep = 0;
    rest(w);
    CHECK(t->page != NULL);
    app.prof.set.sleep = 2;
    rest(w);
    CHECK(!t->page);
    power_pretend(&plugged);
    CHECK(!power_saving() && !fake.spares);
    app.prof.set.save_energy = SAVE_LOW_POWER;
    win_close_tab(w, tabs_find(w, t));
    app_pump(1);
}

/**
 * Check the time after which tabs sleep, and what comes back.
 * @param w (Win*)
 * @return (void)
 */
static void test_time(Win* w) {
    Tab* t   = open_two(w, "https://a.example/1", "https://a.example/2");
    Tab* top = win_tab(w);
    CHECK(t->page && fake_hidden(t->page) && !fake_hidden(top->page));
    t->seen -= 1.9 * HOUR;
    top->seen -= 9 * HOUR;
    rest(w);
    CHECK(t->page != NULL);
    t->seen -= .2 * HOUR;
    rest(w);
    CHECK(!t->page && t->memo && fake.states == 1 && top->page);
    CHECK(app.trim_due > 0);
    Buf b = {0};
    chrome_name(w, (HitId){H_TAB, tabs_find(w, t)}, &b);
    CHECK_STR(buf_str(&b), S("https://a.example/2, asleep"));
    buf_free(&b);
    win_select(w, tabs_find(w, t));
    CHECK(t->page && !t->memo && !fake.states && t->loading);
    CHECK_STR(str_c(t->url), S("https://a.example/2"));
    CHECK(page_can_go(t->page, -1) && !page_can_go(t->page, 1));
    rest(w);
    CHECK(!fake_hidden(t->page) && fake_hidden(top->page));
    app.prof.set.sleep = 1;
    top->seen -= .6 * HOUR;
    rest(w);
    CHECK(!top->page);
    app.prof.set.sleep = 0;
    win_select(w, tabs_find(w, top));
    rest(w);
    t->seen -= 99 * HOUR;
    sleep_pressure(2);
    rest(w);
    CHECK(t->page && !app.pressure);
    app.prof.set.sleep = 2;
    rest(w);
    CHECK(!t->page);
    win_close_tab(w, tabs_find(w, t));
    app_pump(1);
    CHECK(!fake.states);
}

/**
 * Check that a tab stays awake while it is of use, and is asked again later.
 * @param w (Win*)
 * @return (void)
 */
static void test_stay(Win* w) {
    Tab* t = open_two(w, "https://b.example/", NULL);
    CHECK(tab_may_sleep(t));
    t->addr_dirty = true;
    CHECK(!tab_may_sleep(t));
    t->addr_dirty = false;
    PG(page_reload(t->page, false));
    CHECK(!tab_may_sleep(t));
    rest(w);
    Download d = {.tab = t->id, .state = DL_ACTIVE};
    vec_push(&app.prof.dls, &d);
    CHECK(!tab_may_sleep(t));
    d.state = DL_DONE;
    CHECK(tab_may_sleep(t));
    app.prof.dls.n = 0;
    sleep_set_never(S("https://b.example/x"), true);
    CHECK(!tab_may_sleep(t) && sleep_never(S("http://b.example")) && !sleep_never(S("about:x")));
    sleep_set_never(S("https://b.example/"), false);
    split_add(w, win_base(w), t, EDGE_RIGHT, false);
    CHECK(!tab_may_sleep(t));
    Tab* first = split_tab(t, 0);
    Tab* other = open_two(w, "https://c.example/", NULL);
    win_select(w, tabs_find(w, other));
    CHECK(win_layer(t) == L__N && tab_may_sleep(t) && tab_may_sleep(first));
    t->addr_dirty = true;
    CHECK(!tab_may_sleep(first));
    t->addr_dirty = false;
    split_end(t);
    fake.holds = true;
    t->seen -= 3 * HOUR;
    rest(w);
    fake.holds = false;
    rest(w);
    CHECK(t->page && t->awake_till > wall_ms());
    t->awake_till = 0;
    rest(w);
    CHECK(!t->page);
    win_close_tab(w, tabs_find(w, t));
    win_close_tab(w, tabs_find(w, other));
    rest(w);
}

/**
 * Check what the system's warnings and the command do.
 * @param w (Win*)
 * @return (void)
 */
static void test_asked(Win* w) {
    Tab *a = open_two(w, "https://a.example/", NULL), *b = open_two(w, "https://b.example/", NULL);
    a->seen -= 6 * 6e4;
    sleep_pressure(1);
    rest(w);
    CHECK(!a->page && b->page);
    sleep_pressure(2);
    rest(w);
    CHECK(!b->page && win_tab(w)->page);
    bool ck;
    CHECK(!win_command_enabled(w, CMD_SLEEP_OTHERS, &ck));
    win_select(w, tabs_find(w, a));
    win_select(w, tabs_find(w, b));
    rest(w);
    CHECK(win_command_enabled(w, CMD_SLEEP_OTHERS, &ck));
    win_command(w, CMD_SLEEP_OTHERS);
    CHECK(a->page && a->drowsy);
    rest(w);
    CHECK(!a->page && b->page);
    CHECK_STR(str_c(w->toast.text), S("Put 2 tabs to sleep"));
    win_select(w, tabs_find(w, a));
    rest(w);
    fake.holds = true;
    win_command(w, CMD_SLEEP_OTHERS);
    CHECK_STR(str_c(w->toast.text), S("The other tabs are in use and stay awake"));
    fake.holds = false;
    tab_pin(a, true);
    win_select(w, tabs_find(w, b));
    rest(w);
    CHECK(tab_may_sleep(a));
    tab_sleep(a);
    CHECK(!tab_off(a) && tabs_recent(w, b) != NULL);
    tab_unload(a);
    CHECK(tab_off(a) && !a->memo);
    win_close_tab(w, tabs_find(w, a));
    rest(w);
}

/**
 * Check what a tab shows and when it was seen last: both halves of a split view until it is left,
 * a spinner for a while only.
 * @param w (Win*)
 * @return (void)
 */
static void test_seen(Win* w) {
    Tab *a = open_two(w, "https://a.example/", NULL), *b = open_two(w, "https://b.example/", NULL);
    Tab* first = win_tab(w);
    split_add(w, a, b, EDGE_RIGHT, false);
    rest(w);
    a->seen -= 9 * HOUR;
    split_end(a);
    rest(w);
    CHECK(a->page && wall_ms() - a->seen < 6e4);
    a->seen -= 9 * HOUR;
    rest(w);
    CHECK(!a->page && a->memo);
    CHECK(win_tab(w) == b);
    PG(page_reload(b->page, false));
    b->loading = true;
    b->t_load  = now_ms();
    win_frame(w, w->last_spin + 40);
    CHECK(win_wants_frame(w));
    b->t_load -= 31e3;
    w->dirty = 0;
    win_frame(w, w->last_spin + 40);
    CHECK(w->dirty & DIRTY(L_CHROME));
    w->dirty = 0;
    CHECK(!w->spun && b->loading);
    rest(w);
    win_select(w, tabs_find(w, first));
    win_close_tab(w, tabs_find(w, a));
    win_close_tab(w, tabs_find(w, b));
    rest(w);
}

/**
 * Check that history and settings go through their files, damaged ones included.
 * @param w (Win*)
 * @param dir (const char*)
 * @return (void)
 */
static void test_files(Win* w, const char* dir) {
    Tab* t = open_two(w, "https://a.example/1", "https://a.example/2");
    PG(page_go(t->page, -1));
    rest(w);
    app_save_session();
    tab_sleep(t);
    app_save_session();
    Session s = {0};
    session_load(&app.prof, &s);
    const SessTab* x = &vec_last(&s.p[0].tabs);
    CHECK(x->trail.n == 2 && x->at == 0 && x->trail.p[1].y == 10);
    CHECK_STR(x->trail.p[1].url, S("https://a.example/2"));
    CHECK(!x->reader);
    t->read_again = true;
    app_save_session();
    Session in_reader = {0};
    session_load(&app.prof, &in_reader);
    CHECK(vec_last(&in_reader.p[0].tabs).reader && !in_reader.p[0].tabs.p[0].reader);
    session_free(&in_reader);
    t->read_again = false;
    Tab* made     = tab_make(w, S("https://a.example/1"), S(""));
    sleep_restore(made, x);
    CHECK(made->memo != NULL);
    tab_insert(w, made, -1);
    win_select(w, tabs_find(w, made));
    CHECK(made->page && page_can_go(made->page, 1));
    Tab* moved = tab_make(w, S("https://else.example/"), S(""));
    sleep_restore(moved, x);
    CHECK(!moved->memo);
    tab_bury(moved);
    session_free(&s);

    app.prof.set.sleep = 1;
    sleep_set_never(S("https://keep.example/"), true);
    Buf p = {0}, was = {0};
    buf_printf(&p, "%s/settings%c", dir, 0);
    CHECK(file_read(p.p, &was));
    CHECK(str_find(buf_str(&was), S("sleep\t1\n")) >= 0);
    CHECK(str_find(buf_str(&was), S("awake\tkeep.example\n")) >= 0);
    p.n = 0;
    buf_printf(&p, "%s/session%c", dir, 0);
    static const char* const bad[] = {
        "h\t1\t0\t0\thttps://x/\n", "w\t0\t0\t9\t9\t0\nh\t1\t0\t0\tu\n",
        "w\t0\t0\t9\t9\t0\nt\tu\tt\nh\t1\t-5\tnan\t\nh\t7\t1e99\tx\tq\nh\t1\n"};
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        CHECK(file_write(p.p, str_c(bad[i])));
        session_load(&app.prof, &s);
        CHECK(s.n == (i == 2));
        if (i == 2) {
            Tab* n = tab_make(w, S("u"), S(""));
            sleep_restore(n, &s.p[0].tabs.p[0]);
            CHECK(!n->memo);
            tab_bury(n);
        }
        session_free(&s);
    }
    buf_free(&p);
    buf_free(&was);
}

/**
 * Drive a window whose tabs fall asleep.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    if (!scratch_new(dir, "cbsleep"))
        return 1;
    bool busy;
    CHECK(app_init(dir, false, &busy) && app.prof.set.sleep == 2);
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    power_pretend(&(Power){.battery = true, .percent = 80});
    test_time(w);
    test_battery(w);
    test_stay(w);
    test_asked(w);
    test_seen(w);
    test_files(w, dir);
    app_free();
    CHECK(!fake.states);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
