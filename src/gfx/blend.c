#include "internal.h"

/**
 * Convert a colour to a premultiplied BGRA8 pixel, its alpha scaled by alpha and clamped.
 * @param c (Color)
 * @param alpha (f32)
 * @return (u32)
 */
u32 color_premul(Color c, f32 alpha) {
    f64 a = clampd((f64)c.a * alpha, 0, 1);
    u32 A = (u32)(a * 255 + 0.5), r = (u32)(clampd(c.r, 0, 1) * a * 255 + 0.5),
        g = (u32)(clampd(c.g, 0, 1) * a * 255 + 0.5), b = (u32)(clampd(c.b, 0, 1) * a * 255 + 0.5);
    return A << 24 | r << 16 | g << 8 | b;
}

/**
 * Composite the premultiplied pixel s source-over onto n pixels; portable reference.
 * @param d (u32*)
 * @param n (int)
 * @param s (u32)
 * @return (void)
 */
void solid_over_c(u32* d, int n, u32 s) {
    for (int i = 0; i < n; i++)
        d[i] = px_over(d[i], s);
}

/**
 * Composite s source-over onto n pixels, scaled by the coverage bytes m; portable reference.
 * @param d (u32*)
 * @param n (int)
 * @param s (u32)
 * @param m (const u8*)
 * @return (void)
 */
void solid_over_mask_c(u32* d, int n, u32 s, const u8* m) {
    for (int i = 0; i < n; i++)
        if (m[i])
            d[i] = px_over(d[i], px_scale(s, m[i]));
}

/**
 * Composite n premultiplied pixels of s source-over onto d; portable reference.
 * @param d (u32*)
 * @param s (const u32*)
 * @param n (int)
 * @return (void)
 */
void span_over_c(u32* d, const u32* s, int n) {
    for (int i = 0; i < n; i++)
        d[i] = px_over(d[i], s[i]);
}

/**
 * Composite n pixels of s, scaled by the coverage bytes m, source-over onto d; portable.
 * @param d (u32*)
 * @param s (const u32*)
 * @param n (int)
 * @param m (const u8*)
 * @return (void)
 */
void span_over_mask_c(u32* d, const u32* s, int n, const u8* m) {
    for (int i = 0; i < n; i++)
        if (m[i])
            d[i] = px_over(d[i], px_scale(s[i], m[i]));
}

/**
 * Store n pixels of s, every channel scaled by a / 255, in o; portable reference.
 * @param o (u32*)
 * @param s (const u32*)
 * @param n (int)
 * @param a (int)
 * @return (void)
 */
void span_scale_c(u32* o, const u32* s, int n, int a) {
    for (int i = 0; i < n; i++)
        o[i] = px_scale(s[i], (u32)a);
}

/**
 * Store the products of two coverage rows in o, which may be one of them; portable reference.
 * @param o (u8*)
 * @param a (const u8*)
 * @param b (const u8*)
 * @param n (int)
 * @return (void)
 */
void mask_mul_c(u8* o, const u8* a, const u8* b, int n) {
    for (int i = 0; i < n; i++)
        o[i] = (u8)div255((u32)a[i] * b[i]);
}

#ifdef GFX_NEON
/**
 * Divide eight 16-bit products by 255 with rounding, exactly as div255() does.
 * @param v (uint16x8_t)
 * @return (uint8x8_t)
 */
static inline uint8x8_t d255(uint16x8_t v) { return vraddhn_u16(v, vrshrq_n_u16(v, 8)); }

/**
 * Multiply 16 bytes by 16 bytes, each product divided by 255 with rounding.
 * @param v (uint8x16_t)
 * @param a (uint8x16_t)
 * @return (uint8x16_t)
 */
static inline uint8x16_t scale16(uint8x16_t v, uint8x16_t a) {
    return vcombine_u8(d255(vmull_u8(vget_low_u8(v), vget_low_u8(a))), d255(vmull_high_u8(v, a)));
}

static const u8 ALPHA_IDX[16] = {3, 3, 3, 3, 7, 7, 7, 7, 11, 11, 11, 11, 15, 15, 15, 15};

