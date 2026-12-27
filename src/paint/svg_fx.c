#include "svg_int.h"

/**
 * Return the reference box that a number of ClipPath.box names, in user space; 7: stroke-box.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param box (u8)
 * @return (Rect)
 */
Rect sv_ref_box(Cx* cx, Element* e, const ComputedStyle* cs, u8 box) {
    if (box == 6)
        return (Rect){0, 0, cx->vw, cx->vh};
    Rect r;
    Cx in      = *cx;
    in.counted = true;
    in.depth++;
    if (in.depth >= SV_MAX_DEPTH)
        return (Rect){0};
    sv_bbox(&in, e, cs,
            box == 7                           ? SVG_BOX_FILL | SVG_BOX_STROKE | SV_BOX_FIXED
            : box == 0 || box == 3 || box == 5 ? SVG_BOX_FILL | SVG_BOX_STROKE
                                               : SVG_BOX_FILL,
            &r);
    return r;
}

/**
 * Return the matrix from the content of a <clipPath> to the user space of what it clips.
 * @param cx (Cx*)
 * @param clip (Element*)
 * @param cs (const ComputedStyle*)
 * @param bbox (Rect)
 * @return (Mat)
 */
static Mat clip_space(Cx* cx, Element* clip, const ComputedStyle* cs, Rect bbox) {
    Mat m = sv_css_transform(cx, clip, cs);
    return sv_keyword(clip, sv_n.clipPathUnits, "objectBoundingBox") ? mat_mul(m, sv_bbox_mat(bbox))
                                                                     : m;
}

/**
 * Tell whether an element counts inside a <clipPath>: shapes, <text> and <use> do.
 * @param k (const Element*)
 * @return (bool)
 */
static bool clip_child(const Element* k) {
    return sv_is_shape(k) || (k->ns == NS_SVG && (k->tag == T_text || k->tag == T_use));
}

/**
 * clipPath content is styled where it is, even when the clipped element is inside a <use>.
 * @param cx (Cx*)
 * @param slot (Active*)
 * @param clip (const Element*)
 * @return (Cx)
 */
static Cx clip_cx(Cx* cx, Active* slot, const Element* clip) {
    Cx in      = *cx;
    *slot      = (Active){clip, cx->active};
    in.active  = slot;
    in.inst    = false;
    in.counted = true;
    in.mode    = MODE_CLIP;
    in.alpha   = 1;
    in.depth++;
    return in;
}

/**
 * Append the path of a <clipPath> that is one plain shape or empty; false when it is more.
 * @param cx (Cx*)
 * @param clip (const Element*)
 * @param bbox (Rect)
 * @param out (Path*)
 * @param evenodd (bool*)
 * @return (bool)
 */
bool sv_clip_simple(Cx* cx, const Element* clip, Rect bbox, Path* out, bool* evenodd) {
    const ComputedStyle* cs = style_of(cx->se, (Element*)clip);
    *evenodd                = false;
    if (!cs || cs->clip_path.kind)
        return false;
    Element* one             = NULL;
    const ComputedStyle* ocs = NULL;
    for (Element* k = el_first_child(&clip->n); k; k = el_next_sibling(k)) {
        if (!clip_child(k) || !sv_conditions(k))
            continue;
        const ComputedStyle* kcs = style_of(cx->se, k);
        if (!kcs || kcs->display == DISP_NONE ||
            (kcs->visibility != VIS_VISIBLE && k->tag != T_use))
            continue;
        if (one || !sv_is_shape(k) || kcs->clip_path.kind)
            return false;
        one = k;
        ocs = kcs;
    }
    if (!one)
        return true;
    Path p = {0};
    if (sv_shape(cx, one, ocs, &p))
        path_append(
            out, &p,
            mat_mul(clip_space(cx, (Element*)clip, cs, bbox), sv_css_transform(cx, one, ocs)));
    path_free(&p);
    *evenodd = ocs->clip_rule;
    return true;
}

