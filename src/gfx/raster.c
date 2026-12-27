#include "internal.h"

/**
 * Start rasterizing into a device clip, dropping old edges; false when empty or too large.
 * @param r (Raster*)
 * @param c (IRect)
 * @return (bool)
 */
bool raster_begin(Raster* r, IRect c) {
    r->edges.n = 0;
    r->bad     = false;
    r->clip    = c;
    r->w = r->h = 0;
    if (ir_empty(c) || (i64)c.x1 - c.x0 > 1 << 20 || (i64)c.y1 - c.y0 > 1 << 20)
        return false;
    r->w = c.x1 - c.x0;
    r->h = c.y1 - c.y0;
    if ((size_t)r->h > r->heads_cap) {
        r->heads_cap = (size_t)r->h;
        r->heads     = xreallocarray(r->heads, r->heads_cap, sizeof(i32));
    }
    if ((size_t)r->w + 4 > r->w_cap) {
        r->w_cap = (size_t)r->w + 4;
        free(r->acc);
        free(r->bits);
        free(r->cov);
        r->acc  = xcalloc(r->w_cap, sizeof(f64));
        r->bits = xcalloc(r->w_cap / 64 + 2, sizeof(u64));
        r->cov  = xmalloc(r->w_cap);
    }
    memset(r->heads, 0xFF, (size_t)r->h * sizeof(i32));
    return true;
}

/**
 * Free the buffers of a rasterizer, leaving it usable.
 * @param r (Raster*)
 * @return (void)
 */
void raster_free(Raster* r) {
    vec_free(&r->edges);
    vec_free(&r->runs);
    free(r->heads);
    free(r->acc);
    free(r->bits);
    free(r->cov);
    *r = (Raster){0};
}

/**
 * y0 < y1, all inside the clip.
 * @param r (Raster*)
 * @param x0 (f64)
 * @param y0 (f64)
 * @param x1 (f64)
 * @param y1 (f64)
 * @param dir (f32)
 * @return (void)
 */
static void push_edge(Raster* r, f64 x0, f64 y0, f64 x1, f64 y1, f32 dir) {
    int row = (int)y0;
    if (!(y1 > y0) || row >= r->h || r->edges.n >= INT32_MAX - 1)
        return;
    vec_push(&r->edges, (Edge){clampd(x0, 0, r->w), y0, clampd(x1, 0, r->w), y1,
                               (x1 - x0) / (y1 - y0), dir, r->heads[row]});
    r->heads[row] = (i32)r->edges.n - 1;
}

/**
 * Clip-relative coordinates. Left of the clip only the winding matters, right of it nothing does.
 * @param r (Raster*)
 * @param x0 (f64)
 * @param y0 (f64)
 * @param x1 (f64)
 * @param y1 (f64)
 * @return (void)
 */
static void add_line(Raster* r, f64 x0, f64 y0, f64 x1, f64 y1) {
    if (y0 == y1)
        return;
    f32 dir = 1;
    if (y0 > y1) {
        f64 t = x0;
        x0    = x1;
        x1    = t;
        t     = y0;
        y0    = y1;
        y1    = t;
        dir   = -1;
    }
    f64 h = r->h, w = r->w;
    if (y1 <= 0 || y0 >= h || (x0 >= w && x1 >= w))
        return;
    f64 slope = (x1 - x0) / (y1 - y0);
    if (y0 < 0) {
        x0 -= y0 * slope;
        y0 = 0;
    }
    if (y1 > h) {
        x1 = x0 + (h - y0) * slope;
        y1 = h;
    }
    if (x0 <= 0 && x1 <= 0) {
        push_edge(r, 0, y0, 0, y1, dir);
        return;
    }
    if (x0 >= w && x1 >= w)
        return;
    if (x0 < 0) {
        f64 yc = clampd(y0 - x0 / slope, y0, y1);
        push_edge(r, 0, y0, 0, yc, dir);
        x0 = 0;
        y0 = yc;
    } else if (x0 > w) {
        x0 -= w;
        y0 = clampd(y0 - x0 / slope, y0, y1);
        x0 = w;
    }
    if (x1 < 0) {
        f64 yc = clampd(y0 - x0 / slope, y0, y1);
        push_edge(r, 0, yc, 0, y1, dir);
        x1 = 0;
        y1 = yc;
    } else if (x1 > w) {
        y1 = clampd(y0 + (w - x0) / slope, y0, y1);
        x1 = w;
    }
    push_edge(r, x0, y0, x1, y1, dir);
}

