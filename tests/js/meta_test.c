#include "../test.h"
#include "js.h"
#include <stdlib.h>

#define F                                                                                          \
    "function f() { return new Error('m').stack.split('\\n').slice(1).map(s => "                   \
    "s.trim()).join('|'); }\n"
#define NO                                                                                         \
    "var no = new Proxy({}, {get: (t, k) => k == 'get' ? undefined : () => false}), p = new "      \
    "Proxy({a: 1}, no);"
#define DUMP                                                                                       \
    "function show(c) { return ['getTypeName', 'getFunctionName', 'getMethodName', "               \
    "'getLineNumber', 'getColumnNumber', 'getEvalOrigin', 'isToplevel', 'isEval', "                \
    "'isConstructor'].map(m => String(c[m]())).join(); }"                                          \
    "function sites(i) { var old = Error.prepareStackTrace; Error.prepareStackTrace = (e, s) => "  \
    "s; var r = new Error().stack; Error.prepareStackTrace = old; return r[i]; }\n"
static const char* const cases[][2] = {
    {"'use strict';" NO "p.x = 1",
     "TypeError: 'set' on proxy: trap returned falsish for property 'x'"},
    {"'use strict';" NO "Object.create(p).x = 1",
     "TypeError: 'set' on proxy: trap returned falsish for property 'x'"},
    {"'use strict';" NO "delete p.x",
     "TypeError: 'deleteProperty' on proxy: trap returned falsish for property 'x'"},
    {NO "Object.defineProperty(p, 'x', {})",
     "TypeError: 'defineProperty' on proxy: trap returned falsish for property 'x'"},
    {NO "Object.freeze(p)", "TypeError: 'preventExtensions' on proxy: trap returned falsish"},
    {"var r = Proxy.revocable({}, {}); r.revoke(); r.revoke(); r.proxy.x",
     "TypeError: Cannot perform 'get' on a proxy that has been revoked"},
    {"new (new Proxy(function() {}, {construct: () => 1}))",
     "TypeError: 'construct' on proxy: trap returned non-object ('1')"},
    {"new Proxy({}, {get: 's'}).a",
     "TypeError: 's' returned for property 'get' of object '#<Object>' is not a function"},
    {"var t = {}; Object.defineProperty(t, 'x', {value: 1}); new Proxy(t, {get: () => 2}).x",
     "TypeError: 'get' on proxy: property 'x' is a read-only and non-configurable data property on "
     "the proxy target but the proxy did not return its actual value (expected '1' but got '2')"},
    {"var log = [], h = new Proxy({}, {get: (t, k) => { log.push(k); }}), p = new Proxy({a: 1}, "
     "h); p.a; p.b = 2; 'a' in p; delete p.b; Object.keys(p); ({...p}); for (var k in p); "
     "log.join()",
     "get,set,getOwnPropertyDescriptor,defineProperty,has,deleteProperty,ownKeys,"
     "getOwnPropertyDescriptor,ownKeys,getOwnPropertyDescriptor,get,ownKeys,getPrototypeOf,"
     "getOwnPropertyDescriptor"},
    {"var p = new Proxy({}, {}); Object.setPrototypeOf(p, new Proxy({}, {getPrototypeOf: () => "
     "p})); var a = {}; try { a.__proto__ = p; a.zz } catch (e) { String(e) }",
     "undefined"},
    {"Reflect.ownKeys({b: 1, 2: 1, [Symbol.iterator]: 1, a: 1, 1: 1}).map(String).join()",
     "1,2,b,a,Symbol(Symbol.iterator)"},
    {"Reflect.construct(function() { return Object.getPrototypeOf(this) === Array.prototype && [1] "
     "}, [], Array).length",
     "1"},
    {"Reflect.apply(1)",
     "TypeError: Function.prototype.apply was called on 1, which is a number and not a function"},
    {"Reflect.set({}, 'a', 1, 5)", "false"},
    {"class A { static /* no */ async /* a */ * f /* b */ () { } } A.f.toString()",
     "async /* a */ * f /* b */ () { }"},
    {"new Function('a', 'b', 'return a').toString()", "function anonymous(a,b\n) {\nreturn a\n}"},
    {"Object.getOwnPropertyDescriptor(Map.prototype, 'size').get.toString()",
     "function get size() { [native code] }"},
    {F "f()", "at f (t.js:1:23)|at t.js:2:1"},
    {F "var o = {m() { return f() }, get g() { return f() }, 'a-b'() { return f() }}; o.x = o.m; "
       "[o.m(), o.g, o['a-b'](), o.x()].map(s => s.split('|')[1]).join()",
     "at Object.m (t.js:2:23),at get g (t.js:2:47),at a-b (t.js:2:71),at Object.m (t.js:2:23)"},
    {F "function K() { this.s = f(); this.w = function() { return f() } } K.prototype.q = "
       "function() { return f() }; K.st = () => f(); var k = new K; [k.s, k.w(), k.q(), "
       "K.st()].map(s => s.split('|')[1]).join()",
     "at new K (t.js:2:25),at K.w (t.js:2:59),at K.q (t.js:2:103),at K.st (t.js:2:123)"},
    {F "class A { x = f(); static { A.b = f() } static s() { return f() } #p() { return f() } p() "
       "{ return this.#p() } } [new A().x, A.b.split('|', 2).join('|'), A.s(), new "
       "A().p()].join('\\n')",
     "at f (t.js:1:23)|at <instance_members_initializer> (t.js:2:15)|at new A (t.js:2:1)|at "
     "t.js:2:115\n"
     "at f (t.js:1:23)|at <static_initializer> (t.js:2:35)\nat f (t.js:1:23)|at A.s (t.js:2:61)|at "
     "t.js:2:157\n"
     "at f (t.js:1:23)|at #p (t.js:2:81)|at A.p (t.js:2:107)|at t.js:2:170"},
    {F "[1, 's', true, 2n].map(v => (function m() { return f() }).call(v).split('|')[1].split(' "
       "')[1]).join()",
     "Number.m,String.m,Boolean.m,BigInt.m"},
    {F "eval('f()')",
     "at f (t.js:1:23)|at eval (eval at <anonymous> (t.js:2:1), <anonymous>:1:1)|at t.js:2:1"},
    {F "eval('f()\\n//# sourceURL=x.js')", "at f (t.js:1:23)|at eval (x.js:1:1)|at t.js:2:1"},
    {F "eval('eval(\"//# sourceURL=no.js\\\\nf()\")')",
     "at f (t.js:1:23)|at eval (no.js:2:1)|at eval (eval at <anonymous> (t.js:2:1), "
     "<anonymous>:1:1)|at t.js:2:1"},
    {F "new Function('g', 'return g()')(f)",
     "at f (t.js:1:23)|at eval (eval at <anonymous> (t.js:2:1), <anonymous>:3:8)|at t.js:2:32"},
    {"var e = new Error('a'); e.name = 'N'; e.message = 'b'; e.stack.split('\\n')[0]", "N: b"},
    {"var e = new Error('a'); e.stack; e.message = 'b'; e.stack.split('\\n')[0]", "Error: a"},
    {"class E extends Error { get name() { throw 'q' } } new E('a').stack.split('\\n')[0]",
     "<error: q>"},
    {"var d = Object.getOwnPropertyDescriptor(new Error, 'stack'); [typeof d.get, typeof d.set, "
     "d.enumerable, d.configurable, d.get.call({}), d.get.call(5)].join()",
     "function,function,false,true,,"},
    {"var e = new Error('a'), h = Object.create(e); h.stack = 7; [e.stack, h.stack, "
     "Object.keys(h).length].join()",
     "7,7,0"},
    {"var o = {}; Error.captureStackTrace(o); var c = {...o}; [Reflect.ownKeys(o), o.stack, "
     "Reflect.ownKeys(c).length].join('/')",
     "stack/Error\n    at t.js:1:19/0"},
    {"function a() { b() } function b() { o = {}; Error.captureStackTrace(o, b); } a(); o.stack",
     "Error\n    at a (t.js:1:16)\n    at t.js:1:78"},
    {"Error.captureStackTrace(Object.freeze({}))",
     "TypeError: Cannot define property stack, object is not extensible"},
    {"Error.captureStackTrace(5)", "TypeError: invalid_argument"},
    {"Error.stackTraceLimit = 1; function r(n) { return n ? r(n - 1) : new Error('z').stack } r(5)",
     "Error: z\n    at r (t.js:1:66)"},
    {"Error.stackTraceLimit = 'x'; typeof new Error('z').stack", "undefined"},
    {"var n = 0; Error.prepareStackTrace = (e, s) => { n++; return s.length + e.message }; var e = "
     "new Error('q'); [n, e.stack, e.stack, n].join()",
     "0,1q,1q,1"},
    {"Error.prepareStackTrace = () => { throw new RangeError('boo') }; new Error('q').stack",
     "RangeError: boo"},
    {"Error.prepareStackTrace = e => 'in ' + new Error('i').stack; new Error('q').stack",
     "in Error: i\n    at Error.prepareStackTrace (t.js:1:40)\n    at t.js:1:77"},
    {"Error.prepareStackTrace = (e, s) => s; var c = new Error().stack[0].constructor; [c.name, "
     "c.length, typeof c.prototype.getMethodName, typeof CallSite].join()",
     "CallSite,0,function,undefined"},
    {"Error.prepareStackTrace = (e, s) => s; var c = new Error().stack[0].constructor; "
     "Error.prepareStackTrace = undefined; new c",
     "Error: Not supported"},
    {"'errorStack' in Symbol", "false"},
    {DUMP "var o = {m() { return sites(1) }}; o.z = o.m; show(o.z())",
     "Object,m,m,2,23,undefined,false,false,false"},
    {DUMP "function K() { this.s = sites(1) } show(new K().s)",
     "null,K,null,2,25,undefined,false,false,true"},
    {DUMP "show(eval('sites(1)'))",
     "null,eval,null,1,1,eval at <anonymous> (t.js:2:6),true,true,false"},
    {DUMP "function s() { 'use strict'; return sites(1) } var c = s.call({}); [c.getThis(), "
          "c.getFunction()].join()",
     ","},
    {DUMP "function s() { return sites(1) } var o = {}, c = s.call(o); [c.getThis() === o, "
          "c.getFunction() === s, Object.prototype.toString.call(c), c + ''].join()",
     "true,true,[object Object],Object.s (t.js:2:23)"},
    {DUMP "sites(0).getLineNumber.call({})",
     "TypeError: CallSite method getLineNumber expects CallSite as receiver"},
    {"function(){}", "SyntaxError: Function statements require a function name"},
    {"function* (){}", "SyntaxError: Function statements require a function name"},
    {"{ async function* (){} }", "SyntaxError: Function statements require a function name"},
};
static const char* const async_cases[][2] = {
    {"var out; async function a() { await 0; throw new Error('x') } async function b() { await a() "
     "} b().catch(e => out = e.stack)",
     "Error: x\n    at a (t.js:1:46)\n    at async b (t.js:1:84)"},
    {"var out; async function a() { await 0; throw new Error('x') } async function b() { await "
     "Promise.all([1, a()]) } b().catch(e => out = e.stack)",
     "Error: x\n    at a (t.js:1:46)\n    at async Promise.all (index 1)\n    at async b "
     "(t.js:1:84)"},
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
 * Test Proxy, Reflect and stack traces, once more under constant garbage collection.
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
