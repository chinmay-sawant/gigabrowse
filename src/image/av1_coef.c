#include "av1_sym.h"

enum { SET_DCT, SET_INTRA_1 = 1, SET_INTRA_2, SET_INTER_1 = 1, SET_INTER_2, SET_INTER_3 };

enum { CLASS_2D, CLASS_HORZ, CLASS_VERT };

enum { STRIDE = 36 };

/**
 * Return the larger of the sides of a transform as the logarithm of units of 4 samples.
 * @param tx (int)
 * @return (int)
 */
static int side_up(int tx) { return MAX(av1_tw_log2[tx], av1_th_log2[tx]) - 2; }

/**
 * Return the smaller of the sides of a transform as the logarithm of units of 4 samples.
 * @param tx (int)
 * @return (int)
 */
static int side_low(int tx) { return MIN(av1_tw_log2[tx], av1_th_log2[tx]) - 2; }

/**
 * Return which set of transform types a size has.
 * @param t (const Av1Tile*)
 * @param tx (int)
 * @return (int)
 */
static int tx_set(const Av1Tile* t, int tx) {
    const int up = side_up(tx), low = side_low(tx);
    if (up > 3)
        return SET_DCT;
    if (t->b->is_inter)
        return t->h->reduced_tx || up == 3 ? SET_INTER_3 : low == 2 ? SET_INTER_2 : SET_INTER_1;
    return up == 3 ? SET_DCT : t->h->reduced_tx || low == 2 ? SET_INTRA_2 : SET_INTRA_1;
}

/**
 * Read the transform type of a luma block.
 * @param t (Av1Tile*)
 * @param tx (int)
 * @return (int)
 */
static int read_type(Av1Tile* t, int tx) {
    static const u8 intra1[7]  = {IDTX, DCT_DCT, V_DCT, H_DCT, ADST_ADST, ADST_DCT, DCT_ADST};
    static const u8 intra2[5]  = {IDTX, DCT_DCT, ADST_ADST, ADST_DCT, DCT_ADST};
    static const u8 inter1[16] = {IDTX,          V_DCT,
                                  H_DCT,         V_ADST,
                                  H_ADST,        V_FLIPADST,
                                  H_FLIPADST,    DCT_DCT,
                                  ADST_DCT,      DCT_ADST,
                                  FLIPADST_DCT,  DCT_FLIPADST,
                                  ADST_ADST,     FLIPADST_FLIPADST,
                                  ADST_FLIPADST, FLIPADST_ADST};
    static const u8 inter2[12] = {
        IDTX,         V_DCT,        H_DCT,     DCT_DCT,           ADST_DCT,      DCT_ADST,
        FLIPADST_DCT, DCT_FLIPADST, ADST_ADST, FLIPADST_FLIPADST, ADST_FLIPADST, FLIPADST_ADST};
    static const u8 filter_dir[5] = {DC_PRED, V_PRED, H_PRED, D157_PRED, DC_PRED};
    const int set = tx_set(t, tx), low = side_low(tx);
    if (!set || av1_qindex(t->d, t->b->segment, t->h->qindex) == 0)
        return DCT_DCT;
    if (t->b->is_inter)
        return set == SET_INTER_1   ? inter1[sym_read(&t->sym, t->cdf.inter_tx1[low], 16)]
               : set == SET_INTER_2 ? inter2[sym_read(&t->sym, t->cdf.inter_tx2, 12)]
               : sym_flag(&t->sym, t->cdf.inter_tx3[low]) ? DCT_DCT
                                                          : IDTX;
    const int dir = t->use_filter_intra ? filter_dir[t->filter_intra_mode] : t->b->y_mode;
    return set == SET_INTRA_1 ? intra1[sym_read(&t->sym, t->cdf.intra_tx1[low][dir], 7)]
                              : intra2[sym_read(&t->sym, t->cdf.intra_tx2[low][dir], 5)];
}

/**
 * Return the transform type of a chroma block, which is not coded.
 * @param t (const Av1Tile*)
 * @param tx (int)
 * @param x4 (int)
 * @param y4 (int)
 * @return (int)
 */
