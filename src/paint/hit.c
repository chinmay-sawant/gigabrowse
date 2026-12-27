#include "internal.h"

typedef struct HitTest {
    PTree* t;
    Layout* l;
    f32 px, py, vsx, vsy;
    const Box* root;
    const Layer* plane;
    Hit out;
    SvgEnv env;
    void (*all)(void*, Element*);
    void* ud;
    VEC(Element*) seen;
    int depth;
    Element* svg;
} HitTest;

enum { MAX_NESTED = 400 };

/**
 * Tell whether a point is in r; the right and bottom edges are outside.
 * @param r (Rect)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool in_rect(Rect r, f32 x, f32 y) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

/**
 * Tell whether a point is in the rounded box r after moving its sides inwards by in.
 * @param r (Rect)
 * @param rad (const f32[BOX_CORNERS])
 * @param in (const f32[4])
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool in_rounded(Rect r, const f32 rad[BOX_CORNERS], const f32 in[4], f32 x, f32 y) {
    if (!in_rect((Rect){r.x + in[3], r.y + in[0], r.w - in[1] - in[3], r.h - in[0] - in[2]}, x, y))
        return false;
    Path q = {0};
    box_path(&q, r, rad, in);
    const bool hit = path_contains(&q, x, y, false);
    path_free(&q);
    return hit;
}

/**
 * Tell whether a point relative to b is in its border box, corners and border-shape respected.
 * @param b (const Box*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool in_border_box(const Box* b, f32 x, f32 y) {
    f32 rad[BOX_CORNERS];
    if (b->cs->border_shape) {
        Path q = {0};
        if (pt_bshape_edge(NULL, b, (Rect){0, 0, b->w, b->h}, false, &q)) {
            const bool hit = path_contains(&q, x, y, false);
            path_free(&q);
            return hit;
        }
    }
    return in_rect((Rect){0, 0, b->w, b->h}, x, y) &&
           (!pt_radii(b, rad) || in_rounded((Rect){0, 0, b->w, b->h}, rad, (f32[4]){0}, x, y));
}

/**
 * Tell whether b lets its content show at a point relative to it.
 * @param b (const Box*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool in_clip(const Box* b, f32 x, f32 y) {
    bool cx, cy;
    f32 rad[BOX_CORNERS];
    if (!pt_used_overflow(b, &cx, &cy))
        return true;
    Rect r = pt_clip_rect(b, cx, cy);
    if (cx && cy && b->cs->border_shape) {
        Path q = {0};
        if (pt_bshape_clip(NULL, b, (Rect){0, 0, b->w, b->h}, &q)) {
            const bool hit = path_contains(&q, x, y, false);
            path_free(&q);
            return hit;
        }
    }
    if (!cx || !cy || !pt_radii(b, rad))
        return in_rect(r, x, y);
    return in_rect(r, x, y) &&
           in_rounded((Rect){0, 0, b->w, b->h}, rad,
                      (f32[4]){r.y, b->w - r.x - r.w, b->h - r.y - r.h, r.x}, x, y);
}

/**
 * Tell whether a clip and all around it let the point through; answers are kept for this test.
 * @param h (HitTest*)
 * @param c (PClip*)
 * @return (bool)
 */
static bool clips_pass(HitTest* h, PClip* c) {
    if (!c || !pt_within(h->t, c->b, h->root))
        return true;
    if (c->stamp == h->t->stamp)
        return c->pass;
    c->stamp = h->t->stamp;
    c->pass  = false;
    Mat inv;
    if (clips_pass(h, c->up) && mat_invert(pt_space(h->t, c->b, h->root, h->vsx, h->vsy), &inv)) {
        Point q = mat_apply(inv, h->px, h->py);
        c->pass = c->rect ? in_rect(c->r, q.x, q.y) : in_clip(c->b, q.x, q.y);
    }
    return c->pass;
}

