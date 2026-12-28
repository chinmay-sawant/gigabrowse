#include "jit_emit.h"

/**
 * Return where a bytecode register is held, or NULL when it is only in memory.
 * @param j (Jit*)
 * @param r (u32)
 * @return (Held*)
 */
Held* held(Jit* j, u32 r) {
    for (u32 i = 0; i < j->h.n; i++)
        if (j->h.v[i].reg == r)
            return &j->h.v[i];
    return NULL;
}

/**
 * Convert a double to a boxed value the way js_number does; f stays, x16 and d7 are lost.
 * @param a (Asm*)
 * @param g (u32)
 * @param f (u32)
 * @return (void)
 */
void box_f64(Asm* a, u32 g, u32 f) {
    Label is_double = label_new(a), nan = label_new(a), done = label_new(a);
    Label integer = label_new(a);
    a_fcvtzs_w(a, 16, f);
    a_scvtf_w(a, 7, 16);
    a_fcmp(a, 7, f);
    a_bcc(a, CC_NE, is_double);
    a_cbnz(a, 0, 16, integer);
    a_fmov_xd(a, 16, f);
    a_cbnz(a, 1, 16, is_double);
    bind(a, integer);
    a_tag_int(a, g, 16);
    a_b(a, done);
    bind(a, is_double);
    a_bcc(a, CC_VS, nan);
    a_fmov_xd(a, g, f);
    a_sub(a, 1, g, g, X_TAG);
    a_b(a, done);
    bind(a, nan);
    a_imm(a, g, 0x7FF8000000000000ull + JS_DOUBLE_OFFSET);
    bind(a, done);
}

/**
 * Store what is held of one bytecode register to memory.
 * @param a (Asm*)
 * @param v (const Held*)
 * @return (void)
 */
static void store_held(Asm* a, const Held* v) {
    u32 g = v->g;
    if (v->wide) {
        a_scvtf_x(a, 7, g);
        a_fmov_xd(a, 17, 7);
        a_sub(a, 1, 17, 17, X_TAG);
        g = 17;
    } else if (g != NOREG && v->raw) {
        a_tag_int(a, 17, g);
        g = 17;
    } else if (g == NOREG && v->known) {
        a_imm(a, 17, v->k);
        g = 17;
    } else if (g == NOREG) {
        box_f64(a, 17, v->f);
        g = 17;
    }
    a_str(a, 3, g, X_REGS, MEM(v->reg));
}

/**
 * Store every held register that memory does not have and that is still needed.
 * @param j (Jit*)
 * @param h (const Holding*)
 * @param live (const u64*)
 * @return (void)
 */
void emit_store_all(Jit* j, const Holding* h, const u64* live) {
    for (u32 i = 0; i < h->n; i++)
        if (h->v[i].dirty && reg_in(live, h->v[i].reg))
            store_held(&j->a, &h->v[i]);
}

/**
 * Store held registers that memory does not have, of n neighbours from first on.
 * @param j (Jit*)
 * @param h (const Holding*)
 * @param first (u32)
 * @param n (u32)
 * @return (void)
 */
void store_only(Jit* j, const Holding* h, u32 first, u32 n) {
    for (u32 i = 0; i < h->n; i++)
        if (h->v[i].dirty && h->v[i].reg >= first && h->v[i].reg < first + n)
            store_held(&j->a, &h->v[i]);
}

/**
 * Bring memory up to date for the registers in `live`; everything stays held.
 * @param j (Jit*)
 * @param live (const u64*)
 * @return (void)
 */
void write_back(Jit* j, const u64* live) {
    emit_store_all(j, &j->h, live);
    for (u32 i = 0; i < j->h.n; i++)
        if (reg_in(live, j->h.v[i].reg))
            j->h.v[i].dirty = false;
}

/**
 * Drop entry i.
 * @param j (Jit*)
 * @param i (u32)
 * @return (void)
 */
