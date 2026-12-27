#include "internal.h"
#include "css_props.h"

/**
 * Tell whether a style has a transform, filter or alike that contains fixed boxes.
 * @param s (const ComputedStyle*)
 * @return (bool)
 */
static bool transformed(const ComputedStyle* s) {
    return s->motion || s->ntransform || s->indiv_transform[0] || s->indiv_transform[1] ||
           s->indiv_transform[2] || s->nfilter || s->nbackdrop || s->perspective.kind != LEN_NONE ||
           s->will_change & 8 || s->preserve_3d;
}

/**
 * Tell whether a box is the containing block of fixed boxes inside it.
 * @param b (const LBox*)
 * @return (bool)
 */
bool ly_is_fixed_cb(const LBox* b) {
    if (b->b.kind == BOX_TEXT || b->b.kind == BOX_TABLE || b->b.anonymous)
        return false;
    const ComputedStyle* s = b->b.cs;
    if (el_is_svg(b->b.node, T_foreignObject))
        return true;
    if (b->b.kind == BOX_INLINE)
        return s->nfilter || s->nbackdrop;
    return transformed(s) || box_is_contained(&b->b);
}

/**
 * Tell whether a box is the containing block of absolutely positioned boxes inside it.
 * @param b (const LBox*)
 * @return (bool)
 */
bool ly_is_abs_cb(const LBox* b) {
    return b->b.kind != BOX_TEXT && b->b.kind != BOX_TABLE && !b->b.anonymous &&
           (b->b.cs->position != POS_STATIC || ly_is_fixed_cb(b));
}

/**
 * Return the page corner of a w by h rectangle at x, y in the flow axes of c.
 * @param c (const LBox*)
 * @param x (f32)
 * @param y (f32)
 * @param w (f32)
 * @param h (f32)
 * @return (Point)
 */
Point ly_phys(const LBox* c, f32 x, f32 y, f32 w, f32 h) {
    f32 ax = c->split ? c->ox : c->ax, ay = c->split ? c->oy : c->ay;
    if (!c->wm)
        return (Point){ax + x, ay + y};
    if (c->wm == 3)
        return (Point){ax + y, ay + (c->split ? c->w : c->ph) - x - w};
    return c->wm == 1 ? (Point){ax + (c->split ? c->h : c->pw) - y - h, ay + x}
                      : (Point){ax + y, ay + x};
}

typedef struct Axis {
    f32 lo, size;
    Len a, b, ma, mb;
    bool rev, block;
    f32 st, k;
    Align self;
    bool self_rev, unsafe, scrolls;
    i8 pin;
    f32 center, outer_lo, outer_hi;
    f32 pos, m0, m1;
    bool a_auto, b_auto;
} Axis;

/**
 * Resolve an inset; auto counts as 0.
 * @param l (Len)
 * @param basis (f32)
 * @return (f32)
 */
static f32 inset(Len l, f32 basis) { return len_resolve(l, basis); }

/**
 * Return the room that a fit-content margin box may fill on an axis.
 * @param x (const Axis*)
 * @return (f32)
 */
static f32 room_for(const Axis* x) {
    if (x->a_auto && x->b_auto)
        return MAX(0, x->k == 0   ? x->lo + x->size - x->st
                      : x->k == 1 ? x->st - x->lo
                                  : 2 * MIN(x->st - x->lo, x->lo + x->size - x->st));
    return MAX(0, x->size - inset(x->a, x->size) - inset(x->b, x->size));
}

/**
 * Position of a margin box of this size aligned between the insets [l, h].
 * @param x (const Axis*)
 * @param l (f32)
 * @param h (f32)
 * @param size (f32)
 * @return (f32)
 */
static f32 aligned(const Axis* x, f32 l, f32 h, f32 size) {
    if (x->pin == OOF_AT_CENTER) {
        const f32 pos = MAX(l, MIN(x->center - size / 2, h - size));
        return x->unsafe ? x->center - size / 2 : pos;
    }
    f32 room = h - l - size;
    if (x->pin != OOF_FREE) {
        const f32 pos = l + room * (f32)x->pin / 2;
        return room >= 0 ? pos : MAX(MIN(pos, MAX(h, x->outer_hi) - size), MIN(l, x->outer_lo));
    }
    const f32 k = ly_align_k(x->self, x->rev, x->self_rev);
    if (room >= 0 || x->unsafe || x->self.kind == AL_AUTO || x->self.kind == AL_NORMAL)
        return l + room * k;
    f32 lo = MIN(l, x->outer_lo), hi = MAX(h, x->outer_hi), pos = l + room * k;
    if (x->scrolls && x->rev)
        lo = -INFINITY;
    else if (x->scrolls)
        hi = INFINITY;
    return x->rev ? MIN(MAX(pos, lo), hi - size) : MAX(MIN(pos, hi - size), lo);
}

