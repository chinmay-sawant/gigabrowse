#include "internal.h"

typedef struct FItem {
    LBox* c;
    f32 base, hypo, lo, hi, main, cross;
    f32 mm, mc;
    f32 bpos;
    bool blow;
    f32 pm, pc;
    Align as;
    f64 scaled;
    bool frozen, stretch, auto_m0, auto_m1, auto_c0, auto_c1, basis_def, strut;
    i8 viol;
} FItem;

typedef struct FlexLine {
    int from, to;
    f32 cross, pos, lo, hi;
    f32 used;
} FlexLine;

typedef struct Flex {
    Layout* L;
    LBox* b;
    Inner* in;
    bool row, mrev, crev, srev_m, srev_c, wrap;
    f32 mgap, cgap, M, C;
    int least;
    bool balance;
    FItem* it;
    int n;
    FlexLine* ln;
    int nl;
} Flex;

/**
 * Compute where the first of n parts starts and the gap between them for free space room.
 * @param a (Align)
 * @param room (f32)
 * @param n (int)
 * @param before (f32*)
 * @param between (f32*)
 * @return (void)
 */
void ly_distribute(Align a, f32 room, int n, f32* before, f32* between) {
    *before = *between = 0;
    if (n <= 0)
        return;
    u8 k = a.kind;
    if (room < 0 &&
        (a.safe || k == AL_BETWEEN || k == AL_AROUND || k == AL_EVENLY || k == AL_STRETCH))
        return;
    switch (k) {
    case AL_CENTER:
        *before = room / 2;
        break;
    case AL_END:
    case AL_FLEX_END:
    case AL_LAST_BASELINE:
        *before = room;
        break;
    case AL_BETWEEN:
        if (n > 1)
            *between = room / (f32)(n - 1);
        break;
    case AL_AROUND:
        *between = room / (f32)n;
        *before  = *between / 2;
        break;
    case AL_EVENLY:
        *before = *between = room / (f32)(n + 1);
        break;
    default:
        break;
    }
}

/**
 * Return which share of the room lies before a box along one axis, from its low end.
 * @param kind (u8)
 * @param srev (bool)
 * @param flexrev (bool)
 * @param selfrev (bool)
 * @return (f32)
 */
static f32 align_k(u8 kind, bool srev, bool flexrev, bool selfrev) {
    switch (kind) {
    case AL_CENTER:
    case AL_ANCHOR_CENTER:
        return 0.5f;
    case AL_START:
        return srev;
    case AL_END:
        return !srev;
    case AL_SELF_START:
        return selfrev;
    case AL_SELF_END:
        return !selfrev;
    case AL_LEFT:
        return 0;
    case AL_RIGHT:
        return 1;
    case AL_FLEX_END:
    case AL_LAST_BASELINE:
        return !flexrev;
    default:
        return flexrev;
    }
}

/**
 * Resolve a sizing property along one axis of the parent to a border box size, or INDEF.
 * @param L (Layout*)
 * @param c (LBox*)
 * @param x (bool)
 * @param v (Len)
 * @param sp (const Space*)
 * @param content (f32)
 * @return (f32)
 */
f32 ly_len_axis(Layout* L, LBox* c, bool x, Len v, const Space* sp, f32 content) {
    Space s = ly_own_space(c, sp);
    return x != (bool)c->orth ? ly_len_w(L, c, v, &s) : ly_len_h(L, c, v, &s, content);
}

/**
 * Apply the min and max sizes along one axis of the parent to a border box size.
 * @param L (Layout*)
 * @param c (LBox*)
 * @param x (bool)
 * @param v (f32)
 * @param sp (const Space*)
 * @param content (f32)
 * @return (f32)
 */
f32 ly_clamp_axis(Layout* L, LBox* c, bool x, f32 v, const Space* sp, f32 content) {
    Space s = ly_own_space(c, sp);
    s.fix_w = s.fix_h = INDEF;
    return x != (bool)c->orth ? ly_clamp_w(L, c, &s, v) : ly_clamp_h(L, c, &s, v, content);
}

/**
 * Return the borders and padding of a child along one axis of the parent.
 * @param c (const LBox*)
 * @param x (bool)
 * @return (f32)
 */
f32 ly_edge_axis(const LBox* c, bool x) { return x != (bool)c->orth ? ly_edge_w(c) : ly_edge_h(c); }

/**
 * Return the aspect ratio of a box, natural ones included, in own axes; 0 when none.
 * @param c (const LBox*)
 * @return (f32)
 */
f32 ly_box_ratio(const LBox* c) {
    f32 r = ly_ratio(c);
    if (c->b.is_replaced && c->ri.ratio > 0 && (!r || c->ls->aspect_auto))
        r = c->wm ? 1 / c->ri.ratio : c->ri.ratio;
    return r;
}

/**
 * Return the border box size along x that the aspect ratio gives for the other size.
 * @param c (const LBox*)
 * @param x (bool)
 * @param other (f32)
 * @return (f32)
 */
f32 ly_ratio_size(const LBox* c, bool x, f32 other) {
    f32 r = ly_box_ratio(c), ew = ly_edge_w(c), eh = ly_edge_h(c);
    bool border = c->ls->box_sizing == 1 && ly_ratio(c) > 0 && !c->ls->aspect_auto;
    if (x != (bool)c->orth)
        return border ? MAX(other * r, ew) : MAX(0, other - eh) * r + ew;
    return border ? MAX(other / r, eh) : MAX(0, other - ew) / r + eh;
}

/**
 * Tell whether a child is a scroll container along one axis of its parent.
 * @param c (const LBox*)
 * @param x (bool)
 * @return (bool)
 */
bool ly_scrolls_axis(const LBox* c, bool x) {
    if ((c->b.is_replaced && c->b.kind != BOX_SVG_ROOT) || c->b.kind == BOX_TABLE_WRAPPER)
        return false;
    u8 o = x ? c->ps->overflow_x : c->ps->overflow_y;
    if (c->is_control)
        o = x != (bool)c->orth ? c->ovf_x : c->ovf_y;
    return o != OVF_VISIBLE && o != OVF_CLIP;
}

/**
 * Lay out a child on trial: its sizes and baselines hold, its content may be clobbered.
 * @param L (Layout*)
 * @param c (LBox*)
 * @param sp (const Space*)
 * @return (void)
 */
void ly_try(Layout* L, LBox* c, const Space* sp) {
    L->measuring++;
    ly_layout(L, c, sp);
    L->measuring--;
}

/**
 * Return the baseline of an item along an axis in pos; true when it aligns from the low side.
 * @param b (const LBox*)
 * @param c (const LBox*)
 * @param x (bool)
 * @param last (bool)
 * @param pos (f32*)
 * @return (bool)
 */
