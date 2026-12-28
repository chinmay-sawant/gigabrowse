#include "shell.h"
#include "livemedia.h"
#include "os.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static ServiceNews news;

Pretended pretended;

/**
 * Keep a position, or the news that there is none, for the next turn of the event loop.
 * @param f (const GeoFix*)
 * @return (void)
 */
void service_fix(const GeoFix* f) {
    pthread_mutex_lock(&lock);
    news.fixed = true;
    news.fix   = *f;
    pthread_mutex_unlock(&lock);
    plat_wake();
}

/**
 * Keep what became of a notification.
 * @param key (u32)
 * @param e (NoticeEvent)
 * @return (void)
 */
void service_notice(u32 key, NoticeEvent e) {
    pthread_mutex_lock(&lock);
    vec_push(&news.notices, (struct NoticeNews){key, e});
    pthread_mutex_unlock(&lock);
    plat_wake();
}

/**
 * Take what came since the last call.
 * @param out (ServiceNews*) the list is the caller's
 * @return (void)
 */
void services_take(ServiceNews* out) {
    pthread_mutex_lock(&lock);
    *out = news;
    news = (ServiceNews){0};
    pthread_mutex_unlock(&lock);
}

/**
 * Services.locate without a system: refuse.
 * @param on (bool)
 * @return (bool)
 */
static bool no_place(bool on) { return !on; }

/**
 * Services.notify without a system: refuse.
 * @param key (u32)
 * @param n (const WebNotice*)
 * @param site (Str)
 * @param replaces (u32)
 * @return (bool)
 */
static bool no_notice(u32 key, const WebNotice* n, Str site, u32 replaces) {
    UNUSED(key);
    UNUSED(n);
    UNUSED(site);
    UNUSED(replaces);
    return false;
}

/**
 * Services.unnotify without a system.
 * @param key (u32)
 * @return (void)
 */
static void no_unnotify(u32 key) { UNUSED(key); }

/**
 * Services.devices without a system: none.
 * @param out (CaptureDevice*)
 * @param max (int)
 * @return (int)
 */
static int no_devices(CaptureDevice* out, int max) {
    UNUSED(out);
    UNUSED(max);
    return 0;
}

/**
 * Services.access without a system: refuse.
 * @param what (Permission)
 * @param ask (bool)
 * @return (PermState)
 */
static PermState no_access(Permission what, bool ask) {
    UNUSED(what);
    UNUSED(ask);
    return PERM_BLOCK;
}

/**
 * Services.record without a system: refuse.
 * @param wish (const CaptureWish*)
 * @param to (LiveSource*)
 * @return (void*)
 */
static void* no_record(const CaptureWish* wish, LiveSource* to) {
    UNUSED(wish);
    UNUSED(to);
    return NULL;
}

Services services = {no_place,  no_notice, no_unnotify, no_devices,
                     no_access, no_record, NULL,        NULL};

/**
 * Services.locate for tests: always at the same place.
 * @param on (bool)
 * @return (bool)
 */
static bool pretend_place(bool on) {
    pretended.locating = on;
    if (on)
        service_fix(&(GeoFix){.lat          = 48.858370,
                              .lon          = 2.294481,
                              .accuracy     = 12,
                              .alt          = 35,
                              .alt_accuracy = 4,
                              .heading      = NAN,
                              .speed        = NAN,
                              .when         = wall_ms()});
    return true;
}

/**
 * Copy a string into a field of `pretended`.
 * @param to (char*) 80 bytes
 * @param s (Str)
 * @return (void)
 */
static void note(char* to, Str s) { snprintf(to, 80, STR_FMT, STR_ARG(s)); }

/**
 * Services.notify for tests: write down what would be shown.
 * @param key (u32)
 * @param n (const WebNotice*)
 * @param site (Str)
 * @param replaces (u32)
 * @return (bool)
 */
static bool pretend_notice(u32 key, const WebNotice* n, Str site, u32 replaces) {
    pretended.shown++;
    pretended.taken += replaces != 0;
    pretended.key = key;
    note(pretended.title, n->title);
    note(pretended.body, n->body);
    note(pretended.site, site);
    service_notice(key, NOTICE_SHOWN);
    return true;
}

/**
 * Services.unnotify for tests.
 * @param key (u32)
 * @return (void)
 */
static void pretend_unnotify(u32 key) {
    UNUSED(key);
    pretended.taken++;
}

static const CaptureDevice pretend_all[] = {
    {.id      = "test-camera",
     .label   = "Test Camera",
     .camera  = true,
     .facing  = FACING_USER,
     .n_modes = 4,
     .modes   = {{640, 480, 30}, {1280, 720, 60}, {1920, 1080, 30}, {320, 240, 30}}},
    {.id      = "test-camera-2",
     .label   = "Second Camera",
     .camera  = true,
     .facing  = FACING_ENVIRONMENT,
     .n_modes = 2,
     .modes   = {{640, 480, 30}, {1280, 720, 15}}},
    {.id = "test-microphone", .label = "Test Microphone"}};

/**
 * Services.devices for tests: two cameras and a microphone.
 * @param out (CaptureDevice*)
 * @param max (int)
 * @return (int)
 */
static int pretend_devices(CaptureDevice* out, int max) {
    const int n = MIN(max, (int)ARRAY_LEN(pretend_all));
    memcpy(out, pretend_all, (size_t)n * sizeof *out);
    return n;
}

