#include "input.h"

typedef enum { OP_INSERT, OP_REMOVE, OP_TEXT, OP_ATTR } OpKind;

typedef struct Op {
    u8 kind;
    Node *n, *parent, *next;
    u32 off;
    Str was, now;
    Atom attr;
    bool had;
} Op;

typedef struct Step {
    VEC(Op) ops;
    DomPoint a0, f0, a1, f1;
    bool typing;
    Element* host;
} Step;

struct RichEdit {
    View* v;
    VEC(Step) list;
    size_t pos;
    bool open, recording, playing;
    Text* comp;
    u32 comp_off, comp_n;
    bool composing;
    u32 style_on, style_off;
    DomPoint style_at;
};

enum { ST_BOLD = 1, ST_ITALIC = 2, ST_UNDER = 4, ST_STRIKE = 8 };

/**
 * Keep a node, which may be NULL, from being freed and return it.
 * @param n (Node*)
 * @return (Node*)
 */
static Node* pin(Node* n) {
    if (n)
        n->pins++;
    return n;
}

/**
 * Change a point of a step, which pins the node it names.
 * @param at (DomPoint*)
 * @param p (DomPoint)
 * @return (void)
 */
static void step_point(DomPoint* at, DomPoint p) {
    pin(p.node);
    if (at->node)
        at->node->pins--;
    *at = p;
}

/**
 * Unpin the nodes of a recorded change and free its texts.
 * @param o (Op*)
 * @return (void)
 */
static void op_free(Op* o) {
    if (o->n)
        o->n->pins--;
    if (o->parent)
        o->parent->pins--;
    if (o->next)
        o->next->pins--;
    free((char*)o->was.p);
    free((char*)o->now.p);
}

/**
 * Free a step of undo with its changes.
 * @param s (Step*)
 * @return (void)
 */
static void step_free(Step* s) {
    for (size_t i = 0; i < s->ops.n; i++)
        op_free(&s->ops.p[i]);
    vec_free(&s->ops);
    step_point(&s->a0, (DomPoint){0});
    step_point(&s->f0, (DomPoint){0});
    step_point(&s->a1, (DomPoint){0});
    step_point(&s->f1, (DomPoint){0});
}

/**
 * Drop the whole undo history, as when it no longer fits the document.
 * @param r (RichEdit*)
 * @return (void)
 */
static void history_drop_all(RichEdit* r) {
    for (size_t i = 0; i < r->list.n; i++)
        step_free(&r->list.p[i]);
    vec_free(&r->list);
    r->pos  = 0;
    r->open = false;
}

/**
 * Free the rich editing state of a document.
 * @param r (RichEdit*)
 * @return (void)
 */
void rich_free(RichEdit* r) {
    history_drop_all(r);
    free(r);
}

/**
 * Tell whether the user has changed something in an editable part of a document.
 * @param v (const View*)
 * @return (bool)
 */
bool rich_edited(const View* v) { return v->ui && v->ui->rich && v->ui->rich->list.n > 0; }

/**
 * Return the rich editing state of a document, created on first use.
 * @param v (View*)
 * @return (RichEdit*)
 */
static RichEdit* rich_of(View* v) {
    Ui* u = ui_of(v);
    if (!u->rich) {
        u->rich    = xcalloc(1, sizeof *u->rich);
        u->rich->v = v;
    }
    return u->rich;
}

/**
 * End the composition when the text node that holds it is freed.
 * @param v (View*)
 * @param n (Node*)
 * @return (void)
 */
void rich_node_gone(View* v, Node* n) {
    RichEdit* r = ui_of(v)->rich;
    if (r && r->comp == (Text*)n) {
        r->comp      = NULL;
        r->composing = false;
    }
}

/**
 * Add a change to the step being recorded, pinning its nodes.
 * @param r (RichEdit*)
 * @param o (Op)
 * @return (void)
 */
static void put(RichEdit* r, Op o) {
    pin(o.n);
    pin(o.parent);
    pin(o.next);
    vec_push(&vec_last(&r->list).ops, o);
}

/**
 * DOM observer: record an insertion for undo.
 * @param ud (void*)
 * @param n (Node*)
 * @return (void)
 */
static void rec_inserted(void* ud, Node* n) {
    if (n->parent)
        put(ud, (Op){.kind = OP_INSERT, .n = n, .parent = n->parent, .next = n->next});
}

/**
 * DOM observer: record a removal for undo.
 * @param ud (void*)
 * @param n (Node*)
 * @param parent (Node*)
 * @param prev (Node*)
 * @param next (Node*)
 * @return (void)
 */
static void rec_removed(void* ud, Node* n, Node* parent, Node* prev, Node* next) {
    UNUSED(prev);
    put(ud, (Op){.kind = OP_REMOVE, .n = n, .parent = parent, .next = next});
}

/**
 * DOM observer: record changed text for undo, the old and the new piece.
 * @param ud (void*)
 * @param t (Text*)
 * @param off (u32)
 * @param removed (u32)
 * @param added (u32)
 * @param old (Str)
 * @return (void)
 */
static void rec_text(void* ud, Text* t, u32 off, u32 removed, u32 added, Str old) {
    Str now  = buf_str(&t->data);
    size_t a = utf16_to_bytes(old, off);
    put(ud, (Op){.kind = OP_TEXT,
                 .n    = &t->n,
                 .off  = off,
                 .was  = own(str_sub(old, a, a + utf16_to_bytes(str_sub(old, a, old.n), removed))),
                 .now  = own(str_sub(now, a, a + utf16_to_bytes(str_sub(now, a, now.n), added)))});
}

/**
 * DOM observer: record a changed attribute for undo; namespaced ones are left out.
 * @param ud (void*)
 * @param e (Element*)
 * @param a (const Attr*)
 * @param old (Str)
 * @param had (bool)
 * @return (void)
 */
static void rec_attr(void* ud, Element* e, const Attr* a, Str old, bool had) {
    if (a->ns_uri)
        return;
    put(ud, (Op){.kind = OP_ATTR,
                 .n    = &e->n,
                 .attr = a->name,
                 .was  = own(old),
                 .now  = own(a->value),
                 .had  = had});
}

/**
 * Start recording a step of undo; until end() the tree is changed and no script runs.
 * @param v (View*)
 * @param host (Element*)
 * @param typing (bool)
 * @return (void)
 */
static void begin(View* v, Element* host, bool typing) {
    RichEdit* r = rich_of(v);
    while (r->list.n > r->pos) {
        step_free(&vec_last(&r->list));
        r->list.n--;
    }
    if (!(typing && r->open && r->list.n && vec_last(&r->list).typing &&
          vec_last(&r->list).host == host && vec_last(&r->list).f1.node == v->caret.node &&
          vec_last(&r->list).f1.off == v->caret.off)) {
        if (r->list.n >= 200) {
            step_free(&r->list.p[0]);
            vec_remove(&r->list, 0);
        }
        vec_push(&r->list, (Step){.typing = typing, .host = host});
        step_point(&vec_last(&r->list).a0, v->anchor);
        step_point(&vec_last(&r->list).f0, v->caret);
    }
    r->pos       = r->list.n;
    r->recording = true;
    doc_observe(v->doc, (DomObserver){.ud           = r,
                                      .inserted     = rec_inserted,
                                      .removed      = rec_removed,
                                      .text_changed = rec_text,
                                      .attr_changed = rec_attr});
}

/**
 * Stop recording, put the caret at p unless its node is NULL, and drop an empty step.
 * @param v (View*)
 * @param p (DomPoint)
 * @return (void)
 */
static void end(View* v, DomPoint p) {
    RichEdit* r = rich_of(v);
    doc_unobserve(v->doc, r);
    r->recording = false;
    Step* s      = &vec_last(&r->list);
    step_point(&s->a1, p);
    step_point(&s->f1, p);
    r->open = s->typing;
    if (!s->ops.n) {
        step_free(s);
        r->list.n--;
        r->pos = r->list.n;
    }
    if (p.node && p.node->in_document)
        sel_set(v, p, p);
    if (!live(v))
        return;
    ui_of(v)->caret_scroll = true;
    ui_of(v)->goal         = false;
}

/**
 * Do a recorded change again, or undo it; false when the tree no longer fits it.
 * @param o (Op*)
 * @param back (bool)
 * @return (bool)
 */
