#include "parser.h"
#include "bytecode.h"
#include "jit.h"
#include "debug.h"

#define NOREG 0xFFFFu

typedef struct Lbl {
    i32 at;
    VEC(u32) refs;
} Lbl;

typedef enum {
    CT_LOOP,
    CT_SWITCH,
    CT_LABEL,
    CT_FINALLY,
    CT_ITER,
    CT_ASYNC_ITER,
    CT_DESTRUCT
} CtlKind;

typedef struct Jump {
    Node* n;
    bool is_break, is_return;
} Jump;

typedef struct Ctl {
    struct Ctl* up;
    CtlKind kind;
    Node* labels;
    u32 nlabels;
    Lbl *brk, *cont, *fin;
    int base;
    u32 start;
    int handler;
    VEC(Jump) jumps;
    u32 next_id;
} Ctl;

typedef struct Range {
    u32 start, end;
    int handler;
} Range;

typedef struct Gen {
    Parser* P;
    JSRuntime* rt;
    Func* f;
    FnCode* code;
    VEC(u16) bc;
    VEC(JSValue) consts;
    u32* khash;
    u32 khash_cap;
    VEC(PropKey) ics;
    VEC(Range) ranges;
    VEC(u32) handlers;
    Buf pos;
    u32 last_pc, last_off;
    u32 top, max;
    Scope* scope;
    int fnenv;
    int cv;
    Ctl* ctl;
    Lbl* opt;
    Node* pending_labels;
    u32 npending;
    u32 bind_src;
    JSValue infer;
    int using_stack;
} Gen;

static int ex(Gen* G, Node* n, int dst);
static void stmt(Gen* G, Node* n);
static void stmts(Gen* G, Node* list);
static void bind_pattern(Gen* G, Node* p, int val, bool init);
static void jump_if(Gen* G, Node* n, Lbl* l, bool when);
static FnCode* function_code(Gen* G, Func* f, JSValue name);
static int ex_class(Gen* G, Node* n, JSValue name, int name_reg, int dst);
static FnCode* gen_function(Parser* P, Func* f, FnCode* c);
static void ex_named(Gen* G, Node* n, JSValue name, int name_reg, int dst);

#define ATM(n) (G->rt->atoms[A_##n])
#define CSTR_(G, z) vcell(jstr_c((G)->rt, z))

/**
 * Raise a stack overflow error when the native stack is nearly used up.
 * @param G (Gen*)
 * @return (void)
 */
static void deep(Gen* G) {
    if (UNLIKELY((char*)__builtin_frame_address(0) < G->rt->stack_limit)) {
        G->P->too_deep = true;
        perr(G->P, 0, "Maximum call stack size exceeded");
    }
}

/**
 * Position of the next instruction.
 * @param G (Gen*)
 * @return (u32)
 */
static u32 here(Gen* G) { return (u32)G->bc.n; }

/**
 * Append one 16-bit unit.
 * @param G (Gen*)
 * @param v (u32)
 * @return (void)
 */
static void u(Gen* G, u32 v) { vec_push(&G->bc, (u16)v); }

/**
 * Append the first unit of an instruction, with x in its high byte; returns its position.
 * @param G (Gen*)
 * @param o (Op)
 * @param x (u32)
 * @return (u32)
 */
static u32 op(Gen* G, Op o, u32 x) {
    u32 at = here(G);
    u(G, o | x << 8);
    return at;
}

/**
 * Append an instruction with one operand.
 * @param G (Gen*)
 * @param o (Op)
 * @param x (u32)
 * @param a (u32)
 * @return (void)
 */
static void op1(Gen* G, Op o, u32 x, u32 a) {
    op(G, o, x);
    u(G, a);
}

/**
 * Append an instruction with two operands.
 * @param G (Gen*)
 * @param o (Op)
 * @param x (u32)
 * @param a (u32)
 * @param b (u32)
 * @return (void)
 */
static void op2(Gen* G, Op o, u32 x, u32 a, u32 b) {
    op1(G, o, x, a);
    u(G, b);
}

/**
 * Append an instruction with three operands.
 * @param G (Gen*)
 * @param o (Op)
 * @param x (u32)
 * @param a (u32)
 * @param b (u32)
 * @param c (u32)
 * @return (void)
 */
static void op3(Gen* G, Op o, u32 x, u32 a, u32 b, u32 c) {
    op2(G, o, x, a, b);
    u(G, c);
}

/**
 * Append an instruction with four operands.
 * @param G (Gen*)
 * @param o (Op)
 * @param x (u32)
 * @param a (u32)
 * @param b (u32)
 * @param c (u32)
 * @param d (u32)
 * @return (void)
 */
static void op4(Gen* G, Op o, u32 x, u32 a, u32 b, u32 c, u32 d) {
    op3(G, o, x, a, b, c);
    u(G, d);
}

/**
 * Append an integer in 7-bit groups, the lowest first.
 * @param b (Buf*)
 * @param v (u32)
 * @return (void)
 */
static void varint(Buf* b, u32 v) {
    while (v >= 128) {
        buf_putc(b, (char)(v | 128));
        v >>= 7;
    }
    buf_putc(b, (char)v);
}

/**
 * Record that the code from pc on belongs to source offset off.
 * @param G (Gen*)
 * @param pc (u32)
 * @param off (u32)
 * @return (void)
 */
static void pos_at(Gen* G, u32 pc, u32 off) {
    i32 d = (i32)(off - G->last_off);
    varint(&G->pos, pc - G->last_pc);
    varint(&G->pos, (u32)d << 1 ^ (u32)(d >> 31));
    G->last_pc  = pc;
    G->last_off = off;
    G->code->npos++;
}

/**
 * Record the source offset of the next instruction, unless it stays the same.
 * @param G (Gen*)
 * @param off (u32)
 * @return (void)
 */
static void pos(Gen* G, u32 off) {
    if (off != G->last_off || !G->pos.n)
        pos_at(G, here(G), off);
}

/**
 * Allocate a register.
 * @param G (Gen*)
 * @return (int)
 */
static int tmp(Gen* G) {
    if (G->top >= 65000)
        perr(G->P, 0, "Function has too many variables");
    int r = (int)G->top++;
    if (G->top > G->max)
        G->max = G->top;
    return r;
}

/**
 * Allocate n adjacent registers and return the first.
 * @param G (Gen*)
 * @param n (u32)
 * @return (int)
 */
static int tmps(Gen* G, u32 n) {
    int r = (int)G->top;
    for (u32 i = 0; i < n; i++)
        tmp(G);
    return r;
}

/**
 * Return dst, or a new register when dst is negative.
 * @param G (Gen*)
 * @param dst (int)
 * @return (int)
 */
static int want(Gen* G, int dst) { return dst >= 0 ? dst : tmp(G); }

/**
 * Index of a value in the constant table, which holds each value once.
 * @param G (Gen*)
 * @param v (JSValue)
 * @return (u32)
 */
static u32 konst(Gen* G, JSValue v) {
    if (G->consts.n * 2 >= G->khash_cap) {
        G->khash_cap = MAX(G->khash_cap, 16u);
        while (G->consts.n * 2 >= G->khash_cap)
            G->khash_cap *= 2;
        free(G->khash);
        G->khash = xcalloc(G->khash_cap, 4);
        for (u32 i = 0; i < G->consts.n; i++) {
            u32 h = (u32)((G->consts.p[i] >> 3) * 0x9E3779B97F4A7C15ull >> 40) & (G->khash_cap - 1);
            while (G->khash[h])
                h = (h + 1) & (G->khash_cap - 1);
            G->khash[h] = i + 1;
        }
    }
    u32 h = (u32)((v >> 3) * 0x9E3779B97F4A7C15ull >> 40) & (G->khash_cap - 1);
    for (; G->khash[h]; h = (h + 1) & (G->khash_cap - 1))
        if (G->consts.p[G->khash[h] - 1] == v)
            return G->khash[h] - 1;
    vec_push(&G->consts, v);
    if (G->consts.n >= 1u << 24)
        perr(G->P, 0, "Function is too large");
    G->khash[h] = (u32)G->consts.n;
    return (u32)G->consts.n - 1;
}

/**
 * Add an inline cache for a property key and return its index.
 * @param G (Gen*)
 * @param k (PropKey)
 * @return (u32)
 */
static u32 ic(Gen* G, PropKey k) {
    vec_push(&G->ics, k);
    if (G->ics.n >= 1u << 24)
        perr(G->P, 0, "Function is too large");
    return (u32)G->ics.n - 1;
}

/**
 * Append an instruction with a constant or cache index.
 * @param G (Gen*)
 * @param o (Op)
 * @param k (u32)
 * @return (void)
 */
static void op_k(Gen* G, Op o, u32 k) { op1(G, o, k >> 16, k & 0xFFFF); }

/**
 * Append an instruction with a register and a constant or cache index.
 * @param G (Gen*)
 * @param o (Op)
 * @param a (u32)
 * @param k (u32)
 * @return (void)
 */
static void op_rk(Gen* G, Op o, u32 a, u32 k) { op2(G, o, k >> 16, a, k & 0xFFFF); }

/**
 * Append an instruction with two registers and a constant or cache index.
 * @param G (Gen*)
 * @param o (Op)
 * @param a (u32)
 * @param b (u32)
 * @param k (u32)
 * @return (void)
 */
static void op_rrk(Gen* G, Op o, u32 a, u32 b, u32 k) { op3(G, o, k >> 16, a, b, k & 0xFFFF); }

/**
 * Append an instruction for a private name, with a cache.
 * @param G (Gen*)
 * @param o (Op)
 * @param a (u32)
 * @param b (u32)
 * @param c (u32)
 * @return (void)
 */
static void op_priv(Gen* G, Op o, u32 a, u32 b, u32 c) {
    u32 k = ic(G, 0);
    op4(G, o, k >> 16, a, b, c, k & 0xFFFF);
}

/**
 * Copy a register to another one, unless they are the same.
 * @param G (Gen*)
 * @param dst (int)
 * @param src (int)
 * @return (void)
 */
static void move(Gen* G, int dst, int src) {
    if (dst != src)
        op2(G, OP_MOVE, 0, (u32)dst, (u32)src);
}

/**
 * Load a value that is no pointer and fits in the operand, such as undefined.
 * @param G (Gen*)
 * @param dst (int)
 * @param v (JSValue)
 * @return (void)
 */
static void loadv(Gen* G, int dst, JSValue v) { op2(G, OP_LOADV, 0, (u32)dst, (u32)v); }

/**
 * Load a value from the constant table.
 * @param G (Gen*)
 * @param dst (int)
 * @param v (JSValue)
 * @return (void)
 */
static void loadk(Gen* G, int dst, JSValue v) { op_rk(G, OP_LOADK, (u32)dst, konst(G, v)); }

/**
 * Load a number, small integers without a constant.
 * @param G (Gen*)
 * @param dst (int)
 * @param d (f64)
 * @return (void)
 */
static void load_num(Gen* G, int dst, f64 d) {
    JSValue v = js_number(d);
    if (js_is_int(v) && js_as_int(v) >= -32768 && js_as_int(v) <= 32767)
        op2(G, OP_LOADI, 0, (u32)dst, (u16)js_as_int(v));
    else
        loadk(G, dst, v);
}

/**
 * Load a property key as a value.
 * @param G (Gen*)
 * @param dst (int)
 * @param k (PropKey)
 * @return (void)
 */
static void load_key(Gen* G, int dst, PropKey k) {
    if (key_is_index(k))
        load_num(G, dst, (u32)k);
    else
        loadk(G, dst, k);
}

/**
 * Append a two-unit jump distance to label l and note it to be patched by place().
 * @param G (Gen*)
 * @param l (Lbl*)
 * @param ins (u32)
 * @return (void)
 */
static void lbl_ref(Gen* G, Lbl* l, u32 ins) {
    vec_push(&l->refs, ins);
    vec_push(&l->refs, here(G));
    u(G, 0);
    u(G, 0);
}

/**
 * Store the jump distance from instruction `ins` to target in the operand at `at`.
 * @param G (Gen*)
 * @param ins (u32)
 * @param at (u32)
 * @param target (u32)
 * @return (void)
 */
static void patch(Gen* G, u32 ins, u32 at, u32 target) {
    i32 d           = (i32)(target - ins);
    G->bc.p[at]     = (u16)d;
    G->bc.p[at + 1] = (u16)((u32)d >> 16);
}

/**
 * Bind a label here: patches its forward references; later jumps back use l->at.
 * @param G (Gen*)
 * @param l (Lbl*)
 * @return (void)
 */
static void place(Gen* G, Lbl* l) {
    l->at = (i32)here(G);
    for (size_t i = 0; i < l->refs.n; i += 2)
        patch(G, l->refs.p[i], l->refs.p[i + 1], here(G));
    vec_free(&l->refs);
}

/**
 * Emit an unconditional jump to a label.
 * @param G (Gen*)
 * @param l (Lbl*)
 * @return (void)
 */
static void jmp_to(Gen* G, Lbl* l) {
    u32 at = op(G, OP_JMP, 0);
    lbl_ref(G, l, at);
}

/**
 * Emit a jump that tests one register.
 * @param G (Gen*)
 * @param o (Op)
 * @param r (int)
 * @param l (Lbl*)
 * @return (void)
 */
static void jmp_r(Gen* G, Op o, int r, Lbl* l) {
    u32 at = op(G, o, 0);
    u(G, (u32)r);
    lbl_ref(G, l, at);
}

/**
 * Emit a jump that compares two registers.
 * @param G (Gen*)
 * @param o (Op)
 * @param a (int)
 * @param b (int)
 * @param l (Lbl*)
 * @return (void)
 */
static void jmp_rr(Gen* G, Op o, int a, int b, Lbl* l) {
    u32 at = op(G, o, 0);
    u(G, (u32)a);
    u(G, (u32)b);
    lbl_ref(G, l, at);
}

/**
 * Emit an unconditional jump back to a known position.
 * @param G (Gen*)
 * @param target (u32)
 * @return (void)
 */
static void jmp_back(Gen* G, u32 target) {
    u32 at = op(G, OP_JMP, 0), o = here(G);
    u(G, 0);
    u(G, 0);
    patch(G, at, o, target);
}

#define LBL {.at = -1}

/**
 * Allocate a handler id; its position is filled in later.
 * @param G (Gen*)
 * @return (int)
 */
static int new_handler(Gen* G) {
    vec_push(&G->handlers, 0);
    return (int)G->handlers.n - 1;
}

/**
 * Start to protect the code from here on by the handler of c.
 * @param G (Gen*)
 * @param c (Ctl*)
 * @return (void)
 */
static void region_open(Gen* G, Ctl* c) { c->start = here(G); }

/**
 * End the protected range of c, if one is open.
 * @param G (Gen*)
 * @param c (Ctl*)
 * @return (void)
 */
static void region_close(Gen* G, Ctl* c) {
    if (c->handler < 0 || c->start == UINT32_MAX)
        return;
    if (here(G) > c->start)
        vec_push(&G->ranges, (Range){c->start, here(G), c->handler});
    c->start = UINT32_MAX;
}

/**
 * Enter a control structure; loops and switches take over the pending labels.
 * @param G (Gen*)
 * @param c (Ctl*)
 * @param k (CtlKind)
 * @return (void)
 */
static void ctl_push(Gen* G, Ctl* c, CtlKind k) {
    c->kind  = k;
    c->up    = G->ctl;
    c->start = UINT32_MAX;
    if (k == CT_LOOP || k == CT_SWITCH || k == CT_ITER || k == CT_ASYNC_ITER) {
        c->labels  = G->pending_labels;
        c->nlabels = G->npending;
    }
    G->pending_labels = NULL;
    G->npending       = 0;
    G->ctl            = c;
}

/**
 * Emit code that closes an async iterator and awaits the result of its return().
 * @param G (Gen*)
 * @param base (int)
 * @return (void)
 */
static void async_close(Gen* G, int base) {
    u32 save = G->top;
    int t    = tmp(G);
    Lbl skip = LBL;
    op2(G, OP_ITERRET, 0, (u32)t, (u32)base);
    jmp_r(G, OP_JEMPTY, t, &skip);
    op2(G, OP_AWAIT, 0, (u32)t, (u32)t);
    op1(G, OP_CHECKOBJ, 0, (u32)t);
    place(G, &skip);
    G->top = save;
}

/**
 * Whether a statement carries a label.
 * @param c (Ctl*)
 * @param name (JSValue)
 * @return (bool)
 */
static bool has_label(Ctl* c, JSValue name) {
    Node* l = c->labels;
    for (u32 i = 0; i < c->nlabels; i++, l = l->obj)
        if (l->name == name)
            return true;
    return false;
}

/**
 * Whether a break or continue ends at this control structure.
 * @param c (Ctl*)
 * @param j (const Jump*)
 * @return (bool)
 */
static bool is_target(Ctl* c, const Jump* j) {
    if (j->is_return)
        return false;
    bool loop    = c->kind == CT_LOOP || c->kind == CT_ITER || c->kind == CT_ASYNC_ITER;
    JSValue name = j->n->name;
    if (!loop && !(j->is_break && (c->kind == CT_SWITCH || c->kind == CT_LABEL)))
        return false;
    if (name)
        return has_label(c, name);
    return c->kind != CT_LABEL;
}

/**
 * Emit a return; a derived constructor also passes its `this` for the check.
 * @param G (Gen*)
 * @param val (int)
 * @return (void)
 */
static void emit_return(Gen* G, int val) {
    u32 ff = G->f->fflags;
    if (ff & FN_DERIVED && ff & FN_CLASS_CTOR) {
        Var* v   = scope_find(G->f->scope, ATM(this_));
        u32 save = G->top;
        int t    = tmp(G);
        if (!v)
            loadv(G, t, JS_EMPTY);
        else if (v->captured)
            op3(G, OP_GETENV, 0, (u32)t, (u32)G->f->scope->env_reg, (u32)v->slot);
        else
            t = v->reg;
        op2(G, OP_RETD, 0, (u32)val, (u32)t);
        G->top = save;
    } else
        op1(G, OP_RET, 0, (u32)val);
}

/**
 * Emit a break, continue or return with what must run between here and its target.
 * val is the register of the return value.
 * @param G (Gen*)
 * @param j (Jump)
 * @param val (int)
 * @return (void)
 */
static void abrupt(Gen* G, Jump j, int val) {
    Ctl *c = G->ctl, *stop = NULL;
    u32 save = G->top;
    for (; c; c = c->up) {
        if (is_target(c, &j) && !(j.is_break && (c->kind == CT_ITER || c->kind == CT_ASYNC_ITER)))
            break;
        region_close(G, c);
        if (c->kind == CT_FINALLY) {
            u32 id = 0;
            for (u32 i = 0; i < c->jumps.n && !id; i++) {
                Jump* k = &c->jumps.p[i];
                if (k->is_return == j.is_return &&
                    (j.is_return || (k->is_break == j.is_break && k->n->name == j.n->name)))
                    id = i + 2;
            }
            if (!id) {
                vec_push(&c->jumps, j);
                id = (u32)c->jumps.n + 1;
            }
            if (j.is_return)
                move(G, c->base + 1, val);
            op2(G, OP_LOADI, 0, (u32)c->base, id);
            jmp_to(G, c->fin);
            stop = c->up;
            goto reopen;
        }
        if (c->kind == CT_ITER)
            op1(G, OP_ITERCLOSE, 0, (u32)c->base);
        else if (c->kind == CT_ASYNC_ITER)
            async_close(G, c->base);
        else if (c->kind == CT_DESTRUCT) {
            Lbl skip = LBL;
            jmp_r(G, OP_JT, c->base + 2, &skip);
            op1(G, OP_ITERCLOSE, 0, (u32)c->base);
            place(G, &skip);
        }
        if (is_target(c, &j)) {
            stop = c->up;
            jmp_to(G, c->brk);
            goto reopen;
        }
    }
    if (j.is_return)
        emit_return(G, val);
    else {
        if (!c)
            perr(G->P, j.n->pos, "Illegal break statement");
        stop = c;
        jmp_to(G, j.is_break ? c->brk : c->cont);
    }
reopen:
    for (Ctl* k = G->ctl; k != stop; k = k->up)
        if (k->handler >= 0)
            region_open(G, k);
    G->top = save;
}

/**
 * Emit a return that first runs the finally blocks and closes the iterators around it.
 * @param G (Gen*)
 * @param val (int)
 * @return (void)
 */
static void do_return(Gen* G, int val) { abrupt(G, (Jump){.is_return = true}, val); }

/**
 * Whether a scope belongs to the function being compiled.
 * @param G (Gen*)
 * @param s (const Scope*)
 * @return (bool)
 */
static bool in_this_fn(Gen* G, const Scope* s) { return s->fn == G->f; }

