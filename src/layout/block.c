#include "internal.h"

typedef struct Flow {
    Layout* L;
    LBox* b;
    Inner* in;
    Bfc* bfc;
    f32 bx, by;
    f32 cx, cw, cbh, y, quirk_h;
    Strut st;
    bool at_top;
    bool cleared;
    LineSink sink;
    bool first_line;
    bool trim_a, trim_z;
    f32 page_w;
    bool begun, cut_next;
} Flow;

/**
 * Tell whether a box is a block in its parent's formatting context, its margins collapsing.
 * @param c (const LBox*)
 * @return (bool)
 */
static bool participates(const LBox* c) {
    return c->b.kind == BOX_BLOCK && !c->b.establishes_bfc && !c->b.is_replaced;
}

/**
 * Tell whether two lengths are equal within 0.01 px.
 * @param a (f32)
 * @param b (f32)
 * @return (bool)
 */
static bool near(f32 a, f32 b) { return fabsf(a - b) < 0.01f; }

/**
 * Anonymous blocks are ignored when percentages look for their containing block.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool see_through(const LBox* b) {
    return b->b.anonymous && b->b.kind == BOX_BLOCK && !b->b.establishes_bfc;
}

/**
 * Return where content placed next would start, from the border top of the container.
 * @param F (const Flow*)
 * @return (f32)
 */
static f32 flow_pos(const Flow* F) { return F->at_top ? F->y : F->y + strut_sum(F->st); }

/**
 * Take over the baselines of a child or line at y: the first one stays, the last one moves on.
 * @param b (LBox*)
 * @param y (f32)
 * @param b1 (f32)
 * @param b2 (f32)
 * @return (void)
 */
static void take_baseline(LBox* b, f32 y, f32 b1, f32 b2) {
    if (isnan(b1))
        return;
    if (isnan(b->base1))
        b->base1 = y + b1;
    if (!isnan(b2))
        b->base2 = y + b2;
}

/**
 * Adds the margins that end up above c's border edge to *out.
 * @param L (Layout*)
 * @param c (LBox*)
 * @param edge (f32)
 * @param bfc (const Bfc*)
 * @param out (Strut*)
 * @return (bool) true when c collapses through (all its margins are then in *out)
 */
static bool peek(Layout* L, LBox* c, f32 edge, const Bfc* bfc, Strut* out) {
    if (c->peek_gen == L->gen && c->peek_w == edge) {
        *out = strut_join(*out, c->peek);
        return c->peek_through;
    }
    const Edges m = c->m, pad = c->pad, bor = c->bor, sb = c->sb;
    ly_margins(c, edge);
    Strut s      = strut_add((Strut){0}, c->m.t);
    bool through = false;
    if (participates(c)) {
        ly_edges(L, c, edge);
        Space sp = ly_space(edge, INDEF);
        f32 cw   = c->pad.t + c->bor.t == 0 ? MAX(0, ly_used_w(L, c, &sp) - ly_edge_w(c)) : 0;
        through  = c->pad.t + c->bor.t == 0;
        if (through && c->b.has_inline_children) {
            Ifc* f = ly_ifc(L, c, false);
            for (int i = 0; i <= f->n && through; i++) {
                int j = i;
                while (j < f->n && f->items[j].type != IT_BLOCK)
                    j++;
                if (!ly_ifc_empty(f, i, j))
                    through = false;
                else if (j < f->n)
                    through = peek(L, f->items[j].box, cw, bfc, &s);
                i = j;
            }
        } else if (through)
            for (LBox* k = LB(c->b.first); k && through; k = ly_next(k)) {
                if (k->b.is_float || k->b.oof || k->b.kind == BOX_MARKER)
                    continue;
                through = peek(L, k, cw, bfc, &s);
            }
        if (through) {
            Len h = c->ls->height, mh = c->ls->min_h;
            through = !c->outside_marker && c->pad.b + c->bor.b == 0 && !ly_ratio(c) &&
                      !(h.kind == LEN_PX && h.v > 0) && !(mh.kind == LEN_PX && mh.v > 0);
        }
        c->peek_head = s;
        if (through)
            s = strut_add(s, c->m.b);
    }
    c->m            = m;
    c->pad          = pad;
    c->bor          = bor;
    c->sb           = sb;
    c->peek         = s;
    c->peek_gen     = L->gen;
    c->peek_w       = edge;
    c->peek_through = through;
    *out            = strut_join(*out, s);
    return through;
}

/**
 * css-align-3 6.1: justify-self on blocks.
 * @param F (const Flow*)
 * @param c (const LBox*)
 * @return (Align)
 */
static Align justify(const Flow* F, const LBox* c) {
    if (c->ps->justify_self.kind != AL_AUTO)
        return c->ps->justify_self;
    if (c->b.anonymous || ly_parent(c)->b.kind == BOX_INLINE)
        return (Align){.kind = AL_NORMAL};
    const LBox* p = F->b;
    while (p->b.anonymous && ly_parent(p))
        p = ly_parent(p);
    return p->b.cs->justify_items;
}

/**
 * What it means for the width of c: anything but stretching makes `auto` fit the content, and
 * `stretch` makes even form controls fill the line.
 * @param F (const Flow*)
 * @param c (LBox*)
 * @param sp (Space*)
 * @return (void)
 */
static void justify_width(const Flow* F, LBox* c, Space* sp) {
    Align a = justify(F, c);
    if (!ly_stretches(a))
        sp->flags |= SP_SHRINK;
    else if (a.kind == AL_STRETCH && (c->shrinks || c->is_control || c->orth) &&
             c->ps->width.kind == LEN_AUTO && c->b.kind != BOX_TABLE_WRAPPER) {
        f32 w     = MAX(0, F->cw - c->m.l - c->m.r);
        sp->fix_w = c->orth ? w : ly_clamp_w(F->L, c, sp, w);
    }
}

/**
 * css-sizing-4 6.1: `stretch` heights leave out the margins that can collapse with the parent's.
 * @param F (const Flow*)
 * @param c (LBox*)
 * @param sp (Space*)
 * @return (void)
 */
static void stretch_height(const Flow* F, LBox* c, Space* sp) {
    const ComputedStyle* s = c->ps;
    if (!is_def(F->cbh) || (s->height.kind != LEN_STRETCH && s->min_h.kind != LEN_STRETCH &&
                            s->max_h.kind != LEN_STRETCH))
        return;
    const LBox* b = F->b;
    bool open     = b->b.kind == BOX_BLOCK && !b->b.establishes_bfc;
    sp->avail_h   = F->cbh + (open && b->pad.t + b->bor.t == 0 ? c->m.t : 0) +
                    (open && b->pad.b + b->bor.b == 0 ? c->m.b : 0);
}

/**
 * Return the x of a child of width w between l and r, resolving auto margins and justify-self.
 * @param F (Flow*)
 * @param c (LBox*)
 * @param l (f32)
 * @param r (f32)
 * @param w (f32)
 * @return (f32)
 */
static f32 place_x(Flow* F, LBox* c, f32 l, f32 r, f32 w) {
    f32 room = r - l - w - c->m.l - c->m.r;
    bool al = len_is_auto(c->ps->margin[SIDE_LEFT]), ar = len_is_auto(c->ps->margin[SIDE_RIGHT]);
    if ((al || ar) && room > 0) {
        if (al)
            c->m.l = ar ? room / 2 : room;
        if (ar)
            c->m.r = room - (al ? c->m.l : 0);
        return l + c->m.l;
    }
    u8 ta    = F->b->b.cs->text_align;
    bool rtl = ly_rtl(F->b);
    Align a  = justify(F, c);
    f32 k    = rtl ? 1 : 0;
    if (!ly_stretches(a)) {
        if (room >= 0 || ly_unsafe(c->b.cs, PROP_justify_self))
            k = ly_align_k(a, rtl, ly_self_rev_in(c, F->b, true));
    } else if (room > 0 && a.kind != AL_STRETCH)
        k = ta == TA_WEBKIT_CENTER  ? 0.5f
            : ta == TA_WEBKIT_LEFT  ? 0
            : ta == TA_WEBKIT_RIGHT ? 1
                                    : k;
    return l + c->m.l + room * k;
}

