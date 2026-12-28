#include "page.h"

#define Q "<!DOCTYPE html><style>body{margin:0;font:10px/10px Ahem;orphans:1;widows:1}</style>"
#define H(px) "<div style='height:" #px "px'></div>"
#define TALL "<div style='break-inside:avoid;height:60px'"

typedef struct Paper {
    Atom tall;
    int blanks;
} Paper;

/**
 * Return the height of a page.
 * @param ud (void*)
 * @param i (int)
 * @param name (Atom)
 * @param blank (bool)
 * @param w (f32*)
 * @return (f32)
 */
static f32 height(void* ud, int i, Atom name, bool blank, f32* w) {
    const Paper* p = ud;
    UNUSED(i);
    UNUSED(blank);
    *w = 200;
    return name && name == p->tall ? 150 : 100;
}

/**
 * Lay a document out on pages.
 * @param html (Str)
 * @return (Page*)
 */
static Page* paged(Str html) {
    static Paper paper;
    paper   = (Paper){.tall = ATOM("tall")};
    Page* p = page_open(html, ".", false, 200, 100, false);
    layout_set_pages(p->l, &(LayoutPages){.ud = &paper, .size = height});
    layout_update(p->l);
    return p;
}

/**
 * Return where the element with an id begins in the strip, -1 without a box.
 * @param p (Page*)
 * @param id (const char*)
 * @return (f32)
 */
static f32 top(Page* p, const char* id) {
    Element* e = page_id(p, id);
    Box* b     = e ? box_of(&e->n) : NULL;
    return b ? box_page_rect(b, false).y : -1;
}

/**
 * Compare where an element is, and say so when it differs.
 * @param p (Page*)
 * @param id (const char*)
 * @param y (f32)
 * @return (bool)
 */
static bool at(Page* p, const char* id, f32 y) {
    const f32 is = top(p, id);
    if (fabsf(is - y) > .02f)
        fprintf(stderr, "#%s at %g, not %g\n", id, is, y);
    return fabsf(is - y) <= .02f;
}

/**
 * Tell whether a line of text lies across the end of a page.
 * @param p (Page*)
 * @return (bool)
 */
static bool cut_line(Page* p) {
    bool cut = false;
    for (Box* b = layout_root(p->l); b;) {
        const Rect r = box_page_rect(b, false);
        for (int i = 0; i < b->nlines; i++) {
            const f32 y = r.y + b->lines[i].y, end = y + b->lines[i].h;
            cut |= b->lines[i].h <= 100 && floorf(y / 100 + .001f) != floorf(end / 100 - .001f);
        }
        if (b->first)
            b = b->first;
        else {
            while (b && !b->next)
                b = b->parent;
            b = b ? b->next : NULL;
        }
    }
    return cut;
}

/**
 * Lines, pictures and boxes that stay together.
 * @return (void)
 */
static void test_flow(void) {
    Page* p = paged(S("<body style='margin:8px'><p style='margin:16px 0'>quirks"));
    CHECK(layout_page_count(p->l) == 1);
    page_free(p);
    p = paged(S(Q H(95) "<p id=a style='margin:0'>one<br>two</p>"));
    CHECK(at(p, "a", 100) && !cut_line(p) && layout_page_count(p->l) == 2);
    page_free(p);
    p = paged(S(Q H(85) "<p style='margin:0;orphans:2' id=a>one<br>two<br>three</p>"));
    CHECK(at(p, "a", 100));
    page_free(p);
    p = paged(S(Q H(70) "<div id=a style='break-inside:avoid;height:50px'></div>"
                        "<canvas id=b width=20 height=60></canvas>"));
    CHECK(at(p, "a", 100) && at(p, "b", 200) && layout_page_count(p->l) == 3);
    page_free(p);
    p = paged(S(Q H(70) "<h1 id=a style='font:10px/10px Ahem;margin:0;break-after:avoid'>x</h1>"
                        "<p style='margin:15px 0'>y"));
    CHECK(at(p, "a", 100));
    page_free(p);
    p = paged(
        S(Q "<canvas id=a width=100 height=400 style='display:block'></canvas><i id=b>x</i>"));
    Element* e = page_id(p, "a");
    CHECK(box_of(&e->n)->h == 100 && box_of(&e->n)->w == 25 && layout_page_count(p->l) == 2);
    page_free(p);
    p = paged(S(Q H(100)));
    CHECK(layout_page_count(p->l) == 1);
    page_free(p);
}

