#include "av1.h"

enum { LANES = 8 };

typedef i32 Lanes __attribute__((vector_size(4 * LANES)));
typedef u32 Wrap __attribute__((vector_size(4 * LANES)));

/**
 * Take from a where the mask is set, else from b.
 * @param mask (Lanes)
 * @param a (Lanes)
 * @param b (Lanes)
 * @return (Lanes)
 */
static inline Lanes pick(Lanes mask, Lanes a, Lanes b) { return (a & mask) | (b & ~mask); }

/**
 * Limit all lanes.
 * @param v (Lanes)
 * @param low (i32)
 * @param high (i32)
 * @return (Lanes)
 */
static inline Lanes limit(Lanes v, i32 low, i32 high) {
    const Lanes lo = low - (Lanes){0}, hi = high - (Lanes){0};
    v = pick(v < lo, lo, v);
    return pick(v > hi, hi, v);
}

/**
 * Add two vectors.
 * @param a (Lanes)
 * @param b (Lanes)
 * @return (Lanes)
 */
static inline Lanes add(Lanes a, Lanes b) { return (Lanes)((Wrap)a + (Wrap)b); }

/**
 * Subtract two vectors.
 * @param a (Lanes)
 * @param b (Lanes)
 * @return (Lanes)
 */
static inline Lanes sub(Lanes a, Lanes b) { return (Lanes)((Wrap)a - (Wrap)b); }

/**
 * Return (a * x + b * y) / 4096, rounded.
 * @param a (Lanes)
 * @param x (i32)
 * @param b (Lanes)
 * @param y (i32)
 * @return (Lanes)
 */
static inline Lanes blend(Lanes a, i32 x, Lanes b, i32 y) {
    return (Lanes)((Wrap)a * (u32)x + (Wrap)b * (u32)y + 2048u) >> 12;
}

/**
 * Return 4096 * cos(angle * pi / 128).
 * @param angle (int)
 * @return (i32)
 */
static inline i32 cos128(int angle) {
    static const i16 table[65] = {4096, 4095, 4091, 4085, 4076, 4065, 4052, 4036, 4017, 3996, 3973,
                                  3948, 3920, 3889, 3857, 3822, 3784, 3745, 3703, 3659, 3612, 3564,
                                  3513, 3461, 3406, 3349, 3290, 3229, 3166, 3102, 3035, 2967, 2896,
                                  2824, 2751, 2675, 2598, 2520, 2440, 2359, 2276, 2191, 2106, 2019,
                                  1931, 1842, 1751, 1660, 1567, 1474, 1380, 1285, 1189, 1092, 995,
                                  897,  799,  700,  601,  501,  401,  301,  201,  101,  0};
    angle &= 255;
    return angle <= 64    ? table[angle]
           : angle <= 128 ? -table[128 - angle]
           : angle <= 192 ? -table[angle - 128]
                          : table[256 - angle];
}

/**
 * Turn two values, the function B of the specification.
 * @param t (Lanes*)
 * @param a (int)
 * @param b (int)
 * @param angle (int)
 * @param flip (bool)
 * @return (void)
 */
static inline void turn(Lanes* t, int a, int b, int angle, bool flip) {
    const i32 c = cos128(angle), s = cos128(angle - 64);
    const Lanes x = blend(t[a], c, t[b], -s), y = blend(t[a], s, t[b], c);
    t[a] = flip ? y : x;
    t[b] = flip ? x : y;
}

/**
 * Replace two values by their sum and difference, the function H.
 * @param t (Lanes*)
 * @param a (int)
 * @param b (int)
 * @param flip (bool)
 * @param max (i32)
 * @return (void)
 */
static inline void cross(Lanes* t, int a, int b, bool flip, i32 max) {
    if (flip) {
        const int c = a;
        a           = b;
        b           = c;
    }
    const Lanes x = t[a], y = t[b];
    t[a] = limit(add(x, y), -max - 1, max);
    t[b] = limit(sub(x, y), -max - 1, max);
}

/**
 * Reverse the lowest n bits of x.
 * @param n (int)
 * @param x (int)
 * @return (int)
 */
static inline int reverse_bits(int n, int x) {
    int r = 0;
    for (int i = 0; i < n; i++)
        r |= (x >> i & 1) << (n - 1 - i);
    return r;
}

/**
 * Do the steps of the cosine transform that only the one of 64 has, before number `from`.
 * @param t (Lanes*)
 * @param step (int)
 * @param max (i32)
 * @return (void)
 */