/**
 * Register with the innermost environment, NOREG when there is none.
 * @param G (Gen*)
 * @return (int)
 */
static int env_reg(Gen* G) {
    for (Scope* s = G->scope; s && in_this_fn(G, s); s = s->parent)
        if (s->env_reg >= 0)
            return s->env_reg;
    return G->fnenv >= 0 ? G->fnenv : (int)NOREG;
}

/**
 * Return the static scope chain kept for inner functions and eval, building it once.
 * @param G (Gen*)
 * @param s (Scope*)
 * @return (ScopeInfo*)
 */
static ScopeInfo* scope_info(Gen* G, Scope* s) {
    if (!s)
        return G->P->outer;
    if (s->info_done)
        return s->info;
    ScopeInfo* up = scope_info(G, s->parent);
    s->info_done  = true;
    if (!s->needs_env && s->kind != SC_WITH)
        return s->info = up;
    u32 n = 0;
    for (Var* v = s->vars; v; v = v->next)
        if (v->kind != VK_MARK && (v->captured || v->kind == VK_IMPORT))
            n++;
    ScopeInfo* si        = gc_alloc(G->rt, sizeof(ScopeInfo) + n * sizeof(ScopeVar), T_SCOPEINFO);
    si->parent           = up;
    si->kind             = s->kind;
    si->has_env          = s->needs_env;
    si->strict           = s->strict;
    si->sloppy_eval_vars = s->eval_vars;
    si->fflags           = 0;
    if (s->kind == SC_FUNC)
        si->fflags = (u16)(s->fn->fflags | (s->fn->body_scope != s ? FN_PARAM_EXPRS : 0));
    si->n = n;
    n     = 0;
    for (Var* v = s->vars; v; v = v->next)
        if (v->kind != VK_MARK && (v->captured || v->kind == VK_IMPORT))
            si->v[n++] = (ScopeVar){v->name, (u16)v->slot, v->kind, v->vflags};
    return s->info = si;
}

typedef struct Loc {
    int reg, env;
    u32 hops, slot;
} Loc;

/**
 * Number of environments between two scopes.
 * @param G (Gen*)
 * @param from (const Scope*)
 * @param to (const Scope*)
 * @return (u32)
 */
static u32 env_hops(Gen* G, const Scope* from, const Scope* to) {
    u32 h = 0;
    for (; from && from != to; from = from->parent)
        h += from->needs_env;
    if (h > 255)
        perr(G->P, 0, "Functions are nested too deeply");
    return h;
}

/**
 * Find where a variable lives.
 * @param G (Gen*)
 * @param v (Var*)
 * @return (Loc)
 */
static Loc locate(Gen* G, Var* v) {
    if (v->ext) {
        u32 h = env_hops(G, G->f->def_scope, NULL) + (u32)v->hops;
        if (h > 255)
            perr(G->P, 0, "Functions are nested too deeply");
        return (Loc){-1, G->fnenv, h, (u32)v->slot};
    }
    if (!v->captured)
        return (Loc){v->reg, -1, 0, 0};
    if (in_this_fn(G, v->scope))
        return (Loc){-1, v->scope->env_reg, 0, (u32)v->slot};
    return (Loc){-1, G->fnenv, env_hops(G, G->f->def_scope, v->scope), (u32)v->slot};
}

/**
 * Constant index of a name in 16 bits, 0xFFFF when it does not fit.
 * @param G (Gen*)
 * @param v (JSValue)
 * @return (u32)
 */
static u32 k16(Gen* G, JSValue v) {
    u32 k = konst(G, v);
    return k < 0xFFFF ? k : 0xFFFF;
}

/**
 * Load a variable, by default without a copy; `check` adds the dead zone test.
 * @param G (Gen*)
 * @param v (Var*)
 * @param check (bool)
 * @param dst (int)
 * @return (int)
 */
static int load_var(Gen* G, Var* v, bool check, int dst) {
    if (v->kind == VK_IMPORT) {
        dst = want(G, dst);
        op3(G, OP_GETIMPORT, 0, (u32)dst, (u32)v->slot, k16(G, v->name));
        return dst;
    }
    Loc l = locate(G, v);
    if (l.reg >= 0) {
        if (check)
            op_rk(G, OP_CHECKTDZ, (u32)l.reg, konst(G, v->name));
        if (dst >= 0)
            move(G, dst, l.reg);
        return dst >= 0 ? dst : l.reg;
    }
    dst = want(G, dst);
    if (check)
        op4(G, OP_GETENVC, l.hops, (u32)dst, (u32)l.env, l.slot, k16(G, v->name));
    else
        op3(G, OP_GETENV, l.hops, (u32)dst, (u32)l.env, l.slot);
    return dst;
}

/**
 * Store to a variable without dead zone or constant checks.
 * @param G (Gen*)
 * @param v (Var*)
 * @param val (int)
 * @return (void)
 */
static void init_var(Gen* G, Var* v, int val) {
    Loc l = locate(G, v);
    if (l.reg >= 0)
        move(G, l.reg, val);
    else
        op3(G, OP_PUTENV, l.hops, (u32)l.env, l.slot, (u32)val);
}

/**
 * Emit an assignment to a variable, which throws when it is constant.
 * @param G (Gen*)
 * @param v (Var*)
 * @param check (bool)
 * @param val (int)
 * @return (void)
 */
static void store_var(Gen* G, Var* v, bool check, int val) {
    if (v->vflags & VF_CONST || v->kind == VK_IMPORT) {
        if (v->vflags & VF_SELF && !G->f->strict)
            return;
        if (check) {
            u32 s = G->top;
            load_var(G, v, true, -1);
            G->top = s;
        }
        op_k(G, OP_THROWCONST, konst(G, v->name));
        return;
    }
    Loc l = locate(G, v);
    if (l.reg >= 0) {
        if (check)
            op_rk(G, OP_CHECKTDZ, (u32)l.reg, konst(G, v->name));
        move(G, l.reg, val);
    } else if (check)
        op4(G, OP_PUTENVC, l.hops, (u32)l.env, l.slot, (u32)val, k16(G, v->name));
    else
        op3(G, OP_PUTENV, l.hops, (u32)l.env, l.slot, (u32)val);
}

/**
 * Whether variables of the scope are globals.
 * @param s (const Scope*)
 * @return (bool)
 */
static bool is_global_scope(const Scope* s) { return s->kind == SC_SCRIPT; }

/**
 * Whether entering a scope gives the variable its place; others get theirs elsewhere.
 * @param s (const Scope*)
 * @param v (const Var*)
 * @return (bool)
 */
static bool placed_on_entry(const Scope* s, const Var* v) {
    if (v->kind == VK_MARK || v->kind == VK_IMPORT || v->kind == VK_PARAM || v->kind == VK_PSEUDO ||
        v->kind == VK_SELF)
        return false;
    return s->kind != SC_EVAL || s->strict || (v->kind != VK_VAR && v->kind != VK_FUNC);
}

/**
 * Allocate registers and environment for a scope's variables.
 * @param G (Gen*)
 * @param s (Scope*)
 * @return (void)
 */
static void enter_scope(Gen* G, Scope* s) {
    int parent = env_reg(G);
    s->fn      = G->f;
    G->scope   = s;
    if (is_global_scope(s))
        return;
    bool any_tdz = false;
    for (Var* v = s->vars; v; v = v->next)
        if (v->vflags & VF_TDZ && v->captured)
            any_tdz = true;
    if (s->needs_env) {
        int r = tmp(G);
        op3(G, OP_NEWENV, !any_tdz, (u32)r, (u32)parent, s->nslots);
        s->env_reg = r;
        if (s->eval_vars && any_tdz) {
            int t = tmp(G);
            loadv(G, t, JS_UNDEFINED);
            op3(G, OP_PUTENV, 0, (u32)r, 0, (u32)t);
            G->top--;
        }
    }
    int undef = -1;
    for (Var* v = s->vars; v; v = v->next) {
        if (!placed_on_entry(s, v))
            continue;
        if (v->captured) {
            if (any_tdz && !(v->vflags & VF_TDZ)) {
                if (undef < 0) {
                    undef = tmp(G);
                    loadv(G, undef, JS_UNDEFINED);
                }
                op3(G, OP_PUTENV, 0, (u32)s->env_reg, (u32)v->slot, (u32)undef);
            }
            continue;
        }
        v->reg = tmp(G);
        if (v->vflags & VF_TDZ)
            loadv(G, v->reg, JS_EMPTY);
        else if (v->kind == VK_VAR || v->kind == VK_FUNC || v->kind == VK_BLOCKFN)
            loadv(G, v->reg, JS_UNDEFINED);
    }
}

/**
 * Append OP_STOP, which tells the debugger the scopes of the code that follows.
 * @param G (Gen*)
 * @param how (int) 0, STOP_ALWAYS or STOP_NEVER
 * @param at (u32) offset in the source
 * @return (void)
 */
static void stop_op(Gen* G, int how, u32 at) {
    ScopeInfo* si = scope_info(G, G->scope);
    u32 k         = konst(G, si ? vcell(si) : JS_NULL);
    op4(G, OP_STOP, how, (u32)env_reg(G), k & 0xFFFF, k >> 16, at & 0xFFFF);
    u(G, at >> 16);
}

/**
 * Go back to the scope around one. What follows is not in the scopes of the last place to stop at,
 * so the debugger is told anew.
 * @param G (Gen*)
 * @param outer (Scope*)
 * @return (void)
 */
static void leave_scope(Gen* G, Scope* outer) {
    G->scope = outer;
    if (G->rt->debug)
        stop_op(G, STOP_NEVER, 0);
}

/**
 * Emit the creation of a closure for f.
 * @param G (Gen*)
 * @param f (Func*)
 * @param name (JSValue)
 * @param dst (int)
 * @return (void)
 */
static void closure(Gen* G, Func* f, JSValue name, int dst) {
    FnCode* c = function_code(G, f, name);
    op_rrk(G, OP_CLOSURE, (u32)dst, (u32)env_reg(G), konst(G, vcell(c)));
}

/**
 * Create the functions declared in a scope when it is entered.
 * @param G (Gen*)
 * @param s (Scope*)
 * @return (void)
 */
static void hoist_functions(Gen* G, Scope* s) {
    for (FnList* l = s->funcs; l; l = l->next) {
        Var* v = scope_find(s, l->fn->fn->name);
        if (v)
            v->last_fn = l;
    }
    for (FnList* l = s->funcs; l; l = l->next) {
        Func* f = l->fn->fn;
        Var* v  = scope_find(s, f->name);
        if (v && v->last_fn != l)
            continue;
        u32 save      = G->top;
        JSValue fname = f->name == ATM(star_default) ? ATM(dflt) : f->name;
        if (v && v->reg >= 0 && !is_global_scope(s) && !(s->kind == SC_EVAL && !s->strict))
            closure(G, f, fname, v->reg);
        else {
            int t = tmp(G);
            closure(G, f, fname, t);
            if (is_global_scope(s))
                op_rk(G, OP_PUTGLOBAL, (u32)t, ic(G, f->name));
            else if (s->kind == SC_EVAL && !s->strict) {
                Node id   = {.type = N_IDENT, .pos = l->fn->pos, .flags = NF_DYN};
                id.val    = f->name;
                id.var    = NULL;
                Parser* P = G->P;
                i32 hops  = 0;
                for (ScopeInfo* si = P->outer; si; si = si->parent) {
                    bool hit = false;
                    for (u32 i = 0; i < si->n; i++)
                        if (si->v[i].name == id.val && !(si->v[i].kind == VK_CATCH)) {
                            Var* x = arena_new(&P->arena, Var);
                            *x     = (Var){.name     = id.val,
                                           .kind     = si->v[i].kind,
                                           .ext      = true,
                                           .captured = true,
                                           .slot     = si->v[i].slot,
                                           .hops     = hops,
                                           .reg      = -1};
                            id.var = x;
                            hit    = true;
                        }
                    if (hit)
                        break;
                    if (si->has_env)
                        hops++;
                }
                bind_pattern(G, &id, t, false);
            } else
                init_var(G, v, t);
        }
        G->top = save;
    }
}

typedef struct DynScope {
    int env;
    u32 hops;
    bool with;
} DynScope;

typedef VEC(DynScope) DynList;

/**
 * List the `with` objects and eval scopes that may hide v, the innermost first.
 * @param G (Gen*)
 * @param v (Var*)
 * @param out (DynList*)
 * @return (void)
 */
static void dyn_scopes(Gen* G, Var* v, DynList* out) {
    int env   = env_reg(G);
    u32 hops  = 0;
    bool left = false;
    for (Scope* s = G->scope; s; s = s->parent) {
        if (!in_this_fn(G, s) && !left) {
            left = true;
            env  = G->fnenv;
            hops = 0;
        }
        if (!left && s->env_reg >= 0) {
            env  = s->env_reg;
            hops = 0;
        } else if (!left && s->env_reg < 0) {
            if (v && s == v->scope)
                return;
            continue;
        }
        if (s->kind == SC_WITH || s->eval_vars)
            vec_push(out, (DynScope){env, hops, s->kind == SC_WITH});
        if (v && s == v->scope)
            return;
        if (left && s->needs_env)
            hops++;
    }
    if (!left) {
        env  = G->fnenv;
        hops = 0;
    }
    for (ScopeInfo* si = G->P->outer; si; si = si->parent) {
        if (si->kind == SC_WITH || si->sloppy_eval_vars)
            vec_push(out, (DynScope){env, hops, si->kind == SC_WITH});
        if (v)
            for (u32 i = 0; i < si->n; i++)
                if (si->v[i].name == v->name)
                    return;
        if (si->has_env)
            hops++;
    }
}

/**
 * Emit the test whether a dynamic scope has a name.
 * @param G (Gen*)
 * @param d (const DynScope*)
 * @param dst (int)
 * @param name (JSValue)
 * @return (void)
 */
static void dynlook(Gen* G, const DynScope* d, int dst, JSValue name) {
    u32 k = konst(G, name);
    if (d->hops > 255)
        perr(G->P, 0, "Functions are nested too deeply");
    op4(G, OP_DYNLOOK, d->hops, (u32)dst, (u32)d->env, k & 0xFFFF,
        k >> 16 | (d->with ? DYN_WITH << 8 : 0));
}

/**
 * Whether the code is part of a module.
 * @param G (Gen*)
 * @return (bool)
 */
static bool in_module(Gen* G) {
    if (G->P->module)
        return true;
    for (ScopeInfo* si = G->P->outer; si; si = si->parent)
        if (si->kind == SC_MODULE)
            return true;
    return false;
}

/**
 * Load a name that no dynamic scope hides: a variable, a global, `this` or new.target.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @param is_typeof (bool)
 * @return (void)
 */
static void load_static(Gen* G, Node* n, int dst, bool is_typeof) {
    if (n->var) {
        load_var(G, n->var, n->flags & NF_CHECK, dst);
        return;
    }
    if (n->val == ATM(this_)) {
        if (in_module(G))
            loadv(G, dst, JS_UNDEFINED);
        else
            op1(G, OP_GLOBALTHIS, 0, (u32)dst);
    } else if (n->val == ATM(new_target))
        loadv(G, dst, JS_UNDEFINED);
    else
        op_rk(G, is_typeof ? OP_TYPEOFGLOBAL : OP_GETGLOBAL, (u32)dst, ic(G, n->val));
}

/**
 * Load a name that dynamic scopes may hide.
 * this_dst >= 0 also produces the `this` value for a call.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @param is_typeof (bool)
 * @param this_dst (int)
 * @return (int)
 */
static int load_ident(Gen* G, Node* n, int dst, bool is_typeof, int this_dst) {
    pos(G, n->pos);
    if (!(n->flags & NF_DYN)) {
        if (this_dst >= 0)
            loadv(G, this_dst, JS_UNDEFINED);
        if (n->var)
            return load_var(G, n->var, n->flags & NF_CHECK, dst);
        dst = want(G, dst);
        load_static(G, n, dst, is_typeof);
        return dst;
    }
    dst        = want(G, dst);
    DynList ds = {0};
    dyn_scopes(G, n->var, &ds);
    Lbl done = LBL;
    u32 save = G->top;
    int r    = tmp(G);
    for (size_t i = 0; i < ds.n; i++) {
        Lbl next = LBL;
        dynlook(G, &ds.p[i], r, n->val);
        jmp_r(G, OP_JUNDEF, r, &next);
        u32 k = konst(G, n->val);
        op4(G, OP_GETDYN, is_typeof, (u32)dst, (u32)r, k & 0xFFFF, k >> 16);
        if (this_dst >= 0) {
            if (ds.p[i].with)
                move(G, this_dst, r);
            else
                loadv(G, this_dst, JS_UNDEFINED);
        }
        jmp_to(G, &done);
        place(G, &next);
    }
    vec_free(&ds);
    G->top = save;
    if (this_dst >= 0)
        loadv(G, this_dst, JS_UNDEFINED);
    load_static(G, n, dst, is_typeof);
    place(G, &done);
    return dst;
}

/**
 * Store to a name that no dynamic scope hides; `init` marks a declaration.
 * @param G (Gen*)
 * @param n (Node*)
 * @param val (int)
 * @param init (bool)
 * @return (void)
 */
static void store_static(Gen* G, Node* n, int val, bool init) {
    if (n->var) {
        if (init)
            init_var(G, n->var, val);
        else
            store_var(G, n->var, n->flags & NF_CHECK, val);
    } else if (init && n->flags & NF_DECL && n->op)
        op_rk(G, OP_INITLEX, (u32)val, konst(G, n->val));
    else
        op_rk(G, OP_PUTGLOBAL, (u32)val, ic(G, n->val));
}

typedef enum { RF_NAME, RF_PROP, RF_ELEM, RF_SUPER, RF_PRIV, RF_BAD } RefKind;

typedef struct Target {
    RefKind kind;
    Node* n;
    int obj, key, thisr;
    int dyn;
    PropKey name;
    u32 at;
} Target;

static bool assigns(Node* n, Var* v, int* budget);

/**
 * Whether any node of a list could write v; see assigns().
 * @param n (Node*)
 * @param v (Var*)
 * @param budget (int*)
 * @return (bool)
 */
static bool assigns_list(Node* n, Var* v, int* budget) {
    for (; n; n = n->next)
        if (assigns(n, v, budget))
            return true;
    return false;
}

/**
 * Whether evaluating n could write local v; says yes once the budget runs out.
 * @param n (Node*)
 * @param v (Var*)
 * @param budget (int*)
 * @return (bool)
 */
static bool assigns(Node* n, Var* v, int* budget) {
    if (!n)
        return false;
    if (--*budget < 0)
        return true;
    switch (n->type) {
    case N_NUM:
    case N_STR:
    case N_BIGINT:
    case N_IDENT:
    case N_NULL:
    case N_TRUE:
    case N_FALSE:
    case N_FUNC:
    case N_REGEX:
    case N_HOLE:
    case N_IMPORTMETA:
    case N_SUPER:
        return false;
    case N_DOT:
        return assigns(n->obj, v, budget);
    case N_INDEX:
    case N_BINARY:
    case N_LOGICAL:
    case N_PRIVDOT:
    case N_PRIVIN:
        return assigns(n->a, v, budget) || assigns(n->b, v, budget);
    case N_UNARY:
    case N_AWAIT:
    case N_YIELD:
    case N_SPREAD:
    case N_OPTCHAIN:
        return assigns(n->a, v, budget);
    case N_UPDATE:
        return n->a->type == N_IDENT ? n->a->var == v : assigns(n->a, v, budget);
    case N_ASSIGN:
        if (n->a->type == N_IDENT)
            return n->a->var == v || assigns(n->b, v, budget);
        return n->a->type == N_ARRPAT || n->a->type == N_OBJPAT || assigns(n->a, v, budget) ||
               assigns(n->b, v, budget);
    case N_COND:
        return assigns(n->a, v, budget) || assigns(n->b, v, budget) || assigns(n->c, v, budget);
    case N_CALL:
    case N_NEW:
        return assigns(n->a, v, budget) || assigns_list(n->b, v, budget);
    case N_SEQ:
    case N_ARRAY:
    case N_TEMPLATE:
        return assigns_list(n->a, v, budget);
    default:
        return true;
    }
}

/**
 * Evaluate n into a register that stays valid while `later` (and its siblings if list) is
 * evaluated.
 * @param G (Gen*)
 * @param n (Node*)
 * @param later (Node*)
 * @param list (bool)
 * @return (int)
 */
static int ex_stable(Gen* G, Node* n, Node* later, bool list) {
    int r = ex(G, n, -1);
    if (n->type == N_IDENT && n->var && !n->var->captured && r == n->var->reg && n->var->assigned) {
        int budget = 24;
        if (list ? assigns_list(later, n->var, &budget) : assigns(later, n->var, &budget)) {
            int t = tmp(G);
            move(G, t, r);
            return t;
        }
    }
    return r;
}

