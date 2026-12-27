#include "../test.h"
#include "dom.h"

static Buf logb;
static bool logging;

/**
 * Append a node's tag to the log, or # and its type, or "-" for NULL.
 * @param n (const Node*)
 * @return (void)
 */
static void name_of(const Node* n) {
    if (!n)
        buf_puts(&logb, S("-"));
    else if (is_el(n))
        buf_puts(&logb, atom_str(((const Element*)n)->tag));
    else
        buf_printf(&logb, "#%d", n->type);
}

/**
 * Log an insertion (DomObserver.inserted).
 * @param ud (void*)
 * @param n (Node*)
 * @return (void)
 */
static void o_inserted(void* ud, Node* n) {
    UNUSED(ud);
    if (!logging)
        return;
    buf_puts(&logb, S("+"));
    name_of(n);
    buf_puts(&logb, S(" "));
}

/**
 * Log a removal with its old neighbours, and check that it is reported beforehand.
 * @param ud (void*)
 * @param n (Node*)
 * @param p (Node*)
 * @param prev (Node*)
 * @param next (Node*)
 * @return (void)
 */
static void o_removed(void* ud, Node* n, Node* p, Node* prev, Node* next) {
    UNUSED(ud);
    if (n->parent)
        CHECK(!"removed is called after removal");
    if (!logging)
        return;
    buf_puts(&logb, S("-"));
    name_of(n);
    buf_puts(&logb, S("("));
    name_of(p);
    buf_puts(&logb, S(","));
    name_of(prev);
    buf_puts(&logb, S(","));
    name_of(next);
    buf_puts(&logb, S(") "));
}

/**
 * Log an attribute change as name:old>new.
 * @param ud (void*)
 * @param e (Element*)
 * @param a (const Attr*)
 * @param old (Str)
 * @param had (bool)
 * @return (void)
 */
static void o_attr(void* ud, Element* e, const Attr* a, Str old, bool had) {
    UNUSED(ud);
    UNUSED(e);
    if (logging)
        buf_printf(&logb, STR_FMT ":" STR_FMT ">" STR_FMT " ", STR_ARG(atom_str(a->name)),
                   STR_ARG(had ? old : S("none")), STR_ARG(a->value.p ? a->value : S("none")));
}

/**
 * Return the log without its last space and start a new one; valid until the next call.
 * @return (Str)
 */
static Str take(void) {
    static Buf last;
    Buf t  = last;
    last   = logb;
    logb   = t;
    logb.n = 0;
    return last.n ? str_n(last.p, last.n - 1) : S("");
}

/**
 * Replace out by the UTF-16 units of s.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void to16(Str s, Buf* out) {
    u16* u   = xmalloc((s.n + 1) * 2);
    size_t n = utf8_to_utf16(s, u);
    out->n   = 0;
    buf_put(out, (char*)u, n * 2);
    free(u);
}

static Text* mirrored;
static Buf mirror;

/**
 * Log a text change, and check that its offsets turn the mirror into the new text.
 * @param ud (void*)
 * @param t (Text*)
 * @param off (u32)
 * @param removed (u32)
 * @param added (u32)
 * @param old (Str)
 * @return (void)
 */
static void o_text(void* ud, Text* t, u32 off, u32 removed, u32 added, Str old) {
    UNUSED(ud);
    if (logging)
        buf_printf(&logb, "text %u-%u+%u ", off, removed, added);
    if (t != mirrored)
        return;
    Buf o = {0}, now = {0}, want = {0};
    to16(old, &o);
    to16(buf_str(&t->data), &now);
    CHECK(o.n == mirror.n && (!o.n || !memcmp(o.p, mirror.p, o.n)));
    CHECK((size_t)(off + removed) * 2 <= o.n && (size_t)(off + added) * 2 <= now.n);
    buf_put(&want, o.p, off * 2);
    buf_put(&want, now.p + off * 2, added * 2);
    buf_put(&want, o.p + (off + removed) * 2, o.n - (off + removed) * 2);
    CHECK(want.n == now.n && (!now.n || !memcmp(want.p, now.p, now.n)));
    mirror.n = 0;
    buf_put(&mirror, now.p, now.n);
    buf_free(&o);
    buf_free(&now);
    buf_free(&want);
}

static int freed, slot_changes;

/**
 * Count a freed node.
 * @param ud (void*)
 * @param n (Node*)
 * @return (void)
 */
