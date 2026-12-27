#include "render.h"

/**
 * Read a matrix entry of a dictionary; the identity when it is missing.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @return (Mat)
 */
static Mat matrix_of(PdfFile* d, Obj o) {
    f32 m[6];
    if (pdf_numbers(d, pdf_get(d, o, "Matrix"), m, 6) < 6)
        return MAT_ID;
    return (Mat){m[0], m[1], m[2], m[3], m[4], m[5]};
}

/**
 * Read a rectangle entry with its corners put in order. False when it is missing.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param key (const char*)
 * @param r (Rect*)
 * @return (bool)
 */
bool pdf_rect(PdfFile* d, Obj o, const char* key, Rect* r) {
    f32 v[4];
    if (pdf_numbers(d, pdf_get(d, o, key), v, 4) < 4)
        return false;
    *r = (Rect){MIN(v[0], v[2]), MIN(v[1], v[3]), fabsf(v[2] - v[0]), fabsf(v[3] - v[1])};
    return true;
}

/**
 * Tell whether the default configuration switches a group off.
 * @param d (PdfFile*)
 * @param ref (Obj)
 * @return (bool)
 */
static bool group_off(PdfFile* d, Obj ref) {
    Obj props = pdf_get(d, pdf_get(d, d->trailer, "Root"), "OCProperties"),
        conf = pdf_get(d, props, "D"), off = pdf_get(d, conf, "OFF"), on = pdf_get(d, conf, "ON");
    if (ref.kind != PO_REF)
        return false;
    for (u32 i = 0; off.kind == PO_ARRAY && i < off.n; i++)
        if (off.v[i].kind == PO_REF && off.v[i].n == ref.n)
            return true;
    if (!obj_is(pdf_get(d, conf, "BaseState"), "OFF"))
        return false;
    for (u32 i = 0; on.kind == PO_ARRAY && i < on.n; i++)
        if (on.v[i].kind == PO_REF && on.v[i].n == ref.n)
            return false;
    return true;
}

/**
 * Tell whether an optional content group or membership says that its content does not show.
 * @param r (Render*)
 * @param oc (Obj)
 * @return (bool)
 */
bool content_hidden(Render* r, Obj oc) {
    PdfFile* d = r->d;
    Obj o      = pdf_resolve(d, oc);
    if (o.kind != PO_DICT)
        return false;
    if (!obj_is(pdf_get(d, o, "Type"), "OCMD"))
        return group_off(d, oc);
    Obj list = obj_raw(o, "OCGs"), all = pdf_resolve(d, list), policy = pdf_get(d, o, "P");
    if (all.kind != PO_ARRAY)
        return group_off(d, list);
    u32 off = 0;
    for (u32 i = 0; i < all.n; i++)
        off += group_off(d, all.v[i]);
    if (obj_is(policy, "AllOn"))
        return off > 0;
    if (obj_is(policy, "AnyOff"))
        return !off;
    if (obj_is(policy, "AllOff"))
        return off < all.n;
    return all.n && off == all.n;
}

/**
 * Tell whether resources have a graphics state that mixes colours with what is beneath.
 * @param d (PdfFile*)
 * @param resources (Obj)
 * @return (bool)
 */
static bool blends(PdfFile* d, Obj resources) {
    Obj all = pdf_get(d, resources, "ExtGState");
    for (u32 i = 0; all.kind == PO_DICT && i < all.n; i++) {
        Obj bm = pdf_get(d, all.v[2 * i + 1], "BM");
        if (bm.kind != PO_NULL && !obj_is(bm, "Normal") && !obj_is(bm, "Compatible"))
            return true;
    }
    return false;
}

/**
 * Start a form with another matrix in front of its own.
 * @param r (Render*)
 * @param form (Obj)
 * @param m (Mat)
 * @return (void)
 */
