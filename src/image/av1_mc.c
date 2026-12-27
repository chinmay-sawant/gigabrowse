#include "av1.h"

typedef struct Source {
    const u16* p;
    ptrdiff_t stride;
    int last_x, last_y;
} Source;

typedef struct Rounding {
    int first, second, post;
} Rounding;

/**
 * Return the shifts of the two filters and of what follows (section 7.11.3.2).
 * @param depth (int)
 * @param compound (bool)
 * @return (Rounding)
 */
static Rounding rounding(int depth, bool compound) {
    Rounding r = {3, compound ? 7 : 11, 0};
    if (depth == 12) {
        r.first  = 5;
        r.second = compound ? 7 : 9;
    }
    r.post = 14 - r.first - r.second;
    return r;
}

/**
 * Return how much larger a reference is than the current frame, in 1/16384.
 * @param ref (int)
 * @param cur (int)
 * @return (int)
 */
static int scale_of(int ref, int cur) { return ((ref << 14) + cur / 2) / cur; }

/**
 * Tell whether a reference has another size than the frame.
 * @param t (const Av1Tile*)
 * @param ref (int)
 * @return (bool)
 */
bool av1_scaled(const Av1Tile* t, int ref) {
    const Av1Frame *f = t->f, *r = t->d->slot[t->h->ref_idx[ref - 1]];
    return scale_of(r->width, f->coded_width) != 1 << 14 ||
           scale_of(r->height, f->height) != 1 << 14;
}

/**
 * Return a w x h part of the source at (x, y); over the edge its last samples repeat.
 * @param t (Av1Tile*)
 * @param s (const Source*)
 * @param x (int)
 * @param y (int)
 * @param w (int)
 * @param h (int)
 * @param stride (ptrdiff_t*)
 * @return (const u16*)
 */
static const u16* fetch(Av1Tile* t, const Source* s, int x, int y, int w, int h,
                        ptrdiff_t* stride) {
    if (x >= 0 && y >= 0 && x + w - 1 <= s->last_x && y + h - 1 <= s->last_y) {
        *stride = s->stride;
        return s->p + y * s->stride + x;
    }
    *stride = w;
    for (int i = 0; i < h; i++) {
        const u16* in = s->p + CLAMP(y + i, 0, s->last_y) * s->stride;
        u16* o        = t->edge_buf + i * w;
        for (int k = 0; k < w; k++)
            o[k] = in[CLAMP(x + k, 0, s->last_x)];
    }
    return t->edge_buf;
}

/**
 * Return the taps of a filter for a 16th of a sample.
 * @param filter (int)
 * @param size (int)
 * @param part (int)
 * @return (const i16*)
 */
static const i16* taps_of(int filter, int size, int part) {
    if (size <= 4)
        filter = filter == FILTER_REGULAR || filter == FILTER_SHARP ? 4
                 : filter == FILTER_SMOOTH                          ? 5
                                                                    : filter;
    return av1_subpel + (filter * 16 + part) * 8;
}

/**
 * Filter n samples along `step` with 8 taps.
 * @param in (const u16* restrict)
 * @param step (ptrdiff_t)
 * @param out (i16* restrict)
 * @param n (int)
 * @param k (const i16*)
 * @param shift (int)
 * @return (void)
 */
static inline void filter_u16(const u16* restrict in, ptrdiff_t step, i16* restrict out, int n,
                              const i16* k, int shift) {
    const i32 half = 1 << (shift - 1);
    for (int i = 0; i < n; i++)
        out[i] =
            (i16)((k[0] * in[i] + k[1] * in[i + step] + k[2] * in[i + 2 * step] +
                   k[3] * in[i + 3 * step] + k[4] * in[i + 4 * step] + k[5] * in[i + 5 * step] +
                   k[6] * in[i + 6 * step] + k[7] * in[i + 7 * step] + half) >>
                  shift);
}

/**
 * Filter n columns of what the first filter gave.
 * @param in (const i16* restrict)
 * @param step (ptrdiff_t)
 * @param out (i32* restrict)
 * @param n (int)
 * @param k (const i16*)
 * @param shift (int)
 * @return (void)
 */
