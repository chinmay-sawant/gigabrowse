#include "internal.h"
#include "unicode.h"
#include <pthread.h>

static const u32 digit_r[]     = {'0', '9'};
static const u32 word_r[]      = {'0', '9', 'A', 'Z', '_', '_', 'a', 'z'};
static const u32 word_fold_r[] = {'0', '9', 'A',   'Z',   '_',    '_',
                                  'a', 'z', 0x17F, 0x17F, 0x212A, 0x212A};
static const u32 space_r[]     = {9,      13,     32,     32,     0xA0,   0xA0,   0x1680,
                                  0x1680, 0x2000, 0x200A, 0x2028, 0x2029, 0x202F, 0x202F,
                                  0x205F, 0x205F, 0x3000, 0x3000, 0xFEFF, 0xFEFF};
static const u32 dot_r[]       = {0, 9, 11, 12, 14, 0x2027, 0x202A, 0x10FFFF};
const CharSet re_set_digit = {digit_r, 1}, re_set_word = {word_r, 4},
              re_set_word_fold = {word_fold_r, 6}, re_set_space = {space_r, 10},
              re_set_dot = {dot_r, 4};

/**
 * Append the range lo..hi, extending the last one when it is adjacent; may leave it unsorted.
 * @param b (SetBuf*)
 * @param lo (u32)
 * @param hi (u32)
 * @return (void)
 */
void set_add(SetBuf* b, u32 lo, u32 hi) {
    if (b->n && b->p[b->n - 1] != 0x10FFFF && b->p[b->n - 1] + 1 == lo) {
        b->p[b->n - 1] = hi;
        return;
    }
    vec_reserve(b, b->n + 2);
    b->p[b->n++] = lo;
    b->p[b->n++] = hi;
}

/**
 * Append all ranges of s, without merging.
 * @param b (SetBuf*)
 * @param s (CharSet)
 * @return (void)
 */
void set_add_set(SetBuf* b, CharSet s) {
    if (!s.n)
        return;
    vec_reserve(b, b->n + 2 * (size_t)s.n);
    memcpy(b->p + b->n, s.r, 8 * (size_t)s.n);
    b->n += 2 * (size_t)s.n;
}

/**
 * Order by the first u32 of an entry, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_range(const void* a, const void* b) {
    u32 x = *(const u32*)a, y = *(const u32*)b;
    return x < y ? -1 : x > y;
}

/**
 * Sort the ranges and merge those that overlap or touch.
 * @param b (SetBuf*)
 * @return (void)
 */
void set_norm(SetBuf* b) {
    bool sorted = true;
    for (size_t i = 2; i < b->n && sorted; i += 2)
        sorted = b->p[i] > b->p[i - 1] + 1;
    if (sorted)
        return;
    qsort(b->p, b->n / 2, 8, cmp_range);
    size_t w = 2;
    for (size_t i = 2; i < b->n; i += 2) {
        if (b->p[i] <= b->p[w - 1] + 1)
            b->p[w - 1] = MAX(b->p[w - 1], b->p[i + 1]);
        else {
            b->p[w]     = b->p[i];
            b->p[w + 1] = b->p[i + 1];
            w += 2;
        }
    }
    b->n = w;
}

/**
 * Replace a normalized set by its complement in 0..max; the result is normalized.
 * @param b (SetBuf*)
 * @param max (u32)
 * @return (void)
 */
void set_invert(SetBuf* b, u32 max) {
    vec_reserve(b, b->n + 2);
    size_t w  = 0;
    u32 lo    = 0;
    bool open = true;
    u32* p    = b->p;

    for (size_t i = 0; i < b->n; i += 2) {
        u32 a = p[i], z = p[i + 1];
        if (a > max)
            break;
        if (a > lo) {
            p[w++] = lo;
            p[w++] = a - 1;
        }
        if (z >= max) {
            open = false;
            break;
        }
        lo = z + 1;
    }
    if (open) {
        p[w++] = lo;
        p[w++] = max;
    }
    b->n = w;
}

/**
 * Keep what is also in s; both sets must be normalized.
 * @param b (SetBuf*)
 * @param s (CharSet)
 * @return (void)
 */
void set_intersect(SetBuf* b, CharSet s) {
    SetBuf o = {0};
    for (size_t i = 0, j = 0; i < b->n / 2 && j < s.n;) {
        u32 lo = MAX(b->p[2 * i], s.r[2 * j]), hi = MIN(b->p[2 * i + 1], s.r[2 * j + 1]);
        if (lo <= hi)
            set_add(&o, lo, hi);
        if (b->p[2 * i + 1] < s.r[2 * j + 1])
            i++;
        else
            j++;
    }
    vec_free(b);
    *b = o;
}

/**
 * Remove what is in s; both sets must be normalized.
 * @param b (SetBuf*)
 * @param s (CharSet)
 * @return (void)
 */
void set_subtract(SetBuf* b, CharSet s) {
    SetBuf t = {0};
    set_add_set(&t, s);
    set_invert(&t, 0x10FFFF);
    set_intersect(b, set_view(&t));
    vec_free(&t);
}

/**
 * Tell whether c is in a normalized set, by binary search.
 * @param s (CharSet)
 * @param c (u32)
 * @return (bool)
 */
