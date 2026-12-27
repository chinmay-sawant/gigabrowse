#include "jit_emit.h"
#include "typed.h"

typedef struct Cache {
    u32 base, off;
    IC* ic;
} Cache;

/**
 * Address the inline cache with the given number; x7 may become its base.
 * @param j (Jit*)
 * @param n (u32)
 * @return (Cache)
 */
static Cache cache_at(Jit* j, u32 n) {
    u32 off = n * sizeof(IC);
    Cache c = {X_ICS, off, &j->i.c->ics[n]};
    if (j->i.fallback) {
        a_imm(&j->a, 7, (u64)(uintptr_t)c.ic);
        c.base = 7;
        c.off  = 0;
        return c;
    }
    if (off + sizeof(IC) > 16000) {
        a_addhi(&j->a, 7, X_ICS, off >> 12);
        c.base = 7;
        c.off  = off & 4095;
    }
    return c;
}

/**
 * Index of the inline cache of the current instruction, whose operand is number `unit`.
 * @param j (Jit*)
 * @param unit (u32)
 * @return (u32)
 */
static u32 cache_index(Jit* j, u32 unit) { return (u32)(j->i.p[0] >> 8) << 16 | j->i.p[unit]; }

/**
 * Leave to `out` unless the cache holds the shape of o; x0 is the shape. w2 becomes the slot when
 * the kind matches, else it goes to `out` as well.
 * @param j (Jit*)
 * @param o (u32)
 * @param c (Cache)
 * @param kind (IcKind)
 * @param out (Label)
 * @return (void)
 */
static void check_shape(Jit* j, u32 o, Cache c, IcKind kind, Label out) {
    Asm* a = &j->a;
    a_ldr(a, 3, 0, o, OFF(JSObject, shape));
    a_ldr(a, 3, 1, c.base, c.off + OFF(IC, shape));
    a_cmp(a, 1, 0, 1);
    a_bcc(a, CC_NE, out);
    _Static_assert(offsetof(IC, epoch) == 28, "slot and kind are the word before");
    a_ldr(a, 2, 2, c.base, c.off + OFF(IC, epoch) - 4);
    a_lsri32(a, 3, 2, 24);
    a_cmpi(a, 0, 3, kind);
    a_bcc(a, CC_NE, out);
    a_ubfx(a, 2, 2, 0, 24);
}

/**
 * Give a shape or the code of a function a place behind the code.
 * @param j (Jit*)
 * @param cell (const void*)
 * @return (Label)
 */
Label shape_at(Jit* j, const void* cell) {
    for (size_t i = 0; i < j->shapes.n; i++)
        if (j->shapes.p[i].cell == cell)
            return j->shapes.p[i].at;
    vec_push(&j->shapes, ((ShapeAt){label_new(&j->a), cell}));
    return vec_last(&j->shapes).at;
}

/**
 * Leave to `out` unless o has the shape for which its own property was found last, so that the slot
 * need not be looked up. x3 becomes the address of the slots, unless there is no such shape; then
 * the cache decides at run time and w2 is the slot.
 * @param j (Jit*)
 * @param o (u32)
 * @param c (Cache)
 * @param out (Label)
 * @return (bool) whether the slot is c.ic->slot
 */
static bool own_slots(Jit* j, u32 o, Cache c, Label out) {
    Asm* a     = &j->a;
    bool known = c.ic->kind == IC_OWN && c.ic->slot < 4096 && j->c->jit_tries < JIT_SHAPES;
    if (known) {
        a_ldr(a, 3, 0, o, OFF(JSObject, shape));
        a_ldr_at(a, 1, shape_at(j, c.ic->shape));
        a_cmp(a, 1, 0, 1);
        a_bcc(a, CC_NE, out);
    } else
        check_shape(j, o, c, IC_OWN, out);
    a_ldr(a, 3, 3, o, OFF(JSObject, slots));
    return known;
}

/**
 * Leave to `out` when a prototype has changed since the cache was filled.
 * @param j (Jit*)
 * @param c (Cache)
 * @param out (Label)
 * @return (void)
 */
