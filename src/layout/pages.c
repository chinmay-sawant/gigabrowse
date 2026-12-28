#include "internal.h"

#define PAGES_MAX 20000

typedef struct Page {
    f32 top, h, w;
    Atom name;
    bool blank;
} Page;

struct Pages {
    LayoutPages of;
    VEC(Page) v;
    bool set;
    u8 wm;
    f32 vw;
};

/**
 * Append a page below the last one.
 * @param p (Pages*)
 * @param name (Atom)
 * @param blank (bool)
 * @return (void)
 */
static void add(Pages* p, Atom name, bool blank) {
    const f32 top = p->v.n ? vec_last(&p->v).top + vec_last(&p->v).h : 0;
    f32 w         = 0;
    f32 h         = p->of.size(p->of.ud, (int)p->v.n, name, blank, &w);
    if (p->wm) {
        const f32 across = w;
        w                = h;
        h                = across;
    }
    vec_push(&p->v, (Page){top, p->v.n + 1 < PAGES_MAX ? MAX(h, 8.f) : INFINITY, w, name, blank});
}

/**
 * Return the page that has y of the strip, making the pages up to it.
 * @param p (Pages*)
 * @param y (f32)
 * @return (size_t) to be had before p->v.p, which moves when pages are made
 */
static size_t find(Pages* p, f32 y) {
    while (vec_last(&p->v).top + vec_last(&p->v).h <= y + 0.005f)
        add(p, vec_last(&p->v).name, false);
    size_t lo = 0, hi = p->v.n;
    while (hi - lo > 1) {
        const size_t m = (lo + hi) / 2;
        if (p->v.p[m].top <= y + 0.005f)
            lo = m;
        else
            hi = m;
    }
    return lo;
}

/**
 * Tell whether y of the strip is where a page begins.
 * @param p (Pages*)
 * @param y (f32)
 * @return (bool)
 */
bool ly_page_top(Pages* p, f32 y) {
    const size_t i = find(p, y);
    const Page* g  = &p->v.p[i];
    return y - g->top < 0.01f;
}

/**
 * Note that the flow is laid out.
 * @param L (Layout*)
 * @return (void)
 */
void ly_pages_settle(Layout* L) {
    if (L->pages)
        L->pages->set = true;
}

/**
 * Return where the page ends that has y of the strip.
 * @param p (Pages*)
 * @param y (f32)
 * @return (f32)
 */
f32 ly_page_end(Pages* p, f32 y) {
    const size_t i = find(p, y);
    const Page* g  = &p->v.p[i];
    return g->top + g->h;
}

/**
 * Forget the pages after the one that has y of the strip: what is below is laid out again.
 * @param p (Pages*)
 * @param y (f32)
 * @return (void)
 */
void ly_pages_rewind(Pages* p, f32 y) {
    if (!p->set)
        p->v.n = find(p, y) + 1;
}

/**
 * Return the width of the content of the page that has y of the strip.
 * @param p (Pages*)
 * @param y (f32)
 * @return (f32)
 */
f32 ly_page_w(Pages* p, f32 y) {
    const size_t i = find(p, y);
    return p->v.p[i].w;
}

/**
 * Return the height that a thing may have to fit on a page by itself.
 * @param p (Pages*)
 * @return (f32)
 */
f32 ly_page_room(Pages* p) {
    if (!p->v.n)
        return INFINITY;
    while (p->v.n < 2)
        add(p, p->v.p[0].name, false);
    return MAX(p->v.p[0].h, p->v.p[1].h);
}

/**
 * Return the name of the page that a box asks for, by itself or through what is around it.
 * @param c (const LBox*)
 * @return (Atom)
 */
static Atom name_of(const LBox* c) {
    for (; c; c = ly_parent(c)) {
        const Str s = c->b.anonymous || !c->b.cs ? S("") : str_trim(style_text(c->b.cs, PROP_page));
        if (s.n && !str_ieq(s, S("auto")))
            return atom(s);
    }
    return 0;
}

/**
 * Return the first or last child that is in the flow, or NULL.
 * @param c (const LBox*)
 * @param last (bool)
 * @return (const LBox*)
 */
static const LBox* end_child(const LBox* c, bool last) {
    const LBox* k = LB(last ? c->b.last : c->b.first);
    while (k && (k->b.oof || k->b.is_float || k->b.kind == BOX_MARKER))
        k = LB(last ? k->b.prev : k->b.next);
    return k;
}

