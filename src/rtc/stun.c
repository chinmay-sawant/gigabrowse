#include "internal.h"
#include "os.h"
#include <openssl/crypto.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

enum { HEAD = 20, COOKIE = 0x2112A442, SHA1_SIZE = 20 };

/**
 * Return a random number.
 * @return (u32)
 */
u32 rtc_random(void) {
    u32 v = 0;
    RAND_bytes((u8*)&v, sizeof v);
    return v;
}

/**
 * Tell whether two addresses are the same, port included.
 * @param a (const RtcAddr*)
 * @param b (const RtcAddr*)
 * @return (bool)
 */
bool rtc_addr_same(const RtcAddr* a, const RtcAddr* b) {
    return a->family == b->family && a->port == b->port &&
           !memcmp(a->ip, b->ip, a->family == 6 ? 16 : 4);
}

/**
 * Read an IP address.
 * @param ip (Str) without brackets
 * @param port (int)
 * @param out (RtcAddr*)
 * @return (bool)
 */
bool rtc_addr_parse(Str ip, int port, RtcAddr* out) {
    char z[64];
    if (ip.n >= sizeof z || port < 0 || port > 65535)
        return false;
    snprintf(z, sizeof z, STR_FMT, STR_ARG(ip));
    OsAddr a;
    if (!os_addr_parse(z, &a))
        return false;
    *out = (RtcAddr){.family = a.v6 ? 6 : 4, .port = (u16)port};
    memcpy(out->ip, a.ip, a.v6 ? 16 : 4);
    return true;
}

/**
 * Tell a STUN message from DTLS and RTP, which come through the same port.
 * @param p (Str)
 * @return (bool)
 */
bool stun_is(Str p) {
    RtcReader r = rd_from(p);
    r.at        = 4;
    return p.n >= HEAD && (u8)p.p[0] < 4 && rd(&r, 4) == COOKIE;
}

/**
 * Compute the CRC-32 of the fingerprint.
 * @param p (const char*)
 * @param n (size_t)
 * @return (u32)
 */
static u32 crc(const char* p, size_t n) {
    u32 c = ~0u;
    for (size_t i = 0; i < n; i++) {
        c ^= (u8)p[i];
        for (int k = 0; k < 8; k++)
            c = c >> 1 ^ (c & 1 ? 0xEDB88320 : 0);
    }
    return ~c;
}

/**
 * Check the form of a message, and its fingerprint when it has one.
 * @param packet (Str)
 * @param out (Stun*)
 * @return (bool)
 */
bool stun_parse(Str packet, Stun* out) {
    RtcReader r = rd_from(packet);
    if (!stun_is(packet))
        return false;
    out->type      = (int)rd(&r, 2);
    const size_t n = rd(&r, 2);
    out->id        = r.p + 8;
    out->raw       = packet;
    r.at           = HEAD;
    if (n % 4 || packet.n != n + HEAD)
        return false;
    while (r.at < packet.n) {
        const size_t at = r.at;
        const int attr  = (int)rd(&r, 2);
        const size_t k  = rd(&r, 2);
        const Str v     = rd_bytes(&r, k);
        r.at += (4 - k % 4) % 4;
        if (r.bad || r.at > packet.n)
            return false;
        RtcReader f = rd_from(v);
        if (attr == AT_FINGERPRINT && rd(&f, 4) != (crc(packet.p, at) ^ 0x5354554E))
            return false;
    }
    return true;
}

/**
 * Find an attribute. What comes after the signature does not count.
 * @param m (const Stun*)
 * @param attr (int)
 * @param v (Str*)
 * @return (size_t) where it starts, 0 when it is not there
 */
static size_t find(const Stun* m, int attr, Str* v) {
    RtcReader r   = rd_from(m->raw);
    r.at          = HEAD;
    bool past_end = false;
    while (r.at < r.n) {
        const size_t at = r.at;
        const int a     = (int)rd(&r, 2);
        const size_t k  = rd(&r, 2);
        *v              = rd_bytes(&r, k);
        r.at += (4 - k % 4) % 4;
        if (a == attr && !past_end)
            return at;
        past_end |= a == AT_INTEGRITY;
    }
    return 0;
}

/**
 * Tell whether a message has an attribute.
 * @param m (const Stun*)
 * @param attr (int)
 * @return (bool)
 */
bool stun_has(const Stun* m, int attr) {
    Str v;
    return find(m, attr, &v) != 0;
}

/**
 * Return the value of an attribute.
 * @param m (const Stun*)
 * @param attr (int)
 * @return (Str) borrowed; empty when it is not there
 */
Str stun_get(const Stun* m, int attr) {
    Str v;
    return find(m, attr, &v) ? v : S("");
}

/**
 * Return an attribute that is a number.
 * @param m (const Stun*)
 * @param attr (int)
 * @param bytes (int)
 * @return (u64) 0 when it is not there
 */