static int chroma_type(const Av1Tile* t, int tx, int x4, int y4) {
    static const u8 of_mode[14]    = {DCT_DCT,  ADST_DCT, DCT_ADST,  DCT_DCT,  ADST_ADST,
                                      ADST_DCT, DCT_ADST, DCT_ADST,  ADST_DCT, ADST_ADST,
                                      ADST_DCT, DCT_ADST, ADST_ADST, DCT_DCT};
    static const u16 allowed[2][4] = {{1, 0x0E0F, 0x020F, 1}, {1, 0xFFFF, 0x0FFF, 0x0201}};
    if (t->lossless || side_up(tx) > 3)
        return DCT_DCT;
    int type = of_mode[t->b->uv_mode];
    if (t->b->is_inter) {
        const int x = MAX(t->col, x4 << t->f->ss_x), y = MAX(t->row, y4 << t->f->ss_y);
        type = t->tx_types[y & 31][x & 31];
    }
    return allowed[t->b->is_inter][tx_set(t, tx)] >> type & 1 ? type : DCT_DCT;
}

/**
 * Return the order in which the coefficients of a size come; NULL: row by row.
 * @param tx (int)
 * @param cls (int)
 * @return (const u16*)
 */
static const u16* find_scan(int tx, int cls) {
    static const u16* const scans[TX_SIZES] = {
        av1_scan_4x4,   av1_scan_8x8,   av1_scan_16x16, av1_scan_32x32, av1_scan_32x32,
        av1_scan_4x8,   av1_scan_8x4,   av1_scan_8x16,  av1_scan_16x8,  av1_scan_16x32,
        av1_scan_32x16, av1_scan_32x32, av1_scan_32x32, av1_scan_4x16,  av1_scan_16x4,
        av1_scan_8x32,  av1_scan_32x8,  av1_scan_16x32, av1_scan_32x16};
    return cls == CLASS_2D ? scans[tx] : NULL;
}

/**
 * Return the context of all_zero.
 * @param t (const Av1Tile*)
 * @param plane (int)
 * @param up (const u8*)
 * @param up_dc (const u8*)
 * @param le (const u8*)
 * @param le_dc (const u8*)
 * @param w4 (int)
 * @param h4 (int)
 * @param tx (int)
 * @return (int)
 */
static int zero_ctx(const Av1Tile* t, int plane, const u8* up, const u8* up_dc, const u8* le,
                    const u8* le_dc, int w4, int h4, int tx) {
    int above = 0, left = 0;
    if (plane) {
        for (int i = 0; i < w4; i++)
            above |= up[i] | up_dc[i];
        for (int i = 0; i < h4; i++)
            left |= le[i] | le_dc[i];
        const int size = av1_plane_size(t->size, t->f->ss_x, t->f->ss_y);
        return 7 + (above != 0) + (left != 0) +
               (16 * BW4(size) * BH4(size) > TXW(tx) * TXH(tx)) * 3;
    }
    if (4 * t->bw4 == TXW(tx) && 4 * t->bh4 == TXH(tx))
        return 0;
    for (int i = 0; i < w4; i++)
        above = MAX(above, up[i]);
    for (int i = 0; i < h4; i++)
        left = MAX(left, le[i]);
    const int most = MAX(above, left), least = MIN(above, left);
    if (!least)
        return !most ? 1 : 2 + (most > 3);
    return most <= 3 ? 4 : least <= 3 ? 5 : 6;
}

/**
 * Read where the coefficients end.
 * @param t (Av1Tile*)
 * @param tx (int)
 * @param size_ctx (int)
 * @param chroma (bool)
 * @param cls (int)
 * @return (int)
 */
