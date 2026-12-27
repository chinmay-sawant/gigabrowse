#include "internal.h"
#include "unicode.h"

/**
 * Return what the style keeps in textual properties, parsed; valid until the next style.
 * @param p (Painter*)
 * @param cs (const ComputedStyle*)
 * @return (const struct TextStyle*)
 */
static const struct TextStyle* text_style(Painter* p, const ComputedStyle* cs) {
    struct TextStyle* t = &p->ts;
    if (t->cs == cs)
        return t;
    const Str skip = style_text(cs, PROP_text_decoration_skip_ink);
    *t             = (struct TextStyle){.cs = cs, .stroke_c = cs->color, .emph_c = cs->color};
    t->skip_ink    = !str_eq(skip, S("none"));
    Str u          = style_text(cs, PROP_text_underline_position),
        w = style_text(cs, PROP_text_stroke_width), e = style_text(cs, PROP_text_emphasis_style);
    t->under     = str_find(u, S("under")) >= 0;
    t->from_font = str_find(u, S("from-font")) >= 0;
    if (w.n)
        t->stroke = strtof(w.p, NULL);
    Str c    = style_text(cs, PROP_font_smoothing);
    t->plain = str_eq(c, S("antialiased")) || str_eq(c, S("none"));
    c        = style_text(cs, PROP_text_stroke_color);
    if (c.n)
        css_parse_color(c, cs->color, &t->stroke_c);
    if (e.n && layout_emphasis(p->l, cs, &t->emph)) {
        c = style_text(cs, PROP_text_emphasis_color);
        if (c.n)
            css_parse_color(c, cs->color, &t->emph_c);
    }
    return t;
}

/**
 * Return the font stack of a style, owned by the font set.
 * @param p (Painter*)
 * @param cs (const ComputedStyle*)
 * @return (FontStack*)
 */
static FontStack* stack_of(Painter* p, const ComputedStyle* cs) {
    FontDesc d;
    font_desc_of(cs, &d);
    return fontstack_get(p->env.fs, &d);
}

/**
 * Return the metrics of a style's primary font from a cache of 8; valid until it is evicted.
 * @param p (Painter*)
 * @param cs (const ComputedStyle*)
 * @return (const FontMetrics*)
 */
static const FontMetrics* metrics(Painter* p, const ComputedStyle* cs) {
    for (size_t i = 0; i < ARRAY_LEN(p->fonts); i++)
        if (p->fonts[i].cs == cs)
            return &p->fonts[i].m;
    u32 i          = p->next_font++ % ARRAY_LEN(p->fonts);
    p->fonts[i].cs = cs;
    p->fonts[i].f  = fontstack_primary(stack_of(p, cs));
    p->fonts[i].m  = font_metrics(p->fonts[i].f, cs->font_size);
    return &p->fonts[i].m;
}

typedef VEC(Point) Gaps;

/**
 * Widen lo..hi to the part of a segment that lies in the band y0..y1.
 * @param a (Point)
 * @param b (Point)
 * @param y0 (f32)
 * @param y1 (f32)
 * @param lo (f32*)
 * @param hi (f32*)
 * @return (void)
 */
static void reach(Point a, Point b, f32 y0, f32 y1, f32* lo, f32* hi) {
    if (a.y > b.y) {
        Point t = a;
        a       = b;
        b       = t;
    }
    if (b.y < y0 || a.y > y1)
        return;
    f32 d = b.y - a.y, xa = a.y < y0 && d > 0 ? a.x + (b.x - a.x) * (y0 - a.y) / d : a.x,
        xb = b.y > y1 && d > 0 ? a.x + (b.x - a.x) * (y1 - a.y) / d : b.x;
    *lo    = MIN(*lo, MIN(xa, xb));
    *hi    = MAX(*hi, MAX(xa, xb));
}

/**
 * Where the glyph's outline crosses the band y0..y1 (em units, y down).
 * @param p (Painter*)
 * @param f (Font*)
 * @param gid (u32)
 * @param y0 (f32)
 * @param y1 (f32)
 * @param a (f32*)
 * @param b (f32*)
 * @return (bool)
 */
static bool ink_of(Painter* p, Font* f, u32 gid, f32 y0, f32 y1, f32* a, f32* b) {
    if (!p->ink)
        p->ink = xcalloc(INK_SLOTS, sizeof *p->ink);
    struct InkRun* k = &p->ink[(((u32)((uintptr_t)f >> 4) * 31 + gid) * 2654435761u) >> 22];
    if (k->f != f || k->gid != gid || k->y0 != y0 || k->y1 != y1) {
        Path q = {0};
        f32 lo = INFINITY, hi = -INFINITY;
        if (gfx_glyph_source()->outline(f, gid, &q)) {
            Rect bb  = path_bounds(&q);
            Point at = {0}, start = {0};
            const Point* v = q.pts.p;
            if (bb.y + bb.h > y0 && bb.y < y1)
                for (size_t i = 0; i < q.verbs.n; i++)
                    switch (q.verbs.p[i]) {
                    case PATH_MOVE:
                        at = start = *v++;
                        break;
                    case PATH_LINE:
                        reach(at, v[0], y0, y1, &lo, &hi);
                        at = *v++;
                        break;
                    case PATH_CLOSE:
                        reach(at, start, y0, y1, &lo, &hi);
                        at = start;
                        break;
                    default: {
                        int n    = q.verbs.p[i] == PATH_QUAD ? 2 : 3;
                        Point c0 = at, from = at;
                        for (int s = 1; s <= 8; s++) {
                            f32 t = (f32)s / 8, u = 1 - t;
                            Point z =
                                n == 2 ? (Point){u * u * c0.x + 2 * u * t * v[0].x + t * t * v[1].x,
                                                 u * u * c0.y + 2 * u * t * v[0].y + t * t * v[1].y}
                                       : (Point){u * u * u * c0.x + 3 * u * u * t * v[0].x +
                                                     3 * u * t * t * v[1].x + t * t * t * v[2].x,
                                                 u * u * u * c0.y + 3 * u * u * t * v[0].y +
                                                     3 * u * t * t * v[1].y + t * t * t * v[2].y};
                            reach(from, z, y0, y1, &lo, &hi);
                            from = z;
                        }
                        at = v[n - 1];
                        v += n;
                    }
                    }
        }
        path_free(&q);
        *k = (struct InkRun){f, gid, y0, y1, lo, hi};
    }
    *a = k->a;
    *b = k->b;
    return k->a <= k->b;
}

