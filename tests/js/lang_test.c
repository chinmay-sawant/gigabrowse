#include "../test.h"
#include "js.h"
#include <stdlib.h>

static const char* const cases[][2] = {
    {"null.foo", "TypeError: Cannot read properties of null (reading 'foo')"},
    {"var o = {}; o.a.b", "TypeError: Cannot read properties of undefined (reading 'b')"},
    {"var o = {}; o.a.b = 1", "TypeError: Cannot set properties of undefined (setting 'b')"},
    {"var o = {}; o.f()", "TypeError: o.f is not a function"},
    {"var o = {a: {}}; o.a.g(1)", "TypeError: o.a.g is not a function"},
    {"var o = {}; new o.K", "TypeError: o.K is not a constructor"},
    {"nope", "ReferenceError: nope is not defined"},
    {"x1; let x1", "ReferenceError: Cannot access 'x1' before initialization"},
    {"const c = 1; c = 2", "TypeError: Assignment to constant variable."},
    {"var {x} = null", "TypeError: Cannot destructure property 'x' of 'null' as it is null."},
    {"var n = 5; var [a] = n", "TypeError: n is not iterable"},
    {"'use strict'; undeclared = 1", "ReferenceError: undeclared is not defined"},
    {"'use strict'; Object.freeze({a: 1}).a = 2",
     "TypeError: Cannot assign to read only property 'a' of object '#<Object>'"},
    {"'use strict'; Object.preventExtensions({}).z = 2",
     "TypeError: Cannot add property z, object is not extensible"},
    {"function r(o) { return o.v } r({v: 1}); r({v: 2}); var d = 0, mk = () => "
     "Object.defineProperty({}, 'v', {get() { return d++ < 3 ? typeof r(mk()) + d : 'end' }}); "
     "r(mk())",
     "string4"},
    {"function r(o) { return o.v } class A { v() {} } r(new A); r(new A); var d = 0; class B { get "
     "v() { return d++ < 3 ? typeof r(new B) + d : 'end' } } r(new B)",
     "string4"},
    {"function r(o) { return o.v() } r({v() {}}); r({v() {}}); var d = 0, mk = () => "
     "Object.defineProperty({}, 'v', {get() { return d++ < 3 ? (r(mk()), () => d) : () => 'end' "
     "}}); r(mk())",
     "4"},
    {"function r(o) { return o.v } r({v: 1}); r({v: 2}); var mk = f => Object.defineProperty({}, "
     "'v', {get() { if (f) throw 1; return 'ok' }}); try { r(mk(1)) } catch {} r(mk(0))",
     "ok"},
    {"1 in 'x'", "TypeError: Cannot use 'in' operator to search for '1' in x"},
    {"({}) instanceof (() => 1)",
     "TypeError: Function has non-object prototype 'undefined' in instanceof check"},
    {"class A {} A()", "TypeError: Class constructor A cannot be invoked without 'new'"},
    {"class A extends Object { constructor() { this.x; } } new A",
     "ReferenceError: Must call super constructor in derived class before accessing 'this' or "
     "returning from derived constructor"},
    {"class A extends null {} new A",
     "TypeError: Super constructor null of A is not a constructor"},
    {"class A { #p = 1; static f(o) { return o.#p; } } A.f({})",
     "TypeError: Cannot read private member #p from an object whose class did not declare it"},
    {"var a = [1, 2, 3], h = [1, , 3]; Array.prototype[1] = 'p'; var r = [0, ...a, ...h, ...a, "
     "...[]]; delete Array.prototype[1]; r.join() + ' ' + r.length",
     "0,1,2,3,1,p,3,1,2,3 10"},
    {"var a = [1, 2]; a.length = 4; var f = (...v) => v.join('-') + v.length; f(9, ...a, ...[, 5])",
     "9-1-2----57"},
    {"1n + 1", "TypeError: Cannot mix BigInt and other types, use explicit conversions"},
    {"1n / 0n", "RangeError: Division by zero"},
    {"new Array(-1)", "RangeError: Invalid array length"},
    {"[].reduce((a, b) => a)", "TypeError: Reduce of empty array with no initial value"},
    {"'a'.repeat(-1)", "RangeError: Invalid count value: -1"},
    {"(1).toString(99)", "RangeError: toString() radix must be between 2 and 36"},
    {"(1).toFixed(101)", "RangeError: toFixed() digits argument must be between 0 and 100"},
    {"decodeURIComponent('%')", "URIError: URI malformed"},
    {"Map()", "TypeError: Constructor Map requires 'new'"},
    {"new Promise", "TypeError: Promise resolver undefined is not a function"},
    {"Object.defineProperty(1, 'x', {})", "TypeError: Object.defineProperty called on non-object"},
    {"Symbol.prototype.toString.call(1)",
     "TypeError: Method Symbol.prototype.toString called on incompatible receiver 1"},
    {"new WeakMap().set(1, 1)", "TypeError: Invalid value used as weak map key"},
    {"JSON2 = {a: 1}; JSON2()", "TypeError: JSON2 is not a function"},
    {"eval('var a b')", "SyntaxError: Unexpected identifier 'b'"},
    {"eval('let q; let q')", "SyntaxError: Identifier 'q' has already been declared"},
    {"eval('f(')", "SyntaxError: Unexpected end of input"},
    {"eval('\"abc')", "SyntaxError: Invalid or unexpected token"},
    {"eval('return')", "SyntaxError: Illegal return statement"},
    {"eval('break')", "SyntaxError: Illegal break statement"},
    {"eval('1 = 2')", "SyntaxError: Invalid left-hand side in assignment"},
    {"eval('await 1')",
     "SyntaxError: await is only valid in async functions and the top level bodies of modules"},
    {"eval('`${')", "SyntaxError: Unexpected end of input"},
    {"eval('/a')", "SyntaxError: Invalid regular expression: missing /"},
    {"eval('\"use strict\"; with (a) b')",
     "SyntaxError: Strict mode code may not include a with statement"},
    {"eval('\"use strict\"; 010')", "SyntaxError: Octal literals are not allowed in strict mode."},
    {"eval('const z')", "SyntaxError: Missing initializer in const declaration"},
    {"eval('({a = 1})')", "SyntaxError: Invalid shorthand property initializer"},
    {"function f() { throw new Error('m'); }\nfunction g() { f(); }\ntry { g(); } catch (e) { "
     "e.stack }",
     "Error: m\n    at f (t.js:1:22)\n    at g (t.js:2:16)\n    at t.js:3:7"},
    {"class K { constructor() { this.s = new Error().stack; } }\nnew K().s",
     "Error\n    at new K (t.js:1:36)\n    at t.js:2:1"},
    {"var s; [1].forEach(function cb() { s = new Error('x').stack.split('\\n')[1]; }); s",
     "    at cb (t.js:1:40)"},
    {"function a() { var o = {}; Error.captureStackTrace(o, a); return o.stack; } a()",
     "Error\n    at t.js:1:77"},
    {"Error.stackTraceLimit = 1; function f(n) { return n ? f(n - 1) : new Error().stack; } var r "
     "= f(5).split('\\n').length; Error.stackTraceLimit = 10; r",
     "2"},
    {"var fs = []; for (let i = 0; i < 3; i++) fs.push(() => i); fs.map(f => f()).join()", "0,1,2"},
    {"function f(a, b = a, ...c) { arguments[0] = 9; return [a, b, c, arguments.length].join('|'); "
     "} f(1, undefined, 3, 4)",
     "1|1|3,4|4"},
    {"function f(a) { arguments[0] = 9; return a; } f(1)", "9"},
    {"function f() { return typeof g; { function g() {} } } f()", "undefined"},
    {"(function() { eval('var v = 5'); return v; })()", "5"},
    {"var x = 1; (function() { var x = 2; return eval('x') + (0, eval)('x'); })()", "3"},
    {"label: for (var i = 0; i < 3; i++) for (;;) { if (i == 1) break label; continue label; } i",
     "1"},
    {"(() => { try { return 'a'; } finally { return 'b'; } })()", "b"},
    {"var r = ''; for (var i of [1, 2, 3]) { try { if (i == 2) continue; r += i; } finally { r += "
     "'f'; } } r",
     "1ff3f"},
    {"function* g() { try { var x = yield 1; yield x * 2; } finally { yield 'f'; } } var it = g(); "
     "[it.next().value, it.next(4).value, it.return(7).value, it.next().value, "
     "it.next().done].join()",
     "1,8,f,7,true"},
    {"var o = {get a() { return this.b; }, b: 3, ['c' + 1]() { return super.toString === "
     "Object.prototype.toString; }}; o.a + '' + o.c1()",
     "3true"},
    {"class A { static #n = 0; static inc() { return ++A.#n; } get v() { return 1; } } class B "
     "extends A { get v() { return super.v + 1; } } A.inc(); A.inc() + new B().v",
     "4"},
    {"var {a, ...r} = {a: 1, b: 2, c: 3}; Object.keys(r).join()", "b,c"},
    {"function tag(s, ...v) { return s.raw.join('_') + v; } tag`a\\n${1}b${2}`", "a\\n_b_1,2"},
    {"var u; [u?.a.b.c, u ?? 'd', (u ||= 4), (u &&= 5), 2 ** 3 ** 2].join()", ",d,4,5,512"},
    {"(function() { return this === globalThis; })() + '' + (function() { 'use strict'; return "
     "this; })()",
     "trueundefined"},
    {"function get(o) { return o.x; } var p = {x: 1}, q = Object.create(p), r = []; for (var i = "
     "0; i < 3; i++) r.push(get(q)); p.x = 2; r.push(get(q)); q.x = 3; r.push(get(q)); delete q.x; "
     "r.push(get(q)); delete p.x; r.push(get(q)); r.join()",
     "1,1,1,2,3,2,"},
    {"function put(o, v) { o.y = v; } var p = {}, log = 0; for (var i = 0; i < 3; i++) "
     "put(Object.create(p), i); Object.defineProperty(p, 'y', {set(v) { log += v; }}); var c = "
     "Object.create(p); put(c, 5); log + ',' + Object.keys(c).length",
     "5,0"},
    {"function get(o) { return o.x; } var a = {x: 1, y: 2}; get(a); get(a); "
     "Object.defineProperty(a, 'x', {get() { return 'g'; }}); get(a)",
     "g"},
    {"var o = {}; for (var i = 0; i < 2000; i++) o['k' + i] = i; for (i = 0; i < 1990; i++) delete "
     "o['k' + i]; Object.keys(o).length + ',' + o.k1995 + ',' + o.k5",
     "10,1995,undefined"},
    {"var s = 'abc'; String.prototype.zz = function() { return this.length; }; var r = [s.zz(), "
     "s.zz()]; String.prototype.zz = () => 'n'; r.push(s.zz()); r.join()",
     "3,3,n"},
    {"function F() { this.a = 1; } var a = new F; F.prototype = {b: 2}; var b = new F; [a.b, "
     "b.b].join()",
     ",2"},
    {"var a = 1; function rd() { return a; } rd(); rd(); a = 'z'; rd() + (delete globalThis.a)",
     "zfalse"},
    {"var a = [1, 2, 3]; a[5] = 6; [a.length, 3 in a, a.indexOf(undefined), a.includes(undefined), "
     "a].join('|')",
     "6|false|-1|true|1,2,3,,,6"},
    {"var a = []; a[4294967294] = 1; a[4294967295] = 2; a.length + ',' + Object.keys(a)",
     "4294967295,4294967294,4294967295"},
    {"var a = [1, 2, 3]; Object.defineProperty(a, 1, {value: 5, writable: false, configurable: "
     "false}); a[1] = 9; a.length = 0; a.length + ',' + a[1]",
     "2,5"},
    {"var a = []; for (var i = 0, k = 1; i < 31; i++) { k *= 2; a[k - 2] = i; } var n = 0; for "
     "(var j in a) n++; n + ',' + a.length",
     "31,2147483647"},
    {"var a = [5, 1, 4]; a.sort(); a.sort((x, y) => { a.length = 0; return y - x; }); a.join()",
     "5,4,1"},
    {"var a = [1, 2, 3, 4], r = []; for (var x of a) { r.push(x); if (x == 2) a.pop(); } r.join()",
     "1,2,3"},
    {"var a = [3, 2, 1]; a.valueOf = () => 1; Array.prototype[1] = 'p'; var b = [0, , 2]; var r = "
     "b[1] + b.length; delete Array.prototype[1]; r + b[1]",
     "p3undefined"},
    {"var a = [1.5, 2]; a.push('s', {}); a.splice(1, 2, 7, 8, 9); a.reverse().join()",
     "[object Object],9,8,7,1.5"},
    {"var a = [1, [2, [3, [4]]]]; a.flat(Infinity).concat([5], 6).map(x => x * 2).join()",
     "2,4,6,8,10,12"},
    {"var a = [1]; a.push(a); a.join() + '|' + a", "1,|1,"},

    {"var s = ''; for (var i = 0; i < 5000; i++) s += i; s.length + s.slice(5, 9) + "
     "s.charAt(18889)",
     "1889056789"},
    {"'\\u{1F600}a'.length + [...'\\u{1F600}a'].length + '\\u{1F600}'.codePointAt(0)", "128517"},
    {"'a-b-c'.split('-', 2) + 'abcabc'.replaceAll('b', '[$&$`]') + 'x'.padStart(3, 'yz')",
     "a,ba[ba]ca[babca]cyzx"},
    {"(() => { var r = {k: 7}; var o = {r: function(e) { var s = "
     "'xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
     "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
     "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
     "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
     "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
     "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
     "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
     "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
     "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx'; return r.k; "
     "}}; return o.r(); })()",
     "7"},
    {"[0.1 + 0.2, 1e21, 123456789012345680000, 1e-7, -0, 5e-324, (25).toString(2), "
     "(0.5).toString(16)].join()",
     "0.30000000000000004,1e+21,123456789012345680000,1e-7,0,5e-324,11001,0.8"},
    {"[2147483647 + 1, -2147483648 - 1, 65536 * 65536, 1 << 31, -1 >>> 0, 5 % -3, -5 % 5, 7 / "
     "2].join()",
     "2147483648,-2147483649,4294967296,-2147483648,4294967295,2,0,3.5"},
    {"1 / (-5 % 5) + ',' + 1 / (0 * -1)", "-Infinity,-Infinity"},
    {"(2n ** 100n).toString() + BigInt.asIntN(8, 255n) + (-7n / 2n) + (-7n % 2n)",
     "1267650600228229401496703205376-1-3-1"},
    {"var x = (1n << 33554399n) * (1n << 32n), y = x + x; (y >> 1n) === x", "true"},
    {"var i = 2147483647; i++; var j = -2147483648; j--; [i, j, -(-2147483648)].join()",
     "2147483648,-2147483649,2147483648"},
    {"var a = 'a'.repeat(9000), n = 'a'.repeat(4000); [(a + 'b' + n + 'c').indexOf(n + 'c'), (a + "
     "'\\u1234').lastIndexOf('b' + n), ('c' + n + 'b' + a).lastIndexOf('c' + n), (a + "
     "'\\u1234b').indexOf(n + '\\u1234'), ('b' + n + a).lastIndexOf('b' + n), a.indexOf(n + "
     "'b')].join()",
     "9001,-1,0,5000,0,-1"},
    {"var m = new Map([[1, 'a'], [2, 'b'], [3, 'c']]), r = []; for (var [k] of m) { r.push(k); if "
     "(k == 1) { m.delete(2); m.set(4, 'd'); } if (r.length > 9) break; } r.join()",
     "1,3,4"},
    {"var s = new Set([1]), n = 0; for (var x of s) { s.delete(x); if (x < 500) s.add(x + 1); n++; "
     "} n + ',' + s.size",
     "500,0"},
    {"var m = new Map; for (var i = 0; i < 300; i++) m.set({}, i).set('k' + i, i).set(i + 0.5, i); "
     "m.get('k7') + m.get(7.5) + m.size",
     "914"},
    {"var m = new Map([[NaN, 1], [0, 2]]); m.get(NaN) + m.get(-0)", "3"},

    {"var r = []; { using a = {[Symbol.dispose]() { r.push('a'); }}, b = {[Symbol.dispose]() { "
     "r.push('b'); }}; r.push('body'); } r.join()",
     "body,b,a"},
    {"var r = []; var st = new DisposableStack; st.defer(() => r.push(1)); st.adopt(5, v => "
     "r.push(v)); st.dispose(); r.join() + st.disposed",
     "5,1true"},
    {"try { using a = {[Symbol.dispose]() { throw 1; }}; throw 2; } catch (e) { e.name + e.error + "
     "e.suppressed }",
     "SuppressedError12"},
};
static const char* const async_cases[][2] = {
    {"var out = []; (async () => { for await (var x of [1, Promise.resolve(2)]) out.push(x); try { "
     "await Promise.reject(new Error('r')); } catch (e) { out.push(e.message); } finally { "
     "out.push('f'); } })()",
     "1,2,r,f"},
    {"var out = []; async function* g() { yield 1; yield* (async function*() { yield 2; })(); "
     "return 3; } (async () => { var it = g(), r; while (!(r = await it.next()).done) "
     "out.push(r.value); out.push(r.value); })()",
     "1,2,3"},
    {"var out = []; Promise.resolve().then(() => out.push(1)).then(() => out.push(3)); "
     "Promise.resolve().then(() => out.push(2)); out.push(0)",
     "0,1,2,3"},
    {"var out = []; Promise.allSettled([1, Promise.reject(2)]).then(r => out.push(r[0].status, "
     "r[1].reason)); Promise.any([Promise.reject(1)]).catch(e => out.push(e.constructor.name, "
     "e.errors)); Promise.race([new Promise(() => {}), 7]).then(v => out.push(v))",
     "fulfilled,2,AggregateError,1,7"},
    {"var out = []; (async () => { var st = new AsyncDisposableStack; st.use({async "
     "[Symbol.asyncDispose]() { await 0; out.push('x'); }}); st.defer(() => { throw 1; }); await "
     "st.disposeAsync().catch(e => out.push('e' + e)); { await using z = {[Symbol.asyncDispose]() "
     "{ out.push('z'); }}; } out.push('end'); })()",
     "x,e1,z,end"},
    {"var out = []; Array.fromAsync((async function*() { yield 1; yield 2; })(), async x => x * "
     "2).then(a => out.push(...a))",
     "2,4"},
};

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
        JSValue v     = js_eval(cx, str_c(t[i][0]), S("t.js"), 1, 0);
        if (jobs) {
            js_run_jobs(rt);
            v = js_get(cx, js_global(cx), S("out"));
        }
        if (js_is_exception(v))
            v = js_take_exception(cx);
        Str got = js_to_str(cx, v, &a);
        CHECK_STR(got, str_c(t[i][1]));
        arena_free(&a);
        js_context_free(cx);
        js_runtime_free(rt);
    }
}

/**
 * Run the language cases, once more with a collection at almost every allocation.
 * @return (int)
 */
int main(void) {
    for (int stress = 0; stress < 2; stress++) {
        if (stress)
            setenv("JS_GC_STRESS", "3", 1);
        run(cases, ARRAY_LEN(cases), false);
        run(async_cases, ARRAY_LEN(async_cases), true);
    }
    TEST_DONE();
}
