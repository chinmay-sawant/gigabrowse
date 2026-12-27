#include "av1.h"

typedef struct Edge {
    u16 above[16 + 2 * 128 + 32], left[16 + 2 * 128 + 32];
} Edge;

/**
 * Collect the samples above and to the left of a block.
 * @param t (const Av1Tile*)
 * @param q (const Av1Intra*)
 * @param above (u16*)
 * @param left (u16*)
 * @return (void)
 */
static void find_edges(const Av1Tile* t, const Av1Intra* q, u16* above, u16* left) {
    const Av1Frame* f = t->f;
    const int p = q->plane, w = 1 << q->w_log2, h = 1 << q->h_log2, n = w + h;
    const ptrdiff_t stride = f->stride[p];
    const u16* at          = f->plane[p] + q->y * stride + q->x;
    const int max_x        = (f->mi_cols * 4 >> (p ? f->ss_x : 0)) - 1;
    const int max_y        = (f->mi_rows * 4 >> (p ? f->ss_y : 0)) - 1;
    const int mid          = 1 << (f->depth - 1);
    if (q->have_above) {
        const int there = MIN(max_x - q->x + 1, q->above_right ? 2 * w : w), seen = MIN(there, n);
        memcpy(above, at - stride, (size_t)seen * sizeof *above);
        for (int i = seen; i < n; i++)
            above[i] = above[seen - 1];
    } else
        for (int i = 0; i < n; i++)
            above[i] = q->have_left ? at[-1] : (u16)(mid - 1);
    if (q->have_left) {
        const int there = MIN(max_y - q->y + 1, q->below_left ? 2 * h : h), seen = MIN(there, n);
        for (int i = 0; i < n; i++)
            left[i] = i < seen ? at[i * stride - 1] : left[seen - 1];
    } else
        for (int i = 0; i < n; i++)
            left[i] = q->have_above ? at[-stride] : (u16)(mid + 1);
    above[-1] = left[-1] = q->have_above  ? at[-stride - q->have_left]
                           : q->have_left ? at[-1]
                                          : (u16)mid;
}

/**
 * Predict each sample from the neighbour that is nearest to left + above - corner.
 * @param o (u16*)
 * @param stride (ptrdiff_t)
 * @param w (int)
 * @param h (int)
 * @param above (const u16*)
 * @param left (const u16*)
 * @return (void)
 */
static void paeth(u16* o, ptrdiff_t stride, int w, int h, const u16* above, const u16* left) {
    const int corner = above[-1];
    for (int y = 0; y < h; y++, o += stride)
        for (int x = 0; x < w; x++) {
            const int base = above[x] + left[y] - corner;
            const int pl = abs(base - left[y]), pt = abs(base - above[x]), pc = abs(base - corner);
            o[x] = pl <= pt && pl <= pc ? left[y] : pt <= pc ? above[x] : (u16)corner;
        }
}

/**
 * Fill with the mean of the neighbours.
 * @param o (u16*)
 * @param stride (ptrdiff_t)
 * @param q (const Av1Intra*)
 * @param above (const u16*)
 * @param left (const u16*)
 * @param depth (int)
 * @return (void)
 */
static void mean(u16* o, ptrdiff_t stride, const Av1Intra* q, const u16* above, const u16* left,
                 int depth) {
    const int w = 1 << q->w_log2, h = 1 << q->h_log2;
    u32 sum = 0, n = 0, v = 1u << (depth - 1);
    for (int i = 0; q->have_left && i < h; i++)
        sum += left[i];
    for (int i = 0; q->have_above && i < w; i++)
        sum += above[i];
    n = (u32)((q->have_left ? h : 0) + (q->have_above ? w : 0));
    if (n)
        v = (sum + n / 2) / n;
    for (int y = 0; y < h; y++, o += stride)
        for (int x = 0; x < w; x++)
            o[x] = (u16)v;
}

