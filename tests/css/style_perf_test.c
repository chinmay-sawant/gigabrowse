#include "../test.h"
#include "css.h"

static u32 seed = 12345;

/**
 * Return a pseudo-random number below n.
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    seed = seed * 1103515245u + 12345u;
    return (seed >> 8) % n;
}

static const char* const tags[] = {"div", "span",    "p", "a",   "li",
                                   "ul",  "section", "b", "img", "td"};

/**
 * Write a page of 5,000 random elements, nested up to 16 deep.
 * @param h (Buf*)
 * @return (void)
 */
static void random_page(Buf* h) {
    buf_puts(h, S("<!doctype html><body><div id=app class='c1 theme'>"));
    int depth = 0;
    const char* open[16];
    for (int i = 0; i < 5000; i++) {
        const char* t = tags[rnd(8)];
        if (!strcmp(t, "p") || !strcmp(t, "a") || !strcmp(t, "b") || !strcmp(t, "li"))
            t = "div";
        buf_printf(h, "<%s", t);
        if (!(i % 7))
            buf_printf(h, " id=i%d", i);
        buf_printf(h, " class='c%u c%u k%u'", rnd(1200), rnd(1200), rnd(60));
        if (!(i % 9))
            buf_printf(h, " data-x=%u", rnd(5));
        buf_putc(h, '>');
        if (rnd(100) < 45 && depth < 16)
            open[depth++] = t;
        else {
            buf_printf(h, "x</%s>", t);
            while (depth && rnd(100) < 45)
                buf_printf(h, "</%s>", open[--depth]);
        }
    }
}

/**
 * Write 3,000 random rules and the variables they use.
 * @param c (Buf*)
 * @return (void)
 */
static void random_rules(Buf* c) {
    for (int i = 0; i < 3000; i++) {
        switch (rnd(10)) {
        case 0:
            buf_printf(c, "#i%u .c%u", rnd(5000), rnd(1200));
            break;
        case 1:
            buf_printf(c, ".k%u > .c%u", rnd(60), rnd(1200));
            break;
        case 2:
            buf_printf(c, ".c%u:hover", rnd(1200));
            break;
        case 3:
            buf_printf(c, ".c%u %s", rnd(1200), tags[rnd(10)]);
            break;
        case 4:
            buf_printf(c, ".c%u.k%u, .c%u::before", rnd(1200), rnd(60), rnd(1200));
            break;
        case 5:
            buf_printf(c, ".k%u .c%u .k%u", rnd(60), rnd(1200), rnd(60));
            break;
        case 6:
            buf_printf(c, "%s.c%u:first-child", tags[rnd(10)], rnd(1200));
            break;
        case 7:
            buf_printf(c, "[data-x='%u'] .c%u", rnd(5), rnd(1200));
            break;
        default:
            buf_printf(c, ".c%u", rnd(1200));
        }
        buf_printf(
            c,
            " { color: rgb(%u, 2, 3); padding: %upx %uem; margin-top: calc(%upx + 1em); display: "
            "%s; font-size: %upx; background: var(--bg%u, #fff); border: 1px solid red }\n",
            rnd(255), rnd(9), rnd(4), rnd(7), rnd(2) ? "block" : "flex", 10 + rnd(9), rnd(5));
        if (!(i % 20))
            buf_printf(c, "@media (min-width: %upx) { .c%u { width: %u%% } }\n", rnd(2000),
                       rnd(1200), rnd(100));
    }
    buf_puts(c, S(":root { --bg0: red; --bg1: blue; --bg2: green } .theme * { box-sizing: "
                  "border-box } .dark { --bg0: #111; color: #eee }"));
}

/**
 * Time a full restyle, a class change on the root, and hover and inline changes on one element.
 * @param d (Document*)
 * @param se (StyleEngine*)
 * @return (void)
 */
