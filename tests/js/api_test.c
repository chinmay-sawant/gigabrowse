#include "../test.h"
#include "js.h"
#include <math.h>

static JSRuntime* rt;
static JSContext* cx;
static Arena ar;

/**
 * Evaluate a script and return its value, or JS_EXCEPTION.
 * @param src (const char*)
 * @return (JSValue)
 */
static JSValue ev(const char* src) { return js_eval(cx, str_c(src), S("t.js"), 1, 0); }

/**
 * Return a value as text in the arena; a pending exception is taken as "throws ...".
 * @param v (JSValue)
 * @return (Str)
 */
static Str show(JSValue v) {
    if (js_is_exception(v)) {
        v = js_take_exception(cx);
        return arena_printf(&ar, "throws " STR_FMT, STR_ARG(js_to_str(cx, v, &ar)));
    }
    return js_to_str(cx, v, &ar);
}

#define EV(src, want) CHECK_STR(show(ev(src)), S(want))

/**
 * Check conversions between C and script values, and equality.
 * @return (void)
 */
static void values(void) {
    CHECK(js_number(3.0) == js_int(3) && js_is_double(js_number(-0.0)) &&
          js_is_double(js_number(0.5)) && js_as_double(js_number(0.5)) == 0.5);
    CHECK(js_is_nullish(JS_NULL) && js_is_nullish(JS_UNDEFINED) && !js_is_nullish(JS_FALSE) &&
          !js_is_nullish(js_int(2)));
    JSValue s = js_string(cx, S("h\xC3\xA9llo \xF0\x9F\x98\x80"));
    CHECK(js_is_string(s) && js_length(cx, js_to_object(cx, s)) == 8);
    CHECK_STR(js_str_atomic(cx, s), S("h\xC3\xA9llo \xF0\x9F\x98\x80"));
    const u16 lone[] = {'a', 0xD800, 'b'};
    CHECK_STR(js_str_atomic(cx, js_string16(cx, lone, 3)), S("a\xED\xA0\x80"
                                                             "b"));
    i32 i;
    u32 u;
    i64 l;
    f64 d;
    CHECK(js_to_i32(cx, js_number(4294967295.0), &i) && i == -1);
    CHECK(js_to_u32(cx, js_int(-1), &u) && u == 0xFFFFFFFFu);
    CHECK(js_to_i64(cx, js_number(1e15), &l) && l == 1000000000000000);
    CHECK(js_to_number(cx, js_string(cx, S(" 0x10 ")), &d) && d == 16);
    CHECK(!js_to_number(cx, js_symbol(cx, S("q")), &d) && js_has_exception(cx));
    CHECK_STR(show(js_take_exception(cx)),
              S("TypeError: Cannot convert a Symbol value to a number"));
    CHECK(js_to_str(cx, js_symbol(cx, S("q")), &ar).p == NULL && js_has_exception(cx));
    js_take_exception(cx);
    CHECK(js_same_value(js_number(NAN), js_number(NAN)) &&
          !js_strict_equals(js_number(NAN), js_number(NAN)));
    CHECK(js_strict_equals(js_bigint_i64(cx, -5), ev("-5n")) &&
          js_strict_equals(js_bigint_u64(cx, ~0ull), ev("2n**64n-1n")));
    CHECK(js_to_bool(cx, js_string(cx, S("0"))) && !js_to_bool(cx, js_string(cx, S(""))) &&
          js_is_string(js_to_string(cx, js_int(4))));
}

/**
 * Check properties, prototypes, arrays, key order and type tests.
 * @return (void)
 */
