#include "../test.h"
#include "js.h"

static JSRuntime* rt;
static JSContext* cx;
static u64 seed = 1;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return n ? (u32)(seed >> 16) % n : 0;
}

/**
 * JSCloneHooks.write_host: the only host object here is known by one letter.
 * @param c (JSContext*)
 * @param obj (JSValue)
 * @param out (Buf*)
 * @param ud (void*)
 * @return (bool)
 */
static bool write_host(JSContext* c, JSValue obj, Buf* out, void* ud) {
    buf_putc(out, 'h');
    return true;
}

/**
 * JSCloneHooks.read_host.
 * @param c (JSContext*)
 * @param bytes (Str)
 * @param ud (void*)
 * @return (JSValue)
 */
static JSValue read_host(JSContext* c, Str bytes, void* ud) {
    CHECK(str_eq(bytes, S("h")));
    return js_object(c);
}

/**
 * Tell js_clone_unpack which host objects there are.
 * @param ud (void*)
 * @param s (Str)
 * @return (bool)
 */
static bool may(void* ud, Str s) { return str_eq(s, S("h")); }

/**
 * Turn the value of an expression into bytes.
 * @param code (const char*) gives [value, list of what is transferred]
 * @param out (Buf*)
 * @return (void)
 */
static void packed(const char* code, Buf* out) {
    const JSCloneHooks h = {.write_host = write_host};
    JSValue both         = js_eval(cx, str_c(code), S("t"), 1, 0), move[4];
    if (js_is_exception(both)) {
        Arena a = {0};
        fprintf(stderr, "%.60s: " STR_FMT "\n", code,
                STR_ARG(js_to_str(cx, js_take_exception(cx), &a)));
        arena_free(&a);
        exit(1);
    }
    JSValue list = js_get_index(cx, both, 1);
    const int n  = (int)js_length(cx, list);
    for (int i = 0; i < n; i++)
        move[i] = js_get_index(cx, list, (u32)i);
    JSCloned* c = js_clone_write(cx, js_get_index(cx, both, 0), move, n, &h);
    CHECK(c != NULL);
    if (c)
        CHECK(js_clone_pack(c, out));
    js_clone_free(c);
}

/**
 * Read bytes, and have a script go through all of what they give.
 * @param bytes (Str)
 * @param look (JSValue) the function for that
 * @param out (Buf*) gets what it says
 * @return (bool) false: they were refused
 */
static bool taken(Str bytes, JSValue look, Buf* out) {
    const JSCloneHooks h = {.read_host = read_host};
    JSCloned* c          = js_clone_unpack(bytes, may, NULL);
    if (!c)
        return false;
    JSValue v = js_clone_read(cx, c, &h);
    js_clone_free(c);
    Arena a = {0};
    if (!js_is_exception(v))
        v = js_call(cx, look, JS_UNDEFINED, 1, &v);
    if (js_is_exception(v))
        js_take_exception(cx);
    else
        buf_puts(out, js_to_str(cx, v, &a));
    arena_free(&a);
    return true;
}

static const char walker[] =
    "(v => { const seen = new Set, say = x => { if (typeof x != 'object' || !x) return typeof x == "
    "'number' ? '' + x : typeof x == 'bigint' ? x + 'n' : JSON.stringify(x) ?? 'u'; if "
    "(seen.has(x)) return '@'; seen.add(x); if (seen.size > 500) return '...'; const t = "
    "Object.prototype.toString.call(x).slice(8, -1); let s = t; if (x instanceof ArrayBuffer) s += "
    "new Uint8Array(x).slice(0, 50) + (x.resizable ? '/' + x.maxByteLength : ''); else if "
    "(ArrayBuffer.isView(x)) s += x.byteOffset + ',' + x.byteLength + ',' + say(x.buffer) + (x[0] "
    "?? ''); else if (x instanceof Map) for (const [k, w] of x) s += say(k) + '>' + say(w); else "
    "if (x instanceof Set) for (const k of x) s += say(k); else if (x instanceof Date) s += +x; "
    "else if (x instanceof RegExp) s += x; else if (x instanceof Error) s += x.name + x.message + "
    "say(x.cause); else { if (Array.isArray(x)) s += x.length; for (const k of "
    "Object.keys(x).slice(0, 50)) s += k + ':' + say(x[k]) + ';'; if (t == 'Number' || t == "
    "'String' || t == 'Boolean') s += x.valueOf() } return '(' + s + ')' }; return say(v) })";

