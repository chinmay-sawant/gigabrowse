#include "input.h"

/**
 * Return the format to type into a date or time field; NULL for others.
 * @param t (ControlType)
 * @return (const char*)
 */
static const char* hint(ControlType t) {
    switch (t) {
    case CTL_DATE:
        return "yyyy-mm-dd";
    case CTL_MONTH:
        return "yyyy-mm";
    case CTL_WEEK:
        return "yyyy-Www";
    case CTL_TIME:
        return "hh:mm";
    case CTL_DATETIME:
        return "yyyy-mm-ddThh:mm";
    default:
        return NULL;
    }
}

/**
 * Give layout the text a control shows, valid until the next call; false when it shows none.
 * @param ud (void*)
 * @param e (Element*)
 * @param text (Str*)
 * @param placeholder (bool*)
 * @return (bool)
 */
bool control_text(void* ud, Element* e, Str* text, bool* placeholder) {
    static Buf b;
    UNUSED(ud);
    ControlType t = control_type(e);
    *placeholder  = false;
    b.n           = 0;
    control_quiet++;
    bool known = true;
    if (control_is_text(t)) {
        Str s = control_shown(e);
        if (t == CTL_PASSWORD) {
            for (size_t i = 0, n = utf8_to_utf16_len(s); i < n; i++)
                buf_puts(&b, S("\xE2\x80\xA2"));
        } else
            buf_puts(&b, s);
        if (!s.n) {
            Str h = control_has_placeholder(t) ? el_get(e, A_placeholder)
                    : hint(t)                  ? str_c(hint(t))
                                               : (Str){0};
            for (size_t i = 0; i < h.n; i++)
                if (h.p[i] == '\n' ? t == CTL_TEXTAREA : h.p[i] != '\r')
                    buf_putc(&b, h.p[i]);
            *placeholder = b.n > 0;
        }
    } else if (t == CTL_SELECT && !select_is_list(e)) {
        for (Element* o = select_next(e, NULL); o; o = select_next(e, o))
            if (option_selected(o)) {
                option_label(o, &b);
                break;
            }
    } else if (t == CTL_FILE) {
        Control* c = control_of(e);
        if (c->files.n == 1)
            buf_puts(&b, c->files.p[0].name);
        else if (c->files.n)
            buf_printf(&b, "%zu files", c->files.n);
        else
            buf_puts(&b, el_has(e, A_multiple) ? S("No files chosen") : S("No file chosen"));
    } else
        known = false;
    control_quiet--;
    *text = b.n ? buf_str(&b) : S("");
    return known;
}

/**
 * Make a color from channels of 0 to 255 and an alpha of 0 to 1.
 * @param r (int)
 * @param g (int)
 * @param b (int)
 * @param a (f32)
 * @return (Color)
 */
static Color rgb(int r, int g, int b, f32 a) {
    return (Color){(f32)r / 255, (f32)g / 255, (f32)b / 255, a};
}

/**
 * Tell whether a control is drawn in the dark color scheme.
 * @param c (const Canvas*)
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool dark(const Canvas* c, const ComputedStyle* cs) {
    return cs->dark || canvas_tone(c) != TONE_NONE;
}

/**
 * Fill a rectangle whose corners all have the radius rad.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param rad (f32)
 * @param col (Color)
 * @return (void)
 */
static void round_rect(Canvas* c, Rect r, f32 rad, Color col) {
    if (rect_empty(r) || col.a <= 0)
        return;
    Path p  = {0};
    Paint k = paint_color(col);
    path_rrect(&p, r, (f32[8]){rad, rad, rad, rad, rad, rad, rad, rad});
    canvas_fill_path(c, &p, false, &k);
    path_free(&p);
}

/**
 * Return r with every edge moved inwards by d.
 * @param r (Rect)
 * @param d (f32)
 * @return (Rect)
 */
static Rect shrink(Rect r, f32 d) { return (Rect){r.x + d, r.y + d, r.w - 2 * d, r.h - 2 * d}; }