static void o_freed(void* ud, Node* n) {
    UNUSED(ud);
    UNUSED(n);
    freed++;
}

/**
 * Count a changed slot.
 * @param ud (void*)
 * @param s (Element*)
 * @return (void)
 */
static void o_slot(void* ud, Element* s) {
    UNUSED(ud);
    UNUSED(s);
    slot_changes++;
}

static u32 moved[3];

/**
 * Record the offsets of a text move, and count it.
 * @param ud (void*)
 * @param f (Text*)
 * @param fo (u32)
 * @param t (Text*)
 * @param to (u32)
 * @return (void)
 */
static void o_moved(void* ud, Text* f, u32 fo, Text* t, u32 to) {
    UNUSED(ud);
    UNUSED(f);
    UNUSED(t);
    moved[0]++;
    moved[1] = fo;
    moved[2] = to;
}

/**
 * Create a document watched by all observers of this test.
 * @return (Document*)
 */
static Document* new_doc(void) {
    Document* d = doc_new(true);
    doc_observe(d, (DomObserver){.inserted     = o_inserted,
                                 .removed      = o_removed,
                                 .attr_changed = o_attr,
                                 .text_changed = o_text,
                                 .node_freed   = o_freed,
                                 .slot_changed = o_slot,
                                 .text_moved   = o_moved});
    return d;
}

/**
 * Create a detached HTML element.
 * @param d (Document*)
 * @param t (Atom)
 * @return (Element*)
 */
static Element* el(Document* d, Atom t) { return el_new(d, NS_HTML, t); }

/**
 * Serialize a node with itself included; valid until the next call.
 * @param n (const Node*)
 * @return (Str)
 */
static Str dump(const Node* n) {
    static Buf b;
    b.n = 0;
    html_serialize(n, true, &b);
    return buf_str(&b);
}

/**
 * Parse html as the content of a new detached div, declarative shadow roots included.
 * @param d (Document*)
 * @param html (const char*)
 * @return (Element*)
 */
static Element* parse(Document* d, const char* html) {
    Element* div = el(d, T_div);
    node_append(&div->n, html_parse_fragment(d, div, str_c(html), false, true));
    return div;
}

#define N(x) (&(x)->n)

/**
 * Check which insertions are allowed, and the exception of those that are not.
 * @param d (Document*) holding html, which holds body with a text
 * @param html (Element*)
 * @param body (Element*)
 * @param a (Element*) detached
 * @param b (Element*) detached
 * @return (void)
 */
static void insertion_rules(Document* d, Element* html, Element* body, Element* a, Element* b) {
    CHECK(!node_can_insert(N(body), N(a), NULL, NULL));
    CHECK_STR(str_c(node_can_insert(N(body), N(html), NULL, NULL)), S("HierarchyRequestError"));
    CHECK_STR(str_c(node_can_insert(N(body), N(body), NULL, NULL)), S("HierarchyRequestError"));
    CHECK_STR(str_c(node_can_insert(N(body), N(a), N(b), NULL)), S("NotFoundError"));
    CHECK_STR(str_c(node_can_insert(body->n.first, N(a), NULL, NULL)), S("HierarchyRequestError"));
    CHECK_STR(str_c(node_can_insert(N(d), N(a), NULL, NULL)), S("HierarchyRequestError"));
    CHECK(!node_can_insert(N(d), N(a), NULL, N(html)));
    CHECK_STR(str_c(node_can_insert(N(d), text_new(d, S("x")), NULL, NULL)),
              S("HierarchyRequestError"));
    Node* dt = doctype_new(d, S("html"), S(""), S(""));
    CHECK(node_can_insert(N(d), dt, NULL, NULL) && !node_can_insert(N(d), dt, N(html), NULL) &&
          node_can_insert(N(body), dt, NULL, NULL));
    node_insert(N(d), dt, N(html));
    CHECK(node_can_insert(N(d), comment_new(d, S("")), NULL, NULL) == NULL);
    CHECK(node_can_insert(N(d), N(d), NULL, NULL) != NULL);
}

/**
 * Check positions, containment and roots, for a and b in body and for a detached element.
 * @param d (Document*)
 * @param body (Element*)
 * @param a (Element*)
 * @param b (Element*)
 * @return (void)
 */
