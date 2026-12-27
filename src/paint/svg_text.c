#include "svg_int.h"
#include "unicode.h"

typedef struct Span {
    Element* e;
    const ComputedStyle* cs;
    int up;
    u32 c0, c1;
    Element* path;
    f32 shift;
    f32 ascent, descent;
} Span;

typedef struct Ch {
    u32 off;
    u8 len, units;
    int span;
    f32 x, y, dx, dy, rot;
} Ch;

typedef struct Gl {
    Font* font;
    f32 size, bold, skew;
    u32 gid, ci;
    int span, chunk;
    f32 ox, oy, gx, gy, adv, rot, sx;
    bool hide, upright;
} Gl;

typedef struct Chunk {
    int g0, g1;
    u32 ci;
    bool abs;
    Element* path;
    int span;
} Chunk;

struct TextLayout {
    Element* e;
    Span* sp;
    int nsp;
    Ch* ch;
    u32 nch;
    Gl* g;
    int ng;
    bool vertical, have_box;
    Rect box;
};

enum { MAX_CHARS = 200000, MAX_SPAN_DEPTH = 200 };

typedef struct Collect {
    Cx* cx;
    Buf buf;
    VEC(Ch) ch;
    VEC(Span) sp;
    bool space;
} Collect;

/**
 * Tell whether an element is a <textPath>.
 * @param e (const Element*)
 * @return (bool)
 */
static bool is_textpath(const Element* e) { return e->tag == T_textPath && e->ns == NS_SVG; }

/**
 * Tell whether white space is kept, by white-space or the nearest xml:space.
 * @param e (const Element*)
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool preserved(const Element* e, const ComputedStyle* cs) {
    if (cs->white_space_collapse)
        return true;
    for (const Node* n = &e->n; is_el(n); n = n->parent) {
        const Attr* a = el_attr((const Element*)n, sv_n.xml_space);
        if (a)
            return str_eq(a->value, S("preserve"));
    }
    return false;
}

/**
 * Append the characters of a text node, case transformed and white space collapsed.
 * @param c (Collect*)
 * @param s (Str)
 * @param span (int)
 * @param keep (bool)
 * @param transform (u8)
 * @return (void)
 */
static void put_text_node(Collect* c, Str s, int span, bool keep, u8 transform) {
    char* conv = NULL;
    if (transform & 3 && s.n) {
        size_t n = utf8_to_utf16_len(s), m;
        u16* u   = xreallocarray(NULL, n + 1, sizeof *u);
        utf8_to_utf16(s, u);
        u16* v = uc_convert_case(u, n,
                                 (transform & 3) == 1   ? UC_UPPER
                                 : (transform & 3) == 2 ? UC_LOWER
                                                        : UC_TITLE,
                                 (Str){0}, &m);
        Buf b  = {0};
        utf16_to_utf8(v, m, &b);
        free(u);
        free(v);
        conv = b.p;
        s    = buf_str(&b);
    }
    for (const char *p = s.p, *e = s.p + s.n; p < e && c->ch.n < MAX_CHARS;) {
        u32 cp  = utf8_next(&p, e);
        bool ws = cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f';
        if (ws) {
            if (c->space && !keep)
                continue;
            cp = ' ';
        }
        c->space = ws && !keep;
        u32 off  = (u32)c->buf.n;
        buf_put_cp(&c->buf, cp);
        vec_push(&c->ch, (Ch){off, (u8)(c->buf.n - off), cp > 0xFFFF ? 2 : 1, span, NAN, NAN, NAN,
                              NAN, NAN});
    }
    free(conv);
}

/**
 * Descendants have been through here already, so what they set stays.
 * @param c (Collect*)
 * @param s (const Span*)
 * @return (void)
 */
static void put_positions(Collect* c, const Span* s) {
    const Atom names[5] = {A_x, A_y, sv_n.dx, sv_n.dy, sv_n.rotate};
    for (int k = 0; k < 5; k++) {
        const Attr* a = el_attr(s->e, names[k]);
        if (!a)
            continue;
        const char *p = a->value.p, *e = p + a->value.n;
        f32 last = NAN, basis = k == 0 || k == 2 ? c->cx->vw : c->cx->vh;
        for (u32 i = s->c0; i < s->c1; i++) {
            Ch* ch    = &c->ch.p[i];
            f32 *slot = k == 0   ? &ch->x
                        : k == 1 ? &ch->y
                        : k == 2 ? &ch->dx
                        : k == 3 ? &ch->dy
                                 : &ch->rot,
                v;
            while (p < e && (ch_ws((u8)*p) || *p == ','))
                p++;
            if (p >= e) {
                if (k < 4 || isnan(last))
                    break;
                v = last;
            } else {
                const char* q = p;
                while (q < e && !ch_ws((u8)*q) && *q != ',')
                    q++;
                if (!sv_len(c->cx, s->cs, str_n(p, (size_t)(q - p)), basis, &v))
                    break;
                p    = q;
                last = v;
            }
            if (isnan(*slot))
                *slot = v;
        }
    }
}

/**
 * Return how far above the alphabetic baseline a dominant-baseline value lies, in px.
 * @param cx (const Cx*)
 * @param cs (const ComputedStyle*)
 * @param m (FontMetrics)
 * @param which (int)
 * @return (f32)
 */
static f32 baseline_of(const Cx* cx, const ComputedStyle* cs, FontMetrics m, int which) {
    UNUSED(cx);
    UNUSED(cs);
    switch (which) {
    case 1:
    case 3:
    case 12:
        return -m.descent;
    case 4:
        return m.x_height / 2;
    case 5:
        return (m.ascent - m.descent) / 2;
    case 6:
        return m.ascent / 2;
    case 7:
        return m.ascent * 0.8f;
    case 8:
    case 13:
        return m.ascent;
    default:
        return 0;
    }
}

