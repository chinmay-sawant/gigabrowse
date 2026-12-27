#include "engine.h"
#include "cssc.h"
#include <math.h>

enum { MAX_CACHED = 20000 };

static Atom A_hspace, A_vspace, A_text_, A_link_, A_vlink, A_alink, A_topmargin, A_bottommargin,
    A_leftmargin, A_rightmargin, A_marginwidth, A_marginheight, A_nowrap, A_noshade, A_clear,
    A_rules, A_frame, A_bordercolor, A_frameborder, A_wrap, A_compact;

/**
 * Intern the names of obsolete attributes that have no fixed atom; runs once.
 * @return (void)
 */
static void names_init(void) {
    static const struct {
        Atom* a;
        const char* s;
    } k[] = {{&A_hspace, "hspace"},
             {&A_vspace, "vspace"},
             {&A_text_, "text"},
             {&A_link_, "link"},
             {&A_vlink, "vlink"},
             {&A_alink, "alink"},
             {&A_topmargin, "topmargin"},
             {&A_bottommargin, "bottommargin"},
             {&A_leftmargin, "leftmargin"},
             {&A_rightmargin, "rightmargin"},
             {&A_marginwidth, "marginwidth"},
             {&A_marginheight, "marginheight"},
             {&A_nowrap, "nowrap"},
             {&A_noshade, "noshade"},
             {&A_clear, "clear"},
             {&A_rules, "rules"},
             {&A_frame, "frame"},
             {&A_bordercolor, "bordercolor"},
             {&A_frameborder, "frameborder"},
             {&A_wrap, "wrap"},
             {&A_compact, "compact"}};

    if (A_hspace)
        return;
    for (size_t i = 0; i < ARRAY_LEN(k); i++)
        *k[i].a = atom(str_c(k[i].s));
}

typedef enum { DIM_NONE, DIM_PX, DIM_PCT } DimKind;

/**
 * Parse a dimension value by the HTML rules; `nonzero` refuses 0. Returns its kind or DIM_NONE.
 * @param s (Str)
 * @param nonzero (bool)
 * @param v (f64*)
 * @return (DimKind)
 */
static DimKind dimension(Str s, bool nonzero, f64* v) {
    size_t i = 0;
    while (i < s.n && ch_ws((u8)s.p[i]))
        i++;
    if (i >= s.n || !ch_digit((u8)s.p[i]))
        return DIM_NONE;
    f64 x = 0, f = 0.1;
    for (; i < s.n && ch_digit((u8)s.p[i]); i++)
        x = x * 10 + (s.p[i] - '0');
    if (i < s.n && s.p[i] == '.')
        for (i++; i < s.n && ch_digit((u8)s.p[i]); i++, f /= 10)
            x += (s.p[i] - '0') * f;
    if (nonzero && x == 0)
        return DIM_NONE;
    *v = MIN(x, 1e7);
    return i < s.n && s.p[i] == '%' ? DIM_PCT : DIM_PX;
}

/**
 * Parse an integer by the HTML rules, limited to 100 million; false when there is none.
 * @param s (Str)
 * @param v (i64*)
 * @return (bool)
 */
static bool integer(Str s, i64* v) {
    size_t i = 0;
    while (i < s.n && ch_ws((u8)s.p[i]))
        i++;
    bool neg = i < s.n && s.p[i] == '-';
    if (i < s.n && (s.p[i] == '-' || s.p[i] == '+'))
        i++;
    if (i >= s.n || !ch_digit((u8)s.p[i]))
        return false;
    i64 x = 0;
    for (; i < s.n && ch_digit((u8)s.p[i]); i++)
        x = MIN(x * 10 + (s.p[i] - '0'), 100000000);
    *v = neg ? -x : x;
    return true;
}

#define PUT(p, ...) decls_put(d, PROP_##p, (const CVal[]){__VA_ARGS__, {0}})

/**
 * Set a property from a dimension attribute; nothing happens when it is missing or invalid.
 * @param d (Decls*)
 * @param prop (int)
 * @param a (const Attr*)
 * @param nonzero (bool)
 * @return (void)
 */
static void put_dim(Decls* d, int prop, const Attr* a, bool nonzero) {
    f64 v;
    DimKind k = a ? dimension(a->value, nonzero, &v) : DIM_NONE;
    if (k)
        decls_put(
            d, prop,
            (const CVal[]){{.t = k == DIM_PCT ? CV_PCT : CV_DIM, .unit = CU_px, .num = v}, {0}});
}

