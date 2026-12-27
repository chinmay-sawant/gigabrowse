#include "../test.h"
#include "css.h"
#include <math.h>
#include <stdlib.h>

static Arena A;

typedef struct Page {
    Document* d;
    StyleEngine* se;
    FontSet* fs;
    Sheet* sheet;
} Page;

/**
 * Replace the page's only author sheet by one parsed from css.
 * @param g (Page*)
 * @param css (const char*)
 * @return (void)
 */
static void sheet(Page* g, const char* css) {
    Sheet* old = g->sheet;
    g->sheet   = sheet_parse(str_c(css), S("http://t/"), ORIGIN_AUTHOR);
    style_set_sheets(g->se, &g->d->n, &g->sheet, 1);
    if (old)
        sheet_unref(old);
}

/**
 * Build a styled 800x600 page from css and html; the caller ends it with close_page().
 * @param css (const char*)
 * @param html (const char*)
 * @return (Page)
 */
static Page open_page(const char* css, const char* html) {
    Page g = {.d = doc_new(true), .fs = fontset_new()};
    html_parse(g.d, str_c(html), true);
    g.se = style_engine_new(g.d, g.fs, NULL);
    style_set_env(g.se, &(MediaEnv){.width = 800, .height = 600, .dpr = 1, .page_zoom = 1});
    sheet(&g, css);
    style_update(g.se);
    return g;
}

/**
 * Free the style engine, sheet, fonts and document of a page.
 * @param g (Page*)
 * @return (void)
 */
static void close_page(Page* g) {
    style_engine_free(g->se);
    sheet_unref(g->sheet);
    fontset_free(g->fs);
    doc_free(g->d);
}

/**
 * Return the element with id n, or NULL.
 * @param g (Page*)
 * @param n (const char*)
 * @return (Element*)
 */
static Element* id(Page* g, const char* n) { return doc_by_id(g->d, atom(str_c(n))); }

/**
 * Set the class attribute of element n and update styles.
 * @param g (Page*)
 * @param n (const char*)
 * @param c (const char*)
 * @return (void)
 */
static void cls(Page* g, const char* n, const char* c) {
    el_set(id(g, n), ATOM("class"), str_c(c));
    style_update(g->se);
}

/**
 * Advance animations to time t in seconds and restyle; true while any still needs frames.
 * @param g (Page*)
 * @param t (f64)
 * @return (bool)
 */
static bool tick(Page* g, f64 t) {
    bool r = style_tick(g->se, t);
    style_update(g->se);
    return r;
}

/**
 * Return the current computed value of prop on element n, as C text in the test arena.
 * @param g (Page*)
 * @param n (const char*)
 * @param prop (const char*)
 * @return (const char*)
 */
static const char* get(Page* g, const char* n, const char* prop) {
    style_update(g->se);
    Buf b = {0};
    style_serialize(g->se, style_of(g->se, id(g, n)), str_c(prop), NULL, &b);
    Str r = arena_str(&A, buf_str(&b));
    buf_free(&b);
    return r.p;
}

/**
 * All queued events: "type name@elapsed#id; "
 * @param g (Page*)
 * @return (const char*)
 */
static const char* events(Page* g) {
    Buf b = {0};
    for (AnimEvent ev; style_next_anim_event(g->se, &ev);) {
        if (!strcmp(ev.type, "finish") || !strcmp(ev.type, "cancel"))
            continue;
        buf_printf(&b, "%s " STR_FMT "@%g#" STR_FMT "%s; ", ev.type, STR_ARG(ev.name),
                   (f64)ev.elapsed, STR_ARG(el_get(ev.target, ATOM("id"))),
                   ev.pseudo < 0 ? ""
                   : ev.pseudo   ? "::after"
                                 : "::before");
    }
    Str r = arena_str(&A, buf_str(&b));
    buf_free(&b);
    return r.p;
}

#define IS(want, got) CHECK_STR(str_c(got), str_c(want))

/**
 * Check values and events of one delayed transition, also when a frame skips all of it.
 * @return (void)
 */
static void basic_transition(void) {
    Page g = open_page("#a { left: 0px; transition: left 10s linear 2s } #a.x { left: 100px }",
                       "<div id=a></div>");
    CHECK(!tick(&g, 1));
    cls(&g, "a", "x");
    IS("0px", get(&g, "a", "left"));
    IS("transitionrun left@0#a; ", events(&g));
    CHECK(tick(&g, 5));
    CHECK(tick(&g, 6));
    IS("0px", get(&g, "a", "left"));
    IS("", events(&g));
    tick(&g, 9);
    IS("20px", get(&g, "a", "left"));
    IS("transitionstart left@0#a; ", events(&g));
    tick(&g, 16);
    IS("90px", get(&g, "a", "left"));
    CHECK(!tick(&g, 17));
    IS("100px", get(&g, "a", "left"));
    IS("transitionend left@10#a; ", events(&g));
    CHECK(!tick(&g, 18));
    cls(&g, "a", "");
    tick(&g, 20);
    tick(&g, 100);
    IS("transitionrun left@0#a; transitionstart left@0#a; transitionend left@10#a; ", events(&g));
    IS("0px", get(&g, "a", "left"));
    close_page(&g);
}

