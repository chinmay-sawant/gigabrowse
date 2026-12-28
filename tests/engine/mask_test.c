#include "engine.h"
#include "../test.h"
#include "server.h"
#include "../scratch.h"
#include <sys/stat.h>
#include <unistd.h>

#define LAB                                                                                        \
    "<body style='margin:0'><script>"                                                              \
    "const canvas = (w = 60, h = 30) => Object.assign(document.createElement('canvas'), "          \
    "{width: w, height: h}).getContext('2d');"                                                     \
    "const draw = c => { c.fillStyle = '#c86432'; c.fillRect(40, 0, 20, 30); c.fillStyle = "       \
    "'#123'; c.font = '16px sans-serif'; c.fillText('Wq8', 2, 20); c.beginPath(); "                \
    "c.arc(20, 15, 9, 0, 7); c.stroke(); return c };"                                              \
    "const tell = (c, ...r) => Array.from(c.getImageData(...(r.length ? r : [0, 0, 60, 30]))"      \
    ".data, b => b.toString(16).padStart(2, 0)).join('');"                                         \
    "const same = (a, b) => a.length == b.length && a.every((v, i) => v == b[i]);"                 \
    "let got = ''; const later = p => { got = ''; p.then(v => { got = String(v) }, e => { got = "  \
    "String(e) }); return 1 };"                                                                    \
    "</script>"

#define EMBEDDED                                                                                   \
    "Cross-Origin-Embedder-Policy: require-corp\r\nCross-Origin-Resource-Policy: cross-origin\r\n"
#define SQUARE "<svg xmlns='http://www.w3.org/2000/svg' width='9' height='9'/>"

static const Route routes[] = {
    {"/lab", "text/html", LAB, 0, 0, NULL, 0},
    {"/rests", "text/html", LAB, 0, 0, "Cache-Control: no-cache\r\n", 0},
    {"/apart", "text/html", LAB, 0, 0,
     "Cross-Origin-Opener-Policy: same-origin\r\nCross-Origin-Embedder-Policy: require-corp\r\n",
     0},
    {"/popups", "text/html", LAB, 0, 0,
     "Cross-Origin-Opener-Policy: same-origin-allow-popups\r\n"
     "Cross-Origin-Embedder-Policy: require-corp\r\n",
     0},
    {"/reported", "text/html", LAB, 0, 0,
     "Cross-Origin-Opener-Policy: same-origin; report-to=\"x\"\r\n"
     "Cross-Origin-Embedder-Policy: credentialless\r\n",
     0},
    {"/told", "text/html",
     "<script>parent.postMessage(typeof SharedArrayBuffer + crossOriginIsolated, '*')</script>", 0,
     0, EMBEDDED, 0},
    {"/bare", "text/html", "<script>parent.postMessage('bare', '*')</script>", 0, 0, NULL, 0},
    {"/shy", "text/html", "<script>parent.postMessage('shy', '*')</script>", 0, 0,
     "Cross-Origin-Embedder-Policy: require-corp\r\n", 0},
    {"/passes", "text/html",
     "<script>onmessage = e => { const w = new Worker(URL.createObjectURL(new Blob(['onmessage = e "
     "=> { const p = e.ports[0]; p.onmessage = p.onmessageerror = x => postMessage(x.type) }']))); "
     "w.onmessage = x => parent.postMessage(x.data, '*'); w.postMessage(0, [e.ports[0]]) }; "
     "parent.postMessage('up', '*')</script>",
     0, 0, EMBEDDED, 0},
    {"/pic", "image/svg+xml", SQUARE, 0, 0, NULL, 0},
    {"/pic-given", "image/svg+xml", SQUARE, 0, 0, "Cross-Origin-Resource-Policy: cross-origin\r\n",
     0},
    {"/cookie", "text/html", "", 0, 0,
     "Cross-Origin-Resource-Policy: cross-origin\r\nSet-Cookie: sweet=1; SameSite=None; Secure; "
     "Partitioned\r\n",
     0},
    {"/hears", "text/html",
     "<script>const tell = e => parent.postMessage(e.type, '*'); onmessageerror = tell; onmessage "
     "= e => { const p = e.ports[0]; if (p) p.onmessage = p.onmessageerror = tell; else tell(e) }; "
     "parent.postMessage('up', '*')</script>",
     0, 0, EMBEDDED, 0},
    {"/hears.js", "text/javascript",
     "onconnect = e => { const p = e.ports[0]; p.onmessage = p.onmessageerror = x => "
     "p.postMessage(x.type) }",
     0, 0, NULL, 0},
    {"/boxed", "text/html", LAB, 0, 0, "Content-Security-Policy: sandbox allow-scripts\r\n", 0},
    {"/around", "text/html",
     LAB "<script>onmessage = e => { got = e.data }; const f = document.createElement('iframe'); "
         "f.src = location.origin.replace('a.', 'b.') + '/inner'; document.body.append(f)</script>",
     0, 0, NULL, 0},
    {"/inner", "text/html",
     LAB "<script>parent.postMessage(navigator.hardwareConcurrency + tell(draw(canvas())), '*')"
         "</script>",
     0, 0, NULL, 0},
    {0}};