/**
 * Set a property to a non-negative integer attribute in px, ignoring invalid ones.
 * @param d (Decls*)
 * @param prop (int)
 * @param s (Str)
 * @return (void)
 */
static void put_px(Decls* d, int prop, Str s) {
    i64 v;
    if (integer(s, &v) && v >= 0)
        decls_put(d, prop, (const CVal[]){PX((f64)v), {0}});
}

/**
 * Set a property from a legacy colour attribute, ignoring missing or invalid ones.
 * @param d (Decls*)
 * @param prop (int)
 * @param a (const Attr*)
 * @return (void)
 */
static void put_color(Decls* d, int prop, const Attr* a) {
    Color c;
    if (!a || !css_parse_legacy_color(a->value, &c))
        return;
    decls_put(d, prop,
              (const CVal[]){RGB((u32)lroundf(c.r * 255) << 16 | (u32)lroundf(c.g * 255) << 8 |
                                 (u32)lroundf(c.b * 255)),
                             {0}});
}

/**
 * Set background-image from the URL in a `background` attribute.
 * @param d (Decls*)
 * @param a (const Attr*)
 * @return (void)
 */
static void put_url(Decls* d, const Attr* a) {
    if (a && a->value.n)
        PUT(background_image, {.t = CV_URL, .s = arena_str(d->a, str_trim(a->value)).p});
}

/**
 * Compare an attribute value ignoring case; a missing attribute never matches.
 * @param a (const Attr*)
 * @param v (const char*)
 * @return (bool)
 */
static bool is(const Attr* a, const char* v) { return a && str_ieq(a->value, str_c(v)); }

#define AT(name) el_attr(e, name)

/**
 * align="" on blocks and cells also aligns block children: the -webkit- keywords.
 * @param d (Decls*)
 * @param a (const Attr*)
 * @return (void)
 */
static void block_align(Decls* d, const Attr* a) {
    if (is(a, "left"))
        PUT(text_align, KW(_webkit_left));
    else if (is(a, "right"))
        PUT(text_align, KW(_webkit_right));
    else if (is(a, "center") || is(a, "middle"))
        PUT(text_align, KW(_webkit_center));
    else if (is(a, "justify"))
        PUT(text_align, KW(justify));
}

/**
 * Map the valign attribute to vertical-align.
 * @param d (Decls*)
 * @param a (const Attr*)
 * @return (void)
 */
static void valign(Decls* d, const Attr* a) {
    if (is(a, "top"))
        PUT(vertical_align, KW(top));
    else if (is(a, "middle"))
        PUT(vertical_align, KW(middle));
    else if (is(a, "bottom"))
        PUT(vertical_align, KW(bottom));
    else if (is(a, "baseline"))
        PUT(vertical_align, KW(baseline));
}

/**
 * Map size, spacing, border and align of embedded content such as img and iframe.
 * @param d (Decls*)
 * @param e (const Element*)
 * @return (void)
 */
static void embedded(Decls* d, const Element* e) {
    put_dim(d, PROP_width, AT(A_width), false);
    put_dim(d, PROP_height, AT(A_height), false);
    const Attr *h = AT(A_hspace), *v = AT(A_vspace), *al = AT(A_align), *b = AT(A_border);
    if (h) {
        put_dim(d, PROP_margin_left, h, false);
        put_dim(d, PROP_margin_right, h, false);
    }
    if (v) {
        put_dim(d, PROP_margin_top, v, false);
        put_dim(d, PROP_margin_bottom, v, false);
    }
    i64 w;
    if (b && e->tag != T_iframe && integer(b->value, &w) && w >= 0) {
        PUT(border_width, PX((f64)w));
        PUT(border_style, KW(solid));
    }

    static const struct {
        const char* a;
        u16 p, v;
    } m[] = {{"left", PROP_float_, KW_left},
             {"right", PROP_float_, KW_right},
             {"top", PROP_vertical_align, KW_top},
             {"baseline", PROP_vertical_align, KW_baseline},
             {"texttop", PROP_vertical_align, KW_text_top},
             {"absmiddle", PROP_vertical_align, KW_middle},
             {"abscenter", PROP_vertical_align, KW_middle},
             {"middle", PROP_vertical_align, KW_middle},
             {"center", PROP_vertical_align, KW_middle},
             {"bottom", PROP_vertical_align, KW_baseline},
             {"absbottom", PROP_vertical_align, KW_bottom}};

    for (size_t i = 0; al && i < ARRAY_LEN(m); i++)
        if (is(al, m[i].a))
            decls_put(d, m[i].p, (const CVal[]){{.t = CV_KW, .kw = m[i].v}, {0}});
}

