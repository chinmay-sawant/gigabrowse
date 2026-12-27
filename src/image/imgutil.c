#include "imgutil.h"
#include <math.h>
#include <pthread.h>

enum { ENC = 16384 };

static u8 srgb_enc[ENC + 1];
static pthread_once_t enc_once = PTHREAD_ONCE_INIT;

/**
 * Build the table from linear light to 8-bit sRGB; run through pthread_once.
 * @return (void)
 */
static void enc_init(void) {
    for (int i = 0; i <= ENC; i++) {
        f64 v       = (f64)i / ENC;
        v           = v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1 / 2.4) - 0.055;
        srgb_enc[i] = (u8)(v * 255 + 0.5);
    }
}

/**
 * Convert an sRGB value 0..1 to linear light.
 * @param v (f64)
 * @return (f32)
 */
static f32 srgb_lin(f64 v) {
    return (f32)(v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4));
}

/**
 * Convert one unpremultiplied colour in place; no-op for an inactive transform.
 * @param x (const ColorXf*)
 * @param r (u8*)
 * @param g (u8*)
 * @param b (u8*)
 * @return (void)
 */
void xf_apply(const ColorXf* x, u8* r, u8* g, u8* b) {
    if (!x->active)
        return;
    if (!x->matrix) {
        *r = x->curve[*r];
        *g = x->curve[*g];
        *b = x->curve[*b];
        return;
    }
    f32 v[3]   = {x->lin[0][*r], x->lin[1][*g], x->lin[2][*b]};
    u8* out[3] = {r, g, b};
    for (int i = 0; i < 3; i++) {
        f32 y   = x->m[3 * i] * v[0] + x->m[3 * i + 1] * v[1] + x->m[3 * i + 2] * v[2];
        *out[i] = srgb_enc[(int)(CLAMP(y, 0.0f, 1.0f) * ENC + 0.5f)];
    }
}

/**
 * Convert all opaque pixels of s; translucent ones are left alone.
 * @param x (const ColorXf*)
 * @param s (Surface*)
 * @return (void)
 */
void xf_surface(const ColorXf* x, Surface* s) {
    if (!x->active)
        return;
    for (int y = 0; y < s->h; y++) {
        u32* p   = s->px + (size_t)y * (size_t)s->stride;
        u32 last = 0, res = 0;
        for (int i = 0; i < s->w; i++) {
            if (p[i] >> 24 != 255)
                continue;
            if (p[i] != last) {
                u8 r = (u8)(p[i] >> 16), g = (u8)(p[i] >> 8), b = (u8)p[i];
                last = p[i];
                xf_apply(x, &r, &g, &b);
                res = pack_rgb(r, g, b);
            }
            p[i] = res;
        }
    }
}

/**
 * Drops transforms that change nothing visible, which is the common case of an embedded sRGB
 * profile.
 * @param x (ColorXf*)
 * @return (void)
 */
static void xf_settle(ColorXf* x) {
    x->active = true;
    int worst = 0;
    for (int i = 0; i < 9 * 9 * 9; i++) {
        u8 in[3] = {(u8)(i % 9 * 255 / 8), (u8)(i / 9 % 9 * 255 / 8), (u8)(i / 81 * 255 / 8)}, o[3];
        memcpy(o, in, 3);
        xf_apply(x, &o[0], &o[1], &o[2]);
        for (int k = 0; k < 3; k++)
            worst = MAX(worst, abs(o[k] - in[k]));
    }
    x->active = worst > 1;
}

/**
 * Set up the transform for a PNG gAMA value; inactive when close to sRGB or absurd.
 * @param x (ColorXf*)
 * @param g (f64)
 * @return (void)
 */
void xf_gamma(ColorXf* x, f64 g) {
    memset(x, 0, sizeof *x);
    if (!(g > 0.01 && g < 10))
        return;
    f64 e = 1 / (g * 2.2);
    if (fabs(e - 1) < 0.05)
        return;
    for (int i = 0; i < 256; i++)
        x->curve[i] = (u8)(pow(i / 255.0, e) * 255 + 0.5);
    x->active = true;
}