/**
 * Draw a border of width w inside r, with the outer corner radius rad.
 * @param c (Canvas*)
 * @param r (Rect)
 * @param rad (f32)
 * @param w (f32)
 * @param col (Color)
 * @return (void)
 */
static void ring(Canvas* c, Rect r, f32 rad, f32 w, Color col) {
    if (rect_empty(r) || col.a <= 0)
        return;
    Path p  = {0};
    Paint k = paint_color(col);
    f32 in  = MAX(rad - w, 0);
    path_rrect(&p, r, (f32[8]){rad, rad, rad, rad, rad, rad, rad, rad});
    if (!rect_empty(shrink(r, w)))
        path_rrect(&p, shrink(r, w), (f32[8]){in, in, in, in, in, in, in, in});
    canvas_fill_path(c, &p, true, &k);
    path_free(&p);
}

/**
 * Stroke an open polyline through n points.
 * @param c (Canvas*)
 * @param p (const Point*)
 * @param n (int)
 * @param w (f32)
 * @param col (Color)
 * @return (void)
 */
static void lines(Canvas* c, const Point* p, int n, f32 w, Color col) {
    Path q  = {0};
    Paint k = paint_color(col);
    path_move(&q, p[0].x, p[0].y);
    for (int i = 1; i < n; i++)
        path_line(&q, p[i].x, p[i].y);
    canvas_stroke_path(c, &q,
                       &(Stroke){.width = w, .miter = 4, .cap = CAP_BUTT, .join = JOIN_MITER}, &k);
    path_free(&q);
}

/**
 * Shape a line of text whose parts may run in both directions.
 * @param st (FontStack*)
 * @param s (Str)
 * @param base (int) 0 left to right, 1 right to left, -1 as the first letter has it
 * @param lang (Atom)
 * @param a (Arena*) keeps the runs
 * @param n (int*)
 * @return (ShapedRun*) from left to right
 */
static ShapedRun* shape_line(FontStack* st, Str s, int base, Atom lang, Arena* a, int* n) {
    u8* levels = arena_array(a, u8, s.n + 1);
    size_t ends[64], from = 0;
    int parts = 0, count = 0;
    base = uc_bidi_levels(s, base, levels);
    for (size_t i = 1; i <= s.n && parts < 63; i++)
        if (i == s.n || levels[i] != levels[i - 1])
            ends[parts++] = i;
    if (!parts || (parts == 1 && !(levels[0] & 1)))
        return text_shape(st, s, &(ShapeOpts){.lang = lang}, a, n);
    ends[parts - 1] = s.n;
    ShapedRun* out  = NULL;
    for (int i = 0; i < parts; i++) {
        const int at    = base & 1 ? parts - 1 - i : i;
        from            = at ? ends[at - 1] : 0;
        int k           = 0;
        ShapedRun* r    = text_shape(st, str_sub(s, from, ends[at]),
                                     &(ShapeOpts){.rtl = levels[from] & 1, .lang = lang}, a, &k);
        ShapedRun* more = arena_array(a, ShapedRun, count + k + 1);
        if (count)
            memcpy(more, out, sizeof *more * (size_t)count);
        if (k)
            memcpy(more + count, r, sizeof *more * (size_t)k);
        out = more;
        count += k;
    }
    *n = count;
    return out;
}

/**
 * Shape one line of text in the font of cs; the runs live in the arena, metrics go to *m if given.
 * @param v (View*)
 * @param cs (const ComputedStyle*)
 * @param s (Str)
 * @param bold (bool)
 * @param a (Arena*)
 * @param n (int*)
 * @param m (FontMetrics*)
 * @return (ShapedRun*)
 */
static ShapedRun* shape(View* v, const ComputedStyle* cs, Str s, bool bold, Arena* a, int* n,
                        FontMetrics* m) {
    FontDesc d;
    font_desc_of(cs, &d);
    if (bold)
        d.weight = MAX(d.weight, 700);
    FontStack* st = fontstack_get(v->fs, &d);
    if (m)
        *m = font_metrics(fontstack_primary(st), d.size);
    return shape_line(st, s, cs->direction == 1, cs->lang, a, n);
}

