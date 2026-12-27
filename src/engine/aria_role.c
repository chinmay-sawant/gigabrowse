#include "aria.h"
#include "css.h"
#include <string.h>
#define CS(e) ((const ComputedStyle*)(e)->style)

static const char* const names[] = {
#define X(r) #r,
    ARIA_ROLES(X)
#undef X
};

/**
 * Return the name of a role as an attribute has it: "doc-toc".
 * @param r (AriaRole)
 * @return (const char*)
 */
const char* aria_role_name(AriaRole r) {
    static char spelt[ARIA__N][24];
    if (!spelt[r][0])
        for (size_t i = 0; names[r][i] && i + 1 < sizeof spelt[r]; i++)
            spelt[r][i] = (char)(names[r][i] == '_' ? '-' : names[r][i]);
    return spelt[r];
}

/**
 * Tell whether an attribute has a value, in any case.
 * @param e (const Element*)
 * @param name (Atom)
 * @param value (const char*)
 * @return (bool)
 */
bool aria_is(const Element* e, Atom name, const char* value) {
    return e->attrs.n && str_ieq(str_trim(el_get(e, name)), str_c(value));
}

/**
 * Tell whether aria-hidden or inert keeps an element and what is in it from assistive technology.
 * @param e (const Element*)
 * @return (bool)
 */
bool aria_hidden(const Element* e) {
    return e->attrs.n && (aria_is(e, ATOM("aria-hidden"), "true") || el_has(e, A_inert));
}

/**
 * Tell whether an element is rendered and visible.
 * @param e (const Element*)
 * @return (bool)
 */
bool aria_seen(const Element* e) {
    return e->style && CS(e)->display != DISP_NONE && CS(e)->visibility == VIS_VISIBLE;
}

/**
 * Tell whether a role is one of the landmarks.
 * @param r (AriaRole)
 * @return (bool)
 */
bool aria_is_landmark(AriaRole r) {
    static const bool is[ARIA__N + 1] = {[ARIA_banner]              = true,
                                         [ARIA_complementary]       = true,
                                         [ARIA_contentinfo]         = true,
                                         [ARIA_form]                = true,
                                         [ARIA_main]                = true,
                                         [ARIA_navigation]          = true,
                                         [ARIA_region]              = true,
                                         [ARIA_search]              = true,
                                         [ARIA_doc_acknowledgments] = true,
                                         [ARIA_doc_afterword]       = true,
                                         [ARIA_doc_appendix]        = true,
                                         [ARIA_doc_bibliography]    = true,
                                         [ARIA_doc_chapter]         = true,
                                         [ARIA_doc_conclusion]      = true,
                                         [ARIA_doc_credits]         = true,
                                         [ARIA_doc_endnotes]        = true,
                                         [ARIA_doc_epilogue]        = true,
                                         [ARIA_doc_errata]          = true,
                                         [ARIA_doc_foreword]        = true,
                                         [ARIA_doc_glossary]        = true,
                                         [ARIA_doc_index]           = true,
                                         [ARIA_doc_introduction]    = true,
                                         [ARIA_doc_pagelist]        = true,
                                         [ARIA_doc_part]            = true,
                                         [ARIA_doc_preface]         = true,
                                         [ARIA_doc_prologue]        = true,
                                         [ARIA_doc_toc]             = true};
    return is[r];
}

/**
 * Look up a role by its name in lower case.
 * @param name (Str)
 * @return (AriaRole) ARIA__N when there is no such role
 */
static AriaRole role_named(Str name) {
    static const struct {
        const char* name;
        AriaRole role;
    } same[] = {{"presentation", ARIA_none},
                {"img", ARIA_image},
                {"directory", ARIA_list},
                {"doc-example", ARIA_doc_example}};

    for (size_t i = 0; i < ARRAY_LEN(same); i++)
        if (str_ieq(name, str_c(same[i].name)))
            return same[i].role;
    for (int r = 0; r < ARIA_html_audio; r++)
        if (str_ieq(name, str_c(aria_role_name((AriaRole)r))))
            return (AriaRole)r;
    return ARIA__N;
}

/**
 * Tell whether an element has an attribute that means something whatever its role, so that the
 * role cannot be none.
 * @param e (const Element*)
 * @return (bool)
 */
