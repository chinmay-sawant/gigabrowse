#include "unicode.h"
#include "tables.h"

/**
 * Read the UTF-8 character at *i and advance.
 * @param s (Str)
 * @param i (size_t*)
 * @return (u32)
 */
static u32 decode(Str s, size_t* i) {
    const char* p = s.p + *i;
    u32 c         = utf8_next(&p, s.p + s.n);
    *i            = (size_t)(p - s.p);
    return c;
}

typedef struct Cluster {
    const UcChar* prev;
    bool pict, pict_zwj, linked, ri_odd;
} Cluster;

/**
 * Needs no context: true unless one of the rules GB3 to GB9b joins the pair.
 * @param a (const UcChar*)
 * @param b (const UcChar*)
 * @return (bool)
 */
static bool pair_breaks(const UcChar* a, const UcChar* b) {
    u8 x = a->gcb, y = b->gcb;
    if (x == GCB_CR && y == GCB_LF)
        return false;
    if (x == GCB_CR || x == GCB_LF || x == GCB_Control || y == GCB_CR || y == GCB_LF ||
        y == GCB_Control)
        return true;
    if (x == GCB_L && (y == GCB_L || y == GCB_V || y == GCB_LV || y == GCB_LVT))
        return false;
    if ((x == GCB_LV || x == GCB_V) && (y == GCB_V || y == GCB_T))
        return false;
    if ((x == GCB_LVT || x == GCB_T) && y == GCB_T)
        return false;
    return !(y == GCB_Extend || y == GCB_ZWJ || y == GCB_SpacingMark || x == GCB_Prepend);
}

/**
 * A pair that GB9c, GB11 or GB12 may join depending on what came before.
 * @param a (const UcChar*)
 * @param b (const UcChar*)
 * @return (bool)
 */
static bool pair_contextual(const UcChar* a, const UcChar* b) {
    return (a->gcb == GCB_Regional_Indicator && b->gcb == GCB_Regional_Indicator) ||
           (b->flags & UCF_INCB_CONSONANT) || (a->gcb == GCB_ZWJ && (b->flags & UCF_PICTOGRAPHIC));
}

/**
 * Update the cluster state with its next character.
 * @param k (Cluster*)
 * @param c (const UcChar*)
 * @return (void)
 */
static void cluster_add(Cluster* k, const UcChar* c) {
    k->pict_zwj = k->pict && c->gcb == GCB_ZWJ;
    k->pict     = (c->flags & UCF_PICTOGRAPHIC) || (k->pict && c->gcb == GCB_Extend);
    k->linked   = (c->flags & UCF_INCB_LINKER) || (k->linked && (c->flags & UCF_INCB_EXTEND));
    k->ri_odd   = c->gcb == GCB_Regional_Indicator && !k->ri_odd;
    k->prev     = c;
}

/**
 * Return the end of the grapheme cluster that starts at from (UAX #29).
 * @param s (Str)
 * @param from (size_t)
 * @return (size_t)
 */
size_t uc_next_grapheme(Str s, size_t from) {
    if (from >= s.n)
        return s.n;
    size_t i = from;
    u32 cp   = decode(s, &i);
    if (cp >= 0x20 && cp < 0x7F && i < s.n && (u8)s.p[i] < 0x80)
        return i;
    Cluster k = {0};
    cluster_add(&k, uc_char(cp));
    while (i < s.n) {
        size_t at       = i;
        const UcChar* c = uc_char(decode(s, &i));
        if (pair_breaks(k.prev, c) && !(k.linked && (c->flags & UCF_INCB_CONSONANT)) &&
            !(k.pict_zwj && (c->flags & UCF_PICTOGRAPHIC)) &&
            !(k.ri_odd && c->gcb == GCB_Regional_Indicator))
            return at;
        cluster_add(&k, c);
    }
    return s.n;
}

/**
 * Start of the character ending at i, agreeing with how the forward decoder groups malformed bytes.
 * @param s (Str)
 * @param i (size_t)
 * @return (size_t)
 */
static size_t char_before(Str s, size_t i) {
    for (size_t back = 1; back <= 4 && back <= i; back++) {
        size_t at = i - back, end = at;
        if (((u8)s.p[at] & 0xC0) == 0x80 && back < 4)
            continue;
        decode(s, &end);
        if (end == i)
            return at;
        break;
    }
    return i - 1;
}

/**
 * Return the start of the grapheme cluster that ends at or contains from; 0 at the start.
 * @param s (Str)
 * @param from (size_t)
 * @return (size_t)
 */
