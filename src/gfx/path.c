#include "internal.h"

/**
 * Return the matrix that applies n first, then m.
 * @param m (Mat)
 * @param n (Mat)
 * @return (Mat)
 */
Mat mat_mul(Mat m, Mat n) {
    return (Mat){m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b,       m.a * n.c + m.c * n.d,
                 m.b * n.c + m.d * n.d, m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f};
}

/**
 * Return the double-precision matrix that applies n first, then m.
 * @param m (DMat)
 * @param n (DMat)
 * @return (DMat)
 */
DMat dmat_mul(DMat m, DMat n) {
    return (DMat){m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b,       m.a * n.c + m.c * n.d,
                  m.b * n.c + m.d * n.d, m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f};
}

/**
 * Invert a matrix; false, leaving out alone, when it is singular or overflows.
 * @param m (DMat)
 * @param out (DMat*)
 * @return (bool)
 */
bool dmat_invert(DMat m, DMat* out) {
    f64 det = m.a * m.d - m.b * m.c;
    if (!isfinite(det) || det == 0)
        return false;
    f64 k = 1 / det;
    if (!isfinite(k))
        return false;
    DMat r = {m.d * k,
              -m.b * k,
              -m.c * k,
              m.a * k,
              (m.c * m.f - m.d * m.e) * k,
              (m.b * m.e - m.a * m.f) * k};
    if (!isfinite(r.a) || !isfinite(r.b) || !isfinite(r.c) || !isfinite(r.d) || !isfinite(r.e) ||
        !isfinite(r.f))
        return false;
    *out = r;
    return true;
}

/**
 * Invert a matrix; false, leaving out alone, when the inverse is not finite as floats.
 * @param m (Mat)
 * @param out (Mat*)
 * @return (bool)
 */
bool mat_invert(Mat m, Mat* out) {
    DMat r;
    if (!dmat_invert(dmat(m), &r))
        return false;
    Mat f = {(f32)r.a, (f32)r.b, (f32)r.c, (f32)r.d, (f32)r.e, (f32)r.f};
    if (!isfinite(f.a) || !isfinite(f.b) || !isfinite(f.c) || !isfinite(f.d) || !isfinite(f.e) ||
        !isfinite(f.f))
        return false;
    *out = f;
    return true;
}

/**
 * Transform a point.
 * @param m (Mat)
 * @param x (f32)
 * @param y (f32)
 * @return (Point)
 */
Point mat_apply(Mat m, f32 x, f32 y) {
    return (Point){m.a * x + m.c * y + m.e, m.b * x + m.d * y + m.f};
}

/**
 * Return the largest factor by which a matrix stretches a length; 0 when not finite.
 * @param m (Mat)
 * @return (f64)
 */
f64 mat_max_scale(Mat m) {
    f64 a = m.a, b = m.b, c = m.c, d = m.d;
    f64 e = (a + d) / 2, f = (a - d) / 2, g = (b + c) / 2, h = (b - c) / 2;
    f64 s = sqrt(e * e + h * h) + sqrt(f * f + g * g);
    return isfinite(s) ? s : 0;
}

/**
 * Return the bounds of a transformed rect.
 * @param m (Mat)
 * @param r (Rect)
 * @return (Rect)
 */
Rect mat_rect(Mat m, Rect r) {
    if (m.b == 0 && m.c == 0) {
        f32 x0 = m.a * r.x + m.e, x1 = m.a * (r.x + r.w) + m.e, y0 = m.d * r.y + m.f,
            y1 = m.d * (r.y + r.h) + m.f;
        return (Rect){MIN(x0, x1), MIN(y0, y1), fabsf(m.a * r.w), fabsf(m.d * r.h)};
    }
    Point p[4] = {mat_apply(m, r.x, r.y), mat_apply(m, r.x + r.w, r.y),
                  mat_apply(m, r.x, r.y + r.h), mat_apply(m, r.x + r.w, r.y + r.h)};
    f32 x0 = p[0].x, x1 = x0, y0 = p[0].y, y1 = y0;
    for (int i = 1; i < 4; i++) {
        x0 = MIN(x0, p[i].x);
        x1 = MAX(x1, p[i].x);
        y0 = MIN(y0, p[i].y);
        y1 = MAX(y1, p[i].y);
    }
    return (Rect){x0, y0, x1 - x0, y1 - y0};
}

/**
 * Return the bounds of a transformed rect, limited to +-COORD_MAX; empty on NaN.
 * @param m (Mat)
 * @param r (Rect)
 * @return (DRect)
 */
