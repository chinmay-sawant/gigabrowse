#ifndef AV1_H
#define AV1_H
#include "imgutil.h"

typedef struct Mv {
    i16 y, x;
} Mv;

enum { AV1_SLOTS = 8, AV1_NAMED = 7, AV1_NO_PRIMARY = 7, AV1_SEGMENTS = 8 };

enum {
    INTRA_FRAME,
    LAST_FRAME,
    LAST2_FRAME,
    LAST3_FRAME,
    GOLDEN_FRAME,
    BWDREF_FRAME,
    ALTREF2_FRAME,
    ALTREF_FRAME
};

enum { FRAME_KEY, FRAME_INTER, FRAME_INTRA_ONLY, FRAME_SWITCH };

enum { SEG_ALT_Q, SEG_ALT_LF, SEG_REF = 5, SEG_SKIP, SEG_GLOBALMV, SEG_FEATURES };

enum {
    BLOCK_4X4,
    BLOCK_4X8,
    BLOCK_8X4,
    BLOCK_8X8,
    BLOCK_8X16,
    BLOCK_16X8,
    BLOCK_16X16,
    BLOCK_16X32,
    BLOCK_32X16,
    BLOCK_32X32,
    BLOCK_32X64,
    BLOCK_64X32,
    BLOCK_64X64,
    BLOCK_64X128,
    BLOCK_128X64,
    BLOCK_128X128,
    BLOCK_4X16,
    BLOCK_16X4,
    BLOCK_8X32,
    BLOCK_32X8,
    BLOCK_16X64,
    BLOCK_64X16,
    BLOCK_SIZES,
    BLOCK_INVALID = BLOCK_SIZES
};

enum {
    TX_4X4,
    TX_8X8,
    TX_16X16,
    TX_32X32,
    TX_64X64,
    TX_4X8,
    TX_8X4,
    TX_8X16,
    TX_16X8,
    TX_16X32,
    TX_32X16,
    TX_32X64,
    TX_64X32,
    TX_4X16,
    TX_16X4,
    TX_8X32,
    TX_32X8,
    TX_16X64,
    TX_64X16,
    TX_SIZES
};

enum {
    DC_PRED,
    V_PRED,
    H_PRED,
    D45_PRED,
    D135_PRED,
    D113_PRED,
    D157_PRED,
    D203_PRED,
    D67_PRED,
    SMOOTH_PRED,
    SMOOTH_V_PRED,
    SMOOTH_H_PRED,
    PAETH_PRED,
    UV_CFL_PRED,
    NEARESTMV,
    NEARMV,
    GLOBALMV,
    NEWMV,
    NEAREST_NEARESTMV,
    NEAR_NEARMV,
    NEAREST_NEWMV,
    NEW_NEARESTMV,
    NEAR_NEWMV,
    NEW_NEARMV,
    GLOBAL_GLOBALMV,
    NEW_NEWMV
};

enum {
    DCT_DCT,
    ADST_DCT,
    DCT_ADST,
    ADST_ADST,
    FLIPADST_DCT,
    DCT_FLIPADST,
    FLIPADST_FLIPADST,
    ADST_FLIPADST,
    FLIPADST_ADST,
    IDTX,
    V_DCT,
    H_DCT,
    V_ADST,
    H_ADST,
    V_FLIPADST,
    H_FLIPADST
};

enum { GM_IDENTITY, GM_TRANSLATION, GM_ROTZOOM, GM_AFFINE };

enum { FILTER_REGULAR, FILTER_SMOOTH, FILTER_SHARP, FILTER_BILINEAR, FILTER_SWITCHABLE };

enum { MOTION_SIMPLE, MOTION_OBMC, MOTION_WARP };

enum { COMPOUND_WEDGE, COMPOUND_DIFFWTD, COMPOUND_AVERAGE, COMPOUND_INTRA, COMPOUND_DISTANCE };

enum { RESTORE_NONE, RESTORE_WIENER, RESTORE_SGRPROJ, RESTORE_SWITCHABLE };