/**
 * Paint the content of a <clipPath> in white, its own clip-path applied.
 * @param cx (Cx*)
 * @param clip (Element*)
 * @param bbox (Rect)
 * @return (void)
 */
void sv_clip_paint(Cx* cx, Element* clip, Rect bbox) {
    const ComputedStyle* cs = style_of(cx->se, clip);
    Mat m;
    if (!cs || !mat_ok(m = clip_space(cx, clip, cs, bbox)))
        return;
    Active slot;
    Cx in = clip_cx(cx, &slot, clip);
    if (in.depth >= SV_MAX_DEPTH)
        return;
    canvas_save(in.c);
    Fx* fx = cs->clip_path.kind ? sv_fx_begin(&in, clip, cs, &bbox, false, false) : NULL;
    if (!cs->clip_path.kind || fx) {
        canvas_save(in.c);
        sv_concat(&in, m);
        for (Element* k = el_first_child(&clip->n); k; k = el_next_sibling(k))
            if (clip_child(k))
                sv_element(&in, k, style_of(in.se, k));
        canvas_restore(in.c);
    }
    if (fx)
        sv_fx_end(&in, fx);
    canvas_restore(cx->c);
}

/**
 * Tell whether a child of a <clipPath> lets a point through.
 * @param cx (Cx*)
 * @param k (Element*)
 * @param cs (const ComputedStyle*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool hit_clip_el(Cx* cx, Element* k, const ComputedStyle* cs, f32 x, f32 y) {
    Mat inv, t = sv_css_transform(cx, k, cs);
    if (cs->display == DISP_NONE || !sv_conditions(k) || !sv_spend(cx) || !mat_invert(t, &inv))
        return false;
    Point p = mat_apply(inv, x, y);
    if (!sv_clip_hit(cx, k, cs, p.x, p.y))
        return false;
    if (k->tag == T_use) {
        Cx in;
        Active slot;
        const ComputedStyle* tcs;
        Mat m;
        Element* x2 = sv_use_target(cx, k, cs, &in, &slot, &tcs, &m);
        return x2 && clip_child(x2) && hit_clip_el(&in, x2, tcs, p.x - m.e, p.y - m.f);
    }
    if (cs->visibility != VIS_VISIBLE)
        return false;
    if (k->tag == T_text)
        return sv_text_hit(cx, sv_text(cx, k, cs), p.x, p.y) != NULL;
    Path s = {0};
    bool r = sv_shape(cx, k, cs, &s) && path_contains(&s, p.x, p.y, cs->clip_rule);
    path_free(&s);
    return r;
}

/**
 * Tell whether the clip-path of e lets a point of its user space through.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
bool sv_clip_hit(Cx* cx, Element* e, const ComputedStyle* cs, f32 x, f32 y) {
    const ClipPath* cp = &cs->clip_path;
    if (cp->kind == CLIP_NONE)
        return true;
    if (cp->kind != CLIP_URL) {
        Path p = {0};
        bool r = !clip_shape_path(cp, sv_ref_box(cx, e, cs, cp->box), &p) ||
                 path_contains(&p, x, y, cp->evenodd);
        path_free(&p);
        return r;
    }
    Element* clip = sv_ref(cx, e, cp->str);
    const ComputedStyle* ccs =
        clip && clip->tag == T_clipPath && !sv_active(cx, clip) ? style_of(cx->se, clip) : NULL;
    if (!ccs)
        return true;
    Rect bbox = sv_ref_box(cx, e, cs, 4);
    Mat inv;
    if (!sv_clip_hit(cx, clip, ccs, x, y) || !mat_invert(clip_space(cx, clip, ccs, bbox), &inv))
        return false;
    Point p = mat_apply(inv, x, y);
    Active slot;
    Cx in = clip_cx(cx, &slot, clip);
    for (Element* k = el_first_child(&clip->n); k && in.depth < SV_MAX_DEPTH;
         k          = el_next_sibling(k))
        if (clip_child(k) && hit_clip_el(&in, k, style_of(in.se, k), p.x, p.y))
            return true;
    return false;
}

/**
 * Paint the content of a <mask> within its region; false when it cannot be, so nothing shows.
 * @param cx (Cx*)
 * @param mask (Element*)
 * @param ms (const ComputedStyle*)
 * @param bbox (Rect)
 * @return (bool)
 */
