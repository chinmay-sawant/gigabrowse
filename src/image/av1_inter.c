#include "av1_sym.h"

/**
 * Count how often the neighbours use one of the frames in a set of bits.
 * @param t (const Av1Tile*)
 * @param set (int)
 * @return (int)
 */
static int count_refs(const Av1Tile* t, int set) {
    const Av1Block* near[2] = {t->up, t->left};
    int n                   = 0;
    for (int i = 0; i < 2; i++)
        for (int k = 0; near[i] && k < 2; k++)
            n += near[i]->ref[k] > INTRA_FRAME && (set >> near[i]->ref[k] & 1);
    return n;
}

/**
 * Compare how often the neighbours use the frames of two sets: 0 less, 1 the same, 2 more.
 * @param t (const Av1Tile*)
 * @param a (int)
 * @param b (int)
 * @return (int)
 */
static int compare_refs(const Av1Tile* t, int a, int b) {
    const int x = count_refs(t, a), y = count_refs(t, b);
    return x < y ? 0 : x == y ? 1 : 2;
}

enum { S_LAST = 2, S_LAST2 = 4, S_LAST3 = 8, S_GOLD = 16, S_BWD = 32, S_ALT2 = 64, S_ALT = 128 };

/**
 * Tell whether a frame is one of the backward references.
 * @param ref (int)
 * @return (bool)
 */
static bool backward(int ref) { return ref >= BWDREF_FRAME; }

/**
 * Return the context of comp_mode.
 * @param t (const Av1Tile*)
 * @return (int)
 */
static int comp_mode_ctx(const Av1Tile* t) {
    const Av1Block *up = t->up, *le = t->left;
    if (!up && !le)
        return 1;
    if (!up || !le) {
        const Av1Block* one = up ? up : le;
        return one->ref[1] <= INTRA_FRAME ? backward(one->ref[0]) : 3;
    }
    const bool up_single = up->ref[1] <= INTRA_FRAME, le_single = le->ref[1] <= INTRA_FRAME;
    if (up_single && le_single)
        return backward(up->ref[0]) ^ backward(le->ref[0]);
    if (!up_single && !le_single)
        return 4;
    const int ref = up_single ? up->ref[0] : le->ref[0];
    return 2 + (backward(ref) || ref <= INTRA_FRAME);
}

/**
 * Return the context of comp_ref_type.
 * @param t (const Av1Tile*)
 * @return (int)
 */
static int comp_type_ctx(const Av1Tile* t) {
    const Av1Block* near[2] = {t->up, t->left};
    bool inter[2], comp[2], uni[2];
    for (int i = 0; i < 2; i++) {
        const Av1Block* b = near[i];
        inter[i]          = b && b->ref[0] > INTRA_FRAME;
        comp[i]           = inter[i] && b->ref[1] > INTRA_FRAME;
        uni[i]            = comp[i] && backward(b->ref[0]) == backward(b->ref[1]);
    }
    if (inter[0] && inter[1]) {
        const int same = backward(near[0]->ref[0]) == backward(near[1]->ref[0]);
        if (!comp[0] && !comp[1])
            return 1 + 2 * same;
        if (!comp[0] || !comp[1])
            return uni[comp[1]] ? 3 + same : 1;
        if (!uni[0] && !uni[1])
            return 0;
        if (!uni[0] || !uni[1])
            return 2;
        return 3 + ((near[0]->ref[0] == BWDREF_FRAME) == (near[1]->ref[0] == BWDREF_FRAME));
    }
    if (near[0] && near[1])
        return comp[0] ? 1 + 2 * uni[0] : comp[1] ? 1 + 2 * uni[1] : 2;
    return comp[0] ? 4 * uni[0] : comp[1] ? 4 * uni[1] : 2;
}

