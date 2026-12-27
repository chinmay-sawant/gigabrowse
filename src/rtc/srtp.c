#include "internal.h"
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

enum { MAX_STREAMS = 256, TAG_SHA1 = 10, TAG_GCM = 16, HEAD_RTCP = 8 };

typedef struct Stream {
    u32 ssrc;
    bool rtcp, any;
    u64 top;
    u64 seen;
} Stream;

struct Srtp {
    int profile;
    u8 key[2][16], mac[2][20], salt[2][14];
    EVP_CIPHER_CTX* cipher;
    VEC(Stream) streams;
};

/**
 * Run AES-128 in counter mode over bytes, in place.
 * @param s (Srtp*)
 * @param key (const u8*)
 * @param iv (const u8*) 16 bytes
 * @param p (u8*)
 * @param n (size_t)
 * @return (void)
 */
static void counter_mode(Srtp* s, const u8* key, const u8* iv, u8* p, size_t n) {
    int out;
    EVP_EncryptInit_ex(s->cipher, EVP_aes_128_ctr(), NULL, key, iv);
    EVP_EncryptUpdate(s->cipher, p, &out, p, (int)n);
}

/**
 * Derive a key of the session from the one of the handshake.
 * @param s (Srtp*)
 * @param master (const u8*) key and salt
 * @param label (u8)
 * @param out (u8*)
 * @param n (size_t)
 * @return (void)
 */
static void derive(Srtp* s, const u8* master, u8 label, u8* out, size_t n) {
    u8 iv[16] = {0};
    memcpy(iv, master + 16, s->profile == SRTP_GCM ? 12 : 14);
    iv[7] ^= label;
    memset(out, 0, n);
    counter_mode(s, master, iv, out, n);
}

/**
 * Make one direction.
 * @param profile (int)
 * @param key (const u8[SRTP_KEY]) key and salt
 * @return (Srtp*)
 */
Srtp* srtp_new(int profile, const u8 key[SRTP_KEY]) {
    Srtp* s        = xcalloc(1, sizeof *s);
    const size_t n = profile == SRTP_GCM ? 12 : 14;
    s->profile     = profile;
    s->cipher      = EVP_CIPHER_CTX_new();
    for (u8 i = 0; i < 2; i++) {
        derive(s, key, (u8)(3 * i), s->key[i], 16);
        derive(s, key, (u8)(3 * i + 1), s->mac[i], 20);
        derive(s, key, (u8)(3 * i + 2), s->salt[i], n);
    }
    return s;
}

/**
 * Free one direction.
 * @param s (Srtp*) NULL is allowed
 * @return (void)
 */
void srtp_free(Srtp* s) {
    if (!s)
        return;
    EVP_CIPHER_CTX_free(s->cipher);
    vec_free(&s->streams);
    OPENSSL_cleanse(s, sizeof *s);
    free(s);
}

/**
 * Find what is known of a stream.
 * @param s (Srtp*)
 * @param ssrc (u32)
 * @param rtcp (bool)
 * @return (Stream*) new when it was not there; NULL when there are too many
 */
static Stream* stream_of(Srtp* s, u32 ssrc, bool rtcp) {
    for (size_t i = 0; i < s->streams.n; i++)
        if (s->streams.p[i].ssrc == ssrc && s->streams.p[i].rtcp == rtcp)
            return &s->streams.p[i];
    if (s->streams.n >= MAX_STREAMS)
        return NULL;
    vec_push(&s->streams, (Stream){.ssrc = ssrc, .rtcp = rtcp});
    return &vec_last(&s->streams);
}

/**
 * Return how long the head of an RTP packet is, with its extension.
 * @param p (Str)
 * @return (size_t) 0 when the packet is damaged
 */
static size_t head_size(Str p) {
    if (p.n < 12 || (u8)p.p[0] >> 6 != 2)
        return 0;
    size_t n = 12 + 4 * (size_t)(p.p[0] & 15);
    if (p.p[0] & 16) {
        if (p.n < n + 4)
            return 0;
        n += 4 + 4 * (size_t)((u8)p.p[n + 2] << 8 | (u8)p.p[n + 3]);
    }
    return n <= p.n ? n : 0;
}

/**
 * Write the start value of the counter for a packet in counter mode.
 * @param s (const Srtp*)
 * @param ssrc (u32)
 * @param index (u64)
 * @param rtcp (bool)
 * @param iv (u8*) 16 bytes
 * @return (void)
 */
