#ifndef COUNTER_TAB_H
#define COUNTER_TAB_H
#include "css_int.h"

typedef struct CounterWeight {
    i32 value;
    const char* symbol;
} CounterWeight;

typedef struct CounterDef {
    const char* name;
    u16 system;
    const char* extends;
    bool ranged;
    i32 from, to;
    const char* const* symbols;
    const CounterWeight* additive;
    i32 pad;
    const char* pad_symbol;
    const char *negative, *suffix, *fallback;
} CounterDef;

#define CTR_INF INT32_MAX
#define EXTENDS(z) .system = KW_extends, .extends = z
#define RANGE(a, b) .ranged = true, .from = a, .to = b
#define PAD(n, z) .pad = n, .pad_symbol = z
#define SYMBOLS(...)                                                                               \
    .symbols = (const char* const[]) { __VA_ARGS__, NULL }
#define ADDITIVE(...)                                                                              \
    .additive = (const CounterWeight[]) {                                                          \
        __VA_ARGS__, { 0, NULL }                                                                   \
    }
extern const CounterDef css_counter_defs[];
extern const int css_ncounter_defs;
#endif
