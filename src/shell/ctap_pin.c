#include "cbor.h"
#include "ctap.h"
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/hmac.h>
#include <openssl/kdf.h>
#include <openssl/param_build.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#define BLOCK 16

/**
 * Hash bytes.
 * @param s (Str)
 * @param out (u8[32])
 * @return (void)
 */
void sha256(Str s, u8 out[32]) { SHA256((const u8*)s.p, s.n, out); }

/**
 * Compute HMAC-SHA-256.
 * @param key (Str)
 * @param data (Str)
 * @param out (u8[32])
 * @return (void)
 */
void hmac256(Str key, Str data, u8 out[32]) {
    u32 n = 0;
    HMAC(EVP_sha256(), key.p, (int)key.n, (const u8*)data.p, data.n, out, &n);
}

/**
 * Turn an input of prf into a salt, which no site can choose freely.
 * @param input (Str)
 * @param out (u8[32])
 * @return (void)
 */
void prf_salt(Str input, u8 out[32]) {
    static const char name[] = "WebAuthn PRF";
    Buf b                    = {0};
    buf_put(&b, name, sizeof name);
    buf_puts(&b, input);
    sha256(buf_str(&b), out);
    buf_free(&b);
}

/**
 * Make a key pair on P-256.
 * @return (EVP_PKEY*)
 */
EVP_PKEY* ec_new(void) { return EVP_PKEY_Q_keygen(NULL, NULL, "EC", "P-256"); }

/**
 * Return the public point of a key.
 * @param key (EVP_PKEY*)
 * @param xy (u8[64])
 * @return (void)
 */
void ec_point(EVP_PKEY* key, u8 xy[64]) {
    u8 full[65] = {0};
    size_t n    = 0;
    EVP_PKEY_get_octet_string_param(key, OSSL_PKEY_PARAM_PUB_KEY, full, sizeof full, &n);
    memcpy(xy, full + 1, 64);
}

/**
 * Make a public key of a point.
 * @param xy (const u8[64])
 * @return (EVP_PKEY*) NULL when it is not on the curve
 */
EVP_PKEY* ec_from_point(const u8 xy[64]) {
    u8 full[65]  = {4};
    char curve[] = "P-256";
    memcpy(full + 1, xy, 64);
    OSSL_PARAM p[] = {OSSL_PARAM_construct_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME, curve, 0),
                      OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY, full, sizeof full),
                      OSSL_PARAM_construct_end()};

    EVP_PKEY* key     = NULL;
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
    if (EVP_PKEY_fromdata_init(ctx) != 1 ||
        EVP_PKEY_fromdata(ctx, &key, EVP_PKEY_PUBLIC_KEY, p) != 1)
        key = NULL;
    EVP_PKEY_CTX_free(ctx);
    EVP_PKEY_CTX* check = key ? EVP_PKEY_CTX_new_from_pkey(NULL, key, NULL) : NULL;
    if (check && EVP_PKEY_public_check(check) != 1) {
        EVP_PKEY_free(key);
        key = NULL;
    }
    EVP_PKEY_CTX_free(check);
    return key;
}

/**
 * Write a public key as COSE has it.
 * @param b (Buf*)
 * @param alg (int)
 * @param xy (const u8[64])
 * @return (void)
 */
void cose_put(Buf* b, int alg, const u8 xy[64]) {
    enum { KTY = 1, ALG = 3, CRV = -1, X = -2, Y = -3, EC2 = 2, P256 = 1 };

    cbor_map(b, 5);
    cbor_int(b, KTY);
    cbor_int(b, EC2);
    cbor_int(b, ALG);
    cbor_int(b, alg);
    cbor_int(b, CRV);
    cbor_int(b, P256);
    cbor_int(b, X);
    cbor_bytes(b, str_n((const char*)xy, 32));
    cbor_int(b, Y);
    cbor_bytes(b, str_n((const char*)xy + 32, 32));
}

/**
 * Read a public key on P-256.
 * @param cose (Str)
 * @param xy (u8[64])
 * @return (bool)
 */
bool cose_point(Str cose, u8 xy[64]) {
    const Cbor map = cbor_read(cose), x = cbor_get(&map, -2), y = cbor_get(&map, -3);
    if (x.kind != CB_BYTES || y.kind != CB_BYTES || x.s.n != 32 || y.s.n != 32)
        return false;
    memcpy(xy, x.s.p, 32);
    memcpy(xy + 32, y.s.p, 32);
    return true;
}

/**
 * Derive one of the two keys of protocol two.
 * @param z (const u8[32]) the shared secret
 * @param info (const char*)
 * @param out (u8[32])
 * @return (bool)
 */
