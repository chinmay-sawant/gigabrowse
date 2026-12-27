#include "dom_int.h"

/**
 * Return the index of key's entry, or of the free entry where it belongs (linear probing).
 * @param m (const AtomMap*)
 * @param key (u32)
 * @return (u32)
 */
static u32 amap_slot(const AtomMap* m, u32 key) {
    u32 i = (key * 0x9E3779B1u) & (m->cap - 1);
    while (m->p[i].key && m->p[i].key != key)
        i = (i + 1) & (m->cap - 1);
    return i;
}

/**
 * Return the value of key or NULL; the pointer is valid until the next amap_put.
 * @param m (const AtomMap*)
 * @param key (u32)
 * @return (u64*)
 */
u64* amap_get(const AtomMap* m, u32 key) {
    if (!m->n)
        return NULL;
    struct AtomEnt* e = &m->p[amap_slot(m, key)];
    return e->key ? &e->val : NULL;
}

/**
 * Find or add key, a new value being 0; grows the table at three quarters full.
 * @param m (AtomMap*)
 * @param key (u32)
 * @return (u64*)
 */
u64* amap_put(AtomMap* m, u32 key) {
    if ((m->n + 1) * 4 > m->cap * 3) {
        AtomMap g = {.cap = m->cap ? m->cap * 2 : 16, .n = m->n};
        g.p       = xcalloc(g.cap, sizeof *g.p);
        for (u32 i = 0; i < m->cap; i++)
            if (m->p[i].key)
                g.p[amap_slot(&g, m->p[i].key)] = m->p[i];
        free(m->p);
        *m = g;
    }
    struct AtomEnt* e = &m->p[amap_slot(m, key)];
    if (!e->key) {
        e->key = key;
        m->n++;
    }
    return &e->val;
}

/**
 * Free the table and leave an empty, usable map.
 * @param m (AtomMap*)
 * @return (void)
 */
void amap_free(AtomMap* m) {
    free(m->p);
    *m = (AtomMap){0};
}

static const char* const ns_uris[] = {"",
                                      "http://www.w3.org/1999/xhtml",
                                      "http://www.w3.org/2000/svg",
                                      "http://www.w3.org/1998/Math/MathML",
                                      "http://www.w3.org/1999/xlink",
                                      "http://www.w3.org/XML/1998/namespace",
                                      "http://www.w3.org/2000/xmlns/",
                                      ""};

/**
 * Return the URI of a well-known namespace; empty for NS_NONE and NS_OTHER.
 * @param ns (Namespace)
 * @return (Str)
 */
Str ns_uri(Namespace ns) { return str_c(ns_uris[(unsigned)ns < NS_OTHER ? ns : 0]); }

/**
 * Return the interned URI of a namespace; 0 for NS_NONE and NS_OTHER.
 * @param ns (Namespace)
 * @return (Atom)
 */
Atom ns_atom(Namespace ns) {
    static Atom a[NS_OTHER];
    if (ns <= NS_NONE || ns >= NS_OTHER)
        return 0;
    if (!a[ns])
        a[ns] = atom(ns_uri(ns));
    return a[ns];
}

/**
 * Map a namespace URI to its constant; NS_NONE when empty, NS_OTHER when not well-known.
 * @param uri (Atom)
 * @return (Namespace)
 */
Namespace ns_from_atom(Atom uri) {
    if (!uri || !atom_str(uri).n)
        return NS_NONE;
    for (Namespace i = NS_HTML; i < NS_OTHER; i++)
        if (ns_atom(i) == uri)
            return i;
    return NS_OTHER;
}

/**
 * Put a detached root at the front of its document's list of detached trees.
 * @param n (Node*)
 * @return (void)
 */
static void root_add(Node* n) {
    Document* d            = n->doc;
    node_hdr(n)->root.prev = NULL;
    node_hdr(n)->root.next = d->all;
    if (d->all)
        node_hdr(d->all)->root.prev = n;
    d->all = n;
}

/**
 * Take a detached root off its document's list and clear its private header.
 * @param n (Node*)
 * @return (void)
 */
void dom_forget_root(Node* n) {
    NodeHdr* h = node_hdr(n);
    if (h->root.prev)
        node_hdr(h->root.prev)->root.next = h->root.next;
    else
        n->doc->all = h->root.next;
    if (h->root.next)
        node_hdr(h->root.next)->root.prev = h->root.prev;
    *h = (NodeHdr){0};
}

/**
 * Allocate a zeroed node of size bytes behind its NodeHdr; the caller lists it as a root.
 * @param d (Document*)
 * @param size (size_t)
 * @param type (NodeType)
 * @return (Node*)
 */
