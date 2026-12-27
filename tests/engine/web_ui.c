#include "input_page.h"

/**
 * Run the page through several frames, so that observers and queued events are delivered. page_run
 * returns once the page is idle; the time limit only has to outlast a cold start.
 * @return (void)
 */
static void frames(void) {
    for (int i = 0; i < 5; i++) {
        page_run(P, 3000);
        page_update_rendering(P);
    }
    page_run(P, 3000);
}

/**
 * Check ResizeObserver: boxes, no repeats, hidden elements and disconnect.
 * @return (void)
 */
static void t_resize_observer(void) {
    load("<div id=a style='width:100px;height:50px;padding:5px;border:1px solid'></div><div id=n "
         "style='display:none;width:9px'></div><span id=s>text</span><script>"
         "var ro = new ResizeObserver((es, o) => { for (const e of es) log(e.target.id, "
         "e.contentRect.width + 'x' + e.contentRect.height, e.contentRect.x, "
         "e.borderBoxSize[0].inlineSize + 'x' + e.borderBoxSize[0].blockSize, o === ro); });"
         "</script>");
    js("ro.observe($('a'))");
    frames();
    LOGGED("a 100x50 5 112x62 true");
    frames();
    LOGGED("");
    js("$('a').style.width = '120px'");
    frames();
    LOGGED("a 120x50 5 132x62 true");
    js("$('a').style.color = 'red'");
    frames();
    LOGGED("");
    js("$('a').style.padding = 0");
    frames();
    LOGGED("");
    js("ro.observe($('a'), {box: 'border-box'})");
    frames();
    js("L.length = 0");
    js("$('a').style.padding = '2px'");
    frames();
    LOGGED("a 120x50 2 126x56 true");
    js("$('a').style.display = 'none'");
    frames();
    LOGGED("a 0x0 0 0x0 true");
    js("ro.unobserve($('a')); $('a').style.display = ''");
    frames();
    LOGGED("");
    js("ro.observe($('n'))");
    frames();
    LOGGED("");
    js("$('n').style.display = 'block'");
    frames();
    LOGGED("n 9x0 0 9x0 true");
    js("ro.disconnect(); $('n').style.width = '30px'");
    frames();
    LOGGED("");
    js("var r2 = new ResizeObserver(es => { for (const e of es) { log(e.target.id + "
       "e.contentRect.width); if (e.contentRect.width < 50) e.target.style.width = "
       "e.contentRect.width + 10 + 'px'; } });"
       "onerror = m => { log('error'); return true; }; r2.observe($('n'))");
    for (int i = 0; i < 4; i++)
        frames();
    Str got = js("var r = L.join(' '); L.length = 0; r");
    CHECK(str_starts(got, S("n30")) && str_find(got, S("n50")) > 0 &&
          str_find(got, S("error")) > 0);
}

/**
 * Check IntersectionObserver: thresholds, rootMargin, scrolling roots and removal.
 * @return (void)
 */
static void t_intersection_observer(void) {
    load("<div style='height:900px'></div><div id=t style='height:100px'></div><div "
         "style='height:2000px'></div>"
         "<div id=box "
         "style='width:100px;height:100px;overflow:auto;position:fixed;top:0;left:0'><div "
         "style='height:300px'></div><div id=in style='height:40px'></div><div "
         "style='height:300px'></div></div><script>"
         "var say = es => { for (const e of es) log(e.target.id, e.isIntersecting, "
         "Math.round(e.intersectionRatio * 100), e.intersectionRect.height); };</script>");
    js("var io = new IntersectionObserver(say); io.observe($('t'))");
    frames();
    LOGGED("t false 0 0");
    js("scrollTo(0, 350)");
    frames();
    LOGGED("t true 50 50");
    js("scrollTo(0, 380)");
    frames();
    LOGGED("");
    js("scrollTo(0, 0)");
    frames();
    LOGGED("t false 0 0");
    js("io.disconnect(); var i2 = new IntersectionObserver(say, {threshold: [0, .5, 1], "
       "rootMargin: '0px 0px 320px 0px'}); i2.observe($('t'))");
    frames();
    LOGGED("t true 20 20");
    js("scrollTo(0, 40)");
    frames();
    LOGGED("t true 60 60");
    js("scrollTo(0, 100)");
    frames();
    LOGGED("t true 100 100");
    js("i2.disconnect(); $('t').remove()");
    js("var i3 = new IntersectionObserver(say, {root: $('box')}); i3.observe($('in'))");
    frames();
    LOGGED("in false 0 0");
    js("$('box').scrollTop = 220");
    frames();
    LOGGED("in true 50 20");
    js("$('in').remove()");
    frames();
    LOGGED("in false 0 0");
    JS("i3.root === $('box') && i3.rootMargin + i3.thresholds", "0px 0px 0px 0px0");
}

