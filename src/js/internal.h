#ifndef JS_INTERNAL_H
#define JS_INTERNAL_H
#include "js.h"
#include "unicode.h"
#include "num.h"
#include "regexp.h"
#include <math.h>
#include <stdio.h>

/**
 * js_number for hot paths
 * @param d (f64)
 * @return (JSValue)
 */
static inline JSValue jnum(f64 d) {
#if defined(__aarch64__) || defined(__SSE2__)
    i32 i;
#ifdef __aarch64__
    __asm__("fcvtzs %w0, %d1" : "=r"(i) : "w"(d));
#else
    __asm__("cvttsd2si %1, %0" : "=r"(i) : "x"(d));
#endif
    if (LIKELY((f64)i != d || (!i && signbit(d)))) {
        if (UNLIKELY(d != d))
            return 0x7FF8000000000000ull + JS_DOUBLE_OFFSET;
        u64 b;
        memcpy(&b, &d, 8);
        return b + JS_DOUBLE_OFFSET;
    }
    return js_int(i);
#else
    return js_number(d);
#endif
}

typedef enum {
    T_FREE,
    T_STRING,
    T_SYMBOL,
    T_BIGINT,
    T_OBJECT,
    T_SHAPE,
    T_PROPTABLE,
    T_VALARRAY,
    T_ACCESSOR,
    T_CODE,
    T_ENV,
    T_SCRIPT,
    T_SCOPEINFO,
    T_REALM,
    T_MODULE,
    T_BOX,
    T_SPARSE,
    T_FRAME,
    T_REGS,
    T_REACTION,
    T_HASH,
    T_COUNT
} CellType;

#define MARK_LARGE 0x40
#define MARK_WEAKKEY 0x80

typedef struct Cell {
    u8 type, mark, cls, flags;

    union {
        u32 aux;

        struct {
            u8 inline_cap, pad;
            u16 flags2;
        };
    };
} Cell;

_Static_assert(sizeof(Cell) == 8, "cell header");

/**
 * Box a heap cell pointer as a value; no tag bits are needed.
 * @param c (const void*)
 * @return (JSValue)
 */
static inline JSValue vcell(const void* c) { return (JSValue)(uintptr_t)c; }

/**
 * Return the cell behind a value; the value must be a cell (js_is_cell).
 * @param v (JSValue)
 * @return (Cell*)
 */
static inline Cell* vptr(JSValue v) { return (Cell*)(uintptr_t)v; }

/**
 * Tell whether a value is a heap cell of the given type; false for primitives without a cell.
 * @param v (JSValue)
 * @param t (CellType)
 * @return (bool)
 */
static inline bool v_is(JSValue v, CellType t) { return js_is_cell(v) && vptr(v)->type == t; }

/**
 * Tell whether a value is a string cell, flat or rope.
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool v_str(JSValue v) { return v_is(v, T_STRING); }

/**
 * Tell whether a value is an object, functions included.
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool v_obj(JSValue v) { return v_is(v, T_OBJECT); }

typedef struct ValArray {
    Cell h;
    JSValue v[];
} ValArray;

typedef struct JList {
    ValArray* a;
    u32 n;
} JList;

enum { SF_WIDE = 1, SF_ROPE = 2, SF_SLICE = 4, SF_ATOM = 8, SF_NOTINDEX = 16 };
typedef struct JSString JSString;

struct JSString {
    Cell h;
    u32 off;
    u32 hash;

    union {
        struct {
            JSString *left, *right;
        };

        JSString* base;
        u8 l[1];
        u16 w[1];
    };
};

#define JSTR_HDR offsetof(JSString, l)
#define JSTR_MAX ((1u << 29) - 24)

/**
 * Unbox a value known to be a string (v_str).
 * @param v (JSValue)
 * @return (JSString*)
 */
static inline JSString* as_str(JSValue v) { return (JSString*)vptr(v); }

/**
 * Return the length in UTF-16 code units, for ropes and slices as well.
 * @param s (const JSString*)
 * @return (u32)
 */
static inline u32 jstr_len(const JSString* s) { return s->h.aux; }

/**
 * Tell whether the string stores 16-bit units; otherwise it is Latin-1.
 * @param s (const JSString*)
 * @return (bool)
 */
static inline bool jstr_wide(const JSString* s) { return s->h.flags & SF_WIDE; }

typedef struct JSSymbol {
    Cell h;
    u32 unused, kind;
    JSValue desc;
} JSSymbol;

enum { SYM_NORMAL, SYM_REGISTERED, SYM_WELLKNOWN, SYM_PRIVATE };

typedef struct JSBigInt {
    Cell h;
    bool neg;
    u32 n;
    u32 d[];
} JSBigInt;

#define as_big(v) ((JSBigInt*)vptr(v))
#define as_sym(v) ((JSSymbol*)vptr(v))

typedef JSValue PropKey;
#define KEY_INDEX(i) (JS_TAG_INT | (u32)(i))

/**
 * Tell whether a key is an array index (0 to 2^32-2), stored as a tagged integer.
 * @param k (PropKey)
 * @return (bool)
 */
static inline bool key_is_index(PropKey k) { return (k & JS_TAG_INT) == JS_TAG_INT; }

/**
 * Tell whether a key is a symbol, private names included.
 * @param k (PropKey)
 * @return (bool)
 */
static inline bool key_is_symbol(PropKey k) {
    return !key_is_index(k) && vptr(k)->type == T_SYMBOL;
}

/**
 * Tell whether a key is a class's private name (#x), which reflection must not show.
 * @param k (PropKey)
 * @return (bool)
 */
static inline bool key_is_private(PropKey k) {
    return key_is_symbol(k) && as_sym(k)->kind == SYM_PRIVATE;
}

/**
 * Tell whether a key is an interned string that is no array index.
 * @param k (PropKey)
 * @return (bool)
 */
static inline bool key_is_string(PropKey k) {
    return !key_is_index(k) && vptr(k)->type == T_STRING;
}

#include "atoms.h"

enum { PA_W = 1, PA_E = 2, PA_C = 4, PA_ACC = 8, PA_WEC = 7, PA_WC = 5, PA_ATTRS = 15 };

#define PROP_KEY(p) ((p) & 0x00FFFFFFFFFFFFFFull)
#define PROP_ATTRS(p) ((u8)((p) >> 56))
#define PROP_MAKE(k, a) ((k) | (u64)(a) << 56)

