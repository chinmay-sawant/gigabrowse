#include "../../src/shell/split.h"
#include "../test.h"
#include <math.h>
#include <stdlib.h>

static const SplitRoom ROOM = {4, 160, 120};
static const Rect AREA      = {10, 20, 1000, 700};

/**
 * Compare a plan with text.
 * @param p (const SplitPlan*)
 * @param want (const char*)
 * @return (bool)
 */
static bool is(const SplitPlan* p, const char* want) {
    char room[256];
    Buf b = {0};
    split_write(p, &b);
    snprintf(room, sizeof room, "%.*s", (int)b.n, b.p);
    buf_free(&b);
    if (!strcmp(room, want))
        return true;
    printf("  got %s, want %s\n", room, want);
    return false;
}

/**
 * Check that panes do not touch, fill the area with the bars, and that a plan can be kept as text.
 * @param p (const SplitPlan*)
 * @param area (Rect)
 * @return (bool)
 */
static bool sound(const SplitPlan* p, Rect area) {
    SplitPlaces g;
    split_place(p, area, ROOM, &g);
    f32 sum = 0;
    if (g.npanes != p->panes || g.nbars != p->panes - 1)
        return false;
    for (int i = 0; i < g.npanes; i++) {
        Rect a = g.pane[i];
        sum += a.w * a.h;
        if (a.x < area.x || a.y < area.y || a.x + a.w > area.x + area.w + .01f ||
            a.y + a.h > area.y + area.h + .01f)
            return false;
        for (int k = 0; k < i; k++) {
            Rect b = g.pane[k];
            if (a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h)
                return false;
        }
    }
    for (int i = 0; i < g.nbars; i++)
        sum += g.bar[i].r.w * g.bar[i].r.h;
    Buf text = {0};
    SplitPlan again;
    split_write(p, &text);
    bool same = p->panes < 2 || (split_read(buf_str(&text), p->panes, &again) &&
                                 again.panes == p->panes && again.lines == p->lines);
    char was[256];
    snprintf(was, sizeof was, "%.*s", (int)text.n, text.p ? text.p : "");
    same = same && (p->panes < 2 || is(&again, was));
    buf_free(&text);
    bool room = area.w > 20 && area.h > 20;
    return same && (!room || fabsf(sum - area.w * area.h) < 2);
}

/**
 * Add panes at edges of others and take them away.
 * @return (void)
 */
static void insert_remove(void) {
    SplitPlan p = split_plan(1);
    CHECK(p.panes == 1 && p.lines == 0);
    CHECK(split_insert(&p, 0, EDGE_LEFT) == 0 && is(&p, "r(0.5000 0.5000)"));
    CHECK(split_insert(&p, 1, EDGE_RIGHT) == 2 && is(&p, "r(0.3333 0.3333 0.3333)"));
    CHECK(split_insert(&p, 1, EDGE_TOP) == 1);
    CHECK(is(&p, "r(0.3333 0.3333c(0.5000 0.5000) 0.3333)"));
    split_remove(&p, 0);
    CHECK(is(&p, "r(0.5000c(0.5000 0.5000) 0.5000)"));
    split_remove(&p, 2);
    CHECK(is(&p, "c(0.5000 0.5000)"));
    split_remove(&p, 0);
    CHECK(p.panes == 1 && p.lines == 0);

    p = split_plan(3);
    CHECK(is(&p, "r(0.5000 0.5000c(0.5000 0.5000))"));
    CHECK(split_insert(&p, -1, EDGE_BOTTOM) == 3);
    CHECK(is(&p, "c(0.5000r(0.5000 0.5000c(0.5000 0.5000)) 0.5000)"));
    split_remove(&p, 0);
    CHECK(is(&p, "c(0.2500 0.2500 0.5000)"));
    p = split_plan(2);
    CHECK(split_insert(&p, -1, EDGE_LEFT) == 0 && split_insert(&p, -1, EDGE_TOP) == 0);
    CHECK(is(&p, "c(0.5000 0.5000r(0.3333 0.3333 0.3333))"));
    p = split_plan(4);
    CHECK(is(&p, "r(0.5000c(0.5000 0.5000) 0.5000c(0.5000 0.5000))"));
    split_turn(&p);
    CHECK(is(&p, "c(0.5000r(0.5000 0.5000) 0.5000r(0.5000 0.5000))"));
    p = split_plan(PANE_MAX);
    CHECK(p.panes == 5 && p.lines == 3);
}

/**
 * Move dividers, also beyond what the panes need, and even them out.
 * @return (void)
 */