/**
 * Give an element with width and height attributes in px the matching aspect-ratio.
 * @param d (Decls*)
 * @param e (const Element*)
 * @return (void)
 */
static void ratio(Decls* d, const Element* e) {
    f64 w, h;
    if (!AT(A_width) || !AT(A_height) || dimension(AT(A_width)->value, false, &w) != DIM_PX ||
        dimension(AT(A_height)->value, false, &h) != DIM_PX)
        return;
    PUT(aspect_ratio, KW(auto), NUM(w), SLASH, NUM(h));
}

/**
 * Map the size attribute of font, absolute 1 to 7 or relative to 3, to font-size.
 * @param d (Decls*)
 * @param s (Str)
 * @return (void)
 */
static void font_size(Decls* d, Str s) {
    static const u16 k[] = {KW_x_small, KW_small,    KW_medium,   KW_large,
                            KW_x_large, KW_xx_large, KW_xxx_large};
    s                    = str_trim(s);
    i64 v;
    if (!s.n || !integer(s, &v))
        return;
    if (s.p[0] == '+' || s.p[0] == '-')
        v += 3;
    PUT(font_size, {.t = CV_KW, .kw = k[CLAMP(v, 1, 7) - 1]});
}

/**
 * frame="": which outer edges of the table are drawn.
 * @param d (Decls*)
 * @param f (const Attr*)
 * @return (void)
 */
static void table_frame(Decls* d, const Attr* f) {
    static const struct {
        const char* v;
        CVal style[5];
    } m[] = {{"void", {KW(hidden)}},
             {"above", {KW(outset), KW(hidden), KW(hidden)}},
             {"below", {KW(hidden), KW(hidden), KW(outset)}},
             {"hsides", {KW(outset), KW(hidden)}},
             {"lhs", {KW(hidden), KW(hidden), KW(hidden), KW(outset)}},
             {"rhs", {KW(hidden), KW(outset), KW(hidden), KW(hidden)}},
             {"vsides", {KW(hidden), KW(outset)}},
             {"box", {KW(outset)}},
             {"border", {KW(outset)}}};

    for (size_t i = 0; f && i < ARRAY_LEN(m); i++)
        if (is(f, m[i].v))
            decls_put(d, PROP_border_style, m[i].style);
}

/**
 * Report whether a table's rules attribute has a known value.
 * @param r (const Attr*)
 * @return (bool)
 */
static bool ruled(const Attr* r) {
    return is(r, "none") || is(r, "groups") || is(r, "rows") || is(r, "cols") || is(r, "all");
}

/**
 * Return the table a cell belongs to, or NULL.
 * @param cell (const Element*)
 * @return (Element*)
 */
static Element* table_of(const Element* cell) {
    for (Node* p = cell->n.parent; p; p = p->parent) {
        if (el_is(p, T_table))
            return (Element*)p;
        if (el_is(p, T_td) || el_is(p, T_th))
            return NULL;
    }
    return NULL;
}

/**
 * Report whether a table has a border by its attribute; an invalid number counts as 1.
 * @param table (const Element*)
 * @return (bool)
 */
static bool bordered(const Element* table) {
    const Attr* b = el_attr(table, A_border);
    i64 v;
    return b && (!integer(b->value, &v) || v > 0);
}

/**
 * Map the cellpadding, border and rules of a table to one of its cells.
 * @param d (Decls*)
 * @param t (const Element*)
 * @return (void)
 */
static void cell_from_table(Decls* d, const Element* t) {
    const Attr *pad = el_attr(t, A_cellpadding), *r = el_attr(t, A_rules);
    if (pad)
        put_dim(d, PROP_padding, pad, false);
    if (is(r, "none") || is(r, "groups") || is(r, "rows")) {
        PUT(border_width, PX(1));
        PUT(border_style, KW(none));
    }
    if (is(r, "cols") || is(r, "all")) {
        PUT(border_width, PX(1));
        if (is(r, "all"))
            PUT(border_style, KW(solid));
        else
            PUT(border_style, KW(none), KW(solid));
    }
    if (!ruled(r) && bordered(t)) {
        PUT(border_width, PX(1));
        PUT(border_style, KW(inset));
    }
    if (bordered(t) || ruled(r)) {
        const Attr* c = el_attr(t, A_bordercolor);
        if (c)
            put_color(d, PROP_border_color, c);
        else if (ruled(r))
            PUT(border_color, KW(black));
    }
}

