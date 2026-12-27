#include "internal.h"
#include "simd.h"

enum { BAND = 32, CHUNK = 64, ONE = 128 };

typedef struct Warp {
    const Surface* s;
    Surface* out;
    f64 v[9];
    f32 x0, y0, x1, y1;
} Warp;

typedef struct Look {
    i32 at[CHUNK];
    u8 fx[CHUNK], fy[CHUNK], in[CHUNK];
} Look;

/**
 * Narrow a range of x to where a * x + b is not negative.
 * @param a (f64)
 * @param b (f64)
 * @param from (f64*)
 * @param to (f64*)
 * @return (void)
 */
static void narrow(f64 a, f64 b, f64* from, f64* to) {
    if (fabs(a) < 1e-30) {
        if (b < 0)
            *to = -INFINITY;
    } else if (a > 0)
        *from = MAX(*from, -b / a);
    else
        *to = MIN(*to, -b / a);
}

/**
 * Find where the pixels of a piece of a row look, none of which is at an edge.
 * @param w (const Warp*)
 * @param at (const f32[3]) numerators of u and v and the denominator, at the first pixel
 * @param n (int) CHUNK at most
 * @param k (Look*)
 * @return (void)
 */
static void look(const Warp* w, const f32 at[3], int n, Look* k) {
    const f32 a = (f32)w->v[0], b = (f32)w->v[3], c = (f32)w->v[6];
    const i32 stride = w->s->stride;
    const f32 lx = w->x0, ly = w->y0, hx = MAX(w->x1 - 1, lx), hy = MAX(w->y1 - 1, ly);
    for (int i = 0; i < n; i++) {
        const f32 x = (f32)i, z = 1 / (at[2] + c * x);
        const f32 u  = fminf(fmaxf((at[0] + a * x) * z - 0.5f, lx), hx),
                  v  = fminf(fmaxf((at[1] + b * x) * z - 0.5f, ly), hy);
        const i32 iu = (i32)u, iv = (i32)v;
        k->at[i] = iv * stride + iu;
        k->fx[i] = (u8)((u - (f32)iu) * ONE + 0.5f);
        k->fy[i] = (u8)((v - (f32)iv) * ONE + 0.5f);
    }
}

/**
 * Find how much of each pixel of a piece of a row is inside: edges are softened over one pixel of
 * the target, however small the picture has become there.
 * @param w (const Warp*)
 * @param at (const f32[3]) as for look
 * @param n (int)
 * @param k (Look*)
 * @return (void)
 */
static void look_edge(const Warp* w, const f32 at[3], int n, Look* k) {
    const f32 a = (f32)w->v[0], b = (f32)w->v[3], c = (f32)w->v[6], a1 = (f32)w->v[1],
              b1 = (f32)w->v[4], c1 = (f32)w->v[7];
    for (int i = 0; i < n; i++) {
        const f32 x = (f32)i, z = 1 / (at[2] + c * x), u = (at[0] + a * x) * z,
                  v  = (at[1] + b * x) * z;
        const f32 ux = (a - u * c) * z, uy = (a1 - u * c1) * z, vx = (b - v * c) * z,
                  vy = (b1 - v * c1) * z;
        const f32 du = sqrtf(ux * ux + uy * uy) + 1e-9f, dv = sqrtf(vx * vx + vy * vy) + 1e-9f;
        const f32 eu = fminf(u - w->x0, w->x1 - u) / du + 0.5f,
                  ev = fminf(v - w->y0, w->y1 - v) / dv + 0.5f;
        k->in[i]     = (u8)(fminf(fmaxf(eu, 0), 1) * fminf(fmaxf(ev, 0), 1) * ONE + 0.5f);
    }
}

/**
 * Mix left and right by weights of ONE, to bytes in 16 bits.
 * @param l (U16x4)
 * @param r (U16x4)
 * @param f (U16x4) how much of r
 * @return (U16x4)
 */
