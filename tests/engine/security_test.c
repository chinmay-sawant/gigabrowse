#include "os.h"
#include "engine.h"
#include "../test.h"
#include "server.h"

static const Route routes[] = {
    {"/top", "text/html",
     "<script>addEventListener('message', e => { window.got = (window.got || '') + e.data + ';' "
     "}); name = 'toptop'</script><body><iframe id=v name=victim src=/child></iframe>",
     0, 0, NULL, 0},
    {"/child", "text/html", "<p id=p>child<script>var secret = 7</script>", 0, 0,
     "Set-Cookie: h=1; HttpOnly\r\nSet-Cookie: s=2\r\n", 0},
    {"/deny2", "text/html", "<p>x<script>top.postMessage('shown', '*')</script>", 0, 0,
     "X-Frame-Options: SAMEORIGIN\r\nX-Frame-Options: DENY\r\n", 0},
    {"/links", "text/html",
     "<body style='margin:0'><a id=f href='file:///etc/hosts' "
     "style='position:absolute;left:0;top:0;width:100px;height:40px'>f</a><a id=d download "
     "href='file:///etc/hosts' "
     "style='position:absolute;left:0;top:50px;width:100px;height:40px'>d</a>"
     "<a id=o href='/child' "
     "style='position:absolute;left:0;top:100px;width:100px;height:40px'>o</a><a id=u "
     "href='data:text/html,x' "
     "style='position:absolute;left:0;top:150px;width:100px;height:40px'>u</a>",
     0, 0, NULL, 0},
    {"/pinger", "text/html",
     "<body style='margin:0'><a href='#x' ping='/ping1 /ping2 file:///x' "
     "style='position:absolute;left:0;top:0;width:100px;height:40px'>p</a>"
     "<a download href='http://a.localhost/child' "
     "style='position:absolute;left:0;top:50px;width:100px;height:40px'>d</a>",
     0, 0, NULL, 0},
    {"/noping", "text/html",
     "<meta http-equiv=Content-Security-Policy content=\"connect-src 'none'\">"
     "<body style='margin:0'><a href='#x' ping='/ping1' "
     "style='position:absolute;left:0;top:0;width:100px;height:40px'>p</a>",
     0, 0, NULL, 0},
    {"/boxed", "text/html", "<p>x<script>var kept = 1</script>", 0, 0,
     "Cache-Control: no-cache\r\nContent-Security-Policy: sandbox allow-scripts\r\n", 0},
    {"/drags", "text/html",
     "<body style='margin:0'><a href='/token?secret' style='position:absolute;left:0;top:0;width:"
     "100px;height:50px'>x</a>",
     0, 0, NULL, 0},
    {"/takes", "text/html",
     "<body style='margin:0;height:100px'><script>window.seen = ''; const look = e => { const t = "
     "e.dataTransfer; e.preventDefault(); let who = 'nobody'; try { who = "
     "t.constructor.constructor('return origin')() } catch (x) { } seen += [e.type, who == origin, "
     "t.getData('text').split('/').pop(), t.types.length > 0, t instanceof DataTransfer].join() + "
     "' '; t.dropEffect = 'copy' }; for (const n of ['dragover', 'drop']) addEventListener(n, "
     "look)</script>",
     0, 0, NULL, 0},
    {"/ping1", "text/plain", "", 0, 0, NULL, 0},
    {"/ping2", "text/plain", "", 0, 0, NULL, 0},
    {0}};

typedef struct Host {
    Page* opened[8];
    int n, downloads, asked;
    Str link;
    char from[64];
} Host;

static Host H;
static Browser* B;
static Page* h_open(void* ud, Str url, Str target, bool fg);

/**
 * Count a download (PageHost.download).
 * @param ud (void*)
 * @param url (Str)
 * @param name (Str)
 * @return (void)
 */
static void h_download(void* ud, Str url, Str name) {
    UNUSED(ud);
    UNUSED(url);
    UNUSED(name);
    H.downloads++;
}

/**
 * Count a download and keep the origin that asked for it (PageHost.download_from).
 * @param ud (void*)
 * @param url (Str)
 * @param name (Str)
 * @param origin (Str)
 * @param top (Str)
 * @return (void)
 */
