#include "http.h"

#define E(n, v) {{n, sizeof(n) - 1}, {v, sizeof(v) - 1}}
static const HpEntry hp_static[] = {E(":authority", ""),
                                    E(":method", "GET"),
                                    E(":method", "POST"),
                                    E(":path", "/"),
                                    E(":path", "/index.html"),
                                    E(":scheme", "http"),
                                    E(":scheme", "https"),
                                    E(":status", "200"),
                                    E(":status", "204"),
                                    E(":status", "206"),
                                    E(":status", "304"),
                                    E(":status", "400"),
                                    E(":status", "404"),
                                    E(":status", "500"),
                                    E("accept-charset", ""),
                                    E("accept-encoding", "gzip, deflate"),
                                    E("accept-language", ""),
                                    E("accept-ranges", ""),
                                    E("accept", ""),
                                    E("access-control-allow-origin", ""),
                                    E("age", ""),
                                    E("allow", ""),
                                    E("authorization", ""),
                                    E("cache-control", ""),
                                    E("content-disposition", ""),
                                    E("content-encoding", ""),
                                    E("content-language", ""),
                                    E("content-length", ""),
                                    E("content-location", ""),
                                    E("content-range", ""),
                                    E("content-type", ""),
                                    E("cookie", ""),
                                    E("date", ""),
                                    E("etag", ""),
                                    E("expect", ""),
                                    E("expires", ""),
                                    E("from", ""),
                                    E("host", ""),
                                    E("if-match", ""),
                                    E("if-modified-since", ""),
                                    E("if-none-match", ""),
                                    E("if-range", ""),
                                    E("if-unmodified-since", ""),
                                    E("last-modified", ""),
                                    E("link", ""),
                                    E("location", ""),
                                    E("max-forwards", ""),
                                    E("proxy-authenticate", ""),
                                    E("proxy-authorization", ""),
                                    E("range", ""),
                                    E("referer", ""),
                                    E("refresh", ""),
                                    E("retry-after", ""),
                                    E("server", ""),
                                    E("set-cookie", ""),
                                    E("strict-transport-security", ""),
                                    E("transfer-encoding", ""),
                                    E("user-agent", ""),
                                    E("vary", ""),
                                    E("via", ""),
                                    E("www-authenticate", "")};

enum { NSTATIC = ARRAY_LEN(hp_static) };

static const u8 huff_len[257] = {
    13, 23, 28, 28, 28, 28, 28, 28, 28, 24, 30, 28, 28, 30, 28, 28, 28, 28, 28, 28, 28, 28, 30, 28,
    28, 28, 28, 28, 28, 28, 28, 28, 6,  10, 10, 12, 13, 6,  8,  11, 10, 10, 8,  11, 8,  6,  6,  6,
    5,  5,  5,  6,  6,  6,  6,  6,  6,  6,  7,  8,  15, 6,  12, 10, 13, 6,  7,  7,  7,  7,  7,  7,
    7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  8,  7,  8,  13, 19, 13, 14, 6,
    15, 5,  6,  5,  6,  5,  6,  6,  6,  5,  7,  7,  6,  6,  6,  5,  6,  7,  6,  5,  5,  6,  7,  7,
    7,  7,  7,  15, 11, 14, 13, 28, 20, 22, 20, 20, 22, 22, 22, 23, 22, 23, 23, 23, 23, 23, 24, 23,
    24, 24, 22, 23, 24, 23, 23, 23, 23, 21, 22, 23, 22, 23, 23, 24, 22, 21, 20, 22, 22, 23, 23, 21,
    23, 22, 22, 24, 21, 22, 23, 23, 21, 21, 22, 21, 23, 22, 23, 23, 20, 22, 22, 22, 23, 22, 22, 23,
    26, 26, 20, 19, 22, 23, 22, 25, 26, 26, 26, 27, 27, 26, 24, 25, 19, 21, 26, 27, 27, 26, 27, 24,
    21, 21, 26, 26, 28, 27, 27, 27, 20, 24, 20, 21, 22, 21, 21, 23, 22, 22, 25, 25, 24, 24, 26, 23,
    26, 27, 26, 26, 27, 27, 27, 27, 27, 28, 27, 27, 27, 27, 27, 26, 30};
static u32 huff_code[257];
static u16 huff_sorted[257];
static u32 huff_first[32], huff_index[32], huff_count[32];
static u16 huff_fast[512];
static pthread_once_t huff_once = PTHREAD_ONCE_INIT;

/**
 * Derive the canonical Huffman code and its decoding tables from the code lengths.
 * @return (void)
 */
