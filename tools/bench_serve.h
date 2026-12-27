#ifndef BENCH_SERVE_H
#define BENCH_SERVE_H
#include "bench_pages.h"
#include "os.h"
#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

typedef enum { MARK_ASKED, MARK_LAID, MARK_PAINTED, MARK_BENCH, MARK__N } BenchMark;

typedef struct BenchVisit {
    f64 at[MARK__N];
    char laid[160], bench[160];
} BenchVisit;

typedef struct BenchServer {
    BenchPages pages;
    int port, fd[2];
    pthread_mutex_t mu;
    pthread_cond_t news;
    VEC(BenchVisit) visits;
} BenchServer;

static BenchServer bench_server;

/**
 * Get the number that follows a name such as "&n=" in a query, or fallback.
 * @param query (const char*)
 * @param name (const char*)
 * @param fallback (f64)
 * @return (f64)
 */
static f64 bench_field(const char* query, const char* name, f64 fallback) {
    const char* at = strstr(query, name);
    return at ? strtod(at + strlen(name), NULL) : fallback;
}

/**
 * Note a report of a page, or that it was asked for.
 * @param target (const char*) path and query
 * @return (void)
 */
static void bench_note(const char* target) {
    static const char* const names[] = {"-", "p=laid", "p=painted", "p=bench"};
    f64 now        = now_ms() - fmax(0, fmin(bench_field(target, "&late=", 0), 1e4));
    size_t n       = (size_t)fmax(0, fmin(bench_field(target, "&n=", 0), 1e9));
    BenchMark mark = MARK_ASKED;
    if (str_starts(str_c(target), S("/at?")))
        for (int i = MARK_LAID; i < MARK__N; i++)
            if (strstr(target, names[i]))
                mark = (BenchMark)i;
    pthread_mutex_lock(&bench_server.mu);
    if (n && n < bench_server.visits.n) {
        BenchVisit* visit = &bench_server.visits.p[n];
        if (!visit->at[mark])
            visit->at[mark] = now;
        if (mark == MARK_LAID || mark == MARK_BENCH)
            snprintf(mark == MARK_LAID ? visit->laid : visit->bench, sizeof visit->laid, "%s",
                     target);
        pthread_cond_broadcast(&bench_server.news);
    }
    pthread_mutex_unlock(&bench_server.mu);
}

/**
 * Answer one request; false when the connection is gone.
 * @param fd (int)
 * @param target (const char*) path and query
 * @return (bool)
 */
static bool bench_answer(int fd, const char* target) {
    size_t path = strcspn(target, "?");
    Buf out     = {0};
    if (target[path] == '?')
        bench_note(target);
    const BenchPage* page = NULL;
    for (size_t i = 0; i < bench_server.pages.n && !page; i++)
        if (str_eq(str_c(bench_server.pages.p[i].path), str_n(target, path)))
            page = &bench_server.pages.p[i];
    buf_printf(&out, "HTTP/1.1 %s\r\nCache-Control: no-store\r\nContent-Length: %zu\r\n",
               page ? "200 OK" : "404 Not Found", page ? page->body.n : 0);
    buf_printf(&out, "Content-Type: %s\r\n\r\n", page ? page->type : "text/plain");
    if (page)
        buf_puts(&out, buf_str(&page->body));
    size_t sent = 0;
    while (sent < out.n) {
        ssize_t n = write(fd, out.p + sent, out.n - sent);
        if (n <= 0)
            break;
        sent += (size_t)n;
    }
    bool ok = sent == out.n;
    buf_free(&out);
    return ok;
}

/**
 * Thread of a connection: answer its requests until it closes.
 * @param arg (void*) the descriptor
 * @return (void*)
 */