DRect mat_drect(Mat m, Rect r) {
    f64 xs[2] = {r.x, (f64)r.x + r.w}, ys[2] = {r.y, (f64)r.y + r.h};
    if (isinf(r.w) && isinf(r.x))
        xs[1] = r.w;
    if (isinf(r.h) && isinf(r.y))
        ys[1] = r.h;
    DRect o = {INFINITY, INFINITY, -INFINITY, -INFINITY};
    for (int i = 0; i < 4; i++) {
        f64 x = clampd(xs[i & 1], -1e30, 1e30), y = clampd(ys[i >> 1], -1e30, 1e30);
        f64 px = m.a * x + m.c * y + m.e, py = m.b * x + m.d * y + m.f;
        if (isnan(px) || isnan(py) || isnan(xs[i & 1]) || isnan(ys[i >> 1]))
            return (DRect){0, 0, 0, 0};
        o.x0 = MIN(o.x0, px);
        o.x1 = MAX(o.x1, px);
        o.y0 = MIN(o.y0, py);
        o.y1 = MAX(o.y1, py);
    }
    return (DRect){clampd(o.x0, -COORD_MAX, COORD_MAX), clampd(o.y0, -COORD_MAX, COORD_MAX),
                   clampd(o.x1, -COORD_MAX, COORD_MAX), clampd(o.y1, -COORD_MAX, COORD_MAX)};
}

/**
 * The epsilon keeps float noise such as 100.00001 from touching one more pixel.
 * @param d (DRect)
 * @return (IRect)
 */
IRect drect_out(DRect d) {
    if (!(d.x1 > d.x0 && d.y1 > d.y0))
        return (IRect){0, 0, 0, 0};
    return (IRect){floor_i(d.x0 + 1e-3), floor_i(d.y0 + 1e-3), ceil_i(d.x1 - 1e-3),
                   ceil_i(d.y1 - 1e-3)};
}

/**
 * Return the bounds of two rects; an empty one does not count.
 * @param a (Rect)
 * @param b (Rect)
 * @return (Rect)
 */
Rect rect_union(Rect a, Rect b) {
    if (rect_empty(a))
        return b;
    if (rect_empty(b))
        return a;
    f32 x = MIN(a.x, b.x), y = MIN(a.y, b.y), x1 = MAX(a.x + a.w, b.x + b.w),
        y1 = MAX(a.y + a.h, b.y + b.h);
    return (Rect){x, y, x1 - x, y1 - y};
}

/**
 * Return the common part of two rects, of size 0 when there is none.
 * @param a (Rect)
 * @param b (Rect)
 * @return (Rect)
 */
Rect rect_intersect(Rect a, Rect b) {
    f32 x = MAX(a.x, b.x), y = MAX(a.y, b.y), x1 = MIN(a.x + a.w, b.x + b.w),
        y1 = MIN(a.y + a.h, b.y + b.h);
    if (!(x1 > x && y1 > y))
        return (Rect){x, y, 0, 0};
    return (Rect){x, y, x1 - x, y1 - y};
}

/**
 * Append a verb and its n points.
 * @param p (Path*)
 * @param v (PathVerb)
 * @param pt (const Point*)
 * @param n (int)
 * @return (void)
 */
static void put(Path* p, PathVerb v, const Point* pt, int n) {
    vec_push(&p->verbs, (u8)v);
    for (int i = 0; i < n; i++)
        vec_push(&p->pts, pt[i]);
}

/**
 * Drawing without a current point starts a subpath at the first given point (canvas rule).
 * @param p (Path*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
static void ensure(Path* p, f32 x, f32 y) {
    if (!p->verbs.n)
        path_move(p, x, y);
}

/**
 * Start a subpath at a point.
 * @param p (Path*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void path_move(Path* p, f32 x, f32 y) { put(p, PATH_MOVE, &(Point){x, y}, 1); }

/**
 * Append a line; without a current point the subpath starts at its end.
 * @param p (Path*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void path_line(Path* p, f32 x, f32 y) {
    ensure(p, x, y);
    put(p, PATH_LINE, &(Point){x, y}, 1);
}

/**
 * Append a quadratic curve; without a current point it starts at the control point.
 * @param p (Path*)
 * @param cx (f32)
 * @param cy (f32)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void path_quad(Path* p, f32 cx, f32 cy, f32 x, f32 y) {
    ensure(p, cx, cy);
    put(p, PATH_QUAD, (Point[]){{cx, cy}, {x, y}}, 2);
}

/**
 * Append a cubic curve; without a current point it starts at the first control point.
 * @param p (Path*)
 * @param ax (f32)
 * @param ay (f32)
 * @param bx (f32)
 * @param by (f32)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void path_cubic(Path* p, f32 ax, f32 ay, f32 bx, f32 by, f32 x, f32 y) {
    ensure(p, ax, ay);
    put(p, PATH_CUBIC, (Point[]){{ax, ay}, {bx, by}, {x, y}}, 3);
}

/**
 * Close the subpath; does nothing on an empty or just closed path.
 * @param p (Path*)
 * @return (void)
 */
void path_close(Path* p) {
    if (p->verbs.n && vec_last(&p->verbs) != PATH_CLOSE)
        put(p, PATH_CLOSE, NULL, 0);
}

/**
 * Free the storage of a path, leaving it empty and usable.
 * @param p (Path*)
 * @return (void)
 */
void path_free(Path* p) {
    vec_free(&p->verbs);
    vec_free(&p->pts);
}

/**
 * Append a rect as a closed subpath, clockwise from the top left.
 * @param p (Path*)
 * @param r (Rect)
 * @return (void)
 */