static void huff_init(void) {
    u32 code = 0, idx = 0;
    for (int l = 1; l <= 30; l++) {
        code <<= 1;
        huff_first[l] = code;
        huff_index[l] = idx;
        for (int s = 0; s < 257; s++)
            if (huff_len[s] == l) {
                if (l <= 9)
                    for (u32 k = 0; k < 1u << (9 - l); k++)
                        huff_fast[code << (9 - l) | k] = (u16)(l << 9 | s);
                huff_code[s]       = code++;
                huff_sorted[idx++] = (u16)s;
                huff_count[l]++;
            }
    }
}

/**
 * Append the decoded bytes to out; false on an EOS symbol or wrong padding.
 * @param in (Str)
 * @param out (Buf*)
 * @return (bool)
 */
bool huffman_decode(Str in, Buf* out) {
    pthread_once(&huff_once, huff_init);
    buf_reserve(out, in.n * 8 / 5 + 1);
    u64 acc  = 0;
    int bits = 0;
    size_t i = 0;
    for (;;) {
        while (bits <= 56 && i < in.n) {
            acc = acc << 8 | (u8)in.p[i++];
            bits += 8;
        }
        if (!bits)
            return true;
        u32 peek = (u32)(bits >= 9 ? acc >> (bits - 9) : acc << (9 - bits)) & 511;
        int l = huff_fast[peek] >> 9, sym = huff_fast[peek] & 511;
        if (!l)
            for (l = 10; l <= 30 && l <= bits; l++) {
                u32 c = (u32)(acc >> (bits - l)) & ((1u << l) - 1);
                if (c - huff_first[l] < huff_count[l]) {
                    sym = huff_sorted[huff_index[l] + c - huff_first[l]];
                    break;
                }
            }
        if (l > bits || l > 30)
            return bits < 8 && (acc & ((1u << bits) - 1)) == (1u << bits) - 1;
        if (sym == 256)
            return false;
        bits -= l;
        out->p[out->n++] = (char)sym;
    }
}

/**
 * Return the encoded size of a string in bytes.
 * @param in (Str)
 * @return (size_t)
 */
size_t huffman_length(Str in) {
    size_t n = 0;
    for (size_t i = 0; i < in.n; i++)
        n += huff_len[(u8)in.p[i]];
    return (n + 7) / 8;
}

/**
 * Append the Huffman coding of a string, padded with ones.
 * @param in (Str)
 * @param out (Buf*)
 * @return (void)
 */
void huffman_encode(Str in, Buf* out) {
    pthread_once(&huff_once, huff_init);
    u64 acc  = 0;
    int bits = 0;
    for (size_t i = 0; i < in.n; i++) {
        u8 s = (u8)in.p[i];
        acc  = acc << huff_len[s] | huff_code[s];
        bits += huff_len[s];
        while (bits >= 8) {
            bits -= 8;
            buf_putc(out, (char)(acc >> bits));
        }
    }
    if (bits)
        buf_putc(out, (char)(acc << (8 - bits) | (0xffu >> bits)));
}

/**
 * Return the size of an entry as RFC 7541 section 4.1 counts it: 32 bytes of overhead.
 * @param e (const HpEntry*)
 * @return (size_t)
 */
static size_t ent_size(const HpEntry* e) { return e->name.n + e->value.n + 32; }

/**
 * Return dynamic entry i, 0 being the newest; i must be below t->n.
 * @param t (const HpTable*)
 * @param i (size_t)
 * @return (HpEntry*)
 */
HpEntry* hp_table_at(const HpTable* t, size_t i) {
    return &t->ring[(t->head + t->cap - 1 - i) % t->cap];
}

/**
 * Drop the oldest entries until at most budget bytes are used.
 * @param t (HpTable*)
 * @param budget (size_t)
 * @return (void)
 */
static void table_evict(HpTable* t, size_t budget) {
    while (t->n && t->size > budget) {
        HpEntry* e = hp_table_at(t, t->n - 1);
        t->size -= ent_size(e);
        free((char*)e->name.p);
        *e = (HpEntry){0};
        t->n--;
    }
}

/**
 * Set the maximum size of a dynamic table and evict what no longer fits.
 * @param t (HpTable*)
 * @param max (size_t)
 * @return (void)
 */
void hp_table_resize(HpTable* t, size_t max) {
    t->max = max;
    table_evict(t, max);
}

/**
 * Free all entries and zero the table.
 * @param t (HpTable*)
 * @return (void)
 */
void hp_table_free(HpTable* t) {
    table_evict(t, 0);
    free(t->ring);
    *t = (HpTable){0};
}

/**
 * Insert a copy as the newest entry; one larger than the table empties it instead.
 * @param t (HpTable*)
 * @param name (Str)
 * @param value (Str)
 * @return (void)
 */
