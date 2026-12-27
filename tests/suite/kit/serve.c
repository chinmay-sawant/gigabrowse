#include "server.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <openssl/err.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <unistd.h>

typedef struct Served {
    char *type, *body;
    size_t n;
    void (*answer)(Exchange*);
} Served;

typedef struct Asked {
    int n;
    Buf last;
} Asked;

static struct {
    int port[PORT__N], fd[PORT__N];
    pthread_mutex_t mu;
    Map pages;
    Map asked;
    int lines[256];
    int nlines;
    atomic_bool off;
} server = {.mu = PTHREAD_MUTEX_INITIALIZER};

/**
 * Read from a connection, through TLS if any.
 * @param l (Line*)
 * @param to (void*)
 * @param n (size_t)
 * @return (ptrdiff_t) 0 or less at the end
 */
ptrdiff_t line_read(Line* l, void* to, size_t n) {
    return l->ssl ? SSL_read(l->ssl, to, (int)n) : recv(l->fd, to, n, 0);
}

/**
 * Write to a connection; false when the peer is gone.
 * @param l (Line*)
 * @param s (Str)
 * @return (bool)
 */
bool line_write(Line* l, Str s) {
    while (s.n) {
        ptrdiff_t n = l->ssl ? SSL_write(l->ssl, s.p, (int)MIN(s.n, (size_t)1 << 20))
                             : send(l->fd, s.p, s.n, 0);
        if (n <= 0)
            return false;
        s = str_sub(s, (size_t)n, s.n);
    }
    return true;
}

/**
 * Read exactly n bytes; false when the connection ends before.
 * @param l (Line*)
 * @param to (void*)
 * @param n (size_t)
 * @return (bool)
 */
bool line_exact(Line* l, void* to, size_t n) {
    for (size_t got = 0; got < n;) {
        ptrdiff_t k = line_read(l, (char*)to + got, n - got);
        if (k <= 0)
            return false;
        got += (size_t)k;
    }
    return true;
}

/**
 * Wait, or until the peer goes away.
 * @param l (Line*)
 * @param ms (int)
 * @return (bool) false when it went away
 */
bool line_quiet(Line* l, int ms) {
    struct pollfd p = {l->fd, POLLIN, 0};
    char junk[512];
    return poll(&p, 1, ms) <= 0 || line_read(l, junk, sizeof junk) > 0;
}

/**
 * Put something at a path, replacing what is there.
 * @param path (const char*)
 * @param v (Served) its strings are taken over
 * @return (void)
 */
static void put_page(const char* path, Served v) {
    Served* s = xmalloc(sizeof *s);
    *s        = v;
    pthread_mutex_lock(&server.mu);
    map_set(&server.pages, str_c(path), s);
    pthread_mutex_unlock(&server.mu);
}

/**
 * Serve text at a path.
 * @param path (const char*)
 * @param type (const char*) Content-Type; more header lines may follow after line feeds
 * @param body (const char*)
 * @return (void)
 */
void serve(const char* path, const char* type, const char* body) {
    const char* full = text("%s", body);
    put_page(path, (Served){.type = str_dupz(str_c(text("%s", type))),
                            .body = str_dupz(str_c(full)),
                            .n    = strlen(full)});
}

/**
 * Serve bytes at a path.
 * @param path (const char*)
 * @param type (const char*) as for serve
 * @param body (Str)
 * @return (void)
 */
void serve_bytes(const char* path, const char* type, Str body) {
    put_page(path, (Served){.type = str_dupz(str_c(type)), .body = str_dupz(body), .n = body.n});
}

/**
 * Let a function answer what is asked at a path, on the thread of the connection.
 * @param path (const char*)
 * @param answer (void (*)(Exchange*))
 * @return (void)
 */
void serve_with(const char* path, void (*answer)(Exchange*)) {
    put_page(path, (Served){.answer = answer});
}

/**
 * Forget all pages and requests.
 * @return (void)
 */
void server_forget(void) {
    pthread_mutex_lock(&server.mu);
    map_free(&server.pages);
    map_free(&server.asked);
    server.pages = server.asked = (Map){0};
    pthread_mutex_unlock(&server.mu);
}

