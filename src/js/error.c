#include "builtin.h"
#include <ctype.h>
#include <stdarg.h>

enum { TR_SCRIPT, TR_OFF, TR_DONE, TR_FRAMES, TR_STEP = 5 };

enum {
    TF_CONSTRUCT  = 1,
    TF_ASYNC      = 2,
    TF_ALL        = 4,
    TF_SETTLED    = 8,
    TF_ANY        = 16,
    TF_PROLOGUE   = 32,
    TF_COMBINATOR = TF_ALL | TF_SETTLED | TF_ANY
};

/**
 * Source offset for a bytecode position; callee_start selects where the callee begins.
 * @param c (const FnCode*)
 * @param pc (u32)
 * @param callee_start (bool)
 * @return (u32)
 */
u32 jcode_offset(const FnCode* c, u32 pc, bool callee_start) {
    const u8* p = c->pos;
    u32 at = 0, off = 0, best = c->src_start, want = pc + callee_start;
    for (u32 i = 0; i < c->npos; i++) {
        u32 v[2] = {0, 0};
        for (int j = 0; j < 2; j++) {
            int sh = 0;
            do {
                v[j] |= (u32)(*p & 127) << sh;
                sh += 7;
            } while (*p++ & 128);
        }
        at += v[0];
        off += (v[1] >> 1) ^ (0u - (v[1] & 1));
        if (at > want)
            break;
        best = off;
    }
    return best;
}

/**
 * Index the line starts of a script and note whether it is all ASCII.
 * @param s (Script*)
 * @return (void)
 */
static void build_lines(Script* s) {
    VEC(u32) l = {0};
    vec_push(&l, 0);
    const char* p = s->src;
    s->ascii      = true;
    for (size_t i = 0; i < s->len; i++) {
        u8 c = (u8)p[i];
        if (c >= 128) {
            s->ascii = false;
            if (c == 0xE2 && i + 2 < s->len && (u8)p[i + 1] == 0x80 && ((u8)p[i + 2] | 1) == 0xA9) {
                i += 2;
                vec_push(&l, (u32)i + 1);
            }
        } else if (c == '\n' || (c == '\r' && p[i + 1] != '\n'))
            vec_push(&l, (u32)i + 1);
    }
    s->lines  = l.p;
    s->nlines = (u32)l.n;
}

/**
 * Convert a source offset to line and column, the column in UTF-16 units from 1.
 * @param s (Script*)
 * @param off (u32)
 * @param line (int*)
 * @param col (int*)
 * @return (void)
 */
void jscript_linecol(Script* s, u32 off, int* line, int* col) {
    if (!s->lines)
        build_lines(s);
    if (off > s->len)
        off = (u32)s->len;
    u32 lo = 0, hi = s->nlines;
    while (hi - lo > 1) {
        u32 m = (lo + hi) / 2;
        if (s->lines[m] <= off)
            lo = m;
        else
            hi = m;
    }
    u32 st = s->lines[lo], c = off - st;
    if (!s->ascii) {
        c = 0;
        for (u32 i = st; i < off; i++) {
            u8 b = (u8)s->src[i];
            c += ((b & 0xC0) != 0x80) + (b >= 0xF0);
        }
    }
    *line = (int)lo + s->line;
    *col  = (int)c + 1;
}

/**
 * Look up a data property along the prototypes without running any code.
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (JSValue)
 */
static JSValue raw_lookup(JSObject* o, PropKey k) {
    for (int depth = 0; depth < 100; depth++) {
        u32 a;
        i32 s = jshape_find(o->shape, k, &a);
        if (s >= 0)
            return a & PA_ACC || !o->slots[s] ? JS_UNDEFINED : o->slots[s];
        if (!v_obj(o->shape->proto))
            break;
        o = as_obj(o->shape->proto);
    }
    return JS_UNDEFINED;
}

/**
 * Read Error.stackTraceLimit up to 200; -1 when it is no number, so take no trace.
 * @param cx (JSContext*)
 * @return (int)
 */
static int trace_limit(JSContext* cx) {
    if (!v_obj(cx->in[I_Error]))
        return 10;
    JSObject* e = as_obj(cx->in[I_Error]);
    u32 a;
    i32 s = jshape_find(e->shape, AK(stackTraceLimit), &a);
    if (s < 0 || a & PA_ACC || !js_is_number(e->slots[s]))
        return -1;
    f64 d = js_as_number(e->slots[s]);
    return d >= 1 ? (int)MIN(d, 200.0) : 0;
}

/**
 * Append the TR_STEP values of one frame.
 * @param cx (JSContext*)
 * @param l (JList*)
 * @param code (FnCode*)
 * @param pc (u32)
 * @param this_val (JSValue)
 * @param flags (int)
 * @param fn (JSFunction*)
 * @return (void)
 */
static void push_frame(JSContext* cx, JList* l, FnCode* code, u32 pc, JSValue this_val, int flags,
                       JSFunction* fn) {
    jlist_push(cx, l, code ? vcell(code) : JS_UNDEFINED);
    jlist_push(cx, l, js_int((i32)pc));
    jlist_push(cx, l, this_val ? this_val : JS_UNDEFINED);
    jlist_push(cx, l, js_int(flags));
    jlist_push(cx, l, fn ? vcell(fn) : JS_UNDEFINED);
}

/**
 * Append the async callers that wait for promise p, directly or through Promise.all and friends.
 * @param cx (JSContext*)
 * @param l (JList*)
 * @param limit (int)
 * @param p (JSValue)
 * @return (void)
 */
static void capture_async(JSContext* cx, JList* l, int limit, JSValue p) {
    for (int hops = 0; hops < 1000 && limit > 0 && v_class(p, C_PROMISE); hops++) {
        Reaction* r = as_promise(p)->reactions;
        int kind, index;
        if (!r || r->next)
            break;
        if (r->co) {
            push_frame(cx, l, r->co->code, r->co->pc, r->co->this_val, TF_ASYNC, r->co->fn);
            limit--;
            p = r->co->promise;
        } else if (jp_combinator_of(r, &kind, &index, &p)) {
            push_frame(cx, l, NULL, (u32)index, JS_UNDEFINED,
                       TF_ASYNC | (kind == 1   ? TF_SETTLED
                                   : kind == 2 ? TF_ANY
                                               : TF_ALL),
                       NULL);
            limit--;
        } else
            p = r->promise;
    }
}

