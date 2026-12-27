#include "image.h"
#include "checksum.h"

enum { MAX_WINDOW = 8 << 20, MAX_BLOCK = 128 << 10, HUF_BITS = 11 };

typedef struct Cell {
    u8 sym, bits;
    u16 base;
} Cell;

typedef struct Fse {
    Cell c[512];
    int log;
    bool valid;
} Fse;

typedef struct HufCell {
    u8 sym, bits;
} HufCell;

typedef struct Zd {
    HufCell huf[1 << HUF_BITS];
    int huf_bits;
    Fse ll, of, ml;
    u32 rep[3];
    u8 lits[MAX_BLOCK + 32];
} Zd;

static const i8 ll_default[36] = {4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1,  1,  2,  2,
                                  2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1};
static const i8 ml_default[53] = {1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1,  1,  1,  1,  1,  1,  1, 1,
                                  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,  1,  1,  1,  1,  1,  1, 1,
                                  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1};
static const i8 of_default[29] = {1, 1, 1, 1, 1, 1, 2, 2, 2, 1,  1,  1,  1,  1, 1,
                                  1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1};

static const u32 ll_base[36] = {0,  1,  2,   3,   4,   5,    6,    7,    8,    9,     10,    11,
                                12, 13, 14,  15,  16,  18,   20,   22,   24,   28,    32,    40,
                                48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536};
static const u8 ll_bits[36]  = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  0,  0,  0,  0,  1,  1,
                                1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static const u32 ml_base[53] = {
    3,  4,  5,  6,  7,  8,  9,  10,  11,  12,  13,   14,   15,   16,   17,    18,    19,   20,
    21, 22, 23, 24, 25, 26, 27, 28,  29,  30,  31,   32,   33,   34,   35,    37,    39,   41,
    43, 47, 51, 59, 67, 83, 99, 131, 259, 515, 1027, 2051, 4099, 8195, 16387, 32771, 65539};
static const u8 ml_bits[53] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  0,  0,  0,  0,  0,  0, 0,
                               0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  0,  0,  0,  1,  1,  1, 1,
                               2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

typedef struct Back {
    const u8* p;
    size_t n;
    i64 pos;
} Back;

/**
 * Start at the end marker of p[0..n); false when there is none.
 * @param b (Back*)
 * @param p (const u8*)
 * @param n (size_t)
 * @return (bool)
 */
static bool back_init(Back* b, const u8* p, size_t n) {
    if (!n || !p[n - 1])
        return false;
    *b = (Back){p, n, (i64)n * 8 - 8 + (31 - __builtin_clz(p[n - 1]))};
    return true;
}

/**
 * The 57+ bits just below pos, top-aligned.
 * @param b (const Back*)
 * @return (u64)
 */
static inline u64 back_top(const Back* b) {
    if (b->pos >= 64) {
        i64 end = (b->pos + 7) >> 3;
        u64 v;
        memcpy(&v, b->p + end - 8, 8);
        return v << (end * 8 - b->pos);
    }
    if (b->pos <= 0)
        return 0;
    u64 v = 0;
    for (i64 i = 0; i * 8 < b->pos; i++)
        v |= (u64)b->p[i] << (8 * i);
    return v << (64 - b->pos);
}

/**
 * Read n bits (at most 31) backwards.
 * @param b (Back*)
 * @param n (int)
 * @return (u32)
 */
static inline u32 back_get(Back* b, int n) {
    if (!n)
        return 0;
    u32 v = (u32)(back_top(b) >> (64 - n));
    b->pos -= n;
    return v;
}

/**
 * Build a decoding table from a normalized distribution; false when it does not fit.
 * @param t (Fse*)
 * @param prob (const i16*)
 * @param nsym (int)
 * @param log (int)
 * @return (bool)
 */
