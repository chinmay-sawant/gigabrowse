#include "input.h"
#include <math.h>

enum { SNAP_X = 1, SNAP_Y, SNAP_BLOCK, SNAP_INLINE, SNAP_BOTH, SNAP_MANDATORY = 8 };

enum { ALIGN_START = 1, ALIGN_END, ALIGN_CENTER };

#define NEAR_PART 3
#define PUSH 30.f

typedef struct Search {
    int axis, way;
    f32 from, want, across;
    const Element* kept;
    f32 at, before, after;
    const Element* el;
    f32 filled;
    f32 stop;
    bool found, stays, fills, stops;
} Search;

/**
 * Return the style that says how e snaps; that of the root element for the document.
 * @param v (View*)
 * @param e (Element*)
 * @return (const ComputedStyle*)
 */
static const ComputedStyle* snap_style(View* v, Element* e) {
    const Element* own = e ? e : doc_element(v->doc);
    return own ? own->style : NULL;
}

/**
 * Tell whether e, or the document for NULL, snaps along an axis.
 * @param cs (const ComputedStyle*)
 * @param axis (int)
 * @return (bool)
 */
static bool snaps_along(const ComputedStyle* cs, int axis) {
    const int type = cs->scroll_snap_type & 7;
    const int same = (cs->writing_mode != 0) == axis ? SNAP_INLINE : SNAP_BLOCK;
    return type == SNAP_BOTH || type == same || type == (axis ? SNAP_Y : SNAP_X);
}

/**
 * Tell whether e, or the document for NULL, has a scroll-snap-type.
 * @param v (View*)
 * @param e (Element*)
 * @return (bool)
 */
bool snap_wanted(View* v, Element* e) {
    const ComputedStyle* cs = snap_style(v, e);
    return cs && cs->scroll_snap_type & 7;
}

/**
 * Return how a box wants to be aligned along an axis: 0 or ALIGN_*, start being left or top.
 * @param cs (const ComputedStyle*) of the scroller
 * @param b (const Box*)
 * @param axis (int)
 * @return (int)
 */
static int snap_align(const ComputedStyle* cs, const Box* b, int axis) {
    if (!b->cs || b->kind == BOX_TEXT)
        return 0;
    const bool in_line = (cs->writing_mode != 0) == axis;
    const int k        = in_line ? b->cs->scroll_snap_align >> 2 : b->cs->scroll_snap_align & 3;
    const bool back = in_line ? cs->direction == 1 : cs->writing_mode == 1 || cs->writing_mode == 3;
    return k == ALIGN_CENTER || !k || !back ? k : k == ALIGN_START ? ALIGN_END : ALIGN_START;
}

/**
 * Tell whether an offset is on the side that was meant.
 * @param q (const Search*)
 * @param at (f32)
 * @return (bool)
 */
static bool on_way(const Search* q, f32 at) {
    return !q->way || (at - q->from) * (f32)q->way >= 0.5f;
}

/**
 * Weigh the position at which one box is aligned.
 * @param q (Search*)
 * @param el (const Element*)
 * @param at (f32)
 * @param stop (bool) nothing may pass it
 * @return (void)
 */
static void weigh(Search* q, const Element* el, f32 at, bool stop) {
    if (at <= q->want)
        q->before = MAX(q->before, at);
    if (at >= q->want)
        q->after = MIN(q->after, at);
    if (q->stays || !on_way(q, at))
        return;
    if (stop && q->way && (!q->stops || fabsf(at - q->from) < fabsf(q->stop - q->from))) {
        q->stops = true;
        q->stop  = at;
    }
    q->stays = el && el == q->kept;
    if (q->found && !q->stays && fabsf(at - q->want) >= fabsf(q->at - q->want))
        return;
    q->found = true;
    q->at    = at;
    q->el    = el;
}

/**
 * Look at one box in the scroller s.
 * @param q (Search*)
 * @param s (Box*)
 * @param cs (const ComputedStyle*) of the scroller
 * @param port (Rect) the scrollport in page space
 * @param b (Box*)
 * @return (void)
 */
static void look_at(Search* q, Box* s, const ComputedStyle* cs, Rect port, Box* b) {
    const int k = snap_align(cs, b, q->axis);
    if (!k)
        return;
    const Rect r = scroll_target(b), all = box_scroll_area(s);
    const f32 x = r.x - port.x + s->scroll_x, y = r.y - port.y + s->scroll_y;
    const f32 lo = q->axis ? y : x, n = q->axis ? r.h : r.w, room = q->axis ? port.h : port.w;
    const f32 side = q->axis ? x : y, m = q->axis ? r.w : r.h, wide = q->axis ? port.w : port.h;
    if (side >= q->across + wide || side + m <= q->across)
        return;
    const f32 fill = CLAMP(q->want, lo, MAX(lo, lo + n - room));
    if (n > room && on_way(q, fill) &&
        (!q->fills || fabsf(fill - q->want) < fabsf(q->filled - q->want))) {
        q->fills  = true;
        q->filled = fill;
    }
    const f32 least = q->axis ? all.y : all.x, most = least + (q->axis ? all.h : all.w);
    const f32 at = lo + (k == ALIGN_START ? 0 : k == ALIGN_END ? n - room : (n - room) / 2);
    weigh(q, b->pseudo ? NULL : as_el(b->node), CLAMP(at, least, most), b->cs->scroll_snap_stop);
}