/**
 * Lay out a float and place its margin box by CSS 2 9.5.1; false when it exceeds a given room.
 * @param L (Layout*)
 * @param c (LBox*)
 * @param f (Bfc*)
 * @param x (f32)
 * @param w (f32)
 * @param y (f32)
 * @param cbh (f32)
 * @param quirk_h (f32)
 * @param room (f32)
 * @param out (Rect*)
 * @return (bool)
 */
bool ly_place_float(Layout* L, LBox* c, Bfc* f, f32 x, f32 w, f32 y, f32 cbh, f32 quirk_h, f32 room,
                    Rect* out) {
    Space sp   = ly_space(w, cbh);
    sp.flags   = SP_SHRINK;
    sp.quirk_h = quirk_h;
    ly_layout(L, c, &sp);
    f32 mw = c->m.l + ly_pw(c) + c->m.r, mh = c->m.t + ly_ph(c) + c->m.b, y0 = y;
    if (f->f.n)
        y = MAX(y, vec_last(&f->f).top);
    if (c->ps->clear)
        y = MAX(y, ly_float_clear(f, c->ps->clear));
    if (f->pages)
        y = MAX(y, ly_page_break(f, NULL, c, y));
    if (f->dry || mh <= f->frag_h)
        y += ly_frag_push(f, y, mh);
    bool left = c->ps->float_ == FLOAT_LEFT;
    f32 at;
    for (;;) {
        f32 l = -INFINITY, r = INFINITY, next = ly_float_band(f, y, 0, &l, &r);
        at          = left ? MAX(x, l) : MIN(x + w, r) - mw;
        bool inside = at >= x - 0.01f && at + mw <= x + w + 0.01f, after = isfinite(left ? l : r);
        if (!isfinite(next) || (at >= l - 0.01f && at + mw <= r + 0.01f && (inside || !after)))
            break;
        y = next;
    }
    if (room >= 0 && (y > y0 + 0.01f || mw > room + 0.01f))
        return false;
    if (f->pages && (L->has_page_breaks || y + mh > ly_frag_next(f, y)) && ly_cuts(c)) {
        sp.frag_h = f->frag_h;
        sp.frag_y = f->frag_y - y - c->m.t;
        sp.pages  = f->pages;
        ly_layout(L, c, &sp);
        mh = c->m.t + ly_ph(c) + c->m.b;
    }
    *out = (Rect){at, y, mw, MAX(mh, 0)};
    ly_float_put(f, *out, left, c->b.cs->shape_outside ? ly_float_rows(L, c, w, mw, mh) : NULL);
    return true;
}

/**
 * Lay out and place a float met between the blocks of a container.
 * @param F (Flow*)
 * @param c (LBox*)
 * @return (void)
 */
static void flow_float(Flow* F, LBox* c) {
    Rect r;
    ly_place_float(F->L, c, F->bfc, F->bx + F->cx, F->cw, F->by + flow_pos(F), F->cbh, F->quirk_h,
                   INDEF, &r);
    c->x = r.x + c->m.l - F->bx;
    c->y = r.y + c->m.t - F->by;
}

/**
 * Where a line would start that holds nothing: for a box that was inline-level before it was taken
 * out of flow.
 * @param F (Flow*)
 * @param c (LBox*)
 * @param indent (bool)
 * @return (void)
 */
static void static_in_line(Flow* F, LBox* c, bool indent) {
    bool rtl = ly_rtl(F->b);
    f32 y = flow_pos(F), l = F->bx + F->cx, r = l + F->cw;
    if (F->bfc->f.n)
        ly_float_lines(F->bfc, F->by + y, 0, &l, &r);
    if (indent)
        *(rtl ? &r : &l) += (rtl ? -1 : 1) * len_resolve(F->b->ls->text_indent, F->cw);
    u8 ta       = F->b->b.cs->text_align;
    f32 k       = ta == TA_CENTER || ta == TA_WEBKIT_CENTER ? 0.5f
                  : ta == TA_LEFT || ta == TA_WEBKIT_LEFT   ? 0
                  : ta == TA_RIGHT || ta == TA_WEBKIT_RIGHT ? 1
                  : (ta == TA_END) != rtl                   ? 1
                                                            : 0;
    c->sx       = l + MAX(0, r - l) * k - F->bx;
    c->sy       = y;
    c->salign_x = rtl ? 2 : 0;
    c->salign_y = 0;
}

/**
 * Record the static position of an out-of-flow child.
 * @param F (Flow*)
 * @param c (LBox*)
 * @return (void)
 */
static void flow_static(Flow* F, LBox* c) {
    if (ly_inline_before_oof(c)) {
        static_in_line(F, c, F->first_line);
        return;
    }
    f32 kx      = ly_align_k(justify(F, c), ly_rtl(F->b), ly_self_rev_in(c, F->b, true)),
        ky      = ly_align_k(c->ps->align_self, false, ly_self_rev_in(c, F->b, false));
    c->sx       = F->cx + F->cw * kx;
    c->sy       = flow_pos(F);
    c->salign_x = (u8)(2 * kx);
    c->salign_y = (u8)(2 * ky);
}

/**
 * The first and the last child in flow are trimmed, or nothing is: an empty one is not skipped.
 * @param c (const LBox*)
 * @return (bool)
 */
static bool trimmable(const LBox* c) {
    return !c->b.oof && !c->b.is_float && c->b.kind != BOX_MARKER;
}

/**
 * Which trims reach into the child c. The last line is in it unless one comes behind.
 * @param F (Flow*)
 * @param c (LBox*)
 * @return (u32)
 */
static u32 trims(Flow* F, LBox* c) {
    u32 to = F->trim_a ? SP_TRIM_A : 0;
    if (!F->trim_z || !trimmable(c))
        return to;
    if (F->b->b.has_inline_children) {
        const Ifc* f = ly_ifc(F->L, F->b, false);
        int i        = 0;
        while (i < f->n && f->items[i].box != c)
            i++;
        if (i + 1 < f->n && !ly_ifc_empty(f, i + 1, f->n))
            return to;
    } else
        for (LBox* k = ly_next(c); k; k = ly_next(k))
            if (trimmable(k))
                return to;
    return to | SP_TRIM_Z;
}

/**
 * Set which text-box-trims act in this container, its own and those handed down.
 * @param F (Flow*)
 * @param from_parent (u32)
 * @return (void)
 */
static void own_trims(Flow* F, u32 from_parent) {
    const LBox* b = F->b;
    const int own = ly_box_trim(b);
    F->trim_a     = own & TRIM_START || (from_parent & SP_TRIM_A && b->pad.t + b->bor.t == 0);
    F->trim_z     = own & TRIM_END || (from_parent & SP_TRIM_Z && b->pad.b + b->bor.b == 0);
}

/**
 * Tell whether break-inside asks for keeping a box in one column, or on one page.
 * @param c (const LBox*)
 * @param f (const Bfc*)
 * @return (bool)
 */
static bool avoids_cut(const LBox* c, const Bfc* f) {
    const int v = c->b.cs->break_inside;
    return !c->b.anonymous &&
           (v == BREAK_AVOID || v == (f->pages ? BREAK_AVOID_PAGE : INSIDE_AVOID_COLUMN));
}

