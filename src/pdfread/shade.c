#include "internal.h"

#define STOPS 65
#define MAX_TRIANGLES 400000
#define PATCH_STEPS 10

typedef struct Shading {
    PdfFile* d;
    Obj dict;
    ColorSpace* cs;
    Function* fn[MAX_COMPONENTS];
    int nfn;
    f32 alpha;
} Shading;

/**
 * Read the Function entry: one function, or one for each component.
 * @param s (Shading*)
 * @return (void)
 */
static void read_functions(Shading* s) {
    Obj f = pdf_get(s->d, s->dict, "Function");
    if (f.kind == PO_ARRAY)
        for (u32 i = 0; i < f.n && i < MAX_COMPONENTS; i++) {
            Function* one = function_new(s->d, pdf_at(s->d, f, i));
            if (one)
                s->fn[s->nfn++] = one;
        }
    else if ((s->fn[0] = function_new(s->d, f)))
        s->nfn = 1;
}

/**
 * Turn parameters (nin of them), or components when there is no function, into a colour.
 * @param s (const Shading*)
 * @param in (const f32*)
 * @param nin (int)
 * @return (Color)
 */
static Color shade_color(const Shading* s, const f32* in, int nin) {
    f32 c[MAX_COMPONENTS] = {0};
    if (s->nfn == 1)
        function_eval(s->fn[0], in, nin, c, s->cs->n);
    else if (s->nfn)
        for (int i = 0; i < s->nfn && i < s->cs->n; i++)
            function_eval(s->fn[i], in, nin, &c[i], 1);
    else
        memcpy(c, in, (size_t)MIN(nin, MAX_COMPONENTS) * sizeof *c);
    Color o = cs_color(s->cs, c);
    o.a     = s->alpha;
    return o;
}

/**
 * Return how far two colours are apart.
 * @param a (Color)
 * @param b (Color)
 * @return (f32)
 */
static f32 apart(Color a, Color b) {
    return fabsf(a.r - b.r) + fabsf(a.g - b.g) + fabsf(a.b - b.b);
}

/**
 * Look for a jump of the colour between a and b, places from 0 to 1. True: it lies there now.
 * @param s (const Shading*)
 * @param t (const f32[2])
 * @param a (GradStop*)
 * @param b (GradStop*)
 * @return (bool)
 */
static bool find_jump(const Shading* s, const f32 t[2], GradStop* a, GradStop* b) {
    f32 whole = apart(a->c, b->c);
    if (whole < 0.1f)
        return false;
    for (int i = 0; i < 14; i++) {
        GradStop m                                     = {.pos = (a->pos + b->pos) / 2};
        f32 in                                         = t[0] + m.pos * (t[1] - t[0]);
        m.c                                            = shade_color(s, &in, 1);
        *(apart(a->c, m.c) > apart(m.c, b->c) ? b : a) = m;
    }
    return apart(a->c, b->c) > whole / 2;
}

/**
 * Fill the clip with an axial or radial gradient.
 * @param s (const Shading*)
 * @param c (Canvas*)
 * @param to_user (Mat)
 * @param radial (bool)
 * @return (void)
 */
