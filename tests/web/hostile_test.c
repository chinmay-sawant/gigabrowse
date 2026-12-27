#include "../child.h"
#include "../js/hostile_world.h"
#include "web_test.h"

static const char page[] =
    "<!doctype html><style>p{color:red}</style><body><div id=a><p id=b>one<b>two</b></p><ul><li>1"
    "<li>2<li>3</ul></div><form id=f><input name=i value=v><select><option>x<option>y</select>"
    "<textarea>t</textarea></form><table id=t><tr><td>1<td>2</table><svg id=s><rect width=9 "
    "/><path d='M0 0L9 9'/></svg><template id=m><i>in</i></template><canvas id=c width=20 "
    "height=20></canvas><video id=v></video><slot></slot></body>";

static const char more[] =
    "(() => { const D = document, all = () => D.querySelectorAll('*'), one = R => { const l = "
    "all(); return l[R(l.length)] || D.body || D.documentElement || D.createElement('i') };const "
    "tags = ['div', 'p', 'input', 'select', 'option', 'iframe', 'template', 'slot', 'x-x', "
    "'details', "
    "'dialog', 'canvas', 'table', 'tr', 'form', 'button', 'svg', 'style', 'script', 'img', "
    "'video', "
    "'textarea', 'label', 'object', 'base', 'link', 'fieldset'];const types = ['click', 'input', "
    "'change', 'focus', 'blur', 'toggle', 'reset', 'submit', 'load', 'error', 'x', 'abort', "
    "'slotchange', "
    "'DOMContentLoaded', 'readystatechange', 'message'];let W = () => {}, defined = false, trap "
    "= 0; const then0 = {configurable: true, get() { if (trap < 400) { trap++; W() } return "
    "undefined "
    "}};const define = () => { if (defined) return; defined = true; try { "
    "customElements.define('x-x', "
    "class extends HTMLElement { constructor() { super(); W() } connectedCallback() { W() } "
    "disconnectedCallback() "
    "{ W() } adoptedCallback() { W() } attributeChangedCallback() { W() } static get "
    "observedAttributes() "
    "{ return ['id', 'class', 'style', 'x'] } }) } catch {} };const source = (R, val, bytes) "
    "=> { const s = {start(c) { ctl = c; if (R(2)) W() }, pull(c) { ctl = c; W(); if (R(2)) "
    "c.enqueue(bytes "
    "? new Uint8Array(1 + R(40)) : val(2)); if (R(9) == 0) c.close() }, cancel() { W() }}; if "
    "(bytes) { s.type = 'bytes'; if (R(2)) s.autoAllocateChunkSize = 1 + R(50) } return s }; "
    "let ctl, reader, stream;const make = (R, wild, val) => { W = wild; define(); switch (R(38)) "
    "{ case 0: case 1: case 2: return one(R); case 3: case 4: { const e = "
    "D.createElement(tags[R(tags.length)]); "
    "if (R(2)) one(R).append(e); return e } case 5: return D.createTextNode('text'); case 6: "
    "{ const r = D.createRange(); try { r.setStart(one(R), 0); r.setEnd(one(R), 0) } catch {} "
    "return r } case 7: return R(2) ? D.createNodeIterator(one(R), -1, () => { wild(); return "
    "1 + R(3) }) : D.createTreeWalker(one(R), -1, {get acceptNode() { wild(); return () => { "
    "wild(); return 1 + R(3) } }}); case 8: { const o = new MutationObserver(() => wild()); "
    "o.observe(one(R), "
    "{subtree: true, childList: true, attributes: true, characterData: true, attributeOldValue: "
    "true}); return o } case 9: case 10: case 11: { stream = new ReadableStream(source(R, val, "
    "R(3))); return stream } case 12: case 13: if (!stream) return; try { reader = "
    "stream.getReader(R(2) "
    "? {mode: 'byob'} : {}) } catch { try { reader && reader.releaseLock() } catch {} } return "
    "reader; case 14: return ctl; case 15: return ctl && ctl.byobRequest; case 16: return R(2) "
    "? new TransformStream({transform(c, k) { wild(); k.enqueue(c) }, flush() { wild() }}) : "
    "new WritableStream({write() { wild() }, close() { wild() }, abort() { wild() }}); case 17: "
    "{ const c = new AbortController(); c.signal.onabort = wild; return R(2) ? c : c.signal } "
    "case 18: return new (R(2) ? CustomEvent : Event)(types[R(types.length)], {bubbles: true, "
    "cancelable: true, composed: true}); case 19: { const e = one(R); "
    "e.addEventListener(types[R(types.length)], "
    "wild, R(2) == 0); return e } case 20: { const e = one(R); return e.childNodes || e } case "
    "21: { const e = one(R); return R(2) ? e.attributes : e.classList } case 22: return "
    "one(R).style "
    "|| D.body; case 23: return D.styleSheets[0] || new CSSStyleSheet; case 24: { const c = "
    "D.createElement('canvas'); "
    "c.width = c.height = 9; return c.getContext('2d') || c } case 25: return new Blob(['ab', "
    "new Uint8Array(9)]); case 26: return new FormData(R(2) && D.forms[0] || undefined); case "
    "27: return R(2) ? new Response('body') : new URLSearchParams('a=1&b=2'); case 28: { const "
    "e = D.createElement('div'); one(R).append(e); return e.attachShadow({mode: 'open'}) } case "
    "29: { const o = new (R(2) ? ResizeObserver : IntersectionObserver)(l => { wild(); l && "
    "l.length "
    "}); for (let i = 1 + R(3); i--;) o.observe(R(2) ? one(R) : D.createElement('div')); return "
    "R(2) ? o : null } case 30: { const c = new MessageChannel; c.port1.onmessage = wild; "
    "c.port2.postMessage([1], "
    "R(4) ? [] : [new MessageChannel().port1]); return R(2) ? c.port1 : c.port2 } case 31: { "
    "const c = new BroadcastChannel('n' + R(2)); if (R(2)) c.onmessage = wild; "
    "c.postMessage(R(9)); "
    "return R(2) ? c : null } case 32: { const c = [new AbortController, new AbortController], "
    "s = AbortSignal.any(c.map(x => x.signal)); s.onabort = wild; "
    "c[0].signal.addEventListener('abort', "
    "wild); setTimeout(() => c[R(2)].abort(), R(9)); return s } case 33: { const q = "
    "indexedDB.open('d' "
    "+ R(3), 1 + R(3)); q.onupgradeneeded = () => { try { wild(); q.result.createObjectStore('s', "
    "{autoIncrement: true}).createIndex('i', 'a') } catch {} }; q.onsuccess = () => { try { const "
    "t = q.result.transaction('s', 'readwrite'), s = t.objectStore('s'); s.put({a: 1}).onsuccess "
    "= wild; s.openCursor().onsuccess = e => { wild(); const c = e.target.result; c && "
    "c.continue() "
    "}; R(3) || t.abort(); R(3) || q.result.close() } catch {} }; return q } case 34: { const "
    "a = new Audio(); a.onerror = a.onabort = a.onemptied = wild; a.src = 'data:audio/wav,x' "
    "+ R(9); R(2) && a.load(); return R(2) ? a : null } case 35: { const a = one(R).animate ? "
    "one(R).animate([{opacity: 0}, {opacity: 1}], R(50)) : null; if (a) { a.onfinish = a.oncancel "
    "= wild; R(3) || a.cancel() } return a } case 36: return navigator.locks.request('l' + R(2), "
    "{ifAvailable: !R(3)}, () => { wild(); return val(3) }).catch(() => 0); default: return R(2) "
    "? D.getSelection() : D.createDocumentFragment() } };const mess = (R, wild, val) => { W = "
    "wild; const e = one(R); switch (R(16)) { case 0: case 1: e.remove(); break; case 2: "
    "e.textContent "
    "= ''; break; case 3: e.innerHTML = '<x-x><b>1</b></x-x><p>2'; break; case 4: "
    "one(R).append(e); "
    "break; case 5: e.dispatchEvent(new Event(types[R(types.length)], {bubbles: true})); break; "
    "case 6: e.setAttribute(['id', 'class', 'style', 'x', 'type', 'name'][R(6)], 'v' + R(9)); "
    "break; case 7: Object.defineProperty(Object.prototype, 'then', then0); break; case 8: delete "
    "Object.prototype.then; break; case 9: case 10: if (ctl) ctl.enqueue(new Uint8Array(1 + "
    "R(40))); "
    "break; case 11: if (reader) reader.read(new Uint8Array(1 + R(30))); break; case 12: if "
    "(reader) "
    "reader.releaseLock(); break; case 13: if (ctl) R(2) ? ctl.error(1) : ctl.close(); break; "
    "case 14: if (ctl && ctl.byobRequest) ctl.byobRequest.respond(1 + R(5)); break; default: "
    "new Document().adoptNode(e) } };return {make, mess, skip: "
    "/\\.(wt_|ok|done|throws|eq|alert|confirm|prompt|debugger|print|stop|exec|location|navigation|"
    "history|assign|reload|Worker|SharedWorker|importScripts)$/} "
    "})()";