size_t uc_prev_grapheme(Str s, size_t from) {
    if (from > s.n)
        from = s.n;
    if (!from)
        return 0;
    size_t start = char_before(s, from), i = start;
    const UcChar* c = uc_char(decode(s, &i));
    while (start) {
        size_t at       = char_before(s, start);
        i               = at;
        const UcChar* b = uc_char(decode(s, &i));
        if (pair_breaks(b, c) && !pair_contextual(b, c))
            break;
        start = at;
        c     = b;
    }
    for (;;) {
        size_t next = uc_next_grapheme(s, start);
        if (next >= from)
            return start;
        start = next;
    }
}

/**
 * Tell whether rule WB4 skips the character.
 * @param c (const UcChar*)
 * @return (bool)
 */
static bool ignorable(const UcChar* c) {
    return c->wb == WB_Extend || c->wb == WB_Format || c->wb == WB_ZWJ;
}

/**
 * Tell whether a word break class is a line end, which always breaks.
 * @param w (u8)
 * @return (bool)
 */
static bool newline(u8 w) { return w == WB_CR || w == WB_LF || w == WB_Newline; }

/**
 * Tell whether a word break class is a letter (AHLetter).
 * @param w (u8)
 * @return (bool)
 */
static bool letter(u8 w) { return w == WB_ALetter || w == WB_Hebrew_Letter; }

/**
 * Tell whether a word break class joins with ExtendNumLet such as the underscore.
 * @param w (u8)
 * @return (bool)
 */
static bool wordish(u8 w) { return letter(w) || w == WB_Numeric || w == WB_Katakana; }

/**
 * Tell whether a word break class may stand between two letters.
 * @param w (u8)
 * @return (bool)
 */
static bool mid_letter(u8 w) {
    return w == WB_MidLetter || w == WB_MidNumLet || w == WB_Single_Quote;
}

/**
 * Tell whether a word break class may stand between two digits.
 * @param w (u8)
 * @return (bool)
 */
static bool mid_num(u8 w) { return w == WB_MidNum || w == WB_MidNumLet || w == WB_Single_Quote; }

/**
 * WB class of the first character from i on that WB4 does not skip.
 * @param s (Str)
 * @param i (size_t)
 * @return (u8)
 */
static u8 class_ahead(Str s, size_t i) {
    while (i < s.n) {
        const UcChar* c = uc_char(decode(s, &i));
        if (!ignorable(c))
            return c->wb;
    }
    return WB_Other;
}

/**
 * Return the end of the word segment that starts at from (UAX #29).
 * @param s (Str)
 * @param from (size_t)
 * @return (size_t)
 */
size_t uc_next_word(Str s, size_t from) {
    if (from >= s.n)
        return s.n;
    size_t i          = from;
    const UcChar* raw = uc_char(decode(s, &i));
    u8 before = WB_Other, prev = raw->wb;
    bool ri_odd = prev == WB_Regional_Indicator;
    while (i < s.n) {
        size_t at       = i;
        const UcChar* c = uc_char(decode(s, &i));
        u8 w            = c->wb;
        if (raw->wb == WB_CR && w == WB_LF) {
            raw  = c;
            prev = w;
            continue;
        }
        if (newline(raw->wb) || newline(w))
            return at;
        bool join = (raw->wb == WB_ZWJ && (c->flags & UCF_PICTOGRAPHIC)) ||
                    (raw->wb == WB_WSegSpace && w == WB_WSegSpace);
        raw = c;
        if (ignorable(c))
            continue;
        join = join || (letter(prev) && (letter(w) || w == WB_Numeric)) ||
               (prev == WB_Numeric && (letter(w) || w == WB_Numeric)) ||
               (letter(prev) && mid_letter(w) && letter(class_ahead(s, i))) ||
               (letter(before) && mid_letter(prev) && letter(w)) ||
               (prev == WB_Hebrew_Letter &&
                (w == WB_Single_Quote ||
                 (w == WB_Double_Quote && class_ahead(s, i) == WB_Hebrew_Letter))) ||
               (before == WB_Hebrew_Letter && prev == WB_Double_Quote && w == WB_Hebrew_Letter) ||
               (before == WB_Numeric && mid_num(prev) && w == WB_Numeric) ||
               (prev == WB_Numeric && mid_num(w) && class_ahead(s, i) == WB_Numeric) ||
               (prev == WB_Katakana && w == WB_Katakana) ||
               ((wordish(prev) || prev == WB_ExtendNumLet) && w == WB_ExtendNumLet) ||
               (prev == WB_ExtendNumLet && wordish(w)) || (ri_odd && w == WB_Regional_Indicator);
        if (!join)
            return at;
        ri_odd = w == WB_Regional_Indicator && !ri_odd;
        before = prev;
        prev   = w;
    }
    return s.n;
}
