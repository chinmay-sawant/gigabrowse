#include "../../src/shell/shell.h"
#include "kit/kit.h"

/**
 * After whatever a page did, the browser loads another one and draws it.
 * @return (void)
 */
static void alive(void) {
    go("~h~/r?body=alive");
    expect("document.body.innerText", "alive");
}

/**
 * A script without an end is stopped after a while; the interface answers and the tab can go on.
 * @return (void)
 */
static void endless_loop(void) {
    serve("/loop", "text/html", "before<script>while (true) ;</script>after");
    leave("~h~/loop");
    rest(300);
    command(CMD_STOP);
    alive();
}

/**
 * Loops that hide: in a promise, a timer, a getter, a regular expression, and with try and finally.
 * @return (void)
 */
static void hidden_loops(void) {
    static const char* const loops[] = {
        "Promise.resolve().then(function f() { return Promise.resolve().then(f) })",
        "setTimeout(() => { for (;;) try { for (;;) ; } finally { continue } })",
        "queueMicrotask(function f() { queueMicrotask(f) })",
        "setTimeout(() => /^(a+)+$/.test('a'.repeat(40) + 'b'))",
        "setTimeout(() => [].concat(...Array(1e9)))",
    };
    for (size_t i = 0; i < ARRAY_LEN(loops); i++) {
        serve("/loop", "text/html", text("x<script>%s</script>", loops[i]));
        leave("~h~/loop");
        rest(50);
        alive();
    }
}

/**
 * Timers and animation frames that make more of themselves leave the browser usable.
 * @return (void)
 */
static void timer_storm(void) {
    show("<p id=p>p</p><script>let n = 0; function f() { if (n++ < 50000) { setTimeout(f); if (n < "
         "2000) setTimeout(f) } } f(); (function g() { requestAnimationFrame(g); p.textContent = n "
         "})()</script>");
    ask("state");
    alive();
}

/**
 * Recursion without an end is an exception, however it is done.
 * @return (void)
 */
static void recursion(void) {
    show("<script>window.r = []; const t = f => { try { f() } catch (e) { r.push(e.name) } }; "
         "t(function f() { f() }); t(() => { const a = []; a[0] = a; let o = []; for (let i = 0; i "
         "< 1e5; i++) o = [o]; JSON.stringify(o) }); t(() => { const p = new Proxy({}, { get: (t, "
         "k, r) => r[k] }); p.x }); t(() => 'a'.replace(/a/, function f() { return "
         "'a'.replace(/a/, f) })); t(() => new Function('('.repeat(1e5) + ')'.repeat(1e5))())"
         "</script>");
    expect("r.filter(n => n == 'RangeError' || n == 'InternalError' || n == 'SyntaxError').length "
           "== r.length && r.length >= 3",
           "true");
    alive();
}

/**
 * Asking for more memory than there is fails in the page only.
 * @return (void)
 */
static void too_much_memory(void) {
    show("<script>window.r = []; const t = f => { try { f(); r.push('ok') } catch (e) { r.push("
         "e.name) } }; t(() => 'x'.repeat(2 ** 29).repeat(4)); t(() => new ArrayBuffer(2 ** 50)); "
         "t(() => new Array(2 ** 32)); t(() => new Uint8Array(2 ** 53)); t(() => 'x'.padEnd(2 ** 31"
         ")); t(() => { const c = document.createElement('canvas'); c.width = c.height = 1e6; "
         "c.getContext('2d').fillRect(0, 0, 1, 1) })</script>");
    expect("r.slice(0, 5).join()", "RangeError,RangeError,RangeError,RangeError,RangeError");
    alive();
}

/**
 * A page that holds on to more and more is ended before the machine suffers.
 * @return (void)
 */
static void memory_hog(void) {
    spoil();
    serve("/hog", "text/html",
          "<script>const all = []; function f() { for (let i = 0; i < 20; i++) all.push(new "
          "Uint8Array(4e6).fill(i)); if (all.length < 400) setTimeout(f); else document.title = "
          "'done' } f()</script>");
    leave("~h~/hog");
    f64 end = now_ms() + 15000;
    while (!has(ask("state"), "title=\"done\"") && now_ms() < end)
        rest(50);
    alive();
    f64 mb = 0;
    for (int i = 0; i < 40; i++) {
        sscanf(ask("mem"), "mem: %lf", &mb);
        if (mb < 900)
            return;
        rest(200);
    }
    fail("%.0f MB are still held after the page is gone", mb);
}