/**
 * Check the shortened duration of a reversed transition (css-transitions-1, 3.1).
 * @return (void)
 */
static void reversing(void) {
    Page g = open_page(
        "#a { left: 0px; transition: left 10s linear } #a.x { left: 100px } #a.y { left: 40px }",
        "<div id=a></div>");
    tick(&g, 0);
    cls(&g, "a", "x");
    tick(&g, 0);
    tick(&g, 2);
    IS("20px", get(&g, "a", "left"));
    events(&g);
    cls(&g, "a", "");
    IS("transitioncancel left@2#a; transitionrun left@0#a; ", events(&g));
    IS("20px", get(&g, "a", "left"));
    tick(&g, 2);
    tick(&g, 3);
    IS("10px", get(&g, "a", "left"));
    cls(&g, "a", "x");
    tick(&g, 3);
    tick(&g, 7.5);
    IS("55px", get(&g, "a", "left"));
    cls(&g, "a", "y");
    tick(&g, 7.5);
    tick(&g, 12.5);
    IS("47.5px", get(&g, "a", "left"));
    tick(&g, 17.5);
    IS("40px", get(&g, "a", "left"));
    close_page(&g);
}

/**
 * Check which changes start no transition, need allow-discrete, or cancel a running one.
 * @return (void)
 */
static void when_not(void) {
    Page g =
        open_page("div { transition: all 1s linear } #a.x { display: block; float: left; left: 1px "
                  "} #a.n { display: none } #b { transition: all 1s linear allow-discrete } #b.x { "
                  "float: left } #c { left: 0; transition: none } #c.x { left: 9px; }"
                  "#d { transition: left 1s; left: 0 } #d.x { left: 5px; transition: top 1s }",
                  "<div id=a></div><div id=b></div><div id=c></div><div id=d></div>");
    tick(&g, 0);
    events(&g);
    cls(&g, "a", "x");
    IS("", events(&g));
    cls(&g, "b", "x");
    IS("transitionrun float@0#b; ", events(&g));
    tick(&g, 0);
    tick(&g, 0.4);
    IS("none", get(&g, "b", "float"));
    tick(&g, 0.6);
    IS("left", get(&g, "b", "float"));
    cls(&g, "c", "x");
    cls(&g, "d", "x");
    IS("transitionstart float@0#b; ", events(&g));
    el_set(id(&g, "a"), ATOM("style"), S("left: 50px"));
    style_update(g.se);
    IS("transitionrun left@0#a; ", events(&g));
    tick(&g, 1);
    tick(&g, 1.5);
    IS("25.5px", get(&g, "a", "left"));
    cls(&g, "a", "n");
    IS("transitionstart left@0#a; transitionend float@1#b; transitioncancel left@0.5#a; ",
       events(&g));
    cls(&g, "a", "");
    IS("50px", get(&g, "a", "left"));
    close_page(&g);
}

/**
 * Check @starting-style on entry and the late switch of display on exit.
 * @return (void)
 */
static void starting(void) {
    Page g = open_page(
        "#a { opacity: 1; display: none; transition: opacity 1s linear, display 1s allow-discrete "
        "} #a.x { display: block } @starting-style { #a.x { opacity: 0 } }",
        "<div id=a></div>");
    tick(&g, 0);
    cls(&g, "a", "x");
    IS("0", get(&g, "a", "opacity"));
    tick(&g, 0);
    tick(&g, 0.25);
    IS("0.25", get(&g, "a", "opacity"));
    tick(&g, 1);
    IS("1", get(&g, "a", "opacity"));
    events(&g);
    sheet(&g, "#a { opacity: 0; display: none; transition: opacity 1s linear, display 1s "
              "allow-discrete } #a.x { opacity: 1; display: block }");
    style_update(g.se);
    events(&g);
    tick(&g, 2);
    cls(&g, "a", "");
    tick(&g, 2);
    tick(&g, 2.5);
    IS("0.5", get(&g, "a", "opacity"));
    IS("block", get(&g, "a", "display"));
    tick(&g, 3);
    IS("none", get(&g, "a", "display"));
    IS("transitionrun display@0#a; transitionrun opacity@0#a; transitionstart display@0#a; "
       "transitionstart opacity@0#a; transitionend display@1#a; transitionend opacity@1#a; ",
       events(&g));
    close_page(&g);
}

/**
 * Check that descendants follow an inherited transition and start none themselves.
 * @return (void)
 */
