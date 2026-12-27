#include "internal.h"

typedef struct Ring {
    Painter* p;
    Rect o;
    const f32* rad;
    const f32* w;
    bool round, solid[4];
    f32 dx, dy;
} Ring;

/**
 * Append the outline at a fraction `at` of the border width, 0 the outer edge and 1 the inner.
 * @param r (const Ring*)
 * @param at (f32)
 * @param out (Path*)
 * @return (void)
 */
static void ring_edge(const Ring* r, f32 at, Path* out) {
    const f32* w   = r->w;
    const Rect box = {r->o.x + r->dx, r->o.y + r->dy, r->o.w - 2 * r->dx, r->o.h - 2 * r->dy};
    box_path(out, box, r->rad,
             (f32[4]){w[0] * at - r->dy, w[1] * at - r->dx, w[2] * at - r->dy, w[3] * at - r->dx});
}

/**
 * Append a path drawn backwards.
 * @param out (Path*)
 * @param q (const Path*)
 * @return (void)
 */
static void append_reversed(Path* out, const Path* q) {
    size_t pt = q->pts.n;
    bool open = false, closed = false;
    for (size_t i = q->verbs.n; i-- > 0;) {
        const u8 verb = q->verbs.p[i];
        if (verb == PATH_CLOSE) {
            closed = true;
            continue;
        }
        const Point* p = &q->pts.p[--pt];
        if (!open && verb != PATH_MOVE)
            path_move(out, p->x, p->y);
        open = verb != PATH_MOVE;
        if (verb == PATH_LINE)
            path_line(out, p[-1].x, p[-1].y);
        else if (verb == PATH_QUAD) {
            path_quad(out, p[-1].x, p[-1].y, p[-2].x, p[-2].y);
            pt--;
        } else if (verb == PATH_CUBIC) {
            path_cubic(out, p[-1].x, p[-1].y, p[-2].x, p[-2].y, p[-3].x, p[-3].y);
            pt -= 2;
        } else {
            if (closed)
                path_close(out);
            closed = false;
        }
    }
}

/**
 * Append the band between two fractions of the border width, to be filled nonzero. The inner edge
 * runs the other way, so that it cancels the outer one exactly where a side has no width; with the
 * even-odd rule a hairline would be left there on slanted edges.
 * @param r (const Ring*)
 * @param from (f32)
 * @param to (f32)
 * @param out (Path*)
 * @return (void)
 */
static void ring_path(const Ring* r, f32 from, f32 to, Path* out) {
    Path inner = {0};
    ring_edge(r, from, out);
    ring_edge(r, to, &inner);
    append_reversed(out, &inner);
    path_free(&inner);
}

/**
 * Fill the band between two fractions of the border width on all sides in one colour.
 * @param r (const Ring*)
 * @param from (f32)
 * @param to (f32)
 * @param c (Color)
 * @return (void)
 */
static void band(const Ring* r, f32 from, f32 to, Color c) {
    Paint pt = paint_color(c);
    if (!r->round && from == 0 && to == 1) {
        const Rect o = r->o;
        const f32* w = r->w;
        if (w[0] + w[2] >= o.h || w[1] + w[3] >= o.w) {
            canvas_fill_rect(r->p->c, o, &pt);
            return;
        }
        canvas_fill_rect(r->p->c, (Rect){o.x, o.y, o.w, w[0]}, &pt);
        canvas_fill_rect(r->p->c, (Rect){o.x, o.y + o.h - w[2], o.w, w[2]}, &pt);
        canvas_fill_rect(r->p->c, (Rect){o.x, o.y + w[0], w[3], o.h - w[0] - w[2]}, &pt);
        canvas_fill_rect(r->p->c, (Rect){o.x + o.w - w[1], o.y + w[0], w[1], o.h - w[0] - w[2]},
                         &pt);
        return;
    }
    Path q = {0};
    ring_path(r, from, to, &q);
    canvas_fill_path(r->p->c, &q, false, &pt);
    path_free(&q);
}

/**
 * Move the largest component of c by `by`, keeping the hue and the alpha.
 * @param c (Color)
 * @param by (f32)
 * @return (Color)
 */
static Color shade(Color c, f32 by) {
    f32 v = MAX(c.r, MAX(c.g, c.b)), to = CLAMP(v + by, 0, 1), k = v > 0 ? to / v : 0;
    return v > 0 ? (Color){c.r * k, c.g * k, c.b * k, c.a} : (Color){to, to, to, c.a};
}