void draw_form(Render* r, Obj form, Mat m) {
    PdfFile* d = r->d;
    Rect box   = {0};
    if (form.kind != PO_STREAM || r->frames.n >= MAX_FRAMES || r->stack.n >= MAX_STATES)
        return;
    for (size_t i = 0; i < r->frames.n; i++)
        if (form.st->num && r->frames.p[i].num == form.st->num)
            return;
    Obj res = pdf_get(d, form, "Resources"), group = pdf_get(d, form, "Group");
    if (res.kind != PO_DICT)
        res = r->frames.n ? vec_last(&r->frames).resources : (Obj){0};
    GState* g  = &r->gs;
    bool layer = false, boxed = pdf_rect(d, form, "BBox", &box);
    vec_push(&r->stack, *g);
    g->mask_own = false;
    g->ctm      = mat_mul(g->ctm, mat_mul(m, matrix_of(d, form)));
    if (r->c) {
        canvas_save(r->c);
        state_ctm(r);
        if (boxed)
            canvas_clip_rect(r->c, box);
    }
    if (r->c && obj_is(pdf_get(d, group, "S"), "Transparency")) {
        Obj iso = pdf_get(d, group, "I"), ko = pdf_get(d, group, "K");
        layer =
            g->fill_alpha < 1 || g->blend != BLEND_SRC_OVER ||
            (((iso.kind == PO_BOOL && iso.b) || (ko.kind == PO_BOOL && ko.b)) && blends(d, res));
        if (layer) {
            canvas_push_layer(r->c, canvas_clip_bounds(r->c), g->fill_alpha, g->blend, NULL, 0);
            canvas_set_plain_text(r->c, true);
            g->masked = false;
        }
        g->fill_alpha = g->stroke_alpha = 1;
        g->blend                        = BLEND_SRC_OVER;
    }
    push_stream(r, form, res, layer);
}

/**
 * Tell by how much a picture of w times h can be made smaller for the place it goes to.
 * @param m (Mat)
 * @param w (int)
 * @param h (int)
 * @return (int)
 */
static int shrink_for(Mat m, int w, int h) {
    f32 dw = hypotf(m.a, m.b), dh = hypotf(m.c, m.d);
    if ((i64)w * h < 1 << 20 || !(dw > 0) || !(dh > 0))
        return 1;
    f32 by = MIN((f32)w / dw, (f32)h / dh);
    return by >= 64 ? 64 : by >= 2 ? (int)by : 1;
}

/**
 * Draw a decoded picture over the unit square of user space.
 * @param r (Render*)
 * @param s (const Surface*)
 * @return (void)
 */
static void place_image(Render* r, const Surface* s) {
    Mat m = mat_mul(r->gs.ctm, (Mat){1, 0, 0, -1, 0, 1});
    canvas_set_transform(r->c, m);
    state_ink(r, false);
    Rect unit = {0, 0, 1, 1}, snapped = canvas_snap(r->c, unit);
    canvas_draw_image(r->c, s, (Rect){0, 0, (f32)s->w, (f32)s->h},
                      rect_empty(snapped) ? unit : snapped, true);
}

/**
 * Paint a stencil with a pattern.
 * @param r (Render*)
 * @param s (const Surface*)
 * @return (void)
 */
static void pattern_stencil(Render* r, const Surface* s) {
    canvas_save(r->c);
    canvas_set_transform(r->c, mat_mul(r->gs.ctm, (Mat){1, 0, 0, -1, 0, 1}));
    canvas_push_layer(r->c, (Rect){0, 0, 1, 1}, 1, r->gs.blend, NULL, 0);
    pattern_fill(r, &r->gs.fill, false);
    canvas_pop_layer_masked(r->c, s, (Rect){0, 0, 1, 1}, false);
    canvas_restore(r->c);
}

/**
 * Tell whether a picture is a stencil.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @return (bool)
 */
