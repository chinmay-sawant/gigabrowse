#include "internal.h"

/**
 * Drop one reference to a clip mask, freeing it with the last; NULL is allowed.
 * @param m (ClipMask*)
 * @return (void)
 */
static void mask_unref(ClipMask* m) {
    if (m && --m->refs == 0) {
        free(m->m);
        free(m->solid);
        free(m);
    }
}

/**
 * Create a canvas drawing into t, which is borrowed and may be NULL to draw nothing.
 * @param t (Surface*)
 * @return (Canvas*)
 */
Canvas* canvas_new(Surface* t) {
    canvas_settle();
    Canvas* c = xcalloc(1, sizeof *c);
    IRect r   = {0, 0, t ? t->w : 0, t ? t->h : 0};
    vec_push(&c->states, (State){.ctm = MAT_ID, .clip = r, .whole = r, .alpha = 1});
    vec_push(&c->layers, (Layer){.s = t, .area = r});
    return c;
}

/**
 * Make a canvas that draws only inside r, where it gives the same pixels as one for all of t.
 * @param t (Surface*)
 * @param r (Rect)
 * @return (Canvas*)
 */
Canvas* canvas_new_part(Surface* t, Rect r) {
    Canvas* c      = canvas_new(t);
    const IRect in = {floor_i(r.x), floor_i(r.y), ceil_i(r.x + r.w), ceil_i(r.y + r.h)};
    State* s       = cv_state(c);
    s->clip        = ir_and(s->clip, in);
    if (ir_empty(s->clip))
        s->clip = (IRect){0};
    return c;
}

/**
 * Say where the target lies in what scrolls through it, so that blurs come out as they did before
 * it was scrolled: a wide one works on boxes of several pixels.
 * @param c (Canvas*) nothing was drawn yet
 * @param x (int)
 * @param y (int)
 * @return (void)
 */
void canvas_anchor(Canvas* c, int x, int y) {
    c->ax = x;
    c->ay = y;
}

/**
 * Return where the target lies, as canvas_anchor() was told.
 * @param c (const Canvas*)
 * @param x (int*)
 * @param y (int*)
 * @return (void)
 */
void canvas_anchored(const Canvas* c, int* x, int* y) {
    *x = c->ax;
    *y = c->ay;
}

/**
 * Tell whether what is drawn becomes pixels, now or later.
 * @param c (const Canvas*)
 * @return (bool) false: it is only noted, or goes to a sink
 */
bool canvas_draws(const Canvas* c) { return !c->sum && !c->sink; }

/**
 * Tell how far filters reach with the present transform.
 * @param c (const Canvas*)
 * @param f (const Filter*)
 * @param n (int)
 * @param x (int*) device px
 * @param y (int*)
 * @return (void)
 */
void canvas_filter_reach(const Canvas* c, const Filter* f, int n, int* x, int* y) {
    filter_outset(f, n, cv_state(c)->ctm, x, y);
}

/**
 * Remove the top drawing state and its reference to the clip mask.
 * @param c (Canvas*)
 * @return (void)
 */
static void pop_state(Canvas* c) {
    if (cv_sink(c))
        c->sink->restore(c->sink->ud);
    mask_unref(cv_state(c)->mask);
    c->states.n--;
}

/**
 * Free a canvas and any layers still open, discarding them; the target surface stays.
 * @param c (Canvas*)
 * @return (void)
 */
void canvas_free(Canvas* c) {
    if (!c)
        return;
    c->sink = NULL;
    if (c->rec)
        rec_free(c);
    while (c->layers.n > 1) {
        Layer* l = cv_layer(c);
        surface_free(l->s);
        free(l->filters);
        c->layers.n--;
    }
    while (c->states.n)
        pop_state(c);
    vec_free(&c->states);
    vec_free(&c->layers);
    vec_free(&c->light);
    raster_free(&c->ras);
    free(c->covbuf);
    for (size_t i = 0; i < ARRAY_LEN(c->pool); i++)
        px_free(c->pool[i].px, c->pool[i].mapped);
    free(c);
}

/**
 * Push a copy of the drawing state, to be taken back by canvas_restore().
 * @param c (Canvas*)
 * @return (void)
 */
void canvas_save(Canvas* c) {
    State s = *cv_state(c);
    if (s.mask)
        s.mask->refs++;
    if (cv_sink(c))
        c->sink->save(c->sink->ud);
    vec_push(&c->states, s);
    if (c->rec)
        rec_save(c);
}

/**
 * Return to the state before the last canvas_save(); does nothing without one in this layer.
 * @param c (Canvas*)
 * @return (void)
 */
void canvas_restore(Canvas* c) {
    if (c->states.n <= cv_layer(c)->base + 1)
        return;
    if (c->rec)
        rec_restore(c);
    pop_state(c);
}

/**
 * Replace the transform from user space to device pixels.
 * @param c (Canvas*)
 * @param m (Mat)
 * @return (void)
 */
void canvas_set_transform(Canvas* c, Mat m) { cv_state(c)->ctm = m; }

/**
 * Multiply the transform by m, which then applies to coordinates first.
 * @param c (Canvas*)
 * @param m (Mat)
 * @return (void)
 */
void canvas_concat(Canvas* c, Mat m) {
    State* s = cv_state(c);
    s->ctm   = mat_mul(s->ctm, m);
}

/**
 * Return the current transform from user space to device pixels.
 * @param c (const Canvas*)
 * @return (Mat)
 */
Mat canvas_transform(const Canvas* c) { return cv_state(c)->ctm; }

/**
 * Round a rect to whole device pixels, in user space; unchanged when rotated or mirrored.
 * @param c (const Canvas*)
 * @param r (Rect)
 * @return (Rect)
 */
