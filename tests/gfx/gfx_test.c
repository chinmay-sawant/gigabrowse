#include "../test.h"
#include "../../src/gfx/internal.h"
#include "os.h"

/**
 * Return the pixel at (x, y).
 * @param s (const Surface*)
 * @param x (int)
 * @param y (int)
 * @return (u32)
 */
static u32 at(const Surface* s, int x, int y) {
    return s->px[(size_t)y * (size_t)s->stride + (size_t)x];
}

/**
 * Return the alpha of a premultiplied pixel.
 * @param p (u32)
 * @return (int)
 */
static int A(u32 p) { return (int)(p >> 24); }

/**
 * Return channel k of a pixel: 0 blue, 1 green, 2 red, 3 alpha.
 * @param p (u32)
 * @param k (int)
 * @return (int)
 */
static int ch(u32 p, int k) { return (int)(p >> (8 * k) & 255); }

/**
 * Tell whether two integers differ by at most tol.
 * @param a (int)
 * @param b (int)
 * @param tol (int)
 * @return (bool)
 */
static bool near(int a, int b, int tol) { return abs(a - b) <= tol; }

/**
 * Tell whether all channels of two pixels differ by at most tol.
 * @param a (u32)
 * @param b (u32)
 * @param tol (int)
 * @return (bool)
 */
static bool px_near(u32 a, u32 b, int tol) {
    bool ok = true;
    for (int k = 0; k < 4; k++)
        ok &= near(ch(a, k), ch(b, k), tol);
    return ok;
}

/**
 * Return the total coverage of a surface in pixels.
 * @param s (const Surface*)
 * @return (f64)
 */
static f64 alpha_sum(const Surface* s) {
    f64 t = 0;
    for (int i = 0; i < s->h; i++)
        for (int x = 0; x < s->w; x++)
            t += A(at(s, x, i)) / 255.0;
    return t;
}

/**
 * Clear a surface to transparent.
 * @param s (Surface*)
 * @return (void)
 */
static void wipe(Surface* s) { memset(s->px, 0, (size_t)s->stride * (size_t)s->h * 4); }

static const Color BLACK = {0, 0, 0, 1}, RED = {1, 0, 0, 1}, WHITE = {1, 1, 1, 1};
static u32 rnd_state = 12345;

/**
 * Return a pseudo-random 32-bit number (xorshift).
 * @return (u32)
 */
static u32 rnd(void) {
    rnd_state ^= rnd_state << 13;
    rnd_state ^= rnd_state >> 17;
    rnd_state ^= rnd_state << 5;
    return rnd_state;
}

/**
 * Return a pseudo-random number from a up to b.
 * @param a (f32)
 * @param b (f32)
 * @return (f32)
 */
static f32 rndf(f32 a, f32 b) { return a + (b - a) * (f32)(rnd() & 0xFFFFFF) / 16777216.f; }

/**
 * Return a random premultiplied pixel, fully opaque or transparent in some cases.
 * @return (u32)
 */
static u32 rnd_px(void) {
    u32 a = rnd() & 3 ? rnd() & 255 : (rnd() & 1) * 255;
    return px_scale(rnd() | 0xFF000000, a);
}

/**
 * Every pixel is a valid premultiplied color.
 * @param s (const Surface*)
 * @return (bool)
 */
static bool premul_ok(const Surface* s) {
    for (int i = 0; i < s->w * s->h; i++) {
        u32 p = s->px[i];
        if (ch(p, 0) > A(p) || ch(p, 1) > A(p) || ch(p, 2) > A(p))
            return false;
    }
    return true;
}

/**
 * Check rectangle coverage at pixel fractions, transforms and global alpha.
 * @return (void)
 */
static void test_rects(void) {
    Surface* s = surface_new(40, 30);
    Canvas* c  = canvas_new(s);
    Paint p    = paint_color(RED);
    canvas_fill_rect(c, (Rect){5, 6, 10, 7}, &p);
    bool ok = true;
    for (int y = 0; y < 30; y++)
        for (int x = 0; x < 40; x++)
            ok &= at(s, x, y) == (x >= 5 && x < 15 && y >= 6 && y < 13 ? 0xFFFF0000 : 0);
    CHECK(ok);
    wipe(s);
    canvas_fill_rect(c, (Rect){5.25f, 6.5f, 10, 7}, &p);
    CHECK(A(at(s, 5, 8)) == 191 && A(at(s, 15, 8)) == 64 && A(at(s, 8, 6)) == 128 &&
          A(at(s, 8, 13)) == 128 && A(at(s, 8, 9)) == 255 && A(at(s, 5, 6)) == 96);
    Surface* t = surface_new(40, 30);
    Canvas* d  = canvas_new(t);
    Path q     = {0};
    path_rect(&q, (Rect){5.25f, 6.5f, 10, 7});
    path_move(&q, 30, 1);
    path_line(&q, 30, 1);
    path_line(&q, 30, 1);
    path_close(&q);
    canvas_fill_path(d, &q, false, &p);
    ok = true;
    for (int i = 0; i < 1200; i++)
        ok &= px_near(s->px[i], t->px[i], 1);
    CHECK(ok);
    path_free(&q);
    canvas_free(d);
    surface_free(t);
    wipe(s);
    canvas_set_transform(c, (Mat){2, 0, 0, 2, 1, 1});
    canvas_fill_rect(c, (Rect){1, 1, 3, 3}, &p);
    CHECK(alpha_sum(s) == 36 && at(s, 3, 3) == 0xFFFF0000 && at(s, 8, 8) == 0xFFFF0000 &&
          !at(s, 9, 9));
    wipe(s);
    canvas_set_transform(c, MAT_ID);
    canvas_fill_rect(c, (Rect){3.2f, 3, 0.5f, 1}, &p);
    CHECK(A(at(s, 3, 3)) == 128);
    canvas_set_alpha(c, 0.5f);
    wipe(s);
    canvas_fill_rect(c, (Rect){0, 0, 1, 1}, &p);
    CHECK(at(s, 0, 0) == 0x80800000);
    canvas_free(c);
    surface_free(s);
}

/**
 * Fill a path in black on a cleared surface and return its coverage in pixels.
 * @param s (Surface*)
 * @param c (Canvas*)
 * @param p (const Path*)
 * @param eo (bool)
 * @return (f64)
 */
static f64 path_cov(Surface* s, Canvas* c, const Path* p, bool eo) {
    Paint k = paint_color(BLACK);
    wipe(s);
    canvas_fill_path(c, p, eo, &k);
    return alpha_sum(s);
}

/**
 * Check path areas against geometry, clipped shapes and both fill rules.
 * @return (void)
 */
static void test_coverage(void) {
    Surface* s = surface_new(200, 200);
    Canvas* c  = canvas_new(s);
    Path p     = {0};
    path_arc(&p, 100.3f, 99.7f, 60, 60, 0, 0, 6.2831853f, false);
    CHECK(fabs(path_cov(s, c, &p, false) - M_PI * 3600) < 6);
    path_arc(&p, 100.3f, 99.7f, 30, 30, 0, 0, 6.2831853f, false);
    CHECK(fabs(path_cov(s, c, &p, false) - M_PI * 3600) < 8 &&
          fabs(path_cov(s, c, &p, true) - M_PI * 2700) < 8);
    p.verbs.n = p.pts.n = 0;
    path_move(&p, 10, 10);
    path_line(&p, 190, 50);
    path_line(&p, 60, 180);
    CHECK(fabs(path_cov(s, c, &p, false) - 0.5 * fabs(180.0 * 170 - 50.0 * 40)) < 3);

    p.verbs.n = p.pts.n = 0;
    path_move(&p, 0, 100);
    path_line(&p, 200, 100.5f);
    path_line(&p, 0, 101);
    CHECK(fabs(path_cov(s, c, &p, false) - 100) < 1);
    p.verbs.n = p.pts.n = 0;
    path_move(&p, -1000, -900);
    path_line(&p, 1100, 100);
    path_line(&p, -1000, 1100);
    f64 want = 0;
    for (int y = 0; y < 200; y++)
        for (int i = 0; i < 16; i++) {
            f64 v = y + (i + 0.5) / 16,
                x = v < 100 ? -1000 + (v + 900) * 2.1 : 1100 - (v - 100) * 2.1;
            want += CLAMP(x, 0, 200) / 16;
        }
    CHECK(fabs(path_cov(s, c, &p, false) - want) < 5);

    p.verbs.n = p.pts.n = 0;
    for (int i = 0; i < 5; i++) {
        f64 a = -M_PI / 2 + i * 4 * M_PI / 5;
        if (i)
            path_line(&p, (f32)(100 + 80 * cos(a)), (f32)(100 + 80 * sin(a)));
        else
            path_move(&p, 100, 20);
    }
    path_close(&p);
    path_cov(s, c, &p, false);
    CHECK(A(at(s, 100, 100)) == 255);
    path_cov(s, c, &p, true);
    CHECK(A(at(s, 100, 100)) == 0 && A(at(s, 100, 40)) == 255);

    bool ok = true;
    for (int i = 0; i < 300; i++) {
        f32 v[6];
        for (int k = 0; k < 6; k++)
            v[k] = rndf(1, 199);
        p.verbs.n = p.pts.n = 0;
        path_move(&p, v[0], v[1]);
        path_line(&p, v[2], v[3]);
        path_quad(&p, (v[2] + v[4]) / 2, (v[3] + v[5]) / 2, v[4], v[5]);
        path_cubic(&p, (2 * v[4] + v[0]) / 3, (2 * v[5] + v[1]) / 3, (v[4] + 2 * v[0]) / 3,
                   (v[5] + 2 * v[1]) / 3, v[0], v[1]);
        f64 area =
            0.5 * fabs((f64)(v[2] - v[0]) * (v[5] - v[1]) - (f64)(v[4] - v[0]) * (v[3] - v[1]));
        ok &= fabs(path_cov(s, c, &p, i & 1) - area) < 1.5;
    }
    CHECK(ok);
    path_free(&p);
    canvas_free(c);
    surface_free(s);
}

