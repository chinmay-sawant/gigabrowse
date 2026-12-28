#include "engine.h"
#include "os.h"
#include "../test.h"
#include "server.h"
#include "../scratch.h"
#include "sandbox.h"
#if defined(__APPLE__)
#define SANDBOXES true
#else
#define SANDBOXES false
#endif

#define ASKS                                                                                       \
    "const ask = (u, o) => fetch(u, o).then(() => 'ok', e => e.name); "                            \
    "const say = d => typeof postMessage == 'function' ? postMessage(d) : port.postMessage(d); "   \
    "let port; const work = async e => { const [u, how] = e.data; if (how == 'socket') { const s " \
    "= new WebSocket(u); s.onerror = () => say('error'); return } if (how == 'below') { const w "  \
    "= new Worker(u); w.onmessage = x => say(x.data); w.onerror = () => say('no worker'); "        \
    "w.postMessage([e.data[2], '']); return } if (how == 'blob') { const w = new Worker("          \
    "URL.createObjectURL(new Blob([`onmessage = e => fetch(e.data).then(() => postMessage('ok'"    \
    "), e => postMessage(e.name))`]))); w.onmessage = x => say(x.data); w.postMessage(u); return " \
    "} say(await ask(u, how ? {mode: how} : {})) }; onmessage = work; self.onconnect = e => { "    \
    "port = "                                                                                      \
    "e.ports[0]; port.onmessage = work }"

#define EVALS                                                                                      \
    "const all = []; let r; addEventListener('securitypolicyviolation', e => { all.push([e."       \
    "effectiveDirective, e.blockedURI, e.disposition].join()); if (all.length == 2) "              \
    "postMessage(r + ' ' + all.join(' ')) }); onmessage = () => { try { r = eval('1 + 1') } "      \
    "catch (e) { r = e.name } setTimeout('1') }"

#define READS                                                                                      \
    "let port, r; const say = d => port ? port.postMessage(d) : postMessage(d); const work = "     \
    "async () => { let n = 0; if (r) while (n < 64 << 20) n += (await r.read()).value.length; "    \
    "else { r = (await fetch('/endless')).body.getReader(); await r.read() } say(n ? 'more' : "    \
    "'one') }; onmessage = work; self.onconnect = e => { port = e.ports[0]; port.onmessage = "     \
    "work }"

#define LAB                                                                                        \
    "<title>-</title><body><script>let got = ''; const later = p => { got = ''; p.then(v => { "    \
    "got = String(v) }, e => { got = String(e) }); return 1 }; "                                   \
    "const once = (w, m) => new Promise(done => { w.onerror = () => done('no worker'); (w.port "   \
    "|| w).onmessage = e => done(e.data); (w.port || w).postMessage(m) }); "                       \
    "addEventListener('message', async e => { if (!e.data.run) return; let v; try { v = await "    \
    "eval(e.data.run) } catch (x) { v = x.name } e.source.postMessage({ran: String(v)}, '*') "     \
    "})</script>"
#define APART "Cross-Origin-Opener-Policy: same-origin\r\nCross-Origin-Embedder-Policy: "
#define FREE "Access-Control-Allow-Origin: *\r\n"
#define TELLS                                                                                      \
    "<script>const i = new Image; i.onload = () => parent.postMessage('yes', '*'); i.onerror = "   \
    "() => parent.postMessage('no', '*'); i.src = location.origin.replace('a.', 'b.') + "          \
    "'/pic'</script>"

static char to_far[64], to_far_head[128];