enum { PIXELS = 60 * 30, HEX = PIXELS * 8 };

static char language[256];
static _Atomic bool with_cookie;

/**
 * Keep the Accept-Language header of a request, and whether it has a cookie (srv_seen).
 * @param head (const char*)
 * @return (void)
 */
static void seen(const char* head) {
    const char* l = strstr(head, "\r\nAccept-Language: ");
    with_cookie   = strstr(head, "sweet=1") != NULL;
    if (l)
        snprintf(language, sizeof language, "%.*s", (int)strcspn(l + 19, "\r"), l + 19);
}

/**
 * PageHost.discreet: every site but open.localhost.
 * @param ud (void*)
 * @param url (Str)
 * @return (bool)
 */
static bool discreet(void* ud, Str url) {
    UNUSED(ud);
    return str_find(url, S("//open.localhost")) < 0;
}

static Browser* browser;
static Page* popup;

/**
 * PageHost.open: a tab of the same browser, kept in popup.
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
    return popup = page_new(browser, &(PageHost){.discreet = discreet}, 400, 300, 1);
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
 * Evaluate a script and return a copy of the result, which is never freed.
 * @param p (Page*)
 * @param js (const char*)
 * @return (Str)
 */
static Str copy(Page* p, const char* js) { return str_c(str_dupz(ev(p, js))); }

/**
 * Open a page of a host and let it load.
 * @param p (Page*)
 * @param host (const char*)
 * @param path (const char*)
 * @return (void)
 */
static void go(Page* p, const char* host, const char* path) {
    char url[256];
    snprintf(url, sizeof url, "http://%s.localhost:%d%s", host, srv_port, path);
    page_navigate(p, str_c(url));
    page_run(p, 5000);
}

/**
 * Evaluate a script with a promise in it, wait for that, and return its value as text.
 * @param p (Page*)
 * @param promise (const char*) an expression
 * @return (Str)
 */
static Str wait_for(Page* p, const char* promise) {
    Buf js = {0};
    buf_printf(&js, "later(%s)", promise);
    buf_putc(&js, 0);
    ev(p, js.p);
    buf_free(&js);
    for (f64 end = now_ms() + 5000; now_ms() < end && !ev(p, "got").n;)
        page_run(p, 1000);
    return ev(p, "got");
}

/**
 * Return the byte at a place of a text of hex digits.
 * @param s (Str)
 * @param i (size_t)
 * @return (int)
 */
static int byte_at(Str s, size_t i) { return ch_hex(s.p[2 * i]) * 16 + ch_hex(s.p[2 * i + 1]); }

/**
 * Count the pixels in which two pictures differ, and check that nobody can see it.
 * @param a (Str) of tell()
 * @param b (Str)
 * @return (int)
 */
static int differences(Str a, Str b) {
    int n = 0;
    CHECK(a.n == HEX && b.n == HEX);
    for (size_t i = 0; a.n == HEX && b.n == HEX && i < PIXELS; i++) {
        int off = 0, alpha = byte_at(a, i * 4 + 3);
        for (size_t c = 0; c < 3; c++)
            off = MAX(off, abs(byte_at(a, i * 4 + c) - byte_at(b, i * 4 + c)) * alpha);
        n += off > 0;
        CHECK(off <= 2 * 255 && alpha == byte_at(b, i * 4 + 3));
    }
    return n;
}

/**
 * Test the noise in canvases: the same on a site in one run, another one elsewhere, and none for
 * the site that may see everything.
 * @param p (Page*) a tab of one run
 * @param q (Page*) a tab of another run
 * @return (void)
 */
static void t_noise(Page* p, Page* q) {
    const char* pic = "tell(draw(canvas()))";
    go(p, "a", "/lab");
    Str a = copy(p, pic);
    CHECK_STR(ev(p, pic), a);
    CHECK_STR(ev(p, "String(tell(draw(canvas()), 7, 9, 1, 1) == tell(draw(canvas()))"
                    ".substr((9 * 60 + 7) * 8, 8))"),
              S("true"));
    Str url = copy(p, "draw(canvas()).canvas.toDataURL()");
    go(p, "sub.a", "/lab");
    CHECK_STR(ev(p, pic), a);
    CHECK_STR(ev(p, "draw(canvas()).canvas.toDataURL()"), url);
    go(p, "b", "/lab");
    Str b = copy(p, pic);
    CHECK(!str_eq(ev(p, "draw(canvas()).canvas.toDataURL()"), url));
    go(q, "a", "/lab");
    Str later = copy(q, pic);
    CHECK(!str_eq(ev(q, "draw(canvas()).canvas.toDataURL()"), url));
    go(p, "open", "/lab");
    go(q, "open", "/lab");
    Str real = copy(p, pic);
    CHECK_STR(ev(q, pic), real);
    CHECK(differences(real, a) > 30 && differences(real, b) > 30 && differences(real, later) > 30);
    CHECK(differences(a, b) > 30 && differences(a, later) > 30);
    go(q, "a", "/lab");
    CHECK_STR(ev(q, pic), later);
    browser_mask_anew(page_browser(q));
    go(q, "a", "/lab");
    CHECK(differences(copy(q, pic), later) > 30);
}

