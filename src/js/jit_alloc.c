#include "jit_emit.h"

enum { MAX_INLINE_CELL = 256 };

/**
 * Take a cell off its free list, or go to `out`; its first word is set, the rest is not. x0-x3 are
 * lost.
 * @param j (Jit*)
 * @param d (u32)
 * @param g (GcClass)
 * @param head (u64) the first word, without the mark
 * @param out (Label)
 * @return (void)
 */
static void take_cell(Jit* j, u32 d, GcClass g, u64 head, Label out) {
    Asm* a = &j->a;
    a_ldr(a, 3, d, X_RT, g.free);
    a_ldr(a, 3, 0, X_RT, OFF(JSRuntime, alloc_bytes));
    a_ldr(a, 3, 1, X_RT, OFF(JSRuntime, gc_trigger));
    a_cbz(a, 1, d, out);
    a_cmp(a, 1, 0, 1);
    a_bcc(a, CC_HS, out);
    a_ldr(a, 3, 2, d, sizeof(Cell));
    a_addi(a, 1, 0, 0, g.size);
    a_str(a, 3, 2, X_RT, g.free);
    a_str(a, 3, 0, X_RT, OFF(JSRuntime, alloc_bytes));
    a_ldr(a, 0, 1, X_RT, OFF(JSRuntime, mark));
    a_imm(a, 3, head);
    a_add_lsl(a, 3, 3, 1, 8);
    a_str(a, 3, 3, d, 0);
}

/**
 * Fill the words of a cell from a byte offset on; x0 is lost unless v is 0.
 * @param a (Asm*)
 * @param d (u32)
 * @param from (u32)
 * @param to (u32)
 * @param v (JSValue)
 * @return (void)
 */
static void fill(Asm* a, u32 d, u32 from, u32 to, JSValue v) {
    u32 r = v ? 0 : XZR;
    if (v)
        a_imm(a, 0, v);
    for (; from + 16 <= to; from += 16)
        a_stp(a, r, r, d, (i32)from);
    if (from < to)
        a_str(a, 3, r, d, from);
}

/**
 * Find the cells for a size that is worth to be cleared in line.
 * @param j (Jit*)
 * @param size (size_t)
 * @param g (GcClass*)
 * @return (bool)
 */
static bool class_for(Jit* j, size_t size, GcClass* g) {
    return size <= MAX_INLINE_CELL && gc_class(j->c->script->cx->rt, size, g);
}

/**
 * Find the next INITFIELD of the literal in register r, with nothing in between that uses it or
 * jumps. pc moves behind it.
 * @param f (const JitFlow*)
 * @param pc (u32*)
 * @param r (u32)
 * @return (IC*) its cache, or NULL
 */
static IC* next_field(const JitFlow* f, u32* pc, u32 r) {
    JitIns i;
    for (; *pc < f->nbc; *pc += i.len) {
        i = jit_ins(f, *pc);
        if (i.op == OP_INITFIELD && i.p[1] == r) {
            *pc += i.len;
            return &i.c->ics[(u32)i.x << 16 | i.p[3]];
        }
        u32 target;
        if (jflow_mentions(i, r) || jflow_jump(i, &target))
            return NULL;
    }
    return NULL;
}

/**
 * Count the fields of the object literal that begins with the current instruction whose shapes are
 * known: the object is made with the last of them at once.
 * @param j (Jit*)
 * @param room (u32)
 * @param last (IC**) the cache that leads to the last shape
 * @return (u32)
 */
static u32 literal_fields(Jit* j, u32 room, IC** last) {
    u32 n = 0, pc = j->i.pc + j->i.len;
    Shape* s = j->c->script->cx->sh_object;
    while (n < room) {
        IC* ic = next_field(&j->f, &pc, j->i.p[1]);
        if (!ic || pc > j->block->end || ic->kind != IC_ADD || ic->shape != s)
            break;
        s     = ic->next;
        *last = ic;
        n++;
    }
    return n;
}

