#include "geometry.h"

#define GEO ((GeoObj*)w->self)

/**
 * Tracer of points, rects and matrices: the owner that is told about writes.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void geo_trace(JSTracer* t, void* p) { js_trace(t, ((GeoObj*)p)->owner); }

static const f64 ident[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

/**
 * Structured clone of a point, rect or matrix into window to.
 * @param to (Web*)
 * @param self (void*)
 * @return (JSValue)
 */
static JSValue geo_clone(Web* to, void* self) {
    GeoObj *g = self, *n = web_obj_new(to, g->o.iface, sizeof *n);
    memcpy(n->v, g->v, sizeof n->v);
    n->flat = g->flat;
    return n->o.self;
}

/**
 * Serialize a point, rect or matrix: 16 doubles and the is2D flag.
 * @param w (Web*)
 * @param self (void*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool geo_save(Web* w, void* self, Buf* out) {
    GeoObj* g = self;
    buf_put(out, g->v, sizeof g->v);
    buf_putc(out, g->flat);
    return true;
}

/**
 * Make an object of interface id from what geo_save() wrote; null when the size is wrong.
 * @param to (Web*)
 * @param id (WebIfaceId)
 * @param b (Str)
 * @return (JSValue)
 */
static JSValue geo_load(Web* to, WebIfaceId id, Str b) {
    if (b.n != sizeof(f64) * 16 + 1)
        return JS_NULL;
    GeoObj* n = web_obj_new(to, id, sizeof *n);
    memcpy(n->v, b.p, sizeof n->v);
    n->flat = b.p[b.n - 1];
    return n->o.self;
}

WEB_CLASS(DOMPointReadOnly, .trace = geo_trace, .clone = geo_clone, .save = geo_save,
          .load = geo_load);
WEB_CLASS(DOMPoint, .trace = geo_trace, .clone = geo_clone, .save = geo_save, .load = geo_load);
WEB_CLASS(DOMRectReadOnly, .trace = geo_trace, .clone = geo_clone, .save = geo_save,
          .load = geo_load);
WEB_CLASS(DOMRect, .trace = geo_trace, .clone = geo_clone, .save = geo_save, .load = geo_load);
WEB_CLASS(DOMMatrixReadOnly, .trace = geo_trace, .clone = geo_clone, .save = geo_save,
          .load = geo_load);
WEB_CLASS(DOMMatrix, .trace = geo_trace, .clone = geo_clone, .save = geo_save, .load = geo_load);

/**
 * Make a point, rect or matrix from 4 or 16 numbers; NULL gives zeros or the identity.
 * @param w (Web*)
 * @param id (WebIfaceId)
 * @param v (const f64*)
 * @return (GeoObj*)
 */
GeoObj* web_geo_new(Web* w, WebIfaceId id, const f64* v) {
    GeoObj* g = web_obj_new(w, id, sizeof *g);
    bool mat  = web_is_a(id, WI_DOMMatrixReadOnly);
    if (mat) {
        memcpy(g->v, v ? v : ident, sizeof g->v);
        g->flat = true;
    } else if (v)
        memcpy(g->v, v, 4 * sizeof *v);
    return g;
}

/**
 * Make a DOMRect.
 * @param w (Web*)
 * @param x (f64)
 * @param y (f64)
 * @param width (f64)
 * @param height (f64)
 * @return (JSValue)
 */
JSValue web_rect_js(Web* w, f64 x, f64 y, f64 width, f64 height) {
    return web_geo_new(w, WI_DOMRect, (f64[4]){x, y, width, height})->o.self;
}

/**
 * Make a DOMPoint in the plane, with z 0 and w 1.
 * @param w (Web*)
 * @param x (f64)
 * @param y (f64)
 * @return (JSValue)
 */
JSValue web_point_js(Web* w, f64 x, f64 y) {
    return web_geo_new(w, WI_DOMPoint, (f64[4]){x, y, 0, 1})->o.self;
}

/**
 * Make a two-dimensional DOMMatrix from m.
 * @param w (Web*)
 * @param m (Mat)
 * @return (JSValue)
 */
JSValue web_matrix_js(Web* w, Mat m) {
    return web_geo_new(w, WI_DOMMatrix,
                       (f64[16]){m.a, m.b, 0, 0, m.c, m.d, 0, 0, 0, 0, 1, 0, m.e, m.f, 0, 1})
        ->o.self;
}

/**
 * Throw NoModificationAllowedError for a write to a read-only object.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue refuse(WCall* w) {
    return web_fail(w, "NoModificationAllowedError", "The object is read-only.");
}

/**
 * Setter of number i; a matrix stops being 2D when a 3D member leaves its identity value.
 * @param w (WCall*)
 * @param i (int)
 * @return (JSValue)
 */
static JSValue put(WCall* w, int i) {
    GeoObj* g = GEO;
    if (g->frozen)
        return refuse(w);
    g->v[i] = w->a[0].d;
    if (web_is_a(g->o.iface, WI_DOMMatrixReadOnly)) {
        static const u8 depth[] = {2, 3, 6, 7, 8, 9, 11, 14};
        for (size_t k = 0; k < sizeof depth; k++)
            if (depth[k] == i && w->a[0].d != 0)
                g->flat = false;
        if ((i == 10 || i == 15) && w->a[0].d != 1)
            g->flat = false;
    }
    if (g->changed)
        g->changed(g);
    return JS_UNDEFINED;
}

#define READ(I, m, i)                                                                              \
    WEB_GET(I, m) { return js_number(GEO->v[i]); }
