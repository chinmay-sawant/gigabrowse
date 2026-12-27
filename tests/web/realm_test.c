#include "os.h"
#include "web_test.h"

/**
 * Test frames and windows that share one runtime, same-origin and not.
 * @return (int)
 */
int main(void) {
    wt_run(
        "frames",
        "<body><iframe name=k id=f srcdoc='<p id=p>in</p><script>var here = "
        "1</script>'></iframe><script>onload = () => {\n"
        "const w = f.contentWindow, d = f.contentDocument; const el = f; ok(w !== window && "
        "w.Array !== Array, 'window'); eq(w.here, 1, 'its scripts ran'); ok(w.parent === window && "
        "w.top === window && w.frameElement === f, 'family');\n"
        "eq(window[0], w, 'by index'); eq(window.k, w, 'by name'); eq(frames.length, 1, "
        "'length');\n"
        "ok(d.body instanceof w.HTMLElement && !(d.body instanceof HTMLElement), 'interfaces "
        "belong to their realm'); eq(d.getElementById('p').textContent, 'in', 'content');\n"
        "const n = document.importNode(d.getElementById('p'), true); ok(n instanceof "
        "HTMLParagraphElement, 'imported node'); const a = "
        "document.adoptNode(d.getElementById('p')); eq(a.ownerDocument, document, 'adopted');\n"
        "let e; try { w.document.body.appendChild({}); } catch (x) { e = x; } ok(e instanceof "
        "w.TypeError, 'errors come from the realm of the function');\n"
        "try { Node.prototype.removeChild.call(d.body, document.body); } catch (x) { e = x; } ok(e "
        "instanceof DOMException && !(e instanceof w.DOMException), 'even on a foreign node');\n"
        "const g = w.eval('(function() { return this === window })'); ok(g(), 'this of a foreign "
        "sloppy function');\n"
        "w.eval(\"onmessage = e => { parent.ok(e.source === parent && e.origin === "
        "'http://example.test', 'postMessage'); e.source.postMessage(e.data + 1, '*'); }\"); "
        "w.postMessage(1);\n"
        "window.onmessage = m => { eq(m.data, 2, 'and back'); eq(m.source, w, 'source'); "
        "f.remove(); eq(window.length, 0, 'gone'); eq(el.contentWindow, null, 'no window'); "
        "eq(w.closed, true, 'closed'); eq(w.here, 1, 'its globals stay'); done(); }; };</script>");
    wt_run("cross origin",
           "<body><iframe id=f src='data:text/html,<script>onmessage = e => "
           "parent.postMessage([origin, e.origin], \"*\")</script>'></iframe><script>onload = () "
           "=> { const w = f.contentWindow; eq(f.contentDocument, null, 'no document');\n"
           "let e; try { w.document; } catch (x) { e = x; } ok(e instanceof DOMException && e.name "
           "=== 'SecurityError', 'blocked'); try { e = 0; w.location.href; } catch (x) { e = x; } "
           "eq(e.name, 'SecurityError', 'location');\n"
           "ok(w.parent === window && w.length === 0 && w.closed === false && typeof w.postMessage "
           "=== 'function' && w.then === undefined, 'what is allowed'); "
           "eq(Object.getPrototypeOf(w), null, 'no prototype');\n"
           "onmessage = m => { eq(m.origin, 'null', 'opaque origin'); eq(m.data[1], "
           "'http://example.test', 'sender'); done(); }; w.postMessage(0, '*'); };</script>");
    wt_run("open and write",
           "<body><iframe id=f></iframe><script>const d = f.contentDocument, w = f.contentWindow; "
           "w.kept = 1; d.addEventListener('x', () => ok(false, 'listener survived open')); "
           "d.open(); d.write('<title>t</title><b>x'); d.close();\n"
           "eq(d, f.contentDocument, 'same document'); eq(w.kept, 1, 'same window'); eq(d.title, "
           "'t', 'title'); eq(d.body.innerHTML, '<b>x</b>', 'body'); d.dispatchEvent(new "
           "Event('x')); done();</script>");
    Page* p = wt_page("<body></body>");
    fake_run(p, 200, NULL);
    for (int i = 0; i < 30; i++) {
        wt_eval(p, "{ const f = document.createElement('iframe'); document.body.append(f); "
                   "f.contentWindow.x = document.body; f.contentDocument.body.y = window; "
                   "f.contentWindow.setTimeout(() => ok(false, 'a timer of a removed frame ran'), "
                   "1); f.remove(); }");
        fake_run(p, 3, NULL);
    }
    for (int i = 0; i < 600 && web_rt(p->rt)->webs.n > 3; i++) {
        js_gc(p->rt);
        web_run_timers(p->web, now_ms());
        os_sleep(2);
    }
    CHECK(web_rt(p->rt)->webs.n <= 3);
    wt_free(p);
    TEST_DONE();
}
