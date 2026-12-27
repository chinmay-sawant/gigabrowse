#include "internal.h"

/**
 * Return the grey of a level of 0 to 255 with alpha a.
 * @param v (f32)
 * @param a (f32)
 * @return (Color)
 */
static Color grey(f32 v, f32 a) { return (Color){v / 255, v / 255, v / 255, a}; }

/**
 * Fill a rectangle whose corners all have the radius rad.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param rad (f32)
 * @param col (Color)
 * @return (void)
 */
static void fill_round(Canvas* c, Rect r, f32 rad, Color col) {
    if (rect_empty(r) || !pt_seen(col))
        return;
    Paint p = paint_color(col);
    Path q  = {0};
    path_rrect(&q, r, (f32[8]){rad, rad, rad, rad, rad, rad, rad, rad});
    canvas_fill_path(c, &q, false, &p);
    path_free(&q);
}

/**
 * Draw a scrollbar with track t and thumb th; an overlay one has no track and the alpha a.
 * @param c (Canvas*)
 * @param b (const Box*)
 * @param axis (int)
 * @param t (Rect)
 * @param th (Rect)
 * @param classic (bool)
 * @param hot (bool)
 * @param a (f32)
 * @return (void)
 */
void paint_scrollbar_part(Canvas* c, const Box* b, int axis, Rect t, Rect th, bool classic,
                          bool hot, f32 a) {
    bool dark      = pt_dark(c, b->kind == BOX_VIEWPORT && b->first ? b->first->cs : b->cs);
    const Tone was = canvas_retone(c, TONE_KEEP);
    if (classic) {
        Paint p = paint_color(dark ? grey(43, 1) : grey(250, 1)),
              e = paint_color(dark ? grey(62, 1) : grey(232, 1));
        canvas_fill_rect(c, t, &p);
        canvas_fill_rect(c, axis ? (Rect){t.x, t.y, 1, t.h} : (Rect){t.x, t.y, t.w, 1}, &e);
        a = 1;
        if (th.w >= t.w && th.h >= t.h) {
            canvas_set_tone(c, was);
            return;
        }
    }
    f32 w     = axis ? t.w : t.h,
        thick = classic ? w - 7
                : hot   ? w - 5
                        : w - 8,
        gap   = classic ? 4 : 2.5f;
    thick     = MAX(thick, 3);
    Rect r    = axis ? (Rect){t.x + w - gap - thick + (classic ? 1 : 0), th.y + 2, thick, th.h - 4}
                     : (Rect){th.x + 2, t.y + w - gap - thick + (classic ? 1 : 0), th.w - 4, thick};
    Color col = classic ? dark ? grey(hot ? 147 : 107, 1) : grey(hot ? 125 : 193, 1)
                : dark  ? grey(255, 0.5f * a)
                        : grey(0, 0.5f * a);
    fill_round(c, r, thick / 2, col);
    canvas_set_tone(c, was);
}

/**
 * Return the colour of focus rings: that of an auto outline, or a blue that suits the scheme.
 * @param cs (const ComputedStyle*)
 * @return (Color)
 */
Color pt_focus_color(const ComputedStyle* cs) {
    return cs->outline_s == 1
               ? cs->outline_is < 2 && !cs->accent_auto ? cs->accent_color : cs->outline_c
           : cs->dark ? (Color){0.6f, 0.784f, 1, 1}
                      : (Color){0, 0.373f, 0.8f, 1};
}

/**
 * Draw a ring 2 px wide around r, one px of it inside; radii may be NULL for square corners.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param radii (const f32[8])
 * @param cs (const ComputedStyle*)
 * @return (void)
 */
void paint_focus_ring(Canvas* c, Rect r, const f32 radii[8], const ComputedStyle* cs) {
    const Color col = pt_focus_color(cs);
    const Tone was  = canvas_retone(c, TONE_INK);
    f32 rad[8], in[8];
    for (int i = 0; i < 8; i++) {
        f32 k  = radii ? radii[i] : 0;
        rad[i] = MAX(k + 1, 4);
        in[i]  = MAX(k - 1, 2.5f);
    }
    Path q  = {0};
    Paint p = paint_color(col);
    path_rrect(&q, pt_grow(r, 1), rad);
    if (r.w > 2 && r.h > 2)
        path_rrect(&q, pt_grow(r, -1), in);
    canvas_fill_path(c, &q, true, &p);
    canvas_set_tone(c, was);
    path_free(&q);
}

