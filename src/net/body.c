#include "http.h"
#include "image.h"
#include <openssl/evp.h>

typedef struct Codings {
    u8 id[8];
    int n;
    bool unknown;
} Codings;

enum { C_GZIP = 1, C_DEFLATE, C_BR, C_ZSTD };

/**
 * Record one Content-Encoding token in the Codings; an unlisted or ninth one sets unknown.
 * @param ud (void*)
 * @param v (Str)
 * @return (void)
 */
static void coding_cb(void* ud, Str v) {
    Codings* c = ud;

    static const struct {
        const char* name;
        u8 id;
    } tab[] = {{"gzip", C_GZIP},
               {"x-gzip", C_GZIP},
               {"deflate", C_DEFLATE},
               {"br", C_BR},
               {"zstd", C_ZSTD}};

    if (!v.n || str_ieq(v, S("identity")))
        return;
    for (size_t i = 0; i < ARRAY_LEN(tab); i++)
        if (str_ieq(v, str_c(tab[i].name))) {
            if (c->n < 8)
                c->id[c->n++] = tab[i].id;
            else
                c->unknown = true;
            return;
        }
    c->unknown = true;
}

/**
 * Collect the content codings of a response in the order they were applied.
 * @param h (const Headers*)
 * @return (Codings)
 */
static Codings codings(const Headers* h) {
    Codings c = {0};
    headers_split(h, S("Content-Encoding"), coding_cb, &c);
    return c;
}

/**
 * Tell whether body_decode would change the body; unknown codings pass through untouched.
 * @param h (const Headers*)
 * @return (bool)
 */
bool body_encoded(const Headers* h) {
    Codings c = codings(h);
    return c.n && !c.unknown;
}

/**
 * Undo one coding, appending to out; false on damage or output over MAX_BODY_BUFFER.
 * @param id (int)
 * @param in (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool decode_one(int id, Str in, Buf* out) {
    size_t room = MAX_BODY_BUFFER;
    switch (id) {
    case C_GZIP:
        return inflate_gzip(in, out, room);
    case C_BR:
        return brotli_decode(in, out, room);
    case C_ZSTD:
        return zstd_decode(in, out, room);
    default:
        if (inflate_zlib(in, out, room))
            return true;
        out->n = 0;
        return inflate_raw(in, out, room);
    }
}

/**
 * Undo all Content-Encodings into out; false on damage, with out holding what decoded so far.
 * @param h (const Headers*)
 * @param in (Str)
 * @param out (Buf*)
 * @param decoded (bool*)
 * @return (bool)
 */
bool body_decode(const Headers* h, Str in, Buf* out, bool* decoded) {
    Codings c = codings(h);
    *decoded  = false;
    if (!c.n || c.unknown || !in.n)
        return true;
    Buf cur = {0};
    for (int i = c.n - 1; i >= 0; i--) {
        Buf next = {0};
        bool ok  = decode_one(c.id[i], i == c.n - 1 ? in : buf_str(&cur), &next);
        buf_free(&cur);
        cur = next;
        if (!ok) {
            *out = cur;
            return false;
        }
    }
    *out     = cur;
    *decoded = true;
    return true;
}

/**
 * Write the first bytes of the SHA-256 of s as hex; out needs 2 * bytes + 1 chars.
 * @param s (Str)
 * @param bytes (size_t)
 * @param out (char*)
 * @return (void)
 */
void sha256_hex(Str s, size_t bytes, char* out) {
    u8 d[EVP_MAX_MD_SIZE];
    unsigned n = 0;
    EVP_Digest(s.p ? s.p : "", s.n, d, &n, EVP_sha256(), NULL);
    for (size_t i = 0; i < bytes; i++) {
        out[2 * i]     = "0123456789abcdef"[d[i] >> 4];
        out[2 * i + 1] = "0123456789abcdef"[d[i] & 15];
    }
    out[2 * bytes] = 0;
}

/**
 * Take the next item of a known algorithm: strength 1..3, negative when its digest is broken.
 * @param rest (Str*)
 * @param strength (int*)
 * @param want (u8[64])
 * @return (bool)
 */
static bool sri_item(Str* rest, int* strength, u8 want[64]) {
    static const struct {
        const char* p;
        size_t len;
    } alg[] = {{"sha256-", 32}, {"sha384-", 48}, {"sha512-", 64}};

    for (;;) {
        while (rest->n && ch_ws(rest->p[0]))
            *rest = str_sub(*rest, 1, rest->n);
        if (!rest->n)
            return false;
        size_t e = 0;
        while (e < rest->n && !ch_ws(rest->p[e]))
            e++;
        Str it      = str_sub(*rest, 0, e);
        *rest       = str_sub(*rest, e, rest->n);
        ptrdiff_t q = str_find_ch(it, '?');
        if (q >= 0)
            it.n = (size_t)q;
        for (int i = 0; i < 3; i++)
            if (it.n > 7 && str_ieq(str_sub(it, 0, 7), str_c(alg[i].p))) {
                Buf b64 = {0}, raw = {0};
                for (size_t k = 7; k < it.n; k++)
                    buf_putc(&b64, it.p[k] == '-' ? '+' : it.p[k] == '_' ? '/' : it.p[k]);
                bool ok = base64_decode_forgiving(buf_str(&b64), &raw) && raw.n == alg[i].len;
                memset(want, 0, 64);
                if (ok)
                    memcpy(want, raw.p, raw.n);
                *strength = ok ? i + 1 : -(i + 1);
                buf_free(&b64);
                buf_free(&raw);
                return true;
            }
    }
}

/**
 * Tell whether an integrity value holds at least one item with a known algorithm.
 * @param m (Str)
 * @return (bool)
 */
bool sri_has_metadata(Str m) {
    int s;
    u8 d[64];
    return sri_item(&m, &s, d);
}

/**
 * Compare bytes with an integrity value; false also when it holds no usable item.
 * @param m (Str)
 * @param bytes (Str)
 * @return (bool)
 */
bool net_digest_matches(Str m, Str bytes) { return sri_has_metadata(m) && sri_check(m, bytes); }

/**
 * Run SRI "do bytes match metadataList": only the strongest algorithm counts, no items means true.
 * @param m (Str)
 * @param body (Str)
 * @return (bool)
 */
bool sri_check(Str m, Str body) {
    int best = 0, s;
    u8 want[64], got[EVP_MAX_MD_SIZE];
    unsigned n;
    for (Str r = m; sri_item(&r, &s, want);)
        best = MAX(best, abs(s));
    if (!best)
        return true;
    EVP_Digest(body.p ? body.p : "", body.n, got, &n,
               best == 1   ? EVP_sha256()
               : best == 2 ? EVP_sha384()
                           : EVP_sha512(),
               NULL);
    for (Str r = m; sri_item(&r, &s, want);)
        if (s == best && memcmp(got, want, n) == 0)
            return true;
    return false;
}
