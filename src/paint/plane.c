#include "internal.h"

enum { KEPT_BYTES = 96 << 20, MISSES = 3, RECENT = 256, MAX_SIDE = 4096, COARSER = 3 };

#define UNSEEN_MS 1000.0
#define FRAME 100.0

typedef struct Kept {
    Surface* s;
    u64 key;
    const Box* b;
    f64 used;
} Kept;

typedef struct Known {
    const Box* b;
    int misses;
    int level;
    f64 seen;
} Known;

static struct {
    VEC(Kept) v;
    size_t bytes;
    Known known[RECENT];
} g_kept;

/**
 * Return the size of a picture in memory.
 * @param s (const Surface*)
 * @return (size_t)
 */
static size_t bytes_of(const Surface* s) { return (size_t)s->stride * (size_t)s->h * 4; }

/**
 * Forget the picture at i.
 * @param i (size_t)
 * @return (void)
 */
static void forget(size_t i) {
    g_kept.bytes -= bytes_of(g_kept.v.p[i].s);
    surface_free(g_kept.v.p[i].s);
    vec_remove(&g_kept.v, i);
}

/**
 * Forget the pictures that no scene has shown for a while.
 * @param now (f64) INFINITY: all of them
 * @return (void)
 */
void paint_trim(f64 now) {
    for (size_t i = g_kept.v.n; i-- > 0;)
        if (now - g_kept.v.p[i].used > UNSEEN_MS)
            forget(i);
    if (!g_kept.v.n)
        vec_free(&g_kept.v);
}

/**
 * Paint a layer flat, with nothing of the page around it.
 * @param p (const Painter*) of the page
 * @param l (const Layer*)
 * @param c (Canvas*)
 * @param base (Mat) from the space of its box to the canvas
 * @param inside (Rect) px of the canvas; the rest stays empty
 * @return (void)
 */
static void flat(const Painter* p, const Layer* l, Canvas* c, Mat base, Rect inside) {
    Painter in = *p;
    in.c       = c;
    in.base    = base;
    in.root    = l->q->b;
    in.plane   = l;
    memset(&in.glyphs, 0, sizeof in.glyphs);
    memset(&in.clusters, 0, sizeof in.clusters);
    in.ink = NULL;
    canvas_set_tone(c, canvas_tone(p->c));
    canvas_clip_rect(c, inside);
    pt_plane_layer(&in, l);
    canvas_free(c);
    vec_free(&in.glyphs);
    vec_free(&in.clusters);
    free(in.ink);
}

/**
 * Return what is known of the plane of a box, nothing if it was not seen lately.
 * @param b (const Box*)
 * @param now (f64)
 * @return (Known*)
 */
static Known* known(const Box* b, f64 now) {
    Known* k = &g_kept.known[((uintptr_t)b >> 4) % RECENT];
    if (k->b != b || now - k->seen > UNSEEN_MS)
        *k = (Known){.b = b, .level = INT32_MIN};
    k->seen = now;
    return k;
}

/**
 * Return how fine the picture of a plane should be. One that is a little too fine is left so: the
 * plane comes nearer again, and a new picture takes longer.
 * @param b (const Box*)
 * @param need (int) quarters of an octave
 * @return (int)
 */
int pt_plane_level(const Box* b, int need) {
    Known* k = known(b, now_ms());
    if (need > k->level || need < k->level - COARSER)
        k->level = need;
    return k->level;
}

/**
 * Find a picture by what is on it.
 * @param key (u64)
 * @param w (int)
 * @param h (int)
 * @return (Kept*) or NULL
 */
static Kept* find(u64 key, int w, int h) {
    for (size_t i = 0; i < g_kept.v.n; i++)
        if (g_kept.v.p[i].key == key && g_kept.v.p[i].s->w == w && g_kept.v.p[i].s->h == h)
            return &g_kept.v.p[i];
    return NULL;
}

/**
 * Make room for a new picture of a box, whose others are of no more use, among those that this
 * frame does not show.
 * @param b (const Box*)
 * @param size (size_t)
 * @param now (f64)
 * @return (bool) false when there is none
 */
static bool make_room(const Box* b, size_t size, f64 now) {
    for (size_t i = g_kept.v.n; i-- > 0;)
        if (g_kept.v.p[i].b == b)
            forget(i);
    for (size_t i = 0; i < g_kept.v.n && g_kept.bytes + size > KEPT_BYTES;)
        if (now - g_kept.v.p[i].used > FRAME)
            forget(i);
        else
            i++;
    return g_kept.bytes + size <= KEPT_BYTES;
}

/**
 * Get the flat picture of a layer, with an empty border of one pixel.
 * @param p (const Painter*)
 * @param l (const Layer*)
 * @param base (Mat)
 * @param w (int) of the picture, px
 * @param h (int)
 * @param whole (bool) it is all of the layer, not only what is in sight now
 * @param out (PlanePicture*) what it is, and whether the caller has to free it
 * @return (bool) false when there is no memory for it
 */
bool pt_plane_picture(const Painter* p, const Layer* l, Mat base, int w, int h, bool whole,
                      PlanePicture* out) {
    const Rect inside = {1, 1, (f32)(w - 2), (f32)(h - 2)};
    const f64 now     = now_ms();
    *out              = (PlanePicture){0};
    if (whole || canvas_notes(p->c)) {
        CanvasSum sum = {0};
        flat(p, l, canvas_new_sum(&sum, w, h), base, inside);
        out->key = canvas_sum_key(&sum);
        canvas_sum_free(&sum);
        if (canvas_notes(p->c))
            return true;
    }
    paint_trim(now);
    Kept* k         = whole ? find(out->key, w, h) : NULL;
    Known* plane    = known(l->q->b, now);
    plane->misses   = k ? 0 : plane->misses + 1;
    const bool keep = whole && plane->misses <= MISSES;
    if (k) {
        k->used = now;
        out->s  = k->s;
        return true;
    }
    Surface* s = surface_new(w, h);
    if (!s)
        return false;
    flat(p, l, canvas_new(s), base, inside);
    out->s   = s;
    out->own = !keep || !make_room(l->q->b, bytes_of(s), now);
    if (!out->own) {
        vec_push(&g_kept.v, (Kept){s, out->key, l->q->b, now});
        g_kept.bytes += bytes_of(s);
    }
    return true;
}

/**
 * Tell whether a picture of a whole layer can be kept.
 * @param w (f64) px
 * @param h (f64)
 * @return (bool)
 */
bool pt_plane_fits(f64 w, f64 h) { return w < MAX_SIDE && h < MAX_SIDE; }
