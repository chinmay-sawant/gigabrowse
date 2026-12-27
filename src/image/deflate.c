#include "image.h"
#include "checksum.h"
#include "huffenc.h"

enum { WIN = 32768, HASH = 32768, MAX_TOK = 32768, MAX_CHAIN = 128, NICE = 200, GOOD = 32 };

typedef struct Put {
    Buf* out;
    u64 b;
    int n;
} Put;

/**
 * Append the low n bits of v, least significant bit first.
 * @param w (Put*)
 * @param v (u32)
 * @param n (int)
 * @return (void)
 */
static void put_bits(Put* w, u32 v, int n) {
    w->b |= (u64)v << w->n;
    w->n += n;
    while (w->n >= 8) {
        buf_putc(w->out, (char)w->b);
        w->b >>= 8;
        w->n -= 8;
    }
}

/**
 * Pad with zero bits to the next byte boundary.
 * @param w (Put*)
 * @return (void)
 */
static void put_align(Put* w) {
    if (w->n)
        put_bits(w, 0, 8 - w->n);
}

static const u16 dist_base[30] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                  33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                  1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const u16 len_base[29]  = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                  31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};

/**
 * Return the index of the highest set bit; v must not be 0.
 * @param v (u32)
 * @return (int)
 */
static int ilog2(u32 v) { return 31 - __builtin_clz(v); }

/**
 * Return the deflate distance code of a match distance 1..32768.
 * @param d (int)
 * @return (int)
 */
static int dist_code(int d) {
    d--;
    if (d < 4)
        return d;
    int l = ilog2((u32)d);
    return 2 * l + (d >> (l - 1) & 1);
}

/**
 * Return the deflate length code minus 257 of a match length 3..258.
 * @param len (int)
 * @return (int)
 */
static int len_code(int len) {
    if (len == 258)
        return 28;
    int l = len - 3;
    if (l < 8)
        return l;
    int k = ilog2((u32)l);
    return 4 * (k - 1) + (l >> (k - 2) & 3);
}

/**
 * Return the number of extra bits of a distance code.
 * @param c (int)
 * @return (int)
 */
static int dist_extra(int c) { return c < 4 ? 0 : c / 2 - 1; }

/**
 * Return the number of extra bits of a length code (counted from 257).
 * @param c (int)
 * @return (int)
 */
static int len_extra(int c) { return c < 8 || c == 28 ? 0 : c / 4 - 1; }

typedef struct Codes {
    u8 ll[288], dl[32];
    u16 lc[288], dc[32];
} Codes;

/**
 * Write the literals and matches with the given codes, then the end of block symbol.
 * @param w (Put*)
 * @param tok (const u32*)
 * @param n (int)
 * @param c (const Codes*)
 * @return (void)
 */
static void code_tokens(Put* w, const u32* tok, int n, const Codes* c) {
    for (int i = 0; i < n; i++) {
        int len = (int)(tok[i] >> 16), v = (int)(tok[i] & 0xFFFF);
        if (!len) {
            put_bits(w, c->lc[v], c->ll[v]);
            continue;
        }
        int k = len_code(len), d = dist_code(v);
        put_bits(w, c->lc[257 + k], c->ll[257 + k]);
        put_bits(w, (u32)(len - len_base[k]), len_extra(k));
        put_bits(w, c->dc[d], c->dl[d]);
        put_bits(w, (u32)(v - dist_base[d]), dist_extra(d));
    }
    put_bits(w, c->lc[256], c->ll[256]);
}

/**
 * Fill in the code lengths of the fixed Huffman block type.
 * @param c (Codes*)
 * @return (void)
 */
