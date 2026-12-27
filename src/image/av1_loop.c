#include "av1.h"

typedef struct Strength {
    int limit, blimit, thresh, one, depth;
} Strength;

/**
 * Return the filter level of a block for an edge (section 7.14.4).
 * @param d (const Av1Decoder*)
 * @param b (const Av1Block*)
 * @param plane (int)
 * @param pass (int)
 * @return (int)
 */
static int filter_level(const Av1Decoder* d, const Av1Block* b, int plane, int pass) {
    const Av1Head* h = &d->h;
    const int i      = plane ? plane + 1 : pass;
    int level        = b->delta_lf[h->delta_lf_multi ? i : 0] + h->lf_level[i];
    level            = CLAMP(level, 0, 63);
    if (av1_feature(d, b->segment, SEG_ALT_LF + i)) {
        level += d->cur->seg.data[b->segment][SEG_ALT_LF + i];
        level = CLAMP(level, 0, 63);
    }
    if (h->lf_deltas) {
        const int scale = 1 << (level >> 5);
        level += d->cur->lf.ref[b->ref[0]] * scale;
        if (b->ref[0] != INTRA_FRAME)
            level += d->cur->lf.mode[b->y_mode >= NEARESTMV && b->y_mode != GLOBALMV &&
                                     b->y_mode != GLOBAL_GLOBALMV] *
                     scale;
        level = CLAMP(level, 0, 63);
    }
    return level;
}

/**
 * Change up to two samples on each side of an edge.
 * @param q (u16*)
 * @param s (ptrdiff_t)
 * @param hev (bool)
 * @param depth (int)
 * @return (void)
 */
static void narrow(u16* q, ptrdiff_t s, bool hev, int depth) {
    const int half = 1 << (depth - 1), low = -half, high = half - 1;
    const int p1 = q[-2 * s] - half, p0 = q[-s] - half, q0 = q[0] - half, q1 = q[s] - half;
    int f = hev ? CLAMP(p1 - q1, low, high) : 0;
    f += 3 * (q0 - p0);
    f            = CLAMP(f, low, high);
    const int f1 = MIN(f + 4, high) >> 3, f2 = MIN(f + 3, high) >> 3;
    q[0]  = (u16)(CLAMP(q0 - f1, low, high) + half);
    q[-s] = (u16)(CLAMP(p0 + f2, low, high) + half);
    if (hev)
        return;
    const int f3 = (f1 + 1) >> 1;
    q[s]         = (u16)(CLAMP(q1 - f3, low, high) + half);
    q[-2 * s]    = (u16)(CLAMP(p1 + f3, low, high) + half);
}

/**
 * Smooth n samples on each side of an edge in a flat area.
 * @param q (u16*)
 * @param s (ptrdiff_t)
 * @param n (int)
 * @param bits (int)
 * @param middle (bool)
 * @return (void)
 */
static void wide(u16* q, ptrdiff_t s, int n, int bits, bool middle) {
    int v[14], f[12];
    for (int i = -n - 1; i <= n; i++)
        v[i + n + 1] = q[i * s];
    for (int i = -n; i < n; i++) {
        int sum = 1 << (bits - 1);
        for (int k = -n; k <= n; k++) {
            const int at = CLAMP(i + k, -n - 1, n);
            sum += v[at + n + 1] * (abs(k) <= middle ? 2 : 1);
        }
        f[i + n] = sum >> bits;
    }
    for (int i = -n; i < n; i++)
        q[i * s] = (u16)f[i + n];
}

/**
 * Tell whether samples a to b on both sides are as good as the ones at the edge.
 * @param q (const u16*)
 * @param s (ptrdiff_t)
 * @param a (int)
 * @param b (int)
 * @param one (int)
 * @return (bool)
 */
static bool flat(const u16* q, ptrdiff_t s, int a, int b, int one) {
    for (int i = a; i <= b; i++)
        if (abs(q[i * s] - q[0]) > one || abs(q[(-1 - i) * s] - q[-s]) > one)
            return false;
    return true;
}

/**
 * Filter across an edge at one sample of it; size: 4, 8 or 16 (section 7.14.6).
 * @param q (u16*)
 * @param s (ptrdiff_t)
 * @param size (int)
 * @param chroma (bool)
 * @param k (const Strength*)
 * @return (void)
 */
