#include "internal.h"

/**
 * Tell whether a corner has a corner-shape other than round.
 * @param r (const f32[BOX_CORNERS])
 * @return (bool)
 */
static bool shaped(const f32 r[BOX_CORNERS]) {
    for (int i = 0; i < 4; i++)
        if (r[i * 2] > 0 && r[8 + i] != 0)
            return true;
    return false;
}

/**
 * A corner of a unit box is cut along x^n + y^n = 1, seen from the inside of the box when it bulges
 * (shape > 0), from its corner when not.
 * @param shape (f32)
 * @return (f32)
 */
static f32 exponent(f32 shape) { return exp2f(MIN(fabsf(shape), 16)); }

/**
 * Tell whether a point near a corner lies outside the box.
 * @param shape (f32)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool cut_away(f32 shape, f32 x, f32 y) {
    if (x >= 1 || y >= 1)
        return false;
    const f32 n = exponent(shape);
    return shape >= 0 ? powf(1 - x, n) + powf(1 - y, n) > 1
                      : isinf(shape) || powf(x, n) + powf(y, n) < 1;
}

/**
 * What opposite corners must shrink by, as one that curves inwards can meet the other. One that
 * bulges counts as a bevel.
 * @param r (const f32[BOX_CORNERS])
 * @param w (f32)
 * @param h (f32)
 * @param most (f32)
 * @return (f32)
 */
static f32 opposite_scale(const f32 r[BOX_CORNERS], f32 w, f32 h, f32 most) {
    f32 k = most;
    for (int i = 0; i < 2; i++) {
        const f32 *a = r + i * 2, *b = r + i * 2 + 4;
        f32 sa = MIN(r[8 + i] + 1, 0), sb = MIN(r[10 + i] + 1, 0);
        if ((sa == 0 && sb == 0) || !(a[0] > 0 && b[0] > 0) || (a[0] + b[0]) * k <= w ||
            (a[1] + b[1]) * k <= h)
            continue;
        if (sa == 0) {
            const f32* t = a;
            a            = b;
            b            = t;
            const f32 q  = sa;
            sa           = sb;
            sb           = q;
        }
        f32 lo = 0, hi = k;
        for (int step = 0; step < 24; step++) {
            const f32 mid = (lo + hi) / 2, n = exponent(sa);
            bool meet = false;
            for (int j = 0; j <= 48 && !meet; j++) {
                const f32 t = (f32)j / 48, x = isinf(sa) ? 1 : powf(t, 1 / n),
                          y = isinf(sa) ? 1 : powf(1 - t, 1 / n);
                meet        = cut_away(sb, (w - x * a[0] * mid) / (b[0] * mid),
                                       (h - y * a[1] * mid) / (b[1] * mid));
            }
            if (meet)
                hi = mid;
            else
                lo = mid;
        }
        k = lo;
    }
    return k;
}

/**
 * Resolve the radii of a border box of w by h, scaled down to fit; false when all are 0.
 * @param cs (const ComputedStyle*)
 * @param w (f32)
 * @param h (f32)
 * @param r (f32[BOX_CORNERS])
 * @return (bool)
 */
bool box_radii(const ComputedStyle* cs, f32 w, f32 h, f32 r[BOX_CORNERS]) {
    const Len* v = cs->radius;
    bool any     = false;
    memset(r, 0, BOX_CORNERS * sizeof *r);
    for (int i = 0; i < 8; i++)
        any |= v[i].kind != LEN_AUTO && (v[i].v != 0 || v[i].pct != 0 || v[i].calc);
    if (!any)
        return false;
    for (int i = 0; i < 8; i++)
        r[i] = MAX(0, len_resolve(v[i], i & 1 ? h : w));
    any = false;
    for (int i = 0; i < 8; i += 2) {
        if (!(r[i] > 0 && r[i + 1] > 0) || cs->corner[i / 2] == INFINITY)
            r[i] = r[i + 1] = 0;
        else {
            any          = true;
            r[8 + i / 2] = cs->corner[i / 2];
        }
    }
    f32 k            = 1;
    const f32 sum[4] = {r[0] + r[2], r[3] + r[5], r[4] + r[6], r[7] + r[1]}, side[4] = {w, h, w, h};
    for (int i = 0; i < 4; i++)
        if (sum[i] > side[i])
            k = MIN(k, side[i] / sum[i]);
    if (shaped(r))
        k = opposite_scale(r, w, h, k);
    if (k < 1)
        for (int i = 0; i < 8; i++)
            r[i] *= k;
    return any;
}

