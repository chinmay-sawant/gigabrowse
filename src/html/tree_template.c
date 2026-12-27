#include "tree_int.h"

/**
 * Tell whether an element may have a shadow root attached.
 * @param e (const Element*)
 * @return (bool)
 */
static bool can_host(const Element* e) {
    if (e->ns != NS_HTML)
        return false;
    switch (e->tag) {
    case T_article:
    case T_aside:
    case T_blockquote:
    case T_body:
    case T_div:
    case T_footer:
    case T_h1:
    case T_h2:
    case T_h3:
    case T_h4:
    case T_h5:
    case T_h6:
    case T_header:
    case T_main:
    case T_nav:
    case T_p:
    case T_section:
    case T_span:
        return true;
    }
    Str n = atom_str(e->tag);
    if (!n.n || n.p[0] < 'a' || n.p[0] > 'z' || str_find_ch(n, '-') < 0)
        return false;
    static const char* const reserved[] = {"annotation-xml", "color-profile", "font-face",
                                           "font-face-src",  "font-face-uri", "font-face-format",
                                           "font-face-name", "missing-glyph"};
    for (size_t i = 0; i < ARRAY_LEN(reserved); i++)
        if (str_eq(n, str_c(reserved[i])))
            return false;
    return true;
}

/**
 * Attach a declarative shadow root to the current node; false when that is not allowed.
 * @param p (P*)
 * @param t (Element*)
 * @param mode (Str)
 * @return (bool)
 */
static bool shadow_root(P* p, Element* t, Str mode) {
    Element* host = cur(p)->e;
    if (!p->allow_shadow || p->stack.n == 1 || host->shadow || !can_host(host))
        return false;
    ShadowRoot* s              = (ShadowRoot*)shadow_attach(host, str_ieq(mode, S("closed")));
    s->delegates_focus         = el_has(t, ATOM("shadowrootdelegatesfocus"));
    s->serializable            = el_has(t, ATOM("shadowrootserializable"));
    s->clonable                = el_has(t, ATOM("shadowrootclonable"));
    s->manual_slots            = str_ieq(el_get(t, ATOM("shadowrootslotassignment")), S("manual"));
    s->declarative             = true;
    vec_last(&p->tmpls).target = &s->n;
    pin(s);
    return true;
}

/**
 * A name that no template can ask for stands for "none".
 * @param m (Marker*)
 * @return (Atom)
 */
static Atom marker_name(Marker* m) {
    if (m->name)
        return m->name;
    Buf b      = {0};
    bool named = pi_attr((const ProcInst*)m->n, S("name"), &b) && b.n;
    m->name    = atom(named ? buf_str(&b) : S("\xFF"));
    buf_free(&b);
    return m->name;
}

/**
 * The first marker in tree order under scope. The document's list of markers saves walking the tree
 * for every template.
 * @param scope (Node*)
 * @param name (Atom)
 * @return (Node*)
 */
static Node* find_marker(Node* scope, Atom name) {
    DocumentX* d = docx(scope->doc);
    Node* best   = NULL;
    int same     = 0;
    for (size_t i = 0; i < d->markers.n && same < 16; i++) {
        Node* m = d->markers.p[i].n;
        if (marker_name(&d->markers.p[i]) != name || !node_contains(scope, m))
            continue;
        same++;
        if (!best || node_compare_position(m, best) & 4)
            best = m;
    }
    if (same >= 16) {
        for (Node* n = scope->first; n; n = node_next(n, scope))
            if (n->type == NODE_PI && ((ProcInstX*)n)->marker &&
                marker_name(&d->markers.p[((ProcInstX*)n)->marker - 1]) == name) {
                best = n;
                break;
            }
    }
    return best;
}

/**
 * Tell whether a node is a processing instruction with this target.
 * @param n (const Node*)
 * @param target (Str)
 * @return (bool)
 */
static bool is_pi(const Node* n, Str target) {
    return n->type == NODE_PI && str_eq(((const ProcInst*)n)->target, target);
}

/**
 * Return the end marker of a range among the siblings, start itself for a single marker.
 * @param start (Node*)
 * @return (Node*)
 */
static Node* find_end(Node* start) {
    if (is_pi(start, S("marker")))
        return start;
    size_t nesting = 0;
    for (Node* n = start->next; n; n = n->next) {
        if (is_pi(n, S("start")))
            nesting++;
        else if (is_pi(n, S("end")) && !nesting--)
            return n;
    }
    return NULL;
}

/**
 * Direct the contents of a template at the marked range called name; false when absent.
 * @param p (P*)
 * @param name (Str)
 * @param at (Place)
 * @return (bool)
 */
static bool patch(P* p, Str name, Place at) {
    if (!name.n)
        return false;
    Node* scope   = at.parent;
    Element* body = as_el(scope);
    if (body && body == doc_body(scope->doc) && ((ElementX*)body)->on_stack && scope->parent)
        scope = scope->parent;
    Node* start = find_marker(scope, atom(name));
    if (!start)
        return false;
    Node *target = start->parent, *ns_node = target;
    if (ns_node->type == NODE_FRAGMENT) {
        Element* host = fragment_host(ns_node);
        ns_node       = host ? &host->n : p->ctx ? &p->ctx->n : NULL;
    }
    Namespace ns = NS_HTML;
    if (is_el(ns_node)) {
        const Element* e = (const Element*)ns_node;
        u16 cls          = tree_class(e);
        if (cls & (C_ANNOTATION | C_MATH_TEXT))
            return false;
        if (!(cls & C_HTML_POINT) && (e->ns == NS_SVG || e->ns == NS_MATHML))
            ns = e->ns;
    }
    Node* end = find_end(start);
    Tmpl* m   = &vec_last(&p->tmpls);
    m->target = target;
    m->start  = start;
    m->end    = end;
    m->ns     = ns;
    pin(target);
    pin(start);
    pin(end);
    if (start != end)
        while (start->next && start->next != end)
            node_remove(start->next);
    p->mode = m->mode = ns == NS_HTML ? M_IN_TEMPLATE : M_IN_BODY;
    return true;
}

/**
 * t is on the stack and has its entry in tmpls, but is not in the tree.
 * @param p (P*)
 * @param t (Element*)
 * @param at (Place)
 * @return (bool)
 */
bool template_prepare(P* p, Element* t, Place at) {
    Str mode = el_get(t, A_shadowrootmode);
    if (str_ieq(mode, S("open")) || str_ieq(mode, S("closed"))) {
        Open self = vec_pop(&p->stack);
        bool ok   = shadow_root(p, t, mode);
        vec_push(&p->stack, self);
        return ok;
    }
    return el_has(t, A_for) && patch(p, el_get(t, A_for), at);
}

/**
 * Remove the markers of a patched range and unpin the target when a template ends.
 * @param p (P*)
 * @param t (Element*)
 * @return (void)
 */
void template_finish(P* p, Element* t) {
    Tmpl m = vec_last(&p->tmpls);
    if (m.e != t)
        return;
    if (m.start) {
        if (m.start->parent)
            node_remove(m.start);
        if (m.end && m.end->parent)
            node_remove(m.end);
    }
    unpin(m.target);
    unpin(m.start);
    unpin(m.end);
    vec_last(&p->tmpls) = (Tmpl){.e = m.e, .mode = m.mode, .ns = NS_HTML};
}
