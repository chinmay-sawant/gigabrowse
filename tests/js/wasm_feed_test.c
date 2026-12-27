#include "wasm_mod.h"
#include "js.h"
#include <pthread.h>
#include <unistd.h>

static JSRuntime* rt;
static JSContext* cx;
static u32 rs = 7;

static struct {
    pthread_t id;
    JSWasmJob* job;
} beside;

/**
 * A random number below n.
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) { return ((rs = rs * 1664525 + 1013904223) >> 8) % n; }

/**
 * Thread body.
 * @param job (void*)
 * @return (void*)
 */
static void* run_job(void* job) {
    js_wasm_job_run(job);
    return NULL;
}

/**
 * The host's part: a thread for the job.
 * @param c (JSContext*)
 * @param job (JSWasmJob*)
 * @return (bool)
 */
static bool start(JSContext* c, JSWasmJob* job) {
    (void)c;
    beside.job = job;
    return !pthread_create(&beside.id, NULL, run_job, job);
}

/**
 * A host without threads.
 * @param c (JSContext*)
 * @param job (JSWasmJob*)
 * @return (bool)
 */
static bool no_thread(JSContext* c, JSWasmJob* job) {
    (void)c;
    (void)job;
    return false;
}

/**
 * What became of the promise: "pending", "f(1)=" and the result, or the error.
 * @param p (JSValue)
 * @return (Str)
 */
static Str outcome(JSValue p) {
    JSValue v = JS_UNDEFINED;
    js_run_jobs(rt);
    int state = js_promise_state(p, &v);
    if (state != 1)
        return state ? js_to_str(cx, v, &ar) : S("pending");
    js_set(cx, js_global(cx), S("mod"), v);
    v = js_eval(cx,
                S("(() => { let e; try { e = new WebAssembly.Instance(mod, {}).exports } catch (x) "
                  "{ return String(x) } return e.f ? 'f(1)=' + e.f(1) : 'no f' })()"),
                S("t.js"), 1, 0);
    return js_is_exception(v) ? js_to_str(cx, js_take_exception(cx), &ar) : js_to_str(cx, v, &ar);
}

/**
 * Compile a module that is all there.
 * @param b (Str)
 * @return (Str)
 */
static Str at_once(Str b) {
    JSValue p = js_promise_new(cx);
    js_set(cx, js_global(cx), S("p"), p);
    js_set_wasm_host(rt, NULL);
    js_wasm_compile(cx, p, b, false, JS_UNDEFINED, "who");
    return outcome(p);
}

/**
 * Compile a module in random pieces.
 * @param b (Str)
 * @param piece (u32) the largest one
 * @param whole (bool) false: the download fails at the end
 * @return (Str)
 */
static Str in_pieces(Str b, u32 piece, bool whole) {
    JSValue p = js_promise_new(cx);
    js_set(cx, js_global(cx), S("p"), p);
    js_set_wasm_host(rt, start);
    JSWasmFeed* f = js_wasm_feed(cx, p, false, JS_UNDEFINED, "who");
    CHECK(f);
    if (!f)
        return S("no feed");
    for (size_t at = 0, n; at < b.n; at += n) {
        n = 1 + rnd(piece);
        n = MIN(n, b.n - at);
        js_wasm_feed_put(f, str_n(b.p + at, n));
        if (!rnd(16))
            usleep(rnd(200));
    }
    js_wasm_feed_end(f, whole);
    pthread_join(beside.id, NULL);
    js_wasm_job_end(cx, beside.job);
    return outcome(p);
}

/**
 * Good, bad and cut modules of many functions.
 * @return (void)
 */
