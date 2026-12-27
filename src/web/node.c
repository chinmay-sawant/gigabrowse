#include "forms.h"

/**
 * Return the nodeName of a node type, or a name for error messages where nodes differ.
 * @param n (const Node*)
 * @return (const char*)
 */
static const char* type_name(const Node* n) {
    static const char* const names[] = {"",
                                        "ELEMENT",
                                        "ATTRIBUTE",
                                        "#text",
                                        "#cdata-section",
                                        "",
                                        "",
                                        "PROCESSING-INSTRUCTION",
                                        "#comment",
                                        "#document",
                                        "DOCTYPE",
                                        "#document-fragment"};
    return names[n->type];
}

/**
 * Throw the DOMException `name` with a message that says why node does not fit in parent.
 * @param w (WCall*)
 * @param name (const char*)
 * @param parent (Node*)
 * @param node (Node*)
 * @param replacing (bool)
 * @return (JSValue)
 */
static JSValue insert_error(WCall* w, const char* name, Node* parent, Node* node, bool replacing) {
    if (!strcmp(name, "NotFoundError"))
        return web_fail(w, name,
                        replacing ? "The node to be replaced is not a child of this node."
                                  : "The node before which the new node is to be inserted is not a "
                                    "child of this node.");
    if (parent->type != NODE_ELEMENT && parent->type != NODE_FRAGMENT &&
        parent->type != NODE_DOCUMENT)
        return web_fail(w, name, "This node type does not support this method.");
    if (parent->type == NODE_DOCUMENT &&
        (node->type == NODE_ELEMENT || node->type == NODE_FRAGMENT))
        return web_fail(w, name, "Only one element on document allowed.");
    if (parent->type == NODE_DOCUMENT && node->type == NODE_DOCTYPE)
        return web_fail(w, name, "Only one doctype on document allowed.");
    if (node->type == NODE_DOCUMENT || node->type == NODE_DOCTYPE || node->type == NODE_ATTR ||
        parent->type == NODE_DOCUMENT)
        return web_fail(w, name,
                        "Nodes of type '%s' may not be inserted inside nodes of type '%s'.",
                        type_name(node), type_name(parent));
    return web_fail(w, name, "The new child element contains the parent.");
}

/**
 * "Ensure pre-insertion validity", or that of replacing a child; false when it threw.
 * @param w (WCall*)
 * @param parent (Node*)
 * @param node (Node*)
 * @param before (Node*)
 * @param replacing (Node*)
 * @return (bool)
 */
static bool can_insert(WCall* w, Node* parent, Node* node, Node* before, Node* replacing) {
    const char* err = node->type == NODE_ATTR ? "HierarchyRequestError"
                                              : node_can_insert(parent, node, before, replacing);
    if (err)
        insert_error(w, err, parent, node, replacing != NULL);
    return !err;
}

/**
 * Nodes belong to the realm they were made in for good. Wrappers are made on demand, so before
 * nodes change realms they all get theirs.
 * @param w (Web*)
 * @param root (Node*)
 * @return (void)
 */
static void keep_realm(Web* w, Node* root) {
    for (Node* n = root; n; n = node_walk(n, root, true)) {
        web_wrap_node(w, n);
        if (is_el(n))
            for (size_t i = 0; i < ((Element*)n)->attrs.n; i++)
                web_wrap_attr(w, (Element*)n, &((Element*)n)->attrs.p[i]);
    }
}

/**
 * "Adopt" a node into document d: take it out of its parent and move its subtree over.
 * @param w (Web*)
 * @param n (Node*)
 * @param d (Document*)
 * @return (void)
 */
void web_adopt(Web* w, Node* n, Document* d) {
    Document* from = n->doc;
    if (n->type == NODE_ATTR) {
        n->doc = d;
        return;
    }
    if (n->parent)
        node_remove(n);
    if (from == d)
        return;
    if (web_of_node(n) != web_of_node(&d->n))
        keep_realm(w, n);
    node_adopt(n, d);
    bool attrs = w->rt->attrs != NULL;
    if (attrs)
        for (Node* c = n; c; c = node_walk(c, n, false))
            if (is_el(c) && nodex_get(c) && nodex_get(c)->has_attr_nodes) {
                Element* e = (Element*)c;
                for (size_t i = 0; i < e->attrs.n; i++)
                    if (e->attrs.p[i].wrapper)
                        ((AttrNode*)e->attrs.p[i].wrapper)->n.doc = d;
            }
    web_ce_adopted(w, n, from, d);
}

/**
 * DOM "insert": node is already known to fit. Fragments are emptied.
 * @param w (Web*)
 * @param parent (Node*)
 * @param node (Node*)
 * @param before (Node*)
 * @param record (bool)
 * @return (void)
 */
static void insert(Web* w, Node* parent, Node* node, Node* before, bool record) {
    WebRT* rt        = w->rt;
    VEC(Node*) nodes = {0};
    bool mo          = web_mo_wanted(rt);
    if (node->type == NODE_FRAGMENT) {
        for (Node* c = node->first; c; c = c->next)
            vec_push(&nodes, c);
        if (!nodes.n)
            return;
        rt->mo_suppress++;
        for (size_t i = 0; i < nodes.n; i++)
            node_remove(nodes.p[i]);
        rt->mo_suppress--;
        if (mo)
            web_mo_child_list(w, node, NULL, 0, nodes.p, (u32)nodes.n, NULL, NULL);
    } else {
        if (node->parent)
            node_remove(node);
        vec_push(&nodes, node);
    }
    Node* prev = before ? before->prev : parent->last;
    rt->mo_suppress++;
    for (size_t i = 0; i < nodes.n; i++) {
        if (nodes.p[i]->doc != parent->doc)
            web_adopt(w, nodes.p[i], parent->doc);
        node_insert(parent, nodes.p[i], before);
    }
    rt->mo_suppress--;
    if (record && mo)
        web_mo_child_list(w, parent, nodes.p, (u32)nodes.n, NULL, 0, prev, before);
    vec_free(&nodes);
}

