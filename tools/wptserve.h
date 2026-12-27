#ifndef WPTSERVE_H
#define WPTSERVE_H
#include "base.h"
#include "image.h"
#include "net.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <openssl/evp.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/rand.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

typedef enum {
    WPT_HTTP,
    WPT_HTTP2ND,
    WPT_HTTPS,
    WPT_HTTPS2ND,
    WPT_WS,
    WPT_WSS,
    WPT_HTTP_LOCAL,
    WPT_HTTP_PUBLIC,
    WPT_HTTPS_LOCAL,
    WPT_HTTPS_PUBLIC,
    WPT_CLOSED,
    WPT_NPORTS
} WptPort;

typedef struct WptServeConfig {
    const char* root;
    const char* support;
    const char *report_js, *vendor_js;
    int port[WPT_NPORTS];
    bool ephemeral;
    bool verbose;
} WptServeConfig;
typedef struct WptServer WptServer;
static inline WptServer* wpt_serve_start(const WptServeConfig* cfg, const char** err);
static inline int wpt_serve_port(const WptServer* s, WptPort which);
static inline void wpt_serve_stop(WptServer* s);

#define WPT_HOST "web-platform.test"
#define WPT_ALT_HOST "not-web-platform.test"
#define WPT_MAX_HEAD (1u << 20)
#define WPT_MAX_BODY (256u << 20)
#define WPT_MAX_CONNS 1024
#define WPT_MAX_FIELDS 10000

struct WptServer {
    char root[PATH_MAX], support[PATH_MAX];
    size_t root_n;
    Buf report_js, vendor_js;
    bool verbose;
    int listen[WPT_NPORTS], port[WPT_NPORTS], stop_pipe[2];
    atomic_bool stopping;
    pthread_t acceptor;
    SSL_CTX* ssl;
    pthread_mutex_t mu;
    pthread_cond_t idle;
    int conns;
    pthread_mutex_t stash_mu;
    Map stash;
};

typedef struct Conn {
    WptServer* s;
    int fd;
    SSL* ssl;
    WptPort which;
    bool dead;
    int peer_port;
    size_t pos, n;
    char in[16384];
} Conn;

typedef struct Param {
    Str k, v;
    Str filename, ctype;
    bool is_file;
} Param;

typedef struct TrickleOp {
    bool delay;
    f64 v;
} TrickleOp;

typedef struct Rq {
    Conn* c;
    WptServer* s;
    Arena a;
    jmp_buf err;
    Str method, target, path, dpath, query;
    Str scheme, hostname, url;
    int port;
    bool keep_alive;
    VEC(Header) h;
    Str body;
    VEC(Param) get, post;
    bool get_done, post_done;
    int status;
    Str reason;
    VEC(Header) rh;
    Str out;
    bool has_out;
    bool head_sent, bare, close;
    u64 sent;
    int locks;
    const struct PyRow* row;
    Buf scratch;
    VEC(TrickleOp) trickle;
    bool has_trickle;
    int repeat;
} Rq;

/**
 * Wait for events on a connection, at most secs (negative: for ever). 1 ready, 0 timeout, -1 the
 * server is stopping.
 * @param c (Conn*)
 * @param ev (short)
 * @param secs (f64)
 * @return (int)
 */
static int conn_poll(Conn* c, short ev, f64 secs) {
    struct pollfd p[2] = {{.fd = c->fd, .events = ev},
                          {.fd = c->s->stop_pipe[0], .events = POLLIN}};
    f64 end            = now_ms() + secs * 1000;
    for (;;) {
        f64 left = secs < 0 ? 0 : end - now_ms();
        int r    = poll(p, 2, secs < 0 ? -1 : left <= 0 ? 0 : (int)MIN(ceil(left), 1e9));
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0 || p[1].revents)
            return -1;
        if (p[0].revents)
            return 1;
        if (secs >= 0 && now_ms() >= end)
            return 0;
    }
}

/**
 * Read some bytes, waiting at most secs for them. 0: end or error, -1: timeout.
 * @param c (Conn*)
 * @param buf (void*)
 * @param n (size_t)
 * @param secs (f64)
 * @return (ssize_t)
 */
static ssize_t conn_recv(Conn* c, void* buf, size_t n, f64 secs) {
    if (c->dead)
        return 0;
    for (;;) {
        short ev = POLLIN;
        if (c->ssl) {
            ERR_clear_error();
            int r = SSL_read(c->ssl, buf, (int)MIN(n, 1u << 30));
            if (r > 0)
                return r;
            int e = SSL_get_error(c->ssl, r);
            if (e == SSL_ERROR_WANT_WRITE)
                ev = POLLOUT;
            else if (e != SSL_ERROR_WANT_READ) {
                c->dead = e != SSL_ERROR_ZERO_RETURN;
                return 0;
            }
        } else {
            ssize_t r = recv(c->fd, buf, n, 0);
            if (r >= 0)
                return r;
            if (errno == EINTR)
                continue;
            if (errno != EAGAIN) {
                c->dead = true;
                return 0;
            }
        }
        int r = conn_poll(c, ev, secs);
        if (r <= 0) {
            if (r < 0)
                c->dead = true;
            return r < 0 ? 0 : -1;
        }
    }
}

/**
 * Send all of d. false: the connection is dead.
 * @param c (Conn*)
 * @param d (Str)
 * @return (bool)
 */
static bool conn_write(Conn* c, Str d) {
    while (d.n && !c->dead) {
        short ev = POLLOUT;
        ssize_t r;
        if (c->ssl) {
            ERR_clear_error();
            r = SSL_write(c->ssl, d.p, (int)MIN(d.n, 1u << 20));
            if (r <= 0) {
                int e = SSL_get_error(c->ssl, (int)r);
                if (e == SSL_ERROR_WANT_READ)
                    ev = POLLIN;
                else if (e != SSL_ERROR_WANT_WRITE) {
                    c->dead = true;
                    break;
                }
            }
        } else {
            r = send(c->fd, d.p, d.n, 0);
            if (r < 0 && errno == EINTR)
                continue;
            if (r < 0 && errno != EAGAIN) {
                c->dead = true;
                break;
            }
        }
        if (r > 0) {
            d.p += r;
            d.n -= (size_t)r;
            continue;
        }
        if (conn_poll(c, ev, 300) <= 0)
            c->dead = true;
    }
    return !c->dead;
}

/**
 * False when the peer has gone or the server is stopping: a handler sleeping for an hour must not
 * outlive its client.
 * @param c (Conn*)
 * @param secs (f64)
 * @return (bool)
 */
static bool conn_sleep(Conn* c, f64 secs) {
    if (c->dead)
        return false;
    if (!(secs > 0))
        return true;
    if (conn_poll(c, 0, MIN(secs, 86400)) != 0)
        c->dead = true;
    return !c->dead;
}

/**
 * Return the next byte of a connection through its buffer, -1 at the end, on an error or a timeout.
 * @param c (Conn*)
 * @param secs (f64)
 * @return (int)
 */
static int conn_byte(Conn* c, f64 secs) {
    if (c->pos == c->n) {
        ssize_t r = conn_recv(c, c->in, sizeof c->in, secs);
        if (r <= 0)
            return -1;
        c->pos = 0;
        c->n   = (size_t)r;
    }
    return (u8)c->in[c->pos++];
}

/**
 * Read exactly n bytes. false: the connection ended first.
 * @param c (Conn*)
 * @param out (char*)
 * @param n (size_t)
 * @return (bool)
 */
static bool conn_exact(Conn* c, char* out, size_t n) {
    while (n) {
        if (c->pos < c->n) {
            size_t k = MIN(n, c->n - c->pos);
            memcpy(out, c->in + c->pos, k);
            c->pos += k;
            out += k;
            n -= k;
            continue;
        }
        ssize_t r = conn_recv(c, out, n, 60);
        if (r <= 0)
            return false;
        out += r;
        n -= (size_t)r;
    }
    return true;
}

/**
 * Join strings in an arena; use the CAT macro.
 * @param a (Arena*)
 * @param v (const Str*)
 * @param n (size_t)
 * @return (Str)
 */
static Str cat_(Arena* a, const Str* v, size_t n) {
    size_t t = 0;
    for (size_t i = 0; i < n; i++)
        t += v[i].n;
    char* p = arena_alloc(a, t + 1);
    Str r   = {p, t};
    for (size_t i = 0; i < n; i++)
        if (v[i].n) {
            memcpy(p, v[i].p, v[i].n);
            p += v[i].n;
        }
    return r;
}

#define CAT(q, ...) cat_(&(q)->a, (Str[]){__VA_ARGS__}, sizeof((Str[]){__VA_ARGS__}) / sizeof(Str))
#define STR(z) str_n((z), strlen(z))

/**
 * Move a buffer into the request's arena and free it.
 * @param q (Rq*)
 * @param b (Buf*)
 * @return (Str)
 */
static Str take_buf(Rq* q, Buf* b) {
    Str s = b->n ? arena_str(&q->a, buf_str(b)) : S("");
    buf_free(b);
    return s;
}

/**
 * Return an ASCII lower-case copy.
 * @param q (Rq*)
 * @param s (Str)
 * @return (Str)
 */
static Str lower(Rq* q, Str s) {
    char* p = arena_alloc(&q->a, s.n + 1);
    for (size_t i = 0; i < s.n; i++)
        p[i] = (char)ch_lower((u8)s.p[i]);
    return str_n(p, s.n);
}

/**
 * Return s with every `from` replaced by `to`.
 * @param q (Rq*)
 * @param s (Str)
 * @param from (Str)
 * @param to (Str)
 * @return (Str)
 */
static Str replace(Rq* q, Str s, Str from, Str to) {
    Buf b = {0};
    ptrdiff_t i;
    while (from.n && (i = str_find(s, from)) >= 0) {
        buf_put(&b, s.p, (size_t)i);
        buf_puts(&b, to);
        s = str_sub(s, (size_t)i + from.n, s.n);
    }
    buf_puts(&b, s);
    return take_buf(q, &b);
}

/**
 * Split s at the first sep. false: there is none, *a is all of s and *b empty.
 * @param s (Str)
 * @param sep (Str)
 * @param a (Str*)
 * @param b (Str*)
 * @return (bool)
 */
static bool cut(Str s, Str sep, Str* a, Str* b) {
    ptrdiff_t i = str_find(s, sep);
    if (i < 0) {
        *a = s;
        *b = str_n("", 0);
        return false;
    }
    *a = str_sub(s, 0, (size_t)i);
    *b = str_sub(s, (size_t)i + sep.n, s.n);
    return true;
}

/**
 * Decode percent escapes, and with plus also '+' as a space.
 * @param q (Rq*)
 * @param s (Str)
 * @param plus (bool)
 * @return (Str)
 */
static Str unquote(Rq* q, Str s, bool plus) {
    char* p  = arena_alloc(&q->a, s.n + 1);
    size_t n = 0;
    for (size_t i = 0; i < s.n; i++) {
        int h = s.p[i] == '%' && i + 2 < s.n ? ch_hex((u8)s.p[i + 1]) : -1,
            l = h >= 0 ? ch_hex((u8)s.p[i + 2]) : -1;
        if (l >= 0) {
            p[n++] = (char)(h * 16 + l);
            i += 2;
        } else
            p[n++] = plus && s.p[i] == '+' ? ' ' : s.p[i];
    }
    return str_n(p, n);
}

