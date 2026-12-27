#include "../test.h"
#include "unicode.h"
#include <ctype.h>

static const char* dir;
static int shown;

/**
 * Read a file below UCD_DIR into b, zero-terminated.
 * @param name (const char*)
 * @param b (Buf*)
 * @return (bool)
 */
static bool open_file(const char* name, Buf* b) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    b->n    = 0;
    bool ok = file_read(path, b);
    CHECK(ok);
    buf_putc(b, 0);
    return ok;
}

/**
 * Return the next line, zero-terminated in place, or NULL at the end.
 * @param p (char**)
 * @return (char*)
 */
static char* next_line(char** p) {
    char *line = *p, *nl = strchr(line, '\n');
    if (!*line)
        return NULL;
    if (nl) {
        *nl = 0;
        *p  = nl + 1;
    } else
        *p = line + strlen(line);
    return line;
}

/**
 * Print the result of a test file; it must have cases and no failures.
 * @param name (const char*)
 * @param total (int)
 * @param bad (int)
 * @return (void)
 */
static void report(const char* name, int total, int bad) {
    printf("  %-22s %d/%d\n", name, total - bad, total);
    CHECK(total > 0 && bad == 0);
}

/**
 * "÷ 0020 × 0308 ÷": fills the UTF-8 text and marks break offsets.
 * @param line (char*)
 * @param text (char*)
 * @param brk (u8*)
 * @return (size_t)
 */
static size_t parse_breaks(char* line, char* text, u8* brk) {
    char* hash = strchr(line, '#');
    if (hash)
        *hash = 0;
    size_t n = 0;
    memset(brk, 0, 512);
    for (char* t = strtok(line, " \t\r"); t; t = strtok(NULL, " \t\r")) {
        if (!strcmp(t, "\xC3\xB7"))
            brk[n] = 1;
        else if (strcmp(t, "\xC3\x97"))
            n += (size_t)utf8_put(text + n, (u32)strtoul(t, NULL, 16));
    }
    return n;
}

typedef enum { GRAPHEME, WORD, LINE } Kind;

/**
 * Run a file of break tests; for graphemes also walk backwards.
 * @param name (const char*)
 * @param kind (Kind)
 * @return (void)
 */
static void breaks(const char* name, Kind kind) {
    Buf b = {0};
    if (!open_file(name, &b))
        return;
    char *p = b.p, *line, text[512];
    u8 want[513], got[513];
    int total = 0, bad = 0;
    while ((line = next_line(&p))) {
        char copy[4096];
        snprintf(copy, sizeof copy, "%s", line);
        size_t n = parse_breaks(line, text, want);
        if (!n)
            continue;
        total++;
        Str s = str_n(text, n);
        memset(got, 0, sizeof got);
        bool ok = true;
        if (kind == LINE)
            uc_line_breaks(s, got);
        else {
            got[0] = 1;
            for (size_t i = 0; i < n;) {
                i      = kind == WORD ? uc_next_word(s, i) : uc_next_grapheme(s, i);
                got[i] = 1;
            }
            if (kind == GRAPHEME)
                for (size_t i = n; i;) {
                    size_t q = uc_prev_grapheme(s, i);
                    for (size_t j = q + 1; j < i; j++)
                        ok &= !want[j];
                    ok &= want[q] && q < i;
                    i = q;
                }
        }
        for (size_t i = 0; i <= n; i++)
            ok &= !!got[i] == want[i];
        if (!ok && shown++ < 20)
            fprintf(stderr, "FAIL %s: %s\n", name, copy);
        bad += !ok;
    }
    report(name, total, bad);
    buf_free(&b);
}

/**
 * Return a field of code points as UTF-16; valid for the next seven calls.
 * @param f (char*)
 * @param n (size_t*)
 * @return (u16*)
 */
static u16* field16(char* f, size_t* n) {
    static u16 out[8][256];
    static int slot;
    u16* o = out[slot++ & 7];
    *n     = 0;
    for (char* t = strtok(f, " "); t; t = strtok(NULL, " ")) {
        char u[4];
        *n += utf8_to_utf16(str_n(u, (size_t)utf8_put(u, (u32)strtoul(t, NULL, 16))), o + *n);
    }
    return o;
}