/**
 * Check stroke areas for caps, joins, dashes, closed paths and tight curves.
 * @return (void)
 */
static void test_stroke(void) {
    Surface* s = surface_new(200, 200);
    Canvas* c  = canvas_new(s);
    Path p     = {0};
    Paint k    = paint_color(BLACK);
#define STROKE(...) (wipe(s), canvas_stroke_path(c, &p, &(Stroke){__VA_ARGS__}, &k), alpha_sum(s))
    path_move(&p, 20, 50);
    path_line(&p, 120, 50);
    CHECK(fabs(STROKE(.width = 10, .miter = 10) - 1000) < 0.01);
    CHECK(fabs(STROKE(.width = 10, .miter = 10, .cap = CAP_SQUARE) - 1100) < 0.01);
    CHECK(fabs(STROKE(.width = 10, .miter = 10, .cap = CAP_ROUND) - 1000 - M_PI * 25) < 0.6);
    CHECK(fabs(STROKE(.width = 10, .miter = 10, .dash = (f32[]){10, 5}, .ndash = 2) - 700) < 0.1);
    CHECK(fabs(STROKE(.width = 10, .miter = 10, .dash = (f32[]){10}, .ndash = 1, .dash_off = -5) -
               500) < 0.1);
    CHECK(fabs(STROKE(.width = 4, .cap = CAP_ROUND, .dash = (f32[]){0, 10}, .ndash = 2) -
               11 * M_PI * 4) < 2.5);
    CHECK(fabs(STROKE(.width = 0.5f) - 50) < 0.6);
    p.verbs.n = p.pts.n = 0;
    path_rect(&p, (Rect){50, 50, 60, 40});
    CHECK(fabs(STROKE(.width = 10, .miter = 10) - (70 * 50 - 50 * 30)) < 0.01);
    CHECK(fabs(STROKE(.width = 10, .join = JOIN_BEVEL) - (2000 - 4 * 12.5)) < 0.2);
    CHECK(fabs(STROKE(.width = 10, .join = JOIN_ROUND) - (2000 - 4 * (25 - M_PI * 25 / 4))) < 0.8);
    CHECK(fabs(STROKE(.width = 10, .miter = 1.1f) - (2000 - 4 * 12.5)) < 0.2);
    CHECK(fabs(STROKE(.width = 10, .miter = 10, .dash = (f32[]){1000}, .ndash = 1) - 2000) < 0.2);
    CHECK(fabs(STROKE(.width = 10, .miter = 10, .dash = (f32[]){20, 180}, .ndash = 2,
                      .dash_off = 10) -
               200) < 0.2);

    p.verbs.n = p.pts.n = 0;
    path_arc(&p, 100, 100, 50, 50, 0, 0, 7, false);
    path_close(&p);
    CHECK(fabs(STROKE(.width = 12) - 2 * M_PI * 50 * 12) < 8);
    p.verbs.n = p.pts.n = 0;
    path_arc(&p, 100, 100, 5, 5, 0, 0, 7, false);
    path_close(&p);
    CHECK(fabs(STROKE(.width = 40) - M_PI * 625) < 5);
    p.verbs.n = p.pts.n = 0;
    path_move(&p, 40, 100);
    path_cubic(&p, 160, 40, 40, 40, 160, 100);
    f64 thin = STROKE(.width = 2);
    CHECK(fabs(thin - 2 * path_length(&p)) < 5);
    p.verbs.n = p.pts.n = 0;
    path_move(&p, 30, 30);
    path_line(&p, 30, 30);
    CHECK(fabs(STROKE(.width = 10, .cap = CAP_ROUND) - M_PI * 25) < 0.5 &&
          fabs(STROKE(.width = 10, .cap = CAP_SQUARE) - 100) < 0.01 && STROKE(.width = 10) == 0);
    p.verbs.n = p.pts.n = 0;
    path_move(&p, 30, 30);
    CHECK(STROKE(.width = 10, .cap = CAP_ROUND) == 0);

    p.verbs.n = p.pts.n = 0;
    path_move(&p, -1e8f, 100);
    path_line(&p, 1e8f, 100);
    f64 t0 = cpu_ms(), sum = STROKE(.width = 2, .dash = (f32[]){4, 4}, .ndash = 2);
    CHECK(fabs(sum - 200) < 20 && cpu_ms() - t0 < 50);

    p.verbs.n = p.pts.n = 0;
    for (int i = 0; i < 4000; i++)
        path_line(&p, i & 1 ? 180 : 20, 20 + (f32)i * 0.04f);
    CHECK(fabs(STROKE(.width = 1, .dash = (f32[]){0.5f, 0.5f}, .ndash = 2) - 160 * 161) < 200);
    path_free(&p);
    canvas_free(c);
    surface_free(s);
}

/**
 * Check SVG path data: commands, packed arc flags, and what is kept of broken data.
 * @return (void)
 */
static void path_parsing(void) {
    Path p = {0};
    CHECK(path_svg(&p, S(" M10 20 h30v-5.5l-1e1,.5.5-3 z m5 5 L 1 2 3 4")) && p.verbs.n == 9);
    CHECK(p.pts.p[1].x == 40 && p.pts.p[2].y == 14.5f && p.pts.p[3].x == 30 &&
          p.pts.p[4].x == 30.5f && p.pts.p[4].y == 12 && p.pts.p[5].x == 15 && p.pts.p[5].y == 25 &&
          p.pts.p[7].x == 3);
    p.verbs.n = p.pts.n = 0;
    CHECK(!path_svg(&p, S("M0 0 L10 10 L 5 x")) && p.verbs.n == 2);
    p.verbs.n = p.pts.n = 0;
    CHECK(!path_svg(&p, S("L10 10")) && p.verbs.n == 0);
    CHECK(path_svg(&p, S("")) && path_svg(&p, S("  \n")));
    CHECK(!path_svg(&p, S("M0 0,")) && !path_svg(&p, S("M1")));
    p.verbs.n = p.pts.n = 0;
    CHECK(path_svg(&p, S("M0 0a10 10 0 0120 0")));
    CHECK(p.pts.n && vec_last(&p.pts).x == 20 && fabsf(path_length(&p) - 31.4159f) < 0.02f);
    Rect b = path_bounds(&p);
    CHECK(fabsf(b.y + 10) < 0.01f && fabsf(b.w - 20) < 0.01f && fabsf(b.h - 10) < 0.01f);
    p.verbs.n = p.pts.n = 0;
    CHECK(path_svg(&p, S("M0 0C0 100 100 100 100 0S200-100 200 0Q250 50 300 0T400 0")) &&
          p.verbs.n == 5 && p.pts.p[4].y == -100 && p.pts.p[9].x == 350 && p.pts.p[9].y == -50);
    path_free(&p);
}

/**
 * Check lengths, points along a path and hits under both fill rules.
 * @return (void)
 */
static void path_measures(void) {
    Path p = {0};
    Point pt;
    f32 a;
    path_rect(&p, (Rect){0, 0, 10, 10});
    CHECK(path_length(&p) == 40 && path_point_at(&p, 15, &pt, &a) && pt.x == 10 && pt.y == 5 &&
          fabsf(a - (f32)M_PI / 2) < 1e-5f);
    CHECK(path_contains(&p, 5, 5, false) && path_contains(&p, 10, 5, false) &&
          !path_contains(&p, 10.1f, 5, false));
    path_rect(&p, (Rect){2, 2, 5, 5});
    CHECK(path_contains(&p, 5, 5, false) && !path_contains(&p, 5, 5, true));
    p.verbs.n = p.pts.n = 0;
    path_arc(&p, 0, 0, 10, 10, 0, 0, (f32)M_PI, true);
    CHECK(path_contains(&p, 0, -5, false) && !path_contains(&p, 0, 5, false) &&
          path_contains(&p, 7, -7, false) && !path_contains(&p, 7.2f, -7.2f, false));
    path_free(&p);
}

/**
 * Check SVG path parsing, bounds, length, hit tests and matrix inversion.
 * @return (void)
 */