/**
 * Test the ways around: other canvases, bitmaps, pictures with text, workers.
 * @param p (Page*)
 * @return (void)
 */
static void t_ways_around(Page* p) {
    go(p, "a", "/lab");
    Str a = copy(p, "tell(draw(canvas()))");
    CHECK_STR(ev(p, "{ const c = canvas(); c.drawImage(draw(canvas()).canvas, 0, 0); tell(c) }"),
              a);
    CHECK_STR(ev(p, "{ const c = canvas(); c.fillStyle = c.createPattern(draw(canvas()).canvas, "
                    "'repeat'); c.fillRect(0, 0, 60, 30); tell(c) }"),
              a);
    CHECK_STR(wait_for(p, "createImageBitmap(draw(canvas()).canvas).then(b => { const c = "
                          "canvas(); c.drawImage(b, 0, 0); return tell(c) })"),
              a);
    CHECK_STR(ev(p, "tell(draw(new OffscreenCanvas(60, 30).getContext('2d')))"), a);
    CHECK_STR(wait_for(p, "new Promise(done => { const w = new Worker(URL.createObjectURL(new "
                          "Blob([`const draw = ${draw}, tell = ${tell}; postMessage(tell(draw(new "
                          "OffscreenCanvas(60, 30).getContext('2d'))))`]))); "
                          "w.onmessage = e => done(e.data) })"),
              a);
    const char* svg = "new Promise(done => { const i = new Image; i.onload = () => { const c = "
                      "canvas(); c.drawImage(i, 0, 0); done(tell(c)) }; i.src = 'data:image/"
                      "svg+xml,' + encodeURIComponent('<svg xmlns=\"http://www.w3.org/2000/svg\" "
                      "width=\"60\" height=\"30\"><text y=\"20\">Wq8</text></svg>') })";
    Str hidden      = str_c(str_dupz(wait_for(p, svg)));
    CHECK_STR(wait_for(p, "new Promise(done => { const i = new Image; i.onload = async () => { "
                          "const c = canvas(), d = canvas(); c.drawImage(await "
                          "createImageBitmap(i), 0, 0); d.fillStyle = d.createPattern(i, "
                          "'repeat'); d.fillRect(0, 0, 60, 30); done(tell(c) == tell(d) && "
                          "tell(c)) }; i.src = 'data:image/svg+xml,' + encodeURIComponent('<svg "
                          "xmlns=\"http://www.w3.org/2000/svg\" width=\"60\" height=\"30\"><text "
                          "y=\"20\">Wq8</text></svg>') })"),
              hidden);
    go(p, "open", "/lab");
    CHECK(differences(wait_for(p, svg), hidden) > 5);
}

/**
 * Test that the name of a window does not go along to another site, nor back.
 * @param p (Page*)
 * @return (void)
 */
static void t_name(Page* p) {
    go(p, "a", "/rests");
    ev(p, "window.name = 'number 7'");
    go(p, "sub.a", "/rests");
    CHECK_STR(ev(p, "window.name"), S("number 7"));
    go(p, "b", "/rests");
    CHECK_STR(ev(p, "window.name"), S(""));
    ev(p, "window.name = 'number 8'");
    CHECK(page_go(p, -1) && page_run(p, 5000));
    CHECK_STR(ev(p, "window.name"), S(""));
}

/**
 * Test that a frame taken out of its page and an empty window that a page opens tell the same.
 * @param p (Page*)
 * @return (void)
 */
static void t_leftovers(Page* p) {
    go(p, "a", "/lab");
    Str cores = copy(p, "String(navigator.hardwareConcurrency)");
    CHECK_STR(ev(p, "{ const f = document.createElement('iframe'); document.body.append(f); const "
                    "c = Object.assign(f.contentDocument.createElement('canvas'), {width: 60, "
                    "height: 30}).getContext('2d'), n = f.contentWindow.navigator; f.remove(); "
                    "String(n.hardwareConcurrency + tell(draw(c)) == "
                    "navigator.hardwareConcurrency + tell(draw(canvas()))) }"),
              S("true"));
    CHECK_STR(ev(p, "String(open('about:blank').navigator.hardwareConcurrency)"), cores);
    CHECK(popup != NULL);
    if (popup)
        page_free(popup);
}

/**
 * Test that a document which rested while another site was shown goes on with its own values: a new
 * frame of it says what it says itself, and nothing of the other site's.
 * @param p (Page*)
 * @return (void)
 */