static bool fse_build(Fse* t, const i16* prob, int nsym, int log) {
    int size = 1 << log, high = size, pos = 0;
    u16 next[256];
    for (int s = 0; s < nsym; s++) {
        next[s] = (u16)(prob[s] < 0 ? 1 : prob[s]);
        if (prob[s] < 0)
            t->c[--high].sym = (u8)s;
    }
    int step = (size >> 1) + (size >> 3) + 3;
    for (int s = 0; s < nsym; s++)
        for (int i = 0; i < prob[s]; i++) {
            t->c[pos].sym = (u8)s;
            do
                pos = (pos + step) & (size - 1);
            while (pos >= high);
        }
    if (pos)
        return false;
    for (int i = 0; i < size; i++) {
        u32 x        = next[t->c[i].sym]++;
        int nb       = log - (31 - __builtin_clz(x));
        t->c[i].bits = (u8)nb;
        t->c[i].base = (u16)((x << nb) - (u32)size);
    }
    t->log   = log;
    t->valid = true;
    return true;
}

/**
 * Build a table from one of the predefined distributions.
 * @param t (Fse*)
 * @param d (const i8*)
 * @param n (int)
 * @param log (int)
 * @return (bool)
 */
static bool fse_default(Fse* t, const i8* d, int n, int log) {
    i16 p[64];
    for (int i = 0; i < n; i++)
        p[i] = d[i];
    return fse_build(t, p, n, log);
}

/**
 * Reads a distribution header and builds the table. Returns bytes used, 0 on error.
 * @param t (Fse*)
 * @param p (const u8*)
 * @param n (size_t)
 * @param max_sym (int)
 * @param max_log (int)
 * @return (size_t)
 */
static size_t fse_read(Fse* t, const u8* p, size_t n, int max_sym, int max_log) {
    i16 prob[256] = {0};
    size_t at = 0, bits = n * 8;
#define TAKE(k, dst)                                                                               \
    do {                                                                                           \
        int k_ = (k);                                                                              \
        u32 v_ = 0;                                                                                \
        for (int i_ = 0; i_ < 3; i_++)                                                             \
            if ((at >> 3) + (size_t)i_ < n)                                                        \
                v_ |= (u32)p[(at >> 3) + (size_t)i_] << (8 * i_);                                  \
        dst = (int)(v_ >> (at & 7) & ((1u << k_) - 1));                                            \
        at += (size_t)k_;                                                                          \
    } while (0)
    int log, left, s = 0;
    TAKE(4, log);
    log += 5;
    if (log > max_log)
        return 0;
    left = 1 << log;
    while (left > 0 && s <= max_sym) {
        int width = 32 - __builtin_clz((u32)left + 1), v;
        int small = (1 << width) - 1 - (left + 1);
        TAKE(width, v);
        int low = v & ((1 << (width - 1)) - 1);
        if (low < small) {
            v = low;
            at--;
        } else if (v >= 1 << (width - 1))
            v -= small;
        if (at > bits)
            return 0;
        int pr    = v - 1;
        prob[s++] = (i16)pr;
        left -= pr < 0 ? 1 : pr;
        if (!pr)
            for (int z = 3; z == 3;) {
                TAKE(2, z);
                s += z;
                if (at > bits || s > max_sym + 1)
                    return 0;
            }
    }
#undef TAKE
    if (left)
        return 0;
    if (!fse_build(t, prob, s, log))
        return 0;
    return (at + 7) >> 3;
}

/**
 * Read a Huffman tree description and build the table; *used is its length in bytes.
 * @param z (Zd*)
 * @param p (const u8*)
 * @param n (size_t)
 * @param used (size_t*)
 * @return (bool)
 */
