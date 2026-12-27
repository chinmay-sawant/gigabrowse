#include "../test.h"
#include "png_dump.h"
#include <math.h>

static Path glyphs[128];
static f32 adv[128];

/**
 * Append the outline of a test letter (GlyphSource.outline).
 * @param f (Font*)
 * @param gid (u32)
 * @param o (Path*)
 * @return (bool)
 */
static bool g_outline(Font* f, u32 gid, Path* o) {
    if (gid >= 128 || !glyphs[gid].verbs.n)
        return false;
    path_append(o, &glyphs[gid], MAT_ID);
    return true;
}

/**
 * Read outlines and advances from a file, or make stand-in letters without one.
 * @param file (const char*)
 * @return (void)
 */
static void load_font(const char* file) {
    Buf b = {0};
    for (int i = 33; i < 127; i++)
        adv[i] = 0.55f;
    adv[32] = 0.3f;
    if (!file || !file_read(file, &b)) {
        for (int i = 33; i < 127; i++) {
            if (i & 1) {
                path_arc(&glyphs[i], 0.25f, -0.25f, 0.24f, 0.26f, 0, 0, 7, false);
                path_arc(&glyphs[i], 0.25f, -0.25f, 0.15f, 0.18f, 0, 7, 0, true);
            } else
                path_rect(&glyphs[i], (Rect){0.1f, -0.7f, 0.09f, 0.7f});
        }
        return;
    }
    for (char *p = b.p, *e = b.p + b.n; p < e;) {
        char* nl = memchr(p, '\n', (size_t)(e - p));
        if (!nl)
            break;
        *nl     = 0;
        int cp  = atoi(p);
        char* q = strchr(p, ' ');
        if (cp > 0 && cp < 128 && q) {
            adv[cp] = strtof(q + 1, &q);
            path_svg(&glyphs[cp], str_c(q));
        }
        p = nl + 1;
    }
    buf_free(&b);
}

/**
 * Draw a string of test letters from a baseline point.
 * @param c (Canvas*)
 * @param x (f32)
 * @param y (f32)
 * @param size (f32)
 * @param s (const char*)
 * @param p (const Paint*)
 * @param bold (f32)
 * @param skew (f32)
 * @return (void)
 */
static void text(Canvas* c, f32 x, f32 y, f32 size, const char* s, const Paint* p, f32 bold,
                 f32 skew) {
    GlyphPos g[256];
    int n = 0;
    for (; *s && n < 256; s++) {
        g[n++] = (GlyphPos){(u8)*s, x, y};
        x += adv[(u8)*s & 127] * size;
    }
    canvas_draw_glyphs(c, (Font*)glyphs, size, g, n, p, bold, skew);
}

/**
 * Convert 0xRRGGBB to an opaque color.
 * @param v (u32)
 * @return (Color)
 */
static Color rgb(u32 v) {
    return (Color){(f32)(v >> 16 & 255) / 255, (f32)(v >> 8 & 255) / 255, (f32)(v & 255) / 255, 1};
}

/**
 * Return a solid paint from 0xRRGGBB.
 * @param v (u32)
 * @return (Paint)
 */
static Paint solid(u32 v) { return paint_color(rgb(v)); }

/**
 * Return a test picture with detail at every scale, to judge resampling.
 * @param w (int)
 * @param h (int)
 * @return (Surface*)
 */
static Surface* photo(int w, int h) {
    Surface* s = surface_new(w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            f32 u = (f32)x / (f32)w - 0.5f, v = (f32)y / (f32)h - 0.5f, r = u * u + v * v,
                z = 0.5f + 0.5f * cosf(r * (f32)w * 2.2f);
            u32 a = (u32)(z * 255), b = (u32)((u + 0.5f) * 255), g = (u32)((v + 0.5f) * 255);
            s->px[y * w + x] = 0xFF000000 | a << 16 | (a + g) / 2 << 8 | b;
        }
    return s;
}

/**
 * Draw four cards with shadows and small text, and light text on dark.
 * @param c (Canvas*)
 * @return (void)
 */
