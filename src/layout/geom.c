#include "internal.h"
#include "m4.h"

/**
 * Return the padding box from the border box corner, scrollbars taken off.
 * @param b (Box*)
 * @return (Rect)
 */
Rect box_padding_rect(Box* b) {
    f32 l = LB(b)->b.cs->direction == 1 && !LB(b)->wm ? b->sb_w : 0;
    return (Rect){b->bl + l, b->bt, MAX(0, b->w - b->bl - b->br - b->sb_w),
                  MAX(0, b->h - b->bt - b->bb - b->sb_h)};
}

/**
 * Return the content box from the border box corner, scrollbars taken off.
 * @param b (Box*)
 * @return (Rect)
 */
Rect box_content_rect(Box* b) {
    Rect p = box_padding_rect(b);
    return (Rect){p.x + b->pl, p.y + b->pt, MAX(0, p.w - b->pl - b->pr),
                  MAX(0, p.h - b->pt - b->pb)};
}

/**
 * Tell whether a box is a scroll container.
 * @param b (const Box*)
 * @return (bool)
 */
bool box_is_scroller(const Box* b) { return ly_is_scroller((const LBox*)b); }

/**
 * Return the identity matrix.
 * @return (M4)
 */
static M4 m4_id(void) { return (M4){{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}; }

/**
 * Return the matrix of one transform function for a reference box of w by h.
 * @param t (const Transform*)
 * @param w (f32)
 * @param h (f32)
 * @return (M4)
 */
static M4 m4_of(const Transform* t, f32 w, f32 h) {
    M4 o          = m4_id();
    const f64 rad = M_PI / 180;
    switch (t->kind) {
    case TF_TRANSLATE:
        o.m[12] = (f64)len_resolve(t->lx, w);
        o.m[13] = (f64)len_resolve(t->ly, h);
        o.m[14] = (f64)t->v[0];
        break;
    case TF_SCALE:
        o.m[0]  = (f64)t->v[0];
        o.m[5]  = (f64)t->v[1];
        o.m[10] = (f64)t->v[2];
        break;
    case TF_ROTATE: {
        f64 a  = (f64)t->v[0] * rad;
        o.m[0] = o.m[5] = cos(a);
        o.m[1]          = sin(a);
        o.m[4]          = -sin(a);
        break;
    }
    case TF_SKEW:
        o.m[4] = tan((f64)t->v[0] * rad);
        o.m[1] = tan((f64)t->v[1] * rad);
        break;
    case TF_MATRIX:
        o.m[0]  = (f64)t->v[0];
        o.m[1]  = (f64)t->v[1];
        o.m[4]  = (f64)t->v[2];
        o.m[5]  = (f64)t->v[3];
        o.m[12] = (f64)t->v[4];
        o.m[13] = (f64)t->v[5];
        break;
    case TF_MATRIX3D:
        for (int i = 0; i < 16; i++)
            o.m[i] = (f64)t->v[i];
        break;
    case TF_ROTATE3D: {
        f64 x = (f64)t->v[0], y = (f64)t->v[1], z = (f64)t->v[2], n = sqrt(x * x + y * y + z * z),
            a = (f64)t->v[3] * rad, s = sin(a), c = cos(a), k = 1 - c;
        if (n == 0)
            break;
        x /= n;
        y /= n;
        z /= n;
        o.m[0]  = c + x * x * k;
        o.m[1]  = y * x * k + z * s;
        o.m[2]  = z * x * k - y * s;
        o.m[4]  = x * y * k - z * s;
        o.m[5]  = c + y * y * k;
        o.m[6]  = z * y * k + x * s;
        o.m[8]  = x * z * k + y * s;
        o.m[9]  = y * z * k - x * s;
        o.m[10] = c + z * z * k;
        break;
    }
    case TF_PERSPECTIVE:
        if (t->v[0] > 0)
            o.m[11] = -1 / (f64)t->v[0];
        break;
    }
    return o;
}

/**
 * Tell whether transforms apply to a box: not to inline boxes, text or the inner table box.
 * @param b (const Box*)
 * @return (bool)
 */
static bool can_transform(const Box* b) {
    return !b->anonymous && b->kind != BOX_INLINE && b->kind != BOX_TEXT && b->kind != BOX_BR &&
           b->kind != BOX_TABLE && b->kind != BOX_TABLE_COL;
}

/**
 * Return the transform origin from the border box corner.
 * @param b (const Box*)
 * @return (Point)
 */
static Point origin_of(const Box* b) {
    return (Point){len_resolve(b->cs->torigin_x, b->w), len_resolve(b->cs->torigin_y, b->h)};
}

/**
 * Return the matrix of offset-path and its companions; the identity when it does not apply.
 * @param b (const Box*)
 * @param w (f32)
 * @param h (f32)
 * @return (M4)
 */
static M4 motion_of(const Box* b, f32 w, f32 h) {
    const ComputedStyle* s = b->cs;
    const LBox *me = (const LBox*)b, *cb = LB(b->cb ? b->cb : b->parent);
    while (cb && cb->b.kind == BOX_INLINE)
        cb = ly_parent(cb);
    M4 m = m4_id();
    if (!cb)
        return m;
    f32 in[4] = {0}, rad[BOX_CORNERS] = {0};
    const Box* c = &cb->b;
    if (c->kind != BOX_VIEWPORT) {
        const u8 box  = s->motion->path.box;
        const Edges o = ly_physical(cb->bor, cb->wm), p = ly_physical(cb->pad, cb->wm);
        const f32 bor[4] = {o.t, o.r, o.b, o.l}, pad[4] = {p.t, p.r, p.b, p.l},
                  mar[4] = {c->mt, c->mr, c->mb, c->ml};
        for (int i = 0; i < 4; i++)
            in[i] = box == 1               ? bor[i]
                    : box == 2 || box == 4 ? bor[i] + pad[i]
                    : box == 3             ? -mar[i]
                                           : 0;
        box_radii(c->cs, cb->pw, cb->ph, rad);
    }
    const Rect area = {cb->ax - me->ax + in[3], cb->ay - me->ay + in[0], cb->pw - in[1] - in[3],
                       cb->ph - in[0] - in[2]};
    Mat t;
    if (!motion_transform(is_el(b->node) ? (const Element*)b->node : NULL, s, area, rad, in, w, h,
                          (Point){len_resolve(s->torigin_x, w), len_resolve(s->torigin_y, h)}, &t))
        return m;
    m.m[0]  = (f64)t.a;
    m.m[1]  = (f64)t.b;
    m.m[4]  = (f64)t.c;
    m.m[5]  = (f64)t.d;
    m.m[12] = (f64)t.e;
    m.m[13] = (f64)t.f;
    return m;
}

/**
 * Multiply all transforms of a box without its origin; false when it has none.
 * @param b (const Box*)
 * @param w (f32)
 * @param h (f32)
 * @param out (M4*)
 * @return (bool)
 */
static bool ops_of(const Box* b, f32 w, f32 h, M4* out) {
    const ComputedStyle* s = b->cs;
    if (!can_transform(b) || (!s->motion && !s->ntransform && !s->indiv_transform[0] &&
                              !s->indiv_transform[1] && !s->indiv_transform[2]))
        return false;
    M4 m = m4_id();
    for (int i = 0; i < 3; i++)
        if (s->indiv_transform[i]) {
            M4 t = m4_of(s->indiv_transform[i], w, h);
            m    = m4_mul(&m, &t);
        }
    if (s->motion) {
        M4 t = motion_of(b, w, h);
        m    = m4_mul(&m, &t);
    }
    for (int i = 0; i < s->ntransform; i++) {
        M4 t = m4_of(&s->transform[i], w, h);
        m    = m4_mul(&m, &t);
    }
    *out = m;
    return true;
}

/**
 * Return the 3d transform of a box about its origin, column major; false for the identity.
 * @param b (const Box*)
 * @param out (f64[16])
 * @return (bool)
 */
bool box_transform3d(const Box* b, f64 out[16]) {
    M4 m = m4_id(), o = m4_id();
    bool any = ops_of(b, b->w, b->h, &m);
    if (any) {
        Point g = origin_of(b);
        o.m[12] = (f64)g.x;
        o.m[13] = (f64)g.y;
        o.m[14] = (f64)b->cs->torigin_z;
        m       = m4_mul(&o, &m);
        for (int i = 12; i < 15; i++)
            o.m[i] = -o.m[i];
        m = m4_mul(&m, &o);
    }
    memcpy(out, m.m, sizeof m.m);
    return any;
}

/**
 * Return the 2d transform of a box about its origin; z is dropped, the identity when none.
 * @param b (Box*)
 * @return (Mat)
 */
Mat box_transform(Box* b) {
    const ComputedStyle* s = b->cs;
    f32 w = LB(b)->pw, h = LB(b)->ph;
    M4 m;
    if (!ops_of(b, w, h, &m))
        return MAT_ID;
    Mat a = {(f32)m.m[0], (f32)m.m[1], (f32)m.m[4], (f32)m.m[5], (f32)m.m[12], (f32)m.m[13]};
    if (m.m[15] != 1 && m.m[15] > 0) {
        f32 k = (f32)(1 / m.m[15]);
        a     = (Mat){a.a * k, a.b * k, a.c * k, a.d * k, a.e * k, a.f * k};
    }
    f32 ox = len_resolve(s->torigin_x, w), oy = len_resolve(s->torigin_y, h);
    return mat_mul((Mat){1, 0, 0, 1, ox, oy}, mat_mul(a, (Mat){1, 0, 0, 1, -ox, -oy}));
}

/**
 * Everything between b's border box space and the page. Scrolling moves only what has the scroller
 * in its containing block chain.
 * @param b (const Box*)
 * @param tf (bool)
 * @return (Mat)
 */
static Mat to_page(const Box* b, bool tf) {
    Mat m           = MAT_ID;
    const Box* skip = NULL;
    for (; b; b = b->parent) {
        if (b == skip)
            skip = NULL;
        bool vp = b->kind == BOX_VIEWPORT;
        if (vp)
            break;
        if (tf && (m.a != 1 || m.e != 0 || b->cs)) {
            Mat t = box_transform((Box*)(uintptr_t)b);
            m     = mat_mul(t, m);
        }
        m.e += b->x;
        m.f += b->y;
        if (b->oof && !skip) {
            skip = b->cb;
            if (tf && b->cs->position == POS_FIXED && b->cb->kind == BOX_VIEWPORT) {
                m.e += b->cb->scroll_x;
                m.f += b->cb->scroll_y;
            }
        }
        const Box* p = b->parent;
        if (tf && p && p->kind != BOX_VIEWPORT && (!skip || p == skip)) {
            m.e -= p->scroll_x;
            m.f -= p->scroll_y;
        }
    }
    return m;
}

/**
 * Return the border box on the page, scrolling included and transforms if tf is set.
 * @param b (Box*)
 * @param tf (bool)
 * @return (Rect)
 */
Rect box_page_rect(Box* b, bool tf) { return mat_rect(to_page(b, tf), (Rect){0, 0, b->w, b->h}); }

/**
 * Get a box in the coordinates of one around it, as if that one was not scrolled.
 * @param b (Box*)
 * @param s (const Box*)
 * @param tf (bool) with transforms
 * @return (Rect)
 */
Rect box_rect_in(Box* b, const Box* s, bool tf) {
    Mat m       = MAT_ID;
    const f32 w = b->w, h = b->h;
    for (; b && b != s; b = b->parent) {
        if (tf)
            m = mat_mul(box_transform(b), m);
        m.e += b->x;
        m.f += b->y;
        if (b->parent && b->parent != s) {
            m.e -= b->parent->scroll_x;
            m.f -= b->parent->scroll_y;
        }
    }
    return mat_rect(m, (Rect){0, 0, w, h});
}

/**
 * Tell whether a box is in a scroller and scrolls along with it.
 * @param b (const Box*)
 * @param s (const Box*)
 * @return (bool)
 */
bool box_moves_with(const Box* b, const Box* s) {
    for (; b && b != s; b = b->parent)
        if (b->oof) {
            const Box* c = b->cb;
            if (c == s && s->kind == BOX_VIEWPORT && b->cs->position == POS_FIXED)
                return false;
            while (c && c != s)
                c = c->parent;
            if (!c)
                return false;
        }
    return b;
}

/**
 * Call cb with the page rectangle of every fragment of an inline box, at least once.
 * @param b (LBox*)
 * @param cb (void (*)(void*, Rect))
 * @param ud (void*)
 * @return (void)
 */
static void each_inline_rect(LBox* b, void (*cb)(void*, Rect), void* ud) {
    const LBox* c = ly_container(b);
    if (!c)
        return;
    Mat m    = to_page(&c->b, true);
    bool any = false;
    for (int i = 0; i < c->b.nfrags; i++) {
        const Frag* f = &c->b.frags[i];
        bool mine     = f->kind == FRAG_INLINE && f->box == &b->b;
        if (f->kind == FRAG_BLOCK)
            for (const Box* p = f->box->parent; p && p != &c->b && !mine; p = p->parent)
                mine = p == &b->b;
        Rect r = f->r;
        if (f->kind == FRAG_BLOCK && !c->wm) {
            r.x = c->b.bl + c->b.pl;
            r.w = MAX(0, c->b.w - r.x - c->b.pr - c->b.br - c->b.sb_w);
        }
        if (mine) {
            cb(ud, mat_rect(m, r));
            any = true;
        }
    }
    if (!any)
        cb(ud, box_page_rect(&b->b, true));
}

/**
 * Return the distance from the frag's left edge to the caret before byte off of the text.
 * @param f (const Frag*)
 * @param off (u32)
 * @return (f32)
 */
static f32 inside(const Frag* f, u32 off) {
    const ShapedRun* r = f->run;
    bool rtl           = r && r->level & 1;
    if (off <= f->start)
        return rtl ? f->r.w : 0;
    if (off >= f->end)
        return rtl ? 0 : f->r.w;
    if (!r || !r->n)
        return 0;
    f32 x = 0, w = 0;
    u32 lo = f->start, hi = f->end;
    for (int i = 0; i < r->n; i++) {
        const ShapedGlyph* g = &r->g[i];
        if (g->cluster < off) {
            if (g->cluster >= lo)
                lo = g->cluster;
        } else if (g->cluster < hi)
            hi = g->cluster;
    }
    if (hi == off)
        lo = off;
    for (int i = 0; i < r->n; i++) {
        const ShapedGlyph* g = &r->g[i];
        if (g->cluster < lo)
            x += g->adv;
        else if (lo != off && g->cluster == lo)
            w += g->adv;
    }
    if (lo != off && hi > lo)
        x += w * (f32)(off - lo) / (f32)(hi - lo);
    return rtl ? f->r.w - x : x;
}

/**
 * Tell whether the lines of a container are vertical.
 * @param c (const LBox*)
 * @return (bool)
 */
static bool vertical(const LBox* c) { return c->wm != 0; }

/**
 * Return the rectangle of bytes a..b of a text fragment, in the space of c.
 * @param c (const LBox*)
 * @param f (const Frag*)
 * @param a (u32)
 * @param b (u32)
 * @return (Rect)
 */
static Rect span(const LBox* c, const Frag* f, u32 a, u32 b) {
    if (vertical(c)) {
        Frag t = *f;
        t.r.w  = f->r.h;
        f32 y0 = inside(&t, a), y1 = inside(&t, b);
        return (Rect){f->r.x, c->wm == 3 ? f->r.y + f->r.h - MAX(y0, y1) : f->r.y + MIN(y0, y1),
                      f->r.w, fabsf(y1 - y0)};
    }
    f32 x0 = inside(f, a), x1 = inside(f, b);
    return (Rect){f->r.x + MIN(x0, x1), f->r.y, fabsf(x1 - x0), f->r.h};
}

/**
 * First byte of the box's text that shows DOM byte `at` or something after it.
 * @param t (const LBox*)
 * @param at (size_t)
 * @return (u32)
 */
static u32 shown_at(const LBox* t, size_t at) {
    if (!t->b.text_map)
        return (u32)MIN(at, t->b.text.n);
    size_t lo = 0, hi = t->b.text.n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (t->b.text_map[m] < at)
            lo = m + 1;
        else
            hi = m;
    }
    return (u32)lo;
}

