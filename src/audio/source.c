#include "internal.h"

/**
 * Return a time as a number of frames; what is a frame but for rounding is that frame.
 * @param t (f64)
 * @param rate (f64)
 * @return (f64)
 */
static f64 frames_at(f64 t, f64 rate) {
    const f64 x = t * rate, near = floor(x + 0.5);
    return fabs(x - near) < 1e-6 * MAX(1, near * 1e-6) ? near : x;
}

/**
 * Return the part of this block in which a source sounds.
 * @param n (AudioNode*)
 * @param to (int*) the frame after it
 * @return (int) AUDIO_BLOCK: not in this block
 */
int source_span(AudioNode* n, int* to) {
    const f64 at = (f64)atomic_load(&n->g->frame), rate = n->g->rate;
    if (!n->started || n->over)
        return N;
    const f64 a = ceil(frames_at(n->from, rate)) - at;
    const f64 b = isfinite(n->until) ? ceil(frames_at(n->until, rate)) - at : N;
    *to         = (int)CLAMP(b, 0, N);
    return a >= *to ? N : (int)MAX(a, 0);
}

/**
 * A source has come to its end: tell the owner, once.
 * @param n (AudioNode*)
 * @return (void)
 */
void source_over(AudioNode* n) {
    if (n->over)
        return;
    n->over = true;
    graph_tell(n->g, AUDIO_ENDED, n->ud);
}

/**
 * End a source whose time is up with this block.
 * @param n (AudioNode*)
 * @return (void)
 */
static void check_end(AudioNode* n) {
    if (n->started && frames_at(n->until, n->g->rate) <= (f64)(atomic_load(&n->g->frame) + N))
        source_over(n);
}

/**
 * ConstantSourceNode: its offset.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void constant_run(AudioNode* n, const AudioBus* const* in) {
    int to;
    const int from = source_span(n, &to);
    UNUSED(in);
    if (from == N)
        node_silent(n, 0);
    else {
        f32* v = node_out(n, 0, 1)->v[0];
        for (int i = 0; i < N; i++)
            v[i] = i < from || i >= to ? 0 : n->p[0].v[n->p[0].same ? 0 : i];
    }
    check_end(n);
}

#define FLOAT_MAX 3.4028234663852885981e+38f
#define DETUNE 153600.f

const Ops constant_ops = {
    .nparams = 1, .ranges = {{1, -FLOAT_MAX, FLOAT_MAX, false}}, .run = constant_run};

enum { TABLE = 4096, RANGES = 36 };

struct AudioWave {
    atomic_int refs;
    f32 rate;
    f32* v;
};

/**
 * Build the tables of a wave.
 * @param rate (f32) of the context
 * @param re (const f32*) cosines; the first does not count
 * @param im (const f32*) sines
 * @param n (size_t)
 * @param normalize (bool) the largest value becomes 1
 * @return (AudioWave*)
 */
AudioWave* audio_wave_new(f32 rate, const f32* re, const f32* im, size_t n, bool normalize) {
    const AudioFft* f = audio_fft(TABLE);
    AudioWave* w      = xcalloc(1, sizeof *w);
    f64 *a = xcalloc(TABLE, sizeof *a), *b = xcalloc(TABLE, sizeof *b), scale = 1;
    w->refs = 1;
    w->rate = rate;
    w->v    = xcalloc((size_t)TABLE * RANGES, sizeof *w->v);
    for (int r = 0; r < RANGES; r++) {
        const f64 most = floor(TABLE / 2 * audio_pow(2, -r / 3.0));
        memset(a, 0, TABLE * sizeof *a);
        memset(b, 0, TABLE * sizeof *b);
        for (size_t k = 1; k < n && k < TABLE / 2 && (f64)k <= most; k++) {
            a[k] = re[k];
            b[k] = -im[k];
        }
        audio_fft_run(f, a, b, true);
        if (!r && normalize) {
            f64 top = 0;
            for (int i = 0; i < TABLE; i++)
                top = MAX(top, fabs(a[i]));
            scale = top > 0 ? 1 / top : 1;
        }
        for (int i = 0; i < TABLE; i++)
            w->v[r * TABLE + i] = (f32)(a[i] * scale);
    }
    free(a);
    free(b);
    return w;
}

