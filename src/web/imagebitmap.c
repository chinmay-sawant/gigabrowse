#include "canvas.h"
#include "fetch.h"
#define BMP ((ImageBitmap*)w->self)

/**
 * Finalizer of ImageBitmap: free the pixels.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void bitmap_finalize(JSRuntime* rt, void* p) {
    Surface* s = image_bitmap_take(p, true);
    if (s)
        surface_free(s);
}

/**
 * Make an ImageBitmap that owns s and freezes it; clean means origin-clean.
 * @param w (Web*)
 * @param s (Surface*)
 * @param clean (bool)
 * @return (ImageBitmap*)
 */
ImageBitmap* image_bitmap_new(Web* w, Surface* s, bool clean) {
    ImageBitmap* b = web_obj_new(w, WI_ImageBitmap, sizeof *b);
    b->s           = s;
    if (s)
        surface_freeze(s);
    b->clean = clean;
    return b;
}

/**
 * Turn straight pixels into premultiplied ones or back.
 * @param s (Surface*)
 * @param straight (bool) what they are to be
 * @return (void)
 */
static void convert(Surface* s, bool straight) {
    u8* line = xmalloc((size_t)s->w * 4);
    for (int y = 0; y < s->h; y++) {
        u32* px = s->px + (size_t)y * (size_t)s->stride;
        if (straight)
            surface_to_rgba(line, px, (size_t)s->w);
        for (int x = 0; x < s->w; x++) {
            u8* p = line + (size_t)x * 4;
            if (straight) {
                px[x] = (u32)p[3] << 24 | (u32)p[0] << 16 | (u32)p[1] << 8 | p[2];
                continue;
            }
            p[0] = (u8)(px[x] >> 16);
            p[1] = (u8)(px[x] >> 8);
            p[2] = (u8)px[x];
            p[3] = (u8)(px[x] >> 24);
        }
        if (!straight)
            surface_from_rgba(px, line, (size_t)s->w);
    }
    free(line);
}

/**
 * Return the pixels of a bitmap as everything but WebGL wants them.
 * @param b (ImageBitmap*)
 * @return (Surface*) borrowed, or NULL
 */
Surface* image_bitmap_surface(ImageBitmap* b) {
    if (!b->s || !b->straight || b->blended)
        return b->blended ? b->blended : b->s;
    b->blended = surface_copy(b->s, 0, 0, b->s->w, b->s->h);
    if (!b->blended)
        return b->s;
    convert(b->blended, false);
    surface_freeze(b->blended);
    return b->blended;
}

/**
 * Take the pixels out of a bitmap, which is detached then.
 * @param b (ImageBitmap*)
 * @param straight (bool) as they are; false: premultiplied
 * @return (Surface*) the caller's, or NULL
 */
Surface* image_bitmap_take(ImageBitmap* b, bool straight) {
    Surface* s    = straight ? b->s : image_bitmap_surface(b);
    Surface* rest = s == b->s ? b->blended : b->s;
    if (rest)
        surface_free(rest);
    b->s = b->blended = NULL;
    return s;
}

/**
 * Make a bitmap for createImageBitmap(), whose pixels are straight already or are to be if raw.
 * @param w (Web*)
 * @param s (Surface*)
 * @param clean (bool)
 * @param straight (bool)
 * @param raw (bool)
 * @return (ImageBitmap*)
 */
static ImageBitmap* bitmap_of(Web* w, Surface* s, bool clean, bool straight, bool raw) {
    if (straight != raw)
        convert(s, raw);
    ImageBitmap* b = image_bitmap_new(w, s, clean);
    b->straight    = raw;
    return b;
}

/**
 * Serialization of ImageBitmap: copy it to another realm; throws if detached or not clean.
 * @param to (Web*)
 * @param p (void*)
 * @return (JSValue)
 */
static JSValue bitmap_clone(Web* to, void* p) {
    ImageBitmap* b = p;
    if (!b->s)
        return web_throw_dom(to->cx, "DataCloneError",
                             "An ImageBitmap is detached and could not be cloned.");
    if (!b->clean)
        return web_throw_dom(to->cx, "DataCloneError",
                             "Non-origin-clean ImageBitmap cannot be cloned.");
    Surface* s = surface_copy(b->s, 0, 0, b->s->w, b->s->h);
    return SELF(bitmap_of(to, s, true, b->straight, b->straight));
}

/**
 * Transfer of ImageBitmap: move the pixels to another realm; check only asks if it may.
 * @param to (Web*)
 * @param p (void*)
 * @param check (bool)
 * @return (JSValue)
 */
