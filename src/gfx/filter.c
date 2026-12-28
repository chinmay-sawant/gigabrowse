#include "internal.h"

/**
 * Convert a user-space blur to a sigma per device axis, limited to SIGMA_MAX.
 * @param m (Mat)
 * @param sx (f32)
 * @param sy (f32)
 * @param dx (f32*)
 * @param dy (f32*)
 * @return (void)
 */
void filter_sigma(Mat m, f32 sx, f32 sy, f32* dx, f32* dy) {
    sx  = (f32)clampd(sx, 0, 1e6);
    sy  = (f32)clampd(sy, 0, 1e6);
    *dx = (f32)clampd(hypot((f64)m.a * sx, (f64)m.c * sy), 0, SIGMA_MAX);
    *dy = (f32)clampd(hypot((f64)m.b * sx, (f64)m.d * sy), 0, SIGMA_MAX);
}

/**
 * Return the offset of a drop-shadow filter in whole device pixels.
 * @param f (const Filter*)
 * @param m (Mat)
 * @param dx (int*)
 * @param dy (int*)
 * @return (void)
 */
static void shadow_offset(const Filter* f, Mat m, int* dx, int* dy) {
    *dx = (int)clampd(nearbyint((f64)m.a * f->v[0] + (f64)m.c * f->v[1]), -1e6, 1e6);
    *dy = (int)clampd(nearbyint((f64)m.b * f->v[0] + (f64)m.d * f->v[1]), -1e6, 1e6);
}

/**
 * Return how far a filter chain can move content, in device pixels per axis.
 * @param f (const Filter*)
 * @param n (int)
 * @param ctm (Mat)
 * @param ox (int*)
 * @param oy (int*)
 * @return (void)
 */
void filter_outset(const Filter* f, int n, Mat ctm, int* ox, int* oy) {
    i64 x = 0, y = 0;
    f32 sx, sy;
    int dx, dy;
    for (int i = 0; i < n; i++) {
        if (f[i].kind == FILTER_BLUR) {
            filter_sigma(ctm, f[i].v[0], f[i].v[1], &sx, &sy);
            x += blur_extent(sx);
            y += blur_extent(sy);
        } else if (f[i].kind == FILTER_DROP_SHADOW) {
            filter_sigma(ctm, f[i].v[2], f[i].v[2], &sx, &sy);
            shadow_offset(&f[i], ctm, &dx, &dy);
            x += blur_extent(sx) + abs(dx);
            y += blur_extent(sy) + abs(dy);
        }
    }
    *ox = (int)MIN(x, 1 << 24);
    *oy = (int)MIN(y, 1 << 24);
}

/**
 * Draw the shadow of a surface's region beneath its content and grow the region by it.
 * @param s (Surface*)
 * @param ox (int)
 * @param oy (int)
 * @param full (IRect)
 * @param region (IRect*)
 * @param f (const Filter*)
 * @param ctm (Mat)
 * @return (void)
 */
static void drop_shadow(Surface* s, int ox, int oy, IRect full, IRect* region, const Filter* f,
                        Mat ctm) {
    f32 sx, sy;
    int dx, dy;
    filter_sigma(ctm, f->v[2], f->v[2], &sx, &sy);
    shadow_offset(f, ctm, &dx, &dy);
    int ex = blur_extent(sx), ey = blur_extent(sy);

    IRect want = ir_grow((IRect){full.x0 - dx, full.y0 - dy, full.x1 - dx, full.y1 - dy}, ex, ey);
    IRect a    = ir_and(ir_grow(*region, ex, ey), want);
    if (ir_empty(a))
        return;
    IRect shadow = ir_and((IRect){a.x0 + dx, a.y0 + dy, a.x1 + dx, a.y1 + dy}, full);
    int w = a.x1 - a.x0, h = a.y1 - a.y0;
    if (ir_empty(shadow) || (i64)w * h > 1 << 30)
        return;
    u8* m     = xcalloc((size_t)w * (size_t)h, 1);
    IRect src = ir_and(a, *region);
    for (int y = src.y0; y < src.y1; y++) {
        const u32* p = s->px + (size_t)(y - oy) * (size_t)s->stride - ox;
        u8* d        = m + (size_t)(y - a.y0) * (size_t)w - a.x0;
        for (int x = src.x0; x < src.x1; x++)
            d[x] = (u8)(p[x] >> 24);
    }
    blur_a8(m, w, a, (IRect){a.x0, shadow.y0 - dy, a.x1, shadow.y1 - dy}, sx, sy);
    u32 col = color_premul(f->color, 1), *tmp = xreallocarray(NULL, (size_t)w, 4);
    for (int y = shadow.y0; y < shadow.y1; y++) {
        int n  = shadow.x1 - shadow.x0;
        u32* p = s->px + (size_t)(y - oy) * (size_t)s->stride + (shadow.x0 - ox);
        memset(tmp, 0, (size_t)n * 4);
        solid_over_mask(tmp, n, col,
                        m + (size_t)(y - dy - a.y0) * (size_t)w + (shadow.x0 - dx - a.x0));
        span_over(tmp, p, n);
        memcpy(p, tmp, (size_t)n * 4);
    }
    free(tmp);
    free(m);
    *region = ir_or(*region, shadow);
}

