#include "builtin.h"
#include "typed.h"
#include "os.h"
#include "wasm.h"
#include "jit.h"
#include "debug.h"
#include <pthread.h>

/**
 * Create the one-character strings, predefined names, keywords and well-known symbols.
 * @param rt (JSRuntime*)
 * @return (void)
 */
static void init_atoms(JSRuntime* rt) {
    static const struct {
        u16 id;
        const char* s;
    } names[] = {

#define X(n) {A_##n, #n},
#define Y(n, s) {A_##n, s},
        KEYWORDS(Y) ATOMS(X, Y)
#undef X
#undef Y
    };

    static const struct {
        u16 id;
        const char* s;
    } syms[] = {

#define X(n) {SYM_##n, "Symbol." #n},
        SYMBOLS(X)
#undef X
    };
    static const u16 kw[] = {
#define Y(n, s) A_##n,
        KEYWORDS(Y)
#undef Y
    };
    for (u32 i = 0; i < 256; i++) {
        JSString* s      = jstr_alloc(rt, 1, false);
        s->l[0]          = (u8)i;
        rt->char_strs[i] = vcell(i - '0' < 10 ? s : jstr_atomize(rt, s));
    }
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        rt->atoms[names[i].id] = vcell(jstr_intern_utf8(rt, str_c(names[i].s)));
    for (size_t i = 0; i < ARRAY_LEN(kw); i++)
        vptr(rt->atoms[kw[i]])->cls = (u8)kw[i];
    for (size_t i = 0; i < ARRAY_LEN(syms); i++) {
        JSSymbol* s           = gc_alloc(rt, sizeof(JSSymbol), T_SYMBOL);
        s->kind               = syms[i].id == SYM_errorStack ? SYM_PRIVATE : SYM_WELLKNOWN;
        s->desc               = vcell(jstr_intern_utf8(rt, str_c(syms[i].s)));
        rt->atoms[syms[i].id] = vcell(s);
    }
    rt->empty_str = as_str(rt->atoms[A_empty]);
}

/**
 * Limit the C stack of the calling thread, on which the runtime must run from then on.
 * @param rt (JSRuntime*)
 * @param bytes (size_t)
 * @return (void)
 */
void js_set_stack_limit(JSRuntime* rt, size_t bytes) {
    char *low, *base;
    os_stack_bounds(&low, &base);
    size_t size = (size_t)(base - low), slack = size >= (2u << 20) ? 256u << 10 : 96u << 10;
    rt->stack_size = bytes;
    if (size > slack)
        bytes = MIN(bytes, size - slack);
    rt->stack_limit = base - bytes;
}

/**
 * Create a runtime for the calling thread; never NULL, free it with js_runtime_free.
 * @return (JSRuntime*)
 */
JSRuntime* js_runtime_new(void) {
    JSRuntime* rt = xcalloc(1, sizeof *rt);
    gc_init(rt);
    rt->gc_off++;
    rt->exc    = JS_UNDEFINED;
    rt->epoch  = 1;
    rt->budget = 20000;
    js_set_stack_limit(rt, 4u << 20);
    rt->stack = os_mem_new(VM_STACK_BYTES, 0);
    if (!rt->stack)
        panic("out of memory");
    rt->stack_end = rt->stack + VM_STACK_VALUES;
    rt->frames = rt->fp = xcalloc(VM_MAX_FRAMES, sizeof(Frame));
    rt->frames_end      = rt->frames + VM_MAX_FRAMES;
    rt->lookup          = xcalloc(LOOKUP_CACHE, sizeof(LookupEnt));
    rt->sites           = xcalloc(CALL_SITES, sizeof(CallSite));
    rt->keys            = xcalloc(KEY_CACHE, sizeof(KeyEnt));
    init_atoms(rt);
    jit_init();
    rt->gc_off--;
    return rt;
}

/**
 * Finalize all objects and free the heap; queued jobs are dropped.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void js_runtime_free(JSRuntime* rt) {
    jatomics_forget(rt);
    js_acts_free(rt);
    jd_free(rt);
    for (RootSlot* r = rt->roots; r; r = r->next)
        r->v = JS_UNDEFINED;
    rt->job_n = 0;
    gc_heap_free(rt);
    wasm_state_free(rt);
    for (RootSlot *r = rt->roots, *n; r; r = n) {
        n = r->next;
        free(r);
    }
    for (JSWeak *w = rt->weaks, *n; w; w = n) {
        n = w->next;
        free(w);
    }
    if (rt->free_hook)
        rt->free_hook(rt);
    os_mem_free(rt->stack, VM_STACK_BYTES);
    free(rt->frames);
    free(rt->lookup);
    free(rt->sites);
    free(rt->keys);
    free(rt->atoms_tab);
    free(rt->trans);
    free(rt->jobs);
    free(rt->classes);
    for (size_t i = 0; i < ARRAY_LEN(rt->scratch); i++)
        buf_free(&rt->scratch[i]);
    free(rt);
}

/**
 * Set what is called at the end of js_runtime_free.
 * @param rt (JSRuntime*)
 * @param fn (void (*)(JSRuntime*))
 * @return (void)
 */
void js_set_free_hook(JSRuntime* rt, void (*fn)(JSRuntime*)) { rt->free_hook = fn; }

/**
 * Return the runtime of a realm.
 * @param cx (JSContext*)
 * @return (JSRuntime*)
 */
JSRuntime* js_runtime(JSContext* cx) { return cx->rt; }

/**
 * Limit the heap; a script that exceeds it is stopped. 0 means no limit.
 * @param rt (JSRuntime*)
 * @param bytes (size_t)
 * @return (void)
 */
void js_set_memory_limit(JSRuntime* rt, size_t bytes) {
    rt->mem_limit  = bytes ? bytes : SIZE_MAX;
    rt->gc_trigger = MIN(rt->gc_trigger, MAX(bytes / 2, (size_t)1 << 20));
}

/**
 * Return the realm whose code asks the interrupt function, for that function.
 * @param rt (JSRuntime*)
 * @return (JSContext*)
 */
JSContext* js_interrupted(JSRuntime* rt) { return rt->polled; }

/**
 * Let no more script run in a realm; what runs there now ends when the interrupt function says so.
 * @param cx (JSContext*)
 * @return (void)
 */
void js_halt(JSContext* cx) { cx->halted = true; }

/**
 * Tell whether a realm was halted.
 * @param cx (const JSContext*)
 * @return (bool)
 */
bool js_halted(const JSContext* cx) { return cx->halted; }

/**
 * Refuse a call from the host into a halted realm, which then looks like one that was stopped.
 * @param cx (JSContext*)
 * @return (bool) false when script is on the stack, which ends by itself
 */
bool js_refuse(JSContext* cx) {
    JSRuntime* rt = cx->rt;
    if (rt->fp > rt->frames)
        return false;
    rt->exc     = JS_NULL;
    rt->has_exc = rt->terminating = true;
    return true;
}

