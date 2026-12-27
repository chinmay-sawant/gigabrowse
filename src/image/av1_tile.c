#include "av1_sym.h"

enum {
    PART_NONE,
    PART_HORZ,
    PART_VERT,
    PART_SPLIT,
    PART_HORZ_A,
    PART_HORZ_B,
    PART_VERT_A,
    PART_VERT_B,
    PART_HORZ_4,
    PART_VERT_4
};

/**
 * Return the largest transform of a block, square or not.
 * @param size (int)
 * @return (int)
 */
int av1_max_tx(int size) {
    static const u8 tx[BLOCK_SIZES] = {TX_4X4,   TX_4X8,   TX_8X4,   TX_8X8,   TX_8X16,  TX_16X8,
                                       TX_16X16, TX_16X32, TX_32X16, TX_32X32, TX_32X64, TX_64X32,
                                       TX_64X64, TX_64X64, TX_64X64, TX_64X64, TX_4X16,  TX_16X4,
                                       TX_8X32,  TX_32X8,  TX_16X64, TX_64X16};
    return tx[size];
}

/**
 * Return the transform size one step below another.
 * @param tx (int)
 * @return (int)
 */
int av1_split_tx(int tx) {
    static const u8 split[TX_SIZES] = {TX_4X4,   TX_4X4,   TX_8X8,   TX_16X16, TX_32X32,
                                       TX_4X4,   TX_4X4,   TX_8X8,   TX_8X8,   TX_16X16,
                                       TX_16X16, TX_32X32, TX_32X32, TX_4X8,   TX_8X4,
                                       TX_8X16,  TX_16X8,  TX_16X32, TX_32X16};
    return split[tx];
}

/**
 * Return the transform size with these dimensions.
 * @param w (int)
 * @param h (int)
 * @return (int)
 */
static int tx_of(int w, int h) {
    int tx = 0;
    while (tx < TX_SIZES - 1 && (TXW(tx) != w || TXH(tx) != h))
        tx++;
    return tx;
}

/**
 * Undo how a segment number is coded that is likely near another.
 * @param diff (int)
 * @param ref (int)
 * @param max (int)
 * @return (int)
 */
static int neg_deinterleave(int diff, int ref, int max) {
    if (!ref)
        return diff;
    if (ref >= max - 1)
        return max - diff - 1;
    const bool low = 2 * ref < max;
    if (diff <= 2 * (low ? ref : max - ref - 1))
        return diff & 1 ? ref + ((diff + 1) >> 1) : ref - (diff >> 1);
    return low ? diff : max - (diff + 1);
}

/**
 * Read the segment of the block, or take over the likely one when it is skipped.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void read_segment_id(Av1Tile* t) {
    const int ul = t->up && t->left ? av1_at(t, t->row - 1, t->col - 1)->segment : -1;
    const int u = t->up ? t->up->segment : -1, l = t->left ? t->left->segment : -1;
    const int pred = u < 0 ? MAX(l, 0) : l < 0 || ul == u ? u : l;
    t->b->segment  = (u8)pred;
    if (t->b->skip)
        return;
    const int ctx  = ul < 0 ? 0 : ul == u && ul == l ? 2 : ul == u || ul == l || u == l;
    const int last = t->h->seg_last;
    const int id   = neg_deinterleave(sym_read(&t->sym, t->cdf.segment_id[ctx], 8), pred, last + 1);
    t->b->segment  = (u8)CLAMP(id, 0, last);
}

/**
 * Return the smallest segment that the last frame had where the block is.
 * @param t (const Av1Tile*)
 * @return (int)
 */
static int predicted_segment(const Av1Tile* t) {
    const u8* map = t->d->prev_segments;
    int seg       = 7;
    if (!map)
        return 0;
    for (int y = t->row; y < MIN(t->row + t->bh4, t->f->mi_rows); y++)
        for (int x = t->col; x < MIN(t->col + t->bw4, t->f->mi_cols); x++)
            seg = MIN(seg, map[(size_t)y * (size_t)t->f->mi_cols + (size_t)x]);
    return seg;
}

/**
 * Note for later blocks whether the segment was the predicted one.
 * @param t (Av1Tile*)
 * @param predicted (bool)
 * @return (void)
 */
static void note_segment_pred(Av1Tile* t, bool predicted) {
    memset(t->above_segpred + t->col, predicted, (size_t)t->bw4);
    memset(t->left_segpred + (t->row & 31), predicted, (size_t)t->bh4);
}

/**
 * Read inter_segment_id, which is called before and after skip is known.
 * @param t (Av1Tile*)
 * @param before_skip (bool)
 * @return (void)
 */
static void inter_segment_id(Av1Tile* t, bool before_skip) {
    const Av1Head* h = t->h;
    if (!h->seg_enabled)
        return;
    if (!h->seg_update_map) {
        t->b->segment = (u8)predicted_segment(t);
        return;
    }
    if (before_skip && !h->seg_preskip)
        return;
    if (!before_skip && t->b->skip) {
        note_segment_pred(t, false);
        read_segment_id(t);
        return;
    }
    if (!h->seg_temporal) {
        read_segment_id(t);
        return;
    }
    const int ctx        = t->left_segpred[t->row & 31] + t->above_segpred[t->col];
    const bool predicted = sym_flag(&t->sym, t->cdf.segment_pred[ctx]);
    if (predicted)
        t->b->segment = (u8)predicted_segment(t);
    else
        read_segment_id(t);
    note_segment_pred(t, predicted);
}

/**
 * Read whether the block has no residual.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void read_skip(Av1Tile* t) {
    const int ctx = (t->up && t->up->skip) + (t->left && t->left->skip);
    t->b->skip    = (t->h->seg_preskip && av1_feature(t->d, t->b->segment, SEG_SKIP)) ||
                 sym_flag(&t->sym, t->cdf.skip[ctx]);
}

/**
 * Read which strength of the direction filter a 64x64 part takes.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void read_cdef(Av1Tile* t) {
    if (t->b->skip || t->h->lossless || !t->s->cdef || t->h->intrabc)
        return;
    const int row = t->row >> 4, col = t->col >> 4, stride = t->d->cdef_stride;
    i8* idx = t->d->cdef_idx;
    if (idx[row * stride + col] >= 0)
        return;
    const i8 v = (i8)sym_bits(&t->sym, t->h->cdef_bits);
    for (int y = row; y < row + MAX(t->bh4 >> 4, 1) && y * 16 < t->f->mi_rows; y++)
        for (int x = col; x < col + MAX(t->bw4 >> 4, 1) && x < stride; x++)
            idx[y * stride + x] = v;
}

/**
 * Read a signed change as it is coded for the quantizer and the loop filter.
 * @param t (Av1Tile*)
 * @param cdf (u16*)
 * @return (int)
 */
