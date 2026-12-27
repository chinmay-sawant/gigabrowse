#include "internal.h"

#define MAX_INPUTS 8
#define MAX_CODE 8192
#define STACK 100

typedef enum {
    PS_PUSH,
    PS_ABS,
    PS_ADD,
    PS_AND,
    PS_ATAN,
    PS_BITSHIFT,
    PS_CEILING,
    PS_COPY,
    PS_COS,
    PS_CVI,
    PS_CVR,
    PS_DIV,
    PS_DUP,
    PS_EQ,
    PS_EXCH,
    PS_EXP,
    PS_FALSE,
    PS_FLOOR,
    PS_GE,
    PS_GT,
    PS_IDIV,
    PS_INDEX,
    PS_LE,
    PS_LN,
    PS_LOG,
    PS_LT,
    PS_MOD,
    PS_MUL,
    PS_NE,
    PS_NEG,
    PS_NOT,
    PS_OR,
    PS_POP,
    PS_ROLL,
    PS_ROUND,
    PS_SIN,
    PS_SQRT,
    PS_SUB,
    PS_TRUE,
    PS_TRUNCATE,
    PS_XOR,
    PS_JUMP,
    PS_JUMP_FALSE
} PsOp;

static const char* const ps_names[] = {
    "",     "abs",   "add", "and",  "atan", "bitshift", "ceiling",  "copy", "cos", "cvi",  "cvr",
    "div",  "dup",   "eq",  "exch", "exp",  "false",    "floor",    "ge",   "gt",  "idiv", "index",
    "le",   "ln",    "log", "lt",   "mod",  "mul",      "ne",       "neg",  "not", "or",   "pop",
    "roll", "round", "sin", "sqrt", "sub",  "true",     "truncate", "xor"};

typedef struct PsCode {
    u8 op;
    f32 v;
} PsCode;

struct Function {
    int type, nin, nout;
    f32 domain[2 * MAX_INPUTS], range[2 * MAX_COMPONENTS];
    bool has_range;
    int size[MAX_INPUTS];
    f32 encode[2 * MAX_INPUTS], decode[2 * MAX_COMPONENTS];
    f32* samples;
    f32 c0[MAX_COMPONENTS], c1[MAX_COMPONENTS], n;
    Function** part;
    int nparts;
    f32 *bounds, *part_encode;
    VEC(PsCode) code;
};

static Function* function_at(PdfFile* d, Obj o, int depth);

/**
 * Read the table of a sampled function.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param f (Function*)
 * @return (bool)
 */
static bool read_sampled(PdfFile* d, Obj o, Function* f) {
    f32 size[MAX_INPUTS];
    int bits = obj_int(pdf_get(d, o, "BitsPerSample"), 8);
    if (o.kind != PO_STREAM || !f->has_range || bits < 1 || bits > 32 ||
        pdf_numbers(d, pdf_get(d, o, "Size"), size, MAX_INPUTS) < f->nin)
        return false;
    size_t total = (size_t)f->nout;
    for (int i = 0; i < f->nin; i++) {
        f->size[i]           = (int)CLAMP(size[i], 1, 65536);
        f->encode[2 * i + 1] = (f32)(f->size[i] - 1);
        total *= (size_t)f->size[i];
        if (total > 1u << 24)
            return false;
    }
    pdf_numbers(d, pdf_get(d, o, "Encode"), f->encode, 2 * f->nin);
    memcpy(f->decode, f->range, sizeof f->decode);
    pdf_numbers(d, pdf_get(d, o, "Decode"), f->decode, 2 * f->nout);
    Buf b = {0};
    pdf_decode(d, o, &b);
    f->samples = xcalloc(total, sizeof *f->samples);
    u64 acc    = 0;
    int have   = 0;
    size_t at  = 0;
    f64 most   = ldexp(1, bits) - 1;
    for (size_t i = 0; i < total; i++) {
        for (; have < bits; have += 8)
            acc = acc << 8 | (at < b.n ? (u8)b.p[at++] : 0u);
        have -= bits;
        f->samples[i] = (f32)((f64)(acc >> have & ((1ull << bits) - 1)) / most);
    }
    buf_free(&b);
    return true;
}

/**
 * Read an exponential function.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param f (Function*)
 * @return (bool)
 */
