#include "../../src/js/wasm.h"
#include "js.h"
#include "wasm_mod.h"

static u64 rs;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    rs ^= rs << 13;
    rs ^= rs >> 7;
    rs ^= rs << 17;
    return (u32)((rs >> 20) % n);
}

enum { NFUNCS = 7, NHOST = 3, NGLOBALS = 7, MAX_LABELS = 24, FUEL = 0, TABLE_SIZE = 12 };

static const char* const g_hosts[NHOST] = {"id:i", "ilf:d", "xi:x"};
static const char g_types[]             = "ilfdvx";

static const char g_globals[NGLOBALS + 1] = "iilfdvx";

typedef struct LabelType {
    char t[4];
} LabelType;

typedef struct Gen {
    Buf b;
    char sigs[NHOST + NFUNCS][24];
    char locals[32];
    u32 nlocals, self, depth, size;
    u32 own;
    LabelType labels[MAX_LABELS];
    u32 nlabels;
    bool exceptions;
} Gen;

static void expr(Gen* g, char t);
static void statement(Gen* g);

/**
 * Place of a type in g_types.
 * @param t (char)
 * @return (u32)
 */
static u32 type_number(char t) { return (u32)(strchr(g_types, t) - g_types); }

/**
 * Append one byte of code.
 * @param g (Gen*)
 * @param op (u32)
 * @return (void)
 */
static void op(Gen* g, u32 op) { buf_putc(&g->b, (char)op); }

/**
 * Append an instruction with one number behind it.
 * @param g (Gen*)
 * @param code (u32)
 * @param n (u32)
 * @return (void)
 */
static void op1(Gen* g, u32 code, u32 n) {
    op(g, code);
    leb(&g->b, n);
}

/**
 * Append a signed LEB128 number.
 * @param b (Buf*)
 * @param v (i64)
 * @return (void)
 */
static void sleb(Buf* b, i64 v) {
    for (;;) {
        u8 byte = v & 127;
        v >>= 7;
        bool last = (v == 0 && !(byte & 64)) || (v == -1 && byte & 64);
        buf_putc(b, (char)(last ? byte : byte | 128));
        if (last)
            return;
    }
}

/**
 * A number that is interesting at the edges.
 * @return (i64)
 */
static i64 number(void) {
    static const i64 edges[] = {0,         1,         -1,         2,          7,          8,
                                31,        32,        63,         64,         127,        128,
                                255,       256,       32767,      32768,      65535,      65536,
                                INT32_MAX, INT32_MIN, UINT32_MAX, INT64_MAX,  INT64_MIN,  4095,
                                4096,      -4096,     0xFF00FF,   0x0F0F0F0F, 0x55555555, 3};
    if (rnd(3))
        return edges[rnd(ARRAY_LEN(edges))];
    return (i64)(rs * 0x9E3779B97F4A7C15u) >> rnd(64);
}

/**
 * Append a constant.
 * @param g (Gen*)
 * @param t (char)
 * @return (void)
 */
static void constant(Gen* g, char t) {
    static const f64 reals[] = {0,    -0.0, 1,     -1,     0.5,        1.5,       2.5,   -0.9,
                                1e10, 3e9,  -3e9,  1e300,  4294967295, 1e-310,    65536, 0.1,
                                9e18, 1e19, 2.1e9, -1e-40, INFINITY,   -INFINITY, NAN,   255};
    f64 d                    = rnd(3) ? reals[rnd(ARRAY_LEN(reals))] : (f64)number() / (1 + rnd(9));
    f32 f                    = (f32)d;
    switch (t) {
    case 'i':
        op(g, 0x41);
        sleb(&g->b, (i32)number());
        break;
    case 'l':
        op(g, 0x42);
        sleb(&g->b, number());
        break;
    case 'f':
        op(g, 0x43);
        buf_put(&g->b, &f, 4);
        break;
    case 'd':
        op(g, 0x44);
        buf_put(&g->b, &d, 8);
        break;
    case 'x':
        op1(g, 0xD0, 0x6F);
        break;
    default:
        op1(g, 0xFD, 12);
        for (int k = 0; k < 2; k++) {
            i64 n = number();
            buf_put(&g->b, rnd(2) ? (const void*)&n : (const void*)&d, 8);
        }
        break;
    }
}

/**
 * Append a read of a local of the type, or a constant when there is none.
 * @param g (Gen*)
 * @param t (char)
 * @return (void)
 */