static inline void cosine64(Lanes* t, int step, i32 max) {
    switch (step) {
    case 0:
        for (int i = 0; i < 16; i++)
            turn(t, 32 + i, 63 - i, 63 - 4 * reverse_bits(4, i), false);
        break;
    case 1:
        for (int i = 0; i < 16; i++)
            cross(t, 32 + i * 2, 33 + i * 2, i & 1, max);
        break;
    case 2:
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 2; j++)
                turn(t, 62 - i * 4 - j, 33 + i * 4 + j, 60 - 16 * reverse_bits(2, i) + 64 * j,
                     true);
        break;
    case 3:
        for (int i = 0; i < 8; i++)
            for (int j = 0; j < 2; j++)
                cross(t, 32 + i * 4 + j, 35 + i * 4 - j, i & 1, max);
        break;
    case 4:
        for (int i = 0; i < 2; i++)
            for (int j = 0; j < 4; j++)
                turn(t, 61 - i * 8 - j, 34 + i * 8 + j, 56 - i * 32 + (j >> 1) * 64, true);
        break;
    case 5:
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++)
                cross(t, 32 + 8 * i + j, 39 + 8 * i - j, i & 1, max);
        break;
    case 6:
        for (int i = 0; i < 8; i++)
            turn(t, 59 - i, 36 + i, i < 4 ? 48 : 112, true);
        break;
    case 7:
        for (int i = 0; i < 8; i++) {
            cross(t, 32 + i, 47 - i, false, max);
            cross(t, 48 + i, 63 - i, true, max);
        }
        break;
    default:
        for (int i = 0; i < 8; i++)
            turn(t, 55 - i, 40 + i, 32, true);
    }
}

/**
 * Do the steps of the cosine transform that those of 32 and 64 have.
 * @param t (Lanes*)
 * @param step (int)
 * @param max (i32)
 * @return (void)
 */
static inline void cosine32(Lanes* t, int step, i32 max) {
    switch (step) {
    case 0:
        for (int i = 0; i < 8; i++)
            turn(t, 16 + i, 31 - i, 6 + (reverse_bits(3, 7 - i) << 3), false);
        break;
    case 1:
        for (int i = 0; i < 8; i++)
            cross(t, 16 + 2 * i, 17 + 2 * i, i & 1, max);
        break;
    case 2:
        for (int i = 0; i < 2; i++)
            for (int j = 0; j < 2; j++)
                turn(t, 30 - 4 * i - j, 17 + 4 * i + j, 24 + (j << 6) + ((1 - i) << 5), true);
        break;
    case 3:
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 2; j++)
                cross(t, 16 + 4 * i + j, 19 + 4 * i - j, i & 1, max);
        break;
    case 4:
        for (int i = 0; i < 4; i++)
            turn(t, 29 - i, 18 + i, 48 + (i >> 1) * 64, true);
        break;
    case 5:
        for (int i = 0; i < 2; i++)
            for (int j = 0; j < 4; j++)
                cross(t, 16 + i * 8 + j, 23 + i * 8 - j, i, max);
        break;
    default:
        for (int i = 0; i < 4; i++)
            turn(t, 27 - i, 20 + i, 32, true);
    }
}

/**
 * Do the steps of the cosine transform that those from 16 on have.
 * @param t (Lanes*)
 * @param step (int)
 * @param max (i32)
 * @return (void)
 */
static inline void cosine16(Lanes* t, int step, i32 max) {
    switch (step) {
    case 0:
        for (int i = 0; i < 4; i++)
            turn(t, 8 + i, 15 - i, 12 + (reverse_bits(2, 3 - i) << 4), false);
        break;
    case 1:
        for (int i = 0; i < 4; i++)
            cross(t, 8 + 2 * i, 9 + 2 * i, i & 1, max);
        break;
    case 2:
        for (int i = 0; i < 2; i++)
            turn(t, 14 - i, 9 + i, 48 + 64 * i, true);
        break;
    case 3:
        for (int i = 0; i < 2; i++)
            for (int j = 0; j < 2; j++)
                cross(t, 8 + 4 * i + j, 11 + 4 * i - j, i, max);
        break;
    default:
        for (int i = 0; i < 2; i++)
            turn(t, 13 - i, 10 + i, 32, true);
    }
}