/**
 * Tell whether breaks before and after the children of a box are breaks between pages.
 * @param c (const LBox*)
 * @return (bool)
 */
static bool has_breaks(const LBox* c) {
    return (c->b.kind == BOX_BLOCK || c->b.kind == BOX_VIEWPORT) && !c->b.is_replaced &&
           !c->b.has_inline_children && !c->orth;
}

/**
 * Tell whether a break at the edge of a box is one at the edge of its first or last child.
 * @param c (const LBox*)
 * @return (bool)
 */
static bool passes_breaks(const LBox* c) {
    return has_breaks(c) || c->b.kind == BOX_FLEX || c->b.kind == BOX_GRID ||
           c->b.kind == BOX_TABLE_WRAPPER || c->b.kind == BOX_TABLE ||
           c->b.kind == BOX_TABLE_SECTION;
}

/**
 * Return the name of the page a box begins or ends with.
 * @param c (const LBox*)
 * @param last (bool)
 * @return (Atom)
 */
static Atom edge_name(const LBox* c, bool last) {
    for (int i = 0; i < 64 && has_breaks(c); i++) {
        const LBox* k = end_child(c, last);
        if (!k)
            break;
        c = k;
    }
    return name_of(c);
}

/**
 * Return the forced break before or after a box; those of its first or last child count too.
 * @param c (const LBox*)
 * @param after (bool)
 * @return (int) a value of break-before, 0: none
 */
static int side_of(const LBox* c, bool after) {
    int found = 0;
    for (int i = 0; c && i < 64; i++) {
        const int v = after ? c->b.cs->break_after : c->b.cs->break_before;
        if (!c->b.anonymous && v >= BREAK_PAGE && v <= BREAK_VERSO &&
            (!found || found == BREAK_PAGE || !after))
            found = v == BREAK_PAGE && found ? found : v;
        if (!passes_breaks(c))
            break;
        c = end_child(c, after);
    }
    return found;
}

/**
 * Tell whether a page is one of those that a forced break asks for.
 * @param p (const Pages*)
 * @param i (size_t)
 * @param side (int)
 * @return (bool)
 */
static bool on_side(const Pages* p, size_t i, int side) {
    const bool right = i % 2 == (p->of.rtl ? 1 : 0), recto = i % 2 == 0;
    return side == BREAK_LEFT    ? !right
           : side == BREAK_RIGHT ? right
           : side == BREAK_RECTO ? recto
           : side == BREAK_VERSO ? !recto
                                 : true;
}

/**
 * Return where a box goes that follows prev, when a break or another named page is between them.
 * @param f (const Bfc*)
 * @param prev (const LBox*) NULL: none
 * @param c (const LBox*)
 * @param y (f32) where prev ends, in the space of the BFC
 * @return (f32) -INFINITY: no break
 */
f32 ly_page_break(const Bfc* f, const LBox* prev, const LBox* c, f32 y) {
    Pages* p        = f->pages;
    const f32 at    = y - f->frag_y;
    int side        = side_of(c, false);
    const int after = prev ? side_of(prev, true) : 0;
    const Atom name = edge_name(c, false);
    if (!side || (side == BREAK_PAGE && after))
        side = after;
    if (!side && prev && !p->set && edge_name(prev, true) != name)
        side = BREAK_PAGE;
    if (!side || (at <= 0.01f && !prev))
        return -INFINITY;
    size_t i = find(p, at);
    if (!isfinite(p->v.p[i].h))
        return -INFINITY;
    if (at - p->v.p[i].top >= 0.01f || !i)
        i++;
    if (p->set && i < p->v.n)
        return f->frag_y + p->v.p[i].top;
    p->v.n = i;
    if (!on_side(p, i, side)) {
        add(p, name, true);
        i++;
    }
    add(p, name, false);
    return f->frag_y + p->v.p[i].top;
}

/**
 * Return the height of the lines at the start of a box, as far as that is known before its layout.
 * @param L (Layout*)
 * @param c (const LBox*)
 * @return (f32)
 */