static int read_delta(Av1Tile* t, u16* cdf) {
    int v = sym_read(&t->sym, cdf, 4);
    if (v == 3) {
        const int bits = sym_bits(&t->sym, 3) + 1;
        v              = sym_bits(&t->sym, bits) + (1 << bits) + 1;
    }
    return v && sym_bit(&t->sym) ? -v : v;
}

/**
 * Read how the quantizer and the loop filter change from here on.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void read_deltas(Av1Tile* t) {
    const Av1Head* h = t->h;
    if (!t->read_deltas || (t->size == (t->s->sb128 ? BLOCK_128X128 : BLOCK_64X64) && t->b->skip))
        return;
    const int q = read_delta(t, t->cdf.delta_q);
    if (q) {
        const int next = t->qindex + q * (1 << h->delta_q_res);
        t->qindex      = CLAMP(next, 1, 255);
    }
    const int count = !h->delta_lf ? 0 : !h->delta_lf_multi ? 1 : t->s->mono ? 2 : 4;
    for (int i = 0; i < count; i++) {
        const int v = t->delta_lf[i] + read_delta(t, h->delta_lf_multi ? t->cdf.delta_lf_multi[i]
                                                                       : t->cdf.delta_lf) *
                                           (1 << h->delta_lf_res);
        t->delta_lf[i] = (i8)CLAMP(v, -63, 63);
    }
}

/**
 * Tell whether a mode has a direction.
 * @param mode (int)
 * @return (bool)
 */
static bool directional(int mode) { return mode >= V_PRED && mode <= D67_PRED; }

/**
 * Read by how much a direction is turned.
 * @param t (Av1Tile*)
 * @param uv (int)
 * @param mode (int)
 * @return (void)
 */
static void read_angle(Av1Tile* t, int uv, int mode) {
    t->angle[uv] = t->size >= BLOCK_8X8 && directional(mode)
                       ? (i8)(sym_read(&t->sym, t->cdf.angle[mode - V_PRED], 7) - 3)
                       : 0;
}

/**
 * Read how much of the luma the chroma planes take.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void read_cfl(Av1Tile* t) {
    const int joint   = sym_read(&t->sym, t->cdf.cfl_sign, 8) + 1;
    const int sign[2] = {joint / 3, joint % 3};
    for (int i = 0; i < 2; i++) {
        t->cfl_alpha[i] = 0;
        if (!sign[i])
            continue;
        const int ctx   = (sign[i] - 1) * 3 + sign[1 - i];
        const int v     = sym_read(&t->sym, t->cdf.cfl_alpha[ctx], 16) + 1;
        t->cfl_alpha[i] = sign[i] == 1 ? -v : v;
    }
}

/**
 * Collect the colours of the palettes above and to the left, sorted and each once.
 * @param t (const Av1Tile*)
 * @param uv (int)
 * @param cache (u16*)
 * @return (int)
 */
static int palette_cache(const Av1Tile* t, int uv, u16* cache) {
    const Av1Block *up = (t->row * 4) % 64 ? t->up : NULL, *left = t->left;
    const int un = up ? up->pal_n[uv] : 0, ln = left ? left->pal_n[uv] : 0;
    int u = 0, l = 0, n = 0;
    while (u < un || l < ln) {
        const bool take_left = u == un || (l < ln && left->pal[uv][l] < up->pal[uv][u]);
        const u16 c          = take_left ? left->pal[uv][l++] : up->pal[uv][u++];
        if (!n || cache[n - 1] != c)
            cache[n++] = c;
    }
    return n;
}

/**
 * Return how many bits a number below n needs.
 * @param n (int)
 * @return (int)
 */
static int ceil_log2(int n) { return n < 2 ? 0 : floor_log2((u32)(n - 1)) + 1; }

/**
 * Read the sorted colours of a palette for Y or U; the differences are at least `least`.
 * @param t (Av1Tile*)
 * @param uv (int)
 * @param n (int)
 * @param least (int)
 * @return (void)
 */
static void read_colors(Av1Tile* t, int uv, int n, int least) {
    u16 cache[16], *out = t->b->pal[uv];
    const int depth = t->f->depth, max = (1 << depth) - 1;
    const int cached = palette_cache(t, uv, cache);
    int i            = 0;
    for (int k = 0; k < cached && i < n; k++)
        if (sym_bit(&t->sym))
            out[i++] = cache[k];
    if (i < n)
        out[i++] = (u16)sym_bits(&t->sym, depth);
    int bits = i < n ? depth - 3 + sym_bits(&t->sym, 2) : 0;
    for (; i < n; i++) {
        const int v = out[i - 1] + sym_bits(&t->sym, bits) + least;
        out[i]      = (u16)MIN(v, max);
        bits        = MIN(bits, ceil_log2(max + 1 - out[i] - least));
    }
    for (int k = 1; k < n; k++)
        for (int j = k; j && out[j - 1] > out[j]; j--) {
            const u16 swap = out[j];
            out[j]         = out[j - 1];
            out[j - 1]     = swap;
        }
}

/**
 * Read the colours of V, which are in the order of those of U.
 * @param t (Av1Tile*)
 * @param n (int)
 * @return (void)
 */
static void read_v_colors(Av1Tile* t, int n) {
    u16* out        = t->b->pal[2];
    const int depth = t->f->depth, max = 1 << depth;
    const bool delta = sym_bit(&t->sym);
    const int bits   = delta ? depth - 4 + sym_bits(&t->sym, 2) : 0;
    for (int i = 0; i < n; i++) {
        if (!delta || !i) {
            out[i] = (u16)sym_bits(&t->sym, depth);
            continue;
        }
        int v = sym_bits(&t->sym, bits);
        if (v && sym_bit(&t->sym))
            v = -v;
        v += out[i - 1];
        v      = v < 0 ? v + max : v >= max ? v - max : v;
        out[i] = (u16)CLAMP(v, 0, max - 1);
    }
}

/**
 * Read palette_mode_info.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void read_palettes(Av1Tile* t) {
    Av1Block* b    = t->b;
    const int area = av1_bw_log2[t->size] + av1_bh_log2[t->size] - 2;
    if (b->y_mode == DC_PRED) {
        const int ctx = (t->up && t->up->pal_n[0]) + (t->left && t->left->pal_n[0]);
        if (sym_flag(&t->sym, t->cdf.pal_y[area][ctx])) {
            b->pal_n[0] = (u8)(sym_read(&t->sym, t->cdf.pal_size[0][area], 7) + 2);
            read_colors(t, 0, b->pal_n[0], 1);
        }
    }
    if (t->has_chroma && b->uv_mode == DC_PRED &&
        sym_flag(&t->sym, t->cdf.pal_uv[b->pal_n[0] > 0])) {
        b->pal_n[1] = (u8)(sym_read(&t->sym, t->cdf.pal_size[1][area], 7) + 2);
        read_colors(t, 1, b->pal_n[1], 0);
        read_v_colors(t, b->pal_n[1]);
    }
}

/**
 * Order the colours by how near they are used and return the context of the next one.
 * @param at (const u8*)
 * @param r (int)
 * @param c (int)
 * @param order (u8[8])
 * @return (int)
 */
