#include "dom_int.h"

/**
 * Find an attribute by qualified name; NULL when absent, valid until the attributes change.
 * @param e (const Element*)
 * @param name (Atom)
 * @return (Attr*)
 */
Attr* el_attr(const Element* e, Atom name) {
    for (size_t i = 0; i < e->attrs.n; i++)
        if (e->attrs.p[i].name == name)
            return &e->attrs.p[i];
    return NULL;
}

/**
 * Find an attribute by namespace and local name; the empty namespace atom means none.
 * @param e (const Element*)
 * @param uri (Atom)
 * @param local (Atom)
 * @return (Attr*)
 */
Attr* el_attr_ns(const Element* e, Atom uri, Atom local) {
    if (uri && !atom_str(uri).n)
        uri = 0;
    for (size_t i = 0; i < e->attrs.n; i++)
        if (e->attrs.p[i].local == local && e->attrs.p[i].ns_uri == uri)
            return &e->attrs.p[i];
    return NULL;
}

/**
 * Return an attribute's value, owned by the element; {NULL,0} when absent.
 * @param e (const Element*)
 * @param name (Atom)
 * @return (Str)
 */
Str el_get(const Element* e, Atom name) {
    const Attr* a = el_attr(e, name);
    return a ? a->value : (Str){0};
}

/**
 * Replace the cached class atoms of e by the whitespace-separated words of v.
 * @param e (Element*)
 * @param v (Str)
 * @return (void)
 */
static void set_classes(Element* e, Str v) {
    int n = 0;
    for (size_t i = 0; i < v.n; i++)
        n += !ch_ws((u8)v.p[i]) && (i == 0 || ch_ws((u8)v.p[i - 1]));
    e->nclasses = n;
    if (!n) {
        free(e->classes);
        e->classes = NULL;
        return;
    }
    e->classes = xreallocarray(e->classes, (size_t)n, sizeof(Atom));
    size_t i   = 0;
    for (int k = 0; k < n; k++) {
        while (ch_ws((u8)v.p[i]))
            i++;
        size_t s = i;
        while (i < v.n && !ch_ws((u8)v.p[i]))
            i++;
        e->classes[k] = atom(str_n(v.p + s, i - s));
    }
}

/**
 * Tell whether the class attribute contains cls, compared case-sensitively.
 * @param e (const Element*)
 * @param cls (Atom)
 * @return (bool)
 */
bool el_has_class(const Element* e, Atom cls) {
    for (int i = 0; i < e->nclasses; i++)
        if (e->classes[i] == cls)
            return true;
    return false;
}

/**
 * v.p is NULL when the attribute went away.
 * @param e (Element*)
 * @param local (Atom)
 * @param v (Str)
 * @return (void)
 */
static void update_caches(Element* e, Atom local, Str v) {
    switch (local) {
    case A_id: {
        Atom id = v.n ? atom(v) : 0;
        if (id == e->id)
            break;
        bool listed = e->n.in_document && !e->n.in_shadow;
        if (listed && e->id)
            dom_id_remove(e->n.doc, e->id, e);
        e->id = id;
        if (listed && id)
            dom_id_add(e->n.doc, id, e);
        break;
    }
    case A_class:
        set_classes(e, v);
        break;
    case A_slot:
        e->slot_name = v.n ? atom(v) : 0;
        if (e->n.parent && e->n.parent->type == NODE_ELEMENT && ((Element*)e->n.parent)->shadow)
            slots_child_renamed((Element*)e->n.parent, &e->n);
        break;
    case A_name: {
        ShadowX* s = slot_shadow(e);
        if (s)
            slots_changed(s);
        break;
    }
    }
}

/**
 * Update caches, dirty the style and notify observers after attribute a got its new value.
 * @param e (Element*)
 * @param a (const Attr*)
 * @param old (Str)
 * @param had (bool)
 * @return (void)
 */
static void changed(Element* e, const Attr* a, Str old, bool had) {
    if (!a->ns_uri)
        update_caches(e, a->local, a->value);
    dom_mark(&e->n, MARK_STYLE);
    e->n.doc->version++;
    DOM_NOTIFY(e->n.doc, attr_changed, e, a, old, had);
}

/**
 * Return a malloc'd, NUL-terminated copy of v.
 * @param v (Str)
 * @return (Str)
 */
static Str own(Str v) { return (Str){str_dupz(v), v.n}; }

/**
 * Add an attribute to a new element, with no duplicate check, dirty marks or notification.
 * @param e (Element*)
 * @param name (Atom)
 * @param local (Atom)
 * @param prefix (Atom)
 * @param uri (Atom)
 * @param value (Str)
 * @return (void)
 */