#define FLAT_TOL 0.02

/**
 * Flatten a curve of degree 2 or 3 in clip coordinates into edges, dropping parts outside.
 * @param r (Raster*)
 * @param x (const f64*)
 * @param y (const f64*)
 * @param deg (int)
 * @param depth (int)
 * @return (void)
 */
static void add_curve(Raster* r, const f64* x, const f64* y, int deg, int depth) {
    f64 x0 = x[0], x1 = x0, y0 = y[0], y1 = y0;
    for (int i = 1; i <= deg; i++) {
        x0 = MIN(x0, x[i]);
        x1 = MAX(x1, x[i]);
        y0 = MIN(y0, y[i]);
        y1 = MAX(y1, y[i]);
    }
    if (y1 <= 0 || y0 >= r->h || x0 >= r->w)
        return;
    if (x1 <= 0) {
        add_line(r, x[0], y[0], x[deg], y[deg]);
        return;
    }
    f64 dx = x[0] - 2 * x[1] + x[2], dy = y[0] - 2 * y[1] + y[2], dev = dx * dx + dy * dy;
    if (deg == 3) {
        dx  = x[1] - 2 * x[2] + x[3];
        dy  = y[1] - 2 * y[2] + y[3];
        dev = MAX(dev, dx * dx + dy * dy);
    }
    int n = curve_steps(sqrt(dev) * (deg == 2 ? 0.25 : 0.75), FLAT_TOL);
    if (n > 32 && depth < 24) {
        f64 a[2][4], b[2][4];
        const f64* v[2] = {x, y};
        for (int k = 0; k < 2; k++) {
            f64 p = v[k][0], q = v[k][1], s = v[k][2];
            if (deg == 2) {
                f64 pq = (p + q) / 2, qs = (q + s) / 2, m = (pq + qs) / 2;
                a[k][0] = p;
                a[k][1] = pq;
                a[k][2] = b[k][0] = m;
                b[k][1]           = qs;
                b[k][2]           = s;
            } else {
                f64 t = v[k][3], pq = (p + q) / 2, qs = (q + s) / 2, st = (s + t) / 2,
                    l = (pq + qs) / 2, m = (qs + st) / 2;
                a[k][0] = p;
                a[k][1] = pq;
                a[k][2] = l;
                a[k][3] = b[k][0] = (l + m) / 2;
                b[k][1]           = m;
                b[k][2]           = st;
                b[k][3]           = t;
            }
        }
        add_curve(r, a[0], a[1], deg, depth + 1);
        add_curve(r, b[0], b[1], deg, depth + 1);
        return;
    }
    f64 px = x[0], py = y[0], h = 1.0 / n;
    for (int i = 1; i <= n; i++) {
        f64 qx = x[deg], qy = y[deg];
        if (i < n) {
            f64 t = i * h, u = 1 - t;
            if (deg == 2) {
                f64 a = u * u, b = 2 * u * t, c = t * t;
                qx = a * x[0] + b * x[1] + c * x[2];
                qy = a * y[0] + b * y[1] + c * y[2];
            } else {
                f64 a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
                qx = a * x[0] + b * x[1] + c * x[2] + d * x[3];
                qy = a * y[0] + b * y[1] + c * y[2] + d * y[3];
            }
        }
        add_line(r, px, py, qx, qy);
        px = qx;
        py = qy;
    }
}

/**
 * Add the edges of a path transformed by m, closing open subpaths; NaN spoils the raster.
 * @param r (Raster*)
 * @param p (const Path*)
 * @param m (Mat)
 * @return (void)
 */
