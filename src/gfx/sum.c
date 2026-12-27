#include "internal.h"

enum { TILE = SUM_TILE, MAX_RECTS = 8, BOUNDS = 8192, MAX_LIGHT = 1024 };

static const u64 MIX = 0x9E3779B97F4A7C15ull;

/**
 * Return how far into a tile a target begins whose origin is at o.
 * @param o (int) px
 * @return (int)
 */
static inline int grid(int o) { return o & (TILE - 1); }

/**
 * Mix one word into a checksum; the order of the words counts.
 * @param h (u64)
 * @param w (u64)
 * @return (u64)
 */
static inline u64 mix(u64 h, u64 w) {
    h = (h ^ w) * MIX;
    return h ^ h >> 29;
}

/**
 * The same for other files.
 * @param h (u64)
 * @param w (u64)
 * @return (u64)
 */
u64 sum_mix(u64 h, u64 w) { return mix(h, w); }

/**
 * Mix n bytes into a checksum.
 * @param h (u64)
 * @param data (const void*)
 * @param n (size_t)
 * @return (u64)
 */
u64 sum_bytes(u64 h, const void* data, size_t n) {
    const u8* p = data;
    u64 w[4], lane[4] = {h, h ^ 1, h ^ 2, h ^ 3};
    if (n >= sizeof w) {
        for (; n >= sizeof w; n -= sizeof w, p += sizeof w) {
            memcpy(w, p, sizeof w);
            for (int i = 0; i < 4; i++)
                lane[i] = mix(lane[i], w[i]);
        }
        for (int i = 1; i < 4; i++)
            h = mix(h, lane[i]);
        h = mix(h, lane[0]);
    }
    for (; n; n -= MIN(n, 8), p += 8) {
        w[0] = n;
        memcpy(w, p, MIN(n, 8));
        h = mix(h, w[0]);
    }
    return h;
}

/**
 * Mix a matrix to device space into a checksum, as it is in what scrolls through the target. The
 * place counts to 1/1024 px: rounding differs with how far that is.
 * @param h (u64)
 * @param s (const CanvasSum*)
 * @param m (Mat)
 * @return (u64)
 */
u64 sum_mat(u64 h, const CanvasSum* s, Mat m) {
    const f64 at[] = {nearbyint((f64)m.e * 1024) + s->ox * 1024.0,
                      nearbyint((f64)m.f * 1024) + s->oy * 1024.0};
    return sum_bytes(sum_bytes(h, &m, 4 * sizeof m.a), at, sizeof at);
}

/**
 * Mix the pixels of a surface into a checksum; those of a frozen one are read only once.
 * @param h (u64)
 * @param s (const Surface*)
 * @return (u64)
 */
u64 sum_surface(u64 h, const Surface* s) {
    u64 own = s->frozen ? s->sum : 0;
    if (!own) {
        own = mix((u64)s->w << 32 | (u32)s->h, MIX);
        for (int y = 0; y < s->h; y++)
            own = sum_bytes(own, s->px + (size_t)y * (size_t)s->stride, (size_t)s->w * 4);
        own |= 1;
        if (s->frozen)
            ((Surface*)s)->sum = own;
    }
    return mix(h, own);
}

/**
 * Mix an outline into a checksum.
 * @param h (u64)
 * @param p (const Path*) or NULL
 * @return (u64)
 */
u64 sum_path(u64 h, const Path* p) {
    if (!p)
        return mix(h, 1);
    h = sum_bytes(h, p->verbs.p, p->verbs.n);
    return sum_bytes(h, p->pts.p, p->pts.n * sizeof *p->pts.p);
}

/**
 * Mix a paint into a checksum.
 * @param h (u64)
 * @param p (const Paint*)
 * @return (u64)
 */
u64 sum_paint(u64 h, const Paint* p) {
    h = mix(h, (u64)p->kind);
    if (p->kind == PAINT_COLOR)
        return sum_bytes(h, &p->color, sizeof p->color);
    h = sum_bytes(h, &p->xf, sizeof p->xf);
    if (p->kind == PAINT_IMAGE)
        return p->image ? sum_surface(mix(h, p->tile_x | p->tile_y << 1 | p->smooth << 2), p->image)
                        : h;
    const f32 at[] = {p->p0.x, p->p0.y, p->p1.x, p->p1.y, p->r0, p->r1};
    h              = sum_bytes(mix(h, p->repeat), at, sizeof at);
    return p->stops ? sum_bytes(h, p->stops, (size_t)MAX(p->nstops, 0) * sizeof *p->stops) : h;
}