/**
 * Set the hook polled on loops and calls; when it returns true the script is stopped.
 * @param rt (JSRuntime*)
 * @param fn (bool (*)(void*))
 * @param ud (void*)
 * @return (void)
 */
void js_set_interrupt(JSRuntime* rt, bool (*fn)(void*), void* ud) {
    rt->interrupt    = fn;
    rt->interrupt_ud = ud;
}

#define BUILTIN(n) void js_init_##n(JSContext* cx);
#include "builtin_list.h"
#undef BUILTIN
void lib_object(JSContext* cx);
void lib_function(JSContext* cx);
void lib_error(JSContext* cx);
void lib_iterator(JSContext* cx);
void lib_array(JSContext* cx);
void lib_symbol(JSContext* cx);
void lib_number(JSContext* cx);
void lib_string(JSContext* cx);
void lib_math(JSContext* cx);
void lib_promise(JSContext* cx);
void lib_collections(JSContext* cx);
void lib_global(JSContext* cx);
void lib_disposable(JSContext* cx);

/**
 * Do nothing: %Function.prototype% as a function.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue noop(JSCall* c) { return JS_UNDEFINED; }

/**
 * Create a realm with all builtins; it lives until js_context_free and nothing refers to it.
 * @param rt (JSRuntime*)
 * @return (JSContext*)
 */
JSContext* js_context_new(JSRuntime* rt) {
    JSContext* cx = gc_alloc(rt, sizeof(JSContext), T_REALM);
    cx->rt        = rt;
    cx->rooted    = true;
    cx->next_ctx  = rt->contexts;
    rt->contexts  = cx;
    rt->gc_off++;
    for (int i = 0; i < I_COUNT; i++)
        cx->in[i] = JS_UNDEFINED;
    JSObject* op = jo_alloc(cx, C_OBJECT, sizeof(JSObject), jshape_root(rt, JS_NULL), 0, 0);
    op->h.flags2 |= OF2_IMMUTABLE_PROTO;
    cx->in[I_ObjectPrototype] = vcell(op);
    cx->sh_object             = jshape_root(rt, vcell(op));
    JSNativeFn* fp = (JSNativeFn*)jo_alloc(cx, C_NATIVE, sizeof(JSNativeFn), cx->sh_object, 2,
                                           offsetof(JSNativeFn, inl));
    fp->o.h.flags |= OF_CALLABLE;
    fp->fn                      = noop;
    fp->cx                      = cx;
    cx->in[I_FunctionPrototype] = vcell(fp);
    jo_add(cx, &fp->o, AK(length), js_int(0), PA_C);
    jo_add(cx, &fp->o, AK(name), AK(empty), PA_C);
    cx->sh_native     = jshape_add(rt, jshape_add(rt, jshape_root(rt, vcell(fp)), AK(length), PA_C),
                                   AK(name), PA_C);
    cx->sh_fn_noproto = cx->sh_native;
    cx->sh_fn         = jshape_add(rt, cx->sh_native, AK(prototype), PA_W);
    cx->sh_fn_proto   = jshape_add(rt, cx->sh_object, AK(constructor), PA_WC);
    cx->sh_iter_result =
        jshape_add(rt, jshape_add(rt, cx->sh_object, AK(value), PA_WEC), AK(done), PA_WEC);
    cx->sh_args = jshape_add(rt,
                             jshape_add(rt, jshape_add(rt, cx->sh_object, AK(length), PA_WC),
                                        rt->atoms[SYM_iterator], PA_WC),
                             AK(callee), PA_WC);
    JSObject* ap =
        jo_alloc(cx, C_ARRAY, sizeof(JSObject), jshape_root_x(rt, vcell(op), true), 0, 0);
    cx->in[I_ArrayPrototype] = vcell(ap);
    cx->sh_array             = jshape_root_x(rt, vcell(ap), true);
    cx->global               = jo_alloc(cx, C_OBJECT, sizeof(JSHostObj), cx->sh_object, 0, 0);
    cx->global_this          = vcell(cx->global);
    lib_object(cx);
    lib_function(cx);
    lib_error(cx);
    lib_symbol(cx);
    lib_iterator(cx);
    lib_array(cx);
    lib_promise(cx);
    lib_number(cx);
    lib_string(cx);
    lib_math(cx);
    lib_collections(cx);
    lib_disposable(cx);
    lib_global(cx);
#define BUILTIN(n) js_init_##n(cx);
#include "builtin_list.h"
#undef BUILTIN
    rt->gc_off--;
    return cx;
}

/**
 * Give up a realm; its memory goes once no object of it is reachable.
 * @param cx (JSContext*)
 * @return (void)
 */
void js_context_free(JSContext* cx) { cx->rooted = false; }

/**
 * Return the value of globalThis.
 * @param cx (JSContext*)
 * @return (JSValue)
 */
JSValue js_global(JSContext* cx) { return cx->global_this; }

/**
 * Return the embedder's pointer of the realm.
 * @param cx (JSContext*)
 * @return (void*)
 */
void* js_context_opaque(JSContext* cx) { return cx->opaque; }

/**
 * Store an embedder's pointer in the realm.
 * @param cx (JSContext*)
 * @param p (void*)
 * @return (void)
 */
void js_set_context_opaque(JSContext* cx, void* p) { cx->opaque = p; }

/**
 * Keep a value alive in a slot that may be read and written; release it with js_unroot.
 * @param rt (JSRuntime*)
 * @param v (JSValue)
 * @return (JSValue*)
 */
JSValue* js_root(JSRuntime* rt, JSValue v) {
    RootSlot* r = xcalloc(1, sizeof *r);
    r->v        = v;
    r->next     = rt->roots;
    if (r->next)
        r->next->prev = r;
    rt->roots = r;
    return &r->v;
}

/**
 * Release a slot of js_root; NULL is ignored.
 * @param rt (JSRuntime*)
 * @param slot (JSValue*)
 * @return (void)
 */
void js_unroot(JSRuntime* rt, JSValue* slot) {
    if (!slot)
        return;
    RootSlot* r = (RootSlot*)(void*)slot;
    if (r->prev)
        r->prev->next = r->next;
    else
        rt->roots = r->next;
    if (r->next)
        r->next->prev = r->prev;
    free(r);
}

/**
 * Make a weak handle, which does not keep v alive; free it with js_weak_free.
 * @param rt (JSRuntime*)
 * @param v (JSValue)
 * @return (JSWeak*)
 */
JSWeak* js_weak_new(JSRuntime* rt, JSValue v) {
    JSWeak* w = xcalloc(1, sizeof *w);
    w->v      = v;
    w->next   = rt->weaks;
    if (w->next)
        w->next->prev = w;
    rt->weaks = w;
    return w;
}