/**
 * Find the position and margins of a border box of this size on an axis (css-position-3 4).
 * @param x (Axis*)
 * @param size (f32)
 * @param basis (f32)
 * @return (void)
 */
static void solve(Axis* x, f32 size, f32 basis) {
    bool aa = len_is_auto(x->ma), ab = len_is_auto(x->mb);
    x->m0 = len_resolve(x->ma, basis);
    x->m1 = len_resolve(x->mb, basis);
    if (x->a_auto && x->b_auto) {
        x->pos = x->st - x->k * (x->m0 + size + x->m1) + x->m0;
        return;
    }
    f32 a = inset(x->a, x->size), b = inset(x->b, x->size);
    if (!x->a_auto && !x->b_auto && a + b > x->size) {
        if (x->rev)
            a = x->size - b;
        else
            b = x->size - a;
    }
    if (x->a_auto) {
        x->pos = x->lo + x->size - b - x->m1 - size;
        return;
    }
    if (x->b_auto) {
        x->pos = x->lo + a + x->m0;
        return;
    }
    f32 room = x->size - a - b - size - x->m0 - x->m1;
    if (aa && ab) {
        if (room >= 0 || x->block)
            x->m0 = x->m1 = room / 2;
        else if (x->rev)
            x->m0 = room;
        else
            x->m1 = room;
    } else if (aa)
        x->m0 = room;
    else if (ab)
        x->m1 = room;
    else {
        x->pos = aligned(x, x->lo + a, x->lo + x->size - b, x->m0 + size + x->m1) + x->m0;
        return;
    }
    x->pos = x->lo + a + x->m0;
}

/**
 * The padding box of the containing block in page coordinates.
 * @param cb (const LBox*)
 * @param b (const LBox*)
 * @return (Rect)
 */
static Rect cb_rect(const LBox* cb, const LBox* b) {
    if (b->area) {
        Point p = ly_phys(cb, b->area->x, b->area->y, b->area->w, b->area->h);
        return cb->wm ? (Rect){p.x, p.y, b->area->h, b->area->w}
                      : (Rect){p.x, p.y, b->area->w, b->area->h};
    }
    if (cb->b.kind == BOX_INLINE) {
        const LBox* c = ly_container(cb);
        const Box* q  = &cb->b;

        const Frag* fr = c->b.frags;
        int f = -1, l = -1;
        for (int i = 0; i < c->b.nfrags; i++)
            if (fr[i].kind == FRAG_INLINE && fr[i].box == q) {
                if (f < 0)
                    f = i;
                l = i;
            }
        if (f < 0)
            return (Rect){cb->ax, cb->ay, cb->pw, cb->ph};
        bool v = c->wm != 0, rtl = (q->cs->direction == 1) != (c->wm == 3);
        f32 s = rtl ? -INFINITY : INFINITY, e = -s;
        for (int i = f; i <= l; i++)
            if (fr[i].kind == FRAG_INLINE && fr[i].box == q) {
                f32 lo = v ? fr[i].r.y : fr[i].r.x, hi = lo + (v ? fr[i].r.h : fr[i].r.w);
                if (fr[i].line == fr[f].line)
                    s = rtl ? MAX(s, hi) : MIN(s, lo);
                if (fr[i].line == fr[l].line)
                    e = rtl ? MIN(e, lo) : MAX(e, hi);
            }
        f32 lo = MIN(s, e) + (v ? q->bt : q->bl), hi = MAX(s, e) - (v ? q->bb : q->br);
        if (rtl ? e > s : s > e)
            hi = lo = s;
        Rect a = fr[f].r, z = fr[l].r;
        f32 x0 = v ? MIN(a.x, z.x) + q->bl : lo, x1 = v ? MAX(a.x + a.w, z.x + z.w) - q->br : hi,
            y0 = v ? lo : a.y + q->bt, y1 = v ? hi : z.y + z.h - q->bb;
        return (Rect){c->ax + x0, c->ay + y0, MAX(0, x1 - x0), MAX(0, y1 - y0)};
    }
    if (cb->b.kind == BOX_VIEWPORT)
        return (Rect){0, 0, MAX(0, cb->pw - cb->b.sb_w), MAX(0, cb->ph - cb->b.sb_h)};
    const Box* q = &cb->b;
    f32 sl       = ly_rtl(cb) && !cb->wm ? q->sb_w : 0;
    f32 bl = q->bl, bt = q->bt, br = q->br, bb = q->bb;
    if (cb->b.kind == BOX_TABLE_WRAPPER)
        bl = bt = br = bb = 0;
    if (cb->split && !cb->wm)
        return (Rect){cb->ox + bl, cb->oy + bt, MAX(0, cb->w - bl - br), MAX(0, cb->h - bt - bb)};
    return (Rect){cb->ax + bl + sl, cb->ay + bt, MAX(0, cb->pw - bl - br - q->sb_w),
                  MAX(0, cb->ph - bt - bb - q->sb_h)};
}

