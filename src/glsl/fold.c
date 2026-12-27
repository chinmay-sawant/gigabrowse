#include "internal.h"
#include <math.h>

/**
 * Return a value as another base type.
 * @param v (Cell)
 * @param from (u8)
 * @param to (u8)
 * @return (Cell)
 */
static Cell convert(Cell v, u8 from, u8 to) {
    if (from == to)
        return v;
    if (to == GL_BASE_BOOL)
        return (Cell){.u = from == GL_BASE_FLOAT ? v.f != 0 : v.u != 0};
    if (to == GL_BASE_FLOAT)
        return (Cell){.f = from == GL_BASE_INT ? (f32)v.i : (f32)v.u};
    if (from != GL_BASE_FLOAT)
        return v;
    const f64 d = isnan(v.f) ? 0 : (f64)v.f;
    return to == GL_BASE_INT
               ? (Cell){.i = (i32)CLAMP(d, -2147483648.0, 2147483647.0)}
               : (Cell){.u = d < 0 ? (u32)(i32)MAX(d, -2147483648.0) : (u32)MIN(d, 4294967295.0)};
}

/**
 * Apply an operator to two floats.
 * @param op (Op)
 * @param a (f32)
 * @param b (f32)
 * @param o (Cell*)
 * @return (bool)
 */
static bool fold_float(Op op, f32 a, f32 b, Cell* o) {
    switch (op) {
    case OP_ADD:
        o->f = a + b;
        return true;
    case OP_SUB:
        o->f = a - b;
        return true;
    case OP_MUL:
        o->f = a * b;
        return true;
    case OP_DIV:
        o->f = a / b;
        return b != 0;
    case OP_LT:
        o->u = a < b;
        return true;
    case OP_GT:
        o->u = a > b;
        return true;
    case OP_LE:
        o->u = a <= b;
        return true;
    case OP_GE:
        o->u = a >= b;
        return true;
    default:
        return false;
    }
}

/**
 * Apply an operator to two integers; what overflows wraps.
 * @param op (Op)
 * @param is_signed (bool)
 * @param a (u32)
 * @param b (u32)
 * @param o (Cell*)
 * @return (bool)
 */
static bool fold_int(Op op, bool is_signed, u32 a, u32 b, Cell* o) {
    const i64 x = is_signed ? (i32)a : (i64)a, y = is_signed ? (i32)b : (i64)b;
    switch (op) {
    case OP_ADD:
        o->u = a + b;
        return true;
    case OP_SUB:
        o->u = a - b;
        return true;
    case OP_MUL:
        o->u = a * b;
        return true;
    case OP_DIV:
        o->u = y ? (u32)(x / y) : 0;
        return y != 0;
    case OP_MOD:
        o->u = y ? (u32)(x % y) : 0;
        return y != 0;
    case OP_SHL:
        o->u = a << (b & 31);
        return true;
    case OP_SHR:
        o->u = (u32)(x >> (b & 31));
        return true;
    case OP_AND:
        o->u = a & b;
        return true;
    case OP_OR:
        o->u = a | b;
        return true;
    case OP_XOR:
        o->u = a ^ b;
        return true;
    case OP_LT:
        o->u = x < y;
        return true;
    case OP_GT:
        o->u = x > y;
        return true;
    case OP_LE:
        o->u = x <= y;
        return true;
    case OP_GE:
        o->u = x >= y;
        return true;
    case OP_LAND:
        o->u = a && b;
        return true;
    case OP_LOR:
        o->u = a || b;
        return true;
    case OP_LXOR:
        o->u = !a != !b;
        return true;
    default:
        return false;
    }
}

/**
 * Work out an operator between two known values.
 * @param e (const Expr*)
 * @param o (Cell*)
 * @return (bool)
 */
