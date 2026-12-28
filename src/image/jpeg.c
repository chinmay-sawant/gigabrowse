#include "imgutil.h"
#include "simd.h"

static const u8 zigzag[64 + 16] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
                                   12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                                   35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
                                   58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
                                   63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63};

enum { LOOK = 9 };

typedef struct HuffTab {
    u16 fast[1 << LOOK];
    i32 maxcode[18], delta[17];
    u8 vals[256];
    bool set;
} HuffTab;

typedef struct Comp {
    int id, h, v, tq;
    int cw, ch;
    int bw, bh;
    int stride;
    u8* plane;
    i16* coef;
    int td, ta, pred;
} Comp;

typedef struct Jpeg {
    const u8 *p, *end;
    u64 b;
    int n, fake;
    int w, h, ncomp, hmax, vmax, mcuw, mcuh;
    bool have_frame, progressive, jfif, adobe, truncated;
    int adobe_tf, restart, orient;
    u16 quant[4][64];
    HuffTab dc[4], ac[4];
    Comp c[4];
    int eobrun, rows_ok;
    u64 work, work_max;
    Buf icc;
    int icc_next;
} Jpeg;

/**
 * Refill the bit buffer to at least 32 bits; zero bits stand in at a marker or the end.
 * @param j (Jpeg*)
 * @return (void)
 */
static void fill(Jpeg* j) {
    u32 v;
    if (j->end - j->p >= 4 && (memcpy(&v, j->p, 4), v = __builtin_bswap32(v),
                               !((v & ~(v + 0x01010101u)) & 0x80808080u))) {
        j->b = j->b << 32 | v;
        j->n += 32;
        j->p += 4;
        return;
    }
    while (j->n <= 48) {
        u32 c = 0;
        if (j->p < j->end) {
            c = *j->p;
            if (c == 0xFF) {
                const u8* q = j->p + 1;
                while (q < j->end && *q == 0xFF)
                    q++;
                if (q < j->end && *q == 0)
                    j->p = q + 1;
                else {
                    c = 0;
                    j->fake += 8;
                }
            } else
                j->p++;
        } else
            j->fake += 8;
        j->b = j->b << 8 | c;
        j->n += 8;
    }
}

/**
 * Make sure that 32 bits are buffered.
 * @param j (Jpeg*)
 * @return (void)
 */
static inline void need(Jpeg* j) {
    if (j->n < 32)
        fill(j);
}

/**
 * Consume n buffered bits.
 * @param j (Jpeg*)
 * @param n (int)
 * @return (u32)
 */
static inline u32 take(Jpeg* j, int n) {
    j->n -= n;
    return (u32)(j->b >> j->n) & ((1u << n) - 1);
}

/**
 * Tell whether bits that are not in the file were consumed.
 * @param j (const Jpeg*)
 * @return (bool)
 */
static inline bool ran_out(const Jpeg* j) { return j->fake > j->n; }

/**
 * Empty the bit buffer.
 * @param j (Jpeg*)
 * @return (void)
 */
static void reset_bits(Jpeg* j) {
    j->b = 0;
    j->n = j->fake = 0;
}

/**
 * Read an s-bit magnitude and return the signed value (T.81 EXTEND).
 * @param j (Jpeg*)
 * @param s (int)
 * @return (int)
 */
static inline int extend(Jpeg* j, int s) {
    if (!s)
        return 0;
    int v = (int)take(j, s);
    return v < 1 << (s - 1) ? v - (1 << s) + 1 : v;
}

/**
 * Decode one Huffman symbol; 0 for a code that does not exist.
 * @param j (Jpeg*)
 * @param t (const HuffTab*)
 * @return (int)
 */
static inline int huff(Jpeg* j, const HuffTab* t) {
    need(j);
    int e = t->fast[j->b >> (j->n - LOOK) & ((1 << LOOK) - 1)];
    if (LIKELY(e)) {
        j->n -= e >> 8;
        return e & 255;
    }
    i32 code = (i32)(j->b >> (j->n - 16) & 0xFFFF);
    int l    = LOOK + 1;
    while (l <= 16 && code >> (16 - l) > t->maxcode[l])
        l++;
    if (l > 16) {
        j->n -= 16;
        return 0;
    }
    j->n -= l;
    return t->vals[((code >> (16 - l)) + t->delta[l]) & 255];
}

/**
 * Build the decoding table; false when the counts do not form a prefix code.
 * @param t (HuffTab*)
 * @param counts (const u8[16])
 * @param vals (const u8*)
 * @param nvals (int)
 * @return (bool)
 */
static bool build_huff(HuffTab* t, const u8 counts[16], const u8* vals, int nvals) {
    memset(t, 0, sizeof *t);
    memcpy(t->vals, vals, (size_t)nvals);
    int code = 0, k = 0;
    for (int l = 1; l <= 16; l++) {
        t->delta[l] = k - code;
        for (int i = 0; i < counts[l - 1]; i++, k++, code++) {
            if (code >= 1 << l)
                return false;
            if (l <= LOOK)
                for (int x = 0; x < 1 << (LOOK - l); x++)
                    t->fast[code << (LOOK - l) | x] = (u16)(l << 8 | vals[k]);
        }
        t->maxcode[l] = counts[l - 1] ? code - 1 : -1;
        code <<= 1;
    }
    return t->set = true;
}

