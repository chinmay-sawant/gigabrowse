#include "internal.h"

typedef struct Coll {
    WebObj o;
    u8 kind;
    JSValue root;
    Atom a, b;
    CollMatch match;
    CollFill fill;
    void* ud;
    JSValue ud_js;
    u64 version;
    Document* doc;
    VEC(Node*) v;
    VEC(JSValue) fixed;
    Atom* classes;
    u32 nclasses;
    Node* at;
    u32 at_i, len;
    bool len_ok;
} Coll;

/**
 * Mark the root, the filter object and the nodes of a static list.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
void web_coll_trace(JSTracer* t, void* p) {
    Coll* c = p;
    js_trace(t, c->root);
    js_trace(t, c->ud_js);
    for (size_t i = 0; i < c->fixed.n; i++)
        js_trace(t, c->fixed.p[i]);
}

/**
 * Free the lists of a collected collection.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
void web_coll_finalize(JSRuntime* rt, void* p) {
    Coll* c = p;
    vec_free(&c->v);
    vec_free(&c->fixed);
    free(c->classes);
}

/**
 * Tell whether document.all finds this element by its name attribute.
 * @param e (const Element*)
 * @return (bool)
 */
static bool all_has_name(const Element* e) {
    if (e->ns != NS_HTML)
        return false;
    static const u16 t[] = {T_a,   T_button, T_embed, T_form, T_frame,  T_frameset, T_iframe,
                            T_img, T_input,  T_map,   T_meta, T_object, T_select,   T_textarea};
    for (size_t i = 0; i < ARRAY_LEN(t); i++)
        if (e->tag == t[i])
            return true;
    return false;
}

/**
 * Tell whether document.all[name] means e, by id or by name.
 * @param e (const Element*)
 * @param name (Str)
 * @return (bool)
 */
static bool all_match(const Element* e, Str name) {
    return (e->id && str_eq(atom_str(e->id), name)) ||
           (all_has_name(e) && str_eq(el_get(e, A_name), name));
}

/**
 * Tell whether the qualified name of e is name.
 * @param e (const Element*)
 * @param name (Atom)
 * @return (bool)
 */
static bool has_tag_name(const Element* e, Atom name) {
    if (!e->prefix)
        return e->tag == name;
    Str want = atom_str(name), pre = atom_str(e->prefix), tag = atom_str(e->tag);
    return want.n == pre.n + 1 + tag.n && !memcmp(want.p, pre.p, pre.n) && want.p[pre.n] == ':' &&
           !memcmp(want.p + pre.n + 1, tag.p, tag.n);
}

/**
 * Tell whether e has all n classes, of which there must be one; quirks mode ignores case.
 * @param e (Element*)
 * @param classes (const Atom*)
 * @param n (u32)
 * @return (bool)
 */
static bool has_classes(Element* e, const Atom* classes, u32 n) {
    bool quirks = e->n.doc->quirks == QUIRKS_YES;
    for (u32 i = 0; i < n; i++) {
        bool in = !quirks && el_has_class(e, classes[i]);
        for (int k = 0; quirks && k < e->nclasses && !in; k++)
            in = str_ieq(atom_str(e->classes[k]), atom_str(classes[i]));
        if (!in)
            return false;
    }
    return n > 0;
}

/**
 * Tell whether an element below root belongs to a live collection.
 * @param c (Coll*)
 * @param e (Element*)
 * @param root (Node*)
 * @return (bool)
 */
static bool matches(Coll* c, Element* e, Node* root) {
    switch (c->kind) {
    case COLL_TAG:
        return !c->a || has_tag_name(e, e->ns == NS_HTML ? c->a : c->b);
    case COLL_TAG_NS:
        return (!c->a || web_el_ns(e) == (c->a == ATOM("") ? 0 : c->a)) &&
               (!c->b || e->tag == c->b);
    case COLL_CLASS:
        return has_classes(e, c->classes, c->nclasses);
    case COLL_NAME: {
        const Attr* a = e->ns == NS_HTML ? el_attr_ns(e, 0, A_name) : NULL;
        return a && str_eq(a->value, atom_str(c->a));
    }
    case COLL_DOC_NAMED:
    case COLL_WIN_NAMED:
        return web_doc_names(root->doc, c->a, e, c->kind == COLL_WIN_NAMED);
    case COLL_ALL_NAMED:
        return all_match(e, atom_str(c->a));
    case COLL_FILTER:
        return c->match(e, root, c->ud);
    }
    return false;
}

/**
 * Return the node whose descendants the collection covers, or NULL.
 * @param c (Coll*)
 * @return (Node*)
 */
