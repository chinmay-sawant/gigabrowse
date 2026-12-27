#ifndef JS_HOST_H
#define JS_HOST_H
#include "js.h"
#include <stdio.h>

typedef struct ModEntry {
    char* key;
    JSContext* cx;
    JSValue* root;
} ModEntry;

static VEC(ModEntry) js_host_mods;

/**
 * Forget all loaded modules and unroot them; call it before freeing a context.
 * @param rt (JSRuntime*)
 * @return (void)
 */
static void js_host_reset(JSRuntime* rt) {
    for (size_t i = 0; i < js_host_mods.n; i++) {
        free(js_host_mods.p[i].key);
        js_unroot(rt, js_host_mods.p[i].root);
    }
    js_host_mods.n = 0;
}

/**
 * Resolve a specifier against the referrer's directory into a malloc'd path.
 * @param referrer (Str)
 * @param spec (Str)
 * @return (char*)
 */
static char* js_host_resolve(Str referrer, Str spec) {
    Buf b = {0};
    if (spec.n && spec.p[0] != '/') {
        size_t dir = referrer.n;
        while (dir && referrer.p[dir - 1] != '/')
            dir--;
        buf_puts(&b, str_n(referrer.p, dir));
        while (str_starts(spec, S("./")))
            spec = str_sub(spec, 2, spec.n);
    }
    buf_puts(&b, spec);
    buf_putc(&b, 0);
    return b.p;
}

/**
 * Load a module and all it imports. JS_EXCEPTION when a file is missing or does not parse.
 * @param cx (JSContext*)
 * @param path (const char*)
 * @param type (Str)
 * @return (JSValue)
 */
static JSValue js_host_load(JSContext* cx, const char* path, Str type) {
    Buf key = {0};
    buf_printf(&key, "%s\n" STR_FMT, path, STR_ARG(type));
    buf_putc(&key, 0);
    for (size_t i = 0; i < js_host_mods.n; i++)
        if (js_host_mods.p[i].cx == cx && !strcmp(js_host_mods.p[i].key, key.p)) {
            buf_free(&key);
            return *js_host_mods.p[i].root;
        }
    Buf src = {0};
    if (!file_read(path, &src)) {
        buf_free(&key);
        return js_throw_error(cx, JS_TYPE_ERROR, "Cannot find module '%s'", path);
    }
    bool json = str_eq(type, S("json"));
    JSValue m = type.n && !json
                    ? js_throw_error(cx, JS_TYPE_ERROR,
                                     "Import attribute type \"" STR_FMT "\" is not supported",
                                     STR_ARG(type))
                : json ? js_module_json(cx, buf_str(&src), str_c(path))
                       : js_module_compile(cx, src.p ? buf_str(&src) : S(""), str_c(path));
    buf_free(&src);
    if (js_is_exception(m)) {
        buf_free(&key);
        return m;
    }
    vec_push(&js_host_mods, (ModEntry){key.p, cx, js_root(js_runtime(cx), m)});
    for (int i = 0, n = js_module_nrequests(m); i < n; i++) {
        Str ty = js_module_request_type(cx, m, i);
        char tb[32];
        snprintf(tb, sizeof tb, STR_FMT, STR_ARG(ty));
        char* p   = js_host_resolve(str_c(path), js_module_request(cx, m, i));
        JSValue t = js_host_load(cx, p, str_c(tb));
        free(p);
        if (js_is_exception(t)) {
            for (size_t k = 0; k < js_host_mods.n; k++)
                if (*js_host_mods.p[k].root == m) {
                    free(js_host_mods.p[k].key);
                    js_unroot(js_runtime(cx), js_host_mods.p[k].root);
                    vec_remove(&js_host_mods, k);
                    break;
                }
            return t;
        }
        js_module_set_request(cx, m, i, t);
    }
    return m;
}

/**
 * Settle an import() promise with the module's namespace, or with the error (magic 1).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue js_host_import_done(JSCall* c) {
    JSValue cap = js_closure_get(c->callee, 0);
    if (c->magic)
        js_reject(c->cx, cap, js_argn(c, 0));
    else
        js_resolve(c->cx, cap, js_module_namespace(c->cx, js_closure_get(c->callee, 1)));
    return JS_UNDEFINED;
}

/**
 * Load the module of an import() in a job, since it never settles inside the call itself.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue js_host_import_job(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue cap   = js_closure_get(c->callee, 0);
    char *p       = str_dupz(js_str_atomic(cx, js_closure_get(c->callee, 1))),
         *ty      = str_dupz(js_str_atomic(cx, js_closure_get(c->callee, 2)));
    JSValue m     = js_host_load(cx, p, str_c(ty)),
            r     = js_is_exception(m) ? m : js_module_evaluate(cx, m);
    free(p);
    free(ty);
    if (js_is_exception(r)) {
        js_reject(cx, cap, js_take_exception(cx));
        return JS_UNDEFINED;
    }
    JSValue caps[2] = {cap, m};
    js_promise_then(cx, r, js_closure(cx, S(""), js_host_import_done, 1, 0, caps, 2),
                    js_closure(cx, S(""), js_host_import_done, 1, 1, caps, 2));
    return JS_UNDEFINED;
}

/**
 * Load the module of an import() in a job and settle the capability later (host hook).
 * @param cx (JSContext*)
 * @param referrer (Str)
 * @param specifier (Str)
 * @param type (Str)
 * @param cap (JSValue)
 * @return (void)
 */
static void js_host_import(JSContext* cx, Str referrer, Str specifier, Str type, JSValue cap) {
    char* p         = js_host_resolve(referrer, specifier);
    JSValue caps[3] = {cap, js_string(cx, str_c(p)), js_string(cx, type)};
    free(p);
    js_enqueue_job(cx, js_closure(cx, S(""), js_host_import_job, 0, 0, caps, 3), 0, NULL);
}

/**
 * Set the url property of import.meta (host hook).
 * @param cx (JSContext*)
 * @param mod (JSValue)
 * @param url (Str)
 * @param meta (JSValue)
 * @return (void)
 */
static void js_host_meta(JSContext* cx, JSValue mod, Str url, JSValue meta) {
    js_set(cx, meta, S("url"), js_string(cx, url));
}
#endif
