#include "input_page.h"

/**
 * Check that the element that asked first gets the focus, wherever it is, and no other one later.
 * @return (void)
 */
static void t_first(void) {
    load("<input id=a autofocus><script>const i = document.createElement('input');"
         "i.id = 'b'; i.autofocus = true; document.body.prepend(i)</script>");
    CHECK_STR(focused(), S("a"));
    load("<input id=a autofocus><input id=b autofocus><script>const i = $('a'); i.remove();"
         "document.body.prepend(i)</script>");
    CHECK_STR(focused(), S("b"));
    load("<button id=a autofocus disabled></button><div id=b tabindex=0 autofocus>x</div>");
    CHECK_STR(focused(), S("b"));
    load("<dialog><input id=c autofocus></dialog><p id=p></p>");
    CHECK_STR(focused(), S("-"));
    js("$('p').innerHTML = '<input id=a autofocus>'");
    settle();
    CHECK_STR(focused(), S("a"));
    load("<dialog id=d><button id=k autofocus>k</button></dialog><input id=a autofocus><script>"
         "$('d').show(); $('k').blur()</script>");
    CHECK_STR(focused(), S("-"));
    load("<p id=p><input id=a autofocus></p>");
    js("$('a').blur(); $('p').innerHTML = '<input id=b autofocus>'");
    settle();
    CHECK_STR(focused(), S("-"));
}

/**
 * Press Tab and return the id of what has the focus then.
 * @param forward (bool)
 * @return (Str)
 */
static Str stop(bool forward) {
    tab(!forward);
    settle();
    return focused();
}

/**
 * Check that a group of radio buttons is one stop: its checked button, or else its first.
 * @return (void)
 */
static void t_radios(void) {
    load("<input id=s><input type=radio name=r id=a><button id=k>x</button><input type=radio "
         "name=r id=b><input type=radio name=r id=c><input id=e>");
    js("$('s').focus()");
    CHECK_STR(stop(true), S("a"));
    CHECK_STR(stop(true), S("k"));
    CHECK_STR(stop(true), S("e"));
    CHECK_STR(stop(false), S("k"));
    CHECK_STR(stop(false), S("a"));
    js("$('b').checked = true");
    CHECK_STR(stop(true), S("k"));
    CHECK_STR(stop(true), S("b"));
    CHECK_STR(stop(true), S("e"));
    js("$('b').disabled = true");
    CHECK_STR(stop(false), S("k"));
    CHECK_STR(stop(false), S("a"));
    load("<input id=s><input type=radio name=r id=a><input type=radio name=r id=b><input id=e>");
    js("$('b').focus()");
    CHECK_STR(stop(false), S("s"));
    js("$('a').checked = true; $('b').focus()");
    CHECK_STR(stop(true), S("e"));
    load("<input type=radio id=a><input type=radio id=b>");
    js("$('a').focus()");
    CHECK_STR(stop(true), S("b"));
}

/**
 * Check that Tab goes on from a button that is disabled or removed while it has the focus.
 * @return (void)
 */
static void t_lost(void) {
    static const char page[] = "<button id=a>a</button><p><button id=b>b</button></p>"
                               "<button id=c>c</button>";
    load(page);
    js("$('b').focus(); $('b').disabled = true");
    settle();
    CHECK_STR(focused(), S("-"));
    CHECK_STR(stop(true), S("c"));
    load(page);
    js("$('b').focus(); $('b').remove()");
    settle();
    CHECK_STR(stop(true), S("c"));
}

/**
 * Check that a link to a part of the page takes the focus there, and what the events of the
 * address say when it changes twice at once.
 * @return (void)
 */
static void t_target(void) {
    load_at("<button id=a>a</button><input id=b><script>onload = () => $('b').focus()</script>",
            S("http://example.test/#a"));
    CHECK_STR(focused(), S("b"));
    load("<a id=l href='#m'>skip</a><a id=k href='#n'>there</a><button id=x>x</button>"
         "<main id=m tabindex=-1>main</main><button id=y>y</button><p id=n>part</p>"
         "<button id=z>z</button>");
    click("l");
    settle();
    CHECK_STR(focused(), S("m"));
    CHECK_STR(stop(true), S("y"));
    click("k");
    settle();
    CHECK_STR(focused(), S("-"));
    CHECK_STR(stop(true), S("z"));
    js("addEventListener('hashchange', e => log(e.oldURL.split('#')[1], e.newURL.split('#')[1]));"
       "location.hash = 'p'; location.hash = 'q'; history.pushState(null, '', '')");
    settle();
    LOGGED("n p p q");
    JS("location.hash", "#q");
}

/**
 * Test the focus of a page.
 * @return (int)
 */
int main(void) {
    setup();
    t_first();
    t_radios();
    t_lost();
    t_target();
    teardown();
    TEST_DONE();
}