typedef struct Theme {
    Color accent, on_accent, face, border, track, line;
    bool dark;
} Theme;

/**
 * Return the colour of a 0xRRGGBB number with alpha a.
 * @param v (u32)
 * @param a (f32)
 * @return (Color)
 */
static Color hexc(u32 v, f32 a) {
    return (Color){(f32)(v >> 16 & 255) / 255, (f32)(v >> 8 & 255) / 255, (f32)(v & 255) / 255, a};
}

/**
 * Return the relative luminance of a colour as WCAG defines it, 0 to 1.
 * @param c (Color)
 * @return (f32)
 */
static f32 lum(Color c) {
    f32 v[3] = {c.r, c.g, c.b};
    for (int i = 0; i < 3; i++)
        v[i] = v[i] <= 0.04045f ? v[i] / 12.92f : powf((v[i] + 0.055f) / 1.055f, 2.4f);
    return 0.2126f * v[0] + 0.7152f * v[1] + 0.0722f * v[2];
}

/**
 * Return the WCAG contrast ratio of two colours, 1 to 21.
 * @param a (Color)
 * @param b (Color)
 * @return (f32)
 */
static f32 contrast(Color a, Color b) {
    f32 x = lum(a), y = lum(b);
    return (MAX(x, y) + 0.05f) / (MIN(x, y) + 0.05f);
}

/**
 * Mix c with the grey level `to` (0 to 1) by the part k, keeping its alpha.
 * @param c (Color)
 * @param to (f32)
 * @param k (f32)
 * @return (Color)
 */
static Color toward(Color c, f32 to, f32 k) {
    return (Color){c.r + (to - c.r) * k, c.g + (to - c.g) * k, c.b + (to - c.b) * k, c.a};
}

/**
 * accented: a checked box or a slider. Those switch to the other scheme when that is what makes the
 * accent colour stand out.
 * @param c (const Canvas*)
 * @param cs (const ComputedStyle*)
 * @param st (u32)
 * @param accented (bool)
 * @return (Theme)
 */
static Theme theme(const Canvas* c, const ComputedStyle* cs, u32 st, bool accented) {
    Theme t  = {.dark = pt_dark(c, cs)};
    bool off = st & LOOK_DISABLED, down = st & LOOK_ACTIVE, over = st & LOOK_HOVER;
    if (accented && !cs->accent_auto && !off) {
        f32 light = contrast(cs->accent_color, grey(255, 1)),
            dark  = contrast(cs->accent_color, hexc(0x3B3B3B, 1));
        if (t.dark ? dark < 3 && light > dark : light < 3 && dark > light)
            t.dark = !t.dark;
    }
    const bool d = t.dark;
    if (!cs->accent_auto)
        t.accent = down   ? toward(cs->accent_color, 1, 0.22f)
                   : over ? toward(cs->accent_color, d ? 1 : 0, 0.22f)
                          : cs->accent_color;
    else
        t.accent = d ? hexc(down   ? 0x61A9FF
                            : over ? 0xD1E6FF
                                   : 0x99C8FF,
                            1)
                     : hexc(down   ? 0x3793FF
                            : over ? 0x005CC8
                                   : 0x0075FF,
                            1);
    t.on_accent = d ? hexc(0x3B3B3B, 1) : grey(255, 1);
    t.face      = d ? hexc(0x3B3B3B, 1) : grey(255, 1);
    t.border    = d ? hexc(down   ? 0x757575
                           : over ? 0xAAAAAA
                                  : 0x858585,
                        1)
                    : hexc(down   ? 0x8D8D8D
                           : over ? 0x4F4F4F
                                  : 0x767676,
                        1);
    t.track     = d ? hexc(0x3B3B3B, 1) : grey(239, 1);
    t.line      = d ? hexc(0x858585, 1) : grey(118, 0.5f);
    if (off) {
        t.accent    = d ? hexc(0x757575, 1) : hexc(0xD1D1D1, 1);
        t.on_accent = d ? hexc(0x3B3B3B, 1) : hexc(0xEDEDED, 1);
        t.face      = d ? hexc(0x3B3B3B, 1) : grey(239, 0.45f);
        t.border = t.line = d ? hexc(0x626262, 1) : grey(118, 0.3f);
        t.track           = d ? hexc(0x363636, 1) : grey(239, 0.3f);
    }
    return t;
}