/**
 * Append the gaps that skip-ink leaves for the glyphs of a run between top and bottom.
 * @param p (Painter*)
 * @param r (const ShapedRun*)
 * @param x (f32)
 * @param top (f32)
 * @param bottom (f32)
 * @param pad (f32)
 * @param out (Gaps*)
 * @return (void)
 */
static void ink_gaps(Painter* p, const ShapedRun* r, f32 x, f32 top, f32 bottom, f32 pad,
                     Gaps* out) {
    for (int i = 0; i < r->n; i++) {
        const ShapedGlyph* g = &r->g[i];
        f32 a, b;
        if (ink_of(p, r->font, g->gid, (top - g->dy) / r->size, (bottom - g->dy) / r->size, &a,
                   &b)) {
            Point k = {x + g->dx + a * r->size - pad, x + g->dx + b * r->size + pad};
            if (out->n && k.x <= vec_last(out).y)
                vec_last(out).y = MAX(vec_last(out).y, k.y);
            else
                vec_push(out, k);
        }
        x += g->adv;
    }
}

typedef struct Deco {
    const ComputedStyle* cs;
    const FontMetrics* m;
    f32 base, thick, x0, x1, all0, all1;
} Deco;

enum { MAX_DECO = 8 };

/**
 * One stretch of the line x0..x1, between two gaps. Patterns are fitted to the whole line, so
 * stretches of it stay in step.
 * @param p (Painter*)
 * @param style (u8)
 * @param from (f32)
 * @param to (f32)
 * @param x0 (f32)
 * @param x1 (f32)
 * @param y (f32)
 * @param t (f32)
 * @param c (Color)
 * @return (void)
 */
static void line_piece(Painter* p, u8 style, f32 from, f32 to, f32 x0, f32 x1, f32 y, f32 t,
                       Color c) {
    Paint pt = paint_color(c);
    if (style <= 1) {
        from = pt_sx(p, from);
        canvas_fill_rect(p->c, (Rect){from, y, pt_sx(p, to) - from, t}, &pt);
        return;
    }
    Path q   = {0};
    bool cut = from > x0 || to < x1;
    if (style == 4) {
        f32 wave = 4 * t + 1.5f, reach = 3 * t + 0.5f, x = x0 + floorf((from - x0) / wave) * wave;
        path_move(&q, x, y);
        for (; x < to && q.verbs.n < 100000; x += wave)
            path_cubic(&q, x + wave / 2, y + reach, x + wave / 2, y - reach, x + wave, y);
        canvas_save(p->c);
        canvas_clip_rect(p->c, (Rect){from, y - reach - t, to - from, 2 * (reach + t)});
        canvas_stroke_path(p->c, &q,
                           &(Stroke){.width = t, .miter = 4, .cap = CAP_SQUARE, .join = JOIN_ROUND},
                           &pt);
        canvas_restore(p->c);
    } else {
        bool round = style == 2 && t * fabsf(p->snap.kx) >= 2.5f;
        f32 w = x1 - x0, on = style == 2 ? t : 2 * t, n = MAX(1, roundf((w + t) / (on + t))),
            gap     = n > 1 ? MAX(t / 4, (w - n * on) / (n - 1)) : t;
        f32 dash[2] = {round ? 0 : on, round ? on + gap : gap};
        if (cut) {
            canvas_save(p->c);
            canvas_clip_rect(p->c, (Rect){from, y - 1, to - from, t + 2});
        }
        path_move(&q, x0 + (round ? t / 2 : 0), y + t / 2);
        path_line(&q, x1, y + t / 2);
        canvas_stroke_path(p->c, &q,
                           &(Stroke){.width = t,
                                     .miter = 4,
                                     .cap   = round ? CAP_ROUND : CAP_BUTT,
                                     .dash  = dash,
                                     .ndash = 2},
                           &pt);
        if (cut)
            canvas_restore(p->c);
    }
    path_free(&q);
}

/**
 * Draw one line of a decoration (1 under, 2 over, 4 through) for a fragment, with its gaps.
 * @param p (Painter*)
 * @param f (const Frag*)
 * @param d (const Deco*)
 * @param x (f32)
 * @param which (int)
 * @param flat (const Color*)
 * @return (void)
 */
static void deco_line(Painter* p, const Frag* f, const Deco* d, f32 x, int which,
                      const Color* flat) {
    const ComputedStyle* cs    = d->cs;
    const struct TextStyle* ts = text_style(p, cs);
    f32 y, t = d->thick, k = p->snap.ky;
    if (which == 1) {
        if (ts->under || (f->box->parent->cs->writing_mode && !text_sideways(f->box->parent->cs)))
            y = d->m->descent + (cs->underline_off_auto ? 1.5f : cs->underline_off);
        else if (ts->from_font)
            y = d->m->underline_pos + (cs->underline_off_auto ? 0 : cs->underline_off);
        else
            y = cs->underline_off_auto ? MAX(1, ceilf(t / 2)) : cs->underline_off;
    } else if (which == 2)
        y = -d->m->ascent - t;
    else
        y = -d->m->ascent / 3 - floorf(t / 2);
    f32 top = roundf((d->base + y) * k) / k, h = t, two = 0;
    if (cs->deco_style == 1) {
        two = which == 2 ? -t - 1 / k : t + 1 / k;
        h   = 2 * t + 1 / k;
    }
    Color c = flat ? *flat : cs->deco_color;
    if (!pt_seen(c))
        return;
    if (cs->deco_style == 4)
        top += which == 1 ? t + 0.6f : which == 2 ? -t - 0.25f : t / 2 - 0.75f;
    Gaps g = {0};
    if (which != 4 && ts->skip_ink && f->run) {
        f32 off = top - f->baseline + MIN(two, 0);
        if (cs->deco_style == 4) {
            h = 2 * (0.87f * t + 0.15f) + t;
            off -= h / 2;
        }
        ink_gaps(p, f->run, x, off, off + h, MIN(t, 13), &g);
    }
    f32 at          = d->x0;
    const f32 start = d->all0, end = d->x1, stop = d->all1;
    for (size_t i = 0; i <= g.n; i++) {
        f32 to = i < g.n ? MIN(g.p[i].x, end) : end;
        if (to > at) {
            line_piece(p, cs->deco_style, at, to, start, stop, top, t, c);
            if (two != 0)
                line_piece(p, cs->deco_style, at, to, start, stop, top + two, t, c);
        }
        if (i < g.n)
            at = MAX(at, g.p[i].y);
    }
    vec_free(&g);
}

