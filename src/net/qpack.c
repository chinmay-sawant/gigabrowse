#include "quic.h"

#define E(n, v) {{n, sizeof(n) - 1}, {v, sizeof(v) - 1}}
static const HpEntry fields[] = {
    E(":authority", ""),
    E(":path", "/"),
    E("age", "0"),
    E("content-disposition", ""),
    E("content-length", "0"),
    E("cookie", ""),
    E("date", ""),
    E("etag", ""),
    E("if-modified-since", ""),
    E("if-none-match", ""),
    E("last-modified", ""),
    E("link", ""),
    E("location", ""),
    E("referer", ""),
    E("set-cookie", ""),
    E(":method", "CONNECT"),
    E(":method", "DELETE"),
    E(":method", "GET"),
    E(":method", "HEAD"),
    E(":method", "OPTIONS"),
    E(":method", "POST"),
    E(":method", "PUT"),
    E(":scheme", "http"),
    E(":scheme", "https"),
    E(":status", "103"),
    E(":status", "200"),
    E(":status", "304"),
    E(":status", "404"),
    E(":status", "503"),
    E("accept", "*/*"),
    E("accept", "application/dns-message"),
    E("accept-encoding", "gzip, deflate, br"),
    E("accept-ranges", "bytes"),
    E("access-control-allow-headers", "cache-control"),
    E("access-control-allow-headers", "content-type"),
    E("access-control-allow-origin", "*"),
    E("cache-control", "max-age=0"),
    E("cache-control", "max-age=2592000"),
    E("cache-control", "max-age=604800"),
    E("cache-control", "no-cache"),
    E("cache-control", "no-store"),
    E("cache-control", "public, max-age=31536000"),
    E("content-encoding", "br"),
    E("content-encoding", "gzip"),
    E("content-type", "application/dns-message"),
    E("content-type", "application/javascript"),
    E("content-type", "application/json"),
    E("content-type", "application/x-www-form-urlencoded"),
    E("content-type", "image/gif"),
    E("content-type", "image/jpeg"),
    E("content-type", "image/png"),
    E("content-type", "text/css"),
    E("content-type", "text/html; charset=utf-8"),
    E("content-type", "text/plain"),
    E("content-type", "text/plain;charset=utf-8"),
    E("range", "bytes=0-"),
    E("strict-transport-security", "max-age=31536000"),
    E("strict-transport-security", "max-age=31536000; includesubdomains"),
    E("strict-transport-security", "max-age=31536000; includesubdomains; preload"),
    E("vary", "accept-encoding"),
    E("vary", "origin"),
    E("x-content-type-options", "nosniff"),
    E("x-xss-protection", "1; mode=block"),
    E(":status", "100"),
    E(":status", "204"),
    E(":status", "206"),
    E(":status", "302"),
    E(":status", "400"),
    E(":status", "403"),
    E(":status", "421"),
    E(":status", "425"),
    E(":status", "500"),
    E("accept-language", ""),
    E("access-control-allow-credentials", "FALSE"),
    E("access-control-allow-credentials", "TRUE"),
    E("access-control-allow-headers", "*"),
    E("access-control-allow-methods", "get"),
    E("access-control-allow-methods", "get, post, options"),
    E("access-control-allow-methods", "options"),
    E("access-control-expose-headers", "content-length"),
    E("access-control-request-headers", "content-type"),
    E("access-control-request-method", "get"),
    E("access-control-request-method", "post"),
    E("alt-svc", "clear"),
    E("authorization", ""),
    E("content-security-policy", "script-src 'none'; object-src 'none'; base-uri 'none'"),
    E("early-data", "1"),
    E("expect-ct", ""),
    E("forwarded", ""),
    E("if-range", ""),
    E("origin", ""),
    E("purpose", "prefetch"),
    E("server", ""),
    E("timing-allow-origin", "*"),
    E("upgrade-insecure-requests", "1"),
    E("user-agent", ""),
    E("x-forwarded-for", ""),
    E("x-frame-options", "deny"),
    E("x-frame-options", "sameorigin"),
};
_Static_assert(ARRAY_LEN(fields) == 99, "RFC 9204, appendix A");

enum { OUR_TABLE = 4096, ENTRY = 32, MAX_INSTRUCTION = 128 * 1024 };

/**
 * Free the tables and buffers of a decoder.
 * @param d (QpDecoder*)
 * @return (void)
 */
void qpack_decoder_free(QpDecoder* d) {
    hp_table_free(&d->t);
    buf_free(&d->in);
    buf_free(&d->out);
}

