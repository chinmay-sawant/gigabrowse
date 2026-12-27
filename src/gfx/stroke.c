#include "internal.h"

typedef struct Pt {
    f64 x, y;
    bool smooth;
} Pt;

typedef struct Poly {
    VEC(Pt) p;
    Pt t0, t1;
} Poly;

typedef struct Stk {
    f64 hw, miter, arc;
    int cap, join;
    Path* out;
    bool first;
} Stk;

/**
 * Append a point to the outline, starting a subpath with the first one.
 * @param s (Stk*)
 * @param x (f64)
 * @param y (f64)
 * @return (void)
 */
static void emit(Stk* s, f64 x, f64 y) {
    if (s->first) {
        path_move(s->out, (f32)x, (f32)y);
        s->first = false;
    } else
        path_line(s->out, (f32)x, (f32)y);
}

/**
 * From p+o, turning by angle th (0..pi) to its end, excluding both endpoints.
 * @param s (Stk*)
 * @param p (Pt)
 * @param o (Pt)
 * @param th (f64)
 * @return (void)
 */
static void emit_arc(Stk* s, Pt p, Pt o, f64 th) {
    int n = (int)ceil(th / s->arc);
    if (n < 2)
        return;
    f64 c = cos(th / n), sn = sin(th / n);
    for (int i = 1; i < n; i++) {
        o = (Pt){o.x * c - o.y * sn, o.x * sn + o.y * c, 0};
        emit(s, p.x + o.x, p.y + o.y);
    }
}

/**
 * Emit the line cap at p, where the line leaves in the direction d.
 * @param s (Stk*)
 * @param p (Pt)
 * @param d (Pt)
 * @return (void)
 */
static void emit_cap(Stk* s, Pt p, Pt d) {
    f64 h = s->hw;
    Pt o  = {d.y * h, -d.x * h, 0};
    emit(s, p.x + o.x, p.y + o.y);
    if (s->cap == CAP_ROUND)
        emit_arc(s, p, o, M_PI);
    else if (s->cap == CAP_SQUARE) {
        emit(s, p.x + o.x + d.x * h, p.y + o.y + d.y * h);
        emit(s, p.x - o.x + d.x * h, p.y - o.y + d.y * h);
    }
    emit(s, p.x - o.x, p.y - o.y);
}

/**
 * Emit one side of the corner at p from direction d0 to d1, with segments of length l0, l1.
 * @param s (Stk*)
 * @param p (Pt)
 * @param d0 (Pt)
 * @param d1 (Pt)
 * @param l0 (f64)
 * @param l1 (f64)
 * @return (void)
 */
static void emit_corner(Stk* s, Pt p, Pt d0, Pt d1, f64 l0, f64 l1) {
    f64 h = s->hw, cr = d0.x * d1.y - d0.y * d1.x, dt = d0.x * d1.x + d0.y * d1.y;
    Pt a = {d0.y * h, -d0.x * h, 0}, b = {d1.y * h, -d1.x * h, 0};
    if (fabs(cr) < 1e-9 && dt > 0) {
        emit(s, p.x + b.x, p.y + b.y);
        return;
    }
    if (cr < 0) {
        f64 k = 1 + dt;
        if (k > 1e-9 && -cr / k * h <= MIN(l0, l1) * 0.505) {
            emit(s, p.x + (a.x + b.x) / k, p.y + (a.y + b.y) / k);
            return;
        }
        emit(s, p.x + a.x, p.y + a.y);
        emit(s, p.x, p.y);
        emit(s, p.x + b.x, p.y + b.y);
        return;
    }
    int join = p.smooth ? JOIN_ROUND : s->join;
    if (join == JOIN_MITER) {
        f64 k = 1 + dt;
        if (k > 1e-9 && s->miter * s->miter * k >= 2 * (1 - 1e-6)) {
            emit(s, p.x + (a.x + b.x) / k, p.y + (a.y + b.y) / k);
            return;
        }
    }
    emit(s, p.x + a.x, p.y + a.y);
    if (join == JOIN_ROUND)
        emit_arc(s, p, a, atan2(MAX(cr, 0), dt));
    emit(s, p.x + b.x, p.y + b.y);
}

/**
 * Store the unit direction from a to b in d (1, 0 when equal) and return their distance.
 * @param a (Pt)
 * @param b (Pt)
 * @param d (Pt*)
 * @return (f64)
 */
static f64 dir_of(Pt a, Pt b, Pt* d) {
    f64 dx = b.x - a.x, dy = b.y - a.y, l = hypot(dx, dy);
    *d = l > 0 ? (Pt){dx / l, dy / l, 0} : (Pt){1, 0, 0};
    return l;
}

/**
 * Return the opposite direction.
 * @param d (Pt)
 * @return (Pt)
 */
static Pt neg(Pt d) { return (Pt){-d.x, -d.y, 0}; }