/**
 * Get the property key of a string literal, 0 when k is anything else.
 * @param G (Gen*)
 * @param k (Node*)
 * @return (PropKey)
 */
static PropKey static_key(Gen* G, Node* k) {
    if (k->type == N_STR)
        return jstr_to_key(G->rt, as_str(k->val));
    return 0;
}

/**
 * Evaluate the parts of an assignment target; `rw` when it will also be read.
 * @param G (Gen*)
 * @param n (Node*)
 * @param later (Node*)
 * @param rw (bool)
 * @return (Target)
 */
static Target target_prep(Gen* G, Node* n, Node* later, bool rw) {
    Target t = {.n = n, .obj = -1, .key = -1, .dyn = -1};
    switch (n->type) {
    case N_IDENT:
        t.kind = RF_NAME;
        if (n->flags & NF_DYN) {
            DynList ds = {0};
            dyn_scopes(G, n->var, &ds);
            t.dyn    = tmp(G);
            Lbl done = LBL;
            for (size_t i = 0; i < ds.n; i++) {
                dynlook(G, &ds.p[i], t.dyn, n->val);
                jmp_r(G, OP_JNUNDEF, t.dyn, &done);
            }
            if (!ds.n)
                loadv(G, t.dyn, JS_UNDEFINED);
            place(G, &done);
            vec_free(&ds);
        }
        return t;
    case N_DOT:
        if (n->obj->type == N_SUPER) {
            t.kind  = RF_SUPER;
            t.thisr = ex(G, n->obj->b, -1);
            op2(G, OP_SUPERBASE, 0, (u32)(t.obj = tmp(G)), (u32)ex(G, n->obj->a, -1));
            t.key = tmp(G);
            loadk(G, t.key, n->name);
            return t;
        }
        t.kind = RF_PROP;
        t.name = n->name;
        t.obj  = ex_stable(G, n->obj, later, false);
        return t;
    case N_INDEX: {
        if (n->a->type == N_SUPER) {
            t.kind  = RF_SUPER;
            t.thisr = ex(G, n->a->b, -1);
            t.key   = tmp(G);
            ex(G, n->b, t.key);
            op2(G, OP_SUPERBASE, 0, (u32)(t.obj = tmp(G)), (u32)ex(G, n->a->a, -1));
            if (rw)
                op3(G, OP_TOKEY, 0, (u32)t.key, (u32)t.key, NOREG);
            return t;
        }
        PropKey k = static_key(G, n->b);
        if (k && !key_is_index(k)) {
            t.kind = RF_PROP;
            t.name = k;
            t.obj  = ex_stable(G, n->a, later, false);
            return t;
        }
        t.kind     = RF_ELEM;
        int budget = 24;
        t.obj      = ex_stable(G, n->a, n->b, false);
        if (n->a->type == N_IDENT && n->a->var && t.obj == n->a->var->reg && n->a->var->assigned &&
            assigns(later, n->a->var, &budget)) {
            int m = tmp(G);
            move(G, m, t.obj);
            t.obj = m;
        }
        t.key = ex_stable(G, n->b, later, false);
        if (rw && n->b->type != N_NUM) {
            int m = tmp(G);
            pos(G, n->pos);
            op3(G, OP_TOKEY, 0, (u32)m, (u32)t.key, (u32)t.obj);
            t.key = m;
        }
        return t;
    }
    case N_PRIVDOT:
        t.kind = RF_PRIV;
        t.obj  = ex_stable(G, n->a, later, false);
        t.key  = ex(G, n->b, -1);
        return t;
    default: {
        t.kind   = RF_BAD;
        u32 save = G->top;
        ex(G, n, -1);
        G->top = save;
        u32 k  = konst(G, CSTR_(G, "Invalid left-hand side in assignment"));
        pos(G, n->pos);
        op2(G, OP_THROWERR, JS_REFERENCE_ERROR, k & 0xFFFF, k >> 16);
        return t;
    }
    }
}

/**
 * Load the current value of an assignment target.
 * @param G (Gen*)
 * @param t (Target*)
 * @param dst (int)
 * @return (int)
 */
static int target_get(Gen* G, Target* t, int dst) {
    dst = want(G, dst);
    pos(G, t->n->pos);
    switch (t->kind) {
    case RF_NAME: {
        if (t->dyn < 0) {
            if (t->n->var)
                load_var(G, t->n->var, t->n->flags & NF_CHECK, dst);
            else
                load_static(G, t->n, dst, false);
            return dst;
        }
        Lbl st = LBL, done = LBL;
        jmp_r(G, OP_JUNDEF, t->dyn, &st);
        u32 k = konst(G, t->n->val);
        op4(G, OP_GETDYN, 0, (u32)dst, (u32)t->dyn, k & 0xFFFF, k >> 16);
        jmp_to(G, &done);
        place(G, &st);
        load_static(G, t->n, dst, false);
        place(G, &done);
        return dst;
    }
    case RF_PROP:
        op_rrk(G, t->name == ATM(length) ? OP_GETLEN : OP_GETFIELD, (u32)dst, (u32)t->obj,
               ic(G, t->name));
        return dst;
    case RF_ELEM:
        op3(G, OP_GETELEM, 0, (u32)dst, (u32)t->obj, (u32)t->key);
        return dst;
    case RF_SUPER:
        op4(G, OP_GETSUPER, 0, (u32)dst, (u32)t->obj, (u32)t->key, (u32)t->thisr);
        return dst;
    case RF_PRIV:
        op_priv(G, OP_GETPRIV, (u32)dst, (u32)t->obj, (u32)t->key);
        return dst;
    case RF_BAD:
        break;
    }
    return dst;
}

/**
 * Store val to an assignment target.
 * @param G (Gen*)
 * @param t (Target*)
 * @param val (int)
 * @param init (bool)
 * @return (void)
 */
static void target_put(Gen* G, Target* t, int val, bool init) {
    pos(G, t->at ? t->at : t->n->pos);
    switch (t->kind) {
    case RF_NAME: {
        if (t->dyn < 0) {
            store_static(G, t->n, val, init);
            return;
        }
        Lbl st = LBL, done = LBL;
        jmp_r(G, OP_JUNDEF, t->dyn, &st);
        u32 k = konst(G, t->n->val);
        op4(G, OP_PUTDYN, 0, (u32)t->dyn, (u32)val, k & 0xFFFF, k >> 16);
        jmp_to(G, &done);
        place(G, &st);
        store_static(G, t->n, val, init);
        place(G, &done);
        return;
    }
    case RF_PROP:
        op_rrk(G, OP_PUTFIELD, (u32)t->obj, (u32)val, ic(G, t->name));
        return;
    case RF_ELEM:
        op3(G, OP_PUTELEM, 0, (u32)t->obj, (u32)t->key, (u32)val);
        return;
    case RF_SUPER:
        op4(G, OP_PUTSUPER, 0, (u32)t->thisr, (u32)t->key, (u32)t->obj, (u32)val);
        return;
    case RF_PRIV:
        op_priv(G, OP_PUTPRIV, (u32)t->obj, (u32)t->key, (u32)val);
        return;
    case RF_BAD:
        return;
    }
}

/**
 * Offset at which errors about the value of an expression point.
 * @param n (const Node*)
 * @return (u32)
 */
static u32 expr_start(const Node* n) {
    switch (n->type) {
    case N_CALL:
    case N_DOT:
    case N_INDEX:
    case N_PRIVDOT:
    case N_OPTCHAIN:
    case N_TAGGED:
        return n->end;
    default:
        return n->pos;
    }
}

/**
 * Destructure or assign val; src is the expression it came from, for error positions.
 * @param G (Gen*)
 * @param p (Node*)
 * @param val (int)
 * @param init (bool)
 * @param src (const Node*)
 * @return (void)
 */
static void bind_from(Gen* G, Node* p, int val, bool init, const Node* src) {
    G->bind_src = p->type == N_ARRPAT ? expr_start(src) + 1 : 0;
    bind_pattern(G, p, val, init);
}

/**
 * Whether n is a function or class without a name.
 * @param n (const Node*)
 * @return (bool)
 */
static bool anon_fn(const Node* n) {
    return (n->type == N_FUNC && !n->fn->name) || (n->type == N_CLASS && !n->cls->name);
}

/**
 * Name that a pattern element gives to an anonymous function, 0 when it is no identifier.
 * @param t (const Node*)
 * @return (JSValue)
 */
static JSValue leaf_name(const Node* t) { return t->type == N_IDENT ? t->val : 0; }

/**
 * Replace val by the default when it is undefined.
 * @param G (Gen*)
 * @param deflt (Node*)
 * @param val (int)
 * @param name (JSValue)
 * @return (void)
 */
static void apply_default(Gen* G, Node* deflt, int val, JSValue name) {
    Lbl ok = LBL;
    jmp_r(G, OP_JNUNDEF, val, &ok);
    if (name && anon_fn(deflt))
        ex_named(G, deflt, name, -1, val);
    else
        ex(G, deflt, val);
    place(G, &ok);
}

/**
 * Whether n is an assignment target with parts to evaluate; a call counts, it throws.
 * @param n (const Node*)
 * @return (bool)
 */
static bool is_member(const Node* n) {
    return n->type == N_DOT || n->type == N_INDEX || n->type == N_PRIVDOT || n->type == N_CALL;
}

/**
 * Assign val to a pattern element; ref is its reference when that was prepared before.
 * @param G (Gen*)
 * @param e (Node*)
 * @param ref (Target*)
 * @param val (int)
 * @param init (bool)
 * @return (void)
 */
static void bind_elem(Gen* G, Node* e, Target* ref, int val, bool init) {
    Node* t = e->type == N_DEFAULT ? e->a : e;
    if (e->type == N_DEFAULT)
        apply_default(G, e->b, val, leaf_name(t));
    if (ref)
        target_put(G, ref, val, init);
    else
        bind_pattern(G, t, val, init);
}

/**
 * Whether a target's reference must be evaluated before the value is read.
 * @param t (const Node*)
 * @return (bool)
 */
static bool needs_ref(const Node* t) {
    return is_member(t) || (t->type == N_IDENT && t->flags & NF_DYN);
}

/**
 * Destructure an iterable; closes the iterator when that ends early or throws.
 * @param G (Gen*)
 * @param p (Node*)
 * @param val (int)
 * @param init (bool)
 * @return (void)
 */
static void bind_array(Gen* G, Node* p, int val, bool init) {
    u32 save = G->top;
    int base = tmps(G, 3);
    pos(G, G->bind_src ? G->bind_src - 1 : p->pos);
    G->bind_src = 0;
    op2(G, OP_GETITER, 0, (u32)base, (u32)val);
    loadv(G, base + 2, JS_FALSE);
    Ctl c = {.base = base, .handler = new_handler(G)};
    ctl_push(G, &c, CT_DESTRUCT);
    region_open(G, &c);
    for (Node* e = p->a; e; e = e->next) {
        u32 s2 = G->top;
        if (e->type == N_HOLE) {
            op2(G, OP_ITERSTEP, 0, (u32)tmp(G), (u32)base);
            G->top = s2;
            continue;
        }
        Node *inner = e->type == N_REST ? e->a : e,
             *t     = inner->type == N_DEFAULT ? inner->a : inner;
        Target ref;
        bool has = needs_ref(t);
        if (has)
            ref = target_prep(G, t, NULL, false);
        int v = tmp(G);
        pos(G, e->pos);
        op2(G, e->type == N_REST ? OP_ITERREST : OP_ITERSTEP, 0, (u32)v, (u32)base);
        bind_elem(G, inner, has ? &ref : NULL, v, init);
        G->top = s2;
    }
    region_close(G, &c);
    G->ctl   = c.up;
    Lbl done = LBL, end = LBL;
    jmp_r(G, OP_JT, base + 2, &end);
    op1(G, OP_ITERCLOSE, 0, (u32)base);
    jmp_to(G, &end);
    G->handlers.p[c.handler] = here(G);
    int ev                   = tmp(G);
    op1(G, OP_CATCH, 0, (u32)ev);
    jmp_r(G, OP_JT, base + 2, &done);
    op1(G, OP_ITERCLOSE, 1, (u32)base);
    place(G, &done);
    op1(G, OP_THROW, 0, (u32)ev);
    place(G, &end);
    G->top = save;
}

/**
 * Destructure the properties of an object.
 * @param G (Gen*)
 * @param p (Node*)
 * @param val (int)
 * @param init (bool)
 * @return (void)
 */
static void bind_object(Gen* G, Node* p, int val, bool init) {
    u32 save    = G->top;
    Node* first = p->a;
    pos(G, first && first->type == N_PROP ? first->a->pos : p->pos);
    op_rk(G, OP_REQOBJ, (u32)val,
          konst(G, first && first->type == N_PROP && !(first->flags & NF_COMPUTED) ? first->a->val
                                                                                   : ATM(empty)));
    u32 n     = 0;
    bool rest = false;
    for (Node* e = p->a; e; e = e->next) {
        if (e->type == N_REST)
            rest = true;
        else
            n++;
    }
    int keys = rest ? tmps(G, n) : -1;
    u32 i    = 0;
    for (Node* e = p->a; e; e = e->next) {
        u32 s2 = G->top;
        if (e->type == N_REST) {
            Target ref;
            bool has = needs_ref(e->a);
            if (has)
                ref = target_prep(G, e->a, NULL, false);
            int o = tmp(G);
            op2(G, OP_NEWOBJ, 0, (u32)o, 0);
            op4(G, OP_COPYPROPS, 0, (u32)o, (u32)val, (u32)MAX(keys, 0), n);
            if (has)
                target_put(G, &ref, o, init);
            else
                bind_pattern(G, e->a, o, init);
            G->top = s2;
            continue;
        }
        PropKey k = e->flags & NF_COMPUTED ? 0 : jstr_to_key(G->rt, as_str(e->a->val));
        int kr    = -1;
        if (!k) {
            kr = rest ? keys + (int)i : tmp(G);
            ex(G, e->a, kr);
            op3(G, OP_TOKEY, 0, (u32)kr, (u32)kr, NOREG);
        } else if (rest)
            load_key(G, keys + (int)i, k);
        i++;
        Node* t = e->b->type == N_DEFAULT ? e->b->a : e->b;
        Target ref;
        bool has = needs_ref(t);
        if (has)
            ref = target_prep(G, t, NULL, false);

        int v = tmp(G);
        pos(G, e->a->pos);
        if (k && !key_is_index(k))
            op_rrk(G, k == ATM(length) ? OP_GETLEN : OP_GETFIELD, (u32)v, (u32)val, ic(G, k));
        else {
            if (k) {
                kr = tmp(G);
                load_key(G, kr, k);
            }
            op3(G, OP_GETELEM, 0, (u32)v, (u32)val, (u32)kr);
        }
        bind_elem(G, e->b, has ? &ref : NULL, v, init);
        G->top = s2;
    }
    G->top = save;
}

/**
 * Assign val to a target or destructure it; `init` marks a declaration.
 * @param G (Gen*)
 * @param p (Node*)
 * @param val (int)
 * @param init (bool)
 * @return (void)
 */
static void bind_pattern(Gen* G, Node* p, int val, bool init) {
    deep(G);
    switch (p->type) {
    case N_ARRPAT:
        bind_array(G, p, val, init);
        return;
    case N_OBJPAT:
        bind_object(G, p, val, init);
        return;
    case N_DEFAULT:
        bind_elem(G, p, NULL, val, init);
        return;
    default: {
        u32 save = G->top;
        Target t = target_prep(G, p, NULL, false);
        target_put(G, &t, val, init);
        G->top = save;
    }
    }
}

static const struct {
    u8 tok, op, imm;
} binops[] = {
    {TK_ADD, OP_ADD, OP_ADDI},
    {TK_SUB, OP_SUB, OP_SUBI},
    {TK_MUL, OP_MUL, OP_MULI},
    {TK_DIV, OP_DIV, 0},
    {TK_MOD, OP_MOD, 0},
    {TK_EXP, OP_EXP, 0},
    {TK_BAND, OP_BAND, OP_BANDI},
    {TK_BOR, OP_BOR, OP_BORI},
    {TK_BXOR, OP_BXOR, 0},
    {TK_SHL, OP_SHL, OP_SHLI},
    {TK_SHR, OP_SHR, OP_SHRI},
    {TK_USHR, OP_USHR, OP_USHRI},
    {TK_LT, OP_LT, 0},
    {TK_LE, OP_LE, 0},
    {TK_GT, OP_GT, 0},
    {TK_GE, OP_GE, 0},
    {TK_EQ, OP_EQ, 0},
    {TK_NE, OP_NE, 0},
    {TK_SEQ, OP_SEQ, 0},
    {TK_SNE, OP_SNE, 0},
    {(u8)KW(in_), OP_IN, 0},
    {(u8)KW(instanceof_), OP_INSTANCEOF, 0},
};

static const struct {
    u8 tok, bin;
} assign_ops[] = {
    {TK_ADD_A, TK_ADD},   {TK_SUB_A, TK_SUB},   {TK_MUL_A, TK_MUL}, {TK_DIV_A, TK_DIV},
    {TK_MOD_A, TK_MOD},   {TK_EXP_A, TK_EXP},   {TK_SHL_A, TK_SHL}, {TK_SHR_A, TK_SHR},
    {TK_USHR_A, TK_USHR}, {TK_BAND_A, TK_BAND}, {TK_BOR_A, TK_BOR}, {TK_BXOR_A, TK_BXOR},
};

/**
 * Index of an operator token in binops, or -1.
 * @param tok (int)
 * @return (int)
 */
static int binop_index(int tok) {
    for (int i = 0; i < (int)ARRAY_LEN(binops); i++)
        if (binops[i].tok == tok)
            return i;
    return -1;
}

/**
 * Whether n is an integer literal that fits in 16 bits; -0 does not count.
 * @param n (const Node*)
 * @param v (i32*)
 * @return (bool)
 */
static bool small_int(const Node* n, i32* v) {
    if (n->type != N_NUM || !(n->num >= -32768 && n->num <= 32767) || n->num != (f64)(i32)n->num ||
        (n->num == 0 && signbit(n->num)))
        return false;
    *v = (i32)n->num;
    return true;
}

/**
 * Emit a binary operation with its right operand, using immediate forms if possible.
 * @param G (Gen*)
 * @param tok (int)
 * @param dst (int)
 * @param a (int)
 * @param rhs (Node*)
 * @param at (u32)
 * @return (void)
 */
static void emit_binary(Gen* G, int tok, int dst, int a, Node* rhs, u32 at) {
    int i = binop_index(tok);
    i32 imm;
    if (binops[i].imm && small_int(rhs, &imm)) {
        pos(G, at);
        op3(G, binops[i].imm, 0, (u32)dst, (u32)a, (u16)imm);
        return;
    }
    int b = ex(G, rhs, -1);
    pos(G, at);
    op3(G, binops[i].op, 0, (u32)dst, (u32)a, (u32)b);
}

/**
 * Tell whether an expression is a string without a look at its value.
 * @param n (const Node*)
 * @return (bool)
 */
static bool is_text(const Node* n) { return n->type == N_STR || n->type == N_TEMPLATE; }

/**
 * Compile a part of a text into the register behind the parts there are; when there are JOIN_MAX
 * they are joined into the first.
 * @param G (Gen*)
 * @param q (Node*) NULL: it is in that register already
 * @param base (u32) the register of the first part
 * @param parts (u32*)
 * @param how (u32) STR_PIECE or STR_ADDED
 * @param at (u32) position for errors
 * @return (void)
 */
static void add_part(Gen* G, Node* q, u32 base, u32* parts, u32 how, u32 at) {
    if (*parts == JOIN_MAX) {
        pos(G, at);
        op3(G, OP_JOIN, 0, base, base, *parts);
        *parts = 1;
    }
    G->top = base + *parts;
    int r  = tmp(G);
    if (q)
        ex(G, q, r);
    if (!q || !is_text(q)) {
        pos(G, at);
        op2(G, OP_TOSTR, how, (u32)r, (u32)r);
    }
    G->top = base + ++*parts;
}

/**
 * Find where a chain of binary operations becomes additions of strings only, of which there are at
 * least two. The operand that decides it has no effects: the one before is converted after it.
 * @param chain (Node* const*)
 * @param depth (u32)
 * @param first (const Node*) the leftmost operand
 * @return (u32) the first operation whose result is a string; depth when there is none
 */
static u32 text_from(Node* const* chain, u32 depth, const Node* first) {
    u32 from = depth;
    for (u32 i = depth; i-- > 0 && chain[i]->op == TK_ADD;)
        if (chain[i]->b->type == N_STR || (!i && is_text(first)))
            from = i;
    return depth - from >= 2 ? from : depth;
}