/**
 * Return the font stack of a style, owned by the font set.
 * @param cx (const Cx*)
 * @param cs (const ComputedStyle*)
 * @return (FontStack*)
 */
static FontStack* stack_of(const Cx* cx, const ComputedStyle* cs) {
    FontDesc d;
    font_desc_of(cs, &d);
    return fontstack_get(cx->fs, &d);
}

/**
 * Set the ascent, descent and baseline-shift of a span, shifts adding up from its parent.
 * @param cx (Cx*)
 * @param s (Span*)
 * @param up (const Span*)
 * @return (void)
 */
static void span_metrics(Cx* cx, Span* s, const Span* up) {
    FontMetrics m = font_metrics(fontstack_primary(stack_of(cx, s->cs)), s->cs->font_size);
    s->ascent     = m.ascent;
    s->descent    = m.descent;
    f32 shift     = 0;
    if (up) {
        const Span* p = up;
        Str b         = style_text(s->cs, PROP_baseline_shift);
        shift         = p->shift;
        f32 v;
        if (str_eq(b, S("sub")))
            shift += p->cs->font_size / 5 + 1;
        else if (str_eq(b, S("super")))
            shift -= p->cs->font_size / 3 + 1;
        else if (b.n && sv_len(cx, s->cs, b, s->cs->font_size, &v))
            shift -= v;
    }
    s->shift = shift;
}

/**
 * Return how far down alignment-baseline or dominant-baseline moves the glyphs of a span.
 * @param cx (Cx*)
 * @param s (const Span*)
 * @return (f32)
 */
static f32 own_baseline(Cx* cx, const Span* s) {
    static const char* const names[] = {"",        "text-bottom", "alphabetic",   "ideographic",
                                        "middle",  "central",     "mathematical", "hanging",
                                        "text-top"};
    Str a                            = style_text(s->cs, PROP_alignment_baseline);
    int which                        = s->cs->dominant_baseline;
    if (a.n && s->up >= 0) {
        for (int i = 1; i < (int)ARRAY_LEN(names); i++)
            if (str_eq(a, str_c(names[i])))
                which = i;
        if (str_eq(a, S("before-edge")) || str_eq(a, S("text-before-edge")))
            which = 8;
        if (str_eq(a, S("after-edge")) || str_eq(a, S("text-after-edge")))
            which = 1;
    }
    if (!which)
        return 0;
    return baseline_of(
        cx, s->cs, font_metrics(fontstack_primary(stack_of(cx, s->cs)), s->cs->font_size), which);
}

/**
 * Add the spans and characters of e and its descendants, with the positions they set.
 * @param c (Collect*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param up (int)
 * @param path (Element*)
 * @param depth (int)
 * @return (void)
 */
static void collect(Collect* c, Element* e, const ComputedStyle* cs, int up, Element* path,
                    int depth) {
    int me = (int)c->sp.n;
    Span s = {.e = e, .cs = cs, .up = up, .c0 = (u32)c->ch.n, .path = path};
    span_metrics(c->cx, &s, up >= 0 ? &c->sp.p[up] : NULL);
    vec_push(&c->sp, s);
    bool keep = preserved(e, cs);
    for (Node* n = e->n.first; n; n = n->next) {
        if (is_text(n)) {
            if (cs->text_transform != 0 || as_text(n)->data.n)
                put_text_node(c, buf_str(&as_text(n)->data), me, keep, cs->text_transform);
            continue;
        }
        Element* k = as_el(n);
        if (!k || k->ns != NS_SVG || depth >= MAX_SPAN_DEPTH || !sv_spend(c->cx) ||
            !sv_conditions(k))
            continue;
        bool tp = is_textpath(k);
        if (k->tag != T_tspan && k->tag != T_a && !tp)
            continue;
        const ComputedStyle* kcs = sv_style(c->cx, k, cs);
        if (!kcs || kcs->display == DISP_NONE)
            continue;
        Element* kp = path;
        if (tp) {
            kp = sv_ref(c->cx, k, sv_href(k));
            if (!kp || !sv_is_shape(kp))
                continue;
        }
        collect(c, k, kcs, me, kp, depth + 1);
    }
    c->sp.p[me].c1 = (u32)c->ch.n;
    if (e->tag != T_textPath)
        put_positions(c, &c->sp.p[me]);
}

typedef struct Track {
    Point* p;
    f32* at;
    int n;
    f32 len;
    f32 scale;
    bool closed;
} Track;

/**
 * Flatten a shape into points with their distances along it, in the arena; n is 0 without one.
 * @param cx (Cx*)
 * @param e (Element*)
 * @return (Track*)
 */