static void fill_gradient(const Shading* s, Canvas* c, Mat to_user, bool radial) {
    f32 v[6] = {0}, t[2] = {0, 1};
    pdf_numbers(s->d, pdf_get(s->d, s->dict, "Coords"), v, radial ? 6 : 4);
    pdf_numbers(s->d, pdf_get(s->d, s->dict, "Domain"), t, 2);
    Obj ext = pdf_get(s->d, s->dict, "Extend"), e0 = pdf_at(s->d, ext, 0),
        e1 = pdf_at(s->d, ext, 1);
    GradStop g[3 * STOPS + 2], last = {0};
    int n = 0;
    if (!(e0.kind == PO_BOOL && e0.b))
        g[n++] = (GradStop){0, {0, 0, 0, 0}};
    for (int i = 0; i < STOPS; i++) {
        f32 at = (f32)i / (STOPS - 1), in = t[0] + at * (t[1] - t[0]);
        GradStop now = {at, shade_color(s, &in, 1)}, a = last, b = now;
        if (i && find_jump(s, t, &a, &b)) {
            g[n++] = a;
            g[n++] = b;
        }
        g[n++] = last = now;
    }
    if (!(e1.kind == PO_BOOL && e1.b))
        g[n++] = (GradStop){1, {0, 0, 0, 0}};
    Paint p = {.kind   = radial ? PAINT_RADIAL : PAINT_LINEAR,
               .stops  = g,
               .nstops = n,
               .p0     = {v[0], v[1]},
               .p1     = radial ? (Point){v[3], v[4]} : (Point){v[2], v[3]},
               .r0     = v[2],
               .r1     = v[5],
               .xf     = to_user};
    if (radial && (v[2] < 0 || v[5] < 0))
        return;
    Rect clip = canvas_clip_bounds(c);
    canvas_fill_rect(c, clip, &p);
}

typedef struct Sheet {
    Surface* s;
    int x, y;
    Mat to_px;
} Sheet;

/**
 * Make a sheet over the clip; false when nothing shows.
 * @param h (Sheet*)
 * @param c (Canvas*)
 * @param to_user (Mat)
 * @return (bool)
 */
static bool sheet_open(Sheet* h, Canvas* c, Mat to_user) {
    Mat m  = canvas_transform(c);
    Rect r = mat_rect(m, canvas_clip_bounds(c));
    if (rect_empty(r) || r.w > 16384 || r.h > 16384)
        return false;
    h->x     = (int)floorf(r.x);
    h->y     = (int)floorf(r.y);
    h->to_px = mat_mul((Mat){1, 0, 0, 1, -(f32)h->x, -(f32)h->y}, mat_mul(m, to_user));
    h->s     = surface_new((int)ceilf(r.w) + 1, (int)ceilf(r.h) + 1);
    return h->s != NULL;
}

/**
 * Draw a sheet onto the canvas and free it.
 * @param h (Sheet*)
 * @param c (Canvas*)
 * @return (void)
 */
static void sheet_close(Sheet* h, Canvas* c) {
    canvas_save(c);
    canvas_set_transform(c, MAT_ID);
    canvas_draw_image(c, h->s, (Rect){0, 0, (f32)h->s->w, (f32)h->s->h},
                      (Rect){(f32)h->x, (f32)h->y, (f32)h->s->w, (f32)h->s->h}, false);
    canvas_restore(c);
    surface_free(h->s);
}

/**
 * Pack a colour with its alpha multiplied in.
 * @param c (Color)
 * @return (u32)
 */
static u32 premul(Color c) {
    f32 a = CLAMP(c.a, 0, 1) * 255;
    return (u32)lrintf(a) << 24 | (u32)lrintf(CLAMP(c.r, 0, 1) * a) << 16 |
           (u32)lrintf(CLAMP(c.g, 0, 1) * a) << 8 | (u32)lrintf(CLAMP(c.b, 0, 1) * a);
}

/**
 * Fill the clip with a function of the place (type 1).
 * @param s (const Shading*)
 * @param c (Canvas*)
 * @param to_user (Mat)
 * @return (void)
 */
static void fill_function(const Shading* s, Canvas* c, Mat to_user) {
    f32 dom[4] = {0, 1, 0, 1}, m[6] = {1, 0, 0, 1, 0, 0};
    pdf_numbers(s->d, pdf_get(s->d, s->dict, "Domain"), dom, 4);
    pdf_numbers(s->d, pdf_get(s->d, s->dict, "Matrix"), m, 6);
    Sheet h;
    Mat back;
    if (!sheet_open(&h, c, mat_mul(to_user, (Mat){m[0], m[1], m[2], m[3], m[4], m[5]})))
        return;
    if (mat_invert(h.to_px, &back))
        for (int y = 0; y < h.s->h && !pdf_late(s->d); y++)
            for (int x = 0; x < h.s->w; x++) {
                Point p = mat_apply(back, (f32)x + .5f, (f32)y + .5f);
                if (p.x >= dom[0] && p.x <= dom[1] && p.y >= dom[2] && p.y <= dom[3])
                    h.s->px[(size_t)y * (size_t)h.s->stride + (size_t)x] =
                        premul(shade_color(s, &p.x, 2));
            }
    sheet_close(&h, c);
}