#define WRITE(I, m, i)                                                                             \
    WEB_GET(I, m) { return js_number(GEO->v[i]); }                                                 \
    WEB_SET(I, m) { return put(w, i); }

/**
 * Constructor of points and rects: four numbers from the arguments.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue four(WCall* w) {
    GeoObj* g = web_obj_new_ctor(w, sizeof *g);
    if (!g)
        return JS_EXCEPTION;
    for (int i = 0; i < 4; i++)
        g->v[i] = w->a[i].d;
    return g->o.self;
}

/**
 * Make an object of interface id from four converted numbers.
 * @param w (WCall*)
 * @param id (WebIfaceId)
 * @param d (const WVal*)
 * @return (JSValue)
 */
static JSValue from_dict(WCall* w, WebIfaceId id, const WVal* d) {
    return web_geo_new(w->w, id, (f64[4]){d[0].d, d[1].d, d[2].d, d[3].d})->o.self;
}

/**
 * A DOMPointInit has w x y z in order of conversion; these are its members in order of the struct.
 * @param d (const WVal*)
 * @param v (f64[4])
 * @return (void)
 */
static void point_of(const WVal* d, f64 v[4]) {
    v[0] = d[WD_DOMPointInit_x].d;
    v[1] = d[WD_DOMPointInit_y].d;
    v[2] = d[WD_DOMPointInit_z].d;
    v[3] = d[WD_DOMPointInit_w].d;
}

/**
 * Make a point of interface id from a DOMPointInit argument.
 * @param w (WCall*)
 * @param id (WebIfaceId)
 * @return (JSValue)
 */
static JSValue point_from(WCall* w, WebIfaceId id) {
    f64 v[4];
    point_of(w->a[0].dict, v);
    return web_geo_new(w->w, id, v)->o.self;
}

WEB_CTOR(DOMPointReadOnly) { return four(w); }

WEB_CTOR(DOMPoint) { return four(w); }

WEB_OP(DOMPointReadOnly, fromPoint) { return point_from(w, WI_DOMPointReadOnly); }

WEB_OP(DOMPoint, fromPoint) { return point_from(w, WI_DOMPoint); }
READ(DOMPointReadOnly, x, 0)
READ(DOMPointReadOnly, y, 1)
READ(DOMPointReadOnly, z, 2)
READ(DOMPointReadOnly, w, 3)
WRITE(DOMPoint, x, 0)
WRITE(DOMPoint, y, 1)
WRITE(DOMPoint, z, 2)
WRITE(DOMPoint, w, 3)

/**
 * Make a rect of interface id from a DOMRectInit argument.
 * @param w (WCall*)
 * @param id (WebIfaceId)
 * @return (JSValue)
 */
static JSValue rect_from(WCall* w, WebIfaceId id) {
    const WVal* d = w->a[0].dict;
    return from_dict(w, id,
                     (WVal[4]){d[WD_DOMRectInit_x], d[WD_DOMRectInit_y], d[WD_DOMRectInit_width],
                               d[WD_DOMRectInit_height]});
}

/**
 * Return the smaller number, NaN if either is NaN ("NaN-safe minimum").
 * @param a (f64)
 * @param b (f64)
 * @return (f64)
 */
static f64 lo(f64 a, f64 b) { return isnan(a) || isnan(b) ? NAN : a < b ? a : b; }

/**
 * Return the larger number, NaN if either is NaN ("NaN-safe maximum").
 * @param a (f64)
 * @param b (f64)
 * @return (f64)
 */
static f64 hi(f64 a, f64 b) { return isnan(a) || isnan(b) ? NAN : a > b ? a : b; }

WEB_CTOR(DOMRectReadOnly) { return four(w); }

WEB_CTOR(DOMRect) { return four(w); }

WEB_OP(DOMRectReadOnly, fromRect) { return rect_from(w, WI_DOMRectReadOnly); }

WEB_OP(DOMRect, fromRect) { return rect_from(w, WI_DOMRect); }
READ(DOMRectReadOnly, x, 0)
READ(DOMRectReadOnly, y, 1)
READ(DOMRectReadOnly, width, 2)
READ(DOMRectReadOnly, height, 3)
WRITE(DOMRect, x, 0)
WRITE(DOMRect, y, 1)
WRITE(DOMRect, width, 2)
WRITE(DOMRect, height, 3)

WEB_GET(DOMRectReadOnly, left) { return js_number(lo(GEO->v[0], GEO->v[0] + GEO->v[2])); }

WEB_GET(DOMRectReadOnly, top) { return js_number(lo(GEO->v[1], GEO->v[1] + GEO->v[3])); }

WEB_GET(DOMRectReadOnly, right) { return js_number(hi(GEO->v[0], GEO->v[0] + GEO->v[2])); }

WEB_GET(DOMRectReadOnly, bottom) { return js_number(hi(GEO->v[1], GEO->v[1] + GEO->v[3])); }

typedef struct RectList {
    WebObj o;
    JSValue* p;
    u32 n;
} RectList;

/**
 * Tracer of DOMRectList: its rects.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void list_trace(JSTracer* t, void* p) {
    RectList* l = p;
    for (u32 i = 0; i < l->n; i++)
        js_trace(t, l->p[i]);
}

/**
 * Finalizer of DOMRectList: free the array of rects.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void list_finalize(JSRuntime* rt, void* p) { free(((RectList*)p)->p); }

/**
 * Return the number of rects, for indexed access.
 * @param w (Web*)
 * @param self (void*)
 * @return (u32)
 */
static u32 list_length(Web* w, void* self) { return ((RectList*)self)->n; }