/**
 * Read an ICC s15Fixed16 number.
 * @param p (const u8*)
 * @return (f64)
 */
static f64 s15f16(const u8* p) { return (i32)rd32be(p) / 65536.0; }

/**
 * Find a tag of an ICC profile and its length; NULL when absent or out of bounds.
 * @param p (const u8*)
 * @param n (size_t)
 * @param sig (const char*)
 * @param len (size_t*)
 * @return (const u8*)
 */
static const u8* icc_tag(const u8* p, size_t n, const char* sig, size_t* len) {
    u32 count = rd32be(p + 128);
    for (u32 i = 0; i < count && i < 100 && 132 + 12 * (size_t)(i + 1) <= n; i++) {
        const u8* t = p + 132 + 12 * (size_t)i;
        size_t off = rd32be(t + 4), sz = rd32be(t + 8);
        if (memcmp(t, sig, 4))
            continue;
        if (off > n || sz > n - off || sz < 12)
            return NULL;
        *len = sz;
        return p + off;
    }
    return NULL;
}

/**
 * Sample a curv or para tag at 256 inputs into linear light; false when unsupported.
 * @param p (const u8*)
 * @param n (size_t)
 * @param sig (const char*)
 * @param lin (f32[256])
 * @return (bool)
 */
static bool icc_curve(const u8* p, size_t n, const char* sig, f32 lin[256]) {
    size_t len;
    const u8* t = icc_tag(p, n, sig, &len);
    if (!t)
        return false;
    if (!memcmp(t, "curv", 4)) {
        u32 k = rd32be(t + 8);
        if (k > 65536 || 12 + 2 * (size_t)k > len)
            return false;
        f64 g = k == 1 ? rd16be(t + 12) / 256.0 : 1;
        for (int i = 0; i < 256; i++) {
            f64 v = i / 255.0;
            if (k < 2) {
                lin[i] = (f32)pow(v, g);
                continue;
            }
            f64 at = v * (k - 1);
            u32 j  = (u32)at;
            if (j >= k - 1)
                j = k - 2;
            f64 a = rd16be(t + 12 + 2 * j), b = rd16be(t + 14 + 2 * j);
            lin[i] = (f32)((a + (b - a) * (at - j)) / 65535);
        }
        return true;
    }
    if (!memcmp(t, "para", 4)) {
        static const u8 need[5] = {1, 3, 4, 5, 7};
        u32 kind                = rd16be(t + 8);
        if (kind > 4 || 12 + 4 * (size_t)need[kind] > len)
            return false;
        f64 v[7] = {0};
        for (int i = 0; i < need[kind]; i++)
            v[i] = s15f16(t + 12 + 4 * i);
        f64 g = v[0], a = kind ? v[1] : 1, b = v[2], c = v[3], d = v[4], e = v[5], f = v[6];
        if (kind == 1 || kind == 2) {
            d = a ? -b / a : 0;
            e = f = kind == 2 ? c : 0;
            c     = 0;
        }
        for (int i = 0; i < 256; i++) {
            f64 x = i / 255.0, y = kind == 0 || x >= d ? pow(MAX(a * x + b, 0), g) + e : c * x + f;
            lin[i] = isfinite(y) ? (f32)CLAMP(y, 0, 1) : 0;
        }
        return true;
    }
    return false;
}

static const f64 xyz_to_srgb[9] = {3.1338561, -1.6168667, -0.4906146, -0.9787684, 1.9161415,
                                   0.0334540, 0.0719453,  -0.2289914, 1.4052427};

/**
 * Set the matrix from the colour space with these primaries to linear sRGB.
 * @param x (ColorXf*)
 * @param col (const f64[9])
 * @return (void)
 */
