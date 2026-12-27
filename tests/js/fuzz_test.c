#include "../shrink.h"
#include "../test.h"
#include "js.h"
#include <stdlib.h>

static const char* const seeds[] = {
    "class A extends Array { #p = 1; static s = 2; static { this.t = super.name; } get #g() { "
    "return this.#p; } m(o) { return #p in o && o.#g; } async *[Symbol.iterator]() { yield* "
    "super.values(); } } new A(1, 2).m(new A);",
    "function f(a, {b = 1, ...c} = {}, [d, , e = d] = [1, 2], ...r) { 'x'; var arguments_ = "
    "arguments; return () => [this, a, b, c, d, e, r, new.target, arguments_.length]; } f(1, {b: "
    "2, q: 3}, 'abc', 4)();",
    "label: for (let i = 0, j = 9; i < j; i++, j--) { switch (i) { case 1: continue label; "
    "default: try { if (i > 3) break label; } finally { j -= 1; } case 2: ; } }",
    "async function* g(x) { try { for await (const y of x) { yield y * 2; } } catch ({message}) { "
    "yield message; } finally { await null; } } (async () => { for await (var z of g([1, "
    "Promise.resolve(2)])) z; })();",
    "var o = {a: 1, get b() { return this.a; }, set b(v) { this.a = v; }, ['c' + 1]: 2, __proto__: "
    "{z: 5}, async d() {}, *e() { yield 1; }}; for (var k in o) delete o[k]; with (o) { z += 1; } "
    "Object.keys(o);",
    "var a = [3, , 1.5, 'x', {}, null]; a[20] = 1; a.length = 7; a.sort((p, q) => p < q ? 1 : -1); "
    "a.splice(1, 2, ...a); a.map(x => [x]).flat().concat(a.slice(-3)).reverse().indexOf(1); "
    "a.fill(0, 2, 5); a.copyWithin(1, 3);",
    "let s = `a${1 + `b${'\\u{1F600}'}`}c`; s = s.split('').join('-').replaceAll('-', "
    "'$&$&').padEnd(40, s).slice(2, -1).toUpperCase(); s.at(-1) + s.normalize() + "
    "String.raw`\\x${s.length}`;",
    "var m = new Map([[1, {}], ['k', 2n ** 70n], [NaN, -0]]); for (var [k, v] of m) { m.delete(k); "
    "if (m.size < 5) m.set(v, k); } new Set([1, 2, 3]).union(new Set([4])).isSupersetOf(new "
    "Set([1]));",
    "x = 5; x ||= 1; x &&= 2; x ?\?= 3; x **= 2; x >>>= 1; x = x?.y?.[0]?.(1) ?? -x ** 0 || typeof "
    "void 0; ({a: x, b: [x = 7]} = {a: 1, b: []}); delete x, !~+-x++;",
    "{ using r = {[Symbol.dispose]() { throw 1; }}; throw 2; } ",
    "eval('var ev = 1; let q = () => ev; q()'); (function() { 'use strict'; return eval('var ev2 = "
    "this; typeof ev2'); })(); new Function('a', 'b = 2', 'return a + b')(1); (0, eval)('ev');",
    "if (1) function h() {} else ; do { var i = (i | 0) + 1; } while (i < 5) while (0); const c = "
    "i > 2 ? /[/\\]]+(?<n>a)|\\k<n>/giu : 0x1F + 0b11 + 1_000.5e-2; <!-- html\n--> x\n;debugger;",
    "var p = new Proxy1(); class B { static async *#x() {} static y = () => B.#x; } "
    "Object.defineProperty(B, 'z', {get() { return 1; }}); B.z = 2; Object.freeze(B); "
    "Object.getOwnPropertyDescriptors(B);",
    "Promise.all([1, new Promise(r => r({then(f) { f(3); }}))]).then(v => { throw v; }).catch(e => "
    "e).finally(() => { }); queue = Promise.any([]);",
    "import d, {e as f} from 'x'; import * as n from 'y'; export {f as g}; export default class {} "
    "export * as q from 'z'; export const w = await 1, u = import.meta; import('m');",
    "function* g() { var x = yield; try { yield x; } finally { yield 9; } } var it = g(); "
    "it.next(); it.next(5); it.return(6); [...it]; Array.from({length: 3}, (_, i) => i ** 2); "
    "Iterator.from([1, 2]).map(x => x).take(1).toArray();",
    "var e = new Error('m', {cause: 1}); e.stack.length; try { null.x; } catch { try { "
    "undefined_name(); } catch (err) { err.name + err.message + err.stack; } } "
    "Error.captureStackTrace(e); (function r() { r(); })();",
};
static const char* const frags[] = {
    "(",
    ")",
    "[",
    "]",
    "{",
    "}",
    ";",
    ",",
    "...",
    "=>",
    "=",
    "?.",
    "??",
    "?",
    ":",
    "`",
    "${",
    "'",
    "\"",
    "/",
    "\\",
    "\n",
    "/*",
    "*/",
    "//",
    "#a",
    "0",
    "-1",
    "1e999",
    "0n",
    "4294967295",
    "2147483648",
    "NaN",
    "null",
    "this",
    "super",
    "super()",
    "new.target",
    "async ",
    "await ",
    "yield ",
    "yield*",
    "let ",
    "const ",
    "var ",
    "function ",
    "function*",
    "class ",
    "extends ",
    "static ",
    "get ",
    "set ",
    "of ",
    "in ",
    "instanceof ",
    "delete ",
    "typeof ",
    "void ",
    "return ",
    "throw ",
    "break ",
    "continue ",
    "if(1)",
    "else ",
    "for(",
    "while(0)",
    "do ",
    "try{",
    "catch{",
    "finally{",
    "switch(1){",
    "case 1:",
    "default:",
    "with(a)",
    "eval('",
    "arguments",
    "'use strict';",
    "using ",
    "import(",
    "export ",
    "\\u0061",
    "\xE2\x80\xA8",
    "\xF0\x9F\x98\x80",
    "\xFF",
    ".length=0",
    "[Symbol.iterator]",
    ".constructor",
    "**",
    "||=",
    ">>>",
    "a.push(a)",
    "[4294967294]",
};
static u64 rs;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    rs ^= rs << 13;
    rs ^= rs >> 7;
    rs ^= rs << 17;
    return (u32)((rs >> 20) % n);
}