/**
 * Check that fullscreen needs user activation, fills the view and ends with Escape.
 * @return (void)
 */
static void t_fullscreen(void) {
    load("<div id=v style='width:100px;height:50px'>v</div><button id=b "
         "style='position:absolute;top:100px;left:0'>go</button><script>"
         "onclick = null; document.addEventListener('fullscreenchange', e => log(e.target.id || "
         "'doc', !!document.fullscreenElement));</script>");
    js("$('v').requestFullscreen().catch(e => log(e.name))");
    frames();
    LOGGED("TypeError");
    js("$('b').onclick = () => $('v').requestFullscreen().then(() => log('in', "
       "navigator.userActivation.isActive))");
    click("b");
    frames();
    LOGGED("v true in false");
    JS("document.fullscreenElement.id + $('v').matches(':fullscreen') + $('v').offsetWidth + 'x' + "
       "$('v').offsetHeight",
       "vtrue800x600");
    key("Escape", "Escape", 27, NULL, "cancelOperation");
    frames();
    LOGGED("v false");
    JS("document.fullscreenElement + ' ' + $('v').offsetWidth", "null 100");
}

/**
 * Check pointer capture set by script, and its error for an unknown pointer.
 * @return (void)
 */
static void t_pointer_capture(void) {
    load("<div id=a style='width:100px;height:50px'>a</div><div id=b "
         "style='width:100px;height:50px'>b</div><script>"
         "on($('a'), 'gotpointercapture lostpointercapture pointermove pointerup'); on($('b'), "
         "'pointermove pointerup');"
         "$('a').addEventListener('pointerdown', e => { $('a').setPointerCapture(e.pointerId); "
         "log($('a').hasPointerCapture(e.pointerId)); });</script>");
    over("a");
    js("L.length = 0");
    press(0, 1);
    over("b");
    lift(0, 1);
    LOGGED("true gotpointercapture@a pointermove@a pointerup@a lostpointercapture@a");
    over("b");
    js("L.length = 0; try { $('a').setPointerCapture(77) } catch (e) { log(e.name) }");
    LOGGED("NotFoundError");
}

/**
 * Check popovers and modal dialogs: toggle events, light dismiss, focus and inertness.
 * @return (void)
 */
static void t_layers(void) {
    load(
        "<button id=o popovertarget=p style='position:absolute;top:200px;left:0'>open</button><div "
        "id=p popover><button id=in>in</button></div><div id=q popover=manual>q</div>"
        "<dialog id=d><button id=x>x</button></dialog><button id=u "
        "style='position:absolute;top:300px;left:0' onclick='log(\"under\")'>under</button><script>"
        "on($('p'), 'beforetoggle toggle', e => log(e.type, e.newState)); on($('d'), 'cancel "
        "close', e => log(e.type));</script>");
    click("o");
    frames();
    LOGGED("beforetoggle open toggle open");
    click("in");
    frames();
    LOGGED("");
    at(500, 500);
    click_n(1);
    frames();
    LOGGED("beforetoggle closed toggle closed");
    js("$('q').showPopover()");
    at(500, 500);
    click_n(1);
    JS("$('q').matches(':popover-open')", "true");
    js("$('q').hidePopover(); $('u').focus(); $('d').showModal()");
    frames();
    CHECK_STR(focused(), S("x"));
    at(20, 310);
    click_n(1);
    LOGGED("");
    key("Escape", "Escape", 27, NULL, "cancelOperation");
    frames();
    LOGGED("cancel close");
    CHECK_STR(focused(), S("u"));
    click("u");
    LOGGED("under");
}