static void objects(void) {
    JSValue o = js_object(cx);
    CHECK(js_set(cx, o, S("b"), js_int(1)) && js_set(cx, o, S("a"), js_int(2)) &&
          js_set_index(cx, o, 7, js_int(3)) && js_define(cx, o, S("hid"), js_int(4), JS_WC));
    CHECK_STR(show(js_own_keys(cx, o)), S("7,b,a"));
    CHECK(js_has(cx, o, S("toString")) == 1 && js_has_own(cx, o, S("toString")) == 0 &&
          js_has_own(cx, o, S("hid")) == 1);
    CHECK(js_get(cx, o, S("7")) == js_int(3) && js_get_index(cx, o, 7) == js_int(3) &&
          js_get_v(cx, o, js_string(cx, S("a"))) == js_int(2));
    CHECK(js_delete(cx, o, S("a")) && js_is_undefined(js_get(cx, o, S("a"))));
    JSValue sym = js_well_known(cx, S("toStringTag"));
    CHECK(js_define_v(cx, o, sym, js_string(cx, S("Tagged")), JS_CONFIGURABLE));
    CHECK_STR(show(o), S("[object Tagged]"));
    JSValue p = js_object_proto(cx, o);
    CHECK(js_get_proto(cx, p) == o && js_get(cx, p, S("b")) == js_int(1) &&
          js_set_proto(cx, p, JS_NULL) && js_is_null(js_get_proto(cx, p)));
    JSValue items[3] = {js_int(1), js_int(2), js_int(3)}, a = js_array(cx, items, 3);
    CHECK(js_array_push(cx, a, js_int(4)) && js_length(cx, a) == 4 && js_is_array(cx, a) &&
          !js_is_array(cx, o));
    CHECK_STR(show(a), S("1,2,3,4"));
    CHECK(js_get(cx, JS_UNDEFINED, S("x")) == JS_EXCEPTION);
    CHECK_STR(show(js_take_exception(cx)),
              S("TypeError: Cannot read properties of undefined (reading 'x')"));
    CHECK(js_is_map(ev("new Map")) && js_is_set(ev("new Set")) &&
          js_is_promise(ev("Promise.resolve()")) && js_is_error(ev("new RangeError")) &&
          js_is_regexp(ev("/x/")) && js_is_symbol(ev("Symbol()")));
}

/**
 * Add an integer to the int at ud; a negative one ends the iteration.
 * @param c (JSContext*)
 * @param v (JSValue)
 * @param ud (void*)
 * @return (bool)
 */
static bool sum_until(JSContext* c, JSValue v, void* ud) {
    int* s = ud;
    if (js_as_int(v) < 0)
        return false;
    *s += js_as_int(v);
    return true;
}

/**
 * Check iteration from C: early return closes the iterator, and errors come through.
 * @return (void)
 */
static void iteration(void) {
    int s = 0;
    CHECK(js_iterate(cx, ev("new Set([1,2,3])"), sum_until, &s) && s == 6);
    s = 0;
    CHECK(
        js_iterate(cx,
                   ev("var closed = 0; ({[Symbol.iterator]() { var i = 3; return {next() { return "
                      "{value: i--, done: false}; }, return() { closed++; return {}; }}; }})"),
                   sum_until, &s) &&
        s == 6);
    EV("closed", "1");
    CHECK(!js_iterate(cx, js_int(5), sum_until, &s) && js_has_exception(cx));
    js_take_exception(cx);
    CHECK(!js_iterate(cx, ev("(function*() { yield 1; throw 'bad'; })()"), sum_until, &s));
    CHECK_STR(show(js_take_exception(cx)), S("bad"));
}

/**
 * Add two arguments, the function's magic number and the int in its data.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nat_add(JSCall* c) {
    f64 a, b;
    if (!js_to_number(c->cx, js_argn(c, 0), &a) || !js_to_number(c->cx, js_argn(c, 1), &b))
        return JS_EXCEPTION;
    return js_number(a + b + c->magic + (c->data ? *(int*)c->data : 0));
}

/**
 * Return the captured value whose index is the magic number.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nat_caps(JSCall* c) { return js_closure_get(c->callee, c->magic); }

/**
 * Construct an object with property x; throws without new.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nat_ctor(JSCall* c) {
    if (js_is_undefined(c->new_target))
        return js_throw_error(c->cx, JS_TYPE_ERROR, "Constructor %s requires 'new'", "Pt");
    JSValue proto = js_get(c->cx, c->new_target, S("prototype"));
    if (proto == JS_EXCEPTION)
        return proto;
    JSValue o = js_object_proto(c->cx, proto);
    return js_set(c->cx, o, S("x"), js_argn(c, 0)) ? o : JS_EXCEPTION;
}

/**
 * Return this.x.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nat_x(JSCall* c) { return js_get(c->cx, c->this_val, S("x")); }

/**
 * Set this.x to the argument.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nat_setx(JSCall* c) {
    return js_set(c->cx, c->this_val, S("x"), js_argn(c, 0)) ? JS_UNDEFINED : JS_EXCEPTION;
}

/**
 * Check native functions, closures, constructors, property tables and compiled handlers.
 * @return (void)
 */
