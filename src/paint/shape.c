#include "internal.h"
#include "svg_int.h"

typedef struct Strips {
    FloatShape* s;
    i64 left;
} Strips;

/**
 * Widen the strips that a line from a to b goes through, so that they contain it.
 * @param k (Strips*)
 * @param a (Point)
 * @param b (Point)
 * @return (void)
 */
static void strip_line(Strips* k, Point a, Point b) {
    FloatShape* s = k->s;
    if (s->columns) {
        a = (Point){a.y, a.x};
        b = (Point){b.y, b.x};
    }
    if (a.y > b.y) {
        const Point t = a;
        a             = b;
        b             = t;
    }
    if (!(b.y > a.y) || !isfinite(a.x) || !isfinite(b.x))
        return;
    const f32 top = CLAMP(a.y / s->step, 0, (f32)s->n), end = CLAMP(b.y / s->step, 0, (f32)s->n),
              slope = (b.x - a.x) / (b.y - a.y);
    const int from = (int)floorf(top + 1e-3f), to = MIN(s->n, (int)ceilf(end - 1e-3f));
    for (int i = from; i < to && k->left > 0; i++, k->left--) {
        const f32 x0 = a.x + (MAX(a.y, (f32)i * s->step) - a.y) * slope,
                  x1 = a.x + (MIN(b.y, (f32)(i + 1) * s->step) - a.y) * slope;
        s->lo[i]     = MIN(s->lo[i], MIN(x0, x1));
        s->hi[i]     = MAX(s->hi[i], MAX(x0, x1));
    }
}

/**
 * Widen the strips of a float to contain a path, curves taken as 48 lines each.
 * @param s (FloatShape*)
 * @param p (const Path*)
 * @return (void)
 */
static void strips_of_path(FloatShape* s, const Path* p) {
    enum { PIECES = 48 };

    Strips k = {s, 1 << 22};
    Point at = {0}, start = {0};
    size_t n = 0;
    for (size_t i = 0; i < p->verbs.n && k.left > 0; i++, k.left--) {
        const Point* q = p->pts.p + n;
        switch (p->verbs.p[i]) {
        case PATH_MOVE:
            strip_line(&k, at, start);
            at = start = q[0];
            n++;
            break;
        case PATH_LINE:
            strip_line(&k, at, q[0]);
            at = q[0];
            n++;
            break;
        case PATH_CLOSE:
            strip_line(&k, at, start);
            at = start;
            break;
        default: {
            const bool cubic = p->verbs.p[i] == PATH_CUBIC;
            const Point c0 = q[0], c1 = q[cubic], e = q[1 + cubic], o = at;
            for (int j = 1; j <= PIECES; j++) {
                const f32 t = (f32)j / PIECES, u = 1 - t;
                const Point to = cubic ? (Point){u * u * u * o.x + 3 * u * u * t * c0.x +
                                                     3 * u * t * t * c1.x + t * t * t * e.x,
                                                 u * u * u * o.y + 3 * u * u * t * c0.y +
                                                     3 * u * t * t * c1.y + t * t * t * e.y}
                                       : (Point){u * u * o.x + 2 * u * t * c0.x + t * t * e.x,
                                                 u * u * o.y + 2 * u * t * c0.y + t * t * e.y};
                strip_line(&k, at, to);
                at = to;
            }
            n += 2 + cubic;
        }
        }
    }
    strip_line(&k, at, start);
}

/**
 * Widen the strips to where the image is above shape-image-threshold; false: not available.
 * @param h (const PaintHooks*)
 * @param s (FloatShape*)
 * @param con (Rect)
 * @return (bool)
 */
static bool strips_of_image(const PaintHooks* h, FloatShape* s, Rect con) {
    enum { MAX_SIDE = 1024 };

    f32 w, hh, ratio;
    const CssImage* im = &s->cs->shape_outside->img;
    Painter p          = {.h = h, .snap = {.kx = 1, .ky = 1}};
    if (!pt_image_size(&p, im, &w, &hh, &ratio) || rect_empty(con))
        return false;
    const int pw = (int)CLAMP(roundf(con.w), 1, MAX_SIDE),
              ph = (int)CLAMP(roundf(con.h), 1, MAX_SIDE);
    Surface* px  = surface_new(pw, ph);
    if (!px)
        return false;
    p.c = canvas_new(px);
    canvas_set_transform(p.c, (Mat){(f32)pw / con.w, 0, 0, (f32)ph / con.h, 0, 0});
    pt_draw_css_image(&p, im, (Rect){0, 0, con.w, con.h}, true);
    canvas_free(p.c);
    const f32 kx = con.w / (f32)pw, ky = con.h / (f32)ph, over = s->cs->shape_threshold * 255;
    Strips k = {s, 1 << 22};
    for (int y = 0; y < ph; y++) {
        const u32* row = px->px + (size_t)y * (size_t)px->stride;
        int a = 0, b = pw;
        if (s->columns) {
            for (a = 0; a < pw; a = b + 1) {
                while (a < pw && !((f32)(row[a] >> 24) > over))
                    a++;
                for (b = a; b < pw && (f32)(row[b] >> 24) > over;)
                    b++;
                if (a < b)
                    for (int e = 0; e < 2; e++)
                        strip_line(&k, (Point){con.x + (f32)a * kx, con.y + (f32)(y + e) * ky},
                                   (Point){con.x + (f32)b * kx, con.y + (f32)(y + e) * ky});
            }
            continue;
        }
        while (a < b && !((f32)(row[a] >> 24) > over))
            a++;
        while (b > a && !((f32)(row[b - 1] >> 24) > over))
            b--;
        if (a < b)
            for (int e = 0; e < 2; e++) {
                const f32 x = con.x + (f32)(e ? b : a) * kx;
                strip_line(&k, (Point){x, con.y + (f32)y * ky},
                           (Point){x, con.y + (f32)(y + 1) * ky});
            }
    }
    surface_free(px);
    return true;
}