static void check_epoch(Jit* j, Cache c, Label out) {
    Asm* a = &j->a;
    a_ldr(a, 2, 3, c.base, c.off + OFF(IC, epoch));
    a_ldr(a, 2, 4, X_RT, OFF(JSRuntime, epoch));
    a_cmp(a, 0, 3, 4);
    a_bcc(a, CC_NE, out);
}

/**
 * Compile the forms of GETFIELD and GETMETH.
 * @param j (Jit*)
 * @return (void)
 */
void emit_property_get(Jit* j) {
    Asm* a      = &j->a;
    u32 dst_reg = j->i.p[1], o_reg = j->i.p[2], op = j->i.op;
    bool method = op == OP_GETMETH || op == OP_GETMETH1 || op == OP_GETMETH2 || op == OP_GETMETH3;
    IC* ic      = &j->i.c->ics[cache_index(j, 3)];
    Call call   = {jh_get_field, {WORD(j->c->script->cx), WORD(ic), VALUE(o_reg)}, RES_VALUE};
    JSValue sp  = j->c->script->cx->in[I_StringPrototype];
    u32 dst;
    if (ic->kind == IC_NONE)
        op = method ? OP_GETMETH2 : OP_GETFIELD1;
    if (op == OP_GETFIELD || op == OP_GETMETH || (op == OP_GETMETH3 && !v_obj(sp))) {
        if (op == OP_GETMETH3)
            use_ptr(j, use_box(j, o_reg), o_reg);
        call_helper(j, call);
        dst = new_g(j);
        a_mov(a, dst, 0);
    } else {
        u32 o = use_box(j, o_reg), from = o;
        use_ptr(j, o, o_reg);
        dst       = new_g(j);
        u32 st    = slow_call(j, call, dst);
        Label out = slow_label(j, st);
        Cache c   = cache_at(j, cache_index(j, 3));
        if (op != OP_GETMETH3)
            probe_lookup(j, st, o, NOREG);
        if (op == OP_GETMETH3) {
            a_ldr(a, 0, 0, o, OFF(Cell, type));
            a_cmpi(a, 0, 0, T_STRING);
            a_bcc(a, CC_NE, out);
            a_imm(a, 5, sp);
            from = 5;
        }
        bool known = false;
        if (op == OP_GETFIELD2 || op == OP_GETMETH2) {
            check_shape(j, from, c, IC_PROTO, out);
            check_epoch(j, c, out);
            a_ldr(a, 3, 5, c.base, c.off + OFF(IC, holder));
            a_ldr(a, 3, 3, 5, OFF(JSObject, slots));
        } else
            known = own_slots(j, from, c, out);
        if (known) {
            count_misses(j, st);
            a_ldr(a, 3, dst, 3, c.ic->slot * 8);
        } else
            a_ldrx(a, 3, dst, 3, 2);
        a_cbz(a, 1, dst, out);
        rejoin(j, st);
    }
    if (method)
        def_copy(j, dst_reg + 1, o_reg);
    def_box(j, dst_reg, dst);
}

/**
 * Store a value in a new property: the cache knows the shape that comes next.
 * @param j (Jit*)
 * @param o (u32)
 * @param v (u32)
 * @param c (Cache)
 * @param checked (bool)
 * @param out (Label)
 * @return (void)
 */
static void add_property(Jit* j, u32 o, u32 v, Cache c, bool checked, Label out) {
    Asm* a = &j->a;
    check_shape(j, o, c, IC_ADD, out);
    if (checked)
        check_epoch(j, c, out);
    a_ldr(a, 3, 3, o, 0);
    a_ubfx(a, 4, 3, 24, 8);
    a_imm(a, 5, (checked ? OF_NOEXT | OF_ISPROTO : 0) | OF_INLINE);
    a_and(a, 0, 4, 4, 5);
    a_cmpi(a, 0, 4, OF_INLINE);
    a_bcc(a, CC_NE, out);
    a_ubfx(a, 3, 3, 32, 8);
    a_ldr(a, 2, 4, 0, OFF(Shape, n));
    a_cmp(a, 0, 4, 3);
    a_bcc(a, CC_HS, out);
    a_ldr(a, 3, 5, c.base, c.off + OFF(IC, next));
    a_ldr(a, 3, 6, o, OFF(JSObject, slots));
    a_str(a, 3, 5, o, OFF(JSObject, shape));
    a_strx(a, 3, v, 6, 4);
}