/**
 * Check text tracks, the order of cues and cue text as HTML.
 * @return (void)
 */
static void t_tracks(void) {
    load("<video id=v></video>");
    js("var t = $('v').addTextTrack('captions', 'English', 'en'); var c = new VTTCue(1, 2, 'a "
       "<b>bold</b> &amp; <i>x</i>'); c.id = 'one'; t.addCue(new VTTCue(5, 6, 'late')); "
       "t.addCue(c)");
    JS("[t.kind, t.label, t.language, t.mode, $('v').textTracks.length, t.cues.length].join()",
       "captions,English,en,hidden,1,2");
    JS("t.mode = 'disabled'; t.cues", "null");
    js("t.mode = 'showing'");
    JS("t.cues.length + t.cues[0].text + t.cues.getCueById('one').startTime",
       "2a <b>bold</b> &amp; <i>x</i>1");
    JS("var f = c.getCueAsHTML(); f.textContent + f.querySelector('b').textContent",
       "a bold & xbold");
    js("t.removeCue(c)");
    JS("t.cues.length + ' ' + c.track", "1 null");
    JS("try { t.removeCue(c) } catch (e) { e.name }", "NotFoundError");
}

/**
 * Check the choice of image candidates by density, sizes and picture sources.
 * @return (void)
 */
static void t_images(void) {
    load("<img id=a srcset='data:,s 100w, data:,m 400w, data:,l 1600w' sizes='(max-width: 100px) "
         "10px, calc(100px + 1vw)'><img id=b srcset='data:,1 1x, data:,2 2x, data:,bad 1x 2x'>"
         "<img id=c srcset='data:,s 100w, data:,m 400w, data:,l 1600w' sizes='print 5px, "
         "300px'><img id=z loading=lazy sizes='auto, 100vw' style='width:90px;height:10px' "
         "srcset='data:,s 100w, data:,m 400w, data:,l 1600w'>"
         "<picture><source media='(max-width: 10px)' srcset='data:,no'><source "
         "type='image/x-unheard-of' srcset='data:,no'><source srcset='data:,yes'><img id=p "
         "src='data:,no'></picture>");
    frames();
    JS("$('a').currentSrc", "data:,m");
    JS("$('b').currentSrc", "data:,1");
    JS("$('c').currentSrc", "data:,m");
    JS("$('z').currentSrc", "data:,s");
    JS("$('p').currentSrc", "data:,yes");
}

/**
 * Check when user activation begins and is consumed.
 * @return (void)
 */
static void t_activation(void) {
    load("<button id=b>b</button><script>const ua = () => [navigator.userActivation.isActive, "
         "navigator.userActivation.hasBeenActive].join();</script>");
    JS("ua()", "false,false");
    key("Escape", "Escape", 27, NULL, "cancelOperation");
    JS("ua()", "false,false");
    click("b");
    JS("ua()", "true,true");
    js("window.open('http://other.test/')");
    CHECK(H.opened.n > 0);
}

/**
 * Check color inputs with alpha and color space, input size, and Origin objects.
 * @return (void)
 */
static void t_values(void) {
    load("<input id=c type=color value='#ff000080'><input id=n size=7>");
    JS("$('c').value", "#ff0000");
    js("$('c').alpha = true");
    CHECK(str_starts(js("$('c').value"), S("color(srgb 1 0 0 / 0.50")));
    js("$('c').alpha = false; $('c').value = 'blue'; $('c').colorSpace = 'display-p3'");
    CHECK(str_starts(js("$('c').value"), S("color(display-p3 0 0 0.9")));
    JS("$('n').size", "7");
    JS("try { $('n').size = 0 } catch (e) { e.name }", "IndexSizeError");
    JS("const o = Origin.from('https://a.example.com:81/x'); [o.opaque, "
       "o.isSameOrigin(Origin.from('https://a.example.com:81')), "
       "o.isSameOrigin(Origin.from('https://a.example.com')), "
       "o.isSameSite(Origin.from('https://b.example.com')), new Origin().opaque].join()",
       "false,true,false,true,true");
    JS("Origin.from(window).isSameOrigin(Origin.from('http://example.test'))", "true");
}

