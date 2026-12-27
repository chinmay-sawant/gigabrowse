#include "../test.h"
#include "js.h"
#include <math.h>
#include <pthread.h>

static JSRuntime* rt;
static JSContext* cx;
static Arena ar;

/**
 * Evaluate a script in a realm and return its value, or JS_EXCEPTION.
 * @param c (JSContext*)
 * @param src (const char*)
 * @return (JSValue)
 */
static JSValue ev_in(JSContext* c, const char* src) {
    return js_eval(c, str_c(src), S("t.js"), 1, 0);
}

/**
 * Return a value as text in the arena; a pending exception is taken as "throws ...".
 * @param c (JSContext*)
 * @param v (JSValue)
 * @return (Str)
 */
static Str show_in(JSContext* c, JSValue v) {
    if (js_is_exception(v)) {
        v = js_take_exception(c);
        return arena_printf(&ar, "throws " STR_FMT, STR_ARG(js_to_str(c, v, &ar)));
    }
    return js_to_str(c, v, &ar);
}

/**
 * Evaluate a script in the main realm.
 * @param src (const char*)
 * @return (JSValue)
 */
static JSValue ev(const char* src) { return ev_in(cx, src); }

#define EV(src, want) CHECK_STR(show_in(cx, ev(src)), S(want))

/**
 * Check buffers and views from C, detaching, resizing and element conversion.
 * @return (void)
 */
static void buffers(void) {
    JSValue b = js_arraybuffer(cx, "\1\2\3\4\5\6\7\10", 8), t = js_typed_array(cx, JS_U16, b, 2, 2);
    js_set(cx, js_global(cx), S("b"), b);
    js_set(cx, js_global(cx), S("t"), t);
    EV("[t.length, t.byteOffset, t[0], t.buffer === b, t instanceof Uint16Array].join()",
       "2,2,1027,true,true");
    u8* p;
    size_t n;
    JSArrayType ty;
    bool view;
    CHECK(js_buffer_bytes(t, &p, &n, &ty, &view) && n == 4 && p[0] == 3 && ty == JS_U16 && view);
    CHECK(js_buffer_bytes(b, &p, &n, &ty, &view) && n == 8 && !view);
    CHECK(!js_buffer_bytes(js_int(1), &p, &n, &ty, &view) &&
          !js_buffer_bytes(js_object(cx), &p, &n, &ty, &view));
    CHECK(js_detach_arraybuffer(cx, b) && !js_buffer_bytes(t, &p, &n, &ty, &view) &&
          !js_buffer_bytes(b, &p, &n, &ty, &view));
    EV("[t.length, t[0], b.detached].join()", "0,,true");
    EV("(() => { const r = new ArrayBuffer(8, {maxByteLength: 16}), a = new Uint8Array(r), f = new "
       "Uint8Array(r, 4, 4), get = (x, i) => x[i], put = (x, i, v) => { x[i] = v; }, o = [];"
       "for (let i = 0; i < 50; i++) { put(a, 6, i); get(f, 2); } o.push(get(f, 2), get(a, 8)); "
       "r.resize(16); put(a, 15, 300); o.push(get(a, 15), a.length, f.length);"
       "r.resize(6); o.push(get(f, 0), f.length, get(a, 5), get(a, 6)); put(f, 0, 9); r.resize(8); "
       "o.push(get(f, 0), get(a, 6), -1 in a, a['-0'], a['1.5'], a['01']); return "
       "o.map(String).join(); })()",
       "49,undefined,44,16,4,undefined,0,0,undefined,0,0,false,undefined,undefined,undefined");
    EV("(() => { const o = []; for (const T of [Int8Array, Uint8Array, Uint8ClampedArray, "
       "Int16Array, Uint16Array, Int32Array, Uint32Array, Float16Array, Float32Array, "
       "Float64Array])"
       " { const a = new T(1), r = []; for (const v of [-1, 300.5, 4294967297, NaN, 1e300]) { a[0] "
       "= v; r.push(a[0]); } o.push(r.join()); } return o.join(' '); })()",
       "-1,44,1,0,0 255,44,1,0,0 0,255,255,0,255 -1,300,1,0,0 65535,300,1,0,0 -1,300,1,0,0 "
       "4294967295,300,1,0,0 -1,300.5,Infinity,NaN,Infinity -1,300.5,4294967296,NaN,Infinity "
       "-1,300.5,4294967297,NaN,1e+300");
}

