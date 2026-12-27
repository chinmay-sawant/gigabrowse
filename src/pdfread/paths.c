#include "render.h"

/**
 * Return an operand as a number; 0 when it is missing.
 * @param r (const Render*)
 * @param i (int)
 * @return (f32)
 */
static f32 num(const Render* r, int i) { return i < r->nargs ? (f32)obj_num(r->arg[i], 0) : 0; }

/**
 * Add a curve from the current point.
 * @param r (Render*)
 * @param a (f32)
 * @param b (f32)
 * @param c (f32)
 * @param d (f32)
 * @param e (f32)
 * @param f (f32)
 * @return (void)
 */
static void curve(Render* r, f32 a, f32 b, f32 c, f32 d, f32 e, f32 f) {
    path_cubic(&r->path, a, b, c, d, e, f);
    r->px = e;
    r->py = f;
}

/**
 * Fill a path given in user space with an ink. stroke: the alpha is that of strokes.
 * @param r (Render*)
 * @param p (const Path*)
 * @param evenodd (bool)
 * @param ink (const Ink*)
 * @param stroke (bool)
 * @return (void)
 */
void fill_with(Render* r, const Path* p, bool evenodd, const Ink* ink, bool stroke) {
    state_ctm(r);
    if (ink->cs->kind != CS_PATTERN) {
        Paint paint = paint_color(ink->color);
        state_ink(r, stroke);
        canvas_fill_path(r->c, p, evenodd, &paint);
        return;
    }
    canvas_save(r->c);
    canvas_clip_path(r->c, p, evenodd);
    pattern_fill(r, ink, stroke);
    canvas_restore(r->c);
}

/**
 * Return the greatest factor by which a matrix lengthens anything.
 * @param m (Mat)
 * @return (f32)
 */
static f32 scale_of(Mat m) { return MAX(hypotf(m.a, m.b), hypotf(m.c, m.d)); }

/**
 * Stroke a path given in user space.
 * @param r (Render*)
 * @param p (const Path*)
 * @return (void)
 */
void stroke_with(Render* r, const Path* p) {
    const GState* g = &r->gs;
    f32 k           = scale_of(g->ctm);
    if (!(k > 0) || !isfinite(k))
        return;
    f32 thin = g->width > 0 ? 0.25f / k : 1 / k;
    Stroke s = {.width    = MAX(g->width, thin),
                .miter    = g->miter,
                .cap      = g->cap,
                .join     = g->join,
                .dash     = g->ndash ? g->dash : NULL,
                .ndash    = g->ndash,
                .dash_off = g->dash_off};
    state_ctm(r);
    if (g->stroke.cs->kind != CS_PATTERN) {
        Paint paint = paint_color(g->stroke.color);
        state_ink(r, true);
        canvas_stroke_path(r->c, p, &s, &paint);
        return;
    }
    Path outline = {0};
    path_stroke(p, &s, k, &outline);
    fill_with(r, &outline, false, &g->stroke, true);
    path_free(&outline);
}

/**
 * Paint the path, then make it the clip when W came before, and drop it.
 * @param r (Render*)
 * @param fill (bool)
 * @param stroke (bool)
 * @param evenodd (bool)
 * @return (void)
 */
void paint_path(Render* r, bool fill, bool stroke, bool evenodd) {
    if (r->c && !r->hidden) {
        if (fill)
            fill_with(r, &r->path, evenodd, &r->gs.fill, false);
        if (stroke)
            stroke_with(r, &r->path);
    }
    if (r->clip && r->c) {
        state_ctm(r);
        canvas_clip_path(r->c, &r->path, r->clip == 2);
    }
    r->clip         = 0;
    r->path.verbs.n = 0;
    r->path.pts.n   = 0;
}

/**
 * Add a rectangle.
 * @param r (Render*)
 * @return (void)
 */
static void rectangle(Render* r) {
    f32 x = num(r, 0), y = num(r, 1), w = num(r, 2), h = num(r, 3);
    path_move(&r->path, x, y);
    path_line(&r->path, x + w, y);
    path_line(&r->path, x + w, y + h);
    path_line(&r->path, x, y + h);
    path_close(&r->path);
    r->px = x;
    r->py = y;
}

/**
 * Do an operator that builds the path. False: it is one that paints.
 * @param r (Render*)
 * @param op (const char*)
 * @return (bool)
 */
static bool build_op(Render* r, const char* op) {
    if (r->path.pts.n > 8u << 20)
        return op[1] == 0 && strchr("mlcvyh", op[0]);
    if (!strcmp(op, "re")) {
        rectangle(r);
        return true;
    }
    if (op[1])
        return false;
    switch (op[0]) {
    case 'm':
        r->px = num(r, 0);
        r->py = num(r, 1);
        path_move(&r->path, r->px, r->py);
        return true;
    case 'l':
        r->px = num(r, 0);
        r->py = num(r, 1);
        path_line(&r->path, r->px, r->py);
        return true;
    case 'c':
        curve(r, num(r, 0), num(r, 1), num(r, 2), num(r, 3), num(r, 4), num(r, 5));
        return true;
    case 'v':
        curve(r, r->px, r->py, num(r, 0), num(r, 1), num(r, 2), num(r, 3));
        return true;
    case 'y':
        curve(r, num(r, 0), num(r, 1), num(r, 2), num(r, 3), num(r, 2), num(r, 3));
        return true;
    case 'h':
        path_close(&r->path);
        return true;
    default:
        return false;
    }
}

/**
 * Do an operator that builds or paints a path.
 * @param r (Render*)
 * @param op (const char*)
 * @return (void)
 */
void path_op(Render* r, const char* op) {
    if (build_op(r, op))
        return;
    bool star = op[1] == '*';
    switch (op[0]) {
    case 'W':
        r->clip = star ? 2 : 1;
        break;
    case 'n':
        paint_path(r, false, false, false);
        break;
    case 'f':
    case 'F':
        paint_path(r, true, false, star);
        break;
    case 's':
    case 'b':
        path_close(&r->path);
        paint_path(r, op[0] == 'b', true, star);
        break;
    default:
        paint_path(r, op[0] == 'B', true, star);
    }
}