/**
 * Escape text for HTML content and attribute values, as Python's html.escape does.
 * @param q (Rq*)
 * @param s (Str)
 * @return (Str)
 */
static Str html_escape(Rq* q, Str s) {
    Buf b = {0};
    for (size_t i = 0; i < s.n; i++)
        switch (s.p[i]) {
        case '&':
            buf_puts(&b, S("&amp;"));
            break;
        case '<':
            buf_puts(&b, S("&lt;"));
            break;
        case '>':
            buf_puts(&b, S("&gt;"));
            break;
        case '"':
            buf_puts(&b, S("&quot;"));
            break;
        case '\'':
            buf_puts(&b, S("&#x27;"));
            break;
        default:
            buf_putc(&b, s.p[i]);
        }
    return take_buf(q, &b);
}

/**
 * Convert text to header bytes; what does not fit becomes '?'.
 * @param q (Rq*)
 * @param s (Str)
 * @return (Str)
 */
static Str latin1(Rq* q, Str s) {
    char* o  = arena_alloc(&q->a, s.n + 1);
    size_t n = 0;
    for (const char *p = s.p, *e = s.p + s.n; p < e;) {
        u32 c  = utf8_next(&p, e);
        o[n++] = c < 256 ? (char)c : '?';
    }
    return str_n(o, n);
}

/**
 * Decode base64 of either alphabet, skipping other characters.
 * @param q (Rq*)
 * @param s (Str)
 * @return (Str)
 */
static Str b64_decode(Rq* q, Str s) {
    char* o  = arena_alloc(&q->a, s.n + 1);
    size_t n = 0;
    u32 acc  = 0;
    int bits = 0;
    for (size_t i = 0; i < s.n && s.p[i] != '='; i++) {
        int c = (u8)s.p[i], v = c >= 'A' && c <= 'Z'   ? c - 'A'
                                : c >= 'a' && c <= 'z' ? c - 'a' + 26
                                : ch_digit(c)          ? c - '0' + 52
                                : c == '+' || c == '-' ? 62
                                : c == '/' || c == '_' ? 63
                                                       : -1;
        if (v < 0)
            continue;
        acc = acc << 6 | (u32)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            o[n++] = (char)(acc >> bits);
        }
    }
    return str_n(o, n);
}

/**
 * Encode as base64 with padding.
 * @param q (Rq*)
 * @param s (Str)
 * @return (Str)
 */
static Str b64_encode(Rq* q, Str s) {
    char* o = arena_alloc(&q->a, s.n / 3 * 4 + 5);
    return str_n(o, (size_t)EVP_EncodeBlock((u8*)o, (const u8*)s.p, (int)s.n));
}

/**
 * Return a random UUID.
 * @param q (Rq*)
 * @return (Str)
 */
static Str uuid4(Rq* q) {
    u8 r[16];
    RAND_bytes(r, sizeof r);
    r[6] = (r[6] & 15) | 64;
    r[8] = (r[8] & 63) | 128;
    return arena_printf(
        &q->a, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", r[0], r[1],
        r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], r[10], r[11], r[12], r[13], r[14], r[15]);
}

static const char *const wpt_days[]          = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"},
                         *const wpt_months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

/**
 * Format a time for an HTTP header.
 * @param q (Rq*)
 * @param t (time_t)
 * @return (Str)
 */
static Str rq_date(Rq* q, time_t t) {
    struct tm m;
    gmtime_r(&t, &m);
    return arena_printf(&q->a, "%s, %02d %s %04d %02d:%02d:%02d GMT", wpt_days[m.tm_wday],
                        m.tm_mday, wpt_months[m.tm_mon], m.tm_year + 1900, m.tm_hour, m.tm_min,
                        m.tm_sec);
}

/**
 * Give up on the request with this status: the counterpart of a Python exception.
 * @param q (Rq*)
 * @param code (int)
 * @param msg (const char*)
 * @return (void)
 */
static _Noreturn void fail(Rq* q, int code, const char* msg) {
    q->status = code;
    q->reason = str_c(msg);
    longjmp(q->err, 1);
}

#define ABSENT ((Str){NULL, 0})

/**
 * Return a request header, several of one name joined by ", ".
 * @param q (Rq*)
 * @param name (Str)
 * @return (Str)
 */
static Str hdrz(Rq* q, Str name) {
    Str r = ABSENT;
    for (size_t i = 0; i < q->h.n; i++)
        if (str_ieq(q->h.p[i].name, name))
            r = r.p ? CAT(q, r, S(", "), q->h.p[i].value) : q->h.p[i].value;
    return r;
}

/**
 * Return s, or dflt when s is absent.
 * @param s (Str)
 * @param dflt (Str)
 * @return (Str)
 */
static Str or_(Str s, Str dflt) { return s.p ? s : dflt; }

#define HDR(name) hdrz(q, S(name))

/**
 * Add the fields of a URL-encoded string to the query's or the form's.
 * @param q (Rq*)
 * @param s (Str)
 * @param form (bool)
 * @return (void)
 */
static void parse_query(Rq* q, Str s, bool form) {
    while (s.n && q->get.n + q->post.n < WPT_MAX_FIELDS) {
        Str item, k, v;
        cut(s, S("&"), &item, &s);
        if (!item.n)
            continue;
        cut(item, S("="), &k, &v);
        Param p = {.k = unquote(q, k, true), .v = unquote(q, v, true)};
        if (form)
            vec_push(&q->post, p);
        else
            vec_push(&q->get, p);
    }
}

/**
 * Parse the query string once.
 * @param q (Rq*)
 * @return (void)
 */
static void need_get(Rq* q) {
    if (!q->get_done) {
        q->get_done = true;
        parse_query(q, q->query, false);
    }
}

/**
 * Return the first query parameter of a name, or ABSENT.
 * @param q (Rq*)
 * @param name (Str)
 * @return (Str)
 */
static Str argz(Rq* q, Str name) {
    need_get(q);
    for (size_t i = 0; i < q->get.n; i++)
        if (str_eq(q->get.p[i].k, name))
            return q->get.p[i].v;
    return ABSENT;
}

/**
 * Return the first query parameter of a name; fails the request when it is missing.
 * @param q (Rq*)
 * @param name (Str)
 * @return (Str)
 */
static Str needz(Rq* q, Str name) {
    Str v = argz(q, name);
    if (!v.p)
        fail(q, 500, "handler: missing query parameter");
    return v;
}

#define ARG(name) argz(q, S(name))
#define ARGD(name, dflt) or_(argz(q, S(name)), S(dflt))
#define NEED(name) needz(q, S(name))
#define HAS(name) (argz(q, S(name)).p != NULL)
#define EACH_ARG(name, var)                                                                        \
    for (size_t i_ = (need_get(q), 0); i_ < q->get.n; i_++)                                        \
        if (str_eq(q->get.p[i_].k, S(name)))                                                       \
            for (Str var = q->get.p[i_].v, once_ = S("1"); once_.n; once_.n = 0)

/**
 * Return true if the request has this method.
 * @param q (Rq*)
 * @param m (const char*)
 * @return (bool)
 */
static bool is_method(Rq* q, const char* m) { return str_eq(q->method, str_c(m)); }

/**
 * Return the value of name="..." or name=token in a Content-Disposition or Content-Type value, or
 * ABSENT.
 * @param q (Rq*)
 * @param v (Str)
 * @param name (Str)
 * @return (Str)
 */
static Str disp_param(Rq* q, Str v, Str name) {
    for (ptrdiff_t i; (i = str_find_ch(v, ';')) >= 0;) {
        v = str_trim(str_sub(v, (size_t)i + 1, v.n));
        if (v.n <= name.n || !str_ieq(str_sub(v, 0, name.n), name) || v.p[name.n] != '=')
            continue;
        v = str_sub(v, name.n + 1, v.n);
        if (v.n && v.p[0] == '"') {
            v           = str_sub(v, 1, v.n);
            ptrdiff_t e = str_find_ch(v, '"');
            return e < 0 ? v : str_sub(v, 0, (size_t)e);
        }
        ptrdiff_t e = str_find_ch(v, ';');
        return str_trim(e < 0 ? v : str_sub(v, 0, (size_t)e));
    }
    return ABSENT;
}

/**
 * Parse the form in the request body once, URL-encoded or multipart.
 * @param q (Rq*)
 * @return (void)
 */
static void need_post(Rq* q) {
    if (q->post_done)
        return;
    q->post_done = true;
    Str ct = or_(HDR("Content-Type"), S("application/x-www-form-urlencoded")), b = q->body;
    if (str_starts(ct, S("application/x-www-form-urlencoded"))) {
        parse_query(q, b, true);
        return;
    }
    Str bd = str_starts(ct, S("multipart/")) ? disp_param(q, ct, S("boundary")) : ABSENT;
    if (!bd.n)
        return;
    Str first = CAT(q, S("--"), bd), sep = CAT(q, S("\r\n--"), bd);
    ptrdiff_t at = str_find(b, first);
    if (at < 0)
        return;
    b = str_sub(b, (size_t)at + first.n, b.n);
    while (str_starts(b, S("\r\n")) && q->post.n < WPT_MAX_FIELDS) {
        ptrdiff_t he = str_find(b, S("\r\n\r\n")), be = str_find(b, sep);
        if (he < 0 || be < he)
            break;
        Str head = str_sub(b, 2, (size_t)he), line;
        Param p  = {.k = S(""), .v = str_sub(b, (size_t)he + 4, MAX((size_t)be, (size_t)he + 4))};
        while (head.n) {
            Str n, v;
            cut(head, S("\r\n"), &line, &head);
            if (!cut(line, S(":"), &n, &v))
                continue;
            v = str_trim(v);
            if (str_ieq(n, S("Content-Disposition"))) {
                p.k        = or_(disp_param(q, v, S("name")), S(""));
                p.filename = disp_param(q, v, S("filename"));
                p.is_file  = p.filename.p;
            }
            if (str_ieq(n, S("Content-Type")))
                p.ctype = v;
        }
        vec_push(&q->post, p);
        b = str_sub(b, (size_t)be + sep.n, b.n);
    }
}

/**
 * Return the first form field of a name, or ABSENT.
 * @param q (Rq*)
 * @param name (Str)
 * @return (Str)
 */
static Str postz(Rq* q, Str name) {
    need_post(q);
    for (size_t i = 0; i < q->post.n; i++)
        if (str_eq(q->post.p[i].k, name))
            return q->post.p[i].v;
    return ABSENT;
}

#define POST(name) postz(q, S(name))

/**
 * Parse a decimal number of at most 1e15 in size, so that every caller may cast it to i64.
 * @param s (Str)
 * @param out (f64*)
 * @return (bool)
 */
