#ifndef TEST_FAKE_PHONE_H
#define TEST_FAKE_PHONE_H
#include "json.h"
#include "os.h"
#include <errno.h>
#define WIN32_LEAN_AND_MEAN
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <stdio.h>

#define FAKE_MS 5000

typedef struct FakePhone {
    char id[40];
    const char* name;
    int version;
    bool android;
    EVP_PKEY* key;
    X509* cert;
    SSL_CTX* ctx;
    SSL* ssl;
    int fd;
    Buf in;
    Buf peer;
    void (*turn)(void);
    bool ours;
} FakePhone;

/**
 * Take the certificate of the computer whatever it is, as the apps do before they are paired.
 * @param x (X509_STORE_CTX*)
 * @param ud (void*)
 * @return (int)
 */
static inline int fake_trusts(X509_STORE_CTX* x, void* ud) { return 1; }

/**
 * Make a phone.
 * @param f (FakePhone*)
 * @param id (const char*)
 * @param name (const char*)
 * @param android (bool)
 * @param turn (void (*)(void))
 * @return (void)
 */
static inline void fake_new(FakePhone* f, const char* id, const char* name, bool android,
                            void (*turn)(void)) {
    *f = (FakePhone){.name = name, .version = 8, .android = android, .fd = -1, .turn = turn};
    snprintf(f->id, sizeof f->id, "%s", id);
    f->key       = android ? EVP_RSA_gen(2048) : EVP_EC_gen("P-256");
    f->cert      = X509_new();
    X509_NAME* n = X509_NAME_new();
    X509_set_version(f->cert, X509_VERSION_3);
    ASN1_INTEGER_set(X509_get_serialNumber(f->cert), 1);
    X509_gmtime_adj(X509_getm_notBefore(f->cert), -3600);
    X509_gmtime_adj(X509_getm_notAfter(f->cert), 3600);
    X509_NAME_add_entry_by_txt(n, "CN", MBSTRING_ASC, (const u8*)id, -1, -1, 0);
    X509_set_subject_name(f->cert, n);
    X509_set_issuer_name(f->cert, n);
    X509_NAME_free(n);
    X509_set_pubkey(f->cert, f->key);
    X509_sign(f->cert, f->key, EVP_sha512());
    f->ctx = SSL_CTX_new(TLS_method());
    if (android)
        SSL_CTX_set_max_proto_version(f->ctx, TLS1_2_VERSION);
    SSL_CTX_use_certificate(f->ctx, f->cert);
    SSL_CTX_use_PrivateKey(f->ctx, f->key);
    SSL_CTX_set_verify(f->ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, NULL);
    SSL_CTX_set_cert_verify_callback(f->ctx, fake_trusts, NULL);
}

/**
 * End the connection.
 * @param f (FakePhone*)
 * @return (void)
 */
static inline void fake_hang_up(FakePhone* f) {
    SSL_free(f->ssl);
    if (f->fd >= 0)
        os_sock_close(f->fd);
    f->ssl  = NULL;
    f->fd   = -1;
    f->in.n = 0;
}

/**
 * Throw the phone away.
 * @param f (FakePhone*)
 * @return (void)
 */
static inline void fake_free(FakePhone* f) {
    fake_hang_up(f);
    SSL_CTX_free(f->ctx);
    X509_free(f->cert);
    EVP_PKEY_free(f->key);
    buf_free(&f->in);
    buf_free(&f->peer);
}

/**
 * Write who the phone is.
 * @param f (const FakePhone*)
 * @param target (const char*) whom it has connected to, or NULL
 * @param port (int) where it listens, or 0
 * @param b (Buf*)
 * @return (void)
 */
