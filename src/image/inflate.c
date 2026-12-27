#include "image.h"
#include "bits.h"
#include "checksum.h"

static const u16 len_base[29]  = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                  31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const u8 len_extra[29]  = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                  2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const u16 dist_base[30] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                  33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                  1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const u8 dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                  6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

/**
 * Copy a stored block up to the limit; false when cut short, damaged or over the limit.
 * @param r (Bits*)
 * @param out (Buf*)
 * @param limit (size_t)
 * @return (bool)
 */
static bool stored_block(Bits* r, Buf* out, size_t limit) {
    if (!bits_align(r, NULL))
        return false;
    if (r->end - r->p < 4) {
        r->p = r->end;
        return false;
    }
    size_t n = (size_t)(r->p[0] | r->p[1] << 8);
    if ((n ^ 0xFFFF) != (size_t)(r->p[2] | r->p[3] << 8))
        return false;
    r->p += 4;
    size_t have = (size_t)(r->end - r->p), room = limit - out->n;
    size_t k = MIN(n, MIN(have, room));
    buf_put(out, r->p, k);
    r->p += k;
    return k == n;
}

/**
 * Read the code lengths of a dynamic block and build both tables; false when invalid.
 * @param r (Bits*)
 * @param pool (HuffPool*)
 * @param lit (Huff*)
 * @param dist (Huff*)
 * @return (bool)
 */
static bool read_tables(Bits* r, HuffPool* pool, Huff* lit, Huff* dist) {
    static const u8 order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    u8 lens[320]              = {0};
    bits_fill(r);
    int nlit = (int)bits_take(r, 5) + 257, ndist = (int)bits_take(r, 5) + 1,
        nlen = (int)bits_take(r, 4) + 4;
    if (nlit > 286 || ndist > 30)
        return false;
    for (int i = 0; i < nlen; i++)
        lens[order[i]] = (u8)bits_get(r, 3);
    Huff h;
    if (!huff_build(pool, lens, 19, 7, HUFF_STRICT, &h))
        return false;
    memset(lens, 0, sizeof lens);
    for (int i = 0; i < nlit + ndist;) {
        bits_fill(r);
        u32 s = huff_get(r, pool, h);
        if (s < 16) {
            lens[i++] = (u8)s;
            continue;
        }
        int rep;
        u8 v = 0;
        if (s == 16) {
            if (!i)
                return false;
            v   = lens[i - 1];
            rep = 3 + (int)bits_take(r, 2);
        } else if (s == 17)
            rep = 3 + (int)bits_take(r, 3);
        else
            rep = 11 + (int)bits_take(r, 7);
        if (i + rep > nlit + ndist)
            return false;
        while (rep--)
            lens[i++] = v;
    }
    if (bits_over(r) || !lens[256])
        return false;
    return huff_build(pool, lens, nlit, 10, HUFF_DEFLATE, lit) &&
           huff_build(pool, lens + nlit, ndist, 8, HUFF_DEFLATE, dist);
}

/**
 * Build the tables of the fixed Huffman block type.
 * @param pool (HuffPool*)
 * @param lit (Huff*)
 * @param dist (Huff*)
 * @return (void)
 */
