#include "../../src/gfx/internal.h"
#include "../test.h"
#include <pthread.h>

enum { W = 700, LOW = 560, TALL = 1300 };

static u32 g_rnd;
static int H = LOW;
static Surface* g_photos[4];

/**
 * Return a pseudo-random number from a up to b.
 * @param a (f32)
 * @param b (f32)
 * @return (f32)
 */
static f32 rnd(f32 a, f32 b) {
    g_rnd ^= g_rnd << 13;
    g_rnd ^= g_rnd >> 17;
    g_rnd ^= g_rnd << 5;
    return a + (b - a) * (f32)(g_rnd & 0xFFFFFF) / 16777216.f;
}

/**
 * Return a pseudo-random index below n.
 * @param n (int)
 * @return (int)
 */
static int pick(int n) { return (int)rnd(0, (f32)n); }

/**
 * Return a random colour, opaque every other time.
 * @return (Color)
 */
static Color any_color(void) {
    Color c = {rnd(0, 1), rnd(0, 1), rnd(0, 1), 1};
    if (pick(2))
        c.a = rnd(0, 1);
    return c;
}

/**
 * Return a random rect that is on the canvas for the most part, on whole pixels sometimes.
 * @return (Rect)
 */
static Rect any_rect(void) {
    Rect r = {rnd(-80, W), rnd(-80, H), rnd(1, 400), rnd(1, 400)};
    if (pick(2))
        r = (Rect){floorf(r.x), floorf(r.y), ceilf(r.w), ceilf(r.h)};
    return r;
}

/**
 * Append a random rounded rect, ellipse or curve.
 * @param p (Path*)
 * @return (void)
 */
static void any_path(Path* p) {
    const Rect r = any_rect();
    f32 q[8];
    for (int i = 0; i < 8; i++)
        q[i] = rnd(0, 40);
    switch (pick(3)) {
    case 0:
        path_rrect(p, r, q);
        break;
    case 1:
        path_arc(p, r.x, r.y, r.w / 2, r.h / 2, rnd(0, 3), 0, 7, false);
        break;
    default:
        path_move(p, r.x, r.y);
        path_cubic(p, rnd(-900, 900), rnd(-900, 900), rnd(0, W), rnd(0, H), r.x + r.w, r.y + r.h);
        path_quad(p, rnd(0, W), rnd(0, H), rnd(0, W), rnd(0, H));
    }
}

/**
 * Return a new surface with a random pattern, frozen sometimes.
 * @return (Surface*)
 */
static Surface* any_surface(void) {
    Surface* s  = surface_new(20 + pick(300), 20 + pick(300));
    const u32 a = (u32)rnd(1, 9), b = (u32)rnd(1, 9), see = pick(2) ? 255 : (u32)pick(256);
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++)
            s->px[y * s->stride + x] = px_scale(0xFF000000 | ((u32)x * a & 255) << 16 |
                                                    ((u32)y * b & 255) << 8 | ((u32)x & 255),
                                                see);
    if (pick(2))
        surface_freeze(s);
    return s;
}

/**
 * Return a random paint; stops must hold 3 and *own is to be freed after drawing.
 * @param stops (GradStop*)
 * @param own (Surface**)
 * @return (Paint)
 */
static Paint any_paint(GradStop* stops, Surface** own) {
    Paint p = paint_color(any_color());
    p.kind  = (PaintKind)pick(5);
    for (int i = 0; i < 3; i++)
        stops[i] = (GradStop){(f32)i / 2, any_color()};
    p.stops  = stops;
    p.nstops = 3;
    p.repeat = pick(2);
    p.p0     = (Point){rnd(0, W), rnd(0, H)};
    p.p1     = pick(3) ? (Point){rnd(0, W), rnd(0, H)} : (Point){p.p0.x, rnd(0, H)};
    p.r1     = p.kind == PAINT_CONIC ? 0 : rnd(1, 300);
    if (p.kind == PAINT_IMAGE) {
        *own     = any_surface();
        p.image  = pick(2) ? g_photos[pick(4)] : *own;
        p.tile_x = pick(2);
        p.tile_y = pick(2);
        p.smooth = pick(4);
        p.xf     = (Mat){rnd(0.1f, 2), 0, 0, rnd(0.1f, 2), rnd(0, W), rnd(0, H)};
        if (!pick(3))
            p.xf.b = rnd(-1, 1);
    }
    return p;
}

