#include "engine.h"
#include "../scratch.h"
#include "../test.h"
#include "sandbox.h"
#if defined(__APPLE__)
#define SANDBOXES true
#else
#define SANDBOXES false
#endif
#include "server.h"
#include <stdatomic.h>

static const char worker[] =
    "importScripts('/app/lib.js');\n"
    "oninstall = e => e.waitUntil(caches.open('v1').then(c => c.addAll(['/app/offline', "
    "'/app/work.js', '/app/lib.js', '/app/data'])).then(() => skipWaiting()));\n"
    "onactivate = e => e.waitUntil(clients.claim());\n"
    "const chunks = (n, size) => new ReadableStream({ async pull(c) { if (!n--) return c.close(); "
    "await new Promise(r => setTimeout(r, size > 9 ? 0 : 20)); "
    "c.enqueue(new Uint8Array(size).fill(65)) } });\n"
    "const pages = { made: () => new Response('made up', { status: 201, headers: { 'X-By': 'sw' } "
    "}), stream: () => new Response(chunks(3, 2)), big: () => new Response(chunks(40, 262144)), "
    "thru: e => fetch(e.request), info: async e => Response.json({ mode: e.request.mode, dest: "
    "e.request.destination, method: e.request.method, body: await e.request.text(), x: "
    "e.request.headers.get('x-one'), client: !!e.clientId, lib: typeof lib }), reject: () => "
    "Promise.reject(new Error('no')), wrong: () => 1, redirect: () => "
    "Response.redirect('/app/made'), page: () => new Response('<title>from worker</title>', { "
    "headers: { 'Content-Type': 'text/html' } }), other: () => fetch(new Request(far, { mode: "
    "'no-cors' })), hang: () => { while (true); }, broken: () => new Response(new "
    "ReadableStream({ start(c) { c.enqueue(new Uint8Array(3)); c.error(new Error('x')) } })) };\n"
    "onfetch = e => { const n = new URL(e.request.url).pathname.split('/').pop(); if (pages[n]) "
    "e.respondWith(pages[n](e)); else if (n == 'data' || /js$/.test(n) && n != 'sw.js') "
    "e.respondWith(caches.match(e.request).then(r => r || fetch(e.request))); "
    "else if (e.request.mode == 'navigate' && n != 'plain') e.respondWith(fetch(e.request)"
    ".catch(() => caches.match('/app/offline'))) };\n"
    "let far;\n"
    "onmessage = async e => { if (e.data.far) far = e.data.far; if (e.data.port) "
    "e.data.port.postMessage('through ' + e.data.x); else e.source.postMessage({ echo: e.data, "
    "all: (await clients.matchAll()).length, url: e.source.url.split('/').pop(), scope: "
    "registration.scope.split('/').slice(3).join('/'), state: registration.active.state, here: "
    "[typeof XMLHttpRequest, typeof Worker, typeof window, typeof caches, self instanceof "
    "ServiceWorkerGlobalScope].join() }) };\n";

static Route routes[] = {
    {"/app/", "text/html", "<title>home</title><p>online page", 0, 0, NULL, 0},
    {"/app/sw.js", "text/javascript", worker, 0, 0, NULL, 0},
    {"/app/lib.js", "text/javascript", "var lib = 1;", 0, 0, NULL, 0},
    {"/app/bad.js", "text/javascript", "throw new Error('bad')", 0, 0, NULL, 0},
    {"/app/syntax.js", "text/javascript", "this is no script", 0, 0, NULL, 0},
    {"/app/refuses.js", "text/javascript", "oninstall = e => e.waitUntil(Promise.reject(1))", 0, 0,
     NULL, 0},
    {"/app/slow.js", "text/javascript",
     "onactivate = e => e.waitUntil(new Promise(() => 0)); onfetch = e => 0", 0, 0, NULL, 0},
    {"/app/slow/page", "text/html", "<title>slow</title>", 0, 0, NULL, 0},
    {"/app/type.js", "text/plain", "", 0, 0, NULL, 0},
    {"/app/offline", "text/html", "<title>offline page</title>", 0, 0, NULL, 0},
    {"/app/data", "text/plain", "kept data", 0, 0, NULL, 0},
    {"/app/plain", "text/html", "<title>plain</title>", 0, 0, NULL, 0},
    {"/app/thru", "text/plain", "from the network", 0, 0, "X-From: net\r\n", 0},
    {"/wide.js", "text/javascript", "onfetch = e => 0", 0, 0, "Service-Worker-Allowed: /\r\n", 0},
    {"/app/wide.js", "text/javascript", "onfetch = e => 0", 0, 0, "Service-Worker-Allowed: /\r\n",
     0},
    {"/app/turn.js", "text/javascript", "onfetch = e => 0", 0, 0, NULL, 0},
    {"/app/work.js", "text/javascript",
     "onmessage = async () => { importScripts('/app/lib.js'); "
     "postMessage((await (await fetch('/app/made')).text()) + lib) }",
     0, 0, NULL, 0},
    {"/far", "text/plain", "hidden text", 0, 0, NULL, 0},
    {"/outer", "text/html",
     "<title>outer</title><iframe src='http://localhost:@/app/plain'></iframe>", 0, 0, NULL, 0},
    {.path = NULL},
};

