#include "internal.h"
#include <math.h>
#include <openssl/ec.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/srtp.h>
#include <openssl/x509.h>

enum { MTU = 1200, MAX_PRINTS = 4, MAX_CERTS = 16384 };

struct RtcIdentity {
    int refs;
    EVP_PKEY* key;
    X509* cert;
};

struct Dtls {
    DtlsHost h;
    SSL_CTX* ctx;
    SSL* ssl;
    Str in;
    RtcDtlsState state;
    bool client;
    int nprints;

    struct {
        const EVP_MD* md;
        u8 v[EVP_MAX_MD_SIZE];
        size_t n;
    } prints[MAX_PRINTS];
};

/**
 * Make a key and a certificate for one connection; they say nothing about anybody.
 * @return (RtcIdentity*)
 */
RtcIdentity* rtc_identity_new(void) {
    RtcIdentity* c  = xcalloc(1, sizeof *c);
    c->refs         = 1;
    c->key          = EVP_EC_gen("P-256");
    c->cert         = X509_new();
    X509_NAME* name = X509_NAME_new();
    char text[20];
    snprintf(text, sizeof text, "%08x%08x", rtc_random(), rtc_random());
    if (!c->key || !c->cert || !name)
        panic("no certificate");
    X509_set_version(c->cert, 2);
    ASN1_INTEGER_set_uint64(X509_get_serialNumber(c->cert), rtc_random());
    X509_gmtime_adj(X509_getm_notBefore(c->cert), -86400);
    X509_gmtime_adj(X509_getm_notAfter(c->cert), 30 * 86400);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const u8*)text, -1, -1, 0);
    X509_set_subject_name(c->cert, name);
    X509_set_issuer_name(c->cert, name);
    X509_NAME_free(name);
    X509_set_pubkey(c->cert, c->key);
    X509_sign(c->cert, c->key, EVP_sha256());
    return c;
}

/**
 * Add a reference.
 * @param c (RtcIdentity*)
 * @return (RtcIdentity*) c
 */
RtcIdentity* rtc_identity_ref(RtcIdentity* c) {
    __atomic_add_fetch(&c->refs, 1, __ATOMIC_RELAXED);
    return c;
}

/**
 * Drop a reference.
 * @param c (RtcIdentity*) NULL is allowed
 * @return (void)
 */
void rtc_identity_unref(RtcIdentity* c) {
    if (!c || __atomic_sub_fetch(&c->refs, 1, __ATOMIC_ACQ_REL))
        return;
    X509_free(c->cert);
    EVP_PKEY_free(c->key);
    free(c);
}

/**
 * Append the fingerprint as SDP has it.
 * @param c (const RtcIdentity*)
 * @param out (Buf*)
 * @return (void)
 */
void rtc_identity_print(const RtcIdentity* c, Buf* out) {
    u8 v[EVP_MAX_MD_SIZE];
    unsigned n = 0;
    X509_digest(c->cert, EVP_sha256(), v, &n);
    for (unsigned i = 0; i < n; i++)
        buf_printf(out, "%s%02X", i ? ":" : "", v[i]);
}

/**
 * BIO: a packet for the network.
 * @param b (BIO*)
 * @param p (const char*)
 * @param n (int)
 * @return (int)
 */
static int bio_write(BIO* b, const char* p, int n) {
    const Dtls* d = BIO_get_data(b);
    d->h.send(d->h.ud, str_n(p, (size_t)n));
    return n;
}

/**
 * BIO: the packet at hand, once.
 * @param b (BIO*)
 * @param out (char*)
 * @param cap (int)
 * @return (int)
 */
static int bio_read(BIO* b, char* out, int cap) {
    Dtls* d = BIO_get_data(b);
    BIO_clear_retry_flags(b);
    if (!d->in.n) {
        BIO_set_retry_read(b);
        return -1;
    }
    const int n = MIN(cap, (int)d->in.n);
    memcpy(out, d->in.p, (size_t)n);
    d->in = S("");
    return n;
}

/**
 * BIO: what else OpenSSL wants to know.
 * @param b (BIO*)
 * @param cmd (int)
 * @param num (long)
 * @param p (void*)
 * @return (long)
 */
static long bio_ctrl(BIO* b, int cmd, long num, void* p) {
    UNUSED(b);
    UNUSED(num);
    UNUSED(p);
    return cmd == BIO_CTRL_FLUSH ? 1 : cmd == BIO_CTRL_DGRAM_QUERY_MTU ? MTU : 0;
}

/**
 * Return the kind of BIO that the functions above make.
 * @return (const BIO_METHOD*)
 */
static const BIO_METHOD* bio_method(void) {
    static BIO_METHOD* _Atomic made;
    BIO_METHOD* m = made;
    if (m)
        return m;
    m = BIO_meth_new(BIO_get_new_index() | BIO_TYPE_SOURCE_SINK, "rtc");
    BIO_meth_set_write(m, bio_write);
    BIO_meth_set_read(m, bio_read);
    BIO_meth_set_ctrl(m, bio_ctrl);
    made = m;
    return m;
}