static const Route routes[] = {
    {"/lab", "text/html", LAB, 0, 0, NULL, 0},
    {"/closed", "text/html", LAB, 0, 0, "Content-Security-Policy: connect-src 'none'\r\n", 0},
    {"/apart", "text/html", LAB, 0, 0, APART "require-corp\r\n", 0},
    {"/tells", "text/html", TELLS, 0, 0, "Cross-Origin-Embedder-Policy: require-corp\r\n", 0},
    {"/pic", "image/svg+xml", "<svg xmlns='http://www.w3.org/2000/svg' width='9' height='9'/>", 0,
     0, NULL, 0},
    {"/endless", "text/plain", "@endless", 0, 0, NULL, 0},
    {"/reads.js", "text/javascript", READS, 0, 0, NULL, 0},
    {"/below.js", "text/javascript",
     "const w = new Worker('/reads.js'); onmessage = e => w.postMessage(1); w.onmessage = e => "
     "postMessage(e.data)",
     0, 0, NULL, 0},
    {"/free.js", "text/javascript", ASKS, 0, 0, NULL, 0},
    {"/tight.js", "text/javascript", ASKS, 0, 0, "Content-Security-Policy: connect-src 'self'\r\n",
     0},
    {"/told.js", "text/javascript", ASKS, 0, 0,
     "Content-Security-Policy-Report-Only: connect-src 'self'\r\n", 0},
    {"/careful.js", "text/javascript", ASKS, 0, 0, "Cross-Origin-Embedder-Policy: require-corp\r\n",
     0},
    {"/held", "text/plain", "@held", 0, 0, NULL, 0},
    {"/holds.js", "text/javascript",
     "globalThis.s = new WebSocket(location.origin.replace('http', 'ws') + '/held')", 0, 0, NULL,
     0},
    {"/middle.js", "text/javascript", "globalThis.w = new Worker('/holds.js')", 0, 0, NULL, 0},
    {"/hears.js", "text/javascript",
     "const all = []; addEventListener('securitypolicyviolation', e => { all.push([e.constructor."
     "name, e.effectiveDirective, new URL(e.blockedURI).pathname, e.disposition].join()); if "
     "(all.length == 3) postMessage(all.join(' ')) }); onmessage = e => { fetch(e.data).catch(() "
     "=> { new WebSocket(e.data.replace('http', 'ws')) }); fetch('/open') }",
     0, 0,
     "Content-Security-Policy: connect-src 'self'\r\nContent-Security-Policy-Report-Only: "
     "img-src 'none'; connect-src http:\r\n",
     0},
    {"/evals.js", "text/javascript", EVALS, 0, 0, "Content-Security-Policy: script-src 'self'\r\n",
     0},
    {"/hints.js", "text/javascript", EVALS, 0, 0,
     "Content-Security-Policy-Report-Only: script-src 'self'\r\n", 0},
    {"/signs.js", "text/javascript", "onmessage = () => postMessage(crossOriginEmbedderPolicy)", 0,
     0, "Cross-Origin-Embedder-Policy: credentialless\r\n", 0},
    {"/open", "text/plain", "x", 0, 0, FREE, 0},
    {"/given", "text/plain", "x", 0, 0, "Cross-Origin-Resource-Policy: cross-origin\r\n", 0},
    {"/away", "text/plain", "", 0, 302, to_far_head, 0},
    {"/cookies", "text/html", "@cookies", 0, 0, NULL, 0},
    {"/tellscookies", "text/html",
     "<script>fetch('/cookies').then(r => r.text()).then(t => parent.postMessage(t, '*'))</script>",
     0, 0, NULL, 0},
    {"/log", "text/html", "<body>in", 0, 0,
     "Set-Cookie: real=1; Max-Age=99999\r\nSet-Cookie: lax=1; SameSite=Lax\r\n", 0},
    {"/logs", "text/html", LAB, 0, 0, "Set-Cookie: bare=1; Max-Age=99999\r\n", 0},
    {"/sends", "text/html",
     LAB "<form action=/went target=there method=post><button style='position:fixed;left:0;top:0;"
         "width:100px;height:300px'>x</button></form><a href=/went target=_blank "
         "style='position:fixed;left:100px;top:0;width:100px;height:300px'>x</a>",
     0, 0, NULL, 0},
    {"/went", "text/html", "<body>there", 0, 0, NULL, 0},
    {.path = NULL}};

