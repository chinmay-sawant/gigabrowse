#include "aria.h"
#include "css.h"
#include "layout.h"
#define CS(e) ((const ComputedStyle*)(e)->style)
#define MAX_NAME 4000
#define MAX_REFS 32
#define MAX_DEPTH 200
#define MARK 1

typedef struct Naming {
    Buf* out;
    const Element* of;
    int budget, depth;
    bool by_ref;
    bool in_label;
    bool all;
    Element* skip[8];
    int nskip;
} Naming;

typedef enum { AS_ITSELF, AS_REFERENCE, AS_CONTENT } Why;

static void part(Naming* s, Element* e, Why why);

/**
 * Append s with white space collapsed, also with what is there. No character is cut in two.
 * @param s (Str)
 * @param out (Buf*)
 * @param max (size_t) bytes in all
 * @return (void)
 */
void aria_squeeze(Str s, Buf* out, size_t max) {
    for (size_t i = 0; i < s.n && out->n < max; i++) {
        const u8 c = (u8)s.p[i];
        if (c >= 0xC0 && out->n + (c >= 0xF0 ? 4u : c >= 0xE0 ? 3u : 2u) > max)
            break;
        if (!ch_ws(s.p[i]))
            buf_putc(out, s.p[i]);
        else if (out->n && out->p[out->n - 1] != ' ')
            buf_putc(out, ' ');
    }
}

/**
 * Tell whether nothing has been said yet.
 * @param s (const Naming*)
 * @return (bool)
 */
static bool blank(const Naming* s) {
    Str all = buf_str(s->out);
    return !str_trim(str_sub(all, all.n && all.p[0] == MARK, all.n)).n;
}

/**
 * Append a text to a name.
 * @param s (Naming*)
 * @param text (Str)
 * @return (void)
 */
static void say(Naming* s, Str text) { aria_squeeze(text, s->out, MAX_NAME); }

/**
 * Find the elements that an attribute with ids names, in the tree that the element is in.
 * @param e (const Element*)
 * @param name (Atom)
 * @param out (Element**)
 * @param cap (int)
 * @return (int) how many there are
 */
int aria_refs(const Element* e, Atom name, Element** out, int cap) {
    Str ids = e->attrs.n ? el_get(e, name) : (Str){0};
    int n   = 0;
    for (size_t i = 0; i < ids.n && n < cap;) {
        while (i < ids.n && ch_ws(ids.p[i]))
            i++;
        size_t from = i;
        while (i < ids.n && !ch_ws(ids.p[i]))
            i++;
        Atom id    = i > from ? atom_find(str_sub(ids, from, i)) : 0;
        Element* x = id && !e->n.in_shadow ? doc_by_id(e->n.doc, id) : NULL;
        if (id && e->n.in_shadow) {
            Node* root = node_root((Node*)&e->n);
            int left   = 20000;
            for (Node* k = root; k && !x && left--; k = node_next(k, root))
                if (is_el(k) && as_el(k)->id == id)
                    x = as_el(k);
        }
        if (x)
            out[n++] = x;
    }
    return n;
}

/**
 * Tell whether the author has named an element.
 * @param e (Element*)
 * @return (bool)
 */
bool aria_author_name(Element* e) {
    Element* by;
    return e->attrs.n &&
           (str_trim(el_get(e, ATOM("aria-label"))).n || str_trim(el_get(e, A_title)).n ||
            aria_refs(e, ATOM("aria-labelledby"), &by, 1));
}

/**
 * Append the text of the boxes in and below one.
 * @param b (const Box*)
 * @param out (Buf*)
 * @param depth (int)
 * @return (void)
 */
static void box_words(const Box* b, Buf* out, int depth) {
    if (b->kind == BOX_TEXT)
        buf_puts(out, b->text);
    for (const Box* c = b->first; c && depth < 8; c = c->next)
        box_words(c, out, depth + 1);
}

/**
 * Find the box of a pseudo-element among the first or last ones in that of its element.
 * @param e (const Element*)
 * @param which (int) PSEUDO_ of css.h
 * @return (const Box*) or NULL
 */