typedef struct PropTable {
    Cell h;
    u32 count, cap, hashcap, holes;
    u64* props;
    u32* hash;
    ValArray* names;
    u32 names_n;
} PropTable;

typedef struct Shape {
    Cell h;
    u32 n;
    u32 dict_seen_miss;
    JSValue proto;
    struct Shape* parent;
    PropTable* table;
    u64 last;
} Shape;

enum { SHAPE_DICT = 1, SHAPE_EXO = 2, SHAPE_TYPED = 4 };

typedef struct Accessor {
    Cell h;
    JSValue get, set;
} Accessor;

#define as_acc(v) ((Accessor*)vptr(v))

typedef enum {
    C_OBJECT,
    C_ARRAY,
    C_FUNCTION,
    C_NATIVE,
    C_BOUND,
    C_ERROR,
    C_BOOLEAN,
    C_NUMBER,
    C_STRING,
    C_SYMBOL,
    C_BIGINT,
    C_ARGUMENTS,
    C_MAPPED_ARGS,
    C_DATE,
    C_REGEXP,
    C_MAP,
    C_SET,
    C_WEAKMAP,
    C_WEAKSET,
    C_WEAKREF,
    C_FINREG,
    C_ARRAY_ITER,
    C_MAP_ITER,
    C_SET_ITER,
    C_STRING_ITER,
    C_REGEXP_ITER,
    C_ASYNC_FROM_SYNC,
    C_WRAP_ITER,
    C_ITER_HELPER,
    C_GENERATOR,
    C_ASYNC_GENERATOR,
    C_PROMISE,
    C_PROXY,
    C_NAMESPACE,
    C_ARRAYBUFFER,
    C_SHARED_ARRAYBUFFER,
    C_TYPEDARRAY,
    C_DATAVIEW,
    C_HOST,
    C_FORIN,
    C_DISPOSABLE_STACK,
    C_ASYNC_DISPOSABLE_STACK,
    C_CALLSITE,
    C_INTL,
    C_TEMPORAL,
    C_COUNT = 64
} ObjClass;

enum {
    OF_NOEXT    = 1,
    OF_EXOTIC   = 2,
    OF_SPARSE   = 4,
    OF_ISPROTO  = 8,
    OF_INLINE   = 16,
    OF_CALLABLE = 32,
    OF_CTOR     = 64,
    OF_HTMLDDA  = 128
};

enum {
    OF2_ELEMS_SEALED    = 1,
    OF2_ELEMS_FROZEN    = 2,
    OF2_LENGTH_RO       = 4,
    OF2_CLASS_CTOR      = 8,
    OF2_IMMUTABLE_PROTO = 16,
    OF2_DERIVED         = 32,
    OF2_RAWJSON         = 64,
    OF2_IDENTITY        = 128,
    OF2_PROTO_HOOK      = 256
};

typedef struct JSObject {
    Cell h;
    Shape* shape;
    JSValue* slots;
    JSValue* elems;
    u32 nelems;
    u32 len;
} JSObject;

_Static_assert(offsetof(JSObject, shape) == 8 && offsetof(JSString, hash) == 12 &&
                   offsetof(JSSymbol, kind) == 12 && offsetof(JSBigInt, n) == 12,
               "see JSObject.shape");

/**
 * Unbox a value known to be an object (v_obj).
 * @param v (JSValue)
 * @return (JSObject*)
 */
static inline JSObject* as_obj(JSValue v) { return (JSObject*)vptr(v); }

/**
 * Return the internal class that decides the struct behind the object and its hooks.
 * @param o (const JSObject*)
 * @return (ObjClass)
 */
static inline ObjClass obj_class(const JSObject* o) { return (ObjClass)o->h.cls; }

/**
 * Tell whether a value is an object of exactly the given internal class.
 * @param v (JSValue)
 * @param c (ObjClass)
 * @return (bool)
 */
static inline bool v_class(JSValue v, ObjClass c) { return v_obj(v) && vptr(v)->cls == c; }

#define VALARRAY_OF(vals) ((ValArray*)((char*)(vals) - offsetof(ValArray, v)))

/**
 * Return how many dense elements fit without growing; not for OF_SPARSE objects.
 * @param o (const JSObject*)
 * @return (u32)
 */
static inline u32 elems_cap(const JSObject* o) {
    return o->elems ? VALARRAY_OF(o->elems)->h.aux : 0;
}

/**
 * Tell whether the object is an array whose elements can be indexed directly; holes may occur.
 * @param o (const JSObject*)
 * @return (bool)
 */
static inline bool obj_is_dense_array(const JSObject* o) {
    return o->h.cls == C_ARRAY && !(o->h.flags & OF_SPARSE);
}

typedef struct SparseEnt {
    u32 idx;
    u32 attrs;
    JSValue v;
} SparseEnt;

typedef struct Sparse {
    Cell h;
    u32 cap, used, live;
    SparseEnt* e;
} Sparse;

#define obj_sparse(o) ((Sparse*)(void*)(o)->elems)

typedef struct PropDesc {
    JSValue value, get, set;
    u16 flags;
} PropDesc;

enum {
    PD_HAS_W     = 0x10,
    PD_HAS_E     = 0x20,
    PD_HAS_C     = 0x40,
    PD_HAS_VALUE = 0x80,
    PD_HAS_GET   = 0x100,
    PD_HAS_SET   = 0x200
};

#define PD_IS_ACC(d) ((d)->flags & (PD_HAS_GET | PD_HAS_SET))
#define PD_DATA(v_, attrs_)                                                                        \
    ((PropDesc){.value = (v_),                                                                     \
                .get   = JS_UNDEFINED,                                                             \
                .set   = JS_UNDEFINED,                                                             \
                .flags = (u16)((attrs_) | PD_HAS_VALUE | PD_HAS_W | PD_HAS_E | PD_HAS_C)})