static Browser* b;
static bool told;
static atomic_bool warned;

/**
 * PageHost.console: print it when a check has failed.
 * @param ud (void*)
 * @param level (int)
 * @param text (Str)
 * @param file (Str)
 * @param line (int)
 * @return (void)
 */
static void say(void* ud, int level, Str text, Str file, int line) {
    if (told)
        fprintf(stderr, "  console: " STR_FMT "\n", STR_ARG(text));
}

/**
 * Go to an address of the server and wait until the page is there.
 * @param p (Page*)
 * @param host (const char*)
 * @param path (const char*)
 * @return (void)
 */
static void go(Page* p, const char* host, const char* path) {
    Buf u = {0};
    buf_printf(&u, "http://%s:%d%s", host, srv_port, path);
    page_navigate(p, buf_str(&u));
    CHECK(page_run(p, 8000));
    buf_free(&u);
}

/**
 * Open a tab.
 * @param host (const char*)
 * @param path (const char*)
 * @return (Page*)
 */
static Page* open_tab(const char* host, const char* path) {
    Page* p = page_new(b, &(PageHost){.console = say}, 800, 600, 1);
    go(p, host, path);
    return p;
}

/**
 * NetGuard: warn of every document while the test says so.
 * @param url (Str)
 * @param top (bool)
 * @param why (Buf*)
 * @return (bool)
 */
static bool guard(Str url, bool top, Buf* why) {
    buf_puts(why, S("test"));
    return warned;
}

static bool apart_now;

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
 * @param apart (bool)
 * @return (void)
 */
static void start(const char* dir, bool apart) {
    b = browser_new(
        &(BrowserConfig){.profile_dir = dir, .insecure_test_mode = true, .apart = apart});
    net_set_guard(browser_net(b), guard);
    browser_use_processes(b, apart_now);
}

/**
 * Run an async function body and compare what it returns, as text, within ten seconds.
 * @param p (Page*)
 * @param line (int)
 * @param body (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void gives(Page* p, int line, const char* body, const char* want) {
    Buf run = {0}, got = {0};
    static int turn;
    turn++;
    buf_printf(&run,
               "window.out%d = undefined; (async () => { %s })().then(v => out%d = String(v), e => "
               "out%d = e.name + ': ' + e.message); 0",
               turn, body, turn, turn);
    page_eval(p, buf_str(&run), &got);
    f64 end = now_ms() + 15000;
    do {
        page_step(p, 20);
        os_sleep(1);
        run.n = got.n = 0;
        buf_printf(&run, "window.out%d === undefined ? '...' : out%d", turn, turn);
        page_eval(p, buf_str(&run), &got);
    } while (str_eq(buf_str(&got), S("...")) && now_ms() < end);
    bool same = str_eq(buf_str(&got), str_c(want));
    CHECK(same);
    if (!same)
        fprintf(stderr, "  line %d: got '" STR_FMT "', want '%s'\n", line, STR_ARG(buf_str(&got)),
                want);
    buf_free(&run);
    buf_free(&got);
}

#define GIVES(p, body, want) gives(p, __LINE__, body, want)
#define REGISTER                                                                                   \
    "const c = new Promise(r => navigator.serviceWorker.controller ? r() : "                       \
    "navigator.serviceWorker.addEventListener('controllerchange', r)); await "                     \
    "navigator.serviceWorker.register('/app/sw.js'); await c; await navigator.serviceWorker."      \
    "ready; "

/**
 * Clear the data of the site as the shell does.
 * @return (void)
 */
