#include "internal.h"
#include <math.h>

typedef f64 (*OnOne)(f64);

/**
 * Return the reciprocal of a square root.
 * @param x (f64)
 * @return (f64)
 */
static f64 inverse_sqrt(f64 x) { return 1 / sqrt(x); }

/**
 * Convert radians to degrees.
 * @param x (f64)
 * @return (f64)
 */
static f64 degrees(f64 x) { return x * 180 / M_PI; }

/**
 * Convert degrees to radians.
 * @param x (f64)
 * @return (f64)
 */
static f64 radians(f64 x) { return x * M_PI / 180; }

/**
 * Return what is left above the next whole number below.
 * @param x (f64)
 * @return (f64)
 */
static f64 fract(f64 x) { return x - floor(x); }

/**
 * Return x, at least 0 and at most 1.
 * @param x (f64)
 * @return (f64)
 */
static f64 saturate(f64 x) { return CLAMP(x, 0, 1); }

/**
 * Return -1, 0 or 1.
 * @param x (f64)
 * @return (f64)
 */
static f64 sign(f64 x) { return x > 0 ? 1 : x < 0 ? -1 : 0; }

/**
 * Round to half the precision.
 * @param x (f64)
 * @return (f64)
 */
static f64 quantize(f64 x) { return val_round(&(Type){.kind = TY_F16}, x); }

static const struct {
    const char* name;
    OnOne f;
} singles[] = {{"abs", fabs},
               {"acos", acos},
               {"acosh", acosh},
               {"asin", asin},
               {"asinh", asinh},
               {"atan", atan},
               {"atanh", atanh},
               {"ceil", ceil},
               {"cos", cos},
               {"cosh", cosh},
               {"degrees", degrees},
               {"exp", exp},
               {"exp2", exp2},
               {"floor", floor},
               {"fract", fract},
               {"inverseSqrt", inverse_sqrt},
               {"log", log},
               {"log2", log2},
               {"quantizeToF16", quantize},
               {"radians", radians},
               {"round", rint},
               {"saturate", saturate},
               {"sign", sign},
               {"sin", sin},
               {"sinh", sinh},
               {"sqrt", sqrt},
               {"tan", tan},
               {"tanh", tanh},
               {"trunc", trunc}};

/**
 * Work out a function of several fractions, one of each argument.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @param x (const f64*) three
 * @param ok (bool*)
 * @return (f64)
 */
static f64 on_several(WgslModule* m, const Expr* e, const f64* x, bool* ok) {
    const Str s = str_c(e->fn->name);
    if (SAME(s, "min"))
        return MIN(x[0], x[1]);
    if (SAME(s, "max"))
        return MAX(x[0], x[1]);
    if (SAME(s, "pow"))
        return pow(x[0], x[1]);
    if (SAME(s, "atan2"))
        return atan2(x[0], x[1]);
    if (SAME(s, "step"))
        return x[0] <= x[1];
    if (SAME(s, "fma"))
        return x[0] * x[1] + x[2];
    if (SAME(s, "mix"))
        return x[0] * (1 - x[2]) + x[1] * x[2];
    if (SAME(s, "clamp")) {
        if (x[1] > x[2])
            wgsl_fail(m, e->tok, "clamp from more to less");
        return CLAMP(x[0], x[1], x[2]);
    }
    if (SAME(s, "smoothstep")) {
        if (x[0] == x[1])
            wgsl_fail(m, e->tok, "smoothstep between equal edges");
        const f64 t = saturate((x[2] - x[0]) / (x[1] - x[0]));
        return t * t * (3 - 2 * t);
    }
    *ok = false;
    return 0;
}

/**
 * Work out a function of whole numbers, one of each argument.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @param t (const Type*) of the numbers
 * @param x (const i64*) three
 * @param ok (bool*)
 * @return (i64)
 */