/**
 * A break before the first child is one before the parent, and so for the last.
 * @param c (const LBox*)
 * @param after (bool)
 * @return (bool)
 */
static bool breaks_at(const LBox* c, bool after) {
    for (int i = 0; c && i < 64; i++) {
        if (!c->b.anonymous &&
            (after ? c->b.cs->break_after : c->b.cs->break_before) == BREAK_COLUMN)
            return true;
        if (!participates(c) || c->b.has_inline_children)
            return false;
        const LBox* k = LB(after ? c->b.last : c->b.first);
        while (k && (k->b.oof || k->b.is_float || k->b.kind == BOX_MARKER))
            k = LB(after ? k->b.prev : k->b.next);
        c = k;
    }
    return false;
}

/**
 * Tell whether a box asks for a new page after itself.
 * @param c (const LBox*)
 * @return (bool)
 */
static bool forces_after(const LBox* c) {
    const int v = c->b.anonymous ? 0 : c->b.cs->break_after;
    return v >= BREAK_PAGE && v <= BREAK_VERSO;
}

/**
 * The same where the cuts are between pages.
 * @param F (Flow*)
 * @param c (const LBox*)
 * @return (f32)
 */
static f32 forced_page(Flow* F, const LBox* c) {
    const LBox* prev = NULL;
    for (const LBox* at = c; at && !prev; at = ly_parent(at)) {
        prev = LB(at->b.prev);
        while (prev && (prev->b.oof || (prev->b.is_float && !forces_after(prev)) ||
                        prev->b.kind == BOX_MARKER))
            prev = LB(prev->b.prev);
        const LBox* up = ly_parent(at);
        if (!up || (up->b.kind != BOX_INLINE && !up->b.anonymous))
            break;
    }
    if (!prev)
        return -INFINITY;
    return ly_page_break(F->bfc, prev, c, F->by + F->y);
}

/**
 * The highest place that a forced break leaves for c, in the BFC's space, its margin not counted.
 * @param F (Flow*)
 * @param c (const LBox*)
 * @return (f32)
 */
static f32 forced_top(Flow* F, const LBox* c) {
    Bfc* f = F->bfc;
    if (f->pages)
        return forced_page(F, c);
    if (!F->L->has_breaks)
        return -INFINITY;
    bool force  = F->cut_next || breaks_at(c, false);
    F->cut_next = breaks_at(c, true);
    f->pushed |= force;
    if (f->frag_h <= 0 && !f->dry)
        return -INFINITY;
    f32 y = F->by + F->y;
    if (!force || y <= f->frag_y + 0.01f)
        return -INFINITY;
    if (f->dry) {
        if (F->begun && (!f->cuts.n || vec_last(&f->cuts) < y))
            vec_push(&f->cuts, y);
        return -INFINITY;
    }
    return ly_frag_top(f, y) ? -INFINITY : ly_frag_next(f, y);
}

/**
 * A margin does not go on in the next column.
 * @param F (const Flow*)
 * @param pos (f32)
 * @return (f32)
 */
static f32 cut_margin(const Flow* F, f32 pos) {
    Bfc* f = F->bfc;
    if (F->at_top || pos <= F->y)
        return pos;
    f->deep = MAX(f->deep, F->by + pos);
    f->top_margin |= F->begun && F->y <= ly_cy(F->b) + 0.01f;
    if (f->frag_h <= 0)
        return pos;
    f32 y    = F->by + F->y;
    f32 next = ly_frag_top(f, y) && y > f->frag_y + 0.01f && F->begun ? y : ly_frag_next(f, y);
    if (F->by + pos <= next)
        return pos;
    f->pushed = true;
    return next - F->by;
}

/**
 * c has been laid out at y in the BFC's space: where it has to go instead, or -INFINITY.
 * @param F (const Flow*)
 * @param c (LBox*)
 * @param y (f32)
 * @param h (f32)
 * @return (f32)
 */
static f32 better_top(const Flow* F, LBox* c, f32 y, f32 h) {
    Bfc* f           = F->bfc;
    const bool whole = avoids_cut(c, f);
    f->tallest       = MAX(f->tallest, whole ? h : ly_edge_h(c));
    if (whole)
        f->deep = MAX(f->deep, y + h);
    if (f->frag_h <= 0)
        return -INFINITY;
    if (ly_frag_top(f, y))
        return whole ? ly_row_skip(f, y, h) : -INFINITY;
    f32 next = ly_frag_next(f, y), over = y + h - next;
    if (whole && over > 0.01f && h <= f->frag_h + 0.01f) {
        f->pushed = true;
        ly_short(f, y, over);
        return next;
    }
    f->pushed |= c->lead_push;
    if (f->pages && over <= 0.01f) {
        const f32 keep = ly_keep_below(F->L, c);
        if (keep > 0 && over + keep > 0.01f && h + keep <= f->frag_h)
            return next;
    }
    return c->lead_push ? next : -INFINITY;
}

/**
 * Give the content the width it has on the page that has y: pages may differ.
 * @param F (Flow*)
 * @param y (f32)
 * @return (f32) Space.page_w for a child there
 */
static f32 on_page(Flow* F, f32 y) {
    if (F->page_w <= 0)
        return 0;
    const f32 w = ly_page_w(F->bfc->pages, F->by + y - F->bfc->frag_y);
    F->cw       = MAX(F->in->w + w - F->page_w, 0);
    return w;
}

/**
 * Work out where a block will begin if its margins are what they seem to be.
 * @param F (Flow*)
 * @param c (LBox*)
 * @return (f32)
 */
static f32 likely_top(Flow* F, LBox* c) {
    Strut s = F->st;
    if (peek(F->L, c, F->cw, F->bfc, &s))
        s = strut_join(F->st, c->peek_head);
    return cut_margin(F, F->at_top ? F->y : F->y + strut_sum(s));
}

/**
 * Go on below a block that is in its place, with its margins still to be counted.
 * @param F (Flow*)
 * @param c (LBox*)
 * @param clearance (bool) its margin does not adjoin those above it
 * @return (void)
 */
static void go_below(Flow* F, LBox* c, bool clearance) {
    if (c->collapses) {
        if (clearance) {
            if (F->at_top) {
                F->b->top = F->st;
                F->at_top = false;
            }
            F->y       = c->y - strut_sum(c->head);
            F->st      = c->top;
            F->cleared = true;
        } else
            F->st = strut_join(F->st, c->top);
        return;
    }
    if (F->at_top) {
        F->b->top = clearance ? F->st : strut_join(F->st, c->top);
        F->at_top = false;
    }
    F->begun   = true;
    F->y       = c->y + c->h;
    F->st      = c->bottom;
    F->cleared = false;
    take_baseline(F->b, c->y, c->base1, c->base2);
}

/**
 * Lay out a block of the same formatting context, repeating it until its predicted top holds.
 * @param F (Flow*)
 * @param c (LBox*)
 * @param at (f32) where it has to go, NAN: where it comes
 * @return (void)
 */