#define FIX(x) ((u32)(i32)((x) * 8192 + ((x) < 0 ? -0.5 : 0.5)))

/**
 * Run the one-dimensional inverse DCT over all eight columns.
 * @param v (u32[8][8])
 * @param shift (int)
 * @return (void)
 */
static inline void idct_pass(u32 v[8][8], int shift) {
    u32 round = 1u << (shift - 1);
    for (int i = 0; i < 8; i++) {
        u32 z  = (v[2][i] + v[6][i]) * FIX(0.541196100);
        u32 e2 = z - v[6][i] * FIX(1.847759065), e3 = z + v[2][i] * FIX(0.765366865);
        u32 e0 = (v[0][i] + v[4][i]) << 13, e1 = (v[0][i] - v[4][i]) << 13;
        u32 a0 = e0 + e3 + round, a3 = e0 - e3 + round, a1 = e1 + e2 + round, a2 = e1 - e2 + round;
        u32 o0 = v[7][i], o1 = v[5][i], o2 = v[3][i], o3 = v[1][i];
        u32 z1 = (o0 + o3) * FIX(-0.899976223), z2 = (o1 + o2) * FIX(-2.562915447), z3 = o0 + o2,
            z4  = o1 + o3;
        u32 z5  = (z3 + z4) * FIX(1.175875602);
        z3      = z3 * FIX(-1.961570560) + z5;
        z4      = z4 * FIX(-0.390180644) + z5;
        o0      = o0 * FIX(0.298631336) + z1 + z3;
        o1      = o1 * FIX(2.053119869) + z2 + z4;
        o2      = o2 * FIX(3.072711026) + z2 + z3;
        o3      = o3 * FIX(1.501321110) + z1 + z4;
        v[0][i] = (u32)((i32)(a0 + o3) >> shift);
        v[7][i] = (u32)((i32)(a0 - o3) >> shift);
        v[1][i] = (u32)((i32)(a1 + o2) >> shift);
        v[6][i] = (u32)((i32)(a1 - o2) >> shift);
        v[2][i] = (u32)((i32)(a2 + o1) >> shift);
        v[5][i] = (u32)((i32)(a2 - o1) >> shift);
        v[3][i] = (u32)((i32)(a3 + o0) >> shift);
        v[4][i] = (u32)((i32)(a3 - o0) >> shift);
    }
}

/**
 * Transpose an 8 x 8 block in place.
 * @param v (u32[8][8])
 * @return (void)
 */
static inline void transpose(u32 v[8][8]) {
    for (int y = 0; y < 8; y++)
        for (int x = y + 1; x < 8; x++) {
            u32 t   = v[y][x];
            v[y][x] = v[x][y];
            v[x][y] = t;
        }
}

/**
 * Dequantize and transform a block into 8 x 8 samples at o.
 * @param coef (const i16*)
 * @param q (const u16*)
 * @param o (u8*)
 * @param stride (int)
 * @param dc_only (bool)
 * @return (void)
 */
static void idct(const i16* coef, const u16* q, u8* o, int stride, bool dc_only) {
    if (dc_only) {
        int v = (int)((u32)((i32)coef[0] * q[0] + 4) >> 3);
        v     = (i32)((u32)v << 3) >> 3;
        v     = CLAMP(v + 128, 0, 255);
        for (int y = 0; y < 8; y++)
            memset(o + y * stride, v, 8);
        return;
    }
    u32 v[8][8];
    for (int i = 0; i < 64; i++)
        v[i >> 3][i & 7] = (u32)coef[i] * q[i];
    idct_pass(v, 11);
    transpose(v);
    idct_pass(v, 18);
    transpose(v);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            i32 s             = (i32)(v[y][x] + 128);
            o[y * stride + x] = (u8)CLAMP(s, 0, 255);
        }
}

/**
 * Decode a sequential block; returns whether any AC coefficient was read.
 * @param j (Jpeg*)
 * @param c (Comp*)
 * @param o (i16*)
 * @return (bool)
 */
static bool seq_block(Jpeg* j, Comp* c, i16* o) {
    int s            = huff(j, &j->dc[c->td]) & 15;
    c->pred          = (i16)(c->pred + extend(j, s));
    o[0]             = (i16)c->pred;
    const HuffTab* t = &j->ac[c->ta];
    bool ac          = false;
    for (int k = 1; k < 64; k++) {
        int rs = huff(j, t), r = rs >> 4;
        s = rs & 15;
        if (!s) {
            if (r != 15)
                break;
            k += 15;
            continue;
        }
        k += r;
        o[zigzag[k]] = (i16)extend(j, s);
        ac           = true;
    }
    return ac;
}

