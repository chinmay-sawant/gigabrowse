#include "input.h"

enum {
    DEEP = 400,
    LONG = 512,
};

typedef struct Search {
    const Box* s;
    Rect port;
    int seen;
} Search;

/**
 * Return the style that says whether a scroller holds on to something.
 * @param v (View*)
 * @param s (const Box*)
 * @return (const ComputedStyle*)
 */
static const ComputedStyle* own_style(View* v, const Box* s) {
    if (s->kind != BOX_VIEWPORT)
        return s->cs;
    const Element* root = doc_element(v->doc);
    return root ? root->style : NULL;
}

/**
 * Get what shows of a scroller without its scroll-padding, in the coordinates of its content.
 * @param v (View*)
 * @param s (Box*)
 * @return (Rect)
 */
static Rect shown_part(View* v, Box* s) {
    const ComputedStyle* cs = own_style(v, s);
    Rect p                  = box_padding_rect(s);
    if (s->kind == BOX_VIEWPORT)
        page_view_size(v->p, &p.w, &p.h);
    const f32 l = len_resolve(cs->scroll_padding[SIDE_LEFT], p.w),
              t = len_resolve(cs->scroll_padding[SIDE_TOP], p.h),
              r = len_resolve(cs->scroll_padding[SIDE_RIGHT], p.w),
              b = len_resolve(cs->scroll_padding[SIDE_BOTTOM], p.h);
    return (Rect){p.x + s->scroll_x + l, p.y + s->scroll_y + t, p.w - l - r, p.h - t - b};
}

/**
 * Tell whether a box and all in it are left out.
 * @param b (const Box*)
 * @param s (const Box*)
 * @return (bool)
 */
static bool left_out(const Box* b, const Box* s) {
    const ComputedStyle* cs = b->cs;
    if (b->kind == BOX_BR || !cs)
        return true;
    if (b->kind == BOX_TEXT || b->anonymous)
        return false;
    return cs->overflow_anchor == 1 || cs->position == POS_STICKY || !box_moves_with(b, s);
}

/**
 * Tell whether a rectangle shows in another one.
 * @param a (Rect)
 * @param b (Rect)
 * @return (bool)
 */
static bool meet(Rect a, Rect b) {
    return a.w > 0 && a.h > 0 && a.x < b.x + b.w && a.x + a.w > b.x && a.y < b.y + b.h &&
           a.y + a.h > b.y;
}

/**
 * Tell whether a rectangle lies in another one.
 * @param a (Rect)
 * @param b (Rect)
 * @return (bool)
 */
static bool lies_in(Rect a, Rect b) {
    return a.x >= b.x && a.y >= b.y && a.x + a.w <= b.x + b.w && a.y + a.h <= b.y + b.h;
}

/**
 * Tell whether nothing further inside a box can be a better one to hold on to than the box itself.
 * @param b (const Box*)
 * @return (bool)
 */
static bool is_whole(const Box* b) {
    return b->kind == BOX_TEXT || b->is_replaced || box_is_scroller(b);
}

/**
 * Find the first box in b, which stands at x, y, that is in view, as deep down as it goes on over
 * the edge of what shows.
 * @param q (Search*)
 * @param b (const Box*)
 * @param x (f32)
 * @param y (f32)
 * @param depth (int)
 * @return (const Box*)
 */
static const Box* first_shown(Search* q, const Box* b, f32 x, f32 y, int depth) {
    for (const Box* k = b->first; k; k = k->next) {
        q->seen++;
        const Rect r     = {x + k->x, y + k->y, k->w, k->h};
        const Rect all   = {r.x + k->overflow.x, r.y + k->overflow.y, k->overflow.w, k->overflow.h};
        const bool whole = is_whole(k), shows = meet(r, q->port);
        if (left_out(k, q->s) ||
            (!shows && k->kind != BOX_INLINE && (whole || !meet(all, q->port))))
            continue;
        const bool own  = shows && k->node && !k->anonymous && !k->pseudo && k->kind != BOX_INLINE;
        const bool deep = !whole && depth < DEEP;
        if (own && (!deep || lies_in(all, q->port)))
            return k;
        const Box* in = deep ? first_shown(q, k, r.x, r.y, depth + 1) : NULL;
        if (in || own)
            return in ? in : k;
    }
    return NULL;
}

/**
 * Return the box of the focused element if it takes text and shows in a scroller, or NULL.
 * @param v (View*)
 * @param q (const Search*)
 * @return (Box*)
 */
static Box* typed_in(View* v, const Search* q) {
    Element* e = v->focus;
    Box* b = e && (editing_host(&e->n) || e->tag == T_textarea || e->tag == T_input) ? box_of(&e->n)
                                                                                     : NULL;
    if (!b || !box_moves_with(b, q->s) || !meet(box_rect_in(b, q->s, false), q->port))
        return NULL;
    for (const Box* p = b; p != q->s; p = p->parent)
        if (!p || left_out(p, q->s) || (p != b && box_is_scroller(p)))
            return NULL;
    return b;
}