static inline U16x4 mix_across(U16x4 l, U16x4 r, U16x4 f) {
    const U32x4 a = __builtin_convertvector(l, U32x4) * __builtin_convertvector(ONE - f, U32x4),
                b = __builtin_convertvector(r, U32x4) * __builtin_convertvector(f, U32x4);
    return __builtin_convertvector((a + b + (1 << 13)) >> 14, U16x4);
}

/**
 * Mix the four neighbouring pixels at each of the places i to i + 3: the upper two with those below
 * them, then left and right. The weights never leave the vectors, as moving them there one by one
 * takes longer than all the rest.
 * @param s (const Surface*)
 * @param k (const Look*)
 * @param i (int)
 * @param out (u32*) 4 pixels
 * @return (void)
 */
static inline void mix_four(const Surface* s, const Look* k, int i, u32* out) {
    U32x4 fx, fy;
    U16x8 done[2];
    memcpy(&fx, k->fx + i, 4);
    memcpy(&fy, k->fy + i, 4);
    const U8x16 x = (U8x16)fx, y = (U8x16)fy,
                across =
                    __builtin_shufflevector(x, x, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3);
    const U8x16 down[2] = {
        __builtin_shufflevector(y, y, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1),
        __builtin_shufflevector(y, y, 2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3)};
    for (int j = 0; j < 2; j++) {
        const u32 *p = s->px + k->at[i + 2 * j], *q = s->px + k->at[i + 2 * j + 1];
        U64x2 upper, lower;
        memcpy(&upper, p, 8);
        memcpy((u8*)&upper + 8, q, 8);
        memcpy(&lower, p + s->stride, 8);
        memcpy((u8*)&lower + 8, q + s->stride, 8);
        const U8x16 u = (U8x16)upper, l = (U8x16)lower, rest = ONE - down[j];
        const U16x8 a = simd_wide_low(u) * simd_wide_low(rest) +
                        simd_wide_low(l) * simd_wide_low(down[j]),
                    b = simd_wide_high(u) * simd_wide_high(rest) +
                        simd_wide_high(l) * simd_wide_high(down[j]);
        const U16x8 f = j ? simd_wide_high(across) : simd_wide_low(across);
#define HALF(v, n) __builtin_shufflevector(v, v, n, n + 1, n + 2, n + 3)
        const U16x4 first  = mix_across(HALF(a, 0), HALF(a, 4), HALF(f, 0)),
                    second = mix_across(HALF(b, 0), HALF(b, 4), HALF(f, 4));
#undef HALF
        done[j] = __builtin_shufflevector(first, second, 0, 1, 2, 3, 4, 5, 6, 7);
    }
    simd_store(out, simd_narrow(done[0], done[1]));
}

/**
 * Fade a premultiplied colour.
 * @param c (u32)
 * @param f (u32) of ONE
 * @return (u32)
 */
static inline u32 faded(u32 c, u32 f) {
    const u32 rb = (c & 0xFF00FF) * f / ONE, ag = (c >> 8 & 0xFF00FF) * f / ONE;
    return (rb & 0xFF00FF) | (ag & 0xFF00FF) << 8;
}

/**
 * Find the pixels of a row that look between the edges of the picture, or as far beyond them as
 * the next pixel does.
 * @param w (const Warp*)
 * @param y (int)
 * @param more (f64) how many pixels beyond; negative: so far inside
 * @param from (int*)
 * @param to (int*) one past the last
 * @return (void)
 */
static void span(const Warp* w, int y, f64 more, int* from, int* to) {
    const f64 *v = w->v, n[2] = {v[1] * y + v[2], v[4] * y + v[5]}, nw = v[7] * y + v[8];
    const f64 lo[2] = {(f64)w->x0, (f64)w->y0}, hi[2] = {(f64)w->x1, (f64)w->y1};
    f64 a = 0, b = w->out->w - 1;
    narrow(v[6], nw - 1e-9, &a, &b);
    for (int i = 0; i < 2; i++) {
        const f64 x = v[i * 3], d = v[i * 3 + 1];
        narrow(x - lo[i] * v[6],
               n[i] - lo[i] * nw + more * (fabs(x - lo[i] * v[6]) + fabs(d - lo[i] * v[7])), &a,
               &b);
        narrow(hi[i] * v[6] - x,
               hi[i] * nw - n[i] + more * (fabs(x - hi[i] * v[6]) + fabs(d - hi[i] * v[7])), &a,
               &b);
    }
    *from = b >= a ? (int)ceil(a) : 0;
    *to   = b >= a ? (int)b + 1 : 0;
}

