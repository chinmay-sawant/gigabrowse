#include "canvas.h"
#include "unicode.h"
#include "cssc.h"
#define CTX ((CanvasCtx*)w->self)
#define N(i) (w->a[i].d)

/**
 * Drop a reference to a shared font; NULL is allowed.
 * @param f (CFont*)
 * @return (void)
 */
void cfont_unref(CFont* f) {
    if (f && !--f->refs) {
        style_unref(f->cs);
        free((char*)f->text.p);
        free(f);
    }
}

/**
 * Append the serialized font shorthand, without line-height as the specification wants.
 * @param cs (const ComputedStyle*)
 * @param b (Buf*)
 * @return (void)
 */
static void font_text(const ComputedStyle* cs, Buf* b) {
    static const char* const caps[] = {"", "small-caps "};
    if (cs->font_style)
        buf_puts(b, cs->font_style == 1 ? S("italic ") : S("oblique "));
    if (cs->font_variant_caps == 1)
        buf_puts(b, str_c(caps[1]));
    if (cs->font_weight == 700)
        buf_puts(b, S("bold "));
    else if (cs->font_weight != 400)
        buf_printf(b, "%d ", cs->font_weight);

    static const struct {
        f32 v;
        const char* s;
    } k[] = {{50, "ultra-condensed"},   {62.5f, "extra-condensed"}, {75, "condensed"},
             {87.5f, "semi-condensed"}, {112.5f, "semi-expanded"},  {125, "expanded"},
             {150, "extra-expanded"},   {200, "ultra-expanded"}};

    for (size_t i = 0; i < ARRAY_LEN(k); i++)
        if (k[i].v == cs->font_stretch)
            buf_printf(b, "%s ", k[i].s);
    buf_printf(b, "%gpx ", (f64)cs->font_size);
    style_serialize(NULL, cs, S("font-family"), NULL, b);
}

/**
 * Does the value mean the same whatever the canvas inherits?
 * @param s (Str)
 * @return (bool)
 */
static bool absolute(Str s) {
    static const char* const rel[] = {"larger", "smaller", "bolder", "lighter",
                                      "var(",   "calc(",   "%",      "env("};
    for (size_t i = 0; i < ARRAY_LEN(rel); i++)
        if (str_find(s, str_c(rel[i])) >= 0)
            return false;
    for (size_t i = 0; i + 1 < s.n; i++)
        if ((ch_digit((u8)s.p[i]) || s.p[i] == '.') && ch_alpha((u8)s.p[i + 1]))
            return i + 2 < s.n && s.p[i + 1] == 'p' && s.p[i + 2] == 'x';
    return false;
}

/**
 * Parse a CSS font value for el; returns a new reference, or NULL when it is invalid.
 * @param w (Web*)
 * @param el (Element*)
 * @param s (Str)
 * @return (CFont*)
 */
static CFont* font_of(Web* w, Element* el, Str s) {
    static _Thread_local struct {
        Str key;
        CFont* f;
    } seen[32];

    bool abs = s.n < 200 && absolute(s);
    size_t k = str_hash(s) % ARRAY_LEN(seen);
    if (abs && seen[k].f && str_eq(seen[k].key, s)) {
        seen[k].f->refs++;
        return seen[k].f;
    }
    ComputedStyle *cs, *base = NULL;
    const ComputedStyle* parent = canvas_style(w, el);
    if (!parent) {
        parent = base = style_from_table((const CDecl[]){D(font, PX(10), KW(sans_serif)), {0}});
    }
    const ComputedStyle* root =
        base || !w->doc || !doc_element(w->doc) ? parent : canvas_style(w, doc_element(w->doc));
    bool ok = css_parse_font_in(s, parent, root ? root : parent, &cs);
    if (base)
        style_unref(base);
    if (!ok)
        return NULL;
    CFont* f = xcalloc(1, sizeof *f);
    Buf b    = {0};
    font_text(cs, &b);
    *f = (CFont){1, cs, {str_dupz(buf_str(&b)), b.n}};
    buf_free(&b);
    if (abs) {
        cfont_unref(seen[k].f);
        free((char*)seen[k].key.p);
        f->refs++;
        seen[k].f   = f;
        seen[k].key = (Str){str_dupz(s), s.n};
    }
    return f;
}

