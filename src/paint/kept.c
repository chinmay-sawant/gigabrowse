#include "internal.h"

enum {
    MARGIN     = 64,
    STEADY     = 256,
    KEPT       = 24,
    MIN_BLUR   = 4,
    MIN_AREA   = 1 << 15,
    MAX_AREA   = 8 << 20,
    KEPT_BYTES = 96 << 20
};

#define KEPT_MS 1000.0

typedef struct Kept {
    u64 key;
    Surface* s;
    f64 used;
} Kept;

static Kept g_kept[KEPT];

/**
 * Free a picture and its slot.
 * @param k (Kept*)
 * @return (void)
 */
static void forget(Kept* k) {
    surface_free(k->s);
    *k = (Kept){0};
}

/**
 * Return when pictures are to be looked through again.
 * @return (f64) or INFINITY
 */
f64 paint_kept_wake(void) {
    f64 first = INFINITY;
    for (int i = 0; i < KEPT; i++)
        if (g_kept[i].key)
            first = MIN(first, g_kept[i].used + KEPT_MS);
    return first;
}

/**
 * Free the pictures that have not been used for a while.
 * @param now (f64) INFINITY: free all
 * @return (bool) there were some
 */
bool paint_kept_trim(f64 now) {
    bool any = false;
    for (int i = 0; i < KEPT; i++)
        if (g_kept[i].key && now >= g_kept[i].used + KEPT_MS) {
            any |= g_kept[i].s != NULL;
            forget(&g_kept[i]);
        }
    return any;
}

/**
 * Find the slot with a name, or take the one that has not been used for longest.
 * @param key (u64)
 * @param known (bool*) it was there
 * @return (Kept*)
 */
static Kept* slot_of(u64 key, bool* known) {
    Kept* old = &g_kept[0];
    for (int i = 0; i < KEPT; i++) {
        if (g_kept[i].key == key) {
            *known = true;
            return &g_kept[i];
        }
        if (g_kept[i].used < old->used)
            old = &g_kept[i];
    }
    *known = false;
    forget(old);
    old->key = key;
    return old;
}

/**
 * Make room for a picture, at the cost of those that have not been used for longest.
 * @param want (size_t) bytes
 * @return (void)
 */
static void make_room(size_t want) {
    for (;;) {
        size_t sum = want;
        Kept* old  = NULL;
        for (int i = 0; i < KEPT; i++) {
            Kept* k = &g_kept[i];
            if (!k->s)
                continue;
            sum += (size_t)k->s->w * (size_t)k->s->h * 4;
            if (!old || k->used < old->used)
                old = k;
        }
        if (sum <= KEPT_BYTES || !old)
            return;
        forget(old);
    }
}

/**
 * Tell whether a layer has a blur that is worth a picture, and nothing that looks at what is behind
 * it or is still to be cut or masked in between.
 * @param p (const Painter*)
 * @param l (const Layer*)
 * @return (bool)
 */
static bool worth(const Painter* p, const Layer* l) {
    const ComputedStyle* s = l->q->b->cs;
    const f32 k            = MAX(hypotf(p->base.a, p->base.b), hypotf(p->base.c, p->base.d)) *
                  MAX(hypotf(p->m.a, p->m.b), hypotf(p->m.c, p->m.d));
    bool blur = false;
    for (int i = 0; i < s->nfilter; i++) {
        const Filter* f = &s->filter[i];
        blur |= f->kind == FILTER_BLUR && MAX(f->v[0], f->v[1]) * k >= MIN_BLUR;
        blur |= f->kind == FILTER_DROP_SHADOW && f->v[2] * k >= MIN_BLUR;
        if (f->kind == FILTER_URL)
            return false;
    }
    return blur && canvas_draws(p->c) && !p->routed && !p->text_only && !(p->o && p->o->darken) &&
           !(p->o && p->o->paged) && !l->backdrop_inside && !s->nbackdrop && !s->nmask &&
           s->clip_path.kind != CLIP_URL && l->q->b != p->t->html;
}

/**
 * Draw a layer with its filters on a canvas of its own, and free that.
 * @param p (const Painter*)
 * @param l (const Layer*)
 * @param c (Canvas*)
 * @param at (Rect) device px that it shows
 * @return (Rect) device px that were drawn into before the filters came, of those at and as far
 * around it as they reach
 */
