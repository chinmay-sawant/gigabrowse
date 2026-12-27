#include "vp8.h"
#include "simd.h"
#include "vp8_tables.h"

/**
 * Clamp a quantizer index to 0..127.
 * @param q (int)
 * @return (int)
 */
static int clampq(int q) { return CLAMP(q, 0, 127); }

/**
 * Clamp a sample to 0..255.
 * @param v (int)
 * @return (u8)
 */
static u8 clamp8(int v) { return (u8)CLAMP(v, 0, 255); }

/**
 * Check the key frame start code and read the size.
 * @param p (const u8*)
 * @param n (size_t)
 * @param w (int*)
 * @param h (int*)
 * @return (bool)
 */
bool vp8_size(const u8* p, size_t n, int* w, int* h) {
    if (n < 10 || p[0] & 1 || p[3] != 0x9D || p[4] != 1 || p[5] != 0x2A)
        return false;
    *w = (int)(rd16le(p + 6) & 0x3FFF);
    *h = (int)(rd16le(p + 8) & 0x3FFF);
    return *w && *h;
}

/**
 * Read the segments' quantizers, filter levels and tree probabilities.
 * @param d (Vp8*)
 * @param b (Bool*)
 * @return (void)
 */
static void read_segments(Vp8* d, Bool* b) {
    d->seg_prob[0] = d->seg_prob[1] = d->seg_prob[2] = 255;
    d->seg_map                                       = false;
    if ((d->seg_on = lit(b, 1))) {
        d->seg_map = lit(b, 1);
        if (lit(b, 1)) {
            d->seg_abs = lit(b, 1);
            for (int i = 0; i < 4; i++)
                d->seg_q[i] = opt_slit(b, 7);
            for (int i = 0; i < 4; i++)
                d->seg_lf[i] = opt_slit(b, 6);
        }
        if (d->seg_map)
            for (int i = 0; i < 3; i++)
                if (lit(b, 1))
                    d->seg_prob[i] = (u8)lit(b, 8);
    }
}

/**
 * Read the quantizer indexes and compute the steps for each segment.
 * @param d (Vp8*)
 * @param b (Bool*)
 * @return (void)
 */
static void read_quantizers(Vp8* d, Bool* b) {
    int yac = (int)lit(b, 7), dq[5];
    for (int i = 0; i < 5; i++)
        dq[i] = opt_slit(b, 4);
    for (int i = 0; i < 4; i++) {
        int base = !d->seg_on ? yac : d->seg_abs ? d->seg_q[i] : yac + d->seg_q[i];
        Quant* q = &d->q[i];
        q->y1[0] = vp8_dc_q[clampq(base + dq[0])];
        q->y1[1] = vp8_ac_q[clampq(base)];
        q->y2[0] = vp8_dc_q[clampq(base + dq[1])] * 2;
        q->y2[1] = MAX(8, vp8_ac_q[clampq(base + dq[2])] * 155 / 100);
        q->uv[0] = MIN(132, vp8_dc_q[clampq(base + dq[3])]);
        q->uv[1] = vp8_ac_q[clampq(base + dq[4])];
    }
}

/**
 * Start a decoder for each coefficient partition; false when the size table is cut off.
 * @param d (Vp8*)
 * @param p (const u8*)
 * @param n (size_t)
 * @return (bool)
 */
static bool split_partitions(Vp8* d, const u8* p, size_t n) {
    size_t table = 3 * (size_t)(d->nparts - 1);
    if (n < table)
        return false;
    const u8* sizes = p;
    p += table;
    n -= table;
    for (int i = 0; i < d->nparts; i++) {
        size_t k = i + 1 < d->nparts ? rd24le(sizes + 3 * i) : n;
        k        = MIN(k, n);
        bool_init(&d->part[i], p, k);
        p += k;
        n -= k;
    }
    return true;
}

/**
 * Read how strong the filter is, and by how much that differs between kinds of macroblocks.
 * @param d (Vp8*)
 * @param b (Bool*)
 * @return (void)
 */
static void read_filter(Vp8* d, Bool* b) {
    d->simple = lit(b, 1);
    d->level  = (int)lit(b, 6);
    d->sharp  = (int)lit(b, 3);
    if (!(d->lf_delta = lit(b, 1)) || !lit(b, 1))
        return;
    for (int i = 0; i < 4; i++)
        if (lit(b, 1))
            d->ref_delta[i] = slit(b, 6);
    for (int i = 0; i < 4; i++)
        if (lit(b, 1))
            d->mode_delta[i] = slit(b, 6);
}

/**
 * Forget what earlier pictures left: a key frame starts anew.
 * @param d (Vp8*)
 * @return (void)
 */
static void start_anew(Vp8* d) {
    vp8_default_probs(&d->prob);
    d->seg_abs = false;
    memset(d->seg_q, 0, sizeof d->seg_q);
    memset(d->seg_lf, 0, sizeof d->seg_lf);
    memset(d->ref_delta, 0, sizeof d->ref_delta);
    memset(d->mode_delta, 0, sizeof d->mode_delta);
    memset(d->bias, 0, sizeof d->bias);
    memset(d->copy, 0, sizeof d->copy);
    memset(d->renew, true, sizeof d->renew);
}

/**
 * Parse the frame header behind the size and set up the partitions; false when invalid or cut
 * short.
 * @param d (Vp8*)
 * @param p (const u8*) the whole frame
 * @param n (size_t)
 * @return (bool)
 */
static bool read_header(Vp8* d, const u8* p, size_t n) {
    const size_t head = d->key ? 10 : 3, first = MIN(rd24le(p) >> 5, n - head);
    Bool* b    = &d->hdr;
    d->version = MIN(p[0] >> 1 & 7, 3);
    d->show    = p[0] >> 4 & 1;
    p += head;
    n -= head;
    bool_init(b, p, first);
    if (d->forget)
        d->prob = d->saved;
    if (d->key) {
        lit(b, 2);
        start_anew(d);
    }
    read_segments(d, b);
    read_filter(d, b);
    d->nparts = 1 << lit(b, 2);
    read_quantizers(d, b);
    if (!d->key)
        vp8_inter_header(d);
    d->forget = !lit(b, 1);
    if (d->forget)
        d->saved = d->prob;
    if (!d->key)
        d->renew[REF_LAST] = lit(b, 1);
    for (size_t i = 0; i < sizeof d->prob.coeff; i++)
        if (get(b, vp8_coeff_update_prob[i]))
            d->prob.coeff[i] = (u8)lit(b, 8);
    if ((d->use_skip = lit(b, 1)))
        d->skip_prob = (u8)lit(b, 8);
    if (!d->key)
        vp8_inter_probs(d);
    return !bool_over(b) && split_partitions(d, p + first, n - first);
}