/**
 * Reduce radii by insets, as for the padding edge; o may be r.
 * @param r (const f32[BOX_CORNERS])
 * @param t (f32)
 * @param ri (f32)
 * @param bo (f32)
 * @param l (f32)
 * @param o (f32[BOX_CORNERS])
 * @return (void)
 */
void box_inner_radii(const f32 r[BOX_CORNERS], f32 t, f32 ri, f32 bo, f32 l, f32 o[BOX_CORNERS]) {
    const f32 d[8] = {l, t, ri, t, ri, bo, l, bo};
    for (int i = 0; i < 8; i += 2) {
        f32 x = r[i] - d[i], y = r[i + 1] - d[i + 1];
        o[i]     = x > 0 && y > 0 ? x : 0;
        o[i + 1] = x > 0 && y > 0 ? y : 0;
    }
    if (o != r)
        memcpy(o + 8, r + 8, 4 * sizeof *o);
}

enum { ARC_STEPS = 32, CORNER_POINTS = 2 * ARC_STEPS + 6 };

typedef struct CornerLine {
    Point p[CORNER_POINTS];
    int n, at;
} CornerLine;

/**
 * Append a point to a corner line, keeping it monotonic; ignored when not finite or full.
 * @param c (CornerLine*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
static void corner_point(CornerLine* c, f32 x, f32 y) {
    if (!isfinite(x) || !isfinite(y))
        return;
    if (c->n) {
        x = MAX(x, c->p[c->n - 1].x);
        y = MIN(y, c->p[c->n - 1].y);
    }
    if (c->n < CORNER_POINTS)
        c->p[c->n++] = (Point){x, y};
}

/**
 * Trace a corner of any shape after moving the box edges in by dx and dy.
 * @param rx (f32)
 * @param ry (f32)
 * @param shape (f32)
 * @param dx (f32)
 * @param dy (f32)
 * @param out (CornerLine*)
 * @return (void)
 */
