#include "builtin.h"

/**
 * Return this: [Symbol.iterator] of every built-in iterator.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue return_this(JSCall* c) { return c->this_val; }

/**
 * Implement %ArrayIteratorPrototype%.next for arrays, array-likes and typed arrays.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue array_iter_next(JSCall* c) {
    JSContext* cx = c->cx;
    JSBoxObj* it  = (JSBoxObj*)jb_this(c, C_ARRAY_ITER, "Array Iterator.prototype.next");
    if (!it)
        return JS_EXCEPTION;
    if (!it->v)
        return vm_iter_result(cx, JS_UNDEFINED, true);
    JSObject* o = as_obj(it->v);
    i64 n, i = (i64)js_as_number(it->v2);
    if (o->h.cls == C_TYPEDARRAY && cx->typedarray_length) {
        if (!cx->typedarray_length(cx, o, &n))
            return JS_EXCEPTION;
    } else if (!jv_length(cx, o, &n))
        return JS_EXCEPTION;
    if (i >= n) {
        it->v = JS_EMPTY;
        return vm_iter_result(cx, JS_UNDEFINED, true);
    }
    it->v2 = jv_i64(i + 1);
    if (it->kind == 0)
        return vm_iter_result(cx, jv_i64(i), false);
    PropKey k;
    if (!jv_to_key(cx, jv_i64(i), &k))
        return JS_EXCEPTION;
    JSValue v = TRY(jo_get(cx, o, k, it->v));
    if (it->kind == 2) {
        JSValue pair[2] = {jv_i64(i), v};
        v               = js_array(cx, pair, 2);
    }
    return vm_iter_result(cx, v, false);
}

/**
 * Wrap an awaited value as an iterator result; the captured value is its done flag.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue unwrap_done(JSCall* c) {
    return vm_iter_result(c->cx, ARG(0), js_closure_get(c->callee, 0) == JS_TRUE);
}

/**
 * Close the captured iterator and throw the rejection it ended with.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue close_and_throw(JSCall* c) {
    Iter it = {js_closure_get(c->callee, 0), JS_UNDEFINED, false};
    js_throw(c->cx, ARG(0));
    return iter_close(c->cx, &it, JS_EXCEPTION);
}

/**
 * Implement next, throw and return of %AsyncFromSyncIteratorPrototype%.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue async_from_sync(JSCall* c) {
    JSContext* cx = c->cx;
    JSPromise* p  = jp_new(cx);
    JSBoxObj* b   = as_box(c->this_val);
    JSValue sync = b->v, f = b->v2, r;
    bool close = c->magic != RESUME_RETURN;
    if (c->magic != RESUME_NEXT) {
        f = jv_get_method(cx, sync, c->magic == RESUME_THROW ? AK(throw_) : AK(return_));
        if (f == JS_EXCEPTION)
            goto fail;
        if (js_is_undefined(f)) {
            if (c->magic == RESUME_RETURN) {
                jp_resolve(cx, p, vm_iter_result(cx, ARG(0), true));
                return vcell(p);
            }
            Iter it = {sync, JS_UNDEFINED, false};
            if (iter_close(cx, &it, JS_UNDEFINED) != JS_EXCEPTION)
                jerr_type(cx, "The iterator does not provide a 'throw' method");
            goto fail;
        }
    }
    r = jv_call(cx, f, sync, c->argc ? 1 : 0, c->argv);
    if (r == JS_EXCEPTION)
        goto fail;
    if (!v_obj(r)) {
        jerr_value(cx, JS_TYPE_ERROR, "Iterator result %s is not an object", r);
        goto fail;
    }
    JSValue d = jv_get(cx, r, AK(done));
    if (d == JS_EXCEPTION)
        goto fail;
    JSValue v = jv_get(cx, r, AK(value)), done = js_bool(jv_truthy(d));
    if (v == JS_EXCEPTION)
        goto fail;
    close      = close && done == JS_FALSE;
    JSValue vp = jp_promise_resolve(cx, cx->in[I_Promise], v);
    if (vp == JS_EXCEPTION) {
        if (close) {
            Iter it = {sync, JS_UNDEFINED, false};
            iter_close(cx, &it, JS_EXCEPTION);
        }
        goto fail;
    }
    jp_then_internal(cx, as_promise(vp), js_closure(cx, S(""), unwrap_done, 1, 0, &done, 1),
                     close ? js_closure(cx, S(""), close_and_throw, 1, 0, &sync, 1) : JS_UNDEFINED,
                     vcell(p));
    return vcell(p);
fail:
    if (cx->rt->terminating)
        return JS_EXCEPTION;
    jp_reject_pending(cx, p);
    return vcell(p);
}

/**
 * Implement next, throw and return of generators.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue gen_method(JSCall* c) {
    static const char* const names[] = {"next", "throw", "return"};
    return vm_gen_resume(c->cx, c->this_val, (ResumeMode)c->magic, ARG(0), names[c->magic]);
}

/**
 * Implement next, throw and return of async generators; the result is a promise.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue asyncgen_method(JSCall* c) {
    return vm_asyncgen_enqueue(c->cx, c->this_val, (ResumeMode)c->magic, ARG(0));
}

/**
 * Implement the abstract Iterator constructor, which only subclasses may construct with.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue iterator_ctor(JSCall* c) {
    if (js_is_undefined(c->new_target) || c->new_target == c->callee)
        return jerr_type(c->cx, js_is_undefined(c->new_target)
                                    ? "Constructor Iterator requires 'new'"
                                    : "Abstract class Iterator not directly constructable");
    JSValue p = TRY(jo_create_from_ctor(c->cx, c->new_target, I_IteratorPrototype));
    return vcell(jo_new(c->cx, p));
}

/**
 * GetIteratorDirect
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param it (Iter*)
 * @return (bool)
 */
