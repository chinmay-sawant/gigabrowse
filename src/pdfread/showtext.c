#include "render.h"

#define BATCH 256

typedef struct Run {
    Font* font;
    GlyphPos g[BATCH];
    int n;
} Run;

/**
 * Return the matrix from em space, y up, to pixels at the current place in the text.
 * @param r (const Render*)
 * @return (Mat)
 */
static Mat glyph_matrix(const Render* r) {
    const GState* g = &r->gs;
    return mat_mul(g->ctm, mat_mul(r->tm, (Mat){g->size * g->scale, 0, 0, g->size, 0, g->rise}));
}

/**
 * Add the outline of a glyph to a path. m: from em space, y up.
 * @param out (Path*)
 * @param c (const FontChar*)
 * @param f (const PdfFont*)
 * @param x (f32)
 * @param y (f32)
 * @param m (Mat)
 * @return (void)
 */
static void add_outline(Path* out, const FontChar* c, const PdfFont* f, f32 x, f32 y, Mat m) {
    Path p = {0};
    if (c->font && gfx_glyph_source()->outline(c->font, c->gid, &p))
        path_append(out, &p, mat_mul(m, (Mat){c->stretch, 0, -f->skew, -1, x, y}));
    path_free(&p);
}

/**
 * Draw the glyphs collected so far.
 * @param r (Render*)
 * @param run (Run*)
 * @param m (Mat)
 * @param f (const PdfFont*)
 * @return (void)
 */
static void flush(Render* r, Run* run, Mat m, const PdfFont* f) {
    if (!run->n)
        return;
    Paint paint = paint_color(r->gs.fill.color);
    canvas_set_transform(r->c, mat_mul(m, (Mat){1, 0, 0, -1, 0, 0}));
    state_ink(r, false);
    canvas_draw_glyphs(r->c, run->font, 1, run->g, run->n, &paint, f->bold, f->skew);
    run->n = 0;
}

/**
 * Draw a glyph of a Type 3 font by running its stream.
 * @param r (Render*)
 * @param c (const FontChar*)
 * @param x (f32)
 * @param m (Mat)
 * @return (void)
 */
static void type3_glyph(Render* r, const FontChar* c, f32 x, Mat m) {
    PdfFont* f = r->gs.font;
    Obj proc   = f->procs[c->code & 255];
    if (proc.kind != PO_STREAM || r->depth >= MAX_CHILDREN)
        return;
    Render* k = xmalloc(sizeof *k);
    Mat glyph = mat_mul(mat_mul(m, (Mat){1, 0, 0, 1, x, 0}), f->matrix);
    render_child(r, k, r->c, r->all, glyph);
    Ink fill   = r->gs.fill;
    k->gs.fill = k->gs.stroke = fill;
    k->gs.fill_alpha = k->gs.stroke_alpha = r->gs.fill_alpha;
    k->gs.blend                           = r->gs.blend;
    if (r->c)
        canvas_save(r->c);
    state_save(k);
    push_stream(k, proc,
                f->resources.kind == PO_DICT ? f->resources : vec_last(&r->frames).resources,
                false);
    render_run(k);
    render_done(k);
    if (r->c)
        canvas_restore(r->c);
    free(k);
}

/**
 * Paint a glyph by its outline: stroked, filled with a pattern, or kept for the clip.
 * @param r (Render*)
 * @param c (const FontChar*)
 * @param x (f32)
 * @param y (f32)
 * @param m (Mat)
 * @return (void)
 */
static void outline_glyph(Render* r, const FontChar* c, f32 x, f32 y, Mat m) {
    const GState* g = &r->gs;
    Mat to_user, back;
    if (g->mode >= 4)
        add_outline(&r->text_clip, c, g->font, x, y, m);
    if (!mat_invert(g->ctm, &back) || (g->mode & 3) == 3)
        return;
    to_user = mat_mul(back, m);
    Path p  = {0};
    add_outline(&p, c, g->font, x, y, to_user);
    if ((g->mode & 3) != 1)
        fill_with(r, &p, false, &g->fill, false);
    if ((g->mode & 3) == 1 || (g->mode & 3) == 2)
        stroke_with(r, &p);
    path_free(&p);
}

