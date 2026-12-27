#include "forms.h"

static const char parser_form_key;
static _Thread_local bool any_parser_form;

/**
 * Remember that the parser tied control to form, for markup where form is no ancestor.
 * @param w (Web*)
 * @param control (Element*)
 * @param form (Element*)
 * @return (void)
 */
void web_set_form_owner(Web* w, Element* control, Element* form) {
    JSValue f                                           = web_wrap_node(w, &form->n);
    nodex(&control->n)->parser_form                     = true;
    *web_same(w, control, WI_Element, &parser_form_key) = f;
    any_parser_form                                     = true;
}

/**
 * The link of a control and a form that the parser made ends when a removal parts them. n: what was
 * removed from parent.
 * @param root (Node*)
 * @return (void)
 */
static void unlink_forms(Node* root) {
    for (Node* c = root; c; c = node_next(c, root)) {
        NodeX* x = is_el(c) ? nodex_get(c) : NULL;
        if (!x || !x->parser_form)
            continue;
        for (size_t i = 0; i < x->same.n; i++)
            if (x->same.p[i].key == &parser_form_key) {
                Node* f = web_unwrap_node(x->same.p[i].v);
                if (!f || node_root(f) != node_root(c)) {
                    x->same.p[i].v = 0;
                    x->parser_form = false;
                }
            }
    }
}

/**
 * End parser-made links of controls and forms that removing n from parent has parted.
 * @param n (Node*)
 * @param parent (Node*)
 * @return (void)
 */
void web_forms_removed(Node* n, Node* parent) {
    if (!any_parser_form)
        return;
    bool form = false;
    for (Node* c = n; c && !form; c = node_next(c, n))
        form = el_is(c, T_form);
    unlink_forms(n);
    if (form)
        unlink_forms(node_root(parent));
}

/**
 * Find the "form owner" of e: the form attribute, the parser's link, then the nearest form.
 * @param e (Element*)
 * @return (Element*)
 */
Element* web_form_owner(Element* e) {
    if (web_is_listed(e)) {
        const Attr* f = el_attr_ns(e, 0, A_form);
        if (f && e->n.in_document) {
            Node* root = node_root(&e->n);
            Atom id    = f->value.n ? atom_find(f->value) : 0;
            if (!id)
                return NULL;
            if (root->type == NODE_DOCUMENT) {
                Element* x = doc_by_id((Document*)root, id);
                return x && el_is(&x->n, T_form) ? x : NULL;
            }
            for (Node* n = root; n; n = node_next(n, root))
                if (is_el(n) && ((Element*)n)->id == id)
                    return el_is(n, T_form) ? (Element*)n : NULL;
            return NULL;
        }
    }
    NodeX* x = nodex_get(&e->n);
    if (x && x->parser_form) {
        for (size_t i = 0; i < x->same.n; i++)
            if (x->same.p[i].key == &parser_form_key) {
                Node* f = web_unwrap_node(x->same.p[i].v);
                if (f && node_root(f) == node_root(&e->n))
                    return (Element*)f;
            }
    }
    for (Node* n = e->n.parent; n; n = n->parent)
        if (el_is(n, T_form))
            return (Element*)n;
    return NULL;
}

/**
 * Return the `form` property of e: its form owner's wrapper or null.
 * @param w (Web*)
 * @param e (Element*)
 * @return (JSValue)
 */
JSValue web_form_owner_js(Web* w, Element* e) {
    bool may = web_is_listed(e) || (e->ns == NS_HTML && (e->tag == T_img || e->tag == T_option ||
                                                         e->tag == T_label || e->tag == T_legend));
    if (!may)
        return JS_NULL;
    Element* f = web_form_owner(e);
    return f ? web_wrap_node(w, &f->n) : JS_NULL;
}

/**
 * Tell whether e is "actually disabled", by itself, its optgroup or an outer fieldset.
 * @param e (const Element*)
 * @return (bool)
 */
bool web_el_disabled(const Element* e) {
    if (e->ns != NS_HTML)
        return false;
    bool control = false;
    switch (e->tag) {
    case T_button:
    case T_input:
    case T_select:
    case T_textarea:
    case T_fieldset:
        control = true;
        break;
    case T_optgroup:
        return el_has(e, A_disabled);
    case T_option: {
        if (el_has(e, A_disabled))
            return true;
        const Node* p = e->n.parent;
        while (p && !el_is(p, T_optgroup) && !el_is(p, T_select))
            p = p->parent;
        return p && el_is(p, T_optgroup) && el_has((const Element*)p, A_disabled);
    }
    default:
        control = web_ce_is_face(e);
    }
    if (!control)
        return false;
    if (el_has(e, A_disabled))
        return true;
    for (const Node *c = &e->n, *p = c->parent; p; c = p, p = p->parent) {
        if (!el_is(p, T_fieldset) || !el_has((const Element*)p, A_disabled))
            continue;
        const Node* legend = p->first;
        while (legend && !el_is(legend, T_legend))
            legend = legend->next;
        if (c != legend)
            return true;
    }
    return false;
}

/**
 * Tell whether e is a "labelable element".
 * @param e (const Element*)
 * @return (bool)
 */
bool web_is_labelable(const Element* e) {
    if (e->ns != NS_HTML)
        return false;
    switch (e->tag) {
    case T_button:
    case T_meter:
    case T_output:
    case T_progress:
    case T_select:
    case T_textarea:
        return true;
    case T_input:
        return !str_ieq(el_get(e, A_type), S("hidden"));
    default:
        return web_ce_is_face(e);
    }
}

/**
 * Find the "labeled control" of a label: by its for attribute, else the first one inside it.
 * @param l (Element*)
 * @return (Element*)
 */
Element* web_label_control(Element* l) {
    const Attr* f = el_attr_ns(l, 0, A_for);
    if (!f) {
        for (Node* n = node_next(&l->n, &l->n); n; n = node_next(n, &l->n))
            if (is_el(n) && web_is_labelable((Element*)n))
                return (Element*)n;
        return NULL;
    }
    Atom id    = f->value.n ? atom_find(f->value) : 0;
    Node* root = node_root(&l->n);
    if (!id)
        return NULL;
    if (root->type == NODE_DOCUMENT) {
        Element* x = doc_by_id((Document*)root, id);
        return x && web_is_labelable(x) ? x : NULL;
    }
    for (Node* n = root; n; n = node_next(n, root))
        if (is_el(n) && ((Element*)n)->id == id)
            return web_is_labelable((Element*)n) ? (Element*)n : NULL;
    return NULL;
}