static void positions(Document* d, Element* body, Element* a, Element* b) {
    node_append(N(body), N(a));
    node_append(N(body), N(b));
    CHECK(node_compare_position(N(a), N(b)) == 4 && node_compare_position(N(b), N(a)) == 2 &&
          node_compare_position(N(a), N(a)) == 0);
    CHECK(node_compare_position(N(body), N(a)) == 20 && node_compare_position(N(a), N(body)) == 10);
    Element* lone = el(d, T_i);
    u32 x = node_compare_position(N(a), N(lone)), y = node_compare_position(N(lone), N(a));
    CHECK((x & 1) && (x & 32) && (y & 1) && (x & 6) != (y & 6) &&
          x == node_compare_position(N(a), N(lone)));
    CHECK(node_contains(N(body), N(a)) && node_contains(N(a), N(a)) &&
          !node_contains(N(a), N(body)) && node_root(N(a)) == N(d) &&
          node_root(N(lone)) == N(lone));
}

/**
 * Check that adoption moves the contents of templates along, to the other document's inert one.
 * @param d (Document*) freed
 * @param body (Element*)
 * @param a (Element*) in body
 * @return (void)
 */
static void adoption(Document* d, Element* body, Element* a) {
    Element *tp = el(d, T_template), *in = el(d, T_div);
    node_append(tp->content, N(in));
    CHECK(in->n.doc != d && tp->content->doc == in->n.doc);
    CHECK(node_can_insert(N(in), N(tp), NULL, NULL) != NULL);
    Document* e = doc_new(true);
    node_adopt(N(tp), e);
    CHECK(tp->n.doc == e && in->n.doc == e->template_doc && in->n.doc->template_owner == e);
    node_adopt(N(body), e);
    CHECK(!body->n.parent && a->n.doc == e && !a->n.in_document);
    doc_free(d);
    CHECK_STR(dump(N(body)), S("<body>t<a href=\"\" class=\" x\ty  x \"></a><b></b></body>"));
    doc_free(e);
}

/**
 * Check insertion, moves, fragments, attributes and what the observer is told.
 * @return (void)
 */
static void tree(void) {
    Document* d   = new_doc();
    logging       = true;
    Element *html = el(d, T_html), *body = el(d, T_body), *a = el(d, T_a), *b = el(d, T_b);
    u64 v = d->version;
    node_append(N(d), N(html));
    CHECK(d->version > v && html->n.in_document && !body->n.in_document);
    node_append(N(html), N(body));
    node_append(N(body), N(b));
    node_insert(N(body), N(a), N(b));
    CHECK_STR(take(), S("+html +body +b +a"));
    node_append(N(body), N(a));
    CHECK_STR(take(), S("-a(body,-,b) +a"));
    CHECK(doc_element(d) == html && doc_body(d) == body && !doc_head(d));
    Node* f = fragment_new(d);
    node_append(f, text_new(d, S("x")));
    node_append(f, comment_new(d, S("c")));
    take();
    node_insert(N(body), f, N(a));
    CHECK(!f->first && node_index(N(a)) == 3);
    CHECK_STR(dump(N(body)), S("<body><b></b>x<!--c--><a></a></body>"));
    take();
    node_insert(N(body), N(a), N(a));
    CHECK(node_index(N(a)) == 3);
    take();
    el_set(a, A_href, S("1"));
    el_set(a, A_href, S("2"));
    el_remove_attr(a, A_href);
    el_remove_attr(a, A_href);
    CHECK_STR(take(), S("href:none>1 href:1>2 href:2>none"));
    CHECK(!el_get(a, A_href).p && !el_has(a, A_href));
    el_set(a, A_href, S(""));
    CHECK(el_get(a, A_href).p && !el_get(a, A_href).n);
    el_set(a, A_class, S(" x\ty  x "));
    CHECK(el_has_class(a, atom(S("x"))) && el_has_class(a, atom(S("y"))) &&
          !el_has_class(a, atom(S("z"))));
    node_set_text_content(N(body), S("t"));
    CHECK_STR(dump(N(body)), S("<body>t</body>"));
    Buf t = {0};
    node_text_content(N(html), &t);
    CHECK_STR(buf_str(&t), S("t"));
    buf_free(&t);
    logging = false;
    take();
    insertion_rules(d, html, body, a, b);
    positions(d, body, a, b);
    adoption(d, body, a);
}

/**
 * Check id lookup through attribute changes, duplicates, removal and shadow trees.
 * @return (void)
 */