static bool direct(JSContext* cx, JSValue o, Iter* it) {
    it->it   = o;
    it->done = false;
    it->next = jv_get(cx, o, AK(next));
    return it->next != JS_EXCEPTION;
}

/**
 * IteratorStep without the value read, as take/drop need it. 1 = result in *r, 0 done, -1 threw
 * @param cx (JSContext*)
 * @param it (JSValue)
 * @param next (JSValue)
 * @param r (JSValue*)
 * @return (int)
 */
static int step_raw(JSContext* cx, JSValue it, JSValue next, JSValue* r) {
    *r = jv_call(cx, next, it, 0, NULL);
    if (*r == JS_EXCEPTION)
        return -1;
    if (!v_obj(*r)) {
        jerr_value(cx, JS_TYPE_ERROR, "Iterator result %s is not an object", *r);
        return -1;
    }
    JSValue d = jv_get(cx, *r, AK(done));
    return d == JS_EXCEPTION ? -1 : !jv_truthy(d);
}

/**
 * Close an iterator while an exception is pending; always JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param it (JSValue)
 * @return (JSValue)
 */
static JSValue closing(JSContext* cx, JSValue it) {
    Iter i = {it, JS_UNDEFINED, false};
    return iter_close(cx, &i, JS_EXCEPTION);
}

enum { H_MAP, H_FILTER, H_TAKE, H_DROP, H_FLATMAP, H_CONCAT };

enum { HS_FRESH, HS_ACTIVE, HS_RUNNING, HS_DONE };

enum { HV_IT, HV_NEXT, HV_FN, HV_INNER, HV_INNER_NEXT, HV_LIMIT, HV_COUNT };

#define H_STATE(b) (*(uintptr_t*)(void*)&(b)->data)

/**
 * Create a suspended iterator helper of kind H_*.
 * @param cx (JSContext*)
 * @param kind (int)
 * @param it (JSValue)
 * @param next (JSValue)
 * @param fn (JSValue)
 * @param limit (JSValue)
 * @return (JSBoxObj*)
 */
static JSBoxObj* helper_new(JSContext* cx, int kind, JSValue it, JSValue next, JSValue fn,
                            JSValue limit) {
    JSBoxObj* b    = (JSBoxObj*)jo_new_class(cx, C_ITER_HELPER, sizeof(JSBoxObj),
                                             cx->in[I_IteratorHelperPrototype]);
    ValArray* a    = valarray_new(cx->rt, HV_COUNT);
    a->v[HV_IT]    = it;
    a->v[HV_NEXT]  = next;
    a->v[HV_FN]    = fn;
    a->v[HV_LIMIT] = limit;
    b->v           = vcell(a);
    b->v2          = js_int(0);
    b->kind        = (u32)kind;
    return b;
}