static Track* track_of(Cx* cx, Element* e) {
    Path p = {0}, q = {0};
    const ComputedStyle* cs = style_of(cx->se, e);
    Track* t                = arena_new(&cx->sh->a, Track);
    if (!cs || !sv_shape(cx, e, cs, &p)) {
        path_free(&p);
        return t;
    }
    path_append(&q, &p, sv_css_transform(cx, e, cs));
    VEC(Point) v = {0};
    VEC(f32) at  = {0};
    f32 len      = 0;
    Point cur = {0, 0}, start = cur;
    for (size_t i = 0, k = 0; i < q.verbs.n && v.n < 1000000; i++) {
        u8 verb        = q.verbs.p[i];
        const Point* a = &q.pts.p[k];
        int n          = verb == PATH_QUAD || verb == PATH_CUBIC ? 24 : 1;
        if (verb == PATH_MOVE) {
            cur = start = a[0];
            k++;
            vec_push(&v, cur);
            vec_push(&at, len);
            continue;
        }
        for (int j = 1; j <= n; j++) {
            f32 u = (f32)j / (f32)n, w = 1 - u;
            Point x = verb == PATH_CLOSE  ? start
                      : verb == PATH_LINE ? a[0]
                      : verb == PATH_QUAD
                          ? (Point){w * w * cur.x + 2 * w * u * a[0].x + u * u * a[1].x,
                                    w * w * cur.y + 2 * w * u * a[0].y + u * u * a[1].y}
                          : (Point){w * w * w * cur.x + 3 * w * w * u * a[0].x +
                                        3 * w * u * u * a[1].x + u * u * u * a[2].x,
                                    w * w * w * cur.y + 3 * w * w * u * a[0].y +
                                        3 * w * u * u * a[1].y + u * u * u * a[2].y};
            Point z = vec_last(&v);
            f32 d   = hypotf(x.x - z.x, x.y - z.y);
            if (d > 0) {
                len += d;
                vec_push(&v, x);
                vec_push(&at, len);
            }
        }
        if (verb == PATH_CLOSE)
            cur = start;
        else {
            int m = verb == PATH_LINE ? 1 : verb == PATH_QUAD ? 2 : 3;
            cur   = a[m - 1];
            k += (size_t)m;
        }
    }
    if (v.n && isfinite(len)) {
        t->n  = (int)v.n;
        t->p  = arena_array(&cx->sh->a, Point, v.n);
        t->at = arena_array(&cx->sh->a, f32, v.n);
        memcpy(t->p, v.p, v.n * sizeof *v.p);
        memcpy(t->at, at.p, v.n * sizeof *at.p);
        t->len   = len;
        f32 pl   = sv_attr_num(e, sv_n.pathLength, -1);
        t->scale = pl > 0 ? len / pl : 1;
    }
    vec_free(&v);
    vec_free(&at);
    path_free(&p);
    path_free(&q);
    return t;
}

/**
 * Find the point and direction at a distance along a track; false beyond its ends.
 * @param t (const Track*)
 * @param s (f32)
 * @param pt (Point*)
 * @param ang (f32*)
 * @return (bool)
 */
static bool track_at(const Track* t, f32 s, Point* pt, f32* ang) {
    if (t->n < 2 || !(s >= 0 && s <= t->len))
        return false;
    int lo = 1, hi = t->n - 1;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (t->at[m] >= s)
            hi = m;
        else
            lo = m + 1;
    }
    while (lo < t->n - 1 && t->at[lo] == t->at[lo - 1])
        lo++;
    Point a = t->p[lo - 1], b = t->p[lo];
    f32 d = t->at[lo] - t->at[lo - 1], f = d > 0 ? (s - t->at[lo - 1]) / d : 0;
    *pt  = (Point){a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f};
    *ang = atan2f(b.y - a.y, b.x - a.x);
    return true;
}

typedef struct Seg {
    u32 c0, c1;
    int span;
    u8 level;
} Seg;

typedef VEC(Gl) GlList;

/**
 * Return the index of the character that holds byte off.
 * @param ch (const Ch*)
 * @param n (u32)
 * @param off (u32)
 * @return (u32)
 */
static u32 char_at(const Ch* ch, u32 n, u32 off) {
    u32 lo = 0, hi = n;
    while (hi - lo > 1) {
        u32 m = (lo + hi) / 2;
        if (ch[m].off <= off)
            lo = m;
        else
            hi = m;
    }
    return lo;
}

/**
 * Shape the characters c0..c1 in visual order and append their glyphs, moving the pen.
 * @param cx (Cx*)
 * @param t (TextLayout*)
 * @param text (Str)
 * @param levels (const u8*)
 * @param c0 (u32)
 * @param c1 (u32)
 * @param pen (Point*)
 * @param out (GlList*)
 * @param chunk (int)
 * @return (void)
 */
static void place_chunk(Cx* cx, TextLayout* t, Str text, const u8* levels, u32 c0, u32 c1,
                        Point* pen, GlList* out, int chunk) {
    VEC(Seg) sg = {0};
    for (u32 i = c0; i < c1;) {
        u32 j = i + 1;
        u8 lv = levels[t->ch[i].off];
        while (j < c1 && t->ch[j].span == t->ch[i].span && levels[t->ch[j].off] == lv)
            j++;
        vec_push(&sg, (Seg){i, j, t->ch[i].span, lv});
        i = j;
    }
    u8 top = 0, low = 255;
    for (size_t i = 0; i < sg.n; i++) {
        top = MAX(top, sg.p[i].level);
        if (sg.p[i].level & 1)
            low = MIN(low, sg.p[i].level);
    }
    for (int lv = top; lv >= low && lv > 0; lv--)
        for (size_t i = 0; i < sg.n;) {
            if (sg.p[i].level < lv) {
                i++;
                continue;
            }
            size_t j = i;
            while (j < sg.n && sg.p[j].level >= lv)
                j++;
            for (size_t a = i, b = j - 1; a < b; a++, b--) {
                Seg s   = sg.p[a];
                sg.p[a] = sg.p[b];
                sg.p[b] = s;
            }
            i = j;
        }
    if (!isnan(t->ch[c0].dx))
        pen->x += t->ch[c0].dx;
    if (!isnan(t->ch[c0].dy))
        pen->y += t->ch[c0].dy;
    f32 rot0 = NAN;
    for (size_t i = 0; i < sg.n; i++) {
        const Seg* s            = &sg.p[i];
        const Span* sp          = &t->sp[s->span];
        const ComputedStyle* cs = sp->cs;
        FontStack* st           = stack_of(cx, cs);
        ShapeOpts o             = {.rtl            = s->level & 1,
                                   .letter_spacing = cs->letter_spacing,
                                   .word_spacing   = cs->word_spacing,
                                   .features       = cs->font_features,
                                   .nfeatures      = cs->nfont_features,
                                   .no_kerning     = cs->font_kerning == 2,
                                   .lang           = cs->lang};
        u32 b0 = t->ch[s->c0].off, b1 = t->ch[s->c1 - 1].off + t->ch[s->c1 - 1].len;
        int nr;
        ShapedRun* r = text_shape(st, str_sub(text, b0, b1), &o, &cx->sh->a, &nr);
        f32 shift    = sp->shift + own_baseline(cx, sp);
        u32 last     = ~0u;
        for (int k = 0; k < nr; k++)
            for (int q = 0; q < r[k].n; q++) {
                const ShapedGlyph* sgp = &r[k].g[q];
                u32 ci                 = char_at(t->ch, t->nch, b0 + sgp->cluster);
                const Ch* ch           = &t->ch[ci];
                if (ci != last && ci != c0) {
                    if (!isnan(ch->dx))
                        pen->x += ch->dx;
                    if (!isnan(ch->dy))
                        pen->y += ch->dy;
                }
                last = ci;
                rot0 = isnan(ch->rot) ? 0 : ch->rot;
                Gl g = {.font  = r[k].font,
                        .size  = r[k].size,
                        .bold  = r[k].synth_bold,
                        .skew  = r[k].synth_skew,
                        .gid   = sgp->gid,
                        .ci    = ci,
                        .span  = s->span,
                        .chunk = chunk,
                        .ox    = pen->x,
                        .oy    = pen->y + shift,
                        .gx    = sgp->dx,
                        .gy    = sgp->dy,
                        .adv   = sgp->adv,
                        .rot   = rot0 * (f32)M_PI / 180,
                        .sx    = 1};
                if (t->vertical) {
                    const char* p = text.p + ch->off;
                    u32 cp        = utf8_next(&p, text.p + text.n);
                    f32 mid       = (sp->ascent - sp->descent) / 2;
                    if (uc_east_asian_wide(cp)) {
                        f32 va    = font_vert_advance(r[k].font, sgp->gid, r[k].size);
                        g.upright = true;
                        g.ox      = pen->x - font_advance(r[k].font, sgp->gid, r[k].size) / 2;
                        g.oy      = pen->y + va / 2 + mid;
                        g.adv     = va + cs->letter_spacing;
                    } else {
                        g.rot += (f32)M_PI / 2;
                        g.ox = pen->x - mid + shift;
                        g.oy = pen->y;
                    }
                    pen->y += g.adv;
                } else
                    pen->x += g.adv;
                vec_push(out, g);
            }
    }
    vec_free(&sg);
}