/**
 * Tell whether a box that wants to be aligned counts for the scroller s: when s is the first one
 * around its containing blocks that scrolls or snaps.
 * @param s (const Box*)
 * @param b (const Box*)
 * @return (bool)
 */
static bool owns(const Box* s, const Box* b) {
    if (!b->cs || !b->cs->scroll_snap_align || b->cs->position == POS_FIXED)
        return false;
    for (b = b->oof && b->cb ? b->cb : b->parent; b && b != s;
         b = b->oof && b->cb ? b->cb : b->parent)
        if (box_is_scroller(b) ||
            (b->cs && b->cs->scroll_snap_type & 7 && b->parent->kind != BOX_VIEWPORT))
            return false;
    return b == s;
}

/**
 * Find the position to rest at along an axis; false when it can stay where it wants to.
 * @param v (View*)
 * @param s (Box*) the scroller
 * @param cs (const ComputedStyle*) of the scroller
 * @param q (Search*)
 * @return (bool)
 */
static bool search(View* v, Box* s, const ComputedStyle* cs, Search* q) {
    const bool sure = cs->scroll_snap_type & SNAP_MANDATORY;
    const Rect port = scrollport(v, s);
    const f32 room  = q->axis ? port.h : port.w;
    q->before       = -INFINITY;
    q->after        = INFINITY;
    for (Box* b = s->first; b;) {
        if (owns(s, b))
            look_at(q, s, cs, port, b);
        if (b->first) {
            b = b->first;
            continue;
        }
        while (b != s && !b->next)
            b = b->parent;
        b = b == s ? NULL : b->next;
    }
    if (q->fills && !q->stays && q->after - q->before > room &&
        (!q->found || fabsf(q->filled - q->want) < fabsf(q->at - q->want))) {
        q->found = true;
        q->at    = q->filled;
        q->el    = NULL;
    }
    if (q->stops && (q->want - q->stop) * (f32)q->way > 0) {
        q->found = true;
        q->at    = q->stop;
        q->el    = NULL;
        return true;
    }
    if (!q->found)
        return false;
    return q->stays || sure || fabsf(q->at - q->want) <= room / NEAR_PART;
}

/**
 * Move a position to where the scroller s snaps, and tell what it then is snapped to.
 * @param v (View*)
 * @param e (Element*) its element, NULL for the document
 * @param s (Box*)
 * @param at (f32[2])
 * @param from (const f32[2]) where the scrolling began
 * @param way (const int[2]) the direction that was meant, or 0
 * @param kept (const Element*[2]) in: what it was snapped to. Out: what it is snapped to
 * @return (void)
 */
static void snap(View* v, Element* e, Box* s, f32 at[2], const f32 from[2], const int way[2],
                 const Element* kept[2]) {
    const ComputedStyle* cs = snap_style(v, e);
    const Rect all          = box_scroll_area(s);
    at[0]                   = CLAMP(at[0], all.x, all.x + all.w);
    at[1]                   = CLAMP(at[1], all.y, all.y + all.h);
    for (int i = 0; i < 2; i++) {
        if (!cs || !snaps_along(cs, i)) {
            kept[i] = NULL;
            continue;
        }
        const Search q0 = {.axis   = i,
                           .way    = way[i],
                           .from   = from[i],
                           .want   = at[i],
                           .across = at[!i],
                           .kept   = kept[i]};
        Search q        = q0;
        bool ok         = search(v, s, cs, &q);
        if (!q.found && q0.way && cs->scroll_snap_type & SNAP_MANDATORY) {
            q     = q0;
            q.way = 0;
            ok    = search(v, s, cs, &q);
        }
        kept[i] = ok ? q.el : NULL;
        if (ok)
            at[i] = q.at;
    }
}

/**
 * Return where to note what e, or the document for NULL, is snapped to.
 * @param v (View*)
 * @param e (Element*)
 * @return (const Element**)
 */
static const Element** snapped_of(View* v, Element* e) {
    return e ? elx(v, e, true)->snapped : v->snapped;
}

