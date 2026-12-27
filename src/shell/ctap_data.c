#include "cbor.h"
#include "ctap.h"
#include <openssl/core_names.h>
#include <openssl/param_build.h>
#include <openssl/x509.h>

enum { HASH = 32, HEAD = 37, AAGUID = 16 };

/**
 * Take authenticator data apart.
 * @param s (Str)
 * @param out (AuthData*) borrows from s
 * @return (bool)
 */
bool authdata_read(Str s, AuthData* out) {
    *out = (AuthData){0};
    if (s.n < HEAD)
        return false;
    out->flags = (u8)s.p[HASH];
    Str rest   = str_sub(s, HEAD, s.n);
    Cbor c;
    if (out->flags & AUTH_AT) {
        if (rest.n < AAGUID + 2)
            return false;
        const size_t n = (size_t)(u8)rest.p[AAGUID] << 8 | (u8)rest.p[AAGUID + 1];
        out->aaguid    = str_sub(rest, 0, AAGUID);
        rest           = str_sub(rest, AAGUID + 2, rest.n);
        if (!n || n > 1023 || rest.n < n)
            return false;
        out->id = str_sub(rest, 0, n);
        rest    = str_sub(rest, n, rest.n);
        if (!cbor_next(&rest, &c) || c.kind != CB_MAP)
            return false;
        out->cose = c.all;
    }
    if (out->flags & AUTH_ED) {
        if (!cbor_next(&rest, &c) || c.kind != CB_MAP)
            return false;
        out->ext = c.all;
    }
    return !rest.n;
}

/**
 * Write the beginning of authenticator data.
 * @param b (Buf*)
 * @param rp (Str)
 * @param flags (u8) AUTH_*
 * @param count (u32)
 * @return (void)
 */
void authdata_put(Buf* b, Str rp, u8 flags, u32 count) {
    u8 hash[HASH];
    sha256(rp, hash);
    buf_put(b, hash, sizeof hash);
    buf_putc(b, (char)flags);
    for (int i = 3; i >= 0; i--)
        buf_putc(b, (char)(count >> (8 * i)));
}

/**
 * Append a new credential to authenticator data.
 * @param b (Buf*)
 * @param aaguid (const u8[AAGUID])
 * @param id (Str)
 * @param cose (Str)
 * @return (void)
 */
void authdata_put_key(Buf* b, const u8 aaguid[AAGUID], Str id, Str cose) {
    buf_put(b, aaguid, AAGUID);
    buf_putc(b, (char)(id.n >> 8));
    buf_putc(b, (char)id.n);
    buf_puts(b, id);
    buf_puts(b, cose);
}

/**
 * Append an RSA key as SubjectPublicKeyInfo.
 * @param map (const Cbor*) as COSE has it
 * @param out (Buf*)
 * @return (void)
 */
static void put_rsa(const Cbor* map, Buf* out) {
    const Cbor n = cbor_get(map, -1), e = cbor_get(map, -2);
    if (n.kind != CB_BYTES || e.kind != CB_BYTES || n.s.n > 1024 || e.s.n > 8 || !n.s.n || !e.s.n)
        return;
    BIGNUM *bn            = BN_bin2bn((const u8*)n.s.p, (int)n.s.n, NULL),
           *be            = BN_bin2bn((const u8*)e.s.p, (int)e.s.n, NULL);
    OSSL_PARAM_BLD* build = OSSL_PARAM_BLD_new();
    OSSL_PARAM* p         = NULL;
    EVP_PKEY* key         = NULL;
    EVP_PKEY_CTX* ctx     = EVP_PKEY_CTX_new_from_name(NULL, "RSA", NULL);
    u8* der               = NULL;
    if (OSSL_PARAM_BLD_push_BN(build, OSSL_PKEY_PARAM_RSA_N, bn) == 1 &&
        OSSL_PARAM_BLD_push_BN(build, OSSL_PKEY_PARAM_RSA_E, be) == 1)
        p = OSSL_PARAM_BLD_to_param(build);
    if (p && EVP_PKEY_fromdata_init(ctx) == 1 &&
        EVP_PKEY_fromdata(ctx, &key, EVP_PKEY_PUBLIC_KEY, p) == 1) {
        const int len = i2d_PUBKEY(key, &der);
        if (len > 0)
            buf_put(out, der, (size_t)len);
        OPENSSL_free(der);
    }
    EVP_PKEY_free(key);
    EVP_PKEY_CTX_free(ctx);
    OSSL_PARAM_free(p);
    OSSL_PARAM_BLD_free(build);
    BN_free(bn);
    BN_free(be);
}

/**
 * Append a public key as SubjectPublicKeyInfo; nothing when its kind is not one of the three that
 * browsers have to know.
 * @param cose (Str)
 * @param alg (i32)
 * @param out (Buf*)
 * @return (void)
 */
static void put_spki(Str cose, i32 alg, Buf* out) {
    static const u8 p256[] = {0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2a, 0x86, 0x48,
                              0xce, 0x3d, 0x02, 0x01, 0x06, 0x08, 0x2a, 0x86, 0x48,
                              0xce, 0x3d, 0x03, 0x01, 0x07, 0x03, 0x42, 0x00, 0x04};
    static const u8 ed[] = {0x30, 0x2a, 0x30, 0x05, 0x06, 0x03, 0x2b, 0x65, 0x70, 0x03, 0x21, 0x00};

    const Cbor map = cbor_read(cose), x = cbor_get(&map, -2);
    u8 xy[64];
    if (alg == -7 && cose_point(cose, xy)) {
        buf_put(out, p256, sizeof p256);
        buf_put(out, xy, sizeof xy);
    } else if (alg == -8 && x.kind == CB_BYTES && x.s.n == 32) {
        buf_put(out, ed, sizeof ed);
        buf_puts(out, x.s);
    } else if (alg == -257)
        put_rsa(&map, out);
}

/**
 * Fill in what create() gives back.
 * @param r (AuthnAnswer*)
 * @param data (Str) the authenticator data of a new credential
 * @return (bool)
 */
bool answer_made(AuthnAnswer* r, Str data) {
    AuthData a;
    if (!authdata_read(data, &a) || !a.id.n)
        return false;
    const Cbor map = cbor_read(a.cose), alg = cbor_get(&map, 3);
    if (alg.kind != CB_NEG && alg.kind != CB_UINT)
        return false;
    Buf spki = {0}, object = {0};
    r->alg  = (i32)CLAMP(alg.n, INT32_MIN, INT32_MAX);
    r->id   = arena_str(&r->mem, a.id);
    r->auth = arena_str(&r->mem, data);
    memset((char*)r->auth.p + (a.aaguid.p - data.p), 0, AAGUID);
    put_spki(a.cose, r->alg, &spki);
    r->spki = arena_str(&r->mem, buf_str(&spki));
    cbor_map(&object, 3);
    cbor_text(&object, "fmt");
    cbor_text(&object, "none");
    cbor_text(&object, "attStmt");
    cbor_map(&object, 0);
    cbor_text(&object, "authData");
    cbor_bytes(&object, r->auth);
    r->object = arena_str(&r->mem, buf_str(&object));
    buf_free(&spki);
    buf_free(&object);
    return true;
}