static inline void filter_i16(const i16* restrict in, ptrdiff_t step, i32* restrict out, int n,
                              const i16* k, int shift) {
    const i32 half = 1 << (shift - 1);
    for (int i = 0; i < n; i++)
        out[i] = (k[0] * in[i] + k[1] * in[i + step] + k[2] * in[i + 2 * step] +
                  k[3] * in[i + 3 * step] + k[4] * in[i + 4 * step] + k[5] * in[i + 5 * step] +
                  k[6] * in[i + 6 * step] + k[7] * in[i + 7 * step] + half) >>
                 shift;
}

/**
 * Predict a block from a source of the same size as the frame.
 * @param t (Av1Tile*)
 * @param s (const Source*)
 * @param x (int)
 * @param y (int)
 * @param w (int)
 * @param h (int)
 * @param filter (const u8[2])
 * @param r (Rounding)
 * @param out (i32*)
 * @return (void)
 */
static void predict_plain(Av1Tile* t, const Source* s, int x, int y, int w, int h,
                          const u8 filter[2], Rounding r, i32* out) {
    const int fx = x >> 6 & 15, fy = y >> 6 & 15;
    ptrdiff_t stride;
    const u16* in = fetch(t, s, (x >> 10) - 3, (y >> 10) - 3, w + 7, h + 7, &stride);
    if (!fx && !fy) {
        const int up = 14 - r.first - r.second;
        for (int i = 0; i < h; i++)
            for (int k = 0; k < w; k++)
                out[i * w + k] = in[(i + 3) * stride + k + 3] << up;
        return;
    }
    const i16 *tx = taps_of(filter[1], w, fx), *ty = taps_of(filter[0], h, fy);
    for (int i = 0; i < h + 7; i++)
        filter_u16(in + i * stride, 1, t->mid + i * w, w, tx, r.first);
    for (int i = 0; i < h; i++)
        filter_i16(t->mid + i * w, w, out + i * w, w, ty, r.second);
}

/**
 * Predict a block from a source of another size (section 7.11.3.4).
 * @param t (Av1Tile*)
 * @param s (const Source*)
 * @param x (int)
 * @param y (int)
 * @param step_x (int)
 * @param step_y (int)
 * @param w (int)
 * @param h (int)
 * @param filter (const u8[2])
 * @param r (Rounding)
 * @param out (i32*)
 * @return (void)
 */
static void predict_scaled(Av1Tile* t, const Source* s, int x, int y, int step_x, int step_y, int w,
                           int h, const u8 filter[2], Rounding r, i32* out) {
    const int rows = (((h - 1) * step_y + (1 << 10) - 1) >> 10) + 8;
    const int cols = (((w - 1) * step_x + (1 << 10) - 1) >> 10) + 8;
    ptrdiff_t stride;
    const u16* in = fetch(t, s, (x >> 10) - 3, (y >> 10) - 3, cols + 1, rows, &stride);
    for (int i = 0; i < rows; i++)
        for (int k = 0; k < w; k++) {
            const int p = (x & 1023) + step_x * k;
            filter_u16(in + i * stride + (p >> 10), 1, t->mid + i * w + k, 1,
                       taps_of(filter[1], w, p >> 6 & 15), r.first);
        }
    for (int i = 0; i < h; i++) {
        const int p = (y & 1023) + step_y * i;
        filter_i16(t->mid + (p >> 10) * w, w, out + i * w, w, taps_of(filter[0], h, p >> 6 & 15),
                   r.second);
    }
}

/**
 * Predict a block with one motion vector (sections 7.11.3.3 and 7.11.3.4).
 * @param t (Av1Tile*)
 * @param plane (int)
 * @param x (int)
 * @param y (int)
 * @param w (int)
 * @param h (int)
 * @param ref (int)
 * @param mv (Mv)
 * @param filter (const u8[2])
 * @param r (Rounding)
 * @param out (i32*)
 * @return (void)
 */
