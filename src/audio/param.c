#include "internal.h"

/**
 * Tell whether a change goes on up to its time instead of starting there.
 * @param m (const Move*)
 * @return (bool)
 */
static bool ramp(const Move* m) { return m->kind == AUDIO_LINEAR || m->kind == AUDIO_EXPONENTIAL; }

/**
 * Return the value that a curve has at a time.
 * @param m (const Move*)
 * @param t (f64) not before it starts
 * @return (f64)
 */
static f64 curve_at(const Move* m, f64 t) {
    if (t >= m->t + m->x)
        return m->curve[m->n - 1];
    const f64 at   = (f64)(m->n - 1) / m->x * MAX(t - m->t, 0);
    const size_t k = MIN((size_t)at, m->n - 1), k1 = MIN(k + 1, m->n - 1);
    return m->curve[k] + ((f64)m->curve[k1] - m->curve[k]) * (at - (f64)k);
}

/**
 * Return the value at a time as far as what holds now decides it.
 * @param p (const AudioParam*)
 * @param t (f64)
 * @return (f64)
 */
static f64 held(const AudioParam* p, f64 t) {
    const Move* m = &p->at;
    if (m->kind == AUDIO_CURVE)
        return curve_at(m, t);
    if (m->kind == AUDIO_TARGET)
        return t <= m->t  ? p->at_v
               : m->x > 0 ? m->v + (p->at_v - m->v) * audio_exp(-(t - m->t) / m->x)
                          : m->v;
    return m->v;
}

/**
 * Let a constant value hold from a time on.
 * @param p (AudioParam*)
 * @param v (f64)
 * @param t (f64)
 * @return (void)
 */
static void hold(AudioParam* p, f64 v, f64 t) {
    free(p->at.curve);
    p->at   = (Move){.kind = AUDIO_SET, .v = (f32)v, .t = t};
    p->at_v = v;
}

/**
 * Take up everything that starts, or for ramps ends, by a time.
 * @param p (AudioParam*)
 * @param t (f64)
 * @return (void)
 */
static void advance(AudioParam* p, f64 t) {
    while (p->next.n && p->next.p[0].t <= t) {
        const Move m = p->next.p[0];
        vec_remove(&p->next, 0);
        if (ramp(&m)) {
            hold(p, m.v, m.t);
            continue;
        }
        const f64 v = held(p, m.t);
        hold(p, m.v, m.t);
        p->at   = m;
        p->at_v = v;
        if (m.kind == AUDIO_TARGET && p->next.n && ramp(&p->next.p[0]))
            hold(p, v, m.t);
    }
}

/**
 * Return the scheduled value at a time that does not go back.
 * @param p (AudioParam*)
 * @param t (f64)
 * @return (f64)
 */
static f64 value_at(AudioParam* p, f64 t) {
    if (p->next.n && p->next.p[0].t <= t)
        advance(p, t);
    if (!p->next.n || !ramp(&p->next.p[0]))
        return held(p, t);
    const Move* to   = &p->next.p[0];
    const bool curve = p->at.kind == AUDIO_CURVE;
    const f64 t0 = curve ? p->at.t + p->at.x : p->at.t, v0 = curve ? held(p, t0) : p->at.v;
    if (t <= t0)
        return held(p, t);
    const f64 k = (t - t0) / (to->t - t0);
    if (to->kind == AUDIO_LINEAR)
        return v0 + (to->v - v0) * k;
    return v0 * to->v > 0 ? v0 * audio_pow(to->v / v0, k) : v0;
}

/**
 * Give a new parameter its range and its value.
 * @param p (AudioParam*)
 * @param n (AudioNode*)
 * @param r (AudioRange)
 * @return (void)
 */
void param_init(AudioParam* p, AudioNode* n, AudioRange r) {
    p->node  = n;
    p->r     = r;
    p->fresh = p->same = true;
    p->now             = r.value;
    hold(p, r.value, 0);
}

/**
 * Free what a parameter holds.
 * @param p (AudioParam*)
 * @return (void)
 */
void param_free(AudioParam* p) {
    for (size_t i = 0; i < p->next.n; i++)
        free(p->next.p[i].curve);
    free(p->at.curve);
    vec_free(&p->next);
    vec_free(&p->links);
}

/**
 * Add what is connected to the values of a block, as one channel.
 * @param p (AudioParam*)
 * @return (void)
 */
