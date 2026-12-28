#include "regexp.h"
#include "../test.h"
#include "unicode.h"
#include "../../src/regexp/internal.h"

/**
 * Return the RE_* bits of flag letters.
 * @param f (const char*)
 * @return (int)
 */
static int parse_flags(const char* f) {
    static const char names[] = "gimsuydv";
    static const int bits[]   = {RE_GLOBAL,  RE_ICASE,  RE_MULTILINE, RE_DOTALL,
                                 RE_UNICODE, RE_STICKY, RE_INDICES,   RE_SETS};
    int r                     = 0;
    for (; *f; f++) {
        const char* p = strchr(names, *f);
        if (p)
            r |= bits[p - names];
    }
    return r;
}

/**
 * Runs one case with exact-size buffers, so that ASan sees any overread.
 * @param pat (const u16*)
 * @param np (size_t)
 * @param flags (int)
 * @param in (const u16*)
 * @param n (size_t)
 * @param start (size_t)
 * @param out (Buf*)
 * @return (void)
 */
static void run_case(const u16* pat, size_t np, int flags, const u16* in, size_t n, size_t start,
                     Buf* out) {
    const char* err;
    u16 *p = xmalloc(np * 2 + !np), *s = xmalloc(n * 2 + !n);
    if (np)
        memcpy(p, pat, np * 2);
    if (n)
        memcpy(s, in, n * 2);
    Regexp* re = re_compile(p, np, flags, &err);
    free(p);
    if (!re) {
        buf_printf(out, "E %s", err);
        free(s);
        return;
    }
    CHECK(err == NULL);
    u8* s8      = xmalloc(n + !n);
    bool narrow = true;
    for (size_t i = 0; i < n; i++) {
        s8[i] = (u8)s[i];
        narrow &= s[i] < 256;
    }
    size_t begin = out->n;
    for (int width = 2; width >= (narrow ? 1 : 2); width--) {
        Buf r     = {0};
        int ng    = re_ngroups(re);
        i32* caps = xreallocarray(NULL, 2 * (size_t)ng, sizeof *caps);
        int res = re_exec(re, width == 1 ? (void*)s8 : (void*)s, width, n, start, caps, NULL, NULL);
        buf_puts(&r, res == 0 ? S("N") : res < 0 ? S("STOP") : S("M"));
        for (int i = 0; i < 2 * ng && res == 1; i++)
            buf_printf(&r, " %d", caps[i]);
        if (width == 2)
            buf_puts(out, buf_str(&r));
        else
            CHECK_STR(buf_str(&r), str_n(out->p + begin, out->n - begin));
        buf_free(&r);
        free(caps);
    }
    free(s8);
    free(s);
    re_free(re);
}

/**
 * Read UTF-16 units of four hexadecimal digits each; "-" stands for no units.
 * @param h (const char*)
 * @param out (u16*)
 * @return (size_t)
 */
static size_t unhex(const char* h, u16* out) {
    size_t n = *h == '-' ? 0 : strlen(h) / 4;
    for (size_t i = 0; i < n; i++) {
        u32 v = 0;
        for (int k = 0; k < 4; k++)
            v = v * 16 + (u32)ch_hex(h[4 * i + (size_t)k]);
        out[i] = (u16)v;
    }
    return n;
}

static const char* const recorded[] = {
#include "cases.h"
};

/**
 * Check the recorded matches of cases.h.
 * @return (void)
 */
static void test_recorded(void) {
    u16 pat[128], in[128];
    for (size_t i = 0; i < ARRAY_LEN(recorded); i++) {
        char *line = str_dupz(str_c(recorded[i])), *rest = line;
        char *flags = strsep(&rest, " "), *start = strsep(&rest, " "), *hp = strsep(&rest, " "),
             *hs  = strsep(&rest, " ");
        size_t np = unhex(hp, pat), n = unhex(hs, in);
        Buf got = {0};
        run_case(pat, np, parse_flags(flags), in, n, strtoul(start, NULL, 10), &got);
        if (str_eq(buf_str(&got), str_c(rest)))
            t_pass_++;
        else {
            t_fail_++;
            Buf p = {0}, s = {0};
            utf16_to_utf8(pat, np, &p);
            utf16_to_utf8(in, n, &s);
            fprintf(
                stderr,
                "FAIL cases.h %zu: /" STR_FMT "/%s on \"" STR_FMT "\": got " STR_FMT " want %s\n",
                i, STR_ARG(buf_str(&p)), flags, STR_ARG(buf_str(&s)), STR_ARG(buf_str(&got)), rest);
            buf_free(&p);
            buf_free(&s);
        }
        buf_free(&got);
        free(line);
    }
}