static void flow_block(Flow* F, LBox* c, f32 at) {
    Layout* L        = F->L;
    Bfc* bfc         = F->bfc;
    const f32 forced = isnan(at) ? forced_top(F, c) : -INFINITY;
    const f32 page_w = on_page(F, isnan(at) ? MAX(forced - F->by, F->y) : at);
    Space sp         = ly_space(F->cw, F->cbh);
    sp.page_w        = page_w;
    if (F->trim_a || F->trim_z)
        sp.flags |= trims(F, c);
    sp.quirk_h = F->quirk_h;
    ly_margins(c, F->cw);
    ly_edges(L, c, F->cw);
    justify_width(F, c, &sp);
    stretch_height(F, c, &sp);
    f32 x       = place_x(F, c, F->cx, F->cx + F->cw, ly_used_w(L, c, &sp));
    Edges m     = c->m;
    f32 clear_y = c->ps->clear ? ly_float_clear(bfc, c->ps->clear) - F->by : -INFINITY, pos = 0;
    bool need = c->leaks_floats || bfc->f.n || bfc->frag_h > 0 || bfc->clamp, clearance = false;
    f32 floor_y     = isnan(at) ? forced + c->m.t - F->by : at;
    f32 est         = need ? MAX(MAX(likely_top(F, c), clear_y), floor_y) : 0;
    size_t nf       = bfc->f.n;
    const int clamp = bfc->clamp, lines = bfc->lines, fit = bfc->fit;
    const McMark mark = ly_mc_mark(bfc);
    const f32 deep    = bfc->deep;
    for (int i = 0;; i++) {
        sp.bfc   = bfc;
        sp.bfc_x = F->bx + x;
        sp.bfc_y = F->by + est;
        ly_layout(L, c, &sp);
        const bool spanned = ly_mc_sets(bfc) != mark.nsets;
        const f32 fh = bfc->frag_h, fy = bfc->frag_y;
        const ColRow* rows = bfc->rows;
        if (spanned) {
            bfc->frag_h = mark.frag_h;
            bfc->frag_y = mark.frag_y;
            bfc->rows   = mark.rows;
        }
        pos =
            F->at_top ? F->y : F->y + strut_sum(strut_join(F->st, c->collapses ? c->head : c->top));
        clearance = clear_y > pos + 0.01f;
        pos       = clearance ? clear_y : cut_margin(F, pos);
        if (floor_y > pos + 0.01f) {
            pos       = floor_y;
            clearance = true;
        }
        f32 top = i < 6 && !spanned && !c->collapses && (bfc->dry || near(pos, est))
                      ? better_top(F, c, F->by + pos, c->h) - F->by
                      : -INFINITY;
        if (!need || (near(pos, est) && top <= pos) || i == 8) {
            bfc->frag_h = fh;
            bfc->frag_y = fy;
            bfc->rows   = rows;
            break;
        }
        ly_mc_rewind(bfc, &mark);
        if (top > pos) {
            floor_y = top;
            pos     = top;
            if (!F->begun)
                F->b->lead_push = true;
        }
        est = pos;
        if (bfc->pages)
            ly_pages_rewind(bfc->pages, F->by + pos - bfc->frag_y);
        ly_float_rewind(bfc, nf);
        bfc->clamp   = clamp;
        bfc->lines   = lines;
        bfc->fit     = fit;
        bfc->clamped = false;
        if (isnan(at) && page_w > 0 && ly_page_w(bfc->pages, F->by + pos - bfc->frag_y) != page_w) {
            flow_block(F, c, pos);
            return;
        }
    }
    c->m      = m;
    c->x      = x;
    c->y      = pos;
    bfc->deep = MAX(deep, F->by + pos + c->in_deep);
    bfc->pushed |= !c->uncut;
    go_below(F, c, clearance);
}

/**
 * Have the content of a box cut where that of the formatting context is.
 * @param sp (Space*)
 * @param f (const Bfc*)
 * @param y (f32) of its border box
 * @return (void)
 */
static void cut_space(Space* sp, const Bfc* f, f32 y) {
    sp->frag_h = f->frag_h;
    sp->frag_y = f->frag_y - y;
    sp->pages  = f->pages;
    sp->rows   = f->rows;
}

/**
 * Note how far down a box reaches, and whether that is over a cut.
 * @param f (Bfc*)
 * @param y (f32)
 * @param h (f32)
 * @return (f32) h
 */
static f32 note_depth(Bfc* f, f32 y, f32 h) {
    f->deep = MAX(f->deep, y + h);
    f->pushed |= f->frag_h > 0 && y + h > ly_frag_next(f, y);
    return h;
}

/**
 * Lay a box out where no float is, moving it on to where a page or column has room for it.
 * @param F (Flow*)
 * @param c (LBox*)
 * @param sp (Space*)
 * @param at (f32)
 * @return (f32)
 */
static f32 layout_unfloated(Flow* F, LBox* c, Space* sp, f32 at) {
    Bfc* bfc       = F->bfc;
    f32 pos        = at;
    const bool may = !c->orth && !c->b.is_replaced && !ly_is_scroller(c) && !ly_is_multicol(c) &&
                     !(c->ls->contain & 1) &&
                     (c->b.kind == BOX_BLOCK || c->b.kind == BOX_TABLE_WRAPPER);
    const bool cut =
        bfc->pages ? ly_cuts(c) : may && (bfc->frag_h > 0 || (bfc->dry && F->L->pages));
    for (int i = 0;; i++) {
        if (cut)
            cut_space(sp, bfc, F->by + pos);
        ly_layout(F->L, c, sp);
        const f32 top = better_top(F, c, F->by + pos, ly_ph(c)) - F->by;
        if (i || !(top > pos))
            break;
        pos = top;
        if (bfc->pages)
            ly_pages_rewind(bfc->pages, F->by + pos - bfc->frag_y);
    }
    if (!cut && (ly_ph(c) <= bfc->frag_h || bfc->dry || c->b.is_replaced || ly_is_scroller(c)))
        pos += ly_frag_push(bfc, F->by + pos, ly_ph(c));
    else if (!bfc->dry)
        bfc->tallest = MAX(bfc->tallest, note_depth(bfc, F->by + pos, ly_ph(c)));
    if (may && c->b.kind == BOX_BLOCK) {
        bfc->pushed |= !c->uncut;
        note_depth(bfc, F->by + pos, c->in_deep);
    }
    return pos;
}

/**
 * Tell whether a box takes all the width there is beside the floats.
 * @param c (const LBox*)
 * @param sp (const Space*)
 * @return (bool)
 */
static bool fills_width(const LBox* c, const Space* sp) {
    return c->ps->width.kind == LEN_AUTO && !c->shrinks && !c->is_control && !c->b.is_replaced &&
           !c->orth && !(sp->flags & SP_SHRINK) &&
           !(ly_ratio(c) > 0 && c->ls->height.kind != LEN_AUTO);
}

/**
 * Lay a box out beside the floats, or below them where it does not fit; pos gets its top.
 * @param F (Flow*)
 * @param c (LBox*)
 * @param sp (const Space*)
 * @param pos (f32*)
 * @return (f32)
 */
static f32 layout_beside_floats(Flow* F, LBox* c, const Space* sp, f32* pos) {
    Bfc* bfc       = F->bfc;
    const Edges m  = c->m;
    const bool rtl = ly_rtl(F->b), fills = fills_width(c, sp);
    const f32 l0 = F->bx + F->cx, r0 = l0 + F->cw;
    f32 h = 0, left, right;
    for (int i = 0;; i++) {
        f32 fl = -INFINITY, fr = INFINITY;
        const f32 next = ly_float_band(bfc, F->by + *pos, h, &fl, &fr);
        left           = MAX(l0 + m.l, fl);
        right          = MIN(r0 - m.r, fr);
        Space t        = *sp;
        if (fills) {
            ly_edges(F->L, c, F->cw);
            t.fix_w = ly_clamp_w(F->L, c, sp, MAX(right - left, 0));
        } else
            t.avail_w = MAX(0, right - left + m.l + m.r);
        if (bfc->pages && ly_cuts(c))
            cut_space(&t, bfc, F->by + *pos);
        ly_layout(F->L, c, &t);
        const f32 w = ly_pw(c), at = rtl ? right - w : left;
        const bool pushed = rtl ? fr < r0 - m.r : fl > l0 + m.l;
        const bool fits =
            at >= fl - 0.01f && at + w <= fr + 0.01f &&
            (!pushed || (at >= l0 + MIN(0, m.l) - 0.01f && at + w <= r0 - MIN(0, m.r) + 0.01f));
        if (!fits && isfinite(next) && i < 10000) {
            *pos = next - F->by;
            h    = 0;
            continue;
        }
        if (i >= 10000 || ly_ph(c) <= h + 0.01f)
            break;
        f32 l2 = -INFINITY, r2 = INFINITY;
        h = ly_ph(c);
        ly_float_band(bfc, F->by + *pos, h, &l2, &r2);
        if (l2 <= fl && r2 >= fr)
            break;
    }
    c->m              = m;
    const bool auto_r = len_is_auto(c->ps->margin[SIDE_RIGHT]),
               autos  = auto_r || len_is_auto(c->ps->margin[SIDE_LEFT]);
    const f32 x = place_x(F, c, autos ? left : left - m.l,
                          autos ? right : MAX(right + m.r, left + (rtl ? 0 : ly_pw(c))), ly_pw(c)) -
                  F->bx;
    if (auto_r)
        c->m.r = F->cx + F->cw - x - ly_pw(c);
    return x;
}

