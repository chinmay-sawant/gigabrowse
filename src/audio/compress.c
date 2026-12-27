#include "internal.h"

enum { STEP = 32 };

#define AHEAD 0.006
#define METER 0.325

typedef struct Compressor {
    f32* line;
    size_t len, at;
    int channels, rest;
    f32 key[3];
    bool known;
    f64 bend, knee_x, knee_db, slope, makeup;
    f64 level, gain, worst;
    f64 meter;
    _Atomic f32 shown;
} Compressor;

/**
 * Return a factor in decibels.
 * @param v (f64)
 * @return (f64)
 */
static f64 to_db(f64 v) { return v > 0 ? 20 * audio_log(v) / 2.30258509299404568402 : -1000; }

/**
 * Return decibels as a factor.
 * @param db (f64)
 * @return (f64)
 */
static f64 from_db(f64 db) { return audio_pow(10, db / 20); }

/**
 * The bend between threshold and knee: straight below, flatter and flatter above.
 * @param x (f64)
 * @param from (f64) threshold
 * @param k (f64)
 * @return (f64)
 */
static f64 bent(f64 x, f64 from, f64 k) {
    return x <= from ? x : from + (1 - audio_exp(-k * (x - from))) / k;
}

/**
 * Return how loud something is to become.
 * @param s (const Compressor*)
 * @param x (f64)
 * @return (f64)
 */
static f64 curve(const Compressor* s, f64 x) {
    const f64 from = from_db(s->key[0]);
    return x < s->knee_x ? bent(x, from, s->bend)
                         : from_db(s->knee_db + s->slope * (to_db(x) - to_db(s->knee_x)));
}

/**
 * Work out the static curve: its slope at the end of the knee is that of the ratio.
 * @param s (Compressor*)
 * @param threshold (f32) dB
 * @param knee (f32) dB
 * @param ratio (f32)
 * @return (void)
 */
static void plan(Compressor* s, f32 threshold, f32 knee, f32 ratio) {
    const f32 key[3] = {threshold, knee, ratio};
    if (s->known && !memcmp(key, s->key, sizeof key))
        return;
    memcpy(s->key, key, sizeof key);
    s->known       = true;
    s->slope       = 1 / (f64)ratio;
    s->knee_x      = from_db((f64)threshold + knee);
    const f64 from = from_db(threshold), x = s->knee_x, x2 = x * 1.001;
    f64 lo = 0.1, hi = 10000;
    for (int i = 0; i < 40; i++) {
        s->bend          = sqrt(lo * hi);
        const f64 rising = (to_db(bent(x2, from, s->bend)) - to_db(bent(x, from, s->bend))) /
                           (to_db(x2) - to_db(x));
        *(rising < s->slope ? &hi : &lo) = s->bend;
    }
    s->knee_db = to_db(bent(x, from, s->bend));
    s->makeup  = audio_pow(1 / curve(s, 1), 0.6);
}

/**
 * Return in how many seconds the gain comes back, as a part of the release time: the more there is
 * to come back, the faster.
 * @param db (f64) between the gain and where it goes, 0 or less
 * @return (f64)
 */
static f64 release_part(f64 db) {
    static const f64 y[] = {0.09, 0.16, 0.42, 0.98};
    const f64 x          = 0.25 * (CLAMP(db, -12, 0) + 12);
    const int i          = (int)MIN(x, 2.999);
    return y[i] + (y[i + 1] - y[i]) * (x - i);
}

/**
 * Follow the loudness of a sample.
 * @param s (Compressor*)
 * @param x (f64) the loudest channel, absolute
 * @param rate (f64)
 * @return (void)
 */
static void detect(Compressor* s, f64 x, f64 rate) {
    const f64 want = x <= 0.0001 ? 1 : curve(s, x) / x;
    f64 speed      = 1;
    if (want > s->level)
        speed = MIN(1, from_db(MAX(2, -to_db(want)) / (0.0025 * rate)) - 1);
    s->level += (want - s->level) * speed;
    s->level = isfinite(s->level) ? CLAMP(s->level, 0, 1) : 1;
}

typedef struct Way {
    f64 to, speed;
    bool up;
} Way;

/**
 * Decide where the gain goes and how fast.
 * @param s (Compressor*)
 * @param attack (f64) frames
 * @param release (f64) frames
 * @return (Way)
 */