/**
 * GetIteratorFlattenable: strings are rejected unless allowed
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param strings (bool)
 * @param it (Iter*)
 * @return (bool)
 */
static bool flattenable(JSContext* cx, JSValue v, bool strings, Iter* it) {
    if (!v_obj(v) && !(strings && v_str(v))) {
        jerr_value(cx, JS_TYPE_ERROR, "%s is not an object", v);
        return false;
    }
    JSValue m = jv_get_method(cx, v, cx->rt->atoms[SYM_iterator]);
    if (m == JS_EXCEPTION)
        return false;
    JSValue i = v;
    if (!js_is_undefined(m)) {
        i = jv_call(cx, m, v, 0, NULL);
        if (i == JS_EXCEPTION)
            return false;
    }
    if (!v_obj(i)) {
        jerr_value(cx, JS_TYPE_ERROR, "%s is not an object", i);
        return false;
    }
    return direct(cx, i, it);
}

/**
 * Start iterating the next argument of Iterator.concat; 0 if none is left, -1 on exception.
 * @param cx (JSContext*)
 * @param b (JSBoxObj*)
 * @return (int)
 */
static int concat_open(JSContext* cx, JSBoxObj* b) {
    ValArray* a    = (ValArray*)vptr(b->v);
    JSObject* list = as_obj(a->v[HV_FN]);
    u32 i          = (u32)js_as_int(b->v2);
    if (i >= list->nelems)
        return 0;
    JSValue it = jv_call(cx, list->elems[i + 1], list->elems[i], 0, NULL);
    if (it == JS_EXCEPTION)
        return -1;
    if (!v_obj(it)) {
        jerr_value(cx, JS_TYPE_ERROR, "%s is not an object", it);
        return -1;
    }
    Iter in;
    if (!direct(cx, it, &in))
        return -1;
    a->v[HV_INNER]      = in.it;
    a->v[HV_INNER_NEXT] = in.next;
    b->v2               = js_int((i32)i + 2);
    return 1;
}

/**
 * Step the inner iterator of flatMap or concat; at its end it is dropped and 0 returned.
 * @param cx (JSContext*)
 * @param a (ValArray*)
 * @param out (JSValue*)
 * @return (int)
 */
static int inner_step(JSContext* cx, ValArray* a, JSValue* out) {
    JSValue r;
    int s = step_raw(cx, a->v[HV_INNER], a->v[HV_INNER_NEXT], &r);
    if (!s)
        a->v[HV_INNER] = JS_EMPTY;
    if (s <= 0)
        return s;
    *out = jv_get(cx, r, AK(value));
    return *out == JS_EXCEPTION ? -1 : 1;
}

/**
 * Pass v to the callback of map, filter or flatMap; 1 with *out, 0 to go on, -1 on exception.
 * @param cx (JSContext*)
 * @param b (JSBoxObj*)
 * @param v (JSValue)
 * @param out (JSValue*)
 * @return (int)
 */
static int helper_apply(JSContext* cx, JSBoxObj* b, JSValue v, JSValue* out) {
    ValArray* a     = (ValArray*)vptr(b->v);
    JSValue args[2] = {v, b->v2}, x = jv_call(cx, a->v[HV_FN], JS_UNDEFINED, 2, args);
    if (x == JS_EXCEPTION) {
        closing(cx, a->v[HV_IT]);
        return -1;
    }
    b->v2 = js_number(js_as_number(b->v2) + 1);
    if (b->kind == H_MAP || b->kind == H_FILTER) {
        *out = b->kind == H_MAP ? x : v;
        return b->kind == H_MAP || jv_truthy(x);
    }
    Iter in;
    if (!flattenable(cx, x, false, &in)) {
        closing(cx, a->v[HV_IT]);
        return -1;
    }
    a->v[HV_INNER]      = in.it;
    a->v[HV_INNER_NEXT] = in.next;
    return 0;
}