static bool read_exponential(PdfFile* d, Obj o, Function* f) {
    f->c1[0] = 1;
    int n0   = pdf_numbers(d, pdf_get(d, o, "C0"), f->c0, MAX_COMPONENTS),
        n1   = pdf_numbers(d, pdf_get(d, o, "C1"), f->c1, MAX_COMPONENTS);
    f->n     = (f32)obj_num(pdf_get(d, o, "N"), 1);
    f->nout  = MAX(1, MAX(n0, n1));
    return f->nin == 1;
}

/**
 * Read a function that is stitched together of others.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param f (Function*)
 * @param depth (int)
 * @return (bool)
 */
static bool read_stitched(PdfFile* d, Obj o, Function* f, int depth) {
    Obj parts = pdf_get(d, o, "Functions");
    if (parts.kind != PO_ARRAY || !parts.n || parts.n > 4096 || f->nin != 1)
        return false;
    int n          = (int)parts.n;
    f->part        = xcalloc((size_t)n, sizeof *f->part);
    f->bounds      = xcalloc((size_t)n + 1, sizeof *f->bounds);
    f->part_encode = xcalloc(2 * (size_t)n, sizeof *f->part_encode);
    for (f->nparts = 0; f->nparts < n; f->nparts++)
        if (!(f->part[f->nparts] = function_at(d, pdf_at(d, parts, (u32)f->nparts), depth + 1)))
            return false;
    pdf_numbers(d, pdf_get(d, o, "Bounds"), f->bounds, n - 1);
    pdf_numbers(d, pdf_get(d, o, "Encode"), f->part_encode, 2 * n);
    f->nout = f->part[0]->nout;
    return true;
}

/**
 * Compile a procedure in braces; if and ifelse become jumps.
 * @param l (Lexer*)
 * @param f (Function*)
 * @param depth (int)
 * @return (bool)
 */
static bool compile(Lexer* l, Function* f, int depth) {
    size_t blocks[2] = {0, 0};
    int nblocks      = 0;
    for (;;) {
        Obj o = lex(l);
        if (o.kind == PO_END || f->code.n > MAX_CODE || depth > 32)
            return false;
        if (o.kind == PO_INT || o.kind == PO_REAL) {
            vec_push(&f->code, (PsCode){PS_PUSH, (f32)obj_num(o, 0)});
            continue;
        }
        if (o.kind == PO_BOOL) {
            vec_push(&f->code, (PsCode){PS_PUSH, o.b});
            continue;
        }
        if (obj_is(o, "}"))
            return true;
        if (obj_is(o, "{")) {
            blocks[0] = blocks[1];
            blocks[1] = f->code.n;
            nblocks++;
            vec_push(&f->code, (PsCode){PS_JUMP_FALSE, 0});
            if (!compile(l, f, depth + 1))
                return false;
            vec_push(&f->code, (PsCode){PS_JUMP, (f32)f->code.n + 1});
            f->code.p[blocks[1]].v = (f32)f->code.n;
            continue;
        }
        if (obj_is(o, "if") && nblocks >= 1)
            continue;
        if (obj_is(o, "ifelse") && nblocks >= 2) {
            f->code.p[blocks[1] - 1].v = (f32)f->code.n;
            f->code.p[blocks[1]]       = (PsCode){PS_JUMP, (f32)blocks[1] + 1};
            continue;
        }
        size_t op = 1;
        while (op < ARRAY_LEN(ps_names) && !obj_is(o, ps_names[op]))
            op++;
        if (op == ARRAY_LEN(ps_names))
            return false;
        vec_push(&f->code, (PsCode){(u8)op, 0});
    }
}

/**
 * Read a PostScript calculator function.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param f (Function*)
 * @return (bool)
 */
static bool read_calculator(PdfFile* d, Obj o, Function* f) {
    if (o.kind != PO_STREAM || !f->has_range)
        return false;
    Buf b = {0};
    pdf_decode(d, o, &b);
    Arena tmp = {0};
    Lexer l   = {.p = (const u8*)b.p, .end = (const u8*)b.p + b.n, .mem = &tmp};
    bool ok   = obj_is(lex(&l), "{") && compile(&l, f, 0);
    arena_free(&tmp);
    buf_free(&b);
    return ok;
}