static void scene_cards(Canvas* c) {
    Paint white = solid(0xFFFFFF), ink = solid(0x111111), blue = solid(0x2563EB);
    f32 r12[8] = {12, 12, 12, 12, 12, 12, 12, 12}, mix[8] = {40, 20, 4, 4, 30, 30, 0, 0};
    for (int i = 0; i < 4; i++) {
        Rect r = {20 + (f32)i * 150, 20, 130, 90};
        Path p = {0};
        path_rrect(&p, r, i == 2 ? mix : r12);
        Color sh = rgb(0);
        sh.a     = 0.35f;
        if (i < 3)
            canvas_draw_shadow(c, (Rect){r.x, r.y + 4, r.w, r.h}, i == 2 ? mix : r12,
                               (f32[]){3, 10, 6}[i], sh, &p, false);
        canvas_fill_path(c, &p, false, &white);
        if (i == 3) {
            canvas_save(c);
            canvas_clip_path(c, &p, false);
            canvas_draw_shadow(c, r, r12, 8, rgb(0x2563EB), NULL, true);
            canvas_restore(c);
        }
        canvas_stroke_path(c, &p, &(Stroke){.width = 1, .miter = 10},
                           &(Paint){.kind = PAINT_COLOR, .color = {0, 0, 0, 0.12f}, .xf = MAT_ID});
        path_free(&p);
    }
    text(c, 34, 60, 16, "Card title", &ink, 0, 0);
    text(c, 34, 82, 12, "The quick brown fox", &ink, 0, 0);
    text(c, 184, 60, 16, "Bold", &ink, 0.035f, 0);
    text(c, 184, 82, 14, "Slanted text", &blue, 0, 0.21f);
    text(c, 334, 60, 11, "Hamburgefonstiv 11px", &ink, 0, 0);
    text(c, 334, 78, 9, "Hamburgefonstiv 9px small", &ink, 0, 0);
    canvas_fill_rect(c, (Rect){640, 20, 340, 90}, &ink);
    text(c, 655, 45, 14, "Light on dark: the quick brown fox jumps over", &white, 0, 0);
    text(c, 655, 65, 11, "Light on dark: the quick brown fox jumps over the lazy dog", &white, 0,
         0);
    text(c, 655, 95, 24, "Aa Bb Gg 123", &white, 0, 0);
}

/**
 * Draw every join and cap, dashes, a fan of thin lines and filled SVG paths.
 * @param c (Canvas*)
 * @return (void)
 */
static void scene_strokes(Canvas* c) {
    Paint ink = solid(0x111111), blue = solid(0x2563EB);
    f32 r12[8] = {12, 12, 12, 12, 12, 12, 12, 12};
    for (int j = 0; j < 3; j++) {
        Path p = {0};
        f32 x  = 30 + (f32)j * 110;
        path_move(&p, x, 200);
        path_line(&p, x + 35, 140);
        path_line(&p, x + 70, 200);
        path_cubic(&p, x + 90, 120, x + 10, 230, x + 20, 150);
        canvas_stroke_path(
            c, &p, &(Stroke){.width = 12, .miter = 10, .cap = (u8)j, .join = (u8)j},
            &(Paint){.kind = PAINT_COLOR, .color = {0.1f, 0.3f, 0.9f, 0.5f}, .xf = MAT_ID});
        canvas_stroke_path(c, &p, &(Stroke){.width = 1}, &ink);
        path_free(&p);
    }
    Path d = {0};
    path_rrect(&d, (Rect){360, 140, 120, 70}, r12);
    canvas_stroke_path(c, &d, &(Stroke){.width = 3, .dash = (f32[]){9, 5}, .ndash = 2}, &blue);
    d.verbs.n = d.pts.n = 0;
    path_arc(&d, 420, 175, 40, 22, 0.3f, 0, 7, false);
    path_close(&d);
    canvas_stroke_path(
        c, &d, &(Stroke){.width = 5, .cap = CAP_ROUND, .dash = (f32[]){0, 9}, .ndash = 2}, &ink);

    for (int i = 0; i < 24; i++) {
        f32 a     = (f32)i * (f32)M_PI / 12;
        d.verbs.n = d.pts.n = 0;
        path_move(&d, 550 + 6 * cosf(a), 175 + 6 * sinf(a));
        path_line(&d, 550 + 42 * cosf(a), 175 + 42 * sinf(a));
        canvas_stroke_path(c, &d, &(Stroke){.width = 1}, &ink);
    }
    d.verbs.n = d.pts.n = 0;
    path_svg(&d, S("M650 130l18 55-47-34h58l-47 34z M720 130a40 40 0 1 0 40 40h-40z M770 140q30-20 "
                   "60 0t60 0v50q-30 20-60 0t-60 0z"));
    canvas_fill_path(c, &d, true, &blue);
    path_free(&d);
}