static int color_context(const u8* at, int r, int c, u8 order[8]) {
    static const i8 contexts[9] = {0, 0, 0, 0, 0, 4, 3, 2, 1};
    u8 colors[3], score[3];
    int n = 0;

    const struct {
        bool there;
        u8 color, weight;
    } near[3] = {{c > 0, c ? at[-1] : 0, 2},
                 {r > 0 && c > 0, r && c ? at[-65] : 0, 1},
                 {r > 0, r ? at[-64] : 0, 2}};

    for (int i = 0; i < 3; i++) {
        int k = 0;
        if (!near[i].there)
            continue;
        while (k < n && colors[k] != near[i].color)
            k++;
        if (k == n) {
            colors[n]  = near[i].color;
            score[n++] = 0;
        }
        score[k] = (u8)(score[k] + near[i].weight);
    }
    for (int i = 1; i < n; i++)
        for (int k = i; k && (score[k] > score[k - 1] ||
                              (score[k] == score[k - 1] && colors[k] < colors[k - 1]));
             k--) {
            const u8 sc = score[k], co = colors[k];
            score[k]      = score[k - 1];
            colors[k]     = colors[k - 1];
            score[k - 1]  = sc;
            colors[k - 1] = co;
        }
    int out = 0;
    for (int i = 0; i < n; i++)
        order[out++] = colors[i];
    for (u8 v = 0; v < 8; v++) {
        bool used = false;
        for (int i = 0; i < n; i++)
            used |= colors[i] == v;
        if (!used)
            order[out++] = v;
    }
    const int hash = score[0] + (n > 1 ? 2 * score[1] : 0) + (n > 2 ? 2 * score[2] : 0);
    return contexts[hash];
}

/**
 * Read which colour of the palette each sample has.
 * @param t (Av1Tile*)
 * @param uv (int)
 * @return (void)
 */
static void read_color_map(Av1Tile* t, int uv) {
    const int n = t->b->pal_n[uv], ss_x = uv ? t->f->ss_x : 0, ss_y = uv ? t->f->ss_y : 0;
    int w = t->bw4 * 4, h = t->bh4 * 4;
    int seen_w = MIN(w, (t->f->mi_cols - t->col) * 4) >> ss_x;
    int seen_h = MIN(h, (t->f->mi_rows - t->row) * 4) >> ss_y;
    u8* map    = t->color_map[uv][0];
    u16* cdf   = t->cdf.pal_color[uv] + 5 * (n * (n + 1) / 2 - 3);
    w >>= ss_x;
    h >>= ss_y;
    if (w < 4) {
        w += 2;
        seen_w += 2;
    }
    if (h < 4) {
        h += 2;
        seen_h += 2;
    }
    map[0] = (u8)sym_uniform(&t->sym, n);
    for (int i = 1; i < seen_h + seen_w - 1; i++)
        for (int x = MIN(i, seen_w - 1); x >= MAX(0, i - seen_h + 1); x--) {
            u8 order[8];
            const int y = i - x, ctx = color_context(map + y * 64 + x, y, x, order);
            map[y * 64 + x] = order[sym_read(&t->sym, cdf + ctx * (n + 1), n)];
        }
    for (int y = 0; y < seen_h; y++)
        memset(map + y * 64 + seen_w, map[y * 64 + seen_w - 1], (size_t)(w - seen_w));
    for (int y = seen_h; y < h; y++)
        memcpy(map + y * 64, map + (seen_h - 1) * 64, (size_t)w);
}

/**
 * Read the modes of an intra block, but for the way luma's is coded.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void intra_modes(Av1Tile* t) {
    Av1Block* b = t->b;
    const int w = t->bw4 * 4, h = t->bh4 * 4;
    read_angle(t, 0, b->y_mode);
    if (t->has_chroma) {
        const bool cfl = t->lossless ? av1_plane_size(t->size, t->f->ss_x, t->f->ss_y) == BLOCK_4X4
                                     : MAX(w, h) <= 32;
        b->uv_mode     = (u8)(cfl ? sym_read(&t->sym, t->cdf.uv_mode_cfl[b->y_mode], 14)
                                  : sym_read(&t->sym, t->cdf.uv_mode[b->y_mode], 13));
        if (b->uv_mode == UV_CFL_PRED)
            read_cfl(t);
        read_angle(t, 1, b->uv_mode);
    }
    if (t->size >= BLOCK_8X8 && w <= 64 && h <= 64 && t->h->screen_tools)
        read_palettes(t);
    t->use_filter_intra = t->s->filter_intra && b->y_mode == DC_PRED && !b->pal_n[0] &&
                          MAX(w, h) <= 32 && sym_flag(&t->sym, t->cdf.filter_intra[t->size]);
    if (t->use_filter_intra)
        t->filter_intra_mode = (u8)sym_read(&t->sym, t->cdf.filter_intra_mode, 5);
}

/**
 * Read what a block of an intra frame says of itself.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void intra_frame_info(Av1Tile* t) {
    static const u8 context[13] = {0, 1, 2, 3, 4, 4, 4, 4, 3, 0, 1, 2, 0};
    Av1Block* b                 = t->b;
    if (t->h->seg_preskip && t->h->seg_enabled)
        read_segment_id(t);
    read_skip(t);
    if (!t->h->seg_preskip && t->h->seg_enabled)
        read_segment_id(t);
    t->lossless = t->h->seg_lossless[b->segment];
    read_cdef(t);
    read_deltas(t);
    t->read_deltas = false;
    t->intrabc     = t->h->intrabc && sym_flag(&t->sym, t->cdf.intrabc);
    if (t->intrabc) {
        b->is_inter  = true;
        b->filter[0] = b->filter[1] = FILTER_BILINEAR;
        t->motion_mode              = MOTION_SIMPLE;
        t->compound_type            = COMPOUND_AVERAGE;
        t->bad |= !av1_intrabc_info(t);
        return;
    }
    const int up = context[t->up ? t->up->y_mode : DC_PRED];
    const int le = context[t->left ? t->left->y_mode : DC_PRED];
    b->y_mode    = (u8)sym_read(&t->sym, t->cdf.kf_y_mode[up][le], 13);
    intra_modes(t);
}

/**
 * Read whether the block is predicted from other frames.
 * @param t (Av1Tile*)
 * @return (bool)
 */
