#ifndef JS_H
#define JS_H
#include "base.h"
typedef u64 JSValue;
typedef struct JSRuntime JSRuntime;
typedef struct JSContext JSContext;
typedef struct JSTracer JSTracer;

#define JS_UNDEFINED ((JSValue)0x0A)
#define JS_NULL ((JSValue)0x02)
#define JS_FALSE ((JSValue)0x06)
#define JS_TRUE ((JSValue)0x07)
#define JS_EMPTY ((JSValue)0x00)
#define JS_EXCEPTION ((JSValue)0x12)
#define JS_TAG_INT 0xFFFE000000000000ull
#define JS_DOUBLE_OFFSET 0x0002000000000000ull
#define JS_NOT_CELL (JS_TAG_INT | 0x2)

/**
 * Tell whether a value is exactly undefined.
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool js_is_undefined(JSValue v) { return v == JS_UNDEFINED; }

/**
 * Tell whether a value is exactly null.
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool js_is_null(JSValue v) { return v == JS_NULL; }

/**
 * Tell whether a value is undefined or null.
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool js_is_nullish(JSValue v) { return (v & ~0x8ull) == JS_NULL; }

/**
 * Tell whether a value is a primitive boolean.
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool js_is_bool(JSValue v) { return (v & ~1ull) == JS_FALSE; }

/**
 * Tell whether a result means that a call threw; the exception is pending in the context.
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool js_is_exception(JSValue v) { return v == JS_EXCEPTION; }

/**
 * Tell whether a number is stored as a 32-bit integer (js_as_int).
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool js_is_int(JSValue v) { return (v & JS_TAG_INT) == JS_TAG_INT; }

/**
 * Tell whether a value is a primitive number, integer or double.
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool js_is_number(JSValue v) { return (v & JS_TAG_INT) != 0; }

/**
 * Tell whether a number is stored as a double (js_as_double).
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool js_is_double(JSValue v) { return js_is_number(v) && !js_is_int(v); }

/**
 * Tell whether a value points into the heap: string, symbol, BigInt or object.
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool js_is_cell(JSValue v) { return !(v & JS_NOT_CELL) && v; }

bool js_is_string(JSValue v);
bool js_is_symbol(JSValue v);
bool js_is_bigint(JSValue v);
bool js_is_object(JSValue v);
bool js_is_function(JSValue v);
bool js_is_constructor(JSValue v);
bool js_is_array(JSContext* cx, JSValue v);
bool js_is_error(JSValue v);
bool js_is_promise(JSValue v);
bool js_is_date(JSValue v);
bool js_is_regexp(JSValue v);
bool js_is_map(JSValue v);
bool js_is_set(JSValue v);

/**
 * Make a number value from a 32-bit integer.
 * @param i (i32)
 * @return (JSValue)
 */
static inline JSValue js_int(i32 i) { return JS_TAG_INT | (u32)i; }

/**
 * Make a primitive boolean value.
 * @param b (bool)
 * @return (JSValue)
 */
static inline JSValue js_bool(bool b) { return b ? JS_TRUE : JS_FALSE; }

/**
 * Unbox a number stored as an integer; meaningless unless js_is_int.
 * @param v (JSValue)
 * @return (i32)
 */
static inline i32 js_as_int(JSValue v) { return (i32)(u32)v; }

/**
 * Unbox a number stored as a double; meaningless unless js_is_double.
 * @param v (JSValue)
 * @return (f64)
 */
static inline f64 js_as_double(JSValue v) {
    v -= JS_DOUBLE_OFFSET;
    f64 d;
    memcpy(&d, &v, 8);
    return d;
}

/**
 * Unbox any number value; meaningless unless js_is_number.
 * @param v (JSValue)
 * @return (f64)
 */
static inline f64 js_as_number(JSValue v) { return js_is_int(v) ? js_as_int(v) : js_as_double(v); }

JSValue js_number(f64 d);

