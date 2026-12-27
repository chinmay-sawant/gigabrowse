#include "dom_int.h"

/**
 * Tell whether a is a host-including inclusive ancestor of n.
 * @param a (const Node*)
 * @param n (const Node*)
 * @return (bool)
 */
static bool host_including_contains(const Node* a, const Node* n) {
    if (!a->first && (a->type != NODE_ELEMENT ||
                      (!((const Element*)a)->shadow && !((const Element*)a)->content)))
        return a == n;
    while (n) {
        if (n == a)
            return true;
        const Element* h = n->parent ? NULL : fragment_host(n);
        n                = n->parent ? n->parent : h ? &h->n : NULL;
    }
    return false;
}

/**
 * Return the first child of p with type t other than except, or NULL.
 * @param p (const Node*)
 * @param t (NodeType)
 * @param except (const Node*)
 * @return (const Node*)
 */
static const Node* child_of_type(const Node* p, NodeType t, const Node* except) {
    for (const Node* c = p->first; c; c = c->next)
        if (c->type == t && c != except)
            return c;
    return NULL;
}

/**
 * Check the rules for children of a document: one element, one doctype before it, no text.
 * @param doc (Node*)
 * @param node (const Node*)
 * @param child (const Node*)
 * @param replacing (const Node*)
 * @return (bool)
 */
static bool document_can_insert(Node* doc, const Node* node, const Node* child,
                                const Node* replacing) {
    if (node->type == NODE_TEXT || node->type == NODE_CDATA)
        return false;
    if (node->type == NODE_COMMENT || node->type == NODE_PI)
        return true;
    if (node->type == NODE_DOCTYPE) {
        if (child_of_type(doc, NODE_DOCTYPE, replacing))
            return false;
        if (child) {
            for (const Node* c = child->prev; c; c = c->prev)
                if (c->type == NODE_ELEMENT)
                    return false;
        } else if (child_of_type(doc, NODE_ELEMENT, NULL))
            return false;
        return true;
    }
    if (node->type == NODE_FRAGMENT) {
        int elements = 0;
        for (const Node* c = node->first; c; c = c->next) {
            if (c->type == NODE_TEXT || c->type == NODE_CDATA)
                return false;
            elements += c->type == NODE_ELEMENT;
        }
        if (elements > 1)
            return false;
        if (!elements)
            return true;
    }
    if (child_of_type(doc, NODE_ELEMENT, replacing))
        return false;
    if (child) {
        if (child->type == NODE_DOCTYPE && child != replacing)
            return false;
        for (const Node* c = child->next; c; c = c->next)
            if (c->type == NODE_DOCTYPE)
                return false;
    }
    return true;
}

/**
 * Check DOM pre-insertion validity; return NULL if allowed, else the DOMException name.
 * @param parent (Node*)
 * @param node (Node*)
 * @param before (Node*)
 * @param replacing (Node*)
 * @return (const char*)
 */
const char* node_can_insert(Node* parent, Node* node, Node* before, Node* replacing) {
    static const char* const hierarchy = "HierarchyRequestError";
    const Node* child                  = replacing ? replacing : before;
    if (parent->type != NODE_DOCUMENT && parent->type != NODE_FRAGMENT &&
        parent->type != NODE_ELEMENT)
        return hierarchy;
    if (host_including_contains(node, parent))
        return hierarchy;
    if (child && child->parent != parent)
        return "NotFoundError";
    if (node->type == NODE_DOCUMENT || node->type == NODE_ATTR)
        return hierarchy;
    if (parent->type != NODE_DOCUMENT)
        return node->type == NODE_DOCTYPE ? hierarchy : NULL;
    return document_can_insert(parent, node, child, replacing) ? NULL : hierarchy;
}

/**
 * Return a malloc'd, NUL-terminated copy of s.
 * @param s (Str)
 * @return (Str)
 */
static Str dup_str(Str s) { return (Str){str_dupz(s), s.n}; }

/**
 * Free *dst and replace it by a copy of src.
 * @param dst (Str*)
 * @param src (Str)
 * @return (void)
 */