/**
 * Call cb with the page rectangles that getClientRects() reports for a node.
 * @param L (Layout*)
 * @param n (Node*)
 * @param cb (void (*)(void*, Rect))
 * @param ud (void*)
 * @return (void)
 */
void node_client_rects(Layout* L, Node* n, void (*cb)(void*, Rect), void* ud) {
    LBox* b = n ? n->box : NULL;
    if (!b || !L->laid_out)
        return;
    if (is_text(n)) {
        text_range_rects(L, as_text(n), 0, UINT32_MAX, cb, ud);
        return;
    }
    if (b->b.kind == BOX_INLINE) {
        each_inline_rect(b, cb, ud);
        return;
    }
    if (b->b.kind == BOX_TABLE_WRAPPER) {
        EACH_CHILD (c, b)
            if (c->b.kind == BOX_TABLE || c->b.kind == BOX_TABLE_CAPTION)
                cb(ud, box_page_rect(&c->b, true));
        return;
    }
    if (b->b.slices) {
        const Rect all = {0, 0, b->b.w, b->b.h};
        for (int i = 0; i < b->b.slices->n; i++) {
            const BoxSlice* s = &b->b.slices->s[i];
            f32 x0            = MAX(MAX(s->full.x, s->clip.x), all.x),
                y0            = MAX(MAX(s->full.y, s->clip.y), all.y);
            f32 x1            = MIN(MIN(s->full.x + s->full.w, s->clip.x + s->clip.w), all.w),
                y1            = MIN(MIN(s->full.y + s->full.h, s->clip.y + s->clip.h), all.h);
            cb(ud,
               mat_rect(to_page(&b->b, true), (Rect){x0, y0, MAX(0, x1 - x0), MAX(0, y1 - y0)}));
        }
        return;
    }
    cb(ud, box_page_rect(&b->b, true));
}

