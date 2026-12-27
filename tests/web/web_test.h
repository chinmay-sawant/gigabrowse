#ifndef WEB_TEST_H
#define WEB_TEST_H
#include "fake_page.h"
#include "../test.h"

static bool wt_done;

/**
 * Count a check made by script: ok(value, name).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue wt_ok(JSCall* c) {
    Arena a = {0};
    if (js_to_bool(c->cx, js_argn(c, 0)))
        t_pass_++;
    else {
        t_fail_++;
        fprintf(stderr, "FAIL " STR_FMT "\n", STR_ARG(js_to_str(c->cx, js_argn(c, 1), &a)));
    }
    arena_free(&a);
    return JS_UNDEFINED;
}

/**
 * Say that the test is over: done().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue wt_finish(JSCall* c) {
    wt_done = true;
    return JS_UNDEFINED;
}

/**
 * Collect garbage: gc().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue wt_gc(JSCall* c) {
    js_gc(js_runtime(c->cx));
    return JS_UNDEFINED;
}

/**
 * Define ok, eq, throws, done and gc in a new document.
 * @param p (Page*)
 * @return (void)
 */
static void wt_setup(Page* p) {
    JSContext* cx = web_context(p->web);
    JSValue g     = js_global(cx);
    js_set(cx, g, S("ok"), js_function(cx, S("ok"), wt_ok, 2, 0, NULL));
    js_set(cx, g, S("done"), js_function(cx, S("done"), wt_finish, 0, 0, NULL));
    js_set(cx, g, S("gc"), js_function(cx, S("gc"), wt_gc, 0, 0, NULL));
    web_run_script(p->web,
                   S("function eq(a, b, name) { ok(Object.is(a, b), name + ': got ' + String(a) + "
                     "', want ' + String(b)); }\n"
                     "function throws(fn, want, name) { try { fn(); } catch (e) { return "
                     "ok(String(e) === want, (name || '') + ': got ' + e + ', want ' + want); } "
                     "ok(false, name + ' did not throw'); }"),
                   S("web_test.h"), 1, NULL);
}

/**
 * Print console messages when WT_CONSOLE is set.
 * @param p (Page*)
 * @param level (int)
 * @param text (Str)
 * @return (void)
 */
static void wt_console(Page* p, int level, Str text) {
    if (getenv("WT_CONSOLE"))
        fprintf(stderr, "console: " STR_FMT "\n", STR_ARG(text));
}

/**
 * A page of its own runtime, kept for C code to look at.
 * @param html (const char*)
 * @return (Page*)
 */
static Page* wt_page(const char* html) {
    JSRuntime* rt = js_runtime_new();
    Page* p       = fake_page(rt, "/nonexistent", NULL, NULL);
    p->setup      = wt_setup;
    p->console    = wt_console;
    fake_load_html(p, str_c(html), S("http://example.test/dir/page.html?q#frag"));
    return p;
}

/**
 * Free a page and its runtime.
 * @param p (Page*)
 * @return (void)
 */
static void wt_free(Page* p) {
    JSRuntime* rt = p->rt;
    fake_free(p);
    js_gc(rt);
    js_runtime_free(rt);
}

/**
 * Runs until script calls done().
 * @param name (const char*)
 * @param html (const char*)
 * @return (void)
 */
__attribute__((unused)) static void wt_run(const char* name, const char* html) {
    wt_done = false;
    Page* p = wt_page(html);
    fake_run(p, 8000, &wt_done);
    if (!wt_done) {
        t_fail_++;
        fprintf(stderr, "FAIL %s: done() was never called\n", name);
    }
    wt_free(p);
}

/**
 * Run a script in the page.
 * @param p (Page*)
 * @param js (const char*)
 * @return (void)
 */
__attribute__((unused)) static void wt_eval(Page* p, const char* js) {
    web_run_script(p->web, str_c(js), S("test"), 1, NULL);
}
#endif