static void set_str(Str* dst, Str src) {
    free((char*)dst->p);
    *dst = dup_str(src);
}

/**
 * Copy a single node into document d without its children; a document copies itself.
 * @param n (const Node*)
 * @param d (Document*)
 * @return (Node*)
 */
static Node* clone_one(const Node* n, Document* d) {
    switch (n->type) {
    case NODE_ELEMENT: {
        const Element* e     = (const Element*)n;
        Element* c           = el_new(d, e->ns, e->tag);
        c->prefix            = e->prefix;
        c->ns_other          = e->ns_other;
        c->n.already_started = n->already_started;
        c->state             = e->state & (EL_CHECKED | EL_INDETERMINATE | EL_STYLE_SET);
        vec_reserve(&c->attrs, e->attrs.n);
        for (size_t i = 0; i < e->attrs.n; i++) {
            const Attr* a = &e->attrs.p[i];
            el_attr_append(c, a->name, a->local, a->prefix, a->ns_uri, a->value);
        }
        return &c->n;
    }
    case NODE_TEXT:
        return text_new(d, buf_str(&((const Text*)n)->data));
    case NODE_CDATA:
        return cdata_new(d, buf_str(&((const Text*)n)->data));
    case NODE_COMMENT:
        return comment_new(d, buf_str(&((const Text*)n)->data));
    case NODE_PI:
        return pi_new(d, ((const ProcInst*)n)->target, buf_str(&((const Text*)n)->data));
    case NODE_DOCTYPE: {
        const Doctype* t = (const Doctype*)n;
        return doctype_new(d, t->name, t->public_id, t->system_id);
    }
    case NODE_DOCUMENT: {
        const Document* o        = (const Document*)n;
        Document* c              = doc_new(o->is_html);
        c->is_xhtml              = o->is_xhtml;
        c->quirks                = o->quirks;
        c->no_declarative_shadow = o->no_declarative_shadow;
        set_str(&c->url, o->url);
        set_str(&c->base_url, o->base_url);
        set_str(&c->encoding, o->encoding);
        set_str(&c->content_type, o->content_type);
        return &c->n;
    }
    default:
        return fragment_new(d);
    }
}

typedef struct CloneJob {
    const Node* from;
    Node* to;
} CloneJob;

/**
 * Copy n (and its descendants if deep) into d, detached; clonable shadow roots come along.
 * @param n (Node*)
 * @param d (Document*)
 * @param deep (bool)
 * @return (Node*)
 */
Node* node_clone(Node* n, Document* d, bool deep) {
    Node* copy = clone_one(n, d);
    if (copy->type == NODE_DOCUMENT)
        d = (Document*)copy;
    VEC(CloneJob) work = {0};

    bool live = copy->type == NODE_DOCUMENT;
    vec_push(&work, (CloneJob){n, copy});
    while (work.n) {
        CloneJob j    = vec_pop(&work);
        const Node* s = j.from;
        Node* t       = j.to;
        for (;;) {
            if (s->type == NODE_ELEMENT) {
                const Element* se = (const Element*)s;
                Element* te       = (Element*)t;
                if (se->content && deep)
                    vec_push(&work, (CloneJob){se->content, te->content});
                const ShadowRoot* sr = (const ShadowRoot*)se->shadow;
                if (sr && sr->clonable) {
                    ShadowRoot* tr      = (ShadowRoot*)shadow_attach(te, sr->closed);
                    tr->delegates_focus = sr->delegates_focus;
                    tr->serializable    = sr->serializable;
                    tr->manual_slots    = sr->manual_slots;
                    tr->clonable        = true;
                    tr->declarative     = sr->declarative;
                    vec_push(&work, (CloneJob){se->shadow, &tr->n});
                }
            }
            bool down = s->first && (deep || s != n);
            while (!down && s != j.from && !s->next) {
                s = s->parent;
                t = t->parent;
            }
            if (!down && s == j.from)
                break;
            const Node* next = down ? s->first : s->next;
            Node* parent     = down ? t : t->parent;
            Node* c          = clone_one(next, parent->doc);
            if (live || parent->in_shadow ||
                (parent->type == NODE_ELEMENT && ((Element*)parent)->shadow))
                node_insert(parent, c, NULL);
            else
                dom_append_raw(parent, c);
            s = next;
            t = c;
        }
    }
    vec_free(&work);
    return copy;
}

