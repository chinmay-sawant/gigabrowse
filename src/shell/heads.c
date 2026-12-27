#include "heads.h"
#include "dev.h"
#include "os.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>

enum { OUT_MAX = 256 << 20, LOOK_MS = 100, SPARE_MS = 15000 };

typedef struct Head {
    const HeadsWish* w;
    int number;
    Buf out;
    f64 took;
    int code;
    bool done;
} Head;

static struct {
    pthread_mutex_t lock;
    pthread_cond_t news;
    Head* p;
    int n, next;
} g_heads = {.lock = PTHREAD_MUTEX_INITIALIZER, .news = PTHREAD_COND_INITIALIZER};

/**
 * Put the number of an address into the name of a file: "page.png" becomes "page-2.png".
 * @param name (const char*) an option as it was given, "--screenshot=page.png"
 * @param number (int)
 * @return (char*) to be freed
 */
static char* numbered(const char* name, int number) {
    const char *slash = strrchr(name, '/'), *dot = strrchr(slash ? slash : name, '.');
    const size_t n = dot ? (size_t)(dot - name) : strlen(name);
    Buf b          = {0};
    buf_printf(&b, "%.*s-%d%s", (int)n, name, number, name + n);
    buf_putc(&b, 0);
    return b.p;
}

typedef struct Watch {
    OsChild* c;
    f64 until;
    bool over, cut;
    pthread_mutex_t lock;
} Watch;

/**
 * Thread: end a process that is still there long after its time.
 * @param ud (void*) Watch
 * @return (void*)
 */
static void* watch(void* ud) {
    Watch* w = ud;
    for (bool over = false; !over;) {
        os_sleep(LOOK_MS);
        pthread_mutex_lock(&w->lock);
        over = w->over;
        if (!over && now_ms() > w->until) {
            os_child_kill(w->c);
            w->cut = over = true;
        }
        pthread_mutex_unlock(&w->lock);
    }
    return NULL;
}

/**
 * Load one address in a process of its own and keep what it prints.
 * @param h (Head*)
 * @return (void)
 */
static void run_one(Head* h) {
    const HeadsWish* w    = h->w;
    VEC(const char*) argv = {0};
    VEC(char*) made       = {0};
    const f64 from        = now_ms();
    vec_push(&argv, w->program);
    for (int i = 0; i < w->noptions; i++)
        vec_push(&argv, w->options[i]);
    for (int i = 0; i < w->nfiles; i++) {
        vec_push(&made, numbered(w->files[i], h->number));
        vec_push(&argv, vec_last(&made));
    }
    char* url = str_dupz(w->urls[h->number - 1]);
    vec_push(&argv, "--");
    vec_push(&argv, url);
    vec_push(&argv, NULL);
    OsChild c;
    h->code = 1;
    if (os_spawn(argv.p, true, &c)) {
        Watch by = {
            .c = &c, .until = now_ms() + w->each_ms + SPARE_MS, .lock = PTHREAD_MUTEX_INITIALIZER};
        pthread_t t;
        const bool watched = !pthread_create(&t, NULL, watch, &by);
        char b[65536];
        for (ptrdiff_t n; (n = os_read(c.out, b, sizeof b)) > 0;)
            if (h->out.n < OUT_MAX)
                buf_put(&h->out, b, (size_t)n);
        pthread_mutex_lock(&by.lock);
        by.over = true;
        pthread_mutex_unlock(&by.lock);
        if (watched)
            pthread_join(t, NULL);
        while (!os_child_done(&c, 1000, &h->code))
            ;
        if (by.cut)
            fprintf(stderr, "browser: %s: it did not end in time\n", url);
        else if (h->code < 0)
            fprintf(stderr, "browser: %s: its process has crashed\n", url);
    } else {
        fprintf(stderr, "browser: %s: its process did not start\n", url);
    }
    h->took = now_ms() - from;
    for (size_t i = 0; i < made.n; i++)
        free(made.p[i]);
    vec_free(&made);
    vec_free(&argv);
    free(url);
}

/**
 * Thread: load addresses as long as there are any.
 * @param ud (void*)
 * @return (void*)
 */
static void* worker(void* ud) {
    UNUSED(ud);
    pthread_mutex_lock(&g_heads.lock);
    while (g_heads.next < g_heads.n) {
        Head* h = &g_heads.p[g_heads.next++];
        pthread_mutex_unlock(&g_heads.lock);
        run_one(h);
        pthread_mutex_lock(&g_heads.lock);
        h->done = true;
        pthread_cond_signal(&g_heads.news);
    }
    pthread_mutex_unlock(&g_heads.lock);
    return NULL;
}

/**
 * Print a line of JSON that says what became of an address.
 * @param h (const Head*)
 * @return (void)
 */
static void say_status(const Head* h) {
    Buf b = {0};
    dev_put(&b, "{'url':%s,'ok':%b,'exit':%d,'ms':%d,'bytes':%f}\n", h->w->urls[h->number - 1],
            !h->code, h->code, (int)h->took, (f64)h->out.n);
    fwrite(b.p, 1, b.n, stdout);
    buf_free(&b);
}

/**
 * Load several addresses, and print what each gives below a line with its address, in their order.
 * @param w (const HeadsWish*)
 * @return (int) the exit code: 0 when all went well, else 1
 */
int heads_run(const HeadsWish* w) {
    const int jobs = CLAMP(w->jobs, 1, MIN(w->nurls, HEADS_MAX));
    pthread_t t[HEADS_MAX];
    int started = 0, failed = 0;
    g_heads.n = w->nurls;
    g_heads.p = xcalloc((size_t)w->nurls, sizeof *g_heads.p);
    for (int i = 0; i < w->nurls; i++)
        g_heads.p[i] = (Head){.w = w, .number = i + 1};
    while (started < jobs && !pthread_create(&t[started], NULL, worker, NULL))
        started++;
    if (!started)
        worker(NULL);
    for (int i = 0; i < w->nurls; i++) {
        Head* h = &g_heads.p[i];
        pthread_mutex_lock(&g_heads.lock);
        while (!h->done)
            pthread_cond_wait(&g_heads.news, &g_heads.lock);
        pthread_mutex_unlock(&g_heads.lock);
        failed += h->code != 0;
        if (w->status)
            say_status(h);
        else
            printf("%s==> " STR_FMT " <==%s\n", i ? "\n" : "", STR_ARG(w->urls[i]),
                   h->code ? " failed" : "");
        fwrite(h->out.p, 1, h->out.n, stdout);
        fflush(stdout);
        buf_free(&h->out);
    }
    for (int i = 0; i < started; i++)
        pthread_join(t[i], NULL);
    free(g_heads.p);
    if (failed)
        fprintf(stderr, "browser: %d of %d addresses failed\n", failed, w->nurls);
    return ferror(stdout) || failed ? 1 : 0;
}

/**
 * Thread: end this process when it uses too much memory, whatever it is doing.
 * @param ud (void*) the limit in bytes
 * @return (void*)
 */
static void* weigh(void* ud) {
    const u64 most = (u64)(uintptr_t)ud;
    while (os_mem_used() <= most)
        os_sleep(LOOK_MS);
    fprintf(stderr, "browser: the page needs more than %llu MB of memory\n",
            (unsigned long long)(most >> 20));
    _Exit(HEADS_TOO_LARGE);
}

/**
 * Have this process end by itself when it needs too much memory.
 * @param mb (int)
 * @return (void)
 */
void heads_limit(int mb) {
    pthread_t t;
    if (!pthread_create(&t, NULL, weigh, (void*)((uintptr_t)mb << 20)))
        pthread_detach(t);
}
