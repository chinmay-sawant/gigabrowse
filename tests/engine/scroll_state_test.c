#include "input_page.h"

/**
 * Let the page draw a few frames.
 * @return (void)
 */
static void frames(void) {
    for (int i = 0; i < 4; i++) {
        page_run(P, 20);
        page_update_rendering(P);
    }
}

#define STATE "getComputedStyle($('t')).getPropertyValue('--s').trim()"

/**
 * Check a header that changes when it sticks to the top.
 * @return (void)
 */
static void t_stuck(void) {
    load("<style>#s{height:200px;overflow:auto}#h{position:sticky;top:0;container-type:"
         "scroll-state}#t{height:20px;--s:free;@container scroll-state(stuck:top){--s:stuck}}"
         "#s>p{height:900px;margin:0}</style><div id=s><p style='height:50px'></p>"
         "<div id=h><div id=t></div></div><p></p></div>");
    frames();
    JS(STATE, "free");
    js("$('s').scrollTop = 100");
    frames();
    JS(STATE, "stuck");
    js("$('s').scrollTop = 0");
    frames();
    JS(STATE, "free");
    JS("getComputedStyle($('h')).containerType", "scroll-state");
    JS("CSS.supports('container-type', 'scroll-state inline-size')", "true");
    JS("CSS.supports('container-type', 'normal scroll-state')", "false");
}

/**
 * Check which ways a list can be scrolled, and which way it went last.
 * @return (void)
 */
static void t_scrolling(void) {
    load("<style>#s{height:200px;overflow:auto;container-type:scroll-state}#t{height:900px;"
         "@container scroll-state(scrollable:top){--up:1}"
         "@container scroll-state(scrollable:block-end){--down:1}"
         "@container scroll-state(scrolled:y){--s:moved}"
         "@container scroll-state(scrolled:bottom){--s:down}}</style>"
         "<div id=s><div id=t></div></div><script>const ways = () => ['--up', '--down']."
         "filter(n => getComputedStyle($('t')).getPropertyValue(n)).join()</script>");
    frames();
    JS("ways()", "--down");
    JS(STATE, "");
    js("$('s').scrollTop = 100");
    frames();
    JS("ways()", "--up,--down");
    JS(STATE, "");
    js("$('s').scrollBy(0, 5000)");
    frames();
    JS("ways()", "--up");
    JS(STATE, "down");
    over("s");
    wheel(0, -30);
    frames();
    JS(STATE, "moved");
}

/**
 * Check the item a strip has snapped to, and how conditions are printed.
 * @return (void)
 */
static void t_snapped(void) {
    load("<style>#s{width:100px;height:100px;overflow:auto;display:flex;scroll-snap-type:x "
         "mandatory}#s>div{flex:none;width:100px;scroll-snap-align:start;container-type:"
         "scroll-state}@container scroll-state(snapped:inline){#t{--s:here}}</style>"
         "<div id=s><div></div><div><b id=t></b></div></div>");
    frames();
    JS(STATE, "");
    js("$('s').scrollLeft = 90");
    frames();
    JS(STATE, "here");
    JS("[...document.styleSheets].pop().cssRules[2].conditionText",
       "scroll-state(snapped: inline)");
}

/**
 * Test scroll-state container queries.
 * @return (int)
 */
int main(void) {
    setup();
    t_stuck();
    t_scrolling();
    t_snapped();
    teardown();
    TEST_DONE();
}
