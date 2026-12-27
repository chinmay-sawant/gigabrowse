#include "engine.h"
#include "num.h"
#include <math.h>

/**
 * Evaluate one coordinate of a cubic Bezier curve from 0 to 1 with controls `a` and `b`.
 * @param a (f64)
 * @param b (f64)
 * @param t (f64)
 * @return (f64)
 */
static f64 bez(f64 a, f64 b, f64 t) {
    return ((1 - 3 * b + 3 * a) * t + (3 * b - 6 * a)) * t * t + 3 * a * t;
}

/**
 * Evaluate the derivative of bez() at `t`.
 * @param a (f64)
 * @param b (f64)
 * @param t (f64)
 * @return (f64)
 */
static f64 dbez(f64 a, f64 b, f64 t) {
    return 3 * (1 - 3 * b + 3 * a) * t * t + 2 * (3 * b - 6 * a) * t + 3 * a;
}

/**
 * Apply an easing function to progress `p`; `before` is the step functions' before flag.
 * @param f (const Timing*)
 * @param p (f64)
 * @param before (bool)
 * @return (f64)
 */
f64 timing_at(const Timing* f, f64 p, bool before) {
    if (f->kind == 0) {
        f64 x1 = f->v[0], y1 = f->v[1], x2 = f->v[2], y2 = f->v[3];
        if (x1 == y1 && x2 == y2)
            return p;
        if (p <= 0)
            return x1 > 0 ? p * y1 / x1 : y1 == 0 && x2 > 0 ? p * y2 / x2 : 0;
        if (p >= 1)
            return x2 < 1              ? 1 + (p - 1) * (y2 - 1) / (x2 - 1)
                   : y2 == 1 && x1 < 1 ? 1 + (p - 1) * (y1 - 1) / (x1 - 1)
                                       : 1;
        f64 lo = 0, hi = 1, t = p;
        for (int i = 0; i < 60; i++) {
            f64 e = bez(x1, x2, t) - p, d = dbez(x1, x2, t);
            if (fabs(e) < 1e-9)
                break;
            if (e > 0)
                hi = t;
            else
                lo = t;
            f64 n = d != 0 ? t - e / d : -1;
            t     = n > lo && n < hi ? n : (lo + hi) / 2;
        }
        return bez(y1, y2, t);
    }
    if (f->kind == 1) {
        int n = f->steps;
        f64 x = p * n, s = floor(x);
        if (f->jump == 0 || f->jump == 3)
            s++;
        if (before && x == floor(x))
            s--;
        if (p >= 0 && s < 0)
            s = 0;
        int jumps = f->jump == 2 ? n - 1 : f->jump == 3 ? n + 1 : n;
        if (p <= 1 && s > jumps)
            s = jumps;
        return s / MAX(jumps, 1);
    }
    if (f->npts < 1)
        return p;
    if (f->npts == 1)
        return f->pts[0].y;
    int i = f->npts - 2;
    while (i > 0 && f->pts[i].x > p)
        i--;
    f64 x0 = f->pts[i].x, x1 = f->pts[i + 1].x, y0 = f->pts[i].y, y1 = f->pts[i + 1].y;
    if (p >= x1 && i + 2 == f->npts && x0 == x1)
        return y1;
    return x0 == x1 ? (p < x0 ? y0 : y1) : y0 + (y1 - y0) * (p - x0) / (x1 - x0);
}

/**
 * Copy an easing function with its points into arena `a`.
 * @param t (const Timing*)
 * @param a (Arena*)
 * @return (Timing)
 */
Timing timing_copy(const Timing* t, Arena* a) {
    Timing r = *t;
    if (t->npts) {
        r.pts = arena_alloc(a, sizeof *r.pts * (size_t)t->npts);
        memcpy(r.pts, t->pts, sizeof *r.pts * (size_t)t->npts);
    }
    return r;
}

enum { R_ANY, R_NONNEG, R_01, R_INT, R_INT0, R_INT1, R_WEIGHT };

/**
 * Return the range R_* that interpolated numbers of a property are clamped to.
 * @param prop (int)
 * @return (u8)
 */
static u8 range_of(int prop) {
    static u8 r[PROP_LONGHANDS], done;
    if (!done) {
        done = 1;
        for (int i = 0; i < PROP_FIRST_LOGICAL; i++) {
            const char* g = css_props[i].grammar;
            if (i == PROP_font_weight)
                r[i] = R_WEIGHT;
            else if (strstr(g, "<alpha>"))
                r[i] = i == PROP_scale ? R_ANY : R_01;
            else if (strstr(g, "<int1>"))
                r[i] = R_INT1;
            else if (strstr(g, "<int0>"))
                r[i] = R_INT0;
            else if (strstr(g, "<int>"))
                r[i] = R_INT;
            else if (strstr(g, "<lp>") || strstr(g, "<length>") || strstr(g, "<num>") ||
                     strstr(g, "<position>") || strstr(g, "<basic-shape>") ||
                     strstr(g, "<angle>") || strstr(g, "<svg-lp>"))
                r[i] = R_ANY;
            else if (strstr(g, "+>") || strstr(g, "size>") || strstr(g, "<line-width>") ||
                     strstr(g, "<grid-template>"))
                r[i] = R_NONNEG;
        }
    }
    return prop >= 0 && prop < PROP_LONGHANDS ? r[prop] : R_ANY;
}

/**
 * Clamp or round an interpolated number to the range R_*; NaN becomes 0.
 * @param v (f64)
 * @param r (u8)
 * @return (f64)
 */
static f64 ranged(f64 v, u8 r) {
    if (isnan(v))
        return 0;
    v = CLAMP(v, -3e38, 3e38);
    switch (r) {
    case R_NONNEG:
        return MAX(v, 0);
    case R_01:
        return CLAMP(v, 0, 1);
    case R_INT:
        return floor(v + 0.5 + 1e-7);
    case R_INT0:
        return MAX(floor(v + 0.5 + 1e-7), 0);
    case R_INT1:
        return MAX(floor(v + 0.5 + 1e-7), 1);
    case R_WEIGHT:
        return CLAMP(v, 1, 1000);
    default:
        return v;
    }
}

typedef struct Mix {
    MixOp op;
    f64 p, wa, wb;
    u8 range;
    Arena* a;
    int depth;
} Mix;

/**
 * Make a number, percentage or dimension node.
 * @param a (Arena*)
 * @param v (f64)
 * @param unit (u8)
 * @return (const CalcNode*)
 */
static const CalcNode* leaf(Arena* a, f64 v, u8 unit) {
    CalcNode* n = arena_new(a, CalcNode);
    *n          = (CalcNode){.op = CO_LEAF, .unit = unit, .v = v};
    return n;
}

/**
 * Make a calculation node with two operands.
 * @param a (Arena*)
 * @param op (u8)
 * @param x (const CalcNode*)
 * @param y (const CalcNode*)
 * @return (const CalcNode*)
 */
static const CalcNode* node(Arena* a, u8 op, const CalcNode* x, const CalcNode* y) {
    CalcNode* n = arena_new(a, CalcNode);
    *n          = (CalcNode){.op = op, .n = 2, .k = arena_array(a, const CalcNode*, 2)};
    n->k[0]     = x;
    n->k[1]     = y;
    return n;
}

/**
 * Multiply a calculation by a number, distributing over sums.
 * @param a (Arena*)
 * @param c (const CalcNode*)
 * @param w (f64)
 * @return (const CalcNode*)
 */
static const CalcNode* times(Arena* a, const CalcNode* c, f64 w) {
    if (c->op == CO_LEAF)
        return leaf(a, c->v * w, c->unit);
    if (c->op != CO_SUM)
        return node(a, CO_PRODUCT, c, leaf(a, w, U_NUM));
    CalcNode* n = arena_new(a, CalcNode);
    *n          = *c;
    n->k        = arena_array(a, const CalcNode*, c->n);
    for (int i = 0; i < c->n; i++)
        n->k[i] = times(a, c->k[i], w);
    return n;
}

/**
 * Combine two calculations by the weights of the mix and simplify.
 * @param m (const Mix*)
 * @param x (const CalcNode*)
 * @param y (const CalcNode*)
 * @return (const CalcNode*)
 */
static const CalcNode* blend_nodes(const Mix* m, const CalcNode* x, const CalcNode* y) {
    return calc_simplify(node(m->a, CO_SUM, times(m->a, x, m->wa), times(m->a, y, m->wb)), NULL,
                         m->a);
}

/**
 * Report whether a length is a number of px, a percentage or a calculation.
 * @param l (Len)
 * @return (bool)
 */
static bool plain_len(Len l) { return l.kind == LEN_PX || l.kind == LEN_PCT || l.kind == LEN_CALC; }

/**
 * Return a length as a calculation node.
 * @param a (Arena*)
 * @param l (Len)
 * @return (const CalcNode*)
 */
static const CalcNode* len_node(Arena* a, Len l) {
    if (l.calc)
        return l.calc;
    if (l.kind == LEN_PX)
        return leaf(a, (f64)l.v, U_px);
    if (l.kind == LEN_PCT)
        return leaf(a, (f64)l.pct, U_PCT);
    return node(a, CO_SUM, leaf(a, (f64)l.pct, U_PCT), leaf(a, (f64)l.v, U_px));
}

/**
 * Interpolate two lengths; keywords must be equal. False when there is no in-between.
 * @param m (const Mix*)
 * @param x (Len)
 * @param y (Len)
 * @param o (Len*)
 * @return (bool)
 */