/**
 * Compile the forms of PUTFIELD, and INITFIELD.
 * @param j (Jit*)
 * @return (void)
 */
void emit_property_put(Jit* j) {
    Asm* a    = &j->a;
    u32 o_reg = j->i.p[1], v_reg = j->i.p[2], op = j->i.op;
    IC* ic = &j->i.c->ics[cache_index(j, 3)];
    if (op == OP_INITFIELD && emit_literal_field(j))
        return;
    Call call = {
        jh_put_field,
        {WORD(j->c->script->cx), WORD(ic), VALUE(o_reg), VALUE(v_reg), WORD(j->i.c->strict)},
        RES_NEGATIVE};
    if (op == OP_INITFIELD)
        call = (Call){jh_init_field,
                      {WORD(j->c->script->cx), WORD(ic), VALUE(o_reg), VALUE(v_reg)},
                      RES_ZERO};
    if (op == OP_PUTFIELD) {
        call_helper(j, call);
        return;
    }
    u32 o = use_box(j, o_reg), v = use_box(j, v_reg);
    if (op != OP_INITFIELD)
        use_ptr(j, o, o_reg);
    u32 st    = slow_call(j, call, NOREG);
    Label out = slow_label(j, st);
    Cache c   = cache_at(j, cache_index(j, 3));
    if (op != OP_INITFIELD)
        probe_lookup(j, st, o, v);
    if (op == OP_PUTFIELD1) {
        if (own_slots(j, o, c, out)) {
            count_misses(j, st);
            a_str(a, 3, v, 3, c.ic->slot * 8);
        } else
            a_strx(a, 3, v, 3, 2);
    } else
        add_property(j, o, v, c, op == OP_PUTFIELD2, out);
    rejoin(j, st);
}

/**
 * Compile GETPRIV, PUTPRIV and DEFPRIV.
 * @param j (Jit*)
 * @return (void)
 */
void emit_private(Jit* j) {
    Asm* a       = &j->a;
    const u16* p = j->i.p;
    Arg cx       = WORD(j->c->script->cx);
    bool get = j->i.op == OP_GETPRIV, def = j->i.op == OP_DEFPRIV;
    if (def && p[4] == 0xFFFF) {
        call_helper(j, (Call){jh_def_priv,
                              {cx, VALUE(p[1]), VALUE(p[2]), VALUE(p[3]), WORD(j->i.x)},
                              RES_ZERO});
        return;
    }
    u32 n = def ? p[4] : cache_index(j, 4), o_reg = p[get ? 2 : 1], k_reg = p[get ? 3 : 2];
    Arg ic    = WORD(&j->i.c->ics[n]);
    Call call = {jh_get_priv, {cx, ic, VALUE(o_reg), VALUE(k_reg)}, RES_VALUE};
    if (!get)
        call = (Call){def ? (void*)jh_def_priv_field : (void*)jh_put_priv,
                      {cx, ic, VALUE(o_reg), VALUE(k_reg), VALUE(p[3]), WORD(j->i.x)},
                      RES_ZERO};
    u32 o = use_box(j, o_reg), k = use_box(j, k_reg);
    u32 v = get ? new_g(j) : use_box(j, p[3]);
    use_ptr(j, o, o_reg);
    u32 st    = slow_call(j, call, get ? v : NOREG);
    Label out = slow_label(j, st);
    Cache c   = cache_at(j, n);
    a_ldr(a, 3, 0, c.base, c.off + OFF(IC, key));
    a_cmp(a, 1, 0, k);
    a_bcc(a, CC_NE, out);
    if (def)
        add_property(j, o, v, c, true, out);
    else {
        check_shape(j, o, c, IC_OWN, out);
        a_ldr(a, 3, 3, o, OFF(JSObject, slots));
        if (get)
            a_ldrx(a, 3, v, 3, 2);
        else
            a_strx(a, 3, v, 3, 2);
    }
    rejoin(j, st);
    if (get)
        def_box(j, p[1], v);
}

