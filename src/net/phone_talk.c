#include "phonelink.h"
#include <openssl/err.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

enum {
    LINE_STRANGER = 8 << 10,
    LINE_FRIEND   = 256 << 10,
    STRANGER_MOST = 96 << 10,
    PACKETS_MOST  = 24,
    FRIEND_BURST  = 300,
    FRIEND_RATE   = 20,
    CERTS_MOST    = 16 << 10
};

typedef enum { AT_LINE, AT_ASKED, AT_SHAKE, AT_WHO, AT_UP } TalkAt;

typedef struct Talk {
    u32 conn;
    TalkAt at;
    bool dialled, trusted;
    bool waiting;
    bool skipping;
    char id[PHONE_ID_MOST + 1];
    SSL* ssl;
    BIO *in, *out;
    Buf line;
    Buf early;
    size_t got;
    f64 may, may_at;
} Talk;

struct PhoneTalk {
    void (*tell)(void* ud, const PhoneMsg* m);
    void* ud;
    SSL_CTX* ctx;
    Buf id, name;
    Talk talks[PHONE_CONNS];
};

/**
 * Have OpenSSL read what it reads once, without its configuration file.
 * @return (void)
 */
void phone_talk_ready(void) {
    u8 seed[16];
    OPENSSL_init_ssl(OPENSSL_INIT_NO_LOAD_CONFIG | OPENSSL_INIT_LOAD_SSL_STRINGS |
                         OPENSSL_INIT_LOAD_CRYPTO_STRINGS,
                     NULL);
    RAND_bytes(seed, sizeof seed);
}

/**
 * Make a talker.
 * @param tell (void (*)(void* ud, const PhoneMsg* m))
 * @param ud (void*)
 * @return (PhoneTalk*)
 */
PhoneTalk* phone_talk_new(void (*tell)(void* ud, const PhoneMsg* m), void* ud) {
    PhoneTalk* t = xcalloc(1, sizeof *t);
    t->tell      = tell;
    t->ud        = ud;
    phone_talk_ready();
    return t;
}

/**
 * Free what a connection has, and its place.
 * @param k (Talk*)
 * @return (void)
 */
static void talk_free(Talk* k) {
    SSL_free(k->ssl);
    if (k->line.cap)
        OPENSSL_cleanse(k->line.p, k->line.cap);
    buf_free(&k->line);
    buf_free(&k->early);
    *k = (Talk){0};
}

/**
 * Free a talker with all its connections.
 * @param t (PhoneTalk*) or NULL
 * @return (void)
 */
void phone_talk_free(PhoneTalk* t) {
    if (!t)
        return;
    for (int i = 0; i < PHONE_CONNS; i++)
        talk_free(&t->talks[i]);
    SSL_CTX_free(t->ctx);
    buf_free(&t->id);
    buf_free(&t->name);
    free(t);
}

/**
 * End a connection and say so.
 * @param t (PhoneTalk*)
 * @param k (Talk*)
 * @return (void)
 */
static void over(PhoneTalk* t, Talk* k) {
    const u32 conn = k->conn;
    if (!conn)
        return;
    talk_free(k);
    t->tell(t->ud, &(PhoneMsg){.what = PHONE_OVER, .conn = conn});
}

/**
 * Take every certificate; the browser compares it with the one of the pairing.
 * @param x (X509_STORE_CTX*)
 * @param ud (void*)
 * @return (int)
 */
static int any_cert(X509_STORE_CTX* x, void* ud) {
    UNUSED(ud);
    X509_STORE_CTX_set_error(x, X509_V_OK);
    return 1;
}

/**
 * Get to know who this computer is.
 * @param t (PhoneTalk*)
 * @param m (const PhoneMsg*)
 * @return (void)
 */
