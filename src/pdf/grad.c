#include "internal.h"

#define SPLIT 8

typedef struct Piece {
    f32 a, b;
    Color ca, cb;
} Piece;

typedef struct Pieces {
    VEC(Piece) v;
    bool clear;
} Pieces;

/**
 * Mix two colours as a gradient does: premultiplied. Where nothing is to be seen the colour is that
 * of the neighbour.
 * @param a (Color)
 * @param b (Color)
 * @param t (f32)
 * @return (Color)
 */
static Color mix(Color a, Color b, f32 t) {
    const f32 al = a.a + (b.a - a.a) * t;
    if (!(al > 0))
        return (Color){t < 0.5f ? b.r : a.r, t < 0.5f ? b.g : a.g, t < 0.5f ? b.b : a.b, 0};
    const f32 wa = a.a * (1 - t) / al, wb = b.a * t / al;
    return (Color){a.r * wa + b.r * wb, a.g * wa + b.g * wb, a.b * wa + b.b * wb, al};
}

/**
 * Add the part of a step that lies between lo and hi.
 * @param p (Pieces*)
 * @param s (const GradStop*) the first of the two
 * @param lo (f32)
 * @param hi (f32)
 * @return (void)
 */
static void add_step(Pieces* p, const GradStop* s, f32 lo, f32 hi) {
    const f32 a = MAX(s[0].pos, lo), b = MIN(s[1].pos, hi), w = s[1].pos - s[0].pos;
    if (!(b - a > 1e-6f))
        return;
    const Color x = s[0].c, y = s[1].c;
    const bool turns = x.a != y.a && x.a > 0 && y.a > 0 && (x.r != y.r || x.g != y.g || x.b != y.b);
    const int n      = turns ? SPLIT : 1;
    for (int i = 0; i < n; i++) {
        Piece q = {a + (b - a) * (f32)i / (f32)n, a + (b - a) * (f32)(i + 1) / (f32)n, x, y};
        q.ca    = mix(x, y, (q.a - s[0].pos) / w);
        q.cb    = mix(x, y, (q.b - s[0].pos) / w);
        if (x.a == 0 || y.a == 0) {
            const Color seen = x.a > 0 ? x : y;
            q.ca             = (Color){seen.r, seen.g, seen.b, q.ca.a};
            q.cb             = (Color){seen.r, seen.g, seen.b, q.cb.a};
        }
        vec_push(&p->v, q);
    }
}

/**
 * Collect the pieces of a gradient from lo to hi, without gaps.
 * @param paint (const Paint*)
 * @param lo (f32)
 * @param hi (f32)
 * @return (Pieces) to be freed
 */
static Pieces pieces_of(const Paint* paint, f32 lo, f32 hi) {
    Pieces p          = {0};
    const GradStop* s = paint->stops;
    const int n       = paint->nstops;
    if (s[0].pos > lo)
        vec_push(&p.v, (Piece){lo, MIN(s[0].pos, hi), s[0].c, s[0].c});
    for (int i = 0; i + 1 < n; i++)
        add_step(&p, &s[i], lo, hi);
    if (s[n - 1].pos < hi)
        vec_push(&p.v, (Piece){MAX(s[n - 1].pos, lo), hi, s[n - 1].c, s[n - 1].c});
    if (!p.v.n)
        vec_push(&p.v, (Piece){lo, hi, s[n - 1].c, s[n - 1].c});
    for (size_t i = 0; i < p.v.n; i++)
        p.clear |= p.v.p[i].ca.a < 1 || p.v.p[i].cb.a < 1;
    return p;
}

/**
 * Append a colour, or its alpha.
 * @param b (Buf*)
 * @param c (Color)
 * @param alpha (bool)
 * @return (void)
 */
static void put_color(Buf* b, Color c, bool alpha) {
    buf_putc(b, '[');
    if (alpha)
        put_fine(b, CLAMP(c.a, 0.f, 1.f));
    else {
        put_fine(b, CLAMP(c.r, 0.f, 1.f));
        put_fine(b, CLAMP(c.g, 0.f, 1.f));
        put_fine(b, CLAMP(c.b, 0.f, 1.f));
    }
    buf_putc(b, ']');
}

/**
 * Write the shading of a gradient.
 * @param d (PdfDoc*)
 * @param paint (const Paint*)
 * @param p (const Pieces*)
 * @param alpha (bool) of its alpha, as grey
 * @return (int)
 */