/**
 * Whether a constructor is still at the instruction with which init_fields in compile.c begins it.
 * @param f (const Frame*)
 * @return (bool)
 */
static bool in_fields(const Frame* f) {
    enum { BEHIND_FIELDS = 7 };

    return f->code->fflags & FN_INIT_FIELDS && f->pc - f->code->bc < BEHIND_FIELDS;
}

/**
 * Append up to `limit` frames of the call stack and of the async callers awaiting it.
 * @param cx (JSContext*)
 * @param l (JList*)
 * @param limit (int)
 * @param skip_fn (JSValue)
 * @param skip (int)
 * @return (void)
 */
static void capture(JSContext* cx, JList* l, int limit, JSValue skip_fn, int skip) {
    JSRuntime* rt = cx->rt;
    Frame* f      = rt->fp;
    if (v_obj(skip_fn)) {
        Frame* g = f;
        while (g > rt->frames && vcell(g->fn) != skip_fn)
            g--;
        if (g > rt->frames)
            f = g - 1;
        else if (skip < 0)
            return;
    }
    for (; f > rt->frames && skip > 0; skip--)
        f--;
    Coroutine* co = NULL;
    for (; f > rt->frames && limit > 0; f--) {
        if (f->code->script->internal)
            continue;
        push_frame(cx, l, f->code, (u32)(f->pc - f->code->bc), f->this_val,
                   f->flags & FR_CONSTRUCT ? TF_CONSTRUCT | (in_fields(f) ? TF_PROLOGUE : 0) : 0,
                   f->fn);
        limit--;
        co     = f->co;
        u32 ff = f->code->fflags;
        if (ff & FN_STATIC_BLOCK && f - 1 > rt->frames) {
            f--;
            continue;
        }
    }
    capture_async(cx, l, limit, co ? co->promise : JS_UNDEFINED);
}

/**
 * Append a value when it is a string.
 * @param cx (JSContext*)
 * @param b (Buf*)
 * @param s (JSValue)
 * @return (void)
 */
static void put_js(JSContext* cx, Buf* b, JSValue s) {
    if (v_str(s))
        jstr_to_buf(cx->rt, as_str(s), b);
}

/**
 * Whether s is a string that is not empty.
 * @param s (JSValue)
 * @return (bool)
 */
static bool has_text(JSValue s) { return v_str(s) && jstr_len(as_str(s)); }

/**
 * Code of a frame, NULL for frames of Promise.all and friends.
 * @param f (const JSValue*)
 * @return (FnCode*)
 */
static FnCode* frame_code(const JSValue* f) {
    return v_is(f[0], T_CODE) ? (FnCode*)vptr(f[0]) : NULL;
}

/**
 * TF_* flags of a frame.
 * @param f (const JSValue*)
 * @return (int)
 */
static int frame_flags(const JSValue* f) { return js_as_int(f[3]); }

/**
 * Source offset at which a frame stands.
 * @param f (const JSValue*)
 * @return (u32)
 */
static u32 frame_offset(const JSValue* f) {
    FnCode* c = frame_code(f);
    if (frame_flags(f) & TF_PROLOGUE)
        return c->params_start ? c->params_start : c->src_start;
    return jcode_offset(frame_code(f), (u32)js_as_int(f[1]), false);
}

/**
 * Whether a frame's receiver is nullish or the global object.
 * @param f (const JSValue*)
 * @return (bool)
 */
static bool frame_toplevel(const JSValue* f) {
    if (js_is_nullish(f[2]))
        return true;
    FnCode* c = frame_code(f);
    return v_obj(f[2]) && as_obj(f[2]) == c->script->cx->global;
}

/**
 * Name of a function for traces, inferred when it has none; 0 when unknown.
 * @param c (const FnCode*)
 * @return (JSValue)
 */
JSValue jerr_debug_name(const FnCode* c) {
    JSContext* cx = c->script->cx;
    bool eval     = c->script->is_eval;
    if (!has_text(c->name) || (eval && c->src_start == 1 && c->name == AK(anonymous)))
        return c->inferred ? c->inferred : eval ? AK(eval) : 0;
    JSString* n = as_str(c->name);
    if (!(c->fflags & (FN_GETTER | FN_SETTER)) || (jstr_len(n) > 4 && jstr_at(n, 3) == ' '))
        return c->name;
    JSValue v = jstr_concat(cx, as_str(CSTR(c->fflags & FN_GETTER ? "get " : "set ")), n);
    return v == JS_EXCEPTION ? c->name : vcell(jstr_flat(cx->rt, as_str(v)));
}

/**
 * Name of the receiver's type for traces, found without running code; 0 for nullish.
 * @param cx (JSContext*)
 * @param t (JSValue)
 * @return (JSValue)
 */
JSValue jerr_type_name(JSContext* cx, JSValue t) {
    if (js_is_nullish(t))
        return 0;
    if (!v_obj(t))
        return js_is_number(t)     ? CSTR("Number")
               : v_str(t)          ? CSTR("String")
               : js_is_bool(t)     ? CSTR("Boolean")
               : v_is(t, T_SYMBOL) ? CSTR("Symbol")
                                   : CSTR("BigInt");
    JSObject* o = as_obj(t);
    if (o->h.cls == C_PROXY)
        return CSTR("Proxy");
    if (o->h.cls == C_FUNCTION && as_fn(t)->code->fflags & FN_CLASS_CTOR) {
        JSValue n = jerr_debug_name(as_fn(t)->code);
        if (n)
            return n;
    }
    if (o->h.flags & OF_CALLABLE)
        return CSTR("Function");
    JSValue c = raw_lookup(o, cx->rt->atoms[SYM_toStringTag]);
    if (has_text(c))
        return c;
    c = raw_lookup(o, AK(constructor));
    if (v_class(c, C_FUNCTION)) {
        JSValue n = jerr_debug_name(as_fn(c)->code);
        if (n)
            return n;
    } else if (v_class(c, C_NATIVE) && vptr(c) != vptr(cx->in[I_Object])) {
        c = raw_lookup(as_obj(c), AK(name));
        if (has_text(c))
            return c;
    }
    return CSTR(js_classes[o->h.cls].name);
}

/**
 * Find the property under which the receiver holds the function.
 * The result is undefined when there is none or more than one.
 * @param cx (JSContext*)
 * @param f (const JSValue*)
 * @return (JSValue)
 */