static void begin(PhoneTalk* t, const PhoneMsg* m) {
    const u8 *kp = (const u8*)m->key.p, *cp = (const u8*)m->cert.p;
    EVP_PKEY* key = d2i_AutoPrivateKey(NULL, &kp, (long)m->key.n);
    X509* cert    = d2i_X509(NULL, &cp, (long)m->cert.n);
    SSL_CTX* c    = t->ctx ? NULL : SSL_CTX_new(TLS_method());
    if (c && key && cert && SSL_CTX_set_min_proto_version(c, TLS1_2_VERSION) == 1 &&
        SSL_CTX_use_certificate(c, cert) == 1 && SSL_CTX_use_PrivateKey(c, key) == 1) {
        SSL_CTX_set_options(c, SSL_OP_NO_RENEGOTIATION | SSL_OP_NO_TICKET | SSL_OP_NO_COMPRESSION |
                                   SSL_OP_NO_TX_CERTIFICATE_COMPRESSION |
                                   SSL_OP_NO_RX_CERTIFICATE_COMPRESSION);
        SSL_CTX_set_session_cache_mode(c, SSL_SESS_CACHE_OFF);
        SSL_CTX_set_num_tickets(c, 0);
        SSL_CTX_set_max_cert_list(c, CERTS_MOST);
        SSL_CTX_set_verify(c, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, NULL);
        SSL_CTX_set_cert_verify_callback(c, any_cert, NULL);
        t->ctx = c;
        buf_puts(&t->id, m->id);
        buf_puts(&t->name, m->name);
    } else
        SSL_CTX_free(c);
    X509_free(cert);
    EVP_PKEY_free(key);
}

/**
 * Hand out bytes that are to be sent.
 * @param t (PhoneTalk*)
 * @param k (const Talk*)
 * @param s (Str)
 * @return (void)
 */
static void send_out(PhoneTalk* t, const Talk* k, Str s) {
    while (s.n) {
        const Str part = str_sub(s, 0, PHONE_BYTES);
        s              = str_sub(s, part.n, s.n);
        t->tell(t->ud, &(PhoneMsg){.what = PHONE_OUT, .conn = k->conn, .data = part});
    }
}

/**
 * Hand out what TLS has written.
 * @param t (PhoneTalk*)
 * @param k (Talk*)
 * @return (void)
 */
static void flush(PhoneTalk* t, Talk* k) {
    char* p      = NULL;
    const long n = k->out ? BIO_get_mem_data(k->out, &p) : 0;
    if (n > 0)
        send_out(t, k, str_n(p, (size_t)n));
    if (n > 0)
        BIO_reset(k->out);
}

/**
 * Send a packet, once TLS is there.
 * @param t (PhoneTalk*)
 * @param k (Talk*)
 * @param b (Buf*) is freed
 * @return (void)
 */
static void send_packet(PhoneTalk* t, Talk* k, Buf* b) {
    if (k->ssl && k->at >= AT_WHO)
        SSL_write(k->ssl, b->p, (int)b->n);
    ERR_clear_error();
    buf_free(b);
    flush(t, k);
}

/**
 * Begin TLS: as the server when we have connected.
 * @param t (PhoneTalk*)
 * @param k (Talk*)
 * @return (void)
 */
static void shake(PhoneTalk* t, Talk* k) {
    k->ssl = SSL_new(t->ctx);
    k->in  = BIO_new(BIO_s_mem());
    k->out = BIO_new(BIO_s_mem());
    if (!k->ssl || !k->in || !k->out) {
        BIO_free(k->in);
        BIO_free(k->out);
        over(t, k);
        return;
    }
    BIO_set_mem_eof_return(k->in, -1);
    BIO_set_mem_eof_return(k->out, -1);
    SSL_set_bio(k->ssl, k->in, k->out);
    if (k->dialled)
        SSL_set_accept_state(k->ssl);
    else
        SSL_set_connect_state(k->ssl);
    k->at = AT_SHAKE;
}

/**
 * Tell who is at the other end, with its certificate.
 * @param t (PhoneTalk*)
 * @param k (Talk*)
 * @param who (const PhonePacket*) what it says inside TLS
 * @return (bool) false: there is no certificate that we can take
 */
