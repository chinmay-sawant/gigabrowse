#include "wasm.h"

typedef i8 VI8 __attribute__((vector_size(16)));
typedef u8 VU8 __attribute__((vector_size(16)));
typedef i16 VI16 __attribute__((vector_size(16)));
typedef u16 VU16 __attribute__((vector_size(16)));
typedef i32 VI32 __attribute__((vector_size(16)));
typedef u32 VU32 __attribute__((vector_size(16)));
typedef i64 VI64 __attribute__((vector_size(16)));
typedef u64 VU64 __attribute__((vector_size(16)));
typedef f32 VF32 __attribute__((vector_size(16)));
typedef f64 VF64 __attribute__((vector_size(16)));

typedef union V128 {
    VI8 i8;
    VU8 u8;
    VI16 i16;
    VU16 u16;
    VI32 i32;
    VU32 u32;
    VI64 i64;
    VU64 u64;
    VF32 f32;
    VF64 f64;
} V128;

#define CASE(n, stmt)                                                                              \
    case n:                                                                                        \
        stmt;                                                                                      \
        break;
#define EACH(op, n, stmt)                                                                          \
    case op:                                                                                       \
        for (int i = 0; i < (n); i++)                                                              \
            stmt;                                                                                  \
        break;
#define COMPARE(op, S, U, R)                                                                       \
    CASE((op) + 0, r.R = (__typeof__(r.R))(a.U == b.U))                                            \
    CASE((op) + 1, r.R = (__typeof__(r.R))(a.U != b.U))                                            \
    CASE((op) + 2, r.R = (__typeof__(r.R))(a.S < b.S))                                             \
    CASE((op) + 3, r.R = (__typeof__(r.R))(a.U < b.U))                                             \
    CASE((op) + 4, r.R = (__typeof__(r.R))(a.S > b.S))                                             \
    CASE((op) + 5, r.R = (__typeof__(r.R))(a.U > b.U))                                             \
    CASE((op) + 6, r.R = (__typeof__(r.R))(a.S <= b.S))                                            \
    CASE((op) + 7, r.R = (__typeof__(r.R))(a.U <= b.U))                                            \
    CASE((op) + 8, r.R = (__typeof__(r.R))(a.S >= b.S))                                            \
    CASE((op) + 9, r.R = (__typeof__(r.R))(a.U >= b.U))
#define FCOMPARE(op, F, R)                                                                         \
    CASE((op) + 0, r.R = (__typeof__(r.R))(a.F == b.F))                                            \
    CASE((op) + 1, r.R = (__typeof__(r.R))(a.F != b.F))                                            \
    CASE((op) + 2, r.R = (__typeof__(r.R))(a.F < b.F))                                             \
    CASE((op) + 3, r.R = (__typeof__(r.R))(a.F > b.F))                                             \
    CASE((op) + 4, r.R = (__typeof__(r.R))(a.F <= b.F))                                            \
    CASE((op) + 5, r.R = (__typeof__(r.R))(a.F >= b.F))
#define SHIFTS(op, S, U, T, n, bits)                                                               \
    EACH((op) + 0, n, r.U[i] = (T)(a.U[i] << (count & ((bits) - 1))))                              \
    EACH((op) + 1, n, r.S[i] = a.S[i] >> (count & ((bits) - 1)))                                   \
    EACH((op) + 2, n, r.U[i] = a.U[i] >> (count & ((bits) - 1)))
#define EXTEND(op, WS, WU, NS, NU, n)                                                              \
    EACH((op) + 0, n, r.WS[i] = a.NS[i])                                                           \
    EACH((op) + 1, n, r.WS[i] = a.NS[i + (n)])                                                     \
    EACH((op) + 2, n, r.WU[i] = a.NU[i])                                                           \
    EACH((op) + 3, n, r.WU[i] = a.NU[i + (n)])