/**
 * Do a step in each of the parts that longer transforms add; they lie behind each other.
 * @param t (Lanes*)
 * @param n (int) log2 of the length
 * @param step (int) of the part for 16 values; that for 32 is one ahead, that for 64 two
 * @param max (i32)
 * @return (void)
 */
static inline void longer(Lanes* t, int n, int step, i32 max) {
    if (n >= 4 && step >= 0 && step < 5)
        cosine16(t, step, max);
    if (n >= 5 && step >= -1 && step < 6)
        cosine32(t, step + 1, max);
    if (n == 6 && step < 7)
        cosine64(t, step + 2, max);
}

/**
 * Join the first half of 2 * half values with the second, which is in reverse.
 * @param t (Lanes*)
 * @param half (int)
 * @param max (i32)
 * @return (void)
 */
static inline void join(Lanes* t, int half, i32 max) {
    for (int i = 0; i < half; i++)
        cross(t, i, 2 * half - 1 - i, false, max);
}

/**
 * Do the inverse cosine transform of 1 << n values (section 7.13.2.3).
 * @param t (Lanes*)
 * @param n (int)
 * @param max (i32)
 * @return (void)
 */
static inline void cosine(Lanes* t, int n, i32 max) {
    Lanes in[64];
    memcpy(in, t, sizeof(Lanes) << n);
    for (int i = 0; i < 1 << n; i++)
        t[i] = in[reverse_bits(n, i)];
    for (int step = -2; step <= 0; step++)
        longer(t, n, step, max);
    if (n >= 3) {
        turn(t, 4, 7, 56, false);
        turn(t, 5, 6, 24, false);
    }
    longer(t, n, 1, max);
    turn(t, 0, 1, 32, true);
    turn(t, 2, 3, 48, false);
    if (n >= 3) {
        cross(t, 4, 5, false, max);
        cross(t, 6, 7, true, max);
    }
    longer(t, n, 2, max);
    join(t, 2, max);
    if (n >= 3)
        turn(t, 6, 5, 32, true);
    longer(t, n, 3, max);
    for (int log = 3; log <= n; log++) {
        join(t, 1 << (log - 1), max);
        longer(t, n, log + 1, max);
    }
}

/**
 * Do the inverse sine transform of 4 values.
 * @param t (Lanes*)
 * @return (void)
 */
static void sine4(Lanes* t) {
    const Wrap a = (Wrap)t[0], b = (Wrap)t[1], c = (Wrap)t[2], d = (Wrap)t[3];
    const Wrap s0 = a * 1321u + c * 3803u + d * 2482u, s1 = a * 2482u - c * 1321u - d * 3803u;
    const Wrap s3 = b * 3344u, s2 = (a - c + d) * 3344u;
    t[0] = (Lanes)(s0 + s3 + 2048u) >> 12;
    t[1] = (Lanes)(s1 + s3 + 2048u) >> 12;
    t[2] = (Lanes)(s2 + 2048u) >> 12;
    t[3] = (Lanes)(s0 + s1 - s3 + 2048u) >> 12;
}

/**
 * Bring the values of a sine transform of 1 << n into the order it starts with.
 * @param t (Lanes*)
 * @param n (int)
 * @return (void)
 */
static void sine_in(Lanes* t, int n) {
    Lanes in[16];
    const int size = 1 << n;
    memcpy(in, t, sizeof(Lanes) << n);
    for (int i = 0; i < size; i++)
        t[i] = in[i & 1 ? i - 1 : size - i - 1];
}

/**
 * Bring the values of a sine transform of 1 << n into the order it ends with.
 * @param t (Lanes*)
 * @param n (int)
 * @return (void)
 */
static void sine_out(Lanes* t, int n) {
    Lanes in[16];
    memcpy(in, t, sizeof(Lanes) << n);
    for (int i = 0; i < 1 << n; i++) {
        const int a = i >> 3 & 1, b = (i >> 2 & 1) ^ a, c = (i >> 1 & 1) ^ (i >> 2 & 1),
                  d   = (i & 1) ^ (i >> 1 & 1);
        const Lanes v = in[(d << 3 | c << 2 | b << 1 | a) >> (4 - n)];
        t[i]          = i & 1 ? sub((Lanes){0}, v) : v;
    }
}

/**
 * Do the inverse sine transform of 8 values.
 * @param t (Lanes*)
 * @param max (i32)
 * @return (void)
 */