/**
 * Tell whether b is a or lies inside it.
 * @param b (const Box*)
 * @param a (const Box*)
 * @return (bool)
 */
static bool within(const Box* b, const Box* a) {
    while (b && b != a)
        b = b->parent;
    return b != NULL;
}

/**
 * Tell whether a glyph stands for white space at which lines may break.
 * @param f (const Frag*)
 * @param glyph (int)
 * @return (bool)
 */
static bool spacer(const Frag* f, int glyph) {
    const Str t   = f->box->text;
    const char* q = t.p + f->run->g[glyph].cluster;
    if (f->run->g[glyph].cluster >= t.n)
        return false;
    const u32 c = utf8_next(&q, t.p + t.n);
    return c != 0xA0 && c != 0x202F && uc_white_space(c);
}

/**
 * Tell whether a fragment has no glyphs but those of white space.
 * @param f (const Frag*)
 * @return (bool)
 */
static bool all_spaces(const Frag* f) {
    for (int i = 0; f->run && i < f->run->n; i++)
        if (!spacer(f, i))
            return false;
    return true;
}

/**
 * Return where a fragment starts on its line, measured in the direction of the line.
 * @param cont (const Box*)
 * @param f (const Frag*)
 * @param vertical (bool)
 * @return (f32)
 */
static f32 along(const Box* cont, const Frag* f, bool vertical) {
    return !vertical ? f->r.x : cont->cs->writing_mode == 4 ? -f->r.y - f->r.h : f->r.y;
}

/**
 * css-text-decor 2.9: spaces at the ends of a line get no line, and text-decoration-inset moves the
 * ends. x, w: the text; vertical: along y.
 * @param p (Painter*)
 * @param cont (const Box*)
 * @param f (const Frag*)
 * @param b (const Box*)
 * @param vertical (bool)
 * @param x (f32)
 * @param w (f32)
 * @param d (Deco*)
 * @return (void)
 */
static void deco_span(Painter* p, const Box* cont, const Frag* f, const Box* b, bool vertical,
                      f32 x, f32 w, Deco* d) {
    d->x0            = x;
    d->x1            = x + w;
    const Str in     = style_text(d->cs, PROP_text_decoration_inset);
    const bool inset = in.n && !str_eq(in, S("0px"));
    const int n      = f->run ? f->run->n : 0;
    const bool lead  = f->kind == FRAG_TEXT && n && spacer(f, 0),
               trail = f->kind == FRAG_TEXT && n && spacer(f, n - 1);
    if ((!inset && !lead && !trail) || f->line >= cont->nlines)
        return;
    const Line* ln = &cont->lines[f->line];
    const f32 at   = along(cont, f, vertical);
    bool first = true, last = true, before = false, after = false;
    bool b_first = true, b_last = true;
    f32 all = 0;
    for (int i = 0; i < cont->nfrags; i++) {
        const Frag* g = &cont->frags[i];
        if (g->kind == FRAG_INLINE || g->kind == FRAG_BLOCK)
            continue;
        const bool in_b = within(g->box, b);
        const f32 gw = vertical ? g->r.h : g->r.w, ga = along(cont, g, vertical);
        if (in_b)
            all += gw;
        if (g->line < f->line)
            before |= in_b;
        if (g->line > f->line)
            after |= in_b;
        if (g->line != f->line || (g->box == f->box && g->start == f->start && g->kind == f->kind))
            continue;
        const bool blank = g->kind == FRAG_TEXT && all_spaces(g);
        if (ga < at) {
            first &= blank;
            if (in_b)
                b_first &= blank;
        } else {
            last &= blank;
            if (in_b)
                b_last &= blank;
        }
    }
    if (first && lead)
        for (int i = 0; i < n && spacer(f, i); i++)
            d->x0 += f->run->g[i].adv;
    if (last && trail)
        for (int i = n; i-- > 0 && spacer(f, i);)
            d->x1 -= f->run->g[i].adv;
    d->x1 = MAX(d->x0, d->x1);
    if (!inset || (all_spaces(f) && n))
        return;
    f32 v[2];
    const bool rtl   = d->cs->direction == 1,
               clone = str_eq(style_text(d->cs, PROP_box_decoration_break), S("clone"));
    if (str_eq(in, S("auto")))
        v[0] = v[1] = MAX(1 / fabsf(p->snap.kx), d->cs->font_size / 16);
    else {
        const ptrdiff_t sp = str_find_ch(in, ' ');
        for (int i = 0; i < 2; i++) {
            const Str s = sp < 0 ? in
                          : i    ? str_sub(in, (size_t)sp + 1, in.n)
                                 : str_sub(in, 0, (size_t)sp);
            v[i]        = 0;
            if (s.n && s.p[s.n - 1] == '%')
                v[i] = strtof(s.p, NULL) / 100 * (clone ? ln->w : all);
            else
                css_parse_length(s, d->cs->font_size, &v[i]);
        }
    }
    if (!clone && before)
        v[0] = 0;
    if (!clone && after)
        v[1] = 0;
    const f32 l = v[rtl], r = v[!rtl];
    if (b_first && (l < 0 || b_last))
        d->x0 += l;
    if (b_last && (r < 0 || b_first))
        d->x1 -= r;
    if (!(b_first && b_last)) {
        f32 lo = INFINITY, hi = -INFINITY;
        for (int i = ln->frag0; i < ln->frag0 + ln->nfrags; i++) {
            const Frag* g = &cont->frags[i];
            if (g->kind == FRAG_INLINE || g->kind == FRAG_BLOCK || !within(g->box, b))
                continue;
            const f32 ga = along(cont, g, vertical) - at + x;
            lo           = MIN(lo, ga);
            hi           = MAX(hi, ga + (vertical ? g->r.h : g->r.w));
        }
        if (l > 0)
            d->x0 = MAX(d->x0, lo + l);
        if (r > 0)
            d->x1 = MIN(d->x1, hi - r);
    }
    d->x1 = MAX(d->x0, d->x1);
}