static const struct {
    const char *pat, *flags, *in, *result;
} cases[] = {
    {"a[a-z]{2,4}", "", "abcdefghi", "abcde"},
    {"a[a-z]{2,4}?", "", "abcdefghi", "abc"},
    {"(aa|aabaac|ba|b|c)*", "", "aabaac", "aaba,ba"},
    {"(z)((a+)?(b+)?(c))*", "", "zaacbbbcac", "zaacbbbcac,z,ac,a,~,c"},
    {"(?=(a+))", "", "baaabac", ",aaa"},
    {"(?=(a+))a*b\\1", "", "baaabac", "aba,a"},
    {"(.*?)a(?!(a+)b\\2c)\\2(.*)", "", "baaabaac", "baaabaac,ba,~,abaac"},
    {"((a)|(ab))((c)|(bc))", "", "abc", "abc,a,a,~,bc,~,bc"},
    {"(a*)*", "", "b", ",~"},
    {"(a*)?", "", "b", ",~"},
    {"(?:a*?)*b", "", "aab", "aab"},
    {"(?:a?){3}b", "", "ab", "ab"},
    {"(?:|(a)){2}b", "", "ab", "ab,a"},
    {"(\\2a)(\\1)", "", "aa", "aa,a,a"},
    {"(a\\1)", "", "aa", "a,a"},
    {"(?:(a)|b)*", "", "ab", "ab,~"},
    {"(?:(a)|(b)|(c)){3}", "", "abc", "abc,~,~,c"},
    {"(?:a{0}b){2}", "", "bb", "bb"},
    {"(x){0}y", "", "y", "y,~"},
    {"(?:){4294967296}a", "", "a", "a"},
    {"a{0,4294967296}", "", "aaa", "aaa"},
    {"a{4294967296}", "", "aaa", "null"},
    {"a{4294967297,4294967296}", "", "", "!numbers out of order in {} quantifier"},
    {"(?<=(\\d+)(\\d+))$", "", "1053", ",1,053"},
    {"(?<=\\1(\\w))d", "i", "abcCd", "d,C"},
    {"(?<=(\\w)+)def", "", "abcdef", "def,a"},
    {"(?<=(\\w){3})def", "", "abcdef", "def,a"},
    {"(?<=^\\w+)def", "", "abcdef", "def"},
    {"(?<!abc)\\w\\w\\w", "", "abcdef", "abc"},
    {"(?<!(^|[ab]))\\w{2}", "", "abcdef", "de,~"},
    {"(?<=a(?=([^a]{2})d)\\w{3})\\w\\1", "", "abcdbc", "null"},
    {"(?<=ab(?:c){2}d*?)e", "", "abcce", "e"},
    {"(?<=\xF0\x9F\x98\x80)x", "u", "\xF0\x9F\x98\x80x", "x"},
    {"(?<=[^a].)x", "u",
     "a\xF0\x9F\x98\x80"
     "bx",
     "x"},
    {"(?<y>\\d{4})-(?<m>\\d\\d)", "", "2024-05", "2024-05,2024,05"},
    {"(?:(?<d>a)|(?<d>b))\\k<d>", "", "abb", "bb,~,b"},
    {"(?:(?:(?<x>a)|(?<x>b))\\k<x>){2}", "", "aabb", "aabb,~,b"},
    {"(?<a>.)(?<a>.)", "", "", "!Duplicate capture group name"},
    {"(?<a>)|(?:(?<a>)|(?<b>))(?<b>)", "", "", "!Duplicate capture group name"},
    {"\\k<a>(?<a>x)", "", "x", "x,x"},
    {"\\k<a>", "", "k<a>", "k<a>"},
    {"(?<\\u{1d4d0}>.)", "", "x", "x,x"},
    {"(?<\xF0\x9D\x93\x90>.)\\k<\\ud835\\udcd0>", "", "xx", "xx,x"},
    {"a(?i:b)c", "", "aBc", "aBc"},
    {"a(?i:b)c", "", "aBC", "null"},
    {"(?-i:a)b", "i", "aB", "aB"},
    {"(?-i:a)b", "i", "Ab", "null"},
    {"(?s:.)(?-s:.)", "s", "\nx", "\nx"},
    {"(?m:^)b$", "", "a\nb", "b"},
    {"(?i:(?-i:a)b)", "", "aB", "aB"},
    {"(a)(?i:\\1)", "", "aA", "aA,a"},
    {"(?i:\\b)", "u", "\xC5\xBF", ""},
    {"\xC5\xBF", "i", "s", "null"},
    {"\xC5\xBF", "iu", "S", "S"},
    {"[^x]", "iu", "X", "null"},
    {"\\w", "iu", "\xE2\x84\xAA", "\xE2\x84\xAA"},
    {"\\W", "iu", "\xE2\x84\xAA", "null"},
    {"[\\W]", "iu", "s", "null"},
    {"\xE1\xBA\x9E", "i", "\xC3\x9F", "null"},
    {"\xE1\xBA\x9E", "iu", "\xC3\x9F", "\xC3\x9F"},
    {"\xCE\xA3", "i", "\xCF\x82", "\xCF\x82"},
    {"(\xCE\xA3)\\1", "i", "\xCF\x83\xCF\x82", "\xCF\x83\xCF\x82,\xCF\x83"},
    {"\xE1\xBE\x80", "i", "\xE1\xBE\x88", "null"},
    {"\xE1\xBE\x80", "iu", "\xE1\xBE\x88", "\xE1\xBE\x88"},
    {"\\u{10400}", "iu", "\xF0\x90\x90\xA8", "\xF0\x90\x90\xA8"},
    {"[Z-a]", "i", "z", "z"},
    {"\\P{Lu}", "iu", "A", "A"},
    {"\\P{Lu}", "iv", "A", "null"},
    {"[^\\P{Lu}]", "iu", "A", "null"},
    {"^.$", "", "\xF0\x9F\x98\x80", "null"},
    {"^.$", "u", "\xF0\x9F\x98\x80", "\xF0\x9F\x98\x80"},
    {"\\ud83d", "u", "\xF0\x9F\x98\x80", "null"},
    {"\\ud83d", "", "\xF0\x9F\x98\x80", "\xED\xA0\xBD"},
    {"^[^x]$", "u", "\xF0\x9F\x98\x80", "\xF0\x9F\x98\x80"},
    {"\\ud83d\\ude00", "u", "\xF0\x9F\x98\x80", "\xF0\x9F\x98\x80"},
    {"\\ud83d(?:\\ude00)", "u", "\xF0\x9F\x98\x80", "null"},
    {"(\\ud83d)\\1", "u",
     "\xED\xA0\xBD"
     "\xF0\x9F\x98\x80",
     "null"},
    {"\\B", "u", "b\xF0\x9F\x98\x80,", ""},
    {"[^\\p{ASCII}]", "iv", "\xC5\xBF", "null"},
    {"\\P{ASCII}", "iv", "\xC5\xBF", "null"},
    {"\\p{ASCII}", "iv", "\xC5\xBF", "\xC5\xBF"},
    {"[\\q{a}]", "iv", "A", "A"},
    {"[\\q{K|ab}]", "iv", "K", "K"},
    {"[\\w--[a-f]]+", "v", "abcxyz", "xyz"},
    {"[\\p{L}&&\\p{ASCII}]+", "v", "\xC3\xA9xyz", "xyz"},
    {"[\\q{ab|a|abc|}]", "v", "abcd", "abc"},
    {"[\\q{ab|a|abc|}]d", "v", "abd", "abd"},
    {"[\\q{ab|abc}--\\q{abc}]", "v", "abc", "ab"},
    {"[\\q{ab|abc}&&\\q{abc|x}]", "v", "xabc", "abc"},
    {"^[^\\d--5]", "v", "5", "5"},
    {"^\\p{RGI_Emoji}$", "v",
     "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7",
     "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7"},
    {"^\\p{Emoji_Keycap_Sequence}", "v", "1\xEF\xB8\x8F\xE2\x83\xA3", "1\xEF\xB8\x8F\xE2\x83\xA3"},
    {"(?<=^[\\q{ab|cab|b}])x", "v", "cabx", "x"},
    {"(?<=([\\q{ab|cab|b}]))x", "v", "cabx", "x,cab"},
    {"\\c", "", "\\c", "\\c"},
    {"[\\c]", "", "c", "c"},
    {"[\\c_]", "", "\x1F", "\x1F"},
    {"\\u{3}", "", "uuu", "uuu"},
    {"\\101\\18\\8", "",
     "A\x01"
     "88",
     "A\x01"
     "88"},
    {"\\2(a)", "",
     "\x02"
     "a",
     "\x02"
     "a,a"},
    {"[\\d-z]+", "", "-1z", "-1z"},
    {"x{,1}", "", "x{,1}", "x{,1}"},
    {"]{}", "", "]{}", "]{}"},
    {"(?=a)*b", "", "b", "b"},
    {"(?=a){2}a", "", "a", "a"},
    {"[a-z]+b", "", "abcbd", "abcb"},
    {"[a-z]*?bd", "", "abcbd", "abcbd"},
    {"\\w+\\s", "", "ab abc", "ab "},
    {"x*?$", "", "xxy", ""},
    {"[^]{2,3}?c", "", "abbbc", "bbbc"},
    {"(?:ab|a)b?c", "", "abc", "abc"},
    {"(?:ab)*a", "", "ababa", "ababa"},
    {"(?:a|ab)(?:c|bcd)(?:d*)", "", "abcd", "abcd"},
};

