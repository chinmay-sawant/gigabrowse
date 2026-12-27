#include "audio.h"
#include "../test.h"
#include <math.h>
#include <pthread.h>

#define RATE 48000.0

static int ended;

/**
 * AudioOwner.news: count what ended.
 * @param ud (void*)
 * @param what (AudioNews)
 * @param node (void*)
 * @return (void)
 */
static void news(void* ud, AudioNews what, void* node) {
    UNUSED(ud);
    UNUSED(node);
    ended += what == AUDIO_ENDED;
}

/**
 * Make a graph of one channel.
 * @return (AudioGraph*)
 */
static AudioGraph* graph(void) { return audio_graph_new(RATE, 1, (AudioOwner){NULL, news}); }

/**
 * Make a node that is not special.
 * @param g (AudioGraph*)
 * @param kind (AudioKind)
 * @return (AudioNode*)
 */
static AudioNode* node(AudioGraph* g, AudioKind kind) {
    const bool source = kind == AUDIO_OSCILLATOR || kind == AUDIO_CONSTANT || kind == AUDIO_BUFFER;
    return audio_node_new(
        g,
        &(AudioSpec){.kind = kind, .inputs = !source, .outputs = 1, .channels = 2, .max_delay = 1});
}

/**
 * Render and let the graph go.
 * @param g (AudioGraph*)
 * @param n (size_t)
 * @return (AudioData*)
 */
static AudioData* render(AudioGraph* g, size_t n) {
    AudioData* d = audio_data_new(1, n, RATE);
    CHECK(audio_graph_run(g, d));
    audio_graph_unref(g);
    return d;
}

/**
 * Compare the mathematics with the C library's.
 * @return (void)
 */
static void mathematics(void) {
    f64 worst = 0;
    for (int i = -4000; i <= 4000; i++) {
        const f64 x = i * 0.01237, p = fabs(x) + 1e-3;
        worst = MAX(worst, fabs(audio_sin(x) - sin(x)));
        worst = MAX(worst, fabs(audio_cos(x) - cos(x)));
        worst = MAX(worst, fabs(audio_exp(x) / exp(x) - 1));
        worst = MAX(worst, fabs(audio_log(p) - log(p)));
        worst = MAX(worst, fabs(audio_pow(p, 1.7) / pow(p, 1.7) - 1));
        worst = MAX(worst, fabs(audio_atan2(x, 3) - atan2(x, 3)));
        worst = MAX(worst, fabs(audio_atan2(-1.5, x) - atan2(-1.5, x)));
    }
    CHECK(worst < 1e-13);
    CHECK(audio_exp(-800) == 0 && isinf(audio_exp(800)) && isnan(audio_sin(INFINITY)));
    f64 re[64] = {0}, im[64] = {0};
    for (int i = 0; i < 64; i++)
        re[i] = cos(2 * M_PI * 5 * i / 64);
    audio_fft_run(audio_fft(64), re, im, false);
    CHECK(fabs(re[5] - 32) < 1e-12 && fabs(re[59] - 32) < 1e-12 && fabs(re[6]) < 1e-12);
    audio_fft_run(audio_fft(64), re, im, true);
    CHECK(fabs(re[0] - 64) < 1e-12);
}

/**
 * Render what pages use to tell computers apart: an oscillator through a compressor, a filter and
 * a reverb. The bits are written down here: a change of them is a change that pages can see.
 * @return (void)
 */
