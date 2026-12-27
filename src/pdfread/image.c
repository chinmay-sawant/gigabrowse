#include "internal.h"
#include "image.h"

#define CACHE_BYTES (96u << 20)
#define MAX_SIDE (1 << 20)

typedef struct Samples {
    int w, h, n, bits;
    Buf data;
    size_t stride;
    ColorSpace* own;
} Samples;

typedef struct Dict {
    PdfFile* d;
    Obj o;
} Dict;

/**
 * Look up a key of a picture by its name or the short one of inline pictures.
 * @param k (Dict)
 * @param full (const char*)
 * @param brief (const char*)
 * @return (Obj)
 */
static Obj get(Dict k, const char* full, const char* brief) {
    Obj v = pdf_get(k.d, k.o, full);
    return v.kind == PO_NULL && brief ? pdf_get(k.d, k.o, brief) : v;
}

/**
 * Decode the stream of a picture. False: not possible, or too large.
 * @param k (Dict)
 * @param s (Samples*)
 * @return (bool)
 */
static bool read_samples(Dict k, Samples* s) {
    PdfFile* d = k.d;
    Codec left;
    Buf raw = {0};
    s->w    = obj_int(get(k, "Width", "W"), 0);
    s->h    = obj_int(get(k, "Height", "H"), 0);
    s->bits = obj_int(get(k, "BitsPerComponent", "BPC"), 8);
    if (!pdf_decode_until_image(d, k.o, &raw, &left))
        return false;
    bool ok = true;
    if (!left.name.n) {
        s->data = raw;
        return s->w > 0 && s->h > 0;
    }
    if (str_eq(left.name, S("DCTDecode")) || str_eq(left.name, S("DCT"))) {
        ok      = jpeg_samples(buf_str(&raw), obj_int(pdf_get(d, left.parms, "ColorTransform"), -1),
                               &s->w, &s->h, &s->n, &s->data);
        s->bits = 8;
    } else if (str_eq(left.name, S("JPXDecode"))) {
        JpxImage im;
        ok = jpx_decode(buf_str(&raw), &im);
        if (ok) {
            s->w    = im.w;
            s->h    = im.h;
            s->n    = im.n;
            s->bits = 8;
            s->data = (Buf){(char*)im.px, (size_t)im.w * (size_t)im.h * (size_t)im.n, 0};
            s->own  = cs_device(im.space == 12 ? 4 : im.n >= 3 ? 3 : 1);
        }
    } else if (str_eq(left.name, S("CCITTFaxDecode")) || str_eq(left.name, S("CCF"))) {
        Obj black = pdf_get(d, left.parms, "BlackIs1"),
            al    = pdf_get(d, left.parms, "EncodedByteAlign");
        ccitt_decode(buf_str(&raw), obj_int(pdf_get(d, left.parms, "K"), 0),
                     obj_int(pdf_get(d, left.parms, "Columns"), 1728), s->h,
                     al.kind == PO_BOOL && al.b, black.kind == PO_BOOL && black.b, &s->data);
        s->bits   = 1;
        s->stride = ((size_t)MAX(0, obj_int(pdf_get(d, left.parms, "Columns"), 1728)) + 7) / 8;
    } else if (str_eq(left.name, S("JBIG2Decode"))) {
        Buf globals = {0};
        pdf_decode(d, pdf_get(d, left.parms, "JBIG2Globals"), &globals);
        ok = jbig2_decode(buf_str(&globals), buf_str(&raw), s->w, s->h, &s->data);
        for (size_t i = 0; i < s->data.n; i++)
            s->data.p[i] = (char)~s->data.p[i];
        s->bits = 1;
        buf_free(&globals);
    } else
        ok = false;
    buf_free(&raw);
    return ok && s->w > 0 && s->h > 0;
}

/**
 * Read one sample of a row.
 * @param row (const u8*)
 * @param n (size_t)
 * @param i (size_t)
 * @param bits (int)
 * @return (u32)
 */
static inline u32 sample(const u8* row, size_t n, size_t i, int bits) {
    if (bits == 8)
        return i < n ? row[i] : 0;
    if (bits == 16)
        return 2 * i + 1 < n ? (u32)row[2 * i] << 8 | row[2 * i + 1] : 0;
    size_t bit = i * (size_t)bits;
    return bit / 8 < n ? row[bit / 8] >> (8 - bits - (int)(bit & 7)) & ((1u << bits) - 1) : 0;
}

/**
 * Pack a colour without alpha.
 * @param c (Color)
 * @return (u32)
 */