static f32 head_height(Layout* L, const LBox* c) {
    f32 h = 0;
    for (int i = 0; c && i < 64; i++) {
        const ComputedStyle* s = c->ls;
        const int inside       = c->b.anonymous ? 0 : c->b.cs->break_inside;
        if ((inside == BREAK_AVOID || inside == BREAK_AVOID_PAGE) && s->height.kind == LEN_PX)
            return h + len_resolve(s->margin[SIDE_TOP], 0) + s->height.v;
        h += len_resolve(s->margin[SIDE_TOP], 0) + s->border_w[SIDE_TOP] +
             len_resolve(s->padding[SIDE_TOP], 0);
        const LBox* k = has_breaks(c) ? end_child(c, false) : NULL;
        if (!k) {
            const f32 line = ly_line_height(L, c->b.cs);
            return h + line * (c->b.has_inline_children ? (f32)CLAMP(s->orphans, 1, 4) : 1);
        }
        c = k;
    }
    return h;
}

/**
 * Return the box in the flow after c when no page may end between the two, or NULL.
 * @param c (const LBox*)
 * @return (const LBox*)
 */
static const LBox* kept_with(const LBox* c) {
    const LBox* n = ly_next(c);
    while (n && (n->b.oof || n->b.is_float))
        n = ly_next(n);
    if (!n)
        return NULL;
    const int a = c->b.anonymous ? 0 : c->b.cs->break_after,
              b = n->b.anonymous ? 0 : n->b.cs->break_before;
    return a == BREAK_AVOID || a == BREAK_AVOID_PAGE || b == BREAK_AVOID || b == BREAK_AVOID_PAGE
               ? n
               : NULL;
}

/**
 * Return the room that has to be left below a box, as no page may end between it and the next.
 * @param L (Layout*)
 * @param c (const LBox*)
 * @return (f32) 0 when a page may end there
 */
f32 ly_keep_below(Layout* L, const LBox* c) {
    f32 h = 0;
    for (int i = 0; i < 8 && (c = kept_with(c)); i++)
        h += head_height(L, c);
    return h;
}

/**
 * Tell whether a box can go on over a cut between pages.
 * @param c (const LBox*)
 * @return (bool)
 */
bool ly_cuts(const LBox* c) {
    const bool as_high = c->ls->height.kind == LEN_AUTO && c->ls->max_h.kind != LEN_PX;
    if (c->orth || c->b.is_replaced || c->is_control || c->ls->contain & 1)
        return false;
    if (!as_high && (ly_is_multicol(c) || (ly_is_scroller(c) && c->b.kind != BOX_VIEWPORT)))
        return false;
    return c->b.kind == BOX_BLOCK || c->b.kind == BOX_TABLE_WRAPPER || c->b.kind == BOX_FLEX ||
           c->b.kind == BOX_GRID || c->b.kind == BOX_VIEWPORT;
}

typedef struct Piece {
    LBox* c;
    f32 y, end, moved_end;
} Piece;

/**
 * Order items by where they begin.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_top(const void* a, const void* b) {
    const Piece *x = a, *y = b;
    return x->y < y->y ? -1 : x->y > y->y;
}

/**
 * Order items by where they end.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_end(const void* a, const void* b) {
    const Piece *x = *(const Piece* const*)a, *y = *(const Piece* const*)b;
    return x->end < y->end ? -1 : x->end > y->end;
}

/**
 * Lay items that begin at the same height out again on their pages.
 * @param L (Layout*)
 * @param f (Bfc*) for its cuts
 * @param v (Piece*)
 * @param n (int)
 * @param y (f32) where they begin now
 * @param again (bool) they have been moved to a new page already
 * @return (void)
 */
static void place_row(Layout* L, Bfc* f, Piece* v, int n, f32 y, bool again) {
    f32 push = 0;
    for (int i = 0; i < n; i++) {
        const LBox* c   = v[i].c;
        const int keep  = c->b.anonymous ? 0 : c->b.cs->break_inside;
        const bool cuts = ly_cuts(c) && keep != BREAK_AVOID && keep != BREAK_AVOID_PAGE;
        if (!cuts && ly_ph(c) <= f->frag_h)
            push = MAX(push, ly_frag_push(f, y, ly_ph(c)));
    }
    y += push;
    for (int i = 0; i < n; i++) {
        LBox* c        = v[i].c;
        const f32 h    = ly_ph(c);
        Space s        = c->key;
        c->y           = y;
        v[i].moved_end = y + h;
        if (!ly_cuts(c) || (!L->has_page_breaks && y + h <= ly_frag_next(f, y) + 0.01f))
            continue;
        s.frag_h = f->frag_h;
        s.frag_y = f->frag_y - y;
        s.pages  = f->pages;
        s.fix_h  = c->ls->height.kind == LEN_AUTO ? INDEF : s.fix_h;
        ly_layout(L, c, &s);
        if (c->lead_push && !ly_frag_top(f, y) && !again) {
            place_row(L, f, v, n, ly_frag_next(f, y), true);
            return;
        }
        v[i].moved_end = y + MAX(h, ly_ph(c));
    }
    for (int i = 0; i < n; i++) {
        LBox* c = v[i].c;
        f32 end = v[i].moved_end;
        for (int k = 0; k < n; k++)
            if (fabsf(v[k].end - v[i].end) < 0.5f)
                end = MAX(end, v[k].moved_end);
        if (is_def(c->key.fix_h) || c->key.frag_h > 0) {
            Space s = c->key;
            if (fabsf(ly_ph(c) - (end - y)) > 0.01f) {
                s.fix_h = end - y;
                ly_layout(L, c, &s);
            }
        }
        v[i].moved_end = MAX(v[i].moved_end, y + ly_ph(c));
    }
}