/**
 * Decode the first scan of a progressive DC coefficient.
 * @param j (Jpeg*)
 * @param c (Comp*)
 * @param o (i16*)
 * @param al (int)
 * @return (void)
 */
static void dc_first(Jpeg* j, Comp* c, i16* o, int al) {
    int s   = huff(j, &j->dc[c->td]) & 15;
    c->pred = (i16)(c->pred + extend(j, s));
    o[0]    = (i16)((u32)c->pred << al);
}

/**
 * Decode the first scan of a progressive AC band, or count down a run of empty blocks.
 * @param j (Jpeg*)
 * @param c (const Comp*)
 * @param o (i16*)
 * @param ss (int)
 * @param se (int)
 * @param al (int)
 * @return (void)
 */
static void ac_first(Jpeg* j, const Comp* c, i16* o, int ss, int se, int al) {
    if (j->eobrun) {
        j->eobrun--;
        return;
    }
    for (int k = ss; k <= se; k++) {
        int rs = huff(j, &j->ac[c->ta]), r = rs >> 4, s = rs & 15;
        if (!s) {
            if (r == 15) {
                k += 15;
                continue;
            }
            j->eobrun = (1 << r) - 1 + (r ? (int)take(j, r) : 0);
            return;
        }
        k += r;
        o[zigzag[k]] = (i16)((u32)extend(j, s) << al);
    }
}

/**
 * Read a correction bit for a coefficient that is already nonzero.
 * @param j (Jpeg*)
 * @param c (i16*)
 * @param bit (int)
 * @return (void)
 */
static void refine_one(Jpeg* j, i16* c, int bit) {
    need(j);
    if (take(j, 1) && !(*c & bit))
        *c = (i16)(*c + (*c > 0 ? bit : -bit));
}

/**
 * Decode a refinement scan of an AC band.
 * @param j (Jpeg*)
 * @param c (const Comp*)
 * @param o (i16*)
 * @param ss (int)
 * @param se (int)
 * @param al (int)
 * @return (void)
 */
static void ac_refine(Jpeg* j, const Comp* c, i16* o, int ss, int se, int al) {
    int bit = 1 << al, k = ss;
    if (!j->eobrun) {
        for (; k <= se; k++) {
            int rs = huff(j, &j->ac[c->ta]), r = rs >> 4, s = rs & 15, v = 0;
            if (s)
                v = take(j, 1) ? bit : -bit;
            else if (r != 15) {
                j->eobrun = (1 << r) + (r ? (int)take(j, r) : 0);
                break;
            }
            for (; k <= se; k++) {
                i16* q = o + zigzag[k];
                if (*q)
                    refine_one(j, q, bit);
                else if (r-- == 0) {
                    if (v)
                        *q = (i16)v;
                    break;
                }
            }
        }
    }
    if (j->eobrun) {
        for (; k <= se; k++)
            if (o[zigzag[k]])
                refine_one(j, o + zigzag[k], bit);
        j->eobrun--;
    }
}

/**
 * Moves to the restart marker expected at this point.
 * @param j (Jpeg*)
 * @param want (int)
 * @return (void)
 */
static void sync_restart(Jpeg* j, int want) {
    reset_bits(j);
    for (;;) {
        const u8* q = j->p;
        while (q + 1 < j->end && !(q[0] == 0xFF && q[1] != 0 && q[1] != 0xFF))
            q++;
        if (q + 1 >= j->end) {
            j->p = j->end;
            return;
        }
        j->p  = q;
        int m = q[1];
        if (m < 0xD0 || m > 0xD7)
            return;
        int ahead = (m - 0xD0 - want) & 7;
        if (ahead == 1 || ahead == 2)
            return;
        j->p = q + 2;
        if (ahead < 6)
            return;
    }
}

typedef struct Scan {
    int n, ss, se, ah, al;
    Comp* c[4];
} Scan;

/**
 * Decode the block at (bx, by); sequential blocks are transformed to samples at once.
 * @param j (Jpeg*)
 * @param s (const Scan*)
 * @param c (Comp*)
 * @param bx (int)
 * @param by (int)
 * @return (void)
 */
static void one_block(Jpeg* j, const Scan* s, Comp* c, int bx, int by) {
    if (!j->progressive) {
        i16 blk[64] = {0};
        bool ac     = !ran_out(j) && seq_block(j, c, blk);
        idct(blk, j->quant[c->tq], c->plane + (size_t)by * 8 * (size_t)c->stride + (size_t)bx * 8,
             c->stride, !ac);
        return;
    }
    if (ran_out(j))
        return;
    i16* o = c->coef + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64;
    if (!s->ss) {
        if (!s->ah)
            dc_first(j, c, o, s->al);
        else {
            need(j);
            if (take(j, 1))
                o[0] |= (i16)(1 << s->al);
        }
    } else if (!s->ah)
        ac_first(j, c, o, s->ss, s->se, s->al);
    else
        ac_refine(j, c, o, s->ss, s->se, s->al);
}

