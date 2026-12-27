#include "../test.h"
#include "../../src/text/internal.h"
#include <math.h>
#include <time.h>
#define LEN(a) (sizeof(a) / sizeof *(a))

static u64 rng_state = 1;

/**
 * Return a pseudo-random number below n, 0 when n is 0 (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    rng_state ^= rng_state << 13, rng_state ^= rng_state >> 7, rng_state ^= rng_state << 17;
    return n ? (u32)(rng_state >> 16) % n : 0;
}

/**
 * Return the seconds this process has computed for.
 * @return (double)
 */
static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static const char* texts[] = {
    "Office AVATAR, To fi ffl 1/2 f\xCC\x81i",
    "\xD8\xA8\xD9\x90\xD8\xB3\xD9\x92\xD9\x85\xD9\x90 \xD9\x84\xD8\xA7",
    "\xE0\xA4\x95\xE0\xA5\x8D\xE0\xA4\xB7\xE0\xA4\xBF \xE0\xA4\xB0\xE0\xA5\x8D\xE0\xA4\x95",
    ("\xE4\xB8\xAD\xE3\x80\x82\xE3\x82\xAB\xEF\xB8\x80 "
     "\xF0\x9F\x98\x80\xF0\x9F\x87\xA9\xF0\x9F\x87\xAA"),
};

static int loaded;

/**
 * Everything a page can make us do with a font.
 * @param f (Font*)
 * @return (void)
 */
static void exercise(Font* f) {
    loaded++;
    (void)font_family(f), (void)font_weight(f);
    font_metrics(f, 16);
    Path p = {0};
    int n  = f->nglyphs;
    for (int k = 0; k < 24; k++) {
        u32 g     = k < 8 ? (u32)k : k < 12 ? (u32)(n - k + 8) : rnd((u32)n + 2);
        p.verbs.n = p.pts.n = 0;
        font_outline(f, g, &p);
        font_advance(f, g, 16), font_vert_advance(f, g, 16);
        if (k < 6) {
            u32 gids[16];
            Color cols[16];
            bool fg[16];
            Rect box;
            font_color_layers(f, g, gids, cols, fg, 16);
            font_bitmap(f, g, 32, &box);
        }
    }
    path_free(&p);
    FontSet* fs = fontset_new();
    fontset_add(fs, S("F"), 1, 1000, 50, 200, 0, NULL, 0, f);
    Atom fam[1]       = {ATOM("F")};
    FontVariation v[] = {{{'w', 'g', 'h', 't'}, 100.0f + (f32)rnd(900)},
                         {{'w', 'd', 't', 'h'}, 50.0f + (f32)rnd(150)},
                         {{'o', 'p', 's', 'z'}, (f32)rnd(100)}};
    FontDesc d        = {.families  = fam,
                         .nfamilies = 1,
                         .size      = 16,
                         .weight    = 400,
                         .stretch   = 100,
                         .vars      = v,
                         .nvars     = (int)rnd(4)};
    FontStack* st     = fontstack_get(fs, &d);
    Arena a           = {0};
    FontFeature ff[]  = {{{'d', 'l', 'i', 'g'}, 1},
                         {{'s', 's', '0', '1'}, 1},
                         {{'f', 'r', 'a', 'c'}, 1},
                         {{'a', 'a', 'l', 't'}, 2}};
    for (size_t i = 0; i < LEN(texts); i++) {
        ShapeOpts o = {.rtl = i == 1, .features = ff, .nfeatures = (int)rnd(5)};
        int nr;
        ShapedRun* r = text_shape(st, str_c(texts[i]), &o, &a, &nr);
        u32 at       = 0;
        bool ok      = nr > 0;
        for (int k = 0; k < nr; k++) {
            if (!o.rtl)
                ok &= r[k].start == at, at = r[k].end;
            for (int g = 0; g < r[k].n; g++)
                ok &= r[k].g[g].cluster < strlen(texts[i]) && isfinite(r[k].g[g].adv) &&
                      isfinite(r[k].g[g].dx);
        }
        if (!ok)
            CHECK(!"broken run");
        text_width(st, str_c(texts[i]), &o);
    }
    arena_free(&a);
    fontset_free(fs);
}

/**
 * Change one to six places of a font, for sfnt files mostly inside one table.
 * @param p (u8*)
 * @param n (size_t)
 * @param sfnt (bool)
 * @return (void)
 */
