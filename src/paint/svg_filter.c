#include "svg_int.h"

typedef struct IR {
    int x0, y0, x1, y1;
} IR;

/**
 * Return what two integer rectangles share, all 0 when that is nothing.
 * @param a (IR)
 * @param b (IR)
 * @return (IR)
 */
static IR ir_and(IR a, IR b) {
    IR r = {MAX(a.x0, b.x0), MAX(a.y0, b.y0), MIN(a.x1, b.x1), MIN(a.y1, b.y1)};
    if (r.x1 <= r.x0 || r.y1 <= r.y0)
        r = (IR){0, 0, 0, 0};
    return r;
}

/**
 * Round the edges of a rectangle to integers, clamped to a million either way.
 * @param r (Rect)
 * @return (IR)
 */
static IR ir_round(Rect r) {
#define I(v) ((int)CLAMP(v, -1e6f, 1e6f))
    return (IR){I(roundf(r.x)), I(roundf(r.y)), I(roundf(r.x + r.w)), I(roundf(r.y + r.h))};
#undef I
}

enum { MAX_PRIMS = 256 };

#define MAX_AREA 40e6f

struct FilterLayer {
    Cx outer;
    Canvas* inner;
    Surface* src;
    Mat to_px;
    Rect px;
    bool aligned;
    Element* e;
    const ComputedStyle* cs;
    Rect bbox;
};

static u8 lut_lin[256], lut_srgb[256];

/**
 * Fill the tables between sRGB and linear light, once.
 * @return (void)
 */
static void luts(void) {
    if (lut_lin[255])
        return;
    for (int i = 0; i < 256; i++) {
        f32 v = (f32)i / 255;
        lut_lin[i] =
            (u8)(255 * (v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f)) + 0.5f);
        lut_srgb[i] =
            (u8)(255 * (v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1 / 2.4f) - 0.055f) + 0.5f);
    }
}

/**
 * Multiply two values of 0 to 255 as fractions of 255, rounded.
 * @param a (u32)
 * @param b (u32)
 * @return (u32)
 */
static inline u32 mul255(u32 a, u32 b) {
    u32 t = a * b + 128;
    return (t + (t >> 8)) >> 8;
}

/**
 * Split a premultiplied pixel into plain b, g, r, a bytes, all 0 when it is transparent.
 * @param p (u32)
 * @param o (u8[4])
 * @return (void)
 */
static inline void unpremul(u32 p, u8 o[4]) {
    u32 a = p >> 24;
    o[3]  = (u8)a;
    if (!a) {
        o[0] = o[1] = o[2] = 0;
        return;
    }
    for (int k = 0; k < 3; k++) {
        u32 v = ((p >> (8 * k) & 255) * 255 + a / 2) / a;
        o[k]  = (u8)MIN(v, 255);
    }
}

/**
 * Pack plain b, g, r, a bytes into a premultiplied pixel.
 * @param v (const u8[4])
 * @return (u32)
 */
static inline u32 premul(const u8 v[4]) {
    u32 a = v[3];
    return a << 24 | mul255(v[2], a) << 16 | mul255(v[1], a) << 8 | mul255(v[0], a);
}

/**
 * Send the plain channels of each pixel through tables; al may be NULL to keep the alpha.
 * @param s (Surface*)
 * @param b (const u8*)
 * @param g (const u8*)
 * @param r (const u8*)
 * @param al (const u8*)
 * @return (void)
 */
static void map_channels(Surface* s, const u8* b, const u8* g, const u8* r, const u8* al) {
    for (int y = 0; y < s->h; y++) {
        u32 *p = s->px + (size_t)y * (size_t)s->stride, last = 0, out = 0;
        bool have = false;
        for (int x = 0; x < s->w; x++) {
            if (have && p[x] == last) {
                p[x] = out;
                continue;
            }
            u8 v[4];
            unpremul(last = p[x], v);
            v[0] = b[v[0]];
            v[1] = g[v[1]];
            v[2] = r[v[2]];
            if (al)
                v[3] = al[v[3]];
            p[x] = out = premul(v);
            have       = true;
        }
    }
}

/**
 * Convert a surface in place from sRGB to linear light, or back.
 * @param s (Surface*)
 * @param to_linear (bool)
 * @return (void)
 */
void sv_convert(Surface* s, bool to_linear) {
    luts();
    const u8* l = to_linear ? lut_lin : lut_srgb;
    map_channels(s, l, l, l, NULL);
}

/**
 * Return a colour with extra alpha as a premultiplied pixel, in linear light if asked.
 * @param c (Color)
 * @param alpha (f32)
 * @param linear (bool)
 * @return (u32)
 */
static u32 color_px(Color c, f32 alpha, bool linear) {
    luts();
    u8 v[4] = {(u8)(CLAMP(c.b, 0, 1) * 255 + 0.5f), (u8)(CLAMP(c.g, 0, 1) * 255 + 0.5f),
               (u8)(CLAMP(c.r, 0, 1) * 255 + 0.5f), (u8)(CLAMP(c.a * alpha, 0, 1) * 255 + 0.5f)};
    if (linear)
        for (int k = 0; k < 3; k++)
            v[k] = lut_lin[v[k]];
    return premul(v);
}

/**
 * Return the pixels of row y of a surface.
 * @param s (const Surface*)
 * @param y (int)
 * @return (u32*)
 */
static inline u32* row(const Surface* s, int y) { return s->px + (size_t)y * (size_t)s->stride; }

/**
 * Clear all pixels of a surface outside r.
 * @param s (Surface*)
 * @param r (IR)
 * @return (void)
 */
static void keep_only(Surface* s, IR r) {
    for (int y = 0; y < s->h; y++) {
        u32* p = row(s, y);
        if (y < r.y0 || y >= r.y1) {
            memset(p, 0, (size_t)s->w * 4);
            continue;
        }
        if (r.x0 > 0)
            memset(p, 0, (size_t)MIN(r.x0, s->w) * 4);
        if (r.x1 < s->w)
            memset(p + MAX(r.x1, 0), 0, (size_t)(s->w - MAX(r.x1, 0)) * 4);
    }
}

/**
 * Return a new transparent surface that counts against the pixel budget, or NULL.
 * @param cx (Cx*)
 * @param w (int)
 * @param h (int)
 * @return (Surface*)
 */
static Surface* fresh(Cx* cx, int w, int h) {
    return (cx->sh->pixels -= (i64)w * h) < 0 ? NULL : surface_new(w, h);
}

/**
 * Blend src over dst, pixel for pixel, in a blend mode.
 * @param dst (Surface*)
 * @param src (const Surface*)
 * @param mode (Blend)
 * @return (void)
 */
static void draw_on(Surface* dst, const Surface* src, Blend mode) {
    Canvas* c = canvas_new(dst);
    Rect all  = {0, 0, (f32)src->w, (f32)src->h};
    canvas_set_blend(c, mode);
    canvas_draw_image(c, src, all, all, false);
    canvas_free(c);
}

/**
 * Return a copy of a surface that counts against the pixel budget, or NULL.
 * @param cx (Cx*)
 * @param s (const Surface*)
 * @return (Surface*)
 */
static Surface* copy_of(Cx* cx, const Surface* s) {
    Surface* r = fresh(cx, s->w, s->h);
    if (r)
        for (int y = 0; y < s->h; y++)
            memcpy(row(r, y), row(s, y), (size_t)s->w * 4);
    return r;
}

/**
 * One of gfx's filters over the whole surface. ctm scales its lengths.
 * @param cx (Cx*)
 * @param s (const Surface*)
 * @param f (const Filter*)
 * @param ctm (Mat)
 * @return (Surface*)
 */
static Surface* run_gfx(Cx* cx, const Surface* s, const Filter* f, Mat ctm) {
    Surface* r = fresh(cx, s->w, s->h);
    if (!r)
        return NULL;
    Canvas* c = canvas_new(r);
    Mat inv;
    Rect all = {0, 0, (f32)s->w, (f32)s->h};
    ctm.e = ctm.f = 0;
    if (mat_invert(ctm, &inv)) {
        canvas_set_transform(c, ctm);
        canvas_push_layer(c, mat_rect(inv, all), 1, BLEND_SRC_OVER, f, 1);
        canvas_set_transform(c, MAT_ID);
        canvas_draw_image(c, s, all, all, false);
        canvas_pop_layer(c);
    }
    canvas_free(c);
    return r;
}

typedef struct Res {
    Atom name;
    Surface* s[2];
    bool native;
    IR sub;
    bool borrowed, taint;
} Res;

typedef struct FE {
    Cx* cx;
    Element* filter;
    Mat to_px;
    f32 sx, sy;
    Rect bbox;
    bool units_bbox;
    IR region;
    int w, h;
    Res res[MAX_PRIMS + 4];
    int n;
    Element* e;
    const ComputedStyle* ecs;
} FE;

/**
 * Return result i in sRGB or linear light, converted once and kept; NULL without memory.
 * @param f (FE*)
 * @param i (int)
 * @param linear (bool)
 * @return (Surface*)
 */
