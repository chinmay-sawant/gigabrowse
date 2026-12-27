#include "tree_int.h"

/**
 * Return the select that an option belongs to, or NULL.
 * @param option (const Element*)
 * @return (Element*)
 */
static Element* nearest_select(const Element* option) {
    bool group = false;
    for (Node* a = option->n.parent; is_el(a); a = a->parent) {
        if (el_is(a, T_select))
            return (Element*)a;
        if (el_is(a, T_datalist) || el_is(a, T_hr) || el_is(a, T_option) ||
            el_is(a, T_selectedcontent))
            return NULL;
        if (el_is(a, T_optgroup)) {
            if (group)
                return NULL;
            group = true;
        }
    }
    return NULL;
}

/**
 * Tell whether a node is of a kind that is never cloned into selectedcontent.
 * @param n (const Node*)
 * @return (bool)
 */
static bool excluded(const Node* n) {
    return el_is(n, T_script) || el_is_svg(n, T_script) || el_is(n, T_frame) ||
           el_is(n, T_iframe) || el_is(n, T_embed) || el_is(n, T_object);
}

/**
 * Append clones of the option's children to to, without excluded elements.
 * @param option (Element*)
 * @param to (Node*)
 * @return (void)
 */
static void clone_children(Element* option, Node* to) {
    for (Node* c = option->n.first; c; c = c->next) {
        if (excluded(c))
            continue;
        Node* k = node_clone(c, option->n.doc, true);
        for (Node* n = k; n;) {
            if (!excluded(n)) {
                n = node_next(n, k);
                continue;
            }
            Node* next = node_next_skip(n, k);
            node_remove(n);
            n = next;
        }
        node_append(to, k);
    }
}

/**
 * Next node of the select that can hold options: nothing below an option, datalist, hr or
 * selectedcontent counts.
 * @param n (Node*)
 * @param select (Element*)
 * @return (Element*)
 */
static Element* next_option(Node* n, Element* select) {
    bool skip = false;
    for (;;) {
        n = skip ? node_next_skip(n, &select->n) : node_next(n, &select->n);
        if (!n)
            return NULL;
        if (el_is(n, T_option) && nearest_select((Element*)n) == select)
            return (Element*)n;
        skip = el_is(n, T_option) || el_is(n, T_datalist) || el_is(n, T_hr) ||
               el_is(n, T_selectedcontent);
    }
}

/**
 * Return the first option of a select, or NULL.
 * @param select (Element*)
 * @return (Element*)
 */
static Element* first_option(Element* select) { return next_option(&select->n, select); }

/**
 * Return the option of the select that follows o, or NULL.
 * @param o (Element*)
 * @param select (Element*)
 * @return (Element*)
 */
static Element* after_option(Element* o, Element* select) {
    Node* n = &o->n;
    while (n->last)
        n = n->last;
    return next_option(n, select);
}

/**
 * Tell whether sc is not nested in a way that disables it.
 * @param sc (const Element*)
 * @param select (const Element*)
 * @return (bool)
 */
static bool usable(const Element* sc, const Element* select) {
    Node* a = sc->n.parent;
    for (; a && a != &select->n; a = a->parent)
        if (el_is(a, T_select) || el_is(a, T_option) || el_is(a, T_selectedcontent))
            return false;
    for (a = select->n.parent; a; a = a->parent)
        if (el_is(a, T_select) || el_is(a, T_option) || el_is(a, T_selectedcontent))
            return false;
    return true;
}

/**
 * Refill each selectedcontent of a select from option (may be NULL).
 * @param select (Element*)
 * @param option (Element*)
 * @return (void)
 */
void select_update_selectedcontent(Element* select, Element* option) {
    bool multiple         = el_has(select, A_multiple);
    VEC(Element*) targets = {0};

    for (Node* n = node_next(&select->n, &select->n); n && targets.n < 100;
         n       = node_next(n, &select->n))
        if (el_is(n, T_selectedcontent) && usable((Element*)n, select))
            vec_push(&targets, (Element*)n);
    for (size_t i = 0; i < targets.n; i++) {
        Node *t = &targets.p[i]->n, *f = fragment_new(t->doc);
        if (!multiple) {
            if (option)
                clone_children(option, f);
        } else
            for (Element* o = first_option(select); o; o = after_option(o, select)) {
                Node* k = node_clone(&o->n, t->doc, false);
                clone_children(o, k);
                node_append(f, k);
            }
        while (t->first)
            node_remove(t->first);
        node_insert(t, f, NULL);
    }
    vec_free(&targets);
}

/**
 * Tell whether an option is disabled, by itself or by its optgroup.
 * @param o (const Element*)
 * @return (bool)
 */
static bool disabled(const Element* o) {
    return el_has(o, A_disabled) ||
           (el_is(o->n.parent, T_optgroup) && el_has((Element*)o->n.parent, A_disabled));
}

/**
 * For documents nobody else runs form controls on: selectedness comes from the attributes alone.
 * @param select (Element*)
 * @return (void)
 */
void select_parsed(Element* select) {
    Node* n = &select->n;
    while (n && !el_is(n, T_selectedcontent))
        n = node_next(n, &select->n);
    if (!n)
        return;
    Element *first = NULL, *sel = NULL;
    for (Element* o = first_option(select); o; o = after_option(o, select)) {
        if (el_has(o, A_selected))
            sel = o;
        if (!first && !disabled(o))
            first = o;
    }
    long size = strtol(el_has(select, A_size) ? el_get(select, A_size).p : "1", NULL, 10);
    select_update_selectedcontent(select, sel ? sel : size <= 1 ? first : NULL);
}
