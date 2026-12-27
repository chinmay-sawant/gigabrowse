#include "../../src/shell/shell.h"
#include "kit/kit.h"

/**
 * Close every tab but the first, so that the next step starts with one.
 * @return (void)
 */
static void one_tab(void) {
    for (int i = 0; i < 20 && count_of(ask("state"), "\n  tab ") > 1; i++)
        command(CMD_CLOSE_TAB);
}

/**
 * Wait until there are so many tabs.
 * @param n (int)
 * @return (void)
 */
static void tabs(int n) {
    f64 end = now_ms() + 10000;
    while (count_of(ask("state"), "\n  tab ") != n) {
        if (now_ms() > end)
            fail("%d tabs, not %d: %.600s", count_of(ask("state"), "\n  tab "), n, ask("state"));
        rest(20);
    }
}

/**
 * alert, confirm and prompt give the page what the user did, and hold it meanwhile.
 * @return (void)
 */
static void dialogs(void) {
    show("<button id=b>b</button><script>b.onclick = () => { window.got = 'x'; alert('hey'); got = "
         "[confirm('sure?'), confirm('really?'), prompt('name?', 'pre'), prompt('again?')].join() }"
         "</script>");
    click("#b");
    answer("alert", "hey", "OK");
    answer("confirm", "sure?", "OK");
    answer("confirm", "really?", "Cancel");
    see("ask prompt \"name?\" value=\"pre\"");
    ask("field J\xC3\xBCrg \"x\"");
    answer("prompt", "name?", "OK");
    answer("prompt", "again?", "Cancel");
    expect("got", "true,false,J\xC3\xBCrg \"x\",");
}

/**
 * A page that asks for ever can be silenced, and then closed.
 * @return (void)
 */
static void dialog_loop(void) {
    show("<button id=b>b</button><script>b.onclick = () => { window.n = 0; while (n < 100000) { "
         "n++; if (confirm('again ' + n)) break } }</script>");
    click("#b");
    answer("confirm", "again 1", "Cancel");
    see("ask confirm \"again 2\"");
    ask("mute");
    answer("confirm", "again 2", "Cancel");
    expect("n", "100000");
    go("~h~/r?body=<script>alert('new page')</script>");
    answer("alert", "new page", "OK");
}

/**
 * Closing the tab, and quitting, while the page asks a question.
 * @return (void)
 */
static void dialog_and_close(void) {
    spoil();
    show("<button id=b>b</button><script>b.onclick = () => setInterval(() => alert('stay'), 1)"
         "</script>");
    click("#b");
    see("ask alert \"stay\"");
    answer("alert", "stay", "OK");
    see("ask alert \"stay\"");
    ask("mute");
    answer("alert", "stay", "OK");
    go("~h~/r?body=away");
    expect("document.body.innerText", "away");
}

/**
 * Text of ten thousand lines in a dialog, and control characters.
 * @return (void)
 */
static void dialog_text(void) {
    show("<button id=b>b</button><script>b.onclick = () => { alert('l\\n'.repeat(10000)); "
         "alert('a\\0b\\u202ec'); alert(); alert(null) }</script>");
    click("#b");
    answer("alert", "l", "OK");
    answer("alert", "a", "OK");
    answer("alert", "", "OK");
    answer("alert", "null", "OK");
    ask("state");
}

/**
 * Windows open on a click only, and not one after another for a single click.
 * @return (void)
 */
static void popup_blocked(void) {
    show("<button id=b>b</button><script>window.w = open('/r?body=popup'); b.onclick = () => { "
         "window.a = open('/r?body=1'); window.z = open('/r?body=2') }</script>");
    rest(100);
    tabs(1);
    expect("w === null", "true");
    see_ask("ax", "Pop-up window blocked");
    press("Open");
    tabs(2);
    expect("document.body.innerText + opener", "popupnull");
    command(CMD_CLOSE_TAB);
    click("#b");
    tabs(2);
    expect("document.body.innerText", "1");
    expect("!!opener.a && opener.z === null", "true");
    one_tab();
}