#define EXTMUL(op, WS, WU, TS, TU, NS, NU, n)                                                      \
    EACH((op) + 0, n, r.WS[i] = (TS)((TS)a.NS[i] * (TS)b.NS[i]))                                   \
    EACH((op) + 1, n, r.WS[i] = (TS)((TS)a.NS[i + (n)] * (TS)b.NS[i + (n)]))                       \
    EACH((op) + 2, n, r.WU[i] = (TU)((TU)a.NU[i] * (TU)b.NU[i]))                                   \
    EACH((op) + 3, n, r.WU[i] = (TU)((TU)a.NU[i + (n)] * (TU)b.NU[i + (n)]))
#define MINMAX(op, S, U, n)                                                                        \
    EACH((op) + 0, n, r.S[i] = MIN(a.S[i], b.S[i]))                                                \
    EACH((op) + 1, n, r.U[i] = MIN(a.U[i], b.U[i]))                                                \
    EACH((op) + 2, n, r.S[i] = MAX(a.S[i], b.S[i]))                                                \
    EACH((op) + 3, n, r.U[i] = MAX(a.U[i], b.U[i]))
#define FLOAT_OPS(op, F, U, T, n, sign, SQRT, FMIN, FMAX)                                          \
    CASE((op) + 0, r.U = a.U & ~(sign))                                                            \
    CASE((op) + 1, r.U = a.U ^ (sign))                                                             \
    EACH((op) + 3, n, r.F[i] = SQRT(a.F[i]))                                                       \
    CASE((op) + 4, r.F = a.F + b.F)                                                                \
    CASE((op) + 5, r.F = a.F - b.F)                                                                \
    CASE((op) + 6, r.F = a.F * b.F)                                                                \
    CASE((op) + 7, r.F = a.F / b.F)                                                                \
    EACH((op) + 8, n, r.F[i] = FMIN(a.F[i], b.F[i]))                                               \
    EACH((op) + 9, n, r.F[i] = FMAX(a.F[i], b.F[i]))                                               \
    EACH((op) + 10, n, r.F[i] = b.F[i] < a.F[i] ? b.F[i] : a.F[i])                                 \
    EACH((op) + 11, n, r.F[i] = a.F[i] < b.F[i] ? b.F[i] : a.F[i])

/**
 * Convert to an integer in [lo, hi], NaN to 0.
 * @param x (f64)
 * @param lo (f64)
 * @param hi (f64)
 * @return (i64)
 */
static i64 trunc_sat(f64 x, f64 lo, f64 hi) { return x != x ? 0 : (i64)CLAMP(x, lo, hi); }

/**
 * Collect the sign bits of n lanes, or tell whether every lane is not 0 (all).
 * @param v (const V128*)
 * @param n (int)
 * @param all (bool)
 * @return (u32)
 */
static u32 reduce(const V128* v, int n, bool all) {
    u32 mask = 0;
    for (int i = 0; i < n; i++) {
        i64 x = n == 16 ? v->i8[i] : n == 8 ? v->i16[i] : n == 4 ? v->i32[i] : v->i64[i];
        if (all && !x)
            return 0;
        mask |= (u32)(x < 0) << i;
    }
    return all ? 1 : mask;
}

/**
 * Operations with a result that is a number: lane extraction, any_true, all_true, bitmask. false:
 * sub is none of them.
 * @param sub (u32)
 * @param v (const V128*)
 * @param s (WSlot*)
 * @param lane (u32)
 * @return (bool)
 */
static bool to_number(u32 sub, const V128* v, WSlot* s, u32 lane) {
    switch (sub) {
        CASE(21, s->u = (u32)(i32)v->i8[lane])
        CASE(22, s->u = v->u8[lane])
        CASE(24, s->u = (u32)(i32)v->i16[lane])
        CASE(25, s->u = v->u16[lane])
        CASE(27, s->u = v->u32[lane])
        CASE(29, s->u = v->u64[lane])
        CASE(31, s->u = v->u32[lane])
        CASE(33, s->u = v->u64[lane])
        CASE(83, s->u = (v->u64[0] | v->u64[1]) != 0)
        CASE(99, s->u = reduce(v, 16, true))
        CASE(100, s->u = reduce(v, 16, false))
        CASE(131, s->u = reduce(v, 8, true))
        CASE(132, s->u = reduce(v, 8, false))
        CASE(163, s->u = reduce(v, 4, true))
        CASE(164, s->u = reduce(v, 4, false))
        CASE(195, s->u = reduce(v, 2, true))
        CASE(196, s->u = reduce(v, 2, false))
    default:
        return false;
    }
    return true;
}

