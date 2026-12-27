#include "internal.h"

enum { MITER = 10 };

/**
 * Return twice the signed area of a polygon of n points.
 * @param p (const Point*)
 * @param n (size_t)
 * @return (f32)
 */
static f32 area_of(const Point* p, size_t n) {
    f64 a = 0;
    for (size_t i = 0; i < n; i++) {
        const Point u = p[i], v = p[(i + 1) % n];
        a += (f64)(u.x - p[0].x) * (f64)(v.y - p[0].y) - (f64)(v.x - p[0].x) * (f64)(u.y - p[0].y);
    }
    return (f32)a;
}

/**
 * in, moved outwards by `by` everywhere (inwards when negative). The outline of a stroke has both
 * of these: a closed line gives one contour along each side.
 * @param in (const Path*)
 * @param by (f32)
 * @param scale (f32)
 * @param out (Path*)
 * @return (void)
 */
static void moved(const Path* in, f32 by, f32 scale, Path* out) {
    if (fabsf(by) < 1e-3f) {
        path_append(out, in, MAT_ID);
        return;
    }
    size_t pt = 0;
    for (size_t i = 0; i < in->verbs.n;) {
        Path one = {0}, st = {0};
        do {
            const u8 v     = in->verbs.p[i];
            const Point* c = in->pts.p + pt;
            if (v == PATH_MOVE) {
                path_move(&one, c[0].x, c[0].y);
                pt += 1;
            } else if (v == PATH_LINE) {
                path_line(&one, c[0].x, c[0].y);
                pt += 1;
            } else if (v == PATH_QUAD) {
                path_quad(&one, c[0].x, c[0].y, c[1].x, c[1].y);
                pt += 2;
            } else if (v == PATH_CUBIC) {
                path_cubic(&one, c[0].x, c[0].y, c[1].x, c[1].y, c[2].x, c[2].y);
                pt += 3;
            }
            i++;
        } while (i < in->verbs.n && in->verbs.p[i] != PATH_MOVE);
        const Rect b = path_bounds(&one);
        path_close(&one);
        if (by > 0 || MIN(b.w, b.h) > -2 * by)
            path_stroke(&one, &(Stroke){.width = 2 * fabsf(by), .miter = MITER}, scale, &st);
        size_t split = 1;
        while (split < st.verbs.n && st.verbs.p[split] != PATH_MOVE)
            split++;
        const size_t n0 = split - 1, n1 = st.pts.n > n0 ? st.pts.n - n0 : 0;
        if (split < st.verbs.n && n0 > 2 && n1 > 2) {
            const f32 a0 = area_of(st.pts.p, n0), a1 = area_of(st.pts.p + n0, n1);
            const bool first = (fabsf(a0) > fabsf(a1)) == (by > 0);
            const Point* p   = first ? st.pts.p : st.pts.p + n0;
            const size_t n   = first ? n0 : n1;
            for (size_t k = 0; k < n; k++)
                if (k)
                    path_line(out, p[k].x, p[k].y);
                else
                    path_move(out, p[k].x, p[k].y);
            path_close(out);
        }
        path_free(&one);
        path_free(&st);
    }
}

typedef struct BShape {
    Path mid, out, in;
    f32 w;
    u8 style;
    Color c;
    bool two;
} BShape;

/**
 * Free the three paths of a border shape, but not the struct itself.
 * @param s (BShape*)
 * @return (void)
 */
static void shape_free(BShape* s) {
    path_free(&s->mid);
    path_free(&s->out);
    path_free(&s->in);
}

/**
 * The border of all of it is that of one side: the first in flow order that has a style.
 * @param cs (const ComputedStyle*)
 * @return (int)
 */
static int relevant_side(const ComputedStyle* cs) {
    const bool rtl     = cs->direction == 1;
    const int wm       = cs->writing_mode,
              bs       = wm == 0              ? 0
                         : wm == 1 || wm == 3 ? 1
                                              : 3,
              is       = wm == 0            ? rtl ? 1 : 3
                         : (wm == 4) != rtl ? 2
                                            : 0;
    const int order[4] = {bs, is, (bs + 2) & 3, (is + 2) & 3};
    for (int i = 0; i < 4; i++)
        if (cs->border_s[order[i]] > BS_HIDDEN)
            return order[i];
    return bs;
}

/**
 * Build the edges of the border-shape of b, whose border box is bb; false when there is none.
 * @param p (const Painter*)
 * @param b (const Box*)
 * @param bb (Rect)
 * @param o (BShape*)
 * @return (bool)
 */
