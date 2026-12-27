#include "internal.h"
#include "css_props.h"
#include "num.h"
#include "unicode.h"

enum { LIMIT_WORD = 5, LIMIT_SIDE = 2, LONGEST = 256 };

/**
 * Tell whether a character is part of a word that can be hyphenated.
 * @param cp (u32)
 * @return (bool)
 */
static bool in_word(u32 cp) { return cp == 0xAD || uc_id_start(cp) || uc_is_combining(cp); }

/**
 * Return the end of the word that has byte i in it, or a place behind `far` in a longer one.
 * @param s (Str)
 * @param i (size_t)
 * @param far (size_t)
 * @return (size_t)
 */
static size_t word_end(Str s, size_t i, size_t far) {
    for (const char *p = s.p + i, *end = s.p + s.n; p < end;) {
        const size_t at = (size_t)(p - s.p);
        if (!in_word(utf8_next(&p, end)) || at > far)
            return at;
    }
    return s.n;
}

/**
 * Return the start of the word that goes on at byte i, or a place in it that is so far back that
 * the rest is too long to be divided.
 * @param s (Str)
 * @param i (size_t)
 * @return (size_t)
 */
static size_t word_start(Str s, size_t i) {
    size_t at = i;
    for (size_t k = i; k > 0 && i - at <= LONGEST; k--) {
        if (((u8)s.p[k - 1] & 0xC0) == 0x80)
            continue;
        const char* p = s.p + k - 1;
        if (!in_word(utf8_next(&p, s.p + s.n)))
            return (size_t)(p - s.p);
        at = k - 1;
    }
    return at;
}

/**
 * Read hyphenate-limit-chars: the least letters of a word, before its hyphen and after it.
 * @param cs (const ComputedStyle*)
 * @param limit (int[3]) out
 * @return (void)
 */
static void read_limits(const ComputedStyle* cs, int limit[3]) {
    Str v    = style_text(cs, PROP_hyphenate_limit_chars);
    limit[0] = LIMIT_WORD;
    limit[1] = limit[2] = LIMIT_SIDE;
    size_t used;
    for (int i = 0; i < 3 && v.n; i++) {
        const ptrdiff_t space = str_find_ch(v, ' ');
        const Str part        = space < 0 ? v : str_sub(v, 0, (size_t)space);
        if (ch_digit(part.p[0]))
            limit[i] = (int)MIN(num_parse(part.p, part.n, false, &used), 1e6);
        if (i == 1)
            limit[2] = limit[1];
        v = str_sub(v, space < 0 ? v.n : (size_t)space + 1, v.n);
    }
}

/**
 * Allow breaks with a hyphen inside the words of a piece of text (hyphens: auto).
 * @param s (Str) the text of the whole paragraph
 * @param from (u32) the piece
 * @param to (u32)
 * @param cs (const ComputedStyle*) its style
 * @param brk (u8*) for each byte of s; what is UC_BREAK_NO becomes LY_BREAK_HYPHEN
 * @return (void)
 */
static void divide_words(Str s, u32 from, u32 to, const ComputedStyle* cs, u8* brk) {
    const Str lang     = atom_str(cs->lang);
    const UcHyphens* h = lang.n ? uc_hyphens(lang) : NULL;
    if (!h)
        return;
    const bool skip_names = str_ieq(str_sub(lang, 0, 2), S("en"));
    int limit[3];
    read_limits(cs, limit);
    for (size_t a = word_start(s, from); a < to;) {
        const size_t z = word_end(s, a, MAX((size_t)to, a + LONGEST));
        const Str word = str_sub(s, a, z);
        u8 at[LONGEST];
        const char* p   = word.p;
        const u32 first = word.n ? utf8_next(&p, word.p + word.n) : 0;
        if (word.n && word.n <= LONGEST && utf8_to_utf16_len(word) >= (size_t)limit[0] &&
            !(skip_names && uc_simple_lower(first) != first) && str_find(word, S("\xC2\xAD")) < 0) {
            uc_hyphenate(h, word, limit[1], limit[2], at);
            for (size_t i = 0; i < word.n; i++)
                if (at[i] && a + i > from && a + i <= to && brk[a + i] == UC_BREAK_NO)
                    brk[a + i] = LY_BREAK_HYPHEN;
        }
        p = s.p + z;
        if (z >= s.n)
            break;
        utf8_next(&p, s.p + s.n);
        a = (size_t)(p - s.p);
    }
}

/**
 * Apply `hyphens` to a piece of text whose other breaks are known.
 * @param s (Str) the text of the whole paragraph
 * @param from (u32) the piece
 * @param to (u32)
 * @param cs (const ComputedStyle*) its style
 * @param brk (u8*) for each byte of s
 * @return (void)
 */
void ly_hyphenate(Str s, u32 from, u32 to, const ComputedStyle* cs, u8* brk) {
    if (cs->hyphens == 2)
        divide_words(s, from, to, cs, brk);
    for (u32 k = from + 2; cs->hyphens == 0 && k <= to; k++)
        if ((u8)s.p[k - 1] == 0xAD && (u8)s.p[k - 2] == 0xC2)
            brk[k] = UC_BREAK_NO;
}
