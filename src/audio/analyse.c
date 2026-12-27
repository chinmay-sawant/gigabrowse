#include "internal.h"

enum { MOST = 32768 };

typedef struct Analyser {
    pthread_mutex_t lock;
    bool made;
    f32* ring;
    size_t at;
    f64* smooth;
    int size;
    u64 taken;
} Analyser;

/**
 * AnalyserNode.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void analyser_run(AudioNode* n, const AudioBus* const* in) {
    Analyser* a  = n->my;
    f32 one[N]   = {0};
    AudioBus mix = {.channels = 1, .v = {one}};
    if (in[0]->silent)
        node_silent(n, 0);
    else {
        AudioBus* o = node_out(n, 0, in[0]->channels);
        for (int c = 0; c < o->channels; c++)
            memcpy(o->v[c], in[0]->v[c], N * sizeof(f32));
        bus_mix(&mix, in[0], false);
    }
    if (!a->made) {
        pthread_mutex_init(&a->lock, NULL);
        a->ring = xcalloc(MOST, sizeof *a->ring);
        __atomic_store_n(&a->made, true, __ATOMIC_RELEASE);
    }
    pthread_mutex_lock(&a->lock);
    memcpy(a->ring + a->at, one, sizeof one);
    a->at = (a->at + N) % MOST;
    pthread_mutex_unlock(&a->lock);
}

/**
 * Copy the newest samples.
 * @param n (AudioNode*)
 * @param out (f32*)
 * @param size (int) at most 32768
 * @return (void)
 */
void audio_analyser_times(AudioNode* n, f32* out, int size) {
    Analyser* a = n->my;
    if (!__atomic_load_n(&a->made, __ATOMIC_ACQUIRE)) {
        memset(out, 0, (size_t)size * sizeof *out);
        return;
    }
    pthread_mutex_lock(&a->lock);
    for (int i = 0; i < size; i++)
        out[i] = a->ring[(a->at + MOST - (size_t)size + (size_t)i) % MOST];
    pthread_mutex_unlock(&a->lock);
}

/**
 * Work out how strong each frequency is. Asked twice within a block, it answers the same.
 * @param n (AudioNode*)
 * @param l (const AudioLook*)
 * @param out (f32*) size / 2 values in dB
 * @return (void)
 */
void audio_analyser_spectrum(AudioNode* n, const AudioLook* l, f32* out) {
    Analyser* a    = n->my;
    const int size = l->size, half = size / 2;
    const u64 block = audio_graph_frame(n->g) / N + 1;
    if (a->size != size) {
        free(a->smooth);
        a->smooth = xcalloc((size_t)half, sizeof *a->smooth);
        a->size   = size;
        a->taken  = 0;
    }
    if (a->taken != block) {
        f32* v  = xcalloc((size_t)size, sizeof *v);
        f64 *re = xcalloc((size_t)size, sizeof *re), *im = xcalloc((size_t)size, sizeof *im);
        audio_analyser_times(n, v, size);
        for (int i = 0; i < size; i++) {
            const f64 x = 2 * PI * i / size;
            re[i]       = v[i] * (0.42 - 0.5 * audio_cos(x) + 0.08 * audio_cos(2 * x));
        }
        audio_fft_run(audio_fft(size), re, im, false);
        for (int i = 0; i < half; i++) {
            const f64 mag = sqrt(re[i] * re[i] + im[i] * im[i]) / size;
            const f64 s   = l->smooth * a->smooth[i] + (1 - l->smooth) * mag;
            a->smooth[i]  = isfinite(s) ? s : 0;
        }
        free(v);
        free(re);
        free(im);
        a->taken = block;
    }
    for (int i = 0; i < half; i++)
        out[i] = a->smooth[i] > 0 ? (f32)(20 * audio_log(a->smooth[i]) / 2.30258509299404568402)
                                  : -INFINITY;
}

/**
 * Free what an analyser remembers.
 * @param n (AudioNode*)
 * @return (void)
 */
static void analyser_free(AudioNode* n) {
    Analyser* a = n->my;
    if (a->made)
        pthread_mutex_destroy(&a->lock);
    free(a->ring);
    free(a->smooth);
}

const Ops analyser_ops = {.size = sizeof(Analyser), .run = analyser_run, .free = analyser_free};
