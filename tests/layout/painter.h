#ifndef LAYOUT_TEST_PAINTER_H
#define LAYOUT_TEST_PAINTER_H
#include "page.h"

static void (*pt_more_image)(Page* p, Str url, Canvas* c, Rect dst);

typedef struct Painter {
    Page* pg;
    Canvas* c;
    Box* canvas_bg;
    int depth;
} Painter;

/**
 * Round the edges of a rectangle to whole pixels.
 * @param r (Rect)
 * @return (Rect)
 */
static Rect pt_snap(Rect r) {
    f32 x = floorf(r.x + .5f), y = floorf(r.y + .5f);
    return (Rect){x, y, floorf(r.x + r.w + .5f) - x, floorf(r.y + r.h + .5f) - y};
}

/**
 * Tell whether a box is a flex or grid item.
 * @param b (const Box*)
 * @return (bool)
 */
static bool pt_item(const Box* b) {
    return b->parent && (b->parent->kind == BOX_FLEX || b->parent->kind == BOX_GRID);
}

/**
 * Tell whether a box makes a stacking context.
 * @param b (const Box*)
 * @return (bool)
 */
static bool pt_ctx(const Box* b) {
    const ComputedStyle* s = b->cs;
    if (b->anonymous || b->kind == BOX_TEXT || b->kind == BOX_BR)
        return false;
    return ((s->position != POS_STATIC || pt_item(b)) && !s->z_auto) || s->position == POS_FIXED ||
           s->position == POS_STICKY || s->opacity < 1 || s->ntransform || s->nfilter ||
           s->isolation || s->contain & 24 || s->will_change || s->mix_blend ||
           s->indiv_transform[0] || s->indiv_transform[1] || s->indiv_transform[2];
}

/**
 * Tell whether a box is painted as a layer: positioned or a stacking context.
 * @param b (const Box*)
 * @return (bool)
 */
static bool pt_layered(const Box* b) {
    return !b->anonymous && b->kind != BOX_TEXT && b->kind != BOX_BR && b->kind != BOX_TABLE &&
           (b->cs->position != POS_STATIC || pt_ctx(b));
}

/**
 * Return the nearest ancestor that is not an inline box.
 * @param b (Box*)
 * @return (Box*)
 */
static Box* pt_block(Box* b) {
    do
        b = b->parent;
    while (b && b->kind == BOX_INLINE);
    return b;
}

/**
 * Clips of the overflow ancestors in the containing block chain.
 * @param p (Painter*)
 * @param b (Box*)
 * @param own (bool)
 * @return (void)
 */
static void pt_clip(Painter* p, Box* b, bool own) {
    for (Box* q                          = own      ? b
                                           : b->oof ? b->cb
                                                    : b->parent;
         q && q->kind != BOX_VIEWPORT; q = q->oof ? q->cb : q->parent) {
        if (q->kind == BOX_INLINE || q->kind == BOX_TEXT || q->kind == BOX_TABLE_WRAPPER ||
            q->kind == BOX_TABLE_SECTION || q->kind == BOX_TABLE_ROW)
            continue;
        const ComputedStyle* s = q->cs;
        bool x = s->overflow_x != OVF_VISIBLE, y = s->overflow_y != OVF_VISIBLE;
        if (!x && !y && !(s->contain & 16))
            continue;
        if (el_is(q->node, T_html) ||
            (el_is(q->node, T_body) && q->parent->cs->overflow_x == OVF_VISIBLE))
            continue;
        Rect r = box_page_rect(q, true), i = box_padding_rect(q);
        i.x += r.x;
        i.y += r.y;
        if (!x && !(s->contain & 16)) {
            i.x = -1e6f;
            i.w = 2e6f;
        }
        if (!y && !(s->contain & 16)) {
            i.y = -1e6f;
            i.h = 2e6f;
        }
        canvas_clip_rect(p->c, pt_snap(i));
    }
}

/**
 * A linear gradient as a w by h picture.
 * @param g (const CssImage*)
 * @param w (f32)
 * @param h (f32)
 * @return (Surface*)
 */
