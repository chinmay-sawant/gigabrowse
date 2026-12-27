#include "../test.h"
#include "../../src/gfx/internal.h"

enum { OPS = 8, LARGE_EVERY = 32 };

static int W = 230, H = 170;

typedef enum {
    OP_RECT,
    OP_PATH,
    OP_STROKE,
    OP_IMAGE,
    OP_SHADOW,
    OP_PATH_SHADOW,
    OP_GROUP,
    OP_BACKDROP,
    OP_KINDS
} OpKind;

typedef struct Op {
    OpKind kind;
    u32 seed;
} Op;

static u32 g_seed;
static bool g_dark;
static Surface *g_still, *g_moving;

/**
 * Return a random number below n.
 * @param s (u32*)
 * @param n (int)
 * @return (int)
 */
static int rnd(u32* s, int n) {
    *s = *s * 1664525u + 1013904223u;
    return (int)((*s >> 8) % (u32)n);
}

/**
 * Return a random number from lo to hi, a whole one half of the time.
 * @param s (u32*)
 * @param lo (int)
 * @param hi (int)
 * @return (f32)
 */
static f32 num(u32* s, int lo, int hi) {
    const f32 whole = (f32)(lo + rnd(s, hi - lo));
    return rnd(s, 2) ? whole : whole + (f32)rnd(s, 1000) / 1000;
}

/**
 * Return a random colour, opaque half of the time.
 * @param s (u32*)
 * @return (Color)
 */
static Color any_color(u32* s) {
    const f32 r = (f32)rnd(s, 256) / 255, g = (f32)rnd(s, 256) / 255, b = (f32)rnd(s, 256) / 255;
    return (Color){r, g, b, rnd(s, 2) ? 1 : (f32)rnd(s, 256) / 255};
}

/**
 * Return a random rectangle that may reach over the edges.
 * @param s (u32*)
 * @return (Rect)
 */
static Rect any_rect(u32* s) {
    const f32 x = num(s, -20, W), y = num(s, -20, H), w = num(s, 1, 0.65f * (f32)W),
              h = num(s, 1, 0.7f * (f32)H);
    return (Rect){x, y, w, h};
}

/**
 * Return a random transform: none, a shift, a scale or anything.
 * @param s (u32*)
 * @return (Mat)
 */
static Mat any_mat(u32* s) {
    const int k = rnd(s, 4);
    const f32 x = num(s, -9, 9), y = num(s, -9, 9), a = num(s, 0, 7);
    if (k == 0)
        return MAT_ID;
    if (k == 1)
        return (Mat){1, 0, 0, 1, x, y};
    if (k == 2)
        return (Mat){0.5f + a / 4, 0, 0, 1.5f, x, y};
    return (Mat){cosf(a), sinf(a), -sinf(a), cosf(a), W / 2 + x, H / 2 + y};
}

/**
 * Make a random paint for a shape in r.
 * @param s (u32*)
 * @param r (Rect)
 * @param st (GradStop[3])
 * @return (Paint)
 */
static Paint any_paint(u32* s, Rect r, GradStop st[3]) {
    const int k = rnd(s, 7);
    if (k < 2)
        return paint_color(any_color(s));
    for (int i = 0; i < 3; i++)
        st[i] = (GradStop){(f32)i / 2, any_color(s)};
    Paint p = {.kind   = k == 2   ? PAINT_LINEAR
                         : k == 3 ? PAINT_RADIAL
                         : k == 4 ? PAINT_CONIC
                                  : PAINT_IMAGE,
               .stops  = st,
               .nstops = 3,
               .repeat = rnd(s, 2),
               .p0     = {num(s, 0, W), num(s, 0, H)},
               .p1     = {num(s, 0, W), num(s, 0, H)},
               .image  = rnd(s, 4) ? g_still : g_moving,
               .tile_x = rnd(s, 2),
               .tile_y = rnd(s, 2),
               .smooth = rnd(s, 4) > 0,
               .xf     = MAT_ID};
    if (p.kind == PAINT_RADIAL) {
        p.p1 = p.p0;
        p.r1 = num(s, 5, 90);
    } else if (p.kind == PAINT_CONIC)
        p.r0 = num(s, 0, 6);
    else if (p.kind == PAINT_IMAGE)
        p.xf = (Mat){num(s, 1, 3), 0, 0, num(s, 1, 3), r.x, r.y};
    return p;
}

