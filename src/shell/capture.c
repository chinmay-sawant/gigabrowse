#include "shell.h"
#include "livemedia.h"
#include "window_priv.h"
#include <math.h>
#include <pthread.h>

#define SHARE_MS 66

typedef struct Device {
    CaptureWish wish;
    LiveSource* src;
    void* recording;
    int users;
} Device;

typedef struct Share {
    int tab;
    LiveSource* src;
    f64 last;
    _Atomic bool over;
} Share;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static VEC(Device*) devices;
static VEC(Share*) shares;

/**
 * A page let go of a device: close it when that was the last one. From any thread.
 * @param ud (void*) Device
 * @return (void)
 */
static void device_left(void* ud) {
    Device* d = ud;
    pthread_mutex_lock(&lock);
    const bool last = !--d->users;
    for (size_t i = 0; last && i < devices.n; i++)
        if (devices.p[i] == d) {
            vec_remove(&devices, i);
            break;
        }
    pthread_mutex_unlock(&lock);
    if (!last)
        return;
    services.stop(d->recording);
    live_unref(d->src);
    free(d);
}

/**
 * Find a device that is open already, and count one more user.
 * @param wish (const CaptureWish*)
 * @return (Device*) or NULL
 */
static Device* device_open(const CaptureWish* wish) {
    Device* found = NULL;
    pthread_mutex_lock(&lock);
    for (size_t i = 0; i < devices.n && wish->what != PERM_SCREEN; i++) {
        Device* d = devices.p[i];
        if (d->wish.what == wish->what && d->wish.raw == wish->raw && !live_is_over(d->src) &&
            !strcmp(d->wish.device, wish->device))
            found = d;
    }
    if (found)
        found->users++;
    pthread_mutex_unlock(&lock);
    return found;
}

/**
 * Forget the picture of a tab that shared itself. From any thread; the list is cleaned later.
 * @param ud (void*) Share
 * @return (void)
 */
static void share_left(void* ud) { ((Share*)ud)->over = true; }

/**
 * Have a tab share itself.
 * @param t (const Tab*)
 * @param fit (const LiveFit*)
 * @return (LiveSource*)
 */
static LiveSource* share_open(const Tab* t, const LiveFit* fit) {
    Share* s = xcalloc(1, sizeof *s);
    s->tab   = t->id;
    s->src   = live_new(MEDIA_VIDEO, NULL, NULL);
    vec_push(&shares, s);
    plat_wake();
    return live_fitted(s->src, fit, share_left, s);
}

/**
 * Open a device for a page. The user has allowed it.
 * @param t (Tab*)
 * @param wish (const CaptureWish*)
 * @return (LiveSource*) with a reference; NULL when the system does not let us, or it is broken
 */
LiveSource* capture_open(Tab* t, const CaptureWish* wish) {
    const LiveFit fit = {wish->w, wish->h, wish->fps};
    if (wish->what == PERM_SCREEN && wish->self)
        return share_open(t, &fit);
    if (wish->what != PERM_SCREEN && services.access(wish->what, false) != PERM_ALLOW)
        return NULL;
    Device* d = device_open(wish);
    if (d) {
        if (wish->w > d->wish.w || wish->h > d->wish.h || wish->fps > d->wish.fps) {
            d->wish.w   = MAX(d->wish.w, wish->w);
            d->wish.h   = MAX(d->wish.h, wish->h);
            d->wish.fps = MAX(d->wish.fps, wish->fps);
            services.resize(d->recording, &d->wish);
        }
        return live_fitted(d->src, &fit, device_left, d);
    }
    d            = xcalloc(1, sizeof *d);
    d->wish      = *wish;
    d->users     = 1;
    d->src       = live_new(wish->what == PERM_MICROPHONE ? MEDIA_AUDIO : MEDIA_VIDEO, NULL, NULL);
    d->recording = services.record(wish, d->src);
    if (!d->recording) {
        live_unref(d->src);
        free(d);
        return NULL;
    }
    pthread_mutex_lock(&lock);
    vec_push(&devices, d);
    pthread_mutex_unlock(&lock);
    return live_fitted(d->src, &fit, device_left, d);
}

/**
 * Paint a tab for those who watch it.
 * @param s (Share*)
 * @param t (Tab*)
 * @return (void)
 */
static void share_paint(Share* s, Tab* t) {
    f32 w, h, dpr;
    page_viewport(t->page, &w, &h, &dpr);
    const f32 k  = page_zoom(t->page) * dpr;
    Surface* pic = surface_new((int)(w * k), (int)(h * k));
    if (!pic)
        return;
    PG(page_paint(t->page, pic));
    page_mark_dirty(t->page);
    MediaFrame* f = live_frame_new(pic, now_ms() / 1000);
    live_picture(s->src, f);
    media_frame_unref(f);
}

/**
 * Paint the tabs that share themselves when it is time.
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 capture_pump(f64 now) {
    f64 next = INFINITY;
    for (size_t i = shares.n; i-- > 0;) {
        Share* s = shares.p[i];
        Tab* t   = s->over ? NULL : permit_tab(s->tab);
        if (!t || !t->page) {
            live_over(s->src);
            if (s->over) {
                live_unref(s->src);
                free(s);
                vec_remove(&shares, i);
            }
            continue;
        }
        if (now >= s->last + SHARE_MS) {
            s->last = now;
            share_paint(s, t);
        }
        next = MIN(next, s->last + SHARE_MS);
    }
    return next;
}