static void the_same_everywhere(void) {
    AudioGraph* g  = graph();
    AudioNode *osc = node(g, AUDIO_OSCILLATOR), *comp = node(g, AUDIO_COMPRESSOR),
              *low = node(g, AUDIO_BIQUAD), *room = node(g, AUDIO_CONVOLVER);
    AudioData* r = audio_data_new(1, 5000, RATE);
    for (size_t i = 0; i < r->n; i++)
        r->v[i] = (f32)((i * 7919 % 1000) / 1000. - .5) / (f32)(i + 1);
    audio_oscillator_wave(osc, AUDIO_TRIANGLE, NULL);
    audio_param_set(audio_param(osc, AUDIO_P_FREQUENCY), 10000);
    audio_convolver_set(room, r, true);
    audio_connect(osc, 0, comp, 0);
    audio_connect(comp, 0, low, 0);
    audio_connect(low, 0, room, 0);
    audio_connect(room, 0, audio_graph_out(g), 0);
    audio_start(osc, 0, 0, -1);
    audio_data_unref(r);
    AudioData* d = render(g, 10000);
    CHECK(d->v[9000] != 0);
    u64 bits = 14695981039346656037ull;
    for (size_t i = 0; i < d->n; i++) {
        u32 one;
        memcpy(&one, &d->v[i], sizeof one);
        bits = (bits ^ one) * 1099511628211ull;
    }
    if (bits != 0xbea473568bb450f8)
        fprintf(stderr, "the bits are %#llx\n", (unsigned long long)bits);
    CHECK(bits == 0xbea473568bb450f8);
    audio_data_unref(d);
}

/**
 * Check when parameters have which value.
 * @return (void)
 */
static void parameters(void) {
    AudioGraph* g = graph();
    AudioNode* c  = node(g, AUDIO_CONSTANT);
    AudioParam* p = audio_param(c, AUDIO_P_OFFSET);
    audio_connect(c, 0, audio_graph_out(g), 0);
    audio_start(c, 0, 0, -1);
    audio_param_move(p, AUDIO_SET, .5f, 0, 0, NULL, 0);
    audio_param_move(p, AUDIO_LINEAR, 1, 1000 / RATE, 0, NULL, 0);
    audio_param_move(p, AUDIO_EXPONENTIAL, .25f, 2000 / RATE, 0, NULL, 0);
    audio_param_move(p, AUDIO_TARGET, 0, 3000 / RATE, 100 / RATE, NULL, 0);
    audio_param_move(p, AUDIO_CURVE, 3, 5000 / RATE, 1000 / RATE, (f32[]){1, 2, 3}, 3);
    audio_param_move(p, AUDIO_LINEAR, 9, 7000 / RATE, 0, NULL, 0);
    audio_param_cancel(p, 6500 / RATE, true);
    AudioData* d = render(g, 8000);
    CHECK(d->v[0] == .5f && fabsf(d->v[500] - .75f) < 1e-6);
    CHECK(d->v[1000] == 1 && fabsf(d->v[1500] - .5f) < 1e-6 && d->v[2999] == .25f);
    CHECK(fabsf(d->v[3100] - .25f * .36787944f) < 1e-6);
    CHECK(d->v[5000] == 1 && fabsf(d->v[5250] - 1.5f) < 1e-5);
    CHECK(fabsf(d->v[6250] - 4.5f) < 1e-5 && fabsf(d->v[7999] - 6) < 1e-5);
    audio_data_unref(d);
}

/**
 * Check where two ears hear a noise: louder and earlier on its side, and above unlike below.
 * @return (void)
 */