/**
 * Return the font of the state, borrowed; 10px sans-serif when none was set.
 * @param c (CanvasCtx*)
 * @return (CFont*)
 */
static CFont* the_font(CanvasCtx* c) {
    if (!c->st.font)
        c->st.font = font_of(c->o.w, ctx_el(c), S("10px sans-serif"));
    return c->st.font;
}

WEB_GET(CanvasTextDrawingStyles, font) {
    CFont* f = the_font(CTX);
    return web_str(w->w, f ? f->text : S("10px sans-serif"));
}

/**
 * Resolve a letterSpacing or wordSpacing text to px at the current font size; 0 when unset.
 * @param s (const CState*)
 * @param text (Str)
 * @param out (f32*)
 * @return (void)
 */
static void spacing(const CState* s, Str text, f32* out) {
    f32 v;
    if (text.p && css_parse_length(text, s->font ? s->font->cs->font_size : 10, &v))
        *out = v;
    else
        *out = 0;
}

WEB_SET(CanvasTextDrawingStyles, font) {
    CState* s = &CTX->st;
    CFont* f  = font_of(w->w, ctx_el(CTX), w->a[0].s);
    if (!f)
        return JS_UNDEFINED;
    cfont_unref(s->font);
    s->font = f;
    s->caps = f->cs->font_variant_caps == 1 ? WE_CanvasFontVariantCaps_small_caps : 0;

    static const struct {
        f32 v;
        u8 e;
    } k[] = {{50, 0},     {62.5f, 1}, {75, 2},  {87.5f, 3}, {100, 4},
             {112.5f, 5}, {125, 6},   {150, 7}, {200, 8}};

    for (size_t i = 0; i < ARRAY_LEN(k); i++)
        if (k[i].v == f->cs->font_stretch)
            s->stretch = k[i].e;
    spacing(s, s->letter_text, &s->letter);
    spacing(s, s->word_text, &s->word);
    return JS_UNDEFINED;
}

/**
 * Set letterSpacing or wordSpacing from the argument; an invalid length changes nothing.
 * @param w (WCall*)
 * @param text (Str*)
 * @param px (f32*)
 * @return (JSValue)
 */
static JSValue set_spacing(WCall* w, Str* text, f32* px) {
    f32 v;
    Str s = w->a[0].s;
    if (!css_parse_length(s, CTX->st.font ? CTX->st.font->cs->font_size : 10, &v))
        return JS_UNDEFINED;
    Decls* d = decls_parse(S(""), (Str){0});
    Buf b    = {0};
    if (decls_set(d, S("letter-spacing"), s, false)) {
        decls_get(d, S("letter-spacing"), &b);
        free((char*)text->p);
        *text = (Str){str_dupz(buf_str(&b)), b.n};
        *px   = v;
    }
    buf_free(&b);
    decls_free(d);
    return JS_UNDEFINED;
}

WEB_GET(CanvasTextDrawingStyles, letterSpacing) {
    return web_str(w->w, CTX->st.letter_text.p ? CTX->st.letter_text : S("0px"));
}

WEB_SET(CanvasTextDrawingStyles, letterSpacing) {
    return set_spacing(w, &CTX->st.letter_text, &CTX->st.letter);
}

WEB_GET(CanvasTextDrawingStyles, wordSpacing) {
    return web_str(w->w, CTX->st.word_text.p ? CTX->st.word_text : S("0px"));
}

WEB_SET(CanvasTextDrawingStyles, wordSpacing) {
    return set_spacing(w, &CTX->st.word_text, &CTX->st.word);
}

WEB_GET(CanvasTextDrawingStyles, lang) {
    return web_str(w->w, CTX->st.lang.p ? CTX->st.lang : S("inherit"));
}

