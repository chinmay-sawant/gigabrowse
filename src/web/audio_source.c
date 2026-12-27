#include "webaudio.h"

#define SOURCE(I, create, fn)                                                                      \
    WEB_CTOR(I) { return new_source(w, web_obj_new_ctor(w, sizeof(AudioObj)), fn, true); }         \
    WEB_OP(BaseAudioContext, create) {                                                             \
        return new_source(w, web_obj_new(w->w, WI_##I, sizeof(AudioObj)), fn, false);              \
    }                                                                                              \
    WEB_CLASS(I, .trace = audio_obj_trace, .finalize = audio_obj_free);

typedef bool (*SourceFn)(WCall* w, AudioObj* o, AudioCtx* c, const WVal* d);

/**
 * Finish a new source.
 * @param w (WCall*)
 * @param o (AudioObj*) NULL: threw
 * @param fn (SourceFn)
 * @param ctor (bool) context and options are the arguments
 * @return (JSValue)
 */
static JSValue new_source(WCall* w, AudioObj* o, SourceFn fn, bool ctor) {
    if (!o)
        return JS_EXCEPTION;
    JSValue self  = SELF(o);
    const bool ok = fn(w, o, ctor ? w->a[0].p : CTX, ctor ? w->a[1].dict : NULL);
    HOLD(self);
    return ok ? self : JS_EXCEPTION;
}

/**
 * Give a parameter its value from the options, if there are any.
 * @param w (WCall*)
 * @param o (AudioObj*)
 * @param i (int)
 * @param d (const WVal*) the options or NULL
 * @param member (int)
 * @return (void)
 */
static void first(WCall* w, AudioObj* o, int i, const WVal* d, int member) {
    if (d && d[member].has)
        audio_param_first(w, o->params[i], (f32)d[member].d);
}

WEB_CLASS(AudioScheduledSourceNode, .trace = audio_obj_trace, .finalize = audio_obj_free);

/**
 * Start a source.
 * @param w (WCall*)
 * @param offset (f64)
 * @param duration (f64) below 0: all
 * @return (JSValue)
 */
static JSValue start(WCall* w, f64 offset, f64 duration) {
    AudioObj* o = AOBJ;
    if (o->started)
        return web_fail(w, "InvalidStateError", "It was started before.");
    if (w->a[0].d < 0)
        return web_range_error(w, "The time to start at (%g) is negative.", w->a[0].d);
    o->started = true;
    audio_start(o->n, w->a[0].d, offset, duration);
    if (o->c->state != CTX_CLOSED && !o->c->closing)
        audio_obj_busy(o, true);
    audio_ctx_nudge(o->c);
    return JS_UNDEFINED;
}

WEB_OP(AudioScheduledSourceNode, start) { return start(w, 0, -1); }

WEB_OP(AudioScheduledSourceNode, stop) {
    if (!AOBJ->started)
        return web_fail(w, "InvalidStateError", "It was not started.");
    if (w->a[0].d < 0)
        return web_range_error(w, "The time to stop at (%g) is negative.", w->a[0].d);
    audio_stop(AOBJ->n, w->a[0].d);
    return JS_UNDEFINED;
}

/**
 * ConstantSourceNode.
 * @param w (WCall*)
 * @param o (AudioObj*)
 * @param c (AudioCtx*)
 * @param d (const WVal*)
 * @return (bool)
 */
static bool make_constant(WCall* w, AudioObj* o, AudioCtx* c, const WVal* d) {
    audio_obj_init(w, o, c, &(AudioSpec){.kind = AUDIO_CONSTANT, .outputs = 1}, NULL);
    first(w, o, AUDIO_P_OFFSET, d, WD_ConstantSourceOptions_offset);
    return true;
}

SOURCE(ConstantSourceNode, createConstantSource, make_constant)

typedef struct WaveObj {
    WebObj o;
    JSValue ctx;
    AudioCtx* c;
    AudioWave* wave;
} WaveObj;

/**
 * Tracer of PeriodicWave.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void wave_trace(JSTracer* t, void* p) { js_trace(t, ((WaveObj*)p)->ctx); }

/**
 * Finalizer of PeriodicWave.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void wave_free(JSRuntime* rt, void* p) {
    UNUSED(rt);
    audio_wave_unref(((WaveObj*)p)->wave);
}

WEB_CLASS(PeriodicWave, .trace = wave_trace, .finalize = wave_free);

/**
 * Finish a PeriodicWave.
 * @param w (WCall*)
 * @param o (WaveObj*) NULL: threw
 * @param c (AudioCtx*)
 * @param re (const WVal*) either may be absent
 * @param im (const WVal*)
 * @param plain (bool) do not normalize
 * @return (JSValue)
 */
static JSValue make_wave(WCall* w, WaveObj* o, AudioCtx* c, const WVal* re, const WVal* im,
                         bool plain) {
    if (!o)
        return JS_EXCEPTION;
    JSValue self = SELF(o);
    const u32 n  = re->has ? re->seq.n : im->has ? im->seq.n : 2;
    if ((re->has && im->has && re->seq.n != im->seq.n) || n < 2)
        return web_fail(w, "IndexSizeError",
                        "real and imag must have the same length, of 2 at least.");
    f32 *a = xcalloc(n, sizeof *a), *b = xcalloc(n, sizeof *b);
    for (u32 i = 1; i < n; i++) {
        a[i] = re->has ? (f32)re->seq.v[i].d : 0;
        b[i] = im->has ? (f32)im->seq.v[i].d : re->has ? 0 : 1;
    }
    o->ctx  = SELF(c);
    o->c    = c;
    o->wave = audio_wave_new(c->rate, a, b, n, !plain);
    free(a);
    free(b);
    HOLD(self);
    return self;
}

WEB_CTOR(PeriodicWave) {
    const WVal* d = w->a[1].dict;
    return make_wave(w, web_obj_new_ctor(w, sizeof(WaveObj)), w->a[0].p,
                     &d[WD_PeriodicWaveOptions_real], &d[WD_PeriodicWaveOptions_imag],
                     d[WD_PeriodicWaveOptions_disableNormalization].b);
}

WEB_OP(BaseAudioContext, createPeriodicWave) {
    return make_wave(w, web_obj_new(w->w, WI_PeriodicWave, sizeof(WaveObj)), CTX, &w->a[0],
                     &w->a[1], w->a[2].dict[WD_PeriodicWaveConstraints_disableNormalization].b);
}

/**
 * Have an oscillator play a PeriodicWave.
 * @param w (WCall*)
 * @param o (AudioObj*)
 * @param p (const WaveObj*)
 * @return (bool) false: threw
 */
static bool put_wave(WCall* w, AudioObj* o, const WaveObj* p) {
    if (p->c != o->c) {
        web_fail(w, "InvalidAccessError", "The wave belongs to another audio context.");
        return false;
    }
    o->type = AUDIO_CUSTOM;
    audio_oscillator_wave(o->n, AUDIO_CUSTOM, p->wave);
    return true;
}

/**
 * OscillatorNode.
 * @param w (WCall*)
 * @param o (AudioObj*)
 * @param c (AudioCtx*)
 * @param d (const WVal*)
 * @return (bool)
 */
static bool make_oscillator(WCall* w, AudioObj* o, AudioCtx* c, const WVal* d) {
    if (!audio_obj_init(w, o, c, &(AudioSpec){.kind = AUDIO_OSCILLATOR, .outputs = 1}, d))
        return false;
    first(w, o, AUDIO_P_FREQUENCY, d, WD_OscillatorOptions_frequency);
    first(w, o, AUDIO_P_DETUNE, d, WD_OscillatorOptions_detune);
    const bool custom = d && d[WD_OscillatorOptions_periodicWave].has;
    if (custom)
        return put_wave(w, o, d[WD_OscillatorOptions_periodicWave].p);
    o->type = d ? d[WD_OscillatorOptions_type].e : AUDIO_SINE;
    if (o->type == AUDIO_CUSTOM) {
        web_fail(w, "InvalidStateError", "A custom wave needs a periodicWave.");
        return false;
    }
    if (o->type != AUDIO_SINE)
        audio_oscillator_wave(o->n, o->type, NULL);
    return true;
}

SOURCE(OscillatorNode, createOscillator, make_oscillator)

WEB_GET(OscillatorNode, type) {
    static const char* const names[] = {"sine", "square", "sawtooth", "triangle", "custom"};
    return web_str(w->w, str_c(names[AOBJ->type]));
}

WEB_SET(OscillatorNode, type) {
    if (w->a[0].e == AUDIO_CUSTOM)
        return web_fail(w, "InvalidStateError", "A custom wave is set with setPeriodicWave().");
    AOBJ->type = w->a[0].e;
    audio_oscillator_wave(AOBJ->n, AOBJ->type, NULL);
    return JS_UNDEFINED;
}

WEB_OP(OscillatorNode, setPeriodicWave) {
    return put_wave(w, AOBJ, w->a[0].p) ? JS_UNDEFINED : JS_EXCEPTION;
}

enum { V_FROM, V_TO };

/**
 * Tell the engine whether and where a buffer repeats.
 * @param o (AudioObj*)
 * @return (void)
 */
static void put_loop(AudioObj* o) { audio_buffer_loop(o->n, o->loop, o->v[V_FROM], o->v[V_TO]); }

/**
 * Give a source its buffer.
 * @param w (Web*)
 * @param o (AudioObj*)
 * @param buffer (JSValue) or null
 * @return (void)
 */
static void put_buffer(Web* w, AudioObj* o, JSValue buffer) {
    AudioData* d = audio_buffer_take(w, buffer);
    o->thing     = d ? buffer : JS_NULL;
    o->stopped |= d != NULL;
    audio_buffer_set(o->n, d);
    audio_data_unref(d);
}

/**
 * AudioBufferSourceNode.
 * @param w (WCall*)
 * @param o (AudioObj*)
 * @param c (AudioCtx*)
 * @param d (const WVal*)
 * @return (bool)
 */
static bool make_buffer(WCall* w, AudioObj* o, AudioCtx* c, const WVal* d) {
    audio_obj_init(w, o, c, &(AudioSpec){.kind = AUDIO_BUFFER, .outputs = 1}, NULL);
    o->thing = JS_NULL;
    if (!d)
        return true;
    first(w, o, AUDIO_P_RATE, d, WD_AudioBufferSourceOptions_playbackRate);
    first(w, o, AUDIO_P_BDETUNE, d, WD_AudioBufferSourceOptions_detune);
    o->loop      = d[WD_AudioBufferSourceOptions_loop].b;
    o->v[V_FROM] = d[WD_AudioBufferSourceOptions_loopStart].d;
    o->v[V_TO]   = d[WD_AudioBufferSourceOptions_loopEnd].d;
    put_loop(o);
    if (d[WD_AudioBufferSourceOptions_buffer].has)
        put_buffer(w->w, o, d[WD_AudioBufferSourceOptions_buffer].v);
    return true;
}

SOURCE(AudioBufferSourceNode, createBufferSource, make_buffer)

WEB_GET(AudioBufferSourceNode, buffer) { return AOBJ->thing; }

WEB_SET(AudioBufferSourceNode, buffer) {
    if (js_is_object(w->a[0].v) && AOBJ->stopped)
        return web_fail(w, "InvalidStateError", "It has had a buffer before.");
    put_buffer(w->w, AOBJ, w->a[0].v);
    return JS_UNDEFINED;
}

WEB_GET(AudioBufferSourceNode, loop) { return js_bool(AOBJ->loop); }

WEB_SET(AudioBufferSourceNode, loop) {
    AOBJ->loop = w->a[0].b;
    put_loop(AOBJ);
    return JS_UNDEFINED;
}

WEB_GET(AudioBufferSourceNode, loopStart) { return js_number(AOBJ->v[V_FROM]); }

WEB_SET(AudioBufferSourceNode, loopStart) {
    AOBJ->v[V_FROM] = w->a[0].d;
    put_loop(AOBJ);
    return JS_UNDEFINED;
}

WEB_GET(AudioBufferSourceNode, loopEnd) { return js_number(AOBJ->v[V_TO]); }

WEB_SET(AudioBufferSourceNode, loopEnd) {
    AOBJ->v[V_TO] = w->a[0].d;
    put_loop(AOBJ);
    return JS_UNDEFINED;
}

WEB_OP(AudioBufferSourceNode, start) {
    const bool offset = w->argc > 1 && w->a[1].has, duration = w->argc > 2 && w->a[2].has;
    const f64 from = offset ? w->a[1].d : 0, len = duration ? w->a[2].d : -1;
    if (!AOBJ->started && (from < 0 || (duration && len < 0)))
        return web_range_error(w, "Offset (%g) and duration (%g) may not be negative.", from, len);
    if (!AOBJ->started && js_is_object(AOBJ->thing))
        put_buffer(w->w, AOBJ, AOBJ->thing);
    return start(w, from, len);
}