/**
 * Drop a reference to a wave; NULL is allowed.
 * @param w (AudioWave*)
 * @return (void)
 */
void audio_wave_unref(AudioWave* w) {
    if (!w || atomic_fetch_sub(&w->refs, 1) != 1)
        return;
    free(w->v);
    free(w);
}

/**
 * Return the tables of a square, sawtooth or triangle, which nodes of the same rate share.
 * @param type (int)
 * @param rate (f32)
 * @return (AudioWave*) a reference
 */
static AudioWave* known_wave(int type, f32 rate) {
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static AudioWave* have[12];
    static u8 types[ARRAY_LEN(have)];
    static size_t next;
    AudioWave* w = NULL;
    pthread_mutex_lock(&lock);
    for (size_t i = 0; i < ARRAY_LEN(have) && !w; i++)
        if (have[i] && have[i]->rate == rate && types[i] == type)
            w = have[i];
    if (!w) {
        f32 *im = xcalloc(TABLE / 2, sizeof *im), *re = xcalloc(TABLE / 2, sizeof *re);
        for (int k = 1; k < TABLE / 2; k++) {
            const f64 q = 2 / (k * PI);
            if (type == AUDIO_SAWTOOTH)
                im[k] = (f32)(k & 1 ? q : -q);
            else if (type == AUDIO_SQUARE)
                im[k] = (f32)(k & 1 ? 2 * q : 0);
            else
                im[k] = (f32)(k & 1 ? 2 * q * q * (k & 2 ? -1 : 1) : 0);
        }
        w = audio_wave_new(rate, re, im, TABLE / 2, true);
        free(re);
        free(im);
        audio_wave_unref(have[next]);
        have[next]  = w;
        types[next] = (u8)type;
        next        = (next + 1) % ARRAY_LEN(have);
    }
    atomic_fetch_add(&w->refs, 1);
    pthread_mutex_unlock(&lock);
    return w;
}

typedef struct Oscillator {
    AudioWave* wave;
    f64 phase;
    bool begun;
} Oscillator;

/**
 * Command: another wave.
 * @param c (Command*)
 * @return (void)
 */
static void do_wave(Command* c) {
    Oscillator* o = c->a->my;
    audio_wave_unref(o->wave);
    o->wave = c->mem;
}

/**
 * Say what an oscillator plays.
 * @param n (AudioNode*)
 * @param type (int)
 * @param w (AudioWave*) of AUDIO_CUSTOM
 * @return (void)
 */
void audio_oscillator_wave(AudioNode* n, int type, AudioWave* w) {
    if (type == AUDIO_CUSTOM)
        atomic_fetch_add(&w->refs, 1);
    else
        w = type == AUDIO_SINE ? NULL : known_wave(type, n->g->rate);
    graph_do(n->g, (Command){.run = do_wave, .a = n, .mem = w});
}

/**
 * Return a sample of a table between its places.
 * @param t (const f32*)
 * @param phase (f64) 0 to 1
 * @return (f64)
 */
static f64 look(const f32* t, f64 phase) {
    const f64 at = phase * TABLE;
    const int i  = (int)at;
    const f64 x = at - i, a = t[(i - 1) & (TABLE - 1)], b = t[i & (TABLE - 1)],
              c = t[(i + 1) & (TABLE - 1)], d = t[(i + 2) & (TABLE - 1)];
    return b + x * ((c - a / 3 - b / 2 - d / 6) +
                    x * ((a + c) / 2 - b + x * ((d - a) / 6 + (b - c) / 2)));
}

typedef struct Pitch {
    const f32 *full, *thin;
    f64 mix;
} Pitch;

/**
 * Choose the tables for a frequency: no partial may lie above half the sample rate.
 * @param w (const AudioWave*)
 * @param f (f64) not negative
 * @return (Pitch)
 */
static Pitch pitch_of(const AudioWave* w, f64 f) {
    const f64 lowest = w->rate / (f64)TABLE;
    f64 r            = f > 0 ? 1 + 3 * audio_log(f / lowest) / 0.69314718055994530942 : 0;
    r                = CLAMP(r, 0, RANGES - 1);
    const int i      = (int)r;
    return (Pitch){w->v + i * TABLE, w->v + MIN(i + 1, RANGES - 1) * TABLE, r - i};
}