static Node* node_alloc(Document* d, size_t size, NodeType type) {
    NodeHdr* h = xcalloc(1, sizeof(NodeHdr) + size);
    Node* n    = (Node*)(h + 1);
    n->type    = type;
    n->doc     = d;
    return n;
}

/**
 * Return a malloc'd, NUL-terminated copy of s.
 * @param s (Str)
 * @return (Str)
 */
static Str dup_str(Str s) { return (Str){str_dupz(s), s.n}; }

/**
 * Create a detached element; an HTML template also gets its contents fragment.
 * @param d (Document*)
 * @param ns (Namespace)
 * @param tag (Atom)
 * @return (Element*)
 */
Element* el_new(Document* d, Namespace ns, Atom tag) {
    Element* e   = (Element*)node_alloc(d, sizeof(ElementX), NODE_ELEMENT);
    e->tag       = tag;
    e->ns        = ns;
    e->n.defined = ns != NS_HTML || tag <= T_view || str_find_ch(atom_str(tag), '-') < 0;
    root_add(&e->n);
    if (ns == NS_HTML && tag == T_template) {
        Fragment* f = (Fragment*)node_alloc(dom_template_doc(d), sizeof(Fragment), NODE_FRAGMENT);
        f->host     = e;
        e->content  = &f->n;
    }
    return e;
}

/**
 * Create a detached character data node whose struct has size bytes, with a copy of s.
 * @param d (Document*)
 * @param type (NodeType)
 * @param size (size_t)
 * @param s (Str)
 * @return (Node*)
 */
static Node* chars_new(Document* d, NodeType type, size_t size, Str s) {
    Text* t = (Text*)node_alloc(d, size, type);
    if (s.n)
        buf_put(&t->data, s.p, s.n);
    root_add(&t->n);
    return &t->n;
}

/**
 * Create a detached text node with a copy of s (WTF-8).
 * @param d (Document*)
 * @param s (Str)
 * @return (Node*)
 */
Node* text_new(Document* d, Str s) { return chars_new(d, NODE_TEXT, sizeof(TextX), s); }

/**
 * Create a detached comment with a copy of s.
 * @param d (Document*)
 * @param s (Str)
 * @return (Node*)
 */
Node* comment_new(Document* d, Str s) { return chars_new(d, NODE_COMMENT, sizeof(TextX), s); }

/**
 * Create a detached CDATA section with a copy of s.
 * @param d (Document*)
 * @param s (Str)
 * @return (Node*)
 */
Node* cdata_new(Document* d, Str s) { return chars_new(d, NODE_CDATA, sizeof(TextX), s); }

/**
 * ProcInstX has no room for TextX's cache, so text_len16 does not use it for PIs.
 * @param d (Document*)
 * @param target (Str)
 * @param s (Str)
 * @return (Node*)
 */
Node* pi_new(Document* d, Str target, Str s) {
    Node* n                = chars_new(d, NODE_PI, sizeof(ProcInstX), s);
    ((ProcInst*)n)->target = dup_str(target);
    return n;
}

/**
 * Create a detached doctype; the three strings are copied.
 * @param d (Document*)
 * @param name (Str)
 * @param pub (Str)
 * @param sys (Str)
 * @return (Node*)
 */
Node* doctype_new(Document* d, Str name, Str pub, Str sys) {
    Doctype* t   = (Doctype*)node_alloc(d, sizeof(Doctype), NODE_DOCTYPE);
    t->name      = dup_str(name);
    t->public_id = dup_str(pub);
    t->system_id = dup_str(sys);
    root_add(&t->n);
    return &t->n;
}

/**
 * Create an empty detached document fragment.
 * @param d (Document*)
 * @return (Node*)
 */
Node* fragment_new(Document* d) {
    Node* n = node_alloc(d, sizeof(Fragment), NODE_FRAGMENT);
    root_add(n);
    return n;
}

/**
 * Give host an empty shadow root and return it; NULL when it already has one.
 * @param host (Element*)
 * @param closed (bool)
 * @return (Node*)
 */
Node* shadow_attach(Element* host, bool closed) {
    if (host->shadow)
        return NULL;
    ShadowX* s            = (ShadowX*)node_alloc(host->n.doc, sizeof(ShadowX), NODE_FRAGMENT);
    s->s.host             = host;
    s->s.closed           = closed;
    s->s.n.is_shadow_root = s->s.n.in_shadow = 1;
    s->s.n.in_document                       = host->n.in_document;
    host->shadow                             = &s->s.n;
    host->n.doc->version++;
    if (host->n.in_document)
        dom_mark(&host->n, MARK_ALL);
    return host->shadow;
}

