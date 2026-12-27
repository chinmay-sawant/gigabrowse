#ifndef SHELL_SCRIPTLETS_H
#define SHELL_SCRIPTLETS_H
#include "engine.h"
#include "needle.h"

enum { ARGS_MAX = 12, CHAIN_MAX = 12 };

typedef enum {
    SL_NONE,
    SL_SET,
    SL_ABORT_READ,
    SL_ABORT_WRITE,
    SL_ABORT_SCRIPT,
    SL_NO_LISTENER,
    SL_NO_TIMEOUT,
    SL_NO_INTERVAL,
    SL_NO_FRAME,
    SL_FAST_TIMEOUT,
    SL_FAST_INTERVAL,
    SL_NO_OPEN,
    SL_NO_EVAL,
    SL_NO_ALERT,
    SL_PRUNE,
    SL_PRUNE_FETCH,
    SL_PRUNE_XHR,
    SL_REPLACE_FETCH,
    SL_REPLACE_XHR,
    SL_NO_FETCH,
    SL_NO_XHR,
    SL_COOKIE,
    SL_COOKIE_RELOAD,
    SL_LOCAL_ITEM,
    SL_SESSION_ITEM,
    SL_REMOVE_COOKIE,
    SL_REMOVE_ATTR,
    SL_REMOVE_CLASS,
    SL_SET_ATTR,
    SL_CLEAN_LINK,
    SL_REMOVE_TEXT,
    SL_CLICK
} ScriptletKind;

typedef struct Scriptlet {
    u32 id, doc;
    ScriptletKind kind;
    bool trusted;
    bool done;
    bool asking;
    int step;
    f64 since;
    Arena a;
    Str args[ARGS_MAX];
    int nargs;
    Needle one, two;
} Scriptlet;

bool scriptlet_known(Str call, bool trusted);
bool scriptlet_refuses(Str call);
void scriptlets_begin(Page* p, const Str* calls, size_t n);
f64 scriptlets_again(Page* p);
bool scriptlets_refuse(u32 doc, Str text);
void scriptlets_left(u32 doc);
void scriptlets_trim(void);

Scriptlet* scriptlet_of(JSValue callee);
JSValue scriptlet_fn(JSContext* cx, const Scriptlet* s, Str name, JSNative fn, int length,
                     int magic, JSValue a, JSValue b);
bool scriptlet_wrap(JSContext* cx, const Scriptlet* s, JSValue owner, Str name, JSNative fn,
                    JSValue more);
JSValue scriptlet_getter(JSContext* cx, JSValue owner, Str name, bool setter);
JSValue scriptlet_noop(JSContext* cx);
void scriptlet_quiet(JSContext* cx);
void trap_begin(JSContext* cx, Scriptlet* s);
void fetching_begin(JSContext* cx, Scriptlet* s);
void task_begin(Page* p, JSContext* cx, Scriptlet* s);
f64 task_again(Page* p, Scriptlet* s);
void element_drop_class(Element* e, Str name);
#endif