/**
 * Composite four premultiplied pixels s source-over onto d.
 * @param d (uint8x16_t)
 * @param s (uint8x16_t)
 * @return (uint8x16_t)
 */
static inline uint8x16_t over16(uint8x16_t d, uint8x16_t s) {
    return vqaddq_u8(s, scale16(d, vmvnq_u8(vqtbl1q_u8(s, vld1q_u8(ALPHA_IDX)))));
}

/**
 * One coverage byte per pixel, spread over its four channels.
 * @param m (const u8*)
 * @return (uint8x16_t)
 */
static inline uint8x16_t spread4(const u8* m) {
    u32 v;
    memcpy(&v, m, 4);
    static const u8 idx[16] = {0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3};
    return vqtbl1q_u8(vreinterpretq_u8_u32(vdupq_n_u32(v)), vld1q_u8(idx));
}

/**
 * Composite the premultiplied pixel s source-over onto n pixels.
 * @param d (u32*)
 * @param n (int)
 * @param s (u32)
 * @return (void)
 */
void solid_over(u32* d, int n, u32 s) {
    uint8x16_t vs = vreinterpretq_u8_u32(vdupq_n_u32(s));
    uint8x8_t ia  = vdup_n_u8((u8)(255 - (s >> 24)));
    for (; n >= 8; n -= 8, d += 8) {
        uint8x16x2_t v = vld1q_u8_x2((u8*)d);
        for (int k = 0; k < 2; k++)
            v.val[k] = vqaddq_u8(vs, vcombine_u8(d255(vmull_u8(vget_low_u8(v.val[k]), ia)),
                                                 d255(vmull_u8(vget_high_u8(v.val[k]), ia))));
        vst1q_u8_x2((u8*)d, v);
    }
    solid_over_c(d, n, s);
}

/**
 * Composite s source-over onto n pixels, scaled by the coverage bytes m.
 * @param d (u32*)
 * @param n (int)
 * @param s (u32)
 * @param m (const u8*)
 * @return (void)
 */
void solid_over_mask(u32* d, int n, u32 s, const u8* m) {
    uint8x8_t sb = vdup_n_u8((u8)s), sg = vdup_n_u8((u8)(s >> 8)), sr = vdup_n_u8((u8)(s >> 16)),
              sa = vdup_n_u8((u8)(s >> 24));
    bool opaque  = s >> 24 == 255;
    for (; n >= 8; n -= 8, d += 8, m += 8) {
        u64 q;
        memcpy(&q, m, 8);
        if (!q)
            continue;
        if (q == ~0ull && opaque) {
            vst1q_u32(d, vdupq_n_u32(s));
            vst1q_u32(d + 4, vdupq_n_u32(s));
            continue;
        }
        uint8x8_t c   = vcreate_u8(q);
        uint8x8x4_t v = vld4_u8((u8*)d);
        uint8x8_t a = d255(vmull_u8(sa, c)), ia = vmvn_u8(a);
        v.val[0] = vqadd_u8(d255(vmull_u8(sb, c)), d255(vmull_u8(v.val[0], ia)));
        v.val[1] = vqadd_u8(d255(vmull_u8(sg, c)), d255(vmull_u8(v.val[1], ia)));
        v.val[2] = vqadd_u8(d255(vmull_u8(sr, c)), d255(vmull_u8(v.val[2], ia)));
        v.val[3] = vqadd_u8(a, d255(vmull_u8(v.val[3], ia)));
        vst4_u8((u8*)d, v);
    }
    solid_over_mask_c(d, n, s, m);
}

/**
 * Composite n premultiplied pixels of s source-over onto d.
 * @param d (u32*)
 * @param s (const u32*)
 * @param n (int)
 * @return (void)
 */
void span_over(u32* d, const u32* s, int n) {
    for (; n >= 4; n -= 4, d += 4, s += 4) {
        uint32x4_t p = vld1q_u32(s);
        u32 lo = vminvq_u32(p), hi = vmaxvq_u32(p);
        if (lo >= 0xFF000000u) {
            vst1q_u32(d, p);
            continue;
        }
        if (!hi)
            continue;
        vst1q_u8((u8*)d, over16(vld1q_u8((u8*)d), vreinterpretq_u8_u32(p)));
    }
    span_over_c(d, s, n);
}