/**
 * Tell whether a filter gives transparent pixels alpha.
 * @param f (const Filter*)
 * @return (bool)
 */
bool filter_fills(const Filter* f) { return f->kind == FILTER_MATRIX && f->v[19] > 0; }

/**
 * Run a filter chain on the touched region of a surface in place; the region grows with it.
 * @param s (Surface*)
 * @param ox (int)
 * @param oy (int)
 * @param region (IRect*)
 * @param need (IRect)
 * @param f (const Filter*)
 * @param n (int)
 * @param ctm (Mat)
 * @return (void)
 */
void filter_surface(Surface* s, int ox, int oy, IRect* region, IRect need, const Filter* f, int n,
                    Mat ctm) {
    IRect full = {ox, oy, ox + s->w, oy + s->h};
    int near   = n;
    while (near > 0 && f[near - 1].kind == FILTER_MATRIX)
        near--;
    for (int i = 0; i < n; i++) {
        if (filter_fills(&f[i]))
            *region = full;
        IRect r = ir_and(*region, full);
        if (ir_empty(r))
            continue;
        if (f[i].kind == FILTER_BLUR) {
            f32 sx, sy;
            filter_sigma(ctm, f[i].v[0], f[i].v[1], &sx, &sy);
            *region = r = ir_and(ir_grow(r, blur_extent(sx), blur_extent(sy)), full);
            blur_rgba(s->px + (size_t)(r.y0 - oy) * (size_t)s->stride + (r.x0 - ox), s->stride, r,
                      i + 1 >= near ? need : r, sx, sy);
        } else if (f[i].kind == FILTER_MATRIX) {
            r = i >= near ? ir_and(r, need) : r;
            for (int y = r.y0; y < r.y1; y++)
                color_matrix(s->px + (size_t)(y - oy) * (size_t)s->stride + (r.x0 - ox),
                             r.x1 - r.x0, f[i].v);
        } else if (f[i].kind == FILTER_DROP_SHADOW)
            drop_shadow(s, ox, oy, full, region, &f[i], ctm);
    }
}

/**
 * Map any index into 0..n-1 by reflection at both ends.
 * @param i (i64)
 * @param n (int)
 * @return (int)
 */
static int mirror(i64 i, int n) {
    i %= 2 * (i64)n;
    if (i < 0)
        i += 2 * (i64)n;
    return (int)(i < n ? i : 2 * (i64)n - 1 - i);
}

/**
 * Draw box as filtered from s, which holds what of box can reach the clip, from ox, oy on.
 * @param c (Canvas*)
 * @param s (const Surface*)
 * @param ox (int)
 * @param oy (int)
 * @param box (IRect)
 * @param f (const Filter*)
 * @param n (int)
 * @return (void)
 */
void backdrop_draw(Canvas* c, const Surface* s, int ox, int oy, IRect box, const Filter* f, int n) {
    State* st  = cv_state(c);
    IRect area = ir_and(box, st->clip);
    int ex, ey;
    if (ir_empty(area))
        return;
    filter_outset(f, n, st->ctm, &ex, &ey);
    IRect g    = ir_grow(area, ex, ey);
    Surface* t = surface_new(g.x1 - g.x0, g.y1 - g.y0);
    if (!t)
        return;
    i32* map = xreallocarray(NULL, (size_t)t->w, sizeof *map);
    for (int x = 0; x < t->w; x++)
        map[x] = box.x0 - ox + mirror((i64)g.x0 + x - box.x0, box.x1 - box.x0);
    const int in = CLAMP(box.x0 - g.x0, 0, t->w), out = CLAMP(box.x1 - g.x0, 0, t->w);
    for (int y = 0; y < t->h; y++) {
        const u32* p =
            s->px + (size_t)(box.y0 - oy + mirror((i64)g.y0 + y - box.y0, box.y1 - box.y0)) *
                        (size_t)s->stride;
        u32* d = t->px + (size_t)y * (size_t)t->stride;
        for (int x = 0; x < in; x++)
            d[x] = p[map[x]];
        if (out > in)
            memcpy(d + in, p + map[in], (size_t)(out - in) * sizeof *d);
        for (int x = MAX(in, out); x < t->w; x++)
            d[x] = p[map[x]];
    }
    free(map);
    IRect region;
    region = ir_move(g, c->ax, c->ay);
    filter_surface(t, region.x0, region.y0, &region, ir_move(area, c->ax, c->ay), f, n, st->ctm);
    Blit b;
    if (blit_begin(&b, c, area)) {
        b.blend = BLEND_SRC_OVER;
        shader_init_copy(&b.sh, t, g.x0, g.y0, 1);
        for (int y = b.clip.y0; y < b.clip.y1; y++)
            blit_run(&b, y, b.clip.x0, b.clip.x1 - b.clip.x0, NULL, 255);
        shader_free(&b.sh);
    }
    surface_free(t);
}