typedef struct Av1MvCdfs {
    u16 joint[5], cls[2][12], class0_fr[2][2][5], fr[2][5], class0_hp[2][3], hp[2][3], sign[2][3],
        bits[2][10][3], class0_bit[2][3];
} Av1MvCdfs;

typedef struct Av1CoefCdfs {
    u16 txb_skip[5][13][3], eob16[2][2][6], eob32[2][2][7], eob64[2][2][8], eob128[2][2][9],
        eob256[2][2][10], eob512[2][11], eob1024[2][12], eob_extra[5][2][9][3], dc_sign[2][3][3],
        base_eob[5][2][4][4], base[5][2][42][5], br[5][2][21][5];
} Av1CoefCdfs;

typedef struct Av1Cdfs {
    u16 kf_y_mode[5][5][14], y_mode[4][14], uv_mode[13][14], uv_mode_cfl[13][15], angle[8][8],
        intrabc[3], part8[4][5], part16[4][11], part32[4][11], part64[4][11], part128[4][9],
        tx8[3][3], tx16[3][4], tx32[3][4], tx64[3][4], txfm_split[21][3], filter_intra_mode[6],
        filter_intra[22][3], segment_id[3][9], segment_pred[3][3], new_mv[6][3], zero_mv[2][3],
        ref_mv[6][3], drl[3][3], is_inter[4][3], comp_mode[5][3], skip_mode[3][3], skip[3][3],
        comp_ref[3][3][3], comp_bwd[3][2][3], single_ref[3][6][3], compound_mode[8][9],
        interp[16][4], motion_mode[22][4];
    Av1MvCdfs mv[2];
    u16 pal_size[2][7][8], pal_color[2][210], pal_y[7][3][3], pal_uv[2][3], delta_q[5], delta_lf[5],
        delta_lf_multi[4][5], intra_tx1[2][13][8], intra_tx2[3][13][6], inter_tx1[2][17],
        inter_tx2[13], inter_tx3[4][3], compound_idx[6][3], comp_group[6][3], compound_type[22][3],
        interintra[3][3], interintra_mode[3][5], wedge_index[22][17], wedge_interintra[22][3],
        obmc[22][3], comp_ref_type[5][3], uni_comp_ref[3][3][3], cfl_sign[9], cfl_alpha[6][17],
        wiener[3], sgrproj[3], restoration[4];
    Av1CoefCdfs coef;
} Av1Cdfs;

extern const u16 av1_cdf_init[], av1_coef_cdf_init[], av1_cdf_runs[][2];
extern const u16 av1_scan_4x4[], av1_scan_4x8[], av1_scan_8x4[], av1_scan_8x8[], av1_scan_8x16[],
    av1_scan_16x8[], av1_scan_16x16[], av1_scan_16x32[], av1_scan_32x16[], av1_scan_32x32[],
    av1_scan_4x16[], av1_scan_16x4[], av1_scan_8x32[], av1_scan_32x8[];
extern const i16 av1_gauss[2048], av1_subpel[6 * 16 * 8], av1_upscale[64 * 8];
extern const u16 av1_dr[90], av1_dc_q[3 * 256], av1_ac_q[3 * 256], av1_div_lut[257];
extern const i8 av1_intra_taps[5 * 8 * 7], av1_warp_taps[193 * 8];
extern const u8 av1_ii_weights[128], av1_qm[15 * 2 * 1536];

extern const u8 av1_bw_log2[BLOCK_SIZES], av1_bh_log2[BLOCK_SIZES];
extern const u8 av1_tw_log2[TX_SIZES], av1_th_log2[TX_SIZES];
#define BW4(size) (1 << av1_bw_log2[size])
#define BH4(size) (1 << av1_bh_log2[size])
#define TXW(tx) (1 << av1_tw_log2[tx])
#define TXH(tx) (1 << av1_th_log2[tx])

