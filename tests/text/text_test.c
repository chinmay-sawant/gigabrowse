#include "../scratch.h"
#include "../test.h"
#include "appinfo.h"
#include "gfx.h"
#include "text.h"
#include <math.h>
#include <sys/stat.h>
#include <unistd.h>
#define NEAR(a, b, e) CHECK(fabsf((float)(a) - (float)(b)) <= (e))
#define LEN(a) (sizeof(a) / sizeof *(a))
#define WPT "third_party/wpt/"

/**
 * Load a font file, owned by the caller; NULL when it cannot be read.
 * @param path (const char*)
 * @return (Font*)
 */
static Font* web(const char* path) {
    Buf b = {0};
    if (!file_read(path, &b)) {
        fprintf(stderr, "cannot read %s\n", path);
        return NULL;
    }
    Font* f = font_load(buf_str(&b), 0);
    buf_free(&b);
    return f;
}

/**
 * Describe a regular font of one family, whose atom goes into fam.
 * @param fam (Atom*)
 * @param name (const char*)
 * @param size (f32)
 * @return (FontDesc)
 */
static FontDesc desc(Atom* fam, const char* name, f32 size) {
    fam[0] = atom(str_c(name));
    return (FontDesc){.families = fam, .nfamilies = 1, .size = size, .weight = 400, .stretch = 100};
}

/**
 * Return the stack of a system font.
 * @param name (const char*)
 * @param size (f32)
 * @param weight (int)
 * @param style (int)
 * @return (FontStack*)
 */
static FontStack* sys(const char* name, f32 size, int weight, int style) {
    Atom fam[1];
    FontDesc d = desc(fam, name, size);
    d.weight = weight, d.style = style;
    return fontstack_get(NULL, &d);
}

/**
 * Tell whether the system has a font.
 * @param name (const char*)
 * @return (bool)
 */
static bool has_font(const char* name) {
    return str_eq(font_family(fontstack_primary(sys(name, 16, 400, 0))), str_c(name));
}

/**
 * Add a font to a set under a name and return the stack that uses it.
 * @param fs (FontSet*)
 * @param f (Font*)
 * @param name (const char*)
 * @param size (f32)
 * @return (FontStack*)
 */
static FontStack* webstack(FontSet* fs, Font* f, const char* name, f32 size) {
    fontset_add(fs, str_c(name), 400, 400, 100, 100, 0, NULL, 0, f);
    Atom fam[1];
    FontDesc d = desc(fam, name, size);
    return fontstack_get(fs, &d);
}

/**
 * Return the total advance width of shaped runs.
 * @param r (const ShapedRun*)
 * @param n (int)
 * @return (f32)
 */
static f32 runs_width(const ShapedRun* r, int n) {
    f32 w = 0;
    for (int i = 0; i < n; i++)
        w += r[i].width;
    return w;
}

/**
 * Return the number of glyphs in shaped runs.
 * @param r (const ShapedRun*)
 * @param n (int)
 * @return (int)
 */
static int runs_glyphs(const ShapedRun* r, int n) {
    int c = 0;
    for (int i = 0; i < n; i++)
        c += r[i].n;
    return c;
}

/**
 * Check exact metrics, widths and spacing with the Ahem font.
 * @return (void)
 */