static JSValue method_name(JSContext* cx, const JSValue* f) {
    JSValue fn = f[4], found = JS_UNDEFINED;
    if (!v_obj(f[2]) || !v_obj(fn))
        return JS_UNDEFINED;
    JSObject* o = as_obj(f[2]);
    JSValue n   = frame_code(f)->name;
    PropKey k;
    if (has_text(n) && jv_to_key(cx, n, &k) && !key_is_index(k))
        for (JSObject* p = o; p->h.cls != C_PROXY; p = as_obj(p->shape->proto)) {
            u32 a;
            i32 s = jshape_find(p->shape, k, &a);
            if (s >= 0) {
                if (p->slots[s] == fn)
                    return n;
                break;
            }
            if (!v_obj(p->shape->proto))
                break;
        }
    for (int depth = 0; depth < 20 && o->h.cls != C_PROXY; depth++) {
        PropTable* t = o->shape->table;
        for (u32 i = 0; i < o->shape->n && i < 2000; i++) {
            PropKey pk = PROP_KEY(t->props[i]);
            JSValue v  = o->slots[i];
            if (!v_str(pk) || !v)
                continue;
            if (v_is(v, T_ACCESSOR)) {
                Accessor* a = (Accessor*)vptr(v);
                if (a->get != fn && a->set != fn)
                    continue;
            } else if (v != fn)
                continue;
            if (!js_is_undefined(found) && found != pk)
                return JS_UNDEFINED;
            found = pk;
        }
        if (!v_obj(o->shape->proto))
            break;
        o = as_obj(o->shape->proto);
    }
    return found;
}

/**
 * Name of a script: its sourceURL or URL, empty for eval code without one.
 * @param s (const Script*)
 * @return (Str)
 */
static Str script_name(const Script* s) {
    return s->source_url.n ? s->source_url : s->is_eval ? (Str){0} : s->url;
}

/**
 * Append ":line:column" of a source offset.
 * @param b (Buf*)
 * @param s (Script*)
 * @param off (u32)
 * @return (void)
 */
static void put_linecol(Buf* b, Script* s, u32 off) {
    int line, col;
    jscript_linecol(s, off, &line, &col);
    buf_printf(b, ":%d:%d", line, col);
}

/**
 * Append where eval was called: "eval at f (file:line:column)", nested if need be.
 * @param cx (JSContext*)
 * @param b (Buf*)
 * @param s (const Script*)
 * @return (void)
 */
static void put_eval_origin(JSContext* cx, Buf* b, const Script* s) {
    buf_puts(b, S("eval at "));
    for (int depth = 0;; depth++) {
        JSValue n = s->origin ? jerr_debug_name(s->origin) : 0;
        if (n && !s->origin->toplevel)
            put_js(cx, b, n);
        else
            buf_puts(b, S("<anonymous>"));
        if (!s->origin)
            return;
        Script* o = s->origin->script;
        Str url   = script_name(o);
        buf_puts(b, S(" ("));
        if (o->is_eval && !url.n && depth < 20) {
            buf_puts(b, S("eval at "));
            s = o;
            continue;
        }
        buf_puts(b, url.n ? url : S("<anonymous>"));
        put_linecol(b, o, jcode_offset(s->origin, s->origin_pc, false));
        for (; depth >= 0; depth--)
            buf_putc(b, ')');
        return;
    }
}

/**
 * Append file, line and column of a frame.
 * @param cx (JSContext*)
 * @param b (Buf*)
 * @param f (const JSValue*)
 * @return (void)
 */
static void put_location(JSContext* cx, Buf* b, const JSValue* f) {
    Script* s = frame_code(f)->script;
    Str url   = script_name(s);
    if (s->is_eval && !url.n) {
        put_eval_origin(cx, b, s);
        buf_puts(b, S(", "));
    }
    buf_puts(b, url.n ? url : S("<anonymous>"));
    put_linecol(b, s, frame_offset(f));
}

/**
 * Whether s looks like an identifier; any character beyond ASCII passes.
 * @param s (Str)
 * @return (bool)
 */
static bool is_identifier(Str s) {
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        if (!(isalnum(c) || c == '_' || c == '$' || c >= 128) || (!i && isdigit(c)))
            return false;
    }
    return s.n > 0;
}

/**
 * Append "Type.function [as method]" for a call with a receiver.
 * @param cx (JSContext*)
 * @param b (Buf*)
 * @param f (const JSValue*)
 * @return (void)
 */
static void put_method_call(JSContext* cx, Buf* b, const JSValue* f) {
    JSValue ty = jerr_type_name(frame_code(f)->script->cx, f[2]),
            fn = jerr_debug_name(frame_code(f)), m = method_name(cx, f);
    Buf fb = {0}, mb = {0};
    put_js(cx, &fb, fn);
    put_js(cx, &mb, m);
    if (fb.n) {
        if (has_text(ty) && is_identifier(buf_str(&fb))) {
            put_js(cx, b, ty);
            buf_putc(b, '.');
        }
        buf_puts(b, buf_str(&fb));
        size_t at = fb.n - mb.n;
        bool same =
            mb.n <= fb.n && !memcmp(fb.p + at, mb.p, mb.n) && (!at || strchr(". #", fb.p[at - 1]));
        if (mb.n && !same) {
            buf_puts(b, S(" [as "));
            buf_puts(b, buf_str(&mb));
            buf_putc(b, ']');
        }
    } else {
        if (has_text(ty)) {
            put_js(cx, b, ty);
            buf_putc(b, '.');
        }
        buf_puts(b, mb.n ? buf_str(&mb) : S("<anonymous>"));
    }
    buf_free(&fb);
    buf_free(&mb);
}

/**
 * Append the text of one frame without the leading "at".
 * @param cx (JSContext*)
 * @param b (Buf*)
 * @param f (const JSValue*)
 * @return (void)
 */