/**
 * Check the groups or the error message of each case in the table.
 * @return (void)
 */
static void test_table(void) {
    for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
        u16 pat[256], in[256];
        size_t np = utf8_to_utf16(str_c(cases[i].pat), pat),
               n  = utf8_to_utf16(str_c(cases[i].in), in);
        const char* err;
        Buf got    = {0};
        Regexp* re = re_compile(pat, np, parse_flags(cases[i].flags), &err);
        if (!re)
            buf_printf(&got, "!%s", err);
        else {
            i32 caps[32];
            CHECK(re_ngroups(re) <= 16);
            int r = re_exec(re, in, 2, n, 0, caps, NULL, NULL);
            if (r != 1)
                buf_puts(&got, r ? S("stop") : S("null"));
            else
                for (int g = 0; g < re_ngroups(re); g++) {
                    if (g)
                        buf_putc(&got, ',');
                    if (caps[2 * g] < 0)
                        buf_putc(&got, '~');
                    else
                        utf16_to_utf8(in + caps[2 * g], (size_t)(caps[2 * g + 1] - caps[2 * g]),
                                      &got);
                }
        }
        if (!str_eq(buf_str(&got), str_c(cases[i].result)))
            fprintf(stderr, "in /%s/%s:\n", cases[i].pat, cases[i].flags);
        CHECK_STR(buf_str(&got), str_c(cases[i].result));
        buf_free(&got);
        re_free(re);
    }
}