/**
 * Splats and lane replacement: a vector from numbers. x is the number, r the vector that changes.
 * @param sub (u32)
 * @param v (V128*)
 * @param x (WSlot)
 * @param lane (u32)
 * @return (bool)
 */
static bool from_number(u32 sub, V128* v, WSlot x, u32 lane) {
    V128 r = *v;
    switch (sub) {
        EACH(15, 16, r.u8[i] = (u8)x.w)
        EACH(16, 8, r.u16[i] = (u16)x.w)
        EACH(17, 4, r.u32[i] = x.w)
        EACH(18, 2, r.u64[i] = x.u)
        EACH(19, 4, r.u32[i] = x.w)
        EACH(20, 2, r.u64[i] = x.u)
        CASE(23, r.u8[lane] = (u8)x.w)
        CASE(26, r.u16[lane] = (u16)x.w)
        CASE(28, r.u32[lane] = x.w)
        CASE(30, r.u64[lane] = x.u)
        CASE(32, r.u32[lane] = x.w)
        CASE(34, r.u64[lane] = x.u)
    default:
        return false;
    }
    *v = r;
    return true;
}

/**
 * Integer operations on lanes of 8 bits, and what works on all bits.
 * @param sub (u32)
 * @param a (V128)
 * @param b (V128)
 * @param c (V128)
 * @param count (u32)
 * @return (V128)
 */
static V128 bytes_op(u32 sub, V128 a, V128 b, V128 c, u32 count) {
    V128 r = {0};
    switch (sub) {
        EACH(13, 16, r.u8[i] = c.u8[i] < 16 ? a.u8[c.u8[i]] : b.u8[c.u8[i] & 15])
        EACH(14, 16, r.u8[i] = b.u8[i] < 16 ? a.u8[b.u8[i]] : 0)
        COMPARE(35, i8, u8, i8)
        CASE(77, r.u64 = ~a.u64)
        CASE(78, r.u64 = a.u64 & b.u64)
        CASE(79, r.u64 = a.u64 & ~b.u64)
        CASE(80, r.u64 = a.u64 | b.u64)
        CASE(81, r.u64 = a.u64 ^ b.u64)
        CASE(82, r.u64 = (a.u64 & c.u64) | (b.u64 & ~c.u64))
        EACH(96, 16, r.u8[i] = (u8)(a.i8[i] < 0 ? -a.i8[i] : a.i8[i]))
        CASE(97, r.u8 = -a.u8)
        EACH(98, 16, r.u8[i] = (u8)__builtin_popcount(a.u8[i]))
        EACH(101, 16, r.i8[i] = (i8)CLAMP(i < 8 ? a.i16[i] : b.i16[i - 8], -128, 127))
        EACH(102, 16, r.u8[i] = (u8)CLAMP(i < 8 ? a.i16[i] : b.i16[i - 8], 0, 255))
        SHIFTS(107, i8, u8, u8, 16, 8)
        CASE(110, r.u8 = a.u8 + b.u8)
        EACH(111, 16, r.i8[i] = (i8)CLAMP(a.i8[i] + b.i8[i], -128, 127))
        EACH(112, 16, r.u8[i] = (u8)MIN(a.u8[i] + b.u8[i], 255))
        CASE(113, r.u8 = a.u8 - b.u8)
        EACH(114, 16, r.i8[i] = (i8)CLAMP(a.i8[i] - b.i8[i], -128, 127))
        EACH(115, 16, r.u8[i] = (u8)MAX(a.u8[i] - b.u8[i], 0))
        MINMAX(118, i8, u8, 16)
        EACH(123, 16, r.u8[i] = (u8)((a.u8[i] + b.u8[i] + 1) >> 1))
    default:
        break;
    }
    return r;
}

