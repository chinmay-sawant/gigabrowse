#include "emit.h"

/**
 * Write all arguments from one on, with commas.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @param from (u32)
 * @return (void)
 */
static void args(Emit* e, Buf* b, const Expr* x, u32 from) {
    for (u32 i = from; i < x->nargs; i++) {
        if (i > from)
            buf_putc(b, ',');
        em_val(e, b, x->args[i]);
    }
}

/**
 * Write how many bytes there are from the memory that an expression names to its end.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
void em_extent(Emit* e, Buf* b, const Expr* x) {
    u64 skip = 0;
    for (;;) {
        if (x->kind == EX_MEMBER) {
            const Type* t = x->a->t;
            skip += (t->kind == TY_REF || t->kind == TY_PTR ? t->of : t)->s->m[x->member].offset;
            x = x->a;
        } else if (x->kind == EX_ADDRESS || x->kind == EX_DEREF) {
            x = x->a;
        } else if (x->kind == EX_NAME && x->d->kind == D_LET) {
            x = x->d->init;
        } else {
            break;
        }
    }
    if (x->kind == EX_NAME && x->d->kind == D_VAR)
        buf_printf(b, "(g.z[%u]-%lluu)", em_slot(e, x->d), (unsigned long long)skip);
    else if (x->kind == EX_NAME)
        buf_printf(b, "(n%u-%lluu)", x->d->id, (unsigned long long)skip);
    else
        wgsl_fail(e->m, x->tok, "the length of this array is not known");
}

/**
 * Write a value as a member of a struct.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void as_member(Emit* e, Buf* b, const Expr* x) {
    if (em_packs(x->t))
        em_member(e, b, x->t);
    buf_putc(b, '(');
    em_val(e, b, x);
    buf_putc(b, ')');
}

/**
 * Write a scalar or vector made from another one of as many numbers.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param t (const Type*)
 * @param x (const Expr*)
 * @return (void)
 */
static void convert(Emit* e, Buf* b, const Type* t, const Expr* x) {
    const Type *to = ty_scalar(t), *from = ty_scalar(x->t);
    if (ty_is_int(to) && ty_is_float(from)) {
        buf_puts(b, to->kind == TY_I32 ? S("w_toi(") : S("w_tou("));
        em_type(e, b, ty_shape(e->m, t, ty_of(e->m, TY_F32)));
        buf_putc(b, '(');
        em_val(e, b, x);
        buf_puts(b, S("))"));
        return;
    }
    em_type(e, b, t);
    buf_putc(b, '(');
    em_val(e, b, x);
    buf_putc(b, ')');
}