static void local_or_constant(Gen* g, char t) {
    u32 at = rnd(g->nlocals);
    for (u32 k = 0; k < g->nlocals; k++, at = (at + 1) % g->nlocals)
        if (g->locals[at] == t && at != g->nlocals - 1) {
            op1(g, 0x20, at);
            return;
        }
    constant(g, t);
}

/**
 * An address: mostly inside the memory.
 * @param g (Gen*)
 * @return (void)
 */
static void address(Gen* g) {
    expr(g, 'i');
    if (!rnd(60))
        return;
    op(g, 0x41);
    sleb(&g->b, rnd(8) ? 0xFFF8 : 0x7FF);
    op(g, 0x71);
}

/**
 * Alignment 0 and an offset.
 * @param g (Gen*)
 * @return (void)
 */
static void memarg(Gen* g) {
    static const u32 far[] = {65535, 65536, 65600, 131072, 0x7FFFFFFF, 0xFFFFFFFF};
    leb(&g->b, 0);
    leb(&g->b, !rnd(80) ? far[rnd(ARRAY_LEN(far))] : rnd(3) ? rnd(9) * 4 : rnd(300));
}

/**
 * Append a vector load or store.
 * @param g (Gen*)
 * @param sub (u32)
 * @return (char) as vector_op
 */
static char vector_access(Gen* g, u32 sub) {
    bool store = sub == 11 || (sub >= 88 && sub <= 91), lane = sub >= 84 && sub <= 91;
    address(g);
    if (store || lane)
        expr(g, 'v');
    op1(g, 0xFD, sub);
    memarg(g);
    if (lane)
        op(g, rnd(16 / wasm_simd_bytes(sub)));
    return store ? 0 : 'v';
}

/**
 * Append a vector instruction with its operands; the type of the result, or 0 for a store.
 * @param g (Gen*)
 * @param sub (u32)
 * @return (char)
 */
static char vector_op(Gen* g, u32 sub) {
    static const char kinds[] = "ilfdILFD1234";
    char k                    = wasm_simd_shape(sub);
    const char* at            = strchr(kinds, k);
    if (k == 'm')
        return vector_access(g, sub);
    if (at) {
        u32 n = (u32)(at - kinds);
        if (n >= 4)
            expr(g, 'v');
        if (n < 4 || n >= 8)
            expr(g, kinds[n % 4]);
        op1(g, 0xFD, sub);
        u32 lanes = sub <= 23 ? 16 : sub <= 26 ? 8 : 4;
        if (sub == 29 || sub == 30 || sub == 33 || sub == 34)
            lanes = 2;
        if (n >= 4)
            op(g, rnd(lanes));
        return n >= 4 && n < 8 ? kinds[n % 4] : 'v';
    }
    expr(g, 'v');
    if (k == 'b' || k == 't' || k == 'x')
        expr(g, 'v');
    if (k == 't')
        expr(g, 'v');
    if (k == 's')
        expr(g, 'i');
    op1(g, 0xFD, sub);
    for (int i = 0; k == 'x' && i < 16; i++)
        op(g, rnd(32));
    return k == 'q' ? 'i' : 'v';
}

/**
 * Append a vector instruction whose result has the type.
 * @param g (Gen*)
 * @param t (char)
 * @return (void)
 */
static void vector_to(Gen* g, char t) {
    static const char kinds[] = "ilfdILFD";
    u32 sub;
    for (;;) {
        sub    = rnd(256);
        char k = wasm_simd_shape(sub);
        if (k == '.' || k == 'k' || sub == 11 || (sub >= 88 && sub <= 91))
            continue;
        const char* at = strchr(kinds, k);
        char out       = k == 'q' ? 'i' : at && at - kinds >= 4 ? kinds[at - kinds - 4] : 'v';
        if (out == t)
            break;
    }
    vector_op(g, sub);
}

typedef struct NumOp {
    u16 from, to;
    char in[3], out;
} NumOp;

