#include "jit_flow.h"

enum { MAX_BODY = 160, MAX_GROWTH = 1600, MAX_DEPTH = 4 };

typedef enum { BODY_NEVER, BODY_QUIET, BODY_PURE, BODY_MATHS, BODY_STORE, BODY_ENV } BodyKind;

// clang-format off
static const u8 body_kinds[256] = {
    [OP_NOP] = BODY_QUIET, [OP_MOVE] = BODY_QUIET, [OP_LOADK] = BODY_QUIET, [OP_LOADI] = BODY_QUIET,
    [OP_LOADV] = BODY_QUIET, [OP_FILLUNDEF] = BODY_QUIET, [OP_JMP] = BODY_QUIET, [OP_FNENV] = BODY_QUIET,
    [OP_THIS] = BODY_QUIET, [OP_CALLEE] = BODY_QUIET, [OP_RET] = BODY_QUIET, [OP_RETU] = BODY_QUIET,
    [OP_GETENV] = BODY_QUIET, [OP_PUTENV] = BODY_ENV, [OP_PUTENVC] = BODY_STORE,
    [OP_CHECKTDZ] = BODY_PURE, [OP_GETENVC] = BODY_PURE, [OP_NEWENV] = BODY_PURE, [OP_CLOSURE] = BODY_PURE,
    [OP_NEWOBJ] = BODY_PURE, [OP_NEWARR] = BODY_PURE, [OP_INITFIELD] = BODY_PURE, [OP_ARRPUSH] = BODY_PURE,
    [OP_GETFIELD1] = BODY_PURE, [OP_GETFIELD2] = BODY_PURE, [OP_GETMETH1] = BODY_PURE, [OP_GETMETH2] = BODY_PURE,
    [OP_GETMETH3] = BODY_PURE, [OP_GETLEN] = BODY_PURE, [OP_GETPRIV] = BODY_PURE,
    [OP_PUTFIELD1] = BODY_STORE, [OP_PUTFIELD2] = BODY_STORE, [OP_PUTPRIV] = BODY_STORE,
    [OP_GETELEM] = BODY_PURE, [OP_PUTELEM] = BODY_STORE, [OP_GETGLOBAL] = BODY_PURE, [OP_PUTGLOBAL] = BODY_STORE,
    [OP_ADD] = BODY_MATHS, [OP_SUB] = BODY_MATHS, [OP_MUL] = BODY_MATHS, [OP_DIV] = BODY_MATHS, [OP_MOD] = BODY_MATHS,
    [OP_BAND] = BODY_MATHS, [OP_BOR] = BODY_MATHS, [OP_BXOR] = BODY_MATHS, [OP_SHL] = BODY_MATHS, [OP_SHR] = BODY_MATHS,
    [OP_USHR] = BODY_MATHS, [OP_LT] = BODY_MATHS, [OP_LE] = BODY_MATHS, [OP_GT] = BODY_MATHS, [OP_GE] = BODY_MATHS,
    [OP_ADDI] = BODY_MATHS, [OP_SUBI] = BODY_MATHS, [OP_MULI] = BODY_MATHS, [OP_BANDI] = BODY_MATHS, [OP_BORI] = BODY_MATHS,
    [OP_SHLI] = BODY_MATHS, [OP_SHRI] = BODY_MATHS, [OP_USHRI] = BODY_MATHS, [OP_NEG] = BODY_MATHS, [OP_BNOT] = BODY_MATHS,
    [OP_INC] = BODY_MATHS, [OP_DEC] = BODY_MATHS, [OP_TONUMERIC] = BODY_PURE,
    [OP_JLT] = BODY_MATHS, [OP_JLE] = BODY_MATHS, [OP_JGT] = BODY_MATHS, [OP_JGE] = BODY_MATHS,
    [OP_JNLT] = BODY_MATHS, [OP_JNLE] = BODY_MATHS, [OP_JNGT] = BODY_MATHS, [OP_JNGE] = BODY_MATHS,
    [OP_JLTI] = BODY_MATHS, [OP_JLEI] = BODY_MATHS, [OP_JGTI] = BODY_MATHS, [OP_JGEI] = BODY_MATHS,
    [OP_JNLTI] = BODY_MATHS, [OP_JNLEI] = BODY_MATHS, [OP_JNGTI] = BODY_MATHS, [OP_JNGEI] = BODY_MATHS,
    [OP_SEQ] = BODY_PURE, [OP_SNE] = BODY_PURE, [OP_JSEQ] = BODY_PURE, [OP_JSNE] = BODY_PURE, [OP_JSEQI] = BODY_PURE,
    [OP_JSNEI] = BODY_PURE, [OP_JSEQV] = BODY_PURE, [OP_JSNEV] = BODY_PURE, [OP_NOT] = BODY_PURE, [OP_JT] = BODY_PURE,
    [OP_JF] = BODY_PURE, [OP_JNULLISH] = BODY_PURE, [OP_JNNULLISH] = BODY_PURE, [OP_JUNDEF] = BODY_PURE,
    [OP_JNUNDEF] = BODY_PURE, [OP_JEMPTY] = BODY_PURE,
};
// clang-format on

