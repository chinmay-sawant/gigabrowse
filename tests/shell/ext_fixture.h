#ifndef EXT_FIXTURE_H
#define EXT_FIXTURE_H
#include "../test.h"
#include <openssl/evp.h>
#include <openssl/sha.h>
#include <openssl/x509.h>
#include <unistd.h>

typedef struct FxFile {
    const char *name, *text;
} FxFile;

/**
 * Append a number in n bytes, the lowest first.
 * @param b (Buf*)
 * @param v (u32)
 * @param n (int)
 * @return (void)
 */
static inline void fx_le(Buf* b, u32 v, int n) {
    for (int i = 0; i < n; i++)
        buf_putc(b, (char)(v >> 8 * i));
}

/**
 * Append an archive with the files of a table; every other one is in a deflate stream.
 * @param out (Buf*)
 * @param f (const FxFile*)
 * @param n (size_t)
 * @return (void)
 */
static inline void fx_zip(Buf* out, const FxFile* f, size_t n) {
    Buf dir = {0};
    for (size_t i = 0; i < n; i++) {
        const u32 size = (u32)strlen(f[i].text), name = (u32)strlen(f[i].name);
        const bool pack = i % 2 && size && size < 65536;
        const u32 at = (u32)out->n, packed = pack ? size + 5 : size;
        for (int k = 0; k < 2; k++) {
            Buf* b = k ? &dir : out;
            fx_le(b, k ? 0x02014b50 : 0x04034b50, 4);
            fx_le(b, 20, k ? 2 : 0);
            fx_le(b, 20, 2);
            fx_le(b, 0, 2);
            fx_le(b, pack ? 8 : 0, 2);
            fx_le(b, 0, 4);
            fx_le(b, 0, 4);
            fx_le(b, packed, 4);
            fx_le(b, size, 4);
            fx_le(b, name, 2);
            fx_le(b, 0, 2);
        }
        fx_le(&dir, 0, 4);
        fx_le(&dir, 0, 2);
        fx_le(&dir, 0, 4);
        fx_le(&dir, at, 4);
        buf_puts(&dir, str_c(f[i].name));
        buf_puts(out, str_c(f[i].name));
        if (pack) {
            fx_le(out, 1, 1);
            fx_le(out, size, 2);
            fx_le(out, ~size, 2);
        }
        buf_puts(out, str_c(f[i].text));
    }
    const u32 from = (u32)out->n;
    buf_puts(out, buf_str(&dir));
    fx_le(out, 0x06054b50, 4);
    fx_le(out, 0, 4);
    fx_le(out, (u32)n, 2);
    fx_le(out, (u32)n, 2);
    fx_le(out, (u32)dir.n, 4);
    fx_le(out, from, 4);
    fx_le(out, 0, 2);
    buf_free(&dir);
}

/**
 * Append a field of bytes of a Protocol Buffers message.
 * @param b (Buf*)
 * @param field (u32)
 * @param s (Str)
 * @return (void)
 */
static inline void fx_field(Buf* b, u32 field, Str s) {
    const u32 v[2] = {field << 3 | 2, (u32)s.n};
    for (int k = 0; k < 2; k++) {
        u32 x = v[k];
        for (; x > 127; x >>= 7)
            buf_putc(b, (char)(x | 128));
        buf_putc(b, (char)x);
    }
    buf_puts(b, s);
}

/**
 * Append a .crx file: an archive with a signature by a key made for it.
 * @param out (Buf*)
 * @param zip (Str)
 * @param rsa (bool) or an elliptic curve
 * @param id (char[33]) gets the identifier that belongs to the key
 * @return (void)
 */
static inline void fx_crx(Buf* out, Str zip, bool rsa, char id[33]) {
    EVP_PKEY* key = rsa ? EVP_RSA_gen(2048) : EVP_EC_gen("P-256");
    u8 *der       = NULL, sum[SHA256_DIGEST_LENGTH], sig[512];
    const int n   = i2d_PUBKEY(key, &der);
    size_t sign   = sizeof sig;
    Buf data = {0}, proof = {0}, header = {0}, text = {0};
    SHA256(der, (size_t)n, sum);
    for (int i = 0; i < 32; i++)
        id[i] = (char)('a' + (sum[i / 2] >> (i % 2 ? 0 : 4) & 15));
    id[32] = 0;
    fx_field(&data, 1, str_n((char*)sum, 16));
    buf_puts(&text, S("CRX3 SignedData\0"));
    fx_le(&text, (u32)data.n, 4);
    buf_puts(&text, buf_str(&data));
    buf_puts(&text, zip);
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    EVP_DigestSignInit(ctx, NULL, EVP_sha256(), NULL, key);
    CHECK(EVP_DigestSign(ctx, sig, &sign, (u8*)text.p, text.n) == 1);
    fx_field(&proof, 1, str_n((char*)der, (size_t)n));
    fx_field(&proof, 2, str_n((char*)sig, sign));
    fx_field(&header, rsa ? 2 : 3, buf_str(&proof));
    fx_field(&header, 10000, buf_str(&data));
    buf_puts(out, S("Cr24"));
    fx_le(out, 3, 4);
    fx_le(out, (u32)header.n, 4);
    buf_puts(out, buf_str(&header));
    buf_puts(out, zip);
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(key);
    OPENSSL_free(der);
    buf_free(&data);
    buf_free(&proof);
    buf_free(&header);
    buf_free(&text);
}

/**
 * Make an empty folder for a test, in the place for temporary files.
 * @param out (char*) room for 512
 * @return (void)
 */
static inline void fx_folder(char* out) {
    const char* tmp = getenv("TMPDIR");
    snprintf(out, 512, "%s/ext-test-XXXXXX", tmp ? tmp : "/tmp");
    CHECK(mkdtemp(out) != NULL);
}
#endif
