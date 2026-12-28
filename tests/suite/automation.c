#include "../../src/shell/shell.h"
#include "kit/kit.h"

/**
 * Start a browser that lets tools in, and connect.
 * @param env (const char*) NAME=VALUE or NULL
 * @return (void)
 */
static void begin(const char* env) {
    browser_quit();
    browser_start((Start){.option = "--remote-debugging-port=0", .env = env});
    tool_connect();
    spoil();
}

/**
 * Make a context.
 * @param asks (const char*) JSON of what it is to be like
 * @return (const char*) its id
 */
static const char* context(const char* asks) {
    return tool_text(tool_ask("", "Target.createBrowserContext", "%s", asks), "browserContextId");
}

/**
 * Open a tab as tools do and attach to it.
 * @param in (const char*) a context or ""
 * @return (const char*) the session
 */
static const char* tab(const char* in) {
    const char* target = tool_text(
        tool_ask("", "Target.createTarget",
                 *in ? "{'url':'about:blank','browserContextId':'%s'}" : "{'url':'about:blank'%s}",
                 in),
        "targetId");
    return tool_text(
        tool_ask("", "Target.attachToTarget", "{'targetId':'%s','flatten':true}", target),
        "sessionId");
}

/**
 * Send a tab to an address and wait until it has loaded.
 * @param s (const char*)
 * @param url (const char*)
 * @return (void)
 */
static void visit(const char* s, const char* url) {
    tool_ask(s, "Page.enable", "{}");
    tool_forget();
    CHECK(!has(tool_ask(s, "Page.navigate", "{'url':'%s'}", url), "errorText"));
    tool_heard("Page.loadEventFired");
}

/**
 * Run code in a tab and check what it gives.
 * @param s (const char*)
 * @param code (const char*) without quotes of the second kind
 * @param want (const char*) JSON of the value
 * @return (void)
 */
static void value(const char* s, const char* code, const char* want) {
    const char* got =
        tool_ask(s, "Runtime.evaluate",
                 "{'expression':'%s','returnByValue':true,'awaitPromise':true}", code);
    if (!has(got, text("\"value\":%s", want)))
        fail("%s gives %.300s, not %s", code, got, want);
}

/**
 * The page of a website stays in its renderer while a tool reads it, runs code, looks at nodes and
 * takes a picture; on the way to another site nothing of that is lost.
 * @return (void)
 */
static void sealed(void) {
    begin("BROWSER_PROCESSES=1");
    const char* s = tab("");
    serve("/one", "text/html",
          "<title>one</title><p id=p class=x>first</p><script>console.log('hi', 7)</script>");
    serve("/two", "text/html", "<title>two</title><p id=p>second");
    tool_ask(s, "Runtime.enable", "{}");
    tool_ask(s, "Page.addScriptToEvaluateOnNewDocument", "{'source':'window.first = 1'}");
    tool_ask(s, "Runtime.addBinding", "{'name':'ring'}");
    visit(s, "~a~/one");
    tool_heard("Runtime.consoleAPICalled");
    const long one = process_of(1);
    CHECK(one > 1);
    value(s, "document.title + first", "\"one1\"");
    value(s, "new Promise(f => setTimeout(() => f(p.textContent), 20))", "\"first\"");
    value(s, "navigator.webdriver", "true");
    const char* root = tool_ask(s, "DOM.getDocument", "{'depth':-1}");
    CHECK(has(root, "\"class\",\"x\"") && has(root, "first"));
    tool_ask(s, "Runtime.evaluate", "{'expression':'ring(String(1 + 1))'}");
    CHECK(has(tool_heard("Runtime.bindingCalled"), "\"payload\":\"2\""));
    CHECK(has(tool_ask(s, "Page.captureScreenshot", "{}"), "\"data\":\"iVBOR"));
    visit(s, "~b~/two");
    const long two = process_of(1);
    CHECK(two > 1 && two != one);
    value(s, "document.title + first", "\"two1\"");
    value(s, "typeof ring", "\"function\"");
}

/**
 * The mouse and the keys of a tool reach a page in a renderer, and are answered after it had them.
 * @return (void)
 */
static void input(void) {
    begin("BROWSER_PROCESSES=1");
    const char* s = tab("");
    serve("/i", "text/html",
          "<style>*{margin:0}</style><button style='width:200px;height:100px' "
          "onclick='this.textContent = event.detail + String(event.isTrusted)'>b</button>"
          "<input id=i style='position:absolute;left:0;top:200px;width:200px;height:50px'>");
    visit(s, "~a~/i");
    for (int i = 0; i < 2; i++)
        tool_ask(s, "Input.dispatchMouseEvent",
                 "{'type':'%s','x':50,'y':50,'button':'left','clickCount':1}",
                 i ? "mouseReleased" : "mousePressed");
    value(s, "document.querySelector(String.fromCharCode(98,117,116,116,111,110)).textContent",
          "\"1true\"");
    value(s, "i.focus(), 1", "1");
    tool_ask(s, "Input.insertText", "{'text':'abc'}");
    value(s, "i.value", "\"abc\"");
}