static void ids(void) {
    Document* d = new_doc();
    Element *r = el(d, T_html), *a = el(d, T_a), *b = el(d, T_b);
    Atom x = atom(S("x")), y = atom(S("y"));
    node_append(N(d), N(r));
    el_set(a, A_id, S("x"));
    el_set(b, A_id, S("x"));
    CHECK(!doc_by_id(d, x));
    node_append(N(r), N(b));
    CHECK(doc_by_id(d, x) == b);
    node_insert(N(r), N(a), N(b));
    CHECK(doc_by_id(d, x) == a);
    el_set(a, A_id, S("y"));
    CHECK(doc_by_id(d, x) == b && doc_by_id(d, y) == a && a->id == y);
    node_remove(N(b));
    CHECK(!doc_by_id(d, x));
    el_remove_attr(a, A_id);
    CHECK(!doc_by_id(d, y) && !a->id);
    Node* s = shadow_attach(a, false);
    node_append(s, N(b));
    CHECK(b->n.in_document && b->n.in_shadow && !doc_by_id(d, x));
    doc_free(d);
}

/**
 * Check that detached trees are freed as a whole, and not while a node is pinned.
 * @return (void)
 */
static void collection(void) {
    Document* d = new_doc();
    Element *r = el(d, T_html), *a = parse(d, "<p>1<b>2</b><template><i>3</i></template></p>");
    node_append(N(d), N(r));
    node_append(N(r), N(a));
    dom_collect_detached(d);
    freed = 0;
    CHECK(dom_collect_detached(d) == 0 && !freed);
    node_remove(N(a));
    Node* deep = a->n.first->first->next->first;
    deep->pins++;
    CHECK(dom_collect_detached(d) == 0);
    deep->pins--;
    CHECK(dom_collect_detached(d) == 9 && freed == 9);
    Element* h = el(d, T_div);
    Node* s    = shadow_attach(h, false);
    node_append(s, N(el(d, T_i)));
    s->first->pins++;
    CHECK(dom_collect_detached(d) == 0);
    s->first->pins--;
    CHECK(dom_collect_detached(d) >= 2);
    doc_free(d);
}

/**
 * Check cloning, equality, clonable shadow roots and cloning into another document.
 * @return (void)
 */
static void clones(void) {
    Document* d = new_doc();
    Element* a  = parse(d, "<p id=x class=\"a b\">t<!--c--><svg xlink:href=q "
                            "viewBox=1></svg><template><i>in</i></template><?pi data?></p>");
    Node* c     = node_clone(N(a), d, true);
    CHECK(node_is_equal(c, N(a)) && c != N(a) && !c->parent);
    CHECK_STR(dump(c),
              S("<div><p id=\"x\" class=\"a b\">t<!--c--><svg xlink:href=\"q\" "
                "viewBox=\"1\"></svg><template><i>in</i></template><?pi data?></p></div>"));
    el_set((Element*)c->first, A_class, S("a"));
    CHECK(!node_is_equal(c, N(a)));
    CHECK(!node_clone(N(a), d, false)->first);
    Element *p = el(d, T_p), *q = el(d, T_p), *r = el_new(d, NS_SVG, T_p);
    el_set(p, A_id, S("1"));
    el_set(p, A_class, S("2"));
    el_set(q, A_class, S("2"));
    el_set(q, A_id, S("1"));
    CHECK(node_is_equal(N(p), N(q)) && !node_is_equal(N(el(d, T_p)), N(r)));
    Element* h  = parse(d, "<p><template shadowrootmode=open "
                            "shadowrootclonable><slot></slot><b>s</b></template>l</p><p><template "
                            "shadowrootmode=open>n</template></p>");
    Element *k  = (Element*)node_clone(h->n.first, d, false),
            *no = (Element*)node_clone(h->n.last, d, true);
    CHECK(k->shadow && k->shadow != ((Element*)h->n.first)->shadow && !k->n.first &&
          k->shadow->first->next && !no->shadow);
    Document* e = doc_new(true);
    c           = node_clone(N(a), e, true);
    CHECK(c->doc == e && c->first->doc == e);
    doc_free(e);
    doc_free(d);
}

/**
 * Check slot assignment, the flat tree and manual slots.
 * @return (void)
 */