/**
 * Forced breaks, left and right pages, named pages of another size.
 * @return (void)
 */
static void test_breaks(void) {
    Page* p = paged(S(Q H(10) "<div id=a style='break-before:page'>a</div>"
                              "<div style='page-break-after:always'></div><div id=b>b</div>"
                              "<div id=c style='break-before:right'>c</div>"));
    CHECK(at(p, "a", 100) && at(p, "b", 200) && at(p, "c", 400));
    CHECK(layout_page_count(p->l) == 5 && layout_page(p->l, 3).blank &&
          !layout_page(p->l, 2).blank);
    page_free(p);
    p = paged(S(Q "<div>x</div><div style='padding-top:5px'><div id=a style='break-before:page;"
                  "margin-top:7px'>a</div></div>"));
    CHECK(at(p, "a", 112));
    page_free(p);
    p = paged(S(Q "<div style='page:tall' id=a>a</div><div id=b>b</div>"
                  "<section style='page:tall'><div id=c>c</div></section><div id=d>d</div>"));
    CHECK(at(p, "a", 0) && at(p, "b", 150) && at(p, "c", 250) && at(p, "d", 400));
    CHECK(layout_page(p->l, 0).name == ATOM("tall") && layout_page(p->l, 0).h == 150);
    CHECK(layout_page(p->l, 1).name == 0 && layout_page_count(p->l) == 4);
    page_free(p);
    p = paged(S(Q "<div id=a style='break-before:page'>a</div><div style='break-after:page'>b"));
    CHECK(at(p, "a", 0) && layout_page_count(p->l) == 1);
    page_free(p);
}

/**
 * Tables in tables, as old sites and newsletters are made: each level costs the same, not twice
 * what the one below it does.
 * @return (void)
 */
static void tables_in_tables(void) {
    Buf b = {0};
    buf_puts(&b, S(Q));
    for (int i = 0; i < 20; i++)
        buf_puts(&b, S("<table style='border-spacing:0'><tr><td style='padding:0'>"));
    for (int i = 0; i < 25; i++)
        buf_puts(&b, S("x<br>"));
    for (int i = 0; i < 20; i++)
        buf_puts(&b, i ? S("</table>") : S("<td id=s style='padding:0'>s</table>"));
    buf_puts(&b, S("<div id=z>z"));
    const f64 from = cpu_ms();
    Page* p        = paged(buf_str(&b));
    CHECK(cpu_ms() - from < 5000);
    CHECK(!cut_line(p) && at(p, "z", 250) && at(p, "s", 0) && layout_page_count(p->l) == 3);
    CHECK(box_page_rect(box_of(&page_id(p, "s")->n), false).h == 250);
    page_free(p);
    buf_free(&b);
}

/**
 * Tables: whole rows, the head again on every page, a row that is taller than a page.
 * @return (void)
 */
