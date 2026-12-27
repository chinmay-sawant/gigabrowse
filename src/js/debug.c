#include "debug.h"
#include "builtin.h"
#include "bytecode.h"
#include "jit_flow.h"
#include "parser.h"
#include "typed.h"

enum { SCRIPTS_MAX = 20000 };

/**
 * Tell whether a function can be compiled again from its text.
 * @param c (const FnCode*)
 * @return (bool)
 */
static bool can_drop(const FnCode* c) {
    return c->bc && !c->toplevel && !(c->fflags & (FN_FIELDS | FN_STATIC_BLOCK | FN_DEFAULT_CTOR));
}

typedef struct Codes {
    VEC(FnCode*) all, kept;
} Codes;

/**
 * Collect the functions that have been compiled.
 * @param ud (void*) Codes
 * @param cell (void*)
 * @return (void)
 */
static void add_code(void* ud, void* cell) {
    Codes* l = ud;
    if (can_drop(cell))
        vec_push(&l->all, (FnCode*)cell);
}

/**
 * Collect the functions that wait in the middle.
 * @param ud (void*) Codes
 * @param cell (void*)
 * @return (void)
 */
static void add_waiting(void* ud, void* cell) {
    Codes* l            = ud;
    const Coroutine* co = cell;
    if (co->state != CO_DONE)
        vec_push(&l->kept, co->code);
}

/**
 * Forget the compiled form of a function; its next call makes a new one.
 * @param c (FnCode*)
 * @return (void)
 */
static void drop_code(FnCode* c) {
    jit_free(c);
    free(c->bc);
    free(c->consts);
    free(c->ics);
    free(c->handlers);
    free(c->pos);
    c->bc       = NULL;
    c->consts   = NULL;
    c->ics      = NULL;
    c->handlers = NULL;
    c->pos      = NULL;
    c->nbc = c->nconsts = c->nics = c->nhandlers = c->npos = 0;
    c->entry                                               = 0;
    c->jit_tries                                           = 0;
    c->warm_since                                          = 0;
    c->needs_args                                          = false;
}

/**
 * Have all functions compiled anew at their next call, except those that wait in the middle.
 * @param rt (JSRuntime*)
 * @return (void)
 */
static void drop_all(JSRuntime* rt) {
    Codes l = {0};
    gc_settle(rt);
    gc_each(rt, T_CODE, add_code, &l);
    gc_each(rt, T_FRAME, add_waiting, &l);
    for (size_t i = 0; i < l.kept.n; i++)
        l.kept.p[i]->h.aux = 1;
    for (size_t i = 0; i < l.all.n; i++)
        if (!l.all.p[i]->h.aux)
            drop_code(l.all.p[i]);
    for (size_t i = 0; i < l.kept.n; i++)
        l.kept.p[i]->h.aux = 0;
    vec_free(&l.all);
    vec_free(&l.kept);
}

/**
 * Find a frame by its number, counted from the innermost one; NULL when there is none.
 * @param rt (JSRuntime*)
 * @param i (int)
 * @return (Frame*)
 */
static Frame* frame_at(JSRuntime* rt, int i) {
    for (Frame* f = rt->fp; f > rt->frames; f--)
        if (!f->code->script->internal && !i--)
            return f;
    return NULL;
}

/**
 * Remember a script that is there already.
 * @param ud (void*) JSRuntime
 * @param cell (void*)
 * @return (void)
 */
static void add_script(void* ud, void* cell) {
    JSRuntime* rt = ud;
    Script* s     = cell;
    if (!s->internal && s->cx->rooted)
        vec_push(&rt->debug->scripts, s);
}

/**
 * Order scripts by their age, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_id(const void* a, const void* b) {
    u32 x = (*(Script* const*)a)->id, y = (*(Script* const*)b)->id;
    return x < y ? -1 : x > y;
}

/**
 * Begin to debug all scripts of a runtime; those that are there are reported first.
 * @param rt (JSRuntime*)
 * @param h (const JSDebugHooks*) copied
 * @return (bool) false while a script is running
 */
bool js_debug_on(JSRuntime* rt, const JSDebugHooks* h) {
    if (rt->fp > rt->frames)
        return false;
    if (rt->debug) {
        rt->debug->hooks = *h;
        return true;
    }
    drop_all(rt);
    rt->debug              = xcalloc(1, sizeof *rt->debug);
    rt->debug->hooks       = *h;
    rt->debug->last_thrown = JS_UNDEFINED;
    gc_settle(rt);
    gc_each(rt, T_SCRIPT, add_script, rt);
    if (rt->debug->scripts.n)
        qsort(rt->debug->scripts.p, rt->debug->scripts.n, sizeof(Script*), by_id);
    for (size_t i = 0; i < rt->debug->scripts.n; i++)
        if (h->script)
            h->script(h->ud, rt->debug->scripts.p[i]->cx, rt->debug->scripts.p[i]->id);
    return true;
}

