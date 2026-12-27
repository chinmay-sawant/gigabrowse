#include "render.h"

#define ARENA_LIMIT (256u << 10)

/**
 * Return the matrix from default user space to points from the top left of the turned page.
 * @param p (const PdfPage*)
 * @return (Mat)
 */
Mat page_matrix(const PdfPage* p) {
    f32 x0 = p->box.x, y0 = p->box.y, x1 = x0 + p->box.w, y1 = y0 + p->box.h, u = p->unit;
    Mat m = p->rotate == 90    ? (Mat){0, 1, 1, 0, -y0, -x0}
            : p->rotate == 180 ? (Mat){-1, 0, 0, 1, x1, -y0}
            : p->rotate == 270 ? (Mat){0, -1, -1, 0, y1, x1}
                               : (Mat){1, 0, 0, -1, -x0, y1};
    return mat_mul((Mat){u, 0, 0, u, 0, 0}, m);
}

/**
 * Give the canvas the matrix of the state.
 * @param r (Render*)
 * @return (void)
 */
void state_ctm(Render* r) {
    if (r->c)
        canvas_set_transform(r->c, r->gs.ctm);
}

/**
 * Give the canvas the alpha and the blend mode of the state.
 * @param r (Render*)
 * @param stroke (bool)
 * @return (void)
 */
void state_ink(Render* r, bool stroke) {
    canvas_set_alpha(r->c, stroke ? r->gs.stroke_alpha : r->gs.fill_alpha);
    canvas_set_blend(r->c, r->gs.blend);
}

/**
 * Save the state (q).
 * @param r (Render*)
 * @return (void)
 */
void state_save(Render* r) {
    if (r->stack.n >= MAX_STATES)
        return;
    vec_push(&r->stack, r->gs);
    r->gs.mask_own = false;
    if (r->c)
        canvas_save(r->c);
}

/**
 * Take the state saved last. What was drawn with a mask that was set since is masked now.
 * @param r (Render*)
 * @return (void)
 */
static void state_back(Render* r) {
    const GState* was = &vec_last(&r->stack);
    if (r->c && r->gs.masked && was->masked && r->gs.mask_id != was->mask_id)
        mask_flush(r, was->mask_blend);
    r->gs = vec_pop(&r->stack);
    if (r->c)
        canvas_restore(r->c);
}

/**
 * Go back to the state saved last (Q), closing the soft mask that was opened since.
 * @param r (Render*)
 * @return (void)
 */
void state_restore(Render* r) {
    size_t base = r->frames.n ? vec_last(&r->frames).base : 0;
    if (r->stack.n <= base)
        return;
    if (r->gs.mask_own)
        mask_close(r);
    state_back(r);
}

/**
 * Work out the colour of an ink after its numbers changed.
 * @param ink (Ink*)
 * @return (void)
 */
void ink_update(Ink* ink) {
    if (ink->cs->kind != CS_PATTERN)
        ink->color = cs_color(ink->cs, ink->c);
    else if (ink->cs->base)
        ink->color = cs_color(ink->cs->base, ink->c);
}

/**
 * Keep a colour space until the renderer goes.
 * @param r (Render*)
 * @param cs (ColorSpace*)
 * @return (ColorSpace*)
 */
static ColorSpace* keep_space(Render* r, ColorSpace* cs) {
    vec_push(&r->spaces, cs);
    return cs;
}

/**
 * Choose the device space of n components, black.
 * @param r (Render*)
 * @param ink (Ink*)
 * @param n (int)
 * @return (void)
 */
void ink_device(Render* r, Ink* ink, int n) {
    CsKind want = n == 4 ? CS_CMYK : n == 3 ? CS_RGB : CS_GRAY;
    if (!ink->cs || ink->cs->kind != want)
        ink->cs = keep_space(r, cs_device(n));
    ink->pattern = (Obj){0};
}

/**
 * Choose a colour space by name or object, in its first colour.
 * @param r (Render*)
 * @param ink (Ink*)
 * @param o (Obj)
 * @return (void)
 */
