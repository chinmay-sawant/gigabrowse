#include "internal.h"

enum { GRAFTS_MAX = 64, LIST_MAX = 4096, STRIDE_MAX = 1 << 20, STEP_MAX = 1 << 10, ROOM_KEPT = 8 };

typedef struct Patch {
    Layout* L;
    VEC(LBox*) run;
    u32 last;
    u32 born;
    size_t noofs, ntables;
    int blocks;
    bool failed;
} Patch;

/**
 * Tell whether a box belongs to an element shown in the top layer.
 * @param b (const LBox*)
 * @return (bool)
 */
bool ly_in_top_layer(const LBox* b) {
    return is_el(b->b.node) && !b->b.anonymous &&
           ((Element*)b->b.node)->state & (EL_ON_TOP | EL_OVERLAY);
}

/**
 * Return the containing block of an out-of-flow box.
 * @param vp (LBox*)
 * @param b (const LBox*)
 * @return (LBox*)
 */
static LBox* positioned_cb(LBox* vp, const LBox* b) {
    LBox* p          = ly_parent(b);
    const bool fixed = b->b.cs->position == POS_FIXED;
    if (ly_in_top_layer(b))
        return vp;
    if (ly_is_foreign(b))
        return p;
    while (p != vp && !(fixed ? ly_is_fixed_cb(p) : ly_is_abs_cb(p)))
        p = ly_in_top_layer(p) ? vp : ly_parent(p);
    return p;
}

/**
 * Set the containing block of a box. When an out-of-flow box has another one than before, a grid
 * has to say which part of it that is, and the old one no longer overflows with the box.
 * @param L (Layout*)
 * @param b (LBox*) not the viewport
 * @return (void)
 */
static void find_cb(Layout* L, LBox* b) {
    const Box* was = b->b.cb;
    LBox* cb       = b->b.oof ? positioned_cb(L->root, b) : ly_container(b);
    b->b.cb        = cb ? &cb->b : &L->root->b;
    if (!b->b.oof || was == b->b.cb)
        return;
    L->recommit |= b->order != 0;
    free(b->area);
    b->area = NULL;
    if (cb->b.kind == BOX_GRID)
        ly_dirty(L, cb);
}

/**
 * The inline content that a text is part of is collected again: what it pointed at is gone.
 * @param b (LBox*)
 * @return (void)
 */
static void blank_text(LBox* b) {
    const LBox* c = b->b.kind == BOX_TEXT ? ly_container(b) : NULL;
    if (c && c->ifc_dirty)
        b->b.text = (Str){"", 0};
}

/**
 * Tell whether a box lets out a float into the formatting context around it.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool lets_floats_out(const LBox* b) {
    return !b->b.oof && (b->b.is_float || (b->leaks_floats && !b->b.establishes_bfc));
}

/**
 * Hand the overflow of the root element, or else that of the body, to the viewport (css-overflow
 * 3.3).
 * @param L (Layout*)
 * @return (void)
 */
static void hand_overflow(Layout* L) {
    Element *root = doc_element(L->doc), *body = doc_body(L->doc);
    LBox *vp = L->root, *rb = root ? LB(root->n.box) : NULL, *bb = body ? LB(body->n.box) : NULL;
    LBox* src = rb;
    vp->ovf_x = vp->ovf_y = OVF_AUTO;
    if (!rb)
        return;
    ly_refresh(rb);
    if (bb)
        ly_refresh(bb);
    const bool contained = rb->b.cs->contain || (bb && bb->b.cs->contain);
    if (rb->b.cs->overflow_x == OVF_VISIBLE && rb->b.cs->overflow_y == OVF_VISIBLE && bb &&
        !contained && body->n.parent == &root->n)
        src = bb;
    const u8 x = src->b.cs->overflow_x, y = src->b.cs->overflow_y;
    vp->ovf_x  = x == OVF_VISIBLE ? OVF_AUTO : x == OVF_CLIP ? OVF_HIDDEN : x;
    vp->ovf_y  = y == OVF_VISIBLE ? OVF_AUTO : y == OVF_CLIP ? OVF_HIDDEN : y;
    src->ovf_x = src->ovf_y = OVF_VISIBLE;
    src->b.establishes_bfc  = ly_establishes_bfc(src);

    rb->leaks_floats = false;
    EACH_CHILD (c, rb)
        rb->leaks_floats |= lets_floats_out(c);
}

/**
 * Go over all boxes: collect the lists and find containing blocks and floats.
 * @param L (Layout*)
 * @return (void)
 */