static void ahem(void) {
    Font* f = web(WPT "fonts/Ahem.ttf");
    CHECK(f != NULL);
    if (!f)
        return;
    CHECK_STR(font_family(f), S("Ahem"));
    FontMetrics m = font_metrics(f, 100);
    CHECK(m.ascent == 80 && m.descent == 20 && m.line_gap == 0);
    CHECK(m.x_height == 80 && m.zero_width == 100);
    m = font_metrics(f, 25);
    CHECK(m.ascent == 20 && m.descent == 5);
    CHECK(font_advance(f, font_glyph(f, 'X'), 50) == 50);
    CHECK(font_glyph(f, 0x0905) == 0);
    FontSet* fs   = fontset_new();
    FontStack* st = webstack(fs, f, "Ahem", 20);
    CHECK(fontstack_primary(st) == f);
    CHECK(text_width(st, S("XXXX"), NULL) == 80);
    CHECK(text_width(st, S("XX XX p\xC3\x89"), NULL) == 160);
    CHECK(text_width(st, S(""), NULL) == 0);
    Arena a = {0};
    int n;
    ShapeOpts o = {.letter_spacing = 3, .word_spacing = 7};
    CHECK(text_width(st, S("XX X"), &o) == 80 + 4 * 3 + 7);
    ShapedRun* r = text_shape(st, S("XX X"), &o, &a, &n);
    CHECK(n == 1 && r[0].n == 4 && r[0].width == 99);
    CHECK(n == 1 && r[0].g[0].adv == 23 && r[0].g[2].adv == 30 && r[0].g[3].cluster == 3);
    CHECK(text_width(st, S("X\x01"), NULL) == 40);
    r = text_shape(st, S("X\x01"), NULL, &a, &n);
    CHECK(runs_glyphs(r, n) == 2 && r[n - 1].g[r[n - 1].n - 1].gid == 0);
    ShapeOpts rtl    = {.rtl = true};
    FontStack* times = sys("Times", 20, 400, 0);
    r                = text_shape(times, S("a(b"), &rtl, &a, &n);
    CHECK(n == 1 && r[0].n == 3 && r[0].g[1].gid == font_glyph(r[0].font, ')') &&
          r[0].g[0].gid == font_glyph(r[0].font, 'b'));
    r = text_shape(times, S("a(b"), NULL, &a, &n);
    CHECK(n == 1 && r[0].n == 3 && r[0].g[1].gid == font_glyph(r[0].font, '('));
    fontset_free(fs);
    font_unref(f);
    arena_free(&a);
}

/**
 * The same glyphs through each container and outline format.
 * @return (void)
 */
static void containers(void) {
    static const char* ok[]  = {"css/WOFF2/support/tabledata-glyf-origlength-001.woff2",
                                "css/WOFF2/support/tabledata-glyf-origlength-002.woff2",
                                "css/WOFF2/support/tabledata-glyf-origlength-003.woff2",
                                "fonts/pass.woff",
                                "fonts/AD.woff",
                                "fonts/math/math-text.woff"};
    static const char* bad[] = {"css/WOFF2/support/directory-mismatched-tables-001.woff2",
                                "css/WOFF2/support/tabledata-bad-origlength-loca-001.woff2",
                                "css/WOFF2/support/tabledata-bad-origlength-loca-002.woff2"};
    char p[300];
    for (size_t i = 0; i < LEN(ok); i++) {
        snprintf(p, sizeof p, WPT "%s", ok[i]);
        Font* f = web(p);
        if (!f)
            fprintf(stderr, "%s\n", p);
        CHECK(f != NULL);
        if (f)
            font_unref(f);
    }
    for (size_t i = 0; i < LEN(bad); i++) {
        snprintf(p, sizeof p, WPT "%s", bad[i]);
        CHECK(web(p) == NULL);
    }
    CHECK(font_load(S(""), 0) == NULL);
    CHECK(font_load(S("wOF2"), 0) == NULL);
    CHECK(font_load(S("not a font at all, sorry"), 0) == NULL);
    Font *a = web(WPT "fonts/CanvasTest.ttf"), *b = web(WPT "fonts/CanvasTest-nospace.ttf");
    CHECK(a && b);
    if (a && b) {
        NEAR(font_metrics(a, 100).ascent, 75, 0);
        NEAR(font_metrics(b, 100).ascent, 170, 0);
    }
    if (a)
        font_unref(a);
    if (b)
        font_unref(b);
}

/**
 * Widths, normal line height, ascent, ex and ch as the reference values have them.
 * @return (void)
 */