/**
 * Return a random filter.
 * @return (Filter)
 */
static Filter any_filter(void) {
    Filter f = {.kind = pick(3), .color = any_color()};
    if (f.kind == FILTER_MATRIX)
        for (int i = 0; i < 20; i++)
            f.v[i] = rnd(-0.4f, 1) * (i % 5 == 4 ? 0.2f : 1);
    else
        for (int i = 0; i < 3; i++)
            f.v[i] = pick(3) ? rnd(0, 6) : rnd(0, 60);
    return f;
}

/**
 * Append the outline of a stand-in glyph (GlyphSource.outline).
 * @param f (Font*)
 * @param gid (u32)
 * @param o (Path*)
 * @return (bool)
 */
static bool outline(Font* f, u32 gid, Path* o) {
    path_arc(o, 0.25f, -0.3f, 0.1f + 0.01f * (f32)(gid % 20), 0.3f, 0, 0, 7, false);
    return gid != 3;
}

/**
 * Split some glyphs in coloured layers (GlyphSource.color_layers).
 * @param f (Font*)
 * @param gid (u32)
 * @param gids (u32*)
 * @param cols (Color*)
 * @param fg (bool*)
 * @param max (int)
 * @return (int)
 */
static int color_layers(Font* f, u32 gid, u32* gids, Color* cols, bool* fg, int max) {
    if (gid % 7)
        return 0;
    gids[0] = 1;
    cols[0] = (Color){1, 0, 0, 0.5f};
    gids[1] = 2;
    fg[1]   = true;
    return 2;
}

/**
 * Draw one random thing.
 * @param c (Canvas*)
 * @return (void)
 */
static void draw_any(Canvas* c) {
    GradStop stops[3];
    Surface* own = NULL;
    Path a = {0}, b = {0};
    const Paint pt = any_paint(stops, &own);
    any_path(&a);
    any_path(&b);
    const Rect r = any_rect();
    f32 q[8];
    for (int i = 0; i < 8; i++)
        q[i] = rnd(0, 30);
    switch (pick(8)) {
    case 0:
        canvas_fill_rect(c, r, &pt);
        break;
    case 1:
        canvas_fill_path(c, &a, pick(2), &pt);
        break;
    case 2:
        canvas_stroke_path(c, &a,
                           &(Stroke){.width = rnd(0.5f, 20), .miter = 4, .join = (u8)pick(3)}, &pt);
        break;
    case 3: {
        Surface *s = any_surface(), *img = pick(2) ? g_photos[pick(4)] : s;
        canvas_draw_image(c, img, (Rect){0, 0, (f32)img->w, (f32)img->h}, r, pick(4));
        surface_free(s);
        break;
    }
    case 4:
        canvas_draw_shadow(c, r, pick(3) ? q : NULL, rnd(0, 40), any_color(), pick(2) ? &a : NULL,
                           pick(2));
        break;
    case 5:
        canvas_draw_path_shadow(c, &a, rnd(0, 40), any_color(), pick(2) ? &b : NULL, pick(2));
        break;
    default: {
        GlyphPos g[40];
        for (int i = 0; i < 40; i++)
            g[i] = (GlyphPos){(u32)pick(30), r.x + 9.3f * (f32)i, r.y + (f32)(i % 3)};
        canvas_draw_glyphs(c, NULL, pick(9) ? rnd(6, 40) : 300, g, 40, &pt, pick(2) ? 0.03f : 0, 0);
    }
    }
    surface_free(own);
    path_free(&a);
    path_free(&b);
}