static bool parse_num(Str s, f64* out) {
    char z[64];
    s = str_trim(s);
    if (!s.n || s.n >= sizeof z || ch_alpha((u8)s.p[0]))
        return false;
    memcpy(z, s.p, s.n);
    z[s.n] = 0;
    char* e;
    *out = strtod(z, &e);
    return !*e && fabs(*out) <= 1e15;
}

/**
 * Parse a number; fails the request when s is none.
 * @param q (Rq*)
 * @param s (Str)
 * @return (f64)
 */
static f64 to_num(Rq* q, Str s) {
    f64 v;
    if (!parse_num(s, &v))
        fail(q, 500, "handler: not a number");
    return v;
}

/**
 * Parse an integer; fails the request when s is none.
 * @param q (Rq*)
 * @param s (Str)
 * @return (int)
 */
static int to_int(Rq* q, Str s) {
    f64 v = to_num(q, s);
    if (v != floor(v) || fabs(v) > 2e9)
        fail(q, 500, "handler: not an integer");
    return (int)v;
}

typedef struct Cookies {
    VEC(Param) v;
} Cookies;

/**
 * Return true for a character that may stand in a cookie's name, or in its value with val.
 * @param c (int)
 * @param val (bool)
 * @return (bool)
 */
static bool cookie_ch(int c, bool val) {
    return c > 32 && c < 127 && c != '"' && c != '\\' && c != ';' &&
           (val || (c != '[' && c != ']'));
}

/**
 * Parse the Cookie header. A later cookie of the same name replaces the value of the first.
 * @param q (Rq*)
 * @return (Cookies)
 */
static Cookies cookies_of(Rq* q) {
    static const char* const reserved[] = {"expires", "path",     "comment", "domain",  "max-age",
                                           "secure",  "httponly", "version", "samesite"};
    Cookies r                           = {0};
    Str s                               = or_(HDR("Cookie"), S(""));
    size_t i                            = 0;
    Param* list                         = arena_array(&q->a, Param, s.n / 2 + 1);
    size_t n                            = 0;
    while (i < s.n) {
        while (i < s.n && (ch_ws((u8)s.p[i]) || s.p[i] == '\v'))
            i++;
        size_t k = i;
        while (i < s.n && cookie_ch((u8)s.p[i], false) && (s.p[i] != '=' || i == k))
            i++;
        if (i == k)
            break;
        Str key = str_sub(s, k, i), val = ABSENT;
        size_t j = i;
        while (j < s.n && ch_ws((u8)s.p[j]))
            j++;
        if (j < s.n && s.p[j] == '=') {
            j++;
            while (j < s.n && ch_ws((u8)s.p[j]))
                j++;
            size_t v = j;
            if (j < s.n && s.p[j] == '"') {
                j++;
                while (j < s.n && s.p[j] != '"')
                    j += s.p[j] == '\\' ? 2 : 1;
                j   = MIN(j + 1, s.n);
                val = str_sub(s, v + 1, j - 1);
            } else {
                while (j < s.n && cookie_ch((u8)s.p[j], true))
                    j++;
                val = str_sub(s, v, j);
                if (!val.n)
                    val = S("");
            }
            i = j;
        }
        if (i < s.n && s.p[i] != ';' && !ch_ws((u8)s.p[i]))
            break;
        while (i < s.n && ch_ws((u8)s.p[i]))
            i++;
        if (i < s.n && s.p[i] == ';')
            i++;
        bool res = false;
        for (size_t x = 0; x < ARRAY_LEN(reserved); x++)
            res |= str_ieq(key, str_c(reserved[x]));
        if (key.p[0] == '$' || (res && n))
            continue;
        if (res || !val.p)
            return r;
        size_t x = 0;
        while (x < n && !str_eq(list[x].k, key))
            x++;
        list[x] = (Param){.k = key, .v = val};
        n       = MAX(n, x + 1);
    }
    r.v.p = list;
    r.v.n = n;
    return r;
}

/**
 * Return the value of a cookie, or ABSENT.
 * @param q (Rq*)
 * @param name (Str)
 * @return (Str)
 */
static Str cookie(Rq* q, Str name) {
    Cookies c = cookies_of(q);
    for (size_t i = 0; i < c.v.n; i++)
        if (str_eq(c.v.p[i].k, name))
            return c.v.p[i].v;
    return ABSENT;
}

/**
 * Read the user name and password of Basic authorization. false: there is none.
 * @param q (Rq*)
 * @param user (Str*)
 * @param pass (Str*)
 * @return (bool)
 */
static bool auth_basic(Rq* q, Str* user, Str* pass) {
    Str a = HDR("Authorization"), t;
    *user = *pass = ABSENT;
    if (!a.p || !str_ieq(str_sub(a, 0, 6), S("Basic ")))
        return false;
    t = b64_decode(q, str_sub(a, 6, a.n));
    return cut(t, S(":"), user, pass);
}

/**
 * Set a response header, replacing those of the same name.
 * @param q (Rq*)
 * @param n (Str)
 * @param v (Str)
 * @return (void)
 */
static void setz(Rq* q, Str n, Str v) {
    size_t w  = 0;
    bool done = false;
    if (!v.p)
        fail(q, 500, "handler: header without a value");
    for (size_t i = 0; i < q->rh.n; i++) {
        bool m = str_ieq(q->rh.p[i].name, n);
        if (!m)
            q->rh.p[w++] = q->rh.p[i];
        else if (!done) {
            q->rh.p[w++] = (Header){n, v};
            done         = true;
        }
    }
    q->rh.n = w;
    if (!done)
        vec_push(&q->rh, (Header){n, v});
}

/**
 * Add a response header beside those of the same name.
 * @param q (Rq*)
 * @param n (Str)
 * @param v (Str)
 * @return (void)
 */
static void addz(Rq* q, Str n, Str v) {
    if (!v.p)
        fail(q, 500, "handler: header without a value");
    vec_push(&q->rh, (Header){n, v});
}

/**
 * Return the first response header of a name, or ABSENT.
 * @param q (Rq*)
 * @param n (Str)
 * @return (Str)
 */
static Str resp_hdr(Rq* q, Str n) {
    for (size_t i = 0; i < q->rh.n; i++)
        if (str_ieq(q->rh.p[i].name, n))
            return q->rh.p[i].value;
    return ABSENT;
}

#define SET(n, v) setz(q, S(n), (v))
#define ADD(n, v) addz(q, S(n), (v))
#define SETL(n, lit) setz(q, S(n), S(lit))
#define ADDL(n, lit) addz(q, S(n), S(lit))

/**
 * Set the response body, which is borrowed until it is sent.
 * @param q (Rq*)
 * @param b (Str)
 * @return (void)
 */
static void body(Rq* q, Str b) {
    q->out     = b;
    q->has_out = true;
}

#define BODYL(lit) body(q, S(lit))

/**
 * Answer with a JSON error object, as wptserve does, and drop what was set so far.
 * @param q (Rq*)
 * @param code (int)
 * @param msg (Str)
 * @return (void)
 */
static void json_error(Rq* q, int code, Str msg) {
    Buf b = {0};
    buf_printf(&b, "{\"error\": {\"code\": %d, \"message\": \"", code);
    for (size_t i = 0; i < msg.n; i++) {
        u8 c = (u8)msg.p[i];
        if (c == '"' || c == '\\')
            buf_putc(&b, '\\');
        if (c < 32 || c > 126)
            buf_printf(&b, "\\u%04x", c);
        else
            buf_putc(&b, (char)c);
    }
    buf_puts(&b, S("\"}}"));
    q->status      = code;
    q->reason      = ABSENT;
    q->rh.n        = 0;
    q->has_trickle = false;
    SETL("Content-Type", "application/json");
    body(q, take_buf(q, &b));
}

/**
 * Return the reason phrase of a status code, empty for an unknown one.
 * @param c (int)
 * @return (const char*)
 */
static const char* status_text(int c) {
    static const struct {
        int c;
        const char* t;
    } t[] = {{100, "Continue"},
             {101, "Switching Protocols"},
             {200, "OK"},
             {201, "Created"},
             {202, "Accepted"},
             {203, "Non-Authoritative Information"},
             {204, "No Content"},
             {205, "Reset Content"},
             {206, "Partial Content"},
             {300, "Multiple Choices"},
             {301, "Moved Permanently"},
             {302, "Found"},
             {303, "See Other"},
             {304, "Not Modified"},
             {305, "Use Proxy"},
             {307, "Temporary Redirect"},
             {400, "Bad Request"},
             {401, "Unauthorized"},
             {402, "Payment Required"},
             {403, "Forbidden"},
             {404, "Not Found"},
             {405, "Method Not Allowed"},
             {406, "Not Acceptable"},
             {407, "Proxy Authentication Required"},
             {408, "Request Timeout"},
             {409, "Conflict"},
             {410, "Gone"},
             {411, "Length Required"},
             {412, "Precondition Failed"},
             {413, "Request Entity Too Large"},
             {414, "Request-URI Too Long"},
             {415, "Unsupported Media Type"},
             {416, "Requested Range Not Satisfiable"},
             {417, "Expectation Failed"},
             {500, "Internal Server Error"},
             {501, "Not Implemented"},
             {502, "Bad Gateway"},
             {503, "Service Unavailable"},
             {504, "Gateway Timeout"},
             {505, "HTTP Version Not Supported"}};

    for (size_t i = 0; i < ARRAY_LEN(t); i++)
        if (t[i].c == c)
            return t[i].t;
    return "";
}

/**
 * Append the head a handler sends before streaming with wr(). Without a Content-Length the body
 * ends with the connection.
 * @param q (Rq*)
 * @param b (Buf*)
 * @param with_length (bool)
 * @return (void)
 */
static void head_bytes(Rq* q, Buf* b, bool with_length) {
    Str why = q->reason.p ? q->reason : str_c(status_text(q->status));
    buf_printf(b, "HTTP/1.1 %d ", q->status);
    buf_puts(b, why);
    buf_puts(b, S("\r\n"));
    for (size_t i = 0; i < q->rh.n; i++) {
        buf_puts(b, q->rh.p[i].name);
        buf_puts(b, S(": "));
        buf_puts(b, q->rh.p[i].value);
        buf_puts(b, S("\r\n"));
    }
    if (!q->bare) {
        if (!resp_hdr(q, S("Server")).p)
            buf_puts(b, S("Server: wptserve\r\n"));
        if (!resp_hdr(q, S("Date")).p) {
            buf_puts(b, S("Date: "));
            buf_puts(b, rq_date(q, time(NULL)));
            buf_puts(b, S("\r\n"));
        }
    }
    if (with_length)
        buf_printf(b, "Content-Length: %zu\r\n", q->out.n);
    buf_puts(b, S("\r\n"));
    q->head_sent = true;
}

/**
 * Write raw bytes, also before any head: some handlers write their own status line.
 * @param q (Rq*)
 * @param d (Str)
 * @return (bool)
 */
static bool wr(Rq* q, Str d) {
    if (is_method(q, "HEAD") && q->head_sent)
        return !q->c->dead;
    q->head_sent = true;
    q->sent += d.n;
    return conn_write(q->c, d);
}

/**
 * Send the status line and headers at once, without a Content-Length unless one was set.
 * @param q (Rq*)
 * @return (bool)
 */