static void survey_all(Layout* L) {
    LBox* vp    = L->root;
    L->relinked = false;
    L->order.n = L->oofs.n = L->sticky.n = L->tables.n = L->loose.n = L->grafts.n = 0;
    for (LBox* b = vp; b; b = ly_walk(b, vp)) {
        vec_push(&L->order, b);
        b->leaks_floats = b->grafted = false;
        if (b == vp) {
            b->b.cb = &vp->b;
            continue;
        }
        if (b->b.kind == BOX_TABLE)
            vec_push(&L->tables, b);
        if (b->b.pseudo && is_el(b->b.node) && !b->b.node->box)
            vec_push(&L->loose, b->b.node);
        blank_text(b);
        find_cb(L, b);
        if (b->b.oof)
            vec_push(&L->oofs, b);
        if (b->b.oof ? L->sticky.n && (b->b.cs->position == POS_FIXED || ly_in_top_layer(b))
                     : b->b.cs->position == POS_STICKY)
            vec_push(&L->sticky, b);
    }
    L->stride    = (u32)CLAMP(((size_t)1 << 31) / (L->order.n + 1), 1, STRIDE_MAX);
    L->newborn   = 0;
    L->order_old = false;
    for (size_t i = L->order.n; i-- > 0;) {
        LBox* b  = L->order.p[i];
        b->order = (u32)(i + 1) * L->stride;
        if (i && lets_floats_out(b))
            ly_parent(b)->leaks_floats = true;
    }
}

/**
 * Give the new boxes of a run numbers between the box before them and the next one.
 * @param p (Patch*)
 * @param next (u64) the number of that one
 * @param at_end (bool) of a child list: the next to come will rather follow them than precede them
 * @return (void)
 */
static void number_run(Patch* p, u64 next, bool at_end) {
    const u64 n = p->run.n, gap = next > p->last ? next - p->last - 1 : 0;
    if (next <= p->last || gap < n) {
        p->failed = true;
        return;
    }
    if (!n)
        return;
    const u32 step  = (u32)CLAMP(gap / (n + 1) / ROOM_KEPT, 1, STEP_MAX);
    const u32 first = at_end ? p->last + step : (u32)(next - step * n);
    for (size_t i = 0; i < n; i++)
        p->run.p[i]->order = first + step * (u32)i;
    p->last  = first + step * (u32)(n - 1);
    p->run.n = 0;
}

/**
 * Take a box that came since the last survey into the lists.
 * @param p (Patch*)
 * @param b (LBox*)
 * @return (void)
 */
static void welcome(Patch* p, LBox* b) {
    Layout* L = p->L;
    p->born++;
    vec_push(&p->run, b);
    if (b->b.kind == BOX_TABLE)
        vec_push(&L->tables, b);
    if (b->b.oof)
        vec_push(&L->oofs, b);
    if ((b->b.pseudo && is_el(b->b.node) && !b->b.node->box) || b->b.cs->position == POS_STICKY ||
        (b->b.oof && L->sticky.n))
        p->failed = true;
}

/**
 * Return the number of the last box in the subtree of b.
 * @param b (const LBox*)
 * @return (u32)
 */
static u32 last_number(const LBox* b) {
    while (b->b.last)
        b = LB(b->b.last);
    return b->order;
}

/**
 * Go over the children of a box, and into those that are new, inline or have got other children.
 * @param p (Patch*)
 * @param b (LBox*)
 * @return (void)
 */
static void survey_kids(Patch* p, LBox* b) {
    const bool block = !b->order && (ly_is_abs_cb(b) || ly_is_fixed_cb(b));
    bool leaks       = false;
    b->grafted       = false;
    p->blocks += block;
    for (LBox* c = LB(b->b.first); c && !p->failed; c = ly_next(c)) {
        const bool born = !c->order, in = born || c->grafted || c->b.kind == BOX_INLINE;
        find_cb(p->L, c);
        blank_text(c);
        if (born)
            welcome(p, c);
        else {
            p->failed |= p->blocks > 0;
            number_run(p, c->order, false);
            p->last = c->order;
        }
        if (in)
            survey_kids(p, c);
        else if (c->b.last)
            p->last = last_number(c);
        leaks |= lets_floats_out(c);
    }
    b->leaks_floats = leaks;
    p->blocks -= block;
}

/**
 * Tell the boxes around b whether floats reach out of it now.
 * @param b (const LBox*)
 * @param was (bool) they did
 * @return (void)
 */
static void tell_floats(const LBox* b, bool was) {
    for (LBox* up; (up = ly_parent(b)) && was != lets_floats_out(b); b = up) {
        bool leaks = !was;
        for (const LBox* c = LB(up->b.first); c && !leaks; c = ly_next(c))
            leaks = lets_floats_out(c);
        was              = lets_floats_out(up);
        up->leaks_floats = leaks;
    }
}

/**
 * Bring a box with other children than before up to date.
 * @param p (Patch*)
 * @param b (LBox*)
 * @return (void)
 */