/**
 * A hundred thousand elements, a depth of ten thousand, and an attribute of a megabyte.
 * @return (void)
 */
static void gigantic(void) {
    show("<div id=d></div>");
    js("d.innerHTML = '<p>x</p>'.repeat(100000)");
    expect("d.children.length + ' ' + (d.offsetHeight > 1e6)", "100000 true");
    js("d.innerHTML = ''; let e = d; for (let i = 0; i < 10000; i++) e = e.appendChild("
       "document.createElement('div')); e.id = 'deep'; e.textContent = 'x'");
    expect("deep.offsetHeight >= 0 && document.querySelectorAll('div').length", "10001");
    js("d.remove(); document.body.setAttribute('data-x', 'y'.repeat(1e6))");
    expect("document.body.dataset.x.length", "1000000");
    ask("shot ~dir~/x.png");
    alive();
}

/**
 * Changing the tree from inside observers, custom elements and events does no harm.
 * @return (void)
 */
static void reentrant(void) {
    show(
        "<div id=d></div><script>customElements.define('x-a', class extends HTMLElement { "
        "connectedCallback() { if (d.children.length < 50) d.append(document.createElement('x-a'));"
        " this.remove() } }); new MutationObserver(() => { if (d.childNodes.length < 100) d.append("
        "'x') }).observe(d, { childList: true }); d.append(document.createElement('x-a')); "
        "addEventListener('scroll', () => document.body.innerHTML = 'gone')</script><p "
        "style='height:3000px'>");
    expect("d.childNodes.length", "100");
    js("scrollTo(0, 500)");
    expect("document.body.innerText", "gone");
}

/**
 * Canvas: drawing, reading back, and a foreign picture that must not be read.
 * @return (void)
 */
static void canvas(void) {
    serve("/dot.svg", "image/svg+xml",
          "<svg xmlns='http://www.w3.org/2000/svg' width='9' height='9'><rect width='9' height='9' "
          "fill='red'/></svg>");
    show(
        "<canvas id=c width=100 height=100></canvas><script>const x = c.getContext('2d'); "
        "x.fillStyle = '#f80'; x.fillRect(0, 0, 100, 100); x.clearRect(40, 40, 20, 20); window.a = "
        "x.getImageData(5, 5, 1, 1).data.join(); window.b = x.getImageData(50, 50, 1, 1)"
        ".data.join(); const i = new Image(); i.onload = () => { x.drawImage(i, 0, 0); try { "
        "x.getImageData(0, 0, 1, 1); window.t = 'read' } catch (e) { window.t = e.name } }; i.src "
        "= '~b~/dot.svg'</script>");
    expect("a + ' ' + b", "255,136,0,255 0,0,0,0");
    expect("t", "SecurityError");
    expect_color("#c", .8f, .8f, 0xff8800);
}

/**
 * Odd numbers given to a canvas: endless, not a number, negative, huge.
 * @return (void)
 */
static void canvas_odd(void) {
    show(
        "<canvas id=c width=50 height=50></canvas><script>const x = c.getContext('2d'); for (const "
        "v of [NaN, Infinity, -1, 1e30, 1e-30, 2 ** 31]) for (const f of ['fillRect', 'strokeRect',"
        " 'arc', 'ellipse', 'rect', 'drawImage', 'getImageData', 'scale', 'rotate', 'bezierCurveTo'"
        "]) try { x.save(); x.beginPath(); f == 'drawImage' ? x[f](c, v, v, v, v) : x[f](v, v, v, "
        "v, v, v, v); x.fill(); x.stroke(); x.restore() } catch (e) {} x.resetTransform(); "
        "x.font = '1e9px x'; x.fillText('x', 0, 0); x.lineWidth = 1e9; x.strokeRect(1, 1, 5, 5); "
        "document.title = 'ok'</script>");
    expect("document.title", "ok");
}

/**
 * A worker computes, answers, reports an error, and is ended in the middle of a loop.
 * @return (void)
 */