/**
 * Append a seed program damaged by one to four random edits.
 * @param b (Buf*)
 * @param seed (const char*)
 * @return (void)
 */
static void mutate(Buf* b, const char* seed) {
    buf_puts(b, str_c(seed));
    for (u32 k = 1 + rnd(4); k; k--) {
        size_t at = rnd((u32)b->n + 1), want = rnd(rnd(4) ? 8 : 60), len = MIN(want, b->n - at);
        Buf r = {0};
        buf_put(&r, b->p, at);
        switch (rnd(5)) {
        case 0:
            buf_puts(&r, str_c(frags[rnd(ARRAY_LEN(frags))]));
            buf_put(&r, b->p + at, b->n - at);
            break;
        case 1:
            buf_put(&r, b->p + at + len, b->n - at - len);
            break;
        case 2:
            buf_put(&r, b->p + at, len);
            buf_put(&r, b->p + at, b->n - at);
            break;
        case 3: {
            const char* o = seeds[rnd(ARRAY_LEN(seeds))];
            size_t on = strlen(o), s = rnd((u32)on), k2 = rnd(50);
            buf_put(&r, o + s, MIN(on - s, k2));
            buf_put(&r, b->p + at, b->n - at);
            break;
        }
        default:
            buf_puts(&r, str_c(frags[rnd(ARRAY_LEN(frags))]));
            buf_put(&r, b->p + at + len, b->n - at - len);
        }
        buf_free(b);
        *b = r;
    }
}

static int polls, max_polls;

/**
 * Interrupt a script after max_polls polls.
 * @param ud (void*)
 * @return (bool)
 */
static bool stop(void* ud) { return ++polls > max_polls; }

/**
 * Check that v is an exception exactly when one is pending, then read it as text.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param src (const Buf*)
 * @return (void)
 */