/**
 * Emit the outline of a polyline, with caps when open; dot_dir turns the caps of a lone point.
 * @param s (Stk*)
 * @param p (const Pt*)
 * @param n (size_t)
 * @param closed (bool)
 * @param dot_dir (Pt)
 * @param ends (const Poly*)
 * @return (void)
 */
static void stroke_poly(Stk* s, const Pt* p, size_t n, bool closed, Pt dot_dir, const Poly* ends) {
    if (n && closed && n > 1 && p[0].x == p[n - 1].x && p[0].y == p[n - 1].y)
        n--;
    if (!n)
        return;
    if (n == 1) {
        if (s->cap == CAP_BUTT)
            return;
        s->first = true;
        emit_cap(s, p[0], dot_dir);
        emit_cap(s, p[0], neg(dot_dir));
        path_close(s->out);
        return;
    }
    Pt d, e;
    f64 l0, l1;
    s->first = true;
    if (closed) {
        l0 = dir_of(p[n - 1], p[0], &d);
        for (size_t i = 0; i < n; i++, d = e, l0 = l1) {
            l1 = dir_of(p[i], p[(i + 1) % n], &e);
            emit_corner(s, p[i], d, e, l0, l1);
        }
        path_close(s->out);
        s->first = true;
        l0       = dir_of(p[0], p[n - 1], &d);
        for (size_t i = n; i-- > 0; d = e, l0 = l1) {
            l1 = dir_of(p[i], p[(i + n - 1) % n], &e);
            emit_corner(s, p[i], d, e, l0, l1);
        }
        path_close(s->out);
        return;
    }
    l0 = dir_of(p[0], p[1], &d);
    emit_cap(s, p[0], neg(ends && (ends->t0.x != 0 || ends->t0.y != 0) ? ends->t0 : d));
    for (size_t i = 1; i + 1 < n; i++, d = e, l0 = l1) {
        l1 = dir_of(p[i], p[i + 1], &e);
        emit_corner(s, p[i], d, e, l0, l1);
    }
    emit_cap(s, p[n - 1], ends && (ends->t1.x != 0 || ends->t1.y != 0) ? ends->t1 : d);
    l0 = dir_of(p[n - 1], p[n - 2], &d);
    for (size_t i = n - 2; i > 0; i--, d = e, l0 = l1) {
        l1 = dir_of(p[i], p[i - 1], &e);
        emit_corner(s, p[i], d, e, l0, l1);
    }
    path_close(s->out);
}

typedef struct Dash {
    f64* v;
    int n;
    f64 sum, off;
    const Rect* cull;
    i64 budget;
} Dash;

/**
 * Part of a..b inside the cull rect, as distances along it. False when entirely outside.
 * @param r (const Rect*)
 * @param a (Pt)
 * @param d (Pt)
 * @param len (f64)
 * @param t0 (f64*)
 * @param t1 (f64*)
 * @return (bool)
 */
static bool seg_visible(const Rect* r, Pt a, Pt d, f64 len, f64* t0, f64* t1) {
    *t0       = 0;
    *t1       = len;
    f64 lo[2] = {r->x, r->y}, hi[2] = {(f64)r->x + r->w, (f64)r->y + r->h}, p[2] = {a.x, a.y},
        v[2] = {d.x, d.y};
    for (int i = 0; i < 2; i++) {
        if (fabs(v[i]) < 1e-12) {
            if (p[i] < lo[i] || p[i] > hi[i])
                return false;
            continue;
        }
        f64 u = (lo[i] - p[i]) / v[i], w = (hi[i] - p[i]) / v[i];
        *t0 = MAX(*t0, MIN(u, w));
        *t1 = MIN(*t1, MAX(u, w));
    }
    return *t0 < *t1;
}

/**
 * Dash ends land a rounding error away from vertices; such micro segments would have a random
 * direction.
 * @param q (Poly*)
 * @param p (Pt)
 * @return (void)
 */
static void dash_pt(Poly* q, Pt p) {
    if (!q->p.n || hypot(vec_last(&q->p).x - p.x, vec_last(&q->p).y - p.y) > 1e-6)
        vec_push(&q->p, p);
}

/**
 * Stroke the dashes of a polyline, skipping whole periods outside the cull rect.
 * @param s (Stk*)
 * @param d (Dash*)
 * @param p (const Pt*)
 * @param n (size_t)
 * @param closed (bool)
 * @return (void)
 */