static bool huf_read(Zd* z, const u8* p, size_t n, size_t* used) {
    u8 w[256] = {0};
    int nw    = 0;
    if (!n)
        return false;
    size_t hb = p[0];
    if (hb >= 128) {
        nw           = (int)hb - 127;
        size_t bytes = (size_t)(nw + 1) / 2;
        if (n - 1 < bytes)
            return false;
        for (int i = 0; i < nw; i++)
            w[i] = i & 1 ? p[1 + i / 2] & 15 : p[1 + i / 2] >> 4;
        *used = 1 + bytes;
    } else {
        if (n - 1 < hb)
            return false;
        Fse t;
        size_t h = fse_read(&t, p + 1, hb, 255, 6);
        Back b;
        if (!h || h >= hb || !back_init(&b, p + 1 + h, hb - h))
            return false;
        u32 st[2];
        st[0] = back_get(&b, t.log);
        st[1] = back_get(&b, t.log);
        if (b.pos < 0)
            return false;
        for (int k = 0;; k ^= 1) {
            if (nw >= 254)
                return false;
            Cell c  = t.c[st[k]];
            w[nw++] = c.sym;
            st[k]   = c.base + back_get(&b, c.bits);
            if (b.pos < 0) {
                w[nw++] = t.c[st[k ^ 1]].sym;
                break;
            }
        }
        *used = 1 + hb;
    }
    u32 sum = 0;
    for (int i = 0; i < nw; i++) {
        if (w[i] > HUF_BITS)
            return false;
        if (w[i])
            sum += 1u << (w[i] - 1);
    }
    if (!sum)
        return false;
    int maxb = 32 - __builtin_clz(sum);
    u32 rest = (1u << maxb) - sum;
    if (maxb > HUF_BITS || rest & (rest - 1))
        return false;
    w[nw++] = (u8)(32 - __builtin_clz(rest));
    u32 at  = 0;
    for (int k = 1; k <= maxb; k++)
        for (int s = 0; s < nw; s++)
            if (w[s] == k) {
                HufCell c = {(u8)s, (u8)(maxb + 1 - k)};
                for (u32 i = 0; i < 1u << (k - 1); i++)
                    z->huf[at++] = c;
            }
    z->huf_bits = maxb;
    return at == 1u << maxb;
}

/**
 * Decode exactly len literals; false unless they use up the stream exactly.
 * @param z (const Zd*)
 * @param p (const u8*)
 * @param n (size_t)
 * @param o (u8*)
 * @param len (size_t)
 * @return (bool)
 */
static bool huf_stream(const Zd* z, const u8* p, size_t n, u8* o, size_t len) {
    Back b;
    if (!back_init(&b, p, n))
        return false;
    int sh  = 64 - z->huf_bits;
    u8* end = o + len;
    while (end - o >= 5 && b.pos >= 64) {
        u64 v     = back_top(&b);
        int total = 0;
        for (int i = 0; i < 5; i++) {
            HufCell c = z->huf[v >> sh];
            o[i]      = c.sym;
            v <<= c.bits;
            total += c.bits;
        }
        b.pos -= total;
        o += 5;
    }
    while (o < end) {
        HufCell c = z->huf[back_top(&b) >> sh];
        *o++      = c.sym;
        b.pos -= c.bits;
        if (b.pos < 0)
            return false;
    }
    return b.pos == 0;
}

/**
 * Read a raw or run-length literals section; returns the bytes used, 0 when malformed.
 * @param z (Zd*)
 * @param p (const u8*)
 * @param n (size_t)
 * @param nlit (size_t*)
 * @return (size_t)
 */
static size_t plain_literals(Zd* z, const u8* p, size_t n, size_t* nlit) {
    int type = p[0] & 3, fmt = p[0] >> 2 & 3;
    size_t h = fmt == 1 ? 2 : fmt == 3 ? 3 : 1;
    if (n < h)
        return 0;
    size_t len  = h == 1   ? p[0] >> 3
                  : h == 2 ? p[0] >> 4 | p[1] << 4
                           : (size_t)(p[0] >> 4 | p[1] << 4 | p[2] << 12);
    size_t body = type ? 1 : len;
    if (len > MAX_BLOCK || n - h < body)
        return 0;
    if (type)
        memset(z->lits, p[h], len);
    else
        memcpy(z->lits, p + h, len);
    *nlit = len;
    return h + body;
}

/**
 * Decode literals that are split into four streams.
 * @param z (Zd*)
 * @param s (const u8*)
 * @param left (size_t)
 * @param len (size_t)
 * @return (bool)
 */