void path_rect(Path* p, Rect r) {
    path_move(p, r.x, r.y);
    path_line(p, r.x + r.w, r.y);
    path_line(p, r.x + r.w, r.y + r.h);
    path_line(p, r.x, r.y + r.h);
    path_close(p);
}

/**
 * Clean radii and scale them to fit the rect (css-backgrounds-3 5.5); false when all are square.
 * @param r (Rect)
 * @param rad (const f32*)
 * @param q (f32[8])
 * @return (bool)
 */
bool rrect_radii(Rect r, const f32* rad, f32 q[8]) {
    f32 f    = 1;
    bool any = false;
    for (int i = 0; i < 8; i++)
        q[i] = rad && rad[i] > 0 && isfinite(rad[i]) ? rad[i] : 0;
    for (int i = 0; i < 8; i += 2) {
        if (!(q[i] > 0 && q[i + 1] > 0))
            q[i] = q[i + 1] = 0;
        else
            any = true;
    }
    f32 sums[4] = {q[0] + q[2], q[4] + q[6], q[1] + q[7], q[3] + q[5]},
        len[4]  = {r.w, r.w, r.h, r.h};
    for (int i = 0; i < 4; i++)
        if (sums[i] > len[i])
            f = MIN(f, MAX(len[i], 0) / sums[i]);
    for (int i = 0; i < 8; i++)
        q[i] *= f;
    return any;
}

/**
 * Append a rounded rect, its radii reduced to fit; a plain rect when none is positive.
 * @param p (Path*)
 * @param r (Rect)
 * @param rad (const f32[8])
 * @return (void)
 */
void path_rrect(Path* p, Rect r, const f32 rad[8]) {
    f32 q[8];
    if (!rrect_radii(r, rad, q)) {
        path_rect(p, r);
        return;
    }
    const f32 k = 1 - 0.5522847498f;
    f32 x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    path_move(p, x0 + q[0], y0);
    path_line(p, x1 - q[2], y0);
    if (q[2] > 0)
        path_cubic(p, x1 - q[2] * k, y0, x1, y0 + q[3] * k, x1, y0 + q[3]);
    path_line(p, x1, y1 - q[5]);
    if (q[4] > 0)
        path_cubic(p, x1, y1 - q[5] * k, x1 - q[4] * k, y1, x1 - q[4], y1);
    path_line(p, x0 + q[6], y1);
    if (q[6] > 0)
        path_cubic(p, x0 + q[6] * k, y1, x0, y1 - q[7] * k, x0, y1 - q[7]);
    path_line(p, x0, y0 + q[1]);
    if (q[0] > 0)
        path_cubic(p, x0, y0 + q[1] * k, x0 + q[0] * k, y0, x0 + q[0], y0);
    path_close(p);
}

/**
 * Arc of an ellipse from angle a over sweep s, continuing from the current point.
 * @param p (Path*)
 * @param cx (f64)
 * @param cy (f64)
 * @param rx (f64)
 * @param ry (f64)
 * @param rot (f64)
 * @param a (f64)
 * @param s (f64)
 * @return (void)
 */
static void arc_cubics(Path* p, f64 cx, f64 cy, f64 rx, f64 ry, f64 rot, f64 a, f64 s) {
    int n = (int)ceil(fabs(s) / (M_PI / 2) - 1e-9);
    if (n < 1)
        return;
    f64 h = s / n, k = 4.0 / 3 * tan(h / 4), cr = cos(rot), sr = sin(rot);
#define PX(u, v) (f32)(cx + rx * (u) * cr - ry * (v) * sr)
#define PY(u, v) (f32)(cy + rx * (u) * sr + ry * (v) * cr)
    for (int i = 0; i < n; i++) {
        f64 t0 = a + h * i, t1 = a + h * (i + 1), c0 = cos(t0), s0 = sin(t0), c1 = cos(t1),
            s1 = sin(t1);
        path_cubic(p, PX(c0 - k * s0, s0 + k * c0), PY(c0 - k * s0, s0 + k * c0),
                   PX(c1 + k * s1, s1 - k * c1), PY(c1 + k * s1, s1 - k * c1), PX(c1, s1),
                   PY(c1, s1));
    }
}

/**
 * Append an ellipse arc by the rules of canvas ellipse(); ignores bad numbers.
 * @param p (Path*)
 * @param cx (f32)
 * @param cy (f32)
 * @param rx (f32)
 * @param ry (f32)
 * @param rot (f32)
 * @param a0 (f32)
 * @param a1 (f32)
 * @param ccw (bool)
 * @return (void)
 */
void path_arc(Path* p, f32 cx, f32 cy, f32 rx, f32 ry, f32 rot, f32 a0, f32 a1, bool ccw) {
    if (!isfinite(cx) || !isfinite(cy) || !isfinite(rx) || !isfinite(ry) || !isfinite(rot) ||
        !isfinite(a0) || !isfinite(a1) || rx < 0 || ry < 0)
        return;
    f64 tau = 2 * M_PI, s = (f64)a1 - a0;
    if (ccw ? -s >= tau - 1e-6 : s >= tau - 1e-6)
        s = ccw ? -tau : tau;
    else {
        s = fmod(s, tau);
        if (!ccw && s < 0)
            s += tau;
        if (ccw && s > 0)
            s -= tau;
    }
    f64 cr = cos(rot), sr = sin(rot), c = cos(a0), n = sin(a0);
    f32 x = (f32)(cx + rx * c * cr - ry * n * sr), y = (f32)(cy + rx * c * sr + ry * n * cr);
    if (p->verbs.n)
        path_line(p, x, y);
    else
        path_move(p, x, y);
    arc_cubics(p, cx, cy, rx, ry, rot, a0, s);
}