/**
 * Return the colour of a side of an inset (sunken) or outset border, lit or in shadow.
 * @param c (Color)
 * @param side (int)
 * @param sunken (bool)
 * @return (Color)
 */
static Color bevel(Color c, int side, bool sunken) {
    bool lit = (side == 1 || side == 2) == sunken;
    f32 v    = MAX(c.r, MAX(c.g, c.b));
    if (v < 0.13f)
        return shade(c, lit ? 0.66f : 0.33f);
    return !lit ? shade(c, -0.33f) : v < 0.92f ? shade(c, 0.33f) : c;
}

/**
 * Return the part of a border w wide that each line of a double one takes, in whole pixels.
 * @param p (const Painter*)
 * @param w (f32)
 * @return (f32)
 */
static f32 double_line(const Painter* p, f32 w) {
    f32 d = w * p->snap.kx;
    return MAX(1, roundf(d / 3)) / MAX(d, 1e-3f);
}

/**
 * Draw dots or dashes w wide from a to b, spaced so that a whole number of them fits.
 * @param p (Painter*)
 * @param a (Point)
 * @param b (Point)
 * @param w (f32)
 * @param dots (bool)
 * @param c (Color)
 * @return (void)
 */
static void dash_line(Painter* p, Point a, Point b, f32 w, bool dots, Color c) {
    f32 len = hypotf(b.x - a.x, b.y - a.y), ux, uy;
    if (!(len > 0) || !(w > 0))
        return;
    ux        = (b.x - a.x) / len;
    uy        = (b.y - a.y) / len;
    Paint pt  = paint_color(c);
    Path q    = {0};
    bool fine = w * p->snap.kx < 2.5f;
    if (dots && !fine) {
        a.x += ux * w / 2;
        a.y += uy * w / 2;
        len -= w;
        f32 n = MAX(1, roundf(len / (2 * w))), dash[2] = {0, len / n};
        path_move(&q, a.x, a.y);
        path_line(&q, a.x + ux * (len + w * 0.01f), a.y + uy * (len + w * 0.01f));
        canvas_stroke_path(
            p->c, &q, &(Stroke){.width = w, .miter = 4, .cap = CAP_ROUND, .dash = dash, .ndash = 2},
            &pt);
    } else {
        f32 on  = dots     ? w
                  : w >= 3 ? 2 * w
                           : 3 * w,
            off = dots || w >= 3 ? w : 2 * w, n = MAX(0, roundf((len - on) / (on + off)));
        if (n > 0)
            off = (len - on * (n + 1)) / n;
        if (off <= 0) {
            off = 0;
            n   = 0;
            on  = len;
        }
        f32 dash[2] = {on, off};
        path_move(&q, a.x, a.y);
        path_line(&q, b.x, b.y);
        canvas_stroke_path(
            p->c, &q, &(Stroke){.width = w, .miter = 4, .dash = dash, .ndash = n > 0 ? 2 : 0}, &pt);
    }
    path_free(&q);
}

/**
 * Draw a whole number of dots or dashes, w wide, along a closed path.
 * @param p (Painter*)
 * @param q (const Path*)
 * @param w (f32)
 * @param dots (bool)
 * @param c (Color)
 * @return (void)
 */
void pt_dash_along(Painter* p, const Path* q, f32 w, bool dots, Color c) {
    f32 len     = path_length(q),
        on      = dots     ? 0
                  : w >= 3 ? 2 * w
                           : 3 * w,
        off     = dots     ? 2 * w
                  : w >= 3 ? w
                           : 2 * w,
        n       = MAX(1, roundf(len / (on + off)));
    f32 dash[2] = {on, MAX(0, len / n - on)};
    Paint pt    = paint_color(c);
    canvas_stroke_path(p->c, q,
                       &(Stroke){.width = w,
                                 .miter = 4,
                                 .cap   = dots ? CAP_ROUND : CAP_BUTT,
                                 .dash  = dash,
                                 .ndash = dash[1] > 0 ? 2 : 0},
                       &pt);
}

/**
 * Draw dots or dashes around the middle of the whole band; a clip selects the side.
 * @param r (const Ring*)
 * @param w (f32)
 * @param dots (bool)
 * @param c (Color)
 * @return (void)
 */
