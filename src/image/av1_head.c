#include "av1.h"

/**
 * Read n bits, up to 32; zeros behind the end.
 * @param b (Av1Bits*)
 * @param n (int)
 * @return (u32)
 */
u32 av1_bits(Av1Bits* b, int n) {
    u32 v = 0;
    for (; n > 0; n--, b->at++)
        v = v << 1 | (b->at < b->n ? b->p[b->at >> 3] >> (7 - (b->at & 7)) & 1u : 0);
    return v;
}

/**
 * Read one bit.
 * @param b (Av1Bits*)
 * @return (bool)
 */
static bool flag(Av1Bits* b) { return av1_bits(b, 1); }

/**
 * Read a signed number of n bits, su(n).
 * @param b (Av1Bits*)
 * @param n (int)
 * @return (int)
 */
static int signed_bits(Av1Bits* b, int n) {
    const int v = (int)av1_bits(b, n), sign = 1 << (n - 1);
    return v & sign ? v - 2 * sign : v;
}

/**
 * Read a number below n, ns(n).
 * @param b (Av1Bits*)
 * @param n (int)
 * @return (int)
 */
static int below(Av1Bits* b, int n) {
    const int w = floor_log2((u32)n) + 1, m = (1 << w) - n, v = (int)av1_bits(b, w - 1);
    return v < m ? v : (v << 1) - m + (int)av1_bits(b, 1);
}

/**
 * Read color_config.
 * @param s (Av1Seq*)
 * @param b (Av1Bits*)
 * @return (bool)
 */
static bool color_config(Av1Seq* s, Av1Bits* b) {
    const bool high = flag(b);
    s->depth        = s->profile == 2 && high && flag(b) ? 12 : high ? 10 : 8;
    s->mono         = s->profile != 1 && flag(b);
    s->primaries = s->transfer = s->matrix = 2;
    if (flag(b)) {
        s->primaries = (u8)av1_bits(b, 8);
        s->transfer  = (u8)av1_bits(b, 8);
        s->matrix    = (u8)av1_bits(b, 8);
    }
    s->ss_x = s->ss_y = 1;
    s->chroma_pos     = 0;
    if (s->mono) {
        s->full_range = flag(b);
        s->uv_delta_q = false;
        return true;
    }
    if (s->primaries == 1 && s->transfer == 13 && s->matrix == 0) {
        s->full_range = true;
        s->ss_x = s->ss_y = 0;
        if (s->profile != 1 && !(s->profile == 2 && s->depth == 12))
            return false;
    } else {
        s->full_range = flag(b);
        if (s->profile == 1)
            s->ss_x = s->ss_y = 0;
        else if (s->profile == 2) {
            s->ss_x = s->depth == 12 ? flag(b) : 1;
            s->ss_y = s->depth == 12 && s->ss_x ? flag(b) : 0;
        }
        if (s->ss_x && s->ss_y)
            s->chroma_pos = (u8)av1_bits(b, 2);
    }
    s->uv_delta_q = flag(b);
    return true;
}

/**
 * Read what a sequence header says of timing, and its operating points.
 * @param s (Av1Seq*)
 * @param b (Av1Bits*)
 * @return (void)
 */
static void operating_points(Av1Seq* s, Av1Bits* b) {
    int delay_bits = 0;
    if (flag(b)) {
        av1_bits(b, 32);
        av1_bits(b, 32);
        s->equal_interval = flag(b);
        if (s->equal_interval) {
            int zeros = 0;
            while (zeros < 32 && !flag(b))
                zeros++;
            av1_bits(b, zeros < 32 ? zeros : 0);
        }
        s->model = flag(b);
        if (s->model) {
            delay_bits = (int)av1_bits(b, 5) + 1;
            av1_bits(b, 32);
            s->removal_bits = (u8)(av1_bits(b, 5) + 1);
            s->time_bits    = (u8)(av1_bits(b, 5) + 1);
        }
    }
    const bool initial_delay = flag(b);
    s->op_count              = (u8)(av1_bits(b, 5) + 1);
    for (int i = 0; i < s->op_count; i++) {
        s->op_idc[i] = (u16)av1_bits(b, 12);
        if (av1_bits(b, 5) > 7)
            flag(b);
        s->op_model[i] = s->model && flag(b);
        if (s->op_model[i]) {
            av1_bits(b, delay_bits);
            av1_bits(b, delay_bits);
            flag(b);
        }
        if (initial_delay && flag(b))
            av1_bits(b, 4);
    }
}

/**
 * Read which tools between frames the sequence allows.
 * @param s (Av1Seq*)
 * @param b (Av1Bits*)
 * @return (void)
 */
static void inter_tools(Av1Seq* s, Av1Bits* b) {
    s->interintra    = flag(b);
    s->masked        = flag(b);
    s->warped        = flag(b);
    s->dual_filter   = flag(b);
    const bool order = flag(b);
    s->jnt_comp      = order && flag(b);
    s->ref_mvs       = order && flag(b);
    s->screen        = flag(b) ? 2 : (u8)flag(b);
    s->integer_mv    = 2;
    if (s->screen && !flag(b))
        s->integer_mv = flag(b);
    s->order_bits = order ? (u8)(av1_bits(b, 3) + 1) : 0;
}

