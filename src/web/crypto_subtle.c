#include "fetch.h"
#include "os.h"
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/param_build.h>
#include <openssl/rand.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>

WEB_EXPOSE(AesCbcParams, AesCtrParams, AesGcmParams, AesKeyGenParams, AesDerivedKeyParams,
           HmacKeyGenParams, HmacImportParams)
WEB_EXPOSE(RsaHashedKeyGenParams, RsaHashedImportParams, RsaPssParams, RsaOaepParams, EcdsaParams,
           EcKeyGenParams, EcKeyImportParams)
WEB_EXPOSE(EcdhKeyDeriveParams, HkdfParams, Pbkdf2Params, Algorithm, JsonWebKey)

typedef enum {
    A_SHA1,
    A_SHA256,
    A_SHA384,
    A_SHA512,
    A_CTR,
    A_CBC,
    A_GCM,
    A_KW,
    A_HMAC,
    A_RSASSA,
    A_PSS,
    A_OAEP,
    A_ECDSA,
    A_ECDH,
    A_ED25519,
    A_X25519,
    A_HKDF,
    A_PBKDF2,
    A_COUNT
} AlgId;

typedef enum {
    OP_DIGEST,
    OP_CRYPT,
    OP_SIGN,
    OP_GENERATE,
    OP_IMPORT,
    OP_DERIVE,
    OP_LENGTH,
    OP_WRAP,
    OP_COUNT
} OpId;

enum { NONE = -1, BARE = -2 };

#define NO {[OP_DIGEST] = NONE, NONE, NONE, NONE, NONE, NONE, NONE, NONE}
#define AES(params, wrap)                                                                          \
    {NONE, params, NONE, WDT_AesKeyGenParams, BARE, NONE, WDT_AesDerivedKeyParams, wrap}
#define SHA {BARE, NONE, NONE, NONE, NONE, NONE, NONE, NONE}
#define RSA_(crypt, sign)                                                                          \
    {NONE, crypt, sign, WDT_RsaHashedKeyGenParams, WDT_RsaHashedImportParams, NONE, NONE, NONE}

static const struct {
    const char* name;
    int op[OP_COUNT];
} algs[A_COUNT] = {
    [A_SHA1]    = {"SHA-1", SHA},
    [A_SHA256]  = {"SHA-256", SHA},
    [A_SHA384]  = {"SHA-384", SHA},
    [A_SHA512]  = {"SHA-512", SHA},
    [A_CTR]     = {"AES-CTR", AES(WDT_AesCtrParams, NONE)},
    [A_CBC]     = {"AES-CBC", AES(WDT_AesCbcParams, NONE)},
    [A_GCM]     = {"AES-GCM", AES(WDT_AesGcmParams, NONE)},
    [A_KW]      = {"AES-KW", AES(NONE, BARE)},
    [A_HMAC]    = {"HMAC",
                   {NONE, NONE, BARE, WDT_HmacKeyGenParams, WDT_HmacImportParams, NONE,
                    WDT_HmacImportParams, NONE}},
    [A_RSASSA]  = {"RSASSA-PKCS1-v1_5", RSA_(NONE, BARE)},
    [A_PSS]     = {"RSA-PSS", RSA_(NONE, WDT_RsaPssParams)},
    [A_OAEP]    = {"RSA-OAEP", RSA_(WDT_RsaOaepParams, NONE)},
    [A_ECDSA]   = {"ECDSA",
                   {NONE, NONE, WDT_EcdsaParams, WDT_EcKeyGenParams, WDT_EcKeyImportParams, NONE,
                    NONE, NONE}},
    [A_ECDH]    = {"ECDH",
                   {NONE, NONE, NONE, WDT_EcKeyGenParams, WDT_EcKeyImportParams,
                    WDT_EcdhKeyDeriveParams, NONE, NONE}},
    [A_ED25519] = {"Ed25519", {NONE, NONE, BARE, BARE, BARE, NONE, NONE, NONE}},
    [A_X25519]  = {"X25519", {NONE, NONE, NONE, BARE, BARE, WDT_EcdhKeyDeriveParams, NONE, NONE}},
    [A_HKDF]    = {"HKDF", {NONE, NONE, NONE, NONE, BARE, WDT_HkdfParams, BARE, NONE}},
    [A_PBKDF2]  = {"PBKDF2", {NONE, NONE, NONE, NONE, BARE, WDT_Pbkdf2Params, BARE, NONE}},
};

/**
 * Tell whether an AlgId is one of the AES modes.
 * @param a (int)
 * @return (bool)
 */
static bool is_aes(int a) { return a >= A_CTR && a <= A_KW; }

/**
 * Tell whether an AlgId is one of the RSA schemes.
 * @param a (int)
 * @return (bool)
 */
static bool is_rsa(int a) { return a >= A_RSASSA && a <= A_OAEP; }

/**
 * Tell whether an AlgId uses the NIST curves (ECDSA, ECDH).
 * @param a (int)
 * @return (bool)
 */
static bool is_ec(int a) { return a == A_ECDSA || a == A_ECDH; }

/**
 * Tell whether an AlgId is Ed25519 or X25519, whose JWK type is "OKP".
 * @param a (int)
 * @return (bool)
 */
static bool is_okp(int a) { return a == A_ED25519 || a == A_X25519; }

static const struct {
    const char *name, *group, *jws;
    int bytes;
} curves[] = {{"P-256", "prime256v1", "ES256", 32},
              {"P-384", "secp384r1", "ES384", 48},
              {"P-521", "secp521r1", "ES512", 66}};

/**
 * Return the OpenSSL digest for a hash AlgId.
 * @param hash (int)
 * @return (const EVP_MD*)
 */
static const EVP_MD* md_of(int hash) {
    return hash == A_SHA1     ? EVP_sha1()
           : hash == A_SHA256 ? EVP_sha256()
           : hash == A_SHA384 ? EVP_sha384()
                              : EVP_sha512();
}

/**
 * Return the output size of a hash in bits.
 * @param h (int)
 * @return (int)
 */
static int hash_bits(int h) {
    return h == A_SHA1 ? 160 : h == A_SHA256 ? 256 : h == A_SHA384 ? 384 : 512;
}

/**
 * Return the block size of a hash in bits, the default length of an HMAC key.
 * @param h (int)
 * @return (u32)
 */
static u32 block_bits(int h) { return h == A_SHA1 || h == A_SHA256 ? 512 : 1024; }

enum { K_PUBLIC, K_PRIVATE, K_SECRET };

enum {
    U_ENC    = 1,
    U_DEC    = 2,
    U_SIGN   = 4,
    U_VERIFY = 8,
    U_KEY    = 16,
    U_BITS   = 32,
    U_WRAP   = 64,
    U_UNWRAP = 128
};

static const char* const usage_names[] = {"encrypt",   "decrypt",    "sign",    "verify",
                                          "deriveKey", "deriveBits", "wrapKey", "unwrapKey"};

typedef struct Key {
    WebObj o;
    u8 type;
    bool extractable;
    int alg, hash, curve;
    u32 length, usages;
    u8* raw;
    size_t n;
    EVP_PKEY* pk;
    JSValue algorithm, usage_list;
} Key;

/**
 * Mark the cached algorithm and usages values.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void key_trace(JSTracer* t, void* p) {
    js_trace(t, ((Key*)p)->algorithm);
    js_trace(t, ((Key*)p)->usage_list);
}

/**
 * Wipe and free the key material of a collected CryptoKey.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void key_finalize(JSRuntime* rt, void* p) {
    Key* k = p;
    UNUSED(rt);
    if (k->raw)
        OPENSSL_clear_free(k->raw, k->n);
    EVP_PKEY_free(k->pk);
}

static JSValue key_clone(Web* to, void* self);
static bool key_save(Web* w, void* self, Buf* out);
static JSValue key_load(Web* to, WebIfaceId id, Str s);
WEB_CLASS(CryptoKey, .trace = key_trace, .finalize = key_finalize, .clone = key_clone,
          .save = key_save, .load = key_load);
#define KEY(i) ((Key*)w->a[i].p)

typedef struct Alg {
    int id, hash, curve;
    u32 length, modulus, iterations, salt_len, tag;
    bool has_length, has_tag;
    Str iv, label, aad, salt, info, exponent;
    Key* pub;
} Alg;

#define FAIL(name, ...) (ERR_clear_error(), web_fail(w, name, __VA_ARGS__))
#define BAD(name, ...) (FAIL(name, __VA_ARGS__), false)

/**
 * Copy a buffer source into the call's arena; "" when absent.
 * @param w (WCall*)
 * @param v (const WVal*)
 * @return (Str)
 */
static Str bytes_arg(WCall* w, const WVal* v) {
    return v->has ? arena_str(&w->ar, web_buffer_arg(v)) : S("");
}

/**
 * Copy the members of a parameter dictionary to out; *hash and *curve point to those still to
 * check.
 * @param w (WCall*)
 * @param ref (int)
 * @param d (const WVal*)
 * @param out (Alg*)
 * @param hash (const WVal**)
 * @param curve (const WVal**)
 * @return (void)
 */
static void read_params(WCall* w, int ref, const WVal* d, Alg* out, const WVal** hash,
                        const WVal** curve) {
    switch (ref) {
    case WDT_AesCtrParams:
        out->iv     = bytes_arg(w, &d[WD_AesCtrParams_counter]);
        out->length = d[WD_AesCtrParams_length].u;
        break;
    case WDT_AesCbcParams:
        out->iv = bytes_arg(w, &d[WD_AesCbcParams_iv]);
        break;
    case WDT_AesGcmParams:
        out->iv      = bytes_arg(w, &d[WD_AesGcmParams_iv]);
        out->aad     = bytes_arg(w, &d[WD_AesGcmParams_additionalData]);
        out->has_tag = d[WD_AesGcmParams_tagLength].has;
        out->tag     = out->has_tag ? d[WD_AesGcmParams_tagLength].u : 128;
        break;
    case WDT_AesKeyGenParams:
        out->length = d[WD_AesKeyGenParams_length].u;
        break;
    case WDT_AesDerivedKeyParams:
        out->length = d[WD_AesDerivedKeyParams_length].u;
        break;
    case WDT_HmacKeyGenParams:
        *hash           = &d[WD_HmacKeyGenParams_hash];
        out->has_length = d[WD_HmacKeyGenParams_length].has;
        out->length     = out->has_length ? d[WD_HmacKeyGenParams_length].u : 0;
        break;
    case WDT_HmacImportParams:
        *hash           = &d[WD_HmacImportParams_hash];
        out->has_length = d[WD_HmacImportParams_length].has;
        out->length     = out->has_length ? d[WD_HmacImportParams_length].u : 0;
        break;
    case WDT_RsaHashedKeyGenParams:
        *hash         = &d[WD_RsaHashedKeyGenParams_hash];
        out->modulus  = d[WD_RsaHashedKeyGenParams_modulusLength].u;
        out->exponent = bytes_arg(w, &d[WD_RsaHashedKeyGenParams_publicExponent]);
        break;
    case WDT_RsaHashedImportParams:
        *hash = &d[WD_RsaHashedImportParams_hash];
        break;
    case WDT_RsaPssParams:
        out->salt_len = d[WD_RsaPssParams_saltLength].u;
        break;
    case WDT_RsaOaepParams:
        out->label = bytes_arg(w, &d[WD_RsaOaepParams_label]);
        break;
    case WDT_EcdsaParams:
        *hash = &d[WD_EcdsaParams_hash];
        break;
    case WDT_EcKeyGenParams:
        *curve = &d[WD_EcKeyGenParams_namedCurve];
        break;
    case WDT_EcKeyImportParams:
        *curve = &d[WD_EcKeyImportParams_namedCurve];
        break;
    case WDT_EcdhKeyDeriveParams:
        out->pub = d[WD_EcdhKeyDeriveParams_public].p;
        break;
    case WDT_HkdfParams:
        *hash     = &d[WD_HkdfParams_hash];
        out->salt = bytes_arg(w, &d[WD_HkdfParams_salt]);
        out->info = bytes_arg(w, &d[WD_HkdfParams_info]);
        break;
    case WDT_Pbkdf2Params:
        *hash           = &d[WD_Pbkdf2Params_hash];
        out->salt       = bytes_arg(w, &d[WD_Pbkdf2Params_salt]);
        out->iterations = d[WD_Pbkdf2Params_iterations].u;
        break;
    }
}