static void corner_line(f32 rx, f32 ry, f32 shape, f32 dx, f32 dy, CornerLine* out) {
    const f32 s = shape + 1;
    out->n = out->at = 0;
    if (!(rx > 0) || !(ry > 0) || s == INFINITY)
        return;
    const f32 n = exponent(s), half = s < 0 ? 1 - powf(0.5f, 1 / n) : powf(0.5f, 1 / n);

    const f32 c    = isinf(s) ? 0 : CLAMP(half / (f32)(M_SQRT2 - 1) - (f32)M_SQRT1_2, 0, 1),
              diff = CLAMP(dy - dx, -rx, ry);
    f32 c0 = c, c1 = c;
    if (s <= 0 && (diff == -rx || diff == ry))
        return;
    if (diff != 0) {
        const f32 k = sqrtf(MAX(rx * rx + ry * ry - diff * diff, 0)), nx = ry * diff + rx * k,
                  ny = ry * k - rx * diff, turn = rx * ny / (rx * ny + ry * nx);
        c0 = s < 0 ? turn * 2 * c : 1 - (1 - turn) * 2 * (1 - c);
        c1 = 2 * c - c0;
    }
    const f32 la = hypotf(ry * c0, rx * (1 - c0)), lb = hypotf(ry * (1 - c1), rx * c1);
    if (!(la > 0) || !(lb > 0))
        return;
    const Point na = {ry * c0 / la, rx * (1 - c0) / la}, nb = {ry * (1 - c1) / lb, rx * c1 / lb};
    Point a = {na.x * dx - dx, ry - dy + na.y * dx}, b = {rx - dx + nb.x * dy, nb.y * dy - dy},
          ea = a, eb = b;
    if (dx < 0 && na.y > 1e-6f) {
        ea = (Point){0, a.y + a.x * na.x / na.y};
        if (s >= 0)
            a = ea;
    }
    if (dy < 0 && nb.x > 1e-6f) {
        eb = (Point){b.x + b.y * nb.y / nb.x, 0};
        if (s >= 0)
            b = eb;
    }
    if (dx < 0 && na.y <= 1e-6f)
        ea.x = a.x = 0;
    if (dy < 0 && nb.x <= 1e-6f)
        eb.y = b.y = 0;
    const f32 w = b.x - a.x, h = a.y - b.y;
    corner_point(out, ea.x, ea.y);
    if (s < 0 && (w <= 0 || h <= 0)) {
        const f32 ux = a.x - ea.x, uy = a.y - ea.y, vx = b.x - eb.x, vy = b.y - eb.y,
                  det = ux * vy - uy * vx,
                  t   = det != 0 ? ((eb.x - ea.x) * vy - (eb.y - ea.y) * vx) / det : 0;
        if (t > 0 && t < 1)
            corner_point(out, ea.x + ux * t, ea.y + uy * t);
    } else if (isinf(s)) {
        corner_point(out, a.x, a.y);
        corner_point(out, b.x, a.y);
        corner_point(out, b.x, b.y);
    } else {
        const bool flat = s > -1 && s < 0;
        const f32 det   = na.y * nb.x - na.x * nb.y,
                  q     = det != 0 ? ((a.x - b.x) * nb.x + (a.y - b.y) * nb.y) / det : 0,
                  m = flat ? 2 : n, e = powf(0.5f, 1 / m);
        const Point t = flat && det != 0 ? (Point){a.x - na.y * q, a.y + na.x * q} : a;
        corner_point(out, a.x, a.y);
        for (int i = 0; i <= 2 * ARC_STEPS && s != 0; i++) {
            const f32 z = 1 - (f32)(i <= ARC_STEPS ? i : 2 * ARC_STEPS - i) / ARC_STEPS,
                      u = e * (1 - z * z), v = powf(MAX(1 - powf(u, m), 0), 1 / m),
                      x = i <= ARC_STEPS ? u : v, y = i <= ARC_STEPS ? v : u;
            if (flat)
                corner_point(out, t.x + (b.x - t.x) * (1 - y) + (a.x - t.x) * (1 - x),
                             t.y + (b.y - t.y) * (1 - y) + (a.y - t.y) * (1 - x));
            else if (s > 0)
                corner_point(out, b.x - w * y, a.y - h * x);
            else
                corner_point(out, a.x + w * x, b.y + h * y);
        }
        corner_point(out, b.x, b.y);
    }
    corner_point(out, eb.x, eb.y);
}

typedef struct EdgeLine {
    f32 y, k;
} EdgeLine;

/**
 * Return the piece of a corner line at an x that only grows; none is the y outside of it.
 * @param c (CornerLine*)
 * @param at (f32)
 * @param none (f32)
 * @return (EdgeLine)
 */
static EdgeLine corner_edge(CornerLine* c, f32 at, f32 none) {
    while (c->at + 1 < c->n && c->p[c->at + 1].x <= at)
        c->at++;
    if (c->at + 1 >= c->n)
        return (EdgeLine){none, 0};
    const Point a = c->p[c->at], b = c->p[c->at + 1];
    if (at < a.x || !(b.x > a.x))
        return (EdgeLine){none, 0};
    const f32 k = (b.y - a.y) / (b.x - a.x);
    return (EdgeLine){a.y + (at - a.x) * k, k};
}

/**
 * Order floats, for qsort().
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_value(const void* a, const void* b) {
    const f32 x = *(const f32*)a, y = *(const f32*)b;
    return (x > y) - (x < y);
}

/**
 * Add the outline between an upper and a lower line to a path.
 * @param out (Path*)
 * @param top (const Point*)
 * @param bot (const Point*)
 * @param n (int)
 * @param start (f32)
 * @return (void)
 */
static void run_done(Path* out, const Point* top, const Point* bot, int n, f32 start) {
    if (n < 2)
        return;
    int from = 0;
    while (from + 1 < n && top[from].x < start)
        from++;
    Point last = {0, 0};
    for (int k = 0; k < 2 * n; k++) {
        const int i   = (from + k) % (2 * n);
        const Point p = i < n ? top[i] : bot[2 * n - 1 - i];
        if (!k)
            path_move(out, p.x, p.y);
        else if (p.x != last.x || p.y != last.y)
            path_line(out, p.x, p.y);
        last = p;
    }
    path_close(out);
}

