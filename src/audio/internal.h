#ifndef AUDIO_INTERNAL_H
#define AUDIO_INTERNAL_H
#include "audio.h"
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>

#pragma STDC FP_CONTRACT OFF

#define PI 3.14159265358979323846
#define N AUDIO_BLOCK
#define QUIET 1e-20

typedef struct Move {
    u8 kind;
    f32 v;
    f64 t, x;
    f32* curve;
    size_t n;
} Move;

typedef struct Link {
    AudioNode* from;
    int out;
} Link;

typedef VEC(Link) Links;

struct AudioParam {
    AudioNode* node;
    AudioRange r;
    Links links;
    Move at;
    f64 at_v;
    VEC(Move) next;
    bool same;
    bool fresh;
    f32 v[N];
    _Atomic f32 now;
    _Atomic f32 asked;
    atomic_int asks;
};

typedef struct Input {
    Links links;
    AudioBus bus;
    int room;
} Input;

typedef struct Ops {
    u8 nparams;
    AudioRange ranges[9];
    size_t size;
    void (*run)(AudioNode* n, const AudioBus* const* in);
    void (*free)(AudioNode* n);
} Ops;

struct AudioNode {
    AudioGraph* g;
    const Ops* ops;
    AudioKind kind;
    int ninputs, noutputs, nparams;
    Input* in;
    AudioBus* out;
    int* out_room;
    AudioParam* p;
    void* my;
    void* ud;
    int channels;
    u8 mode;
    bool discrete;
    AudioHook hook;
    int* hook_channels;
    bool dropped, looped, muted, marked, source;
    int low, index;
    bool on_stack;
    bool started, over, resting;
    f64 from, until;
};

typedef struct Command {
    void (*run)(struct Command* c);
    AudioNode *a, *b;
    AudioParam* p;
    int i, k;
    f64 x, y, z;
    f32 v;
    void* mem;
    size_t n;
} Command;

struct AudioGraph {
    atomic_int refs;
    f32 rate;
    int channels;
    AudioOwner owner;
    pthread_mutex_t news_lock;
    bool quiet;
    atomic_ullong frame;
    pthread_mutex_t rendering;
    pthread_mutex_t lock;
    VEC(Command) queue;
    VEC(AudioNode*) nodes;
    VEC(AudioNode*) order;
    bool stale;
    int drops;
    u32 quiet_blocks;
    AudioNode *out, *listener;
    f32* const* sink;
    pthread_mutex_t halt_lock;
    pthread_cond_t halt_wake;
    VEC(u64) halts;
    bool halted;
};

void graph_do(AudioGraph* g, Command c);
void graph_tell(AudioGraph* g, AudioNews what, void* ud);

void param_run(AudioParam* p, u64 frame);
void param_free(AudioParam* p);
void param_init(AudioParam* p, AudioNode* n, AudioRange r);

void bus_room(AudioBus* b, int* room, int channels);
void bus_mix(AudioBus* to, const AudioBus* from, bool discrete);
AudioBus* node_out(AudioNode* n, int i, int channels);
void node_silent(AudioNode* n, int i);
void bus_clear(AudioBus* b);

int source_span(AudioNode* n, int* to);
void source_over(AudioNode* n);

extern const Ops gain_ops, delay_ops, biquad_ops, iir_ops, shaper_ops, stereo_ops, panner_ops,
    convolver_ops, compressor_ops, analyser_ops, splitter_ops, merger_ops, constant_ops,
    oscillator_ops, buffer_ops, listener_ops, hook_ops, destination_ops;

void delay_write(AudioNode* n, const AudioBus* in);
void delay_make(AudioNode* n, f64 max);
#endif