/**
 * Draw each gradient kind, repeating and hard stops, and text filled with a gradient.
 * @param c (Canvas*)
 * @return (void)
 */
static void scene_gradients(Canvas* c) {
    GradStop rb[]   = {{0, rgb(0xFF0080)}, {0.5f, rgb(0xFFCC00)}, {1, rgb(0x00C2FF)}},
             fade[] = {{0, rgb(0x7C3AED)}, {1, {0.5f, 0.2f, 0.9f, 0}}},
             st[]   = {{0, rgb(0xEEEEEE)},
                       {0.5f, rgb(0xEEEEEE)},
                       {0.5f, rgb(0xCC3333)},
                       {1, rgb(0xCC3333)}};
    Paint g         = {.kind   = PAINT_LINEAR,
                       .p0     = {20, 230},
                       .p1     = {150, 330},
                       .stops  = rb,
                       .nstops = 3,
                       .xf     = MAT_ID};
    canvas_fill_rect(c, (Rect){20, 230, 130, 100}, &g);
    g = (Paint){
        .kind = PAINT_RADIAL, .r1 = 50, .stops = rb, .nstops = 3, .xf = {1.3f, 0, 0, 1, 235, 280}};
    canvas_fill_rect(c, (Rect){170, 230, 130, 100}, &g);
    g = (Paint){.kind = PAINT_CONIC, .p0 = {385, 280}, .stops = rb, .nstops = 3, .xf = MAT_ID};
    canvas_fill_rect(c, (Rect){320, 230, 130, 100}, &g);
    g = (Paint){.kind   = PAINT_LINEAR,
                .p1     = {10, 10},
                .stops  = st,
                .nstops = 4,
                .repeat = true,
                .xf     = {1, 0, 0, 1, 470, 230}};
    canvas_fill_rect(c, (Rect){470, 230, 130, 100}, &g);
    g = (Paint){.kind   = PAINT_RADIAL,
                .p0     = {655, 280},
                .r0     = 10,
                .p1     = {710, 280},
                .r1     = 35,
                .stops  = fade,
                .nstops = 2,
                .xf     = MAT_ID};
    canvas_fill_rect(c, (Rect){620, 230, 130, 100}, &g);
    text(c, 770, 300, 60, "Gradient",
         &(Paint){.kind   = PAINT_LINEAR,
                  .p0     = {770, 0},
                  .p1     = {980, 0},
                  .stops  = rb,
                  .nstops = 3,
                  .xf     = MAT_ID},
         0, 0);
}

/**
 * Draw an image reduced, reduced by nearest, enlarged, rotated and tiled.
 * @param c (Canvas*)
 * @param img (Surface*)
 * @return (void)
 */
static void scene_images(Canvas* c, Surface* img) {
    canvas_draw_image(c, img, (Rect){0, 0, (f32)img->w, (f32)img->h}, (Rect){20, 350, 130, 100},
                      true);
    canvas_draw_image(c, img, (Rect){0, 0, (f32)img->w, (f32)img->h}, (Rect){170, 350, 130, 100},
                      false);
    canvas_draw_image(c, img, (Rect){400, 300, 13, 10}, (Rect){320, 350, 130, 100}, true);
    canvas_save(c);
    canvas_concat(c, (Mat){0.94f, 0.34f, -0.34f, 0.94f, 500, 345});
    canvas_draw_image(c, img, (Rect){0, 0, (f32)img->w, (f32)img->h}, (Rect){0, 0, 100, 80}, true);
    canvas_restore(c);
    Paint g = {.kind   = PAINT_IMAGE,
               .image  = img,
               .tile_x = true,
               .tile_y = true,
               .smooth = true,
               .xf     = {0.04f, 0, 0, 0.04f, 620, 350}};
    canvas_fill_rect(c, (Rect){620, 350, 130, 100}, &g);
}

