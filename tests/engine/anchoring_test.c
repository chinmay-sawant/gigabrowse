#include "input_page.h"

#define PAGE                                                                                       \
    "<style>body{margin:0}div{height:100px}#long{height:3000px}</style>"                           \
    "<div id=a></div><div id=b></div><div id=c></div><div id=seen></div><div id=long></div>"

/**
 * Check that the document moves along with what is in view.
 * @return (void)
 */
static void t_page(void) {
    load(PAGE);
    JS("scrollTo(0, 300), $('a').style.height = '250px', scrollY", "450");
    JS("$('seen').getBoundingClientRect().top", "0");
    JS("$('a').style.height = '40px', scrollY", "240");
    JS("$('b').remove(), scrollY", "140");
    JS("document.body.prepend(document.createElement('div')), scrollY", "240");
    JS("$('long').style.height = '9000px', scrollY", "240");
    JS("$('seen').remove(), scrollY", "240");
    JS("scrollTo(0, 0), $('a').style.height = '500px', scrollY", "0");
}

/**
 * Check what holds nothing: overflow-anchor, boxes out of the flow, changes that are meant.
 * @return (void)
 */
static void t_not(void) {
    load(PAGE);
    JS("document.body.style.overflowAnchor = 'none', scrollTo(0, 300), "
       "$('a').style.height = '250px', scrollY",
       "300");
    load(PAGE);
    JS("scrollTo(0, 300), $('seen').style.marginTop = '50px', scrollY", "300");
    load(PAGE);
    JS("scrollTo(0, 300), $('a').style.position = 'fixed', scrollY", "300");
    load("<style>body{margin:0;height:4000px}#s{position:sticky;top:0;height:10px}#a{height:100px}"
         "#t{height:100px}</style><div id=a></div><div id=s></div><div id=t></div>");
    JS("scrollTo(0, 150), $('a').style.height = '200px', scrollY", "250");
}

/**
 * Check scrollers in the page, text as what is held on to, and the block axis of vertical text.
 * @return (void)
 */
static void t_inner(void) {
    load("<style>#s{width:200px;height:100px;overflow:auto}#a{height:50px}#t{height:900px}</style>"
         "<div id=s><div id=a></div><div id=t></div></div>");
    JS("$('s').scrollTop = 80, $('a').style.height = '90px', $('s').scrollTop", "120");
    JS("scrollY", "0");
    load("<style>#s{width:100px;height:40px;overflow:auto;font:20px/20px monospace}</style>"
         "<div id=s><p style='margin:0'>one<br>two<br>three<br>four<br>five<br>six</p></div>");
    JS("$('s').scrollTop = 60, $('s').firstChild.before(document.createElement('hr')), "
       "$('s').scrollTop > 60",
       "true");
    load("<style>#s{writing-mode:vertical-rl;width:100px;height:100px;overflow:auto}"
         "#s>div{width:80px;height:50px}#s>#t{width:900px}</style>"
         "<div id=s><div id=a></div><div id=t></div></div>");
    JS("$('s').scrollLeft = -100, $('a').style.width = '100px', $('s').scrollLeft", "-120");
}

/**
 * Check how far elements are scrolled into view: only if needed, and along their own axes.
 * @return (void)
 */
static void t_into_view(void) {
    load("<style>#s{height:100px;overflow:auto}#s div{height:40px}#h{width:100px;height:50px;"
         "overflow:auto}#w{width:600px;height:20px;position:relative}#v{position:absolute;"
         "left:300px;width:40px;height:10px;writing-mode:vertical-rl}</style><div id=s></div>"
         "<div id=h><div id=w><div id=v></div></div></div><script>"
         "$('s').innerHTML = '<div></div>'.repeat(30)</script>");
    JS("$('s').children[10].scrollIntoViewIfNeeded(), $('s').scrollTop", "370");
    JS("$('s').children[10].scrollIntoViewIfNeeded(), $('s').scrollTop", "370");
    JS("$('s').children[11].scrollIntoViewIfNeeded(), $('s').scrollTop", "380");
    JS("$('s').children[20].scrollIntoViewIfNeeded(false), $('s').scrollTop", "740");
    JS("$('v').scrollIntoView(), $('h').scrollLeft", "240");
    JS("$('v').scrollIntoView(false), $('h').scrollLeft", "300");
    load("<style>div{overflow:auto}#o{height:200px}#i{height:100px;margin:500px 0}</style>"
         "<div id=o><div id=i><p style='height:400px'></p><p id=p>x</p><p style='height:400px'>"
         "</div></div>");
    JS("$('p').scrollIntoView({behavior: 'smooth'}), $('o').scrollTop", "0");
    page_run(P, 1200);
    JS("Math.round($('p').getBoundingClientRect().top - $('o').getBoundingClientRect().top)", "0");
}

/**
 * Test scroll anchoring and scrolling into view.
 * @return (int)
 */
int main(void) {
    setup();
    t_page();
    t_not();
    t_inner();
    t_into_view();
    teardown();
    TEST_DONE();
}
