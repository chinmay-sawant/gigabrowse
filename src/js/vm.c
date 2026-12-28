#include "internal.h"
#include "bytecode.h"
#include "typed.h"
#include "builtin.h"
#include "jit_flow.h"
#include "debug.h"

#define IDX(i) ((JSValue)(i) << 8 | ITER_INDEX)
#define IS_IDX(v) (((v) & 0xFF) == ITER_INDEX && !((v) >> 48))
#define IDX_OF(v) ((u32)((v) >> 8))

static JSValue run(JSContext* cx, const JitExit* from);

/**
 * Run the frame on top, which C has just made, until it is gone.
 * @param cx (JSContext*)
 * @return (JSValue)
 */
static inline JSValue enter(JSContext* cx) {
    JSRuntime* rt = cx->rt;
    void* native  = rt->fp->code->jit_entry;
    if (!native || UNLIKELY(--rt->budget < 0))
        return run(cx, NULL);
    JitExit x = jit_enter(rt, native, JS_UNDEFINED);
    return LIKELY(x.reason == JX_RETURN) ? x.v : run(cx, &x);
}

/**
 * Test whether a value is a string.
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool is_str(JSValue v) { return v_str(v); }

/**
 * Create the `{value, done}` object that iterators return.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param done (bool)
 * @return (JSValue)
 */
JSValue vm_iter_result(JSContext* cx, JSValue v, bool done) {
    JSObject* o =
        jo_alloc(cx, C_OBJECT, sizeof(JSObject) + 16, cx->sh_iter_result, 2, sizeof(JSObject));
    o->slots[0] = v;
    o->slots[1] = js_bool(done);
    return vcell(o);
}

/**
 * Tell whether functions with this code can be constructed.
 * @param code (const FnCode*)
 * @return (bool)
 */
bool vm_makes_ctor(const FnCode* code) {
    return !(code->fflags & (FN_ARROW | FN_METHOD | FN_ASYNC | FN_GEN | FN_GETTER | FN_SETTER |
                             FN_FIELDS | FN_STATIC_BLOCK)) ||
           code->fflags & FN_CLASS_CTOR;
}

/**
 * Create the function object for compiled code closed over env, in the code's own realm.
 * @param cx (JSContext*)
 * @param code (FnCode*)
 * @param env (Env*)
 * @return (JSFunction*)
 */
JSFunction* vm_closure(JSContext* cx, FnCode* code, Env* env) {
    u32 ff         = code->fflags;
    JSContext* rcx = code->script->cx;
    bool ctor      = vm_makes_ctor(code);
    Shape* sh      = ctor ? rcx->sh_fn : rcx->sh_fn_noproto;
    if (ff & (FN_ASYNC | FN_GEN)) {
        Intrinsic p = !(ff & FN_GEN)  ? I_AsyncFunctionPrototype
                      : ff & FN_ASYNC ? I_AsyncGeneratorFunctionPrototype
                                      : I_GeneratorFunctionPrototype;
        sh          = jshape_root(cx->rt, rcx->in[p]);
        sh          = jshape_add(cx->rt, jshape_add(cx->rt, sh, AK(length), PA_C), AK(name), PA_C);
        if (ff & FN_GEN)
            sh = jshape_add(cx->rt, sh, AK(prototype), PA_W);
    }
    JSFunction* f =
        (JSFunction*)jo_alloc(cx, C_FUNCTION, sizeof(JSFunction), sh, 3, offsetof(JSFunction, inl));
    f->o.h.flags |= OF_CALLABLE | (ctor ? OF_CTOR : 0);
    f->code   = code;
    f->env    = env;
    f->inl[0] = js_int(code->length);
    f->inl[1] = code->name;
    return f;
}

/**
 * Realm in which the function was created.
 * @param f (JSFunction*)
 * @return (JSContext*)
 */
static JSContext* fn_realm(JSFunction* f) { return f->code->script->cx; }

/**
 * Convert the receiver of a sloppy function: nullish to the global, primitives to objects.
 * @param cx (JSContext*)
 * @param t (JSValue)
 * @return (JSValue)
 */
static JSValue sloppy_this(JSContext* cx, JSValue t) {
    if (v_obj(t))
        return t;
    return js_is_nullish(t) ? cx->global_this : js_to_object(cx, t);
}

/**
 * First free register slot above the current frame.
 * @param rt (JSRuntime*)
 * @return (JSValue*)
 */
static inline JSValue* stack_top(JSRuntime* rt) {
    return rt->fp == rt->frames ? rt->stack : rt->fp->regs + rt->fp->code->nregs;
}

/**
 * args must lie on the VM stack with free space behind them.
 * @param cx (JSContext*)
 * @param f (JSFunction*)
 * @param args (JSValue*)
 * @param argc (u32)
 * @param this_val (JSValue)
 * @param nt (JSValue)
 * @param flags (int)
 * @return (Frame*) NULL = exception pending
 */
static inline Frame* push_frame(JSContext* cx, JSFunction* f, JSValue* args, u32 argc,
                                JSValue this_val, JSValue nt, int flags) {
    JSRuntime* rt = cx->rt;
    FnCode* c     = f->code;
    if (UNLIKELY(!c->bc) && !jc_compile_lazy(cx, c))
        return NULL;
    JSValue* regs = args;
    u32 np        = c->nparams;
    if (UNLIKELY(rt->fp + 1 >= rt->frames_end || args + argc + c->nregs + 8 >= rt->stack_end)) {
        jerr_stack_check(cx);
        return NULL;
    }
    if (UNLIKELY(c->needs_args)) {
        regs  = args + argc;
        u32 n = MIN(argc, np);
        for (u32 i = 0; i < n; i++)
            regs[i] = args[i];
        for (u32 i = n; i < np; i++)
            regs[i] = JS_UNDEFINED;
    } else
        for (u32 i = argc; i < np; i++)
            regs[i] = JS_UNDEFINED;
    if (c->fflags & (FN_ASYNC | FN_GEN))
        for (u32 i = np; i < c->nregs; i++)
            regs[i] = JS_UNDEFINED;
    if (!c->strict && c->uses_this && !v_obj(this_val)) {
        this_val = sloppy_this(fn_realm(f), this_val);
        if (this_val == JS_EXCEPTION)
            return NULL;
    }
    Frame* fp      = ++rt->fp;
    fp->pc         = c->bc;
    fp->regs       = regs;
    fp->code       = c;
    fp->cx         = c->script->cx;
    fp->fn         = f;
    fp->co         = NULL;
    fp->this_val   = this_val;
    fp->new_target = nt;
    fp->args       = args;
    fp->argc       = argc;
    fp->ret_native = NULL;
    fp->flags      = (u8)(flags | ((c->fflags & (FN_ASYNC | FN_GEN)) == FN_ASYNC ? FR_ASYNC : 0));
    return fp;
}

/**
 * What FnCode.entry says, for the interpreter's short way in.
 * @param c (FnCode*)
 * @return (void)
 */
static __attribute__((noinline)) void learn_entry(FnCode* c) {
    if (!c->bc)
        return;
    c->cx    = c->script->cx;
    c->entry = EN_SEEN;
    if (c->needs_args || c->fflags & (FN_ASYNC | FN_GEN))
        return;
    c->entry |= EN_NEW | (c->fflags & FN_CLASS_CTOR ? 0 : EN_CALL) |
                (!c->strict && c->uses_this ? EN_THIS : 0) |
                (c->fflags & FN_DERIVED ? EN_DERIVED : 0);
}

/**
 * Prepare the way in which compiled code makes the objects of a constructor with n inline slots.
 * @param rt (JSRuntime*)
 * @param c (FnCode*)
 * @param n (u32)
 * @return (void)
 */
static void learn_ctor(JSRuntime* rt, FnCode* c, u32 n) {
    GcClass g;
    if (!gc_class(rt, sizeof(JSObject) + n * 8, &g))
        return;
    c->ctor_head = (u64)n << 32 | OF_INLINE << 24 | C_OBJECT << 16 | T_OBJECT;
    c->ctor_free = g.free;
    c->ctor_size = g.size;
}

/**
 * Allocate the object for a base constructor call, taking the prototype from new.target.
 * @param cx (JSContext*)
 * @param f (JSFunction*)
 * @param nt (JSValue)
 * @return (JSValue)
 */
static JSValue ctor_this(JSContext* cx, JSFunction* f, JSValue nt) {
    FnCode* c = v_class(nt, C_FUNCTION) ? as_fn(nt)->code : f->code;
    JSValue proto;
    u32 a;
    i32 s = v_class(nt, C_FUNCTION) ? jshape_find(as_obj(nt)->shape, AK(prototype), &a) : -1;
    if (s >= 0 && !(a & PA_ACC)) {
        if (!as_obj(nt)->slots[s])
            jo_lazy_slot(cx, as_obj(nt), (u32)s);
        proto = as_obj(nt)->slots[s];
        if (!v_obj(proto))
            proto = jo_function_realm(cx, as_obj(nt))->in[I_ObjectPrototype];
    } else
        proto = TRY(jo_create_from_ctor(cx, nt, I_ObjectPrototype));
    Shape* sh;
    if (c->ctor_shape && c->ctor_proto == proto)
        sh = c->ctor_shape;
    else {
        sh            = jshape_root(cx->rt, proto);
        c->ctor_shape = sh;
        c->ctor_proto = proto;
        c->ctor_head  = 0;
    }
    u32 n = c->inline_hint ? c->inline_hint : 4;
    if (!c->ctor_head && s == CTOR_PROTO_SLOT)
        learn_ctor(cx->rt, c, n);
    return vcell(jo_alloc(cx, C_OBJECT, sizeof(JSObject) + n * 8, sh, n, sizeof(JSObject)));
}

/**
 * Remember how many properties a constructor adds so later objects are allocated with room.
 * @param fp (const Frame*) of the constructor
 * @param t (JSValue)
 * @return (void)
 */
static void learn_size(const Frame* fp, JSValue t) {
    u32 n     = as_obj(t)->shape->n;
    FnCode* c = v_class(fp->new_target, C_FUNCTION) ? as_fn(fp->new_target)->code : fp->code;
    if (n > MAX(c->inline_hint, 4))
        c->inline_hint = (u16)MIN(n, 32), c->ctor_head = 0;
}

/**
 * Receiver of [[Construct]]: an object for base constructors, else the TDZ marker.
 * @param f (JSFunction*)
 * @param nt (JSValue)
 * @return (JSValue)
 */
static JSValue construct_this(JSFunction* f, JSValue nt) {
    return f->code->fflags & FN_DERIVED ? JS_EMPTY : ctor_this(fn_realm(f), f, nt);
}

/**
 * Run the constructor's field initializers on obj; JS_EXCEPTION if one throws.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param ctor (JSFunction*)
 * @return (JSValue)
 */
JSValue vm_run_fields(JSContext* cx, JSValue obj, JSFunction* ctor) {
    if (!ctor->fields)
        return JS_UNDEFINED;
    return vm_run_code(cx, as_fn(ctor->fields), obj, JS_UNDEFINED, 0, NULL);
}

/**
 * Call a bytecode function from C; this_val JS_EMPTY with a new.target means construct.
 * @param cx (JSContext*)
 * @param f (JSFunction*)
 * @param this_val (JSValue)
 * @param nt (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
JSValue vm_run_code(JSContext* cx, JSFunction* f, JSValue this_val, JSValue nt, int argc,
                    const JSValue* argv) {
    JSRuntime* rt = cx->rt;
    CHECK_STACK(cx, JS_EXCEPTION);
    JSValue* top = stack_top(rt);
    if (UNLIKELY(top + argc + 16 >= rt->stack_end)) {
        jerr_stack_check(cx);
        return JS_EXCEPTION;
    }
    bool ctor = !js_is_undefined(nt) && this_val == JS_EMPTY;
    if (ctor)
        this_val = TRY(construct_this(f, nt));
    if (argc)
        memcpy(top, argv, (size_t)argc * 8);
    if (!push_frame(cx, f, top, (u32)argc, this_val, nt, FR_ENTRY | (ctor ? FR_CONSTRUCT : 0)))
        return JS_EXCEPTION;
    return enter(cx);
}

/**
 * Call a C function in its own realm; constructors without `new` throw a TypeError.
 * @param cx (JSContext*)
 * @param f (JSNativeFn*)
 * @param this_val (JSValue)
 * @param nt (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
static JSValue call_native(JSContext* cx, JSNativeFn* f, JSValue this_val, JSValue nt, int argc,
                           const JSValue* argv) {
    if (UNLIKELY(f->kind == NK_CTOR_ONLY && js_is_undefined(nt))) {
        Buf b = {0};
        if (v_str(f->inl[1]))
            jstr_to_buf(cx->rt, as_str(f->inl[1]), &b);
        jerr_type(cx, "Constructor " STR_FMT " requires 'new'", STR_ARG(buf_str(&b)));
        buf_free(&b);
        return JS_EXCEPTION;
    }
    JSCall c = {f->cx, this_val, nt, vcell(f), argc, argv, f->magic, f->data};
    return f->fn(&c);
}

/**
 * Call a function whose entry flags allow it without the special cases of push_frame.
 * @param cx (JSContext*)
 * @param f (JSFunction*)
 * @param this_val (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
static inline JSValue call_simple(JSContext* cx, JSFunction* f, JSValue this_val, int argc,
                                  const JSValue* argv) {
    JSRuntime* rt = cx->rt;
    FnCode* k     = f->code;
    JSValue* top  = stack_top(rt);
    Frame* nf     = rt->fp + 1;
    if (UNLIKELY(nf >= rt->frames_end || top + argc + k->nregs + 24 >= rt->stack_end)) {
        jerr_stack_check(cx);
        return JS_EXCEPTION;
    }
    int i = 0;
    for (; i < argc; i++)
        top[i] = argv[i];
    for (; i < (int)k->nparams; i++)
        top[i] = JS_UNDEFINED;
    *nf    = (Frame){.pc         = k->bc,
                     .regs       = top,
                     .code       = k,
                     .cx         = k->cx,
                     .fn         = f,
                     .this_val   = this_val,
                     .new_target = JS_UNDEFINED,
                     .args       = top,
                     .argc       = (u32)argc,
                     .flags      = FR_ENTRY};
    rt->fp = nf;
    return enter(cx);
}

/**
 * Call or construct the target of a bound function with the bound arguments in front.
 * @param cx (JSContext*)
 * @param b (JSBound*)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @param nt (JSValue)
 * @return (JSValue)
 */
static JSValue call_bound(JSContext* cx, JSBound* b, int argc, const JSValue* argv, JSValue nt) {
    bool ctor = !js_is_undefined(nt);
    if (ctor && nt == vcell(b))
        nt = b->target;
    JSValue this_val = ctor ? JS_UNDEFINED : b->this_val;
    if (!b->nargs)
        return vm_call(cx, b->target, this_val, argc, argv, nt);
    u32 n       = b->nargs + (u32)argc;
    ValArray* a = valarray_new(cx->rt, n);
    memcpy(a->v, b->args->v, (size_t)b->nargs * 8);
    if (argc)
        memcpy(a->v + b->nargs, argv, (size_t)argc * 8);
    return vm_call(cx, b->target, this_val, (int)n, a->v, nt);
}

/**
 * Call or, when nt is not undefined, construct any value; throws if that is not possible.
 * @param cx (JSContext*)
 * @param fv (JSValue)
 * @param this_val (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @param nt (JSValue)
 * @return (JSValue)
 */
static __attribute__((noinline)) JSValue call_any_kind(JSContext* cx, JSValue fv, JSValue this_val,
                                                       int argc, const JSValue* argv, JSValue nt) {
    bool ctor = !js_is_undefined(nt);
    if (UNLIKELY(!v_obj(fv) || !(vptr(fv)->flags & (ctor ? OF_CTOR : OF_CALLABLE))))
        return jerr_value(cx, JS_TYPE_ERROR,
                          ctor ? "%s is not a constructor" : "%s is not a function", fv);
    CHECK_STACK(cx, JS_EXCEPTION);
    JSObject* o = as_obj(fv);
    switch (o->h.cls) {
    case C_FUNCTION: {
        JSFunction* f = (JSFunction*)o;
        FnCode* k     = f->code;
        if (!k->entry)
            learn_entry(k);
        if (!ctor && k->fflags & FN_CLASS_CTOR)
            return vm_error_not_callable(cx, fv, false);
        return vm_run_code(cx, f, ctor ? JS_EMPTY : this_val, nt, argc, argv);
    }
    case C_NATIVE:
        return call_native(cx, (JSNativeFn*)o, this_val, nt, argc, argv);
    case C_BOUND:
        return call_bound(cx, (JSBound*)o, argc, argv, nt);
    default: {
        const ExoticOps* ops = js_classes[o->h.cls].ops;
        if (ctor && ops && ops->construct)
            return ops->construct(cx, o, argc, argv, nt);
        if (!ctor && ops && ops->call)
            return ops->call(cx, o, this_val, argc, argv);
        return jerr_value(cx, JS_TYPE_ERROR, "%s is not a function", fv);
    }
    }
}

/**
 * Call or, when nt is not undefined, construct any value; throws if that is not possible.
 * @param cx (JSContext*)
 * @param fv (JSValue)
 * @param this_val (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @param nt (JSValue)
 * @return (JSValue)
 */
JSValue vm_call(JSContext* cx, JSValue fv, JSValue this_val, int argc, const JSValue* argv,
                JSValue nt) {
    if (LIKELY(js_is_undefined(nt) && v_class(fv, C_FUNCTION))) {
        FnCode* k = as_fn(fv)->code;
        if (LIKELY(k->entry & EN_CALL) && (!(k->entry & EN_THIS) || v_obj(this_val))) {
            CHECK_STACK(cx, JS_EXCEPTION);
            return call_simple(cx, as_fn(fv), this_val, argc, argv);
        }
    }
    return call_any_kind(cx, fv, this_val, argc, argv, nt);
}

/**
 * Learn how a function can be entered, compiling its source first if that has not been needed yet.
 * @param cx (JSContext*)
 * @param f (JSValue)
 * @return (FnCode*) NULL when f has special cases or is no script function
 */
static FnCode* simple_code(JSContext* cx, JSValue f) {
    if (!v_class(f, C_FUNCTION))
        return NULL;
    FnCode* k = as_fn(f)->code;
    if (!k->bc && !jc_compile_lazy(cx, k)) {
        js_take_exception(cx);
        return NULL;
    }
    if (!k->entry)
        learn_entry(k);
    return k->entry & EN_CALL ? k : NULL;
}

/**
 * Recognize the usual comparators of numbers.
 * @param cx (JSContext*)
 * @param f (JSValue)
 * @return (int) 1 for (a, b) => a - b, -1 for (a, b) => b - a, else 0
 */
int vm_is_difference(JSContext* cx, JSValue f) {
    FnCode* k = simple_code(cx, f);
    if (!k || k->nparams != 2 || k->nbc < 6)
        return 0;
    const u16* p = k->bc;
    if ((p[0] & 0xFF) != OP_SUB || (p[4] & 0xFF) != OP_RET || p[1] != p[5] || p[2] + p[3] != 1)
        return 0;
    return p[2] ? -1 : 1;
}

/**
 * Prepare to call f with the same receiver and number of arguments, at most 4, again and again.
 * @param cb (JSCallback*)
 * @param cx (JSContext*)
 * @param f (JSValue)
 * @param this_val (JSValue)
 * @param argc (int)
 * @return (void)
 */
void callback_begin(JSCallback* cb, JSContext* cx, JSValue f, JSValue this_val, int argc) {
    JSRuntime* rt = cx->rt;
    cb->cx        = cx;
    cb->f         = f;
    cb->this_val  = this_val;
    cb->argc      = argc;
    cb->args      = cb->room;
    cb->simple    = false;
    FnCode* k     = simple_code(cx, f);
    JSValue* top  = stack_top(rt);
    if (!k || (k->entry & EN_THIS && !v_obj(this_val)) || rt->fp + 1 >= rt->frames_end ||
        top + argc + k->nregs + 24 >= rt->stack_end)
        return;
    cb->args   = top;
    cb->simple = true;
    cb->frame  = (Frame){.pc         = k->bc,
                         .regs       = top,
                         .code       = k,
                         .cx         = k->cx,
                         .fn         = as_fn(f),
                         .this_val   = this_val,
                         .new_target = JS_UNDEFINED,
                         .args       = top,
                         .argc       = (u32)argc,
                         .flags      = FR_ENTRY};
}

/**
 * Call the function with the arguments in cb->args; JS_EXCEPTION when it throws.
 * @param cb (JSCallback*)
 * @return (JSValue)
 */
JSValue callback_run(JSCallback* cb) {
    JSContext* cx = cb->cx;
    if (UNLIKELY(!cb->simple))
        return vm_call(cx, cb->f, cb->this_val, cb->argc, cb->args, JS_UNDEFINED);
    CHECK_STACK(cx, JS_EXCEPTION);
    for (u32 i = (u32)cb->argc, n = cb->frame.code->nparams; i < n; i++)
        cb->args[i] = JS_UNDEFINED;
    *++cx->rt->fp = cb->frame;
    return enter(cx);
}

/**
 * Call f from C and return its result, or JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param f (JSValue)
 * @param this_val (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
JSValue jv_call(JSContext* cx, JSValue f, JSValue this_val, int argc, const JSValue* argv) {
    return vm_call(cx, f, this_val, argc, argv, JS_UNDEFINED);
}

/**
 * Construct f from C with nt as new.target; JS_EXCEPTION on failure.
 * @param cx (JSContext*)
 * @param f (JSValue)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @param nt (JSValue)
 * @return (JSValue)
 */
JSValue jv_construct(JSContext* cx, JSValue f, int argc, const JSValue* argv, JSValue nt) {
    return vm_call(cx, f, JS_UNDEFINED, argc, argv, nt);
}

/**
 * Message for calling something that is not callable, quoting the source of the callee when it
 * comes from bytecode.
 * @param cx (JSContext*)
 * @param f (JSValue)
 * @param ctor (bool)
 * @return (JSValue)
 */
JSValue vm_error_not_callable(JSContext* cx, JSValue f, bool ctor) {
    if (v_class(f, C_FUNCTION) && !ctor && as_fn(f)->code->fflags & FN_CLASS_CTOR) {
        Buf b = {0};
        jstr_to_buf(cx->rt, as_str(as_fn(f)->code->name), &b);
        jerr_type(as_fn(f)->code->script->cx,
                  "Class constructor " STR_FMT " cannot be invoked without 'new'",
                  STR_ARG(buf_str(&b)));
        buf_free(&b);
        return JS_EXCEPTION;
    }
    const char* what = ctor ? "%s is not a constructor" : "%s is not a function";
    Frame* fp        = cx->rt->fp;
    if (fp > cx->rt->frames) {
        FnCode* c = fp->code;
        u32 pc    = (u32)(fp->pc - c->bc);
        char* t   = jc_render_callee(cx, c->script, jcode_offset(c, pc, !ctor),
                                     ctor ? UINT32_MAX : jcode_offset(c, pc, false));
        if (t) {
            jerr_type(cx, ctor ? "%s is not a constructor" : "%s is not a function", t);
            free(t);
            return JS_EXCEPTION;
        }
    }
    return jerr_value(cx, JS_TYPE_ERROR, what, f);
}

/**
 * "x is not iterable", naming the expression at the current instruction.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue not_iterable(JSContext* cx, JSValue v) {
    Frame* fp       = cx->rt->fp;
    u32 at          = jcode_offset(fp->code, (u32)(fp->pc - fp->code->bc), false);
    const Script* s = fp->code->script;

    char* t = at < s->len && s->src[at] == '['
                  ? NULL
                  : jc_render_callee(cx, fp->code->script, at, UINT32_MAX);
    if (!t) {
        Iter it;
        iter_open(cx, v, false, &it);
        return JS_EXCEPTION;
    }
    size_t n = strlen(t);
    if (n > 5 && !strcmp(t + n - 5, "(...)")) {
        t[n - 5] = 0;
        jerr_type(cx, "%s is not a function or its return value is not iterable", t);
    } else
        jerr_type(cx, "%s is not iterable", t);
    free(t);
    return JS_EXCEPTION;
}

static JSValue cached_get(JSContext* cx, IC* ic, JSValue v);

/**
 * Entry of the runtime-wide lookup cache for a shape and key; may hold another pair.
 * @param rt (JSRuntime*)
 * @param s (const Shape*)
 * @param k (PropKey)
 * @return (LookupEnt*)
 */
static inline LookupEnt* lookup_ent(JSRuntime* rt, const Shape* s, PropKey k) {
    u64 h = ((u64)(uintptr_t)s * LOOKUP_MUL >> 7 ^ k) * LOOKUP_MUL;
    return &rt->lookup[h >> 32 & (LOOKUP_CACHE - 1)];
}

/**
 * Complete the cache with the shape of o and share it with the runtime-wide lookup cache.
 * @param rt (JSRuntime*)
 * @param o (JSObject*)
 * @param ic (IC*)
 * @param e (LookupEnt*)
 * @return (void)
 */
static inline void remember_lookup(JSRuntime* rt, JSObject* o, IC* ic, LookupEnt* e) {
    ic->shape = o->shape;
    ic->epoch = rt->epoch;
    if ((ic->holder || ic->kind == IC_MISS) && o->shape->h.flags & SHAPE_DICT)
        o->shape->dict_seen_miss = 1;
    *e = *ic;
}

/**
 * Fill an inline cache with what is known of writing (FOR_SET) or defining its key in o.
 * @param rt (JSRuntime*)
 * @param o (const JSObject*)
 * @param ic (IC*)
 * @param use (u64)
 * @return (bool) false when nothing is known; then the cache is unchanged
 */
