#include "internal.h"

#define FLOAT_MAX 3.4028234663852885981e+38f

/**
 * GainNode.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void gain_run(AudioNode* n, const AudioBus* const* in) {
    const AudioParam* p = &n->p[0];
    if (in[0]->silent) {
        node_silent(n, 0);
        return;
    }
    AudioBus* o = node_out(n, 0, in[0]->channels);
    for (int c = 0; c < o->channels; c++) {
        f32* restrict to         = o->v[c];
        const f32* restrict from = in[0]->v[c];
        if (p->same)
            for (int i = 0; i < N; i++)
                to[i] = from[i] * p->v[0];
        else
            for (int i = 0; i < N; i++)
                to[i] = from[i] * p->v[i];
    }
}

const Ops gain_ops = {.nparams = 1, .ranges = {{1, -FLOAT_MAX, FLOAT_MAX, false}}, .run = gain_run};

typedef struct Delay {
    f32* v[AUDIO_CHANNELS];
    int channels;
    size_t len, at;
    size_t rest;
    u8* wide;
} Delay;

/**
 * Give a delay its length, right after it was made.
 * @param n (AudioNode*)
 * @param max (f64) seconds
 * @return (void)
 */
void delay_make(AudioNode* n, f64 max) {
    Delay* d      = n->my;
    d->len        = ((size_t)ceil(max * n->g->rate / N) + 2) * N;
    d->wide       = xcalloc(d->len / N, 1);
    d->rest       = d->len;
    n->p[0].r.max = (f32)max;
}

/**
 * Have rings for so many channels; new ones begin as the speakers have it.
 * @param d (Delay*)
 * @param channels (int)
 * @return (void)
 */
static void widen(Delay* d, int channels) {
    for (int c = d->channels; c < channels; c++) {
        if (!d->v[c])
            d->v[c] = xcalloc(d->len, sizeof(f32));
        if (d->channels == 1 && c == 1)
            memcpy(d->v[1], d->v[0], d->len * sizeof(f32));
        else
            memset(d->v[c], 0, d->len * sizeof(f32));
    }
    d->channels = MAX(d->channels, channels);
}

/**
 * Put a block into a delay; the next one follows it.
 * @param n (AudioNode*)
 * @param in (const AudioBus*)
 * @return (void)
 */
void delay_write(AudioNode* n, const AudioBus* in) {
    Delay* d = n->my;
    f32 mem[AUDIO_CHANNELS][N];
    if (in->silent && d->rest >= d->len) {
        d->channels = 0;
        return;
    }
    d->rest = in->silent ? d->rest + N : 0;
    if (!in->silent)
        widen(d, in->channels);
    AudioBus b = {.channels = d->channels};
    for (int c = 0; c < d->channels; c++)
        b.v[c] = mem[c];
    bus_clear(&b);
    if (!in->silent)
        bus_mix(&b, in, n->discrete);
    for (int c = 0; c < d->channels; c++)
        memcpy(d->v[c] + d->at, mem[c], N * sizeof(f32));
    d->wide[d->at / N] = (u8)(in->silent ? 0 : in->channels);
    d->at              = (d->at + N) % d->len;
}

/**
 * DelayNode. In a cycle it is at least a block long, and what goes in is written at the end.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void delay_run(AudioNode* n, const AudioBus* const* in) {
    Delay* d       = n->my;
    const f64 rate = n->g->rate;
    if (!n->looped)
        delay_write(n, in[0]);
    if (!d->channels) {
        node_silent(n, 0);
        return;
    }
    const size_t now = n->looped ? d->at : (d->at + d->len - N) % d->len;
    AudioBus* o      = node_out(n, 0, d->channels);
    int wide         = 0;
    for (int i = 0; i < N; i++) {
        f64 back       = n->p[0].v[n->p[0].same ? 0 : i] * rate;
        const f64 near = floor(back + 0.5);
        back           = fabs(back - near) < 1e-4 ? near : back;
        back           = CLAMP(back, n->looped ? N : 0, (f64)(d->len - N - 1));
        const f64 at   = (f64)(now + (size_t)i + d->len) - back;
        const size_t k = (size_t)at;
        const f32 x    = (f32)(at - (f64)k);
        const size_t a = k % d->len, b = (k + 1) % d->len;
        wide = MAX(wide, MAX(d->wide[a / N], x > 0 ? d->wide[b / N] : 0));
        for (int c = 0; c < d->channels; c++)
            o->v[c][i] = x > 0 ? d->v[c][a] + (d->v[c][b] - d->v[c][a]) * x : d->v[c][a];
    }
    o->channels = MAX(wide, 1);
    if (!wide)
        node_silent(n, 0);
}

/**
 * Free the rings of a delay.
 * @param n (AudioNode*)
 * @return (void)
 */