static void test_path(void) {
    path_parsing();
    path_measures();
    Mat m = {2, 1, -1, 3, 5, 6}, inv;
    CHECK(mat_invert(m, &inv));
    Point pt = mat_apply(inv, 5, 6);
    CHECK(fabsf(pt.x) < 1e-5f && fabsf(pt.y) < 1e-5f);
    CHECK(!mat_invert((Mat){1, 1, 1, 1, 0, 0}, &inv));
}

/**
 * Reference compositing from the spec in f64, on unpremultiplied colors.
 * @param m (Blend)
 * @param b (f64)
 * @param s (f64)
 * @return (f64)
 */
static f64 sep(Blend m, f64 b, f64 s) {
    switch (m) {
    case BLEND_MULTIPLY:
        return b * s;
    case BLEND_SCREEN:
        return b + s - b * s;
    case BLEND_OVERLAY:
        return sep(BLEND_HARD_LIGHT, s, b);
    case BLEND_DARKEN:
        return MIN(b, s);
    case BLEND_LIGHTEN:
        return MAX(b, s);
    case BLEND_COLOR_DODGE:
        return b == 0 ? 0 : s >= 1 ? 1 : MIN(1, b / (1 - s));
    case BLEND_COLOR_BURN:
        return b >= 1 ? 1 : s <= 0 ? 0 : 1 - MIN(1, (1 - b) / s);
    case BLEND_HARD_LIGHT:
        return s <= 0.5 ? b * 2 * s : b + (2 * s - 1) - b * (2 * s - 1);
    case BLEND_SOFT_LIGHT: {
        f64 d = b <= 0.25 ? ((16 * b - 12) * b + 4) * b : sqrt(b);
        return s <= 0.5 ? b - (1 - 2 * s) * b * (1 - b) : b + (2 * s - 1) * (d - b);
    }
    case BLEND_DIFFERENCE:
        return fabs(b - s);
    case BLEND_EXCLUSION:
        return b + s - 2 * b * s;
    default:
        return s;
    }
}

/**
 * Check that a run of pixels blends as each of them alone.
 * @return (void)
 */
static void test_blend_runs(void) {
    u32 s[37], d[37], one[37];
    int off = 0;
    for (int it = 0; it < 4000; it++) {
        const Blend m = (Blend)(it % 27);
        for (int i = 0; i < 37; i++) {
            s[i]   = rnd_px();
            one[i] = d[i] = rnd_px();
        }
        blend_span(m, d, s, 37, NULL, 255);
        for (int i = 0; i < 37; i++) {
            const u8 full = 255;
            blend_span(m, &one[i], &s[i], 1, &full, 255);
            off += one[i] != d[i];
        }
    }
    CHECK(off == 0);
}

/**
 * Check all blend modes against the Porter-Duff and compositing formulas, within 1.
 * @return (void)
 */
static void test_blend(void) {
    int worst                 = 0;
    static const f64 F[12][4] = {{1, 0, 1, -1}, {1, 0, 0, 0},  {0, 0, 0, 0},   {1, -1, 1, 0},
                                 {0, 1, 0, 0},  {0, 0, 0, 1},  {1, -1, 0, 0},  {0, 0, 1, -1},
                                 {0, 1, 1, -1}, {1, -1, 0, 1}, {1, -1, 1, -1}, {1, 0, 1, 0}};
    for (int it = 0; it < 60000; it++) {
        u32 s = rnd_px(), d = rnd_px();
        Blend m = (Blend)(it % 23);
        int cov = rnd() & 1 ? 255 : (int)(rnd() & 255);
        u8 cv   = (u8)cov;
        u32 q   = d;
        blend_span(m, &q, &s, 1, &cv, 255);
        f64 as = A(s) / 255.0, ab = A(d) / 255.0;
        for (int k = 0; k < 4; k++) {
            f64 S_ = ch(s, k) / 255.0, D = ch(d, k) / 255.0, o;
            if (m < 12)
                o = S_ * (F[m][0] + F[m][1] * ab) + D * (F[m][2] + F[m][3] * as);
            else if (k == 3)
                o = as + ab - as * ab;
            else
                o = S_ * (1 - ab) + D * (1 - as) +
                    as * ab * sep(m, ab > 0 ? D / ab : 0, as > 0 ? S_ / as : 0);
            o     = MIN(o, 1);
            o     = D + (o - D) * cov / 255.0;
            int e = abs(ch(q, k) - (int)(o * 255 + 0.5));
            if (e > 1 && e > worst)
                fprintf(stderr, "mode %d s=%08x d=%08x cov=%d ch%d got %d want %.2f\n", m, s, d,
                        cov, k, ch(q, k), o * 255);
            worst = MAX(worst, e);
        }
    }
    CHECK(worst <= 1);

    u32 d = 0xFF4080C0, s = 0xFFC03020, r;
    r = d;
    blend_span(BLEND_LUMINOSITY, &r, &s, 1, NULL, 255);
    CHECK(px_near(r, 0xFF2666A6, 1));
    r = d;
    blend_span(BLEND_COLOR, &r, &s, 1, NULL, 255);
    CHECK(px_near(r, 0xFFDA4A3A, 1));
    r = d;
    blend_span(BLEND_HUE, &r, &s, 1, NULL, 255);
    CHECK(px_near(r, 0xFFC65346, 1));
    r = d;
    blend_span(BLEND_SATURATION, &r, &s, 1, NULL, 255);
    CHECK(px_near(r, 0xFF3383D3, 1));
    r = 0xFF808080;
    s = 0xFF808080;
    blend_span(BLEND_HUE, &r, &s, 1, NULL, 255);
    CHECK(px_near(r, 0xFF808080, 1));
}

/**
 * Check that the vector code gives exactly what the scalar code gives.
 * @return (void)
 */
static void test_simd(void) {
    enum { N = 67 };

    u32 s[N], a[N], b[N];
    u8 m[N], o1[N], o2[N], m2[N];
    bool ok = true;
    for (int it = 0; it < 3000; it++) {
        int n   = (int)(rnd() % (N + 1));
        u32 col = rnd_px();
        for (int i = 0; i < N; i++) {
            s[i] = it % 7 == 0 ? rnd() : rnd_px();
            a[i] = b[i] = rnd_px();
            m[i]        = rnd() & 3 ? (u8)rnd() : (u8)((rnd() & 1) * 255);
            m2[i]       = (u8)rnd();
        }
        if (it % 5 == 0)
            memset(m, it % 2 ? 255 : 0, 40);
#define SAME(f, ...)                                                                               \
    do {                                                                                           \
        f(a, __VA_ARGS__);                                                                         \
        f##_c(b, __VA_ARGS__);                                                                     \
        ok &= !memcmp(a, b, sizeof a);                                                             \
    } while (0)
        SAME(solid_over, n, col);
        SAME(solid_over_mask, n, col, m);
        SAME(span_over, s, n);
        SAME(span_over_mask, s, n, m);
        SAME(span_scale, s, n, m[0]);
        memset(o1, 0, N);
        memset(o2, 0, N);
        mask_mul(o1, m, m2, n);
        mask_mul_c(o2, m, m2, n);
        ok &= !memcmp(o1, o2, N);
    }
    CHECK(ok);
    CHECK(px_over(0xFF123456, 0) == 0xFF123456 && px_scale(0x80402010, 255) == 0x80402010 &&
          px_over(0xFFFFFFFF, px_scale(0xFFFFFFFF, 77)) == 0xFFFFFFFF);
}

/**
 * Check linear, radial and conic gradients: stops, repetition and premultiplication.
 * @return (void)
 */