static void chrome_numbers(void) {
    static const struct {
        const char* fam;
        f32 size, w0, w1;
        int height, ascent;
        f32 ex, ch;
    } T[] = {
        {"Times", 16, 291.766f, 376.375f, 18, 14, 7.172f, 8.000f},
        {"Times", 100, 1823.547f, 2352.344f, 115, 90, 44.859f, 50.000f},
        {"Helvetica", 16, 300.922f, 410.031f, 18, 14, 8.359f, 8.891f},
        {"Helvetica", 100, 1880.766f, 2562.703f, 115, 92, 52.281f, 55.609f},
        {"Arial", 16, 300.266f, 410.031f, 18, 14, 8.297f, 8.891f},
        {"Courier", 13, 343.266f, 421.281f, 15, 12, 5.859f, 7.797f},
        {"Menlo", 100, 2649.031f, 3251.078f, 117, 93, 54.688f, 60.203f},
        {"Georgia", 16, 315.141f, 406.328f, 19, 15, 7.703f, 9.813f},
        {"Verdana", 16, 339.672f, 470.797f, 19, 16, 8.719f, 10.172f},
        {"system-ui", 16, 306.422f, 420.953f, 18, 15, 8.422f, 10.078f},
    };

    for (size_t i = 0; i < LEN(T); i++) {
        FontStack* st = sys(T[i].fam, T[i].size, 400, 0);
        FontMetrics m = font_metrics(fontstack_primary(st), T[i].size);
        NEAR(text_width(st, S("Hello, World! AVATAR To Ty We. fi ffl office"), NULL), T[i].w0, .02);
        NEAR(text_width(st, S("The quick brown fox jumps over the lazy dog 0123456789"), NULL),
             T[i].w1, .02);
        CHECK(m.ascent + m.descent + m.line_gap == T[i].height && m.ascent == T[i].ascent);
        NEAR(m.x_height, T[i].ex, .02);
        NEAR(m.zero_width, T[i].ch, .02);
    }
}

/**
 * Check the metrics and matching of the fonts of Apple, generic families and features.
 * @return (void)
 */
static void apple_metrics(void) {
    FontMetrics m = font_metrics(fontstack_primary(sys("Times", 16, 400, 0)), 16);
    NEAR(m.ascent + m.descent + m.line_gap, 18, .01);
    m = font_metrics(fontstack_primary(sys("Helvetica", 16, 400, 0)), 16);
    NEAR(m.ascent + m.descent + m.line_gap, 18, .01);
    CHECK_STR(font_family(fontstack_primary(sys("serif", 16, 400, 0))), S("Times"));
    CHECK_STR(font_family(fontstack_primary(sys("sans-serif", 16, 400, 0))), S("Helvetica"));
    CHECK(font_weight(fontstack_primary(sys("HelveticaNeue-Light", 16, 400, 0))) == 300);
    CHECK(font_weight(fontstack_primary(sys("HelveticaNeue-Light", 16, 700, 0))) == 700);
    CHECK(font_italic(fontstack_primary(sys("HelveticaNeue-Light", 16, 300, 1))));
    CHECK(font_weight(fontstack_primary(sys("AvenirNext-DemiBold", 16, 900, 0))) == 600);
    Font* f = font_local(S("Helvetica-Bold"));
    CHECK(f && font_weight(f) >= 600);
    if (f)
        font_unref(f);
    CHECK(font_has_feature(fontstack_primary(sys("system-ui", 16, 400, 0)), "smcp"));
    CHECK(!font_has_feature(fontstack_primary(sys("Times", 16, 400, 0)), "smcp"));
}

/**
 * Check the matching of system fonts by name, weight and slant.
 * @return (void)
 */
static void matching(void) {
    Font* serif = fontstack_primary(sys("serif", 16, 400, 0));
    CHECK(fontstack_primary(sys("no such font", 16, 400, 0)) == serif);
    CHECK(font_weight(fontstack_primary(sys("Helvetica", 16, 700, 0))) >= 600);
    CHECK(font_italic(fontstack_primary(sys("Times", 16, 400, 1))) && !font_italic(serif));
    CHECK(font_local(S("No Such Font Anywhere")) == NULL);
}

/**
 * Check that lam and alef join: into one glyph, or in Noto into two that fit each other.
 * @param one (bool)
 * @return (void)
 */