/**
 * Append src transformed by m; src may be dst itself.
 * @param dst (Path*)
 * @param src (const Path*)
 * @param m (Mat)
 * @return (void)
 */
void path_append(Path* dst, const Path* src, Mat m) {
    size_t nv = src->verbs.n, np = src->pts.n;
    for (size_t i = 0; i < nv; i++)
        vec_push(&dst->verbs, src->verbs.p[i]);
    for (size_t i = 0; i < np; i++)
        vec_push(&dst->pts, mat_apply(m, src->pts.p[i].x, src->pts.p[i].y));
}

typedef struct Sp {
    const char *p, *e;
} Sp;

/**
 * Skip white space in path data.
 * @param s (Sp*)
 * @return (void)
 */
static void sp_ws(Sp* s) {
    while (s->p < s->e && ch_ws((u8)*s->p))
        s->p++;
}

/**
 * Skip white space with at most one comma in it.
 * @param s (Sp*)
 * @return (void)
 */
static void sp_sep(Sp* s) {
    sp_ws(s);
    if (s->p < s->e && *s->p == ',') {
        s->p++;
        sp_ws(s);
    }
}

/**
 * Read a number of path data; false, without moving, when there is none.
 * @param s (Sp*)
 * @param out (f64*)
 * @return (bool)
 */
static bool sp_num(Sp* s, f64* out) {
    const char *p = s->p, *e = s->e;
    bool neg = false, any = false;
    if (p < e && (*p == '+' || *p == '-'))
        neg = *p++ == '-';
    f64 v  = 0;
    int ex = 0;
    for (; p < e && ch_digit((u8)*p); p++) {
        any = true;
        if (v < 1e17)
            v = v * 10 + (*p - '0');
        else
            ex++;
    }
    if (p < e && *p == '.') {
        const char* q = p + 1;
        if (q < e && ch_digit((u8)*q)) {
            for (p = q; p < e && ch_digit((u8)*p); p++) {
                any = true;
                if (v < 1e17) {
                    v = v * 10 + (*p - '0');
                    ex--;
                }
            }
        }
    }
    if (!any)
        return false;
    if (p < e && (*p == 'e' || *p == 'E')) {
        const char* q = p + 1;
        bool en       = false;
        if (q < e && (*q == '+' || *q == '-'))
            en = *q++ == '-';
        if (q < e && ch_digit((u8)*q)) {
            int x = 0;
            for (; q < e && ch_digit((u8)*q); q++)
                if (x < 10000)
                    x = x * 10 + (*q - '0');
            ex += en ? -x : x;
            p = q;
        }
    }
    if (ex)
        v = ex < 0 ? v / pow(10, -ex) : v * pow(10, ex);
    if (!(v < 1e30))
        v = 1e30;
    *out = neg ? -v : v;
    s->p = p;
    return true;
}

/**
 * Read an arc flag, a single 0 or 1; false otherwise.
 * @param s (Sp*)
 * @param out (f64*)
 * @return (bool)
 */
static bool sp_flag(Sp* s, f64* out) {
    if (s->p >= s->e || (*s->p != '0' && *s->p != '1'))
        return false;
    *out = *s->p++ - '0';
    return true;
}

/**
 * SVG 1.1 appendix F.6: endpoint to center parameterization.
 * @param p (Path*)
 * @param x0 (f64)
 * @param y0 (f64)
 * @param rx (f64)
 * @param ry (f64)
 * @param deg (f64)
 * @param large (bool)
 * @param sweep (bool)
 * @param x (f64)
 * @param y (f64)
 * @return (void)
 */