static void add_links(AudioParam* p) {
    f32 sum[N]   = {0};
    AudioBus one = {.channels = 1, .v = {sum}};
    bool any     = false;
    for (size_t i = 0; i < p->links.n; i++) {
        const AudioBus* b = &p->links.p[i].from->out[p->links.p[i].out];
        if (b->silent)
            continue;
        any = true;
        bus_mix(&one, b, false);
    }
    if (!any)
        return;
    for (int i = p->same ? 1 : 0; p->same && i < N; i++)
        p->v[i] = p->v[0];
    p->same = p->r.block;
    for (int i = 0; i < (p->same ? 1 : N); i++)
        p->v[i] += sum[i];
}

/**
 * Compute the values of a block.
 * @param p (AudioParam*)
 * @param frame (u64) of its first sample
 * @return (void)
 */
void param_run(AudioParam* p, u64 frame) {
    const f64 rate = p->node->g->rate, t = (f64)frame / rate;
    if (p->next.n && p->next.p[0].t <= t)
        advance(p, t);
    const bool still =
        p->at.kind == AUDIO_SET || (p->at.kind == AUDIO_CURVE && t >= p->at.t + p->at.x);
    const f64 end = (f64)(frame + N) / rate;
    p->same =
        p->r.block || (still && (!p->next.n || (!ramp(&p->next.p[0]) && p->next.p[0].t >= end)));
    if (p->same)
        p->v[0] = (f32)value_at(p, t);
    else
        for (int i = 0; i < N; i++)
            p->v[i] = (f32)value_at(p, (f64)(frame + (u64)i) / rate);
    const f32 last = p->v[p->same ? 0 : N - 1];
    if (p->links.n)
        add_links(p);
    for (int i = 0; i < (p->same ? 1 : N); i++) {
        const f32 v = p->v[i];
        p->v[i]     = v != v ? p->r.value : CLAMP(v, p->r.min, p->r.max);
    }
    atomic_store_explicit(&p->now, CLAMP(last, p->r.min, p->r.max), memory_order_relaxed);
}

/**
 * Return parameter i of a node.
 * @param n (AudioNode*)
 * @param i (int)
 * @return (AudioParam*)
 */
AudioParam* audio_param(AudioNode* n, int i) { return &n->p[i]; }

/**
 * Return the range of a parameter.
 * @param p (const AudioParam*)
 * @return (const AudioRange*)
 */
const AudioRange* audio_param_range(const AudioParam* p) { return &p->r; }

/**
 * Return the value that a parameter has now, without what is connected to it.
 * @param p (const AudioParam*)
 * @return (f32)
 */
f32 audio_param_get(const AudioParam* p) {
    return atomic_load(&p->asks) > 0 ? atomic_load(&p->asked) : atomic_load(&p->now);
}

/**
 * Command: a value was set.
 * @param c (Command*)
 * @return (void)
 */
static void do_set(Command* c) {
    advance(c->p, c->x);
    hold(c->p, c->v, c->x);
    c->p->fresh = false;
    atomic_store(&c->p->now, CLAMP(c->v, c->p->r.min, c->p->r.max));
    atomic_fetch_sub(&c->p->asks, 1);
}

/**
 * Return the time of the next block as control sees it.
 * @param g (const AudioGraph*)
 * @return (f64)
 */
static f64 now_of(const AudioGraph* g) { return (f64)audio_graph_frame(g) / g->rate; }

/**
 * Set the value from now on.
 * @param p (AudioParam*)
 * @param v (f32)
 * @return (void)
 */
void audio_param_set(AudioParam* p, f32 v) {
    atomic_store(&p->asked, CLAMP(v, p->r.min, p->r.max));
    atomic_fetch_add(&p->asks, 1);
    graph_do(p->node->g, (Command){.run = do_set, .p = p, .v = v, .x = now_of(p->node->g)});
}

/**
 * Command: k-rate or a-rate.
 * @param c (Command*)
 * @return (void)
 */
static void do_block(Command* c) { c->p->r.block = c->i; }

/**
 * Compute one value for a block, or one for each sample.
 * @param p (AudioParam*)
 * @param on (bool)
 * @return (void)
 */
void audio_param_block(AudioParam* p, bool on) {
    graph_do(p->node->g, (Command){.run = do_block, .p = p, .i = on});
}

