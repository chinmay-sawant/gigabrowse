#include "builtin_intl.h"
#include "builtin_intl_uca.h"
#include "unicode.h"

typedef struct Collator {
    IntlBase b;
    const UcaTailoring* t;
    Str type;
    bool search, shifted, numeric;
    int sensitivity, case_first;
} Collator;

typedef struct Ces {
    u64* p;
    u32 n, cap;
    u64 small[96];
} Ces;

#define CE(p, s, t, u) ((u64)(p) << 32 | (u64)(s) << 14 | (u64)(t) << 1 | (u64)(u))
#define CE_P(c) ((u32)((c) >> 32))
#define CE_S(c) ((u32)((c) >> 14) & 0x3ffff)
#define CE_T(c) ((u32)(c) >> 1 & 0x1fff)
#define COMMON_S (0x20u << 9)
#define COMMON_T (2u << 8)

/**
 * Append a collation element; o moves from its inline array to the heap as it grows.
 * @param o (Ces*)
 * @param c (u64)
 * @return (void)
 */
static void push(Ces* o, u64 c) {
    if (o->n == o->cap) {
        o->cap *= 2;
        u64* q = xmalloc(o->cap * sizeof *q);
        memcpy(q, o->p, o->n * sizeof *q);
        if (o->p != o->small)
            free(o->p);
        o->p = q;
    }
    o->p[o->n++] = c;
}

/**
 * Move the scripts that a locale puts first in front of the other letters.
 * Every primary weight stays distinct.
 * @param t (const UcaTailoring*)
 * @param p (u32)
 * @return (u32)
 */
static u32 reorder(const UcaTailoring* t, u32 p) {
    if (!t || !t->order[0])
        return p;
    u32 root = p >> 16, before = 0, moved = 0, letters = uca_letters;
    if (root < letters)
        return p;
    for (int i = 0; i < 12 && t->order[i]; i++) {
        const u16* r = uca_scripts[t->order[i] - 1];
        if (root >= r[0] && root <= r[1])
            return (letters + before + root - r[0]) << 16 | (p & 0xffff);
        before += (u32)(r[1] - r[0]) + 1;
        if (r[0] > root)
            moved += (u32)(r[1] - r[0]) + 1;
    }
    return (root + moved) << 16 | (p & 0xffff);
}

/**
 * Whether a tertiary weight of the root table marks an upper case form.
 * @param t (u32)
 * @return (bool)
 */
static bool upper_weight(u32 t) {
    return (t >= 8 && t <= 0xc) || t == 0xe || t == 0x11 || t == 0x12 || t == 0x1d;
}

/**
 * Append the elements of the root table from index `at` on, reordered for t.
 * @param o (Ces*)
 * @param t (const UcaTailoring*)
 * @param at (u32)
 * @return (void)
 */
static void push_root(Ces* o, const UcaTailoring* t, u32 at) {
    for (;; at++) {
        u32 v = uca_ce[at], p = v >> 15, s = v >> 6 & 0x1ff, w = v >> 1 & 0x1f;
        if (p | s | w)
            push(o, CE(p ? reorder(t, p << 16) : 0, s << 9, w << 8, upper_weight(w)));
        if (v & 1)
            return;
    }
}

/**
 * Root entry of a code point: element index + 1, bit 31 when it starts a contraction.
 * @param cp (u32)
 * @return (u32)
 */
static u32 single(u32 cp) {
    u32 b = cp >> 7;
    return b < (u32)uca_npages ? uca_block[uca_page[b]][cp & 127]
                               : uca_block[uca_page[uca_npages - 1]][0];
}

/**
 * Compare two sequences of n code points; returns less than, equal to or greater than 0.
 * @param a (const u32*)
 * @param b (const u32*)
 * @param n (int)
 * @return (int)
 */
static int cmp_seq(const u32* a, const u32* b, int n) {
    for (int i = 0; i < n; i++)
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    return 0;
}

/**
 * Find the tailored mapping of exactly these n code points; NULL when there is none.
 * @param t (const UcaTailoring*)
 * @param seq (const u32*)
 * @param n (int)
 * @return (const UcaMapping*)
 */