static inline bool recall_write(JSRuntime* rt, const JSObject* o, IC* ic, u64 use) {
    PropKey k          = ic->key;
    const LookupEnt* e = lookup_ent(rt, o->shape, k + use);
    if (e->shape != o->shape || e->key != k + use || e->epoch != rt->epoch ||
        (e->kind == IC_ADD && o->h.flags & (OF_NOEXT | OF_ISPROTO)))
        return false;
    *ic     = *e;
    ic->key = k;
    return true;
}

/**
 * Let recall_write know a cache that was just filled.
 * @param rt (JSRuntime*)
 * @param ic (IC*)
 * @param use (u64)
 * @return (void)
 */
static inline void remember_write(JSRuntime* rt, IC* ic, u64 use) {
    ic->epoch    = rt->epoch;
    LookupEnt* e = lookup_ent(rt, ic->shape, ic->key + use);
    *e           = *ic;
    e->key += use;
}

/**
 * Read a named property by a full lookup and fill the inline cache for next time.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue slow_get_field(JSContext* cx, IC* ic, JSValue v) {
    PropKey k = ic->key;
    if (!v_obj(v))
        return jv_get(cx, v, k);
    JSObject *o = as_obj(v), *h = o;
    JSRuntime* rt = cx->rt;
    LookupEnt* e  = lookup_ent(rt, o->shape, k);
    if (e->shape == o->shape && e->key == k && e->epoch == rt->epoch) {
        *ic = *e;
        switch (ic->kind) {
        case IC_OWN:
            if (o->slots[ic->slot])
                return o->slots[ic->slot];
            break;
        case IC_PROTO:
            return ic->holder->slots[ic->slot];
        default:
            return cached_get(cx, ic, v);
        }
    }
    for (int depth = 0; depth < 64; depth++) {
        u64 ix;
        if ((h->h.flags & OF_EXOTIC && !(h->h.cls == C_TYPEDARRAY && !jt_key(cx, k, &ix))) ||
            (h->h.cls == C_ARRAY && k == AK(length)))
            break;
        u32 a;
        i32 s = jshape_find(h->shape, k, &a);
        if (s >= 0) {
            if (!h->slots[s] || (u32)s >= IC_SLOTS)
                break;
            ic->slot   = (u32)s;
            ic->holder = h == o ? NULL : h;
            ic->kind   = a & PA_ACC ? IC_GETTER : h == o ? IC_OWN : IC_PROTO;
            remember_lookup(rt, o, ic, e);
            if (!(a & PA_ACC))
                return h->slots[s];
            JSValue g = as_acc(h->slots[s])->get;
            return js_is_undefined(g) ? JS_UNDEFINED : jv_call(cx, g, v, 0, NULL);
        }
        JSValue p = h->shape->proto;
        if (!v_obj(p)) {
            ic->holder = NULL;
            ic->kind   = IC_MISS;
            remember_lookup(rt, o, ic, e);
            return JS_UNDEFINED;
        }
        h = as_obj(p);
    }
    return jo_get(cx, o, k, v);
}

/**
 * Cached kinds other than IC_OWN.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue cached_get(JSContext* cx, IC* ic, JSValue v) {
    JSObject* o = as_obj(v);
    if (ic->kind == IC_NONE || (ic->epoch != cx->rt->epoch && (ic->holder || ic->kind == IC_MISS)))
        return slow_get_field(cx, ic, v);
    switch (ic->kind) {
    case IC_MISS:
        return JS_UNDEFINED;
    case IC_GETTER: {
        JSValue acc = (ic->holder ? ic->holder : o)->slots[ic->slot];
        JSValue g   = as_acc(acc)->get;
        if (o->h.cls == C_TYPEDARRAY && v_class(g, C_NATIVE) &&
            as_native(g)->fn == jt_length_getter)
            return jv_i64((i64)jt_len((JSTyped*)o));
        if (LIKELY(v_class(g, C_NATIVE)) && as_native(g)->kind != NK_CTOR_ONLY) {
            JSNativeFn* n = as_native(g);
            CHECK_STACK(cx, JS_EXCEPTION);
            JSCall c = {n->cx, v, JS_UNDEFINED, g, 0, NULL, n->magic, n->data};
            return n->fn(&c);
        }
        return js_is_undefined(g) ? JS_UNDEFINED : jv_call(cx, g, v, 0, NULL);
    }
    default:
        return slow_get_field(cx, ic, v);
    }
}

/**
 * Method lookup on primitives: caches by the prototype object's own shape.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue get_field_prim(JSContext* cx, IC* ic, JSValue v) {
    if (is_str(v) && v_obj(cx->in[I_StringPrototype])) {
        JSObject* p = as_obj(cx->in[I_StringPrototype]);
        if (ic->shape == p->shape && ic->kind == IC_OWN && p->slots[ic->slot])
            return p->slots[ic->slot];
        u32 a;
        i32 s = jshape_find(p->shape, ic->key, &a);
        if (s >= 0 && (u32)s < IC_SLOTS && !(a & PA_ACC) && ic->key != AK(length)) {
            ic->shape  = p->shape;
            ic->slot   = (u32)s;
            ic->holder = NULL;
            ic->kind   = IC_OWN;
        }
    }
    return jv_get(cx, v, ic->key);
}

/**
 * Read a named property through the inline cache.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static __attribute__((noinline)) JSValue get_field(JSContext* cx, IC* ic, JSValue v) {
    if (v_obj(v)) {
        JSObject* o = as_obj(v);
        if (o->shape != ic->shape)
            return slow_get_field(cx, ic, v);
        if (ic->kind == IC_OWN && o->slots[ic->slot])
            return o->slots[ic->slot];
        if (ic->kind == IC_PROTO && ic->epoch == cx->rt->epoch)
            return ic->holder->slots[ic->slot];
        return cached_get(cx, ic, v);
    }
    return js_is_cell(v) ? get_field_prim(cx, ic, v) : jv_get(cx, v, ic->key);
}

/**
 * Number of property slots the object has room for.
 * @param o (const JSObject*)
 * @return (u32)
 */
static inline u32 slot_cap(const JSObject* o) {
    return o->h.flags & OF_INLINE ? o->h.inline_cap : o->slots ? VALARRAY_OF(o->slots)->h.aux : 0;
}

/**
 * Append the property that a cached shape transition adds, growing the slots if needed.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param ic (IC*)
 * @param val (JSValue)
 * @return (void)
 */
static inline void add_slot(JSContext* cx, JSObject* o, IC* ic, JSValue val) {
    u32 n       = ic->shape->n;
    Shape* next = ic->next;
    if (UNLIKELY(n >= slot_cap(o)))
        jo_reserve_slots(cx, o, n + 1);
    o->shape    = next;
    o->slots[n] = val;
}

/**
 * Write a named property as a cache of the object's shape and the current epoch says.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param o (JSObject*)
 * @param val (JSValue)
 * @param strict (bool)
 * @return (int) -1 if an exception is pending
 */
static inline int cached_put(JSContext* cx, IC* ic, JSObject* o, JSValue val, bool strict) {
    if (ic->kind == IC_ADD)
        add_slot(cx, o, ic, val);
    else if (ic->kind == IC_SETTER) {
        JSValue f = as_acc((ic->holder ? ic->holder : o)->slots[ic->slot])->set;
        if (UNLIKELY(js_is_undefined(f)))
            return jv_set(cx, vcell(o), ic->key, val, strict);
        return jv_call(cx, f, vcell(o), 1, &val) == JS_EXCEPTION ? -1 : 1;
    } else
        o->slots[ic->slot] = val;
    return 1;
}

/**
 * Find the setter that writing a missing or accessor property of o calls, for the cache.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param ic (IC*)
 * @return (bool)
 */
static bool find_setter(JSContext* cx, JSObject* o, IC* ic) {
    JSObject* h = o;
    for (int depth = 0; depth < 64; depth++) {
        u32 a;
        i32 s = jshape_find(h->shape, ic->key, &a);
        if (h->h.flags & OF_EXOTIC || (h->h.cls == C_ARRAY && ic->key == AK(length)) ||
            (s >= 0 && (!(a & PA_ACC) || (u32)s >= IC_SLOTS)))
            return false;
        if (s >= 0) {
            if (!h->slots[s] || js_is_undefined(as_acc(h->slots[s])->set))
                return false;
            ic->shape  = o->shape;
            ic->slot   = (u32)s;
            ic->holder = h == o ? NULL : h;
            ic->kind   = IC_SETTER;
            return true;
        }
        if (!v_obj(h->shape->proto))
            return false;
        h = as_obj(h->shape->proto);
    }
    return false;
}

/**
 * Write a named property and fill the inline cache; -1 if an exception is pending.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param v (JSValue)
 * @param val (JSValue)
 * @param strict (bool)
 * @return (int)
 */
static int slow_put_field(JSContext* cx, IC* ic, JSValue v, JSValue val, bool strict) {
    PropKey k     = ic->key;
    JSRuntime* rt = cx->rt;
    if (!v_obj(v) || vptr(v)->flags & (OF_EXOTIC | OF_NOEXT) ||
        (vptr(v)->cls == C_ARRAY && k == AK(length)))
        return jv_set(cx, v, k, val, strict);
    JSObject* o = as_obj(v);
    if (recall_write(rt, o, ic, FOR_SET))
        return cached_put(cx, ic, o, val, strict);
    u32 a;
    i32 s = jshape_find(o->shape, k, &a);
    if (s >= 0 && a & PA_W && !(a & PA_ACC) && (u32)s < IC_SLOTS) {
        ic->shape  = o->shape;
        ic->slot   = (u32)s;
        ic->holder = NULL;
        ic->kind   = IC_OWN;
        remember_write(rt, ic, FOR_SET);
        o->slots[s] = val;
        return 1;
    }
    if (o->shape->h.flags & SHAPE_DICT || o->h.flags & OF_ISPROTO)
        return jv_set(cx, v, k, val, strict);
    if (find_setter(cx, o, ic)) {
        remember_write(rt, ic, FOR_SET);
        return cached_put(cx, ic, o, val, strict);
    }
    Shape* old = o->shape;
    int r      = jv_set(cx, v, k, val, strict);
    if (r > 0 && o->shape->parent == old && o->shape->last == PROP_MAKE(k, PA_WEC)) {
        for (JSValue p = old->proto; v_obj(p); p = jo_proto(as_obj(p)))
            if (vptr(p)->flags & OF_EXOTIC)
                return r;
        ic->shape = old;
        ic->next  = o->shape;
        ic->kind  = IC_ADD;
        remember_write(rt, ic, FOR_SET);
    }
    return r;
}

/**
 * Write a named property through the inline cache; -1 if an exception is pending.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param v (JSValue)
 * @param val (JSValue)
 * @param strict (bool)
 * @return (int)
 */
static __attribute__((noinline)) int put_field(JSContext* cx, IC* ic, JSValue v, JSValue val,
                                               bool strict) {
    if (v_obj(v) && as_obj(v)->shape == ic->shape) {
        JSObject* o = as_obj(v);
        if (ic->kind == IC_OWN || (ic->kind == IC_SETTER && ic->epoch == cx->rt->epoch) ||
            (ic->kind == IC_ADD && ic->epoch == cx->rt->epoch &&
             !(o->h.flags & (OF_NOEXT | OF_ISPROTO))))
            return cached_put(cx, ic, o, val, strict);
    }
    return slow_put_field(cx, ic, v, val, strict);
}

/**
 * Define a property of an object literal and cache the shape transition.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param o (JSObject*)
 * @param val (JSValue)
 * @return (bool)
 */
static bool init_field(JSContext* cx, IC* ic, JSObject* o, JSValue val) {
    u32 a;
    i32 s = jshape_find(o->shape, ic->key, &a);
    if (s < 0 && !(o->shape->h.flags & SHAPE_DICT) && o->shape->n < 256) {
        Shape* next = jshape_add(cx->rt, o->shape, ic->key, PA_WEC);
        ic->shape   = o->shape;
        ic->next    = next;
        ic->kind    = IC_ADD;
        add_slot(cx, o, ic, val);
        return true;
    }
    if (s >= 0 && a == PA_WEC && !(o->h.flags & (OF_EXOTIC | OF_ISPROTO))) {
        o->slots[s] = val;
        return true;
    }
    return jo_create_data(cx, o, ic->key, val);
}

/**
 * Read `o[k]` when the interpreter's fast paths did not apply.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param k (JSValue)
 * @return (JSValue)
 */
static JSValue get_elem(JSContext* cx, JSValue o, JSValue k) {
    if (js_is_nullish(o)) {
        PropKey pk = v_obj(k) ? 0 : k;
        if (pk && !jv_to_key(cx, k, &pk))
            return JS_EXCEPTION;
        return pk ? jv_get(cx, o, pk)
                  : jerr_value(cx, JS_TYPE_ERROR,
                               js_is_null(o) ? "Cannot read properties of null (reading '%s')"
                                             : "Cannot read properties of undefined (reading '%s')",
                               k);
    }
    if (is_str(o) && js_is_int(k)) {
        JSString* s = as_str(o);
        u32 i       = (u32)js_as_int(k);
        if (i < jstr_len(s)) {
            jstr_flat(cx->rt, s);
            return jstr_char(cx->rt, jstr_at(s, i));
        }
    }
    PropKey pk;
    if (v_obj(o) && is_str(k) && as_str(k)->h.flags & SF_ATOM &&
        !(as_obj(o)->shape->h.flags & SHAPE_DICT))
        return slow_get_field(cx, &(IC){.key = k}, o);
    if (!jv_to_key(cx, k, &pk))
        return JS_EXCEPTION;
    return jv_get(cx, o, pk);
}

/**
 * Write `o[k] = v` when the fast paths did not apply; -1 if an exception is pending.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param k (JSValue)
 * @param v (JSValue)
 * @param strict (bool)
 * @return (int)
 */
static int put_elem(JSContext* cx, JSValue o, JSValue k, JSValue v, bool strict) {
    if (js_is_nullish(o)) {
        PropKey pk = v_obj(k) ? 0 : k;
        if (pk && !jv_to_key(cx, k, &pk))
            return -1;
        if (pk)
            return jv_set(cx, o, pk, v, strict);
        jerr_value(cx, JS_TYPE_ERROR,
                   js_is_null(o) ? "Cannot set properties of null (setting '%s')"
                                 : "Cannot set properties of undefined (setting '%s')",
                   k);
        return -1;
    }
    PropKey pk;
    if (!jv_to_key(cx, k, &pk))
        return -1;
    if (v_obj(o) && key_is_index(pk)) {
        JSObject* a = as_obj(o);
        if (a->h.cls == C_ARRAY && (u32)pk == a->nelems &&
            !(a->h.flags & (OF_SPARSE | OF_NOEXT | OF_ISPROTO)) && !a->h.flags2 &&
            a->nelems == a->len) {
            JSObject *p = v_obj(jo_proto(a)) ? as_obj(jo_proto(a)) : NULL,
                     *q = p && v_obj(jo_proto(p)) ? as_obj(jo_proto(p)) : NULL;
            if (p && q && !p->elems && !q->elems &&
                vcell(q) == fn_realm(cx->rt->fp->fn)->in[I_ObjectPrototype] &&
                !(p->h.flags & OF_EXOTIC)) {
                jo_array_push(cx, a, v);
                return 1;
            }
        }
    }
    return jv_set(cx, o, pk, v, strict);
}

/**
 * Binding of a top-level let, const or class of the realm's scripts; NULL if undeclared.
 * @param cx (JSContext*)
 * @param k (PropKey)
 * @return (Box*)
 */
static Box* lex_box(JSContext* cx, PropKey k) {
    return cx->lex && cx->lex->n ? (Box*)vptr(hash_get(cx->rt, cx->lex, k)) : NULL;
}

/**
 * May the global's own properties be read directly? Yes unless a host hook comes before them.
 * @param cx (JSContext*)
 * @param g (JSObject*)
 * @return (bool)
 */
static bool own_first(JSContext* cx, JSObject* g) {
    return !(g->h.flags & OF_EXOTIC) ||
           (g->h.cls == C_HOST && cx->rt->classes[((JSHostObj*)g)->class_id - 1]->named_after_own);
}

/**
 * Read a global variable and fill the cache; undeclared names throw except for typeof.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param is_typeof (bool)
 * @return (JSValue)
 */
static JSValue get_global(JSContext* cx, IC* ic, bool is_typeof) {
    PropKey k = ic->key;
    if (ic->kind == IC_GETTER && ic->shape == cx->global->shape && ic->epoch == cx->rt->epoch) {
        JSValue g = as_acc(cx->global->slots[ic->slot])->get;
        return js_is_undefined(g) ? JS_UNDEFINED : jv_call(cx, g, cx->global_this, 0, NULL);
    }
    Box* b = lex_box(cx, k);
    if (b) {
        if (!b->v)
            return jerr_key(cx, JS_REFERENCE_ERROR, "Cannot access '%s' before initialization", k);
        ic->kind  = IC_BOX;
        ic->shape = NULL;
        ic->box   = b;
        return b->v;
    }
    JSObject* g = cx->global;
    u32 a;
    i32 s = !own_first(cx, g) ? -1 : jshape_find(g->shape, k, &a);
    if (s >= 0 && (u32)s < IC_SLOTS && g->slots[s]) {
        ic->kind   = a & PA_ACC ? IC_GETTER : IC_OWN;
        ic->shape  = g->shape;
        ic->holder = NULL;
        ic->slot   = (u32)s;
        ic->epoch  = cx->rt->epoch;
        if (!(a & PA_ACC))
            return g->slots[s];
    }
    int h = jo_has(cx, g, k);
    if (h < 0)
        return JS_EXCEPTION;
    if (!h)
        return is_typeof ? JS_UNDEFINED : jerr_key(cx, JS_REFERENCE_ERROR, "%s is not defined", k);
    return jo_get(cx, g, k, vcell(g));
}

/**
 * Assign a global variable and fill the cache; false if an exception is pending.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param v (JSValue)
 * @param strict (bool)
 * @return (bool)
 */
static bool put_global(JSContext* cx, IC* ic, JSValue v, bool strict) {
    PropKey k = ic->key;
    Box* b    = lex_box(cx, k);
    if (b) {
        if (!b->v) {
            jerr_key(cx, JS_REFERENCE_ERROR, "Cannot access '%s' before initialization", k);
            return false;
        }
        if (b->h.flags & 1) {
            jerr_type(cx, "Assignment to constant variable.");
            return false;
        }
        ic->kind  = IC_BOX;
        ic->shape = NULL;
        ic->box   = b;
        b->v      = v;
        return true;
    }
    JSObject* g = cx->global;
    u32 a;
    i32 s = !own_first(cx, g) ? -1 : jshape_find(g->shape, k, &a);
    if (s >= 0 && (u32)s < IC_SLOTS && a & PA_W && !(a & PA_ACC)) {
        ic->kind    = IC_OWN;
        ic->shape   = g->shape;
        ic->holder  = NULL;
        ic->slot    = (u32)s;
        ic->epoch   = cx->rt->epoch;
        g->slots[s] = v;
        return true;
    }
    if (strict) {
        int h = jo_has(cx, g, k);
        if (h < 0)
            return false;
        if (!h) {
            jerr_key(cx, JS_REFERENCE_ERROR, "%s is not defined", k);
            return false;
        }
    }
    return jv_set(cx, vcell(g), k, v, strict) >= 0;
}

/**
 * Slot of a private name on the value itself, -1 if it has none.
 * @param o (JSValue)
 * @param key (JSValue)
 * @param a (u32*)
 * @return (i32)
 */
static i32 priv_find(JSValue o, JSValue key, u32* a) {
    return v_obj(o) ? jshape_find(as_obj(o)->shape, key, a) : -1;
}

/**
 * Tell whether the cache knows the slot of a private name in this object.
 * @param ic (const IC*)
 * @param o (JSValue)
 * @param key (JSValue)
 * @return (bool)
 */
static inline bool priv_hit(const IC* ic, JSValue o, JSValue key) {
    return v_obj(o) && as_obj(o)->shape == ic->shape && ic->key == key && ic->kind == IC_OWN;
}

/**
 * Remember the slot of a private field.
 * @param ic (IC*)
 * @param o (JSValue)
 * @param key (JSValue)
 * @param slot (u32)
 * @return (void)
 */
static void priv_learn(IC* ic, JSValue o, JSValue key, u32 slot) {
    if (slot >= IC_SLOTS)
        return;
    ic->key    = key;
    ic->shape  = as_obj(o)->shape;
    ic->holder = NULL;
    ic->slot   = slot;
    ic->kind   = IC_OWN;
}

/**
 * Read `o.#key`, calling a private getter; a missing name throws a TypeError.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param o (JSValue)
 * @param key (JSValue)
 * @return (JSValue)
 */
static JSValue get_priv(JSContext* cx, IC* ic, JSValue o, JSValue key) {
    if (LIKELY(priv_hit(ic, o, key)))
        return as_obj(o)->slots[ic->slot];
    u32 a;
    i32 s = priv_find(o, key, &a);
    if (s < 0)
        return jerr_key(
            cx, JS_TYPE_ERROR,
            "Cannot read private member %s from an object whose class did not declare it", key);
    JSValue v = as_obj(o)->slots[s];
    if (!(a & PA_ACC)) {
        priv_learn(ic, o, key, (u32)s);
        return v;
    }
    if (js_is_undefined(as_acc(v)->get))
        return jerr_key(cx, JS_TYPE_ERROR, "'%s' was defined without a getter", key);
    return jv_call(cx, as_acc(v)->get, o, 0, NULL);
}

/**
 * Write `o.#key`, calling a private setter; false if an exception is pending.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param o (JSValue)
 * @param key (JSValue)
 * @param val (JSValue)
 * @return (bool)
 */
static bool put_priv(JSContext* cx, IC* ic, JSValue o, JSValue key, JSValue val) {
    if (LIKELY(priv_hit(ic, o, key))) {
        as_obj(o)->slots[ic->slot] = val;
        return true;
    }
    u32 a;
    i32 s = priv_find(o, key, &a);
    if (s < 0) {
        jerr_key(cx, JS_TYPE_ERROR,
                 "Cannot write private member %s to an object whose class did not declare it", key);
        return false;
    }
    if (a & PA_ACC) {
        JSValue f = as_acc(as_obj(o)->slots[s])->set;
        if (js_is_undefined(f)) {
            jerr_key(cx, JS_TYPE_ERROR, "'%s' was defined without a setter", key);
            return false;
        }
        return jv_call(cx, f, o, 1, &val) != JS_EXCEPTION;
    }
    if (!(a & PA_W)) {
        jerr_key(cx, JS_TYPE_ERROR, "Private method '%s' is not writable", key);
        return false;
    }
    priv_learn(ic, o, key, (u32)s);
    as_obj(o)->slots[s] = val;
    return true;
}

/**
 * Install a field, private method or accessor half; false if that throws.
 * @param cx (JSContext*)
 * @param ov (JSValue)
 * @param key (JSValue)
 * @param val (JSValue)
 * @param kind (int)
 * @return (bool)
 */
static bool def_priv(JSContext* cx, JSValue ov, JSValue key, JSValue val, int kind) {
    JSObject* o = as_obj(ov);
    if (kind == PV_PUBLIC)
        return jo_create_data(cx, o, key, val);
    u32 a;
    i32 s = jshape_find(o->shape, key, &a);
    if (kind == PV_GET || kind == PV_SET) {
        Accessor* acc;
        if (s >= 0) {
            acc           = as_acc(o->slots[s]);
            JSValue* slot = kind == PV_GET ? &acc->get : &acc->set;
            if (a & PA_ACC && js_is_undefined(*slot)) {
                *slot = val;
                return true;
            }
        } else if (!(o->h.flags & OF_NOEXT)) {
            acc      = gc_alloc(cx->rt, sizeof(Accessor), T_ACCESSOR);
            acc->get = kind == PV_GET ? val : JS_UNDEFINED;
            acc->set = kind == PV_SET ? val : JS_UNDEFINED;
            jo_add(cx, o, key, vcell(acc), PA_ACC);
            return true;
        }
    } else if (s < 0 && !(o->h.flags & OF_NOEXT)) {
        jo_add(cx, o, key, val, kind == PV_FIELD ? PA_W : 0);
        return true;
    }
    if (s < 0)
        jerr_key(cx, JS_TYPE_ERROR, "Cannot define private member %s, object is not extensible",
                 key);
    else
        jerr_key(cx, JS_TYPE_ERROR, "Cannot initialize %s twice on the same object", key);
    return false;
}

/**
 * Install a field through a cache of the shape that comes next; false if that throws.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param o (JSValue)
 * @param key (JSValue)
 * @param val (JSValue)
 * @param kind (int) PV_FIELD or PV_PUBLIC
 * @return (bool)
 */
static bool def_priv_field(JSContext* cx, IC* ic, JSValue o, JSValue key, JSValue val, int kind) {
    JSObject* obj = as_obj(o);
    Shape* old    = obj->shape;
    if (old == ic->shape && ic->key == key && ic->kind == IC_ADD &&
        !(obj->h.flags & (OF_NOEXT | OF_ISPROTO))) {
        ic->epoch = cx->rt->epoch;
        add_slot(cx, obj, ic, val);
        return true;
    }
    *ic = (IC){.key = key, .shape = IC_DEAD};
    if (recall_write(cx->rt, obj, ic, FOR_DEFINE)) {
        add_slot(cx, obj, ic, val);
        return true;
    }
    if (!def_priv(cx, o, key, val, kind))
        return false;
    if (obj->shape->parent == old &&
        obj->shape->last == PROP_MAKE(key, kind == PV_FIELD ? PA_W : PA_WEC)) {
        ic->shape = old;
        ic->next  = obj->shape;
        ic->kind  = IC_ADD;
        remember_write(cx->rt, ic, FOR_DEFINE);
    }
    return true;
}

