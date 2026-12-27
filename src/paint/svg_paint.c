#include "svg_int.h"

/**
 * Apply a matrix to the canvas and to the user space of cx.
 * @param cx (Cx*)
 * @param m (Mat)
 * @return (void)
 */
void sv_concat(Cx* cx, Mat m) {
    cx->m = mat_mul(cx->m, m);
    canvas_concat(cx->c, m);
}

/**
 * Go on painting on another canvas, user_to_px mapping the current user space to its pixels.
 * @param cx (Cx*)
 * @param c (Canvas*)
 * @param user_to_px (Mat)
 * @return (void)
 */
void sv_retarget(Cx* cx, Canvas* c, Mat user_to_px) {
    Mat inv;
    if (mat_invert(cx->m, &inv))
        cx->base = mat_mul(user_to_px, inv);
    cx->c = c;
    canvas_set_transform(c, user_to_px);
}

/**
 * Return a new surface and its canvas for d; NULL when it is empty, too big or over budget.
 * @param cx (Cx*)
 * @param d (Rect)
 * @param c (Canvas**)
 * @return (Surface*)
 */
Surface* sv_offscreen(Cx* cx, Rect d, Canvas** c) {
    *c = NULL;
    if (rect_empty(d) || d.w > 32767 || d.h > 32767 || (cx->sh->pixels -= (i64)d.w * (i64)d.h) < 0)
        return NULL;
    Surface* s = surface_new((int)d.w, (int)d.h);
    if (s)
        *c = canvas_new(s);
    return s;
}

/**
 * Set the alpha that the next drawing on the canvas is multiplied by.
 * @param c (Canvas*)
 * @param a (f32)
 * @return (void)
 */
static void with_alpha(Canvas* c, f32 a) { canvas_set_alpha(c, a); }

/**
 * shape-rendering: crispEdges on horizontal and vertical edges: p (or its stroke) in canvas pixels,
 * edges moved to whole ones. False: draw as usual, because there are other edges or something would
 * vanish.
 * @param cx (const Cx*)
 * @param cs (const ComputedStyle*)
 * @param p (const Path*)
 * @param st (const Stroke*)
 * @param out (Path*)
 * @return (bool)
 */
static bool crisp(const Cx* cx, const ComputedStyle* cs, const Path* p, const Stroke* st,
                  Path* out) {
    Mat m = mat_mul(cx->base, cx->m);
    Str r = style_text(cs, PROP_shape_rendering);
    if (!(str_eq(r, S("crispedges")) || str_eq(r, S("optimizespeed"))) ||
        !((m.b == 0 && m.c == 0) || (m.a == 0 && m.d == 0)))
        return false;
    for (size_t i = 0; i < p->verbs.n; i++)
        if (p->verbs.p[i] == PATH_QUAD || p->verbs.p[i] == PATH_CUBIC)
            return false;
    if (st) {
        f32 k = MIN(hypotf(m.a, m.b), hypotf(m.c, m.d));
        if (st->width * k < 0.99f || st->cap == CAP_ROUND || st->join == JOIN_ROUND)
            return false;
        Path o = {0};
        path_stroke(p, st, k, &o);
        path_append(out, &o, m);
        path_free(&o);
    } else
        path_append(out, p, m);
    Point last = {0}, start = {0};
    size_t k = 0;
    bool ok  = true;
    for (size_t i = 0; ok && i < out->verbs.n; i++) {
        u8 v     = out->verbs.p[i];
        Point *q = v == PATH_CLOSE ? &start : &out->pts.p[k++], was = *q;
        if (v != PATH_MOVE)
            ok = fabsf(q->x - last.x) < 0.01f || fabsf(q->y - last.y) < 0.01f;
        else
            start = was;
        last = was;
    }
    Rect b = path_bounds(out);
    for (size_t i = 0; i < out->pts.n; i++)
        out->pts.p[i] = (Point){floorf(out->pts.p[i].x + 0.5f), floorf(out->pts.p[i].y + 0.5f)};
    Rect a = path_bounds(out);
    if (ok && a.w > 0 && a.h > 0 && b.w > 0 && b.h > 0)
        return true;
    out->verbs.n = out->pts.n = 0;
    return false;
}