WEB_SET(CanvasTextDrawingStyles, lang) {
    free((char*)CTX->st.lang.p);
    CTX->st.lang = (Str){str_dupz(w->a[0].s), w->a[0].s.n};
    return JS_UNDEFINED;
}

typedef struct TextLine {
    ShapedRun* runs;
    f32* x;
    int n;
    f32 width;
    bool rtl;
    FontMetrics fm;
    f32 size;
} TextLine;

/**
 * Fill in the OpenType features for a fontVariantCaps value; returns their number.
 * @param caps (int)
 * @param feats (FontFeature[2])
 * @return (int)
 */
static int caps_features(int caps, FontFeature feats[2]) {
    static const char* const tags[][2] = {
        {0}, {"smcp"}, {"smcp", "c2sc"}, {"pcap"}, {"pcap", "c2pc"}, {"unic"}, {"titl"}};
    int n = 0;
    while (n < 2 && caps < (int)ARRAY_LEN(tags) && tags[caps][n]) {
        memcpy(feats[n].tag, tags[caps][n], 4);
        feats[n++].value = 1;
    }
    return n;
}

typedef struct Seg {
    u32 s, e;
    u8 lev;
} Seg;

typedef VEC(Seg) Segs;

/**
 * Split text into pieces of one bidi level and put them in visual order (UAX #9, L2).
 * @param text (Str)
 * @param rtl (bool)
 * @param a (Arena*)
 * @return (Segs)
 */
static Segs bidi_segments(Str text, bool rtl, Arena* a) {
    u8* lev = arena_alloc(a, text.n + 1);
    uc_bidi_levels(text, rtl, lev);
    Segs seg = {0};
    u8 top = 0, low = 255;
    for (u32 i = 0; i < text.n;) {
        u32 s = i;
        while (i < text.n && lev[i] == lev[s])
            i++;
        vec_push(&seg, (Seg){s, i, lev[s]});
        top = MAX(top, lev[s]);
        if (lev[s] & 1)
            low = MIN(low, lev[s]);
    }
    for (int v = top; v >= low; v--)
        for (size_t i = 0; i < seg.n; i++) {
            size_t s = i;
            while (i < seg.n && seg.p[i].lev >= v)
                i++;
            for (size_t p = s, q = i; p + 1 < q; p++, q--) {
                Seg t        = seg.p[p];
                seg.p[p]     = seg.p[q - 1];
                seg.p[q - 1] = t;
            }
        }
    return seg;
}

/**
 * Shape text of mixed direction, piece by piece, into l->runs in visual order.
 * @param st (FontStack*)
 * @param text (Str)
 * @param o (ShapeOpts*)
 * @param a (Arena*)
 * @param l (TextLine*)
 * @return (void)
 */
static void shape_bidi(FontStack* st, Str text, ShapeOpts* o, Arena* a, TextLine* l) {
    Segs seg         = bidi_segments(text, l->rtl, a);
    ShapedRun** part = arena_array(a, ShapedRun*, seg.n);
    int *np = arena_array(a, int, seg.n), k = 0;
    for (size_t i = 0; i < seg.n; i++) {
        o->rtl  = seg.p[i].lev & 1;
        part[i] = text_shape(st, str_sub(text, seg.p[i].s, seg.p[i].e), o, a, &np[i]);
        l->n += np[i];
    }
    l->runs = arena_array(a, ShapedRun, l->n + 1);
    for (size_t i = 0; i < seg.n; i++)
        for (int j = 0; j < np[i]; j++)
            l->runs[k++] = part[i][j];
    vec_free(&seg);
}

/**
 * Describe the font to look up: that of the CSS value with fontStretch and lang of the state.
 * @param c (const CanvasCtx*)
 * @param f (const CFont*)
 * @param el (const ComputedStyle*)
 * @return (FontDesc)
 */