void set_space(Render* r, Ink* ink, Obj o) {
    if (r->spaces.n > 65536)
        return;
    ink->cs      = keep_space(r, cs_new(r->d, o, vec_last(&r->frames).resources));
    ink->pattern = (Obj){0};
    cs_initial(ink->cs, ink->c);
    ink_update(ink);
}

/**
 * Look up a named resource of the running stream; null when it is missing.
 * @param r (Render*)
 * @param kind (const char*)
 * @param name (Obj)
 * @return (Obj)
 */
Obj resource(Render* r, const char* kind, Obj name) {
    char z[256];
    Str s = obj_str(name);
    if (!r->frames.n || !s.n || s.n >= sizeof z)
        return (Obj){0};
    memcpy(z, s.p, s.n);
    z[s.n] = 0;
    return obj_raw(pdf_get(r->d, vec_last(&r->frames).resources, kind), z);
}

/**
 * Get a renderer ready. all: the pixels that it may touch.
 * @param r (Render*)
 * @param d (PdfFile*)
 * @param c (Canvas*)
 * @param all (Rect)
 * @param ctm (Mat)
 * @return (void)
 */
void render_init(Render* r, PdfFile* d, Canvas* c, Rect all, Mat ctm) {
    *r    = (Render){.d = d, .c = c, .all = all, .tm = MAT_ID, .tlm = MAT_ID};
    r->gs = (GState){
        .ctm = ctm, .fill_alpha = 1, .stroke_alpha = 1, .width = 1, .miter = 10, .scale = 1};
    ink_device(r, &r->gs.fill, 1);
    ink_device(r, &r->gs.stroke, 1);
    ink_update(&r->gs.fill);
    ink_update(&r->gs.stroke);
    if (c)
        canvas_set_plain_text(c, true);
}

/**
 * Get a renderer ready for a stream inside another: a pattern, a mask, a glyph.
 * @param parent (Render*)
 * @param r (Render*)
 * @param c (Canvas*)
 * @param all (Rect)
 * @param ctm (Mat)
 * @return (void)
 */
void render_child(Render* parent, Render* r, Canvas* c, Rect all, Mat ctm) {
    render_init(r, parent->d, c, all, ctm);
    r->depth   = parent->depth + 1;
    r->sink    = parent->sink;
    r->sink_ud = parent->sink_ud;
}

/**
 * Undo what a frame left open and drop it.
 * @param r (Render*)
 * @return (void)
 */
static void pop_frame(Render* r) {
    while (r->stack.n > vec_last(&r->frames).base)
        state_restore(r);
    if (r->gs.mask_own)
        mask_close(r);
    Frame f = vec_pop(&r->frames);
    buf_free(&f.data);
    if (f.layer && r->c)
        canvas_pop_layer(r->c);
    if (r->stack.n)
        state_back(r);
}

/**
 * Free what a renderer holds; its canvas belongs to who made it.
 * @param r (Render*)
 * @return (void)
 */
void render_done(Render* r) {
    while (r->frames.n)
        pop_frame(r);
    vec_free(&r->frames);
    vec_free(&r->stack);
    vec_free(&r->marks);
    for (size_t i = 0; i < r->spaces.n; i++)
        cs_free(r->spaces.p[i]);
    vec_free(&r->spaces);
    path_free(&r->path);
    path_free(&r->text_clip);
    arena_free(&r->mem);
}

/**
 * Start running a stream: the caller has saved the state for it. layer: see Frame.
 * @param r (Render*)
 * @param stream (Obj)
 * @param resources (Obj)
 * @param layer (bool)
 * @return (bool)
 */
bool push_stream(Render* r, Obj stream, Obj resources, bool layer) {
    Frame f = {.resources = resources, .base = r->stack.n, .ctm = r->gs.ctm, .layer = layer};
    if (stream.kind == PO_STREAM) {
        f.num = stream.st->num;
        pdf_decode(r->d, stream, &f.data);
    }
    vec_push(&r->frames, f);
    return true;
}