/**
 * min/max of the physical width or height, as a border box size.
 * @param b (const LBox*)
 * @param horizontal (bool)
 * @param v (f32)
 * @param cb (Rect)
 * @return (f32)
 */
static f32 clamp_phys(const LBox* b, bool horizontal, f32 v, Rect cb) {
    const ComputedStyle* s = b->b.cs;
    f32 e                  = (horizontal != (b->wm != 0)) ? ly_edge_w(b) : ly_edge_h(b),
        basis              = horizontal ? cb.w : cb.h;
    Len lo = horizontal ? s->min_w : s->min_h, hi = horizontal ? s->max_w : s->max_h;
    f32 add = s->box_sizing == 1 ? 0 : e;
    if (hi.kind == LEN_PX || len_has_pct(hi))
        v = MIN(v, len_resolve(hi, basis) + add);
    if (lo.kind == LEN_PX || len_has_pct(lo))
        v = MAX(v, len_resolve(lo, basis) + add);
    return MAX(v, e);
}

/**
 * The size that `width` and `height` give in the units of the drawing. Its place here does without
 * the transforms in between.
 * @param L (Layout*)
 * @param b (LBox*)
 * @return (void)
 */
static void foreign(Layout* L, LBox* b) {
    LBox* svg              = ly_parent(b);
    const ComputedStyle* s = b->b.cs;
    Rect r                 = box_content_rect(&svg->b);
    f32 vw = svg->pw - (svg->b.w - r.w), vh = svg->ph - (svg->b.h - r.h), x = 0, y = 0;
    for (const Node* n = b->b.node->parent; n; n = n->parent)
        if (el_is_svg(n, T_svg)) {
            f32 v[4];
            if (svg_view_box((const Element*)n, v)) {
                vw = v[2];
                vh = v[3];
            }
            break;
        }
    css_parse_length(style_text(s, PROP_svg_x), s->font_size, &x);
    css_parse_length(style_text(s, PROP_svg_y), s->font_size, &y);
    ly_edges(L, b, 0);
    f32 w = MAX(0, len_resolve(s->width, vw)), h = MAX(0, len_resolve(s->height, vh));
    if (len_is_auto(s->width))
        w = 0;
    if (len_is_auto(s->height))
        h = 0;
    Space sp = ly_space(b->pwm ? h : w, b->pwm ? w : h);
    sp.fix_w = b->pwm ? h : w;
    sp.fix_h = b->pwm ? w : h;
    ly_layout(L, b, &sp);
    b->pw   = w;
    b->ph   = h;
    b->ax   = svg->ax + r.x + x;
    b->ay   = svg->ay + r.y + y;
    b->b.ml = b->b.mr = b->b.mt = b->b.mb = 0;
}

typedef struct StaticPos {
    f32 x, y, kx, ky;
} StaticPos;

/**
 * Return the static position of a box on the page; r is the rectangle of its containing block.
 * @param L (const Layout*)
 * @param b (const LBox*)
 * @param r (Rect)
 * @param uncut (bool)
 * @return (StaticPos)
 */