static void clear(void) {
    web_site_data(browser_runtime(b), browser_net(b), S("localhost"), true);
    browser_erased(b, S("localhost"));
}

/**
 * What a service worker answers to requests of its pages.
 * @return (void)
 */
static void answers(void) {
    Page* p = open_tab("localhost", "/app/");
    GIVES(p, "return navigator.serviceWorker.controller", "null");
    GIVES(p, REGISTER "return navigator.serviceWorker.controller.scriptURL.split('/').pop()",
          "sw.js");
    GIVES(p,
          "const r = await fetch('made'); return [r.status, r.type, r.headers.get('x-by'), "
          "await r.text()].join()",
          "201,default,sw,made up");
    GIVES(p, "return (await fetch('stream')).text()", "AAAAAA");
    GIVES(p, "return (await (await fetch('big')).arrayBuffer()).byteLength", "10485760");
    GIVES(p,
          "const r = await fetch('thru'); return [r.type, r.headers.get('x-from'), await "
          "r.text()].join()",
          "basic,net,from the network");
    GIVES(p,
          "return (await fetch('info', { method: 'POST', body: 'sent', headers: { 'X-One': 1 } "
          "})).text()",
          "{\"mode\":\"cors\",\"dest\":\"\",\"method\":\"POST\",\"body\":\"sent\",\"x\":\"1\","
          "\"client\":true,\"lib\":\"number\"}");
    GIVES(p, "return (await fetch('none')).status", "404");
    GIVES(p, "return (await fetch('data')).text()", "kept data");
    GIVES(p, "return fetch('reject')", "TypeError: Failed to fetch");
    GIVES(p, "return fetch('wrong')", "TypeError: Failed to fetch");
    GIVES(p, "return (await fetch('broken')).text()", "TypeError: network error");
    GIVES(p,
          "const r = await fetch('redirect'); return [r.url.split('/').pop(), await "
          "r.text()].join()",
          "made,made up");
    GIVES(p,
          "const x = new XMLHttpRequest; x.open('GET', 'made', false); x.send(); return "
          "x.status",
          "404");
    go(p, "localhost", "/app/page");
    GIVES(p, "return document.title + !!navigator.serviceWorker.controller", "from workertrue");
    go(p, "localhost", "/app/redirect");
    GIVES(p, "return location.pathname + document.body.innerText", "/app/mademade up");
    warned = true;
    go(p, "localhost", "/app/page");
    GIVES(p, "return document.title == 'from worker'", "false");
    warned   = false;
    srv_down = true;
    go(p, "localhost", "/app/somewhere");
    GIVES(p, "return document.title + location.pathname", "offline page/app/somewhere");
    GIVES(p, "return (await fetch('data')).text()", "kept data");
    srv_down = false;
    page_free(p);
}

/**
 * Messages, clients and what the global scope has.
 * @return (void)
 */
static void messages(void) {
    Page* p = open_tab("localhost", "/app/plain");
    GIVES(p, REGISTER "return 1", "1");
    GIVES(p,
          "const m = new Promise(r => navigator.serviceWorker.onmessage = r); "
          "navigator.serviceWorker.controller.postMessage({ x: 1 }); const e = await m; return "
          "JSON.stringify(e.data) + (e.source === navigator.serviceWorker.controller)",
          "{\"echo\":{\"x\":1},\"all\":1,\"url\":\"plain\",\"scope\":\"app/\",\"state\":"
          "\"activated\",\"here\":\"undefined,undefined,undefined,object,true\"}true");
    GIVES(p,
          "const c = new MessageChannel; const m = new Promise(r => c.port1.onmessage = r); "
          "navigator.serviceWorker.controller.postMessage({ port: c.port2, x: 2 }, [c.port2]); "
          "return (await m).data",
          "through 2");
    char far[200];
    snprintf(far, sizeof far,
             "navigator.serviceWorker.controller.postMessage({ far: 'http://127.0.0.1:%d/far' }); "
             "const r = await fetch('other', { mode: 'no-cors' }); return [r.type, r.status, "
             "(await r.text()).length].join()",
             srv_port);
    GIVES(p, far, "opaque,0,0");
    GIVES(p, "return fetch('other')", "TypeError: Failed to fetch");
    page_free(p);
}

/**
 * Registrations: what is refused, what is found, and how a new version takes over.
 * @return (void)
 */
