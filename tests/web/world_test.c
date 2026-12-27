#include "web_test.h"

static const char key_a, key_b;

/**
 * Tell whether a function was made by the realm of a page and not by a world: foreign(f).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue foreign(JSCall* c) {
    JSValue f = js_argn(c, 0);
    if (!js_is_function(f))
        return JS_FALSE;
    JSContext* cx = js_function_realm(c->cx, f);
    const Web* w  = cx ? js_context_opaque(cx) : NULL;
    return js_bool(w && !w->home);
}

/**
 * Run a script in an isolated world of the page, which has ok, done, gc and foreign too.
 * @param p (Page*)
 * @param key (const void*)
 * @param js (const char*)
 * @return (void)
 */
static void in_world(Page* p, const void* key, const char* js) {
    Web* x        = web_world(p->web, key, false);
    JSContext* cx = web_context(x);
    JSValue g     = js_global(cx);
    js_set(cx, g, S("ok"), js_function(cx, S("ok"), wt_ok, 2, 0, NULL));
    js_set(cx, g, S("done"), js_function(cx, S("done"), wt_finish, 0, 0, NULL));
    js_set(cx, g, S("gc"), js_function(cx, S("gc"), wt_gc, 0, 0, NULL));
    js_set(cx, g, S("foreign"), js_function(cx, S("foreign"), foreign, 1, 0, NULL));
    web_run_script(x, str_c(js), S("world"), 1, NULL);
}

static const char walk[] =
    "function walk(roots) { const seen = new Set(), bad = []; const go = (v, path, depth) => {\n"
    "if (v === null || (typeof v !== 'object' && typeof v !== 'function') || seen.has(v)) return;\n"
    "seen.add(v); if (foreign(v)) { bad.push(path); return; } if (depth > 9) return;\n"
    "let p; try { p = Object.getPrototypeOf(v); } catch (e) {} go(p, path + '.__proto__', depth + "
    "1);\n"
    "let names = []; try { names = Reflect.ownKeys(v); } catch (e) {}\n"
    "for (const k of names) { let d; try { d = Reflect.getOwnPropertyDescriptor(v, k); } catch (e) "
    "{ continue; } if (!d) continue; const at = path + '.' + String(k); go(d.value, at, depth + "
    "1); go(d.get, at + '(get)', depth + 1); go(d.set, at + '(set)', depth + 1); }\n"
    "for (let q = v; q; q = Object.getPrototypeOf(q)) { for (const k of Object.keys(Object"
    ".getOwnPropertyDescriptors(q))) { if (k === 'caller' || k === 'arguments') continue; let x; "
    "try { x = v[k]; } catch (e) { continue; } go(x, path + '.' + k, depth + 1); } if (depth > 5) "
    "break; } };\n"
    "for (const k in roots) go(roots[k], k, 0); return bad; }";

/**
 * Test what the two sides share and what they do not.
 * @return (void)
 */