/**
 * Draw a border w wide just inside r, whose corners have the radius rad.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param rad (f32)
 * @param w (f32)
 * @param col (Color)
 * @return (void)
 */
static void ring(Canvas* c, Rect r, f32 rad, f32 w, Color col) {
    if (rect_empty(r) || !pt_seen(col))
        return;
    Paint p = paint_color(col);
    Path q  = {0};
    f32 in  = MAX(0, rad - w);
    path_rrect(&q, r, (f32[8]){rad, rad, rad, rad, rad, rad, rad, rad});
    if (r.w > 2 * w && r.h > 2 * w)
        path_rrect(&q, pt_grow(r, -w), (f32[8]){in, in, in, in, in, in, in, in});
    canvas_fill_path(c, &q, true, &p);
    path_free(&q);
}

/**
 * Return the largest square in the middle of r.
 * @param r (Rect)
 * @return (Rect)
 */
static Rect square(Rect r) {
    f32 s = MIN(r.w, r.h);
    return (Rect){r.x + (r.w - s) / 2, r.y + (r.h - s) / 2, s, s};
}

/**
 * Stroke a line w wide through n points.
 * @param c (Canvas*)
 * @param v (const Point*)
 * @param n (int)
 * @param w (f32)
 * @param col (Color)
 * @return (void)
 */
static void line_of(Canvas* c, const Point* v, int n, f32 w, Color col) {
    Paint p = paint_color(col);
    Path q  = {0};
    for (int i = 0; i < n; i++)
        if (i)
            path_line(&q, v[i].x, v[i].y);
        else
            path_move(&q, v[i].x, v[i].y);
    canvas_stroke_path(c, &q, &(Stroke){.width = w, .miter = 10}, &p);
    path_free(&q);
}

/**
 * Draw a checkbox in the middle of r, in the state of the LOOK_* bits st.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param cs (const ComputedStyle*)
 * @param st (u32)
 * @return (void)
 */
void paint_checkbox(Canvas* c, Rect r, const ComputedStyle* cs, u32 st) {
    bool on = st & (LOOK_CHECKED | LOOK_MIXED);
    Theme t = theme(c, cs, st, on);
    r       = square(r);
    if (rect_empty(r))
        return;
    const f32 s = r.w, rad = MIN(2, s / 4);
    if (!on) {
        fill_round(c, r, rad, t.face);
        ring(c, r, rad, MIN(1, s / 4), t.border);
        return;
    }
    fill_round(c, r, rad, t.accent);
    if (st & LOOK_MIXED) {
        fill_round(c, (Rect){r.x + s * 0.192f, r.y + s * 0.42f, s * 0.616f, s * 0.16f}, s * 0.05f,
                   t.on_accent);
        return;
    }
    line_of(c,
            (Point[]){{r.x + s * 0.2f, r.y + s * 0.5f},
                      {r.x + s * 0.404f, r.y + s * 0.698f},
                      {r.x + s * 0.8f, r.y + s * 0.2f}},
            3, s * 0.157f, t.on_accent);
}

/**
 * Draw a radio button in the middle of r, in the state of the LOOK_* bits st.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param cs (const ComputedStyle*)
 * @param st (u32)
 * @return (void)
 */
void paint_radio(Canvas* c, Rect r, const ComputedStyle* cs, u32 st) {
    Theme t = theme(c, cs, st, st & LOOK_CHECKED);
    r       = square(r);
    if (rect_empty(r))
        return;
    const f32 s = r.w;
    fill_round(c, r, s / 2, t.face);
    ring(c, r, s / 2, MIN(1, s / 4), st & LOOK_CHECKED ? t.accent : t.border);
    if (st & LOOK_CHECKED)
        fill_round(c, pt_grow(r, -s * 0.195f), s, t.accent);
}