static void registrations(void) {
    Page* p = open_tab("localhost", "/app/plain");
    GIVES(p, "return navigator.serviceWorker.register('/app/type.js').catch(e => e.name)",
          "SecurityError");
    GIVES(p, "return navigator.serviceWorker.register('/app/none.js').catch(e => e.name)",
          "TypeError");
    GIVES(p, "return navigator.serviceWorker.register('/app/bad.js').catch(e => e.name)",
          "TypeError");
    GIVES(p, "return navigator.serviceWorker.register('/app/syntax.js').catch(e => e.name)",
          "TypeError");
    GIVES(p,
          "return navigator.serviceWorker.register('/app/sw.js', { scope: '/' }).catch(e => "
          "e.name)",
          "SecurityError");
    GIVES(p, "return navigator.serviceWorker.register('http://127.0.0.1/x.js').catch(e => e.name)",
          "SecurityError");
    GIVES(p, "return navigator.serviceWorker.register('/app/a%2fb.js').catch(e => e.name)",
          "TypeError");
    GIVES(p, "return navigator.serviceWorker.register('data:,1').catch(e => e.name)", "TypeError");
    GIVES(p,
          "const r = await navigator.serviceWorker.register('/app/refuses.js', { scope: "
          "'/app/no/' }); const w = r.installing; await new Promise(d => w.onstatechange = d); "
          "return w.state + (await navigator.serviceWorker.getRegistration('/app/no/'))",
          "redundantundefined");
    GIVES(p,
          "const r = await navigator.serviceWorker.register('/app/wide.js', { scope: '/' }); "
          "const s = new URL(r.scope).pathname; return s + await r.unregister() + await "
          "r.unregister()",
          "/truefalse");
    GIVES(p, "return (await navigator.serviceWorker.getRegistrations()).length", "0");
    GIVES(p,
          "window.log = []; const r = await navigator.serviceWorker.register('/app/wide.js'); "
          "const w = r.installing; log.push(w.state); w.onstatechange = () => "
          "log.push(w.state); await navigator.serviceWorker.ready; await new Promise(d => "
          "setTimeout(d, 200)); return log.join() + (r.active === w) + "
          "navigator.serviceWorker.controller",
          "installing,installed,activating,activatedtruenull");
    go(p, "localhost", "/app/plain");
    GIVES(p, "return !!navigator.serviceWorker.controller", "true");
    Route* r = routes;
    while (strcmp(r->path, "/app/wide.js") != 0)
        r++;
    const char* was = r->body;
    r->body         = "onfetch = e => 0; onmessage = () => skipWaiting()";
    GIVES(p,
          "const r = await navigator.serviceWorker.ready; let found = 0; r.onupdatefound = () "
          "=> found++; await r.update(); const w = r.installing || r.waiting; while (w.state != "
          "'installed') await new Promise(d => w.addEventListener('statechange', d)); await new "
          "Promise(d => setTimeout(d, 300)); return found + w.state + (r.waiting === w) + "
          "(r.active !== w)",
          "1installedtruetrue");
    GIVES(p,
          "const r = await navigator.serviceWorker.ready, w = r.waiting, old = r.active; const "
          "c = new Promise(d => navigator.serviceWorker.oncontrollerchange = d); "
          "w.postMessage(1); await c; return (r.active === w) + old.state + "
          "(navigator.serviceWorker.controller === w)",
          "trueredundanttrue");
    r->body = was;
    GIVES(p, "return (await navigator.serviceWorker.ready).unregister()", "true");
    GIVES(p,
          "return !!navigator.serviceWorker.controller + '' + (await "
          "navigator.serviceWorker.getRegistrations()).length",
          "true0");
    go(p, "localhost", "/app/plain");
    GIVES(p, "return navigator.serviceWorker.controller", "null");
    page_free(p);
}

/**
 * Workers of a page without a network, and a new version that is found because the page was opened.
 * @return (void)
 */