static void functions(void) {
    static int bias = 100;
    JSValue g = js_global(cx), cap[2] = {js_string(cx, S("zero")), js_int(11)};
    js_set(cx, g, S("add"), js_function(cx, S("add"), nat_add, 2, 1000, &bias));
    EV("add(1, 2) + ' ' + add.name + add.length", "1103 add2");
    EV("add(1, Symbol())", "throws TypeError: Cannot convert a Symbol value to a number");
    EV("new add()", "throws TypeError: add is not a constructor");
    js_set(cx, g, S("cap"), js_closure(cx, S("cap"), nat_caps, 0, 1, cap, 2));
    EV("cap()", "11");
    JSValue proto                 = js_object(cx);
    static const JSPropDef defs[] = {
        JS_IDL_METHOD("getX", nat_x, 0, 0),
        JS_ACCESSOR("ax", nat_x, nat_setx, 0),
        JS_CONST("SEVEN", 7),
        {.name = "@@toStringTag", .kind = JS_DEF_STR, .attrs = JS_CONFIGURABLE, .str = "Pt"}};
    CHECK(js_define_props(cx, proto, defs, ARRAY_LEN(defs)));
    JSValue ctor = js_constructor(cx, S("Pt"), nat_ctor, 1, 0, proto, JS_UNDEFINED);
    CHECK(js_is_constructor(ctor) && js_is_function(ctor));
    js_set(cx, g, S("Pt"), ctor);
    EV("var q = new Pt(5); q.ax = 6; [q.getX(), q.ax, Pt.prototype.SEVEN, q, q instanceof Pt, "
       "q.constructor === Pt].join()",
       "6,6,7,[object Pt],true,true");
    EV("class Q extends Pt { constructor() { super(9); } }; new Q().getX()", "9");
    EV("Pt()", "throws TypeError: Constructor Pt requires 'new'");
    CHECK(js_instance_of(cx, ev("q"), ctor) && !js_instance_of(cx, ev("({})"), ctor));
    JSValue args[1] = {js_int(3)}, made = js_construct(cx, ctor, 1, args);
    CHECK(js_get(cx, made, S("x")) == js_int(3));
    CHECK(js_call(cx, ev("(function(a) { return this.x + a; })"), made, 1, args) == js_int(6));
    JSValue f = js_compile_function(cx, S("onclick"), (Str[]){S("event")}, 1,
                                    S("return event + ' ' + this;"), S("p.html"), 12);
    CHECK(js_is_function(f));
    CHECK_STR(show(js_call(cx, f, js_int(8), 1, args)), S("3 8"));
    CHECK(js_compile_function(cx, S("onclick"), NULL, 0, S("}, function() {"), S("p.html"), 12) ==
          JS_EXCEPTION);
    js_take_exception(cx);
}

/**
 * Check event handler scopes, their source text and the positions of their errors.
 * @return (void)
 */
static void compiled_in_scopes(void) {
    ev("var where = 'global', only = 'global';");
    JSValue in[2] = {ev("({where: 'outer', mid: 'outer', v: 1})"),
                     ev("({where: 'inner', self() { return this === inner; }, "
                        "[Symbol.unscopables]: {hid: true}, hid: 1, name: 'n'})")},
            a[1]  = {js_int(5)};
    js_set(cx, js_global(cx), S("inner"), in[1]);
    JSValue f = js_compile_function_in(
        cx, S("onclick"), (Str[]){S("event"), S("source")}, 2,
        S("v = event; var where2 = where; return [where, mid, only, typeof hid, self(), (() => "
          "name)(), event, eval('mid'), this === undefined].join();"),
        S("p.html"), 1, in, 2);
    CHECK_STR(show(js_call(cx, f, js_int(8), 1, a)),
              S("inner,outer,global,undefined,true,n,5,outer,false"));
    CHECK(js_get(cx, in[0], S("v")) == js_int(5));
    f = js_compile_function_in(cx, S("onx"), (Str[]){S("event"), S("source")}, 2, S("return 1"),
                               S("p.html"), 7, in, 2);
    CHECK_STR(show(f), S("function onx(event, source) {\nreturn 1\n}"));
    CHECK_STR(show(js_get(cx, f, S("name"))), S("onx"));
    ev("globalThis.onx = () => 'of the page';");
    f = js_compile_function_in(cx, S("onx"), NULL, 0, S("return onx() + eval('onx()')"),
                               S("p.html"), 1, in, 2);
    CHECK_STR(show(js_call(cx, f, JS_UNDEFINED, 0, NULL)), S("of the pageof the page"));
    EV("globalThis.anonymous = 5; Function('return typeof anonymous')()", "number");
    EV("(function me() { return typeof me; })()", "function");
    Str file;
    for (int i = 0; i < 2; i++)
        for (int line = 1; line < 9; line += 7) {
            f = js_compile_function_in(cx, S("onx"), NULL, 0, i ? S("\n  nope()") : S("\n  1 1"),
                                       S("p.html"), line, in, 2);
            CHECK((f == JS_EXCEPTION) == !i);
            if (i)
                CHECK(js_call(cx, f, JS_UNDEFINED, 0, NULL) == JS_EXCEPTION);
            int l = 0, col = 0;
            CHECK(js_error_location(cx, js_take_exception(cx), &file, &l, &col));
            CHECK(l == line + 1);
            CHECK(col == (i ? 3 : 5));
        }
}

