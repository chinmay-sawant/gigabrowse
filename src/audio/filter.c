#include "internal.h"

#define FLOAT_MAX 3.4028234663852885981e+38f

/**
 * Return the filter that changes nothing but the volume.
 * @param k (f64)
 * @return (AudioFilter)
 */
static AudioFilter plain(f64 k) { return (AudioFilter){.b0 = k}; }

/**
 * Return a filter divided by its first recursive coefficient.
 * @param b0 (f64)
 * @param b1 (f64)
 * @param b2 (f64)
 * @param a0 (f64)
 * @param a1 (f64)
 * @param a2 (f64)
 * @return (AudioFilter)
 */
static AudioFilter scaled(f64 b0, f64 b1, f64 b2, f64 a0, f64 a1, f64 a2) {
    return (AudioFilter){b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

/**
 * Return what a filter does at the ends of its range, where the formulas have no value.
 * @param type (int)
 * @param high (bool) at half the sample rate, not at 0
 * @param a (f64) gain
 * @return (AudioFilter)
 */
static AudioFilter at_end(int type, bool high, f64 a) {
    switch (type) {
    case AUDIO_LOWPASS:
        return plain(high ? 1 : 0);
    case AUDIO_HIGHPASS:
        return plain(high ? 0 : 1);
    case AUDIO_BANDPASS:
        return plain(0);
    case AUDIO_LOWSHELF:
        return plain(high ? a * a : 1);
    case AUDIO_HIGHSHELF:
        return plain(high ? 1 : a * a);
    default:
        return plain(1);
    }
}

/**
 * Return the coefficients of a filter.
 * @param type (int) AUDIO_LOWPASS ...
 * @param rate (f64)
 * @param frequency (f64)
 * @param detune (f64) cents
 * @param q (f64)
 * @param gain (f64) dB
 * @return (AudioFilter)
 */
AudioFilter audio_biquad(int type, f64 rate, f64 frequency, f64 detune, f64 q, f64 gain) {
    const f64 f = detune == 0 ? frequency : frequency * audio_pow(2, detune / 1200);
    const f64 a = audio_pow(10, gain / 40), top = rate / 2;
    if (!(f > 0) || f >= top)
        return at_end(type, f >= top, a);
    if (q <= 0 && type == AUDIO_BANDPASS)
        return plain(1);
    if (q <= 0 && type == AUDIO_NOTCH)
        return plain(0);
    if (q <= 0 && type == AUDIO_PEAKING)
        return plain(a * a);
    if (q <= 0 && type == AUDIO_ALLPASS)
        return plain(-1);
    const f64 w = 2 * PI * f / rate, s = audio_sin(w), c = audio_cos(w), aq = s / (2 * q),
              db = s / (2 * audio_pow(10, q / 20)), as = s / 2 * sqrt(2), r = 2 * as * sqrt(a);
    switch (type) {
    case AUDIO_LOWPASS:
        return scaled((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + db, -2 * c, 1 - db);
    case AUDIO_HIGHPASS:
        return scaled((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + db, -2 * c, 1 - db);
    case AUDIO_BANDPASS:
        return scaled(aq, 0, -aq, 1 + aq, -2 * c, 1 - aq);
    case AUDIO_NOTCH:
        return scaled(1, -2 * c, 1, 1 + aq, -2 * c, 1 - aq);
    case AUDIO_ALLPASS:
        return scaled(1 - aq, -2 * c, 1 + aq, 1 + aq, -2 * c, 1 - aq);
    case AUDIO_PEAKING:
        return scaled(1 + aq * a, -2 * c, 1 - aq * a, 1 + aq / a, -2 * c, 1 - aq / a);
    case AUDIO_LOWSHELF:
        return scaled(a * ((a + 1) - (a - 1) * c + r), 2 * a * ((a - 1) - (a + 1) * c),
                      a * ((a + 1) - (a - 1) * c - r), (a + 1) + (a - 1) * c + r,
                      -2 * ((a - 1) + (a + 1) * c), (a + 1) + (a - 1) * c - r);
    default:
        return scaled(a * ((a + 1) + (a - 1) * c + r), -2 * a * ((a - 1) + (a + 1) * c),
                      a * ((a + 1) + (a - 1) * c - r), (a + 1) - (a - 1) * c + r,
                      2 * ((a - 1) - (a + 1) * c), (a + 1) - (a - 1) * c - r);
    }
}

/**
 * Compute what a filter does to a frequency.
 * @param b (const f64*)
 * @param nb (int)
 * @param a (const f64*) with the first one
 * @param na (int)
 * @param turn (f64) frequency / sample rate; beyond 0 to 1/2 the answer is NaN
 * @param mag (f32*)
 * @param phase (f32*)
 * @return (void)
 */
void audio_response(const f64* b, int nb, const f64* a, int na, f64 turn, f32* mag, f32* phase) {
    if (!(turn >= 0 && turn <= 0.5)) {
        *mag = *phase = NAN;
        return;
    }
    const f64 w = -2 * PI * turn;
    f64 br = 0, bi = 0, ar = 0, ai = 0;
    for (int i = 0; i < nb; i++) {
        br += b[i] * audio_cos(w * i);
        bi += b[i] * audio_sin(w * i);
    }
    for (int i = 0; i < na; i++) {
        ar += a[i] * audio_cos(w * i);
        ai += a[i] * audio_sin(w * i);
    }
    const f64 d = ar * ar + ai * ai, re = (br * ar + bi * ai) / d, im = (bi * ar - br * ai) / d;
    *mag   = (f32)sqrt(re * re + im * im);
    *phase = (f32)audio_atan2(im, re);
}

typedef struct Biquad {
    int type;
    int channels;
    AudioFilter f;
    f32 key[4];
    bool known;
    f64 past[AUDIO_CHANNELS][4];
} Biquad;

/**
 * Command: another type.
 * @param c (Command*)
 * @return (void)
 */
static void do_type(Command* c) {
    ((Biquad*)c->a->my)->type  = c->i;
    ((Biquad*)c->a->my)->known = false;
}

/**
 * Say which filter it is.
 * @param n (AudioNode*)
 * @param type (int)
 * @return (void)
 */
void audio_biquad_type(AudioNode* n, int type) {
    graph_do(n->g, (Command){.run = do_type, .a = n, .i = type});
}

/**
 * Have the coefficients for sample i.
 * @param n (AudioNode*)
 * @param i (int)
 * @return (void)
 */
static void tune(AudioNode* n, int i) {
    Biquad* s = n->my;
    f32 key[4];
    for (int k = 0; k < 4; k++)
        key[k] = n->p[k].v[n->p[k].same ? 0 : i];
    if (s->known && !memcmp(key, s->key, sizeof key))
        return;
    memcpy(s->key, key, sizeof key);
    s->known = true;
    s->f     = audio_biquad(s->type, n->g->rate, key[AUDIO_P_FREQUENCY], key[AUDIO_P_DETUNE],
                            key[AUDIO_P_Q], key[AUDIO_P_BGAIN]);
}

/**
 * Filter a part of a channel.
 * @param f (const AudioFilter*)
 * @param z (f64*) its past
 * @param in (const f32*)
 * @param out (f32*)
 * @param count (int)
 * @return (void)
 */
static void biquad_part(const AudioFilter* f, f64* z, const f32* in, f32* out, int count) {
    f64 x1 = z[0], x2 = z[1], y1 = z[2], y2 = z[3];
    for (int i = 0; i < count; i++) {
        const f64 x = in[i], y = f->b0 * x + f->b1 * x1 + f->b2 * x2 - f->a1 * y1 - f->a2 * y2;
        x2     = x1;
        x1     = x;
        y2     = y1;
        y1     = y;
        out[i] = (f32)y;
    }
    z[0] = x1;
    z[1] = x2;
    z[2] = y1;
    z[3] = y2;
}

/**
 * Tell whether a filter has forgotten what it heard; numbers that got out of hand are forgotten
 * too.
 * @param z (f64*)
 * @param n (int)
 * @return (bool)
 */
static bool settled(f64* z, int n) {
    f64 most = 0;
    for (int i = 0; i < n; i++)
        most = fabs(z[i]) > most || z[i] != z[i] ? fabs(z[i]) : most;
    if (most >= QUIET)
        return false;
    memset(z, 0, (size_t)n * sizeof *z);
    return true;
}

/**
 * BiquadFilterNode.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void biquad_run(AudioNode* n, const AudioBus* const* in) {
    Biquad* s       = n->my;
    const int count = in[0]->channels;
    bool rest       = in[0]->silent;
    for (int c = 0; c < s->channels && rest; c++)
        rest = settled(s->past[c], 4);
    if (rest) {
        s->channels = 0;
        node_silent(n, 0);
        return;
    }
    const int channels = in[0]->silent ? s->channels : count;
    for (int c = channels; c < s->channels; c++)
        memset(s->past[c], 0, sizeof s->past[c]);
    s->channels = channels;
    AudioBus* o = node_out(n, 0, channels);
    bool same   = true;
    for (int k = 0; k < 4; k++)
        same &= n->p[k].same;
    static const f32 none[N];
    for (int i = 0; i < N; i += same ? N : 1) {
        tune(n, i);
        for (int c = 0; c < channels; c++)
            biquad_part(&s->f, s->past[c], (in[0]->silent ? none : in[0]->v[c]) + i, o->v[c] + i,
                        same ? N : 1);
    }
}

const Ops biquad_ops = {.nparams = 4,
                        .ranges  = {{350, -FLOAT_MAX, FLOAT_MAX, false},
                                    {0, -153600, 153600, false},
                                    {1, -FLOAT_MAX, FLOAT_MAX, false},
                                    {0, -FLOAT_MAX, 1541.273681640625f, false}},
                        .size    = sizeof(Biquad),
                        .run     = biquad_run};

enum { ORDER = 20 };

typedef struct Iir {
    int order, channels;
    f64 b[ORDER], a[ORDER];
    f64 past[AUDIO_CHANNELS][ORDER];
} Iir;

/**
 * Command: the coefficients.
 * @param c (Command*)
 * @return (void)
 */
static void do_iir(Command* c) {
    *(Iir*)c->a->my = *(Iir*)c->mem;
    free(c->mem);
}

/**
 * Give a filter its coefficients; it forgets what it has heard.
 * @param n (AudioNode*)
 * @param b (const f64*)
 * @param nb (int) 1 to 20
 * @param a (const f64*) the first is not 0
 * @param na (int) 1 to 20
 * @return (void)
 */
void audio_iir_set(AudioNode* n, const f64* b, int nb, const f64* a, int na) {
    Iir* s   = xcalloc(1, sizeof *s);
    s->order = MAX(nb, na);
    for (int i = 0; i < nb; i++)
        s->b[i] = b[i] / a[0];
    for (int i = 0; i < na; i++)
        s->a[i] = a[i] / a[0];
    graph_do(n->g, (Command){.run = do_iir, .a = n, .mem = s});
}

/**
 * IIRFilterNode.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void iir_run(AudioNode* n, const AudioBus* const* in) {
    Iir* s    = n->my;
    bool rest = in[0]->silent;
    for (int c = 0; c < s->channels && rest; c++)
        rest = settled(s->past[c], ORDER);
    if (rest) {
        s->channels = 0;
        node_silent(n, 0);
        return;
    }
    const int channels = in[0]->silent ? s->channels : in[0]->channels, last = s->order - 1;
    for (int c = channels; c < s->channels; c++)
        memset(s->past[c], 0, sizeof s->past[c]);
    s->channels = channels;
    AudioBus* o = node_out(n, 0, channels);
    for (int c = 0; c < channels; c++) {
        f64* z = s->past[c];
        for (int i = 0; i < N; i++) {
            const f64 x = in[0]->silent ? 0 : in[0]->v[c][i], y = s->b[0] * x + z[0];
            for (int k = 1; k < last; k++)
                z[k - 1] = s->b[k] * x - s->a[k] * y + z[k];
            if (last > 0)
                z[last - 1] = s->b[last] * x - s->a[last] * y;
            o->v[c][i] = (f32)y;
        }
    }
}

const Ops iir_ops = {.size = sizeof(Iir), .run = iir_run};