/**
 * Return rect i, or JS_EMPTY past the end.
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue list_item(Web* w, void* self, u32 i) {
    RectList* l = self;
    return i < l->n ? l->p[i] : JS_EMPTY;
}

static const WebLegacy list_legacy = {.length = list_length, .item = list_item};
WEB_CLASS(DOMRectList, .trace = list_trace, .finalize = list_finalize, .legacy = &list_legacy);

WEB_GET(DOMRectList, length) { return js_number(((RectList*)w->self)->n); }

WEB_OP(DOMRectList, item) {
    JSValue v = list_item(w->w, w->self, w->a[0].u);
    return v ? v : JS_NULL;
}

/**
 * Make a DOMRectList with a DOMRect for each of the n rects.
 * @param w (Web*)
 * @param r (const Rect*)
 * @param n (u32)
 * @return (JSValue)
 */
JSValue web_rect_list(Web* w, const Rect* r, u32 n) {
    RectList* l = web_obj_new(w, WI_DOMRectList, sizeof *l);
    l->p        = xcalloc(n ? n : 1, sizeof *l->p);
    for (u32 i = 0; i < n; i++) {
        JSValue v = web_rect_js(w, r[i].x, r[i].y, r[i].w, r[i].h);
        l->p[i]   = v;
        l->n      = i + 1;
    }
    return l->o.self;
}

typedef struct Quad {
    WebObj o;
    JSValue p[4];
} Quad;

#define QUAD ((Quad*)w->self)

/**
 * Tracer of DOMQuad: its four points.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void quad_trace(JSTracer* t, void* p) {
    for (int i = 0; i < 4; i++)
        js_trace(t, ((Quad*)p)->p[i]);
}

/**
 * Fill q with four new DOMPoints from v and return its JS value.
 * @param w (Web*)
 * @param q (Quad*)
 * @param v (const f64[4][4])
 * @return (JSValue)
 */
static JSValue quad_new(Web* w, Quad* q, const f64 v[4][4]) {
    for (int i = 0; i < 4; i++) {
        JSValue p = web_geo_new(w, WI_DOMPoint, v[i])->o.self;
        q->p[i]   = p;
    }
    return q->o.self;
}

/**
 * Read the coordinates of the four points, which script may have changed.
 * @param q (const Quad*)
 * @param v (f64[4][4])
 * @return (void)
 */
static void quad_points(const Quad* q, f64 v[4][4]) {
    for (int i = 0; i < 4; i++)
        memcpy(v[i], ((GeoObj*)web_unwrap(q->p[i], WI_DOMPoint))->v, sizeof v[i]);
}

/**
 * Structured clone of a DOMQuad into window to.
 * @param to (Web*)
 * @param self (void*)
 * @return (JSValue)
 */
static JSValue quad_clone(Web* to, void* self) {
    f64 v[4][4];
    quad_points(self, v);
    return quad_new(to, web_obj_new(to, WI_DOMQuad, sizeof(Quad)), v);
}

/**
 * Serialize a DOMQuad as 16 doubles.
 * @param w (Web*)
 * @param self (void*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool quad_save(Web* w, void* self, Buf* out) {
    f64 v[4][4];
    quad_points(self, v);
    buf_put(out, v, sizeof v);
    return true;
}

/**
 * Make a DOMQuad from what quad_save() wrote; null when the size is wrong.
 * @param to (Web*)
 * @param id (WebIfaceId)
 * @param b (Str)
 * @return (JSValue)
 */
static JSValue quad_load(Web* to, WebIfaceId id, Str b) {
    f64 v[4][4];
    if (b.n != sizeof v)
        return JS_NULL;
    memcpy(v, b.p, sizeof v);
    return quad_new(to, web_obj_new(to, WI_DOMQuad, sizeof(Quad)), v);
}

WEB_CLASS(DOMQuad, .trace = quad_trace, .clone = quad_clone, .save = quad_save, .load = quad_load);

WEB_CTOR(DOMQuad) {
    Quad* q = web_obj_new_ctor(w, sizeof *q);
    if (!q)
        return JS_EXCEPTION;
    f64 v[4][4];
    for (int i = 0; i < 4; i++)
        point_of(w->a[i].dict, v[i]);
    return quad_new(w->w, q, v);
}

WEB_OP(DOMQuad, fromRect) {
    const WVal* d = w->a[0].dict;
    f64 x = d[WD_DOMRectInit_x].d, y = d[WD_DOMRectInit_y].d, r = x + d[WD_DOMRectInit_width].d,
        b = y + d[WD_DOMRectInit_height].d;
    return quad_new(w->w, web_obj_new(w->w, WI_DOMQuad, sizeof(Quad)),
                    (f64[4][4]){{x, y, 0, 1}, {r, y, 0, 1}, {r, b, 0, 1}, {x, b, 0, 1}});
}

WEB_OP(DOMQuad, fromQuad) {
    static const u8 at[4] = {WD_DOMQuadInit_p1, WD_DOMQuadInit_p2, WD_DOMQuadInit_p3,
                             WD_DOMQuadInit_p4};
    f64 v[4][4];
    for (int i = 0; i < 4; i++) {
        const WVal* p = &w->a[0].dict[at[i]];
        if (p->has)
            point_of(p->dict, v[i]);
        else
            memcpy(v[i], (f64[4]){0, 0, 0, 1}, sizeof v[i]);
    }
    return quad_new(w->w, web_obj_new(w->w, WI_DOMQuad, sizeof(Quad)), v);
}

WEB_GET(DOMQuad, p1) { return QUAD->p[0]; }