static bool send_head(Rq* q) {
    Buf b = {0};
    head_bytes(q, &b, false);
    bool ok = conn_write(q->c, buf_str(&b));
    buf_free(&b);
    if (!resp_hdr(q, S("Content-Length")).p)
        q->close = true;
    return ok;
}

/**
 * Sleep. false: the client is gone or the server is stopping.
 * @param q (Rq*)
 * @param secs (f64)
 * @return (bool)
 */
static bool nap(Rq* q, f64 secs) { return conn_sleep(q->c, secs); }

/**
 * Send head and body, in pieces with pauses when a trickle pipe asked for that.
 * @param q (Rq*)
 * @return (void)
 */
static void send_response(Rq* q) {
    Str cl = resp_hdr(q, S("Content-Length"));
    f64 want;
    bool te    = resp_hdr(q, S("Transfer-Encoding")).p,
         nolen = cl.p || te || q->has_trickle || (q->bare && !q->has_out);
    if (nolen && !(cl.p && !te && parse_num(cl, &want) && want == (f64)q->out.n))
        q->close = true;
    Buf b = {0};
    head_bytes(q, &b, !nolen);
    if (is_method(q, "HEAD")) {
        conn_write(q->c, buf_str(&b));
        buf_free(&b);
        return;
    }
    Str left = q->out;
    if (!q->has_trickle) {
        buf_puts(&b, left);
        conn_write(q->c, buf_str(&b));
        buf_free(&b);
        return;
    }
    bool ok = conn_write(q->c, buf_str(&b));
    buf_free(&b);
    size_t n = q->trickle.n, from = 0;
    for (bool again = false; ok; again = true) {
        for (size_t i = from; i < n && ok; i++) {
            TrickleOp o = q->trickle.p[i];
            if (o.delay) {
                ok = nap(q, o.v);
                continue;
            }
            size_t k = o.v < 0 ? 0 : (size_t)MIN(o.v, (f64)left.n);
            ok       = conn_write(q->c, str_sub(left, 0, k));
            left     = str_sub(left, k, left.n);
        }
        bool progress = false;
        for (size_t i = n - (size_t)q->repeat; i < n; i++)
            progress |= !q->trickle.p[i].delay && q->trickle.p[i].v >= 1;
        if (!q->repeat || !left.n || (again && !progress))
            break;
        from = n - (size_t)q->repeat;
    }
    if (ok && left.n)
        conn_write(q->c, left);
}

/**
 * Return the map key of a stash entry: the path (absent: the request's) and the UUID in plain form.
 * @param q (Rq*)
 * @param key (Str)
 * @param path (Str)
 * @return (Str)
 */
static Str stash_key(Rq* q, Str key, Str path) {
    char hex[33];
    size_t n = 0;
    if (str_starts(key, S("urn:")))
        key = str_sub(key, 4, key.n);
    if (str_starts(key, S("uuid:")))
        key = str_sub(key, 5, key.n);
    for (size_t i = 0; i < key.n; i++) {
        if (key.p[i] == '-' || key.p[i] == '{' || key.p[i] == '}')
            continue;
        if (ch_hex((u8)key.p[i]) < 0 || n == 32) {
            n = 0;
            break;
        }
        hex[n++] = (char)ch_lower((u8)key.p[i]);
    }
    if (n != 32)
        fail(q, 500, "stash: the key is not a UUID");
    return CAT(q, or_(path, q->path), S("\n"), str_n(hex, 32));
}

/**
 * Take the stash lock; it is recursive, and given back when the handler fails.
 * @param q (Rq*)
 * @return (void)
 */
static void stash_lock(Rq* q) {
    pthread_mutex_lock(&q->s->stash_mu);
    q->locks++;
}

/**
 * Give the stash lock back.
 * @param q (Rq*)
 * @return (void)
 */
static void stash_unlock(Rq* q) {
    q->locks--;
    pthread_mutex_unlock(&q->s->stash_mu);
}

/**
 * Remove and return a stashed value of a path, or ABSENT.
 * @param q (Rq*)
 * @param key (Str)
 * @param path (Str)
 * @return (Str)
 */
static Str stash_take_at(Rq* q, Str key, Str path) {
    Str k = stash_key(q, key, path), r = ABSENT;
    stash_lock(q);
    Str* v = map_get(&q->s->stash, k);
    if (v) {
        r = v->n ? arena_str(&q->a, *v) : S("");
        map_del(&q->s->stash, k);
        free(v);
    }
    stash_unlock(q);
    return r;
}

/**
 * Stash a value for a path; fails the request when there is one already.
 * @param q (Rq*)
 * @param key (Str)
 * @param value (Str)
 * @param path (Str)
 * @return (void)
 */
static void stash_put_at(Rq* q, Str key, Str value, Str path) {
    if (!value.p)
        fail(q, 500, "stash: the value may not be None");
    Str k      = stash_key(q, key, path);
    Str* v     = xmalloc(sizeof *v + value.n + 1);
    char* data = (char*)(v + 1);
    if (value.n)
        memcpy(data, value.p, value.n);
    *v = str_n(data, value.n);
    stash_lock(q);
    bool dup = map_has(&q->s->stash, k);
    if (!dup)
        map_set(&q->s->stash, k, v);
    stash_unlock(q);
    if (dup) {
        free(v);
        fail(q, 500, "stash: tried to overwrite an existing value");
    }
}

/**
 * Remove and return a value stashed for the request's own path, or ABSENT.
 * @param q (Rq*)
 * @param key (Str)
 * @return (Str)
 */
static Str take(Rq* q, Str key) { return stash_take_at(q, key, ABSENT); }

/**
 * Stash a value for the request's own path.
 * @param q (Rq*)
 * @param key (Str)
 * @param value (Str)
 * @return (void)
 */
static void put(Rq* q, Str key, Str value) { stash_put_at(q, key, value, ABSENT); }

/**
 * Take and put as one step; the keys were validated by the take, and nothing can be stored in
 * between.
 * @param q (Rq*)
 * @param key (Str)
 * @param value (Str)
 * @param path (Str)
 * @return (void)
 */
static void put_over(Rq* q, Str key, Str value, Str path) {
    stash_key(q, key, path);
    stash_lock(q);
    stash_take_at(q, key, path);
    stash_put_at(q, key, value, path);
    stash_unlock(q);
}

/**
 * Add to a stashed counter, 0 at first, and return its new value.
 * @param q (Rq*)
 * @param key (Str)
 * @param by (int)
 * @return (int)
 */
static int stash_add(Rq* q, Str key, int by) {
    stash_key(q, key, ABSENT);
    stash_lock(q);
    Str v = take(q, key);
    f64 n = 0;
    if (v.p)
        parse_num(v, &n);
    put(q, key, arena_printf(&q->a, "%d", (int)n + by));
    stash_unlock(q);
    return (int)n + by;
}

/**
 * Resolve a path below root, symlinks included. false: it does not exist or leads outside.
 * @param root (const char*)
 * @param dpath (Str)
 * @param out (char[PATH_MAX])
 * @return (bool)
 */
static bool under(const char* root, Str dpath, char out[PATH_MAX]) {
    char raw[PATH_MAX];
    size_t n = strlen(root);
    if (dpath.n + n + 2 > sizeof raw)
        return false;
    snprintf(raw, sizeof raw, "%s/" STR_FMT, root, STR_ARG(dpath));
    return realpath(raw, out) && !strncmp(out, root, n) && (!out[n] || out[n] == '/');
}

/**
 * Find a file or directory in the checkout, then among the support files. false: it is in neither.
 * @param s (WptServer*)
 * @param dpath (Str)
 * @param out (char[PATH_MAX])
 * @return (bool)
 */
static bool fs_path(WptServer* s, Str dpath, char out[PATH_MAX]) {
    if (str_find(dpath, S("..")) >= 0 || memchr(dpath.p, 0, dpath.n))
        return false;
    return under(s->root, dpath, out) || (s->support[0] && under(s->support, dpath, out));
}

/**
 * Return the part of a path up to and including its last slash.
 * @param path (Str)
 * @return (Str)
 */
static Str dir_of(Str path) {
    size_t i = path.n;
    while (i && path.p[i - 1] != '/')
        i--;
    return str_sub(path, 0, i);
}

/**
 * Read a file, or return ABSENT. path: absolute from the wpt root, or relative to the request's
 * directory; "../" segments may climb up to the root.
 * @param q (Rq*)
 * @param path (Str)
 * @return (Str)
 */
static Str try_file(Rq* q, Str path) {
    if (!path.n || path.p[0] != '/')
        path = CAT(q, dir_of(q->dpath), path);
    Str seg[128];
    size_t n = 0;
    char full[PATH_MAX];
    for (Str rest = path, s; rest.n;) {
        cut(rest, S("/"), &s, &rest);
        if (!s.n || str_eq(s, S(".")))
            continue;
        if (str_eq(s, S(".."))) {
            if (!n--)
                return ABSENT;
            continue;
        }
        if (n == ARRAY_LEN(seg))
            return ABSENT;
        seg[n++] = s;
    }
    Str clean = S("");
    for (size_t i = 0; i < n; i++)
        clean = CAT(q, clean, S("/"), seg[i]);
    struct stat st;
    Buf b = {0};
    if (!fs_path(q->s, clean, full) || stat(full, &st) || !S_ISREG(st.st_mode) ||
        !file_read(full, &b))
        return ABSENT;
    return take_buf(q, &b);
}

/**
 * Read a file as try_file does; fails the request when it is missing.
 * @param q (Rq*)
 * @param path (Str)
 * @return (Str)
 */
static Str file_or_fail(Rq* q, Str path) {
    Str r = try_file(q, path);
    if (!r.p)
        fail(q, 500, "handler: a file it needs is not in this checkout");
    return r;
}

/**
 * Return the media type for a file name.
 * @param path (Str)
 * @return (Str)
 */
static Str guess_type(Str path) {
    static const char* const t[][2] = {{"html", "text/html"},
                                       {"htm", "text/html"},
                                       {"js", "text/javascript"},
                                       {"mjs", "text/javascript"},
                                       {"css", "text/css"},
                                       {"json", "application/json"},
                                       {"png", "image/png"},
                                       {"svg", "image/svg+xml"},
                                       {"xht", "application/xhtml+xml"},
                                       {"xhtm", "application/xhtml+xml"},
                                       {"xhtml", "application/xhtml+xml"},
                                       {"xml", "application/xml"},
                                       {"txt", "text/plain"},
                                       {"md", "text/plain"},
                                       {"jpg", "image/jpeg"},
                                       {"jpeg", "image/jpeg"},
                                       {"gif", "image/gif"},
                                       {"bmp", "image/bmp"},
                                       {"avif", "image/avif"},
                                       {"jxl", "image/jxl"},
                                       {"wasm", "application/wasm"},
                                       {"xpi", "application/x-xpinstall"},
                                       {"m4a", "audio/mp4"},
                                       {"mp3", "audio/mpeg"},
                                       {"oga", "audio/ogg"},
                                       {"weba", "audio/webm"},
                                       {"wav", "audio/x-wav"},
                                       {"manifest", "text/cache-manifest"},
                                       {"event_stream", "text/event-stream"},
                                       {"vtt", "text/vtt"},
                                       {"mp4", "video/mp4"},
                                       {"m4v", "video/mp4"},
                                       {"webm", "video/webm"}};
    size_t i                        = path.n;
    while (i && path.p[i - 1] != '.' && path.p[i - 1] != '/')
        i--;
    if (i && path.p[i - 1] == '.')
        for (size_t k = 0; k < ARRAY_LEN(t); k++)
            if (str_eq(str_sub(path, i, path.n), str_c(t[k][0])))
                return str_c(t[k][1]);
    return S("application/octet-stream");
}