/**
 * Arguments spread into a native must survive the script it calls back.
 * @return (void)
 */
static void spread_natives(void) {
    EV("var px = new Proxy([1, 2], {get(t, k) { return t[k]; }}); [px.concat(...[7]).join(), [1, "
       "2].map(...[function (x) { const a = 1, b = 2; return x + this.q; }, {q: 5}]).join(),"
       " new Set(...[{*[Symbol.iterator]() { const a = 3, b = 4; yield a; yield b; }}]).size, "
       "Math.max(...[{valueOf() { return [1, 2].reduce((a, b) => a + b); }}, {valueOf() { return "
       "2; }}])].join('|')",
       "1,2,7|6,7|2|3");
    EV("class B { x = ((a, b, c) => a)(7, 8, 9); constructor(...a) { this.a = a; } } class D "
       "extends B {} JSON.stringify([new B(...[1, 2]), new D(...[3])])",
       "[{\"x\":7,\"a\":[1,2]},{\"x\":7,\"a\":[3]}]");
}

/**
 * Clone a host object to the string "host" and count it (JSCloneHooks.clone_host).
 * @param dst (JSContext*)
 * @param o (JSValue)
 * @param ud (void*)
 * @return (JSValue)
 */
static JSValue host_ref(JSContext* dst, JSValue o, void* ud) {
    ++*(int*)ud;
    return js_string(dst, S("host"));
}

/**
 * Write a host object as four bytes; refused without user data.
 * @param c (JSContext*)
 * @param o (JSValue)
 * @param out (Buf*)
 * @param ud (void*)
 * @return (bool)
 */
static bool host_write(JSContext* c, JSValue o, Buf* out, void* ud) {
    buf_puts(out, S("\0id7"));
    return ud != NULL;
}

/**
 * Read a host object back as a number made from its bytes.
 * @param c (JSContext*)
 * @param b (Str)
 * @param ud (void*)
 * @return (JSValue)
 */
static JSValue host_read(JSContext* c, Str b, void* ud) {
    return js_number((f64)b.n * 10 + (b.p[3] - '0'));
}

/**
 * Throw a clone error as a string (JSCloneHooks.throw_error).
 * @param c (JSContext*)
 * @param msg (const char*)
 * @param ud (void*)
 * @return (void)
 */
static void my_error(JSContext* c, const char* msg, void* ud) {
    js_throw(c, js_string(c, arena_printf(&ar, "E:%s", msg)));
}

static JSCloned* sent;
static const JSCloneHooks bytes_hooks = {
    .write_host = host_write, .read_host = host_read, .ud = &sent};

/**
 * Read the sent clone in a new runtime, wake the sender, and store what was seen in *arg.
 * @param arg (void*)
 * @return (void*)
 */
static void* other_thread(void* arg) {
    JSRuntime* r2 = js_runtime_new();
    JSContext* c2 = js_context_new(r2);
    js_set(c2, js_global(c2), S("m"), js_clone_read(c2, sent, &bytes_hooks));
    js_clone_free(sent);
    Arena a = {0};
    JSValue v =
        ev_in(c2, "const u = new Int32Array(m.s); Atomics.store(u, 1, 7); Atomics.notify(u, 1);"
                  "[m.me === m, m.map.get(m) === m.date, +m.date, m.re.flags, m.big, m.host, "
                  "m.moved.byteLength, m.e instanceof RangeError, m.e.message, m instanceof "
                  "Object, Array.isArray(m.a), 1 in m.a, m.a.length].join()");
    Str s        = js_is_exception(v) ? S("threw") : js_to_str(c2, v, &a);
    *(char**)arg = str_dupz(s);
    arena_free(&a);
    js_runtime_free(r2);
    return NULL;
}

/**
 * Check structured clone with host objects, across realms, runtimes and threads.
 * @return (void)
 */
