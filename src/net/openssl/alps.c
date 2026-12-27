#define ossl_statem_client_write_transition original_write_transition
#define ossl_statem_client_construct_message original_construct_message
#define ssl_cipher_list_to_bytes hello_ciphers
#include <ssl/statem/statem_clnt.c>
#undef ossl_statem_client_write_transition
#undef ossl_statem_client_construct_message
#undef ssl_cipher_list_to_bytes
#include "hello.h"

int ssl_cipher_list_to_bytes(SSL_CONNECTION* s, STACK_OF(SSL_CIPHER) * list, WPACKET* pkt);

enum { STATE_SETTINGS = TLS_ST_SW_ENCRYPTED_EXTENSIONS, EXT_ALPS = 17613 };

/**
 * Write the cipher suites of a ClientHello. The inner one of an encrypted ClientHello offers those
 * of TLS 1.3 alone, see hello.c.
 * @param s (SSL_CONNECTION*)
 * @param list (STACK_OF(SSL_CIPHER)*)
 * @param pkt (WPACKET*)
 * @return (int)
 */
int hello_ciphers(SSL_CONNECTION* s, STACK_OF(SSL_CIPHER) * list, WPACKET* pkt) {
    int oldest = s->min_proto_version;
    if (s->ext.ech.attempted && s->ext.ech.ch_depth == 1)
        s->min_proto_version = TLS1_3_VERSION;
    int ok               = ssl_cipher_list_to_bytes(s, list, pkt);
    s->min_proto_version = oldest;
    return ok;
}

/**
 * Write the message: one extension without content, for we have no settings to tell.
 * @param s (SSL_CONNECTION*)
 * @param pkt (WPACKET*)
 * @return (CON_FUNC_RETURN)
 */
static CON_FUNC_RETURN construct_settings(SSL_CONNECTION* s, WPACKET* pkt) {
    if (s->options & SSL_OP_ENABLE_MIDDLEBOX_COMPAT) {
        if (!SSL_CONNECTION_GET_SSL(s)->method->ssl3_enc->change_cipher_state(
                s, SSL3_CC_HANDSHAKE | SSL3_CHANGE_CIPHER_CLIENT_WRITE))
            return CON_FUNC_ERROR;
        s->options &= ~SSL_OP_ENABLE_MIDDLEBOX_COMPAT;
    }
    if (!WPACKET_start_sub_packet_u16(pkt) || !WPACKET_put_bytes_u16(pkt, EXT_ALPS) ||
        !WPACKET_put_bytes_u16(pkt, 0) || !WPACKET_close(pkt)) {
        SSLfatal(s, SSL_AD_INTERNAL_ERROR, ERR_R_INTERNAL_ERROR);
        return CON_FUNC_ERROR;
    }
    return CON_FUNC_SUCCESS;
}

/**
 * Choose the next message to write, in the place of OpenSSL's function of this name.
 * @param s (SSL_CONNECTION*)
 * @return (WRITE_TRAN)
 */
WRITE_TRAN ossl_statem_client_write_transition(SSL_CONNECTION* s) {
    OSSL_STATEM* st = &s->statem;
    if (st->hand_state == STATE_SETTINGS)
        st->hand_state = TLS_ST_CW_CHANGE;
    WRITE_TRAN r = original_write_transition(s);
    bool second  = st->hand_state == TLS_ST_CW_FINISHED || st->hand_state == TLS_ST_CW_CERT ||
                  st->hand_state == TLS_ST_CW_COMP_CERT;
    if (r != WRITE_TRAN_CONTINUE || !second || !SSL_CONNECTION_IS_TLS13(s))
        return r;
    HelloState* hello = hello_state(SSL_CONNECTION_GET_SSL(s));
    if (hello && hello->settings) {
        hello->settings = false;
        st->hand_state  = STATE_SETTINGS;
    }
    return r;
}

/**
 * Return what writes the message of the current state, in the place of OpenSSL's function.
 * @param s (SSL_CONNECTION*)
 * @param confunc (confunc_f*)
 * @param mt (int*)
 * @return (int) 0 on failure
 */
int ossl_statem_client_construct_message(SSL_CONNECTION* s, confunc_f* confunc, int* mt) {
    if (s->statem.hand_state != STATE_SETTINGS)
        return original_construct_message(s, confunc, mt);
    *confunc = construct_settings;
    *mt      = SSL3_MT_ENCRYPTED_EXTENSIONS;
    return 1;
}