/**
 * Free the tables and buffers of an encoder.
 * @param e (QpEncoder*)
 * @return (void)
 */
void qpack_encoder_free(QpEncoder* e) {
    hp_table_free(&e->t);
    buf_free(&e->in);
    buf_free(&e->out);
}

/**
 * Return the entry with an absolute index.
 * @param t (const HpTable*)
 * @param inserted (u64) entries so far
 * @param i (u64)
 * @return (const HpEntry*) NULL when it is gone or was never there
 */
static const HpEntry* entry(const HpTable* t, u64 inserted, u64 i) {
    return i < inserted && inserted - 1 - i < t->n ? hp_table_at(t, (size_t)(inserted - 1 - i))
                                                   : NULL;
}

/**
 * Add an entry to the table of the decoder.
 * @param d (QpDecoder*)
 * @param name (Str)
 * @param value (Str)
 * @return (bool) false when it is larger than the table
 */
static bool insert(QpDecoder* d, Str name, Str value) {
    if (name.n + value.n + ENTRY > d->t.max)
        return false;
    hp_table_add(&d->t, name, value);
    d->inserted++;
    return true;
}

/**
 * Tell why a number could not be read.
 * @param p (const u8*) where hp_get_int stopped
 * @param e (const u8*)
 * @return (int) 0 it is cut off, -1 it is too long
 */
static int unread(const u8* p, const u8* e) { return p < e ? -1 : 0; }

/**
 * Step over a string without decoding it.
 * @param p (const u8**)
 * @param e (const u8*)
 * @param prefix (int) as for hp_get_str
 * @return (int) 1 done, 0 it is cut off, -1 not allowed
 */
static int skip_str(const u8** p, const u8* e, int prefix) {
    u64 n;
    if (!hp_get_int(p, e, prefix, &n))
        return unread(*p, e);
    if (n > MAX_INSTRUCTION)
        return -1;
    if (n > (u64)(e - *p))
        return 0;
    *p += n;
    return 1;
}

/**
 * Insert an entry whose value, and perhaps its name, is written out, once all of it is there.
 * @param d (QpDecoder*)
 * @param p (const u8**)
 * @param e (const u8*)
 * @param tmp (Buf[2])
 * @return (int) 1 done, 0 it is cut off, -1 not allowed
 */
static int insertion(QpDecoder* d, const u8** p, const u8* e, Buf tmp[2]) {
    u8 b               = **p;
    const HpEntry* old = NULL;
    u64 i;
    Str name, value;
    if (b & 0x80) {
        if (!hp_get_int(p, e, 6, &i))
            return unread(*p, e);
        old = b & 0x40          ? i < ARRAY_LEN(fields) ? &fields[i] : NULL
              : i < d->inserted ? entry(&d->t, d->inserted, d->inserted - 1 - i)
                                : NULL;
        if (!old)
            return -1;
        name = old->name;
    }
    const u8* end = *p;
    int r         = old ? 1 : skip_str(&end, e, 5);
    if (r > 0)
        r = skip_str(&end, e, 7);
    if (r <= 0)
        return r;
    if ((!old && !hp_get_str(p, e, 5, &tmp[0], &name)) || !hp_get_str(p, e, 7, &tmp[1], &value))
        return -1;
    return insert(d, name, value) ? 1 : -1;
}

/**
 * Carry out one instruction of the server's encoder (RFC 9204, 4.3).
 * @param d (QpDecoder*)
 * @param p (const u8**)
 * @param e (const u8*)
 * @param tmp (Buf[2])
 * @return (int) 1 done, 0 it is cut off, -1 not allowed
 */
static int instruction(QpDecoder* d, const u8** p, const u8* e, Buf tmp[2]) {
    u8 b = **p;
    u64 i;
    if (b & 0xc0)
        return insertion(d, p, e, tmp);
    if (!hp_get_int(p, e, 5, &i))
        return unread(*p, e);
    if (b & 0x20) {
        if (i > d->limit)
            return -1;
        hp_table_resize(&d->t, (size_t)i);
        return 1;
    }
    const HpEntry* old = i < d->inserted ? entry(&d->t, d->inserted, d->inserted - 1 - i) : NULL;
    return old && insert(d, old->name, old->value) ? 1 : -1;
}

/**
 * Take a piece of the stream with the instructions of the server's encoder.
 * @param d (QpDecoder*)
 * @param in (Str)
 * @return (bool) false is an error of the connection
 */
