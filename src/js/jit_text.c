#include "jit_emit.h"

/**
 * Turn a character code into what the instruction gives: a string for charAt and s[i].
 * @param j (Jit*)
 * @param id (JitIntrinsic)
 * @param dst (u32) has the code
 * @param other (Label) where characters go that have no string of their own yet
 * @return (void)
 */
static void finish_character(Jit* j, JitIntrinsic id, u32 dst, Label other) {
    Asm* a = &j->a;
    if (id == JI_CHAR_CODE_ANY)
        a_tag_int(a, dst, dst);
    if (id != JI_CHAR_AT)
        return;
    a_cmpi(a, 0, dst, 256);
    a_bcc(a, CC_HS, other);
    a_imm(a, 0, (u64)(uintptr_t)j->c->script->cx->rt->char_strs);
    a_ldrx(a, 3, dst, 0, dst);
}

/**
 * Note where the result of the instruction is.
 * @param j (Jit*)
 * @param id (JitIntrinsic)
 * @param dst (u32)
 * @return (void)
 */
static void def_character(Jit* j, JitIntrinsic id, u32 dst) {
    if (id == JI_CHAR_CODE_AT)
        def_int(j, j->i.p[1], dst);
    else
        def_box(j, j->i.p[1], dst);
}

/**
 * Load a character code.
 * @param a (Asm*)
 * @param dst (u32)
 * @param at (u32) where the characters are
 * @param k (u32) its index
 * @param wide (u32) a register that is 0 for one byte per character
 * @return (void)
 */
static void load_character(Asm* a, u32 dst, u32 at, u32 k, u32 wide) {
    Label two = label_new(a), done = label_new(a);
    a_cbnz(a, 0, wide, two);
    a_ldrx(a, 0, dst, at, k);
    a_b(a, done);
    bind(a, two);
    a_ldrx(a, 1, dst, at, k);
    bind(a, done);
}

/**
 * Compile charCodeAt, charAt or s[i] for the string in register `self`.
 * @param j (Jit*)
 * @param self (u32)
 * @param index (u32)
 * @param id (JitIntrinsic)
 * @return (void)
 */
void emit_character(Jit* j, u32 self, u32 index, JitIntrinsic id) {
    Asm* a = &j->a;
    u32 s = use_box(j, self), i = use_int(j, index);
    Label out = bail(j);
    use_ptr(j, s, self);
    u32 dst = new_g(j);
    a_ldr(a, 2, 0, s, 0);
    a_ubfx(a, 1, 0, 0, 8);
    a_cmpi(a, 0, 1, T_STRING);
    a_bcc(a, CC_NE, out);
    void* fn = id == JI_CHAR_AT ? (void*)jh_char_at : (void*)jh_char_code;
    u32 st = slow_call(j, (Call){fn, {WORD(j->c->script->cx), VALUE(self), VALUE(index)}, RES_CALM},
                       dst);
    bool leaves = id == JI_CHAR_CODE_AT || j->i.op == OP_GETELEM;
    a_ldr(a, 2, 1, s, OFF(Cell, aux));
    a_cmp(a, 0, i, 1);
    a_bcc(a, CC_HS, leaves ? out : slow_label(j, st));
    a_ubfx(a, 0, 0, 24, 8);
    a_ubfx(a, 1, 0, 1, 1);
    a_cbnz(a, 0, 1, slow_label(j, st));
    a_ldr(a, 3, 2, s, OFF(JSString, base));
    a_ldr(a, 2, 3, s, OFF(JSString, off));
    a_ubfx(a, 1, 0, 2, 1);
    a_cmpi(a, 0, 1, 0);
    a_csel(a, 1, 2, 2, s, CC_NE);
    a_csel(a, 0, 3, 3, XZR, CC_NE);
    a_add(a, 0, 3, 3, i);
    a_addi(a, 1, 2, 2, JSTR_HDR);
    a_ubfx(a, 0, 0, 0, 1);
    load_character(a, dst, 2, 3, 0);
    finish_character(j, id, dst, slow_label(j, st));
    rejoin(j, st);
    def_character(j, id, dst);
}

/**
 * Return the character when the constant in r is a string of one byte, else -1.
 * @param j (Jit*)
 * @param r (u32)
 * @return (i32)
 */