static void sides(void) {
    Page* p = wt_page(
        "<body><p id=p class=c title=t>text</p><form id=f><input name=i></form><script>"
        "var secret = 'page'; Array.prototype.evil = 1; p.mark = 1; p.click = () => ok(false, "
        "'the page took part'); Element.prototype.getAttribute = () => 'forged'; "
        "document.addEventListener('x', e => { globalThis.heard = e.detail; e.preventDefault(); "
        "}); p.addEventListener('both', e => { globalThis.count = (globalThis.count || 0) + 1; "
        "e.shared = 'page'; ok(e.target === p && e instanceof Event, 'the event of the page'); "
        "});</script>");
    fake_run(p, 200, NULL);
    in_world(
        p, &key_a,
        "ok(typeof secret === 'undefined', 'no variables of the page'); ok([].evil === "
        "undefined, 'prototypes'); const p = document.getElementById('p'); ok(p.mark === "
        "undefined, 'wrappers'); ok(p.getAttribute('title') === 't', 'attributes'); ok(p "
        "instanceof HTMLParagraphElement && p === document.querySelector('p'), 'interfaces');\n"
        "ok(p.getAttributeNode('title') === p.attributes[0] || p.attributes.length === 3, "
        "'attribute nodes'); p.mark = 2; globalThis.mine = 1; let click = 0; "
        "p.addEventListener('click', () => click++); p.click(); ok(click === 1, 'click');\n"
        "ok(document.dispatchEvent(new CustomEvent('x', {detail: {a: [1, 2]}, cancelable: true})) "
        "=== false, 'cancelled by the page');\n"
        "let got = 0; p.addEventListener('both', e => { got++; ok(e.shared === undefined && "
        "e.target === p && e.currentTarget === p && e instanceof Event && "
        "e.composedPath()[0] === p, 'own view of the event'); }); "
        "window.addEventListener('both', e => { got++; ok(e.currentTarget === window && e.target "
        "=== p, 'at the window'); }); p.dispatchEvent(new Event('both', {bubbles: true})); "
        "ok(got === 2, 'both were heard: ' + got);\n"
        "const own = new EventTarget(); own.addEventListener('z', e => { ok(e.composedPath()[0] "
        "=== own, 'an own target'); }); own.dispatchEvent(new Event('z'));\n"
        "new MutationObserver(r => { ok(r[0].target === p && r[0].addedNodes[0] instanceof "
        "HTMLElement, 'records'); globalThis.seen = r.length; }).observe(p, {childList: true});\n"
        "let e; try { eval('1'); } catch (x) { e = x; } ok(e instanceof EvalError, 'no eval');");
    wt_eval(p, "eq(typeof mine, 'undefined', 'no variables of the world'); eq(p.mark, 1, 'marks "
               "stay apart'); eq(JSON.stringify(heard), '{\"a\":[1,2]}', 'data was copied'); "
               "ok(Object.getPrototypeOf(heard) === Object.prototype, 'into this realm'); "
               "eq(count, 1, 'the page heard it once'); eval('var direct = 1'); eq(direct, 1, "
               "'eval of the page'); p.append(document.createElement('b')); let n = 0; "
               "addEventListener('both', () => n++); p.dispatchEvent(new Event('both', {bubbles: "
               "true})); eq(n, 1, 'window listeners');");
    fake_run(p, 50, NULL);
    in_world(p, &key_a,
             "ok(seen === 1, 'observed the page'); ok(mine === 1, 'the world stays'); "
             "globalThis.t = 0; setTimeout(() => { globalThis.t = 1; }, 5); "
             "Promise.resolve().then(() => { ok(document.querySelector('b') instanceof "
             "HTMLElement, 'after a promise'); });"
             "(async () => { await 0; for (const c of document.body.childNodes) if (c.nodeType "
             "=== 1) ok(c instanceof Element && !foreign(c.append), 'lists after a promise'); "
             "})();");
    in_world(p, &key_b,
             "ok(typeof mine === 'undefined', 'worlds do not see each other'); "
             "ok(document.getElementById('p').mark === undefined, 'nor marks');");
    fake_run(p, 100, NULL);
    in_world(p, &key_a,
             "ok(t === 1, 'timers'); for (let i = 0; i < 300; i++) { const e = "
             "document.createElement('i'); e.x = {e}; document.body.append(e); "
             "e.remove(); } gc(); gc(); ok(document.getElementById('p').mark === 2, "
             "'marks live as long as the node');");
    wt_eval(p, "gc(); eq(p.mark, 1, 'after a collection');");
    wt_free(p);
}

/**
 * Test that no function of the page can be reached from an isolated world.
 * @return (void)
 */