/**
 * Read a sequence header; false when it asks for what does not exist.
 * @param s (Av1Seq*)
 * @param b (Av1Bits*)
 * @return (bool)
 */
bool av1_sequence_header(Av1Seq* s, Av1Bits* b) {
    *s         = (Av1Seq){.screen = 2, .integer_mv = 2, .op_count = 1};
    s->profile = (u8)av1_bits(b, 3);
    s->still   = flag(b);
    s->reduced = flag(b);
    if (s->profile > 2)
        return false;
    if (s->reduced)
        av1_bits(b, 5);
    else
        operating_points(s, b);
    s->width_bits  = (u8)(av1_bits(b, 4) + 1);
    s->height_bits = (u8)(av1_bits(b, 4) + 1);
    s->width       = (int)av1_bits(b, s->width_bits) + 1;
    s->height      = (int)av1_bits(b, s->height_bits) + 1;
    s->frame_ids   = !s->reduced && flag(b);
    if (s->frame_ids) {
        s->id_delta_bits = (u8)(av1_bits(b, 4) + 2);
        s->id_bits       = (u8)(av1_bits(b, 3) + 1 + s->id_delta_bits);
    }
    s->sb128        = flag(b);
    s->filter_intra = flag(b);
    s->edge_filter  = flag(b);
    if (!s->reduced)
        inter_tools(s, b);
    s->superres    = flag(b);
    s->cdef        = flag(b);
    s->restoration = flag(b);
    if (!color_config(s, b))
        return false;
    s->grain = flag(b);
    return b->at <= b->n;
}

/**
 * Start the state a frame inherits from none.
 * @param d (Av1Decoder*)
 * @return (void)
 */
static void past_independence(Av1Decoder* d) {
    memset(&d->cur->seg, 0, sizeof d->cur->seg);
    d->cur->lf = (Av1LfDeltas){.ref = {1, 0, 0, 0, -1, 0, -1, -1}};
    for (int r = 0; r < 8; r++)
        for (int i = 0; i < 6; i++)
            d->prev_gm[r][i] = i % 3 == 2 ? 1 << 16 : 0;
}

/**
 * Set every counter of the distributions to 0.
 * @param c (Av1Cdfs*)
 * @return (void)
 */
static void clear_counters(Av1Cdfs* c) {
    u16* p = (u16*)c;
    for (int i = 0; av1_cdf_runs[i][0]; i++)
        for (int k = 0; k < av1_cdf_runs[i][0]; k++) {
            p += av1_cdf_runs[i][1];
            p[-1] = 0;
        }
}

/**
 * Read how large the frame is before the upscaling, and whether there is one.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @param width (int)
 * @param height (int)
 * @return (void)
 */
static void superres_params(Av1Decoder* d, Av1Bits* b, int width, int height) {
    Av1Frame* f         = d->cur;
    d->h.use_superres   = d->seq.superres && flag(b);
    d->h.superres_denom = d->h.use_superres ? (u8)(av1_bits(b, 3) + 9) : 8;
    f->width            = width;
    f->height           = height;
    f->coded_width      = (width * 8 + d->h.superres_denom / 2) / d->h.superres_denom;
    f->mi_cols          = 2 * ((f->coded_width + 7) >> 3);
    f->mi_rows          = 2 * ((height + 7) >> 3);
}

/**
 * Read frame_size and render_size.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @return (void)
 */
static void frame_size(Av1Decoder* d, Av1Bits* b) {
    int w = d->seq.width, h = d->seq.height;
    if (d->h.size_override) {
        w = (int)av1_bits(b, d->seq.width_bits) + 1;
        h = (int)av1_bits(b, d->seq.height_bits) + 1;
    }
    superres_params(d, b, w, h);
    d->cur->render_w = w;
    d->cur->render_h = h;
    if (flag(b)) {
        d->cur->render_w = (int)av1_bits(b, 16) + 1;
        d->cur->render_h = (int)av1_bits(b, 16) + 1;
    }
}

/**
 * Read frame_size_with_refs.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @return (void)
 */
static void frame_size_with_refs(Av1Decoder* d, Av1Bits* b) {
    for (int i = 0; i < AV1_NAMED; i++)
        if (flag(b)) {
            const Av1Frame* r = d->slot[d->h.ref_idx[i]];
            d->cur->render_w  = r->render_w;
            d->cur->render_h  = r->render_h;
            superres_params(d, b, r->width, r->height);
            return;
        }
    frame_size(d, b);
}

/**
 * Find the unused slot whose frame comes first or last among those before or after the current.
 * @param hints (const int[8])
 * @param used (u8*)
 * @param now (int)
 * @param after (bool)
 * @param latest (bool)
 * @return (int)
 */
