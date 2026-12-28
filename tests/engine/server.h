#include <stdio.h>
#include "os.h"

typedef struct Route {
    const char *path, *type, *body;
    int delay, status;
    const char* headers;
    int split;
} Route;

static const Route* srv_routes;
static int srv_port, srv_fd, srv_hits;
static _Atomic bool srv_down;
static _Atomic int srv_conns;
static Str srv_binary;
static _Atomic u64 srv_poured;
static _Atomic int srv_pouring;
static _Atomic int srv_held;
static void (*srv_seen)(const char* head);

/**
 * Return the Cookie header of a request, empty when it has none; sent for the body "@cookies".
 * @param head (const char*) NUL-terminated
 * @return (Str)
 */
static Str srv_cookies(const char* head) {
    const char* c = strstr(head, "\r\nCookie: ");
    return c ? str_n(c + 10, strcspn(c + 10, "\r")) : S("");
}

/**
 * Send a body, with a pause after its first part when it is to come in two.
 * @param fd (int)
 * @param body (Str)
 * @param split (int) the size of the first part, less than 0 for a long pause after it, or 0
 * @return (void)
 */
static void srv_body(int fd, Str body, int split) {
    const size_t first = split ? MIN((size_t)abs(split), body.n) : body.n;
    os_send(fd, body.p, first);
    if (first == body.n)
        return;
    os_sleep(split < 0 ? 1000 : 60);
    os_send(fd, body.p + first, body.n - first);
}

/**
 * Send a body that ends only when nobody wants more of it.
 * @param fd (int)
 * @return (void)
 */
static void srv_endless(int fd) {
    static const char head[] = "HTTP/1.1 200 X\r\nContent-Type: text/plain\r\nCache-Control: "
                               "no-store\r\nConnection: close\r\n\r\n";
    static const char part[65536];
    srv_pouring++;
    for (ptrdiff_t n = os_send(fd, head, sizeof head - 1); n > 0; srv_poured += (u64)n)
        n = os_send(fd, part, sizeof part);
    srv_pouring--;
    os_sock_close(fd);
}

/**
 * Leave a request without an answer until the other side hangs up.
 * @param fd (int)
 * @return (void)
 */
static void srv_hold(int fd) {
    char some[512];
    srv_held++;
    while (os_recv(fd, some, sizeof some) > 0) {
    }
    srv_held--;
    os_sock_close(fd);
}

/**
 * Serve the bodies that last as long as the other side wants.
 * @param fd (int) closed when it was one
 * @param body (const char*) or NULL
 * @return (bool) it was one
 */
static bool srv_lasting(int fd, const char* body) {
    if (body && !strcmp(body, "@endless"))
        srv_endless(fd);
    else if (body && !strcmp(body, "@held"))
        srv_hold(fd);
    else
        return false;
    return true;
}

/**
 * Answer one request on the socket in arg from the route table, then close it.
 * @param arg (void*)
 * @return (void*)
 */
static void* srv_conn(void* arg) {
    int fd = (int)(intptr_t)arg;
    char buf[8192];
    size_t n = 0;
    while (n < sizeof buf - 1) {
        ptrdiff_t k = os_recv(fd, buf + n, sizeof buf - 1 - n);
        if (k <= 0)
            break;
        n += (size_t)k;
        buf[n] = 0;
        if (strstr(buf, "\r\n\r\n"))
            break;
    }
    if (srv_seen && n) {
        buf[n] = 0;
        srv_seen(buf);
    }
    char *sp = memchr(buf, ' ', n), *end = sp ? strpbrk(sp + 1, " ?") : NULL;
    const Route* r    = srv_routes;
    const Str cookies = srv_cookies(n ? buf : "");
    if (end) {
        *end = 0;
        while (r->path && strcmp(r->path, sp + 1))
            r++;
    }
    __sync_fetch_and_add(&srv_hits, 1);
    if (r->delay)
        os_sleep(r->delay);
    if (srv_lasting(fd, r->path ? r->body : NULL))
        return NULL;
    const Str body    = !r->path                       ? S("")
                        : !strcmp(r->body, "@binary")  ? srv_binary
                        : !strcmp(r->body, "@cookies") ? cookies
                                                       : str_c(r->body);
    const size_t len  = body.n;
    const char* extra = r->path && r->headers ? r->headers : "";
    char head[1024];
    int h =
        snprintf(head, sizeof head,
                 "HTTP/1.1 %d X\r\nContent-Type: %s\r\nContent-Length: %zu\r\n%s%s"
                 "Connection: close\r\n\r\n",
                 r->path ? (r->status ? r->status : 200) : 404, r->path ? r->type : "text/plain",
                 len, strstr(extra, "Cache-Control") ? "" : "Cache-Control: no-store\r\n", extra);
    os_send(fd, head, (size_t)h);
    if (len)
        srv_body(fd, body, r->split);
    os_sock_finish(fd);
    while (os_recv(fd, buf, sizeof buf) > 0) {
    }
    os_sock_close(fd);
    return NULL;
}

/**
 * Accept connections until the listening socket fails, one thread for each.
 * @param arg (void*)
 * @return (void*)
 */
static void* srv_main(void* arg) {
    UNUSED(arg);
    for (;;) {
        int c = os_accept(srv_fd);
        if (c < 0)
            return NULL;
        srv_conns++;
        if (srv_down) {
            os_sock_close(c);
            continue;
        }
        pthread_t t;
        if (pthread_create(&t, NULL, srv_conn, (void*)(intptr_t)c))
            os_sock_close(c);
        else
            pthread_detach(t);
    }
}

/**
 * Serve routes on a free local port, left in srv_port; panics when that fails.
 * @param routes (const Route*)
 * @return (void)
 */
static void srv_start(const Route* routes) {
    OsAddr a   = {.ip = {127, 0, 0, 1}};
    srv_routes = routes;
    srv_fd     = os_listen(&a);
    srv_port   = a.port;
    if (srv_fd < 0)
        panic("test server");
    pthread_t t;
    pthread_create(&t, NULL, srv_main, NULL);
    pthread_detach(t);
}