/**
 * Draw the face and border of a button that fills r, without its label.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param cs (const ComputedStyle*)
 * @param st (u32)
 * @return (void)
 */
void paint_button(Canvas* c, Rect r, const ComputedStyle* cs, u32 st) {
    Theme t  = theme(c, cs, st, false);
    bool off = st & LOOK_DISABLED, down = st & LOOK_ACTIVE, over = st & LOOK_HOVER;
    Color face = t.dark ? hexc(off    ? 0x363636
                               : down ? 0x616161
                               : over ? 0x7B7B7B
                                      : 0x6B6B6B,
                               1)
                 : off ? hexc(0xEEEEEE, 1)
                       : grey(down   ? 245
                              : over ? 229
                                     : 239,
                              1);
    if (rect_empty(r))
        return;
    fill_round(c, r, 2.5f, face);
    if (!t.dark)
        ring(c, r, 2.5f, 1, t.border);
}

/**
 * Draw the face and border of a text field; an author colour (autofill) replaces the face.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param cs (const ComputedStyle*)
 * @param st (u32)
 * @return (void)
 */
void paint_field(Canvas* c, Rect r, const ComputedStyle* cs, u32 st) {
    Theme t = theme(c, cs, st & LOOK_DISABLED, false);
    if (rect_empty(r))
        return;
    Color dflt = pt_dark(c, cs) ? hexc(0x3B3B3B, 1) : grey(255, 1);
    bool own =
        !(st & LOOK_DISABLED) && pt_seen(cs->bg_color) && memcmp(&cs->bg_color, &dflt, sizeof dflt);
    const Color fill = tone_color(canvas_tone(c) ? TONE_GROUND : TONE_NONE, cs->bg_color);
    fill_round(c, r, 2.5f, own ? fill : t.face);
    ring(c, r, 2.5f, 1, t.border);
}

/**
 * Draw the arrow at the inline end of a drop-down that fills r; nothing in a tiny one.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param cs (const ComputedStyle*)
 * @param st (u32)
 * @return (void)
 */
void paint_select_arrow(Canvas* c, Rect r, const ComputedStyle* cs, u32 st) {
    UNUSED(st);
    if (r.w < 14 || r.h < 6)
        return;
    f32 x = cs->direction == 1 ? r.x + 6.2f : r.x + r.w - 6.2f, y = r.y + r.h / 2 + 0.1f;
    const Tone was = canvas_retone(c, TONE_INK);
    line_of(c, (Point[]){{x - 3.7f, y - 1.7f}, {x, y + 1.9f}, {x + 3.7f, y - 1.7f}}, 3, 1.1f,
            cs->color);
    canvas_set_tone(c, was);
}

/**
 * A rounded bar with a coloured part from `from` to `to`, px along it.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param t (const Theme*)
 * @param from (f32)
 * @param to (f32)
 * @param fill (Color)
 * @param vertical (bool)
 * @param over_line (bool)
 * @param whole (bool)
 * @return (void)
 */
static void bar(Canvas* c, Rect r, const Theme* t, f32 from, f32 to, Color fill, bool vertical,
                bool over_line, bool whole) {
    f32 rad = MIN(r.w, r.h) / 2;
    Rect f  = vertical ? (Rect){r.x, r.y + from, r.w, to - from}
                       : (Rect){r.x + from, r.y, to - from, r.h};
    fill_round(c, r, rad, t->track);
    if (!over_line)
        ring(c, r, rad, 1, t->line);
    if (to > from) {
        if (whole)
            fill_round(c, f, rad, fill);
        else {
            Path q = {0};
            canvas_save(c);
            canvas_clip_rect(c, f);
            Rect in = over_line ? r : pt_grow(r, -1);
            f32 k   = MAX(0, over_line ? rad : rad - 1);
            path_rrect(&q, in, (f32[8]){k, k, k, k, k, k, k, k});
            Paint p = paint_color(fill);
            canvas_fill_path(c, &q, false, &p);
            canvas_restore(c);
            path_free(&q);
        }
    }
    if (over_line)
        ring(c, r, rad, 1, t->line);
}

