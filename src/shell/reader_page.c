#include "reader_page.h"
#include "words.h"
#include "cssc.h"
#include <math.h>
#include <stdio.h>

#define BAR_H 44.f
#define EDGE (BAR_H * 1.5f)

#define LD(light, dark) LIGHT_DARK(RGB(light), COMMA, RGB(dark))
#define GREY LD(0x6e6e73, 0x9a9aa0)
#define LINE LD(0xe2e2e4, 0x38383c)
#define PANEL LD(0xf3f3f4, 0x28282b)
#define SEPIA_BG RGB(0xf7f0e2)
#define SEPIA_GREY RGB(0x7d6a50)
#define SEPIA_LINE RGB(0xe2d5bb)
#define SEPIA_PANEL RGB(0xefe5d0)
static const CRule style[] = {
    R(SEL(IS_(root)), D(color_scheme, KW(light), KW(dark)), D(scroll_padding_top, PX(56)),
      D(background_color, LD(0xfdfdfc, 0x1b1b1d)), D(color, LD(0x232326, 0xd5d5d8))),
    R(SEL(IS_(root), CLASS("light")), D(color_scheme, KW(light))),
    R(SEL(IS_(root), CLASS("dark")), D(color_scheme, KW(dark))),
    R(SEL(IS_(root), CLASS("sepia")), D(color_scheme, KW(light)), D(background_color, SEPIA_BG),
      D(color, RGB(0x3b3023))),
    R(SEL(CLASS("s0")), D(font_size, PX(SIZE_0))),
    R(SEL(CLASS("s1")), D(font_size, PX(SIZE_1))),
    R(SEL(CLASS("s2")), D(font_size, PX(SIZE_2))),
    R(SEL(CLASS("s3")), D(font_size, PX(SIZE_3))),
    R(SEL(CLASS("s4")), D(font_size, PX(SIZE_4))),
    R(SEL(CLASS("s5")), D(font_size, PX(SIZE_5))),
    R(SEL(ANY), D(box_sizing, KW(border_box))),
    R(SEL(TAG(body)), D(margin, PX(0)), D(line_height, NUM(1.62)),
      D(font_family, IDENT("Charter"), COMMA, KW(ui_serif), COMMA, KW(serif)),
      D(overflow_wrap, KW(break_word))),
    R(SEL(CLASS("sans"), DESC, TAG(body)), D(font_family, KW(system_ui), COMMA, KW(sans_serif)),
      D(line_height, NUM(1.58))),
    R(SEL(CLASS("bar")), D(position, KW(sticky)), D(top, PX(0)), D(z_index, NUM(1)),
      D(display, KW(flex)), D(align_items, KW(center)), D(gap, PX(6)), D(height, PX(44)),
      D(padding, PX(0), PX(16), PX(0), PX(24)), D(background_color, LD(0xfdfdfc, 0x1b1b1d)),
      D(box_shadow, PX(0), PX(4), PX(10), PX(2), LD(0xfdfdfc, 0x1b1b1d)), D(color, GREY),
      D(font, PX(12), SLASH, NUM(1), KW(system_ui), COMMA, KW(sans_serif))),
    R(SEL(CLASS("sepia"), DESC, CLASS("bar")), D(background_color, SEPIA_BG), D(color, SEPIA_GREY),
      D(box_shadow, PX(0), PX(4), PX(10), PX(2), SEPIA_BG)),
    M(CM_MAX_W(430), SEL(CLASS("host")), D(visibility, KW(hidden))),
    M(CM_MAX_W(430), SEL(CLASS("bar")), D(gap, PX(0)), D(padding, PX(0), PX(6))),
    M(CM_MAX_W(430), SEL(CLASS("bar"), DESC, CLASS("tool")), D(padding, PX(0), PX(5))),
    M(CM_MAX_W(430), SEL(CLASS("bar"), DESC, CLASS("hue")), D(padding, PX(4))),
    M(CM_MAX_W(430), SEL(CLASS("bar"), DESC, CLASS("gap")), D(margin, PX(0), PX(3))),
    R(SEL(CLASS("bar"), DESC, TAG(a)), D(display, KW(block)), D(color, KW(inherit)),
      D(text_decoration, KW(none)), D(text_align, KW(center)), D(white_space, KW(nowrap)),
      D(overflow_wrap, KW(normal)), D(flex, KW(none))),
    R(SEL(CLASS("host")), D(flex, NUM(1)), D(min_width, PX(0)), D(overflow, KW(hidden)),
      D(text_overflow, KW(ellipsis)), D(white_space, KW(nowrap)), D(line_height, NUM(1.5))),
    R(SEL(CLASS("tool")), D(height, PX(26)), D(line_height, PX(26)), D(min_width, PX(28)),
      D(padding, PX(0), PX(8)), D(border_radius, PX(6))),
    R(SEL(CLASS("tool"), IS_(hover)), D(background_color, PANEL), D(color, LD(0x232326, 0xf1f1f3))),
    R(SEL(CLASS("sepia"), DESC, CLASS("tool"), IS_(hover)), D(background_color, SEPIA_PANEL),
      D(color, RGB(0x3b3023))),
    R(SEL(CLASS("small")), D(font_size, PX(12))),
    R(SEL(CLASS("big")), D(font_size, PX(17))),
    R(SEL(CLASS("gap")), D(width, PX(1)), D(height, PX(16)), D(margin, PX(0), PX(6)),
      D(background_color, LINE)),
    R(SEL(CLASS("sepia"), DESC, CLASS("gap")), D(background_color, SEPIA_LINE)),
    R(SEL(CLASS("as-serif")),
      D(font_family, IDENT("Charter"), COMMA, KW(ui_serif), COMMA, KW(serif)),
      D(font_size, PX(13))),
    R(SEL(CLASS("serif"), DESC, CLASS("as-serif"), OR, CLASS("sans"), DESC, CLASS("as-sans")),
      D(color, LD(0x232326, 0xf1f1f3)), D(font_weight, NUM(600))),
    R(SEL(CLASS("sepia"), CLASS("serif"), DESC, CLASS("as-serif"), OR, CLASS("sepia"),
          CLASS("sans"), DESC, CLASS("as-sans")),
      D(color, RGB(0x3b3023))),
    R(SEL(CLASS("hue")), D(width, PX(26)), D(height, PX(26)), D(padding, PX(4)),
      D(border_radius, PCT(50))),
    R(SEL(CLASS("hue"), DESC, TAG(i)), D(display, KW(block)), D(width, PX(18)), D(height, PX(18)),
      D(border_radius, PCT(50)), D(border, PX(1), KW(solid), RGBA(128, 128, 132, .45))),
    R(SEL(CLASS("hue"), IS_(hover), DESC, TAG(i)), D(border_color, RGB(0x808084))),
    R(SEL(CLASS("to-auto"), DESC, TAG(i)), D(background_color, RGB(0x2a2a2d)),
      D(box_shadow, KW(inset), PX(9), PX(0), PX(0), RGB(0xffffff))),
    R(SEL(CLASS("to-light"), DESC, TAG(i)), D(background_color, RGB(0xffffff))),
    R(SEL(CLASS("to-sepia"), DESC, TAG(i)), D(background_color, RGB(0xf0e2c4))),
    R(SEL(CLASS("to-dark"), DESC, TAG(i)), D(background_color, RGB(0x2a2a2d))),
    R(SEL(CLASS("auto"), DESC, CLASS("to-auto"), OR, CLASS("light"), DESC, CLASS("to-light"), OR,
          CLASS("sepia"), DESC, CLASS("to-sepia"), OR, CLASS("dark"), DESC, CLASS("to-dark")),
      D(box_shadow, KW(inset), PX(0), PX(0), PX(0), DIM(1.5, px), RGB(0x3d7eff))),
    R(SEL(TAG(main)), D(max_width, DIM(33.5, em)), D(margin, PX(0), KW(auto)),
      D(padding, EM(2), PX(24), EM(6))),
    R(SEL(TAG(h1), OR, TAG(h2), OR, TAG(h3), OR, TAG(h4), OR, TAG(h5), OR, TAG(h6)),
      D(line_height, NUM(1.25)), D(font_weight, NUM(650)), D(text_wrap, KW(balance))),
    R(SEL(TAG(h1)), D(font_size, EM(1.9)), D(line_height, NUM(1.16)), D(margin, PX(0)),
      D(letter_spacing, DIM(-.012, em))),
    R(SEL(TAG(h2)), D(font_size, EM(1.32)), D(margin, EM(1.7), PX(0), EM(.5))),
    R(SEL(TAG(h3)), D(font_size, EM(1.13)), D(margin, EM(1.6), PX(0), EM(.45))),
    R(SEL(TAG(h4), OR, TAG(h5), OR, TAG(h6)), D(font_size, EM(1)),
      D(margin, EM(1.5), PX(0), EM(.4))),
    R(SEL(CLASS("by")), D(margin, EM(1), PX(0), PX(0)), D(font_size, EM(.8)), D(color, GREY),
      D(font_family, KW(system_ui), COMMA, KW(sans_serif))),
    R(SEL(CLASS("sepia"), DESC, CLASS("by"), OR, CLASS("sepia"), DESC, TAG(figure), OR,
          CLASS("sepia"), DESC, TAG(caption)),
      D(color, SEPIA_GREY)),
    R(SEL(TAG(header)), D(margin_bottom, EM(1.9))),
    R(SEL(TAG(p), OR, TAG(ul), OR, TAG(ol), OR, TAG(dl)), D(margin, EM(0), PX(0), EM(1.05))),
    R(SEL(TAG(ul), OR, TAG(ol)), D(padding_inline_start, EM(1.5))),
    R(SEL(TAG(li)), D(margin, EM(.35), PX(0))),
    R(SEL(TAG(li), DESC, TAGS(T_p, T_ul, T_ol)), D(margin_bottom, EM(.35))),
    R(SEL(TAG(dt)), D(font_weight, NUM(600))),
    R(SEL(TAG(dd)), D(margin, PX(0), PX(0), EM(.7)), D(margin_inline_start, EM(1.5))),
    R(SEL(TAG(article), DESC, TAG(a), ATTR(href)), D(color, KW(inherit)),
      D(text_decoration, KW(underline)), D(text_decoration_color, LD(0xa9a9b0, 0x6c6c74)),
      D(text_decoration_thickness, PX(1)), D(text_underline_offset, EM(.17))),
    R(SEL(CLASS("sepia"), DESC, TAG(article), DESC, TAG(a), ATTR(href)),
      D(text_decoration_color, RGB(0xb8a27e))),
    R(SEL(TAG(article), DESC, TAG(a), ATTR(href), IS_(hover)), D(color, LD(0x0a5bd8, 0x86b4ff)),
      D(text_decoration_color, KW(currentcolor))),
    R(SEL(CLASS("sepia"), DESC, TAG(article), DESC, TAG(a), ATTR(href), IS_(hover)),
      D(color, RGB(0x8f4a12))),
    R(SEL(TAG(sup), OR, TAG(sub)), D(font_size, EM(.7)), D(line_height, NUM(0))),
    R(SEL(TAG(blockquote)), D(margin, EM(1.3), PX(0)), D(padding_inline_start, EM(1.1)),
      D(border, PX(0), KW(solid), LINE), D(border_inline_start_width, PX(3))),
    R(SEL(CLASS("sepia"), DESC, TAG(blockquote)), D(border_color, SEPIA_LINE)),
    R(SEL(TAG(hr)), D(margin, EM(2.2), KW(auto)), D(width, PCT(30)), D(border, PX(0)),
      D(border_top, PX(1), KW(solid), LINE)),
    R(SEL(CLASS("sepia"), DESC, TAG(hr)), D(border_color, SEPIA_LINE)),
    R(SEL(TAG(img)), D(max_width, PCT(100)), D(height, KW(auto))),
    R(SEL(TAG(figure)), D(margin, EM(2), PX(0)), D(font_size, EM(.8)), D(line_height, NUM(1.45)),
      D(color, GREY), D(text_align, KW(center)),
      D(font_family, KW(system_ui), COMMA, KW(sans_serif))),
    R(SEL(TAG(figure), DESC, TAG(img)), D(display, KW(block)), D(margin, PX(0), KW(auto)),
      D(border_radius, PX(6))),
    R(SEL(TAG(figure), DESC, TAG(img), ADJ, TAG(img)), D(margin_top, PX(10))),
    R(SEL(CLASS("mx")), D(white_space, KW(nowrap)), D(font_style, KW(normal)),
      D(font_family, IDENT("STIX Two Text"), COMMA, IDENT("STIX Two Math"), COMMA, KW(serif)),
      D(font_size, EM(1.04))),
    R(SEL(CLASS("mx"), CLASS("big")), D(display, KW(block)), D(overflow_x, KW(auto)),
      D(overflow_y, KW(hidden)), D(padding, EM(.35), PX(0))),
    R(SEL(CLASS("rel")), D(margin, PX(0), EM(.27))),
    R(SEL(CLASS("bin")), D(margin, PX(0), EM(.2))),
    R(SEL(CLASS("pun"), OR, CLASS("fn")), D(margin_right, EM(.17))),
    R(SEL(CLASS("large")), D(font_size, EM(1.7)), D(line_height, NUM(1)),
      D(vertical_align, KW(middle))),
    R(SEL(CLASS("fence")), D(display, KW(inline_block)), D(line_height, NUM(1)),
      D(vertical_align, KW(middle))),
    R(SEL(CLASS("col"), OR, CLASS("both")), D(display, KW(inline_flex)),
      D(flex_direction, KW(column)), D(align_items, KW(center)), D(vertical_align, KW(middle)),
      D(line_height, NUM(1.3))),
    R(SEL(CLASS("both")), D(align_items, KW(flex_start)), D(font_size, EM(.7)),
      D(margin_left, EM(.1))),
    R(SEL(CLASS("far")), D(line_height, NUM(2))),
    R(SEL(CLASS("lean")), D(margin_right, EM(.09))),
    R(SEL(CLASS("lim")), D(font_size, EM(.7)), D(line_height, NUM(1.15))),
    R(SEL(CLASS("frac")), D(margin, PX(0), EM(.12))),
    R(SEL(CLASS("frac"), CHILD, TAG(span)), D(padding, PX(0), EM(.2))),
    R(SEL(CLASS("less")), D(font_size, EM(.78))),
    R(SEL(CLASS("bar-over")), D(border_top, PX(1), KW(solid), KW(currentcolor))),
    R(SEL(CLASS("frac"), CHILD, CLASS("bar-over")), D(align_self, KW(stretch)),
      D(text_align, KW(center))),
    R(SEL(CLASS("grid")), D(display, KW(inline_table)), D(vertical_align, KW(middle)),
      D(line_height, NUM(1.45))),
    R(SEL(CLASS("gr")), D(display, KW(table_row))),
    R(SEL(CLASS("gc")), D(display, KW(table_cell)), D(padding, PX(0), EM(.4)),
      D(text_align, KW(start))),
    R(SEL(CLASS("formula")), D(max_width, PCT(100)), D(height, KW(auto))),
    R(SEL(CLASS("math")), D(vertical_align, KW(middle))),
    M(CM_DARK, SEL(CLASS("auto"), DESC, CLASS("math")), D(filter, FN(invert, NUM(.84)))),
    R(SEL(CLASS("dark"), DESC, CLASS("math")), D(filter, FN(invert, NUM(.84)))),
    R(SEL(TAG(figcaption)), D(margin, EM(.8), PX(0), PX(0))),
    R(SEL(TAG(caption)), D(color, GREY), D(margin, PX(0), PX(0), EM(.6)), D(text_align, KW(start))),
    R(SEL(TAG(code), OR, TAG(pre), OR, TAG(kbd), OR, TAG(samp)),
      D(font_family, KW(ui_monospace), COMMA, KW(monospace)), D(font_size, EM(.86))),
    R(SEL(TAG(code), OR, TAG(kbd)), D(background_color, PANEL), D(border_radius, PX(4)),
      D(padding, EM(.12), EM(.3))),
    R(SEL(TAG(pre)), D(margin, EM(1.5), PX(0)), D(padding, EM(1), EM(1.15)),
      D(background_color, PANEL), D(border_radius, PX(8)), D(overflow_x, KW(auto)),
      D(line_height, NUM(1.5)), D(font_size, EM(.8)), D(tab_size, NUM(4)),
      D(overflow_wrap, KW(normal))),
    R(SEL(TAG(pre), DESC, TAG(code)), D(background, KW(none)), D(padding, PX(0)),
      D(font_size, KW(inherit))),
    R(SEL(CLASS("sepia"), DESC, TAG(code), OR, CLASS("sepia"), DESC, TAG(kbd), OR, CLASS("sepia"),
          DESC, TAG(pre)),
      D(background_color, SEPIA_PANEL)),
    R(SEL(CLASS("sepia"), DESC, TAG(pre), DESC, TAG(code)), D(background, KW(none))),
    R(SEL(CLASS("table")), D(margin, EM(1.6), PX(0)), D(overflow_x, KW(auto))),
    R(SEL(TAG(table)), D(border_collapse, KW(collapse)), D(font_size, EM(.82)),
      D(line_height, NUM(1.45)), D(min_width, PCT(100)), D(overflow_wrap, KW(normal)),
      D(font_family, KW(system_ui), COMMA, KW(sans_serif))),
    R(SEL(TAG(td), OR, TAG(th)), D(padding, EM(.5), EM(.9), EM(.5), PX(0)),
      D(border_bottom, PX(1), KW(solid), LINE), D(text_align, KW(start)),
      D(vertical_align, KW(top))),
    R(SEL(CLASS("sepia"), DESC, TAG(td), OR, CLASS("sepia"), DESC, TAG(th)),
      D(border_color, SEPIA_LINE)),
};