/**
 * Lay out a box with its own formatting context: it keeps clear of floats, and its margins collapse
 * with those of its neighbours only.
 * @param F (Flow*)
 * @param c (LBox*)
 * @return (void)
 */
static void flow_context(Flow* F, LBox* c) {
    Bfc* bfc         = F->bfc;
    const f32 forced = forced_top(F, c), page_w = on_page(F, MAX(forced - F->by, F->y));
    Space sp  = ly_space(F->cw, F->cbh);
    sp.page_w = page_w;
    if ((F->trim_a || F->trim_z) && c->b.kind == BOX_BLOCK && !c->orth)
        sp.flags |= trims(F, c);
    sp.quirk_h = F->quirk_h;
    ly_margins(c, F->cw);
    if (c->ps->justify_self.kind != AL_AUTO || !ly_stretches(justify(F, c))) {
        ly_edges(F->L, c, F->cw);
        justify_width(F, c, &sp);
    }
    stretch_height(F, c, &sp);
    const Strut s     = strut_add(F->st, c->m.t);
    f32 pos           = F->at_top ? F->y : F->y + strut_sum(s), x;
    const f32 clear_y = c->ps->clear ? ly_float_clear(bfc, c->ps->clear) - F->by : -INFINITY;
    bool clearance    = clear_y > pos + 0.01f;
    const f32 floor_y = forced + c->m.t - F->by;
    pos               = clearance ? clear_y : cut_margin(F, pos);
    if (floor_y > pos) {
        pos       = floor_y;
        clearance = true;
    }
    const f32 before = pos;
    if (ly_float_active(bfc, F->by + pos))
        x = layout_beside_floats(F, c, &sp, &pos);
    else {
        pos = layout_unfloated(F, c, &sp, pos);
        if (pos > before && !F->begun)
            F->b->lead_push = true;
        x = place_x(F, c, F->cx, F->cx + F->cw, ly_pw(c));
    }
    if (F->at_top) {
        F->b->top = clearance || pos > before ? F->st : s;
        F->at_top = false;
    }
    c->x       = x;
    c->y       = pos;
    F->begun   = true;
    F->y       = pos + ly_ph(c);
    F->st      = strut_add((Strut){0}, c->m.b);
    F->cleared = false;
    if (c->b.kind == BOX_TABLE_WRAPPER) {
        if (isnan(F->b->base1))
            F->b->base1 = pos + c->base1;
    } else if (!c->orth)
        take_baseline(F->b, pos, c->base1, c->base2);
}

/**
 * Place a column-span: all box between two sets of columns.
 * @param F (Flow*)
 * @param c (LBox*)
 * @return (void)
 */
static void flow_spanner(Flow* F, LBox* c) {
    f32 last = F->by + F->y, end = F->at_top ? last : last + strut_sum(F->st), x, y;
    if (F->at_top) {
        F->b->top = F->st;
        F->at_top = false;
    }
    F->y       = ly_spanner(F->bfc, c, last, end, &x, &y) - F->by;
    F->st      = (Strut){0};
    F->cleared = F->cut_next = F->first_line = false;
    F->begun                                 = true;
    c->x                                     = x - F->bx;
    c->y                                     = y - F->by;
    take_baseline(F->b, c->y, c->base1, c->base2);
}

/**
 * Lay out and place one child of a block container, whatever its kind.
 * @param F (Flow*)
 * @param c (LBox*)
 * @return (void)
 */
static void flow_child(Flow* F, LBox* c) {
    if (F->bfc->clamped && F->bfc->collapse && !c->b.oof) {
        ly_hide(c);
        return;
    }
    if (F->bfc->mc && ly_spans(c))
        flow_spanner(F, c);
    else if (c->b.oof)
        flow_static(F, c);
    else if (c->b.is_float)
        flow_float(F, c);
    else {
        if (participates(c) && !c->orth)
            flow_block(F, c, NAN);
        else
            flow_context(F, c);
        F->first_line = false;
        if (F->trim_a && trimmable(c))
            F->trim_a = false;
    }
}

/**
 * Lay the lines of a run out again when a cut leaves too few of them on one side of it.
 * @param F (Flow*)
 * @param r (RunCtx*) the run as it was laid out
 * @param from (int)
 * @param to (int)
 * @param was (const LineSink*) the lines before the run
 * @param y0 (f32) where the run began
 * @param nf (size_t) the floats before the run
 * @return (void)
 */
static void keep_lines(Flow* F, RunCtx* r, int from, int to, const LineSink* was, f32 y0,
                       size_t nf) {
    Bfc* bfc          = F->bfc;
    const int n       = (int)(F->sink.lines.n - was->lines.n),
              orphans = was->lines.n ? 1 : MAX(1, F->b->b.cs->orphans),
              widows  = to < r->ifc->n ? 1 : MAX(1, F->b->b.cs->widows);
    if (bfc->frag_h <= 0 || (!bfc->pages && bfc->f.n) || n <= 1)
        return;
    const Line* ln = F->sink.lines.p + was->lines.n;
    int first = 0, last = 0;
    for (int i = 1; i < n; i++)
        if (ly_frag_top(bfc, F->by + ln[i].y) && ln[i].y > ln[i - 1].y) {
            if (!first)
                first = i;
            last = i;
        }
    bfc->pushed |= first > 0;
    const int cut = first && last > 0 && n - last < widows ? n - widows : 0;
    if (first && (first < orphans || (last == first && n - last < widows && cut < orphans)))
        F->b->lead_push = true;
    else if (cut > 0 && (last == first || cut > first)) {
        F->sink.lines.n  = was->lines.n;
        F->sink.frags.n  = was->frags.n;
        F->sink.runs.n   = was->runs.n;
        F->sink.glyphs.n = was->glyphs.n;
        F->sink.own.n    = was->own.n;
        ly_float_rewind(bfc, nf);
        r->first  = F->first_line;
        r->trim_a = F->trim_a;
        r->cut    = cut;
        F->y      = ly_run_lines(r, from, to, y0);
    }
}

/**
 * Make the lines of the items from..to, keeping orphans and widows together in columns.
 * @param F (Flow*)
 * @param f (Ifc*)
 * @param from (int)
 * @param to (int)
 * @return (void)
 */
