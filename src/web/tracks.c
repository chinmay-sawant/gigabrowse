#include "av.h"
#include "tracks.h"
#include <openssl/rand.h>

/**
 * Tracer of MediaStream.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void stream_trace(JSTracer* t, void* p) {
    web_listeners_trace(t, &((WebTarget*)p)->ls);
    js_trace(t, ((Stream*)p)->tracks);
}

/**
 * Tracer of MediaStreamTrack.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
void web_track_trace(JSTracer* t, void* p) {
    web_listeners_trace(t, &((WebTarget*)p)->ls);
    js_trace(t, ((Track*)p)->constraints);
    js_trace(t, ((Track*)p)->opening);
}

/**
 * Drop a reference to a link.
 * @param link (void*)
 * @return (void)
 */
static void link_unref(void* link) {
    TrackLink* l = link;
    if (__atomic_sub_fetch(&l->refs, 1, __ATOMIC_ACQ_REL))
        return;
    web_inbox_unref(l->in);
    free(l);
}

/**
 * Let go of the source of a track.
 * @param t (Track*)
 * @return (void)
 */
static void let_go(Track* t) {
    if (!t->src)
        return;
    web_track_unpipe(t);
    live_unlisten(t->src, t->ear);
    live_unref(t->src);
    t->src     = NULL;
    t->link->t = NULL;
    link_unref(t->link);
}

/**
 * Finalizer of MediaStreamTrack.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
void web_track_done(JSRuntime* rt, void* p) {
    web_listeners_free(&((WebTarget*)p)->ls);
    let_go(p);
}

/**
 * Finalizer of MediaStream.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void stream_done(JSRuntime* rt, void* p) { web_listeners_free(&((WebTarget*)p)->ls); }

WEB_CLASS(MediaStream, .trace = stream_trace, .finalize = stream_done);
WEB_CLASS(MediaStreamTrack, .trace = web_track_trace, .finalize = web_track_done);

/**
 * Write a random name for a track or a stream.
 * @param out (char[40])
 * @return (void)
 */
void web_media_id(char out[40]) {
    u8 b[16] = {0};
    RAND_bytes(b, sizeof b);
    snprintf(out, 40, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", b[0],
             b[1], b[2], b[3], b[4], b[5], (b[6] & 15) | 64, b[7], (b[8] & 63) | 128, b[9], b[10],
             b[11], b[12], b[13], b[14], b[15]);
}

#define TRACK ((Track*)w->self)

/**
 * Return what the live tracks of the document record.
 * @param w (const Web*)
 * @return (u32) bits of Permission
 */
static u32 recorded(const Web* w) {
    u32 what = 0;
    for (size_t i = 0; w->grants && i < w->grants->tracks.n; i++) {
        const Track* t = w->grants->tracks.p[i];
        what |= t->what < PERM__N ? PERM_BIT(t->what) : 0;
    }
    return what;
}

/**
 * Tell whether a document records a camera, a microphone or a screen.
 * @param w (const Web*)
 * @return (bool)
 */
bool web_records(const Web* w) { return recorded(w) != 0; }

/**
 * Tell the browser what the live tracks of the document record.
 * @param w (Web*)
 * @return (void)
 */
void web_tell_capture(Web* w) {
    if (w->page)
        page_capture(w->page, recorded(w));
    if (web_records(w))
        web_rtc_permitted(w);
}

/**
 * End a track.
 * @param w (Web*)
 * @param t (Track*)
 * @return (void)
 */
void web_track_end(Web* w, Track* t) {
    WebGrants* g = web_grants(w);
    if (t->ended)
        return;
    t->ended = true;
    if (t->src) {
        live_refit(t->src, NULL, &(LiveFit){0});
        live_over(t->src);
    }
    for (size_t i = g->tracks.n; i-- > 0;)
        if (g->tracks.p[i] == t)
            vec_remove(&g->tracks, i);
    web_unkeep(w, t);
    if (t->what < PERM__N)
        web_tell_capture(w);
}

/**
 * Task: a track has something to show or play now, or is over.
 * @param w (Web*)
 * @param data (void*) TrackLink
 * @return (void)
 */
