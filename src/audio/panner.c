#include "internal.h"

#define FLOAT_MAX 3.4028234663852885981e+38f
#define EAR_DELAY (0.0875 / 343.0)

enum { EAR_LINE = 1024 };

typedef struct Ear {
    f32 line[EAR_LINE];
    f64 x1, y1;
    f64 late, b0, b1, a1;
    f32 near[EAR_LINE];
    f64 echo[5];
} Ear;

typedef struct Panner {
    AudioPlace place;
    int channels, rest;
    size_t at;
    bool begun;
    Ear ear[2];
} Panner;

typedef struct Vec3 {
    f64 x, y, z;
} Vec3;

typedef struct Spot {
    f64 azimuth, elevation, gain;
} Spot;

/**
 * Command: other properties.
 * @param c (Command*)
 * @return (void)
 */
static void do_place(Command* c) {
    ((Panner*)c->a->my)->place = *(AudioPlace*)c->mem;
    free(c->mem);
}

/**
 * Say how a panner works.
 * @param n (AudioNode*)
 * @param p (const AudioPlace*)
 * @return (void)
 */
void audio_panner_set(AudioNode* n, const AudioPlace* p) {
    AudioPlace* copy = xmalloc(sizeof *copy);
    *copy            = *p;
    graph_do(n->g, (Command){.run = do_place, .a = n, .mem = copy});
}

/**
 * Return the dot product.
 * @param a (Vec3)
 * @param b (Vec3)
 * @return (f64)
 */
static f64 dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

/**
 * Return the cross product.
 * @param a (Vec3)
 * @param b (Vec3)
 * @return (Vec3)
 */
