#include "../test.h"
#include "unicode.h"

static u64 rng = 88172645463325252ull;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (u32)(rng >> 32) % n;
}

typedef enum { OP_UPPER, OP_LOWER, OP_TITLE, OP_NFC, OP_NFD, OP_NFKC, OP_NFKD } Op;

/**
 * Return a text with its case changed or normalized, as UTF-8 owned by the caller.
 * @param s (Str)
 * @param op (Op)
 * @param lang (Str)
 * @return (Buf)
 */
static Buf convert(Str s, Op op, Str lang) {
    u16* u   = xmalloc(s.n * 2 + 2);
    size_t n = utf8_to_utf16(s, u), m;
    u16* r   = op <= OP_TITLE ? uc_convert_case(u, n, (UcCase)op, lang, &m)
                              : uc_normalize(u, n, (UcNorm)(op - OP_NFC), &m);
    Buf b    = {0};
    utf16_to_utf8(r, m, &b);
    free(u);
    free(r);
    return b;
}

#define CONV(in, op, lang, want)                                                                   \
    do {                                                                                           \
        Buf got = convert(S(in), op, S(lang));                                                     \
        CHECK_STR(buf_str(&got), S(want));                                                         \
        buf_free(&got);                                                                            \
    } while (0)

/**
 * Tell whether a code point is in a \p{} property, which must exist.
 * @param expr (const char*)
 * @param cp (u32)
 * @return (bool)
 */
static bool in_property(const char* expr, u32 cp) {
    size_t n;
    const u32* r = uc_property_ranges(str_c(expr), &n);
    if (!r) {
        fprintf(stderr, "no property %s\n", expr);
        t_fail_++;
        return false;
    }
    for (size_t i = 0; i < n; i++)
        if (cp >= r[2 * i] && cp <= r[2 * i + 1])
            return true;
    return false;
}

/**
 * Check which code points start or continue an identifier, are space, combining, emoji or wide.
 * @return (void)
 */
static void character_classes(void) {
    CHECK(uc_id_start('a') && uc_id_start(0x4E00) && !uc_id_start('1') && uc_id_continue('1') &&
          uc_id_continue(0x200C) == in_property("ID_Continue", 0x200C));
    CHECK(uc_white_space(0xA0) && uc_white_space(0x3000) && !uc_white_space(0x200B) &&
          uc_is_combining(0x301) && uc_is_combining(0x903) && !uc_is_combining('a'));
    CHECK(uc_is_emoji_presentation(0x1F600) && !uc_is_emoji_presentation(0x2764) &&
          uc_east_asian_wide(0x4E00) && uc_east_asian_wide(0xFF21) && !uc_east_asian_wide(0xFF71));
}

/**
 * Check simple case mappings, folding and mirrored brackets, also beyond Unicode.
 * @return (void)
 */
static void simple_mappings(void) {
    CHECK(uc_simple_fold('A') == 'a' && uc_simple_fold(0x1E9E) == 0xDF &&
          uc_simple_fold(0x130) == 0x130 && uc_simple_fold(0x212A) == 'k' &&
          uc_simple_fold(0x10400) == 0x10428);
    CHECK(uc_simple_upper(0xDF) == 0xDF && uc_simple_upper(0x1C6) == 0x1C4 &&
          uc_simple_lower(0x1C4) == 0x1C6 && uc_simple_upper(0x1E943) == 0x1E921);
    CHECK(uc_mirror('(') == ')' && uc_mirror(0xBB) == 0xAB && uc_mirror('a') == 'a');
    CHECK(!uc_id_start(0xFFFFFFFF) && uc_simple_upper(0xFFFFFFFF) == 0xFFFFFFFF);
}

/**
 * Check scripts, combining classes, joining types and pairwise normalization.
 * @return (void)
 */
static void scripts_and_composition(void) {
    CHECK(uc_script('a') == 0x4C61746E && uc_script(0x3B1) == 0x4772656B &&
          uc_script(' ') == 0x5A797979 && uc_script(0x378) == 0x5A7A7A7A &&
          uc_script(0x110000) == 0x5A7A7A7A);
    CHECK(uc_combining_class(0x301) == 230 && uc_combining_class(0x94D) == 9 &&
          uc_joining_type(0x628) == 'D' && uc_joining_type(0x627) == 'R' &&
          uc_joining_type(0x64E) == 'T');
    u32 d[4];
    CHECK(uc_compose('e', 0x301) == 0xE9 && uc_compose(0x1100, 0x1161) == 0xAC00 &&
          uc_compose(0xAC00, 0x11A8) == 0xAC01 && !uc_compose('a', 'b') &&
          !uc_compose(0x915, 0x93C));
    CHECK(uc_decompose(0x1EA5, d) == 3 && d[0] == 'a' && d[1] == 0x302 && d[2] == 0x301 &&
          uc_decompose('a', d) == 1 && uc_decompose(0xAC01, d) == 3);
}