typedef struct Vertex {
    Point p;
    f32 c[MAX_COMPONENTS];
} Vertex;

typedef struct Mesh {
    const Shading* s;
    Sheet* h;
    int n;
    int drawn;
} Mesh;

/**
 * Fill a triangle, the colours of its corners running into each other.
 * @param m (Mesh*)
 * @param a (const Vertex*)
 * @param b (const Vertex*)
 * @param c (const Vertex*)
 * @return (void)
 */
static void triangle(Mesh* m, const Vertex* a, const Vertex* b, const Vertex* c) {
    Point p = mat_apply(m->h->to_px, a->p.x, a->p.y), q = mat_apply(m->h->to_px, b->p.x, b->p.y),
          r    = mat_apply(m->h->to_px, c->p.x, c->p.y);
    Surface* s = m->h->s;
    f32 area   = (q.x - p.x) * (r.y - p.y) - (r.x - p.x) * (q.y - p.y);
    if (!isfinite(area) || fabsf(area) < 1e-6f || ++m->drawn > MAX_TRIANGLES)
        return;
    int y0          = (int)CLAMP(floorf(MIN(p.y, MIN(q.y, r.y))), 0, (f32)s->h),
        y1          = (int)CLAMP(ceilf(MAX(p.y, MAX(q.y, r.y))), 0, (f32)s->h),
        x0          = (int)CLAMP(floorf(MIN(p.x, MIN(q.x, r.x))), 0, (f32)s->w),
        x1          = (int)CLAMP(ceilf(MAX(p.x, MAX(q.x, r.x))), 0, (f32)s->w);
    const f32 slack = -0.51f *
                      (fabsf(q.x - p.x) + fabsf(q.y - p.y) + fabsf(r.x - p.x) + fabsf(r.y - p.y) +
                       fabsf(r.x - q.x) + fabsf(r.y - q.y)) /
                      3 / fabsf(area);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            f32 u = (f32)x + .5f - p.x, v = (f32)y + .5f - p.y,
                wb = (u * (r.y - p.y) - (r.x - p.x) * v) / area,
                wc = ((q.x - p.x) * v - u * (q.y - p.y)) / area, wa = 1 - wb - wc;
            if (wa < slack || wb < slack || wc < slack)
                continue;
            f32 k[MAX_COMPONENTS];
            for (int i = 0; i < m->n; i++)
                k[i] = wa * a->c[i] + wb * b->c[i] + wc * c->c[i];
            s->px[(size_t)y * (size_t)s->stride + (size_t)x] = premul(shade_color(m->s, k, m->n));
        }
}

typedef struct Reader {
    const u8* p;
    u64 at, n;
    int bc, bv, bf;
    const f32* dec;
    int ncomp;
} Reader;

/**
 * Read n bits as a number between two limits.
 * @param r (Reader*)
 * @param n (int)
 * @param lo (f32)
 * @param hi (f32)
 * @return (f32)
 */
static f32 read_scaled(Reader* r, int n, f32 lo, f32 hi) {
    u64 v = 0;
    for (int i = 0; i < n; i++, r->at++)
        v = v << 1 | (r->at < r->n ? r->p[r->at >> 3] >> (7 - (r->at & 7)) & 1 : 0u);
    return lo + (f32)((f64)v / (ldexp(1, n) - 1)) * (hi - lo);
}

/**
 * Read a point.
 * @param r (Reader*)
 * @return (Point)
 */