/**
 * The document's list of markers that have a parent, so that <template for> need not walk the tree.
 * @param n (Node*)
 * @param on (bool)
 * @return (void)
 */
void pi_track(Node* n, bool on) {
    ProcInstX* x = (ProcInstX*)n;
    DocumentX* d = docx(n->doc);
    if (on) {
        if (x->marker || (!str_eq(x->pi.target, S("marker")) && !str_eq(x->pi.target, S("start"))))
            return;
        vec_push(&d->markers, (Marker){n, 0});
        x->marker = (u32)d->markers.n;
    } else if (x->marker) {
        Marker last = vec_pop(&d->markers);
        if (last.n != n) {
            d->markers.p[x->marker - 1]  = last;
            ((ProcInstX*)last.n)->marker = x->marker;
        }
        x->marker = 0;
    }
}

static VEC(Node*) strays;
static void set_doc(Node* root, Document* d);

/**
 * Move adopted template contents out of a dying document, back to that of their template.
 * @param dying (const Document*)
 * @return (void)
 */
static void rehome_strays(const Document* dying) {
    for (size_t i = strays.n; i-- > 0;) {
        Node* n    = strays.p[i];
        Element* t = fragment_host(n);
        if (n->doc != dying || !t || t->n.doc == dying)
            continue;
        vec_remove(&strays, i);
        set_doc(n, dom_template_doc(t->n.doc));
    }
}

static Document* limbo;

/**
 * Empty a pinned node that is being freed and park it in the document of nobody.
 * @param n (Node*)
 * @return (void)
 */
static void to_limbo(Node* n) {
    if (!limbo)
        limbo = doc_new(true);
    n->doc    = limbo;
    n->parent = n->first = n->last = n->prev = n->next = NULL;
    n->in_document = n->in_shadow = 0;
    n->box                        = NULL;
    if (n->type == NODE_ELEMENT) {
        ElementX* x   = (ElementX*)n;
        bool on_stack = x->on_stack, in_formatting = x->in_formatting;
        *x = (ElementX){.e             = {.n = *n, .tag = x->e.tag, .ns = x->e.ns},
                        .on_stack      = on_stack,
                        .in_formatting = in_formatting};
        if (x->e.ns == NS_HTML && x->e.tag == T_template) {
            Fragment* f =
                (Fragment*)node_alloc(dom_template_doc(limbo), sizeof(Fragment), NODE_FRAGMENT);
            f->host      = &x->e;
            x->e.content = &f->n;
        }
    } else if (n->type == NODE_PI)
        ((ProcInst*)n)->target = (Str){0};
    else if (n->type == NODE_DOCTYPE) {
        Doctype* t = (Doctype*)n;
        t->name = t->public_id = t->system_id = (Str){0};
    } else if (n->type == NODE_FRAGMENT) {
        ((Fragment*)n)->host = NULL;
        n->is_shadow_root    = 0;
    }
    root_add(n);
}

/**
 * Release one unlinked node with all it owns; a pinned node goes to limbo instead.
 * @param n (Node*)
 * @return (void)
 */
static void node_free(Node* n) {
    DOM_NOTIFY(n->doc, node_freed, n);
    slots_node_freed(n);
    switch (n->type) {
    case NODE_ELEMENT: {
        Element* e = (Element*)n;
        if (e->data && e->data_free)
            e->data_free(e->data);
        for (size_t i = 0; i < e->attrs.n; i++)
            free((char*)e->attrs.p[i].value.p);
        vec_free(&e->attrs);
        free(e->classes);
        free(((ElementX*)e)->manual);
        break;
    }
    case NODE_PI:
        pi_track(n, false);
        free((char*)((ProcInst*)n)->target.p);
    case NODE_TEXT:
    case NODE_CDATA:
    case NODE_COMMENT:
        buf_free(&((Text*)n)->data);
        break;
    case NODE_DOCTYPE: {
        Doctype* t = (Doctype*)n;
        free((char*)t->name.p);
        free((char*)t->public_id.p);
        free((char*)t->system_id.p);
        break;
    }
    case NODE_FRAGMENT:
        for (size_t i = strays.n; i-- > 0;)
            if (strays.p[i] == n)
                vec_remove(&strays, i);
        if (n->is_shadow_root) {
            amap_free(&((ShadowX*)n)->by_name);
            vec_free(&((ShadowX*)n)->slots);
        }
        break;
    }
    if (n->pins)
        to_limbo(n);
    else
        free(node_hdr(n));
}