static u32 pack(Color c) {
    return 0xFF000000u | (u32)lrintf(CLAMP(c.r, 0, 1) * 255) << 16 |
           (u32)lrintf(CLAMP(c.g, 0, 1) * 255) << 8 | (u32)lrintf(CLAMP(c.b, 0, 1) * 255);
}

typedef struct Coloring {
    const ColorSpace* cs;
    int n, bits;
    f32 decode[2 * MAX_COMPONENTS];
    bool plain;
    u32* table;
    int nkey;
    int key[2 * MAX_COMPONENTS];
    u32 last[MAX_COMPONENTS];
    u32 last_px;
    bool has_last;
} Coloring;

/**
 * Turn one pixel's samples into a colour.
 * @param c (Coloring*)
 * @param v (const u32*)
 * @return (u32)
 */
static u32 color_of(Coloring* c, const u32* v) {
    if (c->table)
        return c->table[v[0]];
    if (c->has_last && !memcmp(v, c->last, (size_t)c->n * sizeof *v))
        return c->last_px;
    f32 f[MAX_COMPONENTS], most = (f32)((1u << c->bits) - 1);
    for (int i = 0; i < c->n; i++)
        f[i] = c->decode[2 * i] + (f32)v[i] / most * (c->decode[2 * i + 1] - c->decode[2 * i]);
    memcpy(c->last, v, (size_t)c->n * sizeof *v);
    c->has_last       = true;
    return c->last_px = pack(cs_color(c->cs, f));
}

/**
 * Get ready to colour samples.
 * @param c (Coloring*)
 * @param k (Dict)
 * @param cs (const ColorSpace*)
 * @param s (const Samples*)
 * @return (void)
 */
static void coloring_init(Coloring* c, Dict k, const ColorSpace* cs, const Samples* s) {
    *c = (Coloring){.cs = cs, .n = cs->n, .bits = s->bits};
    f32 normal[2 * MAX_COMPONENTS];
    cs_decode_default(cs, s->bits, normal);
    memcpy(c->decode, normal, sizeof normal);
    pdf_numbers(k.d, get(k, "Decode", "D"), c->decode, 2 * cs->n);
    c->plain = s->bits == 8 && (cs->kind == CS_RGB || cs->kind == CS_GRAY) &&
               !memcmp(c->decode, normal, (size_t)cs->n * 2 * sizeof(f32));
    Obj mask = pdf_get(k.d, k.o, "Mask");
    if (mask.kind == PO_ARRAY) {
        f32 v[2 * MAX_COMPONENTS];
        c->nkey = pdf_numbers(k.d, mask, v, 2 * cs->n) / 2;
        c->nkey = c->nkey == cs->n ? c->nkey : 0;
        for (int i = 0; i < 2 * c->nkey; i++)
            c->key[i] = whole(v[i]);
    }
    if (cs->n == 1 && s->bits <= 8) {
        u32* t = xcalloc((size_t)1 << s->bits, sizeof *t);
        for (u32 v = 0; v < 1u << s->bits; v++)
            t[v] = color_of(c, &v);
        c->table = t;
    }
}

/**
 * Colour a row of w pixels.
 * @param c (Coloring*)
 * @param row (const u8*)
 * @param n (size_t)
 * @param w (int)
 * @param o (u32*)
 * @return (void)
 */
static void color_row(Coloring* c, const u8* row, size_t n, int w, u32* o) {
    if (c->plain && c->cs->kind == CS_RGB && !c->nkey) {
        int full = (int)MIN((size_t)w, n / 3);
        for (int x = 0; x < full; x++, row += 3)
            o[x] = 0xFF000000u | (u32)row[0] << 16 | (u32)row[1] << 8 | row[2];
        for (int x = full; x < w; x++)
            o[x] = 0xFF000000u;
        return;
    }
    u32 v[MAX_COMPONENTS];
    for (int x = 0; x < w; x++) {
        for (int i = 0; i < c->n; i++)
            v[i] = sample(row, n, (size_t)x * (size_t)c->n + (size_t)i, c->bits);
        o[x]     = color_of(c, v);
        bool key = c->nkey > 0;
        for (int i = 0; i < c->nkey && key; i++)
            key = (int)v[i] >= c->key[2 * i] && (int)v[i] <= c->key[2 * i + 1];
        if (key)
            o[x] = 0;
    }
}

typedef struct Shrinker {
    Surface* s;
    int by, w, rows, y;
    u32* sum;
} Shrinker;