/**
 * "Pre-insert" child into parent before a child or, for NULL, at the end; false when it threw.
 * @param w (WCall*)
 * @param parent (Node*)
 * @param child (Node*)
 * @param before (Node*)
 * @return (bool)
 */
bool web_insert(WCall* w, Node* parent, Node* child, Node* before) {
    if (!can_insert(w, parent, child, before, NULL))
        return false;
    if (before == child)
        before = child->next;
    insert(w->w, parent, child, before, true);
    web_flush_scripts(w->w);
    return true;
}

/**
 * "Insert" a node that is known to fit, with mutation records, and run scripts it holds.
 * @param w (Web*)
 * @param parent (Node*)
 * @param child (Node*)
 * @param before (Node*)
 * @return (void)
 */
void web_insert_node(Web* w, Node* parent, Node* child, Node* before) {
    insert(w, parent, child, before, true);
    web_flush_scripts(w);
}

/**
 * "Replace" child by node in parent; false when it threw.
 * @param w (WCall*)
 * @param parent (Node*)
 * @param node (Node*)
 * @param child (Node*)
 * @return (bool)
 */
bool web_replace(WCall* w, Node* parent, Node* node, Node* child) {
    if (!can_insert(w, parent, node, NULL, child))
        return false;
    Web* web   = w->w;
    WebRT* rt  = web->rt;
    Node *next = child->next == node ? node->next : child->next, *prev = child->prev;
    if (node->type != NODE_FRAGMENT && node->parent) {
        if (prev == node)
            prev = node->prev;
        node_remove(node);
    }
    VEC(Node*) added = {0};
    if (node->type == NODE_FRAGMENT)
        for (Node* c = node->first; c; c = c->next)
            vec_push(&added, c);
    else
        vec_push(&added, node);
    rt->mo_suppress++;
    bool had = child->parent == parent;
    if (had)
        node_remove(child);
    rt->mo_suppress--;
    if (added.n)
        insert(web, parent, node, next, false);
    if (web_mo_wanted(rt))
        web_mo_child_list(web, parent, added.p, (u32)added.n, &child, had, prev, next);
    vec_free(&added);
    web_flush_scripts(web);
    return true;
}

/**
 * "Replace all" children of parent with node, which may be a fragment, or NULL for none.
 * @param w (Web*)
 * @param parent (Node*)
 * @param node (Node*)
 * @return (void)
 */
void web_replace_all(Web* w, Node* parent, Node* node) {
    VEC(Node*) removed = {0}, added = {0};
    for (Node* c = parent->first; c; c = c->next)
        vec_push(&removed, c);
    if (node && node->type == NODE_FRAGMENT)
        for (Node* c = node->first; c; c = c->next)
            vec_push(&added, c);
    else if (node)
        vec_push(&added, node);
    w->rt->mo_suppress++;
    for (size_t i = 0; i < removed.n; i++)
        if (removed.p[i]->parent == parent)
            node_remove(removed.p[i]);
    w->rt->mo_suppress--;
    if (node)
        insert(w, parent, node, NULL, false);
    if ((added.n || removed.n) && web_mo_wanted(w->rt))
        web_mo_child_list(w, parent, added.p, (u32)added.n, removed.p, (u32)removed.n, NULL, NULL);
    vec_free(&removed);
    vec_free(&added);
    web_flush_scripts(w);
}

/**
 * "Convert nodes into a node" from argument `first` on; NULL when it threw.
 * @param w (WCall*)
 * @param first (int)
 * @param ctx (Node*)
 * @return (Node*)
 */
Node* web_nodes_arg(WCall* w, int first, Node* ctx) {
    Document* d = ctx->doc;
    int n       = w->argc - first;
    Node *one = NULL, *frag = n == 1 ? NULL : fragment_new(d);
    for (int i = 0; i < n; i++) {
        const WVal* a = &w->a[first + i];
        one           = a->kind == WT_IFACE ? a->p : text_new(d, a->s);
        if (frag && !web_insert(w, frag, one, NULL))
            return NULL;
    }
    return frag ? frag : one;
}

#define A0 ((Node*)w->a[0].p)
WEB_CLASS(Node, .trace = NULL);

/**
 * Return the value of an Attr node, borrowed from its element or from itself.
 * @param x (const AttrNode*)
 * @return (Str)
 */
Str web_attr_value(const AttrNode* x) {
    if (!x->owner)
        return x->value;
    const Attr* a = el_attr_ns(x->owner, x->ns_uri, x->local);
    return a ? a->value : S("");
}

WEB_GET(Node, nodeType) { return js_int(NODE->type); }

/**
 * Return the "HTML-uppercased qualified name" of an element.
 * @param w (Web*)
 * @param e (const Element*)
 * @return (JSValue)
 */
