#include "jit_emit.h"

enum { LOOP_GPRS = 10, LOOP_FPRS = 16, LOOP_MAX = 20 };

typedef struct Move {
    u8 src, dst;
    bool src_f, dst_f;
    bool tag;
    bool ints;
} Move;

typedef struct Moves {
    u32 n;
    Move v[2 * JIT_CACHE];
} Moves;

/**
 * Load a register from memory to where a block expects it.
 * @param j (Jit*)
 * @param v (const Held*)
 * @param t (Types)
 * @return (void)
 */
void load_held(Jit* j, const Held* v, Types t) {
    Asm* a = &j->a;
    if (v->g != NOREG)
        a_ldr(a, 3, v->g, X_REGS, MEM(v->reg));
    if (v->wide && v->g != NOREG) {
        a_add(a, 1, v->g, v->g, X_TAG);
        a_fmov_dx(a, 7, v->g);
        a_fcvtzs_x(a, v->g, 7);
    }
    if (v->f == NOREG)
        return;
    a_ldr(a, 3, 16, X_REGS, MEM(v->reg));
    Label is_int = label_new(a), done = label_new(a);
    if (t & TY_INT) {
        a_cmp(a, 1, 16, X_TAG);
        a_bcc(a, CC_HS, is_int);
    }
    a_add(a, 1, 16, 16, X_TAG);
    a_fmov_dx(a, v->f, 16);
    a_b(a, done);
    bind(a, is_int);
    a_scvtf_w(a, v->f, 16);
    bind(a, done);
}

/**
 * Perform one move between machine registers.
 * @param a (Asm*)
 * @param m (Move)
 * @return (void)
 */
static void emit_move(Asm* a, Move m) {
    if (m.src_f && m.dst_f)
        a_fmov(a, m.dst, m.src);
    else if (m.src_f)
        box_f64(a, m.dst, m.src);
    else if (!m.dst_f && m.tag)
        a_tag_int(a, m.dst, m.src);
    else if (!m.dst_f)
        a_mov(a, m.dst, m.src);
    else if (m.ints)
        a_scvtf_w(a, m.dst, m.src);
    else {
        Label is_int = label_new(a), done = label_new(a);
        a_cmp(a, 1, m.src, X_TAG);
        a_bcc(a, CC_HS, is_int);
        a_add(a, 1, 16, m.src, X_TAG);
        a_fmov_dx(a, m.dst, 16);
        a_b(a, done);
        bind(a, is_int);
        a_scvtf_w(a, m.dst, m.src);
        bind(a, done);
    }
}

/**
 * Tell whether another move still has to read the register that a move overwrites.
 * @param s (const Moves*)
 * @param k (u32)
 * @return (bool)
 */
static bool blocked(const Moves* s, u32 k) {
    for (u32 i = 0; i < s->n; i++)
        if (i != k && s->v[i].src == s->v[k].dst && s->v[i].src_f == s->v[k].dst_f)
            return true;
    return false;
}

/**
 * Perform moves that happen at the same time, going through x17 or d6 where they form a circle.
 * @param a (Asm*)
 * @param s (Moves*)
 * @return (void)
 */
static void emit_moves(Asm* a, Moves* s) {
    while (s->n) {
        u32 k = 0;
        while (k < s->n && blocked(s, k))
            k++;
        if (k < s->n) {
            emit_move(a, s->v[k]);
            s->v[k] = s->v[--s->n];
            continue;
        }
        u8 src     = s->v[0].src;
        bool src_f = s->v[0].src_f;
        if (src_f)
            a_fmov(a, 6, src);
        else
            a_mov(a, 17, src);
        for (u32 i = 0; i < s->n; i++)
            if (s->v[i].src == src && s->v[i].src_f == src_f)
                s->v[i].src = src_f ? 6 : 17;
    }
}

/**
 * Find a register in a holding.
 * @param h (const Holding*)
 * @param r (u32)
 * @return (const Held*)
 */
static const Held* find(const Holding* h, u32 r) {
    for (u32 i = 0; i < h->n; i++)
        if (h->v[i].reg == r)
            return &h->v[i];
    return NULL;
}

