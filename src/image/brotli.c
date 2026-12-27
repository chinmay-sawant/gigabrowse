#include "image.h"
#include "bits.h"
#include "brotli_tables.h"

enum { MAX_ALPHABET = 16 + 120 + (48 << 3) };

static const u16 ins_base[24]   = {0,  1,  2,  3,  4,   5,   6,   8,   10,   14,   18,   26,
                                   34, 50, 66, 98, 130, 194, 322, 578, 1090, 2114, 6210, 22594};
static const u8 ins_bits[24]    = {0, 0, 0, 0, 0, 0, 1, 1, 2,  2,  3,  3,
                                   4, 4, 5, 5, 6, 7, 8, 9, 10, 12, 14, 24};
static const u16 copy_base[24]  = {2,  3,  4,  5,  6,  7,   8,   9,   10,  12,  14,   18,
                                   22, 30, 38, 54, 70, 102, 134, 198, 326, 582, 1094, 2118};
static const u8 copy_bits[24]   = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 2,  2,
                                   3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 24};
static const u8 ins_cell[11]    = {0, 0, 0, 0, 8, 8, 0, 16, 8, 16, 16};
static const u8 copy_cell[11]   = {0, 8, 0, 8, 0, 8, 16, 0, 16, 8, 16};
static const u16 count_base[26] = {1,   5,   9,   13,   17,   25,   33,   41,   49,
                                   65,  81,  97,  113,  145,  177,  209,  241,  305,
                                   369, 497, 753, 1265, 2289, 4337, 8433, 16625};
static const u8 count_bits[26]  = {2, 2, 2, 2, 3, 3, 3, 3, 4,  4,  4,  4,  5,
                                   5, 5, 5, 6, 6, 7, 8, 9, 10, 11, 12, 13, 24};
static const u8 dict_bits[25]   = {0, 0, 0, 0, 10, 10, 11, 11, 10, 10, 10, 10, 10,
                                   9, 9, 8, 7, 7,  8,  7,  7,  6,  6,  5,  5};

typedef struct Cat {
    int ntypes, type, prev;
    u32 left;
    Huff types, counts;
} Cat;

typedef struct Dec {
    Bits r;
    HuffPool pool;
} Dec;

/**
 * Read a prefix code of one to four symbols; false when a symbol is invalid or repeated.
 * @param d (Dec*)
 * @param alphabet (int)
 * @param out (Huff*)
 * @return (bool)
 */
static bool simple_prefix(Dec* d, int alphabet, Huff* out) {
    static const u8 simple[5][4] = {{0}, {1, 1}, {1, 2, 2}, {2, 2, 2, 2}, {1, 2, 3, 3}};
    u8 lens[704 + 16]            = {0};
    Bits* r                      = &d->r;
    int n = (int)bits_take(r, 2), sym[4], width = 32 - __builtin_clz((u32)alphabet - 1);
    for (int i = 0; i <= n; i++) {
        sym[i] = (int)bits_take(r, width);
        if (sym[i] >= alphabet)
            return false;
        for (int j = 0; j < i; j++)
            if (sym[j] == sym[i])
                return false;
    }
    if (n == 0) {
        huff_single(&d->pool, (u16)sym[0], out);
        return true;
    }
    int shape = n + (n == 3 && bits_take(r, 1));
    for (int i = 0; i <= n; i++)
        lens[sym[i]] = simple[shape][i];
    return huff_build(&d->pool, lens, alphabet, 8, HUFF_STRICT, out);
}

/**
 * Read the code lengths of an alphabet; returns the code space that is left, 0 when complete.
 * @param d (Dec*)
 * @param h (Huff)
 * @param alphabet (int)
 * @param lens (u8*)
 * @return (int)
 */
static int read_lengths(Dec* d, Huff h, int alphabet, u8* lens) {
    Bits* r = &d->r;
    int i = 0, prev = 8, last = 0, rep = 0;
    int space = 32768;
    while (i < alphabet && space > 0) {
        bits_fill(r);
        int s = (int)huff_get(r, &d->pool, h);
        if (s < 16) {
            lens[i++] = (u8)s;
            if (s) {
                prev = s;
                space -= 32768 >> s;
            }
            last = s;
            continue;
        }
        int nb = s - 14, old = s == last ? rep : 0, v = s == 16 ? prev : 0;
        rep     = (old ? (old - 2) << nb : 0) + 3 + (int)bits_take(r, nb);
        last    = s;
        int add = rep - old;
        if (add > alphabet - i)
            return -1;
        if (v) {
            space -= add * (32768 >> v);
            memset(lens + i, v, (size_t)add);
        }
        i += add;
    }
    return space;
}