static int shading(PdfDoc* d, const Paint* paint, const Pieces* p, bool alpha) {
    const int n  = obj_new(d);
    const f32 lo = p->v.p[0].a, hi = vec_last(&p->v).b;
    const f32 dx = paint->p1.x - paint->p0.x, dy = paint->p1.y - paint->p0.y,
              dr    = paint->r1 - paint->r0;
    const bool ring = paint->kind == PAINT_RADIAL;
    Buf b           = {0};
    buf_printf(&b, "<</ShadingType %d/ColorSpace/Device%s/Extend[true true]/Coords[", ring ? 3 : 2,
               alpha ? "Gray" : "RGB");
    for (int i = 0; i < 2; i++) {
        const f32 t = i ? hi : lo;
        put_fine(&b, paint->p0.x + dx * t);
        put_fine(&b, paint->p0.y + dy * t);
        if (ring)
            put_fine(&b, MAX(paint->r0 + dr * t, 0.f));
    }
    buf_puts(&b, S("]/Domain["));
    put_fine(&b, lo);
    put_fine(&b, hi);
    buf_puts(&b, S("]/Function<</FunctionType 3/Domain["));
    put_fine(&b, lo);
    put_fine(&b, hi);
    buf_puts(&b, S("]/Bounds["));
    for (size_t i = 1; i < p->v.n; i++)
        put_fine(&b, p->v.p[i].a);
    buf_puts(&b, S("]/Encode["));
    for (size_t i = 0; i < p->v.n; i++)
        buf_puts(&b, S("0 1 "));
    buf_puts(&b, S("]/Functions["));
    for (size_t i = 0; i < p->v.n; i++) {
        buf_puts(&b, S("<</FunctionType 2/Domain[0 1]/N 1/C0"));
        put_color(&b, p->v.p[i].ca, alpha);
        buf_puts(&b, S("/C1"));
        put_color(&b, p->v.p[i].cb, alpha);
        buf_puts(&b, S(">>"));
    }
    buf_puts(&b, S("]>>>>"));
    obj_put(d, n, buf_str(&b));
    buf_free(&b);
    return n;
}

/**
 * Append the operators that paint a shading over the clip.
 * @param d (PdfDoc*)
 * @param b (Buf*)
 * @param obj (int)
 * @param m (Mat)
 * @return (void)
 */
static void put_shading(PdfDoc* d, Buf* b, int obj, Mat m) {
    buf_puts(b, S("q "));
    put_mat(b, m);
    page_use(d, USED_SHADING, obj);
    buf_printf(b, "/H%d sh Q\n", obj);
}

/**
 * Fill a path with a gradient that does not repeat.
 * @param d (PdfDoc*)
 * @param p (const Path*)
 * @param m (Mat)
 * @param evenodd (bool)
 * @param paint (const Paint*)
 * @param paint_m (Mat)
 * @param alpha (f32)
 * @param blend (Blend)
 * @return (void)
 */
void grad_fill(PdfDoc* d, const Path* p, Mat m, bool evenodd, const Paint* paint, Mat paint_m,
               f32 alpha, Blend blend) {
    if (paint->nstops < 1)
        return;
    f32 lo = MIN(0.f, paint->stops[0].pos), hi = MAX(1.f, paint->stops[paint->nstops - 1].pos);
    const f32 dr = paint->r1 - paint->r0;
    if (paint->kind == PAINT_RADIAL && dr > 0)
        lo = MAX(lo, -paint->r0 / dr);
    if (paint->kind == PAINT_RADIAL && dr < 0)
        hi = MIN(hi, -paint->r0 / dr);
    const Mat to    = mat_mul(paint_m, paint->xf);
    Pieces ps       = pieces_of(paint, lo, hi);
    int mask        = 0;
    const bool veil = stream_top(d)->veil;
    if (ps.clear && !veil) {
        Buf g = {0};
        put_shading(d, &g, shading(d, paint, &ps, true), to);
        mask = form_put(d, buf_str(&g), page_box(d), "DeviceGray");
        buf_free(&g);
    }
    const int color = shading(d, paint, &ps, veil);
    d->sink.save(d);
    cut(d, p, m, evenodd);
    pen_state(d, alpha, veil_blend(d, blend), mask, false);
    put_shading(d, &stream_top(d)->b, color, to);
    d->sink.restore(d);
    vec_free(&ps.v);
}