static FontDesc desc_of(const CanvasCtx* c, const CFont* f, const ComputedStyle* el) {
    static const f32 widths[] = {50, 62.5f, 75, 87.5f, 100, 112.5f, 125, 150, 200};
    FontDesc d;
    font_desc_of(f->cs, &d);
    d.stretch = widths[c->st.stretch];
    if (c->st.lang.p && !str_eq(c->st.lang, S("inherit")))
        d.lang = c->st.lang.n ? atom(c->st.lang) : 0;
    else if (el)
        d.lang = el->lang;
    return d;
}

/**
 * Shape text into one line in visual order, allocated in a; false when there is no font.
 * @param c (CanvasCtx*)
 * @param text (Str)
 * @param a (Arena*)
 * @param l (TextLine*)
 * @return (bool)
 */
static bool prepare(CanvasCtx* c, Str text, Arena* a, TextLine* l) {
    CFont* f = the_font(c);
    *l       = (TextLine){0};
    if (!f)
        return false;
    Web* w                  = c->o.w;
    const ComputedStyle* el = canvas_style(w, ctx_el(c));
    FontDesc d              = desc_of(c, f, el);
    l->rtl                  = c->st.dir == WE_CanvasDirection_rtl ||
             (c->st.dir == WE_CanvasDirection_inherit && el && el->direction);
    l->size     = d.size;
    FontSet* fs = w->page ? page_fonts(w->page) : NULL;
    if (w->page)
        page_need_fonts(w->page, &d, text);
    FontStack* st = fontstack_get(fs, &d);
    l->fm         = font_metrics(fontstack_primary(st), d.size);
    if (!text.n || !(d.size > 0))
        return true;
    char* z    = arena_alloc(a, text.n);
    bool plain = !l->rtl;
    for (size_t i = 0; i < text.n; i++) {
        z[i] = ch_ws((u8)text.p[i]) ? ' ' : text.p[i];
        plain &= (u8)text.p[i] < 0x80;
    }
    text.p = z;
    FontFeature feats[2];
    bool fast   = c->st.rendering == WE_CanvasTextRendering_optimizeSpeed;
    ShapeOpts o = {.letter_spacing = c->st.letter,
                   .word_spacing   = c->st.word,
                   .features       = feats,
                   .nfeatures      = caps_features(c->st.caps, feats),
                   .no_kerning =
                       c->st.kerning == WE_CanvasFontKerning_none || (fast && !c->st.kerning),
                   .no_ligatures = fast,
                   .lang         = d.lang};
    if (plain)
        l->runs = text_shape(st, text, &o, a, &l->n);
    else
        shape_bidi(st, text, &o, a, l);
    l->x = arena_array(a, f32, l->n + 1);
    for (int i = 0; i < l->n; i++) {
        l->x[i] = l->width;
        l->width += l->runs[i].width;
    }
    return true;
}

/**
 * Split the font size into em height above and below the baseline.
 * @param l (const TextLine*)
 * @param up (f32*)
 * @param down (f32*)
 * @return (void)
 */
static void em_box(const TextLine* l, f32* up, f32* down) {
    f32 h = l->fm.ascent + l->fm.descent;
    *up   = h > 0 ? l->fm.ascent * l->size / h : l->size;
    *down = l->size - *up;
}

/**
 * How far below the asked-for baseline the alphabetic one is.
 * @param c (const CanvasCtx*)
 * @param l (const TextLine*)
 * @return (f32)
 */
static f32 baseline_shift(const CanvasCtx* c, const TextLine* l) {
    f32 up, down;
    em_box(l, &up, &down);
    switch (c->st.baseline) {
    case WE_CanvasTextBaseline_top:
        return up;
    case WE_CanvasTextBaseline_hanging:
        return l->fm.ascent * 0.8f;
    case WE_CanvasTextBaseline_middle:
        return (up - down) / 2;
    case WE_CanvasTextBaseline_ideographic:
        return -l->fm.descent;
    case WE_CanvasTextBaseline_bottom:
        return -down;
    default:
        return 0;
    }
}