/**
 * Children first, without recursion. Shadow trees and template contents wait on a list.
 * @param root (Node*)
 * @param free_root (bool)
 * @return (size_t)
 */
static size_t free_subtrees(Node* root, bool free_root) {
    VEC(Node*) work = {0};
    vec_push(&work, root);
    size_t count = 0;
    while (work.n) {
        Node *r = vec_pop(&work), *n = r;
        for (;;) {
            while (n->first)
                n = n->first;
            if (n == r && r == root && !free_root)
                break;
            Node *up = n->parent, *next = n->next;
            bool is_root = n == r;
            if (!is_root) {
                up->first = next;
                if (!next)
                    up->last = NULL;
                else
                    next->prev = NULL;
            }
            if (n->type == NODE_ELEMENT) {
                Element* e = (Element*)n;
                if (e->shadow)
                    vec_push(&work, e->shadow);
                if (e->content)
                    vec_push(&work, e->content);
            }
            node_free(n);
            count++;
            if (is_root)
                break;
            n = next ? next : up;
        }
    }
    vec_free(&work);
    return count;
}

/**
 * Free a detached tree with its shadow trees and template contents, pinned nodes excepted.
 * @param root (Node*)
 * @return (void)
 */
void dom_free_tree(Node* root) {
    dom_forget_root(root);
    free_subtrees(root, true);
}

/**
 * Create an empty document with URL about:blank and encoding UTF-8; free it with doc_free.
 * @param is_html (bool)
 * @return (Document*)
 */
Document* doc_new(bool is_html) {
    static _Atomic u32 made;
    dom_init();
    Document* d      = xcalloc(1, sizeof(DocumentX));
    d->version       = (u64)++made << 32;
    d->n.type        = NODE_DOCUMENT;
    d->n.doc         = d;
    d->n.in_document = 1;
    d->is_html       = is_html;
    d->url           = dup_str(S("about:blank"));
    d->base_url      = dup_str(S("about:blank"));
    d->encoding      = dup_str(S("UTF-8"));
    d->content_type  = dup_str(is_html ? S("text/html") : S("application/xml"));
    return d;
}

/**
 * Return the inert document that owns d's template contents, made on first use.
 * @param d (Document*)
 * @return (Document*)
 */
Document* dom_template_doc(Document* d) {
    if (d->template_owner)
        return d;
    if (!d->template_doc) {
        d->template_doc                 = doc_new(d->is_html);
        d->template_doc->template_owner = d;
    }
    return d->template_doc;
}

/**
 * Free the tree of d and all its detached trees, but not the document.
 * @param d (Document*)
 * @return (void)
 */
static void doc_free_nodes(Document* d) {
    free_subtrees(&d->n, false);
    while (d->all)
        dom_free_tree(d->all);
}

/**
 * Free a document with every node it owns and its template document; NULL is allowed.
 * @param d (Document*)
 * @return (void)
 */
void doc_free(Document* d) {
    if (!d)
        return;
    if (strays.n)
        rehome_strays(d);
    doc_set_transition(d, NULL);
    doc_free_nodes(d);
    if (d->template_doc) {
        d->template_doc->template_owner = d;
        doc_free(d->template_doc);
    }
    free((char*)d->url.p);
    free((char*)d->base_url.p);
    free((char*)d->encoding.p);
    free((char*)d->content_type.p);
    free(d->transition_types);
    map_free(&d->ids);
    vec_free(&d->observers);
    amap_free(&docx(d)->id_count);
    vec_free(&docx(d)->markers);
    free(d);
    if (limbo && limbo->all && d != limbo->template_doc)
        dom_collect_detached(limbo);
}

/**
 * Register an observer; it is copied and called for the template document too.
 * @param d (Document*)
 * @param o (DomObserver)
 * @return (void)
 */
void doc_observe(Document* d, DomObserver o) { vec_push(&d->observers, o); }

/**
 * Remove every observer that was registered with this ud.
 * @param d (Document*)
 * @param ud (void*)
 * @return (void)
 */
void doc_unobserve(Document* d, void* ud) {
    for (size_t i = d->observers.n; i-- > 0;)
        if (d->observers.p[i].ud == ud)
            vec_remove(&d->observers, i);
}

/**
 * Free the detached trees of d in which no node is pinned; return the number of nodes freed.
 * @param d (Document*)
 * @return (size_t)
 */
