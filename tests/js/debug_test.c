#include "../test.h"
#include "jsdebug.h"

static JSRuntime* rt;
static JSContext* cx;
static Arena ar;
static Buf trace;
static const JSDebugStep* how;
static int nhow;
static const char* ask;
static u32 last_script;

/**
 * Append a value as text to the trace.
 * @param v (JSValue)
 * @return (void)
 */
static void put(JSValue v) {
    if (js_is_exception(v)) {
        buf_puts(&trace, S("throws "));
        v = js_take_exception(cx);
    }
    buf_puts(&trace, js_to_str(cx, v, &ar));
}

/**
 * Note where the script stands, what `ask` is there, and go on as told.
 * @param ud (void*)
 * @param c (JSContext*)
 * @param s (const JSDebugStop*)
 * @return (void)
 */
static void stopped(void* ud, JSContext* c, const JSDebugStop* s) {
    JSDebugFrame f;
    CHECK(js_debug_frame(rt, 0, &f));
    buf_printf(&trace, "%c%d:%d", "BSDAT"[s->why], f.line, f.col);
    if (ask) {
        buf_putc(&trace, '=');
        put(js_debug_eval(rt, 0, str_c(ask)));
    }
    buf_putc(&trace, ' ');
    js_debug_step(rt, nhow ? (nhow--, *how++) : JSD_GO);
}

/**
 * Remember the last script that was compiled.
 * @param ud (void*)
 * @param c (JSContext*)
 * @param id (u32)
 * @return (void)
 */
static void compiled(void* ud, JSContext* c, u32 id) { last_script = id; }

static const JSDebugHooks hooks = {.script = compiled, .stopped = stopped};

/**
 * Evaluate a script and drop its value.
 * @param src (const char*)
 * @return (JSValue)
 */
static JSValue ev(const char* src) { return js_eval(cx, str_c(src), S("t.js"), 1, 0); }

/**
 * Compare the trace with what is wanted and empty it.
 * @param want (const char*)
 * @return (void)
 */
static void traced(const char* want) {
    CHECK_STR(buf_str(&trace), str_c(want));
    trace.n = 0;
    ask     = NULL;
    nhow    = 0;
}

/**
 * A debugger statement does nothing until a debugger is there; then variables of all kinds are
 * seen.
 * @return (void)
 */
static void statements(void) {
    ev("function f(a){ let b = a * 2; { const c = 7; debugger; } return b }\nf(1)");
    traced("");
    CHECK(js_debug_on(rt, &hooks));
    ask = "a + ',' + b + ',' + c";
    CHECK(js_as_int(ev("f(21)")) == 42);
    traced("D1:46=21,42,7 ");
    ask = "this.q + arguments.length + typeof nothing";
    ev("var o = {q: 5, m() { debugger }}; o.m(1, 2)");
    traced("D1:22=7undefined ");
    ask = "x";
    ev("(() => { debugger; let x = 1; })()");
    traced("D1:10=throws ReferenceError: Cannot access 'x' before initialization ");
    ask = "(() => { let s = 0; for (const v of [1,2,3]) s += v + n; return s })()";
    ev("(function(n) { debugger })(10)");
    traced("D1:16=36 ");
}

/**
 * Functions that were compiled, and ran as machine code, before the debugger came stop as well.
 * @return (void)
 */
static void old_code(void) {
    CHECK(js_debug_off(rt));
    CHECK(!js_debugging(rt));
    ev("function hot(n) { let s = 0; for (let i = 0; i < n; i++) s += i; debugger; return s }\n"
       "function* gen() { let k = 1; yield k; debugger; yield k + 1 }\n"
       "var made = (v => () => { debugger; return v })('kept'); var g = gen(); g.next();\n"
       "for (let i = 0; i < 300; i++) hot(100);");
    CHECK(js_debug_on(rt, &hooks));
    ask = "s";
    CHECK(js_as_int(ev("hot(10)")) == 45);
    traced("D1:66=45 ");
    ask = "v";
    CHECK_STR(js_str_atomic(cx, ev("made()")), S("kept"));
    traced("D3:26=kept ");
    CHECK(js_as_int(js_get(cx, ev("g.next()"), S("value"))) == 2);
    traced("");
}