JSRuntime* js_runtime_new(void);
void js_runtime_free(JSRuntime* rt);
void js_set_free_hook(JSRuntime* rt, void (*fn)(JSRuntime* rt));
JSContext* js_context_new(JSRuntime* rt);
void js_context_free(JSContext* cx);
JSRuntime* js_runtime(JSContext* cx);
JSValue js_global(JSContext* cx);
void js_set_global_class(JSContext* cx, u32 class_id, void* opaque, JSValue proto);
void* js_context_opaque(JSContext* cx);
void js_set_context_opaque(JSContext* cx, void* p);
void js_set_memory_limit(JSRuntime* rt, size_t bytes);
void js_set_stack_limit(JSRuntime* rt, size_t bytes);
void js_set_interrupt(JSRuntime* rt, bool (*fn)(void*), void* ud);
bool js_go_on(JSContext* cx);
void js_poll_soon(JSRuntime* rt);
bool js_running(JSRuntime* rt, Str* file, int* line, int* col);
void js_gc(JSRuntime* rt);
size_t js_heap_used(JSRuntime* rt);
size_t js_heap_fresh(JSRuntime* rt);

enum { JS_EVAL_SCRIPT = 0, JS_EVAL_MODULE = 1, JS_EVAL_STRICT = 2 };

JSValue js_eval(JSContext* cx, Str src, Str filename, int line, int flags);
JSValue js_compile_function(JSContext* cx, Str name, const Str* params, int nparams, Str body,
                            Str filename, int line);
JSValue js_compile_function_in(JSContext* cx, Str name, const Str* params, int nparams, Str body,
                               Str filename, int line, const JSValue* scopes, int nscopes);
JSValue js_module_compile(JSContext* cx, Str src, Str url);
int js_module_nrequests(JSValue mod);
Str js_module_request(JSContext* cx, JSValue mod, int i);
Str js_module_request_type(JSContext* cx, JSValue mod, int i);
void js_module_set_request(JSContext* cx, JSValue mod, int i, JSValue target);
JSValue js_module_evaluate(JSContext* cx, JSValue mod);
JSValue js_module_namespace(JSContext* cx, JSValue mod);
JSValue js_module_json(JSContext* cx, Str json, Str url);
JSValue js_module_value(JSContext* cx, JSValue dflt);

typedef struct JSEvalAsk {
    JSValue code;
    JSValue params, body;
    const JSValue* argv;
    int argc;
    bool function;
} JSEvalAsk;

typedef struct JSHostHooks {
    void (*import_dynamic)(JSContext* cx, Str referrer, Str specifier, Str type,
                           JSValue promise_cap);
    void (*import_meta)(JSContext* cx, JSValue mod, Str url, JSValue meta);
    void (*promise_rejection)(JSContext* cx, JSValue promise, JSValue reason, bool handled);
    void (*job_enqueued)(JSContext* cx);
    bool (*allow_eval)(JSContext* cx, const JSEvalAsk* ask);
    JSValue (*eval_text)(JSContext* cx, JSValue v);
    void (*job_begins)(JSContext* cx);
} JSHostHooks;

void js_set_host_hooks(JSRuntime* rt, const JSHostHooks* h);
JSContext* js_interrupted(JSRuntime* rt);
void js_halt(JSContext* cx);
bool js_halted(const JSContext* cx);
bool js_run_jobs(JSRuntime* rt);
void js_set_job_error_handler(JSRuntime* rt, void (*fn)(JSContext* cx, JSValue err, void* ud),
                              void* ud);
void js_enqueue_job(JSContext* cx, JSValue fn, int argc, const JSValue* argv);

JSValue js_throw(JSContext* cx, JSValue v);

typedef enum {
    JS_ERROR,
    JS_TYPE_ERROR,
    JS_RANGE_ERROR,
    JS_SYNTAX_ERROR,
    JS_REFERENCE_ERROR,
    JS_URI_ERROR,
    JS_EVAL_ERROR
} JSErrorType;

JSValue js_throw_error(JSContext* cx, JSErrorType t, const char* fmt, ...) PRINTF_LIKE(3, 4);
bool js_has_exception(JSContext* cx);
JSValue js_take_exception(JSContext* cx);
bool js_stopped(JSContext* cx);
bool js_stopped_at(JSContext* cx, Str* file, int* line);
bool js_error_location(JSContext* cx, JSValue err, Str* file, int* line, int* col);
Str js_capture_stack(JSContext* cx, Arena* a, int skip);