/**
 * Tell whether values grow from the right or the bottom in this style.
 * @param cs (const ComputedStyle*)
 * @param vertical (bool)
 * @return (bool)
 */
static bool from_end(const ComputedStyle* cs, bool vertical) {
    return (cs->direction == 1) != (vertical && cs->writing_mode == 4);
}

/**
 * Return the colors of a slider in the state of the LOOK_* bits st.
 * @param c (Canvas*)
 * @param cs (const ComputedStyle*)
 * @param st (u32)
 * @return (Theme)
 */
static Theme slider_theme(Canvas* c, const ComputedStyle* cs, u32 st) {
    Theme t = theme(c, cs, st, true);
    if (st & LOOK_DISABLED)
        t.accent = t.dark ? hexc(0x757575, 1) : grey(203, 1);
    return t;
}

/**
 * Draw the track of a slider that fills r at the value v of 0 to 1, in the state of the LOOK_* bits
 * st. The knob is a box of its own.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param cs (const ComputedStyle*)
 * @param st (u32)
 * @param v (f32)
 * @param vertical (bool)
 * @return (void)
 */
static void slider_track(Canvas* c, Rect r, const ComputedStyle* cs, u32 st, f32 v, bool vertical) {
    if (rect_empty(r))
        return;
    const Theme t  = slider_theme(c, cs, st);
    const bool rev = from_end(cs, vertical);
    const Rect tr  = vertical ? (Rect){r.x + r.w / 2 - 4, r.y + 0.5f, 8, r.h - 1}
                              : (Rect){r.x + 0.5f, r.y + r.h / 2 - 4, r.w - 1, 8};
    const f32 len = vertical ? tr.h : tr.w, knob = PT_THUMB, at = isfinite(v) ? CLAMP(v, 0, 1) : 0,
              mid = (len + 1 - knob) * (rev ? 1 - at : at) + knob / 2 - 0.5f;
    bar(c, tr, &t, rev ? mid : 0, rev ? len : mid, t.accent, vertical, true, false);
}

/**
 * Return the middle half of r across a bar.
 * @param r (Rect)
 * @param vertical (bool)
 * @return (Rect)
 */
static Rect half(Rect r, bool vertical) {
    return vertical ? (Rect){r.x + r.w / 4, r.y, r.w / 2, r.h}
                    : (Rect){r.x, r.y + r.h / 4, r.w, r.h / 2};
}

/**
 * Draw a progress bar at v of 0 to 1; below 0 it is indeterminate and moves with time in ms.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param cs (const ComputedStyle*)
 * @param v (f32)
 * @param time (f64)
 * @param vertical (bool)
 * @return (void)
 */
void paint_progress(Canvas* c, Rect r, const ComputedStyle* cs, f32 v, f64 time, bool vertical) {
    Theme t = theme(c, cs, 0, true);
    if (rect_empty(r))
        return;
    r        = half(r, vertical);
    f32 len  = vertical ? r.h : r.w;
    bool rev = from_end(cs, vertical);
    if (v < 0) {
        f32 at = (f32)fmod(time / 1000, 2);
        at     = (at > 1 ? 2 - at : at) * 0.8f * len;
        bar(c, r, &t, at, at + len / 5, t.accent, vertical, true, true);
        return;
    }
    v = CLAMP(v, 0, 1) * len;
    bar(c, r, &t, rev ? len - v : 0, rev ? len : v, t.accent, vertical, true, false);
}

/**
 * Draw a meter at v of 0 to 1; level picks green, yellow or red (0, 1, 2).
 * @param c (Canvas*)
 * @param r (Rect)
 * @param cs (const ComputedStyle*)
 * @param v (f32)
 * @param level (u8)
 * @param vertical (bool)
 * @return (void)
 */
