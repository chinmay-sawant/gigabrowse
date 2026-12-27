#include "kit.h"
#include "linux_app.h"

#define BORDER_W 5.f
#define BUTTON_EDGE_W 2.f
#define CORNER_W 14.f

/**
 * Return the edges of a window that a point is on, if a drag there resizes it.
 * @param p (const PWin*)
 * @param x (f32)
 * @param y (f32)
 * @return (int) BORDER_ bits
 */
int deco_edge(const PWin* p, f32 x, f32 y) {
    const Win* w = p->w;
    if (w->framed || w->zoomed || w->fullscreen || !g_screen)
        return 0;
    const f32 rim = caption_hit(p->w, x, y).kind ? BUTTON_EDGE_W : BORDER_W;
    if (x >= rim && y >= rim && x < w->w - rim && y < w->h - rim)
        return 0;
    return (y < CORNER_W           ? BORDER_TOP
            : y >= w->h - CORNER_W ? BORDER_BOTTOM
                                   : 0) *
               (y < rim || y >= w->h - rim || x < CORNER_W || x >= w->w - CORNER_W) |
           (x < CORNER_W           ? BORDER_LEFT
            : x >= w->w - CORNER_W ? BORDER_RIGHT
                                   : 0) *
               (x < rim || x >= w->w - rim || y < CORNER_W || y >= w->h - CORNER_W);
}

/**
 * Return the cursor for edges.
 * @param edges (int) BORDER_ bits, not 0
 * @return (int) a CUR_ value
 */
int deco_cursor(int edges) {
    bool side = edges & (BORDER_LEFT | BORDER_RIGHT), end = edges & (BORDER_TOP | BORDER_BOTTOM);
    if (side && end)
        return !(edges & BORDER_TOP) == !(edges & BORDER_LEFT) ? CUR_NWSE_RESIZE : CUR_NESW_RESIZE;
    return side ? CUR_EW_RESIZE : CUR_NS_RESIZE;
}

/**
 * Draw a hairline around a window without another border.
 * @param p (const PWin*)
 * @param c (Canvas*) window points
 * @return (void)
 */
void deco_paint(const PWin* p, Canvas* c) {
    const Win* w = p->w;
    Theme t      = chrome_theme(p->w);
    if (g_screen && !w->framed && !w->zoomed && !w->fullscreen)
        ui_border(c, (Rect){0, 0, w->w, w->h}, 0, 1 / w->dpr, t.card_edge);
}