static void h_download_from(void* ud, Str url, Str name, Str origin, Str top) {
    h_download(ud, url, name);
    CHECK(!top.n);
    snprintf(H.from, sizeof H.from, STR_FMT, STR_ARG(origin));
}

/**
 * Keep the link of a context menu, and count it (PageHost.context_menu).
 * @param ud (void*)
 * @param ci (const ContextInfo*)
 * @return (void)
 */
static void h_menu(void* ud, const ContextInfo* ci) {
    UNUSED(ud);
    free((char*)H.link.p);
    H.link = (Str){str_dupz(ci->link), ci->link.n};
    H.asked++;
}

/**
 * Create a 400x300 page with the host callbacks of this test.
 * @return (Page*)
 */
static Page* tab(void) {
    return page_new(B, &(PageHost){.open = h_open, .download = h_download, .context_menu = h_menu},
                    400, 300, 1);
}

/**
 * Open a window for a page and keep it, up to 8 (PageHost.open).
 * @param ud (void*)
 * @param url (Str)
 * @param target (Str)
 * @param fg (bool)
 * @return (Page*)
 */
static Page* h_open(void* ud, Str url, Str target, bool fg) {
    UNUSED(ud);
    UNUSED(target);
    UNUSED(fg);
    if (H.n == 8)
        return NULL;
    Page* p = H.opened[H.n++] = tab();
    page_navigate(p, url.n ? url : S("about:blank"));
    return p;
}

/**
 * Free a page and all windows it opened, and reset the counters.
 * @param p (Page*)
 * @return (void)
 */
static void done(Page* p) {
    page_free(p);
    while (H.n)
        page_free(H.opened[--H.n]);
    H.downloads = H.asked = 0;
}

/**
 * Load a path of the test server under a host name.
 * @param p (Page*)
 * @param host (const char*)
 * @param path (const char*)
 * @return (void)
 */
static void go(Page* p, const char* host, const char* path) {
    Buf u = {0};
    buf_printf(&u, "http://%s:%d%s", host, srv_port, path);
    page_navigate(p, buf_str(&u));
    page_run(p, 5000);
    buf_free(&u);
}

/**
 * Evaluate a script and return its result as text; valid until the next call.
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
 * A frame of the other host in p that runs js. %d in js: the port.
 * @param p (Page*)
 * @param attrs (const char*)
 * @return (Page*)
 */
static Page* stranger(Page* p, const char* attrs) {
    Buf b = {0};
    int n = page_nframes(p);
    buf_printf(&b,
               "{ const f = document.createElement('iframe'); f.id = 'x'; %s; f.src = "
               "'http://b.localhost:%d/child'; document.body.append(f) } 1",
               attrs, srv_port);
    ev(p, str_dupz(buf_str(&b)));
    page_run(p, 5000);
    buf_free(&b);
    CHECK(page_nframes(p) == n + 1);
    return page_frame(p, n);
}

/**
 * Tell whether a script throws SecurityError or TypeError.
 * @param p (Page*)
 * @param js (const char*)
 * @return (bool)
 */
static bool refused(Page* p, const char* js) {
    Buf b = {0};
    buf_printf(&b, "try { %s; 'allowed' } catch (e) { e.name }", js);
    Str r = ev(p, str_dupz(buf_str(&b)));
    buf_free(&b);
    return str_eq(r, S("SecurityError")) || str_eq(r, S("TypeError"));
}

/**
 * Click a point with a button, with or without the command key, and let the page run.
 * @param p (Page*)
 * @param x (f32)
 * @param y (f32)
 * @param button (int)
 * @param meta (bool)
 * @return (void)
 */
static void click(Page* p, f32 x, f32 y, int button, bool meta) {
    MouseInfo m = {.x = x, .y = y, .detail = 1, .button = button, .meta = meta};
    page_mouse_move(p, &m);
    page_mouse_button(p, &m, true);
    page_mouse_button(p, &m, false);
    page_run(p, 200);
}

/**
 * Check that a page of another origin can neither read nor steer its embedder.
 * @return (void)
 */