static Browser* B;
static bool apart_now;
static Page* opened[8];
static int nopened;
static _Atomic int sockets, by_user, by_script;

/**
 * Count what the tests look for in requests (srv_seen).
 * @param head (const char*)
 * @return (void)
 */
static void seen(const char* head) {
    sockets += strstr(head, "Upgrade: websocket") != NULL;
    if (strstr(head, " /went "))
        *(strstr(head, "\r\nSec-Fetch-User: ?1") ? &by_user : &by_script) += 1;
}

/**
 * Have pages live in processes of their own from the next browser on.
 * @param self (const char*) the path of this program: the one for the processes is above the tests
 * @return (bool) false: there is none on this system
 */
static bool go_apart(const char* self) {
    char path[700];
    snprintf(path, sizeof path, "%s", self);
    char* end = strstr(path, "tests/");
    if (!end || !SANDBOXES)
        return false;
    snprintf(end, sizeof path - (size_t)(end - path), "browser-child");
    sandbox_set_program(path);
    return apart_now = true;
}

/**
 * Start a browser.
 * @param dir (const char*) the profile, or NULL
 * @return (void)
 */
static void start(const char* dir) {
    B = browser_new(&(BrowserConfig){.profile_dir = dir, .insecure_test_mode = true});
    browser_use_processes(B, apart_now);
}

/**
 * PageHost.open: a tab of the same browser, kept in opened.
 * @param ud (void*)
 * @param url (Str)
 * @param target (Str)
 * @param foreground (bool)
 * @return (Page*)
 */
static Page* open_tab(void* ud, Str url, Str target, bool foreground) {
    UNUSED(ud);
    UNUSED(url);
    UNUSED(target);
    UNUSED(foreground);
    if (nopened == ARRAY_LEN(opened))
        return NULL;
    return opened[nopened++] = page_new(B, &(PageHost){.open = open_tab}, 400, 300, 1);
}

/**
 * Close the tabs that pages have opened.
 * @return (void)
 */
static void close_opened(void) {
    while (nopened)
        page_free(opened[--nopened]);
}

/**
 * Open a page of a host in a new tab, or in p, and let it load.
 * @param p (Page*) or NULL
 * @param host (const char*)
 * @param path (const char*)
 * @return (Page*)
 */
static Page* go(Page* p, const char* host, const char* path) {
    char url[256];
    if (!p)
        p = page_new(B, &(PageHost){.open = open_tab}, 400, 300, 1);
    snprintf(url, sizeof url, "http://%s:%d%s", host, srv_port, path);
    page_navigate(p, str_c(url));
    page_run(p, 5000);
    return p;
}

/**
 * Evaluate a script in a page and return the result as text; valid until the next call.
 * @param p (Page*)
 * @param js (const char*)
 * @return (Str)
 */
static Str ev(Page* p, const char* js) {
    static Buf b;
    b.n = 0;
    page_eval(p, str_c(js), &b);
    return buf_str(&b);
}

/**
 * Evaluate an expression, a promise, and return its value as text.
 * @param p (Page*)
 * @param promise (const char*)
 * @return (Str)
 */
static Str wait_for(Page* p, const char* promise) {
    Buf js = {0};
    buf_printf(&js, "later(%s)", promise);
    buf_putc(&js, 0);
    ev(p, js.p);
    buf_free(&js);
    for (f64 end = now_ms() + 10000; now_ms() < end && !ev(p, "got").n;)
        page_run(page_top(p), 50);
    return ev(p, "got");
}

/**
 * Let a page run for a while.
 * @param p (Page*)
 * @param ms (f64)
 * @return (void)
 */
static void idle(Page* p, f64 ms) {
    for (f64 end = now_ms() + ms; now_ms() < end; os_sleep(5))
        page_run(p, 5);
}

/**
 * Test that the network brings no more of an answer than its worker reads, goes on when that does,
 * and stops with the worker, however that ends.
 * @return (void)
 */