/**
 * Read the two frames of a block when both lie in the same direction.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void read_uni_refs(Av1Tile* t) {
    i8* ref = t->b->ref;
    int ctx = compare_refs(t, S_LAST | S_LAST2 | S_LAST3 | S_GOLD, S_BWD | S_ALT2 | S_ALT);
    ref[0]  = LAST_FRAME;
    if (sym_flag(&t->sym, t->cdf.uni_comp_ref[ctx][0])) {
        ref[0] = BWDREF_FRAME;
        ref[1] = ALTREF_FRAME;
        return;
    }
    ctx    = compare_refs(t, S_LAST2, S_LAST3 | S_GOLD);
    ref[1] = LAST2_FRAME;
    if (!sym_flag(&t->sym, t->cdf.uni_comp_ref[ctx][1]))
        return;
    ctx    = compare_refs(t, S_LAST3, S_GOLD);
    ref[1] = sym_flag(&t->sym, t->cdf.uni_comp_ref[ctx][2]) ? GOLDEN_FRAME : LAST3_FRAME;
}

/**
 * Read one forward frame; the distributions of a single reference start at `at`.
 * @param t (Av1Tile*)
 * @param cdf (u16[3][6][3])
 * @param comp (u16[3][3][3])
 * @return (int)
 */
static int read_forward(Av1Tile* t, u16 cdf[3][6][3], u16 comp[3][3][3]) {
    const int a = compare_refs(t, S_LAST | S_LAST2, S_LAST3 | S_GOLD);
    if (sym_flag(&t->sym, comp ? comp[a][0] : cdf[a][2])) {
        const int c = compare_refs(t, S_LAST3, S_GOLD);
        return sym_flag(&t->sym, comp ? comp[c][2] : cdf[c][4]) ? GOLDEN_FRAME : LAST3_FRAME;
    }
    const int b = compare_refs(t, S_LAST, S_LAST2);
    return sym_flag(&t->sym, comp ? comp[b][1] : cdf[b][3]) ? LAST2_FRAME : LAST_FRAME;
}

/**
 * Read one backward frame, of a single reference or, with comp, of a pair.
 * @param t (Av1Tile*)
 * @param cdf (u16[3][6][3])
 * @param comp (u16[3][2][3])
 * @return (int)
 */
static int read_backward(Av1Tile* t, u16 cdf[3][6][3], u16 comp[3][2][3]) {
    const int a = compare_refs(t, S_BWD | S_ALT2, S_ALT);
    if (sym_flag(&t->sym, comp ? comp[a][0] : cdf[a][1]))
        return ALTREF_FRAME;
    const int b = compare_refs(t, S_BWD, S_ALT2);
    return sym_flag(&t->sym, comp ? comp[b][1] : cdf[b][5]) ? ALTREF2_FRAME : BWDREF_FRAME;
}

/**
 * Read which frames the block is predicted from.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void read_ref_frames(Av1Tile* t) {
    Av1Block* b = t->b;
    b->ref[1]   = -1;
    if (b->skip_mode) {
        b->ref[0] = (i8)t->h->skip_ref[0];
        b->ref[1] = (i8)t->h->skip_ref[1];
        return;
    }
    if (av1_feature(t->d, b->segment, SEG_REF)) {
        b->ref[0] = (i8)t->f->seg.data[b->segment][SEG_REF];
        return;
    }
    if (av1_feature(t->d, b->segment, SEG_SKIP) || av1_feature(t->d, b->segment, SEG_GLOBALMV)) {
        b->ref[0] = LAST_FRAME;
        return;
    }
    if (t->h->reference_select && MIN(t->bw4, t->bh4) >= 2 &&
        sym_flag(&t->sym, t->cdf.comp_mode[comp_mode_ctx(t)])) {
        if (!sym_flag(&t->sym, t->cdf.comp_ref_type[comp_type_ctx(t)])) {
            read_uni_refs(t);
            return;
        }
        b->ref[0] = (i8)read_forward(t, NULL, t->cdf.comp_ref);
        b->ref[1] = (i8)read_backward(t, NULL, t->cdf.comp_bwd);
        return;
    }
    const int ctx = compare_refs(t, S_LAST | S_LAST2 | S_LAST3 | S_GOLD, S_BWD | S_ALT2 | S_ALT);
    b->ref[0]     = (i8)(sym_flag(&t->sym, t->cdf.single_ref[ctx][0])
                             ? read_backward(t, t->cdf.single_ref, NULL)
                             : read_forward(t, t->cdf.single_ref, NULL));
}

/**
 * Read by how much one part of a motion vector differs from the predicted one.
 * @param t (Av1Tile*)
 * @param c (Av1MvCdfs*)
 * @param part (int)
 * @return (int)
 */