/**
 * Blend from the neighbours to the far corners.
 * @param o (u16*)
 * @param stride (ptrdiff_t)
 * @param q (const Av1Intra*)
 * @param above (const u16*)
 * @param left (const u16*)
 * @return (void)
 */
static void smooth(u16* o, ptrdiff_t stride, const Av1Intra* q, const u16* above, const u16* left) {
    static const u8 weights[4 + 8 + 16 + 32 + 64] = {
        255, 149, 85,  64,  255, 197, 146, 105, 73,  50,  37,  32,  255, 225, 196, 170, 145, 123,
        102, 84,  68,  54,  43,  33,  26,  20,  17,  16,  255, 240, 225, 210, 196, 182, 169, 157,
        145, 133, 122, 111, 101, 92,  83,  74,  66,  59,  52,  45,  39,  34,  29,  25,  21,  17,
        14,  12,  10,  9,   8,   8,   255, 248, 240, 233, 225, 218, 210, 203, 196, 189, 182, 176,
        169, 163, 156, 150, 144, 138, 133, 127, 121, 116, 111, 106, 101, 96,  91,  86,  82,  77,
        73,  69,  65,  61,  57,  54,  50,  47,  44,  41,  38,  35,  32,  29,  27,  25,  22,  20,
        18,  16,  15,  13,  12,  10,  9,   8,   7,   6,   6,   5,   5,   4,   4,   4};
    const int w = 1 << q->w_log2, h = 1 << q->h_log2;
    const u8 *wx = weights + w - 4, *wy = weights + h - 4;
    const u32 right = above[w - 1], bottom = left[h - 1];
    for (int y = 0; y < h; y++, o += stride)
        for (int x = 0; x < w; x++) {
            const u32 down   = wy[y] * (u32)above[x] + (256u - wy[y]) * bottom;
            const u32 across = wx[x] * (u32)left[y] + (256u - wx[x]) * right;
            o[x]             = (u16)(q->mode == SMOOTH_PRED     ? (down + across + 256) >> 9
                                     : q->mode == SMOOTH_V_PRED ? (down + 128) >> 8
                                                                : (across + 128) >> 8);
        }
}

/**
 * Predict 4x2 samples at a time from the 7 around them.
 * @param o (u16*)
 * @param stride (ptrdiff_t)
 * @param w (int)
 * @param h (int)
 * @param above (const u16*)
 * @param left (const u16*)
 * @param taps (const i8*)
 * @param max (int)
 * @return (void)
 */
static void recursive(u16* o, ptrdiff_t stride, int w, int h, const u16* above, const u16* left,
                      const i8* taps, int max) {
    for (int y = 0; y < h; y += 2)
        for (int x = 0; x < w; x += 4) {
            u16 *at = o + y * stride + x, p[7];
            for (int i = 0; i < 5; i++)
                p[i] = !y ? above[x + i - 1] : !x && !i ? left[y - 1] : at[i - 1 - stride];
            p[5] = x ? at[-1] : left[y];
            p[6] = x ? at[stride - 1] : left[y + 1];
            for (int i = 0; i < 8; i++) {
                int sum = 0;
                for (int k = 0; k < 7; k++)
                    sum += taps[i * 7 + k] * p[k];
                at[(i >> 2) * stride + (i & 3)] = clip_sample((int)round2_signed(sum, 4), max);
            }
        }
}

/**
 * Tell whether a neighbour is predicted by blending.
 * @param t (const Av1Tile*)
 * @param row (int)
 * @param col (int)
 * @param plane (int)
 * @return (bool)
 */
static bool is_smooth(const Av1Tile* t, int row, int col, int plane) {
    const Av1Block* b = av1_at(t, row, col);
    if (plane && b->ref[0] > INTRA_FRAME)
        return false;
    const int mode = plane ? b->uv_mode : b->y_mode;
    return mode >= SMOOTH_PRED && mode <= SMOOTH_H_PRED;
}

