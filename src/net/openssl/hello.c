#define tls_construct_extensions original_construct_extensions
#define ossl_ech_2bcompressed original_2bcompressed
#include <ssl/statem/extensions.c>
#undef tls_construct_extensions
#undef ossl_ech_2bcompressed
#include <openssl/rand.h>
#include "hello.h"

enum { BUILTINS = OSSL_NELEM(ext_defs) };

static CRYPTO_ONCE index_once = CRYPTO_ONCE_STATIC_INIT;
static int state_index;

/**
 * Free the state together with its connection (CRYPTO_EX_free).
 * @param parent (void*)
 * @param ptr (void*)
 * @param ad (CRYPTO_EX_DATA*)
 * @param idx (int)
 * @param argl (long)
 * @param argp (void*)
 * @return (void)
 */
static void state_free(void* parent, void* ptr, CRYPTO_EX_DATA* ad, int idx, long argl,
                       void* argp) {
    OPENSSL_free(ptr);
}

/**
 * Reserve the slot for the state of a connection.
 * @return (void)
 */
static void make_index(void) {
    state_index = SSL_get_ex_new_index(0, NULL, NULL, NULL, state_free);
}

/**
 * Return the state of a connection, made on first use.
 * @param s (SSL*)
 * @return (HelloState*) NULL when there is no memory
 */
HelloState* hello_state(SSL* s) {
    if (!CRYPTO_THREAD_run_once(&index_once, make_index) || state_index < 0)
        return NULL;
    HelloState* st = SSL_get_ex_data(s, state_index);
    if (st)
        return st;
    st = OPENSSL_zalloc(sizeof *st);
    if (st && !SSL_set_ex_data(s, state_index, st)) {
        OPENSSL_free(st);
        return NULL;
    }
    return st;
}

/**
 * Draw the order of the extensions for a connection. The two GREASE ones stay at the ends, and a
 * pre-shared key has to come last of all (RFC 8446, 4.2.11).
 * @param s (SSL_CONNECTION*)
 * @param st (HelloState*)
 * @return (int) 0 when there is no randomness
 */
static int draw_order(SSL_CONNECTION* s, HelloState* st) {
    size_t all = BUILTINS + s->cert->custext.meths_count, n = 0;
    uint32_t dice[HELLO_MAX_EXTENSIONS];
    if (!ossl_assert(all <= HELLO_MAX_EXTENSIONS) ||
        RAND_bytes_ex(SSL_CONNECTION_GET_CTX(s)->libctx, (unsigned char*)dice, sizeof dice, 0) <= 0)
        return 0;
    st->order[n++] = TLSEXT_IDX_grease1;
    for (size_t i = 0; i < all; i++)
        if (i != TLSEXT_IDX_grease1 && i != TLSEXT_IDX_grease2 && i != TLSEXT_IDX_psk)
            st->order[n++] = (unsigned char)i;
    for (size_t i = n - 1; i > 1; i--) {
        size_t j        = 1 + dice[i] % i;
        unsigned char t = st->order[i];
        st->order[i]    = st->order[j];
        st->order[j]    = t;
    }
    st->order[n++] = TLSEXT_IDX_grease2;
    st->order[n++] = TLSEXT_IDX_psk;
    st->n          = n;
    return 1;
}

/**
 * Move the GREASE value of signature_algorithms from the end of the list, where OpenSSL puts it, to
 * the front, where browsers have it. Does nothing to a list copied from the inner ClientHello.
 * @param pkt (WPACKET*) just after the extension
 * @param n (size_t) bytes of the extension
 * @return (void)
 */
static void grease_first(WPACKET* pkt, size_t n) {
    enum { HEAD = 6 };

    if (n < HEAD + 4)
        return;
    unsigned char* list = WPACKET_get_curr(pkt) - n + HEAD;
    unsigned char *end = WPACKET_get_curr(pkt), hi = end[-2], lo = end[-1];
    if (hi != lo || (lo & 15) != 10)
        return;
    memmove(list + 2, list, n - HEAD - 2);
    list[0] = hi;
    list[1] = lo;
}

/**
 * Append RSA with SHA-1 to signature_algorithms for QUIC: browsers name it there, and OpenSSL
 * leaves it out of a hello for TLS 1.3 alone. A server that used it would still be refused.
 * @param s (const SSL_CONNECTION*)
 * @param pkt (WPACKET*) just after the extension
 * @param n (size_t) bytes of the extension
 * @return (int)
 */