static bool play(Op* o, bool back) {
    OpKind k = back ? o->kind == OP_INSERT   ? OP_REMOVE
                      : o->kind == OP_REMOVE ? OP_INSERT
                                             : (OpKind)o->kind
                    : (OpKind)o->kind;
    switch (k) {
    case OP_REMOVE:
        if (o->n->parent != o->parent)
            return false;
        node_remove(o->n);
        return true;
    case OP_INSERT:
        if (o->n->parent || (o->next && o->next->parent != o->parent) || !o->parent->in_document)
            return false;
        node_insert(o->parent, o->n, o->next);
        return true;
    case OP_TEXT: {
        Str from = back ? o->now : o->was, to = back ? o->was : o->now,
            s    = buf_str(&as_text(o->n)->data);
        size_t a = utf16_to_bytes(s, o->off);
        if (!str_eq(str_sub(s, a, a + from.n), from))
            return false;
        text_replace(as_text(o->n), o->off, utf8_to_utf16_len(from), to);
        return true;
    }
    default:
        if (!back || o->had)
            el_set((Element*)o->n, o->attr, back ? o->was : o->now);
        else
            el_remove_attr((Element*)o->n, o->attr);
        return true;
    }
}

/**
 * Tell whether a point is still in the document of a view, not in that of a frame.
 * @param v (const View*)
 * @param p (DomPoint)
 * @return (bool)
 */
static bool point_ok(const View* v, DomPoint p) {
    return p.node && p.node->doc == v->doc && p.node->in_document && p.off <= node_len(p.node);
}

/**
 * Undo or redo a step with its input events; false when there is none.
 * @param v (View*)
 * @param host (Element*)
 * @param redo (bool)
 * @return (bool)
 */
static bool rich_undo(View* v, Element* host, bool redo) {
    RichEdit* r = ui_of(v)->rich;
    if (!r || (redo ? r->pos >= r->list.n : !r->pos))
        return false;
    const char* type = redo ? "historyRedo" : "historyUndo";
    if (!fire_input(v, host, "beforeinput", (Str){0}, type) || !in_view(v, host))
        return true;
    r = ui_of(v)->rich;
    if (!r || (redo ? r->pos >= r->list.n : !r->pos))
        return true;
    size_t at = redo ? r->pos : r->pos - 1;
    Step* s   = &r->list.p[at];
    bool ok   = true;
    if (redo)
        for (size_t i = 0; i < s->ops.n && ok; i++)
            ok = play(&s->ops.p[i], false);
    else
        for (size_t i = s->ops.n; i-- > 0 && ok;)
            ok = play(&s->ops.p[i], true);
    DomPoint a = redo ? s->a1 : s->a0, f = redo ? s->f1 : s->f0;
    if (!ok)
        history_drop_all(r);
    else {
        r->pos  = redo ? at + 1 : at;
        r->open = false;
    }
    if (ok && point_ok(v, a) && point_ok(v, f))
        sel_set(v, a, f);
    if (live(v))
        ui_of(v)->caret_scroll = true;
    fire_input(v, host, "input", (Str){0}, type);
    return true;
}

/**
 * Tell whether a node starts a new line, by style or, when unstyled, by tag.
 * @param n (const Node*)
 * @return (bool)
 */
static bool is_block(const Node* n) {
    if (!is_el(n))
        return false;
    if (((const Element*)n)->style)
        return block_node(n);
    if (((const Element*)n)->ns != NS_HTML)
        return false;
    switch (((const Element*)n)->tag) {
    case T_div:
    case T_p:
    case T_li:
    case T_ul:
    case T_ol:
    case T_dl:
    case T_dt:
    case T_dd:
    case T_h1:
    case T_h2:
    case T_h3:
    case T_h4:
    case T_h5:
    case T_h6:
    case T_blockquote:
    case T_pre:
    case T_table:
    case T_tbody:
    case T_thead:
    case T_tfoot:
    case T_tr:
    case T_td:
    case T_th:
    case T_section:
    case T_article:
    case T_aside:
    case T_header:
    case T_footer:
    case T_nav:
    case T_main:
    case T_figure:
    case T_figcaption:
    case T_address:
    case T_hr:
    case T_center:
    case T_form:
        return true;
    default:
        return false;
    }
}

/**
 * Return the closest block around n inside host, or host.
 * @param n (Node*)
 * @param host (Element*)
 * @return (Element*)
 */
static Element* block_of(Node* n, Element* host) {
    for (; n && n != &host->n; n = n->parent)
        if (is_block(n))
            return (Element*)n;
    return host;
}

/**
 * Tell whether an element is one a caret cannot be in.
 * @param e (const Element*)
 * @return (bool)
 */
static bool no_content(const Element* e) {
    switch (e->ns == NS_HTML ? e->tag : (Atom)T_br) {
    case T_br:
    case T_img:
    case T_input:
    case T_hr:
    case T_video:
    case T_audio:
    case T_canvas:
    case T_iframe:
    case T_select:
    case T_textarea:
    case T_button:
    case T_object:
    case T_embed:
    case T_wbr:
        return true;
    default:
        return false;
    }
}

/**
 * Return child i of p, or NULL.
 * @param p (Node*)
 * @param i (u32)
 * @return (Node*)
 */
static Node* child_at(Node* p, u32 i) {
    Node* c = p->first;
    while (c && i--)
        c = c->next;
    return c;
}

/**
 * Tell whether s holds only white space.
 * @param s (Str)
 * @return (bool)
 */
static bool blank(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (!ch_ws((u8)s.p[i]))
            return false;
    return true;
}

/**
 * Tell whether white space at a node is shown as written.
 * @param n (Node*)
 * @return (bool)
 */
static bool keeps_space(Node* n) {
    Element* e              = event_element(n);
    const ComputedStyle* cs = e ? e->style : NULL;
    return cs && (cs->white_space == WS_PRE || cs->white_space == WS_PRE_WRAP ||
                  cs->white_space == WS_BREAK_SPACES);
}

/**
 * Tell whether there is something to see or to stand in below top; br counts line breaks too.
 * @param top (Node*)
 * @param br (bool)
 * @return (bool)
 */
static bool has_ink(Node* top, bool br) {
    for (Node* n = top; n; n = node_next(n, top)) {
        if (is_text(n)) {
            if (as_text(n)->data.n && (keeps_space(n) || !blank(buf_str(&as_text(n)->data))))
                return true;
        } else if (is_el(n) && no_content((Element*)n) && (br || !el_is(n, T_br)))
            return true;
    }
    return false;
}

/**
 * Give an empty block a <br>, so that it keeps a line for the caret.
 * @param b (Element*)
 * @return (void)
 */
static void ensure_line(Element* b) {
    if (!has_ink(&b->n, true))
        node_append(&b->n, &el_new(b->n.doc, NS_HTML, T_br)->n);
}

/**
 * Move a point into the text next to it, when there is some.
 * @param p (DomPoint)
 * @return (DomPoint)
 */
static DomPoint deepen(DomPoint p) {
    for (int i = 0; i < 1000 && p.node && !is_text(p.node); i++) {
        Node *at = child_at(p.node, p.off), *before = at ? at->prev : p.node->last;
        if (before && p.off && is_text(before))
            return (DomPoint){before, node_len(before)};
        if (at && is_text(at))
            return (DomPoint){at, 0};
        if (at && is_el(at) && !no_content((Element*)at))
            p = (DomPoint){at, 0};
        else if (!at && before && is_el(before) && !no_content((Element*)before))
            p = (DomPoint){before, node_len(before)};
        else
            break;
    }
    return p;
}

/**
 * Return the point before a node in its parent.
 * @param n (Node*)
 * @return (DomPoint)
 */
static DomPoint before_node(Node* n) { return (DomPoint){n->parent, node_index(n)}; }

/**
 * Return the point after a node in its parent.
 * @param n (Node*)
 * @return (DomPoint)
 */
static DomPoint after_node(Node* n) { return (DomPoint){n->parent, node_index(n) + 1}; }

/**
 * Split the text p is in, if any, and return the place between two children.
 * @param p (DomPoint)
 * @return (DomPoint)
 */
static DomPoint split_text(DomPoint p) {
    if (!is_text(p.node))
        return p;
    if (p.off == 0)
        return before_node(p.node);
    if (p.off >= node_len(p.node))
        return after_node(p.node);
    return before_node(text_split(as_text(p.node), p.off));
}

/**
 * Split all elements between p and top; return the place in top between the halves.
 * @param p (DomPoint)
 * @param top (Node*)
 * @return (DomPoint)
 */
static DomPoint split_up(DomPoint p, Node* top) {
    p = split_text(p);
    while (p.node != top && p.node->parent) {
        Node *n = p.node, *at = child_at(n, p.off);
        if (!at) {
            p = after_node(n);
            continue;
        }
        if (!p.off) {
            p = before_node(n);
            continue;
        }
        Node* c = node_clone(n, n->doc, false);
        el_remove_attr((Element*)c, A_id);
        while (at) {
            Node* x = at->next;
            node_remove(at);
            node_append(c, at);
            at = x;
        }
        node_insert(n->parent, c, n->next);
        p = after_node(n);
    }
    return p;
}