/**
 * Return true for a letter, a digit or an underscore.
 * @param c (int)
 * @return (bool)
 */
static bool wordch(int c) { return ch_alpha(c) || ch_digit(c) || c == '_'; }

static const struct {
    const char* name;
    WptPort p[2];
    int n;
} wpt_ports[] = {{"http", {WPT_HTTP, WPT_HTTP2ND}, 2},
                 {"https", {WPT_HTTPS, WPT_HTTPS2ND}, 2},
                 {"ws", {WPT_WS}, 1},
                 {"wss", {WPT_WSS}, 1},
                 {"http-local", {WPT_HTTP_LOCAL}, 1},
                 {"http-public", {WPT_HTTP_PUBLIC}, 1},
                 {"https-local", {WPT_HTTPS_LOCAL}, 1},
                 {"https-public", {WPT_HTTPS_PUBLIC}, 1},
                 {"h2", {WPT_CLOSED}, 1},
                 {"webtransport-h3", {WPT_CLOSED}, 1},
                 {"websocket-h3-https", {WPT_CLOSED}, 1}};

/**
 * Return the full name of a test host, internationalized labels in their ASCII form.
 * @param q (Rq*)
 * @param sub (Str)
 * @param alt (bool)
 * @return (Str)
 */
static Str sub_host(Rq* q, Str sub, bool alt) {
    Str host = alt ? S(WPT_ALT_HOST) : S(WPT_HOST);
    if (!sub.n)
        return host;
    sub = replace(q, replace(q, sub, S("天気の良い日"), S("xn--n8j6ds53lwwkrqhv28a")), S("élève"),
                  S("xn--lve-6lad"));
    return CAT(q, sub, S("."), host);
}

typedef struct TVar {
    Str name, v;
} TVar;

typedef struct TVars {
    TVar v[32];
    size_t n;
} TVars;

/**
 * Return the base64 digest of a file, for integrity attributes in templates.
 * @param q (Rq*)
 * @param alg (Str)
 * @param path (Str)
 * @return (Str)
 */
static Str file_hash(Rq* q, Str alg, Str path) {
    static const char* const algs[] = {"md5", "sha1", "sha224", "sha256", "sha384", "sha512"};
    for (size_t i = 0; i < ARRAY_LEN(algs); i++)
        if (str_eq(alg, str_c(algs[i]))) {
            Str d = try_file(q, CAT(q, S("/"), path));
            u8 md[EVP_MAX_MD_SIZE];
            unsigned n = 0;
            if (!d.p)
                fail(q, 500, "file_hash: cannot open the file");
            EVP_Digest(d.p, d.n, md, &n, EVP_get_digestbyname(algs[i]), NULL);
            return b64_encode(q, str_n((char*)md, n));
        }
    fail(q, 500, "file_hash: unsupported algorithm");
}

/**
 * Evaluate the inside of one {{...}} substitution; fails the request when it is unknown.
 * @param q (Rq*)
 * @param t (Str)
 * @param vars (TVars*)
 * @return (Str)
 */
static Str sub_eval(Rq* q, Str t, TVars* vars) {
    Str tok[8], var = ABSENT;
    char kind[8];
    size_t n = 0, i = 0;
    while (i < t.n && n < ARRAY_LEN(tok)) {
        size_t s = i;
        char c   = t.p[i];
        if (c == '[' || c == '(') {
            ptrdiff_t e = str_find_ch(str_sub(t, i, t.n), c == '[' ? ']' : ')');
            if (e < 0)
                break;
            tok[n]    = str_sub(t, i + 1, i + (size_t)e);
            kind[n++] = c;
            i += (size_t)e + 1;
            continue;
        }
        if (c == '$')
            i++;
        while (i < t.n && wordch((u8)t.p[i]))
            i++;
        if (i == s + (c == '$'))
            break;
        if (c == '$' && i < t.n && t.p[i] == ':' && !n) {
            var = str_sub(t, s, i++);
            continue;
        }
        tok[n]    = str_sub(t, s, i);
        kind[n++] = 'i';
    }
    if (!n || kind[0] != 'i')
        fail(q, 500, "template: expected an identifier");
    Str f = tok[0], v = ABSENT, k = n > 1 ? tok[1] : S(""), a, b;
    char k1 = n > 1 ? kind[1] : 0;
    for (size_t j = 0; j < vars->n; j++)
        if (str_eq(vars->v[j].name, f))
            v = vars->v[j].v;
    if (v.p) {
    } else if (str_eq(f, S("host")))
        v = S(WPT_HOST);
    else if (str_eq(f, S("uuid")) && k1 == '(')
        v = uuid4(q);
    else if (str_eq(f, S("url_base")))
        v = S("/");
    else if (str_eq(f, S("GET")) && k1 == '[')
        v = or_(argz(q, k), S(""));
    else if (str_eq(f, S("headers")) && k1 == '[') {
        v = hdrz(q, k);
        if (!v.p)
            fail(q, 500, "template: the request has no such header");
    } else if (str_eq(f, S("domains")) && k1 == '[')
        v = sub_host(q, k, false);
    else if (str_eq(f, S("hosts")) && n == 3 && k1 == '[' && kind[2] == '[' &&
             (!k.n || str_eq(k, S("alt"))))
        v = sub_host(q, tok[2], k.n > 0);
    else if (str_eq(f, S("ports")) && n == 3 && k1 == '[' && kind[2] == '[') {
        f64 ix;
        for (size_t j = 0; j < ARRAY_LEN(wpt_ports); j++)
            if (str_eq(k, str_c(wpt_ports[j].name)) && parse_num(tok[2], &ix) && ix >= 0 &&
                ix < wpt_ports[j].n)
                v = arena_printf(&q->a, "%d", q->s->port[wpt_ports[j].p[(int)ix]]);
    } else if (str_eq(f, S("location")) && k1 == '[') {
        Str hp = arena_printf(&q->a, STR_FMT ":%d", STR_ARG(q->hostname), q->port);
        if (str_eq(k, S("server")))
            v = CAT(q, q->scheme, S("://"), hp);
        else if (str_eq(k, S("scheme")))
            v = q->scheme;
        else if (str_eq(k, S("host")))
            v = hp;
        else if (str_eq(k, S("hostname")))
            v = q->hostname;
        else if (str_eq(k, S("port")))
            v = arena_printf(&q->a, "%d", q->port);
        else if (str_eq(k, S("path")) || str_eq(k, S("pathname")))
            v = q->path;
        else if (str_eq(k, S("query")))
            v = CAT(q, S("?"), q->query);
    } else if (k1 == '(') {
        bool two = cut(k, S(","), &a, &b);
        while (b.n && ch_ws((u8)b.p[0]))
            b = str_sub(b, 1, b.n);
        if (str_eq(f, S("header_or_default")) && two)
            v = or_(hdrz(q, a), CAT(q, b, S("")));
        else if (str_eq(f, S("file_hash")) && two)
            v = file_hash(q, a, b);
        else if (str_eq(f, S("fs_path"))) {
            Str rel = k.n && k.p[0] == '/' ? k : CAT(q, dir_of(q->dpath), k);
            if (str_find(rel, S("..")) >= 0)
                fail(q, 500, "fs_path: outside the wpt root");
            v = CAT(q, str_c(q->s->root), rel);
        }
    }
    if (!v.p)
        fail(q, 500, "template: undefined substitution");
    if (var.p && vars->n < ARRAY_LEN(vars->v))
        vars->v[vars->n++] = (TVar){var, v};
    return v;
}

/**
 * Replace every {{...}} in a text.
 * @param q (Rq*)
 * @param s (Str)
 * @param escape (bool)
 * @return (Str)
 */
static Str sub_template(Rq* q, Str s, bool escape) {
    Str parts_[64];
    size_t np   = 0;
    Str done    = S("");
    TVars vars  = {0};
    Str scan    = s;
    size_t from = 0;

    for (ptrdiff_t i; (i = str_find(scan, S("{{"))) >= 0;) {
        size_t at = (size_t)(scan.p - s.p) + (size_t)i, e = at + 2;
        while (e < s.n && s.p[e] != '}')
            e++;
        if (e + 1 >= s.n || s.p[e + 1] != '}') {
            scan = str_sub(s, at + 1, s.n);
            continue;
        }
        Str v        = sub_eval(q, str_sub(s, at + 2, e), &vars);
        parts_[np++] = str_sub(s, from, at);
        parts_[np++] = escape ? html_escape(q, v) : v;
        from         = e + 2;
        scan         = str_sub(s, from, s.n);
        if (np + 2 > ARRAY_LEN(parts_)) {
            Str j = cat_(&q->a, parts_, np);
            done  = CAT(q, done, j);
            np    = 0;
        }
    }
    if (!from)
        return s;
    parts_[np++] = str_sub(s, from, s.n);
    Str j        = cat_(&q->a, parts_, np);
    return done.n ? CAT(q, done, j) : j;
}

/**
 * Return true for a pipe argument that stands for "none".
 * @param s (Str)
 * @return (bool)
 */
static bool nullish(Str s) { return str_ieq(s, S("null")); }

/**
 * Parse the argument of the trickle pipe into send and wait steps.
 * @param q (Rq*)
 * @param spec (Str)
 * @return (void)
 */
static void pipe_trickle(Rq* q, Str spec) {
    q->trickle.n   = 0;
    q->repeat      = 0;
    q->has_trickle = true;
    for (Str rest = spec, it; rest.p;) {
        if (!cut(rest, S(":"), &it, &rest))
            rest = ABSENT;
        char c = it.n ? it.p[0] : 0;
        f64 v  = to_num(q, c == 'd' || c == 'r' ? str_sub(it, 1, it.n) : it);
        if (c == 'r') {
            q->repeat = (int)CLAMP(v, 0, (f64)q->trickle.n);
            break;
        }
        TrickleOp o  = {c == 'd', v};
        TrickleOp* l = q->trickle.n ? &vec_last(&q->trickle) : NULL;
        if (l && l->delay == o.delay)
            l->v += v;
        else
            vec_push(&q->trickle, o);
    }
    if (!resp_hdr(q, S("Cache-Control")).p && !resp_hdr(q, S("Pragma")).p &&
        !resp_hdr(q, S("Expires")).p) {
        SETL("Cache-Control", "no-cache, no-store, must-revalidate");
        SETL("Pragma", "no-cache");
        SETL("Expires", "0");
    }
}