/**
 * Decode all blocks of a scan with its restarts and stop at the next marker.
 * @param j (Jpeg*)
 * @param s (const Scan*)
 * @return (void)
 */
static void decode_scan(Jpeg* j, const Scan* s) {
    Comp* c0    = s->c[0];
    bool single = s->n == 1;
    int nx = single ? (c0->cw + 7) / 8 : j->mcuw, ny = single ? (c0->ch + 7) / 8 : j->mcuh,
        left = j->restart, rst = 0, y = 0;
    reset_bits(j);
    j->eobrun = 0;
    for (int i = 0; i < s->n; i++)
        s->c[i]->pred = 0;
    for (; y < ny; y++) {
        for (int x = 0; x < nx; x++) {
            if (j->restart && !left--) {
                sync_restart(j, rst);
                rst       = (rst + 1) & 7;
                left      = j->restart - 1;
                j->eobrun = 0;
                for (int i = 0; i < s->n; i++)
                    s->c[i]->pred = 0;
            }
            if (single)
                one_block(j, s, c0, x, y);
            else
                for (int i = 0; i < s->n; i++) {
                    Comp* c = s->c[i];
                    for (int v = 0; v < c->v; v++)
                        for (int h = 0; h < c->h; h++)
                            one_block(j, s, c, x * c->h + h, y * c->v + v);
                }
        }
        j->work += (u64)nx;
        if ((ran_out(j) && j->p + 1 >= j->end) || j->work > j->work_max) {
            j->truncated = true;
            break;
        }
    }
    if (j->rows_ok < 0) {
        i64 rows   = (i64)y * 8 * j->vmax / (single ? c0->v : 1);
        j->rows_ok = (int)MIN(rows, j->h);
    }
    while (j->p + 1 < j->end &&
           !(j->p[0] == 0xFF && j->p[1] && j->p[1] != 0xFF && (j->p[1] < 0xD0 || j->p[1] > 0xD7)))
        j->p++;
}

/**
 * Parse a frame header (SOF); false when repeated or not supported.
 * @param j (Jpeg*)
 * @param p (const u8*)
 * @param n (size_t)
 * @param progressive (bool)
 * @return (bool)
 */
static bool read_frame(Jpeg* j, const u8* p, size_t n, bool progressive) {
    if (j->have_frame || n < 6 || p[0] != 8)
        return false;
    j->progressive = progressive;
    j->h           = (int)rd16be(p + 1);
    j->w           = (int)rd16be(p + 3);
    j->ncomp       = p[5];
    if (!j->w || !j->h || (j->ncomp != 1 && j->ncomp != 3 && j->ncomp != 4) ||
        n < 6 + 3 * (size_t)j->ncomp)
        return false;
    for (int i = 0; i < j->ncomp; i++) {
        Comp* c     = &j->c[i];
        const u8* q = p + 6 + 3 * i;
        *c          = (Comp){.id = q[0], .h = q[1] >> 4, .v = q[1] & 15, .tq = q[2]};
        if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4 || c->tq > 3)
            return false;
        if (j->ncomp == 1)
            c->h = c->v = 1;
        j->hmax = MAX(j->hmax, c->h);
        j->vmax = MAX(j->vmax, c->v);
    }
    return j->have_frame = true;
}

/**
 * Compute the block layout and allocate the planes; false for implausible sizes.
 * @param j (Jpeg*)
 * @param file_size (size_t)
 * @return (bool)
 */
static bool alloc_planes(Jpeg* j, size_t file_size) {
    u64 blocks = 0;
    if (!image_plausible((u64)j->w, (u64)j->h, file_size))
        return false;
    j->mcuw = (j->w + 8 * j->hmax - 1) / (8 * j->hmax);
    j->mcuh = (j->h + 8 * j->vmax - 1) / (8 * j->vmax);
    for (int i = 0; i < j->ncomp; i++) {
        Comp* c   = &j->c[i];
        c->cw     = (j->w * c->h + j->hmax - 1) / j->hmax;
        c->ch     = (j->h * c->v + j->vmax - 1) / j->vmax;
        c->bw     = j->mcuw * c->h;
        c->bh     = j->mcuh * c->v;
        c->stride = c->bw * 8;
        size_t nb = (size_t)c->bw * (size_t)c->bh;
        blocks += nb;
        c->plane = xmalloc(nb * 64);
        memset(c->plane, 128, nb * 64);
        if (j->progressive)
            c->coef = xcalloc(nb, 64 * sizeof(i16));
    }
    j->work_max = blocks * 200 + 1000;
    j->rows_ok  = -1;
    return true;
}

/**
 * Look up the components of a scan and set their tables; false when they are invalid.
 * @param j (Jpeg*)
 * @param s (Scan*)
 * @param p (const u8*)
 * @return (bool)
 */
