#include "picker.h"

#define PER_ROW 9
#define BAR_H 14.f

static const u32 ours[PICK_SWATCHES] = {
    0x000000, 0x3a3a3c, 0x636366, 0x8e8e93, 0xaeaeb2, 0xc7c7cc, 0xe5e5ea, 0xf2f2f7, 0xffffff,
    0xb42318, 0xc2410c, 0xb7791f, 0x3f7d20, 0x0f766e, 0x0369a1, 0x3730a3, 0x7e22ce, 0xbe185d,
    0xff6961, 0xff9f43, 0xffd60a, 0x7ed957, 0x40e0d0, 0x64d2ff, 0x7d7aff, 0xbf5af2, 0xff7eb6};

/**
 * Return the color of a hue, saturation and brightness.
 * @param h (f32) 0 to 1
 * @param s (f32)
 * @param v (f32)
 * @return (Color)
 */
Color color_of_hsv(f32 h, f32 s, f32 v) {
    const f32 at = (h - floorf(h)) * 6, f = at - floorf(at);
    const f32 p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    const Color six[] = {{v, t, p, 1}, {q, v, p, 1}, {p, v, t, 1},
                         {p, q, v, 1}, {t, p, v, 1}, {v, p, q, 1}};
    return six[(int)at % 6];
}

/**
 * Return the color that is chosen now.
 * @param k (const Picker*)
 * @return (Color)
 */
Color color_now(const Picker* k) { return color_of_hsv(k->hue, k->sat, k->val); }

/**
 * Take a color; greys keep the hue that was there.
 * @param k (Picker*)
 * @param c (Color)
 * @return (void)
 */
static void set_color(Picker* k, Color c) {
    const f32 r = CLAMP(c.r, 0, 1), g = CLAMP(c.g, 0, 1), b = CLAMP(c.b, 0, 1);
    const f32 most = MAX(r, MAX(g, b)), d = most - MIN(r, MIN(g, b));
    k->val = most;
    k->sat = most > 0 ? d / most : 0;
    if (d <= 0)
        return;
    const f32 h = most == r ? (g - b) / d : most == g ? 2 + (b - r) / d : 4 + (r - g) / d;
    k->hue      = (h < 0 ? h + 6 : h) / 6;
}

/**
 * Write the color as the field has it.
 * @param k (Picker*)
 * @return (PickResult)
 */
static PickResult compose(Picker* k) {
    const Color c = color_now(k);
    k->out.n      = 0;
    k->nhex       = 0;
    k->moved      = true;
    buf_printf(&k->out, "#%02x%02x%02x", (int)lroundf(c.r * 255), (int)lroundf(c.g * 255),
               (int)lroundf(c.b * 255));
    return PICK_LIVE;
}

/**
 * Return a color of 0xrrggbb.
 * @param rgb (u32)
 * @return (Color)
 */
static Color of_number(u32 rgb) {
    return (Color){(f32)(rgb >> 16 & 255) / 255, (f32)(rgb >> 8 & 255) / 255,
                   (f32)(rgb & 255) / 255, 1};
}

/**
 * Start with the color of a field and the swatches of its datalist.
 * @param k (Picker*)
 * @param e (Element*)
 * @return (void)
 */
void color_open(Picker* k, Element* e) {
    Color c     = {0, 0, 0, 1};
    k->part     = PART_SQUARE;
    k->swatch   = -1;
    k->optional = false;
    css_parse_color(control_value(e), c, &c);
    set_color(k, c);
    const Color was = c;
    Element* d      = input_datalist(e);
    for (Node* n = d ? &d->n : NULL; n && k->nswatch < PICK_SWATCHES; n = node_next(n, &d->n))
        if (el_is(n, T_option) && !option_disabled((Element*)n) &&
            css_parse_color(control_value((Element*)n), c, &c))
            k->swatches[k->nswatch++] = c;
    for (int i = 0; i < PICK_SWATCHES && !d; i++)
        k->swatches[k->nswatch++] = of_number(ours[i]);
    for (int i = 0; i < k->nswatch && k->swatch < 0; i++)
        if (!memcmp(&k->swatches[i], &was, sizeof was))
            k->swatch = i;
}