static void drop(Jit* j, u32 i) { j->h.v[i] = j->h.v[--j->h.n]; }

/**
 * Forget what is held of a register, because it is overwritten.
 * @param j (Jit*)
 * @param r (u32)
 * @return (void)
 */
void forget(Jit* j, u32 r) {
    Held* v = held(j, r);
    if (v)
        drop(j, (u32)(v - j->h.v));
}

/**
 * Note that a value is not held any more: of a wide one memory has a double.
 * @param j (Jit*)
 * @param v (const Held*)
 * @return (void)
 */
static void lost(Jit* j, const Held* v) {
    if (v->wide)
        j->t[v->reg] = TY_NUMBER;
}

/**
 * Forget everything; memory has to be up to date.
 * @param j (Jit*)
 * @return (void)
 */
void forget_all(Jit* j) {
    for (u32 i = 0; i < j->h.n; i++)
        lost(j, &j->h.v[i]);
    j->h.n = 0;
}

/**
 * Forget the registers whose value nobody reads any more.
 * @param j (Jit*)
 * @return (void)
 */
void forget_dead(Jit* j) {
    for (u32 i = j->h.n; i--;)
        if (!reg_in(j->live_out, j->h.v[i].reg))
            drop(j, i);
}

/**
 * Forget the machine registers that a C function may overwrite; nothing may be dirty.
 * @param j (Jit*)
 * @return (void)
 */
void forget_scratch(Jit* j) {
    for (u32 i = j->h.n; i--;) {
        Held* v = &j->h.v[i];
        if (v->g != NOREG && !(GPRS_KEPT >> v->g & 1)) {
            lost(j, v);
            v->g   = NOREG;
            v->raw = v->wide = false;
        }
        if (v->f != NOREG && !(FPRS_KEPT >> v->f & 1))
            v->f = NOREG;
        if (v->g == NOREG && v->f == NOREG && !v->known)
            drop(j, i);
    }
}

/**
 * Tell whether another register is held in the same machine register, and the current instruction
 * has nothing to do with this one: then it can be given up although that is in use.
 * @param j (const Jit*)
 * @param v (const Held*)
 * @return (bool)
 */
static bool is_spare_copy(const Jit* j, const Held* v) {
    bool shared = false;
    for (u32 i = 0; i < j->h.n; i++) {
        const Held* o = &j->h.v[i];
        shared |= o != v && ((v->g != NOREG && o->g == v->g) || (v->f != NOREG && o->f == v->f));
    }
    return shared && !jflow_mentions(j->i, v->reg);
}

/**
 * Give up one held register to make room: dead ones first, then those memory already has.
 * @param j (Jit*)
 * @return (void)
 */
static void evict(Jit* j) {
    u32 best = UINT32_MAX, cost = UINT32_MAX;
    for (u32 i = 0; i < j->h.n; i++) {
        const Held* v = &j->h.v[i];
        if (((v->g != NOREG && j->pinned_g >> v->g & 1) ||
             (v->f != NOREG && j->pinned_f >> v->f & 1)) &&
            !is_spare_copy(j, v))
            continue;
        bool live = reg_in(j->live_in, v->reg) || reg_in(j->live_out, v->reg);
        u32 c     = !live ? 0 : v->g == NOREG && v->f == NOREG ? 9 : v->dirty ? 2 : 1;
        if (c < cost) {
            cost = c;
            best = i;
        }
    }
    if (best == UINT32_MAX)
        panic("jit: out of registers");
    if (cost && j->h.v[best].dirty)
        store_held(&j->a, &j->h.v[best]);
    lost(j, &j->h.v[best]);
    drop(j, best);
    j->bail_ok = false;
}

/**
 * Take a register out of a set of candidates that nothing holds, evicting until there is one.
 * @param j (Jit*)
 * @param all (u32)
 * @param fp (bool)
 * @return (u32)
 */