/**
 * OscillatorNode.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void oscillator_run(AudioNode* n, const AudioBus* const* in) {
    Oscillator* o = n->my;
    int to;
    const int from  = source_span(n, &to);
    const f64 rate  = n->g->rate;
    const bool same = n->p[0].same && n->p[1].same;
    UNUSED(in);
    if (from == N) {
        node_silent(n, 0);
        check_end(n);
        return;
    }
    f32* v  = node_out(n, 0, 1)->v[0];
    f64 f   = 0;
    Pitch p = {0};
    for (int i = 0; i < N; i++) {
        if (i < from || i >= to) {
            v[i] = 0;
            continue;
        }
        if (!same || i == from) {
            const f64 d = n->p[1].v[n->p[1].same ? 0 : i];
            f           = n->p[0].v[n->p[0].same ? 0 : i];
            f           = d == 0 ? f : f * audio_pow(2, d / 1200);
            if (!(fabs(f) < rate))
                f = rate;
            if (o->wave)
                p = pitch_of(o->wave, fabs(f));
        }
        if (!o->begun) {
            o->begun      = true;
            const f64 due = frames_at(n->from, rate);
            o->phase      = ((f64)atomic_load(&n->g->frame) + i - due) * f / rate;
            o->phase -= floor(o->phase);
        }
        if (fabs(f) >= rate / 2)
            v[i] = 0;
        else if (o->wave)
            v[i] = (f32)(look(p.full, o->phase) * (1 - p.mix) + look(p.thin, o->phase) * p.mix);
        else
            v[i] = (f32)audio_sin(2 * PI * o->phase);
        o->phase += f / rate;
        o->phase -= floor(o->phase);
    }
    check_end(n);
}

/**
 * Free the wave of an oscillator.
 * @param n (AudioNode*)
 * @return (void)
 */
static void oscillator_free(AudioNode* n) { audio_wave_unref(((Oscillator*)n->my)->wave); }

const Ops oscillator_ops = {
    .nparams = 2,
    .ranges  = {{440, -FLOAT_MAX, FLOAT_MAX, false}, {0, -DETUNE, DETUNE, false}},
    .size    = sizeof(Oscillator),
    .run     = oscillator_run,
    .free    = oscillator_free};

typedef struct Player {
    AudioData* data;
    bool loop, begun, entered;
    f64 loop_from, loop_to;
    f64 offset, duration;
    f64 at, played;
} Player;

/**
 * Command: start a source.
 * @param c (Command*)
 * @return (void)
 */
static void do_start(Command* c) {
    AudioNode* n = c->a;
    n->started   = true;
    n->from      = MAX(c->x, (f64)atomic_load(&n->g->frame) / n->g->rate);
    if (n->kind == AUDIO_BUFFER) {
        Player* p   = n->my;
        p->offset   = c->y;
        p->duration = c->z;
    }
}

/**
 * Start a source, once.
 * @param n (AudioNode*)
 * @param when (f64)
 * @param offset (f64) buffers only
 * @param duration (f64) buffers only; below 0: to the end
 * @return (void)
 */
void audio_start(AudioNode* n, f64 when, f64 offset, f64 duration) {
    graph_do(n->g, (Command){.run = do_start, .a = n, .x = when, .y = offset, .z = duration});
}

/**
 * Command: stop a source.
 * @param c (Command*)
 * @return (void)
 */
static void do_stop(Command* c) {
    c->a->until = MAX(c->x, (f64)atomic_load(&c->a->g->frame) / c->a->g->rate);
}

/**
 * Stop a source at a time.
 * @param n (AudioNode*)
 * @param when (f64)
 * @return (void)
 */
void audio_stop(AudioNode* n, f64 when) {
    graph_do(n->g, (Command){.run = do_stop, .a = n, .x = when});
}

/**
 * Command: another buffer.
 * @param c (Command*)
 * @return (void)
 */
static void do_buffer(Command* c) {
    Player* p = c->a->my;
    audio_data_unref(p->data);
    p->data = c->mem;
}