static void lam_alef(bool one) {
    Arena a         = {0};
    ShapeOpts rtl   = {.rtl = true};
    FontStack* font = sys("Arial", 100, 400, 0);
    int n;
    ShapedRun* r = text_shape(font, S("\xD9\x84\xD8\xA7"), &rtl, &a, &n);
    CHECK(n == 1 && r[0].g[r[0].n - 1].cluster == 0 && (r[0].n == 1 || !one));
    CHECK(text_width(font, S("\xD9\x84\xD8\xA7"), &rtl) <
          text_width(font, S("\xD9\x84"), &rtl) + text_width(font, S("\xD8\xA7"), &rtl) - 5);
    arena_free(&a);
}

/**
 * Check that KA and the I-sign, which goes first, are one cluster, and that KA, virama and SSA are
 * one conjunct in a font that has these letters.
 * @param a (Arena*)
 * @param apple (bool) the fonts of macOS are there
 * @return (void)
 */
static void devanagari(Arena* a, bool apple) {
    ShapeOpts none = {0};
    int n;
    FontStack* deva = sys(apple ? "Kohinoor Devanagari" : "Noto Sans Devanagari", 100, 400, 0);
    const u32 ka    = font_glyph(fontstack_primary(deva), 0x915);
    ShapedRun* r    = text_shape(deva, S("\xE0\xA4\x95\xE0\xA4\xBF"), &none, a, &n);
    CHECK(n == 1 && r[0].n == 2 && r[0].g[1].gid == ka && r[0].g[0].cluster == 0 &&
          r[0].g[1].cluster == 0);
    r = text_shape(deva, S("\xE0\xA4\x95\xE0\xA5\x8D\xE0\xA4\xB7"), &none, a, &n);
    CHECK(runs_glyphs(r, n) == 1 || !ka);
}

/**
 * Check kerning, ligatures, complex scripts, emoji sequences and letter spacing.
 * @return (void)
 */
