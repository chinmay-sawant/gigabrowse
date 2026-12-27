#include "engine.h"
#include "../js/wasm_mod.h"
#include "server.h"

static Route routes[] = {
    {"/", "text/html", "<title>page</title>", 0, 0, NULL, 0},
    {"/big.wasm", "application/wasm", "@binary", 0, 0, NULL, 150000},
    {"/slow.wasm", "application/wasm", "@binary", 0, 0, NULL, -150000},
    {"/bad.wasm", "application/wasm", "this is no module", 0, 0, NULL, 6},
    {.path = NULL},
};

/**
 * Run an async function body and compare what it returns, as text, within fifteen seconds.
 * @param p (Page*)
 * @param body (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void gives(Page* p, const char* body, const char* want) {
    Buf run = {0}, got = {0};
    buf_printf(&run,
               "window.out = undefined; (async () => { %s })().then(v => out = String(v), e => out "
               "= e.name + ': ' + e.message); 0",
               body);
    page_eval(p, buf_str(&run), &got);
    f64 end = now_ms() + 15000;
    do {
        page_step(p, 20);
        got.n = 0;
        page_eval(p, S("window.out === undefined ? '...' : out"), &got);
    } while (str_eq(buf_str(&got), S("...")) && now_ms() < end);
    CHECK_STR(buf_str(&got), str_c(want));
    buf_free(&run);
    buf_free(&got);
}

/**
 * Test downloads of modules.
 * @return (int)
 */
int main(void) {
    srv_binary = large(2000, 2000);
    srv_start(routes);
    Browser* b = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    Page* p    = page_new(b, &(PageHost){0}, 800, 600, 1);
    Buf u      = {0};
    buf_printf(&u, "http://localhost:%d/", srv_port);
    page_navigate(p, buf_str(&u));
    CHECK(page_run(p, 8000));
    gives(p,
          "const r = await WebAssembly.instantiateStreaming(fetch('/big.wasm')); return "
          "r.instance.exports.f(1)",
          "41");
    gives(p,
          "const r = await fetch('/slow.wasm'), m = WebAssembly.compileStreaming(r); await "
          "Promise.resolve(); await 0; const used = r.bodyUsed; let twice; try { await r.text() } "
          "catch (e) { twice = e.name } return [used, twice, new WebAssembly.Instance(await "
          "m).exports.f(2)]",
          "true,TypeError,42");
    gives(p,
          "try { await WebAssembly.compileStreaming(fetch('/bad.wasm')) } catch (e) { return "
          "[e.name, e.message.split(':')[0]] }",
          "CompileError,WebAssembly.compileStreaming()");
    gives(p,
          "const c = new AbortController(), m = WebAssembly.compileStreaming(await "
          "fetch('/slow.wasm', {signal: c.signal})); setTimeout(() => c.abort(), 200); return "
          "m.then(() => 'compiled', e => e.name)",
          "AbortError");
    gives(p,
          "const all = await Promise.all([...Array(9)].map((x, i) => "
          "WebAssembly.instantiateStreaming(fetch('/slow.wasm?' + i)))); return all.map(r => "
          "r.instance.exports.f(0)).join()",
          "40,40,40,40,40,40,40,40,40");
    gives(p,
          "const all = await (await fetch('/big.wasm')).arrayBuffer(); for (let i = 0; i < 6; i++) "
          "{ const f = document.createElement('iframe'); f.src = '/'; "
          "await new Promise(r => { f.onload = r; document.body.append(f) }); const w = "
          "f.contentWindow; w.WebAssembly.compileStreaming(w.fetch('/slow.wasm')); await new "
          "Promise(r => setTimeout(r, 100)); f.remove() } return (await "
          "WebAssembly.instantiate(all)).instance.exports.f(1)",
          "41");
    Buf got = {0};
    page_eval(p, S("WebAssembly.compileStreaming(fetch('/slow.wasm')); 0"), &got);
    for (int i = 0; i < 10; i++)
        page_step(p, 20);
    page_free(p);
    browser_free(b);
    buf_free(&got);
    buf_free(&u);
    TEST_DONE();
}