/**
 * Tell whether a node is a table or a part of one, which editing must not split or remove.
 * @param n (const Node*)
 * @return (bool)
 */
static bool cell(const Node* n) {
    return el_is(n, T_td) || el_is(n, T_th) || el_is(n, T_tr) || el_is(n, T_tbody) ||
           el_is(n, T_table) || el_is(n, T_thead) || el_is(n, T_tfoot);
}

/**
 * Remove a part of one text node, and the node when nothing is left; return the caret place.
 * @param host (Element*)
 * @param a (DomPoint)
 * @param end (u32) offset in the same node
 * @return (DomPoint)
 */
static DomPoint delete_in_text(Element* host, DomPoint a, u32 end) {
    text_replace(as_text(a.node), a.off, end - a.off, (Str){0});
    Element* block = block_of(a.node, host);
    DomPoint p     = a;
    if (!as_text(a.node)->data.n) {
        p = before_node(a.node);
        node_remove(a.node);
    }
    ensure_line(block);
    return p;
}

/**
 * Find the first node that begins after a point; NULL when none in the host does.
 * @param host (Element*)
 * @param a (DomPoint)
 * @return (Node*)
 */
static Node* node_after_point(Element* host, DomPoint a) {
    Node* from = is_text(a.node) ? NULL : child_at(a.node, a.off);
    if (from || (!is_text(a.node) && a.node == &host->n))
        return from;
    Node* x = a.node;
    while (x && x != &host->n && !x->next)
        x = x->parent;
    return x && x != &host->n ? x->next : NULL;
}

/**
 * Remove the nodes that begin after a and end before b; table cells stay and are emptied.
 * @param host (Element*)
 * @param a (DomPoint)
 * @param b (DomPoint)
 * @return (void)
 */
static void remove_between(Element* host, DomPoint a, DomPoint b) {
    Node* stop     = is_text(b.node) ? b.node : child_at(b.node, b.off);
    Node* n        = node_after_point(host, a);
    VEC(Node*) out = {0};
    while (n && n != stop && node_contains(&host->n, n)) {
        bool holds = node_contains(n, b.node) || (stop && node_contains(n, stop));
        if (!holds && !stop && !(node_compare_position(n, b.node) & 4) && !node_contains(b.node, n))
            break;
        if (holds || (cell(n) && n->first)) {
            n = node_next(n, &host->n);
            continue;
        }
        if (!cell(n))
            vec_push(&out, n);
        n = node_next_skip(n, &host->n);
    }
    for (size_t i = 0; i < out.n; i++)
        if (out.p[i]->parent)
            node_remove(out.p[i]);
    vec_free(&out);
}

/**
 * Tell whether the text of paragraph b can go on in paragraph a.
 * @param host (Element*)
 * @param a (Element*)
 * @param b (Element*)
 * @return (bool)
 */
static bool can_join(Element* host, Element* a, Element* b) {
    View* v = view_of(host->n.doc);
    return a != b && in_view(v, b) && in_view(v, a) && b != host && !cell(&b->n) && !cell(&a->n) &&
           !node_contains(&b->n, &a->n);
}

/**
 * Move the text of paragraph b to the end of paragraph a and remove what is then empty.
 * @param host (Element*)
 * @param a (Element*)
 * @param b (Element*)
 * @return (void)
 */
static void join_blocks(Element* host, Element* a, Element* b) {
    Node* at = NULL;
    if (a == host || node_contains(&a->n, &b->n)) {
        at = &b->n;
        while (at->parent != &a->n)
            at = at->parent;
    }
    Node* tail = at ? at->prev : a->n.last;
    if (tail && el_is(tail, T_br) && has_ink(&b->n, false))
        node_remove(tail);
    bool filler = !has_ink(&b->n, false) && has_ink(&a->n, false);
    for (Node *c = b->n.first, *next; c && !is_block(c); c = next) {
        next = c->next;
        node_remove(c);
        if (!filler)
            node_insert(&a->n, c, at);
    }
    for (Node* e = &b->n; e && e != &host->n && e != &a->n && !e->first;) {
        Node* up = e->parent;
        node_remove(e);
        e = up;
    }
}

/**
 * Remove [a, b), join the paragraphs at its ends and return the caret place.
 * @param host (Element*)
 * @param a (DomPoint)
 * @param b (DomPoint)
 * @return (DomPoint)
 */
static DomPoint delete_range(Element* host, DomPoint a, DomPoint b) {
    if (a.node == b.node && is_text(a.node))
        return delete_in_text(host, a, b.off);
    Element *ba = block_of(a.node, host), *bb = block_of(b.node, host);
    if (is_text(b.node))
        text_replace(as_text(b.node), 0, b.off, (Str){0});
    if (is_text(a.node))
        text_replace(as_text(a.node), a.off, node_len(a.node), (Str){0});
    remove_between(host, a, b);
    if (can_join(host, ba, bb))
        join_blocks(host, ba, bb);
    if (is_text(b.node) && !as_text(b.node)->data.n && b.node->parent)
        node_remove(b.node);
    DomPoint p = a;
    if (is_text(a.node)) {
        if (!as_text(a.node)->data.n) {
            p = before_node(a.node);
            node_remove(a.node);
        }
    } else if (p.off > node_len(p.node))
        p.off = node_len(p.node);
    ensure_line(ba);
    return deepen(p);
}

/**
 * Remove the lone <br> that keeps an empty paragraph open, keeping *p right.
 * @param p (DomPoint*)
 * @param host (Element*)
 * @return (void)
 */
static void drop_filler(DomPoint* p, Element* host) {
    Element* b = block_of(p->node, host);
    if (has_ink(&b->n, false))
        return;
    for (Node *n = b->n.first, *x; n; n = x) {
        x = node_next(n, &b->n);
        if (!el_is(n, T_br))
            continue;
        if (p->node == n->parent && node_index(n) < p->off)
            p->off--;
        node_remove(n);
        return;
    }
}

static Node* style_wrap(Node* t, Element* host, u32 on, u32 off);

/**
 * Insert text at p, with no-break spaces where plain ones would vanish; return its end.
 * @param v (View*)
 * @param host (Element*)
 * @param p (DomPoint)
 * @param text (Str)
 * @return (DomPoint)
 */
static DomPoint insert_plain(View* v, Element* host, DomPoint p, Str text) {
    RichEdit* r = rich_of(v);
    p           = deepen(p);
    drop_filler(&p, host);
    if (!is_text(p.node)) {
        Node* t = text_new(v->doc, S(""));
        node_insert(p.node, t, child_at(p.node, p.off));
        p = (DomPoint){t, 0};
    }
    Text* t = as_text(p.node);
    Buf b   = {0};
    if (keeps_space(p.node))
        buf_puts(&b, text);
    else
        for (size_t i = 0; i < text.n; i++) {
            Str s     = buf_str(&t->data);
            size_t at = utf16_to_bytes(s, p.off);
            bool prev = b.n ? b.p[b.n - 1] == ' ' : !at || ch_ws((u8)s.p[at - 1]),
                 next = i + 1 < text.n ? false : at >= s.n || ch_ws((u8)s.p[at]);
            if (ch_ws((u8)text.p[i]) && (prev || next))
                buf_puts(&b, S("\xC2\xA0"));
            else
                buf_putc(&b, ch_ws((u8)text.p[i]) ? ' ' : text.p[i]);
        }
    Str s     = buf_str(&t->data);
    size_t at = utf16_to_bytes(s, p.off);
    if (b.n && b.p[0] != ' ' && (u8)b.p[0] != 0xC2 && !keeps_space(p.node) && at >= 3 &&
        !memcmp(s.p + at - 2, "\xC2\xA0", 2) && !ch_ws((u8)s.p[at - 3]) && (u8)s.p[at - 3] != 0xA0)
        text_replace(t, p.off - 1, 1, S(" "));
    u32 n       = (u32)utf8_to_utf16_len(buf_str(&b));
    bool styled = (r->style_on | r->style_off) && r->style_at.node == v->caret.node &&
                  r->style_at.off == v->caret.off;
    if (styled && n) {
        Node* x    = text_new(v->doc, buf_str(&b));
        DomPoint q = split_text(p);
        node_insert(q.node, x, child_at(q.node, q.off));
        style_wrap(x, host, r->style_on, r->style_off);
        if (!t->data.n && t->n.parent)
            node_remove(&t->n);
        p = (DomPoint){x, n};
    } else {
        text_replace(t, p.off, 0, buf_str(&b));
        p.off += n;
    }
    r->style_on = r->style_off = 0;
    buf_free(&b);
    return p;
}