/**
 * Tell whether the block above or to the left is predicted by blending.
 * @param t (const Av1Tile*)
 * @param plane (int)
 * @return (bool)
 */
static bool smooth_near(const Av1Tile* t, int plane) {
    const int ss_x = plane ? t->f->ss_x : 0, ss_y = plane ? t->f->ss_y : 0;
    if (plane ? t->up_uv : t->up != NULL) {
        const int row = t->row - 1 - (ss_y && (t->row & 1)), col = t->col + (ss_x && !(t->col & 1));
        if (is_smooth(t, row, col, plane))
            return true;
    }
    if (!(plane ? t->left_uv : t->left != NULL))
        return false;
    const int row = t->row + (ss_y && !(t->row & 1)), col = t->col - 1 - (ss_x && (t->col & 1));
    return is_smooth(t, row, col, plane);
}

/**
 * Return how strongly an edge is filtered.
 * @param size (int)
 * @param smooth (bool)
 * @param d (int)
 * @return (int)
 */
static int edge_strength(int size, bool smooth, int d) {
    d = abs(d);
    if (smooth) {
        if (size <= 8)
            return d >= 64 ? 2 : d >= 40;
        if (size <= 16)
            return d >= 48 ? 2 : d >= 20;
        return size > 24 || d >= 4 ? 3 : 0;
    }
    if (size <= 8)
        return d >= 56;
    if (size <= 16)
        return d >= 40;
    if (size <= 24)
        return d >= 32 ? 3 : d >= 16 ? 2 : d >= 8;
    if (size <= 32)
        return d >= 32 ? 3 : d >= 4 ? 2 : 1;
    return 3;
}

/**
 * Smooth an edge of n samples, which starts with the corner.
 * @param e (u16*)
 * @param n (int)
 * @param strength (int)
 * @return (void)
 */
static void filter_edge(u16* e, int n, int strength) {
    static const u8 kernel[3][5] = {{0, 4, 8, 4, 0}, {0, 5, 6, 5, 0}, {2, 4, 4, 4, 2}};
    u16 in[2 * 64 + 1 + 4];
    if (!strength)
        return;
    memcpy(in + 2, e, (size_t)n * sizeof *e);
    in[0] = in[1] = e[0];
    in[n + 2] = in[n + 3] = e[n - 1];
    for (int i = 1; i < n; i++) {
        int sum = 8;
        for (int k = 0; k < 5; k++)
            sum += kernel[strength - 1][k] * in[i + k];
        e[i] = (u16)(sum >> 4);
    }
}

/**
 * Double the samples of an edge; e is where n of them start, behind the corner.
 * @param e (u16*)
 * @param n (int)
 * @param max (int)
 * @return (void)
 */
static void upsample(u16* e, int n, int max) {
    u16 in[2 * 16 + 3];
    in[0] = e[-1];
    memcpy(in + 1, e - 1, (size_t)(n + 1) * sizeof *e);
    in[n + 2] = e[n - 1];
    e[-2]     = in[0];
    for (int i = 0; i < n; i++) {
        const int s  = -in[i] + 9 * in[i + 1] + 9 * in[i + 2] - in[i + 3];
        e[2 * i - 1] = clip_sample((s + 8) >> 4, max);
        e[2 * i]     = in[i + 2];
    }
}

/**
 * Tell whether an edge is doubled.
 * @param size (int)
 * @param smooth (bool)
 * @param d (int)
 * @return (bool)
 */
static bool wants_upsample(int size, bool smooth, int d) {
    d = abs(d);
    return d > 0 && d < 40 && size <= (smooth ? 8 : 16);
}

/**
 * Mix two neighbours of an edge; at: in 64ths, or 32nds when it is doubled.
 * @param e (const u16*)
 * @param at (int)
 * @param doubled (bool)
 * @return (u16)
 */
static inline u16 between(const u16* e, int at, bool doubled) {
    const int base = at >> (6 - doubled), shift = (at * (1 << doubled) >> 1) & 31;
    return (u16)((e[base] * (32 - shift) + e[base + 1] * shift + 16) >> 5);
}