/**
 * Compile a chain of binary operations.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @return (int)
 */
static int ex_binary(Gen* G, Node* n, int dst) {
    u32 depth = 0;
    for (Node* m = n; m->type == N_BINARY; m = m->a)
        depth++;
    Node *small[16], **chain = depth > 16 ? arena_array(&G->P->arena, Node*, depth) : small;
    Node* m = n;
    for (u32 i = depth; i-- > 0; m = m->a)
        chain[i] = m;
    dst      = want(G, dst);
    u32 save = G->top, text = text_from(chain, depth, m), parts = 0;
    int acc = depth > 1 ? tmp(G) : -1;
    if (!text)
        add_part(G, m, (u32)acc, &parts, STR_ADDED, chain[0]->end);
    else {
        int l = ex_stable(G, m, chain[0]->b, false);
        for (u32 i = 0; i < text; i++) {
            u32 s2 = G->top;
            int d  = i + 1 == depth ? dst : acc;
            emit_binary(G, chain[i]->op, d, l, chain[i]->b, chain[i]->end);
            G->top = s2;
            l      = d;
        }
        if (text < depth)
            add_part(G, NULL, (u32)acc, &parts, STR_ADDED, chain[text]->end);
    }
    for (u32 i = text; i < depth; i++)
        add_part(G, chain[i]->b, (u32)acc, &parts, STR_ADDED, chain[i]->end);
    if (parts) {
        pos(G, chain[depth - 1]->end);
        op3(G, OP_JOIN, 0, (u32)dst, (u32)acc, parts);
    }
    G->top = save;
    return dst;
}

/**
 * Whether a register is the home of a variable that is in scope.
 * @param G (Gen*)
 * @param dst (int)
 * @return (bool)
 */
static bool dst_is_var(Gen* G, int dst) {
    for (Scope* s = G->scope; s && in_this_fn(G, s); s = s->parent)
        for (Var* v = s->vars; v; v = v->next)
            if (v->reg == dst && !v->captured)
                return true;
    return false;
}

/**
 * Whether evaluating n writes its destination only as the very last step.
 * @param n (const Node*)
 * @return (bool)
 */
static bool writes_last(const Node* n) {
    switch (n->type) {
    case N_NUM:
    case N_STR:
    case N_IDENT:
    case N_BINARY:
    case N_DOT:
    case N_INDEX:
    case N_CALL:
    case N_NEW:
    case N_NULL:
    case N_TRUE:
    case N_FALSE:
    case N_FUNC:
    case N_REGEX:
    case N_BIGINT:
    case N_PRIVDOT:
        return !(n->type == N_IDENT && n->flags & NF_DYN);
    case N_UNARY:
        return n->op != KW(delete_) && n->op != KW(typeof_);
    default:
        return false;
    }
}

/**
 * Compile an anonymous function or class with a name, or with the key in name_reg.
 * @param G (Gen*)
 * @param n (Node*)
 * @param name (JSValue)
 * @param name_reg (int)
 * @param dst (int)
 * @return (void)
 */
static void ex_named(Gen* G, Node* n, JSValue name, int name_reg, int dst) {
    if (n->type == N_FUNC) {
        closure(G, n->fn, name_reg >= 0 ? ATM(empty) : name, dst);
        if (name_reg >= 0)
            op2(G, OP_SETNAME, 0, (u32)dst, (u32)name_reg);
    } else
        ex_class(G, n, name_reg >= 0 ? 0 : name, name_reg, dst);
}

/**
 * Append "a.b.c" for the target of `a.b.c = function...`, leaving out `prototype`.
 * @param G (Gen*)
 * @param t (const Node*)
 * @param b (Buf*)
 * @param depth (int)
 * @return (void)
 */
static void put_path(Gen* G, const Node* t, Buf* b, int depth) {
    JSValue k = 0;
    if (depth > 20)
        return;
    if (t->type == N_DOT) {
        put_path(G, t->obj, b, depth + 1);
        k = t->name;
    } else if (t->type == N_INDEX) {
        put_path(G, t->a, b, depth + 1);
        k = t->b->type == N_STR ? t->b->val : ATM(star);
    } else if (t->type == N_IDENT)
        k = t->val;
    if (!v_str(k) || k == ATM(prototype) || k == ATM(this_))
        return;
    if (b->n)
        buf_putc(b, '.');
    if (k == ATM(star))
        buf_puts(b, S("<computed>"));
    else
        jstr_to_buf(G->rt, as_str(k), b);
}

/**
 * Debug name for a function assigned to t; 0 when there is none.
 * @param G (Gen*)
 * @param t (const Node*)
 * @param outer (JSValue)
 * @return (JSValue)
 */
static JSValue member_path(Gen* G, const Node* t, JSValue outer) {
    Buf b        = {0};
    JSString* in = as_str(G->code->name);
    if (outer)
        jstr_to_buf(G->rt, as_str(outer), &b);
    else if (jstr_len(in) && jstr_at(in, 0) >= 'A' && jstr_at(in, 0) <= 'Z')
        jstr_to_buf(G->rt, in, &b);
    put_path(G, t, &b, 0);
    JSValue r = b.n ? vcell(jstr_utf8(G->rt, buf_str(&b))) : 0;
    buf_free(&b);
    return r;
}

/**
 * Compile `n->a = n->b` where the target is a local variable that lives in a register.
 * @param G (Gen*)
 * @param n (Node*)
 * @param v (Var*)
 * @param dst (int)
 * @return (int)
 */
static int assign_reg(Gen* G, Node* n, Var* v, int dst) {
    if (anon_fn(n->b))
        ex_named(G, n->b, v->name, -1, v->reg);
    else if (writes_last(n->b))
        ex(G, n->b, v->reg);
    else {
        u32 save = G->top;
        move(G, v->reg, ex(G, n->b, -1));
        G->top = save;
    }
    if (dst < 0)
        return v->reg;
    move(G, dst, v->reg);
    return dst;
}

/**
 * Compile an assignment with `=`; infer is the name path the value may take.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @param infer (JSValue)
 * @return (int)
 */
static int assign_plain(Gen* G, Node* n, int dst, JSValue infer) {
    u32 save;
    if (n->a->type == N_ARRPAT || n->a->type == N_OBJPAT) {
        if (dst < 0)
            dst = tmp(G);
        save  = G->top;
        int v = ex(G, n->b, tmp(G));
        bind_from(G, n->a, v, false, n->b);
        move(G, dst, v);
        G->top = save;
        return dst;
    }
    Var* v = n->a->type == N_IDENT ? n->a->var : NULL;
    if (v && !(n->a->flags & NF_DYN) && !v->captured && !v->ext &&
        !(v->vflags & (VF_CONST | VF_TDZ)) && v->kind != VK_IMPORT)
        return assign_reg(G, n, v, dst);
    bool keep = dst < 0;
    if (keep)
        dst = tmp(G);
    save     = G->top;
    Target t = target_prep(G, n->a, n->b, false);
    t.at     = n->end;
    int r;
    if ((n->a->type != N_IDENT && anon_fn(n->b)) ||
        (n->b->type == N_ASSIGN && n->b->op == TK_ASSIGN))
        G->infer = member_path(G, n->a, infer);
    if (n->a->type == N_IDENT && anon_fn(n->b) && !(n->a->flags & NF_PAREN))
        ex_named(G, n->b, n->a->val, -1, r = tmp(G));
    else
        r = ex(G, n->b, keep ? dst : -1);
    target_put(G, &t, r, false);
    move(G, dst, r);
    G->top = save;
    return dst;
}

/**
 * Compile an assignment, compound and logical ones included.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @return (int)
 */
static int ex_assign(Gen* G, Node* n, int dst) {
    JSValue infer = G->infer;
    G->infer      = 0;
    if (n->op == TK_ASSIGN)
        return assign_plain(G, n, dst, infer);
    bool own = dst < 0;
    if (own)
        dst = tmp(G);
    u32 save = G->top;
    int cur  = own ? dst : tmp(G);
    Target t = target_prep(G, n->a, n->b, true);
    t.at     = n->end;
    target_get(G, &t, cur);
    if (n->op >= TK_ANDAND_A) {
        Lbl end = LBL;
        jmp_r(G,
              n->op == TK_ANDAND_A ? OP_JF
              : n->op == TK_OROR_A ? OP_JT
                                   : OP_JNNULLISH,
              cur, &end);
        if (n->a->type == N_IDENT && anon_fn(n->b))
            ex_named(G, n->b, n->a->val, -1, cur);
        else {
            if (n->a->type != N_IDENT && anon_fn(n->b))
                G->infer = member_path(G, n->a, infer);
            ex(G, n->b, cur);
        }
        target_put(G, &t, cur, false);
        place(G, &end);
    } else {
        int bin = 0;
        for (size_t i = 0; i < ARRAY_LEN(assign_ops); i++)
            if (assign_ops[i].tok == n->op)
                bin = assign_ops[i].bin;
        emit_binary(G, bin, cur, cur, n->b, n->end);
        target_put(G, &t, cur, false);
    }
    move(G, dst, cur);
    G->top = save;
    return dst;
}

/**
 * Compile ++ or --; `unused` when nobody needs the old value.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @param unused (bool)
 * @return (int)
 */
static int ex_update(Gen* G, Node* n, int dst, bool unused) {
    Op o        = n->op == TK_INC ? OP_INC : OP_DEC;
    Var* v      = n->a->type == N_IDENT ? n->a->var : NULL;
    bool prefix = n->flags & NF_PREFIX || unused;
    if (v && !(n->a->flags & NF_DYN) && !v->captured && !v->ext &&
        !(v->vflags & (VF_CONST | VF_TDZ))) {
        pos(G, n->end);
        if (prefix) {
            op2(G, o, 0, (u32)v->reg, (u32)v->reg);
            if (dst >= 0)
                move(G, dst, v->reg);
            return dst >= 0 ? dst : v->reg;
        }
        dst = want(G, dst);
        if (dst == v->reg) {
            int t = tmp(G);
            op2(G, OP_TONUMERIC, 0, (u32)t, (u32)v->reg);
            op2(G, o, 0, (u32)v->reg, (u32)t);
            move(G, dst, t);
            G->top--;
            return dst;
        }
        op2(G, OP_TONUMERIC, 0, (u32)dst, (u32)v->reg);
        op2(G, o, 0, (u32)v->reg, (u32)dst);
        return dst;
    }
    dst      = want(G, dst);
    u32 save = G->top;
    Target t = target_prep(G, n->a, NULL, true);
    t.at     = n->end;
    int cur  = tmp(G);
    target_get(G, &t, cur);
    pos(G, n->end);
    if (prefix) {
        op2(G, o, 0, (u32)cur, (u32)cur);
        target_put(G, &t, cur, false);
        move(G, dst, cur);
    } else {
        int old = tmp(G);
        op2(G, OP_TONUMERIC, 0, (u32)old, (u32)cur);
        op2(G, o, 0, (u32)cur, (u32)old);
        target_put(G, &t, cur, false);
        move(G, dst, old);
    }
    G->top = save;
    return dst;
}

/**
 * Whether a list contains a spread element.
 * @param l (Node*)
 * @return (bool)
 */
static bool has_spread(Node* l) {
    for (; l; l = l->next)
        if (l->type == N_SPREAD)
            return true;
    return false;
}

/**
 * Build an array in a register; `call` is the position to blame for arguments, else 0.
 * @param G (Gen*)
 * @param list (Node*)
 * @param arr (int)
 * @param call (u32)
 * @return (void)
 */
static void ex_array_into(Gen* G, Node* list, int arr, u32 call) {
    u32 n = 0;
    for (Node* e = list; e; e = e->next)
        n++;
    op2(G, OP_NEWARR, 0, (u32)arr, MIN(n, 65535));
    for (Node* e = list; e; e = e->next) {
        u32 save = G->top;
        if (e->type == N_HOLE)
            op1(G, OP_ARRHOLE, 0, (u32)arr);
        else if (e->type == N_SPREAD) {
            int r = ex(G, e->a, -1);
            pos(G, call ? call : e->a->pos);
            op2(G, OP_ARRSPREAD, call != 0, (u32)arr, (u32)r);
        } else
            op2(G, OP_ARRPUSH, 0, (u32)arr, (u32)ex(G, e, -1));
        G->top = save;
    }
}

/**
 * Compile a callee into register base and its `this` value into base + 1.
 * @param G (Gen*)
 * @param c (Node*)
 * @param base (int)
 * @return (void)
 */
static void callee(Gen* G, Node* c, int base) {
    switch (c->type) {
    case N_IDENT:
        load_ident(G, c, base, false, base + 1);
        return;
    case N_DOT:
        if (c->obj->type == N_SUPER) {
            ex(G, c, base);
            ex(G, c->obj->b, base + 1);
            return;
        }
        u32 at = here(G);
        ex(G, c->obj, base + 1);
        if (!(c->flags & NF_OPTIONAL) && here(G) == at + 3 && (G->bc.p[at] & 0xFF) == OP_MOVE &&
            c->name != ATM(length)) {
            u32 from = G->bc.p[at + 2];
            G->bc.n  = at;
            pos(G, c->pos);
            op_rrk(G, OP_GETMETH, (u32)base, from, ic(G, c->name));
            return;
        }
        if (c->flags & NF_OPTIONAL)
            jmp_r(G, OP_JNULLISH, base + 1, G->opt);
        pos(G, c->pos);
        op_rrk(G, c->name == ATM(length) ? OP_GETLEN : OP_GETMETH, (u32)base, (u32)base + 1,
               ic(G, c->name));
        return;
    case N_INDEX: {
        if (c->a->type == N_SUPER) {
            ex(G, c, base);
            ex(G, c->a->b, base + 1);
            return;
        }
        ex(G, c->a, base + 1);
        if (c->flags & NF_OPTIONAL)
            jmp_r(G, OP_JNULLISH, base + 1, G->opt);
        PropKey k = static_key(G, c->b);
        if (k && !key_is_index(k)) {
            pos(G, c->pos);
            op_rrk(G, OP_GETFIELD, (u32)base, (u32)base + 1, ic(G, k));
            return;
        }
        ex(G, c->b, base);
        pos(G, c->pos);
        op3(G, OP_GETELEM, 0, (u32)base, (u32)base + 1, (u32)base);
        return;
    }
    case N_PRIVDOT: {
        ex(G, c->a, base + 1);
        if (c->flags & NF_OPTIONAL)
            jmp_r(G, OP_JNULLISH, base + 1, G->opt);
        u32 save = G->top;
        int k    = ex(G, c->b, -1);
        pos(G, c->pos);
        op_priv(G, OP_GETPRIV, (u32)base, (u32)base + 1, (u32)k);
        G->top = save;
        return;
    }
    case N_OPTCHAIN: {
        Lbl *saved = G->opt, shrt = LBL, end = LBL;
        G->opt = &shrt;
        callee(G, c->a, base);
        G->opt = saved;
        jmp_to(G, &end);
        place(G, &shrt);
        loadv(G, base, JS_UNDEFINED);
        loadv(G, base + 1, JS_UNDEFINED);
        place(G, &end);
        return;
    }
    default:
        ex(G, c, base);
        loadv(G, base + 1, JS_UNDEFINED);
    }
}

/**
 * Record the positions of a call: its own, and that of the callee's last part at pc + 1.
 * @param G (Gen*)
 * @param n (Node*)
 * @return (void)
 */
static void call_pos(Gen* G, Node* n) {
    pos(G, n->pos);
    if (n->end != n->pos) {
        u32 off = n->pos, pc = here(G);
        pos_at(G, pc + 1, n->end);
        pos_at(G, pc + 2, off);
    }
}

/**
 * Compile arguments without spread into adjacent registers and return their number.
 * @param G (Gen*)
 * @param args (Node*)
 * @param base (int)
 * @return (u32)
 */
static u32 push_args(Gen* G, Node* args, int base) {
    u32 n = 0;
    UNUSED(base);
    for (Node* a = args; a; a = a->next, n++) {
        int r = tmp(G);
        ex(G, a, r);
    }
    return n;
}

/**
 * Compile a call, super() and direct eval included.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @return (int)
 */
static int ex_call(Gen* G, Node* n, int dst) {
    u32 save0 = G->top;
    if (dst < 0) {
        dst   = tmp(G);
        save0 = G->top;
    }
    int base = tmps(G, 2);
    if (n->a->type == N_SUPER) {
        Node* s = n->a;
        int fr  = ex(G, s->a, -1);
        op2(G, OP_SUPERCTOR, 0, (u32)base, (u32)fr);
        ex(G, s->b, base + 1);
        G->top   = (u32)base + 2;
        bool sp  = has_spread(n->b);
        u32 argc = 0;
        if (sp) {
            int arr = tmp(G);
            ex_array_into(G, n->b, arr, n->pos);
        } else
            argc = push_args(G, n->b, base);
        call_pos(G, n);
        if (sp)
            op2(G, OP_NEWSPREAD, 1, (u32)dst, (u32)base);
        else
            op3(G, OP_NEW, 1, (u32)dst, (u32)base, argc);
        int t = tmp(G);
        load_static(G, s->c, t, false);
        Lbl ok = LBL;
        jmp_r(G, OP_JEMPTY, t, &ok);
        u32 k = konst(G, CSTR_(G, "Super constructor may only be called once"));
        op2(G, OP_THROWERR, JS_REFERENCE_ERROR, k & 0xFFFF, k >> 16);
        place(G, &ok);
        store_static(G, s->c, dst, true);
        fr = ex(G, s->a, -1);
        op2(G, OP_RUNFIELDS, 0, (u32)dst, (u32)fr);
        G->top = save0;
        return dst;
    }
    callee(G, n->a, base);
    if (n->flags & NF_OPTIONAL)
        jmp_r(G, OP_JNULLISH, base, G->opt);
    bool sp  = has_spread(n->b);
    u32 argc = 0;
    if (sp) {
        int arr = tmp(G);
        ex_array_into(G, n->b, arr, n->pos);
    } else
        argc = push_args(G, n->b, base);
    call_pos(G, n);
    if (n->flags & NF_STAR) {
        u32 k = konst(G, scope_info(G, G->scope) ? vcell(scope_info(G, G->scope)) : JS_NULL);
        if (sp) {
            op4(G, OP_EVALSPREAD, k >> 16, (u32)dst, (u32)base, (u32)env_reg(G), k & 0xFFFF);
        } else {
            op4(G, OP_EVAL, k >> 16, (u32)dst, (u32)base, argc, (u32)env_reg(G));
            u(G, k & 0xFFFF);
        }
    } else if (sp)
        op2(G, OP_CALLSPREAD, 0, (u32)dst, (u32)base);
    else
        op3(G, OP_CALL, 0, (u32)dst, (u32)base, argc);
    G->top = save0;
    return dst;
}

/**
 * Compile a `new` expression.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @return (int)
 */
static int ex_new(Gen* G, Node* n, int dst) {
    if (dst < 0)
        dst = tmp(G);
    u32 save = G->top;
    int base = tmps(G, 2);
    ex(G, n->a, base);
    bool sp  = has_spread(n->b);
    u32 argc = 0;
    if (sp) {
        int arr = tmp(G);
        ex_array_into(G, n->b, arr, n->pos);
    } else
        argc = push_args(G, n->b, base);
    pos(G, n->pos);
    if (sp)
        op2(G, OP_NEWSPREAD, 0, (u32)dst, (u32)base);
    else
        op3(G, OP_NEW, 0, (u32)dst, (u32)base, argc);
    G->top = save;
    return dst;
}

/**
 * Compile an object literal.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @return (int)
 */