/**
 * Make an object literal whose first fields the compiled code will put into their slots without a
 * look, and fill their caches, which a collection may have emptied.
 * @param cx (JSContext*)
 * @param c (FnCode*)
 * @param pc (u64) of NEWOBJ
 * @param n (u64) room
 * @param fields (u64)
 * @return (JSValue)
 */
static JSValue make_literal(JSContext* cx, FnCode* c, u64 pc, u64 n, u64 fields) {
    JSObject* o = jo_new_plain(cx, (u32)n);
    JitFlow f   = {.c = c, .bc = c->bc, .nbc = c->nbc};
    u32 at      = (u32)pc + jit_ins_len[OP_NEWOBJ];
    for (u32 k = 0; k < fields; k++) {
        IC* ic      = next_field(&f, &at, c->bc[pc + 1]);
        Shape* next = jshape_add(cx->rt, o->shape, ic->key, PA_WEC);
        ic->shape   = o->shape;
        ic->next    = next;
        ic->kind    = IC_ADD;
        o->shape    = next;
    }
    return vcell(o);
}

/**
 * Compile an INITFIELD whose slot the object has already.
 * @param j (Jit*)
 * @return (bool)
 */
bool emit_literal_field(Jit* j) {
    Literal* l = &j->lit;
    if (l->list || l->next >= l->count || l->reg != j->i.p[1])
        return false;
    u32 o = use_box(j, l->reg), v = use_box(j, j->i.p[2]);
    a_str(&j->a, 3, v, o, sizeof(JSObject) + 8 * l->next++);
    return true;
}

/**
 * Make an object with inline slots in d, of the shape that a cache leads to, or without properties.
 * @param j (Jit*)
 * @param d (u32)
 * @param n (u32)
 * @param g (GcClass)
 * @param last (const IC*)
 * @param out (Label)
 * @return (void)
 */
static void make_object(Jit* j, u32 d, u32 n, GcClass g, const IC* last, Label out) {
    Asm* a = &j->a;
    if (last) {
        a_imm(a, 4, (u64)(uintptr_t)&last->next);
        a_ldr(a, 3, 4, 4, 0);
        a_cbz(a, 1, 4, out);
    }
    take_cell(j, d, g, (u64)n << 32 | OF_INLINE << 24 | C_OBJECT << 16 | T_OBJECT, out);
    if (last)
        a_mov(a, 1, 4);
    else
        a_imm(a, 1, (u64)(uintptr_t)j->c->script->cx->sh_object);
    a_addi(a, 1, 2, d, sizeof(JSObject));
    a_stp(a, 1, 2, d, (i32)offsetof(JSObject, shape));
    fill(a, d, OFF(JSObject, elems), g.size, 0);
}

/**
 * Make an array with room for n elements in d.
 * @param j (Jit*)
 * @param d (u32)
 * @param n (u32)
 * @param g (GcClass) of the elements
 * @param out (Label)
 * @return (void)
 */
static void make_array(Jit* j, u32 d, u32 n, GcClass g, Label out) {
    Asm* a = &j->a;
    GcClass o;
    gc_class(j->c->script->cx->rt, sizeof(JSObject), &o);
    if (n) {
        take_cell(j, 4, g, (u64)n << 32 | T_VALARRAY, out);
        fill(a, 4, OFF(ValArray, v), g.size, 0);
        a_addi(a, 1, 4, 4, OFF(ValArray, v));
    }
    take_cell(j, d, o, C_ARRAY << 16 | T_OBJECT, out);
    a_imm(a, 1, (u64)(uintptr_t)j->c->script->cx->sh_array);
    a_stp(a, 1, XZR, d, (i32)offsetof(JSObject, shape));
    a_stp(a, n ? 4 : XZR, XZR, d, (i32)offsetof(JSObject, elems));
    fill(a, d, sizeof(JSObject), o.size, 0);
}

