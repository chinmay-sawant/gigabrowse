#include "svg_int.h"

/**
 * Tell whether a url refers to an element of this document, whether that exists or not.
 * @param cx (const Cx*)
 * @param url (Str)
 * @return (bool)
 */
static bool in_document(const Cx* cx, Str url) {
    ptrdiff_t h = str_find_ch(url, '#');
    if (h < 0)
        return false;
    Str base    = cx->doc->base_url;
    ptrdiff_t b = str_find_ch(base, '#');
    return h == 0 || str_eq(str_sub(url, 0, (size_t)h), b < 0 ? base : str_sub(base, 0, (size_t)b));
}

/**
 * Return the <mask> that a mask layer names, or NULL.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param l (const BgLayer*)
 * @return (Element*)
 */
Element* sv_mask_element(Cx* cx, Element* e, const BgLayer* l) {
    Element* m = l->img.kind == IMG_URL ? sv_ref(cx, e, l->img.url) : NULL;
    return m && m->tag == T_mask && !sv_active(cx, m) ? m : NULL;
}

/**
 * Tell whether a mask layer takes part; references to missing elements do not.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param l (const BgLayer*)
 * @return (bool)
 */
static bool counts(Cx* cx, Element* e, const BgLayer* l) {
    return l->img.kind != IMG_NONE &&
           (l->img.kind != IMG_URL || sv_mask_element(cx, e, l) || !in_document(cx, l->img.url));
}

/**
 * Return the first <mask> of a list, or NULL; *layers: there is more to it than that element.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param layers (bool*)
 * @return (Element*)
 */
Element* sv_mask_ref(Cx* cx, Element* e, const ComputedStyle* cs, bool* layers) {
    int n          = 0;
    Element* first = NULL;
    *layers        = false;
    f32 w, h;
    if (cs->nmask == 1 && cs->mask[0].img.kind == IMG_URL &&
        !in_document(cx, cs->mask[0].img.url) &&
        !sv_image_size(cx, cs, cs->mask[0].img.url, &w, &h))
        return NULL;
    for (int i = 0; i < cs->nmask; i++) {
        if (!counts(cx, e, &cs->mask[i]))
            continue;
        Element* m = sv_mask_element(cx, e, &cs->mask[i]);
        n++;
        if (!first)
            first = m;
        if (!m)
            *layers = true;
    }
    if (n > 1)
        *layers = true;
    return first;
}

/**
 * Resolve the colour stops of a gradient along len, hints as extra stops, in the arena.
 * @param cx (Cx*)
 * @param im (const CssImage*)
 * @param len (f32)
 * @param n (int*)
 * @return (GradStop*)
 */
static GradStop* stops_of(Cx* cx, const CssImage* im, f32 len, int* n) {
    int k    = im->nstops;
    f32 *pos = arena_array(&cx->sh->a, f32, (size_t)k + 1), at = -INFINITY;
    for (int i = 0; i < k; i++) {
        pos[i] = !im->stops[i].has_pos ? NAN
                 : len > 0             ? len_resolve(im->stops[i].pos, len) / len
                                       : 0;
        if (isnan(pos[i]) && (i == 0 || i == k - 1))
            pos[i] = i ? 1 : 0;
        if (!isnan(pos[i]))
            at = pos[i] = MAX(pos[i], at);
    }
    for (int i = 1; i < k; i++)
        if (isnan(pos[i])) {
            int j = i;
            while (isnan(pos[j]))
                j++;
            f32 a = pos[i - 1], b = pos[j];
            for (int m = i; m < j; m++)
                pos[m] = a + (b - a) * (f32)(m - i + 1) / (f32)(j - i + 1);
        }
    GradStop* r = arena_array(&cx->sh->a, GradStop, (size_t)k * 8 + 1);
    *n          = 0;
    for (int i = 0; i < k; i++) {
        if (!im->stops[i].is_hint || i == 0 || i == k - 1) {
            r[(*n)++] = (GradStop){pos[i], im->stops[i].c};
            continue;
        }
        f32 a = pos[i - 1], b = pos[i + 1],
            h   = b > a ? CLAMP((pos[i] - a) / (b - a), 0.001f, 0.999f) : 0.5f;
        Color p = im->stops[i - 1].c, q = im->stops[i + 1].c;
        for (int m = 1; m < 8; m++) {
            f32 t = (f32)m / 8, c = powf(t, logf(0.5f) / logf(h));
            r[(*n)++] = (GradStop){a + (b - a) * t,
                                   {p.r + (q.r - p.r) * c, p.g + (q.g - p.g) * c,
                                    p.b + (q.b - p.b) * c, p.a + (q.a - p.a) * c}};
        }
    }
    return r;
}

