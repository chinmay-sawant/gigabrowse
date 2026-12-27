#include "vp8.h"
#include "vp8_tables.h"

enum { MV_SHORT, MV_SIGN, MV_TREE, MV_BITS = 9, MV_LONG = 10 };

/**
 * Set the probabilities that a key frame starts with.
 * @param p (Vp8Probs*)
 * @return (void)
 */
void vp8_default_probs(Vp8Probs* p) {
    // clang-format off
    static const Vp8Probs start = {.mv     = {{162, 128, 225, 146, 172, 147, 214, 39, 156, 128,
                                               129, 132, 75, 145, 178, 206, 239, 254, 254},
                                              {164, 128, 204, 170, 119, 235, 140, 230, 228, 128,
                                               130, 130, 74, 148, 180, 203, 236, 254, 254}},
                                   .ymode  = {112, 86, 140, 37},
                                   .uvmode = {162, 101, 204}};
    // clang-format on
    *p = start;
    memcpy(p->coeff, vp8_coeff_default_prob, sizeof p->coeff);
}

/**
 * Read which of the pictures that are kept change.
 * @param d (Vp8*)
 * @return (void)
 */
void vp8_inter_header(Vp8* d) {
    Bool* b = &d->hdr;
    memset(d->copy, 0, sizeof d->copy);
    d->renew[REF_GOLDEN] = lit(b, 1);
    d->renew[REF_ALT]    = lit(b, 1);
    for (int i = REF_GOLDEN; i <= REF_ALT; i++)
        if (!d->renew[i])
            d->copy[i] = (u8)(lit(b, 2) % 3);
    d->bias[REF_GOLDEN] = lit(b, 1);
    d->bias[REF_ALT]    = lit(b, 1);
}

/**
 * Read the probabilities of modes and motion vectors.
 * @param d (Vp8*)
 * @return (void)
 */
void vp8_inter_probs(Vp8* d) {
    static const u8 update[2][19] = {{237, 246, 253, 253, 254, 254, 254, 254, 254, 254, 254, 254,
                                      254, 254, 250, 250, 252, 254, 254},
                                     {231, 243, 245, 253, 254, 254, 254, 254, 254, 254, 254, 254,
                                      254, 254, 251, 251, 254, 254, 254}};
    Bool* b                       = &d->hdr;
    d->intra_prob                 = (u8)lit(b, 8);
    d->last_prob                  = (u8)lit(b, 8);
    d->golden_prob                = (u8)lit(b, 8);
    if (lit(b, 1))
        for (int i = 0; i < 4; i++)
            d->prob.ymode[i] = (u8)lit(b, 8);
    if (lit(b, 1))
        for (int i = 0; i < 3; i++)
            d->prob.uvmode[i] = (u8)lit(b, 8);
    for (int k = 0; k < 2; k++)
        for (int i = 0; i < 19; i++)
            if (get(b, update[k][i])) {
                const u32 v      = lit(b, 7);
                d->prob.mv[k][i] = (u8)(v ? v << 1 : 1);
            }
}

/**
 * Tell whether two vectors are the same.
 * @param a (Vp8Mv)
 * @param b (Vp8Mv)
 * @return (bool)
 */
static bool same(Vp8Mv a, Vp8Mv b) { return a.row == b.row && a.col == b.col; }

/**
 * Read one part of a motion vector.
 * @param b (Bool*)
 * @param p (const u8*)
 * @return (i32) in eighths
 */
static i32 read_part(Bool* b, const u8* p) {
    i32 v = 0;
    if (get(b, p[MV_SHORT])) {
        for (int i = 0; i < 3; i++)
            v += get(b, p[MV_BITS + i]) << i;
        for (int i = MV_LONG - 1; i > 3; i--)
            v += get(b, p[MV_BITS + i]) << i;
        if (v < 16 || get(b, p[MV_BITS + 3]))
            v += 8;
    } else {
        const u8* t = p + MV_TREE;
        const int a = get(b, t[0]), c = get(b, t[a ? 4 : 1]);
        v = a * 4 + c * 2;
        v += get(b, t[(a ? 5 : 2) + c]);
    }
    return v && get(b, p[MV_SIGN]) ? -2 * v : 2 * v;
}

/**
 * Read a motion vector that is given as the difference to another.
 * @param d (Vp8*)
 * @param from (Vp8Mv)
 * @return (Vp8Mv)
 */
static Vp8Mv read_mv(Vp8* d, Vp8Mv from) {
    from.row += read_part(&d->hdr, d->prob.mv[0]);
    from.col += read_part(&d->hdr, d->prob.mv[1]);
    return from;
}