/**
 * 1 value, 0 finished, -1 threw
 * @param cx (JSContext*)
 * @param b (JSBoxObj*)
 * @param out (JSValue*)
 * @return (int)
 */
static int helper_step(JSContext* cx, JSBoxObj* b, JSValue* out) {
    ValArray* a = (ValArray*)vptr(b->v);
    JSValue r;
    for (;;) {
        if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
            return -1;
        if (b->kind == H_CONCAT && !a->v[HV_INNER]) {
            int s = concat_open(cx, b);
            if (s <= 0)
                return s;
        }
        if (a->v[HV_INNER]) {
            int s = inner_step(cx, a, out);
            if (s < 0 && b->kind == H_FLATMAP)
                closing(cx, a->v[HV_IT]);
            if (s)
                return s;
            continue;
        }
        if (b->kind == H_TAKE) {
            f64 left = js_as_number(a->v[HV_LIMIT]);
            if (left == 0) {
                Iter it = {a->v[HV_IT], JS_UNDEFINED, false};
                return iter_close(cx, &it, JS_UNDEFINED) == JS_EXCEPTION ? -1 : 0;
            }
            a->v[HV_LIMIT] = js_number(left - 1);
        }
        int s = step_raw(cx, a->v[HV_IT], a->v[HV_NEXT], &r);
        if (s <= 0)
            return s;
        if (b->kind == H_DROP && js_as_number(a->v[HV_LIMIT]) > 0) {
            a->v[HV_LIMIT] = js_number(js_as_number(a->v[HV_LIMIT]) - 1);
            continue;
        }
        *out = jv_get(cx, r, AK(value));
        if (*out == JS_EXCEPTION)
            return -1;
        if (b->kind == H_TAKE || b->kind == H_DROP)
            return 1;
        s = helper_apply(cx, b, *out, out);
        if (s)
            return s;
    }
}

/**
 * Return the this value as a helper that is not running; NULL with a TypeError otherwise.
 * @param c (JSCall*)
 * @param m (const char*)
 * @return (JSBoxObj*)
 */
static JSBoxObj* this_helper(JSCall* c, const char* m) {
    JSBoxObj* b = (JSBoxObj*)jb_this(c, C_ITER_HELPER, m);
    if (b && H_STATE(b) == HS_RUNNING) {
        jerr_type(c->cx, "Generator is already running");
        return NULL;
    }
    return b;
}

/**
 * Implement %IteratorHelperPrototype%.next.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue helper_next(JSCall* c) {
    JSBoxObj* b = this_helper(c, "Iterator Helper.prototype.next");
    if (!b)
        return JS_EXCEPTION;
    if (H_STATE(b) == HS_DONE)
        return vm_iter_result(c->cx, JS_UNDEFINED, true);
    H_STATE(b) = HS_RUNNING;
    JSValue v;
    int r      = helper_step(c->cx, b, &v);
    H_STATE(b) = r > 0 ? HS_ACTIVE : HS_DONE;
    return r < 0 ? JS_EXCEPTION : vm_iter_result(c->cx, r ? v : JS_UNDEFINED, !r);
}

/**
 * Implement %IteratorHelperPrototype%.return, closing the underlying iterators.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue helper_return(JSCall* c) {
    JSContext* cx = c->cx;
    JSBoxObj* b   = this_helper(c, "Iterator Helper.prototype.return");
    if (!b)
        return JS_EXCEPTION;
    if (H_STATE(b) != HS_DONE) {
        bool fresh  = H_STATE(b) == HS_FRESH;
        ValArray* a = (ValArray*)vptr(b->v);
        H_STATE(b)  = fresh ? HS_DONE : HS_RUNNING;
        JSValue r   = JS_UNDEFINED;
        Iter in = {a->v[HV_INNER], JS_UNDEFINED, false}, out = {a->v[HV_IT], JS_UNDEFINED, false};
        if (in.it && !fresh)
            r = iter_close(cx, &in, JS_UNDEFINED);
        if (b->kind != H_CONCAT)
            r = iter_close(cx, &out, r);
        H_STATE(b) = HS_DONE;
        if (r == JS_EXCEPTION)
            return r;
    }
    return vm_iter_result(cx, JS_UNDEFINED, true);
}

/**
 * Return the this value, or throw a TypeError naming method m if it is no object.
 * @param c (JSCall*)
 * @param m (const char*)
 * @return (JSValue)
 */