WEB_GET(DOMQuad, p2) { return QUAD->p[1]; }

WEB_GET(DOMQuad, p3) { return QUAD->p[2]; }

WEB_GET(DOMQuad, p4) { return QUAD->p[3]; }

WEB_OP(DOMQuad, getBounds) {
    f64 v[4][4];
    quad_points(QUAD, v);
    f64 l = v[0][0], r = l, t = v[0][1], b = t;
    for (int i = 1; i < 4; i++) {
        l = lo(l, v[i][0]);
        r = hi(r, v[i][0]);
        t = lo(t, v[i][1]);
        b = hi(b, v[i][1]);
    }
    return web_rect_js(w->w, l, t, r - l, b - t);
}

typedef struct M4 {
    f64 v[16];
    bool flat;
} M4;

/**
 * Copy the numbers and the is2D flag out of a matrix object.
 * @param g (const GeoObj*)
 * @return (M4)
 */
static M4 mat_of(const GeoObj* g) {
    M4 m;
    memcpy(m.v, g->v, sizeof m.v);
    m.flat = g->flat;
    return m;
}

/**
 * Return the matrix product x * y, which applies y first; 2D when both are.
 * @param x (const M4*)
 * @param y (const M4*)
 * @return (M4)
 */
static M4 mul(const M4* x, const M4* y) {
    M4 o;
    const f64 *a = x->v, *b = y->v;
    if (x->flat && y->flat)
        return (M4){{a[0] * b[0] + a[4] * b[1], a[1] * b[0] + a[5] * b[1], 0, 0,
                     a[0] * b[4] + a[4] * b[5], a[1] * b[4] + a[5] * b[5], 0, 0, 0, 0, 1, 0,
                     a[0] * b[12] + a[4] * b[13] + a[12], a[1] * b[12] + a[5] * b[13] + a[13], 0,
                     1},
                    true};
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++) {
            f64 s = 0;
            for (int k = 0; k < 4; k++)
                s += a[k * 4 + r] * b[c * 4 + k];
            o.v[c * 4 + r] = s;
        }
    o.flat = false;
    return o;
}

/**
 * Return the inverse; all NaN and not 2D when there is none.
 * @param m (const M4*)
 * @return (M4)
 */
static M4 invert(const M4* m) {
    const f64* a = m->v;
    M4 bad = {.flat = false}, o = {.flat = m->flat};
    for (int i = 0; i < 16; i++)
        bad.v[i] = NAN;
    if (m->flat) {
        f64 d = a[0] * a[5] - a[1] * a[4];
        if (d == 0 || !isfinite(d))
            return bad;
        f64 r[16] = {a[5] / d,
                     -a[1] / d,
                     0,
                     0,
                     -a[4] / d,
                     a[0] / d,
                     0,
                     0,
                     0,
                     0,
                     1,
                     0,
                     (a[4] * a[13] - a[5] * a[12]) / d,
                     (a[1] * a[12] - a[0] * a[13]) / d,
                     0,
                     1};
        memcpy(o.v, r, sizeof r);
        return o;
    }
    f64 s0 = a[0] * a[5] - a[4] * a[1], s1 = a[0] * a[6] - a[4] * a[2],
        s2 = a[0] * a[7] - a[4] * a[3], s3 = a[1] * a[6] - a[5] * a[2],
        s4 = a[1] * a[7] - a[5] * a[3], s5 = a[2] * a[7] - a[6] * a[3];
    f64 c5 = a[10] * a[15] - a[14] * a[11], c4 = a[9] * a[15] - a[13] * a[11],
        c3 = a[9] * a[14] - a[13] * a[10], c2 = a[8] * a[15] - a[12] * a[11],
        c1 = a[8] * a[14] - a[12] * a[10], c0 = a[8] * a[13] - a[12] * a[9];
    f64 d = s0 * c5 - s1 * c4 + s2 * c3 + s3 * c2 - s4 * c1 + s5 * c0;
    if (d == 0 || !isfinite(d))
        return bad;
    f64 r[16] = {a[5] * c5 - a[6] * c4 + a[7] * c3,     -a[1] * c5 + a[2] * c4 - a[3] * c3,
                 a[13] * s5 - a[14] * s4 + a[15] * s3,  -a[9] * s5 + a[10] * s4 - a[11] * s3,
                 -a[4] * c5 + a[6] * c2 - a[7] * c1,    a[0] * c5 - a[2] * c2 + a[3] * c1,
                 -a[12] * s5 + a[14] * s2 - a[15] * s1, a[8] * s5 - a[10] * s2 + a[11] * s1,
                 a[4] * c4 - a[5] * c2 + a[7] * c0,     -a[0] * c4 + a[1] * c2 - a[3] * c0,
                 a[12] * s4 - a[13] * s2 + a[15] * s0,  -a[8] * s4 + a[9] * s2 - a[11] * s0,
                 -a[4] * c3 + a[5] * c1 - a[6] * c0,    a[0] * c3 - a[1] * c1 + a[2] * c0,
                 -a[12] * s3 + a[13] * s1 - a[14] * s0, a[8] * s3 - a[9] * s1 + a[10] * s0};
    for (int i = 0; i < 16; i++)
        o.v[i] = r[i] / d;
    return o;
}

/**
 * Return the identity matrix.
 * @return (M4)
 */
static M4 unit(void) {
    M4 m;
    memcpy(m.v, ident, sizeof m.v);
    m.flat = true;
    return m;
}

/**
 * Return the matrix that moves by x, y, z; 2D when z is 0.
 * @param x (f64)
 * @param y (f64)
 * @param z (f64)
 * @return (M4)
 */