/**
 * Make a random outline within about r.
 * @param s (u32*)
 * @param r (Rect)
 * @param p (Path*)
 * @return (void)
 */
static void any_path(u32* s, Rect r, Path* p) {
    if (rnd(s, 2)) {
        const f32 k = num(s, 0, 30), rad[8] = {k, k, 0, 0, k / 2, k, k, 3};
        path_rrect(p, r, rad);
        return;
    }
    path_move(p, r.x, r.y);
    path_cubic(p, r.x + num(s, 0, 99), r.y, r.x, r.y + num(s, 0, 99), r.x + r.w, r.y + r.h);
    path_line(p, r.x, r.y + num(s, 0, 99));
    path_close(p);
}

static void draw_op(Canvas* c, Op o, int depth);

/**
 * Draw two things in a layer with an opacity, a blend mode and perhaps filters.
 * @param c (Canvas*)
 * @param s (u32*)
 * @param r (Rect)
 * @param depth (int)
 * @return (void)
 */
static void draw_group(Canvas* c, u32* s, Rect r, int depth) {
    Filter f[2] = {{.kind = FILTER_BLUR, .v = {num(s, 0, 5), num(s, 0, 5)}},
                   {.kind  = FILTER_DROP_SHADOW,
                    .v     = {num(s, -9, 9), num(s, -9, 9), num(s, 0, 4)},
                    .color = any_color(s)}};
    if (rnd(s, 3) == 0)
        f[0] = (Filter){
            .kind = FILTER_MATRIX,
            .v = {-1, 0, 0, 0, 1, 0, -1, 0, 0, 1, 0, 0, -1, 0, 1, 0, 0, 0, 1, (f32)rnd(s, 2) / 3}};
    static const Blend modes[] = {BLEND_SRC_OVER, BLEND_SRC_OVER, BLEND_MULTIPLY, BLEND_DST_IN,
                                  BLEND_DIFFERENCE};
    const Rect all             = {-2000, -2000, 4000, 4000};
    canvas_push_layer(c, rnd(s, 2) ? r : all, (f32)rnd(s, 5) / 4, modes[rnd(s, 5)], f, rnd(s, 3));
    for (int i = 0; i < 2; i++) {
        const Op o = {(OpKind)rnd(s, OP_KINDS), (u32)rnd(s, 1 << 20)};
        draw_op(c, o, depth + 1);
    }
    canvas_pop_layer(c);
}

/**
 * Choose the tone of a thing on a dark ground, mostly by what is already there.
 * @param c (Canvas*)
 * @param s (u32*)
 * @return (void)
 */
static void any_tone(Canvas* c, u32* s) {
    static const Tone tones[] = {TONE_GROUND, TONE_KEEP, TONE_LINE, TONE_ICON};
    const int k               = rnd(s, 8);
    if (k < 4)
        canvas_retone(c, tones[k]);
    else
        canvas_tone_ink(c, any_rect(s));
}

/**
 * Draw one thing; at most two groups are inside each other.
 * @param c (Canvas*)
 * @param o (Op)
 * @param depth (int)
 * @return (void)
 */