/**
 * Set all0..all1 to the whole stretch of b's text on this line, which patterns are fitted to.
 * @param cont (const Box*)
 * @param f (const Frag*)
 * @param b (const Box*)
 * @param vertical (bool)
 * @param x (f32)
 * @param d (Deco*)
 * @return (void)
 */
static void whole_line(const Box* cont, const Frag* f, const Box* b, bool vertical, f32 x,
                       Deco* d) {
    d->all0 = d->x0;
    d->all1 = d->x1;
    if (d->cs->deco_style < 2 || f->line >= cont->nlines)
        return;
    const Line* ln = &cont->lines[f->line];
    const f32 at   = along(cont, f, vertical);
    for (int i = ln->frag0; i < ln->frag0 + ln->nfrags && i < ln->frag0 + 1000; i++) {
        const Frag* g = &cont->frags[i];
        if (g->kind != FRAG_TEXT || !within(g->box, b))
            continue;
        const f32 ga = along(cont, g, vertical) - at + x;
        d->all0      = MIN(d->all0, ga);
        d->all1      = MAX(d->all1, ga + (vertical ? g->r.h : g->r.w));
    }
}

/**
 * The boxes whose decorations reach this text, innermost first. base: the text's baseline as
 * painted; lifted: how far it is off the line's.
 * @param p (Painter*)
 * @param cont (const Box*)
 * @param f (const Frag*)
 * @param base (f32)
 * @param lifted (f32)
 * @param vertical (bool)
 * @param x (f32)
 * @param w (f32)
 * @param out (Deco*)
 * @return (int)
 */
static int decorations(Painter* p, const Box* cont, const Frag* f, f32 base, f32 lifted,
                       bool vertical, f32 x, f32 w, Deco* out) {
    int n        = 0;
    bool shifted = false, above = false;
    for (const Box* b = f->box; b && n < MAX_DECO; b = b->parent) {
        if (b->kind == BOX_TEXT)
            continue;
        const ComputedStyle* s = b->cs;
        if (!b->anonymous && s->deco_line & 7 && b->kind != BOX_TABLE) {
            const ComputedStyle* of = above ? cont->cs : s;
            const FontMetrics* m    = metrics(p, of);
            f32 t                   = s->deco_thick == -2  ? m->underline_thick
                                      : s->deco_thick >= 0 ? s->deco_thick
                                                           : of->font_size / 10,
                k                   = p->snap.ky;
            out[n]                  = (Deco){s,
                                             m,
                                             base - (shifted ? lifted : 0),
                                             MAX(1, floorf(t * k + 0.01f)) / k,
                                             .x0 = x,
                                             .x1 = x + w};
            deco_span(p, cont, f, b, vertical, x, w, &out[n]);
            whole_line(cont, f, b, vertical, x, &out[n++]);
        }
        if (b->oof || b->is_float || (b->is_inline_level && b->kind != BOX_INLINE))
            break;
        if (b->kind == BOX_INLINE && s->vertical_align != VA_BASELINE)
            shifted = true;
        above |= b == cont;
    }
    return n;
}

/**
 * Draw the glyphs collected in p, those that stand up in vertical text one by one.
 * @param p (Painter*)
 * @param f (const Frag*)
 * @param pt (const Paint*)
 * @param text (bool) they are the text itself, not its shadow
 * @return (void)
 */
static void draw_glyphs(Painter* p, const Frag* f, const Paint* pt, bool text) {
    const ShapedRun* r  = f->run;
    const size_t n      = p->glyphs.n - p->nupright;
    const GlyphText all = {f->kind == FRAG_TEXT ? f->box->text : S("\xE2\x80\xA6"),
                           p->nupright || !n ? p->clusters.p : &r->g->cluster,
                           p->nupright ? sizeof(u32) : sizeof(ShapedGlyph),
                           f->kind == FRAG_TEXT ? f->end : 3};
    if (n && text)
        canvas_note_text(p->c, all);
    if (n)
        canvas_draw_glyphs(p->c, r->font, r->size, p->glyphs.p, (int)n, pt, r->synth_bold,
                           r->synth_skew);
    for (size_t i = n; i < p->glyphs.n; i++) {
        const GlyphPos* g = &p->glyphs.p[i];
        const char* e     = all.text.p + p->clusters.p[i];
        if (text) {
            utf8_next(&e, all.text.p + all.text.n);
            canvas_note_text(
                p->c, (GlyphText){all.text, &p->clusters.p[i], sizeof(u32), (u32)(e - all.text.p)});
        }
        canvas_save(p->c);
        canvas_concat(p->c, (Mat){0, -1, 1, 0, g->x, g->y});
        canvas_draw_glyphs(
            p->c, r->font, r->size,
            &(GlyphPos){g->gid, -font_advance(r->font, g->gid, r->size) / 2, p->upright_mid}, 1, pt,
            r->synth_bold, r->synth_skew);
        canvas_restore(p->c);
    }
}

/**
 * Collect the glyphs of a vertical run again, those that stand up at the end of the list.
 * @param p (Painter*)
 * @param f (const Frag*)
 * @param cs (const ComputedStyle*)
 * @param x (f32)
 * @param base (f32)
 * @return (void)
 */