/**
 * Perform SetFunctionName with an optional prefix such as "get"; false on exception.
 * @param cx (JSContext*)
 * @param f (JSObject*)
 * @param k (PropKey)
 * @param prefix (const char*)
 * @return (bool)
 */
bool jfn_set_name(JSContext* cx, JSObject* f, PropKey k, const char* prefix) {
    JSValue name = k;
    if (key_is_index(k))
        name = key_to_value(cx->rt, k);
    else if (key_is_symbol(k)) {
        JSValue d = as_sym(k)->desc;
        if (js_is_undefined(d))
            name = AK(empty);
        else if (as_sym(k)->kind == SYM_PRIVATE)
            name = d;
        else {
            name = jstr_concat(cx, as_str(CSTR("[")), as_str(d));
            if (name != JS_EXCEPTION)
                name = jstr_concat(cx, as_str(name), as_str(CSTR("]")));
            if (name == JS_EXCEPTION)
                return false;
        }
    }
    if (prefix)
        name = jstr_concat(cx, as_str(CSTR(prefix)), as_str(name));
    if (name == JS_EXCEPTION)
        return false;
    if (f->h.cls == C_FUNCTION && !jstr_len(as_str(((JSFunction*)f)->code->name)))
        ((JSFunction*)f)->code->name = vcell(jstr_flat(cx->rt, as_str(name)));
    u32 a;
    i32 s = jshape_find(f->shape, AK(name), &a);
    if (s >= 0 && !(a & PA_ACC)) {
        f->slots[s] = name;
        return true;
    }
    return jo_define(cx, f, AK(name), &PD_DATA(name, PA_C)) >= 0;
}

/**
 * Define a method or accessor on its home object according to the MD_ flags in x.
 * @param cx (JSContext*)
 * @param home (JSValue)
 * @param key (JSValue)
 * @param fn (JSValue)
 * @param x (int)
 * @return (bool)
 */
static bool define_method(JSContext* cx, JSValue home, JSValue key, JSValue fn, int x) {
    PropKey k;
    if (!jv_to_key(cx, key, &k))
        return false;
    JSFunction* f = as_fn(fn);
    f->home       = as_obj(home);
    if (x & MD_NAME && (x & (MD_GET | MD_SET) || key_is_index(k) || f->inl[1] != k) &&
        !jfn_set_name(cx, &f->o, k,
                      x & MD_GET   ? "get "
                      : x & MD_SET ? "set "
                                   : NULL))
        return false;
    u32 attrs  = PA_C | (x & MD_ENUM ? PA_E : 0);
    PropDesc d = {.value = fn,
                  .get   = JS_UNDEFINED,
                  .set   = JS_UNDEFINED,
                  .flags = (u16)(attrs | PA_W | PD_HAS_E | PD_HAS_C | PD_HAS_VALUE | PD_HAS_W)};
    if (x & (MD_GET | MD_SET)) {
        d = (PropDesc){.value = JS_UNDEFINED,
                       .get   = JS_UNDEFINED,
                       .set   = JS_UNDEFINED,
                       .flags = (u16)(attrs | PA_ACC | PD_HAS_E | PD_HAS_C)};
        if (x & MD_GET) {
            d.get = fn;
            d.flags |= PD_HAS_GET;
        } else {
            d.set = fn;
            d.flags |= PD_HAS_SET;
        }
    }
    return jo_define_or_throw(cx, as_obj(home), k, &d);
}

/**
 * Replace heritage and name in r[0..1] by the class's constructor and prototype.
 * @param cx (JSContext*)
 * @param r (JSValue*)
 * @param code (FnCode*)
 * @param env (Env*)
 * @return (bool)
 */
static bool new_class(JSContext* cx, JSValue* r, FnCode* code, Env* env) {
    JSValue heritage = r[0], name = r[1], proto_parent = cx->in[I_ObjectPrototype],
            ctor_parent = cx->in[I_FunctionPrototype];
    if (heritage) {
        if (js_is_null(heritage))
            proto_parent = JS_NULL;
        else {
            if (!jv_is_ctor(heritage)) {
                jerr_value(cx, JS_TYPE_ERROR, "Class extends value %s is not a constructor or null",
                           heritage);
                return false;
            }
            proto_parent = jo_get(cx, as_obj(heritage), AK(prototype), heritage);
            if (proto_parent == JS_EXCEPTION)
                return false;
            if (!v_obj(proto_parent) && !js_is_null(proto_parent)) {
                jerr_value(cx, JS_TYPE_ERROR,
                           "Class extends value does not have valid prototype property %s",
                           proto_parent);
                return false;
            }
            ctor_parent = heritage;
        }
    }
    JSObject* proto = jo_new(cx, proto_parent);
    r[1]            = vcell(proto);
    Shape* sh       = jshape_add(cx->rt, jshape_root(cx->rt, ctor_parent), AK(length), PA_C);
    sh              = jshape_add(cx->rt, jshape_add(cx->rt, sh, AK(name), PA_C), AK(prototype), 0);
    JSFunction* f =
        (JSFunction*)jo_alloc(cx, C_FUNCTION, sizeof(JSFunction), sh, 3, offsetof(JSFunction, inl));
    f->o.h.flags |= OF_CALLABLE | OF_CTOR;
    f->code   = code;
    f->env    = env;
    f->home   = proto;
    f->inl[0] = js_int(code->length);
    f->inl[1] = code->name;
    f->inl[2] = vcell(proto);
    r[0]      = vcell(f);
    if (name && !jfn_set_name(cx, &f->o, name, NULL))
        return false;
    jo_add(cx, proto, AK(constructor), vcell(f), PA_WC);
    return true;
}

/**
 * Create the arguments object; map ties sloppy parameters to slots of env.
 * @param cx (JSContext*)
 * @param args (const JSValue*)
 * @param argc (u32)
 * @param callee (JSFunction*)
 * @param sloppy (bool)
 * @param env (Env*)
 * @param map (ValArray*)
 * @return (JSValue)
 */
JSValue vm_make_arguments(JSContext* cx, const JSValue* args, u32 argc, JSFunction* callee,
                          bool sloppy, Env* env, ValArray* map) {
    bool mapped = false;
    if (map)
        for (u32 i = 0; i < map->h.aux && i < argc; i++)
            mapped |= map->v[i] != 0;
    JSBoxObj* o;
    if (sloppy && !mapped) {
        o             = (JSBoxObj*)jo_alloc(cx, C_ARGUMENTS, sizeof(JSBoxObj) + 24, cx->sh_args, 3,
                                            sizeof(JSBoxObj));
        o->o.slots[2] = vcell(callee);
    } else {
        o = (JSBoxObj*)jo_new_class(cx, sloppy ? C_MAPPED_ARGS : C_ARGUMENTS, sizeof(JSBoxObj),
                                    cx->in[I_ObjectPrototype]);
        jo_add(cx, &o->o, AK(length), JS_UNDEFINED, PA_WC);
        jo_add(cx, &o->o, cx->rt->atoms[SYM_iterator], JS_UNDEFINED, PA_WC);
        if (sloppy)
            jo_add(cx, &o->o, AK(callee), vcell(callee), PA_WC);
        else {
            Accessor* t = gc_alloc(cx->rt, sizeof(Accessor), T_ACCESSOR);
            t->get = t->set = cx->in[I_ThrowTypeError];
            jo_add(cx, &o->o, AK(callee), vcell(t), PA_ACC);
        }
    }
    o->o.slots[0] = js_int((i32)argc);
    o->o.slots[1] = cx->in[I_ArrayProto_values];
    if (argc) {
        ValArray* a = valarray_new(cx->rt, argc);
        memcpy(a->v, args, (size_t)argc * 8);
        o->o.elems  = a->v;
        o->o.nelems = argc;
    }
    if (mapped) {
        ValArray* m = valarray_new(cx->rt, MIN(map->h.aux, argc));
        memcpy(m->v, map->v, (size_t)m->h.aux * 8);
        o->v2 = vcell(m);
        o->v  = vcell(env);
    }
    return vcell(o);
}

/**
 * Compile a regular expression into a new RegExp; throws a SyntaxError if invalid.
 * @param cx (JSContext*)
 * @param source (JSValue)
 * @param flags (JSValue)
 * @return (JSValue)
 */
JSValue vm_regexp_literal(JSContext* cx, JSValue source, JSValue flags) {
    static const char names[] = "gimsuydv";
    static const u8 bits[]    = {RE_GLOBAL,  RE_ICASE,  RE_MULTILINE, RE_DOTALL,
                                 RE_UNICODE, RE_STICKY, RE_INDICES,   RE_SETS};
    JSString *fs = jstr_flat(cx->rt, as_str(flags)), *ps = jstr_flat(cx->rt, as_str(source));
    int fl   = 0;
    bool bad = false;
    for (u32 i = 0; i < jstr_len(fs); i++) {
        u32 c         = jstr_at(fs, i);
        const char* p = c && c < 128 ? strchr(names, (int)c) : NULL;
        int bit       = p ? bits[p - names] : 0;
        if (!bit || fl & bit)
            bad = true;
        fl |= bit;
    }
    if (bad || ((fl & RE_UNICODE) && (fl & RE_SETS))) {
        Buf f = {0};
        jstr_to_buf(cx->rt, fs, &f);
        js_throw_error(cx, JS_SYNTAX_ERROR,
                       "Invalid flags supplied to RegExp constructor '" STR_FMT "'",
                       STR_ARG(buf_str(&f)));
        buf_free(&f);
        return JS_EXCEPTION;
    }
    u16* tofree     = NULL;
    const char* err = NULL;
    const u16* w    = jstr_u16(cx->rt, ps, &tofree);
    Regexp* re      = re_compile(w, jstr_len(ps), fl, &err);
    free(tofree);
    if (!re) {
        Buf b = {0}, f = {0};
        jstr_to_buf(cx->rt, ps, &b);
        jstr_to_buf(cx->rt, fs, &f);
        js_throw_error(cx, JS_SYNTAX_ERROR,
                       "Invalid regular expression: /" STR_FMT "/" STR_FMT ": %s",
                       STR_ARG(buf_str(&b)), STR_ARG(buf_str(&f)), err ? err : "Invalid pattern");
        buf_free(&b);
        buf_free(&f);
        return JS_EXCEPTION;
    }
    Shape* sh =
        jshape_add(cx->rt, jshape_root(cx->rt, cx->in[I_RegExpPrototype]), AK(lastIndex), PA_W);
    JSRegExp* r =
        (JSRegExp*)jo_alloc(cx, C_REGEXP, sizeof(JSRegExp), sh, 1, offsetof(JSRegExp, inl));
    r->re       = re;
    r->re_flags = fl;
    r->source   = source;
    r->flags    = flags;
    r->cx       = cx;
    r->inl[0]   = js_int(0);
    return vcell(r);
}

/**
 * Create a RegExp that shares the compiled program of tmpl and starts at index 0.
 * @param cx (JSContext*)
 * @param tmpl (JSValue)
 * @param proto (JSValue)
 * @return (JSValue)
 */
JSValue vm_regexp_clone(JSContext* cx, JSValue tmpl, JSValue proto) {
    JSRegExp* a = as_regexp(tmpl);
    Shape* sh   = jshape_add(cx->rt, jshape_root(cx->rt, proto), AK(lastIndex), PA_W);
    JSRegExp* r =
        (JSRegExp*)jo_alloc(cx, C_REGEXP, sizeof(JSRegExp), sh, 1, offsetof(JSRegExp, inl));
    r->re       = a->re;
    r->re_flags = a->re_flags;
    r->source   = a->source;
    r->flags    = a->flags;
    r->cx       = cx;
    r->owner    = tmpl;
    r->inl[0]   = js_int(0);
    return vcell(r);
}

/**
 * Evaluate a regular expression literal, compiling it on first use only.
 * @param cx (JSContext*)
 * @param c (FnCode*)
 * @param k (u32)
 * @return (JSValue)
 */
static JSValue regexp_literal(JSContext* cx, FnCode* c, u32 k) {
    if (!c->consts[k])
        c->consts[k] = TRY(vm_regexp_literal(cx, c->consts[k + 1], c->consts[k + 2]));
    return vm_regexp_clone(cx, c->consts[k], cx->in[I_RegExpPrototype]);
}

/**
 * Return the frozen strings array of a tagged template, created on first use.
 * @param cx (JSContext*)
 * @param c (FnCode*)
 * @param k (u32)
 * @return (JSValue)
 */
static JSValue template_object(JSContext* cx, FnCode* c, u32 k) {
    if (c->consts[k + 1])
        return c->consts[k + 1];
    ValArray* parts = (ValArray*)vptr(c->consts[k]);
    u32 n           = parts->h.aux / 2;
    JSObject *t = jo_new_array(cx, n), *raw = jo_new_array(cx, n);
    for (u32 i = 0; i < n; i++) {
        jo_array_push(cx, t, parts->v[i]);
        jo_array_push(cx, raw, parts->v[n + i]);
    }
    jo_set_integrity(cx, raw, true);
    jo_add(cx, t, AK(raw), vcell(raw), 0);
    jo_set_integrity(cx, t, true);
    return c->consts[k + 1] = vcell(t);
}

/**
 * Tell whether o has k as an own enumerable property: 1 or 0, 2 if it has none, -1 on exception.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (int)
 */
static int forin_enumerable(JSContext* cx, JSObject* o, PropKey k) {
    if (!(o->h.flags & OF_EXOTIC)) {
        u32 a;
        i32 s;
        if (key_is_index(k)) {
            if (!(o->h.flags & OF_SPARSE))
                return 1;
        } else if ((s = jshape_find(o->shape, k, &a)) >= 0)
            return !!(a & PA_E);
    } else if (o->h.cls == C_PROXY)
        return 1;
    PropDesc d;
    int r = jo_get_own(cx, o, k, &d);
    return r < 0 ? -1 : !r ? 2 : !!(d.flags & PA_E);
}

/**
 * Create a hash set with the given keys.
 * @param cx (JSContext*)
 * @param keys (const JList*)
 * @return (HashTab*)
 */
static HashTab* key_set(JSContext* cx, const JList* keys) {
    HashTab* t = hash_new(cx->rt);
    for (u32 i = 0; i < keys->n; i++)
        t = hash_set(cx->rt, t, keys->a->v[i], JS_TRUE);
    return t;
}

/**
 * Whether for-in has nothing to visit on the prototypes of o.
 * @param o (const JSObject*)
 * @return (bool)
 */
static bool bare_prototypes(const JSObject* o) {
    for (int depth = 0; v_obj(o->shape->proto); depth++) {
        o              = as_obj(o->shape->proto);
        const Shape* s = o->shape;
        if (o->h.flags & (OF_EXOTIC | OF_SPARSE) || o->nelems || depth == 64)
            return false;
        for (u32 i = 0; i < s->n; i++)
            if (PROP_ATTRS(s->table->props[i]) & PA_E)
                return false;
    }
    return true;
}

/**
 * Start a for-in loop over the names of a plain object that the shape has listed already.
 * @param cx (JSContext*)
 * @param e (JSBoxObj*)
 * @param o (JSObject*)
 * @return (bool) false when it takes more
 */
static bool forin_plain(JSContext* cx, JSBoxObj* e, JSObject* o) {
    ValArray* a = bare_prototypes(o) ? jo_plain_names(cx, o) : NULL;
    if (!a)
        return false;
    e->v    = vcell(a);
    e->kind = a->h.aux;
    e->data = o->shape;
    return true;
}

/**
 * Create the enumerator of a for-in loop from the enumerable names along the prototypes.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue forin_start(JSContext* cx, JSValue v) {
    JSBoxObj* e = (JSBoxObj*)jo_alloc(cx, C_FORIN, sizeof(JSBoxObj), cx->sh_object, 0, 0);
    JList keys = {0}, seen = {0};
    if (js_is_nullish(v)) {
        e->v = vcell(valarray_new(cx->rt, 0));
        return vcell(e);
    }
    v            = TRY(js_to_object(cx, v));
    e->v2        = v;
    JSObject* o  = as_obj(v);
    HashTab* dup = NULL;
    if (forin_plain(cx, e, o))
        return vcell(e);
    for (int depth = 0; o; depth++) {
        JList own = {0};
        if (!jo_own_keys(cx, o, &own))
            return JS_EXCEPTION;
        JSValue p = TRY(jo_get_proto(cx, o));
        if (depth == 1 && own.n)
            dup = key_set(cx, &seen);
        for (u32 i = 0; i < own.n; i++) {
            PropKey k = own.a->v[i];
            if (key_is_symbol(k))
                continue;
            int en = forin_enumerable(cx, o, k);
            if (en < 0)
                return JS_EXCEPTION;
            if (en == 2 || (dup && hash_find(cx->rt, dup, k)))
                continue;
            if (dup && v_obj(p))
                dup = hash_set(cx->rt, dup, k, JS_TRUE);
            else if (v_obj(p))
                jlist_push(cx, &seen, k);
            if (en)
                jlist_push(cx, &keys, k);
        }
        if (depth >= 1 && !dup)
            dup = key_set(cx, &seen);
        o = v_obj(p) ? as_obj(p) : NULL;
        if (depth > 100000)
            break;
    }
    e->v    = keys.a ? vcell(keys.a) : vcell(valarray_new(cx->rt, 0));
    e->kind = keys.n;
    if (!(vptr(v)->flags & (OF_EXOTIC | OF_SPARSE)) && !as_obj(v)->nelems &&
        !(as_obj(v)->shape->h.flags & SHAPE_DICT))
        e->data = as_obj(v)->shape;
    return vcell(e);
}

/**
 * Put the next for-in key that still exists in *out; 0 at the end, -1 on exception.
 * @param cx (JSContext*)
 * @param e (JSBoxObj*)
 * @param out (JSValue*)
 * @return (int)
 */
static int forin_next(JSContext* cx, JSBoxObj* e, JSValue* out) {
    ValArray* a = (ValArray*)vptr(e->v);
    while (e->pos < e->kind) {
        PropKey k   = a->v[e->pos++];
        JSObject* o = as_obj(e->v2);
        if (o->shape != e->data) {
            int h = 0;
            for (JSObject* p = o; p && !h;) {
                PropDesc d;
                h = jo_get_own(cx, p, k, &d);
                if (h < 0)
                    return -1;
                if (h && !(d.flags & PA_E)) {
                    h = 0;
                    break;
                }
                if (h)
                    break;
                JSValue q = jo_get_proto(cx, p);
                if (q == JS_EXCEPTION)
                    return -1;
                p = v_obj(q) ? as_obj(q) : NULL;
            }
            if (!h)
                continue;
        }
        *out = key_to_value(cx->rt, k);
        return 1;
    }
    return 0;
}

/**
 * Find the `with` or eval scope object that binds k; undefined if this scope does not.
 * @param cx (JSContext*)
 * @param env (Env*)
 * @param hops (u32)
 * @param k (PropKey)
 * @param with (bool)
 * @return (JSValue)
 */
static JSValue dyn_look(JSContext* cx, Env* env, u32 hops, PropKey k, bool with) {
    for (; hops; hops--)
        env = env->parent;
    JSValue o = env->v[0];
    if (!v_obj(o))
        return JS_UNDEFINED;
    if (!with) {
        u32 a;
        return jshape_find(as_obj(o)->shape, k, &a) >= 0 ? o : JS_UNDEFINED;
    }
    int h = jo_has(cx, as_obj(o), k);
    if (h < 0)
        return JS_EXCEPTION;
    if (!h)
        return JS_UNDEFINED;
    JSValue u = TRY(jo_get(cx, as_obj(o), cx->rt->atoms[SYM_unscopables], o));
    if (v_obj(u)) {
        JSValue b = TRY(jo_get(cx, as_obj(u), k, u));
        if (jv_truthy(b))
            return JS_UNDEFINED;
    }
    return o;
}

/**
 * Read a name from a dynamic scope object that was found to bind it before.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param k (PropKey)
 * @param strict (bool)
 * @param is_typeof (bool)
 * @return (JSValue)
 */
static JSValue get_dyn(JSContext* cx, JSValue o, PropKey k, bool strict, bool is_typeof) {
    int h = jo_has(cx, as_obj(o), k);
    if (h < 0)
        return JS_EXCEPTION;
    if (!h)
        return strict && !is_typeof ? jerr_key(cx, JS_REFERENCE_ERROR, "%s is not defined", k)
                                    : JS_UNDEFINED;
    return jo_get(cx, as_obj(o), k, o);
}

/**
 * Assign a name in a dynamic scope object; false if an exception is pending.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param k (PropKey)
 * @param v (JSValue)
 * @param strict (bool)
 * @return (bool)
 */
static bool put_dyn(JSContext* cx, JSValue o, PropKey k, JSValue v, bool strict) {
    int h = jo_has(cx, as_obj(o), k);
    if (h < 0)
        return false;
    if (!h && strict) {
        jerr_key(cx, JS_REFERENCE_ERROR, "%s is not defined", k);
        return false;
    }
    return jv_set(cx, o, k, v, strict) >= 0;
}

enum { DS_NEEDS_AWAIT = 1, DS_HAS_AWAITED = 2 };

/**
 * Append a (value, dispose method, kind) triple; kind 2 is a sync method for await.
 * @param cx (JSContext*)
 * @param st (JSObject*)
 * @param v (JSValue)
 * @param m (JSValue)
 * @param kind (int)
 * @return (void)
 */
static void push_resource(JSContext* cx, JSObject* st, JSValue v, JSValue m, int kind) {
    if (!st->nelems)
        jo_array_push(cx, st, js_int(0));
    jo_array_push(cx, st, v);
    jo_array_push(cx, st, m);
    jo_array_push(cx, st, js_int(kind));
}

/**
 * Append a resource with an already known dispose method to a disposal stack.
 * @param cx (JSContext*)
 * @param st (JSObject*)
 * @param v (JSValue)
 * @param m (JSValue)
 * @param async (bool)
 * @return (void)
 */
void vm_push_resource(JSContext* cx, JSObject* st, JSValue v, JSValue m, bool async) {
    push_resource(cx, st, v, m, async);
}

/**
 * Perform AddDisposableResource for a `using` value; false if it throws.
 * @param cx (JSContext*)
 * @param st (JSObject*)
 * @param v (JSValue)
 * @param async (bool)
 * @return (bool)
 */
bool vm_add_resource(JSContext* cx, JSObject* st, JSValue v, bool async) {
    JSValue m = JS_UNDEFINED;
    if (js_is_nullish(v)) {
        if (!async)
            return true;
        v = JS_UNDEFINED;
    } else {
        if (!v_obj(v)) {
            jerr_value(cx, JS_TYPE_ERROR, "%s is not an object", v);
            return false;
        }
        if (async) {
            m = jv_get_method(cx, v, cx->rt->atoms[SYM_asyncDispose]);
            if (m == JS_EXCEPTION)
                return false;
        }
        bool fallback = js_is_undefined(m);
        if (fallback) {
            m = jv_get_method(cx, v, cx->rt->atoms[SYM_dispose]);
            if (m == JS_EXCEPTION)
                return false;
        }
        if (js_is_undefined(m)) {
            jerr_type(cx, "Symbol.%s is not a function", async ? "asyncDispose" : "dispose");
            return false;
        }
        push_resource(cx, st, v, m, async ? fallback ? 2 : 1 : 0);
        return true;
    }
    push_resource(cx, st, v, m, 1);
    return true;
}

/**
 * 1: await *out (JS_EMPTY = nothing to await), 0: all disposed, -1 exception
 * @param cx (JSContext*)
 * @param st (JSObject*)
 * @param out (JSValue*)
 * @return (int)
 */
int vm_dispose_step(JSContext* cx, JSObject* st, JSValue* out) {
    if (!st->nelems)
        return 0;
    int state = js_as_int(st->elems[0]);
    while (st->nelems > 1) {
        JSValue v = st->elems[st->nelems - 3], m = st->elems[st->nelems - 2];
        int kind = js_as_int(st->elems[st->nelems - 1]);
        if (!kind && state & DS_NEEDS_AWAIT && !(state & DS_HAS_AWAITED)) {
            st->elems[0] = js_int(DS_HAS_AWAITED);
            *out         = JS_UNDEFINED;
            return 1;
        }
        st->nelems -= 3;
        st->len = st->nelems;
        if (js_is_undefined(m)) {
            state |= DS_NEEDS_AWAIT;
            st->elems[0] = js_int(state);
            continue;
        }
        if (kind)
            st->elems[0] = js_int(state | DS_HAS_AWAITED);
        JSValue r = jv_call(cx, m, v, 0, NULL);
        if (r == JS_EXCEPTION) {
            if (kind != 2)
                return -1;
            JSPromise* p = jp_new(cx);
            jp_reject_pending(cx, p);
            r = vcell(p);
        } else if (kind == 2)
            r = JS_UNDEFINED;
        *out = kind ? r : JS_EMPTY;
        return 1;
    }
    if (state & DS_NEEDS_AWAIT && !(state & DS_HAS_AWAITED)) {
        st->elems[0] = js_int(DS_HAS_AWAITED);
        *out         = JS_UNDEFINED;
        return 1;
    }
    return 0;
}

/**
 * Create a SuppressedError for an error thrown while another was pending.
 * @param cx (JSContext*)
 * @param err (JSValue)
 * @param suppressed (JSValue)
 * @return (JSValue)
 */
JSValue vm_suppressed_error(JSContext* cx, JSValue err, JSValue suppressed) {
    JSValue e = jerr_new(cx, JS_ERROR, CSTR("An error was suppressed during disposal."));
    if (v_obj(cx->in[I_SuppressedErrorPrototype]))
        jshape_set_proto(cx->rt, as_obj(e), cx->in[I_SuppressedErrorPrototype]);
    jo_add(cx, as_obj(e), AK(error), err, PA_WC);
    jo_add(cx, as_obj(e), AK(suppressed), suppressed, PA_WC);
    return e;
}

