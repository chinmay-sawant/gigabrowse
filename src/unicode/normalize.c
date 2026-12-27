#include "unicode.h"
#include "tables.h"
#include "u16buf.h"

enum {
    S_BASE  = 0xAC00,
    L_BASE  = 0x1100,
    V_BASE  = 0x1161,
    T_BASE  = 0x11A7,
    L_COUNT = 19,
    V_COUNT = 21,
    T_COUNT = 28,
    S_COUNT = L_COUNT * V_COUNT * T_COUNT
};

typedef struct Ch {
    u32 cp;
    u8 ccc;
} Ch;

typedef VEC(Ch) ChVec;

/**
 * Tell whether c is a precomposed Hangul syllable.
 * @param c (u32)
 * @return (bool)
 */
static bool is_syllable(u32 c) { return c - S_BASE < S_COUNT; }

/**
 * Unicode's Quick_Check: true means already normalized; false may be a false alarm.
 * @param p (const u16*)
 * @param n (size_t)
 * @param form (UcNorm)
 * @return (bool)
 */
static bool quick_check(const u16* p, size_t n, UcNorm form) {
    bool decomposed = form == UC_NFD || form == UC_NFKD,
         compat     = form == UC_NFKC || form == UC_NFKD;
    u32 easy        = decomposed ? compat ? 0xA0 : 0xC0 : compat ? 0xA0 : 0x300;
    u8 last         = 0;
    for (size_t i = 0; i < n;) {
        if (p[i] < easy) {
            last = 0;
            i++;
            continue;
        }
        u32 c              = u16_next(p, n, &i);
        const UcNormRec* r = uc_norm(c);
        if (r->ccc && last > r->ccc)
            return false;
        last = r->ccc;
        if (decomposed ? (compat ? r->ncompat : r->ncanon) || is_syllable(c)
                       : r->not_nfc >> compat & 1)
            return false;
    }
    return true;
}

/**
 * Append a character with its combining class.
 * @param v (ChVec*)
 * @param c (u32)
 * @return (void)
 */
static void push(ChVec* v, u32 c) { vec_push(v, (Ch){c, uc_norm(c)->ccc}); }

/**
 * Append the full decomposition of c, or c itself when it has none.
 * @param v (ChVec*)
 * @param c (u32)
 * @param compat (bool)
 * @return (void)
 */
static void push_decomposed(ChVec* v, u32 c, bool compat) {
    if (is_syllable(c)) {
        u32 s = c - S_BASE;
        push(v, L_BASE + s / (V_COUNT * T_COUNT));
        push(v, V_BASE + s / T_COUNT % V_COUNT);
        if (s % T_COUNT)
            push(v, T_BASE + s % T_COUNT);
        return;
    }
    const UcNormRec* r = uc_norm(c);
    const u16* d       = uc_decomp_units + (compat ? r->compat : r->canon);
    size_t n           = compat ? r->ncompat : r->ncanon;
    if (!n)
        vec_push(v, (Ch){c, r->ccc});
    for (size_t i = 0; i < n;)
        push(v, u16_next(d, n, &i));
}

/**
 * Stable sort of a run of marks by class. Runs can be as long as the page likes, so no insertion
 * sort for those.
 * @param p (Ch*)
 * @param n (size_t)
 * @return (void)
 */
static void order_run(Ch* p, size_t n) {
    if (n <= 16) {
        for (size_t i = 1; i < n; i++) {
            Ch t     = p[i];
            size_t j = i;
            for (; j && p[j - 1].ccc > t.ccc; j--)
                p[j] = p[j - 1];
            p[j] = t;
        }
        return;
    }
    size_t at[257] = {0};
    for (size_t i = 0; i < n; i++)
        at[p[i].ccc + 1]++;
    for (int i = 0; i < 256; i++)
        at[i + 1] += at[i];
    Ch* tmp = xreallocarray(NULL, n, sizeof *tmp);
    for (size_t i = 0; i < n; i++)
        tmp[at[p[i].ccc]++] = p[i];
    memcpy(p, tmp, n * sizeof *p);
    free(tmp);
}

/**
 * Return the primary composite of a followed by b, or 0.
 * @param a (u32)
 * @param b (u32)
 * @return (u32)
 */
u32 uc_compose(u32 a, u32 b) {
    if (a - L_BASE < L_COUNT && b - V_BASE < V_COUNT)
        return S_BASE + ((a - L_BASE) * V_COUNT + (b - V_BASE)) * T_COUNT;
    if (is_syllable(a) && (a - S_BASE) % T_COUNT == 0 && b > T_BASE && b < T_BASE + T_COUNT)
        return a + (b - T_BASE);
    if (!(uc_norm(b)->not_nfc & 1))
        return 0;
    size_t lo = 0, hi = ARRAY_LEN(uc_compositions);
    while (lo < hi) {
        size_t mid        = (lo + hi) / 2;
        const UcTriple* t = &uc_compositions[mid];
        if (t->a == a && t->b == b)
            return t->c;
        if (t->a < a || (t->a == a && t->b < b))
            lo = mid + 1;
        else
            hi = mid;
    }
    return 0;
}

/**
 * Write the first 4 characters of the canonical decomposition and return their number.
 * @param cp (u32)
 * @param out (u32[4])
 * @return (int)
 */
int uc_decompose(u32 cp, u32 out[4]) {
    ChVec v = {0};
    push_decomposed(&v, cp, false);
    int n = (int)MIN(v.n, 4);
    for (int i = 0; i < n; i++)
        out[i] = v.p[i].cp;
    vec_free(&v);
    return n;
}

/**
 * Compose a decomposed, ordered sequence in place and return its new length.
 * @param p (Ch*)
 * @param n (size_t)
 * @return (size_t)
 */
static size_t compose(Ch* p, size_t n) {
    size_t out = 0, starter = SIZE_MAX;
    for (size_t i = 0; i < n; i++) {
        if (starter != SIZE_MAX &&
            (out == starter + 1 || (p[out - 1].ccc && p[out - 1].ccc < p[i].ccc))) {
            u32 c = uc_compose(p[starter].cp, p[i].cp);
            if (c) {
                p[starter].cp = c;
                continue;
            }
        }
        if (!p[i].ccc)
            starter = out;
        p[out++] = p[i];
    }
    return out;
}

/**
 * Normalize n units to a form of UAX #15; returns a malloc'd array of *out_n units.
 * @param p (const u16*)
 * @param n (size_t)
 * @param form (UcNorm)
 * @param out_n (size_t*)
 * @return (u16*)
 */
u16* uc_normalize(const u16* p, size_t n, UcNorm form, size_t* out_n) {
    U16Buf out = {0};
    vec_reserve(&out, n + 1);
    if (quick_check(p, n, form)) {
        u16_append(&out, p, n);
        *out_n = n;
        return out.p;
    }
    ChVec v = {0};
    vec_reserve(&v, n + n / 2);
    for (size_t i = 0; i < n;)
        push_decomposed(&v, u16_next(p, n, &i), form == UC_NFKC || form == UC_NFKD);
    for (size_t i = 0; i < v.n;) {
        size_t j = i;
        while (j < v.n && v.p[j].ccc)
            j++;
        if (j > i + 1)
            order_run(v.p + i, j - i);
        i = j + 1;
    }
    if (form == UC_NFC || form == UC_NFKC)
        v.n = compose(v.p, v.n);
    for (size_t i = 0; i < v.n; i++)
        u16_push(&out, v.p[i].cp);
    vec_free(&v);
    *out_n = out.n;
    return out.p;
}
