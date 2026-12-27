#ifndef CLONE_H
#define CLONE_H
#include "builtin.h"
#include "typed.h"
#include "wasm.h"

enum {
    T_UNDEF,
    T_NULL,
    T_TRUE,
    T_FALSE,
    T_INT,
    T_F64,
    T_STR8,
    T_STR16,
    T_BIG,
    T_REF,
    T_OBJ,
    T_ARR,
    T_DATE_,
    T_RE,
    T_BOXED,
    T_MAP_,
    T_SET_,
    T_ERR,
    T_BUF,
    T_SBUF,
    T_XBUF,
    T_VIEW,
    T_HOST_REF,
    T_HOST_BYTES,
    T_STOP,
    T_KEY_IDX,
    T_WASM
};

typedef struct Moved {
    u8* data;
    size_t len, max;
    bool resizable;
} Moved;

struct JSCloned {
    Buf b;
    VEC(SharedMem*) shared;
    VEC(Moved) moved;
    VEC(JSValue*) hosts;
    VEC(WModule*) mods;
    JSRuntime* rt;
};
#endif