/**
 * Edges of neighbouring corners can cross once they are moved in, and cut the inside into parts:
 * what is left is traced from left to right.
 * @param out (Path*)
 * @param r (Rect)
 * @param rad (const f32[BOX_CORNERS])
 * @param in (const f32[4])
 * @return (void)
 */
static void shaped_path(Path* out, Rect r, const f32 rad[BOX_CORNERS], const f32 in[4]) {
    enum { MAX_X = 4 * CORNER_POINTS + 2, LINES = 6, MAX_RUN = MAX_X * 8 };

    CornerLine c[4];
    f32 xs[MAX_X];
    int n = 0;
    for (int i = 0; i < 4; i++) {
        const bool right = i == 1 || i == 2;
        corner_line(rad[i * 2], rad[i * 2 + 1], rad[8 + i], in[right ? 1 : 3], in[i < 2 ? 0 : 2],
                    &c[i]);
        if (right) {
            for (int a = 0, b = c[i].n - 1; a < b; a++, b--) {
                const Point t = c[i].p[a];
                c[i].p[a]     = c[i].p[b];
                c[i].p[b]     = t;
            }
            for (int k = 0; k < c[i].n; k++)
                c[i].p[k].x = r.w - c[i].p[k].x;
        }
        if (i > 1)
            for (int k = 0; k < c[i].n; k++)
                c[i].p[k].y = r.h - c[i].p[k].y;
        for (int k = 0; k < c[i].n; k++)
            if (c[i].p[k].x > 0 && c[i].p[k].x < r.w)
                xs[n++] = c[i].p[k].x;
    }
    xs[n++] = 0;
    xs[n++] = r.w;
    qsort(xs, (size_t)n, sizeof *xs, by_value);
    Point top[MAX_RUN], bot[MAX_RUN];
    int run = 0;
    for (int i = 0; i + 1 < n; i++) {
        const f32 x0 = xs[i], x1 = xs[i + 1], at = (x0 + x1) / 2;
        if (!(at > x0 && at < x1))
            continue;
        const EdgeLine l[LINES] = {
            {0, 0},   corner_edge(&c[0], at, 0),   corner_edge(&c[1], at, 0),
            {r.h, 0}, corner_edge(&c[2], at, r.h), corner_edge(&c[3], at, r.h)};
        f32 cut[LINES * LINES / 2 + 2];
        int m    = 0;
        cut[m++] = x0;
        for (int a = 0; a < LINES; a++)
            for (int b = a + 1; b < LINES; b++) {
                const f32 x = l[a].k != l[b].k ? at + (l[b].y - l[a].y) / (l[a].k - l[b].k) : x0;
                if (x > x0 && x < x1)
                    cut[m++] = x;
            }
        cut[m++] = x1;
        qsort(cut, (size_t)m, sizeof *cut, by_value);
        for (int k = 0; k + 1 < m; k++) {
            const f32 u = cut[k], v = cut[k + 1], mid = (u + v) / 2 - at;
            if (!(v > u))
                continue;
            int hi = 0, lo = 3;
            for (int a = 1; a < 3; a++) {
                if (l[a].y + l[a].k * mid > l[hi].y + l[hi].k * mid)
                    hi = a;
                if (l[a + 3].y + l[a + 3].k * mid < l[lo].y + l[lo].k * mid)
                    lo = a + 3;
            }
            if (l[hi].y + l[hi].k * mid >= l[lo].y + l[lo].k * mid || run + 2 > MAX_RUN) {
                run_done(out, top, bot, run, r.x + (c[0].n ? c[0].p[c[0].n - 1].x : 0));
                run = 0;
                if (run + 2 > MAX_RUN || l[hi].y + l[hi].k * mid >= l[lo].y + l[lo].k * mid)
                    continue;
            }
            for (int e = 0; e < 2; e++) {
                const f32 x = e ? v : u;
                top[run]    = (Point){r.x + x, r.y + l[hi].y + l[hi].k * (x - at)};
                bot[run++]  = (Point){r.x + x, r.y + l[lo].y + l[lo].k * (x - at)};
            }
        }
    }
    run_done(out, top, bot, run, r.x + (c[0].n ? c[0].p[c[0].n - 1].x : 0));
}

