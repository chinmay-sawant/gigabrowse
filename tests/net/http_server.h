#ifndef HTTP_SERVER_H
#define HTTP_SERVER_H
#include "../../src/net/http.h"
#include "../scratch.h"
#include "../test.h"
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/x509v3.h>
#include <stdarg.h>
#ifdef _WIN32
#include <winsock2.h>
#else
#include <sys/socket.h>
#endif

static atomic_int g_srv_failed;
#define SCHECK(c)                                                                                  \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            atomic_fetch_add(&g_srv_failed, 1);                                                    \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                           \
        }                                                                                          \
    } while (0)
#define SRV_CHECKS() CHECK(!atomic_load(&g_srv_failed))

typedef struct Peer {
    struct Srv* s;
    int fd;
    SSL* ssl;
    int served;
    int patience;
} Peer;

typedef struct Srv {
    int fd, port;
    SSL_CTX* ctx;
    void (*serve)(Peer*);
    atomic_int conns, open, stop;
    pthread_mutex_t mu;
    Map count, last;
    pthread_t t;
} Srv;

/**
 * Read up to n bytes, through TLS if any; 0 or less at the end or on an error.
 * @param p (Peer*)
 * @param b (void*)
 * @param n (size_t)
 * @return (ptrdiff_t)
 */
static ptrdiff_t peer_read(Peer* p, void* b, size_t n) {
    if (p->patience && !os_sock_wait(p->fd, false, p->patience))
        return -1;
    return p->ssl ? SSL_read(p->ssl, b, (int)n) : os_recv(p->fd, b, n);
}

/**
 * Write all of s, through TLS if any; false when the peer is gone.
 * @param p (Peer*)
 * @param s (Str)
 * @return (bool)
 */
static bool peer_write(Peer* p, Str s) {
    while (s.n) {
        ptrdiff_t r = p->ssl ? SSL_write(p->ssl, s.p, (int)MIN(s.n, (size_t)1 << 20))
                             : os_send(p->fd, s.p, s.n);
        if (r <= 0)
            return false;
        s = str_sub(s, (size_t)r, s.n);
    }
    return true;
}

/**
 * Serve one connection on its own thread, then close it and free the Peer in arg.
 * @param arg (void*)
 * @return (void*)
 */
static void* peer_main(void* arg) {
    Peer* p = arg;
    if (p->s->ctx) {
        p->ssl = SSL_new(p->s->ctx);
        SSL_set_fd(p->ssl, p->fd);
        if (SSL_accept(p->ssl) != 1) {
            SSL_free(p->ssl);
            p->ssl = NULL;
            goto out;
        }
    }
    p->s->serve(p);
    if (p->ssl) {
        SSL_shutdown(p->ssl);
        SSL_free(p->ssl);
    }
    os_sock_finish(p->fd);
    for (char junk[4096];
         os_sock_wait(p->fd, false, 300) && os_recv(p->fd, junk, sizeof junk) > 0;) {
    }
out:
    os_sock_close(p->fd);
    atomic_fetch_sub(&p->s->open, 1);
    free(p);
    OPENSSL_thread_stop();
    return NULL;
}

/**
 * Accept connections until srv_stop(), each on a detached thread.
 * @param arg (void*)
 * @return (void*)
 */
static void* srv_main(void* arg) {
    Srv* s = arg;
    for (int fd; (fd = os_accept(s->fd)) >= 0 && !atomic_load(&s->stop);) {
        Peer* p = xcalloc(1, sizeof *p);
        pthread_t t;
        *p = (Peer){.s = s, .fd = fd};
        atomic_fetch_add(&s->conns, 1);
        atomic_fetch_add(&s->open, 1);
        if (pthread_create(&t, NULL, peer_main, p) == 0)
            pthread_detach(t);
    }
    return NULL;
}

/**
 * Start a server on a free loopback port; ctx turns on TLS and stays the caller's.
 * @param s (Srv*)
 * @param serve (void (*)(Peer*))
 * @param ctx (SSL_CTX*)
 * @return (void)
 */