/**
 * Fill a part of a row.
 * @param w (const Warp*)
 * @param y (int)
 * @param from (int)
 * @param to (int)
 * @param edge (bool) some of it may be at an edge
 * @return (void)
 */
static void fill(const Warp* w, int y, int from, int to, bool edge) {
    const f64* v = w->v;
    u32* row     = w->out->px + (size_t)y * (size_t)w->out->stride;
    Look k;
    for (int x = from; x < to; x += CHUNK) {
        const int n    = MIN(CHUNK, to - x);
        const f32 at[] = {(f32)(v[0] * x + v[1] * y + v[2]), (f32)(v[3] * x + v[4] * y + v[5]),
                          (f32)(v[6] * x + v[7] * y + v[8])};
        look(w, at, (n + 3) & ~3, &k);
        int i = 0;
        for (; i + 4 <= n; i += 4)
            mix_four(w->s, &k, i, row + x + i);
        if (i < n) {
            u32 last[4];
            mix_four(w->s, &k, i, last);
            for (int j = 0; i < n; i++, j++)
                row[x + i] = last[j];
        }
        if (!edge)
            continue;
        look_edge(w, at, n, &k);
        for (i = 0; i < n; i++)
            row[x + i] = faded(row[x + i], k.in[i]);
    }
}

/**
 * Fill one row of the target.
 * @param w (const Warp*)
 * @param y (int)
 * @return (void)
 */
static void warp_row(const Warp* w, int y) {
    int from, to, in, out;
    span(w, y, 1, &from, &to);
    span(w, y, -1, &in, &out);
    if (out <= in)
        in = out = to;
    fill(w, y, from, in, true);
    fill(w, y, in, out, false);
    fill(w, y, out, to, true);
}

/**
 * Fill a band of rows.
 * @param ctx (void*)
 * @param i (int)
 * @return (void)
 */
static void warp_band(void* ctx, int i) {
    const Warp* w = ctx;
    for (int y = i * BAND, end = MIN(y + BAND, w->out->h); y < end; y++)
        warp_row(w, y);
}

/**
 * Draw a picture through a homography. It needs a border of one pixel that is not shown.
 * @param c (Canvas*) its transform does not count, its clip does
 * @param s (const Surface*)
 * @param h (const f64[9]) 3 by 3, by rows: from device px to px of s
 * @param dev (Rect) whole device px that may be touched
 * @return (void)
 */
void canvas_draw_warped(Canvas* c, const Surface* s, const f64 h[9], Rect dev) {
    Surface* out = surface_new((int)dev.w, (int)dev.h);
    if (!out || s->w < 4 || s->h < 4) {
        surface_free(out);
        return;
    }
    Warp w = {.s = s, .out = out, .x0 = 1, .y0 = 1, .x1 = (f32)(s->w - 1), .y1 = (f32)(s->h - 1)};
    memcpy(w.v, h, sizeof w.v);
    for (int i = 0; i < 9; i += 3)
        w.v[i + 2] += h[i] * ((f64)dev.x + 0.5) + h[i + 1] * ((f64)dev.y + 0.5);
    const int bands = (out->h + BAND - 1) / BAND;
    if ((i64)out->w * out->h > 1 << 15)
        par_run(bands, warp_band, &w);
    else
        for (int i = 0; i < bands; i++)
            warp_band(&w, i);
    canvas_save(c);
    canvas_set_transform(c, MAT_ID);
    canvas_draw_image(c, out, (Rect){0, 0, dev.w, dev.h}, dev, false);
    canvas_restore(c);
    surface_free(out);
}
