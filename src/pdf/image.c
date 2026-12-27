#include "internal.h"

enum { DOTS = 300, QUALITY = 90 };

/**
 * Hash the pixels of a surface.
 * @param s (const Surface*)
 * @return (u64)
 */
static u64 hash_pixels(const Surface* s) {
    u64 h = 0x9E3779B97F4A7C15u ^ (u64)s->w << 32 ^ (u64)s->h;
    for (int y = 0; y < s->h; y++) {
        const u32* p = s->px + (size_t)y * (size_t)s->stride;
        for (int x = 0; x < s->w; x++)
            h = (h ^ p[x]) * 0xFF51AFD7ED558CCDu, h ^= h >> 32;
    }
    return h;
}

/**
 * Turn a premultiplied pixel into its colour.
 * @param p (u32)
 * @return (u32) 0xRRGGBB
 */
static u32 plain(u32 p) {
    const u32 a = p >> 24;
    if (a == 255)
        return p & 0xFFFFFF;
    if (!a)
        return 0;
    const u32 r = MIN(((p >> 16 & 255) * 255 + a / 2) / a, 255),
              g = MIN(((p >> 8 & 255) * 255 + a / 2) / a, 255),
              b = MIN(((p & 255) * 255 + a / 2) / a, 255);
    return r << 16 | g << 8 | b;
}

/**
 * Append a row with the filter of PNG that leaves the smallest numbers.
 * @param b (Buf*)
 * @param row (const u8*)
 * @param up (const u8*) the row above
 * @param n (int) bytes
 * @param bpp (int) of them in a pixel
 * @return (void)
 */
static void put_filtered(Buf* b, const u8* row, const u8* up, int n, int bpp) {
    int best  = 0;
    u64 least = UINT64_MAX;
    buf_reserve(b, 5 * ((size_t)n + 1));
    u8* const at = (u8*)b->p + b->n;
    for (int f = 0; f < 5; f++) {
        u8* o   = at + (size_t)f * ((size_t)n + 1);
        u64 sum = 0;
        *o++    = (u8)f;
        for (int i = 0; i < n; i++) {
            const int l = i >= bpp ? row[i - bpp] : 0, u = up[i], c = i >= bpp ? up[i - bpp] : 0;
            const int e = l + u - c, dl = abs(e - l), du = abs(e - u), dc = abs(e - c);
            const int guess[] = {0, l, u, (l + u) / 2, dl <= du && dl <= dc ? l : du <= dc ? u : c};
            o[i]              = (u8)(row[i] - guess[f]);
            sum += (u64)abs((i8)o[i]);
        }
        if (sum < least) {
            least = sum;
            best  = f;
        }
    }
    memmove(at, at + (size_t)best * ((size_t)n + 1), (size_t)n + 1);
    b->n += (size_t)n + 1;
}

typedef struct Plane {
    u8 *row, *up;
    int n, bpp;
    Buf out;
} Plane;

/**
 * Append the row that was filled in, and take the next one.
 * @param p (Plane*)
 * @return (void)
 */
static void plane_row(Plane* p) {
    put_filtered(&p->out, p->row, p->up, p->n, p->bpp);
    u8* t  = p->up;
    p->up  = p->row;
    p->row = t;
}

/**
 * Get ready for rows of n bytes.
 * @param n (int)
 * @param bpp (int)
 * @return (Plane)
 */
static Plane plane(int n, int bpp) {
    return (Plane){xcalloc((size_t)n + 1, 1), xcalloc((size_t)n + 1, 1), n, bpp, {0}};
}

/**
 * Write a plane as an image and free it.
 * @param d (PdfDoc*)
 * @param obj (int)
 * @param p (Plane*)
 * @param dict (Str)
 * @return (void)
 */
static void plane_put(PdfDoc* d, int obj, Plane* p, Str dict) {
    Buf b = {0};
    buf_puts(&b, dict);
    buf_printf(&b, "/BitsPerComponent 8/DecodeParms<</Predictor 15/Colors %d/Columns %d>>", p->bpp,
               p->n / p->bpp);
    obj_stream(d, obj, buf_str(&b), buf_str(&p->out));
    buf_free(&b);
    buf_free(&p->out);
    free(p->row);
    free(p->up);
}

typedef struct Colors {
    u32 of[256];
    int n;
    bool gray, solid;
} Colors;

/**
 * Return the place of a colour among those of a picture, adding it; 256: no room.
 * @param c (Colors*)
 * @param v (u32)
 * @param hint (int) where it was last
 * @return (int)
 */
static int color_at(Colors* c, u32 v, int hint) {
    if (hint < c->n && c->of[hint] == v)
        return hint;
    for (int i = 0; i < c->n; i++)
        if (c->of[i] == v)
            return i;
    if (c->n < 256)
        c->of[c->n] = v;
    return c->n < 256 ? c->n++ : 256;
}

