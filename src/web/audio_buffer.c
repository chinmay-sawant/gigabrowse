#include "webaudio.h"
#include <pthread.h>

typedef struct BufferObj {
    WebObj o;
    AudioData* data;
    JSValue views;
} BufferObj;

#define BUFFER ((BufferObj*)w->self)

/**
 * Tracer of AudioBuffer.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void buffer_trace(JSTracer* t, void* p) { js_trace(t, ((BufferObj*)p)->views); }

/**
 * Finalizer of AudioBuffer.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void buffer_free(JSRuntime* rt, void* p) {
    UNUSED(rt);
    audio_data_unref(((BufferObj*)p)->data);
}

WEB_CLASS(AudioBuffer, .trace = buffer_trace, .finalize = buffer_free);

/**
 * Tell whether contexts and buffers can have a sample rate.
 * @param rate (f64)
 * @return (bool)
 */
bool audio_rate_ok(f64 rate) { return rate >= AUDIO_RATE_MIN && rate <= AUDIO_RATE_MAX; }

/**
 * Return a new Float32Array.
 * @param w (Web*)
 * @param v (const f32*) copied; NULL: zeros
 * @param n (size_t)
 * @return (JSValue)
 */
JSValue audio_floats(Web* w, const f32* v, size_t n) {
    JSValue b = js_arraybuffer(w->cx, v, n * sizeof *v);
    return js_is_exception(b) ? b : js_typed_array(w->cx, JS_F32, b, 0, n);
}

/**
 * Return the numbers in a Float32Array.
 * @param v (JSValue)
 * @param n (size_t*) 0 when it is something else or detached
 * @return (f32*) valid until script runs
 */
f32* audio_view(JSValue v, size_t* n) {
    u8* p = NULL;
    JSArrayType type;
    size_t bytes = 0;
    if (!js_buffer_bytes(v, &p, &bytes, &type, NULL) || type != JS_F32)
        bytes = 0;
    *n = bytes / sizeof(f32);
    return (f32*)(void*)p;
}

/**
 * Give a buffer its samples, and tell the garbage collector how much it would free with it.
 * @param w (Web*)
 * @param b (BufferObj*)
 * @param d (AudioData*) taken over
 * @return (void)
 */
static void give(Web* w, BufferObj* b, AudioData* d) {
    b->data = d;
    js_external(w->rt->rt, (size_t)d->channels * d->n * sizeof(f32));
}

/**
 * Return an AudioBuffer with samples.
 * @param w (Web*)
 * @param d (AudioData*) taken
 * @return (JSValue)
 */
JSValue audio_buffer_js(Web* w, AudioData* d) {
    BufferObj* b = web_obj_new(w, WI_AudioBuffer, sizeof *b);
    give(w, b, d);
    return SELF(b);
}

/**
 * Return what is in an AudioBuffer now; what script writes later does not change it.
 * @param w (Web*)
 * @param buffer (JSValue) null gives NULL
 * @return (AudioData*) a reference
 */
AudioData* audio_buffer_take(Web* w, JSValue buffer) {
    BufferObj* b = web_unwrap(buffer, WI_AudioBuffer);
    if (!b)
        return NULL;
    AudioData* d = b->data;
    AudioData* n = NULL;
    for (int c = 0; b->views && c < d->channels; c++) {
        size_t len;
        const JSValue view = js_get_index(w->cx, b->views, (u32)c);
        const f32* v       = audio_view(view, &len);
        const f32* old     = d->v + (size_t)c * d->n;
        if (js_is_undefined(view) || (len == d->n && !memcmp(v, old, len * sizeof *v)))
            continue;
        if (len != d->n) {
            audio_data_unref(n);
            return audio_data_new(d->channels, 0, d->rate);
        }
        if (!n) {
            n = audio_data_new(d->channels, d->n, d->rate);
            memcpy(n->v, d->v, (size_t)d->channels * d->n * sizeof *v);
        }
        memcpy(n->v + (size_t)c * d->n, v, len * sizeof *v);
    }
    if (n) {
        audio_data_unref(d);
        b->data = n;
    }
    HOLD(buffer);
    return audio_data_ref(b->data);
}

/**
 * Check and make the samples of a buffer.
 * @param w (WCall*)
 * @param channels (u32)
 * @param length (u32)
 * @param rate (f64)
 * @return (AudioData*) NULL: threw
 */
