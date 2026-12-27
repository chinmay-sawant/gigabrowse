#include "linux_wayland.h"
#include <math.h>

#define REACH 28
#define DROP 5
#define SIGMA 10.f
#define LIT .42f
#define UNLIT .24f

/**
 * Return how much of a blurred bar from 0 to n covers a place.
 * @param at (f32)
 * @param n (f32)
 * @return (f32) 0 to 1
 */
static f32 cover(f32 at, f32 n) {
    const f32 k = 1 / (SIGMA * (f32)M_SQRT2);
    return .5f * (erff(at * k) - erff((at - n) * k));
}

/**
 * Return the place of a strip beside a window: above, below, left or right.
 * @param i (int)
 * @param w (int) of the window
 * @param h (int)
 * @return (Rect) in points of the window
 */
static Rect strip(int i, int w, int h) {
    const Rect all[] = {{-REACH, -REACH, (f32)w + 2 * REACH, REACH},
                        {-REACH, (f32)h, (f32)w + 2 * REACH, REACH},
                        {-REACH, 0, REACH, (f32)h},
                        {(f32)w, 0, REACH, (f32)h}};
    return all[i];
}

/**
 * Draw a strip.
 * @param px (u32*) black, with alpha
 * @param r (Rect) its place
 * @param w (int) of the window
 * @param h (int)
 * @param dark (f32) how dark it is right at the window
 * @return (void)
 */
static void draw(u32* px, Rect r, int w, int h, f32 dark) {
    const int n = (int)r.w, rows = (int)r.h;
    f32* row = xmalloc((size_t)n * sizeof *row);
    for (int x = 0; x < n; x++)
        row[x] = cover(r.x + (f32)x + .5f, (f32)w) * dark * 255;
    for (int y = 0; y < rows; y++) {
        const f32 k = cover(r.y - DROP + (f32)y + .5f, (f32)h);
        for (int x = 0; x < n; x++)
            *px++ = (u32)(row[x] * k + .5f) << 24;
    }
    free(row);
}

/**
 * Make the surfaces of the strips; the pointer goes through them.
 * @param q (WlWin*)
 * @return (void)
 */
static void make(WlWin* q) {
    const u32 nothing = wire_make(WL_OTHER, NULL);
    wire_send(g_wl.compositor, 1, "n", nothing);
    for (size_t i = 0; i < ARRAY_LEN(q->shade); i++) {
        q->shade[i].surface = wire_make(WL_OTHER, NULL);
        q->shade[i].sub     = wire_make(WL_OTHER, NULL);
        wire_send(g_wl.compositor, 0, "n", q->shade[i].surface);
        wire_send(g_wl.subcompositor, 1, "noo", q->shade[i].sub, q->shade[i].surface, q->surface);
        wire_send(q->shade[i].sub, 3, "o", q->surface);
        wire_send(q->shade[i].surface, 5, "o", nothing);
    }
    wire_send(nothing, 0, "");
    wire_forget(nothing);
}

/**
 * Bring the shadow of a window up to date, before the window's next picture is committed.
 * @param p (PWin*)
 * @return (void)
 */
void shadow_fit(PWin* p) {
    WlWin* q      = p->on;
    const bool on = !p->w->framed && !q->maximized && !q->full && !q->tiled;
    const int w = on ? (int)lroundf(p->w->w) : 0, h = on ? (int)lroundf(p->w->h) : 0;
    if (!g_wl.subcompositor ||
        (q->shade_w == w && q->shade_h == h && (!on || q->shade_lit == q->active)))
        return;
    if (!q->shade[0].surface)
        make(q);
    q->shade_w   = w;
    q->shade_h   = h;
    q->shade_lit = q->active;
    for (size_t i = 0; i < ARRAY_LEN(q->shade); i++) {
        const Rect r = strip((int)i, w, h);
        Shared next  = {0};
        if (on && !wl_get_shared((int)r.w, (int)r.h, WL_FORMAT_ARGB, WL_CURSOR_BUFFER, NULL, &next))
            continue;
        if (on) {
            draw(next.p, r, w, h, q->active ? LIT : UNLIT);
            wire_send(q->shade[i].sub, 1, "ii", (i32)r.x, (i32)r.y);
        }
        wire_send(q->shade[i].surface, 1, "oii", next.buffer, 0, 0);
        wire_send(q->shade[i].surface, 9, "iiii", 0, 0, (i32)r.w, (i32)r.h);
        wire_send(q->shade[i].surface, 6, "");
        wl_give_back(&q->shade[i].old);
        q->shade[i].old = q->shade[i].mem;
        q->shade[i].mem = next;
    }
}

/**
 * Take the shadow of a window that closes away.
 * @param q (WlWin*)
 * @return (void)
 */
void shadow_drop(WlWin* q) {
    for (size_t i = 0; i < ARRAY_LEN(q->shade); i++) {
        if (q->shade[i].surface) {
            wire_send(q->shade[i].sub, 0, "");
            wire_send(q->shade[i].surface, 0, "");
            wire_forget(q->shade[i].sub);
            wire_forget(q->shade[i].surface);
        }
        wl_give_back(&q->shade[i].old);
        wl_give_back(&q->shade[i].mem);
    }
}
