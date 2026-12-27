#include "internal.h"

/**
 * Return how many numbers name a point of a texture.
 * @param t (const Type*)
 * @return (int)
 */
int tx_coords(const Type* t) {
    return t->dim == WGSL_1D ? 1 : t->dim == WGSL_2D || t->dim == WGSL_2D_ARRAY ? 2 : 3;
}

/**
 * Tell whether a texture has layers.
 * @param t (const Type*)
 * @return (bool)
 */
bool tx_layers(const Type* t) { return t->dim == WGSL_2D_ARRAY || t->dim == WGSL_CUBE_ARRAY; }

typedef struct Taker {
    WgslModule* m;
    Expr* e;
    u32 at;
    bool ok;
} Taker;

/**
 * Take the next argument if it can have a type.
 * @param k (Taker*)
 * @param t (const Type*)
 * @return (void)
 */
static void take(Taker* k, const Type* t) {
    if (k->ok && k->at < k->e->nargs && ty_becomes(k->e->args[k->at]->t, t))
        ex_to(k->m, k->e->args[k->at++], t);
    else
        k->ok = false;
}

/**
 * Take the next argument if it is made of whole numbers.
 * @param k (Taker*)
 * @param n (int)
 * @return (void)
 */
static void take_ints(Taker* k, int n) {
    Expr* a = k->at < k->e->nargs ? k->e->args[k->at] : NULL;
    if (!k->ok || !a || !ty_is_int(ty_scalar(a->t)) ||
        (n == 1 ? !ty_is_scalar(a->t) : a->t->kind != TY_VEC || a->t->n != n)) {
        k->ok = false;
        return;
    }
    ex_settle(k->m, a);
    k->at++;
}

/**
 * Take an offset if there is one more argument: numbers that are known, from -8 to 7.
 * @param k (Taker*)
 * @param t (const Type*) the texture
 * @return (void)
 */
static void take_offset(Taker* k, const Type* t) {
    if (!k->ok || k->at >= k->e->nargs)
        return;
    if (t->dim == WGSL_CUBE || t->dim == WGSL_CUBE_ARRAY || t->dim == WGSL_1D) {
        k->ok = false;
        return;
    }
    const Expr* a = k->e->args[k->at];
    take(k, ty_vec(k->m, ty_of(k->m, TY_I32), tx_coords(t)));
    if (!k->ok)
        return;
    if (!a->v)
        wgsl_fail(k->m, a->tok, "an offset has to be known");
    for (int i = 0; i < tx_coords(t); i++)
        if (a->v[i].i < -8 || a->v[i].i > 7)
            wgsl_fail(k->m, a->tok, "an offset goes from -8 to 7");
}

/**
 * Take what follows texture and sampler in all functions that sample: a point and a layer.
 * @param k (Taker*)
 * @param t (const Type*)
 * @return (void)
 */
static void take_point(Taker* k, const Type* t) {
    const Type* f = ty_of(k->m, TY_F32);
    const int n   = tx_coords(t);
    take(k, n == 1 ? f : ty_vec(k->m, f, n));
    if (tx_layers(t))
        take_ints(k, 1);
}

/**
 * Note which texture is read through which sampler.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @param texture (u32) number of the argument
 * @return (void)
 */
static void note_pair(WgslModule* m, const Expr* e, u32 texture) {
    const Decl *t = e->args[texture]->d, *s = e->args[texture + 1]->d;
    if (!m->fn || !t || !s || t->kind != D_VAR || s->kind != D_VAR)
        return;
    const WgslPair p = {t->id, s->id};
    for (size_t i = 0; i < m->fn->pairs_seen.n; i++)
        if (!memcmp(&m->fn->pairs_seen.p[i], &p, sizeof p))
            return;
    vec_push(&m->fn->pairs_seen, p);
}

/**
 * Tell whether a function gives four texels.
 * @param op (FnOp)
 * @return (bool)
 */
static bool is_gather(FnOp op) { return op == FN_TEX_GATHER || op == FN_TEX_GATHER_COMPARE; }

/**
 * Tell whether a function compares what it reads.
 * @param op (FnOp)
 * @return (bool)
 */
static bool is_compare(FnOp op) {
    return op == FN_TEX_COMPARE || op == FN_TEX_COMPARE_LEVEL || op == FN_TEX_GATHER_COMPARE;
}

/**
 * Tell whether a function takes a texture and a sampler of these types.
 * @param op (FnOp)
 * @param t (const Type*)
 * @param s (const Type*)
 * @param component (bool) one of the texture's channels was named before
 * @return (bool)
 */
static bool goes_with(FnOp op, const Type* t, const Type* s, bool component) {
    const bool flat = t->dim == WGSL_2D && !t->depth;
    if (s->kind != TY_SAMPLER || s->compare != is_compare(op) || t->multisampled)
        return false;
    if (op == FN_TEX_EDGE)
        return flat && (t->kind == TY_EXTERNAL || t->kind == TY_TEXTURE) && t->of->kind == TY_F32;
    if (t->kind != TY_TEXTURE || (is_compare(op) && !t->depth))
        return false;
    if (is_gather(op))
        return t->dim != WGSL_1D && t->dim != WGSL_3D &&
               (op == FN_TEX_GATHER_COMPARE || component != t->depth);
    if ((op == FN_TEX_BIAS || op == FN_TEX_GRAD) && (t->depth || t->dim == WGSL_1D))
        return false;
    return t->of->kind == TY_F32;
}

