#include "avif.h"
#include <math.h>

enum { CURVE = 4096 };

#define BRIGHTEST (1000.0f / 203.0f)

struct AvifPainter {
    ColorXf xf;
    f32 kr, kb;

    enum { MATRIX_PLAIN, MATRIX_IDENTITY, MATRIX_YCGCO } special;

    bool full_range;
    int depth;
    bool bright, hlg;
    f32 to_linear[CURVE + 1], gamut[9];
    u8 to_srgb[CURVE + 1];
};

/**
 * Return the light that a PQ value stands for, 1 being 203 nits.
 * @param v (f64)
 * @return (f64)
 */
static f64 pq_light(f64 v) {
    const f64 p = pow(v, 1 / 78.84375), n = MAX(p - 0.8359375, 0);
    return pow(n / (18.8515625 - 18.6875 * p), 1 / 0.1593017578125) * 10000 / 203;
}

/**
 * Return the light in the scene that an HLG value stands for, up to 1.
 * @param v (f64)
 * @return (f64)
 */
static f64 hlg_light(f64 v) {
    return v <= 0.5 ? v * v / 3 : (exp((v - 0.55991073) / 0.17883277) + 0.28466892) / 12;
}

/**
 * Fill in what brings a brighter picture to the colours of the screen.
 * @param p (AvifPainter*)
 * @param c (const AvifColor*)
 * @return (void)
 */
static void set_bright(AvifPainter* p, const AvifColor* c) {
    static const f32 from_2020[9] = {1.660491f,  -0.587641f, -0.072850f, -0.124550f, 1.132900f,
                                     -0.008349f, -0.018151f, -0.100579f, 1.118730f};
    static const f32 from_p3[9]   = {1.224940f, -0.224940f, 0,          -0.042057f, 1.042057f,
                                     0,         -0.019638f, -0.078636f, 1.098274f};
    static const f32 same[9]      = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    p->bright                     = true;
    p->hlg                        = c->transfer == 18;
    memcpy(p->gamut,
           c->primaries == 9    ? from_2020
           : c->primaries == 12 ? from_p3
                                : same,
           sizeof p->gamut);
    for (int i = 0; i <= CURVE; i++) {
        const f64 v     = (f64)i / CURVE;
        p->to_linear[i] = (f32)(p->hlg ? hlg_light(v) : pq_light(v));
        p->to_srgb[i] =
            (u8)((v * v <= 0.0031308 ? v * v * 12.92 : 1.055 * pow(v * v, 1 / 2.4) - 0.055) * 255 +
                 0.5);
    }
}

/**
 * Work out what is the same for all pixels of a picture.
 * @param c (const AvifColor*)
 * @param depth (int)
 * @return (AvifPainter*)
 */
AvifPainter* avif_painter_new(const AvifColor* c, int depth) {
    AvifPainter* p = xcalloc(1, sizeof *p);
    p->depth       = depth;
    p->full_range  = c->full_range;
    p->special = c->matrix == 0 ? MATRIX_IDENTITY : c->matrix == 8 ? MATRIX_YCGCO : MATRIX_PLAIN;

    p->kr = 0.299f;
    p->kb = 0.114f;
    int m = c->matrix;
    if (m == 12)
        m = c->primaries;
    if (m == 1) {
        p->kr = 0.2126f;
        p->kb = 0.0722f;
    } else if (m == 9 || m == 10) {
        p->kr = 0.2627f;
        p->kb = 0.0593f;
    } else if (m == 7) {
        p->kr = 0.212f;
        p->kb = 0.087f;
    } else if (m == 12) {
        p->kr = 0.228975f;
        p->kb = 0.079287f;
    } else if (m == 4) {
        p->kr = 0.3f;
        p->kb = 0.11f;
    }
    const int t        = c->transfer;
    const int transfer = t == 1 || t == 6 || t == 14 || t == 15 ? 13 : t;
    if (c->icc)
        xf_icc(&p->xf, c->icc, c->icc_n, false);
    else if (transfer == 16 || transfer == 18)
        set_bright(p, c);
    else
        xf_cicp(&p->xf, c->primaries, transfer);
    return p;
}

/**
 * Free a painter.
 * @param p (AvifPainter*)
 * @return (void)
 */
void avif_painter_free(AvifPainter* p) { free(p); }

