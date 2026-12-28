#include "internal.h"

typedef struct Plane {
    u16* p;
    int w, h, ch;
} Plane;

typedef struct Box {
    int r;
    f32 alpha, inv;
} Box;

#define SMALL_SIGMA 2.0f

enum { SPLIT_BYTES = 1000000 };

/**
 * Return the fractional box whose three passes together have the variance of sigma.
 * @param sigma (f64)
 * @return (Box)
 */
static Box box_for(f64 sigma) {
    f64 v = sigma * sigma / 3;
    int l = (int)floor((sqrt(12 * v + 1) - 1) / 2);
    f64 a = (2 * l + 1) * (l * (l + 1.0) - 3 * v) / (6 * (v - (l + 1.0) * (l + 1.0)));
    a     = clampd(a, 0, 1);
    return (Box){l, (f32)a, (f32)(1 / (2 * l + 1 + 2 * a))};
}

/**
 * Limit a sigma to SIGMA_MAX; NaN and values too small to see give 0.
 * @param s (f32)
 * @return (f32)
 */
static f32 fix_sigma(f32 s) { return s > 0.05f ? MIN(s, SIGMA_MAX) : 0; }

/**
 * Return the power of two, at most 32, by which to shrink the data before a blur of sigma s.
 * @param s (f32)
 * @return (int)
 */
static int reduction(f32 s) {
    int k = 1;
    while (s / (f32)k >= 16 && k < 32)
        k *= 2;
    return k;
}

/**
 * The box reduction and tent expansion blur by about k*k/4 themselves.
 * @param s (f32)
 * @param k (int)
 * @return (f32)
 */
static f32 reduced_sigma(f32 s, int k) {
    return k == 1 ? s : sqrtf(s * s - (f32)(k * k) / 4) / (f32)k;
}

/**
 * Return how many pixels a blur of this sigma reaches beyond its input, 0 when it does nothing.
 * @param sigma (f32)
 * @return (int)
 */
int blur_extent(f32 sigma) {
    sigma = fix_sigma(sigma);
    if (sigma < SMALL_SIGMA)
        return (int)ceilf(sigma * 3);
    const int k = reduction(sigma), r = 3 * (box_for(reduced_sigma(sigma, k)).r + 1);
    return k == 1 ? r : k * (r + 2);
}

/**
 * Half kernel k[0..r]; returns r. Integrated over each pixel, so edges come out exact even when
 * sigma is below a pixel.
 * @param sigma (f32)
 * @param k (f32*)
 * @return (int)
 */
static int kernel(f32 sigma, f32* k) {
    int r   = (int)ceilf(sigma * 3);
    f64 sum = 0, g[8];
    for (int i = 0; i <= r; i++) {
        g[i] = erf((i + 0.5) / (sigma * M_SQRT2)) - erf((i - 0.5) / (sigma * M_SQRT2));
        sum += i ? 2 * g[i] : g[i];
    }
    for (int i = 0; i <= r; i++)
        k[i] = (f32)(g[i] / sum);
    return r;
}

/**
 * Run one box pass over a row of w pixels with ch channels from s to d.
 * @param s (const u16* restrict)
 * @param d (u16* restrict)
 * @param w (int)
 * @param ch (int)
 * @param b (Box)
 * @return (void)
 */