/**
 * Return an operand as a number; 0 when it is missing.
 * @param r (const Render*)
 * @param i (int)
 * @return (f32)
 */
static f32 num(const Render* r, int i) { return i < r->nargs ? (f32)obj_num(r->arg[i], 0) : 0; }

/**
 * Return the last operand, or null.
 * @param r (const Render*)
 * @return (Obj)
 */
static Obj last(const Render* r) { return r->nargs ? r->arg[r->nargs - 1] : (Obj){0}; }

/**
 * Return a matrix from six operands.
 * @param r (const Render*)
 * @return (Mat)
 */
static Mat matrix(const Render* r) {
    return (Mat){num(r, 0), num(r, 1), num(r, 2), num(r, 3), num(r, 4), num(r, 5)};
}

/**
 * Find the blend mode of a name.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @return (Blend)
 */
static Blend blend_of(PdfFile* d, Obj o) {
    static const char* const modes[] = {"Multiply",   "Screen",     "Overlay",   "Darken",
                                        "Lighten",    "ColorDodge", "ColorBurn", "HardLight",
                                        "SoftLight",  "Difference", "Exclusion", "Hue",
                                        "Saturation", "Color",      "Luminosity"};
    if (o.kind == PO_ARRAY)
        o = pdf_at(d, o, 0);
    for (size_t i = 0; i < ARRAY_LEN(modes); i++)
        if (obj_is(o, modes[i]))
            return (Blend)(BLEND_MULTIPLY + i);
    return BLEND_SRC_OVER;
}

/**
 * Set the dash pattern from an array and a phase.
 * @param r (Render*)
 * @param a (Obj)
 * @param phase (f32)
 * @return (void)
 */
static void set_dash(Render* r, Obj a, f32 phase) {
    GState* g   = &r->gs;
    f32 sum     = 0;
    g->ndash    = pdf_numbers(r->d, a, g->dash, ARRAY_LEN(g->dash));
    g->dash_off = phase;
    for (int i = 0; i < g->ndash; i++) {
        g->dash[i] = MAX(g->dash[i], 0);
        sum += g->dash[i];
    }
    if (!(sum > 0))
        g->ndash = 0;
}

/**
 * Take the entries of a graphics state dictionary (gs).
 * @param r (Render*)
 * @param o (Obj)
 * @return (void)
 */
static void set_gstate(Render* r, Obj o) {
    PdfFile* d = r->d;
    GState* g  = &r->gs;
    o          = pdf_resolve(d, o);
    if (o.kind != PO_DICT)
        return;
    g->width        = (f32)obj_num(pdf_get(d, o, "LW"), g->width);
    g->miter        = (f32)obj_num(pdf_get(d, o, "ML"), g->miter);
    g->cap          = (u8)(obj_int(pdf_get(d, o, "LC"), g->cap) & 3);
    g->join         = (u8)(obj_int(pdf_get(d, o, "LJ"), g->join) & 3);
    g->fill_alpha   = CLAMP((f32)obj_num(pdf_get(d, o, "ca"), g->fill_alpha), 0, 1);
    g->stroke_alpha = CLAMP((f32)obj_num(pdf_get(d, o, "CA"), g->stroke_alpha), 0, 1);
    Obj dash = pdf_get(d, o, "D"), font = pdf_get(d, o, "Font"), bm = pdf_get(d, o, "BM"),
        mask = pdf_get(d, o, "SMask");
    if (dash.kind == PO_ARRAY)
        set_dash(r, pdf_at(d, dash, 0), (f32)obj_num(pdf_at(d, dash, 1), 0));
    if (font.kind == PO_ARRAY && font.n > 1) {
        g->font = pdf_font(d, font.v[0]);
        g->size = (f32)obj_num(pdf_at(d, font, 1), 1);
    }
    if (bm.kind != PO_NULL)
        g->blend = blend_of(d, bm);
    if (mask.kind == PO_NULL || !r->c)
        return;
    if (g->mask_own) {
        mask_close(r);
        if (bm.kind == PO_NULL)
            g->blend = g->mask_blend;
    } else if (g->masked) {
        if (bm.kind == PO_NULL && g->mask.kind == PO_DICT)
            g->blend = g->mask_blend;
        mask_change(r, mask.kind == PO_DICT ? mask : (Obj){0});
        return;
    }
    if (mask.kind == PO_DICT)
        mask_open(r, mask);
}

