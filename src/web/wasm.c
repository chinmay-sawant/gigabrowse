#include "fetch.h"
#include <pthread.h>
#include <stdatomic.h>

static const char* const g_names[] = {"compileStreaming", "instantiateStreaming"};

#define COMPILES_MAX 8

static _Atomic int g_compiles;

typedef struct Compile {
    WebInbox* in;
    JSContext* cx;
    JSWasmJob* job;
} Compile;

/**
 * Free a job whose realm is gone.
 * @param p (void*)
 * @return (void)
 */
static void compile_drop(void* p) {
    Compile* c = p;
    web_inbox_unref(c->in);
    if (c->job)
        js_wasm_job_free(c->job);
    free(c);
}

/**
 * The module is there: tell the script, on its own thread.
 * @param w (Web*)
 * @param p (void*)
 * @return (void)
 */
static void compile_done(Web* w, void* p) {
    Compile* c = p;
    web_background(w, -1);
    js_wasm_job_end(c->cx, c->job);
    c->job = NULL;
    compile_drop(c);
}

/**
 * Thread body: compile and post the module back.
 * @param p (void*)
 * @return (void*)
 */
static void* compile_thread(void* p) {
    Compile* c = p;
    js_wasm_job_run(c->job);
    atomic_fetch_sub(&g_compiles, 1);
    web_inbox_post(c->in, 0, compile_done, compile_drop, c);
    return NULL;
}

/**
 * Compile a module on a thread of its own; false when none can be had.
 * @param cx (JSContext*)
 * @param job (JSWasmJob*)
 * @return (bool)
 */
static bool compile_start(JSContext* cx, JSWasmJob* job) {
    if (atomic_fetch_add(&g_compiles, 1) >= COMPILES_MAX) {
        atomic_fetch_sub(&g_compiles, 1);
        return false;
    }
    Web* w     = web_of(cx);
    Compile* c = xcalloc(1, sizeof *c);
    *c         = (Compile){web_inbox_ref(web_inbox(w)), cx, job};
    web_background(w, 1);
    pthread_t id;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    bool started = !pthread_create(&id, &attr, compile_thread, c);
    pthread_attr_destroy(&attr);
    if (!started) {
        atomic_fetch_sub(&g_compiles, 1);
        web_background(w, -1);
        c->job = NULL;
        compile_drop(c);
    }
    return started;
}

/**
 * The start of error messages.
 * @param who (char[64])
 * @param inst (int) an index of g_names
 * @return (void)
 */
static void name_of(char who[64], int inst) {
    snprintf(who, 64, "WebAssembly.%s()", g_names[inst]);
}

/**
 * The bytes are there: compile them. d: [promise, instantiate, imports].
 * @param w (Web*)
 * @param d (JSValue)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue got_bytes(Web* w, JSValue d, JSValue v) {
    int inst = js_as_int(js_get_index(w->cx, d, 1));
    char who[64];
    u8* p;
    size_t n;
    JSArrayType t;
    bool view;
    name_of(who, inst);
    if (js_buffer_bytes(v, &p, &n, &t, &view))
        js_wasm_compile(w->cx, js_get_index(w->cx, d, 0), str_n((const char*)p, n), inst,
                        js_get_index(w->cx, d, 2), who);
    return JS_UNDEFINED;
}

/**
 * The response or its body failed: so does the promise.
 * @param w (Web*)
 * @param d (JSValue)
 * @param e (JSValue)
 * @return (JSValue)
 */
static JSValue failed(Web* w, JSValue d, JSValue e) {
    js_reject(w->cx, js_get_index(w->cx, d, 0), e);
    return JS_UNDEFINED;
}

/**
 * The response is there: check it, and compile its body while it comes in if that can be done.
 * @param w (Web*)
 * @param d (JSValue)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue got_response(Web* w, JSValue d, JSValue v) {
    int inst        = js_as_int(js_get_index(w->cx, d, 1));
    WebHasBody* o   = NULL;
    const char* bad = web_response_wasm(v, &o);
    if (bad)
        return failed(w, d,
                      web_type_exception(w, "Failed to execute '%s' on 'WebAssembly': %s",
                                         inst ? "instantiate" : "compile", bad));
    char who[64];
    name_of(who, inst);
    if (web_body_module(w, o, js_get_index(w->cx, d, 0), inst, js_get_index(w->cx, d, 2), who))
        return JS_UNDEFINED;
    JSValue bytes = web_body_buffer(w, o);
    if (js_is_exception(bytes))
        return failed(w, d, web_take(w));
    web_react(w, bytes, got_bytes, failed, d);
    return JS_UNDEFINED;
}

/**
 * WebAssembly.compileStreaming(source) and instantiateStreaming(source, imports) (magic 1).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue streaming(JSCall* c) {
    Web* w       = web_of(c->cx);
    JSValue p    = js_promise_new(c->cx);
    JSValue d[3] = {p, js_int(c->magic), js_argn(c, 1)};
    JSValue data = js_array(c->cx, d, 3);
    JSValue src  = js_promise_resolve(c->cx, js_argn(c, 0));
    if (js_is_exception(src))
        failed(w, data, web_take(w));
    else if (c->magic && !js_is_undefined(d[2]) && !js_is_object(d[2]))
        failed(w, data,
               web_type_exception(
                   w, "WebAssembly.instantiateStreaming(): Argument 1 must be an object"));
    else
        web_react(w, src, got_response, failed, data);
    return p;
}

/**
 * Add the two functions to the WebAssembly object of a window or worker.
 * @param w (Web*)
 * @return (void)
 */
void web_wasm_install(Web* w) {
    static const JSPropDef defs[] = {
        JS_IDL_METHOD("compileStreaming", streaming, 1, 0),
        JS_IDL_METHOD("instantiateStreaming", streaming, 1, 1),
    };
    js_set_wasm_host(js_runtime(w->cx), compile_start);
    JSValue ns = js_get(w->cx, js_global(w->cx), S("WebAssembly"));
    if (js_is_object(ns))
        js_define_props(w->cx, ns, defs, ARRAY_LEN(defs));
}