/**
 * "Normalize an algorithm" for op into *out; false after throwing.
 * @param w (WCall*)
 * @param in (const WVal*)
 * @param op (OpId)
 * @param out (Alg*)
 * @return (bool)
 */
static bool normalize(WCall* w, const WVal* in, OpId op, Alg* out) {
    memset(out, 0, sizeof *out);
    out->hash = -1;
    Str name  = in->s;
    WVal conv;
    JSValue obj = in->kind == WT_STR ? 0 : in->v;
    if (obj) {
        if (!web_convert(w, obj, &(WebType){.kind = WT_DICT, .ref = WDT_Algorithm}, &conv, NULL))
            return false;
        name = conv.dict[WD_Algorithm_name].s;
    }
    int id = 0;
    while (id < A_COUNT && !str_ieq(name, str_c(algs[id].name)))
        id++;
    int ref = id < A_COUNT ? algs[id].op[op] : NONE;
    if (ref == NONE)
        return BAD("NotSupportedError", "Algorithm: Unrecognized name");
    out->id = id;
    if (ref == BARE)
        return true;
    if (!obj) {
        obj = js_object(w->cx);
        js_set(w->cx, obj, S("name"), web_str(w->w, name));
    }
    if (!web_convert(w, obj, &(WebType){.kind = WT_DICT, .ref = (u16)ref}, &conv, NULL))
        return false;
    const WVal *hash = NULL, *curve = NULL;
    read_params(w, ref, conv.dict, out, &hash, &curve);
    if (curve) {
        out->curve = -1;
        for (int i = 0; i < 3; i++)
            if (str_eq(curve->s, str_c(curves[i].name)))
                out->curve = i;
        if (out->curve < 0)
            return BAD("NotSupportedError", "Unrecognized namedCurve");
    }
    if (hash) {
        Alg h;
        if (!normalize(w, hash, OP_DIGEST, &h))
            return false;
        out->hash = h.id;
    }
    return true;
}

/**
 * Create the object { name } for an algorithm.
 * @param w (Web*)
 * @param alg (int)
 * @return (JSValue)
 */
static JSValue named(Web* w, int alg) {
    JSValue o = js_object(w->cx);
    js_set(w->cx, o, S("name"), web_str(w, str_c(algs[alg].name)));
    return o;
}

/**
 * Create a CryptoKey without key material; public keys are always extractable.
 * @param w (Web*)
 * @param type (int)
 * @param a (const Alg*)
 * @param extractable (bool)
 * @param usages (u32)
 * @return (Key*)
 */
static Key* key_new(Web* w, int type, const Alg* a, bool extractable, u32 usages) {
    Key* k         = web_obj_new(w, WI_CryptoKey, sizeof *k);
    k->type        = (u8)type;
    k->alg         = a->id;
    k->hash        = a->hash;
    k->curve       = a->curve;
    k->length      = a->length;
    k->extractable = extractable || type == K_PUBLIC;
    k->usages      = usages;
    return k;
}

/**
 * Append a number in big-endian bytes, padded with zeros to at least pad bytes.
 * @param b (const BIGNUM*)
 * @param pad (int)
 * @param out (Buf*)
 * @return (bool)
 */
static bool bn_buf(const BIGNUM* b, int pad, Buf* out) {
    int n = MAX(BN_num_bytes(b), pad);
    buf_reserve(out, (size_t)n + 1);
    if (BN_bn2binpad(b, (u8*)out->p + out->n, n) < 0)
        return false;
    out->n += (size_t)n;
    return true;
}

/**
 * Append a numeric parameter of a key as bn_buf does; false when the key lacks it.
 * @param pk (EVP_PKEY*)
 * @param name (const char*)
 * @param pad (int)
 * @param out (Buf*)
 * @return (bool)
 */
static bool pk_bn(EVP_PKEY* pk, const char* name, int pad, Buf* out) {
    BIGNUM* b = NULL;
    bool ok   = EVP_PKEY_get_bn_param(pk, name, &b) == 1 && bn_buf(b, pad, out);
    BN_clear_free(b);
    return ok;
}

/**
 * Return CryptoKey.algorithm, the same object every time.
 * @param w (Web*)
 * @param k (Key*)
 * @return (JSValue)
 */
static JSValue key_algorithm(Web* w, Key* k) {
    if (k->algorithm)
        return k->algorithm;
    JSContext* cx = w->cx;
    JSValue o = k->algorithm = named(w, k->alg);
    if (is_rsa(k->alg)) {
        Buf e = {0};
        pk_bn(k->pk, OSSL_PKEY_PARAM_RSA_E, 0, &e);
        js_set(cx, o, S("modulusLength"), js_int(EVP_PKEY_get_bits(k->pk)));
        js_set(cx, o, S("publicExponent"), web_u8(w, buf_str(&e)));
        buf_free(&e);
    }
    if (is_ec(k->alg))
        js_set(cx, o, S("namedCurve"), web_str(w, str_c(curves[k->curve].name)));
    if (k->hash >= 0)
        js_set(cx, o, S("hash"), named(w, k->hash));
    if (is_aes(k->alg) || k->alg == A_HMAC)
        js_set(cx, o, S("length"), js_int((i32)k->length));
    return o;
}

/**
 * Create the array of usage names for a set of U_* bits.
 * @param w (Web*)
 * @param usages (u32)
 * @return (JSValue)
 */
static JSValue usage_array(Web* w, u32 usages) {
    JSValue a = js_array(w->cx, NULL, 0);
    for (int i = 0; i < 8; i++)
        if (usages >> i & 1)
            js_array_push(w->cx, a, web_str(w, str_c(usage_names[i])));
    return a;
}

WEB_GET(CryptoKey, type) {
    static const char* const n[] = {"public", "private", "secret"};
    return web_str(w->w, str_c(n[((Key*)w->self)->type]));
}

WEB_GET(CryptoKey, extractable) { return js_bool(((Key*)w->self)->extractable); }

WEB_GET(CryptoKey, algorithm) { return key_algorithm(w->w, w->self); }

WEB_GET(CryptoKey, usages) {
    Key* k = w->self;
    if (!k->usage_list)
        k->usage_list = usage_array(w->w, k->usages);
    return k->usage_list;
}

/**
 * Turn a sequence of KeyUsage values into U_* bits.
 * @param v (const WVal*)
 * @return (u32)
 */
static u32 usage_bits(const WVal* v) {
    u32 u = 0;
    for (u32 i = 0; i < v->seq.n; i++)
        u |= 1u << v->seq.v[i].e;
    return u;
}

/**
 * Return the U_* bits a key of this algorithm and type may have.
 * @param alg (int)
 * @param type (int)
 * @return (u32)
 */
static u32 usages_for(int alg, int type) {
    switch (alg) {
    case A_KW:
        return U_WRAP | U_UNWRAP;
    case A_CTR:
    case A_CBC:
    case A_GCM:
        return U_ENC | U_DEC | U_WRAP | U_UNWRAP;
    case A_HMAC:
        return U_SIGN | U_VERIFY;
    case A_OAEP:
        return type == K_PUBLIC ? U_ENC | U_WRAP : U_DEC | U_UNWRAP;
    case A_ECDH:
    case A_X25519:
        return type == K_PUBLIC ? 0 : U_KEY | U_BITS;
    case A_HKDF:
    case A_PBKDF2:
        return U_KEY | U_BITS;
    default:
        return type == K_PUBLIC ? U_VERIFY : U_SIGN;
    }
}

/**
 * Append the key as SubjectPublicKeyInfo (public) or PKCS#8 (private).
 * @param k (Key*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool der_of(Key* k, Buf* out) {
    u8* p = NULL;
    int n;
    if (k->type == K_PUBLIC)
        n = i2d_PUBKEY(k->pk, &p);
    else {
        PKCS8_PRIV_KEY_INFO* i = EVP_PKEY2PKCS8(k->pk);
        n                      = i ? i2d_PKCS8_PRIV_KEY_INFO(i, &p) : -1;
        PKCS8_PRIV_KEY_INFO_free(i);
    }
    if (n > 0)
        buf_put(out, p, (size_t)n);
    if (p)
        OPENSSL_clear_free(p, (size_t)MAX(n, 0));
    return n > 0;
}

/**
 * Parse a SubjectPublicKeyInfo or PKCS#8 key; NULL also when bytes are left over.
 * @param s (Str)
 * @param public (bool)
 * @return (EVP_PKEY*)
 */
static EVP_PKEY* from_der(Str s, bool public) {
    const u8 *p = (const u8*)s.p, *end = p + s.n;
    EVP_PKEY* k = NULL;
    if (!s.n || s.n > 1 << 20)
        return NULL;
    if (public)
        k = d2i_PUBKEY(NULL, &p, (long)s.n);
    else {
        PKCS8_PRIV_KEY_INFO* i = d2i_PKCS8_PRIV_KEY_INFO(NULL, &p, (long)s.n);
        k                      = i ? EVP_PKCS82PKEY(i) : NULL;
        PKCS8_PRIV_KEY_INFO_free(i);
    }
    if (k && p != end) {
        EVP_PKEY_free(k);
        k = NULL;
    }
    return k;
}

/**
 * Copy a CryptoKey into another realm.
 * @param to (Web*)
 * @param self (void*)
 * @return (JSValue)
 */
static JSValue key_clone(Web* to, void* self) {
    Key *k = self, *n = web_obj_new(to, WI_CryptoKey, sizeof *n);
    n->type        = k->type;
    n->extractable = k->extractable;
    n->alg         = k->alg;
    n->hash        = k->hash;
    n->curve       = k->curve;
    n->length      = k->length;
    n->usages      = k->usages;
    if (k->raw) {
        n->raw = OPENSSL_memdup(k->raw, MAX(k->n, 1));
        n->n   = k->n;
    }
    if (k->pk) {
        EVP_PKEY_up_ref(k->pk);
        n->pk = k->pk;
    }
    return n->o.self;
}

typedef struct Saved {
    i32 type, extractable, alg, hash, curve;
    u32 length, usages;
} Saved;

/**
 * Write a Saved header and the raw or DER key material; false when encoding failed.
 * @param w (Web*)
 * @param self (void*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool key_save(Web* w, void* self, Buf* out) {
    Key* k  = self;
    Saved s = {k->type, k->extractable, k->alg, k->hash, k->curve, k->length, k->usages};
    UNUSED(w);
    buf_put(out, &s, sizeof s);
    if (k->pk)
        return der_of(k, out);
    buf_put(out, k->raw, k->n);
    return true;
}

/**
 * Rebuild a CryptoKey from what key_save wrote; null when it is malformed.
 * @param to (Web*)
 * @param id (WebIfaceId)
 * @param b (Str)
 * @return (JSValue)
 */