/**
 * Bring a row of a chroma plane to the size of luma, between the two rows nearest to y.
 * @param f (const Av1Frame*)
 * @param plane (int)
 * @param y (int)
 * @param w (int)
 * @param out (f32* restrict)
 * @return (void)
 */
static void chroma_row(const Av1Frame* f, int plane, int y, int w, f32* restrict out) {
    const int cw = (f->width + f->ss_x) >> f->ss_x, ch = (f->height + f->ss_y) >> f->ss_y;
    const int row         = y >> f->ss_y;
    const int other       = f->ss_y ? CLAMP(row + (y & 1 ? 1 : -1), 0, ch - 1) : row;
    const u16* restrict a = f->plane[plane] + row * f->stride[plane], * restrict b =
                                                                          f->plane[plane] +
                                                                          other * f->stride[plane];
    if (!f->ss_x) {
        for (int x = 0; x < w; x++)
            out[x] = (f32)(3 * a[x] + b[x]) * 0.25f;
        return;
    }
    const int pairs = (w - 1) / 2;
    for (int c = 0; c < pairs; c++) {
        const int m = 3 * a[c] + b[c], n = 3 * a[c + 1] + b[c + 1];
        out[2 * c + 1] = (f32)(3 * m + n) * (1 / 16.0f);
        out[2 * c + 2] = (f32)(3 * n + m) * (1 / 16.0f);
    }
    out[0] = (f32)(3 * a[0] + b[0]) * 0.25f;
    if (w % 2 == 0)
        out[w - 1] = (f32)(3 * a[cw - 1] + b[cw - 1]) * 0.25f;
}

/**
 * Bring a pixel of a bright picture to sRGB; r, g and b from 0 to 1.
 * @param p (const AvifPainter*)
 * @param r (f32)
 * @param g (f32)
 * @param b (f32)
 * @return (u32)
 */
static u32 paint_bright(const AvifPainter* p, f32 r, f32 g, f32 b) {
    f32 v[3] = {p->to_linear[(int)(CLAMP(r, 0, 1) * CURVE + 0.5f)],
                p->to_linear[(int)(CLAMP(g, 0, 1) * CURVE + 0.5f)],
                p->to_linear[(int)(CLAMP(b, 0, 1) * CURVE + 0.5f)]};
    if (p->hlg) {
        const f32 y    = 0.2627f * v[0] + 0.6780f * v[1] + 0.0593f * v[2];
        const f32 gain = powf(MAX(y, 1e-6f), 0.2f) * BRIGHTEST;
        for (int i = 0; i < 3; i++)
            v[i] *= gain;
    }
    const f32 most = MAX(v[0], MAX(v[1], v[2]));
    const f32 gain = (1 + most / (BRIGHTEST * BRIGHTEST)) / (1 + most);
    u32 out        = 0xFF;
    for (int i = 0; i < 3; i++) {
        const f32* m = p->gamut + 3 * i;
        const f32 l  = (m[0] * v[0] + m[1] * v[1] + m[2] * v[2]) * gain;
        out          = out << 8 | p->to_srgb[(int)(sqrtf(CLAMP(l, 0.0f, 1.0f)) * CURVE + 0.5f)];
    }
    return out;
}

/**
 * Return a value of 0 to 1 as a byte.
 * @param v (f32)
 * @return (u32)
 */
static inline u32 to_byte(f32 v) {
    v = v * 255 + 0.5f;
    return (u32)(v < 0 ? 0 : v > 255 ? 255 : v);
}

typedef struct Row {
    f32 *y, *u, *v;
} Row;

/**
 * Turn luma and chroma of a row into red, green and blue, in the same places.
 * @param p (const AvifPainter*)
 * @param q (const Row*)
 * @param w (int)
 * @param gray (bool)
 * @return (void)
 */