static const NumOp g_num[] = {
    {0x45, 0x45, "i", 'i'},     {0x46, 0x4F, "ii", 'i'},    {0x50, 0x50, "l", 'i'},
    {0x51, 0x5A, "ll", 'i'},    {0x5B, 0x60, "ff", 'i'},    {0x61, 0x66, "dd", 'i'},
    {0x67, 0x69, "i", 'i'},     {0x6A, 0x78, "ii", 'i'},    {0x6A, 0x78, "ii", 'i'},
    {0x79, 0x7B, "l", 'l'},     {0x7C, 0x8A, "ll", 'l'},    {0x7C, 0x8A, "ll", 'l'},
    {0x8B, 0x91, "f", 'f'},     {0x92, 0x98, "ff", 'f'},    {0x92, 0x98, "ff", 'f'},
    {0x99, 0x9F, "d", 'd'},     {0xA0, 0xA6, "dd", 'd'},    {0xA0, 0xA6, "dd", 'd'},
    {0xA7, 0xA7, "l", 'i'},     {0xAC, 0xAD, "i", 'l'},     {0xB2, 0xB3, "i", 'f'},
    {0xB4, 0xB5, "l", 'f'},     {0xB6, 0xB6, "d", 'f'},     {0xB7, 0xB8, "i", 'd'},
    {0xB9, 0xBA, "l", 'd'},     {0xBB, 0xBB, "f", 'd'},     {0xBC, 0xBC, "f", 'i'},
    {0xBD, 0xBD, "d", 'l'},     {0xBE, 0xBE, "i", 'f'},     {0xBF, 0xBF, "l", 'd'},
    {0xC0, 0xC1, "i", 'i'},     {0xC2, 0xC4, "l", 'l'},     {0xFC00, 0xFC01, "f", 'i'},
    {0xFC02, 0xFC03, "d", 'i'}, {0xFC04, 0xFC05, "f", 'l'}, {0xFC06, 0xFC07, "d", 'l'},
    {0xA8, 0xA9, "f", 'i'},     {0xAA, 0xAB, "d", 'i'},     {0xAE, 0xAF, "f", 'l'},
    {0xB0, 0xB1, "d", 'l'}};

/**
 * Append a numeric instruction.
 * @param g (Gen*)
 * @param t (char)
 * @return (void)
 */
static void numeric(Gen* g, char t) {
    const NumOp* n;
    do
        n = &g_num[rnd(ARRAY_LEN(g_num) - (rnd(20) ? 4 : 0))];
    while (n->out != t);
    for (const char* p = n->in; *p; p++)
        if (p > n->in && !rnd(3))
            constant(g, *p);
        else
            expr(g, *p);
    u32 code = n->from + rnd((u32)(n->to - n->from) + 1);
    bool div = (code >= 0x6D && code <= 0x70) || (code >= 0x7F && code <= 0x82);
    if (div && rnd(10)) {
        constant(g, n->in[0]);
        op(g, n->in[0] == 'i' ? 0x72 : 0x84);
    }
    if (code >= 0xFC00)
        op1(g, 0xFC, code & 255);
    else
        op(g, code);
}

/**
 * Append an index into the table of references, mostly inside.
 * @param g (Gen*)
 * @return (void)
 */
static void reference_at(Gen* g) {
    expr(g, 'i');
    op1(g, 0x41, rnd(20) ? 7 : 15);
    op(g, 0x71);
}

/**
 * Append a statement about the table of references.
 * @param g (Gen*)
 * @return (void)
 */
static void references(Gen* g) {
    switch (rnd(6)) {
    case 0:
        expr(g, 'x');
        op1(g, 0x41, rnd(3));
        op1(g, 0xFC, 15);
        op1(g, 1, 0x1A);
        break;
    case 1:
        reference_at(g);
        expr(g, 'x');
        op1(g, 0x41, rnd(3));
        op1(g, 0xFC, 17);
        op(g, 1);
        break;
    case 2:
        reference_at(g);
        reference_at(g);
        op1(g, 0x41, rnd(3));
        op1(g, 0xFC, 14);
        op1(g, 1, 1);
        break;
    default:
        reference_at(g);
        expr(g, 'x');
        op1(g, 0x26, 1);
        break;
    }
}

/**
 * Append a load.
 * @param g (Gen*)
 * @param t (char)
 * @return (void)
 */
static void load(Gen* g, char t) {
    static const u8 i[] = {0x28, 0x2C, 0x2D, 0x2E, 0x2F},
                    l[] = {0x29, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35};
    if (t == 'v') {
        static const u8 v[] = {0, 1, 4, 6, 7, 8, 9, 10, 92, 93, 84, 85, 86, 87};
        vector_op(g, v[rnd(ARRAY_LEN(v))]);
        return;
    }
    if (t == 'x') {
        reference_at(g);
        op1(g, 0x25, 1);
        return;
    }
    address(g);
    op(g, t == 'i' ? i[rnd(5)] : t == 'l' ? l[rnd(7)] : t == 'f' ? 0x2A : 0x2B);
    memarg(g);
}

