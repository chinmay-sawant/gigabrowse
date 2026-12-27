#include "internal.h"

enum { SETTLE_SIZES = 6 };

typedef struct Outcome {
    f32 w, h, base1, base2, content_h, plain_max;
    Strut top, bottom, head;
    bool collapses, lead_push, uncut;
    f32 in_deep;
} Outcome;

/**
 * Return what the box around b can have read off its latest layout.
 * @param b (const LBox*)
 * @return (Outcome)
 */
static Outcome outcome(const LBox* b) {
    const LBox* p    = ly_parent(b);
    const bool shows = b->b.kind == BOX_BLOCK && p && p->b.kind == BOX_BLOCK && !ly_is_scroller(b);
    return (Outcome){.w         = b->w,
                     .h         = b->h,
                     .base1     = b->base1 - b->shifted,
                     .base2     = b->base2 - b->shifted,
                     .content_h = b->content_h,
                     .plain_max = b->plain_max,
                     .top       = b->top,
                     .bottom    = b->bottom,
                     .head      = b->head,
                     .collapses = b->collapses,
                     .lead_push = b->lead_push,
                     .uncut     = shows && b->uncut,
                     .in_deep   = shows ? b->in_deep : 0};
}

/**
 * Tell whether two numbers are the same, NAN and NAN included.
 * @param a (f32)
 * @param b (f32)
 * @return (bool)
 */
static bool same(f32 a, f32 b) { return a == b || (isnan(a) && isnan(b)); }

/**
 * Tell whether two sets of adjoining margins are the same.
 * @param a (Strut)
 * @param b (Strut)
 * @return (bool)
 */
static bool same_strut(Strut a, Strut b) { return a.pos == b.pos && a.neg == b.neg; }

/**
 * Tell whether two outcomes are the same.
 * @param a (const Outcome*)
 * @param b (const Outcome*)
 * @return (bool)
 */
static bool same_outcome(const Outcome* a, const Outcome* b) {
    return a->w == b->w && a->h == b->h && same(a->base1, b->base1) && same(a->base2, b->base2) &&
           a->content_h == b->content_h && same(a->plain_max, b->plain_max) &&
           same_strut(a->top, b->top) && same_strut(a->bottom, b->bottom) &&
           a->collapses == b->collapses && (!a->collapses || same_strut(a->head, b->head)) &&
           a->lead_push == b->lead_push && a->uncut == b->uncut && a->in_deep == b->in_deep;
}

/**
 * Tell whether a cell is measured with its height in mind, which its constraints do not say.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool cell_of_known_height(const LBox* b) {
    if (b->b.kind != BOX_TABLE_CELL)
        return false;
    const LBox* t = b;
    while (t && t->b.kind != BOX_TABLE)
        t = ly_parent(t);
    return !t || b->cell_cut || is_def(b->cell_h) || is_def(t->def_h) || is_def(t->key.fix_h);
}

/**
 * Tell whether b is part of the formatting context around it.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool in_flow(const LBox* b) { return b->b.kind == BOX_BLOCK && !b->b.establishes_bfc; }

/**
 * Tell whether all that is known outside of b about its inside is in its caches.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool self_contained(const LBox* b) {
    switch (b->b.kind) {
    case BOX_BLOCK:
        if (in_flow(b) && (b->leaks_floats || b->floats || b->nmeasured))
            return false;
        break;
    case BOX_FLEX:
    case BOX_GRID:
    case BOX_TABLE:
    case BOX_TABLE_CELL:
    case BOX_TABLE_CAPTION:
        break;
    default:
        return false;
    }
    return b->valid && !b->stale && !b->float_dep && !b->cut && !b->orth && !b->sub &&
           !b->b.is_replaced && b->nmeasured <= SETTLE_SIZES && b->mm_nold < ARRAY_LEN(b->mm_old) &&
           !cell_of_known_height(b);
}

/**
 * Compute all sizes of b that are known outside again; false as soon as one comes out otherwise.
 * What was computed until then stays in the caches.
 * @param L (Layout*)
 * @param b (LBox*)
 * @return (bool)
 */