/**
 * Free what the debugger of a runtime holds.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void jd_free(JSRuntime* rt) {
    JSDebug* d = rt->debug;
    if (!d)
        return;
    for (size_t i = 0; i < d->breaks.n; i++)
        free(d->breaks.p[i].condition);
    vec_free(&d->breaks);
    vec_free(&d->scripts);
    vec_free(&d->places);
    free(d);
    rt->debug = NULL;
}

/**
 * End debugging; functions are compiled as usual again.
 * @param rt (JSRuntime*)
 * @return (bool) false while a script is running
 */
bool js_debug_off(JSRuntime* rt) {
    if (rt->fp > rt->frames)
        return false;
    if (rt->debug) {
        jd_free(rt);
        drop_all(rt);
    }
    return true;
}

/**
 * Tell whether a runtime is being debugged.
 * @param rt (const JSRuntime*)
 * @return (bool)
 */
bool js_debugging(const JSRuntime* rt) { return rt->debug != NULL; }

/**
 * Keep the scripts of living realms, and forget the others.
 * @param t (JSTracer*)
 * @param rt (JSRuntime*)
 * @return (void)
 */
void jd_trace(JSTracer* t, JSRuntime* rt) {
    JSDebug* d  = rt->debug;
    size_t kept = 0;
    for (size_t i = 0; i < d->scripts.n; i++)
        if (d->scripts.p[i]->cx->rooted) {
            gc_mark_cell(t, d->scripts.p[i]);
            d->scripts.p[kept++] = d->scripts.p[i];
        }
    d->scripts.n = kept;
    gc_mark_value(t, d->last_thrown);
}

/**
 * Note a script that was compiled and tell the host.
 * @param cx (JSContext*)
 * @param s (Script*)
 * @return (void)
 */
void jd_compiled(JSContext* cx, Script* s) {
    JSDebug* d = cx->rt->debug;
    if (d->collecting || d->busy || s->internal)
        return;
    if (d->scripts.n >= SCRIPTS_MAX) {
        memmove(d->scripts.p, d->scripts.p + SCRIPTS_MAX / 2,
                (d->scripts.n - SCRIPTS_MAX / 2) * sizeof(Script*));
        d->scripts.n -= SCRIPTS_MAX / 2;
    }
    vec_push(&d->scripts, s);
    if (d->hooks.script)
        d->hooks.script(d->hooks.ud, cx, s->id);
}

/**
 * Find a script by its number; NULL when it is gone.
 * @param rt (JSRuntime*)
 * @param id (u32)
 * @return (Script*)
 */
static Script* script_by(JSRuntime* rt, u32 id) {
    for (size_t i = rt->debug ? rt->debug->scripts.n : 0; i > 0; i--)
        if (rt->debug->scripts.p[i - 1]->id == id)
            return rt->debug->scripts.p[i - 1];
    return NULL;
}

/**
 * List the numbers of the scripts there are, the oldest first; returns how many it stored.
 * @param rt (JSRuntime*)
 * @param out (u32*)
 * @param cap (int)
 * @return (int)
 */
int js_debug_scripts(JSRuntime* rt, u32* out, int cap) {
    int n = 0;
    for (size_t i = 0; rt->debug && i < rt->debug->scripts.n && n < cap; i++)
        out[n++] = rt->debug->scripts.p[i]->id;
    return n;
}

/**
 * Find the address in the last sourceMappingURL comment near the end of a text.
 * @param src (Str)
 * @return (Str)
 */
static Str map_comment(Str src) {
    static const char tag[] = "# sourceMappingURL=";
    size_t n                = sizeof tag - 1;
    for (size_t i = src.n; i-- > 0 && src.p[i] != '\n';) {
        if (i + n > src.n || memcmp(src.p + i, tag, n))
            continue;
        Str url = str_trim(str_sub(src, i + n, src.n));
        return str_find_ch(url, ' ') < 0 ? url : (Str){"", 0};
    }
    return (Str){"", 0};
}

/**
 * Describe a script; false when it is gone.
 * @param rt (JSRuntime*)
 * @param id (u32)
 * @param out (JSDebugScript*)
 * @return (bool)
 */
