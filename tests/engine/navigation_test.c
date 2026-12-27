#include "input_page.h"

#define TOLD                                                                                       \
    "for (const k of ['currententrychange', 'navigatesuccess', 'navigateerror'])"                  \
    "    navigation.addEventListener(k, () => log(k));"

/**
 * Check that a link is taken over by script, with what the event says about it.
 * @return (void)
 */
static void t_link(void) {
    load("<a id=a href='/shop?x=1'>shop</a><p id=p>old</p>");
    js(TOLD
       "navigation.onnavigate = e => {"
       "  log(e.navigationType, e.canIntercept, e.userInitiated, e.sourceElement.id,"
       "      new URL(e.destination.url).pathname);"
       "  e.intercept({handler: async () => { $('p').textContent = 'new'; log('handler') }})}");
    const u32 id = page_document_id(P);
    over("a");
    press(0, 1);
    lift(0, 1);
    settle();
    LOGGED("push true true a /shop currententrychange handler navigatesuccess");
    CHECK_STR(js("location.href + $('p').textContent"), S("http://example.test/shop?x=1new"));
    CHECK(page_document_id(P) == id);
    CHECK_STR(js("String(navigation.transition) + history.length"), S("null2"));
}

/**
 * Check states, keys and the ways back and forth, and that script can take those over too.
 * @return (void)
 */
static void t_places(void) {
    load("");
    js("(async () => {"
       "  await navigation.navigate('#a', {state: {n: 1}}).finished;"
       "  const a = navigation.currentEntry;"
       "  await navigation.navigate('/b', {state: 2}).committed.catch(() => {});"
       "})(); navigation.onnavigate = e => e.intercept()");
    settle();
    CHECK_STR(js("navigation.entries().map(e => JSON.stringify(e.getState())).join()"),
              S(",{\"n\":1},2"));
    CHECK_STR(js("new Set(navigation.entries().map(e => e.key)).size + '' + navigation.canGoBack + "
                 "navigation.canGoForward"),
              S("3truefalse"));
    js("log(''); L.length = 0; navigation.onnavigate = e => { log(e.navigationType, e.info,"
       " e.destination.index); e.intercept({handler: () => log('handler', location.hash)}) };"
       "navigation.traverseTo(navigation.entries()[1].key, {info: 'far'})"
       ".finished.then(e => log('there', e.index))");
    settle();
    LOGGED("traverse far 1 handler #a there 1");
    js("navigation.updateCurrentEntry({state: 'x'})");
    CHECK_STR(js("navigation.currentEntry.getState()"), S("x"));
    js("navigation.traverseTo('nowhere').committed.catch(e => log(e.name))");
    settle();
    LOGGED("InvalidStateError");
}

/**
 * Check what happens to a navigation that fails, is called off, or gives way to another one.
 * @return (void)
 */
static void t_failures(void) {
    load("");
    js(TOLD "navigation.onnavigate = e => e.intercept({handler() { throw new Error('no') }});"
            "navigation.navigate('/a').finished.catch(e => log(e.message))");
    settle();
    LOGGED("currententrychange navigateerror no");
    js("navigation.onnavigate = e => e.preventDefault();"
       "navigation.navigate('/b').committed.catch(e => log(e.name))");
    settle();
    LOGGED("navigateerror AbortError");
    CHECK_STR(js("location.pathname"), S("/a"));
    js("navigation.onnavigate = e => { const at = new URL(e.destination.url).pathname;"
       "  e.signal.onabort = () => log('stop', at);"
       "  e.intercept({handler: () => at == '/c' ? new Promise(() => {}) : 0}) };"
       "navigation.navigate('/c').finished.catch(e => log(e.name)); navigation.navigate('/d')");
    settle();
    LOGGED("currententrychange stop /c navigateerror currententrychange AbortError "
           "navigatesuccess");
}

/**
 * Check handlers that run before the address changes: they hold it up, send it elsewhere, or end
 * it.
 * @return (void)
 */