static void large_ones(void) {
    Str good = large(2000, 2000);
    CHECK_STR(at_once(good), S("f(1)=41"));
    CHECK_STR(in_pieces(good, 5000, true), S("f(1)=41"));
    CHECK_STR(in_pieces(good, 1 << 20, true), S("f(1)=41"));
    CHECK_STR(in_pieces(good, 5000, false), S("pending"));
    for (u32 i = 0; i < 2000; i += 399) {
        Str bad = large(2000, i), want = at_once(bad);
        CHECK(str_find(want, S("CompileError")) >= 0);
        CHECK_STR(in_pieces(bad, 9000, true), want);
        CHECK_STR(in_pieces(bad, 9000, false), S("pending"));
    }
    for (int i = 0; i < 20; i++) {
        Str cut = str_sub(good, 0, rnd((u32)good.n));
        CHECK_STR(in_pieces(cut, 20000, true), at_once(cut));
        CHECK_STR(in_pieces(cut, 20000, false), S("pending"));
    }
}

/**
 * Change bytes of a small module that has every kind of section that matters here.
 * @param rounds (int)
 * @return (void)
 */
static void mutants(int rounds) {
    Mod m = {0};
    FUNC(&m, "", "i:i", "", "\x20\0\x41\3\x6C");
    FUNC(&m, "f", "i:i", "l", "\x20\0\x10\0\x41\1\x6A");
    entry(&m, SEC_MEM, S("\0\1"));
    entry(&m, SEC_DATA, S("\0\x41\0\x0B\3abc"));
    Str base = finish(&m);
    CHECK_STR(in_pieces(base, 3, true), S("f(1)=4"));
    int same = 0;
    for (int i = 0; i < rounds; i++) {
        Str b   = arena_str(&ar, base);
        char* p = (char*)b.p;
        for (u32 k = 1 + rnd(2); k; k--)
            p[rnd((u32)b.n)] = (char)rnd(rnd(2) ? 256 : 16);
        if (!rnd(4))
            b.n = rnd((u32)b.n + 1);
        Str want = at_once(b), got = in_pieces(b, 1 + rnd(20), true);
        same += str_eq(want, got);
        if (!str_eq(want, got))
            CHECK_STR(got, want);
    }
    CHECK(same == rounds);
}

/**
 * Hosts without a thread, too many downloads at a time, and the end of a realm.
 * @return (void)
 */
static void limits(void) {
    JSValue p = js_promise_new(cx);
    js_set(cx, js_global(cx), S("p"), p);
    js_set_wasm_host(rt, no_thread);
    CHECK(!js_wasm_feed(cx, p, false, JS_UNDEFINED, "who"));
    Str good = large(2000, 2000);
    js_wasm_compile(cx, p, good, false, JS_UNDEFINED, "who");
    CHECK_STR(outcome(p), S("f(1)=41"));
    js_set_wasm_host(rt, start);
    JSWasmFeed* f[16];
    JSWasmJob* jobs[16];
    pthread_t ids[16];
    int n = 0;
    for (; n < 16 && (f[n] = js_wasm_feed(cx, p, false, JS_UNDEFINED, "who")); n++) {
        jobs[n] = beside.job;
        ids[n]  = beside.id;
        js_wasm_feed_put(f[n], str_sub(good, 0, good.n / 2));
    }
    CHECK(n > 0 && n < 16);
    while (n--) {
        js_wasm_feed_end(f[n], false);
        pthread_join(ids[n], NULL);
        js_wasm_job_free(jobs[n]);
    }
    CHECK_STR(in_pieces(good, 50000, true), S("f(1)=41"));
}

/**
 * More bytes than a module may have.
 * @return (void)
 */
static void too_large(void) {
    size_t n     = ((size_t)1 << 28) + 1;
    char* zeroes = calloc(1, n);
    Str want     = at_once(str_n(zeroes, n));
    CHECK(str_find(want, S("too large")) >= 0);
    CHECK_STR(in_pieces(str_n(zeroes, n), 1u << 23, true), want);
    free(zeroes);
}

/**
 * Run all parts.
 * @return (int)
 */
int main(void) {
    const char* more = getenv("WASM_ROUNDS");
    rt               = js_runtime_new();
    cx               = js_context_new(rt);
    large_ones();
    mutants(more ? atoi(more) : 3000);
    limits();
    too_large();
    js_context_free(cx);
    js_runtime_free(rt);
    arena_free(&ar);
    TEST_DONE();
}