static void t_back(Page* p) {
    static const char* const hosts[] = {"a", "b", "open"};
    static const char frame[] =
        "{ const f = document.createElement('iframe'); document.body.append(f); const r = "
        "Object.assign(f.contentDocument.createElement('canvas'), {width: 60, height: "
        "30}).getContext('2d'); f.contentWindow.navigator.hardwareConcurrency + "
        "typeof f.contentWindow.SharedArrayBuffer + tell(draw(r)) }";
    static const char own[] = "navigator.hardwareConcurrency + typeof SharedArrayBuffer + "
                              "tell(draw(canvas()))";
    Str was[ARRAY_LEN(hosts)];
    for (size_t i = 0; i < ARRAY_LEN(hosts); i++) {
        go(p, hosts[i], "/rests");
        ev(p, "globalThis.rested = 'yes'");
        was[i] = copy(p, own);
    }
    CHECK(!str_eq(was[0], was[1]) && !str_eq(was[1], was[2]));
    for (size_t i = ARRAY_LEN(hosts) - 1; i-- > 0;) {
        CHECK(page_go(p, -1) && page_run(p, 5000));
        CHECK_STR(ev(p, "rested"), S("yes"));
        CHECK_STR(ev(p, own), was[i]);
        CHECK_STR(ev(p, frame), was[i]);
    }
}

/**
 * Test that shared memory stays with one origin: others that are isolated too, and shared workers,
 * get a messageerror, however it is sent.
 * @param p (Page*)
 * @return (void)
 */
static void t_clusters(Page* p) {
    static const char* const things[] = {
        "new SharedArrayBuffer(8)",
        "new WebAssembly.Memory({initial: 1, maximum: 1, shared: true})",
        "new WebAssembly.Module(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0]))", "7"};
    static const char* const ways[] = {"w.postMessage(v, '*')",
                                       "const c = new MessageChannel(); c.port1.postMessage(v); "
                                       "w.postMessage(0, '*', [c.port2])"};
    char js[900];
    go(p, "a", "/apart");
    for (size_t i = 0; i < ARRAY_LEN(things) * ARRAY_LEN(ways) * 2; i++) {
        const size_t thing = i / 4;
        const bool other   = i % 2;
        snprintf(js, sizeof js,
                 "new Promise(done => { const v = %s, f = document.createElement('iframe'); "
                 "onmessage = e => { if (e.data != 'up') return done(e.data); const w = "
                 "f.contentWindow; %s }; f.allow = 'cross-origin-isolated'; f.src = "
                 "'http://%s.localhost:%d/hears'; document.body.append(f) })",
                 things[thing], ways[i / 2 % 2], other ? "b" : "a", srv_port);
        CHECK_STR(wait_for(p, js), other && thing < 3 ? S("messageerror") : S("message"));
    }
    for (size_t i = 0; i < ARRAY_LEN(things); i++) {
        snprintf(
            js, sizeof js,
            "new Promise(done => { const s = new SharedWorker('/hears.js'); s.port.onmessage = "
            "e => done(e.data); s.port.postMessage(%s) })",
            things[i]);
        CHECK_STR(wait_for(p, js), i < 3 ? S("messageerror") : S("message"));
    }
    for (size_t i = 0; i < ARRAY_LEN(things); i++) {
        snprintf(js, sizeof js,
                 "new Promise(done => { const v = %s, f = document.createElement('iframe'); "
                 "onmessage = e => { if (e.data != 'up') return done(e.data); const c = new "
                 "MessageChannel(); c.port1.postMessage(v); f.contentWindow.postMessage(0, '*', "
                 "[c.port2]) }; f.allow = 'cross-origin-isolated'; f.src = "
                 "'http://b.localhost:%d/passes'; document.body.append(f) })",
                 things[i], srv_port);
        CHECK_STR(wait_for(p, js), i < 3 ? S("messageerror") : S("message"));
    }
    for (size_t i = 0; i < ARRAY_LEN(things); i++) {
        snprintf(js, sizeof js,
                 "try { history.replaceState({v: %s}, ''); typeof history.state.v } catch (e) { "
                 "e.name }",
                 things[i]);
        CHECK_STR(ev(p, js), i < 3 ? S("DataCloneError") : S("number"));
    }
    CHECK_STR(wait_for(p, "new Promise(done => { const m = new WebAssembly.Memory({initial: 1, "
                          "maximum: 1, shared: true}), w = new Worker(URL.createObjectURL(new "
                          "Blob(['onmessage = e => { new Uint8Array(e.data.buffer)[3] = 9; "
                          "postMessage(1) }']))); w.onmessage = () => done(new "
                          "Uint8Array(m.buffer)[3]); w.postMessage(m) })"),
              S("9"));
}

/**
 * Test that a tab and its worker stay together when the tab that opened it is closed.
 * @param b (Browser*)
 * @return (void)
 */
static void t_orphan(Browser* b) {
    Page* p = page_new(b, &(PageHost){.discreet = discreet, .open = open_tab}, 400, 300, 1);
    go(p, "a", "/apart");
    popup = NULL;
    ev(p, "window.open('/apart') && 1");
    CHECK(popup);
    if (!popup)
        return;
    Page* q = popup;
    page_run(q, 5000);
    ev(q, "w = new Worker(URL.createObjectURL(new Blob(['onmessage = onmessageerror = e => "
          "postMessage(e.type)']))); 1");
    const char* send = "new Promise(done => { w.onmessage = e => done(e.data); w.postMessage(new "
                       "WebAssembly.Module(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0]))) })";
    CHECK_STR(wait_for(q, send), S("message"));
    CHECK_STR(ev(q, "String(!!opener)"), S("true"));
    page_free(p);
    CHECK_STR(ev(q, "String(!!opener)"), S("false"));
    CHECK_STR(wait_for(q, send), S("message"));
    page_free(q);
}

