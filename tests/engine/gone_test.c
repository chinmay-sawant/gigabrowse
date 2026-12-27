#include "input_page.h"
#include "js.h"

static const struct {
    const char *make, *use;
} kept[] = {
    {"const v = d.createElement('video'); v.append(d.createElement('track')); d.body.append(v);"
     "o = v.textTracks; o.t = o[0]",
     "[o.length, o[0], o.getTrackById('x'), o.t.id, o.t.kind, o.t.label]"},
    {"const s = d.createElementNS('http://www.w3.org/2000/svg', 'svg'); s.innerHTML = "
     "'<rect width=5 transform=\"scale(2)\" />'; d.body.append(s); const r = s.firstChild;"
     "o = {t: r.transform.baseVal, w: r.width.baseVal, c: r.className, s}; o.i = o.t.getItem(0)",
     "[o.t.length, o.t.clear(), o.i.setScale(3, 3), o.w.value, o.w.value = 4, o.c.baseVal = 'x']"},
    {"const c = document.createElement('canvas'); document.body.append(c); o = c.getContext('2d');"
     "o.fillRect(0, 0, 9, 9); d.body.append(c); const p = d.createElement('canvas');"
     "d.body.append(p); o.off = p.transferControlToOffscreen()",
     "[o.fillRect(0, 0, 9, 9), o.font = '9px serif', o.fillStyle = 'currentcolor', "
     "structuredClone(o.off, {transfer: [o.off]})]"},
    {"o = document.createElement('dialog'); o.show(); d.body.append(o)", "0"},
    {"o = document.createElement('dialog'); document.body.append(o);"
     "o.onbeforetoggle = () => d.body.append(o); o.showModal()",
     "0"},
    {"o = document.createElement('dialog'); document.body.append(o);"
     "o.onbeforetoggle = () => d.body.append(o); o.show()",
     "0"},
    {"o = document.createElement('div'); o.popover = 'auto'; document.body.append(o);"
     "o.onbeforetoggle = () => d.body.append(o); try { o.showPopover() } catch (e) {}",
     "0"},
};

/**
 * Keep something of a document, take that away, press Escape and the mouse, and use what was kept.
 * @return (void)
 */
static void t_kept(void) {
    for (size_t i = 0; i < ARRAY_LEN(kept); i++) {
        load("<p>text</p><iframe id=f></iframe>");
        Buf s = {0};
        buf_printf(&s,
                   "var o, bad = ''; { const d = $('f').contentDocument; try { %s } catch (e) "
                   "{ bad = '' + e } } bad",
                   kept[i].make);
        buf_putc(&s, 0);
        CHECK_STR(js(s.p), S(""));
        js("$('f').remove()");
        js_gc(browser_runtime(B));
        js("setTimeout(() => 0)");
        settle();
        cmd("cancelOperation");
        at(300, 300);
        click_n(1);
        s.n = 0;
        buf_printf(&s, "try { %s; 'used' } catch (e) { 'used' }", kept[i].use);
        buf_putc(&s, 0);
        CHECK_STR(js(s.p), S("used"));
        settle();
        buf_free(&s);
    }
}

/**
 * A button whose popover, says a getter of the page, is no element.
 * @return (void)
 */
static void t_no_element(void) {
    load("<button id=b>go</button>");
    js("Object.defineProperty($('b'), 'popoverTargetElement', {get: () => "
       "document.createTextNode('text')}); $('b').command = 'show-modal';"
       "Object.defineProperty($('b'), 'commandForElement', {get: () => document})");
    click("b");
    JS("$('b').textContent", "go");
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    setup();
    t_kept();
    t_no_element();
    teardown();
    TEST_DONE();
}