bool js_debug_script(JSRuntime* rt, u32 id, JSDebugScript* out) {
    Script* s = script_by(rt, id);
    if (!s)
        return false;
    Str src = {s->src, s->len};
    *out    = (JSDebugScript){.id         = id,
                              .cx         = s->cx,
                              .url        = s->source_url.n ? s->source_url : s->url,
                              .source     = src,
                              .source_map = map_comment(str_trim(src)),
                              .line       = s->line,
                              .module     = s->kind == CK_MODULE,
                              .eval       = s->is_eval};
    jscript_linecol(s, (u32)s->len, &out->end_line, &out->end_col);
    return true;
}

/**
 * Order offsets, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_offset(const void* a, const void* b) {
    u32 x = *(const u32*)a, y = *(const u32*)b;
    return x < y ? -1 : x > y;
}

/**
 * Find where a script can stop, by compiling a copy of it whole. The result is in places.
 * @param rt (JSRuntime*)
 * @param s (Script*)
 * @return (void)
 */
static void collect_places(JSRuntime* rt, Script* s) {
    JSDebug* d    = rt->debug;
    d->places.n   = 0;
    JSValue exc   = rt->exc;
    bool had      = rt->has_exc;
    rt->has_exc   = false;
    u32 ids       = rt->script_ids;
    Script* copy  = jscript_new(s->cx, (Str){s->src, s->len}, s->url, s->line);
    d->collecting = true;
    if (!jc_compile(s->cx, copy, (CompileKind)s->kind, false, NULL, false))
        js_take_exception(s->cx);
    d->collecting  = false;
    rt->script_ids = ids;
    rt->exc        = exc;
    rt->has_exc    = had;
    if (d->places.n)
        qsort(d->places.p, d->places.n, sizeof(u32), by_offset);
    size_t kept = 0;
    for (size_t i = 0; i < d->places.n; i++)
        if (!i || d->places.p[i] != d->places.p[i - 1])
            d->places.p[kept++] = d->places.p[i];
    d->places.n = kept;
}

/**
 * List where a script can stop, in order.
 * @param rt (JSRuntime*)
 * @param script (u32)
 * @param out (JSDebugPlace*)
 * @param cap (int)
 * @return (int) how many there are, which may be more than cap
 */
int js_debug_places(JSRuntime* rt, u32 script, JSDebugPlace* out, int cap) {
    Script* s = script_by(rt, script);
    if (!s)
        return 0;
    collect_places(rt, s);
    int n = (int)rt->debug->places.n;
    for (int i = 0; i < n && i < cap; i++)
        jscript_linecol(s, rt->debug->places.p[i], &out[i].line, &out[i].col);
    return n;
}

/**
 * Work out whether statements have to be looked at.
 * @param d (JSDebug*)
 * @return (void)
 */
static void arm(JSDebug* d) { d->armed = d->step != JSD_GO || (d->breaks.n && !d->ignoring); }

/**
 * Set a breakpoint at the first place to stop at from a line and column on.
 * @param rt (JSRuntime*)
 * @param script (u32)
 * @param line (int)
 * @param col (int)
 * @param condition (Str) may be empty
 * @param at (JSDebugPlace*) gets where it is
 * @return (int) its number, or 0 when there is no such place
 */
int js_debug_break(JSRuntime* rt, u32 script, int line, int col, Str condition, JSDebugPlace* at) {
    Script* s = script_by(rt, script);
    if (!s)
        return 0;
    collect_places(rt, s);
    JSDebug* d = rt->debug;
    for (size_t i = 0; i < d->places.n; i++) {
        jscript_linecol(s, d->places.p[i], &at->line, &at->col);
        if (at->line < line || (at->line == line && at->col < col))
            continue;
        Breakpoint b = {.number    = ++d->numbers,
                        .script    = script,
                        .at        = d->places.p[i],
                        .condition = condition.n ? str_dupz(condition) : NULL};
        vec_push(&d->breaks, b);
        arm(d);
        return b.number;
    }
    return 0;
}

/**
 * Take a breakpoint away.
 * @param rt (JSRuntime*)
 * @param number (int)
 * @return (void)
 */
void js_debug_unbreak(JSRuntime* rt, int number) {
    JSDebug* d = rt->debug;
    for (size_t i = 0; d && i < d->breaks.n; i++)
        if (d->breaks.p[i].number == number) {
            free(d->breaks.p[i].condition);
            d->breaks.p[i] = d->breaks.p[--d->breaks.n];
            arm(d);
            return;
        }
}

/**
 * Heed the breakpoints, or run past all of them.
 * @param rt (JSRuntime*)
 * @param on (bool)
 * @return (void)
 */
void js_debug_breaks_active(JSRuntime* rt, bool on) {
    if (!rt->debug)
        return;
    rt->debug->ignoring = !on;
    arm(rt->debug);
}