static u32 take(Jit* j, u32 all, bool fp) {
    for (;;) {
        u32 used = fp ? j->pinned_f : j->pinned_g;
        for (u32 i = 0; i < j->h.n; i++) {
            u8 m = fp ? j->h.v[i].f : j->h.v[i].g;
            if (m != NOREG)
                used |= 1u << m;
        }
        if (all & ~used)
            return (u32)__builtin_ctz(all & ~used);
        evict(j);
    }
}

/**
 * Take a general register for the current instruction.
 * @param j (Jit*)
 * @return (u32)
 */
u32 new_g(Jit* j) {
    u32 g = take(j, GPRS, false);
    j->pinned_g |= 1u << g;
    return g;
}

/**
 * Take a floating point register for the current instruction.
 * @param j (Jit*)
 * @return (u32)
 */
u32 new_f(Jit* j) {
    u32 f = take(j, FPRS, true);
    j->pinned_f |= 1u << f;
    return f;
}

/**
 * Start holding a register.
 * @param j (Jit*)
 * @param r (u32)
 * @return (Held*)
 */
static Held* hold(Jit* j, u32 r) {
    forget(j, r);
    while (j->h.n == JIT_CACHE)
        evict(j);
    Held* v = &j->h.v[j->h.n++];
    *v      = (Held){.reg = (u8)r, .g = NOREG, .f = NOREG};
    return v;
}

/**
 * Get a value into a general register: boxed, or an integer that may lack its tag.
 * @param j (Jit*)
 * @param r (u32)
 * @return (u32)
 */
u32 use_any(Jit* j, u32 r) {
    Held* v = held(j, r);
    if (v && v->g != NOREG) {
        j->pinned_g |= 1u << v->g;
        return v->g;
    }
    if (v && v->f != NOREG)
        j->pinned_f |= 1u << v->f;
    u32 g = new_g(j);
    v     = held(j, r);
    if (!v) {
        v = hold(j, r);
        a_ldr(&j->a, 3, g, X_REGS, MEM(r));
    } else if (v->known)
        a_imm(&j->a, g, v->k);
    else
        box_f64(&j->a, g, v->f);
    v->g   = (u8)g;
    v->raw = false;
    return g;
}

/**
 * Get a boxed value into a general register.
 * @param j (Jit*)
 * @param r (u32)
 * @return (u32)
 */
u32 use_box(Jit* j, u32 r) {
    u32 g   = use_any(j, r);
    Held* v = held(j, r);
    if (v->raw) {
        a_tag_int(&j->a, g, g);
        for (u32 i = 0; i < j->h.n; i++)
            if (j->h.v[i].g == g)
                j->h.v[i].raw = false;
    }
    return g;
}

/**
 * Leave to the interpreter unless a double is an integer other than -0; w16 is that integer.
 * @param j (Jit*)
 * @param f (u32)
 * @param out (Label)
 * @return (void)
 */
static void exact_int(Jit* j, u32 f, Label out) {
    Asm* a   = &j->a;
    Label ok = label_new(a);
    a_fcvtzs_w(a, 16, f);
    a_scvtf_w(a, 7, 16);
    a_fcmp(a, 7, f);
    a_bcc(a, CC_NE, out);
    a_cbnz(a, 0, 16, ok);
    a_fmov_xd(a, 17, f);
    a_cbnz(a, 1, 17, out);
    bind(a, ok);
}

/**
 * Get an integer into the low half of a general register; anything else leaves.
 * @param j (Jit*)
 * @param r (u32)
 * @return (u32)
 */
u32 use_int(Jit* j, u32 r) {
    Held* v = held(j, r);
    if (v && v->f != NOREG && v->g == NOREG && !v->known) {
        j->pinned_f |= 1u << v->f;
        u32 f = v->f, g = new_g(j);
        exact_int(j, f, bail(j));
        a_movw(&j->a, g, 16);
        return g;
    }
    u32 g = use_any(j, r);
    if (j->t[r] & ~TY_INT) {
        a_cmp(&j->a, 1, g, X_TAG);
        a_bcc(&j->a, CC_LO, bail(j));
    }
    return g;
}