static Surface* pt_gradient(const CssImage* g, f32 w, f32 h) {
    int iw = (int)ceilf(w), ih = (int)ceilf(h), n = g->nstops;
    Surface* s = iw > 0 && ih > 0 && iw < 4000 && ih < 4000 && n ? surface_new(iw, ih) : NULL;
    if (!s)
        return NULL;
    f32 a = g->angle;
    if (g->to_corner)
        a = g->cx && g->cy ? atan2f((f32)g->cx * h, (f32)-g->cy * w) * 57.29578f
            : g->cx        ? (g->cx > 0 ? 90 : 270)
            : g->cy > 0    ? 180
                           : 0;
    f32 sn = sinf(a / 57.29578f), cs = cosf(a / 57.29578f), len = fabsf(w * sn) + fabsf(h * cs),
        at       = 0;
    GradStop* st = xcalloc((size_t)n, sizeof *st);
    for (int i = 0; i < n; i++) {
        bool given = g->stops[i].has_pos;
        st[i]      = (GradStop){given        ? len_resolve(g->stops[i].pos, len) / len
                                : i == n - 1 ? 1
                                             : NAN,
                           g->stops[i].c};
        if (!i && !given)
            st[i].pos = 0;
        if (!isnan(st[i].pos))
            at = st[i].pos = MAX(st[i].pos, at);
    }
    for (int i = 1; i < n; i++)
        if (isnan(st[i].pos)) {
            int j = i;
            while (isnan(st[j].pos))
                j++;
            for (int k = i; k < j; k++)
                st[k].pos = st[i - 1].pos +
                            (st[j].pos - st[i - 1].pos) * (f32)(k - i + 1) / (f32)(j - i + 1);
        }
    Paint pt  = {.kind   = PAINT_LINEAR,
                 .p0     = {w / 2 - sn * len / 2, h / 2 + cs * len / 2},
                 .p1     = {w / 2 + sn * len / 2, h / 2 - cs * len / 2},
                 .stops  = st,
                 .nstops = n,
                 .repeat = g->repeat,
                 .xf     = MAT_ID};
    Canvas* c = canvas_new(s);
    canvas_fill_rect(c, (Rect){0, 0, w, h}, &pt);
    canvas_free(c);
    free(st);
    return s;
}

/**
 * Paint the background layers of a style, last layer first.
 * @param p (Painter*)
 * @param s (const ComputedStyle*)
 * @param border (Rect)
 * @param pad (Rect)
 * @param content (Rect)
 * @return (void)
 */
static void pt_bg_images(Painter* p, const ComputedStyle* s, Rect border, Rect pad, Rect content) {
    for (int i = s->nbg; i-- > 0;) {
        const BgLayer* l = &s->bg[i];
        bool grad        = l->img.kind == IMG_LINEAR;
        Image* im        = l->img.kind == IMG_URL ? page_image(p->pg, l->img.url) : NULL;
        if (!grad && (!im || !im->nframes))
            continue;
        Rect o    = l->attach == 1   ? (Rect){0, 0, p->pg->vw, p->pg->vh}
                    : l->origin == 0 ? border
                    : l->origin == 2 ? content
                                     : pad,
             clip = l->clip == 0   ? border
                    : l->clip == 2 ? content
                                   : pad;
        f32 w = grad ? o.w : (f32)im->w, h = grad ? o.h : (f32)im->h;
        if (l->size_kw && !grad) {
            f32 k = l->size_kw == 1 ? MAX(o.w / w, o.h / h) : MIN(o.w / w, o.h / h);
            w *= k;
            h *= k;
        } else {
            bool aw = len_is_auto(l->size_w), ah = len_is_auto(l->size_h);
            f32 nw = aw ? w : len_resolve(l->size_w, o.w),
                nh = ah ? h : len_resolve(l->size_h, o.h);
            if (grad) {
            } else if (aw && !ah)
                nw = nh * w / h;
            else if (ah && !aw)
                nh = nw * h / w;
            w = nw;
            h = nh;
        }
        if (!(w > 0 && h > 0))
            continue;
        f32 x = o.x + len_resolve(l->pos_x, o.w - w), y = o.y + len_resolve(l->pos_y, o.h - h);
        Surface* gs = grad ? pt_gradient(&l->img, w, h) : NULL;
        if (grad && !gs)
            continue;
        f32 iw = grad ? w : (f32)im->w, ih = grad ? h : (f32)im->h;
        Paint pt = {.kind   = PAINT_IMAGE,
                    .image  = grad ? gs : im->frames[0].s,
                    .tile_x = l->repeat_x != 1,
                    .tile_y = l->repeat_y != 1,
                    .smooth = !grad,
                    .xf     = {w / iw, 0, 0, h / ih, floorf(x + .5f), floorf(y + .5f)}};
        Rect r   = clip;
        if (!pt.tile_x)
            r = rect_intersect(r, (Rect){pt.xf.e, -1e6f, w, 2e6f});
        if (!pt.tile_y)
            r = rect_intersect(r, (Rect){-1e6f, pt.xf.f, 2e6f, h});
        canvas_fill_rect(p->c, r, &pt);
        surface_free(gs);
    }
}

