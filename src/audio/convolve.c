#include "internal.h"

enum { LONG = 2048, HEAD = LONG / N };

typedef struct Parts {
    int size;
    int n;
    f64 *re, *im;
} Parts;

typedef struct Lane {
    Parts head, tail;
    Parts was, was_tail;
    int at, at_tail;
    f64 last[2 * N][2];
    f64 (*input)[2];
    f64 (*coming)[2];
} Lane;

typedef struct Kernel {
    int lanes, channels;
    size_t length;
    Lane lane[2];
} Kernel;

typedef struct Convolver {
    Kernel* k;
    int fill;
    size_t rest;
    int channels;
    bool any;
} Convolver;

/**
 * Have room for spectra.
 * @param p (Parts*)
 * @param size (int)
 * @param n (int)
 * @return (void)
 */
static void parts_make(Parts* p, int size, int n) {
    p->size = size;
    p->n    = n;
    p->re   = xcalloc((size_t)n * 2 * (size_t)size + 1, sizeof *p->re);
    p->im   = xcalloc((size_t)n * 2 * (size_t)size + 1, sizeof *p->im);
}

/**
 * Cut a response into parts and transform them.
 * @param p (Parts*)
 * @param size (int)
 * @param re (const f32*) NULL: zeros
 * @param im (const f32*) NULL: zeros
 * @param n (size_t)
 * @param scale (f64)
 * @return (void)
 */
static void parts_fill(Parts* p, int size, const f32* re, const f32* im, size_t n, f64 scale) {
    parts_make(p, size, (int)((n + (size_t)size - 1) / (size_t)size));
    for (int k = 0; k < p->n; k++) {
        f64 *a = p->re + (size_t)k * 2 * (size_t)size, *b = p->im + (size_t)k * 2 * (size_t)size;
        const size_t from = (size_t)k * (size_t)size;
        for (size_t i = 0; i < (size_t)size && from + i < n; i++) {
            a[i] = re ? re[from + i] * scale : 0;
            b[i] = im ? im[from + i] * scale : 0;
        }
        audio_fft_run(audio_fft(2 * size), a, b, false);
    }
}

/**
 * Free spectra.
 * @param p (Parts*)
 * @return (void)
 */
static void parts_free(Parts* p) {
    free(p->re);
    free(p->im);
}

/**
 * Free a kernel; NULL is allowed.
 * @param k (Kernel*)
 * @return (void)
 */
static void kernel_free(Kernel* k) {
    for (int i = 0; k && i < 2; i++) {
        parts_free(&k->lane[i].head);
        parts_free(&k->lane[i].tail);
        parts_free(&k->lane[i].was);
        parts_free(&k->lane[i].was_tail);
        free(k->lane[i].input);
        free(k->lane[i].coming);
    }
    free(k);
}

/**
 * Return the factor that brings a response to about the loudness of what goes in.
 * @param d (const AudioData*)
 * @return (f64)
 */
static f64 loudness(const AudioData* d) {
    f64 power = 0;
    for (size_t i = 0; i < d->n * (size_t)d->channels; i++)
        power += (f64)d->v[i] * d->v[i];
    power = sqrt(power / ((f64)d->n * d->channels));
    if (!(power >= 0.000125))
        power = 0.000125;
    return 0.00125 / power * (44100 / (f64)d->rate) * (d->channels == 4 ? 0.5 : 1);
}

/**
 * Prepare a response for use.
 * @param d (const AudioData*) 1, 2 or 4 channels
 * @param normalize (bool)
 * @return (Kernel*)
 */
static Kernel* kernel_new(const AudioData* d, bool normalize) {
    Kernel* k       = xcalloc(1, sizeof *k);
    const f64 scale = normalize ? loudness(d) : 1;
    k->channels     = d->channels;
    k->length       = d->n;
    k->lanes        = d->channels == 1 ? 1 : 2;
    for (int i = 0; i < k->lanes; i++) {
        const f32 *a = d->v, *b = NULL;
        if (d->channels == 2) {
            a = i ? NULL : d->v;
            b = i ? d->v + d->n : NULL;
        } else if (d->channels == 4) {
            a = d->v + (size_t)i * 2 * d->n;
            b = a + d->n;
        }
        const size_t near = MIN(d->n, LONG), far = d->n - near;
        Lane* l = &k->lane[i];
        parts_fill(&l->head, N, a, b, near, scale);
        parts_fill(&l->tail, LONG, a ? a + near : NULL, b ? b + near : NULL, far, scale);
        parts_make(&l->was, N, l->head.n);
        parts_make(&l->was_tail, LONG, l->tail.n);
        l->input  = xcalloc(2 * LONG, sizeof *l->input);
        l->coming = xcalloc(LONG, sizeof *l->coming);
    }
    return k;
}

/**
 * Command: another response.
 * @param c (Command*)
 * @return (void)
 */
static void do_kernel(Command* c) {
    Convolver* s = c->a->my;
    kernel_free(s->k);
    *s = (Convolver){.k = c->mem};
}

/**
 * Give a convolver its response.
 * @param n (AudioNode*)
 * @param d (AudioData*) NULL: none
 * @param normalize (bool)
 * @return (void)
 */