static JSValue bitmap_transfer(Web* to, void* p, bool check) {
    ImageBitmap* b = p;
    if (check)
        return b->s && b->clean ? JS_TRUE : 0;
    Surface* s = image_bitmap_take(b, true);
    return SELF(bitmap_of(to, s, true, b->straight, b->straight));
}

/**
 * Append the size and the pixels, row by row; false when it threw.
 * @param w (Web*)
 * @param p (void*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool bitmap_save(Web* w, void* p, Buf* out) {
    const ImageBitmap* b = p;
    if (!b->s || !b->clean) {
        web_throw_dom(w->cx, "DataCloneError", "An ImageBitmap is %s and could not be cloned.",
                      b->s ? "not origin-clean" : "detached");
        return false;
    }
    const u32 head[4] = {(u32)b->s->w, (u32)b->s->h, b->s->inked, b->straight};
    buf_put(out, head, sizeof head);
    for (int y = 0; y < b->s->h; y++)
        buf_put(out, b->s->px + (size_t)y * (size_t)b->s->stride, (size_t)b->s->w * 4);
    return true;
}

/**
 * Make an ImageBitmap out of what bitmap_save wrote; null when it is not that.
 * @param to (Web*)
 * @param id (WebIfaceId)
 * @param s (Str)
 * @return (JSValue)
 */
static JSValue bitmap_load(Web* to, WebIfaceId id, Str s) {
    u32 head[4] = {0};
    UNUSED(id);
    if (s.n < sizeof head)
        return JS_NULL;
    memcpy(head, s.p, sizeof head);
    const size_t bytes = (size_t)head[0] * head[1] * 4, at = s.n - bytes;
    if (!head[0] || !head[1] || head[0] > 32767 || head[1] > 32767 || bytes > s.n ||
        (at != sizeof head && at != sizeof head - sizeof *head))
        return JS_NULL;
    if (at != sizeof head)
        head[3] = 0;
    Surface* o = surface_new((int)head[0], (int)head[1]);
    if (!o)
        return JS_NULL;
    o->inked = head[2] != 0;
    for (u32 y = 0; y < head[1]; y++)
        memcpy(o->px + (size_t)y * (size_t)o->stride, s.p + at + (size_t)y * head[0] * 4,
               (size_t)head[0] * 4);
    return SELF(bitmap_of(to, o, true, head[3] != 0, head[3] != 0));
}

WEB_CLASS(ImageBitmap, .finalize = bitmap_finalize, .clone = bitmap_clone,
          .transfer = bitmap_transfer, .save = bitmap_save, .load = bitmap_load);

WEB_GET(ImageBitmap, width) { return js_int(BMP->s ? BMP->s->w : 0); }

WEB_GET(ImageBitmap, height) { return js_int(BMP->s ? BMP->s->h : 0); }

WEB_OP(ImageBitmap, close) {
    bitmap_finalize(NULL, BMP);
    return JS_UNDEFINED;
}

typedef struct BmpOpts {
    bool has_rect;
    i64 x, y, w, h;
    u32 rw, rh;
    bool flip, raw, pixelated;
} BmpOpts;

/**
 * Tell whether the pixels of a bitmap are those of its source: only then can they stay straight on
 * the way, as scaling blends them.
 * @param o (const BmpOpts*)
 * @return (bool)
 */
static bool plain(const BmpOpts* o) { return !o->rw && !o->rh; }

/**
 * Crops, scales, flips. s is only read. NULL: too large. scale: pixels per unit of the crop
 * rectangle.
 * @param s (const Surface*)
 * @param kx (f64)
 * @param ky (f64)
 * @param nw (i64)
 * @param nh (i64)
 * @param o (const BmpOpts*)
 * @return (Surface*)
 */