typedef struct ExoticOps {
    int (*get_own)(JSContext* cx, JSObject* o, PropKey k, PropDesc* d);
    int (*define)(JSContext* cx, JSObject* o, PropKey k, const PropDesc* d);
    int (*has)(JSContext* cx, JSObject* o, PropKey k);
    JSValue (*get)(JSContext* cx, JSObject* o, PropKey k, JSValue receiver);
    int (*set)(JSContext* cx, JSObject* o, PropKey k, JSValue v, JSValue receiver);
    int (*del)(JSContext* cx, JSObject* o, PropKey k);
    bool (*own_keys)(JSContext* cx, JSObject* o, JList* out);
    JSValue (*get_proto)(JSContext* cx, JSObject* o);
    int (*set_proto)(JSContext* cx, JSObject* o, JSValue proto);
    int (*is_extensible)(JSContext* cx, JSObject* o);
    int (*prevent_ext)(JSContext* cx, JSObject* o);
    JSValue (*call)(JSContext* cx, JSObject* o, JSValue this_val, int argc, const JSValue* argv);
    JSValue (*construct)(JSContext* cx, JSObject* o, int argc, const JSValue* argv,
                         JSValue new_target);
} ExoticOps;

typedef struct ClassInfo {
    const char* name;
    void (*trace)(JSTracer* t, JSObject* o);
    void (*finalize)(JSRuntime* rt, JSObject* o);
    const ExoticOps* ops;
} ClassInfo;

extern ClassInfo js_classes[C_COUNT];

typedef struct JSBoxObj {
    JSObject o;
    JSValue v, v2;
    u32 kind, pos;
    void* data;
} JSBoxObj;

#define as_box(v) ((JSBoxObj*)vptr(v))

typedef struct JSHostObj {
    JSObject o;
    u32 class_id, identity;
    void* opaque;
} JSHostObj;

#define as_host(v) ((JSHostObj*)vptr(v))
#define same_identity(a, b)                                                                        \
    (vptr(a)->flags2 & vptr(b)->flags2 & OF2_IDENTITY &&                                           \
     as_host(a)->identity == as_host(b)->identity)

typedef struct Env {
    Cell h;
    struct Env* parent;
    JSValue v[];
} Env;

typedef struct Box {
    Cell h;
    JSValue v;
    JSValue name;
} Box;

typedef struct Script {
    Cell h;
    JSContext* cx;
    char* src;
    size_t len;
    Str url;
    int line;
    u32* lines;
    u32 nlines;
    JSValue mod;
    struct Script* referrer;
    struct FnCode* origin;
    u32 origin_pc;
    Str source_url;
    bool internal, ascii, is_eval;
    struct PreparsedSet* pre;
    u32 id;
    u8 kind;
} Script;

typedef struct ScopeVar {
    PropKey name;
    u16 slot;
    u8 kind;
    u8 flags;
} ScopeVar;

typedef struct ScopeInfo {
    Cell h;
    struct ScopeInfo* parent;
    u8 kind;
    bool has_env, strict, sloppy_eval_vars;
    u16 fflags;
    u32 n;
    ScopeVar v[];
} ScopeInfo;

typedef enum { IC_NONE, IC_OWN, IC_PROTO, IC_GETTER, IC_ADD, IC_BOX, IC_MISS, IC_SETTER } IcKind;

typedef struct IC {
    PropKey key;
    Shape* shape;

    union {
        JSObject* holder;
        Shape* next;
        Box* box;
    };

    u32 slot : 24, kind : 8;
    u32 epoch;
} IC;

_Static_assert(sizeof(IC) == 32, "indexed with a shift");
#define IC_SLOTS (1u << 24)
#define IC_DEAD ((Shape*)(uintptr_t)UINT64_MAX)

typedef struct Handler {
    u32 start, end, target;
} Handler;

enum {
    FN_ARROW        = 1,
    FN_ASYNC        = 2,
    FN_GEN          = 4,
    FN_METHOD       = 8,
    FN_CTOR         = 16,
    FN_DERIVED      = 32,
    FN_GETTER       = 64,
    FN_SETTER       = 128,
    FN_FIELDS       = 256,
    FN_STATIC_BLOCK = 512,
    FN_CLASS_CTOR   = 1024,
    FN_EXPR         = 2048,
    FN_DEFAULT_CTOR = 4096,
    FN_STATIC       = 8192,
    FN_PARAM_EXPRS  = 16384,
    FN_INIT_FIELDS  = 32768
};

typedef struct FnCode {
    Cell h;
    u16* bc;
    u32 nbc, nconsts, nics, nhandlers, npos, nregs, nparams;
    u32 fflags;
    bool strict, simple_params, needs_args, toplevel, is_async_entry, uses_this;
    u16 length;
    u16 inline_hint;
    JSValue* consts;
    IC* ics;
    Handler* handlers;
    u8* pos;
    JSValue name;
    JSValue inferred;
    Script* script;
    ScopeInfo* outer;
    u32 src_start, src_end, params_start;
    Shape* ctor_shape;
    JSValue ctor_proto;
    u64 ctor_head;
    u32 ctor_free, ctor_size;
    JSContext* cx;
    u8 entry;
    u8 jit_tries;
    u16 jit_bails;
    i32 jit_misses;
    bool jit_waits;
    i32 hot;
    u32 warm_since;
    void* jit_entry;
    struct JitCode* jit;
} FnCode;

enum { CTOR_PROTO_SLOT = 2 };

enum { EN_SEEN = 1, EN_CALL = 2, EN_NEW = 4, EN_THIS = 8, EN_DERIVED = 16 };

typedef struct JSFunction {
    JSObject o;
    FnCode* code;
    Env* env;
    JSObject* home;
    JSValue fields;
    JSValue inl[3];
} JSFunction;

#define as_fn(v) ((JSFunction*)vptr(v))

typedef struct JSNativeFn {
    JSObject o;
    JSNative fn;
    JSContext* cx;
    void* data;
    ValArray* caps;
    i32 magic;
    u8 kind, intrinsic;
    JSValue inl[2];
} JSNativeFn;

enum { NK_PLAIN, NK_CTOR, NK_CTOR_ONLY };

#define as_native(v) ((JSNativeFn*)vptr(v))

typedef struct JSBound {
    JSObject o;
    JSValue target, this_val;
    ValArray* args;
    u32 nargs;
    JSValue inl[2];
} JSBound;

typedef struct Frame {
    const u16* pc;
    JSValue* regs;
    FnCode* code;
    JSFunction* fn;
    struct Coroutine* co;
    JSValue this_val, new_target;
    JSValue* args;
    u32 argc;
    u16 ret_dst;
    u8 flags, ret_len;
    JSContext* cx;
    void* ret_native;
} Frame;

enum { FR_ENTRY = 1, FR_CONSTRUCT = 2, FR_ASYNC = 4 };