static bool mix_len(const Mix* m, Len x, Len y, Len* o) {
    if (!plain_len(x) || !plain_len(y)) {
        *o = x;
        return x.kind == y.kind && x.v == y.v && x.pct == y.pct;
    }
    if (x.calc || y.calc) {
        *o = (Len){.kind = LEN_CALC, .calc = blend_nodes(m, len_node(m->a, x), len_node(m->a, y))};
        return true;
    }
    f64 v = (x.kind == LEN_PCT ? 0 : (f64)x.v) * m->wa + (y.kind == LEN_PCT ? 0 : (f64)y.v) * m->wb;
    f64 pct =
        (x.kind == LEN_PX ? 0 : (f64)x.pct) * m->wa + (y.kind == LEN_PX ? 0 : (f64)y.pct) * m->wb;
    u8 kind = x.kind == y.kind ? x.kind : LEN_CALC;
    if (kind == LEN_CALC && fabs(v) < 1e-9)
        kind = LEN_PCT;
    *o = (Len){
        .kind = kind, .v = kind == LEN_PCT ? 0 : (f32)v, .pct = kind == LEN_PX ? 0 : (f32)pct};
    return true;
}

/**
 * Return the keyword a sized length uses as its calc-size() basis, or 0.
 * @param l (Len)
 * @return (u16)
 */
static u16 len_kw(Len l) {
    switch (l.kind) {
    case LEN_AUTO:
        return KW_auto;
    case LEN_PX:
        return KW_any;
    case LEN_MIN_CONTENT:
        return KW_min_content;
    case LEN_MAX_CONTENT:
        return KW_max_content;
    case LEN_FIT_CONTENT:
        return l.pct == -1 ? KW_fit_content : 0;
    case LEN_STRETCH:
        return l.pct == -1 ? KW_stretch : 0;
    case LEN_CONTENT:
        return KW_content;
    default:
        return 0;
    }
}

/**
 * Make a calc-size() value from a basis and a calculation.
 * @param a (Arena*)
 * @param kw (u16)
 * @param n (const CalcNode*)
 * @return (const Val*)
 */
static const Val* sized_val(Arena* a, u16 kw, const CalcNode* n) {
    Val *c = arena_new(a, Val), *z = arena_new(a, Val);
    *c = (Val){.t = VT_CALC, .unit = CAT_LEN, .kw = CR_NONNEG, .calc = n};
    *z = (Val){.t = VT_CALC, .unit = CAT_LEN, .kw = CR_NONNEG, .calc = calc_size_node(a)};
    const Val* k[2] = {kw == KW_size ? c : val_new_kw(a, kw), kw == KW_size ? z : c};
    return val_new_list(a, VT_FN, KW_calc_size, k, 2);
}

/**
 * Convert a computed length to a value; NULL when it is a keyword.
 * @param a (Arena*)
 * @param l (Len)
 * @return (const Val*)
 */
const Val* val_of_len(Arena* a, Len l) {
    if (len_sized(l))
        return sized_val(a, len_kw(l), calc_copy(l.calc, a));
    if (l.kind == LEN_PX)
        return val_new_dim(a, (f64)l.v, U_px);
    if (l.kind == LEN_PCT) {
        Val* v  = val_new_num(a, (f64)l.pct);
        v->t    = VT_PCT;
        v->unit = 0;
        return v;
    }
    if (l.kind != LEN_CALC)
        return NULL;
    if (l.calc && l.pct == 1)
        return sized_val(a, KW_size, calc_copy(l.calc, a));
    Val* v = arena_new(a, Val);
    *v     = (Val){.t = VT_CALC, .unit = CAT_LEN, .calc = calc_copy(len_node(a, l), a)};
    return v;
}

/**
 * A transform list (also translate, rotate and scale: lists of at most one) travels as VT_NATIVE.
 * @param a (Arena*)
 * @param t (const Transform*)
 * @param n (int)
 * @return (Val*)
 */
Val* val_native(Arena* a, const Transform* t, int n) {
    Val* v = arena_new(a, Val);
    *v     = (Val){.t = VT_NATIVE, .n = (u32)n, .p = t};
    return v;
}

/**
 * Report whether a transform kind is a rotation.
 * @param k (int)
 * @return (bool)
 */
static bool is_rot(int k) { return k == TF_ROTATE || k == TF_ROTATE3D; }

/**
 * Report whether a transform kind is a matrix.
 * @param k (int)
 * @return (bool)
 */
static bool is_mat(int k) { return k == TF_MATRIX || k == TF_MATRIX3D; }

/**
 * Report whether two transform functions have a common primitive to interpolate in.
 * @param a (const Transform*)
 * @param b (const Transform*)
 * @return (bool)
 */
static bool same_kind(const Transform* a, const Transform* b) {
    return a->kind == b->kind || (is_rot(a->kind) && is_rot(b->kind)) ||
           (is_mat(a->kind) && is_mat(b->kind));
}

/**
 * Return the transform function of the same kind that changes nothing.
 * @param t (const Transform*)
 * @return (Transform)
 */
static Transform identity_of(const Transform* t) {
    Transform r = {.kind = t->kind, .lx = {.kind = LEN_PX}, .ly = {.kind = LEN_PX}};
    if (t->kind == TF_SCALE)
        r.v[0] = r.v[1] = r.v[2] = 1;
    if (t->kind == TF_ROTATE3D)
        memcpy(r.v, t->v, sizeof(f32) * 3);
    if (t->kind == TF_MATRIX)
        r.v[0] = r.v[3] = 1;
    if (t->kind == TF_MATRIX3D)
        r.v[0] = r.v[5] = r.v[10] = r.v[15] = 1;
    return r;
}

typedef struct Quat {
    f64 x, y, z, w;
} Quat;

/**
 * Convert a rotation to a unit quaternion.
 * @param t (const Transform*)
 * @return (Quat)
 */
static Quat quat_of(const Transform* t) {
    f64 ax = 0, ay = 0, az = 1, deg = (f64)t->v[0];
    if (t->kind == TF_ROTATE3D) {
        ax  = (f64)t->v[0];
        ay  = (f64)t->v[1];
        az  = (f64)t->v[2];
        deg = (f64)t->v[3];
    }
    f64 l = sqrt(ax * ax + ay * ay + az * az), h = deg * M_PI / 360, s = l > 0 ? sin(h) / l : 0;
    return (Quat){ax * s, ay * s, az * s, l > 0 ? cos(h) : 1};
}

/**
 * Multiply two quaternions: rotation `b`, then `a`.
 * @param a (Quat)
 * @param b (Quat)
 * @return (Quat)
 */