/**
 * Return the body attribute that colours a link in its current state, or NULL.
 * @param e (const Element*)
 * @return (const Attr*)
 */
static const Attr* link_color(const Element* e) {
    const Element* b = doc_body(e->n.doc);
    return b && b->attrs.n ? el_attr(b, e->state & EL_ACTIVE    ? A_alink
                                        : e->state & EL_VISITED ? A_vlink
                                                                : A_link_)
                           : NULL;
}

/**
 * Declare the margins, colours and background picture that the attributes of body ask for.
 * @param d (Decls*)
 * @param e (const Element*)
 * @return (void)
 */
static void body_hints(Decls* d, const Element* e) {
    static const struct {
        u16 p;
        Atom *a, *b;
    } m[] = {{PROP_margin_top, &A_marginheight, &A_topmargin},
             {PROP_margin_bottom, &A_marginheight, &A_bottommargin},
             {PROP_margin_left, &A_marginwidth, &A_leftmargin},
             {PROP_margin_right, &A_marginwidth, &A_rightmargin}};

    for (int i = 0; i < 4; i++) {
        const Attr* a = AT(*m[i].a);
        if (!a)
            a = AT(*m[i].b);
        if (a)
            put_px(d, m[i].p, a->value);
    }
    put_color(d, PROP_color, AT(A_text_));
    put_color(d, PROP_background_color, AT(A_bgcolor));
    put_url(d, AT(A_background));
}

/**
 * Declare the rule line, size and alignment that the attributes of hr ask for.
 * @param d (Decls*)
 * @param e (const Element*)
 * @return (void)
 */
static void hr_hints(Decls* d, const Element* e) {
    i64 v;
    const Attr* a = AT(A_size);
    bool solid    = AT(A_noshade) || AT(A_color);
    if (AT(A_color))
        put_color(d, PROP_color, AT(A_color));
    if (solid)
        PUT(border_style, KW(solid));
    if (a && integer(a->value, &v) && v >= 1) {
        if (solid)
            PUT(border_width, PX((f64)v / 2));
        else if (v == 1)
            PUT(border_bottom_width, NUM(0));
        else
            PUT(height, PX((f64)v - 2));
    }
    put_dim(d, PROP_width, AT(A_width), false);
    a = AT(A_align);
    if (is(a, "left")) {
        PUT(margin_left, NUM(0));
        PUT(margin_right, KW(auto));
    } else if (is(a, "right")) {
        PUT(margin_left, KW(auto));
        PUT(margin_right, NUM(0));
    } else if (is(a, "center")) {
        PUT(margin_left, KW(auto));
        PUT(margin_right, KW(auto));
    }
}

/**
 * Declare list-style-type from the type attribute of ol, ul or li; letters are case-sensitive.
 * @param d (Decls*)
 * @param e (const Element*)
 * @return (void)
 */
static void list_hints(Decls* d, const Element* e) {
    const Attr* a = AT(A_type);
    if (!a)
        return;

    static const struct {
        const char* t;
        u16 v;
    } cs[] = {{"1", KW_decimal},
              {"a", KW_lower_alpha},
              {"A", KW_upper_alpha},
              {"i", KW_lower_roman},
              {"I", KW_upper_roman}},
      ci[] = {{"none", KW_none}, {"disc", KW_disc}, {"circle", KW_circle}, {"square", KW_square}};

    for (size_t i = 0; i < 5 && e->tag != T_ul; i++)
        if (str_eq(a->value, str_c(cs[i].t)))
            PUT(list_style_type, {.t = CV_KW, .kw = cs[i].v});
    for (size_t i = 0; i < 4 && e->tag != T_ol; i++)
        if (is(a, ci[i].t))
            PUT(list_style_type, {.t = CV_KW, .kw = ci[i].v});
}

/**
 * Declare size, colours, borders and alignment that the attributes of table ask for.
 * @param d (Decls*)
 * @param e (const Element*)
 * @return (void)
 */