i32 known_character(Jit* j, u32 r) {
    const Held* v = held(j, r);
    if (!v || !v->known || !v_str(v->k) || jstr_len(as_str(v->k)) != 1 || jstr_wide(as_str(v->k)))
        return -1;
    return jstr_l(as_str(v->k))[0];
}

/**
 * Compare the string in r with one that has only the character c; w0 becomes 1 or 0.
 * @param j (Jit*)
 * @param r (u32)
 * @param c (u32)
 * @param holds (Cond) the condition
 * @param equality (bool) what is no such string is not equal, instead of going to `slow`
 * @param slow (Label)
 * @return (void)
 */
void compare_character(Jit* j, u32 r, u32 c, Cond holds, bool equality, Label slow) {
    Asm* a     = &j->a;
    u32 v      = use_box(j, r);
    Label done = label_new(a), other = equality ? done : slow;
    if (equality)
        a_movz(a, 0, 0, 0);
    if (j->t[r] & ~TY_PTR) {
        a_not_cell(a, 1, v);
        a_cbnz(a, 1, 1, other);
    }
    a_ldr(a, 2, 1, v, 0);
    a_ubfx(a, 2, 1, 0, 8);
    a_cmpi(a, 0, 2, T_STRING);
    a_bcc(a, CC_NE, other);
    a_ldr(a, 2, 2, v, OFF(Cell, aux));
    a_cmpi(a, 0, 2, 1);
    a_bcc(a, CC_NE, other);
    a_ubfx(a, 1, 1, 24, 3);
    _Static_assert((SF_WIDE | SF_ROPE | SF_SLICE) == 7, "tested as bits");
    a_cbnz(a, 0, 1, slow);
    a_ldr(a, 0, 1, v, JSTR_HDR);
    a_movz(a, 0, 0, 0);
    a_cmpi(a, 0, 1, c);
    a_cinc(a, 0, 0, holds);
    bind(a, done);
}

/**
 * Jump when o, which may be any value, is a rope. x0 and x1 are lost.
 * @param a (Asm*)
 * @param o (u32)
 * @param rope (Label)
 * @return (void)
 */
void pin_flatten(Asm* a, u32 o, Label rope) {
    Label flat = label_new(a);
    a_not_cell(a, 0, o);
    a_cbnz(a, 1, 0, flat);
    a_ldr(a, 2, 0, o, 0);
    a_imm(a, 1, (u32)SF_ROPE << 24 | 0xFF);
    a_and(a, 0, 0, 0, 1);
    a_imm(a, 1, (u32)SF_ROPE << 24 | T_STRING);
    a_cmp(a, 0, 0, 1);
    a_bcc(a, CC_EQ, rope);
    bind(a, flat);
}

/**
 * Leave to `none` unless String.prototype still has the method that the loop calls.
 * @param a (Asm*)
 * @param cx (JSContext*)
 * @param pin (const JitPin*)
 * @param none (Label)
 * @return (void)
 */
static void check_method(Asm* a, JSContext* cx, const JitPin* pin, Label none) {
    a_imm(a, 2, cx->in[I_StringPrototype]);
    a_imm(a, 3, (u64)(uintptr_t)pin->ic);
    a_ldr(a, 3, 0, 2, OFF(JSObject, shape));
    a_ldr(a, 3, 1, 3, OFF(IC, shape));
    a_cmp(a, 1, 0, 1);
    a_bcc(a, CC_NE, none);
    a_ldr(a, 2, 0, 3, OFF(IC, epoch) - 4);
    a_lsri32(a, 1, 0, 24);
    a_cmpi(a, 0, 1, IC_OWN);
    a_bcc(a, CC_NE, none);
    a_ubfx(a, 0, 0, 0, 24);
    a_ldr(a, 3, 2, 2, OFF(JSObject, slots));
    a_ldrx(a, 3, 2, 2, 0);
    a_not_cell(a, 0, 2);
    a_cbnz(a, 1, 0, none);
    a_ldr(a, 2, 0, 2, 0);
    a_andi(a, 0, 0, 0xFF00FF, 1);
    a_imm(a, 1, (u32)C_NATIVE << 16 | T_OBJECT);
    a_cmp(a, 0, 0, 1);
    a_bcc(a, CC_NE, none);
    a_ldr(a, 0, 0, 2, OFF(JSNativeFn, intrinsic));
    a_cmpi(a, 0, 0, pin->slot);
    a_bcc(a, CC_NE, none);
}