/**
 * Return the coordinate of a glyph that runs along the line.
 * @param t (const TextLayout*)
 * @param g (Gl*)
 * @return (f32*)
 */
static f32* along(const TextLayout* t, Gl* g) { return t->vertical ? &g->oy : &g->ox; }

/**
 * textLength: stretch the space between characters, or everything.
 * @param cx (Cx*)
 * @param t (TextLayout*)
 * @param ck (const Chunk*)
 * @param s (const Span*)
 * @return (void)
 */
static void fit_length(Cx* cx, TextLayout* t, const Chunk* ck, const Span* s) {
    f32 want;
    const Attr* a = el_attr(s->e, sv_n.textLength);
    if (!a || !sv_len(cx, s->cs, a->value, sv_basis(cx, t->vertical ? AX_Y : AX_X), &want) ||
        want < 0)
        return;
    int lo = -1, hi = -1, gaps = 0;
    for (int i = 0; i < t->ng; i++) {
        if (t->g[i].ci < s->c0 || t->g[i].ci >= s->c1)
            continue;
        if (lo < 0)
            lo = i;
        else if (t->g[i].ci != t->g[hi].ci)
            gaps++;
        hi = i;
    }
    if (lo < 0)
        return;
    f32 from = *along(t, &t->g[lo]), have = *along(t, &t->g[hi]) + t->g[hi].adv - from,
        extra = want - have;
    if (!(have > 0) || !isfinite(want))
        return;
    bool glyphs = sv_keyword(s->e, sv_n.lengthAdjust, "spacingAndGlyphs");
    int k       = 0;
    for (int i = lo; i < t->ng; i++) {
        Gl* g  = &t->g[i];
        f32* p = along(t, g);
        if (i > hi) {
            if (i > 0 && g->chunk != t->g[i - 1].chunk && ck[g->chunk].abs)
                break;
            *p += extra;
            continue;
        }
        if (glyphs) {
            f32 z = want / have;
            *p    = from + (*p - from) * z;
            g->adv *= z;
            g->sx *= z;
        } else {
            if (i > lo && g->ci != t->g[i - 1].ci)
                k++;
            if (gaps)
                *p += extra * (f32)k / (f32)gaps;
        }
    }
}

typedef VEC(Chunk) Chunks;

/**
 * Lay out the characters of a text into chunks, whose glyphs go to t; the result is for vec_free.
 * @param cx (Cx*)
 * @param t (TextLayout*)
 * @param text (Str)
 * @param levels (const u8*)
 * @return (Chunks)
 */
static Chunks make_chunks(Cx* cx, TextLayout* t, Str text, const u8* levels) {
    GlList gl = {0};
    Chunks ck = {0};
    Point pen = {0, 0};
    for (u32 i = 0; i < t->nch;) {
        const Ch* ch  = &t->ch[i];
        Element* path = t->sp[ch->span].path;
        Element* last = i ? t->sp[t->ch[i - 1].span].path : NULL;
        Chunk k       = {.g0   = (int)gl.n,
                         .ci   = i,
                         .path = path,
                         .span = ch->span,
                         .abs  = i == 0 || !isnan(ch->x) || path != NULL};
        if (path && last != path)
            pen = (Point){0, 0};
        if (!path && last) {
            const Track* tr = track_of(cx, last);
            f32 a;
            if (tr->n)
                track_at(tr, tr->len, &pen, &a);
        }
        if (!isnan(ch->x))
            pen.x = ch->x;
        if (!isnan(ch->y) && !path)
            pen.y = ch->y;
        u32 j = i + 1;
        for (; j < t->nch; j++) {
            const Ch* q = &t->ch[j];
            if (t->sp[q->span].path != path)
                break;
            if (isnan(q->x) && (isnan(q->y) || path))
                continue;
            const char* p = text.p + q->off;
            if (!uc_is_combining(utf8_next(&p, text.p + text.n)))
                break;
        }
        place_chunk(cx, t, text, levels, i, j, &pen, &gl, (int)ck.n);
        k.g1 = (int)gl.n;
        vec_push(&ck, k);
        i = j;
    }
    t->ng = (int)gl.n;
    t->g  = arena_array(&cx->sh->a, Gl, gl.n + 1);
    if (gl.n)
        memcpy(t->g, gl.p, gl.n * sizeof(Gl));
    vec_free(&gl);
    return ck;
}