static Node* root_of(Coll* c) { return c->root ? web_unwrap_node(c->root) : NULL; }

/**
 * Rebuild the cached list if the document has changed since it was made.
 * @param c (Coll*)
 * @param root (Node*)
 * @return (void)
 */
static void refresh(Coll* c, Node* root) {
    bool tree_only = c->kind <= COLL_TAG_NS;
    u64 now        = tree_only ? web_doc(root->doc)->tree_version : root->doc->version;
    if (c->doc == root->doc && c->version == now)
        return;
    c->doc     = root->doc;
    c->version = now;
    c->v.n     = 0;
    c->at      = NULL;
    c->len_ok  = false;
    if (c->kind == COLL_CHILDREN || c->kind == COLL_CHILD_NODES)
        return;
    if (c->kind == COLL_FILTER && c->ud_js)
        c->ud = web_unwrap_node(c->ud_js);
    if (c->kind == COLL_FILL) {
        c->fill(c, root, c->a);
        return;
    }
    for (Node* n = node_next(root, root); n; n = node_next(n, root))
        if (is_el(n) && matches(c, (Element*)n, root))
            vec_push(&c->v, n);
}

/**
 * Tell whether a child belongs to children or childNodes, whichever c is.
 * @param c (const Coll*)
 * @param n (const Node*)
 * @return (bool)
 */
static bool counts(const Coll* c, const Node* n) {
    return c->kind == COLL_CHILD_NODES || n->type == NODE_ELEMENT;
}

/**
 * Return the number of nodes, counted at most once per document version.
 * @param self (void*)
 * @return (u32)
 */
u32 web_collection_length(void* self) {
    Coll* c = self;
    if (c->kind == COLL_STATIC)
        return (u32)c->fixed.n;
    Node* root = root_of(c);
    if (!root)
        return 0;
    refresh(c, root);
    if (c->kind != COLL_CHILDREN && c->kind != COLL_CHILD_NODES)
        return (u32)c->v.n;
    if (!c->len_ok) {
        c->len = 0;
        for (Node* n = root->first; n; n = n->next)
            c->len += counts(c, n);
        c->len_ok = true;
    }
    return c->len;
}

/**
 * Return n or the nearest sibling after it, or before it when back, that the collection counts.
 * @param c (const Coll*)
 * @param n (Node*)
 * @param back (bool)
 * @return (Node*)
 */
static Node* counted(const Coll* c, Node* n, bool back) {
    while (n && !counts(c, n))
        n = back ? n->prev : n->next;
    return n;
}

/**
 * Return the i-th child, walking from whichever is nearest: the last one asked for, or an end.
 * @param c (Coll*)
 * @param root (Node*)
 * @param i (u32)
 * @return (Node*)
 */
static Node* child_at(Coll* c, Node* root, u32 i) {
    Node* n = c->at;
    u32 k   = c->at_i;
    if (c->len_ok && i >= c->len)
        return NULL;
    if (!n || i < k / 2) {
        n = counted(c, root->first, false);
        k = 0;
    }
    if (c->len_ok && i > k + (c->len - k) / 2) {
        n = counted(c, root->last, true);
        k = c->len - 1;
    }
    for (; n && k < i; k++)
        n = counted(c, n->next, false);
    for (; n && k > i; k--)
        n = counted(c, n->prev, true);
    if (n) {
        c->at   = n;
        c->at_i = k;
    }
    return n;
}

/**
 * Return the i-th node or NULL; walks on from the last one asked for.
 * @param self (void*)
 * @param i (u32)
 * @return (Node*)
 */
Node* web_collection_item(void* self, u32 i) {
    Coll* c = self;
    if (c->kind == COLL_STATIC)
        return i < c->fixed.n ? web_unwrap_node(c->fixed.p[i]) : NULL;
    Node* root = root_of(c);
    if (!root)
        return NULL;
    refresh(c, root);
    if (c->kind == COLL_CHILDREN || c->kind == COLL_CHILD_NODES)
        return child_at(c, root, i);
    return i < c->v.n ? c->v.p[i] : NULL;
}

/**
 * Create an empty collection object of the given kind over root, which may be NULL.
 * @param w (Web*)
 * @param id (WebIfaceId)
 * @param root (Node*)
 * @param k (CollKind)
 * @return (Coll*)
 */
static Coll* make(Web* w, WebIfaceId id, Node* root, CollKind k) {
    Coll* c = web_obj_new(w, id, sizeof *c);
    c->kind = (u8)k;
    if (root)
        c->root = web_wrap_node(w, root);
    return c;
}

