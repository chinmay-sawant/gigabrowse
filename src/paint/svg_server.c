#include "svg_int.h"

enum { MAX_CHAIN = 32, MAX_STOPS = 8192, MAX_TILE = 4096 };

typedef struct Chain {
    Element* e[MAX_CHAIN];
    int n;
} Chain;

/**
 * List a gradient or pattern and those it takes attributes from by href, stopping at a cycle.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param c (Chain*)
 * @return (void)
 */
static void chain_of(Cx* cx, Element* e, Chain* c) {
    c->n = 0;
    while (e && c->n < MAX_CHAIN) {
        for (int i = 0; i < c->n; i++)
            if (c->e[i] == e)
                return;
        c->e[c->n++] = e;
        Str h        = svg_href(e);
        Element* next =
            h.n && h.p[0] != '#'
                ? sv_ref(cx, e,
                         sv_css_url(cx, arena_printf(&cx->sh->a, "url(" STR_FMT ")", STR_ARG(h))))
                : sv_ref(cx, e, h);
        bool pattern = c->e[0]->tag == T_pattern;

        e = next && (pattern ? next->tag == T_pattern
                             : next->tag == T_linearGradient || next->tag == T_radialGradient)
                ? next
                : NULL;
    }
}

/**
 * Return the first element of a chain that has an attribute, or NULL.
 * @param c (const Chain*)
 * @param name (Atom)
 * @return (Element*)
 */
static Element* with_attr(const Chain* c, Atom name) {
    for (int i = 0; i < c->n; i++)
        if (el_has(c->e[i], name))
            return c->e[i];
    return NULL;
}

/**
 * Coordinates only come from gradients of the same kind.
 * @param cx (Cx*)
 * @param c (const Chain*)
 * @param name (Atom)
 * @param bbox (bool)
 * @param axis (int)
 * @param dflt (f32)
 * @return (f32)
 */
static f32 coord(Cx* cx, const Chain* c, Atom name, bool bbox, int axis, f32 dflt) {
    for (int i = 0; i < c->n; i++) {
        Element* e = c->e[i];
        if (e->tag != c->e[0]->tag || !el_has(e, name))
            continue;
        return sv_attr_len(cx, style_of(cx->se, e), e, name, bbox ? 1 : sv_basis(cx, axis), dflt);
    }
    return dflt;
}

/**
 * Tell whether a units attribute of a chain asks for userSpaceOnUse; dflt when it is not given.
 * @param c (const Chain*)
 * @param units (Atom)
 * @param dflt (bool)
 * @return (bool)
 */
static bool in_user_space(const Chain* c, Atom units, bool dflt) {
    Element* e = with_attr(c, units);
    return e ? sv_keyword(e, units, "userSpaceOnUse") ||
                   (dflt && !sv_keyword(e, units, "objectBoundingBox"))
             : dflt;
}

/**
 * Return the transform of a gradient or pattern, from the property or else the attribute.
 * @param cx (Cx*)
 * @param c (const Chain*)
 * @param attr (Atom)
 * @return (Mat)
 */
static Mat server_transform(Cx* cx, const Chain* c, Atom attr) {
    for (int i = 0; i < c->n; i++) {
        const ComputedStyle* cs = style_of(cx->se, c->e[i]);
        if (cs && sv_has_transform(cs))
            return sv_css_transform(cx, c->e[i], cs);
        const Attr* a = el_attr(c->e[i], attr);
        Mat m;
        if (a)
            return sv_transform_attr(a->value, &m) ? m : MAT_ID;
    }
    return MAT_ID;
}

/**
 * Collect the stops of the first gradient of a chain that has any, with room for twice as many.
 * @param cx (Cx*)
 * @param c (const Chain*)
 * @param n (int*)
 * @return (GradStop*)
 */