/**
 * Tell whether nothing visible follows p in its block.
 * @param p (DomPoint)
 * @param host (Element*)
 * @return (bool)
 */
static bool at_block_end(DomPoint p, Element* host) {
    Element* b = block_of(p.node, host);
    if (is_text(p.node) && p.off < node_len(p.node))
        return !keeps_space(p.node) &&
               blank(str_sub(buf_str(&as_text(p.node)->data),
                             utf16_to_bytes(buf_str(&as_text(p.node)->data), p.off), SIZE_MAX)) &&
               at_block_end(after_node(p.node), host);
    Node* n = is_text(p.node)           ? node_next_skip(p.node, &b->n)
              : child_at(p.node, p.off) ? child_at(p.node, p.off)
              : p.node == &b->n         ? NULL
                                        : node_next_skip(p.node, &b->n);
    for (; n; n = node_next(n, &b->n)) {
        if (is_block(n))
            return true;
        if (is_text(n) ? as_text(n)->data.n && !blank(buf_str(&as_text(n)->data))
                       : no_content((Element*)n))
            return false;
    }
    return true;
}

/**
 * Insert a line break at p, two at the end of a block, and return the place after it.
 * @param v (View*)
 * @param host (Element*)
 * @param p (DomPoint)
 * @return (DomPoint)
 */
static DomPoint insert_br(View* v, Element* host, DomPoint p) {
    p = deepen(p);
    if (keeps_space(p.node) && is_text(p.node)) {
        bool last =
            at_block_end(p, host) && (!as_text(p.node)->data.n || p.off == node_len(p.node));
        text_replace(as_text(p.node), p.off, 0, last ? S("\n\n") : S("\n"));
        p.off++;
        return p;
    }
    bool last = at_block_end(p, host);
    p         = split_text(p);
    Node *at = child_at(p.node, p.off), *br = &el_new(v->doc, NS_HTML, T_br)->n;
    node_insert(p.node, br, at);
    if (last)
        node_insert(p.node, &el_new(v->doc, NS_HTML, T_br)->n, br->next);
    return after_node(br);
}

/**
 * Split the paragraph at p, or end a list at an empty item; return the caret place.
 * @param v (View*)
 * @param host (Element*)
 * @param p (DomPoint)
 * @return (DomPoint)
 */
static DomPoint insert_paragraph(View* v, Element* host, DomPoint p) {
    p          = deepen(p);
    Element* b = block_of(p.node, host);
    if (cell(&b->n))
        return insert_br(v, host, p);
    if (el_is(&b->n, T_li) && !has_ink(&b->n, false) && b->n.parent != &host->n && b->n.parent) {
        Node* list = b->n.parent;
        DomPoint q = split_up(before_node(&b->n), list->parent);
        Node* at   = child_at(q.node, q.off);
        node_remove(&b->n);
        Element* d = el_new(v->doc, NS_HTML, T_div);
        node_insert(q.node, &d->n, at);
        node_append(&d->n, &el_new(v->doc, NS_HTML, T_br)->n);
        if (!el_first_child(list) && list->parent)
            node_remove(list);
        if (at && is_el(at) && !el_first_child(at) && at->parent &&
            (el_is(at, T_ul) || el_is(at, T_ol)))
            node_remove(at);
        return (DomPoint){&d->n, 0};
    }
    if (b == host) {
        p          = split_up(p, &host->n);
        Element* d = el_new(v->doc, NS_HTML, T_div);
        Node *c    = child_at(&host->n, p.off), *x;
        if (!p.off || !has_ink(&host->n, true)) {
            Element* f = el_new(v->doc, NS_HTML, T_div);
            node_insert(&host->n, &f->n, c);
            node_append(&f->n, &el_new(v->doc, NS_HTML, T_br)->n);
        }
        node_insert(&host->n, &d->n, c);
        for (; c && !is_block(c); c = x) {
            x = c->next;
            node_remove(c);
            node_append(&d->n, c);
        }
        ensure_line(d);
        return deepen((DomPoint){&d->n, 0});
    }
    bool last = at_block_end(p, host), head = b->tag >= T_h1 && b->tag <= T_h6;
    Element* n;
    if (last && head && b->ns == NS_HTML) {
        n = el_new(v->doc, NS_HTML, T_div);
        node_insert(b->n.parent, &n->n, b->n.next);
    } else {
        p = split_text(p);
        n = (Element*)node_clone(&b->n, v->doc, false);
        el_remove_attr(n, A_id);
        DomPoint q = split_up(p, &b->n);
        Node *c    = child_at(&b->n, q.off), *x;
        node_insert(b->n.parent, &n->n, b->n.next);
        for (; c; c = x) {
            x = c->next;
            node_remove(c);
            node_append(&n->n, c);
        }
    }
    ensure_line(b);
    ensure_line(n);
    return deepen((DomPoint){&n->n, 0});
}

/**
 * Return the ST_ bit of a formatting tag, or 0.
 * @param e (const Element*)
 * @return (u32)
 */
static u32 tag_style(const Element* e) {
    if (e->ns != NS_HTML)
        return 0;
    switch (e->tag) {
    case T_b:
    case T_strong:
        return ST_BOLD;
    case T_i:
    case T_em:
        return ST_ITALIC;
    case T_u:
    case T_ins:
        return ST_UNDER;
    case T_s:
    case T_strike:
    case T_del:
        return ST_STRIKE;
    default:
        return 0;
    }
}

/**
 * Return the ST_ bits in effect at a node, by its computed style.
 * @param n (Node*)
 * @return (u32)
 */
static u32 style_at(Node* n) {
    u32 r                   = 0;
    Element* e              = event_element(n);
    const ComputedStyle* cs = e ? e->style : NULL;
    if (cs)
        r |= (cs->font_weight >= 600 ? ST_BOLD : 0) | (cs->font_style ? ST_ITALIC : 0);
    for (Node* x = n; x; x = flat_up(x))
        if (is_el(x) && ((Element*)x)->style) {
            u8 d = ((ComputedStyle*)((Element*)x)->style)->deco_line;
            r |= (d & 1 ? ST_UNDER : 0) | (d & 4 ? ST_STRIKE : 0);
            if (is_block(x))
                break;
        }
    return r;
}

/**
 * Put formatting on a text node and take some off, by splitting and wrapping; returns t.
 * @param t (Node*)
 * @param host (Element*)
 * @param on (u32)
 * @param off (u32)
 * @return (Node*)
 */
static Node* style_wrap(Node* t, Element* host, u32 on, u32 off) {
    static const struct {
        u32 bit;
        Atom tag;
        const char* plain;
    } k[] = {{ST_BOLD, T_b, "font-weight: normal"},
             {ST_ITALIC, T_i, "font-style: normal"},
             {ST_UNDER, T_u, NULL},
             {ST_STRIKE, T_strike, NULL}};

    for (size_t i = 0; i < ARRAY_LEN(k); i++) {
        if (off & k[i].bit) {
            for (;;) {
                Node* w = t->parent;
                while (w && w != &host->n && !is_block(w) &&
                       !(is_el(w) && tag_style((Element*)w) == k[i].bit))
                    w = w->parent;
                if (!w || w == &host->n || is_block(w))
                    break;
                split_up(before_node(t), w->parent);
                Node* piece = t;
                while (piece->parent &&
                       !(is_el(piece->parent) && tag_style((Element*)piece->parent) == k[i].bit))
                    piece = piece->parent;
                if (!piece->parent)
                    break;
                split_up(after_node(t), piece->parent->parent);
                w = piece->parent;
                for (Node *c = w->first, *x; c; c = x) {
                    x = c->next;
                    node_remove(c);
                    node_insert(w->parent, c, w);
                }
                node_remove(w);
            }
        }
        if (on & k[i].bit) {
            Element* w = el_new(t->doc, NS_HTML, k[i].tag);
            node_insert(t->parent, &w->n, t);
            node_remove(t);
            node_append(&w->n, t);
        }
    }
    return t;
}

typedef VEC(Node*) Nodes;

/**
 * Return the first node that begins at p or after it; p is not within a text.
 * @param p (DomPoint)
 * @param host (Element*)
 * @return (Node*)
 */
static Node* first_after(DomPoint p, Element* host) {
    Node* c = is_text(p.node) ? p.off ? NULL : p.node : child_at(p.node, p.off);
    return c ? c : node_next_skip(p.node, &host->n);
}