void hp_table_add(HpTable* t, Str name, Str value) {
    size_t need = name.n + value.n + 32;
    char* p     = need <= t->max ? xmalloc(name.n + value.n + 1) : NULL;
    if (p) {
        memcpy(p, name.p, name.n);
        if (value.n)
            memcpy(p + name.n, value.p, value.n);
    }
    table_evict(t, p ? t->max - need : 0);
    if (!p)
        return;
    if (t->n == t->cap) {
        size_t cap = t->cap ? t->cap * 2 : 32;
        HpEntry* r = xcalloc(cap, sizeof *r);
        for (size_t i = 0; i < t->n; i++)
            r[t->n - 1 - i] = *hp_table_at(t, i);
        free(t->ring);
        t->ring = r;
        t->cap  = cap;
        t->head = t->n;
    }
    t->ring[t->head] = (HpEntry){{p, name.n}, {p + name.n, value.n}};
    t->head          = (t->head + 1) % t->cap;
    t->n++;
    t->size += need;
}

/**
 * Return the entry at a wire index, static or dynamic; NULL when out of range.
 * @param t (const HpTable*)
 * @param i (u64)
 * @return (const HpEntry*)
 */
static const HpEntry* lookup(const HpTable* t, u64 i) {
    if (i >= 1 && i <= NSTATIC)
        return &hp_static[i - 1];
    return i > NSTATIC && i - NSTATIC <= t->n ? hp_table_at(t, (size_t)(i - NSTATIC - 1)) : NULL;
}

/**
 * Start a decoder; limit is the table size we advertised in SETTINGS.
 * @param d (HpDecoder*)
 * @param limit (size_t)
 * @return (void)
 */
void hpack_decoder_init(HpDecoder* d, size_t limit) {
    *d       = (HpDecoder){.limit = limit};
    d->t.max = 4096;
}

/**
 * Read a prefixed integer (RFC 7541 section 5.1); false when truncated or too long.
 * @param p (const u8**)
 * @param e (const u8*)
 * @param prefix (int)
 * @param out (u64*)
 * @return (bool)
 */
bool hp_get_int(const u8** p, const u8* e, int prefix, u64* out) {
    u32 mask = (1u << prefix) - 1;
    if (*p >= e)
        return false;
    u64 v = *(*p)++ & mask;
    if (v == mask)
        for (int shift = 0;; shift += 7) {
            if (*p >= e || shift > 28)
                return false;
            u8 b = *(*p)++;
            v += (u64)(b & 127) << shift;
            if (!(b & 128))
                break;
        }
    *out = v;
    return true;
}

/**
 * Read a string literal; the result borrows from the input or from tmp. False when malformed.
 * @param p (const u8**)
 * @param e (const u8*)
 * @param prefix (int) bits of its length in the first byte; the one above says how it is coded
 * @param tmp (Buf*)
 * @param out (Str*)
 * @return (bool)
 */
bool hp_get_str(const u8** p, const u8* e, int prefix, Buf* tmp, Str* out) {
    if (*p >= e)
        return false;
    bool huff = **p >> prefix & 1;
    u64 n;
    if (!hp_get_int(p, e, prefix, &n) || n > (u64)(e - *p))
        return false;
    *out = str_n((const char*)*p, (size_t)n);
    *p += n;
    if (!huff)
        return true;
    tmp->n = 0;
    if (!huffman_decode(*out, tmp))
        return false;
    *out = buf_str(tmp);
    return true;
}

/**
 * Decode a header block, appending to out; false is a COMPRESSION_ERROR.
 * @param d (HpDecoder*)
 * @param block (Str)
 * @param out (Headers*)
 * @param too_big (bool*)
 * @return (bool)
 */
bool hpack_decode(HpDecoder* d, Str block, Headers* out, bool* too_big) {
    const u8 *p = (const u8*)block.p, *e = p + block.n;
    Buf nb = {0}, vb = {0};
    size_t total = 0;
    bool started = false, ok = true;
    *too_big = false;
    while (ok && p < e) {
        u8 b = *p;
        u64 idx;
        Str name, value;
        bool add = false;
        if ((b & 0xe0) == 0x20) {
            ok = !started && hp_get_int(&p, e, 5, &idx) && idx <= d->limit;
            if (ok)
                hp_table_resize(&d->t, (size_t)idx);
            continue;
        }
        started = true;
        if (b & 0x80) {
            const HpEntry* h = hp_get_int(&p, e, 7, &idx) ? lookup(&d->t, idx) : NULL;
            if (!h) {
                ok = false;
                break;
            }
            name  = h->name;
            value = h->value;
        } else {
            add = b & 0x40;
            if (!hp_get_int(&p, e, add ? 6 : 4, &idx)) {
                ok = false;
                break;
            }
            if (idx) {
                const HpEntry* h = lookup(&d->t, idx);
                if (!h) {
                    ok = false;
                    break;
                }
                name = h->name;
            } else if (!hp_get_str(&p, e, 7, &nb, &name)) {
                ok = false;
                break;
            }
            if (!hp_get_str(&p, e, 7, &vb, &value)) {
                ok = false;
                break;
            }
        }
        total += name.n + value.n + 32;
        if (total > MAX_HEAD_BYTES || out->n >= MAX_HEADERS)
            *too_big = true;
        else
            headers_add(out, name, value);
        if (add)
            hp_table_add(&d->t, name, value);
    }
    buf_free(&nb);
    buf_free(&vb);
    return ok;
}