/**
 * Check frames in the session history, sandboxed navigation, and a retyped submitter.
 * @return (void)
 */
static void t_frames(void) {
    load("<form id=f><input id=i type=text></form><script>window.onmessage = e => log(e.data); var "
         "n = history.length, add = () => { var i = document.createElement('iframe'); i.srcdoc = "
         "'x'; return document.body.appendChild(i); }, a = add();</script>");
    frames();
    JS("history.length - n", "0");
    JS("a.contentWindow.history.pushState(1, ''); history.length - n", "1");
    JS("a.remove(); add(); history.length - n", "0");
    js("var s = document.createElement('iframe'); s.sandbox = 'allow-scripts'; s.srcdoc = "
       "`<script>try { top.location = 'http://other.test/'; } catch (e) { top.postMessage(e.name, "
       "'*'); }</` + `script>`; document.body.appendChild(s)");
    frames();
    LOGGED("SecurityError");
    js("on($('f'), 'submit', e => { e.preventDefault(); log(e.submitter.id); }); $('i').onclick = "
       "() => { $('i').type = 'submit'; }; $('i').click()");
    LOGGED("i");
}

/**
 * Check that the FontFace objects of a big sheet, made in one go, outlive the collections between.
 * @return (void)
 */
static void t_font_faces(void) {
    load("<style id=s></style>");
    js("let t = ''; for (let i = 0; i < 20000; i++) t += '@font-face { font-family: f' + i + '; "
       "src: local(x) }'; $('s').textContent = t");
    JS("const all = [...document.fonts]; all.length + ' ' + all.every((f, i) => f.family === 'f' + "
       "i)",
       "20000 true");
}

/**
 * Check what theme switchers do: they turn sheets off and on by element, attribute and rel.
 * @return (void)
 */
static void t_sheets_off(void) {
    load("<style>#p { width: 10px }</style><style id=s>#p { width: 20px }</style>"
         "<link id=l rel='alternate stylesheet' title=dark href='data:text/css,%23p{width:30px}'>"
         "<div id=p></div><svg><style id=v>#p { height: 7px }</style></svg><script>"
         "const l = $('l'), s = $('s'), w = () => $('p').offsetWidth;</script>");
    frames();
    JS("[w(), s.disabled, l.disabled, l.sheet.disabled].join()", "20,false,false,true");
    JS("s.disabled = true; [w(), s.disabled, s.sheet.disabled, s.hasAttribute('disabled')].join()",
       "10,true,true,false");
    JS("s.sheet.disabled = false; [w(), s.disabled].join()", "20,false");
    JS("s.disabled = true; s.textContent += ' '; [w(), s.disabled].join()", "20,false");
    JS("$('v').disabled = true; [$('p').offsetHeight, $('v').disabled].join()", "0,true");
    JS("const e = document.createElement('style'); e.disabled = true; e.disabled", "false");

    JS("l.rel = 'stylesheet'; w()", "30");
    JS("l.rel = 'alternate stylesheet'; w()", "20");
    JS("l.sheet.disabled = false; l.media = 'screen'; w()", "30");
    JS("l.disabled = true; [w(), l.sheet, l.hasAttribute('disabled')].join()", "20,,true");
    js("l.disabled = false");
    frames();
    JS("[w(), l.disabled, l.sheet.disabled].join()", "30,false,false");
    js("l.remove(); document.body.append(l)");
    frames();
    JS("w()", "30");
    js("const c = l.cloneNode(); l.remove(); document.body.append(c)");
    frames();
    JS("w()", "20");
}

/**
 * Test the parts of src/web that need layout and input.
 * @return (int)
 */
int main(void) {
    setup();
    t_resize_observer();
    t_intersection_observer();
    t_fullscreen();
    t_pointer_capture();
    t_layers();
    t_tracks();
    t_images();
    t_activation();
    t_values();
    t_frames();
    t_font_faces();
    t_sheets_off();
    teardown();
    TEST_DONE();
}
