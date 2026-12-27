#include "webaudio.h"
#include <pthread.h>

enum { PARAMS_MAX = 256, NAME_MAX_BYTES = 1024 };

typedef struct AudioWorld {
    atomic_int refs;
    AudioLink* link;
    WebInbox* in;
    bool ran;
    bool block;
} AudioWorld;

typedef struct Described {
    char* name;
    int n;
    AudioRange* ranges;
    char** names;
} Described;

typedef struct Loading {
    u64 id;
    JSValue promise;
} Loading;

struct AudioWorldLink {
    AudioWorld* a;
    WorkerThread* th;
    VEC(Described*) known;
    VEC(Loading) loads;
};

typedef struct Proc {
    atomic_int refs;
    AudioWorld* a;
    u64 id;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    bool done;
    AudioNode* n;
    const AudioBus* const* in;
    AudioBus* out;
    int nin, nout, nparams;
    char** names;
    WebMsg* options;
    char* name;
    JSValue* self;
    JSValue* io;
    u8* shape;
    bool failed, active;
} Proc;

/**
 * Drop a reference to a world.
 * @param a (AudioWorld*)
 * @return (void)
 */
static void world_unref(AudioWorld* a) {
    if (atomic_fetch_sub(&a->refs, 1) != 1)
        return;
    audio_link_unref(a->link);
    web_inbox_unref(a->in);
    free(a);
}

/**
 * Free a list of names.
 * @param v (char**)
 * @param n (int)
 * @return (void)
 */
static void names_free(char** v, int n) {
    for (int i = 0; v && i < n; i++)
        free(v[i]);
    free(v);
}

/**
 * Free what is known of a processor.
 * @param p (void*) Described
 * @return (void)
 */
static void described_free(void* p) {
    Described* d = p;
    names_free(d->names, d->n);
    free(d->ranges);
    free(d->name);
    free(d);
}

/**
 * Drop a reference to a processor.
 * @param ud (void*) Proc
 * @return (void)
 */
static void proc_unref(void* ud) {
    Proc* p = ud;
    if (atomic_fetch_sub(&p->refs, 1) != 1)
        return;
    names_free(p->names, p->nparams);
    web_msg_free(p->options);
    free(p->name);
    free(p->shape);
    pthread_mutex_destroy(&p->lock);
    pthread_cond_destroy(&p->wake);
    world_unref(p->a);
    free(p);
}

/**
 * Message to the worklet: a node is gone, and its processor may go too.
 * @param w (Web*)
 * @param ud (void*) Proc
 * @return (void)
 */
static void proc_retire(Web* w, void* ud) {
    Proc* p = ud;
    if (p->self)
        js_unroot(w->rt->rt, p->self);
    if (p->io)
        js_unroot(w->rt->rt, p->io);
    p->self = p->io = NULL;
    proc_unref(p);
}

/**
 * AudioHook.free.
 * @param ud (void*) Proc
 * @return (void)
 */
static void proc_free(void* ud) {
    Proc* p = ud;
    web_inbox_post(p->a->in, 0, proc_retire, proc_unref, p);
}

static const char g_ctors, g_port, g_own_port;

/**
 * Return the object that has the constructors by name.
 * @param w (Web*)
 * @return (JSValue)
 */
static JSValue ctors(Web* w) {
    JSValue* slot = web_fn_slot(w, &g_ctors);
    if (!*slot) {
        const JSValue o           = js_object_proto(w->cx, JS_NULL);
        *web_fn_slot(w, &g_ctors) = o;
        return o;
    }
    return *slot;
}

typedef struct Reading {
    WCall* w;
    Described* d;
    bool threw;
} Reading;

/**
 * Read a number of a parameter descriptor.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (Str)
 * @param out (f32*) stays when there is none
 * @return (bool) false: threw
 */
static bool number_of(JSContext* cx, JSValue o, Str name, f32* out) {
    const JSValue v = js_get(cx, o, name);
    f64 d           = 0;
    if (js_is_undefined(v))
        return true;
    if (js_is_exception(v) || !js_to_number(cx, v, &d))
        return false;
    if (!isfinite((f32)d)) {
        js_throw_error(cx, JS_TYPE_ERROR, "The provided float value is non-finite.");
        return false;
    }
    *out = (f32)d;
    return true;
}

/**
 * js_iterate callback: read a parameter descriptor.
 * @param cx (JSContext*)
 * @param item (JSValue)
 * @param ud (void*) Reading
 * @return (bool)
 */
