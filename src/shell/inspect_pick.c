#include "inspect.h"
#include "kit.h"
#include <stdio.h>
#include <stdlib.h>

#define FIELD_W 200.f
#define FIELD_H 110.f
#define STRIP 12.f
#define EDGE 10.f

static struct {
    const Inspect* of;
    Rect at;
    Rect card, field, hue, clear;
    f32 h, s, v, a;
    u8 part;
    bool moved;
    void (*chosen)(Inspect* v, Str color, bool again);
} pick;

/**
 * Make a color of hue, fullness and brightness.
 * @param h (f32) 0 to 6
 * @param s (f32)
 * @param v (f32)
 * @return (Color)
 */
static Color of_hsv(f32 h, f32 s, f32 v) {
    f32 part[3];
    const f32 from[] = {5, 3, 1};
    for (int i = 0; i < 3; i++) {
        const f32 k = fmodf(from[i] + h, 6);
        part[i]     = v - v * s * CLAMP(MIN(k, 4 - k), 0, 1);
    }
    return (Color){part[0], part[1], part[2], 1};
}

/**
 * Open the chooser.
 * @param v (Inspect*)
 * @param at (Rect) what it is about, in the window
 * @param color (Str) in CSS
 * @param chosen (void (*)(Inspect* v, Str color, bool again)) hears of each change; again: it is
 * one with the change before
 * @return (void)
 */
void ipick_open(Inspect* v, Rect at, Str color, void (*chosen)(Inspect* v, Str color, bool again)) {
    Color c = {0, 0, 0, 1};
    if (!css_parse_color(color, c, &c))
        return;
    const f32 most = MAX(c.r, MAX(c.g, c.b)), least = MIN(c.r, MIN(c.g, c.b)), d = most - least;
    pick.h      = d <= 0        ? 0
                  : most == c.r ? fmodf((c.g - c.b) / d + 6, 6)
                  : most == c.g ? (c.b - c.r) / d + 2
                                : (c.r - c.g) / d + 4;
    pick.s      = most > 0 ? d / most : 0;
    pick.v      = most;
    pick.a      = c.a;
    pick.of     = v;
    pick.at     = at;
    pick.moved  = false;
    pick.chosen = chosen;
    ipick_layout(v);
}

/**
 * Close the chooser.
 * @param v (Inspect*) whose it is
 * @return (void)
 */
void ipick_close(Inspect* v) {
    if (pick.of != v)
        return;
    pick.of          = NULL;
    v->ctl[IN_COLOR] = (Rect){0};
}

/**
 * Place the chooser next to what it is about, within the tools or above them.
 * @param v (Inspect*)
 * @return (void)
 */
void ipick_layout(Inspect* v) {
    const f32 wide = FIELD_W + 2 * EDGE, high = FIELD_H + 2 * STRIP + 52 + 2 * EDGE;
    if (pick.of != v)
        return;
    const f32 low = v->box.y + v->box.h - high - 4;
    const Rect r  = {
        CLAMP(pick.at.x, v->box.x + 4, MAX(v->box.x + 4, v->box.x + v->box.w - wide - 4)),
        MAX(v->box.y + 4, MIN(pick.at.y + pick.at.h + 4, low)), wide, high};
    pick.card        = r;
    pick.field       = (Rect){r.x + EDGE, r.y + EDGE, FIELD_W, FIELD_H};
    pick.hue         = (Rect){r.x + EDGE, r.y + EDGE + FIELD_H + 10, FIELD_W, STRIP};
    pick.clear       = (Rect){pick.hue.x, pick.hue.y + STRIP + 8, FIELD_W, STRIP};
    v->ctl[IN_COLOR] = r;
}

/**
 * Write the color as CSS.
 * @param out (char*)
 * @param n (size_t)
 * @return (void)
 */
static void put_css(char* out, size_t n) {
    const Color c = of_hsv(pick.h, pick.s, pick.v);
    const int r = (int)lroundf(c.r * 255), g = (int)lroundf(c.g * 255), b = (int)lroundf(c.b * 255);
    if (pick.a >= .995f)
        snprintf(out, n, "#%02x%02x%02x", r, g, b);
    else
        snprintf(out, n, "rgb(%d %d %d / %.2f)", r, g, b, (f64)pick.a);
}

/**
 * Tell of a change.
 * @param v (Inspect*)
 * @return (void)
 */
static void tell(Inspect* v) {
    char css[48];
    put_css(css, sizeof css);
    const bool again = pick.moved;
    pick.moved       = true;
    pick.chosen(v, str_c(css), again);
}

/**
 * Follow the pointer.
 * @param v (Inspect*)
 * @param x (f32)
 * @param y (f32)
 * @param first (bool) it was just pressed
 * @return (void)
 */