/**
 * Returns one past the position of the last token, i.e. how far the block was coded.
 * @param b (Bool*)
 * @param plane (const u8*)
 * @param ctx (int)
 * @param i (int)
 * @param q (const int[2])
 * @param out (i16*)
 * @return (int)
 */
static int read_coeffs(Bool* b, const u8* plane, int ctx, int i, const int q[2], i16* out) {
    static const u8 band[17] = {0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 0};
    static const u8 zz[16]   = {0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15};
    static const u8 cat3[] = {173, 148, 140, 0}, cat4[] = {176, 155, 140, 135, 0},
                    cat5[]         = {180, 157, 141, 134, 130, 0},
                    cat6[]         = {254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129, 0};
    static const u8* const cats[4] = {cat3, cat4, cat5, cat6};
    const u8* p                    = plane + band[i] * 33 + ctx * 11;
    while (i < 16) {
        if (!get(b, p[0]))
            return i;
        while (!get(b, p[1])) {
            if (++i == 16)
                return 16;
            p = plane + band[i] * 33;
        }
        int v;
        if (!get(b, p[2]))
            v = 1;
        else if (!get(b, p[3]))
            v = !get(b, p[4]) ? 2 : 3 + get(b, p[5]);
        else if (!get(b, p[6])) {
            if (!get(b, p[7]))
                v = 5 + get(b, 159);
            else {
                v = 7 + 2 * get(b, 165);
                v += get(b, 145);
            }
        } else {
            int hi = get(b, p[8]), c = 2 * hi + get(b, p[9 + hi]);
            v = 0;
            for (const u8* t = cats[c]; *t; t++)
                v = 2 * v + get(b, *t);
            v += 3 + (8 << c);
        }
        int k      = i++;
        p          = plane + band[i] * 33 + (v > 1 ? 22 : 11);
        out[zz[k]] = (i16)((get(b, 128) ? -v : v) * q[k > 0]);
    }
    return 16;
}

/**
 * Undo the Walsh-Hadamard transform into the DC of each of the 16 luma blocks.
 * @param in (const i16*)
 * @param coef (i16*)
 * @return (void)
 */
static void inverse_wht(const i16* in, i16* coef) {
    int t[16];
    for (int i = 0; i < 4; i++) {
        int a = in[i] + in[12 + i], b = in[4 + i] + in[8 + i], c = in[4 + i] - in[8 + i],
            d     = in[i] - in[12 + i];
        t[i]      = a + b;
        t[4 + i]  = c + d;
        t[8 + i]  = a - b;
        t[12 + i] = d - c;
    }
    for (int i = 0; i < 4; i++) {
        const int* r = t + 4 * i;
        int a = r[0] + r[3], b = r[1] + r[2], c = r[1] - r[2], d = r[0] - r[3];
        i16* o = coef + 64 * i;
        o[0]   = (i16)((a + b + 3) >> 3);
        o[16]  = (i16)((c + d + 3) >> 3);
        o[32]  = (i16)((a - b + 3) >> 3);
        o[48]  = (i16)((d - c + 3) >> 3);
    }
}

/**
 * Multiply by sqrt(2) * cos(pi / 8).
 * @param a (int)
 * @return (int)
 */
static inline int mul1(int a) { return a + (a * 20091 >> 16); }

/**
 * Multiply by sqrt(2) * sin(pi / 8).
 * @param a (int)
 * @return (int)
 */
static inline int mul2(int a) { return a * 35468 >> 16; }

/**
 * Add the inverse DCT of a 4 x 4 block to the prediction at dst.
 * @param in (const i16*)
 * @param dst (u8*)
 * @param stride (int)
 * @return (void)
 */
static void add_residue(const i16* in, u8* dst, int stride) {
    i16 t[16];
    for (int i = 0; i < 4; i++) {
        int a = in[i] + in[8 + i], b = in[i] - in[8 + i];
        int c = mul2(in[4 + i]) - mul1(in[12 + i]), d = mul1(in[4 + i]) + mul2(in[12 + i]);
        t[i]      = (i16)(a + d);
        t[12 + i] = (i16)(a - d);
        t[4 + i]  = (i16)(b + c);
        t[8 + i]  = (i16)(b - c);
    }
    for (int i = 0; i < 4; i++, dst += stride) {
        const i16* r = t + 4 * i;
        int a = r[0] + r[2] + 4, b = r[0] - r[2] + 4;
        int c = mul2(r[1]) - mul1(r[3]), d = mul1(r[1]) + mul2(r[3]);
        dst[0] = clamp8(dst[0] + ((a + d) >> 3));
        dst[3] = clamp8(dst[3] + ((a - d) >> 3));
        dst[1] = clamp8(dst[1] + ((b + c) >> 3));
        dst[2] = clamp8(dst[2] + ((b - c) >> 3));
    }
}

/**
 * Predict a whole luma or chroma block of a macroblock.
 * @param o (u8*)
 * @param s (int)
 * @param size (int)
 * @param mode (int)
 * @param has_left (bool)
 * @param has_top (bool)
 * @return (void)
 */
static void predict_block(u8* o, int s, int size, int mode, bool has_left, bool has_top) {
    const u8* top = o - s;
    int tl        = top[-1];
    switch (mode) {
    case DC_PRED: {
        int sum = 0, sh = size == 16 ? 3 : 2;
        if (has_top) {
            sh++;
            for (int i = 0; i < size; i++)
                sum += top[i];
        }
        if (has_left) {
            sh++;
            for (int i = 0; i < size; i++)
                sum += o[i * s - 1];
        }
        int v = has_top || has_left ? (sum + (1 << (sh - 1))) >> sh : 128;
        for (int y = 0; y < size; y++)
            memset(o + y * s, v, (size_t)size);
        break;
    }
    case V_PRED:
        for (int y = 0; y < size; y++)
            memcpy(o + y * s, top, (size_t)size);
        break;
    case H_PRED:
        for (int y = 0; y < size; y++)
            memset(o + y * s, o[y * s - 1], (size_t)size);
        break;
    default:
        for (int y = 0; y < size; y++) {
            int k = o[y * s - 1] - tl;
            for (int x = 0; x < size; x++)
                o[y * s + x] = clamp8(top[x] + k);
        }
    }
}