static int read_mv_part(Av1Tile* t, Av1MvCdfs* c, int part) {
    Av1Symbols* s   = &t->sym;
    const bool sign = sym_flag(s, c->sign[part]);
    const int cls   = sym_read(s, c->cls[part], 11);
    int whole = 0, fraction = 3, high = 1;
    if (cls == 0)
        whole = sym_flag(s, c->class0_bit[part]);
    else
        for (int i = 0; i < cls; i++)
            whole |= sym_flag(s, c->bits[part][i]) << i;
    if (!t->h->integer_mv)
        fraction = sym_read(s, cls ? c->fr[part] : c->class0_fr[part][whole], 4);
    if (t->h->hp_mv)
        high = sym_flag(s, cls ? c->hp[part] : c->class0_hp[part]);
    const int size = (cls ? 2 << (cls + 2) : 0) + (whole << 3 | fraction << 1 | high) + 1;
    return sign ? -size : size;
}

/**
 * Read a motion vector; false when it is longer than allowed.
 * @param t (Av1Tile*)
 * @param list (int)
 * @return (bool)
 */
static bool read_mv(Av1Tile* t, int list) {
    Av1MvCdfs* c    = &t->cdf.mv[t->intrabc];
    const int joint = sym_read(&t->sym, c->joint, 4);
    int y = t->pred_mv[list].y, x = t->pred_mv[list].x;
    if (joint & 2)
        y += read_mv_part(t, c, 0);
    if (joint & 1)
        x += read_mv_part(t, c, 1);
    if (abs(y) >= 1 << 14 || abs(x) >= 1 << 14)
        return false;
    t->b->mv[list] = (Mv){(i16)y, (i16)x};
    return true;
}

/**
 * Return the mode that a pair of modes has for one of its frames.
 * @param mode (int)
 * @param list (int)
 * @return (int)
 */
static int mode_of(int mode, int list) {
    static const u8 pairs[8][2] = {{NEARESTMV, NEARESTMV}, {NEARMV, NEARMV}, {NEARESTMV, NEWMV},
                                   {NEWMV, NEARESTMV},     {NEARMV, NEWMV},  {NEWMV, NEARMV},
                                   {GLOBALMV, GLOBALMV},   {NEWMV, NEWMV}};
    return mode < NEAREST_NEARESTMV ? mode : pairs[mode - NEAREST_NEARESTMV][list];
}

/**
 * Set the motion vectors of the block.
 * @param t (Av1Tile*)
 * @param compound (bool)
 * @return (void)
 */
static void assign_mvs(Av1Tile* t, bool compound) {
    for (int i = 0; i < 1 + compound; i++) {
        const int mode = mode_of(t->b->y_mode, i);
        const int at  = mode == NEARESTMV || (mode == NEWMV && t->stack_n <= 1) ? 0 : t->ref_mv_idx;
        t->pred_mv[i] = mode == GLOBALMV ? t->global_mv[i] : t->stack[at][i];
        if (mode == NEWMV)
            t->bad |= !read_mv(t, i);
        else
            t->b->mv[i] = t->pred_mv[i];
    }
}

/**
 * Tell whether a copy inside the frame takes samples that are there (section 6.10.25).
 * @param t (const Av1Tile*)
 * @return (bool)
 */
