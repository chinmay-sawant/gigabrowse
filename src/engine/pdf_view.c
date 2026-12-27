#include "pdf_view.h"
#include "cssc.h"
#include "web.h"
#include <math.h>

#define LD(light, dark) LIGHT_DARK(RGB(light), COMMA, RGB(dark))
#define GREY LD(0x6e6e73, 0x9d9da3)
#define HAIR PX(1), KW(solid), LD(0xdcdce1, 0x38383c)
#define THUMB_W 116.f
#define THUMB_H 150.f
#define THUMB_STEP (THUMB_H + 34.f)

enum { MAX_KEPT = 60 };

static const CRule style[] = {
    R(SEL(IS_(root)), D(color_scheme, KW(light), KW(dark))),
    R(SEL(ANY), D(box_sizing, KW(border_box))),
    R(SEL(TAG(body)), D(margin, PX(0)), D(background_color, LD(0xe9e9ee, 0x1c1c1e)),
      D(color, LD(0x1d1d1f, 0xf1f1f3)),
      D(font, PX(13), SLASH, NUM(1.4), KW(system_ui), COMMA, KW(sans_serif))),
    R(SEL(ATTR(hidden)), DI(display, KW(none))),
    R(SEL(CLASS("bar")), D(position, KW(fixed)), D(z_index, NUM(3)), D(top, PX(0)), D(left, PX(0)),
      D(right, PX(0)), D(height, PX(44)), D(display, KW(flex)), D(align_items, KW(center)),
      D(gap, PX(8)), D(padding, PX(0), PX(10)), D(background_color, LD(0xfbfbfc, 0x2a2a2d)),
      D(border_bottom, HAIR), D(user_select, KW(none)), D(white_space, KW(nowrap))),
    R(SEL(CLASS("end")), D(display, KW(flex)), D(align_items, KW(center)), D(gap, PX(2)),
      D(flex, NUM(1), NUM(1), PX(0)), D(min_width, PX(0))),
    R(SEL(CLASS("end"), CLASS("last")), D(justify_content, KW(flex_end))),
    R(SEL(CLASS("mid")), D(display, KW(flex)), D(align_items, KW(center)), D(gap, PX(2)),
      D(flex, KW(none))),
    R(SEL(CLASS("name")), D(margin_left, PX(8)), D(font_weight, NUM(600)), D(overflow, KW(hidden)),
      D(text_overflow, KW(ellipsis))),
    R(SEL(TAG(button)), D(appearance, KW(none)), D(border, NUM(0)), D(margin, NUM(0)),
      D(font, KW(inherit)), D(color, KW(inherit)), D(background, KW(none)), D(border_radius, PX(7)),
      D(height, PX(30)), D(min_width, PX(30)), D(padding, PX(0), PX(7)), D(display, KW(grid)),
      D(place_items, KW(center)), D(flex, KW(none))),
    R(SEL(TAG(button), IS_(hover)), D(background_color, LD(0xe9e9ed, 0x3e3e43))),
    R(SEL(TAG(button), IS_(active)), D(background_color, LD(0xdcdce1, 0x4c4c52))),
    R(SEL(TAG(button), ATTRN("aria-pressed")), D(background_color, LD(0xe2e2e8, 0x46464b))),
    R(SEL(IS_(focus_visible)), D(outline, PX(2), KW(solid), LD(0x0a6cff, 0x5b9dff)),
      D(outline_offset, PX(1))),
    R(SEL(CLASS("glyph")), D(display, KW(block)), D(fill, KW(none)), D(stroke, KW(currentcolor)),
      D(stroke_width, NUM(1.45)), D(stroke_linecap, KW(round)), D(stroke_linejoin, KW(round))),
    R(SEL(CLASS("percent")), D(min_width, PX(44)), D(text_align, KW(center)),
      D(font_variant_numeric, KW(tabular_nums))),
    R(SEL(CLASS("count")), D(margin, PX(0), PX(10), PX(0), PX(5)), D(color, GREY),
      D(font_variant_numeric, KW(tabular_nums))),
    R(SEL(TAG(input), CLASS("number")), D(width, PX(46)), D(height, PX(26)), D(font, KW(inherit)),
      D(font_variant_numeric, KW(tabular_nums)), D(text_align, KW(center)),
      D(padding, PX(0), PX(4)), D(color, KW(inherit)),
      D(border, PX(1), KW(solid), LD(0xcfcfd6, 0x515157)), D(border_radius, PX(6)),
      D(background_color, LD(0xffffff, 0x1f1f22))),
    M(CM_MAX_W(620), SEL(CLASS("name"), OR, CLASS("percent")), D(display, KW(none))),
    M(CM_MAX_W(400), SEL(CLASS("wide")), D(display, KW(none))),
    M(CM_MAX_W(400), SEL(CLASS("bar")), D(gap, PX(2)), D(padding, PX(0), PX(4))),
    R(SEL(CLASS("side")), D(position, KW(fixed)), D(z_index, NUM(2)), D(top, PX(44)),
      D(left, PX(0)), D(bottom, PX(0)), D(width, PX(200)), D(overflow_y, KW(auto)),
      D(background_color, LD(0xf4f4f6, 0x242427)), D(border_right, HAIR), D(user_select, KW(none))),
    R(SEL(CLASS("tabs")), D(position, KW(sticky)), D(z_index, NUM(1)), D(top, PX(0)),
      D(display, KW(flex)), D(gap, PX(2)), D(padding, PX(8)),
      D(background_color, LD(0xf4f4f6, 0x242427))),
    R(SEL(CLASS("tabs"), DESC, TAG(button)), D(flex, NUM(1), NUM(1), PX(0)), D(height, PX(26))),
    R(SEL(CLASS("thumbs")), D(position, KW(relative))),
    R(SEL(CLASS("thumb")), D(position, KW(absolute)), D(left, PX(0)), D(right, PX(0)),
      D(display, KW(flex)), D(flex_direction, KW(column)), D(align_items, KW(center)),
      D(gap, PX(5)), D(color, GREY), D(font_size, PX(12)), D(text_decoration, KW(none)),
      D(font_variant_numeric, KW(tabular_nums))),
    R(SEL(CLASS("thumb"), DESC, TAG(canvas)), D(background_color, RGB(0xffffff)),
      D(border_radius, PX(2)), D(box_shadow, PX(0), PX(0), PX(0), PX(1), RGBA(0, 0, 0, .18))),
    R(SEL(CLASS("thumb"), ATTRN("aria-current")), D(color, LD(0x1d1d1f, 0xf1f1f3)),
      D(font_weight, NUM(600))),
    R(SEL(CLASS("thumb"), ATTRN("aria-current"), DESC, TAG(canvas)),
      D(box_shadow, PX(0), PX(0), PX(0), PX(3), LD(0x0a6cff, 0x5b9dff))),
    R(SEL(CLASS("outline")), D(padding, PX(0), PX(8), PX(16))),
    R(SEL(CLASS("outline"), DESC, TAG(a)), D(display, KW(block)), D(color, KW(inherit)),
      D(text_decoration, KW(none)), D(border_radius, PX(6)), D(padding, PX(4), PX(8)),
      D(overflow_wrap, KW(anywhere))),
    R(SEL(CLASS("outline"), DESC, TAG(a), IS_(hover)), D(background_color, LD(0xe6e6ea, 0x36363a))),
    R(SEL(CLASS("pages")), D(position, KW(relative)), D(margin_top, PX(44))),
    R(SEL(CLASS("page")), D(position, KW(absolute)), D(background_color, RGB(0xffffff)),
      D(box_shadow, PX(0), PX(1), PX(4), RGBA(0, 0, 0, .28)), D(color_scheme, KW(light)),
      D(overflow, KW(hidden))),
    R(SEL(CLASS("page"), CHILD, TAG(canvas)), D(position, KW(absolute)), D(display, KW(block)),
      D(pointer_events, KW(none))),
    R(SEL(CLASS("layer")), D(position, KW(absolute)), D(left, PX(0)), D(top, PX(0)),
      D(transform_origin, NUM(0), NUM(0)), D(color, KW(transparent))),
    R(SEL(CLASS("line")), D(position, KW(absolute)), D(white_space, KW(pre)),
      D(font_family, KW(sans_serif)), D(transform_origin, NUM(0), NUM(0)), D(cursor, KW(text))),
    R(SEL(CLASS("line"), PE(selection)), D(color, KW(transparent)),
      D(background_color, RGBA(10, 108, 255, .3))),
    R(SEL(CLASS("link")), D(position, KW(absolute)), D(border_radius, PX(1))),
    R(SEL(CLASS("link"), IS_(hover)), D(background_color, RGBA(10, 108, 255, .12))),
    R(SEL(CLASS("field")), D(position, KW(absolute)), D(margin, NUM(0)), D(border, NUM(0)),
      D(border_radius, NUM(0)), D(padding, PX(0), PX(2)), D(resize, KW(none)),
      D(font_family, KW(sans_serif)), D(color, RGB(0)), D(background_color, RGB(0xe8f0ff))),
    R(SEL(CLASS("field"), IS_(focus)), D(outline, PX(1), KW(solid), RGB(0x0a6cff)),
      D(outline_offset, NUM(0)), D(background_color, RGB(0xffffff))),
    R(SEL(CLASS("middle")), D(text_align, KW(center))),
    R(SEL(CLASS("right")), D(text_align, KW(right))),
    R(SEL(CLASS("note")), D(flex, KW(none)), D(margin_left, PX(8)), D(padding, PX(1), PX(8)),
      D(border_radius, PX(9)), D(font_size, PX(12)), D(color, LD(0x8a4b00, 0xffc37a)),
      D(background_color, LD(0xffecd2, 0x4a3414))),
    R(SEL(CLASS("mark")), D(position, KW(absolute)), D(pointer_events, KW(none)),
      D(background_color, RGBA(255, 214, 0, .4))),
    R(SEL(CLASS("mark"), CLASS("now")), D(background_color, RGBA(255, 128, 0, .5))),
    R(SEL(CLASS("box")), D(max_width, PX(320)), D(margin, DIM(24, vh), KW(auto), PX(0)),
      D(padding, PX(0), PX(16)), D(text_align, KW(center)), D(overflow_wrap, KW(anywhere))),
    R(SEL(CLASS("box"), DESC, TAG(p)), D(margin, PX(0), PX(0), PX(14))),
    R(SEL(CLASS("dim")), D(color, GREY)),
    R(SEL(CLASS("box"), DESC, TAG(input)), D(width, PCT(100)), D(height, PX(34)),
      D(padding, PX(0), PX(11)), D(font, KW(inherit)), D(color, KW(inherit)),
      D(border, PX(1), KW(solid), LD(0xcfcfd6, 0x4a4a50)), D(border_radius, PX(8)),
      D(background_color, LD(0xffffff, 0x252528))),
    R(SEL(CLASS("box"), DESC, TAG(button)), D(margin, PX(12), KW(auto), PX(0)),
      D(padding, PX(0), PX(18)), D(background_color, RGB(0x0a6cff)), D(color, RGB(0xffffff)),
      D(font_weight, NUM(500))),
    M(CM_PRINT, SEL(CLASS("bar"), OR, CLASS("side")), D(display, KW(none))),
};