static void set_matrix(ColorXf* x, const f64 col[9]) {
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            f64 s = 0;
            for (int k = 0; k < 3; k++)
                s += xyz_to_srgb[3 * i + k] * col[3 * k + j];
            x->m[3 * i + j] = (f32)s;
        }
}

/**
 * Set up the transform of an ICC matrix or gray profile; inactive for any other kind.
 * @param x (ColorXf*)
 * @param p (const u8*)
 * @param n (size_t)
 * @param gray (bool)
 * @return (void)
 */
void xf_icc(ColorXf* x, const u8* p, size_t n, bool gray) {
    memset(x, 0, sizeof *x);
    if (n < 144 || memcmp(p + 20, "XYZ ", 4))
        return;
    pthread_once(&enc_once, enc_init);
    if (gray) {
        if (memcmp(p + 16, "GRAY", 4) || !icc_curve(p, n, "kTRC", x->lin[0]))
            return;
        for (int i = 0; i < 256; i++)
            x->curve[i] = srgb_enc[(int)(x->lin[0][i] * ENC + 0.5f)];
    } else {
        f64 col[9];
        static const char *xyz[3] = {"rXYZ", "gXYZ", "bXYZ"}, *trc[3] = {"rTRC", "gTRC", "bTRC"};
        if (memcmp(p + 16, "RGB ", 4))
            return;
        for (int i = 0; i < 3; i++) {
            size_t len;
            const u8* t = icc_tag(p, n, xyz[i], &len);
            if (!t || len < 20 || !icc_curve(p, n, trc[i], x->lin[i]))
                return;
            for (int k = 0; k < 3; k++)
                col[3 * k + i] = s15f16(t + 8 + 4 * k);
        }
        set_matrix(x, col);
        x->matrix = true;
    }
    xf_settle(x);
}

/**
 * Set up the transform for H.273 code points; inactive for unknown or HDR ones.
 * @param x (ColorXf*)
 * @param primaries (int)
 * @param transfer (int)
 * @return (void)
 */
void xf_cicp(ColorXf* x, int primaries, int transfer) {
    static const f64 bt709[9]  = {0.4360747, 0.3850649, 0.1430804, 0.2225045, 0.7168786,
                                  0.0606169, 0.0139322, 0.0971045, 0.7141733};
    static const f64 p3[9]     = {0.5151187, 0.2919778,  0.1571035, 0.2411892, 0.6922441,
                                  0.0665668, -0.0010505, 0.0418791, 0.7840713};
    static const f64 bt2020[9] = {0.6734241, 0.1656411,  0.1251286, 0.2790177, 0.6753402,
                                  0.0456377, -0.0019300, 0.0299784, 0.7973330};
    memset(x, 0, sizeof *x);
    const f64* col = primaries == 1 ? bt709 : primaries == 12 ? p3 : primaries == 9 ? bt2020 : NULL;
    if (!col)
        return;
    for (int i = 0; i < 256; i++) {
        f64 v = i / 255.0;
        switch (transfer) {
        case 1:
        case 6:
        case 14:
        case 15:
            v = v < 0.081 ? v / 4.5 : pow((v + 0.099) / 1.099, 1 / 0.45);
            break;
        case 4:
            v = pow(v, 2.2);
            break;
        case 5:
            v = pow(v, 2.8);
            break;
        case 8:
            break;
        case 13:
            v = srgb_lin(v);
            break;
        default:
            return;
        }
        x->lin[0][i] = x->lin[1][i] = x->lin[2][i] = (f32)v;
    }
    pthread_once(&enc_once, enc_init);
    set_matrix(x, col);
    x->matrix = true;
    xf_settle(x);
}

/**
 * Read the orientation 1..8 from a TIFF block; 1 when absent or invalid.
 * @param p (const u8*)
 * @param n (size_t)
 * @return (int)
 */