static M4 translation(f64 x, f64 y, f64 z) {
    M4 m    = unit();
    m.v[12] = x;
    m.v[13] = y;
    m.v[14] = z;
    m.flat  = z == 0;
    return m;
}

/**
 * Return the matrix that scales by x, y, z; 2D when z is 1.
 * @param x (f64)
 * @param y (f64)
 * @param z (f64)
 * @return (M4)
 */
static M4 scaling(f64 x, f64 y, f64 z) {
    M4 m    = unit();
    m.v[0]  = x;
    m.v[5]  = y;
    m.v[10] = z;
    m.flat  = z == 1;
    return m;
}

/**
 * Compute sine and cosine of an angle in degrees, exact at quarter turns.
 * @param deg (f64)
 * @param s (f64*)
 * @param c (f64*)
 * @return (void)
 */
static void sincos_deg(f64 deg, f64* s, f64* c) {
    f64 q = fmod(deg, 360);
    *s    = sin(q * M_PI / 180);
    *c    = cos(q * M_PI / 180);
    if (fmod(q, 90) == 0) {
        *s = round(*s);
        *c = round(*c);
    }
}

/**
 * Return the rotation by deg degrees about the axis (x, y, z); the identity for a zero axis.
 * @param x (f64)
 * @param y (f64)
 * @param z (f64)
 * @param deg (f64)
 * @return (M4)
 */
static M4 rotation(f64 x, f64 y, f64 z, f64 deg) {
    M4 m   = unit();
    f64 l  = sqrt(x * x + y * y + z * z), s, c;
    m.flat = x == 0 && y == 0;
    if (l == 0)
        return m;
    x /= l;
    y /= l;
    z /= l;
    sincos_deg(deg, &s, &c);
    if (m.flat) {
        s *= z;
        m.v[0] = c;
        m.v[1] = s;
        m.v[4] = -s;
        m.v[5] = c;
        return m;
    }
    f64 o     = 1 - c;
    f64 r[12] = {c + x * x * o,     y * x * o + z * s, z * x * o - y * s, 0,
                 x * y * o - z * s, c + y * y * o,     z * y * o + x * s, 0,
                 x * z * o + y * s, y * z * o - x * s, c + z * z * o,     0};
    memcpy(m.v, r, sizeof r);
    return m;
}

/**
 * "Validate and fixup". false = threw
 * @param w (WCall*)
 * @param d (const WVal*)
 * @param m (M4*)
 * @return (bool)
 */
static bool mat_dict(WCall* w, const WVal* d, M4* m) {
    static const u8 two[6][3]   = {{WD_DOMMatrixInit_a, WD_DOMMatrixInit_m11, 0},
                                   {WD_DOMMatrixInit_b, WD_DOMMatrixInit_m12, 1},
                                   {WD_DOMMatrixInit_c, WD_DOMMatrixInit_m21, 4},
                                   {WD_DOMMatrixInit_d, WD_DOMMatrixInit_m22, 5},
                                   {WD_DOMMatrixInit_e, WD_DOMMatrixInit_m41, 12},
                                   {WD_DOMMatrixInit_f, WD_DOMMatrixInit_m42, 13}};
    static const u8 deep[10][2] = {{WD_DOMMatrixInit_m13, 2},  {WD_DOMMatrixInit_m14, 3},
                                   {WD_DOMMatrixInit_m23, 6},  {WD_DOMMatrixInit_m24, 7},
                                   {WD_DOMMatrixInit_m31, 8},  {WD_DOMMatrixInit_m32, 9},
                                   {WD_DOMMatrixInit_m33, 10}, {WD_DOMMatrixInit_m34, 11},
                                   {WD_DOMMatrixInit_m43, 14}, {WD_DOMMatrixInit_m44, 15}};
    *m                          = unit();
    for (int i = 0; i < 6; i++) {
        const WVal *s = &d[two[i][0]], *l = &d[two[i][1]];
        if (s->has && l->has && s->d != l->d && !(isnan(s->d) && isnan(l->d))) {
            web_type_error(w, "Property mismatch on matrix initialization.");
            return false;
        }
        if (l->has)
            m->v[two[i][2]] = l->d;
        else if (s->has)
            m->v[two[i][2]] = s->d;
    }
    bool flat = true;
    for (int i = 0; i < 10; i++) {
        f64 x   = d[deep[i][0]].d;
        int k   = deep[i][1];
        m->v[k] = x;
        if (x != ident[k])
            flat = false;
    }
    const WVal* is2d = &d[WD_DOMMatrixInit_is2D];
    if (is2d->has && is2d->b && !flat) {
        web_type_error(w, "The is2D member is set to true but the input matrix is a 3d matrix.");
        return false;
    }
    m->flat = is2d->has ? is2d->b : flat;
    return true;
}

/**
 * Make a matrix object of interface id from m.
 * @param w (Web*)
 * @param id (WebIfaceId)
 * @param m (const M4*)
 * @return (JSValue)
 */
static JSValue mat_js(Web* w, WebIfaceId id, const M4* m) {
    GeoObj* g = web_geo_new(w, id, m->v);
    g->flat   = m->flat;
    return g->o.self;
}

/**
 * Parse a CSS transform list into m; false when it threw, always so in workers.
 * @param w (WCall*)
 * @param s (Str)
 * @param m (M4*)
 * @return (bool)
 */