static const struct {
    const char *label, *icon;
} buttons[PDF_B_COUNT] = {
    [PDF_B_SIDE] = {"Sidebar", "M2.5 3h11v10h-11zM6.2 3v10"},
    [PDF_B_OUT]  = {"Zoom out", "M3.5 8h9"},
    [PDF_B_IN]   = {"Zoom in", "M3.5 8h9M8 3.5v9"},
    [PDF_B_FIT]  = {"Fit to width", "M2.2 3v10M13.8 3v10M4.6 8h6.8M6.4 6.2L4.6 8l1.8 1.8M9.6 "
                                     "6.2L11.4 8 9.6 9.8"},
    [PDF_B_TURN] =
        {"Rotate",
         "M2.6 6.8h6.6v6.8H2.6zM5.6 3.4h4a3.6 3.6 0 0 1 3.6 3.6v2.2M11.1 7.2l2.1 2.1 2.1-2.1"},
    [PDF_B_PRINT]   = {"Print", "M4.5 6V2.5h7V6M4.5 11.5h-2V6h11v5.5h-2M4.5 9.5h7v4h-7z"},
    [PDF_B_SAVE]    = {"Save the file", "M8 2.5v7.3M4.9 6.9L8 10l3.1-3.1M3 13.2h10"},
    [PDF_B_PAGES]   = {"Pages", NULL},
    [PDF_B_OUTLINE] = {"Contents", NULL},
    [PDF_B_OPEN]    = {"Open", NULL},
};

