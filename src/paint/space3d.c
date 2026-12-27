#include "internal.h"
#include "m4.h"

static const M4 ID4 = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};

/**
 * Return the matrix that moves by x, y in the plane.
 * @param x (f64)
 * @param y (f64)
 * @return (M4)
 */
static M4 shift(f64 x, f64 y) {
    M4 r    = ID4;
    r.m[12] = x;
    r.m[13] = y;
    return r;
}

/**
 * Return the 3D matrix that does what an affine 2D one does.
 * @param a (Mat)
 * @return (M4)
 */
static M4 lift(Mat a) {
    M4 r    = ID4;
    r.m[0]  = (f64)a.a;
    r.m[1]  = (f64)a.b;
    r.m[4]  = (f64)a.c;
    r.m[5]  = (f64)a.d;
    r.m[12] = (f64)a.e;
    r.m[13] = (f64)a.f;
    return r;
}

/**
 * Return the determinant of a 4 by 4 matrix.
 * @param m (const f64*)
 * @return (f64)
 */
static f64 det4(const f64* m) {
    f64 a = m[0] * m[5] - m[1] * m[4], b = m[0] * m[6] - m[2] * m[4], c = m[0] * m[7] - m[3] * m[4],
        d = m[1] * m[6] - m[2] * m[5], e = m[1] * m[7] - m[3] * m[5], f = m[2] * m[7] - m[3] * m[6];
    f64 g = m[8] * m[13] - m[9] * m[12], h = m[8] * m[14] - m[10] * m[12],
        i = m[8] * m[15] - m[11] * m[12], j = m[9] * m[14] - m[10] * m[13],
        k = m[9] * m[15] - m[11] * m[13], l = m[10] * m[15] - m[11] * m[14];
    return a * l - b * k + c * j + d * i - e * h + f * g;
}

/**
 * Return the determinant of a 3 by 3 matrix.
 * @param h (const f64*)
 * @return (f64)
 */
static f64 det3(const f64* h) {
    return h[0] * (h[4] * h[8] - h[5] * h[7]) - h[1] * (h[3] * h[8] - h[5] * h[6]) +
           h[2] * (h[3] * h[7] - h[4] * h[6]);
}

/**
 * Invert a 3 by 3 matrix; false when it is singular or not finite.
 * @param h (const f64*)
 * @param o (f64*)
 * @return (bool)
 */
static bool inv3(const f64* h, f64* o) {
    f64 d = det3(h);
    if (!isfinite(d) || fabs(d) < 1e-12)
        return false;
    const f64 a[9] = {
        h[4] * h[8] - h[5] * h[7], h[2] * h[7] - h[1] * h[8], h[1] * h[5] - h[2] * h[4],
        h[5] * h[6] - h[3] * h[8], h[0] * h[8] - h[2] * h[6], h[2] * h[3] - h[0] * h[5],
        h[3] * h[7] - h[4] * h[6], h[1] * h[6] - h[0] * h[7], h[0] * h[4] - h[1] * h[3]};
    for (int i = 0; i < 9; i++)
        o[i] = a[i] / d;
    return true;
}

/**
 * Return the box whose perspective and preserve-3d hold for b, past anonymous ones and tables.
 * @param b (const Box*)
 * @return (const Box*)
 */
static const Box* parent3d(const Box* b) {
    const Box* p = b->parent;
    while (p && p->kind != BOX_VIEWPORT &&
           (p->anonymous ||
            (p->kind == BOX_TABLE && p->parent && p->parent->kind == BOX_TABLE_WRAPPER)))
        p = p->parent;
    return p;
}

/**
 * Tell whether preserve-3d takes effect on b: grouping properties such as opacity flatten.
 * @param b (const Box*)
 * @return (bool)
 */
