#include "relay.h"
#include "net.h"
#include "os.h"
#include <errno.h>
#include <openssl/err.h>
#include <openssl/ssl.h>

enum { HEAD = 20, MAX_WAITING = 256 << 10, PIECE = 16 << 10 };

struct Stream {
    int fd;
    SSL* tls;
    bool connected, ready, over;
    Buf in, out;
    size_t taken;
};

/**
 * Connect to a relay from an address of ours.
 * @param own (const RtcAddr*) its port is not used
 * @param server (const RtcAddr*) of the same family
 * @param tls (SSL*) taken; NULL: without encryption
 * @return (Stream*) one that is over when that is not possible
 */
Stream* rtc_stream_new(const RtcAddr* own, const RtcAddr* server, SSL* tls) {
    Stream* s = xcalloc(1, sizeof *s);
    s->tls    = tls;
    s->fd     = rtc_tcp_new(own, server);
    s->over   = s->fd < 0;
    if (s->over)
        return s;
    if (tls) {
        SSL_set_mode(tls, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
        if (rtc_else) {
            BIO* io = BIO_new_fd(s->fd, BIO_NOCLOSE);
            SSL_set_bio(tls, io, io);
        } else
            SSL_set_fd(tls, s->fd);
        SSL_set_connect_state(tls);
    }
    return s;
}

/**
 * Hang up.
 * @param s (Stream*) NULL is allowed
 * @return (void)
 */
void rtc_stream_free(Stream* s) {
    if (!s)
        return;
    if (s->tls && s->ready && !s->over)
        SSL_shutdown(s->tls);
    SSL_free(s->tls);
    if (s->fd >= 0)
        os_sock_close(s->fd);
    buf_free(&s->in);
    buf_free(&s->out);
    free(s);
    ERR_clear_error();
}

/**
 * Tell whether a call of OpenSSL only has to wait; else the stream is over.
 * @param s (Stream*)
 * @param r (int) what it returned
 * @return (void)
 */
static void look_at(Stream* s, int r) {
    const int e = SSL_get_error(s->tls, r);
    if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) {
        const long v = SSL_get_verify_result(s->tls);
        LOGD("rtc", "relay: %s",
             v != X509_V_OK ? X509_verify_cert_error_string(v) : "the connection ended");
        s->over = true;
    }
    ERR_clear_error();
}

/**
 * Go on with connecting.
 * @param s (Stream*)
 * @return (void)
 */
static void greet(Stream* s) {
    if (!s->connected) {
        const int state = rtc_tcp_state(s->fd);
        s->over         = state < 0;
        s->connected    = state > 0;
    }
    if (!s->connected)
        return;
    ERR_clear_error();
    const int r = s->tls ? SSL_do_handshake(s->tls) : 1;
    s->ready    = r == 1;
    if (!s->ready)
        look_at(s, r);
}

/**
 * Send what waits.
 * @param s (Stream*) ready
 * @return (void)
 */
static void flush(Stream* s) {
    size_t at = 0;
    while (at < s->out.n && !s->over) {
        const int n = (int)MIN(s->out.n - at, PIECE);
        ptrdiff_t r;
        if (s->tls) {
            r = SSL_write(s->tls, s->out.p + at, n);
            if (r <= 0)
                look_at(s, (int)r);
        } else {
            r = rtc_else ? rtc_else->tcp_send(s->fd, s->out.p + at, (size_t)n)
                         : os_send(s->fd, s->out.p + at, (size_t)n);
            if (r < 0 && os_net_error() != EAGAIN)
                s->over = true;
        }
        if (r <= 0)
            break;
        at += (size_t)r;
    }
    s->out.n -= at;
    if (at)
        memmove(s->out.p, s->out.p + at, s->out.n);
}

/**
 * Take in what has come.
 * @param s (Stream*) ready
 * @return (void)
 */
static void fill(Stream* s) {
    char b[PIECE];
    while (!s->over && s->in.n < MAX_WAITING) {
        ptrdiff_t r = s->tls     ? SSL_read(s->tls, b, sizeof b)
                      : rtc_else ? rtc_else->tcp_get(s->fd, b, sizeof b)
                                 : os_recv(s->fd, b, sizeof b);
        if (r > 0) {
            buf_puts(&s->in, str_n(b, (size_t)r));
            continue;
        }
        if (s->tls)
            look_at(s, (int)r);
        else
            s->over = !r || os_net_error() != EAGAIN;
        break;
    }
}

/**
 * Do what can be done now.
 * @param s (Stream*)
 * @return (void)
 */
void rtc_stream_run(Stream* s) {
    if (!s->over && !s->ready)
        greet(s);
    if (s->over || !s->ready)
        return;
    ERR_clear_error();
    flush(s);
    fill(s);
}

/**
 * Send a message, or keep it until that is possible.
 * @param s (Stream*)
 * @param message (Str) of STUN
 * @return (void)
 */
void rtc_stream_send(Stream* s, Str message) {
    if (s->over || s->out.n + message.n > MAX_WAITING)
        return;
    buf_puts(&s->out, message);
    ERR_clear_error();
    if (s->ready)
        flush(s);
}

/**
 * Return the next message that has come.
 * @param s (Stream*)
 * @param message (Str*) valid until the next call
 * @return (bool)
 */
bool rtc_stream_next(Stream* s, Str* message) {
    if (s->taken) {
        s->in.n -= s->taken;
        memmove(s->in.p, s->in.p + s->taken, s->in.n);
        s->taken = 0;
    }
    if (s->in.n < HEAD)
        return false;
    const u8* p    = (const u8*)s->in.p;
    const size_t n = HEAD + ((size_t)p[2] << 8 | p[3]);
    if (p[0] > 63 || n & 3) {
        s->over = true;
        s->in.n = 0;
        return false;
    }
    if (s->in.n < n)
        return false;
    s->taken = n;
    *message = str_n(s->in.p, n);
    return true;
}

/**
 * Return what to wait for.
 * @param s (const Stream*)
 * @return (RtcWait) fd is -1 when it is over
 */
RtcWait rtc_stream_waits(const Stream* s) {
    const bool more = !s->connected || (s->ready ? s->out.n > 0 : s->tls && SSL_want_write(s->tls));
    return (RtcWait){.fd = s->over ? -1 : s->fd, .write = more};
}

/**
 * Tell whether messages can go now.
 * @param s (const Stream*)
 * @return (bool)
 */
bool rtc_stream_ready(const Stream* s) { return s->ready && !s->over; }

/**
 * Tell whether nothing comes and goes any more.
 * @param s (const Stream*)
 * @return (bool)
 */
bool rtc_stream_over(const Stream* s) { return s->over; }
