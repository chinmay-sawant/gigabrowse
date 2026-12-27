#include "canvas.h"

/**
 * Remove all segments and note the change.
 * @param p (CPath*)
 * @return (void)
 */
void cpath_reset(CPath* p) {
    p->p.verbs.n = 0;
    p->p.pts.n   = 0;
    p->rev++;
}

/**
 * Recompute start and current point of the last subpath from the segments.
 * @param p (CPath*)
 * @return (void)
 */
void cpath_sync(CPath* p) {
    size_t k = 0;
    p->start = p->cur = (Point){0, 0};
    for (size_t i = 0; i < p->p.verbs.n; i++)
        switch (p->p.verbs.p[i]) {
        case PATH_MOVE:
            p->start = p->cur = p->p.pts.p[k++];
            break;
        case PATH_LINE:
            p->cur = p->p.pts.p[k++];
            break;
        case PATH_QUAD:
            k += 2;
            p->cur = p->p.pts.p[k - 1];
            break;
        case PATH_CUBIC:
            k += 3;
            p->cur = p->p.pts.p[k - 1];
            break;
        default:
            p->cur = p->start;
        }
}

/**
 * Move all points to canvas space, so that later ones may use another transform.
 * @param p (CPath*)
 * @return (void)
 */
static void to_canvas_space(CPath* p) {
    Mat m = cm_f(p->pm);
    for (size_t i = 0; i < p->p.pts.n; i++)
        p->p.pts.p[i] = mat_apply(m, p->p.pts.p[i].x, p->p.pts.p[i].y);
    p->start = mat_apply(m, p->start.x, p->start.y);
    p->cur   = mat_apply(m, p->cur.x, p->cur.y);
    p->pm    = CMAT_ID;
}

/**
 * The path that `this` builds. *via: transform to apply to new points; NULL when they can go in as
 * they are.
 * @param w (WCall*)
 * @param via (const CMat**)
 * @return (CPath*)
 */
static CPath* building(WCall* w, const CMat** via) {
    *via = NULL;
    if (((WebObj*)w->self)->iface == WI_Path2D) {
        CPath* p = &((Path2D*)w->self)->path;
        p->rev++;
        return p;
    }
    CanvasCtx* c = w->self;
    CPath* p     = &c->path;
    p->rev++;
    if (LIKELY(cm_eq(p->pm, c->st.m)))
        return p;
    if (!p->p.verbs.n) {
        p->pm = c->st.m;
        return p;
    }
    if (!cm_eq(p->pm, CMAT_ID))
        to_canvas_space(p);
    if (!cm_eq(c->st.m, CMAT_ID))
        *via = &c->st.m;
    return p;
}

/**
 * Return the point x, y mapped by via, when there is one.
 * @param via (const CMat*)
 * @param x (f64)
 * @param y (f64)
 * @return (Point)
 */
static inline Point put(const CMat* via, f64 x, f64 y) {
    if (via)
        return (Point){(f32)(via->a * x + via->c * y + via->e),
                       (f32)(via->b * x + via->d * y + via->f)};
    return (Point){(f32)x, (f32)y};
}

/**
 * Begin a new subpath at a.
 * @param p (CPath*)
 * @param a (Point)
 * @return (void)
 */
static void move_to(CPath* p, Point a) {
    if (p->p.verbs.n && vec_last(&p->p.verbs) == PATH_MOVE)
        vec_last(&p->p.pts) = a;
    else
        path_move(&p->p, a.x, a.y);
    p->start = p->cur = a;
}

/**
 * Add a line to a; on an empty path only begin a subpath there.
 * @param p (CPath*)
 * @param a (Point)
 * @return (void)
 */
static void line_to(CPath* p, Point a) {
    if (!p->p.verbs.n) {
        move_to(p, a);
        return;
    }
    path_line(&p->p, a.x, a.y);
    p->cur = a;
}

/**
 * Adds what was built in q, in the user space of the call. join: continue the current subpath to
 * its first point.
 * @param p (CPath*)
 * @param via (const CMat*)
 * @param q (const Path*)
 * @param join (bool)
 * @return (void)
 */
static void add(CPath* p, const CMat* via, const Path* q, bool join) {
    size_t v0 = p->p.verbs.n;
    if (!q->verbs.n)
        return;
    path_append(&p->p, q, via ? cm_f(*via) : MAT_ID);
    if (join && v0)
        p->p.verbs.p[v0] = PATH_LINE;
    Point last = vec_last(&p->p.pts);
    if (!join || !v0)
        for (size_t i = q->verbs.n, k = q->pts.n; i-- > 0;) {
            static const u8 n[] = {1, 1, 2, 3, 0};
            k -= n[q->verbs.p[i]];
            if (q->verbs.p[i] == PATH_MOVE) {
                p->start = p->p.pts.p[p->p.pts.n - q->pts.n + k];
                break;
            }
        }
    p->cur = vec_last(&p->p.verbs) == PATH_CLOSE ? p->start : last;
}