static void svg_arc(Path* p, f64 x0, f64 y0, f64 rx, f64 ry, f64 deg, bool large, bool sweep, f64 x,
                    f64 y) {
    if (x0 == x && y0 == y)
        return;
    rx = fabs(rx);
    ry = fabs(ry);
    if (rx == 0 || ry == 0) {
        path_line(p, (f32)x, (f32)y);
        return;
    }
    f64 phi = fmod(deg, 360) * M_PI / 180, c = cos(phi), s = sin(phi), dx = (x0 - x) / 2,
        dy = (y0 - y) / 2;
    f64 xp = c * dx + s * dy, yp = -s * dx + c * dy;
    f64 l = xp * xp / (rx * rx) + yp * yp / (ry * ry);
    if (l > 1) {
        rx *= sqrt(l);
        ry *= sqrt(l);
    }
    f64 den = rx * rx * yp * yp + ry * ry * xp * xp, num = rx * rx * ry * ry - den;
    f64 k = den > 0 && num > 0 ? sqrt(num / den) : 0;
    if (large == sweep)
        k = -k;
    f64 cxp = k * rx * yp / ry, cyp = -k * ry * xp / rx;
    f64 cx = c * cxp - s * cyp + (x0 + x) / 2, cy = s * cxp + c * cyp + (y0 + y) / 2;
    f64 a0 = atan2((yp - cyp) / ry, (xp - cxp) / rx),
        a1 = atan2((-yp - cyp) / ry, (-xp - cxp) / rx), sw = a1 - a0;
    if (sweep && sw < 0)
        sw += 2 * M_PI;
    if (!sweep && sw > 0)
        sw -= 2 * M_PI;
    if (!isfinite(sw) || !isfinite(cx) || !isfinite(cy)) {
        path_line(p, (f32)x, (f32)y);
        return;
    }
    arc_cubics(p, cx, cy, rx, ry, phi, a0, sw);
    if (p->pts.n)
        vec_last(&p->pts) = (Point){(f32)x, (f32)y};
}

typedef struct SvgPen {
    Path* p;
    f64 x, y;
    f64 sx, sy;
    f64 qx, qy;
    char prev;
} SvgPen;

/**
 * Return how many numbers a path command takes, given in upper case; -1 if it is none.
 * @param up (char)
 * @return (int)
 */
static int svg_argc(char up) {
    switch (up) {
    case 'M':
    case 'L':
    case 'T':
        return 2;
    case 'H':
    case 'V':
        return 1;
    case 'C':
        return 6;
    case 'S':
    case 'Q':
        return 4;
    case 'A':
        return 7;
    case 'Z':
        return 0;
    default:
        return -1;
    }
}

/**
 * Append a line from the current point to x, y.
 * @param s (SvgPen*)
 * @param x (f64)
 * @param y (f64)
 * @return (void)
 */
static void pen_line(SvgPen* s, f64 x, f64 y) {
    s->x = x;
    s->y = y;
    path_line(s->p, (f32)x, (f32)y);
}

/**
 * Append one segment of command up with numbers a, relative to bx, by; first: it is no repetition.
 * @param s (SvgPen*)
 * @param up (char)
 * @param a (const f64*)
 * @param bx (f64)
 * @param by (f64)
 * @param first (bool)
 * @return (void)
 */
static void pen_segment(SvgPen* s, char up, const f64* a, f64 bx, f64 by, bool first) {
    const f64 x = s->x, y = s->y;
    switch (up) {
    case 'M':
        if (!first) {
            pen_line(s, bx + a[0], by + a[1]);
            break;
        }
        s->x = s->sx = bx + a[0];
        s->y = s->sy = by + a[1];
        path_move(s->p, (f32)s->x, (f32)s->y);
        break;
    case 'L':
        pen_line(s, bx + a[0], by + a[1]);
        break;
    case 'H':
        pen_line(s, bx + a[0], y);
        break;
    case 'V':
        pen_line(s, x, by + a[0]);
        break;
    case 'C':
    case 'S': {
        const bool smooth = s->prev == 'C' || s->prev == 'S';
        const f64 c1x     = up == 'C' ? bx + a[0]
                            : smooth  ? 2 * x - s->qx
                                      : x,
                  c1y     = up == 'C' ? by + a[1]
                            : smooth  ? 2 * y - s->qy
                                      : y;
        const f64* r      = up == 'C' ? a + 2 : a;
        s->qx             = bx + r[0];
        s->qy             = by + r[1];
        s->x              = bx + r[2];
        s->y              = by + r[3];
        path_cubic(s->p, (f32)c1x, (f32)c1y, (f32)s->qx, (f32)s->qy, (f32)s->x, (f32)s->y);
        break;
    }
    case 'Q':
        s->qx = bx + a[0];
        s->qy = by + a[1];
        s->x  = bx + a[2];
        s->y  = by + a[3];
        path_quad(s->p, (f32)s->qx, (f32)s->qy, (f32)s->x, (f32)s->y);
        break;
    case 'T': {
        const bool smooth = s->prev == 'Q' || s->prev == 'T';
        s->qx             = smooth ? 2 * x - s->qx : x;
        s->qy             = smooth ? 2 * y - s->qy : y;
        s->x              = bx + a[0];
        s->y              = by + a[1];
        path_quad(s->p, (f32)s->qx, (f32)s->qy, (f32)s->x, (f32)s->y);
        break;
    }
    case 'A':
        s->x = bx + a[5];
        s->y = by + a[6];
        svg_arc(s->p, x, y, a[0], a[1], a[2], a[3] != 0, a[4] != 0, s->x, s->y);
        break;
    default:
        break;
    }
}

/**
 * Read the numbers of a command and all its repetitions; false on a syntax error.
 * @param s (SvgPen*)
 * @param in (Sp*)
 * @param cmd (char)
 * @param argc (int)
 * @return (bool)
 */