static void inherited(void) {
    Page g = open_page("div { transition: color 1s linear } #a { color: rgb(0, 0, 0) } #a.x { "
                       "color: rgb(200, 0, 0) } p { font-size: 10px } #a.x p { width: 1em }",
                       "<div id=a><div id=b><p id=c></p></div></div>");
    tick(&g, 0);
    cls(&g, "a", "x");
    IS("transitionrun color@0#a; ", events(&g));
    tick(&g, 0);
    tick(&g, 0.5);
    IS("rgb(100, 0, 0)", get(&g, "a", "color"));
    IS("rgb(100, 0, 0)", get(&g, "b", "color"));
    IS("rgb(100, 0, 0)", get(&g, "c", "color"));
    tick(&g, 1);
    IS("rgb(200, 0, 0)", get(&g, "c", "color"));
    IS("transitionstart color@0#a; transitionend color@1#a; ", events(&g));
    close_page(&g);
}

/**
 * Check that a change made when a transition has just ended goes on from its end, not from the last
 * frame before that.
 * @return (void)
 */
static void one_after_another(void) {
    Page g = open_page("#a { width: 0; transition: width 1s linear } #a.x { width: 100px } "
                       "#a.y { transition: width 0s 1s } #b { width: 0; height: 0; transition: "
                       "all 1s linear }",
                       "<div id=a></div><div id=b></div>");
    cls(&g, "a", "x");
    tick(&g, 0);
    tick(&g, .9);
    IS("90px", get(&g, "a", "width"));
    style_tick(g.se, 1.1);
    cls(&g, "a", "y");
    IS("100px", get(&g, "a", "width"));
    tick(&g, 1.2);
    tick(&g, 2);
    IS("100px", get(&g, "a", "width"));
    tick(&g, 2.3);
    IS("0px", get(&g, "a", "width"));
    el_set(id(&g, "b"), ATOM("style"), S("width: 100px"));
    style_update(g.se);
    tick(&g, 3);
    style_tick(g.se, 3.5);
    el_set(id(&g, "b"), ATOM("style"), S("width: 100px; height: 100px"));
    style_update(g.se);
    tick(&g, 3.5);
    tick(&g, 3.75);
    IS("75px", get(&g, "b", "width"));
    IS("25px", get(&g, "b", "height"));
    close_page(&g);
}

/**
 * Check transitions of registered custom properties and discrete ones of unregistered ones.
 * @return (void)
 */
static void variables(void) {
    Page g =
        open_page("@property --n { syntax: '<number>'; inherits: true; initial-value: 0 } #a { "
                  "--n: 0; --u: a; transition: --n 1s linear, --u 1s linear allow-discrete } #a.x "
                  "{ --n: 10; --u: b } #b { width: calc(var(--n) * 1px); content: var(--u) }",
                  "<div id=a><p id=b></p></div>");
    tick(&g, 0);
    cls(&g, "a", "x");
    tick(&g, 0);
    tick(&g, 0.4);
    IS("4", get(&g, "a", "--n"));
    IS("4px", get(&g, "b", "width"));
    IS("a", get(&g, "a", "--u"));
    tick(&g, 0.7);
    IS("7px", get(&g, "b", "width"));
    IS("b", get(&g, "a", "--u"));
    tick(&g, 1);
    IS("10px", get(&g, "b", "width"));
    close_page(&g);
}

/**
 * Check delay, fill, direction, pausing, list edits, rule edits and events of CSS animations.
 * @return (void)
 */