static bool mat_text(WCall* w, Str s, M4* m) {
    if (!w->w->doc) {
        web_type_error(w, "DOMMatrix can't be constructed with strings on workers.");
        return false;
    }
    if (css_parse_matrix(s, m->v, &m->flat))
        return true;
    web_fail(w, "SyntaxError", "Failed to parse '" STR_FMT "'.", STR_ARG(s));
    return false;
}

/**
 * Constructor of matrices: from nothing, 6 or 16 numbers, or a CSS transform string.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue mat_ctor(WCall* w) {
    M4 m          = unit();
    const WVal* a = &w->a[0];
    if (a->has && a->kind == WT_SEQ) {
        u32 n = a->seq.n;
        if (n != 6 && n != 16)
            return web_type_error(w, "The sequence must contain 6 elements for a 2D matrix or 16 "
                                     "elements for a 3D matrix.");
        static const u8 two[6] = {0, 1, 4, 5, 12, 13};
        for (u32 i = 0; i < n; i++)
            m.v[n == 6 ? two[i] : i] = a->seq.v[i].d;
        m.flat = n == 6;
    } else if (a->has && a->kind == WT_STR && !mat_text(w, a->s, &m))
        return JS_EXCEPTION;
    GeoObj* g = web_obj_new_ctor(w, sizeof *g);
    if (!g)
        return JS_EXCEPTION;
    memcpy(g->v, m.v, sizeof g->v);
    g->flat = m.flat;
    return g->o.self;
}

WEB_CTOR(DOMMatrixReadOnly) { return mat_ctor(w); }

WEB_CTOR(DOMMatrix) { return mat_ctor(w); }

/**
 * Make a matrix of interface id from a DOMMatrixInit argument.
 * @param w (WCall*)
 * @param id (WebIfaceId)
 * @return (JSValue)
 */
static JSValue from_matrix(WCall* w, WebIfaceId id) {
    M4 m;
    return mat_dict(w, w->a[0].dict, &m) ? mat_js(w->w, id, &m) : JS_EXCEPTION;
}

/**
 * Make a matrix of interface id from a Float32Array or Float64Array of 6 or 16 numbers.
 * @param w (WCall*)
 * @param id (WebIfaceId)
 * @param f32s (bool)
 * @return (JSValue)
 */
static JSValue from_array(WCall* w, WebIfaceId id, bool f32s) {
    u8* p;
    size_t n;
    JSArrayType t;
    bool view;
    if (!js_buffer_bytes(w->a[0].v, &p, &n, &t, &view)) {
        p = NULL;
        n = 0;
    }
    n /= f32s ? sizeof(f32) : sizeof(f64);
    if (n != 6 && n != 16)
        return web_type_error(
            w,
            "The sequence must contain 6 elements for a 2D matrix or 16 elements a for 3D matrix.");
    M4 m                   = unit();
    static const u8 two[6] = {0, 1, 4, 5, 12, 13};
    for (size_t i = 0; i < n; i++) {
        f32 f;
        f64 d;
        if (f32s) {
            memcpy(&f, p + i * sizeof f, sizeof f);
            d = f;
        } else
            memcpy(&d, p + i * sizeof d, sizeof d);
        m.v[n == 6 ? two[i] : i] = d;
    }
    m.flat = n == 6;
    return mat_js(w->w, id, &m);
}

WEB_OP(DOMMatrixReadOnly, fromMatrix) { return from_matrix(w, WI_DOMMatrixReadOnly); }

WEB_OP(DOMMatrixReadOnly, fromFloat32Array) { return from_array(w, WI_DOMMatrixReadOnly, true); }

WEB_OP(DOMMatrixReadOnly, fromFloat64Array) { return from_array(w, WI_DOMMatrixReadOnly, false); }

WEB_OP(DOMMatrix, fromMatrix) { return from_matrix(w, WI_DOMMatrix); }

WEB_OP(DOMMatrix, fromFloat32Array) { return from_array(w, WI_DOMMatrix, true); }

WEB_OP(DOMMatrix, fromFloat64Array) { return from_array(w, WI_DOMMatrix, false); }
READ(DOMMatrixReadOnly, a, 0)
READ(DOMMatrixReadOnly, b, 1)
READ(DOMMatrixReadOnly, c, 4)
READ(DOMMatrixReadOnly, d, 5)
READ(DOMMatrixReadOnly, e, 12)
READ(DOMMatrixReadOnly, f, 13)
READ(DOMMatrixReadOnly, m11, 0)
READ(DOMMatrixReadOnly, m12, 1)
READ(DOMMatrixReadOnly, m13, 2)
READ(DOMMatrixReadOnly, m14, 3)
READ(DOMMatrixReadOnly, m21, 4)
READ(DOMMatrixReadOnly, m22, 5)
READ(DOMMatrixReadOnly, m23, 6)
READ(DOMMatrixReadOnly, m24, 7)
READ(DOMMatrixReadOnly, m31, 8)
READ(DOMMatrixReadOnly, m32, 9)
READ(DOMMatrixReadOnly, m33, 10)
READ(DOMMatrixReadOnly, m34, 11)
READ(DOMMatrixReadOnly, m41, 12)
READ(DOMMatrixReadOnly, m42, 13)
READ(DOMMatrixReadOnly, m43, 14)
READ(DOMMatrixReadOnly, m44, 15)
WRITE(DOMMatrix, a, 0)
WRITE(DOMMatrix, b, 1)
WRITE(DOMMatrix, c, 4)
WRITE(DOMMatrix, d, 5)
WRITE(DOMMatrix, e, 12)
WRITE(DOMMatrix, f, 13)
WRITE(DOMMatrix, m11, 0)
WRITE(DOMMatrix, m12, 1)
WRITE(DOMMatrix, m13, 2)
WRITE(DOMMatrix, m14, 3)
WRITE(DOMMatrix, m21, 4)
WRITE(DOMMatrix, m22, 5)
WRITE(DOMMatrix, m23, 6)
WRITE(DOMMatrix, m24, 7)
WRITE(DOMMatrix, m31, 8)
WRITE(DOMMatrix, m32, 9)
WRITE(DOMMatrix, m33, 10)
WRITE(DOMMatrix, m34, 11)
WRITE(DOMMatrix, m41, 12)
WRITE(DOMMatrix, m42, 13)
WRITE(DOMMatrix, m43, 14)
WRITE(DOMMatrix, m44, 15)

