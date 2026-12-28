#ifndef SIMD_H
#define SIMD_H
#include "base.h"
#if defined(SIMD_PLAIN)
#elif defined(__ARM_NEON) && defined(__aarch64__)
#include <arm_neon.h>
#define SIMD_NEON 1
#elif defined(__SSSE3__)
#include <tmmintrin.h>
#define SIMD_SSE 1
#endif

typedef u8 U8x16 __attribute__((vector_size(16)));
typedef i8 I8x16 __attribute__((vector_size(16)));
typedef u16 U16x8 __attribute__((vector_size(16)));
typedef i16 I16x8 __attribute__((vector_size(16)));
typedef u32 U32x4 __attribute__((vector_size(16)));
typedef i32 I32x4 __attribute__((vector_size(16)));
typedef u64 U64x2 __attribute__((vector_size(16)));
typedef f32 F32x4 __attribute__((vector_size(16)));
typedef u8 U8x8 __attribute__((vector_size(8)));
typedef u16 U16x4 __attribute__((vector_size(8)));

/**
 * Load 16 bytes from any address.
 * @param p (const void*)
 * @return (U8x16)
 */
static inline U8x16 simd_load(const void* p) {
    U8x16 v;
    memcpy(&v, p, 16);
    return v;
}

/**
 * Store 16 bytes at any address.
 * @param p (void*)
 * @param v (U8x16)
 * @return (void)
 */
static inline void simd_store(void* p, U8x16 v) { memcpy(p, &v, 16); }

/**
 * Return a vector with c in all lanes.
 * @param c (u8)
 * @return (U8x16)
 */
static inline U8x16 simd_all(u8 c) { return (U8x16){0} + c; }

/**
 * Mark the lanes that hold c.
 * @param v (U8x16)
 * @param c (u8)
 * @return (U8x16) 255 or 0
 */
static inline U8x16 simd_is(U8x16 v, u8 c) { return (U8x16)(v == simd_all(c)); }

/**
 * Mark the lanes from lo to hi, both included.
 * @param v (U8x16)
 * @param lo (u8)
 * @param hi (u8)
 * @return (U8x16) 255 or 0
 */
static inline U8x16 simd_within(U8x16 v, u8 lo, u8 hi) {
    return (U8x16)(v - simd_all(lo) <= simd_all((u8)(hi - lo)));
}

/**
 * Return the number of the first marked lane, or 16 when none is.
 * @param marks (U8x16) 255 or 0 in each lane
 * @return (unsigned)
 */
static inline unsigned simd_first(U8x16 marks) {
#if SIMD_NEON
    const u64 m = vget_lane_u64(
        vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8((uint8x16_t)marks), 4)), 0);
    return m ? (unsigned)__builtin_ctzll(m) >> 2 : 16;
#elif SIMD_SSE
    return (unsigned)__builtin_ctz((unsigned)_mm_movemask_epi8((__m128i)marks) | 1u << 16);
#else
    unsigned i = 0;
    while (i < 16 && !marks[i])
        i++;
    return i;
#endif
}

/**
 * Tell whether any bit is set.
 * @param v (U8x16)
 * @return (bool)
 */
static inline bool simd_any(U8x16 v) {
#if SIMD_NEON
    return vmaxvq_u32(vreinterpretq_u32_u8((uint8x16_t)v)) != 0;
#else
    const U64x2 w = (U64x2)v;
    return (w[0] | w[1]) != 0;
#endif
}

/**
 * Look 16 numbers up in a table of 16 bytes.
 * @param table (U8x16)
 * @param at (U8x16) each below 16
 * @return (U8x16)
 */
static inline U8x16 simd_lookup(U8x16 table, U8x16 at) {
#if SIMD_NEON
    return (U8x16)vqtbl1q_u8((uint8x16_t)table, (uint8x16_t)at);
#elif SIMD_SSE
    return (U8x16)_mm_shuffle_epi8((__m128i)table, (__m128i)at);
#else
    U8x16 out;
    for (int i = 0; i < 16; i++)
        out[i] = table[at[i] & 15];
    return out;
#endif
}

/**
 * Turn ASCII capitals into small letters; other bytes stay.
 * @param v (U8x16)
 * @return (U8x16)
 */
static inline U8x16 simd_lower(U8x16 v) { return v | (simd_within(v, 'A', 'Z') & simd_all(32)); }

/**
 * Widen the first 8 bytes to 16 bits each.
 * @param v (U8x16)
 * @return (U16x8)
 */
static inline U16x8 simd_wide_low(U8x16 v) {
    return __builtin_convertvector(__builtin_shufflevector(v, v, 0, 1, 2, 3, 4, 5, 6, 7), U16x8);
}

/**
 * Widen the last 8 bytes to 16 bits each.
 * @param v (U8x16)
 * @return (U16x8)
 */
static inline U16x8 simd_wide_high(U8x16 v) {
    return __builtin_convertvector(__builtin_shufflevector(v, v, 8, 9, 10, 11, 12, 13, 14, 15),
                                   U16x8);
}