static Surface* res_get(FE* f, int i, bool linear) {
    Res* r = &f->res[i];
    if (!r->s[linear] && r->s[!linear]) {
        r->s[linear] = copy_of(f->cx, r->s[!linear]);
        if (r->s[linear])
            sv_convert(r->s[linear], linear);
    }
    return r->s[linear];
}

/**
 * Return the index of the result that an `in` attribute names, by default the previous one.
 * @param f (FE*)
 * @param p (const Element*)
 * @param attr (Atom)
 * @return (int)
 */
static int input_of(FE* f, const Element* p, Atom attr) {
    Str v    = str_trim(el_get(p, attr));
    int prev = f->n > 3 ? f->n - 1 : 0;
    if (!v.n)
        return prev;
    if (str_eq(v, S("SourceGraphic")))
        return 0;
    if (str_eq(v, S("SourceAlpha")))
        return 1;
    if (str_eq(v, S("BackgroundImage")) || str_eq(v, S("BackgroundAlpha")))
        return 2;
    if (str_eq(v, S("FillPaint")) || str_eq(v, S("StrokePaint")))
        return 0;
    Atom a = atom_find(v);
    for (int i = f->n - 1; a && i > 2; i--)
        if (f->res[i].name == a)
            return i;
    return prev;
}

/**
 * Return the first of one or two numbers in an attribute, *second being the other or the same.
 * @param p (const Element*)
 * @param a (Atom)
 * @param dflt (f32)
 * @param second (f32*)
 * @return (f32)
 */
static f32 num2(const Element* p, Atom a, f32 dflt, f32* second) {
    f32 v[2];
    int n = el_has(p, a) ? sv_nums(el_get(p, a), v, 2) : 0;
    if (n < 1) {
        *second = dflt;
        return dflt;
    }
    *second = n > 1 ? v[1] : v[0];
    return v[0];
}

/**
 * Convert a horizontal length of primitiveUnits to filter pixels.
 * @param f (const FE*)
 * @param v (f32)
 * @return (f32)
 */
static f32 px_x(const FE* f, f32 v) { return v * (f->units_bbox ? f->bbox.w : 1) * f->sx; }

/**
 * Convert a vertical length of primitiveUnits to filter pixels.
 * @param f (const FE*)
 * @param v (f32)
 * @return (f32)
 */
static f32 px_y(const FE* f, f32 v) { return v * (f->units_bbox ? f->bbox.h : 1) * f->sy; }

/**
 * Return the subregion of a primitive in filter pixels, within the filter region.
 * @param f (const FE*)
 * @param p (Element*)
 * @param cs (const ComputedStyle*)
 * @return (IR)
 */
static IR subregion(const FE* f, Element* p, const ComputedStyle* cs) {
    IR r         = f->region;
    const Cx* cx = f->cx;
    f32 bw = f->units_bbox ? 1 : cx->vw, bh = f->units_bbox ? 1 : cx->vh;
    f32 x = sv_attr_len(cx, cs, p, A_x, bw, NAN), y = sv_attr_len(cx, cs, p, A_y, bh, NAN),
        w = sv_attr_len(cx, cs, p, A_width, bw, NAN), h = sv_attr_len(cx, cs, p, A_height, bh, NAN);
    if (isnan(x) && isnan(y) && isnan(w) && isnan(h))
        return r;
    if (f->units_bbox) {
        x = f->bbox.x + x * f->bbox.w;
        y = f->bbox.y + y * f->bbox.h;
        w *= f->bbox.w;
        h *= f->bbox.h;
    }
    f32 px = x * f->to_px.a + f->to_px.e, py = y * f->to_px.d + f->to_px.f;
    if (isnan(px))
        px = (f32)r.x0;
    if (isnan(py))
        py = (f32)r.y0;
    f32 pw = isnan(w) || w < 0 ? (f32)(r.x1 - r.x0) : w * f->sx,
        ph = isnan(h) || h < 0 ? (f32)(r.y1 - r.y0) : h * f->sy;
    return ir_and(ir_round((Rect){px, py, pw, ph}), r);
}

/**
 * Return a copy of s moved by whole pixels, or NULL.
 * @param f (FE*)
 * @param s (const Surface*)
 * @param dx (f32)
 * @param dy (f32)
 * @return (Surface*)
 */
static Surface* shifted(FE* f, const Surface* s, f32 dx, f32 dy) {
    Surface* r = fresh(f->cx, f->w, f->h);
    if (!r)
        return NULL;
    int ix = (int)CLAMP(roundf(dx), -1e6f, 1e6f), iy = (int)CLAMP(roundf(dy), -1e6f, 1e6f);
    int x0 = MAX(ix, 0), x1 = MIN(f->w + ix, f->w);
    if (x1 > x0)
        for (int y = MAX(iy, 0); y < MIN(f->h + iy, f->h); y++)
            memcpy(row(r, y) + x0, row(s, y - iy) + (x0 - ix), (size_t)(x1 - x0) * 4);
    return r;
}

/**
 * Return s blurred by standard deviations in pixels, transparent beyond its edges, or NULL.
 * @param f (FE*)
 * @param s (const Surface*)
 * @param x (f32)
 * @param y (f32)
 * @return (Surface*)
 */
static Surface* blurred(FE* f, const Surface* s, f32 x, f32 y) {
    if (!(x > 0) && !(y > 0))
        return copy_of(f->cx, s);
    return run_gfx(f->cx, s, &(Filter){.kind = FILTER_BLUR, .v = {MAX(x, 0), MAX(y, 0)}}, MAT_ID);
}

/**
 * edgeMode duplicate or wrap: the input goes on beyond its region src.
 * @param f (FE*)
 * @param s (const Surface*)
 * @param x (f32)
 * @param y (f32)
 * @param src (IR)
 * @param wrap (bool)
 * @return (Surface*)
 */
static Surface* blurred_edges(FE* f, const Surface* s, f32 x, f32 y, IR src, bool wrap) {
    int w = src.x1 - src.x0, h = src.y1 - src.y0;
    if (w <= 0 || h <= 0 || (!(x > 0) && !(y > 0)))
        return blurred(f, s, x, y);
    int px = (int)MIN(ceilf(3 * x) + 1, 4096), py = (int)MIN(ceilf(3 * y) + 1, 4096);
    Surface *big = fresh(f->cx, w + 2 * px, h + 2 * py), *r = big ? fresh(f->cx, f->w, f->h) : NULL,
            *b = NULL;
    if (r) {
        for (int j = 0; j < big->h; j++) {
            int sy = j - py;
            const u32* in =
                row(s, src.y0 + (wrap ? (sy % h + h) % h : CLAMP(sy, 0, h - 1))) + src.x0;
            u32* o = row(big, j);
            for (int i = 0; i < big->w; i++) {
                int sx = i - px;
                o[i]   = in[wrap ? (sx % w + w) % w : CLAMP(sx, 0, w - 1)];
            }
        }
        b = blurred(f, big, x, y);
        if (b)
            for (int j = MAX(0, src.y0 - py); j < MIN(f->h, src.y1 + py); j++) {
                int x0 = MAX(0, src.x0 - px), x1 = MIN(f->w, src.x1 + px);
                memcpy(row(r, j) + x0, row(b, j - src.y0 + py) + (x0 - src.x0 + px),
                       (size_t)(x1 - x0) * 4);
            }
        else {
            surface_free(r);
            r = NULL;
        }
    }
    surface_free(b);
    surface_free(big);
    return r;
}

/**
 * Get the two standard deviations of a primitive in filter pixels, never negative.
 * @param f (const FE*)
 * @param p (const Element*)
 * @param dflt (f32)
 * @param x (f32*)
 * @param y (f32*)
 * @return (void)
 */
static void std_dev(const FE* f, const Element* p, f32 dflt, f32* x, f32* y) {
    *x = num2(p, sv_n.stdDeviation, dflt, y);
    *x = px_x(f, MAX(*x, 0));
    *y = px_y(f, MAX(*y, 0));
}

/**
 * Set the pixels of a surface inside r to v.
 * @param s (Surface*)
 * @param r (IR)
 * @param v (u32)
 * @return (void)
 */
static void fill_px(Surface* s, IR r, u32 v) {
    for (int y = MAX(r.y0, 0); y < MIN(r.y1, s->h); y++) {
        u32* p = row(s, y);
        for (int x = MAX(r.x0, 0); x < MIN(r.x1, s->w); x++)
            p[x] = v;
    }
}

/**
 * Return the input over its blurred and moved shadow in flood-color, or NULL.
 * @param f (FE*)
 * @param p (const Element*)
 * @param cs (const ComputedStyle*)
 * @param in (const Surface*)
 * @param lin (bool)
 * @return (Surface*)
 */