static void draw_op(Canvas* c, Op o, int depth) {
    u32 seed = o.seed, *s = &seed;
    const Rect r = any_rect(s);
    GradStop st[3];
    const Paint p = any_paint(s, r, st);
    const f32 k = num(s, 0, 20), rad[8] = {k, k, k, k, k, k, k, k}, sigma = num(s, 0, 9);
    const Color cl = any_color(s);
    Path path      = {0};
    any_path(s, r, &path);
    canvas_save(c);
    if (rnd(s, 4) == 0)
        canvas_clip_rect(c, any_rect(s));
    canvas_concat(c, any_mat(s));
    if (rnd(s, 5) == 0) {
        Path clip = {0};
        any_path(s, any_rect(s), &clip);
        canvas_clip_path(c, &clip, false);
        path_free(&clip);
    }
    if (rnd(s, 4) == 0)
        canvas_set_alpha(c, (f32)rnd(s, 5) / 4);
    if (rnd(s, 6) == 0)
        canvas_set_blend(c, (Blend)rnd(s, BLEND_LUMINOSITY + 1));
    if (g_dark)
        any_tone(c, s);
    switch (o.kind) {
    case OP_RECT:
        canvas_fill_rect(c, r, &p);
        break;
    case OP_PATH:
        canvas_fill_path(c, &path, rnd(s, 2), &p);
        break;
    case OP_STROKE:
        canvas_stroke_path(c, &path, &(Stroke){.width = num(s, 1, 9), .miter = 4}, &p);
        break;
    case OP_IMAGE:
        canvas_draw_image(c, rnd(s, 4) ? g_still : g_moving, (Rect){0, 0, 40, 30}, r, rnd(s, 4));
        break;
    case OP_SHADOW:
        canvas_draw_shadow(c, r, rad, sigma, cl, rnd(s, 2) ? &path : NULL, rnd(s, 2));
        break;
    case OP_PATH_SHADOW:
        canvas_draw_path_shadow(c, &path, sigma, cl, rnd(s, 2) ? &path : NULL, rnd(s, 2));
        break;
    case OP_GROUP:
        if (depth < 2)
            draw_group(c, s, r, depth);
        break;
    default: {
        const Filter f = {.kind = FILTER_BLUR, .v = {sigma, sigma}};
        canvas_push_backdrop(c, r, &f, 1);
    }
    }
    canvas_restore(c);
    path_free(&path);
}

/**
 * Draw a picture and free the canvas.
 * @param c (Canvas*)
 * @param o (const Op*)
 * @param n (int)
 * @return (void)
 */
static void draw_all(Canvas* c, const Op* o, int n) {
    canvas_clear(c, g_dark ? (Color){0.1f, 0.1f, 0.1f, 1} : (Color){1, 1, 1, 1});
    canvas_set_tone(c, g_dark ? TONE_GROUND : TONE_NONE);
    for (int i = 0; i < n; i++)
        draw_op(c, o[i], 0);
    canvas_free(c);
}

/**
 * Bring a surface that shows one picture to the next by the notes, and compare with a whole one.
 * @param a (const Op*)
 * @param na (int)
 * @param b (const Op*)
 * @param nb (int)
 * @param part (f64*) how much was painted is added here
 * @return (bool)
 */
static bool agrees(const Op* a, int na, const Op* b, int nb, f64* part) {
    static Surface *over, *full;
    static CanvasSum was, now;
    if (!a || (over && over->w != W)) {
        surface_free(over);
        surface_free(full);
        over = full = NULL;
        canvas_sum_free(&was);
        canvas_sum_free(&now);
        if (!a)
            return true;
    }
    if (!over) {
        over = surface_new(W, H);
        full = surface_new(W, H);
    }
    draw_all(canvas_new_recorded(over), a, na);
    draw_all(canvas_new_sum(&was, W, H), a, na);
    draw_all(canvas_new_sum(&now, W, H), b, nb);
    Rect r[CANVAS_SUM_RECTS];
    const int n = canvas_sum_diff(&was, &now, r);
    for (int i = 0; i < n; i++) {
        draw_all(canvas_new_recorded_part(over, r[i]), b, nb);
        *part += (f64)r[i].w * (f64)r[i].h / (W * H);
    }
    draw_all(canvas_new(full), b, nb);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const u32 p = over->px[y * over->stride + x], q = full->px[y * full->stride + x];
            if (p != q) {
                fprintf(stderr, "%d,%d is %08x, not %08x; %d painted, the first %g,%g %gx%g\n", x,
                        y, p, q, n, (f64)r[0].x, (f64)r[0].y, (f64)r[0].w, (f64)r[0].h);
                return false;
            }
        }
    return true;
}

/**
 * Leave away what the difference of two pictures does not need, and print what remains.
 * @param a (Op*)
 * @param b (Op*)
 * @param n (int) of a; b has one more
 * @return (void)
 */