#define FORMAT(n, f) [OP_##n] = f,
const char* const jit_formats[256] = {OPS(FORMAT)[JOP_INLINE] = "rnnj", [JOP_ENVOF] = "rr"};

typedef struct Jump {
    u32 from, at;
    u32 to;
} Jump;

typedef VEC(Jump) Jumps;
typedef VEC(u16) Units;

typedef struct Body {
    const struct Body* outer;
    FnCode* c;
    u32 code, base, depth;
    u32 window, dst;
    u32* moved;
    Jumps inside, returns;
} Body;

typedef struct Weave {
    JitFlow* f;
    Units out;
    VEC(JitOrigin) origin;
    Jumps guards;
    u32 pc;
    u32 nregs;
    bool stored;
    bool fresh[256];
} Weave;

/**
 * Append a unit.
 * @param w (Weave*)
 * @param code (u32)
 * @param unit (u32)
 * @return (void)
 */
static void put(Weave* w, u32 code, u32 unit) {
    vec_push(&w->out, (u16)unit);
    vec_push(&w->origin, ((JitOrigin){.pc = w->pc, .code = (u16)code}));
}

/**
 * Append the two units of a distance that is filled in later.
 * @param w (Weave*)
 * @param code (u32)
 * @param from (u32)
 * @param to (u32)
 * @param jumps (Jumps*)
 * @return (void)
 */
static void put_jump(Weave* w, u32 code, u32 from, u32 to, Jumps* jumps) {
    vec_push(jumps, ((Jump){from, (u32)w->out.n, to}));
    put(w, code, 0);
    put(w, code, 0);
}

/**
 * Fill in the distance of a jump.
 * @param w (Weave*)
 * @param j (Jump)
 * @param target (u32)
 * @return (void)
 */
static void aim(Weave* w, Jump j, u32 target) {
    u32 d              = target - j.from;
    w->out.p[j.at]     = (u16)d;
    w->out.p[j.at + 1] = (u16)(d >> 16);
}

/**
 * Append a MOVE or a similar instruction with two operands.
 * @param w (Weave*)
 * @param op (u32)
 * @param a (u32)
 * @param b (u32)
 * @return (void)
 */
static void put_pair(Weave* w, u32 op, u32 a, u32 b) {
    put(w, 0, op);
    put(w, 0, a);
    put(w, 0, b);
}

/**
 * Append an instruction as it is, but for its registers and the distance it jumps.
 * @param w (Weave*)
 * @param b (Body*)
 * @param pc (u32) in the function's own bytecode
 * @return (void)
 */
static void copy_ins(Weave* w, Body* b, u32 pc) {
    const u16* p = b->c->bc + pc;
    u32 from     = (u32)w->out.n;
    put(w, b->code, *p++);
    for (const char* f = jit_formats[(u8)b->c->bc[pc]]; *f; f++) {
        if (*f == 'x')
            continue;
        if (*f == 'j') {
            put_jump(w, b->code, from, pc + (p[0] | (u32)p[1] << 16), &b->inside);
            p += 2;
            continue;
        }
        put(w, b->code, *f == 'r' && *p != 0xFFFF ? *p + b->base : *p);
        p++;
    }
}

