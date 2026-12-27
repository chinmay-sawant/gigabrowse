#include "internal.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/**
 * Everything in these tables is little-endian.
 * @param t (Tab)
 * @param o (u64)
 * @return (u32)
 */
static u32 l16(Tab t, u64 o) { return o + 2 <= t.n ? (u32)t.p[o] | (u32)t.p[o + 1] << 8 : 0; }

/**
 * Read a little-endian u32 at o; 0 out of range.
 * @param t (Tab)
 * @param o (u64)
 * @return (u32)
 */
static u32 l32(Tab t, u64 o) { return o + 4 <= t.n ? l16(t, o) | l16(t, o + 2) << 16 : 0; }

/**
 * Read a little-endian float at o; 0 when out of range or not finite.
 * @param t (Tab)
 * @param o (u64)
 * @return (f32)
 */
static f32 lf32(Tab t, u64 o) {
    u32 v = l32(t, o);
    f32 f;
    memcpy(&f, &v, 4);
    return isfinite(f) ? f : 0;
}

/**
 * Read a little-endian double at o; 0 when out of range or not finite.
 * @param t (Tab)
 * @param o (u64)
 * @return (f64)
 */
static f64 lf64(Tab t, u64 o) {
    u64 v = (u64)l32(t, o) | (u64)l32(t, o + 4) << 32;
    f64 f;
    memcpy(&f, &v, 8);
    return isfinite(f) ? f : 0;
}

typedef struct Xf {
    f32 rot, x, y;
} Xf;

typedef struct Hv {
    Font* f;
    Path* out;
    int parts;
    i64 work;
} Hv;

#define MAX_PARTS 2000
#define MAX_WORK 4000000

/**
 * Return the data of a part, its id mapped through hvpm; empty when absent.
 * @param f (Font*)
 * @param id (u32)
 * @return (Tab)
 */
static Tab part_at(Font* f, u32 id) {
    Tab m = f->hvpm, h = f->hvgl;
    if (m.n) {
        u32 o = l32(m, 4), n = MIN(l32(m, o), m.n / 12);
        for (u32 i = 0; i < n; i++) {
            u64 e = (u64)o + 4 + 12 * (u64)i;
            if (id >= l32(m, e) && id <= l32(m, e + 4)) {
                id = id - l32(m, e) + l32(m, e + 8);
                break;
            }
        }
    }
    u32 ix = l32(h, 12);
    if (id >= l32(h, 8))
        return (Tab){0};
    u32 a = l32(h, ix + 4 * (u64)id), b = l32(h, ix + 4 * (u64)id + 4);
    return b > a ? tcut(h, (u64)ix + a, b - a) : (Tab){0};
}

/**
 * Weight of a delta column: even columns act below zero, odd ones above.
 * @param axes (const f32*)
 * @param c (u32)
 * @return (f32)
 */
static f32 column(const f32* axes, u32 c) {
    f32 v = axes[c / 2];
    return c & 1 ? MAX(v, 0) : MAX(-v, 0);
}

/**
 * The point on line a-b nearest to p.
 * @param a (const f64*)
 * @param b (const f64*)
 * @param p (f64*)
 * @return (void)
 */
static void project(const f64* a, const f64* b, f64* p) {
    f64 dx = b[0] - a[0], dy = b[1] - a[1], d = dx * dx + dy * dy;
    if (d < 1e-9)
        return;
    f64 t = ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / d;
    p[0] = a[0] + t * dx, p[1] = a[1] + t * dy;
}

/**
 * Append the outline of a shape part at the given axis values, transformed by m.
 * @param h (Hv*)
 * @param t (Tab)
 * @param axes (const f32*)
 * @param naxes (int)
 * @param m (const Mat*)
 * @return (void)
 */
