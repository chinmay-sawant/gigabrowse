#include "dev.h"
#include "layout.h"
#include "paint.h"
#include <limits.h>
#include <math.h>

enum { LABEL_MAX = 300, DEPTH_MAX = 400 };

typedef struct Known {
    int id;
    Node* n;
    u32 page, doc;
    u32 kids;
} Known;

static VEC(Known) known;
static Map by_node;
static int chosen;
static u32 teller;

/**
 * The address of a node as the key of a map.
 * @param n (Node* const*)
 * @return (Str) borrowed from the pointer itself
 */
static Str key_of(Node* const* n) { return (Str){(const char*)n, sizeof *n}; }

/**
 * Find what is known of a number.
 * @param id (int)
 * @return (Known*) or NULL
 */
static Known* known_by(int id) {
    size_t lo = 0, hi = known.n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (known.p[m].id < id)
            lo = m + 1;
        else
            hi = m;
    }
    return lo < known.n && known.p[lo].id == id ? &known.p[lo] : NULL;
}

/**
 * Return the number that a node has, or 0.
 * @param n (Node*)
 * @return (int)
 */
static int number_of(Node* n) { return (int)(intptr_t)map_get(&by_node, key_of(&n)); }

/**
 * Forget a node.
 * @param n (Node*) only its address counts
 * @return (void)
 */
static void forget(Node* n) {
    Known* k = known_by(number_of(n));
    if (!k)
        return;
    vec_remove(&known, (size_t)(k - known.p));
    map_del(&by_node, key_of(&n));
}

static void put_node(Page* p, Node* n, int depth, bool pierce, Buf* out);

/**
 * Find the page or frame of a tab that shows a document.
 * @param p (Page*)
 * @param d (const Document*)
 * @return (Page*) or NULL
 */
static Page* page_showing(Page* p, const Document* d) {
    if (page_document(p) == d)
        return p;
    for (int i = 0; i < page_nframes(p); i++) {
        Page* f = page_showing(page_frame(p, i), d);
        if (f)
            return f;
    }
    return NULL;
}

/**
 * Return the tab and page of a document that is listened to.
 * @param d (Document*)
 * @param t (Tab**)
 * @return (Page*) or NULL when no tool wants to hear about it
 */
static Page* heard(Document* d, Tab** t) {
    for (size_t i = 0; i < dev.docs.n; i++) {
        *t = dev.docs.p[i].seen ? dev_tab(dev.docs.p[i].tab) : NULL;
        if (!*t || !(*t)->page || !dev_wants((*t)->id, DEV_DOM))
            continue;
        Page* p = page_showing((*t)->page, d);
        if (p)
            return p;
    }
    return NULL;
}

/**
 * DomObserver: nodes came in.
 * @param ud (void*)
 * @param n (Node*)
 * @return (void)
 */
static void on_inserted(void* ud, Node* n) {
    UNUSED(ud);
    Node* up = n->parent;
    Known* k = up ? known_by(number_of(up)) : NULL;
    Tab* t;
    Page* p = k ? heard(n->doc, &t) : NULL;
    if (!p)
        return;
    Buf b           = {0};
    const int id    = k->id;
    const u32 kids  = k->kids;
    const u32 outer = teller;
    int count       = 0;
    for (const Node* c = up->first; c; c = c->next)
        count++;
    EACH_SESSION(s) {
        if (s->kind != DEV_TARGET || s->tab != t->id || !(s->on & DEV_DOM))
            continue;
        const bool knows = (kids & s->bit) != 0;
        b.n              = 0;
        teller           = s->bit;
        if (knows) {
            dev_put(&b, "{'parentNodeId':%d,'previousNodeId':%d,'node':", id,
                    n->prev ? number_of(n->prev) : 0);
            put_node(p, n, 0, false, &b);
            buf_putc(&b, '}');
        } else
            dev_put(&b, "{'nodeId':%d,'childNodeCount':%d}", id, count);
        dev_emit_to(s, knows ? "DOM.childNodeInserted" : "DOM.childNodeCountUpdated", buf_str(&b));
    }
    teller = outer;
    buf_free(&b);
}

/**
 * DomObserver: nodes were taken out.
 * @param ud (void*)
 * @param n (Node*)
 * @param up (Node*)
 * @param prev (Node*)
 * @param next (Node*)
 * @return (void)
 */
static void on_removed(void* ud, Node* n, Node* up, Node* prev, Node* next) {
    UNUSED(ud);
    UNUSED(prev);
    UNUSED(next);
    int id = number_of(n), parent = up ? number_of(up) : 0;
    Tab* t;
    if (!id || !parent || !heard(n->doc, &t))
        return;
    Buf b = {0};
    dev_put(&b, "{'parentNodeId':%d,'nodeId':%d}", parent, id);
    dev_emit(t->id, DEV_DOM, "DOM.childNodeRemoved", buf_str(&b));
    buf_free(&b);
}

/**
 * DomObserver: an attribute changed.
 * @param ud (void*)
 * @param e (Element*)
 * @param a (const Attr*)
 * @param old (Str)
 * @param had (bool)
 * @return (void)
 */
static void on_attr(void* ud, Element* e, const Attr* a, Str old, bool had) {
    UNUSED(ud);
    UNUSED(old);
    UNUSED(had);
    int id = number_of(&e->n);
    Tab* t;
    if (!id || !heard(e->n.doc, &t))
        return;
    Buf b = {0};
    dev_put(&b, "{'nodeId':%d,'name':%s", id, atom_str(a->name));
    if (a->value.p)
        dev_put(&b, ",'value':%s", a->value);
    buf_putc(&b, '}');
    dev_emit(t->id, DEV_DOM, a->value.p ? "DOM.attributeModified" : "DOM.attributeRemoved",
             buf_str(&b));
    buf_free(&b);
}