/**
 * Find out where the characters of a flat string are, and how many; bit 32 of n: two bytes each.
 * @param a (Asm*)
 * @param cx (JSContext*)
 * @param pin (const JitPin*)
 * @param o (u32)
 * @param at (u32)
 * @param n (u32)
 * @param none (Label) where to go otherwise
 * @return (void)
 */
void pin_characters(Asm* a, JSContext* cx, const JitPin* pin, u32 o, u32 at, u32 n, Label none) {
    if (pin->ic)
        check_method(a, cx, pin, none);
    a_ldr(a, 2, 0, o, 0);
    a_ubfx(a, 1, 0, 0, 8);
    a_cmpi(a, 0, 1, T_STRING);
    a_bcc(a, CC_NE, none);
    a_ubfx(a, 1, 0, 25, 1);
    a_cbnz(a, 0, 1, none);
    a_ubfx(a, 4, 0, 24, 1);
    a_ubfx(a, 1, 0, 26, 1);
    a_ldr(a, 2, 5, o, OFF(Cell, aux));
    a_ldr(a, 3, 2, o, OFF(JSString, base));
    a_ldr(a, 2, 3, o, OFF(JSString, off));
    a_cmpi(a, 0, 1, 0);
    a_csel(a, 1, 2, 2, o, CC_NE);
    a_csel(a, 0, 3, 3, XZR, CC_NE);
    a_lslv(a, 0, 3, 3, 4);
    a_addi(a, 1, 2, 2, JSTR_HDR);
    a_add(a, 1, at, 2, 3);
    a_add_lsl(a, n, 5, 4, 32);
}

/**
 * Compile the same in a loop, whose pin is in the registers at_reg and the next.
 * @param j (Jit*)
 * @param id (JitIntrinsic)
 * @param index (u32)
 * @param at_reg (u32)
 * @return (void)
 */
void emit_pinned_character(Jit* j, JitIntrinsic id, u32 index, u32 at_reg) {
    Asm* a = &j->a;
    u32 k = use_int(j, index), at = use_box(j, at_reg), n = use_box(j, at_reg + 1), dst = new_g(j);
    Label out = bail(j), done = label_new(a), inside = label_new(a);
    a_cmp(a, 0, k, n);
    if (id == JI_CHAR_CODE_ANY) {
        a_bcc(a, CC_LO, inside);
        a_cbz(a, 1, at, out);
        a_imm(a, dst, js_number(NAN));
        a_b(a, done);
        bind(a, inside);
    } else
        a_bcc(a, CC_HS, out);
    a_lsri(a, 0, n, 32);
    load_character(a, dst, at, k, 0);
    finish_character(j, id, dst, out);
    bind(a, done);
    def_character(j, id, dst);
}

/**
 * Compile TOSTR: strings, and integers where they may stay, need no conversion.
 * @param j (Jit*)
 * @return (void)
 */
void emit_to_piece(Jit* j) {
    Asm* a      = &j->a;
    u32 r       = j->i.p[2];
    Types ready = j->i.x == STR_ALWAYS ? TY_STRING : TY_STRING | TY_INT, t = j->t[r];
    if (!(t & ~ready)) {
        def_copy(j, j->i.p[1], r);
        return;
    }
    u32 v = use_box(j, r), d = new_g(j);
    Call call = {jh_to_piece, {WORD(j->c->script->cx), VALUE(r), WORD(j->i.x)}, RES_VALUE};
    u32 st    = slow_call(j, call, d);
    Label out = slow_label(j, st), done = label_new(a);
    if (!(t & ready))
        a_b(a, out);
    a_mov(a, d, v);
    if (t & ready & TY_INT) {
        a_cmp(a, 1, v, X_TAG);
        a_bcc(a, CC_HS, done);
    }
    a_not_cell(a, 0, v);
    a_cbnz(a, 1, 0, out);
    a_ldr(a, 0, 0, v, OFF(Cell, type));
    a_cmpi(a, 0, 0, T_STRING);
    a_bcc(a, CC_NE, out);
    bind(a, done);
    rejoin(j, st);
    def_box(j, j->i.p[1], d);
}
