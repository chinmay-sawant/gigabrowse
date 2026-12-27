#include "webaudio.h"
#include "livemedia.h"
#include <pthread.h>

typedef struct Script {
    atomic_int refs;
    AudioLink* link;
    u64 id;
    bool offline;
    int size, nin, nout;
    int at;
    f32 *in, *out;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    f32* next;
    bool have, waits;
} Script;

typedef struct Piece {
    Script* s;
    f64 time;
    AudioData* in;
} Piece;

/**
 * Drop a reference.
 * @param p (void*) Script
 * @return (void)
 */
static void script_unref(void* p) {
    Script* s = p;
    if (atomic_fetch_sub(&s->refs, 1) != 1)
        return;
    audio_link_unref(s->link);
    pthread_mutex_destroy(&s->lock);
    pthread_cond_destroy(&s->wake);
    free(s->in);
    free(s->out);
    free(s->next);
    free(s);
}

/**
 * Script is done with a piece, or nobody took it.
 * @param p (void*) Piece
 * @return (void)
 */
static void piece_free(void* p) {
    Piece* k = p;
    pthread_mutex_lock(&k->s->lock);
    k->s->waits = false;
    pthread_cond_signal(&k->s->wake);
    pthread_mutex_unlock(&k->s->lock);
    audio_data_unref(k->in);
    script_unref(k->s);
    free(k);
}

/**
 * Fire audioprocess and take what script has made.
 * @param c (AudioCtx*)
 * @param id (u64)
 * @param data (void*) Piece
 * @return (void)
 */
static void script_call(AudioCtx* c, u64 id, void* data) {
    Piece* k    = data;
    Script* s   = k->s;
    Web* w      = c->t.o.w;
    AudioObj* o = audio_ctx_find(c, id);
    if (!o || c->closing)
        return;
    JSValue self = SELF(o), in = JS_NULL, out = JS_NULL;
    if (s->nin)
        in = audio_buffer_js(w, audio_data_ref(k->in));
    if (s->nout)
        out = audio_buffer_js(w, audio_data_new(s->nout, (size_t)s->size, c->rate));
    WebEvent* e = web_event_new(w, WI_AudioProcessingEvent, S("audioprocess"), (EventInit){0});
    web_event_set(e, "playbackTime", js_number(k->time));
    web_event_set(e, "inputBuffer", in);
    web_event_set(e, "outputBuffer", out);
    web_dispatch(w, self, e);
    AudioData* d = audio_buffer_take(w, out);
    if (d && d->n == (size_t)s->size) {
        pthread_mutex_lock(&s->lock);
        memcpy(s->next, d->v, (size_t)s->nout * (size_t)s->size * sizeof(f32));
        s->have = true;
        pthread_mutex_unlock(&s->lock);
    }
    audio_data_unref(d);
    HOLD(in);
    HOLD(out);
    HOLD(self);
}

/**
 * Give a full buffer to script and take the one it made before. A page that is too slow misses
 * one; without speakers it is waited for.
 * @param s (Script*)
 * @param frame (u64) that follows the buffer
 * @return (void)
 */
static void script_turn(Script* s, u64 frame) {
    const size_t bytes = (size_t)s->nout * (size_t)s->size * sizeof(f32);
    const f32 rate     = audio_graph_rate(s->link->g);
    pthread_mutex_lock(&s->lock);
    if (s->have)
        memcpy(s->out, s->next, bytes);
    else
        memset(s->out, 0, bytes);
    s->have         = false;
    const bool late = s->waits;
    s->waits        = true;
    pthread_mutex_unlock(&s->lock);
    if (late)
        return;
    Piece* k = xmalloc(sizeof *k);
    atomic_fetch_add(&s->refs, 1);
    *k = (Piece){s, (f64)(frame + (u64)s->size) / rate,
                 audio_data_new(MAX(s->nin, 1), (size_t)s->size, rate)};
    if (s->nin)
        memcpy(k->in->v, s->in, (size_t)s->nin * (size_t)s->size * sizeof(f32));
    audio_tell(s->link, script_call, s->id, k, piece_free);
    pthread_mutex_lock(&s->lock);
    while (s->offline && s->waits)
        pthread_cond_wait(&s->wake, &s->lock);
    pthread_mutex_unlock(&s->lock);
}

/**
 * AudioHook.run of a ScriptProcessorNode.
 * @param ud (void*)
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @param out (AudioBus*)
 * @return (int)
 */