bool sv_mask_paint(Cx* cx, Element* mask, const ComputedStyle* ms, Rect bbox) {
    Active slot = {mask, cx->active};
    Cx in       = *cx;
    in.active   = &slot;
    in.inst     = false;
    in.counted  = true;
    in.mode     = MODE_PAINT;
    in.alpha    = 1;
    in.ctx      = NULL;
    in.depth++;
    if (in.depth >= SV_MAX_DEPTH)
        return false;
    bool user = sv_keyword(mask, sv_n.maskUnits, "userSpaceOnUse");
    f32 bw = user ? cx->vw : 1, bh = user ? cx->vh : 1;
    Rect r = {sv_attr_len(cx, ms, mask, A_x, bw, -0.1f * bw),
              sv_attr_len(cx, ms, mask, A_y, bh, -0.1f * bh),
              sv_attr_len(cx, ms, mask, A_width, bw, 1.2f * bw),
              sv_attr_len(cx, ms, mask, A_height, bh, 1.2f * bh)};
    if (!user)
        r = mat_rect(sv_bbox_mat(bbox), r);
    canvas_clip_rect(in.c, r);
    if (sv_keyword(mask, sv_n.maskContentUnits, "objectBoundingBox")) {
        Mat b = sv_bbox_mat(bbox);
        if (!mat_ok(b))
            return false;
        sv_concat(&in, b);
    }
    Canvas* outer = in.c;
    bool fx       = ms->clip_path.kind || ms->nmask || ms->nfilter || ms->opacity < 1;
    Fx* g         = fx ? sv_fx_begin(&in, mask, ms, &bbox, false, false) : NULL;
    if (!fx || g)
        sv_children(&in, mask, ms);
    if (g)
        sv_fx_end(&in, g);
    in.c = outer;
    return true;
}

struct Fx {
    Cx outer;
    Element* e;
    const ComputedStyle* cs;
    Element *clip, *mask;
    bool masked, layers, layer, inner, lum, linear;
    Rect bbox, dev;
    FilterLayer* filter;
};

/**
 * Open a group whose bounds are in canvas pixels, then return to the user space of cx.
 * @param cx (Cx*)
 * @param dev (Rect)
 * @param opacity (f32)
 * @param blend (Blend)
 * @return (void)
 */
static void in_device(Cx* cx, Rect dev, f32 opacity, Blend blend) {
    canvas_set_transform(cx->c, MAT_ID);
    canvas_push_layer(cx->c, dev, opacity, blend, NULL, 0);
    canvas_set_transform(cx->c, mat_mul(cx->base, cx->m));
}

/**
 * Grow a rectangle to whole pixels.
 * @param r (Rect)
 * @return (Rect)
 */
static Rect out_px(Rect r) {
    f32 x = floorf(r.x), y = floorf(r.y);
    return (Rect){x, y, ceilf(r.x + r.w) - x, ceilf(r.y + r.h) - y};
}

/**
 * Clip the canvas where a path can stand for the clip of an element; f->clip keeps what remains.
 * @param cx (Cx*)
 * @param f (Fx*)
 * @param box (const Rect*)
 * @return (void)
 */
static void clip_by_path(Cx* cx, Fx* f, const Rect* box) {
    const ClipPath* cp = &f->cs->clip_path;
    Path p             = {0};
    bool eo            = cp->evenodd;
    if (f->clip ? sv_clip_simple(cx, f->clip, f->bbox, &p, &eo)
                : clip_shape_path(cp, box ? *box : sv_ref_box(cx, f->e, f->cs, cp->box), &p)) {
        canvas_clip_path(cx->c, &p, eo);
        f->clip = NULL;
    }
    path_free(&p);
}