static const UcaMapping* find_tailored(const UcaTailoring* t, const u32* seq, int n) {
    u32 key[4] = {0};
    if (!t || n > 4)
        return NULL;
    memcpy(key, seq, (size_t)n * 4);
    const UcaMapping* m = uca_mappings + t->first;
    u32 lo = 0, hi = t->n;
    while (lo < hi) {
        u32 k = (lo + hi) / 2;
        int c = cmp_seq(m[k].cp, key, 4);
        if (!c)
            return m + k;
        if (c < 0)
            lo = k + 1;
        else
            hi = k;
    }
    return NULL;
}

/**
 * Find the root contraction of exactly these n code points; NULL when there is none.
 * @param seq (const u32*)
 * @param n (int)
 * @return (const UcaContraction*)
 */
static const UcaContraction* find_contraction(const u32* seq, int n) {
    u32 key[3] = {0};
    if (n < 2 || n > 3)
        return NULL;
    memcpy(key, seq, (size_t)n * 4);
    int lo = 0, hi = uca_ncontractions;
    while (lo < hi) {
        int k = (lo + hi) / 2, c = cmp_seq(uca_contractions[k].cp, key, 3);
        if (!c)
            return uca_contractions + k;
        if (c < 0)
            lo = k + 1;
        else
            hi = k;
    }
    return NULL;
}

/**
 * Whether a contraction or tailored mapping may begin with cp.
 * @param t (const UcaTailoring*)
 * @param cp (u32)
 * @return (bool)
 */
static bool may_start(const UcaTailoring* t, u32 cp) {
    if (single(cp) >> 31)
        return true;
    if (!t)
        return false;
    const UcaMapping* m = uca_mappings + t->first;
    u32 lo = 0, hi = t->n;
    while (lo < hi) {
        u32 k = (lo + hi) / 2;
        if (m[k].cp[0] < cp)
            lo = k + 1;
        else
            hi = k;
    }
    return lo < t->n && m[lo].cp[0] == cp;
}

/**
 * Whether c is a unified ideograph; sets the base of its implicit weights.
 * @param c (u32)
 * @param base (u32*)
 * @return (bool)
 */
static bool ideograph(u32 c, u32* base) {
    if ((c >= 0x4e00 && c <= 0x9fff) || (c >= 0xfa0e && c <= 0xfa29)) {
        *base = 0xfb40;
        return true;
    }
    if ((c >= 0x3400 && c <= 0x4dbf) || (c >= 0x20000 && c <= 0x2ebe0) ||
        (c >= 0x30000 && c <= 0x33479)) {
        *base = 0xfb80;
        return true;
    }
    return false;
}

/**
 * Append the implicit weights (UTS 10, section 10.1) of an unlisted code point.
 * @param o (Ces*)
 * @param t (const UcaTailoring*)
 * @param cp (u32)
 * @return (void)
 */
static void push_implicit(Ces* o, const UcaTailoring* t, u32 cp) {
    u32 base = 0xfbc0, aaaa, bbbb = (cp & 0x7fff) | 0x8000;
    if (t && t->han >= 0 && cp >= 0x3400 && cp < 0xa000 && uca_han[t->han][cp - 0x3400]) {
        push(o,
             CE(reorder(t, 0xfaffu << 16 | uca_han[t->han][cp - 0x3400]), COMMON_S, COMMON_T, 0));
        return;
    }
    if (cp >= 0x17000 && cp <= 0x18aff) {
        aaaa = 0xfb00;
        bbbb = (cp - 0x17000) | 0x8000;
    } else if (cp >= 0x18d00 && cp <= 0x18dff) {
        aaaa = 0xfb00;
        bbbb = (cp - 0x17000) | 0x8000;
    } else if (cp >= 0x1b170 && cp <= 0x1b2ff) {
        aaaa = 0xfb01;
        bbbb = (cp - 0x1b170) | 0x8000;
    } else if (cp >= 0x18b00 && cp <= 0x18cff) {
        aaaa = 0xfb02;
        bbbb = (cp - 0x18b00) | 0x8000;
    } else {
        ideograph(cp, &base);
        aaaa = base + (cp >> 15);
    }
    push(o, CE(reorder(t, aaaa << 16), COMMON_S, COMMON_T, 0));
    push(o, CE(bbbb << 16, 0, 0, 0));
}

/**
 * Whether cp has the general category Nd.
 * @param cp (u32)
 * @return (bool)
 */