/**
 * Compute how far text-anchor moves a chunk along its line; false if the chunk has no extent.
 * @param t (TextLayout*)
 * @param k (const Chunk*)
 * @param move (f32*)
 * @return (bool)
 */
static bool anchor_shift(TextLayout* t, const Chunk* k, f32* move) {
    const ComputedStyle* cs = t->sp[k->span].cs;
    f32 lo = INFINITY, hi = -INFINITY;
    for (int q = k->g0; q < k->g1; q++) {
        const f32 p = *along(t, &t->g[q]);
        lo          = MIN(lo, MIN(p, p + t->g[q].adv));
        hi          = MAX(hi, MAX(p, p + t->g[q].adv));
    }
    if (!(hi >= lo))
        return false;
    u8 anchor = cs->text_anchor;
    if (cs->direction && anchor != 1)
        anchor = anchor ? 0 : 2;
    *move = anchor == 1 ? -(hi - lo) / 2 : anchor == 2 ? -(hi - lo) : 0;
    return true;
}

/**
 * Return the startOffset of the textPath that a chunk is on, in units of its track.
 * @param cx (Cx*)
 * @param t (const TextLayout*)
 * @param k (const Chunk*)
 * @param tr (const Track*)
 * @return (f32)
 */
static f32 start_offset(Cx* cx, const TextLayout* t, const Chunk* k, const Track* tr) {
    const Span* sp = &t->sp[k->span];
    while (sp->up >= 0 && !is_textpath(sp->e))
        sp = &t->sp[sp->up];
    const Attr* so = el_attr(sp->e, sv_n.startOffset);
    f32 v;
    return so && sv_len(cx, sp->cs, so->value, tr->len / tr->scale, &v) ? v * tr->scale : 0;
}

/**
 * Put a glyph that is laid out along a line on a track, or hide it beyond the ends.
 * @param t (TextLayout*)
 * @param g (Gl*)
 * @param tr (const Track*)
 * @return (void)
 */
static void bend_glyph(TextLayout* t, Gl* g, const Track* tr) {
    const f32 half = g->adv / 2, s = *along(t, g) + half, off = t->vertical ? g->ox : g->oy;
    Point p;
    f32 a;
    if (!track_at(tr, s, &p, &a)) {
        g->hide = true;
        return;
    }
    g->ox = p.x - half * cosf(a) - off * sinf(a);
    g->oy = p.y - half * sinf(a) + off * cosf(a);
    g->rot += a - (t->vertical && !g->upright ? (f32)M_PI / 2 : 0);
}

/**
 * Lay out a <text>: characters, chunks, glyphs, anchors and paths. The result is in the arena.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @return (TextLayout*)
 */
TextLayout* sv_text(Cx* cx, Element* e, const ComputedStyle* cs) {
    TextLayout* t = arena_new(&cx->sh->a, TextLayout);
    t->e          = e;
    Collect c     = {.cx = cx, .space = true};
    collect(&c, e, cs, -1, NULL, 0);
    if (c.space && c.ch.n) {
        c.ch.n--;
        c.buf.n = c.ch.p[c.ch.n].off;
    }
    t->nch = (u32)c.ch.n;
    t->nsp = (int)c.sp.n;
    t->sp  = arena_array(&cx->sh->a, Span, t->nsp + 1);
    memcpy(t->sp, c.sp.p, c.sp.n * sizeof(Span));
    for (int i = 0; i < t->nsp; i++) {
        t->sp[i].c0 = MIN(t->sp[i].c0, t->nch);
        t->sp[i].c1 = MIN(t->sp[i].c1, t->nch);
    }
    t->ch = arena_array(&cx->sh->a, Ch, t->nch + 1);
    if (t->nch)
        memcpy(t->ch, c.ch.p, c.ch.n * sizeof(Ch));
    t->vertical    = cs->writing_mode != 0;
    const Str text = arena_str(&cx->sh->a, buf_str(&c.buf));
    vec_free(&c.ch);
    vec_free(&c.sp);
    buf_free(&c.buf);
    if (!t->nch)
        return t;
    u8* levels = arena_alloc(&cx->sh->a, text.n + 1);
    uc_bidi_levels(text, cs->direction, levels);
    Chunks ck = make_chunks(cx, t, text, levels);
    for (int i = t->nsp - 1; i >= 0; i--)
        fit_length(cx, t, ck.p, &t->sp[i]);
    const Track* tr      = NULL;
    const Element* tr_of = NULL;
    for (size_t i = 0; i < ck.n; i++) {
        const Chunk* k = &ck.p[i];
        f32 move;
        if (!anchor_shift(t, k, &move))
            continue;
        if (k->path) {
            if (tr_of != k->path) {
                tr    = track_of(cx, k->path);
                tr_of = k->path;
            }
            move += start_offset(cx, t, k, tr);
        }
        for (int q = k->g0; q < k->g1; q++) {
            *along(t, &t->g[q]) += move;
            if (k->path)
                bend_glyph(t, &t->g[q], tr);
        }
    }
    vec_free(&ck);
    return t;
}