static void render_frame(JSContext* cx, Buf* b, const JSValue* f) {
    int fl = frame_flags(f);
    if (fl & TF_ASYNC)
        buf_puts(b, S("async "));
    if (!frame_code(f)) {
        buf_printf(b, "Promise.%s (index %d)",
                   fl & TF_ANY       ? "any"
                   : fl & TF_SETTLED ? "allSettled"
                                     : "all",
                   js_as_int(f[1]));
        return;
    }
    JSValue name = jerr_debug_name(frame_code(f));
    if (fl & TF_CONSTRUCT) {
        buf_puts(b, S("new "));
        if (name)
            put_js(cx, b, name);
        else
            buf_puts(b, S("<anonymous>"));
    } else if (!frame_toplevel(f) && !frame_code(f)->toplevel)
        put_method_call(cx, b, f);
    else if (name)
        put_js(cx, b, name);
    else {
        put_location(cx, b, f);
        return;
    }
    buf_puts(b, S(" ("));
    put_location(cx, b, f);
    buf_putc(b, ')');
}

/**
 * Append n values of frames, each on a line that starts with " at ".
 * @param cx (JSContext*)
 * @param b (Buf*)
 * @param v (const JSValue*)
 * @param n (u32)
 * @return (void)
 */
static void render_frames(JSContext* cx, Buf* b, const JSValue* v, u32 n) {
    for (u32 i = 0; i + TR_STEP <= n; i += TR_STEP) {
        buf_puts(b, i || b->n ? S("\n    at ") : S("    at "));
        render_frame(cx, b, v + i);
    }
}

/**
 * Length of a trace without the unused slots at its end.
 * @param a (ValArray*)
 * @return (u32)
 */
static u32 trace_len(ValArray* a) {
    u32 n = a->h.aux;
    while (n > TR_FRAMES && !a->v[n - TR_STEP])
        n -= TR_STEP;
    return n;
}

/**
 * Slot that holds the trace of an object, NULL when it has none.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @return (JSValue*)
 */
static JSValue* trace_slot(JSContext* cx, JSObject* o) {
    if (o->h.cls == C_ERROR)
        return &((JSBoxObj*)o)->v;
    u32 a;
    i32 s = jshape_find(o->shape, cx->rt->atoms[SYM_errorStack], &a);
    return s < 0 ? NULL : &o->slots[s];
}

/**
 * Find the object the accessor works on: the receiver or the nearest prototype with a trace.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSObject*)
 */
static JSObject* stack_holder(JSContext* cx, JSValue v) {
    for (int depth = 0; v_obj(v) && depth < 10000; depth++) {
        JSObject* o = as_obj(v);
        if (o->h.cls == C_PROXY)
            break;
        if (trace_slot(cx, o))
            return o;
        v = o->shape->proto;
    }
    return NULL;
}

/**
 * Append the error as a string, or a stand-in when converting it throws.
 * @param cx (JSContext*)
 * @param b (Buf*)
 * @param err (JSValue)
 * @return (void)
 */
static void append_error(JSContext* cx, Buf* b, JSValue err) {
    JSRuntime* rt = cx->rt;
    JSValue s     = jerr_to_string(cx, err);
    if (s != JS_EXCEPTION) {
        put_js(cx, b, s);
        return;
    }
    if (rt->terminating)
        return;
    s = js_take_exception(cx);
    s = v_obj(s)                             ? jerr_to_string(cx, s)
        : js_is_cell(s) && v_is(s, T_SYMBOL) ? JS_UNDEFINED
                                             : jv_to_str(cx, s);
    if (s == JS_EXCEPTION) {
        if (rt->terminating)
            return;
        js_take_exception(cx);
        buf_puts(b, S("<error>"));
        return;
    }
    buf_puts(b, S("<error: "));
    put_js(cx, b, s);
    buf_putc(b, '>');
}

/**
 * Create the array of CallSite objects for Error.prepareStackTrace.
 * @param cx (JSContext*)
 * @param a (ValArray*)
 * @return (JSValue)
 */
static JSValue call_sites(JSContext* cx, ValArray* a) {
    JList l = {0};
    u32 n   = trace_len(a);
    for (u32 i = TR_FRAMES; i < n; i += TR_STEP) {
        ValArray* f = valarray_new(cx->rt, TR_STEP);
        memcpy(f->v, a->v + i, TR_STEP * sizeof(JSValue));
        JSObject* o       = jo_alloc(cx, C_CALLSITE, sizeof(JSBoxObj),
                                     jshape_root(cx->rt, cx->in[I_CallSitePrototype]), 0, 0);
        ((JSBoxObj*)o)->v = vcell(f);
        jlist_push(cx, &l, vcell(o));
    }
    return jo_array_from_list(cx, &l);
}

/**
 * Build the value of `stack`, by Error.prepareStackTrace when it is set.
 * @param cx (JSContext*)
 * @param err (JSValue)
 * @param a (ValArray*)
 * @return (JSValue)
 */
static JSValue format_stack(JSContext* cx, JSValue err, ValArray* a) {
    JSRuntime* rt = cx->rt;
    if (!rt->formatting_stack && v_obj(cx->in[I_Error])) {
        JSValue prep =
            TRY(jo_get(cx, as_obj(cx->in[I_Error]), AK(prepareStackTrace), cx->in[I_Error]));
        if (jv_is_callable(prep)) {
            JSValue args[2]      = {err, call_sites(cx, a)};
            rt->formatting_stack = true;
            JSValue r            = jv_call(cx, prep, cx->in[I_Error], 2, args);
            rt->formatting_stack = false;
            return r;
        }
    }
    Buf b = {0};
    append_error(cx, &b, err);
    render_frames(cx, &b, a->v + TR_FRAMES, trace_len(a) - TR_FRAMES);
    JSValue r = vcell(jstr_utf8(rt, buf_str(&b)));
    buf_free(&b);
    return r;
}

/**
 * Implement the getter of `stack`, which formats the trace on first use.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jerr_get_stack(JSContext* cx, JSValue v) {
    JSObject* o = stack_holder(cx, v);
    if (!o)
        return JS_UNDEFINED;
    JSValue t = *trace_slot(cx, o);
    if (!v_is(t, T_VALARRAY))
        return JS_UNDEFINED;
    ValArray* a = (ValArray*)vptr(t);
    if (!a->v[TR_DONE]) {
        JSValue s     = TRY(format_stack(cx, vcell(o), a));
        a->v[TR_DONE] = s;
    }
    return a->v[TR_DONE];
}

/**
 * Append the name and message of an error and where it was made, without running any code of the
 * page: overridden getters and Error.prepareStackTrace are not asked.
 * @param cx (JSContext*)
 * @param err (JSValue) an object
 * @param b (Buf*)
 * @return (void)
 */
