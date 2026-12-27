#include "internal.h"

static Atom a_image;

/**
 * The parser is at work inside a <style>: element_done tells when it is complete. Megabytes of
 * style sheet come in many pieces.
 * @param v (const View*)
 * @param e (const Element*)
 * @return (bool)
 */
static bool style_open(const View* v, const Element* e) {
    return v->hp && v->stage == ST_PARSING && e->ns == NS_HTML && html_parser_current(v->hp) == e;
}

/**
 * Return the trimmed href or xlink:href of an SVG element, or a null string.
 * @param e (const Element*)
 * @return (Str)
 */
static Str href_of(const Element* e) {
    const Attr* a = el_attr(e, A_href);
    if (!a)
        a = el_attr_ns(e, atom(ns_uri(NS_XLINK)), A_href);
    if (!a)
        a = el_attr(e, A_xlink_href);
    return a ? str_trim(a->value) : (Str){0};
}

/**
 * <use href="icons.svg#x">: loaded now, so that it is there for the first paint.
 * @param v (View*)
 * @param e (const Element*)
 * @return (void)
 */
static void use_file(View* v, const Element* e) {
    Str h         = href_of(e);
    ptrdiff_t cut = str_find_ch(h, '#');
    if (!h.n || !cut)
        return;
    Arena a = {0};
    Str u = view_url_of(v, &a, h), here = v->doc->url;
    if (u.p && (cut = str_find_ch(u, '#')) >= 0)
        u.n = (size_t)cut;
    if ((cut = str_find_ch(here, '#')) >= 0)
        here.n = (size_t)cut;
    if (u.p && !str_eq(u, here))
        image_external(v, u);
    arena_free(&a);
}

/**
 * Start what an SVG element in the document needs: a sheet, a file for use, a picture.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
static void svg_came(View* v, Element* e) {
    if (e->tag == T_style)
        sheet_el_changed(v, e);
    else if (e->tag == T_use)
        use_file(v, e);
    else if (e->tag == a_image) {
        Str h   = href_of(e);
        Arena a = {0};
        Str u   = h.n ? view_url_of(v, &a, h) : (Str){0};
        if (u.p)
            image_get(v, u, true);
        arena_free(&a);
    }
}

/**
 * Start what an HTML element needs only in the document: sheets, frames, objects and meta.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
static void html_came(View* v, Element* e) {
    switch (e->tag) {
    case T_style:
    case T_link:
        sheet_el_changed(v, e);
        if (e->tag == T_link && !link_is_sheet(e))
            preload_link(v, e);
        break;
    case T_iframe:
    case T_frame:
        frame_inserted(v, e);
        break;
    case T_object:
    case T_embed:
        object_changed(v, e);
        break;
    case T_meta:
        if (!v->in_parser || v->in_script)
            view_meta(v, e);
        break;
    default:
        break;
    }
}

/**
 * Start what an element does when it is inserted, in the document or outside of it.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
static void came(View* v, Element* e) {
    if (e->n.in_document && e->ns == NS_SVG)
        svg_came(v, e);
    if (e->ns != NS_HTML)
        return;
    if (e->n.in_document && !v->doc->moving)
        html_came(v, e);
    if (e->tag == T_img || e->tag == T_source || e->tag == T_input ||
        (e->tag == T_video && el_has(e, A_poster)))
        img_came(v, e);
    v->base_dirty |= e->tag == T_base;
    v->title_dirty |= e->tag == T_title;
    if (e->n.in_document && el_has(e, A_autofocus) && !v->doc->moving)
        autofocus_wish(v, e);
}

/**
 * Undo what an element did when it leaves the document.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
static void went(View* v, Element* e) {
    if (v->pdf)
        pdf_view_went(v, e);
    if (v->doc->moving) {
        v->order_dirty |= e->tag == T_link || e->tag == T_style;
        v->sheets_dirty |= v->order_dirty;
        return;
    }
    if (e == v->focus)
        focus_lost(v, e);
    if (e->tag == T_style && (e->ns == NS_HTML || e->ns == NS_SVG)) {
        sheet_el_changed(v, e);
        return;
    }
    if (e->ns != NS_HTML)
        return;
    switch (e->tag) {
    case T_link:
        sheet_el_changed(v, e);
        break;
    case T_iframe:
    case T_frame:
        frame_removed(v, e);
        break;
    case T_object:
    case T_embed: {
        ElX* x = elx(v, e, false);
        if (x)
            object_gone(v, x);
        break;
    }
    case T_base:
        v->base_dirty = true;
        break;
    case T_title:
        v->title_dirty = true;
        break;
    case T_meta:
        if (str_ieq(el_get(e, A_name), S("color-scheme")))
            view_color_scheme(v);
        break;
    default:
        break;
    }
}

/**
 * Text under <style> or <title>.
 * @param v (View*)
 * @param parent (Node*)
 * @return (void)
 */