static Surface* fe_drop_shadow(FE* f, const Element* p, const ComputedStyle* cs, const Surface* in,
                               bool lin) {
    f32 sx, sy;
    std_dev(f, p, 2, &sx, &sy);
    Surface *b = blurred(f, in, sx, sy), *r = b ? shifted(f, b, px_x(f, sv_attr_num(p, sv_n.dx, 2)),
                                                          px_y(f, sv_attr_num(p, sv_n.dy, 2)))
                                                : NULL;
    surface_free(b);
    if (!r)
        return NULL;
    u32 col = color_px(cs->flood_color, cs->flood_opacity, lin);
    for (int y = 0; y < r->h; y++) {
        u32* q = row(r, y);
        for (int x = 0; x < r->w; x++) {
            u32 a = q[x] >> 24;
            q[x]  = mul255(col >> 24, a) << 24 | mul255(col >> 16 & 255, a) << 16 |
                   mul255(col >> 8 & 255, a) << 8 | mul255(col & 255, a);
        }
    }
    draw_on(r, in, BLEND_SRC_OVER);
    return r;
}

/**
 * Return a blended over b in the mode of the primitive, or NULL.
 * @param f (FE*)
 * @param p (const Element*)
 * @param a (const Surface*)
 * @param b (const Surface*)
 * @return (Surface*)
 */
static Surface* fe_blend(FE* f, const Element* p, const Surface* a, const Surface* b) {
    static const char* const names[] = {"normal",     "multiply",   "screen",      "overlay",
                                        "darken",     "lighten",    "color-dodge", "color-burn",
                                        "hard-light", "soft-light", "difference",  "exclusion",
                                        "hue",        "saturation", "color",       "luminosity"};
    static const u8 modes[]          = {
        BLEND_SRC_OVER,   BLEND_MULTIPLY,   BLEND_SCREEN,      BLEND_OVERLAY,
        BLEND_DARKEN,     BLEND_LIGHTEN,    BLEND_COLOR_DODGE, BLEND_COLOR_BURN,
        BLEND_HARD_LIGHT, BLEND_SOFT_LIGHT, BLEND_DIFFERENCE,  BLEND_EXCLUSION,
        BLEND_HUE,        BLEND_SATURATION, BLEND_COLOR,       BLEND_LUMINOSITY};
    Blend m = BLEND_SRC_OVER;
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (sv_keyword(p, sv_n.mode, names[i]))
            m = modes[i];
    Surface* r = copy_of(f->cx, b);
    if (r)
        draw_on(r, a, m);
    return r;
}

/**
 * Return a combined with b by a Porter-Duff operator or the arithmetic one, or NULL.
 * @param f (FE*)
 * @param p (const Element*)
 * @param a (const Surface*)
 * @param b (const Surface*)
 * @return (Surface*)
 */
static Surface* fe_composite(FE* f, const Element* p, const Surface* a, const Surface* b) {
    static const struct {
        const char* n;
        Blend m;
    } ops[] = {{"in", BLEND_SRC_IN},
               {"out", BLEND_SRC_OUT},
               {"atop", BLEND_SRC_ATOP},
               {"xor", BLEND_XOR},
               {"lighter", BLEND_PLUS}};

    Surface* r = copy_of(f->cx, b);
    if (!r)
        return NULL;
    if (!sv_keyword(p, sv_n.operator, "arithmetic")) {
        Blend m = BLEND_SRC_OVER;
        for (size_t i = 0; i < ARRAY_LEN(ops); i++)
            if (sv_keyword(p, sv_n.operator, ops[i].n))
                m = ops[i].m;
        draw_on(r, a, m);
        return r;
    }
    f32 k1 = sv_attr_num(p, sv_n.k1, 0) / 255, k2 = sv_attr_num(p, sv_n.k2, 0),
        k3 = sv_attr_num(p, sv_n.k3, 0), k4 = sv_attr_num(p, sv_n.k4, 0) * 255 + 0.5f;
    for (int y = 0; y < r->h; y++) {
        const u32* s = row(a, y);
        u32* d       = row(r, y);
        for (int x = 0; x < r->w; x++) {
            u32 o = 0, al = 0;
            for (int c = 24; c >= 0; c -= 8) {
                f32 i1 = (f32)(s[x] >> c & 255), i2 = (f32)(d[x] >> c & 255),
                    v = k1 * i1 * i2 + k2 * i1 + k3 * i2 + k4;
                u32 q = v > 0 ? v < 255 ? (u32)v : 255 : 0;
                if (c == 24)
                    al = q;
                else
                    q = MIN(q, al);
                o |= q << c;
            }
            d[x] = o;
        }
    }
    return r;
}

/**
 * Return the input through a colour matrix; unchanged when its values are invalid.
 * @param f (FE*)
 * @param p (const Element*)
 * @param in (const Surface*)
 * @return (Surface*)
 */
static Surface* fe_color_matrix(FE* f, const Element* p, const Surface* in) {
    f32 v[20];
    int n    = el_has(p, sv_n.values) ? sv_nums(el_get(p, sv_n.values), v, 20) : 0;
    Filter m = {.kind = FILTER_MATRIX};
    m.v[0] = m.v[6] = m.v[12] = m.v[18] = 1;
    if (sv_keyword(p, A_type, "saturate")) {
        f32 s                 = n == 1 ? v[0] : 1;
        static const f32 L[3] = {0.2126f, 0.7152f, 0.0722f};
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
                m.v[r * 5 + c] = L[c] * (1 - s) + (r == c ? s : 0);
    } else if (sv_keyword(p, A_type, "hueRotate")) {
        f32 a = n == 1 ? v[0] * (f32)M_PI / 180 : 0, co = cosf(a), si = sinf(a);
        static const f32 A[3] = {.2126f, .7152f, .0722f},
                         D[9] = {-.2126f, -.7152f, .9278f, .143f, .140f,
                                 -.283f,  -.7874f, .7152f, .0722f};
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
                m.v[r * 5 + c] = A[c] + co * ((r == c) - A[c]) + si * D[r * 3 + c];
    } else if (sv_keyword(p, A_type, "luminanceToAlpha")) {
        memset(m.v, 0, sizeof m.v);
        m.v[15] = 0.2126f;
        m.v[16] = 0.7152f;
        m.v[17] = 0.0722f;
    } else if (n == 20)
        memcpy(m.v, v, sizeof v);
    else
        return copy_of(f->cx, in);
    return run_gfx(f->cx, in, &m, MAT_ID);
}

/**
 * Fill a table with an feFunc element's function; left as it is for a table without values.
 * @param fn (const Element*)
 * @param lut (u8[256])
 * @return (void)
 */
static void transfer_lut(const Element* fn, u8 lut[256]) {
    f32 v[256];
    int n      = 0;
    bool table = sv_keyword(fn, A_type, "table"), disc = sv_keyword(fn, A_type, "discrete"),
         lin = sv_keyword(fn, A_type, "linear"), gam = sv_keyword(fn, A_type, "gamma");
    if (table || disc) {
        n = sv_nums(el_get(fn, sv_n.tableValues), v, 256);
        if (n < 1)
            return;
    }
    f32 slope = sv_attr_num(fn, sv_n.slope, 1), icpt = sv_attr_num(fn, sv_n.intercept, 0),
        amp = sv_attr_num(fn, sv_n.amplitude, 1), ex = sv_attr_num(fn, sv_n.exponent, 1),
        off = sv_attr_num(fn, A_offset, 0);
    for (int i = 0; i < 256; i++) {
        f32 c = (f32)i / 255, r = c;
        if (table) {
            int k = MIN((int)(c * (f32)(n - 1)), MAX(n - 2, 0));
            r     = n == 1 ? v[0] : v[k] + (c * (f32)(n - 1) - (f32)k) * (v[k + 1] - v[k]);
        } else if (disc)
            r = v[MIN((int)(c * (f32)n), n - 1)];
        else if (lin)
            r = slope * c + icpt;
        else if (gam)
            r = amp * powf(c, ex) + off;
        lut[i] = r > 0 ? r < 1 ? (u8)(r * 255 + 0.5f) : 255 : 0;
    }
}

/**
 * Return the input with each channel through its last feFunc element, or NULL.
 * @param f (FE*)
 * @param p (Element*)
 * @param in (const Surface*)
 * @return (Surface*)
 */
static Surface* fe_transfer(FE* f, Element* p, const Surface* in) {
    u8 l[4][256];
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < 256; i++)
            l[k][i] = (u8)i;
    for (Element* k = el_first_child(&p->n); k; k = el_next_sibling(k)) {
        int c = k->ns != NS_SVG          ? -1
                : k->tag == sv_n.feFuncB ? 0
                : k->tag == sv_n.feFuncG ? 1
                : k->tag == sv_n.feFuncR ? 2
                : k->tag == sv_n.feFuncA ? 3
                                         : -1;
        if (c < 0)
            continue;
        for (int i = 0; i < 256; i++)
            l[c][i] = (u8)i;
        transfer_lut(k, l[c]);
    }
    Surface* r = copy_of(f->cx, in);
    if (r)
        map_channels(r, l[0], l[1], l[2], l[3]);
    return r;
}

/**
 * Sliding minimum or maximum of 2r+1 values, per channel: van Herk's two running passes.
 * @param in (const u8*)
 * @param out (u8*)
 * @param n (int)
 * @param r (int)
 * @param dilate (bool)
 * @param g (u8*)
 * @param h (u8*)
 * @return (void)
 */