/**
 * Return the value of a weak handle, or undefined once it was collected.
 * @param w (JSWeak*)
 * @return (JSValue)
 */
JSValue js_weak_get(JSWeak* w) { return w->v; }

/**
 * Free a weak handle; NULL is ignored.
 * @param rt (JSRuntime*)
 * @param w (JSWeak*)
 * @return (void)
 */
void js_weak_free(JSRuntime* rt, JSWeak* w) {
    if (!w)
        return;
    if (w->prev)
        w->prev->next = w->next;
    else
        rt->weaks = w->next;
    if (w->next)
        w->next->prev = w->prev;
    free(w);
}

/**
 * Make a string from WTF-8.
 * @param cx (JSContext*)
 * @param s (Str)
 * @return (JSValue)
 */
JSValue js_string(JSContext* cx, Str s) { return vcell(jstr_utf8(cx->rt, s)); }

/**
 * Make a string from UTF-16 units; RangeError when it would be too long.
 * @param cx (JSContext*)
 * @param p (const u16*)
 * @param n (size_t)
 * @return (JSValue)
 */
JSValue js_string16(JSContext* cx, const u16* p, size_t n) {
    return n > JSTR_MAX ? jerr_range(cx, "Invalid string length")
                        : vcell(jstr_utf16(cx->rt, p, (u32)n));
}

/**
 * Make a new unique symbol; a description with p NULL means none.
 * @param cx (JSContext*)
 * @param d (Str)
 * @return (JSValue)
 */
JSValue js_symbol(JSContext* cx, Str d) {
    JSValue desc = d.p ? js_string(cx, d) : JS_UNDEFINED;
    JSSymbol* s  = gc_alloc(cx->rt, sizeof *s, T_SYMBOL);
    s->desc      = desc;
    return vcell(s);
}

/**
 * Return a well-known symbol by name, such as "iterator"; undefined when there is none.
 * @param cx (JSContext*)
 * @param name (Str)
 * @return (JSValue)
 */
JSValue js_well_known(JSContext* cx, Str name) {
    for (int i = SYM_iterator; i < ATOM_COUNT; i++) {
        JSString* d = as_str(as_sym(cx->rt->atoms[i])->desc);
        if (jstr_len(d) == name.n + 7 && !memcmp(jstr_l(d) + 7, name.p, name.n))
            return cx->rt->atoms[i];
    }
    return JS_UNDEFINED;
}

/**
 * Convert to a string in the arena; p is NULL when the conversion threw.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param a (Arena*)
 * @return (Str)
 */
Str js_to_str(JSContext* cx, JSValue v, Arena* a) {
    v = jv_to_str(cx, v);
    if (v == JS_EXCEPTION)
        return (Str){0};
    Buf b = {0};
    jstr_to_buf(cx->rt, as_str(v), &b);
    Str r = arena_str(a, buf_str(&b));
    buf_free(&b);
    return r.p ? r : S("");
}

/**
 * Return a string as WTF-8, borrowed: up to 8 non-ASCII results are valid at a time.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (Str)
 */
Str js_str_atomic(JSContext* cx, JSValue v) {
    JSString* s = jstr_flat(cx->rt, as_str(v));
    u32 n       = jstr_len(s);
    if (!jstr_wide(s)) {
        const u8* p = jstr_l(s);
        u8 or       = 0;
        for (u32 i = 0; i < n; i++)
            or |= p[i];
        if (or < 128)
            return (Str){(const char*)p, n};
    }
    Buf* b = &cx->rt->scratch[cx->rt->scratch_at++ % ARRAY_LEN(cx->rt->scratch)];
    b->n   = 0;
    jstr_to_buf(cx->rt, s, b);
    return buf_str(b);
}

/**
 * Convert to an object; NULL with a TypeError for undefined and null.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSObject*)
 */
static JSObject* to_obj(JSContext* cx, JSValue v) {
    v = js_to_object(cx, v);
    return v == JS_EXCEPTION ? NULL : as_obj(v);
}

/**
 * Create an ordinary object with the realm's Object.prototype.
 * @param cx (JSContext*)
 * @return (JSValue)
 */
JSValue js_object(JSContext* cx) { return vcell(jo_new_plain(cx, 4)); }

/**
 * Create an ordinary object with the given prototype, an object or null.
 * @param cx (JSContext*)
 * @param proto (JSValue)
 * @return (JSValue)
 */
JSValue js_object_proto(JSContext* cx, JSValue proto) { return vcell(jo_new(cx, proto)); }

/**
 * Get a named property of any value; JS_EXCEPTION when it threw.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (Str)
 * @return (JSValue)
 */
JSValue js_get(JSContext* cx, JSValue o, Str name) {
    return jv_get(cx, o, atom_utf8(cx->rt, name));
}

/**
 * Get a property by any key value; JS_EXCEPTION when it threw.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param key (JSValue)
 * @return (JSValue)
 */
JSValue js_get_v(JSContext* cx, JSValue o, JSValue key) {
    PropKey k;
    return jv_to_key(cx, key, &k) ? jv_get(cx, o, k) : JS_EXCEPTION;
}

/**
 * Get an indexed property; JS_EXCEPTION when it threw.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param i (u32)
 * @return (JSValue)
 */
JSValue js_get_index(JSContext* cx, JSValue o, u32 i) { return jv_get(cx, o, KEY_INDEX(i)); }

/**
 * Set a named property as strict code does: a refusal throws. False on exception.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (Str)
 * @param v (JSValue)
 * @return (bool)
 */
bool js_set(JSContext* cx, JSValue o, Str name, JSValue v) {
    return jv_set(cx, o, atom_utf8(cx->rt, name), v, true) >= 0;
}

/**
 * Set a named property as sloppy code does: a refusal is ignored. False on exception.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (Str)
 * @param v (JSValue)
 * @return (bool)
 */
bool js_put(JSContext* cx, JSValue o, Str name, JSValue v) {
    return jv_set(cx, o, atom_utf8(cx->rt, name), v, false) >= 0;
}

/**
 * Set a property by any key value, throwing when refused; false on exception.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param key (JSValue)
 * @param v (JSValue)
 * @return (bool)
 */
bool js_set_v(JSContext* cx, JSValue o, JSValue key, JSValue v) {
    PropKey k;
    return jv_to_key(cx, key, &k) && jv_set(cx, o, k, v, true) >= 0;
}

/**
 * Set an indexed property, throwing when refused; false on exception.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param i (u32)
 * @param v (JSValue)
 * @return (bool)
 */
bool js_set_index(JSContext* cx, JSValue o, u32 i, JSValue v) {
    return jv_set(cx, o, KEY_INDEX(i), v, true) >= 0;
}

/**
 * Tell whether a property exists, inherited ones included; -1 on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param name (Str)
 * @return (int)
 */