static bool tell_up(PhoneTalk* t, Talk* k, const PhonePacket* who) {
    X509* x = SSL_get0_peer_certificate(k->ssl);
    u8 *der = NULL, *open = NULL;
    const int n   = x ? i2d_X509(x, &der) : 0;
    EVP_PKEY* pk  = x ? X509_get0_pubkey(x) : NULL;
    const int m   = pk ? i2d_PUBKEY(pk, &open) : 0;
    const bool ok = n > 0 && n <= PHONE_CERT && m > 0 && m <= PHONE_PUBLIC;
    if (ok) {
        k->at      = AT_UP;
        k->waiting = true;
        t->tell(t->ud, &(PhoneMsg){.what = PHONE_UP,
                                   .conn = k->conn,
                                   .id   = str_c(k->id),
                                   .name = who->name,
                                   .on   = k->dialled,
                                   .n    = who->ours,
                                   .cert = str_n((char*)der, (size_t)n),
                                   .open = str_n((char*)open, (size_t)m)});
    }
    OPENSSL_free(der);
    OPENSSL_free(open);
    ERR_clear_error();
    return ok;
}

/**
 * Tell whether somebody may send one more packet.
 * @param k (Talk*)
 * @return (bool)
 */
static bool counts(Talk* k) {
    const f64 now  = now_ms();
    const f64 most = k->trusted ? FRIEND_BURST : PACKETS_MOST;
    if (!k->may_at)
        k->may = most;
    else if (k->trusted)
        k->may = MIN(most, k->may + (now - k->may_at) / 1000 * FRIEND_RATE);
    k->may_at = now;
    return --k->may >= 0;
}

/**
 * Handle a packet that came through TLS.
 * @param t (PhoneTalk*)
 * @param k (Talk*)
 * @param line (Str)
 * @return (bool) false: the connection is to end
 */
static bool take_packet(PhoneTalk* t, Talk* k, Str line) {
    Arena a = {0};
    PhonePacket p;
    bool ok = counts(k) && phone_packet_read(&a, line, k->trusted, &p);
    if (ok && k->at == AT_WHO)
        ok = p.kind == PACKET_IDENTITY && p.version == PHONE_PROTOCOL && p.name.n &&
             str_eq(p.id, str_c(k->id)) && tell_up(t, k, &p);
    else if (ok && p.kind == PACKET_PAIR)
        t->tell(t->ud,
                &(PhoneMsg){.what = PHONE_ASKED, .conn = k->conn, .on = p.pair, .time = p.time});
    else if (ok && p.kind == PACKET_STEP)
        t->tell(t->ud,
                &(PhoneMsg){.what = PHONE_PROOF,
                            .conn = k->conn,
                            .n    = p.step,
                            .data = str_n((char*)p.proof, p.step == STEP_YES ? 0 : PHONE_PROOF_N)});
    else if (ok && p.kind == PACKET_GIFT)
        t->tell(t->ud, &(PhoneMsg){.what  = PHONE_GOT,
                                   .conn  = k->conn,
                                   .n     = p.gift,
                                   .text  = p.text,
                                   .link  = p.link,
                                   .code  = p.code,
                                   .host  = p.host,
                                   .frame = p.frame,
                                   .name  = p.from});
    arena_free(&a);
    return ok;
}

/**
 * Take the lines out of what came.
 * @param t (PhoneTalk*)
 * @param k (Talk*)
 * @param s (Str)
 * @return (bool) false: the connection is to end
 */
static bool take_lines(PhoneTalk* t, Talk* k, Str s) {
    while (s.n) {
        if (k->waiting) {
            buf_puts(&k->early, s);
            return true;
        }
        const ptrdiff_t e = str_find_ch(s, '\n');
        const Str part    = e < 0 ? s : str_sub(s, 0, (size_t)e);
        s                 = str_sub(s, part.n + 1, s.n);
        if (k->line.n + part.n > (k->trusted ? LINE_FRIEND : LINE_STRANGER)) {
            if (!k->trusted)
                return false;
            k->skipping = true;
        }
        if (!k->skipping)
            buf_puts(&k->line, part);
        if (e < 0)
            return true;
        const bool ok =
            k->skipping || !str_trim(buf_str(&k->line)).n || take_packet(t, k, buf_str(&k->line));
        if (k->line.n)
            OPENSSL_cleanse(k->line.p, k->line.n);
        k->line.n   = 0;
        k->skipping = false;
        if (!ok)
            return false;
    }
    return true;
}