/**
 * Tell whether a text normalizes to want.
 * @param in (const u16*)
 * @param n (size_t)
 * @param f (UcNorm)
 * @param want (const u16*)
 * @param wn (size_t)
 * @return (bool)
 */
static bool norm_is(const u16* in, size_t n, UcNorm f, const u16* want, size_t wn) {
    size_t m;
    u16* r  = uc_normalize(in, n, f, &m);
    bool ok = m == wn && !memcmp(r, want, m * 2);
    free(r);
    return ok;
}

/**
 * Run NormalizationTest.txt, and check that characters it does not list stay the same.
 * @return (void)
 */
static void normalization(void) {
    Buf b = {0};
    if (!open_file("NormalizationTest.txt", &b))
        return;
    static u8 part1[0x110000];
    char *p   = b.p, *line;
    int total = 0, bad = 0, part = -1;
    while ((line = next_line(&p))) {
        if (line[0] == '@') {
            part = line[5] - '0';
            continue;
        }
        if (!isxdigit((unsigned char)line[0]))
            continue;
        char *f[5], *save = line;
        for (int i = 0; i < 5; i++) {
            f[i]    = save;
            save    = strchr(save, ';');
            *save++ = 0;
        }
        if (part == 1)
            part1[strtoul(f[0], NULL, 16)] = 1;
        const u16* c[5];
        size_t n[5];
        for (int i = 0; i < 5; i++)
            c[i] = field16(f[i], &n[i]);
        bool ok = true;
        for (int i = 0; i < 5; i++) {
            ok &= norm_is(c[i], n[i], UC_NFC, c[i < 3 ? 1 : 3], n[i < 3 ? 1 : 3]);
            ok &= norm_is(c[i], n[i], UC_NFD, c[i < 3 ? 2 : 4], n[i < 3 ? 2 : 4]);
            ok &= norm_is(c[i], n[i], UC_NFKC, c[3], n[3]) &&
                  norm_is(c[i], n[i], UC_NFKD, c[4], n[4]);
        }
        total++;
        bad += !ok;
        if (!ok && shown++ < 20)
            fprintf(stderr, "FAIL NormalizationTest: %s\n", f[0]);
    }
    report("NormalizationTest", total, bad);
    total = bad = 0;
    for (u32 cp = 0; cp < 0x110000; cp++)
        if (!part1[cp]) {
            u16 u[2] = {(u16)cp, 0};
            size_t n = 1;
            if (cp > 0xFFFF) {
                u[0] = (u16)(0xD7C0 + (cp >> 10));
                u[1] = (u16)(0xDC00 | (cp & 0x3FF));
                n    = 2;
            }
            total++;
            for (UcNorm f = UC_NFC; f <= UC_NFKD; f++)
                if (!norm_is(u, n, f, u, n)) {
                    bad++;
                    break;
                }
        }
    report("  unlisted characters", total, bad);
    buf_free(&b);
}

/**
 * One representative per Bidi_Class, none of them a bracket.
 * @param c (const char*)
 * @return (u32)
 */
static u32 bidi_sample(const char* c) {
    static const struct {
        const char* name;
        u32 cp;
    } T[] = {{"L", 'a'},      {"R", 0x5D0},    {"AL", 0x627},   {"EN", '1'},     {"ES", '+'},
             {"ET", '$'},     {"AN", 0x661},   {"CS", ','},     {"NSM", 0x300},  {"BN", 0xAD},
             {"B", 0x2029},   {"S", '\t'},     {"WS", ' '},     {"ON", '!'},     {"LRE", 0x202A},
             {"LRO", 0x202D}, {"RLE", 0x202B}, {"RLO", 0x202E}, {"PDF", 0x202C}, {"LRI", 0x2066},
             {"RLI", 0x2067}, {"FSI", 0x2068}, {"PDI", 0x2069}};

    for (size_t i = 0; i < ARRAY_LEN(T); i++)
        if (!strcmp(T[i].name, c))
            return T[i].cp;
    panic("class %s", c);
}