static JSValue key_load(Web* to, WebIfaceId id, Str b) {
    Saved s;
    UNUSED(id);
    if (b.n < sizeof s)
        return JS_NULL;
    memcpy(&s, b.p, sizeof s);
    b = str_sub(b, sizeof s, b.n);
    if (s.type < 0 || s.type > K_SECRET || s.alg < 0 || s.alg >= A_COUNT || s.hash < -1 ||
        s.hash > A_SHA512 || s.curve < 0 || s.curve > 2)
        return JS_NULL;
    EVP_PKEY* pk = s.type == K_SECRET ? NULL : from_der(b, s.type == K_PUBLIC);
    if (s.type != K_SECRET && !pk) {
        ERR_clear_error();
        return JS_NULL;
    }
    Key* k         = web_obj_new(to, WI_CryptoKey, sizeof *k);
    k->type        = (u8)s.type;
    k->extractable = s.extractable;
    k->alg         = s.alg;
    k->hash        = s.hash;
    k->curve       = s.curve;
    k->length      = s.length;
    k->usages      = s.usages;
    k->pk          = pk;
    if (!pk) {
        k->raw = OPENSSL_memdup(b.n ? b.p : "", MAX(b.n, 1));
        k->n   = b.n;
    }
    return k->o.self;
}

/**
 * Check the usages for a new key; throws a SyntaxError when they do not fit or are missing.
 * @param w (WCall*)
 * @param have (u32)
 * @param alg (int)
 * @param type (int)
 * @return (bool)
 */
static bool usage_ok(WCall* w, u32 have, int alg, int type) {
    if (have & ~usages_for(alg, type))
        return BAD("SyntaxError", "Cannot create a key using the specified key usages.");
    if (!have && type != K_PUBLIC)
        return BAD("SyntaxError", "Usages cannot be empty when creating a key.");
    return true;
}

/**
 * Give a secret key a copy of its bytes; false when out of memory.
 * @param k (Key*)
 * @param s (Str)
 * @return (bool)
 */
static bool set_raw(Key* k, Str s) {
    k->raw = OPENSSL_memdup(s.n ? s.p : "", MAX(s.n, 1));
    k->n   = s.n;
    return k->raw;
}

/**
 * Move the bytes of b into an ArrayBuffer; b is wiped and freed.
 * @param w (WCall*)
 * @param b (Buf*)
 * @return (JSValue)
 */
static JSValue buffer(WCall* w, Buf* b) {
    JSValue v = js_arraybuffer(w->cx, b->p ? b->p : "", b->n);
    if (b->p)
        OPENSSL_cleanse(b->p, b->n);
    buf_free(b);
    return v;
}

/**
 * Generate an RSA key pair, which may take seconds; NULL on failure.
 * @param bits (u32)
 * @param exponent (Str)
 * @return (EVP_PKEY*)
 */
static EVP_PKEY* gen_rsa(u32 bits, Str exponent) {
    EVP_PKEY_CTX* c = EVP_PKEY_CTX_new_from_name(NULL, "RSA", NULL);
    BIGNUM* e       = BN_bin2bn((const u8*)exponent.p, (int)exponent.n, NULL);
    EVP_PKEY* k     = NULL;
    if (c && e && EVP_PKEY_keygen_init(c) == 1 &&
        EVP_PKEY_CTX_set_rsa_keygen_bits(c, (int)bits) == 1 &&
        EVP_PKEY_CTX_set1_rsa_keygen_pubexp(c, e) == 1)
        EVP_PKEY_keygen(c, &k);
    BN_free(e);
    EVP_PKEY_CTX_free(c);
    return k;
}

/**
 * Create a CryptoKeyPair object.
 * @param w (Web*)
 * @param pub (Key*)
 * @param priv (Key*)
 * @return (JSValue)
 */
static JSValue pair(Web* w, Key* pub, Key* priv) {
    JSValue o = js_object(w->cx);
    js_set(w->cx, o, S("privateKey"), priv->o.self);
    js_set(w->cx, o, S("publicKey"), pub->o.self);
    return o;
}

typedef struct RsaJob {
    WebInbox* in;
    u32 bits;
    u8 exponent[16];
    size_t en;
    EVP_PKEY* pk;
    Key *pub, *priv;
} RsaJob;

static const char promise_slot;

/**
 * Free a job whose realm is gone or that is done.
 * @param p (void*)
 * @return (void)
 */
static void rsa_drop(void* p) {
    RsaJob* j = p;
    web_inbox_unref(j->in);
    EVP_PKEY_free(j->pk);
    free(j);
}

/**
 * Finish generateKey on the realm's thread: fill in both keys and settle the promise.
 * @param w (Web*)
 * @param p (void*)
 * @return (void)
 */
static void rsa_done(Web* w, void* p) {
    RsaJob* j = p;
    Key *pub = j->pub, *priv = j->priv;
    JSValue promise = *web_same(w, priv, WI_CryptoKey, &promise_slot);
    *web_same(w, priv, WI_CryptoKey, &promise_slot) = 0;
    web_background(w, -1);
    if (j->pk) {
        EVP_PKEY_up_ref(j->pk);
        pub->pk = priv->pk = j->pk;
        js_resolve(w->cx, promise, pair(w, pub, priv));
    } else
        js_reject(w->cx, promise,
                  web_dom_exception(w, S("OperationError"), S("The key could not be generated.")));
    web_unkeep(w, pub);
    web_unkeep(w, priv);
    j->pk = NULL;
    rsa_drop(j);
}

/**
 * Thread body: generate the RSA key and post the job back to its realm.
 * @param p (void*)
 * @return (void*)
 */
static void* rsa_thread(void* p) {
    RsaJob* j = p;
    j->pk     = gen_rsa(j->bits, str_n((char*)j->exponent, j->en));
    ERR_clear_error();
    web_inbox_post(j->in, 0, rsa_done, rsa_drop, j);
    return NULL;
}

/**
 * Generate an AES or HMAC key; throws when length or usages do not fit.
 * @param w (WCall*)
 * @param a (Alg*)
 * @param ext (bool)
 * @param use (u32)
 * @return (JSValue)
 */
static JSValue gen_secret(WCall* w, Alg* a, bool ext, u32 use) {
    if (use & ~usages_for(a->id, K_SECRET))
        return FAIL("SyntaxError", "Cannot create a key using the specified key usages.");
    if (is_aes(a->id) && a->length != 128 && a->length != 192 && a->length != 256)
        return FAIL("OperationError", "AES key length must be 128, 192, or 256 bits");
    if (a->id == A_HMAC && !a->has_length)
        a->length = block_bits(a->hash);
    if (!a->length || a->length > 1u << 24)
        return FAIL("OperationError", "The length of the HMAC key is not supported.");
    if (!use)
        return FAIL("SyntaxError", "Usages cannot be empty when creating a key.");
    Key* k = key_new(w->w, K_SECRET, a, ext, use);
    k->n   = (a->length + 7) / 8;
    k->raw = OPENSSL_zalloc(k->n);
    if (!k->raw || RAND_bytes(k->raw, (int)k->n) != 1)
        return FAIL("OperationError", "The key could not be generated.");
    if (a->length % 8)
        k->raw[k->n - 1] &= (u8)(0xFF << (8 - a->length % 8));
    return k->o.self;
}

/**
 * Check exponent and modulus length of an RSA key to generate; throws an OperationError.
 * @param w (WCall*)
 * @param a (Alg*)
 * @return (bool)
 */
static bool rsa_params_ok(WCall* w, Alg* a) {
    while (a->exponent.n > 1 && !a->exponent.p[0])
        a->exponent = str_sub(a->exponent, 1, a->exponent.n);
    bool three = a->exponent.n == 1 && a->exponent.p[0] == 3,
         f4    = a->exponent.n == 3 && !memcmp(a->exponent.p, "\1\0\1", 3);
    if (!three && !f4)
        return BAD("OperationError", "The public exponent must be 3 or 65537.");
    if (a->modulus < 512 || a->modulus > 16384 || a->modulus % 8)
        return BAD("OperationError",
                   "The modulus length must be a multiple of 8 bits between 512 and 16384.");
    return true;
}

/**
 * Generate the RSA key for both halves on a thread; returns the promise for the pair.
 * @param w (WCall*)
 * @param a (const Alg*)
 * @param pub (Key*)
 * @param priv (Key*)
 * @return (JSValue)
 */
static JSValue rsa_start(WCall* w, const Alg* a, Key* pub, Key* priv) {
    Web* me                                          = w->w;
    JSValue promise                                  = js_promise_new(w->cx);
    *web_same(me, priv, WI_CryptoKey, &promise_slot) = promise;
    web_keep(me, pub);
    web_keep(me, priv);
    RsaJob* j = xcalloc(1, sizeof *j);
    *j        = (RsaJob){.in   = web_inbox_ref(web_inbox(me)),
                         .bits = a->modulus,
                         .en   = a->exponent.n,
                         .pub  = pub,
                         .priv = priv};
    memcpy(j->exponent, a->exponent.p, a->exponent.n);
    web_background(me, 1);
    if (!os_thread(rsa_thread, j, 0))
        rsa_thread(j);
    return promise;
}

WEB_OP(SubtleCrypto, generateKey) {
    Alg a;
    Web* me = w->w;
    if (!normalize(w, &w->a[0], OP_GENERATE, &a))
        return JS_EXCEPTION;
    bool ext = w->a[1].b;
    u32 use  = usage_bits(&w->a[2]);
    if (is_aes(a.id) || a.id == A_HMAC)
        return gen_secret(w, &a, ext, use);
    u32 priv_use = use & usages_for(a.id, K_PRIVATE), pub_use = use & usages_for(a.id, K_PUBLIC);
    if (use & ~(priv_use | pub_use))
        return FAIL("SyntaxError", "Cannot create a key using the specified key usages.");
    if (is_rsa(a.id) && !rsa_params_ok(w, &a))
        return JS_EXCEPTION;
    if (!priv_use)
        return FAIL("SyntaxError", "Usages cannot be empty when creating a key.");
    EVP_PKEY* pk = NULL;
    if (is_ec(a.id))
        pk = EVP_PKEY_Q_keygen(NULL, NULL, "EC", curves[a.curve].group);
    else if (is_okp(a.id))
        pk = EVP_PKEY_Q_keygen(NULL, NULL, a.id == A_ED25519 ? "ED25519" : "X25519");
    if (!pk && !is_rsa(a.id))
        return FAIL("OperationError", "The key could not be generated.");
    Key* pub       = key_new(me, K_PUBLIC, &a, true, pub_use);
    JSValue pub_js = pub->o.self;
    Key* priv      = key_new(me, K_PRIVATE, &a, ext, priv_use);
    if (is_rsa(a.id))
        return rsa_start(w, &a, pub, priv);
    EVP_PKEY_up_ref(pk);
    pub->pk = priv->pk = pk;
    JSValue r          = pair(me, pub, priv);
    HOLD(pub_js);
    return r;
}

/**
 * Create a JS string with s in unpadded base64url; the intermediate copy is wiped.
 * @param w (Web*)
 * @param s (Str)
 * @return (JSValue)
 */
static JSValue b64url(Web* w, Str s) {
    Buf b = {0};
    web_base64(s, &b);
    size_t n = b.n;
    while (n && b.p[n - 1] == '=')
        n--;
    for (size_t i = 0; i < n; i++)
        b.p[i] = b.p[i] == '+' ? '-' : b.p[i] == '/' ? '_' : b.p[i];
    JSValue v = web_str(w, str_n(b.p, n));
    OPENSSL_cleanse(b.p, b.n);
    buf_free(&b);
    return v;
}

/**
 * Decode a base64url member into the call's arena; false when absent or malformed.
 * @param w (WCall*)
 * @param v (const WVal*)
 * @param out (Str*)
 * @return (bool)
 */
static bool un64(WCall* w, const WVal* v, Str* out) {
    if (!v->has)
        return false;
    Buf t = {0}, b = {0};
    for (size_t i = 0; i < v->s.n; i++) {
        char c = v->s.p[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '-' || c == '_')) {
            buf_free(&t);
            return false;
        }
        buf_putc(&t, c == '-' ? '+' : c == '_' ? '/' : c);
    }
    bool ok = web_base64_decode(buf_str(&t), &b);
    if (ok)
        *out = arena_str(&w->ar, buf_str(&b));
    buf_free(&t);
    buf_free(&b);
    return ok;
}

