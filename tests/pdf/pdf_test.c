#include "../test.h"
#include "image.h"
#include "pdf.h"
#include "text.h"
#include <math.h>

typedef struct File {
    Buf raw, all;
    int objects;
} File;

/**
 * Collect every stream of a file and check what surrounds it.
 * @param f (File*)
 * @return (void)
 */
static void file_open(File* f) {
    Str s = buf_str(&f->raw);
    CHECK(str_starts(s, S("%PDF-1.7\n")) && str_ends(s, S("%%EOF\n")));
    const ptrdiff_t end = str_find(s, S("startxref\n"));
    CHECK(end > 0);
    const size_t table = end > 0 ? strtoull(s.p + end + 10, NULL, 10) : 0;
    CHECK(table < s.n && ch_digit(s.p[table]));
    for (size_t at = 0;;) {
        const Str rest    = str_sub(s, at, s.n);
        const ptrdiff_t i = str_find(rest, S(">>stream\n"));
        if (i < 0)
            break;
        const Str head    = str_sub(rest, 0, (size_t)i);
        const ptrdiff_t l = str_find(head, S("/Length "));
        CHECK(l > 0);
        const size_t n = l > 0 ? strtoull(head.p + l + 8, NULL, 10) : 0;
        const Str body = str_sub(rest, (size_t)i + 9, (size_t)i + 9 + n);
        CHECK(str_starts(str_sub(rest, (size_t)i + 9 + n, rest.n), S("\nendstream\nendobj\n")));
        if (str_find(head, S("FlateDecode")) > 0)
            CHECK(inflate_zlib(body, &f->all, 1 << 28));
        at += (size_t)i + 9 + n;
        f->objects++;
    }
}

/**
 * Tell whether a file says something in one of its streams.
 * @param f (const File*)
 * @param what (Str)
 * @return (bool)
 */
static bool says(const File* f, Str what) { return str_find(buf_str(&f->all), what) >= 0; }

/**
 * Free a file.
 * @param f (File*)
 * @return (void)
 */
static void file_close(File* f) {
    buf_free(&f->raw);
    buf_free(&f->all);
}

/**
 * Draw a line of text as paint does.
 * @param c (Canvas*)
 * @param fs (FontSet*)
 * @param family (Str)
 * @param t (Str)
 * @param x (f32)
 * @param y (f32)
 * @param size (f32)
 * @param rtl (bool)
 * @return (void)
 */
static void write_line(Canvas* c, FontSet* fs, Str family, Str t, f32 x, f32 y, f32 size,
                       bool rtl) {
    Atom fam          = atom(family);
    const FontDesc fd = {
        .families = &fam, .nfamilies = 1, .size = size, .weight = 400, .stretch = 100};
    Arena a         = {0};
    int n           = 0;
    const Paint ink = paint_color((Color){0, 0, 0, 1});
    ShapedRun* r    = text_shape(fontstack_get(fs, &fd), t, &(ShapeOpts){.rtl = rtl}, &a, &n);
    for (int i = 0; i < n; i++) {
        GlyphPos* g = arena_array(&a, GlyphPos, r[i].n + 1);
        for (int k = 0; k < r[i].n; k++) {
            g[k] = (GlyphPos){r[i].g[k].gid, x + r[i].g[k].dx, y + r[i].g[k].dy};
            x += r[i].g[k].adv;
        }
        canvas_note_text(c, (GlyphText){t, &r[i].g->cluster, sizeof(ShapedGlyph), r[i].end});
        canvas_draw_glyphs(c, r[i].font, r[i].size, g, r[i].n, &ink, r[i].synth_bold,
                           r[i].synth_skew);
    }
    arena_free(&a);
}

/**
 * Text in many scripts, with its links and outline.
 * @return (void)
 */