static bool scan_components(Jpeg* j, Scan* s, const u8* p) {
    int blocks = 0;
    for (int i = 0; i < s->n; i++) {
        for (int k = 0; k < j->ncomp; k++)
            if (j->c[k].id == p[2 * i]) {
                s->c[i] = &j->c[k];
                break;
            }
        if (!s->c[i])
            return false;
        for (int k = 0; k < i; k++)
            if (s->c[k] == s->c[i])
                return false;
        s->c[i]->td = p[2 * i + 1] >> 4 & 3;
        s->c[i]->ta = p[2 * i + 1] & 3;
        blocks += s->c[i]->h * s->c[i]->v;
    }
    return s->n == 1 || blocks <= 10;
}

/**
 * Parse a scan header (SOS) and decode the scan; false when it is invalid.
 * @param j (Jpeg*)
 * @param p (const u8*)
 * @param n (size_t)
 * @return (bool)
 */
static bool read_scan(Jpeg* j, const u8* p, size_t n) {
    if (!j->have_frame || n < 1)
        return false;
    Scan s = {.n = p[0]};
    if (s.n < 1 || s.n > j->ncomp || n < 4 + 2 * (size_t)s.n)
        return false;
    if (!scan_components(j, &s, p + 1))
        return false;
    const u8* q = p + 1 + 2 * s.n;
    s.ss        = q[0];
    s.se        = q[1];
    s.ah        = q[2] >> 4;
    s.al        = q[2] & 15;
    if (j->progressive) {
        if (s.ss > s.se || s.se > 63 || s.al > 13 || (s.ss == 0 && s.se != 0) ||
            (s.ss && s.n != 1) || (s.ah && s.ah != s.al + 1))
            return false;
    } else {
        s.ss = 0;
        s.se = 63;
        s.ah = s.al = 0;
    }
    for (int i = 0; i < s.n; i++) {
        if (!s.ss && !s.ah && !j->dc[s.c[i]->td].set)
            return false;
        if (s.se && !j->ac[s.c[i]->ta].set)
            return false;
    }
    decode_scan(j, &s);
    return true;
}

/**
 * Read Huffman tables (DHT); false when malformed.
 * @param j (Jpeg*)
 * @param p (const u8*)
 * @param n (size_t)
 * @return (bool)
 */
static bool read_dht(Jpeg* j, const u8* p, size_t n) {
    while (n >= 17) {
        int total = 0;
        for (int i = 0; i < 16; i++)
            total += p[1 + i];
        if (total > 256 || n < 17 + (size_t)total || p[0] >> 4 > 1 || (p[0] & 15) > 3)
            return false;
        if (!build_huff(p[0] >> 4 ? &j->ac[p[0] & 3] : &j->dc[p[0] & 3], p + 1, p + 17, total))
            return false;
        p += 17 + total;
        n -= 17 + (size_t)total;
    }
    return true;
}

/**
 * Read quantization tables (DQT); false when malformed.
 * @param j (Jpeg*)
 * @param p (const u8*)
 * @param n (size_t)
 * @return (bool)
 */
static bool read_dqt(Jpeg* j, const u8* p, size_t n) {
    while (n) {
        int wide = p[0] >> 4, id = p[0] & 15;
        size_t len = 1 + (wide ? 128 : 64);
        if (wide > 1 || id > 3 || n < len)
            return false;
        for (int i = 0; i < 64; i++)
            j->quant[id][zigzag[i]] = (u16)(wide ? rd16be(p + 1 + 2 * i) : p[1 + i]);
        p += len;
        n -= len;
    }
    return true;
}

/**
 * Note what JFIF, Exif, ICC and Adobe segments say about colour and orientation.
 * @param j (Jpeg*)
 * @param m (int)
 * @param p (const u8*)
 * @param n (size_t)
 * @return (void)
 */
static void read_app(Jpeg* j, int m, const u8* p, size_t n) {
    if (m == 0xE0 && n >= 5 && !memcmp(p, "JFIF", 5))
        j->jfif = true;
    else if (m == 0xE1 && n > 6 && !memcmp(p, "Exif\0", 5) && j->orient == 1)
        j->orient = exif_orientation(p + 6, n - 6);
    else if (m == 0xE2 && n > 14 && !memcmp(p, "ICC_PROFILE", 12)) {
        if (p[12] == j->icc_next && j->icc.n < 4 << 20) {
            buf_put(&j->icc, p + 14, n - 14);
            j->icc_next++;
        }
    } else if (m == 0xEE && n >= 12 && !memcmp(p, "Adobe", 5)) {
        j->adobe    = true;
        j->adobe_tf = p[11];
    }
}

/**
 * Go to the next segment with parameters; returns its marker, or -1 at the end of the image.
 * @param j (Jpeg*)
 * @param n (size_t*)
 * @return (int)
 */
static int next_segment(Jpeg* j, size_t* n) {
    for (;;) {
        while (j->p < j->end && *j->p != 0xFF)
            j->p++;
        while (j->p < j->end && *j->p == 0xFF)
            j->p++;
        if (j->p >= j->end)
            return -1;
        int m = *j->p++;
        if (m == 0xD9)
            return -1;
        if (m == 0 || m == 1 || (m >= 0xD0 && m <= 0xD8))
            continue;
        if (j->end - j->p < 2)
            return -1;
        *n = rd16be(j->p);
        return *n < 2 || *n > (size_t)(j->end - j->p) ? -1 : m;
    }
}