static GradStop* stops_of(Cx* cx, const Chain* c, int* n) {
    VEC(GradStop) v = {0};
    for (int i = 0; i < c->n && !v.n; i++)
        for (Element* s = el_first_child(&c->e[i]->n); s && v.n < MAX_STOPS;
             s          = el_next_sibling(s)) {
            if (!el_is_svg(&s->n, T_stop))
                continue;
            const ComputedStyle* cs = style_of(cx->se, s);
            if (!cs)
                continue;
            f32 o         = 0;
            const Attr* a = el_attr(s, A_offset);
            if (a && !sv_len(cx, cs, a->value, 1, &o))
                o = 0;
            o = CLAMP(o, 0, 1);
            if (v.n && o < vec_last(&v).pos)
                o = vec_last(&v).pos;
            Color col = cs->stop_color;
            col.a *= cs->stop_opacity;

            if (v.n && o > vec_last(&v).pos && fabsf(col.a - vec_last(&v).c.a) > 1.0f / 512) {
                GradStop f     = vec_last(&v);
                const Color a0 = f.c;
                for (int k = 1; k < 16; k++) {
                    f32 t = (f32)k / 16;
                    vec_push(&v,
                             (GradStop){f.pos + (o - f.pos) * t,
                                        {a0.r + (col.r - a0.r) * t, a0.g + (col.g - a0.g) * t,
                                         a0.b + (col.b - a0.b) * t, a0.a + (col.a - a0.a) * t}});
                }
            }
            vec_push(&v, (GradStop){o, col});
        }
    *n          = (int)v.n;
    GradStop* r = v.n ? arena_array(&cx->sh->a, GradStop, v.n * 2) : NULL;
    if (v.n)
        memcpy(r, v.p, v.n * sizeof *r);
    vec_free(&v);
    return r;
}

/**
 * Make the paint of a gradient element; false when it paints nothing. bb: the bounding box.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param bb (Rect)
 * @param out (SvPaint*)
 * @return (bool)
 */
static bool gradient(Cx* cx, Element* e, Rect bb, SvPaint* out) {
    Chain c;
    chain_of(cx, e, &c);
    int n;
    GradStop* st = stops_of(cx, &c, &n);
    if (!n)
        return false;
    bool user = in_user_space(&c, A_gradientUnits, false);
    if (!user && !(bb.w > 0 && bb.h > 0))
        return false;
    Paint* p = &out->p;
    *p       = paint_color(st[n - 1].c);
    if (n == 1)
        return true;
    Mat m = server_transform(cx, &c, A_gradientTransform);
    if (!user)
        m = mat_mul(sv_bbox_mat(bb), m);
    if (!mat_ok(m))
        return false;
    bool bx = !user;
    if (e->tag == T_linearGradient) {
        p->p0 = (Point){coord(cx, &c, A_x1, bx, AX_X, 0), coord(cx, &c, A_y1, bx, AX_Y, 0)};
        p->p1 = (Point){coord(cx, &c, A_x2, bx, AX_X, bx ? 1 : cx->vw),
                        coord(cx, &c, A_y2, bx, AX_Y, 0)};
        if (p->p0.x == p->p1.x && p->p0.y == p->p1.y)
            return true;
        p->kind = PAINT_LINEAR;
    } else {
        f32 half = 0.5f;
        p->p1    = (Point){coord(cx, &c, A_cx, bx, AX_X, bx ? half : cx->vw / 2),
                           coord(cx, &c, A_cy, bx, AX_Y, bx ? half : cx->vh / 2)};
        p->r1    = coord(cx, &c, A_r, bx, AX_D, bx ? half : sv_basis(cx, AX_D) / 2);
        p->p0    = (Point){coord(cx, &c, sv_n.fx, bx, AX_X, p->p1.x),
                           coord(cx, &c, sv_n.fy, bx, AX_Y, p->p1.y)};
        p->r0    = MAX(coord(cx, &c, sv_n.fr, bx, AX_D, 0), 0);
        if (p->r1 < 0)
            return false;
        if (p->r1 == 0)
            return true;

        f32 dx = p->p0.x - p->p1.x, dy = p->p0.y - p->p1.y, d = hypotf(dx, dy),
            lim = p->r1 * 0.999f;
        if (d > lim && !p->r0) {
            p->p0.x = p->p1.x + dx * lim / d;
            p->p0.y = p->p1.y + dy * lim / d;
        }
        p->kind = PAINT_RADIAL;
    }
    Element* sp = with_attr(&c, sv_n.spreadMethod);
    if (sp && sv_keyword(sp, sv_n.spreadMethod, "repeat"))
        p->repeat = true;
    else if (sp && sv_keyword(sp, sv_n.spreadMethod, "reflect")) {
        for (int i = 0; i < n; i++) {
            st[2 * n - 1 - i] = (GradStop){1 - st[i].pos / 2, st[i].c};
        }
        for (int i = 0; i < n; i++)
            st[i].pos /= 2;
        n *= 2;
        p->p1     = (Point){2 * p->p1.x - p->p0.x, 2 * p->p1.y - p->p0.y};
        p->r1     = 2 * p->r1 - p->r0;
        p->repeat = true;
    }
    p->stops  = st;
    p->nstops = n;
    p->xf     = m;
    return true;
}