size_t dom_collect_detached(Document* d) {
    size_t freed = 0;
    for (Node *r = d->all, *next; r; r = next) {
        next    = node_hdr(r)->root.next;
        Node* n = r;
        while (n && !n->pins)
            n = dom_walk(n, r, true);
        if (n)
            continue;
        dom_forget_root(r);
        freed += free_subtrees(r, true);
    }
    return d->template_doc ? freed + dom_collect_detached(d->template_doc) : freed;
}

/**
 * Return the root element, or NULL.
 * @param d (Document*)
 * @return (Element*)
 */
Element* doc_element(Document* d) { return el_first_child(&d->n); }

/**
 * Return the first child of the root html element that is an a or a b, or NULL.
 * @param d (Document*)
 * @param a (Atom)
 * @param b (Atom)
 * @return (Element*)
 */
static Element* html_child(Document* d, Atom a, Atom b) {
    Element* h = doc_element(d);
    if (!h || !el_is(&h->n, T_html))
        return NULL;
    for (Node* c = h->n.first; c; c = c->next)
        if (el_is(c, a) || el_is(c, b))
            return (Element*)c;
    return NULL;
}

/**
 * Return the first head child of the root html element, or NULL.
 * @param d (Document*)
 * @return (Element*)
 */
Element* doc_head(Document* d) { return html_child(d, T_head, T_head); }

/**
 * Return the first body or frameset child of the root html element, or NULL.
 * @param d (Document*)
 * @return (Element*)
 */
Element* doc_body(Document* d) { return html_child(d, T_body, T_frameset); }

/**
 * Count one more connected element with this id and keep the id map right or unset.
 * @param d (Document*)
 * @param id (Atom)
 * @param e (Element*)
 * @return (void)
 */
void dom_id_add(Document* d, Atom id, Element* e) {
    u64* count = amap_put(&docx(d)->id_count, id);
    if (++*count == 1) {
        map_set(&d->ids, atom_str(id), e);
        return;
    }
    const Node* n = &e->n;
    if (!n->first)
        for (int i = 0; i < 64 && n && !n->next; i++)
            n = n->parent;
    if (n)
        map_del(&d->ids, atom_str(id));
}

/**
 * Count one element less with this id and drop the map entry when it pointed to e.
 * @param d (Document*)
 * @param id (Atom)
 * @param e (Element*)
 * @return (void)
 */
void dom_id_remove(Document* d, Atom id, Element* e) {
    u64* count = amap_get(&docx(d)->id_count, id);
    if (!count || !*count)
        return;
    if (--*count == 0 || map_get(&d->ids, atom_str(id)) == e)
        map_del(&d->ids, atom_str(id));
}

/**
 * Return the first element in tree order with this id, shadow trees excluded, or NULL.
 * @param d (Document*)
 * @param id (Atom)
 * @return (Element*)
 */
Element* doc_by_id(Document* d, Atom id) {
    if (!id)
        return NULL;
    Element* e = map_get(&d->ids, atom_str(id));
    if (e)
        return e;
    u64* count = amap_get(&docx(d)->id_count, id);
    if (!count || !*count)
        return NULL;
    for (Node* n = d->n.first; n; n = node_next(n, &d->n))
        if (n->type == NODE_ELEMENT && ((Element*)n)->id == id) {
            map_set(&d->ids, atom_str(id), n);
            return (Element*)n;
        }
    return NULL;
}

/**
 * Return how many elements of the document tree have this id; 0 for id 0.
 * @param d (Document*)
 * @param id (Atom)
 * @return (u64)
 */
u64 doc_id_count(Document* d, Atom id) {
    const u64* n = id ? amap_get(&docx(d)->id_count, id) : NULL;
    return n ? *n : 0;
}

/**
 * Return the node after n's subtree in preorder within root, or NULL.
 * @param n (Node*)
 * @param root (const Node*)
 * @return (Node*)
 */
Node* node_next_skip(Node* n, const Node* root) {
    for (; n && n != root; n = n->parent)
        if (n->next)
            return n->next;
    return NULL;
}

/**
 * Return the node after n in preorder within root's subtree, or NULL at the end.
 * @param n (Node*)
 * @param root (const Node*)
 * @return (Node*)
 */
Node* node_next(Node* n, const Node* root) { return n->first ? n->first : node_next_skip(n, root); }

/**
 * Return the node before n in preorder; NULL when n is root.
 * @param n (Node*)
 * @param root (const Node*)
 * @return (Node*)
 */
Node* node_prev(Node* n, const Node* root) {
    if (n == root)
        return NULL;
    if (!n->prev)
        return n->parent;
    for (n = n->prev; n->last;)
        n = n->last;
    return n;
}