/**
 * Append the text nodes from a to b, split at the ends.
 * @param a (DomPoint)
 * @param b (DomPoint)
 * @param host (Element*)
 * @param out (Nodes*)
 * @return (void)
 */
static void texts_in(DomPoint a, DomPoint b, Element* host, Nodes* out) {
    if (is_text(b.node) && b.off < node_len(b.node) && b.off) {
        text_split(as_text(b.node), b.off);
    }
    if (is_text(a.node) && a.off && a.off < node_len(a.node)) {
        Node* n = text_split(as_text(a.node), a.off);
        if (b.node == a.node)
            b = (DomPoint){n, b.off - a.off};
        a = (DomPoint){n, 0};
    }
    Node *from = first_after(a, host), *stop = first_after(b, host);
    for (Node* n = from; n && n != stop; n = node_next(n, &host->n))
        if (is_text(n) && as_text(n)->data.n &&
            (!blank(buf_str(&as_text(n)->data)) || keeps_space(n) || n->box))
            vec_push(out, n);
}

/**
 * Select the text nodes that were formatted, now and when the step is redone.
 * @param v (View*)
 * @param t (Nodes*)
 * @return (void)
 */
static void after_format(View* v, Nodes* t) {
    if (!t->n)
        return;
    DomPoint a = {t->p[0], 0}, b = {vec_last(t), node_len(vec_last(t))};
    Step* s = rich_of(v)->list.n ? &vec_last(&rich_of(v)->list) : NULL;
    if (s) {
        step_point(&s->a1, a);
        step_point(&s->f1, b);
    }
    if (a.node->in_document && b.node->in_document)
        sel_set(v, a, b);
}

/**
 * Fire beforeinput; false when it was cancelled or the caret is no longer in host.
 * @param v (View*)
 * @param host (Element*)
 * @param data (Str)
 * @param type (const char*)
 * @return (bool)
 */
static bool begin_input(View* v, Element* host, Str data, const char* type) {
    return fire_input(v, host, "beforeinput", data, type) && in_view(v, host) && v->caret.node &&
           v->caret.node->in_document && node_contains(&host->n, v->caret.node);
}

/**
 * Toggle a style on the selection, or for the next text typed when there is only a caret.
 * @param v (View*)
 * @param host (Element*)
 * @param bit (u32)
 * @param type (const char*)
 * @return (void)
 */
static void format(View* v, Element* host, u32 bit, const char* type) {
    DomPoint a, b;
    RichEdit* r = rich_of(v);
    if (host_plain(host))
        return;
    bool some = sel_range(v, &a, &b);
    u32 now   = style_at(some ? deepen(a).node : v->caret.node);
    if (!some) {
        bool here = r->style_at.node == v->caret.node && r->style_at.off == v->caret.off;
        if (!here)
            r->style_on = r->style_off = 0;
        r->style_at = v->caret;
        bool on     = r->style_on & bit ? true : r->style_off & bit ? false : now & bit;
        r->style_on &= ~bit;
        r->style_off &= ~bit;
        if (on != !!(now & bit))
            return;
        if (on)
            r->style_off |= bit;
        else
            r->style_on |= bit;
        return;
    }
    if (!begin_input(v, host, (Str){0}, type) || !sel_range(v, &a, &b))
        return;
    Nodes t = {0};
    begin(v, host, false);
    texts_in(a, b, host, &t);
    for (size_t i = 0; i < t.n; i++)
        if (selectable(t.p[i]))
            style_wrap(t.p[i], host, now & bit ? 0 : bit, now & bit ? bit : 0);
    end(v, (DomPoint){0});
    after_format(v, &t);
    vec_free(&t);
    fire_input(v, host, "input", (Str){0}, type);
}

/**
 * Tell whether pasted markup may keep an attribute; URLs that run a script may not stay.
 * @param a (const Attr*)
 * @return (bool)
 */
static bool attr_allowed(const Attr* a) {
    static const Atom good[] = {A_href,    A_src, A_alt,  A_title, A_width, A_height, A_colspan,
                                A_rowspan, A_dir, A_lang, A_start, A_type,  A_style};
    bool ok                  = false;
    for (size_t i = 0; i < ARRAY_LEN(good); i++)
        ok |= a->name == good[i];
    if (!ok || (a->name != A_href && a->name != A_src))
        return ok;
    char scheme[12] = {0};
    size_t n        = 0;
    for (size_t i = 0; i < a->value.n && n < 11; i++)
        if ((u8)a->value.p[i] > 32)
            scheme[n++] = (char)ch_lower((u8)a->value.p[i]);
    return strncmp(scheme, "javascript:", 11) != 0;
}

/**
 * Tell whether pasted markup may not keep a node: comments, foreign and active elements.
 * @param n (const Node*)
 * @return (bool)
 */
static bool node_forbidden(const Node* n) {
    static const Atom bad[] = {T_script, T_style,    T_link,     T_meta,   T_iframe,
                               T_frame,  T_frameset, T_object,   T_embed,  T_base,
                               T_title,  T_noscript, T_template, T_applet, T_head};
    if (n->type == NODE_COMMENT || n->type == NODE_PI)
        return true;
    if (!is_el(n))
        return false;
    const Element* e = (const Element*)n;
    for (size_t i = 0; i < ARRAY_LEN(bad); i++)
        if (e->tag == bad[i])
            return true;
    return e->ns != NS_HTML;
}

/**
 * Remove from pasted markup whatever could run or load documents, and unknown attributes.
 * @param top (Node*)
 * @return (void)
 */
static void sanitize(Node* top) {
    for (Node *n = top->first, *next; n; n = next) {
        if (node_forbidden(n)) {
            next = node_next_skip(n, top);
            node_remove(n);
            continue;
        }
        next = node_next(n, top);
        if (!is_el(n))
            continue;
        Element* e = (Element*)n;
        for (size_t i = e->attrs.n; i-- > 0;)
            if (!attr_allowed(&e->attrs.p[i]))
                el_remove_attr(e, e->attrs.p[i].name);
    }
}

/**
 * Insert a fragment at p, splitting the paragraph if it has blocks; return its end.
 * @param v (View*)
 * @param host (Element*)
 * @param p (DomPoint)
 * @param frag (Node*)
 * @return (DomPoint)
 */
static DomPoint insert_fragment(View* v, Element* host, DomPoint p, Node* frag) {
    bool blocks = false;
    for (Node* n = frag->first; n; n = n->next)
        blocks |= is_block(n);
    if (!frag->first) {
        return p;
    }
    Node* last = frag->last;
    p          = deepen(p);
    if (!blocks) {
        drop_filler(&p, host);
        p = split_text(p);
        node_insert(p.node, frag, child_at(p.node, p.off));
        return deepen(after_node(last));
    }
    Element* b = block_of(p.node, host);
    if (cell(&b->n))
        b = NULL;
    bool empty = b && !has_ink(&b->n, false);
    if (!b || b == host) {
        Element* in = b ? host : block_of(p.node, host);
        if (empty)
            drop_filler(&p, host);
        p = split_up(p, &in->n);
        node_insert(&in->n, frag, child_at(&in->n, p.off));
    } else if (empty) {
        Node* up = b->n.parent;
        node_insert(up, frag, &b->n);
        node_remove(&b->n);
    } else {
        Node* up = b->n.parent;
        p        = split_up(p, up);
        node_insert(up, frag, child_at(up, p.off));
    }
    return deepen(is_el(last) && !no_content((Element*)last) ? (DomPoint){last, node_len(last)}
                                                             : after_node(last));
}

/**
 * Store the selection inside host; false when it is only a caret, stored in both.
 * @param v (View*)
 * @param host (Element*)
 * @param a (DomPoint*)
 * @param b (DomPoint*)
 * @return (bool)
 */
static bool range_in(View* v, Element* host, DomPoint* a, DomPoint* b) {
    if (!sel_range(v, a, b)) {
        *a = *b = v->caret;
        return false;
    }
    DomPoint s = {&host->n, 0}, e = {&host->n, node_len(&host->n)};
    if (!node_contains(&host->n, a->node))
        *a = s;
    if (!node_contains(&host->n, b->node))
        *b = e;
    return point_cmp(*a, *b) < 0;
}

/**
 * Delete the selection inside host and return the caret place.
 * @param v (View*)
 * @param host (Element*)
 * @return (DomPoint)
 */
static DomPoint clear_selection(View* v, Element* host) {
    DomPoint a, b;
    return range_in(v, host, &a, &b) ? delete_range(host, a, b) : a;
}