/**
 * Put the items of a flex or grid container, which are in their places, on pages: what lies across
 * a cut moves or goes on below it, and what is under it follows.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param in (Inner*)
 * @return (void)
 */
void ly_page_items(Layout* L, LBox* b, Inner* in) {
    const Space* sp = in->sp;
    Bfc f = {.frag_h = sp->frag_h, .frag_y = sp->frag_y, .pages = sp->pages, .shortage = INFINITY};
    int n = 0;
    if (!sp->pages || sp->frag_h <= 0 || (b->b.kind != BOX_FLEX && b->b.kind != BOX_GRID))
        return;
    EACH_CHILD (c, b)
        n += !c->b.oof;
    if (!n)
        return;
    Piece* v    = xreallocarray(NULL, (size_t)n, sizeof *v);
    Piece** end = xreallocarray(NULL, (size_t)n, sizeof *end);
    n           = 0;
    EACH_CHILD (c, b)
        if (!c->b.oof)
            v[n++] = (Piece){c, c->y, c->y + ly_ph(c), c->y + ly_ph(c)};
    qsort(v, (size_t)n, sizeof *v, by_top);
    for (int i = 0; i < n; i++)
        end[i] = &v[i];
    qsort(end, (size_t)n, sizeof *end, by_end);
    f32 more = 0;
    for (int i = 0, k = 0, last = 0; i < n;) {
        int to = i + 1;
        while (to < n && v[to].y - v[i].y < 0.5f)
            to++;
        for (; k < n && end[k]->end <= v[i].y + 0.5f && end[k] < &v[i]; k++)
            more = MAX(more, end[k]->moved_end - end[k]->end);
        f32 y            = v[i].y + more;
        const LBox* prev = i ? v[i - 1].c : NULL;
        for (int j = last; j < i; j++)
            prev = side_of(v[j].c, true) ? v[j].c : prev;
        for (int j = i; i && j < to; j++)
            if (side_of(prev, true) || side_of(v[j].c, false))
                y = MAX(y, ly_page_break(&f, prev, v[j].c, v[i].y + more));
        last = i;
        place_row(L, &f, v + i, to - i, y, false);
        i = to;
    }
    for (int i = 0; i < n; i++)
        more = MAX(more, v[i].moved_end - v[i].end);
    if (!is_def(in->h))
        in->content_h += more;
    free(v);
    free(end);
}

/**
 * Free the pages.
 * @param L (Layout*)
 * @return (void)
 */
void ly_pages_free(Layout* L) {
    if (L->pages)
        vec_free(&L->pages->v);
    free(L->pages);
    L->pages = NULL;
}

/**
 * Lay the document out on pages from the next update on, or on one endless one again.
 * @param L (Layout*)
 * @param of (const LayoutPages*)
 * @return (void)
 */
void layout_set_pages(Layout* L, const LayoutPages* of) {
    ly_pages_free(L);
    if (of) {
        L->pages     = xcalloc(1, sizeof *L->pages);
        L->pages->of = *of;
    }
    for (LBox* b = L->root; b; b = ly_walk(b, L->root))
        ly_dirty(L, b);
}

/**
 * Start again with the first page.
 * @param L (Layout*)
 * @param sp (Space*) of the root
 * @return (void)
 */