/**
 * Draw shaped text clipped to r, centred vertically; align is 0 left, 1 centre, 2 right.
 * @param c (Canvas*)
 * @param run (const ShapedRun*)
 * @param n (int)
 * @param m (const FontMetrics*)
 * @param r (Rect)
 * @param col (Color)
 * @param align (int)
 * @return (f32) its width
 */
static f32 draw_runs(Canvas* c, const ShapedRun* run, int n, const FontMetrics* m, Rect r,
                     Color col, int align) {
    f32 w = 0;
    for (int i = 0; i < n; i++)
        w += run[i].width;
    if (rect_empty(r))
        return w;
    f32 x   = align == 1   ? r.x + (r.w - w) / 2
              : align == 2 ? r.x + r.w - w
                           : r.x,
        y   = roundf(r.y + (r.h - m->ascent - m->descent) / 2 + m->ascent);
    Paint k = paint_color(col);
    Arena a = {0};
    canvas_save(c);
    canvas_clip_rect(c, r);
    for (int i = 0; i < n; i++) {
        GlyphPos* g = arena_array(&a, GlyphPos, run[i].n);
        for (int j = 0; j < run[i].n; j++) {
            g[j] = (GlyphPos){run[i].g[j].gid, x + run[i].g[j].dx, y + run[i].g[j].dy};
            x += run[i].g[j].adv;
        }
        canvas_draw_glyphs(c, run[i].font, run[i].size, g, run[i].n, &k, run[i].synth_bold,
                           run[i].synth_skew);
    }
    canvas_restore(c);
    arena_free(&a);
    return w;
}

/**
 * Draw a line of text in any font, clipped to r and centred vertically; an empty r only measures.
 * @param v (View*)
 * @param c (Canvas*)
 * @param d (const FontDesc*)
 * @param s (Str)
 * @param r (Rect)
 * @param col (Color)
 * @param align (int) 0 left, 1 centre, 2 right
 * @return (f32) its width
 */
f32 draw_text(View* v, Canvas* c, const FontDesc* d, Str s, Rect r, Color col, int align) {
    Arena a              = {0};
    int n                = 0;
    FontStack* st        = fontstack_get(v->fs, d);
    const FontMetrics m  = font_metrics(fontstack_primary(st), d->size);
    const ShapedRun* run = shape_line(st, s, -1, 0, &a, &n);
    const f32 w          = draw_runs(c, run, n, &m, r, col, align);
    arena_free(&a);
    return w;
}

/**
 * Return the width of a line of text in the font of cs, in CSS pixels.
 * @param v (View*)
 * @param cs (const ComputedStyle*)
 * @param s (Str)
 * @param bold (bool)
 * @return (f32)
 */
f32 label_width(View* v, const ComputedStyle* cs, Str s, bool bold) {
    Arena a      = {0};
    int n        = 0;
    f32 w        = 0;
    ShapedRun* r = s.n ? shape(v, cs, s, bold, &a, &n, NULL) : NULL;
    for (int i = 0; i < n; i++)
        w += r[i].width;
    arena_free(&a);
    return w;
}

/**
 * Draw a line of text clipped to r, centred vertically; align is 0 left, 1 centre, 2 right.
 * @param v (View*)
 * @param c (Canvas*)
 * @param cs (const ComputedStyle*)
 * @param s (Str)
 * @param r (Rect)
 * @param col (Color)
 * @param align (int)
 * @param bold (bool)
 * @return (void)
 */
void draw_label(View* v, Canvas* c, const ComputedStyle* cs, Str s, Rect r, Color col, int align,
                bool bold) {
    Arena a = {0};
    int n   = 0;
    FontMetrics m;
    if (!s.n || rect_empty(r))
        return;
    const ShapedRun* run = shape(v, cs, s, bold, &a, &n, &m);
    draw_runs(c, run, n, &m, r, col, align);
    arena_free(&a);
}

