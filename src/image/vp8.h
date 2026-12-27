#ifndef VP8_H
#define VP8_H
#include "webp.h"

typedef struct Bool {
    const u8 *p, *end;
    u64 v;
    int n;
    u32 range;
    int fake;
} Bool;

/**
 * Start the boolean decoder on n bytes at p.
 * @param b (Bool*)
 * @param p (const u8*)
 * @param n (size_t)
 * @return (void)
 */
static inline void bool_init(Bool* b, const u8* p, size_t n) {
    *b = (Bool){.p = p, .end = p + n, .n = -8, .range = 254};
}

/**
 * Decode one bit whose probability of being 0 is prob / 256.
 * @param b (Bool*)
 * @param prob (u32)
 * @return (int)
 */
static inline int get(Bool* b, u32 prob) {
    if (UNLIKELY(b->n < 0)) {
        if (LIKELY(b->end - b->p >= 8)) {
            u64 v;
            memcpy(&v, b->p, 8);
            b->v = b->v << 48 | __builtin_bswap64(v) >> 16;
            b->p += 6;
            b->n += 48;
        } else
            while (b->n < 0) {
                if (b->p < b->end)
                    b->v = b->v << 8 | *b->p++;
                else {
                    b->v <<= 8;
                    b->fake++;
                }
                b->n += 8;
            }
    }
    u32 split = (b->range * prob) >> 8, top = (u32)(b->v >> b->n);
    int bit = top > split;
    if (bit) {
        b->range -= split + 1;
        b->v -= (u64)(split + 1) << b->n;
    } else
        b->range = split;
    int sh = __builtin_clz(b->range + 1) - 24;
    if (sh > 0) {
        b->range = ((b->range + 1) << sh) - 1;
        b->n -= sh;
    }
    return bit;
}

/**
 * Tell whether more was read than an encoder's dropped zero bytes explain.
 * @param b (const Bool*)
 * @return (bool)
 */
static inline bool bool_over(const Bool* b) { return b->fake > 3; }

/**
 * Read an n-bit unsigned number.
 * @param b (Bool*)
 * @param n (int)
 * @return (u32)
 */
static inline u32 lit(Bool* b, int n) {
    u32 v = 0;
    while (n--)
        v = v << 1 | (u32)get(b, 128);
    return v;
}

/**
 * Read an n-bit magnitude followed by a sign bit.
 * @param b (Bool*)
 * @param n (int)
 * @return (int)
 */
static inline int slit(Bool* b, int n) {
    int v = (int)lit(b, n);
    return get(b, 128) ? -v : v;
}

/**
 * Read a flag and, if it is set, a signed number; else return 0.
 * @param b (Bool*)
 * @param n (int)
 * @return (int)
 */
static inline int opt_slit(Bool* b, int n) { return get(b, 128) ? slit(b, n) : 0; }

enum { DC_PRED, V_PRED, H_PRED, TM_PRED, B_PRED, ZERO_MV, NEAREST_MV, NEAR_MV, NEW_MV, SPLIT_MV };

enum { B_DC, B_TM, B_VE, B_HE, B_LD, B_RD, B_VR, B_VL, B_HD, B_HU };

enum { REF_NONE, REF_LAST, REF_GOLDEN, REF_ALT, REF_COUNT };

typedef struct Quant {
    int y1[2], y2[2], uv[2];
} Quant;

typedef struct Vp8Mv {
    i32 row, col;
} Vp8Mv;

typedef struct MbInfo {
    u8 level, inner, seg, ymode, ref;
    Vp8Mv mv;
    Vp8Mv mvs[16];
} MbInfo;

typedef struct Vp8Frame {
    int refs;
    u8 *y, *u, *v;
    u8 planes[];
} Vp8Frame;

typedef struct Vp8Probs {
    u8 coeff[4 * 8 * 3 * 11], mv[2][19], ymode[4], uvmode[3];
} Vp8Probs;

struct Vp8 {
    int w, h, mbw, mbh;
    Bool hdr, part[8];
    int nparts;
    bool key, show;
    int version;
    bool seg_on, seg_map, seg_abs, simple, lf_delta, use_skip;
    u8 seg_prob[3], skip_prob, intra_prob, last_prob, golden_prob;
    int seg_q[4], seg_lf[4], level, sharp, ref_delta[4], mode_delta[4];
    Quant q[4];
    Vp8Probs prob, saved;
    bool forget;
    bool bias[REF_COUNT], renew[REF_COUNT];
    u8 copy[REF_COUNT];
    Vp8Frame *now, *ref[REF_COUNT];
    int ys, uvs;
    MbInfo* mb;
    MbInfo* mbs;
    u8* above_modes;
    u8* above_nz;
};

void vp8_inter_header(Vp8* d);
void vp8_inter_probs(Vp8* d);
void vp8_default_probs(Vp8Probs* p);
void vp8_inter_modes(Vp8* d, MbInfo* mb, int mx, int my, int* uvmode, u8 sub[16]);
void vp8_predict_inter(const Vp8* d, const MbInfo* mb, int mx, int my);
int vp8_read_bmode(Bool* b, const u8* p);
#endif