static bool keeps_3d(const Box* b) {
    const ComputedStyle* s = b->cs;
    if (b->kind == BOX_INLINE || (b->oof && str_starts(style_text(s, PROP_clip), S("rect("))))
        return false;
    return s->preserve_3d && s->overflow_x == OVF_VISIBLE && s->overflow_y == OVF_VISIBLE &&
           s->opacity >= 1 && !s->nfilter && !s->nbackdrop && !s->clip_path.kind && !s->isolation &&
           !s->mix_blend && !s->nmask && !pt_in_transition(s);
}

/**
 * Tell whether a transform function can move something out of the plane.
 * @param t (const Transform*)
 * @return (bool)
 */
static bool has_depth(const Transform* t) {
    return t->kind == TF_MATRIX3D || t->kind == TF_ROTATE3D || t->kind == TF_PERSPECTIVE ||
           (t->kind == TF_TRANSLATE && t->v[0] != 0) || (t->kind == TF_SCALE && t->v[2] != 1);
}

/**
 * Set the 3D flags of a layer: does it leave the plane, and is it in its parent's 3D space.
 * @param l (Layer*)
 * @return (void)
 */
void pt_classify_3d(Layer* l) {
    const Box *b = l->q->b, *p = parent3d(b);
    const ComputedStyle* s = b->cs;
    if (b->kind == BOX_INLINE || b->kind == BOX_VIEWPORT || l->top)
        return;
    bool any = s->motion || s->ntransform || s->indiv_transform[0] || s->indiv_transform[1] ||
               s->indiv_transform[2];
    for (int i = 0; i < s->ntransform; i++)
        l->d3 |= has_depth(&s->transform[i]);
    for (int i = 0; i < 3; i++)
        if (s->indiv_transform[i])
            l->d3 |= has_depth(s->indiv_transform[i]);
    if (!p || p->kind == BOX_VIEWPORT || !(any || s->preserve_3d || (l->real && l->z >= 0)))
        return;
    if (l->ctx && l->ctx->q->b == p && keeps_3d(p))
        l->in3d = l->ctx->planes = true;
}

/**
 * Return b's own transform in 3D, with the perspective of its parent applied.
 * @param b (const Box*)
 * @param vsx (f32)
 * @param vsy (f32)
 * @return (M4)
 */
static M4 placed(const Box* b, f32 vsx, f32 vsy) {
    M4 m;
    const Box* p = parent3d(b);
    if (!box_transform3d(b, m.m))
        m = ID4;
    if (!p || p->cs->perspective.kind == LEN_NONE || p->kind == BOX_VIEWPORT)
        return m;
    f64 d = MAX(1, (f64)len_resolve(p->cs->perspective, 0));
    Mat o = pt_outer_space(b, p, vsx, vsy);
    f64 x = (f64)(len_resolve(p->cs->persp_x, p->w) - o.e),
        y = (f64)(len_resolve(p->cs->persp_y, p->h) - o.f);
    M4 e = ID4, a = shift(x, y), z = shift(-x, -y);
    e.m[11] = -1 / d;
    m       = m4_mul(&z, &m);
    m       = m4_mul(&e, &m);
    return m4_mul(&a, &m);
}

/**
 * Add the plane of a layer and those of the layers in its 3D space to out.
 * @param l (const Layer*)
 * @param outer (const M4*)
 * @param space (const M4*)
 * @param vsx (f32)
 * @param vsy (f32)
 * @param out (Planes*)
 * @return (void)
 */