/**
 * DomObserver: a text changed.
 * @param ud (void*)
 * @param x (Text*)
 * @param off (u32)
 * @param removed (u32)
 * @param added (u32)
 * @param old (Str)
 * @return (void)
 */
static void on_text(void* ud, Text* x, u32 off, u32 removed, u32 added, Str old) {
    UNUSED(ud);
    UNUSED(off);
    UNUSED(removed);
    UNUSED(added);
    UNUSED(old);
    int id = number_of(&x->n);
    Tab* t;
    if (!id || !heard(x->n.doc, &t))
        return;
    Buf b = {0};
    dev_put(&b, "{'nodeId':%d,'characterData':%s}", id, buf_str(&x->data));
    dev_emit(t->id, DEV_DOM, "DOM.characterDataModified", buf_str(&b));
    buf_free(&b);
}

/**
 * DomObserver: a node is freed, or goes to another document.
 * @param ud (void*)
 * @param n (Node*)
 * @return (void)
 */
static void on_gone(void* ud, Node* n) {
    UNUSED(ud);
    if (by_node.n)
        forget(n);
}

/**
 * Listen to a document, once. The observer has no data of its own, so it may stay for as long as
 * the document lives.
 * @param p (Page*)
 * @return (void)
 */
static void listen_to(Page* p) {
    static char mark;
    DevDoc* d = dev_doc(p);
    if (d->seen)
        return;
    d->seen = true;
    doc_unobserve(page_document(p), &mark);
    doc_observe(page_document(p), (DomObserver){.ud            = &mark,
                                                .inserted      = on_inserted,
                                                .removed       = on_removed,
                                                .attr_changed  = on_attr,
                                                .text_changed  = on_text,
                                                .state_changed = dev_look_state,
                                                .node_freed    = on_gone,
                                                .moved_out     = on_gone});
}

/**
 * Return the number of a node, giving it one if it has none.
 * @param n (Node*) in a document of a tab
 * @return (int) 0 when it is in no document that tools may see
 */
int dev_node_id(Node* n) {
    int id = number_of(n);
    if (id)
        return id;
    Page* p   = NULL;
    DevTabs l = {0};
    dev_side->tabs(&l);
    for (size_t i = 0; i < l.n && !p; i++)
        p = l.p[i]->page ? page_showing(l.p[i]->page, n->doc) : NULL;
    vec_free(&l);
    if (!p)
        return 0;
    listen_to(p);
    vec_push(
        &known,
        (Known){.id = ++dev.serials, .n = n, .page = page_serial(p), .doc = page_document_id(p)});
    map_set(&by_node, key_of(&n), (void*)(intptr_t)dev.serials);
    return dev.serials;
}

/**
 * Return the node that a number stands for.
 * @param id (int)
 * @return (Node*) or NULL when it is gone
 */
Node* dev_node(int id) {
    const Known* k = known_by(id);
    return k ? k->n : NULL;
}

/**
 * Return the node that was chosen last, if it is in a tab: it may be one of a private window.
 * @param t (const Tab*)
 * @return (Node*) or NULL
 */
Node* dev_chosen(const Tab* t) {
    Node* n = dev_node(chosen);
    return n && t && t->page && page_showing(t->page, n->doc) ? n : NULL;
}

/**
 * A document has ended: forget its nodes, without touching them.
 * @param page (u32)
 * @param doc (u32)
 * @return (void)
 */
void dev_dom_drop(u32 page, u32 doc) {
    size_t kept = 0;
    for (size_t i = 0; i < known.n; i++)
        if (known.p[i].page == page && known.p[i].doc == doc)
            map_del(&by_node, key_of(&known.p[i].n));
        else
            known.p[kept++] = known.p[i];
    known.n = kept;
    if (!kept) {
        vec_free(&known);
        map_free(&by_node);
    }
}

/**
 * Tell tools that the document of a tab is another one.
 * @param tab (int)
 * @return (void)
 */
void dev_dom_reset(int tab) { dev_emit(tab, DEV_DOM, "DOM.documentUpdated", S("{}")); }

/**
 * Append a node in short: "div#id.class", its text or its kind.
 * @param n (const Node*)
 * @param b (Buf*)
 * @return (Str) all of b
 */
Str dev_node_label(const Node* n, Buf* b) {
    if (is_el(n)) {
        const Element* e = (const Element*)n;
        buf_puts(b, atom_str(e->tag));
        if (el_get(e, A_id).n)
            buf_printf(b, "#" STR_FMT, STR_ARG(str_sub(el_get(e, A_id), 0, 60)));
        for (int i = 0; i < e->nclasses && b->n < LABEL_MAX; i++)
            buf_printf(b, "." STR_FMT, STR_ARG(str_sub(atom_str(e->classes[i]), 0, 60)));
    } else
        buf_puts(b, n->type == NODE_TEXT       ? S("#text")
                    : n->type == NODE_COMMENT  ? S("#comment")
                    : n->type == NODE_DOCUMENT ? S("#document")
                    : n->type == NODE_DOCTYPE  ? S("<!DOCTYPE>")
                    : n->is_shadow_root        ? S("#shadow-root")
                                               : S("#document-fragment"));
    return buf_str(b);
}

/**
 * Append the name of a node as nodeName has it.
 * @param n (const Node*)
 * @param b (Buf*)
 * @return (void)
 */