/**
 * Read a function at a depth of nesting; NULL when it is unusable.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param depth (int)
 * @return (Function*)
 */
static Function* function_at(PdfFile* d, Obj o, int depth) {
    o = pdf_resolve(d, o);
    if ((o.kind != PO_DICT && o.kind != PO_STREAM) || depth > 8)
        return NULL;
    Function* f  = xcalloc(1, sizeof *f);
    f->type      = obj_int(pdf_get(d, o, "FunctionType"), -1);
    f->domain[1] = 1;
    f->nin       = pdf_numbers(d, pdf_get(d, o, "Domain"), f->domain, 2 * MAX_INPUTS) / 2;
    f->nin       = MAX(f->nin, 1);
    f->nout      = pdf_numbers(d, pdf_get(d, o, "Range"), f->range, 2 * MAX_COMPONENTS) / 2;
    f->has_range = f->nout > 0;
    bool ok      = f->type == 0   ? read_sampled(d, o, f)
                   : f->type == 2 ? read_exponential(d, o, f)
                   : f->type == 3 ? read_stitched(d, o, f, depth)
                   : f->type == 4 ? read_calculator(d, o, f)
                                  : false;
    if (ok)
        return f;
    function_free(f);
    return NULL;
}

/**
 * Read a function; NULL when it is unusable.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @return (Function*)
 */
Function* function_new(PdfFile* d, Obj o) { return function_at(d, o, 0); }

/**
 * Return how many numbers a function gives.
 * @param f (const Function*)
 * @return (int)
 */
int function_outputs(const Function* f) { return f->nout; }

/**
 * Map v from one range to another.
 * @param v (f32)
 * @param a0 (f32)
 * @param a1 (f32)
 * @param b0 (f32)
 * @param b1 (f32)
 * @return (f32)
 */
static f32 remap(f32 v, f32 a0, f32 a1, f32 b0, f32 b1) {
    return a1 == a0 ? b0 : b0 + (v - a0) * (b1 - b0) / (a1 - a0);
}

/**
 * Interpolate in the table between the 2^nin samples around a point.
 * @param f (const Function*)
 * @param in (const f32*)
 * @param out (f32*)
 * @return (void)
 */
static void eval_sampled(const Function* f, const f32* in, f32* out) {
    int lo[MAX_INPUTS], hi[MAX_INPUTS];
    f32 part[MAX_INPUTS];
    for (int i = 0; i < f->nin; i++) {
        f32 e   = remap(in[i], f->domain[2 * i], f->domain[2 * i + 1], f->encode[2 * i],
                        f->encode[2 * i + 1]);
        lo[i]   = place_at(e, f->size[i] - 1);
        hi[i]   = MIN(lo[i] + 1, f->size[i] - 1);
        part[i] = CLAMP(e - (f32)lo[i], 0, 1);
    }
    for (int k = 0; k < f->nout; k++)
        out[k] = 0;
    for (int corner = 0; corner < 1 << f->nin; corner++) {
        f32 w     = 1;
        size_t at = 0, step = 1;
        for (int i = 0; i < f->nin; i++) {
            bool up = corner >> i & 1;
            w *= up ? part[i] : 1 - part[i];
            at += step * (size_t)(up ? hi[i] : lo[i]);
            step *= (size_t)f->size[i];
        }
        for (int k = 0; w > 0 && k < f->nout; k++)
            out[k] += w * f->samples[at * (size_t)f->nout + (size_t)k];
    }
    for (int k = 0; k < f->nout; k++)
        out[k] = f->decode[2 * k] + out[k] * (f->decode[2 * k + 1] - f->decode[2 * k]);
}

/**
 * Roll the top n values by j places.
 * @param st (f32*)
 * @param sp (int)
 * @param n (int)
 * @param j (int)
 * @return (void)
 */
static void roll(f32* st, int sp, int n, int j) {
    f32 t[STACK];
    if (n <= 0 || n > sp)
        return;
    j = ((j % n) + n) % n;
    for (int i = 0; i < n; i++)
        t[(i + j) % n] = st[sp - n + i];
    memcpy(st + sp - n, t, (size_t)n * sizeof *t);
}