/**
 * Append a new element with a class and a text, both of which may be missing.
 * @param parent (Element*)
 * @param tag (Atom)
 * @param cls (const char*)
 * @param s (Str)
 * @return (Element*)
 */
static Element* add(Element* parent, Atom tag, const char* cls, Str s) {
    Element* e = el_new(parent->n.doc, NS_HTML, tag);
    if (cls)
        el_set(e, A_class, str_c(cls));
    if (s.n)
        node_append(&e->n, text_new(parent->n.doc, s));
    node_append(&parent->n, &e->n);
    return e;
}

/**
 * Append a control of the bar: a link with an action that reader_step carries out.
 * @param bar (Element*)
 * @param cls (const char*)
 * @param s (Str)
 * @param act (const char*)
 * @param name (const char*) for the tooltip and assistive technology
 * @return (Element*)
 */
static Element* tool(Element* bar, const char* cls, Str s, const char* act, const char* name) {
    Element* a = add(bar, T_a, cls, s);
    Buf u      = {0};
    buf_printf(&u, "about:reader?t=%s", act);
    el_set(a, A_href, buf_str(&u));
    el_set(a, A_title, tr_text(str_c(name)));
    el_set(a, ATOM("aria-label"), tr_text(str_c(name)));
    buf_free(&u);
    return a;
}