/**
 * Multiply by k and keep the upper half of each product.
 * @param v (U16x8)
 * @param k (u16)
 * @return (U16x8) v * k >> 16
 */
static inline U16x8 simd_mul_high(U16x8 v, u16 k) {
#if SIMD_SSE
    return (U16x8)_mm_mulhi_epu16((__m128i)v, _mm_set1_epi16((i16)k));
#else
    typedef u32 U32x8 __attribute__((vector_size(32)));
    return __builtin_convertvector((__builtin_convertvector(v, U32x8) * k) >> 16, U16x8);
#endif
}

/**
 * Subtract, but not below 0.
 * @param a (U16x8)
 * @param b (U16x8)
 * @return (U16x8)
 */
static inline U16x8 simd_minus(U16x8 a, U16x8 b) { return (a - b) & (U16x8)(a > b); }

/**
 * Put 16 numbers side by side as bytes, those above 255 as 255.
 * @param a (U16x8) the first eight, each below 32768
 * @param b (U16x8)
 * @return (U8x16)
 */
static inline U8x16 simd_narrow_most(U16x8 a, U16x8 b) {
#if SIMD_NEON
    return (U8x16)vqmovn_high_u16(vqmovn_u16((uint16x8_t)a), (uint16x8_t)b);
#elif SIMD_SSE
    return (U8x16)_mm_packus_epi16((__m128i)a, (__m128i)b);
#else
    U8x16 out;
    for (int i = 0; i < 8; i++) {
        out[i]     = (u8)MIN(a[i], 255);
        out[i + 8] = (u8)MIN(b[i], 255);
    }
    return out;
#endif
}

/**
 * Multiply signed numbers by k and keep the upper half of each product, rounded down.
 * @param v (I16x8)
 * @param k (i16)
 * @return (I16x8) v * k >> 16
 */
static inline I16x8 simd_mul_high_signed(I16x8 v, i16 k) {
#if SIMD_SSE
    return (I16x8)_mm_mulhi_epi16((__m128i)v, _mm_set1_epi16(k));
#else
    typedef i32 I32x8 __attribute__((vector_size(32)));
    return __builtin_convertvector((__builtin_convertvector(v, I32x8) * k) >> 16, I16x8);
#endif
}

/**
 * Put 16 signed numbers side by side as bytes, those below 0 as 0 and those above 255 as 255.
 * @param a (I16x8) the first eight
 * @param b (I16x8)
 * @return (U8x16)
 */
static inline U8x16 simd_narrow_clamp(I16x8 a, I16x8 b) {
#if SIMD_NEON
    return (U8x16)vqmovun_high_s16(vqmovun_s16((int16x8_t)a), (int16x8_t)b);
#elif SIMD_SSE
    return (U8x16)_mm_packus_epi16((__m128i)a, (__m128i)b);
#else
    U8x16 out;
    for (int i = 0; i < 8; i++) {
        out[i]     = (u8)CLAMP(a[i], 0, 255);
        out[i + 8] = (u8)CLAMP(b[i], 0, 255);
    }
    return out;
#endif
}

/**
 * Store 16 opaque pixels, blue in the lowest byte of each.
 * @param px (u32*)
 * @param r (U8x16)
 * @param g (U8x16)
 * @param b (U8x16)
 * @return (void)
 */
static inline void simd_store_rgb(u32* px, U8x16 r, U8x16 g, U8x16 b) {
#if SIMD_NEON
    const uint8x16x4_t v = {{(uint8x16_t)b, (uint8x16_t)g, (uint8x16_t)r, vdupq_n_u8(255)}};
    vst4q_u8((u8*)px, v);
#else
#define SIMD_ZIP_LOW 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23
#define SIMD_ZIP_HIGH 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31
    const U8x16 full = simd_all(255);
    const U16x8 bg[] = {(U16x8)__builtin_shufflevector(b, g, SIMD_ZIP_LOW),
                        (U16x8)__builtin_shufflevector(b, g, SIMD_ZIP_HIGH)},
                ra[] = {(U16x8)__builtin_shufflevector(r, full, SIMD_ZIP_LOW),
                        (U16x8)__builtin_shufflevector(r, full, SIMD_ZIP_HIGH)};
    for (int i = 0; i < 2; i++) {
        simd_store(px + i * 8,
                   (U8x16)__builtin_shufflevector(bg[i], ra[i], 0, 8, 1, 9, 2, 10, 3, 11));
        simd_store(px + i * 8 + 4,
                   (U8x16)__builtin_shufflevector(bg[i], ra[i], 4, 12, 5, 13, 6, 14, 7, 15));
    }
#undef SIMD_ZIP_LOW
#undef SIMD_ZIP_HIGH
#endif
}

/**
 * Put the low bytes of 16 numbers of 16 bits side by side.
 * @param a (U16x8) the first eight
 * @param b (U16x8)
 * @return (U8x16)
 */
static inline U8x16 simd_narrow(U16x8 a, U16x8 b) {
    return __builtin_shufflevector((U8x16)a, (U8x16)b, 0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22,
                                   24, 26, 28, 30);
}
#endif