/**
 * Create the coroutine that keeps a generator or async frame while it is suspended.
 * @param cx (JSContext*)
 * @param fp (Frame*)
 * @return (Coroutine*)
 */
static Coroutine* new_coroutine(JSContext* cx, Frame* fp) {
    Coroutine* co  = gc_alloc(cx->rt, sizeof(Coroutine), T_FRAME);
    co->code       = fp->code;
    co->fn         = fp->fn;
    co->this_val   = fp->this_val;
    co->new_target = fp->new_target;
    co->promise = co->gen = JS_UNDEFINED;
    co->cx                = fn_realm(fp->fn);
    fp->co                = co;
    return co;
}

/**
 * Copy the frame's registers and position to the heap so that it can be resumed.
 * @param cx (JSContext*)
 * @param fp (Frame*)
 * @param pc (const u16*)
 * @return (void)
 */
static void suspend(JSContext* cx, Frame* fp, const u16* pc) {
    Coroutine* co = fp->co;
    u32 n         = fp->code->nregs;
    if (!co->regs) {
        co->regs         = valarray_new(cx->rt, n);
        co->regs->h.type = T_REGS;
    }
    memcpy(co->regs->v, fp->regs, (size_t)n * 8);
    co->pc      = (u32)(pc - fp->code->bc);
    co->running = false;
}

/**
 * Suspend a generator at its start and return its object; modules get the coroutine.
 * @param cx (JSContext*)
 * @param fp (Frame*)
 * @param pc (const u16*)
 * @return (JSValue)
 */
static JSValue init_generator(JSContext* cx, Frame* fp, const u16* pc) {
    Coroutine* co = new_coroutine(cx, fp);
    suspend(cx, fp, pc);
    co->state = CO_START;
    if (!(fp->code->fflags & FN_GEN))
        return vcell(co);
    bool async    = fp->code->fflags & FN_ASYNC;
    JSValue proto = jo_create_from_ctor(cx, vcell(fp->fn),
                                        async ? I_AsyncGeneratorPrototype : I_GeneratorPrototype);
    if (proto == JS_EXCEPTION)
        return proto;
    JSGenerator* g = (JSGenerator*)jo_new_class(cx, async ? C_ASYNC_GENERATOR : C_GENERATOR,
                                                sizeof(JSGenerator), proto);
    g->co          = co;
    co->gen        = vcell(g);
    return vcell(g);
}

/**
 * Runs a coroutine until it suspends or ends.
 * @param cx (JSContext*)
 * @param co (Coroutine*)
 * @param m (ResumeMode)
 * @param v (JSValue)
 * @param done (bool*)
 * @return (JSValue)
 */
JSValue vm_resume(JSContext* cx, Coroutine* co, ResumeMode m, JSValue v, bool* done) {
    JSRuntime* rt = cx->rt;
    FnCode* c     = co->code;
    JSValue* top  = stack_top(rt);
    if (UNLIKELY((char*)__builtin_frame_address(0) < rt->stack_limit ||
                 rt->fp + 1 >= rt->frames_end || top + c->nregs + 16 >= rt->stack_end)) {
        jerr_stack_check(cx);
        if (done)
            *done = false;
        return JS_EXCEPTION;
    }
    memcpy(top, co->regs->v, (size_t)c->nregs * 8);
    Frame* fp     = ++rt->fp;
    *fp           = (Frame){.pc         = c->bc + co->pc,
                            .regs       = top,
                            .code       = c,
                            .cx         = c->script->cx,
                            .fn         = co->fn,
                            .co         = co,
                            .this_val   = co->this_val,
                            .new_target = co->new_target,
                            .args       = top,
                            .flags      = (u8)(FR_ENTRY | (c->fflags & FN_GEN ? 0 : FR_ASYNC))};
    co->running   = true;
    const u16* pc = fp->pc;
    switch (pc[0] & 0xFF) {
    case OP_INITGEN:
        fp->pc += 1;
        break;
    case OP_AWAIT:
        if (m != RESUME_THROW) {
            top[pc[1]] = v;
            fp->pc += 3;
        }
        break;
    case OP_YIELD:
        if (m == RESUME_NEXT) {
            top[pc[1]] = v;
            fp->pc += 5;
        } else if (m == RESUME_RETURN) {
            top[pc[1]] = v;
            fp->pc += (i32)((u32)pc[3] | (u32)pc[4] << 16);
        }
        break;
    case OP_YIELDSTAR:
        top[pc[1]] = v;
        top[pc[2]] = js_int(m);
        fp->pc += 4;
        m = RESUME_NEXT;
        break;
    default:
        panic("resume at bad instruction");
    }
    if (m == RESUME_THROW) {
        rt->exc     = v;
        rt->has_exc = true;
    }
    co->state = CO_RUNNING;
    JSValue r = run(cx, NULL);
    bool fin  = co->state == CO_RUNNING;
    if (fin) {
        co->state   = CO_DONE;
        co->running = false;
        co->regs    = NULL;
    }
    if (done)
        *done = fin;
    return r;
}

/**
 * Test whether the coroutine is suspended inside `yield*`.
 * @param co (Coroutine*)
 * @return (bool)
 */
static bool at_yield_star(Coroutine* co) { return (co->code->bc[co->pc] & 0xFF) == OP_YIELDSTAR; }

/**
 * next/throw/return of a sync generator.
 * @param cx (JSContext*)
 * @param g (JSGenerator*)
 * @param m (ResumeMode)
 * @param v (JSValue)
 * @param done (bool*)
 * @param raw (bool*)
 * @return (JSValue)
 */
static JSValue gen_step(JSContext* cx, JSGenerator* g, ResumeMode m, JSValue v, bool* done,
                        bool* raw) {
    Coroutine* co = g->co;
    *raw          = false;
    if (co->running)
        return jerr_type(cx, "Generator is already running");
    if (co->state == CO_START && m != RESUME_NEXT) {
        co->state = CO_DONE;
        co->regs  = NULL;
    }
    if (co->state == CO_DONE) {
        *done = true;
        return m == RESUME_NEXT ? JS_UNDEFINED : m == RESUME_RETURN ? v : js_throw(cx, v);
    }
    JSValue r = vm_resume(cx, co, m, v, done);
    if (r != JS_EXCEPTION && !*done)
        *raw = at_yield_star(co);
    return r;
}

/**
 * Implement next, throw and return of sync generators; method names it in errors.
 * @param cx (JSContext*)
 * @param gen (JSValue)
 * @param m (ResumeMode)
 * @param v (JSValue)
 * @param method (const char*)
 * @return (JSValue)
 */
JSValue vm_gen_resume(JSContext* cx, JSValue gen, ResumeMode m, JSValue v, const char* method) {
    if (!v_class(gen, C_GENERATOR)) {
        Buf b = {0};
        jv_describe(cx, gen, &b);
        jerr_type(cx, "%s method called on incompatible receiver " STR_FMT, method,
                  STR_ARG(buf_str(&b)));
        buf_free(&b);
        return JS_EXCEPTION;
    }
    bool done, raw;
    JSValue r = TRY(gen_step(cx, (JSGenerator*)vptr(gen), m, v, &done, &raw));
    return raw ? r : vm_iter_result(cx, r, done);
}

static void ag_drain(JSContext* cx, JSGenerator* g);

/**
 * Promise of the async generator request that is being served.
 * @param g (JSGenerator*)
 * @return (JSValue)
 */
static JSValue ag_front_promise(JSGenerator* g) { return g->queue->v[g->qhead + 2]; }

/**
 * Remove the front request and settle its promise with an iterator result or a reason.
 * @param cx (JSContext*)
 * @param g (JSGenerator*)
 * @param ok (bool)
 * @param v (JSValue)
 * @param done (bool)
 * @return (void)
 */
static void ag_settle(JSContext* cx, JSGenerator* g, bool ok, JSValue v, bool done) {
    JSPromise* p = as_promise(ag_front_promise(g));
    for (int i = 0; i < 3; i++)
        g->queue->v[g->qhead + (u32)i] = JS_EMPTY;
    g->qhead += 3;
    if (g->qhead == g->qtail)
        g->qhead = g->qtail = 0;
    if (ok)
        jp_resolve(cx, p, vm_iter_result(cx, v, done));
    else
        jp_reject(cx, p, v);
}

/**
 * Settle a `return` request on a finished generator once its value was awaited.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ag_return_done(JSCall* c) {
    JSGenerator* g = (JSGenerator*)vptr(js_closure_get(c->callee, 0));
    g->state       = CO_DONE;
    ag_settle(c->cx, g, !c->magic, js_argn(c, 0), true);
    ag_drain(c->cx, g);
    return JS_UNDEFINED;
}

/**
 * Resume the body with the awaited value of `return` called at a yield.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ag_return_live(JSCall* c) {
    JSGenerator* g            = (JSGenerator*)vptr(js_closure_get(c->callee, 0));
    g->state                  = CO_YIELDED;
    g->queue->v[g->qhead]     = js_int(c->magic ? RESUME_THROW : RESUME_RETURN + 10);
    g->queue->v[g->qhead + 1] = js_argn(c, 0);
    ag_drain(c->cx, g);
    return JS_UNDEFINED;
}

/**
 * Await v and then call fn with magic 0 or 1 and the generator; false on exception.
 * @param cx (JSContext*)
 * @param g (JSGenerator*)
 * @param v (JSValue)
 * @param fn (JSNative)
 * @return (bool)
 */
static bool ag_await(JSContext* cx, JSGenerator* g, JSValue v, JSNative fn) {
    JSValue p = jp_promise_resolve(cx, cx->in[I_Promise], v), self = vcell(g);
    if (p == JS_EXCEPTION)
        return false;
    jp_then_internal(cx, as_promise(p), js_closure(cx, S(""), fn, 1, 0, &self, 1),
                     js_closure(cx, S(""), fn, 1, 1, &self, 1), JS_UNDEFINED);
    return true;
}

/**
 * Called when the body suspended at a yield, finished or threw.
 * @param cx (JSContext*)
 * @param g (JSGenerator*)
 * @param r (JSValue)
 * @return (void)
 */
static void ag_after_run(JSContext* cx, JSGenerator* g, JSValue r) {
    Coroutine* co = g->co;
    if (co->state == CO_AWAITING_RETURN)
        return;
    if (r == JS_EXCEPTION) {
        g->state = CO_DONE;
        if (cx->rt->terminating)
            return;
        ag_settle(cx, g, false, js_take_exception(cx), true);
    } else if (co->state == CO_DONE) {
        g->state = CO_DONE;
        ag_settle(cx, g, true, r, true);
    } else {
        g->state = CO_YIELDED;
        ag_settle(cx, g, true, r, false);
    }
}

/**
 * Serve queued requests until the async generator suspends in an await or none are left.
 * @param cx (JSContext*)
 * @param g (JSGenerator*)
 * @return (void)
 */
static void ag_drain(JSContext* cx, JSGenerator* g) {
    while (g->qhead < g->qtail &&
           (g->state == CO_START || g->state == CO_YIELDED || g->state == CO_DONE)) {
        JSValue* q = &g->queue->v[g->qhead];
        int m      = js_as_int(q[0]);
        JSValue v  = q[1];
        if (g->state == CO_START && m != RESUME_NEXT) {
            g->state     = CO_DONE;
            g->co->state = CO_DONE;
            g->co->regs  = NULL;
        }
        if (g->state == CO_DONE) {
            if (m == RESUME_NEXT)
                ag_settle(cx, g, true, JS_UNDEFINED, true);
            else if (m == RESUME_THROW)
                ag_settle(cx, g, false, v, true);
            else {
                g->state = CO_AWAITING_RETURN;
                if (ag_await(cx, g, v, ag_return_done))
                    return;
                g->state = CO_DONE;
                ag_settle(cx, g, false, js_take_exception(cx), true);
            }
            continue;
        }
        if (m == RESUME_RETURN) {
            g->state = CO_AWAITING_RETURN;
            if (ag_await(cx, g, v, ag_return_live))
                return;
            m = RESUME_THROW;
            v = js_take_exception(cx);
        }
        g->state = CO_RUNNING;
        bool done;
        ag_after_run(cx, g,
                     vm_resume(cx, g->co, m >= 10 ? RESUME_RETURN : (ResumeMode)m, v, &done));
        if (cx->rt->terminating)
            return;
    }
}

/**
 * Queue a request on an async generator and return the promise for its result.
 * @param cx (JSContext*)
 * @param gen (JSValue)
 * @param m (ResumeMode)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue vm_asyncgen_enqueue(JSContext* cx, JSValue gen, ResumeMode m, JSValue v) {
    JSPromise* p = jp_new(cx);
    if (!v_class(gen, C_ASYNC_GENERATOR)) {
        jerr_value(cx, JS_TYPE_ERROR,
                   m == RESUME_NEXT    ? "next method called on incompatible receiver %s"
                   : m == RESUME_THROW ? "throw method called on incompatible receiver %s"
                                       : "return method called on incompatible receiver %s",
                   gen);
        jp_reject_pending(cx, p);
        return vcell(p);
    }
    JSGenerator* g = (JSGenerator*)vptr(gen);
    if (g->qtail + 3 > (g->queue ? g->queue->h.aux : 0))
        g->queue = valarray_grow(cx->rt, g->queue, g->qtail ? g->qtail * 2 : 12);
    g->queue->v[g->qtail]     = js_int(m);
    g->queue->v[g->qtail + 1] = v;
    g->queue->v[g->qtail + 2] = vcell(p);
    g->qtail += 3;
    ag_drain(cx, g);
    return vcell(p);
}

/**
 * Continuation of an await: used by promise.c.
 * @param cx (JSContext*)
 * @param co (Coroutine*)
 * @param ok (bool)
 * @param v (JSValue)
 * @return (void)
 */
void vm_await_settled(JSContext* cx, Coroutine* co, bool ok, JSValue v) {
    bool done;
    JSValue r = vm_resume(cx, co, ok ? RESUME_NEXT : RESUME_THROW, v, &done);
    if (v_class(co->gen, C_ASYNC_GENERATOR)) {
        ag_after_run(cx, (JSGenerator*)vptr(co->gen), r);
        if (!cx->rt->terminating)
            ag_drain(cx, (JSGenerator*)vptr(co->gen));
    }
}

/**
 * Fetch the next iteration value into *out; 1 for a value, 0 at the end, -1 on exception.
 * @param cx (JSContext*)
 * @param b (JSValue*)
 * @param out (JSValue*)
 * @return (int)
 */
static int step_iter(JSContext* cx, JSValue* b, JSValue* out) {
    if (IS_IDX(b[1])) {
        JSObject* a = as_obj(b[0]);
        u32 i       = IDX_OF(b[1]);
        if (i < a->nelems && !(a->h.flags & OF_SPARSE) && a->elems[i]) {
            *out = a->elems[i];
            b[1] = IDX(i + 1);
            return 1;
        }
        if (i >= a->len) {
            b[1] = IDX(UINT32_MAX);
            return 0;
        }
        b[1] = IDX(i + 1);
        *out = jo_get(cx, a, KEY_INDEX(i), b[0]);
        return *out == JS_EXCEPTION ? -1 : 1;
    }
    if (v_class(b[0], C_GENERATOR) && b[1] == cx->in[I_GeneratorNext]) {
        bool done, raw;
        JSValue r = gen_step(cx, (JSGenerator*)vptr(b[0]), RESUME_NEXT, JS_UNDEFINED, &done, &raw);
        if (r == JS_EXCEPTION)
            return -1;
        if (!raw) {
            *out = r;
            return !done;
        }
        JSValue d = jv_get(cx, r, AK(done));
        if (d == JS_EXCEPTION)
            return -1;
        if (jv_truthy(d))
            return 0;
        *out = jv_get(cx, r, AK(value));
        return *out == JS_EXCEPTION ? -1 : 1;
    }
    Iter it = {b[0], b[1], false};
    return iter_step(cx, &it, out);
}

/**
 * Array iterators keep their own done state after the end; for arrays the index is pushed past any
 * length.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param async (bool)
 * @param b (JSValue*)
 * @return (bool)
 */
static bool open_iter(JSContext* cx, JSValue v, bool async, JSValue* b) {
    if (!async && iter_array_pristine(cx, v)) {
        b[0] = v;
        b[1] = IDX(0);
        return true;
    }
    Iter it;
    if (!async) {
        if (js_is_nullish(v)) {
            not_iterable(cx, v);
            return false;
        }
        JSValue m = jv_get(cx, v, cx->rt->atoms[SYM_iterator]);
        if (m == JS_EXCEPTION)
            return false;
        if (!jv_is_callable(m)) {
            not_iterable(cx, v);
            return false;
        }
        if (!iter_open_method(cx, v, m, &it))
            return false;
    } else if (!iter_open(cx, v, async, &it))
        return false;
    b[0] = it.it;
    b[1] = it.next;
    return true;
}

/**
 * Perform IteratorClose; while throwing, errors from `return` are dropped.
 * @param cx (JSContext*)
 * @param b (JSValue*)
 * @param throwing (bool)
 * @return (bool)
 */
static bool close_iter(JSContext* cx, JSValue* b, bool throwing) {
    if (IS_IDX(b[1]))
        return true;
    JSRuntime* rt = cx->rt;
    if (throwing) {
        if (rt->terminating)
            return true;
        JSValue m = jv_get_method(cx, b[0], AK(return_));
        if (m != JS_EXCEPTION && !js_is_undefined(m))
            jv_call(cx, m, b[0], 0, NULL);
        if (rt->has_exc && !rt->terminating)
            js_take_exception(cx);
        return !rt->terminating;
    }
    JSValue m = jv_get_method(cx, b[0], AK(return_));
    if (m == JS_EXCEPTION)
        return false;
    if (js_is_undefined(m))
        return true;
    JSValue r = jv_call(cx, m, b[0], 0, NULL);
    if (r == JS_EXCEPTION)
        return false;
    if (!v_obj(r)) {
        jerr_value(cx, JS_TYPE_ERROR, "%s is not an object", r);
        return false;
    }
    return true;
}

/**
 * One round of yield*: b = iterator, next.
 * @param cx (JSContext*)
 * @param res (JSValue*)
 * @param b (JSValue*)
 * @param recv (JSValue)
 * @param mode (JSValue*)
 * @param async (bool)
 * @return (bool)
 */
static bool ystar_call(JSContext* cx, JSValue* res, JSValue* b, JSValue recv, JSValue* mode,
                       bool async) {
    int m     = js_as_int(*mode);
    JSValue f = b[1];
    if (m != RESUME_NEXT) {
        f = jv_get_method(cx, b[0], m == RESUME_THROW ? AK(throw_) : AK(return_));
        if (f == JS_EXCEPTION)
            return false;
        if (js_is_undefined(f)) {
            if (m == RESUME_RETURN) {
                *mode = js_int(3);
                return true;
            }
            JSValue r = jv_get_method(cx, b[0], AK(return_));
            if (r == JS_EXCEPTION)
                return false;
            if (!js_is_undefined(r)) {
                r = jv_call(cx, r, b[0], 0, NULL);
                if (r == JS_EXCEPTION)
                    return false;
                if (async) {
                    *res  = r;
                    *mode = js_int(4);
                    return true;
                }
                if (!v_obj(r)) {
                    jerr_value(cx, JS_TYPE_ERROR, "%s is not an object", r);
                    return false;
                }
            }
            jerr_type(cx, "The iterator does not provide a 'throw' method");
            return false;
        }
    }
    JSValue r = jv_call(cx, f, b[0], 1, &recv);
    *res      = r;
    return r != JS_EXCEPTION;
}

/**
 * Apply a unary numeric operator after ToNumeric, with BigInt support.
 * @param cx (JSContext*)
 * @param op (int)
 * @param a (JSValue)
 * @return (JSValue)
 */
static JSValue num_slow(JSContext* cx, int op, JSValue a) {
    a = TRY(jv_to_numeric(cx, a));
    if (js_is_bigint(a))
        switch (op) {
        case OP_NEG:
            return jbig_neg(cx, as_big(a));
        case OP_BNOT:
            return jbig_not(cx, as_big(a));
        case OP_INC:
            return jbig_binary(cx, OP_ADD, as_big(a), as_big(jbig_from_i64(cx, 1)));
        case OP_DEC:
            return jbig_binary(cx, OP_SUB, as_big(a), as_big(jbig_from_i64(cx, 1)));
        default:
            return a;
        }
    f64 d = js_as_number(a);
    switch (op) {
    case OP_NEG:
        return js_number(-d);
    case OP_BNOT:
        return js_int(~jv_f64_to_i32(d));
    case OP_INC:
        return js_number(d + 1);
    case OP_DEC:
        return js_number(d - 1);
    default:
        return a;
    }
}

/**
 * Evaluate a relational operator in the general case: 0, 1 or -1 on exception.
 * @param cx (JSContext*)
 * @param op (int)
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (int)
 */
static int cmp_slow(JSContext* cx, int op, JSValue a, JSValue b) {
    int r;
    switch (op) {
    case OP_LT:
        r = jv_less(cx, a, b, false);
        return r == 2 ? 0 : r;
    case OP_GT:
        r = jv_less(cx, b, a, true);
        return r == 2 ? 0 : r;
    case OP_LE:
        r = jv_less(cx, b, a, true);
        return r < 0 ? r : r == 0;
    default:
        r = jv_less(cx, a, b, false);
        return r < 0 ? r : r == 0;
    }
}

/**
 * Set the object that `super` starts from in a method; always true.
 * @param f (JSValue)
 * @param home (JSValue)
 * @return (bool)
 */
static bool set_home(JSValue f, JSValue home) {
    if (v_class(f, C_FUNCTION))
        as_fn(f)->home = as_obj(home);
    return true;
}

/**
 * Copy own enumerable properties for object rest or spread, leaving out n keys.
 * @param cx (JSContext*)
 * @param to (JSValue)
 * @param from (JSValue)
 * @param keys (const JSValue*)
 * @param n (u32)
 * @return (bool)
 */
static bool copy_props(JSContext* cx, JSValue to, JSValue from, const JSValue* keys, u32 n) {
    JList ex = {0};
    for (u32 i = 0; i < n; i++) {
        PropKey k;
        if (!jv_to_key(cx, keys[i], &k))
            return false;
        jlist_push(cx, &ex, k);
    }
    return jo_copy_props(cx, as_obj(to), from, n ? &ex : NULL);
}

/**
 * Throw the TypeError for spreading a value that is not iterable into a call.
 * @param cx (JSContext*)
 * @return (JSValue)
 */
static JSValue spread_error(JSContext* cx) {
    return jerr_type(cx, "Spread syntax requires ...iterable[Symbol.iterator] to be a function");
}

enum { MAX_SPREAD = 120000 };

/**
 * Copy in one go the elements of s that stand before its first hole, and count them as work done.
 * @param cx (JSContext*)
 * @param a (JSObject*) an array that the engine is building
 * @param s (const JSObject*) an array with the iterator of the language
 * @return (u32) how many were appended
 */
static u32 append_dense(JSContext* cx, JSObject* a, const JSObject* s) {
    u32 most = s->h.flags & OF_SPARSE ? 0 : MIN(s->nelems, s->len), n = 0;
    while (n < most && s->elems[n])
        n++;
    if (!n || !jo_elems_reserve(cx, a, a->nelems + n))
        return 0;
    memcpy(a->elems + a->nelems, s->elems, (size_t)n * 8);
    a->nelems += n;
    a->len = MAX(a->len, a->nelems);
    cx->rt->budget -= n;
    return n;
}

/**
 * Append every value that iterating v yields to a; false if an exception is pending.
 * @param cx (JSContext*)
 * @param a (JSObject*)
 * @param v (JSValue)
 * @param call (bool)
 * @return (bool)
 */
static bool arr_spread(JSContext* cx, JSObject* a, JSValue v, bool call) {
    if (iter_array_pristine(cx, v)) {
        JSObject* s = as_obj(v);
        if (UNLIKELY(call && s->len > MAX_SPREAD)) {
            jerr_range(cx, "Maximum call stack size exceeded");
            return false;
        }
        for (u32 i = append_dense(cx, a, s); i < s->len; i++) {
            if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
                return false;
            JSValue x = i < s->nelems && !(s->h.flags & OF_SPARSE) && s->elems[i]
                            ? s->elems[i]
                            : jo_get(cx, s, KEY_INDEX(i), v);
            if (x == JS_EXCEPTION)
                return false;
            jo_array_push(cx, a, x);
        }
        return true;
    }
    JSValue m = js_is_nullish(v) ? JS_UNDEFINED : jv_get(cx, v, cx->rt->atoms[SYM_iterator]);
    if (m == JS_EXCEPTION)
        return false;
    if (!jv_is_callable(m)) {
        if (call)
            spread_error(cx);
        else
            not_iterable(cx, v);
        return false;
    }
    Iter it;
    if (!iter_open_method(cx, v, m, &it))
        return false;
    JSValue x;
    int r;
    while ((r = iter_step(cx, &it, &x)) > 0) {
        jo_array_push(cx, a, x);
        if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
            return false;
    }
    return r == 0;
}

/**
 * Declare a variable of a sloppy direct eval in the function's eval scope object.
 * @param cx (JSContext*)
 * @param e (Env*)
 * @param hops (u32)
 * @param k (PropKey)
 * @return (bool)
 */
static bool declare_eval_var(JSContext* cx, Env* e, u32 hops, PropKey k) {
    for (; hops; hops--)
        e = e->parent;
    if (!v_obj(e->v[0]))
        e->v[0] = vcell(jo_new(cx, JS_NULL));
    u32 a;
    if (jshape_find(as_obj(e->v[0])->shape, k, &a) < 0)
        jo_add(cx, as_obj(e->v[0]), k, JS_UNDEFINED, PA_WEC);
    return true;
}