/**
 * Let a clear surface stand for one that a paint fills, when nothing but notes is taken of it.
 * @param s (Surface*)
 * @param c (const Canvas*) what it is for
 * @param r (Rect) all of the surface, in the space of the paint
 * @param p (const Paint*)
 * @return (bool) false: c draws
 */
bool surface_stands_in(Surface* s, const Canvas* c, Rect r, const Paint* p) {
    if (!c->sum)
        return false;
    const Tone tone = canvas_tone(c);
    const u64 h     = sum_bytes(mix((u64)s->w << 32 | (u32)s->h, SUM_RECT), &r, sizeof r);
    surface_freeze(s);
    s->sum = sum_paint(sum_bytes(h, &tone, sizeof tone), p) | 1;
    return true;
}

/**
 * Mix a filter chain into a checksum, without the references gfx does not follow.
 * @param h (u64)
 * @param f (const Filter*)
 * @param n (int)
 * @return (u64)
 */
u64 sum_filters(u64 h, const Filter* f, int n) {
    for (int i = 0; i < n; i++) {
        h = sum_bytes(mix(h, (u64)f[i].kind), f[i].v, sizeof f[i].v);
        h = sum_bytes(h, &f[i].color, sizeof f[i].color);
    }
    return h;
}

/**
 * Tell whether one axis of a tiled image is drawn the same way in every part of it: by whole
 * pixels, see fit_axis().
 * @param scale (f64)
 * @param at (f64)
 * @param size (int)
 * @return (bool)
 */
static bool tiles_evenly(f64 scale, f64 at, int size) {
    const f64 len = scale * size;
    return len >= 1 && len <= 8192 && fabs(len - nearbyint(len)) < 1e-3 &&
           fabs(at - nearbyint(at)) < 1e-9;
}

/**
 * Return SUM_WHOLE when what a paint gives for a pixel depends on the area that is painted, and
 * SUM_LIGHT when it may give light ones.
 * @param c (const Canvas*)
 * @param p (const Paint*)
 * @param tone (Tone) the one it is drawn in
 * @return (int)
 */
int sum_how(const Canvas* c, const Paint* p, Tone tone) {
    if (p->kind == PAINT_COLOR)
        return tone_light(tone, p->color) ? SUM_LIGHT : 0;
    if (p->kind != PAINT_IMAGE) {
        bool light = false;
        for (int i = 0; p->stops && i < p->nstops && !light; i++)
            light = tone_light(tone, p->stops[i].c);
        return light ? SUM_LIGHT : 0;
    }
    if (!p->image)
        return 0;
    const Mat m = mat_mul(cv_state(c)->ctm, p->xf);
    const bool whole =
        !p->image->frozen || ((p->tile_x || p->tile_y) &&
                              !(m.b == 0 && m.c == 0 && tiles_evenly(m.a, m.e, p->image->w) &&
                                tiles_evenly(m.d, m.f, p->image->h)));
    return SUM_LIGHT | (whole ? SUM_WHOLE : 0);
}

/**
 * Note an area as one that is painted whole or not at all.
 * @param s (CanvasSum*)
 * @param r (IRect)
 * @return (void)
 */
static void add_whole(CanvasSum* s, IRect r) {
    r = ir_and(r, (IRect){0, 0, s->w, s->h});
    if (ir_empty(r))
        return;
    const Rect q = {(f32)r.x0, (f32)r.y0, (f32)(r.x1 - r.x0), (f32)(r.y1 - r.y0)};
    if (s->whole.n) {
        const Rect both = rect_union(vec_last(&s->whole), q);
        if (!memcmp(&both, &q, sizeof q) || !memcmp(&both, &vec_last(&s->whole), sizeof q)) {
            vec_last(&s->whole) = both;
            return;
        }
    }
    if (s->whole.n < 256)
        vec_push(&s->whole, q);
    else
        vec_last(&s->whole) = rect_union(vec_last(&s->whole), q);
}

/**
 * Tell whether a blend mode leaves dark what is dark when it draws something dark, or that is of
 * no account, as when it lets shine through what is below the current layer.
 * @param c (const Canvas*)
 * @param b (Blend)
 * @return (bool)
 */