bool ly_item_baseline(const LBox* b, const LBox* c, bool x, bool last, f32* pos) {
    f32 size = x ? ly_pw(c) : ly_ph(c);
    bool low = true;
    if (x == (bool)c->orth) {
        bool flip = x ? c->wm == 1 : b->wm != c->wm;
        f32 v     = last ? c->base2 : c->base1;
        if (isnan(v))
            v = b->wm && !text_sideways(b->b.cs) ? size / 2 : c->wm == 2 ? 0 : size;
        else if (ly_scrolls_axis(c, x))
            v = MAX(0, MIN(v, size));
        *pos = flip ? size - v : v;
        low  = !flip;
    } else if (!x)
        *pos = !b->wm ? size : text_sideways(b->b.cs) ? b->wm == 2 ? 0 : size : size / 2;
    else {
        *pos = !b->wm ? 0 : text_sideways(b->b.cs) ? size : size / 2;
        low  = b->wm || !ly_rtl(b);
    }
    return low != last;
}

/**
 * Return the order of an item, 0 for anonymous ones.
 * @param c (const LBox*)
 * @return (i32)
 */
static i32 order_of(const LBox* c) { return c->b.anonymous ? 0 : c->b.cs->order; }

/**
 * Store the in-flow children in order-modified order in *out, to be freed; returns their number.
 * @param b (LBox*)
 * @param out (LBox***)
 * @return (int)
 */
int ly_items(LBox* b, LBox*** out) {
    int n       = 0;
    bool sorted = true;
    LBox* prev  = NULL;
    EACH_CHILD (c, b)
        if (!c->b.oof) {
            n++;
            if (prev && order_of(c) < order_of(prev))
                sorted = false;
            prev = c;
        }
    LBox** v = xmalloc((size_t)MAX(n, 1) * sizeof *v);
    n        = 0;
    EACH_CHILD (c, b)
        if (!c->b.oof)
            v[n++] = c;
    if (!sorted) {
        LBox** t = xmalloc((size_t)n * sizeof *t);
        for (int w = 1; w < n; w *= 2) {
            for (int i = 0; i < n; i += 2 * w) {
                int a = i, m = MIN(i + w, n), e = MIN(i + 2 * w, n), d = m;
                for (int k = i; k < e; k++)
                    t[k] = d >= e || (a < m && order_of(v[a]) <= order_of(v[d])) ? v[a++] : v[d++];
            }
            LBox** s = v;
            v        = t;
            t        = s;
        }
        free(t);
    }
    *out = v;
    return n;
}

/**
 * Return the space for sizing items, with the cross axis shared among the lines.
 * @param F (const Flex*)
 * @return (Space)
 */
static Space item_space(const Flex* F) {
    Space s = ly_space(F->in->w, F->in->h);
    s.flags = SP_SHRINK;
    if (F->least > 1) {
        f32 gaps = F->cgap * (f32)(F->least - 1);
        if (!F->row && isfinite(s.avail_w))
            s.avail_w = MAX(0, s.avail_w - gaps) / (f32)F->least;
        if (F->row && is_def(F->C))
            s.avail_h = MAX(0, F->C - gaps) / (f32)F->least;
    }
    return s;
}

/**
 * Tell whether the main size of an item counts as definite for its content.
 * @param F (const Flex*)
 * @param it (const FItem*)
 * @return (bool)
 */
static bool main_def(const Flex* F, const FItem* it) {
    return F->row || is_def(F->in->h) || it->basis_def;
}

/**
 * Return the space for an item of its final main size and this cross size, INDEF when open.
 * @param F (const Flex*)
 * @param it (const FItem*)
 * @param cross (f32)
 * @return (Space)
 */
static Space sized_space(const Flex* F, const FItem* it, f32 cross) {
    Space s = item_space(F);
    if (F->row) {
        s.fix_w = it->main;
        s.fix_h = cross;
    } else {
        s.fix_h = it->main;
        s.fix_w = cross;
        if (!main_def(F, it))
            s.flags |= SP_SOFT_H;
    }
    return s;
}

/**
 * Return the border box size of a laid out item along the cross axis.
 * @param F (const Flex*)
 * @param c (const LBox*)
 * @return (f32)
 */
static f32 cross_of(const Flex* F, const LBox* c) { return F->row ? ly_ph(c) : ly_pw(c); }

/**
 * Return the width or height property of a child, along x of the parent or not.
 * @param c (const LBox*)
 * @param x (bool)
 * @return (Len)
 */
static Len size_prop(const LBox* c, bool x) { return x ? c->ps->width : c->ps->height; }

/**
 * Height of c when its height properties are ignored: the content size of a column item.
 * @param F (Flex*)
 * @param it (FItem*)
 * @param sp (const Space*)
 * @return (f32)
 */
static f32 content_main(Flex* F, FItem* it, const Space* sp) {
    LBox* c = it->c;
    if (F->row)
        return ly_outer_minmax(F->L, c, sp).max;
    Space s = *sp;
    s.flags |= SP_IGNORE_H;
    f32 w, h;
    ly_measure(F->L, c, &s, &w, &h);
    ly_edges(F->L, c, F->in->w);
    return h;
}

/**
 * The sizing properties of a table are on the grid box in the wrapper, and it never gets smaller
 * than its content.
 * @param F (Flex*)
 * @param it (FItem*)
 * @param sp (const Space*)
 * @return (void)
 */
static void table_item(Flex* F, FItem* it, const Space* sp) {
    Layout* L = F->L;
    LBox *c = it->c, *t = NULL;
    EACH_CHILD (k, c)
        if (k->b.kind == BOX_TABLE)
            t = k;
    if (!t) {
        it->base = it->hypo = it->main = 0;
        it->lo                         = 0;
        it->hi                         = INFINITY;
        return;
    }
    bool x    = F->row;
    Len basis = c->b.anonymous ? (Len){.kind = LEN_AUTO} : c->b.cs->flex_basis;
    Space s   = *sp;
    f32 w, h;
    if (x && !c->orth) {
        s.avail_w = INFINITY;
        w         = ly_used_w(L, c, &s);
        s.flags |= SP_IGNORE_W;
        s.avail_w = 0;
        it->lo    = ly_used_w(L, c, &s);
    } else {
        ly_measure(L, c, &s, &w, &h);
        if (!x)
            w = h;
        s.flags |= x ? SP_IGNORE_W : SP_IGNORE_H;
        f32 mw, mh;
        ly_measure(L, c, &s, &mw, &mh);
        it->lo = x ? mw : mh;
        if (!x && len_is_auto(c->ps->height))
            w = mh;
    }
    ly_edges(L, t, F->in->w);
    it->base = w;
    if (basis.kind == LEN_PX || len_has_pct(basis) ||
        (basis.kind == LEN_STRETCH && len_has_arg(basis))) {
        f32 v = ly_len_axis(L, t, x, basis, sp, INDEF);
        if (is_def(v)) {
            it->base      = v;
            it->basis_def = true;
        }
    }
    Len lo = x ? c->ps->min_w : c->ps->min_h, hi = x ? c->ps->max_w : c->ps->max_h;
    f32 v = lo.kind == LEN_AUTO ? INDEF : ly_len_axis(L, t, x, lo, sp, INDEF);
    if (is_def(v))
        it->lo = MAX(it->lo, v);
    v        = hi.kind == LEN_NONE ? INDEF : ly_len_axis(L, t, x, hi, sp, INDEF);
    it->hi   = is_def(v) ? v : INFINITY;
    it->hypo = it->main = MAX(MIN(it->base, it->hi), it->lo);
}