/**
 * Compile NEWOBJ and NEWARR.
 * @param j (Jit*)
 * @return (bool) false: leave it to a helper
 */
static bool new_object(Jit* j) {
    u32 n     = j->i.p[2];
    bool list = j->i.op == OP_NEWARR;
    GcClass g = {0};
    if (!list)
        n = n ? MIN(n, 32) : 4;
    if (!class_for(j, list ? sizeof(ValArray) + (size_t)n * 8 : sizeof(JSObject) + (size_t)n * 8,
                   &g))
        return false;
    u32 d = new_g(j), fields = 0;
    IC* last = NULL;
    Arg cx   = WORD(j->c->script->cx);
    if (!list)
        fields = literal_fields(j, n, &last);
    j->lit    = (Literal){j->i.p[1], 0, list ? n : fields, list};
    Call call = {make_literal,
                 {cx, WORD(j->c), WORD(jit_origin(&j->f, j->i.pc)), WORD(n), WORD(fields)},
                 RES_PLAIN};
    if (list)
        call = (Call){jh_new_array, {cx, WORD(n)}, RES_PLAIN};
    u32 st = slow_call(j, call, d);
    if (list)
        make_array(j, d, n, g, slow_label(j, st));
    else
        make_object(j, d, n, g, last, slow_label(j, st));
    rejoin(j, st);
    def_box(j, j->i.p[1], d);
    return true;
}

/**
 * Compile NEWENV.
 * @param j (Jit*)
 * @return (bool) false: leave it to a helper
 */
static bool new_env(Jit* j) {
    Asm* a       = &j->a;
    const u16* p = j->i.p;
    u32 n        = p[3];
    GcClass g;
    if (!class_for(j, sizeof(Env) + (size_t)n * 8, &g))
        return false;
    u32 parent = p[2] == 0xFFFF ? XZR : use_box(j, p[2]), d = new_g(j);
    Call call = {
        jh_new_env,
        {WORD(j->c->script->cx), p[2] == 0xFFFF ? WORD(0) : VALUE(p[2]), WORD(n), WORD(j->i.x)},
        RES_PLAIN};
    u32 st = slow_call(j, call, d);
    take_cell(j, d, g, (u64)n << 32 | T_ENV, slow_label(j, st));
    a_str(a, 3, parent, d, OFF(Env, parent));
    u32 end = OFF(Env, v) + n * 8;
    fill(a, d, OFF(Env, v), end, j->i.x ? JS_UNDEFINED : 0);
    if (end < g.size)
        fill(a, d, end, g.size, 0);
    rejoin(j, st);
    def_box(j, p[1], d);
    return true;
}

/**
 * Return how many variables the scope in a register has, by the last NEWENV above that made one
 * there; 0 when there is none.
 * @param j (const Jit*)
 * @param r (u32)
 * @return (u32)
 */
static u32 scope_size(const Jit* j, u32 r) {
    u32 n = 0;
    for (u32 pc = 0; pc < j->i.pc;) {
        JitIns i = jit_ins(&j->f, pc);
        if (i.op == OP_NEWENV && i.p[1] == r)
            n = i.p[3];
        pc += i.len;
    }
    return n;
}

/**
 * Compile COPYENV: a scope like the present one, for the next round of a loop.
 * @param j (Jit*)
 * @return (void)
 */
void emit_copy_env(Jit* j) {
    Asm* a = &j->a;
    u32 r = j->i.p[1], n = scope_size(j, r), o = use_box(j, r), d = new_g(j);
    u32 st = slow_call(j, (Call){jh_copy_env, {WORD(j->c->script->cx), VALUE(r)}, RES_PLAIN}, d);
    GcClass g;
    if (!n || !class_for(j, sizeof(Env) + (size_t)n * 8, &g))
        a_b(a, slow_label(j, st));
    else {
        a_ldr(a, 2, 0, o, OFF(Cell, aux));
        a_cmpi(a, 0, 0, n);
        a_bcc(a, CC_NE, slow_label(j, st));
        take_cell(j, d, g, (u64)n << 32 | T_ENV, slow_label(j, st));
        a_ldr(a, 3, 0, o, OFF(Env, parent));
        a_str(a, 3, 0, d, OFF(Env, parent));
        for (u32 k = 0; k < n; k++) {
            a_ldr(a, 3, 0, o, OFF(Env, v) + k * 8);
            a_str(a, 3, 0, d, OFF(Env, v) + k * 8);
        }
        fill(a, d, OFF(Env, v) + n * 8, g.size, 0);
    }
    rejoin(j, st);
    def_box(j, r, d);
}