/**
 * Return the matrix from the space of a glyph, its origin on the baseline, to user space.
 * @param g (const Gl*)
 * @return (Mat)
 */
static Mat glyph_mat(const Gl* g) {
    f32 c = cosf(g->rot), s = sinf(g->rot);
    return (Mat){c * g->sx, s * g->sx, -s, c, g->ox, g->oy};
}

/**
 * Return the cell of a glyph in its own space: the advance by the ascent and descent.
 * @param t (const TextLayout*)
 * @param g (const Gl*)
 * @return (Rect)
 */
static Rect cell_of(const TextLayout* t, const Gl* g) {
    const Span* s = &t->sp[g->span];
    f32 w         = g->upright ? g->size : g->sx != 0 ? g->adv / g->sx : 0;
    return (Rect){MIN(0, w), -s->ascent, fabsf(w), s->ascent + s->descent};
}

/**
 * Append the outline of a glyph, mapped to user space and then by m.
 * @param g (const Gl*)
 * @param m (Mat)
 * @param out (Path*)
 * @return (void)
 */
static void outline_of(const Gl* g, Mat m, Path* out) {
    Path p                 = {0};
    const GlyphSource* src = gfx_glyph_source();
    if (src->outline && src->outline(g->font, g->gid, &p))
        path_append(out, &p,
                    mat_mul(mat_mul(mat_mul(m, glyph_mat(g)), mat_translate(g->gx, g->gy)),
                            (Mat){g->size, 0, -g->skew * g->size, g->size, 0, 0}));
    path_free(&p);
}

/**
 * Join the cells of all glyphs, mapped by m, to acc, wider for strokes and overhanging ink.
 * @param cx (Cx*)
 * @param t (TextLayout*)
 * @param parts (int)
 * @param m (Mat)
 * @param acc (Rect*)
 * @return (void)
 */
void sv_text_bounds(Cx* cx, TextLayout* t, int parts, Mat m, Rect* acc) {
    for (int i = 0; i < t->ng; i++) {
        const Gl* g = &t->g[i];
        if (g->hide)
            continue;
        Rect r = cell_of(t, g);
        if (parts & SVG_BOX_STROKE && t->sp[g->span].cs->stroke_kind) {
            f32 w = len_resolve(t->sp[g->span].cs->stroke_width, sv_basis(cx, AX_D));
            r.x -= w;
            r.y -= w;
            r.w += 2 * w;
            r.h += 2 * w;
        }
        if (parts & SVG_BOX_MARKERS) {
            f32 o = g->size * 0.5f;
            r.x -= o;
            r.y -= o;
            r.w += 2 * o;
            r.h += 2 * o;
        }
        rect_join(acc, mat_rect(mat_mul(m, glyph_mat(g)), r));
    }
}

/**
 * Return the fill box of the whole text, computed once.
 * @param cx (Cx*)
 * @param t (TextLayout*)
 * @return (const Rect*)
 */
static const Rect* text_box(Cx* cx, TextLayout* t) {
    if (!t->have_box) {
        Rect r = {0, 0, -1, -1};
        sv_text_bounds(cx, t, SVG_BOX_FILL, MAT_ID, &r);
        t->box      = r.w < 0 ? (Rect){0} : r;
        t->have_box = true;
    }
    return &t->box;
}

/**
 * Tell whether glyph b can be drawn in one call with a, which is itself not turned.
 * @param a (const Gl*)
 * @param b (const Gl*)
 * @return (bool)
 */
static bool batchable(const Gl* a, const Gl* b) {
    return a->span == b->span && a->font == b->font && a->size == b->size && a->bold == b->bold &&
           a->skew == b->skew && !b->hide && b->rot == 0 && b->sx == 1;
}

/**
 * Draw the glyphs from..to with a paint, in batches where they are not turned or stretched.
 * @param cx (Cx*)
 * @param t (const TextLayout*)
 * @param from (int)
 * @param to (int)
 * @param paint (const Paint*)
 * @return (void)
 */
static void fill_glyphs(Cx* cx, const TextLayout* t, int from, int to, const Paint* paint) {
    VEC(GlyphPos) v = {0};
    for (int i = from; i < to;) {
        const Gl* g = &t->g[i];
        if (g->hide) {
            i++;
            continue;
        }
        if (g->rot != 0 || g->sx != 1) {
            Mat m = glyph_mat(g), inv;
            if (mat_invert(m, &inv)) {
                Paint p = *paint;
                p.xf    = mat_mul(inv, p.xf);
                canvas_save(cx->c);
                canvas_concat(cx->c, m);
                canvas_draw_glyphs(cx->c, g->font, g->size, &(GlyphPos){g->gid, g->gx, g->gy}, 1,
                                   &p, g->bold, g->skew);
                canvas_restore(cx->c);
            }
            i++;
            continue;
        }
        v.n   = 0;
        int j = i;
        for (; j < to && batchable(g, &t->g[j]); j++)
            vec_push(&v, (GlyphPos){t->g[j].gid, t->g[j].ox + t->g[j].gx, t->g[j].oy + t->g[j].gy});
        canvas_draw_glyphs(cx->c, g->font, g->size, v.p, (int)v.n, paint, g->bold, g->skew);
        i = j;
    }
    vec_free(&v);
}

/**
 * Fill and stroke a path with the paints of e; box is what gradients refer to.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param p (const Path*)
 * @param box (const Rect*)
 * @param fill (bool)
 * @param stroke (bool)
 * @return (void)
 */