/**
 * Contexts have cookies, storage and permissions of their own and are gone when they are thrown
 * away, or their tool is; nothing of them is on the disk.
 * @return (void)
 */
static void contexts(void) {
    begin(NULL);
    serve("/c", "text/html", "<title>quokka</title>");
    const char *a = context("{'disposeOnDetach':true}"), *b = context("{'disposeOnDetach':true}");
    const char *in_a = tab(a), *in_b = tab(b), *usual = tab("");
    visit(in_a, "~a~/c");
    visit(in_b, "~a~/c");
    visit(usual, "~a~/c");
    value(in_a, "document.cookie = String(77), localStorage.wombat = 1, document.cookie", "\"77\"");
    value(in_b, "document.cookie + localStorage.length", "\"0\"");
    value(usual, "document.cookie + localStorage.length", "\"0\"");
    const char* list = tool_ask("", "Target.getBrowserContexts", "{}");
    CHECK(has(list, a) && has(list, b));
    CHECK(has(tool_ask("", "Storage.getCookies", "{'browserContextId':'%s'}", a),
              "\"value\":\"77\""));
    CHECK(!has(tool_ask("", "Storage.getCookies", "{'browserContextId':'%s'}", b), "77"));
    tool_ask("", "Browser.grantPermissions",
             "{'browserContextId':'%s','permissions':['notifications']}", b);
    value(in_b, "Notification.permission", "\"granted\"");
    value(in_a, "Notification.permission", "\"default\"");
    CHECK(!has(tool_ask("", "Target.disposeBrowserContext", "{'browserContextId':'%s'}", a),
               "error"));
    CHECK(!has(tool_ask("", "Target.getBrowserContexts", "{}"), a));
    CHECK(
        has(tool_ask("", "Target.createTarget", "{'url':'about:blank','browserContextId':'%s'}", a),
            "error"));
    tool_leave();
    tool_connect();
    CHECK(!has(tool_ask("", "Target.getBrowserContexts", "{}"), b));
    tool_leave();
    browser_quit();
    Buf history = {0};
    file_read(text("~dir~/profile/history"), &history);
    buf_putc(&history, 0);
    CHECK(count_of(history.p, "quokka") <= 1);
    buf_free(&history);
}

/**
 * The way back leads to each place that a script adds, and a drag of a tool enters an element once.
 * @return (void)
 */
static void journeys(void) {
    begin(NULL);
    serve("/j", "text/html",
          "<title>j</title><div id=a draggable=true style=height:50px>a</div><div id=b "
          "style=height:50px>b</div><script>log = []; a.ondragstart = e => "
          "e.dataTransfer.setData('text', 'x'); b.ondragenter = b.ondragover = b.ondrop = e => { "
          "e.preventDefault(); log.push(e.type.slice(4)) }</script>");
    const char* s = tab(context("{}"));
    visit(s, "~a~/j");
    value(s, "history.pushState(1, 0, 1), history.pushState(2, 0, 2), location.pathname", "\"/2\"");
    CHECK(has(tool_ask(s, "Page.getNavigationHistory", "{}"), "/1\""));
    value(s, "new Promise(r => { onpopstate = () => r(location.pathname); history.back() })",
          "\"/1\"");
    tool_ask(s, "Input.setInterceptDrags", "{'enabled':true}");
    tool_ask(s, "Input.dispatchMouseEvent", "{'type':'mouseMoved','x':20,'y':20}");
    tool_ask(s, "Input.dispatchMouseEvent",
             "{'type':'mousePressed','x':20,'y':20,'button':'left','clickCount':1}");
    tool_ask(s, "Input.dispatchMouseEvent",
             "{'type':'mouseMoved','x':20,'y':80,'button':'left','buttons':1}");
    const char* const steps[] = {"dragEnter", "dragOver", "drop"};
    for (size_t i = 0; i < ARRAY_LEN(steps); i++)
        tool_ask(s, "Input.dispatchDragEvent",
                 "{'type':'%s','x':20,'y':80,'data':{'items':[],'dragOperationsMask':1}}",
                 steps[i]);
    value(s, "log.join()", "\"enter,over,over,\"");
    tool_leave();
    browser_quit();
}

/**
 * Only the requests of a context that names a proxy go through it.
 * @return (void)
 */
static void through_proxy(void) {
    begin(NULL);
    proxy_does(PROXY_CARRIES);
    serve("/p", "text/html", "<title>p</title>");
    const char* one = tab(context(text("{'proxyServer':'localhost:%d',"
                                       "'proxyBypassList':'<-loopback>'}",
                                       proxy_port())));
    const int made  = proxy_made();
    visit(one, "http://site.t.example:~port~/p");
    value(one, "document.title", "\"p\"");
    CHECK(proxy_made() > made && has(proxy_asked_for(), "site.t.example:"));
    const char* two = tab(context("{}"));
    CHECK(has(tool_ask(two, "Page.navigate", "{'url':'http://site.t.example:~port~/p'}"),
              "errorText"));
    CHECK(has(tool_ask("", "Target.createBrowserContext", "{'proxyServer':'ftp://x'}"), "error"));
    CHECK(has(tool_ask("", "Target.createBrowserContext",
                       "{'proxyServer':'localhost:1','proxyBypassList':'10.0.0.0/8'}"),
              "error"));
    tool_leave();
    browser_quit();
}