static const Box* generated_box(const Element* e, int which) {
    const Box* own = box_of((Node*)&e->n);
    bool last      = which == PSEUDO_AFTER;
    int left       = 3;
    for (const Box* c = own ? (last ? own->last : own->first) : NULL; c && left--;
         c            = last ? c->prev : c->next) {
        const Box* at = c;
        while (at->anonymous && at->first && !at->pseudo)
            at = last ? at->last : at->first;
        for (; at; at = last ? NULL : at->next)
            if (at->pseudo == which + 1 && at->node == &e->n)
                return at;
    }
    return NULL;
}

/**
 * Append the text that a pseudo-element shows, or what its author gives instead.
 * @param e (const Element*)
 * @param which (int) PSEUDO_BEFORE, PSEUDO_AFTER or PSEUDO_MARKER
 * @param out (Buf*)
 * @return (void)
 */
void aria_generated(const Element* e, int which, Buf* out) {
    const ComputedStyle* cs = e->pseudo_style[which];
    bool marker             = which == PSEUDO_MARKER;
    if (marker ? !e->style || CS(e)->display != DISP_LIST_ITEM
               : !cs || cs->display == DISP_NONE || cs->visibility != VIS_VISIBLE)
        return;
    if (marker && str_starts(atom_str(CS(e)->list_type), S("disclosure-")))
        return;
    const Box* at = generated_box(e, which);
    Buf b         = {0};
    if (cs && cs->content.alt.p)
        buf_puts(&b, cs->content.alt);
    else if (at)
        box_words(at, &b, 0);
    else if (cs)
        for (int i = 0; i < cs->content.n; i++)
            if (cs->content.items[i].kind == CT_STR || cs->content.items[i].kind == CT_ATTR)
                buf_puts(&b, cs->content.items[i].s);
    bool apart = b.n && (marker || cs->display != DISP_INLINE);
    if (apart)
        buf_putc(out, ' ');
    buf_puts(out, buf_str(&b));
    if (apart)
        buf_putc(out, ' ');
    buf_free(&b);
}

/**
 * Append what a list of elements that were referred to says.
 * @param s (Naming*)
 * @param of (Element*)
 * @param name (Atom) the attribute with their ids
 * @return (void)
 */
static void references(Naming* s, Element* of, Atom name) {
    Element* by[MAX_REFS];
    int n    = aria_refs(of, name, by, MAX_REFS);
    bool was = s->by_ref, all = s->all;
    s->by_ref = true;
    for (int i = 0; i < n; i++) {
        s->all = !aria_seen(by[i]) || aria_hidden(by[i]);
        say(s, S(" "));
        part(s, by[i], AS_REFERENCE);
        say(s, S(" "));
    }
    s->by_ref = was;
    s->all    = all;
}

/**
 * Tell whether an element can have a <label>.
 * @param e (const Element*)
 * @return (bool)
 */
static bool labelable(const Element* e) {
    ControlType t = control_type(e);
    return (t != CTL_NONE && t != CTL_HIDDEN && t != CTL_OPTION) ||
           (e->ns == NS_HTML && (e->tag == T_meter || e->tag == T_output || e->tag == T_progress));
}

/**
 * Tell whether a <label> is that of an element.
 * @param label (Element*)
 * @param e (const Element*)
 * @return (bool)
 */
static bool labels(Element* label, const Element* e) {
    const Attr* to = el_attr(label, A_for);
    if (to)
        return e->id && str_eq(to->value, atom_str(e->id));
    for (Node* n = label->n.first; n; n = node_next(n, &label->n))
        if (is_el(n) && labelable(as_el(n)))
            return as_el(n) == e;
    return false;
}

/**
 * Append what the labels of a control say, in the order of the tree.
 * @param s (Naming*)
 * @param e (Element*)
 * @return (void)
 */
static void label_words(Naming* s, Element* e) {
    static struct {
        const Document* doc;
        u64 version;
        bool any;
    } known;

    bool around = false;
    for (Node* n = e->n.parent; n && !around; n = n->parent)
        around = el_is(n, T_label);
    if (!around && (!e->id || (known.doc == e->n.doc && known.version == e->n.doc->version &&
                               !known.any && !e->n.in_shadow)))
        return;
    Node* root = node_root(&e->n);
    bool any   = false;
    int left   = 50000;
    for (Node* n = root; n && left--; n = node_next(n, root)) {
        if (!el_is(n, T_label))
            continue;
        any = true;
        if (!labels(as_el(n), e))
            continue;
        say(s, S(" "));
        s->in_label = true;
        part(s, as_el(n), AS_CONTENT);
        s->in_label = false;
        say(s, S(" "));
    }
    s->budget -= (50000 - left) / 256;
    if (root->type == NODE_DOCUMENT) {
        known.doc     = e->n.doc;
        known.version = e->n.doc->version;
        known.any     = any || left < 0;
    }
}

