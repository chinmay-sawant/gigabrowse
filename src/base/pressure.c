#include "os.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static VEC(struct Watcher {
    void (*f)(void* ud);
    void* ud;
}) watchers;

/**
 * Pass the word on to all watchers.
 * @param ud (void*)
 * @return (void)
 */
static void on_short(void* ud) {
    UNUSED(ud);
    pthread_mutex_lock(&lock);
    for (size_t i = 0; i < watchers.n; i++)
        watchers.p[i].f(watchers.p[i].ud);
    pthread_mutex_unlock(&lock);
}

/**
 * Ask the system, once, to tell when memory gets short. Where it cannot, no word ever comes.
 * @return (void)
 */
static void ask_system(void) { os_mem_warn(on_short); }

/**
 * Have a function called, on a thread of the system, when memory gets short; it must not call back
 * here. Each ud has one watch. NULL ends that of ud, and no call for it is under way afterwards.
 * @param f (void (*)(void* ud))
 * @param ud (void*)
 * @return (void)
 */
void mem_watch(void (*f)(void* ud), void* ud) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    if (f)
        pthread_once(&once, ask_system);
    pthread_mutex_lock(&lock);
    size_t i = 0;
    while (i < watchers.n && watchers.p[i].ud != ud)
        i++;
    if (i < watchers.n)
        vec_remove(&watchers, i);
    if (f)
        vec_push(&watchers, (struct Watcher){f, ud});
    else if (!watchers.n)
        vec_free(&watchers);
    pthread_mutex_unlock(&lock);
}