static Way way_of(Compressor* s, f64 attack, f64 release) {
    const f64 to   = audio_atan2(s->level, sqrt(1 - s->level * s->level)) / (PI / 2);
    const f64 diff = to > 0 ? to_db(s->gain / to) : 0;
    if (to > s->gain) {
        s->worst = -1;
        return (Way){to, from_db(5 / MAX(release * release_part(diff), 1)), true};
    }
    s->worst = MAX(s->worst, diff);
    return (Way){to, 1 - audio_pow(0.25 / MAX(0.5, s->worst), 1 / MAX(attack, 1)), false};
}

/**
 * Forget everything.
 * @param s (Compressor*)
 * @return (void)
 */
static void relax(Compressor* s) {
    s->channels = 0;
    s->level = s->gain = s->meter = 1;
    s->worst                      = -1;
    if (s->line)
        memset(s->line, 0, 2 * s->len * sizeof *s->line);
    atomic_store(&s->shown, 0);
}

/**
 * DynamicsCompressorNode.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void compressor_run(AudioNode* n, const AudioBus* const* in) {
    Compressor* s  = n->my;
    const f64 rate = n->g->rate, fall = audio_exp(-1 / (rate * METER));
    s->rest = in[0]->silent ? s->rest + N : 0;
    if (in[0]->silent && (!s->channels || (s->rest > (int)s->len && s->gain > 0.999))) {
        if (s->channels)
            relax(s);
        node_silent(n, 0);
        return;
    }
    if (!s->line) {
        s->len  = MAX((size_t)(AHEAD * rate), 1);
        s->line = xcalloc(2 * s->len, sizeof *s->line);
        relax(s);
    }
    if (!in[0]->silent) {
        if (s->channels == 1 && in[0]->channels == 2)
            memcpy(s->line + s->len, s->line, s->len * sizeof *s->line);
        s->channels = in[0]->channels;
    }
    plan(s, n->p[AUDIO_P_THRESHOLD].v[0], n->p[AUDIO_P_KNEE].v[0], n->p[AUDIO_P_RATIO].v[0]);
    AudioBus* o = node_out(n, 0, s->channels);
    Way way     = {0};
    for (int i = 0; i < N; i++) {
        if (i % STEP == 0)
            way = way_of(s, n->p[AUDIO_P_ATTACK].v[0] * rate, n->p[AUDIO_P_RELEASE].v[0] * rate);
        f64 loud = 0;
        for (int c = 0; c < s->channels; c++) {
            const f32 x = in[0]->silent ? 0 : in[0]->v[c][i];
            f32* slot   = &s->line[(size_t)c * s->len + s->at];
            o->v[c][i]  = *slot;
            *slot       = x;
            loud        = MAX(loud, fabs((f64)x));
        }
        s->at = (s->at + 1) % s->len;
        detect(s, loud, rate);
        s->gain = way.up ? MIN(s->gain * way.speed, 1) : s->gain + (way.to - s->gain) * way.speed;
        const f64 gain = audio_sin(s->gain * PI / 2);
        s->meter       = gain < s->meter ? gain : gain + (s->meter - gain) * fall;
        for (int c = 0; c < s->channels; c++)
            o->v[c][i] = (f32)(o->v[c][i] * gain * s->makeup);
    }
    atomic_store(&s->shown, (f32)to_db(s->meter));
}

/**
 * Return by how much it turns the sound down now.
 * @param n (const AudioNode*)
 * @return (f32) dB, 0 or less
 */
f32 audio_compressor_reduction(const AudioNode* n) {
    return atomic_load(&((Compressor*)n->my)->shown);
}

/**
 * Free the line of a compressor.
 * @param n (AudioNode*)
 * @return (void)
 */
static void compressor_free(AudioNode* n) { free(((Compressor*)n->my)->line); }

const Ops compressor_ops = {.nparams = 5,
                            .ranges  = {{-24, -100, 0, true},
                                        {30, 0, 40, true},
                                        {12, 1, 20, true},
                                        {.003f, 0, 1, true},
                                        {.25f, 0, 1, true}},
                            .size    = sizeof(Compressor),
                            .run     = compressor_run,
                            .free    = compressor_free};