static void predict_moved(Av1Tile* t, int plane, int x, int y, int w, int h, int ref, Mv mv,
                          const u8 filter[2], Rounding r, i32* out) {
    const Av1Frame *f = t->f, *from = ref > INTRA_FRAME ? t->d->slot[t->h->ref_idx[ref - 1]] : f;
    const int ss_x = plane ? f->ss_x : 0, ss_y = plane ? f->ss_y : 0;
    int sx = 1 << 14, sy = 1 << 14, all_w = f->mi_cols * 4, all_h = f->mi_rows * 4;
    if (ref > INTRA_FRAME) {
        sx    = scale_of(from->width, f->coded_width);
        sy    = scale_of(from->height, f->height);
        all_w = from->width;
        all_h = from->height;
    }
    const Source s = {from->plane[plane], from->stride[plane], ((all_w + ss_x) >> ss_x) - 1,
                      ((all_h + ss_y) >> ss_y) - 1};
    const i64 ox = (x << 4) + (2 * mv.x >> ss_x) + 8, oy = (y << 4) + (2 * mv.y >> ss_y) + 8;
    const int bx = (int)round2_signed(ox * sx - (8 << 14), 8) + 32;
    const int by = (int)round2_signed(oy * sy - (8 << 14), 8) + 32;
    if (sx == 1 << 14 && sy == 1 << 14)
        predict_plain(t, &s, bx, by, w, h, filter, r, out);
    else
        predict_scaled(t, &s, bx, by, (int)round2_signed(sx, 4), (int)round2_signed(sy, 4), w, h,
                       filter, r, out);
}

/**
 * Return factor and shift that stand for a division by d.
 * @param d (i64)
 * @param shift (int*)
 * @return (i64)
 */
static i64 divisor(i64 d, int* shift) {
    const u64 a = (u64)(d < 0 ? -d : d);
    const int n = 63 - __builtin_clzll(a);
    const u64 e = a - ((u64)1 << n);
    const u64 f = n > 8 ? (e + ((u64)1 << (n - 9))) >> (n - 8) : e << (8 - n);
    *shift      = n + 14;
    return d < 0 ? -(i64)av1_div_lut[f] : av1_div_lut[f];
}

/**
 * Divide by a power of two, rounded, a product that may need more than 64 bits.
 * @param v (i64)
 * @param factor (i64)
 * @param shift (int)
 * @return (i64)
 */
static i64 scale_down(i64 v, i64 factor, int shift) {
    const __int128 p = (__int128)v * factor, half = shift ? (__int128)1 << (shift - 1) : 0;
    return (i64)(p < 0 ? -((-p + half) >> shift) : (p + half) >> shift);
}

/**
 * Take a warp apart into two shears (section 7.11.3.6); false when it cannot be used.
 * @param m (const i32[6])
 * @param out (int[4])
 * @return (bool)
 */
bool av1_warp_shear(const i32 m[6], int out[4]) {
    if (m[2] <= 0)
        return false;
    int shift;
    const i64 factor = divisor(m[2], &shift);
    const i64 v = (i64)m[4] * (1 << 16), w = (i64)m[3] * m[4];
    const i64 raw[4] = {m[2] - (1 << 16), m[3], scale_down(v, factor, shift),
                        m[5] - scale_down(w, factor, shift) - (1 << 16)};
    for (int i = 0; i < 4; i++)
        out[i] = (int)round2_signed(CLAMP(raw[i], -32768, 32767), 6) * 64;
    return 4 * abs(out[0]) + 7 * abs(out[1]) < 1 << 16 &&
           4 * abs(out[2]) + 4 * abs(out[3]) < 1 << 16;
}

/**
 * Fit a warp to the motion around the block (section 7.11.3.8).
 * @param t (Av1Tile*)
 * @return (void)
 */