static bool derive(const u8 z[32], const char* info, u8 out[32]) {
    u8 salt[32]       = {0};
    size_t n          = 32;
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, NULL);
    const bool ok     = ctx && EVP_PKEY_derive_init(ctx) == 1 &&
                    EVP_PKEY_CTX_set_hkdf_md(ctx, EVP_sha256()) == 1 &&
                    EVP_PKEY_CTX_set1_hkdf_salt(ctx, salt, sizeof salt) == 1 &&
                    EVP_PKEY_CTX_set1_hkdf_key(ctx, z, 32) == 1 &&
                    EVP_PKEY_CTX_add1_hkdf_info(ctx, (const u8*)info, (int)strlen(info)) == 1 &&
                    EVP_PKEY_derive(ctx, out, &n) == 1;
    EVP_PKEY_CTX_free(ctx);
    return ok;
}

/**
 * Agree on keys with the other side.
 * @param k (PinKeys*)
 * @param protocol (int) 1 or 2
 * @param mine (EVP_PKEY*)
 * @param theirs (const u8[64])
 * @return (bool)
 */
bool pin_agree(PinKeys* k, int protocol, EVP_PKEY* mine, const u8 theirs[64]) {
    u8 z[32];
    size_t n          = sizeof z;
    EVP_PKEY* other   = ec_from_point(theirs);
    EVP_PKEY_CTX* ctx = other && mine ? EVP_PKEY_CTX_new(mine, NULL) : NULL;
    bool ok = ctx && EVP_PKEY_derive_init(ctx) == 1 && EVP_PKEY_derive_set_peer(ctx, other) == 1 &&
              EVP_PKEY_derive(ctx, z, &n) == 1 && n == sizeof z;
    EVP_PKEY_CTX_free(ctx);
    EVP_PKEY_free(other);
    k->protocol = protocol;
    if (ok && protocol == 1) {
        SHA256(z, sizeof z, k->aes);
        memcpy(k->mac, k->aes, sizeof k->mac);
    } else if (ok)
        ok = derive(z, "CTAP2 HMAC key", k->mac) && derive(z, "CTAP2 AES key", k->aes);
    OPENSSL_cleanse(z, sizeof z);
    return ok;
}

/**
 * Run AES-256-CBC over whole blocks.
 * @param key (const u8*)
 * @param iv (const u8*)
 * @param data (Str)
 * @param seal (bool)
 * @param out (Buf*)
 * @return (bool)
 */
static bool cbc(const u8* key, const u8* iv, Str data, bool seal, Buf* out) {
    int n = 0, last = 0;
    EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
    buf_reserve(out, data.n + BLOCK);
    u8* to        = (u8*)out->p + out->n;
    const bool ok = data.n % BLOCK == 0 && data.n &&
                    EVP_CipherInit_ex(c, EVP_aes_256_cbc(), NULL, key, iv, seal) == 1 &&
                    EVP_CIPHER_CTX_set_padding(c, 0) == 1 &&
                    EVP_CipherUpdate(c, to, &n, (const u8*)data.p, (int)data.n) == 1 &&
                    EVP_CipherFinal_ex(c, to + n, &last) == 1;
    EVP_CIPHER_CTX_free(c);
    if (ok)
        out->n += (size_t)(n + last);
    return ok;
}

/**
 * Encrypt for the other side.
 * @param k (const PinKeys*)
 * @param data (Str)
 * @param out (Buf*)
 * @return (bool)
 */
bool pin_seal(const PinKeys* k, Str data, Buf* out) {
    u8 iv[BLOCK] = {0};
    if (k->protocol == 2) {
        if (RAND_bytes(iv, sizeof iv) != 1)
            return false;
        buf_put(out, iv, sizeof iv);
    }
    return cbc(k->aes, iv, data, true, out);
}

/**
 * Decrypt what the other side has sent.
 * @param k (const PinKeys*)
 * @param data (Str)
 * @param out (Buf*)
 * @return (bool)
 */
bool pin_unseal(const PinKeys* k, Str data, Buf* out) {
    u8 iv[BLOCK] = {0};
    if (k->protocol == 2) {
        if (data.n < BLOCK)
            return false;
        memcpy(iv, data.p, BLOCK);
        data = str_sub(data, BLOCK, data.n);
    }
    return cbc(k->aes, iv, data, false, out);
}

/**
 * Append the proof that we know a key.
 * @param protocol (int)
 * @param key (Str)
 * @param data (Str)
 * @param out (Buf*)
 * @return (void)
 */
void pin_mac(int protocol, Str key, Str data, Buf* out) {
    u8 mac[32];
    hmac256(key, data, mac);
    buf_put(out, mac, protocol == 1 ? 16 : 32);
}
