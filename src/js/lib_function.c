#include "builtin.h"

/**
 * Return a string that is to become code; the host knows objects that stand for one.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue code_text(JSContext* cx, JSValue v) {
    return jv_to_str(cx, v_obj(v) && cx->rt->hooks.eval_text ? cx->rt->hooks.eval_text(cx, v) : v);
}

/**
 * Implement CreateDynamicFunction: the last argument is the body, the others are parameters.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dynamic_ctor(JSCall* c) {
    JSContext* cx  = c->cx;
    JSValue params = AK(empty), body = AK(empty);
    for (int i = 0; i + 1 < c->argc; i++) {
        JSValue s = TRY(code_text(cx, c->argv[i]));
        if (i)
            params = TRY(jstr_concat(cx, as_str(params), as_str(AK(comma))));
        params = TRY(jstr_concat(cx, as_str(params), as_str(s)));
    }
    if (c->argc)
        body = TRY(code_text(cx, c->argv[c->argc - 1]));
    JSEvalAsk ask = {
        .params = params, .body = body, .argv = c->argv, .argc = c->argc, .function = true};
    return jc_dynamic_function(cx, c->magic, &ask,
                               js_is_undefined(c->new_target) ? c->callee : c->new_target);
}

#define NAME_CHARS "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_$ .[]"

/**
 * Return the source text of a function, or a NativeFunction rendering for callables without.
 * @param cx (JSContext*)
 * @param f (JSValue)
 * @return (JSValue)
 */
JSValue jfn_to_string(JSContext* cx, JSValue f) {
    if (v_class(f, C_FUNCTION)) {
        FnCode* c = as_fn(f)->code;
        return vcell(
            jstr_utf8(cx->rt, str_n(c->script->src + c->src_start, c->src_end - c->src_start)));
    }
    Buf b = {0};
    buf_puts(&b, S("function "));
    if (v_class(f, C_NATIVE) && v_str(as_native(f)->inl[1])) {
        size_t at = b.n;
        jstr_to_buf(cx->rt, as_str(as_native(f)->inl[1]), &b);
        for (size_t i = at; i < b.n; i++)
            if (!memchr(NAME_CHARS, b.p[i], sizeof NAME_CHARS - 1)) {
                b.n = at;
                break;
            }
    }
    buf_puts(&b, S("() { [native code] }"));
    JSValue r = vcell(jstr_utf8(cx->rt, buf_str(&b)));
    buf_free(&b);
    return r;
}

/**
 * Implement Function.prototype.toString.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue to_string(JSCall* c) {
    if (!jv_is_callable(c->this_val))
        return jerr_type(c->cx, "Function.prototype.toString requires that 'this' be a Function");
    return jfn_to_string(c->cx, c->this_val);
}

/**
 * Implement Function.prototype.call.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue call(JSCall* c) {
    if (!jv_is_callable(c->this_val))
        return jerr_value(c->cx, JS_TYPE_ERROR, "%s is not a function", c->this_val);
    return jv_call(c->cx, c->this_val, ARG(0), MAX(c->argc - 1, 0), c->argc ? c->argv + 1 : NULL);
}

/**
 * CreateListFromArrayLike
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param out (JList*)
 * @return (bool)
 */
bool lib_list_from_array(JSContext* cx, JSValue v, JList* out) {
    if (!v_obj(v)) {
        jerr_type(cx, "CreateListFromArrayLike called on non-object");
        return false;
    }
    JSObject* o = as_obj(v);
    i64 n;
    if (!jv_length(cx, o, &n))
        return false;
    if (n > 120000) {
        jerr_range(cx, "Maximum call stack size exceeded");
        return false;
    }
    for (i64 i = 0; i < n; i++) {
        JSValue x = obj_is_dense_array(o) && i < o->nelems && o->elems[i]
                        ? o->elems[i]
                        : jo_get(cx, o, KEY_INDEX(i), v);
        if (x == JS_EXCEPTION)
            return false;
        jlist_push(cx, out, x);
    }
    return true;
}