static int add_sha1(const SSL_CONNECTION* s, WPACKET* pkt, size_t n) {
    enum { HEAD = 6, SHA1 = TLSEXT_SIGALG_rsa_pkcs1_sha1 };

    const unsigned char* end = WPACKET_get_curr(pkt);
    if (!SSL_IS_QUIC_HANDSHAKE(s) || n < HEAD + 2 ||
        (end[-2] == SHA1 >> 8 && end[-1] == (SHA1 & 255)))
        return 1;
    if (!WPACKET_put_bytes_u16(pkt, SHA1))
        return 0;
    unsigned char* head = WPACKET_get_curr(pkt) - n - 2;
    head[2]             = (unsigned char)((n - 2) >> 8);
    head[3]             = (unsigned char)(n - 2);
    head[4]             = (unsigned char)((n - 4) >> 8);
    head[5]             = (unsigned char)(n - 4);
    return 1;
}

/**
 * Tell whether the message being built is the inner ClientHello.
 * @param s (const SSL_CONNECTION*)
 * @return (bool)
 */
static bool in_inner(const SSL_CONNECTION* s) {
    return s->ext.ech.attempted && s->ext.ech.ch_depth == 1;
}

/**
 * Tell whether an extension has a meaning for TLS 1.2 only, so that the inner hello goes without.
 * @param i (size_t) index in OpenSSL's table
 * @return (bool)
 */
static bool only_outer(size_t i) {
    return i == TLSEXT_IDX_renegotiate || i == TLSEXT_IDX_ec_point_formats ||
           i == TLSEXT_IDX_session_ticket || i == TLSEXT_IDX_extended_master_secret;
}

/**
 * Tell whether the inner hello only refers to an extension of the outer one, in the place of
 * OpenSSL's function of this name.
 * @param i (size_t)
 * @return (int)
 */
int ossl_ech_2bcompressed(size_t i) {
    return only_outer(i) || i == TLSEXT_IDX_supported_versions ? 0 : original_2bcompressed(i);
}

/**
 * Append one extension of OpenSSL's table.
 * @param s (SSL_CONNECTION*)
 * @param pkt (WPACKET*)
 * @param i (size_t)
 * @param max_version (int)
 * @return (int) 0 on failure, which SSLfatal has recorded
 */
static int add_builtin(SSL_CONNECTION* s, WPACKET* pkt, size_t i, int max_version) {
    const EXTENSION_DEFINITION* def = &ext_defs[i];
    size_t before, after;
    if (!def->construct_ctos ||
        !should_add_extension(s, def->context, SSL_EXT_CLIENT_HELLO, max_version))
        return 1;
    bool twice         = only_outer(i) || i == TLSEXT_IDX_supported_versions;
    s->ext.ech.ext_ind = (int)(twice ? TLSEXT_IDX_server_name : i);
    if (!WPACKET_get_total_written(pkt, &before))
        return 0;
    bool encodes = i == TLSEXT_IDX_ech && s->ext.ech.attempted;
    int oldest   = s->min_proto_version;
    if (encodes || in_inner(s))
        s->min_proto_version = TLS1_3_VERSION;
    EXT_RETURN r         = def->construct_ctos(s, pkt, SSL_EXT_CLIENT_HELLO, NULL, 0);
    s->min_proto_version = oldest;
    if (r == EXT_RETURN_FAIL || !WPACKET_get_total_written(pkt, &after) ||
        (encodes && !ssl_set_client_disabled(s)))
        return 0;
    if (r == EXT_RETURN_SENT)
        s->ext.extflags[i] |= SSL_EXT_FLAG_SENT;
    if (i == TLSEXT_IDX_signature_algorithms) {
        grease_first(pkt, after - before);
        return add_sha1(s, pkt, after - before);
    }
    return 1;
}

/**
 * Append one extension of those added with SSL_CTX_add_custom_ext: the original adds all it sees,
 * so it gets to see one.
 * @param s (SSL_CONNECTION*)
 * @param pkt (WPACKET*)
 * @param k (size_t)
 * @param max_version (int)
 * @return (int)
 */
static int add_custom(SSL_CONNECTION* s, WPACKET* pkt, size_t k, int max_version) {
    custom_ext_methods* list = &s->cert->custext;
    custom_ext_methods all   = *list;
    if (k >= all.meths_count)
        return 1;
    list->meths       = all.meths + k;
    list->meths_count = 1;
    int ok            = custom_ext_add(s, SSL_EXT_CLIENT_HELLO, pkt, NULL, 0, max_version);
    *list             = all;
    return ok;
}

