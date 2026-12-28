#include "internal.h"
#include "simd.h"

enum {
    TICK       = 1 << 20,
    MAX_TICKS  = 1 << 11,
    MAX_STACK  = 32 << 20,
    KEEP_STACK = 16 << 10,
    SHORT_RUN  = 12,
};

enum {
    T_UNDO,
    T_CHOICE,
    T_GREEDY,
    T_LAZY,
};

typedef struct Run {
    const Regexp* re;
    i32* regs;
    u32* stk;
    size_t cap;
    bool dirty;
    i32 budget, ticks;
    bool (*interrupt)(void*);
    void* ud;
} Run;

/**
 * Grow the backtrack stack to at least need words; false beyond MAX_STACK.
 * @param r (Run*)
 * @param need (size_t)
 * @return (bool)
 */
static bool grow_stack(Run* r, size_t need) {
    size_t cap = r->cap ? r->cap * 2 : 256;
    while (cap < need)
        cap *= 2;
    if (cap > MAX_STACK)
        return false;
    r->stk = xreallocarray(r->stk, cap, 4);
    r->cap = cap;
    return true;
}

/**
 * Called when the budget runs out.
 * @param r (Run*)
 * @return (bool) false means stop
 */
static bool tick(Run* r) {
    r->budget = TICK;
    return ++r->ticks <= MAX_TICKS && !(r->interrupt && r->interrupt(r->ud));
}

/**
 * Test a character from 256 up, by bitmap page or binary search.
 * @param s (const RSet*)
 * @param c (u32)
 * @return (bool)
 */
static bool rset_high(const RSet* s, u32 c) {
    if (s->page && c < 0x10000)
        return s->bits[s->page[c >> 8]][(c & 255) >> 5] >> (c & 31) & 1;
    u32 lo = 0, hi = s->n;
    while (lo < hi) {
        u32 m = (lo + hi) / 2;
        if (c > s->r[2 * m + 1])
            lo = m + 1;
        else
            hi = m;
    }
    return lo < s->n && c >= s->r[2 * lo];
}

/**
 * Tell whether a compiled set contains c.
 * @param s (const RSet*)
 * @param c (u32)
 * @return (bool)
 */
static inline bool rset_has(const RSet* s, u32 c) {
    return c < 256 ? s->lat[c >> 5] >> (c & 31) & 1 : rset_high(s, c);
}

/**
 * Mark the bytes that a set contains.
 * @param s (const RSet*)
 * @param v (U8x16)
 * @return (U8x16) 255 or 0
 */
static inline U8x16 rset_bytes(const RSet* s, U8x16 v) {
    const U8x16 bit = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
    U8x16 low = simd_load(s->lat), high = simd_load(s->lat + 4), at = v >> 3 & simd_all(15);
    U8x16 upper = (U8x16)(v >= simd_all(128));
    U8x16 row   = (simd_lookup(low, at) & ~upper) | (simd_lookup(high, at) & upper);
    return (U8x16)((row & simd_lookup(bit, v & simd_all(7))) != simd_all(0));
}

/**
 * Tell whether c is a word character for \b; fold adds the two that fold to s and k.
 * @param c (u32)
 * @param fold (bool)
 * @return (bool)
 */
static inline bool is_word(u32 c, bool fold) {
    return c < 128 ? ch_alpha((int)c) || ch_digit((int)c) || c == '_'
                   : fold && (c == 0x17F || c == 0x212A);
}

/**
 * Tell whether c is an ECMAScript line terminator.
 * @param c (u32)
 * @return (bool)
 */
static inline bool is_newline(u32 c) {
    return c == '\n' || c == '\r' || c == 0x2028 || c == 0x2029;
}

#define CH u8
#define WIDE 0
#define FN(x) x##_8
#include "exec_tmpl.h"
#undef CH
#undef WIDE
#undef FN
#define CH u16
#define WIDE 1
#define FN(x) x##_16
#include "exec_tmpl.h"

/**
 * Run a match and fill caps; 1 match, 0 none, -1 limit or interrupt.
 * @param re (Regexp*)
 * @param input (const void*)
 * @param width (int)
 * @param n (size_t)
 * @param start (size_t)
 * @param caps (i32*)
 * @param interrupt (bool (*)(void*))
 * @param ud (void*)
 * @return (int)
 */
int re_exec(Regexp* re, const void* input, int width, size_t n, size_t start, i32* caps,
            bool (*interrupt)(void*), void* ud) {
    if (start > n)
        return 0;
    if (n > 0x7FFFFFF0)
        return -1;
    Run r         = {.re        = re,
                     .regs      = re->regs,
                     .stk       = re->stack,
                     .cap       = re->stack_cap,
                     .budget    = TICK,
                     .interrupt = interrupt,
                     .ud        = ud};
    re->regs      = NULL;
    re->stack     = NULL;
    re->stack_cap = 0;
    if (!r.regs)
        r.regs = xreallocarray(NULL, re->nregs, sizeof *r.regs);
    if (!r.cap)
        grow_stack(&r, 0);
    memset(r.regs, 0xFF, re->nregs * sizeof *r.regs);
    int res = width == 1 ? search_8(&r, input, (i32)n, (i32)start)
                         : search_16(&r, input, (i32)n, (i32)start);
    if (res == 1)
        memcpy(caps, r.regs, 2 * (size_t)re->ncaps * sizeof *caps);
    else
        for (u32 i = 0; i < 2 * re->ncaps; i++)
            caps[i] = -1;
    free(re->regs);
    free(re->stack);
    re->regs = r.regs;
    if (r.cap > KEEP_STACK) {
        free(r.stk);
        r.stk = NULL;
        r.cap = 0;
    }
    re->stack     = r.stk;
    re->stack_cap = r.cap;
    return res;
}