static void explain(Op* a, Op* b, int n) {
    f64 part = 0;
    for (int i = 0; i < n; i++) {
        Op ka[OPS + 1], kb[OPS + 1];
        memcpy(ka, a, sizeof ka);
        memcpy(kb, b, sizeof kb);
        memmove(ka + i, ka + i + 1, (size_t)(OPS - i) * sizeof *ka);
        memmove(kb + i, kb + i + 1, (size_t)(OPS - i) * sizeof *kb);
        if (agrees(ka, n - 1, kb, n, &part))
            continue;
        memcpy(a, ka, sizeof ka);
        memcpy(b, kb, sizeof kb);
        n--;
        i = -1;
    }
    for (int i = 0; i <= n; i++)
        fprintf(stderr, "  kind %d seed %u%s\n", b[i].kind, b[i].seed, i == n ? " is new" : "");
}

/**
 * Make an image of random pixels.
 * @param s (u32*)
 * @return (Surface*)
 */
static Surface* noise(u32* s) {
    Surface* o = surface_new(40, 30);
    for (int i = 0; i < 40 * 30; i++)
        o->px[i / 40 * o->stride + i % 40] = 0xFF000000u | (u32)rnd(s, 1 << 24);
    return o;
}

/**
 * Take notes of a group that is as large as the box in it.
 * @param s (CanvasSum*)
 * @param w (f32)
 * @return (void)
 */
static void note_box(CanvasSum* s, f32 w) {
    Canvas* c       = canvas_new_sum(s, 230, 170);
    const Rect r    = {10, 10, w, 40};
    const Paint red = paint_color((Color){1, 0, 0, 1});
    canvas_push_layer(c, r, .5f, BLEND_MULTIPLY, NULL, 0);
    canvas_fill_rect(c, r, &red);
    canvas_pop_layer(c);
    canvas_free(c);
}

/**
 * Test that a box that grows within a tile is painted there when it is alone in its group: the
 * edges of that are not those of the target.
 * @return (void)
 */
static void t_group_grows(void) {
    CanvasSum was = {0}, now = {0};
    Rect d[CANVAS_SUM_RECTS];
    note_box(&was, 60);
    note_box(&now, 101);
    const int n = canvas_sum_diff(&was, &now, d);
    CHECK(n == 1 && d[0].x <= 70 && d[0].x + d[0].w >= 111);
    canvas_sum_free(&was);
    canvas_sum_free(&now);
}

/**
 * Test painting by notes on random pictures.
 * @return (int)
 */
int main(void) {
    const char *seed = getenv("SEED"), *rounds = getenv("ROUNDS");
    g_seed   = seed ? (u32)atoi(seed) : 7;
    g_still  = noise(&g_seed);
    g_moving = noise(&g_seed);
    surface_freeze(g_still);
    t_group_grows();
    f64 part = 0;
    int bad = 0, total = rounds ? atoi(rounds) : 4000, only = -1;
    if (getenv("KIND"))
        only = atoi(getenv("KIND"));
    for (int i = 0; i < total && bad < 5; i++) {
        Op a[OPS + 1] = {0}, b[OPS + 1] = {0};
        const int n = rnd(&g_seed, OPS);
        g_dark      = i & 1;
        W           = i % LARGE_EVERY < 2 ? 1000 : 230;
        H           = i % LARGE_EVERY < 2 ? 1100 : 170;
        for (int k = 0; k <= n; k++) {
            b[k] = (Op){(OpKind)rnd(&g_seed, OP_KINDS), (u32)rnd(&g_seed, 1 << 20)};
            if (only >= 0 && k < n)
                b[k].kind = (OpKind)only;
            if (k < n)
                a[k] = b[k];
        }
        const bool ok = agrees(a, n, b, n + 1, &part);
        CHECK(ok);
        bad += !ok;
        if (!ok)
            explain(a, b, n);
    }
    CHECK(part / total < 0.9);
    printf("painted %.0f%% of the pixels\n", 100 * part / total);
    agrees(NULL, 0, NULL, 0, NULL);
    surface_free(g_still);
    surface_free(g_moving);
    TEST_DONE();
}