/**
 * Fills a path that is in canvas pixels, with a paint of the user space.
 * @param cx (Cx*)
 * @param p (const Path*)
 * @param evenodd (bool)
 * @param paint (Paint*)
 * @return (void)
 */
static void fill_px(Cx* cx, const Path* p, bool evenodd, Paint* paint) {
    canvas_save(cx->c);
    canvas_set_transform(cx->c, MAT_ID);
    paint->xf = mat_mul(mat_mul(cx->base, cx->m), paint->xf);
    canvas_fill_path(cx->c, p, evenodd, paint);
    canvas_restore(cx->c);
}

/**
 * Fill a path with the fill of e; bbox is what gradients and patterns refer to.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param p (const Path*)
 * @param bbox (const Rect*)
 * @return (void)
 */
static void fill_path(Cx* cx, Element* e, const ComputedStyle* cs, const Path* p,
                      const Rect* bbox) {
    SvPaint sp;
    if (!sv_paint_of(cx, e, cs, false, bbox, *bbox, true, &sp))
        return;
    if (sp.vector) {
        canvas_save(cx->c);
        canvas_clip_path(cx->c, p, cs->fill_rule);
        bool layer = sp.alpha * cx->alpha < 1;
        if (layer)
            canvas_push_layer(cx->c, *bbox, sp.alpha * cx->alpha, BLEND_SRC_OVER, NULL, 0);
        sv_paint_vector(cx, &sp);
        if (layer)
            canvas_pop_layer(cx->c);
        canvas_restore(cx->c);
    } else {
        with_alpha(cx->c, sp.alpha * cx->alpha);
        Path px         = {0};
        const f32 scale = MIN(hypotf(cx->m.a, cx->m.b), hypotf(cx->m.c, cx->m.d));
        const bool wide = el_is_svg(&e->n, T_rect) && MIN(bbox->w, bbox->h) * scale >= 24;
        const Tone was  = wide ? canvas_retone(cx->c, TONE_GROUND) : canvas_tone(cx->c);
        if (crisp(cx, cs, p, NULL, &px))
            fill_px(cx, &px, cs->fill_rule, &sp.p);
        else
            canvas_fill_path(cx->c, p, cs->fill_rule, &sp.p);
        canvas_set_tone(cx->c, was);
        path_free(&px);
        with_alpha(cx->c, 1);
    }
    sv_paint_free(&sp);
}

/**
 * Stroke a path with the stroke of e; bbox is what gradients and patterns refer to.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param p (const Path*)
 * @param bbox (const Rect*)
 * @return (void)
 */
static void stroke_path(Cx* cx, Element* e, const ComputedStyle* cs, const Path* p,
                        const Rect* bbox) {
    Stroke s;
    SvPaint sp;
    if (!sv_stroke_of(cx, e, cs, p, &s) || !sv_paint_of(cx, e, cs, true, bbox, *bbox, false, &sp))
        return;
    with_alpha(cx->c, sp.alpha * cx->alpha);
    Path px = {0};
    if (!sv_non_scaling(cs) && crisp(cx, cs, p, &s, &px))
        fill_px(cx, &px, false, &sp.p);
    else if (sv_non_scaling(cs)) {
        Path t = {0};
        path_append(&t, p, cx->m);
        canvas_save(cx->c);
        canvas_set_transform(cx->c, cx->base);
        sp.p.xf = mat_mul(cx->m, sp.p.xf);
        canvas_stroke_path(cx->c, &t, &s, &sp.p);
        canvas_restore(cx->c);
        path_free(&t);
    } else
        canvas_stroke_path(cx->c, p, &s, &sp.p);
    path_free(&px);
    with_alpha(cx->c, 1);
    sv_paint_free(&sp);
}

/**
 * Paint the content of one marker in its frame, for sv_markers.
 * @param ud (void*)
 * @param cx (Cx*)
 * @param mk (Element*)
 * @param mcs (const ComputedStyle*)
 * @param f (const Frame*)
 * @return (void)
 */
