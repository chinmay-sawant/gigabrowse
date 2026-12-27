#ifndef JS_WASM_FN_H
#define JS_WASM_FN_H
#include "wasm.h"
#include "wasm_ops.h"

enum { WO_SLOT, WO_LOCAL, WO_CONST };

typedef struct WOpnd {
    u8 type, kind;
    u16 slot;
    u32 local;
    u64 k;
} WOpnd;

typedef enum {
    WB_FUNC,
    WB_BLOCK,
    WB_LOOP,
    WB_IF,
    WB_ELSE,
    WB_TRY,
    WB_CATCH,
    WB_CATCH_ALL,
    WB_TRY_TABLE
} WBlockKind;

typedef struct WCtl {
    u8 kind;
    bool dead_entry, unreachable;
    u32 height;
    u32 sp;
    const u8 *pt, *rt;
    u16 np, nr;
    i32 label;
    i32 chain;
    i32 hchain;
    i32 else_at;
    u32 seq, start, pend;
    u32 body_end;
} WCtl;

typedef struct WPend {
    WHandler h;
    u32 ctl;
} WPend;

typedef struct WFn {
    WDec* d;
    VEC(WOpnd) st;
    VEC(WCtl) ctl;
    VEC(WIns) out;
    VEC(WHandler) hs;
    VEC(WPend) pend;
    VEC(u8) lt;
    VEC(u16) lslot;
    VEC(u16) nalias;
    u32 sp, max_sp;
    u32 lazy;
    i32 last;
    u32 ntry;
    bool dead;

} WFn;

#define WLAZY_DEPTH 256

u32 we_emit(WFn* f, WOp op, u32 a, u32 b, u32 c);
void we_word(WFn* f, u64 w);
void we_move(WFn* f, u8 type, u32 to, u32 from);
void we_op(WFn* f, WOp op, u8 type, u32 b, u32 c);
u16 we_push(WFn* f, u8 type);
void we_push_const(WFn* f, u8 type, u64 k);
void we_push_local(WFn* f, u32 local);
WOpnd we_pop(WFn* f);
void we_retype(WFn* f, WOpnd o, u8 type);
u16 we_use(WFn* f, WOpnd* o);
void we_flush(WFn* f, u32 n);
void we_set_local(WFn* f, u32 local, WOpnd o);
void we_bind(WFn* f, i32* chain);
i32 we_cond(WFn* f, WOpnd* cond, bool when);
void we_settle(WFn* f, const WCtl* c, const u8* types, u32 n);
void we_branch(WFn* f, WCtl* c);
void we_link(WFn* f, WCtl* c, u32 word);
const u8* we_label(const WCtl* c, u32* n);
void we_return(WFn* f, const WCtl* fn);
#endif