static void put_name(const Node* n, Buf* b) {
    if (is_el(n)) {
        const Element* e = (const Element*)n;
        Str tag          = atom_str(e->tag);
        for (size_t i = 0; i < tag.n; i++)
            buf_putc(b, e->ns == NS_HTML && tag.p[i] >= 'a' && tag.p[i] <= 'z'
                            ? (char)(tag.p[i] - 32)
                            : tag.p[i]);
    } else if (n->type == NODE_DOCTYPE)
        buf_puts(b, ((const Doctype*)n)->name);
    else
        buf_puts(b, n->type == NODE_TEXT       ? S("#text")
                    : n->type == NODE_CDATA    ? S("#cdata-section")
                    : n->type == NODE_COMMENT  ? S("#comment")
                    : n->type == NODE_DOCUMENT ? S("#document")
                                               : S("#document-fragment"));
}

/**
 * Append the attributes of an element as a flat list of names and values.
 * @param e (const Element*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_attrs(const Element* e, Buf* out) {
    buf_putc(out, '[');
    for (size_t i = 0; i < e->attrs.n; i++)
        dev_put(out, "%r%s,%s", i ? S(",") : S(""), atom_str(e->attrs.p[i].name),
                e->attrs.p[i].value);
    buf_putc(out, ']');
}

/**
 * Append the children of a node, and note that a tool knows them.
 * @param p (Page*)
 * @param n (Node*)
 * @param depth (int) how many levels of theirs
 * @param pierce (bool)
 * @param out (Buf*)
 * @return (void)
 */
static void put_kids(Page* p, Node* n, int depth, bool pierce, Buf* out) {
    Known* k = known_by(number_of(n));
    if (k)
        k->kids |= teller;
    buf_putc(out, '[');
    for (Node* c = n->first; c; c = c->next) {
        if (c != n->first)
            buf_putc(out, ',');
        put_node(p, c, depth, pierce, out);
    }
    buf_putc(out, ']');
}

/**
 * Append what an element has besides children: a document in a frame, a shadow tree, contents.
 * @param p (Page*)
 * @param e (Element*)
 * @param depth (int)
 * @param pierce (bool)
 * @param out (Buf*)
 * @return (void)
 */
static void put_inside(Page* p, Element* e, int depth, bool pierce, Buf* out) {
    Page* f = page_of_frame(e);
    if (f && page_parent(f)) {
        Buf id = {0};
        dev_frame_id(f, &id);
        dev_put(out, ",'frameId':%s", buf_str(&id));
        if (page_document(f)) {
            buf_puts(out, S(",\"contentDocument\":"));
            put_node(f, &page_document(f)->n, pierce ? depth : 0, pierce, out);
        }
        buf_free(&id);
    }
    if (e->shadow) {
        buf_puts(out, S(",\"shadowRoots\":["));
        put_node(p, e->shadow, pierce ? depth : 0, pierce, out);
        buf_putc(out, ']');
    }
}

/**
 * Append a Node.
 * @param p (Page*) that shows it
 * @param n (Node*)
 * @param depth (int) how many levels below it to go; what is not shown is only counted
 * @param pierce (bool) into frames and shadow trees as well
 * @param out (Buf*)
 * @return (void)
 */
static void put_node(Page* p, Node* n, int depth, bool pierce, Buf* out) {
    Buf name = {0};
    int id = dev_node_id(n), count = 0;
    put_name(n, &name);
    for (const Node* c = n->first; c; c = c->next)
        count++;
    bool text = is_text(n) || n->type == NODE_COMMENT;
    dev_put(out,
            "{'nodeId':%d,'backendNodeId':%d,'nodeType':%d,'nodeName':%s,'localName':%s,"
            "'nodeValue':%s,'childNodeCount':%d",
            id, id, (int)n->type, buf_str(&name), is_el(n) ? atom_str(((Element*)n)->tag) : S(""),
            text ? buf_str(&as_text(n)->data) : S(""), count);
    buf_free(&name);
    if (n->parent && number_of(n->parent))
        dev_put(out, ",'parentId':%d", number_of(n->parent));
    if (is_el(n)) {
        buf_puts(out, S(",\"attributes\":"));
        put_attrs((Element*)n, out);
        if (((Element*)n)->ns == NS_SVG)
            buf_puts(out, S(",\"isSVG\":true"));
        put_inside(p, (Element*)n, depth, pierce, out);
        if (n->parent && n->parent->type == NODE_DOCUMENT) {
            Buf frame = {0};
            dev_frame_id(p, &frame);
            dev_put(out, ",'frameId':%s", buf_str(&frame));
            buf_free(&frame);
        }
    } else if (n->type == NODE_DOCUMENT) {
        Buf url = {0};
        dev_url(p, &url);
        dev_put(out, ",'documentURL':%s,'baseURL':%s,'xmlVersion':'','compatibilityMode':%z",
                buf_str(&url), buf_str(&url),
                n->doc->quirks == QUIRKS_YES ? "QuirksMode" : "NoQuirksMode");
        buf_free(&url);
    } else if (n->type == NODE_DOCTYPE)
        dev_put(out, ",'publicId':%s,'systemId':%s", ((Doctype*)n)->public_id,
                ((Doctype*)n)->system_id);
    else if (n->is_shadow_root)
        dev_put(out, ",'shadowRootType':%z", ((ShadowRoot*)n)->closed ? "closed" : "open");
    bool only_text = count == 1 && n->first->type == NODE_TEXT;
    if (count && (depth > 0 || only_text)) {
        buf_puts(out, S(",\"children\":"));
        put_kids(p, n, depth - 1, pierce, out);
    }
    buf_putc(out, '}');
}