/**
 * Set a colour from the operands (sc, scn and their capitals).
 * @param r (Render*)
 * @param ink (Ink*)
 * @return (void)
 */
static void set_color(Render* r, Ink* ink) {
    if (r->colorless)
        return;
    Obj name = last(r);
    if (name.kind == PO_NAME) {
        ink->pattern = pdf_resolve(r->d, resource(r, "Pattern", name));
        if (ink->cs->kind != CS_PATTERN)
            set_space(r, ink, obj_name("Pattern"));
        ink->pattern = pdf_resolve(r->d, resource(r, "Pattern", name));
    }
    for (int i = 0; i < r->nargs && i < MAX_COMPONENTS; i++)
        ink->c[i] = num(r, i);
    ink_update(ink);
}

/**
 * Set a colour of a device space (g, rg, k and their capitals).
 * @param r (Render*)
 * @param ink (Ink*)
 * @param n (int)
 * @return (void)
 */
static void set_device(Render* r, Ink* ink, int n) {
    if (r->colorless)
        return;
    ink_device(r, ink, n);
    for (int i = 0; i < n; i++)
        ink->c[i] = num(r, i);
    ink_update(ink);
}

/**
 * Start the next line of text at an offset.
 * @param r (Render*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
static void next_line(Render* r, f32 x, f32 y) {
    r->tlm = mat_mul(r->tlm, (Mat){1, 0, 0, 1, x, y});
    r->tm  = r->tlm;
}

/**
 * Begin or end marked content; parts that belong to a hidden layer are not drawn.
 * @param r (Render*)
 * @param begin (bool)
 * @param with_props (bool)
 * @return (void)
 */
static void mark(Render* r, bool begin, bool with_props) {
    if (!begin) {
        if (r->marks.n)
            r->hidden -= vec_pop(&r->marks);
        return;
    }
    bool hide = false;
    if (with_props && r->nargs >= 2 && obj_is(r->arg[0], "OC"))
        hide = content_hidden(r, resource(r, "Properties", r->arg[1]));
    if (r->marks.n < 4096) {
        vec_push(&r->marks, hide);
        r->hidden += hide;
    }
}

typedef enum {
    OP_PATH,
    OP_SAVE,
    OP_RESTORE,
    OP_CM,
    OP_WIDTH,
    OP_CAP,
    OP_JOIN,
    OP_MITER,
    OP_DASH,
    OP_GS,
    OP_FILL_SPACE,
    OP_STROKE_SPACE,
    OP_FILL_COLOR,
    OP_STROKE_COLOR,
    OP_FILL_GRAY,
    OP_STROKE_GRAY,
    OP_FILL_RGB,
    OP_STROKE_RGB,
    OP_FILL_CMYK,
    OP_STROKE_CMYK,
    OP_SHADE,
    OP_DO,
    OP_BT,
    OP_ET,
    OP_CHAR_SPACE,
    OP_WORD_SPACE,
    OP_SCALE,
    OP_LEADING,
    OP_FONT,
    OP_MODE,
    OP_RISE,
    OP_TD,
    OP_TD_LEADING,
    OP_TM,
    OP_NEXT,
    OP_SHOW,
    OP_SHOW_ARRAY,
    OP_SHOW_NEXT,
    OP_SHOW_SPACED,
    OP_D1,
    OP_BMC,
    OP_BDC,
    OP_EMC,
    OP_INLINE,
    OP_NONE
} OpKind;

