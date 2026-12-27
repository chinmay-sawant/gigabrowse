#ifndef WASM_ASM_H
#define WASM_ASM_H
#include "jit_asm.h"

/**
 * An instruction with a destination and two sources.
 * @param a (Asm*)
 * @param bits (u32)
 * @param d (u32)
 * @param n (u32)
 * @param m (u32)
 * @return (void)
 */
static inline void a_dnm(Asm* a, u32 bits, u32 d, u32 n, u32 m) {
    ins(a, bits | m << 16 | n << 5 | d);
}

/**
 * An instruction with a destination and one source.
 * @param a (Asm*)
 * @param bits (u32)
 * @param d (u32)
 * @param n (u32)
 * @return (void)
 */
static inline void a_dn(Asm* a, u32 bits, u32 d, u32 n) { ins(a, bits | n << 5 | d); }

enum {
    A_UDIV    = 0x1AC00800,
    A_RORV    = 0x1AC02C00,
    A_CLZ     = 0x5AC01000,
    A_RBIT    = 0x5AC00000,
    A_FMOV_WS = 0x1E270000,
    A_FMOV_SW = 0x1E260000,
    A_FMOV_XD = 0x9E670000,
    A_FMOV_DX = 0x9E660000,
    A_FMOV_D  = 0x1E604000,
    A_MOV_V   = 0x4EA01C00,
    A_BIT     = 0x6EA01C00,
    A_BSL     = 0x6E601C00,
    A_CNT_8B  = 0x0E205800,
    A_ADDV_8B = 0x0E31B800,
    A_LDR_Q   = 0x3DC00000,
    A_STR_Q   = 0x3D800000,
    A_STP_Q   = 0xAD000000,
    A_LDP_Q   = 0xAD400000,
    A_MOVI0   = 0x6F00E400
};

/**
 * Copy a whole vector register; nothing when they are the same.
 * @param a (Asm*)
 * @param d (u32)
 * @param n (u32)
 * @return (void)
 */
static inline void a_movv(Asm* a, u32 d, u32 n) {
    if (d != n)
        a_dnm(a, A_MOV_V, d, n, n);
}

/**
 * The bits field of a shift by a constant or an extension: d = bits immr to imms of n.
 * @param a (Asm*)
 * @param x (u32)
 * @param sign (bool)
 * @param d (u32)
 * @param n (u32)
 * @param immr (u32)
 * @param imms (u32)
 * @return (void)
 */
static inline void a_bfm(Asm* a, u32 x, bool sign, u32 d, u32 n, u32 immr, u32 imms) {
    ins(a, (sign ? 0x13000000u : 0x53000000u) | x << 31 | x << 22 | immr << 16 | imms << 10 |
               n << 5 | d);
}

/**
 * d = n rotated right by s.
 * @param a (Asm*)
 * @param x (u32)
 * @param d (u32)
 * @param n (u32)
 * @param s (u32)
 * @return (void)
 */
static inline void a_rori(Asm* a, u32 x, u32 d, u32 n, u32 s) {
    ins(a, 0x13800000 | x << 31 | x << 22 | n << 16 | s << 10 | n << 5 | d);
}

/**
 * The bits of a 64-bit mask in the instructions that hold one: a run of ones, rotated, in every
 * element of 2 to 64 bits.
 * @param v (u64)
 * @return (u32) 0 when v has another form
 */
static inline u32 mask_bits64(u64 v) {
    u32 lo = (u32)v;
    if (lo == (u32)(v >> 32)) {
        u32 half = mask_bits(lo);
        return half ? 0x80000000 | half : 0;
    }
    u64 run = v & 1 ? ~v : v;
    if (!v || !~v)
        return 0;
    u32 zeros = (u32)__builtin_ctzll(run), n = (u32)__builtin_popcountll(run);
    u64 ones = n == 64 ? ~0ull : (1ull << n) - 1;
    if (run >> zeros != ones)
        return 0;
    u32 count = v & 1 ? 64 - n : n, first = v & 1 ? zeros + n : zeros;
    return 0x92400000 | ((64 - first) & 63) << 16 | (count - 1) << 10;
}

/**
 * d = 1 when the condition holds, or 0.
 * @param a (Asm*)
 * @param d (u32)
 * @param c (Cond)
 * @return (void)
 */
static inline void a_cset(Asm* a, u32 d, Cond c) { ins(a, 0x1A9F07E0 | ((u32)c ^ 1) << 12 | d); }

/**
 * All bits of d are the condition.
 * @param a (Asm*)
 * @param d (u32)
 * @param c (Cond)
 * @return (void)
 */
static inline void a_csetm(Asm* a, u32 d, Cond c) { ins(a, 0xDA9F03E0 | ((u32)c ^ 1) << 12 | d); }

/**
 * t and [n + m]: the bits say what is loaded or stored.
 * @param a (Asm*)
 * @param bits (u32)
 * @param t (u32)
 * @param n (u32)
 * @param m (u32)
 * @return (void)
 */
static inline void a_mem_reg(Asm* a, u32 bits, u32 t, u32 n, u32 m) {
    ins(a, bits | 0x00206800 | m << 16 | n << 5 | t);
}

/**
 * t and [n + off], if one instruction can hold off. bits: of the form with a scaled offset without
 * 0x01000000, which the form with a signed one of 9 bits lacks.
 * @param a (Asm*)
 * @param bits (u32)
 * @param t (u32)
 * @param n (u32)
 * @param off (i64)
 * @param size (u32) log2 of the bytes
 * @return (bool) false: nothing was emitted
 */
static inline bool a_mem_imm(Asm* a, u32 bits, u32 t, u32 n, i64 off, u32 size) {
    if (off >= 0 && !(off & ((1 << size) - 1)) && off >> size < 4096)
        ins(a, bits | 0x01000000 | (u32)(off >> size) << 10 | n << 5 | t);
    else if (off >= -256 && off < 256)
        ins(a, bits | ((u32)off & 511) << 12 | n << 5 | t);
    else
        return false;
    return true;
}
#endif