static void draw_shape(Hv* h, Tab t, const f32* axes, int naxes, const Mat* m) {
    int na = (int)l16(t, 2), np = (int)l16(t, 4), ns = (int)l16(t, 6);
    u64 blend = 8 + 2 * (u64)np, vec = (blend + (u64)ns + 7) & ~7ull,
        need = vec + (u64)ns * 32 * (1 + 2 * (u64)na);
    h->work -= (i64)ns * (1 + na);
    if (na > naxes || need > t.n || h->work < 0)
        return;
    f64* v = xmalloc(((size_t)ns * 4 + 1) * sizeof *v);
    for (int i = 0; i < ns * 4; i++)
        v[i] = lf64(t, vec + 8 * (u64)i);
    for (int c = 0; c < na * 2; c++) {
        f32 w = column(axes, (u32)c);
        if (w == 0)
            continue;
        u64 o = vec + 32 * (u64)ns * (u64)(c + 1);
        for (int i = 0; i < ns * 4; i++)
            v[i] += (f64)w * lf64(t, o + 8 * (u64)i);
    }
    for (int p = 0, at = 0; p < np; p++) {
        int n = (int)l16(t, 8 + 2 * (u64)p);
        if (n > ns - at)
            break;
        f64* s = v + 4 * at;
        if (n >= 3) {
            for (int i = 0; i < n; i++) {
                f64 *cur = s + 4 * i, *prev = s + 4 * ((i + n - 1) % n),
                    *next = s + 4 * ((i + 1) % n), *prev2 = s + 4 * ((i + n - 2) % n);
                switch (t8(t, blend + (u64)(at + i))) {
                case 0: {
                    f64 k  = cur[0];
                    cur[0] = prev[2] + k * (cur[2] - prev[2]),
                    cur[1] = prev[3] + k * (cur[3] - prev[3]);
                    break;
                }
                case 2:
                    project(prev + 2, cur + 2, cur);
                    break;
                case 3:
                    project(prev + 2, next + 2, cur);
                    break;
                case 4:
                    project(prev2 + 2, cur + 2, cur);
                    break;
                }
            }
            for (int i = 0; i <= n; i++) {
                const f64 *q = s + 4 * (i % n), *pc = s + 4 * ((i + n - 1) % n) + 2;
                f32 x = (f32)q[0], y = (f32)q[1], cx = (f32)pc[0], cy = (f32)pc[1];
                f32 X = m->a * x + m->c * y + m->e, Y = m->b * x + m->d * y + m->f;
                if (!i)
                    path_move(h->out, X, Y);
                else
                    path_quad(h->out, m->a * cx + m->c * cy + m->e, m->b * cx + m->d * cy + m->f, X,
                              Y);
            }
            path_close(h->out);
        }
        at += n;
    }
    free(v);
}

/**
 * Add a rotation and a translation to a transform.
 * @param x (Xf*)
 * @param rot (f32)
 * @param tx (f32)
 * @param ty (f32)
 * @return (void)
 */
static void xf_add(Xf* x, f32 rot, f32 tx, f32 ty) { x->x += tx, x->y += ty, x->rot += rot; }

/**
 * axes and xf hold this part's values followed by those of its whole subtree, depth first.
 * @param h (Hv*)
 * @param id (u32)
 * @param axes (f32*)
 * @param naxes (int)
 * @param xf (Xf*)
 * @param nxf (int)
 * @param parent (const Mat*)
 * @param depth (int)
 * @return (void)
 */
