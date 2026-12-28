#ifndef H3_SERVER_H
#define H3_SERVER_H
#include "../../src/net/quic.h"
#include "http_server.h"
#include <fcntl.h>
#include <netinet/in.h>
#include <openssl/quic.h>
#include <openssl/rand.h>
#include <poll.h>
#include <signal.h>

typedef struct H3Srv {
    int fd, port;
    SSL_CTX* ctx;
    SSL* listener;
    atomic_int conns, requests, stop, goaway_after;
    atomic_int deaf;
    atomic_int resets;
    pthread_t t;
} H3Srv;

typedef struct H3Peer {
    H3Srv* s;
    SSL* ssl;
    SSL* control;
} H3Peer;

/**
 * Wait a moment when a call would have to. OpenSSL's own waiting oversleeps with several threads on
 * one connection.
 * @param st (SSL*)
 * @param r (int) what the call returned
 * @return (bool) false when it failed for good
 */
static bool h3_wait(SSL* st, int r) {
    int e = SSL_get_error(st, r);
    if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE)
        return false;
    SSL_handle_events(st);
    usleep(300);
    return true;
}

/**
 * Write all of s to a stream.
 * @param st (SSL*)
 * @param s (Str)
 * @return (bool)
 */
static bool h3_write(SSL* st, Str s) {
    size_t w;
    while (s.n) {
        int r = SSL_write_ex(st, s.p, MIN(s.n, (size_t)65536), &w);
        if (r != 1) {
            if (!h3_wait(st, r))
                return false;
            continue;
        }
        s = str_sub(s, w, s.n);
    }
    return true;
}

/**
 * Write a frame.
 * @param st (SSL*)
 * @param type (u64)
 * @param body (Str)
 * @return (bool)
 */