static void t_windows(void) {
    Page* p = tab();
    go(p, "a.localhost", "/top");
    Page* x = stranger(p, "");
    CHECK_STR(ev(p, "document.getElementById('v').contentWindow.secret"), S("7"));
    CHECK_STR(ev(p, "String(document.getElementById('x').contentDocument)"), S("null"));
    static const char* const no[] = {"parent.document",
                                     "parent.got",
                                     "parent.location.href",
                                     "parent.location.reload()",
                                     "parent.localStorage",
                                     "parent.foo = 1",
                                     "parent.name",
                                     "parent.eval",
                                     "delete parent.got",
                                     "Object.defineProperty(parent, 'a', {value: 1})",
                                     "parent.frames[0].secret",
                                     "parent.victim.document",
                                     "top.history.back()",
                                     "parent.alert",
                                     "Object.getOwnPropertyDescriptor(parent, 'document')",
                                     "Reflect.set(parent, 'q', 1) || document.nope()"};
    for (size_t i = 0; i < ARRAY_LEN(no); i++)
        if (!refused(x, no[i])) {
            CHECK(false);
            fprintf(stderr, "  allowed: %s\n", no[i]);
        } else
            CHECK(true);
    CHECK_STR(ev(x, "String(Object.getPrototypeOf(parent)) + String(frameElement) + typeof "
                    "parent.postMessage + parent.length"),
              S("nullnullfunction2"));
    ev(x, "parent.frames[0].location = 'http://b.localhost/evil'; open('http://b.localhost/evil', "
          "'victim'); 1");
    page_run(p, 1000);
    CHECK(str_starts(page_url(page_frame(p, 0))->host, S("a.localhost")));
    ev(x, "parent.location = 'javascript:window.pwned = 1'; parent.frames[0].location = "
          "'javascript:parent.pwned = 1'; 1");
    page_run(p, 1000);
    CHECK_STR(ev(p, "typeof pwned"), S("undefined"));
    ev(p, "document.getElementById('x').contentWindow.postMessage('m', 'http://a.localhost'); "
          "document.getElementById('x').contentWindow.location = "
          "'javascript:parent.postMessage(\"ran\", \"*\")'; 1");
    page_run(p, 1000);
    CHECK_STR(ev(p, "typeof got"), S("undefined"));
    done(p);
}

/**
 * Check what sandboxed frames and the windows they open may not do.
 * @return (void)
 */
static void t_sandbox(void) {
    Page* p = tab();
    go(p, "a.localhost", "/top");
    Page* x = stranger(p, "f.sandbox = 'allow-scripts allow-popups'; f.style.cssText = "
                          "'position:fixed;inset:0;width:100%;height:100%;z-index:9'");
    CHECK(refused(x, "document.cookie"));
    CHECK(refused(x, "document.cookie = 'a=1'"));
    CHECK(refused(x, "localStorage.length"));
    CHECK(refused(x, "sessionStorage.length"));
    CHECK_STR(ev(x, "origin"), S("null"));
    CHECK_STR(ev(x, "try { top.location = '/evil' } catch (e) {} String(open('/child', 'pop'))"),
              S("[object Window]"));
    page_run(p, 1500);
    CHECK_STR(page_url(p)->path, S("/top"));
    CHECK(H.n == 1);
    if (H.n) {
        page_run(H.opened[0], 2000);
        CHECK_STR(page_origin(H.opened[0]), S("null"));
        CHECK(refused(H.opened[0], "document.cookie"));
    }
    ev(p, "var c1 = new BroadcastChannel('c'); c1.onmessage = e => { window.heard = 1 }; 1");
    ev(p, "document.getElementById('x').contentWindow.postMessage('m', 'data:,')");
    done(p);
    p = tab();
    go(p, "a.localhost", "/top");
    x = stranger(p, "f.sandbox = 'allow-scripts allow-top-navigation-by-user-activation'");
    ev(x, "top.location = '/evil'; 1");
    page_run(p, 1000);
    CHECK_STR(page_url(p)->path, S("/top"));
    done(p);
}

/**
 * Check that a document which Back shows again is in the sandbox it was in, and the next is not.
 * @return (void)
 */
static void t_sandbox_back(void) {
    static const char* const opens = "kept + String(open('/child', 'pop'))";
    Page* p                        = tab();
    go(p, "a.localhost", "/boxed");
    CHECK_STR(ev(p, opens), S("1null"));
    ev(p, "kept = 2");
    go(p, "a.localhost", "/noping");
    CHECK(page_go(p, -1) && page_run(p, 3000));
    CHECK_STR(ev(p, opens), S("2null"));
    CHECK(page_go(p, 1) && page_run(p, 3000));
    CHECK_STR(ev(p, "String(open('/child', 'pop'))"), S("[object Window]"));
    CHECK(H.n == 1);
    done(p);
}

