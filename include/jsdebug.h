#ifndef JSDEBUG_H
#define JSDEBUG_H
#include "js.h"

typedef enum { JSD_BREAKPOINT, JSD_STEP, JSD_STATEMENT, JSD_ASKED, JSD_THROWN } JSDebugWhy;

typedef enum { JSD_GO, JSD_INTO, JSD_OVER, JSD_OUT } JSDebugStep;

typedef enum { JSD_NO_THROWS, JSD_UNCAUGHT, JSD_ALL_THROWS } JSDebugThrows;

typedef struct JSDebugStop {
    JSDebugWhy why;
    JSValue thrown;
    bool uncaught;
    int hit;
} JSDebugStop;

typedef struct JSDebugHooks {
    void* ud;
    void (*script)(void* ud, JSContext* cx, u32 id);
    void (*stopped)(void* ud, JSContext* cx, const JSDebugStop* s);
} JSDebugHooks;

bool js_debug_on(JSRuntime* rt, const JSDebugHooks* h);
bool js_debug_off(JSRuntime* rt);
bool js_debugging(const JSRuntime* rt);

typedef struct JSDebugScript {
    u32 id;
    JSContext* cx;
    Str url, source;
    Str source_map;
    int line;
    int end_line, end_col;
    bool module, eval;
} JSDebugScript;

int js_debug_scripts(JSRuntime* rt, u32* out, int cap);
bool js_debug_script(JSRuntime* rt, u32 id, JSDebugScript* out);

typedef struct JSDebugPlace {
    int line, col;
} JSDebugPlace;

int js_debug_places(JSRuntime* rt, u32 script, JSDebugPlace* out, int cap);
int js_debug_break(JSRuntime* rt, u32 script, int line, int col, Str condition, JSDebugPlace* at);
void js_debug_unbreak(JSRuntime* rt, int number);
void js_debug_breaks_active(JSRuntime* rt, bool on);
void js_debug_step(JSRuntime* rt, JSDebugStep how);
void js_debug_idle(JSRuntime* rt);
void js_debug_throws(JSRuntime* rt, JSDebugThrows which);

typedef struct JSDebugFrame {
    JSContext* cx;
    u32 script;
    Str name;
    int line, col, fn_line, fn_col;
    JSValue self;
    JSValue fn;
} JSDebugFrame;

int js_debug_nframes(JSRuntime* rt);
bool js_debug_frame(JSRuntime* rt, int i, JSDebugFrame* out);

typedef enum {
    JSD_LOCAL,
    JSD_BLOCK,
    JSD_CATCH,
    JSD_CLOSURE,
    JSD_WITH,
    JSD_MODULE,
    JSD_SCRIPT,
    JSD_GLOBAL
} JSDebugScopeKind;

typedef struct JSDebugScope {
    JSDebugScopeKind kind;
    JSValue vars;
} JSDebugScope;

int js_debug_scopes(JSRuntime* rt, int frame, JSDebugScope* out, int cap);
bool js_debug_set(JSRuntime* rt, int frame, int scope, Str name, JSValue v);
JSValue js_debug_eval(JSRuntime* rt, int frame, Str src);
void js_debug_hush(JSRuntime* rt, bool on);

typedef struct JSDebugProp {
    JSValue key;
    JSValue value, get, set;
    int attrs;
    bool accessor;
} JSDebugProp;

bool js_debug_props(JSContext* cx, JSValue obj, u32 max, void (*fn)(void* ud, const JSDebugProp* p),
                    void* ud);
JSValue js_debug_proto(JSContext* cx, JSValue obj);
void js_debug_entries(JSValue obj, void (*fn)(void* ud, JSValue key, JSValue value), void* ud);
void js_debug_class(JSContext* cx, JSValue obj, Buf* out);
void js_debug_text(JSContext* cx, JSValue obj, Buf* out);
bool js_is_proxy(JSValue v);
const char* js_debug_kind(JSValue v);
Str js_debug_source(JSValue fn);
bool js_debug_function(JSValue fn, u32* script, int* line, int* col);

void js_debug_stack(JSRuntime* rt, void (*fn)(void* ud, Str name, Str url, int line, int col),
                    void* ud);
void js_debug_heap(JSContext* cx, void (*fn)(void* ud, Str name, u64 count, u64 bytes), void* ud);
#endif
