#include "internal.h"
#include "css_props.h"

enum { MAX_OPTIONS = 32, MAX_KEPT = 20 };

struct Anchored {
    ComputedStyle* of;
    int best;
    int now;
    f32 kept[MAX_KEPT];
    Rect in;
    Len inset[4];
    bool follows[2];
};

typedef struct Option {
    ComputedStyle* own;
    Str area;
    u8 from[4];
    f32 room;
    int index;
} Option;

typedef struct Asker {
    Layout* L;
    LBox* b;
    Atom name;
    LBox* implied;
    Rect in;
    const u8* from;
    int side;
} Asker;

/**
 * Tell whether a side is on the horizontal axis.
 * @param side (int) SIDE_*
 * @return (bool)
 */
static bool on_x(int side) { return side & 1; }

/**
 * Tell whether a side is at the high end of its axis.
 * @param side (int) SIDE_*
 * @return (bool)
 */
static bool high(int side) { return side == SIDE_RIGHT || side == SIDE_BOTTOM; }

/**
 * Return the directions of a box.
 * @param b (const LBox*)
 * @return (AreaFlow)
 */
static AreaFlow flow_of(const LBox* b) {
    return (AreaFlow){.wm = b->wm ? b->b.cs->writing_mode : 0, .rtl = b->b.cs->direction == 1};
}

/**
 * Tell whether a comma-separated list has a name.
 * @param list (Str)
 * @param name (Str)
 * @return (bool)
 */
static bool lists(Str list, Str name) {
    while (list.n) {
        const ptrdiff_t at = str_find_ch(list, ',');
        if (str_eq(str_trim(at < 0 ? list : str_sub(list, 0, (size_t)at)), name))
            return true;
        list = at < 0 ? (Str){0} : str_sub(list, (size_t)at + 1, list.n);
    }
    return false;
}

/**
 * Tell whether a box is inside of another one, or that one.
 * @param b (const LBox*)
 * @param p (const LBox*)
 * @return (bool)
 */
static bool within(const LBox* b, const LBox* p) {
    while (b && b != p)
        b = ly_parent(b);
    return b != NULL;
}

/**
 * Return the place in the top layer of the element there that a box is in, 0 for none.
 * @param b (const LBox*)
 * @return (u32)
 */
u32 ly_top_order(const LBox* b) {
    for (; b; b = ly_parent(b))
        if (ly_in_top_layer(b))
            return as_el(b->b.node)->top_order;
    return 0;
}

/**
 * Tell whether an out-of-flow box is placed after another one: those in the top layer come last.
 * @param a (const LBox*)
 * @param b (const LBox*)
 * @return (bool)
 */
static bool placed_after(const LBox* a, const LBox* b) {
    const u32 x = ly_top_order(a), y = ly_top_order(b);
    return x != y ? x > y : a->order > b->order;
}

/**
 * Tell whether a box has its place before that of b is looked for, and one b can go by.
 * @param L (const Layout*)
 * @param a (const LBox*)
 * @param b (const LBox*)
 * @return (bool)
 */
static bool acceptable(const Layout* L, const LBox* a, const LBox* b) {
    const LBox* cb = LB(b->b.cb);
    if (a == cb || within(a, b) || a->cut)
        return false;
    for (const LBox* p = a; p != cb; p = LB(p->b.cb)) {
        if (p == L->root)
            return false;
        if (p->b.oof && placed_after(p, b))
            return false;
    }
    return true;
}

/**
 * Tell whether anchor-scope lets b see a name that a has.
 * @param a (const LBox*)
 * @param b (const LBox*)
 * @param name (Str)
 * @return (bool)
 */
static bool in_scope(const LBox* a, const LBox* b, Str name) {
    for (const LBox* p = a; p; p = ly_parent(p)) {
        const Str scope = p->b.anonymous ? (Str){0} : style_text(p->b.cs, PROP_anchor_scope);
        if (scope.n && (str_eq(scope, S("all")) || lists(scope, name)) && !within(b, p))
            return false;
    }
    return true;
}

/**
 * Find the last box with a name that b can be placed by.
 * @param L (Layout*)
 * @param b (const LBox*)
 * @param name (Atom)
 * @return (LBox*) or NULL
 */
