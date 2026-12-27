#include "internal.h"

/**
 * Return the colour a shadow gets in the present tone.
 * @param c (const Canvas*)
 * @param col (Color)
 * @return (Color)
 */
static Color shade(const Canvas* c, Color col) {
    return cv_state(c)->tone > TONE_KEEP ? tone_color(TONE_GROUND, col) : col;
}

/**
 * Start a blit of one colour over area; false when nothing would change.
 * @param b (Blit*)
 * @param c (Canvas*)
 * @param area (IRect)
 * @param col (Color)
 * @return (bool)
 */
static bool solid_blit(Blit* b, Canvas* c, IRect area, Color col) {
    u32 px = color_premul(col, cv_state(c)->alpha);
    if ((!px && !blend_unbounded(cv_state(c)->blend)) || !blit_begin(b, c, area))
        return false;
    b->sh.kind  = SH_SOLID;
    b->sh.solid = px;
    return true;
}

/**
 * m covers its own rectangle; for inset shadows everything outside it is solid.
 * @param c (Canvas*)
 * @param m (const A8*)
 * @param col (Color)
 * @param inset (bool)
 * @return (void)
 */
static void draw_mask(Canvas* c, const A8* m, Color col, bool inset) {
    IRect r = {m->ox, m->oy, m->ox + m->w, m->oy + m->h};
    Blit b;
    if (!solid_blit(&b, c, inset ? cv_state(c)->clip : r, col))
        return;
    int x0 = b.clip.x0, x1 = b.clip.x1;
    for (int y = b.clip.y0; y < b.clip.y1; y++) {
        if (y < r.y0 || y >= r.y1) {
            blit_clipped(&b, y, x0, x1 - x0, 255);
            continue;
        }
        if (inset) {
            if (r.x0 > x0)
                blit_clipped(&b, y, x0, r.x0 - x0, 255);
            if (r.x1 < x1)
                blit_clipped(&b, y, r.x1, x1 - r.x1, 255);
        }
        blit_mask(&b, y, r.x0, m->w, m->p + (size_t)(y - m->oy) * (size_t)m->stride);
    }
    shader_free(&b.sh);
}

/**
 * Rasterize what of a shape can reach the pixels of area and blur it.
 * @param c (Canvas*)
 * @param p (const Path*)
 * @param m (Mat)
 * @param sx (f32)
 * @param sy (f32)
 * @param inset (bool) turn the coverage round
 * @param area (IRect)
 * @return (A8) empty when nothing does; the caller frees the pixels
 */
static A8 general_mask(Canvas* c, const Path* p, Mat m, f32 sx, f32 sy, bool inset, IRect area) {
    int ex = blur_extent(sx), ey = blur_extent(sy);
    IRect r = ir_and(ir_grow(path_dev_bounds(p, m), ex, ey), ir_grow(area, ex, ey));
    A8 a    = {.w = r.x1 - r.x0, .h = r.y1 - r.y0, .stride = r.x1 - r.x0, .ox = r.x0, .oy = r.y0};
    if (ir_empty(r) || (i64)a.w * a.h > 1 << 29)
        return (A8){.ox = r.x0, .oy = r.y0};
    a.p = xcalloc((size_t)a.w, (size_t)a.h);
    if (raster_begin(&c->ras, r)) {
        raster_path(&c->ras, p, m);
        raster_end(&c->ras, false, a8_sink, &a);
    }
    blur_a8(a.p, a.stride, r, area, sx, sy);
    if (inset)
        for (size_t i = 0; i < (size_t)a.w * (size_t)a.h; i++)
            a.p[i] = (u8)(255 - a.p[i]);
    return a;
}

/**
 * Draw the shadow of any shape under any transform, from a mask of all that is seen of it.
 * @param c (Canvas*)
 * @param p (const Path*)
 * @param m (Mat)
 * @param sx (f32)
 * @param sy (f32)
 * @param col (Color)
 * @param inset (bool)
 * @return (void)
 */