/**
 * Compile GETLEN: arrays and strings in place.
 * @param j (Jit*)
 * @return (void)
 */
void emit_length(Jit* j) {
    Asm* a    = &j->a;
    u32 o_reg = j->i.p[2];
    IC* ic    = &j->i.c->ics[cache_index(j, 3)];
    u32 o = use_box(j, o_reg), dst = new_g(j);
    Call call = {jh_get_len, {WORD(j->c->script->cx), WORD(ic), VALUE(o_reg)}, RES_VALUE};
    u32 st    = slow_call(j, call, dst);
    Label out = slow_label(j, st), other = label_new(a), tag = label_new(a);
    if (j->t[o_reg] & ~TY_PTR) {
        a_not_cell(a, 0, o);
        a_cbnz(a, 1, 0, out);
    }
    a_ldr(a, 2, 0, o, 0);
    a_andi(a, 1, 0, 0xFF00FF, 1);
    a_imm(a, 2, (u32)C_ARRAY << 16 | T_OBJECT);
    a_cmp(a, 0, 1, 2);
    a_bcc(a, CC_NE, other);
    a_ldr(a, 2, 3, o, OFF(JSObject, len));
    a_cmpi(a, 0, 3, 0);
    a_bcc(a, CC_LT, out);
    a_b(a, tag);
    bind(a, other);
    if (ic->kind == IC_GETTER) {
        Label no = label_new(a);
        a_imm(a, 2, (u32)C_TYPEDARRAY << 16 | T_OBJECT);
        a_cmp(a, 0, 1, 2);
        a_bcc(a, CC_NE, no);
        emit_typed_length(a, ic, o, 3, out);
        a_b(a, tag);
        bind(a, no);
        a_ldr(a, 2, 0, o, 0);
    }
    a_ubfx(a, 0, 0, 0, 8);
    a_cmpi(a, 0, 0, T_STRING);
    a_bcc(a, CC_NE, out);
    a_ldr(a, 2, 3, o, OFF(Cell, aux));
    bind(a, tag);
    a_tag_int(a, dst, 3);
    rejoin(j, st);
    def_box(j, j->i.p[1], dst);
}

/**
 * Check a typed array and an index; x5 becomes the address of its first element.
 * @param j (Jit*)
 * @param o (u32)
 * @param o_reg (u32)
 * @param k (u32)
 * @param type (u32)
 * @return (void)
 */
static void check_typed(Jit* j, u32 o, u32 o_reg, u32 k, u32 type) {
    Asm* a    = &j->a;
    Label out = bail(j);
    use_ptr(j, o, o_reg);
    a_ldr(a, 2, 0, o, 0);
    a_andi(a, 0, 0, 0xFF00FF, 1);
    a_imm(a, 1, (u32)C_TYPEDARRAY << 16 | T_OBJECT);
    a_cmp(a, 0, 0, 1);
    a_bcc(a, CC_NE, out);
    a_ldr(a, 0, 1, o, OFF(JSTyped, type));
    a_cmpi(a, 0, 1, type);
    a_bcc(a, CC_NE, out);
    a_movw(a, 2, k);
    a_ldr(a, 3, 1, o, OFF(JSTyped, len));
    a_cmp(a, 1, 2, 1);
    a_bcc(a, CC_HS, out);
    a_ldr(a, 3, 3, o, OFF(JSTyped, buf));
    a_ldr(a, 3, 4, o, OFF(JSTyped, end));
    a_ldr(a, 3, 5, 3, OFF(JSBuffer, len));
    a_cmp(a, 1, 4, 5);
    a_bcc(a, CC_HI, out);
    a_ldr(a, 3, 5, 3, OFF(JSBuffer, data));
    a_ldr(a, 3, 4, o, OFF(JSTyped, off));
    a_add(a, 1, 5, 5, 4);
}