/**
 * Find the node that a call is about.
 * @param c (DevCall*) fails when there is none
 * @return (Node*)
 */
Node* dev_node_of(DevCall* c) {
    Str object = json_text(c->p, "objectId");
    Node* n    = NULL;
    if (object.n) {
        DevCtx* x;
        JSValue v;
        n = dev_held(object, c->t->id, &x, &v) ? web_unwrap_node(v) : NULL;
    } else {
        int id = (int)json_num(c->p, "nodeId", json_num(c->p, "backendNodeId", 0));
        n      = id ? dev_node(id) : NULL;
    }
    if (n && !page_showing(c->t->page, n->doc))
        n = NULL;
    if (!n)
        dev_fail(c, object.n ? "Object id doesn't reference a Node"
                             : "Could not find node with given id");
    return n;
}

/**
 * Find the element that a call is about.
 * @param c (DevCall*) fails when there is none
 * @return (Element*)
 */
static Element* element_of(DevCall* c) {
    Node* n = dev_node_of(c);
    if (n && !is_el(n))
        dev_fail(c, "Node is not an Element");
    return as_el(n);
}

/**
 * Return the wrapper of a node in a context.
 * @param c (const DevCtx*)
 * @param n (Node*)
 * @return (JSValue) null when the context is gone
 */
JSValue dev_node_js(const DevCtx* c, Node* n) {
    Web* w = dev_ctx_web(c, NULL);
    return w ? web_wrap_node(w, n) : JS_NULL;
}

/**
 * DOM.enable.
 * @param c (DevCall*)
 * @return (void)
 */
static void enable(DevCall* c) { c->s->on |= DEV_DOM; }

/**
 * DOM.disable.
 * @param c (DevCall*)
 * @return (void)
 */
static void disable(DevCall* c) { c->s->on &= ~(u32)DEV_DOM; }

/**
 * Read how deep a call wants to see.
 * @param c (const DevCall*)
 * @param usual (int)
 * @return (int)
 */
static int depth_of(const DevCall* c, int usual) {
    int d = (int)json_num(c->p, "depth", usual);
    return d < 0 ? DEPTH_MAX : MIN(d, DEPTH_MAX);
}

/**
 * A tool is about to be told the document from its root, so what it knew counts no more.
 * @param s (const DevSession*)
 * @return (void)
 */
static void begin_anew(const DevSession* s) {
    for (size_t i = 0; i < known.n; i++)
        known.p[i].kids &= ~s->bit;
}

/**
 * DOM.getDocument.
 * @param c (DevCall*)
 * @return (void)
 */
static void get_document(DevCall* c) {
    Page* p = c->t->page;
    if (!page_document(p)) {
        dev_fail(c, "There is no document");
        return;
    }
    c->s->on |= DEV_DOM;
    buf_puts(&c->out, S("{\"root\":"));
    begin_anew(c->s);
    teller = c->s->bit;
    put_node(p, &page_document(p)->n, depth_of(c, 2), json_true(c->p, "pierce"), &c->out);
    teller = 0;
    buf_putc(&c->out, '}');
}

/**
 * Tell a tool the children of a node.
 * @param c (DevCall*)
 * @param n (Node*)
 * @param depth (int) how many levels of theirs
 * @param pierce (bool)
 * @return (void)
 */
static void say_kids(DevCall* c, Node* n, int depth, bool pierce) {
    Page* p = page_showing(c->t->page, n->doc);
    Buf b   = {0};
    if (!p)
        return;
    dev_put(&b, "{'parentId':%d,'nodes':", dev_node_id(n));
    teller = c->s->bit;
    put_kids(p, n, depth, pierce, &b);
    teller = 0;
    buf_putc(&b, '}');
    dev_emit_to(c->s, "DOM.setChildNodes", buf_str(&b));
    buf_free(&b);
}

/**
 * DOM.requestChildNodes: they come as an event.
 * @param c (DevCall*)
 * @return (void)
 */
static void request_kids(DevCall* c) {
    Node* n = dev_node_of(c);
    if (n)
        say_kids(c, n, depth_of(c, 1) - 1, json_true(c->p, "pierce"));
}

/**
 * See to it that a tool knows a node: tell it the children of those above that it has not seen.
 * @param c (DevCall*)
 * @param n (Node*)
 * @return (int) the number of the node
 */
int dev_push_node(DevCall* c, Node* n) {
    Node* way[DEPTH_MAX];
    int depth = 0;
    if (!(c->s->on & DEV_DOM))
        return dev_node_id(n);
    for (Node* at = n; at && depth < DEPTH_MAX;) {
        if (at->parent) {
            const Known* k = known_by(dev_node_id(at->parent));
            if (k && k->kids & c->s->bit)
                break;
            way[depth++] = at = at->parent;
        } else if (at->type == NODE_DOCUMENT) {
            Page* p    = page_showing(c->t->page, (Document*)at);
            Element* e = p ? page_frame_element(p) : NULL;
            at         = e ? &e->n : NULL;
        } else
            at = (Node*)node_host(at);
    }
    while (depth > 0)
        say_kids(c, way[--depth], 0, false);
    return dev_node_id(n);
}

/**
 * Note a session. It has seen no nodes yet.
 * @param s (DevSession*)
 * @return (void)
 */
void dev_dom_join(DevSession* s) {
    static int joined;
    s->bit = 1u << joined++ % 32;
    begin_anew(s);
}