static inline __attribute__((always_inline)) void box_row(const u16* restrict s, u16* restrict d,
                                                          int w, int ch, Box b) {
    u32 sum[4] = {0};
    int r      = b.r;
    for (int i = -r; i <= r; i++)
        for (int c = 0; c < ch; c++)
            sum[c] += s[i * ch + c];
#ifdef GFX_NEON
    if (ch == 4) {
        uint32x4_t v  = vld1q_u32(sum);
        const u16 *lo = s - (r + 1) * 4, *hi = s + (r + 1) * 4;
        for (int x = 0; x < w; x++, lo += 4, hi += 4, d += 4) {
            uint16x4_t a = vld1_u16(lo), z = vld1_u16(hi);
            float32x4_t f = vmlaq_n_f32(vcvtq_f32_u32(v), vcvtq_f32_u32(vaddl_u16(a, z)), b.alpha);
            vst1_u16(d, vqmovn_u32(vcvtnq_u32_f32(vmulq_n_f32(f, b.inv))));
            v = vsubw_u16(vaddw_u16(v, z), vld1_u16(lo + 4));
        }
        return;
    }
#else
    if (ch == 4) {
        typedef u16 u16x4 __attribute__((vector_size(8)));
        typedef u32 u32x4 __attribute__((vector_size(16)));
        typedef f64 f64x4 __attribute__((vector_size(32)));
        u32x4 v;
        memcpy(&v, sum, sizeof v);
        const u16 *lo = s - (r + 1) * 4, *hi = s + (r + 1) * 4;
        for (int x = 0; x < w; x++, lo += 4, hi += 4, d += 4) {
            u16x4 a, z, out;
            memcpy(&a, lo, 8);
            memcpy(&z, hi, 8);
            u32x4 zz  = __builtin_convertvector(z, u32x4);
            f4 ends   = __builtin_convertvector(__builtin_convertvector(a, u32x4) + zz, f4),
               whole  = __builtin_convertvector(v, f4);
            f64x4 all = __builtin_convertvector(whole, f64x4) +
                        __builtin_convertvector(ends, f64x4) * (f64)b.alpha;
            f4 f = f4_min(__builtin_elementwise_roundeven(__builtin_convertvector(all, f4) * b.inv),
                          f4_1(65535));
            out  = __builtin_convertvector(f, u16x4);
            memcpy(d, &out, 8);
            memcpy(&a, lo + 4, 8);
            v += zz - __builtin_convertvector(a, u32x4);
        }
        return;
    }
#endif
    for (int x = 0; x < w; x++)
        for (int c = 0; c < ch; c++) {
            i64 i = (i64)x * ch + c;
            int o = (r + 1) * ch;
            f32 f = ((f32)sum[c] + (f32)(s[i - o] + s[i + o]) * b.alpha) * b.inv + 0.5f;
            d[i]  = f < 65535 ? (u16)f : 65535;
            sum[c] += s[i + o];
            sum[c] -= s[i - (i64)r * ch];
        }
}

/**
 * All horizontal passes of some rows, through two padded line buffers.
 * @param q (const Plane*)
 * @param sigma (f32)
 * @param y0 (int)
 * @param y1 (int)
 * @return (void)
 */
static void blur_h(const Plane* q, f32 sigma, int y0, int y1) {
    int w = q->w, ch = q->ch;
    size_t n   = (size_t)w * (size_t)ch;
    bool small = sigma < SMALL_SIGMA;
    f32 k[8];
    Box b = {0};
    int r;
    if (small)
        r = kernel(sigma, k);
    else {
        b = box_for(sigma);
        r = b.r + 1;
    }
    size_t pad = (size_t)r * (size_t)ch;
    u16 *buf = xcalloc((n + 2 * pad) * 2, sizeof(u16)), *a = buf + pad, *t = a + n + 2 * pad;
    f32* restrict acc = xreallocarray(NULL, n, sizeof *acc);
    for (int y = y0; y < y1; y++) {
        u16* row = q->p + (size_t)y * n;
        memcpy(a, row, n * 2);
        if (small) {
            const u16* restrict s = a;
            u16* restrict d       = row;
            for (size_t i = 0; i < n; i++)
                acc[i] = 0.5f;
            for (int j = -r; j <= r; j++) {
                f32 wt                = k[abs(j)];
                const u16* restrict e = s + j * ch;
                for (size_t i = 0; i < n; i++)
                    acc[i] += e[i] * wt;
            }
            for (size_t i = 0; i < n; i++)
                d[i] = (u16)acc[i];
        } else if (ch == 4) {
            box_row(a, t, w, 4, b);
            box_row(t, a, w, 4, b);
            box_row(a, row, w, 4, b);
        } else {
            box_row(a, t, w, 1, b);
            box_row(t, a, w, 1, b);
            box_row(a, row, w, 1, b);
        }
    }
    free(buf);
    free(acc);
}