static bool stays_dark(const Canvas* c, Blend b) {
    return b == BLEND_SRC_OVER || b == BLEND_DST_OVER || b == BLEND_SRC_ATOP ||
           b == BLEND_MULTIPLY || b == BLEND_DARKEN || (b <= BLEND_XOR && c->layers.n > 1);
}

/**
 * Note that something was drawn in an area with the present state, on a canvas that sums or
 * records: there may be light pixels from now on.
 * @param c (Canvas*)
 * @param r (IRect)
 * @param how (int) SUM_LIGHT
 * @return (void)
 */
void light_note(Canvas* c, IRect r, int how) {
    const State* st = cv_state(c);
    if (!(how & SUM_LIGHT) && !st->unsure && stays_dark(c, st->blend))
        return;
    if (c->light.n < MAX_LIGHT)
        vec_push(&c->light, r);
    else
        vec_last(&c->light) = ir_or(vec_last(&c->light), r);
}

/**
 * Tell whether a layer, already taken off the stack, may bring light pixels to where it was dark.
 * @param c (const Canvas*)
 * @param l (const Layer*)
 * @return (bool)
 */
bool light_layer(const Canvas* c, const Layer* l) {
    bool light = !stays_dark(c, l->blend);
    for (int i = 0; i < l->nfilters; i++)
        light |= l->filters[i].kind == FILTER_MATRIX || c->light.n > l->light ||
                 c->light.n == MAX_LIGHT ||
                 (l->filters[i].kind == FILTER_DROP_SHADOW &&
                  tone_light(TONE_KEEP, l->filters[i].color));
    return light;
}

/**
 * Tell whether the pixels of an area may be light for the most part, as canvas_tone_ink sees it;
 * false when they are known not to be.
 * @param c (const Canvas*)
 * @param at (IRect)
 * @return (bool)
 */
bool light_maybe(const Canvas* c, IRect at) {
    const IRect target = c->layers.p[0].area;
    u32 light          = 0;
    int dark           = 0;
    for (size_t i = 0; i < c->light.n; i++) {
        const IRect r = c->light.p[i];
        if (ir_empty(ir_and(r, at)))
            continue;
        for (int k = 0; k < TONE_LOOKS; k++) {
            i32 px[2];
            tone_look(at, k, px);
            if (px[0] >= r.x0 && px[0] < r.x1 && px[1] >= r.y0 && px[1] < r.y1)
                light |= 1u << k;
        }
    }
    for (int k = 0; k < TONE_LOOKS && light; k++) {
        i32 px[2];
        tone_look(at, k, px);
        dark += !(light >> k & 1) && px[0] >= target.x0 && px[1] >= target.y0 &&
                px[0] < target.x1 && px[1] < target.y1;
    }
    return __builtin_popcount(light) > dark;
}

/**
 * Note that the pixels of an area decide about the tone of what is drawn until canvas_restore():
 * both are painted together.
 * @param c (Canvas*)
 * @param at (IRect)
 * @return (void)
 */
void sum_tone(Canvas* c, IRect at) {
    State* s       = cv_state(c);
    const Layer* l = cv_layer(c);
    s->unsure      = true;
    s->sure        = (IRect){0};
    s->home        = ir_or(s->home, at);
    if (l->fold) {
        Layer* into = &c->layers.p[l->fold];
        into->seen  = ir_or(into->seen, at);
    }
    add_whole(c->sum, at);
}

/**
 * Note a drawing of checksum what that touches area, as far as the clip lets it. Inside a layer
 * that will be blurred it counts for all of the layer.
 * @param c (Canvas*)
 * @param area (IRect)
 * @param what (u64)
 * @param how (int) SUM_WHOLE, SUM_LIGHT
 * @return (void)
 */