static void keyframes(void) {
    Page g =
        open_page("@keyframes k { from { left: 0px } 50% { left: 10px; animation-timing-function: "
                  "step-end } to { left: 100px } } @keyframes m { to { top: 8px } }"
                  "div { left: 5px; top: 0 } #a { animation: k 10s linear 1s 3 alternate } #a.p { "
                  "animation-play-state: paused } #a.q { animation: m 1s linear, k 10s linear 1s 3 "
                  "alternate } #a::before { content: 'x'; animation: m 2s linear both }",
                  "<div id=a></div>");
    IS("5px", get(&g, "a", "left"));
    CHECK(tick(&g, 0));
    IS("animationstart m@0#a::before; ", events(&g));
    tick(&g, 0.5);
    IS("5px", get(&g, "a", "left"));
    tick(&g, 1);
    IS("0px", get(&g, "a", "left"));
    tick(&g, 3.5);
    IS("5px", get(&g, "a", "left"));
    tick(&g, 7);
    IS("10px", get(&g, "a", "left"));
    IS("animationstart k@0#a; animationend m@2#a::before; ", events(&g));
    tick(&g, 13.5);
    IS("10px", get(&g, "a", "left"));
    tick(&g, 18.5);
    IS("5px", get(&g, "a", "left"));
    IS("animationiteration k@10#a; ", events(&g));
    cls(&g, "a", "p");
    tick(&g, 18.5);
    tick(&g, 30);
    IS("5px", get(&g, "a", "left"));
    cls(&g, "a", "q");
    tick(&g, 30);
    tick(&g, 32);
    IS("1px", get(&g, "a", "left"));
    IS("animationstart m@0#a; animationend m@1#a; ", events(&g));
    cls(&g, "a", "");
    tick(&g, 42.5);
    IS("5px", get(&g, "a", "left"));
    IS("animationend k@30#a; ", events(&g));
    Rule* r         = sheet_rule(g.sheet, 0);
    const char* exc = NULL;
    el_set(id(&g, "a"), ATOM("style"), S("animation: none"));
    style_update(g.se);
    el_set(id(&g, "a"), ATOM("style"), S("animation: k 10s linear infinite"));
    style_update(g.se);
    tick(&g, 50);
    tick(&g, 52.5);
    IS("5px", get(&g, "a", "left"));
    CHECK(rule_insert(r, S("20% { left: 50px }"), rule_nchildren(r), &exc));
    style_set_sheets(g.se, &g.d->n, &g.sheet, 1);
    IS("43.3333px", get(&g, "a", "left"));
    events(&g);
    el_set(id(&g, "a"), ATOM("style"), S(""));
    el_set(id(&g, "a"), ATOM("class"), S("z"));
    sheet(&g, "div { left: 1px }");
    style_update(g.se);
    CHECK(strstr(events(&g), "animationcancel k@2.5#a") != NULL);
    IS("1px", get(&g, "a", "left"));
    close_page(&g);
}

/**
 * Check the cascade order of animations, !important declarations and transitions.
 * @return (void)
 */
static void precedence(void) {
    Page g =
        open_page("@keyframes k { from, to { left: 10px; top: 10px; width: 10px !important } } #a "
                  "{ left: 1px; top: 1px !important; width: 1px; animation: k 10s both } #a.x { "
                  "left: 2px; top: 5px !important }"
                  "#b { left: 0px; transition: left 10s linear } #b.x { left: 100px !important }",
                  "<div id=a></div><div id=b></div>");
    tick(&g, 0);
    IS("10px", get(&g, "a", "left"));
    IS("1px", get(&g, "a", "top"));
    IS("1px", get(&g, "a", "width"));
    cls(&g, "b", "x");
    tick(&g, 0);
    tick(&g, 5);
    IS("50px", get(&g, "b", "left"));
    close_page(&g);
}

/**
 * Check animation-composition: replace, add and accumulate, and fills across a restyle.
 * @return (void)
 */
static void composite(void) {
    Page g = open_page("@keyframes a1 { to { transform: translateX(10px); left: 10px; opacity: .5 "
                       "} } @keyframes a2 { from, to { transform: rotate(90deg); left: 7px } }"
                       "#a { left: 100px; transform: translateX(1px); animation: a1 1s linear "
                       "forwards, a2 1s forwards; animation-composition: replace, add }"
                       "#b { left: 100px; transform: translateX(1px); animation: a2 1s both; "
                       "animation-composition: accumulate }",
                       "<div id=a></div><div id=b></div>");
    tick(&g, 0);
    tick(&g, 0.5);
    IS("62px", get(&g, "a", "left"));
    IS("matrix(0, 1, -1, 0, 5.5, 0)", get(&g, "a", "transform"));
    IS("107px", get(&g, "b", "left"));
    tick(&g, 2);
    IS("17px", get(&g, "a", "left"));
    CHECK(!tick(&g, 3));
    IS("17px", get(&g, "a", "left"));
    style_invalidate_all(g.se);
    IS("17px", get(&g, "a", "left"));
    close_page(&g);
}

/**
 * Create and play a script animation of prop on target; no from leaves the start keyframe out.
 * @param g (Page*)
 * @param target (const char*)
 * @param prop (const char*)
 * @param from (const char*)
 * @param to (const char*)
 * @param t (AnimTiming)
 * @param comp (u8)
 * @return (StyleAnim*)
 */
static StyleAnim* animate(Page* g, const char* target, const char* prop, const char* from,
                          const char* to, AnimTiming t, u8 comp) {
    Str p = str_c(prop), v[2] = {str_c(from), str_c(to)};
    AnimKeyframe k[2] = {{.offset = NAN, .composite = 3, .props = &p, .values = &v[0], .n = 1},
                         {.offset = NAN, .composite = 3, .props = &p, .values = &v[1], .n = 1}};
    const char* exc   = NULL;
    StyleAnim* a =
        style_anim_new(g->se, id(g, target), -1, from ? k : k + 1, from ? 2 : 1, &t, comp, &exc);
    CHECK(a && !exc);
    CHECK(style_anim_play(a, &exc));
    return a;
}

/**
 * Return a snapshot of the state of an animation.
 * @param a (StyleAnim*)
 * @return (AnimInfo)
 */