static void iv_ctr(const Srtp* s, u32 ssrc, u64 index, bool rtcp, u8* iv) {
    memset(iv, 0, 16);
    memcpy(iv, s->salt[rtcp], 14);
    for (int i = 0; i < 4; i++)
        iv[4 + i] ^= (u8)(ssrc >> (24 - 8 * i));
    for (int i = 0; i < 6; i++)
        iv[8 + i] ^= (u8)(index >> (40 - 8 * i));
}

/**
 * Write the nonce for a packet in Galois counter mode: the same numbers, but at the end.
 * @param s (const Srtp*)
 * @param ssrc (u32)
 * @param index (u64)
 * @param rtcp (bool)
 * @param iv (u8*) 12 bytes
 * @return (void)
 */
static void iv_gcm(const Srtp* s, u32 ssrc, u64 index, bool rtcp, u8* iv) {
    memcpy(iv, s->salt[rtcp], 12);
    for (int i = 0; i < 4; i++)
        iv[2 + i] ^= (u8)(ssrc >> (24 - 8 * i));
    for (int i = 0; i < 6; i++)
        iv[6 + i] ^= (u8)(index >> (40 - 8 * i));
}

/**
 * Sign or check a packet with HMAC-SHA1.
 * @param s (const Srtp*)
 * @param p (Str)
 * @param rtcp (bool)
 * @param rollover (u32) counts for RTP only
 * @param out (u8*) 20 bytes
 * @return (void)
 */
static void sign(const Srtp* s, Str p, bool rtcp, u32 rollover, u8* out) {
    Buf b = {0};
    buf_puts(&b, p);
    if (!rtcp)
        wr(&b, rollover, 4);
    unsigned n = 20;
    HMAC(EVP_sha1(), s->mac[rtcp], 20, (const u8*)b.p, b.n, out, &n);
    buf_free(&b);
}

/**
 * Encrypt with the Galois counter mode, or decrypt.
 * @param s (Srtp*)
 * @param rtcp (bool)
 * @param iv (const u8*)
 * @param aad (Str) two parts that are signed only: the head,
 * @param more (Str) and the number at the end of RTCP
 * @param p (u8*) in place; the tag is behind it
 * @param n (size_t)
 * @param seal (bool)
 * @return (bool) false when the tag is wrong
 */
static bool galois(Srtp* s, bool rtcp, const u8* iv, Str aad, Str more, u8* p, size_t n,
                   bool seal) {
    int out;
    u8 rest[16];
    EVP_CIPHER_CTX* c = s->cipher;
    EVP_CipherInit_ex(c, EVP_aes_128_gcm(), NULL, s->key[rtcp], iv, seal);
    if (!seal)
        EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, TAG_GCM, p + n);
    EVP_CipherUpdate(c, NULL, &out, (const u8*)aad.p, (int)aad.n);
    if (more.n)
        EVP_CipherUpdate(c, NULL, &out, (const u8*)more.p, (int)more.n);
    if (n)
        EVP_CipherUpdate(c, p, &out, p, (int)n);
    if (EVP_CipherFinal_ex(c, rest, &out) != 1)
        return false;
    if (seal)
        EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_GET_TAG, TAG_GCM, p + n);
    return true;
}

/**
 * Guess the whole number of a packet from its last 16 bits: the one next to the highest so far.
 * @param t (const Stream*)
 * @param seq (u16)
 * @return (u64)
 */
static u64 index_of(const Stream* t, u16 seq) {
    if (!t->any)
        return seq;
    const i64 top = (i64)t->top, at = (top & ~0xffffLL) | seq;
    const i64 near = at - top > 32768 ? at - 65536 : top - at > 32768 ? at + 65536 : at;
    return (u64)(near < 0 ? at : near);
}

/**
 * Tell whether a packet is new; note says that it was genuine and counts from now on.
 * @param t (Stream*)
 * @param index (u64)
 * @param note (bool)
 * @return (bool)
 */
static bool fresh(Stream* t, u64 index, bool note) {
    if (t->any && index <= t->top) {
        const u64 back = t->top - index;
        if (back >= 64 || t->seen >> back & 1)
            return false;
        if (note)
            t->seen |= 1ull << back;
        return true;
    }
    if (note) {
        const u64 step = t->any ? index - t->top : 64;
        t->seen        = step < 64 ? t->seen << step | 1 : 1;
        t->top         = index;
        t->any         = true;
    }
    return true;
}