/**
 * Say how to go on after a stop; without one, JSD_INTO stops at the next statement.
 * @param rt (JSRuntime*)
 * @param how (JSDebugStep)
 * @return (void)
 */
void js_debug_step(JSRuntime* rt, JSDebugStep how) {
    JSDebug* d = rt->debug;
    if (!d)
        return;
    d->step  = how;
    d->asked = !d->stopped && how == JSD_INTO;
    d->depth = rt->fp - rt->frames;
    arm(d);
}

/**
 * Forget a step over or out of the last script, which has ended.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void js_debug_idle(JSRuntime* rt) {
    JSDebug* d = rt->debug;
    if (d && rt->fp == rt->frames && d->step != JSD_GO && !d->asked) {
        d->step = JSD_GO;
        arm(d);
    }
}

/**
 * Say which exceptions stop a script.
 * @param rt (JSRuntime*)
 * @param which (JSDebugThrows)
 * @return (void)
 */
void js_debug_throws(JSRuntime* rt, JSDebugThrows which) {
    if (rt->debug)
        rt->debug->throws = which;
}

/**
 * Let the host look at the script that stands still.
 * @param cx (JSContext*)
 * @param s (const JSDebugStop*)
 * @return (bool) false: the script is to end
 */
static bool stop(JSContext* cx, const JSDebugStop* s) {
    JSRuntime* rt = cx->rt;
    JSDebug* d    = rt->debug;
    if (!d->hooks.stopped)
        return true;
    d->step    = JSD_GO;
    d->asked   = false;
    d->stopped = true;
    d->busy++;
    d->hooks.stopped(d->hooks.ud, cx, s);
    d->busy--;
    d->stopped = false;
    arm(d);
    return !rt->terminating;
}

/**
 * Tell whether the condition of a breakpoint holds; one that throws does not.
 * @param rt (JSRuntime*)
 * @param condition (const char*)
 * @return (bool)
 */
static bool holds(JSRuntime* rt, const char* condition) {
    JSContext* cx = rt->fp->cx;
    JSValue v     = js_debug_eval(rt, 0, str_c(condition));
    if (js_is_exception(v)) {
        if (!rt->terminating)
            js_take_exception(cx);
        return false;
    }
    return js_to_bool(cx, v);
}

/**
 * Find the breakpoint that is at a statement of the running function; 0: there is none.
 * @param rt (JSRuntime*)
 * @param at (u32)
 * @return (int)
 */
static int break_at(JSRuntime* rt, u32 at) {
    JSDebug* d = rt->debug;
    u32 script = rt->fp->code->script->id;
    for (size_t i = 0; i < d->breaks.n && !d->ignoring; i++) {
        const Breakpoint* b = &d->breaks.p[i];
        if (b->at != at || b->script != script)
            continue;
        int number = b->number;
        if (!b->condition || holds(rt, b->condition))
            return number;
    }
    return 0;
}

/**
 * Tell whether a step ends at the running statement.
 * @param rt (const JSRuntime*)
 * @return (bool)
 */
static bool step_ends(const JSRuntime* rt) {
    const JSDebug* d = rt->debug;
    ptrdiff_t depth  = rt->fp - rt->frames;
    return d->step == JSD_INTO || (d->step == JSD_OVER && depth <= d->depth) ||
           (d->step == JSD_OUT && depth < d->depth);
}

/**
 * Stop at the statement that is about to run, if there is a reason to.
 * @param cx (JSContext*)
 * @param always (bool) it is a debugger statement
 * @param at (u32) its offset in the source
 * @return (bool) false: the script is to end
 */
bool jd_statement(JSContext* cx, bool always, u32 at) {
    JSRuntime* rt = cx->rt;
    JSDebug* d    = rt->debug;
    if (d->busy || d->hushed || rt->fp->code->script->internal)
        return true;
    JSDebugStop s = {.why = JSD_BREAKPOINT, .thrown = JS_UNDEFINED, .hit = break_at(rt, at)};
    if (!s.hit) {
        if (always && !d->ignoring)
            s.why = JSD_STATEMENT;
        else if (step_ends(rt))
            s.why = d->asked ? JSD_ASKED : JSD_STEP;
        else
            return !rt->terminating;
    }
    return stop(cx, &s);
}

/**
 * Tell whether some script on the stack catches what is thrown now. An async function turns it
 * into a rejection, which counts as caught.
 * @param rt (const JSRuntime*)
 * @return (bool)
 */
static bool is_caught(const JSRuntime* rt) {
    for (const Frame* f = rt->fp; f > rt->frames; f--) {
        u32 at = (u32)(f->pc - f->code->bc);
        for (u32 i = 0; i < f->code->nhandlers; i++)
            if (at >= f->code->handlers[i].start && at < f->code->handlers[i].end)
                return true;
        if (f->flags & FR_ASYNC)
            return true;
    }
    return false;
}