static bool pen_command(SvgPen* s, Sp* in, char cmd, int argc) {
    const char up  = (char)(cmd & ~0x20);
    const bool rel = cmd >= 'a';
    sp_ws(in);
    for (bool first = true;; first = false) {
        f64 a[7];
        const char* mark = in->p;
        if (!first) {
            sp_sep(in);
            if (in->p >= in->e || ch_alpha((u8)*in->p))
                return !memchr(mark, ',', (size_t)(in->p - mark));
        }
        for (int i = 0; i < argc; i++) {
            if (i)
                sp_sep(in);
            if (!(up == 'A' && (i == 3 || i == 4) ? sp_flag(in, &a[i]) : sp_num(in, &a[i])))
                return false;
        }
        if (up != 'M' && s->prev == 'Z')
            path_move(s->p, (f32)s->sx, (f32)s->sy);
        pen_segment(s, up, a, rel ? s->x : 0, rel ? s->y : 0, first);
        s->prev = up;
    }
}

/**
 * Append SVG path data; false on a syntax error, keeping the valid prefix.
 * @param p (Path*)
 * @param d (Str)
 * @return (bool)
 */
bool path_svg(Path* p, Str d) {
    Sp in    = {d.p, d.p + d.n};
    SvgPen s = {.p = p};
    for (;;) {
        sp_ws(&in);
        if (in.p >= in.e)
            return true;
        const char cmd = *in.p++, up = (char)(cmd & ~0x20);
        const int argc = svg_argc(up);
        if (argc < 0 || !ch_alpha((u8)cmd) || (!s.prev && up != 'M'))
            return false;
        if (up == 'Z') {
            path_close(p);
            s.x    = s.sx;
            s.y    = s.sy;
            s.prev = 'Z';
        } else if (!pen_command(&s, &in, cmd, argc))
            return false;
    }
}

/**
 * Return how many chords (1 to 4096) keep a curve of deviation dev within tol.
 * @param dev (f64)
 * @param tol (f64)
 * @return (int)
 */
int curve_steps(f64 dev, f64 tol) {
    f64 n = sqrt(dev / tol);
    return n > 1 ? (n < 4096 ? (int)ceil(n) : 4096) : 1;
}

typedef struct Seg {
    int kind;
    f64 x[4], y[4];
} Seg;

typedef struct PathIter {
    const Path* p;
    size_t v, k;
    f64 cx, cy, sx, sy;
    bool open;
} PathIter;

/**
 * close_open: also yield the implicit closing line of unclosed subpaths, as filling does.
 * @param it (PathIter*)
 * @param s (Seg*)
 * @param close_open (bool)
 * @return (bool)
 */
static bool path_next(PathIter* it, Seg* s, bool close_open) {
    const Path* p = it->p;
    while (it->v < p->verbs.n) {
        int verb       = p->verbs.p[it->v];
        const Point* q = p->pts.p + it->k;
        if (verb == PATH_MOVE || verb == PATH_CLOSE) {
            if (it->open && (verb == PATH_CLOSE || close_open)) {
                it->open = false;
                if (it->cx != it->sx || it->cy != it->sy) {
                    *s     = (Seg){1, {it->cx, it->sx}, {it->cy, it->sy}};
                    it->cx = it->sx;
                    it->cy = it->sy;
                    return true;
                }
            }
            it->v++;
            it->open = false;
            if (verb == PATH_CLOSE) {
                it->cx = it->sx;
                it->cy = it->sy;
                continue;
            }
            it->k++;
            it->cx = it->sx = q->x;
            it->cy = it->sy = q->y;
            *s              = (Seg){0, {q->x}, {q->y}};
            return true;
        }
        int n   = verb == PATH_LINE ? 1 : verb == PATH_QUAD ? 2 : 3;
        s->kind = n;
        s->x[0] = it->cx;
        s->y[0] = it->cy;
        for (int i = 0; i < n; i++) {
            s->x[i + 1] = q[i].x;
            s->y[i + 1] = q[i].y;
        }
        it->cx = q[n - 1].x;
        it->cy = q[n - 1].y;
        it->k += (size_t)n;
        it->v++;
        it->open = true;
        return true;
    }
    if (it->open && close_open && (it->cx != it->sx || it->cy != it->sy)) {
        *s       = (Seg){1, {it->cx, it->sx}, {it->cy, it->sy}};
        it->open = false;
        return true;
    }
    return false;
}

/**
 * Evaluate one coordinate of a Bezier curve of degree 1 to 3 at t.
 * @param v (const f64*)
 * @param deg (int)
 * @param t (f64)
 * @return (f64)
 */
static f64 bez(const f64* v, int deg, f64 t) {
    f64 u = 1 - t;
    if (deg == 1)
        return v[0] * u + v[1] * t;
    if (deg == 2)
        return v[0] * u * u + 2 * v[1] * u * t + v[2] * t * t;
    return v[0] * u * u * u + 3 * v[1] * u * u * t + 3 * v[2] * u * t * t + v[3] * t * t * t;
}

/**
 * Evaluate the derivative of one coordinate of a Bezier curve at t.
 * @param v (const f64*)
 * @param deg (int)
 * @param t (f64)
 * @return (f64)
 */