/**
 * Check property names: which are refused, and which code points the others hold.
 * @return (void)
 */
static void property_names(void) {
    size_t n;
    static const char* const BAD[] = {"",
                                      "=",
                                      "lu",
                                      "Greek",
                                      "Script=greek",
                                      "gc=Any",
                                      "sc=",
                                      "General_Category",
                                      "Lu=Lu",
                                      "Block=ASCII",
                                      "Line_Break",
                                      "Script=Greek ",
                                      "InCB=Linker"};
    for (size_t i = 0; i < ARRAY_LEN(BAD); i++)
        CHECK(!uc_property_ranges(str_c(BAD[i]), &n));
    CHECK(in_property("Lu", 'A') && in_property("General_Category=Uppercase_Letter", 'A') &&
          in_property("L", 0x4E00) && in_property("punct", '!') && in_property("LC", 0x1C5));
    CHECK(in_property("Script=Greek", 0x3B1) && in_property("sc=Grek", 0x3B1) &&
          !in_property("sc=Grek", 0x342) && in_property("scx=Grek", 0x342) &&
          in_property("Any", 0x10FFFF));
    CHECK(in_property("Alpha", 'z') && in_property("Emoji", '#') && in_property("Assigned", 'a') &&
          !in_property("Assigned", 0x378) && in_property("sc=Zzzz", 0x378));
}

/**
 * Check that ranges are sorted, disjoint and maximal, and that gc values partition the code space.
 * @return (void)
 */
static void property_ranges(void) {
    size_t n;
    static const char* const GC[] = {"Cn", "Lu", "Ll", "Lt", "Lm", "Lo", "Mn", "Mc", "Me", "Nd",
                                     "Nl", "No", "Pc", "Pd", "Ps", "Pe", "Pi", "Pf", "Po", "Sm",
                                     "Sc", "Sk", "So", "Zs", "Zl", "Zp", "Cc", "Cf", "Cs", "Co"};
    u32 total                     = 0;
    bool ok                       = true;
    for (size_t g = 0; g < ARRAY_LEN(GC); g++) {
        const u32* r = uc_property_ranges(str_c(GC[g]), &n);
        for (size_t i = 0; i < n; i++) {
            total += r[2 * i + 1] - r[2 * i] + 1;
            ok &= r[2 * i] <= r[2 * i + 1] && (!i || r[2 * i] > r[2 * i - 1] + 1);
        }
    }
    CHECK(ok && total == 0x110000);
}

/**
 * Check the properties of strings: keycaps and the recommended emoji sequences.
 * @return (void)
 */
static void property_strings(void) {
    UcStrings st;
    CHECK(uc_property_strings(S("Emoji_Keycap_Sequence"), &st) && st.npairs == 0 &&
          st.nwords == 48 && st.words[0] == 3 && st.words[1] == '#' && st.words[3] == 0x20E3);
    CHECK(uc_property_strings(S("RGI_Emoji"), &st) && st.npairs > 50 &&
          !uc_property_strings(S("Emoji"), &st));
    size_t seqs = 0;
    for (size_t i = 0; i < st.nwords; i += st.words[i] + 1)
        seqs++;
    CHECK(seqs > 2500);
}

/**
 * Check character properties, simple mappings, composition and property names.
 * @return (void)
 */
static void properties(void) {
    character_classes();
    simple_mappings();
    scripts_and_composition();
    property_names();
    property_ranges();
    property_strings();
}

/**
 * Check case conversion by language, title case and normalization.
 * @return (void)
 */