static void table_hints(Decls* d, const Element* e) {
    const Attr* a;
    i64 v;
    put_dim(d, PROP_width, AT(A_width), true);
    put_dim(d, PROP_height, AT(A_height), true);
    put_color(d, PROP_background_color, AT(A_bgcolor));
    put_url(d, AT(A_background));
    a = AT(A_align);
    if (is(a, "left"))
        PUT(float_, KW(left));
    else if (is(a, "right"))
        PUT(float_, KW(right));
    else if (is(a, "center")) {
        PUT(margin_left, KW(auto));
        PUT(margin_right, KW(auto));
    }
    if (AT(A_cellspacing))
        put_px(d, PROP_border_spacing, AT(A_cellspacing)->value);
    if (bordered(e)) {
        PUT(border_width, PX(integer(AT(A_border)->value, &v) ? (f64)v : 1));
        PUT(border_style, KW(outset));
    }
    table_frame(d, AT(A_frame));
    if (ruled(AT(A_rules))) {
        PUT(border_collapse, KW(collapse));
        if (!AT(A_frame) && !bordered(e))
            PUT(border_style, KW(hidden));
    }
    put_color(d, PROP_border_color, AT(A_bordercolor));
}

/**
 * Declare the size, background and outer space that the attributes of marquee ask for.
 * @param d (Decls*)
 * @param e (const Element*)
 * @return (void)
 */
static void marquee_hints(Decls* d, const Element* e) {
    put_dim(d, PROP_width, AT(A_width), false);
    put_dim(d, PROP_height, AT(A_height), false);
    put_color(d, PROP_background_color, AT(A_bgcolor));
    const Attr* a = AT(A_hspace);
    if (a) {
        put_dim(d, PROP_margin_left, a, false);
        put_dim(d, PROP_margin_right, a, false);
    }
    if ((a = AT(A_vspace))) {
        put_dim(d, PROP_margin_top, a, false);
        put_dim(d, PROP_margin_bottom, a, false);
    }
}

/**
 * Add the presentational hints of an HTML element (HTML, section Rendering) to `d`.
 * @param d (Decls*)
 * @param e (const Element*)
 * @param table (const Element*)
 * @return (void)
 */
static void html_hints(Decls* d, const Element* e, const Element* table) {
    const Attr* a;
    switch (e->tag) {
    case T_body:
        body_hints(d, e);
        break;
    case T_font:
        put_color(d, PROP_color, AT(A_color));
        if ((a = AT(A_face)))
            decls_set(d, S("font-family"), a->value, false);
        if ((a = AT(A_size)))
            font_size(d, a->value);
        break;
    case T_hr:
        hr_hints(d, e);
        break;
    case T_br:
        a = AT(A_clear);
        if (is(a, "left"))
            PUT(clear, KW(left));
        else if (is(a, "right"))
            PUT(clear, KW(right));
        else if (is(a, "all") || is(a, "both"))
            PUT(clear, KW(both));
        break;
    case T_div:
    case T_p:
    case T_h1:
    case T_h2:
    case T_h3:
    case T_h4:
    case T_h5:
    case T_h6:
        block_align(d, AT(A_align));
        break;
    case T_a:
    case T_area:
        put_color(d, PROP_color, link_color(e));
        break;
    case T_pre:
        if (AT(A_wrap))
            PUT(white_space, KW(pre_wrap));
        break;
    case T_textarea:
        if (is(AT(A_wrap), "off"))
            PUT(white_space, KW(pre));
        break;
    case T_ol:
    case T_ul:
    case T_li:
        list_hints(d, e);
        break;
    case T_table:
        table_hints(d, e);
        break;
    case T_td:
    case T_th:
        if (table)
            cell_from_table(d, table);
        put_dim(d, PROP_width, AT(A_width), true);
        put_dim(d, PROP_height, AT(A_height), true);
        if (AT(A_nowrap))
            PUT(white_space, KW(nowrap));
    case T_tr:
    case T_tbody:
    case T_thead:
    case T_tfoot:
        if (e->tag != T_td && e->tag != T_th)
            put_dim(d, PROP_height, AT(A_height), false);
        put_color(d, PROP_background_color, AT(A_bgcolor));
        put_url(d, AT(A_background));
        block_align(d, AT(A_align));
        valign(d, AT(A_valign));
        break;
    case T_col:
    case T_colgroup:
        put_dim(d, PROP_width, AT(A_width), false);
        put_color(d, PROP_background_color, AT(A_bgcolor));
        break;
    case T_caption:
        a = AT(A_align);
        if (is(a, "bottom"))
            PUT(caption_side, KW(bottom));
        else if (!is(a, "top"))
            block_align(d, a);
        break;
    case T_iframe:
        a = AT(A_frameborder);
        if (a && !is(a, "1") && !is(a, "yes")) {
            PUT(border_width, NUM(0));
        }
        embedded(d, e);
        break;
    case T_img:
    case T_video:
        embedded(d, e);
        ratio(d, e);
        break;
    case T_canvas:
        ratio(d, e);
        break;
    case T_object:
    case T_embed:
    case T_applet:
        embedded(d, e);
        break;
    case T_input:
        if (is(AT(A_type), "image")) {
            embedded(d, e);
            ratio(d, e);
        }
        break;
    case T_marquee:
        marquee_hints(d, e);
        break;
    default:
        break;
    }
}