static void upright(Painter* p, const Frag* f, const ComputedStyle* cs, f32 x, f32 base) {
    const ShapedRun* r = f->run;
    const Str t        = f->box->text;
    if (f->kind != FRAG_TEXT || f->box->kind != BOX_TEXT || text_sideways(cs))
        return;
    bool any = str_ieq(style_text(cs, PROP_text_orientation), S("upright"));
    for (size_t i = f->start; i < f->end && i < t.n && !any; i++)
        any = (u8)t.p[i] >= 0xE1;
    if (!any)
        return;
    FontMetrics m  = font_metrics(r->font, r->size);
    p->upright_mid = (m.ascent - m.descent) / 2;
    p->glyphs.n = p->clusters.n = 0;
    for (int pass = 0; pass < 2; pass++) {
        f32 at = x;
        for (int i = 0; i < r->n; i++) {
            const ShapedGlyph* g = &r->g[i];
            const char* s        = t.p + MIN(g->cluster, t.n);
            bool up              = g->cluster < t.n && text_stands(cs, utf8_next(&s, t.p + t.n));
            if (up == pass) {
                vec_push(&p->glyphs,
                         up ? ((GlyphPos){g->gid, at + g->adv / 2, base - p->upright_mid})
                            : ((GlyphPos){g->gid, at + g->dx, base + g->dy}));
                vec_push(&p->clusters, g->cluster);
                p->nupright += pass;
            }
            at += g->adv;
        }
    }
}

/**
 * Fill and stroke the collected glyphs, moved by dx, dy; flat: the stroke has the colour c too.
 * @param p (Painter*)
 * @param f (const Frag*)
 * @param c (Color)
 * @param ts (const struct TextStyle*)
 * @param flat (bool)
 * @param dx (f32)
 * @param dy (f32)
 * @return (void)
 */
static void glyphs(Painter* p, const Frag* f, Color c, const struct TextStyle* ts, bool flat,
                   f32 dx, f32 dy) {
    const ShapedRun* r = f->run;
    if (dx != 0 || dy != 0)
        for (size_t i = 0; i < p->glyphs.n; i++) {
            p->glyphs.p[i].x += dx;
            p->glyphs.p[i].y += dy;
        }
    Paint pt = paint_color(c);
    if (pt_seen(c))
        draw_glyphs(p, f, &pt, !flat);
    if (ts->stroke > 0) {
        Path q = {0};
        for (size_t i = 0; i + p->nupright < p->glyphs.n; i++) {
            Path o = {0};
            if (gfx_glyph_source()->outline(r->font, p->glyphs.p[i].gid, &o))
                path_append(&q, &o,
                            (Mat){r->size, 0, -r->synth_skew * r->size, r->size, p->glyphs.p[i].x,
                                  p->glyphs.p[i].y});
            path_free(&o);
        }
        Paint sp = paint_color(flat ? c : ts->stroke_c);
        canvas_stroke_path(p->c, &q, &(Stroke){.width = ts->stroke, .miter = 4}, &sp);
        path_free(&q);
    }
    if (dx != 0 || dy != 0)
        for (size_t i = 0; i < p->glyphs.n; i++) {
            p->glyphs.p[i].x -= dx;
            p->glyphs.p[i].y -= dy;
        }
}

/**
 * css-text-decor: neither spaces nor punctuation get marks, but some signs that Unicode files there
 * do.
 * @param c (u32)
 * @return (bool)
 */
static bool marked(u32 c) {
    static const u16 also[] = {'#',    '%',    '&',    '@',    0xA7,   0xB6,   0x609,  0x60A,
                               0x66A,  0x2030, 0x2031, 0x204A, 0x204B, 0x2053, 0x303D, 0xFE5F,
                               0xFE60, 0xFE6A, 0xFE6B, 0xFF03, 0xFF05, 0xFF06, 0xFF20};
    if (uc_white_space(c) || c < 0x20 || (c >= 0x7F && c < 0xA0))
        return false;
    size_t n, lo = 0;
    const u32* p = uc_property_ranges(S("P"), &n);
    for (size_t hi = n; lo < hi;) {
        const size_t m = (lo + hi) / 2;
        if (p[2 * m + 1] < c)
            lo = m + 1;
        else
            hi = m;
    }
    if (lo >= n || p[2 * lo] > c)
        return true;
    for (size_t i = 0; i < ARRAY_LEN(also); i++)
        if (also[i] == c)
            return true;
    return false;
}

/**
 * Draw an emphasis mark over or under each character of a fragment that gets one.
 * @param p (Painter*)
 * @param f (const Frag*)
 * @param cs (const ComputedStyle*)
 * @param ts (const struct TextStyle*)
 * @param x (f32)
 * @param base (f32)
 * @return (void)
 */
static void emphasis(Painter* p, const Frag* f, const ComputedStyle* cs, const struct TextStyle* ts,
                     f32 x, f32 base) {
    const EmphasisMark* m = &ts->emph;
    const FontMetrics* tm = metrics(p, cs);
    const f32 w           = font_advance(m->f, m->gid, m->size),
              y           = m->under ? base + roundf(tm->descent) + m->asc + f->marks
                                     : base - roundf(tm->ascent) - m->desc - f->marks;
    VEC(GlyphPos) g       = {0};
    Str t                 = f->box->text;
    for (int i = 0; i < f->run->n; i++) {
        const ShapedGlyph* k = &f->run->g[i];
        f32 adv              = k->adv;
        while (i + 1 < f->run->n && f->run->g[i + 1].cluster == k->cluster)
            adv += f->run->g[++i].adv;
        const char* at = t.p + k->cluster;
        if (k->cluster < t.n && marked(utf8_next(&at, t.p + t.n)))
            vec_push(&g, (GlyphPos){m->gid, x + (adv - w) / 2, y});
        x += adv;
    }
    Paint pt = paint_color(ts->emph_c);
    if (g.n)
        canvas_draw_glyphs(p->c, m->f, m->size, g.p, (int)g.n, &pt, 0, 0);
    vec_free(&g);
}

/**
 * Return the distance from the left edge of a fragment to the boundary before byte off.
 * @param f (const Frag*)
 * @param w (f32)
 * @param off (u32)
 * @return (f32)
 */