static void shaping(void) {
    Arena a          = {0};
    const bool apple = has_font("Geeza Pro");
    int n;
    ShapeOpts none = {0}, nk = {.no_kerning = true}, nl = {.no_ligatures = true},
              ls = {.letter_spacing = 1}, rtl = {.rtl = true};
    FontStack* times = sys("Times", 100, 400, 0);
    CHECK(text_width(times, S("AVAVAV"), &none) < text_width(times, S("AVAVAV"), &nk) - 5);
    ShapedRun* r = text_shape(times, S("fi"), &none, &a, &n);
    CHECK(runs_glyphs(r, n) == 1 || !apple);
    CHECK(runs_glyphs(text_shape(times, S("fi"), &nl, &a, &n), n) == 2);
    CHECK(runs_glyphs(text_shape(times, S("fi"), &ls, &a, &n), n) == 2);
    NEAR(text_width(times, S("e\xCC\x81"), &none), text_width(times, S("\xC3\xA9"), &none), .01);
    Str beh3         = S("\xD8\xA8\xD8\xA8\xD8\xA8");
    FontStack* geeza = sys(apple ? "Geeza Pro" : "Noto Sans Arabic", 100, 400, 0);
    r                = text_shape(geeza, beh3, &rtl, &a, &n);
    CHECK(n == 1 && r[0].g[0].cluster == 4 && r[0].g[r[0].n - 1].cluster == 0);
    CHECK(text_width(geeza, beh3, &rtl) < 3 * text_width(geeza, S("\xD8\xA8"), &rtl) - 20);
    ShapeOpts rs = {.rtl = true, .letter_spacing = 30};
    NEAR(text_width(geeza, beh3, &rs), text_width(geeza, beh3, &rtl), .01);
    NEAR(text_width(geeza, S("\xD8\xB3 \xD9\x84"), &rs),
         text_width(geeza, S("\xD8\xB3 \xD9\x84"), &rtl) + 30, .01);
    devanagari(&a, apple);
    static const char* emoji[] = {
        "\xF0\x9F\x98\x80",
        "\xF0\x9F\x87\xA9\xF0\x9F\x87\xAA",
        "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7",
        "\xE2\x9D\xA4\xEF\xB8\x8F",
        "1\xEF\xB8\x8F\xE2\x83\xA3",
        "\xF0\x9F\x91\x8B\xF0\x9F\x8F\xBD"};
    for (size_t i = 0; i < LEN(emoji); i++) {
        r = text_shape(times, str_c(emoji[i]), &none, &a, &n);
        CHECK(n == 1 && r[0].n == 1);
        CHECK_STR(font_family(r[0].font), str_c(apple ? "Apple Color Emoji" : "Noto Color Emoji"));
    }
    r = text_shape(times, S("1"), &none, &a, &n);
    CHECK(r[0].font == fontstack_primary(times));
    static const char* scripts[] = {"\xE4\xB8\xAD\xE6\x96\x87",
                                    "\xE3\x81\x82",
                                    "\xED\x95\x9C",
                                    "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D",
                                    "\xE0\xB9\x84\xE0\xB8\x97\xE0\xB8\xA2",
                                    "\xE0\xAE\xA4\xE0\xAE\xAE\xE0\xAE\xBF",
                                    "\xE1\x9E\x81\xE1\x9F\x92\xE1\x9E\x98\xE1\x9F\x82",
                                    "\xE1\x83\xA5",
                                    "\xF0\x9D\x94\xB8",
                                    "\xE2\x88\x91"};
    for (size_t i = 0; i < LEN(scripts); i++) {
        Str s     = str_c(scripts[i]);
        r         = text_shape(times, s, &none, &a, &n);
        u32 at    = 0;
        bool good = n > 0;
        for (int k = 0; k < n; k++) {
            good &= r[k].start == at, at = r[k].end;
            for (int g = 0; g < r[k].n; g++)
                good &= r[k].g[g].gid != 0 || !apple;
        }
        CHECK(good && at == s.n);
    }
    static const char* texts[] = {"To be, AV. Type  Y o\tT",
                                  "Wave To Vary",
                                  "a\xE4\xB8\xAD \xF0\x9F\x98\x80 c",
                                  "\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85 x",
                                  " ",
                                  "x "};
    static const char* fams[]  = {"Times",       "Helvetica",    "system-ui", "Zapfino",
                                  "Avenir Next", "Hoefler Text", "Menlo"};
    for (size_t f = 0; f < LEN(fams); f++)
        for (size_t i = 0; i < LEN(texts); i++) {
            FontStack* st = sys(fams[f], 40, 400, 0);
            for (int k = 0; k < 2; k++) {
                r = text_shape(st, str_c(texts[i]), &none, &a, &n);
                NEAR(text_width(st, str_c(texts[i]), &none), runs_width(r, n), .02);
            }
        }
    static const char* junk[] = {"\xFF\xFE\x80", "\xE4\xB8", "a\xF0\x9F\x98", "\xED\xA0\x80",
                                 "\xF4\x90\x80\x80"};
    for (size_t i = 0; i < LEN(junk); i++) {
        r = text_shape(times, str_c(junk[i]), &none, &a, &n);
        CHECK(n > 0 && r[n - 1].end == strlen(junk[i]));
        text_width(times, str_c(junk[i]), &none);
    }
    FontFeature tnum[] = {{{'t', 'n', 'u', 'm'}, 1}}, frac[] = {{{'l', 'i', 'g', 'a'}, 0}};
    ShapeOpts of = {.features = tnum, .nfeatures = 1}, ol = {.features = frac, .nfeatures = 1};
    FontStack* ui = sys("system-ui", 100, 400, 0);
    if (apple) {
        NEAR(text_width(ui, S("111"), &of), text_width(ui, S("000"), &of), .01);
        CHECK(text_width(ui, S("111"), &none) < text_width(ui, S("000"), &none) - 10);
    }
    CHECK(runs_glyphs(text_shape(times, S("fi"), &ol, &a, &n), n) == 2);
    arena_free(&a);
}

/**
 * Check font sets: ranges, faces that load late, weight matching and synthesis.
 * @return (void)
 */