static void flow_lines(Flow* F, Ifc* f, int from, int to) {
    if (ly_ifc_empty(f, from, to)) {
        for (int i = from; i < to; i++)
            if (f->items[i].type == IT_FLOAT || f->items[i].type == IT_OOF)
                flow_child(F, f->items[i].box);
        return;
    }
    if (F->at_top) {
        F->b->top = F->st;
        F->at_top = false;
    } else
        F->y += strut_sum(F->st);
    F->st              = (Strut){0};
    F->cleared         = false;
    RunCtx r           = {.l       = F->L,
                          .b       = F->b,
                          .ifc     = f,
                          .out     = &F->sink,
                          .bfc     = F->bfc,
                          .bfc_x   = F->bx,
                          .bfc_y   = F->by,
                          .x       = F->cx,
                          .w       = F->cw,
                          .cbh     = F->cbh,
                          .quirk_h = F->quirk_h,
                          .first   = F->first_line,
                          .trim_a  = F->trim_a,
                          .trim_z  = F->trim_z && (to >= f->n || ly_ifc_empty(f, to, f->n))};
    const LineSink was = F->sink;
    const f32 y0       = F->y;
    const size_t nf    = F->bfc->f.n;
    F->y               = ly_run_lines(&r, from, to, y0);

    keep_lines(F, &r, from, to, &was, y0, nf);
    F->begun      = true;
    F->trim_a     = false;
    F->first_line = r.first;
}

/**
 * Flow the inline content of a container: its lines, and the blocks between them.
 * @param F (Flow*)
 * @return (void)
 */
static void flow_inline(Flow* F) {
    Ifc* f = ly_ifc(F->L, F->b, false);
    for (int i = 0; i <= f->n; i++) {
        int j = i;
        while (j < f->n && f->items[j].type != IT_BLOCK)
            j++;
        flow_lines(F, f, i, j);
        if (j < f->n) {
            LBox* c = f->items[j].box;
            flow_child(F, c);
            F->first_line = false;
            Rect r        = {c->x, c->y, ly_pw(c), ly_ph(c)};
            vec_push(&F->sink.frags, (Frag){.kind     = FRAG_BLOCK,
                                            .box      = &c->b,
                                            .r        = r,
                                            .baseline = r.y + r.h,
                                            .line     = (int)F->sink.lines.n});
            vec_push(&F->sink.lines, (Line){.y             = r.y,
                                            .h             = r.h,
                                            .baseline      = r.y + r.h,
                                            .x             = r.x,
                                            .w             = r.w,
                                            .frag0         = (int)F->sink.frags.n - 1,
                                            .nfrags        = 1,
                                            .hard_break    = true,
                                            .start_box_off = f->items[j].start});
        }
        i = j;
    }
    F->b->base1 = F->b->base2 = NAN;
    for (size_t i = 0; i < F->sink.lines.n; i++) {
        const Line* n = &F->sink.lines.p[i];
        const Frag* g = n->nfrags == 1 ? &F->sink.frags.p[n->frag0] : NULL;
        if (g && g->kind == FRAG_BLOCK) {
            if (!LB(g->box)->orth)
                take_baseline(F->b, n->y, LB(g->box)->base1, LB(g->box)->base2);
        } else
            take_baseline(F->b, 0, n->baseline, n->baseline);
    }
}

/**
 * Return the rendered legend of a fieldset, or NULL.
 * @param b (const LBox*)
 * @return (LBox*)
 */
static LBox* legend_of(const LBox* b) {
    if (!el_is(b->b.node, T_fieldset) || b->b.pseudo || b->b.anonymous)
        return NULL;
    EACH_CHILD (c, b)
        if (el_is(c->b.node, T_legend) && !c->b.oof && !c->b.is_float && c->b.kind != BOX_INLINE)
            return c;
    return NULL;
}

/**
 * Lay out an outside list marker and set it beside the first baseline of its item.
 * @param F (Flow*)
 * @param m (LBox*)
 * @return (void)
 */
static void place_marker(Flow* F, LBox* m) {
    LBox* b    = F->b;
    Space sp   = ly_space(F->cw, INDEF);
    sp.avail_w = INFINITY;
    ly_layout(F->L, m, &sp);
    f32 base = isnan(m->base1) ? m->h : m->base1;
    if (isnan(b->base1)) {
        if (F->at_top) {
            b->top    = F->st;
            F->at_top = false;
        } else
            F->y += strut_sum(F->st);
        F->st = (Strut){0};
        m->y  = F->y;
        F->y += m->h;
        b->base1 = b->base2 = m->y + base;
    } else
        m->y = b->base1 - base;

    f32 bl = F->bx + F->cx, br = bl + F->cw;
    if (F->bfc->f.n)
        ly_float_band(F->bfc, F->by + MAX(m->y, 0), m->h, &bl, &br);
    m->x = ly_rtl(b) ? b->w + (br - F->bx - F->cx - F->cw) + m->m.l
                     : bl - F->bx - F->cx - m->w - m->m.r;
}

/**
 * Flow the children of b down a column from y; returns the end, floats and margins included.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param in (Inner*)
 * @param f (Bfc*)
 * @param cx (f32)
 * @param cw (f32)
 * @param y (f32)
 * @param sink (LineSink*)
 * @param last (f32*)
 * @return (f32)
 */
f32 ly_flow_part(Layout* L, LBox* b, Inner* in, Bfc* f, f32 cx, f32 cw, f32 y, LineSink* sink,
                 f32* last) {
    Flow F       = {.L          = L,
                    .b          = b,
                    .in         = in,
                    .bfc        = f,
                    .cx         = cx,
                    .cw         = cw,
                    .cbh        = in->h,
                    .y          = y,
                    .quirk_h    = is_def(in->h) ? INDEF : ly_quirk_h(L, b, in->sp),
                    .first_line = true,
                    .sink       = *sink};
    LBox* marker = NULL;
    own_trims(&F, in->sp->flags);
    if (b->b.has_inline_children) {
        flow_inline(&F);
        EACH_CHILD (c, b)
            if (c->b.kind == BOX_MARKER && b->outside_marker)
                marker = c;
    } else
        EACH_CHILD (c, b)
            if (c->b.kind == BOX_MARKER)
                marker = c;
            else
                flow_child(&F, c);
    if (marker)
        place_marker(&F, marker);
    *sink = F.sink;
    *last = F.y;
    return MAX(F.y + strut_sum(F.st), ly_float_bottom(f));
}

/**
 * Lay out the legend of a fieldset into its top border, and start the content below it.
 * @param F (Flow*)
 * @param o (LBox*)
 * @return (void)
 */
static void place_legend(Flow* F, LBox* o) {
    const LBox* b = F->b;
    Space s       = ly_space(F->cw, INDEF);
    s.flags       = SP_SHRINK;
    ly_layout(F->L, o, &s);
    const u8 js    = o->ps->justify_self.kind;
    const f32 room = F->cw - ly_pw(o) - o->m.l - o->m.r;
    const bool al  = len_is_auto(o->ps->margin[SIDE_LEFT]),
               ar  = len_is_auto(o->ps->margin[SIDE_RIGHT]);
    f32 k;
    if (al || ar)
        k = al && ar ? 0.5f : al ? 1 : 0;
    else
        k = js == AL_CENTER                  ? 0.5f
            : js == AL_RIGHT || js == AL_END ? 1
            : js == AL_LEFT                  ? 0
            : ly_rtl(b)                      ? 1
                                             : 0;
    o->x = F->cx + o->m.l + room * k;
    o->y = MAX(0, (b->bor.t - ly_ph(o)) / 2);
    F->y = MAX(b->bor.t, o->y + ly_ph(o) + o->m.b) + b->pad.t;
}

/**
 * Tell whether an element says that its content can be edited.
 * @param e (const Element*)
 * @return (bool)
 */
static bool edits_here(const Element* e) {
    const Attr* a = e->ns == NS_HTML ? el_attr(e, A_contenteditable) : NULL;
    return a &&
           (!a->value.n || str_ieq(a->value, S("true")) || str_ieq(a->value, S("plaintext-only")));
}