static bool read_param(JSContext* cx, JSValue item, void* ud) {
    Reading* r   = ud;
    Described* d = r->d;
    AudioRange a = {0, -3.4028235e38f, 3.4028235e38f, false};
    r->threw     = true;
    if (!js_is_object(item)) {
        web_type_error(r->w, "A parameter descriptor is not an object.");
        return false;
    }
    const JSValue rate = js_get(cx, item, S("automationRate"));
    if (js_is_exception(rate) || !number_of(cx, item, S("defaultValue"), &a.value) ||
        !number_of(cx, item, S("maxValue"), &a.max) || !number_of(cx, item, S("minValue"), &a.min))
        return false;
    const JSValue name = js_get(cx, item, S("name"));
    if (js_is_undefined(name)) {
        web_type_error(r->w, "A parameter descriptor has no name.");
        return false;
    }
    const Str s = js_is_exception(name) ? (Str){0} : js_to_str(cx, name, &r->w->ar);
    if (!s.p)
        return false;
    if (!js_is_undefined(rate)) {
        const Str k = js_to_str(cx, rate, &r->w->ar);
        if (!str_eq(k, S("k-rate")) && !str_eq(k, S("a-rate"))) {
            web_type_error(r->w, "'" STR_FMT "' is no automation rate.", STR_ARG(k));
            return false;
        }
        a.block = str_eq(k, S("k-rate"));
    }
    for (int i = 0; i < d->n; i++)
        if (str_eq(str_c(d->names[i]), s)) {
            web_fail(r->w, "NotSupportedError", "There are two parameters '" STR_FMT "'.",
                     STR_ARG(s));
            return false;
        }
    if (d->n == PARAMS_MAX || s.n > NAME_MAX_BYTES) {
        web_fail(r->w, "NotSupportedError", "There are too many parameters.");
        return false;
    }
    if (!(a.min <= a.value && a.value <= a.max)) {
        web_fail(r->w, "InvalidStateError", "The default value of '" STR_FMT "' is out of range.",
                 STR_ARG(s));
        return false;
    }
    d->ranges[d->n]  = a;
    d->names[d->n++] = str_dupz(s);
    r->threw         = false;
    return true;
}

/**
 * Message to the page: a processor was registered.
 * @param c (AudioCtx*)
 * @param id (u64)
 * @param data (void*) Described
 * @return (void)
 */
static void known_up(AudioCtx* c, u64 id, void* data) {
    const Described* from = data;
    UNUSED(id);
    if (!c->world)
        return;
    Described* d = xcalloc(1, sizeof *d);
    d->name      = str_dupz(str_c(from->name));
    d->n         = from->n;
    d->ranges    = xcalloc((size_t)d->n + 1, sizeof *d->ranges);
    d->names     = xcalloc((size_t)d->n + 1, sizeof *d->names);
    memcpy(d->ranges, from->ranges, (size_t)d->n * sizeof *d->ranges);
    for (int i = 0; i < d->n; i++)
        d->names[i] = str_dupz(str_c(from->names[i]));
    vec_push(&c->world->known, d);
}

WEB_OP(AudioWorkletGlobalScope, registerProcessor) {
    Web* me            = w->w;
    JSContext* cx      = w->cx;
    const Str name     = w->a[0].s;
    const JSValue ctor = w->a[1].v, all = ctors(me);
    if (!name.n || name.n > NAME_MAX_BYTES)
        return web_fail(w, "NotSupportedError", "The processor name cannot be empty.");
    if (js_has(cx, all, name))
        return web_fail(w, "NotSupportedError",
                        "An AudioWorkletProcessor with name '" STR_FMT "' is already registered.",
                        STR_ARG(name));
    if (!js_is_constructor(ctor))
        return web_type_error(w, "The processor is not a constructor.");
    const JSValue proto = js_get(cx, ctor, S("prototype"));
    if (js_is_exception(proto))
        return proto;
    if (!js_is_object(proto))
        return web_type_error(w, "The 'prototype' of the processor is not an object.");
    const JSValue list = js_get(cx, ctor, S("parameterDescriptors"));
    if (js_is_exception(list))
        return list;
    Described* d = xcalloc(1, sizeof *d);
    d->name      = str_dupz(name);
    d->ranges    = xcalloc(PARAMS_MAX, sizeof *d->ranges);
    d->names     = xcalloc(PARAMS_MAX, sizeof *d->names);
    Reading r    = {.w = w, .d = d};
    if (!js_is_undefined(list) && (!js_iterate(cx, list, read_param, &r) || r.threw)) {
        described_free(d);
        return JS_EXCEPTION;
    }
    js_set(cx, all, name, ctor);
    audio_tell(me->audio_world->link, known_up, 0, d, described_free);
    HOLD(all);
    return JS_UNDEFINED;
}

/**
 * Return the graph of the context of a worklet.
 * @param w (const WCall*)
 * @return (AudioGraph*)
 */
static AudioGraph* graph_of(const WCall* w) { return w->w->audio_world->link->g; }

WEB_CLASS(WorkletGlobalScope, .trace = NULL);
WEB_CLASS(AudioWorkletGlobalScope, .trace = NULL);

WEB_GET(AudioWorkletGlobalScope, currentFrame) {
    return js_number((f64)audio_graph_frame(graph_of(w)));
}

WEB_GET(AudioWorkletGlobalScope, currentTime) {
    return js_number((f64)audio_graph_frame(graph_of(w)) / audio_graph_rate(graph_of(w)));
}

WEB_GET(AudioWorkletGlobalScope, sampleRate) { return js_number(audio_graph_rate(graph_of(w))); }

WEB_GET(AudioWorkletGlobalScope, port) { return *web_fn_slot(w->w, &g_own_port); }

WEB_GET(AudioWorkletGlobalScope, renderQuantumSize) { return js_int(AUDIO_BLOCK); }

typedef struct ProcObj {
    WebObj o;
    JSValue port;
} ProcObj;