static f32 advance_to(const Frag* f, f32 w, u32 off) {
    const ShapedRun* r = f->run;
    f32 x              = 0;
    if (!r)
        return off > f->start ? w : 0;
    bool rtl = r->level & 1;
    if (off <= f->start)
        return rtl ? w : 0;
    if (off >= f->end)
        return rtl ? 0 : w;
    for (int i = 0; i < r->n; i++)
        if (r->g[i].cluster < off)
            x += r->g[i].adv;
    return rtl ? w - x : x;
}

/**
 * Paint lines below, glyphs, emphasis marks and line-through of a fragment, in that order.
 * @param p (Painter*)
 * @param f (const Frag*)
 * @param cs (const ComputedStyle*)
 * @param fill (Color)
 * @param d (const Deco*)
 * @param nd (int)
 * @param x (f32)
 * @param w (f32)
 * @param base (f32)
 * @param flat (const Color*)
 * @return (void)
 */
static void all_text(Painter* p, const Frag* f, const ComputedStyle* cs, Color fill, const Deco* d,
                     int nd, f32 x, f32 w, f32 base, const Color* flat) {
    const struct TextStyle ts = *text_style(p, cs);
    const Rect at             = {x, base - cs->font_size * .8f, w, cs->font_size};
    const Tone was            = flat ? canvas_retone(p->c, TONE_GROUND) : canvas_tone_ink(p->c, at);
    canvas_set_plain_text(p->c, ts.plain);
    for (int which = 1; which <= 2; which++)
        for (int i = nd; i-- > 0;)
            if (d[i].cs->deco_line & which)
                deco_line(p, f, &d[i], x, which, flat);
    if (f->run)
        glyphs(p, f, fill, &ts, flat != NULL, 0, 0);
    if (ts.emph.cp && f->run && f->kind == FRAG_TEXT) {
        struct TextStyle e = ts;
        if (flat)
            e.emph_c = *flat;
        emphasis(p, f, cs, &e, x, base);
    }
    for (int i = nd; i-- > 0;)
        if (d[i].cs->deco_line & 4)
            deco_line(p, f, &d[i], x, 4, flat);
    canvas_set_tone(p->c, was);
}

/**
 * Bullets and triangles are drawn, not typeset: sizes follow the font's ascent.
 * @param p (Painter*)
 * @param f (const Frag*)
 * @param c (Color)
 * @param x (f32)
 * @param w (f32)
 * @param base (f32)
 * @return (bool)
 */
static bool symbol_marker(Painter* p, const Frag* f, Color c, f32 x, f32 w, f32 base) {
    const Box* m = f->box->parent;
    if (f->kind != FRAG_TEXT || !m || m->pseudo != PSEUDO_MARKER + 1 || m->cs->content.n ||
        f->box->text.n < 3)
        return false;
    const char* q = f->box->text.p;
    const u32 cp  = utf8_next(&q, q + f->box->text.n);
    const f32 a = f->baseline - f->r.y, k = 0.655f * a;
    const bool tri = cp == 0x25B8 || cp == 0x25BE || cp == 0x25C2, outside = m->kind == BOX_MARKER,
               rtl = m->parent && m->parent->cs->direction == 1;
    if (cp != 0x2022 && cp != 0x25E6 && cp != 0x25AA && !tri)
        return false;
    if (f->start > 0)
        return true;
    w              = MAX(w, f->box->w);
    const f32 size = tri ? k : a / 3, gap = outside ? tri ? 4.5f : a / 3 + 3.5f : 0;
    f32 left = !outside ? rtl ? x + w - size : x : rtl ? x + gap : x + w - gap - size;
    Path s   = {0};
    Paint pt = paint_color(c);
    if (tri) {
        const f32 mid = base - a / 3, h = 0.86f * k;
        if (cp == 0x25BE) {
            path_move(&s, left, mid - h / 2);
            path_line(&s, left + k, mid - h / 2);
            path_line(&s, left + k / 2, mid + h / 2);
        } else if (cp == 0x25B8) {
            path_move(&s, left, mid - k / 2);
            path_line(&s, left + h, mid);
            path_line(&s, left, mid + k / 2);
        } else {
            path_move(&s, left + k, mid - k / 2);
            path_line(&s, left + k - h, mid);
            path_line(&s, left + k, mid + k / 2);
        }
        path_close(&s);
        canvas_fill_path(p->c, &s, false, &pt);
    } else {
        Rect r = pt_snap(p, (Rect){left, base - a / 2, size, size});
        if (cp == 0x25AA)
            canvas_fill_rect(p->c, r, &pt);
        else {
            path_arc(&s, r.x + r.w / 2, r.y + r.h / 2, r.w / 2, r.h / 2, 0, 0, 2 * (f32)M_PI,
                     false);
            path_close(&s);
            if (cp == 0x2022)
                canvas_fill_path(p->c, &s, false, &pt);
            else
                canvas_stroke_path(p->c, &s, &(Stroke){.width = 1, .miter = 4}, &pt);
        }
    }
    path_free(&s);
    return true;
}

/**
 * How far from the text its lines can be.
 * @param b (const Box*)
 * @return (f32)
 */
static f32 deco_reach(const Box* b) {
    f32 r = 0;
    for (int i = 0; b && i < 32; b = b->parent, i++)
        if (b->cs->deco_line)
            r = MAX(r, MAX(0, b->cs->deco_thick) + fabsf(b->cs->underline_off) + b->cs->font_size);
    return r;
}

enum { MAX_MARKS = 64 };

typedef struct TextLine {
    const Frag* f;
    const ComputedStyle* cs;
    Color fill;
    const Deco* d;
    int nd;
    f32 x, w, base, top, high;
    f32 own_top, own_high;
    bool vertical;
} TextLine;

typedef struct Mark {
    f32 x0, x1;
    Color ink;
} Mark;

