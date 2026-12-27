#include "svg_int.h"

typedef struct Hits {
    void (*all)(void*, Element*);
    void* ud;
    Element* found;
} Hits;

/**
 * Note an element that was hit; true when the search may stop at the first one.
 * @param h (Hits*)
 * @param e (Element*)
 * @return (bool)
 */
static bool report(Hits* h, Element* e) {
    if (!h->found)
        h->found = e;
    if (!h->all)
        return true;
    h->all(h->ud, e);
    return false;
}

/**
 * pointer-events: which parts count, given what is painted and visible.
 * @param cs (const ComputedStyle*)
 * @param fill (bool*)
 * @param stroke (bool*)
 * @return (void)
 */
static void sensitive(const ComputedStyle* cs, bool* fill, bool* stroke) {
    *fill = *stroke = false;
    if (cs->pointer_events_none)
        return;
    Str p    = style_text(cs, PROP_pointer_events);
    bool vis = cs->visibility == VIS_VISIBLE, pf = cs->fill_kind != 0, ps = cs->stroke_kind != 0;
    if (!p.n || str_ieq(p, S("visiblePainted"))) {
        *fill   = vis && pf;
        *stroke = vis && ps;
    } else if (str_ieq(p, S("visibleFill")))
        *fill = vis;
    else if (str_ieq(p, S("visibleStroke")))
        *stroke = vis;
    else if (str_ieq(p, S("visible")) || str_ieq(p, S("bounding-box")))
        *fill = *stroke = vis;
    else if (str_ieq(p, S("painted"))) {
        *fill   = pf;
        *stroke = ps;
    } else if (str_ieq(p, S("fill")))
        *fill = true;
    else if (str_ieq(p, S("stroke")))
        *stroke = true;
    else if (str_ieq(p, S("all")))
        *fill = *stroke = true;
}

/**
 * Tell whether a point of the user space lies in the stroke of a path of e.
 * @param cx (const Cx*)
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @param p (const Path*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool in_stroke(const Cx* cx, const Element* e, const ComputedStyle* cs, const Path* p, f32 x,
                      f32 y) {
    Path o = {0};
    sv_stroke_outline(cx, e, cs, p, &o);
    bool r = o.verbs.n && path_contains(&o, x, y, false);
    path_free(&o);
    return r;
}

static bool hit(Cx* cx, Element* e, const ComputedStyle* cs, f32 x, f32 y, Element* as, Hits* h);

/**
 * Test the children of e, the last one first; true when the search is over.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param x (f32)
 * @param y (f32)
 * @param as (Element*)
 * @param h (Hits*)
 * @return (bool)
 */
static bool hit_children(Cx* cx, Element* e, const ComputedStyle* cs, f32 x, f32 y, Element* as,
                         Hits* h) {
    for (Node* n = e->n.last; n; n = n->prev) {
        Element* k = as_el(n);
        if (k && sv_rendered(k) && hit(cx, k, sv_style(cx, k, cs), x, y, as, h))
            return true;
    }
    return false;
}

/**
 * Test the children of e in the viewport f, outside of whose clip nothing is hit.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param f (const Frame*)
 * @param x (f32)
 * @param y (f32)
 * @param as (Element*)
 * @param h (Hits*)
 * @return (bool)
 */
static bool hit_frame(Cx* cx, Element* e, const ComputedStyle* cs, const Frame* f, f32 x, f32 y,
                      Element* as, Hits* h) {
    Mat inv;
    if (!mat_invert(f->m, &inv))
        return false;
    Point p = mat_apply(inv, x, y);
    if (f->clipped && (p.x < f->clip.x || p.y < f->clip.y || p.x > f->clip.x + f->clip.w ||
                       p.y > f->clip.y + f->clip.h))
        return false;
    Cx in = *cx;
    in.vw = f->vw;
    in.vh = f->vh;
    in.m  = mat_mul(cx->m, f->m);
    return hit_children(&in, e, cs, p.x, p.y, as, h);
}

/**
 * Report the topmost hit at x, y in e and below it; as: the <use> to name instead of e, or NULL.
 * @param up (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param x (f32)
 * @param y (f32)
 * @param as (Element*)
 * @param h (Hits*)
 * @return (bool)
 */
