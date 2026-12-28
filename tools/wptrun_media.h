#ifndef WPTRUN_MEDIA_H
#define WPTRUN_MEDIA_H
#include "../src/shell/permit.h"
#include "livemedia.h"

void plat_media_init(void);

/**
 * PageHost.devices.
 * @param ud (void*)
 * @param out (CaptureDevice*)
 * @param max (int)
 * @return (int)
 */
static int media_devices(void* ud, CaptureDevice* out, int max) {
    UNUSED(ud);
    return services.devices(out, max);
}

typedef struct MediaOpen {
    void* recording;
    LiveSource* src;
} MediaOpen;

/**
 * Nobody records any more: close the stand-in.
 * @param ud (void*) MediaOpen
 * @return (void)
 */
static void media_closed(void* ud) {
    MediaOpen* o = ud;
    services.stop(o->recording);
    live_unref(o->src);
    free(o);
}

/**
 * PageHost.record.
 * @param ud (void*)
 * @param wish (const CaptureWish*)
 * @return (LiveSource*)
 */
static LiveSource* media_record(void* ud, const CaptureWish* wish) {
    UNUSED(ud);
    MediaOpen* o = xcalloc(1, sizeof *o);
    o->src       = live_new(wish->what == PERM_MICROPHONE ? MEDIA_AUDIO : MEDIA_VIDEO, NULL, NULL);
    o->recording = services.record(wish, o->src);
    return live_fitted(o->src, &(LiveFit){wish->w, wish->h, wish->fps}, media_closed, o);
}

#endif