Rect canvas_snap(const Canvas* c, Rect r) {
    const Mat m = canvas_transform(c);
    if (m.b != 0 || m.c != 0 || !(m.a > 0) || !(m.d > 0))
        return r;
    const f32 x0 = gfx_round(r.x * m.a + m.e), y0 = gfx_round(r.y * m.d + m.f),
              x1 = gfx_round((r.x + r.w) * m.a + m.e), y1 = gfx_round((r.y + r.h) * m.d + m.f);
    return (Rect){(x0 - m.e) / m.a, (y0 - m.f) / m.d, (x1 - x0) / m.a, (y1 - y0) / m.d};
}

/**
 * Return an area as a rectangle that starts where gradients start anew.
 * @param r (IRect)
 * @return (Rect)
 */
static Rect steady(IRect r) {
    const i32 x0 = r.x0 & -SPAN_CHUNK;
    return ir_empty(r) ? (Rect){0}
                       : (Rect){(f32)x0, (f32)r.y0, (f32)(r.x1 - x0), (f32)(r.y1 - r.y0)};
}

/**
 * Return the bounds of the clip in device pixels, moved out to a steady place on the left.
 * @param c (const Canvas*)
 * @return (Rect)
 */
Rect canvas_clip_device(const Canvas* c) { return steady(cv_state(c)->clip); }

/**
 * Return the bounds of what the current layer holds in device pixels, moved out like the clip.
 * @param c (const Canvas*)
 * @return (Rect)
 */
Rect canvas_layer_device(const Canvas* c) { return steady(cv_layer(c)->dirty); }

/**
 * Set the blend mode of later drawing.
 * @param c (Canvas*)
 * @param b (Blend)
 * @return (void)
 */
void canvas_set_blend(Canvas* c, Blend b) { cv_state(c)->blend = b; }

/**
 * Draw later text without emboldening or contrast (font-smoothing: antialiased).
 * @param c (Canvas*)
 * @param on (bool)
 * @return (void)
 */
void canvas_set_plain_text(Canvas* c, bool on) { cv_state(c)->plain_text = on; }

/**
 * Set the opacity multiplied into later drawing, clamped to 0..1.
 * @param c (Canvas*)
 * @param a (f32)
 * @return (void)
 */
void canvas_set_alpha(Canvas* c, f32 a) { cv_state(c)->alpha = (f32)clampd(a, 0, 1); }

/**
 * Return a device area in user space, empty when it is empty or the transform has no inverse.
 * @param s (const State*)
 * @param r (IRect)
 * @return (Rect)
 */
static Rect to_user(const State* s, IRect r) {
    Mat inv;
    if (ir_empty(r) || !mat_invert(s->ctm, &inv))
        return (Rect){0, 0, 0, 0};
    return mat_rect(inv, (Rect){(f32)r.x0, (f32)r.y0, (f32)(r.x1 - r.x0), (f32)(r.y1 - r.y0)});
}

/**
 * Return the bounds of the clip in user space; empty when nothing can be drawn.
 * @param c (const Canvas*)
 * @return (Rect)
 */
Rect canvas_clip_bounds(const Canvas* c) { return to_user(cv_state(c), cv_state(c)->clip); }

/**
 * Return the bounds of the clip in user space as they were on a canvas for the whole target.
 * @param c (const Canvas*)
 * @return (Rect)
 */
Rect canvas_clip_whole(const Canvas* c) { return to_user(cv_state(c), cv_state(c)->whole); }

/**
 * Start drawing into a device area and mark it as touched; false when it is clipped away.
 * @param b (Blit*)
 * @param c (Canvas*)
 * @param area (IRect)
 * @return (bool)
 */
bool blit_begin(Blit* b, Canvas* c, IRect area) {
    State* s = cv_state(c);
    Layer* l = cv_layer(c);
    IRect r  = ir_and(area, s->clip);
    if (ir_empty(r) || !l->s)
        return false;
    *b       = (Blit){.c     = c,
                      .s     = l->s,
                      .ox    = l->ox,
                      .oy    = l->oy,
                      .clip  = r,
                      .whole = ir_and(area, s->whole),
                      .mask  = s->mask,
                      .blend = s->blend};
    l->dirty = ir_or(l->dirty, r);
    return true;
}

/**
 * Set up the shader of a started blit from a paint; false when it would draw nothing.
 * @param b (Blit*)
 * @param p (const Paint*)
 * @param tone (Tone)
 * @return (bool)
 */
static bool blit_paint(Blit* b, const Paint* p, Tone tone) {
    State* s = cv_state(b->c);
    Toned t;
    p       = toned_paint(tone, p, &t);
    bool ok = shader_init(&b->sh, p, s->ctm, s->alpha, blit_extent(b)) &&
              !(b->blend == BLEND_SRC_OVER &&
                (b->sh.kind == SH_NONE || (b->sh.kind == SH_SOLID && !b->sh.solid)));
    toned_free(&t);
    if (!ok)
        shader_free(&b->sh);
    return ok;
}

/**
 * Composite one run with coverage cov, or constant a, ignoring clip and clip mask.
 * @param b (Blit*)
 * @param y (int)
 * @param x (int)
 * @param n (int)
 * @param cov (const u8*)
 * @param a (int)
 * @return (void)
 */
static void blit_raw(Blit* b, int y, int x, int n, const u8* cov, int a) {
    u32* d = b->s->px + (size_t)(y - b->oy) * (size_t)b->s->stride + (x - b->ox);
    if (b->sh.kind == SH_SOLID) {
        u32 s = b->sh.solid;
        if (b->blend == BLEND_SRC_OVER) {
            if (cov) {
                solid_over_mask(d, n, s, cov);
                return;
            }
            if (a < 255)
                s = px_scale(s, (u32)a);
            if (s >> 24 == 255)
                px_fill(d, n, s);
            else
                solid_over(d, n, s);
            return;
        }
        if (b->blend == BLEND_SRC && !cov && a == 255) {
            px_fill(d, n, s);
            return;
        }
    }
    if (b->blend == BLEND_SRC_OVER && !cov && a == 255 && shader_store(&b->sh, x, y, n, d))
        return;
    blend_span(b->blend, d, shader_span(&b->sh, x, y, n), n, cov, a);
}