static bool has_global(const Element* e) {
    static const char* const global[] = {"atomic",         "braillelabel", "brailleroledescription",
                                         "busy",           "controls",     "current",
                                         "describedby",    "description",  "details",
                                         "dropeffect",     "flowto",       "grabbed",
                                         "keyshortcuts",   "label",        "labelledby",
                                         "live",           "owns",         "relevant",
                                         "roledescription"};
    for (size_t i = 0; i < e->attrs.n; i++) {
        Str name = atom_str(e->attrs.p[i].name);
        if (!str_starts(name, S("aria-")) || !str_trim(e->attrs.p[i].value).n)
            continue;
        for (size_t k = 0; k < ARRAY_LEN(global); k++)
            if (str_eq(str_sub(name, 5, name.n), str_c(global[k])))
                return true;
    }
    return false;
}

/**
 * Find the role that the role attribute gives.
 * @param e (Element*)
 * @return (AriaRole) ARIA__N when it gives none
 */
static AriaRole said_role(Element* e) {
    Str s = e->attrs.n ? el_get(e, A_role) : (Str){0};
    for (size_t i = 0; i < s.n;) {
        while (i < s.n && ch_ws(s.p[i]))
            i++;
        size_t from = i;
        while (i < s.n && !ch_ws(s.p[i]))
            i++;
        AriaRole r = i > from ? role_named(str_sub(s, from, i)) : ARIA__N;
        if (r == ARIA__N || ((r == ARIA_region || r == ARIA_form) && !aria_author_name(e)))
            continue;
        if (r == ARIA_none && (aria_focusable(e) || has_global(e)))
            return ARIA__N;
        return r;
    }
    return ARIA__N;
}

/**
 * Return the nearest element around another that is one of two tags of HTML.
 * @param e (const Element*)
 * @param a (Atom)
 * @param b (Atom)
 * @return (Element*) or NULL
 */
static Element* around(const Element* e, Atom a, Atom b) {
    for (Node* n = e->n.parent; n; n = n->parent)
        if (el_is(n, a) || el_is(n, b))
            return as_el(n);
    return NULL;
}

/**
 * Tell whether an element is in a part of the page with a meaning of its own, so that a header in
 * it is not that of the page.
 * @param e (const Element*)
 * @param with_main (bool) whether <main> counts
 * @return (bool)
 */
static bool in_section(const Element* e, bool with_main) {
    for (Node* n = e->n.parent; n; n = n->parent) {
        if (!is_el(n))
            continue;
        if (el_is(n, T_article) || el_is(n, T_aside) || el_is(n, T_nav) ||
            (with_main && el_is(n, T_main)))
            return true;
        if (el_is(n, T_section) && (with_main || aria_author_name(as_el(n))))
            return true;
    }
    return false;
}

/**
 * Return the role of a part of a table: none has a meaning once the table has lost its own.
 * @param e (Element*)
 * @return (AriaRole)
 */
static AriaRole table_part(Element* e) {
    Element* table = around(e, T_table, T_table);
    AriaRole of    = table ? said_role(table) : ARIA_none;
    if (of != ARIA__N && of != ARIA_table && of != ARIA_grid && of != ARIA_treegrid)
        return ARIA_generic;
    if (e->tag == T_tr)
        return ARIA_row;
    if (e->tag != T_td && e->tag != T_th)
        return e->tag == T_caption ? ARIA_caption : ARIA_rowgroup;
    AriaRole cell = of == ARIA_grid || of == ARIA_treegrid ? ARIA_gridcell : ARIA_cell;
    if (e->tag == T_td)
        return cell;
    if (aria_is(e, ATOM("scope"), "row") || aria_is(e, ATOM("scope"), "rowgroup"))
        return ARIA_rowheader;
    if (aria_is(e, ATOM("scope"), "col") || aria_is(e, ATOM("scope"), "colgroup"))
        return ARIA_columnheader;
    if (!around(e, T_tbody, T_tbody))
        return ARIA_columnheader;
    for (Node* n = e->n.parent ? e->n.parent->first : NULL; n; n = n->next)
        if (el_is(n, T_td))
            return ARIA_rowheader;
    return ARIA_columnheader;
}