/**
 * Change the state or the layers in a random way; open is the number of layers.
 * @param c (Canvas*)
 * @param open (int*)
 * @return (void)
 */
static void change_any(Canvas* c, int* open) {
    const Rect r = any_rect();
    Filter f[2]  = {any_filter(), any_filter()};
    switch (pick(9)) {
    case 0:
        canvas_clip_rect(c, r);
        break;
    case 1: {
        Path p = {0};
        any_path(&p);
        canvas_clip_path(c, &p, pick(2));
        path_free(&p);
        break;
    }
    case 2:
        canvas_concat(c, (Mat){rnd(0.5f, 1.5f), 0, 0, rnd(0.5f, 1.5f), rnd(-40, 40), rnd(-40, 40)});
        break;
    case 3:
        if (!pick(4))
            canvas_concat(c, (Mat){0.9f, rnd(-0.4f, 0.4f), rnd(-0.4f, 0.4f), 0.9f, 0, 0});
        break;
    case 4:
        canvas_set_blend(c, pick(2) ? BLEND_SRC_OVER : (Blend)pick(BLEND_LUMINOSITY + 1));
        canvas_set_alpha(c, pick(2) ? 1 : rnd(0, 1));
        break;
    case 5:
        if (*open < 4) {
            canvas_push_layer(c, r, rnd(0, 1.5f), pick(3) ? BLEND_SRC_OVER : (Blend)pick(27), f,
                              pick(3));
            ++*open;
        }
        break;
    case 6:
        if (pick(4))
            canvas_push_backdrop(c, r, f, 1);
        else
            canvas_draw_backdrop(c, pick(3), r, f, 1);
        break;
    case 7: {
        Rect at;
        Surface* s = pick(4) ? NULL : canvas_copy_backdrop(c, pick(3), r, &at);
        if (s)
            canvas_draw_image(c, s, (Rect){0, 0, (f32)s->w, (f32)s->h}, r, false);
        surface_free(s);
        break;
    }
    default:
        if (*open > 0) {
            Surface* s = pick(3) ? NULL : any_surface();
            canvas_pop_layer_masked(c, s, r, pick(2));
            surface_free(s);
            --*open;
        }
    }
}

/**
 * Choose the tone of what is drawn next, by what is already there most of the time.
 * @param c (Canvas*)
 * @return (void)
 */
static void any_tone(Canvas* c) {
    static const Tone tones[] = {TONE_KEEP, TONE_GROUND, TONE_ICON, TONE_LINE};
    const int k               = pick(8);
    if (k < 4)
        canvas_retone(c, tones[k]);
    else
        canvas_tone_ink(c, any_rect());
}

/**
 * Draw the scene that belongs to a seed; some are of a light page on a dark ground.
 * @param c (Canvas*)
 * @param seed (u32)
 * @return (void)
 */
static void scene(Canvas* c, u32 seed) {
    g_rnd            = seed;
    int open         = 0;
    Color ground     = any_color();
    const bool toned = seed % 3 == 0;
    if (toned)
        ground.a = 1;
    canvas_clear(c, ground);
    canvas_set_tone(c, toned ? TONE_GROUND : TONE_NONE);
    for (int i = 0; i < 12; i++) {
        canvas_save(c);
        for (int k = pick(8); k > 0; k--) {
            change_any(c, &open);
            if (canvas_tone(c) != TONE_NONE && pick(2))
                any_tone(c);
            if (pick(2))
                draw_any(c);
        }
        while (open > 0 && pick(6)) {
            canvas_pop_layer(c);
            open--;
        }
        canvas_restore(c);
        if (!pick(8)) {
            const Paint p = paint_color((Color){0.9f, 0.9f, 0.8f, 1});
            canvas_fill_rect(c, (Rect){-1000, -1000, 4000, 4000}, &p);
        }
    }
    while (open-- > 0)
        canvas_pop_layer(c);
}

/**
 * Free two pictures and tell whether they were the same; prints the first pixel that differs.
 * @param a (Surface*)
 * @param b (Surface*) the recorded one
 * @param what (u32) the seed, or which scene
 * @return (bool)
 */