static void test_text(void) {
    FontSet* fs = fontset_new();
    PdfDoc* d   = pdf_new(&(PdfInfo){.title = S("A (test) \xC3\xA4"), .lang = S("en")});
    Canvas* c   = pdf_page(d, 600, 400);
    write_line(c, fs, S("Helvetica"), S("Office fi AVATAR"), 20, 40, 30, false);
    write_line(c, fs, S("Times"), S("\xD8\xA8\xD8\xB3\xD9\x85 \xD8\xA7\xD9\x84\xD9\x84\xD9\x87"),
               20, 90, 30, true);
    write_line(c, fs, S("Times"), S("\xE0\xA4\x95\xE0\xA5\x8D\xE0\xA4\xB7\xE0\xA4\xBF"), 20, 140,
               30, false);
    canvas_save(c);
    canvas_clip_rect(c, (Rect){0});
    write_line(c, fs, S("Helvetica"), S("Z"), 20, 240, 30, false);
    canvas_restore(c);
    write_line(c, fs, S("Times"), S("\xE4\xB8\xAD\xE6\x96\x87 \xF0\x9F\x98\x80"), 20, 190, 30,
               false);
    pdf_link(d, (Rect){20, 10, 100, 30}, S("https://example.org/(a)"));
    pdf_link_to(d, (Rect){20, 60, 100, 30}, 1, 50);
    pdf_outline(d, 2, S("First"), 0, 40);
    pdf_outline(d, 3, S("Deeper"), 0, 90);
    pdf_outline(d, 1, S("Second"), 1, 40);
    c = pdf_page(d, 400, 600);
    write_line(c, fs, S("Helvetica"), S("Office again"), 20, 40, 30, false);
    File f = {0};
    pdf_finish(d, &f.raw);
    file_open(&f);
    CHECK(says(&f, S("<004F>")) && says(&f, S("/Count 2/Kids")));
    CHECK(says(&f, S("<0628>")) || says(&f, S("<062806330645>")) || says(&f, S("<0645>")));
    CHECK(!says(&f, S("<005A>")));
    CHECK(says(&f, S("<4E2D>")) && says(&f, S("<D83DDE00>")));
    CHECK(says(&f, S("/URI(https://example.org/\\(a\\))")));
    CHECK(says(&f, S("/Title<FEFF00460069007200730074>")));
    CHECK(says(&f, S("/ToUnicode ")) && says(&f, S("/Lang(en)")));
    CHECK(f.raw.n < 200000);
    if (getenv("PDF_OUT"))
        file_write(getenv("PDF_OUT"), buf_str(&f.raw));
    file_close(&f);
    fontset_free(fs);
}

/**
 * The text of glyphs that a clip hides does not go to those drawn next, which nobody named.
 * @return (void)
 */
static void test_unnamed(void) {
    FontSet* fs       = fontset_new();
    PdfDoc* d         = pdf_new(&(PdfInfo){.title = S("T")});
    Canvas* c         = pdf_page(d, 600, 400);
    Atom fam          = atom(S("Helvetica"));
    const FontDesc fd = {
        .families = &fam, .nfamilies = 1, .size = 30, .weight = 400, .stretch = 100};
    const Paint ink = paint_color((Color){0, 0, 0, 1});
    Arena a         = {0};
    int n           = 0;
    ShapedRun* r    = text_shape(fontstack_get(fs, &fd), S("QQQQQQQQ"), &(ShapeOpts){0}, &a, &n);
    canvas_save(c);
    canvas_clip_rect(c, (Rect){0});
    write_line(c, fs, S("Helvetica"), S("Z"), 20, 40, 30, false);
    canvas_restore(c);
    GlyphPos g[8];
    for (int k = 0; k < 8; k++)
        g[k] = (GlyphPos){r->g[k].gid, 20 + 30 * (f32)k, 90};
    CHECK(n == 1 && r->n == 8);
    canvas_draw_glyphs(c, r->font, r->size, g, 8, &ink, 0, 0);
    arena_free(&a);
    File f = {0};
    pdf_finish(d, &f.raw);
    file_open(&f);
    CHECK(!says(&f, S("<005A>")));
    file_close(&f);
    fontset_free(fs);
}

