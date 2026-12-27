#include "internal.h"

/**
 * Round a border width down to whole device pixels, at least one unless it is 0.
 * @param w (f32)
 * @param k (f32)
 * @return (f32)
 */
static f32 edge(f32 w, f32 k) { return w > 0 ? MAX(1, floorf(w * k + 0.01f)) / k : 0; }

/**
 * Snap the border box r of b and collect its used edges and radii; left, right: sides it has.
 * @param p (const Painter*)
 * @param b (const Box*)
 * @param r (Rect)
 * @param left (bool)
 * @param right (bool)
 * @return (BoxGeom)
 */
BoxGeom pt_geom(const Painter* p, const Box* b, Rect r, bool left, bool right) {
    BoxGeom g = {.border = pt_snap(p, r),
                 .x      = r.x,
                 .y      = r.y,
                 .bt     = edge(b->bt, p->snap.ky),
                 .bb     = edge(b->bb, p->snap.ky),
                 .pt     = b->pt,
                 .pb     = b->pb};
    if (left) {
        g.bl = edge(b->bl, p->snap.kx);
        g.pl = b->pl;
    }
    if (right) {
        g.br = edge(b->br, p->snap.kx);
        g.pr = b->pr;
    }
    g.whole = g.border;
    g.cut_l = !left;
    g.cut_r = !right;
    if (pt_collapsed(b))
        return g;
    bool pct = false;
    for (int i = 0; i < 8; i += 2)
        pct |= b->cs->radius[i].kind != LEN_PX;
    g.round =
        box_radii(b->cs, left != right && !pct ? 2 * g.border.w : g.border.w, g.border.h, g.rad);
    if (g.round && !left)
        g.rad[0] = g.rad[1] = g.rad[6] = g.rad[7] = 0;
    if (g.round && !right)
        g.rad[2] = g.rad[3] = g.rad[4] = g.rad[5] = 0;
    return g;
}

/**
 * Append the rounded outline of the border (0), padding (1) or content (2) box.
 * @param out (Path*)
 * @param g (const BoxGeom*)
 * @param box (u8)
 * @return (void)
 */
void pt_box_path(Path* out, const BoxGeom* g, u8 box) {
    const bool in = box != 0, c = box == 2;
    box_path(out, g->border, g->rad,
             (f32[4]){in ? g->bt + (c ? g->pt : 0) : 0, in ? g->br + (c ? g->pr : 0) : 0,
                      in ? g->bb + (c ? g->pb : 0) : 0, in ? g->bl + (c ? g->pl : 0) : 0});
}

/**
 * Fill the border (0), padding (1) or content (2) box, with its rounding.
 * @param p (Painter*)
 * @param g (const BoxGeom*)
 * @param box (u8)
 * @param pt (const Paint*)
 * @return (void)
 */
void pt_fill_box(Painter* p, const BoxGeom* g, u8 box, const Paint* pt) {
    const Rect r = box == 0 ? g->border : box == 2 ? pt_con(g) : pt_pad(g);
    if (rect_empty(r))
        return;
    if (!g->round) {
        canvas_fill_rect(p->c, r, pt);
        return;
    }
    Path q = {0};
    pt_box_path(&q, g, box);
    canvas_fill_path(p->c, &q, false, pt);
    path_free(&q);
}

/**
 * Tell whether b is a or lies inside it.
 * @param b (const Box*)
 * @param a (const Box*)
 * @return (bool)
 */
static bool within(const Box* b, const Box* a) {
    while (b && b != a)
        b = b->parent;
    return b != NULL;
}

/**
 * Paint opaque black where a background may show: clip 3 the text of b, 8 its border, 9 both.
 * @param p (Painter*)
 * @param b (const Box*)
 * @param cs (const ComputedStyle*)
 * @param g (const BoxGeom*)
 * @param clip (u8)
 * @return (void)
 */
void pt_clip_mask(Painter* p, const Box* b, const ComputedStyle* cs, const BoxGeom* g, u8 clip) {
    static const Color black = {0, 0, 0, 1};
    if (clip >= 8 && !pt_bshape_mask(p, b, g))
        pt_ring(p, g->border, g->rad, (f32[4]){g->bt, g->br, g->bb, g->bl}, cs->border_s,
                (Color[4]){black, black, black, black});
    if (p->text_only || clip == 8)
        return;
    p->text_only = true;
    p->flat      = &black;
    if (g->cont) {
        for (int i = 0; i < g->cont->nfrags; i++) {
            const Frag* f = &g->cont->frags[i];
            if ((f->kind == FRAG_TEXT || f->kind == FRAG_ELLIPSIS) && within(f->box, b))
                pt_text(p, g->cont, f, g->cx, g->cy);
        }
    } else {
        pt_subtree(p, pt_box(b), g->x, g->y);
        pt_layers_in(p, pt_box(b));
    }
    p->text_only = false;
    p->flat      = NULL;
}