/**
 * Return the paint of a CSS gradient w by h at the origin, transparent when it has no stops.
 * @param cx (Cx*)
 * @param im (const CssImage*)
 * @param w (f32)
 * @param h (f32)
 * @return (Paint)
 */
static Paint gradient(Cx* cx, const CssImage* im, f32 w, f32 h) {
    Paint p = paint_color((Color){0});
    f32 len = 1, x = len_resolve(im->px, w), y = len_resolve(im->py, h);
    if (im->nstops < 1)
        return p;
    p.repeat = im->repeat;
    if (im->kind == IMG_LINEAR) {
        f32 a = im->angle * (f32)M_PI / 180, dx = sinf(a), dy = -cosf(a);
        if (im->to_corner) {
            dx    = (f32)im->cx * h;
            dy    = (f32)im->cy * w;
            f32 l = hypotf(dx, dy);
            if (l > 0) {
                dx /= l;
                dy /= l;
            }
        }
        len    = fabsf(w * dx) + fabsf(h * dy);
        p.kind = PAINT_LINEAR;
        p.p0   = (Point){w / 2 - dx * len / 2, h / 2 - dy * len / 2};
        p.p1   = (Point){w / 2 + dx * len / 2, h / 2 + dy * len / 2};
    } else if (im->kind == IMG_RADIAL) {
        f32 l = fabsf(x), r = fabsf(w - x), t = fabsf(y), b = fabsf(h - y), rx, ry;
        bool closest = im->extent == 1 || im->extent == 2;
        if (im->extent == 4) {
            rx = len_resolve(im->rx, w);
            ry = len_resolve(im->ry, h);
        } else {
            rx          = closest ? MIN(l, r) : MAX(l, r);
            ry          = closest ? MIN(t, b) : MAX(t, b);
            bool corner = im->extent == 0 || im->extent == 2;
            if (im->shape)
                rx = ry = corner ? hypotf(rx, ry) : closest ? MIN(rx, ry) : MAX(rx, ry);
            else if (corner) {
                rx *= sqrtf(2);
                ry *= sqrtf(2);
            }
        }
        rx     = MAX(rx, 1e-3f);
        ry     = MAX(ry, 1e-3f);
        len    = rx;
        p.kind = PAINT_RADIAL;
        p.r1   = 1;
        p.xf   = (Mat){rx, 0, 0, ry, x, y};
    } else {
        p.kind = PAINT_CONIC;
        p.p0   = (Point){x, y};
        p.r0   = im->angle * (f32)M_PI / 180;
    }
    int n;
    p.stops  = stops_of(cx, im, len, &n);
    p.nstops = n;
    if (n == 1) {
        p.kind  = PAINT_COLOR;
        p.color = p.stops[0].c;
    }
    return p;
}

/**
 * Return the box a layer is placed in; the padding and content boxes are the fill box.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param box (u8)
 * @return (Rect)
 */
static Rect layer_box(Cx* cx, Element* e, const ComputedStyle* cs, u8 box) {
    return sv_ref_box(cx, e, cs, box == 6 ? 6 : box == 0 || box == 5 ? 5 : 4);
}

/**
 * Paint a mask layer that is an image, placed and repeated like a background.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param l (const BgLayer*)
 * @return (void)
 */