static bool shape_of(const Painter* p, const Box* b, Rect bb, BShape* o) {
    const ComputedStyle* cs = b->cs;
    if (!cs->border_shape)
        return false;
    *o             = (BShape){.two = cs->border_shape[1].kind != CLIP_NONE};
    const int side = relevant_side(cs);
    const f32 w[4] = {b->bt, b->br, b->bb, b->bl}, scale = p ? hypotf(p->base.a, p->base.b) : 2;
    o->w        = w[side];
    o->style    = cs->border_s[side];
    o->c        = cs->border_c[side];
    Path* to[2] = {o->two ? &o->out : &o->mid, &o->in};
    for (int i = 0; i < 1 + o->two; i++)
        if (!pt_shape_edge(b, cs, &cs->border_shape[i], bb, to[i])) {
            shape_free(o);
            return false;
        }
    if (!o->two) {
        moved(&o->mid, o->w / 2, scale, &o->out);
        moved(&o->mid, -o->w / 2, scale, &o->in);
    }
    return true;
}

/**
 * Append the outer or inner edge of a border-shape to out; false when b has none. p may be NULL.
 * @param p (const Painter*)
 * @param b (const Box*)
 * @param bb (Rect)
 * @param inner (bool)
 * @param out (Path*)
 * @return (bool)
 */
bool pt_bshape_edge(const Painter* p, const Box* b, Rect bb, bool inner, Path* out) {
    BShape s;
    if (!shape_of(p, b, bb, &s))
        return false;
    path_append(out, inner ? &s.in : &s.out, MAT_ID);
    shape_free(&s);
    return true;
}

/**
 * Return bounds of all that is drawn along the border-shape of b, sharp corners included; empty
 * when it has none.
 * @param b (const Box*)
 * @param bb (Rect)
 * @return (Rect)
 */
Rect pt_bshape_bounds(const Box* b, Rect bb) {
    BShape s;
    if (!shape_of(NULL, b, bb, &s))
        return (Rect){0};
    f32 far =
        MAX(s.two ? 0 : s.w / 2, b->cs->outline_s ? b->cs->outline_off + b->cs->outline_w : 0);
    for (int i = 0; i < b->cs->nbox_shadow; i++)
        far = MAX(far, b->cs->box_shadow[i].spread);
    const Path* edge = s.out.pts.n ? &s.out : &s.mid;
    const Rect r     = edge->pts.n ? pt_grow(path_bounds(edge), far * MITER) : (Rect){0};
    shape_free(&s);
    return r;
}

/**
 * Append what a border-shape lets of the content through: its inner edge, moved as far as
 * overflow-clip-margin moves the clip edge from the padding edge; false when b has none.
 * @param p (const Painter*)
 * @param b (const Box*)
 * @param bb (Rect)
 * @param out (Path*)
 * @return (bool)
 */
bool pt_bshape_clip(const Painter* p, const Box* b, Rect bb, Path* out) {
    BShape s;
    if (!shape_of(p, b, bb, &s))
        return false;
    const f32 by = box_padding_rect((Box*)(uintptr_t)b).y - box_clip_edge(b).y;
    moved(&s.in, by, p ? hypotf(p->base.a, p->base.b) : 2, out);
    shape_free(&s);
    return true;
}

/**
 * Clip the canvas to a path, or to nothing when the path is empty.
 * @param p (Painter*)
 * @param q (const Path*)
 * @return (void)
 */
static void clip_to(Painter* p, const Path* q) {
    if (q->pts.n)
        canvas_clip_path(p->c, q, false);
    else
        canvas_clip_rect(p->c, (Rect){0});
}

/**
 * Draw a border w wide along the closed path mid; other styles than dots and double are solid.
 * @param p (Painter*)
 * @param mid (const Path*)
 * @param w (f32)
 * @param style (u8)
 * @param c (Color)
 * @return (void)
 */
static void stroke(Painter* p, const Path* mid, f32 w, u8 style, Color c) {
    if (!(w > 0) || !pt_seen(c))
        return;
    const Paint pt = paint_color(c);
    if (style == BS_DOTTED || style == BS_DASHED) {
        pt_dash_along(p, mid, w, style == BS_DOTTED, c);
        return;
    }
    if (style == BS_DOUBLE && w * p->snap.kx >= 3) {
        const f32 t = w / 3, scale = hypotf(p->base.a, p->base.b);
        for (int i = -1; i < 2; i += 2) {
            Path q = {0};
            moved(mid, (f32)i * t, scale, &q);
            canvas_stroke_path(p->c, &q, &(Stroke){.width = t, .miter = MITER}, &pt);
            path_free(&q);
        }
        return;
    }
    canvas_stroke_path(p->c, mid, &(Stroke){.width = w, .miter = MITER}, &pt);
}

/**
 * Draw the outer or the inset box shadows of a border-shape, the first one on top.
 * @param p (Painter*)
 * @param cs (const ComputedStyle*)
 * @param s (const BShape*)
 * @param inset (bool)
 * @return (void)
 */
static void shadows(Painter* p, const ComputedStyle* cs, const BShape* s, bool inset) {
    const f32 scale = hypotf(p->base.a, p->base.b);
    for (int i = cs->nbox_shadow; i-- > 0;) {
        const Shadow* k = &cs->box_shadow[i];
        if (k->inset != inset || !pt_seen(k->c))
            continue;
        Path q = {0}, at = {0};
        moved(inset ? &s->in : &s->out, inset ? -k->spread : k->spread, scale, &q);
        path_append(&at, &q, pt_translate(k->x, k->y));
        canvas_save(p->c);
        if (inset)
            clip_to(p, &s->in);
        canvas_draw_path_shadow(p->c, &at, k->blur / 2, k->c, inset ? NULL : &s->out, inset);
        canvas_restore(p->c);
        path_free(&q);
        path_free(&at);
    }
}