static void test_gradients(void) {
    Surface* s    = surface_new(100, 100);
    Canvas* c     = canvas_new(s);
    GradStop st[] = {{0, {0, 0, 0, 1}}, {1, {1, 1, 1, 1}}};
    Paint p       = {

        .kind = PAINT_LINEAR, .p0 = {0, 0}, .p1 = {100, 0}, .stops = st, .nstops = 2, .xf = MAT_ID};
    canvas_fill_rect(c, (Rect){0, 0, 100, 100}, &p);
    bool ok = true;
    for (int x = 0; x < 100; x++)
        ok &= near(ch(at(s, x, 50), 1), (int)((x + 0.5) * 2.55 + 0.5), 1) && A(at(s, x, 3)) == 255;
    CHECK(ok);
    GradStop hard[] = {{0, RED}, {0.5f, RED}, {0.5f, {0, 0, 1, 1}}, {1, {0, 0, 1, 1}}};
    p.stops         = hard;
    p.nstops        = 4;
    p.p1            = (Point){20, 0};
    p.repeat        = true;
    canvas_fill_rect(c, (Rect){0, 0, 100, 100}, &p);
    ok = true;
    for (int x = 0; x < 100; x++)
        ok &= at(s, x, 7) == (x % 20 < 10 ? 0xFFFF0000 : 0xFF0000FF);
    CHECK(ok);
    p.p1 = (Point){0.01f, 0};
    canvas_fill_rect(c, (Rect){0, 0, 100, 100}, &p);
    CHECK(px_near(at(s, 50, 50), 0xFF800080, 1));

    GradStop tr[] = {{0, RED}, {1, {0, 0, 0, 0}}};
    p = (Paint){.kind = PAINT_LINEAR, .p1 = {0, 100}, .stops = tr, .nstops = 2, .xf = MAT_ID};
    wipe(s);
    canvas_fill_rect(c, (Rect){0, 0, 100, 100}, &p);
    CHECK(ch(at(s, 5, 50), 2) == A(at(s, 5, 50)) && near(A(at(s, 5, 50)), 126, 1));
    p = (Paint){.kind   = PAINT_RADIAL,
                .p0     = {50, 50},
                .p1     = {50, 50},
                .r1     = 50,
                .stops  = st,
                .nstops = 2,
                .xf     = MAT_ID};
    canvas_fill_rect(c, (Rect){0, 0, 100, 100}, &p);
    CHECK(near(ch(at(s, 75, 50), 0), (int)(hypot(25.5, 0.5) / 50 * 255), 1) &&
          ch(at(s, 0, 0), 0) == 255 && near(ch(at(s, 50, 50), 0), 4, 1));

    p.p0 = (Point){30, 50};
    p.r0 = 5;
    p.p1 = (Point){70, 50};
    p.r1 = 20;
    wipe(s);
    canvas_fill_rect(c, (Rect){0, 0, 100, 100}, &p);
    ok = true;
    for (int y = 1; y < 100; y += 7)
        for (int x = 1; x < 100; x += 7) {
            f64 best = NAN;
            for (f64 t = 8; t > -0.3333; t -= 0.0005) {
                f64 r = 5 + 15 * t, dd = hypot(x + 0.5 - (30 + 40 * t), y + 0.5 - 50);
                if (dd <= r) {
                    best = t;
                    break;
                }
            }

            u32 v = at(s, x, y);
            if (isnan(best))
                ok &= A(v) == 0;
            else if (best < 7.9)
                ok &= A(v) == 255 && near(ch(v, 0), (int)(CLAMP(best, 0, 1) * 255 + 0.5), 1);
        }
    CHECK(ok);
    p = (Paint){.kind = PAINT_CONIC, .p0 = {50, 50}, .stops = st, .nstops = 2, .xf = MAT_ID};
    canvas_fill_rect(c, (Rect){0, 0, 100, 100}, &p);
    ok = true;
    for (int y = 0; y < 100; y++)
        for (int x = 0; x < 100; x++) {
            f64 t = atan2(x + 0.5 - 50, -(y + 0.5 - 50)) / (2 * M_PI);
            if (t < 0)
                t += 1;
            ok &= near(ch(at(s, x, y), 0), (int)(t * 255 + 0.5), 1);
        }
    CHECK(ok);
    wipe(s);
    p.nstops = 0;
    canvas_fill_rect(c, (Rect){0, 0, 100, 100}, &p);
    CHECK(alpha_sum(s) == 0);
    canvas_free(c);
    surface_free(s);
}

/**
 * Check image paints: repeated in both directions, in one or not at all, and scaled.
 * @param c (Canvas*) of s
 * @param s (Surface*) 64 by 64
 * @param im (Surface*) 8 by 8
 * @return (void)
 */
static void image_tiling(Canvas* c, Surface* s, Surface* im) {
    Paint p = {.kind   = PAINT_IMAGE,
               .image  = im,
               .tile_x = true,
               .tile_y = true,
               .smooth = true,
               .xf     = {1, 0, 0, 1, 3, 0}};
    wipe(s);
    canvas_fill_rect(c, (Rect){0, 0, 64, 64}, &p);
    bool ok = true;
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++)
            ok &= at(s, x, y) == im->px[y % 8 * 8 + (x + 5) % 8];
    CHECK(ok);
    p.tile_x = p.tile_y = false;
    wipe(s);
    canvas_fill_rect(c, (Rect){0, 0, 64, 64}, &p);
    CHECK(alpha_sum(s) == 64 && at(s, 3, 0) && !at(s, 2, 0) && !at(s, 11, 7));
    p.xf     = (Mat){2, 0, 0, 2, 0, 0};
    p.tile_x = true;
    wipe(s);
    canvas_fill_rect(c, (Rect){0, 0, 64, 64}, &p);
    CHECK(alpha_sum(s) == 64 * 16 && at(s, 20, 3) == at(s, 4, 3));
    p.xf = (Mat){1.37f, 0, 0, 1.37f, 0.3f, 0};
    wipe(s);
    canvas_fill_rect(c, (Rect){0, 0, 64, 64}, &p);
    CHECK(at(s, 50, 3) && !at(s, 50, 12));
}

/**
 * Check image drawing: exact copies, scaling, mipmaps, source rectangles and edges.
 * @return (void)
 */
static void test_images(void) {
    Surface *s = surface_new(64, 64), *im = surface_new(8, 8);
    Canvas* c = canvas_new(s);
    for (int i = 0; i < 64; i++)
        im->px[i] = (i / 8 + i) & 1 ? 0xFFFFFFFF : 0xFF000000;
    canvas_draw_image(c, im, (Rect){0, 0, 8, 8}, (Rect){3, 4, 8, 8}, true);
    bool ok = true;
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
            ok &= at(s, x + 3, y + 4) == im->px[y * 8 + x];
    CHECK(ok && alpha_sum(s) == 64);
    wipe(s);
    canvas_draw_image(c, im, (Rect){0, 0, 8, 8}, (Rect){0, 0, 64, 64}, false);
    ok = true;
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++)
            ok &= at(s, x, y) == im->px[y / 8 * 8 + x / 8];
    CHECK(ok);

    Surface* big = surface_new(512, 512);
    for (int i = 0; i < 512 * 512; i++)
        big->px[i] = (i / 512 + i) & 1 ? 0xFFFFFFFF : 0xFF000000;
    for (int k = 0; k < 4; k++) {
        if (k == 2)
            surface_freeze(big);
        canvas_set_transform(c, k & 1 ? (Mat){0.8f, 0.6f, -0.6f, 0.8f, 32, 0} : MAT_ID);
        wipe(s);
        canvas_draw_image(c, big, (Rect){0, 0, 512, 512}, (Rect){0, 0, 40, 40}, true);
        CHECK(px_near(at(s, k & 1 ? 32 : 20, 20), 0xFF808080, 2));
    }
    CHECK(big->mip != NULL);
    canvas_set_transform(c, MAT_ID);

    for (int i = 0; i < 64; i++)
        im->px[i] = i % 8 < 4 ? 0xFFFF0000 : 0xFF00FF00;
    wipe(s);
    canvas_draw_image(c, im, (Rect){0, 0, 4, 8}, (Rect){0, 0, 64, 64}, true);
    ok = true;
    for (int i = 0; i < 64 * 64; i++)
        ok &= s->px[i] == 0xFFFF0000;
    CHECK(ok);
    wipe(s);
    canvas_draw_image(c, im, (Rect){-4, 0, 8, 8}, (Rect){0, 0, 16, 16}, true);
    CHECK(alpha_sum(s) == 128 && at(s, 8, 0) == 0xFFFF0000 && !at(s, 7, 0));
    image_tiling(c, s, im);

    for (int i = 0; i < 64; i++)
        im->px[i] = i < 8 ? 0xFF102030 : 0xFFD0E0F0;
    wipe(s);
    canvas_draw_image(c, im, (Rect){0, 0, 7, 2}, (Rect){0, 0, 7, 8}, true);
    ok = true;
    for (int y = 0; y < 8; y++) {
        const f64 k   = clampd((y + 0.5) / 4 - 0.5, 0, 1);
        const u32 add = (u32)(k * 0xC0 + 0.5);
        for (int x = 0; x < 7; x++)
            ok &= px_near(at(s, x, y), 0xFF102030 + add * 0x010101, 1);
    }
    CHECK(ok);
    canvas_free(c);
    surface_free(s);
    surface_free(im);
    surface_free(big);
}

/**
 * Check rectangle and path clips, their intersection, and save and restore.
 * @return (void)
 */
static void test_clips(void) {
    Surface* s = surface_new(100, 100);
    Canvas* c  = canvas_new(s);
    Paint p    = paint_color(BLACK);
    Path q     = {0};
    Rect all   = {0, 0, 100, 100};
    canvas_save(c);
    canvas_clip_rect(c, (Rect){10, 10, 20, 20});
    canvas_fill_rect(c, all, &p);
    CHECK(alpha_sum(s) == 400);
    canvas_clip_rect(c, (Rect){25, 25, 20, 20});
    Rect b = canvas_clip_bounds(c);
    CHECK(b.x == 25 && b.w == 5);
    canvas_clip_rect(c, (Rect){90, 0, 5, 5});
    CHECK(rect_empty(canvas_clip_bounds(c)));
    canvas_restore(c);
    wipe(s);
    canvas_save(c);
    canvas_clip_rect(c, (Rect){10.5f, 10, 20, 20});
    canvas_fill_rect(c, all, &p);
    CHECK(near(A(at(s, 10, 15)), 128, 1) && near(A(at(s, 30, 15)), 128, 1) &&
          A(at(s, 20, 15)) == 255 && fabs(alpha_sum(s) - 400) < 0.3);
    canvas_restore(c);
    wipe(s);
    canvas_save(c);
    path_arc(&q, 50, 50, 40, 40, 0, 0, 7, false);
    canvas_clip_path(c, &q, false);
    canvas_fill_rect(c, all, &p);
    CHECK(fabs(alpha_sum(s) - M_PI * 1600) < 5);
    q.verbs.n = q.pts.n = 0;
    path_arc(&q, 90, 50, 40, 40, 0, 0, 7, false);
    canvas_clip_path(c, &q, false);
    wipe(s);
    canvas_fill_rect(c, all, &p);
    CHECK(fabs(alpha_sum(s) - 1600 * (2 * M_PI / 3 - sqrt(3) / 2)) < 8);
    canvas_restore(c);
    wipe(s);
    canvas_fill_rect(c, all, &p);
    CHECK(alpha_sum(s) == 10000);
    canvas_restore(c);
    canvas_restore(c);
    wipe(s);
    canvas_fill_rect(c, all, &p);
    CHECK(alpha_sum(s) == 10000);
    path_free(&q);
    canvas_free(c);
    surface_free(s);
}

