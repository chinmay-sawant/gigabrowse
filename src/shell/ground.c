#include "kit.h"

#define KNOWN (1u << 24)
#define DARK (1u << 25)
#define THERE (1u << 26)
#define POINTS 32
#define EDGE 6

static u32 seen;

/**
 * Take the color that most points along the left and the right side of a page have.
 * @param t (Tab*) unused
 * @param s (const Surface*) the page
 * @return (void)
 */
static void look(Tab* t, const Surface* s) {
    u32 all[2 * POINTS];
    int best = 0;
    UNUSED(t);
    if (s->w < 4 * EDGE || s->h < POINTS)
        return;
    for (int i = 0; i < 2 * POINTS; i++) {
        const int y = (2 * (i / 2) + 1) * s->h / (2 * POINTS), x = i % 2 ? s->w - EDGE : EDGE;
        all[i] = s->px[y * s->stride + x] & 0xffffff;
    }
    for (int i = 0; i < 2 * POINTS; i++) {
        int n = 0;
        for (int k = 0; k < 2 * POINTS; k++)
            n += all[k] == all[i];
        if (n > best) {
            best = n;
            seen = all[i] | KNOWN;
        }
    }
}

/**
 * Return the color of a tab for the session file.
 * @param t (const Tab*)
 * @return (u32) 0 when it is not on show
 */
u32 ground_of(const Tab* t) {
    seen = t->ground & THERE ? 0 : t->ground;
    if (!seen && t->page && t->win && !t->loading && win_layer(t) != L__N)
        plat_last_frame((Tab*)t, look);
    return seen && seen != t->ground && t->win->dark ? seen | DARK : seen;
}

/**
 * Note that the page a tab waits for has come.
 * @param t (Tab*)
 * @return (void)
 */
void ground_over(Tab* t) {
    if (t->ground)
        win_dirty(t->win, DIRTY_PAGES);
    t->ground = t->ground && !(t->ground & THERE) ? t->ground | THERE : 0;
}

/**
 * Tell whether a tab still waits for the page it had in the last run.
 * @param t (const Tab*)
 * @param color (Color*) what it shows meanwhile; may be NULL
 * @return (bool)
 */
bool ground_waits(const Tab* t, Color* color) {
    if (!t->ground || !t->page || !t->win || !(t->ground & DARK) == t->win->dark ||
        (t->ground & THERE && page_has_picture(t->page)))
        return false;
    if (color)
        *color = col_hex(t->ground & 0xffffff);
    return true;
}