/**
 * Append what the first child with some tag that can be seen says: the caption of a table.
 * @param s (Naming*)
 * @param e (Element*)
 * @param tag (Atom)
 * @return (void)
 */
static void child_words(Naming* s, Element* e, Atom tag) {
    for (Element* c = el_first_child(&e->n); c; c = el_next_sibling(c))
        if (c->ns == e->ns && c->tag == tag && (s->all || e->ns == NS_SVG || aria_seen(c))) {
            if (e->ns == NS_SVG) {
                Buf b = {0};
                node_text_content(&c->n, &b);
                say(s, buf_str(&b));
                buf_free(&b);
            } else
                part(s, c, AS_CONTENT);
            return;
        }
}

/**
 * Append the name that a form control has by the rules of HTML.
 * @param s (Naming*)
 * @param e (Element*)
 * @param t (ControlType)
 * @return (void)
 */
static void control_words(Naming* s, Element* e, ControlType t) {
    if (!s->in_label)
        label_words(s, e);
    if (!blank(s) || e->tag != T_input)
        return;
    if (t == CTL_IMAGE)
        say(s, el_get(e, A_alt));
    else if (t == CTL_BUTTON || t == CTL_SUBMIT || t == CTL_RESET) {
        Str v = el_get(e, A_value);
        say(s, v.p ? v : t == CTL_SUBMIT ? S("Submit") : t == CTL_RESET ? S("Reset") : S(""));
    }
}

/**
 * Append the first heading in a dialog or an article that has no other name.
 * @param s (Naming*)
 * @param e (Element*)
 * @return (void)
 */
static void heading_words(Naming* s, Element* e) {
    int left = 200;
    for (Node* n = e->n.first; n && left--; n = node_next(n, &e->n))
        if (is_el(n) && aria_seen(as_el(n)) && aria_role(as_el(n)) == ARIA_heading) {
            part(s, as_el(n), AS_CONTENT);
            return;
        }
}

/**
 * Append the name that an element has by the rules of its language.
 * @param s (Naming*)
 * @param e (Element*)
 * @return (void)
 */
static void host_words(Naming* s, Element* e) {
    if (e->ns == NS_SVG) {
        child_words(s, e, T_title);
        if (e->tag == T_a && blank(s))
            say(s, el_get(e, ATOM("xlink:title")));
        return;
    }
    if (e->ns != NS_HTML)
        return;
    switch (e->tag) {
    case T_img:
    case T_area:
        say(s, el_get(e, A_alt));
        if (!el_has(e, A_alt) && el_is(e->n.parent, T_figure))
            child_words(s, as_el(e->n.parent), T_figcaption);
        return;
    case T_fieldset:
        child_words(s, e, T_legend);
        return;
    case T_table:
        child_words(s, e, T_caption);
        return;
    case T_optgroup:
        child_words(s, e, T_legend);
        if (!blank(s))
            return;
        __attribute__((fallthrough));
    case T_option:
        say(s, el_get(e, A_label));
        return;
    default:
        if (labelable(e))
            control_words(s, e, control_type(e));
    }
}

/**
 * Append the text of the chosen options of a list.
 * @param s (Naming*)
 * @param e (Element*)
 * @return (void)
 */
static void chosen(Naming* s, Element* e) {
    if (control_type(e) == CTL_SELECT) {
        for (Element* o = select_next(e, NULL); o; o = select_next(e, o))
            if (option_selected(o)) {
                Buf b = {0};
                option_label(o, &b);
                say(s, S(" "));
                say(s, buf_str(&b));
                buf_free(&b);
            }
        return;
    }
    for (Node* n = e->n.first; n; n = node_next(n, &e->n))
        if (is_el(n) && aria_is(as_el(n), ATOM("aria-selected"), "true")) {
            say(s, S(" "));
            part(s, as_el(n), AS_CONTENT);
        }
}

/**
 * Append the value of a control that is part of the label of something else.
 * @param s (Naming*)
 * @param e (Element*)
 * @return (bool) false when it is no control with a value
 */
