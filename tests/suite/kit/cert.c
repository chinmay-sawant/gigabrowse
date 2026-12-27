#include "server.h"
#include <openssl/pem.h>
#include <openssl/x509v3.h>

typedef struct Cert {
    EVP_PKEY* key;
    X509* x;
} Cert;

static SSL_CTX* contexts[PORT__N];

/**
 * Add an extension from its textual value.
 * @param x (X509*)
 * @param issuer (X509*)
 * @param nid (int)
 * @param value (const char*)
 * @return (void)
 */
static void extend(X509* x, X509* issuer, int nid, const char* value) {
    X509V3_CTX c;
    X509V3_set_ctx(&c, issuer, x, NULL, NULL, 0);
    X509_EXTENSION* e = X509V3_EXT_conf_nid(NULL, &c, nid, value);
    X509_add_ext(x, e, -1);
    X509_EXTENSION_free(e);
}

/**
 * Make a certificate, valid from yesterday.
 * @param name (const char*)
 * @param hosts (const char*) as subjectAltName; NULL: an authority
 * @param by (const Cert*) who signs it; NULL: it does itself
 * @param days (long) until it ends, may be negative
 * @return (Cert)
 */
static Cert certify(const char* name, const char* hosts, const Cert* by, long days) {
    Cert c             = {EVP_EC_gen("P-256"), X509_new()};
    static long serial = 7000;
    X509_set_version(c.x, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(c.x), (long)(wall_ms() / 1000) + serial++);
    X509_gmtime_adj(X509_getm_notBefore(c.x), -86400L * 30);
    X509_gmtime_adj(X509_getm_notAfter(c.x), 86400L * days);
    X509_set_pubkey(c.x, c.key);
    X509_NAME* subject = X509_NAME_new();
    X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_ASC, (const u8*)name, -1, -1, 0);
    X509_set_subject_name(c.x, subject);
    X509_NAME_free(subject);
    const Cert* signer = by ? by : &c;
    X509_set_issuer_name(c.x, X509_get_subject_name(signer->x));
    if (hosts)
        extend(c.x, signer->x, NID_subject_alt_name, hosts);
    extend(c.x, signer->x, NID_basic_constraints, hosts ? "critical,CA:FALSE" : "critical,CA:TRUE");
    if (!hosts)
        extend(c.x, signer->x, NID_key_usage, "critical,keyCertSign");
    X509_sign(c.x, signer->key, EVP_sha256());
    return c;
}

/**
 * Choose HTTP/2 when the client offers it.
 * @param s (SSL*)
 * @param out (const u8**)
 * @param n (u8*)
 * @param in (const u8*)
 * @param len (unsigned)
 * @param ud (void*)
 * @return (int)
 */
static int choose_protocol(SSL* s, const u8** out, u8* n, const u8* in, unsigned len, void* ud) {
    for (unsigned i = 0; i < len && i + in[i] < len; i += in[i] + 1u)
        if (in[i] == 2 && !memcmp(in + i + 1, "h2", 2)) {
            *out = in + i + 1;
            *n   = 2;
            return SSL_TLSEXT_ERR_OK;
        }
    return SSL_TLSEXT_ERR_NOACK;
}

/**
 * Make the context of a port and forget the certificate.
 * @param port (PortKind)
 * @param c (Cert)
 * @return (void)
 */
static void offer(PortKind port, Cert c) {
    SSL_CTX* x = SSL_CTX_new(TLS_server_method());
    SSL_CTX_use_certificate(x, c.x);
    SSL_CTX_use_PrivateKey(x, c.key);
    SSL_CTX_set_session_id_context(x, (const u8*)"suite", 5);
    if (port == PORT_HTTPS)
        SSL_CTX_set_alpn_select_cb(x, choose_protocol, NULL);
    if (port == PORT_OLD) {
        SSL_CTX_set_security_level(x, 0);
        SSL_CTX_set_min_proto_version(x, TLS1_VERSION);
        SSL_CTX_set_max_proto_version(x, TLS1_1_VERSION);
    }
    contexts[port] = x;
    X509_free(c.x);
    EVP_PKEY_free(c.key);
}

/**
 * Make all certificates and write the one of the authority.
 * @param ca_file (const char*)
 * @return (bool)
 */
bool tls_make(const char* ca_file) {
    static const char hosts[] = "DNS:localhost,DNS:a.localhost,DNS:b.localhost,DNS:*.a.localhost,"
                                "DNS:*.t.example,IP:127.0.0.1";
    Cert ca                   = certify("Suite authority", NULL, NULL, 30);
    FILE* f                   = fopen(ca_file, "w");
    bool ok                   = f && PEM_write_X509(f, ca.x) == 1;
    if (f)
        ok = fclose(f) == 0 && ok;
    offer(PORT_HTTPS, certify("localhost", hosts, &ca, 20));
    offer(PORT_EXPIRED, certify("localhost", hosts, &ca, -2));
    offer(PORT_SELF, certify("localhost", hosts, NULL, 20));
    offer(PORT_WRONG, certify("example.test", "DNS:example.test", &ca, 20));
    offer(PORT_OLD, certify("localhost", hosts, &ca, 20));
    X509_free(ca.x);
    EVP_PKEY_free(ca.key);
    return ok;
}

/**
 * Return the context of a port, or NULL when it speaks no TLS.
 * @param port (PortKind)
 * @return (SSL_CTX*)
 */
SSL_CTX* tls_for(PortKind port) { return contexts[port]; }
