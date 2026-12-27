#include "internal.h"

/**
 * Return silence to be filled.
 * @param channels (int)
 * @param n (size_t) samples in each
 * @param rate (f32)
 * @return (AudioData*)
 */
AudioData* audio_data_new(int channels, size_t n, f32 rate) {
    if (n > (SIZE_MAX / 64) / sizeof(f32))
        panic("audio_data_new: too long");
    AudioData* d = xcalloc(1, sizeof *d + (size_t)channels * n * sizeof(f32));
    *d           = (AudioData){.refs = 1, .channels = channels, .n = n, .rate = rate};
    return d;
}

/**
 * Add a reference.
 * @param d (AudioData*) may be NULL
 * @return (AudioData*)
 */
AudioData* audio_data_ref(AudioData* d) {
    if (d)
        __atomic_add_fetch(&d->refs, 1, __ATOMIC_RELAXED);
    return d;
}

/**
 * Drop a reference.
 * @param d (AudioData*) may be NULL
 * @return (void)
 */
void audio_data_unref(AudioData* d) {
    if (d && !__atomic_sub_fetch(&d->refs, 1, __ATOMIC_ACQ_REL))
        free(d);
}

enum { WIDE = 16, PHASES = 1024 };

struct AudioRate {
    f64 step, pos;
    int channels, taps, phases;
    f32* rows;
    f32* mem;
    size_t n, cap;
};

/**
 * Return how many places between two samples come up when one rate becomes another.
 * @param from (f64)
 * @param to (f64)
 * @return (int)
 */
static int phases_of(f64 from, f64 to) {
    if (from != floor(from) || to != floor(to) || from > 1e9 || to > 1e9)
        return PHASES;
    u64 a = (u64)from, b = (u64)to;
    while (b) {
        const u64 r = a % b;
        a           = b;
        b           = r;
    }
    const u64 n = (u64)to / a;
    return n <= PHASES ? (int)n : PHASES;
}

/**
 * Make something that changes the rate of sound.
 * @param from (f64)
 * @param to (f64)
 * @param channels (int)
 * @return (AudioRate*)
 */
AudioRate* audio_rate_new(f64 from, f64 to, int channels) {
    AudioRate* r  = xcalloc(1, sizeof *r);
    const f64 cut = from > to ? to / from : 1;
    r->step       = from / to;
    r->channels   = channels;
    r->phases     = phases_of(from, to);
    r->taps       = 2 * (int)ceil(WIDE / MAX(cut, 1.0 / 256));
    r->taps       = (r->taps + 3) / 4 * 4;
    r->rows       = xcalloc((size_t)r->taps * (size_t)r->phases, sizeof *r->rows);
    const int mid = r->taps / 2 - 1;
    for (int p = 0; p < r->phases; p++) {
        f64 sum  = 0;
        f64* row = xcalloc((size_t)r->taps, sizeof *row);
        for (int i = 0; i < r->taps; i++) {
            const f64 x = (i - mid - (f64)p / r->phases), t = x / (r->taps / 2);
            const f64 w =
                fabs(t) < 1 ? 0.42 + 0.5 * audio_cos(PI * t) + 0.08 * audio_cos(2 * PI * t) : 0;
            row[i] = (x == 0 ? 1 : audio_sin(PI * x * cut) / (PI * x * cut)) * w;
            if (cut == 1 && !p && i != mid)
                row[i] = 0;
            sum += row[i];
        }
        for (int i = 0; i < r->taps; i++)
            r->rows[p * r->taps + i] = (f32)(row[i] / sum);
        free(row);
    }
    r->n   = (size_t)mid;
    r->pos = mid;
    r->cap = (size_t)mid + 1024;
    r->mem = xcalloc(r->cap * (size_t)channels, sizeof *r->mem);
    return r;
}

/**
 * Free it.
 * @param r (AudioRate*) may be NULL
 * @return (void)
 */
void audio_rate_free(AudioRate* r) {
    if (!r)
        return;
    free(r->rows);
    free(r->mem);
    free(r);
}

/**
 * Return how many frames have to go in before the next ones can come out.
 * @param r (const AudioRate*)
 * @param out_n (size_t)
 * @return (size_t)
 */
size_t audio_rate_needs(const AudioRate* r, size_t out_n) {
    if (!out_n)
        return 0;
    const size_t last = (size_t)(r->pos + (f64)(out_n - 1) * r->step + 1) + (size_t)r->taps / 2 + 1;
    return last > r->n ? last - r->n : 0;
}

/**
 * Return a weighted sum of samples of one channel.
 * @param w (const f32* restrict)
 * @param v (const f32* restrict)
 * @param taps (int) a multiple of 4
 * @param step (int) channels
 * @return (f32)
 */
