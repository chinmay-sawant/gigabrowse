#include "livemedia.h"
#include "gfx.h"
#include <math.h>
#include <pthread.h>

typedef struct Ear {
    u32 id;
    LiveListener l;
} Ear;

struct LiveSource {
    int refs;
    MediaKind kind;
    void (*unused)(void* ud);
    void* ud;
    pthread_mutex_t lock;
    VEC(Ear) ears;
    u32 ids;
    bool over;
    int w, h;
    MediaFrame* newest;
    f64 last, gap;
    f64 level;
};

/**
 * Make a source with one reference.
 * @param kind (MediaKind)
 * @param unused (void (*)(void* ud)) NULL: nobody wants to know
 * @param ud (void*)
 * @return (LiveSource*)
 */
LiveSource* live_new(MediaKind kind, void (*unused)(void* ud), void* ud) {
    LiveSource* s = xcalloc(1, sizeof *s);
    s->refs       = 1;
    s->kind       = kind;
    s->unused     = unused;
    s->ud         = ud;
    pthread_mutexattr_t again;
    pthread_mutexattr_init(&again);
    pthread_mutexattr_settype(&again, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&s->lock, &again);
    pthread_mutexattr_destroy(&again);
    return s;
}

/**
 * Add a reference.
 * @param s (LiveSource*)
 * @return (LiveSource*) s
 */
LiveSource* live_ref(LiveSource* s) {
    __atomic_add_fetch(&s->refs, 1, __ATOMIC_RELAXED);
    return s;
}

/**
 * Drop a reference; the last one tells the maker and frees the source.
 * @param s (LiveSource*) NULL is allowed
 * @return (void)
 */
void live_unref(LiveSource* s) {
    if (!s || __atomic_sub_fetch(&s->refs, 1, __ATOMIC_ACQ_REL))
        return;
    if (s->unused)
        s->unused(s->ud);
    media_frame_unref(s->newest);
    pthread_mutex_destroy(&s->lock);
    vec_free(&s->ears);
    free(s);
}

/**
 * Tell whether a source makes pictures or sound.
 * @param s (const LiveSource*)
 * @return (MediaKind)
 */
MediaKind live_kind(const LiveSource* s) { return s->kind; }

/**
 * Listen to a source.
 * @param s (LiveSource*)
 * @param l (const LiveListener*) copied
 * @return (u32) for live_unlisten
 */
u32 live_listen(LiveSource* s, const LiveListener* l) {
    pthread_mutex_lock(&s->lock);
    u32 id = ++s->ids;
    vec_push(&s->ears, (Ear){id, *l});
    if (s->newest && l->picture)
        l->picture(l->ud, s->newest);
    pthread_mutex_unlock(&s->lock);
    return id;
}

/**
 * Listen no longer.
 * @param s (LiveSource*)
 * @param id (u32)
 * @return (void)
 */
void live_unlisten(LiveSource* s, u32 id) {
    pthread_mutex_lock(&s->lock);
    for (size_t i = 0; i < s->ears.n; i++)
        if (s->ears.p[i].id == id) {
            vec_remove(&s->ears, i);
            break;
        }
    pthread_mutex_unlock(&s->lock);
}

/**
 * Hand a picture to everyone who listens.
 * @param s (LiveSource*)
 * @param f (MediaFrame*) borrowed
 * @return (void)
 */
void live_picture(LiveSource* s, MediaFrame* f) {
    const f64 now = now_ms();
    pthread_mutex_lock(&s->lock);
    MediaFrame* old = s->newest;
    s->newest       = media_frame_ref(f);
    s->w            = f->w;
    s->h            = f->h;
    if (s->last > 0)
        s->gap = s->gap > 0 ? s->gap * .9 + (now - s->last) * .1 : now - s->last;
    s->last = now;
    for (size_t i = 0; i < s->ears.n; i++)
        if (s->ears.p[i].l.picture)
            s->ears.p[i].l.picture(s->ears.p[i].l.ud, f);
    pthread_mutex_unlock(&s->lock);
    media_frame_unref(old);
}