static AnimInfo info(StyleAnim* a) {
    AnimInfo i;
    style_anim_info(a, &i);
    return i;
}

/**
 * Drain the queued animation events and return how many had the given type.
 * @param g (Page*)
 * @param type (const char*)
 * @return (int)
 */
static int count(Page* g, const char* type) {
    int n = 0;
    for (AnimEvent ev; style_next_anim_event(g->se, &ev);)
        n += !strcmp(ev.type, type);
    return n;
}

/**
 * Drive a script animation through play, rate, reverse, pause, seek, finish and replay.
 * @return (void)
 */
static void script(void) {
    Page g = open_page("#a { left: 5px }", "<section id=s><div id=a></div></section>");
    tick(&g, 10);
    StyleAnim* a =
        animate(&g, "a", "left", "0px", "100px", (AnimTiming){.dur = 10, .iters = 1, .fill = 4}, 0);
    CHECK(info(a).pending && info(a).state == ANIM_RUNNING && info(a).current == 0 &&
          isnan(info(a).start));
    IS("0px", get(&g, "a", "left"));
    CHECK(tick(&g, 10));
    CHECK(!info(a).pending && info(a).start == 10);
    tick(&g, 12);
    IS("20px", get(&g, "a", "left"));
    style_anim_set_rate(a, 2);
    IS("20px", get(&g, "a", "left"));
    tick(&g, 13);
    IS("40px", get(&g, "a", "left"));
    CHECK(style_anim_reverse(a, NULL));
    tick(&g, 13);
    tick(&g, 14);
    IS("20px", get(&g, "a", "left"));
    CHECK(style_anim_pause(a, NULL));
    tick(&g, 14);
    CHECK(!tick(&g, 20));
    CHECK(info(a).state == ANIM_PAUSED);
    IS("20px", get(&g, "a", "left"));
    CHECK(style_anim_set_current(a, 7, NULL));
    IS("70px", get(&g, "a", "left"));
    CHECK(count(&g, "finish") == 0);
    CHECK(style_anim_finish(a, NULL));
    CHECK(info(a).state == ANIM_FINISHED && info(a).current == 0);
    CHECK(count(&g, "finish") == 1);
    IS("5px", get(&g, "a", "left"));
    CHECK(style_anims(g.se, id(&g, "a"), false, NULL, 0) == 0);
    style_anim_set_rate(a, 1);
    CHECK(style_anim_play(a, NULL));
    tick(&g, 21);
    tick(&g, 26);
    IS("60px", get(&g, "a", "left"));
    CHECK(style_anims(g.se, id(&g, "a"), false, NULL, 0) == 1);
    CHECK(style_anims(g.se, id(&g, "s"), false, NULL, 0) == 0);
    CHECK(style_anims(g.se, id(&g, "s"), true, NULL, 0) == 1);
    StyleAnim* b =
        animate(&g, "a", "left", NULL, "10px", (AnimTiming){.dur = 10, .iters = 1, .fill = 3}, 1);
    tick(&g, 26);
    tick(&g, 28.5);
    IS("87.5px", get(&g, "a", "left"));
    StyleAnim* both[2];
    CHECK(style_anims(g.se, NULL, false, both, 2) == 2 && both[0] == a && both[1] == b);
    style_anim_cancel(a);
    CHECK(info(a).state == ANIM_IDLE && isnan(info(a).current));
    CHECK(count(&g, "cancel") == 1);
    IS("7.5px", get(&g, "a", "left"));
    tick(&g, 40);
    IS("15px", get(&g, "a", "left"));
    style_anim_commit(b);
    style_anim_cancel(b);
    IS("15px", get(&g, "a", "left"));
    CHECK_STR(el_get(id(&g, "a"), ATOM("style")), S("left: 15px;"));
    style_anim_unref(a);
    style_anim_unref(b);
    close_page(&g);
}

/**
 * Check keyframe validation, computed offsets, easing text and timing round trips.
 * @return (void)
 */