/**
 * Write a value that is put together.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void make(Emit* e, Buf* b, const Expr* x) {
    const Type* t = x->t;
    if (x->nargs == 1 && t->kind != TY_ARRAY && t->kind != TY_STRUCT) {
        convert(e, b, t, x->args[0]);
        return;
    }
    em_type(e, b, t);
    if (!x->nargs) {
        buf_puts(b, S("{}"));
    } else if (t->kind == TY_ARRAY) {
        buf_puts(b, S("{{"));
        args(e, b, x, 0);
        buf_puts(b, S("}}"));
    } else if (t->kind == TY_STRUCT) {
        u64 at = 0;
        buf_putc(b, '{');
        for (u32 i = 0; i < x->nargs; i++) {
            const Member* m = &t->s->m[i];
            if (i)
                buf_putc(b, ',');
            if (!t->has_bool && m->offset > at)
                buf_puts(b, S("{},"));
            as_member(e, b, x->args[i]);
            at = m->offset + m->t->size;
        }
        buf_putc(b, '}');
    } else {
        buf_putc(b, '(');
        args(e, b, x, 0);
        buf_putc(b, ')');
    }
}

/**
 * Write a call of a function of the shader.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void user_call(Emit* e, Buf* b, const Expr* x) {
    buf_printf(b, "f%u(g", x->d->id);
    for (u32 i = 0; i < x->nargs; i++) {
        buf_putc(b, ',');
        em_val(e, b, x->args[i]);
        if (em_measured(x->args[i]->t)) {
            buf_putc(b, ',');
            em_extent(e, b, x->args[i]);
        }
    }
    buf_putc(b, ')');
}

/**
 * Write a point of a texture as whole numbers that are not negative.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void texel(Emit* e, Buf* b, const Expr* x) {
    em_type(e, b, ty_shape(e->m, x->t, ty_of(e->m, TY_U32)));
    buf_putc(b, '(');
    em_val(e, b, x);
    buf_putc(b, ')');
}

/**
 * Write textureLoad or textureStore.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void texels(Emit* e, Buf* b, const Expr* x) {
    const Type* t      = x->args[0]->t;
    const bool layers  = tx_layers(t);
    const bool storage = t->kind == TY_STORAGE_TEXTURE;
    const u32 n        = layers ? 3 : 2;
    if (!storage) {
        buf_printf(b, "w_load%s(",
                   t->multisampled     ? "m"
                   : t->dim == WGSL_1D ? "1"
                   : t->dim == WGSL_3D ? "3"
                   : layers            ? "2a"
                                       : "2");
        em_val(e, b, x->args[0]);
        for (u32 i = 1; i < x->nargs; i++) {
            buf_putc(b, ',');
            texel(e, b, x->args[i]);
        }
        buf_puts(b, x->nargs == n ? S(",0u)") : S(")"));
        return;
    }
    const u32 id = ++e->ids;
    buf_puts(b, S("({"));
    for (u32 i = 1; i < n; i++) {
        buf_printf(b, "auto q%u_%u=", id, i);
        texel(e, b, x->args[i]);
        buf_putc(b, ';');
    }
    if (x->fn->op == FN_TEX_STORE) {
        buf_printf(b, "auto q%u=", id);
        em_val(e, b, x->args[n]);
        buf_puts(b, S(";if("));
    }
    buf_puts(b, layers ? S("w_ina(") : S("w_in("));
    em_val(e, b, x->args[0]);
    buf_printf(b, layers ? ",q%u_1,q%u_2)" : ",q%u_1)", id, id);
    buf_puts(b, x->fn->op == FN_TEX_STORE ? S(")") : S("?"));
    em_val(e, b, x->args[0]);
    if (x->fn->op == FN_TEX_STORE)
        buf_printf(b, layers ? ".write(q%u,q%u_1,q%u_2);" : ".write(q%u,q%u_1);", id, id, id);
    else
        buf_printf(b, layers ? ".read(q%u_1,q%u_2):" : ".read(q%u_1):", id, id);
    if (x->fn->op != FN_TEX_STORE) {
        em_type(e, b, x->t);
        buf_puts(b, S("(0);"));
    } else if (t->access == WGSL_READ_WRITE) {
        em_val(e, b, x->args[0]);
        buf_puts(b, S(".fence();"));
    }
    buf_puts(b, S("})"));
}

/**
 * Write the size of a texture and how many layers, levels or samples it has.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void query(Emit* e, Buf* b, const Expr* x) {
    static const char* const sides[] = {"get_width(", "get_height(", "get_depth("};
    const Type* t                    = x->args[0]->t;
    const int n                      = t->dim == WGSL_1D ? 1 : t->dim == WGSL_3D ? 3 : 2;
    if (x->fn->op != FN_TEX_DIMENSIONS) {
        em_val(e, b, x->args[0]);
        buf_puts(b, x->fn->op == FN_TEX_LAYERS   ? S(".get_array_size()")
                    : x->fn->op == FN_TEX_LEVELS ? S(".get_num_mip_levels()")
                                                 : S(".get_num_samples()"));
        return;
    }
    em_type(e, b, x->t);
    buf_putc(b, '(');
    for (int i = 0; i < n; i++) {
        if (i)
            buf_putc(b, ',');
        em_val(e, b, x->args[0]);
        buf_printf(b, ".%s", sides[i]);
        if (x->nargs == 2 && t->dim != WGSL_1D) {
            buf_puts(b, S("min(uint("));
            em_val(e, b, x->args[1]);
            buf_puts(b, S("),"));
            em_val(e, b, x->args[0]);
            buf_puts(b, S(".get_num_mip_levels()-1u)"));
        }
        buf_putc(b, ')');
    }
    buf_putc(b, ')');
}

/**
 * Return what Metal calls the gradients of a texture.
 * @param t (const Type*)
 * @return (const char*)
 */
static const char* shape_of(const Type* t) {
    const bool cube = t->dim == WGSL_CUBE || t->dim == WGSL_CUBE_ARRAY;
    return cube ? "cube" : t->dim == WGSL_3D ? "3d" : "2d";
}