static void workers(void) {
    serve("/w.js", "text/javascript",
          "onmessage = e => { if (e.data == 'loop') for (;;) ; if (e.data == 'throw') throw new "
          "Error('from the worker'); postMessage([e.data * 2, location.pathname, typeof document])"
          " }");
    show("<script>window.log = []; w = new Worker('/w.js'); w.onmessage = e => log.push(e.data"
         ".join()); w.onerror = e => { log.push(e.message.includes('from the worker')); "
         "e.preventDefault() }; w.postMessage(21); w.postMessage('throw'); w.postMessage(4)"
         "</script>");
    expect("log.join(';')", "42,/w.js,undefined;true;8,/w.js,undefined");
    js("w.postMessage('loop')");
    rest(50);
    js("w.terminate(); w = new Worker('/w.js'); w.onmessage = e => log.push('new'); "
       "w.postMessage(1)");
    expect("log.at(-1)", "new");
    js("w.postMessage('loop')");
    alive();
}

/**
 * Workers that are missing, of the wrong type, or of another site.
 * @return (void)
 */
static void workers_refused(void) {
    serve("/w.html", "text/html", "postMessage(1)");
    show("<script>window.log = []; for (const u of ['/none.js', '/w.html', '~b~/w.html']) try { "
         "const w = new Worker(u); w.onmessage = () => log.push('ran'); w.onerror = () => "
         "log.push('error') } catch (e) { log.push(e.name) }</script>");
    expect("log.sort().join()", "SecurityError,error,error");
}

/**
 * A service worker answers in place of the network, also when there is none.
 * @return (void)
 */
static void service_worker(void) {
    serve(
        "/sw/sw.js", "text/javascript",
        "oninstall = e => e.waitUntil(caches.open('v1').then(c => c.put('/sw/kept', new Response("
        "'kept page', { headers: { 'Content-Type': 'text/html' } })))); onactivate = e => "
        "e.waitUntil(clients.claim()); onfetch = e => { const u = new URL(e.request.url); if "
        "(u.pathname == '/sw/made') e.respondWith(new Response('made up')); else if (u.pathname =="
        " '/sw/kept') e.respondWith(caches.match('/sw/kept')) }");
    serve("/sw/page", "text/html",
          "<script>navigator.serviceWorker.register('/sw/sw.js').then(() => "
          "navigator.serviceWorker.ready).then(() => document.title = 'ready')</script>");
    go("~h~/sw/page");
    expect("document.title", "ready");
    expect("!!navigator.serviceWorker.controller", "true");
    js("fetch('/sw/made').then(r => r.text()).then(t => document.title = t)");
    expect("document.title", "made up");
    server_offline(true);
    go("~h~/sw/kept");
    expect("document.body.innerText", "kept page");
    server_offline(false);
    js("navigator.serviceWorker.getRegistrations().then(r => r.forEach(x => x.unregister()))");
}

/**
 * Media that is missing, damaged or silent reports it and does not stop the page.
 * @return (void)
 */
static void media(void) {
    serve_bytes("/bad.mp4", "video/mp4",
                S("\0\0\0\x18"
                  "ftypmp42\xff\xff\xff\xffmoov"));
    show("<video id=v src=/bad.mp4 width=200 height=100 controls></video><audio id=a src=/none.mp3>"
         "</audio><video id=e></video>");
    expect("!!v.error && !!a.error && e.error === null", "true");
    js("e.play().catch(x => document.title = x.name)");
    expect("document.title", "NotAllowedError");
    expect("v.offsetWidth + 'x' + v.offsetHeight", "200x100");
}

/**
 * print() shows the preview over the page and comes back when the user is done, also for a script
 * that no click has started.
 * @return (void)
 */
static void printing(void) {
    show("<p>on paper");
    js("window.log = []; onbeforeprint = () => log.push('before'); onafterprint = () => "
       "log.push('after'); setTimeout(() => { print(); log.push('on') }, 0)");
    see_ask("ax", "AXHeading \"Print\"");
    expect("document.querySelectorAll('canvas, img').length > 0", "true");
    key("esc");
    expect("log.join()", "before,after,on");
}

/**
 * Errors are reported once, where they belong, and do not stop the scripts after them.
 * @return (void)
 */
static void errors(void) {
    show("<script>window.log = []; onerror = (m, u, l) => { log.push(l); return true }; "
         "onunhandledrejection = e => { log.push(e.reason); e.preventDefault() }</script><script>\n"
         "null.x</script><script>syntax error here</script><script>Promise.reject('r'); "
         "log.push('on')</script><script src=/none.js></script>");
    expect("log.length >= 4 && log.includes('on') && log.includes('r')", "true");
}