static const struct {
    char name[4];
    u8 op;
} operators[] = {
    // clang-format off
    {"m",OP_PATH},{"l",OP_PATH},{"c",OP_PATH},{"v",OP_PATH},{"y",OP_PATH},{"h",OP_PATH},{"re",OP_PATH},{"f",OP_PATH},{"F",OP_PATH},{"f*",OP_PATH},
    {"S",OP_PATH},{"s",OP_PATH},{"B",OP_PATH},{"B*",OP_PATH},{"b",OP_PATH},{"b*",OP_PATH},{"n",OP_PATH},{"W",OP_PATH},{"W*",OP_PATH},
    {"q",OP_SAVE},{"Q",OP_RESTORE},{"cm",OP_CM},{"w",OP_WIDTH},{"J",OP_CAP},{"j",OP_JOIN},{"M",OP_MITER},{"d",OP_DASH},{"gs",OP_GS},
    {"cs",OP_FILL_SPACE},{"CS",OP_STROKE_SPACE},{"sc",OP_FILL_COLOR},{"scn",OP_FILL_COLOR},{"SC",OP_STROKE_COLOR},{"SCN",OP_STROKE_COLOR},
    {"g",OP_FILL_GRAY},{"G",OP_STROKE_GRAY},{"rg",OP_FILL_RGB},{"RG",OP_STROKE_RGB},{"k",OP_FILL_CMYK},{"K",OP_STROKE_CMYK},{"sh",OP_SHADE},{"Do",OP_DO},
    {"BT",OP_BT},{"ET",OP_ET},{"Tc",OP_CHAR_SPACE},{"Tw",OP_WORD_SPACE},{"Tz",OP_SCALE},{"TL",OP_LEADING},{"Tf",OP_FONT},{"Tr",OP_MODE},{"Ts",OP_RISE},
    {"Td",OP_TD},{"TD",OP_TD_LEADING},{"Tm",OP_TM},{"T*",OP_NEXT},{"Tj",OP_SHOW},{"TJ",OP_SHOW_ARRAY},{"'",OP_SHOW_NEXT},{"\"",OP_SHOW_SPACED},
    {"d1",OP_D1},{"BMC",OP_BMC},{"BDC",OP_BDC},{"EMC",OP_EMC},{"BI",OP_INLINE},
    // clang-format on
};

/**
 * Do an operator of the text state or one that shows text.
 * @param r (Render*)
 * @param op (OpKind)
 * @return (void)
 */
static void text_op(Render* r, OpKind op) {
    GState* g = &r->gs;
    switch (op) {
    case OP_BT:
        r->tm = r->tlm = MAT_ID;
        break;
    case OP_ET:
        text_end(r);
        break;
    case OP_CHAR_SPACE:
        g->char_space = num(r, 0);
        break;
    case OP_WORD_SPACE:
        g->word_space = num(r, 0);
        break;
    case OP_SCALE:
        g->scale = num(r, 0) / 100;
        break;
    case OP_LEADING:
        g->leading = num(r, 0);
        break;
    case OP_FONT:
        if (r->nargs >= 2) {
            g->font = pdf_font(r->d, resource(r, "Font", r->arg[0]));
            g->size = num(r, 1);
        }
        break;
    case OP_MODE:
        g->mode = CLAMP(num(r, 0), 0, 7);
        break;
    case OP_RISE:
        g->rise = num(r, 0);
        break;
    case OP_TD_LEADING:
        g->leading = -num(r, 1);
        next_line(r, num(r, 0), num(r, 1));
        break;
    case OP_TD:
        next_line(r, num(r, 0), num(r, 1));
        break;
    case OP_TM:
        r->tm = r->tlm = matrix(r);
        break;
    case OP_SHOW_SPACED:
        g->word_space = num(r, 0);
        g->char_space = num(r, 1);
        next_line(r, 0, -g->leading);
        show_string(r, obj_str(last(r)));
        break;
    case OP_SHOW_NEXT:
        next_line(r, 0, -g->leading);
        show_string(r, obj_str(last(r)));
        break;
    case OP_NEXT:
        next_line(r, 0, -g->leading);
        break;
    case OP_SHOW:
        show_string(r, obj_str(last(r)));
        break;
    default:
        show_array(r, last(r));
    }
}