static void faces(void) {
    Font *ah = web(WPT "fonts/Ahem.ttf"), *la = web(WPT "fonts/Lato-Medium.ttf"),
         *lb = web(WPT "fonts/Lato-Bold.ttf");
    CHECK(ah && la && lb);
    if (!ah || !la || !lb)
        return;
    FontSet* fs           = fontset_new();
    u32 gen               = fontset_generation(fs);
    static const u32 az[] = {'a', 'z'}, dig[] = {'0', '9'};
    fontset_add(fs, S("Mix"), 400, 400, 100, 100, 0, az, 1, ah);
    u32 late = fontset_add(fs, S("mix"), 400, 400, 100, 100, 0, dig, 1, NULL);
    CHECK(fontset_generation(fs) != gen);
    Atom fam[1];
    FontDesc d    = desc(fam, "MIX", 10);
    FontStack* st = fontstack_get(fs, &d);
    CHECK(fontstack_for_cp(st, 'b', 0) == ah);
    CHECK(fontstack_for_cp(st, 'B', 0) != ah);
    u32 id = 0;
    CHECK(fontset_needs(fs, &d, '5', &id) && id == late);
    CHECK(!fontset_needs(fs, &d, 'b', &id));
    CHECK(!fontset_needs(fs, &d, 'B', &id));
    CHECK(fontstack_for_cp(st, '5', 0) != NULL);
    gen = fontset_generation(fs);
    fontset_set_font(fs, late, la);
    CHECK(fontset_generation(fs) != gen);
    st = fontstack_get(fs, &d);
    CHECK(fontstack_for_cp(st, '5', 0) == la);
    CHECK(!fontset_needs(fs, &d, '5', &id));
    fontset_remove(fs, late);
    st = fontstack_get(fs, &d);
    CHECK(fontstack_for_cp(st, '5', 0) != la);
    fontset_add(fs, S("W"), 500, 500, 100, 100, 0, NULL, 0, la);
    fontset_add(fs, S("W"), 700, 700, 100, 100, 0, NULL, 0, lb);
    static const int pick[][2] = {{100, 0}, {400, 0}, {500, 0}, {600, 1}, {900, 1}};
    for (size_t i = 0; i < LEN(pick); i++) {
        d = desc(fam, "W", 10), d.weight = pick[i][0];
        CHECK(fontstack_primary(fontstack_get(fs, &d)) == (pick[i][1] ? lb : la));
    }
    Arena a = {0};
    int n;
    ShapeOpts none = {0};
    d = desc(fam, "Mix", 10), d.weight = 700, d.style = 1;
    ShapedRun* r = text_shape(fontstack_get(fs, &d), S("abc"), &none, &a, &n);
    CHECK(n == 1 && r[0].synth_bold > 0 && r[0].synth_skew != 0);
    d = desc(fam, "W", 10), d.weight = 700;
    r = text_shape(fontstack_get(fs, &d), S("abc"), &none, &a, &n);
    CHECK(n == 1 && r[0].synth_bold == 0 && r[0].synth_skew == 0);
    d = desc(fam, "Mix", 10), d.weight = 700, d.style = 1, d.no_synthesis = 3;
    r = text_shape(fontstack_get(fs, &d), S("abc"), &none, &a, &n);
    CHECK(n == 1 && r[0].synth_bold == 0 && r[0].synth_skew == 0);
    d            = desc(fam, "W", 10);
    const f32 ex = font_metrics(fontstack_primary(fontstack_get(fs, &d)), 1).x_height;
    d.adjust_by = FONT_BY_EX, d.adjust = 2 * ex;
    CHECK(fabsf(font_metrics(fontstack_primary(fontstack_get(fs, &d)), 1).x_height - 2 * ex) <
          1e-3f);
    d.adjust = -1;
    CHECK(fabsf(font_metrics(fontstack_primary(fontstack_get(fs, &d)), 1).x_height - ex) < 1e-3f);
    arena_free(&a);
    fontset_free(fs);
    font_unref(ah), font_unref(la), font_unref(lb);
}

/**
 * Check size-adjust and the metric overrides of a face, and that its file stays as it was.
 * @return (void)
 */