/**
 * Draw rotated text, and text behind a blurred backdrop.
 * @param c (Canvas*)
 * @return (void)
 */
static void scene_rotation_and_backdrop(Canvas* c) {
    Paint white = solid(0xFFFFFF), ink = solid(0x111111), blue = solid(0x2563EB);
    canvas_save(c);
    canvas_concat(c, (Mat){0.97f, -0.24f, 0.24f, 0.97f, 775, 450});
    text(c, 0, 0, 20, "Rotated text 20px", &ink, 0, 0);
    canvas_restore(c);
    canvas_fill_rect(c, (Rect){770, 340, 210, 30}, &blue);
    text(c, 775, 362, 20, "Behind frosted glass", &white, 0, 0);
    canvas_push_backdrop(c, (Rect){870, 330, 90, 50}, &(Filter){.kind = FILTER_BLUR, .v = {4, 4}},
                         1);
}

/**
 * Draw a swatch for each blend mode, each in an isolated group.
 * @param c (Canvas*)
 * @return (void)
 */
static void scene_blends(Canvas* c) {
    GradStop rb[] = {{0, rgb(0xFF0080)}, {0.5f, rgb(0xFFCC00)}, {1, rgb(0x00C2FF)}};
    for (int m = BLEND_MULTIPLY; m <= BLEND_LUMINOSITY; m++) {
        f32 x   = 20 + (f32)(m - BLEND_MULTIPLY) * 64;
        Paint g = {.kind   = PAINT_LINEAR,
                   .p0     = {x, 0},
                   .p1     = {x + 56, 0},
                   .stops  = rb,
                   .nstops = 3,
                   .xf     = MAT_ID};
        canvas_fill_rect(c, (Rect){x, 470, 56, 56}, &g);
        canvas_push_layer(c, (Rect){x, 470, 56, 56}, 1, (Blend)m, NULL, 0);
        GradStop gs[] = {{0, {0, 0, 0, 1}}, {0.5f, {0.2f, 0.7f, 0.5f, 1}}, {1, {1, 1, 1, 1}}};
        g             = (Paint){.kind   = PAINT_LINEAR,
                                .p0     = {0, 470},
                                .p1     = {0, 526},
                                .stops  = gs,
                                .nstops = 3,
                                .xf     = MAT_ID};
        canvas_fill_rect(c, (Rect){x + 8, 470, 40, 56}, &g);
        canvas_pop_layer(c);
    }
}

/**
 * Draw layers with blur, drop shadow and grayscale filters, and a masked layer.
 * @param c (Canvas*)
 * @param img (Surface*) the mask
 * @return (void)
 */
static void scene_filters(Canvas* c, Surface* img) {
    Paint blue  = solid(0x2563EB);
    Filter f[3] = {
        {.kind = FILTER_BLUR, .v = {3, 3}},
        {.kind = FILTER_DROP_SHADOW, .v = {5, 5, 3}, .color = {0, 0, 0, 0.6f}},
        {.kind = FILTER_MATRIX, .v = {0.21f, 0.72f, 0.07f, 0, 0, 0.21f, 0.72f, 0.07f, 0, 0,
                                      0.21f, 0.72f, 0.07f, 0, 0, 0,     0,     0,     1, 0}}};
    for (int i = 0; i < 4; i++) {
        f32 x  = 20 + (f32)i * 150;
        Rect r = {x, 545, 130, 80};
        canvas_push_layer(c, r, 1, BLEND_SRC_OVER, i < 3 ? &f[i] : NULL, i < 3);
        text(c, x + 5, 605, 48, "Filter", &blue, 0, 0);
        canvas_fill_rect(c, (Rect){x + 100, 550, 20, 20},
                         &(Paint){.kind = PAINT_COLOR, .color = {1, 0.4f, 0, 1}, .xf = MAT_ID});
        if (i < 3)
            canvas_pop_layer(c);
        else
            canvas_pop_layer_masked(c, img, r, true);
    }
}