/**
 * Check layers with opacity, blend modes and filters.
 * @return (void)
 */
static void test_layers(void) {
    Surface* s = surface_new(100, 100);
    Canvas* c  = canvas_new(s);
    Paint p = paint_color(RED), k = paint_color(BLACK);
    Rect all = {0, 0, 100, 100};
    canvas_clear(c, WHITE);
    canvas_push_layer(c, all, 0.5f, BLEND_SRC_OVER, NULL, 0);
    canvas_fill_rect(c, (Rect){10, 10, 30, 30}, &p);
    canvas_fill_rect(c, (Rect){20, 20, 30, 30}, &p);
    canvas_pop_layer(c);
    CHECK(px_near(at(s, 15, 15), 0xFFFF8080, 1) && at(s, 25, 25) == at(s, 15, 15) &&
          at(s, 5, 5) == 0xFFFFFFFF);
    canvas_clear(c, WHITE);
    canvas_push_layer(c, all, 1, BLEND_MULTIPLY, NULL, 0);
    canvas_fill_rect(c, (Rect){60, 60, 10, 10}, &p);
    canvas_pop_layer(c);
    CHECK(at(s, 65, 65) == 0xFFFF0000 && at(s, 25, 25) == 0xFFFFFFFF);
    canvas_push_layer(c, (Rect){0, 0, 50, 100}, 1, BLEND_DST_IN, NULL, 0);
    canvas_fill_rect(c, (Rect){10, 10, 10, 10}, &k);
    canvas_pop_layer(c);
    CHECK(!at(s, 5, 5) && at(s, 15, 15) == 0xFFFFFFFF && at(s, 70, 5) == 0xFFFFFFFF);

    Filter inv = {.kind = FILTER_MATRIX,
                  .v    = {-1, 0, 0, 0, 1, 0, -1, 0, 0, 1, 0, 0, -1, 0, 1, 0, 0, 0, 1, 0}};
    wipe(s);
    canvas_push_layer(c, all, 1, BLEND_SRC_OVER, &inv, 1);
    canvas_fill_rect(c, (Rect){10, 10, 10, 10}, &p);
    canvas_pop_layer(c);
    CHECK(at(s, 15, 15) == 0xFF00FFFF && !at(s, 5, 5));
    Filter ds = {.kind = FILTER_DROP_SHADOW, .v = {20, 10, 0}, .color = {0, 0, 1, 1}};
    wipe(s);
    canvas_push_layer(c, (Rect){10, 10, 10, 10}, 1, BLEND_SRC_OVER, &ds, 1);
    canvas_fill_rect(c, (Rect){10, 10, 10, 10}, &p);
    canvas_pop_layer(c);
    CHECK(at(s, 15, 15) == 0xFFFF0000 && at(s, 35, 25) == 0xFF0000FF && !at(s, 25, 15) &&
          alpha_sum(s) == 200);
    Filter bl = {.kind = FILTER_BLUR, .v = {4, 4}};
    wipe(s);
    canvas_push_layer(c, (Rect){40, 40, 20, 20}, 1, BLEND_SRC_OVER, &bl, 1);
    canvas_fill_rect(c, (Rect){40, 40, 20, 20}, &k);
    canvas_pop_layer(c);
    f64 full = alpha_sum(s);
    CHECK(fabs(full - 400) < 3 && near(A(at(s, 40, 50)), 135, 4) && premul_ok(s));
    Surface* t = surface_new(100, 100);
    memcpy(t->px, s->px, 40000);
    wipe(s);
    canvas_save(c);
    canvas_clip_rect(c, (Rect){50, 0, 50, 100});
    canvas_push_layer(c, (Rect){40, 40, 20, 20}, 1, BLEND_SRC_OVER, &bl, 1);
    canvas_fill_rect(c, (Rect){40, 40, 20, 20}, &k);
    canvas_pop_layer(c);
    canvas_restore(c);
    bool ok = true;
    for (int y = 0; y < 100; y++)
        for (int x = 0; x < 100; x++)
            ok &= px_near(at(s, x, y), x < 50 ? 0 : at(t, x, y), 1);
    CHECK(ok);
    surface_free(t);

    Surface* m = surface_new(2, 1);
    m->px[0]   = 0xFF000000;
    m->px[1]   = 0xFFFFFFFF;
    wipe(s);
    canvas_push_layer(c, all, 1, BLEND_SRC_OVER, NULL, 0);
    canvas_fill_rect(c, all, &p);
    canvas_pop_layer_masked(c, m, (Rect){20, 20, 40, 40}, true);
    CHECK(!at(s, 10, 30) && !at(s, 22, 30) && at(s, 58, 30) == 0xFFFF0000 && !at(s, 65, 30));
    wipe(s);
    canvas_push_layer(c, all, 1, BLEND_SRC_OVER, NULL, 0);
    canvas_fill_rect(c, all, &p);
    canvas_pop_layer_masked(c, m, (Rect){20, 20, 40, 40}, false);
    CHECK(alpha_sum(s) == 1600);
    surface_free(m);

    wipe(s);
    canvas_fill_rect(c, all, &k);
    canvas_fill_rect(c, (Rect){0, 0, 50, 100},
                     &(Paint){.kind = PAINT_COLOR, .color = WHITE, .xf = MAT_ID});
    canvas_push_backdrop(c, (Rect){52, 0, 40, 100}, &bl, 1);
    CHECK(at(s, 53, 50) == 0xFF000000);
    canvas_push_backdrop(c, (Rect){30, 30, 40, 40}, &bl, 1);
    CHECK(near(ch(at(s, 49, 50), 0), 140, 4) && at(s, 49, 10) == 0xFFFFFFFF &&
          at(s, 31, 31) == 0xFFFFFFFF);

    canvas_push_layer(c, all, 1, BLEND_SRC_OVER, NULL, 0);
    canvas_restore(c);
    canvas_restore(c);
    canvas_save(c);
    canvas_save(c);
    canvas_pop_layer(c);
    canvas_pop_layer(c);
    wipe(s);
    canvas_fill_rect(c, all, &k);
    CHECK(alpha_sum(s) == 10000);
    canvas_free(c);
    surface_free(s);
}

/**
 * Check the blur against the exact edge profile for many radii, on both axes.
 * @return (void)
 */
static void test_blur(void) {
    static const f32 sig[] = {0.5f, 1, 1.9f, 2, 3.3f, 8, 15.9f, 16, 25, 40, 70};
    for (size_t i = 0; i < ARRAY_LEN(sig); i++) {
        enum { W = 700, H = 3 };

        f64 g = sig[i], worst = 0;
        u8* v = xcalloc(W * H, 1);
        for (int y = 0; y < H; y++)
            memset(v + y * W + 300, 255, 400);
        blur_a8(v, W, (IRect){0, 0, W, H}, (IRect){0, 0, W, H}, sig[i], 0);
        for (int x = 80; x < 470; x++)
            worst = MAX(worst,
                        fabs(v[W + x] / 255.0 - 0.5 * (1 + erf((x + 0.5 - 300) / (g * sqrt(2))))));
        CHECK(worst < 0.012);
        free(v);
        u32* q = xcalloc(9 * 700, 4);
        for (int y = 300; y < 700; y++)
            for (int x = 0; x < 9; x++)
                q[y * 9 + x] = 0xFF804020;
        blur_rgba(q, 9, (IRect){0, 0, 9, 700}, (IRect){0, 0, 9, 700}, 0, sig[i]);
        worst = 0;
        for (int y = 80; y < 470; y++)
            worst = MAX(worst, fabs(ch(q[y * 9 + 4], 2) / 128.0 -
                                    0.5 * (1 + erf((y + 0.5 - 300) / (g * sqrt(2))))));
        CHECK(worst < 0.016);
        free(q);
    }
}

/**
 * Check shadows: fast against general path, insets, holes and radius 0.
 * @return (void)
 */
