#include "video_mac.h"
#define FontVariation MacFontVariation
#define Point MacPoint
#define Rect MacRect
#include <CoreVideo/CoreVideo.h>
#undef FontVariation
#undef Point
#undef Rect

/**
 * Remove a layer and let go of its pictures.
 * @param v (VideoLayer*)
 * @return (void)
 */
static void drop(VideoLayer* v) {
    MSG(void, v->layer, "removeFromSuperlayer");
    MSG(void, v->layer, "setContents:", (id)NULL);
    MSG(void, v->layer, "release");
    media_frame_unref(v->before);
    media_frame_unref(v->f);
}

/**
 * Put a picture on a layer. One brighter than white is given as the decoder made it: how bright it
 * gets is up to the screen, and macOS brings it down on one that cannot.
 * @param layer (id)
 * @param f (const MediaFrame*)
 * @return (void)
 */
void video_layer_picture(id layer, const MediaFrame* f) {
    MSG(void, layer, "setWantsExtendedDynamicRangeContent:", (BOOL)(f->bright != NULL));
    MSG(void, layer, "setContents:",
        (id)CVPixelBufferGetIOSurface((CVPixelBufferRef)(f->bright ? f->bright : f->native)));
}

/**
 * Show a picture on a layer.
 * @param v (VideoLayer*)
 * @param f (MediaFrame*)
 * @return (void)
 */
static void picture(VideoLayer* v, MediaFrame* f) {
    if (v->f == f)
        return;
    media_frame_unref(v->before);
    v->before = v->f;
    v->f      = media_frame_ref(f);
    video_layer_picture(v->layer, f);
}

/**
 * Show videos beneath a page, and no others.
 * @param s (VideoLayers*)
 * @param parent (id) the layer that holds the page
 * @param face (id) the layer in it with what the page paints
 * @param v (const PageVideo*)
 * @param n (int)
 * @param dpr (f32)
 * @return (void)
 */
void video_layers_show(VideoLayers* s, id parent, id face, const PageVideo* v, int n, f32 dpr) {
    while (s->v.n > (size_t)n)
        drop(&vec_pop(&s->v));
    if (!n) {
        vec_free(&s->v);
        return;
    }
    const f64 h = MSG_RECT(face, "bounds").size.height;
    for (int i = 0; i < n; i++) {
        if ((size_t)i == s->v.n) {
            VideoLayer l = {.layer = MSG(id, MSG(id, CLS("CALayer"), "layer"), "retain")};
            MSG(void, parent, "insertSublayer:below:", l.layer, face);
            vec_push(&s->v, l);
        }
        VideoLayer* l = &s->v.p[i];
        const Rect r  = {v[i].at.x / dpr, v[i].at.y / dpr, v[i].at.w / dpr, v[i].at.h / dpr};
        l->at         = v[i].at;
        MSG(void, l->layer, "setFrame:", CGRectMake(r.x, h - r.y - r.h, r.w, r.h));
        picture(l, v[i].f);
    }
}

/**
 * Draw the videos as they lie beneath a page.
 * @param s (const VideoLayers*)
 * @param c (Canvas*)
 * @param x (f32) where the page is
 * @param y (f32)
 * @return (void)
 */
void video_layers_draw(const VideoLayers* s, Canvas* c, f32 x, f32 y) {
    for (size_t i = 0; i < s->v.n; i++) {
        const VideoLayer* l = &s->v.p[i];
        const Surface* p    = l->f->s;
        canvas_draw_image(c, p, (Rect){0, 0, (f32)p->w, (f32)p->h},
                          (Rect){l->at.x + x, l->at.y + y, l->at.w, l->at.h}, true);
    }
}