/**
 * Stub: the number was an integer after all.
 * @param j (Jit*)
 * @param s (const Stub*)
 * @return (void)
 */
static void stub_int_to_f64(Jit* j, const Stub* s) {
    a_scvtf_w(&j->a, s->a, s->b);
    a_b(&j->a, s->back);
}

/**
 * Convert a boxed number to a double; a value that need not be a number leaves first.
 * @param j (Jit*)
 * @param f (u32)
 * @param g (u32)
 * @param t (Types)
 * @return (void)
 */
static void unbox_f64(Jit* j, u32 f, u32 g, Types t) {
    Asm* a = &j->a;
    if (!(t & ~TY_INT)) {
        a_scvtf_w(a, f, g);
        return;
    }
    if (t & ~TY_NUMBER) {
        a_lsri(a, 16, g, 49);
        a_cbz(a, 1, 16, bail(j));
    }
    if (t & TY_INT) {
        Stub* s = new_stub(j, stub_int_to_f64);
        s->a    = f;
        s->b    = g;
        a_cmp(a, 1, g, X_TAG);
        a_bcc(a, CC_HS, s->at);
        a_add(a, 1, 16, g, X_TAG);
        a_fmov_dx(a, f, 16);
        bind(a, s->back);
    } else {
        a_add(a, 1, 16, g, X_TAG);
        a_fmov_dx(a, f, 16);
    }
}

/**
 * Get a number as a double into a floating point register; anything else leaves.
 * @param j (Jit*)
 * @param r (u32)
 * @return (u32)
 */
u32 use_f64(Jit* j, u32 r) {
    Held* v = held(j, r);
    if (v && v->f != NOREG) {
        j->pinned_f |= 1u << v->f;
        return v->f;
    }
    if (v && v->known && js_is_number(v->k)) {
        u32 f = new_f(j);
        f64 d = js_as_number(v->k);
        u64 bits;
        memcpy(&bits, &d, 8);
        a_imm(&j->a, 16, bits);
        a_fmov_dx(&j->a, f, 16);
        if ((v = held(j, r)))
            v->f = (u8)f;
        return f;
    }
    u32 g = use_any(j, r), f = new_f(j);
    unbox_f64(j, f, g, j->t[r]);
    held(j, r)->f = (u8)f;
    return f;
}

/**
 * Stub: ToInt32 of a double that arrived boxed.
 * @param j (Jit*)
 * @param s (const Stub*)
 * @return (void)
 */
static void stub_f64_to_i32(Jit* j, const Stub* s) {
    Asm* a = &j->a;
    if (s->pc != UINT32_MAX) {
        a_lsri(a, 16, s->b, 49);
        a_cbz(a, 1, 16, s->pc);
    }
    a_add(a, 1, 16, s->b, X_TAG);
    a_fmov_dx(a, 7, 16);
    a_fjcvtzs(a, s->a, 7);
    a_b(a, s->back);
}

/**
 * Get ToInt32 of a number, in tmp unless it is an integer already held; other types leave.
 * @param j (Jit*)
 * @param r (u32)
 * @param tmp (u32)
 * @return (u32)
 */
u32 use_i32(Jit* j, u32 r, u32 tmp) {
    Asm* a  = &j->a;
    Held* v = held(j, r);
    if (!(j->t[r] & ~TY_INT))
        return use_any(j, r);
    if (v && v->f != NOREG) {
        j->pinned_f |= 1u << v->f;
        a_fjcvtzs(a, tmp, v->f);
        return tmp;
    }
    u32 g     = use_any(j, r);
    Label out = j->t[r] & ~TY_NUMBER ? bail(j) : UINT32_MAX;
    Stub* s   = new_stub(j, stub_f64_to_i32);
    s->a      = tmp;
    s->b      = g;
    s->pc     = out;
    a_movw(a, tmp, g);
    a_cmp(a, 1, g, X_TAG);
    a_bcc(a, CC_LO, s->at);
    bind(a, s->back);
    return tmp;
}