/**
 * Join adjacent text nodes under root and remove empty ones, notifying at each step.
 * @param root (Node*)
 * @return (void)
 */
void node_normalize(Node* root) {
    for (Node *n = node_next(root, root), *next; n; n = next) {
        next = node_next(n, root);
        if (n->type != NODE_TEXT)
            continue;
        Text* t = (Text*)n;
        if (!t->data.n) {
            node_remove(n);
            continue;
        }
        while (n->next && n->next->type == NODE_TEXT) {
            Text* c = (Text*)n->next;
            if (c->data.n) {
                size_t at = text_len16(t);
                text_replace(t, at, 0, buf_str(&c->data));
                DOM_NOTIFY(n->doc, text_moved, c, 0, t, (u32)at);
            }
            node_remove(&c->n);
        }
        next = node_next(n, root);
    }
}

/**
 * Compare namespace, local name and value of two attributes.
 * @param a (const Attr*)
 * @param b (const Attr*)
 * @return (bool)
 */
static bool attr_equal(const Attr* a, const Attr* b) {
    return a->local == b->local && a->ns_uri == b->ns_uri && str_eq(a->value, b->value);
}

/**
 * Compare two nodes without their children; the order of attributes does not matter.
 * @param a (const Node*)
 * @param b (const Node*)
 * @return (bool)
 */
static bool one_equal(const Node* a, const Node* b) {
    if (a->type != b->type || a->is_shadow_root != b->is_shadow_root)
        return false;
    switch (a->type) {
    case NODE_ELEMENT: {
        const Element *x = (const Element*)a, *y = (const Element*)b;
        if (x->tag != y->tag || x->ns != y->ns || x->ns_other != y->ns_other ||
            x->prefix != y->prefix || x->attrs.n != y->attrs.n)
            return false;
        for (size_t i = 0; i < x->attrs.n; i++) {
            if (attr_equal(&x->attrs.p[i], &y->attrs.p[i]))
                continue;
            const Attr* o = el_attr_ns(y, x->attrs.p[i].ns_uri, x->attrs.p[i].local);
            if (!o || !str_eq(o->value, x->attrs.p[i].value))
                return false;
        }
        return true;
    }
    case NODE_PI:
        if (!str_eq(((const ProcInst*)a)->target, ((const ProcInst*)b)->target))
            return false;
    case NODE_TEXT:
    case NODE_CDATA:
    case NODE_COMMENT:
        return str_eq(buf_str(&((const Text*)a)->data), buf_str(&((const Text*)b)->data));
    case NODE_DOCTYPE: {
        const Doctype *x = (const Doctype*)a, *y = (const Doctype*)b;
        return str_eq(x->name, y->name) && str_eq(x->public_id, y->public_id) &&
               str_eq(x->system_id, y->system_id);
    }
    }
    return true;
}

/**
 * Tell whether two trees are equal as in DOM isEqualNode; two NULLs are equal.
 * @param a (const Node*)
 * @param b (const Node*)
 * @return (bool)
 */
bool node_is_equal(const Node* a, const Node* b) {
    if (a == b)
        return true;
    if (!a || !b)
        return false;
    const Node *x = a, *y = b;
    for (;;) {
        if (!one_equal(x, y) || !x->first != !y->first)
            return false;
        if (x->first) {
            x = x->first;
            y = y->first;
            continue;
        }
        while (x != a) {
            if (!x->next != !y->next)
                return false;
            if (x->next)
                break;
            x = x->parent;
            y = y->parent;
        }
        if (x == a)
            return true;
        x = x->next;
        y = y->next;
    }
}

/**
 * Return the DOCUMENT_POSITION_* bits of a.compareDocumentPosition(b).
 * @param a (const Node*)
 * @param b (const Node*)
 * @return (u32)
 */