/**
 * Give the radii of a box that is moved out: a small radius grows less than the box, so that nearly
 * square corners stay so, and what is round along half of its side or more stays round.
 * @param box (Rect)
 * @param rad (const f32[BOX_CORNERS])
 * @param in (const f32[4]) top, right, bottom, left; negative moves out
 * @param out (f32[8])
 * @return (void)
 */
void box_grown_radii(Rect box, const f32 rad[BOX_CORNERS], const f32 in[4], f32 out[8]) {
    static const u8 side[8] = {3, 0, 1, 0, 1, 2, 3, 2};
    for (int k = 0; k < 8; k++) {
        const f32 round = MIN(2 * rad[k & ~1] / box.w, 2 * rad[k | 1] / box.h),
                  part  = powf(CLAMP(round, 0, 1), 3);
        const f32 r = rad[k], by = -in[side[k]], t = by > 0 && r < by ? r / by - 1 : 0;
        const f32 less = MAX(0, r + by * (1 + t * t * t)), full = MAX(0, r + by);
        out[k] = r > 0 ? less + (full - less) * part : 0;
    }
}

/**
 * Add the outline of a box with corners, moved in by in[] (top, right, bottom, left).
 * @param out (Path*)
 * @param border (Rect)
 * @param rad (const f32[BOX_CORNERS])
 * @param in (const f32[4])
 * @return (void)
 */
void box_path(Path* out, Rect border, const f32 rad[BOX_CORNERS], const f32 in[4]) {
    const Rect r = {border.x + in[3], border.y + in[0], border.w - in[1] - in[3],
                    border.h - in[0] - in[2]};
    f32 q[BOX_CORNERS];
    if (rect_empty(r))
        return;
    if (shaped(rad)) {
        shaped_path(out, r, rad, in);
        return;
    }
    if (in[0] >= 0 && in[1] >= 0 && in[2] >= 0 && in[3] >= 0)
        box_inner_radii(rad, in[0], in[1], in[2], in[3], q);
    else
        box_grown_radii(border, rad, in, q);
    path_rrect(out, r, q);
}

/**
 * Tell whether a corner has a corner-shape other than round.
 * @param rad (const f32[BOX_CORNERS])
 * @return (bool)
 */
bool box_shaped(const f32 rad[BOX_CORNERS]) { return shaped(rad); }

enum { FROM_START, FROM_END, FROM_ORIGIN };

/**
 * shape() is written out as SVG path data, which has the same commands and the same rules for
 * smooth joins and arcs.
 * @param cp (const ClipPath*)
 * @param r (Rect)
 * @param out (Path*)
 * @return (void)
 */
static void shape_commands(const ClipPath* cp, Rect r, Path* out) {
    Buf d    = {0};
    Point at = {len_resolve(cp->v[0], r.w), len_resolve(cp->v[1], r.h)}, start = at;
    buf_printf(&d, "M%g %g", (f64)at.x, (f64)at.y);
    for (int i = 0; i < cp->ncmds; i++) {
        const ShapeCmd* k = &cp->cmds[i];
        Point to = {len_resolve(k->v[0], r.w), len_resolve(k->v[1], r.h)}, c[2] = {{0}};
        if (k->by) {
            to.x += at.x;
            to.y += at.y;
        }
        if (k->op == SHAPE_HLINE)
            to.y = at.y;
        if (k->op == SHAPE_VLINE)
            to.x = at.x;
        for (int j = 0; j < k->nctl; j++) {
            Point o = k->from[j] == FROM_START ? at : k->from[j] == FROM_END ? to : (Point){0};
            c[j]    = (Point){o.x + len_resolve(k->v[2 + j * 2], r.w),
                              o.y + len_resolve(k->v[3 + j * 2], r.h)};
        }
        switch (k->op) {
        case SHAPE_MOVE:
            buf_printf(&d, "M%g %g", (f64)to.x, (f64)to.y);
            start = to;
            break;
        case SHAPE_CURVE:
            if (k->nctl == 2)
                buf_printf(&d, "C%g %g %g %g %g %g", (f64)c[0].x, (f64)c[0].y, (f64)c[1].x,
                           (f64)c[1].y, (f64)to.x, (f64)to.y);
            else
                buf_printf(&d, "Q%g %g %g %g", (f64)c[0].x, (f64)c[0].y, (f64)to.x, (f64)to.y);
            break;
        case SHAPE_SMOOTH:
            if (k->nctl)
                buf_printf(&d, "S%g %g %g %g", (f64)c[0].x, (f64)c[0].y, (f64)to.x, (f64)to.y);
            else
                buf_printf(&d, "T%g %g", (f64)to.x, (f64)to.y);
            break;
        case SHAPE_ARC: {
            const f32 diag = sqrtf((r.w * r.w + r.h * r.h) / 2);
            const f32 rx   = len_resolve(k->r[0], k->one_radius ? diag : r.w),
                      ry   = k->one_radius ? rx : len_resolve(k->r[1], r.h);
            buf_printf(&d, "A%g %g %g %d %d %g %g", (f64)rx, (f64)ry, (f64)k->angle, k->large,
                       k->cw, (f64)to.x, (f64)to.y);
            break;
        }
        case SHAPE_CLOSE:
            buf_puts(&d, S("Z"));
            to = start;
            break;
        default:
            buf_printf(&d, "L%g %g", (f64)to.x, (f64)to.y);
        }
        at = to;
    }
    Path p = {0};
    path_svg(&p, buf_str(&d));
    path_append(out, &p, (Mat){1, 0, 0, 1, r.x, r.y});
    path_free(&p);
    buf_free(&d);
}