/**
 * Composite n pixels of s, scaled by the coverage bytes m, source-over onto d.
 * @param d (u32*)
 * @param s (const u32*)
 * @param n (int)
 * @param m (const u8*)
 * @return (void)
 */
void span_over_mask(u32* d, const u32* s, int n, const u8* m) {
    for (; n >= 4; n -= 4, d += 4, s += 4, m += 4) {
        u32 q;
        memcpy(&q, m, 4);
        if (!q)
            continue;
        uint8x16_t p = vld1q_u8((const u8*)s);
        if (q != ~0u)
            p = scale16(p, spread4(m));
        vst1q_u8((u8*)d, over16(vld1q_u8((u8*)d), p));
    }
    span_over_mask_c(d, s, n, m);
}

/**
 * Store n pixels of s, every channel scaled by a / 255, in o, which may be s.
 * @param o (u32*)
 * @param s (const u32*)
 * @param n (int)
 * @param a (int)
 * @return (void)
 */
void span_scale(u32* o, const u32* s, int n, int a) {
    uint8x16_t va = vdupq_n_u8((u8)a);
    for (; n >= 4; n -= 4, o += 4, s += 4)
        vst1q_u8((u8*)o, scale16(vld1q_u8((const u8*)s), va));
    span_scale_c(o, s, n, a);
}

/**
 * Store the products of two coverage rows in o, which may be one of them.
 * @param o (u8*)
 * @param a (const u8*)
 * @param b (const u8*)
 * @param n (int)
 * @return (void)
 */
void mask_mul(u8* o, const u8* a, const u8* b, int n) {
    for (; n >= 16; n -= 16, o += 16, a += 16, b += 16)
        vst1q_u8(o, scale16(vld1q_u8(a), vld1q_u8(b)));
    mask_mul_c(o, a, b, n);
}
#else
typedef u8 u8x16 __attribute__((vector_size(16)));
typedef u16 u16x16 __attribute__((vector_size(32)));

/**
 * Load 16 bytes from any address.
 * @param p (const void*)
 * @return (u8x16)
 */
static inline u8x16 load16(const void* p) {
    u8x16 v;
    memcpy(&v, p, 16);
    return v;
}

/**
 * Spread a coverage byte for each of four pixels over its four channels.
 * @param m (const u8*)
 * @return (u8x16)
 */
static inline u8x16 spread4(const u8* m) {
    typedef u8 u8x4 __attribute__((vector_size(4)));
    u8x4 v;
    memcpy(&v, m, 4);
    return __builtin_shufflevector(v, v, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3);
}

/**
 * Multiply 16 bytes by 16 bytes, each product divided by 255 as div255() does.
 * @param v (u8x16)
 * @param a (u8x16)
 * @return (u8x16)
 */
static inline u8x16 scale16(u8x16 v, u8x16 a) {
    u16x16 p = __builtin_convertvector(v, u16x16) * __builtin_convertvector(a, u16x16) + 128;
    return __builtin_convertvector((p + (p >> 8)) >> 8, u8x16);
}

/**
 * Composite four premultiplied pixels s source-over onto those at d.
 * @param d (u32*)
 * @param s (u8x16)
 * @return (void)
 */
static inline void over16(u32* d, u8x16 s) {
    u8x16 a = __builtin_shufflevector(s, s, 3, 3, 3, 3, 7, 7, 7, 7, 11, 11, 11, 11, 15, 15, 15, 15);
    s       = __builtin_elementwise_add_sat(s, scale16(load16(d), ~a));
    memcpy(d, &s, 16);
}

/**
 * Composite the premultiplied pixel s source-over onto n pixels.
 * @param d (u32*)
 * @param n (int)
 * @param s (u32)
 * @return (void)
 */
void solid_over(u32* d, int n, u32 s) {
    u8x16 v = load16((u32[4]){s, s, s, s});
    for (; n >= 4; n -= 4, d += 4)
        over16(d, v);
    solid_over_c(d, n, s);
}

/**
 * Composite s source-over onto n pixels, scaled by the coverage bytes m.
 * @param d (u32*)
 * @param n (int)
 * @param s (u32)
 * @param m (const u8*)
 * @return (void)
 */
