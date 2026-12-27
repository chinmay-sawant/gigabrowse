#include "flat.h"

/**
 * Return the length of a node: UTF-16 units of text, else the number of children.
 * @param n (const Node*)
 * @return (u32)
 */
u32 node_len(const Node* n) {
    if (is_text(n) || n->type == NODE_COMMENT || n->type == NODE_PI)
        return (u32)text_len16((const Text*)n);
    u32 k = 0;
    for (const Node* c = n->first; c; c = c->next)
        k++;
    return k;
}

/**
 * Compare two points of one tree by tree order: -1, 0 or 1.
 * @param a (DomPoint)
 * @param b (DomPoint)
 * @return (int)
 */
int point_cmp(DomPoint a, DomPoint b) {
    if (a.node == b.node)
        return a.off < b.off ? -1 : a.off > b.off;
    u32 rel = node_compare_position(a.node, b.node);
    if (rel & 16) {
        const Node* c = b.node;
        while (c->parent != a.node)
            c = c->parent;
        return node_index(c) < a.off ? 1 : -1;
    }
    if (rel & 8) {
        const Node* c = a.node;
        while (c->parent != b.node)
            c = c->parent;
        return node_index(c) < b.off ? -1 : 1;
    }
    return rel & 4 ? -1 : 1;
}

/**
 * Tell whether two points are equal.
 * @param a (DomPoint)
 * @param b (DomPoint)
 * @return (bool)
 */
static bool same(DomPoint a, DomPoint b) { return a.node == b.node && a.off == b.off; }

/**
 * Across shadow trees points are compared where their trees meet.
 * @param v (View*)
 * @param a (DomPoint*)
 * @param b (DomPoint*)
 * @return (bool)
 */
static bool order(View* v, DomPoint* a, DomPoint* b) {
    if (!a->node || !b->node || a->node->doc != v->doc || b->node->doc != v->doc ||
        !a->node->in_document || !b->node->in_document)
        return false;
    if (node_root(a->node) == node_root(b->node)) {
        if (point_cmp(*a, *b) > 0) {
            DomPoint t = *a;
            *a         = *b;
            *b         = t;
        }
        return true;
    }
    Node *ra = NULL, *rb = NULL;
    for (Node* x = a->node; x && !ra; x = flat_parent(x))
        for (Node* y = b->node; y; y = flat_parent(y))
            if (flat_parent(x) && flat_parent(x) == flat_parent(y)) {
                ra = x;
                rb = y;
                break;
            }
    if (!ra)
        return false;
    for (Node* n = ra; n; n = flat_next(n))
        if (n == rb)
            return true;
    DomPoint t = *a;
    *a         = *b;
    *b         = t;
    return true;
}

/**
 * Store the ends of the selection in tree order; false when it is empty or collapsed.
 * @param v (View*)
 * @param s (DomPoint*)
 * @param e (DomPoint*)
 * @return (bool)
 */
bool sel_range(View* v, DomPoint* s, DomPoint* e) {
    DomPoint a = v->anchor, b = v->caret;
    if (!a.node || !b.node || same(a, b) || !order(v, &a, &b))
        return false;
    *s = a;
    *e = b;
    return true;
}

/**
 * Store the anchor and focus of the selection; null nodes when there is none.
 * @param p (Page*)
 * @param anchor (DomPoint*)
 * @param focus (DomPoint*)
 * @return (void)
 */
void page_selection(Page* p, DomPoint* anchor, DomPoint* focus) {
    *anchor = p->v->anchor;
    *focus  = p->v->caret;
}

/**
 * Set the selection and repaint, without telling script. A node of another document, which could go
 * unseen, leaves it empty.
 * @param v (View*)
 * @param a (DomPoint)
 * @param f (DomPoint)
 * @return (void)
 */
static void sel_put(View* v, DomPoint a, DomPoint f) {
    if ((a.node && a.node->doc != v->doc) || (f.node && f.node->doc != v->doc))
        a = f = (DomPoint){0};
    if (same(v->anchor, a) && same(v->caret, f))
        return;
    v->anchor          = a;
    v->caret           = f;
    ui_of(v)->spans.ok = false;
    page_mark_dirty(v->p);
}

/**
 * Set the selection for script.
 * @param p (Page*)
 * @param a (DomPoint)
 * @param f (DomPoint)
 * @return (void)
 */
void page_set_selection(Page* p, DomPoint a, DomPoint f) {
    View* v = p->v;
    if (!live(v))
        return;
    ui_of(v)->goal = false;
    sel_put(v, a, f);
}

/**
 * Set the selection for the user, letting script see the change.
 * @param v (View*)
 * @param a (DomPoint)
 * @param f (DomPoint)
 * @return (void)
 */