int exif_orientation(const u8* p, size_t n) {
    if (n < 14)
        return 1;
    bool be = p[0] == 'M' && p[1] == 'M';
    if (!be && !(p[0] == 'I' && p[1] == 'I'))
        return 1;
#define R16(q) (be ? rd16be(q) : rd16le(q))
#define R32(q) (be ? rd32be(q) : rd32le(q))
    if (R16(p + 2) != 42)
        return 1;
    size_t at = R32(p + 4);
    if (at > n - 2)
        return 1;
    u32 count = R16(p + at);
    at += 2;
    for (; count-- && n - at >= 12; at += 12)
        if (R16(p + at) == 0x0112) {
            u32 type = R16(p + at + 2), v = type == 3   ? R16(p + at + 8)
                                            : type == 4 ? R32(p + at + 8)
                                                        : 1;
            return v >= 1 && v <= 8 ? (int)v : 1;
        }
#undef R16
#undef R32
    return 1;
}

/**
 * Maps output pixel (x, y) to the source for each orientation: bit 0 swap axes, bit 1 flip source
 * x, bit 2 flip source y.
 * @param s (const Surface*)
 * @param swap (bool)
 * @param fx (bool)
 * @param fy (bool)
 * @return (Surface*)
 */
static Surface* reorient(const Surface* s, bool swap, bool fx, bool fy) {
    Surface* o = surface_new(swap ? s->h : s->w, swap ? s->w : s->h);
    if (!o)
        return NULL;
    for (int y = 0; y < o->h; y++)
        for (int x = 0; x < o->w; x++) {
            int sx = swap ? y : x, sy = swap ? x : y;
            if (fx)
                sx = s->w - 1 - sx;
            if (fy)
                sy = s->h - 1 - sy;
            o->px[(size_t)y * (size_t)o->stride + (size_t)x] =
                s->px[(size_t)sy * (size_t)s->stride + (size_t)sx];
        }
    return o;
}

/**
 * Apply an EXIF orientation; consumes s and returns the upright surface, NULL on failure.
 * @param s (Surface*)
 * @param o (int)
 * @return (Surface*)
 */
Surface* surface_orient(Surface* s, int o) {
    if (!s || o < 2 || o > 8)
        return s;
    Surface* t = reorient(s, o >= 5, o == 2 || o == 3 || o == 7 || o == 8,
                          o == 3 || o == 4 || o == 6 || o == 7);
    surface_free(s);
    return t;
}

/**
 * Return a new surface with the orientation undone, as the pixels are in the file.
 * @param s (const Surface*)
 * @param o (int)
 * @return (Surface*)
 */
Surface* image_unorient(const Surface* s, int o) {
    if (o < 2 || o > 8)
        return reorient(s, false, false, false);
    if (o == 6)
        o = 8;
    else if (o == 8)
        o = 6;
    return reorient(s, o >= 5, o == 2 || o == 3 || o == 7 || o == 8,
                    o == 3 || o == 4 || o == 6 || o == 7);
}

/**
 * Wrap a surface as a still image that owns it; NULL when s is NULL.
 * @param s (Surface*)
 * @return (Image*)
 */
Image* image_single(Surface* s) {
    if (!s)
        return NULL;
    Image* im       = xcalloc(1, sizeof *im);
    im->frames      = xcalloc(1, sizeof *im->frames);
    im->frames[0].s = s;
    *im             = (Image){.w           = s->w,
                              .h           = s->h,
                              .frames      = im->frames,
                              .nframes     = 1,
                              .loops       = 1,
                              .density     = 1,
                              .orientation = 1};
    return im;
}

/**
 * Tell whether a file of this length may claim w x h pixels. See imgutil.h.
 * @param w (u64)
 * @param h (u64)
 * @param file_size (size_t)
 * @return (bool)
 */
bool image_plausible(u64 w, u64 h, size_t file_size) {
    return w && h && w <= 32767 && h <= 32767 && w * h <= 1u << 28 &&
           (w * h <= 1u << 25 || file_size >= w * h >> 13);
}