/**
 * Load an element of a typed array as the result of the instruction.
 * @param j (Jit*)
 * @param type (u32)
 * @param base (u32)
 * @param k (u32)
 * @return (void)
 */
void emit_typed_load(Jit* j, u32 type, u32 base, u32 k) {
    Asm* a = &j->a;
    if (jflow_elem_type(j->i.x) == TY_INT) {
        u32 dst = new_g(j);
        if (type == JS_I8 || type == JS_I16)
            a_ldrsx(a, type == JS_I16, dst, base, k);
        else
            a_ldrx(a, type == JS_U16 ? 1 : type == JS_I32 ? 2 : 0, dst, base, k);
        def_int(j, j->i.p[1], dst);
        return;
    }
    u32 f = new_f(j);
    if (type == JS_F64)
        a_ldrdx(a, f, base, k);
    else if (type == JS_F32) {
        a_ldrfx(a, f, base, k);
        a_fcvt_ds(a, f, f);
    } else {
        a_ldrx(a, 2, 1, base, k);
        a_ucvtf_w(a, f, 1);
    }
    def_f64(j, j->i.p[1], f);
}

/**
 * Compile a read from a typed array of a known type.
 * @param j (Jit*)
 * @param type (u32)
 * @return (void)
 */
static void typed_get(Jit* j, u32 type) {
    u32 o_reg = j->i.p[2];
    u32 o = use_box(j, o_reg), k = use_int(j, j->i.p[3]);
    check_typed(j, o, o_reg, k, type);
    emit_typed_load(j, type, 5, 2);
}

/**
 * Leave to `out` unless o has plain dense elements and one at index k; x2 becomes the elements.
 * @param j (Jit*)
 * @param o (u32)
 * @param k (u32)
 * @param write (bool)
 * @param out (Label)
 * @return (void)
 */
static void check_dense(Jit* j, u32 o, u32 k, bool write, Label out) {
    Asm* a = &j->a;
    a_ldr(a, 3, 0, o, 0);
    a_imm(a, 1,
          0xFF | (u64)(OF_EXOTIC | OF_SPARSE) << 24 |
              (write ? (u64)OF2_ELEMS_FROZEN << (8 * offsetof(Cell, flags2)) : 0));
    a_and(a, 1, 0, 0, 1);
    a_cmpi(a, 1, 0, T_OBJECT);
    a_bcc(a, CC_NE, out);
    a_ldr(a, 2, 1, o, OFF(JSObject, nelems));
    a_cmp(a, 0, k, 1);
    a_bcc(a, CC_HS, out);
    a_ldr(a, 3, 2, o, OFF(JSObject, elems));
    a_ldrx(a, 3, 3, 2, k);
    a_cbz(a, 1, 3, out);
}

/**
 * Compile GETELEM.
 * @param j (Jit*)
 * @return (void)
 */
void emit_element_get(Jit* j) {
    Asm* a    = &j->a;
    u32 o_reg = j->i.p[2], k_reg = j->i.p[3], dst;
    Call call = {jh_get_elem, {WORD(j->c->script->cx), VALUE(o_reg), VALUE(k_reg)}, RES_VALUE};
    if (jflow_elem_any(j->i.x, j->t[o_reg], j->t[k_reg])) {
        call_helper(j, call);
        dst = new_g(j);
        a_mov(a, dst, 0);
    } else if (j->i.x == FB_ELEM_STRING) {
        emit_character(j, o_reg, k_reg, JI_CHAR_AT);
        return;
    } else if (j->i.x) {
        typed_get(j, j->i.x - 1u);
        return;
    } else {
        u32 o = use_box(j, o_reg), k = use_int(j, k_reg);
        use_ptr(j, o, o_reg);
        dst    = new_g(j);
        u32 st = slow_call(j, call, dst);
        check_dense(j, o, k, false, slow_label(j, st));
        a_mov(a, dst, 3);
        rejoin(j, st);
    }
    def_box(j, j->i.p[1], dst);
}

