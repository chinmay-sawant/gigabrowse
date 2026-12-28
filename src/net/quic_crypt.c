#include "quic.h"
#include <openssl/err.h>
#include <openssl/hmac.h>
#include <openssl/ssl.h>

enum { SAMPLE = 16 };

/**
 * Take n bytes off the front of s.
 * @param s (Str*)
 * @param n (u64)
 * @param out (Str*)
 * @return (bool) false when there are fewer
 */
bool wire_take(Str* s, u64 n, Str* out) {
    if (n > s->n)
        return false;
    *out = str_n(s->p, (size_t)n);
    *s   = str_n(s->p + n, s->n - (size_t)n);
    return true;
}

/**
 * Take a number of variable length off the front of s (RFC 9000, 16).
 * @param s (Str*)
 * @param v (u64*)
 * @return (bool) false when it is cut off
 */
bool wire_varint(Str* s, u64* v) {
    Str b;
    if (!s->n || !wire_take(s, (u64)1 << ((u8)s->p[0] >> 6), &b))
        return false;
    *v = (u8)b.p[0] & 63;
    for (size_t i = 1; i < b.n; i++)
        *v = *v << 8 | (u8)b.p[i];
    return true;
}

/**
 * Return how many bytes put_varint needs.
 * @param v (u64)
 * @return (size_t)
 */
size_t varint_len(u64 v) { return v < 64 ? 1 : v < 16384 ? 2 : v < 1u << 30 ? 4 : 8; }

/**
 * Append a number of variable length in its shortest form.
 * @param out (Buf*)
 * @param v (u64) at most VARINT_MAX
 * @return (void)
 */
void put_varint(Buf* out, u64 v) {
    size_t n = varint_len(v);
    u8 b[8];
    for (size_t i = n; i-- > 0; v >>= 8)
        b[i] = (u8)v;
    b[0] |= (u8)(__builtin_ctzl(n) << 6);
    buf_put(out, b, n);
}

/**
 * Derive a secret or key: HKDF-Expand-Label of TLS 1.3, for results of one block of the hash.
 * @param md (const EVP_MD*)
 * @param secret (Str)
 * @param label (Str)
 * @param out (u8*)
 * @param n (size_t)
 * @return (bool)
 */
static bool expand(const EVP_MD* md, Str secret, Str label, u8* out, size_t n) {
    u8 info[64], block[EVP_MAX_MD_SIZE];
    unsigned len = 0;
    size_t k     = 0;
    info[k++]    = 0;
    info[k++]    = (u8)n;
    info[k++]    = (u8)(6 + label.n);
    memcpy(info + k, "tls13 ", 6);
    memcpy(info + k + 6, label.p, label.n);
    k += 6 + label.n;
    info[k++] = 0;
    info[k++] = 1;
    bool ok   = HMAC(md, secret.p, (int)secret.n, info, k, block, &len) && len >= n;
    if (ok)
        memcpy(out, block, n);
    OPENSSL_cleanse(block, sizeof block);
    return ok;
}

/**
 * Make the cipher contexts for the secret in k.
 * @param k (QuicKeys*)
 * @param masks (bool) also the one for the heads, which a key update leaves alone
 * @return (bool)
 */
static bool make_ciphers(QuicKeys* k, bool masks) {
    u8 key[32];
    Str secret             = str_n((const char*)k->secret, k->secret_n);
    const EVP_CIPHER* aead = k->chacha        ? EVP_chacha20_poly1305()
                             : k->key_n == 16 ? EVP_aes_128_gcm()
                                              : EVP_aes_256_gcm();
    const EVP_CIPHER* mask = k->chacha        ? EVP_chacha20()
                             : k->key_n == 16 ? EVP_aes_128_ecb()
                                              : EVP_aes_256_ecb();
    k->aead                = EVP_CIPHER_CTX_new();
    bool ok                = k->aead && expand(k->md, secret, S("quic key"), key, k->key_n) &&
                             EVP_CipherInit_ex(k->aead, aead, NULL, key, NULL, k->seals) == 1 &&
                             expand(k->md, secret, S("quic iv"), k->iv, sizeof k->iv);
    if (ok && masks) {
        k->mask = EVP_CIPHER_CTX_new();
        ok      = k->mask && expand(k->md, secret, S("quic hp"), key, k->key_n) &&
                  EVP_EncryptInit_ex(k->mask, mask, NULL, key, NULL) == 1;
    }
    OPENSSL_cleanse(key, sizeof key);
    return ok;
}