/**
 * Paint the children of a pattern, the canvas being in content space already.
 * @param cx (Cx*)
 * @param src (Element*)
 * @param vw (f32)
 * @param vh (f32)
 * @return (void)
 */
static void pattern_content(Cx* cx, Element* src, f32 vw, f32 vh) {
    Cx in      = *cx;
    in.counted = true;
    in.inst    = false;
    in.mode    = MODE_PAINT;
    in.alpha   = 1;
    in.depth++;
    in.vw                   = vw;
    in.vh                   = vh;
    in.ctx                  = NULL;
    const ComputedStyle* cs = style_of(cx->se, src);
    if (cs && in.depth < SV_MAX_DEPTH)
        sv_children(&in, src, cs);
}

/**
 * Make the paint of a pattern, a tiled bitmap or, if allowed, vectors; false: paints nothing.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param bb (Rect)
 * @param area (Rect)
 * @param allow_vector (bool)
 * @param out (SvPaint*)
 * @return (bool)
 */
static bool pattern(Cx* cx, Element* e, Rect bb, Rect area, bool allow_vector, SvPaint* out) {
    Chain c;
    if (sv_active(cx, e))
        return false;
    chain_of(cx, e, &c);
    bool user  = in_user_space(&c, sv_n.patternUnits, false),
         cuser = in_user_space(&c, sv_n.patternContentUnits, true);
    Rect t     = {coord(cx, &c, A_x, !user, AX_X, 0), coord(cx, &c, A_y, !user, AX_Y, 0),
                  coord(cx, &c, A_width, !user, AX_X, 0), coord(cx, &c, A_height, !user, AX_Y, 0)};
    if ((!user || !cuser) && !(bb.w > 0 && bb.h > 0))
        return false;
    if (!user)
        t = (Rect){bb.x + t.x * bb.w, bb.y + t.y * bb.h, t.w * bb.w, t.h * bb.h};
    Element* src = NULL;
    for (int i = 0; i < c.n && !src; i++)
        if (el_first_child(&c.e[i]->n))
            src = c.e[i];
    if (!src || !(t.w > 0) || !(t.h > 0) || !isfinite(t.w) || !isfinite(t.h))
        return false;
    Mat pm = server_transform(cx, &c, sv_n.patternTransform), content = mat_translate(t.x, t.y),
        inv;
    f32 vw = cx->vw, vh = cx->vh;
    Rect vb;
    Element *ve = with_attr(&c, A_viewBox), *pe = with_attr(&c, A_preserveAspectRatio);
    if (ve && sv_view_box(el_get(ve, A_viewBox), &vb)) {
        if (rect_empty(vb))
            return false;
        content = mat_mul(
            content, sv_fit(vb, pe ? el_get(pe, A_preserveAspectRatio) : (Str){0}, t.w, t.h, NULL));
        vw = vb.w;
        vh = vb.h;
    } else if (!cuser)
        content = mat_mul(content, (Mat){bb.w, 0, 0, bb.h, 0, 0});
    Mat dev = mat_mul(mat_mul(cx->base, cx->m), pm);
    if (!mat_ok(dev) || !mat_invert(pm, &inv) || !mat_ok(content))
        return false;
    const ComputedStyle* cs = style_of(cx->se, e);
    bool spill              = cs && cs->overflow_x == OVF_VISIBLE;
    out->vw                 = vw;
    out->vh                 = vh;
    if (allow_vector && !spill) {
        Rect r = mat_rect(inv, rect_intersect(area, canvas_clip_whole(cx->c)));
        if (rect_empty(r))
            return false;
        f32 eps = 1e-4f, i0 = floorf((r.x - t.x) / t.w + eps), j0 = floorf((r.y - t.y) / t.h + eps),
            i1 = floorf((r.x + r.w - t.x) / t.w - eps), j1 = floorf((r.y + r.h - t.y) / t.h - eps);
        if (i0 == i1 && j0 == j1) {
            out->vector = src;
            out->vm     = mat_mul(mat_mul(pm, mat_translate(i0 * t.w, j0 * t.h)), content);
            return true;
        }
    }
    f32 pw      = CLAMP(roundf(t.w * hypotf(dev.a, dev.b)), 1, MAX_TILE),
        ph      = CLAMP(roundf(t.h * hypotf(dev.c, dev.d)), 1, MAX_TILE);
    Cx in       = *cx;
    Active slot = {e, cx->active};
    in.active   = &slot;
    Canvas* tc;
    Surface* s = sv_offscreen(&in, (Rect){0, 0, pw, ph}, &tc);
    if (!s)
        return false;
    canvas_set_tone(tc, canvas_tone(cx->c));
    Mat to_px = mat_mul((Mat){pw / t.w, 0, 0, ph / t.h, 0, 0}, mat_translate(-t.x, -t.y));
    in.m      = mat_mul(mat_mul(cx->m, pm), content);
    for (int j = spill ? -1 : 0; j <= spill; j++)
        for (int i = spill ? -1 : 0; i <= spill; i++) {
            canvas_save(tc);
            sv_retarget(
                &in, tc,
                mat_mul(mat_mul(to_px, mat_translate((f32)i * t.w, (f32)j * t.h)), content));
            pattern_content(&in, src, vw, vh);
            canvas_restore(tc);
        }
    canvas_free(tc);
    surface_freeze(s);
    out->own = s;
    out->p   = (Paint){

        .kind   = PAINT_IMAGE,
        .image  = s,
        .tile_x = true,
        .tile_y = true,
        .smooth = true,
        .xf = mat_mul(mat_mul(pm, mat_translate(t.x, t.y)), (Mat){t.w / pw, 0, 0, t.h / ph, 0, 0})};
    return true;
}