/**
 * Draw shadows, text, joins, gradients, images, blends and filters on one canvas.
 * @param c (Canvas*)
 * @param img (Surface*)
 * @return (void)
 */
static void scene(Canvas* c, Surface* img) {
    canvas_clear(c, rgb(0xF4F4F5));
    scene_cards(c);
    scene_strokes(c);
    scene_gradients(c);
    scene_images(c, img);
    scene_rotation_and_backdrop(c);
    scene_blends(c);
    scene_filters(c, img);
}

/**
 * Print the best time of a drawing function, and its rate in millions of units a second.
 * @param name (const char*)
 * @param reps (int)
 * @param units (f64)
 * @param unit (const char*)
 * @param fn (void (*)(Canvas*, void*))
 * @param c (Canvas*)
 * @param arg (void*)
 * @return (void)
 */
static void bench(const char* name, int reps, f64 units, const char* unit,
                  void (*fn)(Canvas*, void*), Canvas* c, void* arg) {
    f64 best = 1e30;
    for (int i = 0; i < reps; i++) {
        f64 t = now_ms();
        fn(c, arg);
        best = MIN(best, now_ms() - t);
    }
    printf("  %-34s %8.3f ms  %9.1f %s\n", name, best, units / best / 1000, unit);
}

static const Rect FULL = {0, 0, 1920, 1080};

/**
 * Fill the whole surface.
 * @param c (Canvas*)
 * @param p (void*)
 * @return (void)
 */
static void b_fill(Canvas* c, void* p) { canvas_fill_rect(c, FULL, p); }

/**
 * Fill an ellipse as large as the surface.
 * @param c (Canvas*)
 * @param p (void*)
 * @return (void)
 */
static void b_path(Canvas* c, void* p) {
    Path q = {0};
    path_arc(&q, 960, 540, 900, 530, 0, 0, 7, false);
    canvas_fill_path(c, &q, false, p);
    path_free(&q);
}

/**
 * Draw a rectangle through a layer with an optional filter.
 * @param c (Canvas*)
 * @param f (void*)
 * @return (void)
 */
static void b_layer(Canvas* c, void* f) {
    canvas_push_layer(c, FULL, 0.9f, BLEND_SRC_OVER, f, f != NULL);
    canvas_fill_rect(c, (Rect){100, 100, 1720, 880},
                     &(Paint){.kind = PAINT_COLOR, .color = {0, 0, 1, 1}, .xf = MAT_ID});
    canvas_pop_layer(c);
}

/**
 * Draw 100 shadows of rounded boxes; the argument is the blur radius.
 * @param c (Canvas*)
 * @param p (void*)
 * @return (void)
 */
static void b_shadow(Canvas* c, void* p) {
    f32 r[8] = {8, 8, 8, 8, 8, 8, 8, 8};
    for (int i = 0; i < 100; i++)
        canvas_draw_shadow(c, (Rect){20 + (f32)(i % 10) * 180, 20 + (f32)(i / 10) * 100, 150, 80},
                           r, *(f32*)p, (Color){0, 0, 0, 0.3f}, NULL, false);
}

/**
 * Scale an image to the whole surface.
 * @param c (Canvas*)
 * @param p (void*)
 * @return (void)
 */
static void b_image(Canvas* c, void* p) {
    Surface* s = p;
    canvas_draw_image(c, s, (Rect){0, 0, (f32)s->w, (f32)s->h}, FULL, true);
}

/**
 * Draw 10,000 glyphs.
 * @param c (Canvas*)
 * @param p (void*)
 * @return (void)
 */
static void b_glyphs(Canvas* c, void* p) {
    static GlyphPos g[10000];
    for (int i = 0; i < 10000; i++)
        g[i] = (GlyphPos){33 + (u32)(i * 7 % 94), (f32)(i % 200) * 9.37f, 20 + (f32)(i / 200) * 21};
    canvas_draw_glyphs(c, (Font*)glyphs, 16, g, 10000, p, 0, 0);
}

