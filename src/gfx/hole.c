#include "internal.h"

/**
 * Keep what is drawn so far inside r and the clip, in another surface of the size of the target.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param under (Surface*)
 * @return (void)
 */
static void keep(Canvas* c, Rect r, Surface* under) {
    Rect at;
    Surface* s = canvas_copy_backdrop(c, 0, r, &at);
    if (!s)
        return;
    const int x = (int)at.x, y = (int)at.y;
    for (int row = 0; row < s->h && y + row < under->h; row++)
        memcpy(under->px + (size_t)(y + row) * (size_t)under->stride + x,
               s->px + (size_t)row * (size_t)s->stride,
               (size_t)MIN(s->w, under->w - x) * sizeof *s->px);
    surface_free(s);
}

/**
 * Make r transparent for a picture that goes between what is there and what is drawn from now on.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param under (Surface*) gets what was there, or NULL
 * @param clip (Rect*) gets the device pixels that may show the picture
 * @param alpha (f32*) gets how much of it is to be seen
 * @return (bool) false: nothing was cut, as the canvas is in a group, turned or faded: the picture
 *         has to go on top
 */
bool canvas_cut_keep(Canvas* c, Rect r, Surface* under, Rect* clip, f32* alpha) {
    const State* s = cv_state(c);
    const IRect in = ir_and(s->clip, drect_out(mat_drect(s->ctm, r)));
    const Mat m    = s->ctm;
    Rect at;
    *clip  = ir_empty(in)
                 ? (Rect){0}
                 : (Rect){(f32)in.x0, (f32)in.y0, (f32)(in.x1 - in.x0), (f32)(in.y1 - in.y0)};
    *alpha = s->alpha;
    for (size_t i = 1; i < c->layers.n; i++)
        *alpha *= c->layers.p[i].opacity;
    if (c->layers.n > 1 || m.b != 0 || m.c != 0)
        return false;
    if (under && !c->sum)
        keep(c, r, under);
    return canvas_cut(c, r, &at);
}