static f64 bez_d(const f64* v, int deg, f64 t) {
    f64 u = 1 - t;
    if (deg == 1)
        return v[1] - v[0];
    if (deg == 2)
        return 2 * ((v[1] - v[0]) * u + (v[2] - v[1]) * t);
    return 3 * ((v[1] - v[0]) * u * u + 2 * (v[2] - v[1]) * u * t + (v[3] - v[2]) * t * t);
}

/**
 * Zeros of the derivative, for tight bounds.
 * @param v (const f64*)
 * @param deg (int)
 * @param t (f64[2])
 * @return (int)
 */
static int bez_extrema(const f64* v, int deg, f64 t[2]) {
    int n = 0;
    if (deg == 2) {
        f64 d = v[0] - 2 * v[1] + v[2];
        if (d != 0)
            t[n++] = (v[0] - v[1]) / d;
    } else if (deg == 3) {
        f64 a = -v[0] + 3 * v[1] - 3 * v[2] + v[3], b = 2 * (v[0] - 2 * v[1] + v[2]),
            c = v[1] - v[0], disc = b * b - 4 * a * c;
        if (fabs(a) < 1e-12 * (fabs(b) + fabs(c))) {
            if (b != 0)
                t[n++] = -c / b;
        } else if (disc >= 0) {
            f64 q  = -0.5 * (b + copysign(sqrt(disc), b));
            t[n++] = q / a;
            if (q != 0)
                t[n++] = c / q;
        }
    }
    return n;
}

/**
 * Return the tight bounds of a path, curves included; lone moves count only without drawing.
 * @param p (const Path*)
 * @return (Rect)
 */
Rect path_bounds(const Path* p) {
    f64 b[4] = {INFINITY, INFINITY, -INFINITY, -INFINITY}, mx = 0, my = 0;
    bool any    = false;
    PathIter it = {.p = p};
    Seg s;
    while (path_next(&it, &s, false)) {
        if (s.kind == 0) {
            mx = s.x[0];
            my = s.y[0];
            if (!any) {
                b[0] = b[2] = mx;
                b[1] = b[3] = my;
            }
            continue;
        }
        if (!any) {
            b[0] = b[1] = INFINITY;
            b[2] = b[3] = -INFINITY;
            any         = true;
        }
        for (int ax = 0; ax < 2; ax++) {
            const f64* v = ax ? s.y : s.x;
            f64 t[2];
            for (int e = 0; e < 2; e++) {
                f64 q     = v[e ? s.kind : 0];
                b[ax]     = MIN(b[ax], q);
                b[ax + 2] = MAX(b[ax + 2], q);
            }
            for (int n = bez_extrema(v, s.kind, t); n-- > 0;)
                if (t[n] > 0 && t[n] < 1) {
                    f64 q     = bez(v, s.kind, t[n]);
                    b[ax]     = MIN(b[ax], q);
                    b[ax + 2] = MAX(b[ax + 2], q);
                }
        }
    }
    if (!(b[2] >= b[0] && b[3] >= b[1]))
        return (Rect){0, 0, 0, 0};
    return (Rect){(f32)b[0], (f32)b[1], (f32)(b[2] - b[0]), (f32)(b[3] - b[1])};
}

/**
 * Return how far a curve segment can stray from its chord, for curve_steps().
 * @param s (const Seg*)
 * @return (f64)
 */
static f64 seg_dev(const Seg* s) {
    f64 d = 0;
    for (int i = 0; i + 2 <= s->kind; i++)
        d = MAX(d, hypot(s->x[i] - 2 * s->x[i + 1] + s->x[i + 2],
                         s->y[i] - 2 * s->y[i + 1] + s->y[i + 2]));
    return s->kind == 2 ? d / 4 : d * 0.75;
}

/**
 * Return how many chords approximate a segment within tol.
 * @param s (const Seg*)
 * @param tol (f64)
 * @return (int)
 */
static int seg_steps(const Seg* s, f64 tol) {
    return s->kind == 1 ? 1 : curve_steps(seg_dev(s), tol);
}

/**
 * Tell whether a point is inside a path or on its outline, open subpaths closed as for filling.
 * @param p (const Path*)
 * @param px (f32)
 * @param py (f32)
 * @param evenodd (bool)
 * @return (bool)
 */
bool path_contains(const Path* p, f32 px, f32 py, bool evenodd) {
    if (!isfinite(px) || !isfinite(py))
        return false;
    Rect b = path_bounds(p);
    if (px < b.x || py < b.y || px > b.x + b.w || py > b.y + b.h)
        return false;
    f64 tol     = MAX((f64)MAX(b.w, b.h), 1e-6) * 1e-5;
    int w       = 0;
    PathIter it = {.p = p};
    Seg s;
    while (path_next(&it, &s, true)) {
        if (!s.kind)
            continue;
        f64 lo = INFINITY, hi = -INFINITY;
        for (int i = 0; i <= s.kind; i++) {
            lo = MIN(lo, s.y[i]);
            hi = MAX(hi, s.y[i]);
        }
        if (py < lo || py > hi)
            continue;
        int n  = seg_steps(&s, tol);
        f64 x0 = s.x[0], y0 = s.y[0];
        for (int i = 1; i <= n; i++) {
            f64 x1 = i == n ? s.x[s.kind] : bez(s.x, s.kind, (f64)i / n),
                y1 = i == n ? s.y[s.kind] : bez(s.y, s.kind, (f64)i / n);
            f64 cr = (x1 - x0) * (py - y0) - (px - x0) * (y1 - y0);
            if (cr == 0 && px >= MIN(x0, x1) && px <= MAX(x0, x1) && py >= MIN(y0, y1) &&
                py <= MAX(y0, y1))
                return true;
            if (y0 <= py && y1 > py && cr < 0)
                w++;
            if (y1 <= py && y0 > py && cr > 0)
                w--;
            x0 = x1;
            y0 = y1;
        }
    }
    return evenodd ? w & 1 : w != 0;
}