typedef struct Pass {
    const Plane* q;
    f32 sigma;
    int parts;
    u16 *tmp, *zero;
} Pass;

/**
 * Do the horizontal passes for part i of the rows.
 * @param ctx (void*) a Pass
 * @param i (int)
 * @return (void)
 */
static void blur_h_part(void* ctx, int i) {
    const Pass* p = ctx;
    blur_h(p->q, p->sigma, (int)((i64)p->q->h * i / p->parts),
           (int)((i64)p->q->h * (i + 1) / p->parts));
}

/**
 * Do the vertical passes for part i of the columns.
 * @param ctx (void*) a Pass
 * @param i (int)
 * @return (void)
 */
static void blur_v_part(void* ctx, int i) {
    const Pass* p    = ctx;
    const size_t row = (size_t)p->q->w * (size_t)p->q->ch, at = row * (size_t)i / (size_t)p->parts,
                 n = row * (size_t)(i + 1) / (size_t)p->parts - at;
    const int h    = p->q->h;
    const u16* src = p->q->p + at;
    u16* dst       = p->tmp + at;
#define ROW(y) ((y) >= 0 && (y) < h ? src + (size_t)(y) * row : p->zero)
    if (p->sigma < SMALL_SIGMA) {
        f32 k[8], *restrict acc = xreallocarray(NULL, n + 1, sizeof *acc);
        int r = kernel(p->sigma, k);
        for (int y = 0; y < h; y++) {
            const u16* restrict c = ROW(y);
            u16* restrict d       = dst + (size_t)y * row;
            for (size_t x = 0; x < n; x++)
                acc[x] = c[x] * k[0] + 0.5f;
            for (int j = 1; j <= r; j++) {
                const u16* restrict a = ROW(y - j), * restrict b = ROW(y + j);
                f32 wt = k[j];
                for (size_t x = 0; x < n; x++)
                    acc[x] += (f32)(a[x] + b[x]) * wt;
            }
            for (size_t x = 0; x < n; x++)
                d[x] = (u16)acc[x];
        }
        free(acc);
        return;
    }
    const Box b       = box_for(p->sigma);
    const int r       = b.r;
    u32* restrict sum = xreallocarray(NULL, n + 1, sizeof *sum);
    for (int pass = 0; pass < 3; pass++) {
        memset(sum, 0, n * sizeof *sum);
        for (int y = 0; y <= MIN(r, h - 1); y++) {
            const u16* restrict s = ROW(y);
            for (size_t x = 0; x < n; x++)
                sum[x] += s[x];
        }
        for (int y = 0; y < h; y++) {
            const u16* restrict lo  = ROW(y - r - 1);
            const u16* restrict hi  = ROW(y + r + 1);
            const u16* restrict old = ROW(y - r);
            u16* restrict d         = dst + (size_t)y * row;
            for (size_t x = 0; x < n; x++) {
                f32 f  = ((f32)sum[x] + (f32)(lo[x] + hi[x]) * b.alpha) * b.inv + 0.5f;
                d[x]   = (u16)MIN(f, 65535.f);
                sum[x] = sum[x] + hi[x] - old[x];
            }
        }
        u16* t = (u16*)src;
        src    = dst;
        dst    = t;
    }
    free(sum);
#undef ROW
}

/**
 * Do the vertical passes.
 * @param q (Plane*) gets other memory
 * @param sigma (f32)
 * @param parts (int)
 * @return (void)
 */