/**
 * Check that scripts neither see nor set HttpOnly and foreign cookies.
 * @return (void)
 */
static void t_cookies(void) {
    Page* p = tab();
    go(p, "a.localhost", "/child");
    CHECK_STR(ev(p, "document.cookie"), S("s=2"));
    ev(p, "document.cookie = 'h=5'; document.cookie = 'q=1; HttpOnly'; document.cookie = 'z=1; "
          "domain=localhost'; document.cookie = '__Host-a=1'; 1");
    CHECK_STR(ev(p, "document.cookie"), S("s=2"));
    done(p);
}

/**
 * Check that pages reach no data:, file:, internal or spoofed address.
 * @return (void)
 */
static void t_addresses(void) {
    Page* p = tab();
    go(p, "a.localhost", "/top");
    ev(p, "location = 'data:text/html,<title>Your bank</title>'; 1");
    page_run(p, 1000);
    CHECK_STR(page_url(p)->path, S("/top"));
    ev(p, "location = 'file:///etc/hosts'; 1");
    page_run(p, 1000);
    CHECK(!str_eq(page_url(p)->scheme, S("file")) ||
          str_find(ev(p, "document.documentElement.textContent"), S("127.0.0.1")) < 0);
    go(p, "a.localhost", "/top");
    static const char* const no[] = {
        "history.pushState(0, '', 'http://b.localhost/')",
        "history.replaceState(0, '', 'http://a.localhost:1/')",
        "history.pushState(0, '', 'http://bank@' + location.host + '/')",
        "history.pushState(0, '', 'about:settings')"};
    for (size_t i = 0; i < ARRAY_LEN(no); i++)
        CHECK(refused(p, no[i]));
    static const char* const internal[] = {"about:settings", "about:history",
                                           "view-source:http://a.localhost/", "file:///etc/hosts"};
    for (size_t i = 0; i < ARRAY_LEN(internal); i++) {
        Buf b = {0};
        buf_printf(&b, "window.w%zu = open('%s', 'w%zu'); location.pathname", i, internal[i], i);
        CHECK_STR(ev(p, str_dupz(buf_str(&b))), S("/top"));
        buf_free(&b);
    }
    for (int i = 0; i < H.n; i++) {
        page_run(H.opened[i], 1000);
        CHECK(str_find(ev(H.opened[i], "document.documentElement.textContent"), S("127.0.0.1")) <
              0);
    }
    page_run(p, 200);
    CHECK_STR(ev(p, "fetch('file:///etc/hosts').then(r => r.text(), () => 'no').then(t => { "
                    "window.r = t }); const i = new Image; i.src = 'file:///System/x.png'; 1"),
              S("1"));
    page_run(p, 1000);
    CHECK_STR(ev(p, "r"), S("no"));
    done(p);
}

/**
 * Check that a page which refuses framing does not run in a frame.
 * @return (void)
 */
static void t_frames_refused(void) {
    Page* p = tab();
    go(p, "a.localhost", "/top");
    ev(p, "{ const f = document.createElement('iframe'); f.src = '/deny2'; document.body.append(f) "
          "} 1");
    page_run(p, 2000);
    CHECK_STR(ev(p, "typeof got"), S("undefined"));
    done(p);
}

/**
 * Check that dangerous links do not reach the host by click, menu or download.
 * @return (void)
 */
static void t_links(void) {
    Page* p = tab();
    go(p, "a.localhost", "/links");
    page_paint(p, NULL);
    click(p, 20, 20, 0, true);
    click(p, 20, 160, 0, true);
    CHECK(H.n == 0);
    click(p, 20, 70, 0, false);
    CHECK(H.downloads == 0);
    click(p, 20, 20, 2, false);
    CHECK(H.asked == 1 && H.link.n == 0);
    click(p, 20, 110, 2, false);
    CHECK(H.asked == 2 && H.link.n > 0);
    click(p, 20, 110, 0, true);
    CHECK(H.n == 1);
    done(p);
}

/**
 * Wait until the server saw n requests, at most ms: nobody is told when a ping is through.
 * @param n (int)
 * @param ms (int)
 * @return (void)
 */