/**
 * Check error positions, stack text and formatted messages.
 * @return (void)
 */
static void errors(void) {
    JSValue e =
        js_eval(cx, S("\n\n   function boom() { null.x; }\n boom();"), S("http://a/b.js"), 10, 0);
    CHECK(e == JS_EXCEPTION);
    e = js_take_exception(cx);
    Str file;
    int line, col;
    CHECK(js_error_location(cx, e, &file, &line, &col) && line == 12 && col == 27);
    CHECK_STR(file, S("http://a/b.js"));
    CHECK_STR(js_to_str(cx, js_get(cx, e, S("stack")), &ar),
              S("TypeError: Cannot read properties of null (reading 'x')\n    at boom "
                "(http://a/b.js:12:27)\n    at http://a/b.js:13:2"));
    CHECK(js_eval(cx, S("let a = 1;\nlet b = ;"), S("s.js"), 1, 0) == JS_EXCEPTION);
    e = js_take_exception(cx);
    CHECK(js_error_location(cx, e, &file, &line, &col) && line == 2 && col == 9);
    CHECK_STR(show(e), S("SyntaxError: Unexpected token ';'"));
    CHECK(!js_has_exception(cx) && !js_error_location(cx, js_int(3), NULL, NULL, NULL));
    js_throw_error(cx, JS_RANGE_ERROR, "%d is bad", 5);
    CHECK_STR(show(js_take_exception(cx)), S("RangeError: 5 is bad"));
    char big[600];
    memset(big, 'y', sizeof big);
    big[599] = 0;
    js_throw_error(cx, JS_ERROR, "%s!", big);
    CHECK(js_to_str(cx, js_take_exception(cx), &ar).n == 7 + 599 + 1);
}

typedef struct Host {
    JSValue held;
    int id;
} Host;

static int finalized;
static u32 host_id;

/**
 * Free a host object and count it (JSClassDef.finalize).
 * @param r (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void host_fin(JSRuntime* r, void* p) {
    if (p) {
        finalized++;
        free(p);
    }
}

/**
 * Mark the value that a host object holds (JSClassDef.trace).
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void host_trace(JSTracer* t, void* p) {
    if (p)
        js_trace(t, ((Host*)p)->held);
}

static const JSClassDef host_class = {.name = "Host", .finalize = host_fin, .trace = host_trace};

static bool ghost = true;

/**
 * Look up the exotic properties 0 to 2, "ghost" and the throwing "explode".
 * @param c (JSContext*)
 * @param o (JSValue)
 * @param p (void*)
 * @param key (JSValue)
 * @param out (JSValue*)
 * @param attrs (int*)
 * @return (int)
 */
static int coll_get(JSContext* c, JSValue o, void* p, JSValue key, JSValue* out, int* attrs) {
    if (js_is_int(key)) {
        if (js_as_int(key) < 0 || js_as_int(key) > 2)
            return 0;
        *out   = js_int(js_as_int(key) * 10);
        *attrs = JS_ENUMERABLE | JS_CONFIGURABLE;
        return 1;
    }
    if (!js_is_string(key))
        return 0;
    Str s = js_str_atomic(c, key);
    if (str_eq(s, S("explode"))) {
        js_throw_error(c, JS_TYPE_ERROR, "exploded");
        return -1;
    }
    if (!ghost || !str_eq(s, S("ghost")))
        return 0;
    *out   = js_string(c, S("boo"));
    *attrs = JS_WC;
    return 1;
}

static JSValue last_set;

/**
 * Take a store to any index and remember its value.
 * @param c (JSContext*)
 * @param o (JSValue)
 * @param p (void*)
 * @param key (JSValue)
 * @param v (JSValue)
 * @return (int)
 */