/**
 * Get the value that emit_typed_store takes: a double or an integer.
 * @param j (Jit*)
 * @param type (u32)
 * @param r (u32)
 * @return (u32)
 */
u32 use_typed_value(Jit* j, u32 type, u32 r) {
    if (type >= JS_F32)
        return use_f64(j, r);
    if (type != JS_U8C)
        return use_i32(j, r, 6);
    Asm* a = &j->a;
    u32 v  = 6;
    if (j->t[r] & ~TY_INT)
        a_fcvtns_w(a, 6, use_f64(j, r));
    else
        v = use_any(j, r);
    a_cmpi(a, 0, v, 0);
    a_csel(a, 0, 6, v, XZR, CC_GT);
    a_movz(a, 0, 255, 0);
    a_cmp(a, 0, 6, 0);
    a_csel(a, 0, 6, 6, 0, CC_LT);
    return 6;
}

/**
 * Store an element of a typed array.
 * @param j (Jit*)
 * @param type (u32)
 * @param base (u32)
 * @param k (u32)
 * @param v (u32)
 * @return (void)
 */
void emit_typed_store(Jit* j, u32 type, u32 base, u32 k, u32 v) {
    Asm* a = &j->a;
    if (type == JS_F64)
        a_strdx(a, v, base, k);
    else if (type == JS_F32) {
        a_fcvt_sd(a, 0, v);
        a_strfx(a, 0, base, k);
    } else
        a_strx(a, type == JS_I32 || type == JS_U32 ? 2 : type == JS_I16 || type == JS_U16, v, base,
               k);
}

/**
 * Compile a write to a typed array of a known type.
 * @param j (Jit*)
 * @param type (u32)
 * @return (void)
 */
static void typed_put(Jit* j, u32 type) {
    u32 o_reg = j->i.p[1];
    u32 o = use_box(j, o_reg), k = use_int(j, j->i.p[2]), v = use_typed_value(j, type, j->i.p[3]);
    check_typed(j, o, o_reg, k, type);
    emit_typed_store(j, type, 5, 2, v);
}

/**
 * Compile PUTELEM.
 * @param j (Jit*)
 * @return (void)
 */
void emit_element_put(Jit* j) {
    u32 o_reg = j->i.p[1], k_reg = j->i.p[2], v_reg = j->i.p[3];
    Call call = {
        jh_put_elem,
        {WORD(j->c->script->cx), VALUE(o_reg), VALUE(k_reg), VALUE(v_reg), WORD(j->i.c->strict)},
        RES_NEGATIVE};
    if (jflow_elem_any(j->i.x, j->t[o_reg], j->t[k_reg]) ||
        (j->i.x && !(j->t[v_reg] & TY_NUMBER))) {
        if (!jflow_elem_any(j->i.x, j->t[o_reg], j->t[k_reg])) {
            use_ptr(j, use_box(j, o_reg), o_reg);
            use_int(j, k_reg);
        }
        call_helper(j, call);
        return;
    }
    if (j->i.x) {
        typed_put(j, j->i.x - 1u);
        return;
    }
    u32 o = use_box(j, o_reg), k = use_int(j, k_reg), v = use_box(j, v_reg);
    use_ptr(j, o, o_reg);
    u32 st = slow_call(j, call, NOREG);
    check_dense(j, o, k, true, slow_label(j, st));
    a_strx(&j->a, 3, v, 2, k);
    rejoin(j, st);
}

/**
 * Compile GETGLOBAL, TYPEOFGLOBAL and PUTGLOBAL: a lexical variable or a property of the global
 * object.
 * @param j (Jit*)
 * @return (void)
 */