/**
 * Interrupt a script once the time at ud has passed.
 * @param ud (void*)
 * @return (bool)
 */
static bool stop(void* ud) { return now_ms() > *(f64*)ud; }

/**
 * Detach a buffer: detach(buffer).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nat_detach(JSCall* c) {
    js_detach_arraybuffer(c->cx, js_argn(c, 0));
    return JS_UNDEFINED;
}

void gc_collect(JSRuntime* rt);

/**
 * Collect garbage: gc(). Every other time what is dead is left lying, as when a script allocates.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nat_gc(JSCall* c) {
    static u32 times;
    (++times & 1 ? gc_collect : js_gc)(js_runtime(c->cx));
    return JS_UNDEFINED;
}

/**
 * Print a line, indented by its first digit: say(text).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nat_say(JSCall* c) {
    Arena a = {0};
    Str s   = js_to_str(c->cx, js_argn(c, 0), &a);
    fprintf(stderr, "%*s" STR_FMT "\n", s.n ? s.p[0] - '0' : 0, "", STR_ARG(str_sub(s, 1, s.n)));
    arena_free(&a);
    return JS_UNDEFINED;
}

/**
 * Run one seed in a fresh page for at most 8 seconds; loud prints each call.
 * @param seed (u32)
 * @param loud (bool)
 * @return (void)
 */