/**
 * Composite one coverage run through the clip mask; it must lie inside the clip rect.
 * @param ctx (void*)
 * @param y (int)
 * @param x (int)
 * @param n (int)
 * @param cov (const u8*)
 * @param a (int)
 * @return (void)
 */
void blit_run(void* ctx, int y, int x, int n, const u8* cov, int a) {
    Blit* b           = ctx;
    const ClipMask* k = b->mask;
    if (cov)
        a = 255;
    if (!k) {
        blit_raw(b, y, x, n, cov, a);
        return;
    }
    size_t row  = (size_t)(y - k->r.y0);
    const u8* m = k->m + row * (size_t)(k->r.x1 - k->r.x0) - k->r.x0;
    int e = x + n, lo = CLAMP(k->solid[row * 2], x, e), hi = CLAMP(k->solid[row * 2 + 1], lo, e);
    int part[4] = {x, lo, hi, e};
    for (int i = 0; i < 3; i++) {
        int s = part[i], w = part[i + 1] - s;
        if (w <= 0)
            continue;
        const u8* v = cov ? cov + (s - x) : NULL;
        if (i == 1) {
            blit_raw(b, y, s, w, v, a);
            continue;
        }
        if (!v && a == 255)
            v = m + s;
        else {
            if (w > b->c->covbuf_cap) {
                b->c->covbuf_cap = MAX(w, 1024);
                free(b->c->covbuf);
                b->c->covbuf = xmalloc((size_t)b->c->covbuf_cap);
            }
            u8* t = b->c->covbuf;
            if (v)
                mask_mul(t, v, m + s, w);
            else
                for (int j = 0; j < w; j++)
                    t[j] = (u8)div255((u32)m[s + j] * (u32)a);
            v = t;
        }
        blit_raw(b, y, s, w, v, 255);
    }
}

/**
 * Composite a run of constant coverage a, cut to the clip.
 * @param b (Blit*)
 * @param y (int)
 * @param x (int)
 * @param n (int)
 * @param a (int)
 * @return (void)
 */
void blit_clipped(Blit* b, int y, int x, int n, int a) {
    int x0 = MAX(x, b->clip.x0), x1 = MIN(x + n, b->clip.x1);
    if (a > 0 && x0 < x1 && y >= b->clip.y0 && y < b->clip.y1)
        blit_run(b, y, x0, x1 - x0, NULL, a);
}

/**
 * Composite a run of per-pixel coverage, cut to the clip.
 * @param b (Blit*)
 * @param y (int)
 * @param x (int)
 * @param n (int)
 * @param cov (const u8*)
 * @return (void)
 */
void blit_mask(Blit* b, int y, int x, int n, const u8* cov) {
    int x0 = MAX(x, b->clip.x0), x1 = MIN(x + n, b->clip.x1);
    if (x0 < x1 && y >= b->clip.y0 && y < b->clip.y1)
        blit_run(b, y, x0, x1 - x0, cov + (x0 - x), 255);
}

/**
 * Return the device pixels that hold all control points of a path; empty on NaN.
 * @param p (const Path*)
 * @param m (Mat)
 * @return (IRect)
 */
IRect path_dev_bounds(const Path* p, Mat m) {
    f64 x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
    for (size_t i = 0; i < p->pts.n; i++) {
        Point q = p->pts.p[i];
        f64 x = (f64)m.a * q.x + (f64)m.c * q.y + m.e, y = (f64)m.b * q.x + (f64)m.d * q.y + m.f;
        if (isnan(x) || isnan(y))
            return (IRect){0, 0, 0, 0};
        x0 = MIN(x0, x);
        x1 = MAX(x1, x);
        y0 = MIN(y0, y);
        y1 = MAX(y1, y);
    }
    if (!(x1 >= x0))
        return (IRect){0, 0, 0, 0};
    return (IRect){floor_i(x0), floor_i(y0), ceil_i(x1), ceil_i(y1)};
}

/**
 * Tell whether a device coordinate is a whole pixel within 1/512.
 * @param v (f64)
 * @return (bool)
 */
static bool near_px(f64 v) { return fabs(v - nearbyint(v)) < 1.0 / 512; }

/**
 * Tell whether a transform keeps upright rects upright, quarter turns included.
 * @param m (Mat)
 * @return (bool)
 */
static bool axis_aligned(Mat m) { return (m.b == 0 && m.c == 0) || (m.a == 0 && m.d == 0); }

/**
 * Store a coverage run in a ClipMask and remember the longest opaque run of its row.
 * @param ctx (void*)
 * @param y (int)
 * @param x (int)
 * @param n (int)
 * @param cov (const u8*)
 * @param a (int)
 * @return (void)
 */
static void mask_sink(void* ctx, int y, int x, int n, const u8* cov, int a) {
    ClipMask* k = ctx;
    size_t row  = (size_t)(y - k->r.y0);
    u8* d       = k->m + row * (size_t)(k->r.x1 - k->r.x0) + (x - k->r.x0);
    if (cov) {
        memcpy(d, cov, (size_t)n);
        return;
    }
    memset(d, a, (size_t)n);
    i32* s = &k->solid[row * 2];
    if (a == 255 && n > s[1] - s[0]) {
        s[0] = x;
        s[1] = x + n;
    }
}

/**
 * Make the clip of a state empty, so that nothing is drawn.
 * @param s (State*)
 * @return (void)
 */
static void clip_empty(State* s) {
    mask_unref(s->mask);
    s->mask = NULL;
    s->clip = (IRect){0, 0, 0, 0};
}

/**
 * Return eight coverage bytes as one number.
 * @param p (const u8*)
 * @return (u64)
 */