/**
 * Breakpoints move to the next place, heed conditions, and can be taken away.
 * @return (void)
 */
static void breakpoints(void) {
    ev("var hits = 0;\nfunction big(i) {\n\n  hits++;\n  return i\n}\nfunction all() { for (let i "
       "= "
       "0; i < 5; i++) big(i) }");
    u32 script = last_script;
    JSDebugPlace at, list[32];
    int n = js_debug_places(rt, script, list, 32);
    CHECK(n >= 5 && list[0].line == 1);
    CHECK(js_debug_break(rt, script, 99, 1, S(""), &at) == 0);
    int a = js_debug_break(rt, script, 3, 1, S("i == 3"), &at);
    CHECK(a > 0 && at.line == 4 && at.col == 3);
    ask = "i";
    ev("all()");
    traced("B4:3=3 ");
    int b = js_debug_break(rt, script, 5, 1, S(""), &at);
    js_debug_unbreak(rt, a);
    js_debug_breaks_active(rt, false);
    ev("all()");
    traced("");
    js_debug_breaks_active(rt, true);
    ev("big(8)");
    traced("B5:3 ");
    js_debug_unbreak(rt, b);
    ev("all()");
    traced("");
}

/**
 * Steps go into, over and out of calls.
 * @return (void)
 */
static void steps(void) {
    ev("function inner() {\n  let z = 1;\n  return z\n}\nfunction outer() {\n  debugger;\n  "
       "inner();\n  inner();\n  return 0\n}");
    how  = (JSDebugStep[]){JSD_OVER, JSD_INTO, JSD_OUT, JSD_INTO, JSD_OVER, JSD_GO};
    nhow = 6;
    ev("outer()");
    traced("D6:3 S7:3 S2:3 S8:3 S2:3 S3:3 ");
    js_debug_step(rt, JSD_INTO);
    ev("var later = 1");
    traced("A1:1 ");
}

/**
 * Exceptions stop where they are thrown, once, and only the wanted ones.
 * @return (void)
 */
static void throws(void) {
    js_debug_throws(rt, JSD_UNCAUGHT);
    ev("try { throw 1 } catch (e) {}");
    traced("");
    ask = "w";
    CHECK(js_is_exception(ev("function t(w) { null.x }\nfunction u() { t(4) }\nu()")));
    js_take_exception(cx);
    traced("T1:22=4 ");
    js_debug_throws(rt, JSD_ALL_THROWS);
    CHECK_STR(js_str_atomic(cx, ev("var c; try { null.x } catch (e) { c = 'c' } c")), S("c"));
    traced("T1:19 ");
    js_debug_throws(rt, JSD_NO_THROWS);
}

/**
 * Look at the scopes of a stop and change a variable.
 * @param ud (void*)
 * @param c (JSContext*)
 * @param s (const JSDebugStop*)
 * @return (void)
 */
static void look(void* ud, JSContext* c, const JSDebugStop* s) {
    JSDebugScope sc[16];
    JSDebugFrame f;
    int n = js_debug_scopes(rt, 0, sc, 16);
    CHECK(js_debug_nframes(rt) == 3 && n == 5);
    CHECK(sc[0].kind == JSD_BLOCK && js_as_int(js_get(c, sc[0].vars, S("inside"))) == 3);
    CHECK(sc[1].kind == JSD_LOCAL && js_as_int(js_get(c, sc[1].vars, S("p"))) == 1);
    CHECK(sc[2].kind == JSD_CLOSURE && js_as_int(js_get(c, sc[2].vars, S("up"))) == 2);
    CHECK(sc[3].kind == JSD_SCRIPT && js_has_own(c, sc[3].vars, S("glob")) == 1);
    CHECK(sc[4].kind == JSD_GLOBAL && sc[4].vars == js_global(c));
    CHECK(js_debug_set(rt, 0, 1, S("p"), js_int(100)));
    CHECK(!js_debug_set(rt, 0, 1, S("nobody"), js_int(100)));
    CHECK(js_debug_frame(rt, 1, &f));
    CHECK_STR(f.name, S("maker"));
    CHECK(js_debug_frame(rt, 2, &f) && !f.name.n && !js_debug_frame(rt, 3, &f));
    js_gc(rt);
    buf_puts(&trace, S("looked"));
}