/**
 * A piece of a broken box shows its part of the shadow of the whole: the shape goes on past the
 * cut, and is clipped there.
 * @param g (const BoxGeom*)
 * @param r (Rect)
 * @param by (f32)
 * @return (Rect)
 */
static Rect past_cuts(const BoxGeom* g, Rect r, f32 by) {
    if (g->cut_l) {
        r.x -= by;
        r.w += by;
    }
    if (g->cut_r)
        r.w += by;
    return r;
}

/**
 * The shadow of the box moved in by `in`. Without a hole it is an inset one.
 * @param p (Painter*)
 * @param s (const Shadow*)
 * @param box (Rect)
 * @param rad (const f32[BOX_CORNERS])
 * @param in (const f32[4])
 * @param shape (Path*)
 * @param hole (const Path*)
 * @return (void)
 */
static void shadow(Painter* p, const Shadow* s, Rect box, const f32 rad[BOX_CORNERS],
                   const f32 in[4], Path* shape, const Path* hole) {
    const Rect r = pt_at((Rect){box.x + in[3], box.y + in[0], MAX(box.w - in[1] - in[3], 0),
                                MAX(box.h - in[0] - in[2], 0)},
                         s->x, s->y);
    if (box_shaped(rad)) {
        box_path(shape, pt_at(box, s->x, s->y), rad, in);
        canvas_draw_path_shadow(p->c, shape, s->blur / 2, s->c, hole, !hole);
        return;
    }
    f32 q[8];
    if (!hole) {
        f32 e[BOX_CORNERS];
        const f32 sp = s->spread;
        box_inner_radii(rad, in[0] - sp, in[1] - sp, in[2] - sp, in[3] - sp, e);
        for (int k = 0; k < 8; k++)
            q[k] = e[k] > 0 ? MAX(0, e[k] - sp) : 0;
    } else
        box_grown_radii(box, rad, in, q);
    canvas_draw_shadow(p->c, r, q, s->blur / 2, s->c, hole, !hole);
}

/**
 * Draw the outer or the inset box shadows of a box or a piece of one, the first one on top.
 * @param p (Painter*)
 * @param cs (const ComputedStyle*)
 * @param g (const BoxGeom*)
 * @param inset (bool)
 * @return (void)
 */
static void shadows(Painter* p, const ComputedStyle* cs, const BoxGeom* g, bool inset) {
    bool cut = g->cut_l || g->cut_r;
    if (cut) {
        Rect c = pt_grow(g->border, 1e5f);
        if (g->cut_l) {
            c.w -= g->border.x - c.x;
            c.x = g->border.x;
        }
        if (g->cut_r)
            c.w = g->border.x + g->border.w - c.x;
        canvas_save(p->c);
        canvas_clip_rect(p->c, c);
    }
    for (int i = cs->nbox_shadow; i-- > 0;) {
        const Shadow* s = &cs->box_shadow[i];
        if (s->inset != inset || !pt_seen(s->c))
            continue;
        const f32 by = cut ? fabsf(s->x) + fabsf(s->spread) + 2 * s->blur + 2 : 0, sp = s->spread;
        const Rect whole = past_cuts(g, g->border, by);
        Path hole = {0}, shape = {0};
        if (!inset) {
            if (s->x == 0 && s->y == 0 && s->blur <= 0 && s->spread <= 0)
                continue;
            box_path(&hole, whole, g->rad, (f32[4]){0});
            const Rect r = pt_grow(whole, sp);
            if (r.w > 0 && r.h > 0)
                shadow(p, s, whole, g->rad, (f32[4]){-sp, -sp, -sp, -sp}, &shape, &hole);
        } else {
            const f32 in[4] = {g->bt, g->br, g->bb, g->bl};
            if (rect_empty(past_cuts(g, pt_pad(g), by)))
                continue;
            canvas_save(p->c);
            box_path(&hole, whole, g->rad, in);
            canvas_clip_path(p->c, &hole, false);
            shadow(p, s, whole, g->rad, (f32[4]){in[0] + sp, in[1] + sp, in[2] + sp, in[3] + sp},
                   &shape, NULL);
            canvas_restore(p->c);
        }
        path_free(&shape);
        path_free(&hole);
    }
    if (cut)
        canvas_restore(p->c);
}