/**
 * Tracer of AudioWorkletProcessor.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void procobj_trace(JSTracer* t, void* p) { js_trace(t, ((ProcObj*)p)->port); }

WEB_CLASS(AudioWorkletProcessor, .trace = procobj_trace);

WEB_CTOR(AudioWorkletProcessor) {
    const JSValue port = *web_fn_slot(w->w, &g_port);
    if (!js_is_object(port))
        return web_type_error(w, "Illegal constructor");
    ProcObj* p = web_obj_new_ctor(w, sizeof *p);
    if (!p)
        return JS_EXCEPTION;
    p->port                     = port;
    *web_fn_slot(w->w, &g_port) = JS_NULL;
    return SELF(p);
}

WEB_GET(AudioWorkletProcessor, port) { return ((ProcObj*)w->self)->port; }

typedef struct Failure {
    char *message, *file;
    int line, col;
} Failure;

/**
 * Free a failure.
 * @param p (void*) Failure
 * @return (void)
 */
static void failure_free(void* p) {
    free(((Failure*)p)->message);
    free(((Failure*)p)->file);
    free(p);
}

/**
 * Message to the page: a processor threw. It is not asked again.
 * @param c (AudioCtx*)
 * @param id (u64)
 * @param data (void*) Failure
 * @return (void)
 */
static void failed_up(AudioCtx* c, u64 id, void* data) {
    AudioObj* o      = audio_ctx_find(c, id);
    const Failure* f = data;
    if (!o)
        return;
    JSValue self = SELF(o);
    WebEvent* e  = web_event_new(c->t.o.w, WI_ErrorEvent, S("processorerror"), (EventInit){0});
    web_event_set(e, "message", web_str(c->t.o.w, str_c(f->message)));
    web_event_set(e, "filename", web_str(c->t.o.w, str_c(f->file)));
    web_event_set(e, "lineno", js_int(f->line));
    web_event_set(e, "colno", js_int(f->col));
    audio_obj_busy(o, false);
    web_dispatch(c->t.o.w, self, e);
    HOLD(self);
}

/**
 * Report what a processor threw, and give it up.
 * @param w (Web*)
 * @param p (Proc*)
 * @return (void)
 */
static void proc_threw(Web* w, Proc* p) {
    p->failed = true;
    if (js_stopped(w->cx))
        return;
    Arena ar        = {0};
    Str file        = {0};
    Failure* f      = xcalloc(1, sizeof *f);
    const JSValue e = js_take_exception(w->cx);
    js_error_location(w->cx, e, &file, &f->line, &f->col);
    f->file    = str_dupz(file);
    f->message = str_dupz(js_to_str(w->cx, e, &ar));
    if (js_has_exception(w->cx))
        js_take_exception(w->cx);
    arena_free(&ar);
    web_report_exception(w, e);
    audio_tell(p->a->link, failed_up, p->id, f, failure_free);
}

/**
 * Message to the worklet: make the processor of a node.
 * @param w (Web*)
 * @param ud (void*) Proc
 * @return (void)
 */
static void proc_make(Web* w, void* ud) {
    Proc* p       = ud;
    JSContext* cx = w->cx;
    JSValue ports = 0, made = JS_EXCEPTION;
    web_enter(w);
    const JSValue opts = web_msg_read(w, p->options, &ports);
    web_msg_free(p->options);
    p->options               = NULL;
    *web_fn_slot(w, &g_port) = js_get_index(cx, ports, 0);
    if (!js_is_exception(opts))
        made = js_construct(cx, js_get(cx, ctors(w), str_c(p->name)), 1, &opts);
    if (!js_is_exception(made) && !web_unwrap(made, WI_AudioWorkletProcessor))
        made = js_throw_error(cx, JS_TYPE_ERROR, "The processor is no AudioWorkletProcessor.");
    *web_fn_slot(w, &g_port) = JS_NULL;
    if (js_is_exception(made))
        proc_threw(w, p);
    else
        p->self = js_root(w->rt->rt, made);
    web_leave(w);
    HOLD(made);
    HOLD(ports);
    proc_unref(p);
}

/**
 * Return how many channels of an input a processor sees: none when nothing connected to it plays.
 * @param p (const Proc*)
 * @param i (int)
 * @return (int)
 */
static int seen(const Proc* p, int i) { return p->in[i]->silent ? 0 : p->in[i]->channels; }

/**
 * Write down how the arrays for a block have to look.
 * @param p (const Proc*)
 * @param out (u8*) nin + nout + nparams
 * @return (void)
 */
static void shape_of(const Proc* p, u8* out) {
    for (int i = 0; i < p->nin; i++)
        *out++ = (u8)seen(p, i);
    for (int i = 0; i < p->nout; i++)
        *out++ = (u8)p->out[i].channels;
    for (int i = 0; i < p->nparams; i++) {
        bool same;
        audio_param_values(audio_param(p->n, i), &same);
        *out++ = same;
    }
}

/**
 * Make the frozen arrays for inputs or outputs.
 * @param w (Web*)
 * @param shape (const u8*) channels of each
 * @param n (int)
 * @return (JSValue)
 */