/**
 * Paint background and borders of a box; left and right say which side borders are there.
 * @param p (Painter*)
 * @param b (const Box*)
 * @param s (const ComputedStyle*)
 * @param r (Rect)
 * @param bg (bool)
 * @param left (bool)
 * @param right (bool)
 * @return (void)
 */
static void pt_decor(Painter* p, const Box* b, const ComputedStyle* s, Rect r, bool bg, bool left,
                     bool right) {
    r            = pt_snap(r);
    const f32 bl = left ? b->bl : 0, br = right ? b->br : 0;
    Rect pad = {r.x + bl, r.y + b->bt, r.w - bl - br, r.h - b->bt - b->bb},
         con = {pad.x + b->pl, pad.y + b->pt, pad.w - b->pl - b->pr, pad.h - b->pt - b->pb};
    if (bg) {
        Rect fill = s->nbg && s->bg[s->nbg - 1].clip ? s->bg[s->nbg - 1].clip == 2 ? con : pad : r;
        Paint c   = paint_color(s->bg_color);
        if (c.color.a > 0)
            canvas_fill_rect(p->c, fill, &c);
        pt_bg_images(p, s, r, pad, con);
    }
    if ((b->kind == BOX_TABLE || b->kind == BOX_TABLE_CELL) && b->cs->border_collapse)
        return;
    const f32 w[4] = {b->bt, br, b->bb, bl};
    bool same      = true;
    for (int i = 0, k = -1; i < 4; i++)
        if (w[i] > 0) {
            if (k >= 0)
                same &= !memcmp(&s->border_c[i], &s->border_c[k], sizeof(Color)) &&
                        s->border_s[i] == s->border_s[k];
            k = i;
        }
    Point o[4]  = {{r.x, r.y}, {r.x + r.w, r.y}, {r.x + r.w, r.y + r.h}, {r.x, r.y + r.h}};
    Point in[4] = {{r.x + bl, r.y + b->bt},
                   {r.x + r.w - br, r.y + b->bt},
                   {r.x + r.w - br, r.y + r.h - b->bb},
                   {r.x + bl, r.y + r.h - b->bb}};
    for (int i = 0; i < 4; i++) {
        if (w[i] <= 0 || s->border_s[i] < BS_DOTTED)
            continue;
        Color col = s->border_c[i];
        Paint c   = paint_color(col);
        if (same) {
            Rect e = i == 0   ? (Rect){r.x, r.y, r.w, w[0]}
                     : i == 1 ? (Rect){r.x + r.w - w[1], r.y + w[0], w[1], r.h - w[0] - w[2]}
                     : i == 2 ? (Rect){r.x, r.y + r.h - w[2], r.w, w[2]}
                              : (Rect){r.x, r.y + w[0], w[3], r.h - w[0] - w[2]};
            canvas_fill_rect(p->c, e, &c);
            continue;
        }
        Path q = {0};
        path_move(&q, o[i].x, o[i].y);
        path_line(&q, o[(i + 1) % 4].x, o[(i + 1) % 4].y);
        path_line(&q, in[(i + 1) % 4].x, in[(i + 1) % 4].y);
        path_line(&q, in[i].x, in[i].y);
        path_close(&q);
        canvas_fill_path(p->c, &q, false, &c);
        path_free(&q);
    }
}