void solid_over_mask(u32* d, int n, u32 s, const u8* m) {
    u8x16 v     = load16((u32[4]){s, s, s, s});
    bool opaque = s >> 24 == 255;
    for (; n >= 4; n -= 4, d += 4, m += 4) {
        u32 q;
        memcpy(&q, m, 4);
        if (q == ~0u && opaque)
            memcpy(d, &v, 16);
        else if (q)
            over16(d, scale16(v, spread4(m)));
    }
    solid_over_mask_c(d, n, s, m);
}

/**
 * Composite n premultiplied pixels of s source-over onto d.
 * @param d (u32*)
 * @param s (const u32*)
 * @param n (int)
 * @return (void)
 */
void span_over(u32* d, const u32* s, int n) {
    for (; n >= 4; n -= 4, d += 4, s += 4) {
        if ((s[0] & s[1] & s[2] & s[3]) >> 24 == 255)
            memcpy(d, s, 16);
        else if (s[0] | s[1] | s[2] | s[3])
            over16(d, load16(s));
    }
    span_over_c(d, s, n);
}

/**
 * Composite n pixels of s, scaled by the coverage bytes m, source-over onto d.
 * @param d (u32*)
 * @param s (const u32*)
 * @param n (int)
 * @param m (const u8*)
 * @return (void)
 */
void span_over_mask(u32* d, const u32* s, int n, const u8* m) {
    for (; n >= 4; n -= 4, d += 4, s += 4, m += 4) {
        u32 q;
        memcpy(&q, m, 4);
        if (q)
            over16(d, q == ~0u ? load16(s) : scale16(load16(s), spread4(m)));
    }
    span_over_mask_c(d, s, n, m);
}

/**
 * Store n pixels of s, every channel scaled by a / 255, in o, which may be s.
 * @param o (u32*)
 * @param s (const u32*)
 * @param n (int)
 * @param a (int)
 * @return (void)
 */
void span_scale(u32* o, const u32* s, int n, int a) {
    for (; n >= 4; n -= 4, o += 4, s += 4) {
        u8x16 v = scale16(load16(s), (u8x16){0} + (u8)a);
        memcpy(o, &v, 16);
    }
    span_scale_c(o, s, n, a);
}

/**
 * Store the products of two coverage rows in o, which may be one of them.
 * @param o (u8*)
 * @param a (const u8*)
 * @param b (const u8*)
 * @param n (int)
 * @return (void)
 */
void mask_mul(u8* o, const u8* a, const u8* b, int n) {
    for (; n >= 16; n -= 16, o += 16, a += 16, b += 16) {
        u8x16 v = scale16(load16(a), load16(b));
        memcpy(o, &v, 16);
    }
    mask_mul_c(o, a, b, n);
}
#endif

/**
 * Convert one float pixel to BGRA8, clamped to 0..1 and rounded.
 * @param v (f4)
 * @return (u32)
 */
static inline u32 f4_store(f4 v) {
    v    = f4_min(f4_max(v, f4_1(0)), f4_1(1)) * 255.f + 0.5f;
    b4 b = __builtin_convertvector(__builtin_convertvector(v, i4), b4);
    u32 p;
    memcpy(&p, &b, 4);
    return p;
}

/**
 * Unpremultiplied; 0 for transparent.
 * @param v (f4)
 * @return (f4)
 */
static inline f4 f4_unpre(f4 v) { return v[3] > 0 ? f4_min(v / v[3], f4_1(1)) : f4_1(0); }

/**
 * Return the luminosity of a b g r colour (compositing-1, Lum).
 * @param c (f4)
 * @return (f32)
 */
static f32 lum(f4 c) { return 0.3f * c[2] + 0.59f * c[1] + 0.11f * c[0]; }

/**
 * Return the saturation of a b g r colour, its largest less its smallest channel (Sat).
 * @param c (f4)
 * @return (f32)
 */
static f32 sat(f4 c) { return MAX(MAX(c[0], c[1]), c[2]) - MIN(MIN(c[0], c[1]), c[2]); }

/**
 * Give a colour the luminosity l and clip it into gamut (compositing-1, SetLum, ClipColor).
 * @param c (f4)
 * @param l (f32)
 * @return (f4)
 */