void sel_set(View* v, DomPoint a, DomPoint f) {
    if (!live(v) || (same(v->anchor, a) && same(v->caret, f)))
        return;
    sel_put(v, a, f);
    pointer_of(v->p)->blink0 = now_ms();
    if (v->web)
        web_microtasks(v->web);
}

/**
 * Move one end of the selection for a node that was inserted or removed.
 * @param v (View*)
 * @param p (DomPoint*)
 * @param n (Node*)
 * @param parent (Node*)
 * @param prev (Node*)
 * @param inserted (bool)
 * @return (void)
 */
static void fix(View* v, DomPoint* p, Node* n, Node* parent, Node* prev, bool inserted) {
    if (!p->node)
        return;
    if (!inserted && node_contains(n, p->node)) {
        *p                 = (DomPoint){parent, prev ? node_index(prev) + 1 : 0};
        ui_of(v)->spans.ok = false;
        return;
    }
    if (p->node != parent)
        return;
    u32 at = prev ? node_index(prev) + 1 : 0;
    if (p->off > at) {
        if (inserted)
            p->off++;
        else
            p->off--;
    }
}

/**
 * Keep the selection right when a node is inserted into or removed from parent.
 * @param v (View*)
 * @param n (Node*)
 * @param parent (Node*)
 * @param prev (Node*)
 * @param inserted (bool)
 * @return (void)
 */
void sel_moved_node(View* v, Node* n, Node* parent, Node* prev, bool inserted) {
    fix(v, &v->anchor, n, parent, prev, inserted);
    fix(v, &v->caret, n, parent, prev, inserted);
}

/**
 * Keep the selection right when UTF-16 units of a text node are replaced.
 * @param v (View*)
 * @param t (Text*)
 * @param off (u32)
 * @param removed (u32)
 * @param added (u32)
 * @return (void)
 */
void sel_text_changed(View* v, Text* t, u32 off, u32 removed, u32 added) {
    DomPoint* p[2] = {&v->anchor, &v->caret};
    for (int i = 0; i < 2; i++)
        if (p[i]->node == &t->n && p[i]->off > off)
            p[i]->off = p[i]->off <= off + removed ? off : p[i]->off - removed + added;
}

/**
 * Tell whether user-select lets a node be selected; editable content always can be.
 * @param n (Node*)
 * @return (bool)
 */
bool selectable(Node* n) {
    for (; n; n = flat_up(n)) {
        if (!is_el(n))
            continue;
        const ComputedStyle* cs = ((Element*)n)->style;
        int e = ((Element*)n)->ns == NS_HTML && el_has((Element*)n, A_contenteditable) ? 1 : 0;
        if (e && editing_host(n))
            return true;
        if (cs && cs->user_select)
            return cs->user_select != 2;
    }
    return true;
}

/**
 * Store the selected bytes of a text node between a and b; false when there are none.
 * @param v (View*)
 * @param t (const Node*)
 * @param a (DomPoint)
 * @param b (DomPoint)
 * @param from (u32*)
 * @param to (u32*)
 * @return (bool)
 */
static bool span_wanted(View* v, const Node* t, DomPoint a, DomPoint b, u32* from, u32* to) {
    Str s = buf_str(&((const Text*)t)->data);
    *from = t == a.node ? (u32)utf16_to_bytes(s, a.off) : 0;
    *to   = t == b.node ? (u32)utf16_to_bytes(s, b.off) : (u32)s.n;
    return *to > *from && selectable((Node*)(uintptr_t)t);
}

/**
 * Order spans by the address of their node.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int span_cmp(const void* a, const void* b) {
    const Node *x = ((const SelSpan*)a)->n, *y = ((const SelSpan*)b)->n;
    return x < y ? -1 : x > y;
}

/**
 * Return the next node in flat tree order that is not below n, or NULL.
 * @param n (Node*)
 * @return (Node*)
 */
static Node* flat_after(Node* n) {
    while (n && !flat_next(n))
        n = flat_parent(n);
    return n ? flat_next(n) : NULL;
}

/**
 * Return the next node in flat tree order, or NULL.
 * @param n (Node*)
 * @return (Node*)
 */
static Node* flat_walk(Node* n) {
    Node* c = flat_first(n);
    return c ? c : flat_after(n);
}

/**
 * List the selected bytes of every text node, sorted by address for sel_span.
 * @param v (View*)
 * @return (void)
 */