static void paint_path(Cx* cx, Element* e, const ComputedStyle* cs, const Path* p, const Rect* box,
                       bool fill, bool stroke) {
    SvPaint sp;
    Stroke s;
    if (fill && sv_paint_of(cx, e, cs, false, box, *box, false, &sp)) {
        canvas_set_alpha(cx->c, sp.alpha * cx->alpha);
        canvas_fill_path(cx->c, p, false, &sp.p);
        canvas_set_alpha(cx->c, 1);
        sv_paint_free(&sp);
    }
    if (stroke && sv_stroke_of(cx, NULL, cs, p, &s) &&
        sv_paint_of(cx, e, cs, true, box, *box, false, &sp)) {
        canvas_set_alpha(cx->c, sp.alpha * cx->alpha);
        if (sv_non_scaling(cs)) {
            Path q = {0};
            path_append(&q, p, cx->m);
            canvas_save(cx->c);
            canvas_set_transform(cx->c, cx->base);
            sp.p.xf = mat_mul(cx->m, sp.p.xf);
            canvas_stroke_path(cx->c, &q, &s, &sp.p);
            canvas_restore(cx->c);
            path_free(&q);
        } else
            canvas_stroke_path(cx->c, p, &s, &sp.p);
        canvas_set_alpha(cx->c, 1);
        sv_paint_free(&sp);
    }
}

/**
 * Tell whether glyph g is inside the span with this index.
 * @param t (const TextLayout*)
 * @param g (int)
 * @param span (int)
 * @return (bool)
 */
static bool under(const TextLayout* t, int g, int span) {
    for (int s = t->g[g].span; s >= 0; s = t->sp[s].up)
        if (s == span)
            return true;
    return false;
}

/**
 * The lines that the elements around these glyphs ask for, in the paint and font of the element
 * that asks. Drawn once for all the glyphs of that element, along with its first ones
 * (line-through: the last), so that there are no seams between its children.
 * @param cx (Cx*)
 * @param t (TextLayout*)
 * @param first (int)
 * @param end (int)
 * @param bits (int)
 * @return (void)
 */
static void decorate(Cx* cx, TextLayout* t, int first, int end, int bits) {
    int chain[MAX_SPAN_DEPTH + 2], n = 0;
    for (int s = t->g[first].span; s >= 0 && n < (int)ARRAY_LEN(chain); s = t->sp[s].up)
        if (t->sp[s].cs->deco_line & bits)
            chain[n++] = s;
    while (n--) {
        const Span* s = &t->sp[chain[n]];
        int from = first, to = end;
        if (bits & 4) {
            if (to < t->ng && under(t, to, chain[n]))
                continue;
            while (from > 0 && under(t, from - 1, chain[n]))
                from--;
        } else {
            if (from > 0 && under(t, from - 1, chain[n]))
                continue;
            while (to < t->ng && under(t, to, chain[n]))
                to++;
        }
        FontMetrics m = font_metrics(fontstack_primary(stack_of(cx, s->cs)), s->cs->font_size);
        for (int bit = 1; bit <= 4; bit <<= 1) {
            if (!(s->cs->deco_line & bit & bits))
                continue;
            f32 th = bit == 4 ? m.strike_thick : m.underline_thick;
            if (s->cs->deco_thick >= 0)
                th = s->cs->deco_thick;
            if (!(th > 0))
                th = s->cs->font_size / 16;
            f32 y  = bit == 1 ? m.underline_pos : bit == 2 ? -m.ascent : -m.strike_pos;
            Path p = {0};
            for (int i = from; i < to;) {
                const Gl* g = &t->g[i];
#define SKIP(g) ((g)->hide || t->sp[(g)->span].cs->visibility != VIS_VISIBLE)
                if (SKIP(g)) {
                    i++;
                    continue;
                }
                f32 w = g->sx != 0 ? g->adv / g->sx : 0;
                int j = i + 1;
                if (g->rot == 0 && !t->vertical)
                    for (; j < to && !SKIP(&t->g[j]) && t->g[j].rot == 0 &&
                           fabsf(t->g[j].oy - g->oy) < 1e-3f &&
                           fabsf(t->g[j].ox - t->g[j - 1].ox - t->g[j - 1].adv) < 0.01f;
                         j++)
                        w = (t->g[j].ox + t->g[j].adv - g->ox) / g->sx;
#undef SKIP
                Path r = {0};
                path_rect(&r, (Rect){MIN(0, w), y, fabsf(w), th});
                path_append(&p, &r, glyph_mat(g));
                path_free(&r);
                i = j;
            }
            if (p.verbs.n)
                paint_path(cx, s->e, s->cs, &p, text_box(cx, t), s->cs->fill_kind != 0,
                           s->cs->stroke_kind != 0);
            path_free(&p);
        }
    }
}

/**
 * Paint glyphs i..j of one span: lines below, fill and stroke in paint-order, line-through.
 * @param cx (Cx*)
 * @param t (TextLayout*)
 * @param i (int)
 * @param j (int)
 * @return (void)
 */
static void paint_run(Cx* cx, TextLayout* t, int i, int j) {
    const Span* s           = &t->sp[t->g[i].span];
    const ComputedStyle* cs = s->cs;
    decorate(cx, t, i, j, 3);
    const Rect* box   = cs->fill_kind > 1 || cs->stroke_kind > 1 ? text_box(cx, t) : &t->box;
    Str po            = style_text(cs, PROP_paint_order);
    bool stroke_first = str_starts(po, S("stroke")) || str_starts(po, S("markers stroke"));
    for (int pass = 0; pass < 2; pass++) {
        SvPaint sp;
        if ((pass == 0) != stroke_first) {
            if (!sv_paint_of(cx, s->e, cs, false, box, *box, false, &sp))
                continue;
            canvas_set_alpha(cx->c, sp.alpha * cx->alpha);
            fill_glyphs(cx, t, i, j, &sp.p);
            canvas_set_alpha(cx->c, 1);
            sv_paint_free(&sp);
        } else if (cs->stroke_kind) {
            Path p = {0};
            for (int k = i; k < j; k++)
                if (!t->g[k].hide)
                    outline_of(&t->g[k], MAT_ID, &p);
            if (p.verbs.n)
                paint_path(cx, s->e, cs, &p, box, false, true);
            path_free(&p);
        }
    }
    decorate(cx, t, i, j, 4);
}

