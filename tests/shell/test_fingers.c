#include "../../src/shell/fingers.h"
#include "../../src/shell/softtext.h"
#include "../test.h"
#include <math.h>

static char heard[256];
static f32 went_x, went_y, scale;

/**
 * FingerSink: write down what came.
 * @param ud (void*)
 * @param e (const FingerEvent*)
 * @return (void)
 */
static void hear(void* ud, const FingerEvent* e) {
    static const char letters[] = {
        [FG_TOUCH] = '.', [FG_TAP] = 'T',       [FG_HOLD] = 'H', [FG_DRAG] = 'd',
        [FG_DROP] = 'D',  [FG_CANCEL] = 'X',    [FG_PAN] = 'p',  [FG_PAN_END] = 'P',
        [FG_PINCH] = 'z', [FG_PINCH_END] = 'Z', [FG_GRAB] = 'G'};
    const size_t n = strlen(heard);
    if (n + 1 < sizeof heard && !(n && heard[n - 1] == letters[e->kind])) {
        heard[n]     = letters[e->kind];
        heard[n + 1] = 0;
    }
    if (e->kind == FG_PAN) {
        went_x += e->dx;
        went_y += e->dy;
    } else if (e->kind == FG_PINCH)
        scale = e->dx;
}

/**
 * Forget what came and tell whether it was this.
 * @param want (const char*)
 * @return (bool)
 */
static bool was(const char* want) {
    const bool ok = !strcmp(heard, want);
    if (!ok)
        fprintf(stderr, "heard %s, not %s\n", heard, want);
    heard[0] = 0;
    return ok;
}

/**
 * One finger: a tap, a long press, a long press that moves on, and scrolling.
 * @return (void)
 */
static void one_finger(void) {
    Fingers f = {0};
    fingers_touch(&f, FINGER_DOWN, 7, 50, 50, 0, hear, NULL);
    CHECK(fingers_tick(&f, 100, hear, NULL) > 100);
    fingers_touch(&f, FINGER_MOVE, 7, 53, 48, 120, hear, NULL);
    fingers_touch(&f, FINGER_UP, 7, 53, 48, 150, hear, NULL);
    CHECK(was(".T"));
    CHECK(fingers_tick(&f, 5000, hear, NULL) == INFINITY);
    CHECK(was(""));

    fingers_touch(&f, FINGER_DOWN, 0, 50, 50, 0, hear, NULL);
    const f64 due = fingers_tick(&f, 1, hear, NULL);
    CHECK(due > 200 && due < 1000);
    fingers_tick(&f, due, hear, NULL);
    CHECK(was(".H"));
    fingers_touch(&f, FINGER_MOVE, 0, 90, 60, due + 50, hear, NULL);
    fingers_touch(&f, FINGER_UP, 0, 90, 60, due + 90, hear, NULL);
    CHECK(was("dD"));

    fingers_touch(&f, FINGER_DOWN, 0, 50, 50, 0, hear, NULL);
    fingers_tick(&f, 5000, hear, NULL);
    fingers_touch(&f, FINGER_DOWN, 1, 300, 300, 5010, hear, NULL);
    fingers_touch(&f, FINGER_MOVE, 1, 340, 300, 5020, hear, NULL);
    CHECK(was(".H"));
    fingers_touch(&f, FINGER_MOVE, 0, 70, 50, 5030, hear, NULL);
    fingers_touch(&f, FINGER_UP, 0, 70, 50, 5040, hear, NULL);
    fingers_touch(&f, FINGER_UP, 1, 340, 300, 5050, hear, NULL);
    CHECK(was("dD"));

    went_x = went_y = 0;
    fingers_touch(&f, FINGER_DOWN, 0, 100, 400, 0, hear, NULL);
    for (int i = 1; i <= 20; i++)
        fingers_touch(&f, FINGER_MOVE, 0, 100 + (f32)(i % 3), 400 - 10.f * (f32)i, i * 8, hear,
                      NULL);
    CHECK(fingers_tick(&f, 5000, hear, NULL) == INFINITY);
    fingers_touch(&f, FINGER_UP, 0, 100, 200, 170, hear, NULL);
    CHECK(was(".pP"));
    CHECK(went_x == 0 && went_y > 185 && went_y <= 200);
}

/**
 * On a slider a finger that goes sideways moves it, and one that goes up scrolls.
 * @return (void)
 */