/**
 * Apply one pipe to the response.
 * @param q (Rq*)
 * @param name (Str)
 * @param arg (Str*)
 * @param n (size_t)
 * @param escape (bool)
 * @return (void)
 */
static void run_pipe(Rq* q, Str name, Str* arg, size_t n, bool escape) {
    if (str_eq(name, S("status")) && n == 1) {
        q->status = to_int(q, arg[0]);
        q->reason = ABSENT;
    } else if (str_eq(name, S("header")) && (n == 2 || n == 3)) {
        Str k = latin1(q, arg[0]), v = latin1(q, arg[1]);
        if (n == 3 && (str_ieq(arg[2], S("true")) || str_eq(arg[2], S("1"))))
            addz(q, k, v);
        else
            setz(q, k, v);
    } else if (str_eq(name, S("trickle")) && n == 1)
        pipe_trickle(q, arg[0]);
    else if (str_eq(name, S("sub")) && n <= 1)
        body(q, sub_template(q, q->out, n ? !str_eq(arg[0], S("none")) : escape));
    else if (str_eq(name, S("gzip"))) {
        Buf z = {0};
        deflate_gzip(q->out, &z);
        body(q, take_buf(q, &z));
        SETL("Content-Encoding", "gzip");
        SET("Content-Length", arena_printf(&q->a, "%zu", q->out.n));
    } else if (str_eq(name, S("slice")) && (n == 1 || n == 2)) {
        i64 len = (i64)q->out.n, a = nullish(arg[0]) ? 0 : to_int(q, arg[0]),
            b = n < 2 || nullish(arg[1]) ? len : to_int(q, arg[1]);
        if (a < 0)
            a = MAX(0, a + len);
        if (b < 0)
            b = MAX(0, b + len);
        body(q, str_sub(q->out, (size_t)MIN(a, len), (size_t)MIN(MAX(a, b), len)));
        if (!q->out.p)
            q->out = S("");
        SET("Content-Length", arena_printf(&q->a, "%zu", q->out.n));
    } else
        fail(q, 500, "pipe: unknown name or wrong number of arguments");
}

/**
 * Apply the pipes of ?pipe= and, for a .sub. file, the substitution.
 * @param q (Rq*)
 * @param path (Str)
 * @return (void)
 */
static void run_pipes(Rq* q, Str path) {
    static const char* const ml[] = {".html", ".htm", ".xht", ".xhtml", ".xml", ".svg"};
    if (str_find(path, S(".sub.")) >= 0) {
        bool esc = false;
        for (size_t i = 0; i < ARRAY_LEN(ml); i++)
            esc |= str_ends(path, str_c(ml[i]));
        body(q, sub_template(q, q->out, esc));
    }
    Str p = ABSENT;
    need_get(q);
    for (size_t i = 0; i < q->get.n; i++)
        if (str_eq(q->get.p[i].k, S("pipe")) && q->get.p[i].v.n)
            p = q->get.p[i].v;
    for (size_t i = 0; i < p.n;) {
        size_t s = i;
        while (i < p.n && p.p[i] != '(' && p.p[i] != '|')
            i++;
        Str name = str_sub(p, s, i), arg[4];
        size_t n = 0;
        if (i < p.n && p.p[i] == '(') {
            i++;
            for (bool more = true; more;) {
                char* o  = arena_alloc(&q->a, p.n - i + 1);
                size_t k = 0;
                more     = false;
                for (; i < p.n; i++) {
                    char c = p.p[i];
                    if (c == '\\' && i + 1 < p.n) {
                        c      = p.p[++i];
                        o[k++] = c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : c;
                        continue;
                    }
                    if (c == ',' || c == ')') {
                        more = c == ',';
                        i++;
                        break;
                    }
                    o[k++] = c;
                }
                if (n == ARRAY_LEN(arg))
                    fail(q, 500, "pipe: too many arguments");
                arg[n++] = str_n(o, k);
            }
            if (n == 1 && !arg[0].n)
                n = 0;
        }
        if (i < p.n && p.p[i] == '|')
            i++;
        if (name.n)
            run_pipe(q, name, arg, n, true);
    }
}

/**
 * Add the headers of one .headers file, substituted if it is a .sub.headers file. true: one of them
 * was a Content-Type.
 * @param q (Rq*)
 * @param base (Str)
 * @param no_ctype (bool)
 * @return (bool)
 */
static bool load_headers_one(Rq* q, Str base, bool no_ctype) {
    bool sub = true, ctype = false;
    Str d = try_file(q, CAT(q, base, S(".sub.headers"))), line;
    if (!d.p) {
        sub = false;
        d   = try_file(q, CAT(q, base, S(".headers")));
    }
    if (!d.p)
        return false;
    if (sub)
        d = sub_template(q, d, false);
    while (d.n) {
        size_t i = 0;
        while (i < d.n && d.p[i] != '\n' && d.p[i] != '\r')
            i++;
        line = str_sub(d, 0, i);
        d    = str_sub(d, i + 1, d.n);
        Str n, v;
        if (!line.n || !cut(line, S(":"), &n, &v))
            continue;
        n = str_trim(n);
        v = str_trim(v);
        if (!v.p)
            v = S("");
        if (str_ieq(n, S("Content-Type"))) {
            ctype = true;
            if (no_ctype)
                continue;
        }
        addz(q, n, v);
    }
    return ctype;
}

/**
 * Add the headers of a file's directory and of the file itself. true: one of them was a
 * Content-Type.
 * @param q (Rq*)
 * @param dpath (Str)
 * @param no_ctype (bool)
 * @return (bool)
 */
static bool load_headers(Rq* q, Str dpath, bool no_ctype) {
    bool a = load_headers_one(q, CAT(q, dir_of(dpath), S("__dir__")), no_ctype);
    return load_headers_one(q, dpath, no_ctype) || a;
}

typedef struct Range {
    i64 lo, hi;
} Range;

/**
 * Parse a Range header into ascending, merged ranges. 0: none can be satisfied.
 * @param q (Rq*)
 * @param h (Str)
 * @param size (i64)
 * @param r (Range*)
 * @param max (size_t)
 * @return (size_t)
 */
static size_t parse_ranges(Rq* q, Str h, i64 size, Range* r, size_t max) {
    size_t n = 0;
    if (!str_starts(h, S("bytes=")))
        return 0;
    for (Str rest = str_sub(h, 6, h.n), it; rest.p;) {
        if (!cut(rest, S(","), &it, &rest))
            rest = ABSENT;
        Str a, b;
        f64 x = -1, y = -1;
        Range g = {0, size};
        if (!cut(str_trim(it), S("-"), &a, &b) || (a.n && !parse_num(a, &x)) ||
            (b.n && !parse_num(b, &y)) || n == max)
            return 0;
        if (a.n) {
            g.lo = (i64)x;
            if (b.n)
                g.hi = MIN(size, (i64)y + 1);
        } else if (b.n)
            g.lo = MAX(0, size - (i64)y);
        if (g.lo < 0 || g.lo >= g.hi || g.lo >= size)
            return 0;
        size_t i = n++;
        for (; i && r[i - 1].lo > g.lo; i--)
            r[i] = r[i - 1];
        r[i] = g;
    }
    size_t w = 0;
    for (size_t i = 1; i < n; i++)
        if (r[i].lo <= r[w].hi)
            r[w].hi = MAX(r[w].hi, r[i].hi);
        else
            r[++w] = r[i];
    return n ? w + 1 : 0;
}

/**
 * Answer with one range, or several as multipart/byteranges.
 * @param q (Rq*)
 * @param data (Str)
 * @param range (Str)
 * @return (void)
 */
static void serve_ranges(Rq* q, Str data, Str range) {
    Range r[64];
    size_t n = parse_ranges(q, range, (i64)data.n, r, ARRAY_LEN(r));
    if (!n) {
        json_error(q, 416, S("Bad range specifier"));
        SET("Content-Range", arena_printf(&q->a, "bytes */%zu", data.n));
        return;
    }
    q->status = 206;
    if (n == 1) {
        SET("Content-Range", arena_printf(&q->a, "bytes %lld-%lld/%zu", (long long)r[0].lo,
                                          (long long)r[0].hi - 1, data.n));
        body(q, str_sub(data, (size_t)r[0].lo, (size_t)r[0].hi));
        return;
    }
    Str bd = uuid4(q), ct = resp_hdr(q, S("Content-Type"));
    Buf b = {0};
    buf_puts(&b, S("\r\n--"));
    buf_puts(&b, bd);
    for (size_t i = 0; i < n; i++) {
        buf_printf(&b,
                   "\r\nContent-Type: " STR_FMT "\r\nContent-Range: bytes %lld-%lld/%zu\r\n\r\n",
                   STR_ARG(ct), (long long)r[i].lo, (long long)r[i].hi - 1, data.n);
        buf_puts(&b, str_sub(data, (size_t)r[i].lo, (size_t)r[i].hi));
        buf_puts(&b, S("\r\n--"));
        buf_puts(&b, bd);
    }
    buf_puts(&b, S("--"));
    SET("Content-Type", CAT(q, S("multipart/byteranges; boundary="), bd));
    body(q, take_buf(q, &b));
}

#include "wptserve_gen.h"

/**
 * Answer with a file of the checkout, its .headers, conditions, ranges and pipes.
 * @param q (Rq*)
 * @return (void)
 */
static void serve_file(Rq* q) {
    if (str_eq(q->dpath, S("/resources/WebIDLParser.js")))
        q->dpath = S("/resources/webidl2/lib/webidl2.js");
    char full[PATH_MAX];
    struct stat st;
    if (!fs_path(q->s, q->dpath, full) || stat(full, &st))
        fail(q, 404, "");
    if (S_ISDIR(st.st_mode)) {
        serve_dir(q, full);
        return;
    }
    if (!S_ISREG(st.st_mode) || str_ends(q->dpath, S("/")))
        fail(q, 404, "");
    Buf b = {0};
    Str data;
    if (str_eq(q->dpath, S("/resources/testharnessreport.js")) && q->s->report_js.p)
        data = buf_str(&q->s->report_js);
    else if (str_eq(q->dpath, S("/resources/testdriver-vendor.js")) && q->s->vendor_js.p)
        data = buf_str(&q->s->vendor_js);
    else {
        if (!file_read(full, &b)) {
            buf_free(&b);
            fail(q, 404, "");
        }
        data = take_buf(q, &b);
    }
    if (str_ends(q->dpath, S(".asis"))) {
        q->close = true;
        wr(q, data);
        return;
    }
    addz(q, S("Content-Type"), guess_type(q->dpath));
    if (load_headers(q, q->dpath, false)) {
        q->rh.n--;
        memmove(q->rh.p, q->rh.p + 1, q->rh.n * sizeof *q->rh.p);
    }
    Str range = HDR("Range"), inm = HDR("If-None-Match"), ims = HDR("If-Modified-Since"),
        etag = resp_hdr(q, S("ETag")), lm = resp_hdr(q, S("Last-Modified"));
    if (inm.p ? etag.p && (str_find(inm, etag) >= 0 || str_eq(inm, S("*")))
              : ims.p && lm.p && str_eq(ims, lm)) {
        q->status = 304;
        body(q, S(""));
        return;
    }
    if (range.p) {
        serve_ranges(q, data, range);
        if (q->status == 416)
            return;
    } else
        body(q, data);
    run_pipes(q, q->dpath);
}