static bool decimal_digit(u32 cp) {
    if (cp < 0x80)
        return ch_digit(cp);
    static _Thread_local const u32* nd;
    static _Thread_local size_t n;
    const u32* r = nd;
    if (!r) {
        r  = uc_property_ranges(S("Nd"), &n);
        nd = r;
    }
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t k = (lo + hi) / 2;
        if (r[2 * k + 1] < cp)
            lo = k + 1;
        else
            hi = k;
    }
    return lo < n && r[2 * lo] <= cp;
}

/**
 * Value of a decimal digit of any script, -1 for anything else.
 * @param cp (u32)
 * @return (int)
 */
static int digit_value(u32 cp) {
    u32 a = single(cp) & 0x7fffffff, zero = uca_ce[(single('0') & 0x7fffffff) - 1] >> 15;
    if (!a || !decimal_digit(cp))
        return -1;
    u32 v = uca_ce[a - 1], p = v >> 15;
    return (v & 1) && p >= zero && p < zero + 10 ? (int)(p - zero) : -1;
}

/**
 * Append the elements of the number at c[i] for numeric collation; returns its end.
 * @param o (Ces*)
 * @param c (const u32*)
 * @param i (u32)
 * @param n (u32)
 * @return (u32)
 */
static u32 push_number(Ces* o, const u32* c, u32 i, u32 n) {
    u32 zero = (uca_ce[(single('0') & 0x7fffffff) - 1] >> 15) << 16, e = i;
    while (i < n && digit_value(c[i]) == 0)
        i++;
    e = i;
    while (e < n && digit_value(c[e]) >= 0)
        e++;
    push(o, CE(zero | MIN(e - i, 0xffffu), COMMON_S, COMMON_T, 0));
    for (; i < e; i += 2)
        push(o, CE(zero | (u32)(digit_value(c[i]) * 11 +
                                (i + 1 < e ? digit_value(c[i + 1]) + 1 : 0) + 1),
                   COMMON_S, COMMON_T, 0));
    return e;
}

/**
 * Extend the sequence seq of *len code points by combining marks that follow later.
 * Marks from c[i] on may still belong to it, unless one of the same class stands between.
 * Those that were taken become 0xffffffff.
 * @param t (const UcaTailoring*)
 * @param c (u32*)
 * @param i (u32)
 * @param end (u32)
 * @param seq (u32*)
 * @param len (int*)
 * @param tm (const UcaMapping**)
 * @param rc (const UcaContraction**)
 * @return (void)
 */
static void take_marks(const UcaTailoring* t, u32* c, u32 i, u32 end, u32* seq, int* len,
                       const UcaMapping** tm, const UcaContraction** rc) {
    int last = 0;
    for (u32 j = i; j < end && *len < 4; j++) {
        int cc = c[j] == 0xffffffff ? -1 : uc_combining_class(c[j]);
        if (!cc)
            break;
        if (cc < 0 || cc == last)
            continue;
        seq[*len]               = c[j];
        const UcaMapping* a     = find_tailored(t, seq, *len + 1);
        const UcaContraction* b = a ? NULL : find_contraction(seq, *len + 1);
        if (a || b) {
            *tm = a;
            *rc = b;
            (*len)++;
            c[j] = 0xffffffff;
        } else
            last = cc;
    }
}

/**
 * Append the elements of the longest listed sequence at c[*i] and move *i behind it.
 * Returns false when nothing is listed and only one code point was passed.
 * @param o (Ces*)
 * @param t (const UcaTailoring*)
 * @param c (u32*)
 * @param i (u32*)
 * @param m (u32)
 * @return (bool)
 */
static bool push_sequence(Ces* o, const UcaTailoring* t, u32* c, u32* i, u32 m) {
    const UcaMapping* tm     = NULL;
    const UcaContraction* rc = NULL;
    int len                  = 0;
    for (int k = (int)MIN(m - *i, 4u); k > 0 && !len; k--)
        if ((tm = find_tailored(t, c + *i, k)) || (rc = find_contraction(c + *i, k)))
            len = k;
    u32 seq[5], from = *i;
    len = MAX(len, 1);
    memcpy(seq, c + from, (size_t)len * 4);
    *i += (u32)len;
    take_marks(t, c, *i, MIN(m, from + 64), seq, &len, &tm, &rc);
    if (tm)
        for (int k = 0; k < tm->n; k++) {
            u64 e = uca_tailored_ce[tm->ce + (u32)k];
            push(o, t->order[0] && CE_P(e) ? ((u64)reorder(t, CE_P(e)) << 32 | (u32)e) : e);
        }
    else if (rc)
        push_root(o, t, rc->ce);
    return tm || rc;
}