/**
 * Step in preorder through shadow trees and, if asked, template contents; NULL at the end.
 * @param n (Node*)
 * @param root (const Node*)
 * @param contents (bool)
 * @return (Node*)
 */
Node* dom_walk(Node* n, const Node* root, bool contents) {
    if (n->type == NODE_ELEMENT) {
        Element* e = (Element*)n;
        if (e->shadow)
            return e->shadow;
        if (contents && e->content)
            return e->content;
    }
    if (n->first)
        return n->first;
    while (n != root) {
        if (n->next)
            return n->next;
        if (n->parent) {
            n = n->parent;
            continue;
        }
        Element* h = fragment_host(n);
        if (!h)
            return NULL;
        if (contents && n == h->shadow && h->content)
            return h->content;
        if (h->n.first)
            return h->n.first;
        n = &h->n;
    }
    return NULL;
}

/**
 * Step in preorder through shadow trees and, if asked, template contents; NULL at the end.
 * @param n (Node*)
 * @param root (const Node*)
 * @param contents (bool)
 * @return (Node*)
 */
Node* node_walk(Node* n, const Node* root, bool contents) { return dom_walk(n, root, contents); }

/**
 * Return the host of a shadow root or the template of a contents fragment, else NULL.
 * @param n (const Node*)
 * @return (Element*)
 */
Element* node_host(const Node* n) { return fragment_host(n); }

/**
 * Return the detached root after prev, or the first one for NULL; NULL at the end.
 * @param d (Document*)
 * @param prev (const Node*)
 * @return (Node*)
 */
Node* doc_next_detached(Document* d, const Node* prev) {
    return prev ? node_hdr(prev)->root.next : d->all;
}

/**
 * Return the topmost ancestor of n within its own tree; a shadow root counts as a root.
 * @param n (Node*)
 * @return (Node*)
 */
Node* node_root(Node* n) {
    if (n->in_document && !n->in_shadow)
        return &n->doc->n;
    while (n->parent)
        n = n->parent;
    return n;
}

/**
 * Return the shadow-including root of n.
 * @param n (Node*)
 * @return (Node*)
 */
Node* node_root_composed(Node* n) {
    for (;;) {
        n = node_root(n);
        if (!n->is_shadow_root)
            return n;
        n = &((ShadowRoot*)n)->host->n;
    }
}

/**
 * Tell whether a is b or an ancestor of b; shadow boundaries are not crossed.
 * @param a (const Node*)
 * @param b (const Node*)
 * @return (bool)
 */
bool node_contains(const Node* a, const Node* b) {
    for (; b; b = b->parent)
        if (a == b)
            return true;
    return false;
}

/**
 * Count the siblings before n.
 * @param n (const Node*)
 * @return (u32)
 */
u32 node_index(const Node* n) {
    u32 i = 0;
    while ((n = n->prev))
        i++;
    return i;
}

/**
 * Return the first child that is an element, or NULL.
 * @param n (const Node*)
 * @return (Element*)
 */
Element* el_first_child(const Node* n) {
    Node* c = n->first;
    while (c && c->type != NODE_ELEMENT)
        c = c->next;
    return (Element*)c;
}

/**
 * Return the next sibling that is an element, or NULL.
 * @param e (const Element*)
 * @return (Element*)
 */
Element* el_next_sibling(const Element* e) {
    Node* c = e->n.next;
    while (c && c->type != NODE_ELEMENT)
        c = c->next;
    return (Element*)c;
}

/**
 * Return the previous sibling that is an element, or NULL.
 * @param e (const Element*)
 * @return (Element*)
 */
Element* el_prev_sibling(const Element* e) {
    Node* c = e->n.prev;
    while (c && c->type != NODE_ELEMENT)
        c = c->prev;
    return (Element*)c;
}

/**
 * Set the node's own dirty bits for the given MARK_* flags.
 * @param n (Node*)
 * @param bits (unsigned)
 * @return (void)
 */
static void mark_self(Node* n, unsigned bits) {
    if (bits & MARK_STYLE)
        n->dirty_style = 1;
    if (bits & MARK_LAYOUT)
        n->dirty_layout = 1;
    if (bits & MARK_TREE)
        n->dirty_tree = 1;
}

/**
 * A set child bit implies the same bit on every ancestor, so the climb can stop early.
 * @param n (Node*)
 * @param bits (unsigned)
 * @return (bool)
 */