/**
 * Compile CLOSURE: a cell like the one that vm_closure makes now.
 * @param j (Jit*)
 * @return (bool) false: leave it to a helper
 */
static bool new_closure(Jit* j) {
    Asm* a        = &j->a;
    const u16* p  = j->i.p;
    JSContext* cx = j->c->script->cx;
    FnCode* code  = (FnCode*)vptr(j->i.c->consts[(u32)j->i.x << 16 | p[3]]);
    GcClass g;
    if (!class_for(j, sizeof(JSFunction), &g) || code->fflags & (FN_ASYNC | FN_GEN) ||
        code->script->cx != cx)
        return false;
    bool ctor = vm_makes_ctor(code);
    u64 head  = (u64)3 << 32 | (u64)(OF_INLINE | OF_CALLABLE | (ctor ? OF_CTOR : 0)) << 24 |
               C_FUNCTION << 16 | T_OBJECT;
    u32 env = p[2] == 0xFFFF ? XZR : use_box(j, p[2]), d = new_g(j);
    u32 st = slow_call(j,
                       (Call){jh_closure,
                              {WORD(cx), WORD(code), p[2] == 0xFFFF ? WORD(0) : VALUE(p[2])},
                              RES_PLAIN},
                       d);
    take_cell(j, d, g, head, slow_label(j, st));
    a_imm(a, 1, (u64)(uintptr_t)(ctor ? cx->sh_fn : cx->sh_fn_noproto));
    a_addi(a, 1, 2, d, OFF(JSFunction, inl));
    a_stp(a, 1, 2, d, (i32)offsetof(JSObject, shape));
    a_stp(a, XZR, XZR, d, (i32)offsetof(JSObject, elems));
    a_imm(a, 1, (u64)(uintptr_t)code);
    _Static_assert(offsetof(JSFunction, env) == offsetof(JSFunction, code) + 8 &&
                       offsetof(JSFunction, fields) == offsetof(JSFunction, home) + 8,
                   "stored in pairs");
    a_stp(a, 1, env, d, (i32)offsetof(JSFunction, code));
    a_stp(a, XZR, XZR, d, (i32)offsetof(JSFunction, home));
    a_imm(a, 1, js_int(code->length));
    a_imm(a, 2, code->name);
    a_stp(a, 1, 2, d, (i32)offsetof(JSFunction, inl));
    fill(a, d, OFF(JSFunction, inl) + 16, g.size, 0);
    rejoin(j, st);
    def_box(j, p[1], d);
    return true;
}

/**
 * Compile an instruction that makes a cell in place; false when a helper has to.
 * @param j (Jit*)
 * @return (bool)
 */
bool emit_new_cell(Jit* j) {
    switch (j->i.op) {
    case OP_NEWENV:
        return new_env(j);
    case OP_CLOSURE:
        return new_closure(j);
    case OP_NEWOBJ:
    case OP_NEWARR:
        return new_object(j);
    default:
        return false;
    }
}

/**
 * Put a value behind the last element of an array, unless that needs more memory. x0 to x2 are
 * lost; w1 becomes the new length.
 * @param a (Asm*)
 * @param o (u32) all its elements are there, and it has that length
 * @param v (u32)
 * @param out (Label)
 * @return (void)
 */
