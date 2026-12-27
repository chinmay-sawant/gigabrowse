#include "svg_int.h"

typedef struct Vtx {
    Point p;
    f32 in, out;
    bool has_in, has_out;
} Vtx;

typedef VEC(Vtx) VtxList;
typedef VEC(Point) PointList;

enum { MAX_MARKERS = 20000 };

/**
 * Path data turns each arc into several curves. This finds where the segments the author wrote end.
 * @param d (Str)
 * @param out (PointList*)
 * @return (void)
 */
static void segment_ends(Str d, PointList* out) {
    const char *p = d.p, *e = d.p + d.n;
    f32 x = 0, y = 0, sx = 0, sy = 0, a[7];
    for (;;) {
        while (p < e && (ch_ws((u8)*p) || *p == ','))
            p++;
        if (p >= e || !ch_alpha((u8)*p))
            return;
        char c = *p++, up = c & ~0x20;
        bool rel = c >= 'a';
        int n    = up == 'M' || up == 'L' || up == 'T' ? 2
                   : up == 'H' || up == 'V'            ? 1
                   : up == 'C'                         ? 6
                   : up == 'S' || up == 'Q'            ? 4
                   : up == 'A'                         ? 7
                                                       : 0;
        if (!n && up != 'Z')
            return;
        if (up == 'Z') {
            x = sx;
            y = sy;
            vec_push(out, (Point){x, y});
            continue;
        }
        for (bool first = true;; first = false) {
            int i = 0;
            for (; i < n; i++) {
                if (up == 'A' && (i == 3 || i == 4)) {
                    while (p < e && (ch_ws((u8)*p) || *p == ','))
                        p++;
                    if (p >= e || (*p != '0' && *p != '1'))
                        break;
                    a[i] = (f32)(*p++ - '0');
                } else if (!sv_num(&p, e, &a[i]))
                    break;
            }
            if (i < n) {
                if (first)
                    return;
                break;
            }
            f32 px = x, py = y;
            if (up == 'H')
                x = rel ? x + a[0] : a[0];
            else if (up == 'V')
                y = rel ? y + a[0] : a[0];
            else {
                x = rel ? x + a[n - 2] : a[n - 2];
                y = rel ? y + a[n - 1] : a[n - 1];
            }
            if (up == 'M' && first) {
                sx = x;
                sy = y;
            }
            if (up != 'A' || x != px || y != py)
                vec_push(out, (Point){x, y});
        }
    }
}

/**
 * Tell whether two points are equal up to rounding errors.
 * @param a (Point)
 * @param b (Point)
 * @return (bool)
 */
static bool same_point(Point a, Point b) {
    f32 t = 1e-3f + (fabsf(a.x) + fabsf(a.y)) * 1e-5f;
    return fabsf(a.x - b.x) <= t && fabsf(a.y - b.y) <= t;
}

/**
 * Get the tangent at an end of a segment, past coincident points; false when it has no length.
 * @param q (const Point*)
 * @param n (int)
 * @param end (bool)
 * @param out (f32*)
 * @return (bool)
 */
static bool dir_of(const Point* q, int n, bool end, f32* out) {
    for (int i = 1; i <= n; i++) {
        Point a = end ? q[n - i] : q[0], b = end ? q[n] : q[i];
        if (a.x != b.x || a.y != b.y) {
            *out = atan2f(b.y - a.y, b.x - a.x);
            return true;
        }
    }
    return false;
}

/**
 * List the vertices of a path with the directions into and out of them; ends skips arc pieces.
 * @param p (const Path*)
 * @param ends (const PointList*)
 * @param v (VtxList*)
 * @return (void)
 */