static void blur_v(Plane* q, f32 sigma, int parts) {
    const size_t n = (size_t)q->w * (size_t)q->ch;
    Pass p         = {.q = q, .sigma = sigma, .parts = parts};
    p.zero         = xcalloc(n, sizeof(u16));
    p.tmp          = xreallocarray(NULL, n * (size_t)q->h, sizeof(u16));
    par_run(parts, blur_v_part, &p);
    free(q->p);
    free(p.zero);
    q->p = p.tmp;
}

typedef struct Grid {
    int kx, ky;
    int px, py;
} Grid;

typedef struct Resize {
    u8* px;
    int w, h, parts;
    int y0, y1;
    size_t stride;
    Plane q;
    Grid g;
} Resize;

/**
 * Add n bytes to as many sums.
 * @param sum (u16* restrict)
 * @param s (const u8* restrict)
 * @param n (size_t)
 * @return (void)
 */
static void add_bytes(u16* restrict sum, const u8* restrict s, size_t n) {
    for (size_t i = 0; i < n; i++)
        sum[i] = (u16)(sum[i] + s[i]);
}

/**
 * Add up the n sums of pixels that belong to one box, for each channel, and scale them.
 * @param s (const u16*)
 * @param n (int) pixels
 * @param ch (size_t)
 * @param scale (f32)
 * @param d (u16*) ch values
 * @return (void)
 */
static inline void box_mean(const u16* s, int n, size_t ch, f32 scale, u16* d) {
    if (ch == 4) {
        U32x4 sum = {0};
        for (int i = 0; i < n; i++, s += 4) {
            U16x4 v;
            memcpy(&v, s, 8);
            sum += __builtin_convertvector(v, U32x4);
        }
        const U16x4 out = __builtin_convertvector(
            __builtin_convertvector(__builtin_convertvector(sum, F32x4) * scale + 0.5f, U32x4),
            U16x4);
        memcpy(d, &out, 8);
        return;
    }
    for (size_t c = 0; c < ch; c++) {
        u32 sum = 0;
        for (int i = 0; i < n; i++)
            sum += s[(size_t)i * ch + c];
        d[c] = (u16)((f32)sum * scale + 0.5f);
    }
}

/**
 * Average the pixels over kx by ky boxes for part i of the rows of the reduced copy.
 * @param ctx (void*) a Resize
 * @param i (int)
 * @return (void)
 */
static void reduce_part(void* ctx, int i) {
    const Resize* z = ctx;
    const Plane q   = z->q;
    const Grid g    = z->g;
    const int y0 = (int)((i64)q.h * i / z->parts), y1 = (int)((i64)q.h * (i + 1) / z->parts);
    const size_t ch = (size_t)q.ch, n = (size_t)q.w * ch;
    if (g.kx == 1 && g.ky == 1) {
        for (int y = y0; y < y1; y++) {
            const u8* restrict s = z->px + (size_t)y * z->stride;
            u16* restrict d      = q.p + (size_t)y * n;
            for (size_t k = 0; k < n; k++)
                d[k] = (u16)(s[k] * 257);
        }
        return;
    }
    const size_t across = (size_t)z->w * ch;
    u16* sums           = xreallocarray(NULL, across, sizeof *sums);
    const f32 inv       = 257.f / (f32)(g.kx * g.ky);
    for (int y = y0; y < y1; y++) {
        memset(sums, 0, across * sizeof *sums);
        for (int j = MAX(y * g.ky - g.py, 0); j < MIN((y + 1) * g.ky - g.py, z->h); j++)
            add_bytes(sums, z->px + (size_t)j * z->stride, across);
        for (int x = 0; x < q.w; x++) {
            const int a = MAX(x * g.kx - g.px, 0), e = MIN((x + 1) * g.kx - g.px, z->w);
            box_mean(sums + (size_t)a * ch, e - a, ch, inv, q.p + (size_t)y * n + (size_t)x * ch);
        }
    }
    free(sums);
}

typedef struct Between {
    int box, far, bits;
} Between;

/**
 * Find a pixel between the middles of the boxes of a reduced copy.
 * @param at (int) counted from the first pixel of the first box
 * @param k (int) pixels in a box, a power of two
 * @return (Between)
 */
