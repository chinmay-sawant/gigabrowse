#include "webaudio.h"

typedef struct Span {
    f64 from, to;
} Span;

typedef struct ParamObj {
    WebObj o;
    JSValue node;
    AudioObj* owner;
    AudioParam* p;
    int index;
    bool fixed, block;
    VEC(Span) spans;
} ParamObj;

#define PARAM ((ParamObj*)w->self)

/**
 * Tracer of AudioParam.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void param_trace(JSTracer* t, void* p) { js_trace(t, ((ParamObj*)p)->node); }

/**
 * Finalizer of AudioParam.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void param_free(JSRuntime* rt, void* p) {
    UNUSED(rt);
    vec_free(&((ParamObj*)p)->spans);
}

WEB_CLASS(AudioParam, .trace = param_trace, .finalize = param_free);

/**
 * Return the object of parameter i of a node.
 * @param w (Web*)
 * @param o (AudioObj*)
 * @param i (int)
 * @param fixed (bool) its automationRate cannot change
 * @return (JSValue)
 */
JSValue audio_param_js(Web* w, AudioObj* o, int i, bool fixed) {
    ParamObj* p = web_obj_new(w, WI_AudioParam, sizeof *p);
    p->node     = SELF(o);
    p->owner    = o;
    p->p        = audio_param(o->n, i);
    p->index    = i;
    p->fixed    = fixed;
    p->block    = audio_param_range(p->p)->block;
    return SELF(p);
}

/**
 * Return what an AudioParam stands for.
 * @param v (JSValue)
 * @param owner (AudioObj**)
 * @param index (int*)
 * @return (AudioParam*) NULL when it is none
 */
AudioParam* audio_param_of(JSValue v, AudioObj** owner, int* index) {
    const ParamObj* p = web_unwrap(v, WI_AudioParam);
    if (!p)
        return NULL;
    *owner = p->owner;
    *index = p->index;
    return p->p;
}

WEB_GET(AudioParam, value) { return js_number(audio_param_get(PARAM->p)); }

WEB_GET(AudioParam, defaultValue) { return js_number(audio_param_range(PARAM->p)->value); }

WEB_GET(AudioParam, minValue) { return js_number(audio_param_range(PARAM->p)->min); }

WEB_GET(AudioParam, maxValue) { return js_number(audio_param_range(PARAM->p)->max); }

WEB_GET(AudioParam, automationRate) {
    return web_str(w->w, PARAM->block ? S("k-rate") : S("a-rate"));
}

WEB_SET(AudioParam, automationRate) {
    ParamObj* p      = PARAM;
    const bool block = w->a[0].e == WE_AutomationRate_k_rate;
    if (p->fixed && block != p->block)
        return web_fail(w, "InvalidStateError", "The automation rate of this parameter is fixed.");
    p->block = block;
    audio_param_block(p->p, block);
    return JS_UNDEFINED;
}

/**
 * Return the time of the context of a parameter.
 * @param p (const ParamObj*)
 * @return (f64)
 */
static f64 now_of(const ParamObj* p) {
    return (f64)audio_graph_frame(p->owner->c->g) / p->owner->c->rate;
}

/**
 * Note a change, unless it falls into a curve or is one over other changes.
 * @param w (WCall*)
 * @param t (f64*) moves to the present when it is over
 * @param length (f64) of a curve, 0 for others
 * @return (bool) false: threw
 */
static bool note(WCall* w, f64* t, f64 length) {
    ParamObj* p   = PARAM;
    const f64 now = now_of(p);
    if (*t < 0) {
        web_range_error(w, "The time (%g) is negative.", *t);
        return false;
    }
    *t          = MAX(*t, now);
    size_t left = 0;
    for (size_t i = 0; i < p->spans.n; i++)
        if (p->spans.p[i].to >= now)
            p->spans.p[left++] = p->spans.p[i];
    p->spans.n = left;
    for (size_t i = 0; i < left; i++) {
        const Span s  = p->spans.p[i];
        const bool in = *t >= s.from && *t<s.to, over = s.from> * t && s.from < *t + length;
        if (in || over) {
            web_fail(w, "NotSupportedError",
                     "A change at %g overlaps a value curve from %g to %g, or is one.", *t, s.from,
                     s.to);
            return false;
        }
    }
    vec_push(&p->spans, (Span){*t, *t + length});
    return true;
}