void ipick_drag(Inspect* v, f32 x, f32 y, bool first) {
    if (pick.of != v)
        return;
    if (first)
        pick.part = y < pick.hue.y - 5 ? 0 : y < pick.clear.y - 4 ? 1 : 2;
    const f32 at = CLAMP((x - pick.field.x) / FIELD_W, 0, 1);
    if (pick.part == 1)
        pick.h = at * 5.999f;
    else if (pick.part == 2)
        pick.a = roundf(at * 100) / 100;
    else {
        pick.s = at;
        pick.v = 1 - CLAMP((y - pick.field.y) / FIELD_H, 0, 1);
    }
    tell(v);
}

/**
 * Go on with the keys: the arrows change the part that Tab has chosen.
 * @param v (Inspect*)
 * @param cmd (Str)
 * @return (bool) false: the chooser is not open, or the key is not for it
 */
bool ipick_key(Inspect* v, Str cmd) {
    if (pick.of != v)
        return false;
    if (str_eq(cmd, S("cancelOperation")) || str_eq(cmd, S("insertNewline"))) {
        ipick_close(v);
        return true;
    }
    if (str_starts(cmd, S("insertTab"))) {
        pick.part = (u8)((pick.part + 1) % 3);
        return true;
    }
    const f32 dx = str_eq(cmd, S("moveLeft"))    ? -.02f
                   : str_eq(cmd, S("moveRight")) ? .02f
                                                 : 0,
              dy = str_eq(cmd, S("moveUp"))     ? .02f
                   : str_eq(cmd, S("moveDown")) ? -.02f
                                                : 0;
    if (dx == 0 && dy == 0)
        return false;
    if (pick.part == 1)
        pick.h = CLAMP(pick.h + (dx + dy) * 6, 0, 5.999f);
    else if (pick.part == 2)
        pick.a = CLAMP(pick.a + dx + dy, 0, 1);
    else {
        pick.s = CLAMP(pick.s + dx, 0, 1);
        pick.v = CLAMP(pick.v + dy, 0, 1);
    }
    tell(v);
    return true;
}

/**
 * Draw a mark at a place of a strip.
 * @param c (Canvas*)
 * @param r (Rect) the strip
 * @param at (f32) 0 to 1
 * @param on (bool) the keys change it
 * @param t (const Theme*)
 * @return (void)
 */
static void paint_knob(Canvas* c, Rect r, f32 at, bool on, const Theme* t) {
    const Rect k = {r.x + at * r.w - 4, r.y - 2, 8, r.h + 4};
    ui_rrect(c, k, 3, col_hex(0xffffff));
    ui_border(c, k, 3, on ? 2 : 1, on ? t->accent : col_a(col_hex(0x000000), .6f));
}

/**
 * Draw the chooser.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param v (const Inspect*)
 * @return (void)
 */
void ipick_paint(Win* w, Canvas* c, const Theme* t, const Inspect* v) {
    enum { STEPS_X = 40, STEPS_Y = 22 };

    if (pick.of != v)
        return;
    paint_card(c, t, pick.card, 8, 1 / w->dpr);
    for (int i = 0; i < STEPS_X; i++) {
        const f32 x = pick.field.x + (f32)i * FIELD_W / STEPS_X, step = FIELD_W / STEPS_X;
        for (int k = 0; k < STEPS_Y; k++) {
            const Paint p =
                paint_color(of_hsv(pick.h, ((f32)i + .5f) / STEPS_X, 1 - ((f32)k + .5f) / STEPS_Y));
            canvas_fill_rect(
                c, (Rect){x, pick.field.y + (f32)k * FIELD_H / STEPS_Y, step, FIELD_H / STEPS_Y},
                &p);
        }
        const Paint hue   = paint_color(of_hsv((f32)i * 6 / STEPS_X, 1, 1));
        Color some        = of_hsv(pick.h, pick.s, pick.v);
        some              = color_over(t->card, col_a(some, ((f32)i + .5f) / STEPS_X));
        const Paint clear = paint_color(some);
        canvas_fill_rect(c, (Rect){x, pick.hue.y, step, STRIP}, &hue);
        canvas_fill_rect(c, (Rect){x, pick.clear.y, step, STRIP}, &clear);
    }
    const Rect dot = {pick.field.x + pick.s * FIELD_W - 5,
                      pick.field.y + (1 - pick.v) * FIELD_H - 5, 10, 10};
    ui_border(c, dot, 5, 2, col_hex(0xffffff));
    ui_border(c, grow(dot, 1), 6, 1, pick.part ? col_a(col_hex(0x000000), .6f) : t->accent);
    paint_knob(c, pick.hue, pick.h / 6, pick.part == 1, t);
    paint_knob(c, pick.clear, pick.a, pick.part == 2, t);
    char css[48];
    put_css(css, sizeof css);
    const Rect now = {pick.clear.x, pick.clear.y + STRIP + 9, 18, 18};
    ui_rrect(c, now, 4, color_over(t->card, col_a(of_hsv(pick.h, pick.s, pick.v), pick.a)));
    ui_border(c, now, 4, 1 / w->dpr, t->faint);
    ui_text(c, (Rect){now.x + 26, now.y, FIELD_W - 26, now.h}, str_c(css), T_CODE, t->text,
            TX_FADE);
}