#define AVG3(x, y, z) ((u8)(((x) + 2 * (y) + (z) + 2) >> 2))
#define AVG2(x, y) ((u8)(((x) + (y) + 1) >> 1))

/**
 * Predict a 4 x 4 luma block; right holds the four pixels above and to the right.
 * @param o (u8*)
 * @param s (int)
 * @param mode (int)
 * @param right (const u8[4])
 * @return (void)
 */
static void predict_sub(u8* o, int s, int mode, const u8 right[4]) {
    u8 e[13];
    for (int i = 0; i < 4; i++)
        e[i] = o[(3 - i) * s - 1];
    memcpy(e + 4, o - s - 1, 5);
    memcpy(e + 9, right, 4);
    const u8* a = e + 5;
    u8 l[4]     = {e[3], e[2], e[1], e[0]};
#define B(r, c) o[(r) * s + (c)]
#define E3(i) AVG3(e[(i) - 1], e[i], e[(i) + 1])
#define E2(i) AVG2(e[i], e[(i) + 1])
#define A3(i) AVG3(a[(i) - 1], a[i], a[(i) + 1])
#define A2(i) AVG2(a[i], a[(i) + 1])
    switch (mode) {
    case B_DC: {
        int v = 4;
        for (int i = 0; i < 4; i++)
            v += a[i] + l[i];
        for (int y = 0; y < 4; y++)
            memset(o + y * s, v >> 3, 4);
        break;
    }
    case B_TM:
        predict_block(o, s, 4, TM_PRED, true, true);
        break;
    case B_VE: {
        u8 r[4] = {A3(0), A3(1), A3(2), A3(3)};
        for (int y = 0; y < 4; y++)
            memcpy(o + y * s, r, 4);
        break;
    }
    case B_HE:
        memset(o, AVG3(e[4], l[0], l[1]), 4);
        memset(o + s, AVG3(l[0], l[1], l[2]), 4);
        memset(o + 2 * s, AVG3(l[1], l[2], l[3]), 4);
        memset(o + 3 * s, AVG3(l[2], l[3], l[3]), 4);
        break;
    case B_LD:
        B(0, 0) = A3(1);
        B(0, 1) = B(1, 0) = A3(2);
        B(0, 2) = B(1, 1) = B(2, 0) = A3(3);
        B(0, 3) = B(1, 2) = B(2, 1) = B(3, 0) = A3(4);
        B(1, 3) = B(2, 2) = B(3, 1) = A3(5);
        B(2, 3) = B(3, 2) = A3(6);
        B(3, 3)           = AVG3(a[6], a[7], a[7]);
        break;
    case B_RD:
        B(3, 0) = E3(1);
        B(3, 1) = B(2, 0) = E3(2);
        B(3, 2) = B(2, 1) = B(1, 0) = E3(3);
        B(3, 3) = B(2, 2) = B(1, 1) = B(0, 0) = E3(4);
        B(2, 3) = B(1, 2) = B(0, 1) = E3(5);
        B(1, 3) = B(0, 2) = E3(6);
        B(0, 3)           = E3(7);
        break;
    case B_VR:
        B(3, 0) = E3(2);
        B(2, 0) = E3(3);
        B(3, 1) = B(1, 0) = E3(4);
        B(2, 1) = B(0, 0) = E2(4);
        B(3, 2) = B(1, 1) = E3(5);
        B(2, 2) = B(0, 1) = E2(5);
        B(3, 3) = B(1, 2) = E3(6);
        B(2, 3) = B(0, 2) = E2(6);
        B(1, 3)           = E3(7);
        B(0, 3)           = E2(7);
        break;
    case B_VL:
        B(0, 0) = A2(0);
        B(1, 0) = A3(1);
        B(2, 0) = B(0, 1) = A2(1);
        B(1, 1) = B(3, 0) = A3(2);
        B(2, 1) = B(0, 2) = A2(2);
        B(3, 1) = B(1, 2) = A3(3);
        B(2, 2) = B(0, 3) = A2(3);
        B(3, 2) = B(1, 3) = A3(4);
        B(2, 3)           = A3(5);
        B(3, 3)           = A3(6);
        break;
    case B_HD:
        B(3, 0) = E2(0);
        B(3, 1) = E3(1);
        B(2, 0) = B(3, 2) = E2(1);
        B(2, 1) = B(3, 3) = E3(2);
        B(2, 2) = B(1, 0) = E2(2);
        B(2, 3) = B(1, 1) = E3(3);
        B(1, 2) = B(0, 0) = E2(3);
        B(1, 3) = B(0, 1) = E3(4);
        B(0, 2)           = E3(5);
        B(0, 3)           = E3(6);
        break;
    default:
        B(0, 0) = AVG2(l[0], l[1]);
        B(0, 1) = AVG3(l[0], l[1], l[2]);
        B(0, 2) = B(1, 0) = AVG2(l[1], l[2]);
        B(0, 3) = B(1, 1) = AVG3(l[1], l[2], l[3]);
        B(1, 2) = B(2, 0) = AVG2(l[2], l[3]);
        B(1, 3) = B(2, 1) = AVG3(l[2], l[3], l[3]);
        B(2, 2) = B(2, 3) = B(3, 0) = B(3, 1) = B(3, 2) = B(3, 3) = l[3];
    }
#undef B
}

/**
 * Read the prediction mode of a 4 x 4 block; p holds its nine probabilities.
 * @param b (Bool*)
 * @param p (const u8*)
 * @return (int)
 */
int vp8_read_bmode(Bool* b, const u8* p) {
    if (!get(b, p[0]))
        return B_DC;
    if (!get(b, p[1]))
        return B_TM;
    if (!get(b, p[2]))
        return B_VE;
    if (!get(b, p[3])) {
        if (!get(b, p[4]))
            return B_HE;
        return get(b, p[5]) ? B_VR : B_RD;
    }
    if (!get(b, p[6]))
        return B_LD;
    if (!get(b, p[7]))
        return B_VL;
    return get(b, p[8]) ? B_HU : B_HD;
}