/**
 * Keep a vector from pointing more than a macroblock out of the picture.
 * @param d (const Vp8*)
 * @param v (Vp8Mv)
 * @param mx (int)
 * @param my (int)
 * @return (Vp8Mv)
 */
static Vp8Mv bounded(const Vp8* d, Vp8Mv v, int mx, int my) {
    return (Vp8Mv){.row = CLAMP(v.row, -(my + 1) * 128, (d->mbh - my) * 128),
                   .col = CLAMP(v.col, -(mx + 1) * 128, (d->mbw - mx) * 128)};
}

typedef struct Near {
    Vp8Mv mv[4];
    int count[4];
} Near;

/**
 * Collect the vectors of the neighbours (section 18.3).
 * @param d (const Vp8*)
 * @param mb (const MbInfo*)
 * @return (Near)
 */
static Near find_near(const Vp8* d, const MbInfo* mb) {
    const int stride              = d->mbw + 1;
    const MbInfo* const around[3] = {mb - stride, mb - 1, mb - stride - 1};
    Near n                        = {0};
    int at                        = 0;
    for (int i = 0; i < 3; i++) {
        const MbInfo* o  = around[i];
        const int weight = i < 2 ? 2 : 1;
        if (!o->ref)
            continue;
        Vp8Mv v = o->mv;
        if (!v.row && !v.col) {
            n.count[0] += weight;
            continue;
        }
        if (d->bias[o->ref] != d->bias[mb->ref])
            v = (Vp8Mv){-v.row, -v.col};
        if (!at || !same(v, n.mv[at]))
            n.mv[++at] = v;
        n.count[at] += weight;
    }
    if (n.count[3] && same(n.mv[3], n.mv[1]))
        n.count[1]++;
    n.count[3] = ((around[0]->ymode == SPLIT_MV) + (around[1]->ymode == SPLIT_MV)) * 2 +
                 (around[2]->ymode == SPLIT_MV);
    if (n.count[2] > n.count[1]) {
        const Vp8Mv v   = n.mv[1];
        const int count = n.count[1];
        n.mv[1]         = n.mv[2];
        n.count[1]      = n.count[2];
        n.mv[2]         = v;
        n.count[2]      = count;
    }
    if (n.count[1] >= n.count[0])
        n.mv[0] = n.mv[1];
    return n;
}

/**
 * Return the vector of a block of 4x4; those of its neighbours are asked for with x or y of -1.
 * @param d (const Vp8*)
 * @param mb (const MbInfo*)
 * @param x (int)
 * @param y (int)
 * @return (Vp8Mv)
 */
static Vp8Mv part_mv(const Vp8* d, const MbInfo* mb, int x, int y) {
    const MbInfo* o = x < 0 ? mb - 1 : y < 0 ? mb - d->mbw - 1 : mb;
    return o == mb || o->ymode == SPLIT_MV ? o->mvs[(y & 3) * 4 + (x & 3)] : o->mv;
}

/**
 * Read the vectors of a macroblock whose parts have their own (section 16.3).
 * @param d (Vp8*)
 * @param mb (MbInfo*)
 * @param best (Vp8Mv)
 * @return (void)
 */
static void read_split(Vp8* d, MbInfo* mb, Vp8Mv best) {
    static const u8 probs[5][3] = {
        {147, 136, 18}, {106, 145, 1}, {179, 121, 1}, {223, 1, 34}, {208, 1, 1}};
    static const u8 sizes[4][2] = {{4, 2}, {2, 4}, {2, 2}, {1, 1}};
    Bool* b                     = &d->hdr;
    const int part              = !get(b, 110)   ? 3
                                  : !get(b, 111) ? 2
                                                 : get(b, 150),
              w = sizes[part][0], h = sizes[part][1];
    for (int y = 0; y < 4; y += h)
        for (int x = 0; x < 4; x += w) {
            const Vp8Mv l = part_mv(d, mb, x - 1, y), a = part_mv(d, mb, x, y - 1);
            const bool no_l = !l.row && !l.col, no_a = !a.row && !a.col;
            const u8* p   = probs[same(l, a) ? 3 + no_a : no_a ? 2 : no_l];
            const Vp8Mv v = !get(b, p[0])   ? l
                            : !get(b, p[1]) ? a
                            : !get(b, p[2]) ? (Vp8Mv){0}
                                            : read_mv(d, best);
            for (int i = 0; i < w * h; i++)
                mb->mvs[(y + i / w) * 4 + x + i % w] = v;
        }
    mb->mv = mb->mvs[15];
}

/**
 * Read how a macroblock is predicted within a picture that is no key frame.
 * @param d (Vp8*)
 * @param mb (MbInfo*)
 * @param uvmode (int*)
 * @param sub (u8[16])
 * @return (void)
 */
