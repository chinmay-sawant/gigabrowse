#include "av.h"

#define PATIENCE_MS 4000

typedef struct Plain {
    WebObj o;
} Plain;

WEB_CLASS(MediaCapabilities, .trace = NULL);

/**
 * Make the MediaCapabilities object.
 * @param w (Web*)
 * @return (JSValue)
 */
static JSValue capabilities(Web* w) {
    return ((Plain*)web_obj_new(w, WI_MediaCapabilities, sizeof(Plain)))->o.self;
}

WEB_GET(Navigator, mediaCapabilities) { return capabilities(w->w); }

WEB_GET(WorkerNavigator, mediaCapabilities) { return capabilities(w->w); }

/**
 * Make the answer.
 * @param w (WCall*)
 * @param ok (bool) it can be played, and then well
 * @return (JSValue) a promise
 */
static JSValue answer(WCall* w, bool ok) {
    JSValue o = js_object(w->cx);
    js_set(w->cx, o, S("supported"), js_bool(ok));
    js_set(w->cx, o, S("smooth"), js_bool(ok));
    js_set(w->cx, o, S("powerEfficient"), js_bool(ok));
    js_set(w->cx, o, S("keySystemAccess"), JS_NULL);
    js_set(w->cx, o, S("configuration"), w->a[0].v);
    return web_resolved(w->w, o);
}

WEB_OP(MediaCapabilities, decodingInfo) {
    const WVal* c = w->a[0].dict;
    const WVal *v = &c[WD_MediaDecodingConfiguration_video],
               *a = &c[WD_MediaDecodingConfiguration_audio];
    const int how = c[WD_MediaDecodingConfiguration_type].e;
    if (!v->has && !a->has)
        return web_type_error(w, "The configuration dictionary has neither |video| nor |audio| "
                                 "specified and needs at least one of them.");
    if (v->has) {
        const f64 rate = v->dict[WD_VideoConfiguration_framerate].d;
        if (!(rate > 0) || !isfinite(rate) ||
            str_find_ch(v->dict[WD_VideoConfiguration_contentType].s, '/') < 0)
            return web_type_error(w, "The video configuration is not valid.");
    }
    if (a->has && str_find_ch(a->dict[WD_AudioConfiguration_contentType].s, '/') < 0)
        return web_type_error(w, "The audio configuration is not valid.");
    const bool src = how == WE_MediaDecodingType_media_source;
    bool ok        = how != WE_MediaDecodingType_webrtc &&
              !c[WD_MediaDecodingConfiguration_keySystemConfiguration].has;
    if (v->has)
        ok &= media_can_play(v->dict[WD_VideoConfiguration_contentType].s, src) == 2 &&
              v->dict[WD_VideoConfiguration_width].u <= 4096 &&
              v->dict[WD_VideoConfiguration_height].u <= 4096;
    if (a->has)
        ok &= media_can_play(a->dict[WD_AudioConfiguration_contentType].s, src) == 2;
    return answer(w, ok);
}

WEB_OP(MediaCapabilities, encodingInfo) { return answer(w, false); }

/**
 * Task: the page was refused the protected way some time ago. When it has a player that shows
 * nothing by now, that is the reason, and the user hears of it.
 * @param w (Web*)
 * @param data (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void look_again(Web* w, JSValue data, void* ud) {
    UNUSED(data);
    UNUSED(ud);
    bool any = false;
    for (const Media* m = w->avs; m; m = m->next) {
        any = true;
        if (m->ready >= HAVE_METADATA || m->picking)
            return;
    }
    if (any && w->page)
        page_protected_media(w->page);
}

WEB_OP(Navigator, requestMediaKeySystemAccess) {
    if (!w->a[0].s.n || !w->a[1].seq.n)
        return web_type_error(w, "The keySystem or the configurations are empty.");
    if (w->w->page)
        web_post_task(w->w, look_again, JS_UNDEFINED, NULL, PATIENCE_MS);
    return web_fail(w, "NotSupportedError", "Unsupported keySystem or supportedConfigurations.");
}