static void shadow_general(Canvas* c, const Path* p, Mat m, f32 sx, f32 sy, Color col, bool inset) {
    SharedMask* z = c->shared;
    A8 a;
    if (z) {
        pthread_mutex_lock(&z->lock);
        if (!z->ready)
            z->a = general_mask(c, p, m, sx, sy, inset, z->area);
        z->ready = true;
        a        = z->a;
        pthread_mutex_unlock(&z->lock);
    } else
        a = general_mask(c, p, m, sx, sy, inset, cv_state(c)->clip);
    if (a.p || inset)
        draw_mask(c, &a, col, inset);
    if (!z)
        free(a.p);
}

typedef struct Axis {
    int d0, n, split, extra;
    f64 lo, hi;
} Axis;

/**
 * Lay out one axis of the nine-patch for a box a..b with corner radii r0, r1 and blur reach ext.
 * @param a (f64)
 * @param b (f64)
 * @param r0 (f64)
 * @param r1 (f64)
 * @param ext (int)
 * @return (Axis)
 */
static Axis patch_axis(f64 a, f64 b, f64 r0, f64 r1, int ext) {
    int e  = ext + 2;
    Axis x = {.d0 = floor_i(a) - e};
    int l = ceil_i(a + r0) + e, r = floor_i(b - r1) - e;
    x.split = l - x.d0;
    x.extra = MAX(r - l - 1, 0);
    x.n     = ceil_i(b) + e - x.d0 - x.extra;
    if (x.split >= x.n)
        x.split = x.n - 1;
    x.lo = a - x.d0;
    x.hi = b - x.d0 - x.extra;
    return x;
}

/**
 * Pixel-averaged blurred step pair; the pixel box adds 1/12 of variance.
 * @param x (const Axis*)
 * @param sigma (f32)
 * @param o (f32*)
 * @return (void)
 */
static void profile(const Axis* x, f32 sigma, f32* o) {
    f64 k = 1 / sqrt(2 * ((f64)sigma * sigma + 1.0 / 12));
    for (int i = 0; i < x->n; i++)
        o[i] = (f32)(0.5 * (erf((i + 0.5 - x->lo) * k) - erf((i + 0.5 - x->hi) * k)));
}

typedef struct PatchKey {
    f64 x0, x1, y0, y1;
    f32 q[8], sx, sy;
} PatchKey;

typedef struct Patch {
    PatchKey k;
    u8* p;
    u64 used;
    int refs;
} Patch;

static struct {
    pthread_mutex_t lock;
    Patch v[16];
    u64 clock;
} patches = {.lock = PTHREAD_MUTEX_INITIALIZER};

/**
 * Render the blurred coverage of a nine-patch into a new buffer the caller frees.
 * @param c (Canvas*)
 * @param X (const Axis*)
 * @param Y (const Axis*)
 * @param q (const f32[8])
 * @param round (bool)
 * @param sx (f32)
 * @param sy (f32)
 * @return (u8*)
 */
static u8* patch_render(Canvas* c, const Axis* X, const Axis* Y, const f32 q[8], bool round, f32 sx,
                        f32 sy) {
    A8 a = {.w = X->n, .h = Y->n, .stride = X->n};
    a.p  = xcalloc((size_t)a.w, (size_t)a.h);
    if (round) {
        Path p          = {0};
        Raster* ras     = &c->ras;
        const IRect all = {0, 0, a.w, a.h};
        path_rrect(&p, (Rect){(f32)X->lo, (f32)Y->lo, (f32)(X->hi - X->lo), (f32)(Y->hi - Y->lo)},
                   q);
        if (raster_begin(ras, all)) {
            raster_path(ras, &p, MAT_ID);
            raster_end(ras, false, a8_sink, &a);
        }
        path_free(&p);
        blur_a8(a.p, a.stride, all, all, sx, sy);
    } else {
        f32 *px = xreallocarray(NULL, (size_t)X->n + (size_t)Y->n, sizeof(f32)), *py = px + X->n;
        profile(X, sx, px);
        profile(Y, sy, py);
        for (int y = 0; y < a.h; y++)
            for (int x = 0; x < a.w; x++)
                a.p[(size_t)y * (size_t)a.w + (size_t)x] = (u8)(px[x] * py[y] * 255 + 0.5f);
        free(px);
    }
    return a.p;
}