static i64 on_whole(WgslModule* m, const Expr* e, const Type* t, const i64* x, bool* ok) {
    const Str s    = str_c(e->fn->name);
    const u32 bits = (u32)(u64)x[0];
    if (SAME(s, "abs"))
        return x[0] < 0 ? -x[0] : x[0];
    if (SAME(s, "sign"))
        return x[0] > 0 ? 1 : x[0] < 0 ? -1 : 0;
    if (SAME(s, "min"))
        return MIN(x[0], x[1]);
    if (SAME(s, "max"))
        return MAX(x[0], x[1]);
    if (SAME(s, "clamp")) {
        if (x[1] > x[2])
            wgsl_fail(m, e->tok, "clamp from more to less");
        return CLAMP(x[0], x[1], x[2]);
    }
    if (SAME(s, "countOneBits"))
        return __builtin_popcount(bits);
    if (SAME(s, "countLeadingZeros"))
        return bits ? __builtin_clz(bits) : 32;
    if (SAME(s, "countTrailingZeros"))
        return bits ? __builtin_ctz(bits) : 32;
    if (SAME(s, "firstTrailingBit"))
        return bits ? __builtin_ctz(bits) : -1;
    if (SAME(s, "firstLeadingBit")) {
        const u32 b = t->kind == TY_I32 && x[0] < 0 ? ~bits : bits;
        return b ? 31 - __builtin_clz(b) : -1;
    }
    if (SAME(s, "reverseBits"))
        return __builtin_bitreverse32(bits);
    *ok = false;
    return 0;
}

/**
 * Work out a function that treats every place of its vectors alone, or return NULL.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (Num*)
 */
static Num* each(WgslModule* m, const Expr* e) {
    const Type* s = ty_scalar(e->args[0]->t);
    const bool f  = ty_is_float(s);
    Num* r        = val_new(m, e->t);
    OnOne one     = NULL;
    bool ok       = e->nargs <= 3 && ty_scalar(e->t) == s;
    for (size_t i = 0; f && e->nargs == 1 && i < ARRAY_LEN(singles); i++)
        if (!strcmp(singles[i].name, e->fn->name))
            one = singles[i].f;
    if (f && e->nargs == 1 && !one)
        return NULL;
    for (u64 i = 0, n = ty_leaves(e->t); ok && i < n; i++) {
        f64 x[3] = {0};
        i64 k[3] = {0};
        for (u32 a = 0; a < e->nargs; a++) {
            const Num v = e->args[a]->v[ty_is_scalar(e->args[a]->t) ? 0 : i];
            if (ty_scalar(e->args[a]->t) != s)
                return NULL;
            x[a] = f ? v.f : 0;
            k[a] = f ? 0 : v.i;
        }
        if (f)
            r[i].f = one ? one(x[0]) : on_several(m, e, x, &ok);
        else
            r[i].i = on_whole(m, e, s, k, &ok);
        r[i] = ok ? val_check(m, s, r[i], e->tok) : r[i];
    }
    return ok ? r : NULL;
}

/**
 * Return the sum of the products of two vectors' numbers.
 * @param a (const Expr*)
 * @param b (const Expr*)
 * @return (f64)
 */
static f64 dot(const Expr* a, const Expr* b) {
    f64 sum = 0;
    for (u64 i = 0; i < ty_leaves(a->t); i++)
        sum += a->v[i].f * b->v[i].f;
    return sum;
}

/**
 * Work out dot on whole numbers.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (Num*)
 */
static Num* whole_dot(WgslModule* m, const Expr* e) {
    Num* r  = val_new(m, e->t);
    u64 sum = 0;
    for (u64 i = 0; i < ty_leaves(e->args[0]->t); i++)
        sum += (u64)e->args[0]->v[i].i * (u64)e->args[1]->v[i].i;
    *r = val_check(m, e->t, (Num){.i = (i64)sum}, e->tok);
    return r;
}

/**
 * Work out a function that looks at whole vectors, or return NULL.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (Num*)
 */