/**
 * Compile a UTF-8 pattern; NULL with *err set when it is invalid.
 * @param pat (const char*)
 * @param flags (int)
 * @param err (const char**)
 * @return (Regexp*)
 */
static Regexp* compile(const char* pat, int flags, const char** err) {
    u16* p     = xreallocarray(NULL, strlen(pat) + 1, 2);
    size_t n   = utf8_to_utf16(str_c(pat), p);
    Regexp* re = re_compile(p, n, flags, err);
    free(p);
    return re;
}

/**
 * Check group names, sticky matching, an index inside a surrogate pair, and bad flags.
 * @return (void)
 */
static void test_api(void) {
    const char* err;
    size_t n;
    Regexp* re = compile("(a)(?<n\\u0061me>b)|(?<\\u{1d4d0}>c)", 0, &err);
    CHECK(re && re_ngroups(re) == 4);
    CHECK(!re_group_name(re, 0, &n) && n == 0);
    CHECK(!re_group_name(re, 1, &n));
    CHECK(!re_group_name(re, 4, &n) && !re_group_name(re, -1, &n));
    const u16* name = re_group_name(re, 2, &n);
    CHECK(n == 4 && !memcmp(name, u"name", 8));
    name = re_group_name(re, 3, &n);
    CHECK(n == 2 && name[0] == 0xD835 && name[1] == 0xDCD0);
    re_free(re);

    i32 caps[4];
    re = compile("b", RE_STICKY, &err);
    CHECK(re_exec(re, "abc", 1, 3, 0, caps, NULL, NULL) == 0 && caps[0] == -1);
    CHECK(re_exec(re, "abc", 1, 3, 1, caps, NULL, NULL) == 1 && caps[0] == 1 && caps[1] == 2);
    CHECK(re_exec(re, "abc", 1, 3, 4, caps, NULL, NULL) == 0);
    re_free(re);

    static const u16 pair[] = {0xD83D, 0xDE00, 'x'};
    re                      = compile(".", RE_UNICODE | RE_STICKY, &err);
    CHECK(re_exec(re, pair, 2, 3, 1, caps, NULL, NULL) == 1 && caps[0] == 0 && caps[1] == 2);
    re_free(re);
    CHECK(!compile("a", RE_UNICODE | RE_SETS, &err) && err);
    re_free(NULL);
}