typedef struct Left {
    u8 modes[4], nz[9];
} Left;

/**
 * Reads the residue of a macroblock into coef[25][16]. Sets bits of *has for blocks with something
 * to add.
 * @param d (Vp8*)
 * @param b (Bool*)
 * @param q (const Quant*)
 * @param y2 (bool)
 * @param above (u8*)
 * @param left (u8*)
 * @param coef (i16*)
 * @param has (u32*)
 * @return (bool)
 */
static bool read_residue(Vp8* d, Bool* b, const Quant* q, bool y2, u8* above, u8* left, i16* coef,
                         u32* has) {
    int first       = 0;
    const u8* plane = d->prob.coeff + 3 * 264;
    bool any        = false;
    *has            = 0;
    if (y2) {
        i16 dc[16] = {0};
        int n      = read_coeffs(b, d->prob.coeff + 264, above[8] + left[8], 0, q->y2, dc);
        above[8] = left[8] = n > 0;
        if (n) {
            inverse_wht(dc, coef);
            for (int i = 0; i < 16; i++)
                if (coef[16 * i])
                    *has |= 1u << i;
            any = true;
        }
        first = 1;
        plane = d->prob.coeff;
    }
    for (int i = 0; i < 16; i++) {
        u8 *a = &above[i & 3], *l = &left[i >> 2];
        int n = read_coeffs(b, plane, *a + *l, first, q->y1, coef + 16 * i);
        *a = *l = n > first;
        if (n > first)
            *has |= 1u << i;
    }
    for (int i = 16; i < 24; i++) {
        int c = (i - 16) >> 2;
        u8 *a = &above[4 + 2 * c + (i & 1)], *l = &left[4 + 2 * c + (i >> 1 & 1)];
        int n = read_coeffs(b, d->prob.coeff + 2 * 264, *a + *l, 0, q->uv, coef + 16 * i);
        *a = *l = n > 0;
        if (n)
            *has |= 1u << i;
    }
    return any || *has;
}

/**
 * Read how a macroblock of a key frame is predicted.
 * @param d (Vp8*)
 * @param mx (int)
 * @param left (Left*)
 * @param uvmode (int*)
 * @param sub (u8[16])
 * @return (int) the mode of luma
 */
static int key_modes(Vp8* d, int mx, Left* left, int* uvmode, u8 sub[16]) {
    static const u8 as_sub[4] = {B_DC, B_VE, B_HE, B_TM};
    Bool* b                   = &d->hdr;
    u8* am                    = d->above_modes + 4 * mx;
    int ymode                 = B_PRED;
    if (get(b, 145))
        ymode = get(b, 156) ? (get(b, 128) ? TM_PRED : H_PRED) : (get(b, 163) ? V_PRED : DC_PRED);
    if (ymode == B_PRED) {
        for (int i = 0; i < 16; i++) {
            u8 *a = &am[i & 3], *l = &left->modes[i >> 2];
            sub[i] = *a = *l = (u8)vp8_read_bmode(b, vp8_kf_bmode_prob + (*a * 10 + *l) * 9);
        }
    } else {
        memset(am, as_sub[ymode], 4);
        memset(left->modes, as_sub[ymode], 4);
    }
    *uvmode = !get(b, 142) ? DC_PRED : !get(b, 114) ? V_PRED : get(b, 183) ? TM_PRED : H_PRED;
    return ymode;
}

/**
 * Return how strongly the edges of a macroblock are filtered.
 * @param d (const Vp8*)
 * @param mb (const MbInfo*)
 * @return (u8)
 */
static u8 filter_level(const Vp8* d, const MbInfo* mb) {
    int level = d->level;
    if (d->seg_on) {
        level = d->seg_abs ? d->seg_lf[mb->seg] : level + d->seg_lf[mb->seg];
        level = CLAMP(level, 0, 63);
    }
    if (d->lf_delta) {
        level += d->ref_delta[mb->ref];
        if (mb->ymode == B_PRED)
            level += d->mode_delta[0];
        else if (mb->ref)
            level += d->mode_delta[mb->ymode == ZERO_MV ? 1 : mb->ymode == SPLIT_MV ? 3 : 2];
    }
    return (u8)CLAMP(level, 0, 63);
}

/**
 * Predict the luma of a macroblock block by block, adding the residue of each before the next.
 * @param d (const Vp8*)
 * @param y (u8*)
 * @param mx (int)
 * @param my (int)
 * @param sub (const u8[16])
 * @param coef (const i16*)
 * @param has (u32)
 * @return (void)
 */
static void predict_subs(const Vp8* d, u8* y, int mx, int my, const u8 sub[16], const i16* coef,
                         u32 has) {
    u8 right[4];
    if (my && mx == d->mbw - 1)
        memset(right, y[15 - d->ys], 4);
    else
        memcpy(right, y + 16 - d->ys, 4);
    for (int i = 0; i < 16; i++) {
        u8* o = y + (i >> 2) * 4 * d->ys + (i & 3) * 4;
        predict_sub(o, d->ys, sub[i], (i & 3) == 3 ? right : o + 4 - d->ys);
        if (has >> i & 1)
            add_residue(coef + 16 * i, o, d->ys);
    }
}

/**
 * Read the modes and residue of a macroblock and reconstruct it.
 * @param d (Vp8*)
 * @param mx (int)
 * @param my (int)
 * @param left (Left*)
 * @return (void)
 */