static void test_shadow(void) {
    Surface* s = surface_new(300, 300);
    Canvas* c  = canvas_new(s);
    f32 z[8] = {0}, r[8] = {20, 20, 20, 20, 20, 20, 20, 20};
    Rect all = {0, 0, 300, 300};
    canvas_draw_shadow(c, (Rect){50, 50, 200, 200}, z, 10, BLACK, NULL, false);
    CHECK(fabs(alpha_sum(s) - 40000) < 200 && near(A(at(s, 49, 150)), 122, 3) &&
          A(at(s, 150, 150)) == 255);

    Surface* t = surface_new(300, 300);
    Canvas* d  = canvas_new(t);
    for (int k = 0; k < 4; k++) {
        const f32* rad = k & 1 ? r : z;
        bool inset     = k >= 2;
        wipe(s);
        wipe(t);
        canvas_draw_shadow(c, (Rect){50.3f, 50.6f, 200, 180}, rad, 7, BLACK, NULL, inset);
        canvas_set_transform(d, (Mat){1, 1e-7f, 0, 1, 0, 0});
        canvas_draw_shadow(d, (Rect){50.3f, 50.6f, 200, 180}, rad, 7, BLACK, NULL, inset);
        int worst = 0;
        for (int i = 0; i < 90000; i++)
            worst = MAX(worst, abs(A(s->px[i]) - A(t->px[i])));
        CHECK(worst <= 4);
    }
    Path h = {0};
    path_rrect(&h, (Rect){50, 50, 200, 200}, r);
    wipe(s);
    canvas_draw_shadow(c, (Rect){50, 50, 200, 200}, r, 10, BLACK, &h, false);
    CHECK(!at(s, 150, 150) && !at(s, 60, 150) && A(at(s, 45, 150)) > 60);
    canvas_fill_rect(c, all, &(Paint){.kind = PAINT_COLOR, .color = BLACK, .xf = MAT_ID});
    CHECK(at(s, 0, 0) == 0xFF000000);
    wipe(s);
    canvas_draw_shadow(c, (Rect){50, 50, 200, 200}, r, 0, BLACK, NULL, false);
    CHECK(fabs(alpha_sum(s) - 40000 + (4 - M_PI) * 400) < 3);
    wipe(s);
    canvas_draw_shadow(c, (Rect){50, 50, 200, 200}, r, 0, BLACK, NULL, true);
    CHECK(fabs(alpha_sum(s) - 50000 - (4 - M_PI) * 400) < 3);
    wipe(s);
    canvas_draw_shadow(c, (Rect){50, 50, 0, 0}, r, 5, BLACK, NULL, true);
    CHECK(alpha_sum(s) == 90000);
    path_free(&h);
    canvas_free(c);
    canvas_free(d);
    surface_free(s);
    surface_free(t);
}

static int outlines;
static Surface* emoji;

/**
 * Supply outlines for the fake font (GlyphSource.outline).
 * @param f (Font*)
 * @param gid (u32)
 * @param o (Path*)
 * @return (bool)
 */
static bool f_outline(Font* f, u32 gid, Path* o) {
    outlines++;
    if (gid == 1)
        path_rect(o, (Rect){0.1f, -0.8f, 0.5f, 0.8f});
    else if (gid == 2)
        path_arc(o, 0.4f, -0.4f, 0.4f, 0.4f, 0, 0, 7, false);
    else if (gid == 6) {
        path_move(o, 0.1f, -0.8f);
        path_line(o, 0.1f, 0);
        path_line(o, 0.6f, 0);
        path_line(o, 0.6f, -0.8f);
        path_close(o);
    } else if (gid == 8)
        path_rect(o, (Rect){-5000, -5000, 10000, 10000});
    else
        return false;
    return true;
}

/**
 * Supply color layers for the fake font (GlyphSource.layers).
 * @param f (Font*)
 * @param gid (u32)
 * @param g (u32*)
 * @param col (Color*)
 * @param fg (bool*)
 * @param max (int)
 * @return (int)
 */
static int f_layers(Font* f, u32 gid, u32* g, Color* col, bool* fg, int max) {
    if (gid == 3) {
        g[0]   = 2;
        col[0] = (Color){0, 1, 0, 1};
        g[1]   = 1;
        fg[1]  = true;
        return 2;
    }
    if (gid == 7) {
        for (int i = 0; i < 3; i++) {
            g[i]   = 7;
            col[i] = RED;
        }
        return 3;
    }
    return 0;
}

/**
 * Supply the bitmap glyph of the fake font (GlyphSource.bitmap).
 * @param f (Font*)
 * @param gid (u32)
 * @param size (f32)
 * @param box (Rect*)
 * @return (Surface*)
 */
static Surface* f_bitmap(Font* f, u32 gid, f32 size, Rect* box) {
    if (gid != 4)
        return NULL;
    *box = (Rect){0, -1, 1, 1};
    return emoji;
}

/**
 * Check that text ends where the clip does, in the middle of a glyph.
 * @param c (Canvas*)
 * @param s (Surface*) its target, left empty
 * @param f (Font*)
 * @param k (const Paint*) opaque
 * @return (void)
 */
static void clipped_glyph(Canvas* c, Surface* s, Font* f, const Paint* k) {
    canvas_save(c);
    canvas_clip_rect(c, (Rect){0, 0, 17, 60});
    canvas_draw_glyphs(c, f, 20, &(GlyphPos){1, 10, 40}, 1, k, 0, 0);
    canvas_restore(c);
    CHECK(alpha_sum(s) == 80 && at(s, 16, 30) == 0xFF000000 && !at(s, 17, 30));
    wipe(s);
}

/**
 * Check glyph caching, subpixel placement, layers, bitmaps, bold and slanted text.
 * @return (void)
 */
static void test_glyphs(void) {
    CHECK(gfx_glyph_source() != NULL);
    gfx_set_glyph_source(&(GlyphSource){f_outline, f_layers, f_bitmap});
    CHECK(gfx_glyph_source()->outline == f_outline);
    gfx_font_smoothing(false);
    emoji = surface_new(64, 64);
    px_fill(emoji->px, 4096, 0xFF0000FF);
    Surface* s = surface_new(200, 60);
    Canvas* c  = canvas_new(s);
    Paint k    = paint_color(BLACK);
    int fnt[2];
    Font* f = (Font*)&fnt[0];
    canvas_draw_glyphs(c, f, 20, &(GlyphPos){1, 10, 40}, 1, &k, 0, 0);
    CHECK(alpha_sum(s) == 160 && at(s, 12, 24) == 0xFF000000 && at(s, 21, 39) == 0xFF000000 &&
          !at(s, 22, 39) && !at(s, 12, 40));
    wipe(s);
    canvas_save(c);
    canvas_clip_rect(c, (Rect){0, 0, 17, 60});
    canvas_draw_glyphs(c, f, 20, &(GlyphPos){1, 10, 40}, 1, &k, 0, 0);
    canvas_restore(c);
    CHECK(at(s, 16, 39) == 0xFF000000 && !at(s, 17, 39));
    int before = outlines;
    for (int i = 0; i < 100; i++)
        canvas_draw_glyphs(c, f, 20, &(GlyphPos){1, 10 + (f32)i, 40}, 1, &k, 0, 0);
    CHECK(outlines == before);
    wipe(s);
    clipped_glyph(c, s, f, &k);
    canvas_draw_glyphs(c, f, 20, &(GlyphPos){1, 10.5f, 40.3f}, 1, &k, 0, 0);
    CHECK(A(at(s, 12, 30)) > 120 && A(at(s, 12, 30)) < 170 && !at(s, 14, 40) &&
          A(at(s, 14, 39)) == 255);
    wipe(s);
    canvas_draw_glyphs(c, f, 20, (GlyphPos[]){{3, 10, 40}, {4, 50, 40}, {5, 80, 40}}, 3, &k, 0, 0);
    CHECK(at(s, 14, 30) == 0xFF000000 && at(s, 24, 32) == 0xFF00FF00 &&
          at(s, 60, 30) == 0xFF0000FF && at(s, 50, 20) == 0xFF0000FF && !at(s, 50, 40));
    for (int k2 = 0; k2 < 2; k2++) {
        wipe(s);
        canvas_draw_glyphs(c, f, 20, &(GlyphPos){k2 ? 6 : 1, 10, 40}, 1, &k, 0.1f, 0);
        CHECK(fabs(alpha_sum(s) - 12 * 18) < 1.5 && at(s, 17, 30) == 0xFF000000);
    }
    wipe(s);
    canvas_draw_glyphs(c, f, 20, &(GlyphPos){1, 10, 40}, 1, &k, 0, 0.25f);
    CHECK(!at(s, 12, 24) && at(s, 24, 24) && at(s, 12, 39));
    wipe(s);
    canvas_draw_glyphs(c, f, 20, &(GlyphPos){7, 10, 40}, 1, &k, 0, 0);
    CHECK(alpha_sum(s) == 0);
    canvas_draw_glyphs(c, f, 20, &(GlyphPos){8, 10, 40}, 1, &k, 0, 0);
    CHECK(alpha_sum(s) == 12000);
    wipe(s);
    canvas_draw_glyphs(c, f, 1000, &(GlyphPos){1, -200, 500}, 1, &k, 0, 0);
    CHECK(alpha_sum(s) == 12000);
    wipe(s);
    canvas_draw_glyphs(c, f, 400, &(GlyphPos){4, -200, 200}, 1, &k, 0, 0);
    CHECK(at(s, 100, 30) == 0xFF0000FF);
    wipe(s);
    canvas_push_layer(c, (Rect){0, 0, 200, 60}, 0.5f, BLEND_SRC_OVER, NULL, 0);
    canvas_draw_glyphs(c, f, 20, (GlyphPos[]){{1, 10, 40}, {4, 50, 40}}, 2, &k, 0, 0);
    canvas_pop_layer(c);
    CHECK(near(A(at(s, 15, 30)), 128, 1) && near(A(at(s, 55, 30)), 128, 1));
    GradStop st[] = {{0, RED}, {1, {0, 0, 1, 1}}};
    Paint g       = {.kind = PAINT_LINEAR, .p1 = {200, 0}, .stops = st, .nstops = 2, .xf = MAT_ID};
    wipe(s);
    canvas_draw_glyphs(c, f, 20, (GlyphPos[]){{1, 0, 40}, {1, 180, 40}}, 2, &g, 0, 0);
    CHECK(ch(at(s, 5, 30), 2) > 240 && ch(at(s, 188, 30), 0) > 230);
    for (int i = 0; i < 60000; i++)
        canvas_draw_glyphs(c, f, 5 + (f32)i * 0.004f, &(GlyphPos){1 + (u32)i % 4, 0, 40}, 1, &k, 0,
                           0);
    CHECK(true);
    gfx_drop_font(f);
    before = outlines;
    wipe(s);
    canvas_draw_glyphs(c, f, 20, &(GlyphPos){1, 10, 40}, 1, &k, 0, 0);
    CHECK(outlines == before + 1 && alpha_sum(s) == 160);
    gfx_font_smoothing(true);
    wipe(s);
    canvas_draw_glyphs(c, f, 20, &(GlyphPos){1, 10, 40}, 1, &k, 0, 0);
    CHECK(alpha_sum(s) > 161 && alpha_sum(s) < 168 && !at(s, 14, 40));
    canvas_set_plain_text(c, true);
    wipe(s);
    canvas_draw_glyphs(c, f, 20, &(GlyphPos){1, 10, 40}, 1, &k, 0, 0);
    CHECK(alpha_sum(s) == 160);
    gfx_drop_font(f);
    canvas_free(c);
    surface_free(s);
    surface_free(emoji);
}
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer)
#define SLOW 20000
#endif
#endif
#ifndef SLOW
#define SLOW 1500
#endif
/**
 * Return a random coordinate, one in three an extreme or not finite value.
 * @return (f32)
 */