static void slide(const u8* in, u8* out, int n, int r, bool dilate, u8* g, u8* h) {
    int w = 2 * r + 1, m = n + 2 * r;
    u8 pad = 0;
#define AT(i) ((i) < r || (i) >= n + r ? pad : in[(i) - r])
#define OP(a, b) (dilate ? MAX(a, b) : MIN(a, b))
    for (int i = 0; i < m; i++) {
        u8 v = AT(i);
        g[i] = i % w ? OP(g[i - 1], v) : v;
    }
    for (int i = m - 1; i >= 0; i--) {
        u8 v = AT(i);
        h[i] = i == m - 1 || (i + 1) % w == 0 ? v : OP(h[i + 1], v);
    }
    for (int i = 0; i < n; i++)
        out[i] = OP(h[i], g[i + 2 * r]);
#undef AT
#undef OP
}

/**
 * Return the input eroded or dilated by a radius; unchanged for one of 0 or an invalid one.
 * @param f (FE*)
 * @param p (const Element*)
 * @param in (const Surface*)
 * @return (Surface*)
 */
static Surface* fe_morphology(FE* f, const Element* p, const Surface* in) {
    f32 y, x = num2(p, sv_n.radius, 0, &y);
    bool dilate = sv_keyword(p, sv_n.operator, "dilate");
    if (x < 0 || y < 0 || (x == 0 && y == 0))
        return copy_of(f->cx, in);
    int r[2]   = {(int)MIN(roundf(px_x(f, x)), 16384.f), (int)MIN(roundf(px_y(f, y)), 16384.f)};
    r[0]       = MIN(r[0], in->w);
    r[1]       = MIN(r[1], in->h);
    Surface* o = copy_of(f->cx, in);
    if (!o)
        return NULL;
    size_t len = (size_t)MAX(in->w, in->h), m = len + 2 * (size_t)MAX(r[0], r[1]) + 1;
    u8 *a = xmalloc(len), *b = xmalloc(len), *g = xmalloc(m), *h = xmalloc(m);
    for (int pass = 0; pass < 2; pass++) {
        int n = pass ? o->h : o->w, lines = pass ? o->w : o->h, step = pass ? o->stride : 1;
        if (!r[pass])
            continue;
        for (int l = 0; l < lines; l++)
            for (int c = 0; c < 32; c += 8) {
                u32* q = pass ? o->px + l : row(o, l);
                for (int i = 0; i < n; i++)
                    a[i] = (u8)(q[i * step] >> c);
                slide(a, b, n, r[pass], dilate, g, h);
                for (int i = 0; i < n; i++)
                    q[i * step] = (q[i * step] & ~(255u << c)) | (u32)b[i] << c;
            }
    }
    free(a);
    free(b);
    free(g);
    free(h);
    return o;
}

/**
 * Return the byte of a pixel that a channel selector names, alpha by default.
 * @param p (const Element*)
 * @param a (Atom)
 * @return (int)
 */
static int channel(const Element* p, Atom a) {
    return sv_keyword(p, a, "R") ? 2 : sv_keyword(p, a, "G") ? 1 : sv_keyword(p, a, "B") ? 0 : 3;
}

/**
 * Return the input with pixels moved by two channels of the map, or NULL.
 * @param f (FE*)
 * @param p (const Element*)
 * @param in (const Surface*)
 * @param map (const Surface*)
 * @return (Surface*)
 */
static Surface* fe_displace(FE* f, const Element* p, const Surface* in, const Surface* map) {
    f32 k = sv_attr_num(p, sv_n.scale, 0), kx = px_x(f, k) / 255, ky = px_y(f, k) / 255;
    int cx = channel(p, sv_n.xChannelSelector), cy = channel(p, sv_n.yChannelSelector);
    Surface* r = fresh(f->cx, f->w, f->h);
    for (int y = 0; r && y < f->h; y++) {
        const u32* m = row(map, y);
        u32* d       = row(r, y);
        for (int x = 0; x < f->w; x++) {
            u8 v[4];
            unpremul(m[x], v);
            f32 sx = roundf((f32)x + kx * ((f32)v[cx] - 127.5f)),
                sy = roundf((f32)y + ky * ((f32)v[cy] - 127.5f));
            if (sx >= 0 && sy >= 0 && sx < (f32)f->w && sy < (f32)f->h)
                d[x] = row(in, (int)sy)[(int)sx];
        }
    }
    return r;
}

/**
 * Return the input through a kernel; unchanged when that is invalid or too much work.
 * @param f (FE*)
 * @param p (const Element*)
 * @param in (const Surface*)
 * @return (Surface*)
 */
static Surface* fe_convolve(FE* f, const Element* p, const Surface* in) {
    f32 oy, ox = num2(p, sv_n.order, 3, &oy);
    int w = (int)CLAMP(ox, 0, 100), h = (int)CLAMP(oy, 0, 100), n = w * h;
    if (n < 1 || (f32)w != ox || (f32)h != oy)
        return copy_of(f->cx, in);
    f32 *k = arena_array(&f->cx->sh->a, f32, n), sum = 0;
    if (sv_nums(el_get(p, sv_n.kernelMatrix), k, n) != n || (i64)n * f->w * f->h > 2000000000ll)
        return copy_of(f->cx, in);
    for (int i = 0; i < n; i++)
        sum += k[i];
    f32 div = sv_attr_num(p, sv_n.divisor, 0), bias = sv_attr_num(p, sv_n.bias, 0) * 255;
    if (div == 0)
        div = sum != 0 ? sum : 1;
    int tx    = (int)CLAMP(sv_attr_num(p, sv_n.targetX, (f32)(w / 2)), 0, (f32)w - 1),
        ty    = (int)CLAMP(sv_attr_num(p, sv_n.targetY, (f32)(h / 2)), 0, (f32)h - 1);
    bool keep = sv_keyword(p, sv_n.preserveAlpha, "true"),
         wrap = sv_keyword(p, sv_n.edgeMode, "wrap"), none = sv_keyword(p, sv_n.edgeMode, "none");
    IR e       = f->region;
    Surface* r = fresh(f->cx, f->w, f->h);
    for (int y = e.y0; r && y < e.y1; y++)
        for (int x = e.x0; x < e.x1; x++) {
            f32 acc[4] = {0};
            for (int j = 0; j < h; j++)
                for (int i = 0; i < w; i++) {
                    int sx = x - tx + i, sy = y - ty + j;
                    if (none && (sx < e.x0 || sx >= e.x1 || sy < e.y0 || sy >= e.y1))
                        continue;
                    if (wrap) {
                        int ew = e.x1 - e.x0, eh = e.y1 - e.y0;
                        sx = e.x0 + ((sx - e.x0) % ew + ew) % ew;
                        sy = e.y0 + ((sy - e.y0) % eh + eh) % eh;
                    } else {
                        sx = CLAMP(sx, e.x0, e.x1 - 1);
                        sy = CLAMP(sy, e.y0, e.y1 - 1);
                    }
                    u32 q = row(in, sy)[sx];
                    f32 c = k[(h - 1 - j) * w + (w - 1 - i)];
                    if (keep) {
                        u8 v[4];
                        unpremul(q, v);
                        for (int m = 0; m < 3; m++)
                            acc[m] += c * v[m];
                    } else
                        for (int m = 0; m < 4; m++)
                            acc[m] += c * (f32)(q >> (8 * m) & 255);
                }
            u8 v[4];
            for (int m = 0; m < 4; m++) {
                f32 t = acc[m] / div + bias;
                v[m]  = t > 0 ? t < 255 ? (u8)(t + 0.5f) : 255 : 0;
            }
            if (keep) {
                v[3]         = (u8)(row(in, y)[x] >> 24);
                row(r, y)[x] = premul(v);
                continue;
            }
            for (int m = 0; m < 3; m++)
                v[m] = MIN(v[m], v[3]);
            row(r, y)[x] = (u32)v[3] << 24 | (u32)v[2] << 16 | (u32)v[1] << 8 | v[0];
        }
    return r;
}

typedef struct V3 {
    f32 x, y, z;
} V3;

/**
 * Return the dot product of two vectors.
 * @param a (V3)
 * @param b (V3)
 * @return (f32)
 */
static f32 dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

/**
 * Return a vector scaled to length 1, or 0 for one without a length.
 * @param v (V3)
 * @return (V3)
 */
static V3 unit(V3 v) {
    f32 l = sqrtf(dot(v, v));
    return l > 0 ? (V3){v.x / l, v.y / l, v.z / l} : (V3){0, 0, 0};
}

/**
 * Surface normals per pixel as the spec's table defines them: one-sided differences at the edges of
 * the region.
 * @param s (const Surface*)
 * @param e (IR)
 * @param x (int)
 * @param y (int)
 * @param ks (f32)
 * @param kx (f32)
 * @param ky (f32)
 * @return (V3)
 */