/**
 * Set keys from a secret of the handshake.
 * @param k (QuicKeys*) empty
 * @param cipher (u32) the number of a suite of TLS 1.3
 * @param secret (Str)
 * @param seals (bool) for packets that go out
 * @return (bool)
 */
bool quic_keys_set(QuicKeys* k, u32 cipher, Str secret, bool seals) {
    cipher &= 0xffff;
    if (secret.n > sizeof k->secret)
        return false;
    k->seals    = seals;
    k->chacha   = cipher == 0x1303;
    k->key_n    = cipher == 0x1301 ? 16 : 32;
    k->md       = cipher == 0x1302 ? EVP_sha384() : EVP_sha256();
    k->secret_n = secret.n;
    memcpy(k->secret, secret.p, secret.n);
    if (cipher >= 0x1301 && cipher <= 0x1303 && make_ciphers(k, true))
        return true;
    quic_keys_free(k);
    return false;
}

/**
 * Set the keys of Initial packets, which everybody can compute from the first connection id.
 * @param k (QuicKeys*)
 * @param dcid (Str)
 * @param server (bool) those of packets that the server sends
 * @param seals (bool)
 * @return (bool)
 */
bool quic_keys_initial(QuicKeys* k, Str dcid, bool server, bool seals) {
    static const u8 salt[] = {0x38, 0x76, 0x2c, 0xf7, 0xf5, 0x59, 0x34, 0xb3, 0x4d, 0x17,
                              0x9a, 0xe6, 0xa4, 0xc8, 0x0c, 0xad, 0xcc, 0xbb, 0x7f, 0x0a};
    u8 all[32], one[32];
    unsigned n;
    return HMAC(EVP_sha256(), salt, sizeof salt, (const u8*)dcid.p, dcid.n, all, &n) &&
           expand(EVP_sha256(), str_n((char*)all, 32), server ? S("server in") : S("client in"),
                  one, 32) &&
           quic_keys_set(k, 0x1301, str_n((char*)one, 32), seals);
}

/**
 * Make the keys that follow k (RFC 9001, 6.1).
 * @param k (const QuicKeys*)
 * @param next (QuicKeys*) borrows the mask of k
 * @return (bool)
 */
bool quic_keys_next(const QuicKeys* k, QuicKeys* next) {
    *next = (QuicKeys){.md       = k->md,
                       .chacha   = k->chacha,
                       .seals    = k->seals,
                       .key_n    = k->key_n,
                       .secret_n = k->secret_n,
                       .mask     = k->mask};
    if (expand(k->md, str_n((const char*)k->secret, k->secret_n), S("quic ku"), next->secret,
               k->secret_n) &&
        make_ciphers(next, false))
        return true;
    next->mask = NULL;
    quic_keys_free(next);
    return false;
}

/**
 * Free the contexts of k and wipe it.
 * @param k (QuicKeys*)
 * @return (void)
 */
void quic_keys_free(QuicKeys* k) {
    EVP_CIPHER_CTX_free(k->aead);
    EVP_CIPHER_CTX_free(k->mask);
    OPENSSL_cleanse(k, sizeof *k);
}

/**
 * Set the nonce for a packet and feed the bytes that are only vouched for.
 * @param k (const QuicKeys*)
 * @param pn (u64)
 * @param ad (Str)
 * @return (bool)
 */
static bool begin(const QuicKeys* k, u64 pn, Str ad) {
    u8 nonce[12];
    int n;
    memcpy(nonce, k->iv, sizeof nonce);
    for (int i = 0; i < 8; i++)
        nonce[11 - i] ^= (u8)(pn >> (8 * i));
    return EVP_CipherInit_ex(k->aead, NULL, NULL, NULL, nonce, k->seals) == 1 &&
           EVP_CipherUpdate(k->aead, NULL, &n, (const u8*)ad.p, (int)ad.n) == 1;
}

/**
 * Encrypt a payload in place and append its tag.
 * @param k (const QuicKeys*)
 * @param pn (u64)
 * @param ad (Str) the head of the packet
 * @param p (u8*) with room for QUIC_TAG more bytes
 * @param n (size_t)
 * @return (bool)
 */