void sum_draw(Canvas* c, IRect area, u64 what, int how) {
    const State* st = cv_state(c);
    CanvasSum* s    = c->sum;
    const IRect r   = ir_and(area, st->clip);

    const IRect all  = cv_layer(c)->reach;
    const i32 clip[] = {st->clip.x0 <= all.x0 ? INT32_MIN : st->clip.x0 + s->ox,
                        st->clip.y0 <= all.y0 ? INT32_MIN : st->clip.y0 + s->oy,
                        st->clip.x1 >= all.x1 ? INT32_MAX : st->clip.x1 + s->ox,
                        st->clip.y1 >= all.y1 ? INT32_MAX : st->clip.y1 + s->oy};
    if (ir_empty(r))
        return;
    what = sum_mat(what, s, st->ctm);
    what = sum_bytes(what, clip, sizeof clip);
    what = mix(what, st->clip_sum);
    what = sum_bytes(what, &st->alpha, sizeof st->alpha);
    what = mix(what, (u64)c->layers.n << 32 | (u64)st->tone << 16 | (u64)st->unsure << 15 |
                         (u64)st->blend << 1 | st->plain_text);
    light_note(c, r, how);
    Layer *l = cv_layer(c), *into = &c->layers.p[l->fold];
    l->dirty = ir_or(l->dirty, r);
    if (l->fold) {
        into->dirty = ir_or(into->dirty, r);
        into->sum   = mix(into->sum, what);
        return;
    }
    const IRect in = ir_and(r, st->sure);
    if (memcmp(&in, &r, sizeof r))
        add_whole(s, ir_or(r, st->home));
    else if (how & SUM_WHOLE)
        add_whole(s, r);
    const int gx = grid(s->ox), gy = grid(s->oy), x0 = (MAX(r.x0, 0) + gx) / TILE,
              x1 = (MIN(r.x1, s->w) + gx + TILE - 1) / TILE,
              y1 = (MIN(r.y1, s->h) + gy + TILE - 1) / TILE;
    for (int y = (MAX(r.y0, 0) + gy) / TILE; y < y1; y++)
        for (int x = x0; x < x1; x++)
            s->tiles[y * s->nx + x] = mix(s->tiles[y * s->nx + x], what);
}

/**
 * Note that a rect of device space is filled, whatever the transform is. How far it reaches beyond
 * the target does not count.
 * @param c (Canvas*)
 * @param d (DRect)
 * @param what (u64)
 * @param how (int) as for sum_draw()
 * @return (void)
 */
void sum_fill(Canvas* c, DRect d, u64 what, int how) {
    const CanvasSum* s = c->sum;
    State* st          = cv_state(c);
    const Mat m        = st->ctm;
    const IRect all    = cv_layer(c)->reach;
    const f64 edges[]  = {d.x0 <= all.x0 ? -INFINITY : nearbyint((d.x0 + s->ox) * 1024),
                         d.y0 <= all.y0 ? -INFINITY : nearbyint((d.y0 + s->oy) * 1024),
                         d.x1 >= all.x1 ? INFINITY : nearbyint((d.x1 + s->ox) * 1024),
                         d.y1 >= all.y1 ? INFINITY : nearbyint((d.y1 + s->oy) * 1024)};
    st->ctm = (Mat){1, 0, 0, 1, (f32)-s->ox, (f32)-s->oy};
    d       = (DRect){MAX(d.x0, all.x0), MAX(d.y0, all.y0), MIN(d.x1, all.x1), MIN(d.y1, all.y1)};
    if (d.x0 < d.x1 && d.y0 < d.y1)
        sum_draw(c, ir_and(drect_out(d), all), sum_bytes(what, edges, sizeof edges), how);
    st->ctm = m;
}

/**
 * Note that a layer, already taken off the stack, is put on what is beneath: it reaches as far as
 * what was drawn into it, and its filters.
 * @param c (Canvas*)
 * @param l (const Layer*)
 * @param what (u64)
 * @param masked (bool) what the mask consists of is not known
 * @return (void)
 */
void sum_layer(Canvas* c, const Layer* l, u64 what, bool masked) {
    int ox, oy;
    filter_outset(l->filters, l->nfilters, cv_state(c)->ctm, &ox, &oy);
    const bool own = l->fold && l->fold == c->layers.n;
    bool all       = blend_unbounded(l->blend);
    for (int i = 0; i < l->nfilters; i++)
        all |= filter_fills(&l->filters[i]);
    IRect area = l->out;
    if (!all)
        area = ir_empty(l->dirty) ? (IRect){0} : ir_and(area, ir_grow(l->dirty, ox, oy));
    sum_draw(c, area, mix(sum_filters(what, l->filters, l->nfilters), (u64)l->blend),
             (own || masked ? SUM_WHOLE : 0) | (light_layer(c, l) ? SUM_LIGHT : 0));
    if (ir_empty(l->seen) || ir_empty(area))
        return;
    if (cv_layer(c)->fold) {
        Layer* into = &c->layers.p[cv_layer(c)->fold];
        into->seen  = ir_or(into->seen, l->seen);
    } else
        add_whole(c->sum, ir_or(area, l->seen));
}