static void spans_build(View* v) {
    Ui* u        = ui_of(v);
    u->spans.n   = 0;
    u->spans.ok  = true;
    u->spans.a   = v->anchor;
    u->spans.b   = v->caret;
    u->spans.ver = v->doc->version;
    DomPoint a, b;
    if (!sel_range(v, &a, &b))
        return;
    Node *n = a.node, *stop = is_text(b.node) ? flat_after(b.node) : NULL;
    if (!is_text(n)) {
        Node* c = n->first;
        for (u32 i = 0; c && i < a.off; i++)
            c = c->next;
        n = c ? c : flat_after(n);
    }
    if (!is_text(b.node)) {
        Node* c = b.node->first;
        for (u32 i = 0; c && i < b.off; i++)
            c = c->next;
        stop = c ? c : flat_after(b.node);
    }
    for (; n && n != stop; n = flat_walk(n)) {
        u32 x, y;
        if (is_text(n) && n->box && span_wanted(v, n, a, b, &x, &y))
            vec_push(&u->spans, (SelSpan){n, x, y});
    }
    if (u->spans.n)
        qsort(u->spans.p, u->spans.n, sizeof *u->spans.p, span_cmp);
}

/**
 * Store the selected bytes of a text node; false when none of it is selected.
 * @param v (View*)
 * @param t (const Node*)
 * @param a (u32*)
 * @param b (u32*)
 * @return (bool)
 */
bool sel_span(View* v, const Node* t, u32* a, u32* b) {
    Ui* u = ui_of(v);
    if (!v->anchor.node)
        return false;
    if (!u->spans.ok || u->spans.ver != v->doc->version || !same(u->spans.a, v->anchor) ||
        !same(u->spans.b, v->caret))
        spans_build(v);
    size_t lo = 0, hi = u->spans.n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (u->spans.p[m].n < t)
            lo = m + 1;
        else
            hi = m;
    }
    if (lo == u->spans.n || u->spans.p[lo].n != t)
        return false;
    *a = u->spans.p[lo].a;
    *b = u->spans.p[lo].b;
    return true;
}

/**
 * rendered: as the clipboard wants it, with plain spaces for no-break ones.
 * @param a (DomPoint)
 * @param b (DomPoint)
 * @param rendered (bool)
 * @param out (Buf*)
 * @return (void)
 */
void range_text(DomPoint a, DomPoint b, bool rendered, Buf* out) {
    View* v    = view_of(a.node->doc);
    Flat f     = {0};
    Node* root = a.node;
    while (flat_parent(root) && !(node_contains(root, b.node) && is_el(root)))
        root = flat_parent(root);
    flat_build(v, root, FLAT_COPY, &f);
    u32 x = flat_of(&f, a, false), y = flat_of(&f, b, true);
    Str s = str_sub(buf_str(&f.text), x, MAX(x, y));
    for (size_t i = 0; i < s.n; i++) {
        if (i + 3 <= s.n && !memcmp(s.p + i, OBJ_CHAR, 3)) {
            i += 2;
            continue;
        }
        if (rendered && i + 2 <= s.n && !memcmp(s.p + i, "\xC2\xA0", 2)) {
            buf_putc(out, ' ');
            i++;
            continue;
        }
        buf_putc(out, s.p[i]);
    }
    flat_free(&f);
}

/**
 * Append the selected text as the clipboard wants it.
 * @param v (View*)
 * @param out (Buf*)
 * @return (void)
 */
void sel_text(View* v, Buf* out) {
    DomPoint a, b;
    view_update(v);
    if (sel_range(v, &a, &b) && !(v->pdf && pdf_all_text(v, a, b, out)))
        range_text(a, b, true, out);
}

/**
 * Append the text from a to b, a not after b, as Selection.toString gives it.
 * @param p (Page*)
 * @param a (DomPoint)
 * @param b (DomPoint)
 * @param out (Buf*)
 * @return (void)
 */
void page_selection_text(Page* p, DomPoint a, DomPoint b, Buf* out) {
    if (!p || p->dead || !live(p->v) || !a.node || !b.node || a.node->doc != p->v->doc ||
        !a.node->in_document || !b.node->in_document)
        return;
    view_update(p->v);
    range_text(a, b, false, out);
}

/**
 * The selected part of the tree, as markup.
 * @param v (View*)
 * @param n (Node*)
 * @param a (DomPoint)
 * @param b (DomPoint)
 * @param has_a (bool)
 * @param has_b (bool)
 * @param depth (int)
 * @return (Node*)
 */
static Node* clip_clone(View* v, Node* n, DomPoint a, DomPoint b, bool has_a, bool has_b,
                        int depth) {
    if (is_text(n)) {
        Str s    = buf_str(&as_text(n)->data);
        size_t x = has_a && n == a.node ? utf16_to_bytes(s, a.off) : 0,
               y = has_b && n == b.node ? utf16_to_bytes(s, b.off) : s.n;
        return text_new(v->doc, str_sub(s, x, MAX(x, y)));
    }
    if (el_is(n, T_script) || el_is(n, T_style) || depth > 200)
        return NULL;
    Node* c = node_clone(n, v->doc, false);
    if (is_el(c))
        ((Element*)c)->n.already_started = 1;
    u32 i = 0;
    for (Node* k = n->first; k; k = k->next, i++) {
        bool in_a = has_a && node_contains(k, a.node), in_b = has_b && node_contains(k, b.node);
        if (has_a && n == a.node ? i < a.off
                                 : has_a && !in_a && node_compare_position(k, a.node) & 4)
            continue;
        if (has_b && n == b.node ? i >= b.off
                                 : has_b && !in_b && node_compare_position(b.node, k) & 4)
            break;
        Node* x = clip_clone(v, k, a, b, in_a, in_b, depth + 1);
        if (x)
            node_append(c, x);
        if (in_b)
            break;
    }
    return c;
}

