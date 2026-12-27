#include "input_page.h"
#include "../../src/base/pressure.c"

/**
 * Show another document in the tab.
 * @param html (const char*)
 * @return (void)
 */
static void go(const char* html) {
    page_load_html(P, str_c(html), S("http://example.test/next"));
    page_run(P, 2000);
}

/**
 * Go one entry back or forward, and let the page look under the mouse, which it does now and then.
 * @param delta (int)
 * @return (void)
 */
static void move(int delta) {
    CHECK(page_go(P, delta) && page_run(P, 2000));
    os_sleep(60);
    page_run(P, 2000);
}

/**
 * Check that the hover of a document that comes back is that of the mouse now.
 * @return (void)
 */
static void t_hover(void) {
    load("<style>#a:hover { color: #ff0000 }</style><div id=a>link</div><div id=b "
         "style='margin-top: 200px'>other</div><script>var kept = 1</script>");
    over("a");
    settle();
    CHECK(color("a") == 0xff0000);
    go("<p>next");
    at(5, 500);
    move(-1);
    JS("String(kept)", "1");
    CHECK(color("a") == 0);

    over("a");
    settle();
    CHECK(color("a") == 0xff0000);
    move(1);
    page_mouse_leave(P);
    move(-1);
    CHECK(color("a") == 0);
    JS("kept + ' ' + document.querySelectorAll(':hover').length", "1 0");
}

/**
 * Check that nothing of a frame that is left with the button held is used after it was dropped.
 * @return (void)
 */
static void t_held_in_frame(void) {
    for (int back = 0; back < 2; back++) {
        load("<iframe id=f srcdoc='<p>some words to select</p><input id=i>' width=300 "
             "height=200></iframe><script>var kept = 1</script>");
        settle();
        at(30, 30);
        press(0, 1);
        at(90, 34);
        go("<p id=p>next");
        at(120, 40);
        if (back) {
            move(-1);
            JS("String(kept)", "1");
            at(60, 34);
        } else {
            browser_drop_resting(B);
            at(150, 40);
        }
        lift(0, 1);
        type("x");
        settle();
        tab(false);
    }
}

/**
 * Check that an open list of a select closes when its document is left.
 * @return (void)
 */
static void t_popup(void) {
    load("<select id=s><option>one<option>two</select>");
    click("s");
    go("<p>next");
    move(-1);
    at(10, 40);
    click_n(1);
    settle();
    VAL("s", "one");
    click("s");
    key("ArrowDown", "ArrowDown", 40, NULL, "moveDown");
    enter();
    settle();
    VAL("s", "two");
}

/**
 * Check that nothing rests once the system says that memory is short, and that this ends.
 * @return (void)
 */
static void t_memory(void) {
    for (int is_short = 1; is_short >= 0; is_short--) {
        load("<p>first<script>var kept = 1</script>");
        js("kept = 2");
        go("<p>next");
        CHECK(watchers.n == 1);
        if (is_short)
            on_short(NULL);
        page_run(P, 2000);
        page_step(P, 1);
        move(-1);
        CHECK_STR(js("String(kept)"), is_short ? S("1") : S("2"));
    }
}

/**
 * Run all tests.
 * @return (int)
 */
int main(void) {
    setup();
    t_hover();
    t_held_in_frame();
    t_popup();
    t_memory();
    teardown();
    TEST_DONE();
}