static LBox* find_anchor(Layout* L, const LBox* b, Atom name) {
    if (!L->anchors_known) {
        L->anchors_known = true;
        L->anchors.n     = 0;
        ly_order(L);
        for (size_t i = 0; i < L->order.n; i++) {
            LBox* a = L->order.p[i];
            if (a->b.kind != BOX_TEXT && !a->b.anonymous && style_text(a->b.cs, PROP_anchor_name).n)
                vec_push(&L->anchors, a);
        }
    }
    const Str want = atom_str(name);

    for (Node* tree = L->anchors.n ? node_root(b->b.node) : NULL; tree;) {
        Element* host = tree->is_shadow_root ? ((ShadowRoot*)tree)->host : NULL;
        for (size_t i = L->anchors.n; i-- > 0;) {
            LBox* a = L->anchors.p[i];
            if ((node_root(a->b.node) == tree || a->b.node == (host ? &host->n : NULL)) &&
                lists(style_text(a->b.cs, PROP_anchor_name), want) && acceptable(L, a, b) &&
                in_scope(a, b, want))
                return a;
        }
        tree = host ? node_root(&host->n) : NULL;
    }
    return NULL;
}

/**
 * Return the box of the element that b belongs to without a name: what opened a popover, or the
 * element of a pseudo-element.
 * @param L (Layout*)
 * @param b (const LBox*)
 * @return (LBox*) or NULL
 */
static LBox* implicit_anchor(Layout* L, const LBox* b) {
    Element* e = as_el(b->b.node);
    if (!b->b.pseudo)
        e = e && L->hooks.invoker ? L->hooks.invoker(L->hooks.ud, e) : NULL;
    LBox* a = e && e->n.doc == L->doc ? e->n.box : NULL;
    return a && acceptable(L, a, b) ? a : NULL;
}

/**
 * Tell whether a box moves with a scroll container.
 * @param L (const Layout*)
 * @param b (const LBox*)
 * @param s (const LBox*)
 * @return (bool)
 */
static bool scrolls_with(const Layout* L, const LBox* b, const LBox* s) {
    for (const LBox* p = b; p != L->root; p = LB(p->b.cb)) {
        const LBox* cb = LB(p->b.cb);
        if (cb == s)
            return !(s == L->root && (p->b.cs->position == POS_FIXED));
    }
    return false;
}

typedef struct Sight {
    Rect r;
    Rect left;
    bool seen;
} Sight;

/**
 * Move an anchor as the transform of a box does that it is in, or its own.
 * @param L (Layout*)
 * @param p (const LBox*)
 * @param s (Sight*)
 * @return (void)
 */
static void take_transform(Layout* L, const LBox* p, Sight* s) {
    const Mat t = box_transform((Box*)(uintptr_t)&p->b);
    if (!memcmp(&t, &MAT_ID, sizeof t))
        return;
    L->follows  = true;
    const f32 x = p->ax + p->stick_x, y = p->ay + p->stick_y;
    const Mat all = mat_mul((Mat){1, 0, 0, 1, x, y}, mat_mul(t, (Mat){1, 0, 0, 1, -x, -y}));
    s->r          = mat_rect(all, s->r);
    s->left       = mat_rect(all, s->left);
}

/**
 * Move an anchor as a scroll container does that it is in.
 * @param L (Layout*)
 * @param box (const LBox*) the scroll container
 * @param s (Sight*)
 * @return (void)
 */
static void take_scroll(Layout* L, const LBox* box, Sight* s) {
    L->follows = true;
    s->r.x -= box->b.scroll_x;
    s->r.y -= box->b.scroll_y;
    s->left.x -= box->b.scroll_x;
    s->left.y -= box->b.scroll_y;
    if (box == L->root)
        return;
    const Rect in = box_padding_rect((Box*)(uintptr_t)&box->b);
    s->left       = rect_intersect(s->left, (Rect){box->ax + in.x, box->ay + in.y, in.w, in.h});
    s->seen &= s->left.w >= 0 && s->left.h >= 0 && (!rect_empty(s->left) || rect_empty(s->r));
}