#define FINITE(n)                                                                                  \
    if (!finite_n(w->a, n))                                                                        \
    return JS_UNDEFINED
#define TARGET                                                                                     \
    const CMat* via;                                                                               \
    CPath* p = building(w, &via)
#define N(i) (w->a[i].d)

WEB_OP(CanvasPath, closePath) {
    TARGET;
    if (p->p.verbs.n && vec_last(&p->p.verbs) != PATH_MOVE) {
        path_close(&p->p);
        p->cur = p->start;
    }
    return JS_UNDEFINED;
}

WEB_OP(CanvasPath, moveTo) {
    FINITE(2);
    TARGET;
    move_to(p, put(via, N(0), N(1)));
    return JS_UNDEFINED;
}

WEB_OP(CanvasPath, lineTo) {
    FINITE(2);
    TARGET;
    line_to(p, put(via, N(0), N(1)));
    return JS_UNDEFINED;
}

WEB_OP(CanvasPath, quadraticCurveTo) {
    FINITE(4);
    TARGET;
    Point c = put(via, N(0), N(1)), e = put(via, N(2), N(3));
    if (!p->p.verbs.n)
        move_to(p, c);
    path_quad(&p->p, c.x, c.y, e.x, e.y);
    p->cur = e;
    return JS_UNDEFINED;
}

WEB_OP(CanvasPath, bezierCurveTo) {
    FINITE(6);
    TARGET;
    Point c = put(via, N(0), N(1)), d = put(via, N(2), N(3)), e = put(via, N(4), N(5));
    if (!p->p.verbs.n)
        move_to(p, c);
    path_cubic(&p->p, c.x, c.y, d.x, d.y, e.x, e.y);
    p->cur = e;
    return JS_UNDEFINED;
}

/**
 * The current point in the user space of the call.
 * @param p (const CPath*)
 * @param via (const CMat*)
 * @param x (f64*)
 * @param y (f64*)
 * @return (bool)
 */
static bool current(const CPath* p, const CMat* via, f64* x, f64* y) {
    *x = p->cur.x;
    *y = p->cur.y;
    if (!via)
        return true;
    CMat i;
    if (!cm_invert(*via, &i))
        return false;
    f64 u = i.a * *x + i.c * *y + i.e, v = i.b * *x + i.d * *y + i.f;
    *x = u;
    *y = v;
    return true;
}

WEB_OP(CanvasPath, arcTo) {
    FINITE(5);
    f64 x1 = N(0), y1 = N(1), x2 = N(2), y2 = N(3), r = N(4), x0, y0;
    if (r < 0)
        return web_fail(w, "IndexSizeError", "The radius provided (%g) is negative.", r);
    TARGET;
    if (!p->p.verbs.n) {
        move_to(p, put(via, x1, y1));
        return JS_UNDEFINED;
    }
    if (!current(p, via, &x0, &y0))
        return JS_UNDEFINED;
    f64 ax = x0 - x1, ay = y0 - y1, bx = x2 - x1, by = y2 - y1, la = hypot(ax, ay),
        lb = hypot(bx, by), cross = ax * by - ay * bx;
    f64 eps = 1e-9 * MAX(la * lb, 1e-12);
    if (la < 1e-9 || lb < 1e-9 || r == 0 || fabs(cross) <= eps) {
        line_to(p, put(via, x1, y1));
        return JS_UNDEFINED;
    }
    ax /= la;
    ay /= la;
    bx /= lb;
    by /= lb;
    f64 cosv = ax * bx + ay * by, half = acos(CLAMP(cosv, -1, 1)) / 2, d = r / tan(half),
        h  = r / sin(half);
    f64 mx = ax + bx, my = ay + by, ml = hypot(mx, my), cx = x1 + mx / ml * h,
        cy  = y1 + my / ml * h;
    f64 t0x = x1 + ax * d, t0y = y1 + ay * d, t1x = x1 + bx * d, t1y = y1 + by * d;
    line_to(p, put(via, t0x, t0y));
    Path q = {0};
    path_arc(&q, (f32)cx, (f32)cy, (f32)r, (f32)r, 0, (f32)atan2(t0y - cy, t0x - cx),
             (f32)atan2(t1y - cy, t1x - cx), cross > 0);
    add(p, via, &q, true);
    path_free(&q);
    return JS_UNDEFINED;
}