static void cloning(void) {
    int calls                  = 0;
    static const JSClassDef hc = {.name = "Thing"};
    u32 cls                    = js_new_class(rt, &hc);
    js_set(cx, js_global(cx), S("host"), js_object_class(cx, cls, NULL, JS_NULL));
    JSCloneHooks ref = {.clone_host = host_ref, .ud = &calls};
    JSContext* b     = js_context_new(rt);
    JSValue c        = js_structured_clone(cx, b, ev("({h: host, d: [host]})"), NULL, 0, &ref);
    CHECK(calls == 1 &&
          js_get_proto(cx, c) == js_get(b, js_get(b, js_global(b), S("Object")), S("prototype")));
    CHECK_STR(show_in(b, js_get(b, c, S("d"))), S("host"));
    CHECK(js_structured_clone(cx, cx, ev("host"), NULL, 0, NULL) == JS_EXCEPTION);
    CHECK_STR(show_in(cx, js_get(cx, js_take_exception(cx), S("name"))), S("DataCloneError"));
    JSCloneHooks err = {.throw_error = my_error};
    CHECK(js_structured_clone(cx, cx, ev("(() => 1)"), NULL, 0, &err) == JS_EXCEPTION);
    CHECK_STR(show_in(cx, JS_EXCEPTION), S("throws E:() => 1 could not be cloned."));

    JSValue v =
        ev("globalThis.sab = new SharedArrayBuffer(8); globalThis.mv = new ArrayBuffer(5); var o = "
           "{s: sab, date: new Date(77), re: /x/gi, big: -(2n ** 70n), host, moved: mv, e: new "
           "RangeError('boo'), a: [1,,3]}; o.me = o; o.map = new Map([[o, o.date]]); o");
    JSValue tr = js_get(cx, js_global(cx), S("mv"));
    js_set_can_block(rt, true);
    sent = js_clone_write(cx, v, &tr, 1, &bytes_hooks);
    CHECK(sent != NULL);
    if (!sent)
        return;
    char* got = NULL;
    pthread_t th;
    pthread_create(&th, NULL, other_thread, &got);
    EV("const w = new Int32Array(sab), r1 = Atomics.wait(w, 1, 0, 20000); [mv.detached, r1 === "
       "'ok' || r1 === 'not-equal', w[1]].join()",
       "true,true,7");
    pthread_join(th, NULL);
    CHECK_STR(str_c(got),
              S("true,true,77,gi,-1180591620717411303424,47,5,true,boo,true,true,false,3"));
    free(got);
    js_set_can_block(rt, false);
    EV("Atomics.wait(w, 0, 0, 1)",
       "throws TypeError: Atomics.wait cannot be called in this context");

    JSCloned* k = js_clone_write(cx, ev("[1,[2]]"), NULL, 0, NULL);
    for (int i = 0; i < 3; i++)
        CHECK_STR(show_in(cx, js_clone_read(cx, k, NULL)), S("1,2"));
    js_clone_free(k);
    js_clone_free(NULL);
    tr = js_arraybuffer(cx, "abc", 3);
    k  = js_clone_write(cx, tr, &tr, 1, NULL);
    CHECK(js_clone_read(cx, k, NULL) != JS_EXCEPTION && js_clone_read(cx, k, NULL) == JS_EXCEPTION);
    js_take_exception(cx);
    js_clone_free(k);
}

/**
 * Count a wake-up (js_set_wake).
 * @param ud (void*)
 * @return (void)
 */
static void waked(void* ud) { ++*(int*)ud; }

/**
 * Check Atomics.waitAsync: timeout, notification, and a runtime freed while waiting.
 * @return (void)
 */
static void async_wait(void) {
    int wakes = 0;
    js_set_wake(rt, waked, &wakes);
    CHECK(js_async_wait_ms(rt) == -1);
    ev("var log = []; var ia = new Int32Array(new SharedArrayBuffer(4)); Atomics.waitAsync(ia, 0, "
       "0).value.then(v => log.push('a' + v)); Atomics.waitAsync(ia, 0, 0, 5).value.then(v => "
       "log.push('b' + v)); 0");
    js_run_jobs(rt);
    f64 ms = js_async_wait_ms(rt);
    CHECK(ms >= 0 && ms <= 5);
    for (f64 end = now_ms() + 10000; now_ms() < end && !isinf(js_async_wait_ms(rt));)
        js_run_jobs(rt);
    EV("log.join()", "btimed-out");
    EV("Atomics.notify(ia, 0)", "1");
    CHECK(wakes == 1 && js_async_wait_ms(rt) == 0);
    js_run_jobs(rt);
    EV("log.join()", "btimed-out,aok");
    CHECK(js_async_wait_ms(rt) == -1);
    ev("Atomics.waitAsync(ia, 0, 0)");
    js_set_wake(rt, NULL, NULL);
}

/**
 * Check date parsing, printing and daylight saving changes in New York.
 * @return (void)
 */