static void gather(const Layer* l, const M4* outer, const M4* space, f32 vsx, f32 vsy,
                   Planes* out) {
    const Box* b = l->q->b;
    M4 own = placed(b, vsx, vsy), m = m4_mul(space, &own);
    if (fabs(det4(own.m)) < 1e-30)
        return;
    Plane k      = {.l = l};
    const f64 cx = (f64)b->w / 2, cy = (f64)b->h / 2, w = m.m[3] * cx + m.m[7] * cy + m.m[15];
    k.z                   = (m.m[2] * cx + m.m[6] * cy + m.m[14]) / (fabs(w) > 1e-9 ? w : 1e-9);
    M4 all                = m4_mul(outer, &m);
    static const u8 at[3] = {0, 1, 3};
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            k.h[i * 3 + j] = all.m[at[j] * 4 + at[i]];
    bool shown = true, sane = true;
    for (int i = 0; i < 9; i++)
        sane &= isfinite(k.h[i]) != 0;
    if (b->cs->backface_hidden && sane) {
        f64 h[9], d = det4(m.m);
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
                h[i * 3 + j] = m.m[at[j] * 4 + at[i]];
        f64 c = det3(h);
        shown = !(fabs(d) > 1e-12 ? c / d < -1e-9 : c < -1e-9);
    }
    if (shown && sane) {
        const f64 s = k.h[8];
        k.affine    = s > 0 && fabs(k.h[6]) * (f64)(b->w + 1) < 1e-4 * s &&
                   fabs(k.h[7]) * (f64)(b->h + 1) < 1e-4 * s;
        if (k.affine)
            k.m = (Mat){(f32)(k.h[0] / s), (f32)(k.h[3] / s), (f32)(k.h[1] / s),
                        (f32)(k.h[4] / s), (f32)(k.h[2] / s), (f32)(k.h[5] / s)};
        vec_push(&out->v, k);
    }
    if (!l->planes || out->v.n > 5000)
        return;
    for (u32 i = 0; i < l->nkids; i++) {
        const Layer* c = l->kids[i];
        if (!c->in3d)
            continue;
        M4 o = lift(pt_outer_space(c->q->b, b, vsx, vsy)), in = m4_mul(&m, &o);
        gather(c, outer, &in, vsx, vsy, out);
    }
}

/**
 * List the planes of a 3D space from back to front; those that face away are left out.
 * @param t (const PTree*)
 * @param l (const Layer*)
 * @param root (const Box*)
 * @param vsx (f32)
 * @param vsy (f32)
 * @param out (Planes*)
 * @return (void)
 */
void pt_planes(const PTree* t, const Layer* l, const Box* root, f32 vsx, f32 vsy, Planes* out) {
    UNUSED(t);
    M4 outer = lift(pt_outer_space(l->q->b, root, vsx, vsy));
    gather(l, &outer, &ID4, vsx, vsy, out);
    for (size_t i = 1; i < out->v.n; i++) {
        Plane k  = out->v.p[i];
        size_t j = i;
        for (; j > 0 && out->v.p[j - 1].z > k.z + 1e-3; j--)
            out->v.p[j] = out->v.p[j - 1];
        out->v.p[j] = k;
    }
}

/**
 * Find the point of a plane that shows at x, y; false when it is behind the eye or nowhere.
 * @param k (const Plane*)
 * @param x (f32)
 * @param y (f32)
 * @param out (Point*)
 * @return (bool)
 */
bool pt_unproject(const Plane* k, f32 x, f32 y, Point* out) {
    f64 v[9];
    if (!inv3(k->h, v))
        return false;
    f64 a = v[0] * (f64)x + v[1] * (f64)y + v[2], b = v[3] * (f64)x + v[4] * (f64)y + v[5],
        c = v[6] * (f64)x + v[7] * (f64)y + v[8];
    if (!(c > 1e-12))
        return false;
    *out = (Point){(f32)(a / c), (f32)(b / c)};
    return isfinite(out->x) && isfinite(out->y);
}

/**
 * Map a point by a homography and return its depth in *w; false when it is behind the eye.
 * @param h (const f64*)
 * @param a (Point)
 * @param x (f64*)
 * @param y (f64*)
 * @param w (f64*)
 * @return (bool)
 */
static bool map(const f64* h, Point a, f64* x, f64* y, f64* w) {
    *w = h[6] * (f64)a.x + h[7] * (f64)a.y + h[8];
    if (!(*w > 1e-9))
        return false;
    *x = (h[0] * (f64)a.x + h[1] * (f64)a.y + h[2]) / *w;
    *y = (h[3] * (f64)a.x + h[4] * (f64)a.y + h[5]) / *w;
    return true;
}