static Point read_point(Reader* r) {
    f32 x = read_scaled(r, r->bc, r->dec[0], r->dec[1]),
        y = read_scaled(r, r->bc, r->dec[2], r->dec[3]);
    return (Point){x, y};
}

/**
 * Read the numbers of a colour.
 * @param r (Reader*)
 * @param c (f32*)
 * @return (void)
 */
static void read_numbers(Reader* r, f32* c) {
    for (int i = 0; i < r->ncomp; i++)
        c[i] = read_scaled(r, r->bv, r->dec[4 + 2 * i], r->dec[5 + 2 * i]);
}

/**
 * Read the edge flag.
 * @param r (Reader*)
 * @return (int)
 */
static int read_flag(Reader* r) {
    return (int)lrintf(read_scaled(r, r->bf, 0, (f32)((1 << r->bf) - 1))) & 3;
}

/**
 * Go to the next whole byte.
 * @param r (Reader*)
 * @return (void)
 */
static void next_byte(Reader* r) { r->at = (r->at + 7) & ~(u64)7; }

/**
 * Draw triangles that share edges by their flags (type 4).
 * @param m (Mesh*)
 * @param r (Reader*)
 * @return (void)
 */
static void free_triangles(Mesh* m, Reader* r) {
    Vertex v[3] = {0};
    int have    = 0;
    while (r->at < r->n && m->drawn < MAX_TRIANGLES && !pdf_late(m->s->d)) {
        int flag = read_flag(r);
        Vertex w = {0};
        w.p      = read_point(r);
        read_numbers(r, w.c);
        next_byte(r);
        if (have < 3)
            v[have++] = w;
        else if (!flag) {
            v[0] = w;
            have = 1;
        } else {
            if (flag == 1)
                v[0] = v[1];
            v[1] = v[2];
            v[2] = w;
        }
        if (have == 3)
            triangle(m, &v[0], &v[1], &v[2]);
    }
}

/**
 * Draw a lattice of so many vertices a row (type 5).
 * @param m (Mesh*)
 * @param r (Reader*)
 * @param cols (int)
 * @return (void)
 */
static void lattice(Mesh* m, Reader* r, int cols) {
    if (cols < 2 || cols > 4096)
        return;
    Vertex *up = xcalloc((size_t)cols, sizeof *up), *row = xcalloc((size_t)cols, sizeof *row);
    for (int y = 0; r->at < r->n && m->drawn < MAX_TRIANGLES && !pdf_late(m->s->d); y++) {
        for (int x = 0; x < cols; x++) {
            row[x].p = read_point(r);
            read_numbers(r, row[x].c);
            next_byte(r);
        }
        for (int x = 0; y && x + 1 < cols; x++) {
            triangle(m, &up[x], &up[x + 1], &row[x]);
            triangle(m, &up[x + 1], &row[x], &row[x + 1]);
        }
        Vertex* t = up;
        up        = row;
        row       = t;
    }
    free(up);
    free(row);
}

/**
 * Return the weights of a cubic curve at t.
 * @param t (f32)
 * @param w (f32[4])
 * @return (void)
 */
static void bernstein(f32 t, f32 w[4]) {
    f32 u = 1 - t;
    w[0]  = u * u * u;
    w[1]  = 3 * u * u * t;
    w[2]  = 3 * u * t * t;
    w[3]  = t * t * t;
}

/**
 * Draw a patch with 16 control points and four corner colours as a grid of triangles.
 * @param m (Mesh*)
 * @param p (Point[4][4])
 * @param c (f32[4][MAX_COMPONENTS])
 * @return (void)
 */