static int read_end(Av1Tile* t, int tx, int size_ctx, bool chroma, int cls) {
    Av1CoefCdfs* c = &t->cdf.coef;
    const int kind = MIN(av1_tw_log2[tx], 5) + MIN(av1_th_log2[tx], 5) - 4, line = cls != CLASS_2D;
    u16* cdfs[7] = {c->eob16[chroma][line],  c->eob32[chroma][line],  c->eob64[chroma][line],
                    c->eob128[chroma][line], c->eob256[chroma][line], c->eob512[chroma],
                    c->eob1024[chroma]};
    const int pt = sym_read(&t->sym, cdfs[kind], 5 + kind) + 1;
    if (pt < 3)
        return pt;
    int end   = (1 << (pt - 2)) + 1;
    int shift = pt - 3;
    if (sym_flag(&t->sym, c->eob_extra[size_ctx][chroma][pt - 3]))
        end += 1 << shift;
    return end + sym_bits(&t->sym, shift);
}

/**
 * Add up what the coefficients behind this one say about its size, each at most 3.
 * @param l (const u8*)
 * @param cls (int)
 * @return (int)
 */
static int base_sum(const u8* l, int cls) {
#define SMALL(v) MIN((v), 3)
    const int near = SMALL(l[1]) + SMALL(l[STRIDE]);
    if (cls == CLASS_2D)
        return near + SMALL(l[STRIDE + 1]) + SMALL(l[2]) + SMALL(l[2 * STRIDE]);
    if (cls == CLASS_HORZ)
        return near + SMALL(l[2]) + SMALL(l[3]) + SMALL(l[4]);
    return near + SMALL(l[2 * STRIDE]) + SMALL(l[3 * STRIDE]) + SMALL(l[4 * STRIDE]);
#undef SMALL
}

/**
 * Read the part of a level above 3, up to 15.
 * @param s (Av1Symbols*)
 * @param cdf (u16 (*)[5])
 * @param l (const u8*)
 * @param cls (int)
 * @param row (int)
 * @param col (int)
 * @return (int)
 */
static int read_range(Av1Symbols* s, u16 (*cdf)[5], const u8* l, int cls, int row, int col) {
    int mag = l[1] + l[STRIDE];
    mag += cls == CLASS_2D ? l[STRIDE + 1] : cls == CLASS_HORZ ? l[2] : l[2 * STRIDE];
    int ctx = MIN((mag + 1) >> 1, 6);
    if (row || col) {
        const bool low = cls == CLASS_2D ? row < 2 && col < 2 : cls == CLASS_HORZ ? !col : !row;
        ctx += low ? 7 : 14;
    }
    int level = 3;
    for (int i = 0; i < 4; i++) {
        const int more = sym_read(s, cdf[ctx], 4);
        level += more;
        if (more < 3)
            break;
    }
    return level;
}

/**
 * Read the levels, from the last coefficient to the first.
 * @param t (Av1Tile*)
 * @param tx (int)
 * @param size_ctx (int)
 * @param chroma (bool)
 * @param cls (int)
 * @param end (int)
 * @return (void)
 */
static void read_levels(Av1Tile* t, int tx, int size_ctx, bool chroma, int cls, int end) {
    static const u8 offsets[3][5][5] = {{{0, 1, 6, 6, 21},
                                         {1, 6, 6, 21, 21},
                                         {6, 6, 21, 21, 21},
                                         {6, 21, 21, 21, 21},
                                         {21, 21, 21, 21, 21}},
                                        {{0, 11, 11, 11, 11},
                                         {11, 11, 11, 11, 11},
                                         {6, 6, 21, 21, 21},
                                         {6, 21, 21, 21, 21},
                                         {21, 21, 21, 21, 21}},
                                        {{0, 16, 6, 6, 21},
                                         {16, 16, 6, 21, 21},
                                         {16, 16, 21, 21, 21},
                                         {16, 16, 21, 21, 21},
                                         {16, 16, 21, 21, 21}}};
    const int w_log2 = MIN(av1_tw_log2[tx], 5), h_log2 = MIN(av1_th_log2[tx], 5);
    const int shape = av1_tw_log2[tx] == av1_th_log2[tx]  ? 0
                      : av1_tw_log2[tx] < av1_th_log2[tx] ? 1
                                                          : 2;
    const u16* scan = find_scan(tx, cls);
    u16(*base)[5]   = t->cdf.coef.base[size_ctx][chroma];
    u16(*br)[5]     = t->cdf.coef.br[MIN(size_ctx, 3)][chroma];
    const int area  = 1 << (w_log2 + h_log2);
    for (int c = end - 1; c >= 0; c--) {
        const int pos = scan                ? scan[c]
                        : cls == CLASS_VERT ? c
                                            : (c & ((1 << h_log2) - 1)) << w_log2 | c >> h_log2;
        const int row = pos >> w_log2, col = pos & ((1 << w_log2) - 1);
        u8* l = t->levels + row * STRIDE + col;
        int level;
        if (c == end - 1) {
            const int ctx = !c ? 0 : c <= area / 8 ? 1 : c <= area / 4 ? 2 : 3;
            level         = sym_read(&t->sym, t->cdf.coef.base_eob[size_ctx][chroma][ctx], 3) + 1;
        } else {
            int ctx = MIN((base_sum(l, cls) + 1) >> 1, 4);
            if (cls == CLASS_2D)
                ctx = pos ? ctx + offsets[shape][MIN(row, 4)][MIN(col, 4)] : 0;
            else
                ctx += 26 + 5 * MIN(cls == CLASS_VERT ? row : col, 2);
            level = sym_read(&t->sym, base[ctx], 4);
        }
        if (level > 2)
            level = read_range(&t->sym, br, l, cls, row, col);
        *l = (u8)level;
    }
}