/**
 * DOM.describeNode.
 * @param c (DevCall*)
 * @return (void)
 */
static void describe_node(DevCall* c) {
    Node* n = dev_node_of(c);
    if (!n)
        return;
    buf_puts(&c->out, S("{\"node\":"));
    put_node(page_showing(c->t->page, n->doc), n, depth_of(c, 1), json_true(c->p, "pierce"),
             &c->out);
    buf_putc(&c->out, '}');
}

typedef struct Resolve {
    DevCall* c;
    DevCtx ctx;
    Node* n;
} Resolve;

/**
 * DOM.resolveNode, in its realm.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Resolve
 * @return (void)
 */
static void resolve_in(Web* w, JSContext* cx, void* ud) {
    const Resolve* r = ud;
    DevShape how     = {.group = json_text(r->c->p, "objectGroup")};
    buf_puts(&r->c->out, S("{\"object\":"));
    dev_remote(cx, r->ctx.id, web_wrap_node(w, r->n), &how, &r->c->out);
    buf_putc(&r->c->out, '}');
}

/**
 * DOM.resolveNode: the object of a node in a context.
 * @param c (DevCall*)
 * @return (void)
 */
static void resolve_node(DevCall* c) {
    Node* n = dev_node_of(c);
    if (!n)
        return;
    int id    = (int)json_num(c->p, "executionContextId", 0);
    DevCtx* x = id ? NULL : dev_ctx(page_showing(c->t->page, n->doc), NULL);
    for (size_t i = 0; id && i < dev.ctxs.n; i++)
        if (dev.ctxs.p[i].id == id && dev.ctxs.p[i].tab == c->t->id)
            x = &dev.ctxs.p[i];
    Page* p;
    Web* w = x ? dev_ctx_web(x, &p) : NULL;
    if (!w) {
        dev_fail(c, "Node with given id does not belong to the document");
        return;
    }
    Resolve r = {c, *x, n};
    DEV_PG(page_call_in(p, w, resolve_in, &r));
}

/**
 * DOM.requestNode: the number of a node that a tool has as an object.
 * @param c (DevCall*)
 * @return (void)
 */
static void request_node(DevCall* c) {
    Node* n = dev_node_of(c);
    if (n)
        dev_put(&c->out, "{'nodeId':%d}", dev_push_node(c, n));
}

/**
 * Add an element that a selector found to a list.
 * @param ud (void*) DevCall
 * @param e (Element*)
 * @return (void)
 */
static void add_found(void* ud, Element* e) {
    DevCall* c = ud;
    dev_put(&c->out, "%r%d", str_ends(buf_str(&c->out), S("[")) ? S("") : S(","),
            dev_push_node(c, &e->n));
}

/**
 * DOM.querySelector and DOM.querySelectorAll.
 * @param c (DevCall*)
 * @param all (bool)
 * @return (void)
 */
static void query(DevCall* c, bool all) {
    Node* n     = dev_node_of(c);
    Selector* s = n ? selector_parse(json_text(c->p, "selector"), false, false) : NULL;
    if (!n)
        return;
    if (!s) {
        dev_fail(c, "DOM Error while querying");
        return;
    }
    if (all) {
        buf_puts(&c->out, S("{\"nodeIds\":["));
        selector_query_all(s, n, add_found, c);
        buf_puts(&c->out, S("]}"));
    } else {
        Element* e = selector_query(s, n);
        dev_put(&c->out, "{'nodeId':%d}", e ? dev_push_node(c, &e->n) : 0);
    }
    selector_free(s);
}

/**
 * DOM.querySelector.
 * @param c (DevCall*)
 * @return (void)
 */
static void query_one(DevCall* c) { query(c, false); }

/**
 * DOM.querySelectorAll.
 * @param c (DevCall*)
 * @return (void)
 */
static void query_all(DevCall* c) { query(c, true); }

/**
 * DOM.getAttributes.
 * @param c (DevCall*)
 * @return (void)
 */
static void get_attributes(DevCall* c) {
    Element* e = element_of(c);
    if (!e)
        return;
    buf_puts(&c->out, S("{\"attributes\":"));
    put_attrs(e, &c->out);
    buf_putc(&c->out, '}');
}

/**
 * DOM.getOuterHTML.
 * @param c (DevCall*)
 * @return (void)
 */
static void outer_html(DevCall* c) {
    Node* n = dev_node_of(c);
    if (!n)
        return;
    Buf b = {0};
    html_serialize(n, n->type != NODE_DOCUMENT, &b);
    dev_put(&c->out, "{'outerHTML':%s}", buf_str(&b));
    buf_free(&b);
}

typedef struct Edit {
    DevCall* c;
    Node* n;
    const char* method;
    const char* property;
    Str args[2];
    int count;
} Edit;

/**
 * Do an Edit in the realm of the page.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Edit
 * @return (void)
 */
static void edit_in(Web* w, JSContext* cx, void* ud) {
    const Edit* e = ud;
    JSValue node  = web_wrap_node(w, e->n), argv[2], f;
    bool ok       = true;
    for (int i = 0; i < e->count; i++)
        argv[i] = js_string(cx, e->args[i]);
    if (!e->method)
        ok = js_set(cx, node, str_c(e->property), argv[0]);
    else {
        f  = js_get(cx, node, str_c(e->method));
        ok = !js_is_exception(f) && !js_is_exception(js_call(cx, f, node, e->count, argv));
    }
    if (!ok) {
        Arena a = {0};
        Str s   = js_to_str(cx, js_take_exception(cx), &a);
        dev_fail(e->c, STR_FMT, STR_ARG(s.p ? s : S("It failed")));
        if (js_has_exception(cx))
            js_take_exception(cx);
        arena_free(&a);
    }
}