/**
 * Append the selection as HTML, with the inline elements around it.
 * @param v (View*)
 * @param out (Buf*)
 * @return (void)
 */
void sel_html(View* v, Buf* out) {
    DomPoint a, b;
    if (!sel_range(v, &a, &b) || node_root(a.node) != node_root(b.node))
        return;
    Node* root = a.node;
    while (root->parent && !(node_contains(root, b.node) && !is_text(root)))
        root = root->parent;
    while (root->parent && is_el(root) && ((Element*)root)->style && !block_node(root))
        root = root->parent;
    Node* c = clip_clone(v, root, a, b, true, true, 0);
    if (c)
        html_serialize(c,
                       is_el(root) && !el_is(root, T_body) && !el_is(root, T_html) &&
                           !el_has((Element*)root, A_contenteditable),
                       out);
}

/**
 * Return the text position nearest to a client point; *ok is false when there is none.
 * @param v (View*)
 * @param x (f32)
 * @param y (f32)
 * @param ok (bool*)
 * @return (DomPoint)
 */
DomPoint point_at(View* v, f32 x, f32 y, bool* ok) {
    Text* t    = NULL;
    u32 off    = 0;
    *ok        = false;
    Hit h      = hit_test(v->l, x + v->sx, y + v->sy);
    bool found = layout_caret_from_point(v->l, x + v->sx, y + v->sy, &t, &off);

    Element* e    = h.node ? event_element(h.node) : NULL;
    Element* host = e ? editing_host(&e->n) : NULL;
    if (host && (!found || !node_contains(&e->n, &t->n))) {
        for (Element* b = e; b; b = as_el(b->n.parent)) {
            if (block_node(&b->n) || b == host) {
                if (found && node_contains(&b->n, &t->n))
                    break;
                *ok = true;
                return (DomPoint){&b->n, 0};
            }
        }
    }
    if (!found)
        return (DomPoint){0};
    *ok = true;
    return (DomPoint){&t->n, off};
}

/**
 * The unit around p, as a pair of points.
 * @param v (View*)
 * @param p (DomPoint)
 * @param u (Unit)
 * @param a (DomPoint*)
 * @param b (DomPoint*)
 * @return (void)
 */
static void unit_at(View* v, DomPoint p, Unit u, DomPoint* a, DomPoint* b) {
    *a = *b = p;
    if (u == UNIT_CHAR || !p.node)
        return;
    Flat f     = {0};
    Node* root = p.node;
    while (root->parent && !block_node(root))
        root = root->parent;
    flat_build(v, root, 0, &f);
    u32 at   = flat_of(&f, p, false);
    size_t x = at, y = at;
    Str s = buf_str(&f.text);
    if (u == UNIT_WORD) {
        if (at == s.n && at > 0)
            at = (u32)uc_prev_grapheme(s, at);
        text_word_at(s, at, &x, &y);
    } else {
        x = 0;
        y = s.n;
        if (u == UNIT_PARAGRAPH) {
            for (x = at; x > 0 && s.p[x - 1] != '\n'; x--) {
            }
            for (y = at; y < s.n && s.p[y] != '\n'; y++) {
            }
        }
    }
    DomPoint m = flat_point(&f, (u32)x, false), n = flat_point(&f, (u32)y, true);
    if (m.node && n.node) {
        *a = m;
        *b = n;
    }
    flat_free(&f);
}

/**
 * Return what a number of clicks selects: a caret, a word or a paragraph.
 * @param clicks (int)
 * @return (Unit)
 */
static Unit unit_of(int clicks) {
    return clicks >= 3 ? UNIT_PARAGRAPH : clicks == 2 ? UNIT_WORD : UNIT_CHAR;
}

/**
 * Start a selection with a click; false when nothing there can be selected.
 * @param v (View*)
 * @param s (const Spot*)
 * @param clicks (int)
 * @param shift (bool)
 * @return (bool)
 */