/**
 * Set theme, size and typeface on the root element of a reader page.
 * @param r (const ReaderPage*)
 * @param d (Document*)
 * @return (void)
 */
static void apply_look(const ReaderPage* r, Document* d) {
    Element* root = doc_element(d);
    if (root)
        el_set(root, A_class, str_c(r->look));
}

/**
 * Append the bar with the site and the controls.
 * @param body (Element*)
 * @param site (Str)
 * @return (void)
 */
static void build_bar(Element* body, Str site) {
    static const struct {
        const char *cls, *act, *name;
    } hues[] = {{"hue to-auto", "theme0", "Match appearance"},
                {"hue to-light", "theme1", "Light"},
                {"hue to-sepia", "theme2", "Sepia"},
                {"hue to-dark", "theme3", "Dark"}};

    Element* bar = add(body, T_div, "bar", S(""));
    add(bar, T_span, "host", site);
    tool(bar, "tool small", S("A"), "size-", "Smaller text");
    tool(bar, "tool big", S("A"), "size+", "Larger text");
    add(bar, T_span, "gap", S(""));
    tool(bar, "tool as-serif", S("Serif"), "font0", "Serif typeface");
    tool(bar, "tool as-sans", S("Sans"), "font1", "Sans serif typeface");
    add(bar, T_span, "gap", S(""));
    for (size_t i = 0; i < ARRAY_LEN(hues); i++)
        add(tool(bar, hues[i].cls, S(""), hues[i].act, hues[i].name), T_i, NULL, S(""));
}