/**
 * Return the edge of a box where blocks start, in the content of a scroller.
 * @param v (View*)
 * @param b (Box*)
 * @param s (Box*)
 * @return (f32)
 */
static f32 start_edge(View* v, Box* b, Box* s) {
    const Rect r = box_rect_in(b, s, false);
    const u8 wm  = own_style(v, s)->writing_mode;
    if (wm != 1 && wm != 3)
        return wm ? r.x : r.y;
    const Rect p = box_padding_rect(s);
    return r.x + r.w - (p.x + p.w);
}

/**
 * Return the offset of a scroller along its block axis.
 * @param v (View*)
 * @param s (const Box*)
 * @return (f32)
 */
static f32 block_offset(View* v, const Box* s) {
    return own_style(v, s)->writing_mode ? s->scroll_x : s->scroll_y;
}

/**
 * Add numbers to a hash.
 * @param h (u64)
 * @param l (const Len*)
 * @param n (int)
 * @return (u64)
 */
static u64 mix(u64 h, const Len* l, int n) {
    for (int i = 0; i < n; i++) {
        const f32 at[3] = {(f32)l[i].kind, l[i].v, l[i].pct};
        u32 w[3];
        memcpy(w, at, sizeof w);
        for (int k = 0; k < 3; k++)
            h = (h ^ w[k]) * 0x100000001b3ull;
    }
    return h;
}

/**
 * Hash what authors say about the place and size of a box and all around it in a scroller. When
 * that changes the page moves things on purpose.
 * @param b (const Box*)
 * @param s (const Box*)
 * @return (u64)
 */
static u64 placed_by(const Box* b, const Box* s) {
    u64 h = 0xcbf29ce484222325ull;
    for (; b && b != s; b = b->parent) {
        const ComputedStyle* cs = b->cs;
        if (!cs || b->anonymous || b->kind == BOX_TEXT)
            continue;
        h = mix(h, &cs->width, 1);
        h = mix(h, &cs->height, 1);
        h = mix(h, (Len[]){cs->min_w, cs->min_h, cs->max_w, cs->max_h}, 4);
        h = mix(mix(mix(h, cs->margin, 4), cs->padding, 4), cs->inset, 4);
        h = (h ^ (cs->position | (u64)cs->ntransform << 8)) * 0x100000001b3ull;
        for (int i = 0; i < cs->ntransform; i++)
            h = mix(h, (const Len[]){cs->transform[i].lx, cs->transform[i].ly}, 2);
    }
    return h;
}

/**
 * Return the box of a scroller, or NULL when it scrolls no more.
 * @param v (View*)
 * @param e (Element*) NULL: the document
 * @return (Box*)
 */
static Box* scroller_box(View* v, Element* e) {
    Box* s = e ? box_of(&e->n) : layout_root(v->l);
    return s && box_is_scroller(s) && own_style(v, s) ? s : NULL;
}

/**
 * Tell whether overflow-anchor or the like keeps a scroller from holding on to a box.
 * @param v (View*)
 * @param b (const Box*)
 * @param s (const Box*)
 * @return (bool)
 */
static bool excluded(View* v, const Box* b, const Box* s) {
    while (b && b != s && !left_out(b, s))
        b = b->parent;
    return b != s || own_style(v, s)->overflow_anchor == 1;
}

/**
 * Choose again what to hold on to, now that something else has the focus.
 * @param v (View*)
 * @return (void)
 */
void anchoring_refocus(View* v) {
    for (size_t i = 0; i < v->anchored.n; i++)
        v->anchored.p[i].stale = true;
    if (v->anchored.n && !view_dirty(v))
        anchoring_hold(v, true);
}

/**
 * Look for the box to hold on to in a scroller, and note where it is.
 * @param v (View*)
 * @param a (Anchored*)
 * @param s (Box*)
 * @return (void)
 */
static void hold(View* v, Anchored* a, Box* s) {
    Search q = {.s = s, .port = shown_part(v, s)};
    Box* b   = a->node ? box_of((Node*)a->node) : NULL;
    const bool ok =
        b && a->cost > LONG && box_moves_with(b, s) && meet(box_rect_in(b, s, false), q.port);
    if (!ok) {
        b = own_style(v, s)->overflow_anchor == 1 ? NULL : typed_in(v, &q);
        if (!b && own_style(v, s)->overflow_anchor != 1)
            b = (Box*)(uintptr_t)first_shown(&q, s, 0, 0, 0);
        a->cost = q.seen;
    }
    a->node  = b ? b->node : NULL;
    a->stale = false;
    a->off   = block_offset(v, s);
    if (b) {
        a->at     = start_edge(v, b, s);
        a->placed = placed_by(b, s);
    }
}

