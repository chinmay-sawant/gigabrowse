#include "canvas.h"
#include "tracks.h"

#define CAPTURE ((CanvasTrack*)w->self)

typedef struct CanvasTrack {
    Track t;
    JSValue canvas;
    LiveSource* out;
    f64 gap;
    f64 next;
    bool due, wanted;
} CanvasTrack;

static const char tracks_key;

/**
 * Tracer of CanvasCaptureMediaStreamTrack.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void capture_trace(JSTracer* t, void* p) {
    web_track_trace(t, p);
    js_trace(t, ((CanvasTrack*)p)->canvas);
}

/**
 * Finalizer of CanvasCaptureMediaStreamTrack.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void capture_done(JSRuntime* rt, void* p) {
    web_track_done(rt, p);
    live_unref(((CanvasTrack*)p)->out);
}

WEB_CLASS(CanvasCaptureMediaStreamTrack, .trace = capture_trace, .finalize = capture_done);

/**
 * Return the tracks that show a canvas.
 * @param e (Element*)
 * @return (JSValue*) an array, or 0 inside
 */
static JSValue* tracks_of(Element* e) {
    return web_same(web_of_node(&e->n), &e->n, WI_HTMLCanvasElement, &tracks_key);
}

/**
 * Tell whether a canvas has been captured.
 * @param canvas (Element*)
 * @return (bool)
 */
bool canvas_captured(Element* canvas) { return *tracks_of(canvas) != 0; }

/**
 * Task: put what the canvas shows into a track. Pixels that script may not read stay out of it.
 * @param w (Web*)
 * @param data (JSValue) the track
 * @param ud (void*)
 * @return (void)
 */
static void take(Web* w, JSValue data, void* ud) {
    CanvasTrack* t = OP(data);
    Element* e     = (Element*)web_unwrap_node(t->canvas);
    CanvasCtx* c   = e ? canvas_ctx(e) : NULL;
    t->due         = false;
    UNUSED(ud);
    if (c)
        ctx_sync(c);
    if (t->t.ended || !c || !c->s || !c->clean)
        return;
    Surface* s = surface_copy(c->s, 0, 0, c->s->w, c->s->h);
    if (!s)
        return;
    t->wanted     = false;
    t->next       = now_ms() + (isfinite(t->gap) ? t->gap : 0);
    MediaFrame* f = live_frame_new(s, now_ms() / 1000);
    live_picture(t->out, f);
    media_frame_unref(f);
}

/**
 * Have a picture taken for a track, unless it waits for script to ask.
 * @param w (Web*)
 * @param t (CanvasTrack*)
 * @return (void)
 */
static void take_soon(Web* w, CanvasTrack* t) {
    if (t->due || t->t.ended || (!t->wanted && !isfinite(t->gap)))
        return;
    t->due = true;
    web_post_task(w, take, SELF(t), NULL, MAX(t->next - now_ms(), 0));
}

/**
 * The bitmap of a canvas has changed: its tracks get a picture once script is done.
 * @param canvas (Element*)
 * @return (void)
 */
void canvas_capture_soon(Element* canvas) {
    Web* w           = web_of_node(&canvas->n);
    const JSValue of = *tracks_of(canvas);
    for (u32 i = 0; of && i < (u32)js_length(w->cx, of); i++)
        take_soon(w, OP(js_get_index(w->cx, of, i)));
}

WEB_OP(HTMLCanvasElement, captureStream) {
    CanvasCtx* c = canvas_ctx(ELEM);
    Web* own     = web_of_node(&ELEM->n);
    const f64 hz = w->a[0].has ? w->a[0].d : NAN;
    if (hz < 0)
        return web_fail(w, "NotSupportedError", "The frame rate is negative.");
    if (c && !c->clean)
        return web_fail(w, "SecurityError", "The canvas is not origin-clean.");
    LiveSource* out = live_new(MEDIA_VIDEO, NULL, NULL);
    CanvasTrack* t =
        (CanvasTrack*)web_track_of(own, WI_CanvasCaptureMediaStreamTrack, sizeof *t, true, out);
    t->out      = out;
    t->canvas   = w->this_val;
    t->gap      = isnan(hz) ? 0 : hz > 0 ? 1000 / hz : INFINITY;
    t->wanted   = true;
    JSValue* of = tracks_of(ELEM);
    if (!*of)
        *of = js_array(own->cx, NULL, 0);
    js_array_push(own->cx, *of, SELF(t));
    if (c)
        c->captured = true;
    take_soon(own, t);
    Stream* s = web_stream_new(own);
    web_stream_add(own, s, &t->t);
    return SELF(s);
}

WEB_GET(CanvasCaptureMediaStreamTrack, canvas) { return CAPTURE->canvas; }

WEB_OP(CanvasCaptureMediaStreamTrack, requestFrame) {
    CAPTURE->wanted = true;
    take_soon(w->w, CAPTURE);
    return JS_UNDEFINED;
}