static void vertices(const Path* p, const PointList* ends, VtxList* v) {
    size_t q = 0, k = 0, first = 0;
    Point cur = {0, 0}, start = {0, 0};
    f32 out0  = 0;
    bool has0 = false, merged = false;
    for (size_t i = 0; i < p->verbs.n && v->n < MAX_MARKERS; i++) {
        u8 verb = p->verbs.p[i];
        if (verb == PATH_MOVE) {
            cur = start = p->pts.p[q++];
            first       = v->n;
            vec_push(v, (Vtx){.p = cur});
            has0 = merged = false;
            if (ends)
                k++;
            continue;
        }
        int n      = verb == PATH_CLOSE ? 1 : verb == PATH_LINE ? 1 : verb == PATH_QUAD ? 2 : 3;
        Point s[4] = {cur};
        if (verb == PATH_CLOSE)
            s[1] = start;
        else
            for (int j = 0; j < n; j++)
                s[j + 1] = p->pts.p[q++];
        f32 a = 0, b = 0;
        bool ha = dir_of(s, n, false, &a), hb = dir_of(s, n, true, &b);
        if (!v->n)
            return;
        if (!merged && ha) {
            vec_last(v).out     = a;
            vec_last(v).has_out = true;
        }
        if (ha && !has0 && v->n - 1 == first) {
            out0 = a;
            has0 = true;
        }
        cur = s[n];
        if (ends && verb != PATH_CLOSE && k < ends->n && !same_point(cur, ends->p[k])) {
            merged = true;
            continue;
        }
        if (ends)
            k++;
        merged = false;
        vec_push(v, (Vtx){.p = cur, .in = b, .has_in = hb});
        if (verb == PATH_CLOSE) {
            Vtx* z = &vec_last(v);
            if (!hb && v->n > 1) {
                z->in     = v->p[v->n - 2].in;
                z->has_in = v->p[v->n - 2].has_in;
            }
            z->out             = out0;
            z->has_out         = has0;
            v->p[first].in     = z->in;
            v->p[first].has_in = z->has_in;
        }
    }
}

/**
 * Return the direction of an auto-oriented marker: halfway between the way in and the way out.
 * @param v (const Vtx*)
 * @return (f32)
 */
static f32 angle_at(const Vtx* v) {
    if (!v->has_in || !v->has_out)
        return v->has_out ? v->out : v->has_in ? v->in : 0;
    f32 x = cosf(v->in) + cosf(v->out), y = sinf(v->in) + sinf(v->out);
    return fabsf(x) < 1e-5f && fabsf(y) < 1e-5f ? v->in + (f32)M_PI / 2 : atan2f(y, x);
}

/**
 * Parse an angle, in degrees without a unit, to radians; 0 when it is invalid.
 * @param s (Str)
 * @return (f32)
 */
static f32 parse_angle(Str s) {
    const char *p = s.p, *e = s.p + s.n;
    f32 v;
    if (!sv_num(&p, e, &v))
        return 0;
    Str u = str_trim(str_n(p, (size_t)(e - p)));
    return v * (str_ieq(u, S("rad"))    ? 1
                : str_ieq(u, S("grad")) ? (f32)M_PI / 200
                : str_ieq(u, S("turn")) ? 2 * (f32)M_PI
                                        : (f32)M_PI / 180);
}

/**
 * Return refX or refY in marker units; keywords such as center refer to origin and size.
 * @param cx (Cx*)
 * @param cs (const ComputedStyle*)
 * @param m (Element*)
 * @param name (Atom)
 * @param origin (f32)
 * @param size (f32)
 * @return (f32)
 */
static f32 ref_coord(Cx* cx, const ComputedStyle* cs, Element* m, Atom name, f32 origin, f32 size) {
    Str s = str_trim(el_get(m, name));
    if (str_eq(s, S("left")) || str_eq(s, S("top")))
        return origin;
    if (str_eq(s, S("center")))
        return origin + size / 2;
    if (str_eq(s, S("right")) || str_eq(s, S("bottom")))
        return origin + size;
    return sv_attr_len(cx, cs, m, name, size, 0);
}

/**
 * Tell whether e is of a kind that has markers and names at least one.
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
bool sv_has_markers(const Element* e, const ComputedStyle* cs) {
    if (e->tag != T_path && e->tag != T_line && e->tag != T_polyline && e->tag != T_polygon)
        return false;
    return style_text(cs, PROP_marker_start).n || style_text(cs, PROP_marker_mid).n ||
           style_text(cs, PROP_marker_end).n;
}

/**
 * Call fn for every marker on the vertices of p, with the frame its content is painted in.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param p (const Path*)
 * @param fn (MarkerFn)
 * @param ud (void*)
 * @return (void)
 */
