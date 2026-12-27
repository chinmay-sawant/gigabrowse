#include "dom_int.h"

#define DEFAULT_SLOT UINT32_MAX

/**
 * Return the by_name key of a slot name; the empty name has a key of its own.
 * @param name (Str)
 * @return (u32)
 */
static u32 name_key(Str name) { return name.n ? atom(name) : DEFAULT_SLOT; }

/**
 * Tell whether n can be assigned to a slot: an element, text or CDATA node.
 * @param n (const Node*)
 * @return (bool)
 */
static bool slottable(const Node* n) {
    return n->type == NODE_ELEMENT || n->type == NODE_TEXT || n->type == NODE_CDATA;
}

/**
 * Return the private part of host's shadow root, or NULL.
 * @param host (const Element*)
 * @return (ShadowX*)
 */
static ShadowX* shadow_of(const Element* host) { return (ShadowX*)host->shadow; }

/**
 * Return the shadow root an HTML slot element is in, or NULL.
 * @param slot (const Element*)
 * @return (ShadowX*)
 */
ShadowX* slot_shadow(const Element* slot) {
    if (!slot->n.in_shadow || !el_is(&slot->n, T_slot))
        return NULL;
    Node* r = node_root((Node*)(uintptr_t)&slot->n);
    return r->is_shadow_root ? (ShadowX*)r : NULL;
}

/**
 * Rebuild the list and name map of s's slots when stale; assignments then count as stale.
 * @param s (ShadowX*)
 * @return (void)
 */
static void find_slots(ShadowX* s) {
    if (!s->slots_dirty)
        return;
    s->slots_dirty  = false;
    s->assign_dirty = true;
    s->slots.n      = 0;
    amap_free(&s->by_name);
    Node* root = &s->s.n;
    for (Node* n = root->first; n; n = node_next(n, root)) {
        if (!el_is(n, T_slot))
            continue;
        vec_push(&s->slots, (Element*)n);
        u64* v = amap_put(&s->by_name, name_key(el_get((Element*)n, A_name)));
        if (!*v)
            *v = (u64)(uintptr_t)n;
    }
}

/**
 * Find the slot a child of the host goes to, manually assigned or by name; NULL if none.
 * @param s (ShadowX*)
 * @param child (Node*)
 * @return (Element*)
 */
static Element* find_slot(ShadowX* s, Node* child) {
    if (!slottable(child))
        return NULL;
    if (s->s.manual_slots) {
        for (size_t i = 0; i < s->slots.n; i++) {
            ElementX* x = (ElementX*)s->slots.p[i];
            for (u32 j = 0; j < x->nmanual; j++)
                if (x->manual[j] == child)
                    return &x->e;
        }
        return NULL;
    }
    Atom name = child->type == NODE_ELEMENT ? ((Element*)child)->slot_name : 0;
    u64* v    = amap_get(&s->by_name, name ? name : DEFAULT_SLOT);
    return v ? (Element*)(uintptr_t)*v : NULL;
}

/**
 * Mark a slot dirty and signal the slot change to observers; no-op for NULL.
 * @param slot (Element*)
 * @return (void)
 */
static void slot_touched(Element* slot) {
    if (!slot)
        return;
    dom_mark(&slot->n, MARK_TREE | MARK_LAYOUT);
    DOM_NOTIFY(slot->n.doc, slot_changed, slot);
}

/**
 * Append child to the slot's chain of assigned nodes.
 * @param slot (Element*)
 * @param child (Node*)
 * @return (void)
 */
static void chain_push(Element* slot, Node* child) {
    ElementX* x = (ElementX*)slot;
    if (x->slot_last)
        node_hdr(x->slot_last)->light.next = child;
    else
        x->slot_first = child;
    x->slot_last = child;
}

/**
 * "Assign slottables for a tree": recompute everything, and signal the slots whose nodes changed.
 * @param s (ShadowX*)
 * @return (void)
 */