/**
 * Note a filter of what is beneath, which reads all of box.
 * @param c (Canvas*)
 * @param box (IRect)
 * @param what (u64)
 * @return (void)
 */
void sum_backdrop(Canvas* c, IRect box, u64 what) {
    if (!ir_empty(ir_and(box, cv_state(c)->clip)))
        add_whole(c->sum, box);
    sum_draw(c, box, what, SUM_WHOLE | SUM_LIGHT);
}

typedef struct Bounds {
    u64 key;
    IRect r;
    bool colors;
} Bounds;

static Bounds g_bounds[BOUNDS];

/**
 * Get the remembered bounds of the text with a checksum, and whether it has glyphs with colours of
 * their own; false when it is new.
 * @param key (u64)
 * @param r (IRect*)
 * @param colors (bool*)
 * @return (bool)
 */
bool sum_bounds_get(u64 key, IRect* r, bool* colors) {
    const Bounds* b = &g_bounds[key % BOUNDS];
    *r              = b->r;
    *colors         = b->colors;
    return b->key == key && key;
}

/**
 * Remember the bounds of the text with a checksum.
 * @param key (u64)
 * @param r (IRect)
 * @param colors (bool)
 * @return (void)
 */
void sum_bounds_put(u64 key, IRect r, bool colors) {
    g_bounds[key % BOUNDS] = (Bounds){key, r, colors};
}

/**
 * Note a drawing by a name that stands for all it consists of.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param inside (bool)
 * @param what (u64)
 * @return (bool) false when the canvas draws: then the caller has to
 */
bool canvas_note(Canvas* c, Rect r, bool inside, u64 what) {
    if (!c->sum)
        return false;
    const State* st = cv_state(c);
    sum_draw(c, inside ? drect_out(mat_drect(st->ctm, r)) : st->clip,
             sum_bytes(mix(SUM_NAMED, what), &r, sizeof r), SUM_WHOLE | SUM_LIGHT);
    return true;
}

/**
 * Find a pixel of the clip that shows a part of r.
 * @param s (const State*)
 * @param r (Rect)
 * @return (IRect) that pixel, or all of the clip when none was found
 */
static IRect witness(const State* s, Rect r) {
    for (int i = 0; i < 9; i++) {
        const int at = (i + 4) % 9;
        const Point p =
            mat_apply(s->ctm, r.x + r.w * (f32)(at % 3) / 2, r.y + r.h * (f32)(at / 3) / 2);
        const IRect px = {floor_i(p.x), floor_i(p.y), floor_i(p.x) + 1, floor_i(p.y) + 1};
        if (!ir_empty(ir_and(px, s->clip)))
            return px;
    }
    return s->clip;
}

/**
 * Say by which area the caller tells whether what it draws until canvas_restore() is in sight.
 * @param c (Canvas*)
 * @param r (Rect)
 * @return (bool) false when the canvas draws: then there is nothing to restore
 */
bool canvas_expect(Canvas* c, Rect r) {
    if (!c->sum)
        return false;
    canvas_save(c);
    State* s          = cv_state(c);
    const Mat m       = s->ctm;
    const bool turned = (m.b != 0 || m.c != 0) && (m.a != 0 || m.d != 0);
    const IRect d     = turned ? (IRect){0} : ir_and(drect_out(mat_drect(m, r)), s->clip);
    s->sure           = ir_and(s->sure, d);
    s->home = ir_or(s->home, ir_empty(d) ? witness(s, r) : (IRect){d.x0, d.y0, d.x0 + 1, d.y0 + 1});
    return true;
}

/**
 * Make a canvas that stands for one on a w by h target and only takes notes in s. Main thread only.
 * @param s (CanvasSum*)
 * @param w (int)
 * @param h (int)
 * @return (Canvas*)
 */
Canvas* canvas_new_sum(CanvasSum* s, int w, int h) { return canvas_new_sum_at(s, w, h, 0, 0); }