/**
 * Return where an anchor is on the page as b sees it: moved by the scrolling and the transforms
 * that b does not take part in.
 * @param L (Layout*)
 * @param a (const LBox*)
 * @param b (const LBox*)
 * @param seen (bool*) out, may be NULL: some of it is in view of the scroll containers around it
 * @return (Rect)
 */
static Rect anchor_rect(Layout* L, const LBox* a, const LBox* b, bool* seen) {
    const Rect at = {a->ax + a->stick_x, a->ay + a->stick_y, a->pw, a->ph};
    Sight s       = {at, at, a->b.cs->visibility == VIS_VISIBLE};
    bool pinned = false, apart = true;
    for (const LBox* p = a; p != L->root; p = LB(p->b.cb)) {
        const LBox* cb = LB(p->b.cb);
        s.seen &= !p->b.unseen;
        apart &= p != LB(b->b.cb);
        if (apart)
            take_transform(L, p, &s);
        pinned |= cb == L->root && p->b.cs->position == POS_FIXED;
        if (ly_is_scroller(cb) && !(cb == L->root && pinned) && !scrolls_with(L, b, cb))
            take_scroll(L, cb, &s);
    }
    if (pinned && scrolls_with(L, b, L->root)) {
        L->follows = true;
        s.r.x += L->root->b.scroll_x;
        s.r.y += L->root->b.scroll_y;
    }
    if (seen)
        *seen = s.seen;
    return s.r;
}

/**
 * Note that a box is placed by an anchor along an axis: a fixed one then moves with the page if the
 * anchor does.
 * @param L (const Layout*)
 * @param b (LBox*)
 * @param a (const LBox*)
 * @param axis (int) 0 x, 1 y
 * @return (void)
 */
static void note_follows(const Layout* L, LBox* b, const LBox* a, int axis) {
    b->anch->follows[axis] |= scrolls_with(L, a, L->root) && !scrolls_with(L, b, L->root);
}

/**
 * Tell whether a fixed box moves with the page along an axis all the same, by its anchor.
 * @param b (const Box*)
 * @param axis (int) 0 x, 1 y
 * @return (bool)
 */
bool box_follows_scroll(const Box* b, int axis) {
    const struct Anchored* k = LB((uintptr_t)b)->anch;
    return k && k->of == b->cs && k->follows[axis];
}

/**
 * Return which part of the way through an anchor a side is, from the low end of the axis that the
 * property was written for.
 * @param k (const Asker*)
 * @param q (const AnchorQuery*)
 * @param at (int) the side the property was written for
 * @param f (f32*)
 * @return (bool) false: the side is of the other axis
 */
static bool fraction(const Asker* k, const AnchorQuery* q, int at, f32* f) {
    const bool self   = q->side == ANCHOR_SELF_START || q->side == ANCHOR_SELF_END;
    const AreaFlow of = flow_of(self ? k->b : LB(k->b->b.cb));
    const bool turned = high(css_flow_side(of, on_x(at) == !of.wm, false));
    switch (q->side) {
    case ANCHOR_INSIDE:
    case ANCHOR_OUTSIDE:
        *f = high(at) == (q->side == ANCHOR_INSIDE);
        return true;
    case ANCHOR_LEFT:
    case ANCHOR_RIGHT:
        *f = q->side == ANCHOR_RIGHT;
        return on_x(at);
    case ANCHOR_TOP:
    case ANCHOR_BOTTOM:
        *f = q->side == ANCHOR_BOTTOM;
        return !on_x(at);
    case ANCHOR_START:
    case ANCHOR_SELF_START:
        *f = turned;
        return true;
    case ANCHOR_END:
    case ANCHOR_SELF_END:
        *f = !turned;
        return true;
    case ANCHOR_CENTER:
        *f = 0.5f;
        return true;
    default:
        *f = turned ? 1 - q->pct / 100 : q->pct / 100;
        return true;
    }
}

/**
 * Answer what a length asks about an anchor.
 * @param ud (void*) an Asker
 * @param q (const AnchorQuery*)
 * @param px (f32*)
 * @return (bool)
 */