/**
 * The limits of the cross size act on the main size v through the aspect ratio.
 * @param F (const Flex*)
 * @param c (LBox*)
 * @param sp (const Space*)
 * @param v (f32)
 * @return (f32)
 */
static f32 transferred(const Flex* F, LBox* c, const Space* sp, f32 v) {
    const bool x           = F->row;
    const ComputedStyle* s = c->ps;
    Len lo = x ? s->min_h : s->min_w, hi = x ? s->max_h : s->max_w;
    f32 q = hi.kind == LEN_NONE ? INDEF : ly_len_axis(F->L, c, !x, hi, sp, INDEF);
    if (is_def(q))
        v = MIN(v, ly_ratio_size(c, x, q));
    q = lo.kind == LEN_AUTO ? INDEF : ly_len_axis(F->L, c, !x, lo, sp, INDEF);
    return is_def(q) ? MAX(v, ly_ratio_size(c, x, q)) : v;
}

/**
 * Read the margins and the cross axis alignment of an item, and whether it is stretched.
 * @param F (const Flex*)
 * @param it (FItem*)
 * @return (void)
 */
static void read_alignment(const Flex* F, FItem* it) {
    LBox* c                = it->c;
    const ComputedStyle* s = c->ps;
    const bool x           = F->row;
    ly_margins(c, F->in->w);
    ly_edges(F->L, c, F->in->w);
    const f32 mx = c->m.l + c->m.r, my = c->m.t + c->m.b;
    it->mm        = x ? mx : my;
    it->mc        = x ? my : mx;
    const Len* mg = s->margin;
    it->auto_m0   = len_is_auto(mg[x ? SIDE_LEFT : SIDE_TOP]);
    it->auto_m1   = len_is_auto(mg[x ? SIDE_RIGHT : SIDE_BOTTOM]);
    it->auto_c0   = len_is_auto(mg[x ? SIDE_TOP : SIDE_LEFT]);
    it->auto_c1   = len_is_auto(mg[x ? SIDE_BOTTOM : SIDE_RIGHT]);
    it->as =
        c->b.anonymous || s->align_self.kind == AL_AUTO ? F->b->ls->align_items : s->align_self;
    if (it->as.kind == AL_NORMAL || it->as.kind == AL_AUTO)
        it->as.kind = AL_STRETCH;
    const Len cs = size_prop(c, !x);
    it->stretch  = (it->as.kind == AL_STRETCH && len_is_auto(cs) && !it->auto_c0 && !it->auto_c1) ||
                  (cs.kind == LEN_STRETCH && !len_has_arg(cs) && !cs.calc);
}

/**
 * Return the cross size of an item where it is definite, else INDEF; a stretched one goes to sp.
 * @param F (const Flex*)
 * @param it (const FItem*)
 * @param sp (Space*)
 * @return (f32)
 */
static f32 definite_cross(const Flex* F, const FItem* it, Space* sp) {
    LBox* c      = it->c;
    const bool x = F->row;
    const Len cs = size_prop(c, !x);
    if (it->stretch && !F->wrap && is_def(F->C)) {
        const f32 cross = ly_clamp_axis(F->L, c, !x, MAX(F->C - it->mc, 0), sp, INDEF);
        *(x ? &sp->fix_h : &sp->fix_w) = cross;
        return cross;
    }
    if (len_is_auto(cs))
        return INDEF;
    const f32 cross = ly_len_axis(F->L, c, !x, cs, sp, INDEF);
    return is_def(cross) ? ly_clamp_axis(F->L, c, !x, cross, sp, INDEF) : cross;
}

/**
 * Tell whether a size is min-content, max-content or fit-content.
 * @param l (Len)
 * @return (bool)
 */
static bool by_content(Len l) { return l.kind >= LEN_MIN_CONTENT && l.kind <= LEN_FIT_CONTENT; }

/**
 * Return the flex base size (9.2 step 3); content gets the content height if it had to be measured.
 * @param F (Flex*)
 * @param it (FItem*)
 * @param sp (const Space*)
 * @param cross (f32)
 * @param content (f32*)
 * @return (f32)
 */
static f32 flex_base(Flex* F, FItem* it, const Space* sp, f32 cross, f32* content) {
    Layout* L       = F->L;
    LBox* c         = it->c;
    const bool x    = F->row;
    const f32 ratio = ly_box_ratio(c), of = x ? F->in->w : F->M, edge = ly_edge_axis(c, x);
    const Len own = c->b.anonymous ? (Len){.kind = LEN_AUTO} : c->b.cs->flex_basis,

              basis = own.kind == LEN_AUTO ? size_prop(c, x) : own;
    const bool open = basis.kind == LEN_AUTO || basis.kind == LEN_CONTENT, kw = by_content(basis);
    if (kw && !x)
        *content = content_main(F, it, sp);
    f32 v         = open ? INDEF
                         : ly_len_axis(L, c, x, basis, sp,
                               is_def(*content) ? *content - ly_edge_axis(c, false) : INDEF);
    it->basis_def = is_def(v) && !kw;
    if (!is_def(v)) {
        if (ratio > 0 && is_def(cross)) {
            v             = ly_ratio_size(c, x, cross);
            it->basis_def = !c->b.is_replaced;
        } else if (!x && ratio > 0 && !c->b.is_replaced) {
            f32 w, h;
            Space t = *sp;
            t.flags |= SP_IGNORE_H;
            ly_measure(L, c, &t, &w, &h);
            ly_edges(L, c, F->in->w);
            v = ly_ratio_size(c, false, w);
        } else {
            v = *content = content_main(F, it, sp);
            if (ratio > 0 && !c->b.is_replaced)
                v = transferred(F, c, sp, v);
        }
        if (open)
            v = ly_sized(c, basis, v, edge, of);
    }
    return own.kind == LEN_AUTO ? ly_sized(c, own, v, edge, of) : v;
}

/**
 * Return the automatic minimum size of an item (4.5), at most it->hi.
 * @param F (Flex*)
 * @param it (FItem*)
 * @param sp (const Space*)
 * @param cross (f32)
 * @param content (f32)
 * @return (f32)
 */
static f32 auto_minimum(Flex* F, FItem* it, const Space* sp, f32 cross, f32 content) {
    LBox* c      = it->c;
    const bool x = F->row;
    if (ly_scrolls_axis(c, x))
        return 0;
    const Len ms    = size_prop(c, x);
    const f32 ratio = ly_box_ratio(c), edge = ly_edge_axis(c, x);
    f32 spec = len_is_auto(ms)
                   ? INDEF
                   : ly_len_axis(F->L, c, x, ms, sp, is_def(content) ? content - edge : INDEF);
    if (!is_def(spec) && c->b.is_replaced && ratio > 0 && is_def(cross))
        spec = ly_ratio_size(c, x, cross);
    spec = is_def(spec) ? MIN(spec, it->hi) : it->hi;
    f32 want;
    if (spec <= edge)
        want = edge;
    else {
        want = x                 ? ly_outer_minmax(F->L, c, sp).min
               : is_def(content) ? content
                                 : content_main(F, it, sp);
        if (ratio > 0 && is_def(cross) && !c->b.is_replaced)
            want = MAX(want, ly_ratio_size(c, x, cross));
    }
    if (ratio > 0)
        want = transferred(F, c, sp, want);
    return MIN(want, spec);
}