/**
 * Paint a character at p, in em, or put it into the run of those that are painted together.
 * @param r (Render*)
 * @param c (const FontChar*)
 * @param p (Point)
 * @param m (Mat)
 * @param run (Run*)
 * @return (void)
 */
static void paint_char(Render* r, const FontChar* c, Point p, Mat m, Run* run) {
    const GState* g  = &r->gs;
    const PdfFont* f = g->font;
    if (f->type3)
        type3_glyph(r, c, p.x, m);
    else if (g->mode != 0 || g->fill.cs->kind == CS_PATTERN)
        outline_glyph(r, c, p.x, p.y, m);
    else if (c->font && c->stretch != 1) {
        Run one = {.font = c->font, .g = {{c->gid, 0, 0}}, .n = 1};
        flush(r, &one, mat_mul(m, (Mat){c->stretch, 0, 0, 1, p.x, p.y}), f);
    } else if (c->font) {
        if (run->n == BATCH || run->font != c->font)
            flush(r, run, m, f);
        run->font        = c->font;
        run->g[run->n++] = (GlyphPos){c->gid, p.x, -p.y};
    }
}

/**
 * Show a string and move the text matrix past it.
 * @param r (Render*)
 * @param s (Str)
 * @return (void)
 */
void show_string(Render* r, Str s) {
    GState* g        = &r->gs;
    const PdfFont* f = g->font;
    if (!f || g->size == 0 || !s.n)
        return;
    Mat m      = glyph_matrix(r);
    bool paint = r->c && !r->hidden && g->mode != 3;
    Run run;
    run.n    = 0;
    run.font = NULL;
    f32 x = 0, y = 0;
    FontChar c;
    for (int used; (used = font_next(f, s, &c)) > 0; s = str_sub(s, (size_t)used, s.n)) {
        f32 extra = (g->char_space + (c.space ? g->word_space : 0)) / g->size,
            wide = f->type3 ? c.width * f->matrix.a : c.width, gx = f->vertical ? x - c.vx : x,
            gy = f->vertical ? y - c.vy : y;
        if (r->sink && !r->hidden)
            r->sink(r->sink_ud, &c, mat_mul(m, (Mat){1, 0, 0, 1, gx, gy}), f, wide);
        if (paint)
            paint_char(r, &c, (Point){gx, gy}, m, &run);
        if (f->vertical)
            y += f->default_w1 + extra;
        else
            x += wide + extra;
    }
    if (paint)
        flush(r, &run, m, f);
    r->tm = mat_mul(r->tm, (Mat){1, 0, 0, 1, x * g->size * g->scale, y * g->size});
}

/**
 * Show the strings of an array, moved by the numbers between them (TJ).
 * @param r (Render*)
 * @param a (Obj)
 * @return (void)
 */
void show_array(Render* r, Obj a) {
    if (a.kind != PO_ARRAY) {
        show_string(r, obj_str(a));
        return;
    }
    const GState* g = &r->gs;
    for (u32 i = 0; i < a.n; i++) {
        if (a.v[i].kind == PO_STRING) {
            show_string(r, obj_str(a.v[i]));
            continue;
        }
        f32 by = -(f32)obj_num(a.v[i], 0) / 1000 * g->size;
        bool v = g->font && g->font->vertical;
        r->tm  = mat_mul(r->tm, (Mat){1, 0, 0, 1, v ? 0 : by * g->scale, v ? by : 0});
    }
}

/**
 * End a text object: the outlines that were kept become the clip.
 * @param r (Render*)
 * @return (void)
 */
void text_end(Render* r) {
    if (r->gs.mode >= 4 && r->c) {
        canvas_set_transform(r->c, MAT_ID);
        canvas_clip_path(r->c, &r->text_clip, false);
    }
    r->text_clip.verbs.n = 0;
    r->text_clip.pts.n   = 0;
}