void av1_warp_estimate(Av1Tile* t) {
    i64 a00 = 0, a01 = 0, a11 = 0, bx[2] = {0, 0}, by[2] = {0, 0};
    const int mid_y = t->row * 4 + t->bh4 * 2 - 1, mid_x = t->col * 4 + t->bw4 * 2 - 1;
    const Mv mv   = t->b->mv[0];
    t->warp_valid = false;
#define PRODUCT(a, b) (((a) * (b) >> 2) + (a) + (b))
    for (int i = 0; i < t->samples_n; i++) {
        const int sy = t->samples[i][0] - mid_y * 8, sx = t->samples[i][1] - mid_x * 8;
        const int dy = t->samples[i][2] - mid_y * 8 - mv.y,
                  dx = t->samples[i][3] - mid_x * 8 - mv.x;
        if (abs(sx - dx) >= 256 || abs(sy - dy) >= 256)
            continue;
        a00 += PRODUCT(sx, sx) + 8;
        a01 += PRODUCT(sx, sy) + 4;
        a11 += PRODUCT(sy, sy) + 8;
        bx[0] += PRODUCT(sx, dx) + 8;
        bx[1] += PRODUCT(sy, dx) + 4;
        by[0] += PRODUCT(sx, dy) + 4;
        by[1] += PRODUCT(sy, dy) + 8;
    }
#undef PRODUCT
    const i64 det = a00 * a11 - a01 * a01;
    if (!det)
        return;
    int shift;
    i64 factor = divisor(det, &shift);
    shift -= 16;
    if (shift < 0) {
        factor *= (i64)1 << -shift;
        shift = 0;
    }
    const i64 p[4] = {a11 * bx[0] - a01 * bx[1], -a01 * bx[0] + a00 * bx[1],
                      a11 * by[0] - a01 * by[1], -a01 * by[0] + a00 * by[1]};
    for (int i = 0; i < 4; i++) {
        const i64 one = i == 0 || i == 3 ? 1 << 16 : 0, v = scale_down(p[i], factor, shift);
        t->warp[i + 2] = (i32)CLAMP(v, one - 8191, one + 8191);
    }
    const i64 vx =
        mv.x * (i64)8192 - (mid_x * (i64)(t->warp[2] - (1 << 16)) + mid_y * (i64)t->warp[3]);
    const i64 vy =
        mv.y * (i64)8192 - (mid_x * (i64)t->warp[4] + mid_y * (i64)(t->warp[5] - (1 << 16)));
    t->warp[0] = (i32)CLAMP(vx, -(1 << 23), (1 << 23) - 1);
    t->warp[1] = (i32)CLAMP(vy, -(1 << 23), (1 << 23) - 1);
    int shear[4];
    t->warp_valid = av1_warp_shear(t->warp, shear);
}

/**
 * Predict 8x8 samples whose middle lies at (x, y) with a warp (section 7.11.3.5).
 * @param t (Av1Tile*)
 * @param s (const Source*)
 * @param m (const i32[6])
 * @param shear (const int[4])
 * @param x (int)
 * @param y (int)
 * @param ss_x (int)
 * @param ss_y (int)
 * @param r (Rounding)
 * @param out (i32*)
 * @param stride (int)
 * @return (void)
 */
static void warp_8x8(Av1Tile* t, const Source* s, const i32 m[6], const int shear[4], int x, int y,
                     int ss_x, int ss_y, Rounding r, i32* out, int stride) {
    const i64 px = (i64)(x << ss_x), py = (i64)(y << ss_y);
    const i64 dx  = (m[2] * px + m[3] * py + m[0]) >> ss_x;
    const i64 dy  = (m[4] * px + m[5] * py + m[1]) >> ss_y;
    const i64 far = 1 << 20;
    const int ix = (int)CLAMP(dx >> 16, -far, far), iy = (int)CLAMP(dy >> 16, -far, far);
    const int fx = (int)(dx & 0xFFFF), fy = (int)(dy & 0xFFFF);
    i16 mid[15][8];
    ptrdiff_t step;
    const u16* in = fetch(t, s, ix - 7, iy - 7, 15, 15, &step);
    for (int i = 0; i < 15; i++)
        for (int k = 0; k < 8; k++) {
            const int at = fx + shear[0] * (k - 4) + shear[1] * (i - 7);
            const i8* c  = av1_warp_taps + (((at + 512) >> 10) + 64) * 8;
            int sum      = 0;
            for (int j = 0; j < 8; j++)
                sum += c[j] * in[i * step + k + j];
            mid[i][k] = (i16)((sum + (1 << (r.first - 1))) >> r.first);
        }
    for (int i = 0; i < 8; i++)
        for (int k = 0; k < 8; k++) {
            const int at = fy + shear[2] * (k - 4) + shear[3] * (i - 4);
            const i8* c  = av1_warp_taps + (((at + 512) >> 10) + 64) * 8;
            int sum      = 0;
            for (int j = 0; j < 8; j++)
                sum += c[j] * mid[i + j][k];
            out[i * stride + k] = (sum + (1 << (r.second - 1))) >> r.second;
        }
}