/**
 * Something is under the point. true: that settles it.
 * @param h (HitTest*)
 * @param b (const Box*)
 * @param e (Element*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool report(HitTest* h, const Box* b, Element* e, f32 x, f32 y) {
    if (!e)
        for (const Box* q = b; q && !e; q = q->parent)
            if (!q->anonymous)
                e = as_el(q->node);
    if (!e || b->cs->pointer_events_none || !pt_visible(b))
        return false;
    if (e->transition)
        e = as_el(h->t->html->node);
    if (h->all) {
        for (size_t i = h->seen.n; i-- > 0;)
            if (h->seen.p[i] == e)
                return false;
        vec_push(&h->seen, e);
        h->all(h->ud, e);
        return false;
    }
    h->out.node = &e->n;
    h->out.box  = (Box*)(uintptr_t)b;
    h->out.x    = x;
    h->out.y    = y;
    return true;
}

typedef bool Phase(HitTest* h, PBox* q, f32 x, f32 y);

/**
 * Run a phase on the content of q, moved by its scroll; false where q clips the point away.
 * @param h (HitTest*)
 * @param q (PBox*)
 * @param x (f32)
 * @param y (f32)
 * @param f (Phase*)
 * @return (bool)
 */
static bool inside(HitTest* h, PBox* q, f32 x, f32 y, Phase* f) {
    const Box* b = q->b;
    if (!(q->flags & PB_CLIPS))
        return f(h, q, x, y);
    return in_clip(b, x, y) && f(h, q, x + b->scroll_x, y + b->scroll_y);
}