/**
 * Stop because of an exception, once for each.
 * @param cx (JSContext*)
 * @return (void)
 */
void jd_thrown(JSContext* cx) {
    JSRuntime* rt = cx->rt;
    JSDebug* d    = rt->debug;
    if (d->busy || d->hushed || rt->terminating || !rt->has_exc || d->throws == JSD_NO_THROWS ||
        rt->fp->code->script->internal)
        return;
    JSValue thrown = rt->exc;
    if (thrown == d->last_thrown && js_is_cell(thrown))
        return;
    d->last_thrown = thrown;
    bool caught    = is_caught(rt);
    if (caught && d->throws == JSD_UNCAUGHT)
        return;
    rt->has_exc   = false;
    JSDebugStop s = {.why = JSD_THROWN, .thrown = thrown, .uncaught = !caught};
    if (stop(cx, &s)) {
        rt->exc     = thrown;
        rt->has_exc = true;
    }
}

/**
 * Count the frames of the script that stands still.
 * @param rt (JSRuntime*)
 * @return (int)
 */
int js_debug_nframes(JSRuntime* rt) {
    int n = 0;
    for (Frame* f = rt->fp; f > rt->frames; f--)
        n += !f->code->script->internal;
    return n;
}

typedef struct Site {
    ScopeInfo* info;
    Env* env;
    bool known;
} Site;

/**
 * Tell whether environments are those that scopes describe, so that every variable has its place.
 * @param si (const ScopeInfo*)
 * @param env (const Env*)
 * @return (bool)
 */
static bool in_step(const ScopeInfo* si, const Env* env) {
    for (; si; si = si->parent) {
        if (!si->has_env)
            continue;
        if (!env)
            return false;
        for (u32 i = 0; i < si->n; i++)
            if (si->v[i].kind != VK_IMPORT && si->v[i].slot >= env->h.aux)
                return false;
        env = env->parent;
    }
    return true;
}

/**
 * Find the scopes a frame is in: those of the last OP_STOP before its instruction.
 * @param f (const Frame*)
 * @return (Site)
 */
static Site site_of(const Frame* f) {
    const FnCode* c = f->code;
    const u16 *pc = c->bc, *last = NULL;
    while (pc < c->bc + c->nbc && pc <= f->pc) {
        if ((pc[0] & 0xFF) == OP_STOP)
            last = pc;
        pc += jit_ins_len[pc[0] & 0xFF];
    }
    if (!last)
        return (Site){0};
    JSValue k   = c->consts[(u32)last[2] | (u32)last[3] << 16];
    JSValue env = last[1] == 0xFFFF ? JS_NULL : f->regs[last[1]];
    Site s      = {.info = k == JS_NULL ? NULL : (ScopeInfo*)vptr(k), .known = true};
    if (js_is_cell(env) && ((Cell*)vptr(env))->type == T_ENV)
        s.env = (Env*)vptr(env);
    return in_step(s.info, s.env) ? s : (Site){0};
}

/**
 * Look a variable up in the scopes of a site without running code.
 * @param s (Site)
 * @param name (JSValue)
 * @param out (JSValue*) JS_EMPTY when it has no value yet
 * @return (bool)
 */
static bool site_get(Site s, JSValue name, JSValue* out) {
    for (; s.info; s.info = s.info->parent) {
        for (u32 i = 0; i < s.info->n && s.env; i++)
            if (s.info->v[i].name == name && s.info->v[i].kind != VK_IMPORT) {
                *out = s.env->v[s.info->v[i].slot];
                return true;
            }
        if (s.info->has_env && s.env)
            s.env = s.env->parent;
    }
    return false;
}

/**
 * Describe a frame; false when there is none with this number.
 * @param rt (JSRuntime*)
 * @param i (int)
 * @param out (JSDebugFrame*)
 * @return (bool)
 */
bool js_debug_frame(JSRuntime* rt, int i, JSDebugFrame* out) {
    Frame* f = frame_at(rt, i);
    if (!f)
        return false;
    FnCode* c = f->code;
    Site s    = site_of(f);
    *out      = (JSDebugFrame){.cx = f->cx, .script = c->script->id, .fn = vcell(f->fn)};
    u32 at    = jcode_offset(c, (u32)(f->pc - c->bc), false);
    jscript_linecol(c->script, at, &out->line, &out->col);
    jscript_linecol(c->script, c->src_start, &out->fn_line, &out->fn_col);
    JSValue name = c->toplevel ? 0 : jerr_debug_name(c);
    out->name    = name && v_str(name) ? js_str_atomic(f->cx, name) : S("");
    out->self    = f->this_val;
    if (!s.known || !site_get(s, rt->atoms[A_this_], &out->self))
        out->self = c->toplevel && js_is_undefined(f->this_val) && c->script->kind != CK_MODULE
                        ? f->cx->global_this
                        : f->this_val;
    return true;
}