/**
 * Throw the usual TypeError for apply() called on a value that is not callable.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue lib_not_applicable(JSContext* cx, JSValue v) {
    Buf b = {0};
    if (v_str(v))
        jstr_to_buf(cx->rt, as_str(v), &b);
    else
        jv_describe(cx, v, &b);
    const char* t = js_is_undefined(v) ? "undefined"
                    : js_is_null(v)    ? "null"
                    : js_is_number(v)  ? "a number"
                    : v_str(v)         ? "a string"
                    : js_is_bool(v)    ? "a boolean"
                    : js_is_symbol(v)  ? "a symbol"
                    : v_obj(v)         ? "an object"
                                       : "a bigint";
    jerr_type(cx,
              "Function.prototype.apply was called on " STR_FMT ", which is %s and not a function",
              STR_ARG(buf_str(&b)), t);
    buf_free(&b);
    return JS_EXCEPTION;
}

/**
 * Implement Function.prototype.apply.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue apply(JSCall* c) {
    JList l = {0};
    if (!jv_is_callable(c->this_val))
        return lib_not_applicable(c->cx, c->this_val);
    if (!js_is_nullish(ARG(1)) && !lib_list_from_array(c->cx, ARG(1), &l))
        return JS_EXCEPTION;
    return jv_call(c->cx, c->this_val, ARG(0), (int)l.n, l.n ? l.a->v : NULL);
}

/**
 * Implement Function.prototype.bind.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue bind(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue t     = c->this_val;
    if (!jv_is_callable(t))
        return jerr_type(cx, "Bind must be called on a function");
    JSValue proto = TRY(jo_get_proto(cx, as_obj(t)));
    u32 nargs     = (u32)MAX(c->argc - 1, 0);
    PropDesc d;
    f64 len = 0;
    int r   = jo_get_own(cx, as_obj(t), AK(length), &d);
    if (r < 0)
        return JS_EXCEPTION;
    if (r) {
        JSValue l = TRY(jo_get(cx, as_obj(t), AK(length), t));
        if (js_is_number(l)) {
            len = js_as_number(l);
            len = isnan(len) ? 0 : MAX(trunc(len) - nargs, 0);
        }
    }
    JSValue name = TRY(jo_get(cx, as_obj(t), AK(name), t));
    if (!v_str(name))
        name = AK(empty);
    Shape* sh = jshape_add(cx->rt, jshape_add(cx->rt, jshape_root(cx->rt, proto), AK(length), PA_C),
                           AK(name), PA_C);
    JSBound* b = (JSBound*)jo_alloc(cx, C_BOUND, sizeof(JSBound), sh, 2, offsetof(JSBound, inl));
    b->o.h.flags |= OF_CALLABLE | (vptr(t)->flags & OF_CTOR);
    b->target   = t;
    b->this_val = ARG(0);
    b->inl[0]   = js_number(len);
    b->inl[1]   = AK(empty);
    if (nargs) {
        b->args  = valarray_new(cx->rt, nargs);
        b->nargs = nargs;
        memcpy(b->args->v, c->argv + 1, nargs * 8);
    }
    b->inl[1] = TRY(jstr_concat(cx, as_str(CSTR("bound ")), as_str(name)));
    return vcell(b);
}

/**
 * Implement Function.prototype[Symbol.hasInstance].
 * @param c (JSCall*)
 * @return (JSValue)
 */
JSValue jfn_has_instance(JSCall* c) {
    int r = jv_ordinary_has_instance(c->cx, c->this_val, ARG(0));
    return r < 0 ? JS_EXCEPTION : js_bool(r);
}

/**
 * Implement %ThrowTypeError%, which returns undefined when it reads a sloppy function.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue throw_type_error(JSCall* c) {
    if (v_class(c->this_val, C_FUNCTION) && !c->argc) {
        const FnCode* f = as_fn(c->this_val)->code;
        if (!f->strict &&
            !(f->fflags & (FN_ARROW | FN_ASYNC | FN_GEN | FN_METHOD | FN_GETTER | FN_SETTER)))
            return JS_UNDEFINED;
    }
    return jerr_type(c->cx, "'caller', 'callee', and 'arguments' properties may not be accessed on "
                            "strict mode functions or the arguments objects for calls to them");
}

static const JSPropDef protos[] = {
    JS_METHOD("apply", apply, 2, 0),
    JS_METHOD("bind", bind, 1, 0),
    JS_METHOD("call", call, 1, 0),
    JS_METHOD("toString", to_string, 0, 0),
};

/**
 * Install a constructor for generator or async functions (flags ff) with its prototype.
 * @param cx (JSContext*)
 * @param name (const char*)
 * @param ff (int)
 * @param ctor (Intrinsic)
 * @param proto (Intrinsic)
 * @return (void)
 */
static void kind(JSContext* cx, const char* name, int ff, Intrinsic ctor, Intrinsic proto) {
    JSValue p     = vcell(jo_new(cx, cx->in[I_FunctionPrototype]));
    cx->in[proto] = p;
    JSValue f     = cx->in[ctor] =
        js_constructor(cx, str_c(name), dynamic_ctor, 1, ff, p, cx->in[I_Function]);
    jo_define(cx, as_obj(p), AK(constructor), &PD_DATA(f, PA_C));
    jo_define(cx, as_obj(p), cx->rt->atoms[SYM_toStringTag], &PD_DATA(CSTR(name), PA_C));
}

/**
 * Install Function, its prototype and the hidden generator and async constructors.
 * @param cx (JSContext*)
 * @return (void)
 */
void lib_function(JSContext* cx) {
    JSValue p = cx->in[I_FunctionPrototype];
    jb_class(cx, "Function", dynamic_ctor, 1, 0, JB_CTOR, I_Function, I_FunctionPrototype, p,
             JS_UNDEFINED);
    JB_PROPS(cx, p, protos);
    JSValue hi = jfn_native(cx, cx->rt->atoms[SYM_hasInstance], jfn_has_instance, 1, 0);
    jo_define(cx, as_obj(p), cx->rt->atoms[SYM_hasInstance], &PD_DATA(hi, 0));
    JSValue t = cx->in[I_ThrowTypeError] = jfn_native(cx, AK(empty), throw_type_error, 0, 0);
    jo_define(cx, as_obj(t), AK(length), &PD_DATA(js_int(0), 0));
    jo_define(cx, as_obj(t), AK(name), &PD_DATA(AK(empty), 0));
    jo_prevent_ext(cx, as_obj(t));
    js_define_accessor(cx, p, S("caller"), t, t, JS_CONFIGURABLE);
    js_define_accessor(cx, p, S("arguments"), t, t, JS_CONFIGURABLE);
    kind(cx, "GeneratorFunction", FN_GEN, I_GeneratorFunction, I_GeneratorFunctionPrototype);
    kind(cx, "AsyncFunction", FN_ASYNC, I_AsyncFunction, I_AsyncFunctionPrototype);
    kind(cx, "AsyncGeneratorFunction", FN_ASYNC | FN_GEN, I_AsyncGeneratorFunction,
         I_AsyncGeneratorFunctionPrototype);
}