static void t_unread(void) {
    static const struct {
        const char *make, *end;
    } all[] = {{"new Worker('/reads.js')", "w.terminate()"},
               {"new Worker('/reads.js')", "location = '/lab?left'"},
               {"new Worker('/below.js')", "w.terminate()"},
               {"new SharedWorker('/reads.js')", "location = '/lab?gone'"}};

    enum { LITTLE = 40 << 20 };

    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        Page* p = go(NULL, "a.localhost", "/lab");
        char js[128];
        srv_poured = 0;
        snprintf(js, sizeof js, "globalThis.w = %s; 1", all[i].make);
        ev(p, js);
        CHECK_STR(wait_for(p, "once(w, 1)"), S("one"));
        idle(p, 500);
        CHECK(srv_poured < LITTLE);
        CHECK_STR(wait_for(p, "once(w, 1)"), S("more"));
        CHECK(srv_poured >= 64 << 20);
        idle(p, 300);
        CHECK(srv_poured < (64 << 20) + LITTLE);
        ev(p, all[i].end);
        for (f64 end = now_ms() + 5000; now_ms() < end && srv_pouring;)
            idle(p, 50);
        CHECK_STR(str_c(srv_pouring ? all[i].make : ""), S(""));
        CHECK_STR(str_c(srv_pouring ? all[i].end : ""), S(""));
        page_free(p);
    }
    Page* p = go(NULL, "a.localhost", "/lab");
    ev(p, "for (let i = 0; i < 4; i++) new Worker('/reads.js').postMessage(1); 1");
    idle(p, 100);
    page_free(p);
}

/**
 * Test that a worker is held to the policies of its own server, in all it asks for, and to those of
 * its page only without a server.
 * @return (void)
 */
static void t_policies(void) {
    static const struct {
        const char *page, *worker, *ask, *want;
    } all[] = {{"/lab", "new Worker('/free.js')", "far", "ok"},
               {"/lab", "new Worker('/tight.js')", "far", "TypeError"},
               {"/lab", "new Worker('/tight.js')", "'/open', ''", "ok"},
               {"/lab", "new Worker('/tight.js')", "'/away', ''", "TypeError"},
               {"/lab", "new Worker('/told.js')", "far", "ok"},
               {"/lab", "new Worker('/tight.js', {type: 'module'})", "far", "TypeError"},
               {"/lab", "new SharedWorker('/tight.js')", "far", "TypeError"},
               {"/lab", "new SharedWorker('/free.js')", "far", "ok"},
               {"/lab", "new Worker('/tight.js')", "far[0], 'blob'", "TypeError"},
               {"/lab", "new Worker('/tight.js')", "'/free.js', 'below', far[0]", "ok"},
               {"/lab", "new Worker('/free.js')", "'/tight.js', 'below', far[0]", "TypeError"},
               {"/closed", "new Worker('/free.js')", "far", "ok"},
               {"/closed",
                "new Worker(URL.createObjectURL(new Blob(['onmessage = e => "
                "fetch(e.data[0]).then(() => postMessage(\"ok\"), e => postMessage(e.name))'])))",
                "far", "TypeError"},
               {"/apart", "new Worker('/free.js')", "far", "no worker"},
               {"/apart", "new Worker('/careful.js')", "'/free.js', 'below', far[0]", "no worker"},
               {"/apart", "new Worker('/careful.js')", "far[0].replace('/open', '/pic'), 'no-cors'",
                "TypeError"},
               {"/apart", "new Worker('/careful.js')",
                "far[0].replace('/open', '/given'), 'no-cors'", "ok"},
               {"/lab", "new Worker('/careful.js')", "far[0].replace('/open', '/pic'), 'no-cors'",
                "TypeError"}};

    Page* p = NULL;
    char js[600];
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        p             = go(p, "a.localhost", all[i].page);
        const Str ask = str_c(all[i].ask);
        snprintf(js, sizeof js, "((far) => once(%s, [%s]))(['%s', ''])", all[i].worker,
                 str_eq(ask, S("far")) ? "...far" : all[i].ask, to_far);
        CHECK_STR(wait_for(p, js), str_c(all[i].want));
    }
    static const char* const doors[] = {"/tight.js", "/free.js"};
    for (int i = 0; i < 2; i++) {
        go(p, "a.localhost", "/lab");
        const int before = sockets;
        snprintf(js, sizeof js, "once(new Worker('%s'), ['ws://b.localhost:%d/x', 'socket'])",
                 doors[i], srv_port);
        CHECK_STR(wait_for(p, js), S("error"));
        CHECK(sockets - before == i);
    }
    page_free(p);
}