/**
 * Call cb with the page rectangles of a range of a text node, given in bytes.
 * @param L (Layout*)
 * @param t (Text*)
 * @param a (size_t)
 * @param b (size_t)
 * @param cb (void (*)(void*, Rect))
 * @param ud (void*)
 * @return (void)
 */
void text_byte_rects(Layout* L, Text* t, size_t a, size_t b, void (*cb)(void*, Rect), void* ud) {
    if (!L->laid_out)
        return;
    for (LBox* x = t->n.box; x; x = x->next_piece) {
        const LBox* c = ly_container(x);
        if (!c || c->ifc_dirty)
            continue;
        u32 lo = shown_at(x, a), hi = shown_at(x, b);
        if (lo > hi || (lo == hi && a < b))
            continue;
        Mat m = to_page(&c->b, true);
        for (int i = 0; i < c->b.nfrags; i++) {
            const Frag* f = &c->b.frags[i];
            if (f->kind != FRAG_TEXT || f->box != &x->b)
                continue;
            u32 p = MAX(lo, f->start), q = MIN(hi, f->end);
            if (p < q)
                cb(ud, mat_rect(m, span(c, f, p, q)));
            else if (lo == hi && lo >= f->start && lo <= f->end) {
                cb(ud, mat_rect(m, span(c, f, lo, lo)));
                return;
            }
        }
    }
}