static void macroblock(Vp8* d, int mx, int my, Left* left) {
    Bool *b = &d->hdr, *t = &d->part[my & (d->nparts - 1)];
    MbInfo* mb = &d->mb[my * (d->mbw + 1) + mx];
    u8 *anz    = d->above_nz + 9 * mx, sub[16];
    int uvmode = DC_PRED;
    if (d->seg_map)
        mb->seg =
            (u8)(get(b, d->seg_prob[0]) ? 2 + get(b, d->seg_prob[2]) : get(b, d->seg_prob[1]));
    const bool skip = d->use_skip && get(b, d->skip_prob);
    mb->ref         = REF_NONE;
    mb->mv          = (Vp8Mv){0};
    if (d->key)
        mb->ymode = (u8)key_modes(d, mx, left, &uvmode, sub);
    else
        vp8_inter_modes(d, mb, mx, my, &uvmode, sub);
    const bool parts = mb->ymode == B_PRED || mb->ymode == SPLIT_MV;

    i16 coef[25 * 16];
    u32 has  = 0;
    bool any = false;
    if (!skip) {
        memset(coef, 0, sizeof coef);
        any = read_residue(d, t, &d->q[d->seg_on ? mb->seg : 0], !parts, anz, left->nz, coef, &has);
    } else {
        memset(anz, 0, 8);
        memset(left->nz, 0, 8);
        if (!parts)
            anz[8] = left->nz[8] = 0;
    }
    mb->level = filter_level(d, mb);
    mb->inner = parts || any;

    u8* y = d->now->y + (size_t)my * 16 * (size_t)d->ys + mx * 16;
    if (mb->ref)
        vp8_predict_inter(d, mb, mx, my);
    else if (mb->ymode != B_PRED)
        predict_block(y, d->ys, 16, mb->ymode, mx > 0, my > 0);
    if (mb->ymode == B_PRED)
        predict_subs(d, y, mx, my, sub, coef, has);
    else
        for (int i = 0; i < 16; i++)
            if (has >> i & 1)
                add_residue(coef + 16 * i, y + (i >> 2) * 4 * d->ys + (i & 3) * 4, d->ys);
    for (int i = 0; i < 8; i++) {
        u8* o = (i > 3 ? d->now->v : d->now->u) + (size_t)my * 8 * (size_t)d->uvs + mx * 8;
        if (!(i & 3) && !mb->ref)
            predict_block(o, d->uvs, 8, uvmode, mx > 0, my > 0);
        if (has >> (16 + i) & 1)
            add_residue(coef + 16 * (16 + i), o + (i >> 1 & 1) * 4 * d->uvs + (i & 1) * 4, d->uvs);
    }
}

/**
 * Clamp to the signed 8-bit range.
 * @param v (int)
 * @return (int)
 */
static inline int sc(int v) { return CLAMP(v, -128, 127); }

/**
 * Convert a pixel to signed.
 * @param v (int)
 * @return (int)
 */
static inline int s8(int v) { return v - 128; }

/**
 * Convert a signed value back to a pixel, clamped.
 * @param v (int)
 * @return (u8)
 */
static inline u8 u8s(int v) { return (u8)(sc(v) + 128); }

/**
 * Adjusts the two pixels at the edge; p points at the first pixel after it and s steps across it.
 * @param p (u8*)
 * @param s (int)
 * @param outer (bool)
 * @return (int)
 */
static inline int adjust(u8* p, int s, bool outer) {
    int p1 = s8(p[-2 * s]), p0 = s8(p[-s]), q0 = s8(p[0]), q1 = s8(p[s]);
    int a = sc((outer ? sc(p1 - q1) : 0) + 3 * (q0 - p0));
    int b = sc(a + 3) >> 3;
    a     = sc(a + 4) >> 3;
    p[0]  = u8s(q0 - a);
    p[-s] = u8s(p0 + b);
    return a;
}

/**
 * Tell whether the step across an edge is small enough to filter.
 * @param p (const u8*)
 * @param s (int)
 * @param e (int)
 * @return (bool)
 */
static inline bool edge_ok(const u8* p, int s, int e) {
    return abs(p[-s] - p[0]) * 2 + abs(p[-2 * s] - p[s]) / 2 <= e;
}

/**
 * Filter 16 pixels of an edge with the simple filter.
 * @param p (u8*)
 * @param across (int)
 * @param along (int)
 * @param e (int)
 * @return (void)
 */
static void simple_edge(u8* p, int across, int along, int e) {
    for (int k = 0; k < 16; k++, p += along)
        if (edge_ok(p, across, e))
            adjust(p, across, true);
}

typedef I16x8 Across[8];

/**
 * Turn eight rows of eight pixels into columns.
 * @param m (U8x8[8])
 * @return (void)
 */
static inline void turn(U8x8 m[8]) {
    U8x16 pairs[4];
    U16x8 fours[4];
    for (int i = 0; i < 4; i++)
        pairs[i] = __builtin_shufflevector(m[2 * i], m[2 * i + 1], 0, 8, 1, 9, 2, 10, 3, 11, 4, 12,
                                           5, 13, 6, 14, 7, 15);
    for (int i = 0; i < 2; i++) {
        const U16x8 a = (U16x8)pairs[2 * i], b = (U16x8)pairs[2 * i + 1];
        fours[i]     = __builtin_shufflevector(a, b, 0, 8, 1, 9, 2, 10, 3, 11);
        fours[i + 2] = __builtin_shufflevector(a, b, 4, 12, 5, 13, 6, 14, 7, 15);
    }
    for (int i = 0; i < 2; i++) {
        const U32x4 a = (U32x4)fours[2 * i], b = (U32x4)fours[2 * i + 1];
        const U32x4 lo = __builtin_shufflevector(a, b, 0, 4, 1, 5),
                    hi = __builtin_shufflevector(a, b, 2, 6, 3, 7);
        memcpy(m + 4 * i, &lo, 16);
        memcpy(m + 4 * i + 2, &hi, 16);
    }
}

/**
 * Read the pixels around eight places of an edge.
 * @param p (const u8*) the first pixel after the edge
 * @param s (int) the step across it
 * @param along (int) the step along it; one of the two is 1
 * @param v (Across)
 * @return (void)
 */
static inline void edge_load(const u8* p, int s, int along, Across v) {
    U8x8 m[8];
    for (int i = 0; i < 8; i++)
        memcpy(&m[i], s == 1 ? p + i * along - 4 : p + (i - 4) * s, 8);
    if (s == 1)
        turn(m);
    for (int i = 0; i < 8; i++)
        v[i] = __builtin_convertvector(m[i], I16x8);
}

/**
 * Write them back.
 * @param p (u8*)
 * @param s (int)
 * @param along (int)
 * @param v (const Across)
 * @return (void)
 */
static inline void edge_store(u8* p, int s, int along, const Across v) {
    U8x8 m[8];
    for (int i = 0; i < 8; i++)
        m[i] = __builtin_convertvector(v[i], U8x8);
    if (s == 1)
        turn(m);
    for (int i = 0; i < 8; i++)
        memcpy(s == 1 ? p + i * along - 4 : p + (i - 4) * s, &m[i], 8);
}