/**
 * Paint a solid outline around r.
 * @param p (Painter*)
 * @param s (const ComputedStyle*)
 * @param r (Rect)
 * @return (void)
 */
static void pt_outline(Painter* p, const ComputedStyle* s, Rect r) {
    if (s->outline_s < BS_DOTTED || s->outline_w <= 0)
        return;
    r     = pt_snap(r);
    f32 w = s->outline_w, o = s->outline_off + w;
    Paint c = paint_color(s->outline_c);
    r       = (Rect){r.x - o, r.y - o, r.w + 2 * o, r.h + 2 * o};
    canvas_fill_rect(p->c, (Rect){r.x, r.y, r.w, w}, &c);
    canvas_fill_rect(p->c, (Rect){r.x, r.y + r.h - w, r.w, w}, &c);
    canvas_fill_rect(p->c, (Rect){r.x, r.y, w, r.h}, &c);
    canvas_fill_rect(p->c, (Rect){r.x + r.w - w, r.y, w, r.h}, &c);
}

static void pt_in_cells(Painter* p, Box* b, const Box* in);
static void pt_columns(Painter* p, Box* t);

/**
 * Paint a box's own decorations, and its image when it is replaced.
 * @param p (Painter*)
 * @param b (Box*)
 * @return (void)
 */
static void pt_box(Painter* p, Box* b) {
    bool gen = b->is_replaced && !b->node;
    if ((b->anonymous && !gen && b->kind != BOX_TABLE) || b->cs->visibility != VIS_VISIBLE ||
        b->kind == BOX_TABLE_WRAPPER || b->kind == BOX_VIEWPORT || b->kind == BOX_TEXT ||
        b->kind == BOX_INLINE || b->kind == BOX_BR)
        return;
    if (b->kind == BOX_TABLE_CELL && b->cs->empty_cells == 1 && !b->cs->border_collapse &&
        !b->first)
        return;
    Rect r = box_page_rect(b, true);
    if (b->kind == BOX_TABLE_COL)
        return;
    canvas_save(p->c);
    pt_clip(p, b, false);
    if (b->kind == BOX_TABLE_ROW || b->kind == BOX_TABLE_SECTION)
        pt_in_cells(p, b, b);
    else if (b->slices) {
        for (int i = 0; i < b->slices->n; i++) {
            const BoxSlice* s = &b->slices->s[i];
            canvas_save(p->c);
            canvas_clip_rect(
                p->c, pt_snap((Rect){s->clip.x + r.x, s->clip.y + r.y, s->clip.w, s->clip.h}));
            pt_decor(p, b, b->cs, (Rect){s->full.x + r.x, s->full.y + r.y, s->full.w, s->full.h},
                     b != p->canvas_bg, true, true);
            canvas_restore(p->c);
        }
    } else
        pt_decor(p, b, b->cs, r, b != p->canvas_bg, true, true);
    if (b->kind == BOX_BLOCK && b->ext) {
        const ColumnRules* m = b->ext;
        Paint c              = paint_color(b->cs->col_rule_c);
        for (int i = 0; i < m->n; i++)
            canvas_fill_rect(
                p->c, pt_snap((Rect){m->r[i].x + r.x, m->r[i].y + r.y, m->r[i].w, m->r[i].h}), &c);
    }
    if (b->kind == BOX_TABLE)
        pt_columns(p, b);
    pt_outline(p, b->cs, r);
    const CssImage* ci =
        gen ? b->ext
        : b->is_replaced && b->cs->content.n == 1 && b->cs->content.items[0].kind == CT_IMAGE
            ? &b->cs->content.items[0].img
            : NULL;
    if (ci && ci->kind == IMG_LINEAR) {
        Rect k     = box_content_rect(b);
        Surface* g = pt_gradient(ci, k.w, k.h);
        if (g)
            canvas_draw_image(p->c, g, (Rect){0, 0, (f32)g->w, (f32)g->h},
                              pt_snap((Rect){r.x + k.x, r.y + k.y, k.w, k.h}), false);
        surface_free(g);
    } else if (gen || el_is(b->node, T_img)) {
        Image* im = gen              ? ((CssImage*)b->ext)->res
                    : b->is_replaced ? page_image(p->pg, el_get((Element*)b->node, A_src))
                                     : NULL;
        Rect k    = box_content_rect(b);
        if (im && im->nframes)
            canvas_draw_image(p->c, im->frames[0].s, (Rect){0, 0, (f32)im->w, (f32)im->h},
                              pt_snap((Rect){r.x + k.x, r.y + k.y, k.w, k.h}), true);
        else if (pt_more_image && !gen && b->is_replaced)
            pt_more_image(p->pg, el_get((Element*)b->node, A_src), p->c,
                          pt_snap((Rect){r.x + k.x, r.y + k.y, k.w, k.h}));
    }
    canvas_restore(p->c);
}

