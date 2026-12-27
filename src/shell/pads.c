#include "window_priv.h"

static struct {
    u32 there;
    PadState state[PADS];
} g_script;

/**
 * Page host: the state of the controllers now.
 * @param ud (void*) the tab
 * @param out (PadState*) PADS of them
 * @return (u32) a bit for each that is there
 */
u32 pads_host(void* ud, PadState* out) {
    const Tab* t = ud;
    if (!t->win || win_tab(t->win) != t || !t->win->key)
        return 0;
    if (!drive_asks())
        return plat_pads(out);
    memcpy(out, g_script.state, sizeof g_script.state);
    return g_script.there;
}

/**
 * A controller has come or gone: the pages that wait for one look.
 * @return (void)
 */
void pads_changed(void) {
    for (size_t i = 0; i < app.wins.n; i++) {
        Tab* t = win_tab(app.wins.p[i]);
        if (t && t->page)
            page_pads_look(t->page);
    }
}

/**
 * Put a controller there for a hidden run.
 * @param i (int) which; its buttons are up when pressed is 0
 * @param there (bool)
 * @param pressed (u32) bits
 * @param x (f32) of the left stick
 * @param y (f32)
 * @return (void)
 */
void pads_script(int i, bool there, u32 pressed, f32 x, f32 y) {
    i          = CLAMP(i, 0, PADS - 1);
    PadState s = {.pressed = pressed, .axis = {x, y}};
    for (int k = 0; k < PAD_BUTTONS; k++)
        s.button[k] = (f32)(pressed >> k & 1);
    g_script.state[i] = s;
    g_script.there    = (g_script.there & ~(1u << i)) | (u32)there << i;
    pads_changed();
}