static void delay_free(AudioNode* n) {
    Delay* d = n->my;
    for (int c = 0; c < AUDIO_CHANNELS; c++)
        free(d->v[c]);
    free(d->wide);
}

const Ops delay_ops = {.nparams = 1,
                       .ranges  = {{0, 0, 1, false}},
                       .size    = sizeof(Delay),
                       .run     = delay_run,
                       .free    = delay_free};

enum { TAPS = 32 };

typedef struct Half {
    f32 up[TAPS], even[TAPS], odd[TAPS];
} Half;

typedef struct Shaper {
    f32* curve;
    size_t len;
    int factor, channels;
    int rest;
    Half half[AUDIO_CHANNELS][2];
} Shaper;

/**
 * Command: another curve.
 * @param c (Command*)
 * @return (void)
 */
static void do_curve(Command* c) {
    Shaper* s = c->a->my;
    free(s->curve);
    s->curve = c->mem;
    s->len   = c->n;
}

/**
 * Give a shaper its curve.
 * @param n (AudioNode*)
 * @param curve (const f32*) copied
 * @param len (size_t) 0: none
 * @return (void)
 */
void audio_shaper_set(AudioNode* n, const f32* curve, size_t len) {
    f32* v = len ? xreallocarray(NULL, len, sizeof *v) : NULL;
    if (len)
        memcpy(v, curve, len * sizeof *v);
    graph_do(n->g, (Command){.run = do_curve, .a = n, .mem = v, .n = len});
}

/**
 * Command: another oversampling.
 * @param c (Command*)
 * @return (void)
 */
static void do_oversample(Command* c) {
    Shaper* s = c->a->my;
    s->factor = c->i;
    memset(s->half, 0, sizeof s->half);
}

/**
 * Say at how many times the rate the curve is applied.
 * @param n (AudioNode*)
 * @param factor (int) 1, 2 or 4
 * @return (void)
 */
void audio_shaper_oversample(AudioNode* n, int factor) {
    graph_do(n->g, (Command){.run = do_oversample, .a = n, .i = factor});
}

static f32 g_taps[TAPS];

/**
 * Compute g_taps, once.
 * @return (void)
 */
static void make_taps(void) {
    f64 sum = 0, h[TAPS];
    for (int i = 0; i < TAPS; i++) {
        const f64 x = (i - (TAPS - 1) / 2.0) * PI, w = 2 * PI * (i + 0.5) / TAPS;
        h[i] = audio_sin(x) / x * (0.42 - 0.5 * audio_cos(w) + 0.08 * audio_cos(2 * w));
        sum += h[i];
    }
    for (int i = 0; i < TAPS; i++)
        g_taps[i] = (f32)(h[i] / sum);
}

/**
 * Append samples to the last ones.
 * @param past (f32*) TAPS; the last ones of all afterwards
 * @param in (const f32*)
 * @param n (int) at least TAPS
 * @param all (f32*) TAPS + n: past and in
 * @return (void)
 */
static void recall(f32* past, const f32* in, int n, f32* all) {
    memcpy(all, past, TAPS * sizeof *all);
    memcpy(all + TAPS, in, (size_t)n * sizeof *all);
    memcpy(past, in + n - TAPS, TAPS * sizeof *past);
}

/**
 * Double the rate; it comes half of TAPS samples late.
 * @param h (Half*)
 * @param in (const f32*)
 * @param n (int) at most 256
 * @param out (f32*) 2 n
 * @return (void)
 */
static void twice(Half* h, const f32* in, int n, f32* out) {
    f32 all[TAPS + 2 * N];
    recall(h->up, in, n, all);
    for (int i = 0; i < n; i++) {
        const f32* x = all + TAPS + i;
        f32 v        = 0;
        for (int k = 0; k < TAPS; k++)
            v += g_taps[k] * x[-k];
        out[2 * i]     = x[-TAPS / 2];
        out[2 * i + 1] = v;
    }
}

/**
 * Halve the rate, without what cannot be told at the lower one.
 * @param h (Half*)
 * @param in (const f32*) 2 n
 * @param n (int) at most 256
 * @param out (f32*)
 * @return (void)
 */
static void halve(Half* h, const f32* in, int n, f32* out) {
    f32 even[2 * N], odd[2 * N], ea[TAPS + 2 * N], oa[TAPS + 2 * N];
    for (int i = 0; i < n; i++) {
        even[i] = in[2 * i];
        odd[i]  = in[2 * i + 1];
    }
    recall(h->even, even, n, ea);
    recall(h->odd, odd, n, oa);
    for (int i = 0; i < n; i++) {
        f32 v = 0;
        for (int k = 0; k < TAPS; k++)
            v += g_taps[k] * oa[TAPS + i - 1 - k];
        out[i] = 0.5f * (ea[TAPS + i - TAPS / 2] + v);
    }
}