static void dash_round(const Ring* r, f32 w, bool dots, Color c) {
    Path q = {0};
    ring_edge(r, 0.5f, &q);
    pt_dash_along(r->p, &q, w, dots, c);
    path_free(&q);
}

/**
 * Append the outline of side i, cut along the lines through its corners.
 * @param r (const Ring*)
 * @param i (int)
 * @param q (Path*)
 * @return (void)
 */
static void side_shape(const Ring* r, int i, Path* q) {
    const Rect o     = r->o;
    const f32* w     = r->w;
    const Point c[4] = {{o.x, o.y}, {o.x + o.w, o.y}, {o.x + o.w, o.y + o.h}, {o.x, o.y + o.h}},
                d[4] = {{w[3], w[0]}, {-w[1], w[0]}, {-w[1], -w[2]}, {w[3], -w[2]}};
    f32 t            = 1;
    if (r->round) {
        f32 h = w[1] + w[3], v = w[0] + w[2];
        t = MIN(h > 0 ? o.w / h : 1e6f, v > 0 ? o.h / v : 1e6f);
        t = MAX(1, t);
    }
    int j = (i + 1) & 3;

    const Point along[4] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}}, u = along[i], next = along[j],
                prev = along[(i + 3) & 3];
    f32 e = 1 / MAX(0.01f, r->p->snap.kx), ej = j > i && r->solid[j] ? e : 0,
        ei = !i && r->solid[3] ? e : 0;
    path_move(q, c[i].x, c[i].y);
    path_line(q, c[j].x, c[j].y);
    if (ej > 0)
        path_line(q, c[j].x + next.x * ej, c[j].y + next.y * ej);
    path_line(q, c[j].x + d[j].x * t + u.x * ej, c[j].y + d[j].y * t + u.y * ej);
    path_line(q, c[i].x + d[i].x * t - u.x * ei, c[i].y + d[i].y * t - u.y * ei);
    if (ei > 0)
        path_line(q, c[i].x - prev.x * ei, c[i].y - prev.y * ei);
    path_close(q);
}

/**
 * Draw side i alone in its own style and colour, mitred with its neighbours.
 * @param r (const Ring*)
 * @param i (int)
 * @param style (u8)
 * @param c (Color)
 * @return (void)
 */
static void side(const Ring* r, int i, u8 style, Color c) {
    Painter* p   = r->p;
    const f32 w  = r->w[i];
    const Rect o = r->o;
    bool dashes  = style == BS_DOTTED || style == BS_DASHED;
    if (dashes && !r->round) {
        const Point a[4] = {{o.x, o.y + w / 2},
                            {o.x + o.w - w / 2, o.y},
                            {o.x, o.y + o.h - w / 2},
                            {o.x + w / 2, o.y}};
        const Point b[4] = {{o.x + o.w, o.y + w / 2},
                            {o.x + o.w - w / 2, o.y + o.h},
                            {o.x + o.w, o.y + o.h - w / 2},
                            {o.x + w / 2, o.y + o.h}};
        const bool cut   = w > (i & 1 ? o.h : o.w);
        if (cut) {
            canvas_save(p->c);
            canvas_clip_rect(p->c, o);
        }
        dash_line(p, a[i], b[i], w, style == BS_DOTTED, c);
        if (cut)
            canvas_restore(p->c);
        return;
    }
    Path q = {0};
    side_shape(r, i, &q);
    if (!r->round && (style == BS_SOLID || style == BS_INSET || style == BS_OUTSET)) {
        Paint pt    = paint_color(style == BS_SOLID ? c : bevel(c, i, style == BS_INSET));
        bool square = r->w[(i + 1) & 3] <= 0 && r->w[(i + 3) & 3] <= 0;
        if (square)
            canvas_fill_rect(p->c,
                             i == 0   ? (Rect){o.x, o.y, o.w, w}
                             : i == 1 ? (Rect){o.x + o.w - w, o.y, w, o.h}
                             : i == 2 ? (Rect){o.x, o.y + o.h - w, o.w, w}
                                      : (Rect){o.x, o.y, w, o.h},
                             &pt);
        else
            canvas_fill_path(p->c, &q, false, &pt);
        path_free(&q);
        return;
    }
    canvas_save(p->c);
    canvas_clip_path(p->c, &q, false);
    path_free(&q);
    switch (style) {
    case BS_DOTTED:
    case BS_DASHED:
        dash_round(r, w, style == BS_DOTTED, c);
        break;
    case BS_DOUBLE: {
        f32 t = double_line(p, w);
        if (w * p->snap.kx < 3) {
            band(r, 0, 1, c);
            break;
        }
        band(r, 0, t, c);
        band(r, 1 - t, 1, c);
        break;
    }
    case BS_GROOVE:
    case BS_RIDGE:
        band(r, 0, 0.5f, bevel(c, i, style == BS_GROOVE));
        band(r, 0.5f, 1, bevel(c, i, style == BS_RIDGE));
        break;
    case BS_INSET:
    case BS_OUTSET:
        band(r, 0, 1, bevel(c, i, style == BS_INSET));
        break;
    default:
        band(r, 0, 1, c);
    }
    canvas_restore(p->c);
}