/**
 * Test who gets memory that threads share, and that pages are told so.
 * @param p (Page*)
 * @return (void)
 */
static void t_isolation(Page* p) {
    static const struct {
        const char *path, *want;
    } pages[] = {{"/lab", "undefinedfalse"},
                 {"/popups", "undefinedfalse"},
                 {"/apart", "functiontrue"},
                 {"/reported", "functiontrue"}};

    const char* told = "typeof SharedArrayBuffer + crossOriginIsolated";
    for (size_t i = 0; i < ARRAY_LEN(pages); i++) {
        go(p, "a", pages[i].path);
        CHECK_STR(ev(p, told), str_c(pages[i].want));
    }
    CHECK_STR(wait_for(p, "new Promise(done => { const w = new Worker(URL.createObjectURL(new "
                          "Blob(['postMessage(typeof SharedArrayBuffer + crossOriginIsolated)'])))"
                          "; w.onmessage = e => done(e.data) })"),
              S("functiontrue"));
    static const char* const frames[][2] = {{"a", "functiontrue"}, {"b", "functionfalse"}};
    char js[512];
    for (size_t i = 0; i < ARRAY_LEN(frames) * 2; i++) {
        bool allowed = i >= ARRAY_LEN(frames);
        snprintf(js, sizeof js,
                 "new Promise(done => { onmessage = e => done(e.data); const f = "
                 "document.createElement('iframe'); f.allow = '%s'; f.src = "
                 "'http://%s.localhost:%d/told'; document.body.append(f) })",
                 allowed ? "cross-origin-isolated" : "", frames[i % 2][0], srv_port);
        CHECK_STR(wait_for(p, js), str_c(allowed ? "functiontrue" : frames[i % 2][1]));
    }
    go(p, "open", "/lab");
    CHECK_STR(ev(p, told), S("undefinedfalse"));
}

/**
 * Test what a page may have of others that asks to be careful: only what says so, or what came
 * without cookies.
 * @param p (Page*)
 * @return (void)
 */
static void t_embeds(Page* p) {
    static const struct {
        const char *page, *host, *what, *want;
    } all[] = {{"/lab", "b", "/pic", "yes"},
               {"/apart", "b", "/pic", "no"},
               {"/apart", "a", "/pic", "yes"},
               {"/apart", "b", "/pic-given", "yes"},
               {"/reported", "b", "/pic", "yes"},
               {"/popups", "b", "/pic", "no"},
               {"/lab", "b", "/bare", "bare"},
               {"/apart", "b", "/bare", "none"},
               {"/apart", "a", "/bare", "none"},
               {"/apart", "b", "/shy", "none"},
               {"/apart", "a", "/shy", "shy"},
               {"/reported", "b", "/shy", "none"},
               {"/apart", "b", "/told", "functionfalse"}};

    char js[600];
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        go(p, "a", all[i].page);
        const bool pic = str_starts(str_c(all[i].what), S("/pic"));
        snprintf(js, sizeof js,
                 pic ? "new Promise(done => { const i = new Image; i.onload = () => done('yes'); "
                       "i.onerror = () => done('no'); i.src = 'http://%s.localhost:%d%s?%zu' })"
                     : "new Promise(done => { onmessage = e => done(e.data); const f = "
                       "document.createElement('iframe'); f.onload = () => setTimeout(done, 300, "
                       "'none'); f.src = 'http://%s.localhost:%d%s?%zu'; document.body.append(f) "
                       "})",
                 all[i].host, srv_port, all[i].what, i);
        CHECK_STR(wait_for(p, js), str_c(all[i].want));
    }
    static const char* const cookies[][2] = {{"/lab", "yes"}, {"/reported", ""}};
    for (size_t i = 0; i < ARRAY_LEN(cookies); i++) {
        go(p, "open", cookies[i][0]);
        snprintf(js, sizeof js,
                 "new Promise(done => { const at = 'http://b.localhost:%d/'; fetch(at + 'cookie', "
                 "{mode: 'no-cors', credentials: 'include'}).then(() => { const i = new Image; "
                 "i.onload = () => done('yes'); i.src = at + 'pic-given?cookie%zu' }) })",
                 srv_port, i);
        CHECK_STR(wait_for(p, js), S("yes"));
        CHECK_STR(with_cookie ? S("yes") : S(""), str_c(cookies[i][1]));
    }
}

/**
 * Test what has to stay exact: pixels that script made, flat areas, and what was read before.
 * @param p (Page*)
 * @return (void)
 */