typedef struct Av1Seq {
    u8 profile, depth, ss_x, ss_y, primaries, transfer, matrix, chroma_pos;
    bool still, reduced, mono, full_range, sb128, filter_intra, edge_filter, interintra, masked,
        warped, dual_filter, jnt_comp, ref_mvs, superres, cdef, restoration, uv_delta_q, grain,
        model, equal_interval, frame_ids;
    u8 screen, integer_mv, order_bits, width_bits, height_bits, id_delta_bits, id_bits;
    u8 removal_bits, time_bits, op_count;
    u16 op_idc[32];
    bool op_model[32];
    int width, height;
} Av1Seq;

typedef struct Av1Segments {
    bool on[AV1_SEGMENTS][SEG_FEATURES];
    i16 data[AV1_SEGMENTS][SEG_FEATURES];
} Av1Segments;

typedef struct Av1LfDeltas {
    i8 ref[8], mode[2];
} Av1LfDeltas;

typedef struct Av1Grain {
    bool apply, chroma_from_luma, overlap, clip;
    u16 seed;
    u8 n[3], x[3][16], y[3][16];
    u8 scaling, lag, shift, scale_shift;
    i16 ar[3][25];
    i16 mult[3], luma_mult[3], offset[3];
} Av1Grain;

typedef struct Av1Frame {
    int refs;
    u16* mem;
    size_t size;
    u16* plane[3];
    ptrdiff_t stride[3];
    int width, height, coded_width, mi_cols, mi_rows;
    int render_w, render_h;
    u8 depth, ss_x, ss_y, planes, type;
    bool showable;
    int id, order, orders[8];
    i32 gm[8][6];
    Av1Segments seg;
    Av1LfDeltas lf;
    Av1Grain grain;
    Av1Cdfs cdfs;
    i8* mf_ref;
    Mv* mf_mv;
    u8* segments;
} Av1Frame;

typedef struct Av1Head {
    u8 type;
    bool intra, show, showable, resilient, no_cdf_update, no_end_update, screen_tools, integer_mv,
        size_override, intrabc, hp_mv, switchable_motion, ref_mvs, use_superres, warped, reduced_tx,
        reference_select, skip_mode, tx_select, lossless, all_lossless, qmatrix;
    u8 primary, refresh, filter, superres_denom, skip_ref[2];
    int id, order, ref_idx[AV1_NAMED];
    bool sign_bias[8];
    int tile_cols, tile_rows, tile_cols_log2, tile_rows_log2, tile_size_bytes, tile_context;
    int col_starts[65], row_starts[65];
    int qindex, dq_y_dc, dq_dc[3], dq_ac[3];
    u8 qm[3];
    bool seg_enabled, seg_update_map, seg_temporal, seg_preskip, seg_lossless[AV1_SEGMENTS];
    u8 seg_last;
    bool delta_q, delta_lf, delta_lf_multi;
    u8 delta_q_res, delta_lf_res;
    u8 lf_level[4], lf_sharpness;
    bool lf_deltas;
    u8 cdef_damping, cdef_bits, cdef_pri[2][8], cdef_sec[2][8];
    u8 lr_type[3];
    int lr_size[3];
    u8 gm_type[8];
} Av1Head;

typedef struct Av1Block {
    u8 size, y_mode, uv_mode, segment, comp_group, compound_idx;
    bool is_inter, skip, skip_mode;
    i8 ref[2];
    u8 filter[2];
    i8 delta_lf[4];
    u8 pal_n[2];
    Mv mv[2];
    u16 pal[3][8];
} Av1Block;

typedef struct Av1LrUnit {
    u8 type, set;
    i8 wiener[2][3];
    i8 xqd[2];
} Av1LrUnit;