/**
 * Draw the outer or the inset box shadows of a box, if it has any.
 * @param p (Painter*)
 * @param cs (const ComputedStyle*)
 * @param g (const BoxGeom*)
 * @param inset (bool)
 * @return (void)
 */
void pt_shadow(Painter* p, const ComputedStyle* cs, const BoxGeom* g, bool inset) {
    if (cs->nbox_shadow)
        shadows(p, cs, g, inset);
}

/**
 * Tell whether solid, opaque borders on all four sides hide what is under them.
 * @param cs (const ComputedStyle*)
 * @param g (const BoxGeom*)
 * @return (bool)
 */
static bool opaque_border(const ComputedStyle* cs, const BoxGeom* g) {
    const f32 w[4] = {g->bt, g->br, g->bb, g->bl};
    for (int i = 0; i < 4; i++)
        if (!(w[i] > 0) || cs->border_s[i] != BS_SOLID || cs->border_c[i].a < 1)
            return false;
    return cs->border_image.kind == IMG_NONE;
}

/**
 * Fill the background of a scroller that moves with its content; none of it is under the border.
 * @param p (Painter*)
 * @param b (const Box*)
 * @param g (const BoxGeom*)
 * @param clip (u8) as in background-clip
 * @param c (const Paint*)
 * @return (void)
 */
static void fill_scrolled(Painter* p, const Box* b, const BoxGeom* g, u8 clip, const Paint* c) {
    if (clip != 2 && clip != 4) {
        pt_fill_box(p, g, 1, c);
        return;
    }
    Path pad = {0};
    pt_box_path(&pad, g, 1);
    canvas_save(p->c);
    canvas_clip_path(p->c, &pad, false);
    canvas_fill_rect(p->c, pt_content_box(b, pt_con(g)), c);
    canvas_restore(p->c);
    path_free(&pad);
}

/**
 * Paint the background colour and image layers of a box, clipped and blended as they ask.
 * @param p (Painter*)
 * @param b (const Box*)
 * @param cs (const ComputedStyle*)
 * @param g (const BoxGeom*)
 * @return (void)
 */
static void background(Painter* p, const Box* b, const ComputedStyle* cs, const BoxGeom* g) {
    if (!pt_seen(cs->bg_color) && !cs->nbg)
        return;
    u8 clip    = cs->nbg ? cs->bg[cs->nbg - 1].clip : 0;
    bool blend = false;
    for (int i = 0; i < cs->nbg; i++)
        blend |= cs->bg[i].blend && cs->bg[i].img.kind;
    if (blend)
        canvas_push_layer(p->c, g->border, 1, BLEND_SRC_OVER, NULL, 0);
    BoxGeom k = *g;
    if (g->round && opaque_border(cs, g)) {
        f32 t = g->bt / 2, r = g->br / 2, bo = g->bb / 2, l = g->bl / 2;
        if (box_shaped(g->rad))
            t = r = bo = l = 0;
        box_inner_radii(g->rad, t, r, bo, l, k.rad);
        k.border =
            (Rect){g->border.x + l, g->border.y + t, g->border.w - l - r, g->border.h - t - bo};
        k.bt -= t;
        k.br -= r;
        k.bb -= bo;
        k.bl -= l;
    }
    if (pt_seen(cs->bg_color)) {
        Paint c = paint_color(cs->bg_color);

        const bool icon = cs->nmask && MIN(g->border.w, g->border.h) <= SMALL_PICTURE;
        if (icon) {
            canvas_save(p->c);
            canvas_tone_ink(p->c, g->border);
        }
        if (pt_masked_clip(clip)) {
            canvas_push_layer(p->c, g->border, 1, BLEND_SRC_OVER, NULL, 0);
            canvas_fill_rect(p->c, g->border, &c);
            canvas_push_layer(p->c, g->border, 1, BLEND_DST_IN, NULL, 0);
            pt_clip_mask(p, b, cs, g, clip);
            canvas_pop_layer(p->c);
            canvas_pop_layer(p->c);
        } else if (cs->nbg && pt_scrolls_along(&cs->bg[cs->nbg - 1], b))
            fill_scrolled(p, b, &k, clip, &c);
        else
            pt_fill_box(p, &k, clip, &c);
        if (icon)
            canvas_restore(p->c);
    }
    if (cs->nbg)
        pt_bg_layers(p, cs->bg, cs->nbg, b, cs, &k, NULL, false);
    if (blend)
        canvas_pop_layer(p->c);
}

/**
 * html "the fieldset and legend elements": the top edge runs through the middle of the legend, and
 * stops for it.
 * @param p (Painter*)
 * @param b (const Box*)
 * @param g (BoxGeom*)
 * @return (bool)
 */
