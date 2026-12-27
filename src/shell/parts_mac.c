#include "parts_mac.h"

/**
 * Make an NSString of a C string.
 * @param s (const char*)
 * @return (id)
 */
static id text(const char* s) { return MSG(id, CLS("NSString"), "stringWithUTF8String:", s); }

/**
 * Create an sRGB BGRA IOSurface of w by h pixels, or NULL; the caller releases it.
 * @param w (int)
 * @param h (int)
 * @return (id)
 */
id mac_surface(int w, int h) {
    id keys[4] = {text("IOSurfaceWidth"), text("IOSurfaceHeight"), text("IOSurfaceBytesPerElement"),
                  text("IOSurfacePixelFormat")};
    id vals[4] = {MSG(id, CLS("NSNumber"), "numberWithInt:", w),
                  MSG(id, CLS("NSNumber"), "numberWithInt:", h),
                  MSG(id, CLS("NSNumber"), "numberWithInt:", 4),
                  MSG(id, CLS("NSNumber"), "numberWithUnsignedInt:", (unsigned)'BGRA')};
    id d = MSG(id, CLS("NSDictionary"), "dictionaryWithObjects:forKeys:count:", (const id*)vals,
               (const id*)keys, 4UL);
    id s = MSG(id, MSG(id, CLS("IOSurface"), "alloc"), "initWithProperties:", d);
    if (!s)
        return NULL;
    CGColorSpaceRef cs   = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CFPropertyListRef pl = CGColorSpaceCopyPropertyList(cs);
    if (pl) {
        MSG(void, s, "setAttachment:forKey:", (id)pl, text("IOSurfaceColorSpace"));
        CFRelease(pl);
    }
    CGColorSpaceRelease(cs);
    return s;
}

/**
 * MediaFrame.release of a picture of a part.
 * @param f (MediaFrame*)
 * @return (void)
 */
static void picture_release(MediaFrame* f) {
    surface_free(f->s);
    MSG(void, f->native, "release");
    free(f);
}

/**
 * PartHost.make: a transparent picture in memory of the window server.
 * @param w (int)
 * @param h (int)
 * @return (MediaFrame*)
 */
static MediaFrame* picture_make(int w, int h) {
    id s = mac_surface(w, h);
    if (!s || MSG(int, s, "lockWithOptions:seed:", 0U, (unsigned*)NULL) != 0) {
        MSG(void, s, "release");
        return NULL;
    }
    Surface* px   = xcalloc(1, sizeof *px);
    px->px        = MSG(void*, s, "baseAddress");
    px->w         = w;
    px->h         = h;
    px->stride    = (int)(MSG(long, s, "bytesPerRow") / 4);
    MediaFrame* f = xcalloc(1, sizeof *f);
    *f = (MediaFrame){.refs = 1, .s = px, .w = w, .h = h, .native = s, .release = picture_release};
    for (int y = 0; y < h; y++)
        memset(px->px + (size_t)y * (size_t)px->stride, 0, (size_t)w * 4);
    return f;
}

/**
 * PartHost.done: the window server may read it now.
 * @param f (MediaFrame*)
 * @return (void)
 */
static void picture_done(MediaFrame* f) {
    MSG(int, f->native, "unlockWithOptions:seed:", 0U, (unsigned*)NULL);
}

/**
 * Return what a browser needs to have its parts shown here.
 * @return (const PartHost*)
 */
const PartHost* part_layers_host(void) {
    static const PartHost host = {.make = picture_make, .done = picture_done};
    return &host;
}

/**
 * Remove a layer and let go of its picture.
 * @param l (PartLayer*)
 * @return (void)
 */
static void drop(PartLayer* l) {
    MSG(void, l->clip, "removeFromSuperlayer");
    MSG(void, l->layer, "setContents:", (id)NULL);
    MSG(void, l->layer, "release");
    MSG(void, l->clip, "release");
    media_frame_unref(l->part.f);
}

/**
 * Make an empty layer on top of a page.
 * @param parent (id)
 * @return (PartLayer)
 */