static f32 weigh(const f32* restrict w, const f32* restrict v, int taps, int step) {
    f32 a = 0, b = 0, c = 0, d = 0;
    for (int i = 0; i < taps; i += 4) {
        a += w[i] * v[i * step];
        b += w[i + 1] * v[(i + 1) * step];
        c += w[i + 2] * v[(i + 2) * step];
        d += w[i + 3] * v[(i + 3) * step];
    }
    return (a + b) + (c + d);
}

/**
 * Change the rate of the next piece.
 * @param r (AudioRate*)
 * @param in (const f32*) interleaved; NULL: silence
 * @param n (size_t) at least audio_rate_needs(r, out_n)
 * @param out (f32*)
 * @param out_n (size_t)
 * @return (void)
 */
void audio_rate_run(AudioRate* r, const f32* in, size_t n, f32* out, size_t out_n) {
    const size_t c = (size_t)r->channels;
    if (r->n + n > r->cap) {
        r->cap = (r->n + n) * 2;
        r->mem = xreallocarray(r->mem, r->cap * c, sizeof *r->mem);
    }
    if (in)
        memcpy(r->mem + r->n * c, in, n * c * sizeof *in);
    else
        memset(r->mem + r->n * c, 0, n * c * sizeof *r->mem);
    r->n += n;
    for (size_t i = 0; i < out_n; i++) {
        const f64 at = r->pos + (f64)i * r->step;
        size_t k     = (size_t)at;
        int phase    = (int)((at - (f64)k) * r->phases + 0.5);
        if (phase == r->phases) {
            phase = 0;
            k++;
        }
        const f32* v = r->mem + (k + 1 - (size_t)r->taps / 2) * c;
        for (size_t j = 0; j < c; j++)
            out[i * c + j] = weigh(r->rows + phase * r->taps, v + j, r->taps, r->channels);
    }
    r->pos += (f64)out_n * r->step;
    const size_t half = (size_t)r->taps / 2;
    const size_t gone = MIN((size_t)r->pos + 1 > half ? (size_t)r->pos + 1 - half : 0, r->n);
    memmove(r->mem, r->mem + gone * c, (r->n - gone) * c * sizeof *r->mem);
    r->n -= gone;
    r->pos -= (f64)gone;
}

/**
 * Bring a whole sound to another rate.
 * @param in (const f32*) interleaved
 * @param channels (int)
 * @param n (size_t)
 * @param from (f64)
 * @param to (f64)
 * @return (AudioData*) of the rate `to`
 */
AudioData* audio_resample(const f32* in, int channels, size_t n, f64 from, f64 to) {
    const size_t c = (size_t)channels, total = from == to ? n : (size_t)ceil((f64)n * to / from);
    AudioData* d = audio_data_new(channels, total, (f32)to);
    if (from == to) {
        for (size_t j = 0; j < c; j++)
            for (size_t i = 0; i < n; i++)
                d->v[j * n + i] = in[i * c + j];
        return d;
    }
    AudioRate* r = audio_rate_new(from, to, channels);
    f32* piece   = xcalloc(4096 * c, sizeof *piece);
    f32* pad     = NULL;
    size_t used  = 0;
    for (size_t at = 0; at < total; at += 4096) {
        const size_t want = MIN(total - at, 4096), needs = audio_rate_needs(r, want);
        const size_t have = MIN(needs, n - used);
        pad               = xreallocarray(pad, needs * c + 1, sizeof *pad);
        memcpy(pad, in + used * c, have * c * sizeof *pad);
        memset(pad + have * c, 0, (needs - have) * c * sizeof *pad);
        used += have;
        audio_rate_run(r, pad, needs, piece, want);
        for (size_t j = 0; j < c; j++)
            for (size_t i = 0; i < want; i++)
                d->v[j * total + at + i] = piece[i * c + j];
    }
    free(pad);
    free(piece);
    audio_rate_free(r);
    return d;
}

struct AudioPipe {
    atomic_int refs;
    AudioPipe* of;
    atomic_bool mute, over;
    pthread_mutex_t lock;
    f32 rate;
    int channels;
    size_t len;
    u64 written;
    f32* ring;
};

struct AudioTail {
    AudioPipe* from;
    AudioPipe* p;
    AudioRate* rate;
    u64 at;
    bool runs;
    f32* in;
    size_t cap;
};

/**
 * Make a pipe that holds half a second.
 * @param channels (int)
 * @param rate (f32)
 * @return (AudioPipe*)
 */
AudioPipe* audio_pipe_new(int channels, f32 rate) {
    AudioPipe* p = xcalloc(1, sizeof *p);
    p->refs      = 1;
    p->rate      = rate;
    p->channels  = channels;
    p->len       = (size_t)(rate / 2) + 1;
    p->ring      = xcalloc(p->len * (size_t)channels, sizeof *p->ring);
    pthread_mutex_init(&p->lock, NULL);
    return p;
}

/**
 * Return another end of a pipe, which is muted on its own.
 * @param p (AudioPipe*)
 * @return (AudioPipe*)
 */