static bool read_is_inter(Av1Tile* t) {
    const Av1Block* b = t->b;
    if (b->skip_mode)
        return true;
    if (av1_feature(t->d, b->segment, SEG_REF))
        return t->f->seg.data[b->segment][SEG_REF] != INTRA_FRAME;
    if (av1_feature(t->d, b->segment, SEG_GLOBALMV))
        return true;
    const bool up = t->up && t->up->ref[0] <= INTRA_FRAME;
    const bool le = t->left && t->left->ref[0] <= INTRA_FRAME;
    const int ctx = t->up && t->left ? (up && le ? 3 : up || le) : 2 * (up || le);
    return sym_flag(&t->sym, t->cdf.is_inter[ctx]);
}

/**
 * Read what a block of an inter frame says of itself.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void inter_frame_info(Av1Tile* t) {
    static const u8 group[BLOCK_SIZES] = {0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3,
                                          3, 3, 3, 3, 3, 0, 0, 1, 1, 2, 2};
    Av1Block* b                        = t->b;
    t->intrabc                         = false;
    inter_segment_id(t, true);
    if (t->h->skip_mode && !av1_feature(t->d, b->segment, SEG_SKIP) &&
        !av1_feature(t->d, b->segment, SEG_REF) && !av1_feature(t->d, b->segment, SEG_GLOBALMV) &&
        MIN(t->bw4, t->bh4) >= 2) {
        const int ctx = (t->up && t->up->skip_mode) + (t->left && t->left->skip_mode);
        b->skip_mode  = sym_flag(&t->sym, t->cdf.skip_mode[ctx]);
    }
    if (b->skip_mode)
        b->skip = true;
    else
        read_skip(t);
    if (!t->h->seg_preskip)
        inter_segment_id(t, false);
    t->lossless = t->h->seg_lossless[b->segment];
    read_cdef(t);
    read_deltas(t);
    t->read_deltas = false;
    b->is_inter    = read_is_inter(t);
    if (b->is_inter) {
        av1_inter_info(t);
        return;
    }
    b->y_mode = (u8)sym_read(&t->sym, t->cdf.y_mode[group[t->size]], 13);
    intra_modes(t);
}

/**
 * Note the transform size of a part of the block, for the contexts of later ones.
 * @param t (Av1Tile*)
 * @param row (int)
 * @param col (int)
 * @param w4 (int)
 * @param h4 (int)
 * @param tx (int)
 * @return (void)
 */
static void note_tx(Av1Tile* t, int row, int col, int w4, int h4, int tx) {
    memset(t->above_txw + col, TXW(tx), (size_t)w4);
    memset(t->left_txh + (row & 31), TXH(tx), (size_t)h4);
    for (int y = 0; y < h4; y++)
        memset(t->inter_tx[(row + y) & 31] + (col & 31), tx, (size_t)w4);
}

/**
 * Read the transform sizes of a part of an inter block.
 * @param t (Av1Tile*)
 * @param row (int)
 * @param col (int)
 * @param tx (int)
 * @param depth (int)
 * @return (void)
 */
static void read_var_tx(Av1Tile* t, int row, int col, int tx, int depth) {
    if (row >= t->f->mi_rows || col >= t->f->mi_cols)
        return;
    const int w4 = TXW(tx) >> 2, h4 = TXH(tx) >> 2;
    bool split = false;
    if (tx != TX_4X4 && depth < 2) {
        const int side = MAX(av1_bw_log2[t->size], av1_bh_log2[t->size]);
        const int most = MIN(side, 4);
        const int up   = MAX(av1_tw_log2[tx], av1_th_log2[tx]) - 2;
        const int ctx  = (up != most) * 3 + (4 - most) * 6 + (t->above_txw[col] < TXW(tx)) +
                        (t->left_txh[row & 31] < TXH(tx));
        split = sym_flag(&t->sym, t->cdf.txfm_split[ctx]);
    }
    if (!split) {
        note_tx(t, row, col, w4, h4, tx);
        t->tx_size = (u8)tx;
        return;
    }
    const int sub = av1_split_tx(tx);
    for (int y = 0; y < h4; y += TXH(sub) >> 2)
        for (int x = 0; x < w4; x += TXW(sub) >> 2)
            read_var_tx(t, row + y, col + x, sub, depth + 1);
}

/**
 * Read the one transform size of a block.
 * @param t (Av1Tile*)
 * @param select (bool)
 * @return (void)
 */
static void read_tx_size(Av1Tile* t, bool select) {
    int tx = t->lossless ? TX_4X4 : av1_max_tx(t->size);
    if (!t->lossless && t->size > BLOCK_4X4 && select && t->h->tx_select) {
        int depth = 0;
        for (int s = tx; s != TX_4X4; s = av1_split_tx(s))
            depth++;
        const int up   = !t->up ? 0 : t->up->is_inter ? 4 * BW4(t->up->size) : t->above_txw[t->col];
        const int le   = !t->left            ? 0
                         : t->left->is_inter ? 4 * BH4(t->left->size)
                                             : t->left_txh[t->row & 31];
        const int ctx  = (up >= TXW(tx)) + (le >= TXH(tx));
        const int read = depth > 3   ? sym_read(&t->sym, t->cdf.tx64[ctx], 3)
                         : depth > 2 ? sym_read(&t->sym, t->cdf.tx32[ctx], 3)
                         : depth > 1 ? sym_read(&t->sym, t->cdf.tx16[ctx], 3)
                                     : sym_flag(&t->sym, t->cdf.tx8[ctx]);
        for (int i = 0; i < read; i++)
            tx = av1_split_tx(tx);
    }
    t->tx_size = (u8)tx;
    note_tx(t, t->row, t->col, t->bw4, t->bh4, tx);
}

/**
 * Read all transform sizes of the block.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void read_block_tx(Av1Tile* t) {
    const Av1Block* b = t->b;
    if (t->h->tx_select && t->size > BLOCK_4X4 && b->is_inter && !b->skip && !t->lossless) {
        const int tx = av1_max_tx(t->size);
        for (int y = 0; y < t->bh4; y += TXH(tx) >> 2)
            for (int x = 0; x < t->bw4; x += TXW(tx) >> 2)
                read_var_tx(t, t->row + y, t->col + x, tx, 0);
        return;
    }
    read_tx_size(t, !b->skip || !b->is_inter);
    if (b->skip && b->is_inter) {
        memset(t->above_txw + t->col, 4 * t->bw4, (size_t)t->bw4);
        memset(t->left_txh + (t->row & 31), 4 * t->bh4, (size_t)t->bh4);
    }
}

/**
 * Tell whether the samples above and right of, or left and below a transform block are there.
 * @param t (const Av1Tile*)
 * @param q (Av1Intra*)
 * @param w4 (int)
 * @param h4 (int)
 * @return (void)
 */