static bool huf_four(Zd* z, const u8* s, size_t left, size_t len) {
    if (left < 6)
        return false;
    size_t each = (len + 3) / 4, at = 0, size[4];
    for (int i = 0; i < 3; i++)
        size[i] = (size_t)(s[2 * i] | s[2 * i + 1] << 8);
    s += 6;
    left -= 6;
    if (size[0] + size[1] + size[2] > left || each * 3 > len)
        return false;
    size[3] = left - size[0] - size[1] - size[2];
    for (int i = 0; i < 4; i++) {
        if (!huf_stream(z, s, size[i], z->lits + at, i < 3 ? each : len - at))
            return false;
        s += size[i];
        at += each;
    }
    return true;
}

/**
 * Fills z->lits. Returns bytes of input used, 0 on error.
 * @param z (Zd*)
 * @param p (const u8*)
 * @param n (size_t)
 * @param nlit (size_t*)
 * @return (size_t)
 */
static size_t literals(Zd* z, const u8* p, size_t n, size_t* nlit) {
    if (!n)
        return 0;
    int type = p[0] & 3, fmt = p[0] >> 2 & 3;
    if (type < 2)
        return plain_literals(z, p, n, nlit);
    size_t h = fmt < 2 ? 3 : (size_t)fmt + 2;
    int w    = fmt < 2 ? 10 : fmt == 2 ? 14 : 18;
    if (n < h)
        return 0;
    u64 v = 0;
    for (size_t i = 0; i < h; i++)
        v |= (u64)p[i] << (8 * i);
    size_t len = v >> 4 & ((1u << w) - 1), comp = v >> (4 + w) & ((1u << w) - 1);
    if (len > MAX_BLOCK || comp > n - h)
        return 0;
    const u8* s = p + h;
    size_t left = comp, used;
    if (type == 2) {
        z->huf_bits = 0;
        if (!huf_read(z, s, left, &used)) {
            z->huf_bits = 0;
            return 0;
        }
        s += used;
        left -= used;
    } else if (!z->huf_bits)
        return 0;
    *nlit = len;
    if (fmt == 0)
        return huf_stream(z, s, left, z->lits, len) ? h + comp : 0;
    return huf_four(z, s, left, len) ? h + comp : 0;
}

/**
 * Set up a sequence table by its mode: predefined, one symbol, described or repeated.
 * @param t (Fse*)
 * @param mode (int)
 * @param p (const u8**)
 * @param end (const u8*)
 * @param def (const i8*)
 * @param ndef (int)
 * @param deflog (int)
 * @param max_sym (int)
 * @param max_log (int)
 * @return (bool)
 */
static bool seq_table(Fse* t, int mode, const u8** p, const u8* end, const i8* def, int ndef,
                      int deflog, int max_sym, int max_log) {
    switch (mode) {
    case 0:
        return fse_default(t, def, ndef, deflog);
    case 1:
        if (*p >= end || **p > max_sym)
            return false;
        t->c[0]         = (Cell){*(*p)++, 0, 0};
        t->log          = 0;
        return t->valid = true;
    case 2: {
        t->valid = false;
        size_t k = fse_read(t, *p, (size_t)(end - *p), max_sym, max_log);
        *p += k;
        return k != 0;
    }
    default:
        return t->valid;
    }
}

/**
 * Turn an offset value into a distance and update the three repeated offsets.
 * @param rep (u32*)
 * @param ov (u32)
 * @param llen (size_t)
 * @return (u32)
 */
static u32 match_offset(u32* rep, u32 ov, size_t llen) {
    u32 off;
    if (ov > 3) {
        off    = ov - 3;
        rep[2] = rep[1];
        rep[1] = rep[0];
        rep[0] = off;
    } else {
        u32 k = ov - 1 + (llen == 0);
        off   = k < 3 ? rep[k] : rep[0] - 1;
        if (k) {
            if (k != 1)
                rep[2] = rep[1];
            rep[1] = rep[0];
            rep[0] = off;
        }
    }
    return off;
}

/**
 * Read the three tables of a sequences section; false when malformed.
 * @param z (Zd*)
 * @param modes (int)
 * @param p (const u8**)
 * @param end (const u8*)
 * @return (bool)
 */