static AudioData* checked(WCall* w, u32 channels, u32 length, f64 rate) {
    if (!channels || channels > AUDIO_CHANNELS || !length || !audio_rate_ok(rate) ||
        (u64)channels * length * sizeof(f32) > AUDIO_BYTES_MAX) {
        web_fail(w, "NotSupportedError",
                 "%u channels of %u frames at a rate of %g are more or less than there can be.",
                 channels, length, rate);
        return NULL;
    }
    return audio_data_new((int)channels, length, (f32)rate);
}

WEB_CTOR(AudioBuffer) {
    const WVal* d = w->a[0].dict;
    AudioData* data =
        checked(w, d[WD_AudioBufferOptions_numberOfChannels].u, d[WD_AudioBufferOptions_length].u,
                d[WD_AudioBufferOptions_sampleRate].d);
    BufferObj* b = data ? web_obj_new_ctor(w, sizeof *b) : NULL;
    if (!b) {
        audio_data_unref(data);
        return JS_EXCEPTION;
    }
    give(w->w, b, data);
    return SELF(b);
}

WEB_OP(BaseAudioContext, createBuffer) {
    AudioData* d = checked(w, w->a[0].u, w->a[1].u, w->a[2].d);
    return d ? audio_buffer_js(w->w, d) : JS_EXCEPTION;
}

WEB_GET(AudioBuffer, sampleRate) { return js_number(BUFFER->data->rate); }

WEB_GET(AudioBuffer, length) { return js_number((f64)BUFFER->data->n); }

WEB_GET(AudioBuffer, duration) { return js_number((f64)BUFFER->data->n / (f64)BUFFER->data->rate); }

WEB_GET(AudioBuffer, numberOfChannels) { return js_int(BUFFER->data->channels); }

/**
 * Return the array of a channel that script may write to.
 * @param w (WCall*)
 * @param b (BufferObj*)
 * @param c (u32) must be there
 * @return (JSValue)
 */
static JSValue view_of(WCall* w, BufferObj* b, u32 c) {
    if (!b->views) {
        b->views = js_array(w->cx, NULL, 0);
        for (int i = 0; i < b->data->channels; i++)
            js_array_push(w->cx, b->views, JS_UNDEFINED);
    }
    JSValue v = js_get_index(w->cx, b->views, c);
    if (!js_is_undefined(v))
        return v;
    v = audio_floats(w->w, b->data->v + (size_t)c * b->data->n, b->data->n);
    if (!js_is_exception(v))
        js_set_index(w->cx, b->views, c, v);
    return v;
}

/**
 * Tell whether a buffer has a channel.
 * @param w (WCall*)
 * @param c (u32)
 * @return (bool) false: threw
 */
static bool has_channel(WCall* w, u32 c) {
    if (c < (u32)BUFFER->data->channels)
        return true;
    web_fail(w, "IndexSizeError", "The channel (%u) is not one of the %d of the buffer.", c,
             BUFFER->data->channels);
    return false;
}

WEB_OP(AudioBuffer, getChannelData) {
    return has_channel(w, w->a[0].u) ? view_of(w, BUFFER, w->a[0].u) : JS_EXCEPTION;
}

/**
 * Copy between an array and a channel.
 * @param w (WCall*)
 * @param into (bool) into the channel
 * @return (JSValue)
 */
static JSValue copy(WCall* w, bool into) {
    const u32 at = w->a[2].u;
    if (!has_channel(w, w->a[1].u))
        return JS_EXCEPTION;
    const JSValue view = view_of(w, BUFFER, w->a[1].u);
    if (js_is_exception(view))
        return view;
    size_t n, len;
    f32 *other = audio_view(w->a[0].v, &n), *own = audio_view(view, &len);
    if (at < len && n)
        memmove(into ? own + at : other, into ? other : own + at, MIN(n, len - at) * sizeof *own);
    HOLD(view);
    return JS_UNDEFINED;
}

WEB_OP(AudioBuffer, copyFromChannel) { return copy(w, false); }

WEB_OP(AudioBuffer, copyToChannel) { return copy(w, true); }

enum { DECODERS = 3 };

typedef struct Job {
    AudioLink* l;
    u64 id;
    f64 rate;
    Str file;
} Job;

static struct {
    pthread_mutex_t lock;
    VEC(Job*) q;
    int threads;
} pool = {.lock = PTHREAD_MUTEX_INITIALIZER};

/**
 * A file was decoded, or could not be.
 * @param c (AudioCtx*)
 * @param id (u64)
 * @param data (void*) AudioData or NULL
 * @return (void)
 */