static void script_details(void) {
    Page g = open_page("@keyframes k { 0% { top: 1px } to { top: 3px; animation-timing-function: "
                       "linear } } #a { left: 5px; animation: k 4s ease-in } #a.x { "
                       "animation-duration: 8s; animation-play-state: paused }",
                       "<div id=a></div>");
    tick(&g, 0);
    const char* exc = NULL;
    Str p[2] = {S("left"), S("nonsense")}, v[2] = {S("1px"), S("2px")};
    AnimTiming t      = {.dur = 1, .iters = 1, .easing = S("bogus(1)")};
    AnimKeyframe k[4] = {{.offset = 0.5, .props = p, .values = v, .n = 2},
                         {.offset = 0.25, .props = p, .values = v, .n = 1}};
    CHECK(!style_anim_new(g.se, id(&g, "a"), -1, NULL, 0, &t, 0, &exc) &&
          !strcmp(exc, "TypeError"));
    t.easing = S("ease-out");
    t.iters  = -1;
    CHECK(!style_anim_new(g.se, id(&g, "a"), -1, NULL, 0, &t, 0, &exc));
    t.iters = 1;
    CHECK(!style_anim_new(g.se, id(&g, "a"), -1, k, 2, &t, 0, &exc) && !strcmp(exc, "TypeError"));
    {
        StyleAnim* z = style_anim_new(g.se, NULL, -1, k, 1, &t, 0, &exc);
        CHECK(z);
        style_anim_unref(z);
    }
    for (int i = 0; i < 4; i++)
        k[i] = (AnimKeyframe){
            .offset = NAN, .easing = S("steps( 2 )"), .props = p, .values = v, .n = 2};
    k[1].offset  = 0.1;
    StyleAnim* a = style_anim_new(g.se, id(&g, "a"), -1, k, 4, &t, 0, &exc);
    const AnimKeyframe* o;
    CHECK(style_anim_keyframes(a, &o) == 4);
    CHECK(isnan(o[0].offset) && o[0].computed == 0 && o[1].offset == 0.1 &&
          fabs(o[2].computed - 0.55) < 1e-9 && o[3].computed == 1);
    CHECK_STR(o[0].easing, S("steps(2)"));
    CHECK(o[0].n == 1);
    AnimTiming back;
    style_anim_timing(a, &back);
    CHECK_STR(back.easing, S("ease-out"));
    CHECK(style_anim_set_timing(a, &back, &exc));
    style_anim_timing(a, &back);
    back.iters = INFINITY;
    CHECK(style_anim_set_timing(a, &back, &exc));
    CHECK(style_anim_play(a, &exc));
    CHECK(!style_anim_finish(a, &exc) && !strcmp(exc, "InvalidStateError"));
    style_anim_unref(a);
    StyleAnim* css;
    CHECK(style_anims(g.se, id(&g, "a"), false, &css, 1) == 2);
    CHECK(info(css).kind == ANIM_CSS);
    CHECK(style_anim_keyframes(css, &o) == 2);
    CHECK_STR(o[0].easing, S("ease-in"));
    CHECK_STR(o[1].easing, S("linear"));
    CHECK(o[1].n == 1 && str_eq(o[1].props[0], S("top")) && str_eq(o[1].values[0], S("3px")));
    CHECK(style_anim_set_keyframes(css, k, 1, &exc));
    style_anim_timing(css, &back);
    back.dur = 2;
    CHECK(style_anim_set_timing(css, &back, &exc) && style_anim_play(css, &exc));
    cls(&g, "a", "x");
    CHECK(info(css).active_dur == 2 && info(css).state == ANIM_RUNNING);
    close_page(&g);
}

/**
 * Check that removing targets cancels animations and that a handle outlives the engine.
 * @return (void)
 */
static void removal(void) {
    Page g = open_page("@keyframes k { to { left: 10px } } div { animation: k 1s infinite; left: 0 "
                       "} #b { transition: left 1s } #b.x { left: 5px }",
                       "<section id=s><div id=a></div><div id=b></div></section>");
    tick(&g, 0);
    cls(&g, "b", "x");
    StyleAnim* a =
        animate(&g, "a", "top", "0px", "10px", (AnimTiming){.dur = 1, .iters = INFINITY}, 0);
    tick(&g, 0);
    tick(&g, 0.5);
    Element* s = id(&g, "s");
    node_remove(&s->n);
    style_update(g.se);
    CHECK(strstr(events(&g), "animationcancel k@0.5#a") != NULL);
    tick(&g, 0.7);
    CHECK(dom_collect_detached(g.d) >= 3);
    tick(&g, 0.9);
    CHECK(info(a).target == NULL);
    CHECK(style_anim_set_current(a, 0.2, NULL));
    style_anim_play(a, NULL);
    tick(&g, 1.5);
    close_page(&g);
    CHECK(!style_anim_set_current(a, 0.2, NULL));
    style_anim_play(a, NULL);
    style_anim_cancel(a);
    style_anim_unref(a);
}

static u32 seed = 11;

/**
 * Return a pseudo-random number below n.
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    seed = seed * 1103515245u + 12345u;
    return (seed >> 9) % n;
}

#define PICK(a) (a)[rnd(ARRAY_LEN(a))]

typedef struct Soup {
    Page g;
    Element* e[6];
    Node* body;
    StyleAnim* s[4];
    f64 now;
} Soup;

static const char *const prop[]       = {"left",    "transform", "color",     "width",
                                         "display", "--v",       "font-size", "margin"},
                         *const val[] = {"1px", "50%",     "rotate(3deg)",   "red",      "none",
                                         "7",   "inherit", "calc(1em + 1%)", "var(--v)", "auto"};

/**
 * Call a random method of a script animation.
 * @param a (StyleAnim*)
 * @param now (f64) seconds
 * @return (void)
 */