static V3 normal(const Surface* s, IR e, int x, int y, f32 ks, f32 kx, f32 ky) {
#define A(dx, dy) ((f32)(row(s, y + (dy))[x + (dx)] >> 24))
    bool l = x > e.x0, r = x + 1 < e.x1, t = y > e.y0, b = y + 1 < e.y1;
    f32 nx = 0, ny = 0, wx = 0, wy = 0;
    for (int d = -1; d <= 1; d++) {
        f32 w = d ? 1 : 2;
        if (!(d < 0 && !t) && !(d > 0 && !b) && (l || r)) {
            nx += w * (A(r ? 1 : 0, d) - A(l ? -1 : 0, d));
            wx += w * (f32)(l + r);
        }
        if (!(d < 0 && !l) && !(d > 0 && !r) && (t || b)) {
            ny += w * (A(d, b ? 1 : 0) - A(d, t ? -1 : 0));
            wy += w * (f32)(t + b);
        }
    }
#undef A
    return unit((V3){wx > 0 ? -ks * kx * nx / wx : 0, wy > 0 ? -ks * ky * ny / wy : 0, 1});
}

/**
 * Light the alpha channel as a height map with the first light source, or return NULL.
 * @param f (FE*)
 * @param p (Element*)
 * @param cs (const ComputedStyle*)
 * @param in (const Surface*)
 * @param lin (bool)
 * @return (Surface*)
 */
static Surface* fe_lighting(FE* f, Element* p, const ComputedStyle* cs, const Surface* in,
                            bool lin) {
    Surface* r = fresh(f->cx, f->w, f->h);
    if (!r)
        return NULL;
    bool spec   = p->tag == sv_n.feSpecularLighting;
    Element* ls = NULL;
    for (Element* k = el_first_child(&p->n); k && !ls; k = el_next_sibling(k))
        if (k->ns == NS_SVG && (k->tag == sv_n.feDistantLight || k->tag == sv_n.fePointLight ||
                                k->tag == sv_n.feSpotLight))
            ls = k;
    if (!ls)
        return r;
    f32 ss        = sv_attr_num(p, sv_n.surfaceScale, 1) / 255,
        kd        = sv_attr_num(p, spec ? sv_n.specularConstant : sv_n.diffuseConstant, 1),
        se        = CLAMP(sv_attr_num(p, sv_n.specularExponent, 1), 1, 128);
    const f32 rad = (f32)M_PI / 180;
    f32 az = sv_attr_num(ls, sv_n.azimuth, 0) * rad, el = sv_attr_num(ls, sv_n.elevation, 0) * rad;
    V3 L   = {cosf(az) * cosf(el), sinf(az) * cosf(el), sinf(el)},
       pos = {sv_attr_num(ls, A_x, 0), sv_attr_num(ls, A_y, 0), sv_attr_num(ls, sv_n.z, 0)};
    V3 at  = {sv_attr_num(ls, sv_n.pointsAtX, 0), sv_attr_num(ls, sv_n.pointsAtY, 0),
              sv_attr_num(ls, sv_n.pointsAtZ, 0)};
    f32 zk = 1;
    if (f->units_bbox) {
        zk  = sqrtf((f->bbox.w * f->bbox.w + f->bbox.h * f->bbox.h) / 2);
        pos = (V3){f->bbox.x + pos.x * f->bbox.w, f->bbox.y + pos.y * f->bbox.h, pos.z * zk};
        at  = (V3){f->bbox.x + at.x * f->bbox.w, f->bbox.y + at.y * f->bbox.h, at.z * zk};
    }
    V3 S         = unit((V3){at.x - pos.x, at.y - pos.y, at.z - pos.z});
    bool distant = ls->tag == sv_n.feDistantLight, spot = ls->tag == sv_n.feSpotLight,
         cone = el_has(ls, sv_n.limitingConeAngle);
    f32 fall  = MAX(sv_attr_num(ls, sv_n.specularExponent, 1), 1e-3f),
        lim   = cosf(fabsf(sv_attr_num(ls, sv_n.limitingConeAngle, 0)) * rad);
    Color lc  = {1, 1, 1, 1};
    Str t     = style_text(cs, PROP_lighting_color);
    if (t.n)
        css_parse_color(t, cs->color, &lc);
    u32 base   = color_px(lc, 1, lin);
    f32 col[3] = {(f32)(base & 255), (f32)(base >> 8 & 255), (f32)(base >> 16 & 255)};
    IR e       = f->region;
    for (int y = e.y0; y < e.y1; y++)
        for (int x = e.x0; x < e.x1; x++) {
            V3 N  = normal(in, e, x, y, ss, f->sx, f->sy);
            f32 k = 1;
            if (!distant) {
                f32 ux = ((f32)x + 0.5f - f->to_px.e) / f->sx,
                    uy = ((f32)y + 0.5f - f->to_px.f) / f->sy, uz = ss * (f32)(row(in, y)[x] >> 24);
                L = unit((V3){pos.x - ux, pos.y - uy, pos.z - uz});
                if (spot) {
                    f32 c = -dot(L, S);
                    if (c <= 0 || (cone && c < lim))
                        k = 0;
                    else {
                        k = powf(c, fall);
                        if (cone && c < lim + 0.016f)
                            k *= (c - lim) / 0.016f;
                    }
                }
            }
            f32 v = spec ? dot(N, unit((V3){L.x, L.y, L.z + 1})) : dot(N, L);
            v     = v > 0 ? kd * k * (spec ? powf(v, se) : v) : 0;
            u32 c[3], a = 255;
            for (int m = 0; m < 3; m++)
                c[m] = (u32)(CLAMP(v * col[m], 0, 255) + 0.5f);
            if (spec)
                a = MAX(MAX(c[0], c[1]), c[2]);
            row(r, y)[x] = a << 24 | c[2] << 16 | c[1] << 8 | c[0];
        }
    return r;
}

enum { BSIZE = 256 };

typedef struct Noise {
    int lat[BSIZE * 2 + 2];
    f32 g[4][BSIZE * 2 + 2][2];
} Noise;

/**
 * Return the number after s in the random sequence of the specification.
 * @param s (i64)
 * @return (i64)
 */
static i64 rnd(i64 s) {
    s = 16807 * (s % 127773) - 2836 * (s / 127773);
    return s <= 0 ? s + 2147483647 : s;
}

/**
 * Fill the lattice and gradients of the noise from a seed.
 * @param t (Noise*)
 * @param seed (i64)
 * @return (void)
 */
static void noise_init(Noise* t, i64 seed) {
    if (seed <= 0)
        seed = -(seed % 2147483646) + 1;
    if (seed > 2147483646)
        seed = 2147483646;
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < BSIZE; i++) {
            t->lat[i] = i;
            f32 v[2];
            for (int j = 0; j < 2; j++) {
                seed = rnd(seed);
                v[j] = (f32)(seed % (BSIZE + BSIZE) - BSIZE) / BSIZE;
            }
            f32 s         = sqrtf(v[0] * v[0] + v[1] * v[1]);
            t->g[k][i][0] = s > 0 ? v[0] / s : 0;
            t->g[k][i][1] = s > 0 ? v[1] / s : 0;
        }
    for (int i = BSIZE - 1; i > 0; i--) {
        seed  = rnd(seed);
        int j = (int)(seed % BSIZE), k = t->lat[i];
        t->lat[i] = t->lat[j];
        t->lat[j] = k;
    }
    for (int i = 0; i < BSIZE + 2; i++) {
        t->lat[BSIZE + i] = t->lat[i];
        for (int k = 0; k < 4; k++)
            for (int j = 0; j < 2; j++)
                t->g[k][BSIZE + i][j] = t->g[k][i][j];
    }
}

typedef struct Stitch {
    int w, h, wrap_x, wrap_y;
} Stitch;

/**
 * Get the Perlin noise of all four channels at a point, wrapped at the tile edges if st is set.
 * @param n (const Noise*)
 * @param vx (f64)
 * @param vy (f64)
 * @param st (const Stitch*)
 * @param out (f32[4])
 * @return (void)
 */
static void noise2(const Noise* n, f64 vx, f64 vy, const Stitch* st, f32 out[4]) {
    f64 t   = vx + 4096;
    int bx0 = (int)t, bx1 = bx0 + 1;
    f32 rx0 = (f32)(t - bx0), rx1 = rx0 - 1;
    t       = vy + 4096;
    int by0 = (int)t, by1 = by0 + 1;
    f32 ry0 = (f32)(t - by0), ry1 = ry0 - 1;
    if (st) {
        if (bx0 >= st->wrap_x)
            bx0 -= st->w;
        if (bx1 >= st->wrap_x)
            bx1 -= st->w;
        if (by0 >= st->wrap_y)
            by0 -= st->h;
        if (by1 >= st->wrap_y)
            by1 -= st->h;
    }
    bx0 &= 255;
    bx1 &= 255;
    by0 &= 255;
    by1 &= 255;
    int i = n->lat[bx0], j = n->lat[bx1], b00 = n->lat[i + by0], b10 = n->lat[j + by0],
        b01 = n->lat[i + by1], b11 = n->lat[j + by1];
    f32 sx = rx0 * rx0 * (3 - 2 * rx0), sy = ry0 * ry0 * (3 - 2 * ry0);
    for (int k = 0; k < 4; k++) {
        const f32* q = n->g[k][b00];
        f32 u        = rx0 * q[0] + ry0 * q[1];
        q            = n->g[k][b10];
        f32 v = rx1 * q[0] + ry0 * q[1], a = u + sx * (v - u);
        q      = n->g[k][b01];
        u      = rx0 * q[0] + ry1 * q[1];
        q      = n->g[k][b11];
        v      = rx1 * q[0] + ry1 * q[1];
        f32 b  = u + sx * (v - u);
        out[k] = a + sy * (b - a);
    }
}