/**
 * Return the offset from the given x to the left edge of a line of this width.
 * @param c (const CanvasCtx*)
 * @param l (const TextLine*)
 * @param width (f32)
 * @return (f32)
 */
static f32 align_shift(const CanvasCtx* c, const TextLine* l, f32 width) {
    u8 a = c->st.align;
    if (a == WE_CanvasTextAlign_center)
        return -width / 2;
    if (a == WE_CanvasTextAlign_start)
        a = l->rtl ? WE_CanvasTextAlign_right : WE_CanvasTextAlign_left;
    if (a == WE_CanvasTextAlign_end)
        a = l->rtl ? WE_CanvasTextAlign_left : WE_CanvasTextAlign_right;
    return a == WE_CanvasTextAlign_right ? -width : 0;
}

typedef struct TextOp {
    const TextLine* l;
    CMat place;
    Arena* a;
} TextOp;

/**
 * CDrawFn that fills the glyphs of a TextOp.
 * @param c (CanvasCtx*)
 * @param base (CMat)
 * @param ud (void*)
 * @return (void)
 */
static void draw_text(CanvasCtx* c, CMat base, void* ud) {
    const TextOp* t = ud;
    Paint k;
    CMat inv, m = cm_mul(cm_mul(base, c->st.m), t->place);
    if (!cm_finite(m) || !ctx_paint(c, &c->st.fill, &k))
        return;
    if (k.kind != PAINT_COLOR) {
        if (!cm_invert(t->place, &inv))
            return;
        k.xf = mat_mul(cm_f(inv), k.xf);
    }
    canvas_set_transform(c->cv, cm_f(m));
    for (int i = 0; i < t->l->n; i++) {
        const ShapedRun* r = &t->l->runs[i];
        GlyphPos* g        = arena_array(t->a, GlyphPos, r->n + 1);
        f32 x              = t->l->x[i];
        for (int j = 0; j < r->n; j++) {
            g[j] = (GlyphPos){r->g[j].gid, x + r->g[j].dx, r->g[j].dy};
            x += r->g[j].adv;
        }
        canvas_draw_glyphs(c->cv, r->font, r->size, g, r->n, &k, r->synth_bold, r->synth_skew);
    }
}

/**
 * Implement fillText and strokeText, scaling the line down to maxWidth.
 * @param w (WCall*)
 * @param stroke (bool)
 * @return (JSValue)
 */
static JSValue text_op(WCall* w, bool stroke) {
    CanvasCtx* c = CTX;
    f64 x = N(1), y = N(2);
    bool has_max = w->argc > 3 && w->a[3].has;
    if (!isfinite(x) || !isfinite(y) || (has_max && !(N(3) > 0)))
        return JS_UNDEFINED;
    TextLine l;
    if (!prepare(c, w->a[0].s, &w->ar, &l) || !l.n)
        return JS_UNDEFINED;
    if (c->s)
        c->s->inked = true;
    f64 k      = has_max && l.width > N(3) ? N(3) / l.width : 1;
    CMat place = {
        k, 0, 0, 1, x + align_shift(c, &l, (f32)(l.width * k)), y + baseline_shift(c, &l)};
    if (!stroke) {
        Rect box = {-l.size, -l.fm.ascent - l.size, l.width + 2 * l.size,
                    l.fm.ascent + l.fm.descent + 2 * l.size};
        ctx_draw(c, mat_rect(cm_f(cm_mul(c->st.m, place)), box), draw_text,
                 &(TextOp){&l, place, &w->ar});
        return JS_UNDEFINED;
    }
    Path p = {0};
    CMat inv;
    Stroke s;
    const GlyphSource* src = gfx_glyph_source();
    if (!cm_invert(c->st.m, &inv))
        return JS_UNDEFINED;
    for (int i = 0; i < l.n; i++) {
        const ShapedRun* r = &l.runs[i];
        f32 gx             = l.x[i];
        for (int j = 0; j < r->n; gx += r->g[j++].adv) {
            Path q = {0};
            if (src->outline && src->outline(r->font, r->g[j].gid, &q))
                path_append(&p, &q,
                            cm_f(cm_mul(place, (CMat){r->size, 0, -r->synth_skew * r->size, r->size,
                                                      gx + r->g[j].dx, r->g[j].dy})));
            path_free(&q);
        }
    }
    ctx_stroke_of(c, &s);
    if (p.verbs.n)
        ctx_shape(c, &(ShapeOp){&p, c->st.m, false, &s, &c->st.stroke});
    path_free(&p);
    return JS_UNDEFINED;
}