/**
 * Tell which kind of scope a tool should call this; inner: no function is around it yet.
 * @param si (const ScopeInfo*)
 * @param inner (bool)
 * @return (JSDebugScopeKind)
 */
static JSDebugScopeKind kind_of(const ScopeInfo* si, bool inner) {
    switch (si->kind) {
    case SC_WITH:
        return JSD_WITH;
    case SC_MODULE:
        return JSD_MODULE;
    case SC_FUNC:
    case SC_BODY:
    case SC_EVAL:
        return inner ? JSD_LOCAL : JSD_CLOSURE;
    case SC_CATCH:
        return inner ? JSD_CATCH : JSD_CLOSURE;
    default:
        return inner ? JSD_BLOCK : JSD_CLOSURE;
    }
}

/**
 * Tell whether a name in a scope is one of the engine's own.
 * @param rt (const JSRuntime*)
 * @param v (const ScopeVar*)
 * @return (bool)
 */
static bool is_hidden(const JSRuntime* rt, const ScopeVar* v) {
    return (v->kind == VK_PSEUDO && v->name != rt->atoms[A_arguments]) || v->kind == VK_PRIV ||
           v->kind == VK_HIDDEN || v->kind == VK_IMPORT;
}

/**
 * Copy the variables of a scope into a new object without a prototype.
 * @param cx (JSContext*)
 * @param si (const ScopeInfo*)
 * @param env (const Env*)
 * @return (JSValue) JS_UNDEFINED when it has none
 */
static JSValue copy_vars(JSContext* cx, const ScopeInfo* si, const Env* env) {
    if (si->kind == SC_WITH)
        return env->v[0];
    JSValue o = JS_UNDEFINED;
    for (u32 i = 0; i < si->n; i++) {
        if (is_hidden(cx->rt, &si->v[i]) || si->v[i].slot >= env->h.aux)
            continue;
        if (js_is_undefined(o))
            o = js_object_proto(cx, JS_NULL);
        JSValue v = env->v[si->v[i].slot];
        jo_create_data(cx, as_obj(o), si->v[i].name, v == JS_EMPTY ? JS_UNDEFINED : v);
    }
    return o;
}

/**
 * Copy the let, const and class declarations of all scripts of a realm into a new object.
 * @param cx (JSContext*)
 * @return (JSValue)
 */
static JSValue copy_globals(JSContext* cx) {
    JSValue o = js_object_proto(cx, JS_NULL);
    for (u32 i = 0; cx->lex && i < cx->lex->used; i++) {
        const HashEnt* e = &cx->lex->e[i];
        if (e->key == JS_EMPTY)
            continue;
        JSValue v = as_box(e->val)->v;
        jo_create_data(cx, as_obj(o), e->key, v == JS_EMPTY ? JS_UNDEFINED : v);
    }
    return o;
}

typedef struct ScopeWalk {
    Site s;
    bool inner;
} ScopeWalk;

/**
 * Go to the next scope that has variables of its own; false after the last one.
 * @param w (ScopeWalk*)
 * @param kind (JSDebugScopeKind*)
 * @param si (ScopeInfo**)
 * @param env (Env**)
 * @return (bool)
 */
static bool next_scope(ScopeWalk* w, JSDebugScopeKind* kind, ScopeInfo** si, Env** env) {
    while (w->s.info) {
        *si       = w->s.info;
        *env      = w->s.env;
        *kind     = kind_of(*si, w->inner);
        w->s.info = (*si)->parent;
        if ((*si)->kind == SC_FUNC || (*si)->kind == SC_MODULE)
            w->inner = false;
        if (!(*si)->has_env || !*env)
            continue;
        w->s.env = (*env)->parent;
        return true;
    }
    return false;
}

/**
 * List the scopes around the place where a frame stands, the innermost first.
 * @param rt (JSRuntime*)
 * @param frame (int)
 * @param out (JSDebugScope*)
 * @param cap (int)
 * @return (int)
 */