bool sel_mouse(View* v, const Spot* s, int clicks, bool shift) {
    Pointer* m = pointer_of(v->p);
    if (!selectable(&s->el->n))
        return false;
    bool ok;
    DomPoint p = point_at(v, s->x, s->y, &ok);
    if (!ok || (p.node && !selectable(p.node))) {
        sel_set(v, (DomPoint){0}, (DomPoint){0});
        return false;
    }
    if (!fire(v, p.node, "selectstart", true, true) || !node_in_view(v, p.node))
        return false;
    if (p.off > node_len(p.node))
        return false;
    Unit u = unit_of(clicks);
    if (shift && v->anchor.node && node_root(v->anchor.node) == node_root(p.node)) {
        m->sel_a = m->sel_b = v->anchor;
        m->drag_unit        = u;
        sel_drag(v, s->x, s->y);
        return true;
    }
    unit_at(v, p, u, &m->sel_a, &m->sel_b);
    m->drag_unit       = u;
    ui_of(v)->goal     = false;
    ui_of(v)->sel_word = u == UNIT_WORD;
    sel_set(v, m->sel_a, m->sel_b);
    return true;
}

/**
 * Extend the selection to a client point, by the unit the drag began with.
 * @param v (View*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void sel_drag(View* v, f32 x, f32 y) {
    Pointer* m = pointer_of(v->p);
    bool ok;
    if (!m->sel_a.node || !m->sel_b.node || !m->sel_a.node->in_document ||
        !m->sel_b.node->in_document)
        return;
    DomPoint p = point_at(v, x, y, &ok), a, b;
    if (!ok)
        return;
    Element* host = editing_host(m->sel_a.node);
    if (host != editing_host(p.node)) {
        if (!host) {
            if (!node_root(p.node) || node_root(p.node) != node_root(m->sel_a.node))
                return;
        } else {
            DomPoint s = {&host->n, 0};
            p          = point_cmp(p, s) <= 0 ? s : (DomPoint){&host->n, node_len(&host->n)};
        }
    }
    if (node_root(p.node) != node_root(m->sel_a.node))
        return;
    unit_at(v, p, m->drag_unit, &a, &b);
    if (point_cmp(a, m->sel_a) < 0)
        sel_set(v, m->sel_b, a);
    else
        sel_set(v, m->sel_a, point_cmp(b, m->sel_b) > 0 ? b : m->sel_b);
}

typedef struct InRect {
    f32 x, y;
    bool in;
} InRect;

/**
 * Set q->in when its point lies in r.
 * @param ud (void*)
 * @param r (Rect)
 * @return (void)
 */
static void in_rect(void* ud, Rect r) {
    InRect* q = ud;
    q->in |= q->x >= r.x && q->x < r.x + r.w && q->y >= r.y && q->y < r.y + r.h;
}

/**
 * Tell whether a client point is on selected text.
 * @param v (View*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
bool sel_contains(View* v, f32 x, f32 y) {
    DomPoint a, b;
    if (!sel_range(v, &a, &b))
        return false;
    InRect q = {x + v->sx, y + v->sy, false};
    Ui* u    = ui_of(v);
    u32 s, e;
    sel_span(v, &v->doc->n, &s, &e);
    for (size_t i = 0; i < u->spans.n && !q.in; i++) {
        Text* t = as_text((Node*)(uintptr_t)u->spans.p[i].n);
        text_byte_rects(v->l, t, u->spans.p[i].a, u->spans.p[i].b, in_rect, &q);
    }
    return q.in;
}

/**
 * Return the node the caret moves within: the editing host, the body or the root.
 * @param v (View*)
 * @param p (DomPoint)
 * @param host (Element*)
 * @return (Node*)
 */
static Node* move_root(View* v, DomPoint p, Element* host) {
    if (host)
        return &host->n;
    Element* b = doc_body(v->doc);
    if (b && node_contains(&b->n, p.node))
        return &b->n;
    return node_root(p.node);
}

/**
 * Move by graphemes to the next place that has a DOM point; return the offset reached.
 * @param f (const Flat*)
 * @param at (u32)
 * @param forward (bool)
 * @param out (DomPoint*)
 * @return (u32)
 */
static u32 step_char(const Flat* f, u32 at, bool forward, DomPoint* out) {
    Str s = buf_str(&f->text);
    for (int guard = 0; guard < 10000; guard++) {
        if (forward ? at >= s.n : at == 0)
            break;
        at         = (u32)(forward ? uc_next_grapheme(s, at) : uc_prev_grapheme(s, at));
        DomPoint p = flat_point(f, at, true);
        if (p.node) {
            *out = p;
            return at;
        }
    }
    return at;
}

/**
 * A place with a caret at or beyond at.
 * @param f (const Flat*)
 * @param at (u32)
 * @param forward (bool)
 * @param out (DomPoint*)
 * @return (bool)
 */
static bool settle(const Flat* f, u32 at, bool forward, DomPoint* out) {
    DomPoint p = flat_point(f, at, true);
    if (!p.node)
        step_char(f, at, forward, &p);
    if (!p.node)
        step_char(f, at, !forward, &p);
    if (p.node)
        *out = p;
    return p.node != NULL;
}