/**
 * Append an atomic instruction, mostly at an aligned address; the type of its result, or 0.
 * @param g (Gen*)
 * @return (char)
 */
static char atomic(Gen* g) {
    u32 sub    = 0x10 + rnd(0x3F);
    WAtomic at = wasm_atomic_info(sub);
    char t     = at.type == WT_I32 ? 'i' : 'l';
    address(g);
    if (rnd(30)) {
        op(g, 0x41);
        sleb(&g->b, -(1 << at.size));
        op(g, 0x71);
    }
    if (at.kind != WA_LOAD)
        expr(g, t);
    if (at.kind == WA_CMPXCHG)
        expr(g, t);
    op1(g, 0xFE, sub);
    leb(&g->b, at.size);
    leb(&g->b, rnd(4) << at.size);
    return at.kind == WA_STORE ? 0 : t;
}

/**
 * Append a store.
 * @param g (Gen*)
 * @return (void)
 */
static void store(Gen* g) {
    static const char types[] = "ilfdiilllv";
    u32 k                     = rnd(sizeof types - 1);
    if (!rnd(5)) {
        if (atomic(g))
            op(g, 0x1A);
        return;
    }
    if (types[k] == 'v') {
        vector_op(g, rnd(2) ? 11 : 88 + rnd(4));
        return;
    }
    address(g);
    expr(g, types[k]);
    op(g, 0x36 + k);
    memarg(g);
}

/**
 * Append the arguments of a function of the signature.
 * @param g (Gen*)
 * @param sig (const char*)
 * @return (void)
 */
static void arguments(Gen* g, const char* sig) {
    for (; *sig != ':'; sig++)
        expr(g, *sig);
}

/**
 * Append a call of a function; its results are left. Which one: its number.
 * @param g (Gen*)
 * @param tail (bool)
 * @return (u32)
 */
static u32 call(Gen* g, bool tail) {
    u32 f = rnd(NHOST + NFUNCS);
    if (tail) {
        const char* mine = strchr(g->sigs[g->self], ':');
        while (strcmp(strchr(g->sigs[f], ':'), mine))
            f = rnd(NHOST + NFUNCS);
    }
    arguments(g, g->sigs[f]);
    if (rnd(3)) {
        op1(g, tail ? 0x12 : 0x10, f);
        return f;
    }
    op(g, 0x41);
    sleb(&g->b, rnd(40) ? (i32)f : (i32)rnd(16));
    op1(g, tail ? 0x13 : 0x11, f);
    leb(&g->b, 0);
    return f;
}

/**
 * Keep the last value of the type that a call has left, or drop all and make one.
 * @param g (Gen*)
 * @param sig (const char*)
 * @param t (char)
 * @return (void)
 */
static void take_result(Gen* g, const char* sig, char t) {
    const char* out = strchr(sig, ':') + 1;
    size_t n        = strlen(out);
    while (n && out[n - 1] != t) {
        op(g, 0x1A);
        n--;
    }
    if (!n) {
        constant(g, t);
        return;
    }
    op1(g, 0x21, g->own + type_number(t));
    while (--n)
        op(g, 0x1A);
    op1(g, 0x20, g->own + type_number(t));
}

/**
 * Open a block with results.
 * @param g (Gen*)
 * @param code (u32)
 * @param t (const char*) at most one letter
 * @param label (const char*) what a branch to it takes
 * @return (void)
 */
static void open(Gen* g, u32 code, const char* t, const char* label) {
    op(g, code);
    if (*t)
        type_byte(&g->b, *t);
    else
        op(g, 0x40);
    snprintf(g->labels[g->nlabels++].t, sizeof g->labels->t, "%s", label);
}

/**
 * Append statements.
 * @param g (Gen*)
 * @param n (u32)
 * @return (void)
 */
static void statements(Gen* g, u32 n) {
    while (n--)
        statement(g);
}

/**
 * Append a branch, conditional or by table, to a label that takes the types; the values stay.
 * @param g (Gen*)
 * @param t (const char*)
 * @return (void)
 */