static void dash_poly(Stk* s, Dash* d, const Pt* p, size_t n, bool closed) {
    Poly cur = {0}, head = {0};
    f64 off = fmod(d->off, d->sum);
    if (off < 0)
        off += d->sum;
    int k = 0;
    while (off > 0 && off >= d->v[k] && k < d->n - 1) {
        off -= d->v[k];
        k++;
    }
    f64 rem = MAX(d->v[k] - off, 0);
    bool on = !(k & 1), whole = on, have_head = false;
    size_t segs = closed ? n : n - 1;
    Pt dir      = {1, 0, 0};
    if (on)
        vec_push(&cur.p, p[0]);
    for (size_t i = 0; i < segs; i++) {
        Pt a = p[i], b = p[(i + 1) % n], nd;
        f64 len = dir_of(a, b, &nd), pos = 0, t0 = 0, t1 = len;
        if (!(len > 0))
            continue;
        dir = nd;
        if (d->cull && !seg_visible(d->cull, a, dir, len, &t0, &t1))
            t0 = t1 = len;
        while (rem <= len - pos) {
            pos += rem;
            Pt q = {a.x + dir.x * pos, a.y + dir.y * pos, 0};
            if (on) {
                if (cur.p.n)
                    dash_pt(&cur, q);
                if (closed && whole) {
                    Poly t    = head;
                    head      = cur;
                    cur       = t;
                    have_head = true;
                } else
                    stroke_poly(s, cur.p.p, cur.p.n, false, dir, NULL);
                cur.p.n = 0;
                whole   = false;
            }
            k   = (k + 1) % d->n;
            on  = !(k & 1);
            rem = d->v[k];
            if (--d->budget < 0) {
                vec_free(&cur.p);
                vec_free(&head.p);
                return;
            }
            f64 stop = pos < t0 ? t0 : pos >= t1 ? len : pos;
            if (stop - pos > d->sum) {
                pos += floor((stop - pos) / d->sum) * d->sum;
                q.x = a.x + dir.x * pos;
                q.y = a.y + dir.y * pos;
            }
            if (on)
                vec_push(&cur.p, q);
        }
        rem -= len - pos;
        if (on)
            dash_pt(&cur, b);
    }
    if (on && closed && whole)
        stroke_poly(s, p, n, true, dir, NULL);
    else if (on) {
        if (have_head)
            for (size_t i = 0; i < head.p.n; i++)
                dash_pt(&cur, head.p.p[i]);
        stroke_poly(s, cur.p.p, cur.p.n, false, dir, NULL);
    } else if (have_head)
        stroke_poly(s, head.p.p, head.p.n, false, dir, NULL);
    vec_free(&cur.p);
    vec_free(&head.p);
}

/**
 * Append a point to a polyline unless it repeats the last one.
 * @param q (Poly*)
 * @param x (f64)
 * @param y (f64)
 * @param smooth (bool)
 * @return (void)
 */
static void add_pt(Poly* q, f64 x, f64 y, bool smooth) {
    if (q->p.n) {
        Pt* l = &vec_last(&q->p);
        if (l->x == x && l->y == y) {
            l->smooth &= smooth;
            return;
        }
    }
    vec_push(&q->p, (Pt){x, y, smooth});
}

/**
 * Append a flattened curve within tol and record its exact end directions.
 * @param q (Poly*)
 * @param p0 (Point)
 * @param c (const Point*)
 * @param deg (int)
 * @param tol (f64)
 * @return (void)
 */
static void add_curve(Poly* q, Point p0, const Point* c, int deg, f64 tol) {
    f64 x[4] = {p0.x, c[0].x, c[1].x, deg == 3 ? c[2].x : 0},
        y[4] = {p0.y, c[0].y, c[1].y, deg == 3 ? c[2].y : 0}, dev = 0;
    for (int i = 0; i + 2 <= deg; i++)
        dev = MAX(dev, hypot(x[i] - 2 * x[i + 1] + x[i + 2], y[i] - 2 * y[i + 1] + y[i + 2]));
    int n = curve_steps(deg == 2 ? dev / 4 : dev * 0.75, tol), a = 1, b = deg - 1;
    if (!(x[0] == x[deg] && y[0] == y[deg] && dev == 0)) {
        while (a < deg && x[a] == x[0] && y[a] == y[0])
            a++;
        while (b > 0 && x[b] == x[deg] && y[b] == y[deg])
            b--;
        if (q->p.n == 1)
            dir_of((Pt){x[0], y[0], 0}, (Pt){x[a], y[a], 0}, &q->t0);
        dir_of((Pt){x[b], y[b], 0}, (Pt){x[deg], y[deg], 0}, &q->t1);
    }
    for (int i = 1; i < n; i++) {
        f64 t = (f64)i / n, u = 1 - t;
        if (deg == 2)
            add_pt(q, u * u * x[0] + 2 * u * t * x[1] + t * t * x[2],
                   u * u * y[0] + 2 * u * t * y[1] + t * t * y[2], true);
        else
            add_pt(
                q,
                u * u * u * x[0] + 3 * u * u * t * x[1] + 3 * u * t * t * x[2] + t * t * t * x[3],
                u * u * u * y[0] + 3 * u * u * t * y[1] + 3 * u * t * t * y[2] + t * t * t * y[3],
                true);
    }
    add_pt(q, x[deg], y[deg], false);
}