/**
 * css-shapes "radial-size": 0 a length, 1 closest-side, 2 farthest-side, 3 closest-corner, 4
 * farthest-corner
 * @param cp (const ClipPath*)
 * @param r (Rect)
 * @param cx (f32)
 * @param cy (f32)
 * @param rx (f32*)
 * @param ry (f32*)
 * @return (void)
 */
static void radial_size(const ClipPath* cp, Rect r, f32 cx, f32 cy, f32* rx, f32* ry) {
    const f32 x[2] = {fabsf(cx), fabsf(r.w - cx)}, y[2] = {fabsf(cy), fabsf(r.h - cy)};
    if (cp->kind == CLIP_CIRCLE) {
        const f32 near = MIN(MIN(x[0], x[1]), MIN(y[0], y[1])),
                  far  = MAX(MAX(x[0], x[1]), MAX(y[0], y[1]));
        switch (cp->radius_kw[0]) {
        case 1:
            *rx = near;
            break;
        case 2:
            *rx = far;
            break;
        case 3:
            *rx = hypotf(MIN(x[0], x[1]), MIN(y[0], y[1]));
            break;
        case 4:
            *rx = hypotf(MAX(x[0], x[1]), MAX(y[0], y[1]));
            break;
        default:
            *rx = len_resolve(cp->v[2], sqrtf((r.w * r.w + r.h * r.h) / 2));
        }
        *ry = *rx;
        return;
    }
    for (int k = 0; k < 2; k++) {
        const f32* d   = k ? y : x;
        const u8 kw    = cp->radius_kw[k];
        *(k ? ry : rx) = !kw       ? len_resolve(cp->v[2 + k], k ? r.h : r.w)
                         : kw == 3 ? hypotf(MIN(x[0], x[1]), MIN(y[0], y[1]))
                         : kw == 4 ? hypotf(MAX(x[0], x[1]), MAX(y[0], y[1]))
                         : kw == 1 ? MIN(d[0], d[1])
                                   : MAX(d[0], d[1]);
    }
}

/**
 * Add a basic shape in the reference box r to a path; false when it is none.
 * @param cp (const ClipPath*)
 * @param r (Rect)
 * @param out (Path*)
 * @return (bool)
 */