/**
 * Return fractal noise or turbulence that fills sub, or NULL.
 * @param f (FE*)
 * @param p (const Element*)
 * @param sub (IR)
 * @return (Surface*)
 */
static Surface* fe_turbulence(FE* f, const Element* p, IR sub) {
    Surface* r = fresh(f->cx, f->w, f->h);
    if (!r)
        return NULL;
    f32 fy, fx = num2(p, sv_n.baseFrequency, 0, &fy);
    int oct      = (int)CLAMP(sv_attr_num(p, sv_n.numOctaves, 1), 0, 9);
    bool fractal = sv_keyword(p, A_type, "fractalNoise"),
         stitch  = sv_keyword(p, sv_n.stitchTiles, "stitch");
    if (fx < 0 || fy < 0)
        fx = fy = 0;
    f32 seed = sv_attr_num(p, sv_n.seed, 0);
    Noise* n = xmalloc(sizeof *n);
    noise_init(n, (i64)CLAMP(truncf(seed), -2e9f, 2e9f));
    f64 bx = fx, by = fy, x0 = (sub.x0 - f->to_px.e) / f->sx, y0 = (sub.y0 - f->to_px.f) / f->sy,
        tw = (sub.x1 - sub.x0) / f->sx, th = (sub.y1 - sub.y0) / f->sy;
    Stitch s0 = {0};
    if (stitch && tw > 0 && th > 0) {
        if (bx > 0) {
            f64 lo = floor(tw * bx) / tw, hi = ceil(tw * bx) / tw;
            bx = lo > 0 && bx / lo < hi / bx ? lo : hi;
        }
        if (by > 0) {
            f64 lo = floor(th * by) / th, hi = ceil(th * by) / th;
            by = lo > 0 && by / lo < hi / by ? lo : hi;
        }
        s0.w      = (int)CLAMP(tw * bx + 0.5, 0, 1e6);
        s0.wrap_x = (int)CLAMP(x0 * bx, -1e8, 1e8) + 4096 + s0.w;
        s0.h      = (int)CLAMP(th * by + 0.5, 0, 1e6);
        s0.wrap_y = (int)CLAMP(y0 * by, -1e8, 1e8) + 4096 + s0.h;
    }
    for (int y = sub.y0; y < sub.y1; y++)
        for (int x = sub.x0; x < sub.x1; x++) {
            f64 vx     = CLAMP(((f64)x - f->to_px.e) / f->sx * bx, -1e6, 1e6),
                vy     = CLAMP(((f64)y - f->to_px.f) / f->sy * by, -1e6, 1e6);
            f32 sum[4] = {0}, v[4], k = 1;
            Stitch st = s0;
            for (int o = 0; o < oct; o++) {
                noise2(n, vx, vy, stitch ? &st : NULL, v);
                for (int c = 0; c < 4; c++)
                    sum[c] += (fractal ? v[c] : fabsf(v[c])) * k;
                vx *= 2;
                vy *= 2;
                k /= 2;
                st.w *= 2;
                st.wrap_x = 2 * st.wrap_x - 4096;
                st.h *= 2;
                st.wrap_y = 2 * st.wrap_y - 4096;
            }
            u8 q[4];
            static const u8 at[4] = {2, 1, 0, 3};
            for (int c = 0; c < 4; c++) {
                f32 t    = fractal ? (sum[c] + 1) / 2 : sum[c];
                q[at[c]] = (u8)(CLAMP(t, 0, 1) * 255 + 0.5f);
            }
            row(r, y)[x] = premul(q);
        }
    free(n);
    return r;
}

/**
 * Return sub filled with repetitions of the input's region src, or NULL.
 * @param f (FE*)
 * @param in (const Surface*)
 * @param src (IR)
 * @param sub (IR)
 * @return (Surface*)
 */
static Surface* fe_tile(FE* f, const Surface* in, IR src, IR sub) {
    Surface* r = fresh(f->cx, f->w, f->h);
    int w = src.x1 - src.x0, h = src.y1 - src.y0;
    if (!r || w <= 0 || h <= 0)
        return r;
    for (int y = sub.y0; y < sub.y1; y++) {
        const u32* s = row(in, src.y0 + ((y - src.y0) % h + h) % h);
        u32* d       = row(r, y);
        for (int x = sub.x0; x < sub.x1; x++)
            d[x] = s[src.x0 + ((x - src.x0) % w + w) % w];
    }
    return r;
}

/**
 * Return an image fitted into sub, or a referenced element painted, in sRGB; NULL: no memory.
 * @param f (FE*)
 * @param p (Element*)
 * @param cs (const ComputedStyle*)
 * @param sub (IR)
 * @return (Surface*)
 */
static Surface* fe_image(FE* f, Element* p, const ComputedStyle* cs, IR sub) {
    Surface* r = fresh(f->cx, f->w, f->h);
    Str href   = sv_href(p);
    if (!r || !href.n)
        return r;
    Cx in       = *f->cx;
    Active slot = {f->filter, in.active};
    in.active   = &slot;
    in.counted  = true;
    in.inst     = false;
    in.alpha    = 1;
    in.depth++;
    Canvas* c  = canvas_new(r);
    Element* t = sv_ref(&in, p, href);
    if (t) {
        const ComputedStyle* tcs = style_of(in.se, t);
        sv_retarget(&in, c,
                    f->units_bbox ? mat_mul(f->to_px, mat_translate(f->bbox.x, f->bbox.y))
                                  : f->to_px);
        if (!sv_active(&in, t)) {
            Active s2 = {t, in.active};
            in.active = &s2;
            sv_element(&in, t, tcs);
        }
    } else {
        Rect box = {(f32)sub.x0, (f32)sub.y0, (f32)(sub.x1 - sub.x0), (f32)(sub.y1 - sub.y0)};
        f32 w, h;
        if (!rect_empty(box) && sv_image_size(&in, cs, href, &w, &h)) {
            Mat m = mat_mul(
                mat_translate(box.x, box.y),
                sv_fit((Rect){0, 0, w, h}, el_get(p, A_preserveAspectRatio), box.w, box.h, NULL));
            Surface* im = sv_image(&in, cs, href, w * m.a, h * m.d, &w, &h);
            if (im)
                canvas_draw_image(c, im, (Rect){0, 0, (f32)im->w, (f32)im->h},
                                  mat_rect(m, (Rect){0, 0, w, h}), true);
        }
    }
    canvas_free(c);
    return r;
}

/**
 * Return the result of one filter primitive in linear light or sRGB (lin); NULL on failure.
 * @param f (FE*)
 * @param p (Element*)
 * @param cs (const ComputedStyle*)
 * @param lin (bool)
 * @param sub (IR)
 * @param in (int)
 * @return (Surface*)
 */