static void casing(void) {
    CONV("Stra\xC3\x9F"
         "e \xEF\xAC\x81",
         OP_UPPER, "", "STRASSE FI");
    CONV("\xCE\x9F\xCE\x94\xCE\x9F\xCE\xA3 \xCE\xA3", OP_LOWER, "",
         "\xCE\xBF\xCE\xB4\xCE\xBF\xCF\x82 \xCF\x83");
    CONV("\xCE\x91\xCE\xA3.", OP_LOWER, "", "\xCE\xB1\xCF\x82.");
    CONV("\xCE\x91\xCE\xA3.\xCE\x91", OP_LOWER, "", "\xCE\xB1\xCF\x83.\xCE\xB1");
    CONV("I\xC4\xB0i\xC4\xB1", OP_LOWER, "tr", "\xC4\xB1ii\xC4\xB1");
    CONV("I\xC4\xB0", OP_LOWER, "", "ii\xCC\x87");
    CONV("i\xC4\xB1", OP_UPPER, "az-Latn", "\xC4\xB0I");
    CONV("I\xCC\x87", OP_LOWER, "tr", "i");
    CONV("\xC3\x8C J\xCC\x80", OP_LOWER, "lt", "i\xCC\x87\xCC\x80 j\xCC\x87\xCC\x80");
    CONV("i\xCC\x87", OP_UPPER, "lt", "I");
    CONV("i", OP_UPPER, "tra", "I");
    CONV("\xCE\xBC\xCE\xAC\xCF\x8A\xCE\xBF\xCF\x82 \xCE\xAE", OP_UPPER, "el",
         "\xCE\x9C\xCE\x91\xCE\xAA\xCE\x9F\xCE\xA3 \xCE\x89");
    CONV("hello wORLD (foo-bar) don't 3d \xC7\x86 _x", OP_TITLE, "",
         "Hello WORLD (Foo-Bar) Don't 3d \xC7\x85 _X");
    CONV("ijsland ij", OP_TITLE, "nl", "IJsland IJ");
    CONV("ijsland istanbul", OP_TITLE, "tr", "\xC4\xB0jsland \xC4\xB0stanbul");
    CONV("\xEF\xAC\x81ne \xC3\x9F", OP_TITLE, "", "Fine Ss");
    CONV("e\xCC\x81", OP_NFC, "", "\xC3\xA9");
    CONV("\xEF\xAC\x81\xE2\x91\xA0", OP_NFKC, "", "fi1");
    CONV("\xED\xA0\x80"
         "e\xCC\x81",
         OP_NFC, "", "\xED\xA0\x80\xC3\xA9");
    CONV("", OP_NFD, "", "");
}

/**
 * Break lines in random text of words, once in ASCII, which goes by runs, and once with a Greek
 * letter in place of every Latin one, which goes by the rules one character at a time.
 * @return (void)
 */
static void runs_of_words(void) {
    static const u32 between[] = {' ',  ' ',    ' ',  '.', ',',    '-',    '(',   ')',
                                  '"',  '\'',   '/',  '7', 0x201C, 0x201D, 0x301, 0x200D,
                                  '\n', 0x25CC, 0xA0, '$', '%',    0x4E00, 0x5D0, '!'};
    int bad                    = 0;
    for (int round = 0; round < 40000; round++) {
        char latin[320], greek[640];
        u32 at[320][2];
        size_t n = 0, m = 0, chars = 0;
        const u32 words = 2 + rnd(20);
        for (; n < 250 && chars < 250; chars++) {
            const bool letter = rnd(words) != 0;
            const u32 cp      = letter ? 'a' : between[rnd(ARRAY_LEN(between))];
            at[chars][0]      = (u32)n;
            at[chars][1]      = (u32)m;
            n += (size_t)utf8_put(latin + n, letter ? (rnd(2) ? 'A' : 'a') + rnd(26) : cp);
            m += (size_t)utf8_put(greek + m, letter ? 0x3B1 : cp);
            if (rnd(120) == 0)
                break;
        }
        u8 fast[321], slow[641];
        const int flags = (int)rnd(8);
        char* heap      = xmalloc(n);
        memcpy(heap, latin, n);
        uc_line_breaks_css(str_n(heap, n), flags, fast);
        uc_line_breaks_css(str_n(greek, m), flags, slow);
        for (size_t i = 0; i < chars; i++)
            bad += fast[at[i][0]] != slow[at[i][1]];
        bad += fast[n] != slow[m];
        free(heap);
    }
    CHECK(bad == 0);
}

/**
 * Compare line breaks with want: "|" allowed, "!" mandatory, anything else none.
 * @param s (Str)
 * @param flags (int)
 * @param want (const char*)
 * @return (bool)
 */
static bool breaks_are(Str s, int flags, const char* want) {
    u8 out[128];
    uc_line_breaks_css(s, flags, out);
    for (size_t i = 0; i <= s.n; i++)
        if (out[i] != (want[i] == '|'   ? UC_BREAK_ALLOWED
                       : want[i] == '!' ? UC_BREAK_MANDATORY
                                        : UC_BREAK_NO))
            return false;
    return true;
}

/**
 * Check grapheme, word and line boundaries.
 * @return (void)
 */