/**
 * Check base level and levels; -1 in want is a character that UAX #9 rule X9 removes.
 * @param cp (const u32*)
 * @param n (int)
 * @param base (int)
 * @param want_base (int)
 * @param want (const int*)
 * @return (bool)
 */
static bool bidi_is(const u32* cp, int n, int base, int want_base, const int* want) {
    char text[1024];
    u8 lv[1024];
    size_t len = 0, at[256];
    for (int i = 0; i < n; i++) {
        at[i] = len;
        len += (size_t)utf8_put(text + len, cp[i]);
    }
    at[n]   = len;
    int b   = uc_bidi_levels(str_n(text, len), base, lv);
    bool ok = want_base < 0 || b == want_base;
    for (int i = 0; i < n; i++)
        for (size_t j = at[i]; j < at[i + 1]; j++)
            ok &= want[i] < 0 ? lv[j] == (i ? lv[at[i] - 1] : b) : lv[j] == want[i];
    return ok;
}

/**
 * Read a list of levels into out, "x" as -1; returns the count.
 * @param s (char*)
 * @param out (int*)
 * @return (int)
 */
static int parse_levels(char* s, int* out) {
    int n = 0;
    for (char* t = strtok(s, " \t"); t; t = strtok(NULL, " \t"))
        out[n++] = *t == 'x' ? -1 : atoi(t);
    return n;
}

/**
 * Run BidiTest.txt and BidiCharacterTest.txt.
 * @return (void)
 */
static void bidi(void) {
    Buf b = {0};
    if (!open_file("BidiTest.txt", &b))
        return;
    char *p   = b.p, *line;
    int total = 0, bad = 0, want[256];
    u32 cp[256];
    while ((line = next_line(&p))) {
        if (!strncmp(line, "@Levels:", 8)) {
            parse_levels(line + 8, want);
            continue;
        }
        if (!*line || *line == '#' || *line == '@')
            continue;
        char copy[256], *semi = strchr(line, ';');
        snprintf(copy, sizeof copy, "%s", line);
        int bits = (int)strtol(semi + 1, NULL, 16), n = 0;
        *semi = 0;
        for (char* t = strtok(line, " "); t; t = strtok(NULL, " "))
            cp[n++] = bidi_sample(t);
        for (int k = 0; k < 3; k++)
            if (bits >> k & 1) {
                bool ok = bidi_is(cp, n, k - 1, k ? k - 1 : -1, want);
                total++;
                bad += !ok;
                if (!ok && shown++ < 20)
                    fprintf(stderr, "FAIL BidiTest: %s; base %d\n", copy, k - 1);
            }
    }
    report("BidiTest", total, bad);
    if (!open_file("BidiCharacterTest.txt", &b))
        return;
    p     = b.p;
    total = bad = 0;
    while ((line = next_line(&p))) {
        if (!*line || *line == '#')
            continue;
        char *f[5], *save = line;
        for (int i = 0; i < 5; i++) {
            f[i] = save;
            save = strchr(save, ';');
            if (save)
                *save++ = 0;
            else
                save = f[i] + strlen(f[i]);
        }
        int n = 0, base = atoi(f[1]);
        for (char* t = strtok(f[0], " "); t; t = strtok(NULL, " "))
            cp[n++] = (u32)strtoul(t, NULL, 16);
        parse_levels(f[3], want);
        total++;
        bad += !bidi_is(cp, n, base == 2 ? -1 : base, atoi(f[2]), want);
    }
    report("BidiCharacterTest", total, bad);
    buf_free(&b);
}

/**
 * Run the Unicode conformance files below UCD_DIR; without it there is nothing to do.
 * @return (int)
 */
int main(void) {
    dir = getenv("UCD_DIR");
    if (!dir) {
        printf("%s: UCD_DIR not set, skipped\n", __FILE__);
        return 0;
    }
    breaks("auxiliary/GraphemeBreakTest.txt", GRAPHEME);
    breaks("auxiliary/WordBreakTest.txt", WORD);
    breaks("auxiliary/LineBreakTest.txt", LINE);
    normalization();
    bidi();
    TEST_DONE();
}
