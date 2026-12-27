#include "css_int.h"
#include "os.h"
#include <pthread.h>

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define PLAIN_MALLOC 1
#endif
#endif
#ifndef PLAIN_MALLOC
#define PLAIN_MALLOC 0
#endif

#define SLAB_BYTES ((size_t)128 << 10)
#define SLAB_STYLES ((SLAB_BYTES - sizeof(Slab)) / sizeof(ComputedStyle))

typedef struct Slab Slab;

struct Slab {
    Slab *next, *prev;
    void* free;
    u32 used, made;
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static Slab* g_room;

/**
 * Return the array of styles behind the header of a slab.
 * @param s (Slab*)
 * @return (ComputedStyle*)
 */
static ComputedStyle* slab_styles(Slab* s) { return (ComputedStyle*)(s + 1); }

/**
 * Put a slab at the front of the list of those with room.
 * @param s (Slab*)
 * @return (void)
 */
static void slab_link(Slab* s) {
    s->prev = NULL;
    s->next = g_room;
    if (g_room)
        g_room->prev = s;
    g_room = s;
}

/**
 * Take a slab out of the list of those with room.
 * @param s (Slab*)
 * @return (void)
 */
static void slab_unlink(Slab* s) {
    if (s->prev)
        s->prev->next = s->next;
    else
        g_room = s->next;
    if (s->next)
        s->next->prev = s->prev;
}

/**
 * Allocate an uninitialized style; style_pool_put gives it back. Never NULL.
 * @return (ComputedStyle*)
 */
ComputedStyle* style_pool_get(void) {
    if (PLAIN_MALLOC)
        return xmalloc(sizeof(ComputedStyle));
    pthread_mutex_lock(&g_lock);
    Slab* s = g_room;
    if (!s) {
        s = os_block_new(SLAB_BYTES, SLAB_BYTES);
        if (!s)
            panic("out of memory");
        *s = (Slab){0};
        slab_link(s);
    }
    ComputedStyle* cs = s->free;
    if (cs)
        s->free = *(void**)cs;
    else
        cs = &slab_styles(s)[s->made++];
    if (++s->used == SLAB_STYLES)
        slab_unlink(s);
    pthread_mutex_unlock(&g_lock);
    return cs;
}

/**
 * Give back a style; the last one of a slab frees it.
 * @param cs (ComputedStyle*)
 * @return (void)
 */
void style_pool_put(ComputedStyle* cs) {
    if (PLAIN_MALLOC) {
        free(cs);
        return;
    }
    Slab* s = (Slab*)((uintptr_t)cs & ~(uintptr_t)(SLAB_BYTES - 1));
    pthread_mutex_lock(&g_lock);
    if (s->used == SLAB_STYLES)
        slab_link(s);
    *(void**)cs = s->free;
    s->free     = cs;
    bool empty  = --s->used == 0;
    if (empty)
        slab_unlink(s);
    pthread_mutex_unlock(&g_lock);
    if (empty)
        os_block_free(s);
}