/**
 * Paint hook: draw the date of a field, or what is to be typed there, as the user writes it. While
 * a value is changed by hand the field shows that itself, with the caret in it.
 * @param ud (void*) View
 * @param b (Box*) the text
 * @param c (Canvas*)
 * @param at (Rect)
 * @param ink (Color)
 * @return (bool) false: the text is to be painted
 */
bool date_paint(void* ud, Box* b, Canvas* c, Rect at, Color ink) {
    View* v    = ud;
    Element* e = b->node && is_el(b->node) ? as_el(b->node) : NULL;
    if (!e || e->tag != T_input)
        return false;
    const ControlType t = control_type(e);
    if (t < CTL_DATE || t > CTL_DATETIME)
        return false;
    Buf own = {0};
    u32 from, to;
    control_quiet++;
    const Str shown = control_shown(e);
    bool ok         = !shown.n || str_eq(shown, control_value(e));
    control_range(e, &from, &to, NULL);
    const bool chosen = v->focus == e && shown.n && !from && to == shown.n;
    ok                = ok && (v->focus != e || !shown.n || chosen) && picker_own(t, shown, &own);
    if (ok) {
        const bool rtl = b->cs->direction == 1;
        const f32 w    = label_width(v, b->cs, buf_str(&own), false);
        const Rect r   = {rtl ? at.x + at.w - w : at.x, at.y, w + 1, at.h};
        if (chosen) {
            Color ground = picker_habits.accent;
            ground.a     = .3f;
            round_rect(c, r, 0, ground);
        }
        draw_label(v, c, b->cs, buf_str(&own), r, ink, 0, false);
    }
    control_quiet--;
    buf_free(&own);
    return ok;
}

/**
 * Tell whether a box has one solid border, one radius and no images or shadows.
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool plain_box(const ComputedStyle* cs) {
    if (cs->nbox_shadow || (cs->nbg && cs->bg[0].img.kind != IMG_NONE) ||
        cs->border_image.kind != IMG_NONE)
        return false;
    for (int i = 0; i < 4; i++) {
        if (cs->border_w[i] != cs->border_w[0] || cs->border_s[i] != cs->border_s[0] ||
            memcmp(&cs->border_c[i], &cs->border_c[0], sizeof(Color)))
            return false;
        if (cs->border_w[i] > 0 && cs->border_s[i] != BS_SOLID && cs->border_s[i] != BS_NONE)
            return false;
    }
    for (int i = 1; i < 8; i++)
        if (cs->radius[i].kind != LEN_PX || cs->radius[i].v != cs->radius[0].v)
            return false;
    return true;
}

/**
 * Paint the background and border of a box that plain_box accepts.
 * @param c (Canvas*)
 * @param cs (const ComputedStyle*)
 * @param r (Rect)
 * @return (void)
 */
static void draw_plain(Canvas* c, const ComputedStyle* cs, Rect r) {
    f32 rad = MIN(cs->radius[0].v, MIN(r.w, r.h) / 2);
    round_rect(c, r, rad, cs->bg_color);
    if (cs->border_w[0] > 0 && cs->border_s[0] == BS_SOLID)
        ring(c, r, rad, cs->border_w[0], cs->border_c[0]);
}

/**
 * Tell layout where the knob of a slider stands, from 0 to 1.
 * @param ud (void*)
 * @param e (Element*)
 * @return (f32)
 */
f32 control_slider(void* ud, Element* e) {
    UNUSED(ud);
    control_quiet++;
    const NumLimits lim = control_limits(e);
    f64 v               = lim.min;
    valid_number(control_value(e), &v);
    control_quiet--;
    return lim.max > lim.min ? (f32)CLAMP((v - lim.min) / (lim.max - lim.min), 0, 1) : 0;
}

/**
 * The state of e now, for paint_control.
 * @param e (Element*)
 * @param b (const Box*)
 * @param t (ControlType)
 * @return (ControlLook)
 */