static int find_ref(const int hints[8], u8* used, int now, bool after, bool latest) {
    int best = -1;
    for (int i = 0; i < AV1_SLOTS; i++)
        if (!(*used >> i & 1) && (hints[i] >= now) == after &&
            (best < 0 || (latest ? hints[i] >= hints[best] : hints[i] < hints[best])))
            best = i;
    if (best >= 0)
        *used |= (u8)(1 << best);
    return best;
}

/**
 * Work out the references of a frame that names only two (section 7.8).
 * @param d (Av1Decoder*)
 * @param last (int)
 * @param gold (int)
 * @return (bool)
 */
static bool set_frame_refs(Av1Decoder* d, int last, int gold) {
    static const u8 rest[5] = {LAST2_FRAME, LAST3_FRAME, BWDREF_FRAME, ALTREF2_FRAME, ALTREF_FRAME};
    int hints[8], *idx = d->h.ref_idx, first = 0;
    const int now = 1 << (d->seq.order_bits - 1);
    u8 used       = (u8)(1 << last | 1 << gold);
    for (int i = 0; i < AV1_SLOTS; i++) {
        hints[i] = now + av1_distance(&d->seq, d->slot[i]->order, d->h.order);
        if (hints[i] < hints[first])
            first = i;
    }
    if (hints[last] >= now || hints[gold] >= now)
        return false;
    for (int i = 0; i < AV1_NAMED; i++)
        idx[i] = -1;
    idx[0]                 = last;
    idx[GOLDEN_FRAME - 1]  = gold;
    idx[ALTREF_FRAME - 1]  = find_ref(hints, &used, now, true, true);
    idx[BWDREF_FRAME - 1]  = find_ref(hints, &used, now, true, false);
    idx[ALTREF2_FRAME - 1] = find_ref(hints, &used, now, true, false);
    for (int i = 0; i < 5; i++)
        if (idx[rest[i] - 1] < 0)
            idx[rest[i] - 1] = find_ref(hints, &used, now, false, true);
    for (int i = 0; i < AV1_NAMED; i++)
        if (idx[i] < 0)
            idx[i] = first;
    return true;
}

/**
 * Tell whether a frame can be predicted from another.
 * @param f (const Av1Frame*)
 * @param r (const Av1Frame*)
 * @return (bool)
 */
static bool ref_fits(const Av1Frame* f, const Av1Frame* r) {
    return r->depth == f->depth && r->ss_x == f->ss_x && r->ss_y == f->ss_y &&
           r->planes == f->planes && 2 * f->coded_width >= r->width && 2 * f->height >= r->height &&
           f->coded_width <= 16 * r->width && f->height <= 16 * r->height;
}

/**
 * Read what only frames have that are predicted from others.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @return (bool)
 */
static bool inter_header(Av1Decoder* d, Av1Bits* b) {
    Av1Head* h       = &d->h;
    const Av1Seq* s  = &d->seq;
    const bool brief = s->order_bits && flag(b);
    for (int i = 0; i < AV1_SLOTS; i++)
        if (!d->slot[i] && brief)
            return false;
    if (brief) {
        const int last = (int)av1_bits(b, 3), gold = (int)av1_bits(b, 3);
        if (!set_frame_refs(d, last, gold))
            return false;
    }
    for (int i = 0; i < AV1_NAMED; i++) {
        if (!brief)
            h->ref_idx[i] = (int)av1_bits(b, 3);
        if (s->frame_ids)
            av1_bits(b, s->id_delta_bits);
        if (!d->slot[h->ref_idx[i]])
            return false;
    }
    if (h->size_override && !h->resilient)
        frame_size_with_refs(d, b);
    else
        frame_size(d, b);
    h->hp_mv             = !h->integer_mv && flag(b);
    h->filter            = flag(b) ? FILTER_SWITCHABLE : (u8)av1_bits(b, 2);
    h->switchable_motion = flag(b);
    h->ref_mvs           = !h->resilient && s->ref_mvs && flag(b);
    for (int i = 0; i < AV1_NAMED; i++) {
        const Av1Frame* r     = d->slot[h->ref_idx[i]];
        d->cur->orders[i + 1] = r->order;
        h->sign_bias[i + 1]   = av1_distance(s, r->order, h->order) > 0;
        if (!ref_fits(d->cur, r))
            return false;
    }
    return true;
}

/**
 * Return the smallest k with size << k not below target.
 * @param size (int)
 * @param target (int)
 * @return (int)
 */
static int tile_log2(int size, int target) {
    int k = 0;
    while (size << k < target)
        k++;
    return k;
}

/**
 * Divide the superblocks of one direction evenly; returns how many tiles there are.
 * @param starts (int*)
 * @param sbs (int)
 * @param log2 (int)
 * @param shift (int)
 * @param mis (int)
 * @return (int)
 */
static int even_tiles(int* starts, int sbs, int log2, int shift, int mis) {
    const int step = (sbs + (1 << log2) - 1) >> log2;
    int n          = 0;
    for (int at = 0; at < sbs; at += step)
        starts[n++] = at << shift;
    starts[n] = mis;
    return n;
}