static void on_link(Web* w, void* data) {
    TrackLink* l = data;
    Track* t     = l->t;
    if (t && !t->ended && !t->live && l->told) {
        t->live = true;
        web_enter(w);
        if (t->opening)
            web_track_opened(w, t);
        web_track_mute(w, t, false);
        web_leave(w);
    }
    if (t && !t->ended && live_is_over(t->src)) {
        JSValue self = SELF(t);
        web_enter(w);
        if (t->opening)
            web_track_lost(w, t);
        web_track_end(w, t);
        web_fire(w, self, S("ended"), (EventInit){0});
        web_leave(w);
        HOLD(self);
    }
    link_unref(l);
}

/**
 * Tell a track something, from any thread.
 * @param l (TrackLink*)
 * @return (void)
 */
static void link_news(TrackLink* l) {
    __atomic_add_fetch(&l->refs, 1, __ATOMIC_ACQ_REL);
    web_inbox_post(l->in, 0, on_link, link_unref, l);
}

/**
 * LiveListener.picture: the first one is news.
 * @param ud (void*) TrackLink
 * @param f (MediaFrame*)
 * @return (void)
 */
static void on_picture(void* ud, MediaFrame* f) {
    TrackLink* l = ud;
    UNUSED(f);
    if (!__atomic_load_n(&l->withdrawn, __ATOMIC_ACQUIRE) &&
        !__atomic_exchange_n(&l->told, true, __ATOMIC_ACQ_REL))
        link_news(l);
}

/**
 * LiveListener.sound: the first is news.
 * @param ud (void*) TrackLink
 * @param pcm (const f32*)
 * @param n (int)
 * @param channels (int)
 * @return (void)
 */
static void on_sound(void* ud, const f32* pcm, int n, int channels) {
    UNUSED(pcm);
    UNUSED(n);
    UNUSED(channels);
    on_picture(ud, NULL);
}

/**
 * LiveListener.over.
 * @param ud (void*) TrackLink
 * @return (void)
 */
static void on_over(void* ud) { link_news(ud); }

/**
 * Make a live track of an interface that is or inherits from MediaStreamTrack.
 * @param w (Web*)
 * @param id (WebIfaceId)
 * @param size (size_t) of its struct
 * @param video (bool)
 * @param from (LiveSource*) gets a reference
 * @return (Track*)
 */
Track* web_track_of(Web* w, WebIfaceId id, size_t size, bool video, LiveSource* from) {
    Track* t       = web_obj_new(w, id, size);
    t->what        = PERM__N;
    t->video       = video;
    t->enabled     = true;
    t->constraints = t->opening = 0;
    web_media_id(t->id);
    t->link  = xcalloc(1, sizeof *t->link);
    *t->link = (TrackLink){.refs = 1, .in = web_inbox_ref(web_inbox(w)), .t = t};
    t->src   = live_fitted(from, &(LiveFit){0}, NULL, NULL);
    vec_push(&web_grants(w)->tracks, t);
    web_keep(w, t);
    t->ear = live_listen(t->src, &(LiveListener){t->link, on_picture, on_sound, on_over});
    if (live_is_over(from))
        live_over(t->src);
    return t;
}

/**
 * Make a live track.
 * @param w (Web*)
 * @param video (bool)
 * @param from (LiveSource*) gets a reference
 * @return (Track*)
 */
Track* web_track_new(Web* w, bool video, LiveSource* from) {
    return web_track_of(w, WI_MediaStreamTrack, sizeof(Track), video, from);
}

/**
 * Say that nothing comes in a track for now, or that something does again.
 * @param w (Web*)
 * @param t (Track*)
 * @param on (bool)
 * @return (void)
 */
void web_track_mute(Web* w, Track* t, bool on) {
    if (t->muted == on || t->ended)
        return;
    t->muted = on;
    web_fire(w, SELF(t), on ? S("mute") : S("unmute"), (EventInit){0});
}

/**
 * The user stopped the camera, the microphone or the screen: end the tracks and tell script.
 * @param w (Web*)
 * @param what (u32) bits of Permission
 * @return (void)
 */