/**
 * Predict a block with a warp.
 * @param t (Av1Tile*)
 * @param plane (int)
 * @param x (int)
 * @param y (int)
 * @param w (int)
 * @param h (int)
 * @param ref (int)
 * @param m (const i32[6])
 * @param shear (const int[4])
 * @param r (Rounding)
 * @param out (i32*)
 * @return (void)
 */
static void predict_warped(Av1Tile* t, int plane, int x, int y, int w, int h, int ref,
                           const i32 m[6], const int shear[4], Rounding r, i32* out) {
    const Av1Frame* from = t->d->slot[t->h->ref_idx[ref - 1]];
    const int ss_x = plane ? t->f->ss_x : 0, ss_y = plane ? t->f->ss_y : 0;
    const Source s = {from->plane[plane], from->stride[plane], ((from->width + ss_x) >> ss_x) - 1,
                      ((from->height + ss_y) >> ss_y) - 1};
    for (int i = 0; i < h; i += 8)
        for (int k = 0; k < w; k += 8)
            warp_8x8(t, &s, m, shear, x + k + 4, y + i + 4, ss_x, ss_y, r, out + i * w + k, w);
}

enum { WEDGE_HORZ, WEDGE_VERT, WEDGE_27, WEDGE_63, WEDGE_117, WEDGE_153 };

enum { WEDGE_BYTES = 32 * 32 };

/**
 * Fill the masks of 64x64 for each direction, from which the others are cut.
 * @param m (u8[6][64][64])
 * @return (void)
 */
static void wedge_masters(u8 m[6][64][64]) {
    static const u8 odd[8]  = {1, 2, 6, 18, 37, 53, 60, 63},
                    even[8] = {1, 4, 11, 27, 46, 58, 62, 63};
    static const u8 vert[8] = {0, 2, 7, 21, 43, 57, 62, 64};
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            const int at        = CLAMP(x - (16 - (y + 1) / 2), 0, 63) - 28;
            const u8* edge      = y & 1 ? odd : even;
            m[WEDGE_63][y][x]   = at < 0 ? 0 : at > 7 ? 64 : edge[at];
            m[WEDGE_VERT][y][x] = x < 28 ? 0 : x > 35 ? 64 : vert[x - 28];
        }
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            const u8 v              = m[WEDGE_63][y][x];
            m[WEDGE_27][x][y]       = v;
            m[WEDGE_117][y][63 - x] = 64 - v;
            m[WEDGE_153][63 - x][y] = 64 - v;
            m[WEDGE_HORZ][x][y]     = m[WEDGE_VERT][y][x];
        }
}

/**
 * Make the masks of all block sizes, signs and numbers (section 7.11.3.11).
 * @return (u8*)
 */
static u8* wedge_table(void) {
    static const u8 book[3][16][3] = {{{2, 4, 4},
                                       {3, 4, 4},
                                       {4, 4, 4},
                                       {5, 4, 4},
                                       {0, 4, 2},
                                       {0, 4, 4},
                                       {0, 4, 6},
                                       {1, 4, 4},
                                       {2, 4, 2},
                                       {2, 4, 6},
                                       {5, 4, 2},
                                       {5, 4, 6},
                                       {3, 2, 4},
                                       {3, 6, 4},
                                       {4, 2, 4},
                                       {4, 6, 4}},
                                      {{2, 4, 4},
                                       {3, 4, 4},
                                       {4, 4, 4},
                                       {5, 4, 4},
                                       {1, 2, 4},
                                       {1, 4, 4},
                                       {1, 6, 4},
                                       {0, 4, 4},
                                       {2, 4, 2},
                                       {2, 4, 6},
                                       {5, 4, 2},
                                       {5, 4, 6},
                                       {3, 2, 4},
                                       {3, 6, 4},
                                       {4, 2, 4},
                                       {4, 6, 4}},
                                      {{2, 4, 4},
                                       {3, 4, 4},
                                       {4, 4, 4},
                                       {5, 4, 4},
                                       {0, 4, 2},
                                       {0, 4, 6},
                                       {1, 2, 4},
                                       {1, 6, 4},
                                       {2, 4, 2},
                                       {2, 4, 6},
                                       {5, 4, 2},
                                       {5, 4, 6},
                                       {3, 2, 4},
                                       {3, 6, 4},
                                       {4, 2, 4},
                                       {4, 6, 4}}};
    u8(*master)[64][64]            = xmalloc(6 * 64 * 64);
    u8* all                        = xcalloc(BLOCK_SIZES * 2 * 16, WEDGE_BYTES);
    wedge_masters(master);
    for (int size = BLOCK_8X8; size < BLOCK_SIZES; size++) {
        const int w = 4 * BW4(size), h = 4 * BH4(size);
        if (w > 32 || h > 32 || MIN(w, h) < 8)
            continue;
        for (int i = 0; i < 16; i++) {
            const u8* c  = book[h > w ? 0 : h < w ? 1 : 2][i];
            const int x0 = 32 - (c[1] * w >> 3), y0 = 32 - (c[2] * h >> 3);
            int sum = 0;
            for (int x = 0; x < w; x++)
                sum += master[c[0]][y0][x0 + x];
            for (int y = 1; y < h; y++)
                sum += master[c[0]][y0 + y][x0];
            const int flip = (sum + (w + h - 1) / 2) / (w + h - 1) < 32;
            for (int sign = 0; sign < 2; sign++) {
                u8* o = all + ((size * 2 + sign) * 16 + i) * WEDGE_BYTES;
                for (int y = 0; y < h; y++)
                    for (int x = 0; x < w; x++) {
                        const u8 v   = master[c[0]][y0 + y][x0 + x];
                        o[y * w + x] = sign == flip ? v : 64 - v;
                    }
            }
        }
    }
    free(master);
    return all;
}