/**
 * Test that a worker hears what its own policies refuse or only report, and that a document and a
 * worker can read how careful they are about what others give.
 * @return (void)
 */
static void t_told(void) {
    Page* p = go(NULL, "a.localhost", "/lab");
    char js[300];
    snprintf(js, sizeof js, "once(new Worker('/hears.js'), '%s')", to_far);
    CHECK_STR(wait_for(p, js), S("SecurityPolicyViolationEvent,connect-src,/open,enforce "
                                 "SecurityPolicyViolationEvent,connect-src,/open,enforce "
                                 "SecurityPolicyViolationEvent,connect-src,/open,report"));
    CHECK_STR(wait_for(p, "once(new Worker('/evals.js'), 1)"),
              S("EvalError script-src,eval,enforce script-src,eval,enforce"));
    CHECK_STR(wait_for(p, "once(new Worker('/hints.js'), 1)"),
              S("2 script-src,eval,report script-src,eval,report"));
    CHECK_STR(ev(p, "crossOriginEmbedderPolicy"), S("unsafe-none"));
    CHECK_STR(wait_for(p, "once(new Worker('/signs.js'), 1)"), S("credentialless"));
    go(p, "a.localhost", "/apart");
    CHECK_STR(ev(p, "crossOriginEmbedderPolicy"), S("require-corp"));
    page_free(p);
}

/**
 * Run a page until the server holds so many sockets, or for five seconds.
 * @param p (Page*)
 * @param n (int)
 * @return (bool)
 */
static bool held(Page* p, int n) {
    for (f64 end = now_ms() + 5000; now_ms() < end && srv_held != n;)
        idle(p, 20);
    return srv_held == n;
}

/**
 * Test that the socket of a worker closes with it, and with the worker that made it.
 * @return (void)
 */
static void t_held(void) {
    static const char* const made[] = {"/holds.js", "/middle.js"};
    Page* p                         = go(NULL, "a.localhost", "/lab");
    char js[80];
    for (size_t i = 0; i < ARRAY_LEN(made); i++) {
        snprintf(js, sizeof js, "globalThis.w = new Worker('%s'); 1", made[i]);
        ev(p, js);
        CHECK(held(p, 1));
        ev(p, "w.terminate()");
        CHECK(held(p, 0));
    }
    page_free(p);
}

/**
 * Click at a place of a page.
 * @param p (Page*)
 * @param x (f32)
 * @return (void)
 */
static void click(Page* p, f32 x) {
    MouseInfo m = {.x = x, .y = 150, .detail = 1};
    page_mouse_move(p, &m);
    page_mouse_button(p, &m, true);
    page_mouse_button(p, &m, false);
}

/**
 * Test that a page is only held to be careful, and only gets shared memory, where all around it
 * came securely, and that a window does not keep what its next document did not ask for.
 * @return (void)
 */