/**
 * Throw the TypeError for `super()` when the parent p is not a constructor.
 * @param cx (JSContext*)
 * @param fn (JSValue)
 * @param p (JSValue)
 * @return (void)
 */
static void not_super_ctor(JSContext* cx, JSValue fn, JSValue p) {
    Buf b = {0}, n = {0};
    if (p == cx->in[I_FunctionPrototype])
        buf_puts(&b, S("null"));
    else
        jv_describe(cx, p, &b);
    jstr_to_buf(cx->rt, as_str(as_fn(fn)->code->name), &n);
    if (n.n)
        jerr_type(cx, "Super constructor " STR_FMT " of " STR_FMT " is not a constructor",
                  STR_ARG(buf_str(&b)), STR_ARG(buf_str(&n)));
    else
        jerr_type(cx, "Super constructor " STR_FMT " of anonymous class is not a constructor",
                  STR_ARG(buf_str(&b)));
    buf_free(&b);
    buf_free(&n);
}

/**
 * Throw the ReferenceError for using a binding or `this` before its initialization.
 * @param cx (JSContext*)
 * @param name (JSValue)
 * @return (JSValue)
 */
static JSValue tdz_error(JSContext* cx, JSValue name) {
    if (name == AK(this_))
        return jerr_ref(cx, "Must call super constructor in derived class before accessing 'this' "
                            "or returning from derived constructor");
    if (!name)
        return jerr_ref(cx, "Cannot access variable before initialization");
    return jerr_key(cx, JS_REFERENCE_ERROR, "Cannot access '%s' before initialization", name);
}

/**
 * Throw the TypeError for destructuring null or undefined, naming the first key.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param key (JSValue)
 * @return (JSValue)
 */
static JSValue destructure_error(JSContext* cx, JSValue v, JSValue key) {
    const char* t = js_is_null(v) ? "null" : "undefined";
    if (v_str(key) && jstr_len(as_str(key))) {
        Buf b = {0};
        jstr_to_buf(cx->rt, as_str(key), &b);
        jerr_type(cx, "Cannot destructure property '" STR_FMT "' of '%s' as it is %s.",
                  STR_ARG(buf_str(&b)), t, t);
        buf_free(&b);
        return JS_EXCEPTION;
    }
    return jerr_type(cx, "Cannot destructure '%s' as it is %s.", t, t);
}

#define BOTH_INT(a, b) (((a) & (b) & JS_TAG_INT) == JS_TAG_INT)
#define BOTH_NUM(a, b) (js_is_number(a) && js_is_number(b))
#define IS_PTR(v) (!(((v) - 0x20) >> 49))
#define QUICKEN(to)                                                                                \
    do {                                                                                           \
        if (!X)                                                                                    \
            ((u16*)(uintptr_t)pc)[0] = (u16)(to);                                                  \
    } while (0)

/**
 * Test whether `v == null` holds, which includes document.all.
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool is_nullish_or_dda(JSValue v) {
    return js_is_nullish(v) || (v_obj(v) && vptr(v)->flags & OF_HTMLDDA);
}

/**
 * `x == null` in line
 * @param cx (JSContext*)
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (int)
 */
static inline int loose_eq(JSContext* cx, JSValue a, JSValue b) {
    return js_is_nullish(b) ? is_nullish_or_dda(a)
           : BOTH_INT(a, b) ? a == b
                            : jv_loose_eq(cx, a, b);
}

/**
 * jv_strict_eq with the cheap answers in line
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (bool)
 */
static inline bool strict_eq(JSValue a, JSValue b) {
    if (BOTH_INT(a, b))
        return a == b;
    if (!js_is_number(a) && !js_is_number(b)) {
        if (a == b)
            return true;
        if (!js_is_cell(a) || !js_is_cell(b) || vptr(a)->type != vptr(b)->type)
            return false;
        if (vptr(a)->type == T_OBJECT)
            return same_identity(a, b);
    }
    return jv_strict_eq(a, b);
}

/**
 * Result of >>>, telling the JIT when it is no 32-bit integer.
 * @param pc (u16*)
 * @param v (u32)
 * @return (JSValue)
 */
static inline JSValue unsigned_result(u16* pc, u32 v) {
    if (UNLIKELY(v > INT32_MAX))
        pc[0] |= FB_DOUBLE << 8;
    return jv_i64(v);
}

/**
 * Note at a CALL which C function it reached.
 * @param pc (const u16*)
 * @param f (const JSNativeFn*)
 * @return (void)
 */
static void note_native(const u16* pc, const JSNativeFn* f) {
    u32 seen = pc[0] >> 8, kind = f->intrinsic ? f->intrinsic : JI_NATIVE;
    if (seen == FB_CALL_ANY || seen == kind || (seen == JI_CHAR_CODE_ANY && kind == seen - 1))
        return;
    ((u16*)(uintptr_t)pc)[0] = (u16)((pc[0] & 0xFF) | (seen ? JI_NATIVE : kind) << 8);
}

/**
 * Return where a CALL notes the script functions it reaches.
 * @param rt (JSRuntime*)
 * @param pc (const u16*)
 * @return (CallSite*)
 */
static inline CallSite* call_site(JSRuntime* rt, const u16* pc) {
    uintptr_t at = (uintptr_t)pc >> 1;
    return &rt->sites[(at ^ at >> 10) % CALL_SITES];
}

/**
 * Note at a CALL which script function it reached.
 * @param rt (JSRuntime*)
 * @param pc (const u16*)
 * @param fn (JSFunction*)
 * @return (void)
 */
static inline void note_script(JSRuntime* rt, const u16* pc, JSFunction* fn) {
    CallSite* s = call_site(rt, pc);
    if (s->pc != pc)
        *s = (CallSite){pc, fn->code, fn};
    else if (s->fn != fn) {
        s->fn = NULL;
        if (s->code != fn->code)
            s->code = SITE_VARIOUS;
    }
}

/**
 * Return which script function the CALL at pc has reached.
 * @param rt (JSRuntime*)
 * @param pc (const u16*)
 * @return (CallSite)
 */
CallSite vm_site_target(JSRuntime* rt, const u16* pc) {
    const CallSite* s = call_site(rt, pc);
    return s->pc == pc && s->code != SITE_VARIOUS ? *s : (CallSite){0};
}

enum { CALL_HEAT = 16, JIT_BAILS = 12, JIT_MISSES = 2000 };

/**
 * Tell whether a function that was called and looped often did so quickly enough to be worth
 * compiling.
 * @param c (FnCode*)
 * @return (bool)
 */
static bool runs_often(FnCode* c) {
    if (!jit_window)
        return true;
    u32 now = (u32)(u64)(now_ms() * 1000) | 1, since = c->warm_since;
    u64 full = jit_mem_used() >> 20, window = (u64)jit_window * (1 + c->nbc / 64);
    c->warm_since = now;
    c->hot        = jit_threshold;
    return since && now - since <= window >> MIN(full, 63);
}

/**
 * Compile a function that has become hot; false when it stays with the interpreter.
 * @param c (FnCode*)
 * @return (bool)
 */
static __attribute__((noinline)) bool heat_up(FnCode* c) {
    if (!c->jit_tries && jit_threshold && !runs_often(c))
        return false;
    c->hot = INT32_MAX;
    if (!c->entry)
        learn_entry(c);
    if (!jit_threshold || c->jit_tries >= JIT_TRIES || !jit_compile(c))
        return false;
    c->hot        = 0;
    c->jit_bails  = 0;
    c->jit_misses = JIT_MISSES << 2 * c->jit_tries;
    c->jit_tries++;
    return true;
}

/**
 * Return the compiled code for a loop that has become hot, or NULL.
 * @param c (FnCode*)
 * @param pc (u32) of the LOOP
 * @return (void*)
 */
static __attribute__((noinline)) void* loop_entry(FnCode* c, u32 pc) {
    if (!c->jit_entry && !heat_up(c))
        return NULL;
    void* native = jit_entry_at(c, pc);
    if (native || c->jit_tries >= JIT_TRIES)
        return native;
    if (!c->jit_waits) {
        c->jit_waits = true;
        c->hot       = jit_threshold / 4;
        return NULL;
    }
    c->jit_waits = false;
    c->jit_entry = NULL;
    return heat_up(c) ? jit_entry_at(c, pc) : NULL;
}

/**
 * Note that compiled code gave up; when it does so often it is dropped, to be made again with what
 * the interpreter has learned since.
 * @param c (FnCode*)
 * @param pc (u16*) where it gave up
 * @return (void)
 */
static void jit_bailed(FnCode* c, u16* pc) {
    c->hot = 16 << c->jit_tries;
    if (++c->jit_bails < JIT_BAILS << c->jit_tries && c->jit_misses >= 0)
        return;
    if (pc[0] == OP_CALL && c->jit_tries > 1)
        *call_site(c->script->cx->rt, pc) = (CallSite){pc, SITE_VARIOUS, NULL};
    if ((pc[0] & 0xFF) == OP_CALL && pc[0] >> 8 && pc[0] >> 8 < JI_NATIVE)
        pc[0] = OP_CALL | (pc[0] >> 8 == JI_CHAR_CODE_AT ? JI_CHAR_CODE_ANY : JI_NATIVE) << 8;
    c->jit_entry = NULL;
    c->hot       = c->jit_tries < JIT_TRIES ? 2 * CALL_HEAT : INT32_MAX;
}

#define R(n) regs[pc[n]]
#define X (pc[0] >> 8)
#define K(n) ((u32)(pc[0] >> 8) << 16 | pc[n])
#define JOFF(n) ((i32)((u32)pc[n] | (u32)pc[(n) + 1] << 16))
#define NEXT(n)                                                                                    \
    do {                                                                                           \
        pc += (n);                                                                                 \
        goto* disp[pc[0] & 0xFF];                                                                  \
    } while (0)
#define JUMP(n)                                                                                    \
    do {                                                                                           \
        pc += JOFF(n);                                                                             \
        goto* disp[pc[0] & 0xFF];                                                                  \
    } while (0)
#define SAVE() (fp->pc = pc)

#define NOTE(bits) (((u16*)(uintptr_t)pc)[0] |= (u16)((bits) << 8))
#define NOTE_KIND(kind)                                                                            \
    (((u16*)(uintptr_t)pc)[0] = (u16)((pc[0] & 0xFF) | (X ? 0xFF : (kind)) << 8))
#define THROW() goto thrown
#define CHK(e)                                                                                     \
    do {                                                                                           \
        SAVE();                                                                                    \
        if (UNLIKELY(!(e)))                                                                        \
            THROW();                                                                               \
    } while (0)
#define SETX(n, e)                                                                                 \
    do {                                                                                           \
        SAVE();                                                                                    \
        JSValue r_ = (e);                                                                          \
        if (UNLIKELY(r_ == JS_EXCEPTION))                                                          \
            THROW();                                                                               \
        R(n) = r_;                                                                                 \
    } while (0)
#define ENVP(v) ((v) == 0xFFFF ? NULL : (Env*)vptr(regs[v]))
#define ENTER(f_)                                                                                  \
    do {                                                                                           \
        fp   = (f_);                                                                               \
        regs = fp->regs;                                                                           \
        pc   = fp->pc;                                                                             \
        code = fp->code;                                                                           \
        cx   = fp->cx;                                                                             \
        if (UNLIKELY(--rt->budget < 0) && !jerr_interrupt(cx))                                     \
            THROW();                                                                               \
        goto called;                                                                               \
    } while (0)

/**
 * Store the result of an operation unless it is an exception; false if it is.
 * @param to (JSValue*)
 * @param v (JSValue)
 * @return (bool)
 */
static inline bool put_result(JSValue* to, JSValue v) {
    if (v == JS_EXCEPTION)
        return false;
    *to = v;
    return true;
}

/**
 * Do DELELEM; false when it throws.
 * @param cx (JSContext*)
 * @param pc (const u16*)
 * @return (bool)
 */
static bool ins_delete(JSContext* cx, const u16* pc) {
    JSRuntime* rt = cx->rt;
    JSValue* regs = rt->fp->regs;
    FnCode* code  = rt->fp->code;

    PropKey k;
    if (js_is_nullish(R(2))) {
        jerr_type(cx, "Cannot convert undefined or null to object");
        return false;
    }
    if (!jv_to_key(cx, R(3), &k))
        return false;
    JSValue o = js_to_object(cx, R(2));
    int r     = o == JS_EXCEPTION ? -1 : jo_delete(cx, as_obj(o), k);
    if (r == 0 && code->strict && as_obj(o)->h.cls == C_PROXY) {
        jerr_key(cx, JS_TYPE_ERROR,
                 "'deleteProperty' on proxy: trap returned falsish for property '%s'", k);
        r = -1;
    } else if (r == 0 && code->strict) {
        Buf b = {0}, kb = {0};
        jv_describe(cx, o, &b);
        jv_describe(cx, key_is_symbol(k) ? k : js_int(0), &kb);
        if (!key_is_symbol(k)) {
            kb.n = 0;
            jstr_to_buf(rt, as_str(key_to_value(rt, k)), &kb);
        }
        jerr_type(cx, "Cannot delete property '" STR_FMT "' of " STR_FMT, STR_ARG(buf_str(&kb)),
                  STR_ARG(buf_str(&b)));
        buf_free(&b);
        buf_free(&kb);
        r = -1;
    }
    if (r < 0)
        return false;
    R(1) = js_bool(r);
    return true;
}

/**
 * Do IN; false when it throws.
 * @param cx (JSContext*)
 * @param pc (const u16*)
 * @return (bool)
 */
static bool ins_in(JSContext* cx, const u16* pc) {
    JSRuntime* rt = cx->rt;
    JSValue* regs = rt->fp->regs;

    PropKey k;
    if (!v_obj(R(3))) {
        Buf b = {0}, o = {0};
        if (v_obj(R(2)) || js_is_symbol(R(2)))
            jv_describe(cx, R(2), &b);
        else
            jstr_to_buf(rt, as_str(jv_to_str(cx, R(2))), &b);
        if (is_str(R(3)))
            jstr_to_buf(rt, as_str(R(3)), &o);
        else
            jv_describe(cx, R(3), &o);
        jerr_type(cx, "Cannot use 'in' operator to search for '" STR_FMT "' in " STR_FMT,
                  STR_ARG(buf_str(&b)), STR_ARG(buf_str(&o)));
        buf_free(&b);
        buf_free(&o);
        return false;
    }
    if (!jv_to_key(cx, R(2), &k))
        return false;
    int r = jo_has(cx, as_obj(R(3)), k);
    if (r < 0)
        return false;
    R(1) = js_bool(r);
    return true;
}

/**
 * Do PUTSUPER; false when it throws.
 * @param cx (JSContext*)
 * @param pc (const u16*)
 * @return (bool)
 */
static bool ins_put_super(JSContext* cx, const u16* pc) {
    JSRuntime* rt = cx->rt;
    JSValue* regs = rt->fp->regs;
    FnCode* code  = rt->fp->code;

    PropKey k;
    JSValue p = R(3);
    if (!jv_to_key(cx, R(2), &k))
        return false;
    if (!v_obj(p)) {
        jv_set(cx, JS_NULL, k, R(4), true);
        return false;
    }
    int r = jo_set(cx, as_obj(p), k, R(4), R(1));
    if (r == 0 && code->strict) {
        jerr_key(cx, JS_TYPE_ERROR, "Cannot assign to read only property '%s' of object", k);
        r = -1;
    }
    if (r < 0)
        return false;
    return true;
}

/**
 * Do an instruction on properties and prototypes; false when it throws.
 * @param cx (JSContext*)
 * @param pc (const u16*)
 * @return (bool)
 */
static bool ins_objects(JSContext* cx, const u16* pc) {
    JSRuntime* rt = cx->rt;
    Frame* fp     = rt->fp;
    JSValue* regs = fp->regs;
    switch (pc[0] & 0xFF) {
    case OP_COPYENV:
        R(1) = jh_copy_env(cx, (const Env*)vptr(R(1)));
        return true;
    case OP_INITELEM: {
        PropKey k;
        return jv_to_key(cx, R(2), &k) && jo_create_data(cx, as_obj(R(1)), k, R(3));
    }
    case OP_SUPERBASE:
        return put_result(&R(1), jo_get_proto(cx, as_obj(R(2))));
    case OP_SUPERCTOR:
        return put_result(&R(1), jo_get_proto(cx, as_obj(R(2))));

    case OP_GETSUPER: {
        PropKey k;
        JSValue p = R(2);
        if (!jv_to_key(cx, R(3), &k))
            return false;
        return put_result(&R(1),
                          v_obj(p) ? jo_get(cx, as_obj(p), k, R(4)) : jv_get(cx, JS_NULL, k));
    }
    case OP_PUTSUPER:
        return ins_put_super(cx, pc);
    case OP_DELELEM:
        return ins_delete(cx, pc);
    case OP_SETPROTO:
        if (v_obj(R(2)) || js_is_null(R(2)))
            jo_set_proto(cx, as_obj(R(1)), R(2));
        return true;
    case OP_COPYPROPS:
        return copy_props(cx, R(1), R(2), &R(3), pc[4]);
    case OP_PRIVIN: {
        u32 a;
        if (!v_obj(R(2))) {
            jerr_key(cx, JS_TYPE_ERROR,
                     "Cannot use 'in' operator to search for '%s' in a non-object", R(3));
            return false;
        }
        R(1) = js_bool(priv_find(R(2), R(3), &a) >= 0);
        return true;
    }
    case OP_IN:
        return ins_in(cx, pc);
    case OP_CHECKOBJ:
        if (!v_obj(R(1))) {
            jerr_value(cx, JS_TYPE_ERROR, "%s is not an object", R(1));
            return false;
        }
        return true;
    }
    return true;
}

/**
 * Do an instruction that converts, makes or throws a value; false when it throws.
 * @param cx (JSContext*)
 * @param pc (const u16*)
 * @return (bool)
 */
static bool ins_values(JSContext* cx, const u16* pc) {
    JSRuntime* rt = cx->rt;
    Frame* fp     = rt->fp;
    JSValue* regs = fp->regs;
    FnCode* code  = fp->code;
    switch (pc[0] & 0xFF) {
    case OP_EXP:
        return put_result(&R(1), jv_arith(cx, OP_EXP, R(2), R(3)));
    case OP_PLUS: {
        JSValue a = R(2);
        if (js_is_number(a)) {
            R(1) = a;
            return true;
        }
        f64 d;
        if (js_is_bigint(a)) {
            jerr_type(cx, "Cannot convert a BigInt value to a number");
            return false;
        }
        if (!jv_to_num(cx, a, &d))
            return false;
        R(1) = js_number(d);
        return true;
    }
    case OP_TOSTR:
        return put_result(&R(1), jh_to_piece(cx, R(2), X));
    case OP_JOIN:
        return put_result(&R(1), jstr_join_all(cx, &R(2), pc[3]));
    case OP_TOKEY: {
        PropKey k;
        if (pc[3] != 0xFFFF && js_is_nullish(R(3))) {
            get_elem(cx, R(3), R(2));
            return false;
        }
        if (!js_is_int(R(2))) {
            if (!jv_to_key(cx, R(2), &k))
                return false;
            R(1) = key_to_value(rt, k);
        } else
            R(1) = R(2);
        return true;
    }
    case OP_REQOBJ:
        if (UNLIKELY(js_is_nullish(R(1)))) {
            destructure_error(cx, R(1), code->consts[K(2)]);
            return false;
        }
        return true;
    case OP_NEWPRIV: {
        JSSymbol* s = gc_alloc(rt, sizeof(JSSymbol), T_SYMBOL);
        s->kind     = SYM_PRIVATE;
        s->desc     = code->consts[K(2)];
        R(1)        = vcell(s);
        return true;
    }

    case OP_THROWCONST:
        jerr_type(cx, "Assignment to constant variable.");
        return false;
    case OP_THROW:
        if (!js_is_error(R(1))) {
            rt->thrown    = R(1);
            rt->thrown_in = code->script;
            rt->thrown_at = jcode_offset(code, (u32)(pc - code->bc), false);
        }
        js_throw(cx, R(1));
        return false;
    case OP_THROWERR: {
        JSErrorType t = (JSErrorType)X;
        js_throw(cx, jerr_new(cx, t, code->consts[pc[1] | (u32)pc[2] << 16]));
        return false;
    }
    }
    return true;
}

/**
 * Do an instruction on globals or modules; false when it throws.
 * @param cx (JSContext*)
 * @param pc (const u16*)
 * @return (bool)
 */
static bool ins_globals(JSContext* cx, const u16* pc) {
    JSValue* regs = cx->rt->fp->regs;
    FnCode* code  = cx->rt->fp->code;
    switch (pc[0] & 0xFF) {
    case OP_GLOBALTHIS:
        R(1) = cx->global_this;
        return true;
    case OP_GETIMPORT: {
        JSValue* p = jm_import_slot(cx, code->script->mod, pc[2]);
        if (UNLIKELY(!p || !*p)) {
            tdz_error(cx, pc[3] == 0xFFFF ? 0 : code->consts[pc[3]]);
            return false;
        }
        R(1) = *p;
        return true;
    }
    case OP_INITLEX: {
        Box* b = lex_box(cx, code->consts[K(2)]);
        if (b)
            b->v = R(1);
        return true;
    }
    case OP_DECLGLOBALS:
        return jglobal_declare(cx, code, (ValArray*)vptr(code->consts[K(1)]),
                               code->script->is_eval);
    case OP_DELGLOBAL: {
        PropKey k = code->consts[K(2)];
        int r     = lex_box(cx, k) ? 0 : jo_delete(cx, cx->global, k);
        if (r < 0)
            return false;
        R(1) = js_bool(r);
        return true;
    }
    case OP_IMPORT:
        return put_result(&R(1), jm_dynamic_import(cx, code, R(2), R(3)));
    case OP_IMPORTMETA:
        return put_result(&R(1), jm_import_meta(cx, code->script->mod));
    case OP_MODENV:
        jm_set_env(code->script->mod, (Env*)vptr(R(1)));
        return true;
    }
    return true;
}

/**
 * Do an instruction that builds an array, class or other literal; false when it throws.
 * @param cx (JSContext*)
 * @param pc (const u16*)
 * @return (bool)
 */
static bool ins_literals(JSContext* cx, const u16* pc) {
    JSRuntime* rt = cx->rt;
    Frame* fp     = rt->fp;
    JSValue* regs = fp->regs;
    FnCode* code  = fp->code;
    switch (pc[0] & 0xFF) {
    case OP_NEWCLASS:
        return new_class(cx, &R(1), (FnCode*)vptr(code->consts[K(3)]), ENVP(pc[2]));
    case OP_METHOD:
        return define_method(cx, R(1), R(2), R(3), X);
    case OP_SETHOME:
        set_home(R(1), R(2));
        return true;
    case OP_SETNAME: {
        PropKey k;
        return jv_to_key(cx, R(2), &k) && jfn_set_name(cx, as_obj(R(1)), k,
                                                       X & MD_GET   ? "get "
                                                       : X & MD_SET ? "set "
                                                                    : NULL);
    }
    case OP_SETFIELDS:
        as_fn(R(1))->fields = R(2);
        as_fn(R(2))->fields = R(1);
        return true;
    case OP_RUNFIELDS:
        return vm_run_fields(cx, R(1), as_fn(R(2))) != JS_EXCEPTION;
    case OP_ARRHOLE:
        jo_array_push(cx, as_obj(R(1)), JS_EMPTY);
        return true;
    case OP_ARRSPREAD:
        return arr_spread(cx, as_obj(R(1)), R(2), X);
    case OP_REGEXP:
        return put_result(&R(1), regexp_literal(cx, code, K(2)));
    case OP_TEMPLATE:
        R(1) = template_object(cx, code, K(2));
        return true;

    case OP_ARGS: {
        ValArray* m = pc[3] == 0xFFFF ? NULL : (ValArray*)vptr(code->consts[pc[3]]);
        R(1) = vm_make_arguments(cx, fp->args, fp->argc, fp->fn, X, m ? (Env*)vptr(R(2)) : NULL, m);
        return true;
    }
    case OP_REST: {
        u32 n       = fp->argc > pc[2] ? fp->argc - pc[2] : 0;
        JSObject* a = jo_new_array(cx, n);
        if (n)
            memcpy(a->elems, fp->args + pc[2], (size_t)n * 8);
        a->nelems = a->len = n;
        R(1)               = vcell(a);
        return true;
    }
    }
    return true;
}

/**
 * Do a step of an iteration or destructuring; false when it throws.
 * @param cx (JSContext*)
 * @param pc (const u16*)
 * @return (bool)
 */