/**
 * Hand sound to everyone who listens.
 * @param s (LiveSource*)
 * @param pcm (const f32*) interleaved, at LIVE_RATE
 * @param n (int) sample frames
 * @param channels (int) 1 or 2
 * @return (void)
 */
void live_sound(LiveSource* s, const f32* pcm, int n, int channels) {
    f64 sum = 0;
    for (int i = 0; i < n * channels; i++)
        sum += (f64)pcm[i] * (f64)pcm[i];
    const f64 loud = n ? sqrt(sum / (n * channels)) : 0;
    pthread_mutex_lock(&s->lock);
    s->level = MAX(loud, s->level * .8);
    for (size_t i = 0; i < s->ears.n; i++)
        if (s->ears.p[i].l.sound)
            s->ears.p[i].l.sound(s->ears.p[i].l.ud, pcm, n, channels);
    pthread_mutex_unlock(&s->lock);
}

/**
 * Say that nothing more will come.
 * @param s (LiveSource*)
 * @return (void)
 */
void live_over(LiveSource* s) {
    pthread_mutex_lock(&s->lock);
    const bool was = s->over;
    s->over        = true;
    for (size_t i = 0; !was && i < s->ears.n; i++)
        if (s->ears.p[i].l.over)
            s->ears.p[i].l.over(s->ears.p[i].l.ud);
    pthread_mutex_unlock(&s->lock);
}

/**
 * Tell whether a source has ended.
 * @param s (LiveSource*)
 * @return (bool)
 */
bool live_is_over(LiveSource* s) {
    pthread_mutex_lock(&s->lock);
    const bool over = s->over;
    pthread_mutex_unlock(&s->lock);
    return over;
}

/**
 * Return the size of the last picture and how many come in a second.
 * @param s (LiveSource*)
 * @param w (int*)
 * @param h (int*)
 * @param rate (f64*) may be NULL
 * @return (void)
 */
void live_size(LiveSource* s, int* w, int* h, f64* rate) {
    pthread_mutex_lock(&s->lock);
    *w = s->w;
    *h = s->h;
    if (rate)
        *rate = s->gap > 0 ? 1000 / s->gap : 0;
    pthread_mutex_unlock(&s->lock);
}

/**
 * Return how loud a source is now.
 * @param s (LiveSource*)
 * @return (f64) 0 to 1
 */
f64 live_level(LiveSource* s) {
    pthread_mutex_lock(&s->lock);
    const f64 level = MIN(s->level, 1);
    pthread_mutex_unlock(&s->lock);
    return level;
}

/**
 * Free a picture made by live_frame_new.
 * @param f (MediaFrame*)
 * @return (void)
 */
static void frame_drop(MediaFrame* f) {
    surface_free(f->s);
    free(f);
}

/**
 * Make a picture for a source.
 * @param s (Surface*) taken, and frozen
 * @param at (f64) seconds
 * @return (MediaFrame*)
 */
MediaFrame* live_frame_new(Surface* s, f64 at) {
    MediaFrame* f = xcalloc(1, sizeof *f);
    surface_freeze(s);
    *f = (MediaFrame){.refs = 1, .s = s, .w = s->w, .h = s->h, .pts = at, .release = frame_drop};
    return f;
}

typedef struct Fitted {
    LiveSource *from, *to;
    u32 ear;
    int w, h;
    f64 gap, due;
    _Atomic bool shut;
    f64 black_at;
    void (*gone)(void* ud);
    void* ud;
} Fitted;

/**
 * Return a picture at a size by the mean of the pixels that fall into each of its own, or NULL.
 * @param in (const Surface*)
 * @param w (int) at most that of the picture
 * @param h (int)
 * @return (Surface*)
 */