bool quic_seal(const QuicKeys* k, u64 pn, Str ad, u8* p, size_t n) {
    int len, rest;
    return begin(k, pn, ad) && EVP_EncryptUpdate(k->aead, p, &len, p, (int)n) == 1 &&
           EVP_EncryptFinal_ex(k->aead, p + len, &rest) == 1 &&
           EVP_CIPHER_CTX_ctrl(k->aead, EVP_CTRL_AEAD_GET_TAG, QUIC_TAG, p + n) == 1;
}

/**
 * Decrypt a payload in place.
 * @param k (const QuicKeys*)
 * @param pn (u64)
 * @param ad (Str)
 * @param p (u8*)
 * @param n (size_t) with the tag
 * @return (bool) false when it is not genuine
 */
bool quic_open(const QuicKeys* k, u64 pn, Str ad, u8* p, size_t n) {
    int len, rest;
    if (n < QUIC_TAG)
        return false;
    n -= QUIC_TAG;
    bool ok = begin(k, pn, ad) &&
              EVP_CIPHER_CTX_ctrl(k->aead, EVP_CTRL_AEAD_SET_TAG, QUIC_TAG, p + n) == 1 &&
              EVP_DecryptUpdate(k->aead, p, &len, p, (int)n) == 1 &&
              EVP_DecryptFinal_ex(k->aead, p + len, &rest) == 1;
    if (!ok)
        ERR_clear_error();
    return ok;
}

/**
 * Compute what hides the first byte and the number of a packet (RFC 9001, 5.4).
 * @param k (const QuicKeys*)
 * @param sample (const u8*) 16 bytes of the encrypted payload
 * @param mask (u8[5])
 * @return (bool)
 */
bool quic_mask(const QuicKeys* k, const u8* sample, u8 mask[5]) {
    static const u8 zero[5];
    u8 out[32];
    int n;
    if (k->chacha)
        return EVP_EncryptInit_ex(k->mask, NULL, NULL, NULL, sample) == 1 &&
               EVP_EncryptUpdate(k->mask, mask, &n, zero, 5) == 1;
    if (EVP_EncryptUpdate(k->mask, out, &n, sample, SAMPLE) != 1)
        return false;
    memcpy(mask, out, 5);
    return true;
}

/**
 * Check that a Retry packet comes from somebody who has seen our first one (RFC 9001, 5.8).
 * @param dcid (Str) of our first packet
 * @param packet (Str)
 * @return (bool)
 */
bool quic_retry_ok(Str dcid, Str packet) {
    static const u8 key[]   = {0xbe, 0x0c, 0x69, 0x0b, 0x9f, 0x66, 0x57, 0x5a,
                               0x1d, 0x76, 0x6b, 0x54, 0xe3, 0x68, 0xc8, 0x4e};
    static const u8 nonce[] = {0x46, 0x15, 0x99, 0xd3, 0x5d, 0x63,
                               0x2b, 0xf2, 0x23, 0x98, 0x25, 0xbb};
    u8 len                  = (u8)dcid.n, tag[QUIC_TAG];
    int n;
    if (packet.n < QUIC_TAG)
        return false;
    Str head          = str_sub(packet, 0, packet.n - QUIC_TAG);
    EVP_CIPHER_CTX* e = EVP_CIPHER_CTX_new();
    bool ok           = e && EVP_EncryptInit_ex(e, EVP_aes_128_gcm(), NULL, key, nonce) == 1 &&
                        EVP_EncryptUpdate(e, NULL, &n, &len, 1) == 1 &&
                        EVP_EncryptUpdate(e, NULL, &n, (const u8*)dcid.p, (int)dcid.n) == 1 &&
                        EVP_EncryptUpdate(e, NULL, &n, (const u8*)head.p, (int)head.n) == 1 &&
                        EVP_EncryptFinal_ex(e, tag, &n) == 1 &&
                        EVP_CIPHER_CTX_ctrl(e, EVP_CTRL_AEAD_GET_TAG, QUIC_TAG, tag) == 1 &&
                        !CRYPTO_memcmp(tag, head.p + head.n, QUIC_TAG);
    EVP_CIPHER_CTX_free(e);
    return ok;
}

/**
 * Complete the number of a packet, of which only the last bytes are sent (RFC 9000, A.3).
 * @param cut (u64)
 * @param bytes (int)
 * @param next (u64) one more than the largest seen
 * @return (u64)
 */