static void draw_patch(Mesh* m, Point p[4][4], f32 c[4][MAX_COMPONENTS]) {
    Vertex g[PATCH_STEPS + 1][PATCH_STEPS + 1];
    for (int i = 0; i <= PATCH_STEPS; i++)
        for (int j = 0; j <= PATCH_STEPS; j++) {
            f32 u = (f32)i / PATCH_STEPS, v = (f32)j / PATCH_STEPS, a[4], b[4];
            bernstein(u, a);
            bernstein(v, b);
            Point o = {0, 0};
            for (int k = 0; k < 4; k++)
                for (int l = 0; l < 4; l++) {
                    o.x += a[k] * b[l] * p[k][l].x;
                    o.y += a[k] * b[l] * p[k][l].y;
                }
            g[i][j].p = o;
            for (int k = 0; k < m->n; k++)
                g[i][j].c[k] = (1 - u) * ((1 - v) * c[0][k] + v * c[1][k]) +
                               u * ((1 - v) * c[3][k] + v * c[2][k]);
        }
    for (int i = 0; i < PATCH_STEPS; i++)
        for (int j = 0; j < PATCH_STEPS; j++) {
            triangle(m, &g[i][j], &g[i + 1][j], &g[i][j + 1]);
            triangle(m, &g[i + 1][j], &g[i][j + 1], &g[i + 1][j + 1]);
        }
}

/**
 * Find the inner control points of a Coons patch from those on its edge.
 * @param p (Point[4][4])
 * @return (void)
 */
static void coons_inner(Point p[4][4]) {
#define INNER(ax, field, r, c, R, C, r3, c3)                                                       \
    p[r][c].field = (-4 * p[R][C].field + 6 * (p[R][c].field + p[r][C].field) -                    \
                     2 * (p[R][c3].field + p[r3][C].field) +                                       \
                     3 * (p[r3][c].field + p[r][c3].field) - p[r3][c3].field) /                    \
                    9
    INNER(0, x, 1, 1, 0, 0, 3, 3);
    INNER(0, y, 1, 1, 0, 0, 3, 3);
    INNER(0, x, 1, 2, 0, 3, 3, 0);
    INNER(0, y, 1, 2, 0, 3, 3, 0);
    INNER(0, x, 2, 1, 3, 0, 0, 3);
    INNER(0, y, 2, 1, 3, 0, 0, 3);
    INNER(0, x, 2, 2, 3, 3, 0, 0);
    INNER(0, y, 2, 2, 3, 3, 0, 0);
#undef INNER
}

/**
 * Draw Coons patches (type 6) or tensor patches (type 7).
 * @param m (Mesh*)
 * @param r (Reader*)
 * @param tensor (bool)
 * @return (void)
 */
static void patches(Mesh* m, Reader* r, bool tensor) {
    static const u8 at[16][2] = {{0, 0}, {0, 1}, {0, 2}, {0, 3}, {1, 3}, {2, 3}, {3, 3}, {3, 2},
                                 {3, 1}, {3, 0}, {2, 0}, {1, 0}, {1, 1}, {1, 2}, {2, 2}, {2, 1}};
    Point p[4][4]             = {0}, old[4][4];
    f32 c[4][MAX_COMPONENTS]  = {0}, oc[4][MAX_COMPONENTS];
    bool any                  = false;
    while (r->at + (u64)r->bf < r->n && m->drawn < MAX_TRIANGLES && !pdf_late(m->s->d)) {
        int flag = read_flag(r), first = 0, color = 0;
        if (flag && any) {
            memcpy(old, p, sizeof p);
            memcpy(oc, c, sizeof c);
            for (int i = 0; i < 4; i++) {
                const u8* from        = at[(3 * flag + i) % 12];
                p[at[i][0]][at[i][1]] = old[from[0]][from[1]];
            }
            memcpy(c[0], oc[flag], sizeof c[0]);
            memcpy(c[1], oc[(flag + 1) % 4], sizeof c[1]);
            first = 4;
            color = 2;
        }
        for (int i = first; i < (tensor ? 16 : 12); i++)
            p[at[i][0]][at[i][1]] = read_point(r);
        for (int i = color; i < 4; i++)
            read_numbers(r, c[i]);
        next_byte(r);
        if (!tensor)
            coons_inner(p);
        draw_patch(m, p, c);
        any = true;
    }
}