/**
 * Draw the scene; GFX_DUMP saves it, and GFX_BENCH measures throughput.
 * @return (int)
 */
int main(void) {
    gfx_set_glyph_source(&(GlyphSource){.outline = g_outline});
    load_font(getenv("GFX_FONT"));
    Surface *s = surface_new(1000, 640), *img = photo(1040, 800);
    Canvas* c = canvas_new(s);
    scene(c, img);
    CHECK(s->px[0] == 0xFFF4F4F5);
    const char* dir = getenv("GFX_DUMP");
    if (dir) {
        Buf b = {0};
        buf_printf(&b, "%s/scene.png", dir);
        buf_putc(&b, 0);
        png_dump(s, b.p);
        buf_free(&b);
    }
    canvas_free(c);
    if (getenv("GFX_BENCH")) {
        Surface *t = surface_new(1920, 1080), *big = photo(4000, 3000);
        c              = canvas_new(t);
        f64 px         = 1920 * 1080;
        const char* mp = "Mpx/s";
        GradStop gs[]  = {{0, rgb(0xFF0080)}, {0.4f, rgb(0xFFCC00)}, {1, rgb(0x00C2FF)}};
        Paint op       = solid(0x336699),
              tr       = {.kind = PAINT_COLOR, .color = {1, 0, 0, 0.5f}, .xf = MAT_ID},
              lin      = {.kind   = PAINT_LINEAR,
                          .p1     = {1920, 1080},
                          .stops  = gs,
                          .nstops = 3,
                          .xf     = MAT_ID},
              rad = lin, con = lin;
        rad.kind = PAINT_RADIAL;
        rad.p0 = rad.p1 = (Point){960, 540};
        rad.r1          = 900;
        con.kind        = PAINT_CONIC;
        con.p0          = (Point){960, 540};
        bench("fill opaque 1080p", 20, px, mp, b_fill, c, &op);
        bench("fill translucent", 20, px, mp, b_fill, c, &tr);
        bench("ellipse path", 20, M_PI * 900 * 530, mp, b_path, c, &op);
        bench("linear gradient", 20, px, mp, b_fill, c, &lin);
        bench("radial gradient", 20, px, mp, b_fill, c, &rad);
        bench("conic gradient", 20, px, mp, b_fill, c, &con);
        canvas_set_blend(c, BLEND_MULTIPLY);
        bench("multiply blend", 10, px, mp, b_fill, c, &lin);
        canvas_set_blend(c, BLEND_SRC_OVER);
        bench("layer with opacity", 10, px, mp, b_layer, c, NULL);
        static const f32 sg[] = {1, 4, 10, 20, 60};
        for (int i = 0; i < 5; i++) {
            char nm[40];
            snprintf(nm, sizeof nm, "layer blur sigma %g", (f64)sg[i]);
            bench(nm, 5, px, mp, b_layer, c, &(Filter){.kind = FILTER_BLUR, .v = {sg[i], sg[i]}});
        }
        bench("100 box shadows sigma 4", 10, 1e5, "Kshadow/s", b_shadow, c, &(f32){4});
        bench("100 box shadows sigma 20", 10, 1e5, "Kshadow/s", b_shadow, c, &(f32){20});
        bench("image 1040x800 enlarged to 1080p", 5, px, mp, b_image, c, img);
        bench("image 12 Mpx reduced to 1080p", 5, px, mp, b_image, c, big);
        surface_freeze(big);
        bench("same, frozen", 5, px, mp, b_image, c, big);
        bench("10k glyphs 16px, cached", 20, 10000, "Mglyph/s", b_glyphs, c, &op);
        gfx_drop_font((Font*)glyphs);
        bench("10k glyphs, cold cache", 1, 10000, "Mglyph/s", b_glyphs, c, &op);
        canvas_free(c);
        surface_free(t);
        surface_free(big);
    }
    gfx_drop_font((Font*)glyphs);
    for (int i = 0; i < 128; i++)
        path_free(&glyphs[i]);
    surface_free(s);
    surface_free(img);
    TEST_DONE();
}