static bool hit(Cx* up, Element* e, const ComputedStyle* cs, f32 x, f32 y, Element* as, Hits* h) {
    if (!cs || cs->display == DISP_NONE || up->depth >= SV_MAX_DEPTH || !sv_spend(up) ||
        !sv_conditions(e))
        return false;
    Cx cx = *up;
    cx.depth++;
    if (sv_has_transform(cs)) {
        Mat t = sv_css_transform(&cx, e, cs), inv;
        if (!mat_invert(t, &inv))
            return false;
        Point p = mat_apply(inv, x, y);
        x       = p.x;
        y       = p.y;
        cx.m    = mat_mul(cx.m, t);
    }
    if (cs->clip_path.kind && !sv_clip_hit(&cx, e, cs, x, y))
        return false;
    bool f, s;
    if (sv_is_shape(e)) {
        sensitive(cs, &f, &s);
        if (!f && !s)
            return false;
        Path p = {0};
        bool r = sv_shape(&cx, e, cs, &p) && ((f && path_contains(&p, x, y, cs->fill_rule)) ||
                                              (s && in_stroke(&cx, e, cs, &p, x, y)));
        path_free(&p);
        return r && report(h, as ? as : e);
    }
    switch (e->tag) {
    case T_g:
    case T_a:
        return hit_children(&cx, e, cs, x, y, as, h);
    case T_svg: {
        Frame fr;
        return sv_viewport(&cx, e, cs, NULL, NULL, &fr) && hit_frame(&cx, e, cs, &fr, x, y, as, h);
    }
    case T_use: {
        Cx in;
        Active slot;
        const ComputedStyle* tcs;
        Mat t;
        Element* u = sv_use_target(&cx, e, cs, &in, &slot, &tcs, &t);
        if (!u)
            return false;
        x -= t.e;
        y -= t.f;
        in.m = mat_mul(cx.m, t);
        if (u->tag != T_symbol && u->tag != T_svg)
            return hit(&in, u, tcs, x, y, as ? as : e, h);
        Frame fr;
        return sv_viewport(&in, u, tcs, e, cs, &fr) &&
               hit_frame(&in, u, tcs, &fr, x, y, as ? as : e, h);
    }
    case T_text: {
        Element* k = sv_text_hit(&cx, sv_text(&cx, e, cs), x, y);
        if (!k)
            return false;
        const ComputedStyle* kcs = k == e ? cs : cx.inst ? cs : style_of(cx.se, k);
        sensitive(kcs, &f, &s);
        return (f || s) && report(h, as ? as : k);
    }
    case T_image:
    case T_foreignObject: {
        Rect r;
        if (cs->pointer_events_none ||
            (cs->visibility != VIS_VISIBLE && !style_text(cs, PROP_pointer_events).n))
            return false;
        return sv_image_rect(&cx, e, cs, &r) && x >= r.x && y >= r.y && x <= r.x + r.w &&
               y <= r.y + r.h && report(h, as ? as : e);
    }
    default:
        break;
    }
    if (e->tag == sv_n.switch_) {
        Element* k = sv_switch_pick(e);
        return k && hit(&cx, k, sv_style(&cx, k, cs), x, y, as, h);
    }
    return false;
}

/**
 * Get the matrix from the user space of an outermost <svg>; false when its viewBox is empty.
 * @param cx (Cx*)
 * @param svg (Element*)
 * @param m (Mat*)
 * @return (bool)
 */
static bool root_space(Cx* cx, Element* svg, Mat* m) {
    Rect vb;
    *m = mat_translate(cx->env->viewport.x, cx->env->viewport.y);
    if (!sv_view_box(el_get(svg, A_viewBox), &vb))
        return true;
    if (rect_empty(vb))
        return false;
    *m     = mat_mul(*m, sv_fit(vb, el_get(svg, A_preserveAspectRatio), cx->env->viewport.w,
                                cx->env->viewport.h, NULL));
    cx->vw = vb.w;
    cx->vh = vb.h;
    return true;
}

/**
 * Return the topmost element at x, y of the env space; all, if given, is called for each one.
 * @param svg (Element*)
 * @param env (const SvgEnv*)
 * @param x (f32)
 * @param y (f32)
 * @param all (void (*)(void* ud, Element* e))
 * @param ud (void*)
 * @return (Element*)
 */