/**
 * Return the live collection for this query, the same object as last time if still alive.
 * @param w (Web*)
 * @param id (WebIfaceId)
 * @param root (Node*)
 * @param k (CollKind)
 * @param a (Atom)
 * @param b (Atom)
 * @return (JSValue)
 */
JSValue web_collection(Web* w, WebIfaceId id, Node* root, CollKind k, Atom a, Atom b) {
    WebRT* rt   = w->rt;
    size_t slot = (((uintptr_t)root >> 4) * 31 + a * 7 + b * 13 + k * 5 + id) % ARRAY_LEN(rt->coll);
    JSValue had = rt->coll[slot].c ? js_weak_get(rt->coll[slot].c) : JS_UNDEFINED;
    const Coll* old = js_is_object(had) ? web_unwrap(had, id) : NULL;
    if (old && !old->o.w->dead && rt->coll[slot].root == root && rt->coll[slot].kind == k &&
        rt->coll[slot].id == id && rt->coll[slot].a == a && rt->coll[slot].b == b &&
        rt->coll[slot].world == rt->world)
        return had;
    Coll* c = make(w, id, root, k);
    c->a    = a;
    c->b    = b;
    if (k == COLL_CLASS) {
        Str s = atom_str(a);
        for (size_t i = 0; i < s.n;) {
            while (i < s.n && ch_ws((u8)s.p[i]))
                i++;
            size_t f = i;
            while (i < s.n && !ch_ws((u8)s.p[i]))
                i++;
            if (i == f)
                break;
            c->classes                = xreallocarray(c->classes, c->nclasses + 1, sizeof(Atom));
            c->classes[c->nclasses++] = atom(str_n(s.p + f, i - f));
        }
    }
    if (rt->coll[slot].c)
        js_weak_free(rt->rt, rt->coll[slot].c);
    rt->coll[slot].root  = root;
    rt->coll[slot].world = rt->world;
    rt->coll[slot].kind  = (u8)k;
    rt->coll[slot].id    = (u16)id;
    rt->coll[slot].a     = a;
    rt->coll[slot].b     = b;
    rt->coll[slot].c     = js_weak_new(rt->rt, c->o.self);
    return c->o.self;
}

/**
 * Create a live collection of the elements match accepts; ud is a node or NULL.
 * @param w (Web*)
 * @param id (WebIfaceId)
 * @param root (Node*)
 * @param match (CollMatch)
 * @param ud (void*)
 * @return (JSValue)
 */
JSValue web_collection_filter(Web* w, WebIfaceId id, Node* root, CollMatch match, void* ud) {
    Coll* c  = make(w, id, root, COLL_FILTER);
    c->match = match;
    c->ud    = ud;
    if (ud)
        c->ud_js = web_wrap_node(w, ud);
    return c->o.self;
}

/**
 * Create a live collection whose nodes fill adds, see web_coll_add.
 * @param w (Web*)
 * @param id (WebIfaceId)
 * @param root (Node*)
 * @param fill (CollFill)
 * @param a (Atom)
 * @return (JSValue)
 */
JSValue web_collection_fill(Web* w, WebIfaceId id, Node* root, CollFill fill, Atom a) {
    Coll* c = make(w, id, root, COLL_FILL);
    c->fill = fill;
    c->a    = a;
    return c->o.self;
}

/**
 * Append a node to the list, for CollFill callbacks.
 * @param c (struct Coll*)
 * @param n (Node*)
 * @return (void)
 */
void web_coll_add(struct Coll* c, Node* n) { vec_push(&c->v, n); }

/**
 * Return the root node of a collection object, or NULL.
 * @param self (void*)
 * @return (Node*)
 */
Node* web_coll_root(void* self) { return root_of(self); }

/**
 * Return the name a collection was made with.
 * @param self (void*)
 * @return (Atom)
 */
Atom web_coll_name(void* self) { return ((Coll*)self)->a; }

/**
 * Create a static NodeList of n nodes.
 * @param w (Web*)
 * @param nodes (Node* const*)
 * @param n (u32)
 * @return (JSValue)
 */
JSValue web_node_list(Web* w, Node* const* nodes, u32 n) {
    Coll* c = make(w, WI_NodeList, NULL, COLL_STATIC);
    for (u32 i = 0; i < n; i++) {
        JSValue v = web_wrap_node(w, nodes[i]);
        vec_push(&c->fixed, v);
    }
    return c->o.self;
}

/**
 * Adapt web_collection_length to the indexed property hooks.
 * @param w (Web*)
 * @param self (void*)
 * @return (u32)
 */
u32 web_coll_length(Web* w, void* self) { return web_collection_length(self); }

/**
 * Return the wrapper of the i-th node, or JS_EMPTY past the end.
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @return (JSValue)
 */
