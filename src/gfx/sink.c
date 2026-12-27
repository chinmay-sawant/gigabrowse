#include "internal.h"

#define DETOUR_SCALE 0.75f
#define DETOUR_PIXELS 16000000
#define SIGMA_PIXELS 5.f

/**
 * Create a canvas that hands its drawing to a sink; device space is w by h units large.
 * @param sink (const CanvasSink*)
 * @param w (int)
 * @param h (int)
 * @return (Canvas*)
 */
Canvas* canvas_new_sink(const CanvasSink* sink, int w, int h) {
    Canvas* c         = canvas_new(NULL);
    c->sink           = sink;
    cv_state(c)->clip = cv_state(c)->whole = (IRect){0, 0, w, h};
    return c;
}

/**
 * Tell a sink which text the next glyphs stand for.
 * @param c (Canvas*)
 * @param text (GlyphText)
 * @return (void)
 */
void canvas_note_text(Canvas* c, GlyphText text) { c->text = text; }

/**
 * Append a rect of device space.
 * @param p (Path*)
 * @param r (IRect)
 * @return (void)
 */
static void path_irect(Path* p, IRect r) {
    path_rect(p, (Rect){(f32)r.x0, (f32)r.y0, (f32)(r.x1 - r.x0), (f32)(r.y1 - r.y0)});
}

/**
 * Tell whether a path is an upright rect that holds all of the clip.
 * @param c (const Canvas*)
 * @param p (const Path*)
 * @param m (Mat)
 * @return (bool)
 */
static bool holds_clip(const Canvas* c, const Path* p, Mat m) {
    Rect r;
    const IRect k = cv_state(c)->clip;
    if (m.b != 0 || m.c != 0 || !path_is_rect(p, &r))
        return false;
    const DRect d = mat_drect(m, r);
    return d.x0 <= k.x0 && d.y0 <= k.y0 && d.x1 >= k.x1 && d.y1 >= k.y1;
}

/**
 * Cut the clip with a path, or with its outside.
 * @param c (Canvas*)
 * @param p (const Path*)
 * @param m (Mat)
 * @param evenodd (bool)
 * @param invert (bool)
 * @return (void)
 */
void sink_clip(Canvas* c, const Path* p, Mat m, bool evenodd, bool invert) {
    State* s = cv_state(c);
    if (ir_empty(s->clip))
        return;
    if (!invert) {
        if (holds_clip(c, p, m))
            return;
        s->clip = s->whole = ir_and(s->clip, path_dev_bounds(p, m));
        if (!ir_empty(s->clip))
            c->sink->clip(c->sink->ud, p, m, evenodd);
        return;
    }
    Path all = {0};
    path_append(&all, p, m);
    path_irect(&all, ir_grow(s->clip, 1, 1));
    c->sink->clip(c->sink->ud, &all, MAT_ID, true);
    path_free(&all);
}

/**
 * Start a layer of pixels over an area of device space.
 * @param c (Canvas*)
 * @param bounds (Rect) user space
 * @param opacity (f32)
 * @param blend (Blend)
 * @param f (const Filter*)
 * @param nf (int)
 * @param scale (f32) pixels per unit of device space
 * @return (void)
 */
static void detour(Canvas* c, Rect bounds, f32 opacity, Blend blend, const Filter* f, int nf,
                   f32 scale) {
    State* s        = cv_state(c);
    const State was = *s;
    const size_t at = c->states.n - 1;
    const IRect r   = ir_and(s->clip, drect_out(mat_drect(s->ctm, bounds)));
    const f64 area  = ir_empty(r) ? 1 : (f64)(r.x1 - r.x0) * (f64)(r.y1 - r.y0);
    scale           = MIN(scale, (f32)sqrt(DETOUR_PIXELS / area));
    c->detour       = c->layers.n;
    c->detour_scale = scale;
    s->ctm          = mat_mul((Mat){scale, 0, 0, scale, 0, 0}, s->ctm);
    s->clip         = (IRect){floor_i(was.clip.x0 * scale), floor_i(was.clip.y0 * scale),
                              ceil_i(was.clip.x1 * scale), ceil_i(was.clip.y1 * scale)};
    s->whole        = s->clip;
    canvas_push_layer(c, bounds, opacity, blend, f, nf);
    c->states.p[at] = was;
}