static Surface* cut(const Surface* s, f64 kx, f64 ky, i64 nw, i64 nh, const BmpOpts* o) {
    i64 x = o->has_rect ? o->x : 0, y = o->has_rect ? o->y : 0, w = o->has_rect ? o->w : nw,
        h = o->has_rect ? o->h : nh;
    if (w < 0) {
        x += w;
        w = -w;
    }
    if (h < 0) {
        y += h;
        h = -h;
    }
    i64 ow = o->rw   ? o->rw
             : o->rh ? (i64)ceil((f64)w * o->rh / (f64)h)
                     : w,
        oh = o->rh   ? o->rh
             : o->rw ? (i64)ceil((f64)h * o->rw / (f64)w)
                     : h;
    if (ow > 32767 || oh > 32767 || ow < 1 || oh < 1)
        return NULL;
    Surface* d;
    if (kx == 1 && ky == 1 && ow == w && oh == h && llabs(x) < 1 << 30 && llabs(y) < 1 << 30)
        d = surface_copy(s, (int)x, (int)y, (int)w, (int)h);
    else {
        d = surface_new((int)ow, (int)oh);
        if (!d)
            return NULL;
        Canvas* c = canvas_new(d);
        canvas_draw_image(
            c, s,
            (Rect){(f32)((f64)x * kx), (f32)((f64)y * ky), (f32)((f64)w * kx), (f32)((f64)h * ky)},
            (Rect){0, 0, (f32)ow, (f32)oh}, !o->pixelated);
        canvas_free(c);
        d->inked = s->inked;
    }
    if (d && o->flip) {
        u32* t = xmalloc((size_t)d->w * 4);
        for (int a = 0, b = d->h - 1; a < b; a++, b--) {
            u32 *p = d->px + (size_t)a * (size_t)d->stride,
                *q = d->px + (size_t)b * (size_t)d->stride;
            memcpy(t, p, (size_t)d->w * 4);
            memcpy(p, q, (size_t)d->w * 4);
            memcpy(q, t, (size_t)d->w * 4);
        }
        free(t);
    }
    return d;
}

/**
 * Task: resolve the promise in d with the value next to it.
 * @param w (Web*)
 * @param d (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void settle(Web* w, JSValue d, void* ud) {
    JSContext* cx = w->cx;
    JSValue p = js_get_index(cx, d, 0), v = js_get_index(cx, d, 1);
    web_enter(w);
    js_resolve(cx, p, v);
    web_leave(w);
}

/**
 * The options travel as an array: numbers in the order of BmpOpts.
 * @param w (Web*)
 * @param d (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void decode_blob(Web* w, JSValue d, void* ud) {
    JSContext* cx = w->cx;
    JSValue p = js_get_index(cx, d, 0), blob = js_get_index(cx, d, 1);
    f64 n[10] = {0};
    for (u32 i = 0; i < 10; i++)
        js_to_number(cx, js_get_index(cx, d, i + 2), &n[i]);
    BmpOpts o = {n[0] != 0, (i64)n[1], (i64)n[2], (i64)n[3], (i64)n[4],
                 (u32)n[5], (u32)n[6], n[7] != 0, n[8] != 0, n[9] != 0};
    Str bytes;
    Image* im           = canvas_blob_bytes(blob, &bytes) && bytes.n
                              ? image_decode_for(bytes, web_origin_id(w), o.raw && plain(&o))
                              : NULL;
    const bool straight = im && im->straight;
    Surface* s =
        im && im->nframes && im->frames[0].s ? cut(im->frames[0].s, 1, 1, im->w, im->h, &o) : NULL;
    if (im)
        image_free(im);
    web_enter(w);
    if (s)
        js_resolve(cx, p, SELF(bitmap_of(w, s, true, straight, o.raw)));
    else
        js_reject(cx, p,
                  web_dom_exception(w, S("InvalidStateError"),
                                    S("The source image could not be decoded.")));
    web_leave(w);
}

/**
 * Read the options and crop rectangle of createImageBitmap(); false when it threw.
 * @param w (WCall*)
 * @param o (BmpOpts*)
 * @return (bool)
 */
static bool read_options(WCall* w, BmpOpts* o) {
    const WVal* opt = w->a[w->overload ? 5 : 1].dict;
    *o              = (BmpOpts){.has_rect = w->overload == 1};
    if (o->has_rect) {
        o->x = w->a[1].i;
        o->y = w->a[2].i;
        o->w = w->a[3].i;
        o->h = w->a[4].i;
        if (!o->w || !o->h) {
            web_range_error(w, "The crop rect %s is 0.", o->w ? "height" : "width");
            return false;
        }
    }
    const WVal *rw = &opt[WD_ImageBitmapOptions_resizeWidth],
               *rh = &opt[WD_ImageBitmapOptions_resizeHeight];
    if ((rw->has && !rw->u) || (rh->has && !rh->u)) {
        web_fail(w, "InvalidStateError", "The resize %s is 0.",
                 rw->has && !rw->u ? "width" : "height");
        return false;
    }
    o->rw        = rw->has ? rw->u : 0;
    o->rh        = rh->has ? rh->u : 0;
    o->flip      = opt[WD_ImageBitmapOptions_imageOrientation].e == WE_ImageOrientation_flipY;
    o->raw       = opt[WD_ImageBitmapOptions_premultiplyAlpha].e == WE_PremultiplyAlpha_none;
    o->pixelated = opt[WD_ImageBitmapOptions_resizeQuality].e == WE_ResizeQuality_pixelated;
    return true;
}