/**
 * Check frames and scopes with look().
 * @return (void)
 */
static void scopes(void) {
    JSDebugHooks h = {.stopped = look};
    CHECK(js_debug_on(rt, &h));
    CHECK(js_as_int(
              ev("let glob = 1; function maker(up) { return (function(p) { if (up) { let inside "
                 "= 3; debugger } return p + up })(1) } maker(2)")) == 102);
    traced("looked");
    CHECK(js_debug_on(rt, &hooks));
}

/**
 * Evaluate `ask` in the function that called the one that stands still.
 * @param ud (void*)
 * @param c (JSContext*)
 * @param s (const JSDebugStop*)
 * @return (void)
 */
static void look_out(void* ud, JSContext* c, const JSDebugStop* s) {
    JSDebugScope sc[16];
    js_debug_scopes(rt, 1, sc, 16);
    put(js_debug_eval(rt, 1, str_c(ask)));
    buf_putc(&trace, ' ');
}

/**
 * What stands behind a block, but not in it, is not in its scopes: a block that never ran has no
 * variables at all.
 * @return (void)
 */
static void behind_blocks(void) {
    static const char* const bodies[] = {
        "for (let i = 0; i < 1; i += g()) { if (q) { let a = 1; keep = () => a } }",
        "for (let i = 0; i < 1; i++) { if (q) { let a = 1; keep = () => a; h() } else g() }",
        "do { if (q) { let a = 1; keep = () => a } } while (!g())",
        "let n = 0; while (n++ ? !g() : 1) { if (q) { let a = 1; keep = () => a } }",
        "switch (1) { case 1: if (q) { let a = 1; keep = () => a } g() }",
        "try { if (q) { let a = 1; keep = () => a } throw {} } catch ({z = g()}) { }",
        "try { { let a = 1; keep = () => a } } finally { g() }",
        "for (const k of [1]) { if (q) { let a = 1; keep = () => a } } [g()]",
        "for (const {z = g()} of [{}]) { let a = 1; keep = () => a }",
        "with ({w: 1}) { if (q) { let a = 1; keep = () => a } } g()",
        "l: { if (q) { class A { static { let a = 1; keep = () => a } } } } `${g()}`"};

    JSDebugHooks h = {.stopped = look_out};
    CHECK(js_debug_on(rt, &h));
    ev("var keep; function g() { debugger; return 1 }");
    for (size_t i = 0; i < ARRAY_LEN(bodies); i++) {
        Buf b = {0};
        buf_printf(&b, "(function(q) { let own = 'o'; %s })(0)", bodies[i]);
        ask = "typeof a + own + q";
        if (js_is_exception(js_eval(cx, buf_str(&b), S("b.js"), 1, 0)))
            put(JS_EXCEPTION);
        traced("undefinedo0 ");
        buf_free(&b);
    }
    CHECK(js_debug_on(rt, &hooks));
}

/**
 * Collect the keys of properties, with the kind of each.
 * @param ud (void*)
 * @param p (const JSDebugProp*)
 * @return (void)
 */
static void note_prop(void* ud, const JSDebugProp* p) {
    buf_printf(&trace, STR_FMT "%s%d ", STR_ARG(js_str_atomic(cx, p->key)),
               p->accessor ? "()" : ":", p->attrs);
}

/**
 * Objects are looked at without running their getters or the traps of a proxy.
 * @return (void)
 */