void raster_path(Raster* r, const Path* p, Mat m) {
    f64 sx = 0, sy = 0, x[4] = {0}, y[4] = {0};
    size_t k = 0;
    for (size_t i = 0; i < p->verbs.n; i++) {
        int v = p->verbs.p[i];
        if (v == PATH_CLOSE || v == PATH_MOVE) {
            add_line(r, x[0], y[0], sx, sy);
            x[0] = sx;
            y[0] = sy;
            if (v == PATH_CLOSE)
                continue;
        }
        int n = v == PATH_QUAD ? 2 : v == PATH_CUBIC ? 3 : 1;
        for (int j = 1; j <= n; j++) {
            Point q = p->pts.p[k++];
            f64 px  = (f64)m.a * q.x + (f64)m.c * q.y + m.e,
                py  = (f64)m.b * q.x + (f64)m.d * q.y + m.f;
            if (isnan(px) || isnan(py)) {
                r->bad = true;
                return;
            }
            x[j] = clampd(px, -COORD_MAX, COORD_MAX) - r->clip.x0;
            y[j] = clampd(py, -COORD_MAX, COORD_MAX) - r->clip.y0;
        }
        if (v == PATH_MOVE) {
            sx = x[1];
            sy = y[1];
        } else if (v == PATH_LINE)
            add_line(r, x[0], y[0], x[1], y[1]);
        else
            add_curve(r, x, y, n, 0);
        x[0] = x[n];
        y[0] = y[n];
    }
    add_line(r, x[0], y[0], sx, sy);
}

/**
 * Mark the cells a to b, inclusive, as changed.
 * @param bits (u64*)
 * @param a (int)
 * @param b (int)
 * @return (void)
 */
static inline void touch(u64* bits, int a, int b) {
    int i = a >> 6, j = b >> 6;
    u64 lo = ~0ull << (a & 63), hi = ~0ull >> (63 - (b & 63));
    if (i == j) {
        bits[i] |= lo & hi;
        return;
    }
    bits[i] |= lo;
    for (int k = i + 1; k < j; k++)
        bits[k] = ~0ull;
    bits[j] |= hi;
}

/**
 * Adds the part of an edge within one row. d = signed height. acc has room for w + 2 cells.
 * @param acc (f64*)
 * @param bits (u64*)
 * @param xa (f64)
 * @param xb (f64)
 * @param d (f64)
 * @return (void)
 */
static inline void add_cells(f64* acc, u64* bits, f64 xa, f64 xb, f64 d) {
    if (xa > xb) {
        f64 t = xa;
        xa    = xb;
        xb    = t;
    }
    int i0 = (int)xa, i1 = (int)xb;
    if (i1 == i0 || (xb == i1 && i1 == i0 + 1)) {
        f64 m = (xa + xb) * 0.5 - i0;
        acc[i0] += d * (1 - m);
        acc[i0 + 1] += d * m;
        touch(bits, i0, i0 + 1);
        return;
    }
    if (xb > i1)
        i1++;
    f64 s = 1 / (xb - xa), f0 = 1 - (xa - i0), f1 = xb - (i1 - 1);
    f64 a0 = 0.5 * s * f0 * f0, am = 0.5 * s * f1 * f1;
    acc[i0] += d * a0;
    if (i1 == i0 + 2)
        acc[i0 + 1] += d * (1 - a0 - am);
    else {
        f64 a1 = s * (f0 + 0.5);
        acc[i0 + 1] += d * (a1 - a0);
        for (int i = i0 + 2; i < i1 - 1; i++)
            acc[i] += d * s;
        acc[i1 - 1] += d * (1 - (a1 + (i1 - i0 - 3) * s) - am);
    }
    acc[i1] += d * am;
    touch(bits, i0, i1);
}

/**
 * Convert accumulated winding coverage to a byte, by the even-odd or nonzero rule.
 * @param v (f64)
 * @param eo (bool)
 * @return (int)
 */
static inline int cov8(f64 v, bool eo) {
    v = fabs(v);
    if (eo) {
        v -= 2 * floor(v * 0.5);
        if (v > 1)
            v = 2 - v;
    }
    return v >= 1 ? 255 : (int)(v * 255 + 0.500001);
}

#define MIN_RUN 12

/**
 * Append a coverage run, joining it to a preceding per-pixel run it touches.
 * @param r (Raster*)
 * @param x (int)
 * @param n (int)
 * @param a (int)
 * @return (void)
 */
static void add_run(Raster* r, int x, int n, int a) {
    if (r->runs.n) {
        Run* l = &vec_last(&r->runs);
        if (l->a == -1 && a == -1 && l->x + l->n == x) {
            l->n += n;
            return;
        }
    }
    vec_push(&r->runs, (Run){x, n, a});
}