static bool around_legend(Painter* p, const Box* b, BoxGeom* g) {
    const Box* l = b->first;
    if (!is_el(b->node) || !el_is(b->node, T_fieldset) || b->pseudo)
        return false;
    while (l && !(el_is(l->node, T_legend) && !l->oof && !l->is_float && l->kind != BOX_INLINE))
        l = l->next;
    if (!l)
        return false;
    const f32 down = MAX(0, pt_sy(p, g->y + l->y + (l->h - g->bt) / 2) - g->border.y);
    g->border.y += down;
    g->border.h    = MAX(0, g->border.h - down);
    g->whole       = g->border;
    const Rect gap = pt_snap(p, (Rect){g->x + l->x, g->border.y, l->w, g->bt + 1}),
               far = pt_grow(g->border, 1e5f);
    Path q         = {0};
    canvas_save(p->c);
    path_rect(&q, far);
    path_rect(&q, (Rect){gap.x, g->border.y - 1, gap.w, g->bt + 1});
    canvas_clip_path(p->c, &q, true);
    path_free(&q);
    return true;
}

/**
 * Tell whether the background of a box is left out to save ink.
 * @param p (const Painter*)
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool spared(const Painter* p, const ComputedStyle* cs) {
    return p->o && p->o->spare && !cs->print_color_adjust;
}

/**
 * Paint shadows, background (when bg) and borders or the border image of a box.
 * @param p (Painter*)
 * @param b (const Box*)
 * @param cs (const ComputedStyle*)
 * @param g (const BoxGeom*)
 * @param bg (bool)
 * @return (void)
 */
void pt_decorate(Painter* p, const Box* b, const ComputedStyle* cs, const BoxGeom* g, bool bg) {
    BoxGeom cut = *g;
    bg &= !spared(p, cs);
    if (pt_off_page(p, g->border) || pt_bshape_decorate(p, b, cs, g, bg))
        return;
    if (b->first && !b->anonymous && b->cs == cs && around_legend(p, b, &cut)) {
        canvas_restore(p->c);
        if (bg)
            background(p, b, cs, &cut);
        cut = *g;
        around_legend(p, b, &cut);
        pt_borders(p, cs, &cut);
        canvas_restore(p->c);
        return;
    }
    if (!b->pseudo && (g->bt > 0) && cs->border_s[0] == BS_INSET &&
        (el_is(b->node, T_hr) || el_is(b->node, T_iframe)) &&
        !memcmp(&cs->border_c[0], &cs->color, sizeof(Color))) {
        static const Color light = {.933f, .933f, .933f, 1};
        pt_ring(p, g->border, g->rad, (f32[4]){g->bt, g->br, g->bb, g->bl}, cs->border_s,
                (Color[4]){light, light, light, light});
        return;
    }
    if (cs->nbox_shadow)
        shadows(p, cs, g, false);
    if (bg)
        background(p, b, cs, g);
    if (cs->nbox_shadow)
        shadows(p, cs, g, true);
    if (cs->border_image.kind && !pt_collapsed(b) && pt_border_image(p, b, cs, g))
        return;
    if (!pt_collapsed(b) && (g->bt > 0 || g->br > 0 || g->bb > 0 || g->bl > 0))
        pt_borders(p, cs, g);
}

/**
 * Paint the background of the root element, or of body, over all of the visible canvas.
 * @param p (Painter*)
 * @return (void)
 */
void pt_canvas_background(Painter* p) {
    const Box *b = p->t->canvas, *h = p->t->html;
    if (!b || rect_empty(p->cull) || spared(p, b->cs))
        return;
    const ComputedStyle* cs = b->cs;
    Paint c                 = paint_color(cs->bg_color);
    if (pt_seen(c.color))
        canvas_fill_rect(p->c, p->cull, &c);
    if (!cs->nbg)
        return;
    pt_set_space(p, pt_outer_space(h, NULL, p->vsx, p->vsy));
    BoxGeom g      = pt_geom(p, h, (Rect){0, 0, h->w, h->h}, true, true);
    const Rect all = pt_grow(canvas_clip_whole(p->c), 1);
    pt_bg_layers(p, cs->bg, cs->nbg, b, cs, &g, &all, false);
    pt_set_space(p, MAT_ID);
}

/**
 * Draw the outline or the auto focus ring of a box whose border box is r.
 * @param p (Painter*)
 * @param b (const Box*)
 * @param cs (const ComputedStyle*)
 * @param r (Rect)
 * @return (void)
 */