static void t_exact(Page* p) {
    go(p, "a", "/lab");
    CHECK_STR(ev(p, "{ const c = draw(canvas()), d = c.createImageData(60, 30); for (let i = 0; i "
                    "< d.data.length; i++) d.data[i] = i % 4 == 3 ? 255 : i * 7919 >> 3; "
                    "c.putImageData(d, 0, 0); String(same(c.getImageData(0, 0, 60, 30).data, "
                    "d.data)) }"),
              S("true"));
    CHECK_STR(ev(p, "{ const c = draw(canvas()), d = c.getImageData(3, 2, 40, 25); "
                    "c.putImageData(d, 3, 2); String(same(c.getImageData(3, 2, 40, 25).data, "
                    "d.data)) }"),
              S("true"));
    CHECK_STR(ev(p, "{ const c = canvas(); for (let x = 0; x < 60; x++) { c.fillStyle = `rgb(${x "
                    "* 4} ${255 - x} ${x})`; c.fillRect(x, 0, 1, 30) } const d = "
                    "c.getImageData(0, 0, 60, 1).data; let ok = true; for (let x = 0; x < 60; x++) "
                    "ok &&= d[x * 4] == x * 4 && d[x * 4 + 1] == 255 - x && d[x * 4 + 2] == x; "
                    "String(ok) }"),
              S("true"));
    CHECK_STR(ev(p, "{ const c = draw(canvas()); let s = ''; for (let x = 41; x < 60; x++) s += "
                    "tell(c, x, 0, 1, 30); String(s == 'c86432ff'.repeat(19 * 30)) }"),
              S("true"));
}

/**
 * Test the number of cores: a usual one, the same in all that belongs to a tab, the true one only
 * where the user allows it.
 * @param p (Page*)
 * @param q (Page*) of another run
 * @return (void)
 */
static void t_cores(Page* p, Page* q) {
    const char* cores = "String(navigator.hardwareConcurrency)";
    Buf one = {0}, two = {0};
    bool usual = true, varied = false;
    Str first = {0};
    for (int i = 0; i < 24; i++) {
        char host[8];
        snprintf(host, sizeof host, "s%d", i);
        go(p, host, "/lab");
        Str here = copy(p, cores);
        varied |= first.n && !str_eq(first, here);
        first = here;
        buf_puts(&one, here);
        usual &= str_find(os_brand.meta_keys ? S(" 8 10 11 12 14 15 16 ") : S(" 4 6 8 12 16 "),
                          ev(p, "` ${navigator.hardwareConcurrency} `")) >= 0;
        go(q, host, "/lab");
        buf_puts(&two, ev(q, cores));
    }
    CHECK(usual);
    CHECK(!str_eq(buf_str(&one), buf_str(&two)));
    CHECK(varied);
    buf_free(&one);
    buf_free(&two);
    go(p, "a", "/lab");
    Str here = copy(p, cores);
    CHECK_STR(wait_for(p, "new Promise(done => { const w = new Worker(URL.createObjectURL(new "
                          "Blob(['postMessage(navigator.hardwareConcurrency)']))); "
                          "w.onmessage = e => done(e.data) })"),
              here);
    Str whole = copy(p, "navigator.hardwareConcurrency + tell(draw(canvas()))");
    go(p, "a", "/around");
    for (f64 end = now_ms() + 5000; now_ms() < end && !ev(p, "got").n;)
        page_run(p, 1000);
    CHECK_STR(ev(p, "got"), whole);
    char real[16];
    snprintf(real, sizeof real, "%d", os_cpus());
    go(p, "open", "/lab");
    CHECK_STR(ev(p, cores), str_c(real));
    go(p, "open", "/boxed");
    CHECK_STR(ev(p, "origin"), S("null"));
    CHECK_STR(ev(p, cores), str_c(real));
    go(p, "a", "/boxed");
    CHECK_STR(ev(p, cores), here);
}

/**
 * Test the screen: a common one that holds the window, the same for media queries.
 * @param p (Page*) 400 by 300
 * @return (void)
 */
static void t_screens(Page* p) {
    static const struct {
        int w, h;
        const char* want;
    } sizes[] = {{400, 300, "1440x900"},   {1440, 788, "1440x900"},   {1440, 789, "1512x982"},
                 {1700, 950, "1728x1117"}, {2500, 1200, "2560x1440"}, {5000, 2000, "5000x2112"}};

    for (size_t i = 0; i < ARRAY_LEN(sizes) * 2; i++) {
        page_resize(p, sizes[i / 2].w, sizes[i / 2].h, 1);
        go(p, i % 2 ? "open" : "a", "/lab");
        CHECK_STR(ev(p, "screen.width + 'x' + screen.height"), str_c(sizes[i / 2].want));
        CHECK_STR(ev(p, "String(matchMedia(`(device-width: ${screen.width}px) and (device-height: "
                        "${screen.height}px)`).matches && screen.availWidth == screen.width && "
                        "screen.availHeight == screen.height - 25)"),
                  S("true"));
    }
    page_resize(p, 400, 300, 1);
}

/**
 * Test the window: a common frame around the page, and mouse events to match.
 * @param p (Page*) 400 by 300
 * @return (void)
 */
static void t_window(Page* p) {
    go(p, "a", "/lab");
    CHECK_STR(ev(p, "[outerWidth, outerHeight, screenX, screenY, screen.colorDepth, "
                    "screen.orientation.type].join()"),
              S("400,387,0,25,24,landscape-primary"));
    ev(p, "addEventListener('mousemove', e => { got = [e.clientX, e.clientY, e.screenX, e.screenY]"
          ".join() }); 1");
    page_mouse_move(p, &(MouseInfo){.x = 30, .y = 40, .screen_x = 977, .screen_y = 555});
    CHECK_STR(ev(p, "got"), S("30,40,30,152"));
}