/**
 * Appends an element of a class, which may be NULL.
 * @param v (View*)
 * @param parent (Element*)
 * @param tag (Atom)
 * @param cls (const char*)
 * @return (Element*)
 */
Element* pdf_add(View* v, Element* parent, Atom tag, const char* cls) {
    Element* e = el_new(v->doc, NS_HTML, tag);
    if (cls)
        el_set(e, A_class, str_c(cls));
    if (parent)
        node_append(&parent->n, &e->n);
    return e;
}

/**
 * Takes a node of the viewer out of the document.
 * @param v (View*)
 * @param n (Node*)
 * @return (void)
 */
void pdf_take(View* v, Node* n) {
    v->pdf->own = true;
    node_remove(n);
    v->pdf->own = false;
}

/**
 * Replaces what is in an element by a text.
 * @param e (Element*)
 * @param s (Str)
 * @return (void)
 */
static void say(Element* e, Str s) {
    Node* n = e->n.first;
    if (n && is_text(n) && !n->next) {
        if (!str_eq(buf_str(&as_text(n)->data), s))
            text_replace((Text*)n, 0, SIZE_MAX, s);
        return;
    }
    while (e->n.first)
        node_remove(e->n.first);
    node_append(&e->n, text_new(e->n.doc, s));
}

/**
 * Shows or hides an element.
 * @param e (Element*)
 * @param on (bool)
 * @return (void)
 */
static void show(Element* e, bool on) {
    if (on)
        el_remove_attr(e, A_hidden);
    else if (!el_has(e, A_hidden))
        el_set(e, A_hidden, S(""));
}

/**
 * Puts an element with a position at a place.
 * @param v (View*)
 * @param e (Element*)
 * @param r (Rect)
 * @return (void)
 */
void pdf_place(View* v, Element* e, Rect r) {
    style_inline_table(
        v->se, e,
        (const CDecl[]){
            D(left, PX(r.x)), D(top, PX(r.y)), D(width, PX(r.w)), D(height, PX(r.h)), {0}});
}

/**
 * Appends a button of the viewer.
 * @param v (View*)
 * @param parent (Element*)
 * @param b (PdfButton)
 * @param cls (const char*)
 * @return (Element*)
 */
static Element* button(View* v, Element* parent, PdfButton b, const char* cls) {
    PdfView* o = v->pdf;
    Element* e = o->btn[b] = pdf_add(v, parent, T_button, cls);
    el_set(e, A_type, S("button"));
    if (!buttons[b].icon) {
        say(e, str_c(buttons[b].label));
        return e;
    }
    el_set(e, A_title, str_c(buttons[b].label));
    el_set(e, ATOM("aria-label"), str_c(buttons[b].label));
    Element *svg = el_new(v->doc, NS_SVG, T_svg), *path = el_new(v->doc, NS_SVG, T_path);
    el_set(svg, A_class, S("glyph"));
    el_set(svg, A_viewBox, S("0 0 16 16"));
    el_set(svg, A_width, S("16"));
    el_set(svg, A_height, S("16"));
    el_set(svg, ATOM("aria-hidden"), S("true"));
    el_set(path, A_d, str_c(buttons[b].icon));
    node_append(&svg->n, &path->n);
    node_append(&e->n, &svg->n);
    return e;
}

/**
 * Marks a button as pressed in, or not.
 * @param e (Element*)
 * @param on (bool)
 * @return (void)
 */
static void press(Element* e, bool on) {
    if (on)
        el_set(e, ATOM("aria-pressed"), S("true"));
    else
        el_remove_attr(e, ATOM("aria-pressed"));
}

/**
 * Turns points of a page, as the file has it, into CSS pixels of its box at a zoom.
 * @param o (const PdfView*)
 * @param page (int)
 * @param zoom (f32)
 * @return (Mat)
 */
Mat pdf_page_mat(const PdfView* o, int page, f32 zoom) {
    f32 w, h;
    pdf_page_size(o->doc, page, &w, &h);
    switch (o->turn) {
    case 1:
        return (Mat){0, zoom, -zoom, 0, h * zoom, 0};
    case 2:
        return (Mat){-zoom, 0, 0, -zoom, w * zoom, h * zoom};
    case 3:
        return (Mat){0, -zoom, zoom, 0, 0, w * zoom};
    default:
        return (Mat){zoom, 0, 0, zoom, 0, 0};
    }
}

/**
 * Gives the size of the box of a page at a zoom, whole device pixels.
 * @param o (const PdfView*)
 * @param page (int)
 * @param zoom (f32)
 * @param w (f32*)
 * @param h (f32*)
 * @return (void)
 */
void pdf_page_box(const PdfView* o, int page, f32 zoom, f32* w, f32* h) {
    f32 a, b, px = o->dpr > 0 ? o->dpr : 1;
    pdf_page_size(o->doc, page, &a, &b);
    if (o->turn & 1) {
        f32 t = a;
        a     = b;
        b     = t;
    }
    *w = MAX(roundf(a * zoom * px), 1) / px;
    *h = MAX(roundf(b * zoom * px), 1) / px;
}

/**
 * Tells how much of the window the toolbar takes.
 * @param o (const PdfView*)
 * @return (f32)
 */
static f32 bar_of(const PdfView* o) { return o->bar_off ? 0 : PDF_BAR; }

/**
 * Tells how much of the window the sidebar takes; on a narrow one it lies over the pages.
 * @param o (const PdfView*)
 * @return (f32)
 */
static f32 side_of(const PdfView* o) { return o->side_open && o->w > 560 ? PDF_SIDE : 0; }

/**
 * Finds the page that is at a height of the column of pages, the first for what is above.
 * @param o (const PdfView*)
 * @param y (f64)
 * @return (int)
 */