static int ex_object(Gen* G, Node* n, int dst) {
    dst     = want(G, dst);
    u32 cnt = 0;
    for (Node* p = n->a; p; p = p->next)
        cnt++;
    op2(G, OP_NEWOBJ, 0, (u32)dst, MIN(cnt, 64));
    for (Node* p = n->a; p; p = p->next) {
        u32 save = G->top;
        if (p->type == N_SPREAD) {
            int s = ex(G, p->a, -1);
            pos(G, p->pos);
            op4(G, OP_COPYPROPS, 0, (u32)dst, (u32)s, 0, 0);
            G->top = save;
            continue;
        }
        PropKey k = p->flags & NF_COMPUTED ? 0 : jstr_to_key(G->rt, as_str(p->a->val));
        if (p->flags & NF_STAR) {
            op2(G, OP_SETPROTO, 0, (u32)dst, (u32)ex(G, p->b, -1));
            G->top = save;
            continue;
        }
        int kr = -1;
        if (!k) {
            kr = tmp(G);
            ex(G, p->a, kr);
            op3(G, OP_TOKEY, 0, (u32)kr, (u32)kr, NOREG);
        } else if (key_is_index(k) || p->op) {
            kr = tmp(G);
            load_key(G, kr, k);
        }
        if (p->op) {
            int f = tmp(G);
            closure(G, p->b->fn, k ? key_to_value(G->rt, k) : ATM(empty), f);
            op3(G, OP_METHOD,
                MD_ENUM | MD_NAME |
                    (p->op == MD_GETTER   ? MD_GET
                     : p->op == MD_SETTER ? MD_SET
                                          : 0),
                (u32)dst, (u32)kr, (u32)f);
        } else {
            int v;
            if (anon_fn(p->b))
                ex_named(G, p->b, k ? key_to_value(G->rt, k) : 0, k ? -1 : kr, v = tmp(G));
            else
                v = ex(G, p->b, -1);
            pos(G, p->pos);
            if (kr >= 0)
                op3(G, OP_INITELEM, 0, (u32)dst, (u32)kr, (u32)v);
            else
                op_rrk(G, OP_INITFIELD, (u32)dst, (u32)v, ic(G, k));
        }
        G->top = save;
    }
    return dst;
}

/**
 * Compile a template literal to string additions.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @return (int)
 */
static int ex_template(Gen* G, Node* n, int dst) {
    dst      = want(G, dst);
    u32 save = G->top, parts = 0;
    for (Node* q = n->a; q; q = q->next)
        if (q->type != N_STR || jstr_len(as_str(q->val)))
            add_part(G, q, save, &parts, STR_PIECE, n->pos);
    if (!parts)
        loadk(G, dst, ATM(empty));
    else
        op3(G, OP_JOIN, 0, (u32)dst, save, parts);
    G->top = save;
    return dst;
}

/**
 * Compile a tagged template; its strings object is cached beside its constant.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @return (int)
 */
static int ex_tagged(Gen* G, Node* n, int dst) {
    dst      = want(G, dst);
    u32 save = G->top;
    int base = tmps(G, 3);
    callee(G, n->a, base);
    JList cooked = {0}, raw = {0};
    u32 argc = 1;
    Node* q  = n->b->a;
    while (q) {
        jlist_push_rt(G->rt, &cooked, q->val);
        jlist_push_rt(G->rt, &raw, q->next->val);
        q = q->next->next;
        if (!q)
            break;
        int r = tmp(G);
        ex(G, q, r);
        argc++;
        q = q->next;
    }
    ValArray* a = valarray_new(G->rt, cooked.n * 2);
    for (u32 i = 0; i < cooked.n; i++) {
        a->v[i]            = cooked.a->v[i];
        a->v[i + cooked.n] = raw.a->v[i];
    }
    vec_push(&G->consts, vcell(a));
    vec_push(&G->consts, JS_EMPTY);
    op_rk(G, OP_TEMPLATE, (u32)base + 2, (u32)G->consts.n - 2);
    call_pos(G, n);
    op3(G, OP_CALL, 0, (u32)dst, (u32)base, argc);
    G->top = save;
    return dst;
}

/**
 * Leave through finally blocks after a yield was resumed with "return".
 * @param G (Gen*)
 * @param val (int)
 * @return (void)
 */
static void ex_yield_return(Gen* G, int val) { do_return(G, val); }

/**
 * Compile yield and yield*.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @return (int)
 */
static int ex_yield(Gen* G, Node* n, int dst) {
    dst        = want(G, dst);
    u32 save   = G->top;
    bool async = G->f->fflags & FN_ASYNC;
    if (!(n->flags & NF_STAR)) {
        int v = tmp(G);
        if (n->a)
            ex(G, n->a, v);
        else
            loadv(G, v, JS_UNDEFINED);
        pos(G, n->pos);
        if (async)
            op2(G, OP_AWAIT, 0, (u32)v, (u32)v);
        Lbl ret = LBL, next = LBL;
        u32 at = op(G, OP_YIELD, 0);
        u(G, (u32)v);
        u(G, (u32)v);
        lbl_ref(G, &ret, at);
        jmp_to(G, &next);
        place(G, &ret);
        ex_yield_return(G, v);
        place(G, &next);
        move(G, dst, v);
        G->top = save;
        return dst;
    }
    int base = tmps(G, 6), recv = base + 2, mode = base + 3, res = base + 4, t = base + 5;
    ex(G, n->a, res);
    pos(G, n->pos);
    op2(G, OP_GETITER, async, (u32)base, (u32)res);
    loadv(G, recv, JS_UNDEFINED);
    op2(G, OP_LOADI, 0, (u32)mode, RESUME_NEXT);
    Lbl done = LBL, ret = LBL, isret = LBL, end = LBL;
    u32 top = here(G);
    op(G, OP_LOOP, 0);
    op4(G, OP_YSTARCALL, async, (u32)res, (u32)base, (u32)recv, (u32)mode);
    {
        u32 at = op(G, OP_JSEQI, 0);
        u(G, (u32)mode);
        u(G, 3);
        lbl_ref(G, &ret, at);
    }
    if (async) {
        op2(G, OP_AWAIT, 0, (u32)res, (u32)res);
        Lbl ok = LBL;
        {
            u32 at = op(G, OP_JSNEI, 0);
            u(G, (u32)mode);
            u(G, 4);
            lbl_ref(G, &ok, at);
        }
        op1(G, OP_CHECKOBJ, 0, (u32)res);
        u32 k = konst(G, CSTR_(G, "The iterator does not provide a 'throw' method"));
        op2(G, OP_THROWERR, JS_TYPE_ERROR, k & 0xFFFF, k >> 16);
        place(G, &ok);
    }
    op2(G, OP_ITERDONE, 0, (u32)t, (u32)res);
    jmp_r(G, OP_JT, t, &done);
    op3(G, OP_YIELDSTAR, 0, (u32)recv, (u32)mode, (u32)res);
    jmp_back(G, top);
    place(G, &done);
    op_rrk(G, OP_GETFIELD, (u32)res, (u32)res, ic(G, ATM(value)));
    {
        u32 at = op(G, OP_JSEQI, 0);
        u(G, (u32)mode);
        u(G, RESUME_RETURN);
        lbl_ref(G, &isret, at);
    }
    move(G, dst, res);
    jmp_to(G, &end);
    place(G, &ret);
    move(G, res, recv);
    if (async)
        op2(G, OP_AWAIT, 0, (u32)res, (u32)res);
    place(G, &isret);
    do_return(G, res);
    place(G, &end);
    G->top = save;
    return dst;
}

/**
 * Compile a property read, also from super, of a private name or in an optional chain.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @return (int)
 */
static int ex_member(Gen* G, Node* n, int dst) {
    Node* obj = n->type == N_DOT ? n->obj : n->a;
    bool own  = dst < 0;
    if (own)
        dst = tmp(G);
    u32 save = G->top;
    if (obj->type == N_SUPER) {
        int th = ex(G, obj->b, -1), k = tmp(G);
        if (n->type == N_DOT)
            loadk(G, k, n->name);
        else
            ex(G, n->b, k);
        int home = tmp(G);
        op2(G, OP_SUPERBASE, 0, (u32)home, (u32)ex(G, obj->a, -1));
        pos(G, n->pos);
        op4(G, OP_GETSUPER, 0, (u32)dst, (u32)home, (u32)k, (u32)th);
        G->top = save;
        return dst;
    }
    int o = n->type == N_DOT ? (own && obj->type != N_IDENT ? ex(G, obj, dst) : ex(G, obj, -1))
                             : ex_stable(G, obj, n->b, false);
    if (n->flags & NF_OPTIONAL)
        jmp_r(G, OP_JNULLISH, o, G->opt);
    if (n->type == N_DOT) {
        pos(G, n->pos);
        op_rrk(G, n->name == ATM(length) ? OP_GETLEN : OP_GETFIELD, (u32)dst, (u32)o,
               ic(G, n->name));
    } else if (n->type == N_PRIVDOT) {
        int k = ex(G, n->b, -1);
        pos(G, n->pos);
        op_priv(G, OP_GETPRIV, (u32)dst, (u32)o, (u32)k);
    } else {
        PropKey k = static_key(G, n->b);
        if (k && !key_is_index(k)) {
            pos(G, n->pos);
            op_rrk(G, k == ATM(length) ? OP_GETLEN : OP_GETFIELD, (u32)dst, (u32)o, ic(G, k));
        } else {
            int r = ex(G, n->b, -1);
            pos(G, n->pos);
            op3(G, OP_GETELEM, 0, (u32)dst, (u32)o, (u32)r);
        }
    }
    G->top = save;
    return dst;
}

/**
 * Compile `delete a`; `at` is the position for errors.
 * @param G (Gen*)
 * @param a (Node*)
 * @param dst (int)
 * @param at (u32)
 * @return (int)
 */
static int ex_delete(Gen* G, Node* a, int dst, u32 at) {
    dst      = want(G, dst);
    u32 save = G->top;
    if (a->type == N_OPTCHAIN) {
        Lbl *saved = G->opt, shrt = LBL, end = LBL;
        G->opt = &shrt;
        ex_delete(G, a->a, dst, at);
        G->opt = saved;
        jmp_to(G, &end);
        place(G, &shrt);
        loadv(G, dst, JS_TRUE);
        place(G, &end);
        return dst;
    }
    if (a->type == N_DOT || a->type == N_INDEX) {
        Node* obj = a->type == N_DOT ? a->obj : a->a;
        if (obj->type == N_SUPER) {
            ex(G, obj->b, tmp(G));
            if (a->type == N_INDEX)
                ex(G, a->b, tmp(G));
            u32 k = konst(G, CSTR_(G, "Unsupported reference to 'super'"));
            pos(G, a->pos);
            op2(G, OP_THROWERR, JS_REFERENCE_ERROR, k & 0xFFFF, k >> 16);
        } else {
            int o = a->type == N_DOT ? ex(G, obj, -1) : ex_stable(G, obj, a->b, false), k;
            if (a->flags & NF_OPTIONAL)
                jmp_r(G, OP_JNULLISH, o, G->opt);
            if (a->type == N_DOT)
                loadk(G, k = tmp(G), a->name);
            else
                k = ex(G, a->b, -1);
            pos(G, at);
            op3(G, OP_DELELEM, 0, (u32)dst, (u32)o, (u32)k);
        }
    } else if (a->type == N_IDENT && a->val != ATM(this_) && a->val != ATM(new_target)) {
        DynList ds = {0};
        if (a->flags & NF_DYN)
            dyn_scopes(G, a->var, &ds);
        Lbl done = LBL;
        for (size_t i = 0; i < ds.n; i++) {
            Lbl next = LBL;
            int r = tmp(G), k = tmp(G);
            dynlook(G, &ds.p[i], r, a->val);
            jmp_r(G, OP_JUNDEF, r, &next);
            loadk(G, k, a->val);
            op3(G, OP_DELELEM, 0, (u32)dst, (u32)r, (u32)k);
            jmp_to(G, &done);
            place(G, &next);
        }
        vec_free(&ds);
        if (a->var)
            loadv(G, dst, JS_FALSE);
        else
            op_rk(G, OP_DELGLOBAL, (u32)dst, konst(G, a->val));
        place(G, &done);
    } else {
        ex(G, a, -1);
        loadv(G, dst, JS_TRUE);
    }
    G->top = save;
    return dst;
}

/**
 * Compile a unary operator.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @return (int)
 */
static int ex_unary(Gen* G, Node* n, int dst) {
    if (n->op == KW(delete_))
        return ex_delete(G, n->a, dst, n->pos);
    dst      = want(G, dst);
    u32 save = G->top;
    if (n->op == KW(typeof_) && n->a->type == N_IDENT) {
        int r = tmp(G);
        pos(G, n->pos);
        load_ident(G, n->a, r, true, -1);
        op2(G, OP_TYPEOF, 0, (u32)dst, (u32)r);
        G->top = save;
        return dst;
    }
    int r = ex(G, n->a, -1);
    pos(G, n->pos);
    switch (n->op) {
    case TK_NOT:
        op2(G, OP_NOT, 0, (u32)dst, (u32)r);
        break;
    case TK_BNOT:
        op2(G, OP_BNOT, 0, (u32)dst, (u32)r);
        break;
    case TK_ADD:
        op2(G, OP_PLUS, 0, (u32)dst, (u32)r);
        break;
    case TK_SUB:
        op2(G, OP_NEG, 0, (u32)dst, (u32)r);
        break;
    case KW(typeof_):
        op2(G, OP_TYPEOF, 0, (u32)dst, (u32)r);
        break;
    default:
        loadv(G, dst, JS_UNDEFINED);
    }
    G->top = save;
    return dst;
}

/**
 * Compile an expression for its side effects only.
 * @param G (Gen*)
 * @param n (Node*)
 * @return (void)
 */
static void ex_void(Gen* G, Node* n) {
    u32 save = G->top;
    if (n->type == N_UPDATE)
        ex_update(G, n, -1, true);
    else if (n->type == N_SEQ)
        for (Node* e = n->a; e; e = e->next)
            ex_void(G, e);
    else
        ex(G, n, -1);
    G->top = save;
}

/**
 * Compile an expression into dst, or anywhere if negative; returns the register it is in.
 * @param G (Gen*)
 * @param n (Node*)
 * @param dst (int)
 * @return (int)
 */
static int ex(Gen* G, Node* n, int dst) {
    deep(G);
    switch (n->type) {
    case N_NUM:
        dst = want(G, dst);
        load_num(G, dst, n->num);
        return dst;
    case N_STR:
    case N_BIGINT:
        dst = want(G, dst);
        loadk(G, dst, n->val);
        return dst;
    case N_NULL:
        dst = want(G, dst);
        loadv(G, dst, JS_NULL);
        return dst;
    case N_TRUE:
        dst = want(G, dst);
        loadv(G, dst, JS_TRUE);
        return dst;
    case N_FALSE:
        dst = want(G, dst);
        loadv(G, dst, JS_FALSE);
        return dst;
    case N_IDENT:
        return load_ident(G, n, dst, false, -1);
    case N_TEMPLATE:
        return ex_template(G, n, dst);
    case N_TAGGED:
        return ex_tagged(G, n, dst);
    case N_REGEX:
        dst = want(G, dst);
        vec_push(&G->consts, JS_EMPTY);
        vec_push(&G->consts, n->a->val);
        vec_push(&G->consts, n->b->val);
        pos(G, n->pos);
        op_rk(G, OP_REGEXP, (u32)dst, (u32)G->consts.n - 3);
        return dst;
    case N_ARRAY: {
        if (dst < 0) {
            dst = tmp(G);
            ex_array_into(G, n->a, dst, 0);
            return dst;
        }
        int t = tmp(G);
        ex_array_into(G, n->a, t, 0);
        move(G, dst, t);
        G->top--;
        return dst;
    }
    case N_OBJECT: {
        if (dst < 0)
            return ex_object(G, n, -1);
        int t = tmp(G);
        ex_object(G, n, t);
        move(G, dst, t);
        G->top--;
        return dst;
    }
    case N_FUNC:
        dst = want(G, dst);
        closure(G, n->fn, n->fn->name ? n->fn->name : ATM(empty), dst);
        return dst;
    case N_CLASS:
        dst = want(G, dst);
        return ex_class(G, n, n->cls->name ? n->cls->name : ATM(empty), -1, dst);
    case N_UNARY:
        return ex_unary(G, n, dst);
    case N_UPDATE:
        return ex_update(G, n, dst, false);
    case N_BINARY:
        return ex_binary(G, n, dst);
    case N_PRIVIN: {
        dst      = want(G, dst);
        u32 save = G->top;
        int k = ex(G, n->a, -1), o = ex(G, n->b, -1);
        pos(G, n->pos);
        op3(G, OP_PRIVIN, 0, (u32)dst, (u32)o, (u32)k);
        G->top = save;
        return dst;
    }
    case N_LOGICAL: {
        int t    = dst < 0 || dst_is_var(G, dst) ? tmp(G) : dst;
        u32 save = G->top;
        Lbl end  = LBL;
        ex(G, n->a, t);
        jmp_r(G, n->op == TK_ANDAND ? OP_JF : n->op == TK_OROR ? OP_JT : OP_JNNULLISH, t, &end);
        ex(G, n->b, t);
        place(G, &end);
        G->top = save;
        if (dst >= 0 && t != dst) {
            move(G, dst, t);
            G->top--;
            return dst;
        }
        return t;
    }
    case N_COND: {
        int t    = dst < 0 || dst_is_var(G, dst) ? tmp(G) : dst;
        u32 save = G->top;
        Lbl no = LBL, end = LBL;
        jump_if(G, n->a, &no, false);
        ex(G, n->b, t);
        jmp_to(G, &end);
        place(G, &no);
        ex(G, n->c, t);
        place(G, &end);
        G->top = save;
        if (dst >= 0 && t != dst) {
            move(G, dst, t);
            G->top--;
            return dst;
        }
        return t;
    }
    case N_ASSIGN:
        return ex_assign(G, n, dst);
    case N_CALL:
        return ex_call(G, n, dst);
    case N_NEW:
        return ex_new(G, n, dst);
    case N_DOT:
    case N_INDEX:
    case N_PRIVDOT:
        return ex_member(G, n, dst);
    case N_OPTCHAIN: {
        int t      = dst < 0 || dst_is_var(G, dst) ? tmp(G) : dst;
        Lbl *saved = G->opt, shrt = LBL, end = LBL;
        G->opt = &shrt;
        ex(G, n->a, t);
        G->opt = saved;
        jmp_to(G, &end);
        place(G, &shrt);
        loadv(G, t, JS_UNDEFINED);
        place(G, &end);
        if (dst >= 0 && t != dst) {
            move(G, dst, t);
            G->top--;
            return dst;
        }
        return t;
    }
    case N_SEQ: {
        Node* e = n->a;
        for (; e->next; e = e->next)
            ex_void(G, e);
        return ex(G, e, dst);
    }
    case N_YIELD:
        return ex_yield(G, n, dst);
    case N_AWAIT: {
        dst      = want(G, dst);
        u32 save = G->top;
        int r    = ex(G, n->a, -1);
        pos(G, n->pos);
        op2(G, OP_AWAIT, 0, (u32)dst, (u32)r);
        G->top = save;
        return dst;
    }
    case N_IMPORTCALL: {
        dst      = want(G, dst);
        u32 save = G->top;
        int s = tmp(G), o = tmp(G);
        ex(G, n->a, s);
        if (n->b)
            ex(G, n->b, o);
        else
            loadv(G, o, JS_UNDEFINED);
        pos(G, n->pos);
        op3(G, OP_IMPORT, 0, (u32)dst, (u32)s, (u32)o);
        G->top = save;
        return dst;
    }
    case N_IMPORTMETA:
        dst = want(G, dst);
        op1(G, OP_IMPORTMETA, 0, (u32)dst);
        return dst;
    default:
        panic("compile: unexpected expression node %d", n->type);
    }
}

/**
 * Jump to l when the comparison n is `when`, in one instruction; false when n is no comparison.
 * @param G (Gen*)
 * @param n (Node*)
 * @param l (Lbl*)
 * @param when (bool)
 * @return (bool)
 */
static bool jump_if_compared(Gen* G, Node* n, Lbl* l, bool when) {
    static const struct {
        u8 tok, yes, no, yes_i, no_i;
    } t[] = {
        {TK_LT, OP_JLT, OP_JNLT, OP_JLTI, OP_JNLTI},
        {TK_LE, OP_JLE, OP_JNLE, OP_JLEI, OP_JNLEI},
        {TK_GT, OP_JGT, OP_JNGT, OP_JGTI, OP_JNGTI},
        {TK_GE, OP_JGE, OP_JNGE, OP_JGEI, OP_JNGEI},
        {TK_EQ, OP_JEQ, OP_JNE, 0, 0},
        {TK_NE, OP_JNE, OP_JEQ, 0, 0},
        {TK_SEQ, OP_JSEQ, OP_JSNE, OP_JSEQI, OP_JSNEI},
        {TK_SNE, OP_JSNE, OP_JSEQ, OP_JSNEI, OP_JSEQI},
    };

    size_t i = 0;
    while (i < ARRAY_LEN(t) && t[i].tok != n->op)
        i++;
    if (i == ARRAY_LEN(t))
        return false;
    i32 imm;
    u32 save      = G->top;
    int a         = ex_stable(G, n->a, n->b, false);
    bool constant = n->b->type == N_NULL || n->b->type == N_TRUE || n->b->type == N_FALSE;
    if (t[i].yes_i && small_int(n->b, &imm)) {
        pos(G, n->pos);
        u32 at = op(G, when ? t[i].yes_i : t[i].no_i, 0);
        u(G, (u32)a);
        u(G, (u16)imm);
        lbl_ref(G, l, at);
    } else if (constant && (n->op == TK_SEQ || n->op == TK_SNE)) {
        pos(G, n->pos);
        u32 at = op(G, (n->op == TK_SEQ) == when ? OP_JSEQV : OP_JSNEV, 0);
        u(G, (u32)a);
        u(G, n->b->type == N_NULL ? JS_NULL : n->b->type == N_TRUE ? JS_TRUE : JS_FALSE);
        lbl_ref(G, l, at);
    } else {
        int b = ex(G, n->b, -1);
        pos(G, n->pos);
        jmp_rr(G, when ? t[i].yes : t[i].no, a, b, l);
    }
    G->top = save;
    return true;
}