/**
 * Take the arguments that say how a texture is sampled.
 * @param k (Taker*)
 * @param op (FnOp)
 * @param t (const Type*)
 * @return (void)
 */
static void take_how(Taker* k, FnOp op, const Type* t) {
    const Type* f     = ty_of(k->m, TY_F32);
    const Type* point = tx_coords(t) == 1 ? f : ty_vec(k->m, f, tx_coords(t));
    if (op == FN_TEX_LEVEL && t->depth) {
        take_ints(k, 1);
    } else if (op == FN_TEX_LEVEL || op == FN_TEX_BIAS || is_compare(op)) {
        take(k, f);
    } else if (op == FN_TEX_GRAD) {
        take(k, point);
        take(k, point);
    }
}

/**
 * Check a function that samples or gathers.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (bool)
 */
static bool check_sample(WgslModule* m, Expr* e) {
    const FnOp op = (FnOp)e->fn->op;
    Taker k       = {.m = m, .e = e, .ok = true};
    const Type* f = ty_of(m, TY_F32);
    if (e->nargs < 3)
        return false;
    if (op == FN_TEX_GATHER && ty_is_int(e->args[0]->t)) {
        take_ints(&k, 1);
        if (!e->args[0]->v || e->args[0]->v[0].i < 0 || e->args[0]->v[0].i > 3)
            wgsl_fail(m, e->args[0]->tok, "the component has to be known, and from 0 to 3");
    }
    if (k.at + 2 > e->nargs)
        return false;
    const u32 at  = k.at;
    const Type *t = e->args[at]->t, *s = e->args[at + 1]->t;
    if (!goes_with(op, t, s, at != 0))
        return false;
    k.at += 2;
    take_point(&k, t);
    take_how(&k, op, t);
    if (op != FN_TEX_EDGE)
        take_offset(&k, t);
    note_pair(m, e, at);
    e->t = is_gather(op) ? ty_vec(m, t->of, 4) : t->depth ? f : ty_vec(m, f, 4);
    return k.ok && k.at == e->nargs;
}

/**
 * Check textureLoad or textureStore.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @param t (const Type*)
 * @return (bool)
 */
static bool check_texels(WgslModule* m, Expr* e, const Type* t) {
    const bool store   = e->fn->op == FN_TEX_STORE;
    const bool storage = t->kind == TY_STORAGE_TEXTURE;
    Taker k            = {.m = m, .e = e, .at = 1, .ok = true};
    if ((store && !storage) || (storage && !(t->access & (store ? WGSL_WRITE : WGSL_READ))) ||
        t->dim == WGSL_CUBE || t->dim == WGSL_CUBE_ARRAY)
        return false;
    take_ints(&k, tx_coords(t));
    if (tx_layers(t))
        take_ints(&k, 1);
    if (store)
        take(&k, ty_vec(m, t->of, 4));
    else if (t->kind == TY_TEXTURE)
        take_ints(&k, 1);
    e->t = store ? ty_of(m, TY_VOID) : t->depth ? ty_of(m, TY_F32) : ty_vec(m, t->of, 4);
    if (store && m->fn)
        m->fn->only &= 1u << WGSL_FRAGMENT | 1u << WGSL_COMPUTE;
    return k.ok && k.at == e->nargs;
}

/**
 * Check a function of textures and give the call its type; false: the arguments do not fit.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (bool)
 */
bool tx_check(WgslModule* m, Expr* e) {
    const Type* t = e->nargs ? e->args[0]->t : NULL;
    const Type* u = ty_of(m, TY_U32);
    if (!t)
        return false;
    const FnOp op = (FnOp)e->fn->op;
    if (op >= FN_TEX_SAMPLE)
        return check_sample(m, e);
    if (t->kind != TY_TEXTURE && t->kind != TY_STORAGE_TEXTURE && t->kind != TY_EXTERNAL)
        return false;
    if (op == FN_TEX_LOAD || op == FN_TEX_STORE)
        return check_texels(m, e, t);
    if (op == FN_TEX_DIMENSIONS && e->nargs == 2 && t->kind == TY_TEXTURE && !t->multisampled) {
        if (!ty_is_int(e->args[1]->t))
            return false;
        ex_settle(m, e->args[1]);
    } else if (e->nargs != 1) {
        return false;
    }
    e->t = u;
    if (op == FN_TEX_DIMENSIONS && t->dim != WGSL_1D)
        e->t = ty_vec(m, u, t->dim == WGSL_3D ? 3 : 2);
    return op == FN_TEX_LAYERS    ? tx_layers(t)
           : op == FN_TEX_LEVELS  ? t->kind == TY_TEXTURE && !t->multisampled
           : op == FN_TEX_SAMPLES ? t->multisampled
                                  : true;
}
