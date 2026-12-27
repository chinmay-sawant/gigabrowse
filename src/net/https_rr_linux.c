#include "http.h"
#ifdef __ANDROID__
#include <dlfcn.h>
#include <poll.h>
#include <unistd.h>
#else
#include <resolv.h>
#endif

enum { TYPE_HTTPS = 65, CLASS_IN = 1, MAX_ANSWER = 4096 };

struct HttpsRr {
    char* host;
    int fd;
};

#ifdef __ANDROID__
/**
 * Find a function of libandroid.so, which programs without an app around them do not link.
 * @param name (const char*)
 * @return (void*)
 */
static void* find(const char* name) {
    void* lib = dlopen("libandroid.so", RTLD_NOW);
    return lib ? dlsym(lib, name) : NULL;
}

/**
 * Ask the resolver of the system, which answers through a descriptor.
 * @param host (const char*)
 * @return (int) the descriptor, or a negative number
 */
static int ask(const char* host) {
    int (*query)(u64, const char*, int, int, u32) = find("android_res_nquery");
    return query ? query(0, host, CLASS_IN, TYPE_HTTPS, 0) : -1;
}

/**
 * Wait for the answer; the descriptor is closed.
 * @param q (HttpsRr*)
 * @param wait_ms (int)
 * @param answer (u8*) MAX_ANSWER bytes
 * @return (int) its length, or a negative number
 */
static int answer_of(HttpsRr* q, int wait_ms, u8* answer) {
    int (*result)(int, int*, u8*, size_t) = find("android_res_nresult");
    struct pollfd p                       = {q->fd, POLLIN, 0};
    int rcode;
    if (q->fd < 0)
        return -1;
    if (wait_ms && result && poll(&p, 1, wait_ms) == 1)
        return result(q->fd, &rcode, answer, MAX_ANSWER);
    close(q->fd);
    return -1;
}
#else
/**
 * Nothing happens before the wait: this resolver has no other way.
 * @param host (const char*)
 * @return (int)
 */
static int ask(const char* host) {
    UNUSED(host);
    return -1;
}

/**
 * Ask the name servers and wait for the answer, one second at most.
 * @param q (HttpsRr*)
 * @param wait_ms (int) 0 does not ask
 * @param answer (u8*) MAX_ANSWER bytes
 * @return (int) its length, or a negative number
 */
static int answer_of(HttpsRr* q, int wait_ms, u8* answer) {
    struct __res_state st = {0};
    if (!wait_ms || res_ninit(&st))
        return -1;
    st.retrans = 1;
    st.retry   = 1;
    int n      = res_nquery(&st, q->host, CLASS_IN, TYPE_HTTPS, answer, MAX_ANSWER);
    res_nclose(&st);
    return n;
}
#endif

/**
 * Ask for the HTTPS records of a host, without waiting for them.
 * @param host (const char*)
 * @return (HttpsRr*) NULL when that is not possible
 */
HttpsRr* https_rr_ask(const char* host) {
    HttpsRr* q = xmalloc(sizeof *q);
    *q         = (HttpsRr){str_dupz(str_c(host)), ask(host)};
    return q;
}

/**
 * Wait for the records, hand them over and free the question.
 * @param q (HttpsRr*) NULL is allowed
 * @param wait_ms (int) 0 only frees
 * @param got (HttpsRrFn)
 * @param ud (void*)
 * @return (void)
 */
void https_rr_take(HttpsRr* q, int wait_ms, HttpsRrFn got, void* ud) {
    if (!q)
        return;
    u8 answer[MAX_ANSWER];
    int n = answer_of(q, wait_ms, answer);
    if (n > 0)
        https_rr_message(str_n((const char*)answer, (size_t)MIN(n, MAX_ANSWER)), got, ud);
    free(q->host);
    free(q);
}