/**
 * Test the values that are the same for everybody, and that nothing else is there to be read.
 * @param p (Page*)
 * @return (void)
 */
static void t_constant(Page* p) {
    go(p, "a", "/lab");
    CHECK_STR(ev(p, "[navigator.maxTouchPoints, navigator.deviceMemory, navigator.platform, "
                    "navigator.vendor, navigator.plugins.length, navigator.mimeTypes.length, "
                    "navigator.webdriver, navigator.onLine, navigator.getGamepads().join('')]"
                    ".join()"),
              os_brand.meta_keys             ? S("0,8,MacIntel,Google Inc.,5,2,false,true,")
              : strstr(os_brand.hint, "Win") ? S("0,8,Win32,Google Inc.,5,2,false,true,")
                                             : S("0,8,Linux x86_64,Google Inc.,5,2,false,true,"));
    CHECK_STR(ev(p,
                 "(n => [...n.plugins].map(p => p.name + p.length).join() + [n.pdfViewerEnabled, "
                 "n.plugins === n.plugins && n.mimeTypes === n.mimeTypes, n.plugins[4].item(1) === "
                 "n.mimeTypes['text/pdf'], "
                 "n.mimeTypes[0].enabledPlugin === n.plugins.namedItem('PDF Viewer'), "
                 "n.plugins.item(5), Object.keys(n.plugins)].join())(navigator)"),
              S("PDF Viewer2,Chrome PDF Viewer2,Chromium PDF Viewer2,Microsoft Edge PDF Viewer2,"
                "WebKit built-in PDF2true,true,true,true,,0,1,2,3,4"));
    CHECK_STR(ev(p, "(c => [c.effectiveType, c.downlink, c.rtt, c.saveData].join())"
                    "(navigator.connection)"),
              S("4g,10,50,false"));
    CHECK_STR(wait_for(p, "navigator.getBattery().then(b => [b.charging, b.level, b.chargingTime, "
                          "b.dischargingTime].join())"),
              S("true,1,0,Infinity"));
    CHECK_STR(wait_for(p, "navigator.mediaDevices.enumerateDevices().then(d => 'n' + d.length)"),
              S("n0"));
    CHECK_STR(wait_for(p, "navigator.storage.estimate().then(e => e.quota)"), S("1073741824"));
    CHECK_STR(wait_for(p, "new Promise(r => navigator.webkitTemporaryStorage.queryUsageAndQuota("
                          "(used, quota) => r([typeof used, quota].join())))"),
              S("number,1073741824"));
    CHECK_STR(wait_for(p, "new Promise(r => navigator.webkitTemporaryStorage.requestQuota(5, r))"),
              S("5"));
    CHECK_STR(wait_for(p, "navigator.userAgentData.getHighEntropyValues(['architecture', "
                          "'bitness', 'model', 'platformVersion', 'wow64']).then(v => "
                          "[v.architecture, v.bitness, v.model, v.platformVersion, v.wow64]"
                          ".join())"),
              S("arm,64,,15.0.0,false"));
    CHECK_STR(ev(p, "navigator.languages.join() + navigator.language + "
                    "Intl.DateTimeFormat().resolvedOptions().locale"),
              S("en-US,enen-USen-US"));
    CHECK_STR(str_c(language), S("en-US,en;q=0.9"));
    CHECK_STR(ev(p, "['prefers-reduced-motion: no-preference', 'prefers-contrast: no-preference', "
                    "'prefers-reduced-transparency: no-preference', 'inverted-colors: none', "
                    "'forced-colors: none', 'color-gamut: srgb', 'dynamic-range: standard', "
                    "'color: 8', 'monochrome: 0', 'hover', 'pointer: fine', 'any-pointer: fine']"
                    ".filter(q => !matchMedia(`(${q})`).matches).join()"),
              S(""));
    const char* wishes = "['prefers-reduced-motion: reduce', 'prefers-contrast: more']"
                         ".map(q => matchMedia(`(${q})`).matches).join()";
    browser_set_comfort(browser, true, true);
    CHECK_STR(ev(p, wishes), S("true,true"));
    browser_set_comfort(browser, false, false);
    CHECK_STR(ev(p, wishes), S("false,false"));
    CHECK_STR(ev(p, "['speechSynthesis', 'queryLocalFonts'].filter(n => n "
                    "in window).join() + ['gpu', 'keyboard', 'usb', 'bluetooth', 'hid', 'serial']"
                    ".filter(n => n in navigator).join()"),
              S(""));
}

/**
 * Test the clock, and that no better one can be made of shared memory.
 * @param p (Page*)
 * @return (void)
 */