/**
 * Command: schedule a change.
 * @param c (Command*)
 * @return (void)
 */
static void do_move(Command* c) {
    AudioParam* p = c->p;
    const Move m  = {(u8)c->i, c->v, c->x, c->y, c->mem, c->n};
    advance(p, c->z);
    size_t at = p->next.n;
    while (at && p->next.p[at - 1].t > m.t)
        at--;
    if (!at && ramp(&m)) {
        if (p->fresh || p->at.kind == AUDIO_TARGET)
            hold(p, held(p, c->z), c->z);
    }
    p->fresh = false;
    vec_insert(&p->next, at, m);
}

/**
 * Schedule a change of the value.
 * @param p (AudioParam*)
 * @param m (AudioMove)
 * @param v (f32)
 * @param t (f64)
 * @param x (f64)
 * @param curve (const f32*)
 * @param n (size_t)
 * @return (void)
 */
void audio_param_move(AudioParam* p, AudioMove m, f32 v, f64 t, f64 x, const f32* curve, size_t n) {
    f32* copy = NULL;
    if (n) {
        copy = xreallocarray(NULL, n, sizeof *copy);
        memcpy(copy, curve, n * sizeof *copy);
    }
    graph_do(p->node->g, (Command){.run = do_move,
                                   .p   = p,
                                   .i   = (int)m,
                                   .v   = v,
                                   .x   = t,
                                   .y   = x,
                                   .z   = now_of(p->node->g),
                                   .mem = copy,
                                   .n   = n});
}

/**
 * Drop what is scheduled for a time or later.
 * @param p (AudioParam*)
 * @param t (f64)
 * @return (void)
 */
static void cut(AudioParam* p, f64 t) {
    while (p->next.n && vec_last(&p->next).t >= t)
        free(vec_pop(&p->next).curve);
    if (p->next.n && vec_last(&p->next).kind == AUDIO_CURVE &&
        vec_last(&p->next).t + vec_last(&p->next).x > t)
        free(vec_pop(&p->next).curve);
}

/**
 * Return a copy of a change that has its own curve.
 * @param m (const Move*)
 * @return (Move)
 */
static Move copied(const Move* m) {
    Move c = *m;
    if (m->curve) {
        c.curve = xreallocarray(NULL, m->n, sizeof *c.curve);
        memcpy(c.curve, m->curve, m->n * sizeof *c.curve);
    }
    return c;
}

/**
 * Command: cancel what is scheduled from a time on, or hold the value it has then.
 * @param c (Command*)
 * @return (void)
 */
static void do_cancel(Command* c) {
    AudioParam* p = c->p;
    advance(p, c->z);
    if (!c->i) {
        if (p->at.kind == AUDIO_CURVE && p->at.t + p->at.x > c->x)
            hold(p, p->at_v, c->z);
        cut(p, c->x);
        return;
    }
    while (p->next.n && vec_last(&p->next).kind == AUDIO_CURVE && vec_last(&p->next).t >= c->x)
        free(vec_pop(&p->next).curve);
    AudioParam q = {.node = p->node, .at = copied(&p->at), .at_v = p->at_v};
    for (size_t i = 0; i < p->next.n; i++)
        vec_push(&q.next, copied(&p->next.p[i]));
    const f64 v = value_at(&q, c->x);
    u8 kind     = AUDIO_SET;
    if (q.next.n && ramp(&q.next.p[0]))
        kind = q.next.p[0].kind;
    param_free(&q);
    while (p->next.n && vec_last(&p->next).t > c->x)
        free(vec_pop(&p->next).curve);
    vec_push(&p->next, (Move){.kind = kind, .v = (f32)v, .t = c->x});
}

/**
 * Cancel what is scheduled from a time on.
 * @param p (AudioParam*)
 * @param t (f64)
 * @param keep (bool) keep the value it has at that time
 * @return (void)
 */
void audio_param_cancel(AudioParam* p, f64 t, bool keep) {
    graph_do(p->node->g,
             (Command){.run = do_cancel, .p = p, .x = t, .i = keep, .z = now_of(p->node->g)});
}

/**
 * Return the values of the block that is being rendered.
 * @param p (const AudioParam*)
 * @param same (bool*)
 * @return (const f32*)
 */
const f32* audio_param_values(const AudioParam* p, bool* same) {
    *same = p->same;
    return p->v;
}