JSValue web_tag_name(Web* w, const Element* e) {
    if (e->ns == NS_HTML && e->n.doc->is_html) {
        static Atom upper[1024];
        if (!e->prefix && e->tag < ARRAY_LEN(upper)) {
            if (!upper[e->tag]) {
                Buf b = {0};
                buf_puts(&b, atom_str(e->tag));
                for (size_t i = 0; i < b.n; i++)
                    if (b.p[i] >= 'a' && b.p[i] <= 'z')
                        b.p[i] -= 32;
                upper[e->tag] = atom(buf_str(&b));
                buf_free(&b);
            }
            return web_atom(w, upper[e->tag]);
        }
    } else if (!e->prefix)
        return web_atom(w, e->tag);
    Buf b = {0};
    if (e->prefix) {
        buf_puts(&b, atom_str(e->prefix));
        buf_putc(&b, ':');
    }
    buf_puts(&b, atom_str(e->tag));
    if (e->ns == NS_HTML && e->n.doc->is_html)
        for (size_t i = 0; i < b.n; i++)
            if (b.p[i] >= 'a' && b.p[i] <= 'z')
                b.p[i] -= 32;
    JSValue v = web_str(w, buf_str(&b));
    buf_free(&b);
    return v;
}

WEB_GET(Node, nodeName) {
    Node* n = NODE;
    switch (n->type) {
    case NODE_ELEMENT:
        return web_tag_name(w->w, ELEM);
    case NODE_ATTR:
        return web_atom(w->w, ((AttrNode*)n)->name);
    case NODE_PI:
        return web_str(w->w, ((ProcInst*)n)->target);
    case NODE_DOCTYPE:
        return web_str(w->w, ((Doctype*)n)->name);
    default:
        return web_str(w->w, str_c(type_name(n)));
    }
}

WEB_GET(Node, baseURI) {
    Buf b = {0};
    web_doc_base_url(NODE->doc, &b);
    JSValue v = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return v;
}

WEB_GET(Node, isConnected) { return js_bool(NODE->in_document); }

/**
 * Return the document that ownerDocument shows for nodes of d.
 * @param d (Document*)
 * @return (Document*)
 */
static Document* owner(Document* d) { return d; }

WEB_GET(Node, ownerDocument) {
    return NODE->type == NODE_DOCUMENT ? JS_NULL : web_wrap_node(w->w, &owner(NODE->doc)->n);
}

WEB_OP(Node, getRootNode) {
    return web_wrap_node(w->w, w->a[0].dict[WD_GetRootNodeOptions_composed].b
                                   ? node_root_composed(NODE)
                                   : node_root(NODE));
}

WEB_GET(Node, parentNode) { return web_wrap_node(w->w, NODE->parent); }

WEB_GET(Node, parentElement) {
    return web_wrap_node(w->w, is_el(NODE->parent) ? NODE->parent : NULL);
}

WEB_OP(Node, hasChildNodes) { return js_bool(NODE->first); }

WEB_GET(Node, childNodes) {
    return web_collection(w->w, WI_NodeList, NODE, COLL_CHILD_NODES, 0, 0);
}

WEB_GET(Node, firstChild) { return web_wrap_node(w->w, NODE->first); }

WEB_GET(Node, lastChild) { return web_wrap_node(w->w, NODE->last); }

WEB_GET(Node, previousSibling) { return web_wrap_node(w->w, NODE->prev); }

WEB_GET(Node, nextSibling) { return web_wrap_node(w->w, NODE->next); }

/**
 * Tell whether n is CharacterData, so that it is a Text struct.
 * @param n (const Node*)
 * @return (bool)
 */
static bool chars(const Node* n) {
    return n->type == NODE_TEXT || n->type == NODE_CDATA || n->type == NODE_COMMENT ||
           n->type == NODE_PI;
}

WEB_GET(Node, nodeValue) {
    if (chars(NODE))
        return web_str(w->w, buf_str(&((Text*)NODE)->data));
    return NODE->type == NODE_ATTR ? web_str(w->w, web_attr_value((AttrNode*)NODE)) : JS_NULL;
}

/**
 * Set the value of an Attr node, on its element if it has one.
 * @param w (Web*)
 * @param x (AttrNode*)
 * @param v (Str)
 * @return (void)
 */
void web_attr_put(Web* w, AttrNode* x, Str v) {
    if (x->owner) {
        Attr* a = el_attr_ns(x->owner, x->ns_uri, x->local);
        if (a) {
            if (x->ns_uri)
                el_set_ns(x->owner, x->ns_uri, x->name, v);
            else
                el_set_ns(x->owner, 0, x->local, v);
        }
        return;
    }
    free((char*)x->value.p);
    x->value = (Str){str_dupz(v), v.n};
}

WEB_SET(Node, nodeValue) {
    Str s = w->a[0].kind == WT_UNDEF ? S("") : w->a[0].s;
    if (chars(NODE)) {
        text_set((Text*)NODE, s);
        web_flush_scripts(w->w);
    } else if (NODE->type == NODE_ATTR) {
        if (!web_trust_attr_node(w, (AttrNode*)NODE, ((AttrNode*)NODE)->owner, &s))
            return JS_EXCEPTION;
        web_attr_put(w->w, (AttrNode*)NODE, s);
    }
    return JS_UNDEFINED;
}

