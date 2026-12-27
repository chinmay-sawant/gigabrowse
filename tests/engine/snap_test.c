#include "input_page.h"
#include <unistd.h>

#define SLIDES(css, slide)                                                                         \
    "<style>*{margin:0;padding:0}#r{width:300px;height:120px;overflow:auto;display:flex;" css      \
    "}#r>div{flex:0 0 200px;height:100px;scroll-snap-align:start;" slide "}</style><div id=r>"     \
    "<div id=a></div><div id=b></div><div id=c></div><div id=d></div><div id=e></div></div>"

/**
 * Return the scroll offset of #r along x.
 * @return (int)
 */
static int left(void) {
    page_update_rendering(P);
    return (int)lroundf(box_of(&el("r")->n)->scroll_x);
}

/**
 * Wait until a gesture is over and what it set off has arrived.
 * @return (void)
 */
static void rest(void) {
    usleep(150000);
    page_run(P, 700);
}

/**
 * Check where script ends up, by position and by step.
 * @return (void)
 */
static void t_script(void) {
    load(SLIDES("scroll-snap-type:x mandatory", ""));
    js("r.scrollLeft = 130");
    CHECK(left() == 200);
    js("r.scrollTo(90, 0)");
    CHECK(left() == 0);
    js("r.scrollBy(20, 0)");
    CHECK(left() == 200);
    js("r.scrollBy(-20, 0)");
    CHECK(left() == 0);
    js("r.scrollLeft = 1e6");
    CHECK(left() == 700);
    js("r.scrollBy(50, 0)");
    CHECK(left() == 700);
    js("r.scrollTo({left: 390, behavior: 'smooth'})");
    rest();
    CHECK(left() == 400);
    js("c.scrollIntoView(); r.scrollLeft = NaN");
    CHECK(left() == 0);
    load(SLIDES("scroll-snap-type:x proximity", ""));
    js("r.scrollLeft = 250");
    CHECK(left() == 200);
    load(SLIDES("scroll-snap-type:x", "margin-right:400px;"));
    js("r.scrollLeft = 300");
    CHECK(left() == 300);
    load(SLIDES("scroll-snap-type:x mandatory", "scroll-snap-stop:always;"));
    js("r.scrollBy(500, 0)");
    CHECK(left() == 200);
    js("r.scrollLeft = 590");
    CHECK(left() == 600);
    js("c.style.scrollSnapAlign = d.style.scrollSnapAlign = 'none'");
    CHECK(left() == 700);
    load(SLIDES("scroll-snap-type:y mandatory", ""));
    js("r.scrollLeft = 130");
    CHECK(left() == 130);
    load(SLIDES("scroll-snap-type:x mandatory", "scroll-snap-align:none;"));
    js("r.scrollLeft = 130");
    CHECK(left() == 130);
}

/**
 * Check alignment, paddings, margins and the direction of the text.
 * @return (void)
 */
static void t_align(void) {
    load(SLIDES("scroll-snap-type:inline mandatory", "scroll-snap-align:center;"));
    js("r.scrollLeft = 130");
    CHECK(left() == 150);
    load(SLIDES("scroll-snap-type:both mandatory", "scroll-snap-align:none end;"));
    js("r.scrollLeft = 130");
    CHECK(left() == 100);
    load(SLIDES("scroll-snap-type:x mandatory;scroll-padding-left:30px", "scroll-margin:10px;"));
    js("r.scrollLeft = 130");
    CHECK(left() == 160);
    load(SLIDES("scroll-snap-type:x mandatory;direction:rtl", ""));
    js("r.scrollLeft = -130");
    CHECK(left() == -200);
}

/**
 * Check that the wheel moves freely, and that what snaps goes on or back once it is still.
 * @return (void)
 */
static void t_wheel(void) {
    load(SLIDES("scroll-snap-type:x mandatory", ""));
    over("r");
    wheel(20, 0);
    CHECK(left() == 20);
    rest();
    CHECK(left() == 0);
    wheel(25, 0);
    wheel(25, 0);
    CHECK(left() == 50);
    rest();
    CHECK(left() == 200);
    wheel(330, 0);
    rest();
    CHECK(left() == 600);
    js("r.remove()");
    load(SLIDES("scroll-snap-type:x mandatory", ""));
    over("r");
    wheel(50, 0);
    js("r.remove()");
    rest();
    CHECK(top_of_scroll(NULL) == 0);
    load("<style>*{margin:0}html{scroll-snap-type:y mandatory}section{height:100vh;"
         "scroll-snap-align:start}#in{height:200px;overflow:auto}</style>"
         "<section><div id=in style='scroll-snap-type:y mandatory'><p style='height:900px'>"
         "</div></section><section></section>");
    over("in");
    wheel(0, 50);
    js("document.getElementById('in').remove()");
    rest();
    CHECK(top_of_scroll(NULL) == 0);
}

/**
 * Check a page of sections: keys go to the next one, one that is higher than the window scrolls.
 * @return (void)
 */
static void t_page(void) {
    load("<style>*{margin:0}html{scroll-snap-type:y mandatory}section{height:100vh;"
         "scroll-snap-align:start}</style><section></section><section></section>"
         "<section style='height:300vh'></section><section></section>");
    const int h = 600;
    CHECK_STR(js("'' + innerHeight"), S("600"));
    at(400, 300);
    click_n(1);
    cmd("moveDown");
    rest();
    CHECK(top_of_scroll(NULL) == h);
    cmd("moveDown");
    rest();
    CHECK(top_of_scroll(NULL) == 2 * h);
    wheel(0, 77);
    rest();
    CHECK(top_of_scroll(NULL) == 2 * h + 77);
    cmd("moveToEndOfDocument");
    rest();
    CHECK(top_of_scroll(NULL) == 5 * h);
    cmd("moveUp");
    rest();
    CHECK(top_of_scroll(NULL) == 4 * h);
    cmd("moveToBeginningOfDocument");
    rest();
    cmd("moveDown");
    cmd("moveDown");
    rest();
    CHECK(top_of_scroll(NULL) == 2 * h);
    load("<style>*{margin:0}html{scroll-snap-type:y proximity}section{height:100vh;"
         "scroll-snap-align:start}</style><section></section><section></section>"
         "<div style='height:300vh'></div>");
    js("scrollTo(0, innerHeight)");
    at(400, 300);
    click_n(1);
    for (int i = 1; i < 4; i++) {
        cmd("moveDown");
        rest();
        CHECK(top_of_scroll(NULL) > h + (i - 1) * 20);
    }
}

/**
 * Check that a new layout keeps the slide that was there, and that the first one is snapped to.
 * @return (void)
 */
static void t_layout(void) {
    load(SLIDES("scroll-snap-type:x mandatory;padding-left:0", "margin-left:50px;"));
    CHECK(left() == 50);
    js("r.scrollLeft = 540");
    CHECK(left() == 550);
    js("for (const k of r.children) k.style.flex = '0 0 100px'");
    CHECK(left() == 350);
    js("a.remove()");
    CHECK(left() == 200);
    js("c.remove()");
    CHECK(left() == 150);
    js("r.style.scrollSnapType = 'none'; r.scrollLeft = 77");
    CHECK(left() == 77);
}

/**
 * Test where scrollers with scroll-snap-type come to rest.
 * @return (int)
 */
int main(void) {
    setup();
    t_script();
    t_align();
    t_wheel();
    t_page();
    t_layout();
    teardown();
    TEST_DONE();
}