/**
 * Integer operations on lanes of 16 bits.
 * @param sub (u32)
 * @param a (V128)
 * @param b (V128)
 * @param count (u32)
 * @return (V128)
 */
static V128 shorts_op(u32 sub, V128 a, V128 b, u32 count) {
    V128 r = {0};
    switch (sub) {
        COMPARE(45, i16, u16, i16)
        EACH(124, 8, r.i16[i] = (i16)(a.i8[2 * i] + a.i8[2 * i + 1]))
        EACH(125, 8, r.u16[i] = (u16)(a.u8[2 * i] + a.u8[2 * i + 1]))
        EACH(128, 8, r.u16[i] = (u16)(a.i16[i] < 0 ? -a.i16[i] : a.i16[i]))
        CASE(129, r.u16 = -a.u16)
        EACH(130, 8, r.i16[i] = (i16)MIN((a.i16[i] * b.i16[i] + 0x4000) >> 15, 32767))
        EACH(133, 8, r.i16[i] = (i16)CLAMP(i < 4 ? a.i32[i] : b.i32[i - 4], -32768, 32767))
        EACH(134, 8, r.u16[i] = (u16)CLAMP(i < 4 ? a.i32[i] : b.i32[i - 4], 0, 65535))
        EXTEND(135, i16, u16, i8, u8, 8)
        SHIFTS(139, i16, u16, u16, 8, 16)
        CASE(142, r.u16 = a.u16 + b.u16)
        EACH(143, 8, r.i16[i] = (i16)CLAMP(a.i16[i] + b.i16[i], -32768, 32767))
        EACH(144, 8, r.u16[i] = (u16)MIN(a.u16[i] + b.u16[i], 65535))
        CASE(145, r.u16 = a.u16 - b.u16)
        EACH(146, 8, r.i16[i] = (i16)CLAMP(a.i16[i] - b.i16[i], -32768, 32767))
        EACH(147, 8, r.u16[i] = (u16)MAX(a.u16[i] - b.u16[i], 0))
        CASE(149, r.u16 = a.u16 * b.u16)
        MINMAX(150, i16, u16, 8)
        EACH(155, 8, r.u16[i] = (u16)((a.u16[i] + b.u16[i] + 1) >> 1))
        EXTMUL(156, i16, u16, i16, u16, i8, u8, 8)
    default:
        break;
    }
    return r;
}

/**
 * Integer operations on lanes of 32 bits.
 * @param sub (u32)
 * @param a (V128)
 * @param b (V128)
 * @param count (u32)
 * @return (V128)
 */
static V128 words_op(u32 sub, V128 a, V128 b, u32 count) {
    V128 r = {0};
    switch (sub) {
        COMPARE(55, i32, u32, i32)
        EACH(126, 4, r.i32[i] = a.i16[2 * i] + a.i16[2 * i + 1])
        EACH(127, 4, r.u32[i] = (u32)a.u16[2 * i] + a.u16[2 * i + 1])
        EACH(160, 4, r.u32[i] = a.i32[i] < 0 ? -a.u32[i] : a.u32[i])
        CASE(161, r.u32 = -a.u32)
        EXTEND(167, i32, u32, i16, u16, 4)
        SHIFTS(171, i32, u32, u32, 4, 32)
        CASE(174, r.u32 = a.u32 + b.u32)
        CASE(177, r.u32 = a.u32 - b.u32)
        CASE(181, r.u32 = a.u32 * b.u32)
        MINMAX(182, i32, u32, 4)
        EACH(186, 4,
             r.u32[i] =
                 (u32)(a.i16[2 * i] * b.i16[2 * i]) + (u32)(a.i16[2 * i + 1] * b.i16[2 * i + 1]))
        EXTMUL(188, i32, u32, i32, u32, i16, u16, 4)
        EACH(248, 4, r.i32[i] = (i32)trunc_sat(a.f32[i], INT32_MIN, INT32_MAX))
        EACH(249, 4, r.u32[i] = (u32)trunc_sat(a.f32[i], 0, UINT32_MAX))
        EACH(252, 2, r.i32[i] = (i32)trunc_sat(a.f64[i], INT32_MIN, INT32_MAX))
        EACH(253, 2, r.u32[i] = (u32)trunc_sat(a.f64[i], 0, UINT32_MAX))
    default:
        break;
    }
    return r;
}