/**
 * Cut the device area f->dev of a group to what its element paints; false if that is nothing.
 * @param cx (const Cx*)
 * @param f (Fx*)
 * @param filter (bool)
 * @param own (Rect*)
 * @return (bool)
 */
static bool cut_to_bounds(const Cx* cx, Fx* f, bool filter, Rect* own) {
    Cx in      = *cx;
    Rect dev   = f->dev;
    in.counted = true;
    if (!sv_bbox(&in, f->e, f->cs, SVG_BOX_FILL | SVG_BOX_STROKE | SVG_BOX_MARKERS, own) && !filter)
        return false;
    if (!filter)
        dev = rect_intersect(dev, out_px(mat_rect(mat_mul(cx->base, cx->m),
                                                  (Rect){own->x - 0.01f, own->y - 0.01f,
                                                         own->w + 0.02f, own->h + 0.02f})));
    if (dev.w <= 0 || dev.h <= 0)
        return false;
    f->dev = out_px((Rect){dev.x - 1, dev.y - 1, dev.w + 2, dev.h + 2});
    return true;
}

/**
 * Push a canvas layer over the device area of a group.
 * @param cx (Cx*)
 * @param dev (Rect)
 * @param opacity (f32)
 * @param blend (Blend)
 * @return (void)
 */
static void push_layer(Cx* cx, Rect dev, f32 opacity, Blend blend) {
    canvas_save(cx->c);
    in_device(cx, dev, opacity, blend);
}

/**
 * Drop the layer that push_layer made last.
 * @param cx (Cx*)
 * @return (void)
 */
static void drop_layer(Cx* cx) {
    canvas_pop_layer(cx->c);
    canvas_restore(cx->c);
}

/**
 * Open the groups that clip, mask, filter, blend and opacity need; NULL: skip the element.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param box (const Rect*)
 * @param foldable (bool)
 * @param css_box (bool)
 * @return (Fx*)
 */
Fx* sv_fx_begin(Cx* cx, Element* e, const ComputedStyle* cs, const Rect* box, bool foldable,
                bool css_box) {
    Fx f                 = {.outer = *cx, .e = e, .cs = cs, .dev = canvas_clip_device(cx->c)};
    const ClipPath* cp   = &cs->clip_path;
    const bool clip_only = cx->mode == MODE_CLIP;
    if (rect_empty(f.dev))
        return NULL;
    if (cp->kind == CLIP_URL) {
        f.clip = sv_ref(cx, e, cp->str);
        if (f.clip && (f.clip->tag != T_clipPath || sv_active(cx, f.clip)))
            f.clip = NULL;
    }
    if (!clip_only && cs->nmask)
        f.mask = sv_mask_ref(cx, e, cs, &f.layers);
    if (css_box)
        f.layers = false;
    f.masked          = f.mask || f.layers;
    const bool filter = !clip_only && cs->nfilter && sv_filter_valid(cx, e, cs);
    f.bbox = box ? *box : f.clip || f.masked || filter ? sv_ref_box(cx, e, cs, 4) : (Rect){0};
    if (cp->kind == CLIP_URL ? f.clip != NULL : cp->kind != CLIP_NONE && !css_box) {
        clip_by_path(cx, &f, box);
        f.dev = canvas_clip_device(cx->c);
        if (rect_empty(f.dev))
            return NULL;
    }
    const bool plain  = clip_only || css_box;
    f32 op            = plain ? 1 : CLAMP(cs->opacity, 0, 1);
    const Blend blend = plain ? BLEND_SRC_OVER : (Blend)cs->mix_blend;
    bool iso          = !plain && cs->isolation;
    if (foldable && op < 1 && !filter && !f.masked && !f.clip && !blend) {
        cx->alpha *= op;
        op  = 1;
        iso = false;
    }
    f.layer = op < 1 || blend || f.masked || f.clip || iso;
    if (f.layer || filter) {
        Rect own = f.bbox;
        if (!css_box && !box && !cut_to_bounds(cx, &f, filter, &own))
            return NULL;
        f.inner = f.masked && f.clip;
        if (f.layer)
            push_layer(cx, f.dev, op, blend);
        if (f.inner)
            push_layer(cx, f.dev, 1, BLEND_SRC_OVER);
        if (filter) {
            f.filter = sv_filter_begin(cx, e, cs, f.bbox, own);
            if (!f.filter) {
                if (f.inner)
                    drop_layer(cx);
                if (f.layer)
                    drop_layer(cx);
                return NULL;
            }
        }
    }
    Fx* r = arena_new(&cx->sh->a, Fx);
    *r    = f;
    return r;
}