/**
 * Plan how a value gets to where a block wants it; false when it has to come from memory or from a
 * constant.
 * @param from (const Held*)
 * @param to (const Held*)
 * @param s (Moves*)
 * @return (bool)
 */
static bool plan_move(const Held* from, const Held* to, Moves* s) {
    if (!from || (from->g == NOREG && from->f == NOREG))
        return false;
    bool dst_f = to->f != NOREG;
    Move m     = {.dst = dst_f ? to->f : to->g, .dst_f = dst_f};
    m.src_f    = dst_f ? from->f != NOREG : from->g == NOREG;
    m.src      = m.src_f ? from->f : from->g;
    m.ints     = from->raw;
    m.tag      = !dst_f && !m.src_f && from->raw && !to->raw;
    if (m.src != m.dst || m.src_f != m.dst_f || m.tag)
        s->v[s->n++] = m;
    return true;
}

/**
 * Emit what turns the holding at a jump into the one its target starts with.
 * @param j (Jit*)
 * @param from (const Holding*)
 * @param block (u32)
 * @return (void)
 */
void emit_edge(Jit* j, const Holding* from, u32 block) {
    const JitBlock* b = &j->f.blocks[block];
    const Holding* to = &j->blocks[block].hold;
    const u64* live   = j->f.live_in + (size_t)j->f.ins_at[b->start] * j->f.words;
    Moves moves       = {0};
    bool late[JIT_CACHE];
    Holding stores = {0};
    for (u32 i = 0; i < from->n; i++) {
        const Held* t = find(to, from->v[i].reg);
        if (from->v[i].dirty && (!t || !t->dirty))
            stores.v[stores.n++] = from->v[i];
    }
    emit_store_all(j, &stores, live);
    for (u32 i = 0; i < to->n; i++)
        late[i] = !plan_move(find(from, to->v[i].reg), &to->v[i], &moves);
    emit_moves(&j->a, &moves);
    for (u32 i = 0; i < to->n; i++) {
        const Held* f = find(from, to->v[i].reg);
        if (!late[i])
            continue;
        if (!f || !f->known) {
            load_held(j, &to->v[i], b->types[to->v[i].reg]);
            continue;
        }
        if (to->v[i].g != NOREG) {
            a_imm(&j->a, to->v[i].g, f->k);
            continue;
        }
        f64 d = js_as_number(f->k);
        u64 bits;
        memcpy(&bits, &d, 8);
        a_imm(&j->a, 16, bits);
        a_fmov_dx(&j->a, to->v[i].f, 16);
    }
}

/**
 * Tell whether nothing has to be done on an edge.
 * @param from (const Holding*)
 * @param to (const Holding*)
 * @param live (const u64*)
 * @return (bool)
 */
static bool same_holding(const Holding* from, const Holding* to, const u64* live) {
    for (u32 i = 0; i < from->n; i++) {
        const Held* t = find(to, from->v[i].reg);
        if (from->v[i].dirty && reg_in(live, from->v[i].reg) && (!t || !t->dirty))
            return false;
    }
    for (u32 i = 0; i < to->n; i++) {
        const Held *t = &to->v[i], *f = find(from, t->reg);
        if (!f || (t->g != NOREG && (f->g != t->g || (f->raw && !t->raw))) ||
            (t->f != NOREG && f->f != t->f))
            return false;
    }
    return true;
}

/**
 * Choose how a value of these types is held across a block boundary.
 * @param v (Held*)
 * @param t (Types)
 * @param g (u32*)
 * @param f (u32*)
 * @return (bool)
 */
static bool place(Held* v, Types t, u32* g, u32* f) {
    v->g = v->f = NOREG;
    v->raw      = false;
    if (t && !(t & ~TY_NUMBER) && t != TY_INT) {
        if (!*f)
            return false;
        v->f = (u8)__builtin_ctz(*f);
        *f &= *f - 1;
        return true;
    }
    if (!*g)
        return false;
    u32 kept = *g & GPRS_KEPT;
    v->g     = (u8)__builtin_ctz(kept ? kept : *g);
    *g &= ~(1u << v->g);
    v->raw = t == TY_INT;
    return true;
}

typedef struct LoopUse {
    u32 count[JIT_MAX_REGS + 1];
    bool written[JIT_MAX_REGS + 1];
    bool calls;
} LoopUse;