/**
 * Give a note its size and place, with room for its tiles.
 * @param s (CanvasSum*)
 * @param w (int)
 * @param h (int)
 * @param ox (int)
 * @param oy (int)
 * @return (void)
 */
void sum_size(CanvasSum* s, int w, int h, int ox, int oy) {
    s->w     = w;
    s->h     = h;
    s->ox    = ox;
    s->oy    = oy;
    s->nx    = (w + grid(ox) + TILE - 1) / TILE;
    s->ny    = (h + grid(oy) + TILE - 1) / TILE;
    s->tiles = xreallocarray(s->tiles, (size_t)s->nx * (size_t)s->ny + 1, sizeof *s->tiles);
}

/**
 * The same for a target that shows what lies from ox, oy on.
 * @param s (CanvasSum*)
 * @param w (int)
 * @param h (int)
 * @param ox (int)
 * @param oy (int)
 * @return (Canvas*)
 */
Canvas* canvas_new_sum_at(CanvasSum* s, int w, int h, int ox, int oy) {
    sum_size(s, w, h, ox, oy);
    s->whole.n = 0;
    memset(s->tiles, 0, (size_t)s->nx * (size_t)s->ny * sizeof *s->tiles);
    Canvas* c         = canvas_new(NULL);
    c->sum            = s;
    cv_layer(c)->area = cv_layer(c)->reach = (IRect){0, 0, w, h};
    cv_state(c)->clip = cv_state(c)->whole = cv_state(c)->sure = (IRect){0, 0, w, h};
    return c;
}

/**
 * Tell whether a canvas takes notes instead of drawing.
 * @param c (const Canvas*)
 * @return (bool)
 */
bool canvas_notes(const Canvas* c) { return c->sum != NULL; }

/**
 * Mix data into a name for canvas_note.
 * @param h (u64)
 * @param data (const void*)
 * @param n (size_t)
 * @return (u64)
 */
u64 canvas_name(u64 h, const void* data, size_t n) { return sum_bytes(h, data, n); }

/**
 * Tell whether two notes stand for the same pixels.
 * @param a (const CanvasSum*)
 * @param b (const CanvasSum*)
 * @return (bool)
 */
bool canvas_sum_eq(const CanvasSum* a, const CanvasSum* b) {
    return a->w && a->w == b->w && a->h == b->h && a->ox == b->ox && a->oy == b->oy &&
           !memcmp(a->tiles, b->tiles, (size_t)a->nx * (size_t)a->ny * sizeof *a->tiles);
}

/**
 * Return a name for what a note says, with the size of the target and where that lies.
 * @param s (const CanvasSum*)
 * @return (u64)
 */
u64 canvas_sum_key(const CanvasSum* s) {
    const int at[] = {s->w, s->h, s->ox, s->oy};
    return sum_bytes(sum_bytes(MIX, at, sizeof at), s->tiles,
                     (size_t)s->nx * (size_t)s->ny * sizeof *s->tiles);
}

/**
 * Make to say the same as from.
 * @param to (CanvasSum*)
 * @param from (const CanvasSum*)
 * @return (void)
 */
void canvas_sum_copy(CanvasSum* to, const CanvasSum* from) {
    const size_t n = (size_t)from->nx * (size_t)from->ny;
    to->w          = from->w;
    to->h          = from->h;
    to->ox         = from->ox;
    to->oy         = from->oy;
    to->nx         = from->nx;
    to->ny         = from->ny;
    to->tiles      = xreallocarray(to->tiles, n + 1, sizeof *to->tiles);
    memcpy(to->tiles, from->tiles, n * sizeof *to->tiles);
}

/**
 * Free what a note owns, leaving one that knows nothing.
 * @param s (CanvasSum*)
 * @return (void)
 */
void canvas_sum_free(CanvasSum* s) {
    free(s->tiles);
    vec_free(&s->whole);
    *s = (CanvasSum){0};
}

/**
 * Return the bounds of the tiles that anything was drawn into; empty when there are none.
 * @param s (const CanvasSum*)
 * @return (Rect)
 */
