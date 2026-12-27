#include "web_test.h"

#define THEN                                                                                       \
    "const once = (f, times = 1) => Object.defineProperty(Object.prototype, 'then', "              \
    "{configurable: true, get() { if (times-- > 0) f(); }}), over = () => { delete "               \
    "Object.prototype.then; };\n"

/**
 * Test streams whose reads are settled while script errors, releases or fills them.
 * @return (void)
 */
static void streams(void) {
    wt_run("a stream that fails while two reads are answered",
           "<script>" THEN
           "let c; const s = new ReadableStream({type: 'bytes', start(x) { c = x; }}), r = "
           "s.getReader({mode: 'byob'}); const seen = [];\n"
           "for (let i = 0; i < 2; i++) r.read(new Uint8Array(4)).then(v => seen.push(v.done), "
           "e => seen.push(String(e)));\n"
           "once(() => { c.error('stop'); gc(); }); c.enqueue(new Uint8Array(8)); over();\n"
           "r.read(new Uint8Array(4)).catch(e => { seen.push('last ' + e); }); gc();\n"
           "setTimeout(() => { eq(seen.join(), 'stop,false,last stop', 'answers'); done(); "
           "}, 5);</script>");
    wt_run("a reader that lets go while two reads are answered",
           "<script>" THEN
           "let c; const s = new ReadableStream({type: 'bytes', start(x) { c = x; }}); let r = "
           "s.getReader({mode: 'byob'}); const seen = [];\n"
           "for (let i = 0; i < 2; i++) r.read(new Uint8Array(4)).then(v => seen.push(v.done), "
           "e => seen.push(e.name));\n"
           "once(() => { r.releaseLock(); r = s.getReader({mode: 'byob'}); }); c.enqueue(new "
           "Uint8Array(8)); over();\n"
           "r.read(new Uint8Array(3)).then(v => seen.push(v.value.length)); c.enqueue(new "
           "Uint8Array(3)); setTimeout(() => { eq(seen.join(), 'TypeError,false,3', 'answers'); "
           "done(); }, 5);</script>");
    wt_run("a request for a view that another read took",
           "<script>" THEN
           "let c, q; const s = new ReadableStream({type: 'bytes', autoAllocateChunkSize: 16, "
           "start(x) { c = x; }}), r = s.getReader(); let n = 0;\n"
           "for (let i = 0; i < 3; i++) r.read().then(() => n++, () => n++);\n"
           "once(() => { q = c.byobRequest; }, 9); for (let i = 0; i < 3; i++) c.enqueue(new "
           "Uint8Array(4)); over(); gc();\n"
           "for (let i = 0; i < 4; i++) try { q && q.respond(4); } catch {}\n"
           "for (let i = 0; i < 4; i++) { r.read().catch(() => 0); try { c.byobRequest.respond(2); "
           "} catch {} }\n"
           "setTimeout(() => { eq(n, 3, 'answers'); done(); }, 5);</script>");
}

/**
 * Test clones that have less than the original: shadow trees that stay behind, no children.
 * @return (void)
 */
static void clones(void) {
    wt_run(
        "a clone without the shadow tree",
        "<body><script>customElements.define('x-p', class extends HTMLParagraphElement {}, "
        "{extends: 'p'}); customElements.define('x-q', class extends HTMLElement {});\n"
        "const h = document.createElement('div'); h.attachShadow({mode: 'open'}).innerHTML = "
        "'<p is=x-p>1</p><x-q></x-q>'.repeat(20); for (let i = 0; i < 20; i++) "
        "h.append(document.createElement('template'), 'text');\n"
        "const c = h.cloneNode(true); eq(c.shadowRoot, null, 'no shadow tree'); "
        "eq(c.childNodes.length, 40, 'children'); eq(c.lastChild.data, 'text', 'text');\n"
        "const t = document.createElement('template'); t.innerHTML = '<p is=x-p></p><x-q></x-q>'; "
        "t.append('light'); eq(t.cloneNode(false).content.childNodes.length, 0, 'no contents'); "
        "document.body.append(t.cloneNode(true).content.cloneNode(true)); "
        "eq(document.body.lastChild.localName, 'x-q', 'order');\n"
        "const s = document.createElement('div'); s.attachShadow({mode: 'open', clonable: true})"
        ".innerHTML = '<x-q><b>1</b></x-q>'; s.append('light', document.createElement('x-q')); "
        "const d = s.cloneNode(false); eq(d.shadowRoot.firstChild.firstChild.localName, 'b', "
        "'a shadow tree comes along'); eq(d.firstChild, null, 'its children do not'); "
        "done();</script>");
}