static void closed(void) {
    Page* p = wt_page(
        "<body><p id=p onclick='this.x = 1' style='color: red'>text</p><iframe id=g srcdoc=x>"
        "</iframe><img><table><tr><td>1</table><form><input><select><option></select></form>"
        "<script>window.leak = () => 1; document.leak = leak; p.leak = {leak}; onclick = leak; "
        "customElements.define('x-a', class extends HTMLElement {}); document.body.append("
        "document.createElement('x-a')); p.attachShadow({mode: 'open'}).innerHTML = '<b>s'; "
        "window.opener = {leak}; window.name = 'n'; history.replaceState({a: 1}, ''); "
        "document.addEventListener('t', leak);</script>");
    fake_run(p, 300, NULL);
    in_world(p, &key_a, walk);
    in_world(
        p, &key_a,
        "{ const el = document.getElementById('p'); let ev; el.addEventListener('t', e => { ev = "
        "e; }); el.dispatchEvent(new CustomEvent('t', {bubbles: true, composed: true})); const r "
        "= document.createRange(); r.selectNode(el); const bad = walk({window: globalThis, "
        "document, el, ev, range: r, shadow: el.shadowRoot, frame: "
        "document.getElementById('g').contentWindow, x: document.querySelector('x-a'), sel: "
        "getSelection(), it: document.createNodeIterator(document), all: "
        "[...document.querySelectorAll('*')]}); ok(bad.length === 0, 'reached the page: ' + "
        "bad.slice(0, 5).join(' ')); ok(el.onclick === null, 'inline handlers belong to the "
        "page'); el.onclick = () => 2; ok(typeof el.onclick === 'function', 'own handler'); }");
    wt_eval(p, "ok(typeof p.onclick === 'function' && !String(p.onclick).includes('2'), 'the page "
               "keeps its handler'); p.click(); eq(p.x, 1, 'and it runs');");
    wt_free(p);
}

/**
 * Test that a video has one state for all, whoever asks for it first, and that neither side gets an
 * object of the other out of it.
 * @return (void)
 */
static void media(void) {
    Page* p = wt_page("<body><video id=a src='data:video/mp4,x' muted></video><video id=b></video>"
                      "<video id=c><track></video><script>c.addTextTrack('captions');</script>");
    fake_run(p, 100, NULL);
    in_world(p, &key_a,
             "{ const at = id => document.getElementById(id); at('b').volume = .5; "
             "at('c').srcObject = new MediaSource; at('a').load(); at('a').play().catch(() => 0); "
             "ok(at('c').srcObject instanceof MediaSource, 'own source'); }");
    fake_run(p, 300, NULL);
    in_world(p, &key_a, walk);
    in_world(p, &key_a,
             "{ const at = id => document.getElementById(id), bad = walk({a: at('a'), b: at('b'), "
             "c: at('c')}); ok(at('a').error instanceof MediaError && at('a').error.code === 4, "
             "'own error'); ok(bad.length === 0, 'reached the page: ' + bad.slice(0, 5)); }");
    wt_eval(p, "eq(b.volume, .5, 'one volume'); ok(c.srcObject === null, 'a source of others'); "
               "ok(a.error instanceof MediaError, 'the error'); eq(a.error.code, 4, 'its code');");
    wt_free(p);
}

/**
 * Test that a script in a world can stop the wheel at its window, as one of the page can.
 * @return (void)
 */
static void wheel(void) {
    Page* p = wt_page("<body><p id=p>text</p><script>addEventListener('wheel', () => {})</script>");
    const MouseInfo m = {.wheel_y = 50};
    CHECK(web_dispatch_mouse(p->web, &doc_body(p->doc)->n, S("wheel"), &m));
    in_world(p, &key_a,
             "addEventListener('wheel', e => { ok(e.cancelable); e.preventDefault(); }, "
             "{passive: false})");
    CHECK(!web_dispatch_mouse(p->web, &doc_body(p->doc)->n, S("wheel"), &m));
    wt_free(p);
}

/**
 * Test isolated worlds.
 * @return (int)
 */
int main(void) {
    sides();
    closed();
    media();
    wheel();
    TEST_DONE();
}