static void settle(JSContext* cx, JSValue v, const Buf* src) {
    Arena a = {0};
    CHECK((v == JS_EXCEPTION) == js_has_exception(cx));
    if ((v == JS_EXCEPTION) != js_has_exception(cx))
        fprintf(stderr, "%d: " STR_FMT "\n", v == JS_EXCEPTION, STR_ARG(buf_str(src)));
    if (v == JS_EXCEPTION) {
        v     = js_take_exception(cx);
        polls = 0;
        js_get(cx, v, S("stack"));
        if (js_has_exception(cx))
            js_take_exception(cx);
    }
    js_to_str(cx, v, &a);
    if (js_has_exception(cx))
        js_take_exception(cx);
    arena_free(&a);
}

/**
 * Make a runtime with limits.
 * @return (JSRuntime*)
 */
static JSRuntime* limited(void) {
    JSRuntime* rt = js_runtime_new();
    js_set_interrupt(rt, stop, NULL);
    js_set_memory_limit(rt, 64u << 20);
    js_set_stack_limit(rt, 512u << 10);
    return rt;
}

typedef enum Mode { MODULE, STRICT, SLOPPY, MODES } Mode;

/**
 * Run one program and the jobs it leaves.
 * @param rt (JSRuntime*)
 * @param cx (JSContext*)
 * @param src (const Buf*)
 * @param mode (Mode)
 * @return (void)
 */
static void run(JSRuntime* rt, JSContext* cx, const Buf* src, Mode mode) {
    polls = 0;
    if (mode == MODULE) {
        JSValue m = js_module_compile(cx, buf_str(src), S("m"));
        if (m == JS_EXCEPTION)
            settle(cx, m, src);
        else if (!js_module_nrequests(m))
            settle(cx, js_module_evaluate(cx, m), src);
    } else
        settle(cx, js_eval(cx, buf_str(src), S("f"), 1, mode == STRICT ? JS_EVAL_STRICT : 0), src);
    polls = 0;
    js_run_jobs(rt);
    if (js_has_exception(cx))
        js_take_exception(cx);
}

/**
 * Run a program in all modes, each in a realm of its own.
 * @param in (Str)
 * @return (bool) false when a check failed
 */
static bool alone(Str in) {
    JSRuntime* rt = limited();
    Buf b         = {0};
    buf_puts(&b, in);
    for (int m = 0; m < MODES; m++) {
        JSContext* cx = js_context_new(rt);
        run(rt, cx, &b, (Mode)m);
        js_context_free(cx);
    }
    buf_free(&b);
    js_runtime_free(rt);
    return !t_fail_;
}

/**
 * Run mutated programs for FUZZ_MS; FUZZ_SEED picks the run.
 * @return (int)
 */
static int rounds(void) {
    const char *ms = getenv("FUZZ_MS"), *seed = getenv("FUZZ_SEED");
    f64 end       = now_ms() + (ms ? atof(ms) : 4000);
    rs            = 0x9E3779B97F4A7C15ull * (seed ? strtoull(seed, NULL, 10) + 1 : 1);
    int n         = 0;
    JSRuntime* rt = NULL;
    JSContext* cx = NULL;
    for (; now_ms() < end && !t_fail_; n++) {
        if (n % 200 == 0) {
            if (rt) {
                js_context_free(cx);
                js_runtime_free(rt);
            }
            bool stress = n % 1000 == 200;
            max_polls   = stress ? 1 : 8;
            setenv("JS_GC_STRESS", stress ? "101" : "0", 1);
            rt = limited();
        }
        if (n % 20 == 0) {
            if (n % 200)
                js_context_free(cx);
            cx = js_context_new(rt);
        }
        Buf b = {0};
        mutate(&b, seeds[rnd(ARRAY_LEN(seeds))]);
        shrink_note(buf_str(&b));
        Mode mode = rnd(6) == 0 ? MODULE : rnd(4) ? SLOPPY : STRICT;
        run(rt, cx, &b, mode);
        buf_free(&b);
    }
    js_context_free(cx);
    js_runtime_free(rt);
    CHECK(n > 0);
    TEST_DONE();
}

/**
 * Run the rounds, or look into a failure.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    max_polls = 8;
    return shrink_guard(rounds, alone, argv[0]);
}