static PartLayer add(id parent) {
    PartLayer l = {.clip  = MSG(id, MSG(id, CLS("CALayer"), "layer"), "retain"),
                   .layer = MSG(id, MSG(id, CLS("CALayer"), "layer"), "retain")};
    MSG(void, l.clip, "setMasksToBounds:", (BOOL)YES);
    MSG(void, l.layer, "setAnchorPoint:", CGPointZero);
    MSG(void, l.layer, "setAllowsEdgeAntialiasing:", (BOOL)YES);
    MSG(void, l.clip, "addSublayer:", l.layer);
    MSG(void, parent, "addSublayer:", l.clip);
    return l;
}

/**
 * Show a part on a layer. Layers have their origin at the bottom, pictures at the top.
 * @param l (PartLayer*)
 * @param q (const PagePart*)
 * @param h (f64) of the page, points
 * @param dpr (f64)
 * @param anew (bool) the size of the page is another than before
 * @return (void)
 */
static void show(PartLayer* l, const PagePart* q, f64 h, f64 dpr, bool anew) {
    const PagePart was = l->part;
    const f64 clip_h   = (f64)q->clip.h / dpr;
    if (anew || was.f != q->f) {
        l->part.f = media_frame_ref(q->f);
        media_frame_unref(was.f);
        MSG(void, l->layer, "setBounds:", CGRectMake(0, 0, q->f->w / dpr, q->f->h / dpr));
        MSG(void, l->layer, "setContents:", (id)q->f->native);
    }
    if (anew || memcmp(&was.clip, &q->clip, sizeof q->clip))
        MSG(void, l->clip, "setFrame:",
            CGRectMake((f64)q->clip.x / dpr, h - (f64)q->clip.y / dpr - clip_h,
                       (f64)q->clip.w / dpr, clip_h));
    if (!was.f || was.alpha != q->alpha)
        MSG(void, l->layer, "setOpacity:", q->alpha);
    const Mat m = q->m;
    const f64 x = (f64)(m.e - q->clip.x) / dpr, y = (f64)(m.f - q->clip.y) / dpr,
              tall = q->f->h / dpr;
    MSG(void, l->layer, "setAffineTransform:",
        CGAffineTransformMake((f64)m.a, (f64)-m.b, (f64)-m.c, (f64)m.d, x + (f64)m.c * tall,
                              clip_h - y - (f64)m.d * tall));
    l->part.m     = m;
    l->part.alpha = q->alpha;
    l->part.clip  = q->clip;
}

/**
 * Show moving parts over a page, and no others.
 * @param s (PartLayers*)
 * @param parent (id) the layer that holds the page
 * @param h (f64)
 * @param v (const PagePart*)
 * @param n (int)
 * @param dpr (f32)
 * @return (void)
 */
void part_layers_show(PartLayers* s, id parent, f64 h, const PagePart* v, int n, f32 dpr) {
    while (s->v.n > (size_t)n)
        drop(&vec_pop(&s->v));
    if (!n)
        vec_free(&s->v);
    const bool anew = s->h != h || s->dpr != (f64)dpr;
    s->h            = h;
    s->dpr          = (f64)dpr;
    for (int i = 0; i < n; i++) {
        if ((size_t)i == s->v.n)
            vec_push(&s->v, add(parent));
        show(&s->v.p[i], &v[i], h, (f64)dpr, anew);
    }
}

/**
 * Draw the parts as they lie on a page.
 * @param s (const PartLayers*)
 * @param c (Canvas*)
 * @param x (f32) where the page is
 * @param y (f32)
 * @return (void)
 */
void part_layers_draw(const PartLayers* s, Canvas* c, f32 x, f32 y) {
    for (size_t i = 0; i < s->v.n; i++) {
        const PagePart* q = &s->v.p[i].part;
        const Rect all    = {0, 0, (f32)q->f->w, (f32)q->f->h};
        canvas_save(c);
        canvas_clip_rect(c, (Rect){q->clip.x + x, q->clip.y + y, q->clip.w, q->clip.h});
        canvas_concat(c, (Mat){1, 0, 0, 1, x, y});
        canvas_concat(c, q->m);
        canvas_set_alpha(c, q->alpha);
        canvas_draw_image(c, q->f->s, all, all, true);
        canvas_restore(c);
    }
}