static f32 nasty(void) {
    static const f32 v[] = {NAN, INFINITY, -INFINITY, 1e38f,  -1e38f, 1e10f, -1e10f, 1e6f,
                            0,   -0.f,     1e-30f,    1e-45f, 0.5f,   33.3f, -40,    1};
    return rnd() % 3 ? rndf(-100, 200) : v[rnd() % ARRAY_LEN(v)];
}

/**
 * Append up to 11 random path commands with extreme coordinates.
 * @param p (Path*)
 * @return (void)
 */
static void hostile_path(Path* p) {
    for (int i = (int)(rnd() % 12); i-- > 0;)
        switch (rnd() % 7) {
        case 0:
            path_move(p, nasty(), nasty());
            break;
        case 1:
        case 2:
            path_line(p, nasty(), nasty());
            break;
        case 3:
            path_quad(p, nasty(), nasty(), nasty(), nasty());
            break;
        case 4:
            path_cubic(p, nasty(), nasty(), nasty(), nasty(), nasty(), nasty());
            break;
        case 5:
            path_arc(p, nasty(), nasty(), nasty(), nasty(), nasty(), nasty(), nasty(), rnd() & 1);
            break;
        default:
            path_close(p);
            break;
        }
}

/**
 * Fill, stroke, clear or draw an image, a shadow, a backdrop or glyphs with extreme numbers.
 * @param c (Canvas*)
 * @param s (Surface*) also passed as the font, which the test only needs as a key
 * @param im (Surface*)
 * @param p (Path*)
 * @param k (Paint*)
 * @param r (Rect)
 * @param q (Rect)
 * @param rad (f32*) 8 corner radii
 * @param dash (f32*) 3 dash lengths
 * @param f (Filter*) 2 filters
 * @return (void)
 */
static void hostile_draw(Canvas* c, Surface* s, Surface* im, Path* p, Paint* k, Rect r, Rect q,
                         f32* rad, f32* dash, Filter* f) {
    switch (rnd() % 8) {
    case 0:
        canvas_fill_rect(c, r, k);
        break;
    case 1:
        canvas_fill_path(c, p, rnd() & 1, k);
        break;
    case 2:
        canvas_stroke_path(c, p,
                           &(Stroke){nasty(), nasty(), (u8)(rnd() % 3), (u8)(rnd() % 3), dash,
                                     (int)(rnd() % 4), nasty()},
                           k);
        break;
    case 3:
        canvas_draw_image(c, im, r, q, rnd() & 1);
        break;
    case 4:
        canvas_draw_shadow(c, r, rad, nasty(), k->color, rnd() & 1 ? p : NULL, rnd() & 1);
        break;
    case 5:
        canvas_push_backdrop(c, r, f, (int)(rnd() % 3));
        break;
    case 6:
        canvas_draw_glyphs(
            c, (Font*)s, nasty(),
            (GlyphPos[]){{1, nasty(), nasty()}, {2, nasty(), nasty()}, {3, nasty(), nasty()}}, 3, k,
            nasty(), nasty());
        break;
    default:
        canvas_clear(c, k->color);
        break;
    }
}

/**
 * Parse 20,000 random strings of SVG path characters; must not crash.
 * @return (void)
 */
static void hostile_svg_paths(void) {
    static const char al[] = "MmLlHhVvCcSsQqTtAaZz0123456789.-+eE, \n";
    for (int it = 0; it < 20000; it++) {
        char b[40];
        size_t n = rnd() % 40;
        b[0]     = 'M';
        for (size_t i = 1; i < n; i++)
            b[i] = al[rnd() % (sizeof al - 1)];
        Path p = {0};
        path_svg(&p, str_n(b, n));
        path_free(&p);
    }
}

/**
 * Return the relative luminance of a colour, as in WCAG.
 * @param c (Color)
 * @return (f32)
 */
static f32 luminance(Color c) {
    f32 v[3] = {c.r, c.g, c.b};
    for (int i = 0; i < 3; i++)
        v[i] = v[i] <= 0.04045f ? v[i] / 12.92f : powf((v[i] + 0.055f) / 1.055f, 2.4f);
    return 0.2126f * v[0] + 0.7152f * v[1] + 0.0722f * v[2];
}

/**
 * Return the contrast of two colours, 1 to 21.
 * @param a (Color)
 * @param b (Color)
 * @return (f32)
 */
static f32 contrast(Color a, Color b) {
    const f32 x = luminance(a), y = luminance(b);
    return (MAX(x, y) + 0.05f) / (MIN(x, y) + 0.05f);
}

/**
 * Check the colours of a light page on a dark ground: what could be read can still be read.
 * @return (void)
 */
static void test_tones(void) {
    enum { STEPS = 6, COLORS = STEPS * STEPS * STEPS };

    Color c[COLORS], ground[COLORS], ink[COLORS];
    f32 least = 21;
    int grey  = 0;
    for (int i = 0; i < COLORS; i++) {
        c[i]      = (Color){(f32)(i % STEPS) / 5, (f32)(i / STEPS % STEPS) / 5,
                            (f32)(i / STEPS / STEPS) / 5, 1};
        ground[i] = tone_color(TONE_GROUND, c[i]);
        ink[i]    = tone_color(TONE_INK, c[i]);
        CHECK(ground[i].a == 1 && luminance(ground[i]) < .17f && luminance(ink[i]) > .22f);
        const bool is = c[i].r == c[i].g && c[i].g == c[i].b;
        grey += is && fabsf(ground[i].r - ground[i].b) < .01f && fabsf(ink[i].r - ink[i].b) < .01f;
    }
    CHECK(grey == STEPS);
    CHECK(luminance(tone_color(TONE_GROUND, (Color){0, 0, 0, 1})) > .02f &&
          luminance(tone_color(TONE_GROUND, (Color){0, 0, 0, .5f})) == 0);
    for (int i = 0; i < COLORS; i++)
        for (int k = 0; k < COLORS; k++)
            if (contrast(c[i], c[k]) >= 4.5f && luminance(c[i]) > luminance(c[k]))
                least = MIN(least, contrast(ground[i], ink[k]));
    printf("least contrast of what had 4.5: %.2f\n", (f64)least);
    CHECK(least >= 4.5f);
    CHECK(memcmp(&(Color){1, 0, 0, 1}, &(Color[]){tone_color(TONE_KEEP, (Color){1, 0, 0, 1})}[0],
                 sizeof(Color)) == 0);
    Surface *s = surface_new(100, 100), *im = surface_new(1, 1);
    Canvas* k   = canvas_new(s);
    im->px[0]   = 0xffffffff;
    Paint white = paint_color((Color){1, 1, 1, 1});
    canvas_retone(k, TONE_GROUND);
    CHECK(canvas_tone(k) == TONE_NONE && canvas_tone_ink(k, (Rect){0, 0, 9, 9}) == TONE_NONE);
    canvas_set_tone(k, TONE_GROUND);
    canvas_fill_rect(k, (Rect){0, 0, 100, 100}, &white);
    canvas_draw_image(k, im, (Rect){0, 0, 1, 1}, (Rect){0, 0, 100, 50}, false);
    CHECK(at(s, 50, 20) == 0xffffffff && ch(at(s, 50, 80), 1) < 40);
    canvas_push_layer(k, (Rect){0, 0, 100, 100}, 1, BLEND_SRC_OVER, NULL, 0);
    CHECK(canvas_tone(k) == TONE_GROUND);
    canvas_save(k);
    CHECK(canvas_tone_ink(k, (Rect){10, 10, 50, 20}) == TONE_GROUND && canvas_tone(k) == TONE_KEEP);
    canvas_tone_ink(k, (Rect){10, 60, 50, 20});
    CHECK(canvas_tone(k) == TONE_INK);
    canvas_tone_ink(k, (Rect){-900, INFINITY, 50, NAN});
    canvas_restore(k);
    CHECK(canvas_tone(k) == TONE_GROUND);
    canvas_pop_layer(k);
    canvas_free(k);
    surface_free(s);
    surface_free(im);
}