/**
 * Fill the reader page with an article.
 * @param r (ReaderPage*)
 * @param s (const ArtScan*) of the document of the page of the tab
 * @param pg (Page*)
 * @param d (Document*)
 * @return (void)
 */
static void fill(ReaderPage* r, const ArtScan* s, Page* pg, Document* d) {
    Document* from = page_document(r->under);
    ArtInfo info   = {0};
    art_info(s, from, &info);
    node_append(&d->n, doctype_new(d, S("html"), S(""), S("")));
    Element *root = el_new(d, NS_HTML, T_html), *old = doc_element(from);
    node_append(&d->n, &root->n);
    if (old && el_has(old, A_lang))
        el_set(root, A_lang, el_get(old, A_lang));
    if (old && el_has(old, A_dir))
        el_set(root, A_dir, el_get(old, A_dir));
    apply_look(r, d);
    add(add(root, T_head, NULL, S("")), T_title, NULL, buf_str(&info.title));
    Sheet* look = sheet_from_table(style, ARRAY_LEN(style), ORIGIN_AUTHOR);
    page_set_adopted_sheets(pg, &d->n, &look, 1);
    sheet_unref(look);
    Element* body = add(root, T_body, NULL, S(""));
    build_bar(body, buf_str(&info.site));
    Element* art  = add(add(body, T_main, NULL, S("")), T_article, NULL, S(""));
    Element* head = add(art, T_header, NULL, S(""));
    if (info.title.n)
        add(head, T_h1, NULL, buf_str(&info.title));
    if (info.byline.n || info.date.n) {
        Element* by = add(head, T_p, "by", buf_str(&info.byline));
        if (info.byline.n && info.date.n)
            node_append(&by->n, text_new(d, S(" \xC2\xB7 ")));
        node_append(&by->n, text_new(d, buf_str(&info.date)));
    }
    art_copy(s, &info, art, &r->pairs);
    art_info_free(&info);
}