/**
 * Note that a scroller has moved; at its start it holds on to nothing.
 * @param v (View*)
 * @param e (Element*) NULL: the document
 * @return (void)
 */
void anchoring_moved(View* v, Element* e) {
    const Box* s  = scroller_box(v, e);
    const f32 off = s ? block_offset(v, s) : 0;
    for (size_t i = v->anchored.n; i-- > 0;)
        if (v->anchored.p[i].el == e) {
            if (off == 0)
                vec_remove(&v->anchored, i);
            else {
                v->anchored.p[i].stale = true;
                v->anchored.p[i].off   = off;
                v->anchored.p[i].mine  = false;
            }
            return;
        }
    if (off != 0)
        vec_push(&v->anchored, ((Anchored){.el = e, .off = off, .stale = true}));
}

/**
 * Choose what to hold on to wherever something has scrolled. Boxes have to be up to date.
 * @param v (View*)
 * @param all (bool) false: not where that took long, which can wait for the frame
 * @return (void)
 */
void anchoring_hold(View* v, bool all) {
    for (size_t i = v->anchored.n; i-- > 0;) {
        Anchored* a = &v->anchored.p[i];
        Box* s      = a->stale || !a->node ? scroller_box(v, a->el) : NULL;
        if (s && (all || a->cost <= LONG))
            hold(v, a, s);
    }
}

/**
 * Tell whether a scroll event is to come for a scroller, or call it off.
 * @param v (View*)
 * @param e (Element*) NULL: the document
 * @param drop (bool)
 * @return (bool)
 */
static bool event_waits(View* v, Element* e, bool drop) {
    if (!e) {
        const bool is = v->doc_scrolled;
        v->doc_scrolled &= !drop;
        return is;
    }
    for (size_t i = 0; i < v->scrolled.n; i++)
        if (v->scrolled.p[i] == e) {
            if (drop)
                vec_remove(&v->scrolled, i);
            return true;
        }
    return false;
}

/**
 * Scroll along the block axis to follow a box. Nobody hears of it when it ends where it began.
 * @param v (View*)
 * @param a (Anchored*)
 * @param s (const Box*)
 * @param to (f32)
 * @return (void)
 */
static void follow(View* v, Anchored* a, const Box* s, f32 to) {
    if (!event_waits(v, a->el, false)) {
        a->mine  = true;
        a->began = block_offset(v, s);
    }
    const bool x = own_style(v, s)->writing_mode;
    scroll_now(v, a->el, x ? to : s->scroll_x, x ? s->scroll_y : to);
    if (a->mine && fabsf(block_offset(v, s) - a->began) < 0.01f)
        event_waits(v, a->el, true);
}

/**
 * After a layout: scroll by what the boxes held on to have moved.
 * @param v (View*)
 * @return (void)
 */
void anchoring_layout(View* v) {
    const bool on_purpose = style_flow_changed(v->se);
    if (!v->anchored.n && v->sy != 0)
        anchoring_moved(v, NULL);
    for (size_t i = 0; i < v->anchored.n; i++) {
        Anchored a = v->anchored.p[i];
        Box *s = scroller_box(v, a.el), *b = a.node ? box_of((Node*)a.node) : NULL;
        if (!s || a.stale || !b || !box_moves_with(b, s) || on_purpose ||
            a.placed != placed_by(b, s) || excluded(v, b, s)) {
            v->anchored.p[i].stale = true;
            continue;
        }
        const f32 by = start_edge(v, b, s) - a.at, to = a.off + by;
        const size_t n = v->anchored.n;
        if (by != 0 && fabsf(to - block_offset(v, s)) > 0.001f) {
            if (v->smooth.on && v->smooth.el == a.el) {
                const bool x = own_style(v, s)->writing_mode;
                *(x ? &v->smooth.x0 : &v->smooth.y0) += by;
                *(x ? &v->smooth.x1 : &v->smooth.y1) += by;
            }
            follow(v, &a, s, to);
        }
        if (v->anchored.n < n) {
            i--;
            continue;
        }
        v->anchored.p[i].at    = a.at + by;
        v->anchored.p[i].off   = block_offset(v, s);
        v->anchored.p[i].stale = false;
        v->anchored.p[i].mine  = a.mine;
        v->anchored.p[i].began = a.began;
    }
    anchoring_hold(v, true);
}

/**
 * Forget a node that goes away.
 * @param v (View*)
 * @param n (const Node*)
 * @return (void)
 */
void anchoring_drop(View* v, const Node* n) {
    for (size_t i = v->anchored.n; i-- > 0;) {
        if (v->anchored.p[i].node == n)
            v->anchored.p[i].node = NULL;
        if ((const Node*)v->anchored.p[i].el == n)
            vec_remove(&v->anchored, i);
    }
}