WEB_OP(CanvasPath, rect) {
    FINITE(4);
    TARGET;
    f64 x = N(0), y = N(1), r = x + N(2), b = y + N(3);
    move_to(p, put(via, x, y));
    line_to(p, put(via, r, y));
    line_to(p, put(via, r, b));
    line_to(p, put(via, x, b));
    path_close(&p->p);
    p->cur = p->start;
    return JS_UNDEFINED;
}

/**
 * Read one corner radius, a number or a DOMPointInit; false when it is not finite.
 * @param v (const WVal*)
 * @param x (f64*)
 * @param y (f64*)
 * @return (bool)
 */
static bool radius_of(const WVal* v, f64* x, f64* y) {
    if (v->kind == WT_DICT) {
        *x = v->dict[WD_DOMPointInit_x].d;
        *y = v->dict[WD_DOMPointInit_y].d;
    } else
        *x = *y = v->d;
    return isfinite(*x) && isfinite(*y);
}

WEB_OP(CanvasPath, roundRect) {
    FINITE(4);
    f64 x = N(0), y = N(1), rw = N(2), rh = N(3), r[4][2];
    const WVal *a = &w->a[4], *each = a;
    u32 n = 1;
    if (a->kind == WT_SEQ) {
        each = a->seq.v;
        n    = a->seq.n;
    }
    if (n < 1 || n > 4)
        return web_range_error(w, "%u radii provided. Between one and four radii are necessary.",
                               n);
    for (u32 i = 0; i < n; i++)
        if (!radius_of(&each[i], &r[i][0], &r[i][1]))
            return JS_UNDEFINED;
    for (u32 i = 0; i < n; i++)
        if (r[i][0] < 0 || r[i][1] < 0)
            return web_range_error(w, "Radius value %g is negative.", MIN(r[i][0], r[i][1]));
    static const u8 from[5][4] = {{0}, {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
    f64 q[4][2];
    for (int i = 0; i < 4; i++) {
        q[i][0] = r[from[n][i]][0];
        q[i][1] = r[from[n][i]][1];
    }
    f64 aw = fabs(rw), ah = fabs(rh);
    if (rw < 0)
        for (int i = 0; i < 4; i += 2)
            for (int k = 0; k < 2; k++) {
                f64 t       = q[i][k];
                q[i][k]     = q[i + 1][k];
                q[i + 1][k] = t;
            }
    if (rh < 0)
        for (int i = 0; i < 2; i++)
            for (int k = 0; k < 2; k++) {
                f64 t       = q[i][k];
                q[i][k]     = q[3 - i][k];
                q[3 - i][k] = t;
            }
    f64 sums[4] = {q[0][0] + q[1][0], q[1][1] + q[2][1], q[2][0] + q[3][0], q[0][1] + q[3][1]},
        len[4] = {aw, ah, aw, ah}, f = 1;
    for (int i = 0; i < 4; i++)
        if (sums[i] > len[i])
            f = MIN(f, len[i] / sums[i]);
    f32 rad[8];
    for (int i = 0; i < 4; i++) {
        rad[i * 2]     = (f32)(q[i][0] * f);
        rad[i * 2 + 1] = (f32)(q[i][1] * f);
    }
    TARGET;
    Path s = {0};
    f32 x0 = (f32)MIN(x, x + rw), y0 = (f32)MIN(y, y + rh);
    path_rrect(&s, (Rect){x0, y0, (f32)aw, (f32)ah}, rad);
    if ((rw < 0) != (rh < 0)) {
        Path rev = {0};
        size_t k = s.pts.n - 1;
        path_move(&rev, s.pts.p[k].x, s.pts.p[k].y);
        for (size_t i = s.verbs.n - 1; i-- > 1;) {
            const Point* e = &s.pts.p[k];
            if (s.verbs.p[i] == PATH_CUBIC) {
                path_cubic(&rev, e[-1].x, e[-1].y, e[-2].x, e[-2].y, e[-3].x, e[-3].y);
                k -= 3;
            } else {
                path_line(&rev, e[-1].x, e[-1].y);
                k--;
            }
        }
        path_close(&rev);
        path_free(&s);
        s = rev;
    }
    add(p, via, &s, false);
    path_free(&s);
    move_to(p, put(via, x, y));
    return JS_UNDEFINED;
}

/**
 * Add an ellipse arc from angle a0 to a1; throws IndexSizeError for a negative radius.
 * @param w (WCall*)
 * @param circle (bool)
 * @param x (f64)
 * @param y (f64)
 * @param rx (f64)
 * @param ry (f64)
 * @param rot (f64)
 * @param a0 (f64)
 * @param a1 (f64)
 * @param ccw (bool)
 * @return (JSValue)
 */
static JSValue ellipse(WCall* w, bool circle, f64 x, f64 y, f64 rx, f64 ry, f64 rot, f64 a0, f64 a1,
                       bool ccw) {
    if (rx < 0 || ry < 0)
        return web_fail(w, "IndexSizeError", "The %sradius provided (%g) is negative.",
                        circle   ? ""
                        : rx < 0 ? "major-axis "
                                 : "minor-axis ",
                        rx < 0 ? rx : ry);
    TARGET;
    const f64 tau = 2 * M_PI;
    Path q        = {0};

    f64 s = a1 - a0;
    if (ccw ? -s >= tau : s >= tau)
        s = ccw ? -tau : tau;
    else if (!ccw && s < 0)
        s = tau - fmod(-s, tau);
    else if (ccw && s > 0)
        s = fmod(s, tau) - tau;
    a0 = fmod(a0, tau);
    if (fabs(s) >= tau)
        s *= 1.01;
    path_arc(&q, (f32)x, (f32)y, (f32)rx, (f32)ry, (f32)rot, (f32)a0, (f32)(a0 + s), ccw);
    add(p, via, &q, true);
    path_free(&q);
    return JS_UNDEFINED;
}

WEB_OP(CanvasPath, arc) {
    FINITE(5);
    return ellipse(w, true, N(0), N(1), N(2), N(2), 0, N(3), N(4), w->a[5].b);
}

WEB_OP(CanvasPath, ellipse) {
    FINITE(7);
    return ellipse(w, false, N(0), N(1), N(2), N(3), N(4), N(5), N(6), w->a[7].b);
}

/**
 * Free the path of a collected Path2D.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void path2d_finalize(JSRuntime* rt, void* p) { path_free(&((Path2D*)p)->path.p); }

WEB_CLASS(Path2D, .finalize = path2d_finalize);

WEB_CTOR(Path2D) {
    Path2D* p = web_obj_new_ctor(w, sizeof *p);
    if (!p)
        return JS_EXCEPTION;
    p->path.pm = CMAT_ID;
    if (w->argc && w->a[0].has) {
        if (w->a[0].kind == WT_IFACE)
            path_append(&p->path.p, &((Path2D*)w->a[0].p)->path.p, MAT_ID);
        else if (w->a[0].kind == WT_STR)
            path_svg(&p->path.p, w->a[0].s);
        cpath_sync(&p->path);
    }
    return p->o.self;
}

/**
 * "Create a DOMMatrix from the 2D dictionary": the two spellings of a member must agree.
 * @param w (WCall*)
 * @param v (const WVal*)
 * @param ok (bool*)
 * @return (CMat)
 */
CMat canvas_mat_arg(WCall* w, const WVal* v, bool* ok) {
    static const u8 mem[6][2] = {{WD_DOMMatrix2DInit_a, WD_DOMMatrix2DInit_m11},
                                 {WD_DOMMatrix2DInit_b, WD_DOMMatrix2DInit_m12},
                                 {WD_DOMMatrix2DInit_c, WD_DOMMatrix2DInit_m21},
                                 {WD_DOMMatrix2DInit_d, WD_DOMMatrix2DInit_m22},
                                 {WD_DOMMatrix2DInit_e, WD_DOMMatrix2DInit_m41},
                                 {WD_DOMMatrix2DInit_f, WD_DOMMatrix2DInit_m42}};
    f64 m[6]                  = {1, 0, 0, 1, 0, 0};
    *ok                       = true;
    for (int i = 0; i < 6; i++) {
        const WVal *a = &v->dict[mem[i][0]], *b = &v->dict[mem[i][1]];
        if (a->has && b->has && a->d != b->d && !(isnan(a->d) && isnan(b->d))) {
            *ok = false;
            web_type_error(w, "Property mismatch on matrix initialization.");
            break;
        }
        if (a->has)
            m[i] = a->d;
        else if (b->has)
            m[i] = b->d;
    }
    return (CMat){m[0], m[1], m[2], m[3], m[4], m[5]};
}

WEB_OP(Path2D, addPath) {
    Path2D *p = w->self, *q = w->a[0].p;
    bool ok;
    CMat m = canvas_mat_arg(w, &w->a[1], &ok);
    if (!ok)
        return JS_EXCEPTION;
    if (!cm_finite(m) || !q->path.p.verbs.n)
        return JS_UNDEFINED;
    path_append(&p->path.p, &q->path.p, cm_f(m));
    p->path.rev++;
    cpath_sync(&p->path);
    return JS_UNDEFINED;
}