static void dates(void) {
    CHECK(js_date_value(js_date(cx, 1e12)) == 1e12);
    EV("new Date(0)", "Wed Dec 31 1969 19:00:00 GMT-0500 (Eastern Standard Time)");
    EV("new Date(2024, 6, 4, 13, 5)", "Thu Jul 04 2024 13:05:00 GMT-0400 (Eastern Daylight Time)");
    EV("[new Date(2024, 2, 10, 2, 30), new Date(2024, 10, 3, 1, 30)].map(d => "
       "d.toISOString()).join()",
       "2024-03-10T07:30:00.000Z,2024-11-03T05:30:00.000Z");
    EV("[new Date(2500, 0).getTimezoneOffset(), new Date(2500, 6).getTimezoneOffset()].join()",
       "300,240");
    EV("new Date(2024, 0, 31, 21, 7, 9).toLocaleString()", "1/31/2024, 9:07:09 PM");
    EV("['2024-01-02', '2024-01-02T03:04', '1/2/24', 'Jan 2 2024 3:04 PM', 'Tue, 02 Jan 2024 "
       "03:04:05 GMT', '2024-1-2', '2 January 2024 (x) 3:04 EST', '2024-13-01', 'nope', ''].map(s "
       "=> Date.parse(s)).join()",
       "1704153600000,1704182640000,1704171600000,1704225840000,1704164645000,1704171600000,"
       "1704182640000,NaN,NaN,NaN");
}

/**
 * Parsers take any bytes; the checks are that they return and that valid output parses back.
 * @return (u32)
 */
static u32 rnd(void) {
    static u32 x = 2463534242u;
    x ^= x << 13;
    x ^= x >> 17;
    return x ^= x << 5;
}

/**
 * Parse random strings as dates, base64 and hex; results must round-trip.
 * @return (void)
 */
static void fuzz(void) {
    static const char* const bits[] = {
        "2024",        "-",  ":", "T",  "Z", "+", "Jan",      "GMT", "(", ")",  " ",  ".",
        "99999999999", "12", "0", "PM", ",", "/", "\xC3\xA9", "e",   "=", "ab", "A_", "\n"};
    js_set(
        cx, js_global(cx), S("tryAll"),
        ev("(s => { const d = new Date(s); if (!isNaN(d) && (+new Date(d.toISOString()) !== +d || "
           "(d.toString(), Math.floor(d / 1000)) !== (Math.floor(Date.parse(d.toString()) / 1000)) "
           "&& Math.abs(d) < 8e14 && d > 0)) throw s;"
           "for (const o of [undefined, {alphabet: 'base64url'}, {lastChunkHandling: 'strict'}, "
           "{lastChunkHandling: 'stop-before-partial'}]) try { const u = Uint8Array.fromBase64(s, "
           "o); if (u.toBase64() !== Uint8Array.fromBase64(u.toBase64()).toBase64()) throw 1; } "
           "catch (e) { if (!(e instanceof SyntaxError)) throw e; }"
           "try { Uint8Array.fromHex(s) } catch (e) { if (!(e instanceof SyntaxError)) throw e; } "
           "return 'ok'; })"));
    JSValue f = js_get(cx, js_global(cx), S("tryAll"));
    int bad   = 0;
    for (int i = 0; i < 6000; i++) {
        Buf b = {0};
        for (u32 n = rnd() % 12; n; n--) {
            if (rnd() % 8)
                buf_puts(&b, str_c(bits[rnd() % ARRAY_LEN(bits)]));
            else
                buf_putc(&b, (char)(rnd() & 127));
        }
        JSValue s = js_string(cx, b.p ? buf_str(&b) : S(""));
        if (js_is_exception(js_call(cx, f, JS_UNDEFINED, 1, &s))) {
            if (!bad++)
                fprintf(stderr, "fuzz: \"" STR_FMT "\"\n", STR_ARG(buf_str(&b)));
            js_take_exception(cx);
        }
        buf_free(&b);
    }
    CHECK(bad == 0);
}

/**
 * Test buffers, structured clone, Atomics between threads, and Date.
 * @return (int)
 */
int main(void) {
    setenv("TZ", "America/New_York", 1);
    rt = js_runtime_new();
    cx = js_context_new(rt);
    buffers();
    spread_natives();
    cloning();
    async_wait();
    dates();
    fuzz();
    js_context_free(cx);
    js_runtime_free(rt);
    arena_free(&ar);
    TEST_DONE();
}