static void time_updates(Document* d, StyleEngine* se) {
    style_invalidate_all(se);
    f64 t0 = cpu_ms();
    style_update(se);
    printf("full restyle %.1f ms\n", cpu_ms() - t0);
    if (getenv("LOOP"))
        for (int i = 0; i < 60; i++) {
            style_invalidate_all(se);
            style_update(se);
        }
    t0 = cpu_ms();
    el_set(doc_element(d), A_class, S("dark"));
    style_update(se);
    printf("class on the root of it (inherited change) %.1f ms\n", cpu_ms() - t0);
    Element* leaf = doc_by_id(d, ATOM("i2506"));
    t0            = cpu_ms();
    for (int i = 0; i < 100; i++) {
        el_set_state(leaf, EL_HOVER, !(i & 1));
        style_update(se);
    }
    f64 per = (cpu_ms() - t0) / 100;
    printf("hover on one element %.3f ms\n", per);
    CHECK(per < 10);
    t0 = cpu_ms();
    for (int i = 0; i < 100; i++) {
        decls_set(style_inline(se, leaf), S("width"), i & 1 ? S("5px") : S("6px"), false);
        style_inline_changed(se, leaf);
        style_update(se);
    }
    printf("inline width on one element %.3f ms\n", (cpu_ms() - t0) / 100);
}

/**
 * Give the first 1,000 elements that have a class another one.
 * @param d (Document*)
 * @param cls (Str)
 * @return (int) elements changed
 */
static int set_classes(Document* d, Str cls) {
    int k = 0;
    for (Node* x = &d->n; x && k < 1000; x = node_next(x, &d->n))
        if (is_el(x) && el_has((Element*)x, A_class)) {
            k++;
            el_set((Element*)x, A_class, cls);
        }
    return k;
}

/**
 * Run 30 frames from a start time and return the mean time of one, in ms.
 * @param se (StyleEngine*)
 * @param start (f64) seconds
 * @return (f64)
 */
static f64 frame_time(StyleEngine* se, f64 start) {
    f64 frame = 0;
    for (int i = 0; i < 30; i++) {
        f64 t0 = cpu_ms();
        style_tick(se, start + i / 60.0);
        style_update(se);
        frame += (cpu_ms() - t0) / 30;
    }
    return frame;
}

/**
 * Time 1,000 elements with running animations, then with transitions.
 * @param d (Document*)
 * @param se (StyleEngine*)
 * @return (void)
 */
static void time_animations(Document* d, StyleEngine* se) {
    int k = set_classes(d, S("mv"));
    style_tick(se, 0);
    style_update(se);
    f64 frame = frame_time(se, 0);
    printf("%d running CSS animations %.2f ms a frame\n", k, frame);
    CHECK(frame < 100);
    set_classes(d, S("tr"));
    style_update(se);
    f64 t0 = cpu_ms();
    k      = set_classes(d, S("tr on"));
    style_update(se);
    printf("starting %d transitions %.2f ms", 2 * k, cpu_ms() - t0);
    frame = frame_time(se, 1);
    printf(", then %.2f ms a frame\n", frame);
    CHECK(frame < 100);
}

/**
 * Time styling of 5,000 elements against 3,000 rules, and incremental updates.
 * @return (int)
 */
int main(void) {
    Buf h = {0}, c = {0};
    random_page(&h);
    random_rules(&c);
    Document* d = doc_new(true);
    html_parse(d, buf_str(&h), true);
    int n       = 0;
    size_t deep = 0;
    for (Node* x = &d->n; x; x = node_next(x, &d->n))
        if (is_el(x)) {
            n++;
            for (Node* y = x; y; y = y->parent)
                deep++;
        }
    f64 t0          = cpu_ms();
    Sheet* s        = sheet_parse(buf_str(&c), S("http://t/"), ORIGIN_AUTHOR);
    f64 t1          = cpu_ms();
    StyleEngine* se = style_engine_new(d, NULL, NULL);
    style_set_sheets(se, &d->n, &s, 1);
    style_update(se);
    f64 t2 = cpu_ms();
    printf("%d elements at mean depth %zu: parse %zu KB of css %.1f ms, first style %.1f ms\n", n,
           deep / (size_t)n, c.n / 1024, t1 - t0, t2 - t1);
    CHECK(t2 - t1 < 1000);
    time_updates(d, se);
    Sheet* both[2] = {
        s, sheet_parse(S("@keyframes spin { from { transform: rotate(0deg); opacity: 0 } to { "
                         "transform: rotate(360deg) translate(10px); opacity: 1 } } .mv { "
                         "animation: spin 2s infinite linear } .tr { transition: color 1s, width "
                         "1s } .tr.on { color: red; width: 300px }"),
                       S("http://t/"), ORIGIN_AUTHOR)};
    style_set_sheets(se, &d->n, both, 2);
    time_animations(d, se);
    style_engine_free(se);
    sheet_unref(both[1]);
    sheet_unref(s);
    doc_free(d);
    buf_free(&h);
    buf_free(&c);
    TEST_DONE();
}