bool qpack_instructions(QpDecoder* d, Str in) {
    Buf tmp[2] = {0};
    int r      = 1;
    size_t off = 0;
    u64 before = d->inserted;
    buf_puts(&d->in, in);
    while (r > 0 && off < d->in.n) {
        const u8 *p = (const u8*)d->in.p + off, *e = (const u8*)d->in.p + d->in.n;
        r = instruction(d, &p, e, tmp);
        if (r > 0)
            off = (size_t)(p - (const u8*)d->in.p);
    }
    if (off) {
        memmove(d->in.p, d->in.p + off, d->in.n - off);
        d->in.n -= off;
    }
    buf_free(&tmp[0]);
    buf_free(&tmp[1]);
    if (d->inserted > before) {
        hp_put_int(&d->out, 0, 6, d->inserted - d->told);
        d->told = d->inserted;
    }
    return r >= 0 && d->in.n <= MAX_INSTRUCTION;
}

/**
 * Read what stands before the fields: how many entries they need, and where they count from.
 * @param d (const QpDecoder*)
 * @param p (const u8**)
 * @param e (const u8*)
 * @param need (u64*)
 * @param base (u64*)
 * @return (bool)
 */
static bool take_prefix(const QpDecoder* d, const u8** p, const u8* e, u64* need, u64* base) {
    u64 n, delta, entries = d->limit / ENTRY, full = 2 * entries;
    if (!hp_get_int(p, e, 8, &n) || *p >= e)
        return false;
    bool minus = **p & 0x80;
    if (!hp_get_int(p, e, 7, &delta))
        return false;
    *need = 0;
    if (n) {
        if (n > full)
            return false;
        u64 most = d->inserted + entries, v = most / full * full + n - 1;
        if (v > most) {
            if (v <= full)
                return false;
            v -= full;
        }
        if (!v)
            return false;
        *need = v;
    }
    if (minus && delta >= *need)
        return false;
    *base = minus ? *need - delta - 1 : *need + delta;
    return true;
}

/**
 * Find what a field refers to.
 * @param d (const QpDecoder*)
 * @param fixed (bool) in the table of the standard
 * @param after (bool) counted from the base upwards
 * @param i (u64)
 * @param need (u64)
 * @param base (u64)
 * @return (const HpEntry*) NULL when it is not allowed
 */
static const HpEntry* refer(const QpDecoder* d, bool fixed, bool after, u64 i, u64 need, u64 base) {
    if (fixed)
        return i < ARRAY_LEN(fields) ? &fields[i] : NULL;
    if (!after && i >= base)
        return NULL;
    u64 at = after ? base + i : base - 1 - i;
    return at < need ? entry(&d->t, d->inserted, at) : NULL;
}

/**
 * Decode one field (RFC 9204, 4.5).
 * @param d (const QpDecoder*)
 * @param p (const u8**)
 * @param e (const u8*)
 * @param need (u64)
 * @param base (u64)
 * @param tmp (Buf[2])
 * @param f (HpEntry*) borrowed
 * @return (bool)
 */
static bool take_field(const QpDecoder* d, const u8** p, const u8* e, u64 need, u64 base,
                       Buf tmp[2], HpEntry* f) {
    u8 b = **p;
    u64 i;
    const HpEntry* old;
    if (b & 0x80 || (b & 0xf0) == 0x10) {
        bool after = !(b & 0x80);
        if (!hp_get_int(p, e, after ? 4 : 6, &i) ||
            !(old = refer(d, !after && (b & 0x40), after, i, need, base)))
            return false;
        *f = *old;
        return true;
    }
    if (b & 0x40 || !(b & 0x20)) {
        bool after = !(b & 0x40);
        if (!hp_get_int(p, e, after ? 3 : 4, &i) ||
            !(old = refer(d, !after && (b & 0x10), after, i, need, base)))
            return false;
        f->name = old->name;
    } else if (!hp_get_str(p, e, 3, &tmp[0], &f->name))
        return false;
    return hp_get_str(p, e, 7, &tmp[1], &f->value);
}

/**
 * Decode the fields of a request or answer.
 * @param d (QpDecoder*)
 * @param stream (u64) its id, for the word to the server that its entries are no longer in use
 * @param block (Str)
 * @param out (Headers*)
 * @param too_big (bool*) out has only a part of them
 * @return (int) 1 done, 0 entries are missing that will come, -1 malformed
 */
