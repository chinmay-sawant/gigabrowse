#include "internal.h"
#include <math.h>

/**
 * Make a value that is all zero; NULL: it would have too many numbers.
 * @param m (WgslModule*)
 * @param t (const Type*)
 * @return (Num*)
 */
Num* val_new(WgslModule* m, const Type* t) {
    const u64 n = ty_leaves(t);
    if (n > LEAVES_MAX)
        return NULL;
    m->work += n;
    if (m->work > WORK_MAX)
        wgsl_fail(m, m->at, "too much is worked out before the shader runs");
    return arena_array(&m->mem, Num, n + 1);
}

/**
 * Round a number as its type does.
 * @param t (const Type*)
 * @param x (f64)
 * @return (f64)
 */
f64 val_round(const Type* t, f64 x) {
    if (t->kind == TY_F32)
        return (f32)x;
    if (t->kind != TY_F16 || !isfinite(x) || x == 0)
        return x;
    int e;
    frexp(x, &e);
    e = MAX(e, -13);
    x = ldexp(rint(ldexp(x, 11 - e)), e - 11);
    return fabs(x) > 65504 ? copysign(INFINITY, x) : x;
}

/**
 * Bring the result of an operation into the range of its type, or fail where that is an error.
 * @param m (WgslModule*)
 * @param t (const Type*) scalar
 * @param x (Num)
 * @param tok (u32)
 * @return (Num)
 */
Num val_check(WgslModule* m, const Type* t, Num x, u32 tok) {
    if (ty_is_float(t)) {
        x.f = val_round(t, x.f);
        if (!isfinite(x.f))
            wgsl_fail(m, tok, "this value cannot be represented");
    } else if (t->kind == TY_I32) {
        x.i = (i32)(u32)(u64)x.i;
    } else if (t->kind == TY_U32) {
        x.i = (u32)(u64)x.i;
    }
    return x;
}

/**
 * Convert a fraction to a whole number, at most as far as the type goes.
 * @param x (f64)
 * @param to (const Type*)
 * @return (i64)
 */
static i64 whole(f64 x, const Type* to) {
    const f64 lo = to->kind == TY_U32 ? 0 : INT32_MIN,
              hi = to->kind == TY_U32 ? UINT32_MAX : INT32_MAX;
    return isnan(x) ? 0 : (i64)trunc(CLAMP(x, lo, hi));
}

/**
 * Convert one number.
 * @param m (WgslModule*)
 * @param x (Num)
 * @param from (const Type*)
 * @param to (const Type*)
 * @param tok (u32)
 * @param explicit (bool)
 * @return (Num)
 */
static Num convert(WgslModule* m, Num x, const Type* from, const Type* to, u32 tok, bool explicit) {
    Num r = x;
    if (from == to)
        return x;
    if (to->kind == TY_BOOL) {
        r.i = ty_is_float(from) ? x.f != 0 : x.i != 0;
    } else if (ty_is_float(to)) {
        r.f = ty_is_float(from) ? x.f : (f64)x.i;
        return val_check(m, to, r, tok);
    } else if (ty_is_float(from)) {
        r.i = whole(x.f, to);
        if (from->kind == TY_AFLOAT && !explicit)
            wgsl_fail(m, tok, "a number with a fraction does not become a whole one by itself");
    } else if (from->kind == TY_AINT) {
        if ((to->kind == TY_I32 && (x.i < INT32_MIN || x.i > INT32_MAX)) ||
            (to->kind == TY_U32 && (x.i < 0 || x.i > UINT32_MAX)))
            wgsl_fail(m, tok, "%lld is out of range", (long long)x.i);
    } else {
        return val_check(m, to, r, tok);
    }
    return r;
}

/**
 * Convert a value to a type of the same shape.
 * @param m (WgslModule*)
 * @param v (const Num*)
 * @param from (const Type*)
 * @param to (const Type*)
 * @param tok (u32)
 * @param explicit (bool) script asked for it by name
 * @return (Num*)
 */