/**
 * Test shapes that no page draws: questions about them have answers.
 * @return (void)
 */
static void shapes(void) {
    wt_run("shapes without a page",
           "<body><script>const e = document.createElementNS('http://www.w3.org/2000/svg', "
           "'rect'); eq(e.isPointInFill({x: 1}), false, 'fill'); eq(e.isPointInStroke({x: 1}), "
           "false, 'stroke'); eq(e.getTotalLength(), 0, 'length'); throws(() => "
           "e.getPointAtLength(1), \"InvalidStateError: Failed to execute 'getPointAtLength' on "
           "'SVGGeometryElement': The element's path is empty.\", 'point'); done();</script>");
}

/**
 * Test elements that go away while something of the page still knows them.
 * @return (void)
 */
static void elements(void) {
    wt_run("handlers that bodies gave the window",
           "<body><script>\n"
           "for (let i = 0; i < 50; i++) { const b = document.createElement(i & 1 ? 'body' : "
           "'frameset'); b.setAttribute('onstorage', 'globalThis.came = ' + i); "
           "b.setAttribute('onoffline', 'globalThis.off = ' + i); }\n"
           "let turns = 0; const later = () => { gc(); for (let i = 0; i < 99; i++) "
           "document.createElement('p').title = 'x'.repeat(200); if (++turns < 20) return "
           "setTimeout(later, 2);\n"
           "dispatchEvent(new Event('storage')); eq(globalThis.came, 49, 'the last one'); "
           "eq(typeof onoffline, 'function', 'its text is compiled'); done(); }; later();"
           "</script>");
}

void gc_collect(JSRuntime* rt);

/**
 * Test observers that the last collection found dead, and that were not swept yet when others are
 * called: the callback of one of these sweeps.
 * @return (void)
 */
static void unswept(void) {
    static const char* const kinds[] = {"ResizeObserver", "IntersectionObserver"};
    for (size_t i = 0; i < ARRAY_LEN(kinds); i++) {
        Page* p = wt_page("<body><p>text</p></body>");
        char js[1000];
        fake_run(p, 200, NULL);
        snprintf(js, sizeof js,
                 "globalThis.n = 0; globalThis.keep = new %s(() => { n++; gc(); for (let i = 0; i "
                 "< 3000; i++) new Blob(['x']); }); keep.observe(document.querySelector('p'));"
                 "(() => { for (let i = 0; i < 400; i++) new %s(() => { n += 1000; })"
                 ".observe(document.createElement('div')); })()",
                 kinds[i], kinds[i]);
        wt_eval(p, js);
        wt_eval(p, "(function f(n) { return n ? f(n - 1) + 1 : 0; })(300)");
        gc_collect(p->rt);
        web_run_observers(p->web);
        fake_run(p, 100, NULL);
        wt_eval(p, "ok(n < 1000, 'the dead are not called'); ok(true, 'alive')");
        wt_free(p);
    }
}

/**
 * Test an index over lists with holes, whose prototype ends the transaction when it is asked.
 * @return (void)
 */
static void holes(void) {
    static const char* const makes[] = {
        "s.createIndex('t', 't', {multiEntry: true}); s.put({t: [, 5]}, 1);",
        "s.put({t: [, 5]}, 1); s.createIndex('t', 't', {multiEntry: true});"};
    for (size_t i = 0; i < ARRAY_LEN(makes); i++) {
        char html[1500];
        snprintf(html, sizeof html,
                 "<body><script>let asked = 0; const o = indexedDB.open('holes%zu', 1);"
                 "o.onupgradeneeded = () => { const s = o.result.createObjectStore('s'); %s"
                 "Object.defineProperty(Array.prototype, 0, {configurable: true, set() {}, get() { "
                 "asked++; o.transaction.abort(); return 7; }}); };"
                 "o.onerror = () => { ok(false, 'opened'); done(); };"
                 "o.onsuccess = () => { eq(asked, 0, 'nobody asks the prototype');"
                 "delete Array.prototype[0]; const r = o.result.transaction('s').objectStore('s')"
                 ".index('t').count(); r.onsuccess = () => { eq(r.result, 1, 'one key'); done(); "
                 "}; };</script>",
                 i, makes[i]);
        wt_run("an index over lists with holes", html);
    }
}

/**
 * Run all.
 * @return (int)
 */
int main(void) {
    streams();
    elements();
    shapes();
    clones();
    unswept();
    holes();
    TEST_DONE();
}