/**
 * Make a change of a node.
 * @param e (Edit) node NULL: its call has failed already
 * @return (void)
 */
static void edit(Edit e) {
    if (!e.n)
        return;
    Page* p = page_showing(e.c->t->page, e.n->doc);
    if (p && page_web(p))
        DEV_PG(page_call_in(p, page_web(p), edit_in, &e));
    else
        dev_fail(e.c, p ? "Scripts are off in this document" : "The node is not in the page");
}

/**
 * Set an attribute through the script interface of an element.
 * @param c (DevCall*)
 * @param n (Node*) or NULL
 * @param name (Str)
 * @param value (Str)
 * @return (void)
 */
void dev_set_attribute(DevCall* c, Node* n, Str name, Str value) {
    if (n)
        dev_undo_attribute(c, (Element*)n, name);
    edit((Edit){.c = c, .n = n, .method = "setAttribute", .args = {name, value}, .count = 2});
}

/**
 * Take an attribute from an element, likewise.
 * @param c (DevCall*)
 * @param n (Node*) or NULL
 * @param name (Str)
 * @return (void)
 */
void dev_drop_attribute(DevCall* c, Node* n, Str name) {
    if (n)
        dev_undo_attribute(c, (Element*)n, name);
    edit((Edit){.c = c, .n = n, .method = "removeAttribute", .args = {name}, .count = 1});
}

/**
 * Return the page or frame of a tab that shows a document.
 * @param t (const Tab*)
 * @param d (const Document*)
 * @return (Page*) or NULL
 */
Page* dev_page_with(const Tab* t, const Document* d) { return page_showing(t->page, d); }

/**
 * DOM.setAttributeValue.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_attribute(DevCall* c) {
    dev_set_attribute(c, (Node*)element_of(c), json_text(c->p, "name"), json_text(c->p, "value"));
}

/**
 * DOM.setAttributesAsText: attributes as they are written in a tag; name: one they replace.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_attributes(DevCall* c) {
    Element* e = element_of(c);
    if (!e)
        return;
    Str old     = json_text(c->p, "name");
    int id      = dev_node_id(&e->n);
    Document* d = doc_new(true);
    Buf b       = {0};
    bool kept   = false;
    dev_put(&b, "<i %r></i>", json_text(c->p, "text"));
    html_parse(d, buf_str(&b), false);
    Element* made = doc_body(d) ? el_first_child(&doc_body(d)->n) : NULL;
    for (size_t i = 0; made && i < made->attrs.n && dev_node(id); i++) {
        Str name = atom_str(made->attrs.p[i].name);
        kept |= str_ieq(name, old);
        dev_set_attribute(c, dev_node(id), name, made->attrs.p[i].value);
    }
    if (old.n && !kept)
        dev_drop_attribute(c, dev_node(id), old);
    e = json_true(c->p, "all") ? (Element*)dev_node(id) : NULL;
    for (size_t i = e ? e->attrs.n : 0; e && i-- > 0; e = (Element*)dev_node(id))
        if (i < e->attrs.n && !(made && el_attr(made, e->attrs.p[i].name)))
            dev_drop_attribute(c, &e->n, atom_str(e->attrs.p[i].name));
    buf_free(&b);
    doc_free(d);
}

/**
 * DOM.removeAttribute.
 * @param c (DevCall*)
 * @return (void)
 */
static void remove_attribute(DevCall* c) {
    dev_drop_attribute(c, (Node*)element_of(c), json_text(c->p, "name"));
}

/**
 * DOM.removeNode.
 * @param c (DevCall*)
 * @return (void)
 */
static void remove_node(DevCall* c) {
    Node* n = dev_node_of(c);
    if (n && !is_el(n) && n->type != NODE_TEXT && n->type != NODE_COMMENT)
        dev_fail(c, "This node cannot be removed");
    else if (n) {
        dev_undo_nodes(c, n);
        edit((Edit){.c = c, .n = n, .method = "remove"});
    }
}

/**
 * Set the text of a node.
 * @param c (DevCall*)
 * @param n (Node*) or NULL
 * @param value (Str)
 * @return (void)
 */
void dev_set_value(DevCall* c, Node* n, Str value) {
    if (n)
        dev_undo_value(c, n);
    edit((Edit){.c = c, .n = n, .property = "nodeValue", .args = {value}, .count = 1});
}

/**
 * DOM.setNodeValue.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_value(DevCall* c) { dev_set_value(c, dev_node_of(c), json_text(c->p, "value")); }

/**
 * DOM.setOuterHTML.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_outer(DevCall* c) {
    Node* n          = (Node*)element_of(c);
    const int before = n && n->prev ? dev_node_id(n->prev) : 0;
    if (!n)
        return;
    dev_undo_nodes(c, n);
    edit((Edit){.c        = c,
                .n        = n,
                .property = "outerHTML",
                .args     = {json_text(c->p, "outerHTML")},
                .count    = 1});
    if (!c->err.n)
        dev_undo_came(c, before);
}

/**
 * DOM.focus.
 * @param c (DevCall*)
 * @return (void)
 */
static void focus(DevCall* c) {
    Element* e = element_of(c);
    if (e)
        DEV_PG(page_set_focus(page_showing(c->t->page, e->n.doc), e, true));
}

/**
 * Bring the layout of the document that a node is in up to date. Scripts can run meanwhile and take
 * the node away.
 * @param t (const Tab*)
 * @param n (Node*)
 * @return (Page*) that shows the node; NULL: none does, and the node may be gone
 */