/**
 * Jump to l when the condition n is `when`, fusing comparisons with the jump.
 * @param G (Gen*)
 * @param n (Node*)
 * @param l (Lbl*)
 * @param when (bool)
 * @return (void)
 */
static void jump_if(Gen* G, Node* n, Lbl* l, bool when) {
    deep(G);
    u32 save = G->top;
    if (n->type == N_UNARY && n->op == TK_NOT) {
        jump_if(G, n->a, l, !when);
        return;
    }
    if (n->type == N_TRUE || n->type == N_FALSE) {
        if ((n->type == N_TRUE) == when)
            jmp_to(G, l);
        return;
    }
    if (n->type == N_LOGICAL && n->op != TK_QQ) {
        if ((n->op == TK_ANDAND) != when) {
            jump_if(G, n->a, l, when);
            jump_if(G, n->b, l, when);
        } else {
            Lbl skip = LBL;
            jump_if(G, n->a, &skip, !when);
            jump_if(G, n->b, l, when);
            place(G, &skip);
        }
        return;
    }
    if (n->type == N_BINARY && jump_if_compared(G, n, l, when))
        return;
    int r = ex(G, n, -1);
    jmp_r(G, when ? OP_JT : OP_JF, r, l);
    G->top = save;
}

/**
 * Create the code object of a class: its constructor, or an implicit one without source.
 * @param G (Gen*)
 * @param n (Node*)
 * @param name (JSValue)
 * @param infer (JSValue)
 * @return (FnCode*)
 */
static FnCode* class_code(Gen* G, Node* n, JSValue name, JSValue infer) {
    ClassNode* c = n->cls;
    FnCode* cc;
    u32 fields = c->inst && !n->a ? FN_INIT_FIELDS : 0;
    G->infer   = c->ctor ? infer : 0;
    if (c->ctor) {
        c->ctor->fn->fflags |= fields;
        cc = function_code(G, c->ctor->fn, name);
    } else {
        cc         = gc_alloc(G->rt, sizeof(FnCode), T_CODE);
        cc->fflags = FN_METHOD | FN_CLASS_CTOR | FN_DEFAULT_CTOR | (n->a ? FN_DERIVED : 0) | fields;
        cc->strict = cc->simple_params = true;
        cc->name                       = name;
        cc->inferred                   = jstr_len(as_str(name)) ? 0 : infer;
        cc->script                     = G->P->script;
        cc->outer                      = scope_info(G, G->scope);
    }
    cc->src_start = n->pos;
    cc->src_end   = n->end;
    return cc;
}

/**
 * Compile a method or accessor of a class, or the computed key of a field.
 * The constructor is in register base, the prototype in base + 1.
 * @param G (Gen*)
 * @param m (Node*)
 * @param base (int)
 * @return (void)
 */
static void class_member(Gen* G, Node* m, int base) {
    u32 save  = G->top;
    int home  = m->flags & NF_STATIC ? base : base + 1;
    bool priv = m->flags & NF_CONST, computed = m->flags & NF_COMPUTED;
    if (m->op == 0) {
        if (computed) {
            int k = tmp(G);
            ex(G, m->a, k);
            op3(G, OP_TOKEY, 0, (u32)k, (u32)k, NOREG);
            init_var(G, m->c->var, k);
        }
        G->top = save;
        return;
    }
    int k         = tmp(G);
    JSValue fname = ATM(empty);
    if (computed) {
        ex(G, m->a, k);
        op3(G, OP_TOKEY, 0, (u32)k, (u32)k, NOREG);
    } else if (priv) {
        fname = m->a->val;
        load_var(G, m->a->var, false, k);
    } else {
        PropKey pk = jstr_to_key(G->rt, as_str(m->a->val));
        fname      = key_to_value(G->rt, pk);
        load_key(G, k, pk);
    }
    int f = tmp(G);
    closure(G, m->b->fn, fname, f);
    pos(G, m->pos);
    int acc = m->op == MD_GETTER ? MD_GET : m->op == MD_SETTER ? MD_SET : 0;
    if (priv) {
        op2(G, OP_SETHOME, 0, (u32)f, (u32)home);
        op2(G, OP_SETNAME, (u32)acc, (u32)f, (u32)k);
        if (m->flags & NF_STATIC)
            op4(G, OP_DEFPRIV,
                m->op == MD_GETTER   ? PV_GET
                : m->op == MD_SETTER ? PV_SET
                                     : PV_METHOD,
                (u32)base, (u32)k, (u32)f, 0xFFFF);
        else
            init_var(G, m->c->var, f);
    } else
        op3(G, OP_METHOD, MD_NAME | (u32)acc, (u32)home, (u32)k, (u32)f);
    G->top = save;
}

/**
 * Compile a class; name_reg holds a computed name or is negative.
 * @param G (Gen*)
 * @param n (Node*)
 * @param name (JSValue)
 * @param name_reg (int)
 * @param dst (int)
 * @return (int)
 */
static int ex_class(Gen* G, Node* n, JSValue name, int name_reg, int dst) {
    ClassNode* c = n->cls;
    u32 save     = G->top;
    Scope* outer = G->scope;
    enter_scope(G, c->scope);
    for (Var* v = c->scope->vars; v; v = v->next)
        if (v->kind == VK_PRIV) {
            int t = tmp(G);
            op_rk(G, OP_NEWPRIV, (u32)t, konst(G, v->name));
            init_var(G, v, t);
            G->top--;
        }
    int base = tmps(G, 3), proto = base + 1;
    JSValue infer = G->infer;
    G->infer      = 0;
    if (n->a)
        ex(G, n->a, base);
    else
        loadv(G, base, JS_EMPTY);
    if (name_reg >= 0)
        move(G, proto, name_reg);
    else
        loadv(G, proto, JS_EMPTY);
    FnCode* cc = class_code(G, n, name ? name : ATM(empty), infer);
    pos(G, n->pos);
    op_rrk(G, OP_NEWCLASS, (u32)base, (u32)env_reg(G), konst(G, vcell(cc)));
    for (Node* m = n->b; m; m = m->next)
        if (m->op != 255)
            class_member(G, m, base);
    if (c->name_var)
        init_var(G, c->name_var, base);
    if (c->inst) {
        int f = tmp(G);
        closure(G, c->inst, c->inst->name, f);
        op2(G, OP_SETHOME, 0, (u32)f, (u32)proto);
        op2(G, OP_SETFIELDS, 0, (u32)base, (u32)f);
        G->top--;
    }
    if (c->stat) {
        int b2 = tmps(G, 2);
        closure(G, c->stat, c->stat->name, b2);
        op2(G, OP_SETHOME, 0, (u32)b2, (u32)base);
        move(G, b2 + 1, base);
        op3(G, OP_CALL, 0, (u32)base + 2, (u32)b2, 0);
    }
    move(G, dst, base);
    leave_scope(G, outer);
    G->top = save;
    return dst;
}

/**
 * Compile the definition of one field or private method on an instance or class.
 * @param G (Gen*)
 * @param n (Node*)
 * @return (void)
 */
static void field_init(Gen* G, Node* n) {
    u32 save = G->top;
    int self = ex(G, n->a, -1);
    if (n->flags & NF_STAR) {
        int f = ex(G, n->b, -1), k = ex(G, n->c, -1);
        op4(G, OP_DEFPRIV,
            n->op == MD_GETTER   ? PV_GET
            : n->op == MD_SETTER ? PV_SET
                                 : PV_METHOD,
            (u32)self, (u32)k, (u32)f, 0xFFFF);
        G->top = save;
        return;
    }
    bool priv = n->flags & NF_CONST, computed = n->flags & NF_COMPUTED;
    int k = tmp(G), v = tmp(G);
    PropKey pk = 0;
    if (priv || computed)
        ex(G, n->c, k);
    else
        load_key(G, k, pk = jstr_to_key(G->rt, as_str(n->c->val)));
    if (!n->b)
        loadv(G, v, JS_UNDEFINED);
    else if (anon_fn(n->b))
        ex_named(G, n->b,
                 pk     ? key_to_value(G->rt, pk)
                 : priv ? n->c->val
                        : 0,
                 pk || priv ? -1 : k, v);
    else
        ex(G, n->b, v);
    pos(G, n->pos);
    if (priv)
        op4(G, OP_DEFPRIV, PV_FIELD, (u32)self, (u32)k, (u32)v, MIN(ic(G, 0), 0xFFFFu));
    else if (pk && !key_is_index(pk))
        op4(G, OP_DEFPRIV, PV_PUBLIC, (u32)self, (u32)k, (u32)v, MIN(ic(G, pk), 0xFFFFu));
    else
        op3(G, OP_INITELEM, 0, (u32)self, (u32)k, (u32)v);
    G->top = save;
}

/**
 * Reset the completion value of scripts and eval to undefined.
 * @param G (Gen*)
 * @return (void)
 */
static void cv_undef(Gen* G) {
    if (G->cv >= 0)
        loadv(G, G->cv, JS_UNDEFINED);
}

/**
 * Emit the dispatch at the end of a finally block.
 * @param G (Gen*)
 * @param c (Ctl*)
 * @return (void)
 */
static void finally_dispatch(Gen* G, Ctl* c) {
    Lbl next = LBL;
    {
        u32 at = op(G, OP_JSNEI, 0);
        u(G, (u32)c->base);
        u(G, 1);
        lbl_ref(G, &next, at);
    }
    op1(G, OP_THROW, 0, (u32)c->base + 1);
    place(G, &next);
    for (u32 i = 0; i < c->jumps.n; i++) {
        Lbl no = LBL;
        u32 at = op(G, OP_JSNEI, 0);
        u(G, (u32)c->base);
        u(G, i + 2);
        lbl_ref(G, &no, at);
        abrupt(G, c->jumps.p[i], c->base + 1);
        place(G, &no);
    }
    vec_free(&c->jumps);
}

typedef struct FinallyCtx {
    Ctl c;
    Lbl fin;
    u32 save;
} FinallyCtx;

/**
 * Open the region that a finally block protects.
 * @param G (Gen*)
 * @param x (FinallyCtx*)
 * @return (void)
 */
static void finally_begin(Gen* G, FinallyCtx* x) {
    x->save = G->top;
    x->fin  = (Lbl)LBL;
    x->c    = (Ctl){.base = tmps(G, 2), .handler = new_handler(G), .fin = &x->fin};
    loadv(G, x->c.base + 1, JS_UNDEFINED);
    ctl_push(G, &x->c, CT_FINALLY);
    region_open(G, &x->c);
}

/**
 * Close the protected region; what follows is the code of the finally block.
 * @param G (Gen*)
 * @param x (FinallyCtx*)
 * @return (void)
 */
static void finally_body(Gen* G, FinallyCtx* x) {
    region_close(G, &x->c);
    G->ctl = x->c.up;
    op2(G, OP_LOADI, 0, (u32)x->c.base, 0);
    jmp_to(G, &x->fin);
    G->handlers.p[x->c.handler] = here(G);
    op1(G, OP_CATCH, 0, (u32)x->c.base + 1);
    op2(G, OP_LOADI, 0, (u32)x->c.base, 1);
    place(G, &x->fin);
}

typedef struct UsingCtx {
    FinallyCtx f;
    int stack, saved;
    bool active;
} UsingCtx;

/**
 * Whether statements contain `using`: 0 none, 1 sync, 2 with `await using`.
 * @param l (Node*)
 * @return (u8)
 */
static u8 list_using(Node* l) {
    u8 r = 0;
    for (; l; l = l->next)
        if (l->type == N_VAR && l->flags & NF_STAR)
            r = MAX(r, l->flags & NF_AWAIT ? 2 : 1);
    return r;
}

/**
 * Start a block with `using` declarations; does nothing for kind 0.
 * @param G (Gen*)
 * @param u_ (UsingCtx*)
 * @param kind (u8)
 * @return (void)
 */
static void using_begin(Gen* G, UsingCtx* u_, u8 kind) {
    u_->active = kind;
    if (!kind)
        return;
    u_->stack = tmp(G);
    op2(G, OP_NEWARR, 0, (u32)u_->stack, 0);
    finally_begin(G, &u_->f);
    u_->saved      = G->using_stack;
    G->using_stack = u_->stack;
}

/**
 * Emit the disposal of all resources of a block with `using` declarations.
 * @param G (Gen*)
 * @param u_ (UsingCtx*)
 * @param kind (u8)
 * @return (void)
 */
static void using_end(Gen* G, UsingCtx* u_, u8 kind) {
    if (!u_->active)
        return;
    G->using_stack = u_->saved;
    finally_body(G, &u_->f);
    int base = u_->f.c.base, t = tmp(G);
    Lbl done = LBL;
    Ctl c    = {.handler = new_handler(G)};
    u32 top  = here(G);
    c.start  = top;
    u32 at   = op(G, OP_DISPOSESTEP, 0);
    u(G, (u32)t);
    u(G, (u32)u_->stack);
    lbl_ref(G, &done, at);
    if (kind == 2) {
        Lbl skip = LBL;
        jmp_r(G, OP_JEMPTY, t, &skip);
        op2(G, OP_AWAIT, 0, (u32)t, (u32)t);
        place(G, &skip);
    }
    jmp_back(G, top);
    region_close(G, &c);
    G->handlers.p[c.handler] = here(G);
    op1(G, OP_CATCH, 0, (u32)t);
    op3(G, OP_DISPOSEERR, 0, (u32)base, (u32)base + 1, (u32)t);
    jmp_back(G, top);
    place(G, &done);
    finally_dispatch(G, &u_->f.c);
    G->top = u_->f.save;
}

/**
 * Compile a block with its own scope.
 * @param G (Gen*)
 * @param s (Scope*)
 * @param list (Node*)
 * @return (void)
 */
static void block(Gen* G, Scope* s, Node* list) {
    u32 save     = G->top;
    Scope* outer = G->scope;
    enter_scope(G, s);
    hoist_functions(G, s);
    u8 uk       = list_using(list);
    UsingCtx uc = {0};
    using_begin(G, &uc, uk);
    stmts(G, list);
    using_end(G, &uc, uk);
    leave_scope(G, outer);
    G->top = save;
}

/**
 * Set in a pattern of a script-level let or const which names INITLEX initializes.
 * @param p (Node*)
 * @param lex (bool)
 * @return (void)
 */
static void mark_lex_leaf(Node* p, bool lex) {
    switch (p->type) {
    case N_IDENT:
        p->op = lex;
        break;
    case N_ARRPAT:
        for (Node* e = p->a; e; e = e->next)
            if (e->type != N_HOLE)
                mark_lex_leaf(e, lex);
        break;
    case N_OBJPAT:
        for (Node* e = p->a; e; e = e->next)
            mark_lex_leaf(e->type == N_REST ? e->a : e->b, lex);
        break;
    case N_DEFAULT:
    case N_REST:
        mark_lex_leaf(p->a, lex);
        break;
    default:
        break;
    }
}

/**
 * Compile a var, let, const or using declaration.
 * @param G (Gen*)
 * @param n (Node*)
 * @return (void)
 */
static void var_decl(Gen* G, Node* n) {
    bool lex = n->op != VK_VAR;
    for (Node* d = n->a; d; d = d->next) {
        u32 save = G->top;
        if (lex && is_global_scope(G->scope))
            mark_lex_leaf(d->a, true);
        if (!d->b) {
            if (lex) {
                int t = tmp(G);
                loadv(G, t, JS_UNDEFINED);
                bind_pattern(G, d->a, t, true);
            }
            G->top = save;
            continue;
        }
        Var* v      = d->a->type == N_IDENT ? d->a->var : NULL;
        bool direct = v && !v->captured && !v->ext && !(d->a->flags & NF_DYN) && v->reg >= 0 &&
                      !(n->flags & NF_STAR);
        int r;
        if (d->a->type == N_IDENT && !lex && d->a->flags & NF_DYN) {
            Target t = target_prep(G, d->a, d->b, false);
            if (anon_fn(d->b))
                ex_named(G, d->b, d->a->val, -1, r = tmp(G));
            else
                r = ex(G, d->b, -1);
            target_put(G, &t, r, true);
            G->top = save;
            continue;
        }
        if (direct && (anon_fn(d->b) || writes_last(d->b))) {
            if (anon_fn(d->b))
                ex_named(G, d->b, v->name, -1, v->reg);
            else
                ex(G, d->b, v->reg);
        } else {
            if (d->a->type == N_IDENT && anon_fn(d->b))
                ex_named(G, d->b, d->a->val, -1, r = tmp(G));
            else if (d->a->type == N_IDENT)
                r = ex(G, d->b, -1);
            else
                r = ex(G, d->b, tmp(G));
            if (n->flags & NF_STAR) {
                pos(G, d->pos);
                op2(G, OP_USING, (n->flags & NF_AWAIT) != 0, (u32)G->using_stack, (u32)r);
            }
            bind_from(G, d->a, r, true, d->b);
        }
        G->top = save;
    }
}

/**
 * Give the next loop iteration its own copy of the captured variables.
 * @param G (Gen*)
 * @param s (Scope*)
 * @return (void)
 */
static void copy_env(Gen* G, Scope* s) {
    if (s->needs_env)
        op1(G, OP_COPYENV, 0, (u32)s->env_reg);
}

/**
 * Compile a `for (;;)` loop with the test repeated at its end.
 * @param G (Gen*)
 * @param n (Node*)
 * @return (void)
 */
static void st_for(Gen* G, Node* n) {
    u32 save     = G->top;
    Scope* outer = G->scope;
    Node *test = n->c->a, *upd = n->c->b;
    Lbl brk = LBL, cont = LBL;
    Node* labels = G->pending_labels;
    u32 nl       = G->npending;
    enter_scope(G, n->scope);
    UsingCtx uc       = {0};
    u8 uk             = n->a && n->a->type == N_VAR ? (n->a->next = NULL, list_using(n->a)) : 0;
    G->pending_labels = NULL;
    G->npending       = 0;
    using_begin(G, &uc, uk);
    if (n->a) {
        if (n->a->type == N_VAR)
            var_decl(G, n->a);
        else
            ex_void(G, n->a);
    }
    copy_env(G, n->scope);
    G->pending_labels = labels;
    G->npending       = nl;
    Ctl c             = {.brk = &brk, .cont = &cont, .handler = -1};
    ctl_push(G, &c, CT_LOOP);
    if (test)
        jump_if(G, test, &brk, false);
    u32 top = here(G);
    op(G, OP_LOOP, 0);
    stmt(G, n->b);
    place(G, &cont);
    copy_env(G, n->scope);
    if (upd)
        ex_void(G, upd);
    if (test) {
        Lbl back = {.at = -1};
        jump_if(G, test, &back, true);
        for (size_t i = 0; i < back.refs.n; i += 2)
            patch(G, back.refs.p[i], back.refs.p[i + 1], top);
        vec_free(&back.refs);
    } else
        jmp_back(G, top);
    place(G, &brk);
    G->ctl = c.up;
    using_end(G, &uc, uk);
    leave_scope(G, outer);
    G->top = save;
}

/**
 * Compile for-in, for-of and for-await loops.
 * @param G (Gen*)
 * @param n (Node*)
 * @return (void)
 */