/**
 * Integer operations on lanes of 64 bits.
 * @param sub (u32)
 * @param a (V128)
 * @param b (V128)
 * @param count (u32)
 * @return (V128)
 */
static V128 longs_op(u32 sub, V128 a, V128 b, u32 count) {
    V128 r = {0};
    switch (sub) {
        EACH(192, 2, r.u64[i] = a.i64[i] < 0 ? -a.u64[i] : a.u64[i])
        CASE(193, r.u64 = -a.u64)
        EXTEND(199, i64, u64, i32, u32, 2)
        SHIFTS(203, i64, u64, u64, 2, 64)
        CASE(206, r.u64 = a.u64 + b.u64)
        CASE(209, r.u64 = a.u64 - b.u64)
        CASE(213, r.u64 = a.u64 * b.u64)
        CASE(214, r.i64 = a.i64 == b.i64)
        CASE(215, r.i64 = a.i64 != b.i64)
        CASE(216, r.i64 = a.i64 < b.i64)
        CASE(217, r.i64 = a.i64 > b.i64)
        CASE(218, r.i64 = a.i64 <= b.i64)
        CASE(219, r.i64 = a.i64 >= b.i64)
        EXTMUL(220, i64, u64, i64, u64, i32, u32, 2)
    default:
        break;
    }
    return r;
}

/**
 * Operations with floating-point results or operands.
 * @param sub (u32)
 * @param a (V128)
 * @param b (V128)
 * @return (V128)
 */
static V128 floats_op(u32 sub, V128 a, V128 b) {
    V128 r = {0};
    switch (sub) {
        FCOMPARE(65, f32, i32)
        FCOMPARE(71, f64, i64)
        EACH(94, 2, r.f32[i] = (f32)a.f64[i])
        EACH(95, 2, r.f64[i] = a.f32[i])
        EACH(103, 4, r.f32[i] = __builtin_ceilf(a.f32[i]))
        EACH(104, 4, r.f32[i] = __builtin_floorf(a.f32[i]))
        EACH(105, 4, r.f32[i] = __builtin_truncf(a.f32[i]))
        EACH(106, 4, r.f32[i] = __builtin_rintf(a.f32[i]))
        EACH(116, 2, r.f64[i] = __builtin_ceil(a.f64[i]))
        EACH(117, 2, r.f64[i] = __builtin_floor(a.f64[i]))
        EACH(122, 2, r.f64[i] = __builtin_trunc(a.f64[i]))
        EACH(148, 2, r.f64[i] = __builtin_rint(a.f64[i]))
        FLOAT_OPS(224, f32, u32, f32, 4, 0x80000000u, __builtin_sqrtf, wasm_f32_min, wasm_f32_max)
        FLOAT_OPS(236, f64, u64, f64, 2, 1ull << 63, __builtin_sqrt, wasm_f64_min, wasm_f64_max)
        EACH(250, 4, r.f32[i] = (f32)a.i32[i])
        EACH(251, 4, r.f32[i] = (f32)a.u32[i])
        EACH(254, 2, r.f64[i] = a.i32[i])
        EACH(255, 2, r.f64[i] = a.u32[i])
    default:
        break;
    }
    return r;
}