/**
 * Filter the edges as the direction asks and tell which of them are doubled.
 * @param t (const Av1Tile*)
 * @param q (const Av1Intra*)
 * @param angle (int)
 * @param above (u16*)
 * @param left (u16*)
 * @param doubled (bool[2])
 * @return (void)
 */
static void prepare_edges(const Av1Tile* t, const Av1Intra* q, int angle, u16* above, u16* left,
                          bool doubled[2]) {
    const Av1Frame* f = t->f;
    const int w = 1 << q->w_log2, h = 1 << q->h_log2, p = q->plane, max = (1 << f->depth) - 1;
    const int max_x = (f->mi_cols * 4 >> (p ? f->ss_x : 0)) - 1;
    const int max_y = (f->mi_rows * 4 >> (p ? f->ss_y : 0)) - 1;
    const bool soft = smooth_near(t, p);
    if (angle > 90 && angle < 180 && w + h >= 24)
        above[-1] = left[-1] = (u16)((left[0] * 5 + above[-1] * 6 + above[0] * 5 + 8) >> 4);
    if (q->have_above)
        filter_edge(above - 1, MIN(w, max_x - q->x + 1) + (angle < 90 ? h : 0) + 1,
                    edge_strength(w + h, soft, angle - 90));
    if (q->have_left)
        filter_edge(left - 1, MIN(h, max_y - q->y + 1) + (angle > 180 ? w : 0) + 1,
                    edge_strength(w + h, soft, angle - 180));
    doubled[0] = wants_upsample(w + h, soft, angle - 90);
    doubled[1] = wants_upsample(w + h, soft, angle - 180);
    if (doubled[0])
        upsample(above, w + (angle < 90 ? h : 0), max);
    if (doubled[1])
        upsample(left, h + (angle > 180 ? w : 0), max);
}

/**
 * Predict along a direction.
 * @param t (const Av1Tile*)
 * @param o (u16*)
 * @param stride (ptrdiff_t)
 * @param q (const Av1Intra*)
 * @param above (u16*)
 * @param left (u16*)
 * @return (void)
 */
static void directed(const Av1Tile* t, u16* o, ptrdiff_t stride, const Av1Intra* q, u16* above,
                     u16* left) {
    static const u8 angles[9] = {0, 90, 180, 45, 135, 113, 157, 203, 67};
    const int w = 1 << q->w_log2, h = 1 << q->h_log2;
    const int angle = angles[q->mode] + t->angle[q->plane > 0] * 3;
    bool doubled[2] = {false, false};
    if (t->s->edge_filter && angle != 90 && angle != 180)
        prepare_edges(t, q, angle, above, left, doubled);
    const int up = doubled[0], le = doubled[1];
    if (angle < 90) {
        const int dx = av1_dr[angle], last = (w + h - 1) << up;
        for (int y = 0; y < h; y++, o += stride)
            for (int x = 0; x < w; x++) {
                const int at = (y + 1) * dx + (x << 6);
                o[x]         = at >> (6 - up) < last ? between(above, at, up) : above[last];
            }
    } else if (angle > 90 && angle < 180) {
        const int dx = av1_dr[180 - angle], dy = av1_dr[angle - 90];
        for (int y = 0; y < h; y++, o += stride)
            for (int x = 0; x < w; x++) {
                const int at = (x << 6) - (y + 1) * dx, down = (y << 6) - (x + 1) * dy;
                o[x] =
                    at >> (6 - up) >= -(1 << up) ? between(above, at, up) : between(left, down, le);
            }
    } else if (angle > 180) {
        const int dy = av1_dr[270 - angle];
        for (int y = 0; y < h; y++, o += stride)
            for (int x = 0; x < w; x++)
                o[x] = between(left, (x + 1) * dy + (y << 6), le);
    } else
        for (int y = 0; y < h; y++, o += stride)
            for (int x = 0; x < w; x++)
                o[x] = angle == 90 ? above[x] : left[y];
}