static void updates(void) {
    Page* p  = open_tab("localhost", "/app/plain");
    Route* r = routes;
    GIVES(p, REGISTER "return 1", "1");
    srv_down = true;
    GIVES(p,
          "const w = new Worker('/app/work.js'); w.postMessage(1); return new Promise((ok, no) "
          "=> { w.onmessage = e => ok(e.data); w.onerror = () => ok('error') })",
          "made up1");
    GIVES(p,
          "const w = new Worker(URL.createObjectURL(new Blob([\"import('\" + location.origin + "
          "\"/app/lib.js').then(() => postMessage('in'), e => postMessage(e.name))\"]))); return "
          "new Promise(ok => w.onmessage = e => ok(e.data))",
          "in");
    srv_down = false;
    int hits = srv_hits;
    GIVES(p,
          "const f = document.createElement('iframe'); f.src = '/app/reject'; "
          "document.body.append(f); await new Promise(r => setTimeout(r, 1800)); return 1",
          "1");
    CHECK(srv_hits > hits);
    GIVES(p, "return (await navigator.serviceWorker.ready).unregister()", "true");
    go(p, "localhost", "/app/plain");
    GIVES(p,
          "await navigator.serviceWorker.register('/app/turn.js'); await "
          "navigator.serviceWorker.ready; return 1",
          "1");
    while (strcmp(r->path, "/app/turn.js") != 0)
        r++;
    const char* was = r->body;
    r->body         = "oninstall = () => skipWaiting(); onfetch = e => 0; onmessage = e => "
                      "e.source.postMessage('second')";
    go(p, "localhost", "/app/plain");
    GIVES(p,
          "const s = navigator.serviceWorker; await new Promise(r => s.oncontrollerchange = r); "
          "const m = new Promise(r => s.onmessage = e => r(e.data)); s.controller.postMessage(1); "
          "return m",
          "second");
    r->body = was;
    page_free(p);
}

/**
 * Let a browser work without a page for some time.
 * @param p (Page*)
 * @param ms (f64)
 * @return (void)
 */
static void let(Page* p, f64 ms) {
    for (f64 end = now_ms() + ms; now_ms() < end; os_sleep(1))
        page_step(p, 5);
}

/**
 * What is asked for while things go away, and more than is reasonable.
 * @return (void)
 */
static void hurry(void) {
    Page* p = open_tab("localhost", "/app/plain");
    GIVES(p,
          "window.r = await navigator.serviceWorker.register('/app/slow.js', { scope: "
          "'/app/slow/' }); while (!r.active) await new Promise(d => setTimeout(d, 10)); return "
          "r.active.state",
          "activating");
    Page* q = page_new(b, &(PageHost){.console = say}, 800, 600, 1);
    Buf t   = {0};
    char url[100];
    snprintf(url, sizeof url, "http://localhost:%d/app/slow/page", srv_port);
    page_navigate(q, str_c(url));
    let(q, 200);
    page_eval(q, S("document.title"), &t);
    CHECK(!str_eq(buf_str(&t), S("slow")));
    buf_free(&t);
    GIVES(p, "return r.unregister()", "true");
    CHECK(page_run(q, 5000));
    GIVES(q, "return document.title", "slow");
    page_free(q);
    GIVES(p, REGISTER "window.r = await navigator.serviceWorker.ready; return 1", "1");
    GIVES(p,
          "const all = await Promise.allSettled(Array.from({ length: 230 }, () => r.update())); "
          "return all.filter(x => x.status == 'rejected').length >= 30",
          "true");
    page_eval(p, S("window.end = r.update().catch(e => e.name); 0"), &t);
    buf_free(&t);
    page_step(p, 0);
    clear();
    GIVES(p, "return await end + (await navigator.serviceWorker.getRegistrations()).length",
          "TypeError0");
    page_free(p);
}

/**
 * Damage the file of a registration in many ways: it is read or dropped, and nothing breaks.
 * @param dir (const char*) an empty profile
 * @return (void)
 */
static void damage(const char* dir) {
    start(dir, false);
    Page* p = open_tab("localhost", "/app/plain");
    GIVES(p, REGISTER "return 1", "1");
    let(p, 100);
    page_free(p);
    browser_free(b);
    char path[1200] = "", folder[700];
    snprintf(folder, sizeof folder, "%s/serviceworkers", dir);
    OsDir* d = os_dir_open(folder);
    for (const char* e; (e = os_dir_next(d));)
        if (e[0] != '.')
            snprintf(path, sizeof path, "%s/%s", folder, e);
    os_dir_close(d);
    Buf good = {0};
    CHECK(file_read(path, &good) && good.n > 500);
    for (int i = 0; i < 1500 && good.n > 500; i++) {
        Buf bad = {0};
        buf_puts(&bad, buf_str(&good));
        for (int k = 0; k <= i % 3; k++) {
            u32 dice[2];
            os_random(dice, sizeof dice);
            bad.p[dice[0] % (i % 4 ? 300 : (u32)bad.n)] = (char)dice[1];
        }
        if (i % 5 == 0)
            bad.n = bad.n * (size_t)i / 1500;
        FILE* f = fopen(path, "wb");
        CHECK(f && fwrite(bad.p, 1, bad.n, f) == bad.n && !fclose(f));
        buf_free(&bad);
        start(dir, false);
        web_site_data(browser_runtime(b), browser_net(b), S("localhost"), false);
        if (i % 60 == 0) {
            p = open_tab("localhost", "/app/plain");
            page_free(p);
        }
        browser_free(b);
    }
    buf_free(&good);
}