/**
 * Backgrounds of rows, row groups and columns show in the cells only.
 * @param p (Painter*)
 * @param b (Box*)
 * @param in (const Box*)
 * @return (void)
 */
static void pt_in_cells(Painter* p, Box* b, const Box* in) {
    Rect r = box_page_rect(b, true);
    for (Box* c = in->first; c; c = c->next) {
        if (c->kind == BOX_TABLE_ROW) {
            pt_in_cells(p, b, c);
            continue;
        }
        if (c->kind != BOX_TABLE_CELL ||
            (c->cs->empty_cells == 1 && !c->cs->border_collapse && !c->first))
            continue;
        canvas_save(p->c);
        canvas_clip_rect(p->c, pt_snap(box_page_rect(c, true)));
        pt_decor(p, b, b->cs, r, true, true, true);
        canvas_restore(p->c);
    }
}

/**
 * Paint column group and column backgrounds behind each cell of a table.
 * @param p (Painter*)
 * @param t (Box*)
 * @return (void)
 */
static void pt_columns(Painter* p, Box* t) {
    const TableParts* m = t->ext;
    for (int i = 0; m && i < m->ncells; i++)
        for (int g = 1; g >= 0; g--) {
            Box *c = (Box*)(uintptr_t)m->cells[i].cell, *q = (Box*)(uintptr_t)m->cells[i].col;
            if (g && (q = q->parent)->kind != BOX_TABLE_COL)
                continue;
            if (q->cs->visibility != VIS_VISIBLE ||
                (c->cs->empty_cells == 1 && !c->cs->border_collapse && !c->first))
                continue;
            canvas_save(p->c);
            canvas_clip_rect(p->c, pt_snap(box_page_rect(c, true)));
            pt_decor(p, q, q->cs, box_page_rect(q, true), true, true, true);
            canvas_restore(p->c);
        }
}

/**
 * Paint the collapsed borders of a table.
 * @param p (Painter*)
 * @param t (Box*)
 * @return (void)
 */
static void pt_edges(Painter* p, Box* t) {
    const TableParts* m = t->ext;
    Rect o              = box_page_rect(t, true);
    for (int i = 0; m && i < m->nedges; i++) {
        const TableEdge* e = &m->edges[i];
        Paint c            = paint_color(e->from->cs->border_c[e->side]);
        canvas_save(p->c);
        pt_clip(p, t, false);
        if (e->from->cs->visibility == VIS_VISIBLE)
            canvas_fill_rect(p->c, pt_snap((Rect){e->r.x + o.x, e->r.y + o.y, e->r.w, e->r.h}), &c);
        canvas_restore(p->c);
    }
}

/**
 * Paint a text fragment with its decorations; Ahem glyphs are drawn as sharp rectangles.
 * @param p (Painter*)
 * @param f (const Frag*)
 * @param at (Rect)
 * @param ox (f32)
 * @param oy (f32)
 * @param vertical (bool)
 * @return (void)
 */