static ControlLook look_of(Element* e, const Box* b, ControlType t) {
    ControlLook l;
    paint_control_look(e, b, &l);
    if (t == CTL_NONE) {
        l.time = view_of(e->n.doc)->p->b->paint_t;
        return l;
    }
    l.state &= ~(u32)(LOOK_CHECKED | LOOK_MIXED | LOOK_DISABLED);
    if (sel_is_disabled(e))
        l.state = (l.state & ~(u32)(LOOK_HOVER | LOOK_ACTIVE)) | LOOK_DISABLED;
    if (control_checked(e))
        l.state |= LOOK_CHECKED;
    if (t == CTL_CHECKBOX && e->state & EL_INDETERMINATE)
        l.state |= LOOK_MIXED;
    if (t == CTL_RANGE)
        l.value = control_slider(NULL, e);
    if (t == CTL_COLOR) {
        l.color = (Color){0, 0, 0, 1};
        css_parse_color(control_value(e), l.color, &l.color);
    }
    return l;
}

/**
 * Draw a small arrow head centred on x, y with half width w, pointing down or up.
 * @param c (Canvas*)
 * @param x (f32)
 * @param y (f32)
 * @param w (f32)
 * @param down (bool)
 * @param col (Color)
 * @return (void)
 */
static void chevron(Canvas* c, f32 x, f32 y, f32 w, bool down, Color col) {
    f32 d = down ? w / 2 : -w / 2;
    lines(c, (Point[]){{x - w, y - d}, {x, y + d}, {x + w, y - d}}, 3, 1.5f, col);
}

#define PART_W 15.0f

/**
 * Which button of ours the field has now.
 * @param e (Element*)
 * @param b (const Box*)
 * @return (int)
 */
static int side_part(Element* e, const Box* b) {
    ControlType t = control_type(e);
    if (b->cs->appearance != 1 || b->w < 2 * PART_W || !control_mutable(e))
        return 0;
    if (t >= CTL_DATE && t <= CTL_DATETIME)
        return 5;
    bool near = e->state & (EL_HOVER | EL_FOCUS);
    if (t == CTL_NUMBER)
        return near ? 1 : 0;
    if (t == CTL_SEARCH && control_shown(e).n)
        return near ? 3 : 0;
    return near && input_datalist(e) ? 4 : 0;
}

/**
 * Return where the inner button of a field is, relative to its border box.
 * @param b (const Box*)
 * @return (Rect)
 */
static Rect part_rect(const Box* b) {
    bool rtl = b->cs->direction == 1;
    return (Rect){rtl ? b->bl + 1 : b->w - b->br - PART_W - 1, b->bt + 1, PART_W,
                  b->h - b->bt - b->bb - 2};
}

/**
 * Return the inner button at x, y: 1 up, 2 down, 3 clear, 4 list, 5 picker, 0 none.
 * @param e (Element*)
 * @param x (f32)
 * @param y (f32)
 * @return (int)
 */
int control_part(Element* e, f32 x, f32 y) {
    Box* b = box_of(&e->n);
    if (!b)
        return 0;
    control_quiet++;
    int k = side_part(e, b);
    control_quiet--;
    Rect r = part_rect(b);
    if (!k || x < r.x || x >= r.x + r.w || y < r.y || y >= r.y + r.h)
        return 0;
    return k == 1 && y >= r.y + r.h / 2 ? 2 : k;
}

/**
 * Draw a small calendar or a clock.
 * @param c (Canvas*)
 * @param x (f32) its middle
 * @param y (f32)
 * @param clock (bool)
 * @param col (Color)
 * @return (void)
 */
static void draw_picker_icon(Canvas* c, f32 x, f32 y, bool clock, Color col) {
    const f32 rad = clock ? 5.5f : 1.8f;
    ring(c, clock ? (Rect){x - 5.5f, y - 5.5f, 11, 11} : (Rect){x - 5.5f, y - 4.5f, 11, 10}, rad,
         1.2f, col);
    if (clock) {
        lines(c, (Point[]){{x, y - 3}, {x, y + .3f}, {x + 2.4f, y + 1.7f}}, 3, 1.2f, col);
        return;
    }
    lines(c, (Point[]){{x - 5, y - 1.6f}, {x + 5, y - 1.6f}}, 2, 1.2f, col);
    lines(c, (Point[]){{x - 2.6f, y - 6}, {x - 2.6f, y - 3.4f}}, 2, 1.2f, col);
    lines(c, (Point[]){{x + 2.6f, y - 6}, {x + 2.6f, y - 3.4f}}, 2, 1.2f, col);
}