static Rect draw(const Painter* p, const Layer* l, Canvas* c, Rect at) {
    const ComputedStyle* s = l->q->b->cs;
    Painter in             = *p;
    in.c                   = c;
    in.base                = mat_mul(pt_translate(-at.x, -at.y), p->base);
    in.ink                 = NULL;
    memset(&in.glyphs, 0, sizeof in.glyphs);
    memset(&in.clusters, 0, sizeof in.clusters);
    pt_set_space(&in, p->m);
    canvas_push_layer(c, pt_grow(in.cull, 4096), 1, BLEND_SRC_OVER, s->filter, s->nfilter);
    pt_set_space(&in, p->m);
    pt_layer_content(&in, l, p->m);
    Rect r = canvas_layer_drawn(c);
    canvas_pop_layer(c);
    canvas_free(c);
    vec_free(&in.glyphs);
    vec_free(&in.clusters);
    free(in.ink);
    r.x += at.x;
    r.y += at.y;
    return r;
}

/**
 * Tell whether something of an area is to be seen.
 * @param p (const Painter*)
 * @param r (Rect) device px
 * @return (bool)
 */
static bool in_view(const Painter* p, Rect r) {
    return pt_meets(mat_rect(canvas_transform(p->c), canvas_clip_bounds(p->c)), r);
}

/**
 * Find the name of a layer with its filters, and what they make visible.
 * @param p (const Painter*)
 * @param l (const Layer*)
 * @param at (Rect*) device px
 * @return (u64) 0: it is too small or too large, or out of sight
 */
static u64 name_of(const Painter* p, const Layer* l, Rect* at) {
    static CanvasSum sum;
    const ComputedStyle* s = l->q->b->cs;
    int x, y, ox, oy;
    canvas_filter_reach(p->c, s->filter, s->nfilter, &x, &y);
    const Rect r = mat_rect(mat_mul(p->base, p->m), pt_ink_bare(p, l, l->q->b, 0));
    const f32 w = ceilf(r.w + 2 * MARGIN), h = ceilf(r.h + 2 * MARGIN);
    const Rect look = {floorf(r.x - MARGIN), floorf(r.y - MARGIN), w, h};
    if (rect_empty(r) || !(w * h <= MAX_AREA) || !in_view(p, pt_grow(look, (f32)MAX(x, y))))
        return 0;
    canvas_anchored(p->c, &ox, &oy);
    const Rect in = draw(
        p, l, canvas_new_sum_at(&sum, (int)w, (int)h, ox + (int)look.x, oy + (int)look.y), look);
    if (rect_empty(in) || in.x < look.x || in.y < look.y || in.x + in.w > look.x + w ||
        in.y + in.h > look.y + h)
        return 0;
    const f32 x0 = floorf((in.x - (f32)x) / STEADY) * STEADY, y0 = in.y - (f32)y;
    *at = (Rect){x0, y0, in.x + in.w + (f32)x - x0, in.h + 2 * (f32)y};
    return at->w * at->h >= MIN_AREA && at->w * at->h <= MAX_AREA ? canvas_sum_key(&sum) : 0;
}

/**
 * Find or make the picture of a layer with its filters, when it is drawn for the second time.
 * @param p (const Painter*) in the space of the layer
 * @param l (const Layer*)
 * @param at (Rect*) the device px that it shows
 * @return (const Surface*) lent until the next call; NULL: paint it
 */
const Surface* pt_kept(const Painter* p, const Layer* l, Rect* at) {
    const u64 key = worth(p, l) ? name_of(p, l, at) : 0;
    bool known;
    int ox, oy;
    if (!key)
        return NULL;
    Kept* k = slot_of(key, &known);
    k->used = now_ms();
    if (!known || k->s)
        return k->s;
    make_room((size_t)at->w * (size_t)at->h * 4);
    Surface* s = surface_new((int)at->w, (int)at->h);
    if (!s)
        return NULL;
    Canvas* c = canvas_new(s);
    canvas_anchored(p->c, &ox, &oy);
    canvas_anchor(c, ox + (int)at->x, oy + (int)at->y);
    draw(p, l, c, *at);
    surface_freeze(s);
    k       = slot_of(key, &known);
    k->used = now_ms();
    k->s    = s;
    return s;
}