/**
 * Fill t->mask, w samples a row, for the way two predictions of the block are mixed.
 * @param t (Av1Tile*)
 * @param plane (int)
 * @param w (int)
 * @param h (int)
 * @param r (Rounding)
 * @return (void)
 */
static void find_mask(Av1Tile* t, int plane, int w, int h, Rounding r) {
    if (t->compound_type == COMPOUND_WEDGE && !plane) {
        if (!t->d->wedge)
            t->d->wedge = wedge_table();
        memcpy(t->mask,
               t->d->wedge + ((t->size * 2 + t->wedge_sign) * 16 + t->wedge_index) * WEDGE_BYTES,
               (size_t)w * (size_t)h);
    } else if (t->compound_type == COMPOUND_DIFFWTD && !plane) {
        const int shift = t->f->depth - 8 + r.post;
        for (int i = 0; i < w * h; i++) {
            const int diff = abs(t->pred[0][i] - t->pred[1][i]);
            const int m    = MIN(64, 38 + ROUND2(diff, shift) / 16);
            t->mask[i]     = (u8)(t->mask_type ? 64 - m : m);
        }
    } else if (t->compound_type == COMPOUND_INTRA) {
        const int scale = 128 / MAX(h, w);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const int at       = t->interintra_mode == 1   ? y
                                     : t->interintra_mode == 2 ? x
                                                               : MIN(x, y);
                t->mask[y * w + x] = t->interintra_mode ? av1_ii_weights[at * scale] : 32;
            }
    }
}

/**
 * Return the weight of the first prediction at a place; stride: of the mask.
 * @param m (const u8*)
 * @param stride (int)
 * @param x (int)
 * @param y (int)
 * @param ss_x (int)
 * @param ss_y (int)
 * @return (int)
 */
static inline int mask_at(const u8* m, int stride, int x, int y, int ss_x, int ss_y) {
    if (!ss_x)
        return m[y * stride + x];
    const u8* a = m + (y << ss_y) * stride + 2 * x;
    if (!ss_y)
        return (a[0] + a[1] + 1) >> 1;
    return (a[0] + a[1] + a[stride] + a[stride + 1] + 2) >> 2;
}

/**
 * Mix two predictions, or one with the intra prediction that is there, by the mask.
 * @param t (Av1Tile*)
 * @param plane (int)
 * @param o (u16*)
 * @param stride (ptrdiff_t)
 * @param w (int)
 * @param h (int)
 * @param r (Rounding)
 * @return (void)
 */