/**
 * Start collecting w x h frames; the memory budget sets how many are kept.
 * @param a (Anim*)
 * @param w (int)
 * @param h (int)
 * @param file_size (size_t)
 * @return (void)
 */
void anim_init(Anim* a, int w, int h, size_t file_size) {
    image_straight = false;
    Image* im      = xcalloc(1, sizeof *im);
    *im            = (Image){.w = w, .h = h, .loops = 1, .density = 1, .orientation = 1};
    size_t bytes   = (size_t)w * (size_t)h * 4;
    *a             = (Anim){.im       = im,
                            .cap      = (int)CLAMP(ANIM_BUDGET / MAX(bytes, 1), 1, 100000),
                            .stride   = 1,
                            .work_max = (2ull << 30) + 256 * (u64)file_size};
}

/**
 * Account for compositing work; false once the file has asked for too much.
 * @param a (Anim*)
 * @param pixels (u64)
 * @return (bool)
 */
bool anim_work(Anim* a, u64 pixels) {
    a->work += pixels + 64;
    return a->work <= a->work_max;
}

/**
 * Replace delays up to 10 ms by 100 ms.
 * @param ms (f32)
 * @return (f32)
 */
static f32 fix_delay(f32 ms) { return ms <= 10 ? 100 : ms; }

/**
 * Store a copy of the canvas as a frame; false to stop. See imgutil.h.
 * @param a (Anim*)
 * @param canvas (Surface**)
 * @param delay (f32)
 * @return (bool)
 */
bool anim_push(Anim* a, Surface** canvas, f32 delay) {
    Image* im        = a->im;
    const Surface* c = *canvas;
    if (a->cap == 1) {
        im->frames                  = xcalloc(1, sizeof *im->frames);
        im->frames[im->nframes++].s = *canvas;
        *canvas                     = NULL;
        return false;
    }
    delay = fix_delay(delay);
    if (a->phase++ % a->stride) {
        im->frames[im->nframes - 1].delay_ms += delay;
        return true;
    }
    if (im->nframes == a->cap) {
        int k = 0;
        for (int i = 0; i < im->nframes; i++) {
            if (i & 1) {
                im->frames[k - 1].delay_ms += im->frames[i].delay_ms;
                surface_free(im->frames[i].s);
            } else
                im->frames[k++] = im->frames[i];
        }
        im->nframes = k;
        a->stride *= 2;
        if ((a->phase - 1) % a->stride) {
            im->frames[k - 1].delay_ms += delay;
            return true;
        }
    }
    Surface* s = surface_new(c->w, c->h);
    if (!s)
        return false;
    for (int y = 0; y < c->h; y++)
        memcpy(s->px + (size_t)y * (size_t)s->stride, c->px + (size_t)y * (size_t)c->stride,
               (size_t)c->w * 4);
    if (!(im->nframes & (im->nframes - 1)))
        im->frames = xreallocarray(im->frames, im->nframes ? (size_t)im->nframes * 2 : 1,
                                   sizeof *im->frames);
    im->frames[im->nframes++] = (ImageFrame){s, delay};
    return true;
}

/**
 * Return the collected image, or NULL when there are no frames.
 * @param a (Anim*)
 * @return (Image*)
 */
Image* anim_done(Anim* a) {
    Image* im = a->im;
    if (!im->nframes) {
        image_free(im);
        return NULL;
    }
    if (im->nframes == 1 && a->stride == 1)
        im->frames[0].delay_ms = 0;
    return im;
}

/**
 * Free an image with its frames; NULL is allowed.
 * @param im (Image*)
 * @return (void)
 */
void image_free(Image* im) {
    if (!im || im->lent-- > 0)
        return;
    for (int i = 0; i < im->nframes; i++)
        surface_free(im->frames[i].s);
    free(im->frames);
    buf_free(&im->file);
    free(im);
}