/**
 * Apply an operator of one operand.
 * @param op (PsOp)
 * @param a (f32)
 * @return (f32)
 */
static f32 unary(PsOp op, f32 a) {
    switch (op) {
    case PS_ABS:
        return fabsf(a);
    case PS_CEILING:
        return ceilf(a);
    case PS_COS:
        return cosf(a * (f32)M_PI / 180);
    case PS_CVI:
    case PS_TRUNCATE:
        return truncf(a);
    case PS_FLOOR:
        return floorf(a);
    case PS_LN:
        return logf(a);
    case PS_LOG:
        return log10f(a);
    case PS_NEG:
        return -a;
    case PS_NOT:
        return a == 0 || a == 1 ? !a : (f32)~whole(a);
    case PS_ROUND:
        return floorf(a + 0.5f);
    case PS_SIN:
        return sinf(a * (f32)M_PI / 180);
    case PS_SQRT:
        return sqrtf(MAX(a, 0));
    default:
        return a;
    }
}

/**
 * Apply an operator of two operands.
 * @param op (PsOp)
 * @param a (f32)
 * @param b (f32)
 * @return (f32)
 */
static f32 binary(PsOp op, f32 a, f32 b) {
    i32 x = whole(a), y = whole(b);
    f32 deg;
    switch (op) {
    case PS_ADD:
        return a + b;
    case PS_SUB:
        return a - b;
    case PS_MUL:
        return a * b;
    case PS_DIV:
        return b != 0 ? a / b : 0;
    case PS_IDIV:
        return y ? (f32)((i64)x / y) : 0;
    case PS_MOD:
        return y ? (f32)((i64)x % y) : 0;
    case PS_AND:
        return (f32)(x & y);
    case PS_OR:
        return (f32)(x | y);
    case PS_XOR:
        return (f32)(x ^ y);
    case PS_ATAN:
        deg = atan2f(a, b) * 180 / (f32)M_PI;
        return deg < 0 ? deg + 360 : deg;
    case PS_BITSHIFT:
        return abs(y) > 31 ? 0 : y >= 0 ? (f32)(i32)((u32)x << y) : (f32)(x >> -y);
    case PS_EXP:
        return powf(a, b);
    case PS_EQ:
        return a == b;
    case PS_NE:
        return a != b;
    case PS_GE:
        return a >= b;
    case PS_GT:
        return a > b;
    case PS_LE:
        return a <= b;
    case PS_LT:
        return a < b;
    default:
        return 0;
    }
}

/**
 * Tell how many operands an operator that gives one value takes; 0 for the others.
 * @param op (PsOp)
 * @return (int)
 */
static int operands(PsOp op) {
    static const u8 one[]  = {PS_ABS, PS_CEILING, PS_COS, PS_CVI,   PS_CVR, PS_FLOOR, PS_LN,
                              PS_LOG, PS_NEG,     PS_NOT, PS_ROUND, PS_SIN, PS_SQRT,  PS_TRUNCATE},
                    none[] = {PS_PUSH,  PS_COPY, PS_DUP,  PS_EXCH, PS_FALSE,     PS_TRUE,
                              PS_INDEX, PS_POP,  PS_ROLL, PS_JUMP, PS_JUMP_FALSE};
    return memchr(one, op, sizeof one) ? 1 : memchr(none, op, sizeof none) ? 0 : 2;
}

/**
 * Do what an operator does to the stack; returns its new height, or -1.
 * @param op (PsOp)
 * @param v (f32)
 * @param st (f32*)
 * @param sp (int)
 * @return (int)
 */
static int stack_op(PsOp op, f32 v, f32* st, int sp) {
    int n;
    switch (op) {
    case PS_PUSH:
        st[sp] = v;
        return sp + 1;
    case PS_TRUE:
    case PS_FALSE:
        st[sp] = op == PS_TRUE;
        return sp + 1;
    case PS_POP:
        return sp - 1;
    case PS_DUP:
        if (sp < 1)
            return -1;
        st[sp] = st[sp - 1];
        return sp + 1;
    case PS_EXCH:
        roll(st, sp, 2, 1);
        return sp;
    case PS_COPY:
        n = sp ? whole(st[--sp]) : -1;
        if (n < 0 || n > sp || sp + n >= STACK)
            return -1;
        memcpy(st + sp, st + sp - n, (size_t)n * sizeof *st);
        return sp + n;
    case PS_INDEX:
        n = sp ? whole(st[sp - 1]) : -1;
        if (n < 0 || n > sp - 2)
            return -1;
        st[sp - 1] = st[sp - 2 - n];
        return sp;
    case PS_ROLL:
        if (sp < 2)
            return -1;
        roll(st, sp - 2, whole(st[sp - 2]), whole(st[sp - 1]));
        return sp - 2;
    default:
        return sp;
    }
}