static void blend_mask(Av1Tile* t, int plane, u16* o, ptrdiff_t stride, int w, int h, Rounding r) {
    const bool own = !plane || t->compound_type == COMPOUND_INTRA;
    const int ss_x = own ? 0 : t->f->ss_x, ss_y = own ? 0 : t->f->ss_y;
    const int max = (1 << t->f->depth) - 1;
    for (int y = 0; y < h; y++, o += stride)
        for (int x = 0; x < w; x++) {
            const int m = mask_at(t->mask, w << ss_x, x, y, ss_x, ss_y), a = t->pred[0][y * w + x];
            if (t->interintra) {
                const int inter = clip_sample(ROUND2(a, r.post), max);
                o[x]            = (u16)((m * o[x] + (64 - m) * inter + 32) >> 6);
            } else {
                const int sum = m * a + (64 - m) * t->pred[1][y * w + x];
                o[x]          = clip_sample(ROUND2(sum, 6 + r.post), max);
            }
        }
}

/**
 * Return the weights of two predictions by how far away their frames are.
 * @param t (const Av1Tile*)
 * @param b (const Av1Block*)
 * @param out (int[2])
 * @return (void)
 */
static void distance_weights(const Av1Tile* t, const Av1Block* b, int out[2]) {
    static const u8 weight[3][2] = {{2, 3}, {2, 5}, {2, 7}};
    static const u8 lookup[4][2] = {{9, 7}, {11, 5}, {12, 4}, {13, 3}};
    int dist[2];
    for (int i = 0; i < 2; i++)
        dist[i] = MIN(abs(av1_distance(t->s, t->f->orders[b->ref[i]], t->h->order)), 31);
    const int d0 = dist[1], d1 = dist[0], order = d0 <= d1;
    int i = 3;
    if (d0 && d1)
        for (i = 0; i < 3; i++) {
            const int a = d0 * weight[i][order], c = d1 * weight[i][!order];
            if (order ? a > c : a < c)
                break;
        }
    out[0] = lookup[i][order];
    out[1] = lookup[i][!order];
}

/**
 * Mix the prediction with those that the blocks around would make (section 7.11.3.9).
 * @param t (Av1Tile*)
 * @param plane (int)
 * @param w (int)
 * @param h (int)
 * @param left (bool)
 * @return (void)
 */
static void overlap(Av1Tile* t, int plane, int w, int h, bool left) {
    static const u8 masks[64] = {0,  0,  45, 64, 39, 50, 59, 64, 36, 42, 48, 53, 57, 61, 64, 64,
                                 34, 37, 40, 43, 46, 49, 52, 54, 56, 58, 60, 61, 64, 64, 64, 64,
                                 33, 35, 36, 38, 40, 41, 43, 44, 45, 47, 48, 50, 51, 52, 53, 55,
                                 56, 57, 58, 59, 60, 60, 61, 62, 64, 64, 64, 64, 64, 64, 64, 64};
    const Av1Frame* f         = t->f;
    const int ss_x = plane ? f->ss_x : 0, ss_y = plane ? f->ss_y : 0, max = (1 << f->depth) - 1;
    const int start = left ? t->row : t->col, size4 = left ? t->bh4 : t->bw4;
    const int end    = MIN(left ? f->mi_rows : f->mi_cols, start + size4);
    const int most   = MIN(4, left ? av1_bh_log2[t->size] : av1_bw_log2[t->size]);
    const Rounding r = rounding(f->depth, false);
    int n            = 0;
    for (int at = start; n < most && at < end;) {
        const Av1Block* c = left ? av1_at(t, at | 1, t->col - 1) : av1_at(t, t->row - 1, at | 1);
        const int far = left ? BH4(c->size) : BW4(c->size), step = CLAMP(far, 2, 16);
        if (c->ref[0] > INTRA_FRAME) {
            n++;
            const int pw = left ? MIN(w >> 1, 32 >> ss_x) : MIN(w, step * 4 >> ss_x);
            const int ph = left ? MIN(h, step * 4 >> ss_y) : MIN(h >> 1, 32 >> ss_y);
            const int x = (left ? t->col : at) * 4 >> ss_x, y = (left ? at : t->row) * 4 >> ss_y;
            const u8* mask = masks + (left ? pw : ph);
            i32* in        = t->pred[1];
            predict_moved(t, plane, x, y, pw, ph, c->ref[0], c->mv[0], c->filter, r, in);
            u16* o = f->plane[plane] + y * f->stride[plane] + x;
            for (int i = 0; i < ph; i++, o += f->stride[plane])
                for (int k = 0; k < pw; k++) {
                    const int m = mask[left ? k : i];
                    o[k] =
                        (u16)((m * o[k] + (64 - m) * clip_sample(in[i * pw + k], max) + 32) >> 6);
                }
        }
        at += step;
    }
}