static void damage(u8* p, size_t n, bool sfnt) {
    size_t lo = 0, hi = n;
    if (sfnt && rnd(20)) {
        u32 nt = (u32)p[4] << 8 | p[5];
        if (nt && 12 + 16 * (size_t)nt <= n) {
            const u8* e = p + 12 + 16 * rnd(nt);
            size_t off  = (size_t)e[8] << 24 | (size_t)e[9] << 16 | (size_t)e[10] << 8 | e[11],
                   len  = (size_t)e[12] << 24 | (size_t)e[13] << 16 | (size_t)e[14] << 8 | e[15];
            if (off < n) {
                lo = off;
                hi = off + len > n ? n : off + len;
                if (rnd(2) && hi - lo > 64)
                    hi = lo + 64;
            }
        }
    }
    if (hi - lo < 2)
        return;
    static const u16 nasty[] = {0, 1, 2, 0xFFFF, 0x7FFF, 0x8000, 0xFFFE, 0x0100, 0x00FF, 0x4000};
    for (u32 k = 1 + rnd(6); k--;) {
        size_t at = lo + rnd((u32)(hi - lo - 1));
        switch (rnd(4)) {
        case 0:
            p[at] = (u8)rnd(256);
            break;
        case 1:
            p[at] ^= (u8)(1u << rnd(8));
            break;
        case 2:
            at &= ~(size_t)1;
            {
                u16 v = nasty[rnd(LEN(nasty))];
                p[at] = (u8)(v >> 8), p[at + 1] = (u8)v;
            }
            break;
        default:
            at &= ~(size_t)1;
            {
                u16 v = (u16)((p[at] << 8 | p[at + 1]) + rnd(9) - 4);
                p[at] = (u8)(v >> 8), p[at + 1] = (u8)v;
            }
            break;
        }
    }
}

/**
 * Random text from every block, in the system fonts: the runs tile it, and the word cache agrees
 * with the shaper.
 * @param rounds (int)
 * @return (void)
 */
static void random_text(int rounds) {
    static const u32 blocks[][2] = {
        {0x20, 0x7E},       {0x20, 0x20},       {0xA0, 0x24F},      {0x300, 0x36F},
        {0x370, 0x52F},     {0x590, 0x6FF},     {0x700, 0x8FF},     {0x900, 0xDFF},
        {0xE00, 0xFFF},     {0x1000, 0x1FFF},   {0x2000, 0x206F},   {0x2070, 0x2BFF},
        {0x3000, 0x30FF},   {0x4E00, 0x9FFF},   {0xA000, 0xABFF},   {0xAC00, 0xD7FF},
        {0xFB00, 0xFFFF},   {0x1F1E6, 0x1F1FF}, {0x1F300, 0x1FAFF}, {0xFE00, 0xFE0F},
        {0x10000, 0x1FFFF}, {0xE0000, 0xE01FF}, {0x200B, 0x200F},   {0, 0x10FFFF}};
    static const char* fams[] = {
        "Times",     "Helvetica",           "system-ui",        "Hoefler Text",
        "Geeza Pro", "Kohinoor Devanagari", "Noto Sans Myanmar"};
    Arena a    = {0};
    int differ = 0;
    for (int i = 0; i < rounds; i++) {
        Buf b = {0};
        u32 k = rnd(LEN(blocks)), n = 1 + rnd(16), script = rnd(2) ? 0x900 + 0x80 * rnd(46) : 0;
        while (n--) {
            if (!rnd(4))
                k = rnd(LEN(blocks));
            if (!rnd(200)) {
                buf_putc(&b, (char)rnd(256));
                continue;
            }
            char u[4];
            u32 cp = blocks[k][0] + rnd(blocks[k][1] - blocks[k][0] + 1);
            if (script)
                cp = rnd(10) ? script + rnd(0x80) : 0x200C + rnd(2);
            buf_put(&b, u, (size_t)utf8_put(u, cp));
        }
        Atom fam[1] = {atom(str_c(fams[rnd(LEN(fams))]))};
        FontDesc d  = {.families = fam, .nfamilies = 1, .size = 20, .weight = 400, .stretch = 100};
        FontStack* st = fontstack_get(NULL, &d);
        ShapeOpts o   = {.rtl            = rnd(2),
                         .letter_spacing = rnd(4) ? 0 : 2,
                         .word_spacing   = rnd(4) ? 0 : -3,
                         .no_kerning     = !rnd(4),
                         .no_ligatures   = !rnd(4)};
        int nr;
        ShapedRun* r = text_shape(st, buf_str(&b), &o, &a, &nr);
        f32 w        = 0;
        u32 covered  = 0;
        for (int j = 0; j < nr; j++) {
            w += r[j].width, covered += r[j].end - r[j].start;
            for (int g = 0; g < r[j].n; g++)
                if (r[j].g[g].cluster < r[j].start || r[j].g[g].cluster >= r[j].end)
                    CHECK(!"cluster outside its run");
        }
        if (covered != b.n)
            CHECK(!"runs do not tile the text");
        if (fabsf(text_width(st, buf_str(&b), &o) - w) > .05f)
            differ++;
        buf_free(&b);
        if (i % 64 == 0)
            arena_free(&a), a = (Arena){0};
    }
    arena_free(&a);
    printf("%d random texts, word cache differs from shaper in %d\n", rounds, differ);
    CHECK(differ == 0);
}