/**
 * Return the role of a form control.
 * @param e (Element*)
 * @return (AriaRole)
 */
static AriaRole control_role(Element* e) {
    static const u8 of[] = {
        [CTL_SEARCH] = ARIA_searchbox, [CTL_NUMBER] = ARIA_spinbutton, [CTL_RANGE] = ARIA_slider,
        [CTL_RADIO] = ARIA_radio,      [CTL_FILE] = ARIA_button,       [CTL_SUBMIT] = ARIA_button,
        [CTL_IMAGE] = ARIA_button,     [CTL_RESET] = ARIA_button,      [CTL_BUTTON] = ARIA_button,
        [CTL_COLOR] = ARIA_button,     [CTL_OPTION] = ARIA_option};

    ControlType t = control_type(e);
    if (t == CTL_CHECKBOX)
        return el_has(e, ATOM("switch")) ? ARIA_switch : ARIA_checkbox;
    if (t == CTL_SELECT)
        return select_is_list(e) ? ARIA_listbox : ARIA_combobox;
    if (t == CTL_HIDDEN)
        return ARIA_generic;
    if (t < ARRAY_LEN(of) && of[t])
        return (AriaRole)of[t];
    return t != CTL_TEXTAREA && el_has(e, ATOM("list")) ? ARIA_combobox : ARIA_textbox;
}

/**
 * Tell whether a list, or what stands for one, is around an item.
 * @param e (const Element*)
 * @return (bool)
 */
static bool in_list(const Element* e) {
    for (Node* n = flat_parent((Node*)&e->n); is_el(n); n = flat_parent(n)) {
        Element* up = as_el(n);
        AriaRole r  = said_role(up);
        if (r != ARIA__N)
            return r == ARIA_list;
        if (el_is(n, T_ul) || el_is(n, T_ol) || el_is(n, T_menu) || el_is(n, T_dir))
            return true;
        if (!el_is(n, T_div) && !el_is(n, T_span) && !el_is(n, T_slot))
            return false;
    }
    return false;
}

/**
 * Return the role of a picture: a description that is there and empty makes it decoration.
 * @param e (Element*)
 * @return (AriaRole)
 */
static AriaRole image_role(Element* e) {
    Attr* alt = el_attr(e, A_alt);
    if (!alt || alt->value.n)
        return ARIA_image;
    Element* by;
    bool named =
        str_trim(el_get(e, ATOM("aria-label"))).n || aria_refs(e, ATOM("aria-labelledby"), &by, 1);
    return named ? ARIA_image : ARIA_none;
}

/**
 * Return the role of an SVG element.
 * @param e (Element*)
 * @return (AriaRole)
 */
static AriaRole svg_role(Element* e) {
    if (e->tag == T_a)
        return el_has(e, A_href) || el_has(e, A_xlink_href) ? ARIA_link : ARIA_group;
    if (e->tag == T_svg)
        return ARIA_graphics_document;
    Element* title = el_first_child(&e->n);
    while (title && !el_is_svg(&title->n, T_title))
        title = el_next_sibling(title);
    Buf b = {0};
    if (title)
        node_text_content(&title->n, &b);
    bool named = str_trim(buf_str(&b)).n || aria_author_name(e);
    buf_free(&b);
    if (e->tag == ATOM("image"))
        return title && !named ? ARIA_generic : ARIA_image;
    if (!named)
        return ARIA_generic;
    return e->tag == T_g || e->tag == T_symbol || e->tag == T_use ? ARIA_group
                                                                  : ARIA_graphics_symbol;
}