/**
 * Encrypt and sign a packet in place.
 * @param s (Srtp*)
 * @param b (Buf*)
 * @param rtcp (bool)
 * @return (bool) false when it is no packet
 */
bool srtp_protect(Srtp* s, Buf* b, bool rtcp) {
    const size_t head = rtcp ? HEAD_RTCP : head_size(buf_str(b));
    if (!head || b->n < head)
        return false;
    RtcReader r    = rd_from(buf_str(b));
    r.at           = rtcp ? 4 : 2;
    const u16 seq  = rtcp ? 0 : (u16)rd(&r, 2);
    r.at           = rtcp ? 4 : 8;
    const u32 ssrc = (u32)rd(&r, 4);
    Stream* t      = stream_of(s, ssrc, rtcp);
    if (!t)
        return false;
    const u64 index = rtcp ? (t->any ? t->top + 1 : 1) & 0x7fffffff : index_of(t, seq);
    fresh(t, index, true);
    const size_t n = b->n - head;
    u8 iv[16], mac[20], word[4];
    for (int i = 0; i < 4; i++)
        word[i] = (u8)((index | 0x80000000u) >> (24 - 8 * i));
    if (s->profile == SRTP_GCM) {
        buf_reserve(b, TAG_GCM + 4);
        iv_gcm(s, ssrc, index, rtcp, iv);
        galois(s, rtcp, iv, str_n(b->p, head), str_n((char*)word, rtcp ? 4 : 0), (u8*)b->p + head,
               n, true);
        b->n += TAG_GCM;
        if (rtcp)
            buf_put(b, word, 4);
        return true;
    }
    iv_ctr(s, ssrc, index, rtcp, iv);
    counter_mode(s, s->key[rtcp], iv, (u8*)b->p + head, n);
    if (rtcp)
        buf_put(b, word, 4);
    sign(s, buf_str(b), rtcp, (u32)(index >> 16), mac);
    buf_put(b, mac, TAG_SHA1);
    return true;
}

/**
 * Check and decrypt a packet in place.
 * @param s (Srtp*)
 * @param b (Buf*)
 * @param rtcp (bool)
 * @return (bool) false when it is forged or damaged, or has come before
 */
bool srtp_open(Srtp* s, Buf* b, bool rtcp) {
    const size_t head = rtcp ? HEAD_RTCP : head_size(buf_str(b));
    const bool gcm    = s->profile == SRTP_GCM;
    const size_t tag = gcm ? TAG_GCM : TAG_SHA1, tail = tag + (rtcp ? 4 : 0);
    if (!head || b->n < head + tail)
        return false;
    RtcReader r    = rd_from(buf_str(b));
    r.at           = rtcp ? 4 : 8;
    const u32 ssrc = (u32)rd(&r, 4);
    r.at           = rtcp ? b->n - (gcm ? 4 : 4 + TAG_SHA1) : 2;
    const u32 last = (u32)rd(&r, rtcp ? 4 : 2);
    Stream known   = {.ssrc = ssrc, .rtcp = rtcp};
    for (size_t i = 0; i < s->streams.n; i++)
        if (s->streams.p[i].ssrc == ssrc && s->streams.p[i].rtcp == rtcp)
            known = s->streams.p[i];
    const u64 index = rtcp ? last & 0x7fffffff : index_of(&known, (u16)last);
    if (!fresh(&known, index, false) || (rtcp && !(last >> 31)))
        return false;
    const size_t n = b->n - head - tail;
    u8 iv[16], mac[20];
    if (gcm) {
        iv_gcm(s, ssrc, index, rtcp, iv);
        const Str more = rtcp ? str_n(b->p + b->n - 4, 4) : S("");
        if (!galois(s, rtcp, iv, str_n(b->p, head), more, (u8*)b->p + head, n, false))
            return false;
    } else {
        sign(s, str_n(b->p, b->n - TAG_SHA1), rtcp, (u32)(index >> 16), mac);
        if (CRYPTO_memcmp(mac, b->p + b->n - TAG_SHA1, TAG_SHA1))
            return false;
        iv_ctr(s, ssrc, index, rtcp, iv);
        counter_mode(s, s->key[rtcp], iv, (u8*)b->p + head, n);
    }
    Stream* t = stream_of(s, ssrc, rtcp);
    if (t)
        fresh(t, index, true);
    b->n = head + n;
    return t != NULL;
}