WEB_GET(Node, textContent) {
    Node* n = NODE;
    if (n->type == NODE_ATTR)
        return web_str(w->w, web_attr_value((AttrNode*)n));
    if (n->type == NODE_DOCUMENT || n->type == NODE_DOCTYPE)
        return JS_NULL;
    if (chars(n))
        return web_str(w->w, buf_str(&((Text*)n)->data));
    if (n->first && !n->first->next && is_text(n->first))
        return web_str(w->w, buf_str(&((Text*)n->first)->data));
    Buf b = {0};
    node_text_content(n, &b);
    JSValue v = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return v;
}

/**
 * Do what setting textContent does, for any type of node.
 * @param w (Web*)
 * @param n (Node*)
 * @param s (Str)
 * @return (void)
 */
void web_set_text_content(Web* w, Node* n, Str s) {
    if (chars(n)) {
        text_set((Text*)n, s);
        web_flush_scripts(w);
    } else if (n->type == NODE_ATTR)
        web_attr_put(w, (AttrNode*)n, s);
    else if (n->type == NODE_ELEMENT || n->type == NODE_FRAGMENT)
        web_replace_all(w, n, s.n ? text_new(n->doc, s) : NULL);
}

WEB_SET(Node, textContent) {
    Str s = w->a[0].kind == WT_UNDEF ? S("") : w->a[0].s;
    if (NODE->type == NODE_ATTR &&
        !web_trust_attr_node(w, (AttrNode*)NODE, ((AttrNode*)NODE)->owner, &s))
        return JS_EXCEPTION;
    web_set_text_content(w->w, NODE, s);
    return JS_UNDEFINED;
}

WEB_OP(Node, normalize) {
    if (NODE->type != NODE_ATTR)
        node_normalize(NODE);
    web_flush_scripts(w->w);
    return JS_UNDEFINED;
}

/**
 * DOM "clone a node" with what only src/web knows: customized built-ins, documents, scoped
 * registries.
 * @param w (Web*)
 * @param n (Node*)
 * @param d (Document*)
 * @param deep (bool)
 * @param fallback_registry (JSValue)
 * @return (Node*)
 */
Node* web_clone_node(Web* w, Node* n, Document* d, bool deep, JSValue fallback_registry) {
    Node* c = node_clone(n, d, deep);
    if (c->type == NODE_DOCUMENT) {
        web_adopt_document(w, (Document*)c);
        WebDocData *to = web_doc((Document*)c), *from = web_doc((Document*)n);
        Str base            = from->base_known ? from->fallback_base : ((Document*)n)->base_url;
        to->is_xml_document = from->is_xml_document;
        to->base_known      = true;
        if (base.n)
            to->fallback_base = (Str){str_dupz(base), base.n};
    }
    for (Node* s = c; s; s = deep ? node_next(s, c) : NULL)
        if (el_is(s, T_script) || el_is_svg(s, T_script))
            nodex(s)->force_async = true;
    for (Node *s = c, *o = n; s && o;
         s = deep ? node_next(s, c) : NULL, o = deep ? node_next(o, n) : NULL)
        if (is_el(s) && is_el(o) && control_type((Element*)o) != CTL_NONE)
            control_copy((Element*)o, (Element*)s);
    web_ce_cloned(w, n, c, fallback_registry);
    return c;
}

WEB_OP(Node, cloneNode) {
    Node* n = NODE;
    if (n->is_shadow_root)
        return web_fail(w, "NotSupportedError", "ShadowRoot nodes are not clonable.");
    if (n->type == NODE_ATTR) {
        AttrNode* x = (AttrNode*)n;
        return web_attr_new(w->w, n->doc, x->name, x->local, x->prefix, x->ns_uri,
                            web_attr_value(x));
    }
    return web_wrap_node(w->w, web_clone_node(w->w, n, n->doc, w->a[0].b, JS_NULL));
}

WEB_OP(Node, isEqualNode) {
    Node *a = NODE, *b = A0;
    if (!b)
        return JS_FALSE;
    if (a->type == NODE_ATTR || b->type == NODE_ATTR) {
        AttrNode *x = (AttrNode*)a, *y = (AttrNode*)b;
        return js_bool(a->type == b->type && x->local == y->local && x->ns_uri == y->ns_uri &&
                       str_eq(web_attr_value(x), web_attr_value(y)));
    }
    return js_bool(node_is_equal(a, b));
}

WEB_OP(Node, isSameNode) { return js_bool(NODE == A0); }

enum {
    AT_DISCONNECTED = 1,
    AT_PRECEDING    = 2,
    AT_FOLLOWING    = 4,
    AT_CONTAINS     = 8,
    AT_CONTAINED_BY = 16,
    AT_IMPL         = 32
};

/**
 * Compare nodes of which at least one is an Attr; those of one element go by their order.
 * @param me (Node*)
 * @param other (Node*)
 * @return (u32) DOCUMENT_POSITION_* flags for other, seen from me
 */