/**
 * Insert text over the selection as the user, line by line; type is the inputType.
 * @param v (View*)
 * @param host (Element*)
 * @param text (Str)
 * @param type (const char*)
 * @return (void)
 */
void rich_insert(View* v, Element* host, Str text, const char* type) {
    if (!text.n || !in_view(v, host))
        return;
    bool typed = !strcmp(type, "insertText"), pre = keeps_space(&host->n);
    keep(host);
    if (begin_input(v, host, typed ? text : (Str){0}, type)) {
        begin(v, host, typed);
        DomPoint p = clear_selection(v, host);
        for (size_t i = 0; i <= text.n;) {
            size_t k = i;
            while (k < text.n && (pre || (text.p[k] != '\n' && text.p[k] != '\r')))
                k++;
            if (k > i)
                p = insert_plain(v, host, p, str_sub(text, i, k));
            if (k >= text.n)
                break;
            if (text.p[k] == '\r' && k + 1 < text.n && text.p[k + 1] == '\n')
                k++;
            p = insert_br(v, host, p);
            i = k + 1;
        }
        end(v, p);
        fire_input(v, host, "input", typed ? text : (Str){0}, type);
    }
    drop(host);
}

/**
 * Insert markup over the selection, an <hr> for a null html; safe sanitizes it first.
 * @param v (View*)
 * @param host (Element*)
 * @param html (Str)
 * @param type (const char*)
 * @param safe (bool)
 * @return (void)
 */
static void insert_html(View* v, Element* host, Str html, const char* type, bool safe) {
    if (!in_view(v, host))
        return;
    keep(host);
    if (begin_input(v, host, (Str){0}, type)) {
        Node* f =
            html.p ? html_parse_fragment(v->doc, host, html, false, false) : fragment_new(v->doc);
        if (!html.p)
            node_append(f, &el_new(v->doc, NS_HTML, T_hr)->n);
        if (f && safe)
            sanitize(f);
        begin(v, host, false);
        DomPoint p = clear_selection(v, host);
        if (f)
            p = insert_fragment(v, host, p, f);
        end(v, p);
        fire_input(v, host, "input", (Str){0}, type);
    }
    drop(host);
}

/**
 * Insert pasted or dropped markup over the selection after sanitizing it.
 * @param v (View*)
 * @param host (Element*)
 * @param html (Str)
 * @param type (const char*)
 * @return (void)
 */
void rich_insert_html(View* v, Element* host, Str html, const char* type) {
    insert_html(v, host, html, type, true);
}

/**
 * Insert a paragraph or a line break over the selection.
 * @param v (View*)
 * @param host (Element*)
 * @param paragraph (bool)
 * @return (void)
 */
static void rich_line(View* v, Element* host, bool paragraph) {
    const char* type = paragraph ? "insertParagraph" : "insertLineBreak";
    keep(host);
    if (begin_input(v, host, (Str){0}, type)) {
        begin(v, host, false);
        DomPoint p = clear_selection(v, host);
        end(v, paragraph ? insert_paragraph(v, host, p) : insert_br(v, host, p));
        fire_input(v, host, "input", (Str){0}, type);
    }
    drop(host);
}

/**
 * Delete the selection or one unit from the caret; at a paragraph start undo its format.
 * @param v (View*)
 * @param host (Element*)
 * @param u (Unit)
 * @param fwd (bool)
 * @param type (const char*)
 * @return (void)
 */
static void delete_step(View* v, Element* host, Unit u, bool fwd, const char* type) {
    keep(host);
    if (begin_input(v, host, (Str){0}, type)) {
        DomPoint a, b;
        view_update(v);
        bool typing = u == UNIT_CHAR;
        if (!range_in(v, host, &a, &b)) {
            DomPoint to =
                u == UNIT_LINE ? point_line_end(v, a, fwd, host) : point_step(a, u, fwd, host);
            if (u == UNIT_LINE && point_cmp(to, a) == 0)
                to = point_step(a, UNIT_CHAR, fwd, host);
            if (fwd)
                b = to;
            else
                a = to;
        } else
            typing = false;
        if (point_cmp(a, b) < 0) {
            begin(v, host, typing);
            end(v, delete_range(host, a, b));
        } else if (!fwd && u == UNIT_CHAR) {
            Element* bl = block_of(a.node, host);
            if (el_is(&bl->n, T_li) && bl->n.parent != &host->n && bl->n.parent->parent) {
                begin(v, host, false);
                Node* list = bl->n.parent;
                Element* d = el_new(v->doc, NS_HTML, T_div);
                node_insert(list->parent, &d->n, list);
                while (bl->n.first) {
                    Node* c = bl->n.first;
                    node_remove(c);
                    node_append(&d->n, c);
                }
                node_remove(&bl->n);
                if (!el_first_child(list))
                    node_remove(list);
                ensure_line(d);
                end(v, deepen((DomPoint){&d->n, 0}));
            }
        }
        fire_input(v, host, "input", (Str){0}, type);
    }
    drop(host);
}

/**
 * Delete the selection, if there is one; type is the inputType to report.
 * @param v (View*)
 * @param host (Element*)
 * @param type (const char*)
 * @return (void)
 */
void rich_delete(View* v, Element* host, const char* type) {
    DomPoint a, b;
    if (range_in(v, host, &a, &b))
        delete_step(v, host, UNIT_CHAR, false, type);
}

/**
 * Run an editing command in contenteditable; false when it does not know it.
 * @param v (View*)
 * @param host (Element*)
 * @param cmd (Str)
 * @return (bool)
 */
bool rich_command(View* v, Element* host, Str cmd) {
    static const struct {
        const char* cmd;
        u8 unit;
        bool fwd;
        const char* type;
    } k[] = {
        {"deleteBackward", UNIT_CHAR, 0, "deleteContentBackward"},
        {"deleteForward", UNIT_CHAR, 1, "deleteContentForward"},
        {"deleteBackwardByDecomposingPreviousCharacter", UNIT_CHAR, 0, "deleteContentBackward"},
        {"deleteWordBackward", UNIT_WORD, 0, "deleteWordBackward"},
        {"deleteWordForward", UNIT_WORD, 1, "deleteWordForward"},
        {"deleteToBeginningOfLine", UNIT_LINE, 0, "deleteSoftLineBackward"},
        {"deleteToEndOfLine", UNIT_LINE, 1, "deleteSoftLineForward"},
        {"deleteToBeginningOfParagraph", UNIT_LINE, 0, "deleteHardLineBackward"},
        {"deleteToEndOfParagraph", UNIT_LINE, 1, "deleteHardLineForward"}};

    for (size_t i = 0; i < ARRAY_LEN(k); i++)
        if (str_eq(cmd, str_c(k[i].cmd))) {
            delete_step(v, host, (Unit)k[i].unit, k[i].fwd, k[i].type);
            return true;
        }
    if (str_eq(cmd, S("insertNewline")) || str_eq(cmd, S("insertParagraphSeparator"))) {
        rich_line(v, host, !host_plain(host));
        return true;
    }
    if (str_eq(cmd, S("insertLineBreak")) || str_eq(cmd, S("insertNewlineIgnoringFieldEditor"))) {
        rich_line(v, host, false);
        return true;
    }
    if (str_eq(cmd, S("undo")) || str_eq(cmd, S("redo"))) {
        keep(host);
        rich_undo(v, host, cmd.p[0] == 'r');
        drop(host);
        return true;
    }

    static const struct {
        const char* cmd;
        u32 bit;
        const char* type;
    } f[] = {{"bold", ST_BOLD, "formatBold"},
             {"italic", ST_ITALIC, "formatItalic"},
             {"underline", ST_UNDER, "formatUnderline"},
             {"strikeThrough", ST_STRIKE, "formatStrikeThrough"}};

    for (size_t i = 0; i < ARRAY_LEN(f); i++)
        if (str_ieq(cmd, str_c(f[i].cmd))) {
            view_update(v);
            keep(host);
            format(v, host, f[i].bit, f[i].type);
            drop(host);
            return true;
        }
    return false;
}

/**
 * Store the ends of the marked text of an input method; false when there is none.
 * @param v (View*)
 * @param a (DomPoint*)
 * @param b (DomPoint*)
 * @return (bool)
 */
bool rich_composition(View* v, DomPoint* a, DomPoint* b) {
    RichEdit* r = ui_of(v)->rich;
    if (!r || !r->composing || !r->comp || !r->comp->n.in_document)
        return false;
    *a = (DomPoint){&r->comp->n, r->comp_off};
    *b = (DomPoint){&r->comp->n, r->comp_off + r->comp_n};
    return true;
}