/**
 * Drop the elements of punctuation and of the marks on it, as ignorePunctuation asks.
 * @param o (Ces*)
 * @return (void)
 */
static void drop_punctuation(Ces* o) {
    u32 k     = 0;
    bool skip = false;
    for (u32 i = 0; i < o->n; i++) {
        u32 p = CE_P(o->p[i]);
        if (p)
            skip = p >> 16 <= uca_variable_top && p >> 16 > 1;
        if (!skip)
            o->p[k++] = o->p[i];
    }
    o->n = k;
}

/**
 * Compute the collation elements of a string; the caller frees o->p unless it is o->small.
 * @param f (const Collator*)
 * @param w (const u16*)
 * @param n (size_t)
 * @param o (Ces*)
 * @return (void)
 */
static void elements(const Collator* f, const u16* w, size_t n, Ces* o) {
    o->p                  = o->small;
    o->n                  = 0;
    o->cap                = ARRAY_LEN(o->small);
    const UcaTailoring* t = f->t;
    u16* norm             = NULL;
    for (size_t i = 0; i < n; i++)
        if (w[i] >= 0xc0) {
            norm = uc_normalize(w, n, UC_NFD, &n);
            w    = norm;
            break;
        }
    u32 small[128], *c = n > ARRAY_LEN(small) ? xmalloc(n * sizeof *c) : small, m = 0;
    for (size_t i = 0; i < n; i++) {
        u32 cp = w[i];
        if (cp >> 10 == 0x36 && i + 1 < n && w[i + 1] >> 10 == 0x37)
            cp = 0x10000 + ((cp - 0xd800) << 10) + (w[++i] - 0xdc00u);
        c[m++] = cp;
    }
    for (u32 i = 0; i < m;) {
        u32 cp = c[i];
        if (f->numeric && digit_value(cp) >= 0) {
            i = push_number(o, c, i, m);
            continue;
        }
        if (!may_start(t, cp))
            i++;
        else if (push_sequence(o, t, c, &i, m))
            continue;
        if (cp == 0xffffffff)
            continue;
        u32 at = single(cp) & 0x7fffffff;
        if (at)
            push_root(o, t, at - 1);
        else
            push_implicit(o, t, cp);
    }
    if (c != small)
        free(c);
    free(norm);
    if (f->shifted)
        drop_punctuation(o);
}

/**
 * Weight of an element at a level: 0 primary, 1 accents, 2 case only, 3 variants.
 * @param f (const Collator*)
 * @param c (u64)
 * @param level (int)
 * @return (u32)
 */
static u32 weight(const Collator* f, u64 c, int level) {
    switch (level) {
    case 0:
        return CE_P(c);
    case 1:
        return CE_S(c);
    case 2:
        return CE_P(c) ? 1 + (u32)((c & 1) ^ (f->case_first == 0)) : 0;
    default:
        return !CE_T(c)             ? 0
               : f->case_first == 2 ? CE_T(c)
                                    : CE_T(c) | (u32)((c & 1) ^ (f->case_first == 0)) << 13;
    }
}

/**
 * Compare two strings at one level; accents run backwards for Canadian French.
 * @param f (const Collator*)
 * @param a (const Ces*)
 * @param b (const Ces*)
 * @param level (int)
 * @return (int)
 */
static int compare_level(const Collator* f, const Ces* a, const Ces* b, int level) {
    bool back = level == 1 && f->t && f->t->flags & UCA_BACKWARDS;
    for (u32 i = 0, j = 0;;) {
        u32 x = 0, y = 0;
        while (i < a->n && !(x = weight(f, a->p[back ? a->n - 1 - i : i], level)))
            i++;
        while (j < b->n && !(y = weight(f, b->p[back ? b->n - 1 - j : j], level)))
            j++;
        if (x != y)
            return x < y ? -1 : 1;
        if (!x)
            return 0;
        i++;
        j++;
    }
}

/**
 * Compare two strings by the collator; returns -1, 0 or 1.
 * @param f (const Collator*)
 * @param a (const u16*)
 * @param na (size_t)
 * @param b (const u16*)
 * @param nb (size_t)
 * @return (int)
 */