int js_debug_scopes(JSRuntime* rt, int frame, JSDebugScope* out, int cap) {
    Frame* f = frame_at(rt, frame);
    if (!f)
        return 0;
    int n       = 0;
    ScopeWalk w = {.s = site_of(f), .inner = true};
    JSDebugScopeKind kind;
    ScopeInfo* si;
    Env* env;
    while (next_scope(&w, &kind, &si, &env) && n < cap - 2) {
        JSValue vars = copy_vars(f->cx, si, env);
        if (!js_is_undefined(vars))
            out[n++] = (JSDebugScope){kind, vars};
    }
    if (n < cap)
        out[n++] = (JSDebugScope){JSD_SCRIPT, copy_globals(f->cx)};
    if (n < cap)
        out[n++] = (JSDebugScope){JSD_GLOBAL, f->cx->global_this};
    return n;
}

/**
 * Change a variable of a scope; false when there is none of this name, or it is a constant.
 * @param rt (JSRuntime*)
 * @param frame (int)
 * @param scope (int) its index among those of js_debug_scopes
 * @param name (Str)
 * @param v (JSValue)
 * @return (bool)
 */
bool js_debug_set(JSRuntime* rt, int frame, int scope, Str name, JSValue v) {
    Frame* f = frame_at(rt, frame);
    if (!f)
        return false;
    ScopeWalk w = {.s = site_of(f), .inner = true};
    JSDebugScopeKind kind;
    ScopeInfo* si;
    Env* env;
    JSValue key = atom_utf8(rt, name);
    while (next_scope(&w, &kind, &si, &env)) {
        if (js_is_undefined(copy_vars(f->cx, si, env)))
            continue;
        if (scope--)
            continue;
        for (u32 i = 0; i < si->n; i++)
            if (si->v[i].name == key && !is_hidden(rt, &si->v[i]) && si->v[i].kind != VK_CONST) {
                env->v[si->v[i].slot] = v;
                return true;
            }
        return false;
    }
    return false;
}

/**
 * Evaluate source text as strict code in the scopes of a frame.
 * @param rt (JSRuntime*)
 * @param frame (int)
 * @param src (Str)
 * @return (JSValue) JS_EXCEPTION with the exception pending in the realm of the frame
 */
JSValue js_debug_eval(JSRuntime* rt, int frame, Str src) {
    Frame* f = frame_at(rt, frame);
    if (!f)
        return JS_UNDEFINED;
    Site s    = site_of(f);
    JSValue t = js_string(f->cx, src);
    rt->debug->busy++;
    JSValue r = jeval_direct(f->cx, t, s.info, s.env, s.info != NULL);
    rt->debug->busy--;
    return r;
}

/**
 * Have nothing stop while a tool looks at values, as a page can have code of its own run for that.
 * @param rt (JSRuntime*)
 * @param on (bool) calls with true and false come in pairs
 * @return (void)
 */
void js_debug_hush(JSRuntime* rt, bool on) {
    if (rt->debug)
        rt->debug->hushed += on ? 1 : -(rt->debug->hushed > 0);
}

/**
 * Call fn for the own properties of an object without running any code.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param max (u32)
 * @param fn (void (*)(void* ud, const JSDebugProp* p))
 * @param ud (void*)
 * @return (bool) false: there are more than max
 */
bool js_debug_props(JSContext* cx, JSValue obj, u32 max, void (*fn)(void* ud, const JSDebugProp* p),
                    void* ud) {
    JList keys = {0};
    if (!v_obj(obj) || js_is_proxy(obj))
        return true;
    if (!jo_own_keys(cx, as_obj(obj), &keys)) {
        js_take_exception(cx);
        return true;
    }
    for (u32 i = 0; i < keys.n; i++) {
        PropDesc d;
        if (i >= max)
            return false;
        int r = jo_get_own(cx, as_obj(obj), keys.a->v[i], &d);
        if (r < 0)
            js_take_exception(cx);
        if (r <= 0)
            continue;
        bool acc      = d.flags & PA_ACC;
        JSDebugProp p = {.key      = key_to_value(cx->rt, keys.a->v[i]),
                         .value    = acc || !d.value ? JS_UNDEFINED : d.value,
                         .get      = acc && d.get ? d.get : JS_UNDEFINED,
                         .set      = acc && d.set ? d.set : JS_UNDEFINED,
                         .attrs    = d.flags & PA_WEC,
                         .accessor = acc};
        fn(ud, &p);
    }
    return true;
}

/**
 * Return the prototype of an object without running any code; null for a proxy.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @return (JSValue)
 */
JSValue js_debug_proto(JSContext* cx, JSValue obj) {
    return v_obj(obj) && !js_is_proxy(obj) ? jo_get_proto(cx, as_obj(obj)) : JS_NULL;
}

/**
 * Call fn for the entries of a Map or a Set, in order; what is in a set has JS_EMPTY as its key.
 * @param obj (JSValue)
 * @param fn (void (*)(void* ud, JSValue key, JSValue value))
 * @param ud (void*)
 * @return (void)
 */
