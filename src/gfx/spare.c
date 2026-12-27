#include "internal.h"
#include "os.h"
#include <math.h>

#define MAP_BYTES ((size_t)1 << 20)
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#undef MAP_BYTES
#define MAP_BYTES SIZE_MAX
#endif
#endif

enum { NSPARES = 8, SPARE_BYTES = 64 << 20, SPARE_MS = 250 };

typedef struct Spare {
    u32* px;
    size_t size;
    f64 since;
} Spare;

static struct {
    pthread_mutex_t mu;
    Spare all[NSPARES];
    size_t held;
    bool on;
} spares = {.mu = PTHREAD_MUTEX_INITIALIZER};

/**
 * Take the smallest spare block that is large enough, but at most twice as large.
 * @param bytes (size_t)
 * @return (Spare) without px when there is none
 */
static Spare spare_take(size_t bytes) {
    Spare *best = NULL, got = {0};
    pthread_mutex_lock(&spares.mu);
    for (size_t i = 0; i < NSPARES; i++) {
        Spare* s = &spares.all[i];
        if (s->px && s->size >= bytes && s->size / 2 <= bytes && (!best || s->size < best->size))
            best = s;
    }
    if (best) {
        got   = *best;
        *best = (Spare){0};
        spares.held -= got.size;
    }
    pthread_mutex_unlock(&spares.mu);
    return got;
}

/**
 * Get clear pixels.
 * @param n (size_t)
 * @param mapped (size_t*) set to what px_free() has to know
 * @return (u32*)
 */
u32* px_new(size_t n, size_t* mapped) {
    const size_t bytes = n * 4;
    *mapped            = 0;
    if (bytes < MAP_BYTES)
        return xcalloc(n, 4);
    const Spare s = spare_take(bytes);
    *mapped       = s.px ? s.size : bytes;
    if (s.px) {
        memset(s.px, 0, bytes);
        return s.px;
    }
    void* p = os_mem_new(bytes, 1 << 14);
    if (!p)
        panic("out of memory");
    return p;
}

/**
 * Give pixels back.
 * @param px (u32*)
 * @param mapped (size_t) as px_new() set it
 * @return (void)
 */
void px_free(u32* px, size_t mapped) {
    if (!mapped) {
        free(px);
        return;
    }
    Spare out = {px, mapped, 0};
    pthread_mutex_lock(&spares.mu);
    Spare* to = &spares.all[0];
    for (size_t i = 1; i < NSPARES; i++)
        if (to->px && (!spares.all[i].px || spares.all[i].since < to->since))
            to = &spares.all[i];
    if (spares.on && spares.held - to->size + mapped <= SPARE_BYTES) {
        spares.held += mapped - to->size;
        out = *to;
        *to = (Spare){px, mapped, now_ms()};
    }
    pthread_mutex_unlock(&spares.mu);
    if (out.px)
        os_mem_free(out.px, out.size);
}

/**
 * Give blocks back to the system that nobody has asked for in a while. Blocks are only kept once
 * this has been called, which then has to go on when surface_spares_wake() says so.
 * @param now (f64)
 * @return (void)
 */
void surface_spares_trim(f64 now) {
    Spare old[NSPARES];
    size_t n = 0;
    pthread_mutex_lock(&spares.mu);
    spares.on = true;
    for (size_t i = 0; i < NSPARES; i++) {
        Spare* s = &spares.all[i];
        if (!s->px || s->since + SPARE_MS > now)
            continue;
        spares.held -= s->size;
        old[n++] = *s;
        *s       = (Spare){0};
    }
    pthread_mutex_unlock(&spares.mu);
    while (n--)
        os_mem_free(old[n].px, old[n].size);
}

/**
 * Tell when surface_spares_trim() has something to do.
 * @return (f64) INFINITY for never
 */
f64 surface_spares_wake(void) {
    f64 t = INFINITY;
    pthread_mutex_lock(&spares.mu);
    for (size_t i = 0; i < NSPARES; i++)
        if (spares.all[i].px)
            t = MIN(t, spares.all[i].since + SPARE_MS);
    pthread_mutex_unlock(&spares.mu);
    return t;
}