static bool fold_binary(const Expr* e, Cell* o) {
    const Expr *a = e->a, *b = e->b;
    const int na = a->t.rows * a->t.cols, nb = b->t.rows * b->t.cols;
    if (e->op == OP_EQ || e->op == OP_NE) {
        bool same = true;
        for (int i = 0; i < na; i++)
            same &= a->t.base == GL_BASE_FLOAT ? a->value[i].f == b->value[i].f
                                               : a->value[i].u == b->value[i].u;
        o->u = same == (e->op == OP_EQ);
        return true;
    }
    if (e->op == OP_MUL && na > 1 && nb > 1 && (a->t.cols > 1 || b->t.cols > 1))
        return false;
    for (int i = 0; i < MAX(na, nb); i++) {
        const Cell x = a->value[na > 1 ? i : 0], y = b->value[nb > 1 ? i : 0];
        if (!(a->t.base == GL_BASE_FLOAT
                  ? fold_float(e->op, x.f, y.f, &o[i])
                  : fold_int(e->op, a->t.base == GL_BASE_INT, x.u, y.u, &o[i])))
            return false;
    }
    return true;
}

/**
 * Work out an operator on a known value.
 * @param e (const Expr*)
 * @param o (Cell*)
 * @return (bool)
 */
static bool fold_unary(const Expr* e, Cell* o) {
    for (int i = 0; i < e->t.rows * e->t.cols; i++) {
        const Cell v = e->a->value[i];
        switch (e->op) {
        case OP_POS:
            o[i] = v;
            break;
        case OP_NOT:
            o[i].u = !v.u;
            break;
        case OP_BITNOT:
            o[i].u = ~v.u;
            break;
        case OP_NEG:
            if (e->t.base == GL_BASE_FLOAT)
                o[i].f = -v.f;
            else
                o[i].u = 0u - v.u;
            break;
        default:
            return false;
        }
    }
    return true;
}

/**
 * Work out a constructor of a scalar, vector or matrix.
 * @param e (const Expr*)
 * @param o (Cell*)
 * @return (void)
 */
static void fold_ctor(const Expr* e, Cell* o) {
    const int need = e->t.rows * e->t.cols;
    const GType a  = e->args[0]->t;
    if (e->nargs == 1 && (e->t.cols > 1 || type_scalar(a))) {
        for (int i = 0; i < need; i++) {
            const int col = i / e->t.rows, row = i % e->t.rows;
            if (a.cols > 1 && col < a.cols && row < a.rows)
                o[i] = e->args[0]->value[col * a.rows + row];
            else if (a.cols > 1 || (e->t.cols > 1 && col != row && type_scalar(a)))
                o[i].f = a.cols > 1 && col == row ? 1 : 0;
            else
                o[i] = convert(e->args[0]->value[type_scalar(a) ? 0 : i], a.base, e->t.base);
        }
        return;
    }
    int n = 0;
    for (int i = 0; i < e->nargs; i++)
        for (int k = 0; k < e->args[i]->t.rows * e->args[i]->t.cols && n < need; k++)
            o[n++] = convert(e->args[i]->value[k], e->args[i]->t.base, e->t.base);
}

/**
 * Tell whether every value an expression is made of is known.
 * @param e (const Expr*)
 * @return (bool)
 */
static bool known(const Expr* e) {
    for (int i = 0; i < e->nargs; i++)
        if (!e->args[i]->value)
            return false;
    return (!e->a || e->a->value) && (!e->b || e->b->value) && (!e->c || e->c->value);
}

/**
 * Set e->value if e is constant and what it consists of is known.
 * @param c (Compiler*)
 * @param e (Expr*)
 * @return (void)
 */
void glsl_fold(Compiler* c, Expr* e) {
    if (!e->constant || !type_plain(e->t) || !known(e))
        return;
    Cell* o = arena_array(c->mem, Cell, e->t.rows * e->t.cols);
    bool ok = true;
    switch (e->kind) {
    case EX_BINARY:
        ok = fold_binary(e, o);
        break;
    case EX_UNARY:
        ok = fold_unary(e, o);
        break;
    case EX_CTOR:
        fold_ctor(e, o);
        break;
    case EX_COND:
        o = e->a->value->u ? e->b->value : e->c->value;
        break;
    case EX_SWIZZLE:
        for (int i = 0; i < e->t.rows; i++)
            o[i] = e->a->value[e->swizzle[i]];
        break;
    case EX_INDEX:
        o = e->a->value + e->b->value->u * (u32)(e->t.rows * e->t.cols);
        break;
    default:
        ok = false;
    }
    if (ok)
        e->value = o;
}