static void pt_text(Painter* p, const Frag* f, Rect at, f32 ox, f32 oy, bool vertical) {
    const ComputedStyle* s = f->cs ? f->cs : f->box->cs;
    if (s->visibility != VIS_VISIBLE || !f->run)
        return;
    Paint c         = paint_color(s->text_fill_current ? s->color : s->text_fill);
    VEC(GlyphPos) g = {0};
    f32 x           = 0;
    for (int i = 0; i < f->run->n; i++) {
        ShapedGlyph* q = &f->run->g[i];
        vec_push(&g, (GlyphPos){q->gid, x + q->dx, q->dy});
        x += q->adv;
    }
    f32 bl = floorf(f->baseline + (vertical ? ox : oy) + .5f);
    canvas_save(p->c);
    canvas_concat(p->c,
                  vertical ? (Mat){0, 1, -1, 0, bl, at.y + oy} : (Mat){1, 0, 0, 1, at.x + ox, bl});
    if (str_eq(font_family(f->run->font), S("Ahem"))) {
        Mat m = canvas_transform(p->c);
        canvas_save(p->c);
        canvas_set_transform(p->c, MAT_ID);
        for (size_t i = 0; i < g.n; i++) {
            Path q = {0};
            if (!gfx_glyph_source()->outline(f->run->font, g.p[i].gid, &q) || !q.pts.n)
                continue;
            Rect r = path_bounds(&q);
            f32 z  = f->run->size;
            canvas_fill_rect(p->c,
                             pt_snap(mat_rect(m, (Rect){g.p[i].x + r.x * z, g.p[i].y + r.y * z,
                                                        r.w * z, r.h * z})),
                             &c);
            path_free(&q);
        }
        canvas_restore(p->c);
    } else
        canvas_draw_glyphs(p->c, f->run->font, f->run->size, g.p, (int)g.n, &c, f->run->synth_bold,
                           f->run->synth_skew);
    for (const Box* q = f->box; q; q = q->parent) {
        const ComputedStyle* d = q->kind == BOX_TEXT ? NULL : q->cs;
        if (d && !q->anonymous && d->deco_line) {
            Paint dc = paint_color(d->deco_color);
            f32 t    = MAX(1, floorf(d->font_size / 16));
            if (d->deco_line & 1)
                canvas_fill_rect(p->c, (Rect){0, t, at.w, t}, &dc);
            if (d->deco_line & 2)
                canvas_fill_rect(p->c, (Rect){0, floorf(-.8f * d->font_size), at.w, t}, &dc);
            if (d->deco_line & 4)
                canvas_fill_rect(p->c, (Rect){0, floorf(-.3f * d->font_size), at.w, t}, &dc);
        }
        if (q->oof || q->is_float ||
            (q->is_inline_level && q->kind != BOX_INLINE && q->kind != BOX_TEXT))
            break;
    }
    canvas_restore(p->c);
    vec_free(&g);
}

static void pt_stack(Painter* p, Box* b, bool real);
static void pt_inline_phase(Painter* p, Box* b);
typedef VEC(Box*) Boxes;

/**
 * Paint the line fragments of a block, or only those of one positioned inline box.
 * @param p (Painter*)
 * @param b (Box*)
 * @param only (const Box*)
 * @return (void)
 */