/**
 * Return the difference of two pixels without its sign.
 * @param a (I16x8)
 * @param b (I16x8)
 * @return (I16x8)
 */
static inline I16x8 differ(I16x8 a, I16x8 b) {
    const I16x8 d = a - b, sign = d >> 15;
    return (d ^ sign) - sign;
}

/**
 * Take each lane from a where the mask is set, else from b.
 * @param mask (I16x8)
 * @param a (I16x8)
 * @param b (I16x8)
 * @return (I16x8)
 */
static inline I16x8 pick(I16x8 mask, I16x8 a, I16x8 b) { return (a & mask) | (b & ~mask); }

/**
 * Clamp to the signed 8-bit range.
 * @param v (I16x8)
 * @return (I16x8)
 */
static inline I16x8 sc8(I16x8 v) {
    const I16x8 lo = (I16x8){0} - 128, hi = (I16x8){0} + 127;
    v = pick(v < lo, lo, v);
    return pick(v > hi, hi, v);
}

/**
 * Add to pixels where the mask is set, as signed values with a limit.
 * @param pixel (I16x8)
 * @param mask (I16x8)
 * @param add (I16x8)
 * @return (I16x8)
 */
static inline I16x8 moved(I16x8 pixel, I16x8 mask, I16x8 add) {
    return pick(mask, sc8(pixel - 128 + add) + 128, pixel);
}

/**
 * Filter eight pixels of an edge with the normal filter.
 * @param p (u8*) the first pixel after the edge
 * @param s (int) the step across it
 * @param along (int)
 * @param e (int) the largest step at the edge
 * @param in (int) and beside it
 * @param t (int) from here on the samples beside it vary much
 * @param whole (bool) an edge of a macroblock, not one inside it
 * @return (void)
 */
static void edge8(u8* p, int s, int along, int e, int in, int t, bool whole) {
    Across v;
    edge_load(p, s, along, v);
    I16x8 ok = differ(v[3], v[4]) * 2 + (differ(v[2], v[5]) >> 1) <= (i16)e;
    for (int i = 0; i < 7; i++)
        if (i != 3)
            ok &= differ(v[i], v[i + 1]) <= (i16)in;
    if (!simd_any((U8x16)ok))
        return;
    const I16x8 varies = (differ(v[2], v[3]) > (i16)t) | (differ(v[4], v[5]) > (i16)t);
    const I16x8 outer = sc8(v[2] - v[5]), step = 3 * (v[4] - v[3]);
    const I16x8 near = ok & (whole ? varies : ok);
    const I16x8 a = sc8((whole ? outer : outer & varies) + step), b = sc8(a + 3) >> 3,
                c   = sc8(a + 4) >> 3;
    const I16x8 far = ok & ~varies;
    v[4]            = moved(v[4], near, -c);
    v[3]            = moved(v[3], near, b);
    if (whole)
        for (int i = 0; i < 3; i++) {
            const I16x8 w = ((i16)(27 - 9 * i) * a + 63) >> 7;
            v[4 + i]      = moved(v[4 + i], far, -w);
            v[3 - i]      = moved(v[3 - i], far, w);
        }
    else {
        const I16x8 half = (c + 1) >> 1;
        v[5]             = moved(v[5], far, -half);
        v[2]             = moved(v[2], far, half);
    }
    edge_store(p, s, along, v);
}

/**
 * Filter n pixels, 8 or 16, of an edge of a macroblock.
 * @param p (u8*)
 * @param s (int)
 * @param along (int)
 * @param n (int)
 * @param e (int)
 * @param in (int)
 * @param t (int)
 * @return (void)
 */
static void mb_edge(u8* p, int s, int along, int n, int e, int in, int t) {
    for (int i = 0; i < n; i += 8)
        edge8(p + i * along, s, along, e, in, t, true);
}

/**
 * Filter n pixels, 8 or 16, of an edge inside a macroblock.
 * @param p (u8*)
 * @param s (int)
 * @param along (int)
 * @param n (int)
 * @param e (int)
 * @param in (int)
 * @param t (int)
 * @return (void)
 */
static void sub_edge(u8* p, int s, int along, int n, int e, int in, int t) {
    for (int i = 0; i < n; i += 8)
        edge8(p + i * along, s, along, e, in, t, false);
}

/**
 * Return from what difference on samples beside an edge count as varying.
 * @param key (bool)
 * @param level (int)
 * @return (int)
 */
static inline int hev_limit(bool key, int level) {
    if (key)
        return level >= 40 ? 2 : level >= 15;
    return level >= 40 ? 3 : level >= 20 ? 2 : level >= 15;
}

/**
 * Filter all edges of the first rows of macroblocks.
 * @param d (Vp8*)
 * @param rows (int)
 * @return (void)
 */
static void loop_filter(Vp8* d, int rows) {
    int ys = d->ys, cs = d->uvs;
    for (int my = 0; my < rows; my++)
        for (int mx = 0; mx < d->mbw; mx++) {
            const MbInfo* mb = &d->mb[my * (d->mbw + 1) + mx];
            int lv = mb->level, in = lv;
            if (!lv)
                continue;
            if (d->sharp)
                in = MIN(in >> (d->sharp > 4 ? 2 : 1), 9 - d->sharp);
            in    = MAX(in, 1);
            int t = hev_limit(d->key, lv), me = (lv + 2) * 2 + in, se = lv * 2 + in;
            u8* y = d->now->y + (size_t)my * 16 * (size_t)ys + mx * 16;
            if (d->simple) {
                if (mx)
                    simple_edge(y, 1, ys, me);
                if (mb->inner)
                    for (int i = 4; i < 16; i += 4)
                        simple_edge(y + i, 1, ys, se);
                if (my)
                    simple_edge(y, ys, 1, me);
                if (mb->inner)
                    for (int i = 4; i < 16; i += 4)
                        simple_edge(y + i * ys, ys, 1, se);
                continue;
            }
            u8* c[2] = {d->now->u + (size_t)my * 8 * (size_t)cs + mx * 8,
                        d->now->v + (size_t)my * 8 * (size_t)cs + mx * 8};
            if (mx) {
                mb_edge(y, 1, ys, 16, me, in, t);
                for (int k = 0; k < 2; k++)
                    mb_edge(c[k], 1, cs, 8, me, in, t);
            }
            if (mb->inner) {
                for (int i = 4; i < 16; i += 4)
                    sub_edge(y + i, 1, ys, 16, se, in, t);
                for (int k = 0; k < 2; k++)
                    sub_edge(c[k] + 4, 1, cs, 8, se, in, t);
            }
            if (my) {
                mb_edge(y, ys, 1, 16, me, in, t);
                for (int k = 0; k < 2; k++)
                    mb_edge(c[k], cs, 1, 8, me, in, t);
            }
            if (mb->inner) {
                for (int i = 4; i < 16; i += 4)
                    sub_edge(y + i * ys, ys, 1, 16, se, in, t);
                for (int k = 0; k < 2; k++)
                    sub_edge(c[k] + 4 * cs, cs, 1, 8, se, in, t);
            }
        }
}