static void maybe_leave(Gen* g, const char* t) {
    u32 fit[MAX_LABELS], n = 0;
    for (u32 k = 0; k < g->nlabels; k++)
        if (!strcmp(g->labels[k].t, t))
            fit[n++] = g->nlabels - 1 - k;
    if (!n)
        return;
    expr(g, 'i');
    if (*t || rnd(3)) {
        op1(g, 0x0D, fit[rnd(n)]);
        return;
    }
    op1(g, 0x21, g->own);
    op(g, 0x02);
    op(g, 0x40);
    op1(g, 0x20, g->own);
    u32 many = rnd(9);
    op1(g, 0x0E, many);
    for (u32 k = 0; k < many; k++)
        leb(&g->b, rnd(3) ? 0 : fit[rnd(n)] + 1);
    leb(&g->b, 0);
    op(g, 0x0B);
}

/**
 * Append what functions and loops begin with: a trap when the fuel is used up.
 * @param g (Gen*)
 * @return (void)
 */
static void burn_fuel(Gen* g) {
    op1(g, 0x23, FUEL);
    op(g, 0x41);
    op(g, 1);
    op(g, 0x6B);
    op1(g, 0x24, FUEL);
    op1(g, 0x23, FUEL);
    op(g, 0x41);
    op(g, 0);
    op(g, 0x48);
    op(g, 0x04);
    op(g, 0x40);
    op(g, 0);
    op(g, 0x0B);
}

/**
 * Append something that leaves one value of the type and has blocks inside.
 * @param g (Gen*)
 * @param t (char)
 * @return (void)
 */
static void nested(Gen* g, char t) {
    const char one[] = {t, 0};
    if (g->nlabels + 2 >= MAX_LABELS)
        return constant(g, t);
    switch (rnd(4)) {
    case 0:
        open(g, 0x02, one, one);
        statements(g, rnd(3));
        expr(g, t);
        maybe_leave(g, one);
        if (!rnd(6)) {
            op1(g, 0x0C, 0);
            expr(g, t);
        }
        break;
    case 1:
        expr(g, 'i');
        open(g, 0x04, one, one);
        expr(g, t);
        op(g, 0x05);
        statements(g, rnd(2));
        expr(g, t);
        break;
    case 2:
        open(g, 0x03, one, "");
        burn_fuel(g);
        statements(g, 1 + rnd(2));
        expr(g, t);
        break;
    default:
        if (!g->exceptions) {
            expr(g, t);
            return;
        }
        open(g, 0x06, one, one);
        statements(g, 1 + rnd(2));
        expr(g, t);
        if (rnd(2)) {
            op1(g, 0x07, 0);
            op1(g, 0x21, g->own + type_number('d'));
            op1(g, 0x21, g->own);
        } else {
            op(g, 0x19);
        }
        expr(g, t);
        break;
    }
    op(g, 0x0B);
    g->nlabels--;
}

/**
 * Append code that leaves one value of the type.
 * @param g (Gen*)
 * @param t (char)
 * @return (void)
 */
static void expr(Gen* g, char t) {
    if (g->depth > 7 || g->b.n > g->size) {
        local_or_constant(g, t);
        return;
    }
    g->depth++;
    switch (rnd(16)) {
    case 0:
    case 1:
    case 2:
        local_or_constant(g, t);
        break;
    case 3:
        constant(g, t);
        break;
    case 4:
        load(g, t);
        break;
    case 5:
        expr(g, t);
        expr(g, t);
        expr(g, 'i');
        op(g, t == 'x' ? 0x1C : 0x1B);
        if (t == 'x')
            op1(g, 1, 0x6F);
        break;
    case 6:
        op1(g, 0x23, 1 + type_number(t));
        break;
    case 7:
        expr(g, t);
        op1(g, 0x22, g->own + type_number(t));
        break;
    case 8:
        take_result(g, g->sigs[call(g, false)], t);
        break;
    case 9:
        nested(g, t);
        break;
    default:
        if (t == 'x') {
            expr(g, 'x');
            expr(g, 'i');
            op1(g, 0x10, NHOST - 1);
        } else if (t == 'i' && !rnd(12)) {
            expr(g, 'x');
            op(g, 0xD1);
        } else if (t == 'v' || !rnd(6))
            vector_to(g, t);
        else
            numeric(g, t);
        break;
    }
    g->depth--;
}

/**
 * Append a loop that counts down the last local.
 * @param g (Gen*)
 * @return (void)
 */