static u32 compare_attrs(Node* me, Node* other) {
    AttrNode *mine   = me->type == NODE_ATTR ? (AttrNode*)me : NULL,
             *theirs = other->type == NODE_ATTR ? (AttrNode*)other : NULL;
    Node *a          = mine && mine->owner ? &mine->owner->n : me,
         *b          = theirs && theirs->owner ? &theirs->owner->n : other;
    if (mine && theirs && mine->owner && mine->owner == theirs->owner) {
        Element* e = mine->owner;
        for (size_t i = 0; i < e->attrs.n; i++) {
            if (e->attrs.p[i].wrapper == theirs)
                return AT_IMPL | AT_PRECEDING;
            if (e->attrs.p[i].wrapper == mine)
                return AT_IMPL | AT_FOLLOWING;
        }
    }
    if (a->type == NODE_ATTR || b->type == NODE_ATTR)
        return AT_DISCONNECTED | AT_IMPL |
               ((uintptr_t)a < (uintptr_t)b ? AT_FOLLOWING : AT_PRECEDING);
    if (a == b)
        return theirs ? AT_CONTAINED_BY | AT_FOLLOWING : AT_CONTAINS | AT_PRECEDING;
    u32 r = node_compare_position(a, b);
    if (r & AT_CONTAINED_BY && mine)
        r = AT_FOLLOWING;
    if (r & AT_CONTAINS && theirs)
        r = AT_PRECEDING;
    return r;
}

WEB_OP(Node, compareDocumentPosition) {
    Node *me = NODE, *other = A0;
    if (me == other)
        return js_int(0);
    bool attrs = me->type == NODE_ATTR || other->type == NODE_ATTR;
    return js_int((i32)(attrs ? compare_attrs(me, other) : node_compare_position(me, other)));
}

WEB_OP(Node, contains) { return js_bool(A0 && node_contains(NODE, A0)); }

/**
 * Return the element where a namespace lookup from n starts, or NULL.
 * @param n (Node*)
 * @return (Element*)
 */
static Element* ns_element(Node* n) {
    switch (n->type) {
    case NODE_ELEMENT:
        return (Element*)n;
    case NODE_DOCUMENT:
        return doc_element((Document*)n);
    case NODE_DOCTYPE:
    case NODE_FRAGMENT:
        return NULL;
    case NODE_ATTR:
        return ((AttrNode*)n)->owner;
    default:
        return is_el(n->parent) ? (Element*)n->parent : NULL;
    }
}

/**
 * Return the namespace URI of an element as an atom, 0 for none.
 * @param e (const Element*)
 * @return (Atom)
 */
Atom web_el_ns(const Element* e) {
    return e->ns == NS_OTHER ? e->ns_other : e->ns == NS_NONE ? 0 : atom(ns_uri(e->ns));
}

/**
 * "Locate a namespace" for prefix ("" is the default one) at n; 0 for none.
 * @param n (Node*)
 * @param prefix (Str)
 * @return (Atom)
 */
Atom web_lookup_ns(Node* n, Str prefix) {
    Element* start = ns_element(n);
    if (start && str_eq(prefix, S("xml")))
        return atom(ns_uri(NS_XML));
    if (start && str_eq(prefix, S("xmlns")))
        return atom(ns_uri(NS_XMLNS));
    for (Element* e = start; e; e = is_el(e->n.parent) ? (Element*)e->n.parent : NULL) {
        Atom ns = web_el_ns(e);
        if (ns && str_eq(e->prefix ? atom_str(e->prefix) : S(""), prefix))
            return ns;
        for (size_t i = 0; i < e->attrs.n; i++) {
            const Attr* a = &e->attrs.p[i];
            if (a->ns != NS_XMLNS)
                continue;
            if (prefix.n ? a->prefix && str_eq(atom_str(a->local), prefix)
                         : !a->prefix && a->local == A_xmlns)
                return a->value.n ? atom(a->value) : 0;
        }
    }
    return 0;
}

WEB_OP(Node, lookupPrefix) {
    if (w->a[0].kind == WT_UNDEF || !w->a[0].s.n)
        return JS_NULL;
    Atom ns = atom_find(w->a[0].s);
    if (ns)
        for (Element* e = ns_element(NODE); e;
             e          = is_el(e->n.parent) ? (Element*)e->n.parent : NULL) {
            if (web_el_ns(e) == ns && e->prefix)
                return web_atom(w->w, e->prefix);
            for (size_t i = 0; i < e->attrs.n; i++) {
                const Attr* a = &e->attrs.p[i];
                if (a->ns == NS_XMLNS && a->prefix && str_eq(a->value, w->a[0].s))
                    return web_atom(w->w, a->local);
            }
        }
    return JS_NULL;
}

WEB_OP(Node, lookupNamespaceURI) {
    Atom a = web_lookup_ns(NODE, w->a[0].kind == WT_UNDEF ? S("") : w->a[0].s);
    return a ? web_atom(w->w, a) : JS_NULL;
}

WEB_OP(Node, isDefaultNamespace) {
    Atom ns = w->a[0].kind == WT_UNDEF || !w->a[0].s.n ? 0 : atom(w->a[0].s);
    return js_bool(web_lookup_ns(NODE, S("")) == ns);
}

WEB_OP(Node, insertBefore) { return web_insert(w, NODE, A0, w->a[1].p) ? w->a[0].v : JS_EXCEPTION; }

WEB_OP(Node, appendChild) { return web_insert(w, NODE, A0, NULL) ? w->a[0].v : JS_EXCEPTION; }

WEB_OP(Node, replaceChild) {
    return web_replace(w, NODE, A0, w->a[1].p) ? w->a[1].v : JS_EXCEPTION;
}

WEB_OP(Node, removeChild) {
    if (A0->parent != NODE || A0->type == NODE_ATTR)
        return web_fail(w, "NotFoundError", "The node to be removed is not a child of this node.");
    node_remove(A0);
    return w->a[0].v;
}

