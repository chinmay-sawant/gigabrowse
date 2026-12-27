#include "shell.h"
#include <math.h>

#define FIT_STEPS 24

/**
 * Return the linear value of an sRGB component.
 * @param v (f32)
 * @return (f32)
 */
static f32 linear(f32 v) {
    return v <= .04045f ? MAX(v, 0) / 12.92f : powf((v + .055f) / 1.055f, 2.4f);
}

/**
 * Return the relative luminance of an opaque color.
 * @param c (Color)
 * @return (f32) 0 for black to 1 for white
 */
f32 color_lum(Color c) {
    return .2126f * linear(c.r) + .7152f * linear(c.g) + .0722f * linear(c.b);
}

/**
 * Return the contrast of two luminances.
 * @param a (f32)
 * @param b (f32)
 * @return (f32) 1 to 21
 */
static f32 ratio(f32 a, f32 b) { return (MAX(a, b) + .05f) / (MIN(a, b) + .05f); }

/**
 * Return what a color looks like on an opaque ground.
 * @param ground (Color)
 * @param c (Color)
 * @return (Color) opaque
 */
Color color_over(Color ground, Color c) {
    if (c.a >= 1)
        return c;
    return (Color){ground.r + (c.r - ground.r) * c.a, ground.g + (c.g - ground.g) * c.a,
                   ground.b + (c.b - ground.b) * c.a, 1};
}

/**
 * Return the contrast of a color with an opaque ground it is drawn on.
 * @param c (Color)
 * @param ground (Color)
 * @return (f32) 1 to 21
 */
f32 color_contrast(Color c, Color ground) {
    return ratio(color_lum(color_over(ground, c)), color_lum(ground));
}

/**
 * Move a color towards black or white until it has the contrast wanted on every ground.
 * @param c (Color) a transparent one is first laid on the first ground
 * @param grounds (const Color*) opaque
 * @param n (int) 1 to 8
 * @param want (f32)
 * @return (Color) opaque; the same color when it is good enough
 */
Color color_fit(Color c, const Color* grounds, int n, f32 want) {
    f32 lums[8], light = 1, dark = 0;
    for (int i = 0; i < n; i++) {
        lums[i] = color_lum(grounds[i]);
        light   = MIN(light, lums[i]);
        dark    = MAX(dark, lums[i]);
    }
    c         = color_over(grounds[0], c);
    Color end = ratio(0, light) > ratio(1, dark) ? (Color){0, 0, 0, 1} : (Color){1, 1, 1, 1};
    for (int k = 0; k <= FIT_STEPS; k++) {
        end.a     = (f32)k / FIT_STEPS;
        Color now = color_over(c, end);
        f32 lum = color_lum(now), worst = 21;
        for (int i = 0; i < n; i++)
            worst = MIN(worst, ratio(lum, lums[i]));
        if (worst >= want)
            return now;
    }
    end.a = 1;
    return end;
}

/**
 * Return the color of the address in the sidebar, which lets the ground through.
 * @param t (const Theme*)
 * @return (Color)
 */
Color pill_color(const Theme* t) { return col_a(t->field, t->dark ? .55f : .7f); }

/**
 * Return the color behind the letter that stands for the icon of a site.
 * @param t (const Theme*)
 * @return (Color)
 */
Color tile_color(const Theme* t) {
    return col_a(t->text, app.more_contrast ? .1f : t->dark ? .2f : .13f);
}

/**
 * Return the tint behind the chosen tab on the card of the switcher, or behind a folder that a
 * dragged tab is over.
 * @param t (const Theme*)
 * @param strong (bool) the former
 * @return (Color)
 */
Color chosen_color(const Theme* t, bool strong) {
    return col_a(t->accent, app.more_contrast ? .1f : strong && t->dark ? .34f : .16f);
}

/**
 * Return the color of text on that tint.
 * @param t (const Theme*)
 * @param strong (bool) on a card, not on the sidebar
 * @return (Color)
 */
Color chosen_text(const Theme* t, bool strong) {
    Color c = chosen_color(t, strong), low = t->tall > 0 ? t->low : t->bg;
    Color on[] = {color_over(strong ? t->card : t->bg, c), color_over(strong ? t->card : low, c)};
    return color_fit(t->text, on, 2, app.more_contrast ? 7 : 4.6f);
}

