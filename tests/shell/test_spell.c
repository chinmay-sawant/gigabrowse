#include "../../src/shell/spell.h"
#include "../../src/shell/window_priv.h"
#include "../test.h"
#include "../scratch.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static Win* w;
static int asked;
static char known[2][SPELL_WORD];
static bool late;
static u32 waiting;

/**
 * SpellSource.check: "wrld" is wrong until somebody knows it.
 * @param ticket (u32)
 * @param text (Str)
 * @return (bool)
 */
static bool check(u32 ticket, Str text) {
    const char* z = memmem(text.p, text.n, "wrld", 4);
    asked++;
    waiting = ticket;
    if (late)
        return true;
    SpellSpan bad = {z ? (u32)(z - text.p) : 0, z ? (u32)(z - text.p) + 4 : 0};
    spell_answer(ticket, &bad, z && !*known[0] && !*known[1]);
    return true;
}

/**
 * SpellSource.guess.
 * @param word (Str)
 * @param out (char[][SPELL_WORD])
 * @param max (int)
 * @return (int)
 */
static int guess(Str word, char out[][SPELL_WORD], int max) {
    if (!str_eq(word, S("wrld")))
        return 0;
    snprintf(out[0], SPELL_WORD, "world");
    snprintf(out[1], SPELL_WORD, "wild");
    return 2;
}

/**
 * SpellSource.learn.
 * @param word (Str)
 * @return (void)
 */
static void learn(Str word) { snprintf(known[0], SPELL_WORD, STR_FMT, STR_ARG(word)); }

/**
 * SpellSource.ignore.
 * @param word (Str)
 * @return (void)
 */
static void ignore(Str word) { snprintf(known[1], SPELL_WORD, STR_FMT, STR_ARG(word)); }

/**
 * Let the page run for longer than a pause in typing.
 * @return (void)
 */
static void rest(void) {
    for (const f64 end = now_ms() + 450; now_ms() < end; usleep(5000)) {
        app_pump(now_ms());
        win_frame(w, now_ms());
    }
}

/**
 * Right-click the word and return the misspelled word the window keeps for its menu.
 * @return (Str)
 */
static Str menu(void) {
    const f32 x = w->g.page.x + 60, y = w->g.page.y + 12;
    win_mouse_move(w, x, y, (Mods){0}, x, y);
    win_mouse_down(w, x, y, 2, 1, (Mods){0}, x, y);
    win_mouse_up(w, x, y, 2, 1, (Mods){0}, x, y);
    return str_c(w->ctx[3]);
}

/**
 * Check the word from its mark to its correction.
 * @return (void)
 */
static void words(void) {
    static const char html[] = "<!doctype html><style>*{margin:0;border:0;padding:0}textarea{width:"
                               "300px;height:80px;font:16px/20px monospace}</style>"
                               "<textarea id=t autofocus>hell wrld wide</textarea>";
    Page* p                  = win_tab(w)->page;
    Buf b                    = {0};
    MenuItem v[SPELL_ITEMS];
    page_load_html(p, str_c(html), S("https://example.com/"));
    page_run(p, 2000);
    win_focus(w, FOCUS_PAGE);
    rest();
    CHECK(asked == 1);
    CHECK_STR(menu(), S("wrld"));
    CHECK(spell_items(S("wrld"), 100, v) == 5);
    CHECK_STR(str_c(v[0].title), S("world"));
    CHECK(v[0].id == 100 && v[1].id == 101 && !v[2].title);
    spell_run(p, S("wrld"), v[0].id - 100);
    page_eval(p, S("t.value"), &b);
    CHECK_STR(buf_str(&b), S("hell world wide"));
    buf_free(&b);
    page_edit_command(p, "undo");
    rest();
    CHECK_STR(menu(), S("wrld"));
    CHECK(spell_items(S("odd"), 100, v) == 4 && v[0].disabled);
    spell_run(p, S("wrld"), v[3].id - 100);
    CHECK_STR(str_c(known[0]), S("wrld"));
    rest();
    CHECK(!menu().n);
    *known[0] = 0;
    spell_run(p, S("wrld"), v[2].id - 100);
    CHECK_STR(str_c(known[1]), S("wrld"));
    rest();
    CHECK(!menu().n);
    *known[1] = 0;
}

/**
 * Check that nothing is asked when the user does not want it, and that this is kept.
 * @return (void)
 */
static void setting(void) {
    bool on;
    win_command(w, CMD_SPELLING);
    const int before = asked;
    CHECK(win_command_enabled(w, CMD_SPELLING, &on) && !on);
    rest();
    CHECK(asked == before && !menu().n);
    win_command(w, CMD_SPELLING);
    rest();
    CHECK(asked > before);
    CHECK_STR(menu(), S("wrld"));
    CHECK(win_command_enabled(w, CMD_SPELLING, &on) && on);
}

/**
 * Check that an answer reaches a private window whichever kind of window is at work when it comes,
 * and that the setting is one for both.
 * @return (void)
 */
static void in_private(void) {
    Win* home = w;
    late      = true;
    app_enter(private_window(S("about:blank")) ? app_private() : NULL);
    CHECK(app.prof.incognito && app.wins.n == 1);
    w = app.wins.p[0];
    win_resize(w, 1000, 700, 1);
    win_set_key(w, true);
    Page* p = win_tab(w)->page;
    page_load_html(p,
                   S("<!doctype html><style>*{margin:0;border:0;padding:0}textarea{width:300px;"
                     "height:80px;font:16px/20px monospace}</style><textarea autofocus>hell wrld "
                     "wide</textarea>"),
                   S("https://example.com/"));
    page_run(p, 2000);
    win_focus(w, FOCUS_PAGE);
    rest();
    CHECK(!menu().n);
    app_enter(app_home());
    spell_answer(waiting, &(SpellSpan){5, 9}, 1);
    app_enter(app_private());
    rest();
    CHECK_STR(menu(), S("wrld"));
    win_command(w, CMD_SPELLING);
    CHECK(!app.prof.set.spelling && !app_home()->prof.set.spelling);
    rest();
    CHECK(!menu().n);
    win_command(w, CMD_SPELLING);
    CHECK(app_home()->prof.set.spelling);
    win_command(w, CMD_CLOSE_WINDOW);
    for (int i = 0; i < 100 && app_private(); i++)
        apps_pump(1);
    app_enter(app_home());
    CHECK(!app_private());
    late = false;
    w    = home;
}

/**
 * Test spelling with the real engine.
 * @return (int)
 */
int main(void) {
    static const SpellSource stand_in = {check, guess, learn, ignore};

    char dir[] = "/tmp/cbspellXXXXXX";
    bool busy;
    if (!mkdtemp(dir))
        return 1;
    CHECK(!spell_source);
    spell_source = &stand_in;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    w = app.wins.p[0];
    win_resize(w, 1000, 700, 1);
    win_set_key(w, true);
    win_open(w, S("about:blank"), true, -1);
    win_frame(w, now_ms());
    words();
    setting();
    in_private();
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