/**
 * Look at the colours of a surface.
 * @param s (const Surface*)
 * @param c (Colors*)
 * @return (void)
 */
static void colors_of(const Surface* s, Colors* c) {
    *c       = (Colors){.gray = true, .solid = true};
    int hint = 0;
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++) {
            const u32 p = s->px[(size_t)y * (size_t)s->stride + (size_t)x], v = plain(p);
            c->solid &= p >> 24 == 255;
            c->gray &= (v >> 16) == (v & 255) && (v >> 8 & 255) == (v & 255);
            if (c->n <= 256) {
                hint = color_at(c, v, hint);
                if (hint == 256)
                    c->n = 257;
            }
        }
}

/**
 * Write the pixels of a surface without a loss.
 * @param d (PdfDoc*)
 * @param obj (int)
 * @param s (const Surface*)
 * @param head (Str) entries that the picture and its mask share
 * @return (void)
 */
static void put_pixels(PdfDoc* d, int obj, const Surface* s, Str head) {
    Colors c;
    Buf dict = {0};
    colors_of(s, &c);
    const bool few = c.n <= 256 && !c.gray;
    const int bpp  = few || c.gray ? 1 : 3;
    Plane rgb = plane(s->w * bpp, bpp), alpha = {0};
    if (!c.solid)
        alpha = plane(s->w, 1);
    int hint = 0;
    for (int y = 0; y < s->h; y++) {
        const u32* p = s->px + (size_t)y * (size_t)s->stride;
        for (int x = 0; x < s->w; x++) {
            const u32 v = plain(p[x]);
            if (few) {
                rgb.row[x] = (u8)(hint = color_at(&c, v, hint));
            } else if (bpp == 1) {
                rgb.row[x] = (u8)v;
            } else {
                rgb.row[3 * x]     = (u8)(v >> 16);
                rgb.row[3 * x + 1] = (u8)(v >> 8);
                rgb.row[3 * x + 2] = (u8)v;
            }
            if (!c.solid)
                alpha.row[x] = (u8)(p[x] >> 24);
        }
        plane_row(&rgb);
        if (!c.solid)
            plane_row(&alpha);
    }
    buf_puts(&dict, head);
    if (few) {
        buf_printf(&dict, "/ColorSpace[/Indexed/DeviceRGB %d<", c.n - 1);
        for (int i = 0; i < c.n; i++)
            buf_printf(&dict, "%06X", c.of[i]);
        buf_puts(&dict, S(">]"));
    } else
        buf_puts(&dict, c.gray ? S("/ColorSpace/DeviceGray") : S("/ColorSpace/DeviceRGB"));
    if (!c.solid) {
        const int mask = obj_new(d);
        Buf m          = {0};
        buf_puts(&m, head);
        buf_puts(&m, S("/ColorSpace/DeviceGray"));
        plane_put(d, mask, &alpha, buf_str(&m));
        buf_free(&m);
        buf_printf(&dict, "/SMask %d 0 R", mask);
    }
    plane_put(d, obj, &rgb, buf_str(&dict));
    buf_free(&dict);
}

/**
 * Write the alpha of a surface as light.
 * @param d (PdfDoc*)
 * @param obj (int)
 * @param s (const Surface*)
 * @param head (Str)
 * @return (void)
 */
static void put_veil(PdfDoc* d, int obj, const Surface* s, Str head) {
    Plane p  = plane(s->w, 1);
    Buf dict = {0};
    for (int y = 0; y < s->h; y++) {
        for (int x = 0; x < s->w; x++)
            p.row[x] = (u8)(s->px[(size_t)y * (size_t)s->stride + (size_t)x] >> 24);
        plane_row(&p);
    }
    buf_puts(&dict, head);
    buf_puts(&dict, S("/ColorSpace/DeviceGray"));
    plane_put(d, obj, &p, buf_str(&dict));
    buf_free(&dict);
}

/**
 * Write a colour profile, or find it: files of one camera all have the same.
 * @param d (PdfDoc*)
 * @param icc (Str)
 * @param comps (int)
 * @return (int)
 */
static int profile_put(PdfDoc* d, Str icc, int comps) {
    const u64 h = str_hash(icc);
    for (size_t i = 0; i < d->images.n; i++)
        if (d->images.p[i].hash == h && !d->images.p[i].w)
            return d->images.p[i].obj;
    const int obj = obj_new(d);
    Buf b         = {0};
    buf_printf(&b, "/N %d", comps);
    obj_stream(d, obj, buf_str(&b), icc);
    buf_free(&b);
    vec_push(&d->images, (PdfImage){.hash = h, .obj = obj});
    return obj;
}