__attribute__((unused)) static void srv_start(Srv* s, void (*serve)(Peer*), SSL_CTX* ctx) {
    OsAddr a = {.ip = {127, 0, 0, 1}};
    *s       = (Srv){.serve = serve, .ctx = ctx};
    pthread_mutex_init(&s->mu, NULL);
    s->fd = os_listen(&a);
    if (s->fd < 0)
        panic("test server: cannot listen");
    s->port = a.port;
    pthread_create(&s->t, NULL, srv_main, s);
}

/**
 * Stop accepting, wait up to 3 s for open connections, and free the server's records.
 * @param s (Srv*)
 * @return (void)
 */
__attribute__((unused)) static void srv_stop(Srv* s) {
    int error;
    atomic_store(&s->stop, 1);
    int fd = os_connect(&(OsAddr){.ip = {127, 0, 0, 1}, .port = (u16)s->port}, &error);
    pthread_join(s->t, NULL);
    os_sock_close(fd);
    os_sock_close(s->fd);
    for (int i = 0; i < 300 && atomic_load(&s->open); i++)
        os_sleep(10);
    for (size_t i = 0; i < s->last.cap; i++)
        if (s->last.ents[i].used) {
            buf_free(s->last.ents[i].val);
            free(s->last.ents[i].val);
        }
    map_free(&s->last);
    map_free(&s->count);
}

typedef struct SReq {
    Str method, path, query;
    H1Head h;
    Buf in, body;
    char* line;
} SReq;

/**
 * Read one request with its body; carry keeps bytes read beyond it. False at the end.
 * @param p (Peer*)
 * @param r (SReq*)
 * @param carry (Buf*)
 * @return (bool)
 */
static bool peer_request(Peer* p, SReq* r, Buf* carry) {
    char tmp[16384];
    ptrdiff_t e;
    Buf fake = {0};
    *r       = (SReq){.in = *carry};
    *carry   = (Buf){0};
    while ((e = str_find(buf_str(&r->in), S("\r\n\r\n"))) < 0) {
        ptrdiff_t n = peer_read(p, tmp, sizeof tmp);
        if (n <= 0) {
            buf_free(&r->in);
            return false;
        }
        buf_put(&r->in, tmp, (size_t)n);
        if (r->in.p[0] == 0x16) {
            buf_free(&r->in);
            return false;
        }
    }
    Str head      = str_sub(buf_str(&r->in), 0, (size_t)e + 4);
    ptrdiff_t eol = str_find(head, S("\r\n"));
    size_t scan   = 0;
    r->line       = str_dupz(str_sub(head, 0, (size_t)eol));
    Str l         = str_c(r->line);
    ptrdiff_t s1  = str_find_ch(l, ' ');
    r->method     = str_sub(l, 0, (size_t)s1);
    Str t         = str_sub(l, (size_t)s1 + 1, l.n - 9);
    ptrdiff_t q   = str_find_ch(t, '?');
    r->path       = q < 0 ? t : str_sub(t, 0, (size_t)q);
    r->query      = q < 0 ? (Str){0} : str_sub(t, (size_t)q + 1, t.n);
    buf_puts(&fake, S("HTTP/1.1 200 OK"));
    buf_puts(&fake, str_sub(head, (size_t)eol, head.n));
    h1_parse_head(buf_str(&fake), &scan, &r->h);
    buf_free(&fake);
    i64 len     = MAX(h1_content_length(&r->h.h), 0);
    size_t have = (size_t)e + 4;
    while (r->in.n < have + (size_t)len) {
        ptrdiff_t n = peer_read(p, tmp, sizeof tmp);
        if (n <= 0)
            break;
        buf_put(&r->in, tmp, (size_t)n);
    }
    size_t end = MIN(r->in.n, have + (size_t)len);
    buf_put(&r->body, r->in.p + have, end - have);
    buf_put(carry, r->in.p + end, r->in.n - end);
    return true;
}

/**
 * Free what peer_request() filled in.
 * @param r (SReq*)
 * @return (void)
 */
static void sreq_free(SReq* r) {
    free(r->line);
    h1_head_free(&r->h);
    buf_free(&r->in);
    buf_free(&r->body);
}

typedef struct Params {
    Str id, etag, body;
    Buf store[4];
    Headers h;
    int status, delay, slow, hang, repeat;
    Buf raw;
} Params;