static void boundaries(void) {
    Str fam = S("a\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7\xF0\x9F\x87\xAB\xF0\x9F\x87\xB7\xF0"
                "\x9F\x87\xAB\xF0\x9F\x87\xB7"
                "e\xCC\x81\r\n");
    static const size_t AT[] = {1, 12, 20, 28, 31, 33};
    size_t p                 = 0;
    for (size_t i = 0; i < ARRAY_LEN(AT); i++)
        CHECK((p = uc_next_grapheme(fam, p)) == AT[i]);
    for (size_t i = ARRAY_LEN(AT); i--;)
        CHECK((p = uc_prev_grapheme(fam, p)) == (i ? AT[i - 1] : 0));
    CHECK(uc_prev_grapheme(fam, 0) == 0 && uc_prev_grapheme(fam, 6) == 1 &&
          uc_next_grapheme(fam, 99) == 33);
    CHECK(uc_next_word(S("can't stop"), 0) == 5 && uc_next_word(S("3.14, x"), 0) == 4 &&
          uc_next_word(S("a.b."), 0) == 3 && uc_next_word(S(""), 0) == 0);
    CHECK(breaks_are(S("ab cd\nx"), 0, "___|__!|") && breaks_are(S("a\r\n"), 0, "___!") &&
          breaks_are(S(""), 0, "_"));
    CHECK(breaks_are(S("ab 1"), UC_LB_BREAK_ALL, "_|_||"));
    CHECK(breaks_are(S("a/b"), 0, "__||") && breaks_are(S("a/b"), UC_LB_WEB, "___|") &&
          breaks_are(S("a?b-c"), UC_LB_WEB, "__|_||"));
    CHECK(breaks_are(S("a-1"), UC_LB_WEB, "__||") && breaks_are(S(" -1"), UC_LB_WEB, "_|_|") &&
          breaks_are(S("f(x){y"), UC_LB_WEB, "____|_|"));
    CHECK(breaks_are(S("\xE4\xB8\xAD\xE6\x96\x87"), 0, "___|__|") &&
          breaks_are(S("\xE4\xB8\xAD\xE6\x96\x87"), UC_LB_KEEP_ALL, "______|"));
    CHECK(breaks_are(S("\xE3\x82\xAD\xE3\x83\xA3"), 0, "______|") &&
          breaks_are(S("\xE3\x82\xAD\xE3\x83\xA3"), UC_LB_LOOSE_KANA, "___|__|"));
}

/**
 * Check bidirectional levels and base levels of paragraphs.
 * @return (void)
 */
static void bidi(void) {
    u8 lv[64];
    CHECK(uc_bidi_levels(S("abc"), -1, lv) == 0 && lv[2] == 0 &&
          uc_bidi_levels(S(""), 1, lv) == 1 && uc_bidi_levels(S(""), -1, lv) == 0);
    Str s = S("a \xD7\x90\xD7\x91 1 b");
    CHECK(uc_bidi_levels(s, -1, lv) == 0 && !memcmp(lv, "\0\0\1\1\1\1\1\2\0\0", 10));
    CHECK(uc_bidi_levels(s, 1, lv) == 1 && !memcmp(lv, "\2\1\1\1\1\1\1\2\1\2", 10));
    CHECK(uc_bidi_levels(S("\xD7\x90!\nb!\r\n\xD7\x90!"), -1, lv) == 1 &&
          !memcmp(lv, "\1\1\1\1\0\0\0\0\1\1\1", 11));
}

/**
 * Run random text through all functions and check the bounds of what they return.
 * @param rounds (int)
 * @return (void)
 */