static u64 load8(const u8* p) {
    u64 v;
    memcpy(&v, p, sizeof v);
    return v;
}

/**
 * Intersect the clip with a path, or with its outside when invert is set.
 * @param c (Canvas*)
 * @param p (const Path*)
 * @param m (Mat)
 * @param evenodd (bool)
 * @param invert (bool)
 * @return (void)
 */
void cv_clip_path(Canvas* c, const Path* p, Mat m, bool evenodd, bool invert) {
    if (cv_sink(c)) {
        sink_clip(c, p, m, evenodd, invert);
        return;
    }
    State* s = cv_state(c);
    IRect r  = s->clip;
    if (!invert) {
        const IRect b = path_dev_bounds(p, m);
        r             = ir_and(r, b);
        s->whole      = ir_and(s->whole, b);
    }
    if (c->sum) {
        const u64 how = sum_mat(s->clip_sum, c->sum, m);
        s->clip_sum   = sum_path(sum_bytes(how, (bool[2]){evenodd, invert}, 2), p);
        s->clip       = ir_empty(r) ? (IRect){0} : r;
        return;
    }
    if (!ir_empty(r) && rec_clips(c)) {
        s->clip = r;
        rec_clip_path(c, p, m, evenodd);
        return;
    }
    if (ir_empty(r) || !raster_begin(&c->ras, r)) {
        clip_empty(s);
        return;
    }
    int w = r.x1 - r.x0, h = r.y1 - r.y0;
    ClipMask* k = xcalloc(1, sizeof *k);
    k->refs     = 1;
    k->r        = r;
    k->m        = xcalloc((size_t)w, (size_t)h);
    k->solid    = xcalloc((size_t)h, 2 * sizeof(i32));
    raster_path(&c->ras, p, m);
    raster_end(&c->ras, evenodd, mask_sink, k);
    const ClipMask* old = s->mask;
    bool full           = true;
    for (int y = 0; y < h; y++) {
        u8* d  = k->m + (size_t)y * (size_t)w;
        i32* q = &k->solid[y * 2];
        if (invert) {
            for (int x = 0; x < w; x++)
                d[x] = (u8)(255 - d[x]);
            int a = 0, b = w;
            while (a + 8 <= w && load8(d + a) == ~0ull)
                a += 8;
            while (a < w && d[a] == 255)
                a++;
            while (b - 8 >= a && load8(d + b - 8) == ~0ull)
                b -= 8;
            while (b > a && d[b - 1] == 255)
                b--;
            if (a >= w - b) {
                q[0] = r.x0;
                q[1] = r.x0 + a;
            } else {
                q[0] = r.x0 + b;
                q[1] = r.x1;
            }
        }
        if (old) {
            size_t row = (size_t)(y + r.y0 - old->r.y0);
            mask_mul(d, d, old->m + row * (size_t)(old->r.x1 - old->r.x0) + (r.x0 - old->r.x0), w);
            q[0] = MAX(q[0], old->solid[row * 2]);
            q[1] = MAX(MIN(q[1], old->solid[row * 2 + 1]), q[0]);
        }
        full &= q[0] <= r.x0 && q[1] >= r.x1;
    }
    mask_unref(s->mask);
    s->mask = k;
    s->clip = r;
    if (full) {
        mask_unref(k);
        s->mask = NULL;
    }
}

/**
 * Intersect the clip with a rect; edges on whole pixels need no mask, others are antialiased.
 * @param c (Canvas*)
 * @param r (Rect)
 * @return (void)
 */
void canvas_clip_rect(Canvas* c, Rect r) {
    State* s = cv_state(c);
    if (rect_empty(r)) {
        clip_empty(s);
        return;
    }
    if (axis_aligned(s->ctm)) {
        DRect d = mat_drect(s->ctm, r);
        if (!(d.x1 > d.x0 && d.y1 > d.y0)) {
            clip_empty(s);
            return;
        }
        s->whole = ir_and(s->whole, drect_out(d));
        if (d.x0 <= s->clip.x0)
            d.x0 = s->clip.x0;
        if (d.y0 <= s->clip.y0)
            d.y0 = s->clip.y0;
        if (d.x1 >= s->clip.x1)
            d.x1 = s->clip.x1;
        if (d.y1 >= s->clip.y1)
            d.y1 = s->clip.y1;
        if (!cv_sink(c) && near_px(d.x0) && near_px(d.y0) && near_px(d.x1) && near_px(d.y1)) {
            s->clip = ir_and(s->clip, (IRect){(i32)nearbyint(d.x0), (i32)nearbyint(d.y0),
                                              (i32)nearbyint(d.x1), (i32)nearbyint(d.y1)});
            if (ir_empty(s->clip))
                clip_empty(s);
            else if (c->rec)
                rec_clip_px(c);
            return;
        }
    }
    Path p = {0};
    path_rect(&p, r);
    cv_clip_path(c, &p, s->ctm, false, false);
    path_free(&p);
}

/**
 * Intersect the clip with a path, antialiased.
 * @param c (Canvas*)
 * @param p (const Path*)
 * @param evenodd (bool)
 * @return (void)
 */
void canvas_clip_path(Canvas* c, const Path* p, bool evenodd) {
    Rect r;
    if (path_is_rect(p, &r))
        canvas_clip_rect(c, r);
    else
        cv_clip_path(c, p, cv_state(c)->ctm, evenodd, false);
}

/**
 * Convert a coverage of 0..1 to a byte, with rounding.
 * @param v (f64)
 * @return (int)
 */
static int cov_of(f64 v) { return (int)(clampd(v, 0, 1) * 255 + 0.5); }

/**
 * Exact coverage of an axis-aligned device rect. b->clip is already limited to it.
 * @param b (Blit*)
 * @param d (DRect)
 * @return (void)
 */