/**
 * Call cb with the page rectangles of a range of a text node, given in UTF-16 units.
 * @param L (Layout*)
 * @param t (Text*)
 * @param a16 (u32)
 * @param b16 (u32)
 * @param cb (void (*)(void*, Rect))
 * @param ud (void*)
 * @return (void)
 */
void text_range_rects(Layout* L, Text* t, u32 a16, u32 b16, void (*cb)(void*, Rect), void* ud) {
    if (!L->laid_out)
        return;
    Str s = buf_str(&t->data);
    text_byte_rects(L, t, utf16_to_bytes(s, a16), b16 == UINT32_MAX ? s.n : utf16_to_bytes(s, b16),
                    cb, ud);
}

/**
 * Find the bytes of a text node from the first to the last one that a part of the page shows.
 * @param L (Layout*)
 * @param t (Text*)
 * @param seen (Rect)
 * @param a (size_t*)
 * @param b (size_t*)
 * @return (bool) false when it shows none
 */
bool text_seen(Layout* L, Text* t, Rect seen, size_t* a, size_t* b) {
    *a = SIZE_MAX;
    *b = 0;
    for (LBox* x = L->laid_out ? t->n.box : NULL; x; x = x->next_piece) {
        const LBox* c = ly_container(x);
        if (!c || c->ifc_dirty)
            continue;
        Mat m = to_page(&c->b, true);
        for (int i = 0; i < c->b.nfrags; i++) {
            const Frag* f = &c->b.frags[i];
            if (f->kind != FRAG_TEXT || f->box != &x->b ||
                rect_empty(rect_intersect(mat_rect(m, f->r), seen)))
                continue;
            const u32* map = x->b.text_map;
            size_t end     = map && f->end < x->b.text.n ? map[f->end] : map ? t->data.n : f->end;
            *a             = MIN(*a, map ? map[f->start] : f->start);
            *b             = MAX(*b, end);
        }
    }
    return *a < *b;
}