void jerr_describe(JSContext* cx, JSValue err, Buf* b) {
    JSObject* o       = as_obj(err);
    const JSValue* t  = trace_slot(cx, o);
    ValArray* a       = t && v_is(*t, T_VALARRAY) ? (ValArray*)vptr(*t) : NULL;
    const JSValue was = a ? a->v[TR_DONE] : 0;
    if (was && v_str(was) && jstr_len(as_str(was))) {
        put_js(cx, b, was);
        return;
    }
    const JSValue name = raw_lookup(o, AK(name)), msg = raw_lookup(o, AK(message));
    if (v_str(name))
        put_js(cx, b, name);
    else
        buf_puts(b, S("Error"));
    if (v_str(msg) && jstr_len(as_str(msg))) {
        buf_puts(b, S(": "));
        put_js(cx, b, msg);
    }
    if (a && !was)
        render_frames(cx, b, a->v + TR_FRAMES, trace_len(a) - TR_FRAMES);
}

/**
 * Implement the setter of `stack`, which replaces the text of the trace.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param stack (JSValue)
 * @return (bool)
 */
bool jerr_set_stack(JSContext* cx, JSValue v, JSValue stack) {
    JSObject* o = stack_holder(cx, v);
    if (!o)
        return true;
    JSValue* t = trace_slot(cx, o);
    if (!v_is(*t, T_VALARRAY)) {
        ValArray* a = valarray_new(cx->rt, TR_FRAMES);
        *t          = vcell(a);
    }
    ((ValArray*)vptr(*t))->v[TR_DONE] = stack;
    return true;
}

/**
 * Capture a trace as a value array; undefined when limit is negative.
 * @param cx (JSContext*)
 * @param limit (int)
 * @param skip_fn (JSValue)
 * @param skip (int)
 * @return (JSValue)
 */
static JSValue make_trace(JSContext* cx, int limit, JSValue skip_fn, int skip) {
    if (limit < 0)
        return JS_UNDEFINED;
    JList l = {.a = valarray_new(cx->rt, TR_FRAMES + (u32)MIN(limit, 10) * TR_STEP),
               .n = TR_FRAMES};
    capture(cx, &l, limit, skip_fn, skip);
    return vcell(l.a);
}

/**
 * Give an error its trace.
 * On any other object (Error.captureStackTrace) it also defines the accessor.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param skip_fn (JSValue)
 * @return (void)
 */
void jerr_install_stack(JSContext* cx, JSObject* o, JSValue skip_fn) {
    int limit = trace_limit(cx);
    if (o->h.cls == C_ERROR)
        ((JSBoxObj*)o)->v = make_trace(cx, limit, skip_fn, 0);
    u32 a;
    JSValue acc = cx->in[I_StackAccessor];
    i32 s       = jshape_find(o->shape, AK(stack), &a);
    if (s < 0 || o->slots[s] != acc) {
        Accessor* ac = (Accessor*)vptr(acc);
        PropDesc d   = {.value = JS_UNDEFINED,
                        .get   = ac->get,
                        .set   = ac->set,
                        .flags = PD_HAS_GET | PD_HAS_SET | PD_HAS_E | PD_HAS_C | PA_C | PA_ACC};
        if (!jo_define_or_throw(cx, o, AK(stack), &d))
            return;
    }
    if (o->h.cls == C_ERROR)
        return;
    JSValue t = make_trace(cx, limit, skip_fn, -1), *slot = trace_slot(cx, o);
    if (slot)
        *slot = t;
    else
        jo_add(cx, o, cx->rt->atoms[SYM_errorStack], t, 0);
}

/**
 * Allocate an error whose trace is not taken yet; its first slot is `stack`.
 * @param cx (JSContext*)
 * @param proto (JSValue)
 * @return (JSObject*)
 */
JSObject* jerr_alloc(JSContext* cx, JSValue proto) {
    Shape* sh   = cx->sh_error->proto == proto
                      ? cx->sh_error
                      : jshape_add(cx->rt, jshape_root(cx->rt, proto), AK(stack), PA_C | PA_ACC);
    JSObject* o = jo_alloc(cx, C_ERROR, sizeof(JSBoxObj) + 32, sh, 4, sizeof(JSBoxObj));
    o->slots[0] = cx->in[I_StackAccessor];
    return o;
}

/**
 * Render the current call stack into the arena, leaving out `skip` frames.
 * @param cx (JSContext*)
 * @param arena (Arena*)
 * @param skip (int)
 * @return (Str)
 */
Str js_capture_stack(JSContext* cx, Arena* arena, int skip) {
    JList l = {0};
    capture(cx, &l, 100, JS_UNDEFINED, skip);
    Buf b = {0};
    if (l.n)
        render_frames(cx, &b, l.a->v, l.n);
    Str r = arena_str(arena, buf_str(&b));
    buf_free(&b);
    return r;
}

/**
 * Record the place in a script at which a syntax error was found.
 * @param cx (JSContext*)
 * @param err (JSValue)
 * @param s (Script*)
 * @param off (u32)
 * @return (void)
 */
void jerr_set_script_pos(JSContext* cx, JSValue err, Script* s, u32 off) {
    JSBoxObj* b = as_box(err);
    if (!v_is(b->v, T_VALARRAY))
        b->v = vcell(valarray_new(cx->rt, TR_FRAMES));
    ValArray* a     = (ValArray*)vptr(b->v);
    a->v[TR_SCRIPT] = vcell(s);
    a->v[TR_OFF]    = js_int((i32)off);
}

/**
 * Find file, line and column of a thrown value; false when unknown.
 * @param cx (JSContext*)
 * @param err (JSValue)
 * @param file (Str*)
 * @param line (int*)
 * @param col (int*)
 * @return (bool)
 */
bool js_error_location(JSContext* cx, JSValue err, Str* file, int* line, int* col) {
    if (!js_is_error(err) && cx->rt->thrown_in && cx->rt->thrown == err) {
        Script* in = cx->rt->thrown_in;
        int l, c;
        jscript_linecol(in, cx->rt->thrown_at, &l, &c);
        if (file)
            *file = in->source_url.n ? in->source_url : in->url;
        if (line)
            *line = l;
        if (col)
            *col = c;
        return true;
    }
    if (!js_is_error(err) || !v_is(as_box(err)->v, T_VALARRAY))
        return false;
    ValArray* a = (ValArray*)vptr(as_box(err)->v);
    Script* s;
    u32 off;
    if (v_is(a->v[TR_SCRIPT], T_SCRIPT)) {
        s   = (Script*)vptr(a->v[TR_SCRIPT]);
        off = (u32)js_as_int(a->v[TR_OFF]);
    } else {
        FnCode* c = trace_len(a) > TR_FRAMES ? frame_code(a->v + TR_FRAMES) : NULL;
        if (!c)
            return false;
        s   = c->script;
        off = frame_offset(a->v + TR_FRAMES);
    }
    int l, c2;
    jscript_linecol(s, off, &l, &c2);
    if (file)
        *file = s->source_url.n ? s->source_url : s->url;
    if (line)
        *line = l;
    if (col)
        *col = c2;
    return true;
}