static void unmix(const AvifPainter* p, const Row* q, int w, bool gray) {
    const int up = p->depth - 8, max = (1 << p->depth) - 1;
    const f32 y0 = p->full_range ? 0 : (f32)(16 << up);
    const f32 sy = 1 / (p->full_range ? (f32)max : (f32)(219 << up));
    const f32 sc = 1 / (p->full_range ? (f32)max : (f32)(224 << up)), mid = (f32)(128 << up);
    f32* restrict a = q->y, * restrict b = q->u, * restrict c = q->v;
    if (p->special == MATRIX_IDENTITY && !gray) {
        for (int x = 0; x < w; x++) {
            const f32 g = (a[x] - y0) * sy, bl = (b[x] - y0) * sy, r = (c[x] - y0) * sy;
            a[x] = r;
            b[x] = g;
            c[x] = bl;
        }
        return;
    }
    const f32 kr = p->kr, kb = p->kb, kg = 1 - kr - kb;
    const f32 rv = 2 * (1 - kr), bu = 2 * (1 - kb), gu = bu * kb / kg, gv = rv * kr / kg;
    const bool ycgco = p->special == MATRIX_YCGCO;
    for (int x = 0; x < w; x++) {
        const f32 y = (a[x] - y0) * sy, u = (b[x] - mid) * sc, v = (c[x] - mid) * sc;
        a[x] = ycgco ? y - u + v : y + rv * v;
        b[x] = ycgco ? y + u : y - gu * u - gv * v;
        c[x] = ycgco ? y - u - v : y + bu * u;
    }
}

/**
 * Give a row of pixels the alpha of a row of the alpha plane.
 * @param alpha (const AvifAlpha*)
 * @param y (int)
 * @param w (int)
 * @param h (int)
 * @param px (u32*)
 * @return (void)
 */
static void apply_alpha(const AvifAlpha* alpha, int y, int w, int h, u32* px) {
    const Av1Frame* f = alpha->f;
    const int up = f->depth - 8, low = alpha->full_range ? 0 : 16 << up;
    const f32 scale = 1 / (alpha->full_range ? (f32)((1 << f->depth) - 1) : (f32)(219 << up));
    const u16* in   = f->plane[0] + (y * (i64)f->height / h) * f->stride[0];
    for (int x = 0; x < w; x++) {
        const int at = f->width == w ? x : (int)(x * (i64)f->width / w);
        const u32 a  = to_byte((f32)(in[at] - low) * scale);
        const u32 r = px[x] >> 16 & 255, g = px[x] >> 8 & 255, b = px[x] & 255;
        px[x] = alpha->premultiplied ? a << 24 | MIN(r, a) << 16 | MIN(g, a) << 8 | MIN(b, a)
                                     : pack_rgba(r, g, b, a, image_straight);
    }
}

/**
 * Pack a row of red, green and blue from 0 to 1 into opaque pixels.
 * @param r (const f32* restrict)
 * @param g (const f32* restrict)
 * @param b (const f32* restrict)
 * @param w (int)
 * @param o (u32* restrict)
 * @return (void)
 */
static void pack_row(const f32* restrict r, const f32* restrict g, const f32* restrict b, int w,
                     u32* restrict o) {
    for (int x = 0; x < w; x++)
        o[x] = 0xFF000000u | to_byte(r[x]) << 16 | to_byte(g[x]) << 8 | to_byte(b[x]);
}

/**
 * Paint a frame as 8-bit sRGB.
 * @param p (const AvifPainter*)
 * @param f (const Av1Frame*)
 * @param alpha (const AvifAlpha*)
 * @param w (int)
 * @param h (int)
 * @return (Surface*)
 */
Surface* avif_paint(const AvifPainter* p, const Av1Frame* f, const AvifAlpha* alpha, int w, int h) {
    Surface* s = surface_new(w, h);
    if (!s)
        return NULL;
    f32* room = xmalloc((size_t)w * 3 * sizeof *room);
    Row q     = {room, room + w, room + 2 * (size_t)w};
    for (int y = 0; y < h; y++) {
        const u16* in = f->plane[0] + y * f->stride[0];
        u32* o        = s->px + (size_t)y * (size_t)s->stride;
        for (int x = 0; x < w; x++)
            q.y[x] = in[x];
        if (f->planes > 1) {
            chroma_row(f, 1, y, w, q.u);
            chroma_row(f, 2, y, w, q.v);
        } else
            for (int x = 0; x < w; x++)
                q.u[x] = q.v[x] = (f32)(128 << (p->depth - 8));
        unmix(p, &q, w, f->planes == 1);
        if (p->bright)
            for (int x = 0; x < w; x++)
                o[x] = paint_bright(p, q.y[x], q.u[x], q.v[x]);
        else
            pack_row(q.y, q.u, q.v, w, o);
    }
    free(room);
    xf_surface(&p->xf, s);
    for (int y = 0; alpha->f && y < h; y++)
        apply_alpha(alpha, y, w, h, s->px + (size_t)y * (size_t)s->stride);
    return s;
}
