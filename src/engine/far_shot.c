#include "far.h"

enum { SHOT_MS = 10000, SIDE_MOST = 16384 };

typedef enum { DO_MEASURE, DO_FETCH, DO_PAINT } Do;

typedef struct Wanted {
    Rect part;
    f32 scale;
} Wanted;

/**
 * page_extent of a page that is far.
 * @param p (Page*)
 * @param out (Rect*)
 * @return (bool)
 */
bool far_extent(Page* p, Rect* out) {
    FmResult r = {0};
    Buf b      = {0};
    Rect at;
    bool ok = far_call(p, (FmCall){.what = FAR_SHOT, .a = DO_MEASURE}, &r, &b, SHOT_MS) && r.a &&
              b.n == sizeof at;
    if (ok) {
        memcpy(&at, b.p, sizeof at);
        ok = isfinite(at.x) && isfinite(at.y) && isfinite(at.w) && isfinite(at.h) && at.w > 0 &&
             at.h > 0;
    }
    if (ok)
        *out = at;
    buf_free(&b);
    return ok;
}

/**
 * page_fetch_images.
 * @param p (Page*)
 * @return (bool)
 */
bool far_fetch_images(Page* p) {
    FmResult r = {0};
    return far_call(p, (FmCall){.what = FAR_SHOT, .a = DO_FETCH}, &r, NULL, 0) && r.a;
}

/**
 * page_paint_part.
 * @param p (Page*)
 * @param part (Rect)
 * @param scale (f32)
 * @param target (Surface*) white where the renderer gives nothing
 * @return (void)
 */
void far_paint_part(Page* p, Rect part, f32 scale, Surface* target) {
    Buf b            = {0};
    const size_t row = (size_t)target->w * 4;
    const Wanted w   = {part, scale};
    const FmCall q   = {.what = FAR_SHOT,
                        .a    = DO_PAINT,
                        .b    = (u32)target->w,
                        .c    = (u32)target->h,
                        .text = {(const char*)&w, sizeof w}};
    FmResult r;
    const size_t all = row * (size_t)target->h;
    const bool ok    = far_call(p, q, &r, &b, SHOT_MS) && b.n >= all;
    for (int y = 0; y < target->h; y++) {
        u32* to = target->px + (size_t)y * (size_t)target->stride;
        if (ok)
            memcpy(to, b.p + (size_t)y * row, row);
        else
            memset(to, 0xff, row);
    }
    if (ok && p->far)
        far_frames_still(p->far, str_sub(buf_str(&b), all, b.n), target);
    buf_free(&b);
}

/**
 * Do a step of a picture for the browser.
 * @param p (Page*)
 * @param q (const FmCall*)
 * @param bytes (Str)
 * @param out (Buf*)
 * @return (u32)
 */
u32 far_shot_called(Page* p, const FmCall* q, Str bytes, Buf* out) {
    Wanted w;
    Rect at;
    if (q->a == DO_MEASURE && page_extent(p, &at)) {
        buf_put(out, &at, sizeof at);
        return true;
    }
    if (q->a == DO_FETCH)
        return page_fetch_images(p);
    if (q->a != DO_PAINT || bytes.n != sizeof w || !q->b || !q->c || q->b > SIDE_MOST ||
        (u64)q->b * q->c * 4 > FAR_PARTS_MAX)
        return false;
    memcpy(&w, bytes.p, sizeof w);
    Surface* s = surface_new((int)q->b, (int)q->c);
    if (!s)
        return false;
    away_begin(NULL);
    page_paint_part(p, w.part, w.scale, s);
    away_still(s, out);
    surface_free(s);
    return true;
}