static void paint_marker(void* ud, Cx* cx, Element* mk, const ComputedStyle* mcs, const Frame* f) {
    UNUSED(ud);
    Cx in = *cx;
    canvas_save(in.c);
    sv_concat(&in, f->m);
    if (f->clipped)
        canvas_clip_rect(in.c, f->clip);
    in.vw    = f->vw;
    in.vh    = f->vh;
    in.alpha = 1;
    sv_children(&in, mk, mcs);
    canvas_restore(in.c);
}

enum { PO_FILL, PO_STROKE, PO_MARKERS };

/**
 * Get the order of fill, stroke and markers, those that paint-order omits coming last.
 * @param cs (const ComputedStyle*)
 * @param o (u8[3])
 * @return (void)
 */
static void paint_order(const ComputedStyle* cs, u8 o[3]) {
    Str t = style_text(cs, PROP_paint_order);
    int n = 0;
    for (size_t i = 0; i < t.n && n < 3;) {
        while (i < t.n && t.p[i] == ' ')
            i++;
        size_t j = i;
        while (j < t.n && t.p[j] != ' ')
            j++;
        Str w = str_sub(t, i, j);
        if (str_eq(w, S("fill")))
            o[n++] = PO_FILL;
        else if (str_eq(w, S("stroke")))
            o[n++] = PO_STROKE;
        else if (str_eq(w, S("markers")))
            o[n++] = PO_MARKERS;
        i = j;
    }
    for (u8 k = 0; k < 3 && n < 3; k++) {
        bool had = false;
        for (int i = 0; i < n; i++)
            had |= o[i] == k;
        if (!had)
            o[n++] = k;
    }
}

/**
 * Paint the fill, stroke and markers of a shape, or only its geometry inside a <clipPath>.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @return (void)
 */
static void paint_shape(Cx* cx, Element* e, const ComputedStyle* cs) {
    Path p = {0};
    if (cs->visibility != VIS_VISIBLE || !sv_shape(cx, e, cs, &p)) {
        path_free(&p);
        return;
    }
    if (cx->mode == MODE_CLIP) {
        Paint white = paint_color((Color){1, 1, 1, 1});
        canvas_fill_path(cx->c, &p, cs->clip_rule, &white);
        path_free(&p);
        return;
    }
    u8 order[3];
    paint_order(cs, order);
    Rect bbox = {0};
    if (cs->fill_kind > 1 || cs->stroke_kind > 1)
        bbox = path_bounds(&p);
    for (int i = 0; i < 3; i++) {
        if (order[i] == PO_FILL) {
            if (cs->fill_kind && e->tag != T_line)
                fill_path(cx, e, cs, &p, &bbox);
        } else if (order[i] == PO_STROKE) {
            if (cs->stroke_kind)
                stroke_path(cx, e, cs, &p, &bbox);
        } else if (sv_has_markers(e, cs)) {
            Cx in      = *cx;
            CtxPaint k = {e, cs, bbox, cx->m, cx->ctx};
            if (!(cs->fill_kind > 1 || cs->stroke_kind > 1))
                k.bbox = path_bounds(&p);
            in.ctx = &k;
            sv_markers(&in, e, cs, &p, paint_marker, NULL);
        }
    }
    path_free(&p);
}

/**
 * Paint the children of e in the viewport f; vw and vh of cx stay changed.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param f (const Frame*)
 * @return (void)
 */
static void paint_frame(Cx* cx, Element* e, const ComputedStyle* cs, const Frame* f) {
    canvas_save(cx->c);
    sv_concat(cx, f->m);
    if (f->clipped)
        canvas_clip_rect(cx->c, f->clip);
    cx->vw = f->vw;
    cx->vh = f->vh;
    sv_children(cx, e, cs);
    canvas_restore(cx->c);
}

/**
 * Paint what a <use> refers to, with a viewport for a <symbol> or <svg>.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @return (void)
 */