Rect canvas_sum_area(const CanvasSum* s) {
    int x0 = s->nx, y0 = s->ny, x1 = 0, y1 = 0;
    for (int y = 0; y < s->ny; y++)
        for (int x = 0; x < s->nx; x++)
            if (s->tiles[y * s->nx + x]) {
                x0 = MIN(x0, x);
                x1 = MAX(x1, x + 1);
                y0 = MIN(y0, y);
                y1 = y + 1;
            }
    return x1 ? (Rect){(f32)(x0 * TILE - grid(s->ox)), (f32)(y0 * TILE - grid(s->oy)),
                       (f32)((x1 - x0) * TILE), (f32)((y1 - y0) * TILE)}
              : (Rect){0};
}

/**
 * Return the area of a rectangle.
 * @param r (Rect)
 * @return (f32)
 */
static f32 area_of(Rect r) { return r.w * r.h; }

/**
 * Tell whether two rectangles overlap.
 * @param a (Rect)
 * @param b (Rect)
 * @return (bool)
 */
static bool overlap(Rect a, Rect b) { return !rect_empty(rect_intersect(a, b)); }

/**
 * Add a run of tiles to the rectangles: below one just as wide, or as a new one, or, when there
 * are too many, to the one that grows least.
 * @param out (Rect*)
 * @param n (int)
 * @param r (Rect)
 * @return (int) how many there are now
 */
static int add_run(Rect* out, int n, Rect r) {
    int best = 0;
    f32 cost = INFINITY;
    for (int i = 0; i < n; i++) {
        if (out[i].x == r.x && out[i].w == r.w && out[i].y + out[i].h == r.y) {
            out[i].h += r.h;
            return n;
        }
        const f32 more = area_of(rect_union(out[i], r)) - area_of(out[i]);
        if (more < cost) {
            cost = more;
            best = i;
        }
    }
    if (n < MAX_RECTS) {
        out[n] = r;
        return n + 1;
    }
    out[best] = rect_union(out[best], r);
    return n;
}

/**
 * Grow the rectangles over all areas they touch that are painted whole, and join those that meet.
 * @param s (const CanvasSum*)
 * @param out (Rect*)
 * @param n (int)
 * @return (int) how many are left
 */
static int settle(const CanvasSum* s, Rect* out, int n) {
    for (bool again = true; again;) {
        again = false;
        for (int i = 0; i < n; i++) {
            for (size_t k = 0; k < s->whole.n; k++) {
                const Rect r = s->whole.p[k], u = rect_union(out[i], r);
                if (overlap(out[i], r) && memcmp(&u, &out[i], sizeof u)) {
                    out[i] = u;
                    again  = true;
                }
            }
            for (int j = i + 1; j < n; j++)
                if (overlap(out[i], out[j])) {
                    out[i] = rect_union(out[i], out[j]);
                    out[j] = out[--n];
                    again  = true;
                    j      = i;
                }
        }
    }
    return n;
}

/**
 * Tell whether a surface that showed was, and was moved, shows a tile of now as it should.
 * @param was (const CanvasSum*)
 * @param now (const CanvasSum*)
 * @param x (int) the tile
 * @param y (int)
 * @return (bool)
 */
static bool same_tile(const CanvasSum* was, const CanvasSum* now, int x, int y) {
    const u64 sum = now->tiles[y * now->nx + x];
    const int dx = now->ox - was->ox, dy = now->oy - was->oy;
    if (!dx && !dy)
        return was->tiles[y * was->nx + x] == sum;
    const int left = x * TILE - grid(now->ox), top = y * TILE - grid(now->oy);
    const int x0 = MAX(left, 0) + dx, y0 = MAX(top, 0) + dy, x1 = MIN(left + TILE, now->w) + dx,
              y1 = MIN(top + TILE, now->h) + dy;
    if (x0 < 0 || y0 < 0 || x1 > was->w || y1 > was->h)
        return false;
    return was->tiles[(y0 + grid(was->oy)) / TILE * was->nx + (x0 + grid(was->ox)) / TILE] == sum;
}

/**
 * Collect the areas that are painted whole and that moving a surface cannot bring along: some of
 * them is, or was, beyond its edges.
 * @param was (const CanvasSum*)
 * @param now (const CanvasSum*)
 * @param out (Rect*)
 * @return (int) how many
 */
