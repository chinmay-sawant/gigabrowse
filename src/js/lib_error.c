#include "builtin.h"

static const struct {
    const char* name;
    Intrinsic ctor, proto;
} kinds[] = {
    {"Error", I_Error, I_ErrorPrototype},
    {"TypeError", I_TypeError, I_TypeErrorPrototype},
    {"RangeError", I_RangeError, I_RangeErrorPrototype},
    {"SyntaxError", I_SyntaxError, I_SyntaxErrorPrototype},
    {"ReferenceError", I_ReferenceError, I_ReferenceErrorPrototype},
    {"URIError", I_URIError, I_URIErrorPrototype},
    {"EvalError", I_EvalError, I_EvalErrorPrototype},
    {"AggregateError", I_AggregateError, I_AggregateErrorPrototype},
    {"SuppressedError", I_SuppressedError, I_SuppressedErrorPrototype},
};

enum { E_AGGREGATE = 7, E_SUPPRESSED = 8 };

/**
 * Implement InstallErrorCause; false on exception.
 * @param cx (JSContext*)
 * @param e (JSObject*)
 * @param opts (JSValue)
 * @return (bool)
 */
static bool install_cause(JSContext* cx, JSObject* e, JSValue opts) {
    if (!v_obj(opts))
        return true;
    int h = jo_has(cx, as_obj(opts), AK(cause));
    if (h <= 0)
        return h == 0;
    JSValue v = jo_get(cx, as_obj(opts), AK(cause), opts);
    if (v == JS_EXCEPTION)
        return false;
    jo_add(cx, e, AK(cause), v, PA_WC);
    return true;
}

/**
 * Implement all Error constructors, with or without new.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue error_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue nt    = js_is_undefined(c->new_target) ? c->callee : c->new_target;
    JSValue proto = TRY(jo_create_from_ctor(cx, nt, kinds[c->magic].proto));
    JSObject* e   = jerr_alloc(cx, proto);
    int m         = c->magic == E_AGGREGATE ? 1 : c->magic == E_SUPPRESSED ? 2 : 0;
    if (!js_is_undefined(ARG(m))) {
        JSValue s = TRY(jv_to_str(cx, ARG(m)));
        jo_add(cx, e, AK(message), s, PA_WC);
    }
    if (c->magic != E_SUPPRESSED && !install_cause(cx, e, ARG(m + 1)))
        return JS_EXCEPTION;
    if (c->magic == E_AGGREGATE) {
        JList l = {0};
        if (!iter_to_list(cx, ARG(0), &l))
            return JS_EXCEPTION;
        jo_add(cx, e, AK(errors), jo_array_from_list(cx, &l), PA_WC);
    } else if (c->magic == E_SUPPRESSED) {
        jo_add(cx, e, AK(error), ARG(0), PA_WC);
        jo_add(cx, e, AK(suppressed), ARG(1), PA_WC);
    }
    jerr_install_stack(cx, e, v_class(nt, C_FUNCTION) ? nt : JS_UNDEFINED);
    return vcell(e);
}

/**
 * Implement Error.prototype.toString for an object.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @return (JSValue)
 */
JSValue jerr_to_string(JSContext* cx, JSValue o) {
    JSValue n = TRY(jo_get(cx, as_obj(o), AK(name), o));
    n         = js_is_undefined(n) ? AK(Error) : TRY(jv_to_str(cx, n));
    JSValue m = TRY(jo_get(cx, as_obj(o), AK(message), o));
    m         = js_is_undefined(m) ? AK(empty) : TRY(jv_to_str(cx, m));
    if (!jstr_len(as_str(n)))
        return m;
    if (!jstr_len(as_str(m)))
        return n;
    n = TRY(jstr_concat(cx, as_str(n), as_str(CSTR(": "))));
    return jstr_concat(cx, as_str(n), as_str(m));
}

/**
 * Implement Error.prototype.toString; TypeError when this is no object.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue error_to_string(JSCall* c) {
    return v_obj(c->this_val) ? jerr_to_string(c->cx, c->this_val)
                              : jb_incompatible(c->cx, "Error.prototype.toString", c->this_val);
}

/**
 * Getter of the stack property that all errors share.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue stack_get(JSCall* c) { return jerr_get_stack(c->cx, c->this_val); }

/**
 * Setter of the stack property that all errors share.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue stack_set(JSCall* c) {
    return jerr_set_stack(c->cx, c->this_val, ARG(0)) ? JS_UNDEFINED : JS_EXCEPTION;
}

/**
 * Implement Error.captureStackTrace(object, hideAbove).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue capture_stack_trace(JSCall* c) {
    if (!v_obj(ARG(0)) || v_class(ARG(0), C_PROXY))
        return jerr_type(c->cx, "invalid_argument");
    jerr_install_stack(c->cx, as_obj(ARG(0)), ARG(1));
    return c->cx->rt->has_exc ? JS_EXCEPTION : JS_UNDEFINED;
}

/**
 * Implement Error.isError; host classes decide for their objects (DOMException).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue is_error(JSCall* c) {
    const JSClassDef* d = jhost_def(c->cx->rt, ARG(0));
    return js_bool(d ? d->is_error : js_is_error(ARG(0)));
}

/**
 * Install Error with its subclasses, the stack accessor and CallSite objects.
 * @param cx (JSContext*)
 * @return (void)
 */
void lib_error(JSContext* cx) {
    Accessor* a             = gc_alloc(cx->rt, sizeof(Accessor), T_ACCESSOR);
    cx->in[I_StackAccessor] = vcell(a);
    a->get                  = js_function(cx, S(""), stack_get, 0, 0, NULL);
    a->set                  = js_function(cx, S(""), stack_set, 1, 0, NULL);
    lib_callsite(cx);
    for (int i = 0; i < (int)ARRAY_LEN(kinds); i++) {
        JSValue proto = vcell(jo_new(cx, i ? cx->in[I_ErrorPrototype] : cx->in[I_ObjectPrototype]));
        JSValue f     = jb_class(cx, kinds[i].name, error_ctor,
                             i == E_AGGREGATE    ? 2
                                 : i == E_SUPPRESSED ? 3
                                                     : 1,
                                 i, JB_CTOR, kinds[i].ctor, kinds[i].proto, proto,
                             i ? cx->in[I_Error] : JS_UNDEFINED);
        js_define(cx, proto, S("name"), CSTR(kinds[i].name), JS_WC);
        js_define(cx, proto, S("message"), AK(empty), JS_WC);
        if (i)
            continue;
        jb_method(cx, proto, "toString", error_to_string, 0, 0);
        jb_method(cx, f, "captureStackTrace", capture_stack_trace, 2, 0);
        jb_method(cx, f, "isError", is_error, 1, 0);
        js_define(cx, f, S("stackTraceLimit"), js_int(10), JS_WEC);
        cx->sh_error = jshape_add(cx->rt, jshape_root(cx->rt, proto), AK(stack), PA_C | PA_ACC);
    }
}