/**
 * Draw one random thing with extreme numbers, in a random state and sometimes a layer.
 * @param c (Canvas*)
 * @param s (Surface*) see hostile_draw()
 * @param im (Surface*)
 * @return (void)
 */
static void hostile_one(Canvas* c, Surface* s, Surface* im) {
    Path p = {0};
    GradStop st[4];
    f32 rad[8], dash[3];
    const bool solid = rnd() & 1;
    for (int i = 0; i < 4; i++)
        st[i] = (GradStop){rnd() & 1 ? nasty() : rndf(0, 1),
                           {nasty(), rndf(0, 1), nasty(), solid ? 1 : rndf(0, 1)}};
    for (int i = 0; i < 8; i++)
        rad[i] = nasty();
    for (int i = 0; i < 3; i++)
        dash[i] = nasty();
    hostile_path(&p);
    Mat m = rnd() & 1 ? MAT_ID : (Mat){nasty(), nasty(), nasty(), nasty(), nasty(), nasty()};
    if (rnd() & 1)
        m = (Mat){rndf(-3, 3), rndf(-3, 3), rndf(-3, 3), rndf(-3, 3), rndf(-50, 50), rndf(-50, 50)};
    Paint k = {.kind   = (PaintKind)(rnd() % 5),
               .color  = {rndf(0, 1), nasty(), 0, rndf(0, 1)},
               .p0     = {nasty(), nasty()},
               .p1     = {nasty(), nasty()},
               .r0     = nasty(),
               .r1     = nasty(),
               .stops  = st,
               .nstops = (int)(rnd() % 5),
               .repeat = rnd() & 1,
               .image  = im,
               .tile_x = rnd() & 1,
               .tile_y = rnd() & 1,
               .smooth = rnd() & 1,
               .xf     = rnd() & 1 ? MAT_ID
                                   : (Mat){nasty(), nasty(), nasty(), nasty(), nasty(), nasty()}};
    Rect r = {nasty(), nasty(), nasty(), nasty()}, q = {nasty(), nasty(), nasty(), nasty()};
    canvas_save(c);
    canvas_set_transform(c, m);
    canvas_set_blend(c, (Blend)(rnd() % 27));
    canvas_set_alpha(c, nasty());
    if (rnd() % 4 == 0)
        canvas_clip_rect(c, r);
    if (rnd() % 4 == 0)
        canvas_clip_path(c, &p, rnd() & 1);
    bool layer  = rnd() % 4 == 0;
    Filter f[2] = {{.kind = rnd() % 3, .color = RED}, {.kind = rnd() % 3, .color = BLACK}};
    for (int i = 0; i < 40; i++)
        f[i / 20].v[i % 20] = rnd() & 1 ? nasty() : rndf(0, 2);
    if (layer)
        canvas_push_layer(c, rnd() & 1 ? r : (Rect){0, 0, 80, 60}, nasty(), (Blend)(rnd() % 27), f,
                          (int)(rnd() % 3));
    hostile_draw(c, s, im, &p, &k, r, q, rad, dash, f);
    if (layer) {
        if (rnd() & 1)
            canvas_pop_layer(c);
        else
            canvas_pop_layer_masked(c, im, q, rnd() & 1);
    }
    canvas_restore(c);
    Point pt;
    f32 a;
    path_bounds(&p);
    path_length(&p);
    path_contains(&p, nasty(), nasty(), rnd() & 1);
    path_point_at(&p, nasty(), &pt, &a);
    path_free(&p);
}

/**
 * Draw random shapes with extreme numbers; must neither crash nor take long.
 * @return (void)
 */
static void test_hostile(void) {
    Surface *s = surface_new(80, 60), *im = surface_new(5, 3);
    Canvas* c = canvas_new(s);
    f64 worst = 0;
    px_fill(im->px, 15, 0x80402010);
    CHECK(surface_new(40000, 1) == NULL && surface_new(-1, 4) == NULL &&
          surface_new(32767, 32767) == NULL);
    int iters = getenv("GFX_FUZZ") ? atoi(getenv("GFX_FUZZ")) : 4000;
    for (int it = 0; it < iters; it++) {
        const f64 t0   = cpu_ms();
        const u32 seed = rnd_state;
        hostile_one(c, s, im);
        const f64 dt = cpu_ms() - t0;
        if (dt > SLOW && dt > worst)
            fprintf(stderr, "slow: it %d seed %u %.0f ms\n", it, seed, dt);
        worst = MAX(worst, dt);
    }
    CHECK(worst < SLOW);
    canvas_free(c);

    Surface* to[2] = {surface_new(700, 560), surface_new(700, 560)};
    for (int it = 0; it < iters / 100; it++) {
        const u32 seed = rnd_state;
        for (int k = 0; k < 2; k++) {
            c         = k ? canvas_new_recorded(to[k]) : canvas_new(to[k]);
            rnd_state = seed;
            canvas_clear(c, WHITE);
            for (int i = 0; i < 25; i++)
                hostile_one(c, s, im);
            canvas_free(c);
        }
        const bool same = !memcmp(to[0]->px, to[1]->px, sizeof(u32) * 700 * 560);
        CHECK(same);
        if (!same)
            fprintf(stderr, "bands differ: it %d seed %u\n", it, seed);
    }
    surface_free(to[0]);
    surface_free(to[1]);
    surface_free(s);
    surface_free(im);
    hostile_svg_paths();
}

/**
 * Check that edges on or near half a pixel go to the same pixel wherever the canvas begins.
 * @return (void)
 */
static void test_snap(void) {
    Surface* s = surface_new(8, 8);
    Canvas* c  = canvas_new(s);
    int bad    = 0;
    for (int i = 0; i < 20000; i++) {
        const Rect r = {240 + (f32)i / 192, 80 + (f32)i / 192, 3, 45};
        Rect at[2];
        for (int k = 0; k < 2; k++) {
            const f32 by = k ? -(f32)(100 + i % 211) : 0;
            canvas_set_transform(c, (Mat){1.5f, 0, 0, 1.5f, by, by});
            at[k] = canvas_snap(c, r);
        }
        bad += fabsf(at[0].x - at[1].x) > 0.1f || fabsf(at[0].y - at[1].y) > 0.1f ||
               fabsf(at[0].w - at[1].w) > 0.1f || fabsf(at[0].h - at[1].h) > 0.1f;
    }
    CHECK(bad == 0);
    canvas_free(c);
    surface_free(s);
}

/**
 * Large surfaces get the memory of freed ones: they have to be clear all the same, and what nobody
 * asks for goes back.
 * @return (void)
 */
static void test_spares(void) {
    surface_spares_trim(0);
    int dirty = 0;
    for (int round = 0; round < 40; round++) {
        Surface* s[3];
        for (int k = 0; k < 3; k++) {
            s[k] = surface_new(700 + 37 * ((round + k) % 5), 600);
            for (int i = 0; i < s[k]->stride * s[k]->h; i++)
                dirty += s[k]->px[i] != 0;
            memset(s[k]->px, 0xAB, (size_t)s[k]->stride * (size_t)s[k]->h * 4);
        }
        for (int k = 0; k < 3; k++)
            surface_free(s[k]);
    }
    CHECK(dirty == 0);
    surface_spares_trim(INFINITY);
    CHECK(surface_spares_wake() == INFINITY);
}

/**
 * Test the rasterizer: shapes, blending, images, clips, layers, blur and glyphs.
 * @return (int)
 */
int main(void) {
    test_rects();
    test_snap();
    test_coverage();
    test_stroke();
    test_path();
    test_blend();
    test_blend_runs();
    test_simd();
    test_gradients();
    test_images();
    test_clips();
    test_layers();
    test_blur();
    test_shadow();
    test_glyphs();
    test_tones();
    test_spares();
    test_hostile();
    TEST_DONE();
}