int js_has(JSContext* cx, JSValue v, Str name) {
    JSObject* o = to_obj(cx, v);
    return o ? jo_has(cx, o, atom_utf8(cx->rt, name)) : -1;
}

/**
 * Tell whether an own property exists; -1 on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param name (Str)
 * @return (int)
 */
int js_has_own(JSContext* cx, JSValue v, Str name) {
    JSObject* o = to_obj(cx, v);
    PropDesc d;
    return o ? jo_get_own(cx, o, atom_utf8(cx->rt, name), &d) : -1;
}

/**
 * Delete a property; false with a TypeError when it cannot be deleted.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param name (Str)
 * @return (bool)
 */
bool js_delete(JSContext* cx, JSValue v, Str name) {
    JSObject* o = to_obj(cx, v);
    PropKey k   = atom_utf8(cx->rt, name);
    int r       = o ? jo_delete(cx, o, k) : -1;
    if (r == 0)
        jerr_key(cx, JS_TYPE_ERROR, "Cannot delete property '%s'", k);
    return r > 0;
}

/**
 * Define a data property with attributes JS_*; false on exception.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param k (PropKey)
 * @param v (JSValue)
 * @param attrs (int)
 * @return (bool)
 */
static bool define_key(JSContext* cx, JSValue o, PropKey k, JSValue v, int attrs) {
    return jo_define_or_throw(cx, as_obj(o), k, &PD_DATA(v, (u32)attrs));
}

/**
 * Define a named data property, replacing a configurable one; false on exception.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (Str)
 * @param v (JSValue)
 * @param attrs (int)
 * @return (bool)
 */
bool js_define(JSContext* cx, JSValue o, Str name, JSValue v, int attrs) {
    return define_key(cx, o, atom_utf8(cx->rt, name), v, attrs);
}

/**
 * Define a data property by any key value; false on exception.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param key (JSValue)
 * @param v (JSValue)
 * @param attrs (int)
 * @return (bool)
 */
bool js_define_v(JSContext* cx, JSValue o, JSValue key, JSValue v, int attrs) {
    PropKey k;
    return jv_to_key(cx, key, &k) && define_key(cx, o, k, v, attrs);
}

/**
 * Define an accessor; g and s may be undefined, JS_WRITABLE is ignored. False on exception.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param k (PropKey)
 * @param g (JSValue)
 * @param s (JSValue)
 * @param attrs (int)
 * @return (bool)
 */
static bool define_accessor(JSContext* cx, JSValue o, PropKey k, JSValue g, JSValue s, int attrs) {
    PropDesc d = {.value = JS_UNDEFINED,
                  .get   = g,
                  .set   = s,
                  .flags = (u16)((attrs & (PA_E | PA_C)) | PA_ACC | PD_HAS_E | PD_HAS_C |
                                 PD_HAS_GET | PD_HAS_SET)};
    return jo_define_or_throw(cx, as_obj(o), k, &d);
}

/**
 * Define a named accessor property; g and s may be undefined. False on exception.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (Str)
 * @param g (JSValue)
 * @param s (JSValue)
 * @param attrs (int)
 * @return (bool)
 */
bool js_define_accessor(JSContext* cx, JSValue o, Str name, JSValue g, JSValue s, int attrs) {
    return define_accessor(cx, o, atom_utf8(cx->rt, name), g, s, attrs);
}

/**
 * Return [[GetPrototypeOf]] of a value: an object, null or JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue js_get_proto(JSContext* cx, JSValue v) {
    JSObject* o = to_obj(cx, v);
    return o ? jo_get_proto(cx, o) : JS_EXCEPTION;
}

/**
 * Change the prototype of an object, throwing when refused; primitives are left alone.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param proto (JSValue)
 * @return (bool)
 */
bool js_set_proto(JSContext* cx, JSValue o, JSValue proto) {
    int r = v_obj(o) ? jo_set_proto(cx, as_obj(o), proto) : 1;
    if (r == 0)
        jerr_type(cx, "Cannot set prototype of this object");
    return r > 0;
}

/**
 * Return the own enumerable string keys as an array, like Object.keys.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue js_own_keys(JSContext* cx, JSValue v) {
    JSObject* o = to_obj(cx, v);
    JList keys = {0}, out = {0};
    if (!o || !jo_own_keys(cx, o, &keys))
        return JS_EXCEPTION;
    for (u32 i = 0; i < keys.n; i++) {
        PropDesc d;
        if (key_is_symbol(keys.a->v[i]))
            continue;
        int r = jo_get_own(cx, o, keys.a->v[i], &d);
        if (r < 0)
            return JS_EXCEPTION;
        if (r && d.flags & PA_E)
            jlist_push(cx, &out, key_to_value(cx->rt, keys.a->v[i]));
    }
    return jo_array_from_list(cx, &out);
}

/**
 * Call cb for each own enumerable key; false when something threw or cb stopped.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param cb (bool (*)(JSContext* cx, JSValue key, void* ud))
 * @param ud (void*)
 * @return (bool)
 */
bool js_each_own(JSContext* cx, JSValue v, bool (*cb)(JSContext* cx, JSValue key, void* ud),
                 void* ud) {
    JSObject* o = to_obj(cx, v);
    JList keys  = {0};
    if (!o || !jo_own_keys(cx, o, &keys))
        return false;
    for (u32 i = 0; i < keys.n; i++) {
        PropDesc d;
        int r = jo_get_own(cx, o, keys.a->v[i], &d);
        if (r < 0 || (r && d.flags & PA_E && !cb(cx, key_to_value(cx->rt, keys.a->v[i]), ud)))
            return false;
    }
    return true;
}

/**
 * Make an array of n items; with items NULL its n elements are holes.
 * @param cx (JSContext*)
 * @param items (const JSValue*)
 * @param n (u32)
 * @return (JSValue)
 */
JSValue js_array(JSContext* cx, const JSValue* items, u32 n) {
    JSObject* a = jo_new_array(cx, n);
    if (n && items)
        memcpy(a->elems, items, (size_t)n * 8);
    if (items)
        a->nelems = n;
    a->len = n;
    return vcell(a);
}

/**
 * Append to an array without calling setters; false on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param x (JSValue)
 * @return (bool)
 */
bool js_array_push(JSContext* cx, JSValue v, JSValue x) {
    JSObject* a = as_obj(v);
    if (obj_is_dense_array(a) && a->nelems == a->len && !(a->h.flags & OF_NOEXT)) {
        jo_array_push(cx, a, x);
        return true;
    }
    i64 n = js_length(cx, v);
    return n >= 0 && jo_create_data(cx, a, KEY_INDEX((u32)n), x);
}

/**
 * Return the length property as LengthOfArrayLike does, or -1 on exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (i64)
 */
i64 js_length(JSContext* cx, JSValue v) {
    i64 n;
    JSObject* o = to_obj(cx, v);
    return o && jv_length(cx, o, &n) ? n : -1;
}