static f4 set_lum(f4 c, f32 l) {
    c += l - lum(c);
    f32 y = lum(c), n = MIN(MIN(c[0], c[1]), c[2]), x = MAX(MAX(c[0], c[1]), c[2]);
    if (n < 0)
        c = y + (c - y) * (y / (y - n));
    if (x > 1)
        c = y + (c - y) * ((1 - y) / (x - y));
    return c;
}

/**
 * Give a colour the saturation s with its smallest channel at 0 (compositing-1, SetSat).
 * @param c (f4)
 * @param s (f32)
 * @return (f4)
 */
static f4 set_sat(f4 c, f32 s) {
    f32 n = MIN(MIN(c[0], c[1]), c[2]), x = MAX(MAX(c[0], c[1]), c[2]);
    return x > n ? (c - n) * (s / (x - n)) : f4_1(0);
}

/**
 * B(cb, cs) of the non-multiplicative modes, on unpremultiplied colors.
 * @param m (Blend)
 * @param b (f4)
 * @param s (f4)
 * @return (f4)
 */
static inline f4 mix(Blend m, f4 b, f4 s) {
    switch (m) {
    case BLEND_COLOR_DODGE:
        return f4_sel(b <= 0, f4_1(0),
                      f4_sel(s >= 1, f4_1(1), f4_min(f4_1(1), b / f4_max(1 - s, f4_1(1e-6f)))));
    case BLEND_COLOR_BURN:
        return f4_sel(
            b >= 1, f4_1(1),
            f4_sel(s <= 0, f4_1(0), 1 - f4_min(f4_1(1), (1 - b) / f4_max(s, f4_1(1e-6f)))));
    case BLEND_SOFT_LIGHT: {
        f4 sq = {sqrtf(b[0]), sqrtf(b[1]), sqrtf(b[2]), 0};
        f4 d  = f4_sel(b <= 0.25f, ((16 * b - 12) * b + 4) * b, sq);
        return f4_sel(s <= 0.5f, b - (1 - 2 * s) * b * (1 - b), b + (2 * s - 1) * (d - b));
    }
    case BLEND_HUE:
        return set_lum(set_sat(s, sat(b)), lum(b));
    case BLEND_SATURATION:
        return set_lum(set_sat(b, sat(s)), lum(b));
    case BLEND_COLOR:
        return set_lum(s, lum(b));
    default:
        return set_lum(b, lum(s));
    }
}

/**
 * Blend source pixel s with backdrop d in any mode; both and the result are premultiplied.
 * @param m (Blend)
 * @param d (f4)
 * @param s (f4)
 * @return (f4)
 */
static inline f4 blend1(Blend m, f4 d, f4 s) {
    f32 sa = s[3], da = d[3], ia = 1 - sa, ib = 1 - da;
    switch (m) {
    case BLEND_SRC_OVER:
        return s + d * ia;
    case BLEND_SRC:
        return s;
    case BLEND_CLEAR:
        return f4_1(0);
    case BLEND_DST_OVER:
        return d + s * ib;
    case BLEND_SRC_IN:
        return s * da;
    case BLEND_DST_IN:
        return d * sa;
    case BLEND_SRC_OUT:
        return s * ib;
    case BLEND_DST_OUT:
        return d * ia;
    case BLEND_SRC_ATOP:
        return s * da + d * ia;
    case BLEND_DST_ATOP:
        return d * sa + s * ib;
    case BLEND_XOR:
        return s * ib + d * ia;
    case BLEND_PLUS:
        return s + d;
    default:
        break;
    }
    f4 keep = s * ib + d * ia, r;
    switch (m) {
    case BLEND_MULTIPLY:
        r = keep + s * d;
        break;
    case BLEND_SCREEN:
        r = s + d - s * d;
        break;
    case BLEND_OVERLAY:
        r = keep + f4_sel(2 * d <= da, 2 * s * d, sa * da - 2 * (da - d) * (sa - s));
        break;
    case BLEND_HARD_LIGHT:
        r = keep + f4_sel(2 * s <= sa, 2 * s * d, sa * da - 2 * (da - d) * (sa - s));
        break;
    case BLEND_DARKEN:
        r = keep + f4_min(s * da, d * sa);
        break;
    case BLEND_LIGHTEN:
        r = keep + f4_max(s * da, d * sa);
        break;
    case BLEND_DIFFERENCE:
        r = s + d - 2 * f4_min(s * da, d * sa);
        break;
    case BLEND_EXCLUSION:
        r = s + d - 2 * s * d;
        break;
    default:
        r = keep + sa * da * mix(m, f4_unpre(d), f4_unpre(s));
        break;
    }
    r[3] = sa + da - sa * da;
    return r;
}