/**
 * The "alg" of a key in JWK terms; "" when there is none.
 * @param w (WCall*)
 * @param k (const Key*)
 * @return (Str)
 */
static Str jwk_alg(WCall* w, const Key* k) {
    static const char* const aes[] = {
        [A_CTR] = "CTR", [A_CBC] = "CBC", [A_GCM] = "GCM", [A_KW] = "KW"};
    int h = k->hash < 0 ? 0 : k->hash == A_SHA1 ? 1 : hash_bits(k->hash);
    if (is_aes(k->alg))
        return arena_printf(&w->ar, "A%u%s", k->length, aes[k->alg]);
    if (k->alg == A_HMAC)
        return arena_printf(&w->ar, "HS%d", h);
    if (k->alg == A_RSASSA)
        return arena_printf(&w->ar, "RS%d", h);
    if (k->alg == A_PSS)
        return arena_printf(&w->ar, "PS%d", h);
    if (k->alg == A_OAEP)
        return h == 1 ? S("RSA-OAEP") : arena_printf(&w->ar, "RSA-OAEP-%d", h);
    if (k->alg == A_ED25519)
        return S("Ed25519");
    return S("");
}

/**
 * Check kty, ext, use and key_ops of a JWK against the call; throws a DataError.
 * @param w (WCall*)
 * @param d (const WVal*)
 * @param kty (const char*)
 * @param ext (bool)
 * @param use (u32)
 * @param sig_or_enc (const char*)
 * @return (bool)
 */
static bool jwk_check(WCall* w, const WVal* d, const char* kty, bool ext, u32 use,
                      const char* sig_or_enc) {
    if (!str_eq(d[WD_JsonWebKey_kty].s, str_c(kty)) || !d[WD_JsonWebKey_kty].has)
        return BAD("DataError", "The JWK \"kty\" member was not \"%s\"", kty);
    if (d[WD_JsonWebKey_ext].has && !d[WD_JsonWebKey_ext].b && ext)
        return BAD(
            "DataError",
            "The JWK \"ext\" member was inconsistent with that specified by the Web Crypto call");
    if (use && d[WD_JsonWebKey_use].has && !str_eq(d[WD_JsonWebKey_use].s, str_c(sig_or_enc)))
        return BAD(
            "DataError",
            "The JWK \"use\" member was inconsistent with that specified by the Web Crypto call.");
    if (d[WD_JsonWebKey_key_ops].has) {
        const WSeq* l = &d[WD_JsonWebKey_key_ops].seq;
        u32 have      = 0;
        for (u32 i = 0; i < l->n; i++)
            for (int k = 0; k < 8; k++)
                if (str_eq(l->v[i].s, str_c(usage_names[k]))) {
                    if (have >> k & 1)
                        return BAD("DataError", "The \"key_ops\" member of the JWK dictionary "
                                                "contains duplicate usages.");
                    have |= 1u << k;
                }
        if (use & ~have)
            return BAD("DataError", "The JWK \"key_ops\" member was inconsistent with that "
                                    "specified by the Web Crypto call.");
    }
    return true;
}

/**
 * Check the "alg" member of a JWK against the key; throws a DataError.
 * @param w (WCall*)
 * @param d (const WVal*)
 * @param k (const Key*)
 * @return (bool)
 */
static bool jwk_alg_ok(WCall* w, const WVal* d, const Key* k) {
    Str want = jwk_alg(w, k), have = d[WD_JsonWebKey_alg].s;
    if (!d[WD_JsonWebKey_alg].has || !want.n || str_eq(have, want) ||
        (k->alg == A_ED25519 && str_eq(have, S("EdDSA"))))
        return true;
    return BAD(
        "DataError",
        "The JWK \"alg\" member was inconsistent with that specified by the Web Crypto call");
}

/**
 * Make a key of the given type from collected parameters; NULL when they do not form one.
 * @param type (const char*)
 * @param b (OSSL_PARAM_BLD*)
 * @param private (bool)
 * @return (EVP_PKEY*)
 */
static EVP_PKEY* build(const char* type, OSSL_PARAM_BLD* b, bool private) {
    OSSL_PARAM* p   = OSSL_PARAM_BLD_to_param(b);
    EVP_PKEY_CTX* c = EVP_PKEY_CTX_new_from_name(NULL, type, NULL);
    EVP_PKEY* k     = NULL;
    if (p && c && EVP_PKEY_fromdata_init(c) == 1 &&
        EVP_PKEY_fromdata(c, &k, private ? EVP_PKEY_KEYPAIR : EVP_PKEY_PUBLIC_KEY, p) != 1)
        k = NULL;
    EVP_PKEY_CTX_free(c);
    OSSL_PARAM_free(p);
    return k;
}

/**
 * Check the public key and, with private, the private key and that both belong together.
 * @param k (EVP_PKEY*)
 * @param private (bool)
 * @return (bool)
 */
static bool pk_valid(EVP_PKEY* k, bool private) {
    EVP_PKEY_CTX* c = EVP_PKEY_CTX_new_from_pkey(NULL, k, NULL);
    bool ok         = c && EVP_PKEY_public_check(c) == 1 &&
              (!private || (EVP_PKEY_private_check(c) == 1 && EVP_PKEY_pairwise_check(c) == 1));
    EVP_PKEY_CTX_free(c);
    return ok;
}

/**
 * Make a validated EC key from an encoded point and, unless d.p is NULL, a private scalar.
 * @param curve (int)
 * @param point (Str)
 * @param d (Str)
 * @return (EVP_PKEY*)
 */
static EVP_PKEY* ec_key(int curve, Str point, Str d) {
    OSSL_PARAM_BLD* b = OSSL_PARAM_BLD_new();
    BIGNUM* bd        = d.p ? BN_bin2bn((const u8*)d.p, (int)d.n, NULL) : NULL;
    OSSL_PARAM_BLD_push_utf8_string(b, OSSL_PKEY_PARAM_GROUP_NAME, curves[curve].group, 0);
    OSSL_PARAM_BLD_push_octet_string(b, OSSL_PKEY_PARAM_PUB_KEY, point.p, point.n);
    if (bd)
        OSSL_PARAM_BLD_push_BN(b, OSSL_PKEY_PARAM_PRIV_KEY, bd);
    EVP_PKEY* k = build("EC", b, bd);
    OSSL_PARAM_BLD_free(b);
    BN_clear_free(bd);
    if (k && !pk_valid(k, d.p)) {
        EVP_PKEY_free(k);
        k = NULL;
    }
    return k;
}

/**
 * Make a validated key on P-256 for other files, as ec_key does.
 * @param point (Str)
 * @param d (Str)
 * @return (struct evp_pkey_st*) an EVP_PKEY to free, or NULL
 */
struct evp_pkey_st* web_p256(Str point, Str d) { return ec_key(0, point, d); }

/**
 * Append the public point in uncompressed form.
 * @param k (EVP_PKEY*)
 * @param curve (int)
 * @param out (Buf*)
 * @return (bool)
 */
static bool ec_point(EVP_PKEY* k, int curve, Buf* out) {
    buf_putc(out, 4);
    return pk_bn(k, OSSL_PKEY_PARAM_EC_PUB_X, curves[curve].bytes, out) &&
           pk_bn(k, OSSL_PKEY_PARAM_EC_PUB_Y, curves[curve].bytes, out);
}

/**
 * Import the raw input of HKDF or PBKDF2; throws when format, usages or ext do not fit.
 * @param w (WCall*)
 * @param format (int)
 * @param data (Str)
 * @param a (const Alg*)
 * @param ext (bool)
 * @param use (u32)
 * @return (JSValue)
 */
static JSValue import_kdf(WCall* w, int format, Str data, const Alg* a, bool ext, u32 use) {
    if (format != WE_KeyFormat_raw)
        return FAIL("NotSupportedError", "Unsupported import key format for algorithm");
    if (use & ~(u32)(U_KEY | U_BITS))
        return FAIL("SyntaxError", "Cannot create a key using the specified key usages.");
    if (ext)
        return FAIL("SyntaxError", "KDF keys must set extractable=false");
    if (!use)
        return FAIL("SyntaxError", "Usages cannot be empty when creating a key.");
    Key* k = key_new(w->w, K_SECRET, a, false, use);
    set_raw(k, data);
    return k->o.self;
}

/**
 * Check the size of an AES or HMAC key and set a->length in bits; throws a DataError.
 * @param w (WCall*)
 * @param n (size_t)
 * @param a (Alg*)
 * @return (bool)
 */
static bool secret_length(WCall* w, size_t n, Alg* a) {
    if (is_aes(a->id)) {
        if (n != 16 && n != 24 && n != 32)
            return BAD("DataError", "AES key data must be 128, 192 or 256 bits");
        a->length = (u32)n * 8;
        return true;
    }
    u64 bits = (u64)n * 8;
    if (!bits)
        return BAD("DataError", "HMAC key data must not be empty");
    if (a->has_length && (a->length > bits || a->length <= bits - 8))
        return BAD("DataError", "The requested HMAC key length does not fit the key data");
    if (!a->has_length)
        a->length = (u32)bits;
    return true;
}

/**
 * Import an AES or HMAC key from raw bytes or, when jwk is not NULL, a JWK.
 * @param w (WCall*)
 * @param format (int)
 * @param data (Str)
 * @param jwk (const WVal*)
 * @param a (Alg*)
 * @param ext (bool)
 * @param use (u32)
 * @return (JSValue)
 */
static JSValue import_secret(WCall* w, int format, Str data, const WVal* jwk, Alg* a, bool ext,
                             u32 use) {
    if (format != WE_KeyFormat_raw && !jwk)
        return FAIL("NotSupportedError", "Unsupported import key format for algorithm");
    if (use & ~usages_for(a->id, K_SECRET))
        return FAIL("SyntaxError", "Cannot create a key using the specified key usages.");
    if (jwk) {
        if (!jwk_check(w, jwk, "oct", ext, use, a->id == A_HMAC ? "sig" : "enc"))
            return JS_EXCEPTION;
        if (!un64(w, &jwk[WD_JsonWebKey_k], &data))
            return FAIL("DataError",
                        "The JWK member \"k\" could not be base64url decoded or is missing");
    }
    if (!secret_length(w, data.n, a))
        return JS_EXCEPTION;
    Key* k = key_new(w->w, K_SECRET, a, ext, use);
    if (jwk && !jwk_alg_ok(w, jwk, k))
        return JS_EXCEPTION;
    if (!use)
        return FAIL("SyntaxError", "Usages cannot be empty when creating a key.");
    set_raw(k, data);
    if (a->length % 8)
        k->raw[k->n - 1] &= (u8)(0xFF << (8 - a->length % 8));
    return k->o.self;
}

/**
 * Check that the curve members of a JWK name the curve of the call; throws a DataError.
 * @param w (WCall*)
 * @param jwk (const WVal*)
 * @param a (const Alg*)
 * @return (bool)
 */
static bool jwk_curve_ok(WCall* w, const WVal* jwk, const Alg* a) {
    const char* crv = is_ec(a->id) ? curves[a->curve].name : algs[a->id].name;
    if (!jwk[WD_JsonWebKey_crv].has || !str_eq(jwk[WD_JsonWebKey_crv].s, str_c(crv)))
        return BAD("DataError", "The JWK \"crv\" member was inconsistent with that "
                                "specified by the Web Crypto call");
    if (a->id == A_ECDSA && jwk[WD_JsonWebKey_alg].has &&
        !str_eq(jwk[WD_JsonWebKey_alg].s, str_c(curves[a->curve].jws)))
        return BAD("DataError", "The JWK \"alg\" member was inconsistent with that "
                                "specified by the Web Crypto call");
    return true;
}

