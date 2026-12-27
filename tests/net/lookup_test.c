#include "http_server.h"
#include <netdb.h>
#include <netinet/in.h>

enum { HOSTS = 24, SILENCE_MS = 400 };

static atomic_int asked, taken, waiting, most;
static struct sockaddr_in here = {.sin_family = AF_INET};

struct HttpsRr {
    int unused;
};

/**
 * Find every name on this machine, in the place of the function of the system.
 * @param host (const char*)
 * @param service (const char*)
 * @param hints (const struct addrinfo*)
 * @param res (struct addrinfo**)
 * @return (int)
 */
int getaddrinfo(const char* host, const char* service, const struct addrinfo* hints,
                struct addrinfo** res) {
    here.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    *res                 = xcalloc(1, sizeof **res);
    (*res)->ai_family    = AF_INET;
    (*res)->ai_addr      = (struct sockaddr*)&here;
    (*res)->ai_addrlen   = sizeof here;
    return 0;
}

/**
 * Free what getaddrinfo made.
 * @param res (struct addrinfo*)
 * @return (void)
 */
void freeaddrinfo(struct addrinfo* res) { free(res); }

/**
 * Count a question.
 * @param host (const char*)
 * @return (HttpsRr*)
 */
HttpsRr* https_rr_ask(const char* host) {
    atomic_fetch_add(&asked, 1);
    return xcalloc(1, sizeof(HttpsRr));
}

/**
 * Wait in vain, and note how many do so at the same time.
 * @param q (HttpsRr*)
 * @param wait_ms (int)
 * @param got (HttpsRrFn)
 * @param ud (void*)
 * @return (void)
 */
void https_rr_take(HttpsRr* q, int wait_ms, HttpsRrFn got, void* ud) {
    if (!q)
        return;
    if (got) {
        int k = atomic_fetch_add(&waiting, 1) + 1, old = atomic_load(&most);
        while (k > old && !atomic_compare_exchange_weak(&most, &old, k)) {
        }
        os_sleep(SILENCE_MS);
        atomic_fetch_sub(&waiting, 1);
    }
    free(q);
    atomic_fetch_add(&taken, 1);
}

/**
 * Load something from many hosts, and leave while questions are open.
 * @return (int)
 */
int main(void) {
    Srv s;
    srv_start(&s, serve_http, NULL);
    Net* n       = net_new(&(NetConfig){0});
    Res r[HOSTS] = {0};
    for (int i = 0; i < HOSTS; i++)
        res_start(n,
                  (NetFetch){.url  = U("http://h%d.example.com:%d/resp?body=ok", i, s.port),
                             .mode = MODE_NAVIGATE,
                             .dest = S("document")},
                  &r[i]);
    for (int i = 0; i < HOSTS; i++) {
        CHECK(res_spin(n, &r[i].done, 15000));
        CHECK_STR(buf_str(&r[i].body), S("ok"));
        res_free(&r[i]);
    }
    CHECK(atomic_load(&asked) == HOSTS);
    CHECK(atomic_load(&most) <= 2);
    CHECK(atomic_load(&taken) < HOSTS);
    net_free(n);
    for (int i = 0; i < 100 && atomic_load(&taken) < HOSTS; i++)
        os_sleep(20);
    CHECK(atomic_load(&taken) == HOSTS);
    srv_stop(&s);
    SRV_CHECKS();
    TEST_DONE();
}