/**
 * Find or render a nine-patch. One that is not to be cached is given in own, for the caller to
 * free; the others are held until patch_done().
 * @param c (Canvas*)
 * @param X (const Axis*)
 * @param Y (const Axis*)
 * @param key (const PatchKey*)
 * @param round (bool)
 * @param own (u8**)
 * @return (Patch*)
 */
static Patch* patch_get(Canvas* c, const Axis* X, const Axis* Y, const PatchKey* key, bool round,
                        u8** own) {
    Patch* slot = NULL;
    pthread_mutex_lock(&patches.lock);
    for (size_t i = 0; i < ARRAY_LEN(patches.v); i++) {
        Patch* e = &patches.v[i];
        if (e->p && !memcmp(&e->k, key, sizeof *key)) {
            slot = e;
            break;
        }
        if (!e->refs && (!slot || e->used < slot->used))
            slot = e;
    }
    if (!slot || !slot->p || memcmp(&slot->k, key, sizeof *key)) {
        u8* p = patch_render(c, X, Y, key->q, round, key->sx, key->sy);
        if (!slot || (i64)X->n * Y->n > 1 << 20) {
            *own = p;
            slot = NULL;
        } else {
            free(slot->p);
            *slot = (Patch){.k = *key, .p = p};
        }
    }
    if (slot) {
        slot->used = ++patches.clock;
        slot->refs++;
    }
    pthread_mutex_unlock(&patches.lock);
    return slot;
}

/**
 * Let go of a nine-patch from patch_get(); NULL is allowed.
 * @param p (Patch*)
 * @return (void)
 */
static void patch_done(Patch* p) {
    if (!p)
        return;
    pthread_mutex_lock(&patches.lock);
    p->refs--;
    pthread_mutex_unlock(&patches.lock);
}

/**
 * Draw an upright shadow from a cached nine-patch of its blurred corners.
 * @param c (Canvas*)
 * @param d (DRect)
 * @param q (const f32[8])
 * @param round (bool)
 * @param sx (f32)
 * @param sy (f32)
 * @param col (Color)
 * @param inset (bool)
 * @return (void)
 */
static void shadow_patch(Canvas* c, DRect d, const f32 q[8], bool round, f32 sx, f32 sy, Color col,
                         bool inset) {
    int ex    = round ? blur_extent(sx) : (int)ceilf(sx * 4),
        ey    = round ? blur_extent(sy) : (int)ceilf(sy * 4);
    Axis X    = patch_axis(d.x0, d.x1, MAX(q[0], q[6]), MAX(q[2], q[4]), ex),
         Y    = patch_axis(d.y0, d.y1, MAX(q[1], q[3]), MAX(q[5], q[7]), ey);
    IRect all = {X.d0, Y.d0, X.d0 + X.n + X.extra, Y.d0 + Y.n + Y.extra};
    if (!inset && ir_empty(ir_and(all, cv_state(c)->clip)))
        return;
    const PatchKey key = {X.lo, X.hi, Y.lo, Y.hi, {q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7]},
                          sx,   sy};
    u8* own            = NULL;
    Patch* slot        = patch_get(c, &X, &Y, &key, round, &own);
    const u8* patch    = slot ? slot->p : own;
    u8* inv            = inset ? xmalloc((size_t)X.n) : NULL;
    int xe = X.d0 + X.n + X.extra, ye = Y.d0 + Y.n + Y.extra, sp = X.split;
    Blit b;
    if (solid_blit(&b, c, inset ? cv_state(c)->clip : (IRect){X.d0, Y.d0, xe, ye}, col)) {
        int x0 = b.clip.x0, x1 = b.clip.x1;
        for (int y = b.clip.y0; y < b.clip.y1; y++) {
            if (y < Y.d0 || y >= ye) {
                blit_clipped(&b, y, x0, x1 - x0, 255);
                continue;
            }
            int v         = y - Y.d0;
            v             = v < Y.split ? v : v < Y.split + Y.extra ? Y.split : v - Y.extra;
            const u8* row = patch + (size_t)v * (size_t)X.n;
            if (inset) {
                for (int i = 0; i < X.n; i++)
                    inv[i] = (u8)(255 - row[i]);
                row = inv;
            }
            if (inset && X.d0 > x0)
                blit_clipped(&b, y, x0, X.d0 - x0, 255);
            blit_mask(&b, y, X.d0, sp, row);
            blit_clipped(&b, y, X.d0 + sp, X.extra, row[sp]);
            blit_mask(&b, y, X.d0 + sp + X.extra, X.n - sp, row + sp);
            if (inset && xe < x1)
                blit_clipped(&b, y, xe, x1 - xe, 255);
        }
        shader_free(&b.sh);
    }
    patch_done(slot);
    free(own);
    free(inv);
}

