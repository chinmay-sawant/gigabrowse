#include "internal.h"

#define HALF 0.70710678118654752440f

/**
 * Have memory for so many channels.
 * @param b (AudioBus*)
 * @param room (int*) how many there is memory for
 * @param channels (int)
 * @return (void)
 */
void bus_room(AudioBus* b, int* room, int channels) {
    if (channels <= *room)
        return;
    f32* v = xcalloc((size_t)channels * N, sizeof *v);
    free(b->v[0]);
    for (int c = 0; c < channels; c++)
        b->v[c] = v + c * N;
    *room = channels;
}

/**
 * Set all samples to 0.
 * @param b (AudioBus*)
 * @return (void)
 */
void bus_clear(AudioBus* b) {
    for (int c = 0; c < b->channels; c++)
        memset(b->v[c], 0, N * sizeof(f32));
}

/**
 * Return output i of a node for writing.
 * @param n (AudioNode*)
 * @param i (int)
 * @param channels (int)
 * @return (AudioBus*) what is in it is of no use
 */
AudioBus* node_out(AudioNode* n, int i, int channels) {
    AudioBus* b = &n->out[i];
    bus_room(b, &n->out_room[i], channels);
    b->channels = channels;
    b->silent   = false;
    return b;
}

/**
 * Let output i of a node be one channel of silence.
 * @param n (AudioNode*)
 * @param i (int)
 * @return (void)
 */
void node_silent(AudioNode* n, int i) {
    if (n->out[i].silent && n->out[i].channels == 1)
        return;
    AudioBus* b = node_out(n, i, 1);
    bus_clear(b);
    b->silent = true;
}

/**
 * Add a channel to another, scaled.
 * @param to (f32* restrict)
 * @param from (const f32* restrict)
 * @param k (f32)
 * @return (void)
 */
static void add(f32* restrict to, const f32* restrict from, f32 k) {
    if (k == 1)
        for (int i = 0; i < N; i++)
            to[i] += from[i];
    else
        for (int i = 0; i < N; i++)
            to[i] += from[i] * k;
}

typedef struct Way {
    i8 from, to;
    f32 k;
} Way;

typedef struct Mix {
    u8 from, to;
    Way way[8];
} Mix;

static const Mix mixes[] = {
    {1, 2, {{0, 0, 1}, {0, 1, 1}}},
    {1, 4, {{0, 0, 1}, {0, 1, 1}}},
    {1, 6, {{0, 2, 1}}},
    {2, 4, {{0, 0, 1}, {1, 1, 1}}},
    {2, 6, {{0, 0, 1}, {1, 1, 1}}},
    {4, 6, {{0, 0, 1}, {1, 1, 1}, {2, 4, 1}, {3, 5, 1}}},
    {2, 1, {{0, 0, .5f}, {1, 0, .5f}}},
    {4, 1, {{0, 0, .25f}, {1, 0, .25f}, {2, 0, .25f}, {3, 0, .25f}}},
    {6, 1, {{0, 0, HALF}, {1, 0, HALF}, {2, 0, 1}, {4, 0, .5f}, {5, 0, .5f}}},
    {4, 2, {{0, 0, .5f}, {2, 0, .5f}, {1, 1, .5f}, {3, 1, .5f}}},
    {6, 2, {{0, 0, 1}, {2, 0, HALF}, {4, 0, HALF}, {1, 1, 1}, {2, 1, HALF}, {5, 1, HALF}}},
    {6, 4, {{0, 0, 1}, {2, 0, HALF}, {1, 1, 1}, {2, 1, HALF}, {4, 2, 1}, {5, 3, 1}}},
};

/**
 * Add a bus to another with other channels.
 * @param to (AudioBus*) as many channels as it has are written
 * @param from (const AudioBus*)
 * @param discrete (bool) channel to channel, whatever the speakers are
 * @return (void)
 */
void bus_mix(AudioBus* to, const AudioBus* from, bool discrete) {
    if (!discrete && to->channels != from->channels)
        for (size_t i = 0; i < ARRAY_LEN(mixes); i++) {
            const Mix* m = &mixes[i];
            if (m->from != from->channels || m->to != to->channels)
                continue;
            for (size_t k = 0; k < ARRAY_LEN(m->way) && m->way[k].k > 0; k++)
                add(to->v[m->way[k].to], from->v[m->way[k].from], m->way[k].k);
            return;
        }
    for (int c = 0; c < MIN(to->channels, from->channels); c++)
        add(to->v[c], from->v[c], 1);
}