/**
 * Write the prediction of a block that needs no mask.
 * @param t (Av1Tile*)
 * @param o (u16*)
 * @param stride (ptrdiff_t)
 * @param w (int)
 * @param h (int)
 * @param from (const Av1Block*)
 * @param compound (bool)
 * @param r (Rounding)
 * @return (void)
 */
static void store(Av1Tile* t, u16* o, ptrdiff_t stride, int w, int h, const Av1Block* from,
                  bool compound, Rounding r) {
    const int max = (1 << t->f->depth) - 1, n = w * h;
    const i32 *a = t->pred[0], *b = t->pred[1];
    int weight[2] = {1, 1}, shift = 1 + r.post;
    if (!compound) {
        for (int i = 0; i < n; i++)
            o[i / w * stride + i % w] = clip_sample(a[i], max);
        return;
    }
    if (t->compound_type == COMPOUND_DISTANCE) {
        distance_weights(t, from, weight);
        shift = 4 + r.post;
    }
    const int half = 1 << (shift - 1), wa = weight[0], wb = weight[1];
    for (int y = 0; y < h; y++, o += stride, a += w, b += w)
        for (int x = 0; x < w; x++)
            o[x] = clip_sample((a[x] * wa + b[x] * wb + half) >> shift, max);
}

/**
 * Return the warp that a part of a block is predicted with, or NULL.
 * @param t (const Av1Tile*)
 * @param ref (int)
 * @param w (int)
 * @param h (int)
 * @return (const i32*)
 */
static const i32* warp_of(const Av1Tile* t, int ref, int w, int h) {
    const int mode = t->b->y_mode;
    if (w < 8 || h < 8 || t->h->integer_mv || t->intrabc)
        return NULL;
    if (t->motion_mode == MOTION_WARP && t->warp_valid)
        return t->warp;
    const bool global = mode == GLOBALMV || mode == GLOBAL_GLOBALMV;
    return global && t->h->gm_type[ref] > GM_TRANSLATION && !av1_scaled(t, ref) ? t->f->gm[ref]
                                                                                : NULL;
}

/**
 * Predict a part of a plane with the motion of a block (section 7.11.3.1).
 * @param t (Av1Tile*)
 * @param plane (int)
 * @param x (int)
 * @param y (int)
 * @param w (int)
 * @param h (int)
 * @param from (const Av1Block*)
 * @return (void)
 */
void av1_predict_inter(Av1Tile* t, int plane, int x, int y, int w, int h, const Av1Block* from) {
    const Av1Frame* f   = t->f;
    const bool compound = from->ref[1] > INTRA_FRAME;
    const Rounding r    = rounding(f->depth, compound);
    if (!plane && t->motion_mode == MOTION_WARP)
        av1_warp_estimate(t);
    for (int i = 0; i < 1 + compound; i++) {
        const int ref = from->ref[i];
        const i32* m  = warp_of(t, ref, w, h);
        int shear[4];
        if (m && av1_warp_shear(m, shear))
            predict_warped(t, plane, x, y, w, h, ref, m, shear, r, t->pred[i]);
        else
            predict_moved(t, plane, x, y, w, h, t->intrabc ? INTRA_FRAME : ref, from->mv[i],
                          from->filter, r, t->pred[i]);
    }
    u16* o                 = f->plane[plane] + y * f->stride[plane] + x;
    const ptrdiff_t stride = f->stride[plane];
    if (t->compound_type == COMPOUND_WEDGE || t->compound_type == COMPOUND_DIFFWTD ||
        t->compound_type == COMPOUND_INTRA) {
        find_mask(t, plane, w, h, r);
        blend_mask(t, plane, o, stride, w, h, r);
    } else
        store(t, o, stride, w, h, from, compound, r);
    if (t->motion_mode != MOTION_OBMC)
        return;
    if (t->up && av1_plane_size(t->size, plane ? f->ss_x : 0, plane ? f->ss_y : 0) >= BLOCK_8X8)
        overlap(t, plane, w, h, false);
    if (t->left)
        overlap(t, plane, w, h, true);
}