/**
 * Read the size of each tile of one direction; returns how many there are, 0 for too many.
 * @param b (Av1Bits*)
 * @param starts (int*)
 * @param sbs (int)
 * @param most (int)
 * @param shift (int)
 * @param mis (int)
 * @param widest (int*)
 * @return (int)
 */
static int uneven_tiles(Av1Bits* b, int* starts, int sbs, int most, int shift, int mis,
                        int* widest) {
    int n = 0;
    for (int at = 0; at < sbs; n++) {
        if (n == 64)
            return 0;
        starts[n]      = at << shift;
        const int size = below(b, MIN(sbs - at, most)) + 1;
        *widest        = MAX(*widest, size);
        at += size;
    }
    starts[n] = mis;
    return n;
}

/**
 * Read tile_info.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @return (bool)
 */
static bool tile_info(Av1Decoder* d, Av1Bits* b) {
    Av1Head* h      = &d->h;
    const int shift = d->seq.sb128 ? 5 : 4, round = (1 << shift) - 1;
    const int cols = (d->cur->mi_cols + round) >> shift, rows = (d->cur->mi_rows + round) >> shift;
    const int max_width = 4096 >> (shift + 2), max_area = (4096 * 2304) >> (2 * (shift + 2));
    const int min_cols = tile_log2(max_width, cols);
    const int min_all  = MAX(min_cols, tile_log2(max_area, rows * cols));
    if (flag(b)) {
        const int max_cols = tile_log2(1, MIN(cols, 64)), max_rows = tile_log2(1, MIN(rows, 64));
        h->tile_cols_log2 = min_cols;
        while (h->tile_cols_log2 < max_cols && flag(b))
            h->tile_cols_log2++;
        h->tile_cols = even_tiles(h->col_starts, cols, h->tile_cols_log2, shift, d->cur->mi_cols);
        h->tile_rows_log2 = MAX(min_all - h->tile_cols_log2, 0);
        while (h->tile_rows_log2 < max_rows && flag(b))
            h->tile_rows_log2++;
        if (h->tile_rows_log2 > 6 || h->tile_cols_log2 > 6)
            return false;
        h->tile_rows = even_tiles(h->row_starts, rows, h->tile_rows_log2, shift, d->cur->mi_rows);
    } else {
        int widest = 1, highest = 1;
        h->tile_cols =
            uneven_tiles(b, h->col_starts, cols, max_width, shift, d->cur->mi_cols, &widest);
        const int area = min_all ? rows * cols >> (min_all + 1) : rows * cols;
        h->tile_rows   = uneven_tiles(b, h->row_starts, rows, MAX(area / widest, 1), shift,
                                      d->cur->mi_rows, &highest);
        if (!h->tile_cols || !h->tile_rows)
            return false;
        h->tile_cols_log2 = tile_log2(1, h->tile_cols);
        h->tile_rows_log2 = tile_log2(1, h->tile_rows);
    }
    h->tile_context    = 0;
    h->tile_size_bytes = 0;
    if (h->tile_cols_log2 || h->tile_rows_log2) {
        h->tile_context    = (int)av1_bits(b, h->tile_cols_log2 + h->tile_rows_log2);
        h->tile_size_bytes = (int)av1_bits(b, 2) + 1;
    }
    return h->tile_context < h->tile_cols * h->tile_rows;
}

/**
 * Read a change of the quantizer index.
 * @param b (Av1Bits*)
 * @return (int)
 */
static int delta_q(Av1Bits* b) { return flag(b) ? signed_bits(b, 7) : 0; }

/**
 * Read quantization_params.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @return (void)
 */
static void quantization(Av1Decoder* d, Av1Bits* b) {
    Av1Head* h = &d->h;
    h->qindex  = (int)av1_bits(b, 8);
    memset(h->dq_dc, 0, sizeof h->dq_dc);
    memset(h->dq_ac, 0, sizeof h->dq_ac);
    h->dq_dc[0] = delta_q(b);
    if (!d->seq.mono) {
        const bool apart = d->seq.uv_delta_q && flag(b);
        h->dq_dc[1] = h->dq_dc[2] = delta_q(b);
        h->dq_ac[1] = h->dq_ac[2] = delta_q(b);
        if (apart) {
            h->dq_dc[2] = delta_q(b);
            h->dq_ac[2] = delta_q(b);
        }
    }
    h->qmatrix = flag(b);
    if (h->qmatrix) {
        h->qm[0] = (u8)av1_bits(b, 4);
        h->qm[1] = (u8)av1_bits(b, 4);
        h->qm[2] = d->seq.uv_delta_q ? (u8)av1_bits(b, 4) : h->qm[1];
    }
}

/**
 * Read segmentation_params.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @return (void)
 */