/**
 * Write the point of textureSampleBaseClampToEdge, and the end of the call.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param texture (const Expr*)
 * @param point (const Expr*)
 * @return (void)
 */
static void edge(Emit* e, Buf* b, const Expr* texture, const Expr* point) {
    buf_puts(b, S("w_edge("));
    em_val(e, b, texture);
    buf_putc(b, ',');
    em_val(e, b, point);
    buf_puts(b, S("),level(0.0f))"));
}

/**
 * Write a function that samples or gathers.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void sample(Emit* e, Buf* b, const Expr* x) {
    const FnOp op       = (FnOp)x->fn->op;
    const bool gathers  = op == FN_TEX_GATHER || op == FN_TEX_GATHER_COMPARE;
    u32 i               = ty_is_int(x->args[0]->t);
    const Expr* chosen  = i ? x->args[0] : NULL;
    const Expr* texture = x->args[i++];
    const Type* t       = texture->t;
    const char* shape   = shape_of(t);
    em_val(e, b, texture);
    buf_puts(b, op == FN_TEX_GATHER_COMPARE                          ? S(".gather_compare(")
                : gathers                                            ? S(".gather(")
                : op == FN_TEX_COMPARE || op == FN_TEX_COMPARE_LEVEL ? S(".sample_compare(")
                                                                     : S(".sample("));
    em_val(e, b, x->args[i++]);
    buf_putc(b, ',');
    if (op == FN_TEX_EDGE) {
        edge(e, b, texture, x->args[i]);
        return;
    }
    em_val(e, b, x->args[i++]);
    if (tx_layers(t)) {
        buf_puts(b, S(",w_layer("));
        em_val(e, b, x->args[i++]);
        buf_putc(b, ',');
        em_val(e, b, texture);
        buf_puts(b, S(".get_array_size())"));
    }
    if (op == FN_TEX_BIAS || (op == FN_TEX_LEVEL && t->dim != WGSL_1D)) {
        buf_puts(b, op == FN_TEX_BIAS ? S(",bias(") : S(",level(float("));
        em_val(e, b, x->args[i++]);
        buf_puts(b, op == FN_TEX_BIAS ? S(")") : S("))"));
    } else if (op == FN_TEX_LEVEL) {
        i++;
    } else if (op == FN_TEX_GRAD) {
        buf_printf(b, ",gradient%s(", shape);
        em_val(e, b, x->args[i++]);
        buf_putc(b, ',');
        em_val(e, b, x->args[i++]);
        buf_putc(b, ')');
    } else if (op != FN_TEX_SAMPLE && op != FN_TEX_GATHER) {
        buf_putc(b, ',');
        em_val(e, b, x->args[i++]);
        if (op == FN_TEX_COMPARE_LEVEL)
            buf_puts(b, S(",level(0.0f)"));
    }
    if (i < x->nargs) {
        buf_putc(b, ',');
        em_val(e, b, x->args[i]);
    } else if (chosen && *shape == '2') {
        buf_puts(b, S(",int2(0)"));
    }
    if (chosen)
        buf_printf(b, ",component::%c", "xyzw"[chosen->v[0].i & 3]);
    buf_putc(b, ')');
}

/**
 * Write frexp or modf.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void split(Emit* e, Buf* b, const Expr* x) {
    const Struct* s = x->t->s;
    const u32 id    = ++e->ids;
    buf_puts(b, S("({"));
    em_type(e, b, s->m[1].t);
    buf_printf(b, " q%u;", id);
    em_type(e, b, s->m[0].t);
    buf_printf(b, " r%u=%s(", id, x->fn->op == FN_MODF ? "modf" : "frexp");
    em_val(e, b, x->args[0]);
    buf_printf(b, ",q%u);", id);
    em_type(e, b, x->t);
    buf_printf(b, " s%u;s%u.m0=r%u;s%u.m1=q%u;s%u;})", id, id, id, id, id, id);
}

/**
 * Write a function on an atomic number.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void atomic(Emit* e, Buf* b, const Expr* x) {
    const u32 id = ++e->ids;
    if (x->fn->op != FN_ATOMIC_SWAP_IF) {
        buf_printf(b, "%s(",
                   x->fn->op == FN_ATOMIC_LOAD    ? "atomic_load_explicit"
                   : x->fn->op == FN_ATOMIC_STORE ? "atomic_store_explicit"
                                                  : x->fn->msl);
        args(e, b, x, 0);
        buf_puts(b, S(",memory_order_relaxed)"));
        return;
    }
    buf_puts(b, S("({"));
    em_type(e, b, x->args[1]->t);
    buf_printf(b, " q%u=", id);
    em_val(e, b, x->args[1]);
    buf_printf(b, ";bool r%u=atomic_compare_exchange_weak_explicit(", id);
    em_val(e, b, x->args[0]);
    buf_printf(b, ",&q%u,", id);
    em_val(e, b, x->args[2]);
    buf_puts(b, S(",memory_order_relaxed,memory_order_relaxed);"));
    em_type(e, b, x->t);
    buf_printf(b, "{q%u,r%u};})", id, id);
}

/**
 * Write workgroupUniformLoad.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void uniform_load(Emit* e, Buf* b, const Expr* x) {
    static const char wait[] = "threadgroup_barrier(mem_flags::mem_threadgroup);";
    const bool is_atomic     = x->args[0]->t->of->kind == TY_ATOMIC;
    const u32 id             = ++e->ids;
    buf_printf(b, "({%s", wait);
    em_type(e, b, x->t);
    buf_printf(b, " q%u=%s", id, is_atomic ? "atomic_load_explicit(" : "*");
    em_val(e, b, x->args[0]);
    buf_printf(b, "%s;%sq%u;})", is_atomic ? ",memory_order_relaxed)" : "", wait, id);
}

/**
 * Write select.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void choose(Emit* e, Buf* b, const Expr* x) {
    if (x->args[2]->t->kind == TY_VEC) {
        buf_puts(b, S("select("));
        args(e, b, x, 0);
        buf_putc(b, ')');
        return;
    }
    buf_putc(b, '(');
    em_val(e, b, x->args[2]);
    buf_putc(b, '?');
    em_val(e, b, x->args[1]);
    buf_putc(b, ':');
    em_val(e, b, x->args[0]);
    buf_putc(b, ')');
}

/**
 * Write a call of a function of the language.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void builtin(Emit* e, Buf* b, const Expr* x) {
    const FnOp op = (FnOp)x->fn->op;
    switch (op) {
    case FN_PLAIN:
    case FN_DERIVATIVE:
        buf_printf(b, "%s(", x->fn->msl);
        args(e, b, x, 0);
        buf_putc(b, ')');
        break;
    case FN_ALL:
    case FN_ANY:
        buf_puts(b, x->args[0]->t->kind != TY_VEC ? S("(") : op == FN_ALL ? S("all(") : S("any("));
        args(e, b, x, 0);
        buf_putc(b, ')');
        break;
    case FN_SELECT:
        choose(e, b, x);
        break;
    case FN_BITCAST:
        buf_puts(b, S("as_type<"));
        em_type(e, b, x->t);
        buf_puts(b, S(">("));
        args(e, b, x, 0);
        buf_putc(b, ')');
        break;
    case FN_LENGTH_ARRAY: {
        const Type* of = x->args[0]->t->of->of;
        buf_putc(b, '(');
        em_extent(e, b, x->args[0]);
        buf_printf(b, "/%lluu)",
                   (unsigned long long)((of->size + of->align - 1) / of->align * of->align));
        break;
    }
    case FN_FREXP:
    case FN_MODF:
        split(e, b, x);
        break;
    case FN_ATOMIC_LOAD:
    case FN_ATOMIC_STORE:
    case FN_ATOMIC_RMW:
    case FN_ATOMIC_SWAP_IF:
        atomic(e, b, x);
        break;
    case FN_BARRIER:
        buf_printf(b, "threadgroup_barrier(%s)", x->fn->msl);
        break;
    case FN_UNIFORM_LOAD:
        uniform_load(e, b, x);
        break;
    case FN_TEX_DIMENSIONS:
    case FN_TEX_LAYERS:
    case FN_TEX_LEVELS:
    case FN_TEX_SAMPLES:
        query(e, b, x);
        break;
    case FN_TEX_LOAD:
    case FN_TEX_STORE:
        texels(e, b, x);
        break;
    default:
        sample(e, b, x);
        break;
    }
}

/**
 * Write a call.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
void em_call(Emit* e, Buf* b, const Expr* x) {
    if (x->call == CALL_MAKE)
        make(e, b, x);
    else if (x->call == CALL_FN)
        user_call(e, b, x);
    else
        builtin(e, b, x);
}