static int coll_set(JSContext* c, JSValue o, void* p, JSValue key, JSValue v) {
    if (!js_is_int(key))
        return 0;
    last_set = v;
    return 1;
}

/**
 * Delete "ghost" and refuse to delete an index.
 * @param c (JSContext*)
 * @param o (JSValue)
 * @param p (void*)
 * @param key (JSValue)
 * @return (int)
 */
static int coll_del(JSContext* c, JSValue o, void* p, JSValue key) {
    if (js_is_int(key))
        return 2;
    if (js_is_string(key) && str_eq(js_str_atomic(c, key), S("ghost"))) {
        ghost = false;
        return 1;
    }
    return 0;
}

/**
 * Append the exotic property names.
 * @param c (JSContext*)
 * @param o (JSValue)
 * @param p (void*)
 * @param out (JSValue)
 * @return (bool)
 */
static bool coll_keys(JSContext* c, JSValue o, void* p, JSValue out) {
    for (int i = 0; i < 3; i++)
        if (!js_array_push(c, out, js_int(i)))
            return false;
    return !ghost || js_array_push(c, out, js_string(c, S("ghost")));
}

/**
 * Return the number of arguments when the collection itself is called.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue coll_call(JSCall* c) { return js_int(c->argc); }

static const JSClassDef coll_class = {.name            = "Coll",
                                      .get_own         = coll_get,
                                      .set             = coll_set,
                                      .del             = coll_del,
                                      .keys            = coll_keys,
                                      .call            = coll_call,
                                      .is_undetectable = true};
static const JSClassDef coll_after = {
    .name = "CollAfter", .get_own = coll_get, .keys = coll_keys, .named_after_own = true};

/**
 * Check host classes: tracing, exotic properties, document.all behaviour and deletion.
 * @return (void)
 */
static void classes(void) {
    u32 id = js_new_class(rt, &host_class), cid = js_new_class(rt, &coll_class),
        aid       = js_new_class(rt, &coll_after);
    host_id       = id;
    Host* h       = xcalloc(1, sizeof *h);
    h->id         = 42;
    JSValue o     = js_object_class(cx, id, h, js_object(cx));
    h->held       = js_string(cx, S("only the host holds this"));
    JSValue* root = js_root(rt, o);
    js_gc(rt);
    js_gc(rt);
    CHECK(js_opaque(*root, id) == h && js_opaque(*root, cid) == NULL &&
          js_opaque(js_object(cx), id) == NULL && js_instance_of_class(*root, id));
    u32 got;
    CHECK(js_opaque_any(*root, &got) == h && got == id);
    CHECK_STR(js_str_atomic(cx, h->held), S("only the host holds this"));
    CHECK(!finalized);
    js_unroot(rt, root);

    js_set(cx, js_global(cx), S("coll"), js_object_class(cx, cid, NULL, js_object(cx)));
    EV("[coll[1], coll[3], coll.ghost, 2 in coll, 5 in coll, coll(1, 2), typeof coll, coll == "
       "null, !!coll].join()",
       "10,,boo,true,false,2,undefined,true,false");
    EV("Object.getOwnPropertyNames(coll).join()", "0,1,2,ghost");
    EV("Object.keys(coll).join()", "0,1,2");
    EV("coll[1] = 77; coll.own = 5; coll.own", "5");
    CHECK(last_set == js_int(77));
    EV("(function() { 'use strict'; delete coll[1]; })()",
       "throws TypeError: Cannot delete property '1' of #<Object>");
    EV("delete coll.ghost; coll.ghost", "undefined");
    EV("coll.explode", "throws TypeError: exploded");
    EV("var r = []; for (var k in coll) r.push(k); r.join()", "0,1,2,own");
    ghost = true;
    js_set(cx, js_global(cx), S("after"), js_object_class(cx, aid, NULL, ev("({inherited: 1})")));
    EV("after.ghost + (after.ghost = 'mine', after.ghost) + after.inherited", "boomine1");
}

/**
 * Create 200 host objects that nothing refers to.
 * @return (void)
 */
static void churn(void) {
    for (int i = 0; i < 200; i++)
        js_object_class(cx, host_id, xcalloc(1, sizeof(Host)), JS_NULL);
}

/**
 * What registries hold weakly stays in place, also when nothing else is in its part of the heap.
 * @return (void)
 */