static void one(u32 seed, bool loud) {
    static const char* const stress[] = {"0", "0", "0", "997", "101", "29"};
    setenv("JS_GC_STRESS", stress[seed % ARRAY_LEN(stress)], 1);
    f64 done = now_ms() + 8000, end = done;
    Page* p = wt_page(page);
    fake_run(p, 100, NULL);
    Web* web      = p->web;
    JSContext* cx = web_context(web);
    js_set_interrupt(p->rt, stop, &end);
    js_set_memory_limit(p->rt, 200u << 20);
    JSValue f = js_eval(cx, str_c(hostile_world), S("hostile"), 1, JS_EVAL_SCRIPT);
    JSValue m = js_eval(cx, str_c(more), S("more"), 1, JS_EVAL_SCRIPT);
    if (!js_is_function(f) || !js_is_object(m)) {
        Arena a = {0};
        Str s   = js_to_str(cx, js_take_exception(cx), &a);
        fprintf(stderr, "hostile: " STR_FMT "\n", STR_ARG(s));
        _exit(9);
    }
    JSValue args[5] = {js_int((i32)(seed * 2654435761u)),
                       js_function(cx, S("gc"), nat_gc, 0, 0, NULL),
                       js_function(cx, S("detach"), nat_detach, 1, 0, NULL),
                       loud ? js_function(cx, S("say"), nat_say, 1, 0, NULL) : JS_UNDEFINED, m};
    JSValue step    = js_call(cx, f, JS_UNDEFINED, 5, args);
    if (js_has_exception(cx))
        js_take_exception(cx);
    if (loud && !js_is_function(step))
        fprintf(stderr, "no world\n");
    for (int i = 0; i < 300 && p->web == web && js_is_function(step) && now_ms() < done; i++) {
        end = now_ms() + 100;
        js_call(cx, step, JS_UNDEFINED, 0, NULL);
        if (js_has_exception(cx))
            js_take_exception(cx);
        if (i % 4 == 0) {
            fake_run(p, 5, NULL);
            if (p->web == web)
                web_run_observers(web);
        }
    }
    js_set_interrupt(p->rt, NULL, NULL);
    wt_free(p);
}

/**
 * Run seeds in child processes and report those that crash or hang.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    os_args(&argc, &argv);
    return child_seeds(argc, argv, 4000, one);
}