static JSValue need_object(JSCall* c, const char* m) {
    return v_obj(c->this_val) ? c->this_val : jb_incompatible(c->cx, m, c->this_val);
}

/**
 * Implement map, filter, take, drop and flatMap; bad arguments close the iterator.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue make_helper(JSCall* c) {
    static const char* const names[] = {"Iterator.prototype.map", "Iterator.prototype.filter",
                                        "Iterator.prototype.take", "Iterator.prototype.drop",
                                        "Iterator.prototype.flatMap"};
    JSContext* cx                    = c->cx;
    TRY(need_object(c, names[c->magic]));
    JSValue fn = JS_UNDEFINED, limit = JS_UNDEFINED;
    if (c->magic == H_TAKE || c->magic == H_DROP) {
        f64 d;
        if (!jv_to_num(cx, ARG(0), &d))
            return closing(cx, c->this_val);
        if (isnan(d) || trunc(d) < 0 || (d > 9007199254740991.0 && !isinf(d))) {
            jerr_value(cx, JS_RANGE_ERROR, "%s must be positive", ARG(0));
            return closing(cx, c->this_val);
        }
        limit = js_number(trunc(d) + 0.0);
    } else {
        fn = ARG(0);
        if (!jv_is_callable(fn)) {
            jerr_value(cx, JS_TYPE_ERROR, "%s is not a function", fn);
            return closing(cx, c->this_val);
        }
    }
    Iter it;
    if (!direct(cx, c->this_val, &it))
        return JS_EXCEPTION;
    return vcell(helper_new(cx, c->magic, it.it, it.next, fn, limit));
}

enum { C_FOREACH, C_SOME, C_EVERY, C_FIND, C_REDUCE, C_TOARRAY };

/**
 * Test whether the callback's result x ends some, every or find early.
 * @param magic (int)
 * @param x (JSValue)
 * @return (bool)
 */
static bool ends_search(int magic, JSValue x) {
    return ((magic == C_SOME || magic == C_FIND) && jv_truthy(x)) ||
           (magic == C_EVERY && !jv_truthy(x));
}