/**
 * Report whether an attribute may give a presentational hint on some HTML element.
 * @param n (Atom)
 * @return (bool)
 */
static bool html_relevant(Atom n) {
    switch (n) {
    case A_width:
    case A_height:
    case A_align:
    case A_valign:
    case A_bgcolor:
    case A_background:
    case A_color:
    case A_face:
    case A_size:
    case A_type:
    case A_border:
    case A_cellpadding:
    case A_cellspacing:
        return true;
    default:
        return n == A_hspace || n == A_vspace || n == A_text_ || n == A_topmargin ||
               n == A_bottommargin || n == A_leftmargin || n == A_rightmargin ||
               n == A_marginwidth || n == A_marginheight || n == A_nowrap || n == A_noshade ||
               n == A_clear || n == A_rules || n == A_frame || n == A_bordercolor ||
               n == A_frameborder || n == A_wrap;
    }
}

/**
 * Report whether elements with this tag have presentational hints of their own.
 * @param t (Atom)
 * @return (bool)
 */
static bool html_tag(Atom t) {
    switch (t) {
    case T_body:
    case T_font:
    case T_hr:
    case T_br:
    case T_div:
    case T_p:
    case T_h1:
    case T_h2:
    case T_h3:
    case T_h4:
    case T_h5:
    case T_h6:
    case T_pre:
    case T_textarea:
    case T_ol:
    case T_ul:
    case T_li:
    case T_table:
    case T_td:
    case T_th:
    case T_tr:
    case T_tbody:
    case T_thead:
    case T_tfoot:
    case T_col:
    case T_colgroup:
    case T_caption:
    case T_iframe:
    case T_img:
    case T_video:
    case T_canvas:
    case T_object:
    case T_embed:
    case T_applet:
    case T_input:
    case T_marquee:
        return true;
    default:
        return false;
    }
}

/**
 * Report whether a property can be set by a presentation attribute on an SVG element.
 * @param p (int)
 * @param tag (Atom)
 * @return (bool)
 */
static bool svg_prop(int p, Atom tag) {
    static u8 ok[PROP_COUNT];
    if (!ok[PROP_fill]) {
        static const char* const n[] = {"alignment-baseline",
                                        "baseline-shift",
                                        "clip-path",
                                        "clip-rule",
                                        "color",
                                        "color-interpolation",
                                        "color-interpolation-filters",
                                        "cursor",
                                        "direction",
                                        "display",
                                        "dominant-baseline",
                                        "fill",
                                        "fill-opacity",
                                        "fill-rule",
                                        "filter",
                                        "flood-color",
                                        "flood-opacity",
                                        "font-family",
                                        "font-size",
                                        "font-size-adjust",
                                        "font-stretch",
                                        "font-style",
                                        "font-variant",
                                        "font-weight",
                                        "image-rendering",
                                        "letter-spacing",
                                        "lighting-color",
                                        "marker-end",
                                        "marker-mid",
                                        "marker-start",
                                        "mask",
                                        "mask-type",
                                        "opacity",
                                        "overflow",
                                        "paint-order",
                                        "pointer-events",
                                        "shape-rendering",
                                        "stop-color",
                                        "stop-opacity",
                                        "stroke",
                                        "stroke-dasharray",
                                        "stroke-dashoffset",
                                        "stroke-linecap",
                                        "stroke-linejoin",
                                        "stroke-miterlimit",
                                        "stroke-opacity",
                                        "stroke-width",
                                        "text-anchor",
                                        "text-decoration",
                                        "text-overflow",
                                        "text-rendering",
                                        "transform-origin",
                                        "unicode-bidi",
                                        "vector-effect",
                                        "visibility",
                                        "white-space",
                                        "word-spacing",
                                        "writing-mode"};
        for (size_t i = 0; i < ARRAY_LEN(n); i++) {
            int id = css_prop_id(str_c(n[i]));
            if (id >= 0)
                ok[id] = 1;
        }
    }
    if (p < 0)
        return false;
    if (ok[p])
        return true;
    switch (p) {
    case PROP_svg_cx:
    case PROP_svg_cy:
        return tag == T_circle || tag == T_ellipse;
    case PROP_svg_r:
        return tag == T_circle;
    case PROP_svg_rx:
    case PROP_svg_ry:
        return tag == T_ellipse || tag == T_rect;
    case PROP_svg_x:
    case PROP_svg_y:
        return tag == T_svg || tag == T_rect || tag == T_image || tag == T_foreignObject ||
               tag == T_use;
    case PROP_width:
    case PROP_height:
        return tag == T_svg || tag == T_rect || tag == T_image || tag == T_foreignObject;
    default:
        return false;
    }
}