static inline void fake_identity(const FakePhone* f, const char* target, int port, Buf* b) {
    buf_printf(b,
               "{\"id\":%.0f,\"type\":\"kdeconnect.identity\",\"body\":{\"deviceId\":\"%s\","
               "\"deviceName\":\"%s\",\"protocolVersion\":%d,\"deviceType\":\"phone\","
               "\"incomingCapabilities\":[\"kdeconnect.share.request\",\"kdeconnect.clipboard\"],"
               "\"outgoingCapabilities\":[\"kdeconnect.share.request\",\"kdeconnect.sms.messages\""
               "]",
               wall_ms(), f->id, f->name, f->version);
    if (port)
        buf_printf(b, ",\"tcpPort\":%d", port);
    if (f->ours && !target && !port)
        buf_puts(b, S(",\"gigabrowsePairing\":1"));
    if (target)
        buf_printf(b,
                   f->android ? ",\"targetDeviceId\":\"%s\",\"targetProtocolVersion\":\"%d\""
                              : ",\"targetDeviceId\":\"%s\",\"targetProtocolVersion\":%d",
                   target, 8);
    buf_puts(b, S("}}\n"));
}

/**
 * Send all of some bytes as they are.
 * @param f (FakePhone*)
 * @param s (Str)
 * @return (bool)
 */
static inline bool fake_raw(FakePhone* f, Str s) {
    const f64 end = now_ms() + FAKE_MS;
    for (size_t at = 0; at < s.n && now_ms() < end;) {
        const ptrdiff_t n = os_send(f->fd, s.p + at, s.n - at);
        if (n > 0)
            at += (size_t)n;
        else if (os_net_error() != EAGAIN)
            return false;
        else
            f->turn();
        if (at == s.n)
            return true;
    }
    return !s.n;
}

/**
 * Tell whether TLS only waits for the other side.
 * @param f (const FakePhone*)
 * @param r (int) what the last call has returned
 * @return (bool)
 */
static inline bool fake_waits(const FakePhone* f, int r) {
    const int e = SSL_get_error(f->ssl, r);
    ERR_clear_error();
    return e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE;
}

/**
 * Send a packet through TLS.
 * @param f (FakePhone*)
 * @param s (Str) with a line feed at its end
 * @return (bool)
 */
static inline bool fake_say(FakePhone* f, Str s) {
    const f64 end = now_ms() + FAKE_MS;
    SSL_set_mode(f->ssl, SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER | SSL_MODE_ENABLE_PARTIAL_WRITE);
    while (s.n && now_ms() < end) {
        const int n = SSL_write(f->ssl, s.p, (int)s.n);
        if (n > 0)
            s = str_sub(s, (size_t)n, s.n);
        else if (!fake_waits(f, n))
            return false;
        else
            f->turn();
    }
    return !s.n;
}

/**
 * Send a packet of a type with a body.
 * @param f (FakePhone*)
 * @param type (const char*) without "kdeconnect."
 * @param body (const char*) JSON
 * @return (bool)
 */
