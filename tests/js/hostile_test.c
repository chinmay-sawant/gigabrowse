#include "../child.h"
#include "../test.h"
#include "hostile_world.h"
#include "js.h"
#include <errno.h>
#include <math.h>

/**
 * Interrupt a script once the time at ud has passed.
 * @param ud (void*)
 * @return (bool)
 */
static bool stop(void* ud) { return now_ms() > *(f64*)ud; }

/**
 * Collect garbage: gc().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nat_gc(JSCall* c) {
    js_gc(js_runtime(c->cx));
    return JS_UNDEFINED;
}

/**
 * Detach a buffer: detach(buffer).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nat_detach(JSCall* c) {
    js_detach_arraybuffer(c->cx, js_argn(c, 0));
    return JS_UNDEFINED;
}

/**
 * Print a line, indented by its first digit: say(text).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nat_say(JSCall* c) {
    Arena a = {0};
    Str s   = js_to_str(c->cx, js_argn(c, 0), &a);
    fprintf(stderr, "%*s" STR_FMT "\n", s.n ? s.p[0] - '0' : 0, "", STR_ARG(str_sub(s, 1, s.n)));
    arena_free(&a);
    return JS_UNDEFINED;
}

/**
 * Run one seed in a fresh runtime for at most 8 seconds; loud prints each call.
 * @param seed (u32)
 * @param loud (bool)
 * @return (void)
 */
static void one(u32 seed, bool loud) {
    static const char* const stress[] = {"0", "0", "0", "997", "101", "13"};
    setenv("JS_GC_STRESS", stress[seed % ARRAY_LEN(stress)], 1);
    f64 done = now_ms() + 8000, end = done;
    JSRuntime* rt = js_runtime_new();
    js_set_interrupt(rt, stop, &end);
    js_set_memory_limit(rt, 128u << 20);
    js_set_stack_limit(rt, 512u << 10);
    JSContext* cx = js_context_new(rt);
    JSValue f     = js_eval(cx, str_c(hostile_world), S("hostile"), 1, JS_EVAL_SCRIPT);
    if (!js_is_function(f)) {
        Arena a = {0};
        Str s   = js_to_str(cx, js_take_exception(cx), &a);
        fprintf(stderr, "hostile: " STR_FMT "\n", STR_ARG(s));
        _exit(9);
    }
    JSValue args[4] = {js_int((i32)(seed * 2654435761u)),
                       js_function(cx, S("gc"), nat_gc, 0, 0, NULL),
                       js_function(cx, S("detach"), nat_detach, 1, 0, NULL),
                       loud ? js_function(cx, S("say"), nat_say, 1, 0, NULL) : JS_UNDEFINED};
    JSValue step    = js_call(cx, f, JS_UNDEFINED, 4, args);
    if (js_has_exception(cx))
        js_take_exception(cx);
    for (int i = 0; i < 300 && js_is_function(step) && now_ms() < done; i++) {
        end = now_ms() + 100;
        js_call(cx, step, JS_UNDEFINED, 0, NULL);
        if (js_has_exception(cx))
            js_take_exception(cx);
        if (i % 8 == 0)
            js_run_jobs(rt);
        if (js_has_exception(cx))
            js_take_exception(cx);
    }
    js_gc(rt);
    js_context_free(cx);
    js_runtime_free(rt);
}

/**
 * Run seeds in child processes and report those that crash or hang.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    os_args(&argc, &argv);
    return child_seeds(argc, argv, 4000, one);
}
