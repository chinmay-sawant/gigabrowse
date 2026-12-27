#include "shell.h"
#include "unicode.h"
#include <string.h>

static const struct {
    const char* name;
    Icon icon;
} drawn[SPACE_DRAWN] = {{":home", IC_HOME},     {":work", IC_WORK}, {":study", IC_STUDY},
                        {":book", IC_BOOK},     {":cart", IC_CART}, {":music", IC_MUSIC},
                        {":travel", IC_TRAVEL}, {":code", IC_CODE}, {":heart", IC_HEART},
                        {":art", IC_ART},       {":game", IC_GAME}, {":leaf", IC_LEAF}};

/**
 * Return the name of one of the drawn icons.
 * @param i (int) below SPACE_DRAWN
 * @return (const char*)
 */
const char* look_name(int i) { return drawn[i].name; }

/**
 * Return the drawn icon that a name stands for.
 * @param name (const char*)
 * @return (Icon) IC__N for an emoji, and for nothing
 */
Icon look_drawn(const char* name) {
    for (size_t i = 0; i < ARRAY_LEN(drawn); i++)
        if (!strcmp(name, drawn[i].name))
            return drawn[i].icon;
    return IC__N;
}

/**
 * Take what the user gave as an icon: the name of a drawn one, or the first character of a text as
 * the user sees characters, which may be several to Unicode.
 * @param in (Str)
 * @param out (char*) SPACE_ICON bytes; empty when there is nothing to show
 * @return (void)
 */
void look_clean(Str in, char* out) {
    in     = str_trim(in);
    out[0] = 0;
    char name[SPACE_ICON];
    if (in.n && in.p[0] == ':' && in.n < sizeof name) {
        memcpy(name, in.p, in.n);
        name[in.n] = 0;
        if (look_drawn(name) != IC__N)
            memcpy(out, name, in.n + 1);
        return;
    }
    size_t n = in.n ? uc_next_grapheme(in, 0) : 0;
    if (!n || n >= SPACE_ICON || (u8)in.p[0] < 0x20 || in.p[0] == 0x7f)
        return;
    memcpy(out, in.p, n);
    out[n] = 0;
}

/**
 * Return the icon of a space.
 * @param i (int)
 * @return (const char*) as in Space.icon
 */
const char* space_icon(int i) {
    return i >= 0 && i < (int)app.prof.set.spaces.n ? app.prof.set.spaces.p[i].icon : "";
}

/**
 * Draw the icon of a space.
 * @param c (Canvas*)
 * @param i (int)
 * @param cx (f32) its middle
 * @param cy (f32)
 * @param size (f32)
 * @param ink (Color) of a drawn one
 * @return (bool) false: it has none
 */
bool space_mark(Canvas* c, int i, f32 cx, f32 cy, f32 size, Color ink) {
    const char* icon = space_icon(i);
    if (!*icon)
        return false;
    Icon ic = look_drawn(icon);
    if (ic != IC__N)
        ui_icon(c, ic, cx, cy, size, ink);
    else
        ui_text(c, (Rect){cx - size, cy - size, 2 * size, 2 * size}, str_c(icon),
                (TextStyle){size * .86f, 500, false}, ink, TX_CENTER | TX_CLIP);
    return true;
}

/**
 * Lay the colors of a space over the ground of a window.
 * @param t (Theme*) of the window
 * @param i (int)
 * @param tall (f32) height of the window, over which two colors blend
 * @return (void)
 */
void space_tone(Theme* t, int i, f32 tall) {
    t->low  = t->bg;
    t->tall = tall;
    if (space_count() < 2 || i < 0 || i >= (int)app.prof.set.spaces.n)
        return;
    const Space* s = &app.prof.set.spaces.p[i];
    f32 a          = t->dark ? .12f : .13f;
    Color plain    = t->bg;
    if (s->color) {
        Color c = col_a(space_color(s->color), a);
        t->bg   = color_over(plain, c);
        t->low  = t->bg;
        if (t->dark)
            t->tab = color_over(t->tab, c);
    }
    if (s->color2)
        t->low = color_over(plain, col_a(space_color(s->color2), a * 1.25f));
}

/**
 * Return the ground of a window at a height.
 * @param t (const Theme*)
 * @param y (f32) from the top
 * @return (Color)
 */
Color theme_ground(const Theme* t, f32 y) {
    if (!(t->tall > 0))
        return t->bg;
    Color c = t->low;
    c.a     = CLAMP(y / t->tall, 0, 1);
    return c.a > 0 ? color_over(t->bg, c) : t->bg;
}

/**
 * Tell whether the ground of a window goes from one color to another.
 * @param t (const Theme*)
 * @return (bool)
 */
bool theme_blends(const Theme* t) {
    return t->tall > 0 && (t->low.r != t->bg.r || t->low.g != t->bg.g || t->low.b != t->bg.b);
}

/**
 * Fill a part of the window with its ground.
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param r (Rect) window points
 * @return (void)
 */
void theme_fill(Canvas* c, const Theme* t, Rect r) {
    Paint plain = paint_color(t->bg);
    if (!theme_blends(t)) {
        canvas_fill_rect(c, r, &plain);
        return;
    }
    GradStop stops[] = {{0, t->bg}, {1, t->low}};
    Paint p          = {.kind   = PAINT_LINEAR,
                        .p0     = {0, 0},
                        .p1     = {0, t->tall},
                        .stops  = stops,
                        .nstops = 2,
                        .xf     = MAT_ID};
    canvas_fill_rect(c, r, &p);
}