void ly_pages_begin(Layout* L, Space* sp) {
    if (!L->pages)
        return;
    L->pages->wm  = L->root->wm;
    L->pages->vw  = L->vw;
    L->pages->v.n = 0;
    L->pages->set = false;
    add(L->pages, edge_name(L->root, false), false);
    sp->frag_h = ly_page_room(L->pages);
    sp->pages  = L->pages;
    sp->page_w = ly_page_w(L->pages, 0);
}

/**
 * Return how far along the pages a rectangle of the document begins.
 * @param L (const Layout*)
 * @param r (Rect)
 * @return (f32)
 */
f32 layout_block_start(const Layout* L, Rect r) {
    const u8 wm = L->pages ? L->pages->wm : 0;
    return !wm ? r.y : wm == 1 ? L->pages->vw - r.x - r.w : r.x;
}

/**
 * Return how far along the pages a rectangle of the document ends.
 * @param L (const Layout*)
 * @param r (Rect)
 * @return (f32)
 */
f32 layout_block_end(const Layout* L, Rect r) {
    return layout_block_start(L, r) + (L->pages && L->pages->wm ? r.w : r.h);
}

/**
 * Return where in the document a page lies.
 * @param L (const Layout*)
 * @param i (int)
 * @return (Rect)
 */
Rect layout_page_rect(const Layout* L, int i) {
    const LayoutPage g = layout_page(L, i);
    const u8 wm        = L->pages ? L->pages->wm : 0;
    if (!wm)
        return (Rect){0, g.top, g.w, g.h};
    return (Rect){wm == 1 ? L->pages->vw - g.top - g.h : g.top, 0, g.h, g.w};
}

/**
 * Return the number of pages down to the end of what is on them.
 * @param L (const Layout*)
 * @return (int)
 */
int layout_page_count(const Layout* L) {
    f32 end = 0;
    if (!L->pages || !L->pages->v.n || !L->root)
        return 0;
    for (LBox* b = L->root; b; b = ly_walk(b, L->root)) {
        if (b->b.kind != BOX_VIEWPORT && b->b.kind != BOX_INLINE && !b->cut && b->ph > 0)
            end = MAX(end, layout_block_end(L, (Rect){b->ax, b->ay, b->pw, b->ph}));
    }
    end = MIN(end, layout_block_end(L, L->root->ov));
    return (int)find(L->pages, MAX(end - 0.02f, 0)) + 1;
}

/**
 * Return a page of the document.
 * @param L (const Layout*)
 * @param i (int)
 * @return (LayoutPage)
 */
LayoutPage layout_page(const Layout* L, int i) {
    if (!L->pages || i < 0 || (size_t)i >= L->pages->v.n)
        return (LayoutPage){0};
    const Page* p = &L->pages->v.p[i];
    return (LayoutPage){p->top, p->h, p->w, p->name, p->blank};
}

/**
 * Add the copies of a head or foot that are on a page.
 * @param c (const TableCopies*)
 * @param edge (f32) how far lines of the table stick out of it
 * @param g (const LayoutPage*)
 * @param out (PageCopy*)
 * @param cap (int)
 * @return (int)
 */
static int copies_on(const TableCopies* c, f32 edge, const LayoutPage* g, PageCopy* out, int cap) {
    int n = 0;
    if (!c->n)
        return 0;
    const LBox* b = LB(c->b);
    const Rect r  = {b->ax - edge, b->ay - edge, b->b.w + 2 * edge, b->b.h + 2 * edge};
    for (int j = 0; j < c->n && n < cap; j++)
        if (b->ay + c->down[j] >= g->top - 0.01f && b->ay + c->down[j] < g->top + g->h)
            out[n++] = (PageCopy){r, c->down[j]};
    return n;
}

/**
 * List the heads and feet of tables that are drawn again on a page.
 * @param L (const Layout*)
 * @param i (int)
 * @param out (PageCopy*)
 * @param cap (int)
 * @return (int)
 */
int layout_page_copies(const Layout* L, int i, PageCopy* out, int cap) {
    const LayoutPage g = layout_page(L, i);
    int n              = 0;
    for (size_t k = 0; k < L->tables.n && g.h > 0; k++) {
        const TableParts* t = L->tables.p[k]->b.ext;
        const f32 edge      = L->tables.p[k]->ls->border_collapse ? 1 : 0;
        if (!t)
            continue;
        n += copies_on(&t->heads, edge, &g, out + n, cap - n);
        n += copies_on(&t->feet, edge, &g, out + n, cap - n);
    }
    return n;
}