static void append(Asm* a, u32 o, u32 v, Label out) {
    a_ldr(a, 3, 0, o, OFF(JSObject, elems));
    a_ldr(a, 2, 1, o, OFF(JSObject, nelems));
    a_cbz(a, 1, 0, out);
    a_subi(a, 1, 2, 0, OFF(ValArray, v));
    a_ldr(a, 2, 2, 2, OFF(Cell, aux));
    a_cmp(a, 0, 1, 2);
    a_bcc(a, CC_HS, out);
    a_strx(a, 3, v, 0, 1);
    a_addi(a, 0, 1, 1, 1);
    a_add_lsl(a, 2, 1, 1, 32);
    a_str(a, 3, 2, o, OFF(JSObject, nelems));
}

/**
 * Compile a call of the push of an array with one value.
 * @param j (Jit*)
 * @return (void)
 */
void emit_push(Jit* j) {
    Asm* a        = &j->a;
    JSContext* cx = j->c->script->cx;
    u32 win       = j->i.p[2];
    JSObject *ap = as_obj(cx->in[I_ArrayPrototype]), *op = as_obj(cx->in[I_ObjectPrototype]);
    u32 o = use_box(j, win + 1), v = use_box(j, win + 2), d = new_g(j);
    u32 st    = slow_call(j, (Call){jh_push, {WORD(cx), PLACE(win)}, RES_VALUE}, d);
    Label out = slow_label(j, st);
    if (ap->h.flags & OF_EXOTIC)
        a_b(a, out);
    if (j->t[win + 1] & ~TY_PTR) {
        a_not_cell(a, 0, o);
        a_cbnz(a, 1, 0, out);
    }
    _Static_assert(offsetof(Cell, flags) == 3 && offsetof(Cell, flags2) == 6, "one word");
    a_ldr(a, 3, 0, o, 0);
    a_imm(a, 1,
          0xFF00FF | (u64)(OF_NOEXT | OF_ISPROTO | OF_EXOTIC | OF_SPARSE) << 24 | 0xFFFFull << 48);
    a_and(a, 1, 0, 0, 1);
    a_imm(a, 1, C_ARRAY << 16 | T_OBJECT);
    a_cmp(a, 1, 0, 1);
    a_bcc(a, CC_NE, out);
    a_ldr(a, 3, 0, o, OFF(JSObject, shape));
    a_imm(a, 1, (u64)(uintptr_t)cx->sh_array);
    a_cmp(a, 1, 0, 1);
    a_bcc(a, CC_NE, out);
    a_ldr(a, 3, 0, o, OFF(JSObject, nelems));
    a_lsri(a, 1, 0, 32);
    a_cmp(a, 0, 0, 1);
    a_bcc(a, CC_NE, out);
    a_imm(a, 2, (u64)(uintptr_t)ap);
    a_imm(a, 1, (u64)(uintptr_t)op);
    a_ldr(a, 3, 0, 2, OFF(JSObject, shape));
    a_ldr(a, 3, 0, 0, OFF(Shape, proto));
    a_cmp(a, 1, 0, 1);
    a_bcc(a, CC_NE, out);
    a_ldr(a, 3, 0, 2, OFF(JSObject, elems));
    a_ldr(a, 3, 1, 1, OFF(JSObject, elems));
    a_orr(a, 1, 0, 0, 1);
    a_cbnz(a, 1, 0, out);
    append(a, o, v, out);
    a_tag_int(a, d, 1);
    rejoin(j, st);
    def_box(j, j->i.p[1], d);
}

/**
 * Compile ARRPUSH: the array comes from NEWARR and nothing else has seen it.
 * @param j (Jit*)
 * @return (void)
 */