/**
 * Tell whether the certificate of the other end is one that was announced.
 * @param d (const Dtls*)
 * @param cert (const X509*) or NULL
 * @return (bool)
 */
static bool trusted(const Dtls* d, const X509* cert) {
    bool same = false;
    for (int i = 0; cert && i < d->nprints; i++) {
        u8 v[EVP_MAX_MD_SIZE];
        unsigned n = 0;
        same |= X509_digest(cert, d->prints[i].md, v, &n) && n == d->prints[i].n &&
                !memcmp(v, d->prints[i].v, n);
    }
    return same;
}

/**
 * Take the place of X509_verify_cert: only the fingerprint of a certificate counts, no name and no
 * authority. So nothing looks at what else a page's own peer has put into its certificates, which
 * can be made to cost a minute (CVE-2026-120664).
 * @param x (X509_STORE_CTX*)
 * @param ud (void*)
 * @return (int)
 */
static int accept_announced(X509_STORE_CTX* x, void* ud) {
    const SSL* ssl = X509_STORE_CTX_get_ex_data(x, SSL_get_ex_data_X509_STORE_CTX_idx());
    const bool ok  = trusted(SSL_get_app_data(ssl), X509_STORE_CTX_get0_cert(x));
    UNUSED(ud);
    X509_STORE_CTX_set_error(x, ok ? X509_V_OK : X509_V_ERR_CERT_REJECTED);
    return ok;
}

/**
 * Make one end.
 * @param c (const RtcIdentity*)
 * @param h (const DtlsHost*) copied
 * @return (Dtls*)
 */
Dtls* dtls_new(const RtcIdentity* c, const DtlsHost* h) {
    Dtls* d = xcalloc(1, sizeof *d);
    d->h    = *h;
    d->ctx  = SSL_CTX_new(DTLS_method());
    SSL_CTX_set_min_proto_version(d->ctx, DTLS1_2_VERSION);
    SSL_CTX_set_max_proto_version(d->ctx, DTLS1_2_VERSION);
    SSL_CTX_use_certificate(d->ctx, c->cert);
    SSL_CTX_use_PrivateKey(d->ctx, c->key);
    SSL_CTX_set_verify(d->ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, NULL);
    SSL_CTX_set_cert_verify_callback(d->ctx, accept_announced, NULL);
    SSL_CTX_set_max_cert_list(d->ctx, MAX_CERTS);
    SSL_CTX_set_cipher_list(d->ctx, "ECDHE+AESGCM:ECDHE+CHACHA20");
    SSL_CTX_set1_groups_list(d->ctx, "X25519:P-256:P-384");
    SSL_CTX_set_session_cache_mode(d->ctx, SSL_SESS_CACHE_OFF);
    SSL_CTX_set_options(d->ctx, SSL_OP_NO_TICKET | SSL_OP_NO_RENEGOTIATION |
                                    SSL_OP_NO_TX_CERTIFICATE_COMPRESSION |
                                    SSL_OP_NO_RX_CERTIFICATE_COMPRESSION);
    SSL_CTX_set_tlsext_use_srtp(d->ctx,
                                h->srtp ? h->srtp : "SRTP_AEAD_AES_128_GCM:SRTP_AES128_CM_SHA1_80");
    return d;
}

/**
 * Free one end, with a farewell to the other.
 * @param d (Dtls*) NULL is allowed
 * @return (void)
 */
void dtls_free(Dtls* d) {
    if (!d)
        return;
    if (d->ssl && d->state == RTC_DTLS_CONNECTED)
        SSL_shutdown(d->ssl);
    SSL_free(d->ssl);
    SSL_CTX_free(d->ctx);
    free(d);
}

/**
 * Add a fingerprint that the other end may have.
 * @param d (Dtls*)
 * @param algorithm (Str) as in SDP
 * @param fingerprint (Str)
 * @return (void)
 */
void dtls_peer(Dtls* d, Str algorithm, Str fingerprint) {
    const EVP_MD* md = str_ieq(algorithm, S("sha-256"))   ? EVP_sha256()
                       : str_ieq(algorithm, S("sha-384")) ? EVP_sha384()
                       : str_ieq(algorithm, S("sha-512")) ? EVP_sha512()
                                                          : NULL;
    if (!md || d->nprints >= MAX_PRINTS)
        return;
    u8 v[EVP_MAX_MD_SIZE];
    size_t n = 0;
    for (size_t i = 0; i + 1 < fingerprint.n && n < sizeof v; i += 3) {
        const int a = ch_hex(fingerprint.p[i]), b = ch_hex(fingerprint.p[i + 1]);
        if (a < 0 || b < 0)
            return;
        v[n++] = (u8)(a << 4 | b);
    }
    if (n != (size_t)EVP_MD_get_size(md))
        return;
    d->prints[d->nprints].md = md;
    d->prints[d->nprints].n  = n;
    memcpy(d->prints[d->nprints++].v, v, n);
}

/**
 * Go on with the handshake, and read what has come.
 * @param d (Dtls*)
 * @return (void)
 */