static bool copy_allowed(const Av1Tile* t) {
    const Mv mv = t->b->mv[0];
    const int w = t->bw4 * 4, h = t->bh4 * 4, sb = t->s->sb128 ? 128 : 64;
    if ((mv.y & 7) || (mv.x & 7))
        return false;
    int top = t->row * 4 + (mv.y >> 3), left = t->col * 4 + (mv.x >> 3);
    const int bottom = top + h, right = left + w;
    if (t->has_chroma && w < 8 && t->f->ss_x)
        left -= 4;
    if (t->has_chroma && h < 8 && t->f->ss_y)
        top -= 4;
    if (top < t->row_start * 4 || left < t->col_start * 4 || bottom > t->row_end * 4 ||
        right > t->col_end * 4)
        return false;
    const int row = t->row * 4 / sb, col = t->col * 4 >> 6;
    const int from_row = (bottom - 1) / sb, from_col = (right - 1) >> 6;
    const int each = ((t->col_end - t->col_start - 1) >> 4) + 1;
    return from_row * each + from_col < row * each + col - 4 && from_row <= row &&
           from_col < col - 4 + (5 + t->s->sb128) * (row - from_row);
}

/**
 * Read where a block is copied from in its own frame; false when that is not allowed.
 * @param t (Av1Tile*)
 * @return (bool)
 */
bool av1_intrabc_info(Av1Tile* t) {
    av1_find_mv_stack(t, false);
    Mv pred = t->stack[0][0];
    if (!pred.y && !pred.x)
        pred = t->stack[1][0];
    if (!pred.y && !pred.x) {
        const int sb4 = t->s->sb128 ? 32 : 16;
        if (t->row - sb4 < t->row_start)
            pred.x = (i16)(-(sb4 * 4 + 256) * 8);
        else
            pred.y = (i16)(-(sb4 * 4 * 8));
    }
    t->pred_mv[0] = pred;
    return read_mv(t, 0) && copy_allowed(t);
}

/**
 * Read the mode of an inter block.
 * @param t (Av1Tile*)
 * @param compound (bool)
 * @return (void)
 */
static void read_mode(Av1Tile* t, bool compound) {
    static const u8 map[3][5] = {{0, 1, 1, 1, 1}, {1, 2, 3, 4, 4}, {4, 4, 5, 6, 7}};
    Av1Block* b               = t->b;
    if (b->skip_mode)
        b->y_mode = NEAREST_NEARESTMV;
    else if (av1_feature(t->d, b->segment, SEG_SKIP) || av1_feature(t->d, b->segment, SEG_GLOBALMV))
        b->y_mode = GLOBALMV;
    else if (compound) {
        const int ctx = map[t->ref_ctx >> 1][MIN(t->new_ctx, 4)];
        b->y_mode     = (u8)(NEAREST_NEARESTMV + sym_read(&t->sym, t->cdf.compound_mode[ctx], 8));
    } else if (!sym_flag(&t->sym, t->cdf.new_mv[t->new_ctx]))
        b->y_mode = NEWMV;
    else if (!sym_flag(&t->sym, t->cdf.zero_mv[t->zero_ctx]))
        b->y_mode = GLOBALMV;
    else
        b->y_mode = sym_flag(&t->sym, t->cdf.ref_mv[t->ref_ctx]) ? NEARMV : NEARESTMV;
    const int m     = b->y_mode;
    const bool near = m == NEARMV || m == NEAR_NEARMV || m == NEAR_NEWMV || m == NEW_NEARMV;
    t->ref_mv_idx   = near;
    if (!near && m != NEWMV && m != NEW_NEWMV)
        return;
    for (int i = near; i < near + 2 && t->stack_n > i + 1; i++) {
        if (!sym_flag(&t->sym, t->cdf.drl[t->drl_ctx[i]]))
            return;
        t->ref_mv_idx = i + 1;
    }
}