static void st_for_in_of(Gen* G, Node* n) {
    u32 save     = G->top;
    Scope* outer = G->scope;
    bool is_of = n->type == N_FOROF, async = n->flags & NF_AWAIT;
    Node* labels = G->pending_labels;
    u32 nl       = G->npending;
    int base     = tmps(G, 2);
    bool decl    = n->a->type == N_VAR;
    if (decl && n->a->a->b)
        var_decl(G, n->a);

    u32 s1 = G->top;
    enter_scope(G, n->scope);
    G->pending_labels = NULL;
    G->npending       = 0;
    int obj           = ex(G, n->b, -1);
    pos(G, expr_start(n->b));
    if (is_of)
        op2(G, OP_GETITER, async, (u32)base, (u32)obj);
    else
        op2(G, OP_FORIN, 0, (u32)base, (u32)obj);
    leave_scope(G, outer);
    n->scope->env_reg = -1;
    G->top            = s1;
    Lbl brk = LBL, cont = LBL;
    G->pending_labels = labels;
    G->npending       = nl;
    Ctl c = {.base = base, .brk = &brk, .cont = &cont, .handler = is_of ? new_handler(G) : -1};
    ctl_push(G, &c, !is_of ? CT_LOOP : async ? CT_ASYNC_ITER : CT_ITER);
    place(G, &cont);
    u32 top = here(G);
    op(G, OP_LOOP, 0);
    int v    = tmp(G);
    Lbl exit = LBL;
    pos(G, n->b->pos);
    if (async) {
        int t = tmp(G);
        op2(G, OP_ASYNCNEXT, 0, (u32)v, (u32)base);
        op2(G, OP_AWAIT, 0, (u32)v, (u32)v);
        op2(G, OP_ITERDONE, 0, (u32)t, (u32)v);
        jmp_r(G, OP_JT, t, &exit);
        op_rrk(G, OP_GETFIELD, (u32)v, (u32)v, ic(G, ATM(value)));
    } else {
        u32 at = op(G, is_of ? OP_FORNEXT : OP_FORINNEXT, 0);
        u(G, (u32)v);
        u(G, (u32)base);
        lbl_ref(G, &exit, at);
    }
    if (is_of)
        region_open(G, &c);
    enter_scope(G, n->scope);
    UsingCtx uc = {0};
    u8 uk       = decl ? (n->a->flags & NF_STAR ? (n->a->flags & NF_AWAIT ? 2 : 1) : 0) : 0;
    using_begin(G, &uc, uk);
    if (decl) {
        if (uk)
            op2(G, OP_USING, uk == 2, (u32)G->using_stack, (u32)v);
        bind_pattern(G, n->a->a->a, v, true);
    } else
        bind_pattern(G, n->a, v, false);
    stmt(G, n->c);
    using_end(G, &uc, uk);
    leave_scope(G, outer);
    if (is_of)
        region_close(G, &c);
    jmp_back(G, top);
    for (size_t i = 0; i < cont.refs.n; i += 2)
        patch(G, cont.refs.p[i], cont.refs.p[i + 1], top);
    vec_free(&cont.refs);
    if (is_of) {
        G->handlers.p[c.handler] = here(G);
        int e                    = tmp(G);
        op1(G, OP_CATCH, 0, (u32)e);
        if (async) {
            int t    = tmp(G);
            Lbl skip = LBL;
            Ctl r    = {.handler = new_handler(G)};
            r.start  = here(G);
            op2(G, OP_ITERRET, 1, (u32)t, (u32)base);
            jmp_r(G, OP_JEMPTY, t, &skip);
            op2(G, OP_AWAIT, 0, (u32)t, (u32)t);
            region_close(G, &r);
            jmp_to(G, &skip);
            G->handlers.p[r.handler] = here(G);
            op1(G, OP_CATCH, 0, (u32)t);
            place(G, &skip);
        } else
            op1(G, OP_ITERCLOSE, 1, (u32)base);
        op1(G, OP_THROW, 0, (u32)e);
    }
    place(G, &brk);
    place(G, &exit);
    G->ctl = c.up;
    G->top = save;
}

/**
 * Compile a try statement.
 * @param G (Gen*)
 * @param n (Node*)
 * @return (void)
 */
static void st_try(Gen* G, Node* n) {
    u32 save = G->top;
    FinallyCtx fx;
    if (n->c)
        finally_begin(G, &fx);
    if (n->b) {
        Ctl c = {.handler = new_handler(G)};
        ctl_push(G, &c, CT_LABEL);
        region_open(G, &c);
        stmt(G, n->a);
        region_close(G, &c);
        G->ctl  = c.up;
        Lbl end = LBL;
        jmp_to(G, &end);
        G->handlers.p[c.handler] = here(G);
        Node* cc                 = n->b;
        u32 s2                   = G->top;
        Scope* outer             = G->scope;
        int e                    = tmp(G);
        op1(G, OP_CATCH, 0, (u32)e);
        cv_undef(G);
        enter_scope(G, cc->scope);
        if (cc->a)
            bind_pattern(G, cc->a, e, true);
        stmt(G, cc->b);
        leave_scope(G, outer);
        G->top = s2;
        place(G, &end);
    } else
        stmt(G, n->a);
    if (n->c) {
        finally_body(G, &fx);
        int saved = -1;
        if (G->cv >= 0) {
            saved = tmp(G);
            move(G, saved, G->cv);
            loadv(G, G->cv, JS_UNDEFINED);
        }
        stmt(G, n->c);
        if (saved >= 0)
            move(G, G->cv, saved);
        finally_dispatch(G, &fx.c);
    }
    G->top = save;
}

/**
 * Compile a switch statement.
 * @param G (Gen*)
 * @param n (Node*)
 * @return (void)
 */
static void st_switch(Gen* G, Node* n) {
    u32 save          = G->top;
    Scope* outer      = G->scope;
    Node* labels      = G->pending_labels;
    u32 nl            = G->npending;
    int d             = tmp(G);
    G->pending_labels = NULL;
    G->npending       = 0;
    ex(G, n->a, d);
    enter_scope(G, n->scope);
    hoist_functions(G, n->scope);
    G->pending_labels = labels;
    G->npending       = nl;
    Lbl brk = LBL, dflt = LBL;
    Ctl c = {.brk = &brk, .handler = -1};
    ctl_push(G, &c, CT_SWITCH);
    u32 cnt          = 0;
    bool has_default = false;
    for (Node* k = n->b; k; k = k->next)
        cnt++;
    Lbl* ls = arena_array(&G->P->arena, Lbl, cnt + 1);
    u32 i   = 0;
    for (Node* k = n->b; k; k = k->next, i++) {
        ls[i] = (Lbl)LBL;
        if (!k->a) {
            has_default = true;
            continue;
        }
        u32 s2 = G->top;
        i32 imm;
        if (small_int(k->a, &imm)) {
            u32 at = op(G, OP_JSEQI, 0);
            u(G, (u32)d);
            u(G, (u16)imm);
            lbl_ref(G, &ls[i], at);
        } else
            jmp_rr(G, OP_JSEQ, d, ex(G, k->a, -1), &ls[i]);
        G->top = s2;
    }
    jmp_to(G, has_default ? &dflt : &brk);
    i = 0;
    for (Node* k = n->b; k; k = k->next, i++) {
        place(G, &ls[i]);
        if (!k->a)
            place(G, &dflt);
        stmts(G, k->b);
    }
    place(G, &brk);
    G->ctl = c.up;
    leave_scope(G, outer);
    G->top = save;
}

/**
 * Copy a block-level function to its var binding, as Annex B.3.3 asks.
 * @param G (Gen*)
 * @param n (Node*)
 * @return (void)
 */
static void annexb_hoist(Gen* G, Node* n) {
    Var* v     = n->hoist;
    u32 save   = G->top;
    Var* inner = scope_find(G->scope, n->fn->name);
    int t      = load_var(G, inner, false, -1);
    if (is_global_scope(v->scope))
        op_rk(G, OP_PUTGLOBAL, (u32)t, ic(G, v->name));
    else if (v->scope->kind == SC_EVAL && !v->scope->strict) {
        Node id = {.type = N_IDENT, .pos = n->pos, .flags = NF_DYN};
        id.val  = v->name;

        Scope* s = G->scope;
        G->scope = v->scope;
        for (ScopeInfo* si = G->P->outer; si; si = si->parent)
            for (u32 i = 0; i < si->n && !id.var; i++)
                if (si->v[i].name == id.val && si->v[i].kind != VK_CATCH) {
                    Var* x   = arena_new(&G->P->arena, Var);
                    i32 hops = 0;
                    for (ScopeInfo* q = G->P->outer; q != si; q = q->parent)
                        hops += q->has_env;
                    *x     = (Var){.name     = id.val,
                                   .kind     = si->v[i].kind,
                                   .ext      = true,
                                   .captured = true,
                                   .slot     = si->v[i].slot,
                                   .hops     = hops,
                                   .reg      = -1};
                    id.var = x;
                }
        bind_pattern(G, &id, t, false);
        G->scope = s;
    } else
        init_var(G, v, t);
    G->top = save;
}

/**
 * Compile a list of statements.
 * @param G (Gen*)
 * @param l (Node*)
 * @return (void)
 */
static void stmts(Gen* G, Node* l) {
    for (; l; l = l->next)
        stmt(G, l);
}

/**
 * While a debugger is on, begin a statement or a function body with a place to stop at.
 * @param G (Gen*)
 * @param at (u32) its offset in the source
 * @param always (bool) a debugger statement
 * @return (void)
 */
static void stop_place(Gen* G, u32 at, bool always) {
    if (!G->rt->debug)
        return;
    if (G->rt->debug->collecting)
        vec_push(&G->rt->debug->places, at);
    pos(G, at);
    stop_op(G, always ? STOP_ALWAYS : 0, at);
}

/**
 * Tell whether a debugger can stop at a kind of statement; blocks and labels have their own ones.
 * @param type (int)
 * @return (bool)
 */
static bool stops_at(int type) {
    return type != N_BLOCK && type != N_LABEL && type != N_EMPTY && type != N_FUNCDECL &&
           type != N_DEBUGGER && type != N_FIELDINIT && type != N_STATICBLOCK;
}

/**
 * Before a statement, make a place to stop at if it is one, or carry out a debugger statement.
 * @param G (Gen*)
 * @param n (const Node*)
 * @return (void)
 */
static void stop_before(Gen* G, const Node* n) {
    if (n->type == N_DEBUGGER && !G->rt->debug)
        op(G, OP_DEBUGGER, 0);
    else if (n->type == N_DEBUGGER || stops_at(n->type))
        stop_place(G, n->pos, n->type == N_DEBUGGER);
}

/**
 * Compile a statement.
 * @param G (Gen*)
 * @param n (Node*)
 * @return (void)
 */
static void stmt(Gen* G, Node* n) {
    deep(G);
    stop_before(G, n);
    u32 save = G->top;
    if (n->type != N_LABEL && G->npending && n->type != N_FOR && n->type != N_FORIN &&
        n->type != N_FOROF && n->type != N_WHILE && n->type != N_DOWHILE && n->type != N_SWITCH) {
        G->pending_labels = NULL;
        G->npending       = 0;
    }
    switch (n->type) {
    case N_EXPR:
        if (G->cv >= 0)
            ex(G, n->a, G->cv);
        else
            ex_void(G, n->a);
        break;
    case N_VAR:
        var_decl(G, n);
        break;
    case N_EXPORTDEF: {
        int t = tmp(G);
        if (anon_fn(n->b))
            ex_named(G, n->b, ATM(dflt), -1, t);
        else
            ex(G, n->b, t);
        bind_pattern(G, n->a, t, true);
        break;
    }
    case N_BLOCK:
        block(G, n->scope, n->a);
        break;
    case N_IF: {
        cv_undef(G);
        Lbl no = LBL, end = LBL;
        jump_if(G, n->a, &no, false);
        stmt(G, n->b);
        if (n->c) {
            jmp_to(G, &end);
            place(G, &no);
            stmt(G, n->c);
            place(G, &end);
        } else
            place(G, &no);
        break;
    }
    case N_FOR:
        cv_undef(G);
        st_for(G, n);
        break;
    case N_FORIN:
    case N_FOROF:
        cv_undef(G);
        st_for_in_of(G, n);
        break;
    case N_WHILE: {
        cv_undef(G);
        Lbl brk = LBL, cont = LBL;
        Ctl c = {.brk = &brk, .cont = &cont, .handler = -1};
        ctl_push(G, &c, CT_LOOP);
        jump_if(G, n->a, &brk, false);
        u32 top = here(G);
        op(G, OP_LOOP, 0);
        stmt(G, n->b);
        place(G, &cont);
        Lbl back = LBL;
        jump_if(G, n->a, &back, true);
        for (size_t i = 0; i < back.refs.n; i += 2)
            patch(G, back.refs.p[i], back.refs.p[i + 1], top);
        vec_free(&back.refs);
        place(G, &brk);
        G->ctl = c.up;
        break;
    }
    case N_DOWHILE: {
        cv_undef(G);
        Lbl brk = LBL, cont = LBL, back = LBL;
        Ctl c = {.brk = &brk, .cont = &cont, .handler = -1};
        ctl_push(G, &c, CT_LOOP);
        u32 top = here(G);
        op(G, OP_LOOP, 0);
        stmt(G, n->b);
        place(G, &cont);
        jump_if(G, n->a, &back, true);
        for (size_t i = 0; i < back.refs.n; i += 2)
            patch(G, back.refs.p[i], back.refs.p[i + 1], top);
        vec_free(&back.refs);
        place(G, &brk);
        G->ctl = c.up;
        break;
    }
    case N_RETURN: {
        int r = tmp(G);
        if (n->a)
            ex(G, n->a, r);
        else
            loadv(G, r, JS_UNDEFINED);
        if (n->a && (G->f->fflags & (FN_ASYNC | FN_GEN)) == (FN_ASYNC | FN_GEN)) {
            pos(G, n->pos);
            op2(G, OP_AWAIT, 0, (u32)r, (u32)r);
        }
        pos(G, n->pos);
        do_return(G, r);
        break;
    }
    case N_BREAK:
    case N_CONTINUE:
        abrupt(G, (Jump){.n = n, .is_break = n->type == N_BREAK}, -1);
        break;
    case N_THROW: {
        int r = ex(G, n->a, -1);
        pos(G, n->pos);
        op1(G, OP_THROW, 0, (u32)r);
        break;
    }
    case N_TRY:
        cv_undef(G);
        st_try(G, n);
        break;
    case N_SWITCH:
        cv_undef(G);
        st_switch(G, n);
        break;
    case N_LABEL: {
        if (!G->npending)
            G->pending_labels = n;
        G->npending++;
        Node* b = n->obj;
        if (b->type == N_LABEL || b->type == N_FOR || b->type == N_FORIN || b->type == N_FOROF ||
            b->type == N_WHILE || b->type == N_DOWHILE || b->type == N_SWITCH) {
            stmt(G, b);
            break;
        }
        Lbl brk  = LBL;
        Ctl c    = {.brk = &brk, .handler = -1};
        Node* ls = G->pending_labels;
        u32 nl   = G->npending;
        ctl_push(G, &c, CT_LABEL);
        c.labels  = ls;
        c.nlabels = nl;
        stmt(G, b);
        place(G, &brk);
        G->ctl = c.up;
        break;
    }
    case N_WITH: {
        cv_undef(G);
        int o = tmp(G);
        ex(G, n->a, o);
        pos(G, n->a->pos);
        op2(G, OP_WITHOBJ, 0, (u32)o, (u32)o);
        Scope* outer = G->scope;
        enter_scope(G, n->scope);
        op3(G, OP_PUTENV, 0, (u32)n->scope->env_reg, 0, (u32)o);
        stmt(G, n->b);
        leave_scope(G, outer);
        break;
    }
    case N_FUNCDECL:
        if (n->hoist && !(n->fn->fflags & (FN_ASYNC | FN_GEN)))
            annexb_hoist(G, n);
        break;
    case N_CLASSDECL: {
        int t      = tmp(G);
        JSValue nm = n->cls->name ? n->cls->name : ATM(dflt);
        ex_class(G, n, nm, -1, t);
        if (is_global_scope(G->scope))
            n->c->op = 1;
        bind_pattern(G, n->c, t, true);
        break;
    }
    case N_FIELDINIT:
        field_init(G, n);
        break;
    case N_STATICBLOCK: {
        int b = tmps(G, 2);
        closure(G, n->a->fn, ATM(static_init), b);
        ex(G, n->b, b + 1);
        op2(G, OP_SETHOME, 0, (u32)b, (u32)b + 1);
        op3(G, OP_CALL, 0, (u32)b, (u32)b, 0);
        break;
    }
    case N_DEBUGGER:
    case N_EMPTY:
        break;
    default:
        panic("compile: unexpected statement node %d", n->type);
    }
    G->top = save;
}

/**
 * Create the code object of an inner function; compiles small ones right away.
 * @param G (Gen*)
 * @param f (Func*)
 * @param name (JSValue)
 * @return (FnCode*)
 */
static FnCode* function_code(Gen* G, Func* f, JSValue name) {
    FnCode* c        = gc_alloc(G->rt, sizeof(FnCode), T_CODE);
    c->fflags        = f->name ? f->fflags : f->fflags & ~(u32)FN_EXPR;
    c->strict        = f->strict;
    c->simple_params = f->simple_params;
    c->length        = (u16)f->length;
    c->nparams       = f->nparams;
    c->name          = name ? name : ATM(empty);
    if (!jstr_len(as_str(c->name)))
        c->inferred = G->infer;
    G->infer        = 0;
    c->script       = G->P->script;
    c->src_start    = f->src_start;
    c->src_end      = f->src_end;
    c->params_start = f->params_start;
    c->outer        = scope_info(G, f->def_scope);
    preparse_drop(c->script, f->params_start);
    if (fn_eager(f) || (G->rt->debug && G->rt->debug->collecting))
        gen_function(G->P, f, c);
    return c;
}

/**
 * Make the table from parameter index to environment slot of a mapped `arguments` object.
 * @param G (Gen*)
 * @param s (Scope*)
 * @return (u32) constant index of the table
 */
static u32 mapped_params(Gen* G, Scope* s) {
    ValArray* m = valarray_new(G->rt, G->f->nparams);
    u32 i       = 0;
    for (Node* p = G->f->params; p; p = p->next, i++) {
        Var* pv   = scope_find(s, p->val);
        bool last = true;
        for (Node* q = p->next; q; q = q->next)
            if (q->val == p->val)
                last = false;
        if (last && pv && pv->captured)
            m->v[i] = js_int(pv->slot);
    }
    u32 k = konst(G, vcell(m));
    if (k >= 0xFFFF)
        perr(G->P, 0, "Function is too large");
    return k;
}

/**
 * Create the `arguments` object in register r.
 * @param G (Gen*)
 * @param s (Scope*)
 * @param r (int)
 * @return (void)
 */
static void make_arguments(Gen* G, Scope* s, int r) {
    bool mapped = !G->f->strict && G->f->simple_params;
    u32 k       = mapped && G->f->nparams ? mapped_params(G, s) : 0xFFFF;
    op3(G, OP_ARGS, mapped, (u32)r, (u32)MAX(s->env_reg, 0), k);
    G->code->needs_args = true;
}

/**
 * Set up `this`, new.target, `arguments` and the function's own name where used.
 * @param G (Gen*)
 * @param s (Scope*)
 * @return (void)
 */
static void init_pseudo(Gen* G, Scope* s) {
    for (Var* v = s->vars; v; v = v->next) {
        bool args_var = v->kind == VK_VAR && v->name == ATM(arguments) && G->f->uses_args;
        if (v->kind != VK_PSEUDO && v->kind != VK_SELF && !args_var)
            continue;
        if (!v->captured && !args_var)
            v->reg = tmp(G);
        if (v->vflags & VF_TDZ && !args_var) {
            if (!v->captured)
                loadv(G, v->reg, JS_EMPTY);
            continue;
        }
        u32 save = G->top;
        int r    = v->captured ? tmp(G) : v->reg;
        if (v->kind == VK_SELF)
            op1(G, OP_CALLEE, 0, (u32)r);
        else if (v->name == ATM(this_))
            op1(G, OP_THIS, 0, (u32)r);
        else if (v->name == ATM(new_target))
            op1(G, OP_NEWTARGET, 0, (u32)r);
        else if (v->name == ATM(v_home))
            op1(G, OP_HOME, 0, (u32)r);
        else if (v->name == ATM(v_func))
            op1(G, OP_CALLEE, 0, (u32)r);
        else
            make_arguments(G, s, r);
        if (v->captured)
            init_var(G, v, r);
        G->top = save;
    }
}

/**
 * Bind the arguments to parameters, with defaults, patterns and rest.
 * @param G (Gen*)
 * @return (void)
 */