static bool ins_iteration(JSContext* cx, const u16* pc) {
    JSRuntime* rt = cx->rt;
    Frame* fp     = rt->fp;
    JSValue* regs = fp->regs;
    switch (pc[0] & 0xFF) {
    case OP_ITERSTEP: {
        JSValue* b = &R(2);
        if (b[2] == JS_TRUE) {
            R(1) = JS_UNDEFINED;
            return true;
        }
        JSValue v;
        b[2]  = JS_TRUE;
        int r = step_iter(cx, b, &v);
        if (r < 0)
            return false;
        if (r)
            b[2] = JS_FALSE;
        R(1) = r ? v : JS_UNDEFINED;
        return true;
    }
    case OP_ITERREST: {
        JSValue* b  = &R(2);
        JSObject* a = jo_new_array(cx, 0);
        R(1)        = vcell(a);
        while (b[2] != JS_TRUE) {
            JSValue v;
            b[2]  = JS_TRUE;
            int r = step_iter(cx, b, &v);
            if (r < 0)
                return false;
            if (!r)
                break;
            b[2] = JS_FALSE;
            jo_array_push(cx, a, v);
            if (UNLIKELY(--rt->budget < 0) && !jerr_interrupt(cx))
                return false;
        }
        return true;
    }
    case OP_FORIN:
        return put_result(&R(1), forin_start(cx, R(2)));
    case OP_ASYNCNEXT: {
        JSValue* b = &R(2);
        return put_result(&R(1), jv_call(cx, b[1], b[0], 0, NULL));
    }
    case OP_ITERDONE: {
        if (!v_obj(R(2))) {
            jerr_value(cx, JS_TYPE_ERROR, "Iterator result %s is not an object", R(2));
            return false;
        }
        JSValue d = jv_get(cx, R(2), AK(done));
        if (d == JS_EXCEPTION)
            return false;
        R(1) = js_bool(jv_truthy(d));
        return true;
    }
    case OP_ITERRET: {
        JSValue it = R(2), m = jv_get_method(cx, it, AK(return_));
        if (m == JS_EXCEPTION)
            return false;
        if (js_is_undefined(m)) {
            R(1) = JS_EMPTY;
            return true;
        }
        return put_result(&R(1), jv_call(cx, m, it, 0, NULL));
    }
    case OP_USING:
        return vm_add_resource(cx, as_obj(R(1)), R(2), X);
    case OP_DISPOSEERR: {
        R(2) = R(1) == js_int(1) ? vm_suppressed_error(cx, R(3), R(2)) : R(3);
        R(1) = js_int(1);
        return true;
    }
    case OP_WITHOBJ:
        return put_result(&R(1), js_to_object(cx, R(2)));
    }
    return true;
}

typedef bool (*Ins)(JSContext* cx, const u16* pc);

// clang-format off
static const Ins shared_ins[256] = {
    [OP_COPYENV] = ins_objects, [OP_INITELEM] = ins_objects, [OP_SUPERBASE] = ins_objects,
    [OP_SUPERCTOR] = ins_objects, [OP_GETSUPER] = ins_objects, [OP_PUTSUPER] = ins_objects,
    [OP_DELELEM] = ins_objects, [OP_SETPROTO] = ins_objects, [OP_COPYPROPS] = ins_objects,
    [OP_PRIVIN] = ins_objects, [OP_IN] = ins_objects, [OP_CHECKOBJ] = ins_objects,
    [OP_EXP] = ins_values, [OP_PLUS] = ins_values, [OP_TOSTR] = ins_values, [OP_JOIN] = ins_values,
    [OP_TOKEY] = ins_values, [OP_REQOBJ] = ins_values, [OP_NEWPRIV] = ins_values,
    [OP_GLOBALTHIS] = ins_globals, [OP_GETIMPORT] = ins_globals, [OP_THROWCONST] = ins_values,
    [OP_THROW] = ins_values, [OP_THROWERR] = ins_values, [OP_INITLEX] = ins_globals,
    [OP_DECLGLOBALS] = ins_globals, [OP_DELGLOBAL] = ins_globals, [OP_IMPORT] = ins_globals,
    [OP_IMPORTMETA] = ins_globals, [OP_MODENV] = ins_globals,
    [OP_NEWCLASS] = ins_literals, [OP_METHOD] = ins_literals, [OP_SETHOME] = ins_literals,
    [OP_SETNAME] = ins_literals, [OP_SETFIELDS] = ins_literals, [OP_RUNFIELDS] = ins_literals,
    [OP_ARRHOLE] = ins_literals, [OP_ARRSPREAD] = ins_literals, [OP_REGEXP] = ins_literals,
    [OP_TEMPLATE] = ins_literals, [OP_ARGS] = ins_literals, [OP_REST] = ins_literals,
    [OP_ITERSTEP] = ins_iteration, [OP_ITERREST] = ins_iteration, [OP_FORIN] = ins_iteration,
    [OP_ASYNCNEXT] = ins_iteration, [OP_ITERDONE] = ins_iteration, [OP_ITERRET] = ins_iteration,
    [OP_USING] = ins_iteration, [OP_DISPOSEERR] = ins_iteration, [OP_WITHOBJ] = ins_iteration,
};
// clang-format on

/**
 * The function that does an instruction completely; NULL for those that have none.
 * @param op (u8)
 * @return (void*)
 */
void* jh_instruction(u8 op) { return (void*)shared_ins[op]; }

/**
 * Interpret bytecode until the frame that entered from C returns, suspends or throws.
 * @param cx (JSContext*)
 * @param from (const JitExit*) how compiled code just left, or NULL to begin at the frame's pc
 * @return (JSValue)
 */
static JSValue run(JSContext* cx, const JitExit* from) {
    static const void* const labels[256] = {
#define LABEL(n, f) [OP_##n] = &&L_##n,
        OPS(LABEL)};
    static const void* const back[256] = {[0 ... 255] = &&L_BACK};
    const void* const* disp            = labels;
    JSRuntime* rt                      = cx->rt;
    Frame* fp                          = rt->fp;
    JSValue *regs = fp->regs, handed = JS_UNDEFINED;
    FnCode* code  = fp->code;
    const u16* pc = fp->pc;
    JitExit out   = from ? *from : (JitExit){0};
    void* native;
    cx = fp->cx;
    if (from)
        goto left_native;
    if (UNLIKELY(rt->has_exc))
        THROW();
    if (UNLIKELY(--rt->budget < 0) && !jerr_interrupt(cx))
        THROW();
    if (pc != code->bc)
        goto L_BACK;

called:
    if (code->jit_entry || (UNLIKELY((code->hot -= CALL_HEAT) < 0) && heat_up(code))) {
        native = code->jit_entry;
        goto enter_native;
    }
    goto* disp[pc[0] & 0xFF];

L_BACK:
    disp   = labels;
    native = jit_entry_at(code, (u32)(pc - code->bc));
    if (!native)
        goto* disp[pc[0] & 0xFF];
enter_native:
    out = jit_enter(rt, native, handed);
    if (out.reason == JX_RETURN)
        return out.v;
left_native:
    {
        fp   = rt->fp;
        regs = fp->regs;
        code = fp->code;
        cx   = fp->cx;
        pc   = fp->pc;
        switch (out.reason) {
        case JX_THROW:
            THROW();
        case JX_LEAVE:
            handed = out.v;
            goto leave_native;
        case JX_BAIL:
            jit_bailed(code, (u16*)(uintptr_t)pc);
            break;
        case JX_STEP:
            disp = back;
            break;
        default:
            if (pc == code->bc && !code->jit_entry)
                goto called;
        }
        goto* labels[pc[0] & 0xFF];
    }

L_NOP:
    NEXT(1);
L_MOVE:
    R(1) = R(2);
    NEXT(3);
L_LOADK:
    R(1) = code->consts[K(2)];
    NEXT(3);
L_LOADI:
    R(1) = js_int((i16)pc[2]);
    NEXT(3);
L_LOADV:
    R(1) = pc[2];
    NEXT(3);
L_FILLUNDEF:
    for (u32 i = 0; i < pc[2]; i++)
        regs[pc[1] + i] = JS_UNDEFINED;
    NEXT(3);
L_CHECKTDZ:
    if (UNLIKELY(!R(1))) {
        SAVE();
        tdz_error(cx, code->consts[K(2)]);
        THROW();
    }
    NEXT(3);
L_NEWENV:
    {
        SAVE();
        u32 n     = pc[3];
        Env* e    = gc_alloc(rt, sizeof(Env) + n * 8, T_ENV);
        e->h.aux  = n;
        e->parent = ENVP(pc[2]);
        if (X)
            for (u32 i = 0; i < n; i++)
                e->v[i] = JS_UNDEFINED;
        R(1) = vcell(e);
        NEXT(4);
    }
L_GETENV:
    {
        Env* e = (Env*)vptr(R(2));
        for (u32 h = X; h; h--)
            e = e->parent;
        R(1) = e->v[pc[3]];
        NEXT(4);
    }
L_GETENVC:
    {
        Env* e = (Env*)vptr(R(2));
        for (u32 h = X; h; h--)
            e = e->parent;
        JSValue v = e->v[pc[3]];
        if (UNLIKELY(!v)) {
            SAVE();
            tdz_error(cx, pc[4] == 0xFFFF ? 0 : code->consts[pc[4]]);
            THROW();
        }
        R(1) = v;
        NEXT(5);
    }
L_PUTENV:
    {
        Env* e = (Env*)vptr(R(1));
        for (u32 h = X; h; h--)
            e = e->parent;
        e->v[pc[2]] = R(3);
        NEXT(4);
    }
L_PUTENVC:
    {
        Env* e = (Env*)vptr(R(1));
        for (u32 h = X; h; h--)
            e = e->parent;
        if (UNLIKELY(!e->v[pc[2]])) {
            SAVE();
            tdz_error(cx, pc[4] == 0xFFFF ? 0 : code->consts[pc[4]]);
            THROW();
        }
        e->v[pc[2]] = R(3);
        NEXT(5);
    }
L_TOSTR:
    if (v_str(R(2)) || (X && js_is_int(R(2)))) {
        R(1) = R(2);
        NEXT(3);
    }
    goto L_JOIN;
L_COPYENV:
L_JOIN:
L_INITELEM:
L_SUPERBASE:
L_SUPERCTOR:
L_GETSUPER:
L_PUTSUPER:
L_DELELEM:
L_SETPROTO:
L_COPYPROPS:
L_PRIVIN:
L_IN:
L_CHECKOBJ:
L_EXP:
L_PLUS:
L_TOKEY:
L_REQOBJ:
L_NEWPRIV:
L_GLOBALTHIS:
L_GETIMPORT:
L_THROWCONST:
L_THROW:
L_THROWERR:
L_INITLEX:
L_DECLGLOBALS:
L_DELGLOBAL:
L_IMPORT:
L_IMPORTMETA:
L_MODENV:
L_NEWCLASS:
L_METHOD:
L_SETHOME:
L_SETNAME:
L_SETFIELDS:
L_RUNFIELDS:
L_ARRHOLE:
L_ARRSPREAD:
L_REGEXP:
L_TEMPLATE:
L_ARGS:
L_REST:
L_ITERSTEP:
L_ITERREST:
L_FORIN:
L_ASYNCNEXT:
L_ITERDONE:
L_ITERRET:
L_USING:
L_DISPOSEERR:
L_WITHOBJ:
    {
        u8 op = (u8)pc[0];
        SAVE();
        if (UNLIKELY(!shared_ins[op](cx, pc)))
            THROW();
        NEXT(jit_ins_len[op]);
    }
L_GETGLOBAL:
L_TYPEOFGLOBAL:
    {
        IC* ic = &code->ics[K(2)];
        if (LIKELY(ic->kind == IC_BOX && ic->box->v)) {
            R(1) = ic->box->v;
            NEXT(3);
        }
        if (LIKELY(ic->kind == IC_OWN && ic->shape == cx->global->shape &&
                   ic->epoch == rt->epoch)) {
            R(1) = cx->global->slots[ic->slot];
            NEXT(3);
        }
        SETX(1, get_global(cx, ic, (pc[0] & 0xFF) == OP_TYPEOFGLOBAL));
        NEXT(3);
    }
L_PUTGLOBAL:
    {
        IC* ic = &code->ics[K(2)];
        if (LIKELY(ic->kind == IC_BOX && ic->box->v)) {
            ic->box->v = R(1);
            NEXT(3);
        }
        if (LIKELY(ic->kind == IC_OWN && ic->shape == cx->global->shape &&
                   ic->epoch == rt->epoch)) {
            cx->global->slots[ic->slot] = R(1);
            NEXT(3);
        }
        CHK(put_global(cx, ic, R(1), code->strict));
        NEXT(3);
    }
#define GET_CACHED(OK, SLOTS, SET_THIS)                                                            \
    JSValue v    = R(2);                                                                           \
    const IC* ic = &code->ics[pc[3]];                                                              \
    if (LIKELY(IS_PTR(v) && as_obj(v)->shape == ic->shape && (OK))) {                              \
        JSValue r = (SLOTS)[ic->slot];                                                             \
        if (LIKELY(r != 0)) {                                                                      \
            SET_THIS;                                                                              \
            R(1) = r;                                                                              \
            NEXT(4);                                                                               \
        }                                                                                          \
    }
L_GETFIELD1:
    {
        GET_CACHED(ic->kind == IC_OWN, as_obj(v)->slots, (void)0) goto L_GETFIELD;
    }
L_GETFIELD2:
    {
        GET_CACHED(ic->kind == IC_PROTO && ic->epoch == rt->epoch, ic->holder->slots, (void)0)
        goto L_GETFIELD;
    }
L_GETFIELD:
    {
        IC* ic    = &code->ics[K(3)];
        JSValue v = R(2);
        SAVE();
        QUICKEN(OP_GETFIELD);
        JSValue r = get_field(cx, ic, v);
        if (UNLIKELY(r == JS_EXCEPTION))
            THROW();
        QUICKEN(!v_obj(v)              ? OP_GETFIELD
                : ic->kind == IC_OWN   ? OP_GETFIELD1
                : ic->kind == IC_PROTO ? OP_GETFIELD2
                                       : OP_GETFIELD);
        R(1) = r;
        NEXT(4);
    }
L_GETMETH1:
    {
        GET_CACHED(ic->kind == IC_OWN, as_obj(v)->slots, regs[pc[1] + 1] = v) goto L_GETMETH;
    }
L_GETMETH2:
    {
        GET_CACHED(ic->kind == IC_PROTO && ic->epoch == rt->epoch, ic->holder->slots,
                   regs[pc[1] + 1] = v)
        goto L_GETMETH;
    }
L_GETMETH3:
    {
        JSValue v = R(2), sp = cx->in[I_StringPrototype];
        const IC* ic = &code->ics[pc[3]];
        if (LIKELY(IS_PTR(v) && vptr(v)->type == T_STRING && v_obj(sp) &&
                   as_obj(sp)->shape == ic->shape && ic->kind == IC_OWN)) {
            JSValue r = as_obj(sp)->slots[ic->slot];
            if (LIKELY(r != 0)) {
                regs[pc[1] + 1] = v;
                R(1)            = r;
                NEXT(4);
            }
        }
        goto L_GETMETH;
    }
L_GETMETH:
    {
        IC* ic    = &code->ics[K(3)];
        JSValue v = R(2);
        SAVE();
        QUICKEN(OP_GETMETH);
        JSValue r = get_field(cx, ic, v);
        if (UNLIKELY(r == JS_EXCEPTION))
            THROW();
        QUICKEN(is_str(v)              ? (ic->kind == IC_OWN ? OP_GETMETH3 : OP_GETMETH)
                : !v_obj(v)            ? OP_GETMETH
                : ic->kind == IC_OWN   ? OP_GETMETH1
                : ic->kind == IC_PROTO ? OP_GETMETH2
                                       : OP_GETMETH);
        regs[pc[1] + 1] = v;
        R(1)            = r;
        NEXT(4);
    }
L_GETLEN:
    {
        JSValue v = R(2);
        if (LIKELY(js_is_cell(v))) {
            if (vptr(v)->type == T_OBJECT) {
                if (vptr(v)->cls == C_ARRAY) {
                    R(1) = jv_i64(as_obj(v)->len);
                    NEXT(4);
                }
                IC* ic = &code->ics[K(3)];
                if (as_obj(v)->shape == ic->shape && ic->kind == IC_OWN &&
                    as_obj(v)->slots[ic->slot]) {
                    R(1) = as_obj(v)->slots[ic->slot];
                    NEXT(4);
                }
                SETX(1, as_obj(v)->shape == ic->shape ? cached_get(cx, ic, v)
                                                      : slow_get_field(cx, ic, v));
                NEXT(4);
            }
            if (vptr(v)->type == T_STRING) {
                R(1) = js_int((i32)jstr_len(as_str(v)));
                NEXT(4);
            }
        }
        SETX(1, jv_get(cx, v, AK(length)));
        NEXT(4);
    }
L_PUTFIELD1:
    {
        JSValue v    = R(1);
        const IC* ic = &code->ics[pc[3]];
        if (LIKELY(IS_PTR(v) && as_obj(v)->shape == ic->shape && ic->kind == IC_OWN)) {
            as_obj(v)->slots[ic->slot] = R(2);
            NEXT(4);
        }
        goto L_PUTFIELD;
    }
L_PUTFIELD2:
    {
        JSValue v = R(1);
        IC* ic    = &code->ics[pc[3]];
        if (LIKELY(IS_PTR(v) && as_obj(v)->shape == ic->shape && ic->kind == IC_ADD &&
                   ic->epoch == rt->epoch && !(vptr(v)->flags & (OF_NOEXT | OF_ISPROTO)))) {
            SAVE();
            add_slot(cx, as_obj(v), ic, R(2));
            NEXT(4);
        }
        goto L_PUTFIELD;
    }
L_PUTFIELD:
    {
        IC* ic = &code->ics[K(3)];
        SAVE();
        QUICKEN(OP_PUTFIELD);
        if (UNLIKELY(put_field(cx, ic, R(1), R(2), code->strict) < 0))
            THROW();
        QUICKEN(!v_obj(R(1))         ? OP_PUTFIELD
                : ic->kind == IC_OWN ? OP_PUTFIELD1
                : ic->kind == IC_ADD ? OP_PUTFIELD2
                                     : OP_PUTFIELD);
        NEXT(4);
    }
L_INITFIELD:
    {
        JSObject* o = as_obj(R(1));
        IC* ic      = &code->ics[K(3)];
        SAVE();
        if (LIKELY(o->shape == ic->shape && ic->kind == IC_ADD)) {
            add_slot(cx, o, ic, R(2));
            NEXT(4);
        }
        if (UNLIKELY(!init_field(cx, ic, o, R(2))))
            THROW();
        NEXT(4);
    }
L_GETELEM:
    {
        JSValue o = R(2), k = R(3);
        if (LIKELY(js_is_int(k) && v_obj(o))) {
            JSObject* a = as_obj(o);
            u32 i       = (u32)js_as_int(k);
            if (LIKELY(!(a->h.flags & (OF_EXOTIC | OF_SPARSE)) && i < a->nelems && a->elems[i])) {
                if (UNLIKELY(X))
                    NOTE(FB_ELEM_ANY);
                R(1) = a->elems[i];
                NEXT(4);
            }
            JSValue r;
            if (a->h.cls == C_TYPEDARRAY && jt_get_fast((JSTyped*)a, i, &r)) {
                if (X != 1 + ((JSTyped*)a)->type)
                    NOTE_KIND(1 + ((JSTyped*)a)->type);
                R(1) = r;
                NEXT(4);
            }
        }
        if (js_is_int(k) && is_str(o) && (u32)js_as_int(k) < jstr_len(as_str(o))) {
            if (X != FB_ELEM_STRING)
                NOTE_KIND(FB_ELEM_STRING);
            SETX(1, jh_char_at(cx, o, k));
            NEXT(4);
        }
        if (X || !js_is_int(k) || !js_is_cell(o))
            NOTE(FB_ELEM_ANY);
        SETX(1, get_elem(cx, o, k));
        NEXT(4);
    }
L_PUTELEM:
    {
        JSValue o = R(1), k = R(2);
        if (LIKELY(js_is_int(k) && v_obj(o))) {
            JSObject* a = as_obj(o);
            u32 i       = (u32)js_as_int(k);
            if (LIKELY(!(a->h.flags & (OF_EXOTIC | OF_SPARSE)) && i < a->nelems && a->elems[i] &&
                       !(a->h.flags2 & OF2_ELEMS_FROZEN))) {
                if (UNLIKELY(X))
                    NOTE(FB_ELEM_ANY);
                a->elems[i] = R(3);
                NEXT(4);
            }
            if (a->h.cls == C_TYPEDARRAY && jt_put_fast((JSTyped*)a, i, R(3))) {
                if (X != 1 + ((JSTyped*)a)->type)
                    NOTE_KIND(1 + ((JSTyped*)a)->type);
                NEXT(4);
            }
        }
        if (X || !js_is_int(k) || !js_is_cell(o))
            NOTE(FB_ELEM_ANY);
        SAVE();
        if (UNLIKELY(put_elem(cx, o, k, R(3), code->strict) < 0))
            THROW();
        NEXT(4);
    }
L_GETPRIV:
    SETX(1, get_priv(cx, &code->ics[K(4)], R(2), R(3)));
    NEXT(5);
L_PUTPRIV:
    CHK(put_priv(cx, &code->ics[K(4)], R(1), R(2), R(3)));
    NEXT(5);
L_DEFPRIV:
    CHK(pc[4] != 0xFFFF ? def_priv_field(cx, &code->ics[pc[4]], R(1), R(2), R(3), X)
                        : def_priv(cx, R(1), R(2), R(3), X));
    NEXT(5);
#define ARITH(NAME, INT_EXPR, OPR)                                                                 \
    L_##NAME : {                                                                                   \
        JSValue a = R(2), b = R(3);                                                                \
        if (LIKELY(BOTH_INT(a, b))) {                                                              \
            i32 r;                                                                                 \
            if (LIKELY(!INT_EXPR(js_as_int(a), js_as_int(b), &r))) {                               \
                R(1) = js_int(r);                                                                  \
                NEXT(4);                                                                           \
            }                                                                                      \
        }                                                                                          \
        if (LIKELY(BOTH_NUM(a, b))) {                                                              \
            NOTE(FB_DOUBLE);                                                                       \
            R(1) = jnum(js_as_number(a) OPR js_as_number(b));                                      \
            NEXT(4);                                                                               \
        }                                                                                          \
        NOTE(FB_OTHER);                                                                            \
        SETX(1, OP_##NAME == OP_ADD ? jv_add(cx, a, b) : jv_arith(cx, OP_##NAME, a, b));           \
        NEXT(4);                                                                                   \
    }
    ARITH(ADD, __builtin_add_overflow, +)
    ARITH(SUB, __builtin_sub_overflow, -)
L_MUL:
    {
        JSValue a = R(2), b = R(3);
        if (LIKELY(BOTH_INT(a, b))) {
            i64 r = (i64)js_as_int(a) * js_as_int(b);
            if (LIKELY(r == (i32)r && (r || (js_as_int(a) | js_as_int(b)) >= 0))) {
                R(1) = js_int((i32)r);
                NEXT(4);
            }
        }
        if (LIKELY(BOTH_NUM(a, b))) {
            NOTE(FB_DOUBLE);
            R(1) = jnum(js_as_number(a) * js_as_number(b));
            NEXT(4);
        }
        NOTE(FB_OTHER);
        SETX(1, jv_arith(cx, OP_MUL, a, b));
        NEXT(4);
    }
L_DIV:
    {
        JSValue a = R(2), b = R(3);
        if (LIKELY(BOTH_NUM(a, b))) {
            R(1) = jnum(js_as_number(a) / js_as_number(b));
            NEXT(4);
        }
        NOTE(FB_OTHER);
        SETX(1, jv_arith(cx, OP_DIV, a, b));
        NEXT(4);
    }
L_MOD:
    {
        JSValue a = R(2), b = R(3);
        if (LIKELY(BOTH_INT(a, b) && js_as_int(a) >= 0 && js_as_int(b) > 0)) {
            R(1) = js_int(js_as_int(a) % js_as_int(b));
            NEXT(4);
        }
        NOTE(BOTH_NUM(a, b) ? FB_DOUBLE : FB_OTHER);
        SETX(1, jv_arith(cx, OP_MOD, a, b));
        NEXT(4);
    }
#define BITOP(NAME, EXPR)                                                                          \
    L_##NAME : {                                                                                   \
        JSValue a = R(2), b = R(3);                                                                \
        if (LIKELY(BOTH_NUM(a, b))) {                                                              \
            i32 x = js_is_int(a) ? js_as_int(a) : jv_f64_to_i32(js_as_double(a)),                  \
                y = js_is_int(b) ? js_as_int(b) : jv_f64_to_i32(js_as_double(b));                  \
            R(1)  = EXPR;                                                                          \
            NEXT(4);                                                                               \
        }                                                                                          \
        NOTE(FB_OTHER);                                                                            \
        SETX(1, jv_arith(cx, OP_##NAME, a, b));                                                    \
        NEXT(4);                                                                                   \
    }
    BITOP(BAND, js_int(x & y))
    BITOP(BOR, js_int(x | y))
    BITOP(BXOR, js_int(x ^ y))
    BITOP(SHL, js_int((i32)((u32)x << (y & 31))))
    BITOP(SHR, js_int(x >> (y & 31)))
    BITOP(USHR, unsigned_result((u16*)(uintptr_t)pc, (u32)x >> (y & 31)))
#define COMPARE(NAME, OPR)                                                                         \
    L_##NAME : {                                                                                   \
        JSValue a = R(2), b = R(3);                                                                \
        if (LIKELY(BOTH_INT(a, b))) {                                                              \
            R(1) = js_bool(js_as_int(a) OPR js_as_int(b));                                         \
            NEXT(4);                                                                               \
        }                                                                                          \
        if (LIKELY(BOTH_NUM(a, b))) {                                                              \
            NOTE(FB_DOUBLE);                                                                       \
            R(1) = js_bool(js_as_number(a) OPR js_as_number(b));                                   \
            NEXT(4);                                                                               \
        }                                                                                          \
        SAVE();                                                                                    \
        NOTE(FB_OTHER);                                                                            \
        int r = cmp_slow(cx, OP_##NAME, a, b);                                                     \
        if (UNLIKELY(r < 0))                                                                       \
            THROW();                                                                               \
        R(1) = js_bool(r);                                                                         \
        NEXT(4);                                                                                   \
    }                                                                                              \
    L_J##NAME : {                                                                                  \
        JSValue a = R(1), b = R(2);                                                                \
        if (LIKELY(BOTH_INT(a, b))) {                                                              \
            if (js_as_int(a) OPR js_as_int(b))                                                     \
                JUMP(3);                                                                           \
            NEXT(5);                                                                               \
        }                                                                                          \
        if (LIKELY(BOTH_NUM(a, b))) {                                                              \
            NOTE(FB_DOUBLE);                                                                       \
            if (js_as_number(a) OPR js_as_number(b))                                               \
                JUMP(3);                                                                           \
            NEXT(5);                                                                               \
        }                                                                                          \
        SAVE();                                                                                    \
        NOTE(FB_OTHER);                                                                            \
        int r = cmp_slow(cx, OP_##NAME, a, b);                                                     \
        if (UNLIKELY(r < 0))                                                                       \
            THROW();                                                                               \
        if (r)                                                                                     \
            JUMP(3);                                                                               \
        NEXT(5);                                                                                   \
    }                                                                                              \
    L_JN##NAME : {                                                                                 \
        JSValue a = R(1), b = R(2);                                                                \
        if (LIKELY(BOTH_INT(a, b))) {                                                              \
            if (!(js_as_int(a) OPR js_as_int(b)))                                                  \
                JUMP(3);                                                                           \
            NEXT(5);                                                                               \
        }                                                                                          \
        if (LIKELY(BOTH_NUM(a, b))) {                                                              \
            NOTE(FB_DOUBLE);                                                                       \
            if (!(js_as_number(a) OPR js_as_number(b)))                                            \
                JUMP(3);                                                                           \
            NEXT(5);                                                                               \
        }                                                                                          \
        SAVE();                                                                                    \
        NOTE(FB_OTHER);                                                                            \
        int r = cmp_slow(cx, OP_##NAME, a, b);                                                     \
        if (UNLIKELY(r < 0))                                                                       \
            THROW();                                                                               \
        if (!r)                                                                                    \
            JUMP(3);                                                                               \
        NEXT(5);                                                                                   \
    }                                                                                              \
    L_J##NAME##I : {                                                                               \
        JSValue a = R(1);                                                                          \
        i32 b     = (i16)pc[2];                                                                    \
        if (LIKELY(js_is_int(a))) {                                                                \
            if (js_as_int(a) OPR b)                                                                \
                JUMP(3);                                                                           \
            NEXT(5);                                                                               \
        }                                                                                          \
        if (LIKELY(js_is_number(a))) {                                                             \
            NOTE(FB_DOUBLE);                                                                       \
            if (js_as_double(a) OPR b)                                                             \
                JUMP(3);                                                                           \
            NEXT(5);                                                                               \
        }                                                                                          \
        SAVE();                                                                                    \
        NOTE(FB_OTHER);                                                                            \
        int r = cmp_slow(cx, OP_##NAME, a, js_int(b));                                             \
        if (UNLIKELY(r < 0))                                                                       \
            THROW();                                                                               \
        if (r)                                                                                     \
            JUMP(3);                                                                               \
        NEXT(5);                                                                                   \
    }                                                                                              \
    L_JN##NAME##I : {                                                                              \
        JSValue a = R(1);                                                                          \
        i32 b     = (i16)pc[2];                                                                    \
        if (LIKELY(js_is_int(a))) {                                                                \
            if (!(js_as_int(a) OPR b))                                                             \
                JUMP(3);                                                                           \
            NEXT(5);                                                                               \
        }                                                                                          \
        if (LIKELY(js_is_number(a))) {                                                             \
            NOTE(FB_DOUBLE);                                                                       \
            if (!(js_as_double(a) OPR b))                                                          \
                JUMP(3);                                                                           \
            NEXT(5);                                                                               \
        }                                                                                          \
        SAVE();                                                                                    \
        NOTE(FB_OTHER);                                                                            \
        int r = cmp_slow(cx, OP_##NAME, a, js_int(b));                                             \
        if (UNLIKELY(r < 0))                                                                       \
            THROW();                                                                               \
        if (!r)                                                                                    \
            JUMP(3);                                                                               \
        NEXT(5);                                                                                   \
    }
    COMPARE(LT, <)
    COMPARE(LE, <=)
    COMPARE(GT, >)
    COMPARE(GE, >=)
L_EQ:
    {
        SAVE();
        int r = loose_eq(cx, R(2), R(3));
        if (r < 0)
            THROW();
        R(1) = js_bool(r);
        NEXT(4);
    }
L_NE:
    {
        SAVE();
        int r = loose_eq(cx, R(2), R(3));
        if (r < 0)
            THROW();
        R(1) = js_bool(!r);
        NEXT(4);
    }
L_SEQ:
    R(1) = js_bool(strict_eq(R(2), R(3)));
    NEXT(4);
L_SNE:
    R(1) = js_bool(!strict_eq(R(2), R(3)));
    NEXT(4);
L_JEQ:
    {
        SAVE();
        int r = loose_eq(cx, R(1), R(2));
        if (r < 0)
            THROW();
        if (r)
            JUMP(3);
        NEXT(5);
    }
L_JNE:
    {
        SAVE();
        int r = loose_eq(cx, R(1), R(2));
        if (r < 0)
            THROW();
        if (!r)
            JUMP(3);
        NEXT(5);
    }
L_JSEQ:
    {
        JSValue a = R(1), b = R(2);
        if (strict_eq(a, b))
            JUMP(3);
        NEXT(5);
    }
L_JSNE:
    {
        JSValue a = R(1), b = R(2);
        if (!strict_eq(a, b))
            JUMP(3);
        NEXT(5);
    }
L_JSEQV:
    if (R(1) == pc[2])
        JUMP(3);
    NEXT(5);
L_JSNEV:
    if (R(1) != pc[2])
        JUMP(3);
    NEXT(5);
L_JSEQI:
    {
        JSValue a = R(1);
        if (a == js_int((i16)pc[2]) || (js_is_double(a) && js_as_double(a) == (i16)pc[2]))
            JUMP(3);
        NEXT(5);
    }
L_JSNEI:
    {
        JSValue a = R(1);
        if (a != js_int((i16)pc[2]) && !(js_is_double(a) && js_as_double(a) == (i16)pc[2]))
            JUMP(3);
        NEXT(5);
    }
L_INSTANCEOF:
    {
        SAVE();
        int r = jv_instanceof(cx, R(2), R(3));
        if (r < 0)
            THROW();
        R(1) = js_bool(r);
        NEXT(4);
    }

#define ARITHI(NAME, BASE, INT_EXPR, OPR)                                                          \
    L_##NAME : {                                                                                   \
        JSValue a = R(2);                                                                          \
        i32 b     = (i16)pc[3], r;                                                                 \
        if (LIKELY(js_is_int(a)) && LIKELY(!INT_EXPR(js_as_int(a), b, &r))) {                      \
            R(1) = js_int(r);                                                                      \
            NEXT(4);                                                                               \
        }                                                                                          \
        if (LIKELY(js_is_number(a))) {                                                             \
            NOTE(FB_DOUBLE);                                                                       \
            R(1) = jnum(js_as_number(a) OPR b);                                                    \
            NEXT(4);                                                                               \
        }                                                                                          \
        NOTE(FB_OTHER);                                                                            \
        SETX(1, BASE == OP_ADD ? jv_add(cx, a, js_int(b)) : jv_arith(cx, BASE, a, js_int(b)));     \
        NEXT(4);                                                                                   \
    }
    ARITHI(ADDI, OP_ADD, __builtin_add_overflow, +)
    ARITHI(SUBI, OP_SUB, __builtin_sub_overflow, -)
L_MULI:
    {
        JSValue a = R(2);
        i32 b     = (i16)pc[3];
        if (LIKELY(js_is_int(a))) {
            i64 r = (i64)js_as_int(a) * b;
            if (LIKELY(r == (i32)r && (r || (js_as_int(a) | (i16)pc[3]) >= 0))) {
                R(1) = js_int((i32)r);
                NEXT(4);
            }
        }
        if (LIKELY(js_is_number(a))) {
            NOTE(FB_DOUBLE);
            R(1) = jnum(js_as_number(a) * b);
            NEXT(4);
        }
        NOTE(FB_OTHER);
        SETX(1, jv_arith(cx, OP_MUL, a, js_int(b)));
        NEXT(4);
    }
#define BITOPI(NAME, BASE, EXPR)                                                                   \
    L_##NAME : {                                                                                   \
        JSValue a = R(2);                                                                          \
        i32 y     = (i16)pc[3];                                                                    \
        if (LIKELY(js_is_number(a))) {                                                             \
            i32 x = js_is_int(a) ? js_as_int(a) : jv_f64_to_i32(js_as_double(a));                  \
            R(1)  = EXPR;                                                                          \
            NEXT(4);                                                                               \
        }                                                                                          \
        NOTE(FB_OTHER);                                                                            \
        SETX(1, jv_arith(cx, BASE, a, js_int(y)));                                                 \
        NEXT(4);                                                                                   \
    }
    BITOPI(BANDI, OP_BAND, js_int(x & y))
    BITOPI(BORI, OP_BOR, js_int(x | y))
    BITOPI(SHLI, OP_SHL, js_int((i32)((u32)x << (y & 31))))
    BITOPI(SHRI, OP_SHR, js_int(x >> (y & 31)))
    BITOPI(USHRI, OP_USHR, unsigned_result((u16*)(uintptr_t)pc, (u32)x >> (y & 31)))