static void counted_loop(Gen* g) {
    u32 counter = g->nlocals - 1;
    op1(g, 0x41, rnd(12));
    op1(g, 0x21, counter);
    open(g, 0x03, "", "\1");
    burn_fuel(g);
    statements(g, 1 + rnd(4));
    op1(g, 0x20, counter);
    op(g, 0x41);
    op(g, 1);
    op(g, 0x6B);
    op1(g, 0x22, counter);
    op(g, 0x41);
    op(g, 0);
    op(g, 0x4A);
    op1(g, 0x0D, 0);
    op(g, 0x0B);
    g->nlabels--;
}

/**
 * Append a bulk memory or table instruction.
 * @param g (Gen*)
 * @return (void)
 */
static void bulk(Gen* g) {
    u32 kind = rnd(3);
    address(g);
    if (kind == 0) {
        expr(g, 'i');
    } else if (kind == 1) {
        address(g);
    } else {
        op1(g, 0x41, rnd(5));
    }
    op1(g, 0x41, rnd(kind == 2 ? 5 : 60));
    op1(g, 0xFC, kind == 0 ? 11 : kind == 1 ? 10 : 8);
    leb(&g->b, 0);
    if (kind)
        leb(&g->b, 0);
}

/**
 * Append a statement: code that leaves nothing.
 * @param g (Gen*)
 * @return (void)
 */
static void statement(Gen* g) {
    char t = g_types[rnd(6)];
    if (g->depth > 6 || g->b.n > g->size || g->nlabels + 2 >= MAX_LABELS)
        return;
    g->depth++;
    switch (rnd(15)) {
    case 0:
    case 1:
    case 2: {
        u32 at = rnd(g->nlocals - 1);
        expr(g, g->locals[at]);
        op1(g, 0x21, at);
        break;
    }
    case 3:
    case 4:
        store(g);
        break;
    case 5:
        expr(g, t);
        op1(g, 0x24, 1 + type_number(t));
        break;
    case 6:
        for (size_t n = strlen(strchr(g->sigs[call(g, false)], ':') + 1); n; n--)
            op(g, 0x1A);
        break;
    case 7:
        counted_loop(g);
        break;
    case 8:
        maybe_leave(g, "");
        break;
    case 9:
        expr(g, 'i');
        open(g, 0x04, "", "");
        statements(g, 1 + rnd(3));
        if (rnd(2)) {
            op(g, 0x05);
            statements(g, 1 + rnd(2));
        }
        op(g, 0x0B);
        g->nlabels--;
        break;
    case 10:
        bulk(g);
        break;
    case 13:
        references(g);
        break;
    case 11:
        if (g->exceptions && !rnd(4)) {
            expr(g, 'i');
            open(g, 0x04, "", "");
            expr(g, 'i');
            expr(g, 'd');
            op1(g, 0x08, 0);
            op(g, 0x0B);
            g->nlabels--;
        }
        break;
    case 12:
        if (!rnd(3)) {
            expr(g, 'i');
            open(g, 0x04, "", "");
            call(g, true);
            op(g, 0x0B);
            g->nlabels--;
        }
        break;
    default:
        open(g, 0x02, "", "");
        statements(g, 1 + rnd(3));
        op(g, 0x0B);
        g->nlabels--;
        break;
    }
    g->depth--;
}

/**
 * Choose a signature: up to eleven parameters, up to three results.
 * @param out (char*)
 * @return (void)
 */
static void choose_signature(char* out) {
    static const char results[][4] = {"",  "i", "l",  "f",  "d",   "v",  "i",
                                      "d", "x", "if", "vl", "dvi", "xi", "ixl"};
    u32 n                          = rnd(6) ? rnd(6) : rnd(16);
    for (u32 k = 0; k < n; k++)
        *out++ = g_types[rnd(6)];
    snprintf(out, 6, ":%s", results[rnd(ARRAY_LEN(results))]);
}

/**
 * Make a module.
 * @param g (Gen*)
 * @return (Str)
 */