u32 node_compare_position(const Node* a, const Node* b) {
    enum {
        DISCONNECTED = 1,
        PRECEDING    = 2,
        FOLLOWING    = 4,
        CONTAINS     = 8,
        CONTAINED_BY = 16,
        IMPL         = 32
    };

    if (a == b)
        return 0;
    size_t da = 0, db = 0;
    const Node *x, *y;
    for (x = a; x->parent; x = x->parent)
        da++;
    for (y = b; y->parent; y = y->parent)
        db++;
    if (x != y)
        return DISCONNECTED | IMPL | ((uintptr_t)x < (uintptr_t)y ? FOLLOWING : PRECEDING);
    x = a;
    y = b;
    while (da > db) {
        x = x->parent;
        da--;
    }
    while (db > da) {
        y = y->parent;
        db--;
    }
    if (x == y)
        return x == b ? CONTAINS | PRECEDING : CONTAINED_BY | FOLLOWING;
    while (x->parent != y->parent) {
        x = x->parent;
        y = y->parent;
    }
    for (const Node *p = x, *q = y;;) {
        p = p->next;
        q = q->next;
        if (p == y || !q)
            return FOLLOWING;
        if (q == x || !p)
            return PRECEDING;
    }
}

/**
 * Append textContent: own data, or the text of all descendants; nothing for a document.
 * @param n (const Node*)
 * @param out (Buf*)
 * @return (void)
 */
void node_text_content(const Node* n, Buf* out) {
    switch (n->type) {
    case NODE_TEXT:
    case NODE_CDATA:
    case NODE_COMMENT:
    case NODE_PI:
        buf_puts(out, buf_str(&((const Text*)n)->data));
        return;
    case NODE_ELEMENT:
    case NODE_FRAGMENT:
        break;
    default:
        return;
    }
    for (Node* c = n->first; c; c = node_next(c, n))
        if (is_text(c))
            wtf8_append(out, buf_str(&((Text*)c)->data));
}

/**
 * Set own data, or replace all children by one text node (none when s is empty).
 * @param n (Node*)
 * @param s (Str)
 * @return (void)
 */
void node_set_text_content(Node* n, Str s) {
    switch (n->type) {
    case NODE_TEXT:
    case NODE_CDATA:
    case NODE_COMMENT:
    case NODE_PI:
        text_set((Text*)n, s);
        return;
    case NODE_ELEMENT:
    case NODE_FRAGMENT:
        break;
    default:
        return;
    }
    Node* t = s.n ? text_new(n->doc, s) : NULL;
    while (n->first)
        node_remove(n->first);
    if (t)
        node_insert(n, t, NULL);
}

/**
 * Compare two WTF-8 strings in UTF-16 code unit order.
 * @param a (Str)
 * @param b (Str)
 * @return (int)
 */
static int cmp_utf16(Str a, Str b) {
    const char *p = a.p, *pe = a.p + a.n, *q = b.p, *qe = b.p + b.n;
    while (p < pe && q < qe) {
        u32 c = utf8_next(&p, pe), d = utf8_next(&q, qe);
        if (c == d)
            continue;
        if (c >= 0x10000)
            c = 0xD800 + ((c - 0x10000) >> 10);
        if (d >= 0x10000)
            d = 0xD800 + ((d - 0x10000) >> 10);
        if (c != d)
            return c < d ? -1 : 1;
        return a.n < b.n ? -1 : 1;
    }
    return (p < pe) - (q < qe);
}

/**
 * Order name and value pairs by name, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_line(const void* a, const void* b) {
    return cmp_utf16(((const Str*)a)[0], ((const Str*)b)[0]);
}

/**
 * Return the prefix html5lib-tests writes for a namespace, with its trailing space.
 * @param ns (u8)
 * @return (const char*)
 */
static const char* ns_word(u8 ns) {
    static const char* const w[] = {"", "", "svg ", "math ", "xlink ", "xml ", "xmlns ", "other "};
    return w[ns];
}

/**
 * Append the "| " margin and two spaces for each level.
 * @param out (Buf*)
 * @param depth (size_t)
 * @return (void)
 */
static void dump_indent(Buf* out, size_t depth) {
    buf_puts(out, S("| "));
    while (depth--)
        buf_puts(out, S("  "));
}