/**
 * Count what a loop does with each register; inner loops weigh more.
 * @param j (Jit*)
 * @param b (const JitBlock*)
 * @param u (LoopUse*)
 * @return (void)
 */
static void study_loop(Jit* j, const JitBlock* b, LoopUse* u) {
    *u        = (LoopUse){0};
    u32 inner = 0, weight = 1;
    for (u32 pc = b->start; pc < b->loop_end;) {
        JitIns i = jit_ins(&j->f, pc);
        JitRegs r;
        const JitBlock* at = j->f.block_at[pc] ? &j->f.blocks[j->f.block_at[pc] - 1] : NULL;
        if (inner && pc >= inner) {
            inner  = 0;
            weight = 1;
        }
        if (at && at != b && at->loop_end) {
            inner  = MAX(inner, at->loop_end);
            weight = MIN(weight * 8, 512);
        }
        jflow_regs(i, &r);
        if (at && at->cold)
            r.nreads = r.nrange = 0;
        else
            u->calls |= r.all || i.op == OP_NEW || (i.op == OP_CALL && !jflow_intrinsic(i));
        if (i.op == JOP_ROUND)
            u->count[r.reads[0]] += 8 * weight;
        for (u32 k = 0; k < r.nreads; k++)
            u->count[r.reads[k]] += weight;
        for (u32 k = r.range; k < r.range + r.nrange; k++)
            u->count[k] += weight;
        for (u32 k = 0; k < r.nwrites; k++)
            u->written[r.writes[k]] = true;
        for (u32 k = r.clobber; k < j->f.nwindow; k++)
            u->written[k] = true;
        if (i.op == OP_FILLUNDEF)
            for (u32 k = 0; k < i.p[2]; k++)
                u->written[i.p[1] + k] = true;
        pc += i.len;
    }
}

/**
 * Decide what a loop keeps in machine registers all the way round: what it uses most.
 * @param j (Jit*)
 * @param block (u32)
 * @param h (Holding*)
 * @return (void)
 */
static void hold_loop(Jit* j, u32 block, Holding* h) {
    const JitBlock* b = &j->f.blocks[block];
    const u64* live   = j->f.live_in + (size_t)j->f.ins_at[b->start] * j->f.words;
    LoopUse u;
    study_loop(j, b, &u);
    if (u.calls)
        return;
    u32 g = GPRS, f = FPRS, ng = 0, nf = 0;
    while (h->n < LOOP_MAX) {
        u32 best = UINT32_MAX;
        for (u32 r = 0; r < j->f.nregs; r++)
            if (u.count[r] && reg_in(live, r) && (best == UINT32_MAX || u.count[r] > u.count[best]))
                best = r;
        if (best == UINT32_MAX)
            return;
        u.count[best] = 0;
        Held v        = {.reg = (u8)best, .dirty = u.written[best]};
        u32 gs = ng < LOOP_GPRS ? g : 0, fs = nf < LOOP_FPRS ? f : 0;
        if (!place(&v, b->types[best], &gs, &fs))
            continue;
        if (v.g != NOREG) {
            ng++;
            g = gs;
        } else {
            nf++;
            f = fs;
        }
        h->v[h->n++] = v;
    }
}

/**
 * Decide what a block that several ways lead to starts with: for a loop what it needs most, else
 * what the first way there has.
 * @param j (Jit*)
 * @param block (u32)
 * @return (void)
 */