static void blit_drect(Blit* b, DRect d) {
    IRect k = b->clip;
    for (int y = k.y0; y < k.y1; y++) {
        f64 cy = MIN(d.y1, y + 1.0) - MAX(d.y0, y);
        int x = k.x0, e = k.x1;
        f64 l = MIN(d.x1, x + 1.0) - MAX(d.x0, x), r = MIN(d.x1, e) - MAX(d.x0, e - 1.0);
        int cl = cov_of(l * cy), cr = cov_of(r * cy), cm = cov_of(cy);
        if (cl != cm) {
            if (cl)
                blit_run(b, y, x, 1, NULL, cl);
            x++;
        }
        if (cr != cm && e > x) {
            e--;
            if (cr)
                blit_run(b, y, e, 1, NULL, cr);
        }
        if (cm && e > x)
            blit_run(b, y, x, e - x, NULL, cm);
    }
}

/**
 * Fill a path placed by m; the paint itself follows the current transform.
 * @param c (Canvas*)
 * @param p (const Path*)
 * @param m (Mat)
 * @param evenodd (bool)
 * @param paint (const Paint*)
 * @return (void)
 */
void cv_fill_path(Canvas* c, const Path* p, Mat m, bool evenodd, const Paint* paint) {
    if (cv_sink(c)) {
        sink_fill(c, p, m, evenodd, paint);
        return;
    }
    Blit b;
    if (c->sum) {
        u64 h = sum_path(sum_mat(SUM_PATH, c->sum, m), p);
        h     = sum_paint(sum_bytes(h, &evenodd, 1), paint);
        sum_draw(c, path_dev_bounds(p, m), h, sum_how(c, paint, cv_state(c)->tone));
        return;
    }
    if (c->rec) {
        rec_path(c, p, m, evenodd, paint);
        return;
    }
    if (!blit_begin(&b, c, path_dev_bounds(p, m)) || !raster_begin(&c->ras, b.clip) ||
        !blit_paint(&b, paint, cv_state(c)->tone))
        return;
    raster_path(&c->ras, p, m);
    raster_end(&c->ras, evenodd, blit_run, &b);
    shader_free(&b.sh);
}

/**
 * Fill a rect with a paint, its edges antialiased.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param p (const Paint*)
 * @return (void)
 */
void canvas_fill_rect(Canvas* c, Rect r, const Paint* p) {
    Mat m = cv_state(c)->ctm;
    if (rect_empty(r))
        return;
    if (!axis_aligned(m) || cv_sink(c)) {
        Path q = {0};
        path_rect(&q, r);
        cv_fill_path(c, &q, m, false, p);
        path_free(&q);
        return;
    }
    if (c->rec) {
        rec_rect(c, r, p);
        return;
    }
    DRect d = mat_drect(m, r);
    Blit b;
    const Tone tone = cv_rect_tone(c, r);
    if (c->sum) {
        const u64 from = p->kind == PAINT_COLOR ? SUM_RECT : sum_mat(SUM_RECT, c->sum, m);
        sum_fill(c, d, sum_paint(from, p), sum_how(c, p, tone));
        return;
    }
    if (!blit_begin(&b, c, drect_out(d)) || !blit_paint(&b, p, tone))
        return;
    blit_drect(&b, d);
    shader_free(&b.sh);
}

/**
 * Make r transparent for a picture that is shown beneath the target.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param at (Rect*) gets the place in device pixels
 * @return (bool) false: nothing was done, the picture has to be drawn
 */
bool canvas_cut(Canvas* c, Rect r, Rect* at) {
    const State* s = cv_state(c);
    const Mat m    = s->ctm;
    if (c->layers.n > 1 || rect_empty(r) || m.b != 0 || m.c != 0 || !(m.a > 0) || !(m.d > 0) ||
        s->alpha < 1 || s->blend != BLEND_SRC_OVER || s->tone != TONE_NONE)
        return false;
    *at           = mat_rect(m, r);
    const Paint p = paint_color((Color){0, 0, 0, 1});
    canvas_set_blend(c, BLEND_CLEAR);
    canvas_fill_rect(c, r, &p);
    canvas_set_blend(c, BLEND_SRC_OVER);
    c->cut = ir_or(c->cut, drect_out(mat_drect(m, r)));
    return true;
}

/**
 * Tell whether something drawn after canvas_cut needed the pixels that are missing there.
 * @param c (const Canvas*)
 * @return (bool)
 */
bool canvas_cut_missed(const Canvas* c) { return c->cut_missed; }

/**
 * Note that the pixels of a layer are looked at.
 * @param c (Canvas*)
 * @param layer (size_t) its index
 * @param r (IRect)
 * @return (void)
 */
void cv_look(Canvas* c, size_t layer, IRect r) {
    if (!layer && !ir_empty(ir_and(c->cut, r)))
        c->cut_missed = true;
}

/**
 * Replace every pixel inside the clip by a colour, transparent ones included.
 * @param c (Canvas*)
 * @param col (Color)
 * @return (void)
 */
void canvas_clear(Canvas* c, Color col) {
    if (cv_sink(c)) {
        const Paint p = paint_color(col);
        canvas_fill_rect(c, canvas_clip_bounds(c), &p);
        return;
    }
    Blit b;
    if (c->sum) {
        sum_fill(c, (DRect){-INFINITY, -INFINITY, INFINITY, INFINITY},
                 sum_bytes(SUM_CLEAR, &col, sizeof col),
                 tone_light(TONE_KEEP, col) ? SUM_LIGHT : 0);
        return;
    }
    if (c->rec) {
        rec_clear(c, col);
        return;
    }
    if (!blit_begin(&b, c, cv_state(c)->clip))
        return;
    b.blend    = BLEND_SRC;
    b.sh.kind  = SH_SOLID;
    b.sh.solid = color_premul(col, 1);
    for (int y = b.clip.y0; y < b.clip.y1; y++)
        blit_run(&b, y, b.clip.x0, b.clip.x1 - b.clip.x0, NULL, 255);
    shader_free(&b.sh);
}