/**
 * Modules: in a circle, missing, and loaded late.
 * @return (void)
 */
static void modules(void) {
    serve("/a.mjs", "text/javascript",
          "import { b } from './b.mjs'; export const a = 1; export "
          "const sum = () => a + b;");
    serve("/b.mjs", "text/javascript", "import { a } from './a.mjs'; export const b = 2;");
    show(
        "<script type=module>import { sum } from '/a.mjs'; const e = await import('/no.mjs').catch("
        "e => e.name); document.title = sum() + e + import.meta.url.includes('/page/')</script>");
    expect("document.title", "3TypeErrortrue");
}

static const Case cases[] = {
    RUN("loop without end", endless_loop),
    RUN("loops that hide", hidden_loops),
    RUN("storm of timers", timer_storm),
    RUN("recursion", recursion),
    RUN("too much memory at once", too_much_memory),
    RUN("memory hog", memory_hog),
    RUN("gigantic document", gigantic),
    RUN("changes from inside", reentrant),
    RUN("canvas", canvas),
    RUN("canvas, odd numbers", canvas_odd),
    RUN("workers", workers),
    RUN("workers refused", workers_refused),
    RUN("service worker", service_worker),
    RUN("media", media),
    RUN("printing", printing),
    RUN("errors", errors),
    RUN("modules", modules),
    PAGE("WebAssembly", "<p>",
         "new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array([0, "
         "97, 115, 109, 1, 0, 0, 0, 1, 7, 1, 96, 2, 127, 127, 1, 127, 3, 2, 1, 0, 7, 5, 1, 1, 43, "
         "0, 0, 10, 9, 1, 7, 0, 32, 0, 32, 1, 106, 11]))).exports['+'](40, 2)",
         "42"),
    PAGE("WebAssembly damaged",
         "<script>try { new WebAssembly.Module(new Uint8Array([0, 97, 115, "
         "109, 1, 0, 0, 0, 1, 255, 255, 255, 255, 15])) } catch (e) { document.title = e.name }"
         "</script>",
         "document.title", "CompileError"),
    PAGE("structured clone",
         "<script>const a = { d: new Date(0), m: new Map([[1, { x: 1n }]]) }; "
         "a.self = a; const b = structuredClone(a); document.title = [b.self === b, "
         "b.m.get(1).x === 1n, b.d.getTime()].join()</script>",
         "document.title", "true,true,0"),
    PAGE("order of scripts",
         "<script>window.o = []</script><script defer src=\"data:text/javascript,"
         "o.push('defer')\"></script><script>o.push(1)</script><script type=module>o.push('module')"
         "</script><script>o.push(2)</script>",
         "o.join()", "1,2,defer,module"),
    PAGE("document.write",
         "<script>document.write('<p id=w>written<scr' + 'ipt>window.x = 1</scr' + "
         "'ipt>'); window.y = window.x</script>",
         "w.innerText + y", "written1"),
    PAGE("time zone and language", "<p>", "new Date(0).getTimezoneOffset() + navigator.language",
         "0en-US"),
    PAGE("observers",
         "<div id=d style='width:10px'></div><script>window.l = []; new ResizeObserver("
         "e => l.push('r' + e[0].contentRect.width)).observe(d); new IntersectionObserver(e => "
         "l.push('i' + e[0].isIntersecting)).observe(d)</script>",
         "l.sort().join()", "itrue,r10"),
    PAGE("shadow trees",
         "<div id=h><template shadowrootmode=open><style>p{color:rgb(9,9,9)}</style>"
         "<p>in <slot></slot></p></template>slotted</div><p id=o>o</p>",
         "getComputedStyle(h.shadowRoot.querySelector('p')).color == 'rgb(9, 9, 9)' && "
         "getComputedStyle(o).color != 'rgb(9, 9, 9)'",
         "true"),
    PAGE("crypto",
         "<script>crypto.subtle.digest('SHA-256', new TextEncoder().encode('abc')).then(d "
         "=> document.title = [...new Uint8Array(d)].slice(0, 3).join())</script>",
         "document.title", "186,120,22"),
};

SUITE_MAIN("scripts", cases)