/**
 * Read whether an intra prediction is mixed in.
 * @param t (Av1Tile*)
 * @param compound (bool)
 * @return (void)
 */
static void read_interintra(Av1Tile* t, bool compound) {
    static const u8 group[BLOCK_SIZES] = {
        [BLOCK_8X8] = 0,   [BLOCK_8X16] = 0,  [BLOCK_16X8] = 0, [BLOCK_16X16] = 1,
        [BLOCK_16X32] = 1, [BLOCK_32X16] = 1, [BLOCK_32X32] = 2};
    t->interintra = !t->b->skip_mode && t->s->interintra && !compound && t->size >= BLOCK_8X8 &&
                    t->size <= BLOCK_32X32 && sym_flag(&t->sym, t->cdf.interintra[group[t->size]]);
    if (!t->interintra)
        return;
    t->interintra_mode = (u8)sym_read(&t->sym, t->cdf.interintra_mode[group[t->size]], 4);
    t->b->ref[1]       = INTRA_FRAME;
    t->angle[0] = t->angle[1] = 0;
    t->wedge_interintra       = sym_flag(&t->sym, t->cdf.wedge_interintra[t->size]);
    t->wedge_sign             = 0;
    if (t->wedge_interintra)
        t->wedge_index = (u8)sym_read(&t->sym, t->cdf.wedge_index[t->size], 16);
}

/**
 * Read whether neighbours or a warp take part in the motion.
 * @param t (Av1Tile*)
 * @param compound (bool)
 * @return (void)
 */
static void read_motion_mode(Av1Tile* t, bool compound) {
    const Av1Block* b = t->b;
    t->motion_mode    = MOTION_SIMPLE;
    if (b->skip_mode || !t->h->switchable_motion || MIN(t->bw4, t->bh4) < 2)
        return;
    if (!t->h->integer_mv && (b->y_mode == GLOBALMV || b->y_mode == GLOBAL_GLOBALMV) &&
        t->h->gm_type[b->ref[0]] > GM_TRANSLATION)
        return;
    if (compound || b->ref[1] == INTRA_FRAME || !av1_overlappable(t))
        return;
    av1_find_warp_samples(t);
    if (t->h->integer_mv || !t->samples_n || !t->h->warped || av1_scaled(t, b->ref[0]))
        t->motion_mode = sym_flag(&t->sym, t->cdf.obmc[t->size]);
    else
        t->motion_mode = (u8)sym_read(&t->sym, t->cdf.motion_mode[t->size], 3);
}

/**
 * Return the context of comp_group_idx or, with idx, of compound_idx.
 * @param t (const Av1Tile*)
 * @param idx (bool)
 * @return (int)
 */
static int pair_ctx(const Av1Tile* t, bool idx) {
    const Av1Block* near[2] = {t->up, t->left};
    int ctx                 = 0;
    for (int i = 0; i < 2; i++) {
        const Av1Block* b = near[i];
        if (!b)
            continue;
        if (b->ref[1] > INTRA_FRAME)
            ctx += idx ? b->compound_idx : b->comp_group;
        else if (b->ref[0] == ALTREF_FRAME)
            ctx += idx ? 1 : 3;
    }
    if (!idx)
        return MIN(ctx, 5);
    const Av1Seq* s = t->s;
    const int fwd   = abs(av1_distance(s, t->f->orders[t->b->ref[0]], t->h->order));
    const int bck   = abs(av1_distance(s, t->f->orders[t->b->ref[1]], t->h->order));
    return ctx + (fwd == bck ? 3 : 0);
}

/**
 * Read how two predictions are put together.
 * @param t (Av1Tile*)
 * @param compound (bool)
 * @return (void)
 */