/**
 * Tell whether b or its overflow can be under a point relative to it; inline boxes always can.
 * @param b (const Box*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool may_reach(const Box* b, f32 x, f32 y) {
    return in_rect(b->overflow, x, y) || in_rect((Rect){0, 0, b->w, b->h}, x, y) ||
           b->kind == BOX_INLINE;
}

/**
 * Report b when the point is in its border box and it is a box that takes hits itself.
 * @param h (HitTest*)
 * @param b (const Box*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool own_box(HitTest* h, const Box* b, f32 x, f32 y) {
    if (b->anonymous || b->kind == BOX_INLINE || b->kind == BOX_TEXT || b->kind == BOX_BR ||
        b->kind == BOX_TABLE_WRAPPER || b->kind == BOX_TABLE_ROW || b->kind == BOX_TABLE_SECTION ||
        b->kind == BOX_TABLE_COL || b->kind == BOX_VIEWPORT)
        return false;
    return in_border_box(b, x, y) && report(h, b, NULL, x, y);
}

static bool subtree(HitTest* h, PBox* q, f32 x, f32 y);

/**
 * Test in-flow blocks inside q for backgrounds and borders, the last one first.
 * @param h (HitTest*)
 * @param q (PBox*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool blocks(HitTest* h, PBox* q, f32 x, f32 y) {
    for (Box* c = q->b->last; c; c = c->prev) {
        PBox* k = pt_box(c);
        if (!k || k->flags & (PB_LAYER | PB_FLOAT | PB_ATOMIC) || c->kind == BOX_TEXT ||
            c->kind == BOX_BR || !may_reach(c, x - k->x, y - k->y))
            continue;
        if (inside(h, k, x - k->x, y - k->y, blocks) || own_box(h, c, x - k->x, y - k->y))
            return true;
    }
    return false;
}

/**
 * Test the floats inside q, the last one first.
 * @param h (HitTest*)
 * @param q (PBox*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool floats(HitTest* h, PBox* q, f32 x, f32 y) {
    for (Box* c = q->b->last; c; c = c->prev) {
        PBox* k = pt_box(c);
        if (!k || k->flags & (PB_LAYER | PB_ATOMIC) || !(k->flags & (PB_FLOAT | PB_FLOATS)))
            continue;
        if (k->flags & PB_FLOAT
                ? may_reach(c, x - k->x, y - k->y) && subtree(h, k, x - k->x, y - k->y)
                : inside(h, k, x - k->x, y - k->y, floats))
            return true;
    }
    return false;
}

static bool fg(HitTest* h, PBox* q, f32 x, f32 y);

/**
 * Test the fragments from..to of b that belong to own, the last one first.
 * @param h (HitTest*)
 * @param b (const Box*)
 * @param own (const Box*)
 * @param from (int)
 * @param to (int)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool lines(HitTest* h, const Box* b, const Box* own, int from, int to, f32 x, f32 y) {
    if (b->nlines > 16 && b->cs->writing_mode == 0 && !b->lines_moved) {
        f32 over = pt_box(b)->line_over;
        int lo = 0, hi = b->nlines;
        while (lo < hi) {
            int m = (lo + hi) / 2;
            if (b->lines[m].y + b->lines[m].h + over < y)
                lo = m + 1;
            else
                hi = m;
        }
        if (lo < b->nlines)
            from = MAX(from, b->lines[lo].frag0);
        else
            from = to;
        for (hi = lo; hi < b->nlines && b->lines[hi].y - over <= y;)
            hi++;
        to = hi > lo ? MIN(to, b->lines[hi - 1].frag0 + b->lines[hi - 1].nfrags) : from;
    }
    for (int i = to; i-- > from;) {
        const Frag* f = &b->frags[i];
        if (pt_owner(f, b) != own)
            continue;
        const f32 fx = x - f->r.x, fy = y - f->r.y;
        if (f->kind == FRAG_ATOMIC) {
            if (may_reach(f->box, fx, fy) && subtree(h, pt_box(f->box), fx, fy))
                return true;
            continue;
        }
        if (f->kind == FRAG_BLOCK) {
            if (may_reach(f->box, fx, fy) && fg(h, pt_box(f->box), fx, fy))
                return true;
            continue;
        }
        if (f->box == b || !in_rect(f->r, x, y))
            continue;
        f32 rad[BOX_CORNERS];
        if (f->kind == FRAG_INLINE && box_radii(f->box->cs, f->r.w, f->r.h, rad)) {
            const bool rtl = f->box->cs->direction == 1;
            if (!(rtl ? f->last : f->first))
                rad[0] = rad[1] = rad[6] = rad[7] = 0;
            if (!(rtl ? f->first : f->last))
                rad[2] = rad[3] = rad[4] = rad[5] = 0;
            if (!in_rounded(f->r, rad, (f32[4]){0}, x, y))
                continue;
        }
        if (report(h, f->box, NULL, fx, fy))
            return true;
    }
    return false;
}

/**
 * Test inline content, flex and grid items and markers inside q, the last one first.
 * @param h (HitTest*)
 * @param q (PBox*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool fg_inside(HitTest* h, PBox* q, f32 x, f32 y) {
    const Box* b = q->b;
    for (u32 i = q->last; i; i = h->t->v[i].prev) {
        PBox* k      = &h->t->v[i];
        const Box* c = k->b;
        if ((k->flags & (PB_LAYER | PB_ITEM)) == PB_ITEM) {
            if (may_reach(c, x - k->x, y - k->y) && subtree(h, k, x - k->x, y - k->y))
                return true;
            continue;
        }
        if (k->flags & (PB_LAYER | PB_FLOAT | PB_ATOMIC) || !(k->flags & PB_FG) ||
            (b->nfrags && c->kind != BOX_MARKER) || !may_reach(c, x - k->x, y - k->y))
            continue;
        if (fg(h, k, x - k->x, y - k->y))
            return true;
    }
    return b->nfrags && lines(h, b, b, 0, b->nfrags, x, y);
}

/**
 * Report each element that svg_hit finds, but not the <svg>, whose box answers later.
 * @param ud (void*)
 * @param e (Element*)
 * @return (void)
 */
static void svg_each(void* ud, Element* e) {
    HitTest* h = ud;
    if (e != h->svg)
        report(h, h->svg->n.box, e, 0, 0);
}