static JSValue make_buses(Web* w, const u8* shape, int n) {
    JSValue all = js_array(w->cx, NULL, 0);
    for (int i = 0; i < n; i++) {
        JSValue one = js_array(w->cx, NULL, 0);
        for (int c = 0; c < shape[i]; c++)
            js_array_push(w->cx, one, audio_floats(w, NULL, AUDIO_BLOCK));
        js_array_push(w->cx, all, web_frozen(w, one));
    }
    return web_frozen(w, all);
}

/**
 * Tell whether the arrays of the last block are still whole: script may have sent them away.
 * @param w (Web*)
 * @param buses (JSValue)
 * @param shape (const u8*)
 * @param n (int)
 * @return (bool)
 */
static bool intact(Web* w, JSValue buses, const u8* shape, int n) {
    for (int i = 0; i < n; i++)
        for (int c = 0; c < shape[i]; c++) {
            size_t len;
            const JSValue one = js_get_index(w->cx, buses, (u32)i);
            audio_view(js_get_index(w->cx, one, (u32)c), &len);
            if (len != AUDIO_BLOCK)
                return false;
        }
    return true;
}

/**
 * Have arrays for a block, those of the last one if they fit.
 * @param w (Web*)
 * @param p (Proc*)
 * @return (JSValue) [inputs, outputs, parameters]
 */
static JSValue arrays(Web* w, Proc* p) {
    JSContext* cx  = w->cx;
    const int n    = p->nin + p->nout + p->nparams;
    u8* shape      = xcalloc((size_t)n + 1, 1);
    const u8* outs = shape + p->nin;
    shape_of(p, shape);
    if (p->io && p->shape && !memcmp(shape, p->shape, (size_t)n) &&
        intact(w, js_get_index(cx, *p->io, 0), shape, p->nin) &&
        intact(w, js_get_index(cx, *p->io, 1), outs, p->nout)) {
        free(shape);
        return *p->io;
    }
    JSValue v[3] = {make_buses(w, shape, p->nin), make_buses(w, outs, p->nout),
                    js_object_proto(cx, JS_NULL)};
    for (int i = 0; i < p->nparams; i++)
        js_set(cx, v[2], str_c(p->names[i]),
               audio_floats(w, NULL, shape[p->nin + p->nout + i] ? 1 : AUDIO_BLOCK));
    const JSValue io = js_array(cx, v, 3);
    if (p->io)
        js_unroot(w->rt->rt, p->io);
    p->io = js_root(w->rt->rt, io);
    free(p->shape);
    p->shape = shape;
    HOLD(io);
    return io;
}

/**
 * Copy a bus to or from the arrays of script.
 * @param w (Web*)
 * @param one (JSValue) the array of channels
 * @param b (const AudioBus*)
 * @param channels (int)
 * @param into (bool) into the arrays
 * @return (bool) whether something is not 0; only out of the arrays
 */
static bool copy_bus(Web* w, JSValue one, const AudioBus* b, int channels, bool into) {
    bool any = false;
    for (int c = 0; c < channels; c++) {
        size_t len;
        f32* v = audio_view(js_get_index(w->cx, one, (u32)c), &len);
        if (len != AUDIO_BLOCK)
            continue;
        if (into && b->silent)
            memset(v, 0, AUDIO_BLOCK * sizeof *v);
        else if (into)
            memcpy(v, b->v[c], AUDIO_BLOCK * sizeof *v);
        for (int i = 0; !into && i < AUDIO_BLOCK; i++) {
            b->v[c][i] = isfinite(v[i]) ? v[i] : 0;
            any |= v[i] != 0;
        }
    }
    return any;
}

/**
 * Give a processor its block.
 * @param w (Web*)
 * @param p (Proc*)
 * @return (void)
 */
static void proc_block(Web* w, Proc* p) {
    JSContext* cx    = w->cx;
    const JSValue io = arrays(w, p), in = js_get_index(cx, io, 0), out = js_get_index(cx, io, 1);
    for (int i = 0; i < p->nin; i++)
        copy_bus(w, js_get_index(cx, in, (u32)i), p->in[i], seen(p, i), true);
    const AudioBus none = {.silent = true};
    for (int i = 0; i < p->nout; i++)
        copy_bus(w, js_get_index(cx, out, (u32)i), &none, p->out[i].channels, true);
    const JSValue params = js_get_index(cx, io, 2);
    for (int i = 0; i < p->nparams; i++) {
        bool same;
        size_t len;
        const f32* v = audio_param_values(audio_param(p->n, i), &same);
        f32* to      = audio_view(js_get(cx, params, str_c(p->names[i])), &len);
        if (len == (same ? 1 : AUDIO_BLOCK))
            memcpy(to, v, len * sizeof *v);
    }
    const JSValue fn = js_get(cx, *p->self, S("process"));
    JSValue r        = fn;
    if (!js_is_exception(fn) && !js_is_function(fn))
        r = js_throw_error(cx, JS_TYPE_ERROR, "The processor has no process().");
    else if (!js_is_exception(fn)) {
        const JSValue argv[] = {in, out, params};
        r                    = js_call(cx, fn, *p->self, 3, argv);
    }
    if (js_is_exception(r)) {
        proc_threw(w, p);
        return;
    }
    p->active = js_to_bool(cx, r);
    for (int i = 0; i < p->nout; i++)
        p->out[i].silent =
            !copy_bus(w, js_get_index(cx, out, (u32)i), &p->out[i], p->out[i].channels, false);
    HOLD(io);
}