/**
 * Append a line of the head and set the body of an answer.
 * @param x (Exchange*)
 * @param type (const char*)
 * @param fmt (const char*)
 * @return (void)
 */
void answer_text(Exchange* x, const char* type, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char* t = xmalloc((size_t)n + 1);
    va_start(ap, fmt);
    vsnprintf(t, (size_t)n + 1, fmt, ap);
    va_end(ap);
    buf_printf(&x->head, "Content-Type: %s\r\n", type);
    buf_puts(&x->out, str_c(t));
    free(t);
}

/**
 * Return the decoded value of a parameter of the query, "" when absent; the last eight stay valid.
 * @param x (const Exchange*)
 * @param name (const char*)
 * @return (const char*)
 */
const char* param(const Exchange* x, const char* name) {
    static _Thread_local Buf out[8];
    static _Thread_local int turn;
    Buf* b = &out[turn++ & 7];
    b->n   = 0;
    for (Str q = x->query; q.n;) {
        ptrdiff_t amp = str_find_ch(q, '&');
        Str part      = str_sub(q, 0, amp < 0 ? q.n : (size_t)amp);
        ptrdiff_t eq  = str_find_ch(part, '=');
        q             = str_sub(q, part.n + 1, q.n);
        if (eq < 0 || !str_eq(str_sub(part, 0, (size_t)eq), str_c(name)))
            continue;
        url_percent_decode(str_sub(part, (size_t)eq + 1, part.n), b);
        break;
    }
    buf_putc(b, 0);
    return b->p;
}

/**
 * Return a number from the query, or another when it is absent.
 * @param x (const Exchange*)
 * @param name (const char*)
 * @param fallback (int)
 * @return (int)
 */
static int number_param(const Exchange* x, const char* name, int fallback) {
    const char* v = param(x, name);
    return *v ? atoi(v) : fallback;
}

/**
 * Write a request as text: its line, its headers and its body.
 * @param x (const Exchange*)
 * @param b (Buf*)
 * @return (void)
 */
static void describe(const Exchange* x, Buf* b) {
    buf_printf(b, "%s %s%s" STR_FMT " %s\nhost: %s\n", x->method, x->path, x->query.n ? "?" : "",
               STR_ARG(x->query), x->h2 ? "HTTP/2" : "HTTP/1.1", x->host);
    for (size_t i = 0; i < x->in.n; i++) {
        Str name = x->in.p[i].name;
        for (size_t k = 0; k < name.n; k++)
            buf_putc(b, (char)ch_lower(name.p[k]));
        buf_printf(b, ": " STR_FMT "\n", STR_ARG(x->in.p[i].value));
    }
    buf_putc(b, '\n');
    buf_puts(b, buf_str(&x->body));
}

/**
 * Answer /r as its query asks.
 * @param x (Exchange*)
 * @return (void)
 */
static void answer_scripted(Exchange* x) {
    x->status  = number_param(x, "status", 200);
    x->delay   = number_param(x, "delay", 0);
    x->slow    = number_param(x, "slow", 0);
    x->cut     = number_param(x, "cut", -1);
    x->claim   = number_param(x, "claim", -1);
    x->hang    = number_param(x, "hang", 0) != 0;
    x->chunked = number_param(x, "chunked", 0) != 0;
    snprintf(x->etag, sizeof x->etag, "%s", param(x, "etag"));
    for (int i = number_param(x, "repeat", 1); i > 0; i--)
        buf_puts(&x->out, str_c(param(x, "body")));
    bool typed = false;
    for (Str q = x->query; q.n;) {
        ptrdiff_t amp = str_find_ch(q, '&');
        Str part      = str_sub(q, 0, amp < 0 ? q.n : (size_t)amp);
        q             = str_sub(q, part.n + 1, q.n);
        if (!str_starts(part, S("h=")))
            continue;
        Buf line = {0};
        url_percent_decode(str_sub(part, 2, part.n), &line);
        typed |= line.n > 13 && str_ieq(str_sub(buf_str(&line), 0, 13), S("content-type:"));
        buf_puts(&line, S("\r\n"));
        buf_puts(&x->head, buf_str(&line));
        buf_free(&line);
    }
    if (!typed)
        buf_puts(&x->head, S("Content-Type: text/html; charset=utf-8\r\n"));
}