static void adjusted_faces(void) {
    Font* la = web(WPT "fonts/Lato-Medium.ttf");
    CHECK(la != NULL);
    if (!la)
        return;
    FontSet* fs    = fontset_new();
    const u32 half = fontset_add(fs, S("Half"), 400, 400, 100, 100, 0, NULL, 0, la),
              tall = fontset_add(fs, S("Tall"), 400, 400, 100, 100, 0, NULL, 0, la);
    fontset_add(fs, S("Plain"), 400, 400, 100, 100, 0, NULL, 0, la);
    fontset_set_adjust(fs, half, (FontAdjust){.5f, NAN, NAN, NAN});
    fontset_set_adjust(fs, tall, (FontAdjust){1, 2, .5f, 0});
    Atom fam[1];
    FontDesc d  = desc(fam, "Half", 20);
    Font* small = fontstack_primary(fontstack_get(fs, &d));
    d           = desc(fam, "Tall", 20);
    Font* high  = fontstack_primary(fontstack_get(fs, &d));
    d           = desc(fam, "Plain", 20);
    CHECK(fontstack_primary(fontstack_get(fs, &d)) == la);
    const u32 g         = font_glyph(la, 'x');
    const FontMetrics m = font_metrics(la, 20), s = font_metrics(small, 20),
                      h = font_metrics(high, 20);
    CHECK(fabsf(font_advance(small, g, 20) - font_advance(la, g, 20) / 2) < .01f);
    CHECK(fabsf(s.ascent - m.ascent / 2) < .01f && fabsf(s.x_height - m.x_height / 2) < .01f);
    CHECK(fabsf(font_advance(high, g, 20) - font_advance(la, g, 20)) < .01f);
    CHECK(fabsf(h.ascent - 40) < .01f && fabsf(h.descent - 10) < .01f && h.line_gap == 0);
    fontset_free(fs);
    font_unref(la);
}

/**
 * Check that the index of the installed fonts is read back, not made again, by the next process.
 * @param self (const char*) this program
 * @return (void)
 */
static void index_is_kept(const char* self) {
    const char* run[] = {self, "index", NULL};
    ScratchPath home;
    char path[1100];
    u64 id[2] = {0};
    CHECK(scratch_new(home, "text test"));
    setenv("HOME", home, 1);
    unsetenv("XDG_CACHE_HOME");
    snprintf(path, sizeof path, "%s/fonts.idx", os_folder(OS_CACHE));
    CHECK(str_starts(str_c(path), str_c(home)));
    for (int i = 0; i < 2; i++) {
        OsChild c;
        OsStat st;
        int code = -1;
        CHECK(os_spawn(run, false, &c) && os_child_done(&c, 60000, &code) && code == 0);
        CHECK(os_stat(path, &st));
        id[i] = st.id;
    }
    CHECK(id[0] == id[1]);
    CHECK(scratch_free(home));
}

/**
 * Check that control characters show as the missing glyph, whatever the font has for them.
 * @return (void)
 */
static void controls(void) {
    static const char* const shown[] = {"\x01", "\x02",     "\x0B",    "\x1D",
                                        "\x7F", "\xC2\x80", "\xC2\x9F"};
    Arena a                          = {0};
    ShapeOpts none                   = {0};
    FontStack* font                  = sys("Times", 16, 400, 0);
    int n;
    for (size_t i = 0; i < LEN(shown); i++) {
        const ShapedRun* r = text_shape(font, str_c(shown[i]), &none, &a, &n);
        CHECK(n == 1 && r[0].n == 1 && r[0].g[0].gid == 0 && r[0].g[0].adv > 0);
        CHECK(r[0].font == fontstack_primary(font));
    }
    Path box = {0};
    CHECK(gfx_glyph_source()->outline(fontstack_primary(font), 0, &box) && box.pts.n);
    path_free(&box);
    arena_free(&a);
}

/**
 * Test font loading, matching, measuring and shaping.
 * @param ac (int) more than 1: only look up a font
 * @param av (char**)
 * @return (int)
 */
int main(int ac, char** av) {
    text_init();
    text_init();
    if (ac > 1) {
        chrome_numbers();
        return 0;
    }
    ahem();
    containers();
    if (has_font("Geeza Pro")) {
        chrome_numbers();
        apple_metrics();
    }
    matching();
    shaping();
    lam_alef(has_font("Geeza Pro"));
    controls();
    faces();
    adjusted_faces();
    index_is_kept(av[0]);
    TEST_DONE();
}