/**
 * Append what a function returns and the jump behind the call.
 * @param w (Weave*)
 * @param b (Body*)
 * @param i (JitIns)
 * @return (void)
 */
static void copy_return(Weave* w, Body* b, JitIns i) {
    if (i.op == OP_RETU)
        put_pair(w, OP_LOADV, b->dst, (u32)JS_UNDEFINED);
    else
        put_pair(w, OP_MOVE, b->dst, i.p[1] + b->base);
    if (b->depth > 1 && i.pc + i.len == b->c->nbc)
        return;
    u32 from = (u32)w->out.n;
    put(w, 0, OP_JMP);
    put_jump(w, 0, from, 0, &b->returns);
}

/**
 * Tell whether the interpreter has seen enough of an access to an element or a global variable for
 * it to be compiled without a helper.
 * @param i (JitIns)
 * @return (bool)
 */
static bool learned(JitIns i) {
    if (i.op == OP_GETELEM || i.op == OP_PUTELEM)
        return i.x != FB_ELEM_ANY;
    if (i.op != OP_GETGLOBAL && i.op != OP_PUTGLOBAL)
        return true;
    u8 kind = i.c->ics[(u32)i.x << 16 | i.p[2]].kind;
    return kind == IC_BOX || kind == IC_OWN;
}

/**
 * Tell whether an instruction only computes with or compares numbers.
 * @param op (u8)
 * @return (bool)
 */
bool jinline_maths(u8 op) { return body_kinds[op] == BODY_MATHS; }

/**
 * Tell whether what compiled code does for an instruction runs nothing else.
 * @param i (JitIns)
 * @return (bool)
 */
bool jinline_calm(JitIns i) {
    if (i.op == OP_CALL)
        return jflow_intrinsic(i) != JI_NONE && jflow_intrinsic(i) < JI_PUSH;
    BodyKind kind = (BodyKind)body_kinds[i.op];
    return kind != BODY_NEVER && !(kind == BODY_MATHS && i.x & FB_OTHER) && learned(i);
}

/**
 * Tell what an instruction may do where nothing may go on in the interpreter.
 * @param i (JitIns)
 * @return (u32) JE_*
 */
u32 jinline_effect(JitIns i) {
    BodyKind kind = (BodyKind)body_kinds[i.op];
    if (i.op == JOP_INLINE)
        return JE_GIVES_UP;
    if (i.op == JOP_ENVOF || kind == BODY_QUIET)
        return JE_NOTHING;
    if (i.op == OP_CALL || !jinline_calm(i))
        return JE_NEVER;
    return kind == BODY_ENV     ? JE_STORES
           : kind == BODY_STORE ? JE_STORES | JE_GIVES_UP
                                : JE_GIVES_UP;
}

/**
 * Tell whether an instruction may be in the body of an inlined function at this point, and note
 * what it changes.
 * @param w (Weave*)
 * @param b (const Body*)
 * @param i (JitIns)
 * @return (bool)
 */
static bool allowed(Weave* w, const Body* b, JitIns i) {
    u32 target;
    BodyKind kind = (BodyKind)body_kinds[i.op];
    bool gives_up = kind != BODY_QUIET && kind != BODY_ENV, jumps = jflow_jump(i, &target) != 0;
    bool own = i.op == OP_PUTENV && !i.x && w->fresh[i.p[1] + b->base];
    if (!jinline_calm(i) || (jumps && target <= i.pc) || (gives_up && w->stored))
        return false;
    if ((kind == BODY_STORE || kind == BODY_ENV) && !own)
        w->stored = true;
    JitRegs r;
    jflow_regs(i, &r);
    if (jumps)
        memset(w->fresh, 0, sizeof w->fresh);
    for (u32 k = 0; k < r.nwrites; k++)
        w->fresh[r.writes[k] + b->base] = i.op == OP_NEWENV;
    return true;
}