/**
 * Store one query parameter of a scripted request in the Params p.
 * @param p (Params*)
 * @param k (Str)
 * @param v (Str)
 * @return (void)
 */
static void on_param(Params* p, Str k, Str v) {
    char* z = str_dupz(v);
    int n   = atoi(z);
    free(z);
    if (str_eq(k, S("id"))) {
        buf_puts(&p->store[0], v);
        p->id = buf_str(&p->store[0]);
    } else if (str_eq(k, S("etag"))) {
        buf_puts(&p->store[1], v);
        p->etag = buf_str(&p->store[1]);
    } else if (str_eq(k, S("body"))) {
        buf_puts(&p->store[2], v);
        p->body = buf_str(&p->store[2]);
    } else if (str_eq(k, S("d")))
        buf_puts(&p->raw, v);
    else if (str_eq(k, S("status")))
        p->status = n;
    else if (str_eq(k, S("delay")))
        p->delay = n;
    else if (str_eq(k, S("slow")))
        p->slow = n;
    else if (str_eq(k, S("hang")))
        p->hang = n;
    else if (str_eq(k, S("repeat")))
        p->repeat = n;
    else if (str_eq(k, S("h"))) {
        ptrdiff_t c = str_find_ch(v, ':');
        if (c > 0)
            headers_add(&p->h, str_sub(v, 0, (size_t)c), str_trim(str_sub(v, (size_t)c + 1, v.n)));
    }
}

/**
 * Like url_form_parse, but bytes stay bytes and '+' is literal.
 * @param q (Str)
 * @param p (Params*)
 * @return (void)
 */
static void each_param(Str q, Params* p) {
    while (q.n) {
        ptrdiff_t amp = str_find_ch(q, '&');
        Str kv        = str_sub(q, 0, amp < 0 ? q.n : (size_t)amp);
        Buf v         = {0};
        q             = str_sub(q, kv.n + 1, q.n);
        ptrdiff_t eq  = str_find_ch(kv, '=');
        if (eq < 0)
            continue;
        url_percent_decode(str_sub(kv, (size_t)eq + 1, kv.n), &v);
        on_param(p, str_sub(kv, 0, (size_t)eq), buf_str(&v));
        buf_free(&v);
    }
}

/**
 * Record a request under id and return how many came with it so far.
 * @param s (Srv*)
 * @param id (Str)
 * @param r (SReq*)
 * @return (int)
 */
static int srv_note(Srv* s, Str id, SReq* r) {
    pthread_mutex_lock(&s->mu);
    size_t c = (size_t)map_get(&s->count, id) + 1;
    map_set(&s->count, id, (void*)c);
    Buf* b = map_get(&s->last, id);
    if (!b) {
        b = xcalloc(1, sizeof *b);
        map_set(&s->last, id, b);
    }
    b->n = 0;
    buf_puts(b, str_c(r->line));
    buf_putc(b, '\n');
    for (size_t i = 0; i < r->h.h.n; i++) {
        buf_puts(b, r->h.h.p[i].name);
        buf_puts(b, S(": "));
        buf_puts(b, r->h.h.p[i].value);
        buf_putc(b, '\n');
    }
    buf_putc(b, '\n');
    buf_puts(b, buf_str(&r->body));
    pthread_mutex_unlock(&s->mu);
    return (int)c;
}

/**
 * Return how many requests came with an id.
 * @param s (Srv*)
 * @param id (const char*)
 * @return (int)
 */
__attribute__((unused)) static int srv_count(Srv* s, const char* id) {
    pthread_mutex_lock(&s->mu);
    int c = (int)(size_t)map_get(&s->count, str_c(id));
    pthread_mutex_unlock(&s->mu);
    return c;
}

/**
 * value of a header in the last request for id; "" when absent. Static buffers: enough for one
 * CHECK.
 * @param s (Srv*)
 * @param id (const char*)
 * @param name (const char*)
 * @return (Str)
 */