/**
 * Fill a path with a paint, antialiased, by the nonzero or the even-odd rule.
 * @param c (Canvas*)
 * @param p (const Path*)
 * @param evenodd (bool)
 * @param paint (const Paint*)
 * @return (void)
 */
void canvas_fill_path(Canvas* c, const Path* p, bool evenodd, const Paint* paint) {
    Rect r;
    Mat m = cv_state(c)->ctm;
    if (axis_aligned(m) && path_is_rect(p, &r))
        canvas_fill_rect(c, r, paint);
    else
        cv_fill_path(c, p, m, evenodd, paint);
}

/**
 * Stroke a path; the pen is transformed along, and parts outside the clip are culled.
 * @param c (Canvas*)
 * @param p (const Path*)
 * @param s (const Stroke*)
 * @param paint (const Paint*)
 * @return (void)
 */
void canvas_stroke_path(Canvas* c, const Path* p, const Stroke* s, const Paint* paint) {
    Mat m     = cv_state(c)->ctm;
    Rect clip = canvas_clip_bounds(c);
    f32 scale = (f32)mat_max_scale(m);
    if (rect_empty(clip) || !(s->width > 0) || !isfinite(s->width) || !p->pts.n)
        return;
    f32 reach =
        s->width / 2 * MAX(s->join == JOIN_MITER ? s->miter : 1, 1.5f) + 2 / MAX(scale, 1e-6f);
    Rect cull = {clip.x - reach, clip.y - reach, clip.w + 2 * reach, clip.h + 2 * reach};
    f32 x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
    for (size_t i = 0; i < p->pts.n; i++) {
        Point q = p->pts.p[i];
        x0      = MIN(x0, q.x);
        x1      = MAX(x1, q.x);
        y0      = MIN(y0, q.y);
        y1      = MAX(y1, q.y);
    }
    if (x1 < cull.x || y1 < cull.y || x0 > cull.x + cull.w || y0 > cull.y + cull.h)
        return;
    if (cv_sink(c)) {
        sink_stroke(c, p, s, paint);
        return;
    }
    if (c->sum) {
        const f32 how[] = {s->width, s->miter, s->dash_off, s->cap, s->join};
        u64 h           = sum_path(sum_bytes(SUM_STROKE, how, sizeof how), p);
        if (s->dash)
            h = sum_bytes(h, s->dash, (size_t)MAX(s->ndash, 0) * sizeof *s->dash);
        const Rect ink = {x0 - reach, y0 - reach, x1 - x0 + 2 * reach, y1 - y0 + 2 * reach};
        sum_draw(c, drect_out(mat_drect(m, ink)), sum_paint(h, paint),
                 sum_how(c, paint, cv_state(c)->tone));
        return;
    }
    Path out = {0};
    stroke_path_culled(p, s, scale, &cull, &out);
    if (out.verbs.n)
        cv_fill_path(c, &out, m, false, paint);
    path_free(&out);
}

/**
 * Draw the part src (image pixels) of a surface into dst; dst shrinks where src leaves the image.
 * @param c (Canvas*)
 * @param img (const Surface*)
 * @param src (Rect)
 * @param dst (Rect)
 * @param smooth (bool)
 * @return (void)
 */
void canvas_draw_image(Canvas* c, const Surface* img, Rect src, Rect dst, bool smooth) {
    if (!img || rect_empty(src) || rect_empty(dst))
        return;
    Rect all = {0, 0, (f32)img->w, (f32)img->h}, in = rect_intersect(src, all);
    if (rect_empty(in))
        return;
    f32 kx = dst.w / src.w, ky = dst.h / src.h;
    const Rect whole = dst;
    if (in.x != src.x || in.y != src.y || in.w != src.w || in.h != src.h)
        dst =
            (Rect){dst.x + (in.x - src.x) * kx, dst.y + (in.y - src.y) * ky, in.w * kx, in.h * ky};
    State* s = cv_state(c);
    if (cv_sink(c)) {
        if (!ir_empty(ir_and(drect_out(mat_drect(s->ctm, dst)), s->clip)))
            c->sink->image(c->sink->ud, img, in, dst, s->ctm, smooth, s->alpha, s->blend);
        return;
    }
    Mat m     = mat_mul(s->ctm, (Mat){kx, 0, 0, ky, dst.x - in.x * kx, dst.y - in.y * ky});
    bool axis = axis_aligned(s->ctm);
    DRect d   = mat_drect(s->ctm, dst);
    Blit b;
    Path p = {0};
    if (!axis)
        path_rect(&p, dst);
    IRect area     = axis ? drect_out(d) : path_dev_bounds(&p, s->ctm);
    ImageMode mode = {false, false, true, smooth};
    if (c->sum) {
        const f32 how[] = {in.x, in.y, in.w, in.h, dst.x, dst.y, dst.w, dst.h, smooth};
        sum_draw(c, area, sum_surface(sum_bytes(SUM_IMAGE, how, sizeof how), img),
                 SUM_LIGHT | (img->frozen ? 0 : SUM_WHOLE));
    } else if (c->rec)
        rec_image(c, img, src, whole, smooth, area);
    else if (blit_begin(&b, c, area) &&
             shader_init_image(&b.sh, img, in, m, mode, s->alpha, blit_extent(&b))) {
        if (axis)
            blit_drect(&b, d);
        else if (raster_begin(&c->ras, b.clip)) {
            raster_path(&c->ras, &p, s->ctm);
            raster_end(&c->ras, false, blit_run, &b);
        }
        shader_free(&b.sh);
    }
    path_free(&p);
}

/**
 * Return a clear surface for a layer, from the pool when one fits; NULL when too large.
 * @param c (Canvas*)
 * @param w (int)
 * @param h (int)
 * @param cap (size_t*)
 * @return (Surface*)
 */