static void image_layer(Cx* cx, Element* e, const ComputedStyle* cs, const BgLayer* l) {
    Rect o = layer_box(cx, e, cs, l->origin), all = canvas_clip_bounds(cx->c),
         clip = l->clip == 7 ? all : rect_intersect(all, layer_box(cx, e, cs, l->clip));
    f32 nw = 0, nh = 0, w, h;
    bool url = l->img.kind == IMG_URL;
    if (rect_empty(o) || rect_empty(clip) || (url && !sv_image_size(cx, cs, l->img.url, &nw, &nh)))
        return;
    if (l->size_kw && url) {
        f32 kx = o.w / nw, ky = o.h / nh, k = l->size_kw == 1 ? MAX(kx, ky) : MIN(kx, ky);
        w = nw * k;
        h = nh * k;
    } else if (l->size_kw) {
        w = o.w;
        h = o.h;
    } else {
        bool aw = len_is_auto(l->size_w), ah = len_is_auto(l->size_h);
        w = aw ? url ? nw : o.w : len_resolve(l->size_w, o.w);
        h = ah ? url ? nh : o.h : len_resolve(l->size_h, o.h);
        if (url && aw && !ah)
            w = h * nw / nh;
        if (url && ah && !aw)
            h = w * nh / nw;
    }
    if (!(w > 0) || !(h > 0))
        return;
    if (l->repeat_x == 3)
        w = o.w / MAX(roundf(o.w / w), 1);
    if (l->repeat_y == 3)
        h = o.h / MAX(roundf(o.h / h), 1);
    f32 x = o.x + len_resolve(l->pos_x, o.w - w), y = o.y + len_resolve(l->pos_y, o.h - h), sx = w,
        sy  = h;
    bool tx = l->repeat_x == 0 || l->repeat_x == 3, ty = l->repeat_y == 0 || l->repeat_y == 3;
    if (l->repeat_x == 2) {
        f32 k = floorf(o.w / w);
        if (k >= 2) {
            tx = true;
            x  = o.x;
            sx = w + (o.w - k * w) / (k - 1);
        }
    }
    if (l->repeat_y == 2) {
        f32 k = floorf(o.h / h);
        if (k >= 2) {
            ty = true;
            y  = o.y;
            sy = h + (o.h - k * h) / (k - 1);
        }
    }
    Mat dev = mat_mul(cx->base, cx->m);
    f32 kx = hypotf(dev.a, dev.b), ky = hypotf(dev.c, dev.d), pw = CLAMP(roundf(sx * kx), 1, 4096),
        ph     = CLAMP(roundf(sy * ky), 1, 4096);
    Rect cover = {tx ? clip.x : x, ty ? clip.y : y, tx ? clip.w : w, ty ? clip.h : h};
    cover      = rect_intersect(cover, clip);
    Canvas* tc;
    Surface* s = rect_empty(cover) ? NULL : sv_offscreen(cx, (Rect){0, 0, pw, ph}, &tc);
    if (!s)
        return;
    canvas_set_transform(tc, (Mat){pw / sx, 0, 0, ph / sy, 0, 0});
    Paint p;
    if (url) {
        Surface* im = sv_image(cx, cs, l->img.url, w * kx, h * ky, &nw, &nh);
        if (im)
            canvas_draw_image(tc, im, (Rect){0, 0, (f32)im->w, (f32)im->h}, (Rect){0, 0, w, h},
                              true);
    } else {
        p = gradient(cx, &l->img, w, h);
        canvas_fill_rect(tc, (Rect){0, 0, w, h}, &p);
    }
    canvas_free(tc);
    surface_freeze(s);
    p = (Paint){.kind   = PAINT_IMAGE,
                .image  = s,
                .tile_x = tx,
                .tile_y = ty,
                .smooth = true,
                .xf     = {sx / pw, 0, 0, sy / ph, x, y}};
    canvas_fill_rect(cx->c, cover, &p);
    surface_free(s);
}