/**
 * Replace the marked text of an input method; commit, or an empty text, ends it.
 * @param v (View*)
 * @param host (Element*)
 * @param text (Str)
 * @param commit (bool)
 * @return (void)
 */
void rich_compose(View* v, Element* host, Str text, bool commit) {
    RichEdit* r = rich_of(v);
    DomPoint a, b;
    keep(host);
    bool on = rich_composition(v, &a, &b);
    if (!on) {
        if (!text.n)
            goto out;
        Buf sel = {0};
        sel_text(v, &sel);
        fire_input(v, host, "compositionstart", sel.n ? buf_str(&sel) : S(""), NULL);
        buf_free(&sel);
        if (!in_view(v, host))
            goto out;
    }
    fire_input(v, host, "beforeinput", text.n ? text : S(""), "insertCompositionText");
    if (in_view(v, host))
        fire_input(v, host, "compositionupdate", text.n ? text : S(""), NULL);
    if (!in_view(v, host) || !v->caret.node || !node_contains(&host->n, v->caret.node))
        goto out;
    if (on && !rich_composition(v, &a, &b))
        goto out;
    r = rich_of(v);
    if (!on)
        r->open = false;
    begin(v, host, true);
    vec_last(&r->list).typing = true;
    if (!on) {
        DomPoint p = clear_selection(v, host);
        p          = insert_plain(v, host, p, S("\xE2\x80\x8B"));
        text_replace(as_text(p.node), p.off - 1, 1, (Str){0});
        a            = (DomPoint){p.node, p.off - 1};
        b            = a;
        r->comp      = as_text(p.node);
        r->composing = true;
    }
    if (b.off > node_len(b.node))
        b.off = node_len(b.node);
    if (a.off > b.off)
        a.off = b.off;
    text_replace(as_text(a.node), a.off, b.off - a.off, text);
    r->comp_off = a.off;
    r->comp_n   = (u32)utf8_to_utf16_len(text);
    bool over   = commit || !text.n;
    if (over)
        r->composing = false;
    end(v, (DomPoint){a.node, a.off + r->comp_n});
    if (!live(v))
        goto out;
    r->open = !over;
    fire_input(v, host, "input", text.n ? text : S(""), "insertCompositionText");
    if (over && in_view(v, host))
        fire_input(v, host, "compositionend", text.n ? text : S(""), NULL);
out:
    drop(host);
}

/**
 * End a composition, leaving the marked text as it is.
 * @param v (View*)
 * @return (void)
 */
void rich_compose_end(View* v) {
    DomPoint a, b;
    Element* h;
    if (!rich_composition(v, &a, &b))
        return;
    h     = editing_host(a.node);
    Str s = buf_str(&as_text(a.node)->data);
    Buf t = {0};
    buf_puts(&t, str_sub(s, utf16_to_bytes(s, a.off), utf16_to_bytes(s, b.off)));
    if (h)
        rich_compose(v, h, buf_str(&t), true);
    else
        rich_of(v)->composing = false;
    buf_free(&t);
}

static const char* const commands[] = {"insertText",
                                       "insertHTML",
                                       "delete",
                                       "forwardDelete",
                                       "insertParagraph",
                                       "insertLineBreak",
                                       "selectAll",
                                       "copy",
                                       "cut",
                                       "paste",
                                       "undo",
                                       "redo",
                                       "bold",
                                       "italic",
                                       "underline",
                                       "strikeThrough",
                                       "createLink",
                                       "unlink",
                                       "formatBlock",
                                       "insertHorizontalRule",
                                       "defaultParagraphSeparator"};

/**
 * Return the index of an execCommand name, or -1 when it is not supported.
 * @param c (Str)
 * @return (int)
 */
static int command_id(Str c) {
    for (size_t i = 0; i < ARRAY_LEN(commands); i++)
        if (str_ieq(c, str_c(commands[i])))
            return (int)i;
    return -1;
}

/**
 * Unwrap every link around the text from a to b; false when there is none.
 * @param v (View*)
 * @param host (Element*)
 * @param a (DomPoint)
 * @param b (DomPoint)
 * @return (bool)
 */
static bool unlink_all(View* v, Element* host, DomPoint a, DomPoint b) {
    bool any = false;
    Nodes t  = {0};
    texts_in(a, b, host, &t);
    for (size_t i = 0; i < t.n; i++)
        for (Node* n = t.p[i]->parent; n && n != &host->n; n = n->parent)
            if (el_is(n, T_a)) {
                while (n->first) {
                    Node* c = n->first;
                    node_remove(c);
                    node_insert(n->parent, c, n);
                }
                node_remove(n);
                any = true;
                break;
            }
    UNUSED(v);
    vec_free(&t);
    return any;
}

/**
 * Get the tag that a value of formatBlock names, with or without "<" and ">".
 * @param val (Str)
 * @return (Atom) 0 when it names none that is allowed
 */
static Atom format_tag(Str val) {
    static const Atom ok[] = {T_div,     T_p,     T_h1,     T_h2,         T_h3,      T_h4,
                              T_h5,      T_h6,    T_pre,    T_blockquote, T_address, T_section,
                              T_article, T_aside, T_header, T_footer,     T_nav,     T_main};
    if (val.n > 2 && val.p[0] == '<' && val.p[val.n - 1] == '>')
        val = str_sub(val, 1, val.n - 1);
    for (size_t i = 0; i < ARRAY_LEN(ok); i++)
        if (str_ieq(val, atom_str(ok[i])))
            return ok[i];
    return 0;
}

/**
 * Put the line of loose text around a node of the host in a div of its own.
 * @param v (View*)
 * @param host (Element*)
 * @param n (Node*)
 * @return (Element*) the div
 */
static Element* wrap_line(View* v, Element* host, Node* n) {
    DomPoint q = split_up(before_node(n), &host->n);
    Node *c    = child_at(&host->n, q.off), *next;
    Element* d = el_new(v->doc, NS_HTML, T_div);
    node_insert(&host->n, &d->n, c);
    for (; c && !is_block(c); c = next) {
        next = c->next;
        node_remove(c);
        node_append(&d->n, c);
    }
    return d;
}

/**
 * Collect the paragraphs between two points; loose lines of the host are wrapped first.
 * @param v (View*)
 * @param host (Element*)
 * @param a (DomPoint)
 * @param b (DomPoint)
 * @param out (Nodes*)
 * @return (void)
 */
static void paragraphs_in(View* v, Element* host, DomPoint a, DomPoint b, Nodes* out) {
    for (Node* n = &host->n; n; n = node_next(n, &host->n)) {
        if (!is_text(n) || point_cmp((DomPoint){n, node_len(n)}, a) < 0 ||
            point_cmp((DomPoint){n, 0}, b) > 0)
            continue;
        Element* x = block_of(n, host);
        if (x == host)
            vec_push(out, &wrap_line(v, host, n)->n);
        else if (!cell(&x->n) && !el_is(&x->n, T_li) && (!out->n || vec_last(out) != &x->n))
            vec_push(out, &x->n);
    }
}

/**
 * Put an element of another tag, with the same attributes and children, in the place of one.
 * @param v (View*)
 * @param o (Element*)
 * @param tag (Atom)
 * @return (void)
 */
static void change_tag(View* v, Element* o, Atom tag) {
    Element* n = el_new(v->doc, NS_HTML, tag);
    for (size_t k = 0; k < o->attrs.n; k++)
        el_set(n, o->attrs.p[k].name, o->attrs.p[k].value);
    node_insert(o->n.parent, &n->n, &o->n);
    while (o->n.first) {
        Node* c = o->n.first;
        node_remove(c);
        node_append(&n->n, c);
    }
    node_remove(&o->n);
}

/**
 * Turn the paragraphs of the selection into elements of the tag val names; false if it may not.
 * @param v (View*)
 * @param host (Element*)
 * @param val (Str)
 * @return (bool)
 */
static bool block_format(View* v, Element* host, Str val) {
    Atom tag = format_tag(val);
    if (!tag || !begin_input(v, host, (Str){0}, ""))
        return false;
    DomPoint a, b, at = v->caret;
    range_in(v, host, &a, &b);
    begin(v, host, false);
    Nodes blocks = {0};
    paragraphs_in(v, host, a, b, &blocks);
    for (size_t i = 0; i < blocks.n; i++) {
        Element* o = (Element*)blocks.p[i];
        if (o->tag != tag && o->n.parent)
            change_tag(v, o, tag);
    }
    vec_free(&blocks);
    end(v, point_ok(v, at) ? at : (DomPoint){&host->n, 0});
    fire_input(v, host, "input", (Str){0}, "");
    return true;
}