static void intra_modes(Vp8* d, MbInfo* mb, int* uvmode, u8 sub[16]) {
    static const u8 fixed[9] = {120, 90, 79, 133, 87, 85, 80, 111, 151};
    const u8 *y = d->prob.ymode, *uv = d->prob.uvmode;
    Bool* b   = &d->hdr;
    mb->ymode = !get(b, y[0])   ? DC_PRED
                : !get(b, y[1]) ? (get(b, y[2]) ? H_PRED : V_PRED)
                : get(b, y[3])  ? B_PRED
                                : TM_PRED;
    for (int i = 0; i < 16 && mb->ymode == B_PRED; i++)
        sub[i] = (u8)vp8_read_bmode(b, fixed);
    *uvmode = !get(b, uv[0]) ? DC_PRED : !get(b, uv[1]) ? V_PRED : get(b, uv[2]) ? TM_PRED : H_PRED;
}

/**
 * Read how a macroblock is predicted in a picture that is no key frame.
 * @param d (Vp8*)
 * @param mb (MbInfo*)
 * @param mx (int)
 * @param my (int)
 * @param uvmode (int*) set when it is predicted within the picture, as is sub
 * @param sub (u8[16])
 * @return (void)
 */
void vp8_inter_modes(Vp8* d, MbInfo* mb, int mx, int my, int* uvmode, u8 sub[16]) {
    static const u8 contexts[6][4] = {{7, 1, 1, 143},    {14, 18, 14, 107},   {135, 64, 57, 68},
                                      {60, 56, 128, 65}, {159, 134, 128, 34}, {234, 188, 128, 28}};
    Bool* b                        = &d->hdr;
    if (!get(b, d->intra_prob)) {
        intra_modes(d, mb, uvmode, sub);
        return;
    }
    mb->ref          = (u8)(get(b, d->last_prob) ? REF_GOLDEN + get(b, d->golden_prob) : REF_LAST);
    const Near n     = find_near(d, mb);
    const Vp8Mv best = bounded(d, n.mv[0], mx, my);
    if (!get(b, contexts[n.count[0]][0])) {
        mb->ymode = ZERO_MV;
    } else if (!get(b, contexts[n.count[1]][1])) {
        mb->ymode = NEAREST_MV;
        mb->mv    = bounded(d, n.mv[1], mx, my);
    } else if (!get(b, contexts[n.count[2]][2])) {
        mb->ymode = NEAR_MV;
        mb->mv    = bounded(d, n.mv[2], mx, my);
    } else if (!get(b, contexts[n.count[3]][3])) {
        mb->ymode = NEW_MV;
        mb->mv    = read_mv(d, best);
    } else {
        mb->ymode = SPLIT_MV;
        read_split(d, mb, best);
    }
}

typedef struct Plane {
    const u8* p;
    int stride, w, h;
} Plane;

/**
 * Filter a block in one direction.
 * @param in (const u8* restrict)
 * @param stride (int)
 * @param step (int) to the next sample in that direction
 * @param f (const i16*) 6 weights
 * @param w (int)
 * @param h (int)
 * @param o (u8* restrict)
 * @param os (int)
 * @return (void)
 */
static void filter(const u8* restrict in, int stride, int step, const i16* f, int w, int h,
                   u8* restrict o, int os) {
    for (int y = 0; y < h; y++, in += stride, o += os)
        for (int x = 0; x < w; x++) {
            const u8* s = in + x;
            const int v = (s[-2 * step] * f[0] + s[-step] * f[1] + s[0] * f[2] + s[step] * f[3] +
                           s[2 * step] * f[4] + s[3 * step] * f[5] + 64) >>
                          7;
            o[x] = (u8)CLAMP(v, 0, 255);
        }
}

/**
 * Predict a block from another picture.
 * @param d (const Vp8*)
 * @param from (const Plane*)
 * @param x (int)
 * @param y (int)
 * @param size (int)
 * @param v (Vp8Mv) in eighths of a sample of this plane
 * @param o (u8*)
 * @param os (int)
 * @return (void)
 */