static void draw_part(Hv* h, u32 id, f32* axes, int naxes, Xf* xf, int nxf, const Mat* parent,
                      int depth) {
    if (depth > 16 || ++h->parts > MAX_PARTS || naxes < 0 || nxf < 1 || h->work < 0)
        return;
    Tab t = part_at(h->f, id);
    if (t.n < 8)
        return;
    f32 c = xf->rot != 0 ? cosf(xf->rot) : 1, s = xf->rot != 0 ? sinf(xf->rot) : 0;
    Mat l = {.a = c, .b = s, .c = -s, .d = c, .e = xf->x, .f = xf->y},
        m = {.a = parent->a * l.a + parent->c * l.b,
             .b = parent->b * l.a + parent->d * l.b,
             .c = parent->a * l.c + parent->c * l.d,
             .d = parent->b * l.c + parent->d * l.d,
             .e = parent->a * l.e + parent->c * l.f + parent->e,
             .f = parent->b * l.e + parent->d * l.f + parent->f};
    if (!(l16(t, 0) & 1)) {
        draw_shape(h, t, axes, naxes, &m);
        return;
    }
    int na = (int)l16(t, 2), nsub = (int)l16(t, 4), nma = (int)l16(t, 12), nea = (int)l16(t, 14),
        nmt = (int)l16(t, 16), nmr = (int)l16(t, 18), net = (int)l16(t, 20), ner = (int)l16(t, 22);
    u64 sub = 4 * (u64)l16(t, 24), cols = 4 * (u64)l16(t, 26), ma = 4 * (u64)l16(t, 28),
        ea = 4 * (u64)l16(t, 30), tr = 4 * (u64)l16(t, 32), rt = 4 * (u64)l16(t, 34);
    h->work -= nma + nea + nmt + nmr + net + ner + nsub;
    if (na > naxes || t.n < 36 || h->work < 0)
        return;
    f32* ax  = axes + na;
    Xf* px   = xf + 1;
    int rows = naxes - na, prow = nxf - 1;
    u64 mrow = cols + 2 * (2 * (u64)na + 1), erow = mrow + 2 * (u64)nma;
    for (int i = 0; i < nma; i++) {
        int r = (int)l16(t, mrow + 2 * (u64)i);
        if (r < rows)
            ax[r] += lf32(t, ma + 4 * (u64)i);
    }
    for (int k = 0; k < na * 2; k++) {
        f32 w = column(axes, (u32)k);
        int b = (int)l16(t, cols + 2 * (u64)k), e = MIN((int)l16(t, cols + 2 * (u64)k + 2), nea);
        if (w != 0)
            for (int i = b; i < e; i++) {
                int r = (int)l16(t, erow + 2 * (u64)i);
                if (r < rows)
                    ax[r] += w * lf32(t, ea + 4 * (u64)i);
            }
    }
    Xf* d   = xcalloc((size_t)MAX(prow, 1), sizeof *d);
    u64 etr = tr + 8 * (u64)nmt, eti = etr + 8 * (u64)net, mti = eti + 4 * (u64)net;
    for (int i = 0; i < nmt; i++) {
        int r = (int)l16(t, mti + 2 * (u64)i);
        if (r < prow)
            d[r].x += lf32(t, tr + 8 * (u64)i), d[r].y += lf32(t, tr + 8 * (u64)i + 4);
    }
    for (int i = 0; i < net; i++) {
        int r = (int)l16(t, eti + 4 * (u64)i), k = (int)l16(t, eti + 4 * (u64)i + 2);
        if (r < prow && k < na * 2) {
            f32 w = column(axes, (u32)k);
            d[r].x += w * lf32(t, etr + 8 * (u64)i), d[r].y += w * lf32(t, etr + 8 * (u64)i + 4);
        }
    }
    u64 err = rt + 4 * (u64)nmr, eri = err + 4 * (u64)ner, mri = eri + 4 * (u64)ner;
    for (int i = 0; i < nmr; i++) {
        int r = (int)l16(t, mri + 2 * (u64)i);
        if (r < prow)
            d[r].rot += lf32(t, rt + 4 * (u64)i);
    }
    for (int i = 0; i < ner; i++) {
        int r = (int)l16(t, eri + 4 * (u64)i), k = (int)l16(t, eri + 4 * (u64)i + 2);
        if (r < prow && k < na * 2)
            d[r].rot += column(axes, (u32)k) * lf32(t, err + 4 * (u64)i);
    }
    for (int i = 0; i < prow; i++)
        if (d[i].rot != 0 || d[i].x != 0 || d[i].y != 0)
            xf_add(&px[i], d[i].rot, d[i].x, d[i].y);
    free(d);
    h->work -= prow;
    for (int i = 0; i < nsub; i++) {
        u64 e  = sub + 8 * (u64)i;
        int po = (int)l16(t, e + 4), ao = (int)l16(t, e + 6);
        if (e + 8 > t.n || po >= prow || ao > rows)
            break;
        draw_part(h, l32(t, e), ax + ao, rows - ao, px + po, prow - po, &m, depth + 1);
    }
}

/**
 * Append the outline of a glyph in em units, y down; false when there is none.
 * @param f (Font*)
 * @param gid (u32)
 * @param out (Path*)
 * @return (bool)
 */
bool hvgl_outline(Font* f, u32 gid, Path* out) {
    if (l16(f->hvgl, 0) != 3 || gid >= l32(f->hvgl, 16))
        return false;
    Tab t     = part_at(f, gid);
    bool comp = l16(t, 0) & 1;
    int na = (int)l16(t, 2), axes = comp ? (int)l16(t, 8) : na, parts = comp ? (int)l16(t, 6) : 1;
    if (axes < na || parts < 1)
        return false;
    f32* a = xcalloc((size_t)axes + 1, sizeof *a);
    Xf* x  = xcalloc((size_t)parts, sizeof *x);
    if (f->coords)
        for (int i = 0; i < na && i < f->naxes; i++)
            a[i] = CLAMP(f->coords[i] / 16384.f, -1, 1);
    f32 s = 1.f / f->upem;
    Mat m = {.a = s, .d = -s};
    Hv h  = {f, out, 0, MAX_WORK};
    draw_part(&h, gid, a, axes, x, parts, &m, 0);
    free(a);
    free(x);
    return true;
}