static void paint_use(Cx* cx, Element* e, const ComputedStyle* cs) {
    Cx in;
    Active slot;
    const ComputedStyle* tcs;
    Mat t;
    Element* x = sv_use_target(cx, e, cs, &in, &slot, &tcs, &t);
    if (!x || !sv_spend(&in))
        return;
    canvas_save(in.c);
    sv_concat(&in, t);
    if (x->tag == T_symbol || x->tag == T_svg) {
        Frame f;
        Mat own = sv_css_transform(&in, x, tcs);
        if (mat_ok(own) && sv_viewport(&in, x, tcs, e, cs, &f)) {
            sv_concat(&in, own);
            bool fx = tcs->opacity < 1 || tcs->nfilter || tcs->nmask || tcs->clip_path.kind ||
                      tcs->mix_blend || tcs->isolation;
            Canvas* outer = in.c;
            Fx* g =
                fx && in.mode == MODE_PAINT ? sv_fx_begin(&in, x, tcs, NULL, false, false) : NULL;
            if (!fx || g || in.mode != MODE_PAINT)
                paint_frame(&in, x, tcs, &f);
            if (g) {
                sv_fx_end(&in, g);
                in.c = outer;
            }
        }
    } else
        sv_element(&in, x, tcs);
    canvas_restore(cx->c);
}

/**
 * Have the hook paint the boxes of a <foreignObject>; nothing under <use> or without a hook.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @return (void)
 */
static void paint_foreign(Cx* cx, Element* e, const ComputedStyle* cs) {
    Rect r;
    const SvgHooks* h = cx->env->hooks;
    if (!h || !h->foreign || cx->inst || !sv_image_rect(cx, e, cs, &r))
        return;
    canvas_save(cx->c);
    if (cs->overflow_x != OVF_VISIBLE)
        canvas_clip_rect(cx->c, r);
    h->foreign(h->ud, e, cx->c, r);
    canvas_restore(cx->c);
}

/**
 * Paint an element by its kind, its transform and effects being on the canvas already.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @return (void)
 */
static void paint_content(Cx* cx, Element* e, const ComputedStyle* cs) {
    if (sv_is_shape(e)) {
        paint_shape(cx, e, cs);
        return;
    }
    switch (e->tag) {
    case T_g:
    case T_a:
        if (cx->mode == MODE_PAINT)
            sv_children(cx, e, cs);
        return;
    case T_svg: {
        Frame f;
        if (cx->mode == MODE_PAINT && sv_viewport(cx, e, cs, NULL, NULL, &f))
            paint_frame(cx, e, cs, &f);
        return;
    }
    case T_use:
        paint_use(cx, e, cs);
        return;
    case T_text:
        sv_text_paint(cx, sv_text(cx, e, cs));
        return;
    case T_image:
        if (cx->mode == MODE_PAINT && cs->visibility == VIS_VISIBLE)
            sv_image_paint(cx, e, cs);
        return;
    case T_foreignObject:
        if (cx->mode == MODE_PAINT)
            paint_foreign(cx, e, cs);
        return;
    default:
        break;
    }
    if (e->tag == sv_n.switch_ && cx->mode == MODE_PAINT) {
        Element* k = sv_switch_pick(e);
        if (k)
            sv_element(cx, k, sv_style(cx, k, cs));
    }
}

/**
 * Opacity of an element that paints exactly once can go into the paint.
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool foldable(const Element* e, const ComputedStyle* cs) {
    if (e->tag == T_image)
        return true;
    return sv_is_shape(e) && (!cs->fill_kind || !cs->stroke_kind || e->tag == T_line) &&
           !sv_has_markers(e, cs);
}

/**
 * Paint an element with its transform, clip, mask, filter and opacity.
 * @param up (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @return (void)
 */
void sv_element(Cx* up, Element* e, const ComputedStyle* cs) {
    if (!cs || cs->display == DISP_NONE || up->depth >= SV_MAX_DEPTH || !sv_spend(up))
        return;
    if (cs->opacity <= 0 && up->mode == MODE_PAINT)
        return;
    if (!sv_rendered(e) || !sv_conditions(e))
        return;
    Cx cx = *up;
    cx.depth++;
    bool moved = sv_has_transform(cs);
    bool fx    = cs->clip_path.kind ||
              (cx.mode == MODE_PAINT &&
               (cs->opacity < 1 || cs->nfilter || cs->nmask || cs->mix_blend || cs->isolation));
    if (!moved && !fx) {
        paint_content(&cx, e, cs);
        return;
    }
    Canvas* c = cx.c;
    canvas_save(c);
    if (moved) {
        Mat t = sv_css_transform(&cx, e, cs);
        if (!mat_ok(t)) {
            canvas_restore(c);
            return;
        }
        sv_concat(&cx, t);
    }
    Fx* g = fx ? sv_fx_begin(&cx, e, cs, NULL, foldable(e, cs), false) : NULL;
    if (!fx || g)
        paint_content(&cx, e, cs);
    if (g)
        sv_fx_end(&cx, g);
    canvas_restore(c);
}

