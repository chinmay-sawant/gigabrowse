#include "os.h"
#include "web_test.h"

/**
 * Count the trees that are not in the document.
 * @param d (Document*)
 * @return (size_t)
 */
static size_t detached(Document* d) {
    size_t n = 0;
    for (Node* r = doc_next_detached(d, NULL); r; r = doc_next_detached(d, r))
        n++;
    return n;
}

/**
 * Test what garbage collection keeps and frees in the DOM.
 * @return (int)
 */
int main(void) {
    wt_run(
        "identity",
        "<div id=d><p><b>x</b></p></div><script>\n"
        "let b = document.querySelector('b'); b.tag = 'kept'; b = null; gc();\n"
        "eq(document.querySelector('b').tag, 'kept', 'an expando on an attached node survives');\n"
        "let n = 0; document.querySelector('p').addEventListener('x', () => n++); gc(); "
        "document.querySelector('p').dispatchEvent(new Event('x')); eq(n, 1, 'listeners "
        "survive');\n"
        "let kid; { const t = document.createElement('div'); t.root = 1; t.innerHTML = "
        "'<i><u></u></i>'; kid = t.querySelector('u'); } gc();\n"
        "eq(kid.parentNode.parentNode.root, 1, 'a descendant keeps its detached tree with "
        "expandos');\n"
        "const list = document.getElementsByTagName('b'); gc(); ok(list[0].tag === 'kept' && list "
        "=== document.getElementsByTagName('b'), 'collections');\n"
        "const a = d.attributes[0]; a.x = 1; gc(); ok(d.getAttributeNode('id') === a && "
        "d.attributes[0].x === 1, 'attributes');\n"
        "const rs = []; for (let i = 0; i < 200; i++) rs.push(new "
        "WeakRef(document.createElement('div')));\n"
        "setTimeout(() => { gc(); ok(rs.filter(r => r.deref()).length < 20, 'detached elements "
        "without references go'); done(); }, 1);\n"
        "</script>");

    Page* p = wt_page("<body></body>");
    fake_run(p, 200, NULL);
    wt_eval(p, "globalThis.f = function() { for (let i = 0; i < 500; i++) { const d = "
               "document.createElement('div'); d.innerHTML = '<p>a<b>c</b></p>'; d.self = d; "
               "d.onclick = () => d; } }; f();");
    size_t before = detached(p->doc);
    js_gc(p->rt);
    for (int i = 0; i < 40; i++) {
        js_gc(p->rt);
        web_run_timers(p->web, now_ms());
        os_sleep(2);
    }
    CHECK(before >= 500);
    CHECK(detached(p->doc) < 30);
    wt_eval(p, "globalThis.keep = (() => { const d = document.createElement('div'); d.innerHTML = "
               "'<p><b></b></p>'.repeat(100); return d.lastChild.firstChild; })();");
    size_t with = detached(p->doc);
    for (int i = 0; i < 3; i++) {
        js_gc(p->rt);
        web_run_timers(p->web, now_ms());
    }
    CHECK(detached(p->doc) > 0 && with > 0);
    wt_eval(p, "ok(keep.parentNode.parentNode.childNodes.length === 100, 'the whole tree is "
               "there'); keep = null");

    wt_eval(p, "for (let i = 0; i < 100; i++) { const d = new DOMParser().parseFromString('<p>x', "
               "'text/html'); d.body.me = d; }");
    for (int i = 0; i < 600; i++) {
        js_gc(p->rt);
        web_run_timers(p->web, now_ms());
        os_sleep(3);
        if (web_rt(p->rt)->docs.n < 5)
            break;
    }
    CHECK(web_rt(p->rt)->docs.n < 5);
    wt_free(p);
    TEST_DONE();
}