WEB_OP(CanvasText, fillText) { return text_op(w, false); }

WEB_OP(CanvasText, strokeText) { return text_op(w, true); }

typedef struct TextMetrics {
    WebObj o;
    f64 v[12];
} TextMetrics;

enum {
    TM_width,
    TM_actualBoundingBoxLeft,
    TM_actualBoundingBoxRight,
    TM_fontBoundingBoxAscent,
    TM_fontBoundingBoxDescent,
    TM_actualBoundingBoxAscent,
    TM_actualBoundingBoxDescent,
    TM_emHeightAscent,
    TM_emHeightDescent,
    TM_hangingBaseline,
    TM_alphabeticBaseline,
    TM_ideographicBaseline
};

#define METRIC(I, name)                                                                            \
    WEB_GET(I, name) { return js_number(((TextMetrics*)w->self)->v[TM_##name]); }
METRIC(TextMetrics, width)
METRIC(TextMetrics, actualBoundingBoxLeft)
METRIC(TextMetrics, actualBoundingBoxRight)
METRIC(TextMetrics, fontBoundingBoxAscent)
METRIC(TextMetrics, fontBoundingBoxDescent)
METRIC(TextMetrics, actualBoundingBoxAscent)
METRIC(TextMetrics, actualBoundingBoxDescent)
METRIC(TextMetrics, emHeightAscent)
METRIC(TextMetrics, emHeightDescent)
METRIC(TextMetrics, hangingBaseline)
METRIC(TextMetrics, alphabeticBaseline)
METRIC(TextMetrics, ideographicBaseline)

/**
 * Return the ink bounds of a glyph in em, empty when it has no ink.
 * @param f (Font*)
 * @param gid (u32)
 * @param size (f32)
 * @return (Rect)
 */
static Rect glyph_box(Font* f, u32 gid, f32 size) {
    const GlyphSource* src = gfx_glyph_source();
    Rect box               = {0};
    Path q                 = {0};
    if (src->bitmap && src->bitmap(f, gid, size, &box) && !rect_empty(box))
        return box;
    if (src->outline && src->outline(f, gid, &q) && q.pts.n) {
        f32 x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
        Point cur      = {0, 0};
        const Point* p = q.pts.p;
#define PT(X, Y)                                                                                   \
    do {                                                                                           \
        f32 x_ = (X), y_ = (Y);                                                                    \
        x0 = MIN(x0, x_);                                                                          \
        x1 = MAX(x1, x_);                                                                          \
        y0 = MIN(y0, y_);                                                                          \
        y1 = MAX(y1, y_);                                                                          \
    } while (0)
        for (size_t i = 0; i < q.verbs.n; i++)
            switch (q.verbs.p[i]) {
            case PATH_MOVE:
                cur = *p++;
                break;
            case PATH_LINE:
                PT(cur.x, cur.y);
                cur = *p++;
                PT(cur.x, cur.y);
                break;
            case PATH_QUAD:
            case PATH_CUBIC: {
                bool cubic = q.verbs.p[i] == PATH_CUBIC;
                Point e    = p[cubic ? 2 : 1];
                PT(cur.x, cur.y);
                for (int k = 1; k < 16; k++) {
                    f32 t = (f32)k / 16, u = 1 - t;
                    if (cubic)
                        PT(u * u * u * cur.x + 3 * u * u * t * p[0].x + 3 * u * t * t * p[1].x +
                               t * t * t * e.x,
                           u * u * u * cur.y + 3 * u * u * t * p[0].y + 3 * u * t * t * p[1].y +
                               t * t * t * e.y);
                    else
                        PT(u * u * cur.x + 2 * u * t * p[0].x + t * t * e.x,
                           u * u * cur.y + 2 * u * t * p[0].y + t * t * e.y);
                }
                cur = e;
                PT(cur.x, cur.y);
                p += cubic ? 3 : 2;
                break;
            }
            default:
                break;
            }
        if (x1 > x0 && y1 > y0)
            box = (Rect){x0, y0, x1 - x0, y1 - y0};
    }
    path_free(&q);
    return box;
}

/**
 * Ink boxes by font and glyph: scripts measure the same letters again and again. Dropped when the
 * fonts of any page change.
 * @param f (Font*)
 * @param gid (u32)
 * @param size (f32)
 * @param gen (u32)
 * @return (Rect)
 */
static Rect glyph_box_cached(Font* f, u32 gid, f32 size, u32 gen) {
    static _Thread_local struct {
        Font* f;
        u32 gid, gen;
        Rect r;
    } seen[2048];

    size_t k = ((uintptr_t)f >> 4 ^ gid * 2654435761u) % ARRAY_LEN(seen);
    if (seen[k].f != f || seen[k].gid != gid || seen[k].gen != gen) {
        seen[k].r   = glyph_box(f, gid, size);
        seen[k].f   = f;
        seen[k].gid = gid;
        seen[k].gen = gen;
    }
    return seen[k].r;
}

WEB_OP(CanvasText, measureText) {
    CanvasCtx* c = CTX;
    TextLine l;
    TextMetrics* m = web_obj_new(w->w, WI_TextMetrics, sizeof *m);
    JSValue self   = m->o.self;
    if (!prepare(c, w->a[0].s, &w->ar, &l))
        return self;
    FontSet* fs = w->w->page ? page_fonts(w->w->page) : NULL;
    u32 gen     = (fs ? fontset_generation(fs) : 0) * 31 + (u32)((uintptr_t)fs >> 4);
    f32 x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY, up, down,
        ax = align_shift(c, &l, l.width), by = baseline_shift(c, &l);
    for (int i = 0; i < l.n; i++) {
        const ShapedRun* r = &l.runs[i];
        f32 x              = l.x[i];
        for (int j = 0; j < r->n; x += r->g[j++].adv) {
            Rect b = glyph_box_cached(r->font, r->g[j].gid, r->size, gen);
            if (rect_empty(b))
                continue;
            f32 gx = x + r->g[j].dx, gy = r->g[j].dy;
            x0 = MIN(x0, gx + b.x * r->size);
            x1 = MAX(x1, gx + (b.x + b.w) * r->size);
            y0 = MIN(y0, gy + b.y * r->size);
            y1 = MAX(y1, gy + (b.y + b.h) * r->size);
        }
    }
    if (!(x1 > x0))
        x0 = x1 = y0 = y1 = 0;
    em_box(&l, &up, &down);
    m->v[TM_width]                    = l.width;
    m->v[TM_actualBoundingBoxLeft]    = -(x0 + ax);
    m->v[TM_actualBoundingBoxRight]   = x1 + ax;
    m->v[TM_actualBoundingBoxAscent]  = -(y0 + by);
    m->v[TM_actualBoundingBoxDescent] = y1 + by;
    m->v[TM_fontBoundingBoxAscent]    = l.fm.ascent - by;
    m->v[TM_fontBoundingBoxDescent]   = l.fm.descent + by;
    m->v[TM_emHeightAscent]           = up - by;
    m->v[TM_emHeightDescent]          = down + by;
    m->v[TM_hangingBaseline]          = l.fm.ascent * 0.8 - by;
    m->v[TM_alphabeticBaseline]       = -by;
    m->v[TM_ideographicBaseline]      = -l.fm.descent - by;
    for (int i = 0; i < 12; i++)
        if (m->v[i] == 0)
            m->v[i] = 0;
    return self;
}