static void slots(void) {
    Document* d = new_doc();
    Element *
        r = el(d, T_html),
       *h = parse(
           d,
           "<template shadowrootmode=open><p><slot name=a>fa</slot><slot>fb</slot></p></template>");
    h             = parse(d, "<div><template shadowrootmode=open><p><slot "
                                         "name=a>fa</slot><slot>fb</slot></p></template><i slot=a></i>t<b></b><u "
                                         "slot=none></u></div>");
    Element* host = (Element*)h->n.first;
    node_append(N(d), N(r));
    node_append(N(r), N(h));
    Node *i = host->n.first, *t = i->next, *b = t->next, *u = b->next, *p = host->shadow->first;
    Element *sa = (Element*)p->first, *sb = (Element*)p->last;
    CHECK(slot_assigned(i) == sa && slot_assigned(t) == sb && slot_assigned(b) == sb &&
          !slot_assigned(u));
    CHECK(slot_first(sb) == t && slot_next(t) == b && !slot_next(b));
    CHECK(flat_first(N(host)) == p && flat_parent(p) == N(host) && flat_parent(i) == N(sa) &&
          flat_first(N(sa)) == i && !flat_next(i) && !flat_parent(u));
    CHECK(!flat_parent(sa->n.first));
    slot_changes = 0;
    el_set((Element*)i, A_slot, S(""));
    CHECK(slot_assigned(i) == sb && slot_first(sb) == i && flat_first(N(sa)) == sa->n.first &&
          slot_changes >= 2);
    node_remove(N(sb));
    CHECK(!slot_assigned(i) && !slot_first(sb));
    node_insert(p, N(sb), N(sa));
    el_remove_attr(sa, A_name);
    CHECK(slot_assigned(i) == sb && !slot_first(sa));
    node_append(p, N(sb));
    CHECK(slot_assigned(i) == sa && !slot_first(sb));
    ShadowRoot* m   = (ShadowRoot*)shadow_attach((Element*)b, true);
    m->manual_slots = true;
    Element* ms     = el(d, T_slot);
    node_append(N(m), N(ms));
    Node *k1 = text_new(d, S("1")), *k2 = text_new(d, S("2"));
    node_append(b, k1);
    node_append(b, k2);
    CHECK(!slot_assigned(k1));
    slot_assign(ms, (Node*[]){k2, k1}, 2);
    CHECK(slot_first(ms) == k2 && slot_next(k2) == k1 && slot_assigned(k1) == ms);
    node_remove(k2);
    CHECK(slot_first(ms) == k1 && !slot_assigned(k2));
    Element *a = el(d, T_div), *z = el(d, T_div), *inner = el(d, T_slot), *outer = el(d, T_slot);
    node_append(N(r), N(a));
    node_append(shadow_attach(a, false), N(z));
    node_append(shadow_attach(z, false), N(inner));
    node_append(N(a), text_new(d, S("light")));
    node_append(N(z), N(outer));
    CHECK(slot_first(inner) == N(outer));
    CHECK(!slot_next(N(outer)));
    CHECK(slot_first(outer) == a->n.first);
    doc_free(d);
}

/**
 * Tell whether a node says that something below it is dirty.
 * @param n (const Node*)
 * @return (bool)
 */
static bool child_bits(const Node* n) {
    return n->dirty_child_style || n->dirty_child_tree || n->dirty_child_layout;
}

/**
 * Clear all dirty bits of a tree and its shadow trees.
 * @param n (Node*)
 * @return (void)
 */
static void clean(Node* n) {
    for (Node* k = n; k; k = node_next(k, n)) {
        k->dirty_style = k->dirty_child_style = k->dirty_layout = k->dirty_child_layout =
            k->dirty_tree = k->dirty_child_tree = 0;
        if (is_el(k) && ((Element*)k)->shadow)
            clean(((Element*)k)->shadow);
    }
}

/**
 * Check which dirty bits each kind of change sets, and how far up they go.
 * @return (void)
 */
