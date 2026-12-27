#ifndef WASM_JIT_H
#define WASM_JIT_H
#include "jit_asm.h"
#include "wasm.h"
#include "wasm_asm.h"
#include "wasm_ops.h"

enum {
    X_FP = 19,
    X_MEM,
    X_INST,
    X_TICKS,
    X_FAR  = 14,
    X_ADDR = 15,
    X_T0   = 16,
    X_T1   = 17,
    X_LR   = 30
};

enum { V_T0 = 29, V_T1, V_T2 };

typedef enum { RC_G, RC_F, RC_V } RegClass;

typedef struct WRef {
    u16 slot;
    u8 cls;
    bool mem, def;
} WRef;

typedef enum { LOC_NONE, LOC_MEM, LOC_G, LOC_F, LOC_K } Loc;

#define WEB_NONE UINT32_MAX

typedef struct WWeb {
    u64 k, k2;
    u32 alias;
    u32 from, to;
    u32 range;
    u32 hint;
    f32 weight, cross;
    u32 uses;
    u16 slot;
    u8 cls, loc, reg;
    u8 hreg;
    bool global;
    bool konst, home;
} WWeb;

enum { NOREG = 0xFF };

typedef struct WRange {
    u32 from, to, next;
} WRange;

typedef struct WSave {
    u32 at, web;
} WSave;

typedef struct WBlk {
    u32 start, end;
    f32 weight;
    bool loops;
} WBlk;

typedef struct WCallAt {
    u32 at;
    f64 sum;
} WCallAt;

typedef struct WCur {
    u32 stamp, web, version, last_def, def_stamp;
} WCur;

typedef struct WFlow {
    const WModule* m;
    const WCode* c;
    const WSig* sig;
    VEC(WRef) ops;
    VEC(u8) lead;
    VEC(WBlk) blocks;
    VEC(WWeb) webs;
    VEC(u32) refs;
    VEC(WRange) ranges;
    VEC(WSave) saves;
    VEC(WCallAt) calls;
    VEC(WCur) cur;
    VEC(u32) dense;
    VEC(u32) slots;
    VEC(u32) web_of;
    VEC(u8) form;
    VEC(u64) sets;
    VEC(u32) open;
    VEC(u32) order;
    VEC(u64) taken;
    u32 words, taken_words;
    u64 effort;
    u32 used_g, used_f;
} WFlow;

u32 wflow_len(const WIns* i);
void wflow_ops(WFlow* f, const WIns* i);
const WSig* wflow_callee(const WFlow* f, const WIns* i);
bool wflow_is_call(const WIns* i);
WWeb* wflow_enters(const WFlow* f, u32 slot);
bool wflow_build(WFlow* f, const WModule* m, const WSig* sig, const WCode* c);
void wflow_free(WFlow* f);

typedef struct WArgs {
    u32 g, f, slot;
} WArgs;

typedef struct WPlace {
    u8 cls, reg;
    u32 slot;
} WPlace;

/**
 * Where the next argument of a function goes.
 * @param a (WArgs*) zero before the first
 * @param type (u8)
 * @return (WPlace)
 */
static inline WPlace warg_next(WArgs* a, u8 type) {
    WPlace p = {.cls  = type == WT_V128       ? RC_V
                        : wasm_is_float(type) ? RC_F
                                              : RC_G,
                .slot = a->slot,
                .reg  = NOREG};
    u32* n   = p.cls == RC_G ? &a->g : &a->f;
    if (*n < 8)
        p.reg = (u8)(*n)++;
    a->slot += wasm_width(type);
    return p;
}

typedef struct WCallFix {
    u32 at, func;
} WCallFix;

typedef struct WSite {
    u32 at, pc;
} WSite;

typedef struct WObj {
    u32* code;
    WCallFix* fixes;
    WSite* sites;
    u32* lands;
    u32 n, nfixes, nsites;
} WObj;

typedef enum {
    WS_ENTER,
    WS_THUNK,
    WS_SWITCH,
    WS_HELP,
    WS_POLL,
    WS_TRAP,
    WS_OOB,
    WS_OVERFLOW,
    WS_COUNT
} WStub;