static bool is_stencil(PdfFile* d, Obj o) {
    Obj a = pdf_get(d, o, "ImageMask"), b = pdf_get(d, o, "IM");
    return (a.kind == PO_BOOL && a.b) || (b.kind == PO_BOOL && b.b);
}

/**
 * Draw a picture object.
 * @param r (Render*)
 * @param o (Obj)
 * @return (void)
 */
static void draw_image(Render* r, Obj o) {
    PdfFile* d   = r->d;
    bool stencil = is_stencil(d, o), pattern = stencil && r->gs.fill.cs->kind == CS_PATTERN;
    int by     = shrink_for(r->gs.ctm, obj_int(pdf_get(d, o, "Width"), 0),
                            obj_int(pdf_get(d, o, "Height"), 0));
    Color fill = stencil && !pattern ? r->gs.fill.color : (Color){0, 0, 0, stencil};
    Surface* s = pdf_image(d, o, vec_last(&r->frames).resources, fill, by);
    if (s && pattern)
        pattern_stencil(r, s);
    else if (s)
        place_image(r, s);
}

/**
 * Draw a picture from the content stream itself.
 * @param r (Render*)
 * @param dict (Obj)
 * @param data (Str)
 * @return (void)
 */
void draw_inline_image(Render* r, Obj dict, Str data) {
    if (!r->c || r->hidden)
        return;
    Color fill = is_stencil(r->d, dict) ? r->gs.fill.color : (Color){0, 0, 0, 0};
    Surface* s = pdf_inline_image(r->d, dict, data, vec_last(&r->frames).resources, fill);
    if (s)
        place_image(r, s);
}

/**
 * Draw a form or a picture by its name (Do).
 * @param r (Render*)
 * @param name (Obj)
 * @return (void)
 */
void draw_xobject(Render* r, Obj name) {
    Obj o = pdf_resolve(r->d, resource(r, "XObject", name)), oc = obj_raw(o, "OC");
    Obj type = pdf_get(r->d, o, "Subtype");
    if (o.kind != PO_STREAM || r->hidden || (oc.kind != PO_NULL && content_hidden(r, oc)))
        return;
    if (obj_is(type, "Form"))
        draw_form(r, o, MAT_ID);
    else if (obj_is(type, "Image") && r->c)
        draw_image(r, o);
}

/**
 * Start drawing the normal appearance of an annotation (12.5.5).
 * @param r (Render*)
 * @param ref (Obj)
 * @return (void)
 */
void draw_annotation(Render* r, Obj ref) {
    PdfFile* d = r->d;
    Obj a = pdf_resolve(d, ref), changed = {0};
    Rect to, box                         = {0, 0, 1, 1};
    Obj ap = pdf_get(d, pdf_get(d, a, "AP"), "N"), type = pdf_get(d, a, "Subtype"),
        oc    = obj_raw(a, "OC");
    int flags = obj_int(pdf_get(d, a, "F"), 0);
    if (ap.kind == PO_DICT) {
        char z[128];
        Str state = obj_str(pdf_get(d, a, "AS"));
        snprintf(z, sizeof z, STR_FMT, STR_ARG(str_sub(state, 0, 120)));
        ap = pdf_get(d, ap, z);
    }
    if (ref.kind == PO_REF && obj_is(type, "Widget"))
        changed = field_look(d, a, ref.n);
    if (changed.kind != PO_NULL)
        ap = changed;
    if (ap.kind != PO_STREAM || flags & (2 | 32) || obj_is(type, "Popup") ||
        !pdf_rect(d, a, "Rect", &to) || (oc.kind != PO_NULL && content_hidden(r, oc)))
        return;
    pdf_rect(d, ap, "BBox", &box);
    Rect is = mat_rect(matrix_of(d, ap), box);
    f32 sx = is.w > 0 ? to.w / is.w : 1, sy = is.h > 0 ? to.h / is.h : 1;
    draw_form(r, ap, (Mat){sx, 0, 0, sy, to.x - is.x * sx, to.y - is.y * sy});
}