/**
 * Add a row; every so many rows one row of the result is done.
 * @param k (Shrinker*)
 * @param row (const u32*)
 * @param h (int)
 * @return (void)
 */
static void shrink_row(Shrinker* k, const u32* row, int h) {
    if (k->by == 1) {
        memcpy(k->s->px + (size_t)k->y * (size_t)k->s->stride, row, (size_t)k->w * 4);
        k->y++;
        return;
    }
    for (int x = 0; x < k->w; x++) {
        u32* s = k->sum + (size_t)(x / k->by) * 4;
        s[0] += row[x] & 255;
        s[1] += row[x] >> 8 & 255;
        s[2] += row[x] >> 16 & 255;
        s[3] += row[x] >> 24;
    }
    if (++k->rows % k->by && k->rows != h)
        return;
    int high = (k->rows - 1) % k->by + 1;
    u32* o   = k->s->px + (size_t)k->y * (size_t)k->s->stride;
    for (int x = 0; x < k->s->w; x++) {
        const u32* s = k->sum + (size_t)x * 4;
        u32 n        = (u32)(high * MIN(k->by, k->w - x * k->by));
        o[x]         = (s[0] + n / 2) / n | (s[1] + n / 2) / n << 8 | (s[2] + n / 2) / n << 16 |
               (s[3] + n / 2) / n << 24;
    }
    memset(k->sum, 0, (size_t)k->s->w * 16);
    k->y++;
}

/**
 * Start making a picture of w times h smaller. False: too large.
 * @param k (Shrinker*)
 * @param w (int)
 * @param h (int)
 * @param by (int)
 * @return (bool)
 */
static bool shrink_start(Shrinker* k, int w, int h, int by) {
    *k = (Shrinker){.by = by, .w = w};
    if ((u64)((w + by - 1) / by) * (u64)((h + by - 1) / by) > MAX_PIXELS)
        return false;
    k->s   = surface_new((w + by - 1) / by, (h + by - 1) / by);
    k->sum = k->s ? xcalloc((size_t)k->s->w, 16) : NULL;
    return k->s != NULL;
}

/**
 * Tell whether row y matters: there is data for it, or for one before it in the same group of rows
 * that become one.
 * @param s (const Samples*)
 * @param stride (size_t)
 * @param y (int)
 * @param by (int)
 * @return (bool)
 */
static bool more_rows(const Samples* s, size_t stride, int y, int by) {
    return (size_t)y * stride < s->data.n || y % by;
}

/**
 * Make a surface of a stencil, painted with one colour where it is on.
 * @param k (Dict)
 * @param s (const Samples*)
 * @param fill (Color)
 * @param shrink (int)
 * @return (Surface*)
 */
static Surface* stencil(Dict k, const Samples* s, Color fill, int shrink) {
    f32 dec[2] = {0, 1};
    pdf_numbers(k.d, get(k, "Decode", "D"), dec, 2);
    u8 flip = dec[0] > dec[1] ? 0 : 1;
    Shrinker t;
    if (!shrink_start(&t, s->w, s->h, shrink))
        return NULL;
    u32 on        = (u32)lrintf(CLAMP(fill.a, 0, 1) * 255) << 24;
    on            = on >> 24 == 255 ? pack(fill) : on;
    size_t stride = s->stride ? s->stride : ((size_t)s->w * (size_t)s->bits + 7) / 8;
    u32* row      = xmalloc((size_t)s->w * 4);
    for (int y = 0; y < s->h && more_rows(s, stride, y, shrink) && !pdf_late(k.d); y++) {
        size_t at   = (size_t)y * stride;
        const u8* p = (const u8*)s->data.p + MIN(at, s->data.n);
        size_t n    = at < s->data.n ? MIN(stride, s->data.n - at) : 0;
        for (int x = 0; x < s->w; x++) {
            u32 v  = (size_t)x / 8 < n ? sample(p, n, (size_t)x, 1) : flip;
            row[x] = (v ^ flip) ? on : 0;
        }
        shrink_row(&t, row, s->h);
    }
    free(row);
    free(t.sum);
    return t.s;
}

/**
 * Make a gray surface into the alpha of another; both may be stretched to the larger size.
 * @param s (Surface*)
 * @param mask (Surface*)
 * @param matte (const f32*)
 * @return (Surface*)
 */