static bool mark_child(Node* n, unsigned bits) {
    unsigned have = (n->dirty_child_style ? MARK_STYLE : 0) |
                    (n->dirty_child_layout ? MARK_LAYOUT : 0) |
                    (n->dirty_child_tree ? MARK_TREE : 0);
    if ((have & bits) == bits)
        return false;
    if (bits & MARK_STYLE)
        n->dirty_child_style = 1;
    if (bits & MARK_LAYOUT)
        n->dirty_child_layout = 1;
    if (bits & MARK_TREE)
        n->dirty_child_tree = 1;
    return true;
}

/**
 * Set MARK_* bits on a connected node and the child bits up its flat tree ancestors.
 * @param n (Node*)
 * @param bits (unsigned)
 * @return (void)
 */
void dom_mark(Node* n, unsigned bits) {
    if (!n->in_document)
        return;
    mark_self(n, bits);
    if (n->is_shadow_root)
        mark_self(&((ShadowRoot*)n)->host->n, bits & (MARK_LAYOUT | MARK_TREE));
    for (;;) {
        Node* p = n->parent;
        if (!p)
            p = n->is_shadow_root ? &((ShadowRoot*)n)->host->n : NULL;
        else if (p->type == NODE_ELEMENT && ((Element*)p)->shadow) {
            Element* slot = slot_assigned(n);
            if (slot)
                p = &slot->n;
        }
        if (p && p->is_shadow_root)
            p = &((ShadowRoot*)p)->host->n;
        if (!p || !mark_child(p, bits))
            return;
        n = p;
    }
}

/**
 * Set the tree pointers only, putting child in front of before or last when that is NULL.
 * @param parent (Node*)
 * @param child (Node*)
 * @param before (Node*)
 * @return (void)
 */
void dom_link(Node* parent, Node* child, Node* before) {
    child->parent = parent;
    child->next   = before;
    child->prev   = before ? before->prev : parent->last;
    if (child->prev)
        child->prev->next = child;
    else
        parent->first = child;
    if (before)
        before->prev = child;
    else
        parent->last = child;
    if (child->type == NODE_PI)
        pi_track(child, true);
}

/**
 * Append a detached node of the same document, without notifications or invalidation.
 * @param parent (Node*)
 * @param child (Node*)
 * @return (void)
 */
void dom_append_raw(Node* parent, Node* child) {
    dom_forget_root(child);
    dom_link(parent, child, NULL);
}

/**
 * Move a tree with its shadow trees and template contents to another document.
 * @param root (Node*)
 * @param d (Document*)
 * @return (void)
 */
static void set_doc(Node* root, Document* d) {
    struct {
        Node* root;
        Document* d;
    } it = {root, d};

    VEC(Node*) contents  = {0};
    const Document *from = root->doc->template_owner ? root->doc->template_owner : root->doc,
                   *to   = d->template_owner ? d->template_owner : d;
    bool leaves          = from != to;
    for (;;) {
        for (Node* n = it.root; n; n = dom_walk(n, it.root, false)) {
            bool marker = n->type == NODE_PI && ((ProcInstX*)n)->marker;
            if (marker)
                pi_track(n, false);
            if (leaves)
                DOM_NOTIFY(n->doc, moved_out, n);
            n->doc = it.d;
            if (marker)
                pi_track(n, true);
            if (n->type == NODE_ELEMENT && ((Element*)n)->content)
                vec_push(&contents, ((Element*)n)->content);
        }
        if (!contents.n)
            break;
        it.root = vec_pop(&contents);
        it.d    = dom_template_doc(d);
    }
    vec_free(&contents);
}

/**
 * Remove n from its parent and move it to document d (DOM "adopt"); no-op for a document.
 * @param n (Node*)
 * @param d (Document*)
 * @return (void)
 */
void node_adopt(Node* n, Document* d) {
    if (n->type == NODE_DOCUMENT)
        return;
    node_remove(n);
    if (n->doc == d)
        return;
    bool listed = !fragment_host(n);
    if (listed)
        dom_forget_root(n);
    else if (!n->is_shadow_root)
        vec_push(&strays, n);
    set_doc(n, d);
    for (Node* c = n; c; c = dom_walk(c, n, false))
        if (c->already_started)
            c->emigrated = 1;
    if (listed)
        root_add(n);
}

/**
 * Set the connected and shadow flags of a subtree and update ids, dirty bits and slots.
 * @param root (Node*)
 * @param conn (bool)
 * @param shadow (bool)
 * @return (void)
 */