/**
 * Move a point by a unit, staying inside host if given; p itself when it cannot move.
 * @param p (DomPoint)
 * @param u (Unit)
 * @param forward (bool)
 * @param host (Element*)
 * @return (DomPoint)
 */
DomPoint point_step(DomPoint p, Unit u, bool forward, Element* host) {
    View* v    = view_of(p.node->doc);
    Flat f     = {0};
    DomPoint r = p;
    flat_build(v, move_root(v, p, host), host ? FLAT_EDIT : 0, &f);
    Str s     = buf_str(&f.text);
    u32 at    = flat_of(&f, p, true);
    size_t to = at;
    switch (u) {
    case UNIT_CHAR:
        step_char(&f, at, forward, &r);
        break;
    case UNIT_WORD:
        to = text_word(s, at, forward);
        settle(&f, (u32)to, forward, &r);
        break;
    case UNIT_PARAGRAPH:
    case UNIT_LINE:
        if (forward)
            while (to < s.n && s.p[to] != '\n')
                to++;
        else
            while (to > 0 && s.p[to - 1] != '\n')
                to--;
        if (to == at && u == UNIT_PARAGRAPH) {
            if (forward) {
                if (to < s.n)
                    to++;
                while (to < s.n && s.p[to] != '\n')
                    to++;
            } else {
                if (to)
                    to--;
                while (to > 0 && s.p[to - 1] != '\n')
                    to--;
            }
        }
        r = flat_point(&f, (u32)to, forward);
        if (!r.node) {
            r = p;
            settle(&f, (u32)to, forward, &r);
        }
        break;
    case UNIT_ALL:
        r = (DomPoint){0};
        if (forward)
            settle(&f, (u32)s.n, false, &r);
        else {
            r = flat_point(&f, 0, false);
            if (!r.node)
                settle(&f, 0, true, &r);
        }
        if (!r.node)
            r = p;
        break;
    }
    flat_free(&f);
    return r;
}

/**
 * Return the caret rectangle at a point in page pixels, empty when not rendered.
 * @param v (View*)
 * @param p (DomPoint)
 * @return (Rect)
 */
Rect point_rect(View* v, DomPoint p) {
    return p.node && p.node->in_document ? layout_caret_rect(v->l, p.node, p.off) : (Rect){0};
}

/**
 * Tell whether two caret rectangles are on the same line.
 * @param a (Rect)
 * @param b (Rect)
 * @return (bool)
 */
static bool same_line(Rect a, Rect b) {
    f32 m = b.y + b.h / 2;
    return (m > a.y && m < a.y + a.h) || (a.y + a.h / 2 > b.y && a.y + a.h / 2 < b.y + b.h);
}

/**
 * Walks over caret places in document order and looks where they are: that also works for empty
 * lines, images and table rows.
 * @param v (View*)
 * @param p (DomPoint)
 * @param down (bool)
 * @param goal (f32*)
 * @param host (Element*)
 * @return (DomPoint)
 */
DomPoint point_line(View* v, DomPoint p, bool down, f32* goal, Element* host) {
    Flat f = {0};
    flat_build(v, move_root(v, p, host), host ? FLAT_EDIT : 0, &f);
    Rect cur = point_rect(v, p), line = {0};
    if (!isfinite(*goal))
        *goal = cur.x;
    u32 at        = flat_of(&f, p, true);
    DomPoint best = {0}, q = {0};
    f32 dist = INFINITY;
    for (int i = 0; i < 20000; i++) {
        u32 to = step_char(&f, at, down, &q);
        if (to == at || !q.node)
            break;
        at     = to;
        Rect r = point_rect(v, q);
        if (!(r.h > 0)) {
            q.node = NULL;
            continue;
        }
        if (!best.node) {
            if (same_line(cur, r) || (down ? r.y < cur.y + cur.h / 2 : r.y > cur.y)) {
                q.node = NULL;
                continue;
            }
            line = r;
        } else if (!same_line(line, r))
            break;
        f32 d = fabsf(r.x - *goal);
        if (d < dist) {
            dist = d;
            best = q;
        }
        q.node = NULL;
    }
    flat_free(&f);
    return best.node ? best : point_step(p, UNIT_ALL, down, host);
}

/**
 * Return the start or end of the visual line p is on.
 * @param v (View*)
 * @param p (DomPoint)
 * @param end (bool)
 * @param host (Element*)
 * @return (DomPoint)
 */
DomPoint point_line_end(View* v, DomPoint p, bool end, Element* host) {
    Flat f = {0};
    flat_build(v, move_root(v, p, host), host ? FLAT_EDIT : 0, &f);
    Rect cur   = point_rect(v, p);
    u32 at     = flat_of(&f, p, true);
    DomPoint q = {0};
    for (int i = 0; i < 20000; i++) {
        u32 to = step_char(&f, at, end, &q);
        if (to == at || !q.node)
            break;
        Rect r = point_rect(v, q);
        if (r.h > 0 && !same_line(cur, r)) {
            break;
        }
        at     = to;
        p      = q;
        q.node = NULL;
    }
    flat_free(&f);
    return p;
}