/**
 * Return how far a box scrolls from its start on both axes; 0 when it is no scroller.
 * @param b (Box*)
 * @param mx (f32*)
 * @param my (f32*)
 * @return (void)
 */
void box_scroll_range(Box* b, f32* mx, f32* my) {
    *mx = *my = 0;
    if (ly_is_scroller(LB(b)))
        box_overflow_range(b, mx, my);
}

/**
 * Return the range of scroll offsets: x and y are the least ones, w and h how far they go.
 * @param b (Box*)
 * @return (Rect)
 */
Rect box_scroll_area(Box* b) {
    f32 mx, my;
    box_scroll_range(b, &mx, &my);
    return (Rect){ly_scrolls_left(LB(b)) ? 0 - mx : 0, ly_scrolls_up(LB(b)) ? 0 - my : 0, mx, my};
}

/**
 * Return how far the content overflows the padding box in the direction of scrolling.
 * @param b (Box*)
 * @param mx (f32*)
 * @param my (f32*)
 * @return (void)
 */
void box_overflow_range(Box* b, f32* mx, f32* my) {
    LBox* l = LB(b);
    Rect p = box_padding_rect(b), o = b->overflow;
    *mx = ly_scrolls_left(l) ? MAX(0, p.x - o.x) : MAX(0, o.x + o.w - (p.x + p.w));
    *my = ly_scrolls_up(l) ? MAX(0, p.y - o.y) : MAX(0, o.y + o.h - (p.y + p.h));
    if (*mx < 0.02f)
        *mx = 0;
    if (*my < 0.02f)
        *my = 0;
}

/**
 * Scroll a box, limited to its range, and move the sticky boxes in it.
 * @param b (Box*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void box_set_scroll(Box* b, f32 x, f32 y) {
    LBox* l = LB(b);
    if (!ly_is_scroller(l))
        return;
    f32 mx, my;
    box_scroll_range(b, &mx, &my);
    b->scroll_x     = isfinite(x) ? ly_scrolls_left(l) ? CLAMP(x, 0 - mx, 0) : CLAMP(x, 0, mx) : 0;
    b->scroll_y     = isfinite(y) ? ly_scrolls_up(l) ? CLAMP(y, 0 - my, 0) : CLAMP(y, 0, my) : 0;
    l->scroll_known = true;
    const LBox* r   = l;
    while (r->b.parent)
        r = LB(r->b.parent);
    Layout* L = r->priv ? *(Layout**)r->priv : NULL;
    if (L && L->laid_out) {
        ly_stick(L, l);
        L->moved |= L->follows;
    }
}

/**
 * Return the byte offset of the caret nearest to at, measured along the line in a fragment.
 * @param c (const LBox*)
 * @param f (const Frag*)
 * @param at (f32)
 * @return (u32)
 */
static u32 caret_in(const LBox* c, const Frag* f, f32 at) {
    f32 w = vertical(c) ? f->r.h : f->r.w, x = 0;
    const ShapedRun* r = f->run;
    if (!r || !r->n)
        return at > w / 2 ? f->end : f->start;
    bool rtl = r->level & 1;
    for (int i = 0, k;; i = k) {
        u32 lo = r->g[i].cluster, hi = f->end;
        f32 cw = 0;
        for (k = i; k < r->n && r->g[k].cluster == lo; k++)
            cw += r->g[k].adv;
        if (k < r->n && at >= x + cw) {
            x += cw;
            continue;
        }
        if (rtl ? i > 0 : k < r->n)
            hi = r->g[rtl ? i - 1 : k].cluster;
        return CLAMP((at > x + cw / 2) != rtl ? hi : lo, f->start, f->end);
    }
}

/**
 * Find the text fragment nearest to a page point, vertically first; false when there is none.
 * @param L (Layout*)
 * @param within (const Element*)
 * @param px (f32)
 * @param py (f32)
 * @param oc (const LBox**)
 * @param of (const Frag**)
 * @param oat (f32*)
 * @return (bool)
 */
static bool nearest(Layout* L, const Element* within, f32 px, f32 py, const LBox** oc,
                    const Frag** of, f32* oat) {
    f32 best = INFINITY;
    ly_order(L);
    for (size_t i = 0; i < L->order.n; i++) {
        const LBox* c = L->order.p[i];
        if (!c->b.nfrags)
            continue;
        if (within) {
            const LBox* p = c;
            while (p && p->b.node != &within->n)
                p = ly_parent(p);
            if (!p)
                continue;
        }
        Mat inv;
        if (!mat_invert(to_page(&c->b, true), &inv))
            continue;
        Point p = mat_apply(inv, px, py);

        bool hidden = false;
        for (const Box* q = &c->b; q && q->kind != BOX_VIEWPORT && !hidden && !within;
             q            = q->parent)
            if (ly_is_scroller(LB((uintptr_t)q))) {
                Mat qi;
                if (!mat_invert(to_page(q, true), &qi))
                    continue;
                Point z = mat_apply(qi, px, py);
                hidden  = z.x < 0 || z.y < 0 || z.x > q->w || z.y > q->h;
            }
        if (hidden)
            continue;
        if (ly_is_scroller(c) && c->b.kind != BOX_VIEWPORT) {
            p.x += c->b.scroll_x;
            p.y += c->b.scroll_y;
        }
        for (int k = 0; k < c->b.nfrags; k++) {
            const Frag* f = &c->b.frags[k];
            if (f->kind != FRAG_TEXT || f->box->kind != BOX_TEXT ||
                f->box->cs->visibility != VIS_VISIBLE)
                continue;
            if (within ? LB(f->box)->gen != GEN_CONTROL
                       : f->box->anonymous || !is_text(f->box->node))
                continue;
            f32 dx = MAX(MAX(f->r.x - p.x, p.x - f->r.x - f->r.w), 0),
                dy = MAX(MAX(f->r.y - p.y, p.y - f->r.y - f->r.h), 0);
            f32 d  = vertical(c) ? dx * 1e4f + dy : dy * 1e4f + dx;
            if (d <= best) {
                if (d == best && d > 0)
                    continue;
                best = d;
                *oc  = c;
                *of  = f;
                *oat = c->wm == 3    ? f->r.y + f->r.h - p.y
                       : vertical(c) ? p.y - f->r.y
                                     : p.x - f->r.x;
            }
        }
    }
    return best < INFINITY;
}