void web_stop_capture(Web* w, u32 what) {
    JSValue ended = js_array(w->cx, NULL, 0);
    web_enter(w);
    for (size_t i = w->grants ? w->grants->tracks.n : 0; i-- > 0;) {
        if (i >= w->grants->tracks.n)
            continue;
        Track* t = w->grants->tracks.p[i];
        if (t->what >= PERM__N || !(PERM_BIT(t->what) & what))
            continue;
        js_array_push(w->cx, ended, SELF(t));
        if (t->opening)
            web_track_lost(w, t);
        web_track_end(w, t);
    }
    for (u32 i = 0, n = (u32)js_length(w->cx, ended); i < n && !w->dead; i++)
        web_fire(w, js_get_index(w->cx, ended, i), S("ended"), (EventInit){0});
    web_leave(w);
}

WEB_GET(MediaStreamTrack, kind) { return web_str(w->w, TRACK->video ? S("video") : S("audio")); }

WEB_GET(MediaStreamTrack, id) { return web_str(w->w, str_c(TRACK->id)); }

WEB_GET(MediaStreamTrack, label) { return web_str(w->w, str_c(TRACK->label)); }

WEB_GET(MediaStreamTrack, enabled) { return js_bool(TRACK->enabled); }

WEB_SET(MediaStreamTrack, enabled) {
    TRACK->enabled = w->a[0].b;
    live_shut(TRACK->src, !TRACK->enabled);
    return JS_UNDEFINED;
}

WEB_GET(MediaStreamTrack, muted) { return js_bool(TRACK->muted); }

WEB_GET(MediaStreamTrack, readyState) {
    return web_str(w->w, TRACK->ended ? S("ended") : S("live"));
}

WEB_OP(MediaStreamTrack, stop) {
    web_track_end(w->w, TRACK);
    return JS_UNDEFINED;
}

/**
 * Make another track of what a track shows.
 * @param w (Web*)
 * @param t (Track*)
 * @return (Track*)
 */
static Track* track_clone(Web* w, Track* t) {
    Track* c       = web_track_new(w, t->video, t->src);
    c->what        = t->what;
    c->wish        = t->wish;
    c->constraints = t->constraints;
    c->muted       = t->muted;
    c->enabled     = t->enabled;
    live_shut(c->src, !c->enabled);
    memcpy(c->device, t->device, sizeof c->device);
    memcpy(c->label, t->label, sizeof c->label);
    LiveSource* own = NULL;
    if (t->what == PERM_SCREEN && !t->ended && live_behind(t->src))
        own = live_ref(live_behind(t->src));
    else if (t->what < PERM__N && !t->ended && w->page)
        own = page_record(w->page, &t->wish);
    if (own)
        live_refit(c->src, own, &(LiveFit){0});
    live_unref(own);
    if (t->ended)
        web_track_end(w, c);
    return c;
}

WEB_OP(MediaStreamTrack, clone) {
    Track* c = track_clone(w->w, TRACK);
    web_tell_capture(w->w);
    return SELF(c);
}

WEB_OP(MediaStreamTrack, getSettings) { return web_track_settings(w->w, TRACK); }

WEB_OP(MediaStreamTrack, getCapabilities) { return web_track_abilities(w->w, TRACK); }

WEB_OP(MediaStreamTrack, getConstraints) {
    return TRACK->constraints ? web_clone(w, w->w, TRACK->constraints, NULL, NULL)
                              : js_object(w->cx);
}

WEB_OP(MediaStreamTrack, applyConstraints) { return web_track_constrain(w, TRACK); }

#define STREAM ((Stream*)w->self)

/**
 * Return track i of a stream, or NULL past the end.
 * @param w (Web*)
 * @param s (const Stream*)
 * @param i (u32)
 * @return (Track*)
 */
Track* web_stream_track(Web* w, const Stream* s, u32 i) {
    return i < (u32)js_length(w->cx, s->tracks)
               ? web_unwrap(js_get_index(w->cx, s->tracks, i), WI_MediaStreamTrack)
               : NULL;
}

/**
 * Make an empty stream.
 * @param w (Web*)
 * @return (Stream*)
 */