/**
 * Return the flattening tolerance for measuring a path, relative to its size.
 * @param p (const Path*)
 * @return (f64)
 */
static f64 measure_tol(const Path* p) {
    Rect b = path_bounds(p);
    f64 t  = MAX((f64)MAX(b.w, b.h), 1e-6) * 1e-4;
    return MIN(t, 0.02);
}

/**
 * Return the length of all segments of a path; 0 when not finite.
 * @param p (const Path*)
 * @return (f32)
 */
f32 path_length(const Path* p) {
    f64 len = 0, tol = measure_tol(p);
    PathIter it = {.p = p};
    Seg s;
    while (path_next(&it, &s, false)) {
        if (!s.kind)
            continue;
        int n  = seg_steps(&s, tol);
        f64 x0 = s.x[0], y0 = s.y[0];
        for (int i = 1; i <= n; i++) {
            f64 x1 = bez(s.x, s.kind, (f64)i / n), y1 = bez(s.y, s.kind, (f64)i / n);
            len += hypot(x1 - x0, y1 - y0);
            x0 = x1;
            y0 = y1;
        }
    }
    return isfinite(len) ? (f32)len : 0;
}

/**
 * Find the point and direction at a distance along a path, its end when past it.
 * @param p (const Path*)
 * @param dist (f32)
 * @param pt (Point*)
 * @param angle (f32*)
 * @return (bool)
 */
bool path_point_at(const Path* p, f32 dist, Point* pt, f32* angle) {
    if (!p->verbs.n || isnan(dist))
        return false;
    f64 left = MAX(dist, 0), tol = measure_tol(p), x = p->pts.p[0].x, y = p->pts.p[0].y, ang = 0;
    PathIter it = {.p = p};
    Seg s;
    while (path_next(&it, &s, false)) {
        if (!s.kind)
            continue;
        int n  = seg_steps(&s, tol);
        f64 x0 = s.x[0], y0 = s.y[0];
        for (int i = 1; i <= n; i++) {
            f64 x1 = bez(s.x, s.kind, (f64)i / n), y1 = bez(s.y, s.kind, (f64)i / n),
                l = hypot(x1 - x0, y1 - y0);
            if (!(l > 0))
                continue;
            f64 f = MIN(left / l, 1), t = (i - 1 + f) / n, dx = bez_d(s.x, s.kind, t),
                dy = bez_d(s.y, s.kind, t);
            if (hypot(dx, dy) < 1e-9 * l) {
                dx = x1 - x0;
                dy = y1 - y0;
            }
            x   = x0 + (x1 - x0) * f;
            y   = y0 + (y1 - y0) * f;
            ang = atan2(dy, dx);
            if (left <= l)
                goto done;
            left -= l;
            x0 = x1;
            y0 = y1;
        }
    }
done:
    if (pt)
        *pt = (Point){(f32)x, (f32)y};
    if (angle)
        *angle = (f32)ang;
    return true;
}

/**
 * Tell whether a path is one upright rect, and return it in out.
 * @param p (const Path*)
 * @param out (Rect*)
 * @return (bool)
 */
bool path_is_rect(const Path* p, Rect* out) {
    const u8* v    = p->verbs.p;
    const Point* q = p->pts.p;
    size_t n       = p->verbs.n;
    if (n && v[n - 1] == PATH_MOVE)
        n--;
    if (n < 4 || n > 6 || v[0] != PATH_MOVE)
        return false;
    size_t lines = 0;
    for (size_t i = 1; i < n; i++) {
        if (v[i] == PATH_LINE && lines == i - 1)
            lines++;
        else if (v[i] != PATH_CLOSE || i != n - 1)
            return false;
    }
    if (lines == 4 && (q[4].x != q[0].x || q[4].y != q[0].y))
        return false;
    if (lines != 3 && lines != 4)
        return false;
    bool h = q[0].y == q[1].y && q[1].x == q[2].x && q[2].y == q[3].y && q[3].x == q[0].x;
    bool w = q[0].x == q[1].x && q[1].y == q[2].y && q[2].x == q[3].x && q[3].y == q[0].y;
    if (!h && !w)
        return false;
    f32 x = MIN(q[0].x, q[2].x), y = MIN(q[0].y, q[2].y);
    *out = (Rect){x, y, MAX(q[0].x, q[2].x) - x, MAX(q[0].y, q[2].y) - y};
    return true;
}