/**
 * Read the rest of a level that is too large for the distributions.
 * @param t (Av1Tile*)
 * @return (u32)
 */
static u32 read_golomb(Av1Tile* t) {
    int length = 0;
    while (!sym_bit(&t->sym))
        if (++length == 20) {
            t->bad = true;
            return 0;
        }
    u32 x = 1;
    while (length-- > 0)
        x = x << 1 | sym_bit(&t->sym);
    return x - 1;
}

/**
 * Return the weight of a coefficient in the quantizer matrix of its size.
 * @param qm (const u8*)
 * @param w_log2 (int)
 * @param h_log2 (int)
 * @param row (int)
 * @param col (int)
 * @return (int)
 */
static int matrix_at(const u8* qm, int w_log2, int h_log2, int row, int col) {
    const bool tall = w_log2 < h_log2, square = w_log2 == h_log2;
    const int a = tall ? row : col, b = tall ? col : row;
    const int ra = 5 - MAX(w_log2, h_log2), rb = (square ? 5 : 4) - MIN(w_log2, h_log2);
    const int pa = ((1 << ra) + 1) / 2 - 1, pb = ((1 << rb) + 1) / 2 - 1;
    return qm[(square ? 0 : 1024) + ((b << rb) + pb) * 32 + (a << ra) + pa];
}

/**
 * Read the signs and large levels and scale all; returns the sum of the levels and, in *dc, the
 * sign of the first.
 * @param t (Av1Tile*)
 * @param plane (int)
 * @param tx (int)
 * @param type (int)
 * @param end (int)
 * @param cls (int)
 * @param dc_ctx (int)
 * @param dc (int*)
 * @return (int)
 */
static int read_signs(Av1Tile* t, int plane, int tx, int type, int end, int cls, int dc_ctx,
                      int* dc) {
    const int w_log2 = MIN(av1_tw_log2[tx], 5), h_log2 = MIN(av1_th_log2[tx], 5);
    const int area  = 1 << (av1_tw_log2[tx] + av1_th_log2[tx]);
    const int shift = (area > 256) + (area > 1024), max = 1 << (7 + t->f->depth);
    const int level = t->h->qmatrix && !t->lossless && type < IDTX ? t->h->qm[plane] : 15;
    const u8* qm    = level < 15 ? av1_qm + ((size_t)level * 2 + (plane > 0)) * 1536 : NULL;
    const u16* scan = find_scan(tx, cls);
    int sum         = 0;
    *dc             = 0;
    for (int c = 0; c < end; c++) {
        const int pos = scan                ? scan[c]
                        : cls == CLASS_VERT ? c
                                            : (c & ((1 << h_log2) - 1)) << w_log2 | c >> h_log2;
        const int row = pos >> w_log2, col = pos & ((1 << w_log2) - 1);
        u32 v = t->levels[row * STRIDE + col];
        if (!v)
            continue;
        const bool minus =
            c ? sym_bit(&t->sym) : sym_flag(&t->sym, t->cdf.coef.dc_sign[plane > 0][dc_ctx]);
        if (v > 14)
            v += read_golomb(t);
        v &= 0xFFFFF;
        if (!pos && v)
            *dc = minus ? 1 : 2;
        sum   = MIN(sum + (int)MIN(v, 63), 63);
        int q = pos ? t->ac_q[plane] : t->dc_q[plane];
        if (qm)
            q = (q * matrix_at(qm, w_log2, h_log2, row, col) + 16) >> 5;
        const int dq            = (int)(((u64)v * (u32)q & 0xFFFFFF) >> shift);
        t->coef[row * 32 + col] = minus ? -MIN(dq, max) : MIN(dq, max - 1);
        t->coef_rows            = MAX(t->coef_rows, row + 1);
        t->coef_cols            = MAX(t->coef_cols, col + 1);
    }
    return sum;
}