typedef struct Av1Decoder {
    Av1Seq seq;
    bool have_seq, have_head;
    Av1Head h;
    Av1Frame* slot[AV1_SLOTS];
    Av1Frame* cur;
    int next_tile;
    bool failed;
    Av1Cdfs saved;
    i32 prev_gm[8][6];
    const u8* prev_segments;
    Av1Block** mi;
    ptrdiff_t mi_stride;
    Arena blocks;
    u8* lf_tx[2];
    i8* cdef_idx;
    int cdef_stride;
    Av1LrUnit* lr[3];
    int lr_cols[3], lr_rows[3];
    Mv* tpl_mv;
    i8* tpl_dist;
    u8* above;
    size_t above_size;
    u8* wedge;
    size_t limit;
} Av1Decoder;

typedef struct Av1Symbols {
    const u8 *p, *end;
    u64 window;
    int count;
    u32 range;
    bool fixed;
    int over;
} Av1Symbols;

typedef struct Av1Tile {
    Av1Decoder* d;
    const Av1Head* h;
    const Av1Seq* s;
    Av1Frame* f;
    Av1Symbols sym;
    Av1Cdfs cdf;
    int row_start, row_end, col_start, col_end;
    int qindex;
    i8 delta_lf[4];
    bool read_deltas;
    i8 ref_wiener[3][2][3], ref_xqd[3][2];
    u8 *above_level[3], *above_dc[3], *above_segpred, *above_txw;
    u8 left_level[3][32], left_dc[3][32], left_segpred[32], left_txh[32];
    u8 decoded[3][35][35];
    Av1Block* b;
    Av1Block *up, *left;
    int row, col, size, bw4, bh4;
    bool has_chroma, up_uv, left_uv, lossless;
    bool bad;
    bool intrabc, use_filter_intra, interintra, wedge_interintra;
    u8 tx_size, filter_intra_mode, interintra_mode, motion_mode, compound_type, wedge_index,
        wedge_sign, mask_type;
    i8 angle[2];
    int cfl_alpha[2];
    int max_luma_w, max_luma_h;
    u8 inter_tx[32][32];
    u8 tx_types[32][32];
    u16 dc_q[3], ac_q[3];
    Mv stack[10][2], global_mv[2], pred_mv[2];
    int weight[10];
    int stack_n, new_mv_count, new_ctx, ref_ctx, zero_ctx, ref_mv_idx;
    u8 drl_ctx[10];
    bool found;
    int samples_n, samples_scanned;
    int samples[8][4];
    bool warp_valid;
    i32 warp[6];
    u8 color_map[2][64][64];
    u8 levels[36 * 36];
    i32 coef[32 * 32];
    int coef_rows, coef_cols;
    u8 mask[128 * 128];
    i32 pred[2][128 * 128];
    i16 mid[(2 * 128 + 16) * 128];
    u16 edge_buf[(2 * 128 + 16) * (2 * 128 + 16)];
    u16 obmc[128 * 128];
} Av1Tile;

#define ROUND2(x, n) ((n) ? ((x) + (1 << ((n) ? (n) - 1 : 0))) >> (n) : (x))

/**
 * Divide by a power of two, rounded, halves away from 0.
 * @param x (i64)
 * @param n (int)
 * @return (i64)
 */
static inline i64 round2_signed(i64 x, int n) {
    if (!n)
        return x;
    const i64 half = (i64)1 << (n - 1);
    return x < 0 ? -((-x + half) >> n) : (x + half) >> n;
}

/**
 * Return the place of the highest bit of a number above 0.
 * @param x (u32)
 * @return (int)
 */
static inline int floor_log2(u32 x) { return 31 - __builtin_clz(x); }

/**
 * Limit a sample to what the depth allows.
 * @param x (int)
 * @param max (int)
 * @return (u16)
 */
static inline u16 clip_sample(int x, int max) { return (u16)(x < 0 ? 0 : x > max ? max : x); }

/**
 * Return the distance between two order hints.
 * @param s (const Av1Seq*)
 * @param a (int)
 * @param b (int)
 * @return (int)
 */
static inline int av1_distance(const Av1Seq* s, int a, int b) {
    if (!s->order_bits)
        return 0;
    const int diff = a - b, m = 1 << (s->order_bits - 1);
    return (diff & (m - 1)) - (diff & m);
}