/**
 * Read a simple or complex prefix code and append its table; false when invalid.
 * @param d (Dec*)
 * @param alphabet (int)
 * @param out (Huff*)
 * @return (bool)
 */
static bool read_prefix(Dec* d, int alphabet, Huff* out) {
    static const u8 order[18] = {1, 2, 3, 4, 0, 5, 17, 6, 16, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    u8 lens[704 + 16]         = {0};
    Bits* r                   = &d->r;
    _Static_assert(MAX_ALPHABET <= 704, "distance alphabet fits lens");
    bits_fill(r);
    int skip = (int)bits_take(r, 2);
    if (skip == 1)
        return simple_prefix(d, alphabet, out);

    u8 cl[18] = {0};
    int space = 32, used = 0, only = 0;
    for (int i = skip; i < 18 && space > 0; i++) {
        bits_fill(r);
        u32 x = bits_peek(r, 4);
        int len, n = 2;
        switch (x & 3) {
        case 0:
            len = 0;
            break;
        case 1:
            len = 4;
            break;
        case 2:
            len = 3;
            break;
        default:
            if (x & 4) {
                len = x & 8 ? 5 : 1;
                n   = 4;
            } else {
                len = 2;
                n   = 3;
            }
        }
        bits_drop(r, n);
        cl[order[i]] = (u8)len;
        if (len) {
            space -= 32 >> len;
            used++;
            only = order[i];
        }
    }
    size_t mark = d->pool.n;
    Huff h;
    if (used == 1)
        huff_single(&d->pool, (u16)only, &h);
    else if (space || !huff_build(&d->pool, cl, 18, 5, HUFF_STRICT, &h))
        return false;

    space = read_lengths(d, h, alphabet, lens);
    if (space || bits_over(r))
        return false;
    d->pool.n = mark;
    return huff_build(&d->pool, lens, alphabet, 8, HUFF_STRICT, out);
}

/**
 * Read a count 1..256 in the variable-length code for block types and trees.
 * @param r (Bits*)
 * @return (int)
 */
static int read_count(Bits* r) {
    if (!bits_get(r, 1))
        return 1;
    int k = (int)bits_get(r, 3);
    return (1 << k) + 1 + (int)bits_get(r, k);
}

/**
 * Read the length of the next block of a category.
 * @param d (Dec*)
 * @param h (Huff)
 * @return (u32)
 */
static u32 block_count(Dec* d, Huff h) {
    bits_fill(&d->r);
    u32 c = huff_get(&d->r, &d->pool, h);
    return count_base[c] + bits_take(&d->r, count_bits[c]);
}

/**
 * Read the block types, prefix codes and first block length of a category.
 * @param d (Dec*)
 * @param c (Cat*)
 * @return (bool)
 */
static bool read_category(Dec* d, Cat* c) {
    *c = (Cat){.ntypes = read_count(&d->r), .prev = 1, .left = 1u << 24};
    if (c->ntypes == 1)
        return true;
    if (!read_prefix(d, c->ntypes + 2, &c->types) || !read_prefix(d, 26, &c->counts))
        return false;
    c->left = block_count(d, c->counts);
    return true;
}

/**
 * Switch a category to its next block type and length.
 * @param d (Dec*)
 * @param c (Cat*)
 * @return (void)
 */
static void next_block(Dec* d, Cat* c) {
    if (c->ntypes == 1) {
        c->left = 1u << 24;
        return;
    }
    bits_fill(&d->r);
    int s = (int)huff_get(&d->r, &d->pool, c->types);
    int t = s == 0 ? c->prev : s == 1 ? c->type + 1 : s - 2;
    if (t >= c->ntypes)
        t -= c->ntypes;
    c->prev = c->type;
    c->type = t;
    c->left = block_count(d, c->counts);
}

/**
 * Read a context map of n entries and the number of trees it uses; false when invalid.
 * @param d (Dec*)
 * @param map (u8*)
 * @param n (int)
 * @param ntrees (int*)
 * @return (bool)
 */
static bool read_map(Dec* d, u8* map, int n, int* ntrees) {
    Bits* r = &d->r;
    memset(map, 0, (size_t)n);
    *ntrees = read_count(r);
    if (*ntrees == 1)
        return true;
    int rle = bits_get(r, 1) ? (int)bits_get(r, 4) + 1 : 0;
    Huff h;
    size_t mark = d->pool.n;
    if (!read_prefix(d, *ntrees + rle, &h))
        return false;
    for (int i = 0; i < n;) {
        bits_fill(r);
        int s = (int)huff_get(r, &d->pool, h);
        if (s == 0)
            i++;
        else if (s <= rle) {
            int run = (1 << s) + (int)bits_take(r, s);
            if (run > n - i)
                return false;
            i += run;
        } else
            map[i++] = (u8)(s - rle);
    }
    d->pool.n = mark;
    if (bits_get(r, 1)) {
        u8 mtf[256];
        for (int i = 0; i < 256; i++)
            mtf[i] = (u8)i;
        for (int i = 0; i < n; i++) {
            u8 k = map[i], v = mtf[k];
            map[i] = v;
            memmove(mtf + 1, mtf, k);
            mtf[0] = v;
        }
    }
    return !bits_over(r);
}

/**
 * Apply the brotli upper case rule to the character at i; return its length in bytes.
 * @param w (u8*)
 * @param n (int)
 * @param i (int)
 * @return (int)
 */
static int ferment(u8* w, int n, int i) {
    if (w[i] < 192) {
        if (w[i] >= 'a' && w[i] <= 'z')
            w[i] ^= 32;
        return 1;
    }
    if (w[i] < 224) {
        if (i + 1 < n)
            w[i + 1] ^= 32;
        return 2;
    }
    if (i + 2 < n)
        w[i + 2] ^= 5;
    return 3;
}

/**
 * Writes at most 5 + 24 + 8 bytes. Returns -1 for a bad reference.
 * @param id (u32)
 * @param len (int)
 * @param out (u8*)
 * @return (int)
 */
static int dict_word(u32 id, int len, u8* out) {
    if (len < 4 || len > 24)
        return -1;
    u32 xf = id >> dict_bits[len], off = 0;
    if (xf > 120)
        return -1;
    for (int l = 4; l < len; l++)
        off += (u32)l << dict_bits[l];
    const u8* w              = brotli_dict + off + (id & ((1u << dict_bits[len]) - 1)) * (u32)len;
    const BrotliTransform* t = &brotli_transforms[xf];
    u8* o                    = out;
    if (t->op >= 12)
        len = MAX(0, len - (t->op - 11));
    else if (t->op >= 3) {
        int k = MIN(len, t->op - 2);
        w += k;
        len -= k;
    }
    memcpy(o, t->prefix, t->npre);
    o += t->npre;
    memcpy(o, w, (size_t)len);
    if (t->op == 1 && len)
        ferment(o, len, 0);
    if (t->op == 2)
        for (int i = 0; i < len;)
            i += ferment(o, len, i);
    o += len;
    memcpy(o, t->suffix, t->nsuf);
    return (int)(o + t->nsuf - out);
}

typedef struct Meta {
    Cat lit, cmd, dst;
    u8 modes[256], lmap[256 * 64], dmap[256 * 4];
    Huff lt[256], ct[256], dt[256];
    int npost, ndirect;
} Meta;

/**
 * Read the header of a compressed meta-block with all its prefix codes.
 * @param d (Dec*)
 * @param m (Meta*)
 * @return (bool)
 */
static bool read_meta(Dec* d, Meta* m) {
    d->pool.n = 0;
    if (!read_category(d, &m->lit) || !read_category(d, &m->cmd) || !read_category(d, &m->dst))
        return false;
    m->npost   = (int)bits_get(&d->r, 2);
    m->ndirect = (int)bits_get(&d->r, 4) << m->npost;
    for (int i = 0; i < m->lit.ntypes; i++)
        m->modes[i] = (u8)bits_get(&d->r, 2);
    int nl, nd;
    if (!read_map(d, m->lmap, 64 * m->lit.ntypes, &nl) ||
        !read_map(d, m->dmap, 4 * m->dst.ntypes, &nd))
        return false;
    for (int i = 0; i < nl; i++)
        if (!read_prefix(d, 256, &m->lt[i]))
            return false;
    for (int i = 0; i < m->cmd.ntypes; i++)
        if (!read_prefix(d, 704, &m->ct[i]))
            return false;
    for (int i = 0; i < nd; i++)
        if (!read_prefix(d, 16 + m->ndirect + (48 << m->npost), &m->dt[i]))
            return false;
    return !bits_over(&d->r);
}

/**
 * Resolves a distance symbol against the ring of recent distances (ring[0] is the newest). Returns
 * <= 0 when invalid.
 * @param d (Dec*)
 * @param m (const Meta*)
 * @param sym (u32)
 * @param ring (const i64[4])
 * @return (i64)
 */
static i64 read_distance(Dec* d, const Meta* m, u32 sym, const i64 ring[4]) {
    static const i8 delta[12] = {-1, 1, -2, 2, -3, 3, -1, 1, -2, 2, -3, 3};
    if (sym < 4)
        return ring[sym];
    if (sym < 16)
        return ring[sym >= 10] + delta[sym - 4];
    sym -= 16;
    if (sym < (u32)m->ndirect)
        return (i64)sym + 1;
    sym -= (u32)m->ndirect;
    int nb = 1 + (int)(sym >> (m->npost + 1));
    u32 h = sym >> m->npost, l = sym & ((1u << m->npost) - 1);
    u32 off = ((2 + (h & 1)) << nb) - 4;
    return ((i64)(off + bits_take(&d->r, nb)) << m->npost) + l + m->ndirect + 1;
}

/**
 * Load bits; n bytes of output are good if all bits so far came from the input.
 * @param r (Bits*)
 * @param n (size_t)
 * @param produced (size_t*)
 * @return (void)
 */
static inline void refill(Bits* r, size_t n, size_t* produced) {
    if (!r->fake)
        *produced = n;
    bits_fill(r);
}

/**
 * Decode mlen bytes of commands into base; false on damage or a cut, with *produced counting only
 * what came from real input, so that a page can be shown while it comes in.
 * @param d (Dec*)
 * @param m (Meta*)
 * @param base (u8*)
 * @param produced (size_t*)
 * @param mlen (size_t)
 * @param window (size_t)
 * @param ring (i64[4])
 * @return (bool)
 */
static bool run_meta(Dec* d, Meta* m, u8* base, size_t* produced, size_t mlen, size_t window,
                     i64 ring[4]) {
    size_t n = *produced, end = n + mlen;
    Bits* r = &d->r;
    while (n < end) {
        *produced = n;
        if (!m->cmd.left)
            next_block(d, &m->cmd);
        m->cmd.left--;
        bits_fill(r);
        u32 c  = huff_get(r, &d->pool, m->ct[m->cmd.type]);
        u32 ic = ins_cell[c >> 6] + (c >> 3 & 7), cc = copy_cell[c >> 6] + (c & 7);
        size_t ins  = ins_base[ic] + bits_take(r, ins_bits[ic]);
        size_t copy = copy_base[cc] + bits_get(r, copy_bits[cc]);
        if (ins > end - n || bits_over(r))
            return false;

        u32 p1 = n ? base[n - 1] : 0, p2 = n > 1 ? base[n - 2] : 0;
        while (ins) {
            if (!m->lit.left)
                next_block(d, &m->lit);
            size_t run = MIN(ins, m->lit.left);
            ins -= run;
            m->lit.left -= (u32)run;
            const u8* map = m->lmap + 64 * m->lit.type;
            int mode      = m->modes[m->lit.type];
            while (run--) {
                u32 ctx = mode == 0   ? p1 & 63
                          : mode == 1 ? p1 >> 2
                          : mode == 2 ? (u32)(brotli_lut0[p1] | brotli_lut1[p2])
                                      : (u32)(brotli_lut2[p1] << 3 | brotli_lut2[p2]);
                if (r->n < 15)
                    refill(r, n, produced);
                p2        = p1;
                p1        = huff_get(r, &d->pool, m->lt[map[ctx]]);
                base[n++] = (u8)p1;
            }
            if (bits_over(r))
                return false;
        }
        if (n >= end)
            break;

        i64 dist    = ring[0];
        size_t maxd = MIN(window, n);
        u32 sym     = 0;
        if (c >= 128) {
            if (!m->dst.left)
                next_block(d, &m->dst);
            m->dst.left--;
            bits_fill(r);
            sym  = huff_get(r, &d->pool, m->dt[m->dmap[4 * m->dst.type + (int)MIN(copy - 2, 3)]]);
            dist = read_distance(d, m, sym, ring);
            if (dist <= 0)
                return false;
        }
        if (bits_over(r))
            return false;
        if ((u64)dist <= maxd) {
            if (sym) {
                memmove(ring + 1, ring, 3 * sizeof *ring);
                ring[0] = dist;
            }
            if (copy > end - n)
                return false;
            u8 *dp = base + n, *stop = dp + copy;
            const u8* sp = dp - dist;
            if (dist >= 8)
                do {
                    memcpy(dp, sp, 8);
                    dp += 8;
                    sp += 8;
                } while (dp < stop);
            else
                while (dp < stop)
                    *dp++ = *sp++;
            n += copy;
        } else {
            u8 word[48];
            u64 id  = (u64)dist - maxd - 1;
            int len = id > UINT32_MAX ? -1 : dict_word((u32)id, copy > 24 ? 0 : (int)copy, word);
            if (len < 0 || (size_t)len > end - n)
                return false;
            memcpy(base + n, word, (size_t)len);
            n += (size_t)len;
        }
    }
    *produced = n;
    return true;
}

/**
 * Read WBITS; 0 when invalid.
 * @param r (Bits*)
 * @return (int)
 */
static int read_window(Bits* r) {
    if (!bits_get(r, 1))
        return 16;
    int n = (int)bits_get(r, 3);
    if (n)
        return 17 + n;
    n = (int)bits_get(r, 3);
    return n == 1 ? 0 : n ? 8 + n : 17;
}

/**
 * Decode all meta-blocks; false on damage or beyond max_out bytes.
 * @param d (Dec*)
 * @param m (Meta*)
 * @param out (Buf*)
 * @param max_out (size_t)
 * @return (bool)
 */
static bool decode_stream(Dec* d, Meta* m, Buf* out, size_t max_out) {
    Bits* r      = &d->r;
    size_t start = out->n, n = 0;
    i64 ring[4] = {4, 11, 15, 16};
    int wbits   = read_window(r);
    if (!wbits)
        return false;
    size_t window = ((size_t)1 << wbits) - 16;
    for (;;) {
        bool last = bits_get(r, 1), pad;
        if (last && bits_get(r, 1))
            break;
        int nib = (int)bits_get(r, 2);
        if (nib == 3) {
            if (bits_get(r, 1))
                return false;
            int nb   = (int)bits_get(r, 2);
            u32 skip = nb ? bits_get(r, nb * 8) + 1 : 0;
            if (nb > 1 && (skip - 1) >> (nb * 8 - 8) == 0)
                return false;
            if (!bits_align(r, &pad) || !pad || skip > (size_t)(r->end - r->p))
                return false;
            r->p += skip;
            if (last)
                return true;
            continue;
        }
        nib += 4;
        size_t mlen = bits_get(r, nib * 4);
        if (nib > 4 && mlen >> (nib * 4 - 4) == 0)
            return false;
        mlen++;
        if (bits_over(r) || mlen > max_out - n)
            return false;
        bool raw = !last && bits_get(r, 1);
        if (raw) {
            if (!bits_align(r, &pad) || !pad)
                return false;
            size_t have = MIN(mlen, (size_t)(r->end - r->p));
            buf_put(out, r->p, have);
            r->p += have;
            n += have;
            if (have < mlen)
                return false;
            continue;
        }
        if (!read_meta(d, m))
            return false;
        buf_reserve(out, mlen + 8);
        bool ok = run_meta(d, m, (u8*)out->p + start, &n, mlen, window, ring);
        out->n  = start + n;
        if (!ok)
            return false;
        if (last)
            break;
    }
    bool pad;
    return bits_align(r, &pad) && pad;
}

/**
 * Append the decoded brotli stream; false on damage or beyond max_out bytes.
 * @param in (Str)
 * @param out (Buf*)
 * @param max_out (size_t)
 * @return (bool)
 */
bool brotli_decode(Str in, Buf* out, size_t max_out) {
    Dec d   = {0};
    Meta* m = xcalloc(1, sizeof *m);
    bits_init(&d.r, in.p, in.n);
    bool ok = decode_stream(&d, m, out, max_out);
    vec_free(&d.pool);
    free(m);
    return ok;
}