static void segmentation(Av1Decoder* d, Av1Bits* b) {
    static const u8 bits[SEG_FEATURES] = {8, 6, 6, 6, 6, 3, 0, 0};
    static const u8 max[SEG_FEATURES]  = {255, 63, 63, 63, 63, 7, 0, 0};
    Av1Head* h                         = &d->h;
    Av1Segments* seg                   = &d->cur->seg;
    h->seg_enabled                     = flag(b);
    h->seg_temporal                    = false;
    h->seg_update_map                  = true;
    if (!h->seg_enabled) {
        memset(seg, 0, sizeof *seg);
        h->seg_preskip = false;
        h->seg_last    = 0;
        return;
    }
    bool update = true;
    if (h->primary != AV1_NO_PRIMARY) {
        h->seg_update_map = flag(b);
        h->seg_temporal   = h->seg_update_map && flag(b);
        update            = flag(b);
    }
    for (int i = 0; update && i < AV1_SEGMENTS; i++)
        for (int k = 0; k < SEG_FEATURES; k++) {
            seg->on[i][k]   = flag(b);
            seg->data[i][k] = 0;
            if (!seg->on[i][k])
                continue;
            const int v     = k < SEG_REF ? signed_bits(b, bits[k] + 1) : (int)av1_bits(b, bits[k]);
            seg->data[i][k] = (i16)CLAMP(v, k < SEG_REF ? -max[k] : 0, max[k]);
        }
    h->seg_preskip = false;
    h->seg_last    = 0;
    for (int i = 0; i < AV1_SEGMENTS; i++)
        for (int k = 0; k < SEG_FEATURES; k++)
            if (seg->on[i][k]) {
                h->seg_last = (u8)i;
                h->seg_preskip |= k >= SEG_REF;
            }
}

/**
 * Read how blocks may change the quantizer and the loop filter.
 * @param h (Av1Head*)
 * @param b (Av1Bits*)
 * @return (void)
 */
static void delta_params(Av1Head* h, Av1Bits* b) {
    h->delta_q        = h->qindex > 0 && flag(b);
    h->delta_q_res    = h->delta_q ? (u8)av1_bits(b, 2) : 0;
    h->delta_lf       = h->delta_q && !h->intrabc && flag(b);
    h->delta_lf_res   = h->delta_lf ? (u8)av1_bits(b, 2) : 0;
    h->delta_lf_multi = h->delta_lf && flag(b);
}

/**
 * Work out which segments are coded without loss.
 * @param d (Av1Decoder*)
 * @return (void)
 */
static void find_lossless(Av1Decoder* d) {
    Av1Head* h       = &d->h;
    const bool plain = !h->dq_dc[0] && !h->dq_dc[1] && !h->dq_dc[2] && !h->dq_ac[1] && !h->dq_ac[2];
    h->lossless      = true;
    for (int i = 0; i < AV1_SEGMENTS; i++) {
        h->seg_lossless[i] = plain && av1_qindex(d, i, h->qindex) == 0;
        h->lossless &= h->seg_lossless[i];
    }
    h->all_lossless = h->lossless && d->cur->width == d->cur->coded_width;
}

/**
 * Read loop_filter_params.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @return (void)
 */
static void loop_filter(Av1Decoder* d, Av1Bits* b) {
    Av1Head* h = &d->h;
    memset(h->lf_level, 0, sizeof h->lf_level);
    h->lf_deltas = true;
    if (h->lossless || h->intrabc) {
        d->cur->lf = (Av1LfDeltas){.ref = {1, 0, 0, 0, -1, 0, -1, -1}};
        return;
    }
    h->lf_level[0] = (u8)av1_bits(b, 6);
    h->lf_level[1] = (u8)av1_bits(b, 6);
    if (!d->seq.mono && (h->lf_level[0] || h->lf_level[1])) {
        h->lf_level[2] = (u8)av1_bits(b, 6);
        h->lf_level[3] = (u8)av1_bits(b, 6);
    }
    h->lf_sharpness = (u8)av1_bits(b, 3);
    h->lf_deltas    = flag(b);
    if (!h->lf_deltas || !flag(b))
        return;
    for (int i = 0; i < 8; i++)
        if (flag(b))
            d->cur->lf.ref[i] = (i8)signed_bits(b, 7);
    for (int i = 0; i < 2; i++)
        if (flag(b))
            d->cur->lf.mode[i] = (i8)signed_bits(b, 7);
}

/**
 * Read cdef_params.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @return (void)
 */
static void cdef_params(Av1Decoder* d, Av1Bits* b) {
    Av1Head* h      = &d->h;
    h->cdef_damping = 3;
    h->cdef_bits    = 0;
    memset(h->cdef_pri, 0, sizeof h->cdef_pri);
    memset(h->cdef_sec, 0, sizeof h->cdef_sec);
    if (h->lossless || h->intrabc || !d->seq.cdef)
        return;
    h->cdef_damping = (u8)(av1_bits(b, 2) + 3);
    h->cdef_bits    = (u8)av1_bits(b, 2);
    for (int i = 0; i < 1 << h->cdef_bits; i++)
        for (int uv = 0; uv < (d->seq.mono ? 1 : 2); uv++) {
            h->cdef_pri[uv][i] = (u8)av1_bits(b, 4);
            const u32 sec      = av1_bits(b, 2);
            h->cdef_sec[uv][i] = (u8)(sec + (sec == 3));
        }
}