L_NEG:
    {
        JSValue a = R(2);
        if (LIKELY(js_is_int(a) && js_as_int(a) && js_as_int(a) != INT32_MIN)) {
            R(1) = js_int(-js_as_int(a));
            NEXT(3);
        }
        if (js_is_number(a)) {
            NOTE(FB_DOUBLE);
            R(1) = jnum(-js_as_number(a));
            NEXT(3);
        }
        NOTE(FB_OTHER);
        SETX(1, num_slow(cx, OP_NEG, a));
        NEXT(3);
    }
L_NOT:
    R(1) = js_bool(!jv_truthy(R(2)));
    NEXT(3);
L_BNOT:
    if (UNLIKELY(!js_is_number(R(2))))
        NOTE(FB_OTHER);
    SETX(1, js_is_int(R(2)) ? js_int(~js_as_int(R(2))) : num_slow(cx, OP_BNOT, R(2)));
    NEXT(3);
L_INC:
    {
        JSValue a = R(2);
        if (LIKELY(js_is_int(a) && js_as_int(a) != INT32_MAX)) {
            R(1) = js_int(js_as_int(a) + 1);
            NEXT(3);
        }
        NOTE(js_is_number(a) ? FB_DOUBLE : FB_OTHER);
        SETX(1, num_slow(cx, OP_INC, a));
        NEXT(3);
    }
L_DEC:
    {
        JSValue a = R(2);
        if (LIKELY(js_is_int(a) && js_as_int(a) != INT32_MIN)) {
            R(1) = js_int(js_as_int(a) - 1);
            NEXT(3);
        }
        NOTE(js_is_number(a) ? FB_DOUBLE : FB_OTHER);
        SETX(1, num_slow(cx, OP_DEC, a));
        NEXT(3);
    }
L_TONUMERIC:
    if (LIKELY(js_is_number(R(2)))) {
        R(1) = R(2);
        NEXT(3);
    }
    SETX(1, jv_to_numeric(cx, R(2)));
    NEXT(3);
L_TYPEOF:
    R(1) = jv_typeof(cx, R(2));
    NEXT(3);
L_JMP:
    JUMP(1);
L_LOOP:
    if (UNLIKELY(--rt->budget < 0)) {
        SAVE();
        if (!jerr_interrupt(cx))
            THROW();
    }
    if (UNLIKELY(--code->hot < 0) && (native = loop_entry(code, (u32)(pc - code->bc)))) {
        rt->budget++;
        goto enter_native;
    }
    NEXT(1);
L_JT:
    {
        JSValue v = R(1);
        if (js_is_bool(v) ? v == JS_TRUE : jv_truthy(v))
            JUMP(2);
        NEXT(4);
    }
L_JF:
    {
        JSValue v = R(1);
        if (js_is_bool(v) ? v == JS_FALSE : !jv_truthy(v))
            JUMP(2);
        NEXT(4);
    }
L_JNULLISH:
    if (js_is_nullish(R(1)))
        JUMP(2);
    NEXT(4);
L_JNNULLISH:
    if (!js_is_nullish(R(1)))
        JUMP(2);
    NEXT(4);
L_JUNDEF:
    if (js_is_undefined(R(1)))
        JUMP(2);
    NEXT(4);
L_JNUNDEF:
    if (!js_is_undefined(R(1)))
        JUMP(2);
    NEXT(4);
L_JEMPTY:
    if (!R(1))
        JUMP(2);
    NEXT(4);

    {
        JSValue f, nt, this_val, *args, res;
        FnCode* callee;
        u32 argc, len;
        int flags;
    L_CALL:
        SAVE();
        f        = R(2);
        this_val = regs[pc[2] + 1];
        args     = &regs[pc[2] + 2];
        argc     = pc[3];
        len      = 4;
    do_call:
        if (LIKELY(v_obj(f))) {
            JSObject* o = as_obj(f);
            if (LIKELY(o->h.cls == C_FUNCTION)) {
                callee = ((JSFunction*)o)->code;
                nt     = JS_UNDEFINED;
                flags  = 0;
                if (UNLIKELY(X) && (pc[0] & 0xFF) == OP_CALL)
                    NOTE(FB_CALL_ANY);
                note_script(rt, pc, (JSFunction*)o);
                if (LIKELY(callee->entry & EN_CALL) &&
                    (!(callee->entry & EN_THIS) || v_obj(this_val))) {
                enter:;
                    Frame* nf = fp + 1;
                    if (UNLIKELY(nf >= rt->frames_end ||
                                 args + argc + callee->nregs + 8 >= rt->stack_end)) {
                        jerr_stack_check(cx);
                        THROW();
                    }
                    for (u32 i = argc, np = callee->nparams; i < np; i++)
                        args[i] = JS_UNDEFINED;
                    nf->pc   = callee->bc;
                    nf->regs = nf->args = args;
                    nf->code            = callee;
                    nf->fn              = (JSFunction*)vptr(f);
                    nf->co              = NULL;
                    nf->this_val        = this_val;
                    nf->new_target      = nt;
                    nf->argc            = argc;
                    nf->ret_dst         = pc[1];
                    nf->ret_len         = (u8)len;
                    nf->flags           = (u8)flags;
                    nf->cx              = callee->cx;
                    nf->ret_native      = NULL;
                    rt->fp = fp = nf;
                    regs        = args;
                    pc          = callee->bc;
                    code        = callee;
                    cx          = callee->cx;
                    if (UNLIKELY(--rt->budget < 0) && !jerr_interrupt(cx))
                        THROW();
                    goto called;
                }
                if (!callee->entry)
                    learn_entry(callee);
                if (UNLIKELY(callee->fflags & FN_CLASS_CTOR)) {
                    vm_error_not_callable(cx, f, false);
                    THROW();
                }
                Frame* nf = push_frame(cx, (JSFunction*)o, args, argc, this_val, JS_UNDEFINED, 0);
                if (UNLIKELY(!nf))
                    THROW();
                nf->ret_dst = pc[1];
                nf->ret_len = (u8)len;
                ENTER(nf);
            }
            if (LIKELY(o->h.cls == C_NATIVE)) {
                JSNativeFn* n = (JSNativeFn*)o;
                if (UNLIKELY(X != n->intrinsic) && (pc[0] & 0xFF) == OP_CALL)
                    note_native(pc, n);
                if (UNLIKELY(--rt->budget < 0) && !jerr_interrupt(cx))
                    THROW();
                if (UNLIKELY(n->kind == NK_CTOR_ONLY))
                    res = call_native(cx, n, this_val, JS_UNDEFINED, (int)argc, args);
                else {
                    JSCall c = {n->cx,     this_val, JS_UNDEFINED, f,
                                (int)argc, args,     n->magic,     n->data};
                    res      = n->fn(&c);
                }
                if (UNLIKELY(res == JS_EXCEPTION))
                    THROW();
                R(1) = res;
                NEXT(len);
            }
            if (o->h.flags & OF_CALLABLE) {
                res = vm_call(cx, f, this_val, (int)argc, args, JS_UNDEFINED);
                if (UNLIKELY(res == JS_EXCEPTION))
                    THROW();
                R(1) = res;
                NEXT(len);
            }
        }
        vm_error_not_callable(cx, f, false);
        THROW();
    L_CALLSPREAD:
    L_EVALSPREAD:
        {
            SAVE();
            f           = R(2);
            this_val    = regs[pc[2] + 1];
            JSObject* a = as_obj(regs[pc[2] + 2]);
            argc        = a->nelems;
            if (UNLIKELY(argc > MAX_SPREAD)) {
                jerr_range(cx, "Maximum call stack size exceeded");
                THROW();
            }
            args = regs + code->nregs;
            if (UNLIKELY(args + argc + 16 >= rt->stack_end)) {
                jerr_stack_check(cx);
                THROW();
            }
            if (v_class(f, C_FUNCTION))
                memcpy(args, a->elems, (size_t)argc * 8);
            else
                args = a->elems;
            len = 3;
            if ((pc[0] & 0xFF) == OP_EVALSPREAD) {
                len = 5;
                if (f == cx->in[I_eval]) {
                    SETX(1, jeval_direct(cx, argc ? args[0] : JS_UNDEFINED,
                                         (ScopeInfo*)(code->consts[K(4)] == JS_NULL
                                                          ? NULL
                                                          : vptr(code->consts[K(4)])),
                                         ENVP(pc[3]), code->strict));
                    NEXT(5);
                }
            }
            goto do_call;
        }
    L_EVAL:
        {
            SAVE();
            f        = R(2);
            this_val = regs[pc[2] + 1];
            args     = &regs[pc[2] + 2];
            argc     = pc[3];
            len      = 6;
            if (f != cx->in[I_eval])
                goto do_call;
            JSValue si = code->consts[K(5)];
            SETX(1, jeval_direct(cx, argc ? args[0] : JS_UNDEFINED,
                                 si == JS_NULL ? NULL : (ScopeInfo*)vptr(si), ENVP(pc[4]),
                                 code->strict));
            NEXT(6);
        }
    L_NEW:
        SAVE();
        f    = R(2);
        nt   = X ? regs[pc[2] + 1] : f;
        args = &regs[pc[2] + 2];
        argc = pc[3];
        len  = 4;
    do_new:
        if (UNLIKELY(!jv_is_ctor(f))) {
            if ((pc[0] & 0xFF) != OP_CALL && X && fp->code->fflags & FN_DERIVED)
                not_super_ctor(cx, vcell(fp->fn), f);
            else
                vm_error_not_callable(cx, f, true);
            THROW();
        }
        if (vptr(f)->cls == C_FUNCTION) {
            JSFunction* fn = as_fn(f);
            flags          = FR_CONSTRUCT;
            this_val = fn->code->fflags & FN_DERIVED ? JS_EMPTY : ctor_this(fn_realm(fn), fn, nt);
            if (UNLIKELY(this_val == JS_EXCEPTION))
                THROW();
            if (len == 3) {
                JSValue* top = regs + code->nregs;
                if (argc)
                    memcpy(top, args, (size_t)argc * 8);
                args = top;
            }
            callee = fn->code;
            if (LIKELY(callee->entry & EN_NEW))
                goto enter;
            if (!callee->entry)
                learn_entry(callee);
            Frame* nf = push_frame(cx, fn, args, argc, this_val, nt, flags);
            if (UNLIKELY(!nf))
                THROW();
            nf->ret_dst = pc[1];
            nf->ret_len = (u8)len;
            ENTER(nf);
        }
        if (vptr(f)->cls == C_NATIVE) {
            JSNativeFn* n = as_native(f);
            JSCall c      = {n->cx, JS_UNDEFINED, nt, f, (int)argc, args, n->magic, n->data};
            res           = n->fn(&c);
        } else
            res = vm_call(cx, f, JS_UNDEFINED, (int)argc, args, nt);
        if (UNLIKELY(res == JS_EXCEPTION))
            THROW();
        R(1) = res;
        NEXT(len);
    L_NEWSPREAD:
        {
            SAVE();
            f           = R(2);
            nt          = X ? regs[pc[2] + 1] : f;
            JSObject* a = as_obj(regs[pc[2] + 2]);
            argc        = a->nelems;
            if (UNLIKELY(argc > MAX_SPREAD)) {
                jerr_range(cx, "Maximum call stack size exceeded");
                THROW();
            }
            args = regs + code->nregs;
            if (UNLIKELY(args + argc + 16 >= rt->stack_end)) {
                jerr_stack_check(cx);
                THROW();
            }
            args = a->elems;
            len  = 3;
            goto do_new;
        }
    }
    {
        JSValue r;
    L_RETU:
        r = JS_UNDEFINED;
        goto do_return;
    L_RETD:
        SAVE();
        r = jh_derived_result(cx, R(1), R(2));
        if (UNLIKELY(r == JS_EXCEPTION))
            THROW();
        goto do_return;
    L_RET:
        r = R(1);
    do_return:;
        u32 fl = fp->flags;
        if (UNLIKELY(fl)) {
            if (fl & FR_CONSTRUCT && !v_obj(r)) {
                r = fp->this_val;
                learn_size(fp, r);
            }
            if (fl & FR_ASYNC) {
                SAVE();
                r = jh_async_result(cx, r);
            }
            if (fl & FR_ENTRY) {
                rt->fp--;
                return r;
            }
        }
    leave:
        {
            u32 dst = fp->ret_dst, len = fp->ret_len;
            if (fp->ret_native) {
                native = fp->ret_native;
                handed = r;
                rt->fp--;
                goto enter_native;
            }
            fp        = --rt->fp;
            regs      = fp->regs;
            code      = fp->code;
            cx        = fp->cx;
            pc        = fp->pc + len;
            regs[dst] = r;
            goto* disp[pc[0] & 0xFF];
        }
    leave_native:
        r = handed;
        goto leave;
    L_INITGEN:
        SAVE();
        r = init_generator(cx, fp, pc);
        if (r == JS_EXCEPTION)
            THROW();
        if (fp->flags & FR_ENTRY) {
            rt->fp--;
            return r;
        }
        goto leave;
    L_YIELD:
    L_YIELDSTAR:
        {
            SAVE();
            r = (pc[0] & 0xFF) == OP_YIELD ? R(2) : R(3);
            if ((pc[0] & 0xFF) == OP_YIELDSTAR && fp->code->fflags & FN_ASYNC) {
                r = jv_get(cx, r, AK(value));
                if (r == JS_EXCEPTION)
                    THROW();
            }
            suspend(cx, fp, pc);
            fp->co->state = CO_YIELDED;
            rt->fp--;
            return r;
        }
    L_AWAIT:
        {
            SAVE();
            bool first = !fp->co;
            if (first) {
                new_coroutine(cx, fp);
                fp->co->promise = vcell(jp_new(cx));
            }
            suspend(cx, fp, pc);
            if (UNLIKELY(!jp_await(cx, fp->co, R(2)))) {
                fp->co->running = true;
                THROW();
            }
            fp->co->state = CO_AWAITING_RETURN;
            r             = first ? fp->co->promise : JS_UNDEFINED;
            if (fp->flags & FR_ENTRY) {
                rt->fp--;
                return r;
            }
            goto leave;
        }

    thrown:
        if (UNLIKELY(rt->debug != NULL))
            jd_thrown(cx);
        for (;;) {
            u32 at = (u32)(fp->pc - code->bc);
            if (!rt->terminating)
                for (u32 i = 0; i < code->nhandlers; i++) {
                    const Handler* h = &code->handlers[i];
                    if (at >= h->start && at < h->end) {
                        pc = code->bc + h->target;
                        goto L_BACK;
                    }
                }
            fl = fp->flags;
            if (fl & FR_ASYNC && !rt->terminating) {
                JSPromise* p = fp->co ? as_promise(fp->co->promise) : jp_new(cx);
                jp_reject_pending(cx, p);
                r = fp->co ? JS_UNDEFINED : vcell(p);
                if (fl & FR_ENTRY) {
                    rt->fp--;
                    return r;
                }
                goto leave;
            }
            rt->fp--;
            if (fl & FR_ENTRY)
                return JS_EXCEPTION;
            fp   = rt->fp;
            code = fp->code;
            regs = fp->regs;
            cx   = fp->cx;
        }
    }

L_CLOSURE:
    SAVE();
    R(1) = vcell(vm_closure(cx, (FnCode*)vptr(code->consts[K(3)]), ENVP(pc[2])));
    NEXT(4);
L_NEWOBJ:
    SAVE();
    R(1) = vcell(jo_new_plain(cx, pc[2] ? pc[2] : 4));
    NEXT(3);
L_NEWARR:
    SAVE();
    R(1) = vcell(jo_new_array(cx, pc[2]));
    NEXT(3);
L_ARRPUSH:
    SAVE();
    jo_array_push(cx, as_obj(R(1)), R(2));
    NEXT(3);
L_GETITER:
    CHK(open_iter(cx, R(2), X, &R(1)));
    NEXT(3);
L_FORNEXT:
    {
        JSValue *b = &R(2), v;
        SAVE();
        int r = step_iter(cx, b, &v);
        if (r < 0)
            THROW();
        if (!r)
            JUMP(3);
        R(1) = v;
        NEXT(5);
    }
L_ITERCLOSE:
    {
        SAVE();
        if (!close_iter(cx, &R(1), X))
            THROW();
        NEXT(2);
    }
L_FORINNEXT:
    {
        JSValue v;
        SAVE();
        int r = forin_next(cx, as_box(R(2)), &v);
        if (r < 0)
            THROW();
        if (!r)
            JUMP(3);
        R(1) = v;
        NEXT(5);
    }
L_THIS:
    R(1) = fp->this_val;
    NEXT(2);
L_NEWTARGET:
    R(1) = fp->new_target;
    NEXT(2);
L_CALLEE:
    R(1) = vcell(fp->fn);
    NEXT(2);
L_HOME:
    R(1) = vcell(fp->fn->home);
    NEXT(2);
L_FNENV:
    R(1) = vcell(fp->fn->env);
    NEXT(2);