/**
 * Draw the sides of a ring that has some.
 * @param r (const Ring*)
 * @param w (const f32[4])
 * @param style (const u8[4])
 * @param col (const Color[4])
 * @param first (int) the first side with a width and a style
 * @param same (bool) all of them are alike
 * @return (void)
 */
static void ring_sides(const Ring* r, const f32 w[4], const u8 style[4], const Color col[4],
                       int first, bool same) {
    Painter* p = r->p;
    u8 s       = style[first];
    bool whole = w[0] > 0 && w[1] > 0 && w[2] > 0 && w[3] > 0,
         even  = whole && w[0] == w[1] && w[1] == w[2] && w[2] == w[3];
    if (same && s == BS_SOLID) {
        band(r, 0, 1, col[first]);
        return;
    }
    if (same && s == BS_DOUBLE && whole) {
        f32 m = MAX(MAX(w[0], w[1]), MAX(w[2], w[3])), t = double_line(p, m);
        if (m * p->snap.kx < 3)
            band(r, 0, 1, col[first]);
        else {
            band(r, 0, t, col[first]);
            band(r, 1 - t, 1, col[first]);
        }
        return;
    }
    if (same && even && r->round && (s == BS_DOTTED || s == BS_DASHED)) {
        dash_round(r, w[0], s == BS_DOTTED, col[first]);
        return;
    }
    for (int i = 0; i < 4; i++)
        if (w[i] > 0 && style[i] > BS_HIDDEN && pt_seen(col[i]))
            side(r, i, style[i], col[i]);
}

/**
 * Draw a border of the given widths, styles and colours inside outer, rounded by rad.
 * @param p (Painter*)
 * @param outer (Rect)
 * @param rad (const f32[BOX_CORNERS])
 * @param w (const f32[4])
 * @param style (const u8[4])
 * @param col (const Color[4])
 * @return (void)
 */
void pt_ring(Painter* p, Rect outer, const f32 rad[BOX_CORNERS], const f32 w[4], const u8 style[4],
             const Color col[4]) {
    pt_ring_out(p, outer, rad, w, style, col, 0, 0);
}

/**
 * Draw a border like pt_ring, where rad belongs to the box that lies dx, dy inside outer.
 * @param p (Painter*)
 * @param outer (Rect)
 * @param rad (const f32[BOX_CORNERS])
 * @param w (const f32[4])
 * @param style (const u8[4])
 * @param col (const Color[4])
 * @param dx (f32)
 * @param dy (f32)
 * @return (void)
 */
void pt_ring_out(Painter* p, Rect outer, const f32 rad[BOX_CORNERS], const f32 w[4],
                 const u8 style[4], const Color col[4], f32 dx, f32 dy) {
    Ring r    = {.p = p, .o = outer, .rad = rad, .w = w, .dx = dx, .dy = dy};
    int first = -1;
    bool same = true;
    if (rect_empty(outer) || !pt_meets(p->cull, outer))
        return;
    for (int i = 0; i < 8; i++)
        r.round |= rad[i] > 0;
    for (int i = 0; i < 4; i++) {
        if (!(w[i] > 0) || style[i] <= BS_HIDDEN)
            continue;
        if (first < 0)
            first = i;
        r.solid[i] = col[i].a >= 1 && style[i] != BS_DOTTED && style[i] != BS_DASHED &&
                     style[i] != BS_DOUBLE;
        same &= style[i] == style[first] && !memcmp(&col[i], &col[first], sizeof(Color));
    }
    if (first < 0)
        return;
    if (same && !pt_seen(col[first]))
        return;
    const Tone was = canvas_retone(p->c, TONE_LINE);
    ring_sides(&r, w, style, col, first, same);
    canvas_set_tone(p->c, was);
}