static void test_tables(void) {
    Buf b = {0};
    buf_puts(&b, S(Q "<table style='border-spacing:0'><thead><tr><th style='padding:0' id=h>h"
                     "<tbody>"));
    for (int i = 0; i < 12; i++)
        buf_printf(&b, "<tr id=r%d><td style='padding:0;height:20px'>x", i);
    Page* p = paged(buf_str(&b));
    CHECK(at(p, "r3", 70) && at(p, "r4", 110) && at(p, "r7", 170) && at(p, "r8", 210));
    PageCopy c[4];
    CHECK(layout_page_count(p->l) == 3 && layout_page_copies(p->l, 0, c, 4) == 0);
    CHECK(layout_page_copies(p->l, 1, c, 4) == 1 && c[0].down == 100 && c[0].from.h == 10);
    CHECK(layout_page_copies(p->l, 2, c, 4) == 1 && c[0].down == 200);
    page_free(p);
    buf_puts(&b, S("<tfoot><tr><td style='padding:0' id=f>f"));
    p = paged(buf_str(&b));
    CHECK(at(p, "r3", 70) && at(p, "r4", 110) && at(p, "r11", 270) && at(p, "f", 290));
    CHECK(layout_page_count(p->l) == 3 && layout_page_copies(p->l, 0, c, 4) == 1);
    CHECK(c[0].from.y == 290 && c[0].down == -200);
    CHECK(layout_page_copies(p->l, 1, c, 4) == 2 && c[1].down == -100);
    CHECK(layout_page_copies(p->l, 2, c, 4) == 1 && c[0].down == 200);
    page_free(p);
    b.n = 0;
    buf_puts(&b, S(Q H(15) "<table style='border-spacing:0'><tr><td style='padding:0'>"));
    for (int i = 0; i < 25; i++)
        buf_puts(&b, S("x<br>"));
    buf_puts(&b, S("<td style='padding:0'>y<tr id=z><td>z"));
    p = paged(buf_str(&b));
    CHECK(!cut_line(p) && at(p, "z", 270));
    page_free(p);
    buf_free(&b);
    tables_in_tables();
}

/**
 * Text in flex and grid containers, floats and boxes that hide what overflows.
 * @return (void)
 */
static void test_containers(void) {
    static const char* const open[] = {
        "<div style='display:flex'><div>",
        "<div style='display:flex;flex-direction:column'><div>x</div><div>",
        "<div style='display:grid;grid-template-columns:50px 100px'><div>x</div><div>",
        "<div style='display:flex'><div style='display:grid;grid-template:auto/50px'>",
        "<div style='overflow:hidden'><div>",
        "<div><div style='float:left'>",
        "<div style='display:flow-root'><div style='overflow-x:auto'>",
    };
    for (size_t k = 0; k < ARRAY_LEN(open); k++) {
        Buf b = {0};
        buf_puts(&b, S(Q H(15)));
        buf_puts(&b, str_c(open[k]));
        for (int i = 0; i < 25; i++)
            buf_puts(&b, S("x<br>"));
        buf_puts(&b, S("</div></div><div id=z style='clear:both'>z"));
        Page* p = paged(buf_str(&b));
        if (cut_line(p) || top(p, "z") < 270)
            fprintf(stderr, "case %zu: z at %g\n", k, top(p, "z"));
        CHECK(!cut_line(p) && top(p, "z") >= 270 && top(p, "z") <= 285);
        layout_set_pages(p->l, NULL);
        layout_update(p->l);
        CHECK(layout_page_count(p->l) == 0 && top(p, "z") <= 275);
        page_free(p);
        buf_free(&b);
    }
    Page* p = paged(S(Q "<div style='display:grid;grid-template-columns:50px 50px;gap:10px'>"
                        "<canvas width=50 height=60 id=a></canvas><canvas width=50 height=60>"
                        "</canvas><canvas width=50 height=60 id=b></canvas>"
                        "<canvas width=50 height=60 id=c></canvas></div><i id=d>x</i>"));
    CHECK(at(p, "a", 0) && at(p, "b", 100) && at(p, "c", 100) && at(p, "d", 160));
    page_free(p);
}

/**
 * Columns go on in another row of them on the next page, the last one balanced.
 * @return (void)
 */