/**
 * Let the rendering thread go on.
 * @param ud (void*) Proc
 * @return (void)
 */
static void proc_done(void* ud) {
    Proc* p = ud;
    pthread_mutex_lock(&p->lock);
    p->done = true;
    pthread_cond_signal(&p->wake);
    pthread_mutex_unlock(&p->lock);
    proc_unref(p);
}

/**
 * Tell whether a block is being computed: promise jobs run when it is complete, not between two
 * processors.
 * @param w (const Web*)
 * @return (bool)
 */
bool web_audio_in_block(const Web* w) { return w->audio_world && w->audio_world->block; }

/**
 * Message to the worklet: the block is complete.
 * @param w (Web*)
 * @param ud (void*) AudioWorld
 * @return (void)
 */
static void block_over(Web* w, void* ud) {
    UNUSED(ud);
    w->audio_world->block = false;
}

/**
 * AudioHook.after.
 * @param ud (void*) Proc
 * @return (void)
 */
static void worklet_after(void* ud) {
    AudioWorld* a = ((Proc*)ud)->a;
    if (a->ran)
        web_inbox_post(a->in, 0, block_over, NULL, NULL);
    a->ran = false;
}

/**
 * Message to the worklet: a block is to be computed.
 * @param w (Web*)
 * @param ud (void*) Proc
 * @return (void)
 */
static void proc_run(Web* w, void* ud) {
    Proc* p     = ud;
    p->a->block = true;
    web_enter(w);
    if (p->self && !p->failed)
        proc_block(w, p);
    web_leave(w);
    proc_done(p);
}

/**
 * AudioHook.run of an AudioWorkletNode: the worklet does it, and this thread waits.
 * @param ud (void*) Proc
 * @param n (AudioNode*)
 * @param in (const AudioBus* const*)
 * @param out (AudioBus*)
 * @return (int)
 */
static int worklet_run(void* ud, AudioNode* n, const AudioBus* const* in, AudioBus* out) {
    Proc* p  = ud;
    bool fed = false;
    for (int i = 0; i < p->nin; i++)
        fed |= !in[i]->silent;
    if (!p->active && !fed)
        return AUDIO_RESTS;
    p->n      = n;
    p->in     = in;
    p->out    = out;
    p->done   = false;
    p->a->ran = true;
    atomic_fetch_add(&p->refs, 1);
    web_inbox_post(p->a->in, 0, proc_run, proc_done, p);
    pthread_mutex_lock(&p->lock);
    while (!p->done)
        pthread_cond_wait(&p->wake, &p->lock);
    pthread_mutex_unlock(&p->lock);
    return p->failed ? AUDIO_OVER : AUDIO_GOES;
}

typedef struct WorkletObj {
    WebObj o;
    JSValue ctx;
    AudioCtx* c;
    JSValue port, far;
} WorkletObj;

/**
 * Tracer of AudioWorklet.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void worklet_trace(JSTracer* t, void* p) {
    js_trace(t, ((WorkletObj*)p)->ctx);
    js_trace(t, ((WorkletObj*)p)->port);
    js_trace(t, ((WorkletObj*)p)->far);
}

WEB_CLASS(Worklet, .trace = worklet_trace);
WEB_CLASS(AudioWorklet, .trace = worklet_trace);

WEB_GET(BaseAudioContext, audioWorklet) {
    AudioCtx* c = CTX;
    if (!c->worklet) {
        WorkletObj* o = web_obj_new(w->w, WI_AudioWorklet, sizeof *o);
        o->ctx        = SELF(c);
        o->c          = c;
        c->worklet    = SELF(o);
        JSValue pair[2];
        web_port_pair(w->w, pair);
        o->port = pair[0];
        o->far  = pair[1];
    }
    return c->worklet;
}

WEB_GET(AudioWorklet, port) { return ((WorkletObj*)w->self)->port; }

/**
 * Message to the worklet: its port.
 * @param w (Web*)
 * @param ud (void*) WebMsg
 * @return (void)
 */
static void port_enter(Web* w, void* ud) {
    JSValue ports = 0;
    web_enter(w);
    web_msg_read(w, ud, &ports);
    web_msg_free(ud);
    *web_fn_slot(w, &g_own_port) = js_get_index(w->cx, ports, 0);
    web_leave(w);
}

/**
 * Drop a port that nobody gets.
 * @param ud (void*) WebMsg
 * @return (void)
 */
static void port_drop(void* ud) { web_msg_free(ud); }

/**
 * First message to the worklet: it learns whose it is.
 * @param w (Web*)
 * @param ud (void*) AudioWorld
 * @return (void)
 */
static void world_enter(Web* w, void* ud) { w->audio_world = ud; }

/**
 * Drop the reference that the first message had.
 * @param ud (void*)
 * @return (void)
 */
static void world_drop(void* ud) { world_unref(ud); }

/**
 * Return the worklet of a context, whose thread starts now if it is new.
 * @param w (WCall*)
 * @param c (AudioCtx*)
 * @return (AudioWorldLink*)
 */
