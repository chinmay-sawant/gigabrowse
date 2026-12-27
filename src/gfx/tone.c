#include "internal.h"

typedef struct Lab {
    f32 l, a, b;
} Lab;

/**
 * Undo the transfer function of sRGB.
 * @param v (f32)
 * @return (f32)
 */
static f32 linear(f32 v) {
    v = (f32)clampd(v, 0, 1);
    return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f);
}

/**
 * Apply the transfer function of sRGB.
 * @param v (f32)
 * @return (f32)
 */
static f32 encoded(f32 v) {
    v = (f32)clampd(v, 0, 1);
    return v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1 / 2.4f) - 0.055f;
}

/**
 * Convert an sRGB colour to Oklab.
 * @param c (Color)
 * @return (Lab)
 */
static Lab to_lab(Color c) {
    const f32 r = linear(c.r), g = linear(c.g), b = linear(c.b);
    const f32 l = cbrtf(0.41222147f * r + 0.53633254f * g + 0.05144599f * b),
              m = cbrtf(0.21190350f * r + 0.68069955f * g + 0.10739696f * b),
              s = cbrtf(0.08830246f * r + 0.28171884f * g + 0.62997870f * b);
    return (Lab){0.21045426f * l + 0.79361779f * m - 0.00407205f * s,
                 1.97799850f * l - 2.42859221f * m + 0.45059371f * s,
                 0.02590404f * l + 0.78277177f * m - 0.80867577f * s};
}

/**
 * Convert an Oklab colour to linear sRGB, which may leave 0 to 1.
 * @param c (Lab)
 * @param out (f32[3])
 * @return (void)
 */
static void to_linear(Lab c, f32 out[3]) {
    f32 l  = c.l + 0.39633778f * c.a + 0.21580376f * c.b,
        m  = c.l - 0.10556135f * c.a - 0.06385417f * c.b,
        s  = c.l - 0.08948418f * c.a - 1.29148555f * c.b;
    l      = l * l * l;
    m      = m * m * m;
    s      = s * s * s;
    out[0] = 4.07674166f * l - 3.30771159f * m + 0.23096993f * s;
    out[1] = -1.26843800f * l + 2.60975740f * m - 0.34131940f * s;
    out[2] = -0.00419609f * l - 0.70341861f * m + 1.70761470f * s;
}

/**
 * Return the lightness that a tone gives to one of 0 to 1. Each of them is continuous and keeps
 * apart what was apart: the order of light backgrounds is turned around, as is that of texts, and
 * a dark button still stands out from the ground.
 * @param tone (Tone)
 * @param l (f32)
 * @return (f32)
 */
static f32 toned(Tone tone, f32 l) {
    switch (tone) {
    case TONE_GROUND:
        return l <= 0.45f ? 0.3f + l / 3 : 0.21f + 0.24f * powf((1 - l) / 0.55f, 0.6f);
    case TONE_INK:
        return l >= 0.75f ? l : 0.93f - l * 0.24f;
    case TONE_ICON:
        return l >= 0.5f ? l : 0.93f - l * 0.4f;
    case TONE_LINE:
        return 0.3f + (1 - l) * 0.5f;
    default:
        return l;
    }
}

/**
 * Return the colour that stands for c in a tone, with the same alpha.
 * @param tone (Tone)
 * @param c (Color)
 * @return (Color)
 */
Color tone_color(Tone tone, Color c) {
    if (tone <= TONE_KEEP)
        return c;
    Lab k = to_lab(c);
    if (tone == TONE_GROUND && k.l <= 0.45f && c.a < 0.9f)
        return c;
    if (tone == TONE_ICON && k.a * k.a + k.b * k.b > 0.05f * 0.05f)
        return c;
    f32 l = toned(tone, k.l);
    if (tone == TONE_GROUND && k.l > 0.45f)
        l += 0.4f * MIN(hypotf(k.a, k.b), 0.2f) * (k.l - 0.45f) / 0.55f;
    if (l == k.l)
        return c;
    k.l = l;
    f32 v[3];
    for (int i = 0; i < 12; i++) {
        to_linear(k, v);
        if (MIN(v[0], MIN(v[1], v[2])) >= -1e-3f && MAX(v[0], MAX(v[1], v[2])) <= 1.001f)
            break;
        k.a *= 0.85f;
        k.b *= 0.85f;
    }
    return (Color){encoded(v[0]), encoded(v[1]), encoded(v[2]), c.a};
}

/**
 * Set how the colours of what is drawn from now on change. Part of the saved state.
 * @param c (Canvas*)
 * @param tone (Tone)
 * @return (void)
 */
void canvas_set_tone(Canvas* c, Tone tone) { cv_state(c)->tone = tone; }

/**
 * Return the present tone.
 * @param c (const Canvas*)
 * @return (Tone)
 */
Tone canvas_tone(const Canvas* c) { return cv_state(c)->tone; }

/**
 * Set another tone, unless colours are drawn as they are.
 * @param c (Canvas*)
 * @param tone (Tone)
 * @return (Tone) the one before, for setting it again
 */