static void sine8(Lanes* t, i32 max) {
    sine_in(t, 3);
    for (int i = 0; i < 4; i++)
        turn(t, 2 * i, 2 * i + 1, 60 - 16 * i, true);
    for (int i = 0; i < 4; i++)
        cross(t, i, 4 + i, false, max);
    turn(t, 4, 5, 48, true);
    turn(t, 7, 6, 16, true);
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < 2; j++)
            cross(t, 4 * j + i, 2 + 4 * j + i, false, max);
    turn(t, 2, 3, 32, true);
    turn(t, 6, 7, 32, true);
    sine_out(t, 3);
}

/**
 * Do the inverse sine transform of 16 values.
 * @param t (Lanes*)
 * @param max (i32)
 * @return (void)
 */
static void sine16(Lanes* t, i32 max) {
    sine_in(t, 4);
    for (int i = 0; i < 8; i++)
        turn(t, 2 * i, 2 * i + 1, 62 - 8 * i, true);
    for (int i = 0; i < 8; i++)
        cross(t, i, 8 + i, false, max);
    for (int i = 0; i < 2; i++) {
        turn(t, 8 + 2 * i, 9 + 2 * i, 56 - 32 * i, true);
        turn(t, 13 + 2 * i, 12 + 2 * i, 8 + 32 * i, true);
    }
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 2; j++)
            cross(t, 8 * j + i, 4 + 8 * j + i, false, max);
    for (int j = 0; j < 2; j++) {
        turn(t, 4 + 8 * j, 5 + 8 * j, 48, true);
        turn(t, 7 + 8 * j, 6 + 8 * j, 16, true);
    }
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < 4; j++)
            cross(t, 4 * j + i, 2 + 4 * j + i, false, max);
    for (int i = 0; i < 4; i++)
        turn(t, 2 + 4 * i, 3 + 4 * i, 32, true);
    sine_out(t, 4);
}

/**
 * Scale 1 << n values as the transform would that does nothing.
 * @param t (Lanes*)
 * @param n (int)
 * @return (void)
 */
static void identity(Lanes* t, int n) {
    for (int i = 0; i < 1 << n; i++) {
        const Wrap v = (Wrap)t[i];
        t[i]         = n == 2   ? add(t[i], (Lanes)(v * 1697u + 2048u) >> 12)
                       : n == 3 ? (Lanes)(v * 2u)
                       : n == 4 ? add((Lanes)(v * 2u), (Lanes)(v * 1697u + 1024u) >> 11)
                                : (Lanes)(v * 4u);
    }
}

/**
 * Do the transform without loss of 4 values.
 * @param t (Lanes*)
 * @param shift (int)
 * @return (void)
 */
static void walsh(Lanes* t, int shift) {
    Lanes a = t[0] >> shift, c = t[1] >> shift, d = t[2] >> shift, b = t[3] >> shift;
    a             = add(a, c);
    d             = sub(d, b);
    const Lanes e = sub(a, d) >> 1;
    b             = sub(e, b);
    c             = sub(e, c);
    t[0]          = sub(a, b);
    t[1]          = b;
    t[2]          = c;
    t[3]          = add(d, c);
}

typedef enum { KIND_COS, KIND_SIN, KIND_ID } Kind;

/**
 * Do one direction of a transform of 1 << n values.
 * @param t (Lanes*)
 * @param kind (Kind)
 * @param n (int)
 * @param max (i32)
 * @return (void)
 */
static void one_way(Lanes* t, Kind kind, int n, i32 max) {
    if (kind == KIND_ID)
        identity(t, n);
    else if (kind == KIND_SIN)
        n == 2 ? sine4(t) : n == 3 ? sine8(t, max) : sine16(t, max);
    else
        switch (n) {
        case 2:
            cosine(t, 2, max);
            break;
        case 3:
            cosine(t, 3, max);
            break;
        case 4:
            cosine(t, 4, max);
            break;
        case 5:
            cosine(t, 5, max);
            break;
        default:
            cosine(t, 6, max);
        }
}

/**
 * Do the rows; mid gets them in columns of vectors, eight columns in each.
 * @param t (Av1Tile*)
 * @param kind (Kind)
 * @param tx (int)
 * @param mid (Lanes[64][8])
 * @param shift (int)
 * @return (void)
 */
