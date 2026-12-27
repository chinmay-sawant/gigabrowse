#include "far.h"

enum { DEEP_MAX = MAX_FRAME_DEPTH };

/**
 * Multiply all four parts of a pixel by a number from 0 to 255.
 * @param px (u32)
 * @param by (u32)
 * @return (u32)
 */
static u32 times(u32 px, u32 by) {
    u32 a = (px & 0xff00ff) * by + 0x800080, b = (px >> 8 & 0xff00ff) * by + 0x800080;
    a = (a + (a >> 8 & 0xff00ff)) >> 8 & 0xff00ff;
    b = (b + (b >> 8 & 0xff00ff)) & 0xff00ff00;
    return a | b;
}

/**
 * Put a premultiplied pixel over another one.
 * @param top (u32)
 * @param under (u32)
 * @return (u32)
 */
static u32 over(u32 top, u32 under) {
    const u32 a = top >> 24;
    if (a == 255)
        return top;
    const u32 rest = times(under, 255 - a);
    u32 out        = 0;
    for (int at = 0; at < 32; at += 8)
        out |= MIN((top >> at & 255) + (rest >> at & 255), 255) << at;
    return out;
}

static Surface* picture(Far* f, int depth);

/**
 * Draw the picture of a frame as it is to be seen through a hole.
 * @param k (const Surface*)
 * @param h (const FarHole*)
 * @param at (Rect) whole pixels of the page around it
 * @return (Surface*) of the size of `at`, or NULL
 */
static Surface* turned(const Surface* k, const FarHole* h, Rect at) {
    Surface* s = surface_new((int)at.w, (int)at.h);
    if (!s)
        return NULL;
    memset(s->px, 0, (size_t)s->stride * (size_t)s->h * sizeof *s->px);
    Canvas* c      = canvas_new(s);
    const Rect all = {0, 0, (f32)k->w, (f32)k->h};
    canvas_concat(c, (Mat){1, 0, 0, 1, -at.x, -at.y});
    canvas_concat(c, h->at);
    canvas_draw_image(c, k, all, all, true);
    canvas_free(c);
    return s;
}

typedef struct Row {
    u32* to;
    const u32 *px, *behind;
    int n, dx, have;
    u32 alpha;
    bool over;
} Row;

/**
 * Put a row of a frame between what was painted before and after it, or on top of both.
 * @param r (const Row*)
 * @return (void)
 */
static void fill_row(const Row* r) {
    for (int x = 0; x < r->n; x++) {
        const int from = x + r->dx;
        if (!r->over && r->to[x] >> 24 == 255)
            continue;
        u32 p    = r->px && from >= 0 && from < r->have ? r->px[from] : 0;
        p        = r->alpha < 255 ? times(p, r->alpha) : p;
        r->to[x] = r->over ? over(p, r->to[x]) : over(r->to[x], over(p, r->behind[x]));
    }
}

/**
 * Tell whether a picture is only moved, by whole pixels.
 * @param m (Mat)
 * @return (bool)
 */
static bool is_moved(Mat m) {
    return m.a == 1 && m.d == 1 && !m.b && !m.c && m.e == rintf(m.e) && m.f == rintf(m.f) &&
           fabsf(m.e) < 1e6f && fabsf(m.f) < 1e6f;
}

/**
 * Find the whole pixels of a picture that a hole covers.
 * @param clip (Rect)
 * @param w (int) of the picture
 * @param h (int)
 * @return (Rect) empty: none
 */
static Rect covered(Rect clip, int w, int h) {
    const f32 x0 = MAX(floorf(clip.x), 0), y0 = MAX(floorf(clip.y), 0),
              x1 = MIN(ceilf(clip.x + clip.w), (f32)w), y1 = MIN(ceilf(clip.y + clip.h), (f32)h);
    return x1 > x0 && y1 > y0 ? (Rect){x0, y0, x1 - x0, y1 - y0} : (Rect){0};
}

/**
 * Put the picture of a frame into the hole for it.
 * @param f (const Far*) the page around it
 * @param h (const FarHole*)
 * @param k (const Surface*) or NULL: there is none yet
 * @param s (Surface*) what the page around it has painted
 * @param screen (bool) and has kept apart, in its memory, what is behind the frame
 * @return (void)
 */