u64 quic_full_number(u64 cut, int bytes, u64 next) {
    u64 win = (u64)1 << (8 * bytes), reach = (next & ~(win - 1)) | cut;
    if (reach + win / 2 <= next && reach < VARINT_MAX - win)
        return reach + win;
    return reach > next + win / 2 && reach >= win ? reach - win : reach;
}

/**
 * Read a connection id with its length in front.
 * @param s (Str*)
 * @param id (Str*)
 * @return (bool)
 */
static bool take_id(Str* s, Str* id) {
    Str n;
    return wire_take(s, 1, &n) && wire_take(s, (u8)n.p[0], id);
}

/**
 * Read the head of the packet at the start of a datagram.
 * @param d (Str)
 * @param short_cid (size_t) length of our own ids
 * @param h (QuicHead*) slices of d
 * @return (bool) false when it is malformed: the rest of the datagram is of no use
 */
bool quic_head(Str d, size_t short_cid, QuicHead* h) {
    Str rest = d, b;
    *h       = (QuicHead){.end = d.n};
    if (!wire_take(&rest, 1, &b))
        return false;
    u8 first = (u8)b.p[0];
    if (!(first & 0x80)) {
        h->type = QP_SHORT;
        h->at   = 1 + short_cid;
        return (first & 0x40) && wire_take(&rest, short_cid, &h->dcid);
    }
    if (!wire_take(&rest, 4, &b))
        return false;
    for (int i = 0; i < 4; i++)
        h->version = h->version << 8 | (u8)b.p[i];
    if (!take_id(&rest, &h->dcid) || !take_id(&rest, &h->scid))
        return false;
    h->at = d.n - rest.n;
    if (!h->version) {
        h->type = QP_VERSIONS;
        return true;
    }
    h->type = (QuicType)(first >> 4 & 3);
    if (h->version != QUIC_V1 || !(first & 0x40) || h->dcid.n > QUIC_CID_MAX ||
        h->scid.n > QUIC_CID_MAX)
        return false;
    if (h->type == QP_RETRY) {
        if (rest.n < QUIC_TAG)
            return false;
        h->token = str_sub(rest, 0, rest.n - QUIC_TAG);
        return true;
    }
    u64 n;
    if (h->type == QP_INITIAL && (!wire_varint(&rest, &n) || !wire_take(&rest, n, &h->token)))
        return false;
    if (!wire_varint(&rest, &n) || n > rest.n)
        return false;
    h->at  = d.n - rest.n;
    h->end = h->at + (size_t)n;
    return true;
}

/**
 * Uncover the first byte and the number of a packet, in place.
 * @param k (const QuicKeys*)
 * @param d (u8*) the packet
 * @param h (const QuicHead*)
 * @param next (u64) one more than the largest number seen
 * @param pn (u64*)
 * @param body (size_t*) where the encrypted part begins
 * @return (bool) false when it is too short
 */
bool quic_uncover(const QuicKeys* k, u8* d, const QuicHead* h, u64 next, u64* pn, size_t* body) {
    u8 mask[5];
    if (h->at + 4 + SAMPLE > h->end || !quic_mask(k, d + h->at + 4, mask))
        return false;
    d[0] ^= mask[0] & (h->type == QP_SHORT ? 0x1f : 0x0f);
    int n   = (d[0] & 3) + 1;
    u64 cut = 0;
    for (int i = 0; i < n; i++)
        cut = cut << 8 | (d[h->at + i] ^= mask[1 + i]);
    *pn   = quic_full_number(cut, n, next);
    *body = h->at + n;
    return true;
}

/**
 * Uncover the head of a packet and decrypt it, both in place.
 * @param k (const QuicKeys*)
 * @param d (u8*) the packet
 * @param h (const QuicHead*)
 * @param next (u64) one more than the largest number seen
 * @param pn (u64*)
 * @param frames (Str*)
 * @return (bool) false when it is not genuine
 */
bool quic_unprotect(const QuicKeys* k, u8* d, const QuicHead* h, u64 next, u64* pn, Str* frames) {
    size_t body;
    if (!quic_uncover(k, d, h, next, pn, &body) ||
        !quic_open(k, *pn, str_n((char*)d, body), d + body, h->end - body))
        return false;
    *frames = str_n((char*)d + body, h->end - body - QUIC_TAG);
    return true;
}