/**
 * Stroke the collected polyline, dashed if asked, and empty it.
 * @param s (Stk*)
 * @param d (Dash*)
 * @param q (Poly*)
 * @param closed (bool)
 * @param drawn (bool)
 * @return (void)
 */
static void flush_poly(Stk* s, Dash* d, Poly* q, bool closed, bool drawn) {
    if (q->p.n && drawn && d->budget >= 0) {
        size_t n = q->p.n;
        if (closed && n > 1 && q->p.p[0].x == q->p.p[n - 1].x && q->p.p[0].y == q->p.p[n - 1].y)
            n--;
        if (d->n && n > 1)
            dash_poly(s, d, q->p.p, n, closed);
        else
            stroke_poly(s, q->p.p, n, closed, (Pt){1, 0, 0}, q);
    }
    q->p.n = 0;
    q->t0 = q->t1 = (Pt){0};
}

/**
 * Append the outline of a stroked path to out; dashes outside cull may be left out.
 * @param src (const Path*)
 * @param st (const Stroke*)
 * @param scale (f32)
 * @param cull (const Rect*)
 * @param out (Path*)
 * @return (void)
 */
void stroke_path_culled(const Path* src, const Stroke* st, f32 scale, const Rect* cull, Path* out) {
    if (!(st->width > 0) || !isfinite(st->width))
        return;
    for (size_t i = 0; i < src->pts.n; i++)
        if (!isfinite(src->pts.p[i].x) || !isfinite(src->pts.p[i].y))
            return;
    if (!(scale > 1e-6f) || !isfinite(scale))
        scale = 1;
    f64 tol = 0.02 / scale, hw = st->width / 2.0;
    Stk s     = {.hw    = hw,
                 .miter = st->miter >= 1 ? st->miter : 1,
                 .cap   = st->cap,
                 .join  = st->join,
                 .out   = out};
    s.arc     = tol < hw ? MAX(2 * acos(1 - tol / hw), 0.01) : M_PI / 2;
    Dash d    = {.off = isfinite(st->dash_off) ? st->dash_off : 0, .cull = cull, .budget = 200000};
    size_t nv = out->verbs.n, np = out->pts.n;
    if (st->ndash > 0 && st->ndash < 100000 && st->dash) {
        d.n = st->ndash & 1 ? st->ndash * 2 : st->ndash;
        d.v = xreallocarray(NULL, (size_t)d.n, sizeof *d.v);
        for (int i = 0; i < d.n; i++) {
            f64 v = st->dash[i % st->ndash];
            if (!(v >= 0) || !isfinite(v)) {
                d.sum = -1;
                break;
            }
            d.v[i] = v;
            d.sum += v;
        }
        if (!(d.sum * scale > 0.05))
            d.n = 0;
    }
    Poly q    = {0};
    Point cur = {0, 0}, start = {0, 0};
    bool drawn = false;
    size_t k   = 0;
    for (size_t i = 0; i < src->verbs.n; i++) {
        int v          = src->verbs.p[i];
        const Point* c = src->pts.p + k;
        if (v == PATH_MOVE) {
            flush_poly(&s, &d, &q, false, drawn);
            cur = start = c[0];
            k++;
            drawn = false;
            continue;
        }
        if (!q.p.n)
            add_pt(&q, cur.x, cur.y, false);
        if (v == PATH_CLOSE) {
            flush_poly(&s, &d, &q, true, true);
            cur   = start;
            drawn = false;
            continue;
        }
        drawn = true;
        if (v == PATH_LINE) {
            if (c[0].x != cur.x || c[0].y != cur.y)
                q.t1 = (Pt){0};
            add_pt(&q, c[0].x, c[0].y, false);
            cur = c[0];
            k++;
        } else {
            int deg = v == PATH_QUAD ? 2 : 3;
            add_curve(&q, cur, c, deg, tol);
            cur = c[deg - 1];
            k += (size_t)deg;
        }
    }
    flush_poly(&s, &d, &q, false, drawn);
    vec_free(&q.p);
    free(d.v);
    if (d.budget < 0) {
        Stroke solid = *st;
        solid.ndash  = 0;
        out->verbs.n = nv;
        out->pts.n   = np;
        stroke_path_culled(src, &solid, scale, cull, out);
    }
}

/**
 * Append the outline of a stroked path, to be filled nonzero; scale is device px per unit.
 * @param src (const Path*)
 * @param s (const Stroke*)
 * @param scale (f32)
 * @param out (Path*)
 * @return (void)
 */
void path_stroke(const Path* src, const Stroke* s, f32 scale, Path* out) {
    stroke_path_culled(src, s, scale, NULL, out);
}