/**
 * What the clip or mask lets through, over fx->dev.
 * @param f (Fx*)
 * @param mask (bool)
 * @param lum (bool*)
 * @return (Surface*)
 */
static Surface* coverage(Fx* f, bool mask, bool* lum) {
    Cx in = f->outer;
    Canvas* c;
    Surface* s = sv_offscreen(&in, f->dev, &c);
    if (!s)
        return NULL;
    sv_retarget(&in, c,
                mat_mul(mat_translate(-f->dev.x, -f->dev.y), mat_mul(f->outer.base, f->outer.m)));
    *lum = false;
    if (!mask)
        sv_clip_paint(&in, f->clip, f->bbox);
    else if (f->layers)
        sv_mask_layers(&in, f->e, f->cs, f->bbox, f->dev);
    else {
        const ComputedStyle* ms = style_of(in.se, f->mask);
        if (ms) {
            sv_mask_paint(&in, f->mask, ms, f->bbox);
            *lum = f->lum;
            if (f->linear)
                sv_convert(s, true);
        }
    }
    canvas_free(c);
    return s;
}

/**
 * Close a group through the coverage of its clip or its mask.
 * @param f (Fx*)
 * @param mask (bool)
 * @return (void)
 */
static void pop_with(Fx* f, bool mask) {
    Canvas* c = f->outer.c;
    bool lum;
    f->dev     = rect_intersect(f->dev, canvas_layer_device(c));
    Surface* s = coverage(f, mask, &lum);
    if (s)
        canvas_pop_layer_masked(c, s, f->dev, lum);
    else
        canvas_pop_layer(c);
    surface_free(s);
    canvas_restore(c);
}

/**
 * Close what sv_fx_begin opened, the filter first, and restore cx.
 * @param cx (Cx*)
 * @param f (Fx*)
 * @return (void)
 */
void sv_fx_end(Cx* cx, Fx* f) {
    Canvas* c = f->outer.c;
    if (f->filter)
        sv_filter_end(f->filter, &f->outer, c);
    if (f->mask) {
        const ComputedStyle* ms = style_of(f->outer.se, f->mask);
        u8 mode                 = f->cs->mask_mode;
        f->lum    = ms && (mode ? mode == 2 : !str_eq(style_text(ms, PROP_mask_type), S("alpha")));
        f->linear = ms && str_eq(style_text(ms, PROP_color_interpolation), S("linearrgb"));
    }
    if (f->inner)
        pop_with(f, false);
    if (f->layer) {
        if (f->masked || f->clip)
            pop_with(f, f->masked);
        else {
            canvas_pop_layer(c);
            canvas_restore(c);
        }
    }
    *cx = f->outer;
}

typedef struct BoxCx {
    Shared sh;
    SvgEnv env;
    Cx cx;
} BoxCx;

/**
 * Paint mask layer i of a box as alpha into s; false when it does not name a <mask>.
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param env (const SvgEnv*)
 * @param s (Surface*)
 * @param m (Mat)
 * @param box (Rect)
 * @param i (int)
 * @return (bool)
 */
