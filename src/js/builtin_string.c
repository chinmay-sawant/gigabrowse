#include "builtin.h"

static const char ascii_order[] = "_-,;:!?.'\"()[]{}@*/\\&#%`^+<=>|~$";

enum {
    RANK_SPACE   = 1,
    RANK_MARK    = 0x10,
    RANK_OTHER   = 0x100,
    RANK_DIGIT   = 0x200000,
    RANK_LETTER  = 0x300000,
    RANK_FOREIGN = 0x400000
};

#define LETTER(ch) (u32)(RANK_LETTER + ((ch) - 'a') * 16)

static const struct {
    u16 cp;
    char base[3];
    u8 after;
} extra[] = {
    {0xDF, "ss", 0},  {0xE6, "ae", 0}, {0xF0, "d", 2},  {0xF8, "o", 0},
    {0xFE, "t", 9},   {0x111, "d", 1}, {0x127, "h", 1}, {0x131, "i", 1},
    {0x133, "ij", 0}, {0x138, "q", 1}, {0x142, "l", 0}, {0x14B, "n", 1},
    {0x153, "oe", 0}, {0x167, "t", 1}, {0x192, "f", 1}, {0x259, "e", 1},
};

typedef struct Elem {
    u32 primary, second;
    u8 upper;
} Elem;

/**
 * Primary weight of an ASCII character, 0 when it is ignored.
 * @param c (u32)
 * @return (u32)
 */
static u32 ascii_rank(u32 c) {
    if (c == ' ' || (c >= 9 && c <= 13))
        return RANK_SPACE + (c == ' ' ? 5 : c - 9);
    if (ch_digit((int)c))
        return RANK_DIGIT + (c - '0');
    if (ch_alpha((int)c))
        return LETTER((u32)ch_lower((int)c));
    const char* p = c > 32 && c < 127 ? strchr(ascii_order, (int)c) : NULL;
    return p ? RANK_MARK + (u32)(p - ascii_order) : 0;
}

/**
 * Get the elements of one code point of decomposed text; returns how many.
 * @param cp (u32)
 * @param out (Elem[2])
 * @return (int)
 */
static int elements(u32 cp, Elem out[2]) {
    if (cp < 128) {
        out[0] = (Elem){ascii_rank(cp), 0, cp >= 'A' && cp <= 'Z'};
        return 1;
    }
    if (uc_is_combining(cp)) {
        out[0] = (Elem){0, cp, 0};
        return 1;
    }
    u32 low = uc_simple_lower(cp);
    bool up = low != cp;
    for (size_t i = 0; i < ARRAY_LEN(extra); i++) {
        if (extra[i].cp != low)
            continue;
        int n = 0;
        for (const char* b = extra[i].base; *b; b++)
            out[n++] = (Elem){LETTER((u8)*b) + extra[i].after, extra[i].after ? 0 : cp, up};
        return n;
    }
    if (uc_default_ignorable(cp)) {
        out[0] = (Elem){0};
        return 1;
    }
    if (uc_white_space(cp))
        out[0] = (Elem){RANK_SPACE + 6, cp, 0};
    else
        out[0] = (Elem){(uc_id_start(cp) ? RANK_FOREIGN : RANK_OTHER) + low, 0, up};
    return 1;
}

typedef struct Walk {
    const u16* p;
    size_t i, n;
    Elem e[2];
    int at, have;
} Walk;

/**
 * Advance to the next element, accents included.
 * @param w (Walk*)
 * @param e (Elem*)
 * @return (bool)
 */
static bool next_elem(Walk* w, Elem* e) {
    if (w->at < w->have) {
        *e = w->e[w->at++];
        return true;
    }
    if (w->i >= w->n)
        return false;
    u32 c = w->p[w->i++];
    if ((c & 0xFC00) == 0xD800 && w->i < w->n && (w->p[w->i] & 0xFC00) == 0xDC00)
        c = 0x10000 + ((c - 0xD800) << 10) + (w->p[w->i++] - 0xDC00u);
    w->have = elements(c, w->e);
    w->at   = 1;
    *e      = w->e[0];
    return true;
}

/**
 * Advance to the next element with a primary weight; false at the end.
 * @param w (Walk*)
 * @param e (Elem*)
 * @param mark (u32*)
 * @return (bool)
 */