/**
 * Answer with a page that a case has put at the path; false when there is none.
 * @param x (Exchange*)
 * @return (bool)
 */
static bool answer_page(Exchange* x) {
    pthread_mutex_lock(&server.mu);
    Served* s = map_get(&server.pages, str_c(x->path));
    pthread_mutex_unlock(&server.mu);
    if (!s)
        return false;
    if (s->answer) {
        s->answer(x);
        return true;
    }
    buf_puts(&x->head, S("Content-Type: "));
    for (const char* t = s->type; *t; t++)
        if (*t == '\n')
            buf_puts(&x->head, S("\r\n"));
        else
            buf_putc(&x->head, *t);
    buf_puts(&x->head, S("\r\n"));
    buf_put(&x->out, s->body, s->n);
    return true;
}

/**
 * Remember a request.
 * @param x (const Exchange*)
 * @return (void)
 */
static void note(const Exchange* x) {
    pthread_mutex_lock(&server.mu);
    Asked* a = map_get(&server.asked, str_c(x->path));
    if (!a) {
        a = xcalloc(1, sizeof *a);
        map_set(&server.asked, str_c(x->path), a);
    }
    a->n++;
    a->last.n = 0;
    describe(x, &a->last);
    pthread_mutex_unlock(&server.mu);
}

/**
 * Fill in the reply to a request.
 * @param x (Exchange*)
 * @return (void)
 */
void exchange_answer(Exchange* x) {
    x->status = 200;
    x->cut = x->claim = -1;
    note(x);
    if (!strcmp(x->path, "/r"))
        answer_scripted(x);
    else if (!strcmp(x->path, "/echo")) {
        buf_puts(&x->head, S("Content-Type: text/plain; charset=utf-8\r\n"
                             "Access-Control-Allow-Origin: *\r\nCache-Control: no-store\r\n"));
        describe(x, &x->out);
    } else if (!answer_page(x)) {
        x->status = 404;
        answer_text(x, "text/plain", "nothing at %s", x->path);
    }
    if (*x->etag) {
        buf_printf(&x->head, "ETag: \"%s\"\r\n", x->etag);
        Str have = headers_get(&x->in, S("if-none-match"));
        if (have.n > 2 && str_eq(str_sub(have, 1, have.n - 1), str_c(x->etag))) {
            x->status = 304;
            x->out.n  = 0;
        }
    }
}

/**
 * Take the path and the query of a request.
 * @param x (Exchange*)
 * @param target (Str)
 * @return (void)
 */
void exchange_target(Exchange* x, Str target) {
    ptrdiff_t q = str_find_ch(target, '?');
    Str path    = q < 0 ? target : str_sub(target, 0, (size_t)q);
    snprintf(x->path, sizeof x->path, STR_FMT, STR_ARG(path));
    free((char*)x->query.p);
    x->query = q < 0 ? (Str){0} : str_own(str_sub(target, (size_t)q + 1, target.n));
}

/**
 * Free what an exchange holds.
 * @param x (Exchange*)
 * @return (void)
 */
void exchange_free(Exchange* x) {
    free((char*)x->query.p);
    headers_free(&x->in);
    buf_free(&x->body);
    buf_free(&x->head);
    buf_free(&x->out);
}

/**
 * Read one request.
 * @param l (Line*)
 * @param carry (Buf*) what was read beyond the request before
 * @param x (Exchange*)
 * @return (bool) false at the end or for something that is no request
 */