/**
 * Read lr_params.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @return (void)
 */
static void restoration_params(Av1Decoder* d, Av1Bits* b) {
    static const u8 types[4] = {RESTORE_NONE, RESTORE_SWITCHABLE, RESTORE_WIENER, RESTORE_SGRPROJ};
    Av1Head* h               = &d->h;
    bool any = false, chroma = false;
    memset(h->lr_type, 0, sizeof h->lr_type);
    if (h->all_lossless || h->intrabc || !d->seq.restoration)
        return;
    for (int p = 0; p < d->cur->planes; p++) {
        h->lr_type[p] = types[av1_bits(b, 2)];
        any |= h->lr_type[p] != RESTORE_NONE;
        chroma |= p && h->lr_type[p] != RESTORE_NONE;
    }
    if (!any)
        return;
    int shift = flag(b);
    if (d->seq.sb128)
        shift++;
    else if (shift)
        shift += flag(b);
    const int uv  = d->seq.ss_x && d->seq.ss_y && chroma && flag(b);
    h->lr_size[0] = 64 << shift;
    h->lr_size[1] = h->lr_size[2] = h->lr_size[0] >> uv;
}

/**
 * Find the two frames that blocks in skip mode are predicted from; false when there are none.
 * @param d (Av1Decoder*)
 * @return (bool)
 */
static bool skip_mode_frames(Av1Decoder* d) {
    Av1Head* h      = &d->h;
    const Av1Seq* s = &d->seq;
    int before = -1, after = -1, second = -1;
    if (h->intra || !h->reference_select || !s->order_bits)
        return false;
    const int* order = d->cur->orders + 1;
    for (int i = 0; i < AV1_NAMED; i++) {
        const int at = av1_distance(s, order[i], h->order);
        if (at < 0 && (before < 0 || av1_distance(s, order[i], order[before]) > 0))
            before = i;
        else if (at > 0 && (after < 0 || av1_distance(s, order[i], order[after]) < 0))
            after = i;
    }
    if (before < 0)
        return false;
    for (int i = 0; after < 0 && i < AV1_NAMED; i++)
        if (av1_distance(s, order[i], order[before]) < 0 &&
            (second < 0 || av1_distance(s, order[i], order[second]) > 0))
            second = i;
    if (after < 0)
        after = second;
    if (after < 0)
        return false;
    h->skip_ref[0] = (u8)(LAST_FRAME + MIN(before, after));
    h->skip_ref[1] = (u8)(LAST_FRAME + MAX(before, after));
    return true;
}

/**
 * Undo that a number is coded by its distance from r.
 * @param r (int)
 * @param v (int)
 * @return (int)
 */
static int inverse_recenter(int r, int v) {
    return v > 2 * r ? v : v & 1 ? r - ((v + 1) >> 1) : r + (v >> 1);
}

/**
 * Read a number of -mx..mx that is likely near r.
 * @param b (Av1Bits*)
 * @param mx (int)
 * @param r (int)
 * @return (int)
 */
static int subexp_near(Av1Bits* b, int mx, int r) {
    const int count = 2 * mx + 1;
    int base = 0, v = -1;
    r += mx;
    for (int i = 0; v < 0; i++) {
        const int bits = i ? 2 + i : 3, step = 1 << bits;
        if (count <= base + 3 * step)
            v = below(b, count - base) + base;
        else if (!flag(b))
            v = (int)av1_bits(b, bits) + base;
        else
            base += step;
    }
    return (r << 1 <= count ? inverse_recenter(r, v)
                            : count - 1 - inverse_recenter(count - 1 - r, v)) -
           mx;
}

/**
 * Read global_motion_params.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @return (void)
 */
static void global_motion(Av1Decoder* d, Av1Bits* b) {
    static const u8 order[6] = {2, 3, 4, 5, 0, 1};
    Av1Head* h               = &d->h;
    for (int r = 0; r < 8; r++) {
        i32* m        = d->cur->gm[r];
        h->gm_type[r] = GM_IDENTITY;
        for (int i = 0; i < 6; i++)
            m[i] = i % 3 == 2 ? 1 << 16 : 0;
        if (h->intra || r == 0 || !flag(b))
            continue;
        const int type = flag(b) ? GM_ROTZOOM : flag(b) ? GM_TRANSLATION : GM_AFFINE;
        h->gm_type[r]  = (u8)type;
        for (int k = type == GM_TRANSLATION ? 4 : 0; k < 6; k++) {
            const int i = order[k];
            if (type == GM_ROTZOOM && (i == 4 || i == 5)) {
                m[i] = i == 4 ? -m[3] : m[2];
                continue;
            }
            const bool lone = type == GM_TRANSLATION;
            const int bits  = i >= 2 ? 12 : lone ? 9 - !h->hp_mv : 12;
            const int prec  = i >= 2 ? 15 : lone ? 3 - !h->hp_mv : 6;
            const int diff = 16 - prec, one = i % 3 == 2 ? 1 << 16 : 0;
            const int near = (d->prev_gm[r][i] >> diff) - (one >> diff);
            m[i]           = (subexp_near(b, 1 << bits, near) * (1 << diff)) + one;
        }
    }
}