Page* dev_laid_out(const Tab* t, Node* n) {
    const int id = dev_node_id(n);
    Page* p      = page_showing(t->page, n->doc);
    if (!id || !p)
        return NULL;
    DEV_PG(page_update_rendering(p));
    return dev_node(id) == n ? page_showing(t->page, n->doc) : NULL;
}

/**
 * Return where the top left corner of a frame's view is in that of the tab.
 * @param p (Page*)
 * @return (Point)
 */
static Point frame_origin(Page* p) {
    Point at = {0, 0};
    for (; page_parent(p); p = page_parent(p)) {
        Element* e = page_frame_element(p);
        Box* b     = e ? box_of(&e->n) : NULL;
        if (!b)
            break;
        Rect r = box_page_rect(b, true), in = box_content_rect(b);
        f32 x, y;
        page_scroll_pos(page_parent(p), &x, &y);
        at.x += r.x + in.x - x;
        at.y += r.y + in.y - y;
    }
    return at;
}

/**
 * Append a rectangle as a Quad.
 * @param r (Rect)
 * @param out (Buf*)
 * @return (void)
 */
static void put_quad(Rect r, Buf* out) {
    dev_put(out, "[%f,%f,%f,%f,%f,%f,%f,%f]", (f64)r.x, (f64)r.y, (f64)(r.x + r.w), (f64)r.y,
            (f64)(r.x + r.w), (f64)(r.y + r.h), (f64)r.x, (f64)(r.y + r.h));
}

typedef struct Quads {
    Buf* out;
    Point move;
    int n;
} Quads;

/**
 * Add a client rectangle of a node to a list of quads.
 * @param ud (void*) Quads
 * @param r (Rect) from the top of the document
 * @return (void)
 */
static void add_quad(void* ud, Rect r) {
    Quads* q = ud;
    if (r.w <= 0 && r.h <= 0)
        return;
    if (q->n++)
        buf_putc(q->out, ',');
    r.x += q->move.x;
    r.y += q->move.y;
    put_quad(r, q->out);
}

/**
 * Return how far the document of a page is from the view of the tab.
 * @param p (Page*)
 * @return (Point)
 */
static Point move_of(Page* p) {
    Point at = frame_origin(p);
    f32 x, y;
    page_scroll_pos(p, &x, &y);
    return (Point){at.x - x, at.y - y};
}

/**
 * DOM.getContentQuads.
 * @param c (DevCall*)
 * @return (void)
 */
static void content_quads(DevCall* c) {
    Node* n = dev_node_of(c);
    if (!n)
        return;
    Page* p  = dev_laid_out(c->t, n);
    Buf list = {0};
    Quads q  = {.out = &list};
    if (p)
        q.move = move_of(p);
    if (p && page_layout(p))
        node_client_rects(page_layout(p), n, add_quad, &q);
    if (q.n)
        dev_put(&c->out, "{'quads':[%r]}", buf_str(&list));
    else
        dev_fail(c, "Could not compute content quads.");
    buf_free(&list);
}

/**
 * Grow a rectangle.
 * @param r (Rect)
 * @param t (f32)
 * @param ri (f32)
 * @param b (f32)
 * @param l (f32)
 * @return (Rect)
 */
static Rect grown(Rect r, f32 t, f32 ri, f32 b, f32 l) {
    return (Rect){r.x - l, r.y - t, r.w + l + ri, r.h + t + b};
}

/**
 * Measure the box of a node in the view of its tab, in CSS pixels.
 * @param t (const Tab*)
 * @param n (Node*)
 * @param out (DevBox*)
 * @return (bool) false when it has none
 */
bool dev_box(const Tab* t, Node* n, DevBox* out) {
    Page* p = dev_laid_out(t, n);
    Box* b  = p ? box_of(n) : NULL;
    if (!b)
        return false;
    Point move  = move_of(p);
    out->border = box_page_rect(b, true);
    out->border.x += move.x;
    out->border.y += move.y;
    out->padding = grown(out->border, -b->bt, -b->br, -b->bb, -b->bl);
    out->content = grown(out->padding, -b->pt, -b->pr, -b->pb, -b->pl);
    out->margin  = grown(out->border, b->mt, b->mr, b->mb, b->ml);
    return true;
}

/**
 * DOM.getBoxModel.
 * @param c (DevCall*)
 * @return (void)
 */
static void box_model(DevCall* c) {
    Node* n = dev_node_of(c);
    DevBox b;
    if (!n)
        return;
    if (!dev_box(c->t, n, &b)) {
        dev_fail(c, "Could not compute box model.");
        return;
    }

    const struct {
        const char* name;
        Rect r;
    } quads[] = {
        {"content", b.content}, {"padding", b.padding}, {"border", b.border}, {"margin", b.margin}};

    buf_puts(&c->out, S("{\"model\":{"));
    for (size_t i = 0; i < ARRAY_LEN(quads); i++) {
        dev_put(&c->out, "%r%z:", i ? S(",") : S(""), quads[i].name);
        put_quad(quads[i].r, &c->out);
    }
    dev_put(&c->out, ",'width':%d,'height':%d}}", (int)lroundf(b.border.w),
            (int)lroundf(b.border.h));
}

/**
 * DOM.scrollIntoViewIfNeeded.
 * @param c (DevCall*)
 * @return (void)
 */