void audio_convolver_set(AudioNode* n, AudioData* d, bool normalize) {
    Kernel* k = d && d->n ? kernel_new(d, normalize) : NULL;
    graph_do(n->g, (Command){.run = do_kernel, .a = n, .mem = k});
}

/**
 * Transform the newest input and multiply the last ones with the parts of a response.
 * @param h (const Parts*) the response
 * @param was (Parts*) the ring of inputs
 * @param at (int*) its next place
 * @param in (f64 (*)[2]) 2 size samples
 * @param re (f64* restrict) gets 2 size samples, of which the second half counts
 * @param im (f64* restrict)
 * @return (void)
 */
static void pass(const Parts* h, Parts* was, int* at, f64 (*in)[2], f64* restrict re,
                 f64* restrict im) {
    const int bins    = 2 * h->size;
    const AudioFft* f = audio_fft(bins);
    f64 *a = was->re + (size_t)*at * (size_t)bins, *b = was->im + (size_t)*at * (size_t)bins;
    for (int i = 0; i < bins; i++) {
        a[i] = in[i][0];
        b[i] = in[i][1];
    }
    audio_fft_run(f, a, b, false);
    memset(re, 0, (size_t)bins * sizeof *re);
    memset(im, 0, (size_t)bins * sizeof *im);
    for (int k = 0; k < h->n; k++) {
        const size_t x         = (size_t)((*at - k + was->n) % was->n) * (size_t)bins,
                     y         = (size_t)k * (size_t)bins;
        const f64* restrict xr = was->re + x, * restrict xi = was->im + x;
        const f64* restrict hr = h->re + y, * restrict hi = h->im + y;
        for (int i = 0; i < bins; i++) {
            re[i] += xr[i] * hr[i] - xi[i] * hi[i];
            im[i] += xr[i] * hi[i] + xi[i] * hr[i];
        }
    }
    *at = (*at + 1) % was->n;
    audio_fft_run(f, re, im, true);
    for (int i = h->size; i < bins; i++) {
        re[i] /= bins;
        im[i] /= bins;
    }
}

/**
 * Send a block through a lane and add what comes out.
 * @param l (Lane*)
 * @param fill (int) which block of the long part this is
 * @param x (const f32*)
 * @param y (const f32*) the imaginary part, NULL: 0
 * @param out (AudioBus*) 2 channels, or 1 that gets the real part
 * @return (void)
 */
static void lane_run(Lane* l, int fill, const f32* x, const f32* y, AudioBus* out) {
    f64 re[2 * N], im[2 * N];
    memcpy(l->last, l->last + N, N * sizeof *l->last);
    for (int i = 0; i < N; i++) {
        l->last[N + i][0] = x ? x[i] : 0;
        l->last[N + i][1] = y ? y[i] : 0;
    }
    pass(&l->head, &l->was, &l->at, l->last, re, im);
    const int from = fill * N;
    for (int i = 0; i < N; i++) {
        out->v[0][i] += (f32)(re[N + i] + l->coming[from + i][0]);
        if (out->channels > 1)
            out->v[1][i] += (f32)(im[N + i] + l->coming[from + i][1]);
    }
    if (!l->tail.n)
        return;
    memcpy(l->input + LONG + from, l->last + N, N * sizeof *l->input);
    if (fill < HEAD - 1)
        return;
    f64 *a = xcalloc(2 * LONG, sizeof *a), *b = xcalloc(2 * LONG, sizeof *b);
    pass(&l->tail, &l->was_tail, &l->at_tail, l->input, a, b);
    for (int i = 0; i < LONG; i++) {
        l->coming[i][0] = a[LONG + i];
        l->coming[i][1] = b[LONG + i];
    }
    memcpy(l->input, l->input + LONG, LONG * sizeof *l->input);
    free(a);
    free(b);
}

/**
 * ConvolverNode.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void convolver_run(AudioNode* n, const AudioBus* const* in) {
    Convolver* s = n->my;
    Kernel* k    = s->k;
    s->rest      = in[0]->silent ? s->rest + N : 0;
    if (!k || (in[0]->silent && (!s->any || s->rest > k->length + LONG))) {
        s->any      = false;
        s->channels = 0;
        node_silent(n, 0);
        return;
    }
    s->any = true;
    if (!in[0]->silent)
        s->channels = MAX(s->channels, in[0]->channels);
    const f32* l = in[0]->silent ? NULL : in[0]->v[0];
    const f32* r = !l || in[0]->channels < 2 ? l : in[0]->v[1];
    if (l == r && n->discrete && k->lanes == 1)
        r = NULL;
    AudioBus* o = node_out(n, 0, k->channels == 1 ? s->channels : 2);
    bus_clear(o);
    if (k->lanes == 1)
        lane_run(&k->lane[0], s->fill, l, r, o);
    else {
        lane_run(&k->lane[0], s->fill, l, NULL, o);
        lane_run(&k->lane[1], s->fill, r, NULL, o);
    }
    s->fill = (s->fill + 1) % HEAD;
}

/**
 * Free the response of a convolver.
 * @param n (AudioNode*)
 * @return (void)
 */
static void convolver_free(AudioNode* n) { kernel_free(((Convolver*)n->my)->k); }

const Ops convolver_ops = {.size = sizeof(Convolver), .run = convolver_run, .free = convolver_free};