typedef struct Coroutine {
    Cell h;
    FnCode* code;
    JSFunction* fn;
    JSValue this_val, new_target;
    u32 pc;
    u8 state;
    bool running;
    ValArray* regs;
    JSValue promise;
    JSValue gen;
    JSContext* cx;
} Coroutine;

enum { CO_START, CO_YIELDED, CO_RUNNING, CO_DONE, CO_AWAITING_RETURN, CO_DRAINING };

typedef enum { RESUME_NEXT, RESUME_THROW, RESUME_RETURN } ResumeMode;

typedef struct JSGenerator {
    JSObject o;
    Coroutine* co;
    u8 state;
    ValArray* queue;
    u32 qhead, qtail;
} JSGenerator;

typedef struct Reaction {
    Cell h;
    struct Reaction* next;
    JSValue on_ok, on_err, promise, resolve, reject;
    Coroutine* co;
} Reaction;

typedef struct JSPromise {
    JSObject o;
    u8 state;
    bool handled, already_resolved;
    JSValue result;
    Reaction* reactions;
} JSPromise;

#define as_promise(v) ((JSPromise*)vptr(v))
typedef JSValue (*JobFn)(JSContext* cx, int argc, const JSValue* argv);

typedef struct HashEnt {
    JSValue key, val;
    u32 next;
    u32 hash;
} HashEnt;

typedef struct HashTab {
    Cell h;
    u32 n, used, cap, nbuckets;
    HashEnt* e;
    u32* buckets;
    struct HashTab* next_tab;
    u32* remap;
    bool cleared;
} HashTab;

typedef struct JSMap {
    JSObject o;
    HashTab* t;
} JSMap;

typedef struct WeakEnt {
    Cell* key;
    JSValue val;
} WeakEnt;

typedef struct JSWeakMap {
    JSObject o;
    WeakEnt* e;
    u32 cap, used, live;
} JSWeakMap;

typedef struct JSRegExp {
    JSObject o;
    JSValue source, flags;
    Regexp* re;
    int re_flags;
    u32 legacy;
    JSValue owner;
    JSContext* cx;
    ValArray* names;
    JSValue inl[1];
} JSRegExp;

#define as_regexp(v) ((JSRegExp*)vptr(v))

typedef struct JSProxy {
    JSObject o;
    JSValue target, handler;
} JSProxy;

#include "intrinsics.h"

struct JSContext {
    Cell h;
    JSRuntime* rt;
    bool rooted, halted;
    void* opaque;
    JSObject* global;
    JSValue global_this;
    JSValue in[I_COUNT];
    Shape *sh_object, *sh_array, *sh_fn, *sh_fn_noproto, *sh_fn_proto, *sh_native, *sh_iter_result,
        *sh_args, *sh_error, *sh_promise;
    HashTab* lex;
    JSValue (*json_parse)(JSContext* cx, JSValue text);
    bool (*typedarray_length)(JSContext* cx, JSObject* o, i64* n);

    struct {
        u32 epoch;
        bool ok;
        Shape *ap, *ip;
        u32 ap_slot, ip_slot;
    } iter_cache;

    u64 math_rng[2];
    JSContext* next_ctx;

    struct {
        u32 epoch, exec_slot;
        Shape* proto;
        bool ok;
    } re_cache;
};

#define VM_STACK_VALUES (1u << 19)
#define VM_STACK_BYTES ((VM_STACK_VALUES + 256) * 8)
#define VM_MAX_FRAMES 12000
typedef struct Block Block;

typedef struct SizeClass {
    void* free;
    Block** blocks;
    u32 n, cap, sweep_at;
} SizeClass;

#define NSIZECLASSES 28

struct JSWeak {
    JSValue v;
    JSWeak *next, *prev;
};

typedef struct RootSlot {
    JSValue v;
    struct RootSlot *next, *prev;
} RootSlot;

typedef struct TransEnt {
    Shape* child;
} TransEnt;

typedef struct CallSite {
    const u16* pc;
    FnCode* code;
    JSFunction* fn;
} CallSite;

#define SITE_VARIOUS ((FnCode*)(uintptr_t)1)
#define CALL_SITES 1024
#define LOOKUP_CACHE 1024
#define LOOKUP_MUL 0x9E3779B97F4A7C15ull
#define KEY_CACHE 4096

typedef struct KeyEnt {
    const JSString* s;
    PropKey key;
} KeyEnt;

typedef IC LookupEnt;

typedef struct Job {
    JobFn fn;
    JSContext* cx;
    ValArray* args;
    int argc;
} Job;

typedef struct JSActs {
    char* locale;
    struct Zone* zone;
    const struct TimeZone* tz;
} JSActs;

void js_acts_free(JSRuntime* rt);

struct JSRuntime {
    u8 mark;
    u8 sweeping;
    bool collecting;
    bool terminating;
    JSContext* polled;
    bool formatting_stack;
    bool out_of_memory;
    char stop_file[200];
    int stop_line;
    int tools;
    int gc_off;
    size_t alloc_bytes, gc_trigger, live_bytes, mem_limit, ext_bytes;
    SizeClass sc[NSIZECLASSES];
    u32 epoch;
    int budget;
    char* stack_limit;
    size_t stack_size;
    JSValue *stack, *stack_end;
    Frame *frames, *fp, *frames_end;
    JSValue exc;
    bool has_exc;
    JSValue thrown;
    Script* thrown_in;
    u32 thrown_at;
    u64* block_set;
    u32 block_cap, nblocks;
    u64 lo_block, hi_block;
    VEC(void*) large;
    VEC(void*) empty_blocks;
    size_t returned_blocks;
    VEC(void*) chunks;
    void** natives;
    u32 native_cap, nnatives;
    u64 native_lo, native_hi;
    int stress, stress_count;
    u64 gc_epoch;
    JSTracer* tracer;
    JSString** atoms_tab;
    u32 atoms_cap, atoms_n, atoms_dead;
    JSValue atoms[ATOM_COUNT];
    TransEnt* trans;
    u32 trans_cap, trans_n;
    LookupEnt* lookup;
    CallSite* sites;
    KeyEnt* keys;
    HashTab* symbol_registry;
    JSValue char_strs[256];
    JSString* empty_str;
    RootSlot* roots;
    JSWeak* weaks;
    JSContext* contexts;
    ValArray* kept_alive;
    u32 nkept;
    const JSClassDef** classes;
    u32 nclasses;
    JSHostHooks hooks;
    bool (*interrupt)(void*);
    void* interrupt_ud;
    void (*free_hook)(JSRuntime*);
    void (*job_error)(JSContext*, JSValue, void*);
    void* job_error_ud;
    Job* jobs;
    u32 job_head, job_n, job_cap;
    bool running_jobs;
    u32 async_eval_counter;
    int call_depth;
    void* join_stack;
    Buf scratch[8];
    u32 scratch_at;
    bool can_block;
    int async_waits;
    void (*wake)(void* ud);
    void* wake_ud;
    struct WState* wasm;
    struct JSDebug* debug;
    u32 script_ids;
    bool (*wasm_start)(JSContext* cx, struct JSWasmJob* job);
    JSActs acts;
};