static int script_run(void* ud, AudioNode* n, const AudioBus* const* in, AudioBus* out) {
    Script* s = ud;
    UNUSED(n);
    for (int c = 0; c < s->nin; c++) {
        f32* to = s->in + c * s->size + s->at;
        if (c < in[0]->channels && !in[0]->silent)
            memcpy(to, in[0]->v[c], AUDIO_BLOCK * sizeof(f32));
        else
            memset(to, 0, AUDIO_BLOCK * sizeof(f32));
    }
    for (int c = 0; c < s->nout; c++)
        memcpy(out[0].v[c], s->out + c * s->size + s->at, AUDIO_BLOCK * sizeof(f32));
    out[0].silent = !s->nout;
    s->at += AUDIO_BLOCK;
    if (s->at == s->size) {
        s->at = 0;
        script_turn(s, audio_graph_frame(s->link->g) + AUDIO_BLOCK);
    }
    return AUDIO_GOES;
}

WEB_CLASS(ScriptProcessorNode, .trace = audio_obj_trace, .finalize = audio_obj_free);

WEB_OP(BaseAudioContext, createScriptProcessor) {
    AudioCtx* c    = CTX;
    const u32 size = w->a[0].u ? w->a[0].u : 2048, nin = w->a[1].u, nout = w->a[2].u;
    if (size < 256 || size > 16384 || size & (size - 1))
        return web_fail(w, "IndexSizeError",
                        "The buffer size (%u) is not a power of 2 from 256 to 16384.", size);
    if (nin > AUDIO_CHANNELS || nout > AUDIO_CHANNELS || (!nin && !nout))
        return web_fail(w, "IndexSizeError", "There can be 0 to %d channels, not %u and %u.",
                        AUDIO_CHANNELS, nin, nout);
    if (!audio_ctx_alive(w, c))
        return JS_EXCEPTION;
    AudioObj* o  = web_obj_new(w->w, WI_ScriptProcessorNode, sizeof *o);
    JSValue self = SELF(o);
    Script* s    = xcalloc(1, sizeof *s);
    *s           = (Script){.refs    = 1,
                            .link    = audio_link_ref(c->link),
                            .id      = c->ids + 1,
                            .offline = c->offline,
                            .size    = (int)size,
                            .nin     = (int)nin,
                            .nout    = (int)nout};
    s->in        = xcalloc((size_t)nin * size + 1, sizeof(f32));
    s->out       = xcalloc((size_t)nout * size + 1, sizeof(f32));
    s->next      = xcalloc((size_t)nout * size + 1, sizeof(f32));
    pthread_mutex_init(&s->lock, NULL);
    pthread_cond_init(&s->wake, NULL);
    const int channels = (int)MAX(nout, 1);
    audio_obj_init(
        w, o, c,
        &(AudioSpec){.kind         = AUDIO_HOOK,
                     .inputs       = 1,
                     .outputs      = 1,
                     .channels     = (int)MAX(nin, 1),
                     .mode         = AUDIO_EXPLICIT,
                     .out_channels = &channels,
                     .hook = {.run = script_run, .free = script_unref, .ud = s, .source = true}},
        NULL);
    o->type = (int)size;
    audio_obj_busy(o, true);
    return self;
}

WEB_GET(ScriptProcessorNode, bufferSize) { return js_int(AOBJ->type); }

typedef struct Outside {
    MediaTap* tap;
    AudioTail* tail;
    int zeros;
} Outside;

/**
 * AudioHook.free of the nodes that play something.
 * @param ud (void*) Outside
 * @return (void)
 */
static void outside_free(void* ud) {
    Outside* o = ud;
    media_tap_unref(o->tap);
    audio_tail_free(o->tail);
    free(o);
}

/**
 * AudioHook.run of the nodes that play something. After a second of nothing they count as silent.
 * @param ud (void*) Outside
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @param out (AudioBus*)
 * @return (int)
 */