static bool same_sizes(Layout* L, LBox* b) {
    Measured was[SETTLE_SIZES];

    struct {
        MinMax mm;
        f32 h;
    } widths[ARRAY_LEN(b->mm_old) + 1];

    Bfc none         = {.shortage = INFINITY};
    Space key        = b->key;
    key.bfc          = in_flow(b) ? &none : NULL;
    const Outcome o  = outcome(b);
    const f32 shift  = b->shifted;
    const Edges m    = b->m;
    const int nsizes = b->nmeasured;
    int nwidths      = 0;
    if (nsizes)
        memcpy(was, b->measured, (size_t)nsizes * sizeof *was);
    if (b->mm_valid) {
        for (int i = b->mm_nold; i-- > 0; nwidths++) {
            widths[nwidths].mm = b->mm_old[i].mm;
            widths[nwidths].h  = b->mm_old[i].h;
        }
        widths[nwidths].mm  = b->mm;
        widths[nwidths++].h = b->mm_h;
    }
    ly_drop_caches(b);
    for (int i = 0; i < nwidths; i++) {
        const MinMax now = ly_minmax(L, b, widths[i].h);
        if (now.min != widths[i].mm.min || now.max != widths[i].mm.max)
            return false;
    }
    for (int i = 0; i < nsizes; i++) {
        L->measuring++;
        ly_layout(L, b, &was[i].key);
        L->measuring--;
        if (b->w != was[i].w || b->h != was[i].h || !same(b->base1, was[i].base1) ||
            !same(b->base2, was[i].base2))
            return false;
    }
    ly_layout(L, b, &key);
    ly_bfc_free(&none);
    const Outcome now = outcome(b);
    b->m              = m;
    if (!same_outcome(&o, &now))
        return false;
    if (shift != b->shifted)
        ly_cell_shift(b, shift);
    return true;
}

/**
 * Forget the sizes of b that the box around it has not asked for in its latest layout.
 * @param b (LBox*)
 * @return (void)
 */
static void drop_unasked(LBox* b) {
    const LBox* p = ly_parent(b);
    while (p && !p->laid_gen)
        p = ly_parent(p);
    if (!p || p->mm_asks || b->nmeasured == NMEASURED)
        return;
    int n = 0;
    for (int i = 0; i < b->nmeasured; i++)
        if (b->measured[i].asked >= p->laid_gen)
            b->measured[n++] = b->measured[i];
    if (n < b->nmeasured)
        b->nmeasured = b->next_measured = (u8)n;
}

/**
 * Lay out what changed below b as far as that changes no sizes, and forget the cached sizes of the
 * boxes that it does reach. True when nothing outside of b has to be laid out for it.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param sizes (bool) more than one size is known of the flow around b, which b may be part of
 * @return (bool)
 */
static bool settle(Layout* L, LBox* b, bool sizes) {
    bool inside = b->b.needs_layout;
    if (!in_flow(b) && b->b.kind != BOX_INLINE) {
        if (!sizes)
            drop_unasked(b);
        sizes = b->nmeasured > 0;
    }
    if (b->b.child_needs_layout)
        EACH_CHILD (c, b)
            if (!c->b.oof && (c->b.needs_layout || c->b.child_needs_layout))
                inside |= !settle(L, c, sizes);
    if (!inside)
        return true;
    if (!b->own_dirty && self_contained(b) && !(sizes && in_flow(b)))
        return same_sizes(L, b);
    ly_drop_caches(b);
    return false;
}

/**
 * Keep the changes below root in the boxes they happened in.
 * @param L (Layout*)
 * @param root (LBox*)
 * @return (void)
 */
void ly_settle(Layout* L, LBox* root) { settle(L, root, false); }