typedef struct Poll {
    Regexp* re;
    int calls, stop_at;
} Poll;

/**
 * Interrupt a match after stop_at polls, matching with the same Regexp in the first.
 * @param ud (void*)
 * @return (bool)
 */
static bool poll(void* ud) {
    Poll* p = ud;

    i32 caps[4] = {0};
    if (p->calls == 0)
        CHECK(re_exec(p->re, "aa", 1, 2, 0, caps, NULL, NULL) == 1 && caps[1] == 2 && caps[2] == 0);
    return ++p->calls >= p->stop_at;
}

/**
 * Check interruption, linear time on long input, and the limit on nesting.
 * @return (void)
 */
static void test_limits(void) {
    const char* err;
    i32 caps[4];
    Buf in = {0};
    for (int i = 0; i < 60; i++)
        buf_putc(&in, 'a');
    buf_putc(&in, '!');
    Poll p = {.stop_at = 3, .re = compile("^(a+)+$", 0, &err)};
    CHECK(re_exec(p.re, in.p, 1, in.n, 0, caps, poll, &p) == -1);
    CHECK(p.calls == 3);
    CHECK(re_exec(p.re, "aaa", 1, 3, 0, caps, NULL, NULL) == 1);
    re_free(p.re);

    in.n = 0;
    for (int i = 0; i < 200000; i++)
        buf_puts(&in, S("abc"));
    static const char* const linear[] = {"(?:a|b|c)*$",       "(?:a|bc)*$", "(?:ab|c)*d",
                                         "(?:(?=(a))a|bc)*$", "^(?:abc)*x", "[^]*c$"};
    for (size_t i = 0; i < ARRAY_LEN(linear); i++) {
        Regexp* re = compile(linear[i], 0, &err);
        int r      = re_exec(re, in.p, 1, in.n, i == 2 ? in.n - 100 : 0, caps, NULL, NULL);
        CHECK(r == (i != 2 && i != 4));
        re_free(re);
    }
    Regexp* re = compile("(?:(?:a?){2147483647}){2147483647}", 0, &err);
    CHECK(re_exec(re, "aa", 1, 2, 0, caps, NULL, NULL) == 1 && caps[1] == 2);
    re_free(re);

    static const struct {
        const char *open, *close;
        int n, flags;
        bool ok;
    } nest[] = {
        {"(?:b|c(", ")*)*", 499, 0, true}, {"(?=b|(?:", ")*c)", 499, 0, true},
        {"[", "]", 999, RE_SETS, true},    {"(", ")", 5000, 0, false},
        {"[", "]", 5000, RE_SETS, false},  {"(", "", 1000000, 0, false},
    };

    for (size_t i = 0; i < ARRAY_LEN(nest); i++) {
        Buf b = {0};
        for (int k = 0; k < nest[i].n; k++)
            buf_puts(&b, str_c(nest[i].open));
        buf_putc(&b, 'a');
        for (int k = 0; k < nest[i].n; k++)
            buf_puts(&b, str_c(nest[i].close));
        buf_putc(&b, 0);
        re = compile(b.p, nest[i].flags, &err);
        CHECK(!!re == nest[i].ok);
        if (!re)
            CHECK_STR(str_c(err), S("Regular expression too large"));
        re_free(re);
        buf_free(&b);
    }
    in.n = 0;
    for (int i = 0; i < 32768; i++)
        buf_puts(&in, S("()"));
    buf_putc(&in, 0);
    CHECK(!compile(in.p, 0, &err));
    CHECK_STR(str_c(err), S("Too many captures"));
    in.p[2 * 32767] = 0;
    re              = compile(in.p, 0, &err);
    CHECK(re && re_ngroups(re) == 32768);
    re_free(re);
    buf_free(&in);
}

/**
 * Canonicalize without u is defined by toUppercase(); the shortcut in re_canon must agree with the
 * full conversion.
 * @return (void)
 */