/**
 * Append a GREASE extension to the inner hello, and note that the outer one has it too.
 * @param s (SSL_CONNECTION*)
 * @param pkt (WPACKET*)
 * @param i (size_t)
 * @param max_version (int)
 * @return (int)
 */
static int add_shared_grease(SSL_CONNECTION* s, WPACKET* pkt, size_t i, int max_version) {
    if (!(s->options & SSL_OP_GREASE))
        return 1;
    int which = i == TLSEXT_IDX_grease1 ? OSSL_GREASE_EXT1 : OSSL_GREASE_EXT2;
    if (s->ext.ech.n_outer_only >= OSSL_ECH_OUTERS_MAX || !add_builtin(s, pkt, i, max_version))
        return 0;
    s->ext.ech.outer_only[s->ext.ech.n_outer_only++] = ossl_grease_value(s, which);
    return 1;
}

/**
 * Append the extensions of the inner hello: first those that the outer one repeats, in their order
 * there, then the others in the order of the table, because that is how ossl_ech_encode_inner
 * describes them to the server.
 * @param s (SSL_CONNECTION*)
 * @param pkt (WPACKET*)
 * @param st (const HelloState*)
 * @param max_version (int)
 * @return (int)
 */
static int add_inner(SSL_CONNECTION* s, WPACKET* pkt, const HelloState* st, int max_version) {
    int ok = 1;
    for (size_t k = 0; ok && k < st->n; k++) {
        size_t i = st->order[k];
        if (i >= BUILTINS)
            ok = add_custom(s, pkt, i - BUILTINS, max_version);
        else if (i == TLSEXT_IDX_grease1 || i == TLSEXT_IDX_grease2)
            ok = add_shared_grease(s, pkt, i, max_version);
        else if (ossl_ech_2bcompressed(i))
            ok = add_builtin(s, pkt, i, max_version);
    }
    for (size_t i = 0; ok && i < BUILTINS; i++)
        if (!ossl_ech_2bcompressed(i) && !only_outer(i) && i != TLSEXT_IDX_grease1 &&
            i != TLSEXT_IDX_grease2)
            ok = add_builtin(s, pkt, i, max_version);
    return ok;
}

/**
 * Append all extensions of a ClientHello in the order drawn for the connection.
 * @param s (SSL_CONNECTION*)
 * @param pkt (WPACKET*)
 * @param max_version (int)
 * @return (int)
 */
static int add_all(SSL_CONNECTION* s, WPACKET* pkt, int max_version) {
    HelloState* st = hello_state(SSL_CONNECTION_GET_SSL(s));
    if (!st || (!st->n && !draw_order(s, st)))
        return 0;
    if (in_inner(s))
        return add_inner(s, pkt, st, max_version);
    for (size_t k = 0; k < st->n; k++) {
        size_t i = st->order[k];
        if (!(i < BUILTINS ? add_builtin(s, pkt, i, max_version)
                           : add_custom(s, pkt, i - BUILTINS, max_version)))
            return 0;
    }
    return 1;
}

/**
 * Append the block of extensions to a message, in the place of OpenSSL's function of this name.
 * @param s (SSL_CONNECTION*)
 * @param pkt (WPACKET*)
 * @param context (unsigned)
 * @param x (X509*)
 * @param chainidx (size_t)
 * @return (int) 0 on failure, which SSLfatal has recorded
 */
int tls_construct_extensions(SSL_CONNECTION* s, WPACKET* pkt, unsigned context, X509* x,
                             size_t chainidx) {
    if (s->server || context != SSL_EXT_CLIENT_HELLO)
        return original_construct_extensions(s, pkt, context, x, chainidx);
    int min_version, max_version = 0;
    int reason = ssl_get_min_max_version(s, &min_version, &max_version, NULL);
    if (reason) {
        SSLfatal(s, SSL_AD_INTERNAL_ERROR, reason);
        return 0;
    }
    if (!s->ext.ech.attempted || in_inner(s))
        custom_ext_init(&s->cert->custext);
    if (!WPACKET_start_sub_packet_u16(pkt) || !add_all(s, pkt, max_version)) {
        if (!ossl_statem_in_error(s))
            SSLfatal(s, SSL_AD_INTERNAL_ERROR, ERR_R_INTERNAL_ERROR);
        return 0;
    }
    bool open =
        s->ext.ech.attempted && s->ext.ech.ch_depth != 1 && s->ext.ech.grease != OSSL_ECH_IS_GREASE;
    if (!open && !WPACKET_close(pkt)) {
        SSLfatal(s, SSL_AD_INTERNAL_ERROR, ERR_R_INTERNAL_ERROR);
        return 0;
    }
    return 1;
}
