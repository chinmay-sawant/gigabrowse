#ifndef JIT_FLOW_H
#define JIT_FLOW_H
#include "jit.h"
#include "bytecode.h"

typedef u16 Types;

enum {
    TY_INT    = 1,
    TY_DOUBLE = 2,
    TY_UNDEF  = 4,
    TY_NULL   = 8,
    TY_BOOL   = 16,
    TY_OBJECT = 32,
    TY_STRING = 64,
    TY_CELL   = 128,
    TY_EMPTY  = 256,
    TY_RAW    = 512,
    TY_NUMBER = TY_INT | TY_DOUBLE,
    TY_PTR    = TY_OBJECT | TY_STRING | TY_CELL,
    TY_VALUE  = TY_NUMBER | TY_UNDEF | TY_NULL | TY_BOOL | TY_PTR,
    TY_ANY    = TY_VALUE | TY_EMPTY | TY_RAW
};

enum {
    JOP_CHARPIN = 246,
    JOP_ROUND,
    JOP_HOISTED,
    JOP_HOIST,
    JOP_LENPIN,
    JOP_PUTPIN,
    JOP_GETPIN,
    JOP_PIN,
    JOP_ENVOF,
    JOP_INLINE,
    PIN_LENGTH = 0xFE
};

_Static_assert(OP_COUNT <= JOP_CHARPIN, "numbers of their own");

typedef struct JitIns {
    const u16* p;
    FnCode* c;
    u32 pc;
    u32 fallback;
    u8 op, x, len;
    bool calm;
} JitIns;

typedef struct JitRegs {
    u32 reads[8], writes[4];
    u32 nreads, nwrites;
    u32 range, nrange;
    u32 clobber;
    bool all;
} JitRegs;

typedef struct JitBlock {
    u32 start, end;
    u32 loop_end;
    u32 njumps;
    bool external;
    bool reached;
    bool cold;
    Types* types;
} JitBlock;

typedef struct JitOrigin {
    u32 pc;
    u32 fallback;
    u16 code;
    bool cold;
    bool calm;
} JitOrigin;

enum { JIT_MAX_CODES = 64, JIT_MAX_PINS = 24 };

typedef struct JitPin {
    u32 object, at;
    u8 x;
    u8 from;
    const IC* ic;
    u32 hops, slot;
    u32 start, end;
} JitPin;

typedef struct JitFlow {
    FnCode* c;
    const u16* bc;
    u32 nbc;
    const Handler* handlers;
    JitOrigin* origin;
    FnCode** codes;
    JSFunction** fns;
    u32 ncodes;
    JitPin pins[JIT_MAX_PINS];
    u32 npins;
    u32 nregs, words;
    u32 nwindow;
    u32 nblocks, nins;
    JitBlock* blocks;
    u32* block_at;
    u32* ins_at;
    u64* live_in;
    u64* live_out;
} JitFlow;

enum { JIT_MAX_REGS = 255, JIT_MAX_UNITS = 30000 };

extern const u8 jit_ins_len[256];

/**
 * Decode the instruction at pc.
 * @param f (const JitFlow*)
 * @param pc (u32)
 * @return (JitIns)
 */
static inline JitIns jit_ins(const JitFlow* f, u32 pc) {
    const u16* p = f->bc + pc;
    u8 op = (u8)p[0], x = (u8)(p[0] >> 8);
    if (!f->origin)
        return (JitIns){p, f->c, pc, 0, op, x, jit_ins_len[op], false};
    const JitOrigin* o = &f->origin[pc];
    return (JitIns){p, f->codes[o->code], pc, o->fallback, op, x, jit_ins_len[op], o->calm};
}

/**
 * Return where the interpreter does what is at pc.
 * @param f (const JitFlow*)
 * @param pc (u32)
 * @return (u32)
 */
static inline u32 jit_origin(const JitFlow* f, u32 pc) { return f->origin ? f->origin[pc].pc : pc; }

/**
 * Tell whether a register is in a set.
 * @param set (const u64*)
 * @param r (u32)
 * @return (bool)
 */
static inline bool reg_in(const u64* set, u32 r) { return set[r / 64] >> (r % 64) & 1; }

bool jflow_known(u8 op);
i32 jflow_jump(JitIns i, u32* target);
bool jflow_ends(u8 op);
void jflow_regs(JitIns i, JitRegs* r);
bool jflow_mentions(JitIns i, u32 r);
void jflow_step(const JitFlow* f, JitIns i, Types* t);
Types jflow_type_of(JSValue v);
JSValue jflow_constant(JitIns i);
bool jflow_doubles(u8 x, Types a, Types b);
bool jflow_generic(u8 x, Types a, Types b);
bool jflow_unseen(const JitFlow* f, u32 pc);
bool jflow_elem_any(u8 x, Types o, Types k);
Types jflow_elem_type(u8 x);
JitIntrinsic jflow_intrinsic(JitIns i);
Types jflow_intrinsic_type(JitIntrinsic id);
bool jflow_build(JitFlow* f, FnCode* c);
void jflow_free(JitFlow* f);
void jflow_lives(JitFlow* f, FnCode* c);
void jflow_replace(JitFlow* f, u16* bc, JitOrigin* origin, u32 n, const u32* moved);

extern const char* const jit_formats[256];
void jinline_calls(JitFlow* f);
bool jinline_calm(JitIns i);

enum { JE_NOTHING, JE_GIVES_UP = 1, JE_STORES = 2, JE_NEVER = 4 };

u32 jinline_effect(JitIns i);
bool jinline_maths(u8 op);

void jmelt_objects(JitFlow* f);

void jpin_loops(JitFlow* f);
#endif