/**
 * What lies between the edges.
 * @param p (Painter*)
 * @param s (const BShape*)
 * @param style (u8)
 * @param col (Color)
 * @return (void)
 */
static void border(Painter* p, const BShape* s, u8 style, Color col) {
    if (!s->two) {
        stroke(p, &s->mid, s->w, style, col);
        return;
    }
    if (!pt_seen(col))
        return;
    const Paint c = paint_color(col);
    Path q        = {0};
    path_append(&q, &s->out, MAT_ID);
    path_append(&q, &s->in, MAT_ID);
    canvas_save(p->c);
    clip_to(p, &s->out);
    canvas_fill_path(p->c, &q, true, &c);
    canvas_restore(p->c);
    path_free(&q);
}

/**
 * Draw the border of a border-shape in opaque black, for a mask; false when b has none.
 * @param p (Painter*)
 * @param b (const Box*)
 * @param g (const BoxGeom*)
 * @return (bool)
 */
bool pt_bshape_mask(Painter* p, const Box* b, const BoxGeom* g) {
    BShape s;
    if (g->cont || !shape_of(p, b, g->border, &s))
        return false;
    border(p, &s, s.style, (Color){0, 0, 0, 1});
    shape_free(&s);
    return true;
}

/**
 * Paint shadows, background and border along the border-shape of b; false when it has none.
 * @param p (Painter*)
 * @param b (const Box*)
 * @param cs (const ComputedStyle*)
 * @param g (const BoxGeom*)
 * @param bg (bool)
 * @return (bool)
 */
bool pt_bshape_decorate(Painter* p, const Box* b, const ComputedStyle* cs, const BoxGeom* g,
                        bool bg) {
    BShape s;
    if (!cs->border_shape || g->cont || !shape_of(p, b, g->border, &s))
        return false;
    shadows(p, cs, &s, false);
    if (bg && s.out.pts.n) {
        const Rect all = pt_grow(path_bounds(&s.out), 1);
        bool blend     = false;
        for (int i = 0; i < cs->nbg; i++)
            blend |= cs->bg[i].blend && cs->bg[i].img.kind;
        if (blend)
            canvas_push_layer(p->c, all, 1, BLEND_SRC_OVER, NULL, 0);
        for (int i = cs->nbg; i >= 0; i--) {
            const u8 clip = cs->nbg ? cs->bg[MIN(i, cs->nbg - 1)].clip : 0;
            if (i == cs->nbg ? !pt_seen(cs->bg_color) : !cs->bg[i].img.kind)
                continue;
            canvas_save(p->c);
            if (!pt_masked_clip(clip))
                clip_to(p, clip == 0 ? &s.out : &s.in);
            if (clip == 2)
                canvas_clip_rect(p->c, pt_con(g));
            const bool cut = pt_masked_clip(clip);
            if (cut)
                canvas_push_layer(p->c, all, 1, BLEND_SRC_OVER, NULL, 0);
            if (i == cs->nbg) {
                const Paint c = paint_color(cs->bg_color);
                canvas_fill_rect(p->c, all, &c);
            } else
                pt_bg_layers(p, &cs->bg[i], 1, b, cs, g, &all, false);
            if (cut) {
                canvas_push_layer(p->c, all, 1, BLEND_DST_IN, NULL, 0);
                pt_clip_mask(p, b, cs, g, clip);
                canvas_pop_layer(p->c);
                canvas_pop_layer(p->c);
            }
            canvas_restore(p->c);
        }
        if (blend)
            canvas_pop_layer(p->c);
    }
    shadows(p, cs, &s, true);
    border(p, &s, s.style, s.c);
    shape_free(&s);
    return true;
}

/**
 * Draw an outline w wide and off away from the border-shape of b; false when it has none.
 * @param p (Painter*)
 * @param b (const Box*)
 * @param cs (const ComputedStyle*)
 * @param r (Rect)
 * @param w (f32)
 * @param off (f32)
 * @return (bool)
 */
bool pt_bshape_outline(Painter* p, const Box* b, const ComputedStyle* cs, Rect r, f32 w, f32 off) {
    BShape s;
    if (!cs->border_shape || !shape_of(p, b, r, &s))
        return false;
    Path q          = {0};
    const bool ring = cs->outline_s == 1;
    if (ring)
        w = MAX(w, 2);
    moved(&s.out, off + w / 2, hypotf(p->base.a, p->base.b), &q);
    stroke(p, &q, w, ring ? BS_SOLID : cs->outline_s, ring ? pt_focus_color(cs) : cs->outline_c);
    path_free(&q);
    shape_free(&s);
    return true;
}