static void registries(void) {
    ev("var regs = []; for (var i = 0; i < 300; i++) { var r = new FinalizationRegistry(() => 0); "
       "for (var k = 0; k < 24; k++) { var t = {}; r.register(t, k, t); regs.push([r, t]); } }");
    for (int i = 0; i < 3; i++) {
        js_gc(rt);
        ev("var fill = []; for (var i = 0; i < 20000; i++) fill.push({i, s: 'x' + i, a: [i, i]});");
    }
    js_gc(rt);
    EV("regs.filter(([r, t]) => r.unregister(t)).length", "7200");
    ev("regs = fill = null");
}

/**
 * Check garbage collection, weak references and WeakMap entries.
 * @return (void)
 */
static void collection(void) {
    registries();
    churn();
    ev("var junk = []; for (var i = 0; i < 20000; i++) junk.push({i, s: 'str' + i}); junk = null;");
    size_t before = js_heap_used(rt);
    u64 ep        = js_gc_epoch(rt);
    js_gc(rt);
    CHECK(js_gc_epoch(rt) > ep && js_heap_used(rt) < before && finalized >= 190);
    JSValue* keep = js_root(rt, js_object(cx));
    JSWeak* w     = js_weak_new(rt, *keep);
    js_gc(rt);
    CHECK(js_weak_get(w) == *keep);
    js_unroot(rt, keep);
    js_weak_free(rt, w);
    int dead = 0;
    JSWeak* ws[50];
    for (int i = 0; i < 50; i++)
        ws[i] = js_weak_new(rt, js_object(cx));
    js_gc(rt);
    for (int i = 0; i < 50; i++) {
        dead += js_is_undefined(js_weak_get(ws[i]));
        js_weak_free(rt, ws[i]);
    }
    CHECK(dead >= 45);
    EV("var wm = new WeakMap, k0 = {}; (function() { for (var i = 0; i < 1000; i++) { var k = {}; "
       "wm.set(k, [k]); } wm.set(k0, 'kept'); })(); wm.get(k0)",
       "kept");
    js_gc(rt);
    EV("wm.get(k0)", "kept");
}

static int rejected, handled_later, enqueued;

/**
 * Count unhandled rejections and those handled later (JSHostHooks).
 * @param c (JSContext*)
 * @param p (JSValue)
 * @param reason (JSValue)
 * @param handled (bool)
 * @return (void)
 */
static void on_reject(JSContext* c, JSValue p, JSValue reason, bool handled) {
    if (handled)
        handled_later++;
    else
        rejected++;
}

/**
 * Count queued jobs (JSHostHooks).
 * @param c (JSContext*)
 * @return (void)
 */
static void on_job(JSContext* c) { enqueued++; }

/**
 * Return the source of a test module, empty when unknown.
 * @param url (Str)
 * @return (Str)
 */
static Str module_src(Str url) {
    static const char* const m[][2] = {
        {"a", "import {b, inc} from 'b'; import * as ns from 'c'; import d from 'd' with {type: "
              "'json'}; export let a = 'a' + b; inc(); export {b}; log.push(a, b, ns.default, "
              "Object.keys(ns).join(), import.meta.url, typeof this);"},
        {"b", "export let b = 1; export function inc() { b++; } log.push('b');"},
        {"c", "export default 'cdef'; export {b as fromB} from 'b'; await 0; log.push('c');"},
        {"cyc1", "import {y} from 'cyc2'; export function x() { return 'x'; } export let z = y;"},
        {"cyc2", "import {x} from 'cyc1'; export let y = x() + 'y';"},
        {"bad", "import {nope} from 'b';"},
        {"boom", "throw new Error('module body');"},
    };
    for (size_t i = 0; i < ARRAY_LEN(m); i++)
        if (str_eq(str_c(m[i][0]), url))
            return str_c(m[i][1]);
    return S("");
}

static JSValue registry;

/**
 * Return the compiled module of a URL with its imports linked, or JS_EXCEPTION.
 * @param c (JSContext*)
 * @param url (Str)
 * @return (JSValue)
 */
static JSValue load(JSContext* c, Str url) {
    JSValue m = js_get(c, registry, url);
    if (!js_is_undefined(m))
        return m;
    m = str_eq(url, S("d")) ? JS_EXCEPTION : js_module_compile(c, module_src(url), url);
    if (m == JS_EXCEPTION)
        return m;
    js_set(c, registry, url, m);
    for (int i = 0; i < js_module_nrequests(m); i++) {
        JSValue t = load(c, arena_str(&ar, js_module_request(c, m, i)));
        if (t == JS_EXCEPTION)
            return t;
        js_module_set_request(c, m, i, t);
    }
    return m;
}