static void run(Dtls* d) {
    static _Thread_local char out[16384 + 256];
    ERR_clear_error();
    if (d->state == RTC_DTLS_CONNECTING) {
        const int r   = SSL_do_handshake(d->ssl);
        const int err = r == 1 ? 0 : SSL_get_error(d->ssl, r);
        if (r == 1)
            d->state = trusted(d, SSL_get0_peer_certificate(d->ssl)) ? RTC_DTLS_CONNECTED
                                                                     : RTC_DTLS_FAILED;
        else if (err != SSL_ERROR_WANT_READ && err != SSL_ERROR_WANT_WRITE) {
            char why[256];
            ERR_error_string_n(ERR_peek_last_error(), why, sizeof why);
            LOGI("rtc", "DTLS failed: %d %s", err, why);
            d->state = RTC_DTLS_FAILED;
        }
    }
    while (d->state == RTC_DTLS_CONNECTED) {
        const int n = SSL_read(d->ssl, out, sizeof out);
        if (n > 0) {
            d->h.data(d->h.ud, str_n(out, (size_t)n));
            continue;
        }
        if (SSL_get_error(d->ssl, n) == SSL_ERROR_ZERO_RETURN)
            d->state = RTC_DTLS_CLOSED;
        break;
    }
    ERR_clear_error();
}

/**
 * Begin the handshake.
 * @param d (Dtls*) with the fingerprint of the other end
 * @param client (bool) we begin
 * @return (void)
 */
void dtls_start(Dtls* d, bool client) {
    if (d->ssl)
        return;
    d->client = client;
    d->ssl    = SSL_new(d->ctx);
    SSL_set_app_data(d->ssl, d);
    BIO* b = BIO_new(bio_method());
    BIO_set_data(b, d);
    BIO_set_init(b, 1);
    SSL_set_bio(d->ssl, b, b);
    SSL_set_options(d->ssl, SSL_OP_NO_QUERY_MTU);
    DTLS_set_link_mtu(d->ssl, MTU);
    if (client)
        SSL_set_connect_state(d->ssl);
    else
        SSL_set_accept_state(d->ssl);
    d->state = RTC_DTLS_CONNECTING;
    run(d);
}

/**
 * Take a packet.
 * @param d (Dtls*)
 * @param packet (Str)
 * @return (void)
 */
void dtls_packet(Dtls* d, Str packet) {
    if (!d->ssl || d->state == RTC_DTLS_FAILED || d->state == RTC_DTLS_CLOSED)
        return;
    d->in = packet;
    run(d);
    d->in = S("");
}

/**
 * Send again what may have been lost.
 * @param d (Dtls*)
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 dtls_tick(Dtls* d, f64 now) {
    struct timeval left;
    if (!d->ssl || d->state != RTC_DTLS_CONNECTING || !DTLSv1_get_timeout(d->ssl, &left))
        return INFINITY;
    const f64 ms = (f64)left.tv_sec * 1000 + (f64)left.tv_usec / 1000;
    if (ms > 0)
        return now + ms;
    if (DTLSv1_handle_timeout(d->ssl) < 0)
        d->state = RTC_DTLS_FAILED;
    return now + 50;
}

/**
 * Return how it stands.
 * @param d (const Dtls*)
 * @return (RtcDtlsState)
 */
RtcDtlsState dtls_state(const Dtls* d) { return d->state; }

/**
 * Tell whether we began.
 * @param d (const Dtls*)
 * @return (bool)
 */
bool dtls_client(const Dtls* d) { return d->client; }

/**
 * Send bytes in one packet.
 * @param d (Dtls*)
 * @param bytes (Str)
 * @return (bool)
 */
bool dtls_send(Dtls* d, Str bytes) {
    return d->state == RTC_DTLS_CONNECTED && SSL_write(d->ssl, bytes.p, (int)bytes.n) > 0;
}

/**
 * Take the keys for sound and pictures out of the handshake.
 * @param d (Dtls*) connected
 * @param ours (u8[SRTP_KEY]) key and salt of what we send
 * @param theirs (u8[SRTP_KEY])
 * @return (int) the profile, 0 when none was agreed on
 */
int dtls_keys(Dtls* d, u8 ours[SRTP_KEY], u8 theirs[SRTP_KEY]) {
    static const char label[]               = "EXTRACTOR-dtls_srtp";
    const SRTP_PROTECTION_PROFILE* const pr = SSL_get_selected_srtp_profile(d->ssl);
    u8 all[2 * SRTP_KEY];
    if (!pr)
        return 0;
    const size_t salt = pr->id == SRTP_GCM ? 12 : 14;
    if (SSL_export_keying_material(d->ssl, all, 2 * (16 + salt), label, sizeof label - 1, NULL, 0,
                                   0) != 1)
        return 0;
    u8 *client = d->client ? ours : theirs, *server = d->client ? theirs : ours;
    memset(ours, 0, SRTP_KEY);
    memset(theirs, 0, SRTP_KEY);
    memcpy(client, all, 16);
    memcpy(server, all + 16, 16);
    memcpy(client + 16, all + 32, salt);
    memcpy(server + 16, all + 32 + salt, salt);
    OPENSSL_cleanse(all, sizeof all);
    return (int)pr->id;
}