JSValue web_coll_item(Web* w, void* self, u32 i) {
    Coll* c = self;
    if (c->kind == COLL_STATIC)
        return i < c->fixed.n ? c->fixed.p[i] : JS_EMPTY;
    Node* n = web_collection_item(self, i);
    return n ? web_wrap_node(w, n) : JS_EMPTY;
}

/**
 * Return the name attribute of an HTML element, a NULL string for other elements.
 * @param e (const Element*)
 * @return (Str)
 */
static Str name_of(const Element* e) { return e->ns == NS_HTML ? el_get(e, A_name) : (Str){0}; }

/**
 * Return the first element with this id or name, or JS_EMPTY.
 * @param w (Web*)
 * @param self (void*)
 * @param name (Str)
 * @return (JSValue)
 */
JSValue web_coll_named(Web* w, void* self, Str name) {
    if (!name.n)
        return JS_EMPTY;
    Atom id = atom_find(name);
    for (u32 i = 0, n = web_collection_length(self); i < n; i++) {
        Element* e = (Element*)web_collection_item(self, i);
        if (e && ((id && e->id == id) || str_eq(name_of(e), name)))
            return web_wrap_node(w, &e->n);
    }
    return JS_EMPTY;
}

/**
 * Report every id and name in the collection once, in tree order.
 * @param w (Web*)
 * @param self (void*)
 * @param add (WebNameSink)
 * @param ud (void*)
 * @return (void)
 */
void web_coll_names(Web* w, void* self, WebNameSink add, void* ud) {
    Map seen = {0};
    for (u32 i = 0, n = web_collection_length(self); i < n; i++) {
        Element* e = (Element*)web_collection_item(self, i);
        if (!e)
            continue;
        Str s[2] = {e->id ? atom_str(e->id) : (Str){0}, name_of(e)};
        for (int k = 0; k < 2; k++)
            if (s[k].n && !map_has(&seen, s[k])) {
                map_set(&seen, s[k], w);
                add(ud, s[k]);
            }
    }
    map_free(&seen);
}

static const WebLegacy list_legacy = {.length = web_coll_length, .item = web_coll_item};
static const WebLegacy coll_legacy = {.length = web_coll_length,
                                      .item   = web_coll_item,
                                      .named  = web_coll_named,
                                      .names  = web_coll_names};
WEB_CLASS(NodeList, .trace = web_coll_trace, .finalize = web_coll_finalize, .legacy = &list_legacy);
WEB_CLASS(HTMLCollection, .trace = web_coll_trace, .finalize = web_coll_finalize,
          .legacy = &coll_legacy);

/**
 * Implement item(): the wrapper at the argument's index, or null.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue item(WCall* w) {
    JSValue v = web_coll_item(w->w, w->self, w->a[0].u);
    return v ? v : JS_NULL;
}

WEB_GET(NodeList, length) { return js_number(web_collection_length(w->self)); }

WEB_OP(NodeList, item) { return item(w); }

WEB_GET(HTMLCollection, length) { return js_number(web_collection_length(w->self)); }

WEB_OP(HTMLCollection, item) { return item(w); }

WEB_OP(HTMLCollection, namedItem) {
    JSValue v = web_coll_named(w->w, w->self, w->a[0].s);
    return v ? v : JS_NULL;
}

/**
 * document.all: undetectable, callable, and named access that gives a collection for several
 * matches.
 * @param w (Web*)
 * @param self (void*)
 * @param name (Str)
 * @return (JSValue)
 */
static JSValue all_named(Web* w, void* self, Str name) {
    if (!name.n)
        return JS_EMPTY;
    Node* first = NULL;
    bool many   = false;
    for (u32 i = 0, n = web_collection_length(self); i < n && !many; i++) {
        Node* e = web_collection_item(self, i);
        if (!all_match((Element*)e, name))
            continue;
        if (first)
            many = true;
        else
            first = e;
    }
    if (!many)
        return first ? web_wrap_node(w, first) : JS_EMPTY;
    Coll* c = make(w, WI_HTMLCollection, root_of(self), COLL_ALL_NAMED);
    c->a    = atom(name);
    return c->o.self;
}

/**
 * Parse a canonical array index; false for any other string.
 * @param s (Str)
 * @param i (u32*)
 * @return (bool)
 */
static bool index_of(Str s, u32* i) {
    if (!s.n || s.n > 10 || (s.p[0] == '0' && s.n > 1))
        return false;
    u64 v = 0;
    for (size_t k = 0; k < s.n; k++) {
        if (!ch_digit(s.p[k]))
            return false;
        v = v * 10 + (u64)(s.p[k] - '0');
    }
    *i = (u32)v;
    return v < 0xFFFFFFFF;
}