static void find_corners(const Av1Tile* t, Av1Intra* q, int w4, int h4) {
    const int p = q->plane, ss_x = p ? t->f->ss_x : 0, ss_y = p ? t->f->ss_y : 0;
    const int mask = t->s->sb128 ? 31 : 15;
    const int row  = ((q->y << ss_y >> 2) & mask) >> ss_y,
              col  = ((q->x << ss_x >> 2) & mask) >> ss_x;
    q->above_right = t->decoded[p][row][col + w4 + 1];
    q->below_left  = t->decoded[p][row + h4 + 1][col];
}

/**
 * Predict, and add the residual of, one transform block; x4 and y4 say where in the block.
 * @param t (Av1Tile*)
 * @param plane (int)
 * @param x (int)
 * @param y (int)
 * @param tx (int)
 * @param x4 (int)
 * @param y4 (int)
 * @return (void)
 */
static void transform_block(Av1Tile* t, int plane, int x, int y, int tx, int x4, int y4) {
    Av1Frame* f    = t->f;
    Av1Block* b    = t->b;
    const int ss_x = plane ? f->ss_x : 0, ss_y = plane ? f->ss_y : 0;
    const int w4 = TXW(tx) >> 2, h4 = TXH(tx) >> 2;
    if (x >= f->mi_cols * 4 >> ss_x || y >= f->mi_rows * 4 >> ss_y)
        return;
    if (!b->is_inter) {
        if (b->pal_n[plane > 0])
            av1_predict_palette(t, plane, x, y, x4, y4, tx);
        else {
            const bool cfl = plane && b->uv_mode == UV_CFL_PRED;
            Av1Intra q     = {.plane      = plane,
                              .x          = x,
                              .y          = y,
                              .w_log2     = av1_tw_log2[tx],
                              .h_log2     = av1_th_log2[tx],
                              .mode       = !plane ? b->y_mode
                                            : cfl  ? DC_PRED
                                                   : b->uv_mode,
                              .have_left  = (plane ? t->left_uv : t->left != NULL) || x4 > 0,
                              .have_above = (plane ? t->up_uv : t->up != NULL) || y4 > 0};
            find_corners(t, &q, w4, h4);
            av1_predict_intra(t, &q);
            if (cfl)
                av1_predict_cfl(t, plane, x, y, tx);
        }
        if (!plane) {
            t->max_luma_w = x + w4 * 4;
            t->max_luma_h = y + h4 * 4;
        }
    }
    if (!b->skip) {
        int type;
        const int eob = av1_coefs(t, plane, x >> 2, y >> 2, tx, &type);
        if (eob)
            av1_transform(t, plane, f->plane[plane] + y * f->stride[plane] + x, f->stride[plane],
                          tx, type, eob);
    }
    const int row = y >> 2, col = x >> 2, mask = t->s->sb128 ? 31 : 15;
    const int in_row = ((row << ss_y) & mask) >> ss_y, in_col = ((col << ss_x) & mask) >> ss_x;
    if (plane < 2) {
        const int wide = MIN(w4, (f->mi_cols >> ss_x) - col);
        for (int i = 0; i < MIN(h4, (f->mi_rows >> ss_y) - row); i++)
            memset(t->d->lf_tx[plane] + (row + i) * t->d->mi_stride + col, tx, (size_t)wide);
    }
    for (int i = 0; i < h4; i++)
        memset(t->decoded[plane][in_row + i + 1] + in_col + 1, 1, (size_t)w4);
}

/**
 * Go through the transform blocks of a part of the luma of an inter block.
 * @param t (Av1Tile*)
 * @param x (int)
 * @param y (int)
 * @param w (int)
 * @param h (int)
 * @return (void)
 */
static void transform_tree(Av1Tile* t, int x, int y, int w, int h) {
    if (x >= t->f->mi_cols * 4 || y >= t->f->mi_rows * 4)
        return;
    const int tx = t->inter_tx[y >> 2 & 31][x >> 2 & 31];
    if (w <= TXW(tx) && h <= TXH(tx)) {
        transform_block(t, 0, x, y, tx_of(w, h), 0, 0);
        return;
    }
    const int half_w = w >= h ? w / 2 : w, half_h = h >= w ? h / 2 : h;
    for (int dy = 0; dy < h; dy += half_h)
        for (int dx = 0; dx < w; dx += half_w)
            transform_tree(t, x + dx, y + dy, half_w, half_h);
}

/**
 * Return the transform size of the chroma of a block.
 * @param t (const Av1Tile*)
 * @return (int)
 */
static int chroma_tx(const Av1Tile* t) {
    const int tx = av1_max_tx(av1_plane_size(t->size, t->f->ss_x, t->f->ss_y));
    const int w = TXW(tx), h = TXH(tx);
    return w < 64 && h < 64 ? tx : w == 16 ? TX_16X32 : h == 16 ? TX_32X16 : TX_32X32;
}

/**
 * Predict and rebuild the parts of a 64x64 part of the block.
 * @param t (Av1Tile*)
 * @param cx (int)
 * @param cy (int)
 * @return (void)
 */
static void residual_chunk(Av1Tile* t, int cx, int cy) {
    const Av1Frame* f = t->f;
    const int size    = t->bw4 > 16 || t->bh4 > 16 ? BLOCK_64X64 : t->size;
    for (int plane = 0; plane < (t->has_chroma ? 3 : 1); plane++) {
        const int ss_x = plane ? f->ss_x : 0, ss_y = plane ? f->ss_y : 0;
        const int in_plane = av1_plane_size(size, ss_x, ss_y);
        const int w4 = BW4(in_plane), h4 = BH4(in_plane);
        const int tx = t->lossless ? TX_4X4 : plane ? chroma_tx(t) : t->tx_size;
        if (t->b->is_inter && !t->lossless && !plane) {
            transform_tree(t, (t->col + cx * 16) * 4, (t->row + cy * 16) * 4, w4 * 4, h4 * 4);
            continue;
        }
        const int base_x = (t->col >> ss_x) * 4, base_y = (t->row >> ss_y) * 4;
        for (int y = 0; y < h4; y += TXH(tx) >> 2)
            for (int x = 0; x < w4; x += TXW(tx) >> 2) {
                const int x4 = x + (cx * 16 >> ss_x), y4 = y + (cy * 16 >> ss_y);
                transform_block(t, plane, base_x + 4 * x4, base_y + 4 * y4, tx, x4, y4);
            }
    }
}

/**
 * Return the block whose motion a part of a small chroma block has.
 * @param t (const Av1Tile*)
 * @param row (int)
 * @param col (int)
 * @return (bool)
 */
static bool parts_are_inter(const Av1Tile* t, int row, int col) {
    for (int y = row; y <= t->row; y++)
        for (int x = col; x <= t->col; x++)
            if (av1_at(t, y, x)->ref[0] == INTRA_FRAME)
                return false;
    return true;
}

