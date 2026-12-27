#include "input_page.h"

/**
 * Check that a frame does not load again, while appendChild() makes it.
 * @return (void)
 */
static void t_frame(void) {
    load("<div id=a><iframe id=f srcdoc='<p>x'></iframe></div><div id=b></div>");
    settle();
    js("window.d = $('f').contentDocument; d.body.title = 'mine'; $('b').moveBefore($('f'), null)");
    settle();
    JS("$('f').contentDocument === d && d.body.title", "mine");
    JS("$('b').firstChild === $('f') && frames.length", "1");
    js("$('a').appendChild($('f'))");
    settle();
    JS("$('f').contentDocument === d", "false");
}

/**
 * Check that a transition starts at the style before the move, and that nothing is left of it where
 * nothing is shown.
 * @return (void)
 */
static void t_style(void) {
    load("<style>#i{width:10px;transition:width 100s linear}#b #i{width:510px}"
         "#c{display:none}</style><div id=a><p id=i></p></div><div id=b></div><div id=c></div>");
    page_update_rendering(P);
    js("$('b').moveBefore($('i'), null)");
    JS("getComputedStyle($('i')).width", "10px");
    JS("$('i').getAnimations().length", "1");
    js("$('i').getAnimations()[0].currentTime = 50000");
    JS("$('i').offsetWidth", "260");
    js("$('c').moveBefore($('i'), null)");
    JS("$('i').offsetWidth + ' ' + $('i').getAnimations().length", "0 0");
    js("$('a').moveBefore($('i'), null)");
    JS("$('i').offsetWidth", "10");
    js("$('a').remove()");
}

/**
 * Check that the focus stays, and who has it within.
 * @return (void)
 */
static void t_focus(void) {
    load("<div id=a><p id=p><input id=i></p></div><div id=b></div><script>on(document, 'focusin "
         "focusout')</script>");
    js("$('i').focus(); L.length = 0; $('b').moveBefore($('p'), null)");
    settle();
    CHECK_STR(focused(), S("i"));
    LOGGED("");
    JS("[...document.querySelectorAll('div:focus-within')].map(e => e.id).join()", "b");
}

/**
 * Test moveBefore().
 * @return (int)
 */
int main(void) {
    setup();
    t_frame();
    t_style();
    t_focus();
    teardown();
    TEST_DONE();
}