/**
 * Drop 6 fraction bits and clamp to 0..255.
 * @param v (int)
 * @return (u8)
 */
static inline u8 clip6(int v) { return v < 0 ? 0 : v > 16383 ? 255 : (u8)(v >> 6); }

/**
 * Convert a limited-range BT.601 pixel to RGB.
 * @param y (int)
 * @param u (int)
 * @param v (int)
 * @return (u32)
 */
static inline u32 yuv(int y, int u, int v) {
    y = y * 19077 >> 8;
    return pack_rgb(clip6(y + (v * 26149 >> 8) - 14234),
                    clip6(y - (u * 6419 >> 8) - (v * 13320 >> 8) + 8708),
                    clip6(y + (u * 33050 >> 8) - 17685));
}

/**
 * Do the same for 16 pixels. The products and sums are those of yuv() in 16 bits: none exceeds
 * them, and what would be below 0 stays at 0.
 * @param o (u32*)
 * @param y (U8x16)
 * @param u (U8x16)
 * @param v (U8x16)
 * @return (void)
 */
static inline void yuv16(u32* o, U8x16 y, U8x16 u, U8x16 v) {
    const U8x16 zero = {0};
    U16x8 r[2], g[2], b[2];
    for (int i = 0; i < 2; i++) {
        const U16x8 yy = (i ? simd_wide_high(y) : simd_wide_low(y)) << 8,
                    uu = (i ? simd_wide_high(u) : simd_wide_low(u)) << 8,
                    vv = (i ? simd_wide_high(v) : simd_wide_low(v)) << 8,
                    l  = simd_mul_high(yy, 19077);
        r[i]           = simd_minus(l + simd_mul_high(vv, 26149), (U16x8)zero + 14234) >> 6;
        g[i] = simd_minus(l + 8708, simd_mul_high(uu, 6419) + simd_mul_high(vv, 13320)) >> 6;
        b[i] = simd_minus(l + simd_mul_high(uu, 33050), (U16x8)zero + 17685) >> 6;
    }
    simd_store_rgb(o, simd_narrow_most(r[0], r[1]), simd_narrow_most(g[0], g[1]),
                   simd_narrow_most(b[0], b[1]));
}

/**
 * Interpolate a row of chroma to the width of the picture: each pixel is nearest to one sample and
 * has a quarter of the next, across and down.
 * @param a (const u8* restrict) the nearer row
 * @param b (const u8* restrict)
 * @param cw (int) samples
 * @param o (u8* restrict) room for 2 * cw + 1
 * @return (void)
 */
static void chroma_row(const u8* restrict a, const u8* restrict b, int cw, u8* restrict o) {
    for (int c = 0; c + 1 < cw; c++) {
        const int p = 3 * a[c] + b[c], n = 3 * a[c + 1] + b[c + 1];
        o[2 * c + 1] = (u8)((3 * p + n + 8) >> 4);
        o[2 * c + 2] = (u8)((3 * n + p + 8) >> 4);
    }
    o[0]          = (u8)((3 * a[0] + b[0] + 2) >> 2);
    o[2 * cw - 1] = (u8)((3 * a[cw - 1] + b[cw - 1] + 2) >> 2);
}

/**
 * Convert the first pixel rows to RGB with interpolated chroma.
 * @param d (const Vp8*)
 * @param s (Surface*)
 * @param rows (int)
 * @return (void)
 */
static void output(const Vp8* d, Surface* s, int rows) {
    int cw = (d->w + 1) / 2, ch = (d->h + 1) / 2;
    u8 *u = xmalloc(4 * (size_t)cw), *v = u + 2 * cw;
    for (int y = 0; y < rows; y++) {
        int c0 = y >> 1, c1 = CLAMP(y & 1 ? c0 + 1 : c0 - 1, 0, ch - 1);
        const u8* yy = d->now->y + (size_t)y * (size_t)d->ys;
        const u8 *ua = d->now->u + (size_t)c0 * (size_t)d->uvs,
                 *ub = d->now->u + (size_t)c1 * (size_t)d->uvs;
        const u8 *va = d->now->v + (size_t)c0 * (size_t)d->uvs,
                 *vb = d->now->v + (size_t)c1 * (size_t)d->uvs;
        u32* o       = s->px + (size_t)y * (size_t)s->stride;
        chroma_row(ua, ub, cw, u);
        chroma_row(va, vb, cw, v);
        int x = 0;
        for (; x + 16 <= d->w; x += 16)
            yuv16(o + x, simd_load(yy + x), simd_load(u + x), simd_load(v + x));
        for (; x < d->w; x++)
            o[x] = yuv(yy[x], u[x], v[x]);
    }
    free(u);
}

/**
 * Give a reference to a frame back; NULL is allowed.
 * @param f (Vp8Frame*)
 * @return (void)
 */
static void frame_unref(Vp8Frame* f) {
    if (f && !--f->refs)
        free(f);
}

/**
 * Make a frame of the size of the video, with the borders that prediction looks at.
 * @param d (const Vp8*)
 * @return (Vp8Frame*)
 */