typedef VEC(CVal) Vals;
#define ADD(...)                                                                                   \
    do {                                                                                           \
        const CVal add_[] = {__VA_ARGS__};                                                         \
        for (size_t q_ = 0; q_ < ARRAY_LEN(add_); q_++)                                            \
            vec_push(o, add_[q_]);                                                                 \
    } while (0)

/**
 * transform="": numbers without units, optional commas, rotate() about a point. False when
 * malformed: the whole attribute is then ignored.
 * @param s (Str)
 * @param o (Vals*)
 * @return (bool)
 */
static bool svg_transform(Str s, Vals* o) {
    static const struct {
        const char* name;
        u8 counts;
    } f[] = {{"matrix", 1 << 6},         {"translate", 1 << 1 | 1 << 2},
             {"scale", 1 << 1 | 1 << 2}, {"rotate", 1 << 1 | 1 << 3},
             {"skewX", 1 << 1},          {"skewY", 1 << 1}};

    Arena a = {0};
    Toks t  = {0};
    toks_collect(s, &a, false, &t);
    bool ok = true;
    for (size_t i = 0; ok && i < t.n; i++) {
        if (t.p[i].type == TK_COMMA) {
            ok = i > 0 && i + 1 < t.n && t.p[i - 1].type != TK_COMMA;
            continue;
        }
        size_t k = 0, end = t.p[i].match;
        while (k < ARRAY_LEN(f) && !(t.p[i].type == TK_FUNC && str_eq(t.p[i].s, str_c(f[k].name))))
            k++;
        if (k == ARRAY_LEN(f) || end >= t.n) {
            ok = false;
            break;
        }
        f64 v[6];
        int n      = 0;
        bool comma = false;
        for (size_t j = i + 1; j < end && ok; j++) {
            if (t.p[j].type == TK_COMMA) {
                ok    = n && !comma && j + 1 < end;
                comma = true;
                continue;
            }
            comma = false;
            ok    = t.p[j].type == TK_NUM && n < 6;
            if (ok)
                v[n++] = t.p[j].num;
        }
        if (!ok || !(f[k].counts >> n & 1)) {
            ok = false;
            break;
        }
        switch (k) {
        case 0:
            ADD(FN(matrix, NUM(v[0]), COMMA, NUM(v[1]), COMMA, NUM(v[2]), COMMA, NUM(v[3]), COMMA,
                   NUM(v[4]), COMMA, NUM(v[5])));
            break;
        case 1:
            ADD(FN(translate, PX(v[0]), COMMA, PX(n > 1 ? v[1] : 0)));
            break;
        case 2:
            ADD(FN(scale, NUM(v[0]), COMMA, NUM(n > 1 ? v[1] : v[0])));
            break;
        case 3:
            if (n == 3)
                ADD(FN(translate, PX(v[1]), COMMA, PX(v[2])));
            ADD(FN(rotate, DIM(v[0], deg)));
            if (n == 3)
                ADD(FN(translate, PX(-v[1]), COMMA, PX(-v[2])));
            break;
        case 4:
            ADD(FN(skewx, DIM(v[0], deg)));
            break;
        default:
            ADD(FN(skewy, DIM(v[0], deg)));
        }
        i = end;
    }
    vec_free(&t);
    arena_free(&a);
    return ok && o->n;
}

/**
 * Report whether an attribute is a transform that maps to the CSS property.
 * @param name (Atom)
 * @param tag (Atom)
 * @return (bool)
 */