static void pt_lines(Painter* p, Box* b, const Box* only) {
    if (!b->nfrags)
        return;
    Rect r = box_page_rect(b, true);
    f32 ox = r.x - (box_is_scroller(b) ? b->scroll_x : 0),
        oy = r.y - (box_is_scroller(b) ? b->scroll_y : 0);
    for (int i = 0; i < b->nfrags; i++) {
        const Frag* f = &b->frags[i];
        Box* in       = f->box;
        if (f->kind == FRAG_INLINE && f->box == b && only)
            continue;
        while (in != b && in != only && !(in != f->box && pt_layered(in))) {
            if (in == f->box && f->kind == FRAG_INLINE && pt_layered(in))
                break;
            in = in->parent;
            if (!in)
                break;
        }
        if (f->kind == FRAG_ATOMIC && f->box != b && pt_layered(f->box))
            continue;
        if (only ? in != only : in != b)
            continue;
        if (f->kind == FRAG_ATOMIC) {
            pt_stack(p, f->box, false);
            continue;
        }
        if (f->kind == FRAG_BLOCK) {
            if (!pt_layered(f->box) && !f->box->is_float)
                pt_inline_phase(p, f->box);
            continue;
        }
        canvas_save(p->c);
        pt_clip(p, b, true);
        if (f->kind == FRAG_INLINE && f->box == b && f->cs) {
            Paint bg = paint_color(f->cs->bg_color);
            if (bg.color.a > 0)
                canvas_fill_rect(p->c, pt_snap((Rect){f->r.x + ox, f->r.y + oy, f->r.w, f->r.h}),
                                 &bg);
        } else if (f->kind == FRAG_INLINE && f->box != b && f->box->cs->visibility == VIS_VISIBLE) {
            Rect q   = {f->r.x + ox, f->r.y + oy, f->r.w, f->r.h};
            bool rtl = f->box->cs->direction == 1;
            pt_decor(p, f->box, f->cs ? f->cs : f->box->cs, q, true, rtl ? f->last : f->first,
                     rtl ? f->first : f->last);
            pt_outline(p, f->box->cs, q);
        } else if (f->kind == FRAG_TEXT || f->kind == FRAG_ELLIPSIS)
            pt_text(p, f, f->r, ox, oy, b->cs->writing_mode != 0);
        canvas_restore(p->c);
    }
}

/**
 * Return the next box below root in tree order, skipping children unless into.
 * @param b (Box*)
 * @param root (Box*)
 * @param into (bool)
 * @return (Box*)
 */
static Box* pt_next(Box* b, Box* root, bool into) {
    if (into && b->first)
        return b->first;
    while (b != root && !b->next)
        b = b->parent;
    return b == root ? NULL : b->next;
}

/**
 * Tell whether a box is painted as if it were a stacking context of its own.
 * @param b (const Box*)
 * @return (bool)
 */
static bool pt_atomic(const Box* b) {
    return (pt_item(b) && !b->oof) ||
           (b->is_inline_level && b->kind != BOX_INLINE && b->kind != BOX_TEXT &&
            b->kind != BOX_BR && !b->oof && !b->is_float);
}

/**
 * Paint the lines and replaced boxes below b that belong to its layer.
 * @param p (Painter*)
 * @param b (Box*)
 * @return (void)
 */
static void pt_inline_phase(Painter* p, Box* b) {
    pt_lines(p, b, NULL);
    for (Box* q = b->first; q; q = pt_next(q, b, false)) {
        if (pt_item(q) && !pt_layered(q)) {
            pt_stack(p, q, false);
            continue;
        }
        if ((b->nfrags && q->kind != BOX_MARKER) || pt_layered(q) || q->is_float || pt_atomic(q))
            continue;
        if (q->is_replaced)
            pt_box(p, q);
        pt_inline_phase(p, q);
    }
}

/**
 * real: b is a stacking context; otherwise positioned descendants belong to an outer one (they are
 * collected there).
 * @param p (Painter*)
 * @param b (Box*)
 * @param real (bool)
 * @return (void)
 */