bool clip_shape_path(const ClipPath* cp, Rect r, Path* out) {
    switch (cp->kind) {
    case CLIP_INSET: {
        f32 t = len_resolve(cp->v[0], r.h), ri = len_resolve(cp->v[1], r.w),
            bo = len_resolve(cp->v[2], r.h), l = len_resolve(cp->v[3], r.w), rad[8];
        const Rect i = {r.x + l, r.y + t, r.w - l - ri, r.h - t - bo};
        if (rect_empty(i))
            return true;
        for (int k = 0; k < 8; k++)
            rad[k] = MAX(0, len_resolve(cp->radii[k], k & 1 ? r.h : r.w));
        path_rrect(out, i, rad);
        return true;
    }
    case CLIP_CIRCLE:
    case CLIP_ELLIPSE: {
        const f32 cx = len_resolve(cp->v[0], r.w), cy = len_resolve(cp->v[1], r.h);
        f32 rx, ry;
        radial_size(cp, r, cx, cy, &rx, &ry);
        if (rx > 0 && ry > 0) {
            path_move(out, r.x + cx + rx, r.y + cy);
            path_arc(out, r.x + cx, r.y + cy, rx, ry, 0, 0, 2 * (f32)M_PI, false);
            path_close(out);
        }
        return true;
    }
    case CLIP_POLYGON:
        for (int i = 0; i < cp->npts; i++) {
            const f32 x = r.x + len_resolve(cp->pts[i * 2], r.w),
                      y = r.y + len_resolve(cp->pts[i * 2 + 1], r.h);
            if (i)
                path_line(out, x, y);
            else
                path_move(out, x, y);
        }
        path_close(out);
        return true;
    case CLIP_PATH: {
        Path q = {0};
        path_svg(&q, cp->str);
        path_append(out, &q, (Mat){cp->zoom, 0, 0, cp->zoom, r.x, r.y});
        path_free(&q);
        return true;
    }
    case CLIP_SHAPE:
        shape_commands(cp, r, out);
        return true;
    default:
        return false;
    }
}

/**
 * A shape, or only its box with round corners, for an element whose border box is bb; in: from
 * there to the reference box.
 * @param cs (const ComputedStyle*)
 * @param cp (const ClipPath*)
 * @param bb (Rect)
 * @param in (const f32[4])
 * @param out (Path*)
 * @return (bool)
 */
bool box_shape_path(const ComputedStyle* cs, const ClipPath* cp, Rect bb, const f32 in[4],
                    Path* out) {
    const f32 t = in[0], r = in[1], bo = in[2], l = in[3];
    const Rect ref = {bb.x + l, bb.y + t, bb.w - l - r, bb.h - t - bo};
    f32 rad[BOX_CORNERS];
    if (!cp->only_box)
        return clip_shape_path(cp, ref, out);
    box_radii(cs, bb.w, bb.h, rad);
    box_path(out, bb, rad, in);
    return true;
}

bool (*motion_url)(const Element* from, Str url, Path* out);

/**
 * How long a ray from p in the direction of `angle` is; area has its origin at 0, 0.
 * @param m (const Motion*)
 * @param p (Point)
 * @param w (f32)
 * @param h (f32)
 * @return (f32)
 */
static f32 ray_length(const Motion* m, Point p, f32 w, f32 h) {
    const f32 l = fabsf(p.x), r = fabsf(w - p.x), t = fabsf(p.y), b = fabsf(h - p.y);
    switch (m->size) {
    case 0:
        return MIN(MIN(l, r), MIN(t, b));
    case 1:
        return hypotf(MIN(l, r), MIN(t, b));
    case 2:
        return MAX(MAX(l, r), MAX(t, b));
    case 3:
        return hypotf(MAX(l, r), MAX(t, b));
    default:
        break;
    }
    if (p.x < 0 || p.y < 0 || p.x > w || p.y > h)
        return 0;
    const f32 a = m->angle * (f32)M_PI / 180, dx = sinf(a), dy = -cosf(a);
    const f32 x = dx > 1e-6f    ? r / dx
                  : dx < -1e-6f ? -l / dx
                                : INFINITY,
              y = dy > 1e-6f    ? b / dy
                  : dy < -1e-6f ? -t / dy
                                : INFINITY;
    return MIN(x, y);
}

/**
 * Return the transform of offset-path and its companions; false when there is none.
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @param area (Rect)
 * @param rad (const f32[BOX_CORNERS])
 * @param in (const f32[4])
 * @param w (f32)
 * @param h (f32)
 * @param origin (Point)
 * @param out (Mat*)
 * @return (bool)
 */