static bool transform_attr(Atom name, Atom tag) {
    return name == A_transform && tag != T_linearGradient && tag != T_radialGradient &&
           tag != T_pattern;
}

/**
 * Append an attribute's name and value to a cache key, unambiguously.
 * @param k (Buf*)
 * @param a (const Attr*)
 * @return (void)
 */
static void key_attr(Buf* k, const Attr* a) {
    buf_put(k, &a->name, sizeof a->name);
    u32 n = (u32)a->value.n;
    buf_put(k, &n, sizeof n);
    buf_puts(k, a->value);
}

/**
 * Return the presentational hints of an element, cached by content; NULL when it has none.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @return (const Decls*)
 */
const Decls* hints_for(StyleEngine* se, Element* e) {
    static Buf key;
    names_init();
    key.n                = 0;
    const Element* table = NULL;
    bool svg             = e->ns == NS_SVG;
    int rtl              = -1;
    if (e->ns == NS_HTML) {
        if ((e->tag == T_td || e->tag == T_th) && (table = table_of(e))) {
            static const Atom* const from[] = {&A_rules, &A_bordercolor};
            for (size_t i = 0; i < table->attrs.n; i++) {
                const Attr* a = &table->attrs.p[i];
                if (a->name == A_border || a->name == A_cellpadding || a->name == *from[0] ||
                    a->name == *from[1])
                    key_attr(&key, a);
            }
            if (key.n)
                buf_putc(&key, '|');
        }
        const Attr* dir = e->attrs.n ? el_attr(e, A_dir) : NULL;
        if (dir ? is(dir, "auto") : e->tag == T_bdi) {
            se->dir_auto = true;
            rtl          = sel_dir_is_rtl(e);
            buf_puts(&key, rtl ? S("R") : S("L"));
        }
        if ((e->tag == T_a || e->tag == T_area) && el_has(e, A_href)) {
            const Attr* c = link_color(e);
            if (c)
                key_attr(&key, c);
        }
        if (html_tag(e->tag))
            for (size_t i = 0; i < e->attrs.n; i++)
                if (html_relevant(e->attrs.p[i].name))
                    key_attr(&key, &e->attrs.p[i]);
    } else if (svg) {
        for (size_t i = 0; i < e->attrs.n; i++) {
            const Attr* a = &e->attrs.p[i];
            if (!a->ns_uri && (transform_attr(a->name, e->tag) ||
                               svg_prop(css_prop_id(atom_str(a->local)), e->tag)))
                key_attr(&key, a);
        }
    }
    if (!key.n)
        return NULL;
    buf_put(&key, &e->tag, sizeof e->tag);
    buf_putc(&key, (char)e->ns);
    Decls* d = map_get(&se->hints, buf_str(&key));
    if (d)
        return d->d.n ? d : NULL;
    Str base = se->doc->base_url;
    d        = decls_parse_flags((Str){"", 0}, base, svg ? PF_SVG : 0);
    if (svg)
        for (size_t i = 0; i < e->attrs.n; i++) {
            const Attr* a = &e->attrs.p[i];
            if (a->ns_uri)
                continue;
            if (transform_attr(a->name, e->tag)) {
                Vals b = {0};
                if (svg_transform(a->value, &b)) {
                    vec_push(&b, (CVal){0});
                    decls_put(d, PROP_transform, b.p);
                }
                vec_free(&b);
            } else if (svg_prop(css_prop_id(atom_str(a->local)), e->tag))
                decls_set(d, atom_str(a->local), a->value, false);
        }
    else
        html_hints(d, e, table);
    if (rtl >= 0)
        PUT(direction, {.t = CV_KW, .kw = rtl ? KW_rtl : KW_ltr});
    map_set(&se->hints, buf_str(&key), d);
    return d->d.n ? d : NULL;
}

/**
 * Report whether the hint cache should be emptied at the next safe moment.
 * @param se (const StyleEngine*)
 * @return (bool)
 */
bool hints_full(const StyleEngine* se) { return se->hints.n > MAX_CACHED; }

/**
 * Free all cached hints; matches that refer to them become invalid.
 * @param se (StyleEngine*)
 * @return (void)
 */
void hints_free(StyleEngine* se) {
    for (size_t i = 0; i < se->hints.cap; i++)
        if (se->hints.ents[i].used)
            decls_free(se->hints.ents[i].val);
    map_free(&se->hints);
    se->hints = (Map){0};
}