static void test_canon(void) {
    int bad = 0;
    for (u32 c = 0; c < 0x10000; c++) {
        u16 u = (u16)c;
        size_t n;
        u16* up  = uc_convert_case(&u, 1, UC_UPPER, S(""), &n);
        u32 want = n != 1 || (c >= 128 && up[0] < 128) ? c : up[0];
        free(up);
        bad += re_canon(c, false) != want;
        bad += re_canon(re_canon(c, false), false) != re_canon(c, false);
        bad += re_canon(re_canon(c, true), true) != re_canon(c, true);
    }
    CHECK(bad == 0);
}

static u32 seed = 12345;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}

/**
 * Random mixtures of pattern pieces: nothing may crash, and both input widths must agree (checked
 * by run_case).
 * @return (void)
 */
static void fuzz(void) {
    static const char* const bits[] = {"a",
                                       "b",
                                       "K",
                                       "\xC5\xBF",
                                       "\xF0\x9F\x98\x80",
                                       "\\ud83d",
                                       "(",
                                       "(",
                                       "(",
                                       ")",
                                       ")",
                                       ")",
                                       "|",
                                       "[",
                                       "]",
                                       "[^",
                                       "-",
                                       "&&",
                                       "--",
                                       "*",
                                       "+",
                                       "?",
                                       "{2}",
                                       "{1,3}",
                                       "{0,}",
                                       "{2147483647}",
                                       "{",
                                       "}",
                                       ",",
                                       "(?:",
                                       "(?=",
                                       "(?!",
                                       "(?<=",
                                       "(?<!",
                                       "(?<n>",
                                       "\\k<n>",
                                       "(?i:",
                                       "(?-i:",
                                       "(?s-m:",
                                       "\\1",
                                       "\\2",
                                       "\\b",
                                       "\\B",
                                       "\\w",
                                       "\\W",
                                       "\\d",
                                       "\\s",
                                       "\\S",
                                       ".",
                                       "^",
                                       "$",
                                       "\\p{L}",
                                       "\\P{Lu}",
                                       "\\p{RGI_Emoji}",
                                       "\\q{ab|a|}",
                                       "\\q{",
                                       "\\u{",
                                       "\\u0061",
                                       "\\x4",
                                       "\\c",
                                       "\\",
                                       "(?",
                                       "<",
                                       ">",
                                       "=",
                                       "!",
                                       "1",
                                       "\xC3\xA9",
                                       "\n"};
    static const char* const text[] = {"a",
                                       "b",
                                       "k",
                                       "K",
                                       "ab",
                                       "1",
                                       " ",
                                       "\n",
                                       "\xC3\xA9",
                                       "\xC5\xBF",
                                       "\xF0\x9F\x98\x80",
                                       "\xED\xA0\xBD",
                                       "\xED\xB8\x80"};
    f64 end                         = now_ms() + 1500;
    int ran = 0, compiled = 0;
    while (now_ms() < end) {
        Buf p = {0}, s = {0}, out = {0};
        for (u32 i = rnd(14) + 1; i--;)
            buf_puts(&p, str_c(bits[rnd(ARRAY_LEN(bits))]));
        int open = 0;
        for (size_t i = 0; i < p.n; i++)
            open += p.p[i] == '(' ? 1 : p.p[i] == ')' ? -1 : 0;
        if (rnd(4))
            while (open-- > 0)
                buf_putc(&p, ')');
        u32 wide = rnd(2);
        for (u32 i = rnd(10); i--;)
            buf_puts(&s, str_c(text[rnd(wide ? ARRAY_LEN(text) : 9)]));
        u16 up[1024], us[256];
        size_t np = utf8_to_utf16(buf_str(&p), up), n = utf8_to_utf16(buf_str(&s), us);
        int flags = (int)rnd(2) * RE_ICASE | (int)rnd(2) * RE_MULTILINE | (int)rnd(2) * RE_DOTALL |
                    (rnd(4) ? 0 : RE_STICKY);
        u32 mode  = rnd(3);
        flags |= mode == 1 ? RE_UNICODE : mode == 2 ? RE_SETS : 0;
        run_case(up, np, flags, us, n, rnd((u32)n + 2), &out);
        compiled += out.p[0] != 'E';
        ran++;
        buf_free(&p);
        buf_free(&s);
        buf_free(&out);
    }
    CHECK(compiled > ran / 50);
}