/**
 * Fill the clip with a mesh (types 4 to 7).
 * @param s (const Shading*)
 * @param c (Canvas*)
 * @param to_user (Mat)
 * @param type (int)
 * @return (void)
 */
static void fill_mesh(const Shading* s, Canvas* c, Mat to_user, int type) {
    PdfFile* d                      = s->d;
    Buf b                           = {0};
    f32 dec[4 + 2 * MAX_COMPONENTS] = {0};
    Sheet h;
    if (s->dict.kind != PO_STREAM || !sheet_open(&h, c, to_user))
        return;
    pdf_decode(d, s->dict, &b);
    pdf_numbers(d, pdf_get(d, s->dict, "Decode"), dec, ARRAY_LEN(dec));
    Mesh m   = {.s = s, .h = &h, .n = s->nfn ? 1 : s->cs->n};
    Reader r = {.p     = (const u8*)b.p,
                .n     = (u64)b.n * 8,
                .bc    = CLAMP(obj_int(pdf_get(d, s->dict, "BitsPerCoordinate"), 16), 1, 32),
                .bv    = CLAMP(obj_int(pdf_get(d, s->dict, "BitsPerComponent"), 8), 1, 16),
                .bf    = CLAMP(obj_int(pdf_get(d, s->dict, "BitsPerFlag"), 8), 1, 8),
                .dec   = dec,
                .ncomp = m.n};
    if (type == 4)
        free_triangles(&m, &r);
    else if (type == 5)
        lattice(&m, &r, obj_int(pdf_get(d, s->dict, "VerticesPerRow"), 0));
    else
        patches(&m, &r, type == 7);
    buf_free(&b);
    sheet_close(&h, c);
}

/**
 * Fill the clip of a canvas with a shading. to_user: from its space to that of the canvas.
 * background: its Background colour goes beneath, as it does for patterns.
 * @param d (PdfFile*)
 * @param c (Canvas*)
 * @param shading (Obj)
 * @param resources (Obj)
 * @param to_user (Mat)
 * @param alpha (f32)
 * @param background (bool)
 * @return (void)
 */
void shade_fill(PdfFile* d, Canvas* c, Obj shading, Obj resources, Mat to_user, f32 alpha,
                bool background) {
    Shading s = {.d = d, .dict = shading, .alpha = alpha};
    if (shading.kind != PO_DICT && shading.kind != PO_STREAM)
        return;
    s.cs = cs_new(d, pdf_get(d, shading, "ColorSpace"), resources);
    read_functions(&s);
    f32 bg[MAX_COMPONENTS] = {0};
    canvas_save(c);
    if (background && s.cs->n &&
        pdf_numbers(d, pdf_get(d, shading, "Background"), bg, s.cs->n) == s.cs->n) {
        Color col = cs_color(s.cs, bg);
        col.a     = alpha;
        Paint p   = paint_color(col);
        canvas_fill_rect(c, canvas_clip_bounds(c), &p);
    }
    f32 box[4];
    if (pdf_numbers(d, pdf_get(d, shading, "BBox"), box, 4) == 4) {
        Path q = {0}, moved = {0};
        path_rect(&q, (Rect){MIN(box[0], box[2]), MIN(box[1], box[3]), fabsf(box[2] - box[0]),
                             fabsf(box[3] - box[1])});
        path_append(&moved, &q, to_user);
        canvas_clip_path(c, &moved, false);
        path_free(&q);
        path_free(&moved);
    }
    int type = obj_int(pdf_get(d, shading, "ShadingType"), 0);
    if (type == 1)
        fill_function(&s, c, to_user);
    else if (type == 2 || type == 3)
        fill_gradient(&s, c, to_user, type == 3);
    else if (type >= 4 && type <= 7)
        fill_mesh(&s, c, to_user, type);
    canvas_restore(c);
    for (int i = 0; i < s.nfn; i++)
        function_free(s.fn[i]);
    cs_free(s.cs);
}