static void t_early(void) {
    load("");
    js(TOLD
       "var go; navigation.onnavigate = e => e.intercept({"
       "  precommitHandler: async c => { log('early', location.pathname);"
       "    await new Promise(r => go = r); c.redirect('/login', {state: 5, history: 'replace'});"
       "    c.addHandler(() => log('added')) },"
       "  handler: () => log('handler', location.pathname) });"
       "navigation.navigate('/me', {state: 1}).committed.then(e => log('at', e.getState()))");
    settle();
    LOGGED("early /dir/");
    js("go()");
    settle();
    LOGGED("currententrychange handler /login added at 5 navigatesuccess");
    CHECK_STR(js("history.length + location.pathname"), S("1/login"));
    js("navigation.onnavigate = e => e.intercept({precommitHandler: c => { try {"
       "  c.redirect('https://other.test/') } catch (x) { log(x.name) } throw new Error('no') }});"
       "navigation.navigate('/b').committed.catch(e => log(e.message))");
    settle();
    LOGGED("SecurityError navigateerror no");
    CHECK_STR(js("history.length + location.pathname"), S("1/login"));
}

/**
 * Check a way back that is held up by a handler which is done at once.
 * @return (void)
 */
static void t_early_quick(void) {
    load("");
    js("history.pushState(1, '', '/a'); history.pushState(2, '', '/b');"
       "navigation.onnavigate = e => e.intercept({precommitHandler: () => log('early'),"
       "  handler: () => log('handler', location.pathname)});"
       "navigation.traverseTo(navigation.entries()[0].key).finished.then(e => log('at', e.index),"
       "  e => log(e.name))");
    settle();
    LOGGED("early handler /dir/ at 0");
}

/**
 * Check that a way back can be held up too, and given up for another navigation.
 * @return (void)
 */
static void t_early_back(void) {
    load("");
    js("history.pushState(1, '', '/a'); history.pushState(2, '', '/b');" TOLD
       "var go; navigation.onnavigate = e => e.intercept({precommitHandler: c => {"
       "  try { c.redirect('/x') } catch (x) { log(x.name) }"
       "  return new Promise(r => go = r) }, handler: () => log('handler', location.pathname)});"
       "navigation.back().finished.then(e => log('there', e.index))");
    settle();
    LOGGED("InvalidStateError");
    CHECK_STR(js("location.pathname"), S("/b"));
    js("go()");
    settle();
    LOGGED("currententrychange handler /a navigatesuccess there 1");
    js("navigation.back().finished.catch(e => log(e.name))");
    settle();
    js("navigation.onnavigate = null; history.replaceState(3, '', '/c'); go()");
    settle();
    LOGGED("InvalidStateError navigateerror currententrychange AbortError navigatesuccess");
    CHECK_STR(js("location.pathname + navigation.currentEntry.index"), S("/c1"));
}

/**
 * Check that a listener which begins another navigation each time comes to an end.
 * @return (void)
 */
static void t_circles(void) {
    load("");
    js("var n = 0; navigation.onnavigate = e => e.intercept({handler: () => new Promise(() => "
       "{})});"
       "navigation.onnavigateerror = () => { if (n++ < 500) history.pushState(1, '', '#' + n) };"
       "try { history.pushState(1, '', '#x'); history.pushState(1, '', '#y') } catch { }");
    settle();
    CHECK_STR(js("n < 501 ? 'over' : 'no'"), S("over"));
}

/**
 * Check that a frame which is taken away settles what it was to do, and does nothing else.
 * @return (void)
 */
static void t_frame_goes(void) {
    load("<iframe id=f src='about:blank'></iframe>");
    js("var w = $('f').contentWindow, n = w.navigation; $('f').remove();"
       "log(n.entries().length, String(n.currentEntry));"
       "try { n.navigate('#a').committed.catch(e => log(e.name)) } catch (e) { log(e.name) }");
    settle();
    LOGGED("0 null InvalidStateError");
}

/**
 * Check that forms say what is sent and by whom, and that a page without a listener is not changed.
 * @return (void)
 */
static void t_form(void) {
    load("<form id=f action='/send' method=post><input name=q value=7><button id=b>go</button>"
         "</form>");
    js("navigation.onnavigate = e => { log(e.formData && e.formData.get('q'), e.sourceElement.id,"
       " e.userInitiated); e.intercept() }");
    over("b");
    press(0, 1);
    lift(0, 1);
    settle();
    LOGGED("7 b true");
    CHECK_STR(js("location.pathname"), S("/send"));
}

/**
 * Check that a page learns neither of shadow trees nor of scripts as places to go to.
 * @return (void)
 */
