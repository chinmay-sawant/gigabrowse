#include "hyphen.h"

enum { WORD_BYTES = 256 };

struct UcHyphens {
    const HyphenSource* from;
    u32* slots;
    u32 cap;
    int longest;
};

/**
 * Add a byte to a hash.
 * @param h (u32)
 * @param c (char)
 * @return (u32)
 */
static u32 mix(u32 h, char c) { return (h ^ (u8)c) * 16777619u; }

/**
 * Put the patterns of a language into a table by their letters.
 * @param h (UcHyphens*)
 * @return (void)
 */
static void build(UcHyphens* h) {
    const char* all = h->from->patterns;
    u32 n           = 0;
    for (const char* p = all; *p; p++)
        n += *p == ' ';
    for (h->cap = 64; h->cap < n * 2;)
        h->cap *= 2;
    h->slots = xcalloc(h->cap, sizeof *h->slots);
    for (const char *p = all, *start = all; *p; start = ++p) {
        u32 hash    = 2166136261u;
        int letters = 0;
        for (; *p != ' '; p++)
            if (!ch_digit(*p)) {
                hash = mix(hash, *p);
                letters += ((u8)*p & 0xC0) != 0x80;
            }
        u32 at = hash & (h->cap - 1);
        while (h->slots[at])
            at = (at + 1) & (h->cap - 1);
        h->slots[at] = (u32)(start - all) + 1;
        h->longest   = MAX(h->longest, letters);
    }
}

/**
 * Return the patterns for a language, or NULL when there are none. They are made ready at the first
 * call and kept.
 * @param tag (Str) as in lang="", any case
 * @return (const UcHyphens*)
 */
const UcHyphens* uc_hyphens(Str tag) {
    static UcHyphens ready[32];
    static const char* const british[] = {"en-gb", "en-au", "en-nz", "en-ie", "en-za", "en-in"};
    const ptrdiff_t dash               = str_find_ch(tag, '-');
    Str want                           = dash < 0 ? tag : str_sub(tag, 0, (size_t)dash);
    if (str_ieq(want, S("nb")) || str_ieq(want, S("nn")))
        want = S("no");
    for (size_t i = 0; i < ARRAY_LEN(british); i++)
        if (str_ieq(str_sub(tag, 0, 5), str_c(british[i])))
            want = S("en-gb");
    for (int i = 0; i < nhyphen_sources; i++) {
        if (!str_ieq(want, str_c(hyphen_sources[i].tag)))
            continue;
        UcHyphens* h = &ready[i];
        if (!h->from) {
            h->from = &hyphen_sources[i];
            build(h);
        }
        return h;
    }
    return NULL;
}

/**
 * Tell whether a pattern has these letters.
 * @param pattern (const char*) ends with a space
 * @param letters (Str)
 * @return (bool)
 */
static bool spells(const char* pattern, Str letters) {
    size_t i = 0;
    for (; *pattern != ' '; pattern++)
        if (!ch_digit(*pattern) && (i >= letters.n || letters.p[i++] != *pattern))
            return false;
    return i == letters.n;
}

/**
 * Raise the digits of a word to those of a pattern found in it.
 * @param pattern (const char*)
 * @param digits (u8*) where the pattern starts in the word
 * @return (void)
 */
static void raise_to(const char* pattern, u8* digits) {
    for (; *pattern != ' '; pattern++)
        if (ch_digit(*pattern))
            *digits = MAX(*digits, (u8)(*pattern - '0'));
        else
            digits++;
}

/**
 * Find the places where a hyphen may go in a word.
 * @param h (const UcHyphens*)
 * @param word (Str) letters only
 * @param before (int) the least letters before a hyphen, if more than the language asks for
 * @param after (int) and after it
 * @param at (u8*) out, word.n bytes: 1 where the word may go on in the next line
 * @return (void)
 */
void uc_hyphenate(const UcHyphens* h, Str word, int before, int after, u8* at) {
    char low[WORD_BYTES + 16];
    u8 digits[WORD_BYTES + 16] = {0};
    u16 starts[WORD_BYTES + 3], origin[WORD_BYTES + 3];
    int n    = 0;
    size_t w = 0;
    memset(at, 0, word.n);
    if (word.n > WORD_BYTES / 2)
        return;
    low[w++]    = '.';
    starts[n++] = 0;
    for (const char *p = word.p, *end = p + word.n; p < end;) {
        origin[n]   = (u16)(p - word.p);
        starts[n++] = (u16)w;
        w += (size_t)utf8_put(low + w, uc_simple_lower(utf8_next(&p, end)));
    }
    starts[n++] = (u16)w;
    low[w++]    = '.';
    starts[n]   = (u16)w;
    for (int i = 0; i < n; i++) {
        u32 hash = 2166136261u;
        for (int k = i; k < n && k - i < h->longest; k++) {
            for (u32 b = starts[k]; b < starts[k + 1]; b++)
                hash = mix(hash, low[b]);
            const Str letters = {low + starts[i], (size_t)(starts[k + 1] - starts[i])};
            for (u32 s = hash & (h->cap - 1); h->slots[s]; s = (s + 1) & (h->cap - 1)) {
                const char* pattern = h->from->patterns + h->slots[s] - 1;
                if (spells(pattern, letters)) {
                    raise_to(pattern, digits + starts[i]);
                    break;
                }
            }
        }
    }
    const int letters = n - 2, lo = MAX(before, h->from->before), hi = MAX(after, h->from->after);
    for (int i = lo; i <= letters - hi; i++)
        at[origin[i + 1]] = digits[starts[i + 1]] & 1;
}
