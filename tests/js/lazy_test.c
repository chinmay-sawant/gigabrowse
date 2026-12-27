#include "../test.h"
#include "js.h"
#include <stdlib.h>

#define PADDING 240

static const char* const cases[][2] = {
    {"function a(x) { % function b(y) { % return function c(z) { % return x + y + z } } return b }"
     "a('p')('q')('r') + a('s')('t')('u')",
     "pqrstu"},
    {"function a() { % let n = 0; function up() { % return ++n } up(); up(); return n } a() + ' ' "
     "+ a()",
     "2 2"},
    {"function a() { % let n = 0; return [() => { % n += 2; return n }, () => { % return n }] }"
     "var [f, g] = a(); f(); f(); g()",
     "4"},
    {"function a() { % return () => { % return () => { % return this.v + arguments[0] } } }"
     "a.call({v: 'this'}, 'args')()()",
     "thisargs"},
    {"class A { m() { % return 'A' } } class B extends A { m() { % return [() => { % return "
     "super.m() + 'B' }] } } new B().m()[0]()",
     "AB"},
    {"class A { constructor() { % this.k = 1 } } class B extends A { constructor() { % var f = () "
     "=> { % super(); }; f(); this.k++ } } new B().k",
     "2"},
    {"class P { #x = 7; m() { % return { g: () => { % return this.#x }, h() { % return #x in this "
     "} } } } var o = new P().m(); o.g() + ' ' + o.h()",
     "7 false"},
    {"function a(p, q = () => { % return p }) { % var r = q; return () => { % p = 2; return r() } }"
     "a(1)()",
     "2"},
    {"function a({k, ...rest}, [m] = [k]) { % return () => { % return () => { % return k + m + "
     "rest.z } } } a({k: 'k', z: 'z'})()()",
     "kkz"},
    {"function a() { % return () => { % return late }; let late } try { a()() } catch (e) { "
     "e.message }",
     "Cannot access 'late' before initialization"},
    {"function a() { % const c = 1; return () => { % return () => { % c = 2 } } } try { a()()() } "
     "catch (e) { e.message }",
     "Assignment to constant variable."},
    {"function a() { % var secret = 'eval'; return () => { % return eval('secret') } } a()()",
     "eval"},
    {"function a(o) { % with (o) { return () => { % return () => { % return v } } } } var v = "
     "'out';"
     "a({v: 'in'})()() + a({})()()",
     "inout"},
    {"function a() { % eval('var v = 5'); return () => { % return () => { % return v } } } var v = "
     "1; a()()()",
     "5"},
    {"function a() { % var fs = []; for (let i = 0; i < 3; i++) fs.push(() => { % return i }); "
     "return fs.map(f => f()).join() } a()",
     "0,1,2"},
    {"function a() { % function* g(n) { % for (let i = 0; i < n; i++) yield () => { % return i * n "
     "} } return [...g(3)].map(f => f()).join() } a()",
     "0,3,6"},
    {"function a() { % return function f(n) { % return n ? n * f(n - 1) : 1 } } a()(5)", "120"},
    {"function a() { % try { throw 'x' } catch (e) { return () => { % return e } } } a()()", "x"},
    {"function a() { % return { get v() { % return a.name }, ['k' + 1]() { % return this.v } } } "
     "a().k1()",
     "a"},
    {"function a(x, y) { % function b(p, q, r = 1, ...s) { % } return b.length + b.name + "
     "b.toString().length } a() === '2b' + a().slice(2)",
     "true"},
    {"function a() { 'use strict'; % return function () { % return this === undefined } } a()()",
     "true"},
    {"function a() { % return function () { 'use strict'; % return () => { % return this } } } "
     "String(a()()())",
     "undefined"},
    {"function a() { % return () => { % undeclared = 'global' } } a()(); undeclared", "global"},
    {"function a() { % return () => { % return typeof nowhere } } a()()", "undefined"},
    {"function a() { % var c = class K { static n = () => { % return K } ; static { this.m = () => "
     "{ % return K.n() } } }; return c.m() === c } a()",
     "true"},
    {"function a() { % return b => { % return (c, d) => { % return new.target === undefined && b + "
     "c + d } } } a()(1)(2, 3)",
     "6"},
    {"function a() { % return `${(() => { % return `${(() => { % return 't' })()}u` })()}v` } a()",
     "tuv"},
    {"function a() { % return () => { % return new Error('x').stack.split('\\n')[1].trim() } } "
     "var f = a(); f() === f() && /t\\.js:1:\\d+/.test(f())",
     "true"},
};