/**
 * Predict a transform block from the samples around it.
 * @param t (Av1Tile*)
 * @param q (const Av1Intra*)
 * @return (void)
 */
void av1_predict_intra(Av1Tile* t, const Av1Intra* q) {
    Edge e;
    const Av1Frame* f = t->f;
    const int w = 1 << q->w_log2, h = 1 << q->h_log2, max = (1 << f->depth) - 1;
    u16 *above = e.above + 16, *left = e.left + 16;
    u16* o                 = f->plane[q->plane] + q->y * f->stride[q->plane] + q->x;
    const ptrdiff_t stride = f->stride[q->plane];
    find_edges(t, q, above, left);
    if (!q->plane && t->use_filter_intra)
        recursive(o, stride, w, h, above, left, av1_intra_taps + t->filter_intra_mode * 56, max);
    else if (q->mode >= V_PRED && q->mode <= D67_PRED)
        directed(t, o, stride, q, above, left);
    else if (q->mode == DC_PRED)
        mean(o, stride, q, above, left, f->depth);
    else if (q->mode == PAETH_PRED)
        paeth(o, stride, w, h, above, left);
    else
        smooth(o, stride, q, above, left);
}

/**
 * Fill a transform block with the colours of the palette.
 * @param t (Av1Tile*)
 * @param plane (int)
 * @param x (int)
 * @param y (int)
 * @param x4 (int)
 * @param y4 (int)
 * @param tx (int)
 * @return (void)
 */
void av1_predict_palette(Av1Tile* t, int plane, int x, int y, int x4, int y4, int tx) {
    const Av1Frame* f = t->f;
    const u16* colors = t->b->pal[plane];
    u16* o            = f->plane[plane] + y * f->stride[plane] + x;
    for (int i = 0; i < TXH(tx); i++, o += f->stride[plane]) {
        const u8* map = t->color_map[plane > 0][y4 * 4 + i] + x4 * 4;
        for (int k = 0; k < TXW(tx); k++)
            o[k] = colors[map[k]];
    }
}

/**
 * Add to a chroma block what the luma of the same place varies.
 * @param t (Av1Tile*)
 * @param plane (int)
 * @param x (int)
 * @param y (int)
 * @param tx (int)
 * @return (void)
 */
void av1_predict_cfl(Av1Tile* t, int plane, int x, int y, int tx) {
    const Av1Frame* f = t->f;
    const int w = TXW(tx), h = TXH(tx), ss_x = f->ss_x, ss_y = f->ss_y;
    const int alpha = t->cfl_alpha[plane - 1], max = (1 << f->depth) - 1;
    i32 luma[32 * 32], sum                         = 0;
    for (int i = 0; i < h; i++) {
        const int ly  = MIN((y + i) << ss_y, t->max_luma_h - (1 << ss_y));
        const u16* in = f->plane[0] + ly * f->stride[0];
        for (int k = 0; k < w; k++) {
            const int lx = MIN((x + k) << ss_x, t->max_luma_w - (1 << ss_x));
            int v        = in[lx];
            if (ss_x)
                v += in[lx + 1];
            if (ss_y)
                v += in[lx + f->stride[0]] + (ss_x ? in[lx + f->stride[0] + 1] : 0);
            luma[i * w + k] = v << (3 - ss_x - ss_y);
            sum += luma[i * w + k];
        }
    }
    const int bits = av1_tw_log2[tx] + av1_th_log2[tx], average = (sum + (1 << (bits - 1))) >> bits;
    u16* o = f->plane[plane] + y * f->stride[plane] + x;
    for (int i = 0; i < h; i++, o += f->stride[plane])
        for (int k = 0; k < w; k++)
            o[k] =
                clip_sample(o[k] + (int)round2_signed(alpha * (luma[i * w + k] - average), 6), max);
}