/**
 * Get the editing command that carries out a command of execCommand; NULL for the other ones.
 * @param cmd (Str)
 * @return (const char*)
 */
static const char* edit_name(Str cmd) {
    static const struct {
        const char *cmd, *edit;
    } map[] = {{"delete", "deleteBackward"},
               {"forwardDelete", "deleteForward"},
               {"insertParagraph", "insertNewline"},
               {"insertLineBreak", "insertLineBreak"},
               {"undo", "undo"},
               {"redo", "redo"},
               {"bold", "bold"},
               {"italic", "italic"},
               {"underline", "underline"},
               {"strikeThrough", "strikeThrough"}};

    for (size_t i = 0; i < ARRAY_LEN(map); i++)
        if (str_eq(cmd, str_c(map[i].cmd)))
            return map[i].edit;
    return NULL;
}

/**
 * Put each text of a list in a new link to a URL.
 * @param v (View*)
 * @param texts (const Nodes*)
 * @param url (Str)
 * @return (void)
 */
static void link_texts(View* v, const Nodes* texts, Str url) {
    for (size_t i = 0; i < texts->n; i++) {
        Element* l = el_new(v->doc, NS_HTML, T_a);
        el_set(l, A_href, url);
        node_insert(texts->p[i]->parent, &l->n, texts->p[i]);
        node_remove(texts->p[i]);
        node_append(&l->n, texts->p[i]);
    }
}

/**
 * Make the selection a link, or take the links in it away.
 * @param v (View*)
 * @param h (Element*)
 * @param make (bool)
 * @param url (Str) for make
 * @return (bool) false when nothing is selected, url is empty or a listener objected
 */
static bool link_command(View* v, Element* h, bool make, Str url) {
    DomPoint a, b;
    const char* type = make ? "insertLink" : "";
    Str data         = make ? url : (Str){0};
    if (!range_in(v, h, &a, &b) || (make && !url.n) || !begin_input(v, h, data, type) ||
        !range_in(v, h, &a, &b))
        return false;
    begin(v, h, false);
    unlink_all(v, h, a, b);
    Nodes texts = {0};
    if (make) {
        texts_in(a, b, h, &texts);
        link_texts(v, &texts, url);
    }
    end(v, (DomPoint){0});
    after_format(v, &texts);
    vec_free(&texts);
    fire_input(v, h, "input", data, type);
    return true;
}

/**
 * Carry out a command of execCommand that inserts what value says or a rule.
 * @param v (View*)
 * @param f (Element*) the field typed into, or NULL
 * @param h (Element*) the editing host, or NULL
 * @param cmd (Str)
 * @param value (Str)
 * @param ok (bool*) gets whether it could be done
 * @return (bool) false when cmd is no such command
 */
static bool insert_command(View* v, Element* f, Element* h, Str cmd, Str value, bool* ok) {
    if (str_eq(cmd, S("insertText"))) {
        if (f)
            edit_field_insert(v, f, value, "insertText");
        else if (h)
            rich_insert(v, h, value, "insertText");
        *ok = true;
        return true;
    }
    bool rule = str_eq(cmd, S("insertHorizontalRule"));
    if (!rule && !str_eq(cmd, S("insertHTML")))
        return false;
    *ok = h != NULL;
    if (h && rule)
        insert_html(v, h, (Str){0}, "insertHorizontalRule", false);
    else if (h)
        insert_html(v, h, value.p ? value : S(""), "", false);
    return true;
}

/**
 * Carry out a command of execCommand that is enabled; false when it failed.
 * @param v (View*)
 * @param f (Element*) the field typed into, or NULL
 * @param h (Element*) the editing host, or NULL
 * @param cmd (Str) as spelled in commands
 * @param value (Str)
 * @return (bool)
 */
static bool exec_command(View* v, Element* f, Element* h, Str cmd, Str value) {
    const char* edit = edit_name(cmd);
    bool ok, make = str_eq(cmd, S("createLink"));
    if (edit)
        return f ? edit_field_command(v, f, str_c(edit)) : h && rich_command(v, h, str_c(edit));
    if (insert_command(v, f, h, cmd, value, &ok))
        return ok;
    if (str_eq(cmd, S("formatBlock")))
        return h && !host_plain(h) && block_format(v, h, value);
    if (make || str_eq(cmd, S("unlink")))
        return h && link_command(v, h, make, value);
    if (str_eq(cmd, S("copy")))
        clipboard_event(v, "copy", false, false);
    else if (str_eq(cmd, S("cut")))
        clipboard_event(v, "cut", true, false);
    else if (!str_eq(cmd, S("selectAll")))
        return false;
    else if (f)
        edit_field_command(v, f, cmd);
    else
        select_all(v, h);
    return true;
}

/**
 * Run document.execCommand; false when the command is unknown, disabled or failed.
 * @param p (Page*)
 * @param cmd (Str)
 * @param value (Str)
 * @return (bool)
 */
bool page_exec_command(Page* p, Str cmd, Str value) {
    int id = command_id(cmd);
    if (!p || p->dead || id < 0)
        return false;
    View* v = p->v;
    Element *f, *h;
    if (!page_query_command(p, cmd, 1, NULL))
        return false;
    engine_enter(p->b);
    view_update(v);
    if (!typing_in(v, &f, &h) && v->caret.node)
        h = editing_host(v->caret.node);
    keep(f);
    keep(h);
    bool ok = exec_command(v, f, h, str_c(commands[id]), value);
    drop(f);
    drop(h);
    engine_leave(p->b);
    return ok;
}

/**
 * Tell whether a command of execCommand can do something now.
 * @param v (View*)
 * @param f (Element*) the field typed into, or NULL
 * @param h (Element*) the editing host, or NULL
 * @param cmd (Str)
 * @return (bool)
 */
static bool command_enabled(View* v, Element* f, Element* h, Str cmd) {
    DomPoint a, b;
    bool copy = str_eq(cmd, S("copy"));
    if (str_eq(cmd, S("selectAll")))
        return true;
    if (str_eq(cmd, S("paste")))
        return false;
    if (str_eq(cmd, S("undo")) || str_eq(cmd, S("redo")))
        return f || h;
    if (!copy && !str_eq(cmd, S("cut")))
        return f ? control_mutable(f) : h != NULL;
    if (f)
        return control_type(f) != CTL_PASSWORD && field_selected(f).n;
    return (copy || h) && sel_range(v, &a, &b);
}

/**
 * Tell whether text typed at the caret or the start of the selection gets a style.
 * @param v (View*)
 * @param cmd (Str) bold, italic, underline or strikeThrough; false for others
 * @return (bool)
 */
static bool command_state(View* v, Str cmd) {
    u32 bit = str_eq(cmd, S("bold"))            ? ST_BOLD
              : str_eq(cmd, S("italic"))        ? ST_ITALIC
              : str_eq(cmd, S("underline"))     ? ST_UNDER
              : str_eq(cmd, S("strikeThrough")) ? ST_STRIKE
                                                : 0;
    if (!bit || !v->caret.node)
        return false;
    DomPoint a, b;
    RichEdit* r = ui_of(v)->rich;
    a           = sel_range(v, &a, &b) ? deepen(a) : v->caret;
    if (r && r->style_at.node == v->caret.node && r->style_at.off == v->caret.off &&
        ((r->style_on | r->style_off) & bit))
        return r->style_on & bit;
    return style_at(a.node) & bit;
}

/**
 * Answer queryCommand: what 0 supported, 1 enabled, 2 state, 4 value, written to out.
 * @param p (Page*)
 * @param cmd (Str)
 * @param what (int)
 * @param out (Buf*)
 * @return (bool)
 */
bool page_query_command(Page* p, Str cmd, int what, Buf* out) {
    int id = command_id(cmd);
    if (!p || p->dead || id < 0)
        return false;
    View* v = p->v;
    Element *f, *h;
    if (!typing_in(v, &f, &h) && v->caret.node && v->caret.node->in_document)
        h = editing_host(v->caret.node);
    Str c = str_c(commands[id]);
    switch (what) {
    case 0:
        return true;
    case 1:
        return command_enabled(v, f, h, c);
    case 2:
        if (!h)
            return false;
        page_update_rendering(p);
        return command_state(v, c);
    case 4:
        if (out && str_eq(c, S("formatBlock")) && h && v->caret.node) {
            Element* x = block_of(v->caret.node, h);
            if (x != h)
                buf_puts(out, atom_str(x->tag));
        }
        if (out && str_eq(c, S("defaultParagraphSeparator")))
            buf_puts(out, S("div"));
        return true;
    default:
        return false;
    }
}