static bool embedded(Naming* s, Element* e) {
    ControlType t = control_type(e);
    size_t before;
    if (t != CTL_NONE && control_is_secret(e, S("")))
        return true;
    switch (aria_role(e)) {
    case ARIA_textbox:
    case ARIA_searchbox:
        if (t == CTL_NONE)
            return false;
        say(s, control_value(e));
        return true;
    case ARIA_combobox:
    case ARIA_listbox:
        if (control_is_text(t)) {
            say(s, control_value(e));
            return true;
        }
        before = s->out->n;
        chosen(s, e);
        if (s->out->n == before && t == CTL_NONE && aria_role(e) == ARIA_combobox)
            for (Node* c = flat_first(&e->n); c; c = flat_next(c))
                if (is_text(c))
                    say(s, buf_str(&as_text(c)->data));
        return true;
    case ARIA_slider:
    case ARIA_spinbutton:
    case ARIA_scrollbar: {
        Str v = el_get(e, ATOM("aria-valuetext"));
        if (!v.n)
            v = el_get(e, ATOM("aria-valuenow"));
        say(s, v.n || t == CTL_NONE ? v : control_value(e));
        return true;
    }
    default:
        return false;
    }
}

/**
 * Tell whether something in an element never counts, such as a script.
 * @param e (const Element*)
 * @return (bool)
 */
static bool silent(const Element* e) {
    return (e->ns == NS_HTML && (e->tag == T_script || e->tag == T_style || e->tag == T_template ||
                                 e->tag == T_noscript || e->tag == T_datalist)) ||
           (e->ns == NS_SVG && (e->tag == T_title || e->tag == T_desc || e->tag == T_defs));
}

/**
 * Append what is in an element: generated text, its children and what it owns.
 * @param s (Naming*)
 * @param e (Element*)
 * @return (void)
 */
static void contents(Naming* s, Element* e) {
    aria_generated(e, PSEUDO_MARKER, s->out);
    aria_generated(e, PSEUDO_BEFORE, s->out);
    for (Node* c = flat_first(&e->n); c && s->out->n < MAX_NAME; c = flat_next(c)) {
        const Element* p = as_el(flat_parent(c));
        if (is_el(c))
            part(s, as_el(c), AS_CONTENT);
        else if (is_text(c) && (s->all || !p || !p->style || CS(p)->visibility == VIS_VISIBLE))
            say(s, buf_str(&as_text(c)->data));
    }
    Element* own[MAX_REFS];
    for (int i = 0, n = aria_refs(e, ATOM("aria-owns"), own, MAX_REFS); i < n; i++)
        if (!node_contains(&own[i]->n, &e->n)) {
            say(s, S(" "));
            part(s, own[i], AS_CONTENT);
        }
    aria_generated(e, PSEUDO_AFTER, s->out);
}

/**
 * Tell whether the content of an element with a role is its name.
 * @param r (AriaRole)
 * @return (bool)
 */
bool aria_names_itself(AriaRole r) {
    switch (r) {
    case ARIA_button:
    case ARIA_cell:
    case ARIA_checkbox:
    case ARIA_columnheader:
    case ARIA_gridcell:
    case ARIA_heading:
    case ARIA_link:
    case ARIA_menuitem:
    case ARIA_menuitemcheckbox:
    case ARIA_menuitemradio:
    case ARIA_option:
    case ARIA_radio:
    case ARIA_row:
    case ARIA_rowheader:
    case ARIA_switch:
    case ARIA_tab:
    case ARIA_tooltip:
    case ARIA_treeitem:
    case ARIA_doc_backlink:
    case ARIA_doc_biblioref:
    case ARIA_doc_glossref:
    case ARIA_doc_noteref:
    case ARIA_html_summary:
        return true;
    default:
        return false;
    }
}

/**
 * Tell whether the content of an element is text of the page, not a stand-in or a value.
 * @param e (const Element*)
 * @return (bool)
 */
static bool can_contain(const Element* e) {
    ControlType t = control_type(e);
    return t == CTL_NONE || t == CTL_OPTION || el_is(&e->n, T_button);
}

/**
 * Append the name of an element from the first source that has one.
 * @param s (Naming*)
 * @param e (Element*)
 * @param why (Why)
 * @return (void)
 */