static Surface* layer_surface(Canvas* c, int w, int h, size_t* cap) {
    size_t need = *cap = (size_t)w * (size_t)h;
    PoolBuf* best      = NULL;
    for (size_t i = 0; i < ARRAY_LEN(c->pool); i++) {
        PoolBuf* b = &c->pool[i];
        if (b->px && b->cap >= need && (!best || b->cap < best->cap))
            best = b;
    }
    if (!best || w > 32767 || h > 32767)
        return surface_new(w, h);
    Surface* s = xcalloc(1, sizeof *s);
    *s         = (Surface){
                .px = best->px, .w = w, .h = h, .stride = w, .owns = true, .mapped = best->mapped};
    *cap  = best->cap;
    *best = (PoolBuf){0};
    return s;
}

/**
 * dirty: the only pixels that may be non-zero. The pool keeps at most 32 M pixels.
 * @param c (Canvas*)
 * @param s (Surface*)
 * @param cap (size_t)
 * @param ox (int)
 * @param oy (int)
 * @param dirty (IRect)
 * @return (void)
 */
static void layer_release(Canvas* c, Surface* s, size_t cap, int ox, int oy, IRect dirty) {
    size_t held   = 0;
    PoolBuf* slot = NULL;
    for (size_t i = 0; i < ARRAY_LEN(c->pool); i++) {
        PoolBuf* b = &c->pool[i];
        held += b->cap;
        if (!slot || b->cap < slot->cap)
            slot = b;
    }
    if (cap <= slot->cap || held - slot->cap + cap > 32u << 20) {
        surface_free(s);
        return;
    }
    if (!ir_empty(dirty))
        for (int y = dirty.y0; y < dirty.y1; y++)
            memset(s->px + (size_t)(y - oy) * (size_t)s->stride + (dirty.x0 - ox), 0,
                   (size_t)(dirty.x1 - dirty.x0) * 4);
    px_free(slot->px, slot->mapped);
    *slot   = (PoolBuf){s->px, cap, s->mapped};
    s->owns = false;
    surface_free(s);
}

/**
 * Start an offscreen group of these user-space bounds, composited by canvas_pop_layer().
 * @param c (Canvas*)
 * @param bounds (Rect)
 * @param opacity (f32)
 * @param blend (Blend)
 * @param f (const Filter*)
 * @param nf (int)
 * @return (void)
 */
void canvas_push_layer(Canvas* c, Rect bounds, f32 opacity, Blend blend, const Filter* f, int nf) {
    nf = f && nf > 0 ? nf : 0;
    if (cv_sink(c)) {
        sink_push(c, bounds, opacity, blend, f, nf);
        return;
    }
    State* s = cv_state(c);
    int ox, oy;
    filter_outset(f, nf, s->ctm, &ox, &oy);
    IRect r = {0, 0, 0, 0}, out = r;
    if (!ir_empty(s->clip) && !rect_empty(bounds) && (opacity > 0 || blend_unbounded(blend))) {
        r = drect_out(mat_drect(s->ctm, bounds));
        if (!ir_empty(r)) {
            r   = ir_and(ir_grow(r, ox, oy), ir_grow(s->clip, ox, oy));
            out = ir_and(r, s->clip);
        }
    }
    Layer l = {.base     = c->states.n,
               .opacity  = (f32)clampd(opacity, 0, 1),
               .blend    = blend,
               .nfilters = nf,
               .out      = out};
    l.light = c->light.n;
    l.reach = ir_grow(cv_layer(c)->reach, ox, oy);
    if (c->sum)
        l.fold = ox || oy ? c->layers.n : cv_layer(c)->fold;
    else if (!ir_empty(out) && !c->rec)
        l.s = layer_surface(c, r.x1 - r.x0, r.y1 - r.y0, &l.cap);
    if (!l.s && !c->sum && (!c->rec || ir_empty(out)))
        r = l.out = (IRect){0, 0, 0, 0};
    l.area = r;
    l.ox   = r.x0;
    l.oy   = r.y0;
    if (nf) {
        l.filters = xreallocarray(NULL, (size_t)nf, sizeof *f);
        memcpy(l.filters, f, (size_t)nf * sizeof *f);
    }
    State ns = {.ctm    = s->ctm,
                .clip   = r,
                .whole  = ir_grow(s->whole, ox, oy),
                .sure   = s->sure,
                .home   = s->home,
                .alpha  = 1,
                .tone   = s->tone,
                .unsure = s->unsure};
    if (c->rec)
        l.op = rec_push(c, bounds, &l);
    vec_push(&c->states, ns);
    vec_push(&c->layers, l);
}

/**
 * Multiply a layer by a mask image stretched over dst, by its luminance or its alpha.
 * @param l (Layer*)
 * @param mask (const Surface*)
 * @param dst (Rect)
 * @param luminance (bool)
 * @param ctm (Mat)
 * @return (void)
 */
static void apply_mask(Layer* l, const Surface* mask, Rect dst, bool luminance, Mat ctm) {
    IRect r = l->dirty;
    if (ir_empty(r))
        return;
    Shader sh = {0};
    Mat m     = mat_mul(ctm, (Mat){dst.w / (f32)mask->w, 0, 0, dst.h / (f32)mask->h, dst.x, dst.y});
    bool ok =
        !rect_empty(dst) && shader_init_image(&sh, mask, (Rect){0, 0, (f32)mask->w, (f32)mask->h},
                                              m, (ImageMode){.smooth = true}, 1, (Extent){r, r});
    for (int y = r.y0; y < r.y1; y++) {
        int n  = r.x1 - r.x0;
        u32* d = l->s->px + (size_t)(y - l->oy) * (size_t)l->s->stride + (r.x0 - l->ox);
        if (!ok) {
            memset(d, 0, (size_t)n * 4);
            continue;
        }
        const u32* p = shader_span(&sh, r.x0, y, n);
        if (luminance)
            for (int x = 0; x < n; x++)
                d[x] = px_scale(d[x], ((p[x] >> 16 & 255) * 13933 + (p[x] >> 8 & 255) * 46871 +
                                       (p[x] & 255) * 4732 + 32768) >>
                                          16);
        else
            for (int x = 0; x < n; x++)
                d[x] = px_scale(d[x], p[x] >> 24);
    }
    shader_free(&sh);
}