/**
 * Read the coefficients of a transform block into t->coef; returns 0 when there are none.
 * @param t (Av1Tile*)
 * @param plane (int)
 * @param x4 (int)
 * @param y4 (int)
 * @param tx (int)
 * @param type (int*)
 * @return (int)
 */
int av1_coefs(Av1Tile* t, int plane, int x4, int y4, int tx, int* type) {
    const Av1Frame* f = t->f;
    const int ss_x = plane ? f->ss_x : 0, ss_y = plane ? f->ss_y : 0;
    const int w4 = TXW(tx) >> 2, h4 = TXH(tx) >> 2, ly = y4 & (31 >> ss_y);
    const int seen_w = MIN(w4, (f->mi_cols >> ss_x) - x4),
              seen_h = MIN(h4, (f->mi_rows >> ss_y) - y4);
    u8 *up = t->above_level[plane] + x4, *up_dc = t->above_dc[plane] + x4;
    u8 *le = t->left_level[plane] + ly, *le_dc = t->left_dc[plane] + ly;
    const int size_ctx = (side_low(tx) + side_up(tx) + 1) >> 1;
    const int ctx      = zero_ctx(t, plane, up, up_dc, le, le_dc, seen_w, seen_h, tx);
    int end = 0, sum = 0, dc = 0;
    const bool empty = sym_flag(&t->sym, t->cdf.coef.txb_skip[size_ctx][ctx]);
    if (!plane) {
        *type = empty ? DCT_DCT : read_type(t, tx);
        for (int y = 0; y < h4; y++)
            memset(t->tx_types[(y4 + y) & 31] + (x4 & 31), *type, (size_t)w4);
        if (t->lossless || side_up(tx) > 3)
            *type = DCT_DCT;
    } else
        *type = empty ? DCT_DCT : chroma_type(t, tx, x4, y4);
    if (!empty) {
        const int cls = *type < V_DCT ? CLASS_2D : *type & 1 ? CLASS_HORZ : CLASS_VERT;
        for (int y = 0; y < MIN(TXH(tx), 32) + 4; y++)
            memset(t->levels + y * STRIDE, 0, (size_t)MIN(TXW(tx), 32) + 4);
        end = read_end(t, tx, size_ctx, plane > 0, cls);
        read_levels(t, tx, size_ctx, plane > 0, cls, end);
        int signs = 0;
        for (int i = 0; i < seen_w; i++)
            signs += up_dc[i] == 2 ? 1 : -(up_dc[i] == 1);
        for (int i = 0; i < seen_h; i++)
            signs += le_dc[i] == 2 ? 1 : -(le_dc[i] == 1);
        t->coef_rows = t->coef_cols = 0;
        sum = read_signs(t, plane, tx, *type, end, cls, signs < 0 ? 1 : signs > 0 ? 2 : 0, &dc);
    }
    memset(up, sum, (size_t)w4);
    memset(up_dc, dc, (size_t)w4);
    memset(le, sum, (size_t)h4);
    memset(le_dc, dc, (size_t)h4);
    return end;
}