void sv_markers(Cx* cx, Element* e, const ComputedStyle* cs, const Path* p, MarkerFn fn, void* ud) {
    static const int props[3] = {PROP_marker_start, PROP_marker_mid, PROP_marker_end};
    Element* mk[3];
    bool any = false;
    for (int i = 0; i < 3; i++) {
        mk[i] = sv_ref(cx, e, sv_css_url(cx, style_text(cs, props[i])));
        if (mk[i] && (mk[i]->tag != T_marker || sv_active(cx, mk[i])))
            mk[i] = NULL;
        any |= mk[i] != NULL;
    }
    if (!any)
        return;
    PointList ends = {0};
    VtxList v      = {0};
    const Attr* d  = e->tag == T_path && !style_text(cs, PROP_svg_d).n ? el_attr(e, A_d) : NULL;
    bool arcs      = d && (str_find_ch(d->value, 'a') >= 0 || str_find_ch(d->value, 'A') >= 0);
    if (arcs)
        segment_ends(d->value, &ends);
    vertices(p, arcs ? &ends : NULL, &v);
    f32 sw = len_resolve(cs->stroke_width, sv_basis(cx, AX_D));
    for (int k = 0; k < 3; k++) {
        Element* m               = mk[k];
        const ComputedStyle* mcs = m ? style_of(cx->se, m) : NULL;
        if (!mcs)
            continue;
        f32 w     = sv_attr_len(cx, mcs, m, sv_n.markerWidth, cx->vw, 3),
            h     = sv_attr_len(cx, mcs, m, sv_n.markerHeight, cx->vh, 3);
        f32 scale = sv_keyword(m, sv_n.markerUnits, "userSpaceOnUse") ? 1 : sw;
        if (!(w > 0) || !(h > 0) || !(scale > 0))
            continue;
        Rect vb = {0, 0, w, h};
        Mat fit = MAT_ID, inv;
        Frame f = {.vw      = cx->vw,
                   .vh      = cx->vh,
                   .clipped = mcs->overflow_x != OVF_VISIBLE && mcs->overflow_x != OVF_AUTO};
        if (sv_view_box(el_get(m, A_viewBox), &vb)) {
            if (rect_empty(vb))
                continue;
            fit  = sv_fit(vb, el_get(m, A_preserveAspectRatio), w, h, NULL);
            f.vw = vb.w;
            f.vh = vb.h;
        } else
            vb = (Rect){0, 0, w, h};
        if (!mat_invert(fit, &inv))
            continue;
        f.clip      = mat_rect(inv, (Rect){0, 0, w, h});
        Point ref   = mat_apply(fit, ref_coord(cx, mcs, m, sv_n.refX, vb.x, vb.w),
                                ref_coord(cx, mcs, m, sv_n.refY, vb.y, vb.h));
        Str orient  = str_trim(el_get(m, sv_n.orient));
        bool autos  = str_starts(orient, S("auto")),
             rev    = str_eq(orient, S("auto-start-reverse")) && k == 0;
        f32 fixed   = autos ? 0 : parse_angle(orient);
        size_t lo   = k == 0   ? 0
                      : k == 1 ? 1
                               : v.n - 1,
               hi   = k == 0   ? 1
                      : k == 1 ? (v.n ? v.n - 1 : 0)
                               : v.n;
        Cx in       = *cx;
        Active slot = {m, cx->active};
        in.active   = &slot;
        in.counted  = true;
        in.inst     = false;
        in.depth++;
        if (in.depth >= SV_MAX_DEPTH)
            break;
        for (size_t i = lo; i < hi && i < v.n; i++) {
            f32 a = autos ? angle_at(&v.p[i]) + (rev ? (f32)M_PI : 0) : fixed;
            Mat r = {cosf(a) * scale, sinf(a) * scale, -sinf(a) * scale,
                     cosf(a) * scale, v.p[i].p.x,      v.p[i].p.y};
            f.m   = mat_mul(mat_mul(r, mat_translate(-ref.x, -ref.y)), fit);
            fn(ud, &in, m, mcs, &f);
        }
    }
    vec_free(&ends);
    vec_free(&v);
}