/**
 * Start an encoder with the default table size of 4096 bytes.
 * @param e (HpEncoder*)
 * @return (void)
 */
void hpack_encoder_init(HpEncoder* e) {
    *e       = (HpEncoder){0};
    e->t.max = 4096;
}

/**
 * Apply the peer's table size, of which 4096 bytes at most are used.
 * @param e (HpEncoder*)
 * @param peer_max (size_t)
 * @return (void)
 */
void hpack_encoder_limit(HpEncoder* e, size_t peer_max) {
    size_t m = MIN(peer_max, (size_t)4096);
    if (m == e->t.max)
        return;
    e->min_resize = e->resize ? MIN(e->min_resize, m) : m;
    e->resize     = true;
    hp_table_resize(&e->t, m);
}

/**
 * Append a prefixed integer; first holds the bits above the prefix.
 * @param o (Buf*)
 * @param first (u8)
 * @param prefix (int)
 * @param v (u64)
 * @return (void)
 */
void hp_put_int(Buf* o, u8 first, int prefix, u64 v) {
    u32 mask = (1u << prefix) - 1;
    if (v < mask) {
        buf_putc(o, (char)(first | v));
        return;
    }
    buf_putc(o, (char)(first | mask));
    for (v -= mask; v >= 128; v >>= 7)
        buf_putc(o, (char)(v | 128));
    buf_putc(o, (char)v);
}

/**
 * Append a string literal, Huffman-coded when that is shorter.
 * @param o (Buf*)
 * @param first (u8) what stands above its length and the bit for the coding
 * @param prefix (int)
 * @param s (Str)
 * @return (void)
 */
void hp_put_str(Buf* o, u8 first, int prefix, Str s) {
    size_t h = huffman_length(s);
    if (h < s.n) {
        hp_put_int(o, (u8)(first | 1 << prefix), prefix, h);
        huffman_encode(s, o);
    } else {
        hp_put_int(o, first, prefix, s.n);
        buf_puts(o, s);
    }
}

/**
 * Append one header field; a sensitive one is never put into a table.
 * @param e (HpEncoder*)
 * @param name (Str)
 * @param value (Str)
 * @param sensitive (bool)
 * @param out (Buf*)
 * @return (void)
 */
void hpack_encode(HpEncoder* e, Str name, Str value, bool sensitive, Buf* out) {
    if (e->resize) {
        if (e->min_resize < e->t.max)
            hp_put_int(out, 0x20, 5, e->min_resize);
        hp_put_int(out, 0x20, 5, e->t.max);
        e->resize = false;
    }
    size_t name_idx = 0;
    for (size_t i = 0; i < NSTATIC; i++)
        if (str_eq(hp_static[i].name, name)) {
            if (!sensitive && str_eq(hp_static[i].value, value)) {
                hp_put_int(out, 0x80, 7, i + 1);
                return;
            }
            if (!name_idx)
                name_idx = i + 1;
        }
    for (size_t i = 0; i < e->t.n; i++) {
        const HpEntry* h = hp_table_at(&e->t, i);
        if (!str_eq(h->name, name))
            continue;
        if (!sensitive && str_eq(h->value, value)) {
            hp_put_int(out, 0x80, 7, NSTATIC + i + 1);
            return;
        }
        if (!name_idx)
            name_idx = NSTATIC + i + 1;
    }
    bool index = !sensitive && name.n + value.n + 32 <= e->t.max / 4;
    if (index)
        hp_put_int(out, 0x40, 6, name_idx);
    else
        hp_put_int(out, sensitive ? 0x10 : 0, 4, name_idx);
    if (!name_idx)
        hp_put_str(out, 0, 7, name);
    hp_put_str(out, 0, 7, value);
    if (index)
        hp_table_add(&e->t, name, value);
}