/**
 * The bounds of r under h, only what is in front of the eye.
 * @param h (const f64*)
 * @param r (Rect)
 * @param out (Rect*)
 * @return (bool)
 */
static bool map_rect(const f64* h, Rect r, Rect* out) {
    const Point c[4] = {{r.x, r.y}, {r.x + r.w, r.y}, {r.x + r.w, r.y + r.h}, {r.x, r.y + r.h}};
    f64 w[4], x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9, top = 0;
    for (int i = 0; i < 4; i++) {
        w[i] = h[6] * (f64)c[i].x + h[7] * (f64)c[i].y + h[8];
        top  = MAX(top, w[i]);
    }
    const f64 near = MAX(top * 1e-3, 1e-6);
    for (int i = 0; i < 4; i++) {
        int j      = (i + 1) & 3;
        Point q[2] = {c[i]};
        int n      = w[i] >= near ? 1 : 0;
        if ((w[i] >= near) != (w[j] >= near)) {
            f32 t  = (f32)((near - w[i]) / (w[j] - w[i]));
            q[n++] = (Point){c[i].x + (c[j].x - c[i].x) * t, c[i].y + (c[j].y - c[i].y) * t};
        }
        for (int k = 0; k < n; k++) {
            f64 x, y, z;
            if (!map(h, q[k], &x, &y, &z))
                continue;
            x0 = MIN(x0, x);
            y0 = MIN(y0, y);
            x1 = MAX(x1, x);
            y1 = MAX(y1, y);
        }
    }
    if (!(x1 > x0) || !(y1 > y0))
        return false;
    x0   = CLAMP(x0, -1e6, 1e6);
    y0   = CLAMP(y0, -1e6, 1e6);
    x1   = CLAMP(x1, -1e6, 1e6);
    y1   = CLAMP(y1, -1e6, 1e6);
    *out = (Rect){(f32)x0, (f32)y0, (f32)(x1 - x0), (f32)(y1 - y0)};
    return true;
}

/**
 * Return the bounds of all that a layer and its kids paint, in the space of root, without the
 * filters of the layer.
 * @param p (const Painter*)
 * @param l (const Layer*)
 * @param root (const Box*)
 * @param depth (int)
 * @return (Rect)
 */
Rect pt_ink_bare(const Painter* p, const Layer* l, const Box* root, int depth) {
    Rect r = l->q->ink;
    if (l->q->b != root)
        r = mat_rect(pt_layer_space(p->t, l, root, p->vsx, p->vsy), r);
    for (u32 i = 0; i < l->nkids && depth < 100; i++)
        if (!l->kids[i]->in3d && !l->kids[i]->top) {
            const Layer* c = l->kids[i];
            Rect k         = {0}, m;
            if (c->d3 || c->planes) {
                Planes ps = {0};
                pt_planes(p->t, c, root, p->vsx, p->vsy, &ps);
                for (size_t j = 0; j < ps.v.n; j++)
                    if (map_rect(ps.v.p[j].h, pt_ink(p, ps.v.p[j].l, ps.v.p[j].l->q->b, depth + 1),
                                 &m))
                        k = rect_empty(k) ? m : rect_union(k, m);
                vec_free(&ps.v);
            } else
                k = pt_ink(p, c, root, depth + 1);
            r = rect_empty(r) ? k : rect_empty(k) ? r : rect_union(r, k);
        }
    return r;
}

/**
 * Return the bounds of all that a layer and its kids paint, in the space of root.
 * @param p (const Painter*)
 * @param l (const Layer*)
 * @param root (const Box*)
 * @param depth (int)
 * @return (Rect)
 */
Rect pt_ink(const Painter* p, const Layer* l, const Box* root, int depth) {
    Rect r                 = pt_ink_bare(p, l, root, depth);
    const ComputedStyle* s = l->q->b->cs;
    for (int i = 0; i < s->nfilter; i++)
        if (s->filter[i].kind != FILTER_MATRIX)
            r = pt_grow(r, s->filter[i].kind == FILTER_BLUR
                               ? 3 * MAX(s->filter[i].v[0], s->filter[i].v[1])
                               : 3 * s->filter[i].v[2] + fabsf(s->filter[i].v[0]) +
                                     fabsf(s->filter[i].v[1]) + 20);
    return r;
}