/**
 * Load and evaluate a module for import() and settle its promise (JSHostHooks).
 * @param c (JSContext*)
 * @param ref (Str)
 * @param spec (Str)
 * @param type (Str)
 * @param cap (JSValue)
 * @return (void)
 */
static void on_import(JSContext* c, Str ref, Str spec, Str type, JSValue cap) {
    JSValue m = load(c, arena_str(&ar, spec));
    if (m == JS_EXCEPTION) {
        js_reject(c, cap, js_take_exception(c));
        return;
    }
    JSValue p = js_module_evaluate(c, m), r;
    js_run_jobs(rt);
    if (js_promise_state(p, &r) == 2)
        js_reject(c, cap, r);
    else
        js_resolve(c, cap, js_module_namespace(c, m));
}

/**
 * Fill import.meta with the module's address (JSHostHooks).
 * @param c (JSContext*)
 * @param mod (JSValue)
 * @param url (Str)
 * @param meta (JSValue)
 * @return (void)
 */
static void on_meta(JSContext* c, JSValue mod, Str url, JSValue meta) {
    js_set(c, meta, S("url"), js_string(c, url));
}

/**
 * Check promises, jobs and rejection tracking from C.
 * @return (void)
 */
static void promises(void) {
    static const JSHostHooks hooks = {on_import, on_meta, on_reject, on_job, NULL};
    js_set_host_hooks(rt, &hooks);
    JSValue p = js_promise_new(cx), r;
    CHECK(js_promise_state(p, &r) == 0);
    js_set(cx, js_global(cx), S("p"), p);
    ev("var out = []; p.then(v => out.push('ok' + v)); (async () => { out.push('await' + await p); "
       "})(); queueMicro = 0;");
    js_resolve(cx, p, js_int(5));
    CHECK(js_promise_state(p, &r) == 1 && r == js_int(5) && enqueued > 0);
    EV("out.join()", "");
    CHECK(js_run_jobs(rt));
    EV("out.join()", "ok5,await5");
    ev("var bad = Promise.reject(1)");
    CHECK(rejected == 1 && handled_later == 0);
    ev("bad.catch(() => {})");
    CHECK(handled_later == 1);
    JSValue t =
        js_promise_then(cx, js_promise_resolve(cx, js_int(2)), ev("(x => x * 21)"), JS_UNDEFINED);
    js_run_jobs(rt);
    CHECK(js_promise_state(t, &r) == 1 && r == js_int(42));
    JSValue one = js_int(1);
    js_enqueue_job(cx, ev("(x => out.push('job' + x))"), 1, &one);
    js_run_jobs(rt);
    EV("out.at(-1)", "job1");
}

/**
 * Check linking, live bindings, cycles, top-level await and import().
 * @return (void)
 */
static void modules(void) {
    registry = js_object(cx);
    js_set(cx, js_global(cx), S("reg"), registry);
    ev("var log = []");
    JSValue m =
        js_module_compile(cx, S("import x from 'j' with {type: 'json'}; import 'k'"), S("t"));
    CHECK(js_module_nrequests(m) == 2);
    CHECK_STR(js_module_request(cx, m, 0), S("j"));
    CHECK_STR(js_module_request_type(cx, m, 0), S("json"));
    CHECK(js_module_request_type(cx, m, 1).n == 0);
    static const char src[] =
        "import {b, inc} from 'b'; import * as ns from 'c'; export let a = 'a' + b; inc(); export "
        "{b}; log.push(a, b, ns.default, Object.keys(ns).join(), import.meta.url, typeof this);";
    m = js_module_compile(cx, str_c(src), S("a"));
    for (int i = 0; i < js_module_nrequests(m); i++)
        js_module_set_request(cx, m, i, load(cx, arena_str(&ar, js_module_request(cx, m, i))));
    JSValue p = js_module_evaluate(cx, m), r;
    CHECK(js_promise_state(p, &r) == 0);
    js_run_jobs(rt);
    CHECK(js_promise_state(p, &r) == 1);
    EV("log.join(' ')", "b c a1 2 cdef default,fromB a undefined");
    JSValue ns = js_module_namespace(cx, m);
    CHECK_STR(show(js_own_keys(cx, ns)), S("a,b"));
    CHECK(js_get(cx, ns, S("b")) == js_int(2));
    ev("var got; import('b').then(n => got = n.b); import('bad').catch(e => log = String(e)); "
       "import('boom').catch(e => got += e.message)");
    js_run_jobs(rt);
    js_run_jobs(rt);
    EV("got + log",
       "2module bodySyntaxError: The requested module 'b' does not provide an export named 'nope'");
    ev("import('cyc1').then(n => got = n.z)");
    js_run_jobs(rt);
    js_run_jobs(rt);
    EV("got", "xy");
}