/**
 * Keep the room of one line in an editable block without content: there is a caret to show.
 * @param F (Flow*)
 * @return (void)
 */
static void empty_line(Flow* F) {
    if (F->at_top) {
        F->b->top = F->st;
        F->at_top = false;
    } else
        F->y += strut_sum(F->st);
    F->st = (Strut){0};
    F->y += ly_line_height(F->L, F->b->b.cs);
}

/**
 * Lay out what is in a block, line boxes or blocks, and its outside marker after that.
 * @param F (Flow*)
 * @param legend (const LBox*)
 * @return (void)
 */
static void flow_content(Flow* F, const LBox* legend) {
    LBox *b = F->b, *marker = NULL;
    if (b->b.has_inline_children) {
        flow_inline(F);
        EACH_CHILD (c, b)
            if (c->b.kind == BOX_MARKER && b->outside_marker)
                marker = c;
    } else
        EACH_CHILD (c, b) {
            if (c == legend)
                continue;
            if (c->b.kind == BOX_MARKER)
                marker = c;
            else
                flow_child(F, c);
        }
    if (marker)
        place_marker(F, marker);
    else if (!b->b.first && !b->b.anonymous && !b->b.pseudo && is_el(b->b.node) &&
             edits_here((const Element*)b->b.node))
        empty_line(F);
}

/**
 * Set the content height from top on, and the margins of a block that collapse with its parent's.
 * @param F (Flow*)
 * @param top (f32)
 * @return (void)
 */
static void end_flow(Flow* F, f32 top) {
    Layout* L         = F->L;
    LBox* b           = F->b;
    Inner* in         = F->in;
    const Space* sp   = in->sp;
    const bool open   = b->pad.b + b->bor.b == 0;
    const Strut alone = strut_add((Strut){0}, b->m.b);
    b->bottom         = alone;
    if (!sp->bfc) {
        const f32 end = F->bfc->clamped && !F->bfc->collapse
                            ? F->bfc->clamp_y
                            : MAX(F->y + strut_sum(F->st), ly_float_bottom(F->bfc));
        in->content_h = end - top;
    } else if (F->at_top) {
        in->content_h = 0;
        if (open && !ly_ratio(b) && ly_used_h(L, b, sp, 0) == 0) {
            b->collapses = true;
            b->head      = F->st;
            b->top       = strut_add(F->st, b->m.b);
        } else
            b->top = F->st;
    } else if (open && !ly_ratio(b) && !is_def(in->h) && !is_def(sp->fix_h) && !F->cleared) {
        in->content_h = F->y - top;
        const f32 h   = ly_used_h(L, b, sp, in->content_h) - ly_edge_h(b) - ly_sb_h(b);
        if (fabsf(h - in->content_h) < 0.01f)
            b->bottom = strut_add(F->st, b->m.b);
    } else if (open && ly_ratio(b) > 0)
        in->content_h = F->y - top;
    else
        in->content_h = F->y + strut_sum(F->st) - top;
    if (top > ly_cy(b))
        in->content_h += top - ly_cy(b);
}

/**
 * Return the width of the page a box begins on when its own depends on that.
 * @param b (const LBox*)
 * @param sp (const Space*)
 * @return (f32) or 0
 */
static f32 as_wide_as_page(const LBox* b, const Space* sp) {
    const bool cut = sp->bfc ? sp->bfc->pages != NULL : sp->frag_h > 0 && sp->pages;
    return cut && b->ls->width.kind == LEN_AUTO && b->ls->max_w.kind == LEN_NONE ? sp->page_w : 0;
}

/**
 * Return the formatting context a box makes for its content, cut where the box is.
 * @param sp (const Space*)
 * @return (Bfc)
 */
static Bfc new_context(const Space* sp) {
    const bool cut = !sp->bfc && sp->frag_h > 0;
    return (Bfc){.frag_h   = sp->bfc ? 0 : sp->frag_h,
                 .frag_y   = sp->frag_y,
                 .pages    = cut ? sp->pages : NULL,
                 .rows     = cut ? sp->rows : NULL,
                 .shortage = INFINITY};
}

/**
 * Tell whether nothing in flow stands before a box in its parent.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool leads(const LBox* b) {
    for (const LBox* p = LB(b->b.prev); p; p = LB(p->b.prev))
        if (!p->b.oof && !p->b.is_float && p->b.kind != BOX_MARKER)
            return false;
    return true;
}

/**
 * Lay out the content of a block once: legend, children, marker, margins and content height.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param in (Inner*)
 * @param clamp (Bfc*)
 * @return (void)
 */
static void block_pass(Layout* L, LBox* b, Inner* in, Bfc* clamp) {
    const Space* sp = in->sp;
    const bool part = sp->bfc != NULL;
    Bfc own         = new_context(sp);
    Flow F          = {.L          = L,
                       .b          = b,
                       .in         = in,
                       .bfc        = part ? sp->bfc : &own,
                       .bx         = part ? sp->bfc_x : 0,
                       .by         = part ? sp->bfc_y : 0,
                       .cx         = ly_cx(b),
                       .cw         = in->w,
                       .cbh        = in->h,
                       .y          = ly_cy(b),
                       .quirk_h    = is_def(in->h) ? INDEF : ly_quirk_h(L, b, sp),
                       .first_line = true,
                       .page_w     = as_wide_as_page(b, sp)};
    if (see_through(b)) {
        if (!is_def(in->h))
            F.cbh = sp->cbh;
        F.first_line = leads(b);
    }
    own_trims(&F, sp->flags);
    if (!part && b->ls->clamps && b->ls->line_clamp > 0)
        own.clamp = b->ls->line_clamp;
    if (clamp) {
        own.clamp    = clamp->clamp;
        own.collapse = clamp->collapse;
        own.limit    = clamp->limit;
    }
    F.at_top = part && b->bor.t + b->pad.t == 0;
    if (F.at_top)
        F.st = strut_add(F.st, b->m.t);
    else
        b->top = strut_add((Strut){0}, b->m.t);
    LBox* legend = legend_of(b);
    if (legend)
        place_legend(&F, legend);
    const f32 top = F.y;
    flow_content(&F, legend);
    if (part || F.sink.lines.n || b->b.nlines)
        ly_lines_finish(b, &F.sink);
    if (!F.bfc->mc)
        F.bfc->deep = MAX(F.bfc->deep, F.by + F.y);
    end_flow(&F, top);
    if (!part) {
        b->in_deep = MAX(own.deep, ly_float_bottom(&own));
        b->uncut   = !own.pushed;
    }
    if (clamp) {
        clamp->lines = own.lines;
        clamp->fit   = own.fit;
    }
    if (!part)
        ly_bfc_free(&own);
}

/**
 * Lay out a block container, repeating it for continue: collapse until the lines fit.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param in (Inner*)
 * @return (void)
 */
static void block_layout(Layout* L, LBox* b, Inner* in) {
    if (ly_is_multicol(b)) {
        ly_multicol_layout(L, b, in);
        return;
    }
    if (in->sp->bfc || b->ls->line_clamp >= 0) {
        block_pass(L, b, in, NULL);
        return;
    }
    const Str max    = style_text(b->ls, PROP_max_lines);
    const f32 room   = MIN(is_def(in->h) ? in->h : INFINITY, in->max_h);
    const bool count = max.n && ch_digit((u8)max.p[0]);
    Bfc k            = {.limit = count ? INFINITY : ly_cy(b) + room};
    const Inner was  = *in;
    block_pass(L, b, in, &k);
    const int keep = count ? (int)MIN(strtol(max.p, NULL, 10), INT32_MAX) : MAX(k.fit, 1);
    if (keep >= k.lines)
        return;
    k.collapse = true;

    for (int lo = 1, hi = keep, n = keep, i = 0; i < 24; i++) {
        k.clamp = n;
        *in     = was;
        block_pass(L, b, in, &k);
        const bool fits = count || in->content_h <= room + 0.01f;
        if (fits ? n == hi : n <= lo)
            break;
        if (fits)
            lo = n;
        else
            hi = MAX(n - 1, lo);
        n = (lo + hi + 1) / 2;
    }
}