static bool h3_frame(SSL* st, u64 type, Str body) {
    Buf b = {0};
    put_varint(&b, type);
    put_varint(&b, body.n);
    buf_puts(&b, body);
    bool ok = h3_write(st, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Write the head of an answer.
 * @param st (SSL*)
 * @param kv (const char* const*) names and values, ended by NULL
 * @return (bool)
 */
static bool h3_head(SSL* st, const char* const* kv) {
    QpEncoder e = {0};
    Buf f = {0}, b = {0};
    u64 need = 0;
    for (; kv[0]; kv += 2)
        qpack_encode(&e, str_c(kv[0]), str_c(kv[1]), false, &need, &f);
    qpack_prefix(&e, need, &b);
    buf_puts(&b, buf_str(&f));
    bool ok = h3_frame(st, 1, buf_str(&b));
    buf_free(&f);
    buf_free(&b);
    qpack_encoder_free(&e);
    return ok;
}

/**
 * Take a request apart: its headers, and its body joined.
 * @param in (Str)
 * @param h (Headers*)
 * @param body (Buf*)
 * @return (bool)
 */
static bool h3_parse(Str in, Headers* h, Buf* body) {
    QpDecoder d = {0};
    u64 type, n;
    Str part;
    bool big, ok = true;
    while (ok && in.n) {
        ok = wire_varint(&in, &type) && wire_varint(&in, &n) && wire_take(&in, n, &part);
        if (ok && type == 1)
            ok = qpack_decode(&d, 0, part, h, &big) == 1;
        else if (ok && !type)
            buf_puts(body, part);
    }
    qpack_decoder_free(&d);
    return ok;
}

/**
 * Answer a request as its path asks: /big/N sends N bytes, /echo what was sent, /reset breaks off,
 * /head the headers of the request, /425 wants no early requests, all else a short text.
 * @param p (H3Peer*)
 * @param st (SSL*)
 * @param h (const Headers*)
 * @param body (Str)
 * @return (void)
 */
static void h3_answer(H3Peer* p, SSL* st, const Headers* h, Str body) {
    Str path = headers_get(h, S(":path"));
    char len[32];
    if (str_starts(path, S("/reset")) || atomic_load(&p->s->resets)) {
        SSL_stream_reset(st, &(SSL_STREAM_RESET_ARGS){.quic_error_code = 0x102}, sizeof(int) * 2);
        return;
    }
    Buf out = {0};
    if (str_starts(path, S("/big/")))
        for (long n = atol(path.p + 5), i = 0; i < n; i++)
            buf_putc(&out, (char)(i * 7 + (i >> 8)));
    else if (str_starts(path, S("/echo")))
        buf_puts(&out, body);
    else if (str_starts(path, S("/head")))
        for (size_t i = 0; i < h->n; i++)
            buf_printf(&out, STR_FMT ": " STR_FMT "\n", STR_ARG(h->p[i].name),
                       STR_ARG(h->p[i].value));
    else
        buf_puts(&out, S("hello over QUIC"));
    snprintf(len, sizeof len, "%zu", out.n);
    const bool last = atomic_fetch_add(&p->s->requests, 1) + 1 == atomic_load(&p->s->goaway_after);
    h3_head(st, (const char* const[]){":status", "103", "link", "</a>; rel=preload", NULL});
    h3_head(st, (const char* const[]){":status", "200", "content-type", "text/plain",
                                      "content-length", len, "x-over", "h3", NULL});
    h3_frame(st, 0x21, S("of no meaning"));
    for (Str left = buf_str(&out); left.n;) {
        size_t n = MIN(left.n, (size_t)100000);
        if (!h3_frame(st, 0, str_sub(left, 0, n)))
            break;
        left = str_sub(left, n, left.n);
    }
    if (last)
        h3_frame(p->control, 7, str_n((char[]){(char)(SSL_get_stream_id(st) + 4)}, 1));
    SSL_stream_conclude(st, 0);
    buf_free(&out);
}

/**
 * Serve a stream on a thread of its own.
 * @param arg (void*) array of the H3Peer and the stream
 * @return (void*)
 */
static void* h3_stream_main(void* arg) {
    void** a = arg;
    SSL* st  = a[1];
    char tmp[16384];
    size_t n;
    Buf in = {0}, body = {0};
    Headers h = {0};
    for (int r; (r = SSL_read_ex(st, tmp, sizeof tmp, &n)) == 1 || h3_wait(st, r);)
        if (r == 1)
            buf_put(&in, tmp, n);
    if (SSL_get_stream_read_state(st) == SSL_STREAM_STATE_FINISHED) {
        SCHECK(h3_parse(buf_str(&in), &h, &body));
        h3_answer(a[0], st, &h, buf_str(&body));
    }
    SSL_free(st);
    headers_free(&h);
    buf_free(&in);
    buf_free(&body);
    free(a);
    OPENSSL_thread_stop();
    return NULL;
}

/**
 * Serve a connection until it ends.
 * @param arg (void*) H3Peer
 * @return (void*)
 */
static void* h3_conn_main(void* arg) {
    H3Peer* p           = arg;
    VEC(SSL*) uni       = {0};
    VEC(pthread_t) work = {0};
    SSL_set_blocking_mode(p->ssl, 0);
    SSL_set_default_stream_mode(p->ssl, SSL_DEFAULT_STREAM_MODE_NONE);
    SSL_set_incoming_stream_policy(p->ssl, SSL_INCOMING_STREAM_POLICY_ACCEPT, 0);
    while (!(p->control = SSL_new_stream(p->ssl, SSL_STREAM_FLAG_UNI)) &&
           !atomic_load(&p->s->stop) && !SSL_get_shutdown(p->ssl)) {
        SSL_handle_events(p->ssl);
        usleep(300);
    }
    if (p->control)
        h3_write(p->control, S("\0\4\0"));
    while (!atomic_load(&p->s->stop)) {
        SSL* st = SSL_accept_stream(p->ssl, SSL_ACCEPT_STREAM_NO_BLOCK);
        if (!st) {
            if (SSL_get_shutdown(p->ssl))
                break;
            SSL_handle_events(p->ssl);
            usleep(300);
            continue;
        }
        if (SSL_get_stream_type(st) != SSL_STREAM_TYPE_BIDI) {
            vec_push(&uni, st);
            continue;
        }
        if (atomic_load(&p->s->deaf)) {
            SSL_shutdown_ex(p->ssl, SSL_SHUTDOWN_FLAG_RAPID, NULL, 0);
            SSL_free(st);
            break;
        }
        pthread_t t;
        void** a = xcalloc(2, sizeof *a);
        a[0]     = p;
        a[1]     = st;
        pthread_create(&t, NULL, h3_stream_main, a);
        vec_push(&work, t);
    }
    for (size_t i = 0; i < work.n; i++)
        pthread_join(work.p[i], NULL);
    for (size_t i = 0; i < uni.n; i++)
        SSL_free(uni.p[i]);
    vec_free(&work);
    vec_free(&uni);
    SSL_free(p->control);
    SSL_free(p->ssl);
    free(p);
    OPENSSL_thread_stop();
    return NULL;
}

/**
 * Accept connections until h3_stop.
 * @param arg (void*) H3Srv
 * @return (void*)
 */
static void* h3_main(void* arg) {
    H3Srv* s            = arg;
    VEC(pthread_t) work = {0};
    while (!atomic_load(&s->stop)) {
        SSL* c = SSL_accept_connection(s->listener, SSL_ACCEPT_CONNECTION_NO_BLOCK);
        if (!c) {
            SSL_handle_events(s->listener);
            usleep(1000);
            continue;
        }
        pthread_t t;
        H3Peer* p = xcalloc(1, sizeof *p);
        *p        = (H3Peer){.s = s, .ssl = c};
        atomic_fetch_add(&s->conns, 1);
        pthread_create(&t, NULL, h3_conn_main, p);
        vec_push(&work, t);
    }
    for (size_t i = 0; i < work.n; i++)
        pthread_join(work.p[i], NULL);
    vec_free(&work);
    OPENSSL_thread_stop();
    return NULL;
}

/**
 * Open a UDP socket on a free port of the loopback.
 * @param port (int*)
 * @return (int)
 */
static int udp_socket(int* port) {
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t n          = sizeof a;
    int fd = socket(AF_INET, SOCK_DGRAM, 0), room = 4 << 20;
    if (fd < 0 || bind(fd, (struct sockaddr*)&a, sizeof a))
        panic("test server: no UDP");
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &room, sizeof room);
    getsockname(fd, (struct sockaddr*)&a, &n);
    fcntl(fd, F_SETFL, O_NONBLOCK);
    *port = ntohs(a.sin_port);
    return fd;
}

/**
 * Start a server for HTTP/3.
 * @param s (H3Srv*)
 * @param c (const Cert*)
 * @return (void)
 */
__attribute__((unused)) static void h3_start_server(H3Srv* s, const Cert* c) {
    *s     = (H3Srv){0};
    s->fd  = udp_socket(&s->port);
    s->ctx = SSL_CTX_new(OSSL_QUIC_server_method());
    SSL_CTX_use_certificate(s->ctx, c->x);
    SSL_CTX_use_PrivateKey(s->ctx, c->key);
    SSL_CTX_set_alpn_select_cb(s->ctx, pick_alpn, "h3");
    s->listener = SSL_new_listener(s->ctx, 0);
    if (!s->listener || !SSL_set_fd(s->listener, s->fd) || !SSL_listen(s->listener))
        panic("test server: no QUIC");
    pthread_create(&s->t, NULL, h3_main, s);
}

/**
 * Stop the server; the client's connections have to be closed before.
 * @param s (H3Srv*)
 * @return (void)
 */
__attribute__((unused)) static void h3_stop_server(H3Srv* s) {
    atomic_store(&s->stop, 1);
    pthread_join(s->t, NULL);
    SSL_free(s->listener);
    SSL_CTX_free(s->ctx);
    close(s->fd);
}

typedef struct Relay {
    int in, out, port, to;
    atomic_int lose;
    atomic_int swap;
    atomic_int mute;
    atomic_int drops[2];
    atomic_int late;
    atomic_int once;
    atomic_int gaps;
    f64 gap_until;
    bool gap;
    atomic_int moves;
    atomic_int stop, passed;
    int moved;
    struct sockaddr_in client;
    unsigned dice;
    pthread_t t;
} Relay;

/**
 * Tell whether the network is gone at this moment, for half a second at most.
 * @param r (Relay*)
 * @return (bool)
 */
static bool in_gap(Relay* r) {
    const f64 now = now_ms();
    if (now >= r->gap_until) {
        r->gap       = !r->gap;
        r->gap_until = now + 25 + rand_r(&r->dice) % (r->gap ? 400 : 300);
    }
    return r->gap;
}

/**
 * Keep back the large datagram to the client that was asked for, until the next one has passed.
 * @param r (Relay*)
 * @param d (const char*)
 * @param n (ssize_t)
 * @param a (const struct sockaddr_in*) where the client is
 * @return (bool) it was kept
 */
static bool overtaken(Relay* r, const char* d, ssize_t n, const struct sockaddr_in* a) {
    static __thread char kept[2048];
    static __thread ssize_t kept_n;
    if (!kept_n && n >= 1200 && atomic_load(&r->late) && atomic_fetch_sub(&r->late, 1) == 1) {
        memcpy(kept, d, (size_t)n);
        kept_n = n;
        return true;
    }
    if (kept_n) {
        sendto(r->in, d, (size_t)n, 0, (const struct sockaddr*)a, sizeof *a);
        sendto(r->in, kept, (size_t)kept_n, 0, (const struct sockaddr*)a, sizeof *a);
        kept_n = 0;
        return true;
    }
    return false;
}

/**
 * Pass on a datagram, or not.
 * @param r (Relay*)
 * @param from (int)
 * @param to_server (bool)
 * @return (bool) false when there was none
 */
static bool relay_one(Relay* r, int from, bool to_server) {
    static __thread char held[2][2048];
    static __thread ssize_t held_n[2];
    struct sockaddr_in a = {.sin_family      = AF_INET,
                            .sin_port        = htons((u16)r->to),
                            .sin_addr.s_addr = htonl(INADDR_LOOPBACK)},
                       src;
    socklen_t sn = sizeof src;
    char d[2048];
    ssize_t n = recvfrom(from, d, sizeof d, 0, (struct sockaddr*)&src, &sn);
    if (n < 0)
        return false;
    if (to_server)
        r->client = src;
    else
        a = r->client;
    int out = to_server ? r->out : r->in;
    if (atomic_load(&r->drops[to_server]) > 0) {
        atomic_fetch_sub(&r->drops[to_server], 1);
        return true;
    }
    if (atomic_load(&r->gaps) && in_gap(r))
        return true;
    if (atomic_load(&r->mute) || (int)(rand_r(&r->dice) % 1000) < atomic_load(&r->lose))
        return true;
    if (!held_n[to_server] && (int)(rand_r(&r->dice) % 1000) < atomic_load(&r->swap)) {
        memcpy(held[to_server], d, (size_t)n);
        held_n[to_server] = n;
        return true;
    }
    if (!to_server && atomic_load(&r->once) && n >= 400 && (d[0] & 0xf0) == 0xe0)
        return true;
    if (!to_server && overtaken(r, d, n, &a))
        return true;
    atomic_fetch_add(&r->passed, 1);
    sendto(out, d, (size_t)n, 0, (struct sockaddr*)&a, sizeof a);
    if (held_n[to_server])
        sendto(out, held[to_server], (size_t)held_n[to_server], 0, (struct sockaddr*)&a, sizeof a);
    held_n[to_server] = 0;
    return true;
}

/**
 * Pass datagrams on until relay_stop.
 * @param arg (void*) Relay
 * @return (void*)
 */
static void* relay_main(void* arg) {
    Relay* r = arg;
    while (!atomic_load(&r->stop)) {
        if (r->moved < atomic_load(&r->moves)) {
            int port;
            close(r->out);
            r->out = udp_socket(&port);
            r->moved++;
        }
        struct pollfd p[2] = {{r->in, POLLIN, 0}, {r->out, POLLIN, 0}};
        poll(p, 2, 20);
        for (int i = 0; i < 64 && relay_one(r, r->in, true); i++) {
        }
        for (int i = 0; i < 64 && relay_one(r, r->out, false); i++) {
        }
    }
    return NULL;
}

/**
 * Start a relay to a port.
 * @param r (Relay*)
 * @param to (int)
 * @return (void)
 */
__attribute__((unused)) static void relay_start(Relay* r, int to) {
    int port;
    *r     = (Relay){.to = to, .dice = arc4random()};
    r->in  = udp_socket(&r->port);
    r->out = udp_socket(&port);
    pthread_create(&r->t, NULL, relay_main, r);
}

/**
 * Stop a relay.
 * @param r (Relay*)
 * @return (void)
 */
__attribute__((unused)) static void relay_stop(Relay* r) {
    atomic_store(&r->stop, 1);
    pthread_join(r->t, NULL);
    close(r->in);
    close(r->out);
}
#endif