static bool answer(void* ud, const AnchorQuery* q, f32* px) {
    const Asker* k = ud;
    const LBox* a  = q->name ? find_anchor(k->L, k->b, q->name) : k->implied;
    if (!a)
        return false;
    const Rect r = anchor_rect(k->L, a, k->b, NULL);
    const int at = k->from[k->side];
    if (q->size) {
        const bool self   = q->side == ANCHOR_SELF_BLOCK || q->side == ANCHOR_SELF_INLINE;
        const AreaFlow of = flow_of(self ? k->b : LB(k->b->b.cb));
        bool x;
        if (q->side == ANCHOR_SAME)
            x = on_x(at);
        else if (q->side <= ANCHOR_HEIGHT)
            x = q->side == ANCHOR_WIDTH;
        else
            x = (q->side == ANCHOR_INLINE || q->side == ANCHOR_SELF_INLINE) == !of.wm;
        const bool turned = on_x(at) != on_x(k->side);
        *px               = x != turned ? r.w : r.h;
        return true;
    }
    f32 f;
    if (!fraction(k, q, at, &f))
        return false;
    if (high(at) != high(k->side))
        f = 1 - f;
    note_follows(k->L, k->b, a, !on_x(k->side));
    const f32 on = on_x(k->side) ? r.x + f * r.w - k->in.x : r.y + f * r.h - k->in.y;
    *px          = !high(k->side) ? on : (on_x(k->side) ? k->in.w : k->in.h) - on;
    return true;
}

/**
 * Resolve a length if it asks for an anchor.
 * @param k (Asker*)
 * @param side (int) of the property in the option
 * @param l (Len)
 * @param none (Len) what it is when it cannot be resolved
 * @return (Len)
 */
static Len settled(Asker* k, int side, Len l, Len none) {
    if (!len_has_anchor(l))
        return l;
    k->side = side;
    f32 px;
    return len_with_anchors(l, on_x(side) ? k->in.w : k->in.h, answer, k, &px)
               ? (Len){.kind = LEN_PX, .v = px}
               : none;
}

/**
 * Turn an alignment around.
 * @param kind (u8) AL_*
 * @return (u8)
 */
static u8 mirrored(u8 kind) {
    static const u8 pairs[][2] = {{AL_START, AL_END},
                                  {AL_FLEX_START, AL_FLEX_END},
                                  {AL_SELF_START, AL_SELF_END},
                                  {AL_LEFT, AL_RIGHT}};
    for (size_t i = 0; i < ARRAY_LEN(pairs); i++)
        for (int k = 0; k < 2; k++)
            if (pairs[i][k] == kind)
                return pairs[i][1 - k];
    return kind;
}

/**
 * Turn the alignments of a style as an option turns its insets.
 * @param cs (ComputedStyle*)
 * @param from (const u8*)
 * @param cb (AreaFlow) of the containing block
 * @return (void)
 */
static void turn_alignment(ComputedStyle* cs, const u8* from, AreaFlow cb) {
    const int block = css_flow_side(cb, false, false), in = css_flow_side(cb, true, false);
    const Align align = cs->align_self;
    Align justify     = cs->justify_self;
    if (justify.kind == AL_LEFT || justify.kind == AL_RIGHT)
        justify.kind = (justify.kind == AL_LEFT) != cb.rtl ? AL_START : AL_END;
    if (on_x(from[block]) != on_x(block))
        cs->align_self = justify, cs->justify_self = align;
    if (from[block] != block && from[block] != in)
        cs->align_self.kind = mirrored(cs->align_self.kind);
    if (from[in] != block && from[in] != in)
        cs->justify_self.kind = mirrored(cs->justify_self.kind);
}

/**
 * Turn the option around as a <try-tactic> says.
 * @param o (Option*)
 * @param tactic (TryTactic)
 * @param cb (AreaFlow) of the containing block
 * @return (void)
 */