/**
 * Call a function; TypeError when f is not callable.
 * @param cx (JSContext*)
 * @param f (JSValue)
 * @param this_val (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
JSValue js_call(JSContext* cx, JSValue f, JSValue this_val, int argc, const JSValue* argv) {
    if (UNLIKELY(cx->halted) && js_refuse(cx))
        return JS_EXCEPTION;
    return jv_call(cx, f, this_val, argc, argv);
}

/**
 * Construct an object as new does; TypeError when f is no constructor.
 * @param cx (JSContext*)
 * @param f (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
JSValue js_construct(JSContext* cx, JSValue f, int argc, const JSValue* argv) {
    if (UNLIKELY(cx->halted) && js_refuse(cx))
        return JS_EXCEPTION;
    return jv_construct(cx, f, argc, argv, f);
}

/**
 * Implement instanceof; exceptions are swallowed and count as false.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param ctor (JSValue)
 * @return (bool)
 */
bool js_instance_of(JSContext* cx, JSValue v, JSValue ctor) {
    int r = jv_instanceof(cx, v, ctor);
    if (r < 0)
        js_take_exception(cx);
    return r > 0;
}

/**
 * Create a native function named by a property key; it is no constructor.
 * @param cx (JSContext*)
 * @param name (PropKey)
 * @param fn (JSNative)
 * @param length (int)
 * @param magic (int)
 * @return (JSValue)
 */
JSValue jfn_native(JSContext* cx, PropKey name, JSNative fn, int length, int magic) {
    JSNativeFn* f = (JSNativeFn*)jo_alloc(cx, C_NATIVE, sizeof(JSNativeFn), cx->sh_native, 2,
                                          offsetof(JSNativeFn, inl));
    f->o.h.flags |= OF_CALLABLE;
    f->fn     = fn;
    f->cx     = cx;
    f->magic  = magic;
    f->inl[0] = js_int(length);
    f->inl[1] = AK(empty);
    if (key_is_index(name) || !v_str(name))
        jfn_set_name(cx, &f->o, name, NULL);
    else
        f->inl[1] = name;
    return vcell(f);
}

/**
 * Create a native function; data reaches it as JSCall.data and is not owned.
 * @param cx (JSContext*)
 * @param name (Str)
 * @param fn (JSNative)
 * @param length (int)
 * @param magic (int)
 * @param data (void*)
 * @return (JSValue)
 */
JSValue js_function(JSContext* cx, Str name, JSNative fn, int length, int magic, void* data) {
    JSValue f          = jfn_native(cx, vcell(jstr_intern_utf8(cx->rt, name)), fn, length, magic);
    as_native(f)->data = data;
    return f;
}

/**
 * Create a native function that keeps copies of ncaps values, see js_closure_get.
 * @param cx (JSContext*)
 * @param name (Str)
 * @param fn (JSNative)
 * @param length (int)
 * @param magic (int)
 * @param caps (const JSValue*)
 * @param ncaps (int)
 * @return (JSValue)
 */
JSValue js_closure(JSContext* cx, Str name, JSNative fn, int length, int magic, const JSValue* caps,
                   int ncaps) {
    JSValue f   = jfn_native(cx, name.n ? vcell(jstr_intern_utf8(cx->rt, name)) : AK(empty), fn,
                             length, magic);
    ValArray* a = valarray_new(cx->rt, (u32)MAX(ncaps, 1));
    if (ncaps)
        memcpy(a->v, caps, (size_t)ncaps * 8);
    as_native(f)->caps = a;
    return f;
}

/**
 * Return captured value i of a closure, or undefined out of range.
 * @param callee (JSValue)
 * @param i (int)
 * @return (JSValue)
 */
JSValue js_closure_get(JSValue callee, int i) {
    ValArray* a = as_native(callee)->caps;
    return a && (u32)i < a->h.aux ? a->v[i] : JS_UNDEFINED;
}

/**
 * Create a constructor of kind NK_* and link it with its prototype and parent class.
 * @param cx (JSContext*)
 * @param name (Str)
 * @param fn (JSNative)
 * @param length (int)
 * @param magic (int)
 * @param proto (JSValue)
 * @param parent (JSValue)
 * @param kind (u8)
 * @return (JSValue)
 */
static JSValue make_ctor(JSContext* cx, Str name, JSNative fn, int length, int magic, JSValue proto,
                         JSValue parent, u8 kind) {
    JSValue f = js_function(cx, name, fn, length, magic, NULL);
    vptr(f)->flags |= OF_CTOR;
    as_native(f)->kind = kind;
    if (v_obj(parent))
        jshape_set_proto(cx->rt, as_obj(f), parent);
    if (v_obj(proto)) {
        jo_add(cx, as_obj(f), AK(prototype), proto, 0);
        define_key(cx, proto, AK(constructor), f, PA_WC);
    }
    return f;
}

/**
 * Create a constructor, linked with its prototype object and parent constructor if given.
 * @param cx (JSContext*)
 * @param name (Str)
 * @param fn (JSNative)
 * @param length (int)
 * @param magic (int)
 * @param proto (JSValue)
 * @param parent (JSValue)
 * @return (JSValue)
 */
JSValue js_constructor(JSContext* cx, Str name, JSNative fn, int length, int magic, JSValue proto,
                       JSValue parent) {
    return make_ctor(cx, name, fn, length, magic, proto, parent, NK_CTOR);
}

/**
 * Define a table of methods, accessors and constants on an object; false on exception.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param d (const JSPropDef*)
 * @param n (size_t)
 * @return (bool)
 */
bool js_define_props(JSContext* cx, JSValue o, const JSPropDef* d, size_t n) {
    for (size_t i = 0; i < n; i++, d++) {
        PropKey k = d->name[0] == '@' && d->name[1] == '@' ? js_well_known(cx, str_c(d->name + 2))
                                                           : atom_utf8(cx->rt, str_c(d->name));
        bool ok   = true;
        switch (d->kind) {
        case JS_DEF_METHOD:
            ok = define_key(cx, o, k, jfn_native(cx, k, d->fn, d->length, d->magic), d->attrs);
            break;
        case JS_DEF_ACCESSOR: {
            JSValue g = d->fn ? jfn_native(cx, AK(empty), d->fn, 0, d->magic) : JS_UNDEFINED,
                    s = d->setter ? jfn_native(cx, AK(empty), d->setter, 1, d->magic)
                                  : JS_UNDEFINED;
            if (d->fn)
                jfn_set_name(cx, as_obj(g), k, "get ");
            if (d->setter)
                jfn_set_name(cx, as_obj(s), k, "set ");
            ok = define_accessor(cx, o, k, g, s, d->attrs);
            break;
        }
        case JS_DEF_NUM:
            ok = define_key(cx, o, k, js_number(d->num), d->attrs);
            break;
        case JS_DEF_STR:
            ok = define_key(cx, o, k, vcell(jstr_intern_utf8(cx->rt, str_c(d->str))), d->attrs);
            break;
        }
        if (!ok)
            return false;
    }
    return true;
}

