#ifndef JS_DEBUG_H
#define JS_DEBUG_H
#include "internal.h"
#include "jsdebug.h"

typedef struct Breakpoint {
    int number;
    u32 script, at;
    char* condition;
} Breakpoint;

typedef struct JSDebug {
    JSDebugHooks hooks;
    VEC(Script*) scripts;
    VEC(Breakpoint) breaks;
    VEC(u32) places;
    bool collecting;
    bool armed;
    bool ignoring;
    bool stopped;
    int busy;
    int hushed;
    int numbers;
    JSDebugStep step;
    bool asked;
    ptrdiff_t depth;
    JSDebugThrows throws;
    JSValue last_thrown;
} JSDebug;

enum { STOP_ALWAYS = 1, STOP_NEVER };

void jd_compiled(JSContext* cx, Script* s);
bool jd_statement(JSContext* cx, bool always, u32 at);
void jd_thrown(JSContext* cx);
void jd_trace(JSTracer* t, JSRuntime* rt);
void jd_free(JSRuntime* rt);
#endif