static void turn(Option* o, TryTactic tactic, AreaFlow cb) {
    u8 was[4];
    memcpy(was, o->from, sizeof was);
    for (int s = 0; s < 4; s++) {
        int to       = s;
        const bool x = on_x(s), in = x == !cb.wm;
        const bool start = css_flow_side(cb, in, false) == s;
        switch (tactic) {
        case TRY_FLIP_BLOCK:
            to = in ? s : (s + 2) & 3;
            break;
        case TRY_FLIP_INLINE:
            to = in ? (s + 2) & 3 : s;
            break;
        case TRY_FLIP_START:
            to = css_flow_side(cb, !in, !start);
            break;
        case TRY_FLIP_X:
            to = x ? (s + 2) & 3 : s;
            break;
        case TRY_FLIP_Y:
            to = x ? s : (s + 2) & 3;
            break;
        }
        o->from[s] = was[to];
    }
}

/**
 * List the ways to place a box: as it is styled, then its fallbacks. Release them with
 * drop_options().
 * @param L (Layout*)
 * @param b (LBox*)
 * @param o (Option*) out, MAX_OPTIONS
 * @return (int)
 */
static int list_options(Layout* L, LBox* b, Option* o) {
    PositionTry t[MAX_OPTIONS - 1];
    const AreaFlow cb = flow_of(LB(b->b.cb));
    const int n =
        css_position_tries(style_text(b->b.cs, PROP_position_try_fallbacks), t, ARRAY_LEN(t));
    int count = 1;
    o[0]      = (Option){.from = {0, 1, 2, 3}};
    for (int i = 0; i < n; i++) {
        Option x = {.area = t[i].area, .from = {0, 1, 2, 3}, .index = i + 1};
        if (t[i].name.n && is_el(b->b.node))
            x.own = style_of_try(L->se, (Element*)b->b.node, b->b.pseudo - 1, t[i].name);
        if (t[i].name.n && !x.own)
            continue;
        for (int k = 0; k < t[i].ntactics; k++)
            turn(&x, (TryTactic)t[i].tactics[k], cb);
        o[count++] = x;
    }
    return count;
}

/**
 * Release the styles of options.
 * @param o (Option*)
 * @param n (int)
 * @return (void)
 */
static void drop_options(Option* o, int n) {
    for (int i = 0; i < n; i++)
        style_unref(o[i].own);
}

/**
 * Cut the containing block down to the cells of position-area, which also say how to align.
 * @param c (AreaCells)
 * @param from (const u8*) of the option
 * @param a (Rect) the anchor
 * @param g (OofGuide*)
 * @return (void)
 */
static void take_cells(AreaCells c, const u8* from, Rect a, OofGuide* g) {
    const Rect in = g->in;
    for (int y = 0; y < 2; y++) {
        const int low = y ? SIDE_TOP : SIDE_LEFT, was = from[low], of = !on_x(was);
        const int lo  = high(was) ? 2 - c.hi[of] : c.lo[of],
                  hi  = high(was) ? 2 - c.lo[of] : c.hi[of];
        const f32 cb0 = y ? in.y : in.x, cb1 = cb0 + (y ? in.h : in.w), a0 = y ? a.y : a.x,
                  a1               = a0 + (y ? a.h : a.w);
        const f32 at[]             = {MIN(cb0, a0), a0, a1, MAX(cb1, a1)};
        *(y ? &g->in.y : &g->in.x) = at[lo];
        *(y ? &g->in.h : &g->in.w) = at[hi + 1] - at[lo];
        g->filled[y]               = true;
        g->pin[y]                  = lo == hi ? (i8)(2 - lo) : lo ? 0 : hi == 2 ? OOF_AT_CENTER : 2;
    }
}

/**
 * Return the containing block as the options see it. Where that is the page, it is all of the page.
 * @param L (const Layout*)
 * @param b (const LBox*)
 * @param r (Rect) the containing block
 * @return (Rect)
 */
static Rect whole_page(const Layout* L, const LBox* b, Rect r) {
    const LBox* html = LB(L->root->b.first);
    if (LB(b->b.cb) != L->root || b->b.cs->position == POS_FIXED || !html || L->root->wm)
        return r;
    r.h = MAX(r.h, html->ay + html->ph);
    r.w = MAX(r.w, html->ax + html->pw);
    return r;
}