/**
 * Copy the pixels r of a layer into t, whose first pixel is at the device position x, y.
 * @param L (const Layer*)
 * @param r (IRect)
 * @param t (Surface*)
 * @param x (int)
 * @param y (int)
 * @return (void)
 */
void layer_read(const Layer* L, IRect r, Surface* t, int x, int y) {
    r = ir_and(r, L->area);
    if (ir_empty(r) || !L->s)
        return;
    for (int i = r.y0; i < r.y1; i++)
        memcpy(t->px + (size_t)(i - y) * (size_t)t->stride + (r.x0 - x),
               L->s->px + (size_t)(i - L->oy) * (size_t)L->s->stride + (r.x0 - L->ox),
               (size_t)(r.x1 - r.x0) * 4);
}

/**
 * Return the index of the layer up levels out, the bottom one when there are fewer.
 * @param c (const Canvas*)
 * @param up (int)
 * @return (size_t)
 */
static size_t layer_at(const Canvas* c, int up) {
    const size_t back = (size_t)MAX(up, 0);
    return back < c->layers.n ? c->layers.n - 1 - back : 0;
}

/**
 * Replace the pixels of bounds in the current layer by a filtered copy (backdrop-filter).
 * @param c (Canvas*)
 * @param bounds (Rect)
 * @param f (const Filter*)
 * @param n (int)
 * @return (void)
 */
void canvas_push_backdrop(Canvas* c, Rect bounds, const Filter* f, int n) {
    canvas_draw_backdrop(c, 0, bounds, f, n);
}

/**
 * Draw a filtered copy of what lies in bounds of the layer up levels out into this one.
 * @param c (Canvas*)
 * @param up (int)
 * @param bounds (Rect)
 * @param f (const Filter*)
 * @param n (int)
 * @return (void)
 */
void canvas_draw_backdrop(Canvas* c, int up, Rect bounds, const Filter* f, int n) {
    const State* st = cv_state(c);
    if (n > 0)
        cv_look(c, layer_at(c, up), drect_out(mat_drect(st->ctm, bounds)));
    if (c->sum) {
        if (n > 0)
            sum_backdrop(c, drect_out(mat_drect(st->ctm, bounds)),
                         sum_filters(sum_bytes(SUM_BACKDROP, &up, sizeof up), f, n));
        return;
    }
    const size_t at  = layer_at(c, up);
    const Layer* L   = &c->layers.p[at];
    const IRect box  = ir_and(drect_out(mat_drect(st->ctm, bounds)), L->area),
                area = ir_and(box, st->clip);
    int ex, ey;
    if (n <= 0 || ir_empty(area))
        return;
    filter_outset(f, n, st->ctm, &ex, &ey);
    if (c->rec)
        rec_backdrop(c, at, box, ir_and(box, ir_grow(area, ex, ey)), f, n);
    else if (L->s)
        backdrop_draw(c, L->s, L->ox, L->oy, box, f, n);
}

/**
 * Copy the pixels of bounds from the layer up levels out; at gets their device rect.
 * @param c (Canvas*)
 * @param up (int)
 * @param bounds (Rect)
 * @param at (Rect*)
 * @return (Surface*)
 */
Surface* canvas_copy_backdrop(Canvas* c, int up, Rect bounds, Rect* at) {
    const State* st = cv_state(c);
    cv_look(c, layer_at(c, up), drect_out(mat_drect(st->ctm, bounds)));
    if (c->sum) {
        static u64 times;
        times++;
        sum_backdrop(c, drect_out(mat_drect(st->ctm, bounds)),
                     sum_bytes(SUM_COPY, &times, sizeof times));
        return NULL;
    }
    const size_t k = layer_at(c, up);
    const Layer* L = &c->layers.p[k];
    const IRect r  = ir_and(ir_and(drect_out(mat_drect(st->ctm, bounds)), L->area), st->clip);
    if (ir_empty(r) || (!L->s && !c->rec))
        return NULL;
    *at = (Rect){(f32)r.x0, (f32)r.y0, (f32)(r.x1 - r.x0), (f32)(r.y1 - r.y0)};
    if (c->rec)
        return rec_read(c, k, r);
    Surface* t = surface_new(r.x1 - r.x0, r.y1 - r.y0);
    if (t)
        layer_read(L, r, t, r.x0, r.y0);
    return t;
}