static StaticPos static_position(const Layout* L, const LBox* b, Rect r, bool uncut) {
    const LBox *cb = LB(b->b.cb), *p = ly_container(b);
    if (cb == L->root && ly_in_top_layer(b)) {
        const LBox* root = LB(cb->b.first);
        const f32 k      = root && ly_rtl(root) ? 1 : 0;
        const f32 kx     = !cb->wm       ? k
                           : cb->wm == 1 ? 1
                                         : 0,
                  ky     = !cb->wm       ? 0
                           : cb->wm == 3 ? 1 - k
                                         : k;
        return (StaticPos){r.x + kx * r.w, r.y + ky * r.h, kx, ky};
    }
    const Point at = ly_phys(p, b->sx, b->sy, 0, 0);
    Point sh       = ly_strip_move(p, b->sy);
    if (uncut) {
        const Point a = ly_strip_shift(cb->strip, cb->strip_y),
                    z = ly_strip_shift(p->strip, p->strip_y);
        sh            = (Point){a.x - z.x, a.y - z.y};
    }
    StaticPos o = {at.x + sh.x, at.y + sh.y, (f32)b->salign_x / 2, (f32)b->salign_y / 2};
    if (p->wm) {
        const f32 t = o.kx;
        o.kx        = p->wm == 1 ? 1 - o.ky : o.ky;
        o.ky        = p->wm == 3 ? 1 - t : t;
    }
    const LBox* q = ly_parent(b);
    if (q && q != p) {
        o.x += q->acc_x;
        o.y += q->acc_y;
    }
    return o;
}

/**
 * Collect what positions a box along one physical axis, x or y, of its containing block r.
 * @param b (const LBox*)
 * @param r (Rect)
 * @param st (StaticPos)
 * @param x (bool)
 * @return (Axis)
 */
static Axis oof_axis(const LBox* b, Rect r, StaticPos st, bool x) {
    const LBox* cb         = LB(b->b.cb);
    const ComputedStyle* s = b->b.cs;
    const bool rtl         = cb->b.cs->direction == 1;
    const bool block       = x == (cb->wm != 0);
    const Len a = s->inset[x ? SIDE_LEFT : SIDE_TOP], z = s->inset[x ? SIDE_RIGHT : SIDE_BOTTOM];
    const bool rev = !x ? cb->wm && rtl != (cb->wm == 3) : cb->wm ? cb->wm == 1 : rtl;
    return (Axis){.lo       = x ? r.x : r.y,
                  .size     = x ? r.w : r.h,
                  .a        = a,
                  .b        = z,
                  .ma       = s->margin[x ? SIDE_LEFT : SIDE_TOP],
                  .mb       = s->margin[x ? SIDE_RIGHT : SIDE_BOTTOM],
                  .rev      = rev,
                  .block    = block,
                  .st       = x ? st.x : st.y,
                  .k        = x ? st.kx : st.ky,
                  .self     = block ? s->align_self : s->justify_self,
                  .self_rev = ly_self_rev(b, x),
                  .unsafe   = ly_unsafe(s, block ? PROP_align_self : PROP_justify_self),
                  .scrolls  = ly_is_scroller(cb),
                  .a_auto   = len_is_auto(a),
                  .b_auto   = len_is_auto(z),
                  .pin      = OOF_FREE,
                  .outer_lo = x ? r.x : r.y,
                  .outer_hi = x ? r.x + r.w : r.y + r.h};
}

/**
 * Take over what an anchor says about an axis.
 * @param a (Axis*)
 * @param g (const OofGuide*)
 * @param y (bool)
 * @return (void)
 */
static void guide(Axis* a, const OofGuide* g, bool y) {
    const u8 kind     = a->self.kind;
    const bool middle = kind == AL_ANCHOR_CENTER && g->anchored,
               plain  = kind == AL_AUTO || kind == AL_NORMAL;
    a->outer_lo       = y ? g->outer.y : g->outer.x;
    a->outer_hi       = a->outer_lo + (y ? g->outer.h : g->outer.w);
    a->center         = g->center[y];
    if (middle || (g->filled[y] && plain))
        a->pin = middle ? OOF_AT_CENTER : g->pin[y];
    if (a->pin != OOF_FREE)
        a->self.kind = AL_START;
    else if (kind == AL_ANCHOR_CENTER)
        a->self.kind = AL_CENTER;
    if (g->filled[y] || middle) {
        const Len none = {.kind = LEN_PX};
        a->a           = a->a_auto ? none : a->a;
        a->b           = a->b_auto ? none : a->b;
        a->a_auto = a->b_auto = false;
        a->ma                 = len_is_auto(a->ma) ? none : a->ma;
        a->mb                 = len_is_auto(a->mb) ? none : a->mb;
    }
}