/**
 * Create an error of a type; an undefined msg leaves out the message.
 * @param cx (JSContext*)
 * @param t (JSErrorType)
 * @param msg (JSValue)
 * @return (JSValue)
 */
JSValue jerr_new(JSContext* cx, JSErrorType t, JSValue msg) {
    static const u8 protos[] = {I_ErrorPrototype,          I_TypeErrorPrototype,
                                I_RangeErrorPrototype,     I_SyntaxErrorPrototype,
                                I_ReferenceErrorPrototype, I_URIErrorPrototype,
                                I_EvalErrorPrototype};
    JSValue proto            = cx->in[protos[t]];
    JSObject* o              = jerr_alloc(cx, proto);
    if (!js_is_undefined(msg))
        jo_add(cx, o, AK(message), msg, PA_WC);
    jerr_install_stack(cx, o, JS_UNDEFINED);
    return vcell(o);
}

/**
 * Make v the pending exception, unless the runtime is terminating; returns JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue js_throw(JSContext* cx, JSValue v) {
    JSRuntime* rt = cx->rt;
    if (rt->terminating)
        return JS_EXCEPTION;
    rt->exc     = v;
    rt->has_exc = true;
    return JS_EXCEPTION;
}

/**
 * Whether an exception is pending.
 * @param cx (JSContext*)
 * @return (bool)
 */
bool js_has_exception(JSContext* cx) { return cx->rt->has_exc; }

/**
 * Whether the host stopped the script through the interrupt hook.
 * @param cx (JSContext*)
 * @return (bool)
 */
bool js_stopped(JSContext* cx) { return cx->rt->terminating && cx->rt->exc == JS_NULL; }

/**
 * Return the pending exception and clear it; undefined when there is none.
 * @param cx (JSContext*)
 * @return (JSValue)
 */
JSValue js_take_exception(JSContext* cx) {
    JSRuntime* rt = cx->rt;
    if (!rt->has_exc)
        return JS_UNDEFINED;
    if (rt->terminating && rt->fp > rt->frames)
        return rt->exc;
    JSValue e   = rt->exc;
    rt->exc     = JS_UNDEFINED;
    rt->has_exc = rt->terminating = false;
    return e;
}

/**
 * Throw an error with the text of b and free the buffer.
 * @param cx (JSContext*)
 * @param t (JSErrorType)
 * @param b (Buf*)
 * @return (JSValue)
 */
static JSValue throw_msg(JSContext* cx, JSErrorType t, Buf* b) {
    JSValue m = vcell(jstr_utf8(cx->rt, buf_str(b)));
    buf_free(b);
    return js_throw(cx, jerr_new(cx, t, m));
}

/**
 * Throw an error with a printf-style message of any length.
 * @param cx (JSContext*)
 * @param t (JSErrorType)
 * @param fmt (const char*)
 * @param ap (va_list)
 * @return (JSValue)
 */
static JSValue throw_fmt(JSContext* cx, JSErrorType t, const char* fmt, va_list ap) {
    char tmp[256];
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    Buf b = {0};
    if (n >= (int)sizeof tmp) {
        buf_reserve(&b, (size_t)n + 1);
        vsnprintf(b.p, (size_t)n + 1, fmt, ap2);
        b.n = (size_t)n;
    } else
        buf_put(&b, tmp, (size_t)MAX(n, 0));
    va_end(ap2);
    return throw_msg(cx, t, &b);
}

#define THROW_FMT(t)                                                                               \
    do {                                                                                           \
        va_list ap;                                                                                \
        va_start(ap, fmt);                                                                         \
        throw_fmt(cx, t, fmt, ap);                                                                 \
        va_end(ap);                                                                                \
        return JS_EXCEPTION;                                                                       \
    } while (0)

/**
 * Throw an error of a type with a printf-style message; returns JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param t (JSErrorType)
 * @param fmt (const char*)
 * @return (JSValue)
 */
JSValue js_throw_error(JSContext* cx, JSErrorType t, const char* fmt, ...) { THROW_FMT(t); }

/**
 * Throw a TypeError with a printf-style message; returns JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param fmt (const char*)
 * @return (JSValue)
 */
JSValue jerr_type(JSContext* cx, const char* fmt, ...) { THROW_FMT(JS_TYPE_ERROR); }

/**
 * Throw a RangeError with a printf-style message; returns JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param fmt (const char*)
 * @return (JSValue)
 */
JSValue jerr_range(JSContext* cx, const char* fmt, ...) { THROW_FMT(JS_RANGE_ERROR); }

/**
 * Throw a ReferenceError with a printf-style message; returns JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param fmt (const char*)
 * @return (JSValue)
 */
JSValue jerr_ref(JSContext* cx, const char* fmt, ...) { THROW_FMT(JS_REFERENCE_ERROR); }

/**
 * Throw an error whose message is fmt with its %s replaced by arg, which is freed.
 * @param cx (JSContext*)
 * @param t (JSErrorType)
 * @param fmt (const char*)
 * @param arg (Buf*)
 * @return (JSValue)
 */
static JSValue splice(JSContext* cx, JSErrorType t, const char* fmt, Buf* arg) {
    const char* p = strstr(fmt, "%s");
    if (!p)
        panic("message without %%s: %s", fmt);
    Buf b = {0};
    buf_put(&b, fmt, (size_t)(p - fmt));
    buf_puts(&b, buf_str(arg));
    buf_puts(&b, str_c(p + 2));
    buf_free(arg);
    return throw_msg(cx, t, &b);
}

/**
 * Throw an error that names a property key at the %s of fmt.
 * @param cx (JSContext*)
 * @param t (JSErrorType)
 * @param fmt (const char*)
 * @param k (PropKey)
 * @return (JSValue)
 */