/**
 * Tell whether the numbers of a private RSA key belong together, which OpenSSL does not check.
 * @param pk (EVP_PKEY*)
 * @return (bool)
 */
static bool rsa_consistent(EVP_PKEY* pk) {
    enum { N, E, D, P, Q, DP, DQ, QI, COUNT };

    static const char* const names[COUNT] = {
        OSSL_PKEY_PARAM_RSA_N,         OSSL_PKEY_PARAM_RSA_E,
        OSSL_PKEY_PARAM_RSA_D,         OSSL_PKEY_PARAM_RSA_FACTOR1,
        OSSL_PKEY_PARAM_RSA_FACTOR2,   OSSL_PKEY_PARAM_RSA_EXPONENT1,
        OSSL_PKEY_PARAM_RSA_EXPONENT2, OSSL_PKEY_PARAM_RSA_COEFFICIENT1};
    BIGNUM *b[COUNT] = {0}, *t = BN_secure_new(), *m = BN_secure_new();
    BN_CTX* c = BN_CTX_secure_new();
    bool ok   = true;
    for (int i = 0; i < COUNT && ok; i++)
        ok = EVP_PKEY_get_bn_param(pk, names[i], &b[i]) == 1;
    ok = ok && BN_mul(t, b[P], b[Q], c) && !BN_cmp(t, b[N]);
    for (int i = 0; i < 2 && ok; i++)
        ok = BN_sub(m, b[P + i], BN_value_one()) && !BN_is_zero(m) &&
             BN_mod_mul(t, b[D], b[E], m, c) && BN_is_one(t) && BN_nnmod(t, b[D], m, c) &&
             !BN_cmp(t, b[DP + i]);
    ok = ok && BN_mod_mul(t, b[QI], b[Q], b[P], c) && BN_is_one(t);
    for (int i = 0; i < COUNT; i++)
        BN_clear_free(b[i]);
    BN_clear_free(t);
    BN_clear_free(m);
    BN_CTX_free(c);
    return ok;
}

/**
 * Make an RSA key from the numbers in a JWK; NULL when they are malformed or do not fit.
 * @param w (WCall*)
 * @param jwk (const WVal*)
 * @param type (int)
 * @return (EVP_PKEY*)
 */
static EVP_PKEY* jwk_rsa(WCall* w, const WVal* jwk, int type) {
    static const struct {
        u8 m;
        const char* p;
    } parts[] = {{WD_JsonWebKey_n, OSSL_PKEY_PARAM_RSA_N},
                 {WD_JsonWebKey_e, OSSL_PKEY_PARAM_RSA_E},
                 {WD_JsonWebKey_d, OSSL_PKEY_PARAM_RSA_D},
                 {WD_JsonWebKey_p, OSSL_PKEY_PARAM_RSA_FACTOR1},
                 {WD_JsonWebKey_q, OSSL_PKEY_PARAM_RSA_FACTOR2},
                 {WD_JsonWebKey_dp, OSSL_PKEY_PARAM_RSA_EXPONENT1},
                 {WD_JsonWebKey_dq, OSSL_PKEY_PARAM_RSA_EXPONENT2},
                 {WD_JsonWebKey_qi, OSSL_PKEY_PARAM_RSA_COEFFICIENT1}};

    EVP_PKEY* pk      = NULL;
    OSSL_PARAM_BLD* b = OSSL_PARAM_BLD_new();
    BIGNUM* bn[8]     = {0};
    bool ok           = true;
    for (int i = 0; i < (type == K_PRIVATE ? 8 : 2) && ok; i++) {
        Str x = {0};
        ok    = un64(w, &jwk[parts[i].m], &x) && x.n && x.n <= 4096;
        if (ok) {
            bn[i] = BN_bin2bn((const u8*)x.p, (int)x.n, NULL);
            OSSL_PARAM_BLD_push_BN(b, parts[i].p, bn[i]);
        }
    }
    if (ok)
        pk = build("RSA", b, type == K_PRIVATE);
    OSSL_PARAM_BLD_free(b);
    for (int i = 0; i < 8; i++)
        BN_clear_free(bn[i]);
    if (pk && type == K_PRIVATE && !rsa_consistent(pk)) {
        EVP_PKEY_free(pk);
        pk = NULL;
    }
    return pk;
}

/**
 * Make an EC key from x, y and d of a JWK; NULL when they are malformed or do not fit.
 * @param w (WCall*)
 * @param jwk (const WVal*)
 * @param curve (int)
 * @param type (int)
 * @return (EVP_PKEY*)
 */
static EVP_PKEY* jwk_ec(WCall* w, const WVal* jwk, int curve, int type) {
    Str x = {0}, y = {0}, d = {0};
    size_t n = (size_t)curves[curve].bytes;
    if (!un64(w, &jwk[WD_JsonWebKey_x], &x) || !un64(w, &jwk[WD_JsonWebKey_y], &y) || x.n != n ||
        y.n != n)
        return NULL;
    if (type == K_PRIVATE && (!un64(w, &jwk[WD_JsonWebKey_d], &d) || d.n != n))
        return NULL;
    Buf pt = {0};
    buf_putc(&pt, 4);
    buf_puts(&pt, x);
    buf_puts(&pt, y);
    EVP_PKEY* pk = ec_key(curve, buf_str(&pt), d);
    buf_free(&pt);
    return pk;
}

/**
 * Return the OpenSSL name of an Ed25519 or X25519 key.
 * @param id (int)
 * @return (const char*)
 */
static const char* okp_name(int id) { return id == A_ED25519 ? "ED25519" : "X25519"; }

/**
 * Make an Ed25519 or X25519 key from x and d of a JWK; NULL also when x does not belong to d.
 * @param w (WCall*)
 * @param jwk (const WVal*)
 * @param id (int)
 * @param type (int)
 * @return (EVP_PKEY*)
 */
static EVP_PKEY* jwk_okp(WCall* w, const WVal* jwk, int id, int type) {
    Str x = {0}, d = {0};
    const char* name = okp_name(id);
    if (!un64(w, &jwk[WD_JsonWebKey_x], &x) || x.n != 32)
        return NULL;
    if (type == K_PUBLIC)
        return EVP_PKEY_new_raw_public_key_ex(NULL, name, NULL, (const u8*)x.p, x.n);
    if (!un64(w, &jwk[WD_JsonWebKey_d], &d) || d.n != 32)
        return NULL;
    EVP_PKEY* pk = EVP_PKEY_new_raw_private_key_ex(NULL, name, NULL, (const u8*)d.p, d.n);
    u8 pub[32];
    size_t n = sizeof pub;
    if (pk && (EVP_PKEY_get_raw_public_key(pk, pub, &n) != 1 || n != x.n || memcmp(pub, x.p, n))) {
        EVP_PKEY_free(pk);
        pk = NULL;
    }
    return pk;
}

/**
 * Check an asymmetric JWK and make its key in *pk, NULL for bad key data; false: threw.
 * @param w (WCall*)
 * @param jwk (const WVal*)
 * @param a (const Alg*)
 * @param type (int)
 * @param ext (bool)
 * @param use (u32)
 * @param pk (EVP_PKEY**)
 * @return (bool)
 */
static bool import_jwk(WCall* w, const WVal* jwk, const Alg* a, int type, bool ext, u32 use,
                       EVP_PKEY** pk) {
    const char* sig = a->id == A_OAEP || a->id == A_ECDH || a->id == A_X25519 ? "enc" : "sig";
    const char* kty = is_rsa(a->id) ? "RSA" : is_ec(a->id) ? "EC" : "OKP";
    if (!jwk_check(w, jwk, kty, ext, use, sig))
        return false;
    if (!is_rsa(a->id) && !jwk_curve_ok(w, jwk, a))
        return false;
    Key tmp = {.alg = a->id, .hash = a->hash};
    if (!jwk_alg_ok(w, jwk, &tmp))
        return false;
    if (is_rsa(a->id) && jwk[WD_JsonWebKey_oth].has)
        return BAD("NotSupportedError", "RSA keys with more than two primes are not supported.");
    *pk = is_rsa(a->id)  ? jwk_rsa(w, jwk, type)
          : is_ec(a->id) ? jwk_ec(w, jwk, a->curve, type)
                         : jwk_okp(w, jwk, a->id, type);
    return true;
}

/**
 * Build an EC key again, so that an export does not show how its point was written.
 * @param pk (EVP_PKEY*)
 * @param curve (int)
 * @param type (int)
 * @return (EVP_PKEY*)
 */
static EVP_PKEY* ec_rebuilt(EVP_PKEY* pk, int curve, int type) {
    Buf pt = {0}, d = {0};
    EVP_PKEY* again = NULL;
    if (ec_point(pk, curve, &pt) &&
        (type == K_PUBLIC || pk_bn(pk, OSSL_PKEY_PARAM_PRIV_KEY, curves[curve].bytes, &d)))
        again = ec_key(curve, buf_str(&pt), type == K_PUBLIC ? (Str){0} : buf_str(&d));
    buf_free(&pt);
    buf_free(&d);
    return again;
}

/**
 * Make a key from spki or pkcs8 data; NULL when it is malformed or of another algorithm.
 * @param data (Str)
 * @param a (const Alg*)
 * @param type (int)
 * @return (EVP_PKEY*)
 */
static EVP_PKEY* import_der(Str data, const Alg* a, int type) {
    EVP_PKEY *pk = from_der(data, type == K_PUBLIC), *result = NULL;
    const char* want = is_rsa(a->id) ? "RSA" : is_ec(a->id) ? "EC" : okp_name(a->id);
    if (!pk || !EVP_PKEY_is_a(pk, want) ||
        (is_rsa(a->id) && type == K_PRIVATE && !rsa_consistent(pk))) {
        EVP_PKEY_free(pk);
        return NULL;
    }
    if (!is_ec(a->id))
        return pk;
    char group[64];
    if (EVP_PKEY_get_utf8_string_param(pk, OSSL_PKEY_PARAM_GROUP_NAME, group, sizeof group, NULL) ==
            1 &&
        !strcmp(group, curves[a->curve].group))
        result = ec_rebuilt(pk, a->curve, type);
    EVP_PKEY_free(pk);
    return result;
}

/**
 * Make a public EC, Ed25519 or X25519 key from its raw point; NULL when it is not valid.
 * @param data (Str)
 * @param a (const Alg*)
 * @return (EVP_PKEY*)
 */
static EVP_PKEY* import_raw(Str data, const Alg* a) {
    if (is_ec(a->id))
        return data.n ? ec_key(a->curve, data, (Str){0}) : NULL;
    return data.n == 32 ? EVP_PKEY_new_raw_public_key_ex(NULL, okp_name(a->id), NULL,
                                                         (const u8*)data.p, data.n)
                        : NULL;
}

/**
 * Create a CryptoKey from raw, DER or JWK key data; throws when anything does not fit.
 * @param w (WCall*)
 * @param format (int)
 * @param data (Str)
 * @param jwk (const WVal*)
 * @param alg (const Alg*)
 * @param ext (bool)
 * @param use (u32)
 * @return (JSValue)
 */