/**
 * Read the points of one curve of the film grain; false when they do not rise.
 * @param g (Av1Grain*)
 * @param b (Av1Bits*)
 * @param plane (int)
 * @param most (int)
 * @return (bool)
 */
static bool grain_points(Av1Grain* g, Av1Bits* b, int plane, int most) {
    g->n[plane] = (u8)av1_bits(b, 4);
    if (g->n[plane] > most)
        return false;
    for (int i = 0; i < g->n[plane]; i++) {
        g->x[plane][i] = (u8)av1_bits(b, 8);
        g->y[plane][i] = (u8)av1_bits(b, 8);
        if (i && g->x[plane][i] <= g->x[plane][i - 1])
            return false;
    }
    return true;
}

/**
 * Read film_grain_params.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @return (bool)
 */
static bool film_grain(Av1Decoder* d, Av1Bits* b) {
    const Av1Seq* s = &d->seq;
    Av1Grain* g     = &d->cur->grain;
    memset(g, 0, sizeof *g);
    if (!s->grain || (!d->h.show && !d->h.showable) || !flag(b))
        return true;
    const u16 seed = (u16)av1_bits(b, 16);
    if (d->h.type == FRAME_INTER && !flag(b)) {
        const Av1Frame* from = d->slot[av1_bits(b, 3)];
        if (!from)
            return false;
        *g      = from->grain;
        g->seed = seed;
        return true;
    }
    g->apply = true;
    g->seed  = seed;
    if (!grain_points(g, b, 0, 14))
        return false;
    g->chroma_from_luma = !s->mono && flag(b);
    if (!s->mono && !g->chroma_from_luma && !(s->ss_x && s->ss_y && !g->n[0]))
        if (!grain_points(g, b, 1, 10) || !grain_points(g, b, 2, 10))
            return false;
    g->scaling      = (u8)(av1_bits(b, 2) + 8);
    g->lag          = (u8)av1_bits(b, 2);
    const int luma  = 2 * g->lag * (g->lag + 1);
    const int count = luma + (g->n[0] > 0);
    for (int p = 0; p < 3; p++)
        if (p ? g->chroma_from_luma || g->n[p] : g->n[0] > 0)
            for (int i = 0; i < (p ? count : luma); i++)
                g->ar[p][i] = (i16)((int)av1_bits(b, 8) - 128);
    g->shift       = (u8)(av1_bits(b, 2) + 6);
    g->scale_shift = (u8)av1_bits(b, 2);
    for (int p = 1; p < 3; p++)
        if (g->n[p]) {
            g->mult[p]      = (i16)((int)av1_bits(b, 8) - 128);
            g->luma_mult[p] = (i16)((int)av1_bits(b, 8) - 128);
            g->offset[p]    = (i16)((int)av1_bits(b, 9) - 256);
        }
    g->overlap = flag(b);
    g->clip    = flag(b);
    return true;
}

/**
 * Tell whether an operating point has the layer of a frame; 0 has all.
 * @param idc (int)
 * @param layer (int)
 * @return (bool)
 */
static bool has_layer(int idc, int layer) {
    return !idc || ((idc >> (layer & 7) & 1) && (idc >> (8 + (layer >> 3)) & 1));
}

/**
 * Read the order of the frames in all slots, and empty those that hold another one.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @return (void)
 */
static void check_slots(Av1Decoder* d, Av1Bits* b) {
    for (int i = 0; i < AV1_SLOTS; i++) {
        const int order = (int)av1_bits(b, d->seq.order_bits);
        if (d->slot[i] && d->slot[i]->order != order) {
            av1_frame_unref(d->slot[i]);
            d->slot[i] = NULL;
        }
    }
}

/**
 * Read the start of a frame header, up to where intra and inter frames differ.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @param layer (int)
 * @return (bool)
 */
static bool frame_start(Av1Decoder* d, Av1Bits* b, int layer) {
    Av1Head* h       = &d->h;
    const Av1Seq* s  = &d->seq;
    h->no_cdf_update = flag(b);
    h->screen_tools  = s->screen == 2 ? flag(b) : s->screen;
    h->integer_mv    = h->screen_tools && (s->integer_mv == 2 ? flag(b) : s->integer_mv);
    h->integer_mv |= h->intra;
    h->id            = s->frame_ids ? (int)av1_bits(b, s->id_bits) : 0;
    h->size_override = h->type == FRAME_SWITCH || (!s->reduced && flag(b));
    h->order         = (int)av1_bits(b, s->order_bits);
    h->primary       = h->intra || h->resilient ? AV1_NO_PRIMARY : (u8)av1_bits(b, 3);
    if (s->model && flag(b))
        for (int i = 0; i < s->op_count; i++)
            if (s->op_model[i] && has_layer(s->op_idc[i], layer))
                av1_bits(b, s->removal_bits);
    const bool all = h->type == FRAME_SWITCH || (h->type == FRAME_KEY && h->show);
    h->refresh     = all ? 0xFF : (u8)av1_bits(b, 8);
    if (h->type == FRAME_INTRA_ONLY && h->refresh == 0xFF)
        return false;
    if ((!h->intra || h->refresh != 0xFF) && h->resilient && s->order_bits)
        check_slots(d, b);
    return true;
}