WEB_GET(ParentNode, children) {
    return web_collection(w->w, WI_HTMLCollection, NODE, COLL_CHILDREN, 0, 0);
}

WEB_GET(ParentNode, firstElementChild) { return web_wrap_node(w->w, (Node*)el_first_child(NODE)); }

WEB_GET(ParentNode, lastElementChild) {
    Node* c = NODE->last;
    while (c && c->type != NODE_ELEMENT)
        c = c->prev;
    return web_wrap_node(w->w, c);
}

WEB_GET(ParentNode, childElementCount) {
    i32 n = 0;
    for (Node* c = NODE->first; c; c = c->next)
        n += c->type == NODE_ELEMENT;
    return js_int(n);
}

WEB_OP(ParentNode, prepend) {
    Node* n = web_nodes_arg(w, 0, NODE);
    return n && web_insert(w, NODE, n, NODE->first) ? JS_UNDEFINED : JS_EXCEPTION;
}

WEB_OP(ParentNode, append) {
    Node* n = web_nodes_arg(w, 0, NODE);
    return n && web_insert(w, NODE, n, NULL) ? JS_UNDEFINED : JS_EXCEPTION;
}

WEB_OP(ParentNode, replaceChildren) {
    Node* n = web_nodes_arg(w, 0, NODE);
    if (!n)
        return JS_EXCEPTION;
    if (NODE->type == NODE_DOCUMENT && n->type != NODE_ATTR) {
        const char* err = is_text(n) || n->type == NODE_DOCUMENT || n->is_shadow_root
                              ? "HierarchyRequestError"
                              : NULL;
        u32 elements    = 0;
        if (n->type == NODE_FRAGMENT)
            for (Node* c = n->first; c; c = c->next) {
                elements += is_el(c);
                if (is_text(c))
                    err = "HierarchyRequestError";
            }
        if (err || elements > 1)
            return insert_error(w, "HierarchyRequestError", NODE, n, false);
    } else if (!can_insert(w, NODE, n, NULL, NULL))
        return JS_EXCEPTION;
    web_replace_all(w->w, NODE, n);
    return JS_UNDEFINED;
}

/**
 * Tell whether moveBefore() is under way, when elements keep their state.
 * @param w (Web*)
 * @return (bool)
 */
bool web_moving(Web* w) { return w->rt->moving; }

WEB_OP(ParentNode, moveBefore) {
    Node *parent = NODE, *n = A0, *before = w->a[1].p;
    if (node_root_composed(parent) != node_root_composed(n) || n->type == NODE_ATTR)
        return web_fail(
            w, "HierarchyRequestError",
            "The node to be moved must have the same shadow-including root as the new parent.");
    if (node_contains(n, parent))
        return web_fail(w, "HierarchyRequestError", "The new child element contains the parent.");
    for (Node* x = parent; x; x = x->parent           ? x->parent
                                  : x->is_shadow_root ? &node_host(x)->n
                                                      : NULL)
        if (x == n)
            return web_fail(w, "HierarchyRequestError",
                            "The new child element contains the parent.");
    if (before && before->parent != parent)
        return web_fail(
            w, "NotFoundError",
            "The node before which the new node is to be inserted is not a child of this node.");
    if (n->type != NODE_ELEMENT && !chars(n))
        return web_fail(w, "HierarchyRequestError",
                        "Only elements and character data can be moved.");
    if (parent->type == NODE_DOCUMENT && n->type != NODE_COMMENT && n->type != NODE_PI &&
        (is_text(n) || n->parent != parent))
        return web_fail(w, "HierarchyRequestError", "Only one element on document allowed.");
    if (before == n)
        before = n->next;
    WebRT* rt = w->w->rt;
    Node *old = n->parent, *op = n->prev, *on = n->next;
    rt->mo_suppress++;
    rt->moving = n->doc->moving = true;
    node_remove(n);
    Node* prev = before ? before->prev : parent->last;
    node_insert(parent, n, before);
    rt->moving = n->doc->moving = false;
    rt->mo_suppress--;
    web_ce_moved(w->w, n);
    if (web_mo_wanted(rt)) {
        web_mo_child_list(w->w, old, NULL, 0, &n, 1, op, on);
        web_mo_child_list(w->w, parent, &n, 1, NULL, 0, prev, before);
    }
    return JS_UNDEFINED;
}

/**
 * Return the parsed selector in argument 0, owned by a small cache; NULL when it threw.
 * @param w (WCall*)
 * @return (Selector*)
 */
static Selector* parse_selector(WCall* w) {
    WebRT* rt     = w->w->rt;
    Str s         = w->a[0].s;
    SelCache* hit = NULL;
    for (u32 i = 0; i < ARRAY_LEN(rt->sel); i++)
        if (rt->sel[i].sel && str_eq(rt->sel[i].text, s))
            hit = &rt->sel[i];
    if (hit)
        return hit->sel;
    Selector* sel = selector_parse(s, false, false);
    if (!sel) {
        web_fail(w, "SyntaxError", "'" STR_FMT "' is not a valid selector.", STR_ARG(s));
        return NULL;
    }
    SelCache* c = &rt->sel[rt->sel_next++ % ARRAY_LEN(rt->sel)];
    if (c->sel) {
        selector_free(c->sel);
        free((char*)c->text.p);
    }
    *c = (SelCache){(Str){str_dupz(s), s.n}, sel};
    return sel;
}

