#include "wasm.h"
#include "os.h"
#include <pthread.h>

#define FEEDS_MAX 4
#define STEP ((size_t)1 << 20)

static _Atomic int g_feeds;

struct JSWasmFeed {
    _Atomic int refs;
    pthread_mutex_t lock;
    pthread_cond_t more;
    u8* bytes;
    size_t have, usable;
    bool ended, whole, over;
};

/**
 * Start a feed with two references, of who puts bytes in and of who takes them; NULL when there are
 * too many.
 * @return (JSWasmFeed*)
 */
JSWasmFeed* wasm_feed_new(void) {
    if (atomic_fetch_add(&g_feeds, 1) >= FEEDS_MAX) {
        atomic_fetch_sub(&g_feeds, 1);
        return NULL;
    }
    void* p = os_mem_reserve(WMAX_MODULE);
    if (!p) {
        atomic_fetch_sub(&g_feeds, 1);
        return NULL;
    }
    JSWasmFeed* f = xcalloc(1, sizeof *f);
    f->bytes      = p;
    atomic_store(&f->refs, 2);
    pthread_mutex_init(&f->lock, NULL);
    pthread_cond_init(&f->more, NULL);
    return f;
}

/**
 * Drop a reference.
 * @param f (JSWasmFeed*)
 * @return (void)
 */
void wasm_feed_unref(JSWasmFeed* f) {
    if (atomic_fetch_sub(&f->refs, 1) != 1)
        return;
    if (f->bytes)
        os_mem_free(f->bytes, WMAX_MODULE);
    pthread_cond_destroy(&f->more);
    pthread_mutex_destroy(&f->lock);
    free(f);
    atomic_fetch_sub(&g_feeds, 1);
}

/**
 * Bytes have arrived.
 * @param f (JSWasmFeed*)
 * @param s (Str)
 * @return (void)
 */
void js_wasm_feed_put(JSWasmFeed* f, Str s) {
    pthread_mutex_lock(&f->lock);
    f->over = f->over || s.n > WMAX_MODULE - f->have;
    if (!f->over && f->have + s.n > f->usable) {
        size_t more = MIN((s.n / STEP + 1) * STEP, WMAX_MODULE - f->usable);
        f->over     = !os_mem_commit(f->bytes + f->usable, more);
        f->usable += more;
    }
    if (!f->over && s.n) {
        memcpy(f->bytes + f->have, s.p, s.n);
        f->have += s.n;
    }
    pthread_cond_signal(&f->more);
    pthread_mutex_unlock(&f->lock);
}

/**
 * No more bytes come; the caller's reference goes.
 * @param f (JSWasmFeed*)
 * @param whole (bool) false: the download failed and nobody waits for the module any more
 * @return (void)
 */
void js_wasm_feed_end(JSWasmFeed* f, bool whole) {
    pthread_mutex_lock(&f->lock);
    f->ended = true;
    f->whole = whole;
    pthread_cond_signal(&f->more);
    pthread_mutex_unlock(&f->lock);
    wasm_feed_unref(f);
}

/**
 * Wait until there are n bytes or no more will come.
 * @param f (JSWasmFeed*)
 * @param n (size_t)
 * @return (size_t) how many there are; more than WMAX_MODULE: too many, and the last are not kept
 */
size_t wasm_feed_wait(JSWasmFeed* f, size_t n) {
    pthread_mutex_lock(&f->lock);
    while (f->have < n && !f->ended && !f->over)
        pthread_cond_wait(&f->more, &f->lock);
    size_t have = f->over ? WMAX_MODULE + 1 : f->have;
    pthread_mutex_unlock(&f->lock);
    return have;
}

/**
 * Wait for the end of the download.
 * @param f (JSWasmFeed*)
 * @return (bool) false: it failed
 */
bool wasm_feed_whole(JSWasmFeed* f) {
    pthread_mutex_lock(&f->lock);
    while (!f->ended)
        pthread_cond_wait(&f->more, &f->lock);
    bool whole = f->whole;
    pthread_mutex_unlock(&f->lock);
    return whole;
}

/**
 * Where the bytes are.
 * @param f (const JSWasmFeed*)
 * @return (u8*)
 */
u8* wasm_feed_bytes(const JSWasmFeed* f) { return f->bytes; }

/**
 * The module m keeps the bytes.
 * @param f (JSWasmFeed*) that has ended
 * @param m (WModule*)
 * @return (void)
 */
void wasm_feed_give(JSWasmFeed* f, WModule* m) {
    m->fed   = true;
    f->bytes = NULL;
}