/**
 * Fill the reader page from the page below. It looks for the article here and not before, as
 * scripts of that page may run between two calls.
 * @param r (ReaderPage*)
 * @param pg (Page*)
 * @param d (Document*)
 * @return (bool) false: there is nothing to read, or it is there already
 */
bool reader_page_build(ReaderPage* r, Page* pg, Document* d) {
    if (r->made)
        return false;
    ArtScan s = {0};
    r->made   = true;
    r->doc    = page_document(r->under);
    r->part   = str_eq(page_ready_state(r->under), S("loading"));
    art_scan(&s, r->doc);
    bool worth = art_worth(&s);
    if (worth)
        fill(r, &s, pg, d);
    art_scan_free(&s);
    return worth;
}

/**
 * Tell whether a document has a place with a name.
 * @param d (Document*)
 * @param name (Str) as in a URL
 * @return (bool)
 */
static bool has_place(Document* d, Str name) {
    Buf id = {0};
    url_percent_decode(name, &id);
    bool has = !id.n || doc_by_id(d, atom(buf_str(&id)));
    buf_free(&id);
    return has;
}

/**
 * Say where a link of the reader page leads. A part of the page below that is not in the article is
 * shown there.
 * @param r (const ReaderPage*)
 * @param url (Str)
 * @param go (Buf*) gets the address
 * @return (bool) false for a place in the reader page itself
 */
