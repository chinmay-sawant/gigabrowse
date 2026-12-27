#include "wasm_fn.h"

/**
 * Append an instruction and return its position. In dead code nothing happens.
 * @param f (WFn*)
 * @param op (WOp)
 * @param a (u32)
 * @param b (u32)
 * @param c (u32)
 * @return (u32)
 */
u32 we_emit(WFn* f, WOp op, u32 a, u32 b, u32 c) {
    f->last = -1;
    if (f->dead)
        return 0;
    WIns i = {.op = (u16)op, .a = (u16)a, .b = (u16)b, .c = (u16)c};
    vec_push(&f->out, i);
    return (u32)f->out.n - 1;
}

/**
 * Append the word that belongs to the instruction before.
 * @param f (WFn*)
 * @param w (u64)
 * @return (void)
 */
void we_word(WFn* f, u64 w) {
    if (!f->dead)
        vec_push(&f->out, (WIns){.u = w});
}

/**
 * Push an operand that is in its slot, and return that slot.
 * @param f (WFn*)
 * @param type (u8)
 * @return (u16)
 */
u16 we_push(WFn* f, u8 type) {
    WOpnd o = {.type = type, .kind = WO_SLOT, .slot = (u16)f->sp};
    f->sp += wasm_width(type);
    if (f->sp > f->max_sp) {
        f->max_sp = f->sp;
        if (f->sp >= WNO_SLOT)
            wdec_fail(f->d, "function has too many locals and operands");
    }
    vec_push(&f->st, o);
    return o.slot;
}

/**
 * Append an instruction that makes an operand, and push that.
 * @param f (WFn*)
 * @param op (WOp)
 * @param type (u8)
 * @param b (u32)
 * @param c (u32)
 * @return (void)
 */
void we_op(WFn* f, WOp op, u8 type, u32 b, u32 c) {
    u16 dst = we_push(f, type);
    u32 at  = we_emit(f, op, dst, b, c);
    f->last = f->dead ? -1 : (i32)at;
}

/**
 * Copy a value from one slot to another.
 * @param f (WFn*)
 * @param type (u8)
 * @param to (u32)
 * @param from (u32)
 * @return (void)
 */
void we_move(WFn* f, u8 type, u32 to, u32 from) {
    we_emit(f, type == WT_V128 ? WI_MOV2 : WI_MOV, to, from, wasm_is_float(type));
}

/**
 * Store an operand in its slot.
 * @param f (WFn*)
 * @param o (WOpnd*)
 * @return (void)
 */
static void materialize(WFn* f, WOpnd* o) {
    if (o->kind == WO_LOCAL) {
        we_move(f, o->type, o->slot, f->lslot.p[o->local]);
    } else if (o->kind == WO_CONST) {
        if (o->k <= UINT32_MAX) {
            u32 at = we_emit(f, wasm_is_float(o->type) ? WI_FCONST32 : WI_CONST32, o->slot, 0, 0);
            if (!f->dead)
                f->out.p[at].hi = (u32)o->k;
        } else {
            we_emit(f, wasm_is_float(o->type) ? WI_FCONST : WI_CONST, o->slot, 0, 0);
            we_word(f, o->k);
        }
    }
    o->kind = WO_SLOT;
}

/**
 * Note that o no longer stands for a local or constant.
 * @param f (WFn*)
 * @param o (const WOpnd*)
 * @return (void)
 */
static void forget_lazy(WFn* f, const WOpnd* o) {
    if (o->kind == WO_SLOT)
        return;
    f->lazy--;
    if (o->kind == WO_LOCAL)
        f->nalias.p[o->local]--;
}

/**
 * Push an operand that is not stored yet, or store it when the stack is deep.
 * @param f (WFn*)
 * @param o (WOpnd)
 * @return (void)
 */