static void text_under(View* v, Node* parent) {
    if (!is_el(parent))
        return;
    Element* e = (Element*)parent;
    if (e->tag == T_style && (e->ns == NS_HTML || e->ns == NS_SVG)) {
        if (!style_open(v, e))
            sheet_el_changed(v, e);
    } else if (e->tag == T_title)
        v->title_dirty = true;
}

/**
 * DOM observer: handle every element of an inserted subtree.
 * @param ud (void*)
 * @param n (Node*)
 * @return (void)
 */
static void on_inserted(void* ud, Node* n) {
    View* v = ud;
    if (n->doc != v->doc || v->dead)
        return;
    if (is_text(n)) {
        text_under(v, n->parent);
        return;
    }
    for (Node* c = n; c; c = node_walk(c, n, false))
        if (is_el(c))
            came(v, (Element*)c);
    if (v->doc->moving)
        focus_moved(v, n, NULL);
}

/**
 * DOM observer: handle every element of a removed subtree.
 * @param ud (void*)
 * @param n (Node*)
 * @param parent (Node*)
 * @param prev (Node*)
 * @param next (Node*)
 * @return (void)
 */
static void on_removed(void* ud, Node* n, Node* parent, Node* prev, Node* next) {
    View* v = ud;
    UNUSED(prev);
    UNUSED(next);
    if (parent->doc != v->doc || v->dead)
        return;
    if (is_text(n)) {
        text_under(v, parent);
        return;
    }
    if (!parent->in_document)
        return;
    for (Node* c = n; c; c = node_walk(c, n, false))
        if (is_el(c))
            went(v, (Element*)c);
    if (v->doc->moving)
        focus_moved(v, n, parent);
}

/**
 * Return the state of a crossorigin attribute: 0 none, 1 anonymous, 2 use-credentials.
 * @param s (Str)
 * @param has (bool)
 * @return (int)
 */
static int cors_state(Str s, bool has) {
    return !has ? 0 : str_ieq(s, S("use-credentials")) ? 2 : 1;
}

/**
 * Return the referrer policy s names, "" when it is none.
 * @param s (Str)
 * @return (Str)
 */
static Str policy_state(Str s) {
    static const char* const known[] = {"no-referrer",
                                        "no-referrer-when-downgrade",
                                        "same-origin",
                                        "origin",
                                        "strict-origin",
                                        "origin-when-cross-origin",
                                        "strict-origin-when-cross-origin",
                                        "unsafe-url"};
    for (size_t i = 0; i < ARRAY_LEN(known); i++)
        if (str_ieq(s, str_c(known[i])))
            return str_c(known[i]);
    return S("");
}

/**
 * Take a changed attribute of a link element that decides if or how its sheet applies.
 * @param v (View*)
 * @param e (Element*)
 * @param n (Atom)
 * @param had (bool) before
 * @return (void)
 */
static void link_attr_changed(View* v, Element* e, Atom n, bool had) {
    if (n == A_disabled && had && !el_has(e, n))
        elx(v, e, true)->link_on = true;
    if (n == A_href || n == A_rel || n == A_media || n == A_type || n == A_disabled || n == A_title)
        sheet_el_changed(v, e);
}

/**
 * Tell whether a changed attribute of an img or source makes the image be chosen again.
 * @param v (View*)
 * @param e (Element*)
 * @param n (Atom)
 * @param old (Str)
 * @param had (bool)
 * @return (bool)
 */