static const char* const async_cases[][2] = {
    {"var out; async function a(x) { % var f = async y => { % await 0; return async () => { % "
     "return x + (await y) } }; return (await f(Promise.resolve('b')))() } a('a').then(v => out = "
     "v)",
     "ab"},
    {"var out = ''; async function a() { % async function* g() { % yield 1; yield* (function* () { "
     "% yield 2 })() } for await (const v of g()) out += v } a()",
     "12"},
};

/**
 * Write a script with a comment for each % in it.
 * @param s (const char*)
 * @param out (Buf*)
 * @return (void)
 */
static void pad(const char* s, Buf* out) {
    for (; *s; s++)
        if (*s == '%')
            buf_printf(out, "/*%*s*/", PADDING, "");
        else
            buf_putc(out, *s);
}

/**
 * Evaluate each script in a new runtime and compare the result, or the global out after jobs.
 * @param t (const char* const (*)[2])
 * @param n (size_t)
 * @param jobs (bool)
 * @return (void)
 */
static void run(const char* const (*t)[2], size_t n, bool jobs) {
    for (size_t i = 0; i < n; i++) {
        JSRuntime* rt = js_runtime_new();
        JSContext* cx = js_context_new(rt);
        Arena a       = {0};
        Buf src       = {0};
        pad(t[i][0], &src);
        JSValue v = js_eval(cx, buf_str(&src), S("t.js"), 1, 0);
        if (jobs) {
            js_run_jobs(rt);
            v = js_get(cx, js_global(cx), S("out"));
        }
        if (js_is_exception(v))
            v = js_take_exception(cx);
        CHECK_STR(js_to_str(cx, v, &a), str_c(t[i][1]));
        buf_free(&src);
        arena_free(&a);
        js_context_free(cx);
        js_runtime_free(rt);
    }
}

/**
 * Call functions nested so deeply, around so many names, that not all of them are remembered.
 * @return (void)
 */
static void deep_nesting(void) {
    enum { DEPTH = 300, NAMES = 3000 };

    JSRuntime* rt = js_runtime_new();
    JSContext* cx = js_context_new(rt);
    Buf src       = {0};
    for (int i = 0; i < DEPTH; i++)
        buf_printf(&src, "function f%d(a%d) { ", i, i);
    pad("% var sum = 0;", &src);
    for (int i = 0; i < NAMES; i++)
        buf_printf(&src, "sum += typeof n%d == 'number';", i);
    buf_puts(&src, S("return sum + a0 + a150 + a299 }"));
    for (int i = DEPTH - 1; i > 0; i--)
        buf_printf(&src, "return f%d }", i);
    buf_puts(&src, S("var n0 = 1, n2999 = 1, f = f0;"));
    buf_printf(&src, "for (let i = 0; i < %d; i++) f = f(i); f", DEPTH);
    JSValue v = js_eval(cx, buf_str(&src), S("t.js"), 1, 0);
    f64 sum   = 0;
    CHECK(js_to_number(cx, v, &sum) && sum == 2 + 0 + 150 + 299);
    buf_free(&src);
    js_context_free(cx);
    js_runtime_free(rt);
}

/**
 * Run the cases, once more with a collection at almost every allocation.
 * @return (int)
 */
int main(void) {
    for (int stress = 0; stress < 2; stress++) {
        if (stress)
            setenv("JS_GC_STRESS", "3", 1);
        run(cases, ARRAY_LEN(cases), false);
        run(async_cases, ARRAY_LEN(async_cases), true);
    }
    unsetenv("JS_GC_STRESS");
    deep_nesting();
    TEST_DONE();
}