/**
 * Scroll e, or the document for NULL, to x, y or to where it snaps then.
 * @param v (View*)
 * @param e (Element*)
 * @param x (f32)
 * @param y (f32)
 * @param smooth (bool)
 * @param way_x (int) -1 or 1 for a step to a side, which goes on to the next position there, or 0
 * @param way_y (int)
 * @return (void)
 */
void scroll_snapped(View* v, Element* e, f32 x, f32 y, bool smooth, int way_x, int way_y) {
    if (!live(v))
        return;
    view_update(v);
    Box* s                 = e ? box_of(&e->n) : layout_root(v->l);
    f32 at[2]              = {x, y};
    const Element* kept[2] = {0};
    const bool on          = s && box_is_scroller(s) && snap_wanted(v, e);
    if (on) {
        f32 from[2] = {s->scroll_x, s->scroll_y};
        if (v->smooth.on && v->smooth.el == e) {
            if ((x - v->smooth.x1) * (f32)way_x > 0)
                from[0] = v->smooth.x1;
            if ((y - v->smooth.y1) * (f32)way_y > 0)
                from[1] = v->smooth.y1;
        }
        snap(v, e, s, at, from, (const int[2]){way_x, way_y}, kept);
    }
    scroll_free(v, e, at[0], at[1], smooth);
    if (on)
        memcpy(snapped_of(v, e), kept, sizeof kept);
}

/**
 * Scroll as page_scroll_element does, but as a step from where e stands now.
 * @param p (Page*)
 * @param e (Element*) NULL: the document
 * @param x (f32)
 * @param y (f32)
 * @param smooth (bool)
 * @return (void)
 */
void page_scroll_step(Page* p, Element* e, f32 x, f32 y, bool smooth) {
    if (!p || p->dead)
        return;
    view_update(p->v);
    const Box* s = e ? box_of(&e->n) : layout_root(p->v->l);
    if (!s)
        return;
    scrolled_by(p->v, e, x - s->scroll_x, y - s->scroll_y);
    scroll_snapped(p->v, e, x, y, smooth, (x > s->scroll_x) - (x < s->scroll_x),
                   (y > s->scroll_y) - (y < s->scroll_y));
}

/**
 * Glide to where e snaps after the user has let go of it.
 * @param v (View*)
 * @param e (Element*) NULL: the document
 * @param dx (f32) how far it was pushed: from PUSH on to the next position on that side
 * @param dy (f32)
 * @return (void)
 */
void snap_settle(View* v, Element* e, f32 dx, f32 dy) {
    view_update(v);
    Box* s = e ? box_of(&e->n) : layout_root(v->l);
    if (!s || !box_is_scroller(s) || !snap_wanted(v, e))
        return;
    f32 at[2]              = {s->scroll_x, s->scroll_y};
    const Element* kept[2] = {0};
    const int way[2]       = {(dx >= PUSH) - (dx <= -PUSH), (dy >= PUSH) - (dy <= -PUSH)};
    snap(v, e, s, at, (const f32[2]){at[0] - dx, at[1] - dy}, way, kept);
    if (fabsf(at[0] - s->scroll_x) >= 0.5f || fabsf(at[1] - s->scroll_y) >= 0.5f)
        scroll_free(v, e, at[0], at[1], true);
    memcpy(snapped_of(v, e), kept, sizeof kept);
}

/**
 * Tell whether the user or a smooth scroll moves e right now.
 * @param v (View*)
 * @param e (const Element*)
 * @return (bool)
 */
static bool in_motion(View* v, const Element* e) {
    const Pointer* q = pointer_of(v->p);
    return (v->smooth.on && v->smooth.el == e) ||
           (q->snap_t && q->wheel_v == v && q->wheel_el == e) ||
           (q->drag == DRAG_SCROLLBAR && q->drag_v == v && q->drag_el == e);
}

/**
 * After a layout: scrollers stay at what they were snapped to, and mandatory ones snap at once.
 * @param v (View*)
 * @return (void)
 */
void snap_layout(View* v) {
    for (size_t i = 0; i < v->snappers.n; i++) {
        Element* e = v->snappers.p[i];
        Box* s     = e ? box_of(&e->n) : layout_root(v->l);
        if (!s || !box_is_scroller(s) || in_motion(v, e))
            continue;
        const Element** was    = snapped_of(v, e);
        const Element* kept[2] = {was[0], was[1]};
        f32 at[2]              = {s->scroll_x, s->scroll_y};
        if (!kept[0] && !kept[1] && !(snap_style(v, e)->scroll_snap_type & SNAP_MANDATORY))
            continue;
        snap(v, e, s, at, at, (const int[2]){0}, kept);
        if (fabsf(at[0] - s->scroll_x) >= 0.5f || fabsf(at[1] - s->scroll_y) >= 0.5f)
            scroll_now(v, e, at[0], at[1]);
        memcpy(snapped_of(v, e), kept, sizeof kept);
    }
    v->snappers.n = 0;
}