WEB_GET(DOMMatrixReadOnly, is2D) { return js_bool(GEO->flat); }

WEB_GET(DOMMatrixReadOnly, isIdentity) {
    for (int i = 0; i < 16; i++)
        if (GEO->v[i] != ident[i])
            return JS_FALSE;
    return JS_TRUE;
}

/**
 * Every operation is `this` times a matrix made from the arguments: a new object, or for the
 * ...Self ones this itself.
 * @param w (WCall*)
 * @param m (const M4*)
 * @return (JSValue)
 */
static JSValue store(WCall* w, const M4* m) {
    GeoObj* g = GEO;
    if (g->frozen)
        return refuse(w);
    memcpy(g->v, m->v, sizeof g->v);
    g->flat = m->flat;
    if (g->changed)
        g->changed(g);
    return w->this_val;
}

/**
 * Return `this` times n as a new DOMMatrix, or put it into `this` when self is set.
 * @param w (WCall*)
 * @param n (const M4*)
 * @param self (bool)
 * @return (JSValue)
 */
static JSValue times(WCall* w, const M4* n, bool self) {
    M4 m = mat_of(GEO), r = mul(&m, n);
    r.flat = m.flat && n->flat;
    return self ? store(w, &r) : mat_js(w->w, WI_DOMMatrix, &r);
}

#define A(i) (w->a[i].d)

/**
 * Multiply `this` by s taken about the origin (x, y, z).
 * @param w (WCall*)
 * @param s (M4)
 * @param x (f64)
 * @param y (f64)
 * @param z (f64)
 * @param self (bool)
 * @return (JSValue)
 */
static JSValue about(WCall* w, M4 s, f64 x, f64 y, f64 z, bool self) {
    if (x != 0 || y != 0 || z != 0) {
        M4 t = translation(x, y, z), b = translation(-x, -y, -z);
        s = mul(&t, &s);
        s = mul(&s, &b);
    }
    return times(w, &s, self);
}

/**
 * scale(x, y, z, origin): y defaults to x.
 * @param w (WCall*)
 * @param self (bool)
 * @return (JSValue)
 */
static JSValue op_scale(WCall* w, bool self) {
    return about(w, scaling(A(0), w->a[1].has ? A(1) : A(0), A(2)), A(3), A(4), A(5), self);
}

/**
 * scale3d(scale, origin): the same factor on all axes.
 * @param w (WCall*)
 * @param self (bool)
 * @return (JSValue)
 */
static JSValue op_scale3d(WCall* w, bool self) {
    return about(w, scaling(A(0), A(0), A(0)), A(1), A(2), A(3), self);
}

/**
 * rotate(x, y, z) in degrees; one argument alone turns about the z axis.
 * @param w (WCall*)
 * @param self (bool)
 * @return (JSValue)
 */
static JSValue op_rotate(WCall* w, bool self) {
    f64 x = A(0), y = w->a[1].has ? A(1) : 0, z = w->a[2].has ? A(2) : 0;
    if (!w->a[1].has && !w->a[2].has) {
        z = x;
        x = 0;
    }
    M4 r = rotation(0, 0, 1, z), ry = rotation(0, 1, 0, y), rx = rotation(1, 0, 0, x);
    if (y != 0)
        r = mul(&r, &ry);
    if (x != 0)
        r = mul(&r, &rx);
    return times(w, &r, self);
}

/**
 * rotateFromVector(x, y): turn by the angle between the x axis and the vector.
 * @param w (WCall*)
 * @param self (bool)
 * @return (JSValue)
 */
static JSValue op_vector(WCall* w, bool self) {
    M4 r = rotation(0, 0, 1, A(0) == 0 && A(1) == 0 ? 0 : atan2(A(1), A(0)) * 180 / M_PI);
    return times(w, &r, self);
}

/**
 * rotateAxisAngle(x, y, z, angle), the angle in degrees.
 * @param w (WCall*)
 * @param self (bool)
 * @return (JSValue)
 */
static JSValue op_axis(WCall* w, bool self) {
    M4 r = rotation(A(0), A(1), A(2), A(3));
    return times(w, &r, self);
}

/**
 * Skew by the argument in degrees, with the tangent at index at of the matrix.
 * @param w (WCall*)
 * @param at (int)
 * @param self (bool)
 * @return (JSValue)
 */
static JSValue op_skew(WCall* w, int at, bool self) {
    M4 r    = unit();
    r.v[at] = fmod(A(0), 180) == 0 ? 0 : tan(A(0) * M_PI / 180);
    return times(w, &r, self);
}

/**
 * skewX(degrees).
 * @param w (WCall*)
 * @param self (bool)
 * @return (JSValue)
 */
static JSValue op_skew_x(WCall* w, bool self) { return op_skew(w, 4, self); }

/**
 * skewY(degrees).
 * @param w (WCall*)
 * @param self (bool)
 * @return (JSValue)
 */