static int outside_run(void* ud, AudioNode* n, const AudioBus* const* in, AudioBus* out) {
    Outside* o   = ud;
    f32 any      = 0;
    int channels = out[0].channels;
    UNUSED(n);
    UNUSED(in);
    if (o->tap)
        channels = media_tap_read(o->tap, out[0].v, AUDIO_BLOCK);
    else if (!o->tail || !audio_tail_read(o->tail, out[0].v, channels, AUDIO_BLOCK))
        channels = 0;
    if (!channels)
        return AUDIO_RESTS;
    out[0].channels = channels;
    for (int c = 0; c < channels; c++)
        for (int i = 0; i < AUDIO_BLOCK; i++)
            any += fabsf(out[0].v[c][i]);
    o->zeros      = any == 0 ? MIN(o->zeros + 1, 1000) : 0;
    out[0].silent = o->zeros > 375;
    return out[0].silent ? AUDIO_RESTS : AUDIO_GOES;
}

WEB_CLASS(MediaElementAudioSourceNode, .trace = audio_obj_trace, .finalize = audio_obj_free);

/**
 * Finish a node that is a source of two channels.
 * @param w (WCall*)
 * @param o (AudioObj*)
 * @param c (AudioCtx*)
 * @param from (Outside)
 * @param thing (JSValue) that it plays
 * @return (JSValue)
 */
static JSValue outside_source(WCall* w, AudioObj* o, AudioCtx* c, Outside from, JSValue thing) {
    static const int two = 2;
    Outside* my          = xmalloc(sizeof *my);
    *my                  = from;
    JSValue self         = SELF(o);
    audio_obj_init(
        w, o, c,
        &(AudioSpec){.kind         = AUDIO_HOOK,
                     .outputs      = 1,
                     .out_channels = &two,
                     .hook = {.run = outside_run, .free = outside_free, .ud = my, .source = true}},
        NULL);
    o->thing = thing;
    audio_obj_busy(o, true);
    return self;
}

/**
 * Have an element play into a context.
 * @param w (WCall*)
 * @param o (AudioObj*) NULL: threw
 * @param c (AudioCtx*)
 * @param el (JSValue)
 * @return (JSValue)
 */
static JSValue element_source(WCall* w, AudioObj* o, AudioCtx* c, JSValue el) {
    if (!o || !audio_ctx_alive(w, c))
        return JS_EXCEPTION;
    MediaTap* t = web_av_tap(w->w, (Element*)web_unwrap_node(el), c->rate);
    if (!t)
        return web_fail(w, "InvalidStateError",
                        "The element is connected to a MediaElementAudioSourceNode already.");
    return outside_source(w, o, c, (Outside){.tap = media_tap_ref(t)}, el);
}

WEB_CTOR(MediaElementAudioSourceNode) {
    return element_source(w, web_obj_new_ctor(w, sizeof(AudioObj)), w->a[0].p,
                          w->a[1].dict[WD_MediaElementAudioSourceOptions_mediaElement].v);
}

WEB_OP(AudioContext, createMediaElementSource) {
    return element_source(w, web_obj_new(w->w, WI_MediaElementAudioSourceNode, sizeof(AudioObj)),
                          CTX, w->a[0].v);
}

WEB_GET(MediaElementAudioSourceNode, mediaElement) { return AOBJ->thing; }

WEB_CLASS(MediaStreamAudioSourceNode, .trace = audio_obj_trace, .finalize = audio_obj_free);
WEB_CLASS(MediaStreamTrackAudioSourceNode, .trace = audio_obj_trace, .finalize = audio_obj_free);

/**
 * Play a stream or a track into a context.
 * @param w (WCall*)
 * @param o (AudioObj*) NULL: threw
 * @param c (AudioCtx*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue stream_source(WCall* w, AudioObj* o, AudioCtx* c, JSValue v) {
    bool any;
    if (!o || !audio_ctx_alive(w, c))
        return JS_EXCEPTION;
    AudioPipe* p = web_track_pipe(w->w, v, &any);
    if (!any)
        return web_fail(w, "InvalidStateError", "There is no track of sound.");
    return outside_source(w, o, c, (Outside){.tail = p ? audio_tail_new(p, c->rate) : NULL}, v);
}

WEB_CTOR(MediaStreamAudioSourceNode) {
    return stream_source(w, web_obj_new_ctor(w, sizeof(AudioObj)), w->a[0].p,
                         w->a[1].dict[WD_MediaStreamAudioSourceOptions_mediaStream].v);
}

WEB_OP(AudioContext, createMediaStreamSource) {
    return stream_source(w, web_obj_new(w->w, WI_MediaStreamAudioSourceNode, sizeof(AudioObj)), CTX,
                         w->a[0].v);
}

WEB_GET(MediaStreamAudioSourceNode, mediaStream) { return AOBJ->thing; }

WEB_CTOR(MediaStreamTrackAudioSourceNode) {
    return stream_source(w, web_obj_new_ctor(w, sizeof(AudioObj)), w->a[0].p,
                         w->a[1].dict[WD_MediaStreamTrackAudioSourceOptions_mediaStreamTrack].v);
}

WEB_OP(AudioContext, createMediaStreamTrackSource) {
    return stream_source(w, web_obj_new(w->w, WI_MediaStreamTrackAudioSourceNode, sizeof(AudioObj)),
                         CTX, w->a[0].v);
}

typedef struct Sink {
    LiveSource* to;
    AudioPipe* p;
    AudioTail* tail;
    f64 step, owed;
} Sink;

/**
 * AudioHook.run of a MediaStreamAudioDestinationNode.
 * @param ud (void*) Sink
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @param out (AudioBus*)
 * @return (int)
 */