void paint_meter(Canvas* c, Rect r, const ComputedStyle* cs, f32 v, u8 level, bool vertical) {
    Theme t = theme(c, cs, 0, false);
    if (rect_empty(r))
        return;
    static const u32 col[2][3] = {{0x107C10, 0xFFB900, 0xD83B01}, {0x74B374, 0xF2C812, 0xE98C6E}};
    if (!t.dark)
        t.line = hexc(0xCACACA, 1);
    r        = half(r, vertical);
    f32 len  = vertical ? r.h : r.w;
    bool rev = from_end(cs, vertical);
    v        = isfinite(v) ? CLAMP(v, 0, 1) * len : 0;
    bar(c, r, &t, rev ? len - v : 0, rev ? len : v, hexc(col[t.dark][MIN(level, 2)], 1), vertical,
        false, false);
}

/**
 * Draw the calendar icon of date fields, 10 by 11 px, centred at x, y.
 * @param c (Canvas*)
 * @param x (f32)
 * @param y (f32)
 * @param col (Color)
 * @return (void)
 */
static void calendar(Canvas* c, f32 x, f32 y, Color col) {
    Paint p = paint_color(col);
    ring(c, (Rect){x - 5, y - 4.5f, 10, 10}, 1, 1.1f, col);
    canvas_fill_rect(c, (Rect){x - 4.5f, y - 4, 9, 2.4f}, &p);
    canvas_fill_rect(c, (Rect){x - 3, y - 5.5f, 1.2f, 1.5f}, &p);
    canvas_fill_rect(c, (Rect){x + 1.8f, y - 5.5f, 1.2f, 1.5f}, &p);
}

/**
 * Draw the clock icon of time fields, 11 px wide, centred at x, y.
 * @param c (Canvas*)
 * @param x (f32)
 * @param y (f32)
 * @param col (Color)
 * @return (void)
 */
static void clock_face(Canvas* c, f32 x, f32 y, Color col) {
    ring(c, (Rect){x - 5.5f, y - 5.5f, 11, 11}, 5.5f, 1.1f, col);
    line_of(c, (Point[]){{x, y - 3.5f}, {x, y + 0.4f}, {x + 2.4f, y + 2}}, 3, 1.1f, col);
}

typedef enum {
    W_NONE,
    W_CHECKBOX,
    W_RADIO,
    W_BUTTON,
    W_FIELD,
    W_SELECT,
    W_LIST,
    W_RANGE,
    W_PROGRESS,
    W_METER,
    W_COLOR,
    W_DATE,
    W_TIME
} Widget;

/**
 * Return which native widget an element is; W_NONE for all that are drawn as plain boxes.
 * @param e (const Element*)
 * @return (Widget)
 */
static Widget widget(const Element* e) {
    static const struct {
        const char* type;
        u8 w;
    } types[] = {{"checkbox", W_CHECKBOX}, {"radio", W_RADIO},         {"button", W_BUTTON},
                 {"submit", W_BUTTON},     {"reset", W_BUTTON},        {"range", W_RANGE},
                 {"color", W_COLOR},       {"date", W_DATE},           {"month", W_DATE},
                 {"week", W_DATE},         {"datetime-local", W_DATE}, {"time", W_TIME},
                 {"file", W_NONE},         {"image", W_NONE},          {"hidden", W_NONE}};

    if (e->ns != NS_HTML)
        return W_NONE;
    switch (e->tag) {
    case T_button:
        return W_BUTTON;
    case T_textarea:
        return W_FIELD;
    case T_progress:
        return W_PROGRESS;
    case T_meter:
        return W_METER;
    case T_select:
        return el_has(e, A_multiple) ||
                       strtol(el_get(e, A_size).n ? el_get(e, A_size).p : "0", NULL, 10) > 1
                   ? W_LIST
                   : W_SELECT;
    case T_input: {
        Str t = el_get(e, A_type);
        for (size_t i = 0; i < ARRAY_LEN(types); i++)
            if (str_ieq(t, str_c(types[i].type)))
                return (Widget)types[i].w;
        return W_FIELD;
    }
    default:
        return W_NONE;
    }
}

/**
 * Return an attribute as a number, or dflt when it is missing or not a finite number.
 * @param e (const Element*)
 * @param a (Atom)
 * @param dflt (f32)
 * @return (f32)
 */