static void filter_sample(u16* q, ptrdiff_t s, int size, bool chroma, const Strength* k) {
    const int p1 = q[-2 * s], p0 = q[-s], q0 = q[0], q1 = q[s];
    const int len = size == 4 ? 4 : chroma ? 6 : size;
    if (abs(p1 - p0) > k->limit || abs(q1 - q0) > k->limit ||
        abs(p0 - q0) * 2 + abs(p1 - q1) / 2 > k->blimit)
        return;
    if (len >= 6 && (abs(q[-3 * s] - p1) > k->limit || abs(q[2 * s] - q1) > k->limit))
        return;
    if (len >= 8 && (abs(q[-4 * s] - q[-3 * s]) > k->limit || abs(q[3 * s] - q[2 * s]) > k->limit))
        return;
    if (size == 4 || !flat(q, s, 1, chroma ? 2 : 3, k->one))
        narrow(q, s, abs(p1 - p0) > k->thresh || abs(q1 - q0) > k->thresh, k->depth);
    else if (size == 8 || !flat(q, s, 4, 6, k->one))
        wide(q, s, chroma ? 2 : 3, 3, chroma);
    else
        wide(q, s, 6, 4, true);
}

/**
 * Filter the edge before a unit of 4 samples (section 7.14.2); row and col in units of luma.
 * @param d (const Av1Decoder*)
 * @param plane (int)
 * @param pass (int)
 * @param row (int)
 * @param col (int)
 * @return (void)
 */
static void filter_edge(const Av1Decoder* d, int plane, int pass, int row, int col) {
    const Av1Frame* f = d->cur;
    const int ss_x = plane ? f->ss_x : 0, ss_y = plane ? f->ss_y : 0;
    const int x = col * 4 >> ss_x, y = row * 4 >> ss_y;
    row |= ss_y;
    col |= ss_x;
    const Av1Block* b = d->mi[row * d->mi_stride + col];
    const u8* tx      = d->lf_tx[plane > 0] + (row >> ss_y) * d->mi_stride + (col >> ss_x);
    const int size    = pass ? TXH(*tx) : TXW(*tx);
    if ((pass ? y : x) & (size - 1))
        return;
    const int before_row   = pass ? row - (1 << ss_y) : row,
              before_col   = pass ? col : col - (1 << ss_x);
    const Av1Block* before = d->mi[before_row * d->mi_stride + before_col];
    if (b->skip && b->ref[0] > INTRA_FRAME) {
        const int in_plane = av1_plane_size(b->size, ss_x, ss_y);
        if ((pass ? y : x) & (4 * (pass ? BH4(in_plane) : BW4(in_plane)) - 1))
            return;
    }
    int level = filter_level(d, b, plane, pass);
    if (!level)
        level = filter_level(d, before, plane, pass);
    if (!level)
        return;
    const int other = pass ? TXH(tx[-d->mi_stride]) : TXW(tx[-1]);
    const int sharp = d->h.lf_sharpness, up = f->depth - 8;
    int limit              = level >> (sharp > 4 ? 2 : sharp > 0);
    limit                  = MAX(sharp ? MIN(limit, 9 - sharp) : limit, 1);
    const Strength k       = {.limit  = limit << up,
                              .blimit = (2 * (level + 2) + limit) << up,
                              .thresh = (level >> 4) << up,
                              .one    = 1 << up,
                              .depth  = f->depth};
    const ptrdiff_t across = pass ? f->stride[plane] : 1, along = pass ? 1 : f->stride[plane];
    u16* at = f->plane[plane] + y * f->stride[plane] + x;
    for (int i = 0; i < 4; i++)
        filter_sample(at + i * along, across, MIN(plane ? 8 : 16, MIN(size, other)), plane > 0, &k);
}

/**
 * Filter the edges of all blocks of the current frame.
 * @param d (Av1Decoder*)
 * @return (void)
 */
void av1_deblock(Av1Decoder* d) {
    const Av1Frame* f = d->cur;
    const int rows = (f->height + 3) >> 2, cols = (f->coded_width + 3) >> 2;
    for (int plane = 0; plane < f->planes; plane++) {
        if (plane && !d->h.lf_level[1 + plane])
            continue;
        const int step_y = plane ? 1 << f->ss_y : 1, step_x = plane ? 1 << f->ss_x : 1;
        for (int pass = 0; pass < 2; pass++) {
            if (!plane && !d->h.lf_level[pass] && !d->h.delta_lf && !d->h.seg_enabled &&
                !d->h.lf_deltas)
                continue;
            for (int row = pass ? step_y : 0; row < rows; row += step_y)
                for (int col = pass ? 0 : step_x; col < cols; col += step_x)
                    filter_edge(d, plane, pass, row, col);
        }
    }
}