/**
 * Draw the button side_part names, if any, on a field whose border box is at.
 * @param e (Element*)
 * @param b (const Box*)
 * @param c (Canvas*)
 * @param at (Rect)
 * @return (void)
 */
static void draw_part(Element* e, const Box* b, Canvas* c, Rect at) {
    int k = side_part(e, b);
    if (!k)
        return;
    Rect r = part_rect(b);
    r.x += at.x;
    r.y += at.y;
    Color ink = dark(c, b->cs) ? rgb(220, 220, 220, 1) : rgb(80, 80, 80, 1);
    f32 cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    if (k == 1) {
        round_rect(c, r, 2, dark(c, b->cs) ? rgb(74, 74, 74, 1) : rgb(239, 239, 239, 1));
        chevron(c, cx, cy - r.h / 4, 3, false, ink);
        chevron(c, cx, cy + r.h / 4, 3, true, ink);
    } else if (k == 3) {
        Color blue = dark(c, b->cs) ? rgb(153, 200, 255, 1) : rgb(0, 117, 255, 1);
        lines(c, (Point[]){{cx - 3.5f, cy - 3.5f}, {cx + 3.5f, cy + 3.5f}}, 2, 1.6f, blue);
        lines(c, (Point[]){{cx + 3.5f, cy - 3.5f}, {cx - 3.5f, cy + 3.5f}}, 2, 1.6f, blue);
    } else if (k == 5)
        draw_picker_icon(c, cx, cy, control_type(e) == CTL_TIME, ink);
    else {
        Path p  = {0};
        Paint q = paint_color(ink);
        path_move(&p, cx - 3.5f, cy - 2);
        path_line(&p, cx + 3.5f, cy - 2);
        path_line(&p, cx, cy + 2.5f);
        path_close(&p);
        canvas_fill_path(c, &p, false, &q);
        path_free(&p);
    }
}

/**
 * Paint a control in r; false when the caller has to paint the box the author styled.
 * @param e (Element*)
 * @param b (Box*)
 * @param c (Canvas*)
 * @param r (Rect)
 * @return (bool)
 */
static bool paint_it(Element* e, Box* b, Canvas* c, Rect r) {
    const ComputedStyle* cs = b->cs;
    ControlType t           = control_type(e);
    ControlLook l           = look_of(e, b, t);
    bool part               = control_is_text(t) && side_part(e, b);
    const bool native       = paint_control(c, e, b, r, &l);
    if (!native) {
        if (!part || !plain_box(cs))
            return false;
        draw_plain(c, cs, r);
    }
    if (part && !(native && side_part(e, b) == 5)) {
        const Tone was = canvas_retone(c, TONE_KEEP);
        draw_part(e, b, c, r);
        canvas_set_tone(c, was);
    }
    return true;
}

/**
 * Paint hook that tells what a control looks like now.
 * @param ud (void*)
 * @param e (Element*)
 * @param b (const Box*)
 * @param out (ControlLook*)
 * @return (void)
 */
void control_look(void* ud, Element* e, const Box* b, ControlLook* out) {
    UNUSED(ud);
    control_quiet++;
    *out = look_of(e, b, control_type(e));
    control_quiet--;
}

/**
 * Paint hook of a control; false means that the box is to be painted as any other.
 * @param ud (void*)
 * @param e (Element*)
 * @param b (Box*)
 * @param c (Canvas*)
 * @param r (Rect)
 * @return (bool)
 */
bool control_paint(void* ud, Element* e, Box* b, Canvas* c, Rect r) {
    UNUSED(ud);
    if (rect_empty(r))
        return false;
    control_quiet++;
    bool done = paint_it(e, b, c, r);
    control_quiet--;
    return done;
}