static int compare(const Collator* f, const u16* a, size_t na, const u16* b, size_t nb) {
    if (na == nb && !memcmp(a, b, na * 2))
        return 0;
    Ces x, y;
    elements(f, a, na, &x);
    elements(f, b, nb, &y);
    int r = compare_level(f, &x, &y, 0);
    if (!r && (f->sensitivity == 1 || f->sensitivity == 3))
        r = compare_level(f, &x, &y, 1);
    if (!r && f->sensitivity == 2)
        r = compare_level(f, &x, &y, 2);
    if (!r && f->sensitivity == 3)
        r = compare_level(f, &x, &y, 3);
    if (x.p != x.small)
        free(x.p);
    if (y.p != y.small)
        free(y.p);
    return r;
}

/**
 * Find the tailoring of a type for a locale, "" being the standard one; NULL if none.
 * @param locale (Str)
 * @param type (const char*)
 * @return (const UcaTailoring*)
 */
static const UcaTailoring* tailoring(Str locale, const char* type) {
    Arena a = {0};
    LTag t;
    const UcaTailoring* r = NULL;
    if (ltag_parse(&a, locale, &t)) {
        LTag m = t;
        ltag_maximize(&m);
        Str c[] = {arena_printf(&a, STR_FMT "-" STR_FMT, STR_ARG(t.lang), STR_ARG(m.script)),
                   arena_printf(&a, STR_FMT "-" STR_FMT, STR_ARG(t.lang), STR_ARG(t.region)),
                   t.lang};
        for (int i = 0; i < 3 && !r; i++)
            for (int k = 0; k < uca_ntailorings; k++)
                if (str_eq(c[i], str_c(uca_tailorings[k].locale)) &&
                    !strcmp(uca_tailorings[k].type, type))
                    r = &uca_tailorings[k];
    }
    arena_free(&a);
    for (int k = 0; k < uca_ntailorings && !r; k++)
        if (!strcmp(uca_tailorings[k].locale, "und") && !strcmp(uca_tailorings[k].type, type))
            r = &uca_tailorings[k];
    return r;
}

static const char* const types[] = {"eor", "phonebk", "pinyin", "stroke", "trad"};

/**
 * List the collation types of a locale, separated by U+001F.
 * @param tab (int)
 * @return (Str)
 */
Str intl_collations(int tab) {
    if (tab == -2)
        return S("eor\x1fphonebk\x1fpinyin\x1fstroke\x1ftrad");
    for (int i = 0; i < intl_nnames; i++)
        if (intl_names[i].tab == tab) {
            Str l = str_c(intl_names[i].name);
            if (tailoring(l, "pinyin") || tailoring(l, "stroke"))
                return S("eor\x1fpinyin\x1fstroke");
            if (tailoring(l, "phonebk"))
                return S("eor\x1fphonebk");
            if (tailoring(l, "trad"))
                return S("eor\x1ftrad");
            break;
        }
    return S("eor");
}

/**
 * Whether v is a collation type of the locale, for RKey.ok.
 * @param tab (int)
 * @param v (Str)
 * @return (bool)
 */
static bool ok_co(int tab, Str v) {
    Str l = intl_collations(tab);
    for (int i = 0, n = ifields(l); i < n; i++)
        if (str_eq(ifield(l, i), v))
            return true;
    return false;
}

/**
 * Whether v is a value of the numeric option, for RKey.ok.
 * @param tab (int)
 * @param v (Str)
 * @return (bool)
 */
static bool ok_kn(int tab, Str v) { return str_eq(v, S("true")) || str_eq(v, S("false")); }

/**
 * Whether v is a value of the caseFirst option, for RKey.ok.
 * @param tab (int)
 * @param v (Str)
 * @return (bool)
 */
static bool ok_kf(int tab, Str v) {
    return str_eq(v, S("upper")) || str_eq(v, S("lower")) || str_eq(v, S("false"));
}

/**
 * Find the tailoring for the locale, the usage and the collation type; NULL for the root order.
 * @param f (const Collator*)
 * @return (const UcaTailoring*)
 */
