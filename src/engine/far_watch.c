#include "far.h"
#include "os.h"
#include <math.h>
#include <pthread.h>

enum { AGAIN_MS = 3, SELDOM_MS = 1000 };

typedef struct Watched {
    const FarProcess* pr;
    int fd;
    Net* net;
    f64 again, pause;
} Watched;

static struct {
    pthread_mutex_t mu;
    VEC(Watched) all;
    OsLoop* loop;
} g = {.mu = PTHREAD_MUTEX_INITIALIZER};

/**
 * Tell the loop once more of channels that nobody has read. The lock is held.
 * @param now (f64)
 * @return (f64) when to look again, or INFINITY
 */
static f64 remind(f64 now) {
    f64 next = INFINITY;
    for (size_t i = 0; i < g.all.n; i++) {
        Watched* w = &g.all.p[i];
        if (w->again <= now) {
            const bool left = os_bell_wait(w->fd, 0);
            w->pause        = MIN(w->pause * 2, SELDOM_MS);
            w->again        = left ? now + w->pause : INFINITY;
            if (left)
                net_nudge(w->net);
        }
        next = MIN(next, w->again);
    }
    return next;
}

/**
 * Thread: wait for all channels.
 * @param loop (void*) OsLoop
 * @return (void*) never
 */
static void* wait_all(void* loop) {
    enum { MOST = 32 };

    for (f64 next = INFINITY;;) {
        OsEvent news[MOST];
        const int n = os_loop_wait(loop, news, MOST, MAX(next - now_ms(), 0));
        pthread_mutex_lock(&g.mu);
        for (int k = 0; k < n; k++)
            for (size_t i = 0; news[k].readable && i < g.all.n; i++)
                if (g.all.p[i].fd == news[k].s) {
                    net_nudge(g.all.p[i].net);
                    g.all.p[i].pause = AGAIN_MS;
                    g.all.p[i].again = now_ms() + AGAIN_MS;
                }
        next = remind(now_ms());
        pthread_mutex_unlock(&g.mu);
    }
    return NULL;
}

/**
 * Have the loop of the browser turn whenever a renderer says something, from now on.
 * @param pr (const FarProcess*)
 * @return (void)
 */
void far_watch(const FarProcess* pr) {
    pthread_mutex_lock(&g.mu);
    if (!g.loop && (g.loop = os_loop_new()) && !os_thread(wait_all, g.loop, 0)) {
        os_loop_free(g.loop);
        g.loop = NULL;
    }
    if (g.loop) {
        const int fd = (int)ipc_waits(sandbox_channel(pr->process));
        vec_push(&g.all, ((Watched){.pr = pr, .fd = fd, .net = pr->b->net, .again = INFINITY}));
        os_loop_add(g.loop, fd, &g);
    }
    pthread_mutex_unlock(&g.mu);
}

/**
 * Forget a renderer, before its channel is closed.
 * @param pr (const FarProcess*)
 * @return (void)
 */
void far_unwatch(const FarProcess* pr) {
    pthread_mutex_lock(&g.mu);
    for (size_t i = 0; i < g.all.n; i++)
        if (g.all.p[i].pr == pr) {
            os_loop_remove(g.loop, g.all.p[i].fd);
            vec_remove(&g.all, i);
            break;
        }
    pthread_mutex_unlock(&g.mu);
}