/**
 * Draw the four borders of a box from its style and its snapped widths.
 * @param p (Painter*)
 * @param cs (const ComputedStyle*)
 * @param g (const BoxGeom*)
 * @return (void)
 */
void pt_borders(Painter* p, const ComputedStyle* cs, const BoxGeom* g) {
    pt_ring(p, g->border, g->rad, (f32[4]){g->bt, g->br, g->bb, g->bl}, cs->border_s, cs->border_c);
}

typedef struct Slice {
    Painter* p;
    Surface* s;
    f32 kx, ky;
    bool smooth;
} Slice;

/**
 * Draw one piece of the border image, src in image px, at dst; nothing outside the cull.
 * @param z (const Slice*)
 * @param src (Rect)
 * @param dst (Rect)
 * @return (void)
 */
static void put(const Slice* z, Rect src, Rect dst) {
    if (rect_empty(src) || rect_empty(dst) || !pt_meets(z->p->cull, dst))
        return;
    canvas_draw_image(z->p->c, z->s,
                      (Rect){src.x * z->kx, src.y * z->ky, src.w * z->kx, src.h * z->ky}, dst,
                      z->smooth);
}

/**
 * Fit tiles of *size along len by border-image-repeat; return the step, set start and count.
 * @param mode (u8)
 * @param size (f32*)
 * @param len (f32)
 * @param at (f32*)
 * @param n (int*)
 * @return (f32)
 */
static f32 lay(u8 mode, f32* size, f32 len, f32* at, int* n) {
    enum { STRETCH, REPEAT, ROUND, SPACE };

    *at = 0;
    *n  = 1;
    if (mode == STRETCH || !(*size > 0) || len / *size > 4000) {
        *size = len;
        return len;
    }
    if (mode == ROUND) {
        *n           = (int)MAX(1, roundf(len / *size));
        return *size = len / (f32)*n;
    }
    if (mode == SPACE) {
        *n      = (int)floorf(len / *size + 1e-3f);
        f32 gap = (len - (f32)*n * *size) / (f32)(*n + 1);
        *at     = gap;
        return *size + gap;
    }
    int side_tiles = (int)ceilf((len - *size) / 2 / *size);
    side_tiles     = MAX(side_tiles, 0);
    *at            = (len - *size) / 2 - (f32)side_tiles * *size;
    *n             = 2 * side_tiles + 1;
    return *size;
}

/**
 * Fill dst with tiles tw by th of a piece of the border image, mx and my being repeat modes.
 * @param z (const Slice*)
 * @param src (Rect)
 * @param dst (Rect)
 * @param tw (f32)
 * @param th (f32)
 * @param mx (u8)
 * @param my (u8)
 * @return (void)
 */
static void tiles(const Slice* z, Rect src, Rect dst, f32 tw, f32 th, u8 mx, u8 my) {
    f32 ax, ay;
    int nx, ny;
    if (rect_empty(src) || rect_empty(dst))
        return;
    f32 sx = lay(mx, &tw, dst.w, &ax, &nx), sy = lay(my, &th, dst.h, &ay, &ny);
    if (nx < 1 || ny < 1 || (i64)nx * ny > 100000)
        return;
    canvas_save(z->p->c);
    if (mx || my)
        canvas_clip_rect(z->p->c, dst);
    for (int j = 0; j < ny; j++)
        for (int i = 0; i < nx; i++)
            put(z, src, (Rect){dst.x + ax + (f32)i * sx, dst.y + ay + (f32)j * sy, tw, th});
    canvas_restore(z->p->c);
}

/**
 * Draw the border image; false when it is not available and the plain border shows instead.
 * @param p (Painter*)
 * @param b (const Box*)
 * @param cs (const ComputedStyle*)
 * @param g (const BoxGeom*)
 * @return (bool)
 */