/**
 * Do an operator that sets a colour.
 * @param r (Render*)
 * @param op (OpKind)
 * @return (void)
 */
static void color_op(Render* r, OpKind op) {
    GState* g = &r->gs;
    Ink* ink  = (op - OP_FILL_SPACE) & 1 ? &g->stroke : &g->fill;
    switch (op) {
    case OP_FILL_SPACE:
    case OP_STROKE_SPACE:
        if (!r->colorless)
            set_space(r, ink, last(r));
        break;
    case OP_FILL_COLOR:
    case OP_STROKE_COLOR:
        set_color(r, ink);
        break;
    case OP_FILL_GRAY:
    case OP_STROKE_GRAY:
        set_device(r, ink, 1);
        break;
    case OP_FILL_RGB:
    case OP_STROKE_RGB:
        set_device(r, ink, 3);
        break;
    default:
        set_device(r, ink, 4);
    }
}

/**
 * Fill the clip with a shading (sh).
 * @param r (Render*)
 * @return (void)
 */
static void shade_op(Render* r) {
    Obj sh = pdf_resolve(r->d, resource(r, "Shading", last(r)));
    if (!r->c || r->hidden)
        return;
    state_ctm(r);
    state_ink(r, false);
    shade_fill(r->d, r->c, sh, vec_last(&r->frames).resources, MAT_ID, 1, false);
}

/**
 * Do an operator of the graphics state, or one of the few others.
 * @param r (Render*)
 * @param op (OpKind)
 * @return (void)
 */
static void state_op(Render* r, OpKind op) {
    GState* g = &r->gs;
    switch (op) {
    case OP_SAVE:
        state_save(r);
        break;
    case OP_RESTORE:
        state_restore(r);
        break;
    case OP_CM:
        g->ctm = mat_mul(g->ctm, matrix(r));
        break;
    case OP_WIDTH:
        g->width = fabsf(num(r, 0));
        break;
    case OP_CAP:
        g->cap = (u8)CLAMP(num(r, 0), 0, 2);
        break;
    case OP_JOIN:
        g->join = (u8)CLAMP(num(r, 0), 0, 2);
        break;
    case OP_MITER:
        g->miter = MAX(num(r, 0), 1);
        break;
    case OP_DASH:
        set_dash(r, r->nargs ? r->arg[0] : (Obj){0}, num(r, 1));
        break;
    case OP_GS:
        set_gstate(r, resource(r, "ExtGState", last(r)));
        break;
    case OP_SHADE:
        shade_op(r);
        break;
    case OP_DO:
        draw_xobject(r, last(r));
        break;
    case OP_D1:
        r->colorless = r->depth > 0;
        break;
    case OP_BMC:
    case OP_BDC:
        mark(r, true, op == OP_BDC);
        break;
    case OP_EMC:
        mark(r, false, false);
        break;
    default:
        break;
    }
}

/**
 * Tell whether "EI" at i ends a picture: space before, and what follows looks like operators.
 * @param s (Str)
 * @param i (size_t)
 * @return (bool)
 */
static bool ends_image(Str s, size_t i) {
    if (i + 2 > s.n || s.p[i] != 'E' || s.p[i + 1] != 'I' || (i && !ch_ws(s.p[i - 1])))
        return false;
    if (i + 2 < s.n && !ch_ws(s.p[i + 2]))
        return false;
    for (size_t k = i + 2; k < s.n && k < i + 16; k++)
        if (((u8)s.p[k] < 32 && !ch_ws(s.p[k])) || (u8)s.p[k] > 126)
            return false;
    return true;
}