static int moved_whole(const CanvasSum* was, const CanvasSum* now, Rect* out) {
    const f32 dx = (f32)(now->ox - was->ox), dy = (f32)(now->oy - was->oy), w = (f32)now->w,
              h = (f32)now->h;
    int n       = 0;
    for (size_t i = 0; (dx != 0 || dy != 0) && i < now->whole.n; i++) {
        const Rect r = now->whole.p[i];
        if (MIN(r.x, r.x + dx) > 0 && MIN(r.y, r.y + dy) > 0 && MAX(r.x, r.x + dx) + r.w < w &&
            MAX(r.y, r.y + dy) + r.h < h)
            continue;
        if (n < MAX_RECTS / 2)
            out[n++] = r;
        else
            out[n - 1] = rect_union(out[n - 1], r);
    }
    return n;
}

/**
 * Find the parts of a target, in whole pixels, that have to be painted for a surface that shows
 * was to show now; an unknown was means all.
 * @param was (const CanvasSum*)
 * @param now (const CanvasSum*)
 * @param out (Rect[CANVAS_SUM_RECTS])
 * @return (int) how many; they do not overlap
 */
int canvas_sum_diff(const CanvasSum* was, const CanvasSum* now, Rect out[CANVAS_SUM_RECTS]) {
    _Static_assert(MAX_RECTS == CANVAS_SUM_RECTS, "the caller has room for all");
    const Rect all = {0, 0, (f32)now->w, (f32)now->h};
    if (was->w != now->w || was->h != now->h) {
        out[0] = all;
        return 1;
    }
    int n = moved_whole(was, now, out);
    for (int y = 0; y < now->ny; y++)
        for (int x = 0; x < now->nx; x++) {
            const int from = x;
            while (x < now->nx && !same_tile(was, now, x, y))
                x++;
            if (x > from)
                n = add_run(out, n,
                            (Rect){(f32)(from * TILE - grid(now->ox)),
                                   (f32)(y * TILE - grid(now->oy)), (f32)((x - from) * TILE),
                                   TILE});
        }
    n        = settle(now, out, n);
    f32 part = 0;
    for (int i = 0; i < n; i++)
        part += area_of(out[i] = rect_intersect(out[i], all));
    if (part > 0.75f * area_of(all)) {
        out[0] = all;
        return 1;
    }
    return n;
}

/**
 * Tell whether any tile that touches a rectangle differs.
 * @param was (const CanvasSum*)
 * @param now (const CanvasSum*)
 * @param r (Rect) within the target
 * @return (bool)
 */
static bool any_differs(const CanvasSum* was, const CanvasSum* now, Rect r) {
    const int gx = grid(now->ox), gy = grid(now->oy), x0 = ((int)r.x + gx) / TILE,
              x1 = MIN(((int)ceilf(r.x + r.w) + gx + TILE - 1) / TILE, now->nx),
              y1 = MIN(((int)ceilf(r.y + r.h) + gy + TILE - 1) / TILE, now->ny);
    for (int y = ((int)r.y + gy) / TILE; y < y1; y++)
        for (int x = x0; x < x1; x++)
            if (!same_tile(was, now, x, y))
                return true;
    return false;
}

/**
 * Go through the parts of a target that differ, tile by tile, for somebody who has the pixels and
 * need not paint them. Parts may overlap, and reach over the edges.
 * @param was (const CanvasSum*)
 * @param now (const CanvasSum*)
 * @param part (void (*)(void*, Rect))
 * @param ud (void*)
 * @return (void)
 */
void canvas_sum_each(const CanvasSum* was, const CanvasSum* now, void (*part)(void*, Rect),
                     void* ud) {
    if (was->w != now->w || was->h != now->h) {
        part(ud, (Rect){0, 0, (f32)now->w, (f32)now->h});
        return;
    }
    for (int y = 0; y < now->ny; y++)
        for (int x = 0; x < now->nx; x++) {
            const int from = x;
            while (x < now->nx && !same_tile(was, now, x, y))
                x++;
            if (x > from)
                part(ud, (Rect){(f32)(from * TILE - grid(now->ox)), (f32)(y * TILE - grid(now->oy)),
                                (f32)((x - from) * TILE), TILE});
        }
    Rect moved[MAX_RECTS];
    const int n = moved_whole(was, now, moved);
    for (int i = 0; i < n; i++)
        part(ud, moved[i]);
    for (size_t i = 0; i < now->whole.n; i++)
        if (any_differs(was, now, now->whole.p[i]))
            part(ud, now->whole.p[i]);
}