/**
 * Walks the markers.
 * @param j (Jpeg*)
 * @param d (Str)
 * @param header_only (bool)
 * @return (bool)
 */
static bool parse(Jpeg* j, Str d, bool header_only) {
    j->p      = (const u8*)d.p;
    j->end    = j->p + d.n;
    j->orient = j->icc_next = 1;
    j->rows_ok              = -1;
    if (d.n < 4 || j->p[0] != 0xFF || j->p[1] != 0xD8)
        return false;
    j->p += 2;
    for (;;) {
        size_t n;
        int m = next_segment(j, &n);
        if (m < 0)
            return j->rows_ok >= 0;
        const u8* p = j->p + 2;
        j->p += n;
        n -= 2;
        bool ok = true;
        switch (m) {
        case 0xC0:
        case 0xC1:
        case 0xC2:
            ok = read_frame(j, p, n, m == 0xC2);
            if (header_only)
                return ok;
            ok = ok && alloc_planes(j, d.n);
            break;
        case 0xC3:
        case 0xC5:
        case 0xC6:
        case 0xC7:
        case 0xC9:
        case 0xCA:
        case 0xCB:
        case 0xCD:
        case 0xCE:
        case 0xCF:
            return false;
        case 0xC4:
            ok = read_dht(j, p, n);
            break;
        case 0xDB:
            ok = read_dqt(j, p, n);
            break;
        case 0xDA:
            ok = read_scan(j, p, n);
            break;
        case 0xDD:
            if (n >= 2)
                j->restart = (int)rd16be(p);
            break;
        default:
            if (m >= 0xE0 && m <= 0xEF)
                read_app(j, m, p, n);
        }
        if (!ok || j->work > j->work_max)
            return j->rows_ok >= 0;
    }
}

/**
 * One full-width row of a component.
 * @param j (const Jpeg*)
 * @param c (const Comp*)
 * @param y (int)
 * @param o (u8*)
 * @return (const u8*)
 */
static const u8* upsample(const Jpeg* j, const Comp* c, int y, u8* o) {
    int w = j->w, cw = c->cw;
    if (c->h == j->hmax && c->v == j->vmax)
        return c->plane + (size_t)y * (size_t)c->stride;
    bool h2 = c->h * 2 == j->hmax && cw > 2, h1 = c->h == j->hmax, v2 = c->v * 2 == j->vmax,
         v1 = c->v == j->vmax;
    if (!((h2 && (v1 || v2)) || (h1 && v2))) {
        const u8* s = c->plane + (size_t)(y * c->v / j->vmax) * (size_t)c->stride;
        for (int x = 0; x < w; x++)
            o[x] = s[x * c->h / j->hmax];
        return o;
    }
    int cy = v2 ? y >> 1 : y, fy = v2 ? CLAMP(y & 1 ? cy + 1 : cy - 1, 0, c->ch - 1) : cy;
    const u8 *a = c->plane + (size_t)cy * (size_t)c->stride,
             *b = c->plane + (size_t)fy * (size_t)c->stride;
    if (h1) {
        int bias = y & 1 ? 2 : 1;
        for (int x = 0; x < w; x++)
            o[x] = (u8)((3 * a[x] + b[x] + bias) >> 2);
        return o;
    }
    int last = cw - 1;
    if (v1) {
        for (int i = 1; i < last; i++) {
            o[2 * i]     = (u8)((3 * a[i] + a[i - 1] + 1) >> 2);
            o[2 * i + 1] = (u8)((3 * a[i] + a[i + 1] + 2) >> 2);
        }
        o[0]            = a[0];
        o[1]            = (u8)((3 * a[0] + a[1] + 2) >> 2);
        o[2 * last]     = (u8)((3 * a[last] + a[last - 1] + 1) >> 2);
        o[2 * last + 1] = a[last];
        return o;
    }
#define SUM(i) (3 * a[i] + b[i])
    for (int i = 1; i < last; i++) {
        int s        = 3 * SUM(i);
        o[2 * i]     = (u8)((s + SUM(i - 1) + 8) >> 4);
        o[2 * i + 1] = (u8)((s + SUM(i + 1) + 7) >> 4);
    }
    o[0]            = (u8)((4 * SUM(0) + 8) >> 4);
    o[1]            = (u8)((3 * SUM(0) + SUM(1) + 7) >> 4);
    o[2 * last]     = (u8)((3 * SUM(last) + SUM(last - 1) + 8) >> 4);
    o[2 * last + 1] = (u8)((4 * SUM(last) + 7) >> 4);
#undef SUM
    return o;
}

/**
 * Convert a full-range BT.601 YCbCr pixel to RGB.
 * @param y (int)
 * @param cb (int)
 * @param cr (int)
 * @return (u32)
 */