/**
 * Compare a search with one that starts the matcher at every place, for text of many lengths.
 * @param pat (const char*)
 * @param flags (int)
 * @param wide (bool) the text has characters above Latin-1
 * @return (void)
 */
static void check_search(const char* pat, int flags, bool wide) {
    static const u16 bank[] = {'0', '1', '2', '3', '4',  '5',  '6',   '7',    '8',    '9',
                               '-', '-', ' ', '@', '.',  ';',  '"',   '\'',   'a',    'A',
                               'b', 'Z', 'z', '_', 0xE9, 0xFF, 0x100, 0x4E2D, 0xD83D, 0xDE00};
    const char* err;
    Regexp *re = compile(pat, flags, &err), *plain = compile(pat, flags, &err);
    CHECK(re && plain);
    plain->nheads = plain->nprefix = 0;
    plain->run                     = NULL;
    plain->has_first               = false;
    for (u32 n = 0; n < 90; n++) {
        u16* s = xmalloc(n * 2 + !n);
        u8* s8 = xmalloc(n + !n);
        u32 of = 1 + rnd(ARRAY_LEN(bank)), few = wide ? of : MIN(of, 26);
        for (u32 i = 0; i < n; i++)
            s[i] = bank[rnd(4) ? rnd(few) : few - 1];
        for (u32 i = 0; i < n; i++)
            s8[i] = (u8)s[i];
        for (u32 start = 0; start <= n; start += 1 + rnd(9)) {
            i32 a[8], b[8];
            int found = re_exec(re, s, 2, n, start, a, NULL, NULL);
            CHECK(found == re_exec(plain, s, 2, n, start, b, NULL, NULL));
            CHECK(!memcmp(a, b, 2 * re->ncaps * sizeof *a));
            if (wide)
                continue;
            CHECK(found == re_exec(re, s8, 1, n, start, b, NULL, NULL));
            CHECK(!memcmp(a, b, 2 * re->ncaps * sizeof *a));
        }
        free(s);
        free(s8);
    }
    re_free(re);
    re_free(plain);
}

/**
 * Check that what the search passes over could not have matched, and runs of a set against the same
 * set taken one by one.
 * @return (void)
 */
static void test_search(void) {
    static const char* const patterns[] = {
        "(\\d{4})-(\\d\\d)",
        "[\\w.]+@[\\w.]+\\b",
        "([0-9]+)-",
        "\\w+(?=;)",
        "[^\"]\"([^\"]*)\"",
        "[a-z]b\\d*",
        "\\b\\w\\w-",
        "[^0-9]{3}\\d",
        "(?:\\d-){2}",
        "(\\w+)\\1",
        "\\w{2,}?-",
        "[\\u0100-\\uffff]\\d",
        "[^\\u4e2d]+\\u4e2d",
        "\\s*;",
        "[A-Z\\xff]+[a-z]",
        "(?<=-)\\d+$",
        "[^a]+",
        "[\\d\\u4e2d]+a",
        "\\d\\d|--",
        "[@-Z]..",
    };
    for (size_t i = 0; i < ARRAY_LEN(patterns); i++)
        for (int k = 0; k < 40; k++)
            check_search(patterns[i], k % 5 == 4 ? RE_ICASE : k % 5 == 3 ? RE_UNICODE : 0, k & 1);
    const char* err;
    Regexp *run   = compile("[^\\d\\u4e2d]*", 0, &err),
           *plain = compile("(?:(?:[^\\d\\u4e2d])|(?!))*", 0, &err);
    for (u32 n = 0; n < 200; n++) {
        u16 s[200];
        i32 a[2], b[2];
        for (u32 i = 0; i < n; i++)
            s[i] = rnd(50) ? u"ab \u00ff\u0101\u4e2e"[rnd(6)] : u"7\u4e2d"[rnd(2)];
        CHECK(re_exec(run, s, 2, n, 0, a, NULL, NULL) == 1 &&
              re_exec(plain, s, 2, n, 0, b, NULL, NULL) == 1 && a[1] == b[1]);
    }
    re_free(run);
    re_free(plain);
}

/**
 * Test regular expressions; an argument seeds the random cases.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc > 1)
        seed = (u32)strtoul(argv[1], NULL, 10) | 1;
    test_table();
    test_recorded();
    test_api();
    test_canon();
    test_limits();
    test_search();
    fuzz();
    TEST_DONE();
}