/**
 * Read and draw a picture that stands in the stream (BI).
 * @param r (Render*)
 * @param l (Lexer*)
 * @return (void)
 */
static void inline_image(Render* r, Lexer* l) {
    VEC(Obj) v = {0};
    for (;;) {
        Obj o = parse(l, false);
        if (o.kind == PO_END || obj_is(o, "ID"))
            break;
        if (v.n < 64)
            vec_push(&v, o);
    }
    if (l->p < l->end)
        l->p++;
    Str rest   = str_n((const char*)l->p, (size_t)(l->end - l->p));
    size_t end = 0;
    while (end < rest.n && !ends_image(rest, end))
        end++;
    Obj dict = {.kind = PO_DICT, .n = (u32)(v.n / 2), .v = v.p};
    draw_inline_image(r, dict, str_sub(rest, 0, end));
    l->p += MIN(end + 2, rest.n);
    vec_free(&v);
}

/**
 * Do an operator by its name; unknown ones are skipped.
 * @param r (Render*)
 * @param word (Obj)
 * @param l (Lexer*)
 * @return (void)
 */
static void run_operator(Render* r, Obj word, Lexer* l) {
    size_t i = 0;
    Str name = obj_str(word);
    while (i < ARRAY_LEN(operators) && !str_eq(name, str_c(operators[i].name)))
        i++;
    if (i == ARRAY_LEN(operators))
        return;
    OpKind op = operators[i].op;
    if (op == OP_PATH)
        path_op(r, operators[i].name);
    else if (op == OP_INLINE)
        inline_image(r, l);
    else if (op >= OP_BT && op <= OP_SHOW_SPACED)
        text_op(r, op);
    else if (op >= OP_FILL_SPACE && op <= OP_STROKE_CMYK)
        color_op(r, op);
    else
        state_op(r, op);
}

/**
 * Run the newest frame up to its next operator; false when it has ended.
 * @param r (Render*)
 * @return (bool)
 */
static bool run_one(Render* r) {
    size_t at   = r->frames.n - 1;
    Frame* f    = &r->frames.p[at];
    const u8* p = (const u8*)f->data.p;
    Lexer l     = {.p = p + f->at, .end = p + f->data.n, .mem = &r->mem};
    for (;;) {
        Obj o = parse(&l, false);
        if (o.kind == PO_END)
            return false;
        if (o.kind != PO_WORD) {
            if (r->nargs == MAX_ARGS) {
                memmove(r->arg, r->arg + 1, (MAX_ARGS - 1) * sizeof *r->arg);
                r->nargs--;
            }
            r->arg[r->nargs++] = o;
            continue;
        }
        f->at = (size_t)(l.p - p);
        run_operator(r, o, &l);
        r->frames.p[at].at = (size_t)(l.p - p);
        r->nargs           = 0;
        if (r->mem.total > ARENA_LIMIT)
            arena_free(&r->mem);
        return true;
    }
}

/**
 * Run until all frames are done or the time is up; true when done.
 * @param r (Render*)
 * @param stop (f64)
 * @return (bool)
 */
static bool run_until(Render* r, f64 stop) {
    for (u32 i = 0; r->frames.n; i++) {
        if (!(i & 15) && now_ms() > stop)
            return false;
        if (!run_one(r))
            pop_frame(r);
    }
    return true;
}

/**
 * Run a child to its end, or to the limit of the page.
 * @param r (Render*)
 * @return (void)
 */
void render_run(Render* r) { run_until(r, r->d->deadline > 0 ? r->d->deadline : INFINITY); }

/**
 * Start on the streams of a page, joined with white space.
 * @param r (Render*)
 * @return (void)
 */