/**
 * Work out the style of an option for this moment: with lengths in place of anchor functions.
 * @param k (Asker*) its default anchor is set
 * @param o (const Option*)
 * @param src (const ComputedStyle*)
 * @param cs (ComputedStyle*) out
 * @return (void)
 */
static void work_out(Asker* k, const Option* o, const ComputedStyle* src, ComputedStyle* cs) {
    const Len none = {.kind = LEN_NONE}, zero = {.kind = LEN_PX};
    *cs     = *src;
    k->from = o->from;
    turn_alignment(cs, o->from, flow_of(LB(k->b->b.cb)));
    for (int s = 0; s < 4; s++) {
        cs->inset[s]  = settled(k, s, src->inset[o->from[s]], (Len){0});
        cs->margin[s] = settled(k, s, src->margin[o->from[s]], zero);
    }
    const bool turned = on_x(o->from[SIDE_LEFT]) != on_x(SIDE_LEFT);
    const Len *x = turned ? &src->height : &src->width, *y = turned ? &src->width : &src->height;
    cs->width  = settled(k, SIDE_LEFT, *x, (Len){0});
    cs->height = settled(k, SIDE_TOP, *y, (Len){0});
    cs->min_w  = settled(k, SIDE_LEFT, turned ? src->min_h : src->min_w, (Len){0});
    cs->min_h  = settled(k, SIDE_TOP, turned ? src->min_w : src->min_h, (Len){0});
    cs->max_w  = settled(k, SIDE_LEFT, turned ? src->max_h : src->max_w, none);
    cs->max_h  = settled(k, SIDE_TOP, turned ? src->max_w : src->max_h, none);
}

/**
 * Forget the cached sizes of a box when its lengths are not those of its latest layout.
 * @param b (LBox*)
 * @param cs (const ComputedStyle*)
 * @return (void)
 */
static void keep_lengths(LBox* b, const ComputedStyle* cs) {
    const Len* l[] = {&cs->width, &cs->height,    &cs->min_w,     &cs->min_h,     &cs->max_w,
                      &cs->max_h, &cs->margin[0], &cs->margin[1], &cs->margin[2], &cs->margin[3]};
    f32 now[MAX_KEPT];
    for (size_t i = 0; i < ARRAY_LEN(l); i++) {
        now[2 * i]     = l[i]->v + (f32)l[i]->kind * 1e7f;
        now[2 * i + 1] = l[i]->pct;
    }
    if (!memcmp(now, b->anch->kept, sizeof now))
        return;
    memcpy(b->anch->kept, now, sizeof now);
    ly_drop_caches(b);
}

typedef struct Default {
    LBox* box;
    bool seen;
    Rect r;
} Default;

/**
 * Place a box as an option says, or only see how much room there would be.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param o (const Option*)
 * @param g (OofGuide*) `measure` is set; the rest is out
 * @param d (Default*) out
 * @return (void)
 */
static void place_option(Layout* L, LBox* b, const Option* o, OofGuide* g, Default* d) {
    const ComputedStyle* src = o->own ? o->own : b->b.cs;
    const Str name           = style_text(src, PROP_position_anchor);
    Str area                 = o->area.n ? o->area : style_text(src, PROP_position_area);
    *d                       = (Default){.seen = true};
    if (str_eq(area, S("none")))
        area = (Str){0};
    if (str_starts(name, S("--")))
        d->box = find_anchor(L, b, atom(name));
    else if (str_eq(name, S("auto")) || (!name.n && area.n))
        d->box = implicit_anchor(L, b);
    if (d->box)
        d->r = anchor_rect(L, d->box, b, &d->seen);
    memset(b->anch->follows, 0, sizeof b->anch->follows);
    const Rect cb = ly_oof_area(b);
    AreaCells cells;
    const bool middle =
        src->justify_self.kind == AL_ANCHOR_CENTER || src->align_self.kind == AL_ANCHOR_CENTER;
    *g       = (OofGuide){.in       = d->box && (area.n || middle) ? whole_page(L, b, cb) : cb,
                          .pin      = {OOF_FREE, OOF_FREE},
                          .center   = {d->r.x + d->r.w / 2, d->r.y + d->r.h / 2},
                          .anchored = d->box != NULL,
                          .measure  = g->measure};
    g->outer = g->in;
    if (d->box && area.n && css_area_cells(area, flow_of(LB(b->b.cb)), flow_of(b), &cells)) {
        take_cells(cells, o->from, d->r, g);
        note_follows(L, b, d->box, 0);
        note_follows(L, b, d->box, 1);
    }
    ComputedStyle cs;
    Asker k = {.L = L, .b = b, .implied = d->box, .in = g->in};
    work_out(&k, o, src, &cs);
    ComputedStyle *was = b->b.cs, *ls = b->ls, *ps = b->ps, turned[2];
    b->b.cs = &cs;
    b->ls   = ly_turned_style(&cs, b->wm, &turned[0]);
    b->ps   = ly_turned_style(&cs, b->pwm, &turned[1]);
    if (!g->measure) {
        keep_lengths(b, &cs);
        b->anch->in = g->in;
        memcpy(b->anch->inset, cs.inset, sizeof cs.inset);
    }
    L->lent   = &cs;
    L->lender = was;
    ly_place_oof(L, b, g);
    L->lent = L->lender = NULL;
    b->b.cs             = was;
    b->ls               = ls;
    b->ps               = ps;
}