static int pipe_run(void* ud, AudioNode* n, const AudioBus* const* in, AudioBus* out) {
    static const f32 none[AUDIO_BLOCK];
    const f32* v[AUDIO_CHANNELS] = {none};
    UNUSED(n);
    UNUSED(out);
    for (int c = 0; c < in[0]->channels && !in[0]->silent; c++)
        v[c] = in[0]->v[c];
    Sink* s = ud;
    audio_pipe_write(s->p, v, in[0]->silent ? 1 : in[0]->channels, AUDIO_BLOCK);
    for (s->owed += s->step; s->owed >= 1;) {
        const int k = (int)MIN(s->owed, AUDIO_BLOCK);
        f32 side[2][AUDIO_BLOCK], pcm[AUDIO_BLOCK * 2];
        audio_tail_read(s->tail, (f32* const[]){side[0], side[1]}, 2, k);
        for (int i = 0; i < k * 2; i++)
            pcm[i] = side[i & 1][i / 2];
        live_sound(s->to, pcm, k, 2);
        s->owed -= k;
    }
    return AUDIO_RESTS;
}

/**
 * AudioHook.free of a MediaStreamAudioDestinationNode.
 * @param ud (void*)
 * @return (void)
 */
static void pipe_free(void* ud) {
    Sink* s = ud;
    audio_tail_free(s->tail);
    audio_pipe_unref(s->p);
    live_unref(s->to);
    free(s);
}

WEB_CLASS(MediaStreamAudioDestinationNode, .trace = audio_obj_trace, .finalize = audio_obj_free);

/**
 * Finish a MediaStreamAudioDestinationNode.
 * @param w (WCall*)
 * @param o (AudioObj*) NULL: threw
 * @param c (AudioCtx*)
 * @param d (const WVal*)
 * @return (JSValue)
 */
static JSValue stream_dest(WCall* w, AudioObj* o, AudioCtx* c, const WVal* d) {
    if (!o || !audio_ctx_alive(w, c))
        return JS_EXCEPTION;
    JSValue self     = SELF(o);
    Sink* p          = xcalloc(1, sizeof *p);
    p->to            = live_new(MEDIA_AUDIO, NULL, NULL);
    p->p             = audio_pipe_new(2, c->rate);
    p->tail          = audio_tail_new(p->p, LIVE_RATE);
    p->step          = AUDIO_BLOCK * (f64)LIVE_RATE / c->rate;
    LiveSource* made = live_ref(p->to);
    if (!audio_obj_init(w, o, c,
                        &(AudioSpec){.kind   = AUDIO_HOOK,
                                     .inputs = 1,
                                     .mode   = AUDIO_EXPLICIT,
                                     .hook   = {.run = pipe_run, .free = pipe_free, .ud = p}},
                        d)) {
        pipe_free(p);
        live_unref(made);
        return JS_EXCEPTION;
    }
    o->thing = web_audio_stream(w->w, made);
    live_unref(made);
    audio_obj_busy(o, true);
    return self;
}

WEB_CTOR(MediaStreamAudioDestinationNode) {
    return stream_dest(w, web_obj_new_ctor(w, sizeof(AudioObj)), w->a[0].p, w->a[1].dict);
}

WEB_OP(AudioContext, createMediaStreamDestination) {
    return stream_dest(w, web_obj_new(w->w, WI_MediaStreamAudioDestinationNode, sizeof(AudioObj)),
                       CTX, NULL);
}

WEB_GET(MediaStreamAudioDestinationNode, stream) { return AOBJ->thing; }