typedef struct PyRow {
    const char* path;
    void (*fn)(Rq* q);
    const char *a, *b, *c;
} PyRow;

static const PyRow* py_find(Str path);
static void ws_serve(Rq* q);

/**
 * Find what answers a request: a handler's C equivalent, a generated page or a file.
 * @param q (Rq*)
 * @return (void)
 */
static void dispatch(Rq* q) {
    Str p = q->dpath;
    if (str_starts(p, S("/tools/")) || str_starts(p, S("/_certs/")) || str_starts(p, S("/.git/")) ||
        str_starts(p, S("/results/")))
        fail(q, 404, "");
    if (str_ends(p, S(".py"))) {
        char full[PATH_MAX];
        q->row = py_find(p);
        if (q->row) {
            q->row->fn(q);
            if (!q->head_sent)
                run_pipes(q, S(""));
            return;
        }
        if (!fs_path(q->s, p, full))
            fail(q, 404, "");
        fprintf(stderr, "wptserve: no C equivalent for " STR_FMT "\n", STR_ARG(p));
        fail(q, 501, "wptserve: this Python handler has no C equivalent");
    }
    if (!is_method(q, "GET") && !is_method(q, "HEAD"))
        fail(q, 404, "");
    if (!serve_wrapper(q))
        serve_file(q);
}

/**
 * Read the bytes of a request up to the empty line. false: the connection is finished, or they are
 * too many and *bad is set.
 * @param q (Rq*)
 * @param out (Str*)
 * @param bad (int*)
 * @return (bool)
 */
static bool read_head(Rq* q, Str* out, int* bad) {
    Buf b       = {0};
    size_t line = 0;
    for (;;) {
        int c = conn_byte(q->c, b.n ? 30 : 120);
        if (c >= 0 && !b.n && (c == '\r' || c == '\n'))
            continue;
        if (c >= 0)
            buf_putc(&b, (char)c);
        if (c < 0 || b.n > WPT_MAX_HEAD) {
            buf_free(&b);
            *bad = c < 0 ? 0 : 431;
            return false;
        }
        if (c != '\n') {
            line++;
            continue;
        }
        if (line == 0 || (line == 1 && b.p[b.n - 2] == '\r'))
            break;
        line = 0;
    }
    *out = take_buf(q, &b);
    return true;
}

/**
 * Parse the header lines. Returns 0, or the status to answer with.
 * @param q (Rq*)
 * @param s (Str)
 * @return (int)
 */
static int parse_headers(Rq* q, Str s) {
    while (s.n) {
        Str line, name, value;
        cut(s, S("\n"), &line, &s);
        if (!str_trim(line).n)
            break;
        if (!cut(line, S(":"), &name, &value))
            return 400;
        value = str_trim(value);
        if (!value.p || !value.n)
            value = S("");
        if (q->h.n == 1000)
            return 431;
        vec_push(&q->h, (Header){name, value});
    }
    return 0;
}

/**
 * Work out host, port, path and query from the target and the Host header. false: the target is
 * malformed.
 * @param q (Rq*)
 * @return (bool)
 */
static bool parse_target(Rq* q) {
    Str host = or_(HDR("Host"), S("127.0.0.1")), fragment, port;
    f64 v;
    q->scheme     = q->c->ssl ? S("https") : S("http");
    q->port       = q->s->port[q->c->which];
    ptrdiff_t sep = str_find(q->target, S("://"));
    if (sep > 0 && sep < 8) {
        Str r           = str_sub(q->target, (size_t)sep + 3, q->target.n);
        ptrdiff_t slash = str_find_ch(r, '/');
        host            = slash < 0 ? r : str_sub(r, 0, (size_t)slash);
        q->target       = slash < 0 ? S("/") : str_sub(r, (size_t)slash, r.n);
    }
    if (cut(host, S(":"), &q->hostname, &port) && parse_num(port, &v) && v > 0 && v < 65536)
        q->port = (int)v;
    cut(q->target, S("#"), &q->path, &fragment);
    cut(q->path, S("?"), &q->path, &q->query);
    if (!q->path.n || q->path.p[0] != '/')
        return false;
    q->dpath = unquote(q, q->path, false);
    q->url   = arena_printf(&q->a, STR_FMT "://" STR_FMT ":%d" STR_FMT, STR_ARG(q->scheme),
                            STR_ARG(q->hostname), q->port, STR_ARG(q->target));
    return true;
}

/**
 * Read the size line of a chunk. -1: the connection ended, -2: there is no size in it.
 * @param c (Conn*)
 * @return (i64)
 */
static i64 read_chunk_size(Conn* c) {
    char line[128];
    size_t n = 0, i = 0;
    i64 size = 0;
    int ch;
    while ((ch = conn_byte(c, 60)) >= 0 && ch != '\n')
        if (n < sizeof line - 1)
            line[n++] = (char)ch;
    if (ch < 0)
        return -1;
    for (; i < n && ch_hex((u8)line[i]) >= 0 && size <= WPT_MAX_BODY; i++)
        size = size * 16 + ch_hex((u8)line[i]);
    return i ? size : -2;
}

/**
 * Read a chunked body and skip its trailer. false: the connection ended, or *bad is set.
 * @param q (Rq*)
 * @param bad (int*)
 * @return (bool)
 */
static bool read_chunked_body(Rq* q, int* bad) {
    Buf b = {0};
    for (i64 size; (size = read_chunk_size(q->c));) {
        bool fits = size >= 0 && (u64)size + b.n <= WPT_MAX_BODY;
        if (fits)
            buf_reserve(&b, (size_t)size + 2);
        if (!fits || !conn_exact(q->c, b.p + b.n, (size_t)size + 2)) {
            buf_free(&b);
            *bad = size == -2 ? 400 : size >= 0 && !fits ? 413 : 0;
            return false;
        }
        b.n += (size_t)size;
    }
    size_t line = 0;
    for (int c; (c = conn_byte(q->c, 60)) >= 0;) {
        if (c == '\n' && !line)
            break;
        if (c == '\n')
            line = 0;
        else if (c != '\r')
            line++;
    }
    q->body = take_buf(q, &b);
    return true;
}

/**
 * Read one request. false: the connection is finished, or *bad is the status to answer with.
 * @param q (Rq*)
 * @param bad (int*)
 * @return (bool)
 */
static bool read_request(Rq* q, int* bad) {
    Str head, line, version;
    *bad = 0;
    if (!read_head(q, &head, bad))
        return false;
    cut(head, S("\n"), &line, &head);
    line = str_trim(line);
    if (!cut(line, S(" "), &q->method, &line) || !cut(line, S(" "), &q->target, &version) ||
        !str_starts(version, S("HTTP/1.")))
        *bad = 400;
    else
        *bad = parse_headers(q, head);
    if (*bad)
        return false;
    Str connection = HDR("Connection"), coding = HDR("Transfer-Encoding"),
        length = HDR("Content-Length"), expect = HDR("Expect");
    q->keep_alive =
        str_eq(version, S("HTTP/1.1")) && !(connection.p && str_ieq(connection, S("close")));
    if (!parse_target(q)) {
        *bad = 400;
        return false;
    }
    if (expect.p && str_ieq(expect, S("100-continue")))
        conn_write(q->c, S("HTTP/1.1 100 Continue\r\n\r\n"));
    q->body = S("");
    if (coding.p && str_ieq(str_trim(coding), S("chunked")))
        return read_chunked_body(q, bad);
    if (!length.p)
        return true;
    f64 n;
    if (!parse_num(length, &n) || n < 0 || n != floor(n) || n > WPT_MAX_BODY) {
        *bad = parse_num(length, &n) && n > WPT_MAX_BODY ? 413 : 400;
        return false;
    }
    char* p = arena_alloc(&q->a, (size_t)n + 1);
    if (!conn_exact(q->c, p, (size_t)n))
        return false;
    q->body = str_n(p, (size_t)n);
    return true;
}

/**
 * Read and answer one request. false: close the connection.
 * @param c (Conn*)
 * @return (bool)
 */
static bool serve_one(Conn* c) {
    Rq* q = xcalloc(1, sizeof *q);
    int bad;
    q->c      = c;
    q->s      = c->s;
    q->status = 200;
    bool got = read_request(q, &bad), more = false;
    f64 t0 = now_ms();
    if (!got && bad) {
        q->method = S("GET");
        json_error(q, bad, S(""));
        q->close = true;
        send_response(q);
    } else if (got) {
        if (setjmp(q->err)) {
            while (q->locks)
                stash_unlock(q);
            if (q->head_sent)
                q->close = true;
            else {
                Str why = q->reason;
                q->bare = false;
                json_error(q, q->status, why);
            }
        } else if (c->which == WPT_WS || c->which == WPT_WSS)
            ws_serve(q);
        else
            dispatch(q);
        if (!q->head_sent)
            send_response(q);
        else if (!resp_hdr(q, S("Content-Length")).p)
            q->close = true;
        more = q->keep_alive && !q->close && !c->dead;
        if (q->s->verbose)
            fprintf(stderr, "wptserve: %d " STR_FMT " " STR_FMT " (%.0f ms)\n", q->status,
                    STR_ARG(q->method), STR_ARG(q->url), now_ms() - t0);
    }
    vec_free(&q->h);
    vec_free(&q->get);
    vec_free(&q->post);
    vec_free(&q->rh);
    vec_free(&q->trickle);
    buf_free(&q->scratch);
    arena_free(&q->a);
    free(q);
    return more;
}

/**
 * Thread of one connection: the TLS handshake, then requests until it closes.
 * @param ud (void*)
 * @return (void*)
 */
static void* conn_thread(void* ud) {
    Conn* c      = ud;
    WptServer* s = c->s;
    char junk[4096];
    bool tls = c->which == WPT_HTTPS || c->which == WPT_HTTPS2ND || c->which == WPT_WSS ||
               c->which == WPT_HTTPS_LOCAL || c->which == WPT_HTTPS_PUBLIC,
         ok = true;
    if (tls) {
        c->ssl = SSL_new(s->ssl);
        SSL_set_fd(c->ssl, c->fd);
        for (int r; (r = SSL_accept(c->ssl)) != 1;) {
            int e = SSL_get_error(c->ssl, r);
            if ((e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) ||
                conn_poll(c, e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, 30) <= 0) {
                ok = false;
                break;
            }
        }
    }
    while (ok && serve_one(c)) {
    }
    if (ok && !c->dead) {
        if (c->ssl)
            SSL_shutdown(c->ssl);
        shutdown(c->fd, SHUT_WR);
        for (f64 end = now_ms() + 2000; now_ms() < end && !c->dead;)
            if (conn_poll(c, POLLIN, 1) <= 0 || recv(c->fd, junk, sizeof junk, 0) <= 0)
                break;
    }
    if (c->ssl)
        SSL_free(c->ssl);
    ERR_clear_error();
    close(c->fd);
    free(c);
    pthread_mutex_lock(&s->mu);
    s->conns--;
    pthread_cond_broadcast(&s->idle);
    pthread_mutex_unlock(&s->mu);
    return NULL;
}