Tone canvas_retone(Canvas* c, Tone tone) {
    const Tone was = cv_state(c)->tone;
    if (was != TONE_NONE)
        cv_state(c)->tone = tone;
    return was;
}

/**
 * Return a pixel of a layer, 0 outside of it.
 * @param l (const Layer*)
 * @param x (int) device pixels
 * @param y (int)
 * @return (u32)
 */
u32 layer_pixel(const Layer* l, int x, int y) {
    const i64 px = (i64)x - l->ox, py = (i64)y - l->oy;
    if (!l->s || px < 0 || py < 0 || px >= l->s->w || py >= l->s->h)
        return 0;
    return l->s->px[(size_t)py * (size_t)l->s->stride + (size_t)px];
}

/**
 * Tell what has been drawn at a pixel, below transparent groups.
 * @param c (const Canvas*)
 * @param x (int) device pixels
 * @param y (int)
 * @return (int) 1 light, 0 dark, -1 not known
 */
static int light_at(const Canvas* c, int x, int y) {
    for (size_t i = c->layers.n; i-- > 0;) {
        const u32 v = c->rec ? rec_pixel(c, i, x, y) : layer_pixel(&c->layers.p[i], x, y);
        if (v >> 24 >= 128)
            return (v >> 16 & 255) * 54 + (v >> 8 & 255) * 183 + (v & 255) * 19 > 145 * (v >> 24);
    }
    return -1;
}

/**
 * Return a pixel that canvas_tone_ink looks at to find out what is in an area.
 * @param at (IRect)
 * @param i (int) below TONE_LOOKS
 * @param px (i32[2])
 * @return (void)
 */
void tone_look(IRect at, int i, i32 px[2]) {
    px[0] = at.x0 + (i32)((i64)(at.x1 - at.x0) * (2 * (i % TONE_COLS) + 1) / (2 * TONE_COLS));
    px[1] = at.y0 + (i32)((i64)(at.y1 - at.y0) * (2 * (i / TONE_COLS) + 1) / (2 * TONE_ROWS));
}

/**
 * Tell whether light_at may find a colour light once it is drawn in a tone, on something dark.
 * @param tone (Tone)
 * @param c (Color)
 * @return (bool)
 */
bool tone_light(Tone tone, Color c) {
    const Color k = tone_color(tone, c);
    return k.r * 54 + k.g * 183 + k.b * 19 > 140;
}

/**
 * Set the tone for a text or an icon in r. A picture stays as it is and so may be light there,
 * which takes the dark ink that the page has for it.
 * @param c (Canvas*)
 * @param r (Rect)
 * @return (Tone) the one before
 */
Tone canvas_tone_ink(Canvas* c, Rect r) {
    const State* s = cv_state(c);
    if (s->tone == TONE_NONE)
        return TONE_NONE;
    const IRect area = drect_out(mat_drect(s->ctm, r)), at = ir_and(area, s->clip),
                all = ir_and(area, s->whole);
    if (ir_empty(at) || memcmp(&at, &all, sizeof at) || ((c->sum || c->rec) && !light_maybe(c, at)))
        return canvas_retone(c, TONE_INK);
    if (c->sum) {
        sum_tone(c, at);
        return canvas_retone(c, TONE_INK);
    }
    if (c->rec)
        rec_play(c);
    int light = 0, dark = 0;
    for (int i = 0; i < TONE_LOOKS; i++) {
        i32 px[2];
        tone_look(at, i, px);
        const int v = light_at(c, px[0], px[1]);
        light += v == 1;
        dark += v == 0;
    }
    return canvas_retone(c, light > dark ? TONE_KEEP : TONE_INK);
}

/**
 * Return the tone for a rect: a background at most three units thick is a line.
 * @param c (const Canvas*)
 * @param r (Rect)
 * @return (Tone)
 */
Tone cv_rect_tone(const Canvas* c, Rect r) {
    const Tone tone = cv_state(c)->tone;
    return tone == TONE_GROUND && MIN(r.w, r.h) <= 3 ? TONE_LINE : tone;
}

/**
 * Return the paint to use for p in a tone: p itself, or a copy with other colours.
 * @param tone (Tone)
 * @param p (const Paint*)
 * @param t (Toned*) holds the copy; to be freed with toned_free
 * @return (const Paint*)
 */
const Paint* toned_paint(Tone tone, const Paint* p, Toned* t) {
    t->stops = NULL;
    if (tone <= TONE_KEEP || p->kind == PAINT_IMAGE)
        return p;
    t->p       = *p;
    t->p.color = tone_color(tone, p->color);
    if (p->kind != PAINT_COLOR && p->nstops > 0) {
        t->stops = xmalloc((size_t)p->nstops * sizeof *t->stops);
        for (int i = 0; i < p->nstops; i++)
            t->stops[i] = (GradStop){p->stops[i].pos, tone_color(tone, p->stops[i].c)};
        t->p.stops = t->stops;
    }
    return &t->p;
}

/**
 * Free what a toned paint needed.
 * @param t (Toned*)
 * @return (void)
 */
void toned_free(Toned* t) { free(t->stops); }