static void push_lazy(WFn* f, WOpnd o) {
    o.slot    = we_push(f, o.type);
    WOpnd* at = &vec_last(&f->st);
    if (f->dead)
        return;
    *at = o;
    if (f->st.n > WLAZY_DEPTH) {
        materialize(f, at);
        return;
    }
    f->lazy++;
    if (o.kind == WO_LOCAL)
        f->nalias.p[o.local]++;
}

/**
 * Push a constant.
 * @param f (WFn*)
 * @param type (u8)
 * @param k (u64)
 * @return (void)
 */
void we_push_const(WFn* f, u8 type, u64 k) {
    push_lazy(f, (WOpnd){.type = type, .kind = WO_CONST, .k = k});
}

/**
 * Push the value of a local.
 * @param f (WFn*)
 * @param local (u32)
 * @return (void)
 */
void we_push_local(WFn* f, u32 local) {
    push_lazy(f, (WOpnd){.type = f->lt.p[local], .kind = WO_LOCAL, .local = local});
}

/**
 * Pop the top operand; the caller has checked that there is one.
 * @param f (WFn*)
 * @return (WOpnd)
 */
WOpnd we_pop(WFn* f) {
    WOpnd o = vec_pop(&f->st);
    forget_lazy(f, &o);
    f->sp = o.slot;
    return o;
}

/**
 * Push the operand that was popped last again, with the same bits as another type.
 * @param f (WFn*)
 * @param o (WOpnd)
 * @param type (u8)
 * @return (void)
 */
void we_retype(WFn* f, WOpnd o, u8 type) {
    i32 last = f->last;
    o.type   = type;
    if (o.kind != WO_SLOT) {
        push_lazy(f, o);
        return;
    }
    we_push(f, type);
    f->last = last;
}

/**
 * The slot to read a popped operand from; constants are stored first.
 * @param f (WFn*)
 * @param o (WOpnd*)
 * @return (u16)
 */
u16 we_use(WFn* f, WOpnd* o) {
    if (o->kind == WO_LOCAL)
        return f->lslot.p[o->local];
    materialize(f, o);
    return o->slot;
}

/**
 * Store the top n operands in their slots.
 * @param f (WFn*)
 * @param n (u32)
 * @return (void)
 */
void we_flush(WFn* f, u32 n) {
    if (!f->lazy)
        return;
    size_t end = f->st.n, from = end - MIN(n, end);
    for (size_t i = from; i < MIN(end, WLAZY_DEPTH); i++) {
        WOpnd* o = &f->st.p[i];
        forget_lazy(f, o);
        materialize(f, o);
    }
}

/**
 * Give the operands that stand for a local their own copy before it changes.
 * @param f (WFn*)
 * @param local (u32)
 * @return (void)
 */
static void keep_old_value(WFn* f, u32 local) {
    for (size_t i = MIN(f->st.n, WLAZY_DEPTH); f->nalias.p[local]; i--) {
        WOpnd* o = &f->st.p[i - 1];
        if (o->kind != WO_LOCAL || o->local != local)
            continue;
        forget_lazy(f, o);
        materialize(f, o);
    }
}

/**
 * Store a popped operand in a local.
 * @param f (WFn*)
 * @param local (u32)
 * @param o (WOpnd)
 * @return (void)
 */
void we_set_local(WFn* f, u32 local, WOpnd o) {
    if (f->dead || (o.kind == WO_LOCAL && o.local == local))
        return;
    u16 slot = f->lslot.p[local];
    if (f->nalias.p[local])
        keep_old_value(f, local);
    else if (o.kind == WO_SLOT && f->last >= 0 && f->out.p[f->last].a == o.slot) {
        f->out.p[f->last].a = slot;
        f->last             = -1;
        return;
    }
    if (o.kind == WO_CONST) {
        o.slot = slot;
        materialize(f, &o);
        return;
    }
    we_move(f, o.type, slot, we_use(f, &o));
}

/**
 * Patch all branch words of a chain to come here.
 * @param f (WFn*)
 * @param chain (i32*)
 * @return (void)
 */