/**
 * Tell whether a segment has a feature.
 * @param d (const Av1Decoder*)
 * @param segment (int)
 * @param feature (int)
 * @return (bool)
 */
static inline bool av1_feature(const Av1Decoder* d, int segment, int feature) {
    return d->h.seg_enabled && d->cur->seg.on[segment][feature];
}

/**
 * Tell whether a place, in units of 4 samples, lies in the tile.
 * @param t (const Av1Tile*)
 * @param row (int)
 * @param col (int)
 * @return (bool)
 */
static inline bool av1_inside(const Av1Tile* t, int row, int col) {
    return col >= t->col_start && col < t->col_end && row >= t->row_start && row < t->row_end;
}

/**
 * Return the block at a place of the frame; NULL when it is not decoded yet.
 * @param t (const Av1Tile*)
 * @param row (int)
 * @param col (int)
 * @return (Av1Block*)
 */
static inline Av1Block* av1_at(const Av1Tile* t, int row, int col) {
    return t->d->mi[row * t->d->mi_stride + col];
}

int av1_plane_size(int size, int ss_x, int ss_y);
int av1_qindex(const Av1Decoder* d, int segment, int base);
int av1_split_tx(int tx);
int av1_max_tx(int size);

typedef struct Av1Bits {
    const u8* p;
    size_t n, at;
} Av1Bits;

bool av1_sequence_header(Av1Seq* s, Av1Bits* b);
bool av1_frame_header(Av1Decoder* d, Av1Bits* b, int layer, int* existing);
u32 av1_bits(Av1Bits* b, int n);

bool av1_tile_decode(Av1Tile* t, Str data);
void av1_inter_info(Av1Tile* t);
bool av1_intrabc_info(Av1Tile* t);
void av1_motion_field(Av1Decoder* d);
void av1_motion_store(Av1Decoder* d);
void av1_find_mv_stack(Av1Tile* t, bool compound);
void av1_find_warp_samples(Av1Tile* t);
bool av1_overlappable(const Av1Tile* t);

int av1_coefs(Av1Tile* t, int plane, int x4, int y4, int tx, int* type);
void av1_transform(Av1Tile* t, int plane, u16* dst, ptrdiff_t stride, int tx, int type, int eob);

typedef struct Av1Intra {
    int plane, x, y, w_log2, h_log2, mode;
    bool have_left, have_above, above_right, below_left;
} Av1Intra;

void av1_predict_intra(Av1Tile* t, const Av1Intra* q);
void av1_predict_palette(Av1Tile* t, int plane, int x, int y, int x4, int y4, int tx);
void av1_predict_cfl(Av1Tile* t, int plane, int x, int y, int tx);

void av1_predict_inter(Av1Tile* t, int plane, int x, int y, int w, int h, const Av1Block* from);
bool av1_warp_shear(const i32 m[6], int out[4]);
void av1_warp_estimate(Av1Tile* t);
bool av1_scaled(const Av1Tile* t, int ref);

void av1_deblock(Av1Decoder* d);
void av1_cdef(Av1Decoder* d, Av1Frame* out);
Av1Frame* av1_superres(const Av1Decoder* d, const Av1Frame* f);
void av1_restore(Av1Decoder* d, const Av1Frame* deblocked, const Av1Frame* cdef, Av1Frame* out);

Av1Frame* av1_frame_new(int width, int height, int ss_x, int ss_y, int planes, int depth);
Av1Frame* av1_frame_copy(const Av1Frame* f);
Av1Frame* av1_frame_ref(Av1Frame* f);
void av1_frame_unref(Av1Frame* f);
void av1_grain(Av1Frame* f, const Av1Grain* g, bool identity);

void av1_open(Av1Decoder* d, size_t limit);
void av1_close(Av1Decoder* d);
bool av1_decode(Av1Decoder* d, Str unit, Av1Frame** shown);
#endif
