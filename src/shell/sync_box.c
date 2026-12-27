#include "sync.h"
#include "package.h"
#include "os.h"
#include <math.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>
#include <stdio.h>

enum { NONCE = 12, TAG = 16, LEAST = 16384, FILE_MAX = 96 << 20, NAME_MAX_ = 200 };

#define VERSION 1
#define ROOT_BOX (SYNC_KEY + SYNC_KEY + NONCE + SYNC_ROOT + TAG)

/**
 * Make a key out of a secret and what it is for.
 * @param secret (Str)
 * @param what (Str)
 * @param out (u8[SYNC_KEY])
 * @return (bool)
 */
static bool derive(Str secret, Str what, u8 out[SYNC_KEY]) {
    size_t n          = SYNC_KEY;
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, NULL);
    const bool ok     = ctx && EVP_PKEY_derive_init(ctx) == 1 &&
                    EVP_PKEY_CTX_set_hkdf_md(ctx, EVP_sha256()) == 1 &&
                    EVP_PKEY_CTX_set1_hkdf_salt(ctx, (const u8*)"GigaBrowse sync", 15) == 1 &&
                    EVP_PKEY_CTX_set1_hkdf_key(ctx, (const u8*)secret.p, (int)secret.n) == 1 &&
                    EVP_PKEY_CTX_add1_hkdf_info(ctx, (const u8*)what.p, (int)what.n) == 1 &&
                    EVP_PKEY_derive(ctx, out, &n) == 1;
    EVP_PKEY_CTX_free(ctx);
    return ok;
}

/**
 * Make a key out of the root.
 * @param k (const SyncKeys*)
 * @param what (Str)
 * @param out (u8[SYNC_KEY])
 * @return (bool)
 */
static bool shared(const SyncKeys* k, Str what, u8 out[SYNC_KEY]) {
    return derive(str_n((const char*)k->root, SYNC_ROOT), what, out);
}

/**
 * Make new secrets for this device.
 * @param k (SyncKeys*) the root stays
 * @return (bool)
 */
bool sync_keys_new(SyncKeys* k) {
    return RAND_priv_bytes(k->sign, SYNC_KEY) == 1 && RAND_priv_bytes(k->agree, SYNC_KEY) == 1 &&
           RAND_priv_bytes(k->local, SYNC_KEY) == 1;
}

/**
 * Compute the open half of a key.
 * @param type (int) EVP_PKEY_ED25519 or EVP_PKEY_X25519
 * @param secret (const u8*)
 * @param out (u8*)
 * @return (bool)
 */
static bool open_half(int type, const u8* secret, u8* out) {
    size_t n      = SYNC_KEY;
    EVP_PKEY* key = EVP_PKEY_new_raw_private_key(type, NULL, secret, SYNC_KEY);
    const bool ok = key && EVP_PKEY_get_raw_public_key(key, out, &n) == 1 && n == SYNC_KEY;
    EVP_PKEY_free(key);
    return ok;
}

/**
 * Compute what others know this device by.
 * @param k (const SyncKeys*)
 * @param out (SyncId*)
 * @return (bool)
 */
bool sync_id_of(const SyncKeys* k, SyncId* out) {
    return open_half(EVP_PKEY_ED25519, k->sign, out->sign) &&
           open_half(EVP_PKEY_X25519, k->agree, out->agree);
}

/**
 * Return a short number for a device, for counting its changes.
 * @param id (const SyncId*)
 * @return (u64)
 */
u64 sync_id_short(const SyncId* id) {
    u64 v = 0;
    for (int i = 0; i < 8; i++)
        v = v << 8 | id->sign[i];
    return v;
}

/**
 * Run the cipher over some bytes.
 * @param on (bool) seal, not open
 * @param key (const u8*)
 * @param nonce (const u8*)
 * @param bound (Str) has to be the same for both
 * @param in (Str)
 * @param out (u8*) as many bytes, and TAG more for sealing; for opening in has the tag at its end
 * @return (bool)
 */
static bool cipher(bool on, const u8* key, const u8* nonce, Str bound, Str in, u8* out) {
    const size_t len  = on ? in.n : in.n - TAG;
    int n             = 0;
    EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
    const bool ok =
        c && EVP_CipherInit_ex(c, EVP_aes_256_gcm(), NULL, key, nonce, on) == 1 &&
        EVP_CipherUpdate(c, NULL, &n, (const u8*)bound.p, (int)bound.n) == 1 &&
        EVP_CipherUpdate(c, out, &n, (const u8*)in.p, (int)len) == 1 &&
        (on || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, TAG, (void*)(in.p + len)) == 1) &&
        EVP_CipherFinal_ex(c, out + n, &n) == 1 &&
        (!on || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, TAG, out + len) == 1);
    EVP_CIPHER_CTX_free(c);
    return ok;
}