/**
 * Return the DOM offset, in UTF-16 units, of the caret before byte at of the box's text.
 * @param t (const LBox*)
 * @param at (u32)
 * @return (u32)
 */
static u32 dom_off16(const LBox* t, u32 at) {
    Str s    = buf_str(&as_text(t->b.node)->data);
    size_t d = !t->b.text_map     ? at
               : at < t->b.text.n ? t->b.text_map[at]
               : t->b.text.n      ? (size_t)t->b.text_map[t->b.text.n - 1] + 1
                                  : 0;
    while (d < s.n && ((u8)s.p[d] & 0xC0) == 0x80)
        d++;
    return (u32)utf8_to_utf16_len(str_sub(s, 0, d));
}

/**
 * Find the text node and UTF-16 offset nearest to a page point; false without any text.
 * @param L (Layout*)
 * @param px (f32)
 * @param py (f32)
 * @param t (Text**)
 * @param off (u32*)
 * @return (bool)
 */
bool layout_caret_from_point(Layout* L, f32 px, f32 py, Text** t, u32* off) {
    const LBox* c;
    const Frag* f;
    f32 at;
    if (!L->laid_out || !nearest(L, NULL, px, py, &c, &f, &at))
        return false;
    *t   = as_text(f->box->node);
    *off = dom_off16(LB(f->box), caret_in(c, f, at));
    return true;
}

/**
 * Find the UTF-16 offset in a form control's text nearest to a page point.
 * @param L (Layout*)
 * @param e (Element*)
 * @param px (f32)
 * @param py (f32)
 * @param off (u32*)
 * @return (bool)
 */
bool layout_control_caret_from_point(Layout* L, Element* e, f32 px, f32 py, u32* off) {
    const LBox* c;
    const Frag* f;
    f32 at;
    if (!L->laid_out || !nearest(L, e, px, py, &c, &f, &at))
        return false;
    *off = (u32)utf8_to_utf16_len(str_sub(f->box->text, 0, caret_in(c, f, at)));
    return true;
}

/**
 * Return the page rectangle, 1 px wide, of the caret before byte at of a text box.
 * @param t (const LBox*)
 * @param at (u32)
 * @return (Rect)
 */
static Rect caret_box(const LBox* t, u32 at) {
    const LBox* c    = ly_container(t);
    const Frag* pick = NULL;
    for (int i = 0; c && i < c->b.nfrags; i++) {
        const Frag* f = &c->b.frags[i];
        if (f->kind != FRAG_TEXT || f->box != &t->b)
            continue;
        if (!pick || (f->start <= at && f->start >= pick->start) ||
            (pick->start > at && f->start < pick->start))
            pick = f;
    }
    if (!pick)
        return (Rect){0};
    Rect r = span(c, pick, at, at);
    if (at > pick->end && at <= t->b.text.n && at && t->b.text.p[at - 1] == '\n') {
        const Line* ln = &c->b.lines[pick->line];
        r.y += ln->h;
        r.x = ly_cx(c);
    }
    if (vertical(c))
        r.h = 1;
    else
        r.w = 1;
    return mat_rect(to_page(&c->b, true), r);
}

/**
 * Return the page rectangle of a caret in a text, control or element; zeros without a box.
 * @param L (Layout*)
 * @param n (Node*)
 * @param off16 (u32)
 * @return (Rect)
 */