static Num* on_vectors(WgslModule* m, const Expr* e) {
    const Str s   = str_c(e->fn->name);
    const Expr *a = e->args[0], *b = e->nargs > 1 ? e->args[1] : NULL;
    const Type* of = ty_scalar(e->t);
    if (SAME(s, "dot") && ty_is_int(of))
        return whole_dot(m, e);
    Num* r      = val_new(m, e->t);
    const u64 n = ty_leaves(e->t);
    if (SAME(s, "dot")) {
        r->f = dot(a, b);
    } else if (SAME(s, "length")) {
        r->f = sqrt(dot(a, a));
    } else if (SAME(s, "distance")) {
        f64 sum = 0;
        for (u64 i = 0; i < ty_leaves(a->t); i++)
            sum += (a->v[i].f - b->v[i].f) * (a->v[i].f - b->v[i].f);
        r->f = sqrt(sum);
    } else if (SAME(s, "normalize")) {
        const f64 l = sqrt(dot(a, a));
        if (l == 0)
            wgsl_fail(m, e->tok, "a vector without length has no direction");
        for (u64 i = 0; i < n; i++)
            r[i].f = a->v[i].f / l;
    } else if (SAME(s, "cross")) {
        for (int i = 0; i < 3; i++) {
            const int j = (i + 1) % 3, k = (i + 2) % 3;
            r[i].f = a->v[j].f * b->v[k].f - a->v[k].f * b->v[j].f;
        }
    } else if (SAME(s, "reflect")) {
        const f64 d = 2 * dot(b, a);
        for (u64 i = 0; i < n; i++)
            r[i].f = a->v[i].f - d * b->v[i].f;
    } else if (SAME(s, "faceForward")) {
        const f64 d = dot(e->args[2], b);
        for (u64 i = 0; i < n; i++)
            r[i].f = d < 0 ? a->v[i].f : -a->v[i].f;
    } else if (SAME(s, "refract")) {
        const f64 d = dot(b, a), k = e->args[2]->v->f, q = 1 - k * k * (1 - d * d);
        for (u64 i = 0; i < n; i++)
            r[i].f = q < 0 ? 0 : k * a->v[i].f - (k * d + sqrt(q)) * b->v[i].f;
    } else if (SAME(s, "transpose")) {
        const u32 rows = a->t->rows;
        for (u64 i = 0; i < n; i++)
            r[i % rows * a->t->n + i / rows] = a->v[i];
        return r;
    } else {
        return NULL;
    }
    for (u64 i = 0; i < n; i++)
        r[i] = val_check(m, of, r[i], e->tok);
    return r;
}

/**
 * Return the bits of a number as memory holds it.
 * @param t (const Type*)
 * @param x (Num)
 * @return (u32)
 */
static u32 bits_of(const Type* t, Num x) {
    const f32 f = (f32)x.f;
    u32 u       = (u32)(u64)x.i;
    if (t->kind == TY_F32)
        memcpy(&u, &f, 4);
    return u;
}

/**
 * Work out bitcast between types of four bytes, or return NULL.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (Num*)
 */
static Num* bitcast(WgslModule* m, const Expr* e) {
    const Type *from = ty_scalar(e->args[0]->t), *to = ty_scalar(e->t);
    if (from->kind == TY_F16 || to->kind == TY_F16)
        return NULL;
    Num* r = val_new(m, e->t);
    for (u64 i = 0; i < ty_leaves(e->t); i++) {
        const u32 u = bits_of(from, e->args[0]->v[i]);
        f32 f;
        memcpy(&f, &u, 4);
        r[i].i = to->kind == TY_I32 ? (i64)(i32)u : (i64)u;
        if (to->kind == TY_F32)
            r[i] = val_check(m, to, (Num){.f = (f64)f}, e->tok);
    }
    return r;
}

/**
 * Work out frexp or modf.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (Num*)
 */
static Num* split(WgslModule* m, const Expr* e) {
    Num* r      = val_new(m, e->t);
    const u64 n = ty_leaves(e->args[0]->t);
    for (u64 i = 0; i < n; i++) {
        const f64 x = e->args[0]->v[i].f;
        int exp     = 0;
        if (e->fn->op == FN_MODF) {
            r[n + i].f = trunc(x);
            r[i].f     = x - r[n + i].f;
        } else {
            r[i].f     = frexp(x, &exp);
            r[n + i].i = exp;
        }
    }
    return r;
}

/**
 * Work out a function of the language whose arguments are known. NULL: that is left to the chip.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (Num*)
 */
Num* val_call(WgslModule* m, const Expr* e) {
    bool all = true, any = false;
    const Expr* a = e->args[0];
    switch ((FnOp)e->fn->op) {
    case FN_ALL:
    case FN_ANY: {
        Num* r = val_new(m, e->t);
        for (u64 i = 0; i < ty_leaves(a->t); i++) {
            all &= a->v[i].i != 0;
            any |= a->v[i].i != 0;
        }
        r->i = e->fn->op == FN_ALL ? all : any;
        return r;
    }
    case FN_SELECT: {
        Num* r        = val_new(m, e->t);
        const Expr* c = e->args[2];
        for (u64 i = 0; i < ty_leaves(e->t); i++)
            r[i] = e->args[c->v[ty_is_scalar(c->t) ? 0 : i].i ? 1 : 0]->v[i];
        return r;
    }
    case FN_BITCAST:
        return bitcast(m, e);
    case FN_FREXP:
    case FN_MODF:
        return split(m, e);
    case FN_PLAIN: {
        Num* r = val_bits(m, e);
        r      = r ? r : on_vectors(m, e);
        if (r || a->t->kind > TY_VEC || ty_scalar(e->t) != ty_scalar(a->t))
            return r;
        return each(m, e);
    }
    default:
        return NULL;
    }
}