static Surface* shrink(const Surface* in, int w, int h) {
    Surface* out = surface_new(w, h);
    for (int y = 0; out && y < h; y++) {
        const int y0 = (int)((i64)y * in->h / h), y1 = MAX((int)((i64)(y + 1) * in->h / h), y0 + 1);
        for (int x = 0; x < w; x++) {
            const int x0 = (int)((i64)x * in->w / w),
                      x1 = MAX((int)((i64)(x + 1) * in->w / w), x0 + 1);
            u32 sum[3] = {0}, n = (u32)((x1 - x0) * (y1 - y0));
            for (int v = y0; v < y1; v++)
                for (int u = x0; u < x1; u++) {
                    const u32 p = in->px[(size_t)v * (size_t)in->stride + (size_t)u];
                    sum[0] += p & 255;
                    sum[1] += p >> 8 & 255;
                    sum[2] += p >> 16 & 255;
                }
            out->px[(size_t)y * (size_t)out->stride + (size_t)x] =
                0xff000000 | sum[2] / n << 16 | sum[1] / n << 8 | sum[0] / n;
        }
    }
    return out;
}

/**
 * Pass on black instead of a picture, once a second.
 * @param x (Fitted*)
 * @param f (const MediaFrame*) gives the size
 * @param now (f64)
 * @return (void)
 */
static void fitted_black(Fitted* x, const MediaFrame* f, f64 now) {
    if (now - x->black_at < 1000)
        return;
    x->black_at    = now;
    Surface* black = surface_new(MAX(f->w, 1), MAX(f->h, 1));
    if (!black)
        return;
    for (int y = 0; y < black->h; y++)
        for (int i = 0; i < black->w; i++)
            black->px[(size_t)y * (size_t)black->stride + (size_t)i] = 0xff000000;
    MediaFrame* made = live_frame_new(black, f->pts);
    live_picture(x->to, made);
    media_frame_unref(made);
}

/**
 * Pass a picture on when it is due, at the size that was asked for: the middle of it, when its
 * shape is another one.
 * @param ud (void*) Fitted
 * @param f (MediaFrame*)
 * @return (void)
 */
static void fitted_picture(void* ud, MediaFrame* f) {
    Fitted* x     = ud;
    const f64 now = now_ms();
    if (x->gap > 0 && now < x->due - x->gap * .25)
        return;
    x->due = x->due + x->gap > now ? x->due + x->gap : now + x->gap;
    if (x->shut) {
        fitted_black(x, f, now);
        return;
    }
    x->black_at = 0;
    if ((!x->w && !x->h) || !f->s) {
        live_picture(x->to, f);
        return;
    }
    const f64 shape = x->w && x->h ? (f64)x->w / x->h : (f64)f->s->w / f->s->h;
    int cw = f->s->w, ch = f->s->h;
    if ((f64)cw / ch > shape)
        cw = MAX((int)lround(ch * shape), 1);
    else
        ch = MAX((int)lround(cw / shape), 1);
    int w = x->w ? x->w : (int)lround(x->h * shape), h = x->h ? x->h : (int)lround(x->w / shape);
    if (w >= cw || h >= ch) {
        w = cw;
        h = ch;
    }
    if (w == f->s->w && h == f->s->h) {
        live_picture(x->to, f);
        return;
    }
    Surface part = *f->s;
    part.px += (size_t)((f->s->h - ch) / 2) * (size_t)f->s->stride + (size_t)((f->s->w - cw) / 2);
    part.w       = cw;
    part.h       = ch;
    Surface* out = shrink(&part, MAX(w, 2), MAX(h, 2));
    if (!out)
        return;
    MediaFrame* made = live_frame_new(out, f->pts);
    live_picture(x->to, made);
    media_frame_unref(made);
}

/**
 * Pass sound on as it is.
 * @param ud (void*) Fitted
 * @param pcm (const f32*)
 * @param n (int)
 * @param channels (int)
 * @return (void)
 */