/**
 * Form the prediction of an inter block.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void predict_inter_block(Av1Tile* t) {
    static const u8 modes[4] = {DC_PRED, V_PRED, H_PRED, SMOOTH_PRED};
    const Av1Frame* f        = t->f;
    for (int plane = 0; plane < (t->has_chroma ? 3 : 1); plane++) {
        const int ss_x = plane ? f->ss_x : 0, ss_y = plane ? f->ss_y : 0;
        const int size = av1_plane_size(t->size, ss_x, ss_y), w = 4 * BW4(size), h = 4 * BH4(size);
        const int x = (t->col >> ss_x) * 4, y = (t->row >> ss_y) * 4;
        if (t->interintra) {
            Av1Intra q = {.plane      = plane,
                          .x          = x,
                          .y          = y,
                          .w_log2     = av1_bw_log2[size] + 2,
                          .h_log2     = av1_bh_log2[size] + 2,
                          .mode       = modes[t->interintra_mode],
                          .have_left  = plane ? t->left_uv : t->left != NULL,
                          .have_above = plane ? t->up_uv : t->up != NULL};
            find_corners(t, &q, w >> 2, h >> 2);
            av1_predict_intra(t, &q);
        }
        const int row = t->bh4 == 1 && ss_y ? t->row & ~1 : t->row;
        const int col = t->bw4 == 1 && ss_x ? t->col & ~1 : t->col;
        if ((row == t->row && col == t->col) || !parts_are_inter(t, row, col)) {
            av1_predict_inter(t, plane, x, y, w, h, t->b);
            continue;
        }
        const int pw = t->bw4 * 4 >> ss_x, ph = t->bh4 * 4 >> ss_y;
        for (int r = 0; r * ph < h; r++)
            for (int c = 0; c * pw < w; c++)
                av1_predict_inter(t, plane, x + c * pw, y + r * ph, pw, ph,
                                  av1_at(t, row + r, col + c));
    }
}

/**
 * Forget the levels of the coefficients around a block that has none.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void reset_contexts(Av1Tile* t) {
    for (int p = 0; p < (t->has_chroma ? 3 : 1); p++) {
        const int ss_x = p ? t->f->ss_x : 0, ss_y = p ? t->f->ss_y : 0;
        const int x = t->col >> ss_x, y = (t->row & 31) >> ss_y;
        const size_t w = (size_t)(((t->col + t->bw4 - 1) >> ss_x) - x + 1);
        const size_t h = (size_t)((((t->row & 31) + t->bh4 - 1) >> ss_y) - y + 1);
        memset(t->above_level[p] + x, 0, w);
        memset(t->above_dc[p] + x, 0, w);
        memset(t->left_level[p] + y, 0, h);
        memset(t->left_dc[p] + y, 0, h);
    }
}

/**
 * Look up the quantizers of the block.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void find_quantizers(Av1Tile* t) {
    const Av1Head* h = t->h;
    const int q      = av1_qindex(t->d, t->b->segment, h->delta_q ? t->qindex : h->qindex);
    const int table  = ((t->f->depth - 8) >> 1) * 256;
    for (int p = 0; p < t->f->planes; p++) {
        const int dc = q + h->dq_dc[p], ac = q + h->dq_ac[p];
        t->dc_q[p] = av1_dc_q[table + CLAMP(dc, 0, 255)];
        t->ac_q[p] = av1_ac_q[table + CLAMP(ac, 0, 255)];
    }
}

/**
 * Store the block where others look for it.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void place_block(Av1Tile* t) {
    const Av1Frame* f = t->f;
    const int w = MIN(t->bw4, f->mi_cols - t->col), h = MIN(t->bh4, f->mi_rows - t->row);
    for (int y = 0; y < h; y++) {
        Av1Block** row = t->d->mi + (t->row + y) * t->d->mi_stride + t->col;
        for (int x = 0; x < w; x++)
            row[x] = t->b;
    }
    for (int y = 0; f->segments && y < h; y++)
        memset(f->segments + (t->row + y) * f->mi_cols + t->col, t->b->segment, (size_t)w);
}

/**
 * Find out which neighbours a block has, and whether it has chroma.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void look_around(Av1Tile* t) {
    const Av1Frame* f = t->f;
    const int row = t->row, col = t->col, bw4 = t->bw4, bh4 = t->bh4;
    t->has_chroma = f->planes > 1 && !(bh4 == 1 && f->ss_y && !(row & 1)) &&
                    !(bw4 == 1 && f->ss_x && !(col & 1));
    t->up      = av1_inside(t, row - 1, col) ? av1_at(t, row - 1, col) : NULL;
    t->left    = av1_inside(t, row, col - 1) ? av1_at(t, row, col - 1) : NULL;
    t->up_uv   = t->has_chroma && av1_inside(t, row - (f->ss_y && bh4 == 1 ? 2 : 1), col);
    t->left_uv = t->has_chroma && av1_inside(t, row, col - (f->ss_x && bw4 == 1 ? 2 : 1));
}

/**
 * Decode a block.
 * @param t (Av1Tile*)
 * @param row (int)
 * @param col (int)
 * @param size (int)
 * @return (void)
 */
static void decode_block(Av1Tile* t, int row, int col, int size) {
    const Av1Frame* f = t->f;
    if (t->bad || size == BLOCK_INVALID ||
        av1_plane_size(size, f->ss_x, f->ss_y) == BLOCK_INVALID) {
        t->bad = true;
        return;
    }
    const int bw4 = BW4(size), bh4 = BH4(size);
    t->row  = row;
    t->col  = col;
    t->size = size;
    t->bw4  = bw4;
    t->bh4  = bh4;
    look_around(t);
    t->b                = arena_new(&t->d->blocks, Av1Block);
    t->b->size          = (u8)size;
    t->b->ref[1]        = -1;
    t->b->compound_idx  = 0;
    t->interintra       = false;
    t->use_filter_intra = false;
    (t->h->intra ? intra_frame_info : inter_frame_info)(t);
    memcpy(t->b->delta_lf, t->delta_lf, sizeof t->delta_lf);
    if (t->bad)
        return;
    for (int uv = 0; uv < 2; uv++)
        if (t->b->pal_n[uv])
            read_color_map(t, uv);
    read_block_tx(t);
    if (t->b->skip)
        reset_contexts(t);
    else
        find_quantizers(t);
    place_block(t);
    if (t->b->is_inter)
        predict_inter_block(t);
    for (int cy = 0; cy < MAX(1, bh4 >> 4); cy++)
        for (int cx = 0; cx < MAX(1, bw4 >> 4); cx++)
            residual_chunk(t, cx, cy);
}

/**
 * Return the size of the blocks a square of 8 << level samples is divided into.
 * @param part (int)
 * @param level (int)
 * @return (int)
 */