static Quat quat_mul(Quat a, Quat b) {
    return (Quat){a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                  a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                  a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                  a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

/**
 * Interpolate two unit quaternions along the shorter arc.
 * @param a (Quat)
 * @param b (Quat)
 * @param p (f64)
 * @return (Quat)
 */
static Quat slerp(Quat a, Quat b, f64 p) {
    f64 d = CLAMP(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w, -1, 1), wa = 1 - p, wb = p;
    if (d < 0) {
        d = -d;
        b = (Quat){-b.x, -b.y, -b.z, -b.w};
    }
    if (d < 1 - 1e-9) {
        f64 th = acos(d), s = sin(th);
        wa = sin((1 - p) * th) / s;
        wb = sin(p * th) / s;
    }
    return (Quat){a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb,
                  a.w * wa + b.w * wb};
}

/**
 * Convert a unit quaternion to a rotate3d() transform.
 * @param q (Quat)
 * @return (Transform)
 */
static Transform rotation(Quat q) {
    f64 l       = sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
    Transform t = {.kind = TF_ROTATE3D, .v = {0, 0, 1, 0}};
    if (l > 1e-12) {
        t.v[0] = (f32)(q.x / l);
        t.v[1] = (f32)(q.y / l);
        t.v[2] = (f32)(q.z / l);
        t.v[3] = (f32)(2 * atan2(l, q.w) * 180 / M_PI);
    }
    return t;
}

/**
 * Return the unit axis and angle of a rotation; a zero axis gives no rotation about z.
 * @param t (const Transform*)
 * @param ax (f64[3])
 * @param deg (f64*)
 * @return (void)
 */
static void axis_of(const Transform* t, f64 ax[3], f64* deg) {
    ax[0] = ax[1] = 0;
    ax[2]         = 1;
    *deg          = (f64)t->v[0];
    if (t->kind != TF_ROTATE3D)
        return;
    f64 l = sqrt((f64)t->v[0] * (f64)t->v[0] + (f64)t->v[1] * (f64)t->v[1] +
                 (f64)t->v[2] * (f64)t->v[2]);
    *deg  = l > 0 ? (f64)t->v[3] : 0;
    for (int i = 0; i < 3; i++)
        ax[i] = l > 0 ? (f64)t->v[i] / l : i == 2;
}

/**
 * Interpolate two rotations: by angle about a common axis, else as quaternions.
 * @param m (const Mix*)
 * @param a (const Transform*)
 * @param b (const Transform*)
 * @return (Transform)
 */
static Transform mix_rot(const Mix* m, const Transform* a, const Transform* b) {
    f64 x[3], y[3], da, db;
    axis_of(a, x, &da);
    axis_of(b, y, &db);
    if (da == 0)
        memcpy(x, y, sizeof x);
    if (db == 0)
        memcpy(y, x, sizeof y);
    if (fabs(x[0] - y[0]) + fabs(x[1] - y[1]) + fabs(x[2] - y[2]) < 1e-6) {
        f32 deg = (f32)(da * m->wa + db * m->wb);
        if (a->kind == TF_ROTATE && b->kind == TF_ROTATE)
            return (Transform){.kind = TF_ROTATE, .v = {deg}};
        return (Transform){.kind = TF_ROTATE3D, .v = {(f32)x[0], (f32)x[1], (f32)x[2], deg}};
    }
    return rotation(m->op == MIX_LERP ? slerp(quat_of(a), quat_of(b), m->p)
                                      : quat_mul(quat_of(a), quat_of(b)));
}

typedef struct Dec2 {
    f64 tx, ty, sx, sy, k, ang;
} Dec2;

/**
 * Decompose a 2D matrix as css-transforms-1 does; false when it is singular.
 * @param m (const f64[6])
 * @param d (Dec2*)
 * @return (bool)
 */
static bool dec2(const f64 m[6], Dec2* d) {
    f64 x0 = m[0], y0 = m[1], x1 = m[2], y1 = m[3], det = x0 * y1 - y0 * x1;
    if (!(fabs(det) > 1e-14))
        return false;
    *d = (Dec2){.tx = m[4], .ty = m[5], .sx = hypot(x0, y0)};
    x0 /= d->sx;
    y0 /= d->sx;
    d->k = x0 * x1 + y0 * y1;
    x1 -= d->k * x0;
    y1 -= d->k * y0;
    d->sy = hypot(x1, y1);
    x1 /= d->sy;
    y1 /= d->sy;
    d->k /= d->sy;
    if (det < 0) {
        d->k = -d->k;
        if (x0 < y1) {
            d->sx = -d->sx;
            x0    = -x0;
            y0    = -y0;
        } else
            d->sy = -d->sy;
    }
    d->ang = atan2(y0, x0) * 180 / M_PI;
    return true;
}

/**
 * Interpolate two 2D matrices through their parts; false when one is singular.
 * @param m (const Mix*)
 * @param a (const f64[6])
 * @param b (const f64[6])
 * @param o (Transform*)
 * @return (bool)
 */
static bool mix2(const Mix* m, const f64 a[6], const f64 b[6], Transform* o) {
    Dec2 x, y;
    if (!dec2(a, &x) || !dec2(b, &y))
        return false;
    if ((x.sx < 0 && y.sy < 0) || (x.sy < 0 && y.sx < 0)) {
        x.sx = -x.sx;
        x.sy = -x.sy;
        x.ang += x.ang < 0 ? 180 : -180;
    }
    if (m->op == MIX_LERP && fabs(x.ang - y.ang) > 180) {
        if (x.ang > y.ang)
            x.ang -= 360;
        else
            y.ang -= 360;
    }
#define W(f) (x.f * m->wa + y.f * m->wb)
    f64 one = m->op == MIX_LERP ? 0 : 1, r = W(ang) * M_PI / 180, c = cos(r), s = sin(r),
        sx = W(sx) - one, sy = W(sy) - one, k = W(k);
    *o = (Transform){.kind = TF_MATRIX,
                     .v    = {(f32)(c * sx), (f32)(s * sx), (f32)((c * k - s) * sy),
                              (f32)((s * k + c) * sy), (f32)W(tx), (f32)W(ty)}};
#undef W
    return true;
}

typedef struct Dec3 {
    f64 t[3], s[3], k[3], p[4];
    Quat q;
} Dec3;

/**
 * Return the dot product of two 3D vectors.
 * @param a (const f64*)
 * @param b (const f64*)
 * @return (f64)
 */
static f64 dot3(const f64* a, const f64* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

/**
 * Return the determinant of a 3x3 matrix given by rows.
 * @param a (f64)
 * @param b (f64)
 * @param c (f64)
 * @param d (f64)
 * @param e (f64)
 * @param f (f64)
 * @param g (f64)
 * @param h (f64)
 * @param i (f64)
 * @return (f64)
 */
static f64 det3(f64 a, f64 b, f64 c, f64 d, f64 e, f64 f, f64 g, f64 h, f64 i) {
    return a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
}

/**
 * Invert a 4x4 matrix; false when it is singular.
 * @param m (const f64[16])
 * @param o (f64[16])
 * @return (bool)
 */
static bool invert4(const f64 m[16], f64 o[16]) {
    f64 cof[16], det = 0;
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) {
            f64 s[9];
            int n = 0;
            for (int i = 0; i < 4; i++)
                for (int j = 0; j < 4; j++)
                    if (i != r && j != c)
                        s[n++] = m[i * 4 + j];
            cof[r * 4 + c] =
                ((r + c) & 1 ? -1 : 1) * det3(s[0], s[1], s[2], s[3], s[4], s[5], s[6], s[7], s[8]);
        }
    for (int c = 0; c < 4; c++)
        det += m[c] * cof[c];
    if (!(fabs(det) > 1e-14) || !isfinite(det))
        return false;
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            o[r * 4 + c] = cof[c * 4 + r] / det;
    return true;
}

/**
 * 3D: css-transforms-2 "decomposing a 3D matrix". Element i*4+j is row j of column i.
 * @param in (const f64[16])
 * @param d (Dec3*)
 * @return (bool)
 */
static bool dec3(const f64 in[16], Dec3* d) {
    f64 m[16], per[16], inv[16];
    if (!(fabs(in[15]) > 1e-14))
        return false;
    for (int i = 0; i < 16; i++)
        m[i] = in[i] / in[15];
    memcpy(per, m, sizeof per);
    per[3] = per[7] = per[11] = 0;
    per[15]                   = 1;
    if (!invert4(per, inv))
        return false;
    d->p[0] = d->p[1] = d->p[2] = 0;
    d->p[3]                     = 1;
    if (m[3] != 0 || m[7] != 0 || m[11] != 0) {
        f64 rhs[4] = {m[3], m[7], m[11], m[15]};
        for (int i = 0; i < 4; i++)
            d->p[i] = inv[i * 4] * rhs[0] + inv[i * 4 + 1] * rhs[1] + inv[i * 4 + 2] * rhs[2] +
                      inv[i * 4 + 3] * rhs[3];
    }
    f64 r[3][3];
    for (int i = 0; i < 3; i++) {
        d->t[i] = m[12 + i];
        for (int j = 0; j < 3; j++)
            r[i][j] = m[i * 4 + j];
    }
    d->s[0] = sqrt(dot3(r[0], r[0]));
    for (int j = 0; j < 3; j++)
        r[0][j] /= d->s[0];
    d->k[0] = dot3(r[0], r[1]);
    for (int j = 0; j < 3; j++)
        r[1][j] -= d->k[0] * r[0][j];
    d->s[1] = sqrt(dot3(r[1], r[1]));
    for (int j = 0; j < 3; j++)
        r[1][j] /= d->s[1];
    d->k[0] /= d->s[1];
    d->k[1] = dot3(r[0], r[2]);
    for (int j = 0; j < 3; j++)
        r[2][j] -= d->k[1] * r[0][j];
    d->k[2] = dot3(r[1], r[2]);
    for (int j = 0; j < 3; j++)
        r[2][j] -= d->k[2] * r[1][j];
    d->s[2] = sqrt(dot3(r[2], r[2]));
    for (int j = 0; j < 3; j++)
        r[2][j] /= d->s[2];
    d->k[1] /= d->s[2];
    d->k[2] /= d->s[2];
    if (det3(r[0][0], r[0][1], r[0][2], r[1][0], r[1][1], r[1][2], r[2][0], r[2][1], r[2][2]) < 0)
        for (int i = 0; i < 3; i++) {
            d->s[i] = -d->s[i];
            for (int j = 0; j < 3; j++)
                r[i][j] = -r[i][j];
        }
    f64 tr = r[0][0] + r[1][1] + r[2][2];
    if (tr > 0) {
        f64 s = 2 * sqrt(tr + 1);
        d->q  = (Quat){(r[1][2] - r[2][1]) / s, (r[2][0] - r[0][2]) / s, (r[0][1] - r[1][0]) / s,
                       s / 4};
    } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        f64 s = 2 * sqrt(1 + r[0][0] - r[1][1] - r[2][2]);
        d->q  = (Quat){s / 4, (r[0][1] + r[1][0]) / s, (r[0][2] + r[2][0]) / s,
                       (r[1][2] - r[2][1]) / s};
    } else if (r[1][1] > r[2][2]) {
        f64 s = 2 * sqrt(1 + r[1][1] - r[0][0] - r[2][2]);
        d->q  = (Quat){(r[0][1] + r[1][0]) / s, s / 4, (r[1][2] + r[2][1]) / s,
                       (r[2][0] - r[0][2]) / s};
    } else {
        f64 s = 2 * sqrt(1 + r[2][2] - r[0][0] - r[1][1]);
        d->q  = (Quat){(r[0][2] + r[2][0]) / s, (r[1][2] + r[2][1]) / s, s / 4,
                       (r[0][1] - r[1][0]) / s};
    }
    return isfinite(d->q.x + d->q.y + d->q.z + d->q.w);
}

/**
 * Multiply a column-major 4x4 matrix by `k` from the right, in place.
 * @param m (f64[16])
 * @param k (const f64[16])
 * @return (void)
 */
static void post(f64 m[16], const f64 k[16]) {
    f64 r[16];
    for (int c = 0; c < 4; c++)
        for (int i = 0; i < 4; i++)
            r[c * 4 + i] = m[i] * k[c * 4] + m[4 + i] * k[c * 4 + 1] + m[8 + i] * k[c * 4 + 2] +
                           m[12 + i] * k[c * 4 + 3];
    memcpy(m, r, sizeof r);
}

static const f64 unit4[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

/**
 * Interpolate two 3D matrices through their parts (css-transforms-2); false when singular.
 * @param w (const Mix*)
 * @param a (const f64[16])
 * @param b (const f64[16])
 * @param o (Transform*)
 * @return (bool)
 */
static bool mix3(const Mix* w, const f64 a[16], const f64 b[16], Transform* o) {
    Dec3 x, y, r;
    if (!dec3(a, &x) || !dec3(b, &y))
        return false;
    for (int i = 0; i < 3; i++) {
        r.t[i] = x.t[i] * w->wa + y.t[i] * w->wb;
        r.s[i] = x.s[i] * w->wa + y.s[i] * w->wb - (w->op == MIX_LERP ? 0 : 1);
        r.k[i] = x.k[i] * w->wa + y.k[i] * w->wb;
    }
    for (int i = 0; i < 4; i++)
        r.p[i] = x.p[i] * w->wa + y.p[i] * w->wb - (w->op == MIX_LERP || i < 3 ? 0 : 1);
    r.q = w->op == MIX_LERP ? slerp(x.q, y.q, w->p) : quat_mul(x.q, y.q);
    f64 m[16], k[16];
    memcpy(m, unit4, sizeof m);
    m[3]  = r.p[0];
    m[7]  = r.p[1];
    m[11] = r.p[2];
    m[15] = r.p[3];
    memcpy(k, unit4, sizeof k);
    memcpy(k + 12, r.t, sizeof r.t);
    post(m, k);
    Transform rot = rotation(r.q);
    f64 q[16];
    transform_matrix(&rot, 1, 0, 0, q);
    post(m, q);
    for (int i = 2; i >= 0; i--)
        if (r.k[i] != 0) {
            memcpy(k, unit4, sizeof k);
            k[i == 2 ? 9 : i == 1 ? 8 : 4] = r.k[i];
            post(m, k);
        }
    memcpy(k, unit4, sizeof k);
    k[0]  = r.s[0];
    k[5]  = r.s[1];
    k[10] = r.s[2];
    post(m, k);
    *o = (Transform){.kind = TF_MATRIX3D};
    for (int i = 0; i < 16; i++)
        o->v[i] = (f32)m[i];
    return true;
}

/**
 * Report whether a 4x4 matrix is a 2D transform.
 * @param m (const f64[16])
 * @return (bool)
 */
static bool is_flat(const f64 m[16]) {
    static const u8 z[] = {2, 3, 6, 7, 8, 9, 11, 14};
    for (size_t i = 0; i < sizeof z; i++)
        if (m[z[i]] != 0)
            return false;
    return m[10] == 1 && m[15] == 1;
}

/**
 * Interpolate two matrices in 2D if both are flat, else in 3D; false when singular.
 * @param m (const Mix*)
 * @param a (const f64[16])
 * @param b (const f64[16])
 * @param o (Transform*)
 * @return (bool)
 */
static bool mix_mats(const Mix* m, const f64 a[16], const f64 b[16], Transform* o) {
    if (!is_flat(a) || !is_flat(b))
        return mix3(m, a, b, o);
    f64 x[6] = {a[0], a[1], a[4], a[5], a[12], a[13]},
        y[6] = {b[0], b[1], b[4], b[5], b[12], b[13]};
    return mix2(m, x, y, o);
}

/**
 * Interpolate two transform functions of the same kind; false when there is no in-between.
 * @param m (const Mix*)
 * @param a (const Transform*)
 * @param b (const Transform*)
 * @param o (Transform*)
 * @return (bool)
 */
static bool mix_fn(const Mix* m, const Transform* a, const Transform* b, Transform* o) {
    *o = (Transform){.kind = a->kind, .lx = {.kind = LEN_PX}, .ly = {.kind = LEN_PX}};
    if (is_rot(a->kind)) {
        Transform r = mix_rot(m, a, b);
        o->kind     = r.kind;
        memcpy(o->v, r.v, sizeof o->v);
        return true;
    }
    if (is_mat(a->kind)) {
        f64 x[16], y[16];
        transform_matrix(a, 1, 0, 0, x);
        transform_matrix(b, 1, 0, 0, y);
        return mix_mats(m, x, y, o);
    }
    switch (a->kind) {
    case TF_TRANSLATE:
        o->v[0] = (f32)((f64)a->v[0] * m->wa + (f64)b->v[0] * m->wb);
        return mix_len(m, a->lx, b->lx, &o->lx) && mix_len(m, a->ly, b->ly, &o->ly);
    case TF_SCALE:
        for (int i = 0; i < 3; i++)
            o->v[i] =
                (f32)((f64)a->v[i] * m->wa + (f64)b->v[i] * m->wb - (m->op == MIX_ACCUM ? 1 : 0));
        return true;
    case TF_SKEW:
        for (int i = 0; i < 2; i++)
            o->v[i] = (f32)((f64)a->v[i] * m->wa + (f64)b->v[i] * m->wb);
        return true;
    default: {
        f64 d = (a->v[0] > 0 ? m->wa / (f64)a->v[0] : 0) + (b->v[0] > 0 ? m->wb / (f64)b->v[0] : 0);
        o->v[0] = d > 1e-12 ? (f32)(1 / d) : 0;
        return true;
    }
    }
}

/**
 * Report whether a transform list has a translation that depends on the box size.
 * @param t (const Transform*)
 * @param n (int)
 * @return (bool)
 */
static bool has_pct(const Transform* t, int n) {
    for (int i = 0; i < n; i++)
        if (t[i].kind == TF_TRANSLATE && (len_has_pct(t[i].lx) || len_has_pct(t[i].ly)))
            return true;
    return false;
}

/**
 * Split a list of flat transforms into a translation, whose percentages stay, and a matrix.
 * @param t (const Transform*)
 * @param n (int)
 * @param move (Transform*)
 * @param rest (f64[16])
 * @return (bool) false when no translation says it, as after a rotation
 */
static bool split_move(const Transform* t, int n, Transform* move, f64 rest[16]) {
    static const u8 deep[] = {2, 3, 6, 7, 8, 9, 11, 14};
    const f32 side         = 1000;
    f64 wide[16], tall[16];
    for (int i = 0; i < n; i++)
        if (t[i].lx.calc || t[i].ly.calc)
            return false;
    transform_matrix(t, n, 0, 0, rest);
    transform_matrix(t, n, side, 0, wide);
    transform_matrix(t, n, 0, side, tall);
    for (size_t i = 0; i < ARRAY_LEN(deep); i++)
        if (rest[deep[i]] != 0)
            return false;
    if (rest[10] != 1 || fabs(wide[13] - rest[13]) > 1e-3 || fabs(tall[12] - rest[12]) > 1e-3)
        return false;
    *move    = (Transform){.kind = TF_TRANSLATE,
                           .lx   = {.kind = LEN_CALC,
                                    .v    = (f32)rest[12],
                                    .pct  = (f32)((wide[12] - rest[12]) * 100 / (f64)side)},
                           .ly   = {.kind = LEN_CALC,
                                    .v    = (f32)rest[13],
                                    .pct  = (f32)((tall[13] - rest[13]) * 100 / (f64)side)}};
    rest[12] = rest[13] = 0;
    return true;
}

/**
 * Interpolate transform lists function by function, matrices from the first mismatch on.
 * @param m (const Mix*)
 * @param a (const Transform*)
 * @param na (int)
 * @param b (const Transform*)
 * @param nb (int)
 * @param o (Transform*)
 * @return (const Val*)
 */
static const Val* pair_up(const Mix* m, const Transform* a, int na, const Transform* b, int nb,
                          Transform* o) {
    int n = MAX(na, nb);
    for (int i = 0; i < n; i++) {
        if (i < na && i < nb && !same_kind(&a[i], &b[i])) {
            f64 x[16], y[16];
            if (has_pct(a + i, na - i) || has_pct(b + i, nb - i)) {
                Transform s, t;
                return m->op == MIX_LERP && split_move(a + i, na - i, &s, x) &&
                               split_move(b + i, nb - i, &t, y) && mix_fn(m, &s, &t, &o[i]) &&
                               mix_mats(m, x, y, &o[i + 1])
                           ? val_native(m->a, o, i + 2)
                           : NULL;
            }
            transform_matrix(a + i, na - i, 0, 0, x);
            transform_matrix(b + i, nb - i, 0, 0, y);
            return mix_mats(m, x, y, &o[i]) ? val_native(m->a, o, i + 1) : NULL;
        }
        Transform x = i < na ? a[i] : identity_of(&b[i]), y = i < nb ? b[i] : identity_of(&a[i]);
        if (!mix_fn(m, &x, &y, &o[i]))
            return NULL;
    }
    return val_native(m->a, o, n);
}

/**
 * Interpolate, add or accumulate two transform lists; NULL when impossible.
 * @param m (const Mix*)
 * @param va (const Val*)
 * @param vb (const Val*)
 * @return (const Val*)
 */
static const Val* mix_transforms(const Mix* m, const Val* va, const Val* vb) {
    const Transform *a = va->p, *b = vb->p;
    int na = (int)va->n, nb = (int)vb->n;
    Transform* o = arena_array(m->a, Transform, na + nb + 1);
    if (m->op != MIX_LERP) {
        if (m->op == MIX_ACCUM) {
            const Val* v = pair_up(m, a, na, b, nb, o);
            if (v || !(has_pct(a, na) || has_pct(b, nb)))
                return v ? v : vb;
        }
        if (na)
            memcpy(o, a, sizeof *o * (size_t)na);
        if (nb)
            memcpy(o + na, b, sizeof *o * (size_t)nb);
        return val_native(m->a, o, na + nb);
    }
    return pair_up(m, a, na, b, nb, o);
}

/**
 * translate, rotate, scale: adding two of them must give one of them again
 * @param m (const Mix*)
 * @param a (const Val*)
 * @param b (const Val*)
 * @return (const Val*)
 */
static const Val* mix_single(const Mix* m, const Val* a, const Val* b) {
    if (m->op == MIX_LERP || !a->n || !b->n)
        return a->n || b->n ? (m->op == MIX_LERP ? mix_transforms(m, a, b) : a->n ? a : b) : a;
    const Transform *x = a->p, *y = b->p;
    Transform* o = arena_new(m->a, Transform);
    if (x->kind == TF_SCALE && m->op == MIX_ADD) {
        *o = *x;
        for (int i = 0; i < 3; i++)
            o->v[i] *= y->v[i];
    } else if (!mix_fn(m, x, y, o))
        return NULL;
    return val_native(m->a, o, 1);
}

/**
 * Wrap an absolute colour in a value.
 * @param a (Arena*)
 * @param c (ColorAbs)
 * @return (const Val*)
 */
static const Val* color_val(Arena* a, ColorAbs c) {
    ColorVal* k = arena_new(a, ColorVal);
    Val* v      = arena_new(a, Val);
    *k = (ColorVal){.kind = CK_ABS, .space = c.space, .legacy = c.space <= CS_HWB, .abs = c};
    *v = (Val){.t = VT_COLOR, .col = k};
    return v;
}

/**
 * Interpolate premultiplied colours: legacy ones in sRGB, others in Oklab.
 * @param m (const Mix*)
 * @param va (const Val*)
 * @param vb (const Val*)
 * @return (const Val*)
 */
static const Val* mix_colors(const Mix* m, const Val* va, const Val* vb) {
    CalcEnv env = {0};
    ColorCtx cx = {.current = {.space = CS_SRGB_LEGACY, .a = 1}, .env = &env};
    ColorAbs a = color_resolve(va->col, &cx), b = color_resolve(vb->col, &cx), o = {0};
    bool legacy = a.space <= CS_HWB && b.space <= CS_HWB;
    u8 space    = legacy ? CS_SRGB_LEGACY : CS_OKLAB;
    a           = color_convert(a, space);
    b           = color_convert(b, space);
    for (int i = 0; i < 3; i++) {
        if (a.none >> i & 1)
            a.c[i] = b.none >> i & 1 ? 0 : b.c[i];
        else if (b.none >> i & 1)
            b.c[i] = a.c[i];
    }
    if (a.none & 8)
        a.a = b.none & 8 ? 0 : b.a;
    else if (b.none & 8)
        b.a = a.a;
    o.space = space;
    o.none  = a.none & b.none;
    o.a     = CLAMP(a.a * m->wa + b.a * m->wb, 0, 1);
    for (int i = 0; i < 3; i++)
        o.c[i] = o.a > 0 ? (a.c[i] * a.a * m->wa + b.c[i] * b.a * m->wb) / o.a : 0;
    if (legacy)
        for (int i = 0; i < 3; i++)
            o.c[i] = CLAMP(o.c[i], 0, 1);
    else
        o.c[0] = CLAMP(o.c[0], 0, 1);
    return color_val(m->a, o);
}

/**
 * path data: same commands, numbers in between. Relative commands are linear too.
 * @param m (const Mix*)
 * @param va (const Val*)
 * @param vb (const Val*)
 * @return (const Val*)
 */
static const Val* mix_paths(const Mix* m, const Val* va, const Val* vb) {
    Buf b         = {0};
    const char *p = va->s, *pe = p + va->n, *q = vb->s, *qe = q + vb->n;
    char cmd = 0;
    int arg  = 0;
    bool ok  = true;
    while (ok) {
        while (p < pe && (ch_ws((u8)*p) || *p == ','))
            p++;
        while (q < qe && (ch_ws((u8)*q) || *q == ','))
            q++;
        if (p == pe || q == qe) {
            ok = p == pe && q == qe;
            break;
        }
        if (ch_alpha(*p)) {
            ok  = *p == *q;
            cmd = *p++;
            q++;
            arg = 0;
            if (b.n)
                buf_putc(&b, ' ');
            buf_putc(&b, cmd);
            continue;
        }
        size_t x = 0, y = 0;
        f64 u = num_parse(p, (size_t)(pe - p), false, &x),
            v = num_parse(q, (size_t)(qe - q), false, &y);
        if (!x || !y) {
            ok = false;
            break;
        }
        p += x;
        q += y;
        f64 r = u * m->wa + v * m->wb;
        if ((cmd == 'a' || cmd == 'A') && (arg % 7 == 3 || arg % 7 == 4))
            r = r != 0;
        arg++;
        buf_putc(&b, ' ');
        css_put_num(&b, r);
    }
    Val* r = NULL;
    if (ok) {
        Str s = arena_str(m->a, buf_str(&b));
        r     = arena_new(m->a, Val);
        *r    = (Val){.t = VT_STR, .s = s.p, .n = (u32)s.n};
    }
    buf_free(&b);
    return r;
}

/**
 * Return a numeric value as a calculation node in canonical units.
 * @param a (Arena*)
 * @param v (const Val*)
 * @return (const CalcNode*)
 */
static const CalcNode* val_node(Arena* a, const Val* v) {
    if (v->t == VT_CALC)
        return v->calc;
    if (v->t == VT_PCT)
        return leaf(a, v->num, U_PCT);
    if (v->t == VT_NUM)
        return leaf(a, v->num, U_NUM);
    const UnitDef* u = &css_units[v->unit];
    return u->factor != 0 ? leaf(a, v->num * u->factor, cat_unit(u->cat))
                          : leaf(a, v->num, v->unit);
}

/**
 * Return the CAT_* of a numeric value, or -1 for a percentage and anything else.
 * @param v (const Val*)
 * @return (int)
 */
static int cat_of(const Val* v) {
    return v->t == VT_NUM    ? CAT_NUM
           : v->t == VT_DIM  ? css_units[v->unit].cat
           : v->t == VT_CALC ? v->unit
                             : -1;
}

/**
 * Interpolate numeric values, as a calc() when units differ; NULL when they do not fit.
 * @param m (const Mix*)
 * @param a (const Val*)
 * @param b (const Val*)
 * @return (const Val*)
 */
static const Val* mix_numbers(const Mix* m, const Val* a, const Val* b) {
    if (a->t == b->t && a->t != VT_CALC && (a->t != VT_DIM || a->unit == b->unit)) {
        Val* v = arena_new(m->a, Val);
        *v     = *a;
        v->num = ranged(a->num * m->wa + b->num * m->wb, m->range);
        if (v->t == VT_NUM)
            v->unit = v->num == floor(v->num) && (m->range >= R_INT && m->range <= R_INT1);
        return v;
    }
    int ca = cat_of(a), cb = cat_of(b), cat = ca < 0 ? cb : ca;
    if (cat < 0 || (ca >= 0 && cb >= 0 && ca != cb) || ((ca < 0 || cb < 0) && cat == CAT_NUM))
        return NULL;
    const CalcNode* n = blend_nodes(m, val_node(m->a, a), val_node(m->a, b));
    Val* v            = arena_new(m->a, Val);
    if (n->op == CO_LEAF && n->unit != U_PCT) {
        *v = (Val){.t    = n->unit == U_NUM ? VT_NUM : VT_DIM,
                   .unit = n->unit == U_NUM ? 0 : n->unit,
                   .num  = ranged(n->v, m->range)};
        return v;
    }
    if (n->op == CO_SUM && n->n == 2)
        for (int i = 0; i < 2; i++) {
            const CalcNode *z = n->k[i], *q = n->k[1 - i];
            if (z->op == CO_LEAF && z->unit == U_px && fabs(z->v) < 1e-9 && q->op == CO_LEAF &&
                q->unit == U_PCT) {
                *v = (Val){.t = VT_PCT, .num = ranged(q->v, m->range)};
                return v;
            }
        }
    *v = (Val){
        .t = VT_CALC, .unit = (u8)cat, .kw = m->range == R_NONNEG ? CR_NONNEG : CR_ANY, .calc = n};
    return v;
}

/**
 * Report whether a value is a number, percentage, dimension or calculation.
 * @param v (const Val*)
 * @return (bool)
 */
static bool is_number(const Val* v) {
    return v->t == VT_NUM || v->t == VT_PCT || v->t == VT_DIM || v->t == VT_CALC;
}

/**
 * Functions whose arguments have in-betweens. Images do not.
 * @param kw (u16)
 * @return (bool)
 */
static bool fn_mixes(u16 kw) {
    static const u16 k[] = {
        KW_inset,      KW_circle,      KW_ellipse,     KW_polygon,    KW_rect,       KW_xywh,
        KW_path,       KW_fit_content, KW_stretch,     KW_minmax,     KW_repeat,     KW_blur,
        KW_brightness, KW_contrast,    KW_drop_shadow, KW_grayscale,  KW_hue_rotate, KW_invert,
        KW_opacity,    KW_saturate,    KW_sepia,       KW_translate,  KW_translatex, KW_translatey,
        KW_translatez, KW_translate3d, KW_scale,       KW_scalex,     KW_scaley,     KW_scalez,
        KW_scale3d,    KW_rotate,      KW_rotatex,     KW_rotatey,    KW_rotatez,    KW_rotate3d,
        KW_skew,       KW_skewx,       KW_skewy,       KW_perspective};
    for (size_t i = 0; i < ARRAY_LEN(k); i++)
        if (k[i] == kw)
            return true;
    return false;
}

/**
 * Report whether a value is a keyword or a list with one inside.
 * @param v (const Val*)
 * @return (bool)
 */
static bool has_kw(const Val* v) {
    if (!v)
        return false;
    if (v->t == VT_KW)
        return true;
    if (v->t == VT_LIST)
        for (u32 i = 0; i < v->n; i++)
            if (has_kw(v->v[i]))
                return true;
    return false;
}

/**
 * Report whether a calculation contains a percentage.
 * @param c (const CalcNode*)
 * @return (bool)
 */
static bool calc_has_pct(const CalcNode* c) {
    if (c->op == CO_LEAF)
        return c->unit == U_PCT;
    for (int i = 0; i < c->n; i++)
        if (calc_has_pct(c->k[i]))
            return true;
    return false;
}

/**
 * A size as basis and calculation; a basis that is a length goes into the calculation.
 * @param a (Arena*)
 * @param v (const Val*)
 * @param kw (u16*)
 * @param n (const CalcNode**)
 * @return (bool)
 */
static bool size_parts(Arena* a, const Val* v, u16* kw, const CalcNode** n) {
    *kw = KW_any;
    if (v->t == VT_NUM) {
        *n = leaf(a, v->num, U_px);
        return v->num == 0;
    }
    if (is_number(v)) {
        *n = val_node(a, v);
        return true;
    }
    if (v->t == VT_KW) {
        *kw = v->kw;
        *n  = calc_size_node(a);
        return v->kw == KW_auto || v->kw == KW_min_content || v->kw == KW_max_content ||
               v->kw == KW_fit_content || v->kw == KW_stretch || v->kw == KW_content;
    }
    if (v->t != VT_FN || v->kw != KW_calc_size)
        return false;
    *n = v->v[1]->calc;
    if (val_kw(v->v[0], KW_any))
        return true;
    const CalcNode* in;
    if (!size_parts(a, v->v[0], kw, &in))
        return false;
    if (v->v[0]->t == VT_PCT || (v->v[0]->t == VT_CALC && calc_has_pct(v->v[0]->calc)))
        *kw = KW_size;
    *n = calc_subst_size(*n, in, a);
    return true;
}

/**
 * Interpolate two sizes of which one is a calc-size(); NULL when their bases differ.
 * @param m (Mix*)
 * @param a (const Val*)
 * @param b (const Val*)
 * @return (const Val*)
 */
static const Val* mix_sizes(Mix* m, const Val* a, const Val* b) {
    u16 ka, kb;
    const CalcNode *x, *y;
    if (!size_parts(m->a, a, &ka, &x) || !size_parts(m->a, b, &kb, &y) ||
        (ka != kb && ka != KW_any && kb != KW_any))
        return NULL;
    const CalcNode *l = leaf(m->a, m->wa, U_NUM), *r = leaf(m->a, m->wb, U_NUM);
    if ((ka == KW_size) != (kb == KW_size) && ka != KW_any && kb != KW_any)
        return NULL;
    return sized_val(m->a, ka == KW_any ? kb : ka,
                     calc_simplify(node(m->a, CO_SUM, node(m->a, CO_PRODUCT, l, x),
                                        node(m->a, CO_PRODUCT, r, y)),
                                   NULL, m->a));
}

/**
 * Report whether a value is a calc-size() function.
 * @param v (const Val*)
 * @return (bool)
 */
static bool is_calc_size(const Val* v) { return v->t == VT_FN && v->kw == KW_calc_size; }

/**
 * Interpolate two values of the same structure item by item; NULL when they do not fit.
 * @param m (Mix*)
 * @param a (const Val*)
 * @param b (const Val*)
 * @return (const Val*)
 */
static const Val* mix(Mix* m, const Val* a, const Val* b) {
    if (is_number(a) && is_number(b))
        return mix_numbers(m, a, b);
    if (is_calc_size(a) || is_calc_size(b))
        return mix_sizes(m, a, b);
    if (a->t != b->t)
        return NULL;
    switch (a->t) {
    case VT_COLOR:
        return mix_colors(m, a, b);
    case VT_NATIVE:
        return mix_transforms(m, a, b);
    case VT_FN:
        if (a->kw != b->kw || !fn_mixes(a->kw))
            return val_eq(a, b) ? a : NULL;
        break;
    case VT_SEQ:
    case VT_LIST:
    case VT_COMMA:
        break;
    default:
        return val_eq(a, b) ? a : NULL;
    }
    if (a->n != b->n || ++m->depth > 40)
        return NULL;
    const Val** k          = arena_array(m->a, const Val*, a->n + 1);
    const u8 range         = m->range;
    const bool round_shape = a->t == VT_FN && (a->kw == KW_circle || a->kw == KW_ellipse),
               box = a->t == VT_FN && (a->kw == KW_inset || a->kw == KW_rect || a->kw == KW_xywh);
    if (round_shape && a->n && (has_kw(a->v[0]) || has_kw(b->v[0])))
        return val_eq(a, b) && m->op == MIX_LERP ? a : NULL;
    for (u32 i = 0; i < a->n; i++) {
        k[i] = NULL;
        if (!a->v[i] && !b->v[i])
            continue;
        m->range = (round_shape && i == 0) || (box && i == 1) ? R_NONNEG : range;
        if (!a->v[i] || !b->v[i])
            return NULL;
        k[i] = a->t == VT_FN && a->kw == KW_path && a->v[i]->t == VT_STR && b->v[i]->t == VT_STR
                   ? mix_paths(m, a->v[i], b->v[i])
                   : mix(m, a->v[i], b->v[i]);
        if (!k[i])
            return NULL;
    }
    m->depth--;
    m->range = range;
    Val* v   = arena_new(m->a, Val);
    *v       = *a;
    v->v     = k;
    return v;
}

/**
 * Return the neutral value of the same shape, to pad the shorter list with.
 * @param a (Arena*)
 * @param v (const Val*)
 * @return (const Val*)
 */
static const Val* zero_of(Arena* a, const Val* v) {
    if (!v)
        return NULL;
    if (v->t == VT_COLOR)
        return color_val(a, (ColorAbs){.space = CS_SRGB_LEGACY});
    if (!VT_IS_LIST(v->t) && !is_number(v))
        return v;
    Val* o = arena_new(a, Val);
    *o     = *v;
    if (v->t == VT_CALC) {
        *o = (Val){.t = VT_DIM, .unit = U_px};
        return o;
    }
    if (is_number(v)) {
        o->num = 0;
        return o;
    }
    o->v = arena_array(a, const Val*, v->n + 1);
    for (u32 i = 0; i < v->n; i++)
        o->v[i] = zero_of(a, v->v[i]);
    return o;
}

/**
 * Raise a negative blur radius to 0, as an easing can overshoot.
 * @param a (Arena*)
 * @param v (const Val*)
 * @return (const Val*)
 */
static const Val* blur_floor(Arena* a, const Val* v) {
    if (!v || v->t != VT_DIM || v->num >= 0)
        return v;
    return val_new_dim(a, 0, v->unit);
}

/**
 * Concatenate two list values, which is how filters and shadows add.
 * @param m (Mix*)
 * @param a (const Val*)
 * @param b (const Val*)
 * @return (const Val*)
 */
static const Val* join(Mix* m, const Val* a, const Val* b) {
    const Val** k = arena_array(m->a, const Val*, a->n + b->n + 1);
    if (a->n)
        memcpy(k, a->v, sizeof *k * a->n);
    if (b->n)
        memcpy(k + a->n, b->v, sizeof *k * b->n);
    Val* v = arena_new(m->a, Val);
    *v     = (Val){.t = a->t, .n = a->n + b->n, .v = k};
    return v;
}

/**
 * Interpolate, add or accumulate two shadow lists, padding the shorter one.
 * @param m (Mix*)
 * @param a (const Val*)
 * @param b (const Val*)
 * @return (const Val*)
 */
static const Val* mix_shadows(Mix* m, const Val* a, const Val* b) {
    if (m->op == MIX_ADD)
        return join(m, a, b);
    u32 n         = MAX(a->n, b->n);
    const Val** k = arena_array(m->a, const Val*, n + 1);
    for (u32 i = 0; i < n; i++) {
        const Val *x = i < a->n ? a->v[i] : zero_of(m->a, b->v[i]),
                  *y = i < b->n ? b->v[i] : zero_of(m->a, a->v[i]);
        const Val* r = mix(m, x, y);
        if (!r)
            return NULL;
        Val* l = (Val*)(uintptr_t)r->v[1];
        if (l->v[1] && VT_IS_LIST(l->v[1]->t))
            l->v[1]->v[0] = blur_floor(m->a, l->v[1]->v[0]);
        else
            l->v[1] = blur_floor(m->a, l->v[1]);
        k[i] = r;
    }
    return val_new_list(m->a, VT_COMMA, 0, k, (int)n);
}

/**
 * Report whether a filter function has 1 as its neutral argument.
 * @param kw (u16)
 * @return (bool)
 */
static bool one_based(u16 kw) {
    return kw == KW_brightness || kw == KW_contrast || kw == KW_opacity || kw == KW_saturate;
}

/**
 * Interpolate, add or accumulate two filter lists; NULL when functions do not match.
 * @param m (Mix*)
 * @param a (const Val*)
 * @param b (const Val*)
 * @return (const Val*)
 */
static const Val* mix_filters(Mix* m, const Val* a, const Val* b) {
    if (m->op == MIX_ADD)
        return join(m, a, b);
    u32 n         = MAX(a->n, b->n);
    const Val** k = arena_array(m->a, const Val*, n + 1);
    for (u32 i = 0; i < n; i++) {
        const Val *x = i < a->n ? a->v[i] : NULL, *y = i < b->n ? b->v[i] : NULL, *some = x ? x : y;
        if (some->t == VT_URL)
            return NULL;
        if (!x || !y) {
            const Val* z = zero_of(m->a, some);
            if (one_based(some->kw)) {
                const Val* one = val_new_num(m->a, 1);
                z              = val_new_list(m->a, VT_FN, some->kw, &one, 1);
            }
            if (!x)
                x = z;
            else
                y = z;
        }
        const Val* r = mix(m, x, y);
        if (!r)
            return NULL;
        if (m->op == MIX_ACCUM && r->t == VT_FN && one_based(r->kw)) {
            const Val* v = val_new_num(m->a, r->v[0]->num - 1);
            r            = val_new_list(m->a, VT_FN, r->kw, &v, 1);
        }
        k[i] = r;
    }
    return val_new_list(m->a, VT_LIST, 0, k, (int)n);
}

/**
 * Interpolate two repeating lists over their least common multiple of items.
 * @param m (Mix*)
 * @param a (const Val*)
 * @param b (const Val*)
 * @param type (u8)
 * @return (const Val*)
 */
static const Val* mix_repeated(Mix* m, const Val* a, const Val* b, u8 type) {
    const Val *one[2] = {a, b}, *const *x = a->t == type ? a->v : &one[0],
              *const *y = b->t == type ? b->v : &one[1];
    u32 na = a->t == type ? a->n : 1, nb = b->t == type ? b->n : 1, g = na, h = nb;
    while (h) {
        u32 t = g % h;
        g     = h;
        h     = t;
    }
    if (!g || (u64)na * nb / g > 1024)
        return NULL;
    u32 n         = na / g * nb;
    const Val** k = arena_array(m->a, const Val*, n + 1);
    for (u32 i = 0; i < n; i++)
        if (!(k[i] = mix(m, x[i % na], y[i % nb])))
            return NULL;
    return n == 1 ? k[0] : val_new_list(m->a, type, 0, k, (int)n);
}

/**
 * Expand a list of one to four values to all `n` sides.
 * @param a (Arena*)
 * @param v (const Val*)
 * @param n (u32)
 * @return (const Val*)
 */
static const Val* side_pad(Arena* a, const Val* v, u32 n) {
    if (v->t != VT_LIST || v->n >= n || !v->n)
        return v;
    const Val* k[4];
    for (u32 i = 0; i < n && i < 4; i++)
        k[i] = v->v[i < v->n ? i : i == 3 && v->n > 1 ? 1 : 0];
    return val_new_list(a, VT_LIST, 0, k, (int)MIN(n, 4u));
}

/**
 * Report whether a property omits equal sides in its value.
 * @param p (int)
 * @return (bool)
 */
static bool sided(int p) {
    return (p >= PROP_border_top_left_radius && p <= PROP_border_bottom_left_radius) ||
           p == PROP_border_spacing || p == PROP_border_image_width ||
           p == PROP_border_image_outset;
}

/**
 * Combine two computed values of a property; NULL when it can only change discretely.
 * @param prop (int)
 * @param a (const Val*)
 * @param b (const Val*)
 * @param op (MixOp)
 * @param p (f64)
 * @param ar (Arena*)
 * @return (const Val*)
 */
const Val* val_mix(int prop, const Val* a, const Val* b, MixOp op, f64 p, Arena* ar) {
    Mix m = {.op    = op,
             .p     = p,
             .wa    = op == MIX_LERP ? 1 - p : 1,
             .wb    = op == MIX_LERP ? p : 1,
             .range = range_of(prop),
             .a     = ar};
    if (!a || !b)
        return NULL;
    switch (prop) {
    case PROP_translate:
    case PROP_rotate:
    case PROP_scale:
        return a->t == VT_NATIVE && b->t == VT_NATIVE ? mix_single(&m, a, b) : NULL;
    case PROP_box_shadow:
    case PROP_text_shadow:
        return a->t == VT_COMMA && b->t == VT_COMMA ? mix_shadows(&m, a, b) : NULL;
    case PROP_filter:
    case PROP_backdrop_filter:
        return a->t == VT_LIST && b->t == VT_LIST ? mix_filters(&m, a, b) : NULL;
    case PROP_background_position_x:
    case PROP_background_position_y:
    case PROP_background_size:
    case PROP_mask_position:
    case PROP_mask_size:
        return mix_repeated(&m, a, b, VT_COMMA);
    case PROP_stroke_dasharray:
        return val_kw(a, KW_none) || val_kw(b, KW_none) || op != MIX_LERP
                   ? NULL
                   : mix_repeated(&m, a, b, VT_LIST);
    case PROP_font_palette: {
        if (op != MIX_LERP)
            return b;
        if (val_eq(a, b) || p <= 0)
            return a;
        if (p >= 1)
            return b;
        const Val *pal[2] = {a, b},
                  *pc[2] = {val_new_dim(ar, (1 - p) * 100, U_PCT), val_new_dim(ar, p * 100, U_PCT)};
        return css_palette_mix(ar, NULL, pal, pc, 2);
    }
    case PROP_visibility: {
        if (op != MIX_LERP || (a->kw != KW_visible && b->kw != KW_visible))
            return NULL;
        return p <= 0 ? a : p >= 1 ? b : val_new_kw(ar, KW_visible);
    }
    case PROP_vertical_align: {
        const Val* z = val_new_dim(ar, 0, U_px);
        if (val_kw(a, KW_baseline) && is_number(b))
            a = z;
        else if (val_kw(b, KW_baseline) && is_number(a))
            b = z;
        break;
    }
    case PROP_aspect_ratio: {
        if (a->t != VT_SEQ || b->t != VT_SEQ || !a->v[0] != !b->v[0] || !a->v[1] || !b->v[1] ||
            op != MIX_LERP)
            return NULL;
        f64 r[2];
        for (int i = 0; i < 2; i++) {
            const Val* q = (i ? b : a)->v[1];
            f64 h        = q->v[1] ? q->v[1]->v[1]->num : 1;
            if (!(q->v[0]->num > 0) || !(h > 0))
                return NULL;
            r[i] = log(q->v[0]->num / h);
        }
        const Val *q = a->v[1], *k[2] = {val_new_num(ar, exp(r[0] * m.wa + r[1] * m.wb)), q->v[1]};
        if (q->v[1]) {
            const Val* d[2] = {q->v[1]->v[0], val_new_num(ar, 1)};
            k[1]            = val_new_list(ar, VT_SEQ, 0, d, 2);
        }
        const Val* o[2] = {a->v[0], val_new_list(ar, VT_SEQ, 0, k, 2)};
        return val_new_list(ar, VT_SEQ, 0, o, 2);
    }
    case PROP_transform_origin:
        if (a->t == VT_SEQ && b->t == VT_SEQ && !a->v[1] != !b->v[1]) {
            const Val *z = val_new_dim(ar, 0, U_px), *x[2] = {a->v[0], a->v[1] ? a->v[1] : z},
                      *y[2] = {b->v[0], b->v[1] ? b->v[1] : z};
            a               = val_new_list(ar, VT_SEQ, 0, x, 2);
            b               = val_new_list(ar, VT_SEQ, 0, y, 2);
        }
        break;
    case PROP_counter_reset:
    case PROP_counter_increment:
    case PROP_counter_set:
        return NULL;
    default:
        break;
    }
    if (sided(prop)) {
        u32 n = MAX(a->t == VT_LIST ? a->n : 1, b->t == VT_LIST ? b->n : 1);
        if (n > 1)
            n = prop == PROP_border_image_width || prop == PROP_border_image_outset ? 4 : 2;
        a = side_pad(ar, a, n);
        b = side_pad(ar, b, n);
    }
    if (prop == PROP_border_image_slice && a->t == VT_SEQ && b->t == VT_SEQ && a->v[0] && b->v[0]) {
        const Val *x[2] = {side_pad(ar, a->v[0], 4), a->v[1]},
                  *y[2] = {side_pad(ar, b->v[0], 4), b->v[1]};
        a               = val_new_list(ar, VT_SEQ, 0, x, 2);
        b               = val_new_list(ar, VT_SEQ, 0, y, 2);
    }
    return mix(&m, a, b);
}

/**
 * Interpolate two computed values, falling back to a discrete change at the right moment.
 * @param prop (int)
 * @param a (const Val*)
 * @param b (const Val*)
 * @param p (f64)
 * @param ar (Arena*)
 * @return (const Val*)
 */
const Val* val_tween(int prop, const Val* a, const Val* b, f64 p, Arena* ar) {
    const Val* v = val_mix(prop, a, b, MIX_LERP, p, ar);
    if (v)
        return v;
    if ((prop == PROP_display && a->t != b->t) ||
        (prop == PROP_display && val_kw(a, KW_none) != val_kw(b, KW_none)))
        return val_kw(a, KW_none) ? (p <= 0 ? a : b) : p >= 1 ? b : a;
    if (prop == PROP_overlay)
        return val_kw(a, KW_none) ? (p <= 0 ? a : b) : p >= 1 ? b : a;
    if (prop == PROP_content_visibility && val_kw(a, KW_hidden) != val_kw(b, KW_hidden))
        return val_kw(a, KW_hidden) ? (p <= 0 ? a : b) : p >= 1 ? b : a;
    return p < 0.5 ? a : b;
}

/**
 * Report whether two lengths are equal, comparing calculations by content.
 * @param a (Len)
 * @param b (Len)
 * @return (bool)
 */
static bool lens_same(Len a, Len b) {
    return a.kind == b.kind && a.v == b.v && a.pct == b.pct &&
           (a.calc == b.calc ||
            (a.calc && b.calc &&
             val_eq(&(Val){.t = VT_CALC, .calc = a.calc}, &(Val){.t = VT_CALC, .calc = b.calc})));
}

/**
 * Report whether two computed values are equal, including native transforms.
 * @param a (const Val*)
 * @param b (const Val*)
 * @return (bool)
 */
bool val_same(const Val* a, const Val* b) {
    if (!a || !b || a->t != VT_NATIVE || b->t != VT_NATIVE)
        return val_eq(a, b);
    if (a->n != b->n)
        return false;
    const Transform *x = a->p, *y = b->p;
    for (u32 i = 0; i < a->n; i++)
        if (x[i].kind != y[i].kind || !lens_same(x[i].lx, y[i].lx) ||
            !lens_same(x[i].ly, y[i].ly) || memcmp(x[i].v, y[i].v, sizeof x[i].v))
            return false;
    return true;
}

/**
 * Parse computed text back to a value, by a registered syntax or as the property.
 * @param prop (int)
 * @param syntax (const G*)
 * @param text (Str)
 * @param a (Arena*)
 * @return (const Val*)
 */
static const Val* parse_value(int prop, const G* syntax, Str text, Arena* a) {
    Toks t = {0};
    toks_collect(arena_str(a, text), a, false, &t);
    PS p         = {.t = t.p, .n = (int)t.n, .a = a};
    const Val* v = NULL;
    DeclOut o[MAX_LONGHANDS];
    if (syntax) {
        if (!grammar_match_all(syntax, &p, &v))
            v = NULL;
    } else if (prop_parse(prop, &p, o) == 1)
        v = o[0].v;
    vec_free(&t);
    return v;
}

/**
 * Return the value of a custom property, typed when it is registered; NULL when unset.
 * @param se (StyleEngine*)
 * @param cs (const ComputedStyle*)
 * @param name (Atom)
 * @param a (Arena*)
 * @return (const Val*)
 */
static const Val* custom_value(StyleEngine* se, const ComputedStyle* cs, Atom name, Arena* a) {
    Str t;
    if (!style_var(se, cs, atom_str(name), &t))
        return NULL;
    const PropReg* r = se ? engine_registered(se, name) : NULL;
    if (r && !r->universal)
        return parse_value(0, r->syntax, t, a);
    Val* v = arena_new(a, Val);
    *v     = (Val){.t = VT_RAW, .raw = raw_parse(a, arena_str(a, t), (Str){0})};
    return v;
}

/**
 * Copy transforms with their calculations into arena `a`.
 * @param a (Arena*)
 * @param t (const Transform*)
 * @param n (int)
 * @return (const Transform*)
 */
static const Transform* transforms_copy(Arena* a, const Transform* t, int n) {
    Transform* o = arena_array(a, Transform, n);
    for (int i = 0; i < n; i++) {
        o[i] = t[i];
        if (o[i].lx.calc)
            o[i].lx.calc = calc_copy(o[i].lx.calc, a);
        if (o[i].ly.calc)
            o[i].ly.calc = calc_copy(o[i].ly.calc, a);
    }
    return o;
}

/**
 * Copy a value into arena `a`; NULL when its property no longer accepts it.
 * @param se (StyleEngine*)
 * @param prop (int)
 * @param custom (Atom)
 * @param v (const Val*)
 * @param a (Arena*)
 * @return (const Val*)
 */
const Val* val_clone(StyleEngine* se, int prop, Atom custom, const Val* v, Arena* a) {
    if (!v)
        return NULL;
    if (v->t == VT_NATIVE)
        return val_native(a, transforms_copy(a, v->p, (int)v->n), (int)v->n);
    if (VT_IS_LIST(v->t) && !v->n)
        return val_new_list(a, v->t, 0, NULL, 0);
    if (v->t == VT_RAW) {
        Val* r = arena_new(a, Val);
        *r     = (Val){.t = VT_RAW, .raw = raw_parse(a, arena_str(a, v->raw->text), (Str){0})};
        return r;
    }
    const PropReg* reg = custom && se ? engine_registered(se, custom) : NULL;
    Buf b              = {0};
    val_put(&b, v);
    const Val* r;
    if (custom && (!reg || reg->universal)) {
        Val* w = arena_new(a, Val);
        *w     = (Val){.t = VT_RAW, .raw = raw_parse(a, arena_str(a, buf_str(&b)), (Str){0})};
        r      = w;
    } else
        r = parse_value(custom ? 0 : prop, reg ? reg->syntax : NULL, buf_str(&b), a);
    buf_free(&b);
    return r;
}

/**
 * Return clip-path: inset() with all its parts spelled out, so that two of them always pair up.
 * @param c (const ClipPath*)
 * @param a (Arena*)
 * @return (const Val*)
 */
static const Val* val_of_inset(const ClipPath* c, Arena* a) {
    static const char* const boxes[] = {"border-box", "padding-box",    "content-box",
                                        "margin-box", "fill-box",       "stroke-box",
                                        "view-box",   "half-border-box"};
    Buf b                            = {0};
    buf_puts(&b, S("inset("));
    for (int i = 0; i < 4; i++) {
        put_len(&b, c->v[i]);
        buf_putc(&b, ' ');
    }
    buf_puts(&b, S("round"));
    for (int h = 0; h < 2; h++) {
        if (h)
            buf_puts(&b, S(" /"));
        for (int i = 0; i < 4; i++) {
            buf_putc(&b, ' ');
            put_len(&b, c->radii[i * 2 + h]);
        }
    }
    buf_puts(&b, S(") "));
    buf_puts(&b, str_c(boxes[c->box]));
    const Val* v = parse_value(PROP_clip_path, NULL, buf_str(&b), a);
    buf_free(&b);
    return v;
}

/**
 * Return the value of a longhand held in one plain field; NULL when only its text can tell.
 * @param cs (const ComputedStyle*)
 * @param prop (int)
 * @param a (Arena*)
 * @return (const Val*)
 */
static const Val* val_of_field(const ComputedStyle* cs, int prop, Arena* a) {
    const PropDef* d = &css_props[prop];
    const void* f    = (const char*)cs + d->f[0].off;
    switch (d->kind) {
    case PK_LEN: {
        const Len l  = *(const Len*)f;
        const Val* v = val_of_len(a, l);
        if (v)
            return v;
        const bool size = prop == PROP_width || prop == PROP_height || prop == PROP_min_width ||
                          prop == PROP_min_height || prop == PROP_max_width ||
                          prop == PROP_max_height || prop == PROP_flex_basis;
        return size && len_kw(l) &&
                       str_eq(style_text(cs, PROP_interpolate_size), S("allow-keywords"))
                   ? sized_val(a, len_kw(l), calc_size_node(a))
                   : NULL;
    }
    case PK_PX:
        return val_new_dim(a, (f64) * (const f32*)f, U_px);
    case PK_NUM:
        return val_new_num(a, (f64) * (const f32*)f);
    case PK_ENUM:
        return val_new_kw(a, grammar_kw_at(prop_grammar(prop), *(const u8*)f));
    case PK_COLOR: {
        ColorAbs c = color_from_srgb(*(const Color*)f);
        if (c.space == CS_SRGB_LEGACY)
            for (int i = 0; i < 3; i++)
                c.c[i] = round(c.c[i] * 255) / 255;
        return color_val(a, c);
    }
    default:
        return NULL;
    }
}

/**
 * Return the computed value of a property as an interpolable value in arena `a`.
 * @param se (StyleEngine*)
 * @param cs (const ComputedStyle*)
 * @param prop (int)
 * @param custom (Atom)
 * @param a (Arena*)
 * @return (const Val*)
 */
const Val* val_of_style(StyleEngine* se, const ComputedStyle* cs, int prop, Atom custom, Arena* a) {
    if (custom)
        return custom_value(se, cs, custom, a);
    const PropText* t = style_text_of(cs, prop);
    switch (prop) {
    case PROP_transform:
        return val_native(a, transforms_copy(a, cs->transform, cs->ntransform), cs->ntransform);
    case PROP_translate:
    case PROP_rotate:
    case PROP_scale: {
        const Transform* x = cs->indiv_transform[prop == PROP_translate ? 0
                                                 : prop == PROP_rotate  ? 1
                                                                        : 2];
        return val_native(a, x ? transforms_copy(a, x, 1) : NULL, x != NULL);
    }
    case PROP_line_height:
        if (cs->line_height_num >= 0)
            return val_new_num(a, (f64)cs->line_height_num);
        break;
    case PROP_font_weight:
        if (!t)
            return val_new_num(a, cs->font_weight);
        break;
    case PROP_letter_spacing:
        if (!t)
            return val_new_dim(a, (f64)cs->letter_spacing, U_px);
        break;
    case PROP_word_spacing:
        if (!t)
            return val_new_dim(a, (f64)cs->word_spacing, U_px);
        break;
    case PROP_font_style: {
        const Val* k[2] = {val_new_kw(a, KW_oblique), val_new_dim(a, 0, U_deg)};
        if (!cs->font_style && !t)
            return val_new_list(a, VT_SEQ, 0, k, 2);
        break;
    }
    case PROP_box_shadow:
        if (!cs->nbox_shadow)
            return val_new_list(a, VT_COMMA, 0, NULL, 0);
        break;
    case PROP_text_shadow:
        if (!cs->ntext_shadow)
            return val_new_list(a, VT_COMMA, 0, NULL, 0);
        break;
    case PROP_filter:
        if (!cs->nfilter)
            return val_new_list(a, VT_LIST, 0, NULL, 0);
        break;
    case PROP_backdrop_filter:
        if (!cs->nbackdrop)
            return val_new_list(a, VT_LIST, 0, NULL, 0);
        break;
    case PROP_border_top_left_radius:
    case PROP_border_top_right_radius:
    case PROP_border_bottom_right_radius:
    case PROP_border_bottom_left_radius: {
        const Len* r    = &cs->radius[(prop - PROP_border_top_left_radius) * 2];
        const Val* k[2] = {val_of_len(a, r[0]), val_of_len(a, r[1])};
        return val_new_list(a, VT_LIST, 0, k, 2);
    }
    case PROP_opacity:
        return val_new_num(a, (f64)cs->opacity);
    case PROP_caret_color:
        if (cs->caret_auto)
            return val_new_kw(a, KW_auto);
        break;
    case PROP_clip_path:
        if (cs->clip_path.kind == CLIP_INSET)
            return val_of_inset(&cs->clip_path, a);
        break;
    default: {
        const Val* v = t ? NULL : val_of_field(cs, prop, a);
        if (v)
            return v;
    }
    }
    Buf b = {0};
    style_put_prop(cs, prop, NULL, &b);
    const Val* v = parse_value(prop, NULL, buf_str(&b), a);
    buf_free(&b);
    return v;
}

/**
 * Back to something the cascade takes.
 * @param prop (int)
 * @param custom (Atom)
 * @param v (const Val*)
 * @param a (Arena*)
 * @return (const Val*)
 */
const Val* val_for_cascade(int prop, Atom custom, const Val* v, Arena* a) {
    if (!v)
        return NULL;
    if (custom) {
        if (v->t == VT_RAW)
            return v;
        Buf b = {0};
        val_put(&b, v);
        Val* r = arena_new(a, Val);
        *r     = (Val){.t = VT_RAW, .raw = raw_parse(a, arena_str(a, buf_str(&b)), (Str){0})};
        buf_free(&b);
        return r;
    }
    if ((v->t == VT_COMMA || v->t == VT_LIST) && !v->n)
        return val_new_kw(a, KW_none);
    if (is_calc_size(v) && v->v[0]->t == VT_KW && v->v[1]->calc->op == CO_CHANNEL)
        return v->v[0];
    if (prop == PROP_font_style && v->t == VT_SEQ && v->v[1] && v->v[1]->t == VT_DIM) {
        const Val* k[2] = {v->v[0], val_new_dim(a, CLAMP(v->v[1]->num, -90, 90), U_deg)};
        return val_new_list(a, VT_SEQ, 0, k, 2);
    }
    return v;
}