static bool agree(Surface* a, Surface* b, u32 what) {
    size_t bad = 0, first = 0;
    for (size_t i = (size_t)(a->w * a->h); i-- > 0;)
        if (a->px[i] != b->px[i]) {
            first = i;
            bad++;
        }
    if (bad)
        printf("seed %u: %zu pixels differ, first at %zu,%zu: %08x, recorded %08x\n", what, bad,
               first % W, first / W, a->px[first], b->px[first]);
    surface_free(a);
    surface_free(b);
    return !bad;
}

/**
 * Compare three recorded frames of a scene, which keep images as resampled, with a plain one; for
 * some seeds only in a part of the target.
 * @param seed (u32)
 * @return (bool)
 */
static bool same(u32 seed) {
    const Rect parts[] = {
        {0, 0, W, TALL}, {31, 203, 650, 700}, {0, 777, W, TALL}, {-9, -9, W, 480}};
    const Rect part = parts[seed % 4 ? 0 : seed / 4 % 4];
    H               = seed % 4 ? LOW : TALL;
    Surface *a = surface_new(W, H), *b = surface_new(W, H);
    g_rnd = seed;
    for (size_t i = 0; i < ARRAY_LEN(g_photos); i++)
        surface_freeze(g_photos[i] = any_surface());
    if (seed % 2)
        surface_prescale(g_photos[0], 40 + pick(300), 40 + pick(300));
    Canvas* plain = canvas_new_part(a, part);
    scene(plain, seed);
    canvas_free(plain);
    for (int frame = 0; frame < 3; frame++) {
        Canvas* rec = canvas_new_recorded_part(b, part);
        CHECK(rec->rec);
        scene(rec, seed);
        canvas_free(rec);
    }
    for (size_t i = 0; i < ARRAY_LEN(g_photos); i++)
        surface_free(g_photos[i]);
    return agree(a, b, seed);
}

/**
 * Draw outlines of thousands of edges that cross on every row: rounding may not depend on the order
 * in which a band meets them.
 * @param c (Canvas*)
 * @return (void)
 */
static void tangle(Canvas* c) {
    canvas_clear(c, (Color){1, 1, 1, 1});
    for (int k = 0; k < 12; k++) {
        Path p = {0};
        path_move(&p, rnd(0, W), rnd(0, H));
        for (int i = 0; i < 4000; i++)
            path_line(&p, rnd(-90, W + 90), rnd(-90, H + 90));
        const Paint ink = paint_color((Color){rnd(0, 1), rnd(0, 1), rnd(0, 1), 0.5f});
        canvas_fill_path(c, &p, k % 2, &ink);
        path_free(&p);
    }
}

/**
 * Draw from surfaces of 200 MB in all, each freed at once, with a clip and a layer around them: the
 * recorder may not keep them all, and goes on in the same state after it has played some.
 * @param c (Canvas*)
 * @return (void)
 */
static void heavy(Canvas* c) {
    canvas_clear(c, (Color){1, 1, 1, 1});
    canvas_save(c);
    canvas_clip_rect(c, (Rect){10, 10, W - 20, (f32)H - 20});
    canvas_push_layer(c, (Rect){0, 0, W, (f32)H}, 0.7f, BLEND_SRC_OVER, NULL, 0);
    for (int i = 0; i < 50; i++) {
        Surface* s = surface_new(1000, 1000);
        for (int k = 0; k < 1000 * 1000; k++)
            s->px[k] = px_scale(0xFF000000 | (u32)k * 77, 40);
        canvas_draw_image(c, s, (Rect){0, 0, 1000, 1000}, (Rect){(f32)i, (f32)i * 9, 600, 500},
                          true);
        surface_free(s);
    }
    canvas_pop_layer(c);
    canvas_restore(c);
}

/**
 * Draw large blurs that begin after a backdrop has made the recorder paint: all that is left has to
 * be painted in fewer bands then.
 * @param c (Canvas*)
 * @return (void)
 */