static void decoded(AudioCtx* c, u64 id, void* data) {
    Web* w        = c->t.o.w;
    AudioDecode d = {0};
    for (size_t i = 0; i < c->decodes.n; i++)
        if (c->decodes.p[i].id == id) {
            d = c->decodes.p[i];
            vec_remove(&c->decodes, i);
            break;
        }
    if (!d.id)
        return;
    web_background(w, -1);
    audio_ctx_keep(c);
    const JSValue v =
        data ? audio_buffer_js(w, audio_data_ref(data))
             : web_dom_exception(w, S("EncodingError"), S("Unable to decode audio data"));
    (data ? js_resolve : js_reject)(w->cx, d.promise, v);
    const JSValue fn = data ? d.ok : d.bad;
    if (js_is_function(fn))
        web_call_report(w, fn, JS_UNDEFINED, 1, &v);
    HOLD(v);
    HOLD(fn);
}

/**
 * Drop a reference to samples.
 * @param d (void*)
 * @return (void)
 */
static void data_drop(void* d) { audio_data_unref(d); }

/**
 * Decode a file and tell its context.
 * @param j (Job*) freed
 * @return (void)
 */
static void decode(Job* j) {
    f32* v   = NULL;
    int rate = 0, channels = 0;
    const i64 n   = media_decode_audio(j->file, &v, &rate, &channels);
    AudioData* d  = NULL;
    const bool ok = n > 0 && rate > 0 && channels > 0 && channels <= AUDIO_CHANNELS &&
                    (f64)n * j->rate / rate * channels * sizeof(f32) < (f64)AUDIO_BYTES_MAX;
    if (ok)
        d = audio_resample(v, channels, (size_t)n, rate, j->rate);
    free(v);
    free((char*)j->file.p);
    audio_tell(j->l, decoded, j->id, d, data_drop);
    audio_link_unref(j->l);
    free(j);
}

/**
 * A thread that decodes until nothing is left.
 * @param ud (void*)
 * @return (void*)
 */
static void* decoder(void* ud) {
    UNUSED(ud);
    pthread_mutex_lock(&pool.lock);
    while (pool.q.n) {
        Job* j = pool.q.p[0];
        vec_remove(&pool.q, 0);
        pthread_mutex_unlock(&pool.lock);
        decode(j);
        pthread_mutex_lock(&pool.lock);
    }
    pool.threads--;
    pthread_mutex_unlock(&pool.lock);
    return NULL;
}

/**
 * Have a file decoded.
 * @param j (Job*) taken
 * @return (void)
 */
static void queue(Job* j) {
    pthread_t th;
    pthread_mutex_lock(&pool.lock);
    vec_push(&pool.q, j);
    if (pool.threads < DECODERS && !pthread_create(&th, NULL, decoder, NULL)) {
        pthread_detach(th);
        pool.threads++;
    }
    const bool none = !pool.threads;
    pthread_mutex_unlock(&pool.lock);
    if (none) {
        pthread_mutex_lock(&pool.lock);
        pool.threads++;
        pthread_mutex_unlock(&pool.lock);
        decoder(NULL);
    }
}

WEB_OP(BaseAudioContext, decodeAudioData) {
    AudioCtx* c = CTX;
    u8* p       = NULL;
    size_t n    = 0;
    JSArrayType type;
    if (!audio_ctx_alive(w, c))
        return JS_EXCEPTION;
    const JSValue file = w->a[0].v;
    if (!js_buffer_bytes(file, &p, &n, &type, NULL)) {
        const JSValue e =
            web_dom_exception(w->w, S("DataCloneError"), S("The ArrayBuffer is detached already."));
        if (w->argc > 2 && js_is_function(w->a[2].v))
            web_call_report(w->w, w->a[2].v, JS_UNDEFINED, 1, &e);
        return web_rejected(w->w, e);
    }
    Job* j = xmalloc(sizeof *j);
    *j     = (Job){audio_link_ref(c->link), ++c->ids, c->rate, {str_dupz(str_n((char*)p, n)), n}};
    js_detach_arraybuffer(w->cx, file);
    AudioDecode d = {.id = j->id, .promise = js_promise_new(w->cx)};
    d.ok          = w->argc > 1 ? w->a[1].v : 0;
    d.bad         = w->argc > 2 ? w->a[2].v : 0;
    vec_push(&c->decodes, d);
    web_background(w->w, 1);
    audio_ctx_keep(c);
    queue(j);
    return d.promise;
}