static bool seq_tables(Zd* z, int modes, const u8** p, const u8* end) {
    if (modes & 3)
        return false;
    return seq_table(&z->ll, modes >> 6, p, end, ll_default, 36, 6, 35, 9) &&
           seq_table(&z->of, modes >> 4 & 3, p, end, of_default, 29, 5, 31, 8) &&
           seq_table(&z->ml, modes >> 2 & 3, p, end, ml_default, 53, 6, 52, 9);
}

/**
 * base[0..*pn) is this frame's output so far, with at least MAX_BLOCK + 16 bytes of room behind it.
 * @param z (Zd*)
 * @param p (const u8*)
 * @param n (size_t)
 * @param base (u8*)
 * @param pn (size_t*)
 * @param block_max (size_t)
 * @return (bool)
 */
static bool block(Zd* z, const u8* p, size_t n, u8* base, size_t* pn, size_t block_max) {
    size_t nlit = 0, used = literals(z, p, n, &nlit), at = *pn, stop = at + block_max;
    if (!used)
        return false;
    const u8 *end = p + n, *lit = z->lits;
    p += used;
    if (p >= end)
        return false;
    u32 nseq = *p++;
    if (nseq >= 128) {
        if (end - p < (nseq == 255 ? 2 : 1))
            return false;
        if (nseq == 255) {
            nseq = (u32)(p[0] | p[1] << 8) + 0x7F00;
            p += 2;
        } else
            nseq = (nseq - 128) << 8 | *p++;
    }
    if (nseq) {
        if (p >= end)
            return false;
        int modes = *p++;
        Back b;
        if (!seq_tables(z, modes, &p, end))
            return false;
        if (p >= end || !back_init(&b, p, (size_t)(end - p)))
            return false;
        u32 sl = back_get(&b, z->ll.log), so = back_get(&b, z->of.log),
            sm = back_get(&b, z->ml.log);
        while (nseq--) {
            Cell cl = z->ll.c[sl], co = z->of.c[so], cm = z->ml.c[sm];
            u32 ov      = (u32)((1ull << co.sym) + back_get(&b, co.sym));
            size_t mlen = ml_base[cm.sym] + back_get(&b, ml_bits[cm.sym]);
            size_t llen = ll_base[cl.sym] + back_get(&b, ll_bits[cl.sym]);
            if (nseq) {
                u64 v  = back_top(&b);
                int nb = cl.bits + cm.bits + co.bits;
                sl     = cl.base + (cl.bits ? (u32)(v >> (64 - cl.bits)) : 0);
                v <<= cl.bits;
                sm = cm.base + (cm.bits ? (u32)(v >> (64 - cm.bits)) : 0);
                v <<= cm.bits;
                so = co.base + (co.bits ? (u32)(v >> (64 - co.bits)) : 0);
                b.pos -= nb;
            }
            if (b.pos < 0)
                return false;

            u32 off = match_offset(z->rep, ov, llen);
            if (llen > nlit || llen + mlen > stop - at || off == 0 || off > at + llen)
                return false;
            memcpy(base + at, lit, llen);
            lit += llen;
            nlit -= llen;
            at += llen;
            u8 *d = base + at, *dend = d + mlen;
            const u8* s = d - off;
            if (off >= 8)
                do {
                    memcpy(d, s, 8);
                    d += 8;
                    s += 8;
                } while (d < dend);
            else
                while (d < dend)
                    *d++ = *s++;
            at += mlen;
        }
        if (b.pos)
            return false;
    } else if (p != end)
        return false;
    if (nlit > stop - at)
        return false;
    memcpy(base + at, lit, nlit);
    *pn = at + nlit;
    return true;
}

/**
 * Read an n-byte little-endian number, n at most 8.
 * @param p (const u8*)
 * @param n (size_t)
 * @return (u64)
 */
static u64 le(const u8* p, size_t n) {
    u64 v = 0;
    for (size_t i = 0; i < n; i++)
        v |= (u64)p[i] << (8 * i);
    return v;
}

typedef struct FrameHead {
    u64 window, size;
    bool sized, checksum;
} FrameHead;

/**
 * Read a frame header; false when malformed, or when it needs a dictionary or a huge window.
 * @param pp (const u8**)
 * @param end (const u8*)
 * @param f (FrameHead*)
 * @return (bool)
 */