static int page_at(const PdfView* o, f64 y) {
    int a = 0, b = o->n - 1;
    while (a < b) {
        int m = a + (b - a + 1) / 2;
        if (o->top[m] - PDF_GAP / 2 <= y)
            a = m;
        else
            b = m - 1;
    }
    return a;
}

/**
 * Works out the zoom of a mode that depends on the window.
 * @param o (const PdfView*)
 * @return (f32)
 */
static f32 fitted(const PdfView* o) {
    f32 w, h;
    pdf_page_size(o->doc, o->current, &w, &h);
    if (o->turn & 1) {
        f32 t = w;
        w     = h;
        h     = t;
    }
    f32 zw = (o->w - side_of(o) - 2 * PDF_GAP) / w, zh = (o->h - bar_of(o) - 2 * PDF_GAP) / h;
    if (o->fit == FIT_AUTO)
        zw = MIN(zw, 1.25f * 96 / 72);
    else if (o->fit == FIT_PAGE)
        zw = MIN(zw, zh);
    return CLAMP(zw, 0.05f, 20);
}

/**
 * Puts a page box where it belongs.
 * @param v (View*)
 * @param s (PdfSlot*)
 * @return (void)
 */
static void place_slot(View* v, PdfSlot* s) {
    PdfView* o = v->pdf;
    f32 w, h, full = o->w - side_of(o);
    pdf_page_box(o, s->page, o->zoom, &w, &h);
    Mat m = pdf_page_mat(o, s->page, o->zoom);
    f32 x = MAX(roundf((full - w) / 2 * o->dpr) / o->dpr, PDF_GAP);
    pdf_place(v, s->el, (Rect){x, (f32)o->top[s->page], w, h});
    pdf_place(v, s->canvas, (Rect){0, 0, w, h});
    f32 pw, ph;
    pdf_page_size(o->doc, s->page, &pw, &ph);
    style_inline_table(
        v->se, s->layer,
        (const CDecl[]){D(width, PX(pw)),
                        D(height, PX(ph)),
                        D(transform, FN(matrix, NUM(m.a), COMMA, NUM(m.b), COMMA, NUM(m.c), COMMA,
                                        NUM(m.d), COMMA, NUM(m.e), COMMA, NUM(m.f))),
                        {0}});
}

/**
 * Returns the visible part of a page, in CSS pixels from its corner.
 * @param v (const View*)
 * @param s (const PdfSlot*)
 * @return (Rect)
 */
Rect pdf_window(const View* v, const PdfSlot* s) {
    const PdfView* o = v->pdf;
    f32 w, h, side = side_of(o);
    pdf_page_box(o, s->page, o->zoom, &w, &h);
    f32 x = MAX((o->w - side - w) / 2, PDF_GAP), y = (f32)(o->top[s->page] - v->sy);
    return rect_intersect((Rect){v->sx - x, -y, o->w - side, o->h - bar_of(o)}, (Rect){0, 0, w, h});
}

/**
 * Finds the places of all pages for the window and the zoom, and moves those that have nodes.
 * @param v (View*)
 * @return (void)
 */
static void lay_out(View* v) {
    PdfView* o = v->pdf;
    if (o->fit != FIT_NONE)
        o->zoom = fitted(o);
    f64 y    = PDF_GAP;
    f32 wide = 0;
    for (int i = 0; i < o->n; i++) {
        f32 w, h;
        pdf_page_box(o, i, o->zoom, &w, &h);
        o->top[i] = y;
        y += h + PDF_GAP;
        wide = MAX(wide, w);
    }
    o->top[o->n] = y;
    f32 side     = side_of(o);
    style_inline_table(v->se, o->pages,
                       (const CDecl[]){D(margin_top, PX(bar_of(o))),
                                       D(margin_left, PX(side)),
                                       D(height, PX(y)),
                                       D(width, PX(MAX(o->w - side, wide + 2 * PDF_GAP))),
                                       {0}});
    for (size_t i = 0; i < o->slots.n; i++)
        place_slot(v, o->slots.p[i]);
    char t[24];
    snprintf(t, sizeof t, "%.0f%%", o->zoom * o->page_zoom * 72 / 96 * 100);
    say(o->percent, str_c(t));
}

/**
 * Lays the pages out anew and keeps the place that is in the middle of the window.
 * @param v (View*)
 * @return (void)
 */
static void lay_out_again(View* v) {
    PdfView* o = v->pdf;
    f64 mid = (o->h - bar_of(o)) / 2, y = v->sy + mid;
    int page = page_at(o, y);
    f64 span = o->top[page + 1] - o->top[page];
    f64 at   = v->sy < 1 ? 0 : span > 0 ? (y - o->top[page]) / span : 0;
    f32 w0 = MAX(o->w, 1), x0 = v->sx + (w0 - side_of(o)) / 2, w, h, w1;
    pdf_page_box(o, page, o->zoom, &w, &h);
    f32 z0 = o->zoom;
    lay_out(v);
    pdf_page_box(o, page, o->zoom, &w1, &h);
    bool top = v->sy < 1;
    f32 x    = w > w0 ? x0 * o->zoom / z0 : MAX((w1 - w0) / 2 + PDF_GAP, 0) + (w0 - side_of(o)) / 2;
    view_scroll(v, x - (o->w - side_of(o)) / 2,
                top ? 0 : (f32)(o->top[page] + at * (o->top[page + 1] - o->top[page]) - mid));
}

/**
 * Scrolls to a place on a page, given in points; NAN for its top.
 * @param v (View*)
 * @param page (int)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void pdf_goto(View* v, int page, f32 x, f32 y) {
    PdfView* o = v->pdf;
    if (page < 0 || page >= o->n)
        return;
    f32 sy = (f32)o->top[page] - PDF_GAP / 2, sx = v->sx;
    if (isfinite(y)) {
        Mat m   = pdf_page_mat(o, page, o->zoom);
        Point p = mat_apply(m, isfinite(x) ? x : 0, y);
        sy += CLAMP(p.y, 0, 1e6f);
    }
    view_scroll(v, sx, sy);
}

/**
 * Tells which pages the selection goes through, first above last when there is none.
 * @param v (const View*)
 * @param first (int*)
 * @param last (int*)
 * @return (void)
 */