static void bind_params(Gen* G) {
    Func* f  = G->f;
    Scope* s = f->scope;
    u32 i    = 0;

    for (Node* p = f->params; p; p = p->next, i++) {
        if (p->type == N_REST)
            break;
        Node* t = p->type == N_DEFAULT ? p->a : p;
        if (t->type != N_IDENT)
            continue;
        Var* v = scope_find(s, t->val);
        if (!v->captured && !(v->vflags & VF_TDZ))
            v->reg = (i32)i;
    }
    for (Var* v = s->vars; v; v = v->next)
        if (v->kind == VK_PARAM && !v->captured && v->reg < 0) {
            v->reg = tmp(G);
            if (v->vflags & VF_TDZ)
                loadv(G, v->reg, JS_EMPTY);
        }
    i        = 0;
    int rest = -1;
    for (Node* p = f->params; p; p = p->next)
        if (p->type == N_REST) {
            rest = tmp(G);
            op2(G, OP_REST, 0, (u32)rest, f->nparams);
            G->code->needs_args = true;
        }
    for (Node* p = f->params; p; p = p->next, i++) {
        u32 save = G->top;
        if (p->type == N_REST) {
            bind_pattern(G, p->a, rest, true);
            G->top = save;
            break;
        }
        Node* t = p->type == N_DEFAULT ? p->a : p;
        if (p->type == N_DEFAULT)
            apply_default(G, p->b, (int)i, leaf_name(t));
        Var* v = t->type == N_IDENT ? scope_find(s, t->val) : NULL;

        bool later = v && v->reg > (i32)i && v->reg < (i32)f->nparams;
        if (!v || (v->reg != (i32)i && !later))
            bind_pattern(G, t, (int)i, true);
        G->top = save;
    }
}

/**
 * Emit the declaration of a script's global names.
 * @param G (Gen*)
 * @param f (Func*)
 * @param is_eval (bool)
 * @return (void)
 */
static void global_decls(Gen* G, Func* f, bool is_eval) {
    JList l = {0};
    for (Var* v = f->scope->vars; v; v = v->next) {
        if (v->kind == VK_MARK || (is_eval && VK_IS_LEX(v->kind)))
            continue;
        jlist_push_rt(G->rt, &l, v->name);
        jlist_push_rt(G->rt, &l, js_int(v->dup ? VK_MARK : v->kind));
    }
    if (!l.n)
        return;
    ValArray* a = valarray_new(G->rt, l.n);
    memcpy(a->v, l.a->v, l.n * 8);
    op_k(G, OP_DECLGLOBALS, konst(G, vcell(a)));
}

/**
 * Throw the SyntaxError for a second declaration of a name.
 * @param G (Gen*)
 * @param name (JSValue)
 * @return (void)
 */
static void redeclared(Gen* G, JSValue name) {
    Buf b = {0};
    jstr_to_buf(G->rt, as_str(name), &b);
    char t[100];
    snprintf(t, sizeof t, STR_FMT, (int)MIN(b.n, (size_t)90), b.p);
    buf_free(&b);
    perr(G->P, 0, "Identifier '%s' has already been declared", t);
}

/**
 * Look for a lexical binding between a direct eval and its function that shadows a variable.
 * @param G (Gen*)
 * @param v (const Var*)
 * @param vs (const ScopeInfo*) the last scope to look at, NULL for all
 * @return (bool) true to leave the variable out; a real conflict is a SyntaxError instead
 */
static bool eval_shadowed(Gen* G, const Var* v, const ScopeInfo* vs) {
    for (ScopeInfo* si = G->P->outer; si; si = si->parent) {
        for (u32 i = 0; i < si->n; i++) {
            if (si->v[i].name != v->name)
                continue;
            u8 k = si->v[i].kind;

            bool param = si->kind == SC_FUNC && si->fflags & FN_PARAM_EXPRS && k != VK_SELF;
            if (k == VK_LET || k == VK_CONST || k == VK_CLASS || k == VK_BLOCKFN || param) {
                if (v->dup)
                    return true;
                redeclared(G, v->name);
            }
        }
        if (si == vs)
            break;
    }
    return false;
}

/**
 * Declare the variables of sloppy direct eval in the caller's function scope.
 * @param G (Gen*)
 * @param f (Func*)
 * @return (void)
 */
static void eval_decls(Gen* G, Func* f) {
    ScopeInfo* vs = G->P->outer;
    u32 hops      = 0;
    for (; vs; vs = vs->parent) {
        if (vs->sloppy_eval_vars || vs->kind == SC_FUNC || vs->kind == SC_BODY)
            break;
        if (vs->has_env)
            hops++;
    }
    for (Var* v = f->scope->vars; v; v = v->next) {
        if (v->kind != VK_VAR && v->kind != VK_FUNC)
            continue;
        if (eval_shadowed(G, v, vs)) {
            v->kind = VK_MARK;
            continue;
        }
        if (vs) {
            bool exists = false;
            for (u32 i = 0; i < vs->n; i++)
                if (vs->v[i].name == v->name && vs->v[i].kind != VK_SELF)
                    exists = true;
            if (exists)
                continue;
            u32 k = konst(G, v->name);
            op3(G, OP_DECLEVAL, hops, (u32)G->fnenv, k & 0xFFFF, k >> 16);
        }
    }
    if (!vs)
        global_decls(G, f, true);
}

/**
 * Let a base class constructor begin with the fields of the new object.
 * @param G (Gen*)
 * @return (void)
 */
static void init_fields(Gen* G) {
    if (!(G->code->fflags & FN_INIT_FIELDS))
        return;
    int self = tmps(G, 2);
    op1(G, OP_THIS, 0, (u32)self);
    op1(G, OP_CALLEE, 0, (u32)self + 1);
    op2(G, OP_RUNFIELDS, 0, (u32)self, (u32)self + 1);
    G->top -= 2;
}

/**
 * Generate the code of an implicit class constructor.
 * @param c (FnCode*)
 * @param G (Gen*)
 * @return (void)
 */
static void default_ctor(FnCode* c, Gen* G) {
    if (!(c->fflags & FN_DERIVED)) {
        init_fields(G);
        op(G, OP_RETU, 0);
        return;
    }
    int base = tmps(G, 3), fr = tmp(G);
    op1(G, OP_CALLEE, 0, (u32)fr);
    op2(G, OP_SUPERCTOR, 0, (u32)base, (u32)fr);
    op1(G, OP_NEWTARGET, 0, (u32)base + 1);
    op2(G, OP_REST, 0, (u32)base + 2, 0);
    c->needs_args = true;
    op2(G, OP_NEWSPREAD, 1, (u32)base, (u32)base);
    op2(G, OP_RUNFIELDS, 0, (u32)base, (u32)fr);
    op1(G, OP_RET, 0, (u32)base);
}

/**
 * Move the generated code into the code object.
 * @param G (Gen*)
 * @param c (FnCode*)
 * @return (void)
 */
static void finish(Gen* G, FnCode* c) {
    c->nbc     = (u32)G->bc.n;
    c->bc      = xreallocarray(G->bc.p, G->bc.n, 2);
    c->nconsts = (u32)G->consts.n;
    c->consts  = xreallocarray(G->consts.p, G->consts.n, 8);
    c->nics    = (u32)G->ics.n;
    c->ics     = xcalloc(c->nics, sizeof(IC));
    for (u32 i = 0; i < c->nics; i++)
        c->ics[i].key = G->ics.p[i];
    c->nhandlers = (u32)G->ranges.n;
    c->handlers  = xcalloc(c->nhandlers, sizeof(Handler));
    for (u32 i = 0; i < c->nhandlers; i++)
        c->handlers[i] = (Handler){G->ranges.p[i].start, G->ranges.p[i].end,
                                   G->handlers.p[G->ranges.p[i].handler]};
    c->pos = (u8*)G->pos.p;
    if (!c->pos)
        c->pos = xmalloc(1);
    c->nregs = G->max;
    c->hot   = jit_threshold ? jit_threshold : INT32_MAX;
    if (G->rt->debug)
        c->jit_tries = JIT_TRIES;
    gc_external(G->rt, (ptrdiff_t)(c->nbc * 2 + c->nconsts * 8 + c->nics * sizeof(IC) + G->pos.n));
    vec_free(&G->ics);
    vec_free(&G->ranges);
    vec_free(&G->handlers);
    free(G->khash);
}

/**
 * Compile a whole function, script, module or eval code into c.
 * @param P (Parser*)
 * @param f (Func*)
 * @param c (FnCode*)
 * @return (FnCode*)
 */
static FnCode* gen_function(Parser* P, Func* f, FnCode* c) {
    Gen g = {.P = P, .rt = P->rt, .f = f, .code = c, .fnenv = -1, .cv = -1}, *G = &g;
    ScopeKind sk = f->scope->kind;
    c->uses_this = f->scope && scope_find(f->scope, ATM(this_)) != NULL;
    G->top = G->max = sk == SC_FUNC ? f->nparams : 0;
    init_fields(G);
    if (f->needs_outer || sk != SC_FUNC) {
        G->fnenv = tmp(G);
        op1(G, OP_FNENV, 0, (u32)G->fnenv);
    }
    G->scope = NULL;
    if (sk == SC_FUNC) {
        enter_scope(G, f->scope);
        init_pseudo(G, f->scope);
        bind_params(G);
        if (f->fflags & FN_GEN)
            op(G, OP_INITGEN, 0);
    } else {
        if (sk == SC_SCRIPT)
            global_decls(G, f, false);
        if (sk == SC_EVAL && !f->strict)
            eval_decls(G, f);
        if (sk != SC_MODULE) {
            G->cv = tmp(G);
            loadv(G, G->cv, JS_UNDEFINED);
        }
        enter_scope(G, f->scope);
        if (sk == SC_MODULE)
            op1(G, OP_MODENV, 0, (u32)f->scope->env_reg);
    }
    if (f->body_scope != f->scope) {
        enter_scope(G, f->body_scope);
        for (Var* v = f->body_scope->vars; v; v = v->next) {
            Var* pv =
                v->kind == VK_VAR || v->kind == VK_FUNC ? scope_find(f->scope, v->name) : NULL;
            if (!pv || pv->kind == VK_SELF || pv->kind == VK_MARK)
                continue;
            u32 s = G->top;
            init_var(G, v, load_var(G, pv, false, -1));
            G->top = s;
        }
    }
    hoist_functions(G, f->body_scope);
    if (sk == SC_MODULE)
        op(G, OP_INITGEN, 0);
    if (f->expr_body) {
        stop_place(G, f->body->pos, false);
        int r = ex(G, f->body, -1);
        emit_return(G, r);
    } else {
        u8 uk       = list_using(f->body);
        UsingCtx uc = {0};
        using_begin(G, &uc, uk);
        stmts(G, f->body);
        using_end(G, &uc, uk);
        if (G->cv >= 0)
            op1(G, OP_RET, 0, (u32)G->cv);
        else if (f->fflags & FN_DERIVED && f->fflags & FN_CLASS_CTOR) {
            int r = tmp(G);
            loadv(G, r, JS_UNDEFINED);
            emit_return(G, r);
        } else
            op(G, OP_RETU, 0);
    }
    finish(G, c);
    c->nparams = f->nparams;
    return c;
}

/**
 * Create a script with its own copy of source and URL.
 * @param cx (JSContext*)
 * @param src (Str)
 * @param url (Str)
 * @param line (int)
 * @return (Script*)
 */
Script* jscript_new(JSContext* cx, Str src, Str url, int line) {
    Script* s = gc_alloc(cx->rt, sizeof(Script), T_SCRIPT);
    s->cx     = cx;
    s->src    = xmalloc(src.n + 1);
    if (src.n)
        memcpy(s->src, src.p, src.n);
    s->src[src.n] = 0;
    s->len        = src.n;
    s->url        = (Str){str_dupz(url), url.n};
    s->line       = line > 0 ? line : 1;
    s->id         = ++cx->rt->script_ids;
    gc_external(cx->rt, (ptrdiff_t)src.n);
    return s;
}

/**
 * Throw the error that made the parser give up, unless one is pending already.
 * @param P (Parser*)
 * @return (void)
 */
static void raise(Parser* P) {
    JSContext* cx = P->cx;
    if (cx->rt->has_exc)
        return;
    if (P->too_deep) {
        jerr_range(cx, "Maximum call stack size exceeded");
        return;
    }
    JSValue e = jerr_new(cx, JS_SYNTAX_ERROR, CSTR(P->err));
    jerr_set_script_pos(cx, e, P->script, P->err_pos);
    js_throw(cx, e);
}

/**
 * Parse and compile source text; NULL with an error pending.
 * @param cx (JSContext*)
 * @param s (Script*)
 * @param k (CompileKind)
 * @param strict (bool)
 * @param outer (ScopeInfo*)
 * @param in_params (bool)
 * @return (FnCode*)
 */
FnCode* jc_compile(JSContext* cx, Script* s, CompileKind k, bool strict, ScopeInfo* outer,
                   bool in_params) {
    Parser P;
    if (s->len >= 1u << 30) {
        js_throw_error(cx, JS_RANGE_ERROR, "Script is too large");
        return NULL;
    }
    s->kind = (u8)k;
    parser_init(&P, cx, s);
    P.strict           = strict;
    P.outer            = outer;
    P.whole            = true;
    FnCode* volatile c = NULL;
    if (k == CK_EVAL) {
        for (ScopeInfo* si = outer; si; si = si->parent)
            for (u32 i = 0; i < si->n; i++) {
                if (si->v[i].name == cx->rt->atoms[A_new_target])
                    P.eval_new_target = true;
                if (si->v[i].name == cx->rt->atoms[A_v_home])
                    P.eval_super_prop = true;
                if (si->v[i].name == cx->rt->atoms[A_v_func] && si->fflags & FN_DERIVED)
                    P.eval_super_call = true;
            }
        for (ScopeInfo* si = outer; si; si = si->parent)
            if (si->kind == SC_FUNC) {
                if (si->fflags & FN_ARROW)
                    continue;
                P.eval_no_args = si->fflags & (FN_FIELDS | FN_STATIC_BLOCK);
                break;
            }
    }
    if (setjmp(P.jb) == 0) {
        Func* f = parse_program(&P, k);
        if (k == CK_FUNCTION) {
            Node* n = f->body;
            if (!n || n->next || n->type != N_EXPR || n->a->type != N_FUNC ||
                n->a->fn->src_end + 1 != s->len)
                perr(&P, 0, "Unexpected token ')'");
        }
        c                = gc_alloc(cx->rt, sizeof(FnCode), T_CODE);
        c->fflags        = f->fflags;
        c->strict        = f->strict;
        c->simple_params = true;
        c->toplevel      = true;
        c->name          = cx->rt->atoms[A_empty];
        c->script        = s;
        c->outer         = outer;
        c->src_end       = (u32)s->len;
        gen_function(&P, f, c);
        if (k == CK_MODULE && js_is_cell(s->mod))
            jm_attach(cx, s->mod, &P, f);
    } else {
        c = NULL;
        raise(&P);
    }
    parser_free(&P);
    if (c && cx->rt->debug)
        jd_compiled(cx, s);
    return c;
}

/**
 * Compile a function at its first call; false with an error pending.
 * @param cx (JSContext*)
 * @param c (FnCode*)
 * @return (bool)
 */
bool jc_compile_lazy(JSContext* cx, FnCode* c) {
    Parser P;
    parser_init(&P, c->script->cx, c->script);
    bool ok = true;
    if (c->fflags & FN_DEFAULT_CTOR) {
        Func f = {.fflags = c->fflags, .strict = true};
        Gen g  = {.P = &P, .rt = P.rt, .f = &f, .code = c, .fnenv = -1, .cv = -1};
        default_ctor(c, &g);
        finish(&g, c);
        parser_free(&P);
        return true;
    }
    if (setjmp(P.jb) == 0)
        gen_function(&P, parse_lazy(&P, c), c);
    else {
        ok = false;
        raise(&P);
    }
    parser_free(&P);
    return ok;
}

/**
 * Append an array or object literal with its elements left out.
 * @param b (Buf*)
 * @param n (Node*)
 * @return (void)
 */
static void render_literal(Buf* b, Node* n) {
    bool array = n->type == N_ARRAY;
    buf_putc(b, array ? '[' : '{');
    for (Node* e = n->a; e && b->n < 400; e = e->next) {
        if (e != n->a && array)
            buf_putc(b, ',');
        buf_puts(b, S("(intermediate value)"));
    }
    buf_putc(b, array ? ']' : '}');
}

/**
 * Append the opening parenthesis and the operator of a unary expression.
 * @param b (Buf*)
 * @param op (u8)
 * @return (void)
 */
static void render_unary_op(Buf* b, u8 op) {
    static const struct {
        u8 op;
        const char* s;
    } ops[] = {{TK_NOT, "(!"},
               {TK_BNOT, "(~"},
               {TK_ADD, "(+"},
               {TK_SUB, "(-"},
               {(u8)KW(typeof_), "(typeof "},
               {(u8)KW(void_), "(void "},
               {(u8)KW(delete_), "(delete "}};

    for (size_t i = 0; i < ARRAY_LEN(ops); i++)
        if (ops[i].op == op)
            buf_puts(b, str_c(ops[i].s));
}

/**
 * Append the source form of a callee for "x is not a function".
 * @param G (Gen*)
 * @param b (Buf*)
 * @param n (Node*)
 * @param depth (int)
 * @return (void)
 */
static void render(Gen* G, Buf* b, Node* n, int depth) {
    if (depth > 12) {
        buf_puts(b, S("(intermediate value)"));
        return;
    }
    switch (n->type) {
    case N_IDENT:
        jstr_to_buf(G->rt, as_str(n->val), b);
        break;
    case N_SUPER:
        buf_puts(b, S("super"));
        break;
    case N_DOT:
        if (n->obj->type == N_SUPER)
            buf_puts(b, S("(intermediate value)"));
        else
            render(G, b, n->obj, depth + 1);
        buf_puts(b, n->flags & NF_OPTIONAL ? S("?.") : S("."));
        jstr_to_buf(G->rt, as_str(n->name), b);
        break;
    case N_PRIVDOT:
        render(G, b, n->a, depth + 1);
        buf_putc(b, '.');
        render(G, b, n->b, depth + 1);
        break;
    case N_INDEX:
        render(G, b, n->a, depth + 1);
        if (n->b->type == N_STR) {
            buf_putc(b, '.');
            jstr_to_buf(G->rt, as_str(n->b->val), b);
            break;
        }
        buf_putc(b, '[');
        render(G, b, n->b, depth + 1);
        buf_putc(b, ']');
        break;
    case N_CALL:
        render(G, b, n->a, depth + 1);
        buf_puts(b, S("(...)"));
        break;
    case N_OPTCHAIN:
        render(G, b, n->a, depth + 1);
        break;
    case N_NUM: {
        char t[NUM_BUF];
        int k = num_to_str(n->num, 10, t);
        buf_put(b, t, (size_t)k);
        break;
    }
    case N_STR:
        buf_putc(b, '"');
        jstr_to_buf(G->rt, as_str(n->val), b);
        buf_putc(b, '"');
        break;
    case N_NULL:
        buf_puts(b, S("null"));
        break;
    case N_TRUE:
        buf_puts(b, S("true"));
        break;
    case N_FALSE:
        buf_puts(b, S("false"));
        break;
    case N_ARRAY:
    case N_OBJECT:
        render_literal(b, n);
        break;
    case N_UNARY:
        render_unary_op(b, n->op);
        render(G, b, n->a, depth + 1);
        buf_putc(b, ')');
        break;
    case N_SEQ:
        buf_putc(b, '(');
        for (Node* e = n->a; e && b->n < 400; e = e->next) {
            if (e != n->a)
                buf_puts(b, S(" , "));
            render(G, b, e, depth + 1);
        }
        buf_putc(b, ')');
        break;
    default:
        buf_puts(b, S("(intermediate value)"));
    }
}

/**
 * Find the callee of the call at a source offset in a chain of expressions.
 * @param n (Node*)
 * @param at (u32)
 * @return (Node*)
 */
static Node* find_call(Node* n, u32 at) {
    while (n) {
        if ((n->type == N_CALL || n->type == N_TAGGED) && n->pos == at)
            return n->a;
        switch (n->type) {
        case N_CALL:
        case N_TAGGED:
        case N_INDEX:
        case N_PRIVDOT:
        case N_OPTCHAIN:
        case N_UNARY:
        case N_AWAIT:
            n = n->a;
            break;
        case N_DOT:
            n = n->obj;
            break;
        default:
            return NULL;
        }
    }
    return NULL;
}

/**
 * Render the callee of the call at `at` as a C string to free, or NULL.
 * @param cx (JSContext*)
 * @param s (Script*)
 * @param start (u32)
 * @param at (u32)
 * @return (char*)
 */
char* jc_render_callee(JSContext* cx, Script* s, u32 start, u32 at) {
    Parser P;
    char* volatile out = NULL;
    parser_init(&P, cx, s);
    P.p      = P.src + start;
    P.module = js_is_cell(s->mod);
    if (setjmp(P.jb) == 0) {
        Node* n = parse_call_expr_for_message(&P);
        Node* c = at == UINT32_MAX ? n->type == N_NEW ? n->a : n : find_call(n, at);
        if (c) {
            Gen g = {.rt = cx->rt};
            Buf b = {0};
            render(&g, &b, c, 0);
            buf_putc(&b, 0);
            out = b.p;
        }
    }
    parser_free(&P);
    return out;
}