/**
 * Return the color of text on the red of a button that deletes, which the pointer may tint.
 * @param t (const Theme*) of a card
 * @return (Color)
 */
Color on_bad(const Theme* t) {
    Color on[] = {t->bad, color_over(t->bad, t->hover), color_over(t->bad, t->press)};
    return color_fit(t->card, on, 3, app.more_contrast ? 7 : 4.6f);
}

/**
 * Return the color of the choice that holds in a row of them, which stands out of their ground.
 * @param t (const Theme*) of a card
 * @return (Color)
 */
Color raised_color(const Theme* t) {
    return t->dark && !app.more_contrast ? col_hex(0x5c5d63) : t->card;
}

/**
 * Return the color of a switch that is off.
 * @param t (const Theme*) of a card
 * @return (Color)
 */
Color switch_off_color(const Theme* t) {
    return color_fit(col_a(t->text, .4f), &t->card, 1, app.more_contrast ? 4.6f : 3.1f);
}

/**
 * Return the color of the knob of a switch: white where that can be seen, else that of the card,
 * which all tracks are fitted to.
 * @param t (const Theme*) of a card
 * @param on (bool)
 * @return (Color)
 */
Color switch_knob_color(const Theme* t, bool on) {
    Color white = {1, 1, 1, 1};
    f32 seen    = color_contrast(white, on ? t->accent : switch_off_color(t));
    return seen >= (app.more_contrast ? 4.5f : 3) ? white : t->card;
}

/**
 * Fit all colors of text and icons to the grounds that they are drawn on.
 * @param t (Theme*) its tab, field and hover colors are used too, when bar is set
 * @param ground (Color) opaque
 * @param bar (bool) the bar or the sidebar, not a floating card
 * @return (void)
 */
void theme_fit(Theme* t, Color ground, bool bar) {
    Color pill = color_over(ground, pill_color(t));
    Color on[] = {ground, color_over(ground, t->hover),
                  pill,   color_over(pill, col_a(t->hover, t->dark ? .6f : .4f)),
                  t->tab, t->field};
    int all    = bar ? 6 : 2;
    bool more  = app.more_contrast;
    f32 text = more ? 7 : 4.6f, icon = more ? 4.5f : 3.1f;
    Color down   = color_over(ground, t->press);
    t->text      = color_fit(color_fit(t->text, on, all, text), &down, 1, text);
    t->rest      = color_fit(col_a(t->text, more ? 1 : .82f), on, all, text);
    t->dim       = color_fit(color_fit(t->dim, on, bar ? 4 : 2, text), on, all, icon);
    t->faint     = color_fit(t->faint, on, bar ? 4 : 2, text);
    t->bad       = color_fit(t->bad, bar ? on + 2 : on, 2, text);
    t->link      = color_fit(t->accent, on, 2, text);
    t->ok        = color_fit(t->ok, bar ? on + 2 : on, 2, icon);
    t->mark      = color_fit(t->mark, bar ? on + 2 : on, 2, icon);
    t->on_accent = color_lum(t->accent) > .3f ? col_hex(0x1c1c1f) : (Color){1, 1, 1, 1};
    t->fill      = color_fit(t->accent, &t->on_accent, 1, more ? 7 : 5);
    t->on_dim    = color_fit(col_a(t->on_accent, .8f), &t->fill, 1, text);
    t->accent    = color_fit(t->accent, on, all, icon);
    while (t->select.a > .1f && color_contrast(t->text, color_over(ground, t->select)) < text)
        t->select.a -= .05f;
}

/**
 * Make the edges of controls visible, for the system setting Increase Contrast.
 * @param t (Theme*)
 * @return (void)
 */
void theme_edges(Theme* t) {
    Color ink   = t->dark ? (Color){1, 1, 1, 1} : (Color){0, 0, 0, 1};
    t->tab_edge = t->card_edge = t->field_edge = col_a(ink, .6f);
    t->line                                    = col_a(ink, .6f);
    t->hover                                   = col_a(ink, t->dark ? .13f : .1f);
}
