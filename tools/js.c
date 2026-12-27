#include "js_host.h"

static int status;
static JSValue* pending[64];
static int npending;

/**
 * Print an error with its stack to stderr and make the shell exit with 1.
 * @param cx (JSContext*)
 * @param e (JSValue)
 * @param what (const char*)
 * @return (void)
 */
static void report(JSContext* cx, JSValue e, const char* what) {
    Arena a    = {0};
    JSValue st = js_is_error(e) ? js_get(cx, e, S("stack")) : JS_UNDEFINED;
    if (js_is_exception(st))
        js_take_exception(cx);
    Str s = js_to_str(cx, js_is_string(st) ? st : e, &a);
    if (js_has_exception(cx)) {
        js_take_exception(cx);
        s = S("[object]");
    }
    fflush(stdout);
    fprintf(stderr, "%s" STR_FMT "\n", what, STR_ARG(s));
    arena_free(&a);
    status = 1;
}

/**
 * Keep track of rejected promises until they are handled or reported.
 * @param cx (JSContext*)
 * @param p (JSValue)
 * @param reason (JSValue)
 * @param handled (bool)
 * @return (void)
 */
static void rejection(JSContext* cx, JSValue p, JSValue reason, bool handled) {
    if (!handled) {
        if (npending < 64)
            pending[npending++] = js_root(js_runtime(cx), p);
        return;
    }
    for (int i = 0; i < npending; i++)
        if (*pending[i] == p) {
            js_unroot(js_runtime(cx), pending[i]);
            pending[i] = pending[--npending];
            return;
        }
}

/**
 * Report an error thrown by a queued job.
 * @param cx (JSContext*)
 * @param err (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void job_error(JSContext* cx, JSValue err, void* ud) { report(cx, err, "Uncaught "); }

/**
 * Print the arguments as strings, separated by spaces.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue print(JSCall* c) {
    for (int i = 0; i < c->argc; i++) {
        Arena a   = {0};
        JSValue v = c->argv[i];
        Str s     = js_is_symbol(v) ? S("Symbol()") : js_to_str(c->cx, v, &a);
        if (js_has_exception(c->cx)) {
            arena_free(&a);
            return JS_EXCEPTION;
        }
        if (i)
            putchar(' ');
        fwrite(s.p, 1, s.n, stdout);
        arena_free(&a);
    }
    putchar('\n');
    return JS_UNDEFINED;
}

/**
 * Collect garbage, as the global gc().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue gc(JSCall* c) {
    js_gc(js_runtime(c->cx));
    return JS_UNDEFINED;
}

/**
 * Return the monotonic time in milliseconds, as the global now().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue now(JSCall* c) { return js_number(now_ms()); }

/**
 * Clone a value as structuredClone() does, with at most 16 transferred objects.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue structured_clone(JSCall* c) {
    JSContext* cx = c->cx;
    if (!c->argc)
        return js_throw_error(cx, JS_TYPE_ERROR, "The \"value\" argument must be specified");
    JSValue o = js_argn(c, 1), l = js_is_object(o) ? js_get(cx, o, S("transfer")) : JS_UNDEFINED,
            t[16];
    if (js_is_exception(l))
        return l;
    int n = js_is_object(l) ? (int)js_length(cx, l) : 0;
    if (n > 16)
        return js_throw_error(cx, JS_RANGE_ERROR, "Too many transferred objects for this shell");
    for (int i = 0; i < n; i++)
        if (js_is_exception(t[i] = js_get_index(cx, l, (u32)i)))
            return JS_EXCEPTION;
    return js_structured_clone(cx, cx, js_argn(c, 0), t, n, NULL);
}

/**
 * Run the queued jobs, then report the rejections nobody handled.
 * @param cx (JSContext*)
 * @return (void)
 */
static void drain(JSContext* cx) {
    js_run_jobs(js_runtime(cx));
    for (; npending; npending--) {
        JSValue r;
        js_promise_state(*pending[npending - 1], &r);
        js_unroot(js_runtime(cx), pending[npending - 1]);
        report(cx, r, "Uncaught (in promise) ");
    }
}

/**
 * Run a script or load and evaluate a module, report its error and drain the jobs.
 * @param cx (JSContext*)
 * @param src (Str)
 * @param name (const char*)
 * @param module (bool)
 * @return (void)
 */
static void run(JSContext* cx, Str src, const char* name, bool module) {
    JSValue r;
    if (module) {
        r = js_host_load(cx, name, S(""));
        if (!js_is_exception(r))
            r = js_module_evaluate(cx, r);
    } else
        r = js_eval(cx, src, str_c(name), 1, JS_EVAL_SCRIPT);
    if (js_is_exception(r))
        report(cx, js_take_exception(cx), "Uncaught ");
    drain(cx);
}

/**
 * Run JavaScript files, modules or -e code in the engine without a browser around it.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    JSRuntime* rt                  = js_runtime_new();
    static const JSHostHooks hooks = {.import_dynamic    = js_host_import,
                                      .import_meta       = js_host_meta,
                                      .promise_rejection = rejection};
    js_set_host_hooks(rt, &hooks);
    js_set_job_error_handler(rt, job_error, NULL);
    JSContext* cx = js_context_new(rt);
    JSValue g     = js_global(cx);
    js_define(cx, g, S("print"), js_function(cx, S("print"), print, 1, 0, NULL), JS_WC);
    js_define(cx, g, S("gc"), js_function(cx, S("gc"), gc, 0, 0, NULL), JS_WC);
    js_define(cx, g, S("now"), js_function(cx, S("now"), now, 0, 0, NULL), JS_WC);
    js_define(cx, g, S("structuredClone"),
              js_function(cx, S("structuredClone"), structured_clone, 1, 0, NULL), JS_WC);
    bool module = false, timed = false, ran = false;
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        f64 t0        = now_ms();
        if (!strcmp(a, "-m")) {
            module = true;
            continue;
        }
        if (!strcmp(a, "-t")) {
            timed = true;
            continue;
        }
        if (!strcmp(a, "--mem") && i + 1 < argc) {
            js_set_memory_limit(rt, (size_t)atoi(argv[++i]) << 20);
            continue;
        }
        ran = true;
        if (!strcmp(a, "-e") && i + 1 < argc)
            run(cx, str_c(argv[++i]), "<command line>", false);
        else {
            Buf b = {0};
            if (!file_read(a, &b)) {
                fprintf(stderr, "js: cannot read %s\n", a);
                status = 2;
                break;
            }
            run(cx, b.p ? buf_str(&b) : S(""), a, module || str_ends(str_c(a), S(".mjs")));
            buf_free(&b);
        }
        if (timed)
            fprintf(stderr, "%.1f ms, %.1f MB\n", now_ms() - t0, (f64)js_heap_used(rt) / 1048576);
    }
    if (!ran) {
        fprintf(stderr, "usage: js [-m] [-t] [--mem MB] [-e CODE] file...\n");
        status = 2;
    }
    js_host_reset(rt);
    js_context_free(cx);
    js_runtime_free(rt);
    return status;
}