static Vp8Frame* frame_new(const Vp8* d) {
    const size_t ysz = (size_t)d->ys * ((size_t)d->mbh * 16 + 1),
                 csz = (size_t)d->uvs * ((size_t)d->mbh * 8 + 1);
    Vp8Frame* f      = xmalloc(sizeof *f + ysz + 2 * csz);
    f->refs          = 1;
    f->y             = f->planes + d->ys + 16;
    f->u             = f->planes + ysz + d->uvs + 1;
    f->v             = f->u + csz;
    memset(f->y - d->ys - 1, 127, (size_t)d->mbw * 16 + 1 + 4);
    memset(f->u - d->uvs - 1, 127, (size_t)d->mbw * 8 + 1);
    memset(f->v - d->uvs - 1, 127, (size_t)d->mbw * 8 + 1);
    for (int i = 0; i < d->mbh * 16; i++)
        f->y[(ptrdiff_t)i * d->ys - 1] = 129;
    for (int i = 0; i < d->mbh * 8; i++)
        f->u[(ptrdiff_t)i * d->uvs - 1] = f->v[(ptrdiff_t)i * d->uvs - 1] = 129;
    return f;
}

/**
 * Free what depends on the size of the pictures.
 * @param d (Vp8*)
 * @return (void)
 */
static void drop_size(Vp8* d) {
    for (int i = 0; i < REF_COUNT; i++) {
        frame_unref(d->ref[i]);
        d->ref[i] = NULL;
    }
    frame_unref(d->now);
    d->now = NULL;
    free(d->mbs);
    free(d->above_modes);
    free(d->above_nz);
    d->mbs         = NULL;
    d->above_modes = d->above_nz = NULL;
}

/**
 * Take over the size that a key frame has; false when it is none, or too large.
 * @param d (Vp8*)
 * @param p (const u8*)
 * @param n (size_t)
 * @return (bool)
 */
static bool take_size(Vp8* d, const u8* p, size_t n) {
    int w, h;
    if (!vp8_size(p, n, &w, &h) || !image_plausible((u64)w, (u64)h, n))
        return false;
    if (d->mbs && w == d->w && h == d->h)
        return true;
    drop_size(d);
    d->w           = w;
    d->h           = h;
    d->mbw         = (w + 15) >> 4;
    d->mbh         = (h + 15) >> 4;
    d->ys          = d->mbw * 16 + 1 + 15 + 16;
    d->uvs         = d->mbw * 8 + 1 + 15;
    d->mbs         = xcalloc((size_t)(d->mbw + 1) * (size_t)(d->mbh + 1), sizeof *d->mbs);
    d->mb          = d->mbs + d->mbw + 2;
    d->above_modes = xmalloc((size_t)d->mbw * 4);
    d->above_nz    = xmalloc((size_t)d->mbw * 9);
    return true;
}

/**
 * Decode the macroblocks of a picture whose header is read, and filter them.
 * @param d (Vp8*)
 * @return (int) rows of macroblocks before damage
 */
static int decode_rows(Vp8* d) {
    int rows = 0;
    memset(d->above_modes, 0, (size_t)d->mbw * 4);
    memset(d->above_nz, 0, (size_t)d->mbw * 9);
    for (; rows < d->mbh; rows++) {
        Left left = {0};
        for (int mx = 0; mx < d->mbw; mx++)
            macroblock(d, mx, rows, &left);
        if (bool_over(&d->hdr) || bool_over(&d->part[rows & (d->nparts - 1)]))
            break;
    }
    if (rows && d->level)
        loop_filter(d, rows);
    return rows;
}

/**
 * Decode a VP8 key frame to an opaque surface; rows before damage are kept, else NULL.
 * @param p (const u8*)
 * @param n (size_t)
 * @return (Surface*)
 */
Surface* vp8_decode(const u8* p, size_t n) {
    Vp8* d     = xcalloc(1, sizeof *d);
    Surface* s = NULL;
    d->key     = true;
    if (take_size(d, p, n) && read_header(d, p, n)) {
        d->now         = frame_new(d);
        const int rows = decode_rows(d);
        s              = rows ? surface_new(d->w, d->h) : NULL;
        if (s)
            output(d, s, MIN(rows * 16, d->h));
    }
    drop_size(d);
    free(d);
    return s;
}

/**
 * Make a decoder for a video.
 * @return (Vp8*)
 */
Vp8* vp8_new(void) { return xcalloc(1, sizeof(Vp8)); }

/**
 * Free a decoder; NULL is allowed.
 * @param d (Vp8*)
 * @return (void)
 */
void vp8_free(Vp8* d) {
    if (!d)
        return;
    drop_size(d);
    free(d);
}

/**
 * Let a reference point at another frame.
 * @param d (Vp8*)
 * @param which (int)
 * @param f (Vp8Frame*)
 * @return (void)
 */
static void point(Vp8* d, int which, Vp8Frame* f) {
    f->refs++;
    frame_unref(d->ref[which]);
    d->ref[which] = f;
}

/**
 * Keep the picture that is decoded for the ones after it, as its header says.
 * @param d (Vp8*)
 * @return (void)
 */
static void renew(Vp8* d) {
    if (d->copy[REF_ALT])
        point(d, REF_ALT, d->ref[d->copy[REF_ALT] == 1 ? REF_LAST : REF_GOLDEN]);
    if (d->copy[REF_GOLDEN])
        point(d, REF_GOLDEN, d->ref[d->copy[REF_GOLDEN] == 1 ? REF_LAST : REF_ALT]);
    for (int i = REF_LAST; i < REF_COUNT; i++)
        if (d->renew[i])
            point(d, i, d->now);
}

/**
 * Decode the next picture of a video; false when it is damaged, or a key frame has to come first.
 * @param d (Vp8*)
 * @param p (const u8*)
 * @param n (size_t)
 * @param out (Surface**) gets the picture when it is one to show; NULL: it is not wanted
 * @return (bool)
 */
bool vp8_next(Vp8* d, const u8* p, size_t n, Surface** out) {
    if (out)
        *out = NULL;
    if (n < 3)
        return false;
    d->key = !(p[0] & 1);
    if (d->key ? !take_size(d, p, n) : !d->ref[REF_LAST])
        return false;
    if (!read_header(d, p, n))
        return false;
    frame_unref(d->now);
    d->now        = frame_new(d);
    const bool ok = decode_rows(d) == d->mbh;
    if (ok)
        renew(d);
    if (ok && out && d->show && (*out = surface_new(d->w, d->h)))
        output(d, *out, d->h);
    return ok;
}
