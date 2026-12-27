#include "avif.h"
#include "webp.h"

enum { MOST_SAMPLES = 1 << 25 };

struct ImageVideo {
    int codec;
    Vp8* vp8;
    Av1Decoder av1;
    AvifPainter* painter;
    AvifColor color;
    int depth;
};

/**
 * Make a decoder.
 * @param codec (int) IMAGE_VP8 or IMAGE_AV1
 * @return (ImageVideo*)
 */
ImageVideo* image_video_new(int codec) {
    ImageVideo* v = xcalloc(1, sizeof *v);
    v->codec      = codec;
    if (codec == IMAGE_VP8)
        v->vp8 = vp8_new();
    else
        av1_open(&v->av1, MOST_SAMPLES);
    return v;
}

/**
 * Free a decoder; NULL is allowed.
 * @param v (ImageVideo*)
 * @return (void)
 */
void image_video_free(ImageVideo* v) {
    if (!v)
        return;
    if (v->codec == IMAGE_VP8)
        vp8_free(v->vp8);
    else
        av1_close(&v->av1);
    avif_painter_free(v->painter);
    free(v);
}

/**
 * Turn a frame of AV1 into what the screen shows.
 * @param v (ImageVideo*)
 * @param f (const Av1Frame*)
 * @return (Surface*)
 */
static Surface* paint(ImageVideo* v, const Av1Frame* f) {
    const Av1Seq* s = &v->av1.seq;
    AvifColor c     = {s->primaries, s->transfer, s->matrix, s->full_range, NULL, 0};
    if (c.matrix == 2 && f->height >= 720)
        c.matrix = 1;
    if (!v->painter || v->depth != f->depth || c.primaries != v->color.primaries ||
        c.transfer != v->color.transfer || c.matrix != v->color.matrix ||
        c.full_range != v->color.full_range) {
        avif_painter_free(v->painter);
        v->painter = avif_painter_new(&c, f->depth);
        v->color   = c;
        v->depth   = f->depth;
    }
    return avif_paint(v->painter, f, &(AvifAlpha){0}, f->width, f->height);
}

/**
 * Decode the next packet; false when it is damaged, or a key frame has to come first.
 * @param v (ImageVideo*)
 * @param packet (Str)
 * @param out (Image**) gets the picture if there is one to show; NULL: it is not wanted
 * @return (bool)
 */
bool image_video_next(ImageVideo* v, Str packet, Image** out) {
    Surface* s = NULL;
    Av1Frame* f;
    if (out)
        *out = NULL;
    if (v->codec == IMAGE_VP8) {
        const bool ok = vp8_next(v->vp8, (const u8*)packet.p, packet.n, out ? &s : NULL);
        if (out)
            *out = image_single(s);
        return ok;
    }
    if (!av1_decode(&v->av1, packet, &f)) {
        av1_close(&v->av1);
        av1_open(&v->av1, MOST_SAMPLES);
        return false;
    }
    if (f && out)
        *out = image_single(paint(v, f));
    av1_frame_unref(f);
    return true;
}