/**
 * Load, measure and draw damaged fonts; FUZZ_N, FUZZ_SEED and FUZZ_FONT select the runs.
 * @return (int)
 */
int main(void) {
    static const struct {
        const char* path;
        int weight;
    } T[] = {
        {"third_party/wpt/css/css-fonts/support/fonts/RobotoExtremo-VF.subset.ttf", 4},
        {"third_party/wpt/css/css-fonts/support/fonts/NotoSansJP.subset.ttf", 4},
        {"third_party/wpt/css/css-fonts/resources/avar2_kern_test.ttf", 3},
        {"third_party/wpt/css/css-fonts/resources/COLR-palettes-test-font.ttf", 1},
        {"third_party/wpt/css/css-fonts/resources/vs/NotoSansJP-Regular_with-cmap14-subset.ttf", 2},
        {"third_party/wpt/fonts/noto/color-emoji/NotoColorEmoji-subset.ttf", 2},
        {"third_party/wpt/fonts/noto/cjk/NotoSansCJKjp-Regular-subset-halt-300C.otf", 4},
        {"third_party/wpt/fonts/mark-anchor-test.ttf", 3},
        {"third_party/wpt/fonts/Lato-Medium-Liga.ttf", 2},
        {"third_party/wpt/css/css-fonts/support/fonts/Exo-DemiBold.otf", 2},
        {"third_party/wpt/fonts/pass.woff", 2},
        {"third_party/wpt/fonts/Scheherazade-Regular.woff", 0},
        {"third_party/wpt/css/WOFF2/support/tabledata-glyf-origlength-003.woff2", 4},
        {"third_party/wpt/css/WOFF2/support/tabledata-transform-hmtx-001.woff2", 4},
        {"/System/Library/Fonts/Supplemental/Zapfino.ttf", 1},
        {"/System/Library/Fonts/Supplemental/Hoefler Text.ttc", 1},
        {"/System/Library/Fonts/Supplemental/DevanagariMT.ttc", 1},
        {"/System/Library/Fonts/Supplemental/Baghdad.ttc", 1},
        {"/System/Library/Fonts/GeezaPro.ttc", 1},
        {"/System/Library/Fonts/Menlo.ttc", 1},
        {"/System/Library/Fonts/SFNSMono.ttf", 1},
        {"/System/Library/Fonts/Supplemental/Skia.ttf", 1},
    };

    const char *e = getenv("FUZZ_N"), *sd = getenv("FUZZ_SEED"), *one = getenv("FUZZ_FONT");
    int base = e ? atoi(e) : 40;
    if (sd)
        rng_state = strtoull(sd, NULL, 10) * 0x9E3779B97F4A7C15u | 1;
    text_init();
    double worst = 0;
    int tries    = 0;
    for (size_t i = 0; i < LEN(T); i++) {
        if (one && !strstr(T[i].path, one))
            continue;
        Buf b = {0};
        if (!file_read(T[i].path, &b)) {
            fprintf(stderr, "skipped, not here: %s\n", T[i].path);
            continue;
        }
        bool sys = T[i].path[1] == 'S', sfnt = b.n > 4 && b.p[0] != 'w' && b.p[0] != 't';
        for (int k = 0; k < (T[i].weight ? base * T[i].weight : 3); k++) {
            size_t n = b.n;
            u8* c    = xmalloc(n);
            memcpy(c, b.p, n);
            if (k)
                damage(c, n, sfnt);
            if (k && !rnd(12))
                n = rnd((u32)n);
            u64 at   = rng_state;
            double t = now();
            Font* f;
            if (sys) {
                FontData* fd = fdata_new(c, n);
                f            = font_open(fd, 0);
                fdata_unref(fd);
            } else
                f = font_load(str_n((char*)c, n), 0), free(c);
            if (!k)
                CHECK(f != NULL);
            if (f) {
                exercise(f);
                font_unref(f);
            }
            t = now() - t;
            tries++;
            if (t > worst) {
                worst = t;
                if (t > 1)
                    fprintf(stderr, "slow: %.2f s, %s #%d state %llu\n", t, T[i].path, k,
                            (unsigned long long)at);
            }
        }
        buf_free(&b);
    }
    if (!one || !strcmp(one, "none"))
        random_text(base * 50);
    CHECK(loaded > tries / 4 || one);
    CHECK(worst < 10);
    printf("%d damaged fonts, %d loaded, slowest %.0f ms\n", tries, loaded, worst * 1e3);
    TEST_DONE();
}