/**
 * Return the width that keywords in the limits of a column item with a ratio go by: that of its
 * content height, whichever size it was asked for last.
 * @param F (const Flex*)
 * @param c (LBox*)
 * @param sp (const Space*)
 * @return (f32)
 */
static f32 content_width(const Flex* F, LBox* c, const Space* sp) {
    if (F->row || c->orth || ly_ratio(c) <= 0 ||
        (!by_content(c->ps->min_h) && !by_content(c->ps->max_h)))
        return c->w;
    Space s = *sp;
    s.flags |= SP_IGNORE_H;
    f32 w, h;
    ly_measure(F->L, c, &s, &w, &h);
    ly_edges(F->L, c, F->in->w);
    return w;
}

/**
 * Resolve the flex base size, hypothetical size and limits of an item (9.2 step 3, 4.5).
 * @param F (Flex*)
 * @param it (FItem*)
 * @return (void)
 */
static void base_size(Flex* F, FItem* it) {
    LBox* c                = it->c;
    const ComputedStyle* s = c->ps;
    const bool x           = F->row;
    Space sp               = item_space(F);
    read_alignment(F, it);
    const f32 cross = definite_cross(F, it, &sp);
    if (c->b.kind == BOX_TABLE_WRAPPER) {
        table_item(F, it, &sp);
        return;
    }
    f32 content  = INDEF;
    it->base     = flex_base(F, it, &sp, cross, &content);
    const Len lo = x ? s->min_w : s->min_h, hi = x ? s->max_w : s->max_h;
    const f32 edge = ly_edge_axis(c, x);
    if (!x && (by_content(hi) || by_content(lo)) && !is_def(content))
        content = content_main(F, it, &sp);
    const f32 inner = is_def(content) ? content - edge : INDEF, limit_w = content_width(F, c, &sp),
              laid = c->w;
    c->w           = limit_w;
    it->hi         = hi.kind == LEN_NONE ? INDEF : ly_len_axis(F->L, c, x, hi, &sp, inner);
    if (!is_def(it->hi))
        it->hi = INFINITY;
    c->w = laid;
    if (lo.kind == LEN_AUTO) {
        it->lo = auto_minimum(F, it, &sp, cross, content);
        it->lo = ly_sized(c, lo, MAX(it->lo, edge), edge, x ? F->in->w : F->M);
    } else {
        c->w   = limit_w;
        it->lo = ly_len_axis(F->L, c, x, lo, &sp, inner);
        c->w   = laid;
        if (!is_def(it->lo))
            it->lo = 0;
    }
    it->lo   = MAX(it->lo, edge);
    it->hypo = MAX(MIN(it->base, it->hi), it->lo);
    it->main = it->hypo;
}

/**
 * Return the room an item takes on its line, never negative.
 * @param it (const FItem*)
 * @return (f32)
 */
static f32 taken(const FItem* it) { return MAX(0, it->hypo + it->mm); }

/**
 * How many lines items need that never get smaller than nothing.
 * @param F (const Flex*)
 * @param room (f32)
 * @return (int)
 */
static int lines_for(const Flex* F, f32 room) {
    int n   = 1;
    f32 sum = 0;
    for (int i = 0; i < F->n; i++) {
        f32 w = taken(&F->it[i]);
        if (i && sum + F->mgap + w > room + 0.01f) {
            n++;
            sum = w;
        } else
            sum += w + (i ? F->mgap : 0);
    }
    return n;
}

/**
 * The least room in which F->least lines are enough: the size of a balanced container that is sized
 * by its content.
 * @param F (const Flex*)
 * @return (f32)
 */
static f32 balanced_room(const Flex* F) {
    f32 lo = 0, hi = F->mgap * (f32)MAX(F->n - 1, 0);
    for (int i = 0; i < F->n; i++) {
        f32 w = taken(&F->it[i]);
        lo    = MAX(lo, w);
        hi += w;
    }
    if (F->least <= 1)
        return hi;
    if (lines_for(F, lo) <= F->least)
        return lo;
    for (int k = 0; k < 40 && hi - lo > 0.005f; k++) {
        f32 m = (lo + hi) / 2;
        if (lines_for(F, m) <= F->least)
            hi = m;
        else
            lo = m;
    }
    return ceilf(hi * 64) / 64;
}

enum { MAX_BALANCE = 1 << 21 };

/**
 * css-flexbox-2 9.7: ends[k] gets the end of line k, so that the sum of the squares of the room
 * left over is the least.
 * @param F (const Flex*)
 * @param room (f32)
 * @param nl (int)
 * @param ends (int*)
 * @return (bool)
 */
static bool balance_lines(const Flex* F, f32 room, int nl, int* ends) {
    int n = F->n;
    if ((i64)n * nl > MAX_BALANCE)
        return false;
    f64 *sum = xmalloc((size_t)(n + 1) * 3 * sizeof *sum), *cost = sum + n + 1,
        *next = cost + n + 1;
    int* pick = xmalloc((size_t)(n + 1) * (size_t)nl * sizeof *pick);
    i64 steps = 0;
    sum[0]    = 0;
    for (int i = 0; i < n; i++)
        sum[i + 1] = sum[i] + (f64)taken(&F->it[i]);
    for (int i = 0; i <= n; i++)
        next[i] = i == n ? 0 : INFINITY;
    for (int k = nl - 1; k >= 0 && steps < 8 * MAX_BALANCE; k--) {
        cost[n] = INFINITY;
        for (int i = n - 1; i >= 0; i--) {
            f64 best = INFINITY;
            int at   = i + 1;
            for (int e = i + 1; e <= n; e++, steps++) {
                f64 left = (f64)room - (sum[e] - sum[i] + (f64)F->mgap * (e - i - 1));
                if (left < -0.01 && e > i + 1)
                    break;
                f64 v = left * left + next[e];
                if (isfinite(v) && v <= best + 0.01) {
                    best = MIN(v, best);
                    at   = e;
                }
            }
            cost[i]                                       = best;
            pick[(size_t)k * (size_t)(n + 1) + (size_t)i] = at;
        }
        f64* t = cost;
        cost   = next;
        next   = t;
    }
    bool ok = steps < 8 * MAX_BALANCE && isfinite(next[0]);
    for (int k = 0, i = 0; ok && k < nl; k++)
        ends[k] = i = pick[(size_t)k * (size_t)(n + 1) + (size_t)i];
    free(sum);
    free(pick);
    return ok;
}

/**
 * Distribute the items over lines (9.3), balanced if asked for; allocates F->ln.
 * @param F (Flex*)
 * @param room (f32)
 * @return (void)
 */