__attribute__((unused)) static Str srv_last(Srv* s, const char* id, const char* name) {
    static char out[4][4096];
    static int turn;
    char* o  = out[turn++ & 3];
    size_t n = 0;
    pthread_mutex_lock(&s->mu);
    Buf* b = map_get(&s->last, str_c(id));
    Str l  = b ? buf_str(b) : (Str){0};
    while (l.n) {
        ptrdiff_t e = str_find_ch(l, '\n');
        Str line    = str_sub(l, 0, e < 0 ? l.n : (size_t)e);
        size_t k    = strlen(name);
        l           = str_sub(l, line.n + 1, l.n);
        if (!line.n)
            break;
        if (line.n > k + 1 && line.p[k] == ':' && str_ieq(str_sub(line, 0, k), str_c(name))) {
            n = MIN(line.n - k - 2, sizeof out[0]);
            memcpy(o, line.p + k + 2, n);
            break;
        }
    }
    pthread_mutex_unlock(&s->mu);
    return str_n(o, n);
}

/**
 * Answer requests as their query asks, see the paths above, until the connection ends.
 * @param p (Peer*)
 * @return (void)
 */
__attribute__((unused)) static void serve_http(Peer* p) {
    Buf carry = {0};
    SReq r;
    bool keep = true;
    while (keep && !atomic_load(&p->s->stop) && peer_request(p, &r, &carry)) {
        Params a = {.status = 200};
        Buf o    = {0};
        p->served++;
        each_param(r.query, &a);
        int count = srv_note(p->s, a.id.n ? a.id : r.path, &r);
        if (a.delay)
            os_sleep(a.delay);
        if (str_eq(r.path, S("/raw"))) {
            for (size_t i = 0; a.slow && i < a.raw.n; i++) {
                if (!peer_write(p, str_n(a.raw.p + i, 1)))
                    break;
                os_sleep(a.slow * 100 / 1000.);
            }
            if (!a.slow)
                peer_write(p, buf_str(&a.raw));
            char junk[256];
            if (a.hang)
                while (!atomic_load(&p->s->stop))
                    if (os_sock_wait(p->fd, false, 50) && peer_read(p, junk, sizeof junk) <= 0)
                        break;
            keep = false;
        } else {
            Buf body = {0};
            if (str_eq(r.path, S("/echo"))) {
                buf_puts(&body, str_c(r.line));
                buf_putc(&body, '\n');
                for (size_t i = 0; i < r.h.h.n; i++) {
                    buf_puts(&body, r.h.h.p[i].name);
                    buf_puts(&body, S(": "));
                    buf_puts(&body, r.h.h.p[i].value);
                    buf_putc(&body, '\n');
                }
                buf_putc(&body, '\n');
                buf_puts(&body, buf_str(&r.body));
            } else
                for (int i = 0; i < MAX(a.repeat, 1); i++)
                    buf_puts(&body, a.body);
            bool same = a.etag.n && str_eq(headers_get(&r.h.h, S("If-None-Match")), a.etag);
            if (same) {
                a.status = 304;
                body.n   = 0;
            }
            buf_printf(&o, "HTTP/1.1 %d %s\r\nX-Count: %d\r\nX-Conn: %d\r\n", a.status,
                       same ? "Not Modified" : "Fine", count, p->served);
            if (!same && !headers_get(&a.h, S("Transfer-Encoding")).p)
                buf_printf(&o, "Content-Length: %zu\r\n", body.n);
            if (a.etag.n)
                buf_printf(&o, "ETag: " STR_FMT "\r\n", STR_ARG(a.etag));
            for (size_t i = 0; i < a.h.n; i++)
                buf_printf(&o, STR_FMT ": " STR_FMT "\r\n", STR_ARG(a.h.p[i].name),
                           STR_ARG(a.h.p[i].value));
            buf_puts(&o, S("\r\n"));
            if (!str_eq(r.method, S("HEAD")))
                buf_puts(&o, buf_str(&body));
            keep = peer_write(p, buf_str(&o)) &&
                   !str_ieq(headers_get(&a.h, S("Connection")), S("close"));
            buf_free(&body);
        }
        headers_free(&a.h);
        buf_free(&a.raw);
        for (int i = 0; i < 4; i++)
            buf_free(&a.store[i]);
        buf_free(&o);
        sreq_free(&r);
    }
    buf_free(&carry);
}