static const UcaTailoring* pick_tailoring(const Collator* f) {
    const UcaTailoring* t = NULL;
    for (size_t i = 0; i < ARRAY_LEN(types) && f->type.n && !t; i++)
        if (str_eq(f->type, str_c(types[i])))
            t = tailoring(f->b.locale, types[i]);
    if (f->search)
        t = tailoring(f->b.locale, "phonebk");
    return t ? t : tailoring(f->b.locale, "");
}

/**
 * Implement InitializeCollator: a new Intl.Collator, or JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param proto (JSValue)
 * @param locales (JSValue)
 * @param o (JSValue)
 * @return (JSValue)
 */
static JSValue co_new(JSContext* cx, JSValue proto, JSValue locales, JSValue o) {
    static const char where[] = "Intl.Collator";
    locales                   = TRY(intl_canon(cx, locales));
    if (!js_is_undefined(o))
        o = TRY(js_to_object(cx, o));
    Collator* f = intl_alloc(sizeof *f);
    RKey k[3]   = {{.k = "co", .ok = ok_co}, {.k = "kf", .ok = ok_kf}, {.k = "kn", .ok = ok_kn}};
    int e, s, ip;
    if ((e = iopt_enum(cx, o, "usage", "sort search", where)) == -2)
        goto fail;
    f->search = e == 1;
    if (!iopt_matcher(cx, o, where) ||
        !iopt_type(cx, o, "collation", "co", where, &f->b.a, &k[0].opt))
        goto fail;
    if ((e = iopt_bool(cx, o, "numeric")) == -2)
        goto fail;
    if (e >= 0)
        k[2].opt = e ? S("true") : S("false");
    if ((e = iopt_enum(cx, o, "caseFirst", "upper lower false", where)) == -2)
        goto fail;
    if (e >= 0)
        k[1].opt = ienum("upper lower false", e);
    if (!intl_resolve(cx, locales, &f->b, k, 3))
        goto fail;
    if ((s = iopt_enum(cx, o, "sensitivity", "base accent case variant", where)) == -2 ||
        (ip = iopt_bool(cx, o, "ignorePunctuation")) == -2)
        goto fail;
    f->type        = f->search ? S("") : k[0].val;
    f->t           = pick_tailoring(f);
    int flags      = f->t ? f->t->flags : 0;
    f->numeric     = str_eq(k[2].val, S("true"));
    f->case_first  = str_eq(k[1].val, S("upper"))   ? 0
                     : str_eq(k[1].val, S("lower")) ? 1
                     : k[1].val.n                   ? 2
                     : flags & UCA_UPPER_FIRST      ? 0
                                                    : 2;
    f->sensitivity = s < 0 ? 3 : s;
    f->shifted     = ip < 0 ? (flags & UCA_SHIFTED) != 0 : ip;
    return intl_wrap(cx, IK_COLLATOR, proto, f);
fail:
    intl_free(f);
    return JS_EXCEPTION;
}

/**
 * Implement the Intl.Collator constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue co_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    return co_new(cx,
                  js_is_undefined(c->new_target)
                      ? cx->in[I_IntlCollatorPrototype]
                      : TRY(jo_create_from_ctor(cx, c->new_target, I_IntlCollatorPrototype)),
                  ARG(0), ARG(1));
}

/**
 * Compare two values as strings; returns the number the compare function gives.
 * @param cx (JSContext*)
 * @param f (const Collator*)
 * @param a (JSValue)
 * @param b (JSValue)
 * @return (JSValue)
 */
static JSValue co_run(JSContext* cx, const Collator* f, JSValue a, JSValue b) {
    a       = TRY(js_to_string(cx, a));
    b       = TRY(js_to_string(cx, b));
    u16 *fa = NULL, *fb = NULL;
    const u16 *x = jstr_u16(cx->rt, as_str(a), &fa), *y = jstr_u16(cx->rt, as_str(b), &fb);
    int r = compare(f, x, jstr_len(as_str(a)), y, jstr_len(as_str(b)));
    free(fa);
    free(fb);
    return js_int(r);
}