static void break_lines(Flex* F, f32 room) {
    if (F->balance && F->n && isfinite(room)) {
        int nl    = MIN(MAX(lines_for(F, room), F->least), F->n),
            *ends = xmalloc((size_t)nl * sizeof *ends);
        bool ok   = balance_lines(F, room, nl, ends);
        if (ok) {
            F->ln = xcalloc((size_t)nl, sizeof *F->ln);
            F->nl = nl;
            for (int k = 0, i = 0; k < nl; k++) {
                FlexLine* l = &F->ln[k];
                l->from     = i;
                l->to       = ends[k];
                l->used     = F->mgap * (f32)(l->to - l->from - 1);
                for (; i < l->to; i++)
                    l->used += F->it[i].hypo + F->it[i].mm;
            }
        }
        free(ends);
        if (ok)
            return;
    }
    F->ln       = xcalloc((size_t)(F->wrap ? MAX(F->n, 1) : 1), sizeof *F->ln);
    F->nl       = 1;
    FlexLine* l = &F->ln[0];
    f32 sum     = 0;
    bool any    = false;
    for (int i = 0; i < F->n; i++) {
        f32 w = F->it[i].hypo + F->it[i].mm;
        if (!F->it[i].strut) {
            if (F->wrap && any && sum + F->mgap + w > room + 0.01f) {
                l++;
                F->nl++;
                l->from = i;
                sum     = 0;
            } else if (any)
                sum += F->mgap;
            any = true;
        }
        sum += w;
        l->to   = i + 1;
        l->used = sum;
    }
}

/**
 * Return the number of items on a line that are not collapsed.
 * @param F (const Flex*)
 * @param l (const FlexLine*)
 * @return (int)
 */
static int unstrutted(const Flex* F, const FlexLine* l) {
    int n = 0;
    for (int i = l->from; i < l->to; i++)
        n += !F->it[i].strut;
    return n;
}

/**
 * Resolve the flexible lengths of one line (9.7).
 * @param F (Flex*)
 * @param l (const FlexLine*)
 * @return (void)
 */
static void flex_line(Flex* F, const FlexLine* l) {
    f32 gaps = F->mgap * (f32)MAX(unstrutted(F, l) - 1, 0);
    if (l->to <= l->from)
        return;
    f64 free0 = F->M - gaps;
    bool grow = l->used < F->M;
    for (int i = l->from; i < l->to; i++) {
        FItem* it              = &F->it[i];
        const ComputedStyle* s = it->c->b.cs;
        bool anon              = it->c->b.anonymous;
        f32 fac                = anon ? !grow : grow ? s->flex_grow : s->flex_shrink;
        it->frozen = it->strut || fac == 0 || (grow ? it->base > it->hypo : it->base < it->hypo);
        it->scaled = grow ? fac : (f64)fac * MAX(0, it->base - ly_edge_axis(it->c, F->row));
        it->main   = it->frozen ? it->hypo : it->base;
        free0 -= it->main + it->mm;
    }
    int left = 0;
    for (int i = l->from; i < l->to; i++)
        left += !F->it[i].frozen;

    for (int round = 0; left && round < 2000; round++) {
        f64 room = F->M - gaps, factors = 0, scaled = 0, total = 0;
        for (int i = l->from; i < l->to; i++) {
            FItem* it = &F->it[i];
            room -= it->mm + (it->frozen ? it->main : it->base);
            if (it->frozen)
                continue;
            factors += grow                 ? it->c->b.cs->flex_grow
                       : it->c->b.anonymous ? 1
                                            : it->c->b.cs->flex_shrink;
            scaled += it->scaled;
        }
        if (factors < 1 && fabs(free0 * factors) < fabs(room))
            room = free0 * factors;
        for (int i = l->from; i < l->to; i++) {
            FItem* it = &F->it[i];
            if (it->frozen)
                continue;
            f64 v    = it->base + (scaled > 0 ? room * (it->scaled / scaled) : 0),
                c    = MAX(MIN(v, (f64)it->hi), (f64)it->lo);
            it->viol = c > v ? 1 : c < v ? -1 : 0;
            it->main = (f32)c;
            total += c - v;
        }
        for (int i = l->from; i < l->to; i++) {
            FItem* it = &F->it[i];
            if (it->frozen)
                continue;
            if (fabs(total) < 1e-6 || (total > 0 ? it->viol > 0 : it->viol < 0)) {
                it->frozen = true;
                left--;
            }
        }
    }
}

/**
 * Tell whether an item takes part in baseline alignment.
 * @param F (const Flex*)
 * @param it (const FItem*)
 * @return (bool)
 */
static bool base_aligned(const Flex* F, const FItem* it) {
    (void)F;
    return (it->as.kind == AL_BASELINE || it->as.kind == AL_LAST_BASELINE) && !it->auto_c0 &&
           !it->auto_c1;
}

/**
 * Take the baseline of a laid out item and the side it aligns from.
 * @param F (const Flex*)
 * @param it (FItem*)
 * @return (void)
 */
static void read_baseline(const Flex* F, FItem* it) {
    it->blow = ly_item_baseline(F->b, it->c, !F->row, it->as.kind == AL_LAST_BASELINE, &it->bpos) !=
               (F->crev != F->srev_c);
}

/**
 * Return the distance from the margin edge on the alignment side to the baseline.
 * @param F (const Flex*)
 * @param it (const FItem*)
 * @return (f32)
 */
static f32 up_of(const Flex* F, const FItem* it) {
    const Edges* m = &it->c->m;
    return it->blow ? (F->row ? m->t : m->l) + it->bpos
                    : (F->row ? m->b : m->r) + it->cross - it->bpos;
}

/**
 * Return the distance from the baseline to the margin edge opposite the alignment side.
 * @param F (const Flex*)
 * @param it (const FItem*)
 * @return (f32)
 */
static f32 down_of(const Flex* F, const FItem* it) { return it->cross + it->mc - up_of(F, it); }

/**
 * Tell whether the cross size of an item has to be found by laying it out.
 * @param F (const Flex*)
 * @param it (const FItem*)
 * @return (bool)
 */
static bool needs_cross(const Flex* F, const FItem* it) {
    return !(it->stretch && !F->wrap && is_def(F->C));
}

/**
 * Find the cross size of a line and the extents of its baselines (9.4 steps 7 and 8).
 * @param F (Flex*)
 * @param l (FlexLine*)
 * @return (void)
 */
static void line_cross(Flex* F, FlexLine* l) {
    f32 big = 0, up[2] = {-INFINITY, -INFINITY}, dn[2] = {-INFINITY, -INFINITY};
    for (int i = l->from; i < l->to; i++) {
        FItem* it = &F->it[i];
        LBox* c   = it->c;
        if (it->strut) {
            big = MAX(big, it->cross);
            continue;
        }
        if (!needs_cross(F, it))
            continue;
        Space sp = sized_space(F, it, INDEF);
        ly_try(F->L, c, &sp);
        it->cross = cross_of(F, c);
        if (base_aligned(F, it)) {
            read_baseline(F, it);
            up[it->blow] = MAX(up[it->blow], up_of(F, it));
            dn[it->blow] = MAX(dn[it->blow], down_of(F, it));
        } else
            big = MAX(big, it->cross + it->mc);
    }
    for (int k = 0; k < 2; k++)
        if (isfinite(up[k]))
            big = MAX(big, up[k] + dn[k]);
    l->lo    = up[1];
    l->hi    = up[0];
    l->cross = MAX(big, 0);
}