/**
 * Leave to the interpreter unless a boxed value is a heap cell.
 * @param j (Jit*)
 * @param g (u32)
 * @param r (u32)
 * @return (void)
 */
void use_ptr(Jit* j, u32 g, u32 r) {
    if (!(j->t[r] & ~TY_PTR))
        return;
    a_not_cell(&j->a, 16, g);
    a_cbnz(&j->a, 1, 16, bail(j));
}

/**
 * Record that a register now has the boxed value in g.
 * @param j (Jit*)
 * @param r (u32)
 * @param g (u32)
 * @return (void)
 */
void def_box(Jit* j, u32 r, u32 g) {
    Held* v  = hold(j, r);
    v->g     = (u8)g;
    v->dirty = true;
}

/**
 * Record that the instruction's result is the integer in the low half of g, with or without a tag.
 * @param j (Jit*)
 * @param r (u32) where it goes
 * @param g (u32)
 * @return (void)
 */
void def_int(Jit* j, u32 r, u32 g) {
    def_box(j, r, g);
    held(j, r)->raw = true;
    j->made_int     = true;
}

/**
 * Record that a register now has the exact 64-bit integer in g, of which only the low half is
 * read unless compiled code leaves.
 * @param j (Jit*)
 * @param r (u32)
 * @param g (u32)
 * @return (void)
 */
void def_wide(Jit* j, u32 r, u32 g) {
    def_int(j, r, g);
    held(j, r)->wide = true;
}

/**
 * Record that a register now has the number in f.
 * @param j (Jit*)
 * @param r (u32)
 * @param f (u32)
 * @return (void)
 */
void def_f64(Jit* j, u32 r, u32 f) {
    Held* v  = hold(j, r);
    v->f     = (u8)f;
    v->dirty = true;
}

/**
 * Record that a register now has a constant.
 * @param j (Jit*)
 * @param r (u32)
 * @param k (JSValue)
 * @return (void)
 */
void def_const(Jit* j, u32 r, JSValue k) {
    Held* v  = hold(j, r);
    v->k     = k;
    v->known = true;
    v->dirty = true;
}

/**
 * Record that a register now has the value of another one.
 * @param j (Jit*)
 * @param r (u32)
 * @param from (u32)
 * @return (void)
 */
void def_copy(Jit* j, u32 r, u32 from) {
    if (r == from)
        return;
    Held* s = held(j, from);
    if (!s) {
        use_any(j, from);
        s = held(j, from);
    }
    if (s->g != NOREG)
        j->pinned_g |= 1u << s->g;
    if (s->f != NOREG)
        j->pinned_f |= 1u << s->f;
    Held copy   = *s;
    copy.reg    = (u8)r;
    copy.dirty  = true;
    *hold(j, r) = copy;
}

/**
 * Stub: write everything back and let the interpreter do the instruction.
 * @param j (Jit*)
 * @param s (const Stub*)
 * @return (void)
 */
void stub_bail(Jit* j, const Stub* s) {
    emit_store_all(j, &s->before, s->live);
    a_imm(&j->a, 0, (u64)(uintptr_t)(j->c->bc + jit_origin(&j->f, s->pc)));
    a_b(&j->a, j->tail_bail);
}

/**
 * Return the exit for the current instruction, making it when what is held has changed.
 * @param j (Jit*)
 * @return (Label)
 */
Label bail(Jit* j) {
    if (!j->bail_ok) {
        j->bail    = j->i.fallback ? give_up(j, true) : new_stub(j, stub_bail)->at;
        j->bail_ok = true;
    }
    return j->bail;
}