static void fuzz(int rounds) {
    static const u32 HOT[] = {
        'a',     ' ',     '\r',    '\n',   '(',    ')',    '[',    ']',    '"',    '\'',
        '.',     ',',     '1',     '$',    '%',    '-',    '/',    0x301,  0x323,  0x344,
        0x345,   0x200D,  0x200B,  0xA0,   0xAD,   0x5D0,  0x627,  0x661,  0x202A, 0x202B,
        0x202C,  0x202D,  0x202E,  0x2066, 0x2067, 0x2068, 0x2069, 0x2329, 0x3009, 0x1F1E6,
        0x1F1E7, 0x1F468, 0x1F3FB, 0x915,  0x94D,  0x93C,  0x1100, 0x1161, 0x11A8, 0xAC00,
        0xAC01,  0x3A3,   0x3AE,   0x130,  'I',    'i',    'j',    0xDF,   0xFB01, 0x201C,
        0x201D,  0x4E00,  0x25CC,  0xD800, 0xDC00, 0x2029, 0x1B44, 0xFDFA, 0x600};
    int bad = 0;
    for (int r = 0; r < rounds; r++) {
        char text[256];
        size_t n = 0, len = rnd(40);
        for (size_t i = 0; i < len; i++) {
            u32 k = rnd(20);
            if (k == 0)
                text[n++] = (char)rnd(256);
            else
                n += (size_t)utf8_put(text + n, k < 4 ? rnd(0x110000) : HOT[rnd(ARRAY_LEN(HOT))]);
        }
        char* heap = xmalloc(n ? n : 1);
        memcpy(heap, text, n);
        Str s   = str_n(heap, n);
        u8* out = xmalloc(n + 1);
        uc_line_breaks_css(s, (int)rnd(16), out);
        for (size_t i = 0; i <= n; i++)
            bad += out[i] > 2;
        u8* lv   = xmalloc(n ? n : 1);
        int base = uc_bidi_levels(s, (int)rnd(3) - 1, lv);
        for (size_t i = 0; i < n; i++)
            bad += lv[i] > 126;
        bad += base != 0 && base != 1;
        size_t ends[257], m = 0;
        for (size_t i = 0; i < n;) {
            size_t j = uc_next_grapheme(s, i);
            if (j <= i || j > n) {
                bad++;
                break;
            }
            ends[m++] = i;
            i         = j;
        }
        for (size_t i = n; m;) {
            i = uc_prev_grapheme(s, i);
            bad += i != ends[--m];
        }
        for (size_t i = 0; i < n;) {
            size_t j = uc_next_word(s, i);
            if (j <= i || j > n) {
                bad++;
                break;
            }
            i = j;
        }
        for (Op op = OP_UPPER; op <= OP_NFKD; op++) {
            Buf a = convert(s, op, rnd(2) ? S("") : str_n(&"trltelnl"[rnd(4) * 2], 2));
            if (op >= OP_NFC) {
                Buf b = convert(buf_str(&a), op, S(""));
                bad += !str_eq(buf_str(&a), buf_str(&b));
                buf_free(&b);
            }
            buf_free(&a);
        }
        free(heap);
        free(out);
        free(lv);
    }
    CHECK(bad == 0);
}

/**
 * Inputs meant to trigger quadratic behaviour; all of this must stay well under a second.
 * @return (void)
 */
static void hostile(void) {
    static const char* const UNIT[] = {"(",
                                       "()",
                                       "\xE2\x81\xA8",
                                       "\xE2\x81\xA7",
                                       "\xE2\x81\xA7\xE2\x81\xA9",
                                       "\xE2\x80\xAB",
                                       "\xCC\x81\xCC\xA3",
                                       "\xF0\x9F\x87\xA6",
                                       "\xE2\x80\x8D",
                                       "I\xCC\xA3",
                                       "\xCE\xA3'",
                                       "\xCE\xAE\xCC\x81",
                                       "a:",
                                       "1,\xCC\x81",
                                       "\" ",
                                       "$(",
                                       "\xD7\x90(\"",
                                       "\xEF\xB7\xBA",
                                       "\xE1\xBE\xA0"};
    f64 worst                       = 0;
    for (size_t k = 0; k < ARRAY_LEN(UNIT); k++) {
        Buf b = {0};
        buf_puts(&b, S("\xD7\x90"));
        while (b.n < 200000)
            buf_puts(&b, str_c(UNIT[k]));
        Str s   = buf_str(&b);
        u8* out = xmalloc(s.n + 1);
        f64 t   = cpu_ms();
        uc_line_breaks(s, out);
        uc_bidi_levels(s, -1, out);
        for (size_t i = 0; i < s.n;)
            i = uc_next_grapheme(s, i);
        for (size_t i = 0; i < s.n;)
            i = uc_next_word(s, i);
        uc_prev_grapheme(s, s.n);
        for (Op op = OP_UPPER; op <= OP_NFKD; op++) {
            Buf r = convert(s, op, S("lt"));
            buf_free(&r);
            r = convert(s, op, S("el"));
            buf_free(&r);
        }
        t = cpu_ms() - t;
        if (t > worst)
            worst = t;
        if (t > 1500)
            fprintf(stderr, "unit %zu took %.0f ms\n", k, t);
        free(out);
        buf_free(&b);
    }
    CHECK(worst < 1500);
}

/**
 * Test Unicode data and algorithms; an argument sets the number of random rounds.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    properties();
    casing();
    boundaries();
    runs_of_words();
    bidi();
    fuzz(argc > 1 ? atoi(argv[1]) : 20000);
    hostile();
    TEST_DONE();
}