/**
 * shape-margin: everything within m of the shape.
 * @param s (FloatShape*)
 * @param m (f32)
 * @return (void)
 */
static void strips_grow(FloatShape* s, f32 m) {
    f32 *lo = xmalloc((size_t)s->n * 2 * sizeof *lo), *hi = lo + s->n;
    memcpy(lo, s->lo, (size_t)s->n * sizeof *lo);
    memcpy(hi, s->hi, (size_t)s->n * sizeof *hi);
    const int far = (int)MIN(ceilf(m / s->step), (f32)s->n);
    for (int d = 0; d <= far; d++) {
        const f32 gap = (f32)MAX(0, d - 1) * s->step, w = gap < m ? sqrtf(m * m - gap * gap) : -1;
        if (w < 0)
            break;
        for (int i = 0; i + d < s->n; i++) {
            const int j = i + d;
            if (hi[j] >= lo[j]) {
                s->lo[i] = MIN(s->lo[i], lo[j] - w);
                s->hi[i] = MAX(s->hi[i], hi[j] + w);
            }
            if (hi[i] >= lo[i]) {
                s->lo[j] = MIN(s->lo[j], lo[i] - w);
                s->hi[j] = MAX(s->hi[j], hi[i] + w);
            }
        }
    }
    free(lo);
}

/**
 * Compute the area of shape-outside as strips; false when the float has none that is usable.
 * @param h (const PaintHooks*)
 * @param s (FloatShape*)
 * @return (bool)
 */
bool paint_float_shape(const PaintHooks* h, FloatShape* s) {
    const ShapeOutside* o = s->cs->shape_outside;
    const f32 *m = s->margin, *b = s->border, *p = s->padding;
    const Rect bb = {m[3], m[0], s->w - m[1] - m[3], s->h - m[0] - m[2]};
    if (!o)
        return false;
    if (!o->path.kind) {
        const Rect con = {bb.x + b[3] + p[3], bb.y + b[0] + p[0], bb.w - b[1] - b[3] - p[1] - p[3],
                          bb.h - b[0] - b[2] - p[0] - p[2]};
        if (!strips_of_image(h, s, con))
            return false;
    } else {
        f32 in[4];
        for (int i = 0; i < 4; i++)
            in[i] = o->path.box == 1   ? b[i]
                    : o->path.box == 2 ? b[i] + p[i]
                    : o->path.box == 3 ? -m[i]
                    : o->path.box == 7 ? b[i] / 2
                                       : 0;
        Path q = {0};
        if (box_shape_path(s->cs, &o->path, bb, in, &q))
            strips_of_path(s, &q);
        path_free(&q);
    }
    const f32 grow = len_resolve(s->cs->shape_margin, s->avail);
    if (grow > 0)
        strips_grow(s, grow);
    return true;
}

/**
 * Append the SVG shape that a url with a fragment names in from's document; false: none.
 * @param from (const Element*)
 * @param url (Str)
 * @param out (Path*)
 * @return (bool)
 */
static bool url_path(const Element* from, Str url, Path* out) {
    const ptrdiff_t at = str_find_ch(url, '#');
    Element* e =
        at < 0 ? NULL : doc_by_id(from->n.doc, atom_find(str_sub(url, (size_t)at + 1, url.n)));
    if (!e || !sv_is_shape(e) || !e->style)
        return false;
    const SvgEnv env = {0};
    Shared sh        = {0};
    Cx cx;
    cx_init(&cx, &sh, &env, e);
    const bool ok = sv_shape(&cx, e, e->style, out);
    shared_free(&sh);
    return ok;
}

/**
 * Install the resolver of offset-path: url() before main runs.
 * @return (void)
 */
__attribute__((constructor)) static void set_url(void) { motion_url = url_path; }