L_YSTARCALL:
    {
        SAVE();
        JSValue *b = &R(2), res = JS_UNDEFINED;
        if (IS_IDX(b[1])) {
            JSValue it = iter_array(cx, b[0], 1);
            b[0]       = it;
            b[1]       = cx->in[I_ArrayIteratorNext];
        }
        if (!ystar_call(cx, &res, b, R(3), &R(4), X))
            THROW();
        R(1) = res;
        NEXT(5);
    }

L_CATCH:
    R(1)        = rt->exc;
    rt->exc     = JS_UNDEFINED;
    rt->has_exc = false;
    NEXT(2);
L_DYNLOOK:
    SETX(1, dyn_look(cx, ENVP(pc[2]), X, code->consts[pc[3] | (u32)(pc[4] & 0xFF) << 16],
                     pc[4] >> 8 & DYN_WITH));
    NEXT(5);
L_GETDYN:
    SETX(1, get_dyn(cx, R(2), code->consts[pc[3] | (u32)pc[4] << 16], code->strict, X));
    NEXT(5);
L_PUTDYN:
    CHK(put_dyn(cx, R(1), code->consts[pc[3] | (u32)pc[4] << 16], R(2), code->strict));
    NEXT(5);
L_DECLEVAL:
    SAVE();
    declare_eval_var(cx, ENVP(pc[1]), X, code->consts[pc[2] | (u32)pc[3] << 16]);
    NEXT(4);

L_DISPOSESTEP:
    {
        JSValue v = JS_EMPTY;
        SAVE();
        int r = vm_dispose_step(cx, as_obj(R(2)), &v);
        if (r < 0)
            THROW();
        if (!r)
            JUMP(3);
        R(1) = v;
        NEXT(5);
    }
L_DEBUGGER:
    NEXT(1);
L_STOP:
    SAVE();
    if (rt->debug && X != STOP_NEVER && (X || rt->debug->armed) &&
        !jd_statement(cx, X, (u32)pc[4] | (u32)pc[5] << 16))
        THROW();
    NEXT(6);
}

/**
 * Let compiled code find an own property in the lookup cache next time.
 * @param rt (JSRuntime*)
 * @param ic (const IC*)
 * @param v (JSValue)
 * @param use (u64) 0 or FOR_SET
 * @return (void)
 */
static inline void share_own(JSRuntime* rt, const IC* ic, JSValue v, u64 use) {
    if (ic->kind != IC_OWN || !v_obj(v) || as_obj(v)->shape != ic->shape)
        return;
    LookupEnt* e = lookup_ent(rt, ic->shape, ic->key + use);
    *e           = *ic;
    e->key += use;
    e->epoch = rt->epoch;
}

/**
 * Read a named property, for a miss of the inline cache.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jh_get_field(JSContext* cx, IC* ic, JSValue v) {
    share_own(cx->rt, ic, v, 0);
    return get_field(cx, ic, v);
}

/**
 * Write a named property; -1 when it threw.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param v (JSValue)
 * @param val (JSValue)
 * @param strict (u64)
 * @return (i64)
 */
i64 jh_put_field(JSContext* cx, IC* ic, JSValue v, JSValue val, u64 strict) {
    share_own(cx->rt, ic, v, FOR_SET);
    return put_field(cx, ic, v, val, strict != 0);
}

/**
 * Define a property of an object literal; false when it threw.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param o (JSValue)
 * @param val (JSValue)
 * @return (i64)
 */
i64 jh_init_field(JSContext* cx, IC* ic, JSValue o, JSValue val) {
    JSObject* obj = as_obj(o);
    if (obj->shape == ic->shape && ic->kind == IC_ADD) {
        add_slot(cx, obj, ic, val);
        return 1;
    }
    return init_field(cx, ic, obj, val);
}

/**
 * Read the length of anything.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jh_get_len(JSContext* cx, IC* ic, JSValue v) {
    if (!v_obj(v))
        return jv_get(cx, v, AK(length));
    if (vptr(v)->cls == C_ARRAY)
        return jv_i64(as_obj(v)->len);
    return get_field(cx, ic, v);
}

/**
 * Read o[k].
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param k (JSValue)
 * @return (JSValue)
 */
JSValue jh_get_elem(JSContext* cx, JSValue o, JSValue k) {
    JSValue r;
    if (js_is_int(k) && is_str(o) && !(as_str(o)->h.flags & SF_ROPE) &&
        (u32)js_as_int(k) < jstr_len(as_str(o)))
        return jstr_char(cx->rt, jstr_at(as_str(o), (u32)js_as_int(k)));
    if (js_is_int(k) && v_class(o, C_TYPEDARRAY) && jt_get_fast(as_typed(o), (u32)js_as_int(k), &r))
        return r;
    return get_elem(cx, o, k);
}

/**
 * Write o[k]; false when it threw.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param k (JSValue)
 * @param v (JSValue)
 * @param strict (u64)
 * @return (i64)
 */
i64 jh_put_elem(JSContext* cx, JSValue o, JSValue k, JSValue v, u64 strict) {
    if (js_is_int(k) && v_class(o, C_TYPEDARRAY) && jt_put_fast(as_typed(o), (u32)js_as_int(k), v))
        return 1;
    return put_elem(cx, o, k, v, strict != 0);
}

/**
 * Read a global variable; for typeof a missing one is undefined.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param is_typeof (u64)
 * @return (JSValue)
 */
JSValue jh_get_global(JSContext* cx, IC* ic, u64 is_typeof) {
    return get_global(cx, ic, is_typeof != 0);
}

/**
 * Write a global variable; false when it threw.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param v (JSValue)
 * @param strict (u64)
 * @return (i64)
 */
i64 jh_put_global(JSContext* cx, IC* ic, JSValue v, u64 strict) {
    return put_global(cx, ic, v, strict != 0);
}

/**
 * Do an arithmetic instruction on operands that need converting; b is unused if it has one.
 * @param cx (JSContext*)
 * @param op (u64)
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (JSValue)
 */
JSValue jh_arith(JSContext* cx, u64 op, JSValue a, JSValue b) {
    if (op == OP_INC || op == OP_DEC || op == OP_NEG || op == OP_BNOT)
        return num_slow(cx, (int)op, a);
    return op == OP_ADD ? jv_add(cx, a, b) : jv_arith(cx, (int)op, a, b);
}

/**
 * Compare operands that need converting; -1 when that threw.
 * @param cx (JSContext*)
 * @param op (u64)
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (i64)
 */
i64 jh_compare(JSContext* cx, u64 op, JSValue a, JSValue b) { return cmp_slow(cx, (int)op, a, b); }

/**
 * Make a scope with n variables, which are undefined or not initialized yet.
 * @param cx (JSContext*)
 * @param parent (Env*)
 * @param n (u64)
 * @param undefined (u64)
 * @return (JSValue)
 */
JSValue jh_new_env(JSContext* cx, Env* parent, u64 n, u64 undefined) {
    Env* e    = gc_alloc(cx->rt, sizeof(Env) + n * 8, T_ENV);
    e->h.aux  = (u32)n;
    e->parent = parent;
    for (u32 i = 0; undefined && i < n; i++)
        e->v[i] = JS_UNDEFINED;
    return vcell(e);
}

/**
 * Make a scope like another one, for the next round of a loop.
 * @param cx (JSContext*)
 * @param o (const Env*)
 * @return (JSValue)
 */
JSValue jh_copy_env(JSContext* cx, const Env* o) {
    Env* e    = gc_alloc(cx->rt, sizeof(Env) + o->h.aux * 8, T_ENV);
    e->h.aux  = o->h.aux;
    e->parent = o->parent;
    memcpy(e->v, o->v, (size_t)o->h.aux * 8);
    return vcell(e);
}

/**
 * Make a function object.
 * @param cx (JSContext*)
 * @param code (FnCode*)
 * @param env (Env*)
 * @return (JSValue)
 */
JSValue jh_closure(JSContext* cx, FnCode* code, Env* env) {
    return vcell(vm_closure(cx, code, env));
}

/**
 * Make an empty object with room for n properties, or for the usual number.
 * @param cx (JSContext*)
 * @param n (u64)
 * @return (JSValue)
 */
JSValue jh_new_object(JSContext* cx, u64 n) { return vcell(jo_new_plain(cx, n ? (u32)n : 4)); }

/**
 * Make an empty array with room for n elements.
 * @param cx (JSContext*)
 * @param n (u64)
 * @return (JSValue)
 */
JSValue jh_new_array(JSContext* cx, u64 n) { return vcell(jo_new_array(cx, (u32)n)); }

/**
 * Append to an array literal.
 * @param cx (JSContext*)
 * @param a (JSValue)
 * @param v (JSValue)
 * @return (i64)
 */
i64 jh_array_push(JSContext* cx, JSValue a, JSValue v) {
    jo_array_push(cx, as_obj(a), v);
    return 1;
}

/**
 * Start an iteration, whose state goes to b[0] and b[1]; false when it threw.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param async (u64)
 * @param b (JSValue*)
 * @return (i64)
 */
i64 jh_get_iter(JSContext* cx, JSValue v, u64 async, JSValue* b) {
    return open_iter(cx, v, async != 0, b);
}

/**
 * Step an iteration; 1 with the value in *out, 0 at the end, -1 when it threw.
 * @param cx (JSContext*)
 * @param b (JSValue*)
 * @param out (JSValue*)
 * @return (i64)
 */
i64 jh_iter_next(JSContext* cx, JSValue* b, JSValue* out) {
    JSValue v;
    int r = step_iter(cx, b, &v);
    if (r > 0)
        *out = v;
    return r;
}

/**
 * Step a for-in loop; 1 with the name in *out, 0 at the end, -1 when it threw.
 * @param cx (JSContext*)
 * @param it (JSValue)
 * @param out (JSValue*)
 * @return (i64)
 */
i64 jh_forin_next(JSContext* cx, JSValue it, JSValue* out) {
    JSValue v;
    int r = forin_next(cx, as_box(it), &v);
    if (r > 0)
        *out = v;
    return r;
}

/**
 * Close an iterator that is not at its end; false when it threw.
 * @param cx (JSContext*)
 * @param b (JSValue*)
 * @param throwing (u64)
 * @return (i64)
 */
i64 jh_iter_close(JSContext* cx, JSValue* b, u64 throwing) {
    return close_iter(cx, b, throwing != 0);
}

/**
 * Read a private member.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param o (JSValue)
 * @param key (JSValue)
 * @return (JSValue)
 */
JSValue jh_get_priv(JSContext* cx, IC* ic, JSValue o, JSValue key) {
    return get_priv(cx, ic, o, key);
}

/**
 * Write a private member; false when it threw.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param o (JSValue)
 * @param key (JSValue)
 * @param v (JSValue)
 * @return (i64)
 */
i64 jh_put_priv(JSContext* cx, IC* ic, JSValue o, JSValue key, JSValue v) {
    return put_priv(cx, ic, o, key, v);
}

/**
 * Define a private member or a public field; false when it threw.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param key (JSValue)
 * @param v (JSValue)
 * @param kind (u64)
 * @return (i64)
 */
i64 jh_def_priv(JSContext* cx, JSValue o, JSValue key, JSValue v, u64 kind) {
    return def_priv(cx, o, key, v, (int)kind);
}

/**
 * The same through an inline cache.
 * @param cx (JSContext*)
 * @param ic (IC*)
 * @param o (JSValue)
 * @param key (JSValue)
 * @param v (JSValue)
 * @param kind (u64)
 * @return (i64)
 */
i64 jh_def_priv_field(JSContext* cx, IC* ic, JSValue o, JSValue key, JSValue v, u64 kind) {
    return def_priv_field(cx, ic, o, key, v, (int)kind);
}

/**
 * Read a code unit of a string; i is in range.
 * @param cx (JSContext*)
 * @param s (JSValue)
 * @param i (JSValue)
 * @return (JSValue)
 */
JSValue jh_char_code(JSContext* cx, JSValue s, JSValue i) {
    if ((u32)js_as_int(i) >= jstr_len(as_str(s)))
        return js_number(NAN);
    return js_int((i32)jstr_at(jstr_flat(cx->rt, as_str(s)), (u32)js_as_int(i)));
}

/**
 * The character of a string at an index, as charAt gives it.
 * @param cx (JSContext*)
 * @param s (JSValue)
 * @param i (JSValue)
 * @return (JSValue)
 */
JSValue jh_char_at(JSContext* cx, JSValue s, JSValue i) {
    if ((u32)js_as_int(i) >= jstr_len(as_str(s)))
        return vcell(cx->rt->empty_str);
    return jstr_char(cx->rt, jstr_at(jstr_flat(cx->rt, as_str(s)), (u32)js_as_int(i)));
}

/**
 * Put the characters of a string next to each other in memory.
 * @param cx (JSContext*)
 * @param s (JSValue)
 * @return (void)
 */
void jh_flatten(JSContext* cx, JSValue s) { jstr_flat(cx->rt, as_str(s)); }

/**
 * Convert a value for JOIN, or to a string.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param how (u64) STR_*
 * @return (JSValue)
 */
JSValue jh_to_piece(JSContext* cx, JSValue v, u64 how) {
    if (how == STR_ADDED && v_obj(v))
        v = TRY(jv_to_primitive(cx, v, 0));
    return how != STR_ALWAYS && js_is_int(v) ? v : jv_to_str(cx, v);
}

/**
 * Compare as === does.
 * @param cx (JSContext*)
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (i64)
 */
i64 jh_strict_equal(JSContext* cx, JSValue a, JSValue b) { return strict_eq(a, b); }

/**
 * Compare as == does; -1 when it threw.
 * @param cx (JSContext*)
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (i64)
 */
i64 jh_loose_equal(JSContext* cx, JSValue a, JSValue b) { return loose_eq(cx, a, b); }

/**
 * Convert to a boolean.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (i64)
 */
i64 jh_truthy(JSContext* cx, JSValue v) { return jv_truthy(v); }

/**
 * Find a data property without running any code, through the shared cache.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (JSValue) JS_EMPTY when there is none or that takes more
 */
static JSValue find_data(JSContext* cx, JSObject* o, PropKey k) {
    LookupEnt* e = lookup_ent(cx->rt, o->shape, k);
    if (e->shape == o->shape && e->key == k && e->epoch == cx->rt->epoch)
        return e->kind == IC_PROTO ? e->holder->slots[e->slot]
               : e->kind == IC_OWN ? o->slots[e->slot]
                                   : JS_EMPTY;
    JSObject* h = o;
    for (int depth = 0; depth < 64 && !(h->h.flags & OF_EXOTIC); depth++) {
        u32 a;
        i32 s = jshape_find(h->shape, k, &a);
        if (s >= 0) {
            if (a & PA_ACC || !h->slots[s] || (u32)s >= IC_SLOTS)
                return JS_EMPTY;
            IC ic = {.key    = k,
                     .shape  = o->shape,
                     .holder = h == o ? NULL : h,
                     .slot   = (u32)s,
                     .kind   = h == o ? IC_OWN : IC_PROTO,
                     .epoch  = cx->rt->epoch};
            remember_lookup(cx->rt, o, &ic, e);
            return h->slots[s];
        }
        if (!v_obj(h->shape->proto))
            break;
        h = as_obj(h->shape->proto);
    }
    return JS_EMPTY;
}

/**
 * instanceof, quickly for an ordinary function that has the usual Symbol.hasInstance.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param c (JSValue)
 * @return (i64) 1, 0, or -1 when it threw
 */
i64 jh_instanceof(JSContext* cx, JSValue v, JSValue c) {
    if (!v_class(c, C_FUNCTION) || !v_obj(v) || !(vptr(c)->flags & OF_CTOR) ||
        as_obj(c)->shape->h.flags & SHAPE_DICT)
        return jv_instanceof(cx, v, c);
    JSValue h = find_data(cx, as_obj(c), cx->rt->atoms[SYM_hasInstance]);
    JSValue p = as_obj(c)->slots[CTOR_PROTO_SLOT];
    if (!v_class(h, C_NATIVE) || as_native(h)->fn != jfn_has_instance || !v_obj(p))
        return jv_instanceof(cx, v, c);
    for (JSObject* o = as_obj(v); !(o->h.flags & OF_EXOTIC); o = as_obj(o->shape->proto))
        if (!v_obj(o->shape->proto) || o->shape->proto == p)
            return o->shape->proto == p;
    return jv_instanceof(cx, v, c);
}

/**
 * Return the string of typeof.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jh_typeof(JSContext* cx, JSValue v) { return jv_typeof(cx, v); }

/**
 * Convert to a number or big integer, as ++ does first.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jh_to_numeric(JSContext* cx, JSValue v) { return jv_to_numeric(cx, v); }

/**
 * Settle the promise of the async function on top; what its frame returns: the promise the first
 * time, nothing when it was resumed.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jh_async_result(JSContext* cx, JSValue v) {
    Coroutine* co = cx->rt->fp->co;
    JSPromise* p  = co ? as_promise(co->promise) : jp_new(cx);
    jp_resolve(cx, p, v);
    return co ? JS_UNDEFINED : vcell(p);
}

/**
 * Decide what a derived constructor returns; an exception when that is neither an object nor a
 * `this` that super() has bound.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param self (JSValue)
 * @return (JSValue)
 */
JSValue jh_derived_result(JSContext* cx, JSValue v, JSValue self) {
    if (v_obj(v))
        return v;
    Frame* fp       = cx->rt->fp;
    JSContext* home = fp->flags & FR_ENTRY ? cx : fn_realm(fp[-1].fn);
    if (!js_is_undefined(v))
        return jerr_type(home, "Derived constructors may only return object or undefined");
    if (!self)
        return tdz_error(home, AK(this_)), JS_EXCEPTION;
    if (as_obj(self)->h.cls == C_OBJECT)
        learn_size(fp, self);
    return self;
}

/**
 * Choose between the value a constructor returned and its `this`.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jh_construct_result(JSContext* cx, JSValue v) {
    if (v_obj(v))
        return v;
    Frame* fp = cx->rt->fp;
    learn_size(fp, fp->this_val);
    return fp->this_val;
}

/**
 * Turn the result of a C function into that of a call helper.
 * @param v (JSValue)
 * @return (JitCall)
 */
static JitCall called_c(JSValue v) { return v == JS_EXCEPTION ? (JitCall){2, 0} : (JitCall){0, v}; }

/**
 * Push the frame of a script function that compiled code calls.
 * @param cx (JSContext*)
 * @param f (JSFunction*)
 * @param args (JSValue*)
 * @param argc (u32)
 * @param this_val (JSValue)
 * @param target (JSValue)
 * @param ret (void*)
 * @return (JitCall)
 */
static JitCall call_script(JSContext* cx, JSFunction* f, JSValue* args, u32 argc, JSValue this_val,
                           JSValue target, void* ret) {
    if (!f->code->entry)
        learn_entry(f->code);
    Frame* fp =
        push_frame(cx, f, args, argc, this_val, target, js_is_undefined(target) ? 0 : FR_CONSTRUCT);
    if (!fp)
        return (JitCall){2, 0};
    fp->ret_native = ret;
    return (JitCall){1, (u64)(uintptr_t)f->code->jit_entry};
}

/**
 * Call for compiled code: natives at once, script functions by pushing their frame.
 * @param cx (JSContext*)
 * @param f (JSValue)
 * @param this_val (JSValue)
 * @param args (JSValue*)
 * @param argc (u32)
 * @param ret (void*)
 * @return (JitCall)
 */
static JitCall call_any(JSContext* cx, JSValue f, JSValue this_val, JSValue* args, u32 argc,
                        void* ret) {
    if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
        return (JitCall){2, 0};
    if (v_class(f, C_NATIVE) && as_native(f)->kind != NK_CTOR_ONLY) {
        JSNativeFn* n = as_native(f);
        JSCall c      = {n->cx, this_val, JS_UNDEFINED, f, (int)argc, args, n->magic, n->data};
        return called_c(n->fn(&c));
    }
    if (!v_class(f, C_FUNCTION))
        return called_c(v_obj(f) && vptr(f)->flags & OF_CALLABLE
                            ? vm_call(cx, f, this_val, (int)argc, args, JS_UNDEFINED)
                            : vm_error_not_callable(cx, f, false));
    if (as_fn(f)->code->fflags & FN_CLASS_CTOR)
        return called_c(vm_error_not_callable(cx, f, false));
    return call_script(cx, as_fn(f), args, argc, this_val, JS_UNDEFINED, ret);
}

/**
 * Call the push of an array with one value; window: the function, the array, the value.
 * @param cx (JSContext*)
 * @param window (JSValue*)
 * @return (JSValue)
 */
JSValue jh_push(JSContext* cx, JSValue* window) {
    if (LIKELY(v_class(window[1], C_ARRAY) && lib_array_plain(cx, as_obj(window[1])))) {
        JSObject* a = as_obj(window[1]);
        jo_array_push(cx, a, window[2]);
        return jv_i64(a->len);
    }
    return vm_call(cx, window[0], window[1], 1, window + 2, JS_UNDEFINED);
}

/**
 * Note that a call compiled for script functions reached a C function.
 * @param fp (Frame*)
 * @param f (const JSNativeFn*)
 * @return (bool) whether it happened so often that the function should be compiled again
 */
static bool learn_native(Frame* fp, const JSNativeFn* f) {
    FnCode* c = fp->code;
    if (fp->pc[0] >> 8 == FB_CALL_ANY || c->jit_tries + 1 >= JIT_TRIES)
        return false;
    note_native(fp->pc, f);
    if (++c->jit_bails < JIT_BAILS << c->jit_tries)
        return false;
    return true;
}

/**
 * Make a call whose function, `this` and arguments are at window; see JitCall.
 * @param cx (JSContext*)
 * @param window (JSValue*)
 * @param argc (u64)
 * @param ret (void*)
 * @return (JitCall)
 */
JitCall jh_call(JSContext* cx, JSValue* window, u64 argc, void* ret) {
    if (v_class(window[0], C_NATIVE) && learn_native(cx->rt->fp, as_native(window[0])))
        return (JitCall){3, 0};
    return call_any(cx, window[0], window[1], window + 2, (u32)argc, ret);
}

/**
 * Find the arguments of a spread call, which are in an array: script functions get a copy on the
 * stack.
 * @param cx (JSContext*)
 * @param list (JSValue)
 * @param copy (bool)
 * @return (JSValue*) NULL when there is no room
 */
static JSValue* spread_args(JSContext* cx, JSValue list, bool copy) {
    JSObject* a  = as_obj(list);
    JSValue* top = stack_top(cx->rt);
    if (UNLIKELY(a->nelems > MAX_SPREAD))
        return jerr_range(cx, "Maximum call stack size exceeded"), NULL;
    if (!copy)
        return a->elems;
    if (UNLIKELY(top + a->nelems + 16 >= cx->rt->stack_end))
        return jerr_stack_check(cx), NULL;
    memcpy(top, a->elems, (size_t)a->nelems * 8);
    return top;
}

/**
 * The same with the arguments in the array window[2].
 * @param cx (JSContext*)
 * @param window (JSValue*)
 * @param ret (void*)
 * @return (JitCall)
 */
JitCall jh_call_spread(JSContext* cx, JSValue* window, void* ret) {
    JSValue* args = spread_args(cx, window[2], v_class(window[0], C_FUNCTION));
    if (!args && as_obj(window[2])->nelems)
        return (JitCall){2, 0};
    return call_any(cx, window[0], window[1], args, as_obj(window[2])->nelems, ret);
}

/**
 * Construct for compiled code; the arguments of a script function must be on the stack, or are
 * copied there when they are in a list.
 * @param cx (JSContext*)
 * @param window (JSValue*)
 * @param argc (u32)
 * @param ret (void*)
 * @param target (JSValue)
 * @param list (bool)
 * @return (JitCall)
 */
static JitCall new_any(JSContext* cx, JSValue* window, u32 argc, void* ret, JSValue target,
                       bool list) {
    JSRuntime* rt = cx->rt;
    JSValue f     = window[0];
    if (UNLIKELY(--rt->budget < 0) && !jerr_interrupt(cx))
        return (JitCall){2, 0};
    if (UNLIKELY(!jv_is_ctor(f))) {
        if (rt->fp->code->fflags & FN_DERIVED && target != f)
            not_super_ctor(cx, vcell(rt->fp->fn), f);
        else
            vm_error_not_callable(cx, f, true);
        return (JitCall){2, 0};
    }
    JSValue* args = list ? as_obj(window[2])->elems : window + 2;
    if (vptr(f)->cls != C_FUNCTION)
        return called_c(vm_call(cx, f, JS_UNDEFINED, (int)argc, args, target));
    JSFunction* fn = as_fn(f);
    JSValue self   = construct_this(fn, target);
    if (self == JS_EXCEPTION)
        return (JitCall){2, 0};
    if (list && !(args = spread_args(cx, window[2], true)))
        return (JitCall){2, 0};
    return call_script(cx, fn, args, argc, self, target, ret);
}

/**
 * Construct what is at window; window[1] is new.target if there is a special one.
 * @param cx (JSContext*)
 * @param window (JSValue*)
 * @param argc (u64)
 * @param ret (void*)
 * @param has_target (u64)
 * @return (JitCall)
 */
JitCall jh_new(JSContext* cx, JSValue* window, u64 argc, void* ret, u64 has_target) {
    return new_any(cx, window, (u32)argc, ret, has_target ? window[1] : window[0], false);
}

/**
 * The same with the arguments in the array window[2].
 * @param cx (JSContext*)
 * @param window (JSValue*)
 * @param ret (void*)
 * @param has_target (u64)
 * @return (JitCall)
 */
JitCall jh_new_spread(JSContext* cx, JSValue* window, void* ret, u64 has_target) {
    u32 argc = as_obj(window[2])->nelems;
    return new_any(cx, window, argc, ret, has_target ? window[1] : window[0], true);
}