/**
 * Append a sealed text: a nonce, the text, and the tag.
 * @param key (const u8*)
 * @param bound (Str)
 * @param in (Str)
 * @param out (Buf*)
 * @return (bool) false: nothing was appended
 */
static bool seal(const u8* key, Str bound, Str in, Buf* out) {
    if (in.n > FILE_MAX)
        return false;
    buf_reserve(out, NONCE + in.n + TAG);
    u8* to = (u8*)out->p + out->n;
    if (RAND_bytes(to, NONCE) != 1 || !cipher(true, key, to, bound, in, to + NONCE))
        return false;
    out->n += NONCE + in.n + TAG;
    return true;
}

/**
 * Append what a sealed text holds.
 * @param key (const u8*)
 * @param bound (Str)
 * @param in (Str)
 * @param out (Buf*)
 * @return (bool) false when it was changed, or is under another key
 */
static bool unseal(const u8* key, Str bound, Str in, Buf* out) {
    if (in.n < NONCE + TAG || in.n > FILE_MAX + NONCE + TAG)
        return false;
    buf_reserve(out, in.n);
    if (!cipher(false, key, (const u8*)in.p, bound, str_sub(in, NONCE, in.n), (u8*)out->p + out->n))
        return false;
    out->n += in.n - NONCE - TAG;
    return true;
}

/**
 * Seal or open a file that this device keeps in its profile.
 * @param k (const SyncKeys*)
 * @param on (bool) seal
 * @param name (const char*) of the file
 * @param in (Str)
 * @param out (Buf*)
 * @return (bool)
 */
bool sync_local(const SyncKeys* k, bool on, const char* name, Str in, Buf* out) {
    return on ? seal(k->local, str_c(name), in, out) : unseal(k->local, str_c(name), in, out);
}

/**
 * Make the name of a file: it tells whoever has no key nothing, not even which are of one device.
 * @param k (const SyncKeys*)
 * @param from (const SyncId*)
 * @param part (char)
 * @param out (char[SYNC_NAME + 1])
 * @return (void)
 */
void sync_file_name(const SyncKeys* k, const SyncId* from, char part, char out[SYNC_NAME + 1]) {
    u8 key[SYNC_KEY], text[1 + SYNC_KEY], sum[EVP_MAX_MD_SIZE] = {0};
    text[0] = (u8)part;
    memcpy(text + 1, from->sign, SYNC_KEY);
    if (shared(k, S("names"), key))
        HMAC(EVP_sha256(), key, SYNC_KEY, text, sizeof text, sum, NULL);
    for (int i = 0; i < SYNC_NAME / 2; i++)
        snprintf(out + 2 * i, 3, "%02x", sum[i]);
}

/**
 * Round a length up, so that it says little: by an eighth of it at most.
 * @param n (size_t)
 * @return (size_t)
 */
static size_t padded(size_t n) {
    size_t step = 1;
    while (n / step > 16)
        step *= 2;
    return MAX((n + step - 1) / step * step, LEAST);
}

/**
 * Append a number, its lowest byte first.
 * @param b (Buf*)
 * @param v (u64)
 * @param n (int) bytes
 * @return (void)
 */
static void put_int(Buf* b, u64 v, int n) {
    for (int i = 0; i < n; i++)
        buf_putc(b, (char)(v >> (8 * i)));
}

/**
 * Read a number.
 * @param p (const char*)
 * @param n (int) bytes
 * @return (u64)
 */
static u64 int_at(const char* p, int n) {
    u64 v = 0;
    for (int i = 0; i < n; i++)
        v |= (u64)(u8)p[i] << (8 * i);
    return v;
}

/**
 * Sign bytes.
 * @param secret (const u8*)
 * @param text (Str)
 * @param sig (u8[SYNC_SIG])
 * @return (bool)
 */
static bool sign(const u8* secret, Str text, u8 sig[SYNC_SIG]) {
    size_t n        = SYNC_SIG;
    EVP_PKEY* key   = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, NULL, secret, SYNC_KEY);
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    const bool ok   = key && ctx && EVP_DigestSignInit(ctx, NULL, NULL, NULL, key) == 1 &&
                    EVP_DigestSign(ctx, sig, &n, (const u8*)text.p, text.n) == 1;
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(key);
    return ok;
}

enum { HEAD = 2 + 2 * SYNC_KEY + 8 + 8 + 2 + 8 };

/**
 * Make a file for the folder.
 * @param k (const SyncKeys*)
 * @param part (char)
 * @param count (u64)
 * @param device (Str) what the user calls this device
 * @param body (Str)
 * @param out (Buf*) empty
 * @return (bool)
 */