int qpack_decode(QpDecoder* d, u64 stream, Str block, Headers* out, bool* too_big) {
    const u8 *p = (const u8*)block.p, *e = p + block.n;
    u64 need, base;
    Buf tmp[2]   = {0};
    size_t total = 0;
    bool ok      = true;
    *too_big     = false;
    if (!block.n || !take_prefix(d, &p, e, &need, &base))
        return -1;
    if (need > d->inserted)
        return 0;
    while (ok && p < e) {
        HpEntry f = {0};
        ok        = take_field(d, &p, e, need, base, tmp, &f);
        total += f.name.n + f.value.n + ENTRY;
        if (total > MAX_HEAD_BYTES || out->n >= MAX_HEADERS)
            *too_big = true;
        else if (ok)
            headers_add(out, f.name, f.value);
    }
    buf_free(&tmp[0]);
    buf_free(&tmp[1]);
    if (ok && need)
        hp_put_int(&d->out, 0x80, 7, stream);
    return ok ? 1 : -1;
}

/**
 * Use a table for what we send, now that the server has said how large it may be.
 * @param e (QpEncoder*)
 * @param peer_max (u64)
 * @return (void)
 */
void qpack_limit(QpEncoder* e, u64 peer_max) {
    e->peer_max = (size_t)MIN(peer_max, (u64)1 << 30);
    size_t max  = MIN(e->peer_max, (size_t)OUR_TABLE);
    if (max <= ENTRY || e->t.max)
        return;
    hp_table_resize(&e->t, max);
    hp_put_int(&e->out, 0x20, 5, max);
}

/**
 * Take a piece of the stream of the server's decoder: which entries it has.
 * @param e (QpEncoder*)
 * @param in (Str)
 * @return (bool) false is an error of the connection
 */
bool qpack_told(QpEncoder* e, Str in) {
    size_t off = 0;
    bool ok    = true;
    buf_puts(&e->in, in);
    while (ok && off < e->in.n) {
        const u8 *start = (const u8*)e->in.p + off, *p = start, *end = (const u8*)e->in.p + e->in.n;
        bool count = !(*p & 0xc0);
        u64 n;
        if (!hp_get_int(&p, end, *start & 0x80 ? 7 : 6, &n)) {
            ok = end - start < 8;
            break;
        }
        off += (size_t)(p - start);
        if (count) {
            ok = n && n <= e->inserted - e->known;
            e->known += ok ? n : 0;
        }
    }
    memmove(e->in.p, e->in.p + off, e->in.n - off);
    e->in.n -= off;
    return ok;
}

/**
 * Append one field.
 * @param e (QpEncoder*)
 * @param name (Str) in lower case
 * @param value (Str)
 * @param sensitive (bool) never put into a table
 * @param need (u64*) grows to the entries that the fields refer to
 * @param out (Buf*)
 * @return (void)
 */
void qpack_encode(QpEncoder* e, Str name, Str value, bool sensitive, u64* need, Buf* out) {
    size_t at = ARRAY_LEN(fields);
    for (size_t i = 0; i < ARRAY_LEN(fields); i++)
        if (str_eq(fields[i].name, name)) {
            if (!sensitive && str_eq(fields[i].value, value)) {
                hp_put_int(out, 0xc0, 6, i);
                return;
            }
            at = MIN(at, i);
        }
    bool there = false;
    for (u64 i = 0; !sensitive && !there && i < e->inserted; i++) {
        const HpEntry* old = entry(&e->t, e->inserted, i);
        there              = str_eq(old->name, name) && str_eq(old->value, value);
        if (there && i < e->known) {
            hp_put_int(out, 0x80, 6, e->known - 1 - i);
            *need = MAX(*need, i + 1);
            return;
        }
    }
    if (at < ARRAY_LEN(fields))
        hp_put_int(out, sensitive ? 0x70 : 0x50, 4, at);
    else
        hp_put_str(out, sensitive ? 0x30 : 0x20, 3, name);
    hp_put_str(out, 0, 7, value);
    if (there || sensitive || e->t.size + name.n + value.n + ENTRY > e->t.max ||
        name.n + value.n + ENTRY > e->t.max / 4)
        return;
    if (at < ARRAY_LEN(fields))
        hp_put_int(&e->out, 0xc0, 6, at);
    else
        hp_put_str(&e->out, 0x40, 5, name);
    hp_put_str(&e->out, 0, 7, value);
    hp_table_add(&e->t, name, value);
    e->inserted++;
}

/**
 * Append what stands before the fields.
 * @param e (const QpEncoder*) as it was while they were encoded: known has not changed since
 * @param need (u64)
 * @param out (Buf*)
 * @return (void)
 */
void qpack_prefix(const QpEncoder* e, u64 need, Buf* out) {
    u64 full = 2 * (u64)(e->peer_max / ENTRY);
    hp_put_int(out, 0, 8, need ? need % full + 1 : 0);
    hp_put_int(out, 0, 7, need ? e->known - need : 0);
}
