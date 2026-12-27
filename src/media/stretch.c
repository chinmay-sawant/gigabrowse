#include "play.h"

/**
 * Set up for a sample rate and one or two channels.
 * @param s (Stretch*)
 * @param rate (int)
 * @param channels (int)
 * @return (void)
 */
void stretch_init(Stretch* s, int rate, int channels) {
    stretch_free(s);
    s->rate     = rate;
    s->channels = channels;
    s->seq      = MAX(rate * 60 / 1000, 32);
    s->over     = MAX(rate * 10 / 1000, 8);
    s->seek     = MAX(rate * 15 / 1000, 8);
    s->tail     = xcalloc((size_t)(s->over * channels), sizeof *s->tail);
}

/**
 * Forget the last piece: what comes next does not follow it.
 * @param s (Stretch*)
 * @return (void)
 */
void stretch_reset(Stretch* s) {
    s->any  = false;
    s->rest = 0;
}

/**
 * Free what it holds.
 * @param s (Stretch*)
 * @return (void)
 */
void stretch_free(Stretch* s) {
    free(s->tail);
    *s = (Stretch){0};
}

/**
 * Return how many frames of input a piece may need.
 * @param s (const Stretch*)
 * @return (size_t)
 */
size_t stretch_needs(const Stretch* s) { return (size_t)(s->seq + s->seek); }

/**
 * Return how many frames a piece gives.
 * @param s (const Stretch*)
 * @return (size_t)
 */
size_t stretch_gives(const Stretch* s) { return (size_t)(s->seq - s->over); }

/**
 * Return how well the input at an offset goes on from the last piece.
 * @param s (const Stretch*)
 * @param in (const f32*)
 * @return (f32)
 */
static f32 likeness(const Stretch* s, const f32* in) {
    f32 dot = 0, power = 1e-6f;
    const int n = s->over * s->channels;
    for (int i = 0; i < n; i += 3) {
        dot += in[i] * s->tail[i];
        power += in[i] * in[i];
    }
    return dot / sqrtf(power);
}

/**
 * Return the offset within the search range where the input goes on best.
 * @param s (const Stretch*)
 * @param in (const f32*)
 * @return (int)
 */
static int best_offset(const Stretch* s, const f32* in) {
    int best  = 0;
    f32 value = -INFINITY;
    for (int i = 0; i < s->seek; i += 4) {
        const f32 v = likeness(s, in + i * s->channels);
        if (v > value) {
            value = v;
            best  = i;
        }
    }
    const int from = MAX(best - 3, 0), to = MIN(best + 4, s->seek);
    for (int i = from; i < to; i++) {
        const f32 v = likeness(s, in + i * s->channels);
        if (v > value) {
            value = v;
            best  = i;
        }
    }
    return best;
}

/**
 * Make one piece of output.
 * @param s (Stretch*)
 * @param in (const f32*) stretch_needs() frames
 * @param speed (f64)
 * @param out (f32*) room for stretch_gives() frames
 * @return (size_t) how many frames of the input are used up
 */
size_t stretch_run(Stretch* s, const f32* in, f64 speed, f32* out) {
    const int c = s->channels, gives = s->seq - s->over;
    const f32* from = in + (s->any ? best_offset(s, in) * c : 0);
    memcpy(out, from, (size_t)(gives * c) * sizeof *out);
    for (int i = 0; s->any && i < s->over; i++) {
        const f32 k = ((f32)i + .5f) / (f32)s->over;
        for (int j = 0; j < c; j++)
            out[i * c + j] = s->tail[i * c + j] * (1 - k) + out[i * c + j] * k;
    }
    memcpy(s->tail, from + gives * c, (size_t)(s->over * c) * sizeof *out);
    s->any        = true;
    const f64 use = gives * speed + s->rest;
    s->rest       = use - floor(use);
    return (size_t)use;
}