static f32 num_attr(const Element* e, Atom a, f32 dflt) {
    Str s = str_trim(el_get(e, a));
    char t[32], *z;
    if (!s.n || s.n >= sizeof t)
        return dflt;
    memcpy(t, s.p, s.n);
    t[s.n] = 0;
    f32 v  = strtof(t, &z);
    return z == t || !isfinite(v) ? dflt : v;
}

/**
 * Read the state, value and colour of a control from its element and attributes into o.
 * @param e (const Element*)
 * @param b (const Box*)
 * @param o (ControlLook*)
 * @return (void)
 */
void paint_control_look(const Element* e, const Box* b, ControlLook* o) {
    UNUSED(b);
    *o = (ControlLook){0};
    if (el_has(e, A_disabled))
        o->state |= LOOK_DISABLED;
    if (e->state & EL_HOVER)
        o->state |= LOOK_HOVER;
    if (e->state & EL_ACTIVE)
        o->state |= LOOK_ACTIVE;
    if (e->state & EL_CHECKED || el_has(e, A_checked))
        o->state |= LOOK_CHECKED;
    if (e->state & EL_INDETERMINATE)
        o->state |= LOOK_MIXED;
    f32 lo = num_attr(e, A_min, 0), hi, v;
    switch (widget(e)) {
    case W_RANGE:
        o->value = slider_attr_value(e);
        break;
    case W_PROGRESS:
        hi = num_attr(e, A_max, 1);
        if (!(hi > 0))
            hi = 1;
        o->value = el_has(e, A_value) ? CLAMP(num_attr(e, A_value, 0) / hi, 0, 1) : -1;
        break;
    case W_METER: {
        hi       = MAX(lo, num_attr(e, A_max, 1));
        v        = CLAMP(num_attr(e, A_value, 0), lo, hi);
        f32 low  = CLAMP(num_attr(e, ATOM("low"), lo), lo, hi),
            high = CLAMP(num_attr(e, ATOM("high"), hi), low, hi),
            best = CLAMP(num_attr(e, ATOM("optimum"), (lo + hi) / 2), lo, hi);
        int zone = v < low ? 0 : v > high ? 2 : 1, want = best < low ? 0 : best > high ? 2 : 1;
        o->value = hi > lo ? (v - lo) / (hi - lo) : 0;
        o->level = (u8)abs(zone - want);
        break;
    }
    case W_COLOR:
        if (!css_parse_legacy_color(el_get(e, A_value), &o->color))
            o->color = (Color){0, 0, 0, 1};
        break;
    default:
        break;
    }
}

/**
 * Draw the native look of a control; false when the box should be painted from its style.
 * @param c (Canvas*)
 * @param e (const Element*)
 * @param b (const Box*)
 * @param r (Rect)
 * @param k (const ControlLook*)
 * @return (bool)
 */
static bool native_look(Canvas* c, const Element* e, const Box* b, Rect r, const ControlLook* k) {
    const ComputedStyle* cs = b->cs;
    const bool vertical     = cs->writing_mode != 0;
    if (!cs->appearance)
        return false;
    if (b->pseudo == PSEUDO_SLIDER_THUMB + 1) {
        const f32 d = MIN(r.w, r.h);
        fill_round(c, (Rect){r.x + (r.w - d) / 2, r.y + (r.h - d) / 2, d, d}, d / 2,
                   slider_theme(c, cs, k->state).accent);
        return true;
    }
    Widget w      = widget(e);
    const Rect in = {r.x + b->bl + b->pl, r.y + b->bt + b->pt, r.w - b->bl - b->br - b->pl - b->pr,
                     r.h - b->bt - b->bb - b->pt - b->pb};
    switch (w) {
    case W_CHECKBOX:
        paint_checkbox(c, r, cs, k->state);
        return true;
    case W_RADIO:
        paint_radio(c, r, cs, k->state);
        return true;
    case W_RANGE:
        slider_track(c, r, cs, k->state, k->value, vertical);
        return true;
    default:
        break;
    }
    if (w == W_NONE || cs->author_box)
        return false;
    if (w == W_PROGRESS || w == W_METER) {
        if (w == W_METER)
            paint_meter(c, r, cs, k->value, k->level, vertical);
        else
            paint_progress(c, r, cs, k->value, k->time, vertical);
        return true;
    }
    if (w == W_BUTTON || w == W_COLOR)
        paint_button(c, r, cs, k->state);
    else
        paint_field(c, r, cs, k->state);
    if (w == W_SELECT && !(k->state & LOOK_NO_ARROW))
        paint_select_arrow(c, r, cs, k->state);
    if (w == W_COLOR) {
        Rect s = {in.x + 2, in.y + 4, in.w - 4, in.h - 8};
        if (!rect_empty(s)) {
            fill_round(c, s, 0, k->color);
            ring(c, s, 0, 1, hexc(0x777777, 1));
        }
    }
    if ((w == W_DATE || w == W_TIME) && in.w > 24) {
        f32 x = cs->direction == 1 ? in.x + 8 : in.x + in.w - 8, y = in.y + in.h / 2;
        canvas_retone(c, TONE_INK);
        if (w == W_DATE)
            calendar(c, x, y, cs->color);
        else
            clock_face(c, x, y, cs->color);
    }
    return true;
}