Element* svg_hit(Element* svg, const SvgEnv* env, f32 x, f32 y, void (*all)(void* ud, Element* e),
                 void* ud) {
    Shared sh = {0};
    Cx cx;
    Hits h = {all, ud, NULL};
    Mat m, inv;
    if (!cx_init(&cx, &sh, env, svg))
        return NULL;
    const ComputedStyle* cs = style_of(env->se, svg);
    if (cs && root_space(&cx, svg, &m) && mat_invert(m, &inv)) {
        Point p    = mat_apply(inv, x, y);
        cx.m       = m;
        cx.counted = true;
        sh.budget *= 4;
        hit_children(&cx, svg, cs, p.x, p.y, NULL, &h);
    }
    shared_free(&sh);
    return h.found;
}

/**
 * Return the SVG element around e in the flat tree, or NULL.
 * @param e (Element*)
 * @return (Element*)
 */
static Element* svg_parent(Element* e) {
    Node* p = flat_parent(&e->n);
    return p && is_el(p) && ((Element*)p)->ns == NS_SVG ? (Element*)p : NULL;
}

/**
 * Sets cx up for the user space of e (own transform included). near: the part of the matrix above
 * the nearest viewport.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param near (Mat*)
 * @param own (bool)
 * @return (bool)
 */
static bool enter(Cx* cx, Element* e, Mat* near, bool own) {
    Element* up = svg_parent(e);
    if (!up || (e->tag == T_svg && up->tag == T_foreignObject)) {
        Mat m;
        if (e->tag != T_svg || !root_space(cx, e, &m))
            return false;
        cx->m = m;
        *near = mat_translate(cx->env->viewport.x, cx->env->viewport.y);
        return true;
    }
    if (++cx->depth >= SV_MAX_DEPTH || !enter(cx, up, near, true))
        return false;
    const ComputedStyle* cs = style_of(cx->se, e);
    if (!cs)
        return false;
    if (own)
        cx->m = mat_mul(cx->m, sv_css_transform(cx, e, cs));
    if (e->tag == T_svg) {
        Frame f;
        if (!sv_viewport(cx, e, cs, NULL, NULL, &f))
            return false;
        *near  = mat_mul(cx->m, mat_translate(sv_prop(cx, cs, PROP_svg_x, AX_X),
                                              sv_prop(cx, cs, PROP_svg_y, AX_Y)));
        cx->m  = mat_mul(cx->m, f.m);
        cx->vw = f.vw;
        cx->vh = f.vh;
    }
    return true;
}

typedef struct Dom {
    Shared sh;
    Cx cx;
    const ComputedStyle* cs;
    Mat near;
} Dom;

/**
 * Set up a query about e in its user space; false when it has none, and nothing is to be freed.
 * @param d (Dom*)
 * @param e (Element*)
 * @param env (const SvgEnv*)
 * @return (bool)
 */
static bool dom_begin(Dom* d, Element* e, const SvgEnv* env) {
    d->sh = (Shared){0};
    if (e->ns != NS_SVG || !cx_init(&d->cx, &d->sh, env, e))
        return false;
    d->cs = style_of(env->se, e);
    if (d->cs && enter(&d->cx, e, &d->near, true))
        return true;
    shared_free(&d->sh);
    return false;
}

/**
 * Get the matrix of getScreenCTM (screen) or getCTM; false when the element has none.
 * @param e (Element*)
 * @param env (const SvgEnv*)
 * @param screen (bool)
 * @param out (Mat*)
 * @return (bool)
 */
bool svg_ctm(Element* e, const SvgEnv* env, bool screen, Mat* out) {
    Dom d;
    Mat inv;
    if (!dom_begin(&d, e, env))
        return false;
    *out    = d.cx.m;
    bool ok = screen || mat_invert(d.near, &inv);
    if (ok && !screen)
        *out = mat_mul(inv, d.cx.m);
    shared_free(&d.sh);
    return ok;
}

/**
 * Get the bounds of e in its user space, parts being SVG_BOX_* bits; false: it has no box.
 * @param e (Element*)
 * @param env (const SvgEnv*)
 * @param parts (int)
 * @param out (Rect*)
 * @return (bool)
 */