/**
 * Paint a layer flat as the root of positions, with its own `clip` applied.
 * @param p (Painter*)
 * @param l (const Layer*)
 * @return (void)
 */
void pt_plane_layer(Painter* p, const Layer* l) {
    if (l->base && l->base->rect && l->base->b == l->q->b) {
        pt_set_space(p, MAT_ID);
        canvas_clip_rect(p->c, pt_snap(p, l->base->r));
    }
    pt_layer(p, l);
}

/**
 * backdrop-filter of a box in perspective: what is behind it is filtered where it stands on the
 * page.
 * @param p (Painter*)
 * @param b (const Box*)
 * @param h (const f64*)
 * @return (void)
 */
static void backdrop(Painter* p, const Box* b, const f64* h) {
    const ComputedStyle* cs = b->cs;
    if (!cs->nbackdrop || !pt_visible(b) || !(cs->opacity > 0))
        return;
    const f32 s     = hypotf(p->base.a, p->base.b);
    const BoxGeom g = pt_geom(p, b, (Rect){0, 0, b->w, b->h}, true, true);
    Path q          = {0};
    Rect r;
    pt_box_path(&q, &g, 0);
    bool ok = s > 0 && map_rect(h, (Rect){0, 0, b->w, b->h}, &r);
    for (size_t i = 0; ok && i < q.pts.n; i++) {
        f64 x, y, w;
        if ((ok = map(h, q.pts.p[i], &x, &y, &w)))
            q.pts.p[i] = (Point){(f32)(x / (f64)s), (f32)(y / (f64)s)};
    }
    if (ok) {
        canvas_save(p->c);
        canvas_set_transform(p->c, (Mat){s, 0, 0, s, 0, 0});
        canvas_clip_path(p->c, &q, false);
        canvas_push_backdrop(p->c, (Rect){r.x / s, r.y / s, r.w / s, r.h / s}, cs->backdrop,
                             cs->nbackdrop);
        canvas_restore(p->c);
    }
    path_free(&q);
}

/**
 * Return how many pixels of a flat picture a CSS px of a plane needs, as much as the part of r
 * nearest to the eye. It goes in steps, so that a picture stays good while the plane moves.
 * @param p (const Painter*)
 * @param b (const Box*) whose plane it is
 * @param h (const f64*)
 * @param r (Rect)
 * @return (f64)
 */
static f64 resolution(const Painter* p, const Box* b, const f64* h, Rect r) {
    f64 s = 0;
    for (int i = 0; i < 5; i++) {
        f64 x, y, w;
        Point q = i == 4 ? (Point){r.x + r.w / 2, r.y + r.h / 2}
                         : (Point){r.x + (i & 1 ? r.w : 0), r.y + (i & 2 ? r.h : 0)};
        if (map(h, q, &x, &y, &w))
            s = MAX(s, MAX(hypot((h[0] - x * h[6]) / w, (h[3] - y * h[6]) / w),
                           hypot((h[1] - x * h[7]) / w, (h[4] - y * h[7]) / w)));
    }
    const f64 base = hypot((f64)p->base.a, (f64)p->base.b);
    const int need = (int)CLAMP(ceil(log2(MAX(s / base, 1e-9)) * 4 - 0.02), -8, 8);
    return base * pow(2, pt_plane_level(b, need) / 4.0);
}

/**
 * Paint a plane in perspective: flat into pixels first, then through h, box space to device.
 * @param p (Painter*)
 * @param k (const Plane*)
 * @param h (const f64*)
 * @return (void)
 */