void* gc_alloc(JSRuntime* rt, size_t size, CellType t);

typedef struct GcClass {
    u32 free, size;
} GcClass;

bool gc_class(JSRuntime* rt, size_t size, GcClass* out);
void gc_finalized(JSObject* o);
void gc_collect(JSRuntime* rt);
void gc_settle(JSRuntime* rt);
void gc_each(JSRuntime* rt, CellType type, void (*fn)(void* ud, void* cell), void* ud);
void gc_tally(JSRuntime* rt, void (*fn)(void* ud, Cell* c, size_t size), void* ud);
void gc_external(JSRuntime* rt, ptrdiff_t delta);
bool gc_fits(JSRuntime* rt, size_t bytes);
void gc_mark_value(JSTracer* t, JSValue v);
void gc_mark_weak_holder(JSTracer* t, void* p);
void gc_mark_cell(JSTracer* t, const void* cell);
bool gc_is_marked(JSRuntime* rt, const void* cell);
void gc_heap_free(JSRuntime* rt);
void gc_init(JSRuntime* rt);
JSRuntime* gc_runtime_of(const void* cell);
ValArray* valarray_grow(JSRuntime* rt, ValArray* a, u32 cap);

typedef struct PendEph {
    Cell* key;
    JSValue val;
    u32 next;
} PendEph;

typedef struct LargeIndex {
    void** p;
    size_t n;
} LargeIndex;

struct JSTracer {
    JSRuntime* rt;
    LargeIndex large;
    VEC(Cell*) stack;
    Cell* ring[16];
    u32 ring_at;
    VEC(FnCode*) codes;
    VEC(JSWeakMap*) weakmaps;
    VEC(JSBoxObj*) weakrefs;
    VEC(JSBoxObj*) finregs;
    VEC(JSValue) finreg_calls;
    VEC(PendEph) pend;
    u32* pend_buckets;
    u32 npend_buckets;
    bool ephemerons;
};

ValArray* valarray_new(JSRuntime* rt, u32 cap);
void jlist_push(JSContext* cx, JList* l, JSValue v);
void jlist_push_rt(JSRuntime* rt, JList* l, JSValue v);

JSString* jstr_alloc(JSRuntime* rt, u32 len, bool wide);
JSString* jstr_latin1(JSRuntime* rt, const u8* p, u32 n);
JSString* jstr_utf16(JSRuntime* rt, const u16* p, u32 n);
JSString* jstr_utf8(JSRuntime* rt, Str s);
JSString* jstr_c(JSRuntime* rt, const char* z);
JSString* jstr_flat(JSRuntime* rt, JSString* s);
const u8* jstr_l(JSString* s);
const u16* jstr_w(JSString* s);

/**
 * Return the code unit at i of a flat string; i is not checked.
 * @param s (JSString*)
 * @param i (u32)
 * @return (u32)
 */
static inline u32 jstr_at(JSString* s, u32 i) { return jstr_wide(s) ? jstr_w(s)[i] : jstr_l(s)[i]; }

JSValue jstr_join_all(JSContext* cx, const JSValue* v, u32 n);
JSValue jstr_concat(JSContext* cx, JSString* a, JSString* b);
JSValue jstr_join(JSRuntime* rt, JSValue a, JSValue b);
JSValue jstr_sub(JSContext* cx, JSString* s, u32 from, u32 to);
JSValue jstr_char(JSRuntime* rt, u32 unit);
JSString* jstr_atomize(JSRuntime* rt, JSString* s);
PropKey atom_c(JSRuntime* rt, const char* z);
PropKey atom_utf8(JSRuntime* rt, Str s);
JSString* jstr_intern_utf8(JSRuntime* rt, Str s);
JSString* jstr_intern_utf16(JSRuntime* rt, const u16* p, u32 n);
PropKey jstr_to_key(JSRuntime* rt, JSString* s);
JSValue key_to_value(JSRuntime* rt, PropKey k);
JSValue key_to_native(PropKey k);
bool jstr_eq(JSRuntime* rt, JSString* a, JSString* b);
int jstr_cmp(JSRuntime* rt, JSString* a, JSString* b);
u32 jstr_hash(JSRuntime* rt, JSString* s);
bool jstr_is_index(JSString* s, u32* out);
i64 jstr_index_of(JSRuntime* rt, JSString* hay, JSString* needle, u32 from);
i64 jstr_last_index_of(JSRuntime* rt, JSString* hay, JSString* needle, u32 from);
void jstr_to_buf(JSRuntime* rt, JSString* s, Buf* out);
const u16* jstr_u16(JSRuntime* rt, JSString* s, u16** to_free);
bool key_eq_c(PropKey k, const char* z);

typedef struct StrBuild {
    u8* p;
    u32 n, cap;
    bool wide, overflow;
} StrBuild;

void sb_put(StrBuild* b, u32 unit);
void sb_put_cp(StrBuild* b, u32 cp);
void sb_puts(StrBuild* b, const char* z);
void sb_putn(StrBuild* b, const char* p, size_t n);
void sb_put_str(JSRuntime* rt, StrBuild* b, JSString* s);
void sb_put_range(JSRuntime* rt, StrBuild* b, JSString* s, u32 from, u32 to);
JSValue sb_done(JSContext* cx, StrBuild* b);
void sb_free(StrBuild* b);