void we_bind(WFn* f, i32* chain) {
    f->last = -1;
    for (i32 at = *chain, next; at >= 0; at = next) {
        next           = f->out.p[at].d;
        f->out.p[at].d = (i32)f->out.n - at;
    }
    *chain = -1;
}

/**
 * Make a branch word go to the label of a block.
 * @param f (WFn*)
 * @param c (WCtl*)
 * @param word (u32)
 * @return (void)
 */
void we_link(WFn* f, WCtl* c, u32 word) {
    if (f->dead)
        return;
    if (c->kind == WB_LOOP) {
        f->out.p[word].d = c->label - (i32)word;
        return;
    }
    f->out.p[word].d = c->chain;
    c->chain         = (i32)word;
}

/**
 * Emit a branch taken when cond is (not) zero, joined with the comparison that made it if that
 * comes right before. Returns the word to link, or -1 in dead code.
 * @param f (WFn*)
 * @param cond (WOpnd*)
 * @param when (bool)
 * @return (i32)
 */
i32 we_cond(WFn* f, WOpnd* cond, bool when) {
    if (f->dead)
        return -1;
    WIns* cmp = f->last >= 0 ? &f->out.p[f->last] : NULL;
    if (cmp && cond->kind == WO_SLOT && cmp->a == cond->slot && cmp->op < WI_CMP_COUNT) {
        cmp->op = (u16)((when ? cmp->op : cmp->op ^ 2) + WI_BR_CMP);
        f->last = -1;
    } else {
        u16 r = we_use(f, cond);
        we_emit(f, when ? WI_BRNZ : WI_BRZ, 0, r, 0);
    }
    we_word(f, 0);
    return (i32)f->out.n - 1;
}

/**
 * The types that a branch to the block takes along.
 * @param c (const WCtl*)
 * @param n (u32*)
 * @return (const u8*)
 */
const u8* we_label(const WCtl* c, u32* n) {
    *n = c->kind == WB_LOOP ? c->np : c->nr;
    return c->kind == WB_LOOP ? c->pt : c->rt;
}

/**
 * Move the top n operands to the first slots of the block. The stack model stays as it is.
 * @param f (WFn*)
 * @param c (const WCtl*)
 * @param types (const u8*)
 * @param n (u32)
 * @return (void)
 */
void we_settle(WFn* f, const WCtl* c, const u8* types, u32 n) {
    we_flush(f, n);
    u32 to = c->sp, from = f->sp - wasm_slots(types, n);
    if (from == to)
        return;
    for (u32 i = 0; i < n; to += wasm_width(types[i]), from += wasm_width(types[i]), i++)
        we_move(f, types[i], to, from);
}

/**
 * Return from the function with the values on top of the stack.
 * @param f (WFn*)
 * @param fn (const WCtl*)
 * @return (void)
 */
void we_return(WFn* f, const WCtl* fn) {
    if (f->dead)
        return;
    if (!fn->nr) {
        we_emit(f, WI_RET0, 0, 0, 0);
    } else if (fn->nr == 1 && fn->rt[0] != WT_V128) {
        WOpnd o = vec_last(&f->st);
        if (o.kind == WO_LOCAL) {
            we_emit(f, WI_RET1, 0, f->lslot.p[o.local], 0);
            return;
        }
        we_flush(f, 1);
        we_emit(f, WI_RET1, 0, o.slot, 0);
    } else {
        u32 slots = wasm_slots(fn->rt, fn->nr);
        we_flush(f, fn->nr);
        we_emit(f, WI_RET, 0, f->sp - slots, slots);
    }
}

/**
 * Branch to the label of a block.
 * @param f (WFn*)
 * @param c (WCtl*)
 * @return (void)
 */
void we_branch(WFn* f, WCtl* c) {
    if (f->dead)
        return;
    if (c->kind == WB_FUNC) {
        we_return(f, c);
        return;
    }
    u32 n;
    const u8* types = we_label(c, &n);
    we_settle(f, c, types, n);
    we_link(f, c, we_emit(f, WI_BR, 0, 0, 0));
}