static AudioWorldLink* world_of(WCall* w, AudioCtx* c) {
    if (c->world)
        return c->world;
    AudioWorldLink* l = xcalloc(1, sizeof *l);
    AudioWorld* a     = xcalloc(1, sizeof *a);
    l->th             = web_worklet_new(w->w);
    l->a              = a;
    a->refs           = 2;
    a->link           = audio_link_ref(c->link);
    a->in             = web_inbox_ref(web_worklet_inbox(l->th));
    c->world          = l;
    web_inbox_post(a->in, 0, world_enter, world_drop, a);
    WorkletObj* o = web_unwrap(c->worklet, WI_AudioWorklet);
    WVal move     = {.v = o->far, .has = true};
    WebMsg* m     = web_msg_write(w, JS_NULL, &(WSeq){&move, 1});
    o->far        = 0;
    if (m)
        web_inbox_post(a->in, 0, port_enter, port_drop, m);
    return l;
}

/**
 * The global of a worklet is gone.
 * @param w (Web*)
 * @return (void)
 */
void web_audio_world_over(Web* w) {
    if (w->audio_world)
        world_unref(w->audio_world);
    w->audio_world = NULL;
}

/**
 * End the worklet of a context.
 * @param w (Web*)
 * @param c (AudioCtx*)
 * @return (void)
 */
void audio_world_free(Web* w, AudioCtx* c) {
    AudioWorldLink* l = c->world;
    if (!l)
        return;
    c->world   = NULL;
    c->loading = 0;
    web_worklet_stop(w, l->th);
    world_unref(l->a);
    for (size_t i = 0; i < l->known.n; i++)
        described_free(l->known.p[i]);
    vec_free(&l->known);
    vec_free(&l->loads);
    free(l);
}

/**
 * Trace what the worklet of a context holds.
 * @param t (JSTracer*)
 * @param c (AudioCtx*)
 * @return (void)
 */
void audio_world_trace(JSTracer* t, AudioCtx* c) {
    for (size_t i = 0; c->world && i < c->world->loads.n; i++)
        js_trace(t, c->world->loads.p[i].promise);
}

typedef struct Module {
    char* url;
    bool include;
    u64 id;
} Module;

typedef struct Refusal {
    char *name, *message;
} Refusal;

/**
 * Free a request.
 * @param p (void*) Module
 * @return (void)
 */
static void module_free(void* p) {
    free(((Module*)p)->url);
    free(p);
}

/**
 * Free a refusal.
 * @param p (void*) Refusal
 * @return (void)
 */
static void refusal_free(void* p) {
    free(((Refusal*)p)->name);
    free(((Refusal*)p)->message);
    free(p);
}

/**
 * Message to the page: a module ran, or did not.
 * @param c (AudioCtx*)
 * @param id (u64)
 * @param data (void*) Refusal, or NULL
 * @return (void)
 */
static void module_up(AudioCtx* c, u64 id, void* data) {
    const Refusal* no = data;
    AudioWorldLink* l = c->world;
    Web* w            = c->t.o.w;
    for (size_t i = 0; l && i < l->loads.n; i++) {
        if (l->loads.p[i].id != id)
            continue;
        const JSValue p = l->loads.p[i].promise;
        vec_remove(&l->loads, i);
        web_background(w, -1);
        const JSValue self = SELF(c);
        c->loading--;
        audio_ctx_keep(c);
        if (!no)
            js_resolve(w->cx, p, JS_UNDEFINED);
        else if (!strcmp(no->name, "AbortError"))
            js_reject(w->cx, p, web_dom_exception(w, S("AbortError"), str_c(no->message)));
        else {
            js_throw_error(w->cx, JS_SYNTAX_ERROR, "%s", no->message);
            js_reject(w->cx, p, js_take_exception(w->cx));
        }
        HOLD(self);
        return;
    }
}

/**
 * Tell the page how a module fared.
 * @param w (Web*)
 * @param d (JSValue) [id, url]
 * @param error (JSValue)
 * @param threw (bool)
 * @return (JSValue)
 */
static JSValue module_over(Web* w, JSValue d, JSValue error, bool threw) {
    Arena ar      = {0};
    const u64 id  = (u64)js_as_number(js_get_index(w->cx, d, 0));
    const Str url = js_to_str(w->cx, js_get_index(w->cx, d, 1), &ar);
    const int how = threw ? web_module_fate(w, url) : 0;
    Refusal* no   = NULL;
    if (threw && !how)
        web_report_exception(w, error);
    if (how) {
        const Str m = js_to_str(w->cx, js_get(w->cx, error, S("message")), &ar);
        no          = xmalloc(sizeof *no);
        no->name    = str_dupz(how == 1 ? S("AbortError") : S("SyntaxError"));
        no->message = str_dupz(how == 1 ? S("Unable to load a worklet's module.") : m);
    }
    if (w->audio_world)
        audio_tell(w->audio_world->link, module_up, id, no, refusal_free);
    arena_free(&ar);
    return JS_UNDEFINED;
}

/**
 * WebStep: a module ran.
 * @param w (Web*)
 * @param d (JSValue)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue module_ok(Web* w, JSValue d, JSValue v) { return module_over(w, d, v, false); }

/**
 * WebStep: a module threw or did not run.
 * @param w (Web*)
 * @param d (JSValue)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue module_bad(Web* w, JSValue d, JSValue v) { return module_over(w, d, v, true); }

/**
 * Message to the worklet: load a module.
 * @param w (Web*)
 * @param p (void*) Module
 * @return (void)
 */