/**
 * Turn what was drawn into the alpha it means: brightness on a backdrop, or its own alpha.
 * @param d (PdfFile*)
 * @param s (Surface*)
 * @param luminosity (bool)
 * @param transfer (Obj)
 * @return (void)
 */
static void to_alpha(PdfFile* d, Surface* s, bool luminosity, Obj transfer) {
    Function* f = pdf_resolve(d, transfer).kind == PO_NAME ? NULL : function_new(d, transfer);
    u8 map[256];
    for (int i = 0; i < 256; i++) {
        f32 v = (f32)i / 255;
        if (f)
            function_eval(f, &v, 1, &v, 1);
        map[i] = (u8)lrintf(CLAMP(v, 0, 1) * 255);
    }
    function_free(f);
    size_t n = (size_t)s->stride * (size_t)s->h;
    for (size_t i = 0; i < n; i++) {
        u32 p    = s->px[i];
        u32 v    = luminosity
                       ? ((p >> 16 & 255) * 77 + (p >> 8 & 255) * 151 + (p & 255) * 28 + 128) >> 8
                       : p >> 24;
        s->px[i] = (u32)map[v] << 24;
    }
}

/**
 * Note the mask of the state from now on, null for none. The layer gets the blend mode.
 * @param r (Render*)
 * @param mask (Obj)
 * @return (void)
 */
static void mask_note(Render* r, Obj mask) {
    GState* g     = &r->gs;
    g->mask       = mask;
    g->mask_ctm   = g->ctm;
    g->mask_id    = ++r->masks;
    g->mask_blend = BLEND_SRC_OVER;
    if (mask.kind == PO_DICT) {
        g->mask_blend = g->blend;
        g->blend      = BLEND_SRC_OVER;
    }
}

/**
 * Open a layer for all that follows; it is masked when the state goes (gs with SMask).
 * @param r (Render*)
 * @param mask (Obj)
 * @return (void)
 */
void mask_open(Render* r, Obj mask) {
    if (r->depth >= MAX_CHILDREN)
        return;
    r->gs.mask_own = r->gs.masked = true;
    mask_note(r, mask);
    canvas_set_transform(r->c, MAT_ID);
    canvas_push_layer(r->c, canvas_clip_bounds(r->c), 1, r->gs.mask_blend, NULL, 0);
    canvas_set_plain_text(r->c, true);
}

/**
 * Draw the mask over an area of pixels.
 * @param r (Render*)
 * @param area (Rect)
 * @return (Surface*)
 */
static Surface* draw_mask(Render* r, Rect area) {
    PdfFile* d = r->d;
    Obj mask = r->gs.mask, form = pdf_get(d, mask, "G"), bc = pdf_get(d, mask, "BC");
    bool lum   = obj_is(pdf_get(d, mask, "S"), "Luminosity");
    Surface* s = surface_new((int)area.w, (int)area.h);
    if (!s)
        return NULL;
    Canvas* c = canvas_new(s);
    if (lum) {
        Color back = {0, 0, 0, 1};
        if (bc.kind == PO_ARRAY) {
            f32 v[MAX_COMPONENTS] = {0};
            ColorSpace* cs = cs_new(d, pdf_get(d, pdf_get(d, form, "Group"), "CS"), (Obj){0});
            pdf_numbers(d, bc, v, MAX_COMPONENTS);
            back = cs_color(cs, v);
            cs_free(cs);
        }
        canvas_clear(c, back);
    }
    Render* k = xmalloc(sizeof *k);
    render_child(r, k, c, (Rect){0, 0, area.w, area.h},
                 mat_mul((Mat){1, 0, 0, 1, -area.x, -area.y}, r->gs.mask_ctm));
    k->sink = NULL;
    draw_form(k, form, MAT_ID);
    render_run(k);
    render_done(k);
    free(k);
    canvas_free(c);
    to_alpha(d, s, lum, obj_raw(mask, "TR"));
    return s;
}