typedef enum {
    WTRAP_UNREACHABLE,
    WTRAP_MEMORY,
    WTRAP_DIV_ZERO,
    WTRAP_REM_ZERO,
    WTRAP_OVERFLOW,
    WTRAP_CONVERT,
    WTRAP_TABLE,
    WTRAP_SIGNATURE,
    WTRAP_NULL_REF,
    WTRAP_UNALIGNED,
    WTRAP_COUNT
} WTrapKind;

#define WFIX_STUB 0xF0000000u

typedef struct WLit {
    Label at;
    u64 k, k2;
    bool wide;
} WLit;

typedef struct WMove {
    WWeb from;
    u8 cls, loc, reg;
    u32 slot;
} WMove;

typedef struct WLate {
    Label at, back;
} WLate;

typedef struct WJit {
    WFlow f;
    Asm a;
    const WIns* i;
    u32 pc, ref;
    u32 save;
    VEC(Label) labels;
    VEC(u32) block_at;
    VEC(WCallFix) fixes;
    VEC(WSite) sites;
    VEC(WLit) lits;
    VEC(WLate) polls;
    VEC(WMove) moves;
    Label traps[WTRAP_COUNT];
    u32 trapped;
    Label leave, overflow;
    bool framed, checked, leaves;
    u32 frame, kept_g, kept_f;
    u32 addr_web, addr_off;
    bool flags;
    Cond cond;
} WJit;

bool wjit_compile(WJit* j, const WModule* m, u32 func, const WCode* c, WObj* o);
void wjit_free(WJit* j);
bool wjit_resolve(Asm* a);

WWeb* wj_next(WJit* j);
u32 wj_use(WJit* j, RegClass c, u32 tmp);
u32 wj_use2(WJit* j, const WWeb* w, RegClass c, u32 tmp);
u32 wj_def(WJit* j, RegClass c, u32 tmp);
void wj_done(WJit* j, RegClass c, u32 r);
void wj_const(WJit* j, u32 r, u64 k, bool wide);
void wj_literal(WJit* j, RegClass c, u32 r, u64 k, u64 k2);
void wj_slot(WJit* j, bool store, RegClass c, u32 r, u32 slot);
Label wj_trap(WJit* j, WTrapKind k);
u32 wj_address(WJit* j, u32 offset);
void wj_access(WJit* j, u32 bits, u32 t, u32 size, u32 offset);
void wj_helper(WJit* j, void* fn);
void wj_call_stub(WJit* j, WStub s);
void wj_save(WJit* j);
void wj_restore(WJit* j);
void wj_to_memory(WJit* j, const WRef* r);

void wj_shuffle(WJit* j);

bool wj_number(WJit* j);
Label wj_target(const WJit* j, const WIns* word);
bool wj_control(WJit* j);
void wj_by_slots(WJit* j, void* fn, const char* what, u32 k1, u32 k2);
void wj_atomic(WJit* j);
void wj_enter(WJit* j);
void wj_leave(WJit* j, bool ret);
void wj_simd(WJit* j);
void wj_simd_mem(WJit* j);

typedef struct WNative WNative;

WNative* wasm_native_new(const WModule* m);
void wasm_native_function(WJit* j, WNative* n, const WModule* m, u32 i);
void wasm_native_install(WModule* m, WNative* n);
void wasm_native_drop(WNative* n);

typedef enum { WN_THROWN, WN_FINE, WN_TRAPPED } WOutcome;

u64 wn_mem_copy(WInst* in, u32 dst, u32 src, u32 n);
u64 wn_mem_fill(WInst* in, u32 dst, u32 v, u32 n);
u64 wn_mem_init(WInst* in, u32 dst, u32 src, u32 n, u32 seg);
u64 wn_mem_grow(WInst* in, u32 pages, WSlot* s, WSlot* top);
u64 wn_drop(WInst* in, u32 data, u32 seg);
u64 wn_table(WInst* in, u32 op_table, u32 word, WSlot* s, WSlot* top);
u64 wn_ref_func(WInst* in, u32 func, WSlot* s, WSlot* top);
u64 wn_throw(WInst* in, u32 tag, const WSlot* s, WSlot* top);
u64 wn_atomic(WInst* in, u32 sub, u32 offset, WSlot* s, WSlot* top);
u64 wn_throw_ref(WInst* in, u64 v, WSlot* top);
#endif