static void ears(void) {
    static const f32 from[][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, -1}, {0, -1, -1}};
    AudioData* got[ARRAY_LEN(from)];
    AudioData* r = audio_data_new(1, 1, RATE);
    r->v[0]      = 1;
    for (size_t i = 0; i < ARRAY_LEN(from); i++) {
        AudioGraph* g  = audio_graph_new(RATE, 2, (AudioOwner){NULL, news});
        AudioNode *src = node(g, AUDIO_BUFFER), *pan = node(g, AUDIO_PANNER);
        const AudioPlace at = {
            .hrtf = true, .ref = 1, .max = 10000, .rolloff = 1, .inner = 360, .outer = 360};
        audio_panner_set(pan, &at);
        for (int k = 0; k < 3; k++)
            audio_param_set(audio_param(pan, k), from[i][k]);
        audio_buffer_set(src, r);
        audio_connect(src, 0, pan, 0);
        audio_connect(pan, 0, audio_graph_out(g), 0);
        audio_start(src, 0, 0, -1);
        got[i] = audio_data_new(2, 256, RATE);
        CHECK(audio_graph_run(g, got[i]));
        audio_graph_unref(g);
    }
    const f32 *right = got[0]->v + 256, *left = got[0]->v;
    int first[2] = {0, 0};
    while (first[0] < 255 && left[first[0]] == 0)
        first[0]++;
    while (first[1] < 255 && right[first[1]] == 0)
        first[1]++;
    CHECK(first[1] < first[0] && fabsf(right[first[1]]) > fabsf(left[first[0]]));
    CHECK(!memcmp(right, got[1]->v, 256 * sizeof(f32)));
    CHECK(memcmp(got[2]->v, got[3]->v, 256 * sizeof(f32)) != 0);
    for (size_t i = 0; i < ARRAY_LEN(from); i++)
        audio_data_unref(got[i]);
    audio_data_unref(r);
}

/**
 * Check buffers: start between two samples, loops, the end, and that it is told.
 * @return (void)
 */
static void buffers(void) {
    AudioGraph* g = graph();
    AudioNode *a = node(g, AUDIO_BUFFER), *b = node(g, AUDIO_BUFFER);
    AudioData* r = audio_data_new(1, 100, RATE);
    for (size_t i = 0; i < r->n; i++)
        r->v[i] = (f32)i + 1;
    audio_buffer_set(a, r);
    audio_buffer_set(b, r);
    audio_buffer_loop(b, true, 10 / RATE, 20 / RATE);
    audio_connect(a, 0, audio_graph_out(g), 0);
    audio_connect(b, 0, audio_graph_out(g), 0);
    audio_start(a, 10.5 / RATE, 0, -1);
    audio_start(b, 1000 / RATE, 0, -1);
    audio_stop(b, 1100 / RATE);
    audio_data_unref(r);
    audio_node_drop(a);
    ended        = 0;
    AudioData* d = render(g, 1280);
    CHECK(d->v[10] == 0 && d->v[11] == 1.5f && d->v[109] == 99.5f && d->v[112] == 0);
    CHECK(d->v[1000] == 1 && d->v[1019] == 20 && d->v[1020] == 11 && d->v[1099] == 20);
    CHECK(d->v[1100] == 0);
    CHECK(ended == 2);
    audio_data_unref(d);
}

/**
 * Check that a cycle through a delay is an echo, one without is mute, and that long chains and many
 * nodes that nobody holds do no harm.
 * @return (void)
 */
static void topology(void) {
    AudioGraph* g  = graph();
    AudioNode *src = node(g, AUDIO_BUFFER), *wait = node(g, AUDIO_DELAY),
              *half = node(g, AUDIO_GAIN), *mute = node(g, AUDIO_GAIN);
    AudioData* r = audio_data_new(1, 1, RATE);
    r->v[0]      = 1;
    audio_buffer_set(src, r);
    audio_param_set(audio_param(wait, AUDIO_P_DELAY), 200 / RATE);
    audio_param_set(audio_param(half, AUDIO_P_GAIN), .5f);
    audio_connect(src, 0, wait, 0);
    audio_connect(wait, 0, half, 0);
    audio_connect(half, 0, wait, 0);
    audio_connect(wait, 0, audio_graph_out(g), 0);
    audio_connect(src, 0, mute, 0);
    audio_connect(mute, 0, mute, 0);
    audio_connect(mute, 0, audio_graph_out(g), 0);
    AudioNode* last = src;
    for (int i = 0; i < 20000; i++) {
        AudioNode* n = node(g, AUDIO_GAIN);
        audio_connect(last, 0, n, 0);
        if (last != src)
            audio_node_drop(last);
        last = n;
    }
    audio_node_drop(last);
    audio_start(src, 0, 0, -1);
    audio_data_unref(r);
    AudioData* d = render(g, 1024);
    CHECK(d->v[0] == 0 && d->v[200] == 1 && d->v[400] == .5f && d->v[800] == .125f);
    CHECK(d->v[201] == 0);
    audio_data_unref(d);
}