/**
 * Other sites, frames of other sites, spaces and private windows have service workers of their own;
 * those of a profile are there again in its next run, and gone when the site is cleared.
 * @param dir (const char*)
 * @param second (const char*) another space
 * @return (void)
 */
static void apart(const char* dir, const char* second) {
    start(dir, false);
    Page* p = open_tab("localhost", "/app/plain");
    GIVES(p, REGISTER "return 1", "1");
    Page* q = open_tab("127.0.0.1", "/app/plain");
    GIVES(q, "return (await navigator.serviceWorker.getRegistrations()).length", "0");
    go(q, "127.0.0.1", "/outer");
    Page* f = apart_now ? NULL : page_frame(q, 0);
    CHECK(f || apart_now);
    Buf t = {0};
    if (f)
        page_eval(f, S("!!navigator.serviceWorker.controller"), &t);
    CHECK_STR(buf_str(&t), f ? S("false") : S(""));
    buf_free(&t);
    page_free(q);
    let(p, 100);
    page_free(p);
    browser_free(b);

    start(second, false);
    p = open_tab("localhost", "/app/plain");
    GIVES(p, "return (await navigator.serviceWorker.getRegistrations()).length", "0");
    page_free(p);
    browser_free(b);

    start(NULL, true);
    p = open_tab("localhost", "/app/plain");
    GIVES(p, "return (await navigator.serviceWorker.getRegistrations()).length", "0");
    GIVES(p, REGISTER "return (await fetch('made')).status", "201");
    page_free(p);
    browser_free(b);
    start(NULL, true);
    p = open_tab("localhost", "/app/plain");
    GIVES(p, "return (await navigator.serviceWorker.getRegistrations()).length", "0");
    page_free(p);
    browser_free(b);

    srv_down = true;
    start(dir, false);
    p = open_tab("localhost", "/app/anything");
    GIVES(p, "return document.title + navigator.serviceWorker.controller.state",
          "offline pageactivated");
    srv_down = false;
    CHECK(web_site_data(browser_runtime(b), browser_net(b), S("localhost"), false) > 1000);
    clear();
    go(p, "localhost", "/app/plain");
    GIVES(p, "return navigator.serviceWorker.controller", "null");
    page_free(p);
    browser_free(b);
    start(dir, false);
    p = open_tab("localhost", "/app/plain");
    GIVES(p, "return (await navigator.serviceWorker.getRegistrations()).length", "0");
    page_free(p);
    browser_free(b);
}

/**
 * Test service workers.
 * @param argc (int)
 * @param argv (char**) an argument: print what the console gets
 * @return (int)
 */
int main(int argc, char** argv) {
    ScratchPath dir, two;
    static char outer[128];
    told = argc > 1;
    CHECK(scratch_new(dir, "service_") && scratch_new(two, "service_"));
    srv_start(routes);
    snprintf(outer, sizeof outer, "<iframe src='http://localhost:%d/app/plain'></iframe>",
             srv_port);
    for (Route* r = routes; r->path; r++)
        if (!strcmp(r->path, "/outer"))
            r->body = outer;
    do {
        start(NULL, false);
        answers();
        browser_free(b);
        start(NULL, false);
        messages();
        browser_free(b);
        start(NULL, false);
        registrations();
        browser_free(b);
        start(NULL, false);
        updates();
        browser_free(b);
        start(NULL, false);
        hurry();
        browser_free(b);
        apart(dir, two);
        damage(dir);
        CHECK(file_remove_all(dir) && file_remove_all(two));
    } while (!apart_now && go_apart(argv[0]) && scratch_new(dir, "service_") &&
             scratch_new(two, "service_"));
    TEST_DONE();
}