enum { OUTSIDE = 0x4000, PAD = 2, CELL = 8 + 2 * PAD };

/**
 * Find the direction of the lines in an 8x8 block and how clear it is (section 7.15.2).
 * @param in (const u16*)
 * @param stride (ptrdiff_t)
 * @param down (int)
 * @param var (int*)
 * @return (int)
 */
static int find_direction(const u16* in, ptrdiff_t stride, int down, int* var) {
    static const u16 div[9] = {0, 840, 420, 280, 210, 168, 140, 120, 105};
    int cost[8] = {0}, sum[8][15] = {{0}}, best = 0;
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 8; j++) {
            const int x = (in[i * stride + j] >> down) - 128;
            sum[0][i + j] += x;
            sum[1][i + j / 2] += x;
            sum[2][i] += x;
            sum[3][3 + i - j / 2] += x;
            sum[4][7 + i - j] += x;
            sum[5][3 - i / 2 + j] += x;
            sum[6][j] += x;
            sum[7][i / 2 + j] += x;
        }
    for (int i = 0; i < 8; i++) {
        cost[2] += sum[2][i] * sum[2][i] * 105;
        cost[6] += sum[6][i] * sum[6][i] * 105;
    }
    for (int k = 0; k < 8; k += 4) {
        for (int i = 0; i < 7; i++)
            cost[k] += (sum[k][i] * sum[k][i] + sum[k][14 - i] * sum[k][14 - i]) * div[i + 1];
        cost[k] += sum[k][7] * sum[k][7] * 105;
    }
    for (int i = 1; i < 8; i += 2) {
        for (int j = 0; j < 5; j++)
            cost[i] += sum[i][3 + j] * sum[i][3 + j] * 105;
        for (int j = 0; j < 3; j++)
            cost[i] += (sum[i][j] * sum[i][j] + sum[i][10 - j] * sum[i][10 - j]) * div[2 * j + 2];
    }
    for (int i = 1; i < 8; i++)
        if (cost[i] > cost[best])
            best = i;
    *var = (cost[best] - cost[(best + 4) & 7]) >> 10;
    return best;
}

/**
 * Limit how far a neighbour may pull a sample.
 * @param diff (int)
 * @param strength (int)
 * @param shift (int)
 * @return (int)
 */
static inline int constrain(int diff, int strength, int shift) {
    const int a = abs(diff), most = strength - (a >> shift), v = MIN(a, MAX(most, 0));
    return diff < 0 ? -v : v;
}

/**
 * Copy a block and two samples around it; what lies outside of the frame is marked.
 * @param f (const Av1Frame*)
 * @param plane (int)
 * @param x (int)
 * @param y (int)
 * @param w (int)
 * @param h (int)
 * @param cell (i16*)
 * @return (void)
 */
static void take_cell(const Av1Frame* f, int plane, int x, int y, int w, int h, i16* cell) {
    const int ss_x = plane ? f->ss_x : 0, ss_y = plane ? f->ss_y : 0;
    const int all_w = f->mi_cols * 4 >> ss_x, all_h = f->mi_rows * 4 >> ss_y;
    const ptrdiff_t stride = f->stride[plane];
    for (int i = -PAD; i < h + PAD; i++) {
        i16* o = cell + (i + PAD) * CELL;
        if (y + i < 0 || y + i >= all_h) {
            for (int k = 0; k < w + 2 * PAD; k++)
                o[k] = OUTSIDE;
            continue;
        }
        const u16* in = f->plane[plane] + (y + i) * stride + x;
        for (int k = -PAD; k < w + PAD; k++)
            o[k + PAD] = x + k < 0 || x + k >= all_w ? OUTSIDE : (i16)in[k];
    }
}

/**
 * Filter a block along its lines (section 7.15.3).
 * @param cell (const i16*)
 * @param o (u16*)
 * @param stride (ptrdiff_t)
 * @param w (int)
 * @param h (int)
 * @param pri (int)
 * @param sec (int)
 * @param damping (int)
 * @param dir (int)
 * @param up (int)
 * @return (void)
 */