/**
 * Tell whether mask layer i of a box, an image, masks by luminance rather than by alpha.
 * @param cs (const ComputedStyle*)
 * @param i (int)
 * @return (bool)
 */
bool svg_mask_luminance(const ComputedStyle* cs, int i) {
    bool linear;
    return sv_mask_luminance(NULL, cs, i, NULL, &linear);
}

/**
 * Tell whether mask layer i masks by luminance; *linear: in linear light, as its mask says.
 * @param cx (Cx*)
 * @param cs (const ComputedStyle*)
 * @param i (int)
 * @param mask (Element*)
 * @param linear (bool*)
 * @return (bool)
 */
bool sv_mask_luminance(Cx* cx, const ComputedStyle* cs, int i, Element* mask, bool* linear) {
    const ComputedStyle* ms = mask ? style_of(cx->se, mask) : NULL;
    int mode                = cs->mask_mode;
    Str all                 = style_text(cs, PROP_mask_mode);
    if (all.n) {
        Str part[16];
        int n = 0;
        for (size_t a = 0, b = 0; b <= all.n && n < 16; b++)
            if (b == all.n || all.p[b] == ',') {
                part[n++] = str_trim(str_sub(all, a, b));
                a         = b + 1;
            }
        Str s = part[i % n];
        mode  = str_eq(s, S("alpha")) ? 1 : str_eq(s, S("luminance")) ? 2 : 0;
    }
    *linear = ms && str_eq(style_text(ms, PROP_color_interpolation), S("linearrgb"));
    return mode ? mode == 2 : ms && !str_eq(style_text(ms, PROP_mask_type), S("alpha"));
}

/**
 * Turn each pixel into its luminance as alpha; premultiplied colour has the alpha in it.
 * @param s (Surface*)
 * @return (void)
 */
void surface_luminance_to_alpha(Surface* s) {
    for (int y = 0; y < s->h; y++) {
        u32* p = s->px + (size_t)y * (size_t)s->stride;
        for (int x = 0; x < s->w; x++)
            p[x] = (u32)(0.2126f * (f32)(p[x] >> 16 & 255) + 0.7152f * (f32)(p[x] >> 8 & 255) +
                         0.0722f * (f32)(p[x] & 255) + 0.5f)
                   << 24;
    }
}

/**
 * Paint all mask layers of e as alpha, combined by mask-composite, on a canvas that covers dev.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param bbox (Rect)
 * @param dev (Rect)
 * @return (void)
 */
void sv_mask_layers(Cx* cx, Element* e, const ComputedStyle* cs, Rect bbox, Rect dev) {
    static const Blend op[] = {BLEND_SRC_OVER, BLEND_SRC_OUT, BLEND_SRC_IN, BLEND_XOR};
    bool first              = true;
    Mat user                = mat_mul(cx->base, cx->m);
    Rect all                = {0, 0, dev.w, dev.h};
    for (int i = cs->nmask; i-- > 0;) {
        const BgLayer* l = &cs->mask[i];
        if (!counts(cx, e, l))
            continue;
        Element* m              = sv_mask_element(cx, e, l);
        const ComputedStyle* ms = m ? style_of(cx->se, m) : NULL;
        bool linear, lum = sv_mask_luminance(cx, cs, i, m, &linear);
        Cx in = *cx;
        Canvas* c;
        Surface* s = sv_offscreen(&in, all, &c);
        if (!s)
            return;
        in.c = c;
        canvas_set_transform(c, user);
        if (ms)
            sv_mask_paint(&in, m, ms, bbox);
        else if (!m)
            image_layer(&in, e, cs, l);
        canvas_free(c);
        if (linear && lum)
            sv_convert(s, true);
        if (lum)
            surface_luminance_to_alpha(s);
        canvas_save(cx->c);
        canvas_set_transform(cx->c, MAT_ID);
        canvas_set_blend(cx->c, first ? BLEND_SRC_OVER : op[l->blend & 3]);
        canvas_draw_image(cx->c, s, all, all, false);
        canvas_restore(cx->c);
        surface_free(s);
        first = false;
    }
}
