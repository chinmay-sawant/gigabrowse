#ifndef PROBE_H
#define PROBE_H
#include "sandbox.h"

typedef struct Target {
    Str home, secret, folder;
    Str socket;
    Str memory;
    Str program;
    u32 port;
    u64 pid;
} Target;

enum { ESCAPED = 42, HELD = 43 };

typedef struct Try {
    const char* name;
    bool (*escape)(const Target* t, const char* arg);
    const char* arg;
    u32 allowed;
} Try;

#define MAY_NET (1u << SB_NETWORK)
#define MAY_GPU (1u << SB_GPU)
#define MAY_JIT (1u << SB_RENDERER_JIT)
#define MAY_WITHOUT_LAYER (1u << 31)
#endif