/**
 * Thread that accepts connections on all ports until the server stops.
 * @param ud (void*)
 * @return (void*)
 */
static void* accept_thread(void* ud) {
    WptServer* s = ud;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&at, 1u << 20);
    while (!s->stopping) {
        struct pollfd p[WPT_CLOSED + 1];
        for (int i = 0; i < WPT_CLOSED; i++)
            p[i] = (struct pollfd){.fd = s->listen[i], .events = POLLIN};
        p[WPT_CLOSED] = (struct pollfd){.fd = s->stop_pipe[0], .events = POLLIN};
        if (poll(p, WPT_CLOSED + 1, -1) < 0 && errno != EINTR)
            break;
        if (p[WPT_CLOSED].revents)
            break;
        for (int i = 0; i < WPT_CLOSED; i++) {
            if (!p[i].revents)
                continue;
            pthread_mutex_lock(&s->mu);
            while (s->conns >= WPT_MAX_CONNS && !s->stopping)
                pthread_cond_wait(&s->idle, &s->mu);
            pthread_mutex_unlock(&s->mu);
            struct sockaddr_in sa;
            socklen_t sl = sizeof sa;
            int fd = accept(s->listen[i], (struct sockaddr*)&sa, &sl), on = 1;
            if (fd < 0) {
                if (errno == EMFILE || errno == ENFILE)
                    usleep(10000);
                continue;
            }
            fcntl(fd, F_SETFL, O_NONBLOCK);
            fcntl(fd, F_SETFD, FD_CLOEXEC);
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
#ifdef SO_NOSIGPIPE
            setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
            Conn* c      = xcalloc(1, sizeof *c);
            c->s         = s;
            c->fd        = fd;
            c->which     = (WptPort)i;
            c->peer_port = ntohs(sa.sin_port);
            pthread_mutex_lock(&s->mu);
            s->conns++;
            pthread_mutex_unlock(&s->mu);
            pthread_t t;
            if (pthread_create(&t, &at, conn_thread, c)) {
                close(fd);
                free(c);
                pthread_mutex_lock(&s->mu);
                s->conns--;
                pthread_mutex_unlock(&s->mu);
            }
        }
    }
    pthread_attr_destroy(&at);
    return NULL;
}

/**
 * Make a TLS context with a new self-signed certificate for the test hosts. NULL on failure.
 * @return (SSL_CTX*)
 */
static SSL_CTX* make_tls(void) {
    EVP_PKEY* key = EVP_EC_gen("P-256");
    X509* x       = X509_new();
    SSL_CTX* ctx  = SSL_CTX_new(TLS_server_method());
    X509V3_CTX v3;
    bool ok = false;
    u64 serial;
    if (key && x && ctx) {
        RAND_bytes((u8*)&serial, sizeof serial);
        X509_set_version(x, 2);
        ASN1_INTEGER_set_uint64(X509_get_serialNumber(x), serial >> 1);
        X509_gmtime_adj(X509_getm_notBefore(x), -86400);
        X509_gmtime_adj(X509_getm_notAfter(x), 86400 * 30);
        X509_set_pubkey(x, key);
        X509_NAME* n = X509_NAME_new();
        X509_NAME_add_entry_by_txt(n, "CN", MBSTRING_ASC, (const u8*)WPT_HOST, -1, -1, 0);
        X509_set_subject_name(x, n);
        X509_set_issuer_name(x, n);
        X509_NAME_free(n);
        X509V3_set_ctx(&v3, x, x, NULL, NULL, 0);
        X509_EXTENSION* e =
            X509V3_EXT_conf_nid(NULL, &v3, NID_subject_alt_name,
                                "DNS:" WPT_HOST ",DNS:*." WPT_HOST ",DNS:*.www." WPT_HOST
                                ",DNS:*.www1." WPT_HOST ",DNS:*.www2." WPT_HOST ",DNS:" WPT_ALT_HOST
                                ",DNS:*." WPT_ALT_HOST ",DNS:localhost,IP:127.0.0.1");
        if (e) {
            X509_add_ext(x, e, -1);
            X509_EXTENSION_free(e);
        }
        ok = X509_sign(x, key, EVP_sha256()) && SSL_CTX_use_certificate(ctx, x) == 1 &&
             SSL_CTX_use_PrivateKey(ctx, key) == 1;
        SSL_CTX_set_mode(ctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
        SSL_CTX_set_options(ctx, SSL_OP_IGNORE_UNEXPECTED_EOF);
    }
    X509_free(x);
    EVP_PKEY_free(key);
    if (!ok) {
        SSL_CTX_free(ctx);
        ctx = NULL;
    }
    return ctx;
}

/**
 * Free a server whose threads have ended, or that did not start.
 * @param s (WptServer*)
 * @return (void)
 */
static void serve_free(WptServer* s) {
    for (int i = 0; i < WPT_NPORTS; i++)
        if (s->listen[i] >= 0)
            close(s->listen[i]);
    if (s->stop_pipe[0] >= 0)
        close(s->stop_pipe[0]);
    if (s->stop_pipe[1] >= 0)
        close(s->stop_pipe[1]);
    for (size_t i = 0; i < s->stash.cap; i++)
        if (s->stash.ents[i].used)
            free(s->stash.ents[i].val);
    map_free(&s->stash);
    SSL_CTX_free(s->ssl);
    buf_free(&s->report_js);
    buf_free(&s->vendor_js);
    pthread_mutex_destroy(&s->mu);
    pthread_mutex_destroy(&s->stash_mu);
    pthread_cond_destroy(&s->idle);
    free(s);
}

/**
 * Open one listening socket; the port that stands for a closed one is only bound. false: the port
 * is in use.
 * @param s (WptServer*)
 * @param which (int)
 * @param port (int)
 * @return (bool)
 */
static bool open_port(WptServer* s, int which, int port) {
    struct sockaddr_in sa = {.sin_family      = AF_INET,
                             .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
                             .sin_port        = htons((u16)port)};
    socklen_t sl          = sizeof sa;
    int on = 1, fd = s->listen[which] = socket(AF_INET, SOCK_STREAM, 0);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    if (fd < 0 || bind(fd, (struct sockaddr*)&sa, sl) || (which != WPT_CLOSED && listen(fd, 256)))
        return false;
    getsockname(fd, (struct sockaddr*)&sa, &sl);
    s->port[which] = ntohs(sa.sin_port);
    fcntl(fd, F_SETFL, O_NONBLOCK);
    return true;
}

/**
 * Take over the configuration and open all ports. NULL, or why that failed.
 * @param s (WptServer*)
 * @param cfg (const WptServeConfig*)
 * @return (const char*)
 */
static const char* serve_setup(WptServer* s, const WptServeConfig* cfg) {
    static const int dflt[WPT_NPORTS] = {8000, 8001, 8443, 8444, 8888, 8889};
    struct stat st;
    if (!realpath(cfg->root, s->root) || stat(s->root, &st) || !S_ISDIR(st.st_mode))
        return "the wpt root is not a directory";
    if (cfg->report_js && !file_read(cfg->report_js, &s->report_js))
        return "cannot read the testharnessreport.js replacement";
    if (cfg->vendor_js && !file_read(cfg->vendor_js, &s->vendor_js))
        return "cannot read the testdriver-vendor.js replacement";
    if (!(s->ssl = make_tls()))
        return "cannot create the TLS certificate";
    if (pipe(s->stop_pipe))
        return "cannot create a pipe";
    s->root_n = strlen(s->root);
    if (!cfg->support || !realpath(cfg->support, s->support))
        s->support[0] = 0;
    if (cfg->report_js && !s->report_js.p)
        buf_reserve(&s->report_js, 1);
    if (cfg->vendor_js && !s->vendor_js.p)
        buf_reserve(&s->vendor_js, 1);
    for (int i = 0; i < WPT_NPORTS; i++)
        if (!open_port(s, i, cfg->port[i] ? cfg->port[i] : cfg->ephemeral ? 0 : dflt[i]))
            return "cannot listen: is the port in use?";
    return NULL;
}

/**
 * Start a server and its threads. NULL on failure, with static text in *err.
 * @param cfg (const WptServeConfig*)
 * @param err (const char**)
 * @return (WptServer*)
 */
static inline WptServer* wpt_serve_start(const WptServeConfig* cfg, const char** err) {
    WptServer* s    = xcalloc(1, sizeof *s);
    s->verbose      = cfg->verbose;
    s->stop_pipe[0] = s->stop_pipe[1] = -1;
    for (int i = 0; i < WPT_NPORTS; i++)
        s->listen[i] = -1;
    pthread_mutexattr_t ma;
    pthread_mutexattr_init(&ma);
    pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&s->mu, NULL);
    pthread_mutex_init(&s->stash_mu, &ma);
    pthread_mutexattr_destroy(&ma);
    pthread_cond_init(&s->idle, NULL);
    const char* e = serve_setup(s, cfg);
    if (!e && pthread_create(&s->acceptor, NULL, accept_thread, s))
        e = "cannot create a thread";
    if (!e)
        return s;
    if (err)
        *err = e;
    serve_free(s);
    return NULL;
}

/**
 * Return the port number in use for a protocol.
 * @param s (const WptServer*)
 * @param which (WptPort)
 * @return (int)
 */
static inline int wpt_serve_port(const WptServer* s, WptPort which) { return s->port[which]; }

/**
 * Stop a server: interrupts sleeping handlers, closes every connection, joins and frees.
 * @param s (WptServer*)
 * @return (void)
 */
static inline void wpt_serve_stop(WptServer* s) {
    if (!s)
        return;
    s->stopping = true;
    close(s->stop_pipe[1]);
    s->stop_pipe[1] = -1;
    pthread_mutex_lock(&s->mu);
    pthread_cond_broadcast(&s->idle);
    pthread_mutex_unlock(&s->mu);
    pthread_join(s->acceptor, NULL);
    pthread_mutex_lock(&s->mu);
    while (s->conns)
        pthread_cond_wait(&s->idle, &s->mu);
    pthread_mutex_unlock(&s->mu);
    serve_free(s);
}

#include "wptserve_py.h"
#include "wptserve_ws.h"
#undef CAT
#undef STR
#undef ABSENT
#undef HDR
#undef ARG
#undef ARGD
#undef NEED
#undef HAS
#undef EACH_ARG
#undef POST
#undef SET
#undef ADD
#undef SETL
#undef ADDL
#undef BODYL
#undef PCT
#undef H
#undef CTYPE
#undef SF_NOCACHE
#undef CK_OK
#undef IDN
#undef ST
#undef SAVE
#undef X_PASS
#undef RD
#undef KEEP
#undef FC
#undef FA
#undef FCO
#undef SFS
#undef CK
#undef XR
#undef SCR
#undef LNK
#undef OIS
#undef COEP
#undef QE
#undef NAV
#undef URLS
#undef ws_text
#undef WQ
#endif