static void module_run(Web* w, void* p) {
    Module* m = p;
    web_enter(w);
    const JSValue v[]     = {js_number((f64)m->id), web_str(w, str_c(m->url))};
    const JSValue promise = js_promise_new(w->cx);
    web_react(w, promise, module_ok, module_bad, js_array(w->cx, v, 2));
    web_load_worklet_module(w, str_c(m->url), m->include, promise);
    web_leave(w);
    module_free(m);
}

WEB_OP(Worklet, addModule) {
    AudioCtx* c = ((WorkletObj*)w->self)->c;
    Buf url     = {0};
    if (!audio_ctx_alive(w, c))
        return JS_EXCEPTION;
    if (!web_resolve(w->w, w->a[0].s, &url)) {
        buf_free(&url);
        return web_rejected(w->w, web_dom_exception(w->w, S("SyntaxError"),
                                                    S("The URL of the module is not valid.")));
    }
    if (!page_csp_url(w->w->page, S("script"), buf_str(&url))) {
        buf_free(&url);
        return web_rejected(w->w, web_dom_exception(w->w, S("AbortError"),
                                                    S("The policy of the page forbids it.")));
    }
    AudioWorldLink* l = world_of(w, c);
    Module* m         = xmalloc(sizeof *m);
    const int cred    = w->a[1].dict[WD_WorkletOptions_credentials].e;
    *m = (Module){str_dupz(buf_str(&url)), cred == WE_RequestCredentials_include, ++c->ids};
    const Loading k = {m->id, js_promise_new(w->cx)};
    buf_free(&url);
    vec_push(&l->loads, k);
    c->loading++;
    audio_ctx_keep(c);
    web_background(w->w, 1);
    web_inbox_post(l->a->in, 0, module_run, module_free, m);
    return k.promise;
}

WEB_CLASS(AudioWorkletNode, .trace = audio_obj_trace, .finalize = audio_obj_free);

typedef struct MapObj {
    WebObj o;
    JSValue map;
} MapObj;

/**
 * Tracer of AudioParamMap.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void map_trace(JSTracer* t, void* p) { js_trace(t, ((MapObj*)p)->map); }

/**
 * The Map behind an AudioParamMap.
 * @param p (void*)
 * @return (JSValue*)
 */
static JSValue* map_backing(void* p) { return &((MapObj*)p)->map; }

WEB_CLASS(AudioParamMap, .trace = map_trace, .backing = map_backing);

/**
 * Check how many inputs, outputs and channels are wanted.
 * @param w (WCall*)
 * @param d (const WVal*) AudioWorkletNodeOptions
 * @param s (AudioSpec*) is filled in
 * @return (bool) false: threw
 */
static bool read_ports(WCall* w, const WVal* d, AudioSpec* s) {
    const u32 in  = d[WD_AudioWorkletNodeOptions_numberOfInputs].u,
              out = d[WD_AudioWorkletNodeOptions_numberOfOutputs].u;
    const WVal* n = &d[WD_AudioWorkletNodeOptions_outputChannelCount];
    if ((!in && !out) || in > AUDIO_CHANNELS || out > AUDIO_CHANNELS) {
        web_fail(w, "NotSupportedError",
                 "There can be up to %d inputs and outputs, one of them at least.", AUDIO_CHANNELS);
        return false;
    }
    s->inputs  = (int)in;
    s->outputs = (int)out;
    if (!n->has && in == 1 && out == 1)
        return true;
    int* count = arena_array(&w->ar, int, out + 1);
    for (u32 i = 0; i < out; i++)
        count[i] = 1;
    s->out_channels = count;
    if (!n->has)
        return true;
    for (u32 i = 0; i < n->seq.n; i++)
        if (n->seq.v[i].u < 1 || n->seq.v[i].u > AUDIO_CHANNELS) {
            web_fail(w, "NotSupportedError", "An output has 1 to %d channels, not %u.",
                     AUDIO_CHANNELS, n->seq.v[i].u);
            return false;
        }
    if (n->seq.n != out) {
        web_fail(w, "IndexSizeError", "outputChannelCount has %u entries for %u outputs.", n->seq.n,
                 out);
        return false;
    }
    for (u32 i = 0; i < out; i++)
        count[i] = (int)n->seq.v[i].u;
    return true;
}

/**
 * Pack the options of a node and one end of its channel for the processor.
 * @param w (WCall*)
 * @param d (const WVal*)
 * @param port (JSValue) that goes to the processor
 * @return (WebMsg*) NULL: threw
 */