/**
 * Go on with TLS as far as what came allows, and with what is in it.
 * @param t (PhoneTalk*)
 * @param k (Talk*)
 * @return (void)
 */
static void go_on(PhoneTalk* t, Talk* k) {
    char b[8192];
    bool ok = true;
    if (k->at == AT_SHAKE) {
        const int r = SSL_do_handshake(k->ssl);
        ok          = r == 1 || SSL_get_error(k->ssl, r) == SSL_ERROR_WANT_READ;
        if (r == 1) {
            Buf who = {0};
            k->at   = AT_WHO;
            phone_put_identity(
                &who,
                &(PhoneIdentity){.id = buf_str(&t->id), .name = buf_str(&t->name), .whole = true});
            send_packet(t, k, &who);
        }
    }
    while (ok && k->at >= AT_WHO && !k->waiting) {
        const int n = SSL_read(k->ssl, b, sizeof b);
        if (n <= 0) {
            ok = SSL_get_error(k->ssl, n) == SSL_ERROR_WANT_READ;
            break;
        }
        ok = take_lines(t, k, str_n(b, (size_t)n));
    }
    OPENSSL_cleanse(b, sizeof b);
    ERR_clear_error();
    flush(t, k);
    if (!ok)
        over(t, k);
}

/**
 * Read the line in which somebody who has connected says who it is.
 * @param t (PhoneTalk*)
 * @param k (Talk*)
 * @return (void)
 */
static void first_line(PhoneTalk* t, Talk* k) {
    const ptrdiff_t e = str_find_ch(buf_str(&k->early), '\n');
    Arena a           = {0};
    PhonePacket p;
    if (e < 0 && k->early.n <= LINE_STRANGER)
        return;
    const bool ok = e >= 0 && e <= LINE_STRANGER &&
                    phone_packet_read(&a, str_sub(buf_str(&k->early), 0, (size_t)e), false, &p) &&
                    p.kind == PACKET_IDENTITY && phone_id_ok(p.id) && p.version == PHONE_PROTOCOL &&
                    (!p.target.n || str_eq(p.target, buf_str(&t->id))) &&
                    (!p.target_version || p.target_version == PHONE_PROTOCOL) &&
                    !str_eq(p.id, buf_str(&t->id));
    if (ok) {
        const size_t used = (size_t)e + 1;
        memcpy(k->id, p.id.p, p.id.n);
        k->id[p.id.n] = 0;
        k->early.n -= used;
        memmove(k->early.p, k->early.p + used, k->early.n);
        k->at = AT_ASKED;
        t->tell(t->ud, &(PhoneMsg){.what = PHONE_HELLO, .conn = k->conn, .id = str_c(k->id)});
    }
    arena_free(&a);
    if (!ok)
        over(t, k);
}

/**
 * Take bytes that came.
 * @param t (PhoneTalk*)
 * @param k (Talk*)
 * @param s (Str)
 * @return (void)
 */
static void come_in(PhoneTalk* t, Talk* k, Str s) {
    if (!k->trusted && (k->got += s.n) > STRANGER_MOST) {
        over(t, k);
        return;
    }
    if (k->at <= AT_ASKED) {
        buf_puts(&k->early, s);
        if (k->at == AT_LINE)
            first_line(t, k);
        return;
    }
    BIO_write(k->in, s.p, (int)s.n);
    go_on(t, k);
}

/**
 * Let somebody who has said who it is go on.
 * @param t (PhoneTalk*)
 * @param k (Talk*)
 * @return (void)
 */
static void let_in(PhoneTalk* t, Talk* k) {
    shake(t, k);
    if (!k->conn)
        return;
    if (k->early.n)
        BIO_write(k->in, k->early.p, (int)k->early.n);
    buf_free(&k->early);
    go_on(t, k);
}

