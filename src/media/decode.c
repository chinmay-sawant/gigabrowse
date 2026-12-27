#include "play.h"
#include <pthread.h>
#include <time.h>

static const MediaPlatform* g_platform;
static bool g_silent;

/**
 * Say what the system brings; it is borrowed. Before any playback.
 * @param p (const MediaPlatform*)
 * @return (void)
 */
void media_set_platform(const MediaPlatform* p) { g_platform = p; }

/**
 * Return what the system brings, with NULL members for what it does not.
 * @return (const MediaPlatform*)
 */
const MediaPlatform* media_platform(void) {
    static const MediaPlatform none;
    return g_platform ? g_platform : &none;
}

/**
 * Let sound go nowhere from now on, or to the speakers again.
 * @param on (bool)
 * @return (void)
 */
void media_set_silent(bool on) { g_silent = on; }

/**
 * Tell whether sound goes nowhere.
 * @return (bool)
 */
bool media_silent(void) { return g_silent; }

/**
 * Tell whether this computer can decode a codec. Not for pages to know: media_can_play is.
 * @param c (MediaCodec)
 * @return (bool)
 */
bool media_can(MediaCodec c) {
    const MediaPlatform* p = media_platform();
    return c == CODEC_PCM || c == CODEC_VORBIS || (p->can && p->can(c));
}

/**
 * Add a reference to a picture and return it.
 * @param f (MediaFrame*)
 * @return (MediaFrame*)
 */
MediaFrame* media_frame_ref(MediaFrame* f) {
    if (f)
        __atomic_add_fetch(&f->refs, 1, __ATOMIC_RELAXED);
    return f;
}

/**
 * Drop a reference to a picture; NULL is allowed.
 * @param f (MediaFrame*)
 * @return (void)
 */
void media_frame_unref(MediaFrame* f) {
    if (f && !__atomic_sub_fetch(&f->refs, 1, __ATOMIC_ACQ_REL))
        f->release(f);
}

/**
 * Make a decoder for a track of sound; NULL when it cannot be decoded.
 * @param f (MediaFormat*)
 * @return (SoundDecoder*)
 */
SoundDecoder* sound_decoder_new(MediaFormat* f) {
    const MediaPlatform* p = media_platform();
    if (f->encrypted || f->channels < 1 || f->channels > 32)
        return NULL;
    const MediaElsewhere* away = f->codec == CODEC_VORBIS ? media_elsewhere() : NULL;
    void* native               = NULL;
    void* there                = away ? away->vorbis_open(buf_str(&f->config)) : NULL;
    Vorbis* vorbis             = NULL;
    if (f->codec == CODEC_VORBIS && !away)
        vorbis = vorbis_new(buf_str(&f->config));
    else if (f->codec != CODEC_PCM && p->audio_open)
        native = p->audio_open(f);
    if (f->codec != CODEC_PCM && !native && !vorbis && !there)
        return NULL;
    SoundDecoder* d = xcalloc(1, sizeof *d);
    d->fmt          = media_format_ref(f);
    d->native       = native;
    d->vorbis       = vorbis;
    d->away         = there ? away : NULL;
    d->there        = there;
    d->cap          = 8192;
    d->out          = xcalloc((size_t)d->cap, (size_t)f->channels * sizeof(f32));
    return d;
}

/**
 * Free a decoder; NULL is allowed.
 * @param d (SoundDecoder*)
 * @return (void)
 */
void sound_decoder_free(SoundDecoder* d) {
    if (!d)
        return;
    if (d->native)
        media_platform()->audio_close(d->native);
    if (d->away)
        d->away->vorbis_close(d->there);
    vorbis_free(d->vorbis);
    media_format_unref(d->fmt);
    free(d->out);
    free(d);
}

/**
 * Turn a sample of A-law or mu-law into a number from -1 to 1.
 * @param v (u8)
 * @param law (int) 1 or 2
 * @return (f32)
 */
static f32 expand(u8 v, int law) {
    v           = law == 1 ? v ^ 0x55 : (u8)~v;
    const int e = v >> 4 & 7, m = v & 15;
    int x;
    if (law == 1) {
        x = e ? (m * 2 + 33) << (e + 2) : (m * 2 + 1) << 3;
        return (v & 128 ? 1.f : -1.f) * (f32)x / 32768;
    }
    x = ((m * 2 + 33) << (e + 2)) - 132;
    return (v & 128 ? -1.f : 1.f) * (f32)x / 32768;
}