static void soup_call(StyleAnim* a, f64 now) {
    switch (rnd(8)) {
    case 0:
        style_anim_pause(a, NULL);
        break;
    case 1:
        style_anim_reverse(a, NULL);
        break;
    case 2:
        style_anim_finish(a, NULL);
        break;
    case 3:
        style_anim_cancel(a);
        break;
    case 4:
        style_anim_set_current(a, rnd(4), NULL);
        break;
    case 5:
        style_anim_set_rate(a, (f64)rnd(5) - 2);
        break;
    case 6:
        style_anim_set_start(a, rnd(2) ? NAN : now);
        break;
    default:
        style_anim_commit(a);
        break;
    }
}

/**
 * Start a script animation with random keyframes and timing on x, in place of the k-th one.
 * @param u (Soup*)
 * @param x (Element*)
 * @param k (int)
 * @return (void)
 */
static void soup_animate(Soup* u, Element* x, int k) {
    Str p = str_c(PICK(prop)), v[2] = {str_c(PICK(val)), str_c(PICK(val))};
    AnimKeyframe kf[2] = {
        {.offset = NAN, .props = &p, .values = &v[0], .n = 1, .composite = (u8)rnd(4)},
        {.offset = NAN, .props = &p, .values = &v[1], .n = 1}};
    AnimTiming t = {
        .dur = rnd(3), .iters = rnd(3), .delay = rnd(2), .fill = (u8)rnd(5), .dir = (u8)rnd(4)};
    style_anim_unref(u->s[k]);
    u->s[k] =
        style_anim_new(u->g.se, x, (int)rnd(3) - 1, kf, 1 + (int)rnd(2), &t, (u8)rnd(3), NULL);
    if (u->s[k])
        style_anim_play(u->s[k], NULL);
}

/**
 * Replace the page's sheet by keyframes and nine random rules.
 * @param u (Soup*)
 * @return (void)
 */
static void soup_sheet(Soup* u) {
    static const char* const css[] = {
        "@keyframes k { from { left: 0; color: red } 30% { transform: rotate(20deg) scale(2) } to "
        "{ left: 10%; width: calc(1em + 3px) } } @keyframes m { to { display: none; --v: 3; "
        "box-shadow: 1px 1px red } } @keyframes n { 0%, 100% { filter: blur(2px) } }",
        "@keyframes k { to { font-size: 30px; margin-inline-start: 4px } }"};
    static const char* const rule[] = {
        ".a { animation: k 1s }",
        ".b { animation: m .5s infinite alternate, k 2s both }",
        ".c { transition: all 1s allow-discrete }",
        ".d { transition: left .3s, --v 1s; --v: 2 }",
        ".a { left: 5px; color: blue }",
        ".b { left: 50%; transform: translate(3px, 1em) }",
        ".c { display: none }",
        ".d { width: 3em; font-size: 2em; box-shadow: 0 0 3px blue, 1px 2px red }",
        ".a::before { content: 'x'; animation: n 1s 2; transition: color 1s }",
        ".b .c { color: green; float: left }",
        "div:has(> .d) { opacity: .5; transition: opacity 1s 1s }",
        "@starting-style { .a { opacity: 0; left: 1px } }",
        ".d { animation: n 1s steps(3) -1s; animation-composition: add }",
        "@property --v { syntax: '<number>'; inherits: false; initial-value: 0 }",
        ".a { transition: none; animation-play-state: paused }"};
    Buf b = {0};
    buf_puts(&b, str_c(PICK(css)));
    for (int i = 0; i < 9; i++)
        buf_puts(&b, str_c(PICK(rule)));
    sheet(&u->g, arena_str(&A, buf_str(&b)).p);
    buf_free(&b);
}

/**
 * Do one random thing: change a class, the tree, the sheet, a style or an animation, or advance.
 * @param u (Soup*)
 * @return (void)
 */