/**
 * Say what a source plays.
 * @param n (AudioNode*)
 * @param d (AudioData*) NULL: nothing
 * @return (void)
 */
void audio_buffer_set(AudioNode* n, AudioData* d) {
    graph_do(n->g, (Command){.run = do_buffer, .a = n, .mem = audio_data_ref(d)});
}

/**
 * Command: other loop points.
 * @param c (Command*)
 * @return (void)
 */
static void do_loop(Command* c) {
    Player* p = c->a->my;
    if (p->loop && !c->i)
        p->entered = false;
    p->loop      = c->i;
    p->loop_from = c->x;
    p->loop_to   = c->y;
}

/**
 * Say whether and where a buffer repeats.
 * @param n (AudioNode*)
 * @param on (bool)
 * @param from (f64)
 * @param to (f64) 0 with from 0: all of it
 * @return (void)
 */
void audio_buffer_loop(AudioNode* n, bool on, f64 from, f64 to) {
    graph_do(n->g, (Command){.run = do_loop, .a = n, .i = on, .x = from, .y = to});
}

/**
 * Bring a place back into the part that repeats.
 * @param p (Player*)
 * @param a (f64) where it begins, in frames
 * @param b (f64)
 * @return (void)
 */
static void wrap(Player* p, f64 a, f64 b) {
    const f64 off = p->offset * p->data->rate;
    if (!p->entered)
        p->entered = (off < b && p->at >= a) || (off >= b && p->at < b);
    if (p->entered && (p->at < a || p->at >= b))
        p->at = a + (p->at - a) - floor((p->at - a) / (b - a)) * (b - a);
}

/**
 * Copy what needs no computing: whole places at the rate of the context.
 * @param p (Player*)
 * @param o (AudioBus*)
 * @param i (int)
 * @param to (int)
 * @param end (f64) where the buffer or the loop ends
 * @return (int) how many frames
 */
static int copy_run(Player* p, AudioBus* o, int i, int to, f64 end) {
    const AudioData* d = p->data;
    if (p->at < 0 || p->at != floor(p->at))
        return 0;
    f64 most = MIN(to - i, floor(end) - p->at);
    if (p->duration >= 0)
        most = MIN(most, floor(p->duration * d->rate - p->played));
    if (most < 1)
        return 0;
    const int n = (int)most;
    for (int c = 0; c < d->channels; c++)
        memcpy(o->v[c] + i, d->v + (size_t)c * d->n + (size_t)p->at, (size_t)n * sizeof(f32));
    p->at += n;
    p->played += n;
    return n;
}

/**
 * Write one frame of a buffer from between two of its samples.
 * @param p (const Player*)
 * @param o (AudioBus*)
 * @param i (int)
 * @param a (f64) loop
 * @param b (f64)
 * @return (void)
 */
static void blend(const Player* p, AudioBus* o, int i, f64 a, f64 b) {
    const AudioData* d = p->data;
    const size_t k     = (size_t)p->at;
    const f32 x        = (f32)(p->at - (f64)k);
    size_t next        = k + 1;
    if (p->loop && p->entered && (f64)next >= b)
        next = (size_t)a;
    for (int c = 0; c < d->channels; c++) {
        const f32* v = d->v + (size_t)c * d->n;
        const f32 s = v[k], e = next < d->n ? v[next] : k ? 2 * s - v[k - 1] : s;
        o->v[c][i] = s + (e - s) * x;
    }
}

/**
 * Return how many frames of the sound a frame of the graph goes on, in this block.
 * @param n (const AudioNode*)
 * @return (f64)
 */
static f64 pace(const AudioNode* n) {
    const Player* p = n->my;
    const f32 cents = n->p[1].v[0];
    const f64 speed = n->p[0].v[0] * (cents == 0 ? 1 : audio_pow(2, cents / 1200));
    return isfinite(speed) ? CLAMP(speed, -1e6, 1e6) * p->data->rate / n->g->rate : 1;
}

/**
 * Work out what a source repeats: all of it if the page has named no part that makes sense.
 * @param p (const Player*)
 * @param a (f64*) gets the first frame
 * @param b (f64*) and the one after the last
 * @return (void)
 */