/**
 * The opener writes into its window, names it, reuses it, and closes it.
 * @return (void)
 */
static void opener(void) {
    show("<button id=b>b</button><button id=c>c</button><script>b.onclick = () => { "
         "w = open('', 'named'); w.document.write('<p id=p>written'); w.document.close() }; "
         "c.onclick = () => { open('/r?body=again', 'named') }</script>");
    click("#b");
    tabs(2);
    expect("document.body.innerText + name + !!opener", "writtennamedtrue");
    command(CMD_TAB_1);
    click("#c");
    rest(100);
    tabs(2);
    command(CMD_TAB_1 + 1);
    expect("document.body.innerText", "again");
    js("opener.w.close()");
    tabs(1);
    expect("w.closed", "true");
}

/**
 * noopener, noreferrer, target=_blank and other sites get no hold of the opener.
 * @return (void)
 */
static void no_opener(void) {
    show("<a id=a target=_blank href='/echo'>a</a><a id=b target=_blank rel=opener href='/echo'>b"
         "</a><a id=c target=_blank rel=noreferrer href='/echo'>c</a>");
    click("#a");
    tabs(2);
    expect("opener === null && document.referrer != ''", "true");
    command(CMD_CLOSE_TAB);
    click("#b");
    tabs(2);
    expect("opener !== null", "true");
    command(CMD_CLOSE_TAB);
    click("#c");
    tabs(2);
    expect("(opener === null) + document.referrer", "true");
    CHECK(!has(asked("/echo"), "referer:"));
    one_tab();
}

/**
 * Another site may be told to go elsewhere by its opener, but is not read.
 * @return (void)
 */
static void foreign_opener(void) {
    show("<button id=b>b</button><script>b.onclick = () => w = open('~b~/r?body=other')</script>");
    click("#b");
    tabs(2);
    expect("(() => { try { return opener.document.title } catch (e) { return e.name } })()",
           "SecurityError");
    js("opener.postMessage('hello', '*')");
    command(CMD_TAB_1);
    expect("(() => { try { return w.document.title } catch (e) { return e.name } })()",
           "SecurityError");
    expect("w.length + typeof w.postMessage", "0function");
    js("w.close()");
    tabs(1);
}

/**
 * window.close() works for windows that scripts opened, not for the tab of the user.
 * @return (void)
 */
static void closing(void) {
    show("<p>keep<button id=b onclick='window.open(\"/r?body=x\")'>b</button>");
    go("~h~/r?body=second");
    js("window.close()");
    rest(100);
    expect("document.body.innerText", "second");
    show("<button id=b onclick='window.open(\"/r?body=x\")'>b</button>");
    click("#b");
    tabs(2);
    js("close()");
    tabs(1);
}

/**
 * A popup and its opener share a session: storage events and BroadcastChannel cross over.
 * @return (void)
 */
static void across_tabs(void) {
    show("<button id=b>b</button><script>window.log = []; onstorage = e => log.push(e.key + "
         "e.newValue); new BroadcastChannel('c').onmessage = e => log.push(e.data); b.onclick = () "
         "=> open('/r?body=x')</script>");
    click("#b");
    tabs(2);
    js("localStorage.k = 'v'; new BroadcastChannel('c').postMessage('hi')");
    command(CMD_TAB_1);
    expect("log.sort().join()", "hi,kv");
    one_tab();
}

/**
 * srcdoc, name, targets between frames, and the history of a frame.
 * @return (void)
 */
static void frames(void) {
    show("<iframe name=f srcdoc='<p id=p>in</p>'></iframe><a id=a target=f href='/r?body=one'>a"
         "</a><a id=b target=f href='/r?body=two'>b</a>");
    expect("frames.f.document.body.innerText", "in");
    click("#a");
    expect("frames.f.document.body.innerText", "one");
    click("#b");
    expect("frames.f.document.body.innerText", "two");
    command(CMD_BACK);
    expect("frames.f.document.body.innerText", "one");
    command(CMD_FORWARD);
    expect("frames.f.document.body.innerText", "two");
}