/**
 * Composite what was drawn since the mask was set; the layer goes on with the blend mode next.
 * @param r (Render*)
 * @param next (Blend)
 * @return (void)
 */
void mask_flush(Render* r, Blend next) {
    Rect area  = canvas_layer_drawn(r->c);
    bool any   = r->gs.mask.kind == PO_DICT && !rect_empty(area);
    Surface* s = any ? draw_mask(r, area) : NULL;
    canvas_flush_layer(r->c, s, area, next);
    surface_free(s);
}

/**
 * Set another mask, null for none, while the layer of an outer level is open.
 * @param r (Render*)
 * @param mask (Obj)
 * @return (void)
 */
void mask_change(Render* r, Obj mask) {
    mask_flush(r, mask.kind == PO_DICT ? r->gs.blend : BLEND_SRC_OVER);
    mask_note(r, mask);
}

/**
 * Mask and composite the layer that mask_open made.
 * @param r (Render*)
 * @return (void)
 */
void mask_close(Render* r) {
    r->gs.mask_own = r->gs.masked = false;
    if (!r->c)
        return;
    mask_flush(r, BLEND_SRC_OVER);
    canvas_pop_layer(r->c);
}

/**
 * Run the cell of a tiling pattern. ctm: from pattern space to the pixels of c.
 * @param r (Render*)
 * @param p (Obj)
 * @param ink (const Ink*)
 * @param c (Canvas*)
 * @param all (Rect)
 * @param ctm (Mat)
 * @param box (Rect)
 * @return (void)
 */
static void run_cell(Render* r, Obj p, const Ink* ink, Canvas* c, Rect all, Mat ctm, Rect box) {
    Render* k = xmalloc(sizeof *k);
    render_child(r, k, c, all, ctm);
    k->sink = NULL;
    if (obj_int(pdf_get(r->d, p, "PaintType"), 1) == 2) {
        ink_device(k, &k->gs.fill, 3);
        k->gs.fill.color = ink->color;
        k->gs.stroke     = k->gs.fill;
        k->colorless     = true;
    }
    state_save(k);
    state_ctm(k);
    canvas_clip_rect(c, box);
    push_stream(k, p, pdf_get(r->d, p, "Resources"), false);
    render_run(k);
    render_done(k);
    free(k);
}

/**
 * Fill the clip with copies of a cell drawn once to a surface.
 * @param r (Render*)
 * @param p (Obj)
 * @param ink (const Ink*)
 * @param m (Mat)
 * @param box (Rect)
 * @param sx (f32)
 * @param sy (f32)
 * @param alpha (f32)
 * @return (void)
 */
static void tile_surface(Render* r, Obj p, const Ink* ink, Mat m, Rect box, f32 sx, f32 sy,
                         f32 alpha) {
    f32 kx = hypotf(m.a, m.b), ky = hypotf(m.c, m.d);
    int w      = (int)CLAMP(ceilf(fabsf(sx) * kx - 0.01f), 1, 3000),
        h      = (int)CLAMP(ceilf(fabsf(sy) * ky - 0.01f), 1, 3000);
    Surface* s = surface_new(w, h);
    if (!s)
        return;
    Canvas* c = canvas_new(s);

    f32 px = (f32)w / fabsf(sx), py = (f32)h / fabsf(sy);
    int over_x = (int)CLAMP(ceilf(box.w / fabsf(sx)) - 1, 0, 3),
        over_y = (int)CLAMP(ceilf(box.h / fabsf(sy)) - 1, 0, 3);
    for (int j = 0; j <= over_y; j++)
        for (int i = 0; i <= over_x; i++) {
            Mat t = {px,
                     0,
                     0,
                     py,
                     -(box.x + (f32)i * fabsf(sx)) * px,
                     -(box.y + (f32)j * fabsf(sy)) * py};
            canvas_save(c);
            run_cell(r, p, ink, c, (Rect){0, 0, (f32)w, (f32)h}, t, box);
            canvas_restore(c);
        }
    canvas_free(c);
    Paint paint = {.kind   = PAINT_IMAGE,
                   .color  = {1, 1, 1, 1},
                   .image  = s,
                   .tile_x = true,
                   .tile_y = true,
                   .smooth = true,
                   .xf     = {1 / px, 0, 0, 1 / py, box.x, box.y}};
    canvas_set_transform(r->c, m);
    canvas_set_alpha(r->c, alpha);
    canvas_set_blend(r->c, r->gs.blend);
    canvas_fill_rect(r->c, canvas_clip_bounds(r->c), &paint);
    surface_free(s);
}