static void slider(void) {
    for (int up = 0; up < 2; up++) {
        Fingers f = {0};
        fingers_touch(&f, FINGER_DOWN, 0, 100, 100, 0, hear, NULL);
        f.pans = FINGER_ALONG;
        for (int i = 1; i <= 5; i++)
            fingers_touch(&f, FINGER_MOVE, 0, 100 + (up ? 0 : 9.f * (f32)i),
                          100 - (up ? 9.f * (f32)i : 0), i * 8, hear, NULL);
        fingers_touch(&f, FINGER_UP, 0, 145, 100, 60, hear, NULL);
        CHECK(was(up ? ".pP" : ".GdD"));
    }
}

/**
 * Two fingers: zooming, also when it began as scrolling, and what is left of it is no tap.
 * @return (void)
 */
static void two_fingers(void) {
    Fingers f = {0};
    fingers_touch(&f, FINGER_DOWN, 1, 100, 100, 0, hear, NULL);
    fingers_touch(&f, FINGER_DOWN, 2, 200, 100, 10, hear, NULL);
    fingers_touch(&f, FINGER_MOVE, 1, 50, 100, 20, hear, NULL);
    fingers_touch(&f, FINGER_MOVE, 2, 250, 100, 20, hear, NULL);
    CHECK(fabsf(scale - 2) < .01f);
    fingers_touch(&f, FINGER_DOWN, 3, 10, 10, 25, hear, NULL);
    fingers_touch(&f, FINGER_UP, 1, 50, 100, 30, hear, NULL);
    fingers_touch(&f, FINGER_MOVE, 2, 20, 300, 40, hear, NULL);
    fingers_touch(&f, FINGER_UP, 2, 20, 300, 50, hear, NULL);
    fingers_touch(&f, FINGER_UP, 3, 10, 10, 60, hear, NULL);
    CHECK(was(".zZ"));

    fingers_touch(&f, FINGER_DOWN, 1, 100, 100, 0, hear, NULL);
    fingers_touch(&f, FINGER_MOVE, 1, 100, 150, 10, hear, NULL);
    fingers_touch(&f, FINGER_DOWN, 2, 100, 151, 20, hear, NULL);
    fingers_touch(&f, FINGER_MOVE, 2, 100, 150, 30, hear, NULL);
    CHECK(isfinite(scale) && scale > 0);
    fingers_touch(&f, FINGER_CANCEL, 0, 0, 0, 40, hear, NULL);
    CHECK(was(".pPzZ"));
    fingers_touch(&f, FINGER_UP, 1, 0, 0, 50, hear, NULL);
    fingers_touch(&f, FINGER_DOWN, 1, 0, 0, 60, hear, NULL);
    fingers_tick(&f, 900, hear, NULL);
    fingers_touch(&f, FINGER_CANCEL, 1, 0, 0, 910, hear, NULL);
    CHECK(was(".HX"));
}

/**
 * Tell whether a change of the text is told right.
 * @param before (const char*)
 * @param now (const char*)
 * @param mark (int) bytes at its end that are being composed
 * @param drop (int)
 * @param add (const char*)
 * @return (bool)
 */
static bool typed(const char* before, const char* now, int mark, int drop, const char* add) {
    const Str n        = str_c(now);
    const SoftChange c = soft_change(str_c(before), n, n.n - (size_t)mark, n.n);
    return c.drop == drop && str_eq(c.add, str_c(add)) && c.mark.n == (size_t)mark;
}

/**
 * A keyboard types, corrects, takes back and composes.
 * @return (void)
 */
static void keyboard(void) {
    CHECK(typed("", "a", 0, 0, "a"));
    CHECK(typed("ab", "abc", 0, 0, "c"));
    CHECK(typed("abc", "ab", 0, 1, ""));
    CHECK(typed("teh", "the ", 0, 2, "he "));
    CHECK(typed("", "hel", 3, 0, ""));
    CHECK(typed("", "hello ", 0, 0, "hello "));
    CHECK(typed("hello world", "hello world", 5, 5, ""));
    CHECK(typed("a", "a\n", 0, 0, "\n"));
    CHECK(typed("\xE0\xA4\x95", "\xE0\xA4\x95\xE0\xA4\xBE", 0, 1, "\xE0\xA4\x95\xE0\xA4\xBE"));
    CHECK(typed("x\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7", "x", 0,
                1, ""));
    const SoftChange c = soft_change(S("one two"), S("one2 two"), 0, 4);
    CHECK(!c.mark.n && c.drop == 4 && str_eq(c.add, S("2 two")));
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    one_finger();
    slider();
    two_fingers();
    keyboard();
    TEST_DONE();
}