/**
 * Go on with somebody of whom it is known now whether it is paired.
 * @param t (PhoneTalk*)
 * @param k (Talk*)
 * @param friend (bool)
 * @return (void)
 */
static void trust(PhoneTalk* t, Talk* k, bool friend) {
    Buf held   = k->early;
    k->early   = (Buf){0};
    k->trusted = friend;
    k->waiting = false;
    k->may_at  = 0;
    if (take_lines(t, k, buf_str(&held)))
        go_on(t, k);
    else
        over(t, k);
    if (held.n)
        OPENSSL_cleanse(held.p, held.n);
    buf_free(&held);
}

/**
 * Begin with a new connection.
 * @param t (PhoneTalk*)
 * @param m (const PhoneMsg*)
 * @return (void)
 */
static void open_talk(PhoneTalk* t, const PhoneMsg* m) {
    Talk* k = NULL;
    for (int i = 0; i < PHONE_CONNS && !k; i++)
        k = t->talks[i].conn ? NULL : &t->talks[i];
    if (!k || !t->ctx || (m->on && !phone_id_ok(m->id))) {
        t->tell(t->ud, &(PhoneMsg){.what = PHONE_OVER, .conn = m->conn});
        return;
    }
    *k = (Talk){.conn = m->conn, .dialled = m->on};
    if (!m->on)
        return;
    Buf line = {0};
    memcpy(k->id, m->id.p, m->id.n);
    phone_put_identity(
        &line,
        &(PhoneIdentity){.id = buf_str(&t->id), .name = buf_str(&t->name), .target = str_c(k->id)});
    send_out(t, k, buf_str(&line));
    buf_free(&line);
    let_in(t, k);
}

/**
 * Read a datagram: a device says that it listens somewhere.
 * @param t (PhoneTalk*)
 * @param m (const PhoneMsg*)
 * @return (void)
 */
static void hear(PhoneTalk* t, const PhoneMsg* m) {
    Arena a = {0};
    PhonePacket p;
    if (m->data.n <= PHONE_DATAGRAM && phone_packet_read(&a, m->data, false, &p) &&
        p.kind == PACKET_IDENTITY && phone_id_ok(p.id) && p.version == PHONE_PROTOCOL && p.port &&
        !str_eq(p.id, buf_str(&t->id)))
        t->tell(t->ud,
                &(PhoneMsg){.what = PHONE_FOUND, .n = m->n, .id = p.id, .port = (u32)p.port});
    arena_free(&a);
}

/**
 * Do what whoever has the sockets says.
 * @param t (PhoneTalk*)
 * @param m (const PhoneMsg*)
 * @return (void)
 */
void phone_talk_do(PhoneTalk* t, const PhoneMsg* m) {
    Talk* k  = NULL;
    Buf line = {0};
    for (int i = 0; i < PHONE_CONNS && m->conn; i++)
        k = t->talks[i].conn == m->conn ? &t->talks[i] : k;
    if (m->what == PHONE_BEGIN)
        begin(t, m);
    else if (m->what == PHONE_HEAR)
        hear(t, m);
    else if (m->what == PHONE_OPEN && !k && m->conn)
        open_talk(t, m);
    if (!k)
        return;
    if (m->what == PHONE_GO && k->at == AT_ASKED)
        let_in(t, k);
    else if (m->what == PHONE_TRUST && k->at == AT_UP)
        trust(t, k, m->on);
    else if (m->what == PHONE_IN)
        come_in(t, k, m->data);
    else if (m->what == PHONE_ASK && k->at == AT_UP) {
        phone_put_pair(&line, m->on, m->time);
        send_packet(t, k, &line);
    } else if (m->what == PHONE_PROVE && k->at == AT_UP) {
        phone_put_step(&line, (PhoneStep)m->n, m->data);
        send_packet(t, k, &line);
    } else if (m->what == PHONE_SEND && k->trusted) {
        phone_put_page(&line, m->text);
        send_packet(t, k, &line);
    } else if (m->what == PHONE_CLOSE)
        over(t, k);
}