static void t_closed(void) {
    load("<div id=host></div>");
    js("const a = document.createElement('a'); a.href = '#in';"
       "$('host').attachShadow({mode: 'closed'}).append(a);"
       "navigation.onnavigate = e => { log(e.sourceElement.id); e.preventDefault() }; a.click();"
       "navigation.navigate('javascript:log(1)').committed.catch(e => log(e.name))");
    settle();
    LOGGED("host NotSupportedError");
}

/**
 * Check that a page which was clicked in once cannot keep the user from going back twice.
 * @return (void)
 */
static void t_no_trap(void) {
    load("<p id=p>text</p>");
    js("history.pushState(1, '', '/a'); history.pushState(2, '', '/b');"
       "navigation.onnavigate = e => { log(e.cancelable); e.preventDefault() }");
    page_go(P, -1);
    settle();
    LOGGED("false");
    CHECK_STR(js("location.pathname"), S("/a"));
    js("navigation.onnavigate = null; history.pushState(2, '', '/b');"
       "navigation.onnavigate = e => { log(e.cancelable); e.preventDefault() }; L.length = 0");
    over("p");
    press(0, 1);
    lift(0, 1);
    page_go(P, -1);
    settle();
    LOGGED("true");
    CHECK_STR(js("location.pathname"), S("/b"));
    page_go(P, -1);
    settle();
    LOGGED("false");
    CHECK_STR(js("location.pathname"), S("/a"));
}

/**
 * Check that a page cannot keep the user by never being done with what it does before he goes back.
 * @return (void)
 */
static void t_held(void) {
    load("<p id=p>text</p>");
    js("history.pushState(1, '', '/a'); history.pushState(2, '', '/b'); var go;"
       "navigation.onnavigate = e => { log(e.cancelable);"
       "  if (e.cancelable) e.intercept({precommitHandler: () => new Promise(r => go = r)}) }");
    over("p");
    press(0, 1);
    lift(0, 1);
    page_go(P, -1);
    settle();
    LOGGED("true");
    CHECK_STR(js("location.pathname"), S("/b"));
    page_go(P, -1);
    settle();
    LOGGED("false");
    CHECK_STR(js("location.pathname"), S("/a"));
    page_go(P, 1);
    settle();
    js("go()");
    settle();
    CHECK_STR(js("location.pathname"), S("/b"));
    js("L.length = 0");
    page_go(P, -1);
    settle();
    LOGGED("true");
    js("go()");
    settle();
    CHECK_STR(js("location.pathname"), S("/a"));
}

/**
 * Check that a way back which script sees to ends where the reader was, and that a page which was
 * scrolled in the meantime stays there.
 * @return (void)
 */
static void t_scrolled(void) {
    load("<div style='height: 5000px'>text</div>");
    js("var go; const later = () => navigation.onnavigate = e => e.intercept({"
       "  handler: () => new Promise(r => go = r)});"
       "scrollTo(0, 300); history.pushState(1, '', '/a'); scrollTo(0, 900);"
       "history.pushState(2, '', '/b'); scrollTo(0, 40); later()");
    page_go(P, -1);
    settle();
    CHECK_STR(js("location.pathname + scrollY"), S("/a40"));
    js("go()");
    settle();
    CHECK_STR(js("String(scrollY)"), S("900"));
    page_go(P, -1);
    settle();
    js("scrollTo(0, 1234); go()");
    settle();
    CHECK_STR(js("location.pathname + scrollY"), S("/dir/1234"));
}

/**
 * Check a frame that is taken away by the state that its script is about to store.
 * @return (void)
 */
static void t_gone(void) {
    load("<iframe id=f srcdoc='x'></iframe>");
    settle();
    js("const n = $('f').contentWindow.navigation; log(n.entries().length);"
       "try { n.updateCurrentEntry({state: {get a() { $('f').remove(); return 1 }}}) }"
       "catch (e) { log(e.name) } log(document.querySelectorAll('iframe').length)");
    LOGGED("1 0");
}

/**
 * Run the tests of the Navigation API.
 * @return (int)
 */
int main(void) {
    setup();
    t_link();
    t_places();
    t_failures();
    t_early();
    t_early_back();
    t_early_quick();
    t_circles();
    t_frame_goes();
    t_form();
    t_closed();
    t_no_trap();
    t_held();
    t_scrolled();
    t_gone();
    teardown();
    TEST_DONE();
}