/**
 * Implement reduce, toArray, forEach, some, every and find of Iterator.prototype.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue consume(JSCall* c) {
    static const char* const names[] = {"Iterator.prototype.forEach", "Iterator.prototype.some",
                                        "Iterator.prototype.every",   "Iterator.prototype.find",
                                        "Iterator.prototype.reduce",  "Iterator.prototype.toArray"};
    JSContext* cx                    = c->cx;
    bool reduce                      = c->magic == C_REDUCE;
    TRY(need_object(c, names[c->magic]));
    if (c->magic != C_TOARRAY && !jv_is_callable(ARG(0))) {
        jerr_value(cx, JS_TYPE_ERROR, "%s is not a function", ARG(0));
        return closing(cx, c->this_val);
    }
    Iter it;
    JSValue v, acc = ARG(1);
    if (!direct(cx, c->this_val, &it))
        return JS_EXCEPTION;
    JSObject* arr = c->magic == C_TOARRAY ? jo_new_array(cx, 0) : NULL;
    f64 i         = 0;
    int r;
    if (reduce && c->argc < 2) {
        r = iter_step(cx, &it, &acc);
        if (r < 0)
            return JS_EXCEPTION;
        if (!r)
            return jerr_type(cx, "Reduce of a done iterator with no initial value");
        i = 1;
    }
    for (; (r = iter_step(cx, &it, &v)) > 0; i++) {
        if (UNLIKELY(--cx->rt->budget < 0) && !jerr_interrupt(cx))
            return JS_EXCEPTION;
        if (arr) {
            jo_array_push(cx, arr, v);
            continue;
        }
        JSValue args[] = {acc, v, js_number(i)};
        JSValue x      = jv_call(cx, ARG(0), JS_UNDEFINED, reduce ? 3 : 2, args + !reduce);
        if (x == JS_EXCEPTION)
            return iter_close(cx, &it, x);
        if (reduce)
            acc = x;
        else if (ends_search(c->magic, x))
            return iter_close(cx, &it, c->magic == C_FIND ? v : js_bool(c->magic == C_SOME));
    }
    if (r < 0)
        return JS_EXCEPTION;
    if (c->magic == C_SOME || c->magic == C_EVERY)
        return js_bool(c->magic == C_EVERY);
    return arr ? vcell(arr) : reduce ? acc : JS_UNDEFINED;
}

/**
 * Implement next and return of the wrapper made by Iterator.from.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue wrap_next(JSCall* c) {
    JSContext* cx = c->cx;
    JSBoxObj* b   = (JSBoxObj*)jb_this(c, C_WRAP_ITER, "%WrapForValidIteratorPrototype%.next");
    if (!b)
        return JS_EXCEPTION;
    if (!c->magic)
        return jv_call(cx, b->v2, b->v, 0, NULL);
    JSValue m = TRY(jv_get_method(cx, b->v, AK(return_)));
    return js_is_undefined(m) ? vm_iter_result(cx, JS_UNDEFINED, true)
                              : jv_call(cx, m, b->v, 0, NULL);
}

/**
 * Implement Iterator.from, wrapping iterators that do not inherit from Iterator.prototype.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue iterator_from(JSCall* c) {
    JSContext* cx = c->cx;
    Iter it;
    if (!flattenable(cx, ARG(0), true, &it))
        return JS_EXCEPTION;
    int r = jv_ordinary_has_instance(cx, cx->in[I_Iterator], it.it);
    if (r)
        return r < 0 ? JS_EXCEPTION : it.it;
    JSBoxObj* b = (JSBoxObj*)jo_new_class(cx, C_WRAP_ITER, sizeof(JSBoxObj),
                                          cx->in[I_WrapForValidIteratorPrototype]);
    b->v        = it.it;
    b->v2       = it.next;
    return vcell(b);
}

/**
 * Implement Iterator.concat; the iterables are opened one by one later.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue iterator_concat(JSCall* c) {
    JSContext* cx  = c->cx;
    JSObject* list = jo_new_array(cx, (u32)c->argc * 2);
    for (int i = 0; i < c->argc; i++) {
        if (!v_obj(c->argv[i]))
            return jerr_value(cx, JS_TYPE_ERROR, "%s is not an object", c->argv[i]);
        JSValue m = TRY(jv_get_method(cx, c->argv[i], cx->rt->atoms[SYM_iterator]));
        if (js_is_undefined(m))
            return jerr_value(cx, JS_TYPE_ERROR, "%s is not iterable", c->argv[i]);
        jo_array_push(cx, list, c->argv[i]);
        jo_array_push(cx, list, m);
    }
    return vcell(helper_new(cx, H_CONCAT, JS_UNDEFINED, JS_UNDEFINED, vcell(list), JS_UNDEFINED));
}

/**
 * Implement %IteratorPrototype%[Symbol.dispose]: call return() if there is one.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue iterator_dispose(JSCall* c) {
    JSValue m = TRY(jv_get_method(c->cx, c->this_val, c->cx->rt->atoms[A_return_]));
    return js_is_undefined(m) || jv_call(c->cx, m, c->this_val, 0, NULL) != JS_EXCEPTION
               ? JS_UNDEFINED
               : JS_EXCEPTION;
}

/**
 * %AsyncIteratorPrototype%[@@asyncDispose]
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue to_undefined(JSCall* c) { return JS_UNDEFINED; }

/**
 * Implement %AsyncIteratorPrototype%[Symbol.asyncDispose]: await return().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue async_dispose(JSCall* c) {
    JSContext* cx = c->cx;
    JSPromise* p  = jp_new(cx);
    JSValue m = jv_get_method(cx, c->this_val, AK(return_)), r = JS_UNDEFINED;
    if (m == JS_EXCEPTION)
        goto fail;
    if (js_is_undefined(m)) {
        jp_resolve(cx, p, JS_UNDEFINED);
        return vcell(p);
    }
    r = jv_call(cx, m, c->this_val, 0, NULL);
    if (r == JS_EXCEPTION)
        goto fail;
    r = jp_promise_resolve(cx, cx->in[I_Promise], r);
    if (r == JS_EXCEPTION)
        goto fail;
    jp_then_internal(cx, as_promise(r), jfn_native(cx, AK(empty), to_undefined, 0, 0), JS_UNDEFINED,
                     vcell(p));
    return vcell(p);
fail:
    if (cx->rt->terminating)
        return JS_EXCEPTION;
    jp_reject_pending(cx, p);
    return vcell(p);
}

/**
 * Accessors that look like data properties but are safe against the override mistake
 * (SetterThatIgnoresPrototypeProperties).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue weird_get(JSCall* c) {
    return c->magic ? c->cx->in[I_Iterator] : vcell(jstr_c(c->cx->rt, "Iterator"));
}

/**
 * Setter to match: define an own property on this, but refuse Iterator.prototype itself.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue weird_set(JSCall* c) {
    JSContext* cx = c->cx;
    PropKey k     = c->magic ? AK(constructor) : cx->rt->atoms[SYM_toStringTag];
    if (!v_obj(c->this_val))
        return jerr_type(cx, "Iterator.prototype setter called on non-object");
    if (c->this_val == cx->in[I_IteratorPrototype])
        return jerr_type(cx, "Cannot assign to this property on Iterator.prototype");
    PropDesc d;
    int r = jo_get_own(cx, as_obj(c->this_val), k, &d);
    if (r < 0)
        return JS_EXCEPTION;
    if (!r)
        return jo_create_data(cx, as_obj(c->this_val), k, ARG(0)) ? JS_UNDEFINED : JS_EXCEPTION;
    return jv_set(cx, c->this_val, k, ARG(0), true) < 0 ? JS_EXCEPTION : JS_UNDEFINED;
}

/**
 * Create an intrinsic prototype object with a Symbol.toStringTag, unless tag is NULL.
 * @param cx (JSContext*)
 * @param slot (Intrinsic)
 * @param parent (JSValue)
 * @param tag (const char*)
 * @return (JSValue)
 */