/**
 * Define a writable, configurable property of the global object.
 * @param cx (JSContext*)
 * @param name (const char*)
 * @param v (JSValue)
 * @return (void)
 */
void jb_global(JSContext* cx, const char* name, JSValue v) {
    define_key(cx, vcell(cx->global), atom_c(cx->rt, name), v, PA_WC);
}

/**
 * Create an ordinary object as an intrinsic prototype, inheriting from parent or Object.prototype.
 * @param cx (JSContext*)
 * @param slot (Intrinsic)
 * @param parent (JSValue)
 * @return (JSValue)
 */
JSValue jb_proto(JSContext* cx, Intrinsic slot, JSValue parent) {
    return cx->in[slot] = vcell(jo_new(cx, v_obj(parent) ? parent : cx->in[I_ObjectPrototype]));
}

/**
 * Create a constructor that is not a property of the global object.
 * @param cx (JSContext*)
 * @param name (const char*)
 * @param fn (JSNative)
 * @param proto (JSValue)
 * @return (JSValue)
 */
JSValue jb_hidden(JSContext* cx, const char* name, JSNative fn, JSValue proto) {
    return make_ctor(cx, str_c(name), fn, 0, 0, proto, JS_UNDEFINED, JB_CTOR);
}

/**
 * Create a global constructor and its prototype, recording both as intrinsics unless I_NONE.
 * @param cx (JSContext*)
 * @param name (const char*)
 * @param fn (JSNative)
 * @param length (int)
 * @param magic (int)
 * @param kind (int)
 * @param cs (Intrinsic)
 * @param ps (Intrinsic)
 * @param proto (JSValue)
 * @param parent (JSValue)
 * @return (JSValue)
 */
JSValue jb_class(JSContext* cx, const char* name, JSNative fn, int length, int magic, int kind,
                 Intrinsic cs, Intrinsic ps, JSValue proto, JSValue parent) {
    if (!v_obj(proto))
        proto = vcell(jo_new(cx, cx->in[I_ObjectPrototype]));
    JSValue f = make_ctor(cx, str_c(name), fn, length, magic, proto, parent, (u8)kind);
    if (ps != I_NONE)
        cx->in[ps] = proto;
    if (cs != I_NONE)
        cx->in[cs] = f;
    jb_global(cx, name, f);
    return f;
}

/**
 * Define one method, "@@name" for a well-known symbol, and return the function.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (const char*)
 * @param fn (JSNative)
 * @param length (int)
 * @param magic (int)
 * @return (JSValue)
 */
JSValue jb_method(JSContext* cx, JSValue o, const char* name, JSNative fn, int length, int magic) {
    JSPropDef d = JS_METHOD(name, fn, length, magic);
    js_define_props(cx, o, &d, 1);
    return jo_get(cx, as_obj(o),
                  name[0] == '@' && name[1] == '@' ? js_well_known(cx, str_c(name + 2))
                                                   : atom_c(cx->rt, name),
                  o);
}

/**
 * Throw the TypeError for a method called on the wrong kind of this value.
 * @param cx (JSContext*)
 * @param method (const char*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jb_incompatible(JSContext* cx, const char* method, JSValue v) {
    Buf b = {0};
    jv_describe(cx, v, &b);
    jerr_type(cx, "Method %s called on incompatible receiver " STR_FMT, method,
              STR_ARG(buf_str(&b)));
    buf_free(&b);
    return JS_EXCEPTION;
}

/**
 * Return the this value as an object of class cls; NULL with a TypeError otherwise.
 * @param c (JSCall*)
 * @param cls (ObjClass)
 * @param method (const char*)
 * @return (JSObject*)
 */
JSObject* jb_this(JSCall* c, ObjClass cls, const char* method) {
    if (v_class(c->this_val, cls))
        return as_obj(c->this_val);
    jb_incompatible(c->cx, method, c->this_val);
    return NULL;
}

/**
 * Return the class definition of a C_HOST object.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @return (const JSClassDef*)
 */
static const JSClassDef* host_def(JSRuntime* rt, JSObject* o) {
    return rt->classes[((JSHostObj*)o)->class_id - 1];
}

/**
 * Return the class definition behind a value, or NULL when it is no host object.
 * @param rt (JSRuntime*)
 * @param v (JSValue)
 * @return (const JSClassDef*)
 */
const JSClassDef* jhost_def(JSRuntime* rt, JSValue v) {
    return v_class(v, C_HOST) ? host_def(rt, as_obj(v)) : NULL;
}

/**
 * Register a host class, which must have static lifetime, and return its id.
 * @param rt (JSRuntime*)
 * @param def (const JSClassDef*)
 * @return (u32)
 */
u32 js_new_class(JSRuntime* rt, const JSClassDef* def) {
    rt->classes                 = xreallocarray(rt->classes, rt->nclasses + 1, sizeof *rt->classes);
    rt->classes[rt->nclasses++] = def;
    return rt->nclasses;
}

/**
 * Return the OF2_* flags that objects of a class need.
 * @param d (const JSClassDef*)
 * @return (u16)
 */
static u16 host_flags2(const JSClassDef* d) {
    return (u16)((d->immutable_proto ? OF2_IMMUTABLE_PROTO : 0) |
                 (d->get_proto ? OF2_PROTO_HOOK : 0));
}

/**
 * Tell whether a class has hooks that replace ordinary property access.
 * @param d (const JSClassDef*)
 * @return (bool)
 */
static bool is_exotic(const JSClassDef* d) { return d->get_own || d->set || d->del || d->keys; }

/**
 * Return the OF_* flags that objects of a class need.
 * @param d (const JSClassDef*)
 * @return (u8)
 */
static u8 host_flags(const JSClassDef* d) {
    return (u8)((is_exotic(d) ? OF_EXOTIC : 0) | (d->call ? OF_CALLABLE : 0) |
                (d->is_undetectable ? OF_HTMLDDA : 0));
}

/**
 * Create a host object of a class; an undefined proto means Object.prototype.
 * @param cx (JSContext*)
 * @param id (u32)
 * @param opaque (void*)
 * @param proto (JSValue)
 * @return (JSValue)
 */
JSValue js_object_class(JSContext* cx, u32 id, void* opaque, JSValue proto) {
    const JSClassDef* d = cx->rt->classes[id - 1];
    if (js_is_undefined(proto))
        proto = cx->in[I_ObjectPrototype];
    JSHostObj* h = (JSHostObj*)jo_alloc(cx, C_HOST, sizeof(JSHostObj),
                                        jshape_root_x(cx->rt, proto, is_exotic(d)), 0, 0);
    h->o.h.flags |= host_flags(d);
    h->o.h.flags2 |= host_flags2(d);
    h->class_id = id;
    h->opaque   = opaque;
    return vcell(h);
}