static void filter_cell(const i16* cell, u16* o, ptrdiff_t stride, int w, int h, int pri, int sec,
                        int damping, int dir, int up) {
    static const i8 way[8][2] = {
        {-CELL + 1, -2 * CELL + 2}, {1, -CELL + 2},       {1, 2},           {1, CELL + 2},
        {CELL + 1, 2 * CELL + 2},   {CELL, 2 * CELL + 1}, {CELL, 2 * CELL}, {CELL, 2 * CELL - 1}};
    const int tap = pri >> up & 1, pri_taps[2] = {4 - tap, 2 + tap};
    const int pri_shift = pri ? MAX(0, damping - floor_log2((u32)pri)) : 0;
    const int sec_shift = sec ? MAX(0, damping - floor_log2((u32)sec)) : 0;
    const i8 *a = way[dir], *b = way[(dir + 2) & 7], *c = way[(dir + 6) & 7];
    for (int y = 0; y < h; y++, o += stride)
        for (int x = 0; x < w; x++) {
            const i16* at = cell + (y + PAD) * CELL + x + PAD;
            const int v   = *at;
            int sum = 0, high = v, low = v;
            for (int k = 0; k < 2; k++) {
                const int near[6] = {at[a[k]], at[-a[k]], at[b[k]], at[-b[k]], at[c[k]], at[-c[k]]};
                for (int i = 0; i < 6; i++) {
                    if (near[i] == OUTSIDE)
                        continue;
                    if (i < 2 ? pri : sec)
                        sum += i < 2 ? pri_taps[k] * constrain(near[i] - v, pri, pri_shift)
                                     : (2 - k) * constrain(near[i] - v, sec, sec_shift);
                    high = MAX(high, near[i]);
                    low  = MIN(low, near[i]);
                }
            }
            const int r = v + ((8 + sum - (sum < 0)) >> 4);
            o[x]        = (u16)CLAMP(r, low, high);
        }
}

/**
 * Filter an 8x8 block of luma and what belongs to it of the other planes.
 * @param d (const Av1Decoder*)
 * @param out (Av1Frame*)
 * @param row (int)
 * @param col (int)
 * @param idx (int)
 * @return (void)
 */
static void filter_block(const Av1Decoder* d, Av1Frame* out, int row, int col, int idx) {
    static const u8 uv_dir[2][2][8] = {{{0, 1, 2, 3, 4, 5, 6, 7}, {1, 2, 2, 2, 3, 4, 6, 0}},
                                       {{7, 0, 2, 4, 5, 6, 6, 6}, {0, 1, 2, 3, 4, 5, 6, 7}}};
    const Av1Frame* f               = d->cur;
    const Av1Head* h                = &d->h;
    const int up                    = f->depth - 8;
    int var, dir = find_direction(f->plane[0] + row * 4 * f->stride[0] + col * 4, f->stride[0], up,
                                  &var);
    i16 cell[CELL * CELL];
    for (int p = 0; p < f->planes; p++) {
        int pri = h->cdef_pri[p > 0][idx] << up, use = dir;
        const int sec  = h->cdef_sec[p > 0][idx] << up;
        const int ss_x = p ? f->ss_x : 0, ss_y = p ? f->ss_y : 0;
        if (p)
            use = uv_dir[ss_x][ss_y][dir];
        if (!pri)
            use = 0;
        if (!p) {
            const int v = var >> 6 ? MIN(floor_log2((u32)(var >> 6)), 12) : 0;
            pri         = var ? (pri * (4 + v) + 8) >> 4 : 0;
        }
        if (!pri && !sec)
            continue;
        const int x = col * 4 >> ss_x, y = row * 4 >> ss_y, w = 8 >> ss_x, hh = 8 >> ss_y;
        take_cell(f, p, x, y, w, hh, cell);
        filter_cell(cell, out->plane[p] + y * out->stride[p] + x, out->stride[p], w, hh, pri, sec,
                    h->cdef_damping + up - (p > 0), use, up);
    }
}

/**
 * Filter the current frame along the lines in it, into out, which is a copy of it.
 * @param d (Av1Decoder*)
 * @param out (Av1Frame*)
 * @return (void)
 */
void av1_cdef(Av1Decoder* d, Av1Frame* out) {
    const Av1Frame* f = d->cur;
    for (int row = 0; row < f->mi_rows; row += 2)
        for (int col = 0; col < f->mi_cols; col += 2) {
            const int idx = d->cdef_idx[(row >> 4) * d->cdef_stride + (col >> 4)];
            Av1Block** b  = d->mi + row * d->mi_stride + col;
            if (idx < 0 ||
                (b[0]->skip && b[1]->skip && b[d->mi_stride]->skip && b[d->mi_stride + 1]->skip))
                continue;
            filter_block(d, out, row, col, idx);
        }
}