/**
 * left and right mean line-left and line-right in the inline axis, the physical sides in a
 * horizontal block axis, and start in a vertical one.
 * @param F (const Flex*)
 * @param k (u8)
 * @return (u8)
 */
static u8 main_sideways(const Flex* F, u8 k) {
    if (k != AL_LEFT && k != AL_RIGHT)
        return k;
    if (!F->row && !F->b->wm)
        return AL_START;
    bool high = (k == AL_RIGHT) != (!F->row && F->b->wm == 1);
    return high != F->mrev ? AL_FLEX_END : AL_FLEX_START;
}

/**
 * Place the items of a line along the main axis: auto margins, then justify-content (9.5).
 * @param F (Flex*)
 * @param l (FlexLine*)
 * @return (void)
 */
static void place_main(Flex* F, FlexLine* l) {
    int autos = 0, n = unstrutted(F, l);
    f32 room = F->M - F->mgap * (f32)MAX(n - 1, 0);
    for (int i = l->from; i < l->to; i++) {
        FItem* it = &F->it[i];
        room -= it->main + it->mm;
        autos += it->strut ? 0 : it->auto_m0 + it->auto_m1;
    }
    f32 share = autos && room > 0 ? room / (f32)autos : 0, at, gap;
    if (share > 0)
        room = 0;
    Align jc = F->b->ls->justify_content;
    jc.kind  = main_sideways(F, jc.kind);
    if (jc.kind == AL_START || jc.kind == AL_END)
        jc.kind = (jc.kind == AL_END) != (F->srev_m != F->mrev) ? AL_FLEX_END : AL_FLEX_START;
    if (room < 0 && jc.safe)
        jc.kind = F->srev_m != F->mrev ? AL_FLEX_END : AL_FLEX_START, jc.safe = false;
    ly_distribute(jc, room, n, &at, &gap);
    for (int i = l->from; i < l->to; i++) {
        FItem* it = &F->it[i];
        LBox* c   = it->c;
        f32 a0 = it->auto_m0 ? share : 0, a1 = it->auto_m1 ? share : 0;
        if (it->strut)
            a0 = a1 = 0;
        if (F->row) {
            c->m.l += a0;
            c->m.r += a1;
        } else {
            c->m.t += a0;
            c->m.b += a1;
        }
        f32 outer = it->main + it->mm + a0 + a1;
        it->pm    = F->mrev ? F->M - at - outer : at;
        if (!it->strut)
            at += outer + gap + F->mgap;
    }
}

/**
 * Place the items of a line along the cross axis: auto margins, then align-self (9.6).
 * @param F (Flex*)
 * @param l (FlexLine*)
 * @return (void)
 */
static void place_cross(Flex* F, FlexLine* l) {
    for (int i = l->from; i < l->to; i++) {
        FItem* it = &F->it[i];
        LBox* c   = it->c;
        f32 room = l->cross - it->cross - it->mc, *m0 = F->row ? &c->m.t : &c->m.l,
            *m1 = F->row ? &c->m.b : &c->m.r;
        if (it->strut) {
            it->pc = l->pos;
            continue;
        }
        if (it->auto_c0 || it->auto_c1) {
            if (room > 0) {
                f32 v = it->auto_c0 && it->auto_c1 ? room / 2 : room;
                if (it->auto_c0)
                    *m0 += v;
                if (it->auto_c1)
                    *m1 += v;
                it->pc = l->pos;
            } else
                it->pc = l->pos + (F->srev_c ? room : 0);
            continue;
        }
        if (base_aligned(F, it)) {
            read_baseline(F, it);
            it->pc = it->blow ? l->pos + l->lo - up_of(F, it)
                              : l->pos + l->cross - l->hi + up_of(F, it) - it->cross - it->mc;
            continue;
        }
        u8 k = it->as.kind;
        if (room < 0 && it->as.safe)
            k = AL_START;
        bool self = ly_self_rev_in(c, F->b, !F->row);
        it->pc    = l->pos + room * align_k(k, F->srev_c, F->crev, self);
    }
}

/**
 * Set the static position of an out-of-flow child as if it were the only item (4.1).
 * @param F (Flex*)
 * @param c (LBox*)
 * @return (void)
 */
static void place_static(Flex* F, LBox* c) {
    f32 mk, ck;
    u8 jc = F->b->ls->justify_content.kind;
    jc    = main_sideways(F, jc);
    if (jc == AL_BETWEEN)
        jc = AL_FLEX_START;
    if (jc == AL_AROUND || jc == AL_EVENLY)
        jc = AL_CENTER;
    mk        = align_k(jc, F->srev_m, F->mrev, false);
    Align as  = c->ps->align_self.kind == AL_AUTO ? F->b->ls->align_items : c->ps->align_self;
    bool self = ly_self_rev_in(c, F->b, !F->row);
    ck        = align_k(as.kind, F->srev_c, F->crev, self);
    f32 kx = F->row ? mk : ck, ky = F->row ? ck : mk;
    c->sx       = ly_cx(F->b) + kx * (F->row ? F->M : F->C);
    c->sy       = ly_cy(F->b) + ky * (F->row ? F->C : F->M);
    c->salign_x = (u8)(2 * kx);
    c->salign_y = (u8)(2 * ky);
}

/**
 * Return the used content height of the container for this height of the content.
 * @param F (Flex*)
 * @param content (f32)
 * @return (f32)
 */
static f32 inner_h(Flex* F, f32 content) {
    LBox* b = F->b;
    return MAX(0, ly_used_h(F->L, b, F->in->sp, content) - ly_edge_h(b) - ly_sb_h(b));
}

/**
 * Resolve a gap; normal and percentages of an indefinite size count as 0.
 * @param g (Len)
 * @param basis (f32)
 * @return (f32)
 */
f32 ly_gap(Len g, f32 basis) {
    return g.kind == LEN_NORMAL || g.kind == LEN_AUTO || (len_has_pct(g) && !is_def(basis))
               ? (g.kind == LEN_CALC && !g.calc ? MAX(0, g.v) : 0)
               : MAX(0, len_resolve(g, basis));
}

/**
 * Set the directions of main and cross axis and the line options from the style.
 * @param F (Flex*)
 * @return (void)
 */
static void axes(Flex* F) {
    const ComputedStyle* s = F->b->ls;
    bool rtl               = ly_rtl(F->b);
    F->row                 = s->flex_dir < 2;
    F->wrap                = s->flex_wrap != 0;
    F->srev_m              = F->row && rtl;
    F->srev_c              = !F->row && rtl;
    F->mrev                = F->srev_m != (bool)(s->flex_dir & 1);
    F->crev                = F->srev_c != (s->flex_wrap == 2);
    F->balance             = s->flex_balance;
    F->least               = F->wrap ? MIN(MAX(s->flex_lines, 1), 100000) : 1;
}