static inline Between between(int at, int k) {
    const int bits = __builtin_ctz((u32)k) + 1, half = 2 * at + 1 - k;
    return (Between){half >> bits, half & ((1 << bits) - 1), bits};
}

/**
 * Mix n values of two rows.
 * @param a (const u16* restrict)
 * @param b (const u16* restrict)
 * @param w (Between) far: how much of b
 * @param d (u16* restrict)
 * @param n (size_t)
 * @return (void)
 */
static inline void mix_values(const u16* restrict a, const u16* restrict b, Between w,
                              u16* restrict d, size_t n) {
    const u32 far = (u32)w.far, near = (1u << w.bits) - far, half = 1u << w.bits >> 1;
    for (size_t i = 0; i < n; i++)
        d[i] = (u16)((a[i] * near + b[i] * far + half) >> w.bits);
}

/**
 * Stretch a row of the reduced copy to full width by linear interpolation.
 * @param z (const Resize*)
 * @param s (const u16*)
 * @param d (u16*)
 * @return (void)
 */
static void stretch_row(const Resize* z, const u16* s, u16* d) {
    const int ch = z->q.ch, last = z->q.w - 1;
    for (int x = 0; x < z->w;) {
        const Between w = between(x + z->g.px, z->g.kx);
        const u16 *a = s + CLAMP(w.box, 0, last) * ch, *b = s + CLAMP(w.box + 1, 0, last) * ch;
        if (ch != 4) {
            mix_values(a, b, w, d, (size_t)ch);
            x++;
            d += ch;
            continue;
        }
        U16x4 from, to;
        memcpy(&from, a, 8);
        memcpy(&to, b, 8);
        const U32x4 low  = __builtin_convertvector(from, U32x4),
                    rise = __builtin_convertvector(to, U32x4) - low;
        U32x4 v          = (low << (u32)w.bits) + rise * (u32)w.far + (1u << w.bits >> 1);
        for (int far = w.far; far < 1 << w.bits && x < z->w; far += 2, x++, d += 4) {
            const U16x4 out = __builtin_convertvector(v >> (u32)w.bits, U16x4);
            memcpy(d, &out, 8);
            v += rise * 2;
        }
    }
}

/**
 * Write n values as bytes.
 * @param s (const u16* restrict)
 * @param d (u8* restrict)
 * @param n (size_t)
 * @return (void)
 */
static void to_bytes(const u16* restrict s, u8* restrict d, size_t n) {
    for (size_t k = 0; k < n; k++)
        d[k] = (u8)((s[k] * 255u + 32768) >> 16);
}

/**
 * Write part i of the rows of the pixels from the reduced copy by linear interpolation.
 * @param ctx (void*) a Resize
 * @param i (int)
 * @return (void)
 */
static void expand_part(void* ctx, int i) {
    const Resize* z = ctx;
    const Plane q   = z->q;
    const int h = z->y1 - z->y0, y0 = z->y0 + (int)((i64)h * i / z->parts),
              y1   = z->y0 + (int)((i64)h * (i + 1) / z->parts);
    const size_t n = (size_t)z->w * (size_t)q.ch, m = (size_t)q.w * (size_t)q.ch;
    if (z->g.kx == 1 && z->g.ky == 1) {
        for (int y = y0; y < y1; y++)
            to_bytes(q.p + (size_t)y * m, z->px + (size_t)y * z->stride, n);
        return;
    }
    u16 *lines = xreallocarray(NULL, n * 3, sizeof *lines), *line[2] = {lines, lines + n},
        *mixed  = lines + 2 * n;
    int have[2] = {-9, -9};
    for (int y = y0; y < y1; y++) {
        const Between w = between(y + z->g.py, z->g.ky);
        const int above = CLAMP(w.box, 0, q.h - 1), below = CLAMP(w.box + 1, 0, q.h - 1);
        for (int r = above; r <= below; r++)
            if (have[r & 1] != r) {
                stretch_row(z, q.p + (size_t)r * m, line[r & 1]);
                have[r & 1] = r;
            }
        mix_values(line[above & 1], line[below & 1], w, mixed, n);
        to_bytes(mixed, z->px + (size_t)y * z->stride, n);
    }
    free(lines);
}