static Vec3 cross(Vec3 a, Vec3 b) {
    return (Vec3){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

/**
 * Return a direction with the length 1; none stays none.
 * @param a (Vec3)
 * @return (Vec3)
 */
static Vec3 unit(Vec3 a) {
    const f64 l = sqrt(dot(a, a));
    return l > 0 ? (Vec3){a.x / l, a.y / l, a.z / l} : (Vec3){0};
}

/**
 * Return three parameters as a vector.
 * @param p (const AudioParam*) the first
 * @param i (int) sample
 * @return (Vec3)
 */
static Vec3 vec_at(const AudioParam* p, int i) {
    return (Vec3){p[0].v[p[0].same ? 0 : i], p[1].v[p[1].same ? 0 : i], p[2].v[p[2].same ? 0 : i]};
}

/**
 * Return the angle between two directions of length 1, in degrees.
 * @param a (Vec3)
 * @param b (Vec3)
 * @return (f64) 0 to 180
 */
static f64 angle(Vec3 a, Vec3 b) {
    const f64 c = CLAMP(dot(a, b), -1, 1);
    return audio_atan2(sqrt(1 - c * c), c) * 180 / PI;
}

/**
 * Find the direction a sound comes from.
 * @param from (Vec3) from the listener to the source
 * @param fwd (Vec3)
 * @param up (Vec3)
 * @param s (Spot*) azimuth and elevation in degrees
 * @return (void)
 */
static void direction(Vec3 from, Vec3 fwd, Vec3 up, Spot* s) {
    s->azimuth = s->elevation = 0;
    const Vec3 to = unit(from), right = cross(fwd, up);
    if (dot(to, to) == 0 || dot(right, right) == 0)
        return;
    const Vec3 r = unit(right), f = unit(fwd), u = cross(r, f);
    const f64 height = dot(to, u);
    const Vec3 flat  = unit((Vec3){to.x - u.x * height, to.y - u.y * height, to.z - u.z * height});
    f64 a            = dot(flat, flat) > 0 ? angle(flat, r) : 90;
    if (dot(flat, f) < 0)
        a = 360 - a;
    s->azimuth   = a >= 0 && a <= 270 ? 90 - a : 450 - a;
    s->elevation = 90 - angle(to, u);
    if (s->elevation > 90)
        s->elevation = 180 - s->elevation;
}

/**
 * Return how much is left at a distance.
 * @param p (const AudioPlace*)
 * @param d (f64)
 * @return (f64)
 */
static f64 distance_gain(const AudioPlace* p, f64 d) {
    if (p->distance == 0) {
        const f64 lo = MIN(p->ref, p->max), hi = MAX(p->ref, p->max), k = CLAMP(p->rolloff, 0, 1);
        return lo == hi ? 1 - k : 1 - k * (CLAMP(d, lo, hi) - lo) / (hi - lo);
    }
    if (p->ref == 0)
        return 0;
    d = MAX(d, p->ref);
    return p->distance == 1 ? p->ref / (p->ref + p->rolloff * (d - p->ref))
                            : audio_pow(d / p->ref, -p->rolloff);
}

/**
 * Return how much of a source that points somewhere is heard.
 * @param p (const AudioPlace*)
 * @param points (Vec3)
 * @param to (Vec3) from the source to the listener
 * @return (f64)
 */
static f64 cone_gain(const AudioPlace* p, Vec3 points, Vec3 to) {
    if (dot(points, points) == 0 || (p->inner == 360 && p->outer == 360) || dot(to, to) == 0)
        return 1;
    const f64 a = angle(unit(to), unit(points)), in = fabs(p->inner) / 2, out = fabs(p->outer) / 2;
    if (a <= in)
        return 1;
    if (a >= out)
        return p->outer_gain;
    const f64 x = (a - in) / (out - in);
    return 1 - x + p->outer_gain * x;
}

/**
 * Work out where a sound is for sample i.
 * @param n (const AudioNode*)
 * @param i (int)
 * @return (Spot)
 */
static Spot spot_at(const AudioNode* n, int i) {
    const Panner* p       = n->my;
    const AudioParam* ear = n->g->listener->p;
    const Vec3 at = vec_at(n->p, i), l = vec_at(ear, i);
    const Vec3 d = {at.x - l.x, at.y - l.y, at.z - l.z}, back = {-d.x, -d.y, -d.z};
    Spot s;
    direction(d, vec_at(ear + 3, i), vec_at(ear + 6, i), &s);
    s.gain = distance_gain(&p->place, sqrt(dot(d, d))) *
             cone_gain(&p->place, vec_at(n->p + AUDIO_P_OX, i), back);
    return s;
}

/**
 * Tell whether nothing moves during this block.
 * @param n (const AudioNode*)
 * @return (bool)
 */
static bool still(const AudioNode* n) {
    bool same = true;
    for (int i = 0; i < 6; i++)
        same &= n->p[i].same;
    for (int i = 0; i < 9; i++)
        same &= n->g->listener->p[i].same;
    return same;
}

/**
 * Spread a sound over two speakers.
 * @param n (AudioNode*)
 * @param in (const AudioBus*)
 * @param o (AudioBus*)
 * @return (void)
 */
static void equal_power(AudioNode* n, const AudioBus* in, AudioBus* o) {
    const bool same = still(n), mono = in->channels == 1;
    Spot s = {0};
    f32 l = 0, r = 0;
    for (int i = 0; i < N; i++) {
        if (!i || !same) {
            s           = spot_at(n, i);
            f64 a       = CLAMP(s.azimuth, -180, 180);
            a           = a < -90 ? -180 - a : a > 90 ? 180 - a : a;
            s.azimuth   = a;
            const f64 x = mono ? (a + 90) / 180 : a <= 0 ? (a + 90) / 90 : a / 90;
            l           = (f32)(audio_cos(x * PI / 2));
            r           = (f32)(audio_sin(x * PI / 2));
        }
        const f32 a = in->v[0][i], b = mono ? a : in->v[1][i], g = (f32)s.gain;
        const f32 left  = mono ? a * l : s.azimuth <= 0 ? a + b * l : a * l;
        const f32 right = mono ? a * r : s.azimuth <= 0 ? b * r : a * r + b;
        o->v[0][i]      = left * g;
        o->v[1][i]      = right * g;
    }
}

/**
 * Work out how an ear hears a sound: how late, and through which filter.
 * @param e (Ear*)
 * @param s (const Spot*)
 * @param side (f64) -1 left, 1 right
 * @param rate (f64)
 * @return (void)
 */
static void hear(Ear* e, const Spot* s, f64 side, f64 rate) {
    const f64 az = s->azimuth * PI / 180, el = s->elevation * PI / 180;
    const f64 c = side * audio_sin(az) * audio_cos(el);
    const f64 a = audio_atan2(sqrt(MAX(1 - c * c, 0)), c);
    const f64 k = 1.05 + 0.95 * audio_cos(a * 180 / 150), w = 1 / (EAR_DELAY * rate);
    e->late = (1 + (a < PI / 2 ? -c : a - PI / 2)) * EAR_DELAY * rate;

    static const f64 swing[] = {1, 5, 5, 5, 5}, base[] = {2, 4, 7, 11, 13},
                     rise[] = {1, 0.5, 0.5, 0.5, 0.5};
    for (int i = 0; i < 5; i++)
        e->echo[i] = (swing[i] * audio_cos(a / 2) * audio_sin(rise[i] * (PI / 2 - el)) + base[i]) *
                     rate / 44100;
    e->b0 = (w + k) / (w + 1);
    e->b1 = (w - k) / (w + 1);
    e->a1 = (w - 1) / (w + 1);
}

/**
 * Return what the folds of an ear add to a sample.
 * @param e (Ear*)
 * @param to (const Ear*) as it is at the end of the block
 * @param now (size_t) place in the ring
 * @param k (f64) how much of the block is over
 * @param y (f32) the sample
 * @return (f64)
 */
static f64 folds(Ear* e, const Ear* to, size_t now, f64 k, f32 y) {
    static const f64 loud[] = {0.5, -1, 0.5, -0.25, 0.25};
    f64 sum                 = 0;
    e->near[now % EAR_LINE] = y;
    for (int i = 0; i < 5; i++) {
        const f64 at   = (f64)(now + EAR_LINE) - (e->echo[i] + (to->echo[i] - e->echo[i]) * k);
        const size_t j = (size_t)at;
        const f64 a = e->near[j % EAR_LINE], b = e->near[(j + 1) % EAR_LINE];
        sum += loud[i] * (a + (b - a) * (at - (f64)j));
    }
    return sum;
}

/**
 * Let two ears hear a sound. From block to block they move without a jump.
 * @param n (AudioNode*)
 * @param in (const AudioBus*) may be silent
 * @param o (AudioBus*)
 * @return (void)
 */
static void two_ears(AudioNode* n, const AudioBus* in, AudioBus* o) {
    Panner* p    = n->my;
    const Spot s = spot_at(n, 0);
    for (int side = 0; side < 2; side++) {
        Ear *e = &p->ear[side], to = *e;
        hear(&to, &s, side ? 1 : -1, n->g->rate);
        if (!p->begun)
            *e = to;
        const f32* x = in->v[MIN(side, in->channels - 1)];
        for (int i = 0; i < N; i++) {
            const f64 k = (i + 1) / (f64)N, late = e->late + (to.late - e->late) * k;
            const size_t now        = p->at + (size_t)i;
            e->line[now % EAR_LINE] = in->silent ? 0 : x[i];
            const f64 at            = (f64)(now + EAR_LINE) - late;
            const size_t j          = (size_t)at;
            const f64 a = e->line[j % EAR_LINE], b = e->line[(j + 1) % EAR_LINE],
                      v = late > 0 ? a + (b - a) * (at - (f64)j) : a;
            const f64 y = (e->b0 + (to.b0 - e->b0) * k) * v +
                          (e->b1 + (to.b1 - e->b1) * k) * e->x1 -
                          (e->a1 + (to.a1 - e->a1) * k) * e->y1;
            e->x1 = v;
            e->y1 = y;
            o->v[side][i] =
                (f32)((y + folds(e, &to, now, k, (f32)y)) * s.gain * 0.70710678118654752);
        }
        e->late = to.late;
        e->b0   = to.b0;
        e->b1   = to.b1;
        e->a1   = to.a1;
        memcpy(e->echo, to.echo, sizeof e->echo);
    }
    p->at    = (p->at + N) % EAR_LINE;
    p->begun = true;
}

/**
 * PannerNode.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void panner_run(AudioNode* n, const AudioBus* const* in) {
    Panner* p = n->my;
    p->rest   = in[0]->silent ? MIN(p->rest + 1, 8) : 0;
    if (in[0]->silent && (!p->place.hrtf || p->rest > 4 || !p->begun)) {
        if (p->begun)
            memset(p->ear, 0, sizeof p->ear);
        p->begun = false;
        node_silent(n, 0);
        return;
    }
    AudioBus* o = node_out(n, 0, 2);
    if (p->place.hrtf)
        two_ears(n, in[0], o);
    else
        equal_power(n, in[0], o);
}

#define PLACE(v) {v, -FLOAT_MAX, FLOAT_MAX, false}

const Ops panner_ops = {.nparams = 6,
                        .ranges  = {PLACE(0), PLACE(0), PLACE(0), PLACE(1), PLACE(0), PLACE(0)},
                        .size    = sizeof(Panner),
                        .run     = panner_run};

/**
 * The listener has parameters only.
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @return (void)
 */
static void listener_run(AudioNode* n, const AudioBus* const* in) {
    UNUSED(n);
    UNUSED(in);
}

const Ops listener_ops = {.nparams = 9,
                          .ranges  = {PLACE(0), PLACE(0), PLACE(0), PLACE(0), PLACE(0), PLACE(-1),
                                      PLACE(0), PLACE(1), PLACE(0)},
                          .run     = listener_run};