/**
 * Order the options by the room they give, as position-try-order says; equal ones stay in order.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param o (Option*)
 * @param n (int)
 * @return (void)
 */
static void order_options(Layout* L, LBox* b, Option* o, int n) {
    const Str by = style_text(b->b.cs, PROP_position_try_order);
    if (!by.n || str_eq(by, S("normal")) || n < 2)
        return;
    const bool in = str_eq(by, S("most-inline-size")), block = str_eq(by, S("most-block-size")),
               wide = str_eq(by, S("most-width")) || (LB(b->b.cb)->wm ? block : in);
    for (int i = 0; i < n; i++) {
        OofGuide g = {.measure = true};
        Default d;
        place_option(L, b, &o[i], &g, &d);
        o[i].room = wide ? g.room_w : g.room_h;
    }
    for (int i = 1; i < n; i++) {
        const Option x = o[i];
        int k          = i;
        for (; k && o[k - 1].room < x.room; k--)
            o[k] = o[k - 1];
        o[k] = x;
    }
}

/**
 * Tell whether position-visibility hides a box.
 * @param b (const LBox*)
 * @param d (const Default*)
 * @param fits (bool)
 * @return (bool)
 */
static bool hidden(const LBox* b, const Default* d, bool fits) {
    const Str v = style_text(b->b.cs, PROP_position_visibility);
    if (!v.n)
        return !d->seen;
    return (str_find(v, S("anchor-visible")) >= 0 && !d->seen) ||
           (str_find(v, S("anchor-valid")) >= 0 && !d->box) ||
           (str_find(v, S("no-overflow")) >= 0 && !fits);
}

/**
 * Tell whether a box is placed by an anchor, or has other places to try.
 * @param b (const LBox*)
 * @return (bool)
 */
bool ly_is_anchored(const LBox* b) {
    const ComputedStyle* s = b->b.cs;
    if (s->align_self.kind == AL_ANCHOR_CENTER || s->justify_self.kind == AL_ANCHOR_CENTER ||
        style_text(s, PROP_position_area).n || style_text(s, PROP_position_try_fallbacks).n ||
        style_text(s, PROP_position_visibility).n)
        return true;
    const Len* sizes[] = {&s->width, &s->height, &s->min_w, &s->min_h, &s->max_w, &s->max_h};
    for (size_t i = 0; i < ARRAY_LEN(sizes); i++)
        if (len_has_anchor(*sizes[i]))
            return true;
    for (int i = 0; i < 4; i++)
        if (len_has_anchor(s->inset[i]) || len_has_anchor(s->margin[i]))
            return true;
    return false;
}

/**
 * Forget which option had room last when a box has got others.
 * @param b (LBox*)
 * @return (void)
 */