static void warp(Painter* p, const Plane* k, const f64* h) {
    f64 v[9];
    Canvas* c      = p->c;
    const Layer* l = k->l;
    const Box* b   = l->q->b;
    Rect ink       = pt_ink(p, l, b, 0), dev, back;
    if (rect_empty(ink))
        backdrop(p, b, h);
    if (rect_empty(ink) || !inv3(h, v) || !map_rect(h, pt_grow(ink, 1), &dev))
        return;
    dev = rect_intersect(pt_grow(dev, 1), canvas_clip_device(c));
    if (rect_empty(dev))
        return;
    const int dx = (int)floorf(dev.x), dy = (int)floorf(dev.y), dw = (int)ceilf(dev.x + dev.w) - dx,
              dh   = (int)ceilf(dev.y + dev.h) - dy;
    dev            = (Rect){(f32)dx, (f32)dy, (f32)dw, (f32)dh};
    const Rect all = ink;
    if (map_rect(v, dev, &back))
        ink = rect_intersect(ink, pt_grow(back, 2));
    if (rect_empty(ink))
        return;
    f64 s            = resolution(p, b, h, all);
    const bool whole = pt_plane_fits((f64)all.w * s, (f64)all.h * s);
    const Rect part  = whole ? all : ink;
    if (!whole)
        s = MIN(resolution(p, b, h, ink), MIN(4000 / (f64)part.w, 4000 / (f64)part.h));

    const f64 tw = MAX(ceil((f64)part.w * s - 1e-3), 1), th = MAX(ceil((f64)part.h * s - 1e-3), 1);
    const f64 sx = tw / (f64)part.w, sy = th / (f64)part.h, ox = 1 - (f64)part.x * sx,
              oy   = 1 - (f64)part.y * sy;
    const Mat flat = {(f32)sx, 0, 0, (f32)sy, (f32)ox, (f32)oy};
    PlanePicture pic;
    if (!pt_plane_picture(p, l, flat, (int)tw + 2, (int)th + 2, whole, &pic))
        return;
    f64 to[9];
    for (int i = 0; i < 3; i++) {
        to[i]     = v[i] * sx + v[6 + i] * ox;
        to[3 + i] = v[3 + i] * sy + v[6 + i] * oy;
        to[6 + i] = v[6 + i];
    }
    backdrop(p, b, h);
    canvas_save(c);
    canvas_set_transform(c, MAT_ID);
    if (canvas_notes(c))
        canvas_note(c, dev, true, canvas_name(pic.key, to, sizeof to));
    else
        canvas_draw_warped(c, pic.s, to, dev);
    canvas_restore(c);
    if (pic.own)
        surface_free(pic.s);
}

/**
 * Paint the planes of a 3D space from back to front, warping only those in perspective.
 * @param p (Painter*)
 * @param l (const Layer*)
 * @return (void)
 */
void pt_paint_3d(Painter* p, const Layer* l) {
    Planes ps = {0};
    pt_planes(p->t, l, p->root, p->vsx, p->vsy, &ps);
    const Mat base = p->base;
    p->depth++;
    for (size_t i = 0; i < ps.v.n; i++) {
        const Plane* k = &ps.v.p[i];
        if (!k->affine) {
            f64 h[9];
            for (int j = 0; j < 3; j++) {
                h[j] =
                    (f64)base.a * k->h[j] + (f64)base.c * k->h[3 + j] + (f64)base.e * k->h[6 + j];
                h[3 + j] =
                    (f64)base.b * k->h[j] + (f64)base.d * k->h[3 + j] + (f64)base.f * k->h[6 + j];
                h[6 + j] = k->h[6 + j];
            }
            warp(p, k, h);
            continue;
        }
        const Painter was = *p;
        canvas_save(p->c);
        p->base  = mat_mul(base, k->m);
        p->root  = k->l->q->b;
        p->plane = k->l;
        pt_plane_layer(p, k->l);
        canvas_restore(p->c);
        p->base  = was.base;
        p->root  = was.root;
        p->plane = was.plane;
        p->m     = was.m;
        p->snap  = was.snap;
        p->cull  = was.cull;
    }
    p->depth--;
    vec_free(&ps.v);
}