/**
 * Hand over the pixels of a detour that has ended.
 * @param c (Canvas*)
 * @param l (const Layer*)
 * @return (void)
 */
void sink_landed(Canvas* c, const Layer* l) {
    const f32 k   = 1 / c->detour_scale;
    const IRect d = l->dirty;
    c->detour     = 0;
    if (ir_empty(d))
        return;
    const f32 w = (f32)(d.x1 - d.x0), h = (f32)(d.y1 - d.y0);
    c->sink->image(c->sink->ud, l->s, (Rect){(f32)(d.x0 - l->ox), (f32)(d.y0 - l->oy), w, h},
                   (Rect){(f32)d.x0 * k, (f32)d.y0 * k, w * k, h * k}, MAT_ID, true, l->opacity,
                   l->blend);
}

/**
 * Tell whether a sink can be given a paint as it is.
 * @param p (const Paint*)
 * @return (bool)
 */
static bool plain_paint(const Paint* p) {
    return p->kind == PAINT_COLOR || p->kind == PAINT_IMAGE ||
           ((p->kind == PAINT_LINEAR || p->kind == PAINT_RADIAL) && !p->repeat);
}

/**
 * Fill a path.
 * @param c (Canvas*)
 * @param p (const Path*)
 * @param m (Mat)
 * @param evenodd (bool)
 * @param paint (const Paint*)
 * @return (void)
 */
void sink_fill(Canvas* c, const Path* p, Mat m, bool evenodd, const Paint* paint) {
    const State* s = cv_state(c);
    const IRect r  = ir_and(path_dev_bounds(p, m), s->clip);
    Mat inv;
    if (ir_empty(r) || (paint->kind == PAINT_COLOR && !(paint->color.a > 0)))
        return;
    if (plain_paint(paint)) {
        c->sink->fill(c->sink->ud, p, m, evenodd, paint, s->ctm, s->alpha, s->blend);
        return;
    }
    if (!mat_invert(s->ctm, &inv))
        return;
    const Mat to_user = mat_mul(inv, m);
    Path all          = {0};
    canvas_save(c);
    sink_clip(c, p, m, evenodd, false);
    const Rect box = mat_rect(to_user, path_bounds(p));
    path_rect(&all, (Rect){box.x - 2, box.y - 2, box.w + 4, box.h + 4});
    detour(c, path_bounds(&all), 1, cv_state(c)->blend, NULL, 0, DETOUR_SCALE);
    cv_fill_path(c, &all, cv_state(c)->ctm, false, paint);
    canvas_pop_layer(c);
    canvas_restore(c);
    path_free(&all);
}

/**
 * Stroke a path: as a line where the pen stays round, otherwise as the outline of one.
 * @param c (Canvas*)
 * @param p (const Path*)
 * @param s (const Stroke*)
 * @param paint (const Paint*)
 * @return (void)
 */
void sink_stroke(Canvas* c, const Path* p, const Stroke* s, const Paint* paint) {
    const State* st = cv_state(c);
    const Mat m     = st->ctm;
    const f32 a = hypotf(m.a, m.b), b = hypotf(m.c, m.d), dot = m.a * m.c + m.b * m.d;
    if (ir_empty(st->clip))
        return;
    if (paint->kind == PAINT_COLOR && fabsf(a - b) <= 1e-3f * a && fabsf(dot) <= 1e-3f * a * a) {
        if (paint->color.a > 0)
            c->sink->stroke(c->sink->ud, p, m, s, paint, st->alpha, st->blend);
        return;
    }
    Path out = {0};
    path_stroke(p, s, (f32)mat_max_scale(m), &out);
    sink_fill(c, &out, m, false, paint);
    path_free(&out);
}

/**
 * Draw the shadow of an outline: a plain shape without a blur, else pixels as coarse as it allows.
 * @param c (Canvas*)
 * @param shape (const Path*)
 * @param sigma (f32)
 * @param col (Color)
 * @param hole (const Path*)
 * @param inset (bool)
 * @return (void)
 */