/**
 * Tell whether a function can be inlined as far as its call goes.
 * @param w (const Weave*)
 * @param b (const Body*) the function that calls it
 * @param c (const FnCode*)
 * @return (bool)
 */
static bool suits(const Weave* w, const Body* b, const FnCode* c) {
    if (!c || !(c->entry & EN_CALL) || c->cx != w->f->c->script->cx || c->nbc > MAX_BODY ||
        c->nhandlers || !c->nregs || b->depth == MAX_DEPTH || w->f->ncodes == JIT_MAX_CODES ||
        b->base + b->c->nregs + c->nregs > JIT_MAX_REGS ||
        w->out.n + c->nbc > w->f->c->nbc + MAX_GROWTH)
        return false;
    for (; b; b = b->outer)
        if (b->c == c)
            return false;
    return true;
}

static bool copy_body(Weave* w, Body* b);

/**
 * Put a function in the place of a call; false when that is not possible, and some of it may have
 * been appended.
 * @param w (Weave*)
 * @param outer (const Body*)
 * @param i (JitIns) the call
 * @param s (CallSite) what it calls
 * @return (bool)
 */
static bool inline_call(Weave* w, const Body* outer, JitIns i, CallSite s) {
    FnCode* c                   = s.code;
    Body b                      = {outer,
                                   c,
                                   w->f->ncodes,
                                   outer->base + outer->c->nregs,
                                   outer->depth + 1,
                                   i.p[2] + outer->base,
                                   i.p[1] + outer->base,
                                   xcalloc(c->nbc + 1, 4),
                                   {0},
                                   {0}};
    w->f->fns[w->f->ncodes]     = s.fn;
    w->f->codes[w->f->ncodes++] = c;
    w->nregs                    = MAX(w->nregs, b.base + c->nregs);
    u32 from                    = (u32)w->out.n;
    put(w, 0, JOP_INLINE);
    put(w, 0, b.window);
    put(w, 0, (c->entry & EN_THIS) != 0);
    put(w, 0, b.code);
    put_jump(w, 0, from, 0, &w->guards);
    for (u32 k = 0; k < c->nparams; k++)
        if (k < i.p[3])
            put_pair(w, OP_MOVE, b.base + k, b.window + 2 + k);
        else
            put_pair(w, OP_LOADV, b.base + k, (u32)JS_UNDEFINED);
    bool ok = copy_body(w, &b);
    if (ok && b.depth > 1)
        for (size_t k = 0; k < b.returns.n; k++)
            aim(w, b.returns.p[k], (u32)w->out.n);
    if (ok && b.depth == 1) {
        u32 call = (u32)w->out.n;
        copy_ins(w, (Body*)(uintptr_t)outer, i.pc);
        for (u32 pc = from; pc < call; pc++)
            w->origin.p[pc].fallback = call;
        w->origin.p[call].cold = true;
        for (size_t k = 0; k < w->guards.n; k++)
            aim(w, w->guards.p[k], call);
        for (size_t k = 0; k < b.returns.n; k++)
            aim(w, b.returns.p[k], (u32)w->out.n);
    }
    vec_free(&b.inside);
    vec_free(&b.returns);
    free(b.moved);
    return ok;
}

/**
 * Copy an instruction of an inlined function; false when it cannot be there.
 * @param w (Weave*)
 * @param b (Body*)
 * @param i (JitIns)
 * @return (bool)
 */
static bool copy_inlined(Weave* w, Body* b, JitIns i) {
    if (i.op == OP_CALL && !i.x) {
        CallSite s = vm_site_target(w->f->c->script->cx->rt, i.p);
        return !w->stored && suits(w, b, s.code) && inline_call(w, b, i, s);
    }
    if (!allowed(w, b, i))
        return false;
    switch (i.op) {
    case OP_RET:
    case OP_RETU:
        copy_return(w, b, i);
        return true;
    case OP_THIS:
        put_pair(w, OP_MOVE, i.p[1] + b->base, b->window + 1);
        return true;
    case OP_CALLEE:
        put_pair(w, OP_MOVE, i.p[1] + b->base, b->window);
        return true;
    case OP_FNENV:
        put_pair(w, JOP_ENVOF, i.p[1] + b->base, b->window);
        return true;
    default:
        copy_ins(w, b, i.pc);
        return true;
    }
}