/**
 * Paint the background of a highlight from byte a to b and store where its text gets which colour.
 * @param p (Painter*)
 * @param t (const TextLine*)
 * @param custom (bool) not the selection
 * @param a (u32)
 * @param b (u32)
 * @param bg (Color)
 * @param ink (Color)
 * @param out (Mark*)
 * @return (void)
 */
static void paint_mark(Painter* p, const TextLine* t, bool custom, u32 a, u32 b, Color bg,
                       Color ink, Mark* out) {
    f32 x0 = advance_to(t->f, t->w, a), x1 = advance_to(t->f, t->w, b);
    f32 left = t->x + MIN(x0, x1), width = fabsf(x1 - x0);
    Rect r = {left, custom ? t->own_top : t->top, width, custom ? t->own_high : t->high};
    if (!t->vertical)
        r = pt_snap(p, r);

    const f32 beyond = 1e5f, x_end = left + width;
    *out = (Mark){left <= t->x ? r.x - beyond : r.x,
                  x_end >= t->x + t->w - 0.01f ? r.x + r.w + beyond : r.x + r.w, ink};
    Paint pt = paint_color(bg);
    if (pt_seen(bg))
        canvas_fill_rect(p->c, r, &pt);
}

/**
 * Paint the backgrounds of the custom highlights and the selection in a fragment, in that order.
 * @param p (Painter*)
 * @param t (const TextLine*)
 * @param out (Mark*)
 * @return (int)
 */
static int paint_marks(Painter* p, const TextLine* t, Mark* out) {
    const Frag* f = t->f;
    Box* box      = f->box;
    PaintMark parts[MAX_MARKS - 1];
    int n = 0, nparts = 0;
    if (p->h->highlights)
        nparts = p->h->highlights(p->h->ud, box, parts, ARRAY_LEN(parts));
    u32 a = 0, b = 0;
    bool sel = p->h->selection && p->h->selection(p->h->ud, box, &a, &b) && a < f->end &&
               b > f->start && a < b;
    if (!nparts && !sel)
        return 0;
    Element* e =
        as_el(box->parent && box->parent->node && !box->parent->anonymous ? box->parent->node
              : box->node                                                 ? flat_parent(box->node)
                                                                          : NULL);
    for (int i = 0; e && i < nparts; i++) {
        if (parts[i].from >= f->end || parts[i].to <= f->start)
            continue;
        const ComputedStyle* hs = style_of_highlight(p->env.se, e, parts[i].name);
        if (hs)
            paint_mark(p, t, true, parts[i].from, parts[i].to, hs->bg_color, hs->color, &out[n++]);
    }
    if (sel) {
        const ComputedStyle* hs = e ? style_of_pseudo(p->env.se, e, PSEUDO_SELECTION) : NULL;
        Color blue              = pt_dark(p->c, t->cs) ? (Color){0.247f, 0.388f, 0.545f, 1}
                                                       : (Color){0.702f, 0.843f, 1, 1};
        paint_mark(p, t, false, a, b, hs ? hs->bg_color : blue, hs ? hs->color : t->fill,
                   &out[n++]);
    }
    return n;
}

/**
 * Paint what is left and right of the marks in the colour of the text, and the text of each mark in
 * the colour of the topmost one.
 * @param p (Painter*)
 * @param t (const TextLine*)
 * @param marks (const Mark*)
 * @param n (int)
 * @return (void)
 */
static void marked_text(Painter* p, const TextLine* t, const Mark* marks, int n) {
    bool plain = true;
    for (int i = 0; i < n; i++)
        plain &= !memcmp(&marks[i].ink, &t->fill, sizeof t->fill);
    if (plain) {
        all_text(p, t->f, t->cs, t->fill, t->d, t->nd, t->x, t->w, t->base, p->flat);
        return;
    }
    const f32 far = 1e5f;
    f32 at        = t->x - far;
    const f32 end = t->x + t->w + far;
    while (at < end) {
        f32 next  = end;
        Color ink = t->fill;
        for (int i = 0; i < n; i++) {
            if (marks[i].x0 <= at && marks[i].x1 > at)
                ink = marks[i].ink;
            if (marks[i].x0 > at)
                next = MIN(next, marks[i].x0);
            if (marks[i].x1 > at)
                next = MIN(next, marks[i].x1);
        }
        canvas_save(p->c);
        canvas_clip_rect(p->c, (Rect){at, t->base - far, next - at, 2 * far});
        all_text(p, t->f, t->cs, ink, t->d, t->nd, t->x, t->w, t->base, p->flat);
        canvas_restore(p->c);
        at = next;
    }
}

/**
 * Return a colour that can be read on white paper: light text was meant for a ground that is not
 * printed.
 * @param c (Color)
 * @return (Color)
 */
static Color on_paper(Color c) {
    const f32 light = 0.3f * c.r + 0.59f * c.g + 0.11f * c.b, k = light > 0.6f ? 0.4f / light : 1;
    return (Color){c.r * k, c.g * k, c.b * k, c.a};
}

/**
 * Return the colour of a text.
 * @param p (const Painter*)
 * @param cs (const ComputedStyle*)
 * @return (Color)
 */
static Color text_color(const Painter* p, const ComputedStyle* cs) {
    const Color c = cs->text_fill_current ? cs->color : cs->text_fill;
    return p->o && p->o->spare && !cs->print_color_adjust ? on_paper(c) : c;
}

/**
 * Return what a highlight covers across the line of a fragment, as y and h, where text is drawn.
 * @param cont (const Box*)
 * @param f (const Frag*)
 * @param oy (f32)
 * @param base (f32)
 * @return (Rect)
 */
static Rect highlighted(const Box* cont, const Frag* f, f32 oy, f32 base) {
    if (cont->cs->writing_mode == 4)
        return (Rect){0, f->r.x - f->baseline, 0, f->r.w};
    if (cont->cs->writing_mode)
        return (Rect){0, f->baseline - f->r.x - f->r.w, 0, f->r.w};
    if (f->line >= cont->nlines)
        return (Rect){0, base - f->r.h, 0, f->r.h * 1.25f};
    return (Rect){0, oy + cont->lines[f->line].y, 0, cont->lines[f->line].h};
}