void pt_outline(Painter* p, const Box* b, const ComputedStyle* cs, Rect r) {
    f32 w   = edge(cs->outline_w, p->snap.kx),
        off = cs->outline_off == -INFINITY ? cs->outline_s == 1 ? -1 : -w : cs->outline_off,
        rad[BOX_CORNERS];
    if (!cs->outline_s || w <= 0 || (cs->outline_s > 1 && !pt_seen(cs->outline_c)))
        return;
    r = pt_snap(p, r);
    if (pt_bshape_outline(p, b, cs, r, w, off))
        return;
    bool round = box_radii(cs, r.w, r.h, rad);
    if (cs->outline_s == 1 && round && box_shaped(rad)) {
        const Paint c = paint_color(pt_focus_color(cs));
        Path q        = {0};
        for (int i = -1; i < 2; i += 2) {
            const f32 by = (f32)i - off;
            box_path(&q, r, rad, (f32[4]){by, by, by, by});
        }
        canvas_fill_path(p->c, &q, true, &c);
        path_free(&q);
        return;
    }
    if (cs->outline_s == 1) {
        paint_focus_ring(p->c, pt_grow(r, off), round ? rad : NULL, cs);
        return;
    }
    const f32 d = off + w, dx = MAX(d, w - r.w / 2), dy = MAX(d, w - r.h / 2);
    const Rect o     = {r.x - dx, r.y - dy, r.w + 2 * dx, r.h + 2 * dy};
    const Color c[4] = {cs->outline_c, cs->outline_c, cs->outline_c, cs->outline_c};
    const u8 st[4]   = {cs->outline_s, cs->outline_s, cs->outline_s, cs->outline_s};
    if (round && box_shaped(rad)) {
        pt_ring_out(p, o, rad, (f32[4]){w, w, w, w}, st, c, dx, dy);
        return;
    }
    for (int i = 0; i < 8; i++)
        rad[i] = round && rad[i] > 0 ? MAX(0, rad[i] + d) : 0;
    pt_ring(p, o, rad, (f32[4]){w, w, w, w}, st, c);
}

/**
 * Paint the content of a replaced element (image, <svg>, hook) clipped to its box.
 * @param p (Painter*)
 * @param b (const Box*)
 * @param g (const BoxGeom*)
 * @return (void)
 */
void pt_replaced(Painter* p, const Box* b, const BoxGeom* g) {
    Rect r = pt_snap(p, pt_con(g));
    if (rect_empty(r))
        return;
    const ComputedStyle* cs = b->cs;
    Element* e              = b->pseudo ? NULL : as_el(b->node);
    canvas_save(p->c);
    const bool own = e && !b->anonymous, all = !own || cs->contain & 16,
               cx = all || cs->overflow_x != OVF_VISIBLE, cy = all || cs->overflow_y != OVF_VISIBLE;
    if (cx || cy) {
        Rect k    = own ? pt_snap(p, pt_at(pt_clip_rect(b, cx, cy), g->x, g->y)) : r;
        Path edge = {0};
        if (cx && cy && pt_bshape_edge(p, b, g->border, true, &edge)) {
            if (edge.pts.n)
                canvas_clip_path(p->c, &edge, false);
            else
                canvas_clip_rect(p->c, (Rect){0});
            path_free(&edge);
        } else if (g->round && cx && cy) {
            const Rect o = g->border;
            Path q       = {0};
            box_path(&q, o, g->rad,
                     (f32[4]){k.y - o.y, o.x + o.w - k.x - k.w, o.y + o.h - k.y - k.h, k.x - o.x});
            canvas_clip_path(p->c, &q, false);
            path_free(&q);
        } else
            canvas_clip_rect(p->c, k);
    }
    const CssImage* im = !b->node || b->anonymous || b->pseudo ? b->ext
                         : cs->content.n == 1 && cs->content.items[0].kind == CT_IMAGE
                             ? &cs->content.items[0].img
                             : NULL;
    if (im)
        pt_draw_css_image(p, im, r, cs->image_rendering == 0);
    else if (e && el_is_svg(&e->n, T_svg)) {
        SvgEnv env   = p->env;
        const f32 z  = cs->zoom > 0 ? cs->zoom : 1;
        env.viewport = (Rect){r.x / z, r.y / z, r.w / z, r.h / z};
        env.clipped  = true;
        if (z != 1)
            canvas_concat(p->c, (Mat){z, 0, 0, z, 0, 0});
        canvas_tone_ink(p->c, env.viewport);
        svg_paint_env(e, &env, p->c);
    } else if (e && p->h && p->h->replaced)
        p->h->replaced(p->h->ud, e, p->c, r);
    canvas_restore(p->c);
}