/**
 * Return a PCM sample as a number from -1 to 1.
 * @param p (const u8*)
 * @param f (const MediaFormat*)
 * @return (f32)
 */
static f32 sample(const u8* p, const MediaFormat* f) {
    const int n = f->bits / 8;
    if (f->law)
        return expand(*p, f->law);
    if (n == 1)
        return ((f32)*p - 128) / 128;
    const u64 v = f->big ? be(p, n) : le(p, n);
    if (f->floats) {
        union {
            u32 u;
            f32 f;
        } a = {.u = (u32)v};

        union {
            u64 u;
            f64 f;
        } b = {.u = v};

        const f32 x = n == 8 ? (f32)b.f : a.f;
        return isfinite(x) ? CLAMP(x, -8, 8) : 0;
    }
    return (f32)((f64)(i64)(v << (64 - f->bits)) / 9223372036854775808.0);
}

/**
 * Decode a packet; the samples are in d->out until the next call.
 * @param d (SoundDecoder*)
 * @param s (Str)
 * @return (int) frames, -1 when the packet is damaged
 */
int sound_decode(SoundDecoder* d, Str s) {
    const MediaFormat* f = d->fmt;
    if (f->codec != CODEC_PCM)
        return d->away     ? d->away->vorbis_decode(d->there, s, d->out, d->cap, d->fmt->channels)
               : d->vorbis ? vorbis_decode(d->vorbis, s, d->out, d->cap)
                           : media_platform()->audio_decode(d->native, s, d->out, d->cap);
    const int step = f->bits / 8, n = (int)MIN(s.n / (size_t)(step * f->channels), 1u << 24);
    if (n > d->cap) {
        d->cap = n;
        d->out = xreallocarray(d->out, (size_t)n, (size_t)f->channels * sizeof(f32));
    }
    for (int i = 0; i < n * f->channels; i++)
        d->out[i] = sample((const u8*)s.p + i * step, f);
    return n;
}

/**
 * Mix more than two channels down to two.
 * @param in (const f32*)
 * @param channels (int)
 * @param n (int) frames
 * @param out (f32*) may be in
 * @return (int) the channels in out, 1 or 2
 */
int sound_mix(const f32* in, int channels, int n, f32* out) {
    if (channels <= 2) {
        if (in != out)
            memcpy(out, in, (size_t)(n * channels) * sizeof *in);
        return channels;
    }
    for (int i = 0; i < n; i++, in += channels) {
        const f32 mid = channels == 4 ? 0 : in[2] * .7071f;
        f32 l = in[0] + mid, r = in[1] + mid;
        for (int c = channels == 4   ? 2
                     : channels == 3 ? 3
                     : channels == 5 ? 3
                                     : 4;
             c + 1 < channels; c += 2) {
            l += in[c] * .7071f;
            r += in[c + 1] * .7071f;
        }
        out[i * 2]     = CLAMP(l * .5f, -1, 1);
        out[i * 2 + 1] = CLAMP(r * .5f, -1, 1);
    }
    return 2;
}

typedef struct NullSink {
    pthread_t th;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    bool dead;
    int rate, channels;
    void (*pull)(void* ud, f32* out, int n);
    void* ud;
} NullSink;

/**
 * Wait on a condition for some milliseconds at most; the lock is held.
 * @param c (pthread_cond_t*)
 * @param m (pthread_mutex_t*)
 * @param ms (f64)
 * @return (void)
 */
static void wait_ms(pthread_cond_t* c, pthread_mutex_t* m, f64 ms) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    const f64 at = (f64)t.tv_nsec + ms * 1e6;
    t.tv_sec += (time_t)(at / 1e9);
    t.tv_nsec = (long)fmod(at, 1e9);
    pthread_cond_timedwait(c, m, &t);
}

/**
 * Take samples as fast as a real output would.
 * @param ud (void*)
 * @return (void*)
 */