static void reassign(ShadowX* s) {
    if (!s->slots_dirty && !s->assign_dirty)
        return;
    find_slots(s);
    s->assign_dirty       = false;
    Element* host         = s->s.host;
    VEC(Element*) changed = {0};
    VEC(Node*) moved      = {0};
    for (size_t i = 0; i < s->slots.n; i++) {
        ElementX* x   = (ElementX*)s->slots.p[i];
        x->slot_first = x->slot_last = NULL;
    }
    for (Node* c = host->n.first; c; c = c->next) {
        NodeHdr* h   = node_hdr(c);
        Element *old = h->light.slot, *slot = find_slot(s, c);
        *h = (NodeHdr){.light = {slot, NULL}};
        if (slot && !s->s.manual_slots)
            chain_push(slot, c);
        if (old == slot)
            continue;
        vec_push(&moved, c);
        if (old && (!changed.n || vec_last(&changed) != old))
            vec_push(&changed, old);
        if (slot && (!changed.n || vec_last(&changed) != slot))
            vec_push(&changed, slot);
    }
    if (s->s.manual_slots)
        for (size_t i = 0; i < s->slots.n; i++) {
            ElementX* x = (ElementX*)s->slots.p[i];
            for (u32 j = 0; j < x->nmanual; j++)
                if (x->manual[j]->parent == &host->n)
                    chain_push(&x->e, x->manual[j]);
        }
    for (size_t i = 0; i < moved.n; i++)
        dom_mark(moved.p[i], MARK_ALL);
    for (size_t i = 0; i < changed.n; i++)
        slot_touched(changed.p[i]);
    vec_free(&moved);
    vec_free(&changed);
}

/**
 * Assign all nodes again after a slot was added, removed or renamed in s.
 * @param s (ShadowX*)
 * @return (void)
 */
void slots_changed(ShadowX* s) {
    s->slots_dirty = true;
    if (s->s.host->n.first)
        reassign(s);
}

/**
 * Assign a node that became a child of host, at once when it is the last one.
 * @param host (Element*)
 * @param child (Node*)
 * @return (void)
 */
void slots_child_inserted(Element* host, Node* child) {
    ShadowX* s = shadow_of(host);
    find_slots(s);
    Element* slot               = find_slot(s, child);
    node_hdr(child)->light.slot = slot;
    if (!slot)
        return;
    if (!s->assign_dirty && !child->next && ((ElementX*)slot)->slot_last != child)
        chain_push(slot, child);
    else
        s->assign_dirty = true;
    slot_touched(slot);
}

/**
 * Mark the assignment stale after a child of host left old_slot (NULL: had none).
 * @param host (Element*)
 * @param old_slot (Element*)
 * @return (void)
 */
void slots_child_removed(Element* host, Element* old_slot) {
    if (!old_slot)
        return;
    shadow_of(host)->assign_dirty = true;
    slot_touched(old_slot);
}

/**
 * Move a child of host to another slot after its slot attribute changed.
 * @param host (Element*)
 * @param child (Node*)
 * @return (void)
 */
void slots_child_renamed(Element* host, Node* child) {
    ShadowX* s = shadow_of(host);
    find_slots(s);
    Element *old = node_hdr(child)->light.slot, *slot = find_slot(s, child);
    if (old == slot)
        return;
    node_hdr(child)->light.slot = slot;
    s->assign_dirty             = true;
    dom_mark(child, MARK_ALL);
    slot_touched(old);
    slot_touched(slot);
}

/**
 * A child of a slot came or went: that is a slot change while the slot shows its fallback content.
 * @param slot (Element*)
 * @return (void)
 */
void slots_fallback_changed(Element* slot) {
    if (slot_shadow(slot) && !slot_first(slot))
        slot_touched(slot);
}

static VEC(Element*) manual_slots;

/**
 * Take n out of the one manual slot list that contains it.
 * @param n (const Node*)
 * @return (void)
 */
static void manual_drop(const Node* n) {
    for (size_t i = 0; i < manual_slots.n; i++) {
        ElementX* s = (ElementX*)manual_slots.p[i];
        for (u32 j = 0; j < s->nmanual; j++)
            if (s->manual[j] == n) {
                memmove(s->manual + j, s->manual + j + 1, (s->nmanual - j - 1) * sizeof *s->manual);
                s->nmanual--;
                return;
            }
    }
}

/**
 * Drop a node that is being freed from all manual assignments, as node and as slot.
 * @param n (Node*)
 * @return (void)
 */