static void predict(const Vp8* d, const Plane* from, int x, int y, int size, Vp8Mv v, u8* o,
                    int os) {
    static const i16 six[8][6] = {{0, 0, 128, 0, 0, 0},     {0, -6, 123, 12, -1, 0},
                                  {2, -11, 108, 36, -8, 1}, {0, -9, 93, 50, -6, 0},
                                  {3, -16, 77, 77, -16, 3}, {0, -6, 50, 93, -9, 0},
                                  {1, -8, 36, 108, -11, 2}, {0, -1, 12, 123, -6, 0}};
    static const i16 two[8][6] = {{0, 0, 128, 0, 0, 0}, {0, 0, 112, 16, 0, 0}, {0, 0, 96, 32, 0, 0},
                                  {0, 0, 80, 48, 0, 0}, {0, 0, 64, 64, 0, 0},  {0, 0, 48, 80, 0, 0},
                                  {0, 0, 32, 96, 0, 0}, {0, 0, 16, 112, 0, 0}};
    const i16(*taps)[6]        = d->version ? two : six;
    const int fx = v.col & 7, fy = v.row & 7, stride = from->stride;
    u8 edge[21 * 21], half[21 * 16];
    x += v.col >> 3;
    y += v.row >> 3;
    const u8* in;
    int is = stride;
    if (x < 2 || y < 2 || x + size + 3 > from->w || y + size + 3 > from->h) {
        for (int i = 0; i < size + 5; i++) {
            const u8* row = from->p + (ptrdiff_t)CLAMP(y - 2 + i, 0, from->h - 1) * stride;
            for (int k = 0; k < size + 5; k++)
                edge[i * 21 + k] = row[CLAMP(x - 2 + k, 0, from->w - 1)];
        }
        in = edge + 2 * 21 + 2;
        is = 21;
    } else
        in = from->p + (ptrdiff_t)y * stride + x;
    if (fx && fy) {
        filter(in - 2 * is, is, 1, taps[fx], size, size + 5, half, 16);
        filter(half + 2 * 16, 16, 16, taps[fy], size, size, o, os);
    } else if (fx || fy) {
        filter(in, is, fx ? 1 : is, taps[fx | fy], size, size, o, os);
    } else {
        for (int i = 0; i < size; i++)
            memcpy(o + i * os, in + i * is, (size_t)size);
    }
}

/**
 * Return the vector for a block of 4x4 of chroma: the mean of those of the four of luma.
 * @param d (const Vp8*)
 * @param mb (const MbInfo*)
 * @param x (int)
 * @param y (int)
 * @return (Vp8Mv)
 */
static Vp8Mv chroma_mv(const Vp8* d, const MbInfo* mb, int x, int y) {
    i32 row = 0, col = 0;
    for (int i = 0; i < 4; i++) {
        const Vp8Mv v = mb->mvs[(y * 2 + (i >> 1)) * 4 + x * 2 + (i & 1)];
        row += v.row;
        col += v.col;
    }
    row = (row + (row < 0 ? -4 : 4)) / 8;
    col = (col + (col < 0 ? -4 : 4)) / 8;
    return d->version == 3 ? (Vp8Mv){row & ~7, col & ~7} : (Vp8Mv){row, col};
}

/**
 * Predict a macroblock from an earlier picture.
 * @param d (const Vp8*)
 * @param mb (const MbInfo*)
 * @param mx (int)
 * @param my (int)
 * @return (void)
 */
void vp8_predict_inter(const Vp8* d, const MbInfo* mb, int mx, int my) {
    const Vp8Frame *from = d->ref[mb->ref], *to = d->now;
    const Plane y    = {from->y, d->ys, d->mbw * 16, d->mbh * 16};
    const Plane c[2] = {{from->u, d->uvs, d->mbw * 8, d->mbh * 8},
                        {from->v, d->uvs, d->mbw * 8, d->mbh * 8}};
    u8* const co[2]  = {to->u, to->v};
    const bool split = mb->ymode == SPLIT_MV;
    const int ls = split ? 4 : 16, cs = split ? 4 : 8;
    for (int i = 0; i < (split ? 16 : 1); i++) {
        const int px = mx * 16 + (i & 3) * 4, py = my * 16 + (i >> 2) * 4;
        predict(d, &y, px, py, ls, split ? mb->mvs[i] : mb->mv, to->y + (ptrdiff_t)py * d->ys + px,
                d->ys);
    }
    Vp8Mv whole = {mb->mv.row + (mb->mv.row < 0 ? -1 : 1), mb->mv.col + (mb->mv.col < 0 ? -1 : 1)};
    whole       = (Vp8Mv){whole.row / 2, whole.col / 2};
    if (d->version == 3)
        whole = (Vp8Mv){whole.row & ~7, whole.col & ~7};
    for (int i = 0; i < (split ? 4 : 1); i++) {
        const int px = mx * 8 + (i & 1) * 4, py = my * 8 + (i >> 1) * 4;
        const Vp8Mv v = split ? chroma_mv(d, mb, i & 1, i >> 1) : whole;
        for (int k = 0; k < 2; k++)
            predict(d, &c[k], px, py, cs, v, co[k] + (ptrdiff_t)py * d->uvs + px, d->uvs);
    }
}