static void dirt(void) {
    Document* d = new_doc();
    Element *r = el(d, T_html), *a = el(d, T_a), *b = el(d, T_b), *off = el(d, T_i);
    node_append(N(d), N(r));
    node_append(N(r), N(a));
    node_append(N(a), N(b));
    CHECK(b->n.dirty_style && b->n.dirty_layout && b->n.dirty_tree && child_bits(N(d)));
    Node* t = text_new(d, S("x"));
    node_append(N(b), t);
    clean(N(d));
    text_set((Text*)t, S("y"));
    CHECK(t->dirty_layout && t->dirty_tree && a->n.dirty_child_layout && d->n.dirty_child_tree &&
          !a->n.dirty_child_style);
    clean(N(d));
    el_set(b, A_class, S("q"));
    CHECK(b->n.dirty_style && a->n.dirty_child_style && r->n.dirty_child_style &&
          d->n.dirty_child_style && !a->n.dirty_style);
    clean(N(d));
    el_set_state(b, EL_HOVER, true);
    CHECK((b->state & EL_HOVER) && b->n.dirty_style);
    clean(N(d));
    el_set_state(b, EL_HOVER, true);
    CHECK(!b->n.dirty_style);
    el_set(off, A_class, S("q"));
    CHECK(!off->n.dirty_style && !child_bits(N(d)));
    node_remove(N(b));
    CHECK(a->n.dirty_tree && d->n.dirty_child_tree);
    Node *s = shadow_attach(a, false), *in = N(el(d, T_u));
    node_append(s, in);
    clean(N(d));
    el_set((Element*)in, A_class, S("z"));
    CHECK(in->dirty_style && d->n.dirty_child_style);
    CHECK(a->n.dirty_child_style && !s->dirty_child_style);
    clean(N(d));
    node_remove(in);
    CHECK(a->n.dirty_tree && a->n.dirty_layout && r->n.dirty_child_tree);
    doc_free(d);
}

/**
 * Check text edits in UTF-16 offsets, split surrogate pairs, splitting and normalizing.
 * @return (void)
 */
static void text(void) {
    Document* d = new_doc();
    Text* t     = (Text*)text_new(d, S("a\xF0\x9F\x98\x80z"));
    CHECK(text_len16(t) == 4);
    text_replace(t, 1, 2, S("b"));
    CHECK_STR(buf_str(&t->data), S("abz"));
    text_set(t, S("a\xF0\x9F\x98\x80z"));
    text_replace(t, 2, 1, S("-"));
    CHECK_STR(buf_str(&t->data), S("a\xED\xA0\xBD-z"));
    text_replace(t, 2, 1, S("\xED\xB8\x80"));
    CHECK_STR(buf_str(&t->data), S("a\xF0\x9F\x98\x80z"));
    text_replace(t, 100, 100, S("!"));
    CHECK_STR(buf_str(&t->data), S("a\xF0\x9F\x98\x80z!"));
    Element* p = el(d, T_p);
    node_append(N(p), N(t));
    moved[0] = 0;
    Text* u  = (Text*)text_split(t, 2);
    CHECK_STR(buf_str(&t->data), S("a\xED\xA0\xBD"));
    CHECK_STR(buf_str(&u->data), S("\xED\xB8\x80z!"));
    CHECK(t->n.next == N(u) && moved[0] == 1 && moved[1] == 2 && moved[2] == 0);
    node_append(N(p), text_new(d, S("")));
    node_append(N(p), N(el(d, T_b)));
    node_append(N(p), text_new(d, S("")));
    node_normalize(N(p));
    CHECK_STR(dump(N(p)), S("<p>a\xF0\x9F\x98\x80z!<b></b></p>"));
    CHECK(p->n.first == N(t) && t->n.next->type == NODE_ELEMENT && !t->n.next->next);
    Buf v        = {0};
    ProcInst* pi = (ProcInst*)pi_new(d, S("marker"), S(" name=\"a &amp; b\" x='1'"));
    CHECK(pi_attr(pi, S("name"), &v));
    CHECK(pi_attr(pi, S("x"), &v));
    CHECK(!pi_attr(pi, S("y"), &v));
    buf_free(&v);
    Text* big = (Text*)text_new(d, S("\xC3\xA9"));
    for (int i = 0; i < 300000; i++)
        text_replace(big, SIZE_MAX, 0, S("x"));
    CHECK(text_len16(big) == 300001);
    doc_free(d);
}

static u64 seed = 88172645463325252u;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return (u32)(seed >> 20) % n;
}

static const char* const words[] = {"a", "b", "", "c"};

/**
 * Return a random word used for ids and slot names.
 * @return (Str)
 */
static Str word(void) { return str_c(words[rnd(4)]); }

/**
 * Return the length of s in UTF-16 units.
 * @param s (Str)
 * @return (size_t)
 */