static inline u32 ycc(int y, int cb, int cr) {
    cb -= 128;
    cr -= 128;
    int r = y + ((91881 * cr + 32768) >> 16), b = y + ((116130 * cb + 32768) >> 16),
        g = y + ((-22554 * cb - 46802 * cr + 32768) >> 16);
    return pack_rgb((u32)CLAMP(r, 0, 255), (u32)CLAMP(g, 0, 255), (u32)CLAMP(b, 0, 255));
}

/**
 * Do what ycc() does for 16 pixels, with the same result.
 * @param o (u32*)
 * @param y (U8x16)
 * @param cb (U8x16)
 * @param cr (U8x16)
 * @return (void)
 */
static inline void ycc16(u32* o, U8x16 y, U8x16 cb, U8x16 cr) {
    I16x8 r[2], g[2], b[2];
    for (int i = 0; i < 2; i++) {
        const I16x8 l = (I16x8)(i ? simd_wide_high(y) : simd_wide_low(y)),
                    u = (I16x8)(i ? simd_wide_high(cb) : simd_wide_low(cb)) - 128,
                    v = (I16x8)(i ? simd_wide_high(cr) : simd_wide_low(cr)) - 128;
        r[i]          = l + v + ((simd_mul_high_signed(v << 7, 91881 - 65536) + 64) >> 7);
        b[i]          = l + 2 * u + ((simd_mul_high_signed(u << 7, 116130 - 131072) + 64) >> 7);
        typedef i32 I32x8 __attribute__((vector_size(32)));
        const I32x8 sum = __builtin_convertvector(u, I32x8) * -22554 +
                          __builtin_convertvector(v, I32x8) * (65536 - 46802) + 32768;
        g[i]            = l - v + __builtin_convertvector(sum >> 16, I16x8);
    }
    simd_store_rgb(o, simd_narrow_clamp(r[0], r[1]), simd_narrow_clamp(g[0], g[1]),
                   simd_narrow_clamp(b[0], b[1]));
}

/**
 * Transform the coefficients of a progressive image into its planes.
 * @param j (Jpeg*)
 * @return (void)
 */
static void transform_planes(Jpeg* j) {
    for (int i = 0; i < j->ncomp; i++) {
        Comp* c      = &j->c[i];
        const i16* k = c->coef;
        for (int y = 0; y < c->bh; y++)
            for (int x = 0; x < c->bw; x++, k += 64) {
                u64 v[16];
                memcpy(v, k, sizeof v);
                v[0] &= ~0xFFFFull;
                u64 any = 0;
                for (int q = 0; q < 16; q++)
                    any |= v[q];
                idct(k, j->quant[c->tq], c->plane + (size_t)y * 8 * (size_t)c->stride + x * 8,
                     c->stride, !any);
            }
    }
}

/**
 * Tell whether the three components of a file are red, green and blue.
 * @param j (const Jpeg*)
 * @return (bool)
 */
static bool is_rgb(const Jpeg* j) {
    return j->ncomp == 3 && !j->jfif &&
           (j->adobe ? j->adobe_tf == 0
                     : j->c[0].id == 'R' && j->c[1].id == 'G' && j->c[2].id == 'B');
}

/**
 * Convert a row of samples, one pointer for each component, to pixels.
 * @param j (const Jpeg*)
 * @param r (const u8* const*)
 * @param o (u32*)
 * @return (void)
 */
static void convert_row(const Jpeg* j, const u8* const* r, u32* o) {
    const bool rgb = is_rgb(j);
    bool ycck      = j->ncomp == 4 && j->adobe && j->adobe_tf == 2;

    const int w       = j->w;
    const u8 *const a = r[0], *const b = j->ncomp > 1 ? r[1] : a,
                    *const c = j->ncomp > 2 ? r[2] : a;
    if (j->ncomp == 1)
        for (int x = 0; x < w; x++)
            o[x] = 0xFF000000u | a[x] * 0x010101u;
    else if (rgb)
        for (int x = 0; x < w; x++)
            o[x] = pack_rgb(a[x], b[x], c[x]);
    else if (j->ncomp == 3) {
        int x = 0;
        for (; x + 16 <= w; x += 16)
            ycc16(o + x, simd_load(a + x), simd_load(b + x), simd_load(c + x));
        for (; x < w; x++)
            o[x] = ycc(a[x], b[x], c[x]);
    } else
        for (int x = 0; x < w; x++) {
            u32 k = r[3][x],
                v = ycck ? ~ycc(a[x], b[x], c[x]) : (u32)(a[x] << 16 | b[x] << 8 | c[x]);
            o[x]  = pack_rgb(mul255(v >> 16 & 255, k), mul255(v >> 8 & 255, k), mul255(v & 255, k));
        }
}

/**
 * Convert the decoded planes to a new surface in sRGB; NULL when out of memory.
 * @param j (Jpeg*)
 * @return (Surface*)
 */