static JSValue import_key(WCall* w, int format, Str data, const WVal* jwk, const Alg* alg, bool ext,
                          u32 use) {
    Alg a       = *alg;
    bool is_jwk = format == WE_KeyFormat_jwk;
    if (a.id == A_HKDF || a.id == A_PBKDF2)
        return import_kdf(w, format, data, &a, ext, use);
    if (is_aes(a.id) || a.id == A_HMAC)
        return import_secret(w, format, data, is_jwk ? jwk : NULL, &a, ext, use);
    if (format == WE_KeyFormat_raw && is_rsa(a.id))
        return FAIL("NotSupportedError", "Unsupported import key format for algorithm");
    int type =
        format == WE_KeyFormat_pkcs8 || (is_jwk && jwk[WD_JsonWebKey_d].has) ? K_PRIVATE : K_PUBLIC;
    if (use & ~usages_for(a.id, type))
        return FAIL("SyntaxError", "Cannot create a key using the specified key usages.");
    EVP_PKEY* pk = NULL;
    if (is_jwk) {
        if (!import_jwk(w, jwk, &a, type, ext, use, &pk))
            return JS_EXCEPTION;
    } else
        pk = format == WE_KeyFormat_raw ? import_raw(data, &a) : import_der(data, &a, type);
    if (!pk)
        return FAIL("DataError", "The key data is not valid for %s.", algs[a.id].name);
    if (!usage_ok(w, use, a.id, type)) {
        EVP_PKEY_free(pk);
        return JS_EXCEPTION;
    }
    Key* k = key_new(w->w, type, &a, ext, use);
    k->pk  = pk;
    ERR_clear_error();
    return k->o.self;
}

WEB_OP(SubtleCrypto, importKey) {
    Alg a;
    bool jwk = w->a[0].e == WE_KeyFormat_jwk;
    if ((w->a[1].kind == WT_DICT) != jwk)
        return web_type_error(w, jwk ? "Key data must be an object for JWK import"
                                     : "Key data must be a BufferSource for non-JWK formats");
    Str data = jwk ? S("") : arena_str(&w->ar, web_buffer_arg(&w->a[1]));
    if (!normalize(w, &w->a[2], OP_IMPORT, &a))
        return JS_EXCEPTION;
    return import_key(w, w->a[0].e, data, jwk ? w->a[1].dict : NULL, &a, w->a[3].b,
                      usage_bits(&w->a[4]));
}

/**
 * Append the key in raw, spki or pkcs8 format; false after throwing.
 * @param w (WCall*)
 * @param k (Key*)
 * @param format (int)
 * @param out (Buf*)
 * @return (bool)
 */
static bool export_bytes(WCall* w, Key* k, int format, Buf* out) {
    if (format == WE_KeyFormat_raw) {
        if (k->type == K_SECRET) {
            if (k->alg == A_HKDF || k->alg == A_PBKDF2)
                return BAD("NotSupportedError", "The key cannot be exported");
            buf_put(out, k->raw, k->n);
            return true;
        }
        if (is_rsa(k->alg))
            return BAD("NotSupportedError", "Unsupported export key format for algorithm");
        if (k->type != K_PUBLIC)
            return BAD("InvalidAccessError", "key is not of type public");
        if (is_ec(k->alg))
            return ec_point(k->pk, k->curve, out);
        u8 b[32];
        size_t n = sizeof b;
        if (EVP_PKEY_get_raw_public_key(k->pk, b, &n) != 1)
            return BAD("OperationError", "The key could not be exported");
        buf_put(out, b, n);
        return true;
    }
    if (k->type == K_SECRET)
        return BAD("NotSupportedError", "Unsupported export key format for algorithm");
    if ((k->type == K_PUBLIC) != (format == WE_KeyFormat_spki))
        return BAD("InvalidAccessError", "The key is not of the expected type");
    return der_of(k, out) || BAD("OperationError", "The key could not be exported");
}

/**
 * Create the JSON Web Key object of a key; throws for KDF keys.
 * @param w (WCall*)
 * @param k (Key*)
 * @return (JSValue)
 */
static JSValue export_jwk(WCall* w, Key* k) {
    JSContext* cx = w->cx;
    Web* me       = w->w;
    if (k->alg == A_HKDF || k->alg == A_PBKDF2)
        return FAIL("NotSupportedError", "The key cannot be exported");
    JSValue o = js_object(cx);
    Buf b     = {0};
#define PUT(name, v) js_set(cx, o, S(name), v)
#define PUT_BN(name, param, pad)                                                                   \
    do {                                                                                           \
        b.n = 0;                                                                                   \
        if (pk_bn(k->pk, param, pad, &b))                                                          \
            PUT(name, b64url(me, buf_str(&b)));                                                    \
    } while (0)
    Str alg = jwk_alg(w, k);
    if (alg.n)
        PUT("alg", web_str(me, alg));
    if (is_ec(k->alg) || is_okp(k->alg))
        PUT("crv", web_str(me, str_c(is_ec(k->alg) ? curves[k->curve].name : algs[k->alg].name)));
    if (is_rsa(k->alg) && k->type == K_PRIVATE) {
        PUT_BN("d", OSSL_PKEY_PARAM_RSA_D, 0);
        PUT_BN("dp", OSSL_PKEY_PARAM_RSA_EXPONENT1, 0);
        PUT_BN("dq", OSSL_PKEY_PARAM_RSA_EXPONENT2, 0);
    }
    if (is_ec(k->alg) && k->type == K_PRIVATE)
        PUT_BN("d", OSSL_PKEY_PARAM_PRIV_KEY, curves[k->curve].bytes);
    u8 raw[32];
    size_t n = sizeof raw;
    if (is_okp(k->alg) && k->type == K_PRIVATE && EVP_PKEY_get_raw_private_key(k->pk, raw, &n) == 1)
        PUT("d", b64url(me, str_n((char*)raw, n)));
    if (is_rsa(k->alg))
        PUT_BN("e", OSSL_PKEY_PARAM_RSA_E, 0);
    PUT("ext", js_bool(k->extractable));
    if (k->type == K_SECRET)
        PUT("k", b64url(me, str_n((char*)k->raw, k->n)));
    PUT("key_ops", usage_array(me, k->usages));
    PUT("kty", web_str(me, k->type == K_SECRET ? S("oct")
                           : is_rsa(k->alg)    ? S("RSA")
                           : is_ec(k->alg)     ? S("EC")
                                               : S("OKP")));
    if (is_rsa(k->alg)) {
        PUT_BN("n", OSSL_PKEY_PARAM_RSA_N, 0);
        if (k->type == K_PRIVATE) {
            PUT_BN("p", OSSL_PKEY_PARAM_RSA_FACTOR1, 0);
            PUT_BN("q", OSSL_PKEY_PARAM_RSA_FACTOR2, 0);
            PUT_BN("qi", OSSL_PKEY_PARAM_RSA_COEFFICIENT1, 0);
        }
    }
    if (is_ec(k->alg)) {
        PUT_BN("x", OSSL_PKEY_PARAM_EC_PUB_X, curves[k->curve].bytes);
        PUT_BN("y", OSSL_PKEY_PARAM_EC_PUB_Y, curves[k->curve].bytes);
    }
    n = sizeof raw;
    if (is_okp(k->alg) && EVP_PKEY_get_raw_public_key(k->pk, raw, &n) == 1)
        PUT("x", b64url(me, str_n((char*)raw, n)));
    OPENSSL_cleanse(raw, sizeof raw);
    if (b.p)
        OPENSSL_cleanse(b.p, b.n);
    buf_free(&b);
    return o;
}

WEB_OP(SubtleCrypto, exportKey) {
    Key* k = KEY(1);
    int f  = w->a[0].e;
    Buf b  = {0};
    if (k->alg == A_HKDF || k->alg == A_PBKDF2)
        return FAIL("NotSupportedError", "The key cannot be exported");
    if (f != WE_KeyFormat_jwk && k->type == K_SECRET && f != WE_KeyFormat_raw)
        return FAIL("NotSupportedError", "Unsupported export key format for algorithm");
    if (!k->extractable)
        return FAIL("InvalidAccessError", "key is not extractable");
    if (f == WE_KeyFormat_jwk)
        return export_jwk(w, k);
    if (!export_bytes(w, k, f, &b)) {
        buf_free(&b);
        return JS_EXCEPTION;
    }
    return buffer(w, &b);
}

/**
 * Return the OpenSSL cipher for an AES mode and key size in bits.
 * @param alg (int)
 * @param bits (u32)
 * @return (const EVP_CIPHER*)
 */