static void do_rows(Av1Tile* t, Kind kind, int tx, Lanes mid[64][8], int shift) {
    const int w_log2 = av1_tw_log2[tx], h_log2 = av1_th_log2[tx], w = 1 << w_log2;
    const i32 max     = (1 << (t->f->depth + 7)) - 1,
              col_max = (1 << (MAX(t->f->depth + 6, 16) - 1)) - 1;
    const bool half   = abs(w_log2 - h_log2) == 1;
    for (int y = 0; y < t->coef_rows; y += LANES) {
        Lanes v[64];
        for (int x = 0; x < w; x++) {
            v[x] = (Lanes){0};
            if (x >= t->coef_cols)
                continue;
            for (int i = 0; i < LANES && y + i < 32; i++)
                v[x][i] = t->coef[(y + i) * 32 + x];
        }
        for (int x = 0; half && x < t->coef_cols; x++)
            v[x] = (Lanes)((Wrap)v[x] * 2896u + 2048u) >> 12;
        if (t->lossless)
            walsh(v, 2);
        else
            one_way(v, kind, w_log2, max);
        for (int x = 0; x < w; x++) {
            v[x] = limit(shift ? add(v[x], (1 << (shift - 1)) - (Lanes){0}) >> shift : v[x],
                         -col_max - 1, col_max);
            for (int i = 0; i < LANES && y + i < 1 << h_log2; i++)
                mid[y + i][x >> 3][x & 7] = v[x][i];
        }
    }
}

/**
 * Undo the transform of a block and add the outcome to its prediction.
 * @param t (Av1Tile*)
 * @param plane (int)
 * @param dst (u16*)
 * @param stride (ptrdiff_t)
 * @param tx (int)
 * @param type (int)
 * @param eob (int)
 * @return (void)
 */
void av1_transform(Av1Tile* t, int plane, u16* dst, ptrdiff_t stride, int tx, int type, int eob) {
    static const u8 rows[16] = {KIND_COS, KIND_COS, KIND_SIN, KIND_SIN, KIND_COS, KIND_SIN,
                                KIND_SIN, KIND_SIN, KIND_SIN, KIND_ID,  KIND_ID,  KIND_COS,
                                KIND_ID,  KIND_SIN, KIND_ID,  KIND_SIN};
    static const u8 cols[16] = {KIND_COS, KIND_SIN, KIND_COS, KIND_SIN, KIND_SIN, KIND_COS,
                                KIND_SIN, KIND_SIN, KIND_SIN, KIND_ID,  KIND_COS, KIND_ID,
                                KIND_SIN, KIND_ID,  KIND_SIN, KIND_ID};
    static const u8 row_shift[TX_SIZES] = {0, 1, 2, 2, 2, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2};
    const u32 flip_up =
        1u << FLIPADST_DCT | 1u << FLIPADST_ADST | 1u << V_FLIPADST | 1u << FLIPADST_FLIPADST;
    const u32 flip_left =
        1u << DCT_FLIPADST | 1u << ADST_FLIPADST | 1u << H_FLIPADST | 1u << FLIPADST_FLIPADST;
    const int w = TXW(tx), h = TXH(tx), depth = t->f->depth, top = (1 << depth) - 1;
    const i32 max = (1 << (MAX(depth + 6, 16) - 1)) - 1;
    const bool up = flip_up >> type & 1, left = flip_left >> type & 1;
    Lanes mid[64][8];
    do_rows(t, rows[type], tx, mid, t->lossless ? 0 : row_shift[tx]);
    const int filled = MIN((t->coef_rows + 7) & ~7, h);
    for (int x = 0; x < w; x += LANES) {
        Lanes v[64];
        for (int y = 0; y < h; y++)
            v[y] = y < filled ? mid[y][x >> 3] : (Lanes){0};
        if (t->lossless)
            walsh(v, 0);
        else
            one_way(v, cols[type], av1_th_log2[tx], max);
        for (int y = 0; y < h; y++) {
            const Lanes r = t->lossless ? v[y] : add(v[y], 8 - (Lanes){0}) >> 4;
            u16* o        = dst + (up ? h - 1 - y : y) * stride;
            for (int i = 0; i < MIN(LANES, w); i++) {
                u16* p = o + (left ? w - 1 - x - i : x + i);
                *p     = clip_sample(*p + r[i], top);
            }
        }
    }
    for (int y = 0; y < t->coef_rows; y++)
        memset(t->coef + y * 32, 0, (size_t)t->coef_cols * sizeof *t->coef);
}