/**
 * Tell whether an element is a bar or a colour well that has lost its native look.
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
bool paint_has_inside(const Element* e, const ComputedStyle* cs) {
    if (cs->appearance && !cs->author_box)
        return false;
    const Widget w = widget(e);
    return w == W_PROGRESS || w == W_METER || w == W_COLOR;
}

/**
 * Draw what a control shows inside the box that the author styled: a flat bar on a track, which a
 * background of the author's stands in for, or the chosen colour.
 * @param c (Canvas*)
 * @param e (const Element*)
 * @param b (const Box*)
 * @param r (Rect) the border box
 * @param k (const ControlLook*)
 * @return (void)
 */
void paint_control_inside(Canvas* c, const Element* e, const Box* b, Rect r, const ControlLook* k) {
    static const u32 level[] = {0x107C10, 0xFFB900, 0xD83B01};
    const ComputedStyle* cs  = b->cs;
    const Rect in  = {r.x + b->bl + b->pl, r.y + b->bt + b->pt, r.w - b->bl - b->br - b->pl - b->pr,
                      r.h - b->bt - b->bb - b->pt - b->pb};
    const Widget w = widget(e);
    if (rect_empty(in))
        return;
    const Tone was = canvas_retone(c, TONE_KEEP);
    if (w == W_COLOR) {
        fill_round(c, in, 0, k->color);
        ring(c, in, 0, 1, hexc(0x777777, 1));
        canvas_set_tone(c, was);
        return;
    }
    const Theme t       = theme(c, cs, 0, w == W_PROGRESS);
    const bool vertical = cs->writing_mode != 0;
    const f32 len       = vertical ? in.h : in.w;
    f32 from = 0, to = (isfinite(k->value) ? CLAMP(k->value, 0, 1) : 0) * len;
    if (k->value < 0) {
        const f32 at = (f32)fmod(k->time / 1000, 2);
        from         = (at > 1 ? 2 - at : at) * 0.8f * len;
        to           = from + len / 5;
    } else if (from_end(cs, vertical)) {
        from = len - to;
        to   = len;
    }
    if (!pt_seen(cs->bg_color) && !cs->nbg)
        fill_round(c, in, 0, t.track);
    if (to > from)
        fill_round(c,
                   vertical ? (Rect){in.x, in.y + from, in.w, to - from}
                            : (Rect){in.x + from, in.y, to - from, in.h},
                   0, w == W_PROGRESS ? t.accent : hexc(level[MIN(k->level, 2)], 1));
    canvas_set_tone(c, was);
}

/**
 * Draw the native look of a control; false when the box should be painted from its style.
 * @param c (Canvas*)
 * @param e (const Element*)
 * @param b (const Box*)
 * @param r (Rect)
 * @param k (const ControlLook*)
 * @return (bool)
 */
bool paint_control(Canvas* c, const Element* e, const Box* b, Rect r, const ControlLook* k) {
    const Tone was  = canvas_retone(c, TONE_KEEP);
    const bool done = native_look(c, e, b, r, k);
    canvas_set_tone(c, was);
    return done;
}