static Str generate(Gen* g) {
    static const u8 zero[] = {0};
    Mod m                  = {0};
    g->exceptions          = rnd(2);
    for (u32 k = 0; k < NHOST + NFUNCS; k++) {
        if (k < NHOST)
            snprintf(g->sigs[k], sizeof g->sigs[k], "%s", g_hosts[k]);
        else
            choose_signature(g->sigs[k]);
    }
    import_func(&m, "a", g->sigs[0]);
    import_func(&m, "b", g->sigs[1]);
    import_func(&m, "c", g->sigs[2]);
    entry(&m, SEC_MEM, S("\1\2\3"));
    export(&m, "m", 2, 0);
    entry(&m, SEC_TABLE, S("\x70\0\x0c"));
    entry(&m, SEC_TABLE, S("\x6f\0\x08"));
    for (u32 k = 0; k < NGLOBALS; k++) {
        Buf* b = &m.sec[SEC_GLOBAL];
        type_byte(b, g_globals[k]);
        buf_putc(b, 1);
        static const Str init[] = {S("\x41\x88\x27"), S("\x41\7"), S("\x42\x7f"),
                                   S("\x43\0\0\x80\x3f"), S("\x44\0\0\0\0\0\0\0\x40")};
        if (k < 5) {
            buf_puts(b, init[k]);
        } else if (g_globals[k] == 'x') {
            buf_puts(b, S("\xd0\x6f"));
        } else {
            buf_puts(b, S("\xfd\x0c"));
            for (int i = 0; i < 16; i++)
                buf_put(b, zero, 1);
        }
        buf_putc(b, 0x0B);
        m.n[SEC_GLOBAL]++;
        if (g_globals[k] != 'v') {
            const char name[] = {k ? 'g' : 'n', g_globals[k], 0};
            export(&m, name, 3, k);
        }
    }
    Buf el = {0};
    buf_puts(&el, S("\0\x41\0\x0b"));
    leb(&el, NHOST + NFUNCS);
    for (u32 k = 0; k < NHOST + NFUNCS; k++)
        leb(&el, k);
    entry(&m, SEC_ELEM, buf_str(&el));
    buf_free(&el);
    entry(&m, SEC_DATA, S("\1\6bytes!"));
    buf_putc(&m.sec[SEC_DCOUNT], 1);
    m.n[SEC_DCOUNT] = 1;
    for (u32 k = 0; k < NFUNCS; k++) {
        char name[] = {'f', (char)('0' + k), 0}, sig[24];
        g->self     = NHOST + k;
        snprintf(sig, sizeof sig, "%s", g->sigs[g->self]);
        const char* colon         = strchr(sig, ':');
        static const char extra[] = "ilfdvxildvxi";
        g->own                    = (u32)(colon - sig);
        g->b.n = g->depth = g->nlabels = 0;
        g->size                        = 60 + rnd(rnd(4) ? 500 : 4000);
        snprintf(g->locals, sizeof g->locals, "%.*s%s", (int)g->own, sig, extra);
        g->nlocals = (u32)strlen(g->locals);
        burn_fuel(g);
        snprintf(g->labels[g->nlabels++].t, 4, "%s", colon + 1);
        statements(g, 2 + rnd(6));
        for (const char* p = colon + 1; *p; p++)
            expr(g, *p);
        func(&m, name, sig, extra, buf_str(&g->b));
    }
    if (g->exceptions) {
        u32 t = type(&m, "id:");
        Buf b = {0};
        buf_putc(&b, 0);
        leb(&b, t);
        entry(&m, SEC_TAG, buf_str(&b));
        buf_free(&b);
    }
    return finish(&m);
}

static const char g_script[] =
    "(() => { let h = 0, out = []; const say = s => { s = String(s); if (out.length < "
    "60) out.push(s); for (let i = 0; i < s.length; i++) h = h * 31 + s.charCodeAt(i) | "
    "0 }; const junk = () => { for (let i = 0; i < 9; i++) [{n: i}] }; let x; const imp = {m: {a: "
    "(i, d) => { if ((i & 63) == 5) throw i; if ((i & "
    "63) == 6) return x.f0(1, 2, 3, 4, 5, 6); return i ^ d }, b: (i, l, f) => { say(l); "
    "return f / 3 + i }, c: (x, i) => { junk(); return i & 1 ? x : i & 2 ? {n: i, toString() { "
    "return 'o' + this.n }} : 's' + i }}}; const vals = {i: [0, -1, 77], l: [0n, -5n, 1n << 40n], "
    "f: [0, "
    "1.5, NaN], d: [-0, 1e10, 3], x: [{toString() { "
    "return 'arg' }}, 'text', null]}; try { x = new WebAssembly.Instance(new "
    "WebAssembly.Module(bytes), imp).exports; for (let r = 0; r < 3; r++) for (const k "
    "in sigs) { x.ni.value = 3000; try { const v = x[k](...[...sigs[k]].map(t => "
    "vals[t][r])); say(k + '=' + v) } catch (e) { say(k + '!' + (e && e.message || "
    "typeof e)) } say(x.gi.value + ' ' + x.gl.value + ' ' + x.gf.value + ' ' + "
    "x.gd.value + ' ' + x.gx.value) } } catch (e) { return 'no module: ' + e } mem = x.m.buffer; "
    "return h + "
    "'|' + out.join('\\n') })()";