/**
 * Run a calculator function; all jumps go forward, so it always ends.
 * @param f (const Function*)
 * @param in (const f32*)
 * @param out (f32*)
 * @return (void)
 */
static void eval_calculator(const Function* f, const f32* in, f32* out) {
    f32 st[STACK + 2] = {0};
    int sp            = f->nin;
    memcpy(st, in, (size_t)f->nin * sizeof *in);
    for (size_t i = 0; i < f->code.n && sp >= 0 && sp < STACK; i++) {
        PsCode c = f->code.p[i];
        int n    = operands(c.op);
        if (c.op == PS_JUMP || (c.op == PS_JUMP_FALSE && (sp < 1 || st[--sp] == 0))) {
            i = (size_t)c.v - 1;
            continue;
        }
        if (!n)
            sp = stack_op(c.op, c.v, st, sp);
        else if (sp < n)
            break;
        else if (n == 1)
            st[sp - 1] = unary(c.op, st[sp - 1]);
        else {
            sp--;
            st[sp - 1] = binary(c.op, st[sp - 1], st[sp]);
        }
    }
    for (int k = 0; k < f->nout; k++) {
        int at = sp - f->nout + k;
        out[k] = at >= 0 && at < STACK ? st[at] : 0;
    }
}

/**
 * Evaluate a function of nin numbers into at most max results; the rest become 0.
 * @param f (const Function*)
 * @param in (const f32*)
 * @param nin (int)
 * @param out (f32*)
 * @param max (int)
 * @return (void)
 */
void function_eval(const Function* f, const f32* in, int nin, f32* out, int max) {
    f32 x[MAX_INPUTS] = {0}, y[MAX_COMPONENTS] = {0};
    for (int i = 0; i < f->nin; i++) {
        f32 lo = f->domain[2 * i], hi = f->domain[2 * i + 1];
        x[i] = i < nin && isfinite(in[i]) ? in[i] : 0;
        x[i] = x[i] < lo ? lo : x[i] > hi ? hi : x[i];
    }
    if (f->type == 0)
        eval_sampled(f, x, y);
    else if (f->type == 2) {
        f32 p = f->n == 1 ? x[0] : powf(x[0], f->n);
        for (int k = 0; k < f->nout; k++)
            y[k] = f->c0[k] + p * (f->c1[k] - f->c0[k]);
    } else if (f->type == 3) {
        int k = 0;
        while (k < f->nparts - 1 && x[0] >= f->bounds[k])
            k++;
        f32 lo = k ? f->bounds[k - 1] : f->domain[0],
            hi = k < f->nparts - 1 ? f->bounds[k] : f->domain[1],
            v  = remap(x[0], lo, hi, f->part_encode[2 * k], f->part_encode[2 * k + 1]);
        function_eval(f->part[k], &v, 1, y, MAX_COMPONENTS);
    } else
        eval_calculator(f, x, y);
    for (int k = 0; k < max; k++) {
        f32 v = k < f->nout && isfinite(y[k]) ? y[k] : 0;
        if (f->has_range && k < f->nout)
            v = v < f->range[2 * k]       ? f->range[2 * k]
                : v > f->range[2 * k + 1] ? f->range[2 * k + 1]
                                          : v;
        out[k] = v;
    }
}

/**
 * Free a function; NULL is allowed.
 * @param f (Function*)
 * @return (void)
 */
void function_free(Function* f) {
    if (!f)
        return;
    for (int i = 0; i < f->nparts; i++)
        function_free(f->part[i]);
    free(f->part);
    free(f->bounds);
    free(f->part_encode);
    free(f->samples);
    vec_free(&f->code);
    free(f);
}