static inline bool fake_send(FakePhone* f, const char* type, const char* body) {
    Buf b = {0};
    buf_printf(&b, "{\"id\":\"1\",\"type\":\"kdeconnect.%s\",\"body\":%s}\n", type, body);
    const bool ok = fake_say(f, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Wait for a line that came through TLS.
 * @param f (FakePhone*)
 * @param ms (f64)
 * @param out (Buf*) empty
 * @return (int) 1: there it is, 0: none came, -1: the connection is over
 */
static inline int fake_line(FakePhone* f, f64 ms, Buf* out) {
    char b[4096];
    for (const f64 end = now_ms() + ms; now_ms() < end;) {
        const ptrdiff_t e = str_find_ch(buf_str(&f->in), '\n');
        if (e >= 0) {
            buf_put(out, f->in.p, (size_t)e);
            f->in.n -= (size_t)e + 1;
            memmove(f->in.p, f->in.p + e + 1, f->in.n);
            return 1;
        }
        const int n = SSL_read(f->ssl, b, sizeof b);
        if (n > 0)
            buf_put(&f->in, b, (size_t)n);
        else if (!fake_waits(f, n))
            return -1;
        else
            f->turn();
    }
    return 0;
}

/**
 * Wait for a line that came before TLS, a byte at a time, as nothing behind it may be lost.
 * @param f (FakePhone*)
 * @param out (Buf*) empty
 * @return (bool)
 */
static inline bool fake_first_line(FakePhone* f, Buf* out) {
    for (const f64 end = now_ms() + FAKE_MS; now_ms() < end;) {
        char c;
        const ptrdiff_t n = os_recv(f->fd, &c, 1);
        if (n == 1 && c == '\n')
            return true;
        if (n == 1)
            buf_putc(out, c);
        else if (!n || os_net_error() != EAGAIN)
            return false;
        else
            f->turn();
    }
    return false;
}

/**
 * Shake hands, and tell each other who we are once more.
 * @param f (FakePhone*)
 * @param server (bool) of TLS: whoever has connected is that
 * @return (bool)
 */
static inline bool fake_shake(FakePhone* f, bool server) {
    Buf me = {0}, line = {0};
    f->ssl = SSL_new(f->ctx);
    SSL_set_fd(f->ssl, f->fd);
    if (server)
        SSL_set_accept_state(f->ssl);
    else
        SSL_set_connect_state(f->ssl);
    const f64 end = now_ms() + FAKE_MS;
    int r;
    while ((r = SSL_do_handshake(f->ssl)) != 1) {
        if (now_ms() > end || !fake_waits(f, r))
            return false;
        f->turn();
    }
    X509* x     = SSL_get0_peer_certificate(f->ssl);
    u8* der     = NULL;
    const int n = i2d_X509(x, &der);
    f->peer.n   = 0;
    buf_put(&f->peer, der, (size_t)MAX(n, 0));
    OPENSSL_free(der);
    fake_identity(f, NULL, 0, &me);
    const bool ok = fake_say(f, buf_str(&me)) && fake_line(f, FAKE_MS, &line) == 1 &&
                    str_find(buf_str(&line), S("\"kdeconnect.identity\"")) >= 0 &&
                    str_find(buf_str(&line), S("incomingCapabilities")) >= 0;
    buf_free(&me);
    buf_free(&line);
    return ok;
}

/**
 * Speak first, over a connection that the phone has made.
 * @param f (FakePhone*)
 * @param fd (int)
 * @param target (const char*) the id of the computer
 * @return (bool)
 */
static inline bool fake_dialled(FakePhone* f, int fd, const char* target) {
    Buf b = {0};
    f->fd = fd;
    fake_identity(f, target, 0, &b);
    const bool ok = fake_raw(f, buf_str(&b)) && fake_shake(f, true);
    buf_free(&b);
    return ok;
}

/**
 * Answer over a connection that the computer has made.
 * @param f (FakePhone*)
 * @param fd (int)
 * @return (bool)
 */
static inline bool fake_answered(FakePhone* f, int fd) {
    Buf b = {0};
    f->fd = fd;
    const bool ok =
        fake_first_line(f, &b) && str_find(buf_str(&b), str_c(f->id)) >= 0 && fake_shake(f, false);
    buf_free(&b);
    return ok;
}

/**
 * Compute the characters that the phone shows while pairing.
 * @param f (const FakePhone*)
 * @param time (u64)
 * @param out (char[9])
 * @return (void)
 */
static inline void fake_key(const FakePhone* f, u64 time, char out[9]) {
    const u8* p = (const u8*)f->peer.p;
    X509* x     = d2i_X509(NULL, &p, (long)f->peer.n);
    u8 *a = NULL, *b = NULL, md[32];
    const int na = i2d_PUBKEY(X509_get0_pubkey(x), &a), nb = i2d_PUBKEY(f->key, &b);
    const int c      = memcmp(a, b, (size_t)MIN(na, nb));
    const bool first = c ? c > 0 : na > nb;
    char t[32];
    snprintf(t, sizeof t, "%llu", (unsigned long long)time);
    EVP_MD_CTX* m = EVP_MD_CTX_new();
    EVP_DigestInit_ex(m, EVP_sha256(), NULL);
    EVP_DigestUpdate(m, first ? a : b, (size_t)(first ? na : nb));
    EVP_DigestUpdate(m, first ? b : a, (size_t)(first ? nb : na));
    EVP_DigestUpdate(m, t, strlen(t));
    EVP_DigestFinal_ex(m, md, NULL);
    snprintf(out, 9, "%02X%02X%02X%02X", md[0], md[1], md[2], md[3]);
    EVP_MD_CTX_free(m);
    OPENSSL_free(a);
    OPENSSL_free(b);
    X509_free(x);
}

/**
 * Hash a text and some blocks of 32 bytes.
 * @param label (const char*) with its end
 * @param all (const u8*)
 * @param n (size_t) blocks
 * @param out (u8*)
 * @return (void)
 */
static inline void fake_hash(const char* label, const u8* all, size_t n, u8* out) {
    Buf b = {0};
    buf_put(&b, label, strlen(label) + 1);
    buf_put(&b, all, 32 * n);
    EVP_Digest(b.p, b.n, out, NULL, EVP_sha256(), NULL);
    buf_free(&b);
}

/**
 * Put the hashes of both certificates behind each other.
 * @param f (const FakePhone*)
 * @param first (bool) that of the phone comes first
 * @param out (u8[64])
 * @return (void)
 */
static inline void fake_certs(const FakePhone* f, bool first, u8 out[64]) {
    u8* der     = NULL;
    const int n = i2d_X509(f->cert, &der);
    EVP_Digest(der, (size_t)n, out + (first ? 0 : 32), NULL, EVP_sha256(), NULL);
    EVP_Digest(f->peer.p, f->peer.n, out + (first ? 32 : 0), NULL, EVP_sha256(), NULL);
    OPENSSL_free(der);
}

/**
 * Compute the commitment to a nonce of the phone.
 * @param f (const FakePhone*)
 * @param nonce (const u8*)
 * @param out (u8*)
 * @return (void)
 */
static inline void fake_commit(const FakePhone* f, const u8* nonce, u8* out) {
    u8 all[96];
    fake_certs(f, true, all);
    memcpy(all + 64, nonce, 32);
    fake_hash("GigaBrowse pairing 1, commitment", all, 3, out);
}

/**
 * Compute the characters that the phone shows as our own browser.
 * @param f (const FakePhone*)
 * @param began (bool) the phone did
 * @param mine (const u8*) its nonce
 * @param other (const u8*)
 * @param out (char[9])
 * @return (void)
 */
static inline void fake_shown(const FakePhone* f, bool began, const u8* mine, const u8* other,
                              char out[9]) {
    u8 certs[64], all[128], md[32];
    fake_certs(f, began, certs);
    memcpy(all, certs, 32);
    memcpy(all + 32, began ? mine : other, 32);
    memcpy(all + 64, certs + 32, 32);
    memcpy(all + 96, began ? other : mine, 32);
    fake_hash("GigaBrowse pairing 1, characters", all, 4, md);
    u64 v = (u64)md[0] << 24 | (u64)md[1] << 16 | (u64)md[2] << 8 | md[3];
    char six[6];
    v >>= 2;
    for (int i = 5; i >= 0; i--, v /= 32)
        six[i] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"[v % 32];
    snprintf(out, 9, "%.3s %.3s", six, six + 3);
}

/**
 * Send a step of pairing as our own browser.
 * @param f (FakePhone*)
 * @param step (int)
 * @param data (const u8*) 32 bytes, or NULL
 * @return (bool)
 */
static inline bool fake_step(FakePhone* f, int step, const u8* data) {
    Buf b = {0};
    buf_printf(&b, "{\"id\":1,\"type\":\"gigabrowse.pair\",\"body\":{\"step\":%d,\"proof\":\"",
               step);
    hex_put(&b, data, data ? 32 : 0);
    buf_puts(&b, S("\"}}\n"));
    const bool ok = fake_say(f, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Wait for a step of pairing.
 * @param f (FakePhone*)
 * @param step (int)
 * @param out (u8*) 32 bytes; left alone when the step has none
 * @return (bool) false: another packet about pairing came, or none
 */
static inline bool fake_hears_step(FakePhone* f, int step, u8* out) {
    Buf line = {0};
    char want[40];
    bool ok = false;
    snprintf(want, sizeof want, "\"step\":%d,\"proof\":\"", step);
    while (!ok && (line.n = 0, fake_line(f, 3000, &line)) == 1) {
        const ptrdiff_t at = str_find(buf_str(&line), str_c(want));
        if (at < 0 && str_find(buf_str(&line), S("pair\",")) >= 0)
            break;
        if (at < 0)
            continue;
        const Str rest = str_sub(buf_str(&line), (size_t)at + strlen(want), line.n);
        ok             = str_starts(rest, S("\"")) || hex_read(str_sub(rest, 0, 64), out, 32);
    }
    buf_free(&line);
    return ok;
}
#endif