static const char* const values[] = {
    "[1, []]",
    "[[1, , -0, NaN, 1.5, 'x', 'y\\u4e00', null, undefined, true, 2n ** 70n, -5n], []]",
    "[(() => { const o = {a: 1, 7: 2, 'long name': {}}; o.self = o; o.b = [o, o.a]; return o })(), "
    "[]]",
    "[new Map([[1, new Set([{}, 'k'])], ['m', new Map]]), []]",
    "[[new Date(5), /a+/gi, new RangeError('no', {cause: [1]}), new Number(4), new String('s'), "
    "new Boolean(false)], []]",
    "[(() => { const b = new ArrayBuffer(16); return [b, new Uint16Array(b, 4, 3), new "
    "DataView(b, 1), new Float64Array(b)] })(), []]",
    "[(() => { const b = new ArrayBuffer(8, {maxByteLength: 32}); return [new Int32Array(b), new "
    "Uint8Array(b, 2, 2), b] })(), []]",
    "(() => { const b = new Uint8Array([1, 2, 3]).buffer; return [{b, v: new Uint8Array(b, 1)}, "
    "[b]] })()"};

/**
 * What is written is read as it was.
 * @param look (JSValue)
 * @param all (Buf*) gets the bytes
 * @return (void)
 */
static void test_whole(JSValue look, Buf* all) {
    for (size_t i = 0; i < ARRAY_LEN(values); i++) {
        Buf had = {0}, got = {0}, code = {0};
        buf_printf(&code, "%s(%s[0])", walker, values[i]);
        buf_putc(&code, 0);
        Arena a = {0};
        buf_puts(&had, js_to_str(cx, js_eval(cx, str_c(code.p), S("t"), 1, 0), &a));
        packed(values[i], &all[i]);
        CHECK(taken(buf_str(&all[i]), look, &got));
        CHECK_STR(buf_str(&got), buf_str(&had));
        arena_free(&a);
        buf_free(&had);
        buf_free(&got);
        buf_free(&code);
    }
}

/**
 * What only one process can have does not leave it, and a number that hides an address is only a
 * number.
 * @return (void)
 */
static void test_refused(void) {
    JSCloned* c =
        js_clone_write(cx, js_eval(cx, S("new SharedArrayBuffer(8)"), S("t"), 1, 0), NULL, 0, NULL);
    Buf b = {0};
    CHECK(c && !js_clone_pack(c, &b));
    js_clone_free(c);
    b.n = 0;
    packed("[1.5, []]", &b);
    memset(b.p + b.n - 8, 0xff, 8);
    b.p[b.n - 8] = 0x10;
    JSCloned* x  = js_clone_unpack(buf_str(&b), may, NULL);
    CHECK(x != NULL);
    JSValue v = x ? js_clone_read(cx, x, NULL) : 0;
    CHECK(js_is_number(v) && js_as_number(v) != js_as_number(v));
    js_clone_free(x);
    for (size_t i = 0; i < b.n; i++)
        CHECK(!js_clone_unpack(str_sub(buf_str(&b), 0, i), may, NULL));
    buf_free(&b);
}

/**
 * Change bytes of what was written, and read that.
 * @param look (JSValue)
 * @param all (const Buf*)
 * @param seconds (int)
 * @return (void)
 */
static void test_changed(JSValue look, const Buf* all, int seconds) {
    int read = 0, refused = 0;
    for (const f64 end = now_ms() + seconds * 1000; now_ms() < end;) {
        const Buf* from = &all[rnd(ARRAY_LEN(values))];
        const Buf* with = &all[rnd(ARRAY_LEN(values))];
        Buf b = {0}, said = {0};
        buf_puts(&b, buf_str(from));
        for (u32 k = 1 + rnd(4); k--;) {
            const u32 at = rnd((u32)b.n);
            if (rnd(4))
                b.p[at] = (char)(rnd(2) ? rnd(28) : rnd(256));
            else if (rnd(2))
                b.n = at + 1;
            else
                buf_puts(&b, str_sub(buf_str(with), 4 + rnd(9), with->n));
        }
        if (taken(buf_str(&b), look, &said))
            read++;
        else
            refused++;
        buf_free(&b);
        buf_free(&said);
        if (!rnd(200))
            js_gc(rt);
    }
    printf("  %d read, %d refused\n", read, refused);
    CHECK(read > 100 && refused > 100);
}

/**
 * Run all of it.
 * @return (int)
 */
int main(void) {
    const char *from = getenv("SEED"), *time = getenv("SECONDS");
    Buf all[ARRAY_LEN(values)] = {0};
    seed                       = from ? strtoull(from, NULL, 10) : 88172645463325252ull;
    rt                         = js_runtime_new();
    cx                         = js_context_new(rt);
    JSValue look               = js_eval(cx, str_c(walker), S("walker"), 1, 0);
    JSValue* r                 = js_root(rt, look);
    test_whole(look, all);
    test_refused();
    test_changed(look, all, time ? atoi(time) : 3);
    js_unroot(rt, r);
    for (size_t i = 0; i < ARRAY_LEN(values); i++)
        buf_free(&all[i]);
    js_context_free(cx);
    js_runtime_free(rt);
    TEST_DONE();
}