static JSValue op_skew_y(WCall* w, bool self) { return op_skew(w, 1, self); }

/**
 * translate(x, y, z).
 * @param w (WCall*)
 * @param self (bool)
 * @return (JSValue)
 */
static JSValue op_translate(WCall* w, bool self) {
    M4 t = translation(A(0), A(1), A(2));
    return times(w, &t, self);
}

/**
 * multiply(other): throws when the DOMMatrixInit is inconsistent.
 * @param w (WCall*)
 * @param self (bool)
 * @return (JSValue)
 */
static JSValue op_multiply(WCall* w, bool self) {
    M4 m;
    return mat_dict(w, w->a[0].dict, &m) ? times(w, &m, self) : JS_EXCEPTION;
}

#define BOTH(name, self, fn)                                                                       \
    WEB_OP(DOMMatrixReadOnly, name) { return fn(w, false); }                                       \
    WEB_OP(DOMMatrix, self) { return fn(w, true); }
BOTH(translate, translateSelf, op_translate)
BOTH(scale, scaleSelf, op_scale)
BOTH(scale3d, scale3dSelf, op_scale3d)
BOTH(rotate, rotateSelf, op_rotate)
BOTH(rotateFromVector, rotateFromVectorSelf, op_vector)
BOTH(rotateAxisAngle, rotateAxisAngleSelf, op_axis)
BOTH(skewX, skewXSelf, op_skew_x)
BOTH(skewY, skewYSelf, op_skew_y)
BOTH(multiply, multiplySelf, op_multiply)

WEB_OP(DOMMatrixReadOnly, scaleNonUniform) {
    M4 s = scaling(A(0), A(1), 1);
    return times(w, &s, false);
}

WEB_OP(DOMMatrixReadOnly, flipX) {
    M4 s = scaling(-1, 1, 1);
    return times(w, &s, false);
}

WEB_OP(DOMMatrixReadOnly, flipY) {
    M4 s = scaling(1, -1, 1);
    return times(w, &s, false);
}

WEB_OP(DOMMatrixReadOnly, inverse) {
    M4 m = mat_of(GEO), i = invert(&m);
    return mat_js(w->w, WI_DOMMatrix, &i);
}

WEB_OP(DOMMatrix, invertSelf) {
    M4 m = mat_of(GEO), i = invert(&m);
    return store(w, &i);
}

WEB_OP(DOMMatrix, preMultiplySelf) {
    M4 n, m = mat_of(GEO);
    if (!mat_dict(w, w->a[0].dict, &n))
        return JS_EXCEPTION;
    M4 r   = mul(&n, &m);
    r.flat = m.flat && n.flat;
    return store(w, &r);
}

WEB_OP(DOMMatrix, setMatrixValue) {
    M4 m;
    return mat_text(w, w->a[0].s, &m) ? store(w, &m) : JS_EXCEPTION;
}

/**
 * Make a DOMPoint with p, given as x y z w, transformed by m.
 * @param w (WCall*)
 * @param m (const M4*)
 * @param p (const f64[4])
 * @return (JSValue)
 */
static JSValue transform(WCall* w, const M4* m, const f64 p[4]) {
    f64 o[4];
    const f64* a = m->v;
    if (m->flat && p[2] == 0 && p[3] == 1) {
        o[0] = a[0] * p[0] + a[4] * p[1] + a[12];
        o[1] = a[1] * p[0] + a[5] * p[1] + a[13];
        o[2] = p[2];
        o[3] = p[3];
    } else
        for (int r = 0; r < 4; r++) {
            o[r] = 0;
            for (int k = 0; k < 4; k++)
                o[r] += a[k * 4 + r] * p[k];
        }
    return web_geo_new(w->w, WI_DOMPoint, o)->o.self;
}

WEB_OP(DOMMatrixReadOnly, transformPoint) {
    f64 p[4];
    M4 m = mat_of(GEO);
    point_of(w->a[0].dict, p);
    return transform(w, &m, p);
}

WEB_OP(DOMPointReadOnly, matrixTransform) {
    M4 m;
    return mat_dict(w, w->a[0].dict, &m) ? transform(w, &m, GEO->v) : JS_EXCEPTION;
}

WEB_OP(DOMMatrixReadOnly, toFloat32Array) {
    f32 f[16];
    for (int i = 0; i < 16; i++)
        f[i] = (f32)GEO->v[i];
    return js_typed_array(w->cx, JS_F32, js_arraybuffer(w->cx, f, sizeof f), 0, 16);
}

WEB_OP(DOMMatrixReadOnly, toFloat64Array) {
    return js_typed_array(w->cx, JS_F64, js_arraybuffer(w->cx, GEO->v, sizeof GEO->v), 0, 16);
}

WEB_OP(DOMMatrixReadOnly, toString) {
    static const u8 two[6] = {0, 1, 4, 5, 12, 13};
    Buf b                  = {0};
    for (int i = 0; i < 16; i++)
        if (!isfinite(GEO->v[i]))
            return web_fail(w, "InvalidStateError",
                            "DOMMatrix cannot be serialized with NaN or Infinity values.");
    buf_puts(&b, GEO->flat ? S("matrix(") : S("matrix3d("));
    for (int i = 0; i < (GEO->flat ? 6 : 16); i++) {
        if (i)
            buf_puts(&b, S(", "));
        buf_puts(&b, js_str_atomic(w->cx,
                                   js_to_string(w->cx, js_number(GEO->v[GEO->flat ? two[i] : i]))));
    }
    buf_putc(&b, ')');
    JSValue v = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return v;
}