static void fitted_sound(void* ud, const f32* pcm, int n, int channels) {
    static const f32 silence[2 * LIVE_RATE / 10];
    const Fitted* x = ud;
    if (!x->shut) {
        live_sound(x->to, pcm, n, channels);
        return;
    }
    for (int most = (int)ARRAY_LEN(silence) / channels; n > 0; n -= most)
        live_sound(x->to, silence, MIN(n, most), channels);
}

/**
 * Pass on that the source behind is over.
 * @param ud (void*) Fitted
 * @return (void)
 */
static void fitted_over(void* ud) { live_over(((Fitted*)ud)->to); }

/**
 * Let go of the source behind.
 * @param x (Fitted*)
 * @return (void)
 */
static void fitted_leave(Fitted* x) {
    if (!x->from)
        return;
    live_unlisten(x->from, x->ear);
    live_unref(x->from);
    x->from = NULL;
}

/**
 * Nobody wants the smaller pictures any more.
 * @param ud (void*) Fitted
 * @return (void)
 */
static void fitted_unused(void* ud) {
    Fitted* x = ud;
    fitted_leave(x);
    if (x->gone)
        x->gone(x->ud);
    free(x);
}

/**
 * Have a source made by live_fitted send what another one does from now on.
 * @param s (LiveSource*)
 * @param from (LiveSource*) of the same kind, gets a reference; NULL: nothing more comes
 * @param fit (const LiveFit*)
 * @return (void)
 */
void live_refit(LiveSource* s, LiveSource* from, const LiveFit* fit) {
    Fitted* x = s->ud;
    fitted_leave(x);
    x->w   = fit->w;
    x->h   = fit->h;
    x->gap = fit->fps > 0 ? 1000 / fit->fps : 0;
    if (!from)
        return;
    x->from = live_ref(from);
    x->ear  = live_listen(from, &(LiveListener){x, fitted_picture, fitted_sound, fitted_over});
}

/**
 * Return the source that one made by live_fitted gets its pictures or sound from.
 * @param s (const LiveSource*)
 * @return (LiveSource*) borrowed; NULL: there is none any more
 */
LiveSource* live_behind(const LiveSource* s) { return ((const Fitted*)s->ud)->from; }

/**
 * Have a source made by live_fitted send black pictures and silence, or what it gets again.
 * @param s (LiveSource*)
 * @param shut (bool)
 * @return (void)
 */
void live_shut(LiveSource* s, bool shut) { ((Fitted*)s->ud)->shut = shut; }

/**
 * Choose the mode of a device that gives what is needed with the least to spare, else the one that
 * comes nearest to it.
 * @param modes (const LiveFit*)
 * @param n (int)
 * @param need (const LiveFit*)
 * @return (int) index; -1: there are none
 */
int live_mode_pick(const LiveFit* modes, int n, const LiveFit* need) {
    int best = -1;
    f64 score[3];
    for (int i = 0; i < n; i++) {
        const LiveFit* m = &modes[i];
        const f64 now[3] = {(f64)MAX(need->w - m->w, 0) + MAX(need->h - m->h, 0),
                            MAX(need->fps - .5 - m->fps, 0), (f64)m->w * m->h};
        int k            = 0;
        while (best >= 0 && k < 2 && now[k] == score[k])
            k++;
        if (best < 0 || now[k] < score[k]) {
            best = i;
            memcpy(score, now, sizeof score);
        }
    }
    return best;
}

/**
 * Make a source with what another sends, no larger and no more pictures than asked for.
 * @param from (LiveSource*) gets a reference
 * @param fit (const LiveFit*)
 * @param gone (void (*)(void* ud)) the last reference is; or NULL
 * @param ud (void*)
 * @return (LiveSource*)
 */
LiveSource* live_fitted(LiveSource* from, const LiveFit* fit, void (*gone)(void* ud), void* ud) {
    Fitted* x = xcalloc(1, sizeof *x);
    x->gone   = gone;
    x->ud     = ud;
    x->to     = live_new(live_kind(from), fitted_unused, x);
    live_refit(x->to, from, fit);
    return x->to;
}