static void connect(Node* root, bool conn, bool shadow) {
    bool was_shadow = root->in_shadow, has_slot = false;
    if (was_shadow != shadow)
        for (Node* n = root; n; n = node_next(n, root)) {
            n->in_shadow = shadow;
            has_slot |= el_is(n, T_slot);
        }
    if (conn || root->in_document)
        for (Node* n = root; n; n = dom_walk(n, root, false)) {
            bool was       = n->in_document;
            n->in_document = conn;
            if (conn) {
                mark_self(n, MARK_ALL);
                if (n->first || (n->type == NODE_ELEMENT && ((Element*)n)->shadow))
                    mark_child(n, MARK_ALL);
            }
            if (n->type == NODE_ELEMENT && ((Element*)n)->id && was != conn) {
                bool light = conn ? !n->in_shadow : !(n->in_shadow || was_shadow);
                if (light) {
                    if (conn)
                        dom_id_add(n->doc, ((Element*)n)->id, (Element*)n);
                    else
                        dom_id_remove(n->doc, ((Element*)n)->id, (Element*)n);
                }
            }
        }
    if (has_slot && shadow)
        slots_changed((ShadowX*)node_root(root));
}

/**
 * Insert child, or the children of a fragment, before `before`; no validity check is made.
 * @param parent (Node*)
 * @param child (Node*)
 * @param before (Node*)
 * @return (void)
 */
void node_insert(Node* parent, Node* child, Node* before) {
    if (child->type == NODE_FRAGMENT) {
        for (Node* c; (c = child->first);)
            node_insert(parent, c, before);
        return;
    }
    if (before == child)
        before = child->next;
    node_remove(child);
    dom_forget_root(child);
    if (child->doc != parent->doc)
        set_doc(child, parent->doc);
    dom_link(parent, child, before);
    if (parent->in_document || parent->in_shadow != child->in_shadow)
        connect(child, parent->in_document, parent->in_shadow);
    if (parent->type == NODE_ELEMENT && ((Element*)parent)->shadow)
        slots_child_inserted((Element*)parent, child);
    if (child->in_shadow && el_is(parent, T_slot))
        slots_fallback_changed((Element*)parent);
    if (parent->in_document)
        dom_mark(child, MARK_ALL);
    parent->doc->version++;
    DOM_NOTIFY(parent->doc, inserted, child);
}

/**
 * Take n out of its parent and list it as a detached tree; no-op without a parent.
 * @param n (Node*)
 * @return (void)
 */
void node_remove(Node* n) {
    Node *p = n->parent, *prev = n->prev, *next = n->next;
    if (!p)
        return;
    if (UNLIKELY(n->doc->transition != NULL) && n->doc->transition->n.parent == n)
        doc_set_transition(n->doc, NULL);
    Element* host   = p->type == NODE_ELEMENT && ((Element*)p)->shadow ? (Element*)p : NULL;
    Element* slot   = host ? slot_assigned(n) : NULL;
    ShadowX* shadow = NULL;
    if (n->in_shadow) {
        for (Node* c = n; c && !shadow; c = node_next(c, n))
            if (el_is(c, T_slot))
                shadow = (ShadowX*)node_root(n);
    }
    if (prev)
        prev->next = next;
    else
        p->first = next;
    if (next)
        next->prev = prev;
    else
        p->last = prev;
    n->parent = n->prev = n->next = NULL;
    if (n->type == NODE_PI)
        pi_track(n, false);
    root_add(n);
    if (n->in_document || n->in_shadow)
        connect(n, false, false);
    if (shadow && shadow->s.n.is_shadow_root)
        slots_changed(shadow);
    if (host)
        slots_child_removed(host, slot);
    if (p->in_shadow && el_is(p, T_slot))
        slots_fallback_changed((Element*)p);
    dom_mark(p, MARK_TREE | MARK_LAYOUT);
    p->doc->version++;
    DOM_NOTIFY(p->doc, removed, n, p, prev, next);
}

/**
 * Hang the pictures of a view transition under the root element, or take them out again.
 * @param d (Document*)
 * @param e (Element*) a detached tree, or NULL
 * @return (void)
 */
void doc_set_transition(Document* d, Element* e) {
    Element *was = d->transition, *root = doc_element(d);
    d->transition = NULL;
    if (was) {
        Node* p       = was->n.parent;
        was->n.parent = NULL;
        root_add(&was->n);
        for (Node* n = &was->n; n; n = node_next(n, &was->n))
            n->in_document = false;
        dom_mark(p, MARK_TREE | MARK_LAYOUT);
    }
    if (!e || !root)
        return;
    dom_forget_root(&e->n);
    e->n.parent   = &root->n;
    d->transition = e;
    for (Node* n = &e->n; n; n = node_next(n, &e->n)) {
        n->in_document = true;
        mark_self(n, MARK_ALL);
        mark_child(n, MARK_ALL);
    }
    dom_mark(&e->n, MARK_ALL);
}
