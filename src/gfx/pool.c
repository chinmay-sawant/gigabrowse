#include "internal.h"
#include "os.h"

enum { MAX_THREADS = 8, IDLE_MS = 5000 };

static struct {
    pthread_mutex_t lock;
    pthread_cond_t wake, done;
    ParFn fn;
    void* ctx;
    int n, next, open;
    int threads;
    bool busy;
} pool = {.lock = PTHREAD_MUTEX_INITIALIZER,
          .wake = PTHREAD_COND_INITIALIZER,
          .done = PTHREAD_COND_INITIALIZER};

/**
 * Do parts of the job until none is left to start; the lock is held, except while they run.
 * @return (void)
 */
static void do_parts(void) {
    while (pool.next < pool.n) {
        const int i   = pool.next++;
        const ParFn f = pool.fn;
        void* ctx     = pool.ctx;
        pthread_mutex_unlock(&pool.lock);
        f(ctx, i);
        pthread_mutex_lock(&pool.lock);
        if (!--pool.open)
            pthread_cond_signal(&pool.done);
    }
}

/**
 * Thread: help with jobs until none has come for IDLE_MS.
 * @param arg (void*) unused
 * @return (void*)
 */
static void* helper(void* arg) {
    os_thread_urgent();
    pthread_mutex_lock(&pool.lock);
    for (f64 end = now_ms() + IDLE_MS; pool.next < pool.n || now_ms() < end;) {
        if (pool.next < pool.n) {
            do_parts();
            end = now_ms() + IDLE_MS;
        }
        os_cond_wait(&pool.wake, &pool.lock, end - now_ms());
    }
    pool.threads--;
    pthread_mutex_unlock(&pool.lock);
    return arg;
}

/**
 * Forget the threads in a forked child: only the parent has them.
 * @return (void)
 */
static void reset(void) {
    pthread_mutex_init(&pool.lock, NULL);
    pthread_cond_init(&pool.wake, NULL);
    pthread_cond_init(&pool.done, NULL);
    pool.n = pool.next = pool.threads = 0;
    pool.busy                         = false;
}

/**
 * Make sure that forked children get a pool of their own.
 * @return (void)
 */
static void set_up(void) { os_forked(reset); }

/**
 * Return how many threads can run at full speed, the calling one included.
 * @return (int)
 */
int par_width(void) {
    static _Atomic int width;
    if (width)
        return width;
    width = CLAMP(os_fast_cpus(), 1, MAX_THREADS);
    return width;
}

/**
 * Start helpers until there are as many as wanted; the lock is held.
 * @param want (int)
 * @return (void)
 */
static void start_helpers(int want) {
    while (pool.threads < want && os_thread(helper, NULL, 1 << 20))
        pool.threads++;
}

/**
 * Call f(ctx, i) for all i below n, on several threads at once, and wait for the last. Parts that
 * call it again, and other threads meanwhile, do all of theirs alone.
 * @param n (int)
 * @param f (ParFn)
 * @param ctx (void*)
 * @return (void)
 */
void par_run(int n, ParFn f, void* ctx) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    const int help             = MIN(n, par_width()) - 1;
    bool mine                  = false;
    if (help > 0) {
        pthread_once(&once, set_up);
        pthread_mutex_lock(&pool.lock);
        mine = !pool.busy;
        if (!mine)
            pthread_mutex_unlock(&pool.lock);
    }
    if (!mine) {
        for (int i = 0; i < n; i++)
            f(ctx, i);
        return;
    }
    pool.busy = true;
    pool.fn   = f;
    pool.ctx  = ctx;
    pool.next = 0;
    pool.n = pool.open = n;
    start_helpers(help);
    for (int i = 0; i < help; i++)
        pthread_cond_signal(&pool.wake);
    do_parts();
    while (pool.open)
        pthread_cond_wait(&pool.done, &pool.lock);
    pool.busy = false;
    pthread_mutex_unlock(&pool.lock);
}