AudioPipe* audio_pipe_branch(AudioPipe* p) {
    AudioPipe* b = xcalloc(1, sizeof *b);
    b->refs      = 1;
    b->of        = audio_pipe_ref(p->of ? p->of : p);
    return b;
}

/**
 * Add a reference.
 * @param p (AudioPipe*)
 * @return (AudioPipe*)
 */
AudioPipe* audio_pipe_ref(AudioPipe* p) {
    atomic_fetch_add(&p->refs, 1);
    return p;
}

/**
 * Drop a reference.
 * @param p (AudioPipe*) may be NULL
 * @return (void)
 */
void audio_pipe_unref(AudioPipe* p) {
    if (!p || atomic_fetch_sub(&p->refs, 1) != 1)
        return;
    if (p->of)
        audio_pipe_unref(p->of);
    else
        pthread_mutex_destroy(&p->lock);
    free(p->ring);
    free(p);
}

/**
 * Have readers get silence, or the sound again.
 * @param p (AudioPipe*)
 * @param on (bool)
 * @return (void)
 */
void audio_pipe_mute(AudioPipe* p, bool on) { atomic_store(&p->mute, on); }

/**
 * Nothing comes any more for the readers of this end.
 * @param p (AudioPipe*)
 * @return (void)
 */
void audio_pipe_end(AudioPipe* p) { atomic_store(&p->over, true); }

/**
 * Put sound into a pipe.
 * @param p (AudioPipe*)
 * @param in (const f32* const*)
 * @param channels (int) fewer than the pipe has: the last one fills the rest
 * @param n (int)
 * @return (void)
 */
void audio_pipe_write(AudioPipe* p, const f32* const* in, int channels, int n) {
    pthread_mutex_lock(&p->lock);
    for (int i = 0; i < n; i++)
        for (int c = 0; c < p->channels; c++)
            p->ring[(p->written + (u64)i) % p->len * (size_t)p->channels + (size_t)c] =
                in[MIN(c, channels - 1)][i];
    p->written += (u64)n;
    pthread_mutex_unlock(&p->lock);
}

/**
 * Begin to read a pipe at what is written next.
 * @param p (AudioPipe*)
 * @param rate (f32) in which it is wanted
 * @return (AudioTail*)
 */
AudioTail* audio_tail_new(AudioPipe* p, f32 rate) {
    AudioTail* t = xcalloc(1, sizeof *t);
    t->from      = audio_pipe_ref(p);
    p            = p->of ? p->of : p;
    t->p         = p;
    t->rate      = audio_rate_new(p->rate, rate, p->channels);
    pthread_mutex_lock(&p->lock);
    t->at = p->written;
    pthread_mutex_unlock(&p->lock);
    return t;
}

/**
 * Read no more.
 * @param t (AudioTail*) may be NULL
 * @return (void)
 */
void audio_tail_free(AudioTail* t) {
    if (!t)
        return;
    audio_pipe_unref(t->from);
    audio_rate_free(t->rate);
    free(t->in);
    free(t);
}

/**
 * Take the next sound out of a pipe. One that ran dry is waited for until a little has gathered.
 * @param t (AudioTail*)
 * @param out (f32* const*)
 * @param channels (int)
 * @param n (int) at most AUDIO_BLOCK
 * @return (bool) false: it is over
 */
bool audio_tail_read(AudioTail* t, f32* const* out, int channels, int n) {
    AudioPipe* p       = t->p;
    const size_t needs = audio_rate_needs(t->rate, (size_t)n), c = (size_t)p->channels;
    f32 mix[N * AUDIO_CHANNELS];
    if (atomic_load(&t->from->over))
        return false;
    if (needs > t->cap) {
        t->cap = needs * 2;
        t->in  = xreallocarray(t->in, t->cap * c, sizeof *t->in);
    }
    pthread_mutex_lock(&p->lock);
    const u64 have = p->written - t->at;
    if (have > p->len / 2)
        t->at = p->written - MIN(p->written, (u64)(p->rate * 0.02));
    if (!t->runs && have >= needs + (u64)(p->rate * 0.01))
        t->runs = true;
    if (t->runs && p->written - t->at < needs)
        t->runs = false;
    for (size_t i = 0; t->runs && i < needs; i++)
        memcpy(t->in + i * c, p->ring + (t->at + i) % p->len * c, c * sizeof *t->in);
    t->at += t->runs ? needs : 0;
    const bool runs = t->runs;
    pthread_mutex_unlock(&p->lock);
    audio_rate_run(t->rate, runs && !atomic_load(&t->from->mute) ? t->in : NULL, needs, mix,
                   (size_t)n);
    for (int j = 0; j < channels; j++)
        for (int i = 0; i < n; i++)
            out[j][i] = mix[(size_t)i * c + MIN((size_t)j, c - 1)];
    return true;
}