void el_attr_append(Element* e, Atom name, Atom local, Atom prefix, Atom uri, Str value) {
    vec_push(&e->attrs, (Attr){.name   = name,
                               .local  = local,
                               .prefix = prefix,
                               .ns_uri = uri,
                               .ns     = ns_from_atom(uri),
                               .value  = own(value)});
    if (!uri)
        update_caches(e, local, value);
}

/**
 * Replace the value of the i-th attribute and report the change.
 * @param e (Element*)
 * @param i (size_t)
 * @param value (Str)
 * @return (void)
 */
static void set_at(Element* e, size_t i, Str value) {
    Str old             = e->attrs.p[i].value;
    e->attrs.p[i].value = own(value);
    changed(e, &e->attrs.p[i], old, true);
    free((char*)old.p);
}

/**
 * Append an attribute that e does not have yet and report the change.
 * @param e (Element*)
 * @param name (Atom)
 * @param local (Atom)
 * @param prefix (Atom)
 * @param uri (Atom)
 * @param value (Str)
 * @return (void)
 */
static void add_new(Element* e, Atom name, Atom local, Atom prefix, Atom uri, Str value) {
    vec_push(&e->attrs, (Attr){.name   = name,
                               .local  = local,
                               .prefix = prefix,
                               .ns_uri = uri,
                               .ns     = ns_from_atom(uri),
                               .value  = own(value)});
    changed(e, &vec_last(&e->attrs), (Str){0}, false);
}

/**
 * Set an attribute without a namespace, by qualified name; the value is copied.
 * @param e (Element*)
 * @param name (Atom)
 * @param value (Str)
 * @return (void)
 */
void el_set(Element* e, Atom name, Str value) {
    Attr* a = el_attr(e, name);
    if (a)
        set_at(e, (size_t)(a - e->attrs.p), value);
    else
        add_new(e, name, name, 0, 0, value);
}

/**
 * Set an attribute by namespace; the prefix is split off qname only when uri is given.
 * @param e (Element*)
 * @param uri (Atom)
 * @param qname (Atom)
 * @param value (Str)
 * @return (void)
 */
void el_set_ns(Element* e, Atom uri, Atom qname, Str value) {
    if (uri && !atom_str(uri).n)
        uri = 0;
    Str q           = atom_str(qname);
    ptrdiff_t colon = uri ? str_find_ch(q, ':') : -1;
    Atom local      = colon < 0 ? qname : atom(str_sub(q, (size_t)colon + 1, q.n)),
         prefix     = colon > 0 ? atom(str_sub(q, 0, (size_t)colon)) : 0;
    Attr* a         = el_attr_ns(e, uri, local);
    if (a)
        set_at(e, (size_t)(a - e->attrs.p), value);
    else
        add_new(e, qname, local, prefix, uri, value);
}

/**
 * Remove an attribute found in e and report the change; does nothing for NULL.
 * @param e (Element*)
 * @param found (Attr*)
 * @return (void)
 */
static void remove_at(Element* e, Attr* found) {
    if (!found)
        return;
    Attr a  = *found;
    Str old = a.value;
    a.value = (Str){0};
    vec_remove(&e->attrs, (size_t)(found - e->attrs.p));
    changed(e, &a, old, true);
    free((char*)old.p);
}

/**
 * Remove the attribute with this qualified name, if there is one.
 * @param e (Element*)
 * @param name (Atom)
 * @return (void)
 */
void el_remove_attr(Element* e, Atom name) { remove_at(e, el_attr(e, name)); }

/**
 * Remove the attribute with this namespace and local name, if there is one.
 * @param e (Element*)
 * @param uri (Atom)
 * @param local (Atom)
 * @return (void)
 */
void el_remove_attr_ns(Element* e, Atom uri, Atom local) {
    remove_at(e, el_attr_ns(e, uri, local));
}

/**
 * Turn EL_* bits on or off; notifies observers and orders top layer entries when they change.
 * @param e (Element*)
 * @param bits (u32)
 * @param on (bool)
 * @return (void)
 */
void el_set_state(Element* e, u32 bits, bool on) {
    u32 old = e->state, now = on ? old | bits : old & ~bits;
    if (now == old)
        return;
    if (now & EL_TOP_LAYER)
        now &= ~(u32)EL_LEAVING;
    e->state = now;
    static _Thread_local u32 top;
    if (now & ~old & EL_TOP_LAYER)
        e->top_order = ++top;
    dom_mark(&e->n, MARK_STYLE);
    DOM_NOTIFY(e->n.doc, state_changed, e, old);
}