static Surface* primitive(FE* f, Element* p, const ComputedStyle* cs, bool lin, IR sub, int in) {
    Cx* cx = f->cx;
    Atom t = p->tag;
#define IN res_get(f, in, lin)
#define NEED(s)                                                                                    \
    Surface* s = IN;                                                                               \
    if (!s)                                                                                        \
    return NULL
#define IN2(s)                                                                                     \
    Surface* s = res_get(f, input_of(f, p, sv_n.in2), lin);                                        \
    if (!s)                                                                                        \
    return NULL
    if (t == sv_n.feFlood) {
        Surface* r = fresh(cx, f->w, f->h);
        if (r)
            fill_px(r, sub, color_px(cs->flood_color, cs->flood_opacity, lin));
        return r;
    }
    if (t == sv_n.feTurbulence)
        return fe_turbulence(f, p, sub);
    if (t == sv_n.feImage) {
        Surface* r = fe_image(f, p, cs, sub);
        if (r && lin)
            sv_convert(r, true);
        return r;
    }
    if (t == sv_n.feMerge) {
        Surface* r = fresh(cx, f->w, f->h);
        int n      = 0;
        for (Element* k = el_first_child(&p->n); r && k && n < MAX_PRIMS; k = el_next_sibling(k)) {
            if (k->ns != NS_SVG || k->tag != sv_n.feMergeNode)
                continue;
            n++;
            Surface* s = res_get(f, input_of(f, k, sv_n.in), lin);
            if (s && (cx->sh->pixels -= (i64)f->w * f->h) > 0)
                draw_on(r, s, BLEND_SRC_OVER);
        }
        return r;
    }
    NEED(a);
    if (t == sv_n.feGaussianBlur) {
        f32 x, y;
        std_dev(f, p, 0, &x, &y);
        bool wrap = sv_keyword(p, sv_n.edgeMode, "wrap");
        return wrap || sv_keyword(p, sv_n.edgeMode, "duplicate")
                   ? blurred_edges(f, a, x, y, f->res[in].sub, wrap)
                   : blurred(f, a, x, y);
    }
    if (t == sv_n.feOffset)
        return shifted(f, a, px_x(f, sv_attr_num(p, sv_n.dx, 0)),
                       px_y(f, sv_attr_num(p, sv_n.dy, 0)));
    if (t == sv_n.feDropShadow)
        return fe_drop_shadow(f, p, cs, a, lin);
    if (t == sv_n.feBlend) {
        IN2(b);
        return fe_blend(f, p, a, b);
    }
    if (t == sv_n.feComposite) {
        IN2(b);
        return fe_composite(f, p, a, b);
    }
    if (t == sv_n.feDisplacementMap) {
        IN2(b);
        return fe_displace(f, p, a, b);
    }
    if (t == sv_n.feColorMatrix)
        return fe_color_matrix(f, p, a);
    if (t == sv_n.feComponentTransfer)
        return fe_transfer(f, p, a);
    if (t == sv_n.feMorphology)
        return fe_morphology(f, p, a);
    if (t == sv_n.feConvolveMatrix)
        return fe_convolve(f, p, a);
    if (t == sv_n.feDiffuseLighting || t == sv_n.feSpecularLighting)
        return fe_lighting(f, p, cs, a, lin);
    if (t == sv_n.feTile)
        return fe_tile(f, a, f->res[in].sub, sub);
    return NULL;
}

/**
 * Tell whether an element is a filter primitive.
 * @param p (const Element*)
 * @return (bool)
 */
static bool is_primitive(const Element* p) {
    const Atom list[] = {sv_n.feBlend,
                         sv_n.feColorMatrix,
                         sv_n.feComponentTransfer,
                         sv_n.feComposite,
                         sv_n.feConvolveMatrix,
                         sv_n.feDiffuseLighting,
                         sv_n.feDisplacementMap,
                         sv_n.feDropShadow,
                         sv_n.feFlood,
                         sv_n.feGaussianBlur,
                         sv_n.feImage,
                         sv_n.feMerge,
                         sv_n.feMorphology,
                         sv_n.feOffset,
                         sv_n.feSpecularLighting,
                         sv_n.feTile,
                         sv_n.feTurbulence};
    if (p->ns != NS_SVG)
        return false;
    for (size_t i = 0; i < ARRAY_LEN(list); i++)
        if (p->tag == list[i])
            return true;
    return false;
}

/**
 * Return the region of a <filter> in user space, by default 10% around the bounding box.
 * @param cx (const Cx*)
 * @param filter (Element*)
 * @param cs (const ComputedStyle*)
 * @param bbox (Rect)
 * @return (Rect)
 */
static Rect filter_region(const Cx* cx, Element* filter, const ComputedStyle* cs, Rect bbox) {
    bool user = sv_keyword(filter, sv_n.filterUnits, "userSpaceOnUse");
    f32 bw = user ? cx->vw : 1, bh = user ? cx->vh : 1;
    Rect r = {sv_attr_len(cx, cs, filter, A_x, bw, -0.1f * bw),
              sv_attr_len(cx, cs, filter, A_y, bh, -0.1f * bh),
              sv_attr_len(cx, cs, filter, A_width, bw, 1.2f * bw),
              sv_attr_len(cx, cs, filter, A_height, bh, 1.2f * bh)};
    return user ? r
                : (Rect){bbox.x + r.x * bbox.w, bbox.y + r.y * bbox.h, r.w * bbox.w, r.h * bbox.h};
}

/**
 * Map a rectangle by a matrix that only scales and moves.
 * @param m (Mat)
 * @param r (Rect)
 * @return (Rect)
 */
static Rect map_px(Mat m, Rect r) {
    return (Rect){r.x * m.a + m.e, r.y * m.d + m.f, r.w * m.a, r.h * m.d};
}

/**
 * Tell whether the pixels of a result may tell a secret: a colour in it came from currentcolor.
 * @param f (FE*)
 * @param p (const Element*)
 * @param cs (const ComputedStyle*)
 * @param in (int)
 * @return (bool)
 */
static bool tainted(FE* f, const Element* p, const ComputedStyle* cs, int in) {
    const Atom t = p->tag;
    if (t == sv_n.feFlood)
        return cs->flood_current;
    if (t == sv_n.feTurbulence || t == sv_n.feImage)
        return false;
    if (t == sv_n.feMerge) {
        for (Element* k = el_first_child(&p->n); k; k = el_next_sibling(k))
            if (k->ns == NS_SVG && k->tag == sv_n.feMergeNode &&
                f->res[input_of(f, k, sv_n.in)].taint)
                return true;
        return false;
    }
    if (f->res[in].taint || (t == sv_n.feDropShadow && cs->flood_current))
        return true;
    if ((t == sv_n.feDiffuseLighting || t == sv_n.feSpecularLighting) &&
        str_find(style_text(cs, PROP_lighting_color), S("currentcolor")) >= 0)
        return true;
    return (t == sv_n.feBlend || t == sv_n.feComposite || t == sv_n.feDisplacementMap) &&
           f->res[input_of(f, p, sv_n.in2)].taint;
}

/**
 * Replaces *cur with what the filter makes of it. False: out of resources.
 * @param cx (Cx*)
 * @param filter (Element*)
 * @param l (const FilterLayer*)
 * @param cur (Surface**)
 * @param taint (bool*)
 * @return (bool)
 */
static bool run_element(Cx* cx, Element* filter, const FilterLayer* l, Surface** cur, bool* taint) {
    const ComputedStyle* cs = style_of(cx->se, filter);
    if (!cs)
        return true;
    FE* f         = xcalloc(1, sizeof *f);
    Surface* src  = *cur;
    f->cx         = cx;
    f->filter     = filter;
    f->to_px      = l->to_px;
    f->sx         = l->to_px.a;
    f->sy         = l->to_px.d;
    f->bbox       = l->bbox;
    f->units_bbox = sv_keyword(filter, sv_n.primitiveUnits, "objectBoundingBox");
    f->w          = src->w;
    f->h          = src->h;
    f->e          = l->e;
    f->ecs        = l->cs;
    f->region     = ir_and(ir_round(map_px(l->to_px, filter_region(cx, filter, cs, l->bbox))),
                           (IR){0, 0, src->w, src->h});
    keep_only(src, f->region);
    f->res[0]       = (Res){.s = {src}, .sub = f->region, .borrowed = true};
    f->res[1]       = (Res){.s = {copy_of(cx, src)}, .sub = f->region};
    f->res[2]       = (Res){.s = {fresh(cx, src->w, src->h)}, .sub = f->region};
    f->res[0].taint = f->res[1].taint = *taint;
    f->n                              = 3;
    bool ok = f->res[1].s[0] && f->res[2].s[0], any = false;
    if (ok)
        for (int y = 0; y < src->h; y++) {
            u32* p = row(f->res[1].s[0], y);
            for (int x = 0; x < src->w; x++)
                p[x] &= 0xFF000000;
        }
    for (Element* p = el_first_child(&filter->n); ok && p && f->n < MAX_PRIMS + 3;
         p          = el_next_sibling(p)) {
        if (!is_primitive(p))
            continue;
        const ComputedStyle* pcs = style_of(cx->se, p);
        if (!pcs)
            continue;
        any          = true;
        bool lin     = !str_eq(style_text(pcs, PROP_color_interpolation_filters), S("srgb"));
        IR sub       = subregion(f, p, pcs);
        int in       = input_of(f, p, sv_n.in);
        bool dirty   = tainted(f, p, pcs, in);
        const int by = p->tag == sv_n.feDisplacementMap ? input_of(f, p, sv_n.in2) : -1;
        Surface* s;
        if (by >= 0 && f->res[by].taint) {
            const Surface* same = res_get(f, in, lin);
            s                   = same ? copy_of(cx, same) : NULL;
        } else
            s = primitive(f, p, pcs, lin, sub, in);
        if (!s) {
            ok = false;
            break;
        }
        if (memcmp(&sub, &(IR){0, 0, f->w, f->h}, sizeof sub))
            keep_only(s, sub);
        Str name = str_trim(el_get(p, sv_n.result));

        Res* prev = &f->res[f->n - 1];
        if (f->n > 3 && !prev->name) {
            surface_free(prev->s[0]);
            surface_free(prev->s[1]);
            prev->s[0] = prev->s[1] = NULL;
        }
        Res* r    = &f->res[f->n++];
        *r        = (Res){.name = name.n ? atom(name) : 0, .sub = sub, .taint = dirty};
        *taint    = dirty;
        r->s[lin] = s;
    }
    Surface* out = NULL;
    if (ok) {
        if (any) {
            out                   = res_get(f, f->n - 1, false);
            f->res[f->n - 1].s[0] = NULL;
        } else
            out = fresh(cx, src->w, src->h);
        ok = out != NULL;
    }
    for (int i = 0; i < f->n; i++)
        for (int k = 0; k < 2; k++)
            if (!(f->res[i].borrowed && k == 0))
                surface_free(f->res[i].s[k]);
    free(f);
    if (out) {
        surface_free(src);
        *cur = out;
    }
    return ok;
}