/**
 * Append the html5lib-tests lines of one node, an element's attributes sorted by name.
 * @param n (const Node*)
 * @param depth (size_t)
 * @param out (Buf*)
 * @return (void)
 */
static void dump_one(const Node* n, size_t depth, Buf* out) {
    dump_indent(out, depth);
    switch (n->type) {
    case NODE_DOCTYPE: {
        const Doctype* t = (const Doctype*)n;
        buf_printf(out, "<!DOCTYPE " STR_FMT, STR_ARG(t->name));
        if (t->public_id.n || t->system_id.n)
            buf_printf(out, " \"" STR_FMT "\" \"" STR_FMT "\"", STR_ARG(t->public_id),
                       STR_ARG(t->system_id));
        buf_puts(out, S(">\n"));
        break;
    }
    case NODE_COMMENT:
        buf_puts(out, S("<!-- "));
        buf_puts(out, buf_str(&((const Text*)n)->data));
        buf_puts(out, S(" -->\n"));
        break;
    case NODE_PI:
        buf_puts(out, S("<?"));
        buf_puts(out, ((const ProcInst*)n)->target);
        buf_putc(out, ' ');
        buf_puts(out, buf_str(&((const Text*)n)->data));
        buf_puts(out, S("?>\n"));
        break;
    case NODE_TEXT:
    case NODE_CDATA:
        buf_putc(out, '"');
        buf_puts(out, buf_str(&((const Text*)n)->data));
        buf_puts(out, S("\"\n"));
        break;
    case NODE_ELEMENT: {
        const Element* e = (const Element*)n;
        buf_putc(out, '<');
        buf_puts(out, str_c(ns_word(e->ns)));
        buf_puts(out, atom_str(e->tag));
        buf_puts(out, S(">\n"));
        size_t na  = e->attrs.n;
        Str(*a)[2] = xcalloc(na, sizeof *a);
        for (size_t i = 0; i < na; i++) {
            Buf name = {0};
            buf_puts(&name, str_c(ns_word(e->attrs.p[i].ns)));
            buf_puts(&name, atom_str(e->attrs.p[i].local));
            a[i][0] = buf_str(&name);
            a[i][1] = e->attrs.p[i].value;
        }
        qsort(a, na, sizeof *a, cmp_line);
        for (size_t i = 0; i < na; i++) {
            dump_indent(out, depth + 1);
            buf_puts(out, a[i][0]);
            buf_puts(out, S("=\""));
            buf_puts(out, a[i][1]);
            buf_puts(out, S("\"\n"));
            free((char*)a[i][0].p);
        }
        free(a);
        break;
    }
    default:
        if (n->is_shadow_root)
            buf_puts(out, S("#shadow-root\n"));
        else
            buf_puts(out, S("content\n"));
        break;
    }
}

/**
 * Append the tree in html5lib-tests format, with template contents and shadow roots.
 * @param root (const Node*)
 * @param out (Buf*)
 * @return (void)
 */
void dom_dump(const Node* root, Buf* out) {
    size_t depth  = 0;
    const Node* n = root;
    if (root->type != NODE_DOCUMENT && root->type != NODE_FRAGMENT)
        dump_one(root, depth++, out);
    for (;;) {
        const Node* next = NULL;
        if (n->type == NODE_ELEMENT)
            next = ((const Element*)n)->shadow ? ((const Element*)n)->shadow
                                               : ((const Element*)n)->content;
        if (!next)
            next = n->first;
        if (next) {
            if (n != root)
                depth++;
        } else
            for (;;) {
                if (n == root)
                    return;
                if (n->next) {
                    next = n->next;
                    break;
                }
                const Element* h = n->parent ? NULL : fragment_host(n);
                if (h) {
                    if (n == h->shadow && h->content) {
                        next = h->content;
                        break;
                    }
                    if (h->n.first) {
                        next = h->n.first;
                        break;
                    }
                }
                n = h ? &h->n : n->parent;
                if (!n)
                    return;
                if (n != root)
                    depth--;
            }
        n = next;
        dump_one(n, depth, out);
    }
}