static void selected_pages(const View* v, int* first, int* last) {
    const PdfView* o = v->pdf;
    *first           = o->n;
    *last            = -1;
    for (size_t i = 0; i < o->slots.n; i++) {
        const PdfSlot* s   = o->slots.p[i];
        const Node* ends[] = {v->anchor.node, v->caret.node, v->focus ? &v->focus->n : NULL};
        for (size_t k = 0; k < ARRAY_LEN(ends); k++)
            if (ends[k] && node_contains(&s->el->n, ends[k])) {
                *first = MIN(*first, s->page);
                *last  = MAX(*last, s->page);
            }
    }
}

/**
 * Gives nodes to the pages in a range, in their order, and takes them from the others.
 * @param v (View*)
 * @param a (int)
 * @param b (int)
 * @return (void)
 */
static void populate(View* v, int a, int b) {
    PdfView* o = v->pdf;
    int sa, sb;
    selected_pages(v, &sa, &sb);
    if (sb >= sa) {
        int from = MIN(sa, a), to = MAX(sb, b);
        if (to - from < MAX_KEPT) {
            sa = from;
            sb = to;
        }
    }
    for (size_t i = o->slots.n; i-- > 0;) {
        PdfSlot* s = o->slots.p[i];
        if ((s->page >= a && s->page <= b) || (s->page >= sa && s->page <= sb))
            continue;
        pdf_poll(v);
        pdf_slot_free(v, s);
        vec_remove(&o->slots, i);
    }
    size_t at = 0;
    for (int page = a; page <= b; page++) {
        while (at < o->slots.n && o->slots.p[at]->page < page)
            at++;
        if (at < o->slots.n && o->slots.p[at]->page == page)
            continue;
        PdfSlot* s = xcalloc(1, sizeof *s);
        s->page    = page;
        s->el      = pdf_add(v, NULL, T_div, "page");
        s->canvas  = pdf_add(v, s->el, T_canvas, NULL);
        s->layer   = pdf_add(v, s->el, T_div, "layer");
        Buf label  = {0};
        buf_printf(&label, "Page %d", page + 1);
        el_set(s->el, ATOM("role"), S("region"));
        el_set(s->el, ATOM("aria-label"), buf_str(&label));
        buf_free(&label);
        place_slot(v, s);
        node_insert(&o->pages->n, &s->el->n, at < o->slots.n ? &o->slots.p[at]->el->n : NULL);
        vec_insert(&o->slots, at, s);
    }
}

/**
 * Gives nodes to the small pages that the sidebar shows.
 * @param v (View*)
 * @return (void)
 */
static void populate_thumbs(View* v) {
    PdfView* o = v->pdf;
    int a = 1, b = 0;
    if (o->side_open && !el_has(o->thumbs, A_hidden)) {
        ElX* x = elx(v, o->side, false);
        f32 y  = x ? x->sy : 0;
        a      = CLAMP((int)((y - 100) / THUMB_STEP), 0, o->n - 1);
        b      = CLAMP((int)((y + o->h) / THUMB_STEP), 0, o->n - 1);
    }
    for (size_t i = o->small.n; i-- > 0;)
        if (o->small.p[i]->page < a || o->small.p[i]->page > b) {
            pdf_thumb_free(v, o->small.p[i]);
            vec_remove(&o->small, i);
        }
    size_t at = 0;
    for (int page = a; page <= b; page++) {
        while (at < o->small.n && o->small.p[at]->page < page)
            at++;
        if (at < o->small.n && o->small.p[at]->page == page)
            continue;
        PdfThumb* t = xcalloc(1, sizeof *t);
        Buf s       = {0};
        t->page     = page;
        t->el       = pdf_add(v, NULL, T_a, "thumb");
        t->canvas   = pdf_add(v, t->el, T_canvas, NULL);
        buf_printf(&s, "#page=%d", page + 1);
        el_set(t->el, A_href, buf_str(&s));
        s.n = 0;
        buf_printf(&s, "%d", page + 1);
        say(pdf_add(v, t->el, T_span, NULL), buf_str(&s));
        buf_free(&s);
        f32 w, h;
        pdf_page_box(o, page, 1, &w, &h);
        f32 k = MIN(THUMB_W / w, THUMB_H / h);
        style_inline_table(v->se, t->el,
                           (const CDecl[]){D(top, PX((f32)page * THUMB_STEP + 6)), {0}});
        style_inline_table(
            v->se, t->canvas,
            (const CDecl[]){D(width, PX(MAX(w * k, 1))), D(height, PX(MAX(h * k, 1))), {0}});
        node_insert(&o->thumbs->n, &t->el->n, at < o->small.n ? &o->small.p[at]->el->n : NULL);
        vec_insert(&o->small, at, t);
    }
    for (size_t i = 0; i < o->small.n; i++) {
        PdfThumb* t = o->small.p[i];
        bool on     = t->page == o->current;
        if (on != el_has(t->el, ATOM("aria-current"))) {
            if (on)
                el_set(t->el, ATOM("aria-current"), S("page"));
            else
                el_remove_attr(t->el, ATOM("aria-current"));
        }
    }
}

/**
 * Notes which page is the one being read: number, and the sidebar follows.
 * @param v (View*)
 * @return (void)
 */
static void note_current(View* v) {
    PdfView* o = v->pdf;
    int page   = page_at(o, v->sy + (o->h - bar_of(o)) * 0.4);
    if (v->sy < 1)
        page = 0;
    bool moved = page != o->current || o->follow;
    o->current = page;
    char t[16];
    snprintf(t, sizeof t, "%d", page + 1);
    if (v->focus != o->number && !str_eq(control_value(o->number), str_c(t)))
        control_set_value(o->number, str_c(t));
    if (!moved || !o->side_open || el_has(o->thumbs, A_hidden))
        return;
    o->follow = !box_of(&o->side->n);
    if (o->follow)
        return;
    ElX* x = elx(v, o->side, false);
    f32 y = x ? x->sy : 0, at = (f32)page * THUMB_STEP, room = o->h - PDF_BAR - 42;
    if (at < y || at + THUMB_STEP > y + room)
        page_scroll_element(v->p, o->side, 0, at - (room - THUMB_STEP) / 2, false);
}