static void t_apart(void) {
    static const char* const around[][2] = {{"a.localhost", "no"}, {"web-platform.test", "yes"}};
    Page* p                              = NULL;
    char js[400];
    for (size_t i = 0; i < ARRAY_LEN(around); i++) {
        p = go(p, around[i][0], "/lab");
        snprintf(js, sizeof js,
                 "new Promise(done => { onmessage = e => done(e.data); const f = "
                 "document.createElement('iframe'); f.src = 'http://a.localhost:%d/tells'; "
                 "document.body.append(f) })",
                 srv_port);
        CHECK_STR(wait_for(p, js), str_c(around[i][1]));
    }
    static const char* const told      = "typeof SharedArrayBuffer + crossOriginIsolated";
    static const char* const next[][2] = {
        {"about:blank", "functiontrue"}, {"/apart", "functiontrue"}, {"/lab", "undefinedfalse"}};
    for (size_t i = 0; i < ARRAY_LEN(next); i++) {
        go(p, "a.localhost", "/apart");
        snprintf(js, sizeof js, "window.w = open('%s'); 1", next[i][0]);
        click(p, 300);
        ev(p, js);
        CHECK(nopened == 1);
        page_run(opened[0], 5000);
        CHECK_STR(ev(opened[0], told), str_c(next[i][1]));
        close_opened();
    }
    go(p, "a.localhost", "/lab");
    click(p, 300);
    ev(p, "window.w = open('/apart'); 1");
    page_run(opened[0], 5000);
    CHECK_STR(ev(p, told), S("undefinedfalse"));
    CHECK_STR(ev(opened[0], told), S("functiontrue"));
    close_opened();
    page_free(p);
}

/**
 * Have a new frame at a path of a host run a script, and return what it gives.
 * @param p (Page*)
 * @param bare (bool)
 * @param host (const char*)
 * @param js (const char*) an expression without double quotes, perhaps a promise
 * @return (Str) "none" when there is no document of ours in the frame
 */
static Str in_frame(Page* p, bool bare, const char* host, const char* js) {
    Buf all = {0};
    buf_printf(&all,
               "new Promise(done => { onmessage = e => done(e.data.ran); const f = "
               "document.createElement('iframe'); f.credentialless = %s; f.onload = () => { "
               "f.contentWindow.postMessage({run: \"%s\"}, '*'); setTimeout(done, 700, 'none') }; "
               "f.src = 'http://%s:%d/%s'; document.body.append(f) })",
               bare ? "true" : "false", js, host, srv_port, bare ? "logs" : "lab");
    buf_putc(&all, 0);
    const Str got = wait_for(p, all.p);
    buf_free(&all);
    return got;
}

/**
 * Test <iframe credentialless>: a careful page may have any, as they bring nothing that is the
 * user's, find nothing of it, get no shared memory, lead nowhere and leave nothing.
 * @return (void)
 */