/**
 * Return the min- and max-content width of the children of a block container.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param h (f32)
 * @return (MinMax)
 */
static MinMax content_minmax(Layout* L, LBox* b, f32 h) {
    if (b->b.has_inline_children)
        return ly_ifc_minmax(L, b, h);
    MinMax m = {0, 0};
    f32 fl = 0, fr = 0;
    EACH_CHILD (c, b) {
        if (c->b.oof || (c->b.kind == BOX_MARKER && b->outside_marker))
            continue;
        u8 cl = c->ps->clear;
        if (cl) {
            m.max = MAX(m.max, fl + fr);
            if (cl & 1)
                fl = 0;
            if (cl & 2)
                fr = 0;
        }
        if (ly_spans(c) && ly_is_multicol(b))
            continue;
        MinMax k = see_through(c) ? ly_minmax(L, c, h) : ly_contrib(L, c, h);
        m.min    = MAX(m.min, k.min);
        if (c->b.is_float) {
            if (c->ps->float_ == FLOAT_LEFT)
                fl += MAX(0, k.max);
            else
                fr += MAX(0, k.max);
            continue;
        }
        if (!participates(c))
            k.max += fl + fr;
        m.max = MAX(m.max, k.max);
        if (!participates(c)) {
            m.max = MAX(m.max, fl + fr);
            fl = fr = 0;
        }
    }
    m.max = MAX(m.max, fl + fr);
    return m;
}

/**
 * Return the intrinsic widths of a block container, multi-column ones included.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param h (f32)
 * @return (MinMax)
 */
static MinMax block_minmax(Layout* L, LBox* b, f32 h) {
    MinMax m = content_minmax(L, b, h);
    if (!ly_is_multicol(b))
        return m;
    m = ly_multicol_minmax(b, m);
    if (!b->b.has_inline_children)
        EACH_CHILD (c, b)
            if (ly_spans(c)) {
                MinMax k = ly_contrib(L, c, h);
                m.min    = MAX(m.min, k.min);
                m.max    = MAX(m.max, k.max);
            }
    return m;
}

const Algo ly_block_algo = {block_layout, block_minmax};

/**
 * Lay out a table wrapper: captions on top, the table, then captions below.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param in (Inner*)
 * @return (void)
 */
static void wrapper_layout(Layout* L, LBox* b, Inner* in) {
    f32 y     = 0;
    b->top    = strut_add((Strut){0}, b->m.t);
    b->bottom = strut_add((Strut){0}, b->m.b);
    for (int pass = 0; pass < 3; pass++)
        EACH_CHILD (c, b) {
            if (c->b.oof) {
                c->sx       = 0;
                c->sy       = y;
                c->salign_x = c->salign_y = 0;
                continue;
            }
            bool cap = c->b.kind == BOX_TABLE_CAPTION;
            if (pass != (cap ? c->b.cs->caption_side == 1 ? 2 : 0 : 1))
                continue;
            Space s = ly_space(in->w, INDEF);
            if (!cap) {
                s          = *in->sp;
                s.bfc      = NULL;
                s.fix_w    = in->w;
                f32 others = 0;
                if (is_def(s.fix_h)) {
                    EACH_CHILD (o, b)
                        if (o->b.kind == BOX_TABLE_CAPTION && !o->b.oof) {
                            f32 w, h;
                            Space t = ly_space(in->w, INDEF);
                            ly_measure(L, o, &t, &w, &h);
                            others += h + o->m.t + o->m.b;
                        }
                    s.fix_h = MAX(0, s.fix_h - others);
                }
            }
            s.frag_h = cap ? 0 : in->sp->frag_h;
            s.frag_y = in->sp->frag_y - y;
            s.pages  = in->sp->pages;
            s.rows   = in->sp->rows;
            ly_layout(L, c, &s);
            if (cap)
                y += c->m.t;
            c->x = cap ? c->m.l : 0;
            if (cap &&
                (len_is_auto(c->ps->margin[SIDE_LEFT]) || len_is_auto(c->ps->margin[SIDE_RIGHT]))) {
                bool al = len_is_auto(c->ps->margin[SIDE_LEFT]),
                     ar = len_is_auto(c->ps->margin[SIDE_RIGHT]);
                c->x += al ? MAX(0, in->w - ly_pw(c) - c->m.l - c->m.r) / (ar ? 2 : 1) : 0;
            }
            c->y = y;
            if (!cap)
                take_baseline(b, y, c->base1, c->base2);
            y += c->h + (cap ? c->m.b : 0);
        }
    in->content_h = y;
}

/**
 * A percentage on a column makes the table wide: 20% for 50px ask for 250px.
 * @param w (const LBox*)
 * @return (bool)
 */
static bool column_percentages(const LBox* w) {
    for (const LBox* p = ly_parent(w); p; p = ly_parent(p)) {
        if (p->b.kind == BOX_FLEX || p->b.kind == BOX_GRID || p->b.kind == BOX_TABLE_CELL)
            return false;
        if (p->b.oof || p->ls->width.kind == LEN_PX)
            return true;
    }
    return true;
}

/**
 * Return the intrinsic widths of a table wrapper: of its table, widened by its captions.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param h (f32)
 * @return (MinMax)
 */
static MinMax wrapper_minmax(Layout* L, LBox* b, f32 h) {
    MinMax m = {0, 0};
    EACH_CHILD (c, b)
        if (c->b.kind == BOX_TABLE) {
            MinMax t = ly_minmax(L, c, INDEF);
            MinMax k = ly_contrib(L, c, h);
            ly_edges(L, c, 0);
            m = (MinMax){MAX(k.min, t.min + ly_edge_w(c)), MAX(k.max, t.min + ly_edge_w(c))};
            if (c->ls->width.kind == LEN_AUTO && !column_percentages(b))
                m.max = MIN(m.max, MAX(m.min, c->plain_max + ly_edge_w(c)));
        }
    EACH_CHILD (c, b)
        if (c->b.kind == BOX_TABLE_CAPTION && !c->b.oof && !c->b.is_float) {
            f32 k = ly_contrib(L, c, INDEF).min;
            m.min = MAX(m.min, k);
            m.max = MAX(m.max, k);
        }
    return m;
}

static const Algo wrapper_algo = {wrapper_layout, wrapper_minmax};

/**
 * Return the layout algorithm of a box; NULL for boxes without content or placed by table.c.
 * @param b (const LBox*)
 * @return (const Algo*)
 */
const Algo* ly_algo(const LBox* b) {
    switch (b->b.kind) {
    case BOX_REPLACED:
    case BOX_SVG_ROOT:
    case BOX_TEXT:
    case BOX_BR:
    case BOX_INLINE:
        return NULL;
    case BOX_TABLE_WRAPPER:
        return &wrapper_algo;
    case BOX_TABLE:
        return &ly_table_algo;
    case BOX_TABLE_SECTION:
    case BOX_TABLE_ROW:
    case BOX_TABLE_COL:
        return NULL;
    case BOX_FLEX:
        return &ly_flex_algo;
    case BOX_GRID:
        return &ly_grid_algo;
    default:
        return &ly_block_algo;
    }
}