static JSValue tagged_proto(JSContext* cx, Intrinsic slot, JSValue parent, const char* tag) {
    JSValue p = jb_proto(cx, slot, parent);
    if (tag)
        jo_define(cx, as_obj(p), cx->rt->atoms[SYM_toStringTag], &PD_DATA(CSTR(tag), PA_C));
    return p;
}

/**
 * Install Iterator, its helpers and the prototypes of iterators and generators.
 * @param cx (JSContext*)
 * @return (void)
 */
void lib_iterator(JSContext* cx) {
    JSValue ip                   = jb_proto(cx, I_IteratorPrototype, JS_UNDEFINED),
            aip                  = jb_proto(cx, I_AsyncIteratorPrototype, JS_UNDEFINED);
    static const JSPropDef ipm[] = {
        JS_METHOD("@@iterator", return_this, 0, 0),
        JS_METHOD("reduce", consume, 1, C_REDUCE),
        JS_METHOD("toArray", consume, 0, C_TOARRAY),
        JS_METHOD("forEach", consume, 1, C_FOREACH),
        JS_METHOD("some", consume, 1, C_SOME),
        JS_METHOD("every", consume, 1, C_EVERY),
        JS_METHOD("find", consume, 1, C_FIND),
        JS_METHOD("filter", make_helper, 1, H_FILTER),
        JS_METHOD("map", make_helper, 1, H_MAP),
        JS_METHOD("take", make_helper, 1, H_TAKE),
        JS_METHOD("drop", make_helper, 1, H_DROP),
        JS_METHOD("flatMap", make_helper, 1, H_FLATMAP),
        JS_METHOD("@@dispose", iterator_dispose, 0, 0),
    };
    JB_PROPS(cx, ip, ipm);
    static const JSPropDef aipm[] = {JS_METHOD("@@asyncIterator", return_this, 0, 0),
                                     JS_METHOD("@@asyncDispose", async_dispose, 0, 0)};
    JB_PROPS(cx, aip, aipm);
    JSValue f                   = jb_class(cx, "Iterator", iterator_ctor, 0, 0, JB_CTOR, I_Iterator,
                                           I_IteratorPrototype, ip, JS_UNDEFINED);
    static const JSPropDef st[] = {JS_METHOD("from", iterator_from, 1, 0),
                                   JS_METHOD("concat", iterator_concat, 0, 0)};
    JB_PROPS(cx, f, st);
    jo_delete(cx, as_obj(ip), AK(constructor));
    static const JSPropDef weird[] = {{.name   = "constructor",
                                       .kind   = JS_DEF_ACCESSOR,
                                       .attrs  = JS_CONFIGURABLE,
                                       .fn     = weird_get,
                                       .setter = weird_set,
                                       .magic  = 1},
                                      {.name   = "@@toStringTag",
                                       .kind   = JS_DEF_ACCESSOR,
                                       .attrs  = JS_CONFIGURABLE,
                                       .fn     = weird_get,
                                       .setter = weird_set}};
    JB_PROPS(cx, ip, weird);

    cx->in[I_ArrayIteratorNext] =
        jb_method(cx, tagged_proto(cx, I_ArrayIteratorPrototype, ip, "Array Iterator"), "next",
                  array_iter_next, 0, 0);
    static const JSPropDef hp[] = {JS_METHOD("next", helper_next, 0, 0),
                                   JS_METHOD("return", helper_return, 0, 0)};
    JB_PROPS(cx, tagged_proto(cx, I_IteratorHelperPrototype, ip, "Iterator Helper"), hp);
    static const JSPropDef wp[] = {JS_METHOD("next", wrap_next, 0, 0),
                                   JS_METHOD("return", wrap_next, 0, 1)};
    JB_PROPS(cx, tagged_proto(cx, I_WrapForValidIteratorPrototype, ip, NULL), wp);
    static const JSPropDef sp[] = {JS_METHOD("next", async_from_sync, 1, RESUME_NEXT),
                                   JS_METHOD("throw", async_from_sync, 1, RESUME_THROW),
                                   JS_METHOD("return", async_from_sync, 1, RESUME_RETURN)};
    JB_PROPS(cx, tagged_proto(cx, I_AsyncFromSyncIteratorPrototype, aip, NULL), sp);

    static const JSPropDef gm[] = {JS_METHOD("next", gen_method, 1, RESUME_NEXT),
                                   JS_METHOD("return", gen_method, 1, RESUME_RETURN),
                                   JS_METHOD("throw", gen_method, 1, RESUME_THROW)};
    static const JSPropDef am[] = {JS_METHOD("next", asyncgen_method, 1, RESUME_NEXT),
                                   JS_METHOD("return", asyncgen_method, 1, RESUME_RETURN),
                                   JS_METHOD("throw", asyncgen_method, 1, RESUME_THROW)};
    for (int async = 0; async < 2; async++) {
        JSValue
            gp = jb_proto(cx, async ? I_AsyncGeneratorPrototype : I_GeneratorPrototype,
                          async ? aip : ip),
            gf = cx->in[async ? I_AsyncGeneratorFunctionPrototype : I_GeneratorFunctionPrototype];
        jo_define(cx, as_obj(gp), AK(constructor), &PD_DATA(gf, PA_C));
        js_define_props(cx, gp, async ? am : gm, 3);
        jo_define(cx, as_obj(gp), cx->rt->atoms[SYM_toStringTag],
                  &PD_DATA(CSTR(async ? "AsyncGenerator" : "Generator"), PA_C));
        jo_define(cx, as_obj(gf), AK(prototype), &PD_DATA(gp, PA_C));
        cx->in[async ? I_AsyncGeneratorNext : I_GeneratorNext] =
            jo_get(cx, as_obj(gp), AK(next), gp);
    }
}

/**
 * Return %AsyncIteratorPrototype% of the realm.
 * @param cx (JSContext*)
 * @return (JSValue)
 */
JSValue js_async_iterator_proto(JSContext* cx) { return cx->in[I_AsyncIteratorPrototype]; }