u64 stun_number(const Stun* m, int attr, int bytes) {
    RtcReader r = rd_from(stun_get(m, attr));
    return rd(&r, bytes);
}

/**
 * Mix an address with the cookie and the number of the message, or take that out again.
 * @param a (RtcAddr*)
 * @param id (const u8*)
 * @return (void)
 */
static void mix(RtcAddr* a, const u8* id) {
    const u8 cookie[] = {0x21, 0x12, 0xA4, 0x42};
    a->port ^= COOKIE >> 16;
    for (int i = 0; i < (a->family == 6 ? 16 : 4); i++)
        a->ip[i] ^= i < 4 ? cookie[i] : id[i - 4];
}

/**
 * Return an attribute that is an address, written as XOR-MAPPED-ADDRESS is.
 * @param m (const Stun*)
 * @param attr (int)
 * @param out (RtcAddr*)
 * @return (bool)
 */
bool stun_address(const Stun* m, int attr, RtcAddr* out) {
    RtcReader r    = rd_from(stun_get(m, attr));
    const u64 kind = rd(&r, 2) & 255;
    *out           = (RtcAddr){.family = kind == 1 ? 4 : 6, .port = (u16)rd(&r, 2)};
    const Str ip   = rd_bytes(&r, kind == 2 ? 16 : 4);
    if (r.bad || kind < 1 || kind > 2)
        return false;
    memcpy(out->ip, ip.p, ip.n);
    mix(out, m->id);
    return true;
}

/**
 * Compute the signature of a message up to an offset, as if it ended with the signature.
 * @param raw (Str)
 * @param at (size_t)
 * @param key (Str)
 * @param out (u8[SHA1_SIZE])
 * @return (void)
 */
static void sign(Str raw, size_t at, Str key, u8 out[SHA1_SIZE]) {
    Buf b = {0};
    buf_put(&b, raw.p, at);
    wr_at(&b, 2, at - HEAD + 4 + SHA1_SIZE, 2);
    unsigned n = SHA1_SIZE;
    HMAC(EVP_sha1(), key.p, (int)key.n, (const u8*)b.p, b.n, out, &n);
    buf_free(&b);
}

/**
 * Check the signature.
 * @param m (const Stun*)
 * @param key (Str)
 * @return (bool) false when there is none, too
 */
bool stun_signed(const Stun* m, Str key) {
    Str v;
    u8 want[SHA1_SIZE];
    const size_t at = find(m, AT_INTEGRITY, &v);
    if (!at || v.n != SHA1_SIZE || !key.n)
        return false;
    sign(m->raw, at, key, want);
    return !CRYPTO_memcmp(want, v.p, SHA1_SIZE);
}

/**
 * Begin a message.
 * @param b (Buf*) empty
 * @param type (int) method and class
 * @param id (const u8[12])
 * @return (void)
 */
void stun_begin(Buf* b, int type, const u8 id[12]) {
    wr(b, (u64)type, 2);
    wr(b, 0, 2);
    wr(b, COOKIE, 4);
    buf_put(b, id, 12);
}

/**
 * Append an attribute.
 * @param b (Buf*)
 * @param attr (int)
 * @param v (Str)
 * @return (void)
 */
void stun_put(Buf* b, int attr, Str v) {
    wr(b, (u64)attr, 2);
    wr(b, v.n, 2);
    buf_puts(b, v);
    while (b->n % 4)
        buf_putc(b, 0);
}

/**
 * Append an attribute that is a number.
 * @param b (Buf*)
 * @param attr (int)
 * @param v (u64)
 * @param bytes (int)
 * @return (void)
 */
void stun_put_number(Buf* b, int attr, u64 v, int bytes) {
    wr(b, (u64)attr, 2);
    wr(b, (u64)bytes, 2);
    wr(b, v, bytes);
}

/**
 * Append an attribute that is an address.
 * @param b (Buf*) with the head
 * @param attr (int)
 * @param a (const RtcAddr*)
 * @return (void)
 */
void stun_put_address(Buf* b, int attr, const RtcAddr* a) {
    RtcAddr x      = *a;
    const size_t n = a->family == 6 ? 16 : 4;
    mix(&x, (const u8*)b->p + 8);
    wr(b, (u64)attr, 2);
    wr(b, n + 4, 2);
    wr(b, a->family == 6 ? 2 : 1, 2);
    wr(b, x.port, 2);
    buf_put(b, x.ip, n);
}

/**
 * End a message with the signature, the fingerprint and its length.
 * @param b (Buf*)
 * @param key (Str) empty: no signature
 * @return (void)
 */
void stun_end(Buf* b, Str key) {
    if (key.n) {
        u8 mac[SHA1_SIZE];
        sign(buf_str(b), b->n, key, mac);
        stun_put(b, AT_INTEGRITY, str_n((const char*)mac, sizeof mac));
    }
    wr_at(b, 2, b->n - HEAD + 8, 2);
    stun_put_number(b, AT_FINGERPRINT, crc(b->p, b->n) ^ 0x5354554E, 4);
}