/**
 * Cut the bitmap out of an ImageData; false when it threw, *out is NULL when it is too large.
 * @param w (WCall*)
 * @param d (ImageData*)
 * @param o (const BmpOpts*)
 * @param out (Surface**)
 * @param straight (bool*) set to whether its colors are not premultiplied
 * @return (bool)
 */
static bool cut_data(WCall* w, ImageData* d, const BmpOpts* o, Surface** out, bool* straight) {
    u8* b;
    size_t n;
    if (!js_buffer_bytes(d->data, &b, &n, NULL, NULL) || d->f16 || n < (u64)d->w * d->h * 4) {
        web_fail(w, "InvalidStateError", "The source data has been detached.");
        return false;
    }
    Surface* t = d->w <= 32767 && d->h <= 32767 ? surface_new((int)d->w, (int)d->h) : NULL;
    if (!t)
        return true;
    *straight = o->raw && plain(o);
    if (*straight)
        for (size_t i = 0; i < (size_t)d->w * d->h; i++, b += 4)
            t->px[i] = (u32)b[3] << 24 | (u32)b[0] << 16 | (u32)b[1] << 8 | b[2];
    else
        surface_from_rgba(t->px, b, (size_t)d->w * d->h);
    *out = cut(t, 1, 1, d->w, d->h, o);
    surface_free(t);
    return true;
}

/**
 * Cut the bitmap out of an element, canvas or bitmap; false when it threw, *out NULL: too large.
 * @param w (WCall*)
 * @param v (const WVal*)
 * @param o (const BmpOpts*)
 * @param out (Surface**)
 * @param clean (bool*) set to whether it is origin-clean
 * @param straight (bool*) set to whether its colors are not premultiplied
 * @return (bool)
 */
static bool cut_source(WCall* w, const WVal* v, const BmpOpts* o, Surface** out, bool* clean,
                       bool* straight) {
    ImgSrc i;
    const ImageBitmap* from = web_iface_of(v->v) == WI_ImageBitmap ? v->p : NULL;
    if (from && from->s && from->straight && o->raw && plain(o)) {
        *clean    = from->clean;
        *straight = true;
        *out      = cut(from->s, 1, 1, from->s->w, from->s->h, o);
        return true;
    }
    int r = img_source(w, v, &i);
    if (r < 0)
        return false;
    *clean         = i.clean;
    Surface* exact = r && o->raw && plain(o) && web_iface_of(v->v) == WI_HTMLImageElement
                         ? page_image_straight(v->p)
                         : NULL;
    if (exact && exact->w == (int)i.w && exact->h == (int)i.h) {
        *straight = true;
        *out      = cut(exact, 1, 1, exact->w, exact->h, o);
    } else if (r)
        *out = cut(i.s, i.s->w / (f64)i.w, i.s->h / (f64)i.h, (i64)i.w, (i64)i.h, o);
    else if (i.bitmap && i.w <= 32767 && i.h <= 32767) {
        Surface* t = surface_new((int)i.w, (int)i.h);
        if (t) {
            *out = cut(t, 1, 1, t->w, t->h, o);
            surface_free(t);
        }
    } else {
        web_fail(w, "InvalidStateError", "The provided element's image is not available.");
        return false;
    }
    if (exact)
        surface_free(exact);
    return true;
}

WEB_OP(WindowOrWorkerGlobalScope, createImageBitmap) {
    JSContext* cx = w->cx;
    const WVal* v = &w->a[0];
    BmpOpts o;
    if (!read_options(w, &o))
        return JS_EXCEPTION;
    JSValue p = js_promise_new(cx);
    Str bytes;
    if (canvas_blob_bytes(v->v, &bytes)) {
        JSValue d[12] = {p,
                         v->v,
                         js_bool(o.has_rect),
                         js_number((f64)o.x),
                         js_number((f64)o.y),
                         js_number((f64)o.w),
                         js_number((f64)o.h),
                         js_number(o.rw),
                         js_number(o.rh),
                         js_bool(o.flip),
                         js_bool(o.raw),
                         js_bool(o.pixelated)};
        web_post_task(w->w, decode_blob, js_array(cx, d, 12), NULL, 0);
        return p;
    }
    Surface* s = NULL;
    bool clean = true, straight = false;
    if (web_iface_of(v->v) == WI_ImageData ? !cut_data(w, v->p, &o, &s, &straight)
                                           : !cut_source(w, v, &o, &s, &clean, &straight))
        return JS_EXCEPTION;
    if (!s)
        return web_fail(w, "InvalidStateError", "The ImageBitmap could not be allocated.");
    JSValue d[2] = {p, SELF(bitmap_of(w->w, s, clean, straight, o.raw))};
    web_post_task(w->w, settle, js_array(cx, d, 2), NULL, 0);
    return p;
}