static size_t len16(Str s) {
    const char *p = s.p, *e = s.p + s.n;
    size_t n = 0;
    while (p < e)
        n += utf8_next(&p, e) > 0xFFFF ? 2 : 1;
    return n;
}

/**
 * Return the slot a node belongs to by searching its host's shadow tree, or NULL.
 * @param n (Node*)
 * @return (Element*)
 */
static Element* want_slot(Node* n) {
    if (!is_el(n->parent) || !((Element*)n->parent)->shadow || !(is_el(n) || is_text(n)))
        return NULL;
    ShadowRoot* s = (ShadowRoot*)((Element*)n->parent)->shadow;
    Str name      = is_el(n) ? el_get((Element*)n, A_slot) : S("");
    for (Node* k = s->n.first; k; k = node_next(k, N(s)))
        if (el_is(k, T_slot) && str_eq(el_get((Element*)k, A_name), name))
            return (Element*)k;
    return NULL;
}

/**
 * Check that the flat tree children of an element are its shadow tree, slotted nodes or children.
 * @param x (Node*) an element
 * @param root (Node*) of its tree
 * @return (bool)
 */
static bool flat_children_ok(Node* x, Node* root) {
    Element* e = (Element*)x;
    Node* f    = flat_first(x);
    bool ok    = true;
#define NEXT(want)                                                                                 \
    do {                                                                                           \
        ok = ok && f == (want) && flat_parent(f) == x;                                             \
        if (f)                                                                                     \
            f = flat_next(f);                                                                      \
    } while (0)
    if (e->shadow) {
        for (Node* c = e->shadow->first; c; c = c->next)
            NEXT(c);
    } else {
        bool any = false;
        if (el_is(x, T_slot) && x->in_shadow) {
            Node* s = slot_first(e);
            for (Node* c = ((ShadowRoot*)root)->host->n.first; c; c = c->next)
                if (want_slot(c) == e) {
                    any = true;
                    ok  = ok && s == c;
                    if (s)
                        s = slot_next(s);
                    NEXT(c);
                }
            ok = ok && !s;
        }
        if (!any)
            for (Node* c = x->first; c; c = c->next)
                NEXT(c);
    }
#undef NEXT
    return ok && !f;
}

/**
 * Check one node: its links, flags, text length, slot, id and flat tree children.
 * @param x (Node*)
 * @return (bool)
 */
static bool node_ok(Node* x) {
    Node* root = x;
    bool ok    = !x->first == !x->last;
    for (Node *c = x->first, *prev = NULL; c; prev = c, c = c->next)
        ok = ok && c->parent == x && c->prev == prev && c->doc == x->doc &&
             (c->next || x->last == c);
    while (root->parent)
        root = root->parent;
    ok        = ok && x->in_shadow == (root->is_shadow_root ? 1 : 0) && node_root(x) == root;
    Node* top = root;
    while (top->is_shadow_root) {
        top = N(((ShadowRoot*)top)->host);
        while (top->parent)
            top = top->parent;
    }
    ok = ok && x->in_document == (top->type == NODE_DOCUMENT) && node_root_composed(x) == top;
    if (is_text(x))
        ok = ok && text_len16((Text*)x) == len16(buf_str(&((Text*)x)->data));
    Element *w = want_slot(x), *g = slot_assigned(x);
    ok = ok && g == w;
    if (is_el(x)) {
        Str id = el_get((Element*)x, A_id);
        ok     = ok && ((Element*)x)->id == (id.n ? atom(id) : 0) && flat_children_ok(x, root);
    }
    return ok;
}

/**
 * Check links, flags, slots, ids and flat tree of all nodes against slow versions.
 * @param d (Document*)
 * @param ns (Node**)
 * @param n (size_t)
 * @return (void)
 */
static void verify(Document* d, Node** ns, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (!ns[i])
            continue;
        bool ok = node_ok(ns[i]);
        CHECK(ok);
        if (!ok) {
            fprintf(stderr, "node %zu type %d\n", i, ns[i]->type);
            exit(1);
        }
    }
    for (int w = 0; w < 4; w++)
        if (words[w][0]) {
            Atom a        = atom(str_c(words[w]));
            Element* want = NULL;
            for (Node* k = N(d); k && !want; k = node_next(k, N(d)))
                if (is_el(k) && ((Element*)k)->id == a)
                    want = (Element*)k;
            CHECK(doc_by_id(d, a) == want);
        }
}