/**
 * Before each frame: follows the window, the scroll position and what was typed.
 * @param v (View*)
 * @return (void)
 */
void pdf_view_frame(View* v) {
    PdfView* o = v->pdf;
    if (!o || !o->n || o->status != PDF_OK)
        return;
    f32 w, h, dpr, zoom = v->p->zoom;
    page_viewport(v->p, &w, &h, &dpr);
    if (!(w > 0) || !(h > 0))
        return;
    if (w != o->w || h != o->h || dpr != o->dpr || zoom != o->page_zoom) {
        bool first = !(o->w > 0);
        if (!first && zoom != o->page_zoom)
            o->fit = FIT_NONE;
        o->w         = w;
        o->h         = h;
        o->dpr       = dpr;
        o->page_zoom = zoom;
        if (first)
            lay_out(v);
        else
            lay_out_again(v);
    }
    note_current(v);
    f64 y0 = v->sy - o->h * 0.5, y1 = v->sy + o->h * 1.5;
    populate(v, page_at(o, y0), page_at(o, y1));
    populate_thumbs(v);
    pdf_poll(v);
    pdf_wake(v);
}

/**
 * Does what is due for some milliseconds: pictures of what is in sight first, then text.
 * @param v (View*)
 * @param t (Task*)
 * @return (void)
 */
static void tick(View* v, Task* t) {
    UNUSED(t);
    PdfView* o = v->pdf;
    o->ticking = false;
    f64 until  = now_ms() + 12;
    bool more  = true;
    while (more && now_ms() < until) {
        more = pdf_paint_step(v, until - now_ms());
        if (!more)
            more = pdf_find_step(v, until);
    }
    if (more)
        pdf_wake(v);
}

/**
 * Has tick called soon.
 * @param v (View*)
 * @return (void)
 */
void pdf_wake(View* v) {
    if (v->pdf->ticking)
        return;
    v->pdf->ticking = true;
    view_post(v, tick, NULL, (Str){0}, 0);
}

/**
 * Gives the name of the file: the last part of its address, with an extension.
 * @param v (const View*)
 * @param out (Buf*) or NULL, to know only whether there is one
 * @return (void)
 */
static void file_name(const View* v, Buf* out) {
    Str p = v->url.path;
    for (size_t i = p.n; i-- > 0;)
        if (p.p[i] == '/') {
            p = str_sub(p, i + 1, p.n);
            break;
        }
    if (!str_eq(v->url.scheme, S("data")) && !str_eq(v->url.scheme, S("blob")))
        url_percent_decode(p, out);
    if (!out->n)
        buf_puts(out, S("document"));
    if (!str_ieq(str_sub(buf_str(out), out->n - MIN(out->n, 4), out->n), S(".pdf")))
        buf_puts(out, S(".pdf"));
}

/**
 * Makes the page of the viewer, which says that the file is on its way.
 * @param v (View*)
 * @return (void)
 */
void view_doc_pdf(View* v) {
    PdfView* o = v->pdf = xcalloc(1, sizeof *o);
    o->status           = PDF_LOCKED;
    Element* html       = el_new(v->doc, NS_HTML, T_html);
    Element *head = pdf_add(v, html, T_head, NULL), *m = pdf_add(v, head, T_meta, NULL);
    el_set(m, A_name, S("color-scheme"));
    el_set(m, A_content, S("light dark"));
    Buf name = {0};
    file_name(v, &name);
    o->heading = pdf_add(v, head, T_title, NULL);
    say(o->heading, buf_str(&name));
    o->body = pdf_add(v, html, T_body, NULL);
    o->box  = pdf_add(v, o->body, T_div, "box");
    say(pdf_add(v, o->box, T_p, "dim"), S("Loading\xE2\x80\xA6"));
    Sheet* s = sheet_from_table(style, ARRAY_LEN(style), ORIGIN_AUTHOR);
    page_set_adopted_sheets(v->p, &v->doc->n, &s, 1);
    sheet_unref(s);
    node_append(&v->doc->n, &html->n);
    buf_free(&name);
}

/**
 * Lists the outline as links.
 * @param v (View*)
 * @return (void)
 */
static void fill_outline(View* v) {
    PdfView* o = v->pdf;
    const PdfOutline* e;
    int n = pdf_contents(o->doc, &e);
    for (int i = 0; i < n; i++) {
        Element* a = pdf_add(v, o->outline, T_a, NULL);
        say(a, e[i].title.n ? e[i].title : S("\xE2\x80\xA6"));
        style_inline_table(
            v->se, a, (const CDecl[]){D(padding_left, PX(8 + 14 * (f32)MIN(e[i].level, 8))), {0}});
        Buf to = {0};
        pdf_href(&e[i].to, &to);
        if (to.n)
            el_set(a, A_href, buf_str(&to));
        buf_free(&to);
    }
    if (!n) {
        o->btn[PDF_B_OUTLINE] = NULL;
        return;
    }
    Element* tabs = pdf_add(v, NULL, T_div, "tabs");
    button(v, tabs, PDF_B_PAGES, NULL);
    button(v, tabs, PDF_B_OUTLINE, NULL);
    press(o->btn[PDF_B_PAGES], true);
    node_insert(&o->side->n, &tabs->n, o->side->n.first);
}

/**
 * Builds toolbar, sidebar and the column of pages for a file that is open.
 * @param v (View*)
 * @return (void)
 */