static void objects(void) {
    JSValue o = ev("({a: 1, get b() { ran = 1 }, 5: 2})");
    CHECK(js_debug_props(cx, o, 100, note_prop, NULL));
    traced("5:7 a:7 b()6 ");
    CHECK(!js_debug_props(cx, o, 2, note_prop, NULL));
    traced("5:7 a:7 ");
    JSValue p = ev("var ran = 0; new Proxy({}, {ownKeys() { ran = 1; return [] }})");
    CHECK(js_is_proxy(p) && js_debug_props(cx, p, 100, note_prop, NULL));
    CHECK(js_as_int(ev("ran")) == 0);
    js_debug_class(cx, ev("new (class Point {})"), &trace);
    traced("Point");
    CHECK(!strcmp(js_debug_kind(ev("new Map([[1,2]])")), "map"));
    js_debug_hush(rt, true);
    ev("(() => { debugger })()");
    js_debug_hush(rt, false);
    traced("");
}

/**
 * Ordinary programs give the same answers while a debugger is there.
 * @return (void)
 */
static void same_answers(void) {
    static const char* const programs[] = {
        "(function(a, b = () => a) { var a = 2; return b() + a })(1)",
        "var fs = []; for (let i = 0; i < 3; i++) fs.push(() => i); fs.map(f => f()).join()",
        "(function() { arguments[0] = 9; return [].slice.call(arguments).join() })(1, 2)",
        "class A { #x = 1; static s = 4; get x() { return this.#x } } class B extends A { y = "
        "super.x } new B().y + A.s",
        "label: for (const a of [1, 2]) { for (;;) { if (a > 1) break label; continue label } } "
        "'l'",
        "(function(n) { switch (n) { case 1: let q = 5; return q; default: return 0 } })(1)",
        "var {a: aa, ...rest} = {a: 1, b: 2, c: 3}; aa + Object.keys(rest).join()",
        "(function f(n) { return n ? n * f(n - 1) : 1 })(10)",
        "var s = ''; try { try { throw 'x' } finally { s += 'f' } } catch (e) { s += e } s",
        "[...(function*() { try { yield 1; yield 2 } finally { yield 3 } })()].join()",
        "eval('var zz = 3; zz') + (function() { eval('var yy = 4'); return yy })()",
        "((x, y) => { { function x2() { return x } } return x2() + y })(1, 2)"};

    for (size_t i = 0; i < ARRAY_LEN(programs); i++) {
        CHECK(js_debug_off(rt));
        Str plain =
            js_to_str(cx, js_eval(js_context_new(rt), str_c(programs[i]), S("p.js"), 1, 0), &ar);
        CHECK(js_debug_on(rt, &hooks));
        Str debugged =
            js_to_str(cx, js_eval(js_context_new(rt), str_c(programs[i]), S("p.js"), 1, 0), &ar);
        CHECK_STR(debugged, plain);
    }
}

/**
 * A script's own text and addresses are kept as long as its realm lives.
 * @return (void)
 */
static void scripts(void) {
    ev("1;\n//# sourceURL=named.js\n//# sourceMappingURL=named.js.map");
    js_gc(rt);
    JSDebugScript s;
    CHECK(js_debug_script(rt, last_script, &s));
    CHECK_STR(s.url, S("named.js"));
    CHECK_STR(s.source_map, S("named.js.map"));
    CHECK(s.end_line == 3 && s.line == 1);
    CHECK(!js_debug_script(rt, 999999, &s));
}

/**
 * Run all checks.
 * @return (int)
 */
int main(void) {
    rt = js_runtime_new();
    cx = js_context_new(rt);
    statements();
    old_code();
    breakpoints();
    steps();
    throws();
    scopes();
    behind_blocks();
    objects();
    scripts();
    same_answers();
    js_context_free(cx);
    js_runtime_free(rt);
    buf_free(&trace);
    arena_free(&ar);
    TEST_DONE();
}