static Surface* apply_alpha(Surface* s, Surface* mask, const f32* matte) {
    int w = MAX(s->w, mask->w), h = MAX(s->h, mask->h);
    if ((u64)w * (u64)h > MAX_PIXELS) {
        w = s->w;
        h = s->h;
    }
    Surface* o = surface_new(w, h);
    if (!o)
        return s;
    for (int y = 0; y < h; y++) {
        const u32 *sr = s->px + (size_t)((i64)y * s->h / h) * (size_t)s->stride,
                  *mr = mask->px + (size_t)((i64)y * mask->h / h) * (size_t)mask->stride;
        u32* p        = o->px + (size_t)y * (size_t)o->stride;
        for (int x = 0; x < w; x++) {
            u32 c = sr[(i64)x * s->w / w], a = mr[(i64)x * mask->w / w] & 255, v = a << 24;
            for (int sh = 0; sh < 24; sh += 8) {
                u32 q = c >> sh & 255;
                if (matte && a) {
                    f32 m = matte[2 - sh / 8] * 255;
                    q     = (u32)CLAMP(m + ((f32)q - m) * 255 / (f32)a, 0, 255);
                }
                v |= (q * a + 127) / 255 << sh;
            }
            p[x] = v;
        }
    }
    surface_free(s);
    return o;
}

static Surface* decode_image(Dict k, Obj resources, Color fill, int shrink, bool as_mask);

/**
 * Apply the soft mask or the stencil mask that a picture names.
 * @param k (Dict)
 * @param s (Surface*)
 * @param resources (Obj)
 * @param smp (const Samples*)
 * @param shrink (int)
 * @return (Surface*)
 */
static Surface* with_mask(Dict k, Surface* s, Obj resources, const Samples* smp, int shrink) {
    Obj soft = pdf_get(k.d, k.o, "SMask"), hard = pdf_get(k.d, k.o, "Mask");
    Surface* m = NULL;
    f32 matte[4];
    bool has_matte = false;
    UNUSED(smp);
    if (soft.kind == PO_STREAM) {
        m         = decode_image((Dict){k.d, soft}, resources, (Color){0}, shrink, true);
        has_matte = pdf_numbers(k.d, pdf_get(k.d, soft, "Matte"), matte, 4) == 3;
    } else if (hard.kind == PO_STREAM) {
        m = decode_image((Dict){k.d, hard}, resources, (Color){1, 1, 1, 1}, shrink, true);
    }
    if (!m)
        return s;
    s = apply_alpha(s, m, has_matte ? matte : NULL);
    surface_free(m);
    return s;
}

/**
 * Choose the colour space of samples: that of the dictionary, or what the codec says.
 * @param k (Dict)
 * @param resources (Obj)
 * @param s (Samples*)
 * @return (ColorSpace*)
 */
static ColorSpace* space_of(Dict k, Obj resources, Samples* s) {
    Obj space      = get(k, "ColorSpace", "CS");
    ColorSpace* cs = space.kind == PO_NULL ? NULL : cs_new(k.d, space, resources);
    if (!cs)
        cs = s->own ? s->own : cs_device(s->n ? s->n : 1);
    else
        cs_free(s->own);
    if (!cs->n || (s->n && s->n < cs->n)) {
        cs_free(cs);
        cs = cs_device(s->n ? s->n : 1);
    }
    return cs;
}

/**
 * Turn samples into pixels, made smaller on the way; NULL when that is too large.
 * @param d (const PdfFile*)
 * @param c (Coloring*)
 * @param s (const Samples*)
 * @param n (int)
 * @param shrink (int)
 * @return (Surface*)
 */
static Surface* color_all(const PdfFile* d, Coloring* c, const Samples* s, int n, int shrink) {
    int per       = s->n ? s->n : n;
    size_t stride = s->stride ? s->stride : ((size_t)s->w * (size_t)per * (size_t)s->bits + 7) / 8;
    Shrinker t;
    if (!shrink_start(&t, s->w, s->h, shrink))
        return NULL;
    u32* row   = xmalloc((size_t)s->w * 4);
    u8* packed = per != n ? xmalloc((size_t)s->w * (size_t)n) : NULL;
    for (int y = 0; y < s->h && more_rows(s, stride, y, shrink) && !pdf_late(d); y++) {
        size_t at   = (size_t)y * stride;
        const u8* p = (const u8*)s->data.p + MIN(at, s->data.n);
        size_t have = at < s->data.n ? MIN(stride, s->data.n - at) : 0;
        if (packed) {
            for (int x = 0; x < s->w && have == stride; x++)
                memcpy(packed + (size_t)x * (size_t)n, p + (size_t)x * (size_t)per, (size_t)n);
            p    = packed;
            have = have == stride ? (size_t)s->w * (size_t)n : 0;
        }
        if (!have)
            memset(row, 0, (size_t)s->w * 4);
        else
            color_row(c, p, have, s->w, row);
        shrink_row(&t, row, s->h);
    }
    free(row);
    free(packed);
    free(t.sum);
    return t.s;
}