static void test_columns(void) {
    static const struct {
        const char *before, *first, *item;
        int n, id;
        f32 a, z;
    } cases[] = {
        {H(50), "<div", "<div", 36, 10, 100, 230},
        {H(50), "<div", "<div", 36, 30, 200, 230},
        {H(50), "<div", "<div", 36, 33, 200, 230},
        {H(50), "<div", "<div", 8, 4, 50, 90},
        {H(90), "<div", "<div", 24, 0, 100, 220},
        {H(60), TALL, TALL, 3, 0, 100, 260},
        {H(50), "<div style='column-span:all'></div><div", "<div", 36, 30, 200, 230},
        {H(50), "<div style='display:flow-root'><div", "<div", 36, 30, 200, 230},
        {H(50), "<div style='display:flow-root'><div", "<div", 36, 33, 200, 230},
        {H(50), "<table cellspacing=0 cellpadding=0><tr><td", "<tr><td", 36, 33, 200, 230},
    };

    for (size_t k = 0; k < ARRAY_LEN(cases); k++) {
        Buf b = {0};
        buf_puts(&b, S(Q));
        buf_puts(&b, str_c(cases[k].before));
        buf_puts(&b, S("<div style='columns:2;column-gap:0'>"));
        for (int i = 0; i < cases[k].n; i++)
            buf_printf(&b, "%s id=%s>x</div>", i ? cases[k].item : cases[k].first,
                       i == cases[k].id ? "a" : "o");
        buf_puts(&b, S("</table></div></div><div id=z>z"));
        Page* p = paged(buf_str(&b));
        if (!at(p, "a", cases[k].a) || !at(p, "z", cases[k].z))
            fprintf(stderr, "case %zu\n", k);
        CHECK(at(p, "a", cases[k].a) && at(p, "z", cases[k].z));
        page_free(p);
        buf_free(&b);
    }
}

/**
 * Forced breaks in and around flex and grid containers, floats, cells, rows and inline boxes,
 * headings kept with what follows, and widows beside a float.
 * @return (void)
 */
static void test_forced_inside(void) {
    static const struct {
        const char* html;
        f32 a;
        int n;
    } cases[] = {
        {H(10) "<div style='display:flex;flex-direction:column'><div id=a "
               "style='break-before:page'>a</div></div>",
         100, 2},
        {"<div style='display:flex;flex-direction:column'><div style='break-after:page'>x</div>"
         "<div id=a>a</div></div>",
         100, 2},
        {"<div style='display:grid;grid-template-columns:50px 50px'><div "
         "style='break-after:page'>x</div><div>y</div><div id=a>a</div></div>",
         100, 2},
        {"<div style='display:flex'><div><div>x</div><div id=a "
         "style='break-before:page'>a</div></div></div>",
         100, 2},
        {"<div style='display:grid'><div><div>x</div><div id=a "
         "style='break-before:page'>a</div></div></div>",
         100, 2},
        {"<div style='float:left'><div>x</div><div id=a style='break-before:page'>a</div></div>",
         100, 2},
        {H(10) "<div id=a style='float:left;page-break-before:always'>a</div>", 100, 2},
        {"<div style='float:left;break-after:page'>x</div><div id=a style='clear:both'>a</div>",
         100, 2},
        {"<table cellspacing=0 cellpadding=0><tr><td><div>x</div><div id=a "
         "style='break-before:page'>a</div></td></tr></table>",
         100, 2},
        {"<table cellspacing=0 cellpadding=0><tr><td>x<tr id=a style='break-before:page'><td>a"
         "</table>",
         100, 2},
        {"<table cellspacing=0 cellpadding=0><tr style='page-break-after:always'><td>x"
         "<tr id=a><td>a</table>",
         100, 2},
        {"<table cellspacing=0 cellpadding=0><tbody><tr><td>x</tbody><tbody id=a "
         "style='break-before:page'><tr><td>y</tbody></table>",
         100, 2},
        {H(10) "<table id=a cellspacing=0 cellpadding=0><tr style='break-before:page'><td>x"
               "</table>",
         100, 2},
        {"<div>x</div><span><div id=a style='break-before:page'>a</div></span>", 100, 2},
        {"<div>x<div id=a style='break-before:page'>a</div></div>", 100, 2},
        {"<div>x</div><div id=a style='page-break-before:left'>a</div>", 100, 2},
        {H(70) "<h1 id=a style='font:10px/10px Ahem;margin:0;break-after:avoid'>x</h1><h2 "
               "style='font:10px/10px Ahem;margin:0;break-after:avoid'>y</h2><div "
               "style='height:20px;break-inside:avoid'>z</div>",
         100, 2},
        {"<div style='float:right;width:10px;height:10px'></div>" H(
             80) "<p id=a style='margin:0;widows:2;orphans:2'>1<br>2<br>3</p>",
         100, 2},
    };

    for (size_t k = 0; k < ARRAY_LEN(cases); k++) {
        Buf b = {0};
        buf_puts(&b, S(Q));
        buf_puts(&b, str_c(cases[k].html));
        Page* p = paged(buf_str(&b));
        if (!at(p, "a", cases[k].a) || layout_page_count(p->l) != cases[k].n)
            fprintf(stderr, "case %zu\n", k);
        CHECK(at(p, "a", cases[k].a) && layout_page_count(p->l) == cases[k].n);
        page_free(p);
        buf_free(&b);
    }
}