static const struct {
    Atom tag;
    AriaRole role;
} plain[] = {{T_address, ARIA_group},
             {T_article, ARIA_article},
             {T_audio, ARIA_html_audio},
             {T_blockquote, ARIA_blockquote},
             {T_canvas, ARIA_html_canvas},
             {T_cite, ARIA_html_cite},
             {T_code, ARIA_code},
             {T_datalist, ARIA_listbox},
             {T_dd, ARIA_definition},
             {T_del, ARIA_deletion},
             {T_details, ARIA_group},
             {T_dfn, ARIA_term},
             {T_dialog, ARIA_dialog},
             {T_dir, ARIA_list},
             {T_dt, ARIA_term},
             {T_em, ARIA_emphasis},
             {T_fieldset, ARIA_group},
             {T_figure, ARIA_figure},
             {T_h1, ARIA_heading},
             {T_h2, ARIA_heading},
             {T_h3, ARIA_heading},
             {T_h4, ARIA_heading},
             {T_h5, ARIA_heading},
             {T_h6, ARIA_heading},
             {T_hgroup, ARIA_group},
             {T_hr, ARIA_separator},
             {T_iframe, ARIA_html_iframe},
             {T_ins, ARIA_insertion},
             {T_main, ARIA_main},
             {T_mark, ARIA_mark},
             {T_menu, ARIA_list},
             {T_meter, ARIA_meter},
             {T_nav, ARIA_navigation},
             {T_ol, ARIA_list},
             {T_optgroup, ARIA_group},
             {T_output, ARIA_status},
             {T_p, ARIA_paragraph},
             {T_progress, ARIA_progressbar},
             {T_s, ARIA_deletion},
             {T_search, ARIA_search},
             {T_strong, ARIA_strong},
             {T_sub, ARIA_subscript},
             {T_sup, ARIA_superscript},
             {T_table, ARIA_table},
             {T_time, ARIA_time},
             {T_ul, ARIA_list},
             {T_video, ARIA_html_video}};

/**
 * Return the role of an element of HTML that is a part of another one, as a cell is of a table.
 * @param e (Element*)
 * @return (AriaRole) ARIA__N when it is none
 */
static AriaRole part_role(Element* e) {
    switch (e->tag) {
    case T_li:
        return in_list(e) ? ARIA_listitem : ARIA_generic;
    case T_summary:
        return aria_summary(e) ? ARIA_html_summary : ARIA_generic;
    case T_caption:
    case T_thead:
    case T_tbody:
    case T_tfoot:
    case T_tr:
    case T_td:
    case T_th:
        return table_part(e);
    default:
        return ARIA__N;
    }
}

/**
 * Return the role of an element of HTML that depends on where it is or what it has.
 * @param e (Element*)
 * @return (AriaRole) ARIA__N when its tag alone decides
 */
static AriaRole placed_role(Element* e) {
    switch (e->tag) {
    case T_a:
    case T_area:
        return el_has(e, A_href) ? ARIA_link : ARIA_generic;
    case T_aside:
        return in_section(e, false) && !aria_author_name(e) ? ARIA_generic : ARIA_complementary;
    case T_footer:
        return in_section(e, true) ? ARIA_sectionfooter : ARIA_contentinfo;
    case T_header:
        return in_section(e, true) ? ARIA_sectionheader : ARIA_banner;
    case T_form:
    case T_section:
        return !aria_author_name(e) ? ARIA_generic : e->tag == T_form ? ARIA_form : ARIA_region;
    case T_img:
        return image_role(e);
    default:
        return control_type(e) == CTL_NONE ? part_role(e) : control_role(e);
    }
}

/**
 * Return the role an element has by its tag and its place.
 * @param e (Element*)
 * @return (AriaRole)
 */
AriaRole aria_native_role(Element* e) {
    if (e->ns == NS_SVG)
        return svg_role(e);
    if (e->ns == NS_MATHML)
        return e->tag == T_math ? ARIA_math : ARIA_generic;
    AriaRole r = e->ns == NS_HTML ? placed_role(e) : ARIA_generic;
    for (size_t i = 0; r == ARIA__N && i < ARRAY_LEN(plain); i++)
        if (plain[i].tag == e->tag)
            r = plain[i].role;
    return r == ARIA__N ? ARIA_generic : r;
}

/**
 * Return the role of an element.
 * @param e (Element*)
 * @return (AriaRole)
 */
AriaRole aria_role(Element* e) {
    AriaRole r = said_role(e);
    if (r == ARIA__N)
        r = aria_native_role(e);
    bool plain_one = r == ARIA_generic || r == ARIA_none;
    if (plain_one && e->ns == NS_HTML && e->attrs.n &&
        (el_has(e, A_autofocus) || el_has(e, A_popover) || el_has(e, A_draggable)) &&
        !aria_is(e, A_draggable, "false"))
        return ARIA_group;
    return r;
}