static void* null_run(void* ud) {
    NullSink* s = ud;
    const int n = MAX(s->rate / 50, 1);
    f32* b      = xcalloc((size_t)(n * s->channels), sizeof *b);
    f64 due     = now_ms();
    pthread_mutex_lock(&s->lock);
    while (!s->dead) {
        const f64 now = now_ms();
        if (now < due) {
            wait_ms(&s->wake, &s->lock, due - now);
            continue;
        }
        due = MAX(due + 1000.0 * n / s->rate, now - 100);
        pthread_mutex_unlock(&s->lock);
        s->pull(s->ud, b, n);
        pthread_mutex_lock(&s->lock);
    }
    pthread_mutex_unlock(&s->lock);
    free(b);
    return NULL;
}

/**
 * Open an output that plays to nobody.
 * @param rate (int)
 * @param channels (int)
 * @param pull (void (*)(void* ud, f32* out, int n))
 * @param ud (void*)
 * @return (void*)
 */
void* null_sink_open(int rate, int channels, void (*pull)(void* ud, f32* out, int n), void* ud) {
    NullSink* s = xcalloc(1, sizeof *s);
    *s          = (NullSink){.rate = rate, .channels = channels, .pull = pull, .ud = ud};
    pthread_mutex_init(&s->lock, NULL);
    pthread_cond_init(&s->wake, NULL);
    if (pthread_create(&s->th, NULL, null_run, s)) {
        free(s);
        return NULL;
    }
    return s;
}

/**
 * Close it; pull does not run any more afterwards.
 * @param sink (void*)
 * @return (void)
 */
void null_sink_close(void* sink) {
    NullSink* s = sink;
    pthread_mutex_lock(&s->lock);
    s->dead = true;
    pthread_cond_signal(&s->wake);
    pthread_mutex_unlock(&s->lock);
    pthread_join(s->th, NULL);
    pthread_cond_destroy(&s->wake);
    pthread_mutex_destroy(&s->lock);
    free(s);
}

typedef struct Whole {
    Str s;
} Whole;

/**
 * MediaReader.read of bytes in memory.
 * @param ud (void*)
 * @param at (u64)
 * @param out (void*)
 * @param n (size_t)
 * @return (int)
 */
static int whole_read(void* ud, u64 at, void* out, size_t n) {
    const Whole* w = ud;
    if (at > w->s.n || n > w->s.n - at)
        return MEDIA_END;
    memcpy(out, w->s.p + at, n);
    return MEDIA_OK;
}

/**
 * MediaReader.size of bytes in memory.
 * @param ud (void*)
 * @return (u64)
 */
static u64 whole_size(void* ud) { return ((Whole*)ud)->s.n; }

/**
 * MediaReader.far of bytes in memory.
 * @param ud (void*)
 * @return (bool)
 */
static bool whole_far(void* ud) {
    UNUSED(ud);
    return true;
}

#define MAX_DECODED ((size_t)1 << 28)

/**
 * Decode all sound of a file.
 * @param file (Str)
 * @param out (f32**) interleaved samples, to be freed; NULL when it fails
 * @param rate (int*)
 * @param channels (int*)
 * @return (i64) frames, -1 when it holds no sound that can be decoded
 */
i64 media_decode_audio(Str file, f32** out, int* rate, int* channels) {
    Whole w          = {file};
    MediaDemuxer* d  = media_demux_new((MediaReader){&w, whole_read, whole_size, whole_far});
    SoundDecoder* sd = NULL;
    VEC(f32) all     = {0};
    MediaPacket p;
    int track = -1;
    *out      = NULL;
    while (media_demux_next(d, &p) == MEDIA_OK) {
        if (track < 0 && p.fmt->kind == MEDIA_AUDIO) {
            track     = p.track;
            sd        = sound_decoder_new(p.fmt);
            *rate     = p.fmt->rate;
            *channels = p.fmt->channels;
        }
        const int n = sd && p.track == track ? sound_decode(sd, str_n(p.data, p.n)) : 0;
        media_packet_free(&p);
        if (track >= 0 && !sd)
            break;
        if (n <= 0)
            continue;
        const size_t more = (size_t)(n * *channels);
        if (all.n + more > MAX_DECODED)
            break;
        vec_reserve(&all, all.n + more);
        memcpy(all.p + all.n, sd->out, more * sizeof(f32));
        all.n += more;
    }
    media_demux_free(d);
    if (!sd) {
        vec_free(&all);
        return -1;
    }
    sound_decoder_free(sd);
    *out = all.p;
    return (i64)(all.n / (size_t)*channels);
}