/**
 * A context that asks for it takes any certificate of a server on this computer; no other context
 * does, and the usual one cannot ask.
 * @return (void)
 */
static void certificates(void) {
    begin(NULL);
    const char* usual = tab("");
    const char* one   = tab(context("{}"));
    const char* two   = tab(context("{}"));
    CHECK(has(tool_ask(usual, "Security.setIgnoreCertificateErrors", "{'ignore':true}"), "error"));
    CHECK(has(tool_ask(one, "Page.navigate", "{'url':'~self~/x'}"), "ERR_CERT_"));
    CHECK(!has(tool_ask(one, "Security.setIgnoreCertificateErrors", "{'ignore':true}"), "error"));
    CHECK(!has(tool_ask(one, "Page.navigate", "{'url':'~self~/x'}"), "errorText"));
    CHECK(has(tool_ask(two, "Page.navigate", "{'url':'~self~/x'}"), "ERR_CERT_"));
    CHECK(has(tool_ask(usual, "Page.navigate", "{'url':'~self~/x'}"), "ERR_CERT_"));
    CHECK(!has(tool_ask(one, "Security.setIgnoreCertificateErrors", "{'ignore':false}"), "error"));
    CHECK(has(tool_ask(one, "Page.navigate", "{'url':'~self~/y'}"), "ERR_CERT_"));
    CHECK(!has(tool_ask("", "Security.setIgnoreCertificateErrors", "{'ignore':true}"), "error"));
    const char* three = tab(context("{}"));
    CHECK(!has(tool_ask(three, "Page.navigate", "{'url':'~self~/x'}"), "errorText"));
    CHECK(has(tool_ask(two, "Page.navigate", "{'url':'~self~/z'}"), "ERR_CERT_"));
    CHECK(has(tool_ask(usual, "Page.navigate", "{'url':'~self~/z'}"), "ERR_CERT_"));
    tool_leave();
    browser_quit();
}

/**
 * Have a tab load a page by the proxy, up to where that asks who it is.
 * @param s (const char*)
 * @return (int) the number of the message
 */
static int ask_proxy(const char* s) {
    tool_ask(s, "Fetch.enable", "{'handleAuthRequests':true}");
    tool_forget();
    const int sent = tool_send(s, "Page.navigate", "{'url':'http://site.t.example:~port~/p'}");
    tool_ask(s, "Fetch.continueRequest", "{'requestId':'%s'}",
             tool_text(tool_heard("Fetch.requestPaused"), "requestId"));
    return sent;
}

/**
 * A tool tells the proxy of a context who it is, and without a login the page fails.
 * @return (void)
 */
static void proxy_login(void) {
    begin(NULL);
    proxy_does(PROXY_WANTS_NAME);
    serve("/p", "text/html", "<title>p</title>");
    const char* one = tab(context(text("{'proxyServer':'localhost:%d'}", proxy_port())));
    const int made  = proxy_made();
    int sent        = ask_proxy(one);
    for (int i = 0; i < 2; i++) {
        const char* asks = tool_heard("Fetch.authRequired");
        CHECK(has(asks, "\"Proxy\"") && proxy_made() == made);
        tool_forget();
        tool_ask(one, "Fetch.continueWithAuth",
                 "{'requestId':'%s','authChallengeResponse':{'response':'ProvideCredentials',"
                 "'username':'me','password':'%s'}}",
                 tool_text(asks, "requestId"), i ? "a b:c" : "wrong");
    }
    CHECK(!has(tool_answer(sent), "errorText"));
    value(one, "document.title", "\"p\"");
    CHECK(proxy_made() > made);
    const char* two = tab(context(text("{'proxyServer':'localhost:%d'}", proxy_port())));
    sent            = ask_proxy(two);
    tool_ask(two, "Fetch.continueWithAuth",
             "{'requestId':'%s','authChallengeResponse':{'response':'CancelAuth'}}",
             tool_text(tool_heard("Fetch.authRequired"), "requestId"));
    CHECK(has(tool_answer(sent), "ERR_PROXY_CONNECTION_FAILED"));
    CHECK(!has(ask("state"), "ask login"));
    tool_leave();
    proxy_does(PROXY_CARRIES);
    browser_quit();
}

static const Case cases[] = {RUN("pages in renderers", sealed),   RUN("mouse and keys", input),
                             RUN("contexts", contexts),           RUN("certificates", certificates),
                             RUN("journeys", journeys),           RUN("a proxy", through_proxy),
                             RUN("login of a proxy", proxy_login)};

SUITE_MAIN("automation", cases)