static int part_size(int part, int level) {
    static const u8 square[5] = {BLOCK_8X8, BLOCK_16X16, BLOCK_32X32, BLOCK_64X64, BLOCK_128X128};
    static const u8 flat[5]   = {BLOCK_8X4, BLOCK_16X8, BLOCK_32X16, BLOCK_64X32, BLOCK_128X64};
    static const u8 tall[5]   = {BLOCK_4X8, BLOCK_8X16, BLOCK_16X32, BLOCK_32X64, BLOCK_64X128};
    static const u8 flat4[5]  = {BLOCK_INVALID, BLOCK_16X4, BLOCK_32X8, BLOCK_64X16, BLOCK_INVALID};
    static const u8 tall4[5]  = {BLOCK_INVALID, BLOCK_4X16, BLOCK_8X32, BLOCK_16X64, BLOCK_INVALID};
    switch (part) {
    case PART_NONE:
        return square[level];
    case PART_HORZ:
    case PART_HORZ_A:
    case PART_HORZ_B:
        return flat[level];
    case PART_VERT:
    case PART_VERT_A:
    case PART_VERT_B:
        return tall[level];
    case PART_HORZ_4:
        return flat4[level];
    case PART_VERT_4:
        return tall4[level];
    default:
        return level ? square[level - 1] : BLOCK_4X4;
    }
}

/**
 * Read how a square is divided that reaches over an edge of the frame.
 * @param t (Av1Tile*)
 * @param cdf (const u16*)
 * @param level (int)
 * @param has_rows (bool)
 * @param has_cols (bool)
 * @return (int)
 */
static int forced_partition(Av1Tile* t, const u16* cdf, int level, bool has_rows, bool has_cols) {
    static const u8 across[] = {PART_VERT,   PART_SPLIT,  PART_HORZ_A,
                                PART_VERT_A, PART_VERT_B, PART_VERT_4};
    static const u8 along[]  = {PART_HORZ,   PART_SPLIT,  PART_HORZ_A,
                                PART_HORZ_B, PART_VERT_A, PART_HORZ_4};
    if (!has_rows && !has_cols)
        return PART_SPLIT;
    const u8* parts = has_cols ? across : along;
    u32 sum         = 0;
    for (int i = 0; i < 6; i++) {
        const int p = parts[i];
        if ((p < PART_HORZ_4 || level < 4) && (level || p <= PART_SPLIT))
            sum += (u32)((p ? cdf[p - 1] : 32768) - cdf[p]);
    }
    const u32 low = ((t->sym.range >> 8) * (sum >> 6) >> 1) + 4;
    return sym_below(&t->sym, low) ? PART_SPLIT : has_cols ? PART_HORZ : PART_VERT;
}

/**
 * Read how a square is divided; level 0 is one of 8x8.
 * @param t (Av1Tile*)
 * @param row (int)
 * @param col (int)
 * @param level (int)
 * @param has_rows (bool)
 * @param has_cols (bool)
 * @return (int)
 */
static int read_partition(Av1Tile* t, int row, int col, int level, bool has_rows, bool has_cols) {
    const bool up =
        av1_inside(t, row - 1, col) && av1_bw_log2[av1_at(t, row - 1, col)->size] <= level;
    const bool le =
        av1_inside(t, row, col - 1) && av1_bh_log2[av1_at(t, row, col - 1)->size] <= level;
    const int ctx = le * 2 + up;
    u16* cdf      = level == 0   ? t->cdf.part8[ctx]
                    : level == 1 ? t->cdf.part16[ctx]
                    : level == 2 ? t->cdf.part32[ctx]
                    : level == 3 ? t->cdf.part64[ctx]
                                 : t->cdf.part128[ctx];
    if (!has_rows || !has_cols)
        return forced_partition(t, cdf, level, has_rows, has_cols);
    return sym_read(&t->sym, cdf, level == 0 ? 4 : level == 4 ? 8 : 10);
}

/**
 * Decode a square of 8 << level samples.
 * @param t (Av1Tile*)
 * @param row (int)
 * @param col (int)
 * @param level (int)
 * @return (void)
 */
static void decode_partition(Av1Tile* t, int row, int col, int level) {
    const Av1Frame* f = t->f;
    if (row >= f->mi_rows || col >= f->mi_cols || t->bad)
        return;
    const int half = 1 << level, quarter = half >> 1;
    const bool has_rows = row + half < f->mi_rows, has_cols = col + half < f->mi_cols;
    const int part = read_partition(t, row, col, level, has_rows, has_cols);
    const int size = part_size(part, level), split = part_size(PART_SPLIT, level);
    switch (part) {
    case PART_NONE:
        decode_block(t, row, col, size);
        break;
    case PART_HORZ:
        decode_block(t, row, col, size);
        if (has_rows)
            decode_block(t, row + half, col, size);
        break;
    case PART_VERT:
        decode_block(t, row, col, size);
        if (has_cols)
            decode_block(t, row, col + half, size);
        break;
    case PART_SPLIT:
        for (int i = 0; i < 4; i++)
            if (level)
                decode_partition(t, row + (i >> 1) * half, col + (i & 1) * half, level - 1);
            else if (row + (i >> 1) < f->mi_rows && col + (i & 1) < f->mi_cols)
                decode_block(t, row + (i >> 1), col + (i & 1), BLOCK_4X4);
        break;
    case PART_HORZ_A:
        decode_block(t, row, col, split);
        decode_block(t, row, col + half, split);
        decode_block(t, row + half, col, size);
        break;
    case PART_HORZ_B:
        decode_block(t, row, col, size);
        decode_block(t, row + half, col, split);
        decode_block(t, row + half, col + half, split);
        break;
    case PART_VERT_A:
        decode_block(t, row, col, split);
        decode_block(t, row + half, col, split);
        decode_block(t, row, col + half, size);
        break;
    case PART_VERT_B:
        decode_block(t, row, col, size);
        decode_block(t, row, col + half, split);
        decode_block(t, row + half, col + half, split);
        break;
    default:
        for (int i = 0; i < 4; i++) {
            const int r = row + (part == PART_HORZ_4 ? i * quarter : 0);
            const int c = col + (part == PART_VERT_4 ? i * quarter : 0);
            if (r < f->mi_rows && c < f->mi_cols)
                decode_block(t, r, c, size);
        }
    }
}

/**
 * Read a number of min..max that is likely near ref.
 * @param t (Av1Tile*)
 * @param min (int)
 * @param max (int)
 * @param k (int)
 * @param ref (int)
 * @return (int)
 */
static int read_near(Av1Tile* t, int min, int max, int k, int ref) {
    const int count = max + 1 - min, r = ref - min;
    int base = 0, v = -1;
    for (int i = 0; v < 0; i++) {
        const int bits = i ? k + i - 1 : k, step = 1 << bits;
        if (count <= base + 3 * step)
            v = sym_uniform(&t->sym, count - base) + base;
        else if (!sym_bit(&t->sym))
            v = sym_bits(&t->sym, bits) + base;
        else
            base += step;
    }
    const bool low = r << 1 <= count;
    const int c    = low ? r : count - 1 - r;
    v              = v > 2 * c ? v : v & 1 ? c - ((v + 1) >> 1) : c + (v >> 1);
    return (low ? v : count - 1 - v) + min;
}