static void sources(Naming* s, Element* e, Why why) {
    Buf own = {0}, *out = s->out;
    s->out = &own;
    buf_putc(&own, MARK);
    if (!s->by_ref)
        references(s, e, ATOM("aria-labelledby"));
    bool done = !blank(s) || (why == AS_CONTENT && embedded(s, e));
    if (!done) {
        own.n = 1;
        say(s, el_get(e, ATOM("aria-label")));
    }
    if (!done && blank(s)) {
        own.n = 1;
        host_words(s, e);
    }
    if (!done && blank(s) && can_contain(e) &&
        (why != AS_ITSELF || aria_names_itself(aria_role(e)))) {
        own.n = 1;
        contents(s, e);
    }
    if (!done && blank(s))
        say(s, el_get(e, A_title));
    if (!done && why == AS_ITSELF && blank(s)) {
        AriaRole r = aria_role(e);
        if (r == ARIA_dialog || r == ARIA_alertdialog || r == ARIA_article)
            heading_words(s, e);
    }
    s->out = out;
    say(s, str_sub(buf_str(&own), 1, own.n));
    buf_free(&own);
}

/**
 * Append what an element gives to a name.
 * @param s (Naming*)
 * @param e (Element*)
 * @param why (Why)
 * @return (void)
 */
static void part(Naming* s, Element* e, Why why) {
    if (s->budget-- <= 0 || s->depth > MAX_DEPTH || (why == AS_CONTENT && silent(e)))
        return;
    if (why == AS_CONTENT && e == s->of)
        return;
    for (int i = 0; i < s->nskip && why == AS_CONTENT; i++)
        if (e == s->skip[i])
            return;
    s->depth++;
    bool gone = why == AS_CONTENT && !s->all &&
                (!e->style || CS(e)->display == DISP_NONE || aria_hidden(e));
    if (!gone && why == AS_CONTENT && !s->all && CS(e)->visibility != VIS_VISIBLE)
        contents(s, e);
    else if (!gone) {
        bool apart = el_is(&e->n, T_br) || el_is(&e->n, T_img) ||
                     (e->style && CS(e)->display != DISP_INLINE && CS(e)->display != DISP_CONTENTS);
        if (apart)
            say(s, S(" "));
        sources(s, e, why);
        if (apart)
            say(s, S(" "));
    }
    s->depth--;
}

/**
 * Cut the white space off both ends of a buffer.
 * @param b (Buf*)
 * @return (void)
 */
static void trim(Buf* b) {
    while (b->n && b->p[b->n - 1] == ' ')
        b->n--;
}

/**
 * Append the accessible name of an element.
 * @param e (Element*)
 * @param out (Buf*) empty
 * @return (void)
 */
void aria_name(Element* e, Buf* out) {
    Naming s = {.out = out, .of = e, .budget = 20000};
    s.nskip  = aria_refs(e, ATOM("aria-actions"), s.skip, ARRAY_LEN(s.skip));
    sources(&s, e, AS_ITSELF);
    trim(out);
    if (!out->n && control_is_text(control_type(e))) {
        aria_squeeze(el_get(e, A_placeholder), out, MAX_NAME);
        if (!out->n)
            aria_squeeze(el_get(e, ATOM("aria-placeholder")), out, MAX_NAME);
    }
    if (!out->n && control_type(e) == CTL_IMAGE)
        buf_puts(out, S("Submit"));
    if (!out->n && aria_role(e) == ARIA_html_summary)
        buf_puts(out, S("Details"));
    trim(out);
}

/**
 * Append the accessible description of an element: what aria-describedby names, aria-description,
 * or a title that is not its name already.
 * @param e (Element*)
 * @param out (Buf*) empty
 * @return (void)
 */
void aria_description(Element* e, Buf* out) {
    if (!e->attrs.n)
        return;
    Naming s = {.out = out, .of = e, .budget = 20000};
    references(&s, e, ATOM("aria-describedby"));
    if (!out->n)
        say(&s, el_get(e, ATOM("aria-description")));
    if (!out->n && str_trim(el_get(e, A_title)).n) {
        Buf name = {0};
        aria_name(e, &name);
        say(&s, el_get(e, A_title));
        trim(out);
        if (str_eq(buf_str(&name), buf_str(out)))
            out->n = 0;
        buf_free(&name);
    }
    trim(out);
}