bool reader_page_follow(const ReaderPage* r, Str url, Buf* go) {
    const Str self = S("about:reader#");
    if (!str_starts(url, self)) {
        buf_puts(go, url);
        return true;
    }
    const Str part = str_sub(url, self.n, url.n),
              base = r->under ? page_url(r->under)->href : S("");
    if (!base.n || has_place(page_document(r->page), part))
        return false;
    const ptrdiff_t h = str_find_ch(base, '#');
    buf_puts(go, h < 0 ? base : str_sub(base, 0, (size_t)h));
    buf_putc(go, '#');
    buf_puts(go, part);
    return true;
}

/**
 * node_client_rects callback: enlarge a rect by another.
 * @param ud (void*) Rect
 * @param r (Rect)
 * @return (void)
 */
static void join(void* ud, Rect r) {
    Rect* a = ud;
    if (rect_empty(r))
        return;
    if (rect_empty(*a)) {
        *a = r;
        return;
    }
    f32 x = MIN(a->x, r.x), y = MIN(a->y, r.y);
    *a = (Rect){x, y, MAX(a->x + a->w, r.x + r.w) - x, MAX(a->y + a->h, r.y + r.h) - y};
}

/**
 * Find the block that a page shows first below its upper edge, or the one that fills the view.
 * @param r (const ReaderPage*)
 * @param from (Page*)
 * @param back (bool) from is the reader
 * @param top (f32) the upper edge
 * @param at (Rect*) gets the place of the block
 * @return (int) index of its pair, or -1
 */