/**
 * The function that the compare getter returns, bound to its collator.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue co_bound(JSCall* c) {
    return co_run(c->cx, intl_data(js_closure_get(c->callee, 0), IK_COLLATOR), ARG(0), ARG(1));
}

/**
 * Implement the compare getter of Intl.Collator.prototype.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue co_compare(JSCall* c) {
    return intl_this(c, IK_COLLATOR, "get Intl.Collator.prototype.compare")
               ? intl_bound(c->cx, c->this_val, co_bound, 2)
               : JS_EXCEPTION;
}

/**
 * Implement Intl.Collator.prototype.resolvedOptions.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue co_resolved(JSCall* c) {
    JSContext* cx = c->cx;
    Collator* f   = intl_this(c, IK_COLLATOR, "Intl.Collator.prototype.resolvedOptions");
    if (!f)
        return JS_EXCEPTION;
    JSValue o = js_object(cx);
    iset_str(cx, o, "locale", f->b.locale);
    iset(cx, o, "usage", CSTR(f->search ? "search" : "sort"));
    iset_str(cx, o, "sensitivity", ienum("base accent case variant", f->sensitivity));
    iset(cx, o, "ignorePunctuation", js_bool(f->shifted));
    iset_str(cx, o, "collation", f->type.n ? f->type : S("default"));
    iset(cx, o, "numeric", js_bool(f->numeric));
    iset_str(cx, o, "caseFirst", ienum("upper lower false", f->case_first));
    return o;
}

/**
 * Convert `this` to a string; TypeError when it is undefined or null.
 * @param c (JSCall*)
 * @param method (const char*)
 * @return (JSValue)
 */
static JSValue this_string(JSCall* c, const char* method) {
    if (js_is_undefined(c->this_val) || js_is_null(c->this_val))
        return jerr_type(c->cx, "%s called on null or undefined", method);
    return js_to_string(c->cx, c->this_val);
}

/**
 * Implement String.prototype.localeCompare.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue locale_compare(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue s     = TRY(this_string(c, "String.prototype.localeCompare")),
            t = TRY(js_to_string(cx, ARG(0))), f = intl_cached(cx, IK_COLLATOR, ARG(1), ARG(2));
    if (js_is_undefined(f)) {
        f = TRY(co_new(cx, cx->in[I_IntlCollatorPrototype], ARG(1), ARG(2)));
        intl_cache(cx, IK_COLLATOR, ARG(1), ARG(2), f);
    }
    return co_run(cx, intl_data(f, IK_COLLATOR), s, t);
}

/**
 * Implement String.prototype.toLocaleUpperCase and toLocaleLowerCase.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue locale_case(JSCall* c) {
    JSContext* cx = c->cx;

    JSValue s = TRY(this_string(c, c->magic == UC_UPPER ? "String.prototype.toLocaleUpperCase"
                                                        : "String.prototype.toLocaleLowerCase"));
    Arena a   = {0};
    Str *l, lang = S("");
    int n;
    if (!intl_locale_list(cx, ARG(0), &a, &l, &n)) {
        arena_free(&a);
        return JS_EXCEPTION;
    }
    if (n) {
        size_t k = 0;
        while (k < l[0].n && l[0].p[k] != '-')
            k++;
        lang = str_sub(l[0], 0, k);
    }
    u16* f = NULL;
    size_t m;
    const u16* w = jstr_u16(cx->rt, as_str(s), &f);
    u16* r       = uc_convert_case(w, jstr_len(as_str(s)), (UcCase)c->magic, lang, &m);
    free(f);
    arena_free(&a);
    JSValue v = js_string16(cx, r, m);
    free(r);
    return v;
}

/**
 * Create Intl.Collator and the locale-aware String methods.
 * @param cx (JSContext*)
 * @param intl (JSValue)
 * @return (void)
 */
void intl_collator_init(JSContext* cx, JSValue intl) {
    static const JSPropDef p[] = {JS_STRC("@@toStringTag", "Intl.Collator"),
                                  JS_METHOD("resolvedOptions", co_resolved, 0, 0),
                                  JS_GETTER("compare", co_compare, 0)};
    intl_service(cx, intl, "Collator", co_ctor, JB_CTOR, I_IntlCollator, I_IntlCollatorPrototype);
    JB_PROPS(cx, cx->in[I_IntlCollatorPrototype], p);
    JSValue s = cx->in[I_StringPrototype];
    jb_method(cx, s, "localeCompare", locale_compare, 1, 0);
    jb_method(cx, s, "toLocaleUpperCase", locale_case, 0, UC_UPPER);
    jb_method(cx, s, "toLocaleLowerCase", locale_case, 0, UC_LOWER);
}