/**
 * Select all of an editing host, or of the document for NULL.
 * @param v (View*)
 * @param host (Element*)
 * @return (void)
 */
void select_all(View* v, Element* host) {
    Node* r = host ? &host->n : doc_body(v->doc) ? &doc_body(v->doc)->n : &v->doc->n;
    if (!fire(v, r, "selectstart", true, true) || !node_in_view(v, r))
        return;
    sel_set(v, (DomPoint){r, 0}, (DomPoint){r, node_len(r)});
}

/**
 * Tell whether the element around a point has direction: rtl.
 * @param v (View*)
 * @param p (DomPoint)
 * @return (bool)
 */
static bool level_rtl(View* v, DomPoint p) {
    for (Node* n = p.node; n; n = flat_up(n))
        if (is_el(n) && ((Element*)n)->style) {
            UNUSED(v);
            return ((const ComputedStyle*)((Element*)n)->style)->direction == 1;
        }
    return false;
}

/**
 * Find where a command leads that moves by a unit of text; no node for other commands.
 * @param v (View*)
 * @param cmd (Str)
 * @param host (Element*)
 * @param range (const DomPoint*) both ends of a selection that collapses, or NULL
 * @return (DomPoint)
 */
static DomPoint unit_target(View* v, Str cmd, Element* host, const DomPoint* range) {
    static const struct {
        const char* cmd;
        u8 unit;
        i8 dir;
        bool visual;
    } moves[] = {{"moveForward", UNIT_CHAR, 1, 0},
                 {"moveBackward", UNIT_CHAR, -1, 0},
                 {"moveRight", UNIT_CHAR, 1, 1},
                 {"moveLeft", UNIT_CHAR, -1, 1},
                 {"moveWordForward", UNIT_WORD, 1, 0},
                 {"moveWordBackward", UNIT_WORD, -1, 0},
                 {"moveWordRight", UNIT_WORD, 1, 1},
                 {"moveWordLeft", UNIT_WORD, -1, 1},
                 {"moveToBeginningOfDocument", UNIT_ALL, -1, 0},
                 {"moveToEndOfDocument", UNIT_ALL, 1, 0},
                 {"moveToBeginningOfParagraph", UNIT_LINE, -1, 0},
                 {"moveToEndOfParagraph", UNIT_LINE, 1, 0},
                 {"moveParagraphForward", UNIT_PARAGRAPH, 1, 0},
                 {"moveParagraphBackward", UNIT_PARAGRAPH, -1, 0}};

    for (size_t i = 0; i < ARRAY_LEN(moves); i++) {
        if (!str_eq(cmd, str_c(moves[i].cmd)))
            continue;
        bool forward = moves[i].dir > 0;
        if (moves[i].visual && level_rtl(v, v->caret))
            forward = !forward;
        if (range && moves[i].unit == UNIT_CHAR)
            return range[forward];
        return point_step(v->caret, (Unit)moves[i].unit, forward, host);
    }
    return (DomPoint){0};
}

/**
 * Move a point up or down by lines until it is most of the view's height away, or at the end.
 * @param v (View*)
 * @param at (DomPoint)
 * @param down (bool)
 * @param host (Element*)
 * @return (DomPoint)
 */
static DomPoint page_target(View* v, DomPoint at, bool down, Element* host) {
    f32 h, y0 = point_rect(v, at).y;
    page_view_size(v->p, NULL, &h);
    for (int i = 0; i < 200; i++) {
        DomPoint n = point_line(v, at, down, &ui_of(v)->goal_x, host);
        if (same(n, at))
            break;
        at = n;
        if (fabsf(point_rect(v, at).y - y0) > h * 0.8f)
            break;
    }
    return at;
}

/**
 * Find where a command leads that moves up or down, keeping the column; no node for others.
 * @param v (View*)
 * @param cmd (Str)
 * @param host (Element*)
 * @param range (const DomPoint*) both ends of a selection that collapses, or NULL
 * @return (DomPoint)
 */
static DomPoint line_target(View* v, Str cmd, Element* host, const DomPoint* range) {
    Ui* u     = ui_of(v);
    bool page = str_eq(cmd, S("pageUp")) || str_eq(cmd, S("pageDown"));
    if (!page && !str_eq(cmd, S("moveUp")) && !str_eq(cmd, S("moveDown")))
        return (DomPoint){0};
    bool down = str_ends(cmd, S("Down"));
    if (!u->goal)
        u->goal_x = INFINITY;
    DomPoint at = range ? range[down] : v->caret;
    return page ? page_target(v, at, down, host) : point_line(v, at, down, &u->goal_x, host);
}