WEB_OP(ParentNode, querySelector) {
    Selector* s = parse_selector(w);
    return s ? web_wrap_node(w->w, (Node*)selector_query(s, NODE)) : JS_EXCEPTION;
}

typedef VEC(Node*) NodeVec;

/**
 * Selector callback: append e to the NodeVec at ud.
 * @param ud (void*)
 * @param e (Element*)
 * @return (void)
 */
static void collect_el(void* ud, Element* e) {
    NodeVec* v = ud;
    vec_push(v, &e->n);
}

WEB_OP(ParentNode, querySelectorAll) {
    Selector* s = parse_selector(w);
    if (!s)
        return JS_EXCEPTION;
    NodeVec v = {0};
    selector_query_all(s, NODE, collect_el, &v);
    JSValue l = web_node_list(w->w, v.p, (u32)v.n);
    vec_free(&v);
    return l;
}

WEB_OP(Element, matches) {
    Selector* s = parse_selector(w);
    return s ? js_bool(selector_matches(s, ELEM, NODE)) : JS_EXCEPTION;
}

WEB_OP(Element, webkitMatchesSelector) { return wi_Element_matches(w); }

WEB_OP(Element, closest) {
    Selector* s = parse_selector(w);
    if (!s)
        return JS_EXCEPTION;
    for (Node* n = NODE; is_el(n); n = n->parent)
        if (selector_matches(s, (Element*)n, NODE))
            return web_wrap_node(w->w, n);
    return JS_NULL;
}

/**
 * insertAdjacent*: where `where` is. false = threw; *parent is NULL when there is no parent to
 * insert into.
 * @param w (WCall*)
 * @param where (Str)
 * @param parent (Node**)
 * @param before (Node**)
 * @return (bool)
 */
bool web_adjacent(WCall* w, Str where, Node** parent, Node** before) {
    Node* n = NODE;
    if (str_ieq(where, S("beforebegin"))) {
        *parent = n->parent;
        *before = n;
    } else if (str_ieq(where, S("afterend"))) {
        *parent = n->parent;
        *before = n->next;
    } else if (str_ieq(where, S("afterbegin"))) {
        *parent = n;
        *before = n->first;
    } else if (str_ieq(where, S("beforeend"))) {
        *parent = n;
        *before = NULL;
    } else {
        web_fail(w, "SyntaxError",
                 "The value provided ('" STR_FMT
                 "') is not one of 'beforeBegin', 'afterBegin', 'beforeEnd', or 'afterEnd'.",
                 STR_ARG(where));
        return false;
    }
    return true;
}

WEB_OP(Element, insertAdjacentElement) {
    Node *p, *before;
    if (!web_adjacent(w, w->a[0].s, &p, &before))
        return JS_EXCEPTION;
    if (!p)
        return JS_NULL;
    return web_insert(w, p, w->a[1].p, before) ? w->a[1].v : JS_EXCEPTION;
}

WEB_OP(Element, insertAdjacentText) {
    Node *p, *before;
    if (!web_adjacent(w, w->a[0].s, &p, &before))
        return JS_EXCEPTION;
    return !p || web_insert(w, p, text_new(NODE->doc, w->a[1].s), before) ? JS_UNDEFINED
                                                                          : JS_EXCEPTION;
}

/**
 * Tell whether n is one of the arguments of the call.
 * @param w (WCall*)
 * @param n (const Node*)
 * @return (bool)
 */
static bool in_args(WCall* w, const Node* n) {
    for (int i = 0; i < w->argc; i++)
        if (w->a[i].kind == WT_IFACE && w->a[i].p == n)
            return true;
    return false;
}

WEB_OP(ChildNode, before) {
    Node *n = NODE, *p = n->parent;
    if (!p)
        return JS_UNDEFINED;
    Node* prev = n->prev;
    while (prev && in_args(w, prev))
        prev = prev->prev;
    Node* add = web_nodes_arg(w, 0, n);
    return add && web_insert(w, p, add, prev ? prev->next : p->first) ? JS_UNDEFINED : JS_EXCEPTION;
}

WEB_OP(ChildNode, after) {
    Node *n = NODE, *p = n->parent;
    if (!p)
        return JS_UNDEFINED;
    Node* next = n->next;
    while (next && in_args(w, next))
        next = next->next;
    Node* add = web_nodes_arg(w, 0, n);
    return add && web_insert(w, p, add, next) ? JS_UNDEFINED : JS_EXCEPTION;
}

WEB_OP(ChildNode, replaceWith) {
    Node *n = NODE, *p = n->parent;
    if (!p)
        return JS_UNDEFINED;
    Node* next = n->next;
    while (next && in_args(w, next))
        next = next->next;
    Node* add = web_nodes_arg(w, 0, n);
    if (!add)
        return JS_EXCEPTION;
    return (n->parent == p ? web_replace(w, p, add, n) : web_insert(w, p, add, next))
               ? JS_UNDEFINED
               : JS_EXCEPTION;
}

WEB_OP(ChildNode, remove) {
    if (NODE->parent)
        node_remove(NODE);
    return JS_UNDEFINED;
}

WEB_GET(NonDocumentTypeChildNode, previousElementSibling) {
    Node* c = NODE->prev;
    while (c && c->type != NODE_ELEMENT)
        c = c->prev;
    return web_wrap_node(w->w, c);
}