static void divide_area(void) {
    SplitPlaces g;
    SplitPlan p = split_plan(3);
    split_place(&p, AREA, ROOM, &g);
    CHECK(g.pane[0].w == 498 && g.pane[1].x == 512 && g.pane[1].h == 348 && g.pane[2].y == 372);
    CHECK(!g.bar[0].down && g.bar[1].down);
    split_move(&p, AREA, ROOM, 0, 312);
    split_place(&p, AREA, ROOM, &g);
    CHECK(g.pane[0].w == 300 && g.pane[1].x == 314 && g.pane[2].w == 696);
    split_move(&p, AREA, ROOM, 0, -50);
    split_place(&p, AREA, ROOM, &g);
    CHECK(g.pane[0].w == 160);
    split_move(&p, AREA, ROOM, 1, 5000);
    split_place(&p, AREA, ROOM, &g);
    CHECK(g.pane[2].h == 120 && g.pane[0].w == 160);
    split_even(&p, 1);
    split_place(&p, AREA, ROOM, &g);
    CHECK(g.pane[1].h == 348 && g.pane[0].w == 160);
    split_even(&p, -1);
    CHECK(is(&p, "r(0.5000 0.5000c(0.5000 0.5000))"));
    split_move(&p, AREA, ROOM, 7, 100);

    p = split_plan(2);
    split_move(&p, AREA, ROOM, 0, 10 + 249);
    split_insert(&p, 1, EDGE_RIGHT);
    split_place(&p, AREA, ROOM, &g);
    CHECK(fabsf(g.pane[0].w - 246) < 3 && fabsf(g.pane[1].w - g.pane[2].w) < 2);
    Rect small = {0, 0, 200, 100};
    split_place(&p, small, ROOM, &g);
    CHECK(g.pane[0].w == 64 && g.pane[2].w == 64);
    split_move(&p, small, ROOM, 0, 20);
    split_place(&p, AREA, ROOM, &g);
    CHECK(fabsf(g.pane[0].w - 246) < 3);
    split_place(&p, (Rect){0, 0, 0, 0}, ROOM, &g);
    CHECK(g.pane[2].w == 0 && g.pane[2].h == 0);
}

/**
 * Refuse damaged text.
 * @return (void)
 */
static void damaged(void) {
    static const char* const bad[] = {
        "",
        "r",
        "r(",
        "r()",
        "r(1)",
        "r(.5 .5",
        "r(.5 .5))",
        "r(.5 .5) ",
        "r(.5  .5)",
        "r(0 1)",
        "r(-.5 .5)",
        "r(NaN .5)",
        "r(Infinity .5)",
        "x(.5 .5)",
        "r(.5 .5r(.5 .5))",
        "r(.5 .5c(.5))",
        "r(.2 .2 .2 .2 .1 .1)",
        "r(.5c(.5r(.5c(.5r(.5 .5) .5) .5) .5) .5)",
    };
    SplitPlan p = split_plan(2);
    for (size_t i = 0; i < ARRAY_LEN(bad); i++)
        for (int n = 2; n <= PANE_MAX; n++)
            CHECK(!split_read(str_c(bad[i]), n, &p));
    CHECK(is(&p, "r(0.5000 0.5000)"));
    CHECK(!split_read(S("r(.5 .5)"), 3, &p));
    CHECK(split_read(S("r(0.6667 0.1667 0.1667)"), 3, &p) && is(&p, "r(0.6667 0.1667 0.1667)"));
    CHECK(split_read(S("c(2e-1 .2r(.5 .5))"), 3, &p) && is(&p, "c(0.5000 0.5000r(0.5000 0.5000))"));
}

/**
 * Do anything at random many times.
 * @return (void)
 */
static void at_random(void) {
    srand(7);
    SplitPlan p = split_plan(1);
    bool ok     = true;
    for (int i = 0; i < 20000 && ok; i++) {
        int what  = rand() % 6;
        Rect area = {0, 0, (f32)(rand() % 1500), (f32)(rand() % 900)};
        if (what < 2 && p.panes < PANE_MAX) {
            int at = rand() % (p.panes + 1) - 1, was = p.panes;
            int got = split_insert(&p, at, (PaneEdge)(rand() % 4));
            ok      = got >= 0 && got <= was && p.panes == was + 1;
        } else if (what == 2 && p.panes > 1) {
            split_remove(&p, rand() % p.panes);
        } else if (what == 3) {
            split_move(&p, area, ROOM, rand() % 3, (f32)(rand() % 1500));
        } else if (what == 4) {
            split_turn(&p);
        }
        ok = ok && sound(&p, area) && sound(&p, AREA);
    }
    CHECK(ok);
}

/**
 * Run all.
 * @return (int)
 */
int main(void) {
    insert_remove();
    divide_area();
    damaged();
    at_random();
    TEST_DONE();
}