bool svg_mask_layer(Element* e, const ComputedStyle* cs, const SvgEnv* env, Surface* s, Mat m,
                    Rect box, int i) {
    BoxCx b = {.env = *env};
    if (!cx_init(&b.cx, &b.sh, &b.env, e))
        return false;
    const f32 z             = cs->zoom > 0 ? cs->zoom : 1;
    b.cx.vw                 = box.w / z;
    b.cx.vh                 = box.h / z;
    Element* mask           = sv_mask_element(&b.cx, e, &cs->mask[i]);
    const ComputedStyle* ms = mask ? style_of(b.cx.se, mask) : NULL;
    if (ms) {
        Canvas* c = canvas_new(s);
        sv_retarget(&b.cx, c, mat_mul(m, (Mat){z, 0, 0, z, box.x, box.y}));
        sv_mask_paint(&b.cx, mask, ms, (Rect){0, 0, box.w / z, box.h / z});
        canvas_free(c);
        bool linear;
        if (sv_mask_luminance(&b.cx, cs, i, mask, &linear)) {
            if (linear)
                sv_convert(s, true);
            surface_luminance_to_alpha(s);
        }
    }
    shared_free(&b.sh);
    return ms != NULL;
}

struct SvgGroup {
    Shared sh;
    SvgEnv env;
    Cx cx;
    Fx* fx;
    Canvas* c;
    ComputedStyle cs;
};

/**
 * Open a group for the SVG clip, mask or filter of a box; NULL when there is none to apply.
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param env (const SvgEnv*)
 * @param c (Canvas*)
 * @param box (Rect)
 * @param inner (Canvas**)
 * @return (SvgGroup*)
 */
SvgGroup* svg_group_begin(Element* e, const ComputedStyle* cs, const SvgEnv* env, Canvas* c,
                          Rect box, Canvas** inner) {
    bool filter = false;
    for (int i = 0; i < cs->nfilter; i++)
        filter |= cs->filter[i].kind == FILTER_URL;
    *inner = c;
    if (!filter && cs->clip_path.kind != CLIP_URL && !cs->nmask)
        return NULL;
    SvgGroup* g = xcalloc(1, sizeof *g);
    g->env      = *env;
    g->c        = c;
    if (!cx_init(&g->cx, &g->sh, &g->env, e)) {
        free(g);
        return NULL;
    }
    g->cx.c    = c;
    g->cx.base = canvas_transform(c);
    g->cs      = *cs;
    if (!filter)
        g->cs.nfilter = 0;

    const f32 z = cs->zoom > 0 ? cs->zoom : 1;
    g->cx.m     = (Mat){z, 0, 0, z, box.x, box.y};
    g->cx.vw    = box.w / z;
    g->cx.vh    = box.h / z;
    Rect own    = {0, 0, box.w / z, box.h / z};
    Element* clip =
        g->cs.clip_path.kind == CLIP_URL ? sv_ref(&g->cx, e, g->cs.clip_path.str) : NULL;
    if (!(clip && clip->tag == T_clipPath))
        clip = NULL;
    bool layers, any = clip || sv_mask_ref(&g->cx, e, &g->cs, &layers) ||
                       (g->cs.nfilter && sv_filter_valid(&g->cx, e, &g->cs));
    if (!any) {
        shared_free(&g->sh);
        free(g);
        return NULL;
    }
    canvas_save(c);
    canvas_concat(c, g->cx.m);
    g->fx = sv_fx_begin(&g->cx, e, &g->cs, &own, false, true);
    if (!g->fx)
        canvas_clip_rect(c, (Rect){0, 0, 0, 0});
    *inner = g->cx.c;
    canvas_concat(*inner, (Mat){1 / z, 0, 0, 1 / z, -box.x / z, -box.y / z});
    return g;
}

/**
 * Close a group of svg_group_begin, draw it and free it; NULL is fine.
 * @param g (SvgGroup*)
 * @return (void)
 */
void svg_group_end(SvgGroup* g) {
    if (!g)
        return;
    if (g->fx)
        sv_fx_end(&g->cx, g->fx);
    canvas_restore(g->c);
    shared_free(&g->sh);
    free(g);
}