/**
 * Three hundred frames within each other end somewhere, and a frame of itself does too.
 * @return (void)
 */
static void deep_frames(void) {
    serve("/self", "text/html", "<p>level<iframe src=/self></iframe>");
    go("~h~/self");
    expect("document.querySelector('p') != null", "true");
    CHECK(hits("/self") <= 3);
    serve("/deep", "text/html",
          "<script>const n = +location.search.slice(1); const f = document.createElement('iframe');"
          "if (n < 300) { f.src = '/deep?' + (n + 1); document.documentElement.append(f) }"
          "</script>");
    leave("~h~/deep?0");
    loaded();
    ask("state");
    CHECK(hits("/deep") > 5);
    go("~h~/r?body=alive");
    expect("document.body.innerText", "alive");
}

/**
 * Five hundred frames next to each other.
 * @return (void)
 */
static void many_frames(void) {
    serve("/leaf", "text/html", "leaf");
    show("<script>for (let i = 0; i < 500; i++) { const f = document.createElement('iframe'); "
         "f.src = '/leaf'; document.documentElement.append(f) }</script>");
    expect("[...Array(frames.length).keys()].filter(i => frames[i].document.body?.innerText == "
           "'leaf').length + ''",
           "500");
    js("document.querySelectorAll('iframe').forEach(f => f.remove())");
    expect("frames.length", "0");
}

/**
 * A frame that is removed while it loads, moved, or removed by its own script.
 * @return (void)
 */
static void frame_removed(void) {
    serve("/suicide", "text/html",
          "<script>frameElement.remove(); parent.document.title = "
          "'gone' + (window.parent === null)</script>");
    show("<iframe id=a src='/r?delay=300&body=x'></iframe><iframe src=/suicide></iframe><div id=d>"
         "</div>");
    js("a.remove(); d.append(a); a.remove()");
    expect("frames.length", "0");
    expect("document.title.startsWith('gone')", "true");
}

/**
 * Sandboxed frames: no scripts, no way to the top, no storage of the site.
 * @return (void)
 */
static void sandbox(void) {
    serve("/in", "text/html",
          "<script>let r = ''; try { localStorage.x } catch (e) { r = e.name } "
          "try { top.location = '/r?body=stolen' } catch (e) { r += e.name } "
          "parent.postMessage(r + origin + (open('/x') === null), '*')</script>");
    show("<script>window.got = []; onmessage = e => got.push(e.data)</script>"
         "<iframe sandbox src='/in'></iframe><iframe sandbox=allow-scripts src='/in'></iframe>");
    expect("got.join()", "SecurityErrorSecurityErrornulltrue");
}

/**
 * What must not be framed is not: X-Frame-Options and frame-ancestors.
 * @return (void)
 */
static void framing_refused(void) {
    show("<iframe id=a src='~h~/r?body=no&h=X-Frame-Options:DENY'></iframe><iframe id=b src='~h~/r?"
         "body=no&h=Content-Security-Policy:frame-ancestors%20\\'none\\''></iframe><iframe id=c "
         "src='~h~/r?body=yes&h=X-Frame-Options:SAMEORIGIN'></iframe>");
    expect("c.contentDocument.body.innerText", "yes");
    expect("[a, b].map(f => { try { return f.contentDocument?.body.innerText } catch (e) { return "
           "'no' } }).includes('no') || [a, b].every(f => !f.contentDocument)",
           "true");
}

/**
 * Focus, typing and clicking go into frames, and out again with Tab.
 * @return (void)
 */
static void frame_input(void) {
    show("<input id=o><iframe id=f srcdoc='<input id=i>'></iframe><input id=z>");
    Rect r = place("#f");
    ask("click %.0f %.0f", r.x + 40, r.y + 20);
    type("typed");
    expect("f.contentDocument.getElementById('i').value + document.activeElement.id", "typedf");
    ask("edit insertTab");
    expect("document.activeElement.id", "z");
    ask("edit insertBacktab");
    expect("f.contentDocument.activeElement.id", "i");
}