/**
 * Test the foreground of q: its inline content, and the shapes when it is an <svg>.
 * @param h (HitTest*)
 * @param q (PBox*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool fg(HitTest* h, PBox* q, f32 x, f32 y) {
    Box* b = q->b;
    if (inside(h, q, x, y, fg_inside))
        return true;
    if (b->anonymous || !is_el(b->node) || !el_is_svg(b->node, T_svg) ||
        !(b->is_replaced || b->kind == BOX_SVG_ROOT))
        return false;
    Rect r = box_content_rect(b);
    if (!in_rect(r, x, y) || !pt_visible(b))
        return false;
    SvgEnv env   = h->env;
    env.viewport = r;
    h->svg       = (Element*)b->node;
    Element* e   = svg_hit(h->svg, &env, x, y, h->all ? svg_each : NULL, h);
    return !h->all && e && e != h->svg && report(h, b, e, x, y);
}

/**
 * Test q as a pseudo stacking context, phases in reverse; false when nested too deeply.
 * @param h (HitTest*)
 * @param q (PBox*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool subtree(HitTest* h, PBox* q, f32 x, f32 y) {
    if (h->depth >= MAX_NESTED)
        return false;
    h->depth++;
    bool r = fg(h, q, x, y) || (q->flags & PB_FLOATS && inside(h, q, x, y, floats)) ||
             inside(h, q, x, y, blocks) || own_box(h, q->b, x, y);
    h->depth--;
    return r;
}

/**
 * Test the scrollbars of b; sets out.scrollbar, and is true for a classic one that is hit.
 * @param h (HitTest*)
 * @param b (const Box*)
 * @return (bool)
 */
static bool bar(HitTest* h, const Box* b) {
    Mat inv;
    bool vp = b->kind == BOX_VIEWPORT;
    if (!mat_invert(vp ? pt_translate(h->vsx, h->vsy) : pt_space(h->t, b, h->root, h->vsx, h->vsy),
                    &inv))
        return false;
    Point q = mat_apply(inv, h->px, h->py);
    for (int axis = 0; axis < 2 && !h->out.scrollbar; axis++) {
        Rect track, thumb;
        bool classic;
        if (!pt_scrollbar(b, axis, &track, &thumb, &classic) || !in_rect(track, q.x, q.y))
            continue;
        h->out.scrollbar      = vp ? doc_element(layout_document(h->l)) : as_el(b->node);
        h->out.scrollbar_axis = axis;
        if (classic)
            return report(h, vp && h->t->html ? h->t->html : b, h->out.scrollbar, q.x, q.y);
    }
    return false;
}

static bool layer(HitTest* h, const Layer* L);

/**
 * Test the planes of a 3D space from front to back, each with the point projected onto it.
 * @param h (HitTest*)
 * @param L (const Layer*)
 * @return (bool)
 */
static bool planes(HitTest* h, const Layer* L) {
    PClip* k = L->clip;
    if (k && k->rect && k->b == L->q->b)
        k = k->up;
    if (!clips_pass(h, k))
        return false;
    Planes ps = {0};
    pt_planes(h->t, L, h->root, h->vsx, h->vsy, &ps);
    const HitTest was = *h;
    bool r            = false;
    for (size_t i = ps.v.n; i-- > 0 && !r;) {
        Point q;
        if (!pt_unproject(&ps.v.p[i], was.px, was.py, &q))
            continue;
        h->px    = q.x;
        h->py    = q.y;
        h->plane = ps.v.p[i].l;
        h->root  = h->plane->q->b;
        h->t->stamp++;
        r        = layer(h, h->plane);
        h->px    = was.px;
        h->py    = was.py;
        h->plane = was.plane;
        h->root  = was.root;
        h->t->stamp++;
    }
    vec_free(&ps.v);
    return r;
}

/**
 * Test a layer in reverse painting order: scrollbars, kids above, content, kids below, box.
 * @param h (HitTest*)
 * @param L (const Layer*)
 * @return (bool)
 */