/**
 * Look up document.all by index or name; null when nothing is found.
 * @param w (Web*)
 * @param self (void*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue all_find(Web* w, void* self, JSValue v) {
    if (js_is_undefined(v))
        return JS_NULL;
    Arena a   = {0};
    Str s     = js_to_str(w->cx, v, &a);
    JSValue r = JS_EXCEPTION;
    u32 i;
    if (s.p) {
        r = index_of(s, &i) ? web_coll_item(w, self, i) : all_named(w, self, s);
        if (!r)
            r = JS_NULL;
    }
    arena_free(&a);
    return r;
}

/**
 * Implement document.all(x).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue all_call(JSCall* c) {
    Web* w     = web_of(c->cx);
    void* self = web_unwrap(c->callee, WI_HTMLAllCollection);
    return w && self ? all_find(w, self, js_argn(c, 0)) : JS_NULL;
}

/**
 * Report the supported property names of document.all.
 * @param w (Web*)
 * @param self (void*)
 * @param add (WebNameSink)
 * @param ud (void*)
 * @return (void)
 */
static void all_names(Web* w, void* self, WebNameSink add, void* ud) {
    web_coll_names(w, self, add, ud);
}

static const WebLegacy all_legacy = {
    .length = web_coll_length, .item = web_coll_item, .named = all_named, .names = all_names};
WEB_CLASS(HTMLAllCollection, .trace = web_coll_trace, .finalize = web_coll_finalize,
          .legacy = &all_legacy, .call = all_call, .undetectable = true);

WEB_GET(HTMLAllCollection, length) { return js_number(web_collection_length(w->self)); }

WEB_OP(HTMLAllCollection, namedItem) {
    JSValue v = all_named(w->w, w->self, w->a[0].s);
    return v ? v : JS_NULL;
}

WEB_OP(HTMLAllCollection, item) {
    return w->a[0].has ? all_find(w->w, w->self, web_str(w->w, w->a[0].s)) : JS_NULL;
}

WEB_GET(Document, all) { return web_collection(w->w, WI_HTMLAllCollection, NODE, COLL_TAG, 0, 0); }

/**
 * Implement getElementsByTagName on the document or an element.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue by_tag(WCall* w) {
    Str s = w->a[0].s;
    if (str_eq(s, S("*")))
        return web_collection(w->w, WI_HTMLCollection, NODE, COLL_TAG, 0, 0);
    return web_collection(w->w, WI_HTMLCollection, NODE, COLL_TAG,
                          NODE->doc->is_html ? atom_lower(s) : atom(s), atom(s));
}

/**
 * Implement getElementsByTagNameNS on the document or an element.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue by_tag_ns(WCall* w) {
    const WVal* ns = &w->a[0];
    Atom a = ns->kind == WT_UNDEF || !ns->s.n ? ATOM("") : str_eq(ns->s, S("*")) ? 0 : atom(ns->s);
    return web_collection(w->w, WI_HTMLCollection, NODE, COLL_TAG_NS, a,
                          str_eq(w->a[1].s, S("*")) ? 0 : atom(w->a[1].s));
}

/**
 * Implement getElementsByClassName on the document or an element.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue by_class(WCall* w) {
    return web_collection(w->w, WI_HTMLCollection, NODE, COLL_CLASS, atom(w->a[0].s), 0);
}

WEB_OP(Document, getElementsByTagName) { return by_tag(w); }

WEB_OP(Element, getElementsByTagName) { return by_tag(w); }

WEB_OP(Document, getElementsByTagNameNS) { return by_tag_ns(w); }

WEB_OP(Element, getElementsByTagNameNS) { return by_tag_ns(w); }

WEB_OP(Document, getElementsByClassName) { return by_class(w); }

WEB_OP(Element, getElementsByClassName) { return by_class(w); }

WEB_OP(Document, getElementsByName) {
    return web_collection(w->w, WI_NodeList, NODE, COLL_NAME, atom(w->a[0].s), 0);
}

WEB_OP(NonElementParentNode, getElementById) {
    Atom a = w->a[0].s.n ? atom_find(w->a[0].s) : 0;
    if (!a)
        return JS_NULL;
    if (NODE->type == NODE_DOCUMENT)
        return web_wrap_node(w->w, (Node*)doc_by_id(DOC, a));
    for (Node* n = node_next(NODE, NODE); n; n = node_next(n, NODE))
        if (is_el(n) && ((Element*)n)->id == a)
            return web_wrap_node(w->w, n);
    return JS_NULL;
}