void emit_global(Jit* j) {
    Asm* a   = &j->a;
    bool put = j->i.op == OP_PUTGLOBAL;
    u32 reg = j->i.p[1], n = cache_index(j, 2);
    IC* ic       = &j->i.c->ics[n];
    JSValue same = jflow_constant(j->i);
    if (same) {
        def_const(j, reg, same);
        return;
    }
    Call call = {jh_get_global,
                 {WORD(j->c->script->cx), WORD(ic), WORD(j->i.op == OP_TYPEOFGLOBAL)},
                 RES_VALUE};
    if (put)
        call = (Call){jh_put_global,
                      {WORD(j->c->script->cx), WORD(ic), VALUE(reg), WORD(j->i.c->strict)},
                      RES_ZERO};
    IcKind kind = ic->kind;
    if (kind == IC_NONE) {
        JSContext* cx = j->c->script->cx;
        kind          = cx->lex && hash_find(cx->rt, cx->lex, ic->key) ? IC_BOX : IC_OWN;
    }
    if (kind != IC_BOX && kind != IC_OWN) {
        call_helper(j, call);
        if (!put) {
            u32 dst = new_g(j);
            a_mov(a, dst, 0);
            def_box(j, reg, dst);
        }
        return;
    }
    u32 v     = put ? use_box(j, reg) : new_g(j);
    u32 st    = slow_call(j, call, put ? NOREG : v);
    Label out = slow_label(j, st);
    Cache c   = cache_at(j, n);
    u32 base = 5, off = OFF(Box, v);
    if (kind == IC_BOX) {
        if (ic->kind == IC_BOX)
            a_imm(a, 5, (u64)(uintptr_t)ic->box);
        else {
            a_ldr(a, 2, 1, c.base, c.off + OFF(IC, epoch) - 4);
            a_lsri32(a, 1, 1, 24);
            a_cmpi(a, 0, 1, IC_BOX);
            a_bcc(a, CC_NE, out);
            a_ldr(a, 3, 5, c.base, c.off + OFF(IC, box));
        }
        a_ldr(a, 3, 3, base, off);
        a_cbz(a, 1, 3, out);
        if (put)
            a_str(a, 3, v, base, off);
        else
            a_mov(a, v, 3);
    } else {
        a_imm(a, 5, (u64)(uintptr_t)j->c->script->cx->global);
        check_shape(j, 5, c, IC_OWN, out);
        check_epoch(j, c, out);
        a_ldr(a, 3, 3, 5, OFF(JSObject, slots));
        if (put)
            a_strx(a, 3, v, 3, 2);
        else
            a_ldrx(a, 3, v, 3, 2);
    }
    rejoin(j, st);
    if (!put)
        def_box(j, reg, v);
}

/**
 * Compile GETENV, GETENVC, PUTENV and PUTENVC: a captured variable some environments up.
 * @param j (Jit*)
 * @return (void)
 */
void emit_captured(Jit* j) {
    Asm* a       = &j->a;
    const u16* p = j->i.p;
    bool put     = j->i.op == OP_PUTENV || j->i.op == OP_PUTENVC;
    bool tdz     = j->i.op == OP_GETENVC || j->i.op == OP_PUTENVC;
    u32 env = use_box(j, put ? p[1] : p[2]), slot = OFF(Env, v) + 8u * (put ? p[2] : p[3]);
    u32 v     = put ? use_box(j, p[3]) : new_g(j);
    Label out = tdz ? bail(j) : 0;
    for (u32 hops = j->i.x; hops; hops--) {
        a_ldr(a, 3, 5, env, OFF(Env, parent));
        env = 5;
    }
    if (slot > 32000) {
        a_addhi(a, 5, env, slot >> 12);
        slot &= 4095;
        env = 5;
    }
    if (!put) {
        a_ldr(a, 3, 3, env, slot);
        if (tdz)
            a_cbz(a, 1, 3, out);
        a_mov(a, v, 3);
        def_box(j, p[1], v);
        return;
    }
    if (tdz) {
        a_ldr(a, 3, 3, env, slot);
        a_cbz(a, 1, 3, out);
    }
    a_str(a, 3, v, env, slot);
}