void slots_node_freed(Node* n) {
    if (!manual_slots.n)
        return;
    manual_drop(n);
    if (el_is(n, T_slot))
        for (size_t i = 0; i < manual_slots.n; i++)
            if (&manual_slots.p[i]->n == n) {
                vec_remove(&manual_slots, i);
                break;
            }
}

/**
 * Replace the manually assigned nodes of a slot; a node leaves the slot it was in before.
 * @param slot (Element*)
 * @param nodes (Node* const*)
 * @param n (size_t)
 * @return (void)
 */
void slot_assign(Element* slot, Node* const* nodes, size_t n) {
    ElementX* x = (ElementX*)slot;
    x->nmanual  = 0;
    bool known  = false;
    for (size_t i = 0; i < manual_slots.n; i++)
        known |= manual_slots.p[i] == slot;
    if (!known)
        vec_push(&manual_slots, slot);
    x->manual = xreallocarray(x->manual, n, sizeof *x->manual);
    for (size_t i = 0; i < n; i++) {
        manual_drop(nodes[i]);
        x->manual[x->nmanual++] = nodes[i];
    }
    ShadowX* s = slot_shadow(slot);
    if (s && s->s.manual_slots) {
        s->slots_dirty = true;
        reassign(s);
        slot_touched(slot);
    }
}

/**
 * Return the slot a child of a shadow host is assigned to, or NULL.
 * @param n (Node*)
 * @return (Element*)
 */
Element* slot_assigned(Node* n) {
    if (!n->parent || n->parent->type != NODE_ELEMENT || !((Element*)n->parent)->shadow)
        return NULL;
    ShadowX* s = shadow_of((Element*)n->parent);
    if (s->slots_dirty)
        reassign(s);
    return node_hdr(n)->light.slot;
}

/**
 * Return the first node assigned to a slot, or NULL; fallback content is not returned.
 * @param slot (Element*)
 * @return (Node*)
 */
Node* slot_first(Element* slot) {
    ShadowX* s = slot_shadow(slot);
    if (!s)
        return NULL;
    reassign(s);
    return ((ElementX*)slot)->slot_first;
}

/**
 * Return the node assigned to the same slot after n, or NULL.
 * @param n (Node*)
 * @return (Node*)
 */
Node* slot_next(Node* n) {
    if (!slot_assigned(n))
        return NULL;
    reassign(shadow_of((Element*)n->parent));
    return node_hdr(n)->light.next;
}

/**
 * Return the parent in the flat tree; NULL at the top and for nodes that are not rendered.
 * @param n (Node*)
 * @return (Node*)
 */
Node* flat_parent(Node* n) {
    Node* p = n->parent;
    if (!p)
        return n->is_shadow_root ? &((ShadowRoot*)n)->host->n : NULL;
    if (p->is_shadow_root)
        return &((ShadowRoot*)p)->host->n;
    if (p->type != NODE_ELEMENT)
        return p;
    Element* e = (Element*)p;
    if (e->shadow) {
        Element* slot = slot_assigned(n);
        return slot ? &slot->n : NULL;
    }
    if (e->tag == T_slot && slot_first(e))
        return NULL;
    return p;
}

/**
 * Return the first child in the flat tree: shadow tree, assigned nodes or own children.
 * @param n (Node*)
 * @return (Node*)
 */
Node* flat_first(Node* n) {
    if (n->type != NODE_ELEMENT)
        return n->first;
    Element* e = (Element*)n;
    if (e->shadow)
        return e->shadow->first;
    Node* a = e->tag == T_slot ? slot_first(e) : NULL;
    if (a || n->first)
        return a ? a : n->first;
    const Element* t = n->doc->transition;
    return t && t->n.parent == n ? &n->doc->transition->n : NULL;
}

/**
 * Return the next sibling in the flat tree, following slot assignment.
 * @param n (Node*)
 * @return (Node*)
 */
Node* flat_next(Node* n) {
    Node* p = n->parent;
    if (p && p->type == NODE_ELEMENT && ((Element*)p)->shadow)
        return slot_next(n);
    Element* t = n->next || !p ? NULL : n->doc->transition;
    return t && t->n.parent == p && n != &t->n ? &t->n : n->next;
}