static void wait_hits(int n, int ms) {
    for (; srv_hits < n && ms > 0; ms -= 10)
        os_sleep(10);
}

/**
 * Check that following a link sends its pings, unless the policy of the page forbids it, and
 * that a download names the origin of the page with the link.
 * @return (void)
 */
static void t_pings(void) {
    Page* p =
        page_new(B, &(PageHost){.open = h_open, .download_from = h_download_from}, 400, 300, 1);
    go(p, "b.localhost", "/pinger");
    page_paint(p, NULL);
    int hits = srv_hits;
    click(p, 20, 20, 0, false);
    wait_hits(hits + 2, 5000);
    CHECK(srv_hits == hits + 2);
    click(p, 20, 70, 0, false);
    char want[64];
    snprintf(want, sizeof want, "http://b.localhost:%d", srv_port);
    CHECK(H.downloads == 1);
    CHECK_STR(str_c(H.from), str_c(want));
    go(p, "b.localhost", "/noping");
    page_paint(p, NULL);
    hits = srv_hits;
    click(p, 20, 20, 0, false);
    wait_hits(hits + 1, 300);
    CHECK(srv_hits == hits);
    done(p);
}

/**
 * Check that a window keeps its identity over the initial about:blank of a frame, and that
 * what script put on it is still there, also when it is dropped at once.
 * @return (void)
 */
static void t_window_reuse(void) {
    Page* p = tab();
    go(p, "a.localhost", "/links");
    ev(p,
       "const f = document.createElement('iframe'); f.src = '/child'; document.body.append(f);"
       "window.w = f.contentWindow; w.mark = 1; window.nav = w.navigator; window.loc = w.location;"
       "window.old = w.document; window.f = f; 1");
    page_run(p, 5000);
    CHECK_STR(ev(p, "[w === f.contentWindow, w.navigator === nav, w.location === loc, w.mark, "
                    "w.document !== old, w.document.body.textContent].join()"),
              S("true,true,true,1,true,childvar secret = 7"));
    ev(p, "f.src = '/child?2'; 1");
    page_run(p, 5000);
    CHECK_STR(ev(p, "[typeof f.contentWindow.mark, f.contentWindow.secret, f.contentWindow === w]"
                    ".join()"),
              S("undefined,7,true"));
    ev(p, "try { old.body.append('x') } catch (e) { } f.remove(); window.old = window.f = null; 1");
    page_run(p, 200);
    js_gc(browser_runtime(B));
    CHECK_STR(ev(p, "String(w.closed)"), S("true"));
    done(p);
}

/**
 * Check that what is dragged into a frame of another site gives that no object of the page it is
 * from, and that it reads nothing before it is dropped there.
 * @return (void)
 */
static void t_drag_across(void) {
    Page* p = tab();
    go(p, "a.localhost", "/drags");
    char js[400];
    snprintf(js, sizeof js,
             "{ const f = document.createElement('iframe'); f.src = 'http://b.localhost:%d/takes'; "
             "f.style.cssText = 'position:absolute;left:0;top:100px;width:300px;height:150px;"
             "border:0'; document.body.append(f) } 1",
             srv_port);
    ev(p, js);
    page_run(p, 2000);
    page_paint(p, NULL);
    MouseInfo m = {.x = 20, .y = 20, .detail = 1, .buttons = 1};
    page_mouse_move(p, &m);
    page_mouse_button(p, &m, true);
    for (int y = 20; y <= 180; y += 40) {
        m.y = (f32)y;
        page_mouse_move(p, &m);
    }
    page_mouse_button(p, &m, false);
    page_run(p, 300);
    Page* f = page_frame(p, 0);
    CHECK_STR(ev(f, "seen.split(' ')[0]"), S("dragover,true,,true,true"));
    CHECK_STR(ev(f, "seen.trim().split(' ').pop()"), S("drop,true,token?secret,true,true"));
    done(p);
}

/**
 * Test isolation between two origins on a local server.
 * @return (int)
 */
int main(void) {
    srv_start(routes);
    B = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    t_windows();
    t_sandbox();
    t_sandbox_back();
    t_cookies();
    t_addresses();
    t_frames_refused();
    t_links();
    t_pings();
    t_window_reuse();
    t_drag_across();
    browser_free(B);
    TEST_DONE();
}