void hold_at(Jit* j, u32 block) {
    BlockCode* bc = &j->blocks[block];
    if (bc->set)
        return;
    bc->set           = true;
    bc->hold.n        = 0;
    const JitBlock* b = &j->f.blocks[block];
    if (b->loop_end) {
        hold_loop(j, block, &bc->hold);
        return;
    }
    const u64* live = j->f.live_in + (size_t)j->f.ins_at[b->start] * j->f.words;
    u32 g = GPRS, f = FPRS;
    for (u32 i = 0; i < j->h.n; i++) {
        if (j->h.v[i].g != NOREG)
            g &= ~(1u << j->h.v[i].g);
        if (j->h.v[i].f != NOREG)
            f &= ~(1u << j->h.v[i].f);
    }
    for (u32 i = 0; i < j->h.n; i++) {
        Held v    = j->h.v[i];
        Types t   = b->types[v.reg];
        bool as_f = t && !(t & ~TY_NUMBER) && t != TY_INT;
        if (!reg_in(live, v.reg))
            continue;
        bool shared = false;
        for (u32 k = 0; k < bc->hold.n; k++)
            shared |= as_f ? bc->hold.v[k].f == v.f : bc->hold.v[k].g == v.g;
        if (as_f ? v.f != NOREG && !shared : v.g != NOREG && !shared) {
            if (as_f)
                v.g = NOREG;
            else
                v.f = NOREG;
            v.raw = !as_f && t == TY_INT;
        } else if (!place(&v, t, &g, &f))
            continue;
        v.known                  = false;
        bc->hold.v[bc->hold.n++] = v;
    }
}

/**
 * Stub: the moves of a jump, then the jump.
 * @param j (Jit*)
 * @param s (const Stub*)
 * @return (void)
 */
static void stub_edge(Jit* j, const Stub* s) {
    emit_edge(j, &s->before, s->a);
    a_b(&j->a, j->blocks[s->a].label);
}

/**
 * Return the label a jump to the block at pc has to go to from here.
 * @param j (Jit*)
 * @param pc (u32)
 * @return (Label)
 */
Label edge(Jit* j, u32 pc) {
    u32 block       = j->f.block_at[pc] - 1;
    const u64* live = j->f.live_in + (size_t)j->f.ins_at[pc] * j->f.words;
    hold_at(j, block);
    if (same_holding(&j->h, &j->blocks[block].hold, live))
        return j->blocks[block].label;
    Stub* s = new_stub(j, stub_edge);
    s->a    = block;
    return s->at;
}

/**
 * Stub: make the call, or leave for the interpreter there, instead of going on in the inlined
 * function.
 * @param j (Jit*)
 * @param s (const Stub*)
 * @return (void)
 */
static void stub_give_up(Jit* j, const Stub* s) {
    if (s->counts) {
        Stub other = *s;
        other.pc   = j->f.blocks[s->a].start;
        other.live = j->f.live_in + (size_t)j->f.ins_at[other.pc] * j->f.words;
        emit_count_miss(j, &other);
    }
    stub_edge(j, s);
}

/**
 * Return the label to jump to when an inlined function cannot go on.
 * @param j (Jit*)
 * @param counts (bool)
 * @return (Label)
 */
Label give_up(Jit* j, bool counts) {
    u32 pc = j->i.fallback;
    if (!pc)
        jflow_jump(j->i, &pc);
    u32 block = j->f.block_at[pc] - 1;
    hold_at(j, block);
    Stub* s   = new_stub(j, stub_give_up);
    s->a      = block;
    s->counts = counts;
    return s->at;
}

/**
 * Go to the ordinary call unless a register has the function that was expected.
 * @param j (Jit*)
 * @param r (u32)
 * @param code (const FnCode*)
 * @param fn (const JSFunction*) the function itself, or NULL when others have that code too
 * @return (Label) the way to the call
 */
static Label check_callee(Jit* j, u32 r, const FnCode* code, const JSFunction* fn) {
    Asm* a        = &j->a;
    const Held* v = held(j, r);
    if (v && v->known && v_class(v->k, C_FUNCTION) && as_fn(v->k)->code == code)
        return give_up(j, true);
    u32 f     = use_box(j, r);
    Label out = give_up(j, true);
    if (!fn) {
        check_class(j, f, !(j->t[r] & ~TY_PTR), C_FUNCTION, out);
        a_ldr(a, 3, 0, f, OFF(JSFunction, code));
    }
    a_ldr_at(a, 1, shape_at(j, fn ? (const void*)fn : code));
    a_cmp(a, 1, fn ? f : 0, 1);
    a_bcc(a, CC_NE, out);
    return out;
}

/**
 * Compile INLINE: leave the inlined function out unless it is the one that is called.
 * @param j (Jit*)
 * @return (void)
 */