static bool frame_head(const u8** pp, const u8* end, FrameHead* f) {
    static const u8 did_size[4] = {0, 1, 2, 4}, fcs_size[4] = {0, 2, 4, 8};
    const u8* p = *pp;
    if (end - p < 2)
        return false;
    int d       = *p++;
    bool single = d & 0x20;
    size_t nd = did_size[d & 3], nf = fcs_size[d >> 6];
    if (single && !nf)
        nf = 1;
    if (d & 8 || (size_t)(end - p) < (single ? 0 : 1) + nd + nf)
        return false;
    *f = (FrameHead){.sized = nf != 0, .checksum = d & 4};
    if (!single) {
        int w     = *p++;
        f->window = 1ull << (10 + (w >> 3));
        f->window += f->window / 8 * (u64)(w & 7);
    }
    if (le(p, nd))
        return false;
    p += nd;
    if (nf) {
        f->size = le(p, nf) + (nf == 2 ? 256 : 0);
        p += nf;
    }
    if (single)
        f->window = f->size;
    *pp = p;
    return f->window <= MAX_WINDOW;
}

/**
 * Decode one frame and advance *pp behind it; false on damage or beyond room bytes.
 * @param z (Zd*)
 * @param pp (const u8**)
 * @param end (const u8*)
 * @param out (Buf*)
 * @param room (size_t)
 * @return (bool)
 */
static bool frame(Zd* z, const u8** pp, const u8* end, Buf* out, size_t room) {
    const u8* p = *pp;
    FrameHead f;
    if (!frame_head(&p, end, &f) || (f.sized && f.size > room))
        return false;
    size_t block_max = MIN(f.window, MAX_BLOCK), start = out->n, n = 0;
    z->huf_bits = 0;
    z->ll.valid = z->of.valid = z->ml.valid = false;
    z->rep[0]                               = 1;
    z->rep[1]                               = 4;
    z->rep[2]                               = 8;
    for (bool last = false; !last;) {
        if (end - p < 3)
            return false;
        u32 h = (u32)le(p, 3);
        p += 3;
        last        = h & 1;
        size_t size = h >> 3, type = h >> 1 & 3, body = type == 1 ? 1 : size;
        if (type == 3 || size > block_max || body > (size_t)(end - p))
            return false;
        buf_reserve(out, MAX_BLOCK + 16);
        u8* base = (u8*)out->p + start;
        if (type == 2) {
            if (!block(z, p, size, base, &n, block_max))
                return false;
        } else {
            if (type)
                memset(base + n, *p, size);
            else
                memcpy(base + n, p, size);
            n += size;
        }
        if (n > room)
            return false;
        out->n = start + n;
        p += body;
    }
    if (f.sized && f.size != n)
        return false;
    if (f.checksum) {
        if (end - p < 4 || (u32)le(p, 4) != (u32)xxh64_of(n ? out->p + start : "", n))
            return false;
        p += 4;
    }
    *pp = p;
    return true;
}

/**
 * Append all frames, decoded; false on damage or beyond max_out bytes.
 * @param in (Str)
 * @param out (Buf*)
 * @param max_out (size_t)
 * @return (bool)
 */
bool zstd_decode(Str in, Buf* out, size_t max_out) {
    const u8 *p = (const u8*)in.p, *end = p + in.n;
    size_t start = out->n;
    if (in.n < 4)
        return false;
    Zd* z   = xmalloc(sizeof *z);
    bool ok = true;
    while (ok && p < end) {
        ok = false;
        if (end - p < 4)
            break;
        u32 magic = (u32)le(p, 4);
        p += 4;
        if (magic == 0xFD2FB528)
            ok = frame(z, &p, end, out, max_out - (out->n - start));
        else if ((magic & 0xFFFFFFF0) == 0x184D2A50 && end - p >= 4) {
            u64 skip = le(p, 4);
            p += 4;
            ok = skip <= (u64)(end - p);
            if (ok)
                p += skip;
        }
    }
    free(z);
    return ok;
}