JSValue js_string(JSContext* cx, Str s);
JSValue js_string16(JSContext* cx, const u16* p, size_t n);
JSValue js_symbol(JSContext* cx, Str description);
JSValue js_well_known(JSContext* cx, Str name);
JSValue js_async_iterator_proto(JSContext* cx);
JSValue js_bigint_i64(JSContext* cx, i64 v);
JSValue js_bigint_u64(JSContext* cx, u64 v);
Str js_to_str(JSContext* cx, JSValue v, Arena* a);
Str js_str_atomic(JSContext* cx, JSValue string);
bool js_to_bool(JSContext* cx, JSValue v);
bool js_to_number(JSContext* cx, JSValue v, f64* out);
bool js_to_i32(JSContext* cx, JSValue v, i32* out);
bool js_to_u32(JSContext* cx, JSValue v, u32* out);
bool js_to_i64(JSContext* cx, JSValue v, i64* out);
JSValue js_to_string(JSContext* cx, JSValue v);
JSValue js_to_object(JSContext* cx, JSValue v);
JSValue js_to_primitive(JSContext* cx, JSValue v);
bool js_strict_equals(JSValue a, JSValue b);
bool js_same_value(JSValue a, JSValue b);

JSValue js_object(JSContext* cx);
JSValue js_object_proto(JSContext* cx, JSValue proto);
JSValue js_get(JSContext* cx, JSValue obj, Str name);
JSValue js_get_v(JSContext* cx, JSValue obj, JSValue key);
JSValue js_get_index(JSContext* cx, JSValue obj, u32 i);
bool js_set(JSContext* cx, JSValue obj, Str name, JSValue v);
bool js_set_v(JSContext* cx, JSValue obj, JSValue key, JSValue v);
bool js_set_index(JSContext* cx, JSValue obj, u32 i, JSValue v);
int js_has(JSContext* cx, JSValue obj, Str name);
int js_has_own(JSContext* cx, JSValue obj, Str name);
bool js_delete(JSContext* cx, JSValue obj, Str name);

enum {
    JS_WRITABLE      = 1,
    JS_ENUMERABLE    = 2,
    JS_CONFIGURABLE  = 4,
    JS_WEC           = 7,
    JS_WC            = 5,
    JS_ACCESSOR_PAIR = 8
};

bool js_define(JSContext* cx, JSValue obj, Str name, JSValue v, int attrs);
bool js_define_v(JSContext* cx, JSValue obj, JSValue key, JSValue v, int attrs);
bool js_define_accessor(JSContext* cx, JSValue obj, Str name, JSValue getter, JSValue setter,
                        int attrs);
JSValue js_get_proto(JSContext* cx, JSValue obj);
bool js_set_proto(JSContext* cx, JSValue obj, JSValue proto);
JSValue js_own_keys(JSContext* cx, JSValue obj);
bool js_each_own(JSContext* cx, JSValue obj, bool (*cb)(JSContext* cx, JSValue key, void* ud),
                 void* ud);
JSValue js_array(JSContext* cx, const JSValue* items, u32 n);
bool js_array_push(JSContext* cx, JSValue arr, JSValue v);
i64 js_length(JSContext* cx, JSValue obj);
bool js_iterate(JSContext* cx, JSValue iterable, bool (*fn)(JSContext*, JSValue item, void* ud),
                void* ud);
bool js_iterate_method(JSContext* cx, JSValue iterable, JSValue method,
                       bool (*fn)(JSContext*, JSValue item, void* ud), void* ud);
bool js_put(JSContext* cx, JSValue obj, Str name, JSValue v);
JSValue js_call(JSContext* cx, JSValue fn, JSValue this_val, int argc, const JSValue* argv);
JSValue js_construct(JSContext* cx, JSValue fn, int argc, const JSValue* argv);
bool js_instance_of_class(JSValue v, u32 class_id);
bool js_instance_of(JSContext* cx, JSValue v, JSValue ctor);
JSContext* js_function_realm(JSContext* cx, JSValue fn);
JSContext* js_caller_realm(JSContext* cx);
JSValue js_json_parse(JSContext* cx, Str text);
JSValue js_json_stringify(JSContext* cx, JSValue v);
JSValue js_date(JSContext* cx, f64 ms);
f64 js_date_value(JSValue v);

typedef struct CalendarWords {
    Str month[12], month_short[12], day[7], full[7], am, pm;
    int first;
    u32 zero;
    char heading[40];
    char order[4];
    char between[2];
    bool rtl, h12;
} CalendarWords;

void js_calendar_words(Str locale, CalendarWords* out);
int js_plural(Str locale, u64 n);
i64 js_calendar_days(i64 y, int m, int d);
void js_calendar_number(const CalendarWords* w, int n, int width, Buf* out);
void js_calendar_heading(const CalendarWords* w, int y, int m, Buf* out);
void js_calendar_date(i64 days, int* y, int* m, int* d);