/**
 * Take over what an anchor says about both axes, and note the room there is.
 * @param x (Axis*)
 * @param y (Axis*)
 * @param g (OofGuide*)
 * @return (bool) false: nothing else is asked
 */
static bool guided(Axis* x, Axis* y, OofGuide* g) {
    guide(x, g, false);
    guide(y, g, true);
    g->room_w = room_for(x);
    g->room_h = room_for(y);
    return !g->measure;
}

/**
 * Tell whether a margin box is between the insets.
 * @param a (const Axis*) solved
 * @param size (f32) of the border box
 * @return (bool)
 */
static bool has_room(const Axis* a, f32 size) {
    const f32 slack = 0.02f, lo = a->a_auto ? a->outer_lo : a->lo + inset(a->a, a->size),
              hi = a->b_auto ? a->outer_hi : a->lo + a->size - inset(a->b, a->size);
    return a->pos - a->m0 >= lo - slack && a->pos + size + a->m1 <= hi + slack;
}

/**
 * Tell whether a box is that of an HTML form control.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool is_form_control(const LBox* b) {
    const Node* n = b->b.node;
    return is_el(n) && !b->b.pseudo && ((const Element*)n)->ns == NS_HTML &&
           (b->is_control || el_is(n, T_input) || el_is(n, T_progress) || el_is(n, T_meter) ||
            el_is(n, T_button));
}

/**
 * Tell in which axes a box with auto sizes stretches between its insets.
 * @param b (const LBox*)
 * @param x (const Axis*)
 * @param y (const Axis*)
 * @param ox (bool*)
 * @param oy (bool*)
 * @return (void)
 */
static void stretched_axes(const LBox* b, const Axis* x, const Axis* y, bool* ox, bool* oy) {
    const ComputedStyle* s = b->b.cs;

    const bool fixed_size = !is_form_control(b) && (b->b.is_replaced || b->shrinks);
    const bool aw = len_is_auto(s->width), ah = len_is_auto(s->height);
    bool sx = !x->a_auto && !x->b_auto &&
              (fixed_size ? x->self.kind == AL_STRETCH : ly_stretches(x->self));
    bool sy = !y->a_auto && !y->b_auto &&
              (fixed_size ? y->self.kind == AL_STRETCH : ly_stretches(y->self));
    if (s->aspect_ratio > 0) {
        if (sx && aw && !ah)
            sx = false;
        else if (sx && sy) {
            if (b->wm)
                sx = x->self.kind == AL_STRETCH;
            else
                sy = y->self.kind == AL_STRETCH;
        } else if (sy && !aw)
            sy = false;
    }
    *ox = sx && aw;
    *oy = sy && ah;
}

/**
 * Return the border box size of a stretched box along an axis, within its limits.
 * @param b (LBox*)
 * @param a (const Axis*)
 * @param r (Rect)
 * @param basis (f32)
 * @param x (bool)
 * @return (f32)
 */
static f32 stretched_size(LBox* b, const Axis* a, Rect r, f32 basis, bool x) {
    const ComputedStyle* s = b->b.cs;
    const f32 margins      = len_resolve(a->ma, basis) + len_resolve(a->mb, basis),
              edges        = x == !b->wm ? ly_edge_w(b) : ly_edge_h(b);
    return clamp_phys(
        b, x, ly_sized(b, x ? s->width : s->height, MAX(0, room_for(a) - margins), edges, a->size),
        r);
}

/**
 * Have a box cut where pages end when its top is known before its layout. What is fixed is on every
 * page, and stays whole.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param y (const Axis*)
 * @param basis (f32)
 * @param sp (Space*)
 * @return (void)
 */
static void cut_by_pages(Layout* L, LBox* b, const Axis* y, f32 basis, Space* sp) {
    if (!L->pages || LB(b->b.cb)->split || ly_parent(b)->wm || b->b.cs->position == POS_FIXED ||
        !ly_cuts(b) || (y->a_auto && (!y->b_auto || y->k != 0)))
        return;
    const f32 top = (y->a_auto ? y->st : y->lo + inset(y->a, y->size)) + len_resolve(y->ma, basis);
    if (top < 0)
        return;
    sp->frag_h = ly_page_room(L->pages);
    sp->frag_y = -top;
    sp->pages  = L->pages;
}