void js_debug_entries(JSValue obj, void (*fn)(void* ud, JSValue key, JSValue value), void* ud) {
    bool map = v_class(obj, C_MAP);
    if (!map && !v_class(obj, C_SET))
        return;
    const HashTab* t = ((JSMap*)vptr(obj))->t;
    for (u32 i = 0; i < t->used; i++)
        if (t->e[i].key != JS_EMPTY)
            fn(ud, map ? t->e[i].key : JS_EMPTY, map ? t->e[i].val : t->e[i].key);
}

/**
 * Append the name of what an object is of, found without running code.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param out (Buf*)
 * @return (void)
 */
void js_debug_class(JSContext* cx, JSValue obj, Buf* out) {
    JSValue n = jerr_type_name(cx, obj);
    if (n && v_str(n))
        jstr_to_buf(cx->rt, as_str(n), out);
}

/**
 * Append how many entries an array, typed array, map or set has: "(3)"; nothing for others.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param out (Buf*)
 * @return (void)
 */
static void put_count(JSContext* cx, JSValue v, Buf* out) {
    i64 n = 0;
    if (v_class(v, C_MAP) || v_class(v, C_SET))
        n = ((JSMap*)vptr(v))->t->n;
    else if (v_class(v, C_ARRAY))
        n = js_length(cx, v);
    else if (!v_class(v, C_TYPEDARRAY))
        return;
    else if (!cx->typedarray_length(cx, as_obj(v), &n))
        js_take_exception(cx);
    buf_printf(out, "(%lld)", (long long)n);
}

/**
 * Append what an object is, as a console shows it, without running any code of the page.
 * @param cx (JSContext*)
 * @param v (JSValue) an object
 * @param out (Buf*)
 * @return (void)
 */
void js_debug_text(JSContext* cx, JSValue v, Buf* out) {
    if (v_class(v, C_ERROR))
        jerr_describe(cx, v, out);
    else if (v_class(v, C_DATE)) {
        const JSValue text = jdate_text(cx, v);
        if (js_is_string(text))
            jstr_to_buf(cx->rt, as_str(text), out);
    } else if (v_class(v, C_REGEXP)) {
        const JSRegExp* r = (const JSRegExp*)vptr(v);
        buf_putc(out, '/');
        if (v_str(r->source))
            jstr_to_buf(cx->rt, as_str(r->source), out);
        buf_putc(out, '/');
        if (v_str(r->flags))
            jstr_to_buf(cx->rt, as_str(r->flags), out);
    } else {
        js_debug_class(cx, v, out);
        put_count(cx, v, out);
    }
}

/**
 * Tell whether a value is a Proxy, which runs code for whatever is asked of it.
 * @param v (JSValue)
 * @return (bool)
 */
bool js_is_proxy(JSValue v) { return v_class(v, C_PROXY); }

/**
 * Return the special kind of an object as tools name it, or NULL for an ordinary one.
 * @param v (JSValue)
 * @return (const char*)
 */
const char* js_debug_kind(JSValue v) {
    if (!v_obj(v))
        return NULL;
    switch (vptr(v)->cls) {
    case C_ARRAY:
        return "array";
    case C_REGEXP:
        return "regexp";
    case C_DATE:
        return "date";
    case C_MAP:
        return "map";
    case C_SET:
        return "set";
    case C_WEAKMAP:
        return "weakmap";
    case C_WEAKSET:
        return "weakset";
    case C_ERROR:
        return "error";
    case C_PROXY:
        return "proxy";
    case C_PROMISE:
        return "promise";
    case C_TYPEDARRAY:
        return "typedarray";
    case C_ARRAYBUFFER:
        return "arraybuffer";
    case C_DATAVIEW:
        return "dataview";
    case C_GENERATOR:
        return "generator";
    default:
        return NULL;
    }
}

/**
 * Return the text of a function, borrowed from its script; empty for native ones.
 * @param fn (JSValue)
 * @return (Str)
 */
Str js_debug_source(JSValue fn) {
    if (!v_class(fn, C_FUNCTION))
        return S("");
    const FnCode* c = as_fn(fn)->code;
    return (Str){c->script->src + c->src_start, c->src_end - c->src_start};
}

/**
 * Tell where a function was written; false for native ones.
 * @param fn (JSValue)
 * @param script (u32*)
 * @param line (int*)
 * @param col (int*)
 * @return (bool)
 */
bool js_debug_function(JSValue fn, u32* script, int* line, int* col) {
    if (!v_class(fn, C_FUNCTION))
        return false;
    const FnCode* c = as_fn(fn)->code;
    *script         = c->script->id;
    jscript_linecol(c->script, c->src_start, line, col);
    return true;
}