/**
 * Run a module with or without the compiler; what came out, with a sum of the memory.
 * @param g (const Gen*)
 * @param bytes (Str)
 * @param compiler (bool)
 * @param out (Arena*)
 * @return (Str)
 */
static Str answer(const Gen* g, Str bytes, bool compiler, Arena* out) {
    JSRuntime* rt = js_runtime_new();
    JSContext* cx = js_context_new(rt);
    wasm_compiler = compiler;
    js_set(cx, js_global(cx), S("bytes"), js_arraybuffer(cx, bytes.p, bytes.n));
    JSValue sigs = js_object(cx);
    for (u32 k = 0; k < NFUNCS; k++) {
        char name[]     = {'f', (char)('0' + k), 0};
        const char* sig = g->sigs[NHOST + k];
        if (!strchr(sig, 'v'))
            js_set(cx, sigs, str_c(name),
                   js_string(cx, str_n(sig, (size_t)(strchr(sig, ':') - sig))));
    }
    js_set(cx, js_global(cx), S("sigs"), sigs);
    js_eval(cx, S("var mem"), S("t.js"), 1, 0);
    JSValue v = js_eval(cx, str_c(g_script), S("t.js"), 1, 0);
    if (js_is_exception(v))
        v = js_take_exception(cx);
    Str s = js_to_str(cx, v, out);
    u8* p;
    size_t n;
    JSArrayType t;
    bool view;
    u64 sum = 0;
    if (js_buffer_bytes(js_get(cx, js_global(cx), S("mem")), &p, &n, &t, &view))
        for (size_t i = 0; i + 8 <= n; i += 8) {
            u64 w;
            memcpy(&w, p + i, 8);
            sum = (sum ^ w) * 0x100000001B3u;
        }
    s = arena_printf(out, "%llx %zu " STR_FMT, (unsigned long long)sum, n, STR_ARG(s));
    js_context_free(cx);
    js_runtime_free(rt);
    return s;
}

/**
 * Generate modules until the time is up.
 * @return (int)
 */
int main(void) {
    const char *ms = getenv("FUZZ_MS"), *seed = getenv("FUZZ_SEED"), *keep = getenv("FUZZ_KEEP");
    f64 end   = now_ms() + (ms ? atof(ms) : 3000);
    u64 first = seed ? strtoull(seed, NULL, 0) : 1;
    Gen g     = {0};
    int runs = 0, traps = 0, bad = 0;
    for (u64 n = first; now_ms() < end && bad < 3; n++, runs++) {
        rs = n * 0x9E3779B97F4A7C15u | 1;
        if (getenv("FUZZ_SAY"))
            fprintf(stderr, "seed %llu\n", (unsigned long long)n);
        rnd(2);
        Str bytes = generate(&g);
        if (keep) {
            FILE* f = fopen(keep, "wb");
            fwrite(bytes.p, 1, bytes.n, f);
            fclose(f);
        }
        Arena out = {0};
        Str with = answer(&g, bytes, true, &out), without = answer(&g, bytes, false, &out);
        traps += str_find(with, S("!")) >= 0;

        bool deep = str_find(with, S("call stack")) >= 0 || str_find(without, S("call stack")) >= 0;
        if (str_find(with, S("no module")) >= 0 || (!deep && !str_eq(with, without))) {
            fprintf(stderr, "seed %llu: compiled\n" STR_FMT "\ninterpreted\n" STR_FMT "\n",
                    (unsigned long long)n, STR_ARG(with), STR_ARG(without));
            CHECK(!"compiled code gives something else");
            bad++;
        } else {
            CHECK(true);
        }
        arena_free(&out);
        arena_free(&ar);
        if (getenv("FUZZ_ONE"))
            break;
    }
    if (ms)
        printf("%d modules, %d with errors thrown\n", runs, traps);
    buf_free(&g.b);
    TEST_DONE();
}