static void pt_stack(Painter* p, Box* b, bool real) {
    if (p->depth > 200)
        return;
    p->depth++;
    Boxes z = {0};
    if (real)
        for (Box* q = b->first; q;) {
            bool l = pt_layered(q);
            if (l)
                vec_push(&z, q);
            q = pt_next(q, b, !(l && pt_ctx(q)));
        }
#define Z(q) (pt_ctx(q) && !(q)->cs->z_auto ? (q)->cs->z_index : 0)
    for (size_t i = 1; i < z.n; i++)
        for (size_t k = i; k > 0 && Z(z.p[k]) < Z(z.p[k - 1]); k--) {
            Box* t     = z.p[k];
            z.p[k]     = z.p[k - 1];
            z.p[k - 1] = t;
        }
    pt_box(p, b);
    size_t i = 0;
    for (; i < z.n && Z(z.p[i]) < 0; i++)
        pt_stack(p, z.p[i], true);
#undef Z
#define EACH(q)                                                                                    \
    for (Box* q = b->first; q; q = pt_next(q, b, !pt_layered(q) && !q->is_float && !pt_atomic(q)))
    if (b->kind != BOX_INLINE) {
        Boxes open = {0};
        EACH(q) {
            for (const Box* a; open.n; pt_edges(p, vec_pop(&open))) {
                for (a = q; a && a != vec_last(&open); a = a->parent) {
                }
                if (a)
                    break;
            }
            if (pt_layered(q) || q->is_float || pt_atomic(q))
                continue;
            pt_box(p, q);
            if (q->kind == BOX_TABLE)
                vec_push(&open, q);
        }
        while (open.n)
            pt_edges(p, vec_pop(&open));
        vec_free(&open);
        EACH(q) if (!pt_layered(q) && q->is_float) pt_stack(p, q, false);
        pt_inline_phase(p, b);
    } else {
        EACH(q) if (!pt_layered(q) && !pt_atomic(q) && !q->is_float) pt_box(p, q);
        EACH(q) if (!pt_layered(q) && q->is_float) pt_stack(p, q, false);
        Box* k = pt_block(b);
        if (k)
            pt_lines(p, k, b);
    }
#undef EACH
    for (; i < z.n; i++)
        pt_stack(p, z.p[i], pt_ctx(z.p[i]));
    vec_free(&z);
    p->depth--;
}

/**
 * Children of flex and grid containers paint in order-modified document order: the boxes are put in
 * that order for good.
 * @param root (Box*)
 * @return (void)
 */
static void pt_reorder(Box* root) {
    for (Box* b = root; b; b = pt_next(b, root, true)) {
        if (b->kind != BOX_FLEX && b->kind != BOX_GRID)
            continue;
        for (Box *c = b->first, *nx; c; c = nx) {
            nx      = c->next;
            Box* at = c->prev;
#define ORDER(q) ((q)->oof || (q)->anonymous ? 0 : (q)->cs->order)
            while (at && ORDER(at) > ORDER(c))
                at = at->prev;
#undef ORDER
            if (at == c->prev)
                continue;
            c->prev->next = c->next;
            if (c->next)
                c->next->prev = c->prev;
            else
                b->last = c->prev;
            c->prev       = at;
            c->next       = at ? at->next : b->first;
            c->next->prev = c;
            if (at)
                at->next = c;
            else
                b->first = c;
        }
    }
}

/**
 * Paint a page at viewport size, canvas background first; the caller frees the surface.
 * @param pg (Page*)
 * @return (Surface*)
 */
static Surface* page_paint(Page* pg) {
    pt_reorder(layout_root(pg->l));
    Surface* s = surface_new((int)pg->vw, (int)pg->vh);
    Painter p  = {.pg = pg, .c = canvas_new(s)};
    canvas_clear(p.c, (Color){1, 1, 1, 1});
    Box* root     = layout_root(pg->l);
    Element *html = doc_element(pg->doc), *body = doc_body(pg->doc);
    Box *h = html ? box_of(&html->n) : NULL, *b = body ? box_of(&body->n) : NULL;
    if (h) {
        p.canvas_bg = h;
        if (h->cs->bg_color.a == 0 && !h->cs->nbg && b)
            p.canvas_bg = b;
        Paint c = paint_color(p.canvas_bg->cs->bg_color);
        if (c.color.a > 0)
            canvas_fill_rect(p.c, (Rect){0, 0, pg->vw, pg->vh}, &c);
        Rect r     = box_page_rect(h, true);
        BgLayer* l = (BgLayer*)(uintptr_t)p.canvas_bg->cs->bg;
        if (l) {
            ComputedStyle t = *p.canvas_bg->cs;
            BgLayer* m      = xmalloc(sizeof *m * (size_t)t.nbg);
            memcpy(m, l, sizeof *m * (size_t)t.nbg);
            t.bg = m;
            canvas_save(p.c);
            for (int i = 0; i < t.nbg; i++)
                m[i].clip = 0, m[i].origin = 1;
            Rect all = {0, 0, pg->vw, pg->vh};
            pt_bg_images(&p, &t, all, r, r);
            canvas_restore(p.c);
            free(m);
        }
    }
    pt_stack(&p, root, true);
    canvas_free(p.c);
    return s;
}
#endif