static bool img_attr_counts(View* v, Element* e, Atom n, Str old, bool had) {
    if (n == A_src || n == A_srcset || n == A_sizes || n == A_media || n == A_type)
        return true;
    if (n == A_crossorigin)
        return cors_state(old, had) != cors_state(el_get(e, n), el_has(e, n));
    if (n == A_loading)
        return img_loading_counts(v, e);
    if (n == A_referrerpolicy)
        return !str_eq(policy_state(old), policy_state(el_get(e, n)));
    return (n == A_width || n == A_height) && img_dims_count(v, e);
}

/**
 * Tell whether a changed attribute of a frame loads it: its address, or the end of its laziness.
 * @param v (View*)
 * @param e (Element*)
 * @param n (Atom)
 * @return (bool)
 */
static bool frame_attr_counts(View* v, Element* e, Atom n) {
    if (n == A_srcdoc || (n == A_src && !el_has(e, A_srcdoc)))
        return true;
    if (n != A_loading)
        return false;
    ElX* x = elx(v, e, false);
    return x && x->frame && x->frame_lazy && !str_ieq(el_get(e, A_loading), S("lazy"));
}

/**
 * Tell whether a changed attribute of a meta element touches the color scheme of the page.
 * @param e (Element*)
 * @param n (Atom)
 * @param old (Str)
 * @return (bool)
 */
static bool meta_attr_counts(Element* e, Atom n, Str old) {
    if (!e->n.in_document || (n != A_content && n != A_name))
        return false;
    return str_ieq(el_get(e, A_name), S("color-scheme")) ||
           (n == A_name && str_ieq(old, S("color-scheme")));
}

/**
 * Tell whether an attribute that no style rule reads sizes or numbers the boxes of an element.
 * @param e (const Element*)
 * @param n (Atom)
 * @return (bool)
 */
static bool attr_lays_out(const Element* e, Atom n) {
    switch (e->tag) {
    case T_td:
    case T_th:
        if (n == A_colspan || n == A_rowspan)
            return true;
        break;
    case T_col:
    case T_colgroup:
        if (n == A_span)
            return true;
        break;
    case T_textarea:
        if (n == A_rows || n == A_cols || n == ATOM("wrap"))
            return true;
        break;
    case T_input:
        if (n == A_size)
            return true;
        break;
    case T_ol:
        if (n == A_start || n == A_reversed)
            return true;
        break;
    case T_li:
        if (n == A_value)
            return true;
        break;
    default:
        break;
    }
    return n == A_contenteditable && !e->n.first;
}

/**
 * Reload the poster of a video, or show and hide the controls of what plays.
 * @param v (View*)
 * @param e (Element*) video or audio
 * @param n (Atom) of the attribute
 * @return (void)
 */
static void av_attr_changed(View* v, Element* e, Atom n) {
    if (n == A_controls && e->tag == T_audio)
        node_dirty_layout(&e->n);
    else if (n == A_controls)
        v->force = true;
    else if (n == A_poster && e->tag == T_video)
        img_changed(v, e);
}

/**
 * Reload or restyle what a changed attribute without a namespace means for an HTML element.
 * @param v (View*)
 * @param e (Element*)
 * @param n (Atom)
 * @param old (Str)
 * @param had (bool)
 * @return (void)
 */
static void html_attr_changed(View* v, Element* e, Atom n, Str old, bool had) {
    switch (e->tag) {
    case T_link:
        link_attr_changed(v, e, n, had);
        break;
    case T_style:
        if (n == A_type || n == A_media)
            sheet_el_changed(v, e);
        break;
    case T_img:
    case T_source:
        if (img_attr_counts(v, e, n, old, had))
            img_changed(v, e);
        break;
    case T_input:
        if (n == A_src || n == A_type)
            img_changed(v, e);
        break;
    case T_video:
    case T_audio:
        av_attr_changed(v, e, n);
        break;
    case T_iframe:
    case T_frame:
        if (frame_attr_counts(v, e, n))
            frame_attr(v, e);
        break;
    case T_object:
    case T_embed:
        if (n == A_type || n == (e->tag == T_object ? A_data : A_src))
            object_changed(v, e);
        break;
    case T_base:
        v->base_dirty = true;
        break;
    case T_meta:
        if (meta_attr_counts(e, n, old))
            view_color_scheme(v);
        break;
    default:
        break;
    }
}

