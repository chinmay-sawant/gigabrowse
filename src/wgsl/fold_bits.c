#include "internal.h"
#include <math.h>

/**
 * Return the bits of a number of 16 bits; one that is too large fails.
 * @param m (WgslModule*)
 * @param x (f64)
 * @param tok (u32)
 * @return (u32)
 */
static u32 half_bits(WgslModule* m, f64 x, u32 tok) {
    int e;
    x              = val_check(m, ty_of(m, TY_F16), (Num){.f = x}, tok).f;
    const u32 sign = signbit(x) ? 0x8000 : 0;
    const f64 f    = frexp(fabs(x), &e);
    if (x == 0)
        return sign;
    if (e < -13)
        return sign | (u32)ldexp(fabs(x), 24);
    return sign | (u32)(e + 14) << 10 | ((u32)ldexp(f, 11) & 1023);
}

/**
 * Return the number that 16 bits stand for; an infinite one fails.
 * @param m (WgslModule*)
 * @param u (u32)
 * @param tok (u32)
 * @return (f64)
 */
static f64 half_number(WgslModule* m, u32 u, u32 tok) {
    const int e = (int)(u >> 10 & 31);
    const f64 f = u & 1023;
    if (e == 31)
        wgsl_fail(m, tok, "this value cannot be represented");
    return copysign(e ? ldexp(1024 + f, e - 25) : ldexp(f, -24), u & 0x8000 ? -1.0 : 1.0);
}

typedef struct Packing {
    const char* name;
    u8 n, bits;
    char kind;
} Packing;

static const Packing packings[] = {{"pack2x16float", 2, 16, 'f'},   {"pack2x16snorm", 2, 16, 's'},
                                   {"pack2x16unorm", 2, 16, 'u'},   {"pack4x8snorm", 4, 8, 's'},
                                   {"pack4x8unorm", 4, 8, 'u'},     {"pack4xI8", 4, 8, 'i'},
                                   {"pack4xU8", 4, 8, 'w'},         {"pack4xI8Clamp", 4, 8, 'c'},
                                   {"pack4xU8Clamp", 4, 8, 'd'},    {"unpack2x16float", 2, 16, 'f'},
                                   {"unpack2x16snorm", 2, 16, 's'}, {"unpack2x16unorm", 2, 16, 'u'},
                                   {"unpack4x8snorm", 4, 8, 's'},   {"unpack4x8unorm", 4, 8, 'u'},
                                   {"unpack4xI8", 4, 8, 'i'},       {"unpack4xU8", 4, 8, 'w'}};

/**
 * Return a number as its place in a u32 holds it.
 * @param m (WgslModule*)
 * @param p (const Packing*)
 * @param x (Num)
 * @param tok (u32)
 * @return (u32)
 */
static u32 packed(WgslModule* m, const Packing* p, Num x, u32 tok) {
    const f64 most = (f64)((1u << (p->bits - 1)) - 1), all = (f64)((1u << p->bits) - 1);
    switch (p->kind) {
    case 'f':
        return half_bits(m, x.f, tok);
    case 's':
        return (u32)(i32)floor(0.5 + most * CLAMP(x.f, -1, 1));
    case 'u':
        return (u32)floor(0.5 + all * CLAMP(x.f, 0, 1));
    case 'c':
        return (u32)(i32)CLAMP(x.i, -128, 127);
    case 'd':
        return (u32)MIN(x.i, 255);
    default:
        return (u32)(u64)x.i;
    }
}

/**
 * Return the number that a place in a u32 holds.
 * @param m (WgslModule*)
 * @param p (const Packing*)
 * @param u (u32)
 * @param tok (u32)
 * @return (Num)
 */
static Num unpacked(WgslModule* m, const Packing* p, u32 u, u32 tok) {
    const i32 up      = 32 - p->bits;
    const i32 whole   = (i32)(u << up) >> up;
    const u32 natural = u & ((1u << p->bits) - 1);
    const f64 most = (f64)((1u << (p->bits - 1)) - 1), all = (f64)((1u << p->bits) - 1);
    switch (p->kind) {
    case 'f':
        return (Num){.f = half_number(m, natural, tok)};
    case 's':
        return (Num){.f = (f32)MAX(whole / most, -1)};
    case 'u':
        return (Num){.f = (f32)(natural / all)};
    case 'i':
        return (Num){.i = whole};
    default:
        return (Num){.i = natural};
    }
}