static WebMsg* pack(WCall* w, const WVal* d, JSValue port) {
    static const char* const names[] = {"channelCount", "channelCountMode",
                                        "channelInterpretation"};
    JSContext* cx                    = w->cx;
    JSValue o                        = js_object(cx);
    const WVal *count                = &d[WD_AudioWorkletNodeOptions_outputChannelCount],
               *data                 = &d[WD_AudioWorkletNodeOptions_parameterData],
               *own                  = &d[WD_AudioWorkletNodeOptions_processorOptions];
    js_set(cx, o, S("numberOfInputs"), js_number(d[WD_AudioWorkletNodeOptions_numberOfInputs].u));
    js_set(cx, o, S("numberOfOutputs"), js_number(d[WD_AudioWorkletNodeOptions_numberOfOutputs].u));
    if (count->has) {
        JSValue l = js_array(cx, NULL, 0);
        for (u32 i = 0; i < count->seq.n; i++)
            js_array_push(cx, l, js_number(count->seq.v[i].u));
        js_set(cx, o, S("outputChannelCount"), l);
    }
    if (data->has) {
        JSValue l = js_object(cx);
        for (u32 i = 0; i < data->seq.n; i++)
            js_define(cx, l, data->seq.v[2 * i].s, js_number(data->seq.v[2 * i + 1].d), JS_WEC);
        js_set(cx, o, S("parameterData"), l);
    }
    if (own->has)
        js_set(cx, o, S("processorOptions"), own->v);
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (d[i].has)
            js_set(cx, o, str_c(names[i]), js_get(cx, w->a[2].v, str_c(names[i])));
    WVal move = {.v = port, .has = true};
    WebMsg* m = web_msg_write(w, o, &(WSeq){&move, 1});
    HOLD(o);
    return m;
}

/**
 * Give a node its parameters, with the values from the options.
 * @param w (WCall*)
 * @param o (AudioObj*)
 * @param k (const Proc*) that has their names; script may run meanwhile
 * @param data (const WVal*) parameterData
 * @return (void)
 */
static void give_params(WCall* w, AudioObj* o, const Proc* k, const WVal* data) {
    JSContext* cx = w->cx;
    MapObj* m     = web_obj_new(w->w, WI_AudioParamMap, sizeof *m);
    JSValue self  = SELF(m);
    m->map        = js_map_new(cx, false);
    o->thing2     = self;
    for (int i = 0; i < k->nparams; i++) {
        AudioParam* p = audio_param(o->n, i);
        js_map_put(cx, m->map, web_str(w->w, str_c(k->names[i])),
                   audio_param_js(w->w, o, i, false));
        for (u32 j = 0; data->has && j < data->seq.n; j++)
            if (str_eq(data->seq.v[2 * j].s, str_c(k->names[i])))
                audio_param_set(p, (f32)data->seq.v[2 * j + 1].d);
    }
}

/**
 * Return what was registered under a name.
 * @param c (const AudioCtx*)
 * @param name (Str)
 * @return (const Described*) or NULL
 */
static const Described* known(const AudioCtx* c, Str name) {
    for (size_t i = 0; c->world && i < c->world->known.n; i++)
        if (str_eq(str_c(c->world->known.p[i]->name), name))
            return c->world->known.p[i];
    return NULL;
}

WEB_CTOR(AudioWorkletNode) {
    AudioCtx* c        = w->a[0].p;
    const WVal* d      = w->a[2].dict;
    const Described* k = known(c, w->a[1].s);
    AudioSpec s        = {.kind = AUDIO_HOOK};
    if (!k)
        return web_fail(w, "InvalidStateError",
                        "The node name '" STR_FMT "' is not defined in AudioWorkletGlobalScope.",
                        STR_ARG(w->a[1].s));
    if (!read_ports(w, d, &s))
        return JS_EXCEPTION;
    AudioObj* o = web_obj_new_ctor(w, sizeof *o);
    if (!o)
        return JS_EXCEPTION;
    JSValue self = SELF(o), pair[2];
    web_port_pair(w->w, pair);
    WebMsg* m = pack(w, d, pair[1]);
    if (!m)
        return JS_EXCEPTION;
    AudioWorld* a = c->world->a;
    Proc* p       = xcalloc(1, sizeof *p);
    *p            = (Proc){.refs    = 1,
                           .a       = a,
                           .id      = c->ids + 1,
                           .nin     = s.inputs,
                           .nout    = s.outputs,
                           .nparams = k->n,
                           .options = m,
                           .active  = true,
                           .name    = str_dupz(str_c(k->name)),
                           .names   = xcalloc((size_t)k->n + 1, sizeof(char*))};
    for (int i = 0; i < k->n; i++)
        p->names[i] = str_dupz(str_c(k->names[i]));
    atomic_fetch_add(&a->refs, 1);
    pthread_mutex_init(&p->lock, NULL);
    pthread_cond_init(&p->wake, NULL);
    s.nparams = k->n;
    s.ranges  = k->ranges;
    s.hook    = (AudioHook){worklet_run, proc_free, worklet_after, p, true};
    if (!audio_obj_init(w, o, c, &s, d)) {
        proc_unref(p);
        return JS_EXCEPTION;
    }
    atomic_fetch_add(&p->refs, 1);
    web_inbox_post(a->in, 0, proc_make, proc_unref, p);
    o->thing = pair[0];
    give_params(w, o, p, &d[WD_AudioWorkletNodeOptions_parameterData]);
    audio_obj_busy(o, true);
    HOLD(self);
    return self;
}

WEB_GET(AudioWorkletNode, parameters) { return AOBJ->thing2; }

WEB_GET(AudioWorkletNode, port) { return AOBJ->thing; }