static bool next_base(Walk* w, Elem* e, u32* mark) {
    while (next_elem(w, e)) {
        if (e->primary)
            return true;
        if (e->second && !*mark)
            *mark = e->second;
    }
    return false;
}

/**
 * Compare NFD strings by base letters, then accents, then case, then code units.
 * @param a (const u16*)
 * @param an (size_t)
 * @param b (const u16*)
 * @param bn (size_t)
 * @return (int)
 */
static int compare_decomposed(const u16* a, size_t an, const u16* b, size_t bn) {
    Walk x = {.p = a, .n = an}, y = {.p = b, .n = bn};
    int second = 0, third = 0;
    for (;;) {
        Elem e, f;
        u32 ma = 0, mb = 0;
        bool p = next_base(&x, &e, &ma), q = next_base(&y, &f, &mb);
        if (!second && ma != mb)
            second = ma < mb ? -1 : 1;
        if (!p || !q) {
            if (p != q)
                return p ? 1 : -1;
            break;
        }
        if (e.primary != f.primary)
            return e.primary < f.primary ? -1 : 1;
        if (!second && e.second != f.second)
            second = e.second < f.second ? -1 : 1;
        if (!third && e.upper != f.upper)
            third = e.upper ? 1 : -1;
    }
    if (second || third)
        return second ? second : third;
    size_t n = MIN(an, bn);
    for (size_t i = 0; i < n; i++)
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    return an < bn ? -1 : an > bn;
}

/**
 * Whether a flat string holds only ASCII characters.
 * @param s (JSString*)
 * @return (bool)
 */
static bool all_ascii(JSString* s) {
    if (jstr_wide(s))
        return false;
    const u8* p = jstr_l(s);
    u8 or       = 0;
    for (u32 i = 0, n = jstr_len(s); i < n; i++)
        or |= p[i];
    return or < 128;
}

/**
 * Compare two strings in the order of the root collation; returns -1, 0 or 1.
 * @param cx (JSContext*)
 * @param a (JSString*)
 * @param b (JSString*)
 * @return (int)
 */
int lib_collate(JSContext* cx, JSString* a, JSString* b) {
    JSRuntime* rt = cx->rt;
    if (jstr_eq(rt, a, b))
        return 0;
    jstr_flat(rt, a);
    jstr_flat(rt, b);
    if (all_ascii(a) && all_ascii(b)) {
        static _Thread_local u32 rank[128];
        if (!rank[' '])
            for (u32 i = 0; i < 128; i++)
                rank[i] = ascii_rank(i);
        const u8 *p = jstr_l(a), *q = jstr_l(b), *pe = p + jstr_len(a), *qe = q + jstr_len(b);
        int third = 0;
        for (;; p++, q++) {
            while (p < pe && !rank[*p])
                p++;
            while (q < qe && !rank[*q])
                q++;
            if (p == pe || q == qe)
                break;
            if (rank[*p] != rank[*q])
                return rank[*p] < rank[*q] ? -1 : 1;
            if (!third && *p != *q)
                third = *p > *q ? -1 : 1;
        }
        if (p != pe || q != qe)
            return p != pe ? 1 : -1;
        return third ? third : jstr_cmp(rt, a, b);
    }
    u16 *fa, *fb;
    size_t an, bn;
    const u16 *wa = jstr_u16(rt, a, &fa), *wb = jstr_u16(rt, b, &fb);
    u16 *na = uc_normalize(wa, jstr_len(a), UC_NFD, &an),
        *nb = uc_normalize(wb, jstr_len(b), UC_NFD, &bn);
    int r   = compare_decomposed(na, an, nb, bn);
    free(fa);
    free(fb);
    free(na);
    free(nb);
    return r;
}

/**
 * Implement String.prototype.localeCompare without locale data.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue locale_compare(JSCall* c) {
    JSContext* cx = c->cx;
    if (js_is_nullish(c->this_val))
        return jerr_type(cx, "String.prototype.localeCompare called on null or undefined");
    JSValue a = TRY(jv_to_str(cx, c->this_val)), b = TRY(jv_to_str(cx, ARG(0)));
    return js_int(lib_collate(cx, as_str(a), as_str(b)));
}

/**
 * Add localeCompare to String.prototype.
 * @param cx (JSContext*)
 * @return (void)
 */
void js_init_string(JSContext* cx) {
    jb_method(cx, cx->in[I_StringPrototype], "localeCompare", locale_compare, 1, 0);
}