/**
 * Copy the outermost function's instruction, with a function in its place where that is possible.
 * @param w (Weave*)
 * @param b (Body*)
 * @param i (JitIns)
 * @return (void)
 */
static void copy_outermost(Weave* w, Body* b, JitIns i) {
    w->pc      = i.pc;
    CallSite s = {0};
    if (i.op == OP_CALL && !i.x)
        s = vm_site_target(b->c->script->cx->rt, i.p);
    size_t n  = w->out.n;
    u32 codes = w->f->ncodes, nregs = w->nregs;
    if (suits(w, b, s.code)) {
        w->stored   = false;
        w->guards.n = 0;
        memset(w->fresh, 0, sizeof w->fresh);
        if (inline_call(w, b, i, s))
            return;
        w->out.n = w->origin.n = n;
        w->f->ncodes           = codes;
        w->nregs               = nregs;
    }
    copy_ins(w, b, i.pc);
}

/**
 * Copy the bytecode of a function; false when it cannot be inlined.
 * @param w (Weave*)
 * @param b (Body*)
 * @return (bool)
 */
static bool copy_body(Weave* w, Body* b) {
    JitFlow own = {.c = b->c, .bc = b->c->bc, .nbc = b->c->nbc};
    for (u32 pc = 0; pc < own.nbc;) {
        JitIns i     = jit_ins(&own, pc);
        b->moved[pc] = (u32)w->out.n;
        if (!b->depth)
            copy_outermost(w, b, i);
        else if (!copy_inlined(w, b, i))
            return false;
        pc += i.len;
    }
    b->moved[own.nbc] = (u32)w->out.n;
    for (size_t k = 0; k < b->inside.n; k++)
        aim(w, b->inside.p[k], b->moved[b->inside.p[k].to]);
    return true;
}

/**
 * Give a function bytecode in which the calls of small functions are replaced by those functions.
 * @param f (JitFlow*)
 * @return (void)
 */
void jinline_calls(JitFlow* f) {
    FnCode* c                      = f->c;
    FnCode* codes[JIT_MAX_CODES]   = {c};
    JSFunction* fns[JIT_MAX_CODES] = {0};
    f->codes                       = codes;
    f->fns                         = fns;
    f->ncodes                      = 1;
    Weave w                        = {.f = f, .nregs = c->nregs};
    Body b                         = {.c = c, .moved = xcalloc(c->nbc + 1, 4)};
    copy_body(&w, &b);
    f->codes = NULL;
    f->fns   = NULL;
    if (f->ncodes == 1 || w.out.n > JIT_MAX_UNITS) {
        vec_free(&w.out);
        vec_free(&w.origin);
    } else {
        Handler* handlers = xcalloc(c->nhandlers + 1, sizeof(Handler));
        for (u32 k = 0; k < c->nhandlers; k++)
            handlers[k] = (Handler){b.moved[c->handlers[k].start], b.moved[c->handlers[k].end],
                                    b.moved[c->handlers[k].target]};
        f->codes = memcpy(xcalloc(f->ncodes, sizeof(FnCode*)), codes, f->ncodes * sizeof(FnCode*));
        f->fns =
            memcpy(xcalloc(f->ncodes, sizeof(JSFunction*)), fns, f->ncodes * sizeof(JSFunction*));
        f->bc       = w.out.p;
        f->nbc      = (u32)w.out.n;
        f->origin   = w.origin.p;
        f->handlers = handlers;
        f->nregs    = w.nregs;
    }
    vec_free(&w.guards);
    vec_free(&b.inside);
    vec_free(&b.returns);
    free(b.moved);
}