/**
 * Find the end of the line that a command leads to; no node for other commands.
 * @param v (View*)
 * @param cmd (Str)
 * @param host (Element*)
 * @return (DomPoint)
 */
static DomPoint line_end_target(View* v, Str cmd, Element* host) {
    bool rtl = level_rtl(v, v->caret);
    bool end = str_eq(cmd, S("moveToEndOfLine")) ||
               str_eq(cmd, rtl ? S("moveToLeftEndOfLine") : S("moveToRightEndOfLine"));
    if (!end && !str_eq(cmd, S("moveToBeginningOfLine")) &&
        !str_eq(cmd, rtl ? S("moveToRightEndOfLine") : S("moveToLeftEndOfLine")))
        return (DomPoint){0};
    return point_line_end(v, v->caret, end, host);
}

/**
 * Move the caret or extend the selection. The names are AppKit's: move<what>, plus
 * AndModifySelection to extend.
 * @param v (View*)
 * @param cmd (Str)
 * @param host (Element*) NULL outside of an editor, where there is no caret to move
 * @return (bool) false when nothing moved
 */
bool sel_command(View* v, Str cmd, Element* host) {
    bool extend = str_ends(cmd, S("AndModifySelection"));
    if (extend)
        cmd = str_sub(cmd, 0, cmd.n - 18);
    DomPoint range[2];
    if (!v->caret.node || !v->caret.node->in_document)
        return false;
    if (!host && (!extend || !sel_range(v, &range[0], &range[1])))
        return false;
    view_update(v);
    Ui* u                = ui_of(v);
    bool some            = sel_range(v, &range[0], &range[1]);
    const DomPoint* ends = some && !extend ? range : NULL;
    bool goal            = false;
    DomPoint to          = unit_target(v, cmd, host, ends);
    if (!to.node) {
        to   = line_target(v, cmd, host, ends);
        goal = to.node != NULL;
    }
    if (!to.node)
        to = line_end_target(v, cmd, host);
    if (!to.node)
        return false;
    u->goal = goal;
    sel_set(v, extend ? v->anchor : to, to);
    u->caret_scroll = true;
    v->force        = true;
    return true;
}

/**
 * Find where Selection.modify leads by a unit; no node for an unknown one.
 * @param v (View*)
 * @param unit (Str) as page_modify_selection takes it
 * @param forward (bool)
 * @param edge (DomPoint) where the move begins when it goes by characters or lines
 * @param collapse (bool) moving by a character only goes to edge
 * @return (DomPoint)
 */
static DomPoint modify_target(View* v, Str unit, bool forward, DomPoint edge, bool collapse) {
    static const struct {
        const char* name;
        Unit unit;
    } steps[] = {{"word", UNIT_WORD},
                 {"paragraph", UNIT_PARAGRAPH},
                 {"sentence", UNIT_PARAGRAPH},
                 {"paragraphboundary", UNIT_LINE},
                 {"sentenceboundary", UNIT_LINE},
                 {"documentboundary", UNIT_ALL}};

    Element* host = editing_host(v->caret.node);
    f32 goal      = INFINITY;
    if (str_ieq(unit, S("character")))
        return collapse ? edge : point_step(edge, UNIT_CHAR, forward, host);
    if (str_ieq(unit, S("line")))
        return point_line(v, edge, forward, &goal, host);
    if (str_ieq(unit, S("lineboundary")))
        return point_line_end(v, edge, forward, host);
    for (size_t i = 0; i < ARRAY_LEN(steps); i++)
        if (str_ieq(unit, str_c(steps[i].name)))
            return point_step(v->caret, steps[i].unit, forward, host);
    return (DomPoint){0};
}

/**
 * Selection.modify. dir: forward backward left right; unit: character word sentence line paragraph,
 * or one of the last four + "boundary", or documentboundary.
 * @param p (Page*)
 * @param extend (bool)
 * @param dir (Str)
 * @param unit (Str)
 * @return (bool)
 */
bool page_modify_selection(Page* p, bool extend, Str dir, Str unit) {
    if (!p || p->dead || !live(p->v))
        return false;
    View* v = p->v;
    DomPoint a, b, to;
    if (!v->caret.node || !v->caret.node->in_document)
        return false;
    view_update(v);
    bool right = str_ieq(dir, S("right")), left = str_ieq(dir, S("left"));
    bool forward = right || str_ieq(dir, S("forward"));
    if (!forward && !left && !str_ieq(dir, S("backward")))
        return false;
    if ((left || right) && level_rtl(v, v->caret))
        forward = !forward;
    bool collapse = !extend && sel_range(v, &a, &b);
    to = modify_target(v, unit, forward, collapse ? (forward ? b : a) : v->caret, collapse);
    if (!to.node)
        return false;
    page_set_selection(p, extend ? v->anchor : to, to);
    return true;
}