WEB_GET(NonDocumentTypeChildNode, nextElementSibling) {
    Node* c = NODE->next;
    while (c && c->type != NODE_ELEMENT)
        c = c->next;
    return web_wrap_node(w->w, c);
}

#define TEXT ((Text*)w->self)

/**
 * Append count UTF-16 units of the text from off on, clamped to its length.
 * @param t (const Text*)
 * @param off (size_t)
 * @param count (size_t)
 * @param out (Buf*)
 * @return (void)
 */
void web_text_slice(const Text* t, size_t off, size_t count, Buf* out) {
    size_t len = text_len16(t);
    if (off > len)
        off = len;
    if (count > len - off)
        count = len - off;
    if (len == t->data.n) {
        buf_put(out, t->data.p + off, count);
        return;
    }
    const char *p = t->data.p, *end = p + t->data.n;
    size_t at = 0, stop = off + count;
    while (p < end && at < stop) {
        u32 c = utf8_next(&p, end);
        if (c < 0x10000) {
            if (at >= off)
                buf_put_cp(out, c);
            at++;
            continue;
        }
        bool hi = at >= off, lo = at + 1 >= off && at + 1 < stop;
        if (hi && lo)
            buf_put_cp(out, c);
        else if (hi)
            buf_put_cp(out, 0xD800 + ((c - 0x10000) >> 10));
        else if (lo)
            buf_put_cp(out, 0xDC00 + ((c - 0x10000) & 0x3FF));
        at += 2;
    }
}

WEB_GET(CharacterData, data) { return web_str(w->w, buf_str(&TEXT->data)); }

WEB_SET(CharacterData, data) {
    text_set(TEXT, w->a[0].s);
    web_flush_scripts(w->w);
    return JS_UNDEFINED;
}

WEB_GET(CharacterData, length) { return js_number((f64)text_len16(TEXT)); }

/**
 * Throw an IndexSizeError and return true when off is past the end of the text.
 * @param w (WCall*)
 * @param off (u32)
 * @return (bool)
 */
static bool bad_offset(WCall* w, u32 off) {
    size_t len = text_len16(TEXT);
    if (off <= len)
        return false;
    web_fail(w, "IndexSizeError", "The offset %u is greater than the node's length (%zu).", off,
             len);
    return true;
}

WEB_OP(CharacterData, substringData) {
    if (bad_offset(w, w->a[0].u))
        return JS_EXCEPTION;
    Buf b = {0};
    web_text_slice(TEXT, w->a[0].u, w->a[1].u, &b);
    JSValue v = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return v;
}

/**
 * "Replace data" of the text; offsets and counts are in UTF-16 units.
 * @param w (WCall*)
 * @param off (u32)
 * @param count (u32)
 * @param s (Str)
 * @return (JSValue)
 */
static JSValue replace_data(WCall* w, u32 off, u32 count, Str s) {
    if (bad_offset(w, off))
        return JS_EXCEPTION;
    text_replace(TEXT, off, count, s);
    web_flush_scripts(w->w);
    return JS_UNDEFINED;
}

WEB_OP(CharacterData, appendData) { return replace_data(w, (u32)text_len16(TEXT), 0, w->a[0].s); }

WEB_OP(CharacterData, insertData) { return replace_data(w, w->a[0].u, 0, w->a[1].s); }

WEB_OP(CharacterData, deleteData) { return replace_data(w, w->a[0].u, w->a[1].u, S("")); }

WEB_OP(CharacterData, replaceData) { return replace_data(w, w->a[0].u, w->a[1].u, w->a[2].s); }

/**
 * The constructors make nodes of the current realm's document, with the prototype of new.target.
 * @param w (WCall*)
 * @param n (Node*)
 * @return (JSValue)
 */
JSValue web_construct_node(WCall* w, Node* n) {
    JSValue proto = web_ctor_proto(w);
    if (js_is_exception(proto))
        return proto;
    JSValue v = web_node_object(w->w, web_node_iface(n), n, proto);
    web_node_wrapped(n, v);
    return v;
}

WEB_CTOR(Text) { return web_construct_node(w, text_new(w->w->doc, w->a[0].s)); }

WEB_CTOR(Comment) { return web_construct_node(w, comment_new(w->w->doc, w->a[0].s)); }

WEB_CTOR(DocumentFragment) { return web_construct_node(w, fragment_new(w->w->doc)); }
WEB_EXPOSE(CDATASection, DocumentFragment)

WEB_OP(Text, splitText) {
    return bad_offset(w, w->a[0].u) ? JS_EXCEPTION
                                    : web_wrap_node(w->w, text_split(TEXT, w->a[0].u));
}

WEB_GET(Text, wholeText) {
    Node* n = NODE;
    while (is_text(n->prev))
        n = n->prev;
    Buf b = {0};
    for (; is_text(n); n = n->next)
        buf_puts(&b, buf_str(&((Text*)n)->data));
    JSValue v = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return v;
}

WEB_GET(ProcessingInstruction, target) { return web_str(w->w, ((ProcInst*)NODE)->target); }

WEB_GET(DocumentType, name) { return web_str(w->w, ((Doctype*)NODE)->name); }

WEB_GET(DocumentType, publicId) { return web_str(w->w, ((Doctype*)NODE)->public_id); }

WEB_GET(DocumentType, systemId) { return web_str(w->w, ((Doctype*)NODE)->system_id); }