Shape* jshape_root(JSRuntime* rt, JSValue proto);
Shape* jshape_root_x(JSRuntime* rt, JSValue proto, int exotic);
Shape* jshape_add(JSRuntime* rt, Shape* s, PropKey k, u32 attrs);
i32 jshape_find(const Shape* s, PropKey k, u32* attrs);
void jshape_make_dict(JSRuntime* rt, JSObject* o);
void jshape_dict_add(JSRuntime* rt, JSObject* o, PropKey k, u32 attrs);
void jshape_delete(JSRuntime* rt, JSObject* o, u32 slot);
ValArray* jshape_names(JSRuntime* rt, const Shape* s);
ValArray* jo_plain_names(JSContext* cx, const JSObject* o);
void jshape_set_attrs(JSRuntime* rt, JSObject* o, u32 slot, u32 attrs);
void jshape_restrict_all(JSRuntime* rt, JSObject* o, bool freeze);
const JSClassDef* jhost_def(JSRuntime* rt, JSValue v);
void jshape_set_proto(JSRuntime* rt, JSObject* o, JSValue proto);
void jshape_sweep(JSRuntime* rt);
void jshape_new_epoch(JSRuntime* rt);
void jshape_mutated(JSRuntime* rt, JSObject* o);

JSObject* jo_alloc(JSContext* cx, ObjClass c, size_t size, Shape* shape, u32 inline_slots,
                   size_t inline_off);
JSObject* jo_new(JSContext* cx, JSValue proto);
JSObject* jo_new_class(JSContext* cx, ObjClass c, size_t size, JSValue proto);
JSObject* jo_new_plain(JSContext* cx, u32 inline_slots);
JSObject* jo_new_array(JSContext* cx, u32 cap);
JSValue jo_array_from_list(JSContext* cx, const JList* l);

/**
 * Return the stored prototype (object or null) without running proxy or host hooks.
 * @param o (const JSObject*)
 * @return (JSValue)
 */
static inline JSValue jo_proto(const JSObject* o) { return o->shape->proto; }

void jo_add(JSContext* cx, JSObject* o, PropKey k, JSValue v, u32 attrs);
void jo_reserve_slots(JSContext* cx, JSObject* o, u32 n);
JSValue jhost_proto(JSContext* cx, JSObject* o);
int jo_get_own(JSContext* cx, JSObject* o, PropKey k, PropDesc* d);
int jo_define(JSContext* cx, JSObject* o, PropKey k, const PropDesc* d);
bool jo_define_or_throw(JSContext* cx, JSObject* o, PropKey k, const PropDesc* d);
bool jo_create_data(JSContext* cx, JSObject* o, PropKey k, JSValue v);
int jo_has(JSContext* cx, JSObject* o, PropKey k);
JSValue jo_get(JSContext* cx, JSObject* o, PropKey k, JSValue receiver);
int jo_set(JSContext* cx, JSObject* o, PropKey k, JSValue v, JSValue receiver);
int jo_delete(JSContext* cx, JSObject* o, PropKey k);
bool jo_own_keys(JSContext* cx, JSObject* o, JList* out);
JSValue jo_get_proto(JSContext* cx, JSObject* o);
int jo_set_proto(JSContext* cx, JSObject* o, JSValue proto);
int jo_is_extensible(JSContext* cx, JSObject* o);
int jo_prevent_ext(JSContext* cx, JSObject* o);
int jo_ordinary_get_own(JSContext* cx, JSObject* o, PropKey k, PropDesc* d);
int jo_ordinary_define(JSContext* cx, JSObject* o, PropKey k, const PropDesc* d);
int jo_ordinary_has(JSContext* cx, JSObject* o, PropKey k);
JSValue jo_ordinary_get(JSContext* cx, JSObject* o, PropKey k, JSValue receiver);
int jo_ordinary_set(JSContext* cx, JSObject* o, PropKey k, JSValue v, JSValue receiver);
int jo_ordinary_delete(JSContext* cx, JSObject* o, PropKey k);
bool jo_ordinary_own_keys(JSContext* cx, JSObject* o, JList* out);
bool jo_compatible_desc(bool extensible, const PropDesc* d, const PropDesc* cur);
void jo_lazy_slot(JSContext* cx, JSObject* o, u32 slot);
JSValue jo_from_desc(JSContext* cx, const PropDesc* d);
bool jo_to_desc(JSContext* cx, JSValue v, PropDesc* d);
int jo_test_integrity(JSContext* cx, JSObject* o, bool frozen);
int jo_set_integrity(JSContext* cx, JSObject* o, bool frozen);
int jo_array_set_length(JSContext* cx, JSObject* a, u32 len);
void jo_array_push(JSContext* cx, JSObject* a, JSValue v);
bool jo_elems_reserve(JSContext* cx, JSObject* o, u32 n);
void jo_to_sparse(JSContext* cx, JSObject* o);
JSValue jo_create_from_ctor(JSContext* cx, JSValue new_target, Intrinsic dflt);
JSValue jo_species_ctor(JSContext* cx, JSValue o, JSValue dflt);
bool jo_copy_props(JSContext* cx, JSObject* to, JSValue from, const JList* excluded);
JSContext* jo_function_realm(JSContext* cx, JSObject* f);
const ExoticOps* jo_ops(const JSObject* o);
JSValue jo_wrap_primitive(JSContext* cx, ObjClass c, JSValue v, JSValue proto);
void jo_init_classes(void);

JSValue jv_get(JSContext* cx, JSValue v, PropKey k);
int jv_set(JSContext* cx, JSValue v, PropKey k, JSValue val, bool strict);
JSValue jv_get_method(JSContext* cx, JSValue v, PropKey k);
bool jv_to_key(JSContext* cx, JSValue v, PropKey* out);

JSValue jv_to_primitive(JSContext* cx, JSValue v, int hint);
JSValue jv_to_numeric(JSContext* cx, JSValue v);
JSValue jv_to_str(JSContext* cx, JSValue v);
bool jv_to_num(JSContext* cx, JSValue v, f64* d);
bool jv_to_integer(JSContext* cx, JSValue v, f64* d);
bool jv_to_index(JSContext* cx, JSValue v, f64* d);
bool jv_to_length(JSContext* cx, JSValue v, i64* n);
bool jv_length(JSContext* cx, JSObject* o, i64* n);
bool jv_rel_index(JSContext* cx, JSValue v, i64 len, i64 dflt, i64* out);
f64 jstr_to_number(JSRuntime* rt, JSString* s);
i32 jv_f64_to_i32(f64 d);
JSValue jv_num_to_str(JSRuntime* rt, f64 d);
bool jv_truthy(JSValue v);
bool jv_strict_eq(JSValue a, JSValue b);
int jv_loose_eq(JSContext* cx, JSValue a, JSValue b);
bool jv_same_value(JSValue a, JSValue b);
bool jv_same_value_zero(JSValue a, JSValue b);
JSValue jv_typeof(JSContext* cx, JSValue v);
JSValue jfn_has_instance(JSCall* c);
int jv_instanceof(JSContext* cx, JSValue v, JSValue c);
int jv_ordinary_has_instance(JSContext* cx, JSValue c, JSValue v);
JSValue jv_add(JSContext* cx, JSValue a, JSValue b);
JSValue jv_arith(JSContext* cx, int op, JSValue a, JSValue b);
int jv_less(JSContext* cx, JSValue a, JSValue b, bool swap);
bool jv_is_callable(JSValue v);
bool jv_is_ctor(JSValue v);
int jv_is_array(JSContext* cx, JSValue v);