/**
 * Schedule a change.
 * @param w (WCall*)
 * @param m (AudioMove)
 * @param v (f64)
 * @param t (f64)
 * @param x (f64)
 * @return (JSValue)
 */
static JSValue move(WCall* w, AudioMove m, f64 v, f64 t, f64 x) {
    if (!note(w, &t, 0))
        return JS_EXCEPTION;
    audio_param_move(PARAM->p, m, (f32)v, t, x, NULL, 0);
    return w->this_val;
}

WEB_SET(AudioParam, value) {
    f64 now = now_of(PARAM);
    if (!note(w, &now, 0))
        return JS_EXCEPTION;
    PARAM->spans.n--;
    audio_param_set(PARAM->p, (f32)w->a[0].d);
    return JS_UNDEFINED;
}

/**
 * Give a parameter its value from the options, if there are any.
 * @param o (AudioObj*)
 * @param i (int)
 * @param d (const WVal*) the options or NULL
 * @param member (int)
 * @return (void)
 */
void audio_param_first(AudioObj* o, int i, const WVal* d, int member) {
    const ParamObj* p = d && d[member].has ? web_unwrap(o->params[i], WI_AudioParam) : NULL;
    if (p && audio_param_get(p->p) != (f32)d[member].d)
        audio_param_set(p->p, (f32)d[member].d);
}

WEB_OP(AudioParam, setValueAtTime) { return move(w, AUDIO_SET, w->a[0].d, w->a[1].d, 0); }

WEB_OP(AudioParam, linearRampToValueAtTime) {
    return move(w, AUDIO_LINEAR, w->a[0].d, w->a[1].d, 0);
}

WEB_OP(AudioParam, exponentialRampToValueAtTime) {
    if ((f32)w->a[0].d == 0)
        return web_range_error(w, "An exponential ramp cannot end at 0.");
    return move(w, AUDIO_EXPONENTIAL, w->a[0].d, w->a[1].d, 0);
}

WEB_OP(AudioParam, setTargetAtTime) {
    if (w->a[2].d < 0)
        return web_range_error(w, "The time constant (%g) is negative.", w->a[2].d);
    return move(w, AUDIO_TARGET, w->a[0].d, w->a[1].d, w->a[2].d);
}

WEB_OP(AudioParam, setValueCurveAtTime) {
    const WSeq s = w->a[0].seq;
    f64 t        = w->a[1].d;
    if (s.n < 2)
        return web_fail(w, "InvalidStateError", "A curve needs two values at least.");
    if (!(w->a[2].d > 0))
        return web_range_error(w, "The duration (%g) is not positive.", w->a[2].d);
    if (!note(w, &t, w->a[2].d))
        return JS_EXCEPTION;
    f32* v = xreallocarray(NULL, s.n, sizeof *v);
    for (u32 i = 0; i < s.n; i++)
        v[i] = (f32)s.v[i].d;
    audio_param_move(PARAM->p, AUDIO_CURVE, v[s.n - 1], t, w->a[2].d, v, s.n);
    free(v);
    return w->this_val;
}

/**
 * Cancel what is scheduled from a time on.
 * @param w (WCall*)
 * @param hold (bool)
 * @return (JSValue)
 */
static JSValue cancel(WCall* w, bool hold) {
    ParamObj* p = PARAM;
    if (w->a[0].d < 0)
        return web_range_error(w, "The time (%g) is negative.", w->a[0].d);
    const f64 t = MAX(w->a[0].d, now_of(p));
    size_t left = 0;
    for (size_t i = 0; i < p->spans.n; i++) {
        Span s = p->spans.p[i];
        if (s.from >= t || (!hold && s.to > t))
            continue;
        s.to               = MIN(s.to, t);
        p->spans.p[left++] = s;
    }
    p->spans.n = left;
    audio_param_cancel(p->p, t, hold);
    return w->this_val;
}

WEB_OP(AudioParam, cancelScheduledValues) { return cancel(w, false); }

WEB_OP(AudioParam, cancelAndHoldAtTime) { return cancel(w, true); }