static void t_bare(void) {
    static const char* const hosts[] = {"a.localhost", "b.localhost"};
    static const char* const fetched = "fetch('/cookies').then(r => r.text())";
    ScratchPath dir;
    CHECK(scratch_new(dir, "worker_test"));
    start(dir);
    Page* p = go(NULL, "b.localhost", "/log");
    go(p, "a.localhost", "/log");
    ev(p, "localStorage.real = 'real'; 1");
    go(p, "a.localhost", "/apart");
    for (size_t i = 0; i < ARRAY_LEN(hosts); i++) {
        CHECK_STR(in_frame(p, false, hosts[i], "1"), S("none"));
        CHECK_STR(in_frame(p, true, hosts[i],
                           "[credentialless, document.cookie, localStorage.real, typeof "
                           "SharedArrayBuffer, crossOriginIsolated].join()"),
                  S("true,bare=1,,undefined,false"));
        CHECK_STR(in_frame(p, true, hosts[i],
                           "(document.cookie = 'own=1; max-age=9999', localStorage.bare = "
                           "'bareword', fetch('/cookies').then(r => r.text()))"),
                  S("bare=1; own=1"));
        CHECK_STR(in_frame(p, true, hosts[i], fetched), S("bare=1; own=1"));
        CHECK_STR(in_frame(p, true, hosts[i],
                           "new Promise(done => { onmessage = e => done(e.data); const f = "
                           "document.createElement('iframe'); f.src = '/tellscookies'; "
                           "document.body.append(f) })"),
                  S("bare=1; own=1"));
    }
    CHECK_STR(ev(p, "document.cookie + localStorage.bare"), S("real=1; lax=1undefined"));
    CHECK_STR(wait_for(p, fetched), S("real=1; lax=1"));
    go(p, "a.localhost", "/apart");
    CHECK_STR(in_frame(p, true, "a.localhost", "document.cookie + localStorage.bare"),
              S("bare=1undefined"));
    click(p, 300);
    ev(p, "new Promise(() => { const f = document.createElement('iframe'); f.credentialless = "
          "true; f.src = '/lab'; f.onload = () => { got = 'loaded' }; got = ''; "
          "document.body.append(f); globalThis.f = f }); 1");
    page_run(p, 1000);
    CHECK_STR(ev(p, "String(f.contentWindow.open('/lab'))"), S("null"));
    close_opened();
    page_free(p);
    browser_free(B);
    Buf kept = {0};
    char path[sizeof(ScratchPath) + 16];
    snprintf(path, sizeof path, "%s/cookies", dir);
    CHECK(file_read(path, &kept));
    CHECK(str_find(buf_str(&kept), S("real")) >= 0);
    CHECK(str_find(buf_str(&kept), S("bare")) < 0 && str_find(buf_str(&kept), S("own")) < 0);
    buf_free(&kept);
    CHECK(file_remove_all(dir));
}

/**
 * Run the opened tabs until requests for /went have come.
 * @param p (Page*)
 * @param user (int) with Sec-Fetch-User
 * @param script (int) without
 * @return (void)
 */
static void went(Page* p, int user, int script) {
    for (f64 end = now_ms() + 5000; now_ms() < end && by_user + by_script < user + script;) {
        page_run(p, 20);
        for (int i = 0; i < nopened; i++)
            page_run(opened[i], 20);
    }
    char is[40], want[40];
    snprintf(is, sizeof is, "%d by the user, %d by script", by_user, by_script);
    snprintf(want, sizeof want, "%d by the user, %d by script", user, script);
    CHECK_STR(str_c(is), str_c(want));
    by_user = by_script = 0;
}

/**
 * Test who is said to have sent a page elsewhere: the user, until a window was opened for the
 * click.
 * @return (void)
 */
static void t_sent(void) {
    static const char* const send = "document.forms[0].submit(); 1";
    Page* p                       = go(NULL, "a.localhost", "/sends");
    click(p, 300);
    ev(p, "window.w = open('about:blank', 'there'); 1");
    ev(p, send);
    went(p, 0, 1);
    click(p, 50);
    went(p, 1, 0);
    ev(p, "open('about:blank', 'other'); 1");
    ev(p, send);
    went(p, 0, 1);
    click(p, 300);
    ev(p, "window.w = open('about:blank', 'third'); document.forms[0].target = 'third'; 1");
    ev(p, send);
    went(p, 0, 1);
    click(p, 150);
    went(p, 1, 0);
    click(p, 50);
    went(p, 1, 0);
    click(p, 300);
    ev(p, "window.w = open('about:blank', 'fourth'); w.location = '/went'; 1");
    went(p, 0, 1);
    page_free(p);
    close_opened();
}

/**
 * Test workers, bare frames and what is said of clicks, with pages here and in processes.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    UNUSED(argc);
    alarm(240);
    srv_seen = seen;
    srv_start(routes);
    snprintf(to_far, sizeof to_far, "http://b.localhost:%d/open", srv_port);
    snprintf(to_far_head, sizeof to_far_head, FREE "Location: %s\r\n", to_far);
    do {
        start(NULL);
        t_unread();
        t_policies();
        t_told();
        t_held();
        t_apart();
        t_sent();
        browser_free(B);
        t_bare();
    } while (!apart_now && go_apart(argv[0]));
    TEST_DONE();
}