typedef struct Spread {
    const Layout* l;
    int over, pages;
    f32 first;
} Spread;

/**
 * node_client_rects callback: note whether a piece of text lies on two pages.
 * @param ud (void*) Spread
 * @param r (Rect)
 * @return (void)
 */
static void on_two(void* ud, Rect r) {
    Spread* s   = ud;
    const f32 a = layout_block_start(s->l, r), z = layout_block_end(s->l, r);
    const int one = (int)floorf((a + .01f) / 200), two = (int)floorf((z - .01f) / 200);
    s->over += one != two;
    s->pages = MAX(s->pages, two + 1);
    s->first = MIN(s->first, a);
}

/**
 * Vertical text: pages follow each other sideways, and no line is cut.
 * @return (void)
 */
static void test_vertical(void) {
    static const char* const modes[] = {"vertical-rl", "vertical-lr"};
    for (size_t m = 0; m < ARRAY_LEN(modes); m++) {
        Buf b = {0};
        buf_puts(&b, S(Q "<style>html{writing-mode:"));
        buf_puts(&b, str_c(modes[m]));
        buf_puts(&b,
                 S("}p{margin:0;font:10px/20px Ahem}</style><div style='width:15px'></div><p>"));
        for (int i = 0; i < 25; i++)
            buf_printf(&b, "<span id=l%d>x</span><br>", i);
        buf_puts(&b, S("</p><div id=z style='break-before:page;width:10px'>z</div>"));
        Page* p  = paged(buf_str(&b));
        Spread s = {.l = p->l, .first = INFINITY};
        for (int i = 0; i < 25; i++) {
            char id[8];
            snprintf(id, sizeof id, "l%d", i);
            node_client_rects(p->l, &page_id(p, id)->n, on_two, &s);
        }
        CHECK(!s.over && s.pages == 3 && s.first < 200);
        CHECK(layout_page_count(p->l) == 4);
        const Rect one = layout_page_rect(p->l, 0), two = layout_page_rect(p->l, 1);
        CHECK(one.w == 200 && one.h == 100 && two.x == one.x + (m ? 200 : -200) && two.y == 0);
        const Rect z = box_page_rect(box_of(&page_id(p, "z")->n), false);
        CHECK(fabsf(layout_block_start(p->l, z) - 600) < .02f);
        page_free(p);
        buf_free(&b);
    }
    Page* p      = paged(S(Q "<style>html{writing-mode:vertical-rl}</style>"
                             "<canvas id=a width=400 height=50 style='display:block'></canvas>"));
    const Box* a = box_of(&page_id(p, "a")->n);
    CHECK(a->w == 200 && a->h == 25 && layout_page_count(p->l) == 1);
    page_free(p);
}

/**
 * Test layout on pages.
 * @return (int)
 */
int main(void) {
    test_flow();
    test_breaks();
    test_tables();
    test_containers();
    test_columns();
    test_forced_inside();
    test_vertical();
    TEST_DONE();
}