static void loop_span(const Player* p, f64* a, f64* b) {
    const f64 len = (f64)p->data->n;
    *a            = 0;
    *b            = len;
    if (!p->loop || p->loop_to <= 0 || p->loop_from >= p->loop_to)
        return;
    const f64 from = CLAMP(p->loop_from * p->data->rate, 0, len),
              to   = MIN(p->loop_to * p->data->rate, len);
    if (to - from > 1e-6) {
        *a = from;
        *b = to;
    }
}

/**
 * Go to where a source begins.
 * @param n (AudioNode*)
 * @param from (int) the first frame of this block that is heard
 * @param speed (f64)
 * @param a (f64) begin of what repeats
 * @param b (f64) and its end
 * @return (void)
 */
static void player_begin(AudioNode* n, int from, f64 speed, f64 a, f64 b) {
    Player* p     = n->my;
    const f64 due = frames_at(n->from, n->g->rate);
    p->begun      = true;
    p->at         = CLAMP(frames_at(p->offset, p->data->rate), 0, (f64)p->data->n);
    if (p->loop && speed >= 0 && p->at >= b)
        p->at = b;
    if (p->loop && speed < 0 && p->at < a)
        p->at = a;
    const f64 late = ((f64)atomic_load(&n->g->frame) + from - due) * speed;
    p->at += late;
    p->played = fabs(late);
}

/**
 * Tell whether a source has nothing more to play.
 * @param p (const Player*)
 * @param speed (f64)
 * @return (bool)
 */
static bool player_over(const Player* p, f64 speed) {
    if (p->duration >= 0 && p->played >= p->duration * p->data->rate - 1e-6)
        return true;
    if (p->loop && p->entered)
        return false;
    return (speed > 0 && p->at >= (f64)p->data->n) || (speed < 0 && p->at < 0);
}

/**
 * Play a part of a block.
 * @param p (Player*)
 * @param o (AudioBus*) cleared
 * @param from (int)
 * @param to (int)
 * @param speed (f64)
 * @param a (f64) begin of what repeats
 * @param b (f64) and its end
 * @return (bool) false: that was the end of the sound
 */
static bool play_part(Player* p, AudioBus* o, int from, int to, f64 speed, f64 a, f64 b) {
    const f64 len = (f64)p->data->n;
    for (int i = from; i < to;) {
        if (p->loop)
            wrap(p, a, b);
        if (player_over(p, speed))
            return false;
        const f64 end    = p->loop && p->entered ? b : p->loop && p->at < a ? a : len;
        const int copied = speed == 1 ? copy_run(p, o, i, to, end) : 0;
        i += copied;
        if (copied)
            continue;
        if (p->at >= 0 && p->at < len)
            blend(p, o, i, a, b);
        p->at += speed;
        p->played += fabs(speed);
        i++;
    }
    return p->loop || speed <= 0 || p->at < len;
}

/**
 * AudioBufferSourceNode.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void buffer_run(AudioNode* n, const AudioBus* const* in) {
    Player* p          = n->my;
    const AudioData* d = p->data;
    const bool empty   = !d || !d->n;
    int to;
    const int from = source_span(n, &to);
    UNUSED(in);
    if (from == N || empty) {
        node_silent(n, 0);
        if (n->started && !p->begun && empty)
            source_over(n);
        check_end(n);
        return;
    }
    const f64 speed = pace(n);
    AudioBus* o     = node_out(n, 0, d->channels);
    f64 a, b;
    bus_clear(o);
    loop_span(p, &a, &b);
    if (!p->begun)
        player_begin(n, from, speed, a, b);
    if (!play_part(p, o, from, to, speed, a, b))
        source_over(n);
    check_end(n);
}

/**
 * Free the sound of a source.
 * @param n (AudioNode*)
 * @return (void)
 */
static void buffer_free(AudioNode* n) { audio_data_unref(((Player*)n->my)->data); }

const Ops buffer_ops = {
    .nparams = 2,
    .ranges  = {{1, -FLOAT_MAX, FLOAT_MAX, true}, {0, -FLOAT_MAX, FLOAT_MAX, true}},
    .size    = sizeof(Player),
    .run     = buffer_run,
    .free    = buffer_free};