bool motion_transform(const Element* e, const ComputedStyle* cs, Rect area,
                      const f32 rad[BOX_CORNERS], const f32 in[4], f32 w, f32 h, Point origin,
                      Mat* out) {
    const Motion* m = cs->motion;
    if (!m)
        return false;
    const Point anchor = cs->offset_anchored ? (Point){len_resolve(cs->offset_anchor_x, w),
                                                       len_resolve(cs->offset_anchor_y, h)}
                                             : origin;
    Point from = {area.w / 2, area.h / 2}, at = {0, 0};
    if (m->centred)
        from = (Point){len_resolve(m->path.v[0], area.w), len_resolve(m->path.v[1], area.h)};
    else if (cs->offset_at == 1)
        from = (Point){-area.x, -area.y};
    else if (cs->offset_at == 2)
        from = (Point){len_resolve(cs->offset_x, area.w), len_resolve(cs->offset_y, area.h)};
    f32 angle = 0;
    if (!m->path.kind) {
        f32 len = ray_length(m, from, area.w, area.h);
        if (m->contain)
            len = MAX(0, len - MAX(w, h) / 2);
        const f32 d = len_resolve(cs->offset_distance, len);
        angle       = m->angle * (f32)M_PI / 180 - (f32)M_PI / 2;
        at          = (Point){area.x + from.x + d * cosf(angle), area.y + from.y + d * sinf(angle)};
    } else {
        Path p     = {0};
        ClipPath k = m->path;
        bool own   = k.kind == CLIP_PATH;
        if (!m->centred && (k.kind == CLIP_CIRCLE || k.kind == CLIP_ELLIPSE)) {
            k.v[0] = (Len){.kind = LEN_PX, .v = from.x};
            k.v[1] = (Len){.kind = LEN_PX, .v = from.y};
        }
        if (k.kind == CLIP_URL)
            own = !e || !motion_url || !motion_url(e, k.str, &p);
        else if (k.only_box)
            box_path(&p, (Rect){-in[3], -in[0], area.w + in[1] + in[3], area.h + in[0] + in[2]},
                     rad, in);
        else
            clip_shape_path(&k, (Rect){0, 0, area.w, area.h}, &p);
        const f32 len     = path_length(&p);
        f32 d             = len_resolve(cs->offset_distance, len);
        const bool closed = p.verbs.n && p.verbs.p[p.verbs.n - 1] == PATH_CLOSE;
        if (closed && len > 0 && (d < 0 || d > len)) {
            d = fmodf(d, len);
            if (d < 0)
                d += len;
        } else
            d = CLAMP(d, 0, len);
        if (!p.verbs.n || !path_point_at(&p, d, &at, &angle)) {
            at    = own ? (Point){0, 0} : from;
            angle = 0;
        }
        path_free(&p);
        if (!own) {
            at.x += area.x;
            at.y += area.y;
        }
    }
    if (!isfinite(at.x) || !isfinite(at.y))
        return false;
    if (cs->offset_fixed)
        angle = 0;
    angle += fmodf(cs->offset_angle, 360) * (f32)M_PI / 180;
    const f32 c = cosf(angle), s = sinf(angle);
    const Mat turn = {c, s, -s, c, at.x - origin.x, at.y - origin.y};
    *out           = mat_mul(turn, (Mat){1, 0, 0, 1, origin.x - anchor.x, origin.y - anchor.y});
    return true;
}

/**
 * Return the overflow clip edge of a box in border box space, by overflow-clip-margin.
 * @param b (const Box*)
 * @return (Rect)
 */
Rect box_clip_edge(const Box* b) {
    Rect r      = box_padding_rect((Box*)(uintptr_t)b);
    const Str m = style_text(b->cs, PROP_overflow_clip_margin);
    if (!m.n || (box_is_scroller(b) && b->cs->overflow_x != OVF_HIDDEN))
        return r;
    if (box_is_scroller(b) && str_find(m, S("border-box")) >= 0)
        return r;
    const Rect pad = r;
    if (str_find(m, S("content-box")) >= 0)
        r = box_content_rect((Box*)(uintptr_t)b);
    else if (str_find(m, S("border-box")) >= 0)
        r = (Rect){0, 0, b->w, b->h};
    size_t i = 0;
    while (i < m.n && !ch_digit(m.p[i]))
        i++;
    const f32 v = i < m.n ? strtof(m.p + i, NULL) : 0, by = i && m.p[i - 1] == '-' ? -v : v;
    r = (Rect){r.x - by, r.y - by, MAX(0, r.w + 2 * by), MAX(0, r.h + 2 * by)};
    return box_is_scroller(b) ? rect_intersect(r, pad) : r;
}
