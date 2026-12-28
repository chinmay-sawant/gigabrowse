#include "phonelink.h"
#include "os.h"
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <stdio.h>

#define YEAR (365L * 24 * 3600)

/**
 * Append what OpenSSL has written into memory of its own, and free that.
 * @param out (Buf*)
 * @param der (u8*)
 * @param n (int) less than 1: it failed
 * @return (bool)
 */
static bool put_der(Buf* out, u8* der, int n) {
    if (n > 0) {
        buf_put(out, der, (size_t)n);
        OPENSSL_clear_free(der, (size_t)n);
    }
    return n > 0;
}

/**
 * Fill a certificate that the key signs itself.
 * @param x (X509*)
 * @param key (EVP_PKEY*)
 * @param id (Str)
 * @return (bool)
 */
static bool cert_fill(X509* x, EVP_PKEY* key, Str id) {
    static const char* const more[][2] = {{"O", "KDE"}, {"OU", "KDE Connect"}};
    X509_NAME* name                    = X509_NAME_new();
    u8 serial[8];
    os_random(serial, sizeof serial);
    serial[0] &= 0x7F;
    serial[0] |= 1;
    BIGNUM* sn = BN_bin2bn(serial, sizeof serial, NULL);
    bool ok = name && sn && BN_to_ASN1_INTEGER(sn, X509_get_serialNumber(x)) &&
              X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const u8*)id.p, (int)id.n, -1,
                                         0) == 1;
    for (size_t i = 0; ok && i < ARRAY_LEN(more); i++)
        ok = X509_NAME_add_entry_by_txt(name, more[i][0], MBSTRING_ASC, (const u8*)more[i][1], -1,
                                        -1, 0) == 1;
    ok = ok && X509_set_version(x, X509_VERSION_3) == 1 && X509_set_subject_name(x, name) == 1 &&
         X509_set_issuer_name(x, name) == 1 && X509_gmtime_adj(X509_getm_notBefore(x), -YEAR) &&
         X509_gmtime_adj(X509_getm_notAfter(x), 10 * YEAR) && X509_set_pubkey(x, key) == 1 &&
         X509_sign(x, key, EVP_sha256()) > 0;
    BN_free(sn);
    X509_NAME_free(name);
    return ok;
}

/**
 * Make a new id, key and certificate.
 * @param id (Buf*) these three are empty
 * @param key (Buf*) private, in DER; overwrite it after use
 * @param cert (Buf*) in DER
 * @return (bool)
 */
bool phone_own_new(Buf* id, Buf* key, Buf* cert) {
    u8 raw[PHONE_ID_LEAST / 2], *der = NULL;
    os_random(raw, sizeof raw);
    hex_put(id, raw, sizeof raw);
    EVP_PKEY* k = EVP_EC_gen("P-256");
    X509* x     = X509_new();
    bool ok     = k && x && cert_fill(x, k, buf_str(id));
    int n       = ok ? i2d_PrivateKey(k, &der) : 0;
    ok          = put_der(key, der, n);
    der         = NULL;
    n           = ok ? i2d_X509(x, &der) : 0;
    ok          = put_der(cert, der, n);
    X509_free(x);
    EVP_PKEY_free(k);
    return ok;
}

/**
 * Append the public key of a certificate that we have made.
 * @param cert (Str)
 * @param out (Buf*)
 * @return (bool)
 */
bool phone_open_half(Str cert, Buf* out) {
    const u8* p   = (const u8*)cert.p;
    X509* x       = d2i_X509(NULL, &p, (long)cert.n);
    u8* der       = NULL;
    const int n   = x ? i2d_PUBKEY(X509_get0_pubkey(x), &der) : 0;
    const bool ok = put_der(out, der, n);
    X509_free(x);
    return ok;
}

/**
 * Compute what both sides show while they pair from both keys, the larger first, and the time.
 * @param open (Str) the public key of one
 * @param other (Str) and of the other
 * @param time (u64) of the question
 * @param out (char[PHONE_KEY + 1])
 * @return (void)
 */
void phone_compare(Str open, Str other, u64 time, char out[PHONE_KEY + 1]) {
    const bool swap = str_cmp(open, other) < 0;
    u8 md[EVP_MAX_MD_SIZE];
    unsigned n = 0;
    Buf all    = {0};
    buf_puts(&all, swap ? other : open);
    buf_puts(&all, swap ? open : other);
    buf_printf(&all, "%llu", (unsigned long long)time);
    *out = 0;
    if (EVP_Digest(all.p, all.n, md, &n, EVP_sha256(), NULL) == 1)
        for (int i = 0; i < PHONE_KEY / 2; i++)
            snprintf(out + 2 * i, 3, "%02X", md[i]);
    buf_free(&all);
}

/**
 * Write the datagram that says where this computer listens.
 * @param id (Str)
 * @param name (Str)
 * @param port (u16)
 * @param out (Buf*)
 * @return (void)
 */
void phone_announce(Str id, Str name, u16 port, Buf* out) {
    phone_put_identity(out, &(PhoneIdentity){.id = id, .name = name, .port = port});
}