static const char g_group[] = ".............bb......nnmnnmnmnmn"
                              "mnmbbbbbbbbbbsssssssssswwwwwwwww"
                              "wffffffffffffbbbbbbn..........ff"
                              "bbbnnbbffffbbbbbbbbbffbbbbfbssww"
                              "sssnnsssssssssssssssfsssss.sssss"
                              "ww.nn..wwwwwwww..w...wwwwww.wwww"
                              "ll.nn..llllllll..l...lllllllllll"
                              "ff.fffffffffff.fffffffffwwffwwff";
_Static_assert(sizeof g_group == 257, "one letter for each instruction");

/**
 * Run a vector instruction other than loads and stores: operands from s on, the result replaces
 * them.
 * @param sub (u32)
 * @param s (WSlot*)
 * @param lane (u32)
 * @return (void)
 */
void wasm_simd(u32 sub, WSlot* s, u32 lane) {
    V128 v[3], r;
    if (sub >= 15 && sub <= 20) {
        from_number(sub, &r, s[0], 0);
        memcpy(s, &r, sizeof r);
        return;
    }
    memcpy(&v[0], s, sizeof v[0]);
    switch (g_group[sub]) {
    case 'n':
        to_number(sub, &v[0], s, lane);
        return;
    case 'm':
        from_number(sub, &v[0], s[2], lane);
        memcpy(s, &v[0], sizeof r);
        return;
    default:
        break;
    }
    u32 count = s[2].w;
    memcpy(&v[1], s + 2, sizeof v[1]);
    switch (g_group[sub]) {
    case 'b':
        if (sub == 82 || sub == 13)
            memcpy(&v[2], s + 4, sizeof v[2]);
        else
            v[2] = (V128){0};
        r = bytes_op(sub, v[0], v[1], v[2], count);
        break;
    case 's':
        r = shorts_op(sub, v[0], v[1], count);
        break;
    case 'w':
        r = words_op(sub, v[0], v[1], count);
        break;
    case 'l':
        r = longs_op(sub, v[0], v[1], count);
        break;
    default:
        r = floats_op(sub, v[0], v[1]);
        break;
    }
    memcpy(s, &r, sizeof r);
}

/**
 * The number of bytes a vector load or store touches.
 * @param sub (u32)
 * @return (u32)
 */
u32 wasm_simd_bytes(u32 sub) {
    static const u8 lanes[] = {1, 2, 4, 8, 1, 2, 4, 8, 4, 8};
    if (sub >= 84)
        return lanes[sub - 84];
    if (sub >= 7 && sub <= 10)
        return 1u << (sub - 7);
    return sub == 0 || sub == 11 ? 16 : 8;
}

/**
 * Run a vector load or store at p, which is in bounds. s: the address, for stores and lane loads
 * the vector behind it; a loaded vector replaces them.
 * @param sub (u32)
 * @param s (WSlot*)
 * @param p (u8*)
 * @param lane (u32)
 * @return (void)
 */
void wasm_simd_mem(u32 sub, WSlot* s, u8* p, u32 lane) {
    V128 r = {0}, half = {0};
    u32 n = wasm_simd_bytes(sub);
    if (sub == 11 || (sub >= 88 && sub <= 91)) {
        memcpy(p, (const u8*)(s + 1) + (sub == 11 ? 0 : lane * n), n);
        return;
    }
    if (sub >= 84 && sub <= 87) {
        memcpy(&r, s + 1, sizeof r);
        memcpy((u8*)&r + lane * n, p, n);
    } else if (sub >= 7 && sub <= 10) {
        for (u32 i = 0; i < 16; i += n)
            memcpy((u8*)&r + i, p, n);
    } else if (sub >= 1 && sub <= 6) {
        static const u8 widen[] = {135, 137, 167, 169, 199, 201};
        memcpy(&half, p, n);
        r = sub < 3   ? shorts_op(widen[sub - 1], half, half, 0)
            : sub < 5 ? words_op(widen[sub - 1], half, half, 0)
                      : longs_op(widen[sub - 1], half, half, 0);
    } else {
        memcpy(&r, p, n);
    }
    memcpy(s, &r, sizeof r);
}