static void t_clock(Page* p) {
    go(p, "a", "/lab");
    CHECK_STR(ev(p, "{ let ok = true; for (let i = 0; i < 2000; i++) { const t = performance.now() "
                    "* 10; ok &&= Math.abs(t - Math.round(t)) < 1e-6 } String(ok) }"),
              S("true"));
    const char* post =
        "{ const m = new WebAssembly.Memory({initial: 1, maximum: 1, shared: true}); try { new "
        "Worker('data:,').postMessage(m.buffer); 'sent' } catch (e) { e.name } }";
    CHECK_STR(ev(p, post), S("DataCloneError"));
    CHECK_STR(wait_for(p, "new Promise(done => { const w = new Worker(URL.createObjectURL(new "
                          "Blob(['postMessage(typeof SharedArrayBuffer)']))); "
                          "w.onmessage = e => done(e.data) })"),
              S("undefined"));
    CHECK_STR(wait_for(p, "(async () => { const c = new OfflineAudioContext(1, 128, 48000); "
                          "await c.audioWorklet.addModule(URL.createObjectURL(new Blob(["
                          "'const has = typeof SharedArrayBuffer; registerProcessor(\"p\", class "
                          "extends AudioWorkletProcessor { constructor() { super(); "
                          "this.port.postMessage(has) } })'], {type: 'text/javascript'}))); "
                          "const m = new WebAssembly.Memory({initial: 1, maximum: 1, shared: "
                          "true}); let e; try { new AudioWorkletNode(c, 'p', {processorOptions: "
                          "{b: m.buffer}}); e = 'sent' } catch (x) { e = x.name } "
                          "const n = new AudioWorkletNode(c, 'p'); return e + ' ' + await new "
                          "Promise(r => n.port.onmessage = m => r(m.data)) })()"),
              S("DataCloneError undefined"));
    go(p, "a", "/apart");
    CHECK_STR(ev(p, post), S("sent"));
}

/**
 * Test that a font which only this user has cannot be found.
 * @param p (Page*)
 * @return (void)
 */
static void t_fonts(Page* p) {
    const char* wide = "(f => { const c = canvas(); c.font = '40px ' + f; return "
                       "c.measureText('iiiiMMMM').width })";
    char js[1024];
    go(p, "open", "/lab");
    snprintf(js, sizeof js, "String(%s('Ahem, monospace') == %s('monospace'))", wide, wide);
    CHECK_STR(ev(p, js), S("true"));
    snprintf(js, sizeof js, "String(%s('%s, monospace') == %s('monospace'))", wide,
             os_brand.meta_keys ? "Papyrus" : "Liberation Serif", wide);
    CHECK_STR(ev(p, js), S("false"));
    CHECK_STR(wait_for(p, "new FontFace('mine', 'local(Ahem)').load().then(() => 'found', () => "
                          "'none')"),
              S("none"));
}

/**
 * Make a home folder with an installed font in it, and use it.
 * @param dir (char*) a template for mkdtemp
 * @return (void)
 */
static void home_with_font(char* dir) {
    static const char* const parts[] = {"/Library", "/Library/Fonts"};
    char path[256];
    Buf font = {0};
    CHECK(mkdtemp(dir) != NULL);
    for (size_t i = 0; i < ARRAY_LEN(parts); i++) {
        snprintf(path, sizeof path, "%s%s", dir, parts[i]);
        os_make_dir(path);
    }
    snprintf(path, sizeof path, "%s/Library/Fonts/Ahem.ttf", dir);
    CHECK(file_read("third_party/wpt/fonts/Ahem.ttf", &font) && file_write(path, buf_str(&font)));
    buf_free(&font);
    setenv("HOME", dir, 1);
}

/**
 * Remove the home folder again.
 * @param dir (const char*)
 * @return (void)
 */
static void drop_home(const char* dir) {
    static const char* const parts[] = {"/Library/Fonts/Ahem.ttf",
                                        "/Library/Fonts",
                                        "/Library/Caches/cbrowser/fonts.idx",
                                        "/Library/Caches/cbrowser",
                                        "/Library/Caches",
                                        "/Library",
                                        ""};
    char path[256];
    for (size_t i = 0; i < ARRAY_LEN(parts); i++) {
        snprintf(path, sizeof path, "%s%s", dir, parts[i]);
        remove(path);
    }
}

/**
 * Test what scripts can read of the machine.
 * @return (int)
 */
int main(void) {
    alarm(180);
    char home[] = "/tmp/mask_test.XXXXXX";
    home_with_font(home);
    srv_seen = seen;
    srv_start(routes);
    const BrowserConfig cfg = {.insecure_test_mode = true, .gpc = true};
    const PageHost host     = {.discreet = discreet, .open = open_tab};
    Browser *one = browser_new(&cfg), *two = browser_new(&cfg);
    Page *p = page_new(one, &host, 400, 300, 1), *q = page_new(two, &host, 400, 300, 1);
    t_noise(p, q);
    browser = one;
    t_ways_around(p);
    t_leftovers(p);
    t_name(p);
    t_back(p);
    t_isolation(p);
    t_embeds(p);
    t_clusters(p);
    t_orphan(browser);
    t_exact(p);
    t_cores(p, q);
    t_screens(p);
    t_window(p);
    t_constant(p);
    t_clock(p);
    t_fonts(p);
    page_free(p);
    page_free(q);
    browser_free(one);
    browser_free(two);
    drop_home(home);
    TEST_DONE();
}