/**
 * Return a surface with a gradient of colours, see-through on its left if asked for.
 * @param w (int)
 * @param h (int)
 * @param clear (bool)
 * @return (Surface*)
 */
static Surface* picture(int w, int h, bool clear) {
    Surface* s = surface_new(w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const u32 a = clear ? (u32)(x * 255 / w) : 255, v = (u32)(y * 255 / h) * a / 255;
            s->px[y * s->stride + x] = a << 24 | v << 16 | (a - v) << 8 | a / 2;
        }
    return s;
}

/**
 * Give the JPEG file of the test's picture.
 * @param ud (void*)
 * @param s (const Surface*)
 * @return (Str)
 */
static Str jpeg_of(void* ud, const Surface* s) {
    const Buf* b = ud;
    return s->w == 64 ? buf_str(b) : S("");
}

/**
 * Tell the picture that comes from a file of another kind that loses detail.
 * @param ud (void*)
 * @param s (const Surface*)
 * @return (bool)
 */
static bool is_large(void* ud, const Surface* s) {
    UNUSED(ud);
    return s->w == 800;
}

/**
 * Shapes, gradients, groups, masks and pictures.
 * @return (void)
 */
static void test_drawing(void) {
    Buf jpeg       = {0};
    Surface *photo = picture(64, 48, false), *icon = picture(20, 20, true),
            *large = picture(800, 600, false);
    CHECK(jpeg_encode(photo, 90, &jpeg));
    PdfDoc* d              = pdf_new(&(PdfInfo){.jpeg = jpeg_of, .lossy = is_large, .ud = &jpeg});
    Canvas* c              = pdf_page(d, 500, 500);
    const GradStop stops[] = {{0, {1, 0, 0, 1}}, {.5f, {0, 1, 0, .2f}}, {1, {0, 0, 1, 1}}};
    Paint p                = {.kind   = PAINT_LINEAR,
                              .p0     = {20, 0},
                              .p1     = {220, 0},
                              .stops  = stops,
                              .nstops = 3,
                              .xf     = MAT_ID};
    canvas_fill_rect(c, (Rect){20, 20, 200, 60}, &p);
    p.kind = PAINT_RADIAL, p.p0 = p.p1 = (Point){300, 50}, p.r1 = 50;
    canvas_fill_rect(c, (Rect){240, 0, 120, 100}, &p);
    p.kind = PAINT_CONIC;
    p.p0   = (Point){430, 50};
    canvas_fill_rect(c, (Rect){380, 0, 100, 100}, &p);
    canvas_draw_shadow(c, (Rect){20, 120, 100, 60}, (f32[8]){8, 8, 8, 8, 8, 8, 8, 8}, 6,
                       (Color){0, 0, 0, .5f}, NULL, false);
    const Paint blue = paint_color((Color){.1f, .3f, .8f, 1});
    canvas_fill_rect(c, (Rect){20, 120, 100, 60}, &blue);
    canvas_draw_image(c, photo, (Rect){0, 0, 64, 48}, (Rect){150, 120, 128, 96}, true);
    canvas_draw_image(c, photo, (Rect){10, 10, 20, 20}, (Rect){290, 120, 80, 80}, true);
    canvas_draw_image(c, icon, (Rect){0, 0, 20, 20}, (Rect){380, 120, 100, 100}, true);
    canvas_draw_image(c, large, (Rect){0, 0, 800, 600}, (Rect){340, 360, 160, 120}, true);
    canvas_push_layer(c, (Rect){20, 240, 200, 100}, .8f, BLEND_MULTIPLY, NULL, 0);
    canvas_save(c);
    canvas_clip_rect(c, (Rect){20, 240, 180, 100});
    canvas_fill_rect(c, (Rect){20, 240, 200, 100}, &blue);
    canvas_push_layer(c, (Rect){20, 240, 200, 100}, 1, BLEND_DST_IN, NULL, 0);
    p.kind = PAINT_LINEAR, p.p0 = (Point){20, 0}, p.p1 = (Point){220, 0};
    canvas_fill_rect(c, (Rect){20, 260, 200, 60}, &p);
    canvas_pop_layer(c);
    canvas_restore(c);
    canvas_pop_layer(c);
    canvas_push_layer(c, (Rect){20, 420, 80, 80}, 1, BLEND_SRC_OVER, NULL, 0);
    canvas_fill_rect(c, (Rect){20, 420, 80, 80}, &blue);
    canvas_push_layer(c, (Rect){20, 420, 80, 80}, 1, BLEND_DST_IN, NULL, 0);
    canvas_draw_image(c, icon, (Rect){0, 0, 20, 20}, (Rect){20, 420, 80, 80}, true);
    canvas_pop_layer(c);
    canvas_pop_layer(c);
    canvas_push_layer(c, (Rect){120, 420, 80, 80}, 1, BLEND_SRC_OVER, NULL, 0);
    canvas_fill_rect(c, (Rect){120, 420, 80, 80}, &blue);
    canvas_pop_layer_masked(c, icon, (Rect){120, 420, 80, 80}, false);
    p = (Paint){.kind   = PAINT_IMAGE,
                .image  = icon,
                .tile_x = true,
                .tile_y = true,
                .smooth = true,
                .xf     = {.5f, 0, 0, .5f, 240, 240}};
    canvas_fill_rect(c, (Rect){240, 240, 240, 100}, &p);
    Path path = {0};
    path_svg(&path, S("M20 400 C80 340 140 460 200 400 Q230 380 260 400 A30 30 0 0 1 320 400"));
    canvas_stroke_path(
        c, &path,
        &(Stroke){.width = 6, .miter = 4, .cap = CAP_ROUND, .dash = (f32[]){12, 10}, .ndash = 2},
        &blue);
    path_free(&path);
    File f = {0};
    pdf_finish(d, &f.raw);
    file_open(&f);
    CHECK(says(&f, S("/ShadingType 2")) && says(&f, S("/ShadingType 3")));
    CHECK(says(&f, S("/S/Luminosity")) && says(&f, S("/BM/Multiply")) && says(&f, S("]0 d")));
    CHECK(str_find(buf_str(&f.raw), str_sub(buf_str(&jpeg), 0, jpeg.n)) > 0);
    CHECK(str_find(buf_str(&f.raw), S("/Width 500/Height 375/BitsPerComponent 8/Filter/DCT")) > 0);
    if (getenv("PDF_OUT2"))
        file_write(getenv("PDF_OUT2"), buf_str(&f.raw));
    file_close(&f);
    buf_free(&jpeg);
    surface_free(photo);
    surface_free(icon);
    surface_free(large);
}

/**
 * Pages without anything, and a file that is thrown away.
 * @return (void)
 */
static void test_empty(void) {
    File f = {0};
    pdf_finish(pdf_new(&(PdfInfo){0}), &f.raw);
    file_open(&f);
    CHECK(says(&f, S("/Count 1/Kids")));
    file_close(&f);
    PdfDoc* d = pdf_new(&(PdfInfo){.title = S("x")});
    Canvas* c = pdf_page(d, 100, 100);
    canvas_push_layer(c, (Rect){0, 0, 10, 10}, 1, BLEND_SRC_OVER, NULL, 0);
    canvas_save(c);
    canvas_clip_rect(c, (Rect){0, 0, NAN, 10});
    pdf_free(d);
}

/**
 * Test the writer.
 * @return (int)
 */
int main(void) {
    test_text();
    test_unnamed();
    test_drawing();
    test_empty();
    TEST_DONE();
}