static void check_options(LBox* b) {
    if (!b->anch) {
        b->anch       = xcalloc(1, sizeof *b->anch);
        b->anch->best = b->anch->now = -1;
    }
    ComputedStyle *was = b->anch->of, *cs = b->b.cs;
    if (was == cs)
        return;
    if (!was || !str_eq(style_text(was, PROP_position_try_fallbacks),
                        style_text(cs, PROP_position_try_fallbacks)))
        b->anch->best = b->anch->now = -1;
    style_ref(cs);
    style_unref(was);
    b->anch->of = cs;
}

/**
 * Release what a box keeps about its anchor.
 * @param b (LBox*)
 * @return (void)
 */
void ly_free_anchored(LBox* b) {
    if (b->anch)
        style_unref(b->anch->of);
    free(b->anch);
}

/**
 * A frame is about to be shown: the options that boxes are placed by now are those they stay with
 * as long as there is room.
 * @param L (Layout*)
 * @return (void)
 */
void layout_keep_options(Layout* L) {
    for (size_t i = 0; L->anchored && i < L->oofs.n; i++)
        if (L->oofs.p[i]->anch)
            L->oofs.p[i]->anch->best = L->oofs.p[i]->anch->now;
}

/**
 * The @position-try rules have changed: find a place for all boxes again.
 * @param L (Layout*)
 * @return (void)
 */
void ly_new_options(Layout* L) {
    const u32 now = style_tries_version(L->se);
    if (L->tries_seen == now)
        return;
    L->tries_seen = now;
    L->moved |= L->anchored;
    for (size_t i = 0; i < L->oofs.n; i++)
        if (L->oofs.p[i]->anch)
            L->oofs.p[i]->anch->best = L->oofs.p[i]->anch->now = -1;
}

/**
 * Show a box, or leave it and all in it out of the picture.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param seen (bool)
 * @return (void)
 */
void ly_see(Layout* L, LBox* b, bool seen) {
    if (b->b.unseen == !seen)
        return;
    b->b.unseen = !seen;
    L->tree_version++;
}

/**
 * Lay out and place a box by its anchor: in the first of its options that has room, or as it is
 * styled when none has.
 * @param L (Layout*)
 * @param b (LBox*)
 * @return (void)
 */
void ly_place_anchored(Layout* L, LBox* b) {
    check_options(b);
    L->anchored = true;
    Option o[MAX_OPTIONS];
    const int n = list_options(L, b, o);
    if (n > 1 && LB(b->b.cb) == L->root)
        L->follows = true;
    order_options(L, b, o, n);
    OofGuide g = {0};
    Default d;
    int first = 0;
    for (int i = 0; i < n; i++)
        if (o[i].index == b->anch->best)
            first = i;
    int used = -1;
    for (int i = -1; i < n && used < 0; i++) {
        const int at = i < 0 ? first : i;
        g            = (OofGuide){0};
        place_option(L, b, &o[at], &g, &d);
        if (g.fits || n == 1)
            used = at;
    }
    if (used >= 0)
        b->anch->now = o[used].index;
    else {
        int at = 0;
        for (int i = 0; i < n; i++)
            if (o[i].index == MAX(b->anch->best, 0))
                at = i;
        g = (OofGuide){0};
        place_option(L, b, &o[at], &g, &d);
    }
    ly_see(L, b, !hidden(b, &d, g.fits));
    drop_options(o, n);
}

/**
 * Return the insets a box got by its anchor, as getComputedStyle() gives them.
 * @param b (const LBox*) laid out
 * @param out (f32[4]) top right bottom left; auto is what the place of the box makes of it
 * @return (bool) false: it was not placed that way
 */
bool ly_anchored_insets(const LBox* b, f32 out[4]) {
    if (!b->anch || !ly_is_anchored(b))
        return false;
    const Rect in   = b->anch->in;
    const f32 at[4] = {b->ay - b->b.mt - in.y, in.x + in.w - (b->ax + b->pw + b->b.mr),
                       in.y + in.h - (b->ay + b->ph + b->b.mb), b->ax - b->b.ml - in.x};
    for (int s = 0; s < 4; s++)
        out[s] = len_is_auto(b->anch->inset[s])
                     ? at[s]
                     : len_resolve(b->anch->inset[s], on_x(s) ? in.w : in.h);
    return true;
}