void sink_shadow(Canvas* c, const Path* shape, f32 sigma, Color col, const Path* hole, bool inset) {
    const Mat m = cv_state(c)->ctm;
    Mat inv;
    f32 sx, sy;
    if (!(col.a > 0) || !mat_invert(m, &inv))
        return;
    canvas_save(c);
    if (hole)
        sink_clip(c, hole, m, false, true);
    filter_sigma(m, sigma, sigma, &sx, &sy);
    const IRect k = cv_state(c)->clip;
    if (MAX(sx, sy) < 1) {
        const Paint paint = paint_color(col);
        Path out          = {0};
        path_append(&out, shape, m);
        if (inset)
            path_irect(&out, ir_grow(k, 1, 1));
        sink_fill(c, &out, MAT_ID, inset, &paint);
        path_free(&out);
    } else if (!ir_empty(k)) {
        const IRect reach = ir_and(
            k,
            inset ? k : ir_grow(path_dev_bounds(shape, m), ceil_i(3 * sx) + 2, ceil_i(3 * sy) + 2));
        const Rect dev = {(f32)reach.x0, (f32)reach.y0, (f32)(reach.x1 - reach.x0),
                          (f32)(reach.y1 - reach.y0)};
        if (!ir_empty(reach)) {
            detour(c, mat_rect(inv, dev), 1, cv_state(c)->blend, NULL, 0,
                   MIN(DETOUR_SCALE, SIGMA_PIXELS / MAX(sx, sy)));
            canvas_draw_path_shadow(c, shape, sigma, col, NULL, inset);
            canvas_pop_layer(c);
        }
    }
    canvas_restore(c);
}

/**
 * Start a layer: a group of the sink, or pixels when it has filters.
 * @param c (Canvas*)
 * @param bounds (Rect)
 * @param opacity (f32)
 * @param blend (Blend)
 * @param f (const Filter*)
 * @param nf (int)
 * @return (void)
 */
void sink_push(Canvas* c, Rect bounds, f32 opacity, Blend blend, const Filter* f, int nf) {
    if (nf) {
        detour(c, bounds, opacity, blend, f, nf, DETOUR_SCALE);
        return;
    }
    const State* s = cv_state(c);
    const IRect r  = ir_and(s->clip, drect_out(mat_drect(s->ctm, bounds)));
    const State in = {.ctm = s->ctm, .clip = r, .whole = r, .alpha = 1, .tone = s->tone};
    c->sink->push(c->sink->ud, opacity, blend);
    vec_push(&c->layers, (Layer){.base = c->states.n});
    vec_push(&c->states, in);
}

/**
 * End a group of the sink with a mask, or NULL.
 * @param c (Canvas*)
 * @param mask (const Surface*)
 * @param dst (Rect)
 * @param luminance (bool)
 * @return (void)
 */
void sink_pop(Canvas* c, const Surface* mask, Rect dst, bool luminance) {
    const size_t base = cv_layer(c)->base;
    while (c->states.n > base + 1)
        canvas_restore(c);
    c->states.n = base;
    c->layers.n--;
    c->sink->pop(c->sink->ud, mask, dst, cv_state(c)->ctm, luminance);
}

/**
 * Hand glyphs over with the text that was noted for them.
 * @param c (Canvas*)
 * @param font (Font*)
 * @param size (f32)
 * @param g (const GlyphPos*)
 * @param n (int)
 * @param paint (const Paint*)
 * @param bold (f32)
 * @param skew (f32)
 * @return (void)
 */
void sink_glyphs(Canvas* c, Font* font, f32 size, const GlyphPos* g, int n, const Paint* paint,
                 f32 bold, f32 skew) {
    const State* s = cv_state(c);
    if (!ir_empty(s->clip))
        c->sink->glyphs(c->sink->ud, font, size, g, n, paint, bold > 0 ? MIN(bold, 1) : 0, skew,
                        s->ctm, s->alpha, s->blend, &c->text);
    c->text = (GlyphText){0};
}