static void read_compound_type(Av1Tile* t, bool compound) {
    Av1Block* b      = t->b;
    b->comp_group    = 0;
    b->compound_idx  = 1;
    t->compound_type = COMPOUND_AVERAGE;
    if (b->skip_mode)
        return;
    if (!compound) {
        if (t->interintra)
            t->compound_type = t->wedge_interintra ? COMPOUND_WEDGE : COMPOUND_INTRA;
        return;
    }
    if (t->s->masked)
        b->comp_group = sym_flag(&t->sym, t->cdf.comp_group[pair_ctx(t, false)]);
    if (!b->comp_group) {
        if (t->s->jnt_comp) {
            b->compound_idx  = sym_flag(&t->sym, t->cdf.compound_idx[pair_ctx(t, true)]);
            t->compound_type = b->compound_idx ? COMPOUND_AVERAGE : COMPOUND_DISTANCE;
        }
        return;
    }
    const int s      = t->size;
    const bool wedge = (s >= BLOCK_8X8 && s <= BLOCK_32X32) || s == BLOCK_8X32 || s == BLOCK_32X8;
    t->compound_type = wedge ? sym_flag(&t->sym, t->cdf.compound_type[s]) : COMPOUND_DIFFWTD;
    if (t->compound_type == COMPOUND_WEDGE) {
        t->wedge_index = (u8)sym_read(&t->sym, t->cdf.wedge_index[s], 16);
        t->wedge_sign  = sym_bit(&t->sym);
    } else
        t->mask_type = sym_bit(&t->sym);
}

/**
 * Return the context of interp_filter.
 * @param t (const Av1Tile*)
 * @param dir (int)
 * @return (int)
 */
static int filter_ctx(const Av1Tile* t, int dir) {
    const Av1Block *b = t->b, *near[2] = {t->left, t->up};
    int type[2] = {3, 3};
    for (int i = 0; i < 2; i++)
        if (near[i] && (near[i]->ref[0] == b->ref[0] || near[i]->ref[1] == b->ref[0]))
            type[i] = near[i]->filter[dir];
    const int from = type[0] == type[1] ? type[0]
                     : type[0] == 3     ? type[1]
                     : type[1] == 3     ? type[0]
                                        : 3;
    return ((dir & 1) * 2 + (b->ref[1] > INTRA_FRAME)) * 4 + from;
}

/**
 * Read the filters for parts of a sample.
 * @param t (Av1Tile*)
 * @return (void)
 */
static void read_filters(Av1Tile* t) {
    Av1Block* b      = t->b;
    const u8* gm     = t->h->gm_type;
    const bool large = MIN(t->bw4, t->bh4) >= 2;
    bool needed      = !b->skip_mode && t->motion_mode != MOTION_WARP;
    if (large && b->y_mode == GLOBALMV)
        needed &= gm[b->ref[0]] == GM_TRANSLATION;
    else if (large && b->y_mode == GLOBAL_GLOBALMV)
        needed &= gm[b->ref[0]] == GM_TRANSLATION || gm[b->ref[1]] == GM_TRANSLATION;
    if (t->h->filter != FILTER_SWITCHABLE) {
        b->filter[0] = b->filter[1] = t->h->filter;
        return;
    }
    for (int dir = 0; dir < (t->s->dual_filter ? 2 : 1); dir++)
        b->filter[dir] =
            needed ? (u8)sym_read(&t->sym, t->cdf.interp[filter_ctx(t, dir)], 3) : FILTER_REGULAR;
    if (!t->s->dual_filter)
        b->filter[1] = b->filter[0];
}

/**
 * Read all that an inter block says of its prediction.
 * @param t (Av1Tile*)
 * @return (void)
 */
void av1_inter_info(Av1Tile* t) {
    read_ref_frames(t);
    const bool compound = t->b->ref[1] > INTRA_FRAME;
    av1_find_mv_stack(t, compound);
    read_mode(t, compound);
    assign_mvs(t, compound);
    if (t->bad)
        return;
    read_interintra(t, compound);
    read_motion_mode(t, compound);
    read_compound_type(t, compound);
    read_filters(t);
}