static int polls;

/**
 * Interrupt after as many polls as the int at ud says.
 * @param ud (void*)
 * @return (bool)
 */
static bool stop_soon(void* ud) { return ++polls > *(int*)ud; }

/**
 * Check interruption of endless scripts, stack overflow and the memory limit.
 * @return (void)
 */
static void limits(void) {
    int n = 3;
    js_set_interrupt(rt, stop_soon, &n);
    static const char* const endless[] = {
        "for (;;) try { for (;;); } finally { }",
        "(function f() { try { f(); } catch { } finally { f(); } })()",
        "[1].concat().forEach(function g() { for (;;) [1, 2].map(x => x); })"};
    for (size_t i = 0; i < ARRAY_LEN(endless); i++) {
        polls = 0;
        CHECK(ev(endless[i]) == JS_EXCEPTION && js_is_null(js_take_exception(cx)));
        polls = -1000000;
        EV("1 + 1", "2");
    }
    ev("Array.fromAsync({length: 4e9})");
    polls = 0;
    CHECK(!js_run_jobs(rt));
    Str file;
    int line;
    polls     = 0;
    JSValue e = js_eval(cx, S("\nfunction spin() {\n for (;;); }\nspin()"), S("spin.js"), 1, 0);
    CHECK(e == JS_EXCEPTION && js_stopped_at(cx, &file, &line) && line == 2);
    CHECK_STR(file, S("spin.js"));
    js_take_exception(cx);
    js_set_interrupt(rt, NULL, NULL);
    CHECK(js_run_jobs(rt));
    EV("(function f() { return f() + 1; })()",
       "throws RangeError: Maximum call stack size exceeded");
    EV("(function f() { return [1].map(f); })()",
       "throws RangeError: Maximum call stack size exceeded");
    js_set_memory_limit(rt, js_heap_used(rt) + (32u << 20));
    CHECK(ev("var a = []; for (;;) try { a.push(new Array(1000).fill(a)); } catch { }") ==
          JS_EXCEPTION);
    CHECK_STR(show(js_take_exception(cx)), S("RangeError: JavaScript heap out of memory"));
    js_set(cx, js_get(cx, js_global(cx), S("a")), S("length"), js_int(0));
    EV("'x'.repeat(100).length", "100");
    js_set_memory_limit(rt, 0);
}

/**
 * Check realms: separate intrinsics, a custom global class, and their lifetime.
 * @return (void)
 */
static void realms(void) {
    JSContext* b = js_context_new(rt);
    js_set_context_opaque(b, &ar);
    CHECK(js_context_opaque(b) == &ar && js_context_opaque(cx) == NULL && js_runtime(b) == rt);
    JSValue f = js_eval(b, S("(function() { return []; })"), S("r"), 1, 0);
    js_set(cx, js_global(cx), S("f2"), f);
    EV("[f2() instanceof Array, Array.isArray(f2()), f2 instanceof Function].join()",
       "false,true,false");
    CHECK(js_function_realm(cx, f) == b);
    static const JSClassDef win = {.name = "Window", .get_own = coll_get, .named_after_own = true};
    JSContext* w                = js_context_new(rt);
    js_set_global_class(w, js_new_class(rt, &win), &ar, js_object(w));
    ghost = true;
    CHECK_STR(js_to_str(w,
                        js_eval(w,
                                S("var ghost2 = 1; ghost + typeof nothing + this[1] + ghost2 + "
                                  "(ghost = 5, ghost) + Object.keys(this).length"),
                                S("w"), 1, 0),
                        &ar),
              S("booundefined10151"));
    js_context_free(b);
    js_context_free(w);
    js_gc(rt);
    EV("f2().length", "0");
}

/**
 * Test the embedding API of the script engine.
 * @return (int)
 */
int main(void) {
    rt = js_runtime_new();
    cx = js_context_new(rt);
    values();
    objects();
    iteration();
    functions();
    compiled_in_scopes();
    errors();
    classes();
    collection();
    promises();
    modules();
    limits();
    realms();
    js_context_free(cx);
    js_runtime_free(rt);
    arena_free(&ar);
    TEST_DONE();
}