/**
 * Paint the children of e that can be rendered, in document order.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @return (void)
 */
void sv_children(Cx* cx, Element* e, const ComputedStyle* cs) {
    for (Element* k = el_first_child(&e->n); k; k = el_next_sibling(k))
        if (sv_rendered(k))
            sv_element(cx, k, sv_style(cx, k, cs));
}

/**
 * Tell whether content uses mix-blend-mode, which must not reach what is behind the <svg>.
 * @param svg (Element*)
 * @return (bool)
 */
static bool blends(Element* svg) {
    for (Node* n = svg->n.first; n; n = node_next(n, &svg->n))
        if (is_el(n) && ((Element*)n)->style && ((ComputedStyle*)((Element*)n)->style)->mix_blend)
            return true;
    return false;
}

/**
 * Paint an <svg> into the viewport of env, without its own transform, opacity and filter.
 * @param svg (Element*)
 * @param env (const SvgEnv*)
 * @param c (Canvas*)
 * @return (void)
 */
void svg_paint_env(Element* svg, const SvgEnv* env, Canvas* c) {
    svg_paint_view(svg, env, c, NULL, (Str){0});
}

/**
 * Paint an <svg> like svg_paint_env, with view and par instead of its viewBox if given.
 * @param svg (Element*)
 * @param env (const SvgEnv*)
 * @param c (Canvas*)
 * @param view (const Rect*)
 * @param par (Str)
 * @return (void)
 */
void svg_paint_view(Element* svg, const SvgEnv* env, Canvas* c, const Rect* view, Str par) {
    Shared sh = {0};
    Cx cx;
    Rect vp = env->viewport, vb;
    if (rect_empty(vp) || !cx_init(&cx, &sh, env, svg))
        return;
    const ComputedStyle* cs = style_of(env->se, svg);
    if (!cs)
        return;
    cx.c    = c;
    cx.base = canvas_transform(c);
    canvas_save(c);
    if (!env->clipped && (cs->overflow_x != OVF_VISIBLE || svg == doc_element(svg->n.doc)))
        canvas_clip_rect(c, vp);
    Mat m   = mat_translate(vp.x, vp.y);
    bool ok = true;
    if (view ? (vb = *view, true) : sv_view_box(el_get(svg, A_viewBox), &vb)) {
        if (rect_empty(vb))
            ok = false;
        m = mat_mul(m,
                    sv_fit(vb, par.p ? par : el_get(svg, A_preserveAspectRatio), vp.w, vp.h, NULL));

        cx.vw = vb.w;
        cx.vh = vb.h;
    }
    if (ok && mat_ok(m)) {
        bool iso = blends(svg);
        if (iso)
            canvas_push_layer(c, vp, 1, BLEND_SRC_OVER, NULL, 0);
        sv_concat(&cx, m);
        sv_children(&cx, svg, cs);
        if (iso)
            canvas_pop_layer(c);
    }
    canvas_restore(c);
    shared_free(&sh);
}

/**
 * Paint an <svg> into a viewport without hooks, so without images or files from outside.
 * @param svg (Element*)
 * @param se (StyleEngine*)
 * @param fs (FontSet*)
 * @param c (Canvas*)
 * @param viewport (Rect)
 * @return (void)
 */
void svg_paint(Element* svg, StyleEngine* se, FontSet* fs, Canvas* c, Rect viewport) {
    svg_paint_env(svg, &(SvgEnv){.se = se, .fs = fs, .viewport = viewport}, c);
}