static int first_seen(const ReaderPage* r, Page* from, bool back, f32 top, Rect* at) {
    f32 w, h;
    int in = -1;
    page_viewport(from, &w, &h, NULL);
    for (size_t i = 0; i < r->pairs.n; i++) {
        Node* n = back ? &r->pairs.p[i].to->n : r->pairs.p[i].from;
        Rect s  = {0};
        if (n->in_document && n->doc == page_document(from))
            node_client_rects(page_layout(from), n, join, &s);
        if (rect_empty(s) || s.y + s.h < top)
            continue;
        if (s.y >= top && s.y < top + h * .6f) {
            *at = s;
            return (int)i;
        }
        if (s.y < top && in < 0) {
            *at = s;
            in  = (int)i;
        }
    }
    return in;
}

/**
 * Return where to scroll to for a block to be at the same place of the view as before, or for the
 * same part of it to be at the upper edge when it began above that.
 * @param s (Rect) the block before
 * @param d (Rect) the block now
 * @param y (f32) where the view was scrolled to
 * @return (f32)
 */
static f32 same_place(Rect s, Rect d, f32 y) {
    return MAX(0, d.y + (s.y >= y + EDGE ? y - s.y : (y - s.y) / s.h * d.h));
}

/**
 * Scroll one of the two pages to what the other one shows at its top.
 * @param r (ReaderPage*)
 * @param from (Page*)
 * @param to (Page*)
 * @param back (bool) from the reader to the page
 * @return (void)
 */
static void match_scroll(ReaderPage* r, Page* from, Page* to, bool back) {
    f32 x, y, tx, ty;
    page_scroll_pos(from, &x, &y);
    page_scroll_pos(to, &tx, &ty);
    if (y < BAR_H) {
        page_scroll_to(to, tx, 0, false);
        return;
    }
    Rect s = {0}, d = {0};
    int i = first_seen(r, from, back, y + EDGE, &s);
    if (i < 0 || (i == 0 && !back && s.y >= y + EDGE))
        return;
    const ArtPair* p = &r->pairs.p[i];
    node_client_rects(page_layout(to), back ? p->from : &p->to->n, join, &d);
    if (!rect_empty(d))
        page_scroll_to(to, tx, same_place(s, d, y), false);
}

/**
 * Show the reader page in another look, with the same text at its top.
 * @param r (ReaderPage*)
 * @param look (Str) see reader_page.h
 * @return (void)
 */
void reader_page_look(ReaderPage* r, Str look) {
    f32 x, y;
    Rect s = {0}, d = {0};
    page_scroll_pos(r->page, &x, &y);
    int i = y < BAR_H ? -1 : first_seen(r, r->page, true, y + EDGE, &s);
    snprintf(r->look, sizeof r->look, STR_FMT, STR_ARG(look));
    apply_look(r, page_document(r->page));
    page_update_rendering(r->page);
    if (i < 0)
        return;
    node_client_rects(page_layout(r->page), &r->pairs.p[i].to->n, join, &d);
    if (rect_empty(d))
        return;
    bool still = fabsf(y - r->y0) <= 2;
    page_scroll_to(r->page, x, same_place(s, d, y), false);
    if (still)
        page_scroll_pos(r->page, &x, &r->y0);
}

/**
 * Build the reader page, and show in it what the page below has at its top.
 * @param r (ReaderPage*) with both pages, whose build_page calls reader_page_build
 * @return (bool) false: there is no article
 */
bool reader_page_open(ReaderPage* r) {
    page_set_source(r->page, r->under);
    page_navigate(r->page, S("about:reader"));
    for (int i = 0; i < 20 && !r->made; i++)
        page_step(r->page, 2);
    if (!r->pairs.n)
        return false;
    page_mouse_leave(r->under);
    page_focus(r->under, false);
    page_update_rendering(r->page);
    match_scroll(r, r->under, r->page, false);
    page_scroll_pos(r->page, &(f32){0}, &r->y0);
    return true;
}

/**
 * Scroll the page below to what the reader page shows, when that was scrolled.
 * @param r (ReaderPage*)
 * @return (void)
 */
void reader_page_back(ReaderPage* r) {
    f32 x, y;
    page_scroll_pos(r->page, &x, &y);
    if (!r->under || page_document(r->under) != r->doc || fabsf(y - r->y0) <= 2)
        return;
    page_update_rendering(r->under);
    match_scroll(r, r->page, r->under, true);
}
