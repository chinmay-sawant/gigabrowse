#include "web_test.h"

#define BYTES                                                                                      \
    "const add = new Uint8Array([0,97,115,109,1,0,0,0,1,7,1,96,2,127,127,1,127,3,2,1,0,7,7,1,3,"   \
    "97,100,100,0,0,10,9,1,7,0,32,0,32,1,106,11]);\n"                                              \
    "const imp = new Uint8Array([0,97,115,109,1,0,0,0,1,4,1,96,0,0,2,7,1,1,109,1,102,0,0,8,1,0]);" \
    "\nconst res = (b, type = 'application/wasm', o = {}) => new Response(b, {...o, headers: "     \
    "{'Content-Type': type}});\n"                                                                  \
    "const fails = async (p, type, part, what) => { let e; try { await p; } catch (x) { e = x; } " \
    "ok(e instanceof type, what + ': ' + e); ok(String(e).includes(part), what + ': ' + e); };\n"

/**
 * Test streaming compilation and modules in workers.
 * @return (int)
 */
int main(void) {
    wt_run(
        "streaming compilation",
        "<body><script>\n" BYTES
        "(async () => { const m = await WebAssembly.compileStreaming(res(add)); ok(m instanceof "
        "WebAssembly.Module, 'a module'); const r = await "
        "WebAssembly.instantiateStreaming(Promise.resolve(res(add, 'Application/WASM')), {}); "
        "eq(r.instance.exports.add(2, 40), 42, 'call'); ok(r.module instanceof "
        "WebAssembly.Module, 'the pair');\n"
        "let n = 0; await WebAssembly.instantiateStreaming(res(imp), {m: {f() { n++; }}}); "
        "eq(n, 1, 'the start function ran');\n"
        "await fails(WebAssembly.instantiateStreaming(res(imp)), TypeError, 'Imports', 'no "
        "imports');\n"
        "await fails(WebAssembly.compileStreaming(res(add, 'text/plain')), TypeError, 'MIME', "
        "'type'); await fails(WebAssembly.compileStreaming(res(add, 'application/wasm; a=b')), "
        "TypeError, 'MIME', 'parameters'); await fails(WebAssembly.compileStreaming(res(add, "
        "undefined, {status: 404})), TypeError, 'ok', 'status');\n"
        "await fails(WebAssembly.compileStreaming(res(add.slice(0, 30))), "
        "WebAssembly.CompileError, 'compileStreaming', 'cut short'); await "
        "fails(WebAssembly.compileStreaming(5), TypeError, 'Response', 'no response');\n"
        "const used = res(add); await used.arrayBuffer(); await "
        "fails(WebAssembly.compileStreaming(used), TypeError, '', 'used body'); await "
        "fails(WebAssembly.compileStreaming(Promise.reject(new RangeError('x'))), RangeError, "
        "'x', 'rejected source');\n"
        "const url = URL.createObjectURL(new Blob([add], {type: 'application/wasm'})); eq((await "
        "WebAssembly.instantiateStreaming(fetch(url))).instance.exports.add(1, 2), 3, 'fetch');\n"
        "done(); })().catch(e => { ok(false, e.stack); done(); });</script>");
    wt_run(
        "modules in workers",
        "<body><script>\n" BYTES "const src = `onmessage = async e => { const r = [new "
        "WebAssembly.Instance(e.data).exports.add(3, 4)]; const s = await "
        "WebAssembly.instantiateStreaming(fetch('${URL.createObjectURL(new Blob([add], {type: "
        "'application/wasm'}))}')); r.push(s.instance.exports.add(5, 6)); postMessage([r, "
        "e.data]); }`;\n"
        "const w = new Worker(URL.createObjectURL(new Blob([src]))); w.onerror = e => { ok(false, "
        "e.message); done(); }; w.onmessage = e => { eq(e.data[0].join(), '7,11', 'calls in the "
        "worker'); ok(e.data[1] instanceof WebAssembly.Module, 'and back'); w.terminate(); "
        "done(); };\n"
        "w.postMessage(new WebAssembly.Module(add));\n"
        "const c = structuredClone(new WebAssembly.Module(add)); eq(new "
        "WebAssembly.Instance(c).exports.add(1, 1), 2, 'structuredClone');\n"
        "let e; try { structuredClone(new WebAssembly.Memory({initial: 1})); } catch (x) { e = x; "
        "} eq(e && e.name, 'DataCloneError', 'a memory is not cloned');\n"
        "</script>");
    wt_run(
        "a large module compiles beside the page",
        "<body><script>\n"
        "const leb = v => { const r = []; do { r.push(v & 127 | (v > 127 ? 128 : 0)); v >>= 7 } "
        "while (v); return r }, sec = (id, b) => [id, ...leb(b.length), ...b];\n"
        "const big = (n, last) => { const one = [0, 32, 0, 65, 1, 106, 65, 2, 106, 11], bodies = "
        "leb(n); for (let i = 0; i < n; i++) { const f = i == n - 1 ? last : one; "
        "bodies.push(f.length); for (const b of f) bodies.push(b) } return new Uint8Array([0, 97, "
        "115, 109, 1, 0, 0, 0, ...sec(1, [1, 96, 1, 127, 1, 127]), ...sec(3, [...leb(n), "
        "...Array(n).fill(0)]), ...sec(7, [1, 1, 102, 0, 0]), ...sec(10, bodies)]) };\n"
        "const good = [0, 32, 0, 11], bad = [0, 11];\n"
        "(async () => { let order = ''; const p = WebAssembly.instantiate(big(3000, good)).then(r "
        "=> { order += 'm'; return r }); order += 's'; const r = await p; eq(order, 'sm', "
        "'later'); eq(r.instance.exports.f(39), 42, 'call'); const c = await "
        "WebAssembly.compileStreaming(new Response(big(3000, good), {headers: {'Content-Type': "
        "'application/wasm'}})); eq(new WebAssembly.Instance(c).exports.f(1), 4, 'streaming'); "
        "let e; try { await WebAssembly.compile(big(3000, bad)) } catch (x) { e = x } ok(e "
        "instanceof WebAssembly.CompileError && String(e).includes('#2999'), 'the bad one: ' + "
        "e);\n"
        "for (let i = 0; i < 8; i++) { const f = document.createElement('iframe'); "
        "document.body.append(f); f.contentWindow.WebAssembly.compile(big(3000, good)); "
        "f.remove() } await new Promise(r => setTimeout(r, 100)); "
        "eq((await WebAssembly.instantiate(big(3000, good))).instance.exports.f(0), 3, 'after "
        "frames went'); done() })().catch(e => { ok(false, e.stack); done() });</script>");
    TEST_DONE();
}