JSValue jerr_key(JSContext* cx, JSErrorType t, const char* fmt, PropKey k) {
    Buf b = {0};
    if (!key_is_index(k) && vptr(k)->type == T_SYMBOL) {
        bool priv = as_sym(k)->kind == SYM_PRIVATE;
        if (!priv)
            buf_puts(&b, S("Symbol("));
        put_js(cx, &b, as_sym(k)->desc);
        if (!priv)
            buf_putc(&b, ')');
    } else
        put_js(cx, &b, key_to_value(cx->rt, k));
    return splice(cx, t, fmt, &b);
}

/**
 * Throw an error that describes a value at the %s of fmt.
 * @param cx (JSContext*)
 * @param t (JSErrorType)
 * @param fmt (const char*)
 * @param v (JSValue)
 * @return (JSValue)
 */
JSValue jerr_value(JSContext* cx, JSErrorType t, const char* fmt, JSValue v) {
    Buf b = {0};
    jv_describe(cx, v, &b);
    return splice(cx, t, fmt, &b);
}

/**
 * Throw the RangeError for a full call stack; always returns false.
 * @param cx (JSContext*)
 * @return (bool)
 */
bool jerr_stack_check(JSContext* cx) {
    if (!cx->rt->terminating)
        jerr_range(cx, "Maximum call stack size exceeded");
    return false;
}

#define POLL_BUDGET 20000

/**
 * Poll memory limit and interrupt hook when the budget is used up; false to stop.
 * @param cx (JSContext*)
 * @return (bool)
 */
bool jerr_interrupt(JSContext* cx) {
    JSRuntime* rt = cx->rt;
    rt->budget    = POLL_BUDGET;
    if (rt->terminating)
        return false;
    if (rt->out_of_memory) {
        if (!rt->gc_off)
            gc_collect(rt);
        if (rt->out_of_memory) {
            jerr_range(cx, "JavaScript heap out of memory");
            rt->terminating = true;
            rt->budget      = 0;
            return false;
        }
    }
    rt->polled = cx;
    if (rt->interrupt && rt->interrupt(rt->interrupt_ud)) {
        Str file;
        int col;
        rt->stop_line = 0;
        if (js_running(rt, &file, &rt->stop_line, &col))
            snprintf(rt->stop_file, sizeof rt->stop_file, STR_FMT, STR_ARG(file));
        rt->exc     = JS_NULL;
        rt->has_exc = rt->terminating = true;
        rt->budget                    = 0;
        return false;
    }
    return true;
}

/**
 * Ask on behalf of a C function whether the script may go on.
 * @param cx (JSContext*)
 * @return (bool)
 */
bool js_go_on(JSContext* cx) { return jerr_interrupt(cx); }

/**
 * Make the next loop or call ask the interrupt function; safe from any thread.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void js_poll_soon(JSRuntime* rt) { __atomic_store_n(&rt->budget, 0, __ATOMIC_RELAXED); }

/**
 * Find where the running function starts; false when no script is on the stack.
 * @param rt (JSRuntime*)
 * @param file (Str*) borrowed from the script
 * @param line (int*)
 * @param col (int*)
 * @return (bool)
 */
bool js_running(JSRuntime* rt, Str* file, int* line, int* col) {
    if (rt->fp == rt->frames || !rt->fp->code)
        return false;
    FnCode* code = rt->fp->code;
    *file        = code->script->url;
    jscript_linecol(code->script, code->src_start, line, col);
    return true;
}

/**
 * Where the function started that the interrupt function stopped last; false when it was a native.
 * @param cx (JSContext*)
 * @param file (Str*) cut when it is long; valid until the next stop
 * @param line (int*)
 * @return (bool)
 */
bool js_stopped_at(JSContext* cx, Str* file, int* line) {
    *file = str_c(cx->rt->stop_file);
    *line = cx->rt->stop_line;
    return *line > 0;
}

enum {
    CS_THIS,
    CS_TYPE,
    CS_FUNCTION,
    CS_NAME,
    CS_METHOD,
    CS_FILE,
    CS_LINE,
    CS_COLUMN,
    CS_ORIGIN,
    CS_URL,
    CS_ENC_LINE,
    CS_ENC_COLUMN,
    CS_POSITION,
    CS_PROMISE_INDEX,
    CS_TOPLEVEL,
    CS_EVAL,
    CS_NATIVE,
    CS_CONSTRUCTOR,
    CS_ASYNC,
    CS_ALL,
    CS_STRING
};

/**
 * Turn a missing or undefined value into null.
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue or_null(JSValue v) { return v && !js_is_undefined(v) ? v : JS_NULL; }

/**
 * Create a string, or undefined when it is empty.
 * @param cx (JSContext*)
 * @param s (Str)
 * @return (JSValue)
 */
static JSValue str_or_undef(JSContext* cx, Str s) { return s.n ? js_string(cx, s) : JS_UNDEFINED; }

/**
 * Implement the methods of CallSite that need no code, shared by the frames of Promise.all.
 * Returns JS_EMPTY for any other method.
 * @param cx (JSContext*)
 * @param f (const JSValue*)
 * @param what (int)
 * @return (JSValue)
 */
static JSValue callsite_flag(JSContext* cx, const JSValue* f, int what) {
    int fl = frame_flags(f);
    switch (what) {
    case CS_ASYNC:
        return js_bool(fl & TF_ASYNC);
    case CS_ALL:
        return js_bool(fl & TF_ALL);
    case CS_PROMISE_INDEX:
        return fl & TF_COMBINATOR ? f[1] : JS_NULL;
    case CS_CONSTRUCTOR:
        return js_bool(fl & TF_CONSTRUCT);
    case CS_NATIVE:
        return JS_FALSE;
    case CS_STRING: {
        Buf b = {0};
        render_frame(cx, &b, f);
        JSValue r = vcell(jstr_utf8(cx->rt, buf_str(&b)));
        buf_free(&b);
        return r;
    }
    default:
        return JS_EMPTY;
    }
}

/**
 * Number of UTF-16 units of a script before a source offset.
 * @param s (const Script*)
 * @param off (u32)
 * @return (JSValue)
 */
static JSValue utf16_position(const Script* s, u32 off) {
    u32 n = 0;
    for (u32 i = 0; i < off; i++) {
        u8 ch = (u8)s->src[i];
        n += ((ch & 0xC0) != 0x80) + (ch >= 0xF0);
    }
    return js_int((i32)n);
}

