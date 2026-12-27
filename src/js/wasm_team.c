#include "wasm_jit.h"
#include "os.h"
#include <pthread.h>
#include <stdatomic.h>

#define THREAD_SHARE 16384u
#define MAX_THREADS 8
#define BATCH 8u

static _Atomic long g_cores;

/**
 * Count the cores: a confined process cannot ask any more when a module comes.
 * @return (void)
 */
void wasm_team_prepare(void) {
    if (!atomic_load(&g_cores))
        atomic_store(&g_cores, os_cpus());
}

struct WTeam {
    WDec* d;
    const Str* bodies;
    WNative* native;
    u32 n;
    _Atomic u32 next, bad;
    _Atomic u32 ready;
    _Atomic bool dropped;
    pthread_mutex_t lock;
    pthread_cond_t more;
    size_t err_at;
    char err[256];
    pthread_t ids[MAX_THREADS];
    u32 started;
};
typedef struct WTeam WTeam;

/**
 * Validate a body, and keep the message when it is not valid and no body before it is.
 * @param t (WTeam*)
 * @param own (WDec*) the decoder of this thread
 * @param i (u32)
 * @return (bool)
 */
static bool validate_body(WTeam* t, WDec* own, u32 i) {
    WModule* m = own->m;
    own->p     = (const u8*)t->bodies[i].p;
    own->end   = own->p + t->bodies[i].n;
    if (!setjmp(own->out)) {
        wasm_compile_body(own, m->funcs[m->ifuncs + i], &m->codes[i]);
        return true;
    }
    pthread_mutex_lock(&t->lock);
    if (i < atomic_load(&t->bad)) {
        atomic_store(&t->bad, i);
        t->err_at = own->err_at;
        memcpy(t->err, own->err, sizeof own->err);
    }
    pthread_mutex_unlock(&t->lock);
    return false;
}

/**
 * Sleep until bodies up to number n have arrived, or the module was given up.
 * @param t (WTeam*)
 * @param n (u32)
 * @return (void)
 */
static void await_bodies(WTeam* t, u32 n) {
    if (atomic_load(&t->ready) >= n)
        return;
    pthread_mutex_lock(&t->lock);
    while (atomic_load(&t->ready) < n)
        pthread_cond_wait(&t->more, &t->lock);
    pthread_mutex_unlock(&t->lock);
}

/**
 * Take bodies until none is left. Runs on several threads.
 * @param ud (void*) the team
 * @return (void*)
 */
static void* work(void* ud) {
    WTeam* t        = ud;
    WDec* own       = xcalloc(1, sizeof *own);
    WJit* j         = t->native ? xcalloc(1, sizeof *j) : NULL;
    own->m          = t->d->m;
    own->base       = t->d->base;
    own->declared   = t->d->declared;
    own->data_count = t->d->data_count;
    own->has_dcount = t->d->has_dcount;
    for (;;) {
        u32 from = atomic_fetch_add(&t->next, BATCH), to = MIN(from + BATCH, t->n);
        if (from >= t->n)
            break;
        await_bodies(t, to);
        if (from > atomic_load(&t->bad) || atomic_load(&t->dropped))
            break;
        for (u32 i = from; i < to; i++)
            if (validate_body(t, own, i) && j)
                wasm_native_function(j, t->native, own->m, i);
    }
    if (j)
        wjit_free(j);
    free(j);
    wasm_fn_free(own->fn);
    free(own);
    return NULL;
}

/**
 * Start as many threads as pay.
 * @param d (WDec*)
 * @param bodies (const Str*) which may still be filled in
 * @param n (u32)
 * @param bytes (size_t) of all of them
 * @return (void)
 */
void wasm_team_start(WDec* d, const Str* bodies, u32 n, size_t bytes) {
    WTeam* t = xcalloc(1, sizeof *t);
    *t       = (WTeam){.d = d, .bodies = bodies, .n = n, .native = wasm_native_new(d->m)};
    atomic_store(&t->bad, UINT32_MAX);
    pthread_mutex_init(&t->lock, NULL);
    pthread_cond_init(&t->more, NULL);
    d->team    = t;
    long cores = atomic_load(&g_cores);
    u32 others = (u32)MIN(bytes / THREAD_SHARE, (size_t)CLAMP(cores - 2, 0, MAX_THREADS - 1));
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 1u << 20);
    while (t->started < others && !pthread_create(&t->ids[t->started], &attr, work, t))
        t->started++;
    pthread_attr_destroy(&attr);
}

/**
 * So many bodies have arrived.
 * @param t (WTeam*)
 * @param ready (u32)
 * @return (void)
 */
void wasm_team_ready(WTeam* t, u32 ready) {
    if (ready % BATCH && ready < t->n)
        return;
    pthread_mutex_lock(&t->lock);
    atomic_store(&t->ready, ready);
    pthread_cond_broadcast(&t->more);
    pthread_mutex_unlock(&t->lock);
}

/**
 * Wait for the threads and free the team.
 * @param t (WTeam*)
 * @return (void)
 */
static void disband(WTeam* t) {
    t->d->team = NULL;
    while (t->started)
        pthread_join(t->ids[--t->started], NULL);
    pthread_cond_destroy(&t->more);
    pthread_mutex_destroy(&t->lock);
    free(t);
}

/**
 * Work along until all bodies are compiled. The first one that is not valid leaves through d.
 * @param d (WDec*)
 * @return (void)
 */
void wasm_team_finish(WDec* d) {
    WTeam* t = d->team;
    work(t);
    while (t->started)
        pthread_join(t->ids[--t->started], NULL);
    WNative* native = t->native;
    u32 bad         = atomic_load(&t->bad);
    if (bad != UINT32_MAX) {
        d->body   = d->m->ifuncs + bad;
        d->err_at = t->err_at;
        memcpy(d->err, t->err, sizeof d->err);
    }
    disband(t);
    if (bad == UINT32_MAX) {
        if (native)
            wasm_native_install(d->m, native);
        return;
    }
    if (native)
        wasm_native_drop(native);
    d->in_body = true;
    longjmp(d->out, 1);
}

/**
 * Give up a module whose bodies did not all arrive.
 * @param d (WDec*)
 * @return (void)
 */
void wasm_team_drop(WDec* d) {
    WTeam* t = d->team;
    if (!t)
        return;
    WNative* native = t->native;
    pthread_mutex_lock(&t->lock);
    atomic_store(&t->dropped, true);
    atomic_store(&t->ready, t->n);
    pthread_cond_broadcast(&t->more);
    pthread_mutex_unlock(&t->lock);
    disband(t);
    if (native)
        wasm_native_drop(native);
}