static void build(View* v) {
    PdfView* o = v->pdf;
    o->n       = pdf_page_count(o->doc);
    o->top     = xcalloc((size_t)o->n + 1, sizeof *o->top);
    pdf_take(v, &o->box->n);
    o->box = o->password = NULL;
    Buf name             = {0};
    buf_puts(&name, str_trim(pdf_title(o->doc)));
    if (!name.n)
        file_name(v, &name);
    say(o->heading, buf_str(&name));
    v->title_dirty = true;

    o->bar = pdf_add(v, o->body, T_div, "bar");
    el_set(o->bar, ATOM("role"), S("toolbar"));
    Element* e = pdf_add(v, o->bar, T_div, "end");
    button(v, e, PDF_B_SIDE, NULL);
    o->title = pdf_add(v, e, T_div, "name");
    say(o->title, buf_str(&name));
    o->mid    = pdf_add(v, o->bar, T_div, "mid");
    o->number = pdf_add(v, o->mid, T_input, "number");
    el_set(o->number, ATOM("inputmode"), S("numeric"));
    el_set(o->number, ATOM("autocomplete"), S("off"));
    el_set(o->number, ATOM("aria-label"), S("Page number"));
    o->count = pdf_add(v, o->mid, T_span, "count");
    name.n   = 0;
    buf_printf(&name, "of %d", o->n);
    say(o->count, buf_str(&name));
    buf_free(&name);
    button(v, o->mid, PDF_B_OUT, "wide");
    o->percent = pdf_add(v, o->mid, T_span, "percent");
    button(v, o->mid, PDF_B_IN, "wide");
    button(v, o->mid, PDF_B_FIT, "wide");
    e = pdf_add(v, o->bar, T_div, "end last");
    button(v, e, PDF_B_TURN, "wide");
    button(v, e, PDF_B_SAVE, NULL);

    o->side    = pdf_add(v, o->body, T_nav, "side");
    o->thumbs  = pdf_add(v, o->side, T_div, "thumbs");
    o->outline = pdf_add(v, o->side, T_div, "outline");
    show(o->side, false);
    show(o->outline, false);
    style_inline_table(v->se, o->thumbs,
                       (const CDecl[]){D(height, PX((f32)o->n * THUMB_STEP + 8)), {0}});
    fill_outline(v);
    o->pages = pdf_add(v, o->body, T_main, "pages");
    if (str_find(v->url.fragment, S("toolbar=0")) >= 0) {
        o->bar_off = true;
        show(o->bar, false);
    }
    o->status = PDF_OK;
    v->force  = true;
    pdf_view_frame(v);
}

/**
 * Says something in the middle of the page instead of a file.
 * @param v (View*)
 * @param text (Str)
 * @param cls (const char*)
 * @return (Element*)
 */
static Element* message(View* v, Str text, const char* cls) {
    PdfView* o = v->pdf;
    while (o->box->n.first)
        pdf_take(v, o->box->n.first);
    say(pdf_add(v, o->box, T_p, cls), text);
    return o->box;
}

/**
 * Asks for the password of the file.
 * @param v (View*)
 * @param again (bool)
 * @return (void)
 */
static void ask_password(View* v, bool again) {
    PdfView* o  = v->pdf;
    Element* e  = message(v,
                         again ? S("That password does not open the file. Try another one.")
                                : S("This file is protected. Enter its password to read it."),
                          NULL);
    o->password = pdf_add(v, e, T_input, NULL);
    el_set(o->password, A_type, S("password"));
    el_set(o->password, ATOM("autocomplete"), S("off"));
    el_set(o->password, ATOM("aria-label"), S("Password"));
    button(v, e, PDF_B_OPEN, NULL);
    page_set_focus(v->p, o->password, true);
}

/**
 * Takes the whole file, once it is there; cut: as much of it as came before the connection ended.
 * @param v (View*)
 * @param data (Buf*)
 * @param cut (bool)
 * @return (void)
 */
void pdf_view_load(View* v, Buf* data, bool cut) {
    const Str lost = S("The connection ended before the whole file was here. Reload to try again.");
    PdfView* o     = v->pdf;
    if (o->lost)
        return;
    o->doc = pdf_open(data, &o->status);
    if (o->status == PDF_LOCKED)
        ask_password(v, false);
    else if (!o->doc)
        message(v, cut ? lost : S("This file is damaged and cannot be shown."), NULL);
    else
        build(v);
    if (cut && o->status == PDF_OK) {
        Element* e = pdf_add(v, as_el(o->title->n.parent), T_span, "note");
        say(e, S("Incomplete"));
        el_set(e, A_title, lost);
    }
}

/**
 * Frees the viewer of a document that goes.
 * @param v (View*)
 * @return (void)
 */
void pdf_view_free(View* v) {
    PdfView* o = v->pdf;
    if (!o)
        return;
    pdf_job_drop(v);
    for (size_t i = 0; i < o->slots.n; i++)
        pdf_slot_free(v, o->slots.p[i]);
    for (size_t i = 0; i < o->small.n; i++)
        pdf_thumb_free(v, o->small.p[i]);
    for (size_t i = 0; i < o->left.n; i++)
        surface_free(o->left.p[i]);
    vec_free(&o->left);
    vec_free(&o->slots);
    vec_free(&o->small);
    pdf_find_free(o);
    free(o->top);
    pdf_close(o->doc);
    free(o);
    v->pdf = NULL;
}

/**
 * Gives the bytes of the file as it is now, the values of its fields included.
 * @param p (Page*)
 * @param out (Buf*)
 * @return (bool)
 */
bool page_pdf(Page* p, Buf* out) {
    PdfView* o = p && !p->dead ? p->v->pdf : NULL;
    if (!o || !o->doc)
        return false;
    if (!out)
        return true;
    if (o->status == PDF_OK)
        pdf_poll(p->v);
    if (pdf_changed(o->doc))
        pdf_save(o->doc, out);
    else
        buf_puts(out, pdf_bytes(o->doc));
    return true;
}

/**
 * Hands the file to the downloads, from memory: the address may give something else by now.
 * @param v (View*)
 * @return (void)
 */
static void save(View* v) {
    Buf bytes = {0}, url = {0}, name = {0};
    if (page_pdf(v->p, &bytes) && view_web(v)) {
        web_blob_url(v->web, &bytes, S("application/pdf"), &url);
        file_name(v, &name);
        host_download(v->p, buf_str(&url), buf_str(&name), v->site);
    }
    buf_free(&bytes);
    buf_free(&url);
    buf_free(&name);
}

/**
 * Tells whether fields were filled in that are nowhere but here.
 * @param v (const View*)
 * @return (bool)
 */
bool pdf_view_changed(const View* v) { return v->pdf && v->pdf->doc && pdf_changed(v->pdf->doc); }

/**
 * Sets a zoom of the user's choice.
 * @param v (View*)
 * @param k (f32)
 * @return (void)
 */