static void fill(const Far* f, const FarHole* h, const Surface* k, Surface* s, bool screen) {
    const Rect at = covered(h->clip, screen ? MIN(s->w, (int)f->w) : s->w,
                            screen ? MIN(s->h, (int)f->h) : s->h);
    if (rect_empty(at))
        return;
    const bool plain    = is_moved(h->at);
    Surface* own        = k && !plain ? turned(k, h, at) : NULL;
    const Surface* from = plain ? k : own;
    const int dy = plain ? (int)(at.y - h->at.f) : 0, x0 = (int)at.x, y0 = (int)at.y;
    const size_t row = (size_t)at.w * sizeof(u32);
    u32* behind      = xmalloc(row);
    Row r            = {.behind = behind,
                        .n      = (int)at.w,
                        .dx     = plain ? (int)(at.x - h->at.e) : 0,
                        .have   = from ? from->w : 0,
                        .alpha  = (u32)lroundf(CLAMP(h->alpha, 0, 1) * 255),
                        .over   = h->over};
    memset(behind, f->p->parent ? 0 : 0xff, row);
    for (int y = 0; y < (int)at.h; y++) {
        const bool in = from && y + dy >= 0 && y + dy < from->h;
        r.to          = s->px + (size_t)(y + y0) * (size_t)s->stride + x0;
        r.px          = in ? from->px + (size_t)(y + dy) * (size_t)from->stride : NULL;
        if (!h->over && screen)
            ipc_shm_read(&f->shared, f->scene.map.under + ((u64)(y + y0) * f->w + (u64)x0) * 4,
                         behind, row);
        fill_row(&r);
    }
    free(behind);
    surface_free(own);
}

/**
 * Put the frames of a page into its picture, one over the other as they were painted.
 * @param f (Far*)
 * @param s (Surface*)
 * @param depth (int)
 * @return (void)
 */
static void fill_all(Far* f, Surface* s, int depth) {
    for (u32 i = 0; i < f->holes.n; i++) {
        Far* c     = far_in(f, f->holes.p[i].serial);
        Surface* k = c && depth < DEEP_MAX ? picture(c, depth + 1) : NULL;
        fill(f, &f->holes.p[i], k, s, true);
        surface_free(k);
    }
}

/**
 * Take the picture of a page in a frame out of its memory; its renderer may paint the next one.
 * @param f (Far*)
 * @param depth (int)
 * @return (Surface*) NULL: there is none yet
 */
static Surface* picture(Far* f, int depth) {
    far_scene_look(f);
    Surface* s = f->any && f->w ? surface_new((int)f->w, (int)f->h) : NULL;
    if (s && !far_scene_copy(f, s, (Rect){0, 0, (f32)f->w, (f32)f->h}))
        page_top(f->p)->needs_paint = true;
    if (s)
        fill_all(f, s, depth);
    far_scene_taken(f);
    return s;
}

/**
 * Put the frames of the page of a tab into its picture.
 * @param f (Far*)
 * @param s (Surface*)
 * @return (void)
 */
void far_frames_drawn(Far* f, Surface* s) {
    if (f->holes.n)
        fill_all(f, s, 0);
}

/**
 * Put frames into a picture of a page that is not the one on the screen, such as a sheet of paper.
 * Each is painted for that, as it is scrolled now.
 * @param f (Far*)
 * @param tail (Str) FarHoles, or empty
 * @param s (Surface*)
 * @return (int) how many there are
 */
int far_frames_still(Far* f, Str tail, Surface* s) {
    Arena mem  = {0};
    FarHoles h = {0};
    Pack p     = {.in = tail, .mem = &mem};
    Page* page = f->p;
    int n = 0, depth = 0;
    for (const Page* up = page->parent; up; up = up->parent)
        depth++;
    if (tail.n && depth < DEEP_MAX)
        far_pack_holes(&p, &h);
    engine_enter(page->b);
    for (u32 i = 0; i < h.n && !p.bad && !page->dead && page->far == f; i++) {
        const Far* c = far_in(f, h.p[i].serial);
        Page* in     = c ? c->p : NULL;
        const f32 z = in ? in->zoom : 1, dpr = in ? in->dpr : 1;
        Surface* k =
            in ? surface_new((int)lroundf((f32)in->w * dpr), (int)lroundf((f32)in->hgt * dpr))
               : NULL;
        if (k)
            far_paint_part(in, (Rect){c->x, c->y, (f32)in->w / z, (f32)in->hgt / z}, dpr * z, k);
        if (!page->dead && page->far == f)
            fill(f, &h.p[i], k, s, false);
        surface_free(k);
        n++;
    }
    engine_leave(page->b);
    arena_free(&mem);
    return n;
}

/**
 * Take in where frames lie in a new picture of a page.
 * @param f (Far*)
 * @param holes (Str) FarHoles, or empty
 * @return (bool) false: that is something else
 */
bool far_picture_new(Far* f, Str holes) {
    Pack p = {.in = holes, .mem = &f->holes_mem};
    arena_free(&f->holes_mem);
    f->holes = (FarHoles){0};
    if (holes.n)
        far_pack_holes(&p, &f->holes);
    if (p.bad)
        f->holes.n = 0;
    return !p.bad;
}

/**
 * Tell whether a page is to be seen in the pictures around it.
 * @param f (const Far*)
 * @return (bool)
 */
bool far_in_sight(const Far* f) {
    for (const Far *c = f, *up = far_up(f); up; c = up, up = far_up(up)) {
        bool seen = false;
        for (u32 i = 0; i < up->holes.n; i++)
            seen |= up->holes.p[i].serial == c->frame;
        if (!seen)
            return false;
    }
    return true;
}