/**
 * Find the cross size of all lines; a single line fills or is limited by the container.
 * @param F (Flex*)
 * @return (void)
 */
static void cross_sizes(Flex* F) {
    for (int i = 0; i < F->nl; i++)
        line_cross(F, &F->ln[i]);
    if (!F->wrap) {
        if (is_def(F->C))
            F->ln[0].cross = F->C;
        else
            F->ln[0].cross = MAX(MIN(F->ln[0].cross, F->in->max_h), F->in->min_h);
    }
}

/**
 * Size the items of all lines in the main axis, then the lines in the cross axis.
 * @param F (Flex*)
 * @return (void)
 */
static void size_lines(Flex* F) {
    for (int i = 0; i < F->nl; i++)
        flex_line(F, &F->ln[i]);
    cross_sizes(F);
}

/**
 * Lay the lines out again with a strut in place of each collapsed item (4.4).
 * @param F (Flex*)
 * @return (void)
 */
static void collapse_items(Flex* F) {
    for (int k = 0; k < F->nl; k++)
        for (int i = F->ln[k].from; i < F->ln[k].to; i++) {
            FItem* it = &F->it[i];
            if (it->c->b.cs->visibility != VIS_COLLAPSE || it->c->b.anonymous)
                continue;
            it->strut = true;
            it->cross = F->ln[k].cross;
            it->base = it->hypo = it->main = it->mm = it->mc = 0;
        }
    free(F->ln);
    break_lines(F, F->M);
    size_lines(F);
}

/**
 * Stretch or align the lines, which are sum high together, in the cross axis (9.4 step 9, 9.6).
 * @param F (Flex*)
 * @param sum (f32)
 * @param fixed (bool)
 * @return (void)
 */
static void align_lines(Flex* F, f32 sum, bool fixed) {
    f32 at = 0, gap = 0;
    const f32 room = F->C - sum;
    Align ac       = F->b->ls->align_content;
    if (!F->wrap) {
        if (F->nl && (!F->row || fixed))
            F->ln[0].cross = F->C;
    } else if (ac.kind == AL_NORMAL || ac.kind == AL_AUTO || ac.kind == AL_STRETCH) {
        for (int i = 0; i < F->nl && room > 0; i++)
            F->ln[i].cross += room / (f32)F->nl;
    } else {
        const bool rev = F->srev_c != F->crev;
        if (ac.kind == AL_START || ac.kind == AL_END)
            ac.kind = (ac.kind == AL_END) != rev ? AL_FLEX_END : AL_FLEX_START;
        if (room < 0 && ac.safe) {
            ac.kind = rev ? AL_FLEX_END : AL_FLEX_START;
            ac.safe = false;
        }
        ly_distribute(ac, room, F->nl, &at, &gap);
    }
    for (int i = 0; i < F->nl; i++) {
        FlexLine* l = &F->ln[i];
        l->pos      = F->crev ? F->C - at - l->cross : at;
        at += l->cross + gap + F->cgap;
    }
}

/**
 * Lay out an item at its final size in its line, stretched where it asks for that (9.4 step 11).
 * @param F (const Flex*)
 * @param l (const FlexLine*)
 * @param it (FItem*)
 * @return (void)
 */
static void layout_item(const Flex* F, const FlexLine* l, FItem* it) {
    Layout* L = F->L;
    LBox* c   = it->c;
    Space sp  = sized_space(F, it, INDEF);
    if (it->strut) {
        ly_layout(L, c, &sp);
        c->m = (Edges){0};
        return;
    }
    if (!F->row && F->wrap && !it->stretch && l->cross > sp.avail_w)
        sp.avail_w = l->cross;
    if (it->stretch) {
        ly_edges(L, c, F->in->w);
        const f32 v       = MAX(l->cross - it->mc, 0),
                  content = F->row != (bool)c->orth ? c->content_h : INDEF;
        it->cross         = ly_clamp_axis(L, c, !F->row, v, &sp, content);
        if (c->b.kind == BOX_TABLE_WRAPPER && !c->orth) {
            f32 w = 0, h = 0;
            if (F->row)
                ly_measure(L, c, &sp, &w, &h);
            else
                h = ly_outer_minmax(L, c, &sp).min;
            it->cross = MAX(it->cross, h);
        }
        *(F->row ? &sp.fix_h : &sp.fix_w) = it->cross;
    }
    ly_layout(L, c, &sp);
    it->cross = cross_of(F, c);
}

/**
 * Return the item that gives the container its first or last baseline (8.5).
 * @param F (const Flex*)
 * @param end (bool)
 * @return (const FItem*)
 */
static const FItem* baseline_item(const Flex* F, bool end) {
    const ComputedStyle* s = F->b->ls;
    const FlexLine* l      = &F->ln[end != (s->flex_wrap == 2) ? F->nl - 1 : 0];
    const bool rev         = end != (bool)(s->flex_dir & 1);
    const u8 want          = end ? AL_LAST_BASELINE : AL_BASELINE;
    for (int pass = 0; pass < 2 && F->row; pass++)
        for (int i = l->from; i < l->to; i++) {
            const FItem* it = &F->it[rev ? l->to - 1 - (i - l->from) : i];
            if (base_aligned(F, it) && !it->strut && (pass || it->as.kind == want))
                return it;
        }
    return &F->it[rev ? l->to - 1 : l->from];
}

/**
 * Return the height that the items of a single row ask for, whatever the height of the container.
 * @param F (const Flex*)
 * @return (f32)
 */
static f32 asked_height(const Flex* F) {
    f32 h = 0;
    for (int i = 0; i < F->n; i++) {
        const FItem* it = &F->it[i];
        const LBox* c   = it->c;
        if (!it->strut)
            h = MAX(h, it->mc + (it->stretch && !c->orth && !c->b.is_replaced
                                     ? c->content_h + ly_edge_h(c) + ly_sb_h(c)
                                     : it->cross));
    }
    return h;
}

/**
 * Lay out a flex container, its items and the static positions in it (section 9).
 * @param L (Layout*)
 * @param b (LBox*)
 * @param in (Inner*)
 * @return (void)
 */