typedef struct Cert {
    EVP_PKEY* key;
    X509* x;
} Cert;

/**
 * Add an X.509 extension from its textual value.
 * @param x (X509*)
 * @param issuer (X509*)
 * @param nid (int)
 * @param v (const char*)
 * @return (void)
 */
static void add_ext(X509* x, X509* issuer, int nid, const char* v) {
    X509V3_CTX c;
    X509V3_set_ctx(&c, issuer, x, NULL, NULL, 0);
    X509_EXTENSION* e = X509V3_EXT_conf_nid(NULL, &c, nid, v);
    X509_add_ext(x, e, -1);
    X509_EXTENSION_free(e);
}

/**
 * Create a certificate signed by ca, or itself; from and to are seconds from now.
 * @param cn (const char*)
 * @param san (const char*)
 * @param ca (const Cert*)
 * @param from (long)
 * @param to (long)
 * @return (Cert)
 */
__attribute__((unused)) static Cert make_cert(const char* cn, const char* san, const Cert* ca,
                                              long from, long to) {
    Cert c             = {EVP_EC_gen("P-256"), X509_new()};
    static long serial = 1000;
    X509_set_version(c.x, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(c.x), serial++);
    X509_gmtime_adj(X509_getm_notBefore(c.x), from);
    X509_gmtime_adj(X509_getm_notAfter(c.x), to);
    X509_set_pubkey(c.x, c.key);
    X509_NAME* name = X509_NAME_new();
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const u8*)cn, -1, -1, 0);
    X509_set_subject_name(c.x, name);
    X509_NAME_free(name);
    X509_set_issuer_name(c.x, X509_get_subject_name(ca ? ca->x : c.x));
    if (ca) {
        add_ext(c.x, ca->x, NID_subject_alt_name, san);
        add_ext(c.x, ca->x, NID_basic_constraints, "critical,CA:FALSE");
    } else {
        add_ext(c.x, c.x, NID_basic_constraints, "critical,CA:TRUE");
        add_ext(c.x, c.x, NID_key_usage, "critical,keyCertSign");
    }
    X509_sign(c.x, ca ? ca->key : c.key, EVP_sha256());
    return c;
}

/**
 * Free a certificate and its key.
 * @param c (Cert*)
 * @return (void)
 */
__attribute__((unused)) static void cert_free(Cert* c) {
    EVP_PKEY_free(c->key);
    X509_free(c->x);
}

/**
 * Accept only the ALPN protocol given as want.
 * @param s (SSL*)
 * @param out (const u8**)
 * @param n (u8*)
 * @param in (const u8*)
 * @param inlen (unsigned)
 * @param want (void*)
 * @return (int)
 */
static int pick_alpn(SSL* s, const u8** out, u8* n, const u8* in, unsigned inlen, void* want) {
    UNUSED(s);
    for (unsigned i = 0; i + in[i] < inlen; i += in[i] + 1u)
        if (in[i] == strlen(want) && !memcmp(in + i + 1, want, in[i])) {
            *out = in + i + 1;
            *n   = in[i];
            return SSL_TLSEXT_ERR_OK;
        }
    return SSL_TLSEXT_ERR_NOACK;
}

/**
 * Create a server context for a certificate; alpn may be NULL, else must stay alive.
 * @param c (const Cert*)
 * @param alpn (const char*)
 * @return (SSL_CTX*)
 */
__attribute__((unused)) static SSL_CTX* srv_ctx(const Cert* c, const char* alpn) {
    SSL_CTX* x = SSL_CTX_new(TLS_server_method());
    SSL_CTX_use_certificate(x, c->x);
    SSL_CTX_use_PrivateKey(x, c->key);
    SSL_CTX_set_session_id_context(x, (const u8*)"t", 1);
    if (alpn)
        SSL_CTX_set_alpn_select_cb(x, pick_alpn, (void*)alpn);
    return x;
}

typedef struct Res {
    bool done, got;
    int status, raw;
    RespType type;
    bool redirected, cached;
    Buf body, url;
    Headers h;
    char err[200];
    int chunks;
    f64 first;
    NetRequest* r;
    int cancel_at;
    size_t sent;
} Res;