// clang-format off
#define MODES(X)                                                                                   \
    X(BLEND_SRC_OVER)                                                                              \
    X(BLEND_SRC)                                                                                   \
    X(BLEND_CLEAR)                                                                                 \
    X(BLEND_DST_OVER)                                                                              \
    X(BLEND_SRC_IN)                                                                                \
    X(BLEND_DST_IN) X(BLEND_SRC_OUT) X(BLEND_DST_OUT) X(BLEND_SRC_ATOP) X(BLEND_DST_ATOP)          \
        X(BLEND_XOR) X(BLEND_PLUS) X(BLEND_MULTIPLY) X(BLEND_SCREEN) X(BLEND_OVERLAY)              \
            X(BLEND_DARKEN) X(BLEND_LIGHTEN) X(BLEND_COLOR_DODGE) X(BLEND_COLOR_BURN)              \
                X(BLEND_HARD_LIGHT) X(BLEND_SOFT_LIGHT) X(BLEND_DIFFERENCE) X(BLEND_EXCLUSION)     \
                    X(BLEND_HUE) X(BLEND_SATURATION) X(BLEND_COLOR) X(BLEND_LUMINOSITY)
// clang-format on

/**
 * Blend n pixels of s onto d in one mode, interpolated by the coverage m times a / 255.
 * @param mode (Blend)
 * @param d (u32*)
 * @param s (const u32*)
 * @param n (int)
 * @param m (const u8*)
 * @param a (int)
 * @return (void)
 */
static inline __attribute__((always_inline)) void run_mode(Blend mode, u32* d, const u32* s, int n,
                                                           const u8* m, int a) {
    for (int i = 0; i < n; i++) {
        int c = m ? (int)div255((u32)m[i] * (u32)a) : a;
        if (!c)
            continue;
        f4 dv = f4_load(d[i]), r = blend1(mode, dv, f4_load(s[i]));
        if (c != 255)
            r = dv + (f4_min(r, f4_1(1)) - dv) * (c * (1 / 255.f));
        d[i] = f4_store(r);
    }
}

#ifdef GFX_NEON
/**
 * Divide sums of products of two bytes by 255, rounded to the nearest byte.
 * @param v (uint16x8_t) 255 * 255 at most
 * @return (uint8x8_t)
 */
static inline uint8x8_t bytes_of(uint16x8_t v) { return vraddhn_u16(v, vrshrq_n_u16(v, 8)); }

/**
 * Blend eight values of one channel, times 255. Sums may wrap on the way: the result fits.
 * @param mode (Blend)
 * @param d (uint8x8_t)
 * @param s (uint8x8_t)
 * @param da (uint8x8_t)
 * @param sa (uint8x8_t)
 * @return (uint16x8_t)
 */
static inline __attribute__((always_inline)) uint16x8_t blend8(Blend mode, uint8x8_t d, uint8x8_t s,
                                                               uint8x8_t da, uint8x8_t sa) {
    const uint16x8_t keep = vmlal_u8(vmull_u8(s, vmvn_u8(da)), d, vmvn_u8(sa)),
                     sum = vmulq_n_u16(vaddl_u8(s, d), 255), x = vmull_u8(s, da),
                     y = vmull_u8(d, sa);
    switch (mode) {
    case BLEND_MULTIPLY:
        return vmlal_u8(keep, s, d);
    case BLEND_SCREEN:
        return vmlsl_u8(sum, s, d);
    case BLEND_DARKEN:
        return vaddq_u16(keep, vminq_u16(x, y));
    case BLEND_LIGHTEN:
        return vaddq_u16(keep, vmaxq_u16(x, y));
    case BLEND_DIFFERENCE:
        return vsubq_u16(sum, vshlq_n_u16(vminq_u16(x, y), 1));
    default:
        return vsubq_u16(sum, vshlq_n_u16(vmull_u8(s, d), 1));
    }
}