/**
 * Lay out and place an out-of-flow box; its containing block and container are in place.
 * @param L (Layout*)
 * @param b (LBox*)
 * @return (void)
 */
void ly_oof(Layout* L, LBox* b) {
    if (ly_is_foreign(b)) {
        foreign(L, b);
        return;
    }
    LBox* cb = LB(b->b.cb);
    if (cb->cut) {
        ly_hide(b);
        return;
    }
    if (ly_is_anchored(b)) {
        ly_place_anchored(L, b);
        return;
    }
    ly_place_oof(L, b, NULL);
    ly_see(L, b, true);
}

/**
 * Return the containing block of an out-of-flow box.
 * @param b (const LBox*)
 * @return (Rect) in page coordinates
 */
Rect ly_oof_area(const LBox* b) { return cb_rect(LB(b->b.cb), b); }

/**
 * Put a box that has its size where its insets, margins and alignment say.
 * @param b (LBox*)
 * @param x (Axis*)
 * @param y (Axis*)
 * @param basis (f32) what percentages of margins refer to
 * @param g (OofGuide*) or NULL
 * @return (void)
 */
static void take_place(LBox* b, Axis* x, Axis* y, f32 basis, OofGuide* g) {
    const bool swap = b->wm != 0;
    b->pw           = swap ? b->h : b->w;
    b->ph           = swap ? b->w : b->h;
    solve(x, b->pw, basis);
    solve(y, b->ph, basis);
    b->ax   = x->pos;
    b->ay   = y->pos;
    b->b.ml = x->m0;
    b->b.mr = x->m1;
    b->b.mt = y->m0;
    b->b.mb = y->m1;
    if (g)
        g->fits = has_room(x, b->pw) && has_room(y, b->ph);
}

/**
 * Lay out a box of a given height again when that is over its limits.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param sp (Space*)
 * @return (void)
 */
static void limit_height(Layout* L, LBox* b, Space* sp) {
    if (!b->orth && is_def(sp->fix_h) && !b->b.is_replaced) {
        const f32 h = ly_clamp_h(L, b, sp, sp->fix_h, b->content_h);
        if (h != sp->fix_h) {
            sp->fix_h = h;
            ly_layout(L, b, sp);
        }
    }
}

/**
 * Lay out and place an out-of-flow box in its containing block.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param g (OofGuide*) or NULL
 * @return (void)
 */
void ly_place_oof(Layout* L, LBox* b, OofGuide* g) {
    LBox* cb               = LB(b->b.cb);
    const ComputedStyle* s = b->b.cs;
    const Rect r           = g ? g->in : cb_rect(cb, b);
    const f32 basis        = cb->wm && cb->b.kind != BOX_INLINE ? r.h : r.w;
    const bool uncut   = cb->strip && cb->split && !cb->wm && ly_container(b)->strip == cb->strip;
    const StaticPos st = static_position(L, b, r, uncut);
    Axis x = oof_axis(b, r, st, true), y = oof_axis(b, r, st, false);
    if (g && !guided(&x, &y, g))
        return;
    bool sx, sy;
    stretched_axes(b, &x, &y, &sx, &sy);
    ly_edges(L, b, basis);
    const f32 fw = sx ? stretched_size(b, &x, r, basis, true) : INDEF,
              fh = sy ? stretched_size(b, &y, r, basis, false) : INDEF;
    const u8 pwm = ly_parent(b)->wm;
    Space sp     = ly_space(pwm ? r.h : r.w, pwm ? r.w : r.h);
    sp.edge      = basis;
    sp.avail_w   = pwm ? room_for(&y) : room_for(&x);
    sp.avail_h   = pwm ? room_for(&x) : room_for(&y);
    sp.fix_w     = pwm ? fh : fw;
    sp.fix_h     = pwm ? fw : fh;
    sp.flags     = SP_SHRINK;
    if (sx && !b->wm && !pwm && len_is_auto(s->height))
        sp.fix_w = ly_clamp_w(L, b, &sp, ly_transferred(L, b, &sp, fw));
    cut_by_pages(L, b, &y, basis, &sp);
    ly_layout(L, b, &sp);
    limit_height(L, b, &sp);
    take_place(b, &x, &y, basis, g);
    ly_strip_place(b, uncut ? cb : NULL);
}