/**
 * Check that sound at another rate is the same sound.
 * @return (void)
 */
static void rates(void) {
    enum { FROM = 44100 };

    f32* v = xcalloc(FROM, 2 * sizeof *v);
    for (int i = 0; i < FROM; i++) {
        v[2 * i]     = (f32)sin(2 * M_PI * 1000 * i / FROM);
        v[2 * i + 1] = 1;
    }
    AudioData* d = audio_resample(v, 2, FROM, FROM, RATE);
    CHECK(d->n == 48000 && d->channels == 2);
    f64 worst = 0;
    for (int i = 100; i < 47900; i++) {
        worst = MAX(worst, fabs(d->v[i] - sin(2 * M_PI * 1000 * i / RATE)));
        worst = MAX(worst, fabs(d->v[d->n + (size_t)i] - 1));
    }
    CHECK(worst < 2e-4);
    audio_data_unref(d);
    free(v);
}

/**
 * Another thread that renders until it is told to stop.
 * @param ud (void*) AudioGraph
 * @return (void*)
 */
static void* renderer(void* ud) {
    AudioData* d = audio_data_new(1, 1 << 22, RATE);
    audio_graph_run(ud, d);
    audio_data_unref(d);
    audio_graph_unref(ud);
    return NULL;
}

/**
 * Change a graph at random while another thread renders it: whatever a page does, memory is safe.
 * @return (void)
 */
static void at_random(void) {
    enum { NODES = 24 };

    static const AudioKind kinds[] = {AUDIO_GAIN,       AUDIO_DELAY,    AUDIO_BIQUAD,
                                      AUDIO_SHAPER,     AUDIO_STEREO,   AUDIO_PANNER,
                                      AUDIO_COMPRESSOR, AUDIO_ANALYSER, AUDIO_OSCILLATOR,
                                      AUDIO_CONSTANT,   AUDIO_BUFFER,   AUDIO_CONVOLVER};
    AudioGraph* g                  = graph();
    AudioNode* n[NODES];
    u32 seed = 12345;
    pthread_t th;
#define RND(k) ((seed = seed * 1103515245 + 12345) >> 8) % (k)
    for (int i = 0; i < NODES; i++)
        n[i] = node(g, kinds[RND(ARRAY_LEN(kinds))]);
    CHECK(!pthread_create(&th, NULL, renderer, audio_graph_ref(g)));
    for (int step = 0; step < 60000; step++) {
        const u32 a = RND(NODES), b = RND(NODES);
        const f64 t = (f64)audio_graph_frame(g) / RATE;
        switch (RND(8)) {
        case 0:
            audio_node_drop(n[a]);
            n[a] = node(g, kinds[RND(ARRAY_LEN(kinds))]);
            audio_start(n[a], t, 0, -1);
            break;
        case 1:
            audio_disconnect(n[a], -1, NULL, -1);
            break;
        case 2:
            audio_connect_param(n[a], 0, audio_param(audio_graph_listener(g), (int)(b % 9)));
            break;
        case 3:
            audio_node_channels(n[a], (int)(1 + b % 2), (int)(b % 3), b & 1);
            break;
        case 4:
            audio_connect(n[a], 0, audio_graph_out(g), 0);
            break;
        case 5:
            audio_param_move(audio_param(audio_graph_listener(g), (int)(a % 9)), (AudioMove)(b % 4),
                             (f32)b - 9, t, .01, NULL, 0);
            break;
        default:
            audio_connect(n[a], 0, n[b], 0);
        }
    }
    audio_graph_quiet(g);
    pthread_join(th, NULL);
    audio_graph_unref(g);
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    mathematics();
    the_same_everywhere();
    parameters();
    ears();
    buffers();
    topology();
    rates();
    at_random();
    TEST_DONE();
}