static void start_page(Render* r) {
    const PdfPage* p = &r->d->pages.p[r->page];
    Obj c            = pdf_get(r->d, p->dict, "Contents");
    Frame f          = {.resources = p->resources, .ctm = r->gs.ctm};
    state_save(r);
    if (c.kind == PO_STREAM)
        pdf_decode(r->d, c, &f.data);
    for (u32 i = 0; c.kind == PO_ARRAY && i < c.n && f.data.n < MAX_STREAM; i++) {
        pdf_decode(r->d, pdf_at(r->d, c, i), &f.data);
        buf_putc(&f.data, '\n');
    }
    f.base = r->stack.n;
    vec_push(&r->frames, f);
}

/**
 * Start on the next annotation; false when there are no more.
 * @param r (Render*)
 * @return (bool)
 */
static bool next_annotation(Render* r) {
    Obj annots = pdf_get(r->d, r->d->pages.p[r->page].dict, "Annots");
    if (annots.kind != PO_ARRAY || r->next_annot >= annots.n)
        return false;
    draw_annotation(r, annots.v[r->next_annot++]);
    return true;
}

/**
 * Start drawing a page; see pdfread.h.
 * @param d (PdfFile*)
 * @param page (int)
 * @param m (Mat)
 * @param target (Surface*)
 * @return (PdfRender*)
 */
PdfRender* pdf_render_new(PdfFile* d, int page, Mat m, Surface* target) {
    if (d->away) {
        Render* away = xcalloc(1, sizeof *away);
        away->d      = d;
        away->there  = d->away->draw(d->there, page, m, target);
        return away;
    }
    Render* r = xmalloc(sizeof *r);
    Canvas* c = canvas_new(target);
    Rect all  = {0, 0, (f32)target->w, (f32)target->h};
    Mat ctm   = m;
    if (page >= 0 && (size_t)page < d->pages.n)
        ctm = mat_mul(m, page_matrix(&d->pages.p[page]));
    render_init(r, d, c, all, ctm);
    r->target = target;
    r->page   = page;
    return r;
}

/**
 * Go on with a page for some time; true when it is finished.
 * @param r (PdfRender*)
 * @param max_ms (f64)
 * @return (bool)
 */
bool pdf_render_step(PdfRender* r, f64 max_ms) {
    if (r->d->away)
        return r->d->away->draw_step(r->there, max_ms);
    f64 t0 = now_ms();
    if (r->page < 0 || (size_t)r->page >= r->d->pages.n || r->spent > PAGE_LIMIT_MS)
        return true;
    r->d->deadline = t0 + PAGE_LIMIT_MS - r->spent;
    if (!r->started) {
        r->started = true;
        start_page(r);
    }
    bool done = false;
    while (!done && run_until(r, MIN(t0 + max_ms, r->d->deadline)))
        done = !next_annotation(r) || r->next_annot > 20000;
    r->d->deadline = 0;
    r->spent += now_ms() - t0;
    return done || r->spent > PAGE_LIMIT_MS;
}

/**
 * Free a renderer, finished or not.
 * @param r (PdfRender*)
 * @return (void)
 */
void pdf_render_free(PdfRender* r) {
    if (!r)
        return;
    if (r->d->away) {
        r->d->away->draw_free(r->there);
    } else {
        render_done(r);
        canvas_free(r->c);
    }
    free(r);
}

/**
 * Run a page only for its text: every character is reported with its matrix on the page.
 * @param d (PdfFile*)
 * @param page (int)
 * @param sink (GlyphSink*)
 * @param ud (void*)
 * @return (void)
 */
void pdf_walk_text(PdfFile* d, int page, GlyphSink* sink, void* ud) {
    if (page < 0 || (size_t)page >= d->pages.n)
        return;
    const PdfPage* p = &d->pages.p[page];
    Render* r        = xmalloc(sizeof *r);
    render_init(r, d, NULL, (Rect){0, 0, 0, 0}, page_matrix(p));
    r->page     = page;
    r->sink     = sink;
    r->sink_ud  = ud;
    f64 before  = d->deadline;
    d->deadline = now_ms() + PAGE_LIMIT_MS / 10;
    start_page(r);
    render_run(r);
    d->deadline = before;
    render_done(r);
    free(r);
}