Stream* web_stream_new(Web* w) {
    Stream* s    = web_obj_new(w, WI_MediaStream, sizeof *s);
    JSValue self = SELF(s);
    s->tracks    = js_array(w->cx, NULL, 0);
    web_media_id(s->id);
    HOLD(self);
    return s;
}

/**
 * Add a track to a stream unless it is there.
 * @param w (Web*)
 * @param s (Stream*)
 * @param t (Track*)
 * @return (void)
 */
void web_stream_add(Web* w, Stream* s, Track* t) {
    const Track* at;
    for (u32 i = 0; (at = web_stream_track(w, s, i)); i++)
        if (at == t)
            return;
    js_array_push(w->cx, s->tracks, SELF(t));
    av_live_changed(w, SELF(s));
}

/**
 * Take a track out of a stream.
 * @param w (Web*)
 * @param s (Stream*)
 * @param t (const Track*)
 * @return (void)
 */
void web_stream_remove(Web* w, Stream* s, const Track* t) {
    JSValue left = js_array(w->cx, NULL, 0);
    Track* at;
    for (u32 i = 0; (at = web_stream_track(w, s, i)); i++)
        if (at != t)
            js_array_push(w->cx, left, SELF(at));
    s->tracks = left;
    av_live_changed(w, SELF(s));
}

WEB_CTOR(MediaStream) {
    Stream* s = web_obj_new_ctor(w, sizeof *s);
    if (!s)
        return JS_EXCEPTION;
    s->tracks = js_array(w->cx, NULL, 0);
    web_media_id(s->id);
    Track* t;
    if (w->argc && w->a[0].kind == WT_IFACE)
        for (u32 i = 0; (t = web_stream_track(w->w, w->a[0].p, i)); i++)
            web_stream_add(w->w, s, t);
    else if (w->argc && w->a[0].kind == WT_SEQ)
        for (u32 i = 0; i < w->a[0].seq.n; i++)
            web_stream_add(w->w, s, w->a[0].seq.v[i].p);
    return SELF(s);
}

/**
 * List the tracks of a stream.
 * @param w (WCall*)
 * @param audio (bool)
 * @param video (bool)
 * @return (JSValue)
 */
static JSValue tracks_of(WCall* w, bool audio, bool video) {
    JSValue out = js_array(w->cx, NULL, 0);
    Track* t;
    for (u32 i = 0; (t = web_stream_track(w->w, STREAM, i)); i++)
        if (t->video ? video : audio)
            js_array_push(w->cx, out, SELF(t));
    return out;
}

WEB_GET(MediaStream, id) { return web_str(w->w, str_c(STREAM->id)); }

WEB_OP(MediaStream, getTracks) { return tracks_of(w, true, true); }

WEB_OP(MediaStream, getAudioTracks) { return tracks_of(w, true, false); }

WEB_OP(MediaStream, getVideoTracks) { return tracks_of(w, false, true); }

WEB_OP(MediaStream, getTrackById) {
    Track* t;
    for (u32 i = 0; (t = web_stream_track(w->w, STREAM, i)); i++)
        if (str_eq(str_c(t->id), w->a[0].s))
            return SELF(t);
    return JS_NULL;
}

WEB_GET(MediaStream, active) {
    const Track* t;
    for (u32 i = 0; (t = web_stream_track(w->w, STREAM, i)); i++)
        if (!t->ended)
            return JS_TRUE;
    return JS_FALSE;
}

WEB_OP(MediaStream, addTrack) {
    web_stream_add(w->w, STREAM, w->a[0].p);
    return JS_UNDEFINED;
}

WEB_OP(MediaStream, removeTrack) {
    web_stream_remove(w->w, STREAM, w->a[0].p);
    return JS_UNDEFINED;
}

WEB_OP(MediaStream, clone) {
    Stream* s = web_stream_new(w->w);
    Track* t;
    for (u32 i = 0; (t = web_stream_track(w->w, STREAM, i)); i++)
        js_array_push(w->cx, s->tracks, SELF(track_clone(w->w, t)));
    web_tell_capture(w->w);
    return SELF(s);
}

WEB_CTOR(MediaStreamTrackEvent) { return web_event_constructor(w); }