static void late_blurs(Canvas* c) {
    const Filter glass = {.kind = FILTER_BLUR, .v = {4, 4}},
                 wide  = {.kind = FILTER_BLUR, .v = {70, 70}};
    canvas_clear(c, (Color){0.2f, 0.4f, 0.6f, 1});
    canvas_save(c);
    canvas_concat(c, (Mat){1, 0, 0, 1, 3, 5});
    canvas_clip_rect(c, (Rect){20, 0, 600, (f32)H});
    canvas_save(c);
    Path p = {0};
    path_arc(&p, 200, 60, 150, 40, 0, 0, 7, false);
    canvas_clip_path(c, &p, false);
    canvas_draw_backdrop(c, 0, (Rect){0, 0, W, 100}, &glass, 1);
    canvas_restore(c);
    path_free(&p);
    for (int i = 0; i < 3; i++) {
        const Rect r    = {(f32)i * 150, (f32)i * 300, 300, 300};
        const Paint ink = paint_color((Color){1, (f32)i / 2, 0, 1});
        canvas_push_layer(c, r, 1, BLEND_SRC_OVER, &wide, 1);
        canvas_fill_rect(c, r, &ink);
        canvas_pop_layer(c);
    }
    canvas_restore(c);
}

/**
 * Compare a scene painted both ways.
 * @param draw (void (*)(Canvas*))
 * @param what (u32)
 * @return (bool)
 */
static bool both(void (*draw)(Canvas*), u32 what) {
    H          = TALL;
    Surface *a = surface_new(W, H), *b = surface_new(W, H);
    Canvas *plain = canvas_new(a), *rec = canvas_new_recorded(b);
    g_rnd = 99;
    draw(plain);
    canvas_free(plain);
    g_rnd = 99;
    draw(rec);
    canvas_free(rec);
    return agree(a, b, what);
}

/**
 * Read back from a recording canvas before anything was drawn: the target as it was.
 * @return (bool)
 */
static bool reads_target(void) {
    Surface* s = surface_new(W, TALL);
    for (int i = 0; i < W * TALL; i++)
        s->px[i] = 0xFF123456;
    Canvas* c = canvas_new_recorded(s);
    Rect at;
    Surface* t    = canvas_copy_backdrop(c, 0, (Rect){5, 100, 50, 900}, &at);
    const bool ok = t && t->h == 900 && t->px[0] == 0xFF123456 && t->px[900 * 50 - 1] == 0xFF123456;
    surface_free(t);
    canvas_free(c);
    surface_free(s);
    return ok;
}

/**
 * Draw one image on two canvases at once, both meant to record, and free it before either paints.
 * @return (bool)
 */
static bool two_at_once(void) {
    Surface *a = surface_new(W, LOW), *b = surface_new(W, LOW), *s = surface_new(90, 90);
    Canvas *c = canvas_new_recorded(a), *d = canvas_new_recorded(b);
    for (int i = 0; i < 90 * 90; i++)
        s->px[i] = 0xFF224466;
    const Rect all = {0, 0, 90, 90};
    canvas_draw_image(c, s, all, all, true);
    canvas_draw_image(d, s, all, all, true);
    surface_free(s);
    canvas_free(c);
    canvas_free(d);
    return a->px[0] == 0xFF224466 && agree(a, b, 5);
}

/**
 * An image that was scaled before any frame showed it is drawn from that, wherever it lies on whole
 * pixels and through the rounding of a zoomed matrix, and looks like one that was not.
 * @return (bool)
 */