bool set_has(CharSet s, u32 c) {
    u32 lo = 0, hi = s.n;
    while (lo < hi) {
        u32 m = (lo + hi) / 2;
        if (c > s.r[2 * m + 1])
            lo = m + 1;
        else
            hi = m;
    }
    return lo < s.n && c >= s.r[2 * lo];
}

/**
 * Canonicalize(ch) of ECMA-262 for ignoreCase: simple folding with u/v, else upper case.
 * @param c (u32)
 * @param unicode (bool)
 * @return (u32)
 */
u32 re_canon(u32 c, bool unicode) {
    if (c < 128) {
        if (unicode)
            return c >= 'A' && c <= 'Z' ? c + 32 : c;
        return c >= 'a' && c <= 'z' ? c - 32 : c;
    }
    if (unicode)
        return uc_simple_fold(c);
    if (c >= 0x1F80 && c <= 0x1FF3 && (c < 0x1FB0 || c == 0x1FB3 || c == 0x1FC3 || c == 0x1FF3))
        return c;
    u32 u = uc_simple_upper(c);
    return u < 128 || u > 0xFFFF ? c : u;
}

typedef struct Orbit {
    u32 c, canon;
} Orbit;

typedef struct FoldTab {
    Orbit* by_canon;

    struct {
        u32 c, at, n;
    }* by_char;

    size_t n;
} FoldTab;

static FoldTab fold_tabs[2];
static pthread_once_t fold_once = PTHREAD_ONCE_INIT;

/**
 * Order by canonical form, then by character, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_orbit(const void* a, const void* b) {
    const Orbit *x = a, *y = b;
    if (x->canon != y->canon)
        return x->canon < y->canon ? -1 : 1;
    return x->c < y->c ? -1 : x->c > y->c;
}

/**
 * Build the tables of case variants, without and with Unicode mode; run through pthread_once.
 * @return (void)
 */
static void fold_init(void) {
    for (int uni = 0; uni < 2; uni++) {
        u32 limit    = uni ? 0x20000 : 0x10000;
        VEC(Orbit) v = {0};
        u8* head     = xcalloc(limit, 1);
        for (u32 c = 0; c < limit; c++) {
            u32 k = re_canon(c, uni);
            if (k == c || k >= limit)
                continue;
            vec_push(&v, (Orbit){c, k});
            if (!head[k]) {
                head[k] = 1;
                vec_push(&v, (Orbit){k, k});
            }
        }
        free(head);
        FoldTab* t = &fold_tabs[uni];
        if (v.n)
            qsort(v.p, v.n, sizeof *v.p, cmp_orbit);
        t->by_canon = v.p;
        t->n        = v.n;
        t->by_char  = xcalloc(v.n + 1, sizeof *t->by_char);
        for (size_t i = 0; i < v.n;) {
            size_t j = i;
            while (j < v.n && v.p[j].canon == v.p[i].canon)
                j++;
            for (size_t k = i; k < j; k++) {
                t->by_char[k].c  = v.p[k].c;
                t->by_char[k].at = (u32)i;
                t->by_char[k].n  = (u32)(j - i);
            }
            i = j;
        }
        if (v.n)
            qsort(t->by_char, v.n, sizeof *t->by_char, cmp_range);
    }
}

/**
 * Return the index of the first by_char entry whose character is not below c.
 * @param t (const FoldTab*)
 * @param c (u32)
 * @return (size_t)
 */
static size_t fold_lower_bound(const FoldTab* t, u32 c) {
    size_t lo = 0, hi = t->n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (t->by_char[m].c < c)
            lo = m + 1;
        else
            hi = m;
    }
    return lo;
}

/**
 * Add all case variants of the members and normalize.
 * @param b (SetBuf*)
 * @param unicode (bool)
 * @return (void)
 */
void set_close(SetBuf* b, bool unicode) {
    pthread_once(&fold_once, fold_init);
    const FoldTab* t = &fold_tabs[unicode];
    set_norm(b);
    size_t n = b->n;
    for (size_t i = 0; i < n; i += 2) {
        u32 hi = b->p[i + 1];
        for (size_t k = fold_lower_bound(t, b->p[i]); k < t->n && t->by_char[k].c <= hi; k++) {
            for (u32 m = 0; m < t->by_char[k].n; m++) {
                u32 c = t->by_canon[t->by_char[k].at + m].c;
                if (c < b->p[i] || c > hi)
                    set_add(b, c, c);
            }
        }
    }
    set_norm(b);
}

/**
 * Write all characters that match c when case is ignored, sorted, and return their number.
 * @param c (u32)
 * @param unicode (bool)
 * @param out (u32[RE_MAX_ORBIT])
 * @return (int)
 */
int re_orbit(u32 c, bool unicode, u32 out[RE_MAX_ORBIT]) {
    if (c < 128) {
        u32 l = c | 32;
        if (l < 'a' || l > 'z') {
            out[0] = c;
            return 1;
        }
        if (!unicode || (l != 'k' && l != 's')) {
            out[0] = l ^ 32;
            out[1] = l;
            return 2;
        }
    }
    pthread_once(&fold_once, fold_init);
    const FoldTab* t = &fold_tabs[unicode];
    size_t k         = fold_lower_bound(t, c);
    if (k == t->n || t->by_char[k].c != c) {
        out[0] = c;
        return 1;
    }
    int n = 0;
    for (u32 m = 0; m < t->by_char[k].n && n < RE_MAX_ORBIT; m++)
        out[n++] = t->by_canon[t->by_char[k].at + m].c;
    return n;
}