/**
 * Turn the global object into a host object; call it once, before any script runs.
 * @param cx (JSContext*)
 * @param id (u32)
 * @param opaque (void*)
 * @param proto (JSValue)
 * @return (void)
 */
void js_set_global_class(JSContext* cx, u32 id, void* opaque, JSValue proto) {
    JSHostObj* h        = (JSHostObj*)cx->global;
    const JSClassDef* d = cx->rt->classes[id - 1];
    h->o.h.cls          = C_HOST;
    h->o.h.flags |= host_flags(d);
    h->o.h.flags2 |= host_flags2(d);
    h->class_id = id;
    h->opaque   = opaque;
    jshape_make_dict(cx->rt, &h->o);
    if (v_obj(proto) || js_is_null(proto))
        jshape_set_proto(cx->rt, &h->o, proto);
    jshape_new_epoch(cx->rt);
}

/**
 * Tell whether a value is a host object of exactly this class.
 * @param v (JSValue)
 * @param id (u32)
 * @return (bool)
 */
bool js_instance_of_class(JSValue v, u32 id) {
    return v_class(v, C_HOST) && as_host(v)->class_id == id;
}

/**
 * Return the pointer behind a host object, or NULL unless it is of exactly this class.
 * @param v (JSValue)
 * @param id (u32)
 * @return (void*)
 */
void* js_opaque(JSValue v, u32 id) {
    return js_instance_of_class(v, id) ? as_host(v)->opaque : NULL;
}

/**
 * Return the pointer and class of a host object of any class, or NULL for other values.
 * @param v (JSValue)
 * @param id (u32*)
 * @return (void*)
 */
void* js_opaque_any(JSValue v, u32* id) {
    if (!v_class(v, C_HOST))
        return NULL;
    if (id)
        *id = as_host(v)->class_id;
    return as_host(v)->opaque;
}

/**
 * Replace the pointer behind a host object; other values are ignored.
 * @param v (JSValue)
 * @param opaque (void*)
 * @return (void)
 */
void js_set_opaque(JSValue v, void* opaque) {
    if (v_class(v, C_HOST))
        as_host(v)->opaque = opaque;
}

/**
 * Make an object refuse changes of its prototype from now on.
 * @param v (JSValue)
 * @return (void)
 */
void js_set_immutable_proto(JSValue v) {
    if (v_obj(v))
        as_obj(v)->h.flags2 |= OF2_IMMUTABLE_PROTO;
}

/**
 * Give a host object an identity; objects that share an id compare as the same.
 * @param v (JSValue)
 * @param id (u32)
 * @return (void)
 */
void js_set_identity(JSValue v, u32 id) {
    if (v_class(v, C_HOST)) {
        as_host(v)->identity = id;
        as_host(v)->o.h.flags2 |= OF2_IDENTITY;
    }
}

/**
 * Call the trace hook of a host object, unless its pointer is NULL.
 * @param t (JSTracer*)
 * @param o (JSObject*)
 * @return (void)
 */
static void host_trace(JSTracer* t, JSObject* o) {
    const JSClassDef* d = host_def(t->rt, o);
    if (d->trace && ((JSHostObj*)o)->opaque)
        d->trace(t, ((JSHostObj*)o)->opaque);
}

/**
 * Call the finalizer of a host object, unless its pointer is NULL.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @return (void)
 */
static void host_finalize(JSRuntime* rt, JSObject* o) {
    const JSClassDef* d = host_def(rt, o);
    void* opaque        = ((JSHostObj*)o)->opaque;
    if (d->finalize_self && opaque)
        d->finalize_self(rt, vcell(o), opaque);
    else if (d->finalize && opaque)
        d->finalize(rt, opaque);
}

/**
 * Tell whether the class treats a key as an index rather than as a name.
 * @param d (const JSClassDef*)
 * @param k (PropKey)
 * @return (bool)
 */
static inline bool indexed(const JSClassDef* d, PropKey k) {
    return key_is_index(k) && !d->index_is_name;
}

/**
 * Ask the get_own hook of a class for a property and turn its answer into a descriptor.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param d (const JSClassDef*)
 * @param k (PropKey)
 * @param out (PropDesc*)
 * @return (int)
 */
static int host_hook(JSContext* cx, JSObject* o, const JSClassDef* d, PropKey k, PropDesc* out) {
    if (!d->get_own || (!key_is_index(k) && key_is_private(k)))
        return 0;
    JSValue v = JS_UNDEFINED;
    int attrs = JS_WEC,
        r     = d->get_own(cx, vcell(o), ((JSHostObj*)o)->opaque, key_to_native(k), &v, &attrs);
    if (r > 0 && attrs & JS_ACCESSOR_PAIR)
        *out = (PropDesc){.value = as_obj(v)->nelems > 2 ? as_obj(v)->elems[2] : JS_UNDEFINED,
                          .get   = as_obj(v)->elems[0],
                          .set   = as_obj(v)->elems[1],
                          .flags = (u16)((attrs & (JS_ENUMERABLE | JS_CONFIGURABLE)) | PA_ACC |
                                         PD_HAS_GET | PD_HAS_SET | PD_HAS_E | PD_HAS_C)};
    else if (r > 0)
        *out = PD_DATA(v, (u32)attrs);
    return r;
}

/**
 * Implement [[GetOwnProperty]] of host objects, in the order the class asks for.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (PropDesc*)
 * @return (int)
 */
static int host_get_own(JSContext* cx, JSObject* o, PropKey k, PropDesc* d) {
    const JSClassDef* cd = host_def(cx->rt, o);
    int r;
    if (!cd->named_after_own || indexed(cd, k))
        return (r = host_hook(cx, o, cd, k, d)) ? r : jo_ordinary_get_own(cx, o, k, d);
    if ((r = jo_ordinary_get_own(cx, o, k, d)))
        return r;
    JSValue p = jo_proto(o);
    if (v_obj(p)) {
        r = jo_has(cx, as_obj(p), k);
        if (r)
            return r < 0 ? r : 0;
    }
    return host_hook(cx, o, cd, k, d);
}

/**
 * Implement [[Set]] of host objects: the set hook, then WebIDL's LegacyPlatformObjectSet.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param v (JSValue)
 * @param receiver (JSValue)
 * @return (int)
 */