/**
 * Paint the text shadows of glyphs i..j of one span, the first one on top.
 * @param cx (Cx*)
 * @param t (TextLayout*)
 * @param i (int)
 * @param j (int)
 * @return (void)
 */
static void shadows(Cx* cx, TextLayout* t, int i, int j) {
    const ComputedStyle* cs = t->sp[t->g[i].span].cs;
    for (int k = cs->ntext_shadow; k-- > 0;) {
        const Shadow* sh = &cs->text_shadow[k];
        if (sh->c.a <= 0)
            continue;
        Cx in   = *cx;
        in.flat = &sh->c;
        canvas_save(in.c);
        if (sh->blur > 0) {
            Rect all = {0, 0, -1, -1};
            sv_text_bounds(cx, t, SVG_BOX_STROKE | SVG_BOX_MARKERS, MAT_ID, &all);
            if (all.w < 0)
                all = (Rect){0};
            all = (Rect){all.x + sh->x - 2 * sh->blur, all.y + sh->y - 2 * sh->blur,
                         all.w + 4 * sh->blur, all.h + 4 * sh->blur};
            all = rect_intersect(all, (Rect){-1e7f, -1e7f, 2e7f, 2e7f});
            canvas_push_layer(in.c, all, 1, BLEND_SRC_OVER,
                              &(Filter){.kind = FILTER_BLUR, .v = {sh->blur / 2, sh->blur / 2}}, 1);
        }
        canvas_save(in.c);
        sv_concat(&in, mat_translate(sh->x, sh->y));
        paint_run(&in, t, i, j);
        canvas_restore(in.c);
        if (sh->blur > 0)
            canvas_pop_layer(in.c);
        canvas_restore(in.c);
    }
}

/**
 * Paint a laid out text, or only its glyphs in white inside a <clipPath>.
 * @param cx (Cx*)
 * @param t (TextLayout*)
 * @return (void)
 */
void sv_text_paint(Cx* cx, TextLayout* t) {
    for (int i = 0; i < t->ng;) {
        int j = i + 1, span = t->g[i].span;
        while (j < t->ng && t->g[j].span == span)
            j++;
        if (t->sp[span].cs->visibility != VIS_VISIBLE) {
            i = j;
            continue;
        }
        if (cx->mode == MODE_CLIP) {
            Paint white = paint_color((Color){1, 1, 1, 1});
            fill_glyphs(cx, t, i, j, &white);
        } else {
            if (t->sp[span].cs->ntext_shadow)
                shadows(cx, t, i, j);
            paint_run(cx, t, i, j);
        }
        i = j;
    }
}

/**
 * Return the innermost element whose glyph cell holds a point, or NULL.
 * @param cx (Cx*)
 * @param t (TextLayout*)
 * @param x (f32)
 * @param y (f32)
 * @return (Element*)
 */
Element* sv_text_hit(Cx* cx, TextLayout* t, f32 x, f32 y) {
    UNUSED(cx);
    for (int i = t->ng - 1; i >= 0; i--) {
        const Gl* g = &t->g[i];
        Mat inv;
        if (g->hide || !mat_invert(glyph_mat(g), &inv))
            continue;
        Point p = mat_apply(inv, x, y);
        Rect r  = cell_of(t, g);
        if (p.x >= r.x && p.y >= r.y && p.x <= r.x + r.w && p.y <= r.y + r.h)
            return t->sp[g->span].e;
    }
    return NULL;
}

/**
 * Return the *n UTF-16 units of e with their places, NULL for none; the caller frees them.
 * @param cx (Cx*)
 * @param t (TextLayout*)
 * @param e (const Element*)
 * @param n (int*)
 * @return (SvgChar*)
 */
SvgChar* sv_text_chars(Cx* cx, TextLayout* t, const Element* e, int* n) {
    UNUSED(cx);
    *n            = 0;
    const Span* s = NULL;
    for (int i = 0; i < t->nsp && !s; i++)
        if (t->sp[i].e == e)
            s = &t->sp[i];
    if (!s || s->c1 <= s->c0)
        return NULL;
    u32 count = 0;
    for (u32 i = s->c0; i < s->c1; i++)
        count += t->ch[i].units;
    SvgChar* out = xcalloc(count, sizeof *out);
    int* at      = xcalloc(s->c1 - s->c0 + 1, sizeof *at);
    for (u32 i = s->c0, k = 0; i < s->c1; i++) {
        at[i - s->c0] = (int)k;
        k += t->ch[i].units;
    }
    bool* seen = xcalloc(count, 1);
    for (int i = 0; i < t->ng; i++) {
        const Gl* g = &t->g[i];
        if (g->ci < s->c0 || g->ci >= s->c1)
            continue;
        int k      = at[g->ci - s->c0];
        SvgChar* c = &out[k];
        Mat m      = glyph_mat(g);
        f32 w      = g->sx != 0 ? g->adv / g->sx : 0;
        Rect r     = mat_rect(m, cell_of(t, g));
        c->end     = g->upright ? (Point){g->ox, g->oy + g->adv} : mat_apply(m, w, 0);
        c->advance += g->adv;
        if (!seen[k]) {
            c->start  = (Point){g->ox, g->oy};
            c->rotate = g->rot * 180 / (f32)M_PI;
            c->extent = r;
        } else
            rect_join(&c->extent, r);
        seen[k] = true;
    }
    for (u32 k = 1; k < count; k++)
        if (!seen[k])
            out[k] = (SvgChar){out[k - 1].end,
                               out[k - 1].end,
                               {out[k - 1].end.x, out[k - 1].end.y, 0, 0},
                               out[k - 1].rotate,
                               0};
    free(seen);
    free(at);
    *n = (int)count;
    return out;
}
