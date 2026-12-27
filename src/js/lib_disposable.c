#include "builtin.h"

/**
 * box: v = resource list, kind = disposed
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ctor(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue p     = TRY(jo_create_from_ctor(cx, c->new_target,
                                        c->magic ? I_AsyncDisposableStackPrototype
                                                     : I_DisposableStackPrototype));
    JSBoxObj* b   = (JSBoxObj*)jo_new_class(
        cx, c->magic ? C_ASYNC_DISPOSABLE_STACK : C_DISPOSABLE_STACK, sizeof(JSBoxObj), p);
    b->v  = vcell(jo_new_array(cx, 0));
    b->v2 = JS_UNDEFINED;
    return vcell(b);
}

enum { D_USE, D_ADOPT, D_DEFER, D_MOVE, D_DISPOSE, D_DISPOSED, D_ASYNC = 8 };

/**
 * Return the this value as a stack of the method's class; NULL with a TypeError otherwise.
 * @param c (JSCall*)
 * @return (JSBoxObj*)
 */
static JSBoxObj* self(JSCall* c) {
    static const char* const names[] = {"use", "adopt", "defer", "move", "dispose", "disposed"};
    bool async                       = c->magic & D_ASYNC;
    int op                           = c->magic & 7;
    char nm[64];
    snprintf(nm, sizeof nm, "%s%sDisposableStack.prototype.%s", op == D_DISPOSED ? "get " : "",
             async ? "Async" : "", async && op == D_DISPOSE ? "disposeAsync" : names[op]);
    return (JSBoxObj*)jb_this(c, async ? C_ASYNC_DISPOSABLE_STACK : C_DISPOSABLE_STACK, nm);
}

/**
 * Dispose function made by adopt(): call the captured callback with the captured value.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue adopted(JSCall* c) {
    JSValue v = js_closure_get(c->callee, 0);
    return jv_call(c->cx, js_closure_get(c->callee, 1), JS_UNDEFINED, 1, &v);
}

/**
 * Implement use, adopt, defer, move and disposed for both kinds of stack.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue method(JSCall* c) {
    JSContext* cx = c->cx;
    bool async    = c->magic & D_ASYNC;
    int op        = c->magic & 7;
    JSBoxObj* b   = self(c);
    if (!b)
        return JS_EXCEPTION;
    if (op == D_DISPOSED)
        return js_bool(b->kind);
    if (b->kind)
        return jerr_ref(cx, "Cannot add values to a disposed stack!");
    if (op == D_USE)
        return vm_add_resource(cx, as_obj(b->v), ARG(0), async) ? ARG(0) : JS_EXCEPTION;
    if (op == D_MOVE) {
        JSBoxObj* n = (JSBoxObj*)jo_new_class(
            cx, obj_class(&b->o), sizeof(JSBoxObj),
            cx->in[async ? I_AsyncDisposableStackPrototype : I_DisposableStackPrototype]);
        n->v    = b->v;
        n->v2   = JS_UNDEFINED;
        b->v    = vcell(jo_new_array(cx, 0));
        b->kind = 1;
        return vcell(n);
    }
    JSValue f = ARG(op == D_ADOPT);
    if (!jv_is_callable(f))
        return jerr_value(cx, JS_TYPE_ERROR, "%s is not a function", f);
    if (op == D_ADOPT) {
        JSValue caps[2] = {ARG(0), f};
        f               = js_closure(cx, S(""), adopted, 0, 0, caps, 2);
    }
    vm_push_resource(cx, as_obj(b->v), JS_UNDEFINED, f, async);
    return op == D_ADOPT ? ARG(0) : JS_UNDEFINED;
}

/**
 * Merge the pending exception into *err, wrapping an earlier one in a SuppressedError.
 * @param cx (JSContext*)
 * @param err (JSValue*)
 * @return (void)
 */
static void add_error(JSContext* cx, JSValue* err) {
    JSValue e = js_take_exception(cx);
    *err      = *err ? vm_suppressed_error(cx, e, *err) : e;
}

/**
 * Implement DisposableStack.prototype.dispose: release in reverse order, then throw what failed.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dispose(JSCall* c) {
    JSContext* cx = c->cx;
    JSBoxObj* b   = self(c);
    if (!b)
        return JS_EXCEPTION;
    if (b->kind)
        return JS_UNDEFINED;
    b->kind     = 1;
    JSValue err = JS_EMPTY, v;
    int r;
    while ((r = vm_dispose_step(cx, as_obj(b->v), &v))) {
        if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
            return JS_EXCEPTION;
        if (r < 0) {
            if (cx->rt->terminating)
                return JS_EXCEPTION;
            add_error(cx, &err);
        }
    }
    return err ? js_throw(cx, err) : JS_UNDEFINED;
}

static JSValue settled(JSCall* c);

/**
 * Release resources until one has to be awaited; settle the result promise at the end.
 * @param cx (JSContext*)
 * @param st (ValArray*)
 * @return (JSValue)
 */