/**
 * Return how high the picker is.
 * @param k (const Picker*)
 * @return (f32)
 */
f32 color_height(const Picker* k) {
    const int rows = (k->nswatch + PER_ROW - 1) / PER_ROW;
    return PICK_PAD + PICK_SQUARE_H + 48 + (rows ? (f32)rows * 26 + 6 : 0);
}

/**
 * Return where a part is, from the corner of the picker. HIT_TITLE stands for the number, HIT_NOW
 * for the color as it is.
 * @param k (const Picker*)
 * @param what (HitWhat)
 * @param i (int) of a swatch
 * @return (Rect)
 */
Rect color_place(const Picker* k, HitWhat what, int i) {
    const f32 w = PICK_COLOR_W - 2 * PICK_PAD, y = PICK_PAD + PICK_SQUARE_H + 10;
    switch (what) {
    case HIT_SQUARE:
        return (Rect){PICK_PAD, PICK_PAD, w, PICK_SQUARE_H};
    case HIT_NOW:
        return (Rect){PICK_PAD, y, 28, 28};
    case HIT_HUE:
        return (Rect){PICK_PAD + 38, y + 7, w - 38 - 78, BAR_H};
    case HIT_TITLE:
        return (Rect){PICK_PAD + w - 68, y, 68, 28};
    case HIT_SWATCH: {
        const f32 step = (w - PICK_SWATCH) / (PER_ROW - 1);
        return (Rect){PICK_PAD + (f32)(i % PER_ROW) * step, y + 40 + (f32)(i / PER_ROW) * 26,
                      PICK_SWATCH, PICK_SWATCH};
    }
    default:
        return (Rect){0};
    }
}

/**
 * Follow the pointer in the part where the button went down.
 * @param k (Picker*)
 * @param x (f32)
 * @param y (f32)
 * @return (PickResult)
 */
static PickResult drag(Picker* k, f32 x, f32 y) {
    if (!k->held.what)
        return PICK_NOTHING;
    const Rect r = color_place(k, k->held.what, (int)k->held.v);
    if (k->held.what == HIT_SQUARE) {
        k->part = PART_SQUARE;
        k->sat  = CLAMP((x - r.x) / r.w, 0, 1);
        k->val  = 1 - CLAMP((y - r.y) / r.h, 0, 1);
    } else if (k->held.what == HIT_HUE) {
        k->part = PART_HUE;
        k->hue  = CLAMP((x - r.x) / r.w, 0, .999f);
    } else {
        k->part   = PART_SWATCHES;
        k->swatch = (int)k->held.v;
        set_color(k, k->swatches[k->swatch]);
    }
    return compose(k);
}

/**
 * Handle the mouse.
 * @param k (Picker*)
 * @param x (f32) from the corner of the picker
 * @param y (f32)
 * @param phase (int) 0 move, 1 down, 2 up
 * @return (PickResult)
 */
PickResult color_mouse(Picker* k, f32 x, f32 y, int phase) {
    if (phase == 2) {
        k->held = (PickHit){0};
        return PICK_DRAW;
    }
    if (phase == 0)
        return k->held.what == HIT_SQUARE || k->held.what == HIT_HUE ? drag(k, x, y) : PICK_NOTHING;
    static const u8 parts[] = {HIT_SQUARE, HIT_HUE, HIT_SWATCH};
    for (size_t p = 0; p < ARRAY_LEN(parts); p++)
        for (int i = 0; i < (parts[p] == HIT_SWATCH ? k->nswatch : 1); i++) {
            Rect r        = color_place(k, parts[p], i);
            const f32 out = p ? 3 : 0;
            r             = (Rect){r.x - out, r.y - out, r.w + 2 * out, r.h + 2 * out};
            if (x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h) {
                k->held = (PickHit){parts[p], 0, i};
                return drag(k, x, y);
            }
        }
    return PICK_NOTHING;
}