Num* val_convert(WgslModule* m, const Num* v, const Type* from, const Type* to, u32 tok,
                 bool explicit) {
    Num* r      = val_new(m, to);
    const u64 n = r ? ty_leaves(to) : 0;
    if (from->kind == TY_STRUCT) {
        const Member *a = from->s->m, *b = to->s->m;
        const u64 half = ty_leaves(a[0].t);
        for (u64 i = 0; i < n; i++)
            r[i] = convert(m, v[i], ty_scalar(a[i >= half].t), ty_scalar(b[i >= half].t), tok,
                           explicit);
        return r;
    }
    from = ty_scalar(from);
    to   = ty_scalar(to);
    if (from->kind == TY_STRUCT) {
        for (u64 i = 0; i < n; i++)
            r[i] = v[i];
        return r;
    }
    for (u64 i = 0; i < n; i++)
        r[i] = convert(m, v[i], from, to, tok, explicit);
    return r;
}

/**
 * Return an element of a value: of a vector, a column of a matrix, or of an array.
 * @param m (WgslModule*)
 * @param t (const Type*) of the element
 * @param v (const Num*)
 * @param i (u64)
 * @return (Num*)
 */
Num* val_part(WgslModule* m, const Type* t, const Num* v, u64 i) {
    Num* r = val_new(m, t);
    if (!r)
        return NULL;
    const u64 n = ty_leaves(t);
    memcpy(r, v + n * i, n * sizeof *r);
    return r;
}

/**
 * Compare two numbers.
 * @param op (u32)
 * @param less (bool)
 * @param same (bool)
 * @return (bool)
 */
static bool relation(u32 op, bool less, bool same) {
    switch (op) {
    case '<':
        return less;
    case OP2('<', '='):
        return less || same;
    case '>':
        return !less && !same;
    case OP2('>', '='):
        return !less;
    case OP2('=', '='):
        return same;
    default:
        return !same;
    }
}

/**
 * Work out one operation on fractions.
 * @param m (WgslModule*)
 * @param op (u32)
 * @param x (f64)
 * @param y (f64)
 * @param tok (u32)
 * @return (f64)
 */
static f64 on_floats(WgslModule* m, u32 op, f64 x, f64 y, u32 tok) {
    switch (op) {
    case '+':
        return x + y;
    case '-':
        return x - y;
    case '*':
        return x * y;
    case '/':
    case '%':
        if (y == 0)
            wgsl_fail(m, tok, "division by zero");
        return op == '/' ? x / y : fmod(x, y);
    default:
        wgsl_fail(m, tok, "this operator does not go with these types");
    }
}

/**
 * Shift a whole number.
 * @param m (WgslModule*)
 * @param t (const Type*) of what is shifted
 * @param left (bool)
 * @param x (i64)
 * @param by (i64)
 * @param tok (u32)
 * @return (i64)
 */
static i64 shift(WgslModule* m, const Type* t, bool left, i64 x, i64 by, u32 tok) {
    const int width = t->kind == TY_AINT ? 64 : 32;
    if (by < 0 || (by >= width && (t->kind != TY_AINT || left)))
        wgsl_fail(m, tok, "shifting by so many places is not possible");
    if (!left)
        return x >> MIN(by, 63);
    const i64 r = (i64)((u64)x << by);
    if (t->kind == TY_U32 && (r >> 32))
        wgsl_fail(m, tok, "shifting left loses digits");
    if ((t->kind == TY_AINT && r >> by != x) || (t->kind == TY_I32 && r != (i32)(u32)(u64)r))
        wgsl_fail(m, tok, "shifting left changes the sign or loses digits");
    return r;
}

/**
 * Work out one operation on whole numbers.
 * @param m (WgslModule*)
 * @param t (const Type*)
 * @param op (u32)
 * @param x (i64)
 * @param y (i64)
 * @param tok (u32)
 * @return (i64)
 */