static void* bench_connection(void* arg) {
    int fd = (int)(intptr_t)arg, on = 1;
    char in[16384];
    size_t have = 0;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    for (;;) {
        ptrdiff_t end;
        while ((end = str_find(str_n(in, have), S("\r\n\r\n"))) < 0 && have < sizeof in) {
            ssize_t n = read(fd, in + have, sizeof in - have);
            if (n <= 0)
                goto out;
            have += (size_t)n;
        }
        char target[2048];
        if (end < 0)
            break;
        in[end] = 0;
        if (sscanf(in, "%*s %2047s", target) != 1 || !bench_answer(fd, target))
            break;
        have -= (size_t)end + 4;
        memmove(in, in + end + 4, have);
    }
out:
    close(fd);
    return NULL;
}

/**
 * Start a detached thread.
 * @param run (void* (*)(void*))
 * @param arg (int)
 * @return (void)
 */
static void bench_thread(void* (*run)(void*), int arg) {
    pthread_t t;
    if (pthread_create(&t, NULL, run, (void*)(intptr_t)arg) != 0)
        panic("cannot start a thread");
    pthread_detach(t);
}

/**
 * Thread of a listening socket: give every connection a thread.
 * @param arg (void*) the descriptor
 * @return (void*)
 */
static void* bench_accept(void* arg) {
    for (;;) {
        int fd = accept((int)(intptr_t)arg, NULL, NULL);
        if (fd >= 0)
            bench_thread(bench_connection, fd);
        else if (errno != EINTR && errno != ECONNABORTED)
            return NULL;
    }
}

/**
 * Make pages and start serving them.
 * @param make (void (*)(BenchPages*))
 * @return (void)
 */
static void bench_serve_pages(void (*make)(BenchPages*)) {
    struct sockaddr_in v4  = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    struct sockaddr_in6 v6 = {.sin6_family = AF_INET6, .sin6_addr = in6addr_loopback};
    socklen_t size         = sizeof v4;
    make(&bench_server.pages);
    pthread_mutex_init(&bench_server.mu, NULL);
    pthread_cond_init(&bench_server.news, NULL);
    vec_push(&bench_server.visits, (BenchVisit){0});
    bench_server.fd[0] = socket(AF_INET, SOCK_STREAM, 0);
    bench_server.fd[1] = socket(AF_INET6, SOCK_STREAM, 0);
    if (bind(bench_server.fd[0], (struct sockaddr*)&v4, sizeof v4) != 0 ||
        getsockname(bench_server.fd[0], (struct sockaddr*)&v4, &size) != 0)
        panic("cannot listen on 127.0.0.1");
    bench_server.port = ntohs(v4.sin_port);
    v6.sin6_port      = v4.sin_port;
    if (bind(bench_server.fd[1], (struct sockaddr*)&v6, sizeof v6) != 0)
        panic("cannot listen on [::1]");
    for (int i = 0; i < 2; i++) {
        listen(bench_server.fd[i], 128);
        bench_thread(bench_accept, bench_server.fd[i]);
    }
}

/**
 * Get a number for a page that is about to be loaded.
 * @return (int)
 */
static int bench_visit(void) {
    pthread_mutex_lock(&bench_server.mu);
    vec_push(&bench_server.visits, (BenchVisit){0});
    int n = (int)bench_server.visits.n - 1;
    pthread_mutex_unlock(&bench_server.mu);
    return n;
}

/**
 * Wait for a report of page n; false when it does not come in time.
 * @param n (int)
 * @param mark (BenchMark)
 * @param timeout_ms (f64)
 * @param visit (BenchVisit*) what is known by then
 * @return (bool)
 */
static bool bench_wait(int n, BenchMark mark, f64 timeout_ms, BenchVisit* visit) {
    f64 end = now_ms() + timeout_ms;
    pthread_mutex_lock(&bench_server.mu);
    while (!bench_server.visits.p[n].at[mark]) {
        f64 left = end - now_ms();
        if (left <= 0)
            break;
        os_cond_wait(&bench_server.news, &bench_server.mu, left);
    }
    *visit = bench_server.visits.p[n];
    pthread_mutex_unlock(&bench_server.mu);
    return visit->at[mark] > 0;
}
#endif