/**
 * Fill the clip with a tiling pattern: a few cells are drawn as they are, many from a surface.
 * @param r (Render*)
 * @param p (Obj)
 * @param ink (const Ink*)
 * @param m (Mat)
 * @param alpha (f32)
 * @return (void)
 */
static void tiling_fill(Render* r, Obj p, const Ink* ink, Mat m, f32 alpha) {
    PdfFile* d = r->d;
    Rect box;
    f32 sx = (f32)obj_num(pdf_get(d, p, "XStep"), 0), sy = (f32)obj_num(pdf_get(d, p, "YStep"), 0);
    if (r->depth >= MAX_CHILDREN || !pdf_rect(d, p, "BBox", &box) || rect_empty(box))
        return;
    sx = fabsf(sx) > 1e-4f ? fabsf(sx) : box.w;
    sy = fabsf(sy) > 1e-4f ? fabsf(sy) : box.h;
    canvas_set_transform(r->c, m);
    Rect clip = canvas_clip_bounds(r->c);
    if (rect_empty(clip))
        return;
    f64 x0 = floor((clip.x - box.x - box.w) / sx) + 1, x1 = ceil((clip.x + clip.w - box.x) / sx),
        y0 = floor((clip.y - box.y - box.h) / sy) + 1, y1 = ceil((clip.y + clip.h - box.y) / sy);
    if ((x1 - x0) * (y1 - y0) > 9 || alpha < 1 || r->gs.blend != BLEND_SRC_OVER) {
        tile_surface(r, p, ink, m, box, sx, sy, alpha);
        return;
    }
    for (int j = (int)y0; j < (int)y1; j++)
        for (int i = (int)x0; i < (int)x1; i++) {
            canvas_save(r->c);
            run_cell(r, p, ink, r->c, r->all,
                     mat_mul(m, (Mat){1, 0, 0, 1, (f32)i * sx, (f32)j * sy}), box);
            canvas_restore(r->c);
        }
}

/**
 * Return the matrix that patterns start from: that of the page, or of the form they are in.
 * @param r (const Render*)
 * @return (Mat)
 */
static Mat pattern_base(const Render* r) {
    return r->frames.n ? vec_last(&r->frames).ctm : r->gs.ctm;
}

/**
 * Fill the clip with the pattern of an ink.
 * @param r (Render*)
 * @param ink (const Ink*)
 * @param stroke (bool)
 * @return (void)
 */
void pattern_fill(Render* r, const Ink* ink, bool stroke) {
    PdfFile* d = r->d;
    Obj p      = ink->pattern;
    f32 alpha  = stroke ? r->gs.stroke_alpha : r->gs.fill_alpha;
    Mat m      = mat_mul(pattern_base(r), matrix_of(d, p));
    if (p.kind == PO_STREAM) {
        tiling_fill(r, p, ink, m, alpha);
        return;
    }
    if (p.kind != PO_DICT)
        return;
    canvas_save(r->c);
    canvas_set_transform(r->c, m);
    state_ink(r, stroke);
    shade_fill(d, r->c, pdf_get(d, p, "Shading"), vec_last(&r->frames).resources, MAT_ID, 1, true);
    canvas_restore(r->c);
}