/**
 * Tell whether a value is an object that acts like undefined, as document.all does.
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool jv_is_undetectable(JSValue v) {
    return v_obj(v) && (vptr(v)->flags & OF_HTMLDDA);
}

JSValue jv_i64(i64 n);
void jv_describe(JSContext* cx, JSValue v, Buf* out);
JSValue jv_call(JSContext* cx, JSValue f, JSValue this_val, int argc, const JSValue* argv);
JSValue jv_construct(JSContext* cx, JSValue f, int argc, const JSValue* argv, JSValue new_target);
JSValue jv_invoke(JSContext* cx, JSValue v, PropKey k, int argc, const JSValue* argv);

#define BIG_MAX_DIGITS (1u << 20)
JSBigInt* jbig_alloc(JSContext* cx, u32 n);
JSValue jbig_norm(JSBigInt* b);
void jmag_mul(u32* r, const u32* a, u32 an, const u32* b, u32 bn);
void jmag_divmod(u32* q, u32* r, const u32* a, u32 an, const u32* b, u32 bn);
JSValue jbig_from_f64(JSContext* cx, f64 d);
JSValue jbig_from_i64(JSContext* cx, i64 v);
JSValue jbig_from_u64(JSContext* cx, u64 v);
u64 jbig_to_u64(JSBigInt* b);
f64 jbig_to_f64(JSBigInt* b);
JSValue jbig_parse(JSContext* cx, const char* p, size_t n, int radix);
JSValue jbig_from_string(JSContext* cx, JSString* s);
JSValue jbig_to_string(JSContext* cx, JSBigInt* b, int radix);
JSValue jbig_binary(JSContext* cx, int op, JSBigInt* a, JSBigInt* b);
JSValue jbig_neg(JSContext* cx, JSBigInt* a);
JSValue jbig_not(JSContext* cx, JSBigInt* a);
JSValue jbig_as_n(JSContext* cx, f64 bits, JSBigInt* a, bool is_signed);
JSValue jv_to_bigint(JSContext* cx, JSValue v);
int jbig_cmp(JSBigInt* a, JSBigInt* b);
int jbig_cmp_f64(JSBigInt* a, f64 d);
bool jbig_eq(JSBigInt* a, JSBigInt* b);

JSValue jerr_new(JSContext* cx, JSErrorType t, JSValue msg);
JSValue jerr_type(JSContext* cx, const char* fmt, ...) PRINTF_LIKE(2, 3);
JSValue jerr_range(JSContext* cx, const char* fmt, ...) PRINTF_LIKE(2, 3);
JSValue jerr_ref(JSContext* cx, const char* fmt, ...) PRINTF_LIKE(2, 3);
JSValue jerr_key(JSContext* cx, JSErrorType t, const char* fmt, PropKey k);
JSValue jerr_value(JSContext* cx, JSErrorType t, const char* fmt, JSValue v);
void jerr_install_stack(JSContext* cx, JSObject* err, JSValue skip_until_fn);
JSValue jerr_get_stack(JSContext* cx, JSValue v);
bool jerr_set_stack(JSContext* cx, JSValue v, JSValue stack);
JSObject* jerr_alloc(JSContext* cx, JSValue proto);
JSValue jerr_to_string(JSContext* cx, JSValue err);
void lib_callsite(JSContext* cx);
void jerr_set_script_pos(JSContext* cx, JSValue err, Script* s, u32 off);
u32 jcode_offset(const FnCode* c, u32 pc, bool callee_start);
void jscript_linecol(Script* s, u32 off, int* line, int* col);
bool jerr_stack_check(JSContext* cx);
#define CHECK_STACK(cx, ret)                                                                       \
    do {                                                                                           \
        if (UNLIKELY((char*)__builtin_frame_address(0) < (cx)->rt->stack_limit) &&                 \
            !jerr_stack_check(cx))                                                                 \
            return ret;                                                                            \
    } while (0)
bool jerr_interrupt(JSContext* cx);
void jerr_describe(JSContext* cx, JSValue err, Buf* b);
JSValue jdate_text(JSContext* cx, JSValue date);
JSValue jerr_debug_name(const FnCode* c);
JSValue jerr_type_name(JSContext* cx, JSValue v);
bool js_refuse(JSContext* cx);

JSValue vm_run_code(JSContext* cx, JSFunction* f, JSValue this_val, JSValue new_target, int argc,
                    const JSValue* argv);
JSValue vm_call(JSContext* cx, JSValue f, JSValue this_val, int argc, const JSValue* argv,
                JSValue new_target);

typedef struct JSCallback {
    JSContext* cx;
    JSValue f, this_val;
    JSValue* args;
    int argc;
    bool simple;
    Frame frame;
    JSValue room[4];
} JSCallback;

void callback_begin(JSCallback* cb, JSContext* cx, JSValue f, JSValue this_val, int argc);
JSValue callback_run(JSCallback* cb);
int vm_is_difference(JSContext* cx, JSValue f);
bool vm_makes_ctor(const FnCode* code);
JSFunction* vm_closure(JSContext* cx, FnCode* code, Env* env);
JSValue vm_resume(JSContext* cx, Coroutine* co, ResumeMode m, JSValue v, bool* done);
void vm_await_settled(JSContext* cx, Coroutine* co, bool ok, JSValue v);
JSValue vm_iter_result(JSContext* cx, JSValue v, bool done);
JSValue vm_gen_resume(JSContext* cx, JSValue gen, ResumeMode m, JSValue v, const char* method);
JSValue vm_asyncgen_enqueue(JSContext* cx, JSValue gen, ResumeMode m, JSValue v);
JSValue vm_regexp_literal(JSContext* cx, JSValue source, JSValue flags);
JSValue vm_regexp_clone(JSContext* cx, JSValue tmpl, JSValue proto);
bool vm_add_resource(JSContext* cx, JSObject* st, JSValue v, bool async);
void vm_push_resource(JSContext* cx, JSObject* st, JSValue v, JSValue dispose, bool async);
int vm_dispose_step(JSContext* cx, JSObject* st, JSValue* out);
JSValue vm_suppressed_error(JSContext* cx, JSValue err, JSValue suppressed);
JSValue vm_run_fields(JSContext* cx, JSValue obj, JSFunction* ctor);
JSValue vm_make_arguments(JSContext* cx, const JSValue* args, u32 argc, JSFunction* callee,
                          bool sloppy, Env* env, ValArray* map);
void jm_set_env(JSValue mod, Env* env);
JSValue vm_error_not_callable(JSContext* cx, JSValue f, bool ctor);

typedef struct Iter {
    JSValue it, next;
    bool done;
} Iter;

bool iter_open(JSContext* cx, JSValue iterable, bool async, Iter* r);
bool iter_open_method(JSContext* cx, JSValue iterable, JSValue method, Iter* r);
int iter_step(JSContext* cx, Iter* r, JSValue* v);
JSValue iter_close(JSContext* cx, Iter* r, JSValue completion);
JSValue iter_async_from_sync(JSContext* cx, JSValue sync_it, JSValue next);
bool iter_to_list(JSContext* cx, JSValue iterable, JList* out);
bool iter_array_pristine(JSContext* cx, JSValue arr);
JSValue iter_array(JSContext* cx, JSValue obj, int kind);

JSPromise* jp_new(JSContext* cx);
void jp_resolve(JSContext* cx, JSPromise* p, JSValue v);
void jp_reject(JSContext* cx, JSPromise* p, JSValue err);
JSValue jp_promise_resolve(JSContext* cx, JSValue ctor, JSValue v);
bool jp_await(JSContext* cx, Coroutine* co, JSValue v);
void jp_then_internal(JSContext* cx, JSPromise* p, JSValue on_ok, JSValue on_err, JSValue result);
void jp_enqueue(JSContext* cx, JobFn fn, int argc, const JSValue* argv);

typedef struct PromiseCap {
    JSValue promise, resolve, reject;
} PromiseCap;

void jp_make_resolvers(JSContext* cx, JSPromise* p, JSValue* res, JSValue* rej);
JSValue jp_then(JSContext* cx, JSValue promise, JSValue on_ok, JSValue on_err);
bool jp_new_cap(JSContext* cx, JSValue ctor, PromiseCap* cap);
bool jp_combinator_of(const Reaction* r, int* kind, int* index, JSValue* promise);
void jp_reject_pending(JSContext* cx, JSPromise* p);

HashTab* hash_new(JSRuntime* rt);
HashEnt* hash_find(JSRuntime* rt, HashTab* t, JSValue k);
HashTab* hash_set(JSRuntime* rt, HashTab* t, JSValue k, JSValue v);
JSValue hash_get(JSRuntime* rt, HashTab* t, JSValue k);
bool hash_del(JSRuntime* rt, HashTab* t, JSValue k);
HashTab* hash_clear(JSRuntime* rt, HashTab* t);
HashTab* hash_follow(HashTab* t, u32* pos);
JSValue weak_get(JSWeakMap* m, JSValue k);
void weak_set(JSRuntime* rt, JSWeakMap* m, JSValue k, JSValue v);
bool weak_del(JSWeakMap* m, JSValue k);
bool jv_can_be_weak(JSContext* cx, JSValue v);
void rt_keep_alive(JSRuntime* rt, JSValue v);

typedef enum { CK_SCRIPT, CK_MODULE, CK_EVAL, CK_FUNCTION } CompileKind;

Script* jscript_new(JSContext* cx, Str src, Str url, int line);
FnCode* jc_compile(JSContext* cx, Script* s, CompileKind k, bool strict, ScopeInfo* outer,
                   bool in_params);
bool jc_compile_lazy(JSContext* cx, FnCode* c);
void preparse_trace(JSTracer* t, const Script* s);
void preparse_free(Script* s);
JSValue jc_dynamic_function(JSContext* cx, int fflags, JSEvalAsk* ask, JSValue nt);
char* jc_render_callee(JSContext* cx, Script* s, u32 start, u32 pos);
Script* jeval_referrer(JSContext* cx);
JSValue jeval_indirect(JSContext* cx, JSValue src);
JSValue jeval_direct(JSContext* cx, JSValue src, ScopeInfo* scope, Env* env, bool strict);
bool jglobal_declare(JSContext* cx, FnCode* c, ValArray* decls, bool is_eval);
JSValue jm_dynamic_import(JSContext* cx, FnCode* from, JSValue spec, JSValue opts);
JSValue jm_import_meta(JSContext* cx, JSValue mod);
JSValue* jm_import_slot(JSContext* cx, JSValue mod, u32 i);
void jm_trace(JSTracer* t, Cell* c);
void jm_finalize(JSRuntime* rt, Cell* c);

Env* jm_env(JSValue mod);

/**
 * Return an intrinsic object of the realm.
 * @param cx (JSContext*)
 * @param i (Intrinsic)
 * @return (JSValue)
 */
static inline JSValue in_(JSContext* cx, Intrinsic i) { return cx->in[i]; }

/**
 * Return a predefined property name or well-known symbol as a key.
 * @param cx (JSContext*)
 * @param a (AtomId)
 * @return (JSValue)
 */
static inline JSValue atomv(JSContext* cx, AtomId a) { return cx->rt->atoms[a]; }

#define AK(name) (cx->rt->atoms[A_##name])
#define TRY(x)                                                                                     \
    ({                                                                                             \
        JSValue t_ = (x);                                                                          \
        if (UNLIKELY(t_ == JS_EXCEPTION))                                                          \
            return JS_EXCEPTION;                                                                   \
        t_;                                                                                        \
    })
#define CSTR(z) vcell(jstr_c(cx->rt, z))
bool jfn_set_name(JSContext* cx, JSObject* f, PropKey name, const char* prefix);
JSValue jfn_native(JSContext* cx, PropKey name, JSNative fn, int length, int magic);
JSValue jfn_to_string(JSContext* cx, JSValue f);
#endif