/**
 * Paint the shadows of a fragment, the last one first.
 * @param p (Painter*)
 * @param t (const TextLine*)
 * @return (void)
 */
static void shadows(Painter* p, const TextLine* t) {
    const ComputedStyle* cs = t->cs;
    for (int i = cs->ntext_shadow; i-- > 0;) {
        const Shadow* s = &cs->text_shadow[i];
        if (!pt_seen(s->c))
            continue;
        Mat m    = canvas_transform(p->c);
        Rect all = pt_grow((Rect){t->x, t->base - cs->font_size * 1.5f, t->w, cs->font_size * 2.5f},
                           cs->font_size * 0.5f);
        canvas_save(p->c);
        if (s->blur > 0) {
            Filter blur = {.kind = FILTER_BLUR, .v = {s->blur / 2, s->blur / 2}};
            canvas_push_layer(p->c, pt_at(all, s->x, s->y), 1, BLEND_SRC_OVER, &blur, 1);
        }
        canvas_set_transform(p->c, mat_mul(m, pt_translate(s->x, s->y)));
        all_text(p, t->f, cs, s->c, t->d, t->nd, t->x, t->w, t->base, &s->c);
        if (s->blur > 0)
            canvas_pop_layer(p->c);
        canvas_restore(p->c);
    }
}

/**
 * Paint a text fragment that is in sight: selection, shadows, lines and glyphs.
 * @param p (Painter*)
 * @param cont (const Box*)
 * @param f0 (const Frag*)
 * @param ox (f32)
 * @param oy (f32)
 * @return (void)
 */
static void text_frag(Painter* p, const Box* cont, const Frag* f0, f32 ox, f32 oy) {
    Frag f                  = *f0;
    const ComputedStyle* cs = f.cs ? f.cs : f.box->cs;
    const bool vertical     = cont->cs->writing_mode != 0;
    f32 x = ox + f.r.x, w = f.r.w, base = oy + f.baseline;
    const Snap snap = p->snap;
    if (vertical) {
        canvas_save(p->c);
        const bool up = cont->cs->writing_mode == 4;
        canvas_concat(p->c, up ? (Mat){0, -1, 1, 0, pt_sx(p, ox + f.baseline), oy + f.r.y + f.r.h}
                               : (Mat){0, 1, -1, 0, pt_sx(p, ox + f.baseline), oy + f.r.y});
        x       = 0;
        w       = f.r.h;
        base    = 0;
        p->snap = (Snap){up ? -snap.ky : snap.ky, snap.kx,
                         snap.ky * (oy + f.r.y + (up ? f.r.h : 0)) + snap.ey, 0};
    } else
        base = pt_sy(p, base);
    p->glyphs.n = p->nupright = 0;
    if (f.run) {
        f32 at = x;
        for (int i = 0; i < f.run->n; i++) {
            const ShapedGlyph* g = &f.run->g[i];
            vec_push(&p->glyphs, (GlyphPos){g->gid, at + g->dx, base + g->dy});
            at += g->adv;
        }
        if (vertical)
            upright(p, &f, cs, x, base);
    }
    f32 lifted = f.line < cont->nlines && !vertical ? f.baseline - cont->lines[f.line].baseline : 0;
    if (f.box->parent && f.box->parent->pseudo == PSEUDO_MARKER + 1 && !vertical) {
        const Tone was   = canvas_retone(p->c, TONE_INK);
        const bool drawn = symbol_marker(p, &f, p->flat ? *p->flat : cs->color, x, w, base);
        canvas_set_tone(p->c, was);
        if (drawn)
            return;
    }
    const Rect across = highlighted(cont, &f, oy, base),
               own    = vertical ? across : (Rect){0, oy + f.r.y, 0, f.r.h};
    f.baseline        = base;
    Deco d[MAX_DECO];
    int nd           = decorations(p, cont, &f, base, lifted, vertical, x, w, d);
    const Color fill = p->flat ? *p->flat : text_color(p, cs);
    const TextLine t = {.f        = &f,
                        .cs       = cs,
                        .fill     = fill,
                        .d        = d,
                        .nd       = nd,
                        .x        = x,
                        .w        = w,
                        .base     = base,
                        .top      = across.y,
                        .high     = across.h,
                        .own_top  = own.y,
                        .own_high = own.h,
                        .vertical = vertical};
    Mark marks[MAX_MARKS];
    int nmarks = p->text_only || f.kind != FRAG_TEXT || f.box->kind != BOX_TEXT || !p->h
                     ? 0
                     : paint_marks(p, &t, marks);
    if (!p->flat)
        shadows(p, &t);
    marked_text(p, &t, marks, nmarks);
    if (vertical) {
        canvas_restore(p->c);
        p->snap = snap;
    }
}

/**
 * Paint a text fragment of cont, which is at ox, oy, if it is in sight.
 * @param p (Painter*)
 * @param cont (const Box*)
 * @param f (const Frag*)
 * @param ox (f32)
 * @param oy (f32)
 * @return (void)
 */
void pt_text(Painter* p, const Box* cont, const Frag* f, f32 ox, f32 oy) {
    const ComputedStyle* cs = f->cs ? f->cs : f->box->cs;
    const Rect r            = pt_at(f->r, ox, oy);
    const Rect ink          = pt_text_ink(cs, r);
    if (cs->visibility != VIS_VISIBLE ||
        (!pt_meets(p->cull, ink) && !pt_meets(p->cull, pt_grow(r, cs->font_size)) &&
         !pt_meets(p->cull, pt_grow(r, deco_reach(f->box)))))
        return;
    if (((!f->run || !f->run->n) && f->r.w <= 0) || pt_off_page(p, r))
        return;
    if (p->h && p->h->instead && f->kind == FRAG_TEXT && !p->text_only && !cont->cs->writing_mode &&
        p->h->instead(p->h->ud, f->box, p->c, r, p->flat ? *p->flat : text_color(p, cs)))
        return;
    const bool notes = canvas_expect(p->c, ink);
    text_frag(p, cont, f, ox, oy);
    if (notes)
        canvas_restore(p->c);
}