typedef struct JSCall {
    JSContext* cx;
    JSValue this_val, new_target, callee;
    int argc;
    const JSValue* argv;
    int magic;
    void* data;
} JSCall;

typedef JSValue (*JSNative)(JSCall* c);

/**
 * Return argument i, or undefined when fewer arguments were passed.
 * @param c (const JSCall*)
 * @param i (int)
 * @return (JSValue)
 */
static inline JSValue js_argn(const JSCall* c, int i) {
    return i < c->argc ? c->argv[i] : JS_UNDEFINED;
}

JSValue js_function(JSContext* cx, Str name, JSNative fn, int length, int magic, void* data);
JSValue js_closure(JSContext* cx, Str name, JSNative fn, int length, int magic, const JSValue* caps,
                   int ncaps);
JSValue js_closure_get(JSValue callee, int i);
JSValue js_constructor(JSContext* cx, Str name, JSNative fn, int length, int magic, JSValue proto,
                       JSValue parent_ctor);

typedef struct JSPropDef {
    const char* name;
    u8 kind;
    u8 attrs;
    i16 magic;
    i16 length;
    JSNative fn, setter;
    f64 num;
    const char* str;
} JSPropDef;

enum { JS_DEF_METHOD, JS_DEF_ACCESSOR, JS_DEF_NUM, JS_DEF_STR };

#define JS_METHOD(n, f, len, mg)                                                                   \
    {.name = n, .kind = JS_DEF_METHOD, .attrs = JS_WC, .fn = f, .length = len, .magic = mg}
#define JS_IDL_METHOD(n, f, len, mg)                                                               \
    {.name = n, .kind = JS_DEF_METHOD, .attrs = JS_WEC, .fn = f, .length = len, .magic = mg}
#define JS_ACCESSOR(n, g, s, mg)                                                                   \
    {.name   = n,                                                                                  \
     .kind   = JS_DEF_ACCESSOR,                                                                    \
     .attrs  = JS_ENUMERABLE | JS_CONFIGURABLE,                                                    \
     .fn     = g,                                                                                  \
     .setter = s,                                                                                  \
     .magic  = mg}
#define JS_CONST(n, v) {.name = n, .kind = JS_DEF_NUM, .attrs = JS_ENUMERABLE, .num = v}
bool js_define_props(JSContext* cx, JSValue obj, const JSPropDef* defs, size_t n);

typedef struct JSClassDef {
    const char* name;
    void (*finalize)(JSRuntime* rt, void* opaque);
    void (*trace)(JSTracer* t, void* opaque);
    int (*get_own)(JSContext* cx, JSValue obj, void* opaque, JSValue key, JSValue* out, int* attrs);
    int (*set)(JSContext* cx, JSValue obj, void* opaque, JSValue key, JSValue v);
    int (*del)(JSContext* cx, JSValue obj, void* opaque, JSValue key);
    bool (*keys)(JSContext* cx, JSValue obj, void* opaque, JSValue out_array);
    JSNative call;
    bool named_after_own, is_undetectable;
    bool immutable_proto;
    bool is_error;
    bool index_is_name;
    bool always_extensible;
    int (*define)(JSContext* cx, JSValue obj, void* opaque, JSValue key, const JSValue* value);
    int (*all_keys)(JSContext* cx, JSValue obj, void* opaque, JSValue out_array);
    JSValue (*get_proto)(JSContext* cx, JSValue obj, void* opaque);
    void (*finalize_self)(JSRuntime* rt, JSValue self, void* opaque);
} JSClassDef;

u32 js_new_class(JSRuntime* rt, const JSClassDef* def);
JSValue js_object_class(JSContext* cx, u32 class_id, void* opaque, JSValue proto);
void* js_opaque(JSValue v, u32 class_id);
void* js_opaque_any(JSValue v, u32* class_id);
void js_set_opaque(JSValue v, void* opaque);
void js_set_immutable_proto(JSValue obj);
void js_set_identity(JSValue host_obj, u32 id);
void js_note_native(JSRuntime* rt, void* p);
void js_forget_native(JSRuntime* rt, void* p);
void js_trace(JSTracer* t, JSValue v);
void js_external(JSRuntime* rt, size_t bytes);
u64 js_gc_epoch(JSRuntime* rt);