/**
 * Read how one unit of a plane is restored.
 * @param t (Av1Tile*)
 * @param plane (int)
 * @param u (Av1LrUnit*)
 * @return (void)
 */
static void read_lr_unit(Av1Tile* t, int plane, Av1LrUnit* u) {
    static const i8 low[3] = {-5, -23, -17}, high[3] = {10, 8, 46};
    static const i8 xqd_low[2] = {-96, -32}, xqd_high[2] = {31, 95};
    const int type = t->h->lr_type[plane];
    u->type        = type == RESTORE_WIENER    ? sym_flag(&t->sym, t->cdf.wiener) * RESTORE_WIENER
                     : type == RESTORE_SGRPROJ ? sym_flag(&t->sym, t->cdf.sgrproj) * RESTORE_SGRPROJ
                                               : (u8)sym_read(&t->sym, t->cdf.restoration, 3);
    if (u->type == RESTORE_WIENER)
        for (int pass = 0; pass < 2; pass++)
            for (int i = plane > 0; i < 3; i++)
                t->ref_wiener[plane][pass][i] = u->wiener[pass][i] =
                    (i8)read_near(t, low[i], high[i], i + 1, t->ref_wiener[plane][pass][i]);
    if (u->type != RESTORE_SGRPROJ)
        return;
    u->set = (u8)sym_bits(&t->sym, 4);
    for (int i = 0; i < 2; i++) {
        int v = 0;
        if (i ? u->set < 14 : u->set < 10 || u->set > 13)
            v = read_near(t, xqd_low[i], xqd_high[i], 4, t->ref_xqd[plane][i]);
        else if (i) {
            v = 128 - t->ref_xqd[plane][0];
            v = CLAMP(v, xqd_low[1], xqd_high[1]);
        }
        t->ref_xqd[plane][i] = u->xqd[i] = (i8)v;
    }
}

/**
 * Read the units of loop restoration that start in a superblock.
 * @param t (Av1Tile*)
 * @param row (int)
 * @param col (int)
 * @param size4 (int)
 * @return (void)
 */
static void read_lr(Av1Tile* t, int row, int col, int size4) {
    const Av1Frame* f = t->f;
    for (int p = 0; p < f->planes && !t->h->intrabc; p++) {
        if (t->h->lr_type[p] == RESTORE_NONE)
            continue;
        const int ss_x = p ? f->ss_x : 0, ss_y = p ? f->ss_y : 0, size = t->h->lr_size[p];
        const int rows = t->d->lr_rows[p], cols = t->d->lr_cols[p];
        const int num = (4 >> ss_x) * (t->h->use_superres ? t->h->superres_denom : 1);
        const int den = size * (t->h->use_superres ? 8 : 1);
        const int r0  = (row * (4 >> ss_y) + size - 1) / size,
                  r1  = MIN(rows, ((row + size4) * (4 >> ss_y) + size - 1) / size);
        const int c0  = (col * num + den - 1) / den,
                  c1  = MIN(cols, ((col + size4) * num + den - 1) / den);
        for (int r = r0; r < r1; r++)
            for (int c = c0; c < c1; c++)
                read_lr_unit(t, p, &t->d->lr[p][r * cols + c]);
    }
}

/**
 * Note which samples around a superblock are there.
 * @param t (Av1Tile*)
 * @param row (int)
 * @param col (int)
 * @param size4 (int)
 * @return (void)
 */
static void clear_decoded(Av1Tile* t, int row, int col, int size4) {
    for (int p = 0; p < t->f->planes; p++) {
        const int ss_x = p ? t->f->ss_x : 0, ss_y = p ? t->f->ss_y : 0;
        const int w = (t->col_end - col) >> ss_x, h = (t->row_end - row) >> ss_y;
        memset(t->decoded[p], 0, sizeof t->decoded[p]);
        for (int x = -1; x <= size4 >> ss_x; x++)
            t->decoded[p][0][x + 1] = x < w;
        for (int y = -1; y <= size4 >> ss_y; y++)
            t->decoded[p][y + 1][0] = y < h;
        t->decoded[p][(size4 >> ss_y) + 1][0] = 0;
    }
}

/**
 * Divide the memory of the contexts and empty those of the tile.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void start_contexts(Av1Tile* t) {
    const size_t each = t->d->above_size / 8;
    u8* at            = t->d->above;
    for (int p = 0; p < 3; p++) {
        t->above_level[p] = at + (size_t)p * each;
        t->above_dc[p]    = at + (size_t)(p + 3) * each;
    }
    t->above_segpred = at + 6 * each;
    t->above_txw     = at + 7 * each;
    memset(at, 0, 7 * each);
    memset(t->above_txw, 64, each);
}

/**
 * Decode a tile; false when it is damaged.
 * @param t (Av1Tile*)
 * @param data (Str)
 * @return (bool)
 */
bool av1_tile_decode(Av1Tile* t, Str data) {
    Av1Decoder* d = t->d;
    t->h          = &d->h;
    t->s          = &d->seq;
    t->f          = d->cur;
    t->cdf        = d->cur->cdfs;
    t->bad        = false;
    t->qindex     = d->h.qindex;
    t->sym        = (Av1Symbols){.p     = (const u8*)data.p,
                                 .end   = (const u8*)data.p + data.n,
                                 .count = -15,
                                 .range = 32768,
                                 .fixed = d->h.no_cdf_update};
    sym_fill(&t->sym);
    start_contexts(t);
    memset(t->delta_lf, 0, sizeof t->delta_lf);
    for (int p = 0; p < 3; p++) {
        for (int pass = 0; pass < 2; pass++)
            memcpy(t->ref_wiener[p][pass], (const i8[3]){3, -7, 15}, 3);
        t->ref_xqd[p][0] = -32;
        t->ref_xqd[p][1] = 31;
    }
    const int size4 = t->s->sb128 ? 32 : 16;
    for (int row = t->row_start; row < t->row_end; row += size4) {
        memset(t->left_level, 0, sizeof t->left_level);
        memset(t->left_dc, 0, sizeof t->left_dc);
        memset(t->left_segpred, 0, sizeof t->left_segpred);
        memset(t->left_txh, 64, sizeof t->left_txh);
        for (int col = t->col_start; col < t->col_end; col += size4) {
            t->read_deltas = d->h.delta_q;
            clear_decoded(t, row, col, size4);
            read_lr(t, row, col, size4);
            decode_partition(t, row, col, t->s->sb128 ? 4 : 3);
            if (t->bad || t->sym.over > 8)
                return false;
        }
    }
    return true;
}