static bool scaled_before(void) {
    bool ok = true;
    for (int i = 0; ok && i < 200; i++) {
        const int w = 1 + pick(400), h = 1 + pick(400);
        Surface *a = surface_new(W, LOW), *b = surface_new(W, LOW), *one = any_surface();
        Surface* two = surface_new(one->w, one->h);
        memcpy(two->px, one->px, (size_t)(one->h * one->stride) * sizeof *one->px);
        surface_freeze(one);
        surface_freeze(two);
        surface_prescale(one, w, h);
        const void* early = one->scaled;
        const f32 zoom    = i % 2 ? 2 : 1.1f;
        const Rect all = {0, 0, (f32)one->w, (f32)one->h}, at = {rnd(-90, W), rnd(-90, LOW), 1, 1};
        for (int k = 0; k < 2; k++) {
            Canvas* c = k ? canvas_new(b) : canvas_new_recorded(a);
            canvas_concat(c, (Mat){zoom, 0, 0, zoom, 0, 0});
            const Rect to      = canvas_snap(c, (Rect){at.x, at.y, (f32)w / zoom, (f32)h / zoom});
            const bool as_said = lroundf(to.w * zoom) == w && lroundf(to.h * zoom) == h;
            canvas_draw_image(c, k ? two : one, all, to, true);
            canvas_free(c);
            ok &= k || !as_said || one->scaled == early;
        }
        ok &= agree(a, b, (u32)i);
        surface_free(one);
        surface_free(two);
    }
    return ok;
}

/**
 * Thread: scale large pictures of its own ahead of time, enough to fill the cache several times.
 * @param arg (void*) unused
 * @return (void*)
 */
static void* scale_many(void* arg) {
    UNUSED(arg);
    for (int i = 0; i < 24; i++) {
        Surface* s = surface_new(600, 400);
        surface_freeze(s);
        surface_prescale(s, 1800 + i, 1200);
        surface_prescale(s, 140, 90 + i);
        surface_free(s);
    }
    return NULL;
}

/**
 * Draw pictures while other threads scale theirs and drive those out of the cache they share.
 * @return (bool) all looks as it does alone
 */
static bool scaled_at_once(void) {
    pthread_t t[4];
    int n   = 0;
    bool ok = true;
    Surface* s[6];
    const Rect to = {3, 4, 501, 333};
    for (size_t i = 0; i < ARRAY_LEN(s); i++)
        s[i] = any_surface();
    while (n < 4 && !pthread_create(&t[n], NULL, scale_many, NULL))
        n++;
    for (int i = 0; ok && i < 60; i++) {
        Surface* one   = s[i % 6];
        const Rect all = {0, 0, (f32)one->w, (f32)one->h};
        Surface* two   = surface_new(one->w, one->h);
        Surface *a = surface_new(W, LOW), *b = surface_new(W, LOW);
        memcpy(two->px, one->px, (size_t)(one->h * one->stride) * sizeof *one->px);
        surface_freeze(one);
        surface_freeze(two);
        for (int k = 0; k < 2; k++) {
            Canvas* c = canvas_new_recorded(k ? b : a);
            canvas_draw_image(c, k ? two : one, all, to, true);
            canvas_free(c);
        }
        surface_free(two);
        ok = agree(a, b, (u32)i);
    }
    while (n)
        pthread_join(t[--n], NULL);
    for (size_t i = 0; i < ARRAY_LEN(s); i++)
        surface_free(s[i]);
    return ok;
}

/**
 * Compare scenes of many seeds, or of the one in SEED. One processor alone never records.
 * @return (int)
 */
int main(void) {
    if (par_width() < 2)
        TEST_DONE();
    const char *seed = getenv("SEED"), *rounds = getenv("ROUNDS");
    const u32 from = seed ? (u32)atoi(seed) : 1, n = seed ? 1 : rounds ? (u32)atoi(rounds) : 60;
    gfx_set_glyph_source(&(GlyphSource){.outline = outline, .color_layers = color_layers});
    int bad = 0;
    for (u32 i = from; i < from + n; i++)
        bad += !same(i * 7919);
    CHECK(bad == 0);
    CHECK(both(tangle, 1));
    CHECK(both(heavy, 2));
    CHECK(both(late_blurs, 3));
    CHECK(reads_target());
    CHECK(two_at_once());
    CHECK(scaled_before());
    CHECK(scaled_at_once());
    TEST_DONE();
}