Rect layout_caret_rect(Layout* L, Node* n, u32 off16) {
    if (!L->laid_out || !n)
        return (Rect){0};
    if (is_text(n)) {
        LBox* b = n->box;
        if (!b)
            return (Rect){0};
        size_t d = utf16_to_bytes(buf_str(&as_text(n)->data), off16);
        if (b->next_piece && b->src_b && d >= b->src_b)
            b = b->next_piece;
        return caret_box(b, shown_at(b, d));
    }
    LBox* b = n->box;
    if (b && b->is_control) {
        for (LBox* t = ly_walk(b, b); t; t = ly_walk(t, b))
            if (t->b.kind == BOX_TEXT && t->gen == GEN_CONTROL &&
                ly_parent(t)->b.pseudo != PSEUDO_FILE_BUTTON + 1) {
                bool placeholder = ly_parent(t)->b.pseudo == PSEUDO_PLACEHOLDER + 1;
                return caret_box(t, placeholder ? 0 : (u32)utf16_to_bytes(t->b.text, off16));
            }
        return (Rect){0};
    }
    Node *k = flat_first(n), *prev = NULL;
    for (u32 i = 0; k && i < off16; i++) {
        prev = k;
        k    = flat_next(k);
    }
    if (k && k->box) {
        if (is_text(k))
            return layout_caret_rect(L, k, 0);
        Rect r = box_page_rect(&LB(k->box)->b, true);
        return (Rect){r.x, r.y, 1, r.h};
    }
    if (prev && prev->box) {
        if (is_text(prev))
            return layout_caret_rect(L, prev, UINT32_MAX);
        Rect r = box_page_rect(&LB(prev->box)->b, true);
        if (LB(prev->box)->b.kind != BOX_BR)
            return (Rect){r.x + r.w, r.y, 1, r.h};
    }
    if (!b)
        return (Rect){0};
    Rect c = box_content_rect(&b->b);
    return mat_rect(to_page(&b->b, true),
                    (Rect){ly_rtl(b) ? c.x + c.w - 1 : c.x, c.y, 1, ly_line_height(L, b->b.cs)});
}

/**
 * Used insets of a relatively or stickily positioned box. NAN: "auto" stays.
 * @param b (LBox*)
 * @param out (f32[4])
 * @return (void)
 */
static void used_offsets(LBox* b, f32 out[4]) {
    const Len* i = b->b.cs->inset;
    bool sticky  = b->b.cs->position == POS_STICKY;
    if (!sticky && b->b.cs->position != POS_RELATIVE)
        return;
    Rect r;
    if (sticky) {
        bool fixed;
        LBox *x = ly_scroller_along(b, false, &fixed), *y = ly_scroller_along(b, true, &fixed);
        if (!x || !y)
            return;
        r   = box_content_rect(&x->b);
        r.h = box_content_rect(&y->b).h;
    } else
        r = box_content_rect(&ly_container(b)->b);
    for (int s = 0; s < 4; s++)
        out[s] = !len_is_auto(i[s])            ? len_resolve(i[s], s & 1 ? r.w : r.h)
                 : sticky                      ? NAN
                 : len_is_auto(i[(s + 2) & 3]) ? 0
                                               : -len_resolve(i[(s + 2) & 3], s & 1 ? r.w : r.h);
}

/**
 * Return the used values that getComputedStyle() reports for an element.
 * @param L (Layout*)
 * @param e (Element*)
 * @param o (UsedValues*)
 * @param a (Arena*)
 * @return (void)
 */
void layout_used_values(Layout* L, Element* e, UsedValues* o, Arena* a) {
    layout_used_values_of(L, e, -1, o, a);
}

/**
 * Return the box of a pseudo-element. It is inside the element's, or for display: contents inside
 * that of an ancestor.
 * @param e (Element*)
 * @param pseudo (int) PSEUDO_*
 * @return (LBox*) or NULL
 */
LBox* ly_pseudo_box(Element* e, int pseudo) {
    Node* n = &e->n;
    while (n && !n->box)
        n = flat_parent(n);
    LBox *top = n ? n->box : NULL, *b = top;
    while (b && !(b->b.node == &e->n && b->b.pseudo == pseudo + 1))
        b = ly_walk(b, top);
    return b;
}

/**
 * Return the used values of an element or, with pseudo >= 0, of its pseudo-element.
 * @param L (Layout*)
 * @param e (Element*)
 * @param pseudo (int)
 * @param o (UsedValues*)
 * @param a (Arena*)
 * @return (void)
 */
void layout_used_values_of(Layout* L, Element* e, int pseudo, UsedValues* o, Arena* a) {
    (void)a;
    *o      = (UsedValues){.transform = MAT_ID};
    LBox* b = pseudo >= 0 && L->laid_out ? ly_pseudo_box(e, pseudo) : e->n.box;
    if (!b || !L->laid_out || b->b.kind == BOX_BR)
        return;
    if (b->b.kind == BOX_INLINE) {
        used_offsets(b, o->inset);
        o->inset_only = true;
        return;
    }
    LBox* t = b;
    if (b->b.kind == BOX_TABLE_WRAPPER)
        EACH_CHILD (c, b)
            if (c->b.kind == BOX_TABLE)
                t = c;
    Box *x = &t->b, *w = &b->b;
    o->has_box  = true;
    bool border = x->cs->box_sizing == 1;
    o->width    = border ? x->w : MAX(0, x->w - x->bl - x->br - x->pl - x->pr);
    o->height   = border ? x->h : MAX(0, x->h - x->bt - x->bb - x->pt - x->pb);
    memcpy(o->margin, (f32[4]){w->mt, w->mr, w->mb, w->ml}, sizeof o->margin);
    memcpy(o->padding, (f32[4]){x->pt, x->pr, x->pb, x->pl}, sizeof o->padding);
    ly_grid_tracks(t, &o->grid_cols, &o->ngrid_cols, &o->grid_rows, &o->ngrid_rows, o->grid_lead,
                   o->grid_reps, o->grid_sub);
    u8 pos = w->cs->position;
    if ((pos == POS_ABSOLUTE || pos == POS_FIXED) && !ly_anchored_insets(b, o->inset)) {
        LBox* cb = LB(w->cb);
        Rect p   = box_padding_rect(&cb->b);
        f32 ax = b->ax - cb->ax - p.x, ay = b->ay - cb->ay - p.y;
        if (b->area) {
            Point q = ly_phys(cb, b->area->x, b->area->y, b->area->w, b->area->h);
            ax      = b->ax - q.x;
            ay      = b->ay - q.y;
            p.w     = cb->wm ? b->area->h : b->area->w;
            p.h     = cb->wm ? b->area->w : b->area->h;
        }
        const f32 at[4] = {ay - w->mt, p.w - (ax + w->w + w->mr), p.h - (ay + w->h + w->mb),
                           ax - w->ml};
        for (int s = 0; s < 4; s++)
            o->inset[s] = len_is_auto(w->cs->inset[s])
                              ? at[s]
                              : len_resolve(w->cs->inset[s], s & 1 ? p.w : p.h);
    } else if (pos != POS_ABSOLUTE && pos != POS_FIXED)
        used_offsets(b, o->inset);
    Point og    = origin_of(w);
    o->origin_x = og.x;
    o->origin_y = og.y;
    Mat m       = box_transform(w);
    o->transform =
        mat_mul((Mat){1, 0, 0, 1, -og.x, -og.y}, mat_mul(m, (Mat){1, 0, 0, 1, og.x, og.y}));
}