bool svg_bbox(Element* e, const SvgEnv* env, int parts, Rect* out) {
    Dom d;
    *out = (Rect){0};
    if (!dom_begin(&d, e, env))
        return false;
    Rect r  = {0, 0, -1, -1};
    bool ok = sv_rendered(e) || e->tag == T_tspan || e->tag == T_textPath || e->tag == T_symbol ||
              e->tag == T_clipPath || e->tag == T_defs || e->tag == T_marker || e->tag == T_mask ||
              e->tag == T_pattern;
    if (e->tag == T_svg) {
        for (Element* k = el_first_child(&e->n); k; k = el_next_sibling(k)) {
            const ComputedStyle* kcs = sv_rendered(k) ? style_of(env->se, k) : NULL;
            if (kcs && kcs->display != DISP_NONE && sv_conditions(k))
                sv_bounds(&d.cx, k, kcs, parts, sv_css_transform(&d.cx, k, kcs), &r);
        }
    } else if (e->tag == T_tspan || e->tag == T_textPath) {
        int n;
        SvgChar* c = svg_text_chars(e, env, &n);
        for (int i = 0; i < n; i++)
            if (c[i].extent.h > 0)
                rect_join(&r, c[i].extent);
        free(c);
    } else if (ok)
        sv_bounds(&d.cx, e, d.cs, parts, MAT_ID, &r);
    if (r.w >= 0)
        *out = r;
    shared_free(&d.sh);
    return ok;
}

/**
 * Append the outline of a shape in its user space; false when e is not one or it is empty.
 * @param e (Element*)
 * @param env (const SvgEnv*)
 * @param out (Path*)
 * @return (bool)
 */
bool svg_shape_path(Element* e, const SvgEnv* env, Path* out) {
    Dom d;
    if (!dom_begin(&d, e, env))
        return false;
    bool ok = sv_shape(&d.cx, e, d.cs, out);
    shared_free(&d.sh);
    return ok;
}

/**
 * Return the length of a shape's outline in user units, 0 when it has none.
 * @param e (Element*)
 * @param env (const SvgEnv*)
 * @return (f32)
 */
f32 svg_total_length(Element* e, const SvgEnv* env) {
    Path p = {0};
    f32 l  = svg_shape_path(e, env, &p) ? path_length(&p) : 0;
    path_free(&p);
    return l;
}

/**
 * Find the point dist along the outline of a shape; false when there is no outline.
 * @param e (Element*)
 * @param env (const SvgEnv*)
 * @param dist (f32)
 * @param out (Point*)
 * @return (bool)
 */
bool svg_point_at(Element* e, const SvgEnv* env, f32 dist, Point* out) {
    Path p  = {0};
    bool ok = svg_shape_path(e, env, &p) && path_point_at(&p, MAX(dist, 0), out, NULL);
    path_free(&p);
    return ok;
}

/**
 * Tell whether a point of the user space is inside the fill of a shape.
 * @param e (Element*)
 * @param env (const SvgEnv*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
bool svg_in_fill(Element* e, const SvgEnv* env, f32 x, f32 y) {
    Path p                  = {0};
    const ComputedStyle* cs = style_of(env->se, e);
    bool ok = cs && svg_shape_path(e, env, &p) && path_contains(&p, x, y, cs->fill_rule);
    path_free(&p);
    return ok;
}

/**
 * Tell whether a point of the user space is inside the stroke of a shape.
 * @param e (Element*)
 * @param env (const SvgEnv*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
bool svg_in_stroke(Element* e, const SvgEnv* env, f32 x, f32 y) {
    Dom d;
    Path p = {0};
    if (!dom_begin(&d, e, env))
        return false;
    bool ok = sv_shape(&d.cx, e, d.cs, &p) && in_stroke(&d.cx, e, d.cs, &p, x, y);
    path_free(&p);
    shared_free(&d.sh);
    return ok;
}

/**
 * Return the *n UTF-16 units of a text element with their places; the caller frees them.
 * @param e (Element*)
 * @param env (const SvgEnv*)
 * @param n (int*)
 * @return (SvgChar*)
 */
SvgChar* svg_text_chars(Element* e, const SvgEnv* env, int* n) {
    Dom d;
    *n         = 0;
    Element* t = e;
    while (t && !el_is_svg(&t->n, T_text))
        t = t->n.parent ? as_el(t->n.parent) : NULL;
    if (!t || !dom_begin(&d, t, env))
        return NULL;
    SvgChar* c = sv_text_chars(&d.cx, sv_text(&d.cx, t, d.cs), e, n);
    shared_free(&d.sh);
    return c;
}