static void zoom_by(View* v, f32 k) {
    PdfView* o = v->pdf;
    f32 was    = o->zoom;
    o->fit     = FIT_NONE;

    f64 mid = (o->h - bar_of(o)) / 2, y = v->sy + mid;
    int page = page_at(o, y);
    f64 at   = (y - o->top[page]) / (o->top[page + 1] - o->top[page]);
    f32 sx   = v->sx + (o->w - side_of(o)) / 2;
    o->zoom  = CLAMP(was * k, 0.1f, 16);
    lay_out(v);
    view_scroll(v, sx * o->zoom / was - (o->w - side_of(o)) / 2,
                (f32)(o->top[page] + at * (o->top[page + 1] - o->top[page]) - mid));
}

/**
 * Shows the small pages or the outline in the sidebar.
 * @param o (PdfView*)
 * @param outline (bool)
 * @return (void)
 */
static void side_tab(PdfView* o, bool outline) {
    show(o->thumbs, !outline);
    show(o->outline, outline);
    press(o->btn[PDF_B_PAGES], !outline);
    press(o->btn[PDF_B_OUTLINE], outline);
}

/**
 * Does what a button is for.
 * @param v (View*)
 * @param b (PdfButton)
 * @return (void)
 */
static void act(View* v, PdfButton b) {
    PdfView* o = v->pdf;
    switch (b) {
    case PDF_B_SIDE:
        o->side_open = !o->side_open;
        show(o->side, o->side_open);
        press(o->btn[b], o->side_open);
        o->follow = true;
        lay_out_again(v);
        break;
    case PDF_B_OUT:
        zoom_by(v, 1 / 1.2f);
        break;
    case PDF_B_IN:
        zoom_by(v, 1.2f);
        break;
    case PDF_B_FIT:
        o->fit = o->fit == FIT_WIDTH ? FIT_PAGE : FIT_WIDTH;
        el_set(o->btn[b], A_title,
               o->fit == FIT_WIDTH ? S("Fit the whole page") : S("Fit to width"));
        lay_out_again(v);
        break;
    case PDF_B_TURN:
        o->turn = (o->turn + 1) & 3;
        for (size_t i = o->small.n; i-- > 0;)
            pdf_thumb_free(v, o->small.p[i]);
        o->small.n = 0;
        for (size_t i = 0; i < o->slots.n; i++)
            o->slots.p[i]->scale = 0;
        lay_out_again(v);
        break;
    case PDF_B_SAVE:
        save(v);
        break;
    case PDF_B_PAGES:
    case PDF_B_OUTLINE:
        side_tab(o, b == PDF_B_OUTLINE);
        o->follow = true;
        break;
    default:
        break;
    }
    v->force = true;
    view_update(v);
    pdf_view_frame(v);
}

/**
 * Tries the password that was typed.
 * @param v (View*)
 * @return (void)
 */
static void unlock(View* v) {
    PdfView* o = v->pdf;
    if (!o->password)
        return;
    if (pdf_unlock(o->doc, control_value(o->password)))
        build(v);
    else
        ask_password(v, true);
}

/**
 * Handles a click on an element of the viewer; false: it is not one of its own.
 * @param v (View*)
 * @param e (Element*)
 * @return (bool)
 */
bool pdf_view_click(View* v, Element* e) {
    PdfView* o = v->pdf;
    for (Node* n = &e->n; o && n; n = n->parent)
        for (int b = 0; b < PDF_B_COUNT; b++)
            if (o->btn[b] && n == &o->btn[b]->n) {
                if (b == PDF_B_OPEN)
                    unlock(v);
                else
                    act(v, (PdfButton)b);
                page_mark_dirty(v->p);
                return true;
            }
    return false;
}

/**
 * Return was pressed in a field; false: it is not one of the viewer.
 * @param v (View*)
 * @param field (Element*)
 * @return (bool)
 */
bool pdf_view_enter(View* v, Element* field) {
    PdfView* o = v->pdf;
    if (!o)
        return false;
    if (field == o->password)
        unlock(v);
    else if (field == o->number) {
        f64 n;
        if (valid_number(str_trim(control_value(field)), &n))
            pdf_goto(v, (int)CLAMP(n, 1, o->n) - 1, NAN, NAN);
        char t[16];
        snprintf(t, sizeof t, "%d", o->current + 1);
        control_set_value(field, str_c(t));
        page_set_focus(v->p, NULL, false);
    }
    return true;
}

/**
 * Shows the number of the page again when its field is left without Return, and gives a value that
 * was typed to the other places of its field.
 * @param v (View*)
 * @param field (Element*)
 * @return (void)
 */
void pdf_view_left(View* v, Element* field) {
    PdfView* o = v->pdf;
    if (o->status != PDF_OK)
        return;
    if (field != o->number) {
        pdf_poll(v);
        return;
    }
    char t[16];
    snprintf(t, sizeof t, "%d", o->current + 1);
    control_set_value(field, str_c(t));
}

/**
 * Goes to the page that the fragment names: page=N, and y in points from its top.
 * @param v (View*)
 * @return (void)
 */
void pdf_view_fragment(View* v) {
    PdfView* o = v->pdf;
    if (!o || o->status != PDF_OK || !v->url.has_fragment)
        return;
    Str f = v->url.fragment;
    f32 x = NAN, y = NAN;
    int page = -1;
    while (f.n) {
        ptrdiff_t amp = str_find_ch(f, '&');
        Str part      = amp < 0 ? f : str_sub(f, 0, (size_t)amp);
        f             = amp < 0 ? (Str){0} : str_sub(f, (size_t)amp + 1, f.n);
        ptrdiff_t eq  = str_find_ch(part, '=');
        f64 n;
        if (eq < 0 || !valid_number(str_sub(part, (size_t)eq + 1, part.n), &n))
            continue;
        Str key = str_sub(part, 0, (size_t)eq);
        if (str_ieq(key, S("page")))
            page = (int)CLAMP(n, 1, o->n) - 1;
        else if (str_eq(key, S("x")))
            x = (f32)n;
        else if (str_eq(key, S("y")))
            y = (f32)n;
    }
    pdf_goto(v, page, x, y);
}