/**
 * Write the JPEG file a surface was decoded from, if readers of PDF files know its kind.
 * @param d (PdfDoc*)
 * @param im (PdfImage*)
 * @param s (const Surface*)
 * @return (bool)
 */
static bool put_jpeg(PdfDoc* d, PdfImage* im, const Surface* s) {
    const Str file = d->info.jpeg ? d->info.jpeg(d->info.ud, s) : S("");
    JpegInfo j;
    if (!file.n || !jpeg_info(file, &j))
        return false;
    const bool turned = j.orientation >= 5;
    const bool ok     = (j.comps == 1 || j.comps == 3) && (turned ? j.h : j.w) == s->w &&
                    (turned ? j.w : j.h) == s->h;
    if (ok) {
        Buf b = {0};
        buf_printf(&b,
                   "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8"
                   "/Filter/DCTDecode%s%s",
                   j.w, j.h, im->smooth ? "/Interpolate true" : "",
                   j.rgb ? "/DecodeParms<</ColorTransform 0>>" : "");
        if (j.icc.n)
            buf_printf(&b, "/ColorSpace[/ICCBased %d 0 R]",
                       profile_put(d, buf_str(&j.icc), j.comps));
        else
            buf_printf(&b, "/ColorSpace/Device%s", j.comps == 1 ? "Gray" : "RGB");
        obj_stream_raw(d, im->obj, buf_str(&b), file);
        buf_free(&b);
        im->orientation = CLAMP(j.orientation, 1, 8);
    }
    buf_free(&j.icc);
    return ok;
}

/**
 * Write a picture that has lost detail already as a JPEG.
 * @param d (PdfDoc*)
 * @param im (const PdfImage*)
 * @param s (const Surface*)
 * @return (bool)
 */
static bool put_photo(PdfDoc* d, const PdfImage* im, const Surface* s) {
    const int w = MAX((int)ceilf((f32)s->w * im->part - 0.01f), 1), h = MAX(s->h * w / s->w, 1);
    Buf jpeg = {0}, b = {0};
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++)
            if (s->px[(size_t)y * (size_t)s->stride + (size_t)x] >> 24 != 255)
                return false;
    Surface* less = im->part < 1 ? surface_new(w, h) : NULL;
    if (less) {
        Canvas* c = canvas_new(less);
        canvas_draw_image(c, s, (Rect){0, 0, (f32)s->w, (f32)s->h}, (Rect){0, 0, (f32)w, (f32)h},
                          true);
        canvas_free(c);
        s = less;
    }
    const bool ok = jpeg_encode(s, QUALITY, &jpeg);
    if (ok) {
        buf_printf(&b,
                   "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8"
                   "/Filter/DCTDecode/ColorSpace/DeviceRGB%s",
                   s->w, s->h, im->smooth ? "/Interpolate true" : "");
        obj_stream_raw(d, im->obj, buf_str(&b), buf_str(&jpeg));
    }
    buf_free(&b);
    buf_free(&jpeg);
    surface_free(less);
    return ok;
}

/**
 * Write a picture, or find it if it is in the file already.
 * @param d (PdfDoc*)
 * @param s (const Surface*)
 * @param smooth (bool)
 * @param width (f32) of it on the page, in points
 * @return (PdfImage)
 */
PdfImage image_put(PdfDoc* d, const Surface* s, bool smooth, f32 width) {
    PdfImage im    = {.hash        = hash_pixels(s),
                      .w           = s->w,
                      .h           = s->h,
                      .smooth      = smooth,
                      .veil        = stream_top(d)->veil,
                      .part        = 1,
                      .orientation = 1};
    const f32 part = MIN(width * DOTS / 72 / (f32)s->w, 1);
    for (size_t i = d->images.n; i-- > 0;) {
        const PdfImage* o = &d->images.p[i];
        if (o->hash == im.hash && o->w == im.w && o->h == im.h && o->smooth == smooth &&
            o->veil == im.veil && o->part >= part * 0.8f)
            return *o;
    }
    im.obj    = obj_new(d);
    bool done = !im.veil && put_jpeg(d, &im, s);
    if (!done && !im.veil && d->info.lossy && d->info.lossy(d->info.ud, s)) {
        im.part = part;
        done    = put_photo(d, &im, s);
        if (!done)
            im.part = 1;
    }
    if (!done) {
        Buf b = {0};
        buf_printf(&b, "/Type/XObject/Subtype/Image/Width %d/Height %d%s", s->w, s->h,
                   smooth ? "/Interpolate true" : "");
        (im.veil ? put_veil : put_pixels)(d, im.obj, s, buf_str(&b));
        buf_free(&b);
    }
    vec_push(&d->images, im);
    return im;
}