static bool read_request(Line* l, Buf* carry, Exchange* x) {
    char chunk[16384];
    ptrdiff_t e;
    while ((e = str_find(buf_str(carry), S("\r\n\r\n"))) < 0) {
        ptrdiff_t n = line_read(l, chunk, sizeof chunk);
        if (n <= 0 || carry->n > MAX_HEAD_BYTES)
            return false;
        if (!carry->n && chunk[0] == 0x16) {
            line_write(l, S("HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n"));
            return false;
        }
        buf_put(carry, chunk, (size_t)n);
    }
    Str head = str_sub(buf_str(carry), 0, (size_t)e + 4);
    char target[8192];
    ptrdiff_t eol = str_find(head, S("\r\n"));
    char* first   = str_dupz(str_sub(head, 0, (size_t)eol));
    bool ok       = sscanf(first, "%15s %8191s HTTP/1.", x->method, target) == 2;
    free(first);
    if (!ok)
        return false;
    exchange_target(x, str_c(target));
    Buf as_reply = {0};
    size_t scan  = 0;
    H1Head h     = {0};
    buf_puts(&as_reply, S("HTTP/1.1 200 OK"));
    buf_puts(&as_reply, str_sub(head, (size_t)eol, head.n));
    h1_parse_head(buf_str(&as_reply), &scan, &h);
    for (size_t i = 0; i < h.h.n; i++)
        if (str_ieq(h.h.p[i].name, S("host")))
            snprintf(x->host, sizeof x->host, STR_FMT, STR_ARG(h.h.p[i].value));
        else
            headers_add(&x->in, h.h.p[i].name, h.h.p[i].value);
    size_t want = (size_t)MAX(h1_content_length(&h.h), 0), at = (size_t)e + 4;
    h1_head_free(&h);
    buf_free(&as_reply);
    while (carry->n < at + want) {
        ptrdiff_t n = line_read(l, chunk, sizeof chunk);
        if (n <= 0)
            return false;
        buf_put(carry, chunk, (size_t)n);
    }
    buf_put(&x->body, carry->p + at, want);
    memmove(carry->p, carry->p + at + want, carry->n - at - want);
    carry->n -= at + want;
    return true;
}

/**
 * Send a piece of a body, as a chunk when the answer comes in chunks.
 * @param l (Line*)
 * @param x (const Exchange*)
 * @param piece (Str)
 * @return (bool)
 */