/**
 * Store the response head, and cancel when cancel_at is 1 (NetCallbacks).
 * @param ud (void*)
 * @param r (const NetResponse*)
 * @return (void)
 */
static void res_headers(void* ud, const NetResponse* r) {
    Res* x        = ud;
    x->got        = true;
    x->status     = r->status;
    x->raw        = r->raw_status;
    x->type       = r->type;
    x->redirected = r->redirected;
    x->cached     = r->from_cache;
    buf_puts(&x->url, r->url.href);
    headers_copy(&x->h, &r->headers);
    if (x->cancel_at == 1) {
        net_cancel(x->r);
        x->done = true;
    }
}

/**
 * Append body data, and cancel when cancel_at is 2 (NetCallbacks).
 * @param ud (void*)
 * @param d (Str)
 * @return (void)
 */
static void res_data(void* ud, Str d) {
    Res* x = ud;
    if (!x->chunks++)
        x->first = now_ms();
    buf_puts(&x->body, d);
    if (x->cancel_at == 2) {
        net_cancel(x->r);
        x->done = true;
    }
}

/**
 * Store the end of a request; a second end fails the test (NetCallbacks).
 * @param ud (void*)
 * @param e (const char*)
 * @return (void)
 */
static void res_done(void* ud, const char* e) {
    Res* x = ud;
    if (x->done)
        CHECK(!"callback after the end");
    x->done = true;
    if (e)
        snprintf(x->err, sizeof x->err, "%s", e);
}

/**
 * Store the upload progress (NetCallbacks).
 * @param ud (void*)
 * @param a (u64)
 * @param b (u64)
 * @return (void)
 */
static void res_sent(void* ud, u64 a, u64 b) {
    Res* x = ud;
    UNUSED(b);
    x->sent = (size_t)a;
}

/**
 * Free the data of a response.
 * @param r (Res*)
 * @return (void)
 */
__attribute__((unused)) static void res_free(Res* r) {
    buf_free(&r->body);
    buf_free(&r->url);
    headers_free(&r->h);
}

/**
 * Start a request that reports into x, which must outlive it.
 * @param n (Net*)
 * @param f (NetFetch)
 * @param x (Res*)
 * @return (void)
 */
static void res_start(Net* n, NetFetch f, Res* x) {
    x->r = net_fetch(n, &f, &(NetCallbacks){x, res_headers, res_data, res_done, res_sent});
}

/**
 * Handle network events until *done, for at most ms milliseconds; returns *done.
 * @param n (Net*)
 * @param done (const bool*)
 * @param ms (f64)
 * @return (bool)
 */
static bool res_spin(Net* n, const bool* done, f64 ms) {
    f64 until = now_ms() + ms;
    while (!*done && now_ms() < until) {
        os_bell_wait(net_fd(n), 50);
        net_poll(n);
    }
    return *done;
}

/**
 * Run a request to its end; a timeout after 15 s fails the test.
 * @param n (Net*)
 * @param f (NetFetch)
 * @return (Res)
 */
__attribute__((unused)) static Res get(Net* n, NetFetch f) {
    Res x = {0};
    res_start(n, f, &x);
    if (!res_spin(n, &x.done, 15000)) {
        fprintf(stderr, "timeout: " STR_FMT "\n", STR_ARG(f.url));
        net_cancel(x.r);
        CHECK(!"request finished");
    }
    return x;
}

static Str U(const char* fmt, ...) PRINTF_LIKE(1, 2);

/**
 * Format a URL; valid for the next seven calls.
 * @param fmt (const char*)
 * @return (Str)
 */
__attribute__((unused)) static Str U(const char* fmt, ...) {
    static char b[8][8192];
    static int k;
    char* o = b[k++ & 7];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(o, sizeof b[0], fmt, ap);
    va_end(ap);
    return str_n(o, (size_t)n);
}

/**
 * Create a temporary directory; its path is valid until the next call.
 * @return (char*)
 */
__attribute__((unused)) static char* temp_dir(void) {
    static ScratchPath d;
    return scratch_new(d, "net") ? d : NULL;
}
#endif