/**
 * Tell whether samples may have so many bits.
 * @param bits (int)
 * @return (bool)
 */
static bool good_bits(int bits) { return bits <= 16 && bits > 0 && !(bits & (bits - 1)); }

/**
 * Decode a picture and all that belongs to it. as_mask: only its gray counts.
 * @param k (Dict)
 * @param resources (Obj)
 * @param fill (Color)
 * @param shrink (int)
 * @param as_mask (bool)
 * @return (Surface*)
 */
static Surface* decode_image(Dict k, Obj resources, Color fill, int shrink, bool as_mask) {
    Samples s        = {0};
    Surface* o       = NULL;
    Obj stencil_mask = get(k, "ImageMask", "IM");
    if (!read_samples(k, &s) || !good_bits(s.bits) || s.w > MAX_SIDE || s.h > MAX_SIDE) {
        buf_free(&s.data);
        cs_free(s.own);
        return NULL;
    }
    shrink = CLAMP(shrink, 1, 64);
    while ((u64)(s.w / shrink) * (u64)(s.h / shrink) > MAX_PIXELS && shrink < 64)
        shrink++;
    if (stencil_mask.kind == PO_BOOL && stencil_mask.b && s.bits == 1) {
        o = stencil(k, &s, fill, shrink);
        buf_free(&s.data);
        return o;
    }
    ColorSpace* cs = space_of(k, resources, &s);
    Coloring c;
    coloring_init(&c, k, cs, &s);
    o = color_all(k.d, &c, &s, cs->n, shrink);
    free(c.table);
    buf_free(&s.data);
    if (o && !as_mask)
        o = with_mask(k, o, resources, &s, shrink);
    cs_free(cs);
    return o;
}

/**
 * Drop the pictures used longest ago until the cache is small enough.
 * @param d (PdfFile*)
 * @return (void)
 */
static void trim_cache(PdfFile* d) {
    while (d->image_bytes > CACHE_BYTES && d->images.n > 1) {
        size_t old = 0;
        for (size_t i = 1; i < d->images.n; i++)
            if (d->images.p[i].used < d->images.p[old].used)
                old = i;
        const Surface* s = d->images.p[old].s;
        d->image_bytes -= s ? (size_t)s->w * (size_t)s->h * 4 : 0;
        surface_free(d->images.p[old].s);
        vec_remove(&d->images, old);
    }
}

/**
 * Get a picture, decoded or from the cache; NULL when it cannot be shown.
 * @param d (PdfFile*)
 * @param stream (Obj)
 * @param resources (Obj)
 * @param fill (Color)
 * @param shrink (int)
 * @return (Surface*)
 */
Surface* pdf_image(PdfFile* d, Obj stream, Obj resources, Color fill, int shrink) {
    u32 num = stream.kind == PO_STREAM ? stream.st->num : 0;
    for (size_t i = 0; num && i < d->images.n; i++) {
        CachedImage* c = &d->images.p[i];
        if (c->num == num && c->shrink == shrink && !memcmp(&c->fill, &fill, sizeof fill)) {
            c->used = ++d->clock;
            return c->s;
        }
    }
    Surface* s = decode_image((Dict){d, stream}, resources, fill, shrink, false);
    if (s)
        surface_freeze(s);
    vec_push(&d->images, (CachedImage){num, shrink, fill, s, ++d->clock});
    d->image_bytes += s ? (size_t)s->w * (size_t)s->h * 4 : 0;
    trim_cache(d);
    return s;
}

/**
 * Get a picture that stands in a content stream.
 * @param d (PdfFile*)
 * @param dict (Obj)
 * @param data (Str)
 * @param resources (Obj)
 * @param fill (Color)
 * @return (Surface*)
 */
Surface* pdf_inline_image(PdfFile* d, Obj dict, Str data, Obj resources, Color fill) {
    StreamObj st = {.dict = &dict, .raw = data, .plain = true};
    Obj o        = {.kind = PO_STREAM, .st = &st};
    return pdf_image(d, o, resources, fill, 1);
}

/**
 * Empty the cache.
 * @param d (PdfFile*)
 * @return (void)
 */
void images_free_all(PdfFile* d) {
    for (size_t i = 0; i < d->images.n; i++)
        surface_free(d->images.p[i].s);
    vec_free(&d->images);
    d->image_bytes = 0;
}