/**
 * Apply the curve to samples.
 * @param s (const Shaper*)
 * @param v (f32*)
 * @param n (int)
 * @return (void)
 */
static void shape(const Shaper* s, f32* v, int n) {
    const f32 last = (f32)(s->len - 1);
    for (int i = 0; i < n; i++) {
        const f32 at = last * 0.5f * (v[i] + 1);
        if (!(at > 0))
            v[i] = s->curve[0];
        else if (at >= last)
            v[i] = s->curve[s->len - 1];
        else {
            const size_t k = (size_t)at;
            v[i]           = s->curve[k] + (s->curve[k + 1] - s->curve[k]) * (at - (f32)k);
        }
    }
}

/**
 * Shape a block of a channel at a higher rate.
 * @param s (Shaper*)
 * @param c (int)
 * @param v (f32*)
 * @return (void)
 */
static void shape_fine(Shaper* s, int c, f32* v) {
    f32 two[2 * N], four[4 * N];
    twice(&s->half[c][0], v, N, two);
    if (s->factor == 4) {
        twice(&s->half[c][1], two, 2 * N, four);
        shape(s, four, 4 * N);
        halve(&s->half[c][1], four, 2 * N, two);
    } else
        shape(s, two, 2 * N);
    halve(&s->half[c][0], two, N, v);
}

/**
 * WaveShaperNode.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void shaper_run(AudioNode* n, const AudioBus* const* in) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    Shaper* s                  = n->my;
    f32 zero                   = 0;
    pthread_once(&once, make_taps);
    if (s->len)
        shape(s, &zero, 1);
    s->rest = in[0]->silent ? s->rest + 1 : 0;
    if (in[0]->silent && zero == 0 && (s->factor < 2 || s->rest > 1)) {
        node_silent(n, 0);
        return;
    }
    AudioBus* o = node_out(n, 0, in[0]->channels);
    for (int c = 0; c < o->channels; c++) {
        memcpy(o->v[c], in[0]->v[c], N * sizeof(f32));
        if (s->len && s->factor > 1)
            shape_fine(s, c, o->v[c]);
        else if (s->len)
            shape(s, o->v[c], N);
    }
}

/**
 * Free the curve of a shaper.
 * @param n (AudioNode*)
 * @return (void)
 */
static void shaper_free(AudioNode* n) { free(((Shaper*)n->my)->curve); }

const Ops shaper_ops = {.size = sizeof(Shaper), .run = shaper_run, .free = shaper_free};

/**
 * StereoPannerNode.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void stereo_run(AudioNode* n, const AudioBus* const* in) {
    const AudioParam* p = &n->p[0];
    if (in[0]->silent) {
        node_silent(n, 0);
        return;
    }
    const bool mono = in[0]->channels == 1;
    AudioBus* o     = node_out(n, 0, 2);
    f32 l = 0, r = 0, pan = 0;
    for (int i = 0; i < N; i++) {
        if (!i || !p->same) {
            pan         = p->v[i];
            const f64 x = mono ? (pan + 1.0) / 2 : pan <= 0 ? pan + 1.0 : pan;
            l           = (f32)audio_cos(x * PI / 2);
            r           = (f32)audio_sin(x * PI / 2);
        }
        const f32 a = in[0]->v[0][i], b = mono ? a : in[0]->v[1][i];
        if (mono) {
            o->v[0][i] = a * l;
            o->v[1][i] = a * r;
        } else if (pan <= 0) {
            o->v[0][i] = a + b * l;
            o->v[1][i] = b * r;
        } else {
            o->v[0][i] = a * l;
            o->v[1][i] = a * r + b;
        }
    }
}

const Ops stereo_ops = {.nparams = 1, .ranges = {{0, -1, 1, false}}, .run = stereo_run};

/**
 * ChannelSplitterNode: each channel to an output of its own.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void splitter_run(AudioNode* n, const AudioBus* const* in) {
    for (int i = 0; i < n->noutputs; i++)
        if (in[0]->silent || i >= in[0]->channels)
            node_silent(n, i);
        else
            memcpy(node_out(n, i, 1)->v[0], in[0]->v[i], N * sizeof(f32));
}

const Ops splitter_ops = {.run = splitter_run};

/**
 * ChannelMergerNode: each input to a channel of its own.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void merger_run(AudioNode* n, const AudioBus* const* in) {
    bool any = false;
    for (int i = 0; i < n->ninputs; i++)
        any |= !in[i]->silent;
    if (!any) {
        node_silent(n, 0);
        return;
    }
    AudioBus* o = node_out(n, 0, n->ninputs);
    for (int i = 0; i < n->ninputs; i++)
        if (in[i]->silent)
            memset(o->v[i], 0, N * sizeof(f32));
        else
            memcpy(o->v[i], in[i]->v[0], N * sizeof(f32));
}

const Ops merger_ops = {.run = merger_run};