void emit_array_push(Jit* j) {
    Asm* a       = &j->a;
    const u16* p = j->i.p;
    Literal* l   = &j->lit;
    u32 o = use_box(j, p[1]), v = use_box(j, p[2]);
    _Static_assert(offsetof(JSObject, len) == offsetof(JSObject, nelems) + 4, "one word");
    if (l->list && l->reg == p[1] && l->next < l->count) {
        a_ldr(a, 3, 0, o, OFF(JSObject, elems));
        a_str(a, 3, v, 0, 8 * l->next++);
        a_imm(a, 1, (u64)l->next << 32 | l->next);
        a_str(a, 3, 1, o, OFF(JSObject, nelems));
        return;
    }
    u32 st = slow_call(
        j, (Call){jh_array_push, {WORD(j->c->script->cx), VALUE(p[1]), VALUE(p[2])}, RES_PLAIN},
        NOREG);
    Label out = slow_label(j, st);
    append(a, o, v, out);
    rejoin(j, st);
}

/**
 * Make the object that a constructor starts with in d. x0, x1, x6, x7 and x16 are lost.
 * @param j (Jit*)
 * @param f (u32) new.target
 * @param code (u32) its code
 * @param d (u32)
 * @param out (Label)
 * @return (void)
 */
void emit_ctor_this(Jit* j, u32 f, u32 code, u32 d, Label out) {
    Asm* a = &j->a;
    a_ldr(a, 3, 6, code, OFF(FnCode, ctor_head));
    a_ldr(a, 3, 1, f, OFF(JSObject, shape));
    a_cbz(a, 1, 6, out);
    a_ldr(a, 0, 1, 1, OFF(Cell, flags));
    _Static_assert(SHAPE_DICT == 1, "tested as a bit");
    a_ubfx(a, 1, 1, 0, 1);
    a_cbnz(a, 0, 1, out);
    a_ldr(a, 3, 0, f, OFF(JSObject, slots));
    a_ldr(a, 3, 0, 0, CTOR_PROTO_SLOT * 8);
    a_ldr(a, 3, 1, code, OFF(FnCode, ctor_proto));
    a_cmp(a, 1, 0, 1);
    a_bcc(a, CC_NE, out);
    _Static_assert(offsetof(FnCode, ctor_size) == offsetof(FnCode, ctor_free) + 4, "one word");
    a_ldr(a, 3, 7, code, OFF(FnCode, ctor_free));
    a_lsri(a, 16, 7, 32);
    a_movw(a, 7, 7);
    a_add(a, 1, 7, 7, X_RT);
    a_ldr(a, 3, d, 7, 0);
    a_ldr(a, 3, 0, X_RT, OFF(JSRuntime, alloc_bytes));
    a_ldr(a, 3, 1, X_RT, OFF(JSRuntime, gc_trigger));
    a_cbz(a, 1, d, out);
    a_cmp(a, 1, 0, 1);
    a_bcc(a, CC_HS, out);
    a_ldr(a, 3, 1, d, sizeof(Cell));
    a_add(a, 1, 0, 0, 16);
    a_str(a, 3, 1, 7, 0);
    a_str(a, 3, 0, X_RT, OFF(JSRuntime, alloc_bytes));
    a_ldr(a, 0, 1, X_RT, OFF(JSRuntime, mark));
    a_ldr(a, 3, 0, code, OFF(FnCode, ctor_shape));
    a_add_lsl(a, 6, 6, 1, 8);
    a_stp(a, 6, 0, d, 0);
    a_addi(a, 1, 1, d, sizeof(JSObject));
    a_stp(a, 1, XZR, d, (i32)offsetof(JSObject, slots));
    a_stp(a, XZR, XZR, d, 32);
    a_stp(a, XZR, XZR, d, 48);
    a_stp(a, XZR, XZR, d, 64);
    Label more = label_new(a), done = label_new(a);
    a_addi(a, 1, 1, d, 80);
    a_add(a, 1, 0, d, 16);
    bind(a, more);
    a_cmp(a, 1, 1, 0);
    a_bcc(a, CC_HS, done);
    a_stp(a, XZR, XZR, 1, 0);
    a_addi(a, 1, 1, 1, 16);
    a_b(a, more);
    bind(a, done);
}