JSValue* js_root(JSRuntime* rt, JSValue v);
void js_unroot(JSRuntime* rt, JSValue* slot);
bool js_is_live(JSRuntime* rt, JSValue v);
typedef struct JSWeak JSWeak;
JSWeak* js_weak_new(JSRuntime* rt, JSValue v);
JSValue js_weak_get(JSWeak* w);
void js_weak_free(JSRuntime* rt, JSWeak* w);

JSValue js_map_new(JSContext* cx, bool set);
void js_map_put(JSContext* cx, JSValue map, JSValue k, JSValue v);

JSValue js_promise_new(JSContext* cx);
void js_resolve(JSContext* cx, JSValue promise, JSValue v);
void js_reject(JSContext* cx, JSValue promise, JSValue err);
int js_promise_state(JSValue promise, JSValue* result);
bool js_promise_handled(JSValue promise);
JSValue js_promise_then(JSContext* cx, JSValue p, JSValue on_ok, JSValue on_err);
JSValue js_promise_resolve(JSContext* cx, JSValue v);

void js_wasm_compile(JSContext* cx, JSValue promise, Str bytes, bool instantiate, JSValue imports,
                     const char* who);

typedef struct JSWasmJob JSWasmJob;
void js_set_wasm_host(JSRuntime* rt, bool (*start)(JSContext* cx, JSWasmJob* job));
void js_wasm_job_run(JSWasmJob* job);
void js_wasm_job_end(JSContext* cx, JSWasmJob* job);
void js_wasm_job_free(JSWasmJob* job);

typedef struct JSWasmFeed JSWasmFeed;
JSWasmFeed* js_wasm_feed(JSContext* cx, JSValue promise, bool instantiate, JSValue imports,
                         const char* who);
void js_wasm_feed_put(JSWasmFeed* f, Str bytes);
void js_wasm_feed_end(JSWasmFeed* f, bool whole);

JSValue js_arraybuffer(JSContext* cx, const void* data, size_t n);

typedef enum {
    JS_I8,
    JS_U8,
    JS_U8C,
    JS_I16,
    JS_U16,
    JS_I32,
    JS_U32,
    JS_F16,
    JS_F32,
    JS_F64,
    JS_BI64,
    JS_BU64,
    JS_DATAVIEW
} JSArrayType;

JSValue js_typed_array(JSContext* cx, JSArrayType t, JSValue buffer, size_t byte_off, size_t len);
bool js_buffer_bytes(JSValue v, u8** p, size_t* n, JSArrayType* type, bool* is_view);
bool js_buffer_shared(JSValue v);
bool js_detach_arraybuffer(JSContext* cx, JSValue buf);
void js_set_can_block(JSRuntime* rt, bool on);
void js_set_wake(JSRuntime* rt, void (*fn)(void* ud), void* ud);
f64 js_async_wait_ms(JSRuntime* rt);

typedef struct JSCloneHooks {
    JSValue (*clone_host)(JSContext* dst, JSValue host_obj, void* ud);
    void* ud;
    bool (*write_host)(JSContext* cx, JSValue host_obj, Buf* out, void* ud);
    JSValue (*read_host)(JSContext* cx, Str bytes, void* ud);
    void (*throw_error)(JSContext* cx, const char* msg, void* ud);
} JSCloneHooks;

JSValue js_structured_clone(JSContext* from, JSContext* to, JSValue v, const JSValue* transfer,
                            int ntransfer, const JSCloneHooks* h);
typedef struct JSCloned JSCloned;
JSCloned* js_clone_write(JSContext* cx, JSValue v, const JSValue* transfer, int ntransfer,
                         const JSCloneHooks* h);
JSValue js_clone_read(JSContext* cx, JSCloned* c, const JSCloneHooks* h);
void js_clone_free(JSCloned* c);
bool js_clone_bytes(const JSCloned* c, Str* out);
bool js_clone_pack(const JSCloned* c, Buf* out);
JSCloned* js_clone_unpack(Str bytes, bool (*may)(void* ud, Str host), void* ud);
bool js_clone_shares(const JSCloned* c);
bool js_clone_bound(const JSCloned* c);
JSValue js_clone_read_bytes(JSContext* cx, Str bytes, const JSCloneHooks* h);
Str js_region_name(Str lang, Str code);
void js_zones_elsewhere(bool (*file)(const char* zone, Buf* out));
void js_tools_eval(JSRuntime* rt, bool begins);
bool js_act(JSRuntime* rt, Str locale, Str zone);
void js_act_use(const JSRuntime* rt);
size_t js_sentences(Str t, u32* end);
#endif