static i64 on_ints(WgslModule* m, const Type* t, u32 op, i64 x, i64 y, u32 tok) {
    i64 r     = 0;
    bool over = false;
    switch (op) {
    case '+':
        over = __builtin_add_overflow(x, y, &r);
        break;
    case '-':
        over = __builtin_sub_overflow(x, y, &r);
        break;
    case '*':
        over = __builtin_mul_overflow(x, y, &r);
        break;
    case '/':
    case '%':
        if (!y)
            wgsl_fail(m, tok, "division by zero");
        over = y == -1 && x == (t->kind == TY_AINT ? INT64_MIN : INT32_MIN);
        r    = over ? 0 : op == '/' ? x / y : x % y;
        if (over)
            wgsl_fail(m, tok, "this value cannot be represented");
        break;
    case '&':
        return x & y;
    case '|':
        return x | y;
    case '^':
        return x ^ y;
    case OP2('<', '<'):
    case OP2('>', '>'):
        return shift(m, t, op == OP2('<', '<'), x, y, tok);
    default:
        break;
    }
    if (over && t->kind == TY_AINT)
        wgsl_fail(m, tok, "this value cannot be represented");
    return r;
}

/**
 * Multiply where a matrix takes part.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (Num*)
 */
static Num* product(WgslModule* m, const Expr* e) {
    const Type *a = e->a->t, *b = e->b->t, *s = ty_scalar(e->t);
    Num* r       = val_new(m, e->t);
    const Num *x = e->a->v, *y = e->b->v;

    const int rows = a->kind == TY_MAT ? a->rows : 1, inner = a->n;
    const int cols = b->kind == TY_MAT ? b->n : 1;
    for (int c = 0; c < cols; c++)
        for (int k = 0; k < rows; k++) {
            f64 sum = 0;
            for (int i = 0; i < inner; i++)
                sum += x[i * rows + k].f * y[c * inner + i].f;
            r[c * rows + k] = val_check(m, s, (Num){.f = sum}, e->tok);
        }
    return r;
}

/**
 * Tell whether an operator is == or !=, which also compare booleans.
 * @param op (u32)
 * @return (bool)
 */
static bool is_equality(u32 op) { return op == OP2('=', '=') || op == OP2('!', '='); }

/**
 * Work out a binary operation whose operands are known.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (Num*)
 */
Num* val_binary(WgslModule* m, const Expr* e) {
    const Type *a = e->a->t, *b = e->b->t, *s = ty_scalar(a);
    const bool grid = a->kind == TY_MAT || b->kind == TY_MAT;
    if (e->op == '*' && grid && !ty_is_scalar(a) && !ty_is_scalar(b))
        return product(m, e);
    Num* r       = val_new(m, e->t);
    const u64 n  = ty_leaves(e->t);
    const u64 sa = ty_is_scalar(a) ? 0 : 1, sb = ty_is_scalar(b) ? 0 : 1;
    const bool logic    = e->op == OP2('&', '&') || e->op == OP2('|', '|');
    const bool relative = !logic && e->t != a && ty_scalar(e->t)->kind == TY_BOOL;
    for (u64 i = 0; i < n; i++) {
        const Num x = e->a->v[i * sa], y = e->b->v[i * sb];
        if (logic)
            r[i].i = e->op == OP2('&', '&') ? x.i && y.i : x.i || y.i;
        else if (relative || is_equality(e->op))
            r[i].i = ty_is_float(s) ? relation(e->op, x.f < y.f, x.f == y.f)
                                    : relation(e->op, x.i < y.i, x.i == y.i);
        else if (ty_is_float(s))
            r[i] = val_check(m, s, (Num){.f = on_floats(m, e->op, x.f, y.f, e->tok)}, e->tok);
        else
            r[i] = val_check(m, s, (Num){.i = on_ints(m, s, e->op, x.i, y.i, e->tok)}, e->tok);
    }
    return r;
}

/**
 * Work out a unary operation whose operand is known.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (Num*)
 */
Num* val_unary(WgslModule* m, const Expr* e) {
    const Type* s = ty_scalar(e->t);
    Num* r        = val_new(m, e->t);
    for (u64 i = 0, n = ty_leaves(e->t); i < n; i++) {
        const Num x = e->a->v[i];
        if (e->kind == EX_NOT)
            r[i].i = !x.i;
        else if (e->kind == EX_BITNOT)
            r[i] = val_check(m, s, (Num){.i = ~x.i}, e->tok);
        else if (ty_is_float(s))
            r[i].f = -x.f;
        else
            r[i] = val_check(m, s, (Num){.i = on_ints(m, s, '-', 0, x.i, e->tok)}, e->tok);
    }
    return r;
}