/**
 * Run the filters of a layer over what it holds.
 * @param c (const Canvas*)
 * @param l (Layer*)
 * @param ctm (Mat)
 * @return (void)
 */
static void filter_layer(const Canvas* c, Layer* l, Mat ctm) {
    IRect dirty = ir_move(l->dirty, c->ax, c->ay);
    filter_surface(l->s, l->ox + c->ax, l->oy + c->ay, &dirty, ir_move(l->out, c->ax, c->ay),
                   l->filters, l->nfilters, ctm);
    l->dirty = ir_move(dirty, -c->ax, -c->ay);
}

/**
 * Filter, mask (NULL is none) and composite the top layer, undoing its state changes.
 * @param c (Canvas*)
 * @param mask (const Surface*)
 * @param mask_dst (Rect)
 * @param luminance (bool)
 * @return (void)
 */
void canvas_pop_layer_masked(Canvas* c, const Surface* mask, Rect mask_dst, bool luminance) {
    if (c->layers.n < 2)
        return;
    if (cv_sink(c)) {
        sink_pop(c, mask, mask_dst, luminance);
        return;
    }
    if (c->rec)
        rec_pop(c, mask, mask_dst, luminance);
    Layer l = *cv_layer(c);
    while (c->states.n > l.base)
        pop_state(c);
    c->layers.n--;
    if (l.blend != BLEND_SRC_OVER)
        cv_look(c, c->layers.n - 1, l.out);
    if (c->sum) {
        const u64 h =
            sum_bytes(sum_bytes(SUM_LAYER, &l.sum, sizeof l.sum), &l.opacity, sizeof l.opacity);
        sum_layer(c, &l,
                  mask ? sum_surface(sum_bytes(h, &mask_dst, sizeof mask_dst) + luminance, mask)
                       : h,
                  mask != NULL);
    } else if (c->rec) {
        cv_layer(c)->dirty = ir_or(cv_layer(c)->dirty, l.out);
        light_note(c, l.out, light_layer(c, &l) ? SUM_LIGHT : 0);
    }
    if (l.s) {
        Mat ctm = cv_state(c)->ctm;
        if (c->layers.n == c->detour)
            ctm = mat_mul((Mat){c->detour_scale, 0, 0, c->detour_scale, 0, 0}, ctm);
        if (l.nfilters)
            filter_layer(c, &l, ctm);
        if (mask)
            apply_mask(&l, mask, mask_dst, luminance, ctm);
        Blit b;
        if (c->layers.n == c->detour)
            sink_landed(c, &l);
        else if (blit_begin(&b, c, blend_unbounded(l.blend) ? l.out : ir_and(l.dirty, l.out))) {
            b.blend = l.blend;
            shader_init_copy(&b.sh, l.s, l.ox, l.oy, l.opacity);
            for (int y = b.clip.y0; y < b.clip.y1; y++)
                blit_run(&b, y, b.clip.x0, b.clip.x1 - b.clip.x0, NULL, 255);
            shader_free(&b.sh);
        }
        layer_release(c, l.s, l.cap, l.ox, l.oy, l.dirty);
    }
    if (c->layers.n == c->detour)
        c->detour = 0;
    free(l.filters);
}

/**
 * Return the device pixels that the top layer has touched so far.
 * @param c (const Canvas*)
 * @return (Rect)
 */
Rect canvas_layer_drawn(const Canvas* c) {
    IRect d = vec_last(&c->layers).dirty;
    if (c->layers.n < 2 || ir_empty(d))
        return (Rect){0};
    return (Rect){(f32)d.x0, (f32)d.y0, (f32)(d.x1 - d.x0), (f32)(d.y1 - d.y0)};
}

/**
 * Composite the top layer so far through a mask, NULL for none, and go on with an empty one.
 * @param c (Canvas*)
 * @param mask (const Surface*)
 * @param mask_dst (Rect)
 * @param next (Blend)
 * @return (void)
 */
void canvas_flush_layer(Canvas* c, const Surface* mask, Rect mask_dst, Blend next) {
    if (c->layers.n < 2 || c->rec || c->sum)
        return;
    Layer* l = &vec_last(&c->layers);
    if (l->s && !ir_empty(l->dirty)) {
        if (mask)
            apply_mask(l, mask, mask_dst, false, MAT_ID);
        size_t states = c->states.n;
        c->states.n   = l->base;
        c->layers.n--;
        Blit b;
        if (blit_begin(&b, c, ir_and(l->dirty, l->out))) {
            b.blend = l->blend;
            shader_init_copy(&b.sh, l->s, l->ox, l->oy, l->opacity);
            for (int y = b.clip.y0; y < b.clip.y1; y++)
                blit_run(&b, y, b.clip.x0, b.clip.x1 - b.clip.x0, NULL, 255);
            shader_free(&b.sh);
        }
        c->layers.n++;
        c->states.n = states;
        for (int y = l->dirty.y0; y < l->dirty.y1; y++)
            memset(l->s->px + (size_t)(y - l->oy) * (size_t)l->s->stride + (l->dirty.x0 - l->ox), 0,
                   (size_t)(l->dirty.x1 - l->dirty.x0) * 4);
        l->dirty = (IRect){0, 0, 0, 0};
    }
    l->blend = next;
}

/**
 * Apply the filters of the top layer and composite it onto the layer below.
 * @param c (Canvas*)
 * @return (void)
 */
void canvas_pop_layer(Canvas* c) { canvas_pop_layer_masked(c, NULL, (Rect){0, 0, 0, 0}, false); }