void emit_inline_guard(Jit* j) {
    const u16* p = j->i.p;
    u32 self     = p[2] ? use_box(j, p[1] + 1) : 0;
    Asm* a       = &j->a;
    Label out    = check_callee(j, p[1], j->f.codes[p[3]], j->f.fns[p[3]]);
    if (!p[2])
        return;
    a_not_cell(a, 0, self);
    a_cbnz(a, 1, 0, out);
    a_ldr(a, 0, 0, self, OFF(Cell, type));
    a_cmpi(a, 0, 0, T_OBJECT);
    a_bcc(a, CC_NE, out);
}

/**
 * Leave unless the value in x0 has one of the types.
 * @param a (Asm*)
 * @param t (Types)
 * @param fail (Label)
 * @return (void)
 */
static void check_types(Asm* a, Types t, Label fail) {
    static const struct {
        Types t;
        u64 v;
    } words[] = {{TY_UNDEF, JS_UNDEFINED}, {TY_NULL, JS_NULL}, {TY_EMPTY, JS_EMPTY}};

    static const struct {
        Types t;
        CellType type;
    } cells[] = {
        {TY_OBJECT, T_OBJECT}, {TY_STRING, T_STRING}, {TY_CELL, T_SYMBOL}, {TY_CELL, T_BIGINT}};

    Label ok = label_new(a);
    a_lsri(a, 1, 0, 49);
    if ((t & TY_NUMBER) == TY_NUMBER)
        a_cbnz(a, 1, 1, ok);
    else {
        a_cmp(a, 1, 0, X_TAG);
        a_bcc(a, CC_HS, t & TY_INT ? ok : fail);
        a_cbnz(a, 1, 1, t & TY_DOUBLE ? ok : fail);
    }
    for (u32 i = 0; i < ARRAY_LEN(words); i++)
        if (t & words[i].t) {
            a_cmpi(a, 1, 0, (u32)words[i].v);
            a_bcc(a, CC_EQ, ok);
        }
    if (t & TY_BOOL) {
        a_subi(a, 1, 1, 0, (u32)JS_FALSE);
        a_cmpi(a, 1, 1, 1);
        a_bcc(a, CC_LS, ok);
    }
    if (t & TY_PTR) {
        a_cmpi(a, 1, 0, 0x20);
        a_bcc(a, CC_LO, fail);
        a_ldr(a, 0, 1, 0, 0);
        for (u32 i = 0; i < ARRAY_LEN(cells); i++)
            if (t & cells[i].t) {
                a_cmpi(a, 0, 1, cells[i].type);
                a_bcc(a, CC_EQ, ok);
            }
    }
    a_b(a, fail);
    bind(a, ok);
}

/**
 * Emit the code by which the interpreter enters blocks: it checks that the registers have the types
 * the block was compiled for and loads what it expects to be held.
 * @param j (Jit*)
 * @return (void)
 */
void emit_entries(Jit* j) {
    Asm* a = &j->a;
    for (u32 b = 0; b < j->f.nblocks; b++) {
        const JitBlock* bl = &j->f.blocks[b];
        if (!bl->external || !bl->reached || jflow_unseen(&j->f, bl->start))
            continue;
        const u64* live = j->f.live_in + (size_t)j->f.ins_at[bl->start] * j->f.words;
        Label fail      = label_new(a);
        vec_push(&j->entries, ((JitEntry){jit_origin(&j->f, bl->start), label_here(a)}));
        emit_entry_pins(j, bl->start, live);
        for (u32 r = 0; r < j->f.nregs; r++) {
            Types t = bl->types[r];
            if (!reg_in(live, r) || t & TY_RAW)
                continue;
            a_ldr(a, 3, 0, X_REGS, MEM(r));
            if (t == TY_VALUE)
                a_cbz(a, 1, 0, fail);
            else if (t != (TY_VALUE | TY_EMPTY))
                check_types(a, t, fail);
        }
        a_imm(a, X_ICS, (u64)(uintptr_t)j->c->ics);
        for (u32 i = 0; i < j->blocks[b].hold.n; i++)
            load_held(j, &j->blocks[b].hold.v[i], bl->types[j->blocks[b].hold.v[i].reg]);
        a_b(a, j->blocks[b].label);
        bind(a, fail);
        a_imm(a, 0, (u64)(uintptr_t)(j->c->bc + jit_origin(&j->f, bl->start)));
        a_b(a, j->tail_bail);
    }
}