static int host_set(JSContext* cx, JSObject* o, PropKey k, JSValue v, JSValue receiver) {
    const JSClassDef* cd = host_def(cx->rt, o);
    if (cd->set && receiver == vcell(o) && (key_is_index(k) || !key_is_private(k))) {
        int r = cd->set(cx, receiver, ((JSHostObj*)o)->opaque, key_to_native(k), v);
        if (r)
            return r == 2 ? 0 : r;
    }
    PropDesc own;
    if ((cd->define || (receiver != vcell(o) && cd->named_after_own)) && !indexed(cd, k) &&
        !jo_ordinary_get_own(cx, o, k, &own)) {
        JSValue p = jo_get_proto(cx, o);
        if (p == JS_EXCEPTION)
            return -1;
        if (v_obj(p))
            return jo_set(cx, as_obj(p), k, v, receiver);
    }
    return jo_ordinary_set(cx, o, k, v, receiver);
}

/**
 * Ask the class's define hook, passing the value of data descriptors; 0 refused, -1 exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param cd (const JSClassDef*)
 * @param k (PropKey)
 * @param d (const PropDesc*)
 * @return (int)
 */
static int call_define_hook(JSContext* cx, JSObject* o, const JSClassDef* cd, PropKey k,
                            const PropDesc* d) {
    JSValue v    = d->flags & PD_HAS_VALUE ? d->value : JS_UNDEFINED;
    bool is_data = !PD_IS_ACC(d) && d->flags & (PD_HAS_VALUE | PD_HAS_W);
    int r =
        cd->define(cx, vcell(o), ((JSHostObj*)o)->opaque, key_to_native(k), is_data ? &v : NULL);
    return r == 2 ? 0 : r ? r : jo_ordinary_define(cx, o, k, d);
}

/**
 * Implement [[DefineOwnProperty]] of host objects through the define or set hook.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param d (const PropDesc*)
 * @return (int)
 */
static int host_define(JSContext* cx, JSObject* o, PropKey k, const PropDesc* d) {
    const JSClassDef* cd = host_def(cx->rt, o);
    PropDesc cur;
    bool index = indexed(cd, k);
    if (!index && cd->named_after_own && !(cd->always_extensible && cd->define) &&
        jo_ordinary_get_own(cx, o, k, &cur))
        return jo_ordinary_define(cx, o, k, d);
    if (cd->define && (index || !key_is_private(k)))
        return call_define_hook(cx, o, cd, k, d);
    int r = index ? host_hook(cx, o, cd, k, &cur) : host_get_own(cx, o, k, &cur);
    if (r < 0)
        return -1;
    bool there = r, fixed = r && !(cur.flags & PA_W);
    if ((r || index) && cd->set && d->flags & PD_HAS_VALUE && !PD_IS_ACC(d)) {
        r = cd->set(cx, vcell(o), ((JSHostObj*)o)->opaque, key_to_native(k), d->value);
        if (r)
            return r == 2 ? 0 : r;
    }
    if (there && (index || fixed))
        return 0;
    return jo_ordinary_define(cx, o, k, d);
}

/**
 * Implement [[Delete]] of host objects.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (int)
 */
static int host_del(JSContext* cx, JSObject* o, PropKey k) {
    const JSClassDef* cd = host_def(cx->rt, o);
    PropDesc own;
    if (cd->del && !(cd->named_after_own && !(cd->always_extensible && cd->define) &&
                     !indexed(cd, k) && jo_ordinary_get_own(cx, o, k, &own))) {
        int r = cd->del(cx, vcell(o), ((JSHostObj*)o)->opaque, key_to_native(k));
        if (r)
            return r == 2 ? 0 : r;
    }
    return jo_ordinary_delete(cx, o, k);
}

/**
 * Implement [[OwnPropertyKeys]] of host objects: keys of the hook, then other own keys.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param out (JList*)
 * @return (bool)
 */
static bool host_keys(JSContext* cx, JSObject* o, JList* out) {
    const JSClassDef* cd = host_def(cx->rt, o);
    JList own            = {0};
    if (cd->all_keys) {
        JSValue a = vcell(jo_new_array(cx, 0));
        int r     = cd->all_keys(cx, vcell(o), ((JSHostObj*)o)->opaque, a);
        if (r < 0)
            return false;
        for (u32 i = 0; r && i < as_obj(a)->nelems; i++) {
            PropKey k;
            if (!jv_to_key(cx, as_obj(a)->elems[i], &k))
                return false;
            jlist_push(cx, out, k);
        }
        if (r)
            return true;
    }
    if (cd->keys) {
        JSValue a = vcell(jo_new_array(cx, 0));
        if (!cd->keys(cx, vcell(o), ((JSHostObj*)o)->opaque, a))
            return false;
        for (u32 i = 0; i < as_obj(a)->nelems; i++) {
            PropKey k;
            if (!jv_to_key(cx, as_obj(a)->elems[i], &k))
                return false;
            jlist_push(cx, out, k);
        }
    }
    u32 extra = out->n;
    if (!jo_ordinary_own_keys(cx, o, &own))
        return false;
    HashTab* seen = extra && own.n ? hash_new(cx->rt) : NULL;
    if (seen)
        for (u32 i = 0; i < extra; i++)
            seen = hash_set(cx->rt, seen, out->a->v[i], JS_TRUE);
    for (u32 i = 0; i < own.n; i++)
        if (!seen || !hash_find(cx->rt, seen, own.a->v[i]))
            jlist_push(cx, out, own.a->v[i]);
    return true;
}

/**
 * Implement [[Call]] of host objects that have a call hook.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param this_val (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
static JSValue host_call(JSContext* cx, JSObject* o, JSValue this_val, int argc,
                         const JSValue* argv) {
    JSCall c = {cx, this_val, JS_UNDEFINED, vcell(o), argc, argv, 0, ((JSHostObj*)o)->opaque};
    return host_def(cx->rt, o)->call(&c);
}

/**
 * Return the prototype that the class's get_proto hook shows, or the stored one.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (JSValue)
 */
JSValue jhost_proto(JSContext* cx, JSObject* o) {
    JSValue p = host_def(cx->rt, o)->get_proto(cx, vcell(o), ((JSHostObj*)o)->opaque);
    return p == JS_EMPTY ? o->shape->proto : p;
}

/**
 * Implement [[PreventExtensions]] of host objects, which their class may refuse.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (int)
 */
static int host_prevent_ext(JSContext* cx, JSObject* o) {
    if (host_def(cx->rt, o)->always_extensible)
        return 0;
    o->h.flags |= OF_NOEXT;
    return 1;
}

static const ExoticOps host_ops = {.prevent_ext = host_prevent_ext,
                                   .get_own     = host_get_own,
                                   .set         = host_set,
                                   .define      = host_define,
                                   .del         = host_del,
                                   .own_keys    = host_keys,
                                   .call        = host_call};

/**
 * Register the host object hooks before any thread can create a runtime.
 * @return (void)
 */
__attribute__((constructor)) static void host_init(void) {
    js_classes[C_HOST].trace    = host_trace;
    js_classes[C_HOST].finalize = host_finalize;
    js_classes[C_HOST].ops      = &host_ops;
}