/**
 * The same for any outline: costs a mask of its bounds.
 * @param c (Canvas*)
 * @param shape (const Path*)
 * @param sigma (f32)
 * @param col (Color)
 * @param hole (const Path*)
 * @param inset (bool)
 * @return (void)
 */
void canvas_draw_path_shadow(Canvas* c, const Path* shape, f32 sigma, Color col, const Path* hole,
                             bool inset) {
    if (cv_sink(c)) {
        sink_shadow(c, shape, sigma, col, hole, inset);
        return;
    }
    const Mat m = cv_state(c)->ctm;
    col         = shade(c, col);
    f32 sx, sy;
    filter_sigma(m, sigma, sigma, &sx, &sy);
    const IRect reach =
        ir_grow(path_dev_bounds(shape, m), blur_extent(sx) + 2, blur_extent(sy) + 2);
    if (c->sum) {
        const f32 how[] = {sigma, col.r, col.g, col.b, col.a, inset};
        sum_draw(c, inset ? cv_state(c)->clip : reach,
                 sum_path(sum_path(sum_bytes(SUM_PATH_SHADOW, how, sizeof how), shape), hole),
                 tone_light(TONE_KEEP, col) ? SUM_LIGHT : 0);
        return;
    }
    if (c->rec) {
        rec_shadow(
            c,
            &(ShadowArgs){.shape = shape, .hole = hole, .sigma = sigma, .col = col, .inset = inset},
            inset ? cv_state(c)->clip : reach);
        return;
    }
    canvas_save(c);
    canvas_retone(c, TONE_KEEP);
    State* s = cv_state(c);
    if (!inset)
        s->clip = ir_and(s->clip, reach);
    if (!ir_empty(s->clip) && hole)
        cv_clip_path(c, hole, m, false, true);
    if (!ir_empty(cv_state(c)->clip))
        shadow_general(c, shape, m, sx, sy, col, inset);
    canvas_restore(c);
}

/**
 * Fill a shape, or all of the clip around it, with one colour.
 * @param c (Canvas*)
 * @param p (const Path*)
 * @param col (Color)
 * @param inset (bool)
 * @return (void)
 */
static void sharp_shadow(Canvas* c, const Path* p, Color col, bool inset) {
    const State* s = cv_state(c);
    Path o         = {0};
    path_append(&o, p, s->ctm);
    if (inset)
        path_rect(&o,
                  (Rect){(f32)s->clip.x0 - 1, (f32)s->clip.y0 - 1,
                         (f32)(s->clip.x1 - s->clip.x0) + 2, (f32)(s->clip.y1 - s->clip.y0) + 2});
    Paint paint = paint_color(col);
    cv_fill_path(c, &o, MAT_ID, inset, &paint);
    path_free(&o);
}

/**
 * Draw the shadow of a rounded rect inside the clip: sharp, from a small patch or from a full mask.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param q (const f32[8]) its radii
 * @param round (bool) whether it has any
 * @param sx (f32) of the blur, in pixels
 * @param sy (f32)
 * @param col (Color)
 * @param inset (bool)
 * @return (void)
 */