/**
 * Work out a function that packs or unpacks, or return NULL.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (Num*)
 */
static Num* packing(WgslModule* m, const Expr* e) {
    const Packing* p = NULL;
    for (size_t i = 0; i < ARRAY_LEN(packings); i++)
        if (!strcmp(packings[i].name, e->fn->name))
            p = &packings[i];
    if (!p)
        return NULL;
    Num* r       = val_new(m, e->t);
    const Num* v = e->args[0]->v;
    u32 sum      = 0;
    for (u32 i = 0; i < p->n; i++) {
        if (e->fn->name[0] == 'u')
            r[i] = unpacked(m, p, (u32)v->i >> (i * p->bits), e->tok);
        else
            sum |= (packed(m, p, v[i], e->tok) & ((1u << p->bits) - 1)) << (i * p->bits);
    }
    if (e->fn->name[0] == 'p')
        r->i = sum;
    return r;
}

/**
 * Work out extractBits or insertBits.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @param insert (bool)
 * @return (Num*)
 */
static Num* some_bits(WgslModule* m, const Expr* e, bool insert) {
    const Type* s = ty_scalar(e->t);
    const i64 at = e->args[insert ? 2 : 1]->v->i, n = e->args[insert ? 3 : 2]->v->i;
    Num* r = val_new(m, e->t);
    if (at + n > 32)
        wgsl_fail(m, e->tok, "there are only 32 bits");
    const u64 mask = ((1ull << n) - 1) << at;
    for (u64 i = 0; i < ty_leaves(e->t); i++) {
        const u32 x = (u32)(u64)e->args[0]->v[i].i;
        u64 y       = (x & mask) >> at;
        if (insert)
            y = (x & ~mask) | (((u64)e->args[1]->v[i].i << at) & mask);
        else if (s->kind == TY_I32 && n && y >> (n - 1) & 1)
            y |= ~0ull << n;
        r[i] = val_check(m, s, (Num){.i = (i64)(u32)y}, e->tok);
    }
    return r;
}

/**
 * Return the determinant of a square matrix, by its first column.
 * @param v (const f64*) column by column
 * @param n (int)
 * @return (f64)
 */
static f64 determinant(const f64* v, int n) {
    f64 sum = 0;
    if (n == 1)
        return v[0];
    for (int row = 0; row < n; row++) {
        f64 rest[9];
        int k = 0;
        for (int c = 1; c < n; c++)
            for (int i = 0; i < n; i++)
                if (i != row)
                    rest[k++] = v[c * n + i];
        sum += (row & 1 ? -1 : 1) * v[row] * determinant(rest, n - 1);
    }
    return sum;
}

/**
 * Work out a function of this file, or return NULL.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (Num*)
 */
Num* val_bits(WgslModule* m, const Expr* e) {
    const Str s = str_c(e->fn->name);
    if (SAME(s, "extractBits") || SAME(s, "insertBits"))
        return some_bits(m, e, SAME(s, "insertBits"));
    if (SAME(s, "determinant")) {
        Num* r = val_new(m, e->t);
        f64 v[16];
        for (u64 i = 0; i < ty_leaves(e->args[0]->t); i++)
            v[i] = e->args[0]->v[i].f;
        *r = val_check(m, e->t, (Num){.f = determinant(v, e->args[0]->t->n)}, e->tok);
        return r;
    }
    if (SAME(s, "dot4U8Packed") || SAME(s, "dot4I8Packed")) {
        const Packing p = {"", 4, 8, SAME(s, "dot4I8Packed") ? 'i' : 'w'};
        Num* r          = val_new(m, e->t);
        for (u32 i = 0; i < 4; i++)
            r->i += unpacked(m, &p, (u32)e->args[0]->v->i >> (i * 8), e->tok).i *
                    unpacked(m, &p, (u32)e->args[1]->v->i >> (i * 8), e->tok).i;
        return r;
    }
    if (SAME(s, "ldexp")) {
        Num* r = val_new(m, e->t);
        for (u64 i = 0; i < ty_leaves(e->t); i++)
            r[i] = val_check(
                m, ty_scalar(e->t),
                (Num){.f = ldexp(e->args[0]->v[i].f, (int)CLAMP(e->args[1]->v[i].i, -5000, 5000))},
                e->tok);
        return r;
    }
    return packing(m, e);
}