/**
 * Append a number rounded to two decimals.
 * @param o (Buf*)
 * @param v (f32)
 * @return (void)
 */
static void num(Buf* o, f32 v) {
    v = roundf(v * 100) / 100;
    buf_printf(o, "%g", (f64)(v == 0 ? 0 : v));
}

/**
 * Append a rectangle as "x,y wxh".
 * @param o (Buf*)
 * @param r (Rect)
 * @return (void)
 */
static void put_rect(Buf* o, Rect r) {
    num(o, r.x);
    buf_putc(o, ',');
    num(o, r.y);
    buf_putc(o, ' ');
    num(o, r.w);
    buf_putc(o, 'x');
    num(o, r.h);
}

/**
 * Append a quoted string with line feeds and tabs escaped.
 * @param o (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void put_text(Buf* o, Str s) {
    buf_putc(o, '"');
    for (size_t i = 0; i < s.n; i++)
        if (s.p[i] == '\n')
            buf_puts(o, S("\\n"));
        else if (s.p[i] == '\t')
            buf_puts(o, S("\\t"));
        else
            buf_putc(o, s.p[i]);
    buf_putc(o, '"');
}

/**
 * Append a readable tree of boxes and fragments, the format of the golden tests.
 * @param L (Layout*)
 * @param o (Buf*)
 * @return (void)
 */
void layout_dump(Layout* L, Buf* o) {
    static const char* const kinds[] = {
        "block", "inline",  "text",          "br",      "replaced", "flex",
        "grid",  "table",   "table-wrapper", "section", "row",      "cell",
        "col",   "caption", "marker",        "svg",     "viewport"};
    static const char* const pseudos[] = {"before",      "after",        "marker",      "backdrop",
                                          "first-line",  "first-letter", "placeholder", "selection",
                                          "file-button", "scrollbar"};
    if (!L->laid_out)
        return;
    int base = 0;
    for (LBox* b = L->root; b; b = ly_walk(b, L->root)) {
        int d = base;
        for (LBox* p = ly_parent(b); p; p = ly_parent(p))
            d++;
        for (int i = 0; i < d; i++)
            buf_puts(o, S("  "));
        if (b->b.is_inline_level && b->b.kind != BOX_INLINE && b->b.kind != BOX_TEXT &&
            b->b.kind != BOX_BR)
            buf_puts(o, S("inline-"));
        buf_puts(o, str_c(kinds[b->b.kind]));
        if (is_el(b->b.node) && !b->b.pseudo) {
            Element* e = (Element*)b->b.node;
            buf_printf(o, " " STR_FMT, STR_ARG(atom_str(e->tag)));
            if (e->id)
                buf_printf(o, "#" STR_FMT, STR_ARG(atom_str(e->id)));
        } else if (b->b.pseudo && b->b.pseudo <= ARRAY_LEN(pseudos))
            buf_printf(o, " ::%s", pseudos[b->b.pseudo - 1]);
        else if (b->b.anonymous)
            buf_puts(o, S(" anon"));
        if (b->b.is_float)
            buf_puts(o, S(" float"));
        if (b->b.oof)
            buf_puts(o, S(" oof"));
        buf_putc(o, ' ');
        put_rect(o, (Rect){b->b.x, b->b.y, b->b.w, b->b.h});
        buf_putc(o, '\n');
        for (int i = 0; i < b->b.nfrags; i++) {
            const Frag* f                 = &b->b.frags[i];
            static const char* const fk[] = {"text", "span", "box", "ellipsis", "block"};
            if (f->kind == FRAG_ATOMIC || f->kind == FRAG_BLOCK)
                continue;
            for (int k = 0; k <= d; k++)
                buf_puts(o, S("  "));
            buf_printf(o, "- line %d %s ", f->line, fk[f->kind]);
            put_rect(o, f->r);
            if (f->kind == FRAG_TEXT && f->box->kind == BOX_TEXT) {
                buf_putc(o, ' ');
                put_text(o, str_sub(f->box->text, f->start, f->end));
            }
            buf_putc(o, '\n');
        }
    }
}