/**
 * Blur 8-bit pixels of ch channels in place, with a sigma per axis in pixels.
 * @param px (u8*)
 * @param stride (size_t) in bytes
 * @param ch (int)
 * @param at (IRect)
 * @param need (IRect)
 * @param sx (f32)
 * @param sy (f32)
 * @return (void)
 */
static void blur_any(u8* px, size_t stride, int ch, IRect at, IRect need, f32 sx, f32 sy) {
    const int w = at.x1 - at.x0, h = at.y1 - at.y0;
    need = ir_and(need, at);
    sx   = fix_sigma(sx);
    sy   = fix_sigma(sy);
    if (ir_empty(need) || (sx == 0 && sy == 0))
        return;
    const int kx = reduction(sx), ky = reduction(sy);
    Resize z = {.px = px, .w = w, .h = h, .stride = stride};
    z.y0     = need.y0 - at.y0;
    z.y1     = need.y1 - at.y0;
    z.g      = (Grid){kx, ky, at.x0 & (kx - 1), at.y0 & (ky - 1)};
    z.q      = (Plane){NULL, (w + z.g.px + kx - 1) / kx, (h + z.g.py + ky - 1) / ky, ch};
    z.q.p    = xreallocarray(NULL, (size_t)z.q.w * (size_t)ch * (size_t)z.q.h + 1, sizeof(u16));
    z.parts  = (i64)w * h * ch < SPLIT_BYTES ? 1 : 2 * par_width();
    par_run(z.parts, reduce_part, &z);
    if (sx > 0)
        par_run(z.parts, blur_h_part,
                &(Pass){.q = &z.q, .sigma = reduced_sigma(sx, kx), .parts = z.parts});
    if (sy > 0)
        blur_v(&z.q, reduced_sigma(sy, ky), z.parts);
    par_run(z.parts, expand_part, &z);
    free(z.q.p);
}

/**
 * Blur premultiplied BGRA8 pixels in place; stride is in pixels, outside counts as transparent.
 * @param px (u32*)
 * @param stride (int)
 * @param at (IRect)
 * @param need (IRect)
 * @param sx (f32)
 * @param sy (f32)
 * @return (void)
 */
void blur_rgba(u32* px, int stride, IRect at, IRect need, f32 sx, f32 sy) {
    blur_any((u8*)px, (size_t)stride * 4, 4, at, need, sx, sy);
}

/**
 * Blur a coverage bitmap in place; stride is in bytes, outside counts as zero.
 * @param px (u8*)
 * @param stride (int)
 * @param at (IRect)
 * @param need (IRect)
 * @param sx (f32)
 * @param sy (f32)
 * @return (void)
 */
void blur_a8(u8* px, int stride, IRect at, IRect need, f32 sx, f32 sy) {
    blur_any(px, (size_t)stride, 1, at, need, sx, sy);
}

#ifdef GFX_NEON
/**
 * Do what matrix_opaque() does, with the same bits, while eight pixels in a row are opaque.
 * @param px (u32*)
 * @param n (int)
 * @param col (const f4[4])
 * @return (int) how many were done
 */