/**
 * Insert b into a before a random child, when that is allowed.
 * @param a (Node*)
 * @param b (Node*)
 * @return (void)
 */
static void random_insert(Node* a, Node* b) {
    Node* before = a->first && rnd(2) ? a->first : NULL;
    while (before && rnd(2) && before->next)
        before = before->next;
    if (!node_can_insert(a, b, before, NULL))
        node_insert(a, b, before);
}

/**
 * Set a random word as an attribute of a, or remove it in one case of three.
 * @param a (Node*) skipped unless it is an element
 * @param name (Atom)
 * @return (void)
 */
static void random_attr(Node* a, Atom name) {
    if (!is_el(a))
        return;
    if (rnd(3))
        el_set((Element*)a, name, word());
    else
        el_remove_attr((Element*)a, name);
}

/**
 * Replace six random ranges of a text, compared with a UTF-16 mirror, and perhaps split it.
 * @param t (Text*)
 * @return (void)
 */
static void random_text_edits(Text* t) {
    static const char* const bits[] = {
        "x", "\xC3\xA9", "\xF0\x9F\x98\x80", "\xED\xA0\xBD", "\xED\xB8\x80", "yz", ""};
    mirrored = t;
    to16(buf_str(&t->data), &mirror);
    for (int k = 0; k < 6; k++) {
        u32 len = (u32)text_len16(t);
        text_replace(t, rnd(len + 2), rnd(4), str_c(bits[rnd(7)]));
    }
    if (rnd(2))
        text_split(t, rnd((u32)text_len16(t) + 1));
    mirrored = NULL;
}

enum { MAXN = 40 };

/**
 * Do one random thing to a tree: insert, remove, set an attribute, edit a text, clone or collect.
 * @param d (Document*)
 * @param ns (Node**) nodes to choose from; a new shadow root is added
 * @param count (size_t*) of ns, below MAXN
 * @return (void)
 */
static void random_op(Document* d, Node** ns, size_t* count) {
    size_t n = *count;
    Node *a = ns[rnd((u32)n)], *b = ns[rnd((u32)n)];
    switch (rnd(12)) {
    case 0:
    case 1:
    case 2:
    case 3:
        random_insert(a, b);
        break;
    case 4:
        if (b->parent)
            node_remove(b);
        break;
    case 5:
        if (is_el(a))
            el_set((Element*)a, A_id, word());
        break;
    case 6:
        random_attr(a, A_slot);
        break;
    case 7:
        random_attr(a, A_name);
        break;
    case 8:
        if (el_is(a, T_div) && !((Element*)a)->shadow && n < MAXN) {
            ns[n] = shadow_attach((Element*)a, rnd(2));
            ns[n++]->pins++;
        }
        break;
    case 9:
        if (is_text(a))
            random_text_edits((Text*)a);
        break;
    case 10: {
        if (a->is_shadow_root)
            break;
        Node* c = node_clone(a, d, true);
        CHECK(node_is_equal(c, a));
        if (c->type == NODE_DOCUMENT)
            doc_free((Document*)c);
        break;
    }
    case 11:
        dom_collect_detached(d);
        break;
    }
    *count = n;
}

/**
 * Apply random tree operations to documents and verify each one along the way.
 * @param rounds (int)
 * @return (void)
 */
static void random_ops(int rounds) {
    static const Atom tags[] = {T_div, T_slot, T_slot, T_p, T_b, T_template};
    for (int r = 0; r < rounds; r++) {
        Document* d = new_doc();
        Node* ns[MAXN];
        size_t n = 0;
        ns[n++]  = N(d);
        for (int i = 0; i < 24; i++)
            ns[n++] = i % 4 == 3 ? text_new(d, S("t")) : N(el(d, tags[rnd(6)]));
        for (size_t i = 0; i < n; i++)
            ns[i]->pins++;
        for (int step = 0; step < 60; step++) {
            random_op(d, ns, &n);
            verify(d, ns, n);
        }
        for (size_t i = 0; i < n; i++)
            ns[i]->pins--;
        doc_free(d);
    }
}

/**
 * Test the DOM tree; an argument sets the number of random rounds.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    tree();
    ids();
    collection();
    clones();
    slots();
    dirt();
    text();
    random_ops(argc > 1 ? atoi(argv[1]) : 1500);
    buf_free(&logb);
    buf_free(&mirror);
    TEST_DONE();
}