/**
 * Handle the arrows.
 * @param k (Picker*)
 * @param dx (int)
 * @param dy (int) 1 is down
 * @return (PickResult)
 */
static PickResult arrow(Picker* k, int dx, int dy) {
    if (k->part == PART_HUE)
        k->hue = CLAMP(k->hue + (f32)(dx - dy) / 90, 0, .999f);
    else if (k->part == PART_SQUARE) {
        k->sat = CLAMP(k->sat + (f32)dx / 50, 0, 1);
        k->val = CLAMP(k->val - (f32)dy / 50, 0, 1);
    } else {
        const int to = MAX(k->swatch, 0) + (k->swatch < 0 ? 0 : dx + dy * PER_ROW);
        if (to < 0 || to >= k->nswatch)
            return PICK_DRAW;
        k->swatch = to;
        set_color(k, k->swatches[to]);
    }
    return compose(k);
}

/**
 * Take the digits that were typed as the color: six, or three.
 * @param k (Picker*)
 * @return (PickResult)
 */
static PickResult take_hex(Picker* k) {
    u32 v = 0;
    for (int i = 0; i < k->nhex; i++)
        for (int n = 0; n < (k->nhex == 3 ? 2 : 1); n++)
            v = v << 4 | (u32)ch_hex((u8)k->hex[i]);
    set_color(k, of_number(v));
    return compose(k);
}

/**
 * Handle an editing command.
 * @param k (Picker*)
 * @param cmd (Str)
 * @return (PickResult)
 */
PickResult color_command(Picker* k, Str cmd) {
    const bool back = str_eq(cmd, S("insertBacktab"));
    if (str_starts(cmd, S("insertNewline"))) {
        if (k->nhex == 3)
            take_hex(k);
        return k->moved ? PICK_DONE : PICK_SHUT;
    }
    if (back || str_eq(cmd, S("insertTab"))) {
        const int to = (int)k->part + (back ? -1 : 1);
        if (to < PART_SQUARE || to > (k->nswatch ? PART_SWATCHES : PART_HUE))
            return PICK_LEAVE;
        k->part = (PickPart)to;
        return PICK_DRAW;
    }
    if (str_eq(cmd, S("deleteBackward"))) {
        k->nhex = MAX(k->nhex - 1, 0);
        return PICK_DRAW;
    }
    if (str_eq(cmd, S("moveLeft")) || str_eq(cmd, S("moveRight")))
        return arrow(k, str_eq(cmd, S("moveLeft")) ? -1 : 1, 0);
    if (str_eq(cmd, S("moveUp")) || str_eq(cmd, S("moveDown")))
        return arrow(k, 0, str_eq(cmd, S("moveUp")) ? -1 : 1);
    return PICK_NOTHING;
}

/**
 * Handle typing: hexadecimal digits are the number of a color, the space bar chooses.
 * @param k (Picker*)
 * @param text (Str)
 * @return (PickResult)
 */
PickResult color_type(Picker* k, Str text) {
    if (str_eq(text, S(" ")))
        return PICK_DONE;
    for (size_t i = 0; i < text.n; i++)
        if (ch_hex((u8)text.p[i]) >= 0 && k->nhex < 6)
            k->hex[k->nhex++] = text.p[i];
    return k->nhex == 6 ? take_hex(k) : PICK_DRAW;
}

/**
 * Append what a screen reader says about the color.
 * @param k (const Picker*)
 * @param out (Buf*)
 * @return (void)
 */
void color_say(const Picker* k, Buf* out) {
    static const char* const parts[] = {"Color", "Hue", "Swatch"};
    const Color c                    = color_now(k);
    buf_printf(out, "%s #%02x%02x%02x", parts[k->part - PART_SQUARE], (int)lroundf(c.r * 255),
               (int)lroundf(c.g * 255), (int)lroundf(c.b * 255));
}
