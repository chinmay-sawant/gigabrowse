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
 * Open a tab as tools do and attach to it.
 * @param context (const char*) or ""
 * @return (const char*) the session
 */
static const char* tab(const char* context) {
    const char* target =
        tool_text(tool_ask("", "Target.createTarget",
                           *context ? "{'url':'about:blank','browserContextId':'%s'}"
                                    : "{'url':'about:blank'%s}",
                           context),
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
    const char *a = tool_text(
                   tool_ask("", "Target.createBrowserContext", "{'disposeOnDetach':true}"),
                   "browserContextId"),
               *b = tool_text(
                   tool_ask("", "Target.createBrowserContext", "{'disposeOnDetach':true}"),
                   "browserContextId");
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
 * A context that asks for it takes any certificate of a server on this computer; no other context
 * does, and the usual one cannot ask.
 * @return (void)
 */
static void certificates(void) {
    begin(NULL);
    const char* usual = tab("");
    const char* one =
        tab(tool_text(tool_ask("", "Target.createBrowserContext", "{}"), "browserContextId"));
    const char* two =
        tab(tool_text(tool_ask("", "Target.createBrowserContext", "{}"), "browserContextId"));
    CHECK(has(tool_ask(usual, "Security.setIgnoreCertificateErrors", "{'ignore':true}"), "error"));
    CHECK(has(tool_ask(one, "Page.navigate", "{'url':'~self~/x'}"), "ERR_CERT_"));
    CHECK(!has(tool_ask(one, "Security.setIgnoreCertificateErrors", "{'ignore':true}"), "error"));
    CHECK(!has(tool_ask(one, "Page.navigate", "{'url':'~self~/x'}"), "errorText"));
    CHECK(has(tool_ask(two, "Page.navigate", "{'url':'~self~/x'}"), "ERR_CERT_"));
    CHECK(has(tool_ask(usual, "Page.navigate", "{'url':'~self~/x'}"), "ERR_CERT_"));
    CHECK(!has(tool_ask(one, "Security.setIgnoreCertificateErrors", "{'ignore':false}"), "error"));
    CHECK(has(tool_ask(one, "Page.navigate", "{'url':'~self~/y'}"), "ERR_CERT_"));
    tool_leave();
    browser_quit();
}

static const Case cases[] = {RUN("pages in renderers", sealed), RUN("mouse and keys", input),
                             RUN("contexts", contexts), RUN("certificates", certificates)};

SUITE_MAIN("automation", cases)