/**
 * How far, in px, something outside the visible part can influence it. INFINITY: anywhere.
 * @param cx (Cx*)
 * @param filter (Element*)
 * @param sx (f32)
 * @param sy (f32)
 * @param bbox (Rect)
 * @return (f32)
 */
static f32 reach_of(Cx* cx, Element* filter, f32 sx, f32 sy, Rect bbox) {
    f32 r = 0, k = MAX(sx, sy), y;
    if (sv_keyword(filter, sv_n.primitiveUnits, "objectBoundingBox"))
        k *= MAX(bbox.w, bbox.h);
    for (Element* p = el_first_child(&filter->n); p; p = el_next_sibling(p)) {
        if (p->ns != NS_SVG)
            continue;
        if (p->tag == sv_n.feGaussianBlur || p->tag == sv_n.feDropShadow) {
            f32 x = num2(p, sv_n.stdDeviation, 2, &y);
            r += 3 * k * MAX(fabsf(x), fabsf(y)) + 2;
        }
        if (p->tag == sv_n.feOffset || p->tag == sv_n.feDropShadow)
            r += k * MAX(fabsf(sv_attr_num(p, sv_n.dx, 2)), fabsf(sv_attr_num(p, sv_n.dy, 2)));
        if (p->tag == sv_n.feMorphology) {
            f32 x = num2(p, sv_n.radius, 0, &y);
            r += k * MAX(fabsf(x), fabsf(y)) + 1;
        }
        if (p->tag == sv_n.feDisplacementMap)
            r += k * fabsf(sv_attr_num(p, sv_n.scale, 0)) / 2 + 1;
        if (p->tag == sv_n.feConvolveMatrix)
            r += 100;
        if (p->tag == sv_n.feDiffuseLighting || p->tag == sv_n.feSpecularLighting)
            r += 2;
        if (p->tag == sv_n.feTile || (p->tag == sv_n.feTurbulence && el_has(p, sv_n.stitchTiles)) ||
            p->tag == sv_n.feImage)
            return INFINITY;
    }
    UNUSED(cx);
    return r;
}

/**
 * Return the <filter> that a url() in a filter list names, or NULL.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param f (const Filter*)
 * @return (Element*)
 */
static Element* filter_el(Cx* cx, Element* e, const Filter* f) {
    Element* x = f->kind == FILTER_URL ? sv_ref(cx, e, f->url) : NULL;
    return x && x->tag == T_filter && !sv_active(cx, x) ? x : NULL;
}

/**
 * Tell whether e has a filter; one broken reference turns the whole list off.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
bool sv_filter_valid(Cx* cx, Element* e, const ComputedStyle* cs) {
    for (int i = 0; i < cs->nfilter; i++)
        if (cs->filter[i].kind == FILTER_URL && !filter_el(cx, e, &cs->filter[i]))
            return false;
    return cs->nfilter > 0;
}

/**
 * Move the sides of a rectangle outwards by x and y.
 * @param r (Rect*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
static void grow(Rect* r, f32 x, f32 y) {
    r->x -= x;
    r->y -= y;
    r->w += 2 * x;
    r->h += 2 * y;
}

/**
 * Send what cx paints to a surface for e's filter; NULL when nothing shows or it is too big.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param bbox (Rect)
 * @param own (Rect)
 * @return (FilterLayer*)
 */
FilterLayer* sv_filter_begin(Cx* cx, Element* e, const ComputedStyle* cs, Rect bbox, Rect own) {
    Mat dev = mat_mul(cx->base, cx->m), inv;
    if (!mat_invert(dev, &inv))
        return NULL;
    bool aligned = dev.b == 0 && dev.c == 0 && dev.a > 0 && dev.d > 0;
    f32 sx = hypotf(dev.a, dev.b), sy = hypotf(dev.c, dev.d), reach = 0;
    Rect r = own, all = own;
    for (int i = 0; i < cs->nfilter; i++) {
        const Filter* f = &cs->filter[i];
        if (f->kind == FILTER_BLUR) {
            grow(&r, 3 * f->v[0], 3 * f->v[1]);
            reach += 3 * MAX(f->v[0] * sx, f->v[1] * sy) + 2;
        } else if (f->kind == FILTER_DROP_SHADOW) {
            Rect s = {r.x + f->v[0], r.y + f->v[1], r.w, r.h};
            grow(&s, 3 * f->v[2], 3 * f->v[2]);
            r = rect_union(r, s);
            reach += 3 * f->v[2] * MAX(sx, sy) + MAX(fabsf(f->v[0]) * sx, fabsf(f->v[1]) * sy) + 2;
        } else if (f->kind == FILTER_URL) {
            Element* x               = filter_el(cx, e, f);
            const ComputedStyle* fcs = x ? style_of(cx->se, x) : NULL;
            if (!fcs)
                return NULL;
            r = filter_region(cx, x, fcs, bbox);
            reach += reach_of(cx, x, sx, sy, bbox);
            if (i == 0)
                all = r;
        }
        all = rect_union(all, r);
    }
    if (rect_empty(r) || rect_empty(all) || !isfinite(all.x + all.w + all.y + all.h))
        return NULL;
    Mat g   = aligned ? dev : (Mat){sx, 0, 0, sy, 0, 0};
    Rect px = map_px(g, all);
    if (isfinite(reach)) {
        Rect vis = canvas_clip_device(cx->c);
        if (!aligned)
            vis = map_px(g, mat_rect(inv, vis));
        grow(&vis, reach + 1, reach + 1);
        px = rect_intersect(px, vis);
    }
    if (rect_empty(px))
        return NULL;
    if (px.w * px.h > MAX_AREA || px.w > 16000 || px.h > 16000) {
        f32 k   = MIN(sqrtf(MAX_AREA / (px.w * px.h)), MIN(16000 / px.w, 16000 / px.h)) * 0.99f;
        g       = mat_mul((Mat){k, 0, 0, k, 0, 0}, g);
        px      = (Rect){px.x * k, px.y * k, px.w * k, px.h * k};
        aligned = false;
    }
    f32 x0 = floorf(px.x), y0 = floorf(px.y);
    px = (Rect){x0, y0, ceilf(px.x + px.w) - x0, ceilf(px.y + px.h) - y0};
    g.e -= x0;
    g.f -= y0;
    Canvas* c;
    Surface* s = sv_offscreen(cx, (Rect){0, 0, px.w, px.h}, &c);
    if (!s)
        return NULL;
    FilterLayer* l = xcalloc(1, sizeof *l);
    *l             = (FilterLayer){.outer   = *cx,
                                   .inner   = c,
                                   .src     = s,
                                   .to_px   = g,
                                   .px      = px,
                                   .aligned = aligned,
                                   .e       = e,
                                   .cs      = cs,
                                   .bbox    = bbox};
    canvas_set_tone(c, canvas_tone(cx->c));
    sv_retarget(cx, c, g);
    return l;
}

/**
 * Run the filter list on what was painted, draw the result to dst and free l.
 * @param l (FilterLayer*)
 * @param cx (Cx*)
 * @param dst (Canvas*)
 * @return (void)
 */
void sv_filter_end(FilterLayer* l, Cx* cx, Canvas* dst) {
    canvas_free(l->inner);
    Cx in        = l->outer;
    Surface* cur = l->src;
    bool ok = true, taint = false;
    for (int i = 0; ok && i < l->cs->nfilter; i++) {
        const Filter* f = &l->cs->filter[i];
        if (f->kind == FILTER_URL) {
            Element* x  = filter_el(&in, l->e, f);
            Active slot = {x, in.active};
            Cx fx       = in;
            fx.active   = &slot;
            ok          = x && run_element(&fx, x, l, &cur, &taint);
        } else {
            Surface* n = run_gfx(&in, cur, f, l->to_px);
            ok         = n != NULL;
            taint |= f->kind == FILTER_DROP_SHADOW && f->v[3] > 0;
            if (n) {
                surface_free(cur);
                cur = n;
            }
        }
    }
    if (ok) {
        Rect all = {0, 0, (f32)cur->w, (f32)cur->h}, at = {l->px.x, l->px.y, all.w, all.h};
        Mat inv;
        canvas_save(dst);
        if (l->aligned) {
            canvas_set_transform(dst, MAT_ID);
            canvas_draw_image(dst, cur, all, at, false);
        } else if (mat_invert(l->to_px, &inv)) {
            canvas_set_transform(dst, mat_mul(mat_mul(cx->base, cx->m), inv));
            canvas_draw_image(dst, cur, all, all, true);
        }
        canvas_restore(dst);
    }
    surface_free(cur);
    free(l);
}