/**
 * Implement getEvalOrigin for a frame of script s.
 * @param cx (JSContext*)
 * @param s (Script*)
 * @return (JSValue)
 */
static JSValue eval_origin(JSContext* cx, Script* s) {
    if (!s->is_eval)
        return JS_UNDEFINED;
    if (s->source_url.n)
        return js_string(cx, s->source_url);
    Buf b = {0};
    put_eval_origin(cx, &b, s);
    JSValue r = vcell(jstr_utf8(cx->rt, buf_str(&b)));
    buf_free(&b);
    return r;
}

/**
 * Answer a CallSite method for a frame of native code, which has no script or position.
 * @param magic (int)
 * @return (JSValue)
 */
static JSValue native_callsite(int magic) {
    switch (magic) {
    case CS_THIS:
    case CS_FUNCTION:
    case CS_ORIGIN:
        return JS_UNDEFINED;
    case CS_TOPLEVEL:
        return JS_TRUE;
    case CS_EVAL:
        return JS_FALSE;
    default:
        return JS_NULL;
    }
}

/**
 * Give the line or the column of a source offset as a number value.
 * @param s (Script*)
 * @param offset (u32)
 * @param want_line (bool)
 * @return (JSValue)
 */
static JSValue place_of(Script* s, u32 offset, bool want_line) {
    int line, col;
    jscript_linecol(s, offset, &line, &col);
    return js_int(want_line ? line : col);
}

/**
 * Give the receiver of a script frame as getThis does; strict code does not leak its own.
 * @param code (const FnCode*)
 * @param receiver (JSValue)
 * @return (JSValue)
 */
static JSValue visible_this(const FnCode* code, JSValue receiver) {
    if (code->strict)
        return JS_UNDEFINED;
    return js_is_nullish(receiver) ? vcell(code->script->cx->global) : receiver;
}

/**
 * Implement the methods of CallSite; magic is CS_*.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue callsite(JSCall* c) {
    JSContext* cx = c->cx;
    if (!v_class(c->this_val, C_CALLSITE))
        return jerr_key(cx, JS_TYPE_ERROR, "CallSite method %s expects CallSite as receiver",
                        as_native(c->callee)->inl[1]);
    const JSValue* f = ((ValArray*)vptr(as_box(c->this_val)->v))->v;
    FnCode* code     = frame_code(f);
    bool construct   = frame_flags(f) & TF_CONSTRUCT;
    JSValue flag     = callsite_flag(cx, f, c->magic);
    if (flag != JS_EMPTY)
        return flag;
    if (!code)
        return native_callsite(c->magic);
    Script* s = code->script;
    switch (c->magic) {
    case CS_THIS:
        return visible_this(code, f[2]);
    case CS_FUNCTION:
        return code->strict || code->toplevel ? JS_UNDEFINED : f[4];
    case CS_TYPE:
        return construct || frame_toplevel(f) ? JS_NULL : or_null(jerr_type_name(s->cx, f[2]));
    case CS_NAME:
        return or_null(jerr_debug_name(code));
    case CS_METHOD:
        return construct ? JS_NULL : or_null(method_name(cx, f));
    case CS_FILE:
        return s->is_eval ? JS_UNDEFINED : str_or_undef(cx, s->url);
    case CS_URL:
        return str_or_undef(cx, script_name(s));
    case CS_LINE:
    case CS_COLUMN:
        return place_of(s, frame_offset(f), c->magic == CS_LINE);
    case CS_ENC_LINE:
    case CS_ENC_COLUMN:
        return place_of(s, code->src_start, c->magic == CS_ENC_LINE);
    case CS_POSITION:
        return utf16_position(s, frame_offset(f));
    case CS_ORIGIN:
        return eval_origin(cx, s);
    case CS_TOPLEVEL:
        return js_bool(frame_toplevel(f));
    default:
        return js_bool(s->is_eval);
    }
}

/**
 * Implement the CallSite constructor, which always throws.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue callsite_new(JSCall* c) { return js_throw_error(c->cx, JS_ERROR, "Not supported"); }

/**
 * Create the hidden CallSite class.
 * @param cx (JSContext*)
 * @return (void)
 */
void lib_callsite(JSContext* cx) {
    static const JSPropDef defs[] = {
        JS_METHOD("getColumnNumber", callsite, 0, CS_COLUMN),
        JS_METHOD("getEnclosingColumnNumber", callsite, 0, CS_ENC_COLUMN),
        JS_METHOD("getEnclosingLineNumber", callsite, 0, CS_ENC_LINE),
        JS_METHOD("getEvalOrigin", callsite, 0, CS_ORIGIN),
        JS_METHOD("getFileName", callsite, 0, CS_FILE),
        JS_METHOD("getFunction", callsite, 0, CS_FUNCTION),
        JS_METHOD("getFunctionName", callsite, 0, CS_NAME),
        JS_METHOD("getLineNumber", callsite, 0, CS_LINE),
        JS_METHOD("getMethodName", callsite, 0, CS_METHOD),
        JS_METHOD("getPosition", callsite, 0, CS_POSITION),
        JS_METHOD("getPromiseIndex", callsite, 0, CS_PROMISE_INDEX),
        JS_METHOD("getScriptNameOrSourceURL", callsite, 0, CS_URL),
        JS_METHOD("getThis", callsite, 0, CS_THIS),
        JS_METHOD("getTypeName", callsite, 0, CS_TYPE),
        JS_METHOD("isAsync", callsite, 0, CS_ASYNC),
        JS_METHOD("isConstructor", callsite, 0, CS_CONSTRUCTOR),
        JS_METHOD("isEval", callsite, 0, CS_EVAL),
        JS_METHOD("isNative", callsite, 0, CS_NATIVE),
        JS_METHOD("isPromiseAll", callsite, 0, CS_ALL),
        JS_METHOD("isToplevel", callsite, 0, CS_TOPLEVEL),
        JS_METHOD("toString", callsite, 0, CS_STRING),
    };
    cx->in[I_CallSitePrototype] = vcell(jo_new(cx, cx->in[I_ObjectPrototype]));
    JB_PROPS(cx, cx->in[I_CallSitePrototype], defs);
    jb_hidden(cx, "CallSite", callsite_new, cx->in[I_CallSitePrototype]);
}