bool pt_border_image(Painter* p, const Box* b, const ComputedStyle* cs, const BoxGeom* g) {
    f32 iw, ih, ratio;
    if (!pt_image_size(p, &cs->border_image, &iw, &ih, &ratio))
        return false;
    const f32 bw[4] = {g->bt, g->br, g->bb, g->bl};
    f32 o[4], w[4], sl[4];
    for (int i = 0; i < 4; i++)
        o[i] = cs->bi_outset_num[i] ? cs->bi_outset[i] * bw[i] : cs->bi_outset[i];
    Rect a = {g->border.x - o[3], g->border.y - o[0], g->border.w + o[1] + o[3],
              g->border.h + o[0] + o[2]};
    if (rect_empty(a))
        return true;
    if (!(iw > 0) || !(ih > 0)) {
        if (iw > 0 && ratio > 0)
            ih = iw / ratio;
        else if (ih > 0 && ratio > 0)
            iw = ih * ratio;
        else if (ratio > 0) {
            iw = MIN(a.w, a.h * ratio);
            ih = iw / ratio;
        }
        if (!(iw > 0))
            iw = a.w;
        if (!(ih > 0))
            ih = a.h;
    }
    for (int i = 0; i < 4; i++) {
        f32 dim = i & 1 ? iw : ih;
        sl[i]   = MIN(cs->bi_slice_pct[i] ? cs->bi_slice[i] / 100 * dim : cs->bi_slice[i], dim);
        const Len* v = &cs->bi_width[i];
        w[i]         = cs->bi_width_num[i]   ? v->v * bw[i]
                       : v->kind == LEN_AUTO ? sl[i]
                                             : MAX(0, len_resolve(*v, i & 1 ? a.w : a.h));
    }
    f32 f = MIN(1, MIN(w[1] + w[3] > 0 ? a.w / (w[1] + w[3]) : 1,
                       w[0] + w[2] > 0 ? a.h / (w[0] + w[2]) : 1));
    for (int i = 0; i < 4; i++)
        w[i] = (i & 1 ? roundf(w[i] * f * p->snap.kx) / p->snap.kx
                      : roundf(w[i] * f * p->snap.ky) / p->snap.ky);
    bool own;
    Slice z = {.p      = p,
               .s      = pt_image(p, &cs->border_image, iw, ih, &own),
               .smooth = b->cs->image_rendering == 0};
    if (!z.s)
        return true;
    z.kx           = (f32)z.s->w / iw;
    z.ky           = (f32)z.s->h / ih;
    const f32 x[4] = {a.x, a.x + w[3], a.x + a.w - w[1], a.x + a.w},
              y[4] = {a.y, a.y + w[0], a.y + a.h - w[2], a.y + a.h};
    const f32 u[4] = {0, sl[3], iw - sl[1], iw}, v[4] = {0, sl[0], ih - sl[2], ih};
#define DST(i, j) ((Rect){x[i], y[j], x[i + 1] - x[i], y[j + 1] - y[j]})
#define SRC(i, j) ((Rect){u[i], v[j], u[i + 1] - u[i], v[j + 1] - v[j]})
    for (int j = 0; j < 3; j += 2)
        for (int i = 0; i < 3; i += 2)
            put(&z, (Rect){u[i], v[j], i ? sl[1] : sl[3], j ? sl[2] : sl[0]}, DST(i, j));
    const f32 mw = u[2] - u[1], mh = v[2] - v[1];
    const f32 kt = sl[0] > 0 ? w[0] / sl[0] : 0, kr = sl[1] > 0 ? w[1] / sl[1] : 0,
              kb = sl[2] > 0 ? w[2] / sl[2] : 0, kl = sl[3] > 0 ? w[3] / sl[3] : 0;
    tiles(&z, SRC(1, 0), DST(1, 0), mw * kt, w[0], cs->bi_repeat[0], 0);
    tiles(&z, SRC(1, 2), DST(1, 2), mw * kb, w[2], cs->bi_repeat[0], 0);
    tiles(&z, SRC(0, 1), DST(0, 1), w[3], mh * kl, 0, cs->bi_repeat[1]);
    tiles(&z, SRC(2, 1), DST(2, 1), w[1], mh * kr, 0, cs->bi_repeat[1]);
    if (cs->bi_fill)
        tiles(&z, SRC(1, 1), DST(1, 1),
              mw * (kt > 0   ? kt
                    : kb > 0 ? kb
                             : 1),
              mh * (kl > 0   ? kl
                    : kr > 0 ? kr
                             : 1),
              cs->bi_repeat[0], cs->bi_repeat[1]);
#undef DST
#undef SRC
    if (own)
        surface_free(z.s);
    return true;
}