static void fixed_tables(HuffPool* pool, Huff* lit, Huff* dist) {
    u8 lens[288];
    for (int i = 0; i < 288; i++)
        lens[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    huff_build(pool, lens, 288, 9, HUFF_STRICT, lit);
    memset(lens, 5, 32);
    huff_build(pool, lens, 32, 5, HUFF_STRICT, dist);
}

/**
 * Decode the symbols of a block; false at damage or beyond limit, output so far is kept.
 * @param r (Bits*)
 * @param pool (const HuffPool*)
 * @param lit (Huff)
 * @param dist (Huff)
 * @param out (Buf*)
 * @param base (size_t)
 * @param limit (size_t)
 * @return (bool)
 */
static bool coded_block(Bits* r, const HuffPool* pool, Huff lit, Huff dist, Buf* out, size_t base,
                        size_t limit) {
    enum { SLACK = 258 + 16 };

    size_t n = out->n, cap = out->cap;
    u8* o   = (u8*)out->p;
    bool ok = false;
    for (;;) {
        if (UNLIKELY(cap - n < SLACK)) {
            out->n = n;
            buf_reserve(out, SLACK);
            cap = out->cap;
            o   = (u8*)out->p;
        }
        bits_fill(r);
        u32 s = huff_get(r, pool, lit);
        if (s < 256) {
            if (UNLIKELY(n >= limit))
                break;
            o[n++] = (u8)s;

            HuffEnt e = pool->p[lit.off + (r->b & ((1u << lit.root) - 1))];
            if (!e.sub && e.v < 256 && LIKELY(n < limit)) {
                bits_drop(r, e.bits);
                o[n++] = (u8)e.v;
            }
            if (UNLIKELY(r->fake) && bits_over(r)) {
                n -= 1;
                break;
            }
            continue;
        }
        if (s == 256) {
            ok = !bits_over(r);
            break;
        }
        s -= 257;
        if (s >= 29)
            break;
        size_t len = len_base[s] + bits_take(r, len_extra[s]);
        u32 d      = huff_get(r, pool, dist);
        if (d >= 30)
            break;
        size_t off = dist_base[d] + bits_take(r, dist_extra[d]);
        if (off > n - base || (UNLIKELY(r->fake) && bits_over(r)))
            break;
        bool cut = len > limit - n;
        if (UNLIKELY(cut))
            len = limit - n;
        u8 *dst = o + n, *end = dst + len;
        const u8* src = dst - off;
        if (off >= 8)
            do {
                memcpy(dst, src, 8);
                dst += 8;
                src += 8;
            } while (dst < end);
        else if (off == 1)
            memset(dst, *src, len);
        else
            while (dst < end)
                *dst++ = *src++;
        n += len;
        if (UNLIKELY(cut))
            break;
    }
    out->n = n;
    return ok;
}

/**
 * Decode all blocks and align to the next byte; false on damage or beyond max_out.
 * @param r (Bits*)
 * @param out (Buf*)
 * @param max_out (size_t)
 * @return (bool)
 */
static bool inflate_blocks(Bits* r, Buf* out, size_t max_out) {
    size_t base = out->n, limit = max_out > SIZE_MAX / 2 - base ? SIZE_MAX / 2 : base + max_out;
    HuffPool pool = {0};
    bool ok = true, last = false;
    while (ok && !last) {
        last     = bits_get(r, 1);
        u32 type = bits_get(r, 2);
        if (bits_over(r)) {
            ok = false;
            break;
        }
        pool.n   = 0;
        Huff lit = {0}, dist = {0};
        if (type == 0)
            ok = stored_block(r, out, limit);
        else if (type == 3)
            ok = false;
        else {
            if (type == 1)
                fixed_tables(&pool, &lit, &dist);
            else
                ok = read_tables(r, &pool, &lit, &dist);
            ok = ok && coded_block(r, &pool, lit, dist, out, base, limit);
        }
    }
    vec_free(&pool);
    return ok && bits_align(r, NULL);
}

/**
 * Read a 32-bit little-endian number.
 * @param p (const u8*)
 * @return (u32)
 */
static u32 le32(const u8* p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }

/**
 * Returns the header length, 0 when malformed.
 * @param p (const u8*)
 * @param n (size_t)
 * @return (size_t)
 */
static size_t gzip_header(const u8* p, size_t n) {
    if (n < 10 || p[0] != 0x1F || p[1] != 0x8B || p[2] != 8 || p[3] & 0xE0)
        return 0;
    size_t i = 10;
    if (p[3] & 4) {
        if (n - i < 2)
            return 0;
        size_t x = (size_t)(p[i] | p[i + 1] << 8);
        i += 2;
        if (n - i < x)
            return 0;
        i += x;
    }
    for (int f = 8; f <= 16; f *= 2)
        if (p[3] & f) {
            const u8* z = memchr(p + i, 0, n - i);
            if (!z)
                return 0;
            i = (size_t)(z - p) + 1;
        }
    if (p[3] & 2) {
        if (n - i < 2)
            return 0;
        i += 2;
    }
    return i;
}

/**
 * Decode one framed stream and check its checksum. See image.h.
 * @param in (Str)
 * @param fmt (InflateFormat)
 * @param out (Buf*)
 * @param max_out (size_t)
 * @param used (size_t*)
 * @return (bool)
 */
bool inflate_stream(Str in, InflateFormat fmt, Buf* out, size_t max_out, size_t* used) {
    const u8* p = (const u8*)in.p;
    size_t head = 0, start = out->n;
    if (used)
        *used = 0;
    if (fmt == INFLATE_ZLIB) {
        if (in.n < 2 || (p[0] & 15) != 8 || p[0] >> 4 > 7 || (p[0] << 8 | p[1]) % 31 || p[1] & 0x20)
            return false;
        head = 2;
    } else if (fmt == INFLATE_GZIP) {
        head = gzip_header(p, in.n);
        if (!head)
            return false;
    }
    Bits r;
    bits_init(&r, in.n ? p + head : NULL, in.n - head);
    if (!inflate_blocks(&r, out, max_out))
        return false;
    size_t left = (size_t)(r.end - r.p), n = out->n - start;
    const char* data = n ? out->p + start : "";
    if (fmt == INFLATE_ZLIB) {
        if (left < 4 ||
            ((u32)r.p[0] << 24 | r.p[1] << 16 | r.p[2] << 8 | r.p[3]) != adler32_of(data, n))
            return false;
        left -= 4;
    } else if (fmt == INFLATE_GZIP) {
        if (left < 8 || le32(r.p) != crc32_ieee(0, data, n) || le32(r.p + 4) != (u32)n)
            return false;
        left -= 8;
    }
    if (used)
        *used = in.n - left;
    return true;
}

/**
 * Append the decoded raw deflate data; false on damage or beyond max_out bytes.
 * @param in (Str)
 * @param out (Buf*)
 * @param max_out (size_t)
 * @return (bool)
 */
bool inflate_raw(Str in, Buf* out, size_t max_out) {
    return inflate_stream(in, INFLATE_RAW, out, max_out, NULL);
}

/**
 * Append the decoded zlib data; false on damage or beyond max_out bytes.
 * @param in (Str)
 * @param out (Buf*)
 * @param max_out (size_t)
 * @return (bool)
 */
bool inflate_zlib(Str in, Buf* out, size_t max_out) {
    return inflate_stream(in, INFLATE_ZLIB, out, max_out, NULL);
}

/**
 * Members may be concatenated; bytes after the last member that do not start another one are
 * ignored.
 * @param in (Str)
 * @param out (Buf*)
 * @param max_out (size_t)
 * @return (bool)
 */
bool inflate_gzip(Str in, Buf* out, size_t max_out) {
    size_t used, start = out->n;
    if (!inflate_stream(in, INFLATE_GZIP, out, max_out, &used))
        return false;
    for (;;) {
        in = str_sub(in, used, in.n);
        if (in.n < 2 || (u8)in.p[0] != 0x1F || (u8)in.p[1] != 0x8B)
            return true;
        if (!inflate_stream(in, INFLATE_GZIP, out, max_out - (out->n - start), &used))
            return false;
    }
}

struct Inflater {
    InflateFormat fmt;

    enum { Z_HEAD, Z_BLOCK, Z_STORED, Z_CODED, Z_TAIL, Z_END } st;

    bool last;
    Buf in, win;
    size_t bit, stored;
    HuffPool pool;
    Huff lit, dist;
    u32 crc, a, b, len;
};

/**
 * Create an incremental decoder; free it with inflater_free.
 * @param fmt (InflateFormat)
 * @return (Inflater*)
 */
Inflater* inflater_new(InflateFormat fmt) {
    Inflater* z = xcalloc(1, sizeof *z);
    z->fmt      = fmt;
    z->a        = 1;
    return z;
}

/**
 * Free the decoder; NULL is allowed.
 * @param z (Inflater*)
 * @return (void)
 */
void inflater_free(Inflater* z) {
    if (!z)
        return;
    buf_free(&z->in);
    buf_free(&z->win);
    vec_free(&z->pool);
    free(z);
}

/**
 * Return the number of bits consumed since start.
 * @param r (const Bits*)
 * @param start (const u8*)
 * @return (size_t)
 */
static size_t bits_at(const Bits* r, const u8* start) {
    return (size_t)(r->p - start) * 8 - ((size_t)r->n - r->fake);
}

/**
 * The output from `from` on is new: checksum it, hand it out, and keep only the 32 KB later matches
 * can reach.
 * @param z (Inflater*)
 * @param from (size_t)
 * @param out (Buf*)
 * @return (void)
 */
static void z_emit(Inflater* z, size_t from, Buf* out) {
    const u8* p = (const u8*)z->win.p + from;
    size_t n    = z->win.n - from;
    if (!n)
        return;
    if (z->fmt == INFLATE_GZIP)
        z->crc = crc32_ieee(z->crc, p, n);
    if (z->fmt == INFLATE_ZLIB)
        for (size_t i = 0; i < n;) {
            for (size_t e = MIN(n, i + 5552); i < e; i++) {
                z->a += p[i];
                z->b += z->a;
            }
            z->a %= 65521;
            z->b %= 65521;
        }
    z->len += (u32)n;
    buf_put(out, p, n);
    if (z->win.n > 1 << 17) {
        memmove(z->win.p, z->win.p + z->win.n - 32768, 32768);
        z->win.n = 32768;
    }
}

/**
 * Decode symbols while input lasts: 1 at the end of the block, 0 wants more, -1 corrupt.
 * @param z (Inflater*)
 * @param r (Bits*)
 * @param out (Buf*)
 * @return (int)
 */
static int z_coded(Inflater* z, Bits* r, Buf* out) {
    size_t from = z->win.n;
    int res     = 0;
    for (;;) {
        Bits keep = *r;
        bits_fill(r);
        u32 s = huff_get(r, &z->pool, z->lit);
        if (s <= 256) {
            if (bits_over(r)) {
                *r = keep;
                break;
            }
            if (s == 256) {
                z->st = z->last ? Z_TAIL : Z_BLOCK;
                res   = 1;
                break;
            }
            buf_putc(&z->win, (char)s);
        } else {
            size_t len = 0, off = 0;
            u32 d = 30;
            if (s - 257 < 29) {
                len = len_base[s - 257] + bits_take(r, len_extra[s - 257]);
                d   = huff_get(r, &z->pool, z->dist);
            }
            if (d < 30)
                off = dist_base[d] + bits_take(r, dist_extra[d]);
            if (r->fake && (d >= 30 || bits_over(r))) {
                *r = keep;
                break;
            }
            if (d >= 30 || off > z->win.n) {
                res = -1;
                break;
            }
            buf_reserve(&z->win, len);
            u8* o = (u8*)z->win.p + z->win.n;
            for (size_t i = 0; i < len; i++)
                o[i] = o[(ptrdiff_t)i - (ptrdiff_t)off];
            z->win.n += len;
        }
        if (z->win.n - from >= 65536) {
            z_emit(z, from, out);
            from = z->win.n;
        }
    }
    z_emit(z, from, out);
    return res;
}

/**
 * One step; 0: wants more input.
 * @param z (Inflater*)
 * @param out (Buf*)
 * @return (int)
 */
static int z_step(Inflater* z, Buf* out) {
    const u8* start = (const u8*)z->in.p;
    size_t at = (z->bit + 7) / 8, left = z->in.n - at;
    Bits r;
    bits_init(&r, start + z->bit / 8, z->in.n - z->bit / 8);
    bits_fill(&r);
    if (z->bit % 8)
        bits_drop(&r, (int)(z->bit % 8));
    int res = 1;
    switch (z->st) {
    case Z_HEAD:
        if (z->fmt == INFLATE_ZLIB) {
            if (z->in.n < 2)
                return 0;
            if ((start[0] & 15) != 8 || start[0] >> 4 > 7 || (start[0] << 8 | start[1]) % 31 ||
                start[1] & 0x20)
                return -1;
            z->bit = 16;
        } else if (z->fmt == INFLATE_GZIP) {
            static const u8 magic[3] = {0x1F, 0x8B, 8};
            if (memcmp(start, magic, MIN(z->in.n, sizeof magic)) ||
                (z->in.n > 3 && start[3] & 0xE0))
                return -1;
            size_t n = gzip_header(start, z->in.n);
            if (!n)
                return 0;
            z->bit = n * 8;
        }
        z->st = Z_BLOCK;
        return 1;
    case Z_BLOCK: {
        u32 last = bits_get(&r, 1), type = bits_get(&r, 2);
        if (bits_over(&r))
            return 0;
        z->last = last;
        if (type == 3)
            return -1;
        if (type == 0) {
            at = (z->bit + 3 + 7) / 8;
            if (z->in.n < at + 4)
                return 0;
            z->stored = (size_t)(start[at] | start[at + 1] << 8);
            if ((z->stored ^ 0xFFFF) != (size_t)(start[at + 2] | start[at + 3] << 8))
                return -1;
            z->bit = (at + 4) * 8;
            z->st  = Z_STORED;
            return 1;
        }
        z->pool.n = 0;
        if (type == 1)
            fixed_tables(&z->pool, &z->lit, &z->dist);
        else if (!read_tables(&r, &z->pool, &z->lit, &z->dist))
            return r.fake ? 0 : -1;
        z->st = Z_CODED;
        break;
    }
    case Z_STORED: {
        size_t n = MIN(left, z->stored), from = z->win.n;
        buf_put(&z->win, start + at, n);
        z_emit(z, from, out);
        z->bit += n * 8;
        z->stored -= n;
        if (z->stored)
            return 0;
        z->st = z->last ? Z_TAIL : Z_BLOCK;
        return 1;
    }
    case Z_CODED:
        res = z_coded(z, &r, out);
        break;
    case Z_TAIL: {
        const u8* p = start + at;
        size_t need = z->fmt == INFLATE_RAW ? 0 : z->fmt == INFLATE_ZLIB ? 4 : 8;
        if (left < need)
            return 0;
        if (z->fmt == INFLATE_ZLIB &&
            ((u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]) != (z->b << 16 | z->a))
            return -1;
        if (z->fmt == INFLATE_GZIP && (le32(p) != z->crc || le32(p + 4) != z->len))
            return -1;
        z->bit = (at + need) * 8;
        z->st  = Z_END;
        return 1;
    }
    case Z_END:
        return 0;
    }
    z->bit = z->bit / 8 * 8 + bits_at(&r, start + z->bit / 8);
    return res;
}

/**
 * Decode what this piece allows: 1 at the end, 0 wants more, -1 corrupt. See image.h.
 * @param z (Inflater*)
 * @param in (Str)
 * @param out (Buf*)
 * @param extra (bool*)
 * @return (int)
 */
int inflater_feed(Inflater* z, Str in, Buf* out, bool* extra) {
    if (z->st != Z_END)
        buf_puts(&z->in, in);
    else if (in.n)
        *extra = true;
    if (z->st == Z_END)
        return 1;
    int r = 1;
    while (z->in.n && r > 0 && z->st != Z_END)
        r = z_step(z, out);
    size_t used = z->bit / 8;
    if (used) {
        memmove(z->in.p, z->in.p + used, z->in.n - used);
        z->in.n -= used;
        z->bit %= 8;
    }
    if (z->st == Z_END && z->in.n)
        *extra = true;
    return r < 0 ? -1 : z->st == Z_END;
}