/**
 * Take over what the frame continues, or start anew.
 * @param d (Av1Decoder*)
 * @return (bool)
 */
static bool inherit(Av1Decoder* d) {
    if (d->h.primary == AV1_NO_PRIMARY) {
        memcpy(&d->cur->cdfs, av1_cdf_init, offsetof(Av1Cdfs, coef));
        past_independence(d);
        return true;
    }
    const Av1Frame* from = d->slot[d->h.ref_idx[d->h.primary]];
    d->cur->cdfs         = from->cdfs;
    clear_counters(&d->cur->cdfs);
    memcpy(d->prev_gm, from->gm, sizeof d->prev_gm);
    d->cur->lf  = from->lf;
    d->cur->seg = from->seg;
    if (from->mi_cols == d->cur->mi_cols && from->mi_rows == d->cur->mi_rows)
        d->prev_segments = from->segments;
    return true;
}

/**
 * Read the rest of a frame header, from the tiles on.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @return (bool)
 */
static bool frame_tools(Av1Decoder* d, Av1Bits* b) {
    Av1Head* h = &d->h;
    if (!tile_info(d, b))
        return false;
    quantization(d, b);
    segmentation(d, b);
    delta_params(h, b);
    if (h->primary == AV1_NO_PRIMARY) {
        const int set = h->qindex <= 20 ? 0 : h->qindex <= 60 ? 1 : h->qindex <= 120 ? 2 : 3;
        memcpy(&d->cur->cdfs.coef, av1_coef_cdf_init + (size_t)set * sizeof(Av1CoefCdfs) / 2,
               sizeof(Av1CoefCdfs));
    }
    if (!h->seg_enabled)
        d->prev_segments = NULL;
    find_lossless(d);
    loop_filter(d, b);
    cdef_params(d, b);
    restoration_params(d, b);
    h->tx_select        = !h->lossless && flag(b);
    h->reference_select = !h->intra && flag(b);
    h->skip_mode        = skip_mode_frames(d) && flag(b);
    h->warped           = !h->intra && !h->resilient && d->seq.warped && flag(b);
    h->reduced_tx       = flag(b);
    global_motion(d, b);
    return film_grain(d, b) && b->at <= b->n;
}

/**
 * Read a frame header and set up the frame, without memory for its samples.
 * @param d (Av1Decoder*)
 * @param b (Av1Bits*)
 * @param layer (int)
 * @param existing (int*)
 * @return (bool)
 */
bool av1_frame_header(Av1Decoder* d, Av1Bits* b, int layer, int* existing) {
    const Av1Seq* s = &d->seq;
    Av1Head* h      = &d->h;
    *h              = (Av1Head){.type = FRAME_KEY, .show = true, .resilient = true};
    *existing       = -1;
    if (!s->reduced) {
        if (flag(b)) {
            *existing = (int)av1_bits(b, 3);
            return b->at <= b->n;
        }
        h->type = (u8)av1_bits(b, 2);
        h->show = flag(b);
        if (h->show && s->model && !s->equal_interval)
            av1_bits(b, s->time_bits);
        h->showable  = h->show ? h->type != FRAME_KEY : flag(b);
        h->resilient = h->type == FRAME_SWITCH || (h->type == FRAME_KEY && h->show) || flag(b);
    }
    h->intra = h->type == FRAME_KEY || h->type == FRAME_INTRA_ONLY;
    if (!frame_start(d, b, layer))
        return false;
    av1_frame_unref(d->cur);
    d->cur           = xcalloc(1, sizeof *d->cur);
    d->prev_segments = NULL;
    Av1Frame* f      = d->cur;
    f->refs          = 1;
    f->depth         = s->depth;
    f->ss_x          = s->ss_x;
    f->ss_y          = s->ss_y;
    f->planes        = s->mono ? 1 : 3;
    f->type          = h->type;
    f->showable      = h->showable;
    f->id            = h->id;
    f->order         = h->order;
    if (h->intra) {
        frame_size(d, b);
        h->intrabc = h->screen_tools && f->width == f->coded_width && flag(b);
    } else if (!inter_header(d, b))
        return false;
    if ((u64)f->width * (u64)f->height > d->limit)
        return false;
    h->no_end_update = s->reduced || h->no_cdf_update || flag(b);
    return inherit(d) && frame_tools(d, b);
}