static void soup_step(Soup* u) {
    static const char* const cl[] = {"", "a", "b", "c", "d", "a b", "c d", "b c", "a c d", "a d"};
    Element *x = u->e[rnd(6)], *y = u->e[rnd(6)];
    int k = (int)rnd(4);
    switch (rnd(12)) {
    case 0:
    case 1:
    case 2:
        el_set(x, ATOM("class"), str_c(PICK(cl)));
        break;
    case 3: {
        bool in = false;
        for (Node* p = &y->n; p; p = p->parent)
            in |= p == &x->n;
        if (!in) {
            node_remove(&x->n);
            node_append(&y->n, &x->n);
        }
        break;
    }
    case 4:
        node_remove(&x->n);
        if (rnd(3))
            node_append(u->body, &x->n);
        break;
    case 5:
        soup_sheet(u);
        break;
    case 6: {
        Str v = str_c(PICK(val));
        decls_set(style_inline(u->g.se, x), str_c(PICK(prop)), v, !rnd(4));
        style_inline_changed(u->g.se, x);
        break;
    }
    case 7:
        soup_animate(u, x, k);
        break;
    case 8:
        if (u->s[k])
            soup_call(u->s[k], u->now);
        break;
    case 9: {
        StyleAnim* l[8];
        int n = style_anims(u->g.se, rnd(2) ? x : NULL, true, l, 8);
        const AnimKeyframe* o;
        for (int i = 0; i < MIN(n, 8); i++)
            style_anim_keyframes(l[i], &o);
        break;
    }
    case 10:
        style_of(u->g.se, x);
        style_of_pseudo(u->g.se, x, PSEUDO_BEFORE);
        break;
    default:
        u->now += 0.25 * rnd(4);
        style_tick(u->g.se, u->now);
        if (rnd(2))
            events(&u->g);
        break;
    }
    if (rnd(2))
        style_update(u->g.se);
}

/**
 * Check that every element in the document has the style a fresh engine computes.
 * @param u (Soup*)
 * @return (void)
 */
static void soup_compare(Soup* u) {
    StyleEngine* fresh = style_engine_new(u->g.d, u->g.fs, NULL);
    style_set_env(fresh, &(MediaEnv){.width = 800, .height = 600, .dpr = 1, .page_zoom = 1});
    style_set_sheets(fresh, &u->g.d->n, &u->g.sheet, 1);
    for (int i = 0; i < 6; i++)
        if (u->e[i]->n.in_document) {
            const ComputedStyle* p = style_of(u->g.se, u->e[i]);
            Buf got = {0}, want = {0};
            static const char* const all[] = {"left",       "color", "transform", "font-size",
                                              "display",    "--v",   "opacity",   "width",
                                              "box-shadow", "filter"};
            for (size_t k = 0; k < ARRAY_LEN(all); k++) {
                style_serialize(u->g.se, p, str_c(all[k]), NULL, &got);
                buf_putc(&got, ';');
            }
            p = style_of(fresh, u->e[i]);
            for (size_t k = 0; k < ARRAY_LEN(all); k++) {
                style_serialize(fresh, p, str_c(all[k]), NULL, &want);
                buf_putc(&want, ';');
            }
            CHECK_STR(buf_str(&got), buf_str(&want));
            buf_free(&got);
            buf_free(&want);
        }
    style_engine_free(fresh);
}

/**
 * Anything in any order: no crash, and once nothing runs any more the style is what a fresh engine
 * computes.
 * @param rounds (int)
 * @return (void)
 */
static void soup(int rounds) {
    for (int round = 0; round < rounds; round++) {
        Soup u = {.g = open_page("", "<div id=e0></div><div id=e1></div><div id=e2></div><div "
                                     "id=e3></div><div id=e4></div><div id=e5></div>")};
        for (int i = 0; i < 6; i++) {
            char n[4] = {'e', (char)('0' + i), 0};
            u.e[i]    = id(&u.g, n);
            u.body    = u.e[i]->n.parent;
        }
        for (int step = 0; step < 60; step++)
            soup_step(&u);
        StyleAnim* left[64];
        for (int n = style_anims(u.g.se, NULL, false, left, 64); n-- > 0;)
            if (n < 64 && info(left[n]).kind == ANIM_SCRIPT)
                style_anim_cancel(left[n]);
        Buf b = {0};
        buf_puts(&b, S(".a, .b { left: 3em; color: red } .a .b { transform: rotate(3deg); "
                       "font-size: 3px } .c::before { content: 'y' } .d { display: none; --v: 1 } "
                       "* { transition: none; animation: none }"));
        sheet(&u.g, arena_str(&A, buf_str(&b)).p);
        buf_free(&b);
        for (int i = 0; i < 6; i++)
            el_set(u.e[i], ATOM("style"), S(""));
        style_update(u.g.se);
        tick(&u.g, u.now + 100);
        CHECK(!tick(&u.g, u.now + 200));
        CHECK(style_anims(u.g.se, NULL, false, NULL, 0) == 0);
        soup_compare(&u);
        for (int i = 0; i < 4; i++)
            style_anim_unref(u.s[i]);
        close_page(&u.g);
        arena_free(&A);
    }
}

/**
 * Run the animation tests; FUZZ sets the number of random rounds.
 * @return (int)
 */
int main(void) {
    basic_transition();
    reversing();
    when_not();
    starting();
    inherited();
    one_after_another();
    variables();
    keyframes();
    precedence();
    composite();
    script();
    script_details();
    removal();
    soup(getenv("FUZZ") ? atoi(getenv("FUZZ")) : 150);
    arena_free(&A);
    TEST_DONE();
}