bool sync_file_seal(const SyncKeys* k, char part, u64 count, Str device, Str body, Buf* out) {
    SyncId me;
    u8 key[SYNC_KEY], sig[SYNC_SIG];
    char name[SYNC_NAME + 1];
    Buf t  = {0};
    device = str_cut(device, NAME_MAX_);
    if (!sync_id_of(k, &me) || !shared(k, S("files"), key))
        return false;
    const size_t need = HEAD + device.n + body.n + SYNC_SIG;
    buf_reserve(&t, padded(need));
    buf_putc(&t, VERSION);
    buf_putc(&t, part);
    buf_put(&t, me.sign, SYNC_KEY);
    buf_put(&t, me.agree, SYNC_KEY);
    put_int(&t, (u64)wall_ms(), 8);
    put_int(&t, count, 8);
    put_int(&t, device.n, 2);
    put_int(&t, body.n, 8);
    buf_puts(&t, device);
    buf_puts(&t, body);
    bool ok = sign(k->sign, buf_str(&t), sig);
    buf_put(&t, sig, SYNC_SIG);
    memset(t.p + t.n, 0, padded(need) - t.n);
    t.n = padded(need);
    sync_file_name(k, &me, part, name);
    ok = ok && seal(key, str_c(name), buf_str(&t), out);
    secret_free(&t);
    OPENSSL_cleanse(key, sizeof key);
    return ok;
}

/**
 * Open a file of the folder: it has to be whole, under the root, signed by the device it says it is
 * from, and have the name that belongs to that.
 * @param k (const SyncKeys*)
 * @param name (const char*)
 * @param data (Str)
 * @param out (SyncFile*) empty; free it with sync_file_free
 * @return (bool)
 */
bool sync_file_open(const SyncKeys* k, const char* name, Str data, SyncFile* out) {
    u8 key[SYNC_KEY];
    char right[SYNC_NAME + 1];
    if (!shared(k, S("files"), key) || !unseal(key, str_c(name), data, &out->plain) ||
        out->plain.n < HEAD + SYNC_SIG || out->plain.p[0] != VERSION)
        return false;
    const char* p = out->plain.p;
    out->part     = p[1];
    memcpy(out->from.sign, p + 2, SYNC_KEY);
    memcpy(out->from.agree, p + 2 + SYNC_KEY, SYNC_KEY);
    p += 2 + 2 * SYNC_KEY;
    out->when   = (f64)MIN(int_at(p, 8), 1ull << 52);
    out->count  = int_at(p + 8, 8);
    const u64 n = int_at(p + 16, 2), len = int_at(p + 18, 8);
    const u64 room = out->plain.n - HEAD - SYNC_SIG;
    if (n > NAME_MAX_ || len > room || n + len > room)
        return false;
    out->name = str_n(p + 26, n);
    out->body = str_n(p + 26 + n, len);
    sync_file_name(k, &out->from, out->part, right);
    EVP_PKEY* pk    = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, out->from.sign, SYNC_KEY);
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    const char* sig = out->body.p + out->body.n;
    const bool ok   = !strcmp(name, right) && pk && ctx &&
                    EVP_DigestVerifyInit(ctx, NULL, NULL, NULL, pk) == 1 &&
                    EVP_DigestVerify(ctx, (const u8*)sig, SYNC_SIG, (const u8*)out->plain.p,
                                     (size_t)(sig - out->plain.p)) == 1;
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(pk);
    return ok;
}

/**
 * Free an opened file, overwritten.
 * @param f (SyncFile*)
 * @return (void)
 */
void sync_file_free(SyncFile* f) {
    secret_free(&f->plain);
    *f = (SyncFile){0};
}

/**
 * Agree on a key with another device.
 * @param mine (const u8*) a secret half
 * @param theirs (const u8*) an open half
 * @param eph (const u8*) the open half that was made for this letter
 * @param out (u8[SYNC_KEY])
 * @return (bool)
 */
static bool agree(const u8* mine, const u8* theirs, const u8* eph, u8 out[SYNC_KEY]) {
    u8 z[SYNC_KEY];
    char what[8 + SYNC_KEY] = "letter: ";
    size_t n                = sizeof z;
    EVP_PKEY* a             = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, mine, SYNC_KEY);
    EVP_PKEY* b             = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, theirs, SYNC_KEY);
    EVP_PKEY_CTX* ctx       = a ? EVP_PKEY_CTX_new(a, NULL) : NULL;
    memcpy(what + 8, eph, SYNC_KEY);
    const bool ok = b && ctx && EVP_PKEY_derive_init(ctx) == 1 &&
                    EVP_PKEY_derive_set_peer(ctx, b) == 1 && EVP_PKEY_derive(ctx, z, &n) == 1 &&
                    derive(str_n((const char*)z, n), str_n(what, sizeof what), out);
    EVP_PKEY_CTX_free(ctx);
    EVP_PKEY_free(a);
    EVP_PKEY_free(b);
    OPENSSL_cleanse(z, sizeof z);
    return ok;
}