static int matrix_eights(u32* px, int n, const f4 col[4]) {
    int i = 0;
    for (; i + 8 <= n; i += 8) {
        uint8x8x4_t v = vld4_u8((const u8*)(px + i));
        if (vminv_u8(v.val[3]) != 255)
            break;
        float32x4_t in[3][2];
        for (int c = 0; c < 3; c++) {
            const uint16x8_t wide = vmovl_u8(v.val[c]);
            in[c][0]              = vcvtq_f32_u32(vmovl_u16(vget_low_u16(wide)));
            in[c][1]              = vcvtq_f32_u32(vmovl_high_u16(wide));
        }
        for (int c = 0; c < 3; c++) {
            uint16x4_t half[2];
            for (int k = 0; k < 2; k++) {
                float32x4_t o = vdupq_n_f32(col[3][c]);
                for (int from = 0; from < 3; from++)
                    o = vfmaq_n_f32(o, in[from][k], col[from][c]);
                half[k] = vqmovun_s32(vcvtaq_s32_f32(o));
            }
            v.val[c] = vqmovn_u16(vcombine_u16(half[0], half[1]));
        }
        vst4_u8((u8*)(px + i), v);
    }
    return i;
}

/**
 * Apply a colour matrix that keeps alpha to opaque pixels.
 * @param px (u32*)
 * @param n (int)
 * @param col (const f4[4]) what blue, green, red and one bring in, in b g r a order, 0 to 255
 * @return (int) how many were done, up to the first pixel that is not opaque
 */
static int matrix_opaque(u32* px, int n, const f4 col[4]) {
    int i = matrix_eights(px, n, col);
    for (; i < n && px[i] >> 24 == 255; i++) {
        const uint16x8_t wide = vmovl_u8(vcreate_u8(px[i]));
        const f4 p            = vcvtq_f32_u32(vmovl_u16(vget_low_u16(wide)));
        const f4 o            = vfmaq_laneq_f32(
            vfmaq_laneq_f32(vfmaq_laneq_f32(col[3], col[0], p, 0), col[1], p, 1), col[2], p, 2);
        const uint16x4_t r = vqmovun_s32(vcvtaq_s32_f32(o));
        px[i] = vget_lane_u32(vreinterpret_u32_u8(vqmovn_u16(vcombine_u16(r, r))), 0) | 0xFF000000u;
    }
    return i;
}
#endif

/**
 * Works on unpremultiplied color, per filter-effects.
 * @param px (u32*)
 * @param n (int)
 * @param m (const f32[20])
 * @return (void)
 */
void color_matrix(u32* px, int n, const f32 m[20]) {
    f32 v[20];
    for (int i = 0; i < 20; i++)
        v[i] = isfinite(m[i]) ? CLAMP(m[i], -1e6f, 1e6f) : 0;

    f4 cr = {v[10], v[5], v[0], v[15]}, cg = {v[11], v[6], v[1], v[16]},
       cb = {v[12], v[7], v[2], v[17]}, ca = {v[13], v[8], v[3], v[18]},
       k     = {v[14], v[9], v[4], v[19]};
    u32 last = 0, res = 0;
    bool have = false;
#ifdef GFX_NEON
    const bool keeps   = v[15] == 0 && v[16] == 0 && v[17] == 0 && v[18] == 1 && v[19] == 0;
    const f4 opaque[4] = {cb, cg, cr, (ca + k) * 255.f};
#endif
    for (int i = 0; i < n; i++) {
#ifdef GFX_NEON
        if (keeps && px[i] >> 24 == 255) {
            i += matrix_opaque(px + i, n - i, opaque) - 1;
            continue;
        }
#endif
        u32 p = px[i];
        if (have && p == last) {
            px[i] = res;
            continue;
        }
        b4 b;
        memcpy(&b, &p, 4);
        f4 s   = __builtin_convertvector(b, f4);
        f32 a  = s[3] * (1 / 255.f);
        s      = a > 0 ? s / s[3] : f4_1(0);
        f4 o   = cr * s[2] + cg * s[1] + cb * s[0] + ca * a + k;
        o      = f4_min(f4_max(o, f4_1(0)), f4_1(1));
        f32 oa = o[3];
        o *= oa;
        o[3] = oa;
        b    = __builtin_convertvector(__builtin_convertvector(o * 255.f + 0.5f, i4), b4);
        last = p;
        have = true;
        memcpy(&res, &b, 4);
        px[i] = res;
    }
}