static Surface* render(Jpeg* j) {
    if (j->progressive)
        transform_planes(j);
    Surface* s = surface_new(j->w, j->h);
    if (!s)
        return NULL;
    u8* tmp = xmalloc(((size_t)j->w + 2) * 4);
    for (int y = 0; y < j->rows_ok; y++) {
        const u8* r[4];
        u32* o = s->px + (size_t)y * (size_t)s->stride;
        for (int i = 0; i < j->ncomp; i++)
            r[i] = upsample(j, &j->c[i], y, tmp + (size_t)i * ((size_t)j->w + 2));
        convert_row(j, r, o);
    }
    free(tmp);
    if (j->icc.n && j->ncomp != 4) {
        ColorXf xf;
        xf_icc(&xf, (const u8*)j->icc.p, j->icc.n, j->ncomp == 1);
        xf_surface(&xf, s);
    }
    return s;
}

/**
 * Decode a JPEG with its orientation applied; damaged files give the rows that are good.
 * @param d (Str)
 * @return (Image*)
 */
Image* jpeg_decode(Str d) {
    Jpeg* j    = xcalloc(1, sizeof *j);
    Surface* s = parse(j, d, false) && j->rows_ok > 0 ? render(j) : NULL;
    for (int i = 0; i < 4; i++) {
        free(j->c[i].plane);
        free(j->c[i].coef);
    }
    int orient = j->orient;
    buf_free(&j->icc);
    free(j);
    Image* im = image_single(surface_orient(s, orient));
    if (im)
        im->orientation = orient;
    return im;
}

/**
 * Decode to the components as they are stored, 1, 3 or 4 bytes a pixel and nothing turned, with
 * YCbCr made RGB and YCCK made CMYK. transform: what the container says about that, -1 for nothing.
 * @param d (Str)
 * @param transform (int)
 * @param w (int*)
 * @param h (int*)
 * @param n (int*)
 * @param out (Buf*)
 * @return (bool)
 */
bool jpeg_samples(Str d, int transform, int* w, int* h, int* n, Buf* out) {
    Jpeg* j = xcalloc(1, sizeof *j);
    bool ok = parse(j, d, false) && j->rows_ok > 0;
    if (ok) {
        if (j->progressive)
            transform_planes(j);
        *w           = j->w;
        *h           = j->h;
        *n           = j->ncomp;
        bool letters = j->c[0].id == 'R' && j->c[1].id == 'G' && j->c[2].id == 'B',
             ycc3    = j->ncomp >= 3 && (j->adobe         ? j->adobe_tf != 0
                                         : transform >= 0 ? transform != 0
                                                          : j->ncomp == 3 && !letters);
        size_t row = (size_t)j->w * (size_t)j->ncomp, at = out->n;
        buf_reserve(out, row * (size_t)j->h);
        memset(out->p + at, 0, row * (size_t)j->h);
        out->n += row * (size_t)j->h;
        u8* tmp = xmalloc(((size_t)j->w + 2) * 4);
        for (int y = 0; y < j->rows_ok; y++) {
            const u8* r[4];
            u8* o = (u8*)out->p + at + (size_t)y * row;
            for (int i = 0; i < j->ncomp; i++)
                r[i] = upsample(j, &j->c[i], y, tmp + (size_t)i * ((size_t)j->w + 2));
            for (int x = 0; x < j->w; x++, o += j->ncomp) {
                for (int i = 0; i < j->ncomp; i++)
                    o[i] = r[i][x];
                if (ycc3) {
                    u32 v = ycc(o[0], o[1], o[2]);
                    o[0]  = (u8)(v >> 16);
                    o[1]  = (u8)(v >> 8);
                    o[2]  = (u8)v;
                }
            }
        }
        free(tmp);
    }
    for (int i = 0; i < 4; i++) {
        free(j->c[i].plane);
        free(j->c[i].coef);
    }
    buf_free(&j->icc);
    free(j);
    return ok;
}

/**
 * Read the size, with the orientation applied, without decoding.
 * @param d (Str)
 * @param w (int*)
 * @param h (int*)
 * @return (bool)
 */
bool jpeg_size(Str d, int* w, int* h) {
    Jpeg* j = xcalloc(1, sizeof *j);
    bool ok = parse(j, d, true) && j->have_frame;
    if (ok) {
        *w = j->orient >= 5 ? j->h : j->w;
        *h = j->orient >= 5 ? j->w : j->h;
    }
    buf_free(&j->icc);
    free(j);
    return ok;
}

/**
 * Read what the header of a JPEG says.
 * @param d (Str)
 * @param out (JpegInfo*)
 * @return (bool)
 */
bool jpeg_info(Str d, JpegInfo* out) {
    Jpeg* j       = xcalloc(1, sizeof *j);
    const bool ok = parse(j, d, true) && j->have_frame;
    if (ok)
        *out = (JpegInfo){j->w, j->h, j->ncomp, j->orient, is_rgb(j), j->icc};
    else
        buf_free(&j->icc);
    free(j);
    return ok;
}