/**
 * Write a new root for the devices that stay. The body is: how many stay and how many go, a box for
 * each that stays, the signing keys of those that go.
 * @param root (const u8[SYNC_ROOT])
 * @param stay (const SyncId*)
 * @param n (size_t)
 * @param gone (const SyncId*)
 * @param ngone (size_t)
 * @param out (Buf*) empty when it failed
 * @return (void)
 */
void sync_letter_write(const u8 root[SYNC_ROOT], const SyncId* stay, size_t n, const SyncId* gone,
                       size_t ngone, Buf* out) {
    put_int(out, n, 2);
    put_int(out, ngone, 2);
    for (size_t i = 0; i < n; i++) {
        u8 once[SYNC_KEY], eph[SYNC_KEY], key[SYNC_KEY];
        const size_t start = out->n;
        bool ok = RAND_priv_bytes(once, SYNC_KEY) == 1 && open_half(EVP_PKEY_X25519, once, eph) &&
                  agree(once, stay[i].agree, eph, key);
        buf_put(out, stay[i].sign, SYNC_KEY);
        buf_put(out, eph, SYNC_KEY);
        ok = ok && seal(key, str_n((const char*)stay[i].sign, SYNC_KEY),
                        str_n((const char*)root, SYNC_ROOT), out);
        OPENSSL_cleanse(once, sizeof once);
        OPENSSL_cleanse(key, sizeof key);
        if (!ok || out->n != start + ROOT_BOX) {
            buf_free(out);
            return;
        }
    }
    for (size_t i = 0; i < ngone; i++)
        buf_put(out, gone[i].sign, SYNC_KEY);
}

/**
 * Take the parts of a letter.
 * @param body (Str)
 * @param boxes (Str*)
 * @param gone (Str*)
 * @return (bool)
 */
static bool letter_parts(Str body, Str* boxes, Str* gone) {
    if (body.n < 4)
        return false;
    const size_t n = (size_t)int_at(body.p, 2) * ROOT_BOX,
                 m = (size_t)int_at(body.p + 2, 2) * SYNC_KEY;
    if (body.n != 4 + n + m)
        return false;
    *boxes = str_sub(body, 4, 4 + n);
    *gone  = str_sub(body, 4 + n, body.n);
    return true;
}

/**
 * Tell whether a letter removes a device.
 * @param body (Str)
 * @param id (const SyncId*)
 * @return (bool)
 */
bool sync_letter_removes(Str body, const SyncId* id) {
    Str boxes, gone;
    if (!letter_parts(body, &boxes, &gone))
        return false;
    for (size_t i = 0; i < gone.n; i += SYNC_KEY)
        if (!memcmp(gone.p + i, id->sign, SYNC_KEY))
            return true;
    return false;
}

/**
 * Look for the new root in a letter.
 * @param k (const SyncKeys*)
 * @param body (Str)
 * @param root (u8[SYNC_ROOT]) with LETTER_ROOT
 * @return (SyncLetter)
 */
SyncLetter sync_letter_read(const SyncKeys* k, Str body, u8 root[SYNC_ROOT]) {
    SyncId me;
    Str boxes, gone;
    if (!sync_id_of(k, &me) || !letter_parts(body, &boxes, &gone))
        return LETTER_BAD;
    if (sync_letter_removes(body, &me))
        return LETTER_REMOVED;
    for (size_t i = 0; i < boxes.n; i += ROOT_BOX) {
        u8 key[SYNC_KEY];
        const u8* p = (const u8*)boxes.p + i;
        Buf plain   = {0};
        if (memcmp(p, me.sign, SYNC_KEY))
            continue;
        const bool ok =
            agree(k->agree, p + SYNC_KEY, p + SYNC_KEY, key) &&
            unseal(key, str_n((const char*)me.sign, SYNC_KEY),
                   str_n((const char*)p + 2 * SYNC_KEY, ROOT_BOX - 2 * SYNC_KEY), &plain) &&
            plain.n == SYNC_ROOT;
        if (ok)
            memcpy(root, plain.p, SYNC_ROOT);
        secret_free(&plain);
        OPENSSL_cleanse(key, sizeof key);
        return ok ? LETTER_ROOT : LETTER_BAD;
    }
    return LETTER_UNKNOWN;
}
