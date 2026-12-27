#include "../../tools/bench_serve.h"
#include "../test.h"
#include <signal.h>

/**
 * Send a request to the server and return the start of the answer, empty when there is none.
 * @param target (const char*)
 * @param out (char*)
 * @param n (size_t) size of out, 1 to go away without reading
 * @return (Str)
 */
static Str ask(const char* target, char* out, size_t n) {
    struct sockaddr_in to = {.sin_family      = AF_INET,
                             .sin_port        = htons((u16)bench_server.port),
                             .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    size_t have           = 0;
    int fd                = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(connect(fd, (struct sockaddr*)&to, sizeof to) == 0);
    dprintf(fd, "GET %s HTTP/1.1\r\nHost: x\r\n\r\n", target);
    while (have + 1 < n) {
        ssize_t got = read(fd, out + have, n - 1 - have);
        if (got <= 0)
            break;
        have += (size_t)got;
    }
    close(fd);
    return str_n(out, have);
}

/**
 * Test the server.
 * @return (int)
 */
int main(void) {
    char out[64], target[64];
    BenchVisit visit;
    signal(SIGPIPE, SIG_IGN);
    bench_serve_pages(bench_pages_make);
    int n     = bench_visit();
    f64 start = now_ms();
    snprintf(target, sizeof target, "/small?&n=%d", n);
    CHECK(str_starts(ask(target, out, sizeof out), S("HTTP/1.1 200")));
    CHECK(bench_wait(n, MARK_ASKED, 5000, &visit) && visit.at[MARK_ASKED] >= start);
    CHECK(!bench_wait(n, MARK_LAID, 1, &visit));
    snprintf(target, sizeof target, "/at?p=laid&n=%d&h=7", n);
    CHECK(str_starts(ask(target, out, sizeof out), S("HTTP/1.1 404")));
    snprintf(target, sizeof target, "/at?p=painted&n=%d&late=5000", n);
    ask(target, out, sizeof out);
    CHECK(bench_wait(n, MARK_PAINTED, 5000, &visit) && strstr(visit.laid, "&h=7"));
    CHECK(visit.at[MARK_PAINTED] < visit.at[MARK_LAID] - 4000);

    static const char* const nonsense[] = {"/at?&n=-5", "/at?&n=1e300", "/at?&n=nan&late=nan",
                                           "/at?p=bench&n=inf&late=-inf", "?"};
    for (size_t i = 0; i < ARRAY_LEN(nonsense); i++)
        CHECK(str_starts(ask(nonsense[i], out, sizeof out), S("HTTP/1.1 404")));
    for (int i = 0; i < 20; i++)
        ask("/table", out, 1);
    CHECK(str_starts(ask("/bench", out, sizeof out), S("HTTP/1.1 200")));
    TEST_DONE();
}