static void flex_layout(Layout* L, LBox* b, Inner* in) {
    Flex F = {.L = L, .b = b, .in = in};
    axes(&F);
    const ComputedStyle* s = b->ls;
    const f32 e            = ly_edge_h(b) + ly_sb_h(b);
    F.mgap                 = F.row ? ly_gap(s->col_gap, in->w) : ly_gap(s->row_gap, in->h);
    F.cgap                 = F.row ? ly_gap(s->row_gap, in->h) : ly_gap(s->col_gap, in->w);

    const f32 fixed = is_def(in->h)           ? in->h
                      : is_def(in->sp->fix_h) ? MAX(0, in->sp->fix_h - e)
                                              : INDEF;
    F.M             = F.row ? in->w : fixed;
    F.C             = F.row ? fixed : in->w;
    LBox** kids;
    F.n            = ly_items(b, &kids);
    F.it           = xcalloc((size_t)MAX(F.n, 1), sizeof *F.it);
    bool collapsed = false;
    for (int i = 0; i < F.n; i++) {
        F.it[i].c = kids[i];
        base_size(&F, &F.it[i]);
        collapsed |= kids[i]->b.cs->visibility == VIS_COLLAPSE && !kids[i]->b.anonymous;
    }
    free(kids);
    if (F.balance && !is_def(F.M))
        F.M = inner_h(&F, balanced_room(&F));
    break_lines(&F, is_def(F.M) ? F.M : in->max_h);
    f32 natural = 0;
    for (int i = 0; i < F.nl; i++)
        natural = MAX(natural, F.ln[i].used);
    if (!is_def(F.M))
        F.M = inner_h(&F, natural);
    size_lines(&F);
    if (collapsed)
        collapse_items(&F);
    f32 sum = F.cgap * (f32)(F.nl - 1);
    for (int i = 0; i < F.nl; i++)
        sum += F.ln[i].cross;
    if (!is_def(F.C))
        F.C = inner_h(&F, sum);
    align_lines(&F, sum, is_def(fixed));
    for (int i = 0; i < F.nl; i++) {
        FlexLine* l = &F.ln[i];
        for (int k = l->from; k < l->to; k++)
            layout_item(&F, l, &F.it[k]);
        place_main(&F, l);
        place_cross(&F, l);
    }
    const f32 cx = ly_cx(b), cy = ly_cy(b);
    for (int i = 0; i < F.n; i++) {
        const FItem* it = &F.it[i];
        LBox* c         = it->c;
        c->x            = cx + (F.row ? it->pm : it->pc) + c->m.l;
        c->y            = cy + (F.row ? it->pc : it->pm) + c->m.t;
    }
    for (int end = 0; end < 2 && F.n; end++) {
        const LBox* c = baseline_item(&F, end)->c;
        f32 p;
        ly_item_baseline(b, c, false, end, &p);
        *(end ? &b->base2 : &b->base1) = c->y + p;
    }
    if (F.row && !F.wrap && is_def(fixed))
        sum = asked_height(&F);
    in->content_h = F.row ? sum : natural;
    if (b->center_y)
        in->content_h = MAX(in->content_h, F.row ? F.C : F.M);
    EACH_CHILD (c, b)
        if (c->b.oof)
            place_static(&F, c);
    free(F.it);
    free(F.ln);
}

/**
 * Keep the contribution of an item with a flex basis to what it can grow and shrink to (9.9.1).
 * @param it (const FItem*)
 * @param cs (const ComputedStyle*)
 * @param k (MinMax*)
 * @return (void)
 */
static void limit_contribution(const FItem* it, const ComputedStyle* cs, MinMax* k) {
    const f32 v = it->base + it->mm, lo = it->lo + it->mm, hi = it->hi + it->mm;
    if (cs->flex_shrink == 0) {
        k->min = MAX(k->min, v);
        k->max = MAX(k->max, v);
    }
    if (cs->flex_grow == 0) {
        k->min = MIN(k->min, v);
        k->max = MIN(k->max, v);
    }
    k->min = MAX(MIN(k->min, hi), lo);
    k->max = MAX(MIN(k->max, hi), lo);
}

/**
 * Return the width of all lines of a column container that is h high, INDEF: as high as it may be.
 * @param F (Flex*)
 * @param h (f32)
 * @return (f32)
 */
static f32 lines_width(Flex* F, f32 h) {
    const ComputedStyle* s = F->b->ls;
    f32 room               = h;
    if (!is_def(h)) {
        const Len hi = s->max_h;
        room         = hi.kind == LEN_PX ? MAX(0, hi.v - (s->box_sizing == 1 ? ly_edge_h(F->b) : 0))
                                         : INFINITY;
    }
    if (F->balance && !isfinite(room))
        room = balanced_room(F);
    break_lines(F, room);
    f32 w = F->cgap * (f32)(F->nl - 1);
    for (int i = 0; i < F->nl; i++) {
        if (is_def(F->M))
            flex_line(F, &F->ln[i]);
        line_cross(F, &F->ln[i]);
        w += F->ln[i].cross;
    }
    free(F->ln);
    return w;
}

/**
 * Return the min- and max-content width of a flex container (9.9.1).
 * @param L (Layout*)
 * @param b (LBox*)
 * @param h (f32)
 * @return (MinMax)
 */
static MinMax flex_minmax(Layout* L, LBox* b, f32 h) {
    Inner in = {.w = INDEF, .h = h, .max_h = INFINITY};
    Flex F   = {.L = L, .b = b, .in = &in, .M = INDEF, .C = INDEF};
    axes(&F);
    const ComputedStyle* s = b->ls;
    MinMax m               = {0, 0};
    LBox** kids;
    F.n    = ly_items(b, &kids);
    F.it   = xcalloc((size_t)MAX(F.n, 1), sizeof *F.it);
    F.mgap = ly_gap(F.row ? s->col_gap : s->row_gap, INDEF);
    F.cgap = ly_gap(F.row ? s->row_gap : s->col_gap, INDEF);
    if (F.row)
        F.C = h;
    else
        F.M = h;
    int gone      = 0;
    bool simulate = !F.row && F.wrap;
    for (int i = 0; i < F.n; i++) {
        FItem* it = &F.it[i];
        LBox* c = it->c         = kids[i];
        const ComputedStyle* cs = c->b.cs;
        bool anon               = c->b.anonymous,
             inflexible         = !anon && (cs->flex_grow == 0 || cs->flex_shrink == 0) && F.row;
        bool based =
            inflexible && cs->flex_basis.kind != LEN_AUTO && cs->flex_basis.kind != LEN_CONTENT;
        f32 fix = INDEF;
        if (simulate || based || (F.row && !F.wrap && is_def(h)))
            base_size(&F, it);
        if (F.row && it->stretch && !F.wrap && is_def(h)) {
            Space sp = item_space(&F);
            fix      = ly_clamp_axis(L, c, false, MAX(h - it->mc, 0), &sp, INDEF);
        }
        if (F.row && !anon && cs->visibility == VIS_COLLAPSE) {
            gone++;
            continue;
        }
        MinMax k = ly_contrib_h(L, c, h, fix);
        if (based)
            limit_contribution(it, cs, &k);
        if (F.row) {
            if (F.balance) {
                it->hypo = k.max;
                it->mm   = 0;
            }
            m.max += k.max;
            if (F.wrap)
                m.min = MAX(m.min, k.min);
            else
                m.min += k.min;
        } else {
            m.min = MAX(m.min, k.min);
            m.max = MAX(m.max, k.max);
        }
    }
    free(kids);
    if (F.row && F.n - gone > 1) {
        f32 g = F.mgap * (f32)(F.n - gone - 1);
        m.max += g;
        if (!F.wrap)
            m.min += g;
        if (F.balance && F.least > 1)
            m.max = balanced_room(&F);
    }
    if (simulate)
        m.max = lines_width(&F, h);
    free(F.it);
    return m;
}

const Algo ly_flex_algo = {flex_layout, flex_minmax};