static const EVP_CIPHER* cipher(int alg, u32 bits) {
#define BY_SIZE(m)                                                                                 \
    (bits == 128 ? EVP_aes_128_##m() : bits == 192 ? EVP_aes_192_##m() : EVP_aes_256_##m())
    return alg == A_CTR   ? BY_SIZE(ctr)
           : alg == A_CBC ? BY_SIZE(cbc)
           : alg == A_GCM ? BY_SIZE(gcm)
                          : BY_SIZE(wrap);
}

/**
 * Run in through the cipher in chunks OpenSSL's int lengths can take, appending to out.
 * @param c (EVP_CIPHER_CTX*)
 * @param out (Buf*)
 * @param in (Str)
 * @return (bool)
 */
static bool update(EVP_CIPHER_CTX* c, Buf* out, Str in) {
    while (in.n) {
        int n = (int)MIN(in.n, (size_t)1 << 28), got = 0;
        buf_reserve(out, (size_t)n + 32);
        if (EVP_CipherUpdate(c, (u8*)out->p + out->n, &got, (const u8*)in.p, n) != 1)
            return false;
        out->n += (size_t)got;
        in = str_sub(in, (size_t)n, in.n);
    }
    return true;
}

/**
 * Encrypt or decrypt with AES-CTR, which are the same; false after throwing.
 * @param w (WCall*)
 * @param a (const Alg*)
 * @param k (Key*)
 * @param in (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool aes_ctr(WCall* w, const Alg* a, Key* k, Str in, Buf* out) {
    if (a->iv.n != 16)
        return BAD("OperationError", "The counter must be 16 bytes long");
    if (!a->length || a->length > 128)
        return BAD("OperationError", "The counter length must be between 1 and 128 bits");
    u64 blocks = (in.n + 15) / 16, first = blocks;
    if (a->length < 64) {
        u64 low = 0, mask = ((u64)1 << a->length) - 1;
        for (int i = 8; i < 16; i++)
            low = low << 8 | (u8)a->iv.p[i];
        if (blocks > mask + 1)
            return BAD("OperationError", "The data is too long for the counter length");
        first = MIN(blocks, mask + 1 - (low & mask));
    } else if (a->length < 128) {
        u64 hi = 0, low = 0, mask = a->length == 64 ? 0 : ((u64)1 << (a->length - 64)) - 1;
        for (int i = 0; i < 8; i++) {
            hi  = hi << 8 | (u8)a->iv.p[i];
            low = low << 8 | (u8)a->iv.p[8 + i];
        }
        if ((hi & mask) == mask && low && blocks > 0 - low)
            first = 0 - low;
    }
    EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
    size_t cut        = MIN(in.n, (size_t)first * 16);
    bool ok =
        EVP_CipherInit_ex(c, cipher(A_CTR, k->length), NULL, k->raw, (const u8*)a->iv.p, 1) == 1 &&
        update(c, out, str_sub(in, 0, cut));
    if (ok && cut < in.n) {
        u8 iv[16];
        memcpy(iv, a->iv.p, 16);
        for (u32 bit = 0; bit < a->length; bit++)
            iv[15 - bit / 8] &= (u8) ~(1u << bit % 8);
        ok = EVP_CipherInit_ex(c, NULL, NULL, NULL, iv, 1) == 1 &&
             update(c, out, str_sub(in, cut, in.n));
    }
    EVP_CIPHER_CTX_free(c);
    return ok || BAD("OperationError", "The operation failed for an operation-specific reason");
}

/**
 * Encrypt or decrypt with AES-CBC and PKCS#7 padding; false after throwing.
 * @param w (WCall*)
 * @param a (const Alg*)
 * @param k (Key*)
 * @param enc (bool)
 * @param in (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool aes_cbc(WCall* w, const Alg* a, Key* k, bool enc, Str in, Buf* out) {
    if (a->iv.n != 16)
        return BAD("OperationError", "The iv must be 16 bytes long");
    if (!enc && (!in.n || in.n % 16))
        return BAD("OperationError", "The operation failed for an operation-specific reason");
    EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
    int n             = 0;
    bool ok = EVP_CipherInit_ex(c, cipher(A_CBC, k->length), NULL, k->raw, (const u8*)a->iv.p,
                                enc) == 1 &&
              update(c, out, in);
    if (ok) {
        buf_reserve(out, 32);
        ok = EVP_CipherFinal_ex(c, (u8*)out->p + out->n, &n) == 1;
        out->n += ok ? (size_t)n : 0;
    }
    EVP_CIPHER_CTX_free(c);
    return ok || BAD("OperationError", "The operation failed for an operation-specific reason");
}

/**
 * Encrypt or decrypt with AES-GCM, the tag at the end; false after throwing.
 * @param w (WCall*)
 * @param a (const Alg*)
 * @param k (Key*)
 * @param enc (bool)
 * @param in (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool aes_gcm(WCall* w, const Alg* a, Key* k, bool enc, Str in, Buf* out) {
    u32 t = a->has_tag ? a->tag : 128;
    if (t != 32 && t != 64 && (t < 96 || t > 128 || t % 8))
        return BAD("OperationError",
                   "The tag length is invalid: Must be 32, 64, 96, 104, 112, 120, or 128 bits");
    size_t tn = t / 8;
    if (!a->iv.n || a->iv.n > INT32_MAX)
        return BAD("OperationError", "The iv must not be empty");
    if (!enc && in.n < tn)
        return BAD("OperationError", "The provided data is too small");
    EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
    u8 tag[16];
    int n   = 0;
    bool ok = EVP_CipherInit_ex(c, cipher(A_GCM, k->length), NULL, NULL, NULL, enc) == 1 &&
              EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_IVLEN, (int)a->iv.n, NULL) == 1 &&
              EVP_CipherInit_ex(c, NULL, NULL, k->raw, (const u8*)a->iv.p, enc) == 1;
    for (Str aad = a->aad; ok && aad.n;) {
        int m = (int)MIN(aad.n, (size_t)1 << 28);
        ok    = EVP_CipherUpdate(c, NULL, &n, (const u8*)aad.p, m) == 1;
        aad   = str_sub(aad, (size_t)m, aad.n);
    }
    if (ok && !enc) {
        memcpy(tag, in.p + in.n - tn, tn);
        in = str_sub(in, 0, in.n - tn);
        ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, (int)tn, tag) == 1;
    }
    ok = ok && update(c, out, in);
    buf_reserve(out, 32);
    ok = ok && EVP_CipherFinal_ex(c, (u8*)out->p + out->n, &n) == 1;
    if (ok && enc) {
        ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, (int)tn, tag) == 1;
        buf_put(out, tag, tn);
    }
    EVP_CIPHER_CTX_free(c);
    return ok || BAD("OperationError", "The operation failed for an operation-specific reason");
}

/**
 * Encrypt or decrypt with RSA-OAEP; false after throwing.
 * @param w (WCall*)
 * @param a (const Alg*)
 * @param k (Key*)
 * @param enc (bool)
 * @param in (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool rsa_oaep(WCall* w, const Alg* a, Key* k, bool enc, Str in, Buf* out) {
    if (k->type != (enc ? K_PUBLIC : K_PRIVATE))
        return BAD("InvalidAccessError", "The key is not of the expected type");
    EVP_PKEY_CTX* c = EVP_PKEY_CTX_new_from_pkey(NULL, k->pk, NULL);
    bool ok         = c && (enc ? EVP_PKEY_encrypt_init(c) : EVP_PKEY_decrypt_init(c)) == 1 &&
              EVP_PKEY_CTX_set_rsa_padding(c, RSA_PKCS1_OAEP_PADDING) == 1 &&
              EVP_PKEY_CTX_set_rsa_oaep_md(c, md_of(k->hash)) == 1 &&
              EVP_PKEY_CTX_set_rsa_mgf1_md(c, md_of(k->hash)) == 1;
    if (ok && a->label.n) {
        void* l = OPENSSL_memdup(a->label.p, a->label.n);
        ok      = EVP_PKEY_CTX_set0_rsa_oaep_label(c, l, (int)a->label.n) == 1;
        if (!ok)
            OPENSSL_free(l);
    }
    size_t n = (size_t)EVP_PKEY_get_size(k->pk);
    buf_reserve(out, n + 1);
    ok = ok && (enc ? EVP_PKEY_encrypt : EVP_PKEY_decrypt)(c, (u8*)out->p, &n, (const u8*)in.p,
                                                           in.n) == 1;
    if (ok)
        out->n = n;
    EVP_PKEY_CTX_free(c);
    return ok || BAD("OperationError", "The operation failed for an operation-specific reason");
}

/**
 * Encrypt or decrypt with the algorithm in a; false after throwing.
 * @param w (WCall*)
 * @param a (const Alg*)
 * @param k (Key*)
 * @param enc (bool)
 * @param in (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool crypt(WCall* w, const Alg* a, Key* k, bool enc, Str in, Buf* out) {
    switch (a->id) {
    case A_CTR:
        return aes_ctr(w, a, k, in, out);
    case A_CBC:
        return aes_cbc(w, a, k, enc, in, out);
    case A_GCM:
        return aes_gcm(w, a, k, enc, in, out);
    default:
        return rsa_oaep(w, a, k, enc, in, out);
    }
}

/**
 * Check that a key is for this algorithm and usage; throws an InvalidAccessError.
 * @param w (WCall*)
 * @param a (const Alg*)
 * @param k (const Key*)
 * @param usage (u32)
 * @return (bool)
 */
static bool key_fits(WCall* w, const Alg* a, const Key* k, u32 usage) {
    if (k->alg != a->id)
        return BAD("InvalidAccessError", "key.algorithm does not match that of operation");
    if (!(k->usages & usage))
        return BAD("InvalidAccessError", "key.usages does not permit this operation");
    return true;
}

/**
 * Implement encrypt() and decrypt().
 * @param w (WCall*)
 * @param enc (bool)
 * @return (JSValue)
 */
static JSValue crypt_op(WCall* w, bool enc) {
    Alg a;
    Buf out = {0};
    if (!normalize(w, &w->a[0], OP_CRYPT, &a))
        return JS_EXCEPTION;
    Str in = arena_str(&w->ar, web_buffer_arg(&w->a[2]));
    if (!key_fits(w, &a, KEY(1), enc ? U_ENC : U_DEC) || !crypt(w, &a, KEY(1), enc, in, &out)) {
        buf_free(&out);
        return JS_EXCEPTION;
    }
    return buffer(w, &out);
}

WEB_OP(SubtleCrypto, encrypt) { return crypt_op(w, true); }

WEB_OP(SubtleCrypto, decrypt) { return crypt_op(w, false); }

WEB_OP(SubtleCrypto, digest) {
    Alg a;
    if (!normalize(w, &w->a[0], OP_DIGEST, &a))
        return JS_EXCEPTION;
    Str in = web_buffer_arg(&w->a[1]);
    u8 md[EVP_MAX_MD_SIZE];
    unsigned n = 0;
    if (EVP_Digest(in.n ? in.p : "", in.n, md, &n, md_of(a.id), NULL) != 1)
        return FAIL("OperationError", "The digest failed");
    return js_arraybuffer(w->cx, md, n);
}

/**
 * Compute the HMAC of in with the key's hash into out, *n bytes.
 * @param k (const Key*)
 * @param in (Str)
 * @param out (u8*)
 * @param n (unsigned*)
 * @return (bool)
 */
static bool mac(const Key* k, Str in, u8* out, unsigned* n) {
    return HMAC(md_of(k->hash), k->raw, (int)k->n, (const u8*)(in.n ? in.p : ""), in.n, out, n);
}

/**
 * Set up signing or verifying with an asymmetric key; the caller frees it, NULL on failure.
 * @param a (const Alg*)
 * @param k (const Key*)
 * @param sign (bool)
 * @return (EVP_MD_CTX*)
 */
static EVP_MD_CTX* sign_ctx(const Alg* a, const Key* k, bool sign) {
    EVP_MD_CTX* c    = EVP_MD_CTX_new();
    EVP_PKEY_CTX* p  = NULL;
    const EVP_MD* md = k->alg == A_ED25519 ? NULL : md_of(k->alg == A_ECDSA ? a->hash : k->hash);
    bool ok = (sign ? EVP_DigestSignInit : EVP_DigestVerifyInit)(c, &p, md, NULL, k->pk) == 1;
    if (ok && k->alg == A_PSS)
        ok = a->salt_len <= INT32_MAX &&
             EVP_PKEY_CTX_set_rsa_padding(p, RSA_PKCS1_PSS_PADDING) == 1 &&
             EVP_PKEY_CTX_set_rsa_pss_saltlen(p, (int)a->salt_len) == 1 &&
             EVP_PKEY_CTX_set_rsa_mgf1_md(p, md) == 1;
    if (ok && k->alg == A_RSASSA)
        ok = EVP_PKEY_CTX_set_rsa_padding(p, RSA_PKCS1_PADDING) == 1;
    if (!ok) {
        EVP_MD_CTX_free(c);
        return NULL;
    }
    return c;
}

WEB_OP(SubtleCrypto, sign) {
    Alg a;
    Key* k = KEY(1);
    if (!normalize(w, &w->a[0], OP_SIGN, &a))
        return JS_EXCEPTION;
    Str in = web_buffer_arg(&w->a[2]);
    if (!key_fits(w, &a, k, U_SIGN))
        return JS_EXCEPTION;
    Buf out = {0};
    bool ok = false;
    if (k->alg == A_HMAC) {
        u8 md[EVP_MAX_MD_SIZE];
        unsigned n = 0;
        if ((ok = mac(k, in, md, &n)))
            buf_put(&out, md, n);
    } else if (k->type != K_PRIVATE)
        return FAIL("InvalidAccessError", "The key is not of the expected type");
    else {
        EVP_MD_CTX* c = sign_ctx(&a, k, true);
        size_t n      = 0;
        const u8* p   = (const u8*)(in.n ? in.p : "");
        ok            = c && EVP_DigestSign(c, NULL, &n, p, in.n) == 1;
        if (ok) {
            buf_reserve(&out, n + 1);
            ok    = EVP_DigestSign(c, (u8*)out.p, &n, p, in.n) == 1;
            out.n = n;
        }
        EVP_MD_CTX_free(c);
        if (ok && k->alg == A_ECDSA) {
            const u8* d  = (const u8*)out.p;
            ECDSA_SIG* s = d2i_ECDSA_SIG(NULL, &d, (long)out.n);
            out.n        = 0;
            ok           = s && bn_buf(ECDSA_SIG_get0_r(s), curves[k->curve].bytes, &out) &&
                 bn_buf(ECDSA_SIG_get0_s(s), curves[k->curve].bytes, &out);
            ECDSA_SIG_free(s);
        }
    }
    if (!ok) {
        buf_free(&out);
        return FAIL("OperationError", "The operation failed for an operation-specific reason");
    }
    return buffer(w, &out);
}

WEB_OP(SubtleCrypto, verify) {
    Alg a;
    Key* k = KEY(1);
    if (!normalize(w, &w->a[0], OP_SIGN, &a))
        return JS_EXCEPTION;
    Str sig = web_buffer_arg(&w->a[2]), in = web_buffer_arg(&w->a[3]);
    if (!key_fits(w, &a, k, U_VERIFY))
        return JS_EXCEPTION;
    if (k->alg == A_HMAC) {
        u8 md[EVP_MAX_MD_SIZE];
        unsigned n = 0;
        if (!mac(k, in, md, &n))
            return FAIL("OperationError", "The operation failed for an operation-specific reason");
        return js_bool(n == sig.n && !CRYPTO_memcmp(md, sig.p, n));
    }
    if (k->type != K_PUBLIC)
        return FAIL("InvalidAccessError", "The key is not of the expected type");
    u8* der   = NULL;
    size_t dn = sig.n;
    if (k->alg == A_ECDSA) {
        size_t half = (size_t)curves[k->curve].bytes;
        if (sig.n != 2 * half)
            return JS_FALSE;
        ECDSA_SIG* s = ECDSA_SIG_new();
        ECDSA_SIG_set0(s, BN_bin2bn((const u8*)sig.p, (int)half, NULL),
                       BN_bin2bn((const u8*)sig.p + half, (int)half, NULL));
        int n = i2d_ECDSA_SIG(s, &der);
        ECDSA_SIG_free(s);
        if (n <= 0)
            return JS_FALSE;
        dn = (size_t)n;
    }
    EVP_MD_CTX* c = sign_ctx(&a, k, false);
    bool ok       = c && EVP_DigestVerify(c, der ? der : (const u8*)(sig.n ? sig.p : ""), dn,
                                          (const u8*)(in.n ? in.p : ""), in.n) == 1;
    EVP_MD_CTX_free(c);
    OPENSSL_free(der);
    ERR_clear_error();
    return js_bool(ok);
}

/**
 * Derive the shared secret of ECDH or X25519, cut to length bits if given; false after throwing.
 * @param w (WCall*)
 * @param a (const Alg*)
 * @param k (Key*)
 * @param has_length (bool)
 * @param length (u32)
 * @param out (Buf*)
 * @return (bool)
 */
static bool derive_shared(WCall* w, const Alg* a, Key* k, bool has_length, u32 length, Buf* out) {
    size_t n = (length + 7) / 8;
    Key* p   = a->pub;
    if (k->type != K_PRIVATE)
        return BAD("InvalidAccessError", "The base key must be a private key");
    if (p->type != K_PUBLIC)
        return BAD("InvalidAccessError", "The public parameter must be a public key");
    if (p->alg != k->alg || (a->id == A_ECDH && p->curve != k->curve))
        return BAD("InvalidAccessError",
                   "The public parameter and the base key are not of the same algorithm");
    EVP_PKEY_CTX* c = EVP_PKEY_CTX_new_from_pkey(NULL, k->pk, NULL);
    size_t got      = 0;
    bool ok = c && EVP_PKEY_derive_init(c) == 1 && EVP_PKEY_derive_set_peer(c, p->pk) == 1 &&
              EVP_PKEY_derive(c, NULL, &got) == 1;
    if (ok) {
        buf_reserve(out, got + 1);
        ok     = EVP_PKEY_derive(c, (u8*)out->p, &got) == 1;
        out->n = got;
    }
    EVP_PKEY_CTX_free(c);
    if (!ok)
        return BAD("OperationError", "The operation failed for an operation-specific reason");
    if (!has_length)
        return true;
    if (n > out->n)
        return BAD("OperationError", "The length is too large for the derived secret");
    out->n = n;
    if (length % 8)
        out->p[n - 1] &= (char)(0xFF << (8 - length % 8));
    return true;
}

/**
 * Append n bytes derived by HKDF (RFC 5869); false after throwing.
 * @param w (WCall*)
 * @param a (const Alg*)
 * @param k (const Key*)
 * @param n (size_t)
 * @param out (Buf*)
 * @return (bool)
 */
static bool hkdf(WCall* w, const Alg* a, const Key* k, size_t n, Buf* out) {
    const EVP_MD* md = md_of(a->hash);
    u8 prk[EVP_MAX_MD_SIZE], t[EVP_MAX_MD_SIZE];
    unsigned hn = 0, tn = 0;
    if (n > 255 * (size_t)EVP_MD_get_size(md))
        return BAD("OperationError", "The length is too large for HKDF");
    HMAC(md, a->salt.n ? a->salt.p : "", (int)a->salt.n, k->raw, k->n, prk, &hn);
    for (u8 i = 1; out->n < n; i++) {
        Buf b = {0};
        buf_put(&b, t, tn);
        buf_puts(&b, a->info);
        buf_putc(&b, (char)i);
        HMAC(md, prk, (int)hn, (u8*)b.p, b.n, t, &tn);
        buf_free(&b);
        buf_put(out, t, MIN(tn, n - out->n));
    }
    return true;
}

/**
 * Derive length bits by ECDH, X25519, PBKDF2 or HKDF into out; false after throwing.
 * @param w (WCall*)
 * @param a (const Alg*)
 * @param k (Key*)
 * @param has_length (bool)
 * @param length (u32)
 * @param out (Buf*)
 * @return (bool)
 */
static bool derive(WCall* w, const Alg* a, Key* k, bool has_length, u32 length, Buf* out) {
    if (a->id == A_ECDH || a->id == A_X25519)
        return derive_shared(w, a, k, has_length, length, out);
    size_t n = length / 8;
    if (!has_length || length % 8)
        return BAD("OperationError", "The length must be a multiple of 8 bits");
    if (a->id == A_HKDF)
        return hkdf(w, a, k, n, out);
    if (!a->iterations || a->iterations > INT32_MAX)
        return BAD("OperationError", "PBKDF2 requires iterations > 0");
    buf_reserve(out, n + 1);
    out->n = n;
    return !n ||
           PKCS5_PBKDF2_HMAC((const char*)k->raw, (int)k->n,
                             (const u8*)(a->salt.n ? a->salt.p : ""), (int)a->salt.n,
                             (int)a->iterations, md_of(a->hash), (int)n, (u8*)out->p) == 1 ||
           BAD("OperationError", "PBKDF2 failed");
}

WEB_OP(SubtleCrypto, deriveBits) {
    Alg a;
    Buf out = {0};
    if (!normalize(w, &w->a[0], OP_DERIVE, &a) || !key_fits(w, &a, KEY(1), U_BITS))
        return JS_EXCEPTION;
    if (!derive(w, &a, KEY(1), w->a[2].kind != WT_UNDEF, w->a[2].u, &out)) {
        buf_free(&out);
        return JS_EXCEPTION;
    }
    return buffer(w, &out);
}

WEB_OP(SubtleCrypto, deriveKey) {
    Alg a, type, len;
    Buf out = {0};
    if (!normalize(w, &w->a[0], OP_DERIVE, &a) || !normalize(w, &w->a[2], OP_IMPORT, &type) ||
        !normalize(w, &w->a[2], OP_LENGTH, &len) || !key_fits(w, &a, KEY(1), U_KEY))
        return JS_EXCEPTION;
    bool has = true;
    if (is_aes(len.id)) {
        if (len.length != 128 && len.length != 192 && len.length != 256)
            return FAIL("OperationError", "AES key length must be 128, 192, or 256 bits");
    } else if (len.id == A_HMAC) {
        if (len.has_length && !len.length)
            return web_type_error(w, "HMAC key length must not be 0");
        if (!len.has_length)
            len.length = block_bits(len.hash);
    } else
        has = false;
    if (!derive(w, &a, KEY(1), has, len.length, &out)) {
        buf_free(&out);
        return JS_EXCEPTION;
    }
    JSValue r = import_key(w, WE_KeyFormat_raw, buf_str(&out), NULL, &type, w->a[3].b,
                           usage_bits(&w->a[4]));
    if (out.p)
        OPENSSL_cleanse(out.p, out.n);
    buf_free(&out);
    return r;
}

/**
 * Wrap or unwrap with AES-KW (RFC 3394); false after throwing.
 * @param w (WCall*)
 * @param k (Key*)
 * @param wrap (bool)
 * @param in (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool aes_kw(WCall* w, Key* k, bool wrap, Str in, Buf* out) {
    if (in.n % 8 || in.n < (wrap ? 16 : 24) || in.n > INT32_MAX - 64)
        return BAD("OperationError", "The data length is not valid for AES-KW");
    EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
    EVP_CIPHER_CTX_set_flags(c, EVP_CIPHER_CTX_FLAG_WRAP_ALLOW);
    int n = 0;
    buf_reserve(out, in.n + 64);
    bool ok = EVP_CipherInit_ex(c, cipher(A_KW, k->length), NULL, k->raw, NULL, wrap) == 1 &&
              EVP_CipherUpdate(c, (u8*)out->p, &n, (const u8*)in.p, (int)in.n) == 1 && n > 0;
    out->n = ok ? (size_t)n : 0;
    EVP_CIPHER_CTX_free(c);
    return ok || BAD("OperationError", "The operation failed for an operation-specific reason");
}

/**
 * Normalize for the wrap operation, or else for encryption; false after throwing.
 * @param w (WCall*)
 * @param v (const WVal*)
 * @param a (Alg*)
 * @return (bool)
 */
static bool wrap_alg(WCall* w, const WVal* v, Alg* a) {
    if (normalize(w, v, OP_WRAP, a))
        return true;
    js_take_exception(w->cx);
    return normalize(w, v, OP_CRYPT, a);
}

WEB_OP(SubtleCrypto, wrapKey) {
    Alg a;
    Key *k = KEY(1), *by = KEY(2);
    int f = w->a[0].e;
    Buf b = {0}, out = {0};
    if (!wrap_alg(w, &w->a[3], &a) || !key_fits(w, &a, by, U_WRAP))
        return JS_EXCEPTION;
    if (!k->extractable)
        return FAIL("InvalidAccessError", "key is not extractable");
    bool ok = true;
    if (f == WE_KeyFormat_jwk) {
        JSValue o = export_jwk(w, k), s = js_is_exception(o) ? o : js_json_stringify(w->cx, o);
        if ((ok = !js_is_exception(s)))
            buf_puts(&b, js_str_atomic(w->cx, s));
        while (ok && a.id == A_KW && b.n % 8)
            buf_putc(&b, ' ');
    } else
        ok = export_bytes(w, k, f, &b);
    ok = ok && (a.id == A_KW ? aes_kw(w, by, true, buf_str(&b), &out)
                             : crypt(w, &a, by, true, buf_str(&b), &out));
    if (b.p)
        OPENSSL_cleanse(b.p, b.n);
    buf_free(&b);
    if (!ok) {
        buf_free(&out);
        return JS_EXCEPTION;
    }
    return buffer(w, &out);
}

WEB_OP(SubtleCrypto, unwrapKey) {
    Alg a, as;
    Key* by = KEY(2);
    int f   = w->a[0].e;
    Buf out = {0};
    if (!wrap_alg(w, &w->a[3], &a) || !normalize(w, &w->a[4], OP_IMPORT, &as))
        return JS_EXCEPTION;
    Str in = arena_str(&w->ar, web_buffer_arg(&w->a[1]));
    if (!key_fits(w, &a, by, U_UNWRAP))
        return JS_EXCEPTION;
    JSValue r = JS_EXCEPTION;
    if (a.id == A_KW ? aes_kw(w, by, false, in, &out) : crypt(w, &a, by, false, in, &out)) {
        WVal jwk = {0};
        bool ok  = true;
        if (f == WE_KeyFormat_jwk) {
            JSValue o = js_json_parse(w->cx, buf_str(&out));
            if (js_is_exception(o) || !js_is_object(o)) {
                if (js_is_exception(o))
                    js_take_exception(w->cx);
                web_fail(w, "DataError", "The unwrapped data is not a JSON Web Key");
                ok = false;
            } else
                ok = web_convert(w, o, &(WebType){.kind = WT_DICT, .ref = WDT_JsonWebKey}, &jwk,
                                 NULL);
        }
        if (ok)
            r = import_key(w, f, buf_str(&out), f == WE_KeyFormat_jwk ? jwk.dict : NULL, &as,
                           w->a[5].b, usage_bits(&w->a[6]));
        if (out.p)
            OPENSSL_cleanse(out.p, out.n);
    }
    buf_free(&out);
    return r;
}