static void survey_graft(Patch* p, LBox* b) {
    const bool was = lets_floats_out(b);
    LBox* next     = ly_walk_skip(b, p->L->root);
    p->last        = b->order;
    survey_kids(p, b);
    while (next && !next->order)
        next = ly_walk(next, p->L->root);
    if (!p->failed)
        number_run(p, next ? next->order : (u64)1 << 32, true);
    tell_floats(b, was);
}

/**
 * Compare two boxes by their place in the tree, for qsort().
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
int ly_by_order(const void* a, const void* b) {
    const LBox *x = *(LBox* const*)a, *y = *(LBox* const*)b;
    return x->order < y->order ? -1 : x->order > y->order;
}

/**
 * Compare two boxes for qsort(), those deeper in the tree first.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int deepest_first(const void* a, const void* b) {
    const LBox *x = *(LBox* const*)a, *y = *(LBox* const*)b;
    return y->depth - x->depth;
}

/**
 * Bring what ly_survey() keeps up to date for the changed child lists only.
 * @param L (Layout*)
 * @return (bool) false: that is not enough
 */
static bool survey_grafts(Layout* L) {
    Patch p = {.L = L, .noofs = L->oofs.n, .ntables = L->tables.n};
    if (L->grafts.n > 1)
        qsort(L->grafts.p, L->grafts.n, sizeof *L->grafts.p, deepest_first);
    for (size_t i = 0; i < L->grafts.n && !p.failed; i++)
        if (L->grafts.p[i]->grafted)
            survey_graft(&p, L->grafts.p[i]);
    vec_free(&p.run);
    if (p.failed || p.born != L->newborn)
        return false;
    if (L->oofs.n > p.noofs)
        qsort(L->oofs.p, L->oofs.n, sizeof *L->oofs.p, ly_by_order);
    if (L->tables.n > p.ntables)
        qsort(L->tables.p, L->tables.n, sizeof *L->tables.p, ly_by_order);
    L->grafts.n  = 0;
    L->newborn   = 0;
    L->order_old = true;
    return true;
}

/**
 * Bring the lists of boxes, containing blocks, floats and the overflow of the viewport up to date
 * after boxes came, went or moved.
 * @param L (Layout*)
 * @return (void)
 */
void ly_survey(Layout* L) {
    if (!L->relinked && !L->grafts.n && !L->newborn)
        return;
    if (L->relinked || !survey_grafts(L))
        survey_all(L);
    hand_overflow(L);
}

/**
 * Note that the child list of a box has changed. The boxes of inline content count to the box
 * around it. New boxes are found through the box they were put into.
 * @param L (Layout*)
 * @param b (LBox*) may be NULL
 * @return (void)
 */
void ly_regraft(Layout* L, LBox* b) {
    while (b && b->b.kind == BOX_INLINE)
        b = ly_parent(b);
    if (!b || !b->order || b->grafted || L->relinked)
        return;
    if (L->grafts.n == GRAFTS_MAX) {
        L->relinked = true;
        return;
    }
    b->grafted = true;
    vec_push(&L->grafts, b);
}

/**
 * Take a box off a list.
 * @param list (LBox**)
 * @param n (size_t*) length of the list
 * @param b (const LBox*)
 * @return (void)
 */
static void take_off(LBox** list, size_t* n, const LBox* b) {
    for (size_t i = *n; i-- > 0;)
        if (list[i] == b) {
            memmove(list + i, list + i + 1, (--*n - i) * sizeof *list);
            return;
        }
}

/**
 * Take a box that is about to be freed off all lists, unless they are to be made anew.
 * @param L (Layout*)
 * @param b (const LBox*)
 * @return (void)
 */
void ly_unlist(Layout* L, const LBox* b) {
    L->relinked |= b->order && b->b.cs->position == POS_STICKY && L->sticky.n;
    L->relinked |= MAX(L->oofs.n, MAX(L->tables.n, L->sticky.n)) > LIST_MAX;
    if (L->relinked)
        return;
    if (!b->order)
        L->newborn--;
    if (b->grafted)
        take_off(L->grafts.p, &L->grafts.n, b);
    if (!b->order)
        return;
    if (b->b.oof)
        take_off(L->oofs.p, &L->oofs.n, b);
    if (b->b.kind == BOX_TABLE)
        take_off(L->tables.p, &L->tables.n, b);
    if (L->sticky.n && b->b.oof)
        take_off(L->sticky.p, &L->sticky.n, b);
}

/**
 * Bring the list of all boxes up to date with the tree.
 * @param L (Layout*)
 * @return (void)
 */
void ly_order(Layout* L) {
    if (!L->order_old || !L->root)
        return;
    L->order.n = 0;
    for (LBox* b = L->root; b; b = ly_walk(b, L->root))
        vec_push(&L->order, b);
    L->order_old = false;
}