static void fixed_lens(Codes* c) {
    for (int i = 0; i < 288; i++)
        c->ll[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    memset(c->dl, 5, 32);
}

static const u8 cl_order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

typedef struct CodeLengths {
    u8 sym[320], arg[320], cl[19];
    int nl, nd, nc, ns;
    size_t bits;
} CodeLengths;

/**
 * Run-length code the literal and distance code lengths as one sequence.
 * @param dyn (const Codes*)
 * @param h (CodeLengths*)
 * @return (void)
 */
static void plan_code_lengths(const Codes* dyn, CodeLengths* h) {
    int nl = 286, nd = 30;
    while (nl > 257 && !dyn->ll[nl - 1])
        nl--;
    while (nd > 1 && !dyn->dl[nd - 1])
        nd--;
    u8 all[320];
    int na = nl + nd, ns = 0;
    memcpy(all, dyn->ll, (size_t)nl);
    memcpy(all + nl, dyn->dl, (size_t)nd);
    u32 cf[19] = {0};
    for (int i = 0; i < na;) {
        int run = 1;
        while (i + run < na && all[i + run] == all[i])
            run++;
        int v = all[i], s = v, a = 0, used = 1;
        if (!v && run >= 11) {
            used = MIN(run, 138);
            s    = 18;
            a    = used - 11;
        } else if (!v && run >= 3) {
            used = run;
            s    = 17;
            a    = used - 3;
        } else if (v && i && all[i - 1] == v && run >= 3) {
            used = MIN(run, 6);
            s    = 16;
            a    = used - 3;
        }
        h->sym[ns]   = (u8)s;
        h->arg[ns++] = (u8)a;
        cf[s]++;
        i += used;
    }
    memset(h->cl, 0, sizeof h->cl);
    huff_lengths(cf, 19, 7, h->cl);
    int nc = 19;
    while (nc > 4 && !h->cl[cl_order[nc - 1]])
        nc--;

    h->nl = nl, h->nd = nd, h->nc = nc, h->ns = ns;
    h->bits = 14 + 3 * (size_t)nc;
    for (int i = 0; i < 19; i++)
        h->bits += (size_t)cf[i] * (size_t)(h->cl[i] + (i == 16   ? 2
                                                        : i == 17 ? 3
                                                        : i == 18 ? 7
                                                                  : 0));
}

/**
 * Write the code lengths of a dynamic block.
 * @param w (Put*)
 * @param h (const CodeLengths*)
 * @return (void)
 */
static void put_code_lengths(Put* w, const CodeLengths* h) {
    u16 cc[19];
    huff_codes(h->cl, 19, cc, true);
    put_bits(w, (u32)(h->nl - 257), 5);
    put_bits(w, (u32)(h->nd - 1), 5);
    put_bits(w, (u32)(h->nc - 4), 4);
    for (int i = 0; i < h->nc; i++)
        put_bits(w, h->cl[cl_order[i]], 3);
    for (int i = 0; i < h->ns; i++) {
        put_bits(w, cc[h->sym[i]], h->cl[h->sym[i]]);
        if (h->sym[i] >= 16)
            put_bits(w, h->arg[i], h->sym[i] == 16 ? 2 : h->sym[i] == 17 ? 3 : 7);
    }
}

/**
 * Write stored blocks, the last one marked as such when last is set.
 * @param w (Put*)
 * @param raw (const u8*)
 * @param rawn (size_t)
 * @param last (bool)
 * @return (void)
 */
static void put_stored(Put* w, const u8* raw, size_t rawn, bool last) {
    do {
        size_t k = MIN(rawn, 65535);
        put_bits(w, last && k == rawn, 1);
        put_bits(w, 0, 2);
        put_align(w);
        put_bits(w, (u32)k | (u32)(k ^ 0xFFFF) << 16, 32);
        buf_put(w->out, raw, k);
        raw += k;
        rawn -= k;
    } while (rawn);
}

/**
 * Write the tokens as a stored, fixed or dynamic block, whichever is smallest.
 * @param w (Put*)
 * @param tok (const u32*)
 * @param n (int)
 * @param raw (const u8*)
 * @param rawn (size_t)
 * @param last (bool)
 * @return (void)
 */
static void flush_block(Put* w, const u32* tok, int n, const u8* raw, size_t rawn, bool last) {
    u32 lf[288] = {0}, df[32] = {0};
    size_t extra = 0;
    lf[256]      = 1;
    for (int i = 0; i < n; i++) {
        int len = (int)(tok[i] >> 16), v = (int)(tok[i] & 0xFFFF);
        if (!len) {
            lf[v]++;
            continue;
        }
        int k = len_code(len), d = dist_code(v);
        lf[257 + k]++;
        df[d]++;
        extra += (size_t)(len_extra(k) + dist_extra(d));
    }
    Codes dyn = {0}, fix;
    fixed_lens(&fix);
    huff_lengths(lf, 286, 15, dyn.ll);
    huff_lengths(df, 30, 15, dyn.dl);
    CodeLengths h;
    plan_code_lengths(&dyn, &h);

    size_t db = h.bits + extra, fb = extra;
    for (int i = 0; i < 286; i++) {
        db += (size_t)lf[i] * dyn.ll[i];
        fb += (size_t)lf[i] * fix.ll[i];
    }
    for (int i = 0; i < 30; i++) {
        db += (size_t)df[i] * dyn.dl[i];
        fb += (size_t)df[i] * 5;
    }
    size_t sb = rawn * 8 + (rawn / 65535 + 1) * 32 + 8;

    if (sb <= MIN(db, fb)) {
        put_stored(w, raw, rawn, last);
        return;
    }
    put_bits(w, last, 1);
    Codes* c = fb <= db ? &fix : &dyn;
    if (c == &fix)
        put_bits(w, 1, 2);
    else {
        put_bits(w, 2, 2);
        put_code_lengths(w, &h);
    }
    huff_codes(c->ll, 288, c->lc, true);
    huff_codes(c->dl, 32, c->dc, true);
    code_tokens(w, tok, n, c);
}

typedef struct Match {
    const u8* p;
    size_t n;
    size_t head[HASH], prev[WIN];
    u32 tok[MAX_TOK];
} Match;

/**
 * Hash the three bytes at p to an index into the chain heads.
 * @param p (const u8*)
 * @return (u32)
 */
static u32 hash3(const u8* p) {
    return ((p[0] | (u32)p[1] << 8 | (u32)p[2] << 16) * 0x9E3779B1u) >> 17;
}

/**
 * Enter position i into its hash chain; ignored for the last two bytes.
 * @param m (Match*)
 * @param i (size_t)
 * @return (void)
 */
static void insert(Match* m, size_t i) {
    if (m->n - i < 3)
        return;
    u32 h                  = hash3(m->p + i);
    m->prev[i & (WIN - 1)] = m->head[h];
    m->head[h]             = i + 1;
}

/**
 * Return the length of a match at i longer than best, with its distance, or 0.
 * @param m (const Match*)
 * @param i (size_t)
 * @param best (int)
 * @param dist (int*)
 * @return (int)
 */
static int longest(const Match* m, size_t i, int best, int* dist) {
    size_t left = m->n - i;
    if (left < 3)
        return 0;
    int maxl = (int)MIN(left, 258), found = 0;
    if (best >= maxl)
        return 0;
    int chain   = best >= GOOD ? MAX_CHAIN / 4 : MAX_CHAIN;
    const u8* a = m->p + i;
    for (size_t j = m->head[hash3(a)]; j && chain--;) {
        size_t c = j - 1;
        if (i - c > WIN)
            break;
        const u8* b = m->p + c;
        if (b[best] == a[best] && b[0] == a[0]) {
            int l = 0;
            while (l + 8 <= maxl) {
                u64 x, y;
                memcpy(&x, a + l, 8);
                memcpy(&y, b + l, 8);
                if (x != y) {
                    l += __builtin_ctzll(x ^ y) >> 3;
                    goto done;
                }
                l += 8;
            }
            while (l < maxl && a[l] == b[l])
                l++;
        done:
            if (l > best) {
                best = found = l;
                *dist        = (int)(i - c);
                if (l >= NICE || l == maxl)
                    break;
            }
        }
        size_t nx = m->prev[c & (WIN - 1)];
        if (nx >= j)
            break;
        j = nx;
    }
    if (found == 3 && *dist > 4096)
        return 0;
    return found;
}

/**
 * Append the next piece of a raw deflate stream (RFC 1951), which ends at a whole byte. Pieces do
 * not refer to those before.
 * @param in (Str)
 * @param last (bool) the stream ends with it
 * @param out (Buf*)
 * @return (void)
 */
void deflate_piece(Str in, bool last, Buf* out) {
    Match* m = xcalloc(1, sizeof *m);
    m->p     = (const u8*)in.p;
    m->n     = in.n;
    Put w    = {.out = out};
    size_t i = 0, start = 0;
    int nt = 0, dist = 0, len = 0;
    bool have = false;
    while (i < in.n) {
        if (!have) {
            len = longest(m, i, 2, &dist);
            insert(m, i);
        }
        have = false;
        if (len) {
            int d2 = 0, l2 = 0;
            if (len < NICE && i + 1 < in.n) {
                l2 = longest(m, i + 1, len, &d2);
                insert(m, i + 1);
            }
            if (l2 > len) {
                m->tok[nt++] = m->p[i++];
                len          = l2;
                dist         = d2;
                have         = true;
            } else {
                m->tok[nt++] = (u32)len << 16 | (u32)dist;
                for (size_t k = i + (len < NICE && i + 1 < in.n ? 2 : 1); k < i + (size_t)len; k++)
                    insert(m, k);
                i += (size_t)len;
            }
        } else
            m->tok[nt++] = m->p[i++];
        if (nt == MAX_TOK && i < in.n) {
            flush_block(&w, m->tok, nt, m->p + start, i - start, false);
            nt    = 0;
            start = i;
        }
    }
    flush_block(&w, m->tok, nt, in.n ? m->p + start : (const u8*)"", in.n - start, last);
    if (!last)
        put_stored(&w, (const u8*)"", 0, false);
    put_align(&w);
    free(m);
}

/**
 * Append in as a raw deflate stream (RFC 1951).
 * @param in (Str)
 * @param out (Buf*)
 * @return (void)
 */
void deflate_raw(Str in, Buf* out) { deflate_piece(in, true, out); }

/**
 * Append in as a zlib stream (RFC 1950).
 * @param in (Str)
 * @param out (Buf*)
 * @return (void)
 */
void deflate_zlib(Str in, Buf* out) {
    buf_put(out, "\x78\x9C", 2);
    deflate_raw(in, out);
    u32 a = adler32_of(in.p, in.n);
    buf_put(out, (u8[]){(u8)(a >> 24), (u8)(a >> 16), (u8)(a >> 8), (u8)a}, 4);
}

/**
 * Append in as one gzip member without name or time (RFC 1952).
 * @param in (Str)
 * @param out (Buf*)
 * @return (void)
 */
void deflate_gzip(Str in, Buf* out) {
    buf_put(out, "\x1F\x8B\x08\0\0\0\0\0\0\xFF", 10);
    deflate_raw(in, out);
    u32 c = crc32_ieee(0, in.p, in.n), n = (u32)in.n;
    buf_put(out,
            (u8[]){(u8)c, (u8)(c >> 8), (u8)(c >> 16), (u8)(c >> 24), (u8)n, (u8)(n >> 8),
                   (u8)(n >> 16), (u8)(n >> 24)},
            8);
}