/**
 * Turns acc into runs, and clears it.
 * @param r (Raster*)
 * @param eo (bool)
 * @return (void)
 */
static void scan_row(Raster* r, bool eo) {
    int w = r->w, x = 0;
    f64 acc = 0, *a = r->acc;
    u8* cov   = r->cov;
    u64* bits = r->bits;
    r->runs.n = 0;
    while (x < w) {
        int wi = x >> 6;
        u64 b  = bits[wi] >> (x & 63);
        if (b & 1) {
            int n = b == ~0ull ? 64 : __builtin_ctzll(~b), s = x;
            n      = MIN(n, w - x);
            int nz = 0;
            for (int e = x + n; x < e; x++) {
                acc += a[x];
                a[x]         = 0;
                nz |= cov[x] = (u8)cov8(acc, eo);
            }
            if (nz)
                add_run(r, s, n, -1);
            continue;
        }
        int nx;
        if (b)
            nx = x + __builtin_ctzll(b);
        else {
            int last = (w - 1) >> 6;
            for (wi++; wi <= last && !bits[wi]; wi++) {
            }
            nx = wi > last ? w : wi * 64 + __builtin_ctzll(bits[wi]);
        }
        nx    = MIN(nx, w);
        int c = cov8(acc, eo);
        if (c) {
            if (nx - x >= MIN_RUN)
                add_run(r, x, nx - x, c);
            else {
                memset(cov + x, c, (size_t)(nx - x));
                add_run(r, x, nx - x, -1);
            }
        }
        x = nx;
    }
    a[w] = a[w + 1] = 0;
    memset(bits, 0, ((size_t)w / 64 + 2) * sizeof *bits);
}

/**
 * Send the coverage of all added edges to sink, row by row from the top.
 * @param r (Raster*)
 * @param eo (bool)
 * @param sink (CovSink)
 * @param ctx (void*)
 * @return (void)
 */
void raster_end(Raster* r, bool eo, CovSink sink, void* ctx) {
    if (r->bad || !r->edges.n)
        return;
    Edge* E    = r->edges.p;
    f64* acc   = r->acc;
    u64* bits  = r->bits;
    i32 active = -1;
    for (int y = 0; y < r->h;) {
        for (i32 e = r->heads[y]; e >= 0;) {
            i32 n     = E[e].next;
            E[e].next = active;
            active    = e;
            e         = n;
        }
        if (active < 0) {
            while (y < r->h && r->heads[y] < 0)
                y++;
            continue;
        }
        f64 top = y, bot = y + 1, keep = r->h;
        for (i32* link = &active; *link >= 0;) {
            Edge* e = &E[*link];
            f64 ya = MAX(e->y0, top), yb = MIN(e->y1, bot);
            f64 xa = ya == e->y0 ? e->x0 : e->x0 + (ya - e->y0) * e->slope,
                xb = yb == e->y1 ? e->x1 : e->x0 + (yb - e->y0) * e->slope;
            add_cells(acc, bits, clampd(xa, 0, r->w), clampd(xb, 0, r->w), (yb - ya) * (f64)e->dir);
            if (e->x0 != e->x1 || e->y0 > top)
                keep = 0;
            else
                keep = MIN(keep, floor(e->y1));
            if (e->y1 <= bot)
                *link = e->next;
            else
                link = &e->next;
        }
        scan_row(r, eo);
        int yn = y + 1;
        while (yn < keep && r->heads[yn] < 0)
            yn++;
        for (; y < yn; y++)
            for (size_t i = 0; i < r->runs.n; i++) {
                Run q = r->runs.p[i];
                sink(ctx, y + r->clip.y0, q.x + r->clip.x0, q.n, q.a < 0 ? r->cov + q.x : NULL,
                     q.a);
            }
    }
}

/**
 * Store a coverage run in an A8 bitmap, which must contain it.
 * @param ctx (void*)
 * @param y (int)
 * @param x (int)
 * @param n (int)
 * @param cov (const u8*)
 * @param a (int)
 * @return (void)
 */
void a8_sink(void* ctx, int y, int x, int n, const u8* cov, int a) {
    A8* m = ctx;
    u8* d = m->p + (size_t)(y - m->oy) * (size_t)m->stride + (x - m->ox);
    if (cov)
        memcpy(d, cov, (size_t)n);
    else
        memset(d, a, (size_t)n);
}