static void scroll_to_node(DevCall* c) {
    Node* n = dev_node_of(c);
    while (n && !is_el(n))
        n = n->parent;
    if (!n)
        return;
    Page* p = dev_laid_out(c->t, n);
    while (p && !box_of(n) && n->parent && is_el(n->parent) && ((Element*)n)->ns == NS_SVG)
        n = n->parent;
    if (!p || !box_of(n))
        dev_fail(c, "Node does not have a layout object");
    else
        DEV_PG(page_scroll_into_view(p, (Element*)n, S("nearest"), S("nearest"), false));
}

/**
 * Find what is at a point of the view of a tab, in frames as well.
 * @param t (const Tab*)
 * @param x (f32) CSS pixels
 * @param y (f32)
 * @return (Node*) or NULL
 */
Node* dev_node_at(const Tab* t, f32 x, f32 y) {
    Page* p  = t->page;
    int last = 0;
    for (int depth = 0; p && depth < 16; depth++) {
        DEV_PG(page_update_rendering(p));
        if (!page_layout(p))
            break;
        Point move = move_of(p);
        Node* n    = hit_test(page_layout(p), x - move.x, y - move.y).node;
        last       = n ? dev_node_id(n) : last;
        p          = n && is_el(n) ? page_of_frame((Element*)n) : NULL;
    }
    return last ? dev_node(last) : NULL;
}

/**
 * DOM.getNodeForLocation.
 * @param c (DevCall*)
 * @return (void)
 */
static void node_at(DevCall* c) {
    Node* n = dev_node_at(c->t, (f32)json_num(c->p, "x", 0), (f32)json_num(c->p, "y", 0));
    if (!n) {
        dev_fail(c, "No node found at given location");
        return;
    }
    Buf id = {0};
    dev_frame_id(page_showing(c->t->page, n->doc), &id);
    dev_put(&c->out, "{'backendNodeId':%d,'nodeId':%d,'frameId':%s}", dev_node_id(n),
            dev_node_id(n), buf_str(&id));
    buf_free(&id);
}

/**
 * DOM.pushNodesByBackendIdsToFrontend: both kinds of numbers are the same here.
 * @param c (DevCall*)
 * @return (void)
 */
static void push_nodes(DevCall* c) {
    const Json* l = json_get(c->p, "backendNodeIds");
    buf_puts(&c->out, S("{\"nodeIds\":["));
    for (const Json* e = l ? l->child : NULL; e; e = e->next) {
        Node* n = e->number >= 1 && e->number < INT_MAX ? dev_node((int)e->number) : NULL;
        dev_put(&c->out, "%d%r", n ? dev_push_node(c, n) : 0, e->next ? S(",") : S(""));
    }
    buf_puts(&c->out, S("]}"));
}

/**
 * DOM.setInspectedNode: what $0 stands for.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_inspected(DevCall* c) {
    Node* n = dev_node_of(c);
    if (n)
        chosen = dev_node_id(n);
}

/**
 * DOM.setFileInputFiles.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_files(DevCall* c) {
    Element* e    = element_of(c);
    const Json* l = json_get(c->p, "files");
    Str paths[64];
    int n            = 0;
    const Str* bytes = dev_side->files ? dev_side->files() : NULL;
    for (const Json* f = l ? l->child : NULL; f && n < 64; f = f->next)
        paths[n++] = f->text;
    if (e && control_type(e) != CTL_FILE)
        dev_fail(c, "Node is not a file input element");
    else if (e && bytes)
        page_files_unpack(page_showing(c->t->page, e->n.doc), e, *bytes);
    else if (e)
        DEV_PG(page_set_files(page_showing(c->t->page, e->n.doc), e, paths, n));
}

/**
 * DOM.getFrameOwner.
 * @param c (DevCall*)
 * @return (void)
 */
static void frame_owner(DevCall* c) {
    Page* p    = dev_frame(c->t, json_text(c->p, "frameId"));
    Element* e = p ? page_frame_element(p) : NULL;
    if (e)
        dev_put(&c->out, "{'backendNodeId':%d,'nodeId':%d}", dev_node_id(&e->n),
                dev_node_id(&e->n));
    else
        dev_fail(c, "Frame with the given id was not found.");
}

const DevMethod dev_dom_methods[] = {{"DOM.enable", enable},
                                     {"DOM.disable", disable},
                                     {"DOM.getDocument", get_document},
                                     {"DOM.requestChildNodes", request_kids},
                                     {"DOM.describeNode", describe_node},
                                     {"DOM.resolveNode", resolve_node},
                                     {"DOM.requestNode", request_node},
                                     {"DOM.querySelector", query_one},
                                     {"DOM.querySelectorAll", query_all},
                                     {"DOM.getAttributes", get_attributes},
                                     {"DOM.getOuterHTML", outer_html},
                                     {"DOM.setOuterHTML", set_outer},
                                     {"DOM.setAttributeValue", set_attribute},
                                     {"DOM.setAttributesAsText", set_attributes},
                                     {"DOM.removeAttribute", remove_attribute},
                                     {"DOM.removeNode", remove_node},
                                     {"DOM.setNodeValue", set_value},
                                     {"DOM.focus", focus},
                                     {"DOM.getContentQuads", content_quads},
                                     {"DOM.getBoxModel", box_model},
                                     {"DOM.scrollIntoViewIfNeeded", scroll_to_node},
                                     {"DOM.getNodeForLocation", node_at},
                                     {"DOM.pushNodesByBackendIdsToFrontend", push_nodes},
                                     {"DOM.setInspectedNode", set_inspected},
                                     {"DOM.setFileInputFiles", set_files},
                                     {"DOM.getFrameOwner", frame_owner},
                                     {0}};