/**
 * DOM observer: reload or restyle what depends on a changed attribute.
 * @param ud (void*)
 * @param e (Element*)
 * @param a (const Attr*)
 * @param old (Str)
 * @param had (bool)
 * @return (void)
 */
static void on_attr(void* ud, Element* e, const Attr* a, Str old, bool had) {
    View* v = ud;
    Atom n  = a->local;
    if (e->n.doc != v->doc || v->dead)
        return;
    if (e->ns == NS_SVG && e->tag == T_use && e->n.in_document &&
        (n == A_href || n == A_xlink_href))
        use_file(v, e);
    if (a->ns_uri || e->ns != NS_HTML)
        return;
    html_attr_changed(v, e, n, old, had);
    if (attr_lays_out(e, n)) {
        node_dirty_layout(&e->n);
        page_mark_dirty(v->p);
    }
}

/**
 * DOM observer: note changed text of a style or title element.
 * @param ud (void*)
 * @param t (Text*)
 * @param off (u32)
 * @param removed (u32)
 * @param added (u32)
 * @param old (Str)
 * @return (void)
 */
static void on_text(void* ud, Text* t, u32 off, u32 removed, u32 added, Str old) {
    View* v = ud;
    UNUSED(off);
    UNUSED(removed);
    UNUSED(added);
    UNUSED(old);
    if (t->n.doc == v->doc && !v->dead)
        text_under(v, t->n.parent);
}

#define DROP(list, item)                                                                           \
    do {                                                                                           \
        for (size_t at_ = (list).n; at_-- > 0;)                                                    \
            if ((void*)(list).p[at_] == (void*)(item))                                             \
                vec_remove(&(list), at_);                                                          \
    } while (0)

/**
 * DOM observer: free all the engine knows about a node that dies or leaves the document.
 * @param ud (void*)
 * @param n (Node*)
 * @return (void)
 */
static void on_freed(void* ud, Node* n) {
    View* v = ud;
    if (v->anchor.node == n)
        v->anchor = (DomPoint){0};
    if (v->caret.node == n)
        v->caret = (DomPoint){0};
    anchoring_drop(v, n);
    if (n->is_shadow_root) {
        DROP(v->scoped, n);
        for (size_t i = v->adopted.n; i-- > 0;)
            if (v->adopted.p[i].scope == n) {
                for (size_t k = 0; k < v->adopted.p[i].s.n; k++)
                    sheet_unref(v->adopted.p[i].s.p[k]);
                vec_free(&v->adopted.p[i].s);
                vec_remove(&v->adopted, i);
            }
    }
    if (n->type != NODE_ELEMENT)
        return;
    Element* e = (Element*)n;
    if (v->focus == e)
        v->focus = NULL;
    if (v->target == e)
        v->target = NULL;
    if (v->smooth.el == e)
        v->smooth.on = false;
    scroll_state_drop(v, e);
    if (v->scrolled.n)
        DROP(v->scrolled, e);
    if (v->scroll_ended.n)
        DROP(v->scroll_ended, e);
    if (!v->cx)
        return;
    ElX* x = elx(v, e, false);
    if (!x)
        return;
    if (x->obj_req)
        object_gone(v, x);
    if (x->frame)
        frame_removed(v, e);
    if (x->img)
        img_x_free(v, x);
    if (x->sheet)
        sheet_el_gone(v, x->sheet);
    elx_drop(v, x);
}

/**
 * Start watching the DOM of a document for what the engine has to react to.
 * @param v (View*)
 * @return (void)
 */
void view_observe(View* v) {
    if (!a_image)
        a_image = ATOM("image");
    doc_observe(v->doc, (DomObserver){.ud           = v,
                                      .inserted     = on_inserted,
                                      .removed      = on_removed,
                                      .attr_changed = on_attr,
                                      .text_changed = on_text,
                                      .node_freed   = on_freed,
                                      .moved_out    = on_freed});
}

/**
 * Stop all observers of this view.
 * @param v (View*)
 * @return (void)
 */
void view_unobserve(View* v) { doc_unobserve(v->doc, v); }