/**
 * Paint the one visible tile of a pattern directly; the caller has set the clip.
 * @param cx (Cx*)
 * @param p (const SvPaint*)
 * @return (void)
 */
void sv_paint_vector(Cx* cx, const SvPaint* p) {
    Cx in       = *cx;
    Active slot = {p->vector, cx->active};
    in.active   = &slot;
    canvas_save(in.c);
    sv_concat(&in, p->vm);
    pattern_content(&in, p->vector, p->vw, p->vh);
    canvas_restore(in.c);
}

/**
 * Free the bitmap of a paint, if it has one.
 * @param p (SvPaint*)
 * @return (void)
 */
void sv_paint_free(SvPaint* p) {
    surface_free(p->own);
    p->own = NULL;
}

/**
 * Resolve the fill or stroke of e into a paint for sv_paint_free; false when it paints nothing.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param stroke (bool)
 * @param bbox (const Rect*)
 * @param area (Rect)
 * @param allow_vector (bool)
 * @param out (SvPaint*)
 * @return (bool)
 */
bool sv_paint_of(Cx* cx, Element* e, const ComputedStyle* cs, bool stroke, const Rect* bbox,
                 Rect area, bool allow_vector, SvPaint* out) {
    u8 kind   = stroke ? cs->stroke_kind : cs->fill_kind;
    Color col = stroke ? cs->stroke : cs->fill;
    Rect bb   = *bbox;
    *out      = (SvPaint){.alpha = CLAMP(stroke ? cs->stroke_opacity : cs->fill_opacity, 0, 1)};
    const CtxPaint* k = NULL;
    Cx at             = *cx;
    for (int hops = 0; kind > 2; hops++) {
        k = k ? k->up : cx->ctx;
        if (!k || hops > 16)
            return false;
        cs     = k->cs;
        e      = k->e;
        bb     = k->bbox;
        stroke = kind == 4;
        kind   = stroke ? cs->stroke_kind : cs->fill_kind;
        col    = stroke ? cs->stroke : cs->fill;
        at.ctx = k->up;
    }
    if (!kind || out->alpha <= 0)
        return false;
    if (cx->flat) {
        f32 a = kind == 1 ? col.a : 1;
        kind  = 1;
        col   = *cx->flat;
        col.a *= a;
    }
    if (kind == 2) {
        Element* r = sv_ref(cx, e, stroke ? cs->stroke_url : cs->fill_url);
        bool grad  = r && (r->tag == T_linearGradient || r->tag == T_radialGradient);
        if (grad || (r && r->tag == T_pattern)) {
            Mat inv;
            if (k) {
                if (!mat_invert(cx->m, &inv))
                    return false;
                at.m = k->m;
            }
            if (!(grad ? gradient(&at, r, bb, out)
                       : pattern(&at, r, bb, area, allow_vector && !k, out)))
                return false;
            if (k)
                out->p.xf = mat_mul(mat_mul(inv, k->m), out->p.xf);
            return true;
        }
        if (!(col.a > 0))
            return false;
    }
    out->p = paint_color(col);
    out->p.color.a *= out->alpha;
    out->alpha = 1;
    return out->p.color.a > 0;
}