static void rect_shadow(Canvas* c, Rect r, const f32 q[8], bool round, f32 sx, f32 sy, Color col,
                        bool inset) {
    const Mat m   = cv_state(c)->ctm;
    const DRect d = mat_drect(m, r);
    const int ex = blur_extent(sx), ey = blur_extent(sy);
    Path p = {0};
    f32 k[8];
    for (int i = 0; i < 8; i++)
        k[i] = q[i] * (i & 1 ? m.d : m.a);
    const bool upright = m.b == 0 && m.c == 0 && m.a > 0 && m.d > 0 && fabs(d.x0) < 1e8 &&
                         fabs(d.y0) < 1e8 && fabs(d.x1) < 1e8 && fabs(d.y1) < 1e8;
    const f64 cells = (MAX(k[0], k[6]) + MAX(k[2], k[4]) + 4.0 * ex + 16) *
                      (MAX(k[1], k[3]) + MAX(k[5], k[7]) + 4.0 * ey + 16);
    if (ex == 0 && ey == 0) {
        path_rrect(&p, r, q);
        sharp_shadow(c, &p, col, inset);
    } else if (upright && cells < 5e7)
        shadow_patch(c, d, k, round, sx, sy, col, inset);
    else {
        path_rrect(&p, r, q);
        shadow_general(c, &p, m, sx, sy, col, inset);
    }
    path_free(&p);
}

/**
 * Draw the blurred shadow of a rounded rect, outside hole if given; inset fills around it.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param radii (const f32[8])
 * @param sigma (f32)
 * @param col (Color)
 * @param hole (const Path*)
 * @param inset (bool)
 * @return (void)
 */
void canvas_draw_shadow(Canvas* c, Rect r, const f32 radii[8], f32 sigma, Color col,
                        const Path* hole, bool inset) {
    Mat m = cv_state(c)->ctm;
    if (!inset && rect_empty(r))
        return;
    if (!(r.w > 0))
        r.w = 0;
    if (!(r.h > 0))
        r.h = 0;
    f32 q[8], sx, sy;
    bool round = rrect_radii(r, radii, q);
    if (cv_sink(c)) {
        Path shape = {0};
        path_rrect(&shape, r, q);
        sink_shadow(c, &shape, sigma, col, hole, inset);
        path_free(&shape);
        return;
    }
    col = shade(c, col);
    filter_sigma(m, sigma, sigma, &sx, &sy);
    int ex = blur_extent(sx), ey = blur_extent(sy);
    DRect d = mat_drect(m, r);
    IRect reach =
        ir_grow((IRect){floor_i(d.x0), floor_i(d.y0), ceil_i(d.x1), ceil_i(d.y1)}, ex + 2, ey + 2);
    if (c->sum) {
        const f32 how[] = {sigma, col.r, col.g, col.b, col.a, inset, r.x, r.y, r.w, r.h};
        const u64 h     = sum_bytes(sum_bytes(SUM_SHADOW, how, sizeof how), q, round * sizeof q);
        sum_draw(c, inset ? cv_state(c)->clip : reach, sum_path(h, hole),
                 tone_light(TONE_KEEP, col) ? SUM_LIGHT : 0);
        return;
    }
    if (c->rec) {
        ShadowArgs a = {.r = r, .hole = hole, .sigma = sigma, .col = col, .inset = inset};
        if (radii)
            memcpy(a.radii, radii, sizeof a.radii);
        rec_shadow(c, &a, inset ? cv_state(c)->clip : reach);
        return;
    }
    canvas_save(c);
    canvas_retone(c, TONE_KEEP);
    State* s = cv_state(c);
    if (!inset)
        s->clip = ir_and(s->clip, reach);
    if (!ir_empty(s->clip) && hole)
        cv_clip_path(c, hole, m, false, true);
    if (!ir_empty(cv_state(c)->clip))
        rect_shadow(c, r, q, round, sx, sy, col, inset);
    canvas_restore(c);
}