/**
 * Choose what a pretended device records for a wish: a mode of its own when it is one of ours,
 * else the size that is wished.
 * @param wish (const CaptureWish*)
 * @return (LiveFit)
 */
static LiveFit pretend_mode(const CaptureWish* wish) {
    const LiveFit need = {wish->w ? wish->w : 640, wish->h ? wish->h : 480,
                          wish->fps > 0 ? wish->fps : 30};
    for (size_t i = 0; i < ARRAY_LEN(pretend_all); i++) {
        const CaptureDevice* d = &pretend_all[i];
        if (!d->camera || strcmp(d->id, wish->device))
            continue;
        LiveFit mode = d->modes[live_mode_pick(d->modes, d->n_modes, &need)];
        mode.fps     = MIN(mode.fps, need.fps);
        return mode;
    }
    return (LiveFit){CLAMP(need.w, 64, 1920), CLAMP(need.h, 48, 1080), CLAMP(need.fps, 1, 60)};
}

/**
 * Services.access for tests: what `pretended` says.
 * @param what (Permission)
 * @param ask (bool)
 * @return (PermState)
 */
static PermState pretend_access(Permission what, bool ask) {
    UNUSED(what);
    UNUSED(ask);
    return pretended.access;
}

typedef struct Pretence {
    pthread_t thread;
    LiveSource* to;
    CaptureWish wish;
    _Atomic int w, h;
    _Atomic f64 fps;
    _Atomic bool over;
} Pretence;

/**
 * Draw a test picture: eight colored bars, a white square that goes round, so that every picture
 * differs from the one before, and for the second camera the bars the other way round.
 * @param x (Pretence*)
 * @param turn (int) number of the picture
 * @return (void)
 */
static void test_picture(Pretence* x, int turn) {
    static const u32 bars[] = {0xffe8e8e8, 0xffe5d352, 0xff56c7cf, 0xff57b86a,
                               0xffc45bb8, 0xffcf4a4a, 0xff3f62c9, 0xff202024};
    const bool other        = !strcmp(x->wish.device, "test-camera-2");
    Surface* s              = surface_new(x->w, x->h);
    if (!s)
        return;
    const int side = s->h / 6, left = turn * 4 % (s->w - side), top = s->h / 2 - side / 2;
    for (int y = 0; y < s->h; y++)
        for (int i = 0; i < s->w; i++) {
            const int bar = i * 8 / s->w;
            const bool in = i >= left && i < left + side && y >= top && y < top + side;
            s->px[(size_t)y * (size_t)s->stride + (size_t)i] =
                in ? 0xffffffff : bars[other ? 7 - bar : bar];
        }
    MediaFrame* f = live_frame_new(s, now_ms() / 1000);
    live_picture(x->to, f);
    media_frame_unref(f);
}

/**
 * Send pictures or a tone of 440 Hz until it is stopped.
 * @param ud (void*) Pretence
 * @return (void*)
 */
static void* pretence_run(void* ud) {
    Pretence* x      = ud;
    const bool sound = x->wish.what == PERM_MICROPHONE;
    f64 due          = now_ms();
    for (int turn = 0; !x->over; turn++) {
        f32 pcm[480];
        for (int i = 0; sound && i < 480; i++)
            pcm[i] = .3f * (f32)sin((turn % 100 * 480 + i) * 440 * 2 * M_PI / LIVE_RATE);
        if (sound)
            live_sound(x->to, pcm, 480, 1);
        else
            test_picture(x, turn);
        due = MAX(due + (sound ? 10 : 1000 / MAX(x->fps, 1)), now_ms() - 200);
        while (!x->over && now_ms() < due)
            os_sleep(MAX(MIN(due - now_ms(), 5), 0));
    }
    return NULL;
}

/**
 * Services.resize for tests.
 * @param recording (void*)
 * @param wish (const CaptureWish*)
 * @return (void)
 */
static void pretend_resize(void* recording, const CaptureWish* wish) {
    Pretence* x     = recording;
    const LiveFit m = pretend_mode(wish);
    x->w            = m.w;
    x->h            = m.h;
    x->fps          = m.fps;
}

/**
 * Services.record for tests.
 * @param wish (const CaptureWish*)
 * @param to (LiveSource*)
 * @return (void*)
 */
static void* pretend_record(const CaptureWish* wish, LiveSource* to) {
    pretended.wish = *wish;
    if (pretended.broken)
        return NULL;
    Pretence* x = xcalloc(1, sizeof *x);
    x->to       = to;
    x->wish     = *wish;
    pretend_resize(x, wish);
    if (pthread_create(&x->thread, NULL, pretence_run, x)) {
        free(x);
        return NULL;
    }
    pretended.recording++;
    return x;
}

/**
 * Services.stop for tests.
 * @param recording (void*)
 * @return (void)
 */
static void pretend_stop(void* recording) {
    Pretence* x = recording;
    x->over     = true;
    pthread_join(x->thread, NULL);
    free(x);
    pretended.recording--;
}

/**
 * Have the stand-ins answer from now on.
 * @return (void)
 */
void services_pretend(void) {
    pretended = (Pretended){.access = PERM_ALLOW};
    services  = (Services){pretend_place,  pretend_notice, pretend_unnotify, pretend_devices,
                           pretend_access, pretend_record, pretend_resize,   pretend_stop};
}