/**
 * A frame of another site cannot be read, scrolls by itself and gets the wheel.
 * @return (void)
 */
static void foreign_frame(void) {
    serve("/tall", "text/html",
          "<body style='height:4000px'><script>onscroll = () => parent.postMessage(scrollY > 0, "
          "'*')</script>");
    show("<iframe id=f src='~b~/tall' width=300 height=200></iframe><script>onmessage = e => "
         "document.title = e.data</script>");
    expect("(() => { try { return f.contentWindow.document } catch (e) { return e.name } })()",
           "SecurityError");
    ask("at #f");
    ask("wheel @ 0 100");
    expect("document.title + scrollY", "true0");
}

/**
 * Command-click opens a link in a new tab behind this one.
 * @return (void)
 */
static void behind(void) {
    show("<a id=a href='/r?body=other'>a</a>");
    ask("hold cmd");
    click("#a");
    ask("hold");
    tabs(2);
    expect("location.pathname.startsWith('/page/')", "true");
    command(CMD_TAB_1 + 1);
    expect("document.body.innerText", "other");
    one_tab();
}

/**
 * showModal keeps the rest of the page from the user until it is closed with Escape.
 * @return (void)
 */
static void modal(void) {
    show("<button id=o>o</button><dialog id=d><input id=i></dialog><script>window.n = 0; o.onclick "
         "= () => n++; d.showModal()</script>");
    expect("document.activeElement.id", "i");
    click("#o");
    expect("n", "0");
    js("d.oncancel = e => { if (!window.once) { once = 1; e.preventDefault() } }");
    key("esc");
    expect("d.open", "true");
    key("esc");
    expect("d.open", "false");
    click("#o");
    expect("n", "1");
}

/**
 * A page cannot leave full screen on for good, and does not get it without a click.
 * @return (void)
 */
static void fullscreen(void) {
    show("<div id=d>d</div><button id=b onclick='d.requestFullscreen().then(() => document.title = "
         "\"full\", e => document.title = \"no\")'>b</button>");
    js("d.requestFullscreen().catch(e => window.r = e.name)");
    expect("window.r", "TypeError");
    click("#b");
    expect("document.title + (document.fullscreenElement == d)", "fulltrue");
    key("esc");
    expect("document.fullscreenElement === null", "true");
}

/**
 * A page that wants to know where someone is gets nothing until the question at the address is
 * answered, and a no counts without another question.
 * @return (void)
 */
static void permissions(void) {
    show("<script>window.log = []; window.seek = () => navigator.geolocation.getCurrentPosition("
         "() => log.push('ok'), e => log.push(e.code)); seek()</script>");
    see_ask("ax", "Question of the site");
    expect("log.join() + Notification.permission", "default");
    rest(450);
    press("Block");
    expect("log.join()", "1");
    js("seek()");
    expect("log.join()", "1,1");
}

static const Case cases[] = {
    RUN("alert, confirm, prompt", dialogs),
    RUN("dialogs without end", dialog_loop),
    RUN("leaving a page that asks", dialog_and_close),
    RUN("odd text in dialogs", dialog_text),
    RUN("popups need a click", popup_blocked),
    RUN("opener and named window", opener),
    RUN("noopener", no_opener),
    RUN("opener of another site", foreign_opener),
    RUN("window.close", closing),
    RUN("storage events across tabs", across_tabs),
    RUN("frames and history", frames),
    RUN("frames in frames", deep_frames),
    RUN("500 frames", many_frames),
    RUN("frames removed", frame_removed),
    RUN("sandboxed frames", sandbox),
    RUN("framing refused", framing_refused),
    RUN("input into frames", frame_input),
    RUN("frame of another site", foreign_frame),
    RUN("Command-click", behind),
    RUN("modal dialog element", modal),
    RUN("full screen", fullscreen),
    RUN("permissions", permissions),
};

SUITE_MAIN("windows", cases)