static JSValue drive(JSContext* cx, ValArray* st) {
    int r;
    JSValue v;
    while ((r = vm_dispose_step(cx, as_obj(st->v[0]), &v))) {
        if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
            return JS_EXCEPTION;
        if (r > 0 && v) {
            v = jp_promise_resolve(cx, cx->in[I_Promise], v);
            if (v != JS_EXCEPTION) {
                JSValue cap = vcell(st);
                jp_then_internal(cx, as_promise(v), js_closure(cx, S(""), settled, 1, 0, &cap, 1),
                                 js_closure(cx, S(""), settled, 1, 1, &cap, 1), JS_UNDEFINED);
                return JS_UNDEFINED;
            }
            r = -1;
        }
        if (r < 0) {
            if (cx->rt->terminating)
                return JS_EXCEPTION;
            add_error(cx, &st->v[1]);
        }
    }
    if (st->v[1])
        jp_reject(cx, as_promise(st->v[2]), st->v[1]);
    else
        jp_resolve(cx, as_promise(st->v[2]), JS_UNDEFINED);
    return JS_UNDEFINED;
}

/**
 * Go on with disposeAsync after an awaited result; a rejection counts as an error.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue settled(JSCall* c) {
    ValArray* st = (ValArray*)vptr(js_closure_get(c->callee, 0));
    if (c->magic) {
        js_throw(c->cx, ARG(0));
        add_error(c->cx, &st->v[1]);
    }
    return drive(c->cx, st);
}

/**
 * Implement AsyncDisposableStack.prototype.disposeAsync; failures reject the returned promise.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dispose_async(JSCall* c) {
    JSContext* cx = c->cx;
    JSPromise* p  = jp_new(cx);
    JSBoxObj* b   = self(c);
    if (!b) {
        jp_reject_pending(cx, p);
        return vcell(p);
    }
    if (b->kind) {
        jp_resolve(cx, p, JS_UNDEFINED);
        return vcell(p);
    }
    b->kind      = 1;
    ValArray* st = valarray_new(cx->rt, 3);
    st->v[0]     = b->v;
    st->v[2]     = vcell(p);
    TRY(drive(cx, st));
    return vcell(p);
}

/**
 * Install DisposableStack and AsyncDisposableStack.
 * @param cx (JSContext*)
 * @return (void)
 */
void lib_disposable(JSContext* cx) {
    static const JSPropDef sync[] = {
        JS_METHOD("use", method, 1, D_USE),          JS_METHOD("adopt", method, 2, D_ADOPT),
        JS_METHOD("defer", method, 1, D_DEFER),      JS_METHOD("move", method, 0, D_MOVE),
        JS_METHOD("dispose", dispose, 0, D_DISPOSE), JS_GETTER("disposed", method, D_DISPOSED),
        JS_STRC("@@toStringTag", "DisposableStack"),
    };
    static const JSPropDef async[] = {
        JS_METHOD("use", method, 1, D_ASYNC | D_USE),
        JS_METHOD("adopt", method, 2, D_ASYNC | D_ADOPT),
        JS_METHOD("defer", method, 1, D_ASYNC | D_DEFER),
        JS_METHOD("move", method, 0, D_ASYNC | D_MOVE),
        JS_METHOD("disposeAsync", dispose_async, 0, D_ASYNC | D_DISPOSE),
        JS_GETTER("disposed", method, D_ASYNC | D_DISPOSED),
        JS_STRC("@@toStringTag", "AsyncDisposableStack"),
    };
    for (int a = 0; a < 2; a++) {
        jb_class(cx, a ? "AsyncDisposableStack" : "DisposableStack", ctor, 0, a, JB_CTOR_ONLY,
                 I_NONE, a ? I_AsyncDisposableStackPrototype : I_DisposableStackPrototype,
                 JS_UNDEFINED, JS_UNDEFINED);
        JSValue p = cx->in[a ? I_AsyncDisposableStackPrototype : I_DisposableStackPrototype];
        js_define_props(cx, p, a ? async : sync, ARRAY_LEN(sync));
        jo_define(cx, as_obj(p), cx->rt->atoms[a ? SYM_asyncDispose : SYM_dispose],
                  &PD_DATA(jo_get(cx, as_obj(p), atom_c(cx->rt, a ? "disposeAsync" : "dispose"), p),
                           PA_WC));
    }
}