static bool layer(HitTest* h, const Layer* L) {
    PBox* q                 = L->q;
    const Box* b            = q->b;
    const ComputedStyle* cs = b->cs;
    if (h->depth >= MAX_NESTED)
        return false;
    if ((L->d3 || L->planes) && h->plane != L)
        return planes(h, L);
    Mat inv;
    if (!mat_invert(pt_layer_space(h->t, L, h->root, h->vsx, h->vsy), &inv))
        return false;
    Point at    = mat_apply(inv, h->px, h->py);
    const f32 x = at.x, y = at.y;
    if (L->real && b->kind != BOX_VIEWPORT && cs->clip_path.kind &&
        cs->clip_path.kind != CLIP_URL) {
        Path p   = {0};
        bool out = pt_shape_path(b, cs, pt_ref_box(L), &p) &&
                   !path_contains(&p, x, y, cs->clip_path.evenodd);
        path_free(&p);
        if (out)
            return false;
    }
    h->depth++;
    bool r = false;
    for (u32 i = 0; L->real && !h->all && i < L->nscrollers && !r; i++)
        if (clips_pass(h, L->scrollers[i]->inside ? L->scrollers[i]->inside->up : NULL))
            r = bar(h, L->scrollers[i]->b);
    for (u32 i = L->nkids; i-- > L->nneg && !r;)
        r = !L->kids[i]->in3d && layer(h, L->kids[i]);
    bool own = !r && clips_pass(h, L->clip);
    if (own && L->cont) {
        r = lines(h, L->cont, b, L->f0, L->f1, x, y) ||
            (q->flags & PB_FLOATS && floats(h, q, x - L->ox, y - L->oy)) ||
            blocks(h, q, x - L->ox, y - L->oy);
    } else if (own)
        r = fg(h, q, x, y) || (q->flags & PB_FLOATS && inside(h, q, x, y, floats)) ||
            inside(h, q, x, y, blocks);
    for (u32 i = L->nneg; i-- > 0 && !r;)
        r = !L->kids[i]->in3d && layer(h, L->kids[i]);
    if (own && !r)
        r = own_box(h, b, x, y);
    h->depth--;
    return r;
}

/**
 * Test the whole page at the point of h; the root element answers when nothing else does.
 * @param h (HitTest*)
 * @return (bool)
 */
static bool run(HitTest* h) {
    Layout* l = h->l;
    if (!(h->t = pt_tree(l)) || !isfinite(h->px) || !isfinite(h->py))
        return false;
    h->vsx = h->t->vp->scroll_x;
    h->vsy = h->t->vp->scroll_y;
    h->env = (SvgEnv){.se = layout_styles(l), .fs = layout_fonts(l)};
    h->t->stamp++;
    if (layer(h, h->t->root))
        return true;
    const Box* r = h->t->html;
    return r && report(h, r, NULL, h->px - r->x, h->py - r->y);
}

/**
 * Return the topmost node, box and scrollbar at a page position in CSS px.
 * @param l (Layout*)
 * @param px (f32)
 * @param py (f32)
 * @return (Hit)
 */
Hit hit_test(Layout* l, f32 px, f32 py) {
    HitTest h = {.l = l, .px = px, .py = py};
    run(&h);
    return h.out;
}

/**
 * Call cb once for every element under a page position in CSS px, the topmost first.
 * @param l (Layout*)
 * @param px (f32)
 * @param py (f32)
 * @param cb (void (*)(void*, Element*))
 * @param ud (void*)
 * @return (void)
 */
void hit_test_all(Layout* l, f32 px, f32 py, void (*cb)(void*, Element*), void* ud) {
    HitTest h = {.l = l, .px = px, .py = py, .all = cb, .ud = ud};
    run(&h);
    vec_free(&h.seen);
}

/**
 * Get a scrollbar of b relative to its border box; false when the axis has none.
 * @param b (Box*)
 * @param axis (int)
 * @param track (Rect*)
 * @param thumb (Rect*)
 * @param classic (bool*)
 * @return (bool)
 */
bool paint_scrollbar(Box* b, int axis, Rect* track, Rect* thumb, bool* classic) {
    return pt_scrollbar(b, axis, track, thumb, classic);
}