static bool send_piece(Line* l, const Exchange* x, Str piece) {
    if (!x->chunked)
        return line_write(l, piece);
    Buf b = {0};
    buf_printf(&b, "%zx\r\n", piece.n);
    buf_puts(&b, piece);
    buf_puts(&b, S("\r\n"));
    bool ok = line_write(l, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Send an answer.
 * @param l (Line*)
 * @param x (const Exchange*)
 * @return (bool) whether the connection can go on
 */
static bool send_reply(Line* l, const Exchange* x) {
    bool bare = !strcmp(x->method, "HEAD") || x->status == 204 || x->status == 304;
    Buf head  = {0};
    buf_printf(&head, "HTTP/1.1 %d Fine\r\n", x->status);
    buf_puts(&head, buf_str(&x->head));
    if (x->chunked)
        buf_puts(&head, S("Transfer-Encoding: chunked\r\n"));
    else if (x->claim >= 0 || !bare)
        buf_printf(&head, "Content-Length: %lld\r\n",
                   (long long)(x->claim >= 0 ? x->claim : (i64)x->out.n + x->hang));
    buf_puts(&head, S("\r\n"));
    bool ok = line_write(l, buf_str(&head));
    buf_free(&head);
    if (bare)
        return ok;
    Str body = buf_str(&x->out);
    if (x->cut >= 0)
        body = str_sub(body, 0, (size_t)x->cut);
    while (ok && body.n) {
        size_t n = x->slow ? MIN(body.n, 256) : MIN(body.n, 65536);
        ok       = send_piece(l, x, str_sub(body, 0, n));
        body     = str_sub(body, n, body.n);
        if (x->slow && body.n)
            host_sleep(x->slow);
    }
    if (ok && x->chunked && x->cut < 0 && !x->hang)
        ok = line_write(l, S("0\r\n\r\n"));
    while (ok && x->hang)
        ok = line_quiet(l, 50) && !atomic_load(&server.off);
    return ok && x->cut < 0 && (x->claim < 0 || x->claim == (i64)x->out.n);
}

/**
 * Serve requests on a connection until it ends.
 * @param l (Line*)
 * @return (void)
 */
static void serve_h1(Line* l) {
    Buf carry = {0};
    for (bool on = true; on;) {
        Exchange x = {.tls = l->ssl != NULL};
        on         = read_request(l, &carry, &x);
        if (on && !strncmp(x.path, "/ws/", 4)) {
            note(&x);
            serve_socket(l, &x);
            on = false;
        } else if (on) {
            exchange_answer(&x);
            host_sleep(x.delay);
            on = send_reply(l, &x);
        }
        exchange_free(&x);
    }
    buf_free(&carry);
}

/**
 * Note an open connection, or that it is gone.
 * @param fd (int)
 * @param open (bool)
 * @return (void)
 */
static void list_line(int fd, bool open) {
    pthread_mutex_lock(&server.mu);
    int i = 0;
    while (i < server.nlines && server.lines[i] != fd)
        i++;
    if (open && i < (int)ARRAY_LEN(server.lines))
        server.lines[server.nlines++] = fd;
    else if (!open && i < server.nlines)
        server.lines[i] = server.lines[--server.nlines];
    pthread_mutex_unlock(&server.mu);
}

/**
 * Serve one connection on its own thread.
 * @param arg (void*) the Line, freed here
 * @return (void*)
 */
static void* line_main(void* arg) {
    Line* l      = arg;
    SSL_CTX* tls = tls_for(l->port);
    bool ok      = true;
    if (tls) {
        l->ssl = SSL_new(tls);
        SSL_set_fd(l->ssl, l->fd);
        ok = SSL_accept(l->ssl) == 1;
    }
    const u8* chosen;
    unsigned n = 0;
    if (ok && l->ssl)
        SSL_get0_alpn_selected(l->ssl, &chosen, &n);
    if (ok && l->port == PORT_NOISE)
        line_write(l, S("220 mail.example ready\r\n\0\1\2\3"));
    else if (ok && n)
        serve_h2(l);
    else if (ok)
        serve_h1(l);
    if (l->ssl && ok)
        SSL_shutdown(l->ssl);
    SSL_free(l->ssl);
    ERR_clear_error();
    shutdown(l->fd, SHUT_WR);
    l->ssl = NULL;
    for (int i = 0; i < 20 && !line_quiet(l, 10); i++) {
        char junk[4096];
        if (recv(l->fd, junk, sizeof junk, 0) <= 0)
            break;
    }
    list_line(l->fd, false);
    close(l->fd);
    free(l);
    return NULL;
}

static atomic_int came;

/**
 * Return how many connections have come so far.
 * @return (int)
 */
int server_lines(void) { return atomic_load(&came); }

/**
 * Take the connections of one port.
 * @param arg (void*) its PortKind
 * @return (void*)
 */
static void* port_main(void* arg) {
    PortKind port = (PortKind)(intptr_t)arg;
    for (int fd; (fd = accept(server.fd[port], NULL, NULL)) >= 0;) {
        atomic_fetch_add(&came, 1);
        if (atomic_load(&server.off)) {
            close(fd);
            continue;
        }
        Line* l = xcalloc(1, sizeof *l);
        *l      = (Line){.fd = fd, .port = port};
        pthread_t t;
        list_line(fd, true);
        if (pthread_create(&t, NULL, line_main, l) == 0)
            pthread_detach(t);
    }
    return NULL;
}

/**
 * Listen on a free port of the loopback address.
 * @param kind (PortKind)
 * @return (bool)
 */
static bool open_port(PortKind kind) {
    struct sockaddr_in v4  = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    struct sockaddr_in6 v6 = {.sin6_family = AF_INET6, .sin6_addr = in6addr_loopback};
    bool six               = kind == PORT_HTTP6;
    struct sockaddr* a     = six ? (struct sockaddr*)&v6 : (struct sockaddr*)&v4;
    socklen_t n            = six ? sizeof v6 : sizeof v4;
    int fd                 = socket(six ? AF_INET6 : AF_INET, SOCK_STREAM, 0);
    if (fd < 0 || bind(fd, a, n) || listen(fd, 64) || getsockname(fd, a, &n))
        return false;
    server.fd[kind]   = fd;
    server.port[kind] = ntohs(six ? v6.sin6_port : v4.sin_port);
    pthread_t t;
    if (kind == PORT_CLOSED)
        close(fd);
    else if (pthread_create(&t, NULL, port_main, (void*)(intptr_t)kind) == 0)
        pthread_detach(t);
    return true;
}

/**
 * Start listening. A machine without IPv6 goes without that port.
 * @param ca_file (const char*) gets the certificate that vouches for the good ones
 * @return (bool)
 */
bool server_start(const char* ca_file) {
    if (!tls_make(ca_file))
        return false;
    for (int i = 0; i < PORT__N; i++)
        if (!open_port((PortKind)i) && i != PORT_HTTP6)
            return false;
    return true;
}

/**
 * Go offline: turn new connections away and end the open ones; or come back.
 * @param off (bool)
 * @return (void)
 */
void server_offline(bool off) {
    atomic_store(&server.off, off);
    if (!off)
        return;
    pthread_mutex_lock(&server.mu);
    for (int i = 0; i < server.nlines; i++)
        shutdown(server.lines[i], SHUT_RDWR);
    pthread_mutex_unlock(&server.mu);
}

/**
 * Return how often a path was asked for since the case began.
 * @param path (const char*)
 * @return (int)
 */
int hits(const char* path) {
    pthread_mutex_lock(&server.mu);
    Asked* a = map_get(&server.asked, str_c(path));
    int n    = a ? a->n : 0;
    pthread_mutex_unlock(&server.mu);
    return n;
}

/**
 * Return the last request for a path as text, or "".
 * @param path (const char*)
 * @return (const char*) lives until the case ends
 */
const char* asked(const char* path) {
    pthread_mutex_lock(&server.mu);
    Asked* a  = map_get(&server.asked, str_c(path));
    char* got = str_dupz(a ? buf_str(&a->last) : S(""));
    pthread_mutex_unlock(&server.mu);
    const char* kept = text("%s", got);
    free(got);
    return kept;
}

/**
 * Fill in the addresses that a text names as ~x~, see kit.h.
 * @param from (const char*)
 * @param out (Buf*)
 * @param dir (const char*) for ~dir~
 * @return (void)
 */
void server_fill(const char* from, Buf* out, const char* dir) {
    static const struct {
        const char *name, *start;
        PortKind port;
    } marks[] = {{"~h~", "http://localhost:", PORT_HTTP},
                 {"~a~", "http://a.localhost:", PORT_HTTP},
                 {"~b~", "http://b.localhost:", PORT_HTTP},
                 {"~s~", "https://localhost:", PORT_HTTPS},
                 {"~sa~", "https://a.localhost:", PORT_HTTPS},
                 {"~sb~", "https://b.localhost:", PORT_HTTPS},
                 {"~6~", "http://[::1]:", PORT_HTTP6},
                 {"~ws~", "ws://localhost:", PORT_HTTP},
                 {"~wss~", "wss://localhost:", PORT_HTTPS},
                 {"~expired~", "https://localhost:", PORT_EXPIRED},
                 {"~self~", "https://localhost:", PORT_SELF},
                 {"~wrong~", "https://localhost:", PORT_WRONG},
                 {"~old~", "https://localhost:", PORT_OLD},
                 {"~noise~", "http://localhost:", PORT_NOISE},
                 {"~closed~", "http://localhost:", PORT_CLOSED},
                 {"~port~", "", PORT_HTTP}};

    while (*from) {
        size_t i = 0;
        while (*from == '~' && i < ARRAY_LEN(marks) &&
               strncmp(from, marks[i].name, strlen(marks[i].name)))
            i++;
        if (*from == '~' && i < ARRAY_LEN(marks)) {
            buf_printf(out, "%s%d", marks[i].start, server.port[marks[i].port]);
            from += strlen(marks[i].name);
        } else if (!strncmp(from, "~dir~", 5)) {
            buf_puts(out, str_c(dir));
            from += 5;
        } else
            buf_putc(out, *from++);
    }
    buf_putc(out, 0);
}