/**
 * Blend pixels eight at a time in one of the modes of blend8.
 * @param mode (Blend)
 * @param d (u32*)
 * @param s (const u32*)
 * @param n (int)
 * @return (int) how many were done
 */
static inline __attribute__((always_inline)) int run8(Blend mode, u32* d, const u32* s, int n) {
    int i = 0;
    for (; i + 8 <= n; i += 8) {
        const uint8x8x4_t a = vld4_u8((const u8*)(s + i));
        uint8x8x4_t b       = vld4_u8((const u8*)(d + i));
        const uint8x8_t da  = b.val[3];
        for (int k = 0; k < 3; k++)
            b.val[k] = bytes_of(blend8(mode, b.val[k], a.val[k], da, a.val[3]));
        b.val[3] = bytes_of(blend8(BLEND_SCREEN, da, a.val[3], da, a.val[3]));
        vst4_u8((u8*)(d + i), b);
    }
    return i;
}

/**
 * Blend as many pixels as go eight at a time, in the modes that have a fast way.
 * @param mode (Blend)
 * @param d (u32*)
 * @param s (const u32*)
 * @param n (int)
 * @return (int) how many were done
 */
static int span_fast(Blend mode, u32* d, const u32* s, int n) {
    switch (mode) {
    case BLEND_MULTIPLY:
        return run8(BLEND_MULTIPLY, d, s, n);
    case BLEND_SCREEN:
        return run8(BLEND_SCREEN, d, s, n);
    case BLEND_DARKEN:
        return run8(BLEND_DARKEN, d, s, n);
    case BLEND_LIGHTEN:
        return run8(BLEND_LIGHTEN, d, s, n);
    case BLEND_DIFFERENCE:
        return run8(BLEND_DIFFERENCE, d, s, n);
    case BLEND_EXCLUSION:
        return run8(BLEND_EXCLUSION, d, s, n);
    case BLEND_PLUS: {
        int i = 0;
        for (; i + 4 <= n; i += 4)
            vst1q_u8((u8*)(d + i),
                     vqaddq_u8(vld1q_u8((const u8*)(d + i)), vld1q_u8((const u8*)(s + i))));
        return i;
    }
    default:
        return 0;
    }
}
#else
/**
 * There is no fast way here.
 * @param mode (Blend)
 * @param d (u32*)
 * @param s (const u32*)
 * @param n (int)
 * @return (int) 0
 */
static int span_fast(Blend mode, u32* d, const u32* s, int n) { return 0; }
#endif

/**
 * Blend n pixels of s onto d in any mode, with coverage m (NULL is full) scaled by a / 255.
 * @param mode (Blend)
 * @param d (u32*)
 * @param s (const u32*)
 * @param n (int)
 * @param m (const u8*)
 * @param a (int)
 * @return (void)
 */
void blend_span(Blend mode, u32* d, const u32* s, int n, const u8* m, int a) {
    if (mode == BLEND_SRC_OVER) {
        if (a == 255) {
            if (m)
                span_over_mask(d, s, n, m);
            else
                span_over(d, s, n);
            return;
        }
        u32 t[256];
        for (int i = 0; i < n; i += 256) {
            int k = MIN(n - i, 256);
            span_scale(t, s + i, k, a);
            if (m)
                span_over_mask(d + i, t, k, m + i);
            else
                span_over(d + i, t, k);
        }
        return;
    } else if (a == 255 && !m) {
        if (mode == BLEND_SRC) {
            memcpy(d, s, (size_t)n * 4);
            return;
        }
        if (mode == BLEND_CLEAR) {
            memset(d, 0, (size_t)n * 4);
            return;
        }
        const int done = span_fast(mode, d, s, n);
        d += done;
        s += done;
        n -= done;
    }
    switch (mode) {
#define X(M)                                                                                       \
    case M:                                                                                        \
        run_mode(M, d, s, n, m, a);                                                                \
        break;
        MODES(X)
#undef X
    }
}
