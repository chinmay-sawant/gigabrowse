#include "range.h"

/**
 * Mark the wrappers of the two boundary containers of a range.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void range_trace(JSTracer* t, void* p) {
    js_trace(t, ((WebRange*)p)->js[0]);
    js_trace(t, ((WebRange*)p)->js[1]);
}

/**
 * Remove a dead live range from the list of its runtime.
 * @param jrt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void range_finalize(JSRuntime* jrt, void* p) {
    WebRT* rt = web_rt(jrt);
    if (((WebRange*)p)->live)
        VEC_UNLINK(&rt->ranges, p);
}

WEB_CLASS(Range, .trace = range_trace, .finalize = range_finalize);
WEB_CLASS(StaticRange, .trace = range_trace, .finalize = range_finalize);
WEB_EXPOSE(AbstractRange, NodeRange)

/**
 * Return the length of a node as DOM defines it: UTF-16 units of data or number of children.
 * @param n (const Node*)
 * @return (u32)
 */
u32 web_node_length(const Node* n) {
    if (n->type == NODE_DOCTYPE || n->type == NODE_ATTR)
        return 0;
    if (n->type == NODE_TEXT || n->type == NODE_CDATA || n->type == NODE_COMMENT ||
        n->type == NODE_PI)
        return (u32)text_len16((const Text*)n);
    u32 k = 0;
    for (const Node* c = n->first; c; c = c->next)
        k++;
    return k;
}

#define len_of web_node_length

/**
 * Set both boundary points without any check and keep their containers alive.
 * @param r (WebRange*)
 * @param s (Bound)
 * @param e (Bound)
 * @return (void)
 */
void web_range_set(WebRange* r, Bound s, Bound e) {
    Web* w   = r->o.w;
    r->js[0] = web_wrap_node(w, s.n);
    r->js[1] = web_wrap_node(w, e.n);
    r->s     = s;
    r->e     = e;
    web_highlights_changed(w);
}

/**
 * Create a live Range between two boundary points; the caller has checked their order.
 * @param w (Web*)
 * @param s (Bound)
 * @param e (Bound)
 * @return (WebRange*)
 */
WebRange* web_range_new(Web* w, Bound s, Bound e) {
    WebRange* r = web_obj_new(w, WI_Range, sizeof *r);
    r->live     = true;
    vec_push(&w->rt->ranges, r);
    web_range_set(r, s, e);
    return r;
}

/**
 * Return the position of a relative to b in one tree: -1 before, 0 equal, 1 after.
 * @param a (Bound)
 * @param b (Bound)
 * @return (int)
 */
int web_bound_cmp(Bound a, Bound b) {
    if (a.n == b.n)
        return a.off < b.off ? -1 : a.off > b.off;
    u32 p = node_compare_position(a.n, b.n);
    if (p & 2 && !(p & 1))
        return -web_bound_cmp(b, a);
    if (p & 16) {
        const Node* c = b.n;
        while (c->parent != a.n)
            c = c->parent;
        if (node_index(c) < a.off)
            return 1;
    }
    return -1;
}

/**
 * Clear the boundary containers that point to n, which is about to be freed.
 * @param rt (WebRT*)
 * @param n (Node*)
 * @return (void)
 */
void web_ranges_node_gone(WebRT* rt, Node* n) {
    for (size_t i = 0; i < rt->ranges.n; i++) {
        WebRange* r = rt->ranges.p[i];
        if (r->s.n == n)
            r->s.n = NULL;
        if (r->e.n == n)
            r->e.n = NULL;
    }
}

/**
 * Move the boundary b of r to offset off in n and keep n alive.
 * @param r (WebRange*)
 * @param b (Bound*)
 * @param n (Node*)
 * @param off (u32)
 * @return (void)
 */
static void moved_to(WebRange* r, Bound* b, Node* n, u32 off) {
    b->n   = n;
    b->off = off;

    Web* was          = web_world_set(r->o.w->rt, r->o.w);
    r->js[b == &r->e] = web_wrap_node(web_of_node(n), n);
    r->o.w->rt->world = was;
}

#define EACH_BOUND(b)                                                                              \
    for (size_t i_ = 0; i_ < rt->ranges.n * 2; i_++)                                               \
        for (WebRange* r = rt->ranges.p[i_ / 2]; r; r = NULL)                                      \
            for (Bound* b = i_ & 1 ? &r->e : &r->s; b && b->n; b = NULL)

/**
 * Run the live range steps for the removal of n from parent, where it followed prev.
 * @param rt (WebRT*)
 * @param n (Node*)
 * @param parent (Node*)
 * @param prev (Node*)
 * @return (void)
 */
void web_ranges_removed(WebRT* rt, Node* n, Node* parent, Node* prev) {
    u32 at     = 0;
    bool known = false;
    EACH_BOUND(b) {
        bool in = b->n == n || (n->first && node_contains(n, b->n)), here = b->n == parent;
        if (!in && !here)
            continue;
        if (!known) {
            known = true;
            at    = prev ? node_index(prev) + 1 : 0;
        }
        if (in)
            moved_to(r, b, parent, at);
        else if (b->off > at)
            b->off--;
    }
}

/**
 * Run the live range steps for n, which was just inserted into its parent.
 * @param rt (WebRT*)
 * @param n (Node*)
 * @return (void)
 */
void web_ranges_inserted(WebRT* rt, Node* n) {
    if (!n->next)
        return;
    u32 at     = 0;
    bool known = false;
    EACH_BOUND(b) if (b->n == n->parent) {
        if (!known) {
            known = true;
            at    = node_index(n);
        }
        if (b->off > at)
            b->off++;
    }
}

/**
 * Run the live range steps of "replace data": removed units at off became added units.
 * @param rt (WebRT*)
 * @param t (Text*)
 * @param off (u32)
 * @param removed (u32)
 * @param added (u32)
 * @return (void)
 */
void web_ranges_text(WebRT* rt, Text* t, u32 off, u32 removed, u32 added) {
    EACH_BOUND(b)
    if (b->n == &t->n && b->off > off)
        b->off = b->off <= off + removed ? off : b->off + added - removed;
}

/**
 * Move boundaries along when text moves between nodes: splitText() or normalize().
 * @param rt (WebRT*)
 * @param from (Text*)
 * @param from_off (u32)
 * @param to (Text*)
 * @param to_off (u32)
 * @return (void)
 */
void web_ranges_moved(WebRT* rt, Text* from, u32 from_off, Text* to, u32 to_off) {
    bool split   = from->n.next == &to->n;
    Node* parent = from->n.parent;
    EACH_BOUND(b) {
        if (b->n == &from->n) {
            if (b->off > from_off || !split)
                moved_to(r, b, &to->n, b->off - from_off + to_off);
        } else if (b->n == parent) {
            u32 at = node_index(split ? &to->n : &from->n);
            if (b->off == at) {
                if (split)
                    b->off++;
                else
                    moved_to(r, b, &to->n, to_off);
            }
        }
    }
}

#define R ((WebRange*)w->self)

/**
 * Return true if start and end of r are the same point.
 * @param r (const WebRange*)
 * @return (bool)
 */
static bool collapsed(const WebRange* r) { return r->s.n == r->e.n && r->s.off == r->e.off; }

/**
 * Return true if start and end lie in different trees; only a range whose nodes moved has that.
 * @param r (const WebRange*)
 * @return (bool)
 */
static bool split(const WebRange* r) { return node_root(r->s.n) != node_root(r->e.n); }

WEB_GET(NodeRange, startContainer) { return R->js[0]; }

WEB_GET(NodeRange, endContainer) { return R->js[1]; }

WEB_GET(AbstractRange, startOffset) { return js_number(R->s.off); }

WEB_GET(AbstractRange, endOffset) { return js_number(R->e.off); }

WEB_GET(AbstractRange, collapsed) { return js_bool(collapsed(R)); }

WEB_CTOR(StaticRange) {
    const WVal* d = w->a[0].dict;
    Node *s = d[WD_StaticRangeInit_startContainer].p, *e = d[WD_StaticRangeInit_endContainer].p;
    if (s->type == NODE_DOCTYPE || e->type == NODE_DOCTYPE || s->type == NODE_ATTR ||
        e->type == NODE_ATTR)
        return web_fail(
            w, "InvalidNodeTypeError",
            "Neither startContainer nor endContainer can be a DocumentType or Attr node.");
    WebRange* r = web_obj_new_ctor(w, sizeof *r);
    if (!r)
        return JS_EXCEPTION;
    web_range_set(r, (Bound){s, d[WD_StaticRangeInit_startOffset].u},
                  (Bound){e, d[WD_StaticRangeInit_endOffset].u});
    return r->o.self;
}

WEB_CTOR(Range) {
    WebRange* r = web_obj_new_ctor(w, sizeof *r);
    if (!r)
        return JS_EXCEPTION;
    r->live = true;
    vec_push(&w->w->rt->ranges, r);
    web_range_set(r, (Bound){&w->w->doc->n, 0}, (Bound){&w->w->doc->n, 0});
    return r->o.self;
}

WEB_OP(Document, createRange) {
    return web_range_new(w->w, (Bound){NODE, 0}, (Bound){NODE, 0})->o.self;
}

/**
 * Return the common ancestor container of start and end.
 * @param r (const WebRange*)
 * @return (Node*)
 */
static Node* ancestor(const WebRange* r) {
    Node* c = r->s.n;
    while (c->parent && !node_contains(c, r->e.n))
        c = c->parent;
    return c;
}

WEB_GET(Range, commonAncestorContainer) { return web_wrap_node(w->w, ancestor(R)); }

/**
 * Implement setStart() and setEnd(): the other end follows if it would be on the wrong side.
 * @param w (WCall*)
 * @param n (Node*)
 * @param off (u32)
 * @param end (bool)
 * @return (JSValue)
 */
static JSValue set_bound(WCall* w, Node* n, u32 off, bool end) {
    if (n->type == NODE_DOCTYPE)
        return web_fail(w, "InvalidNodeTypeError", "The node provided is of type '" STR_FMT "'.",
                        STR_ARG(((Doctype*)n)->name));
    if (off > len_of(n))
        return web_fail(w, "IndexSizeError",
                        n->type == NODE_ELEMENT || n->type == NODE_FRAGMENT ||
                                n->type == NODE_DOCUMENT
                            ? "There is no child at offset %u."
                            : "The offset %u is larger than the node's length (%u).",
                        off, len_of(n));
    Bound b = {n, off}, s = R->s, e = R->e;
    bool other = node_root(n) != node_root(s.n);
    if (end) {
        e = b;
        if (other || web_bound_cmp(b, s) < 0)
            s = b;
    } else {
        s = b;
        if (other || web_bound_cmp(b, e) > 0)
            e = b;
    }
    web_range_set(R, s, e);
    return JS_UNDEFINED;
}

/**
 * Set a boundary before (after = 0) or after (after = 1) the node in argument 0.
 * @param w (WCall*)
 * @param end (bool)
 * @param after (u32)
 * @return (JSValue)
 */
static JSValue set_near(WCall* w, bool end, u32 after) {
    Node* n = w->a[0].p;
    if (!n->parent)
        return web_fail(w, "InvalidNodeTypeError", "the given Node has no parent.");
    return set_bound(w, n->parent, node_index(n) + after, end);
}

WEB_OP(Range, setStart) { return set_bound(w, w->a[0].p, w->a[1].u, false); }

WEB_OP(Range, setEnd) { return set_bound(w, w->a[0].p, w->a[1].u, true); }

WEB_OP(Range, setStartBefore) { return set_near(w, false, 0); }

WEB_OP(Range, setStartAfter) { return set_near(w, false, 1); }

WEB_OP(Range, setEndBefore) { return set_near(w, true, 0); }

WEB_OP(Range, setEndAfter) { return set_near(w, true, 1); }

WEB_OP(Range, collapse) {
    if (w->a[0].b)
        web_range_set(R, R->s, R->s);
    else
        web_range_set(R, R->e, R->e);
    return JS_UNDEFINED;
}

WEB_OP(Range, selectNode) {
    Node* n = w->a[0].p;
    if (!n->parent)
        return web_fail(w, "InvalidNodeTypeError", "the given Node has no parent.");
    u32 i = node_index(n);
    web_range_set(R, (Bound){n->parent, i}, (Bound){n->parent, i + 1});
    return JS_UNDEFINED;
}

WEB_OP(Range, selectNodeContents) {
    Node* n = w->a[0].p;
    if (n->type == NODE_DOCTYPE)
        return web_fail(w, "InvalidNodeTypeError", "The node provided is of type '" STR_FMT "'.",
                        STR_ARG(((Doctype*)n)->name));
    web_range_set(R, (Bound){n, 0}, (Bound){n, len_of(n)});
    return JS_UNDEFINED;
}

WEB_OP(Range, compareBoundaryPoints) {
    WebRange* o = w->a[1].p;
    i32 how     = w->a[0].i;
    if (how > 3)
        return web_fail(w, "NotSupportedError",
                        "The comparison method provided must be one of 'START_TO_START', "
                        "'START_TO_END', 'END_TO_END', or 'END_TO_START'.");
    if (node_root(R->s.n) != node_root(o->s.n))
        return web_fail(w, "WrongDocumentError",
                        "The source range is in a different document than this range.");
    Bound a = how == 0 || how == 3 ? R->s : R->e, b = how == 0 || how == 1 ? o->s : o->e;
    return js_int(web_bound_cmp(a, b));
}

WEB_OP(Range, cloneRange) { return web_range_new(w->w, R->s, R->e)->o.self; }

WEB_OP(Range, detach) { return JS_UNDEFINED; }

/**
 * Throw for a doctype or an offset beyond the length of n; undefined if the point is valid.
 * @param w (WCall*)
 * @param n (Node*)
 * @param off (u32)
 * @return (JSValue)
 */
static JSValue check_point(WCall* w, Node* n, u32 off) {
    if (n->type == NODE_DOCTYPE)
        return web_fail(w, "InvalidNodeTypeError", "The node provided is of type '" STR_FMT "'.",
                        STR_ARG(((Doctype*)n)->name));
    if (off > len_of(n))
        return web_fail(w, "IndexSizeError", "The offset %u is larger than the node's length (%u).",
                        off, len_of(n));
    return JS_UNDEFINED;
}

WEB_OP(Range, isPointInRange) {
    Node* n = w->a[0].p;
    if (node_root(n) != node_root(R->s.n))
        return JS_FALSE;
    if (js_is_exception(check_point(w, n, w->a[1].u)))
        return JS_EXCEPTION;
    Bound b = {n, w->a[1].u};
    return js_bool(web_bound_cmp(b, R->s) >= 0 && web_bound_cmp(b, R->e) <= 0);
}

WEB_OP(Range, comparePoint) {
    Node* n = w->a[0].p;
    if (node_root(n) != node_root(R->s.n))
        return web_fail(w, "WrongDocumentError",
                        "The node provided and the Range are not in the same tree.");
    if (js_is_exception(check_point(w, n, w->a[1].u)))
        return JS_EXCEPTION;
    Bound b = {n, w->a[1].u};
    return js_int(web_bound_cmp(b, R->s) < 0 ? -1 : web_bound_cmp(b, R->e) > 0 ? 1 : 0);
}

WEB_OP(Range, intersectsNode) {
    Node* n = w->a[0].p;
    if (node_root(n) != node_root(R->s.n))
        return JS_FALSE;
    if (!n->parent)
        return JS_TRUE;
    u32 i = node_index(n);
    return js_bool(web_bound_cmp((Bound){n->parent, i}, R->e) < 0 &&
                   web_bound_cmp((Bound){n->parent, i + 1}, R->s) > 0);
}

/**
 * Append the text inside the range to out, as Range.toString() returns it.
 * @param r (const WebRange*)
 * @param out (Buf*)
 * @return (void)
 */
void web_range_text(const WebRange* r, Buf* out) {
    if (split(r))
        return;
    if (r->s.n == r->e.n && is_text(r->s.n)) {
        web_text_slice((Text*)r->s.n, r->s.off, r->e.off - r->s.off, out);
        return;
    }
    if (is_text(r->s.n))
        web_text_slice((Text*)r->s.n, r->s.off, SIZE_MAX, out);
    Node *root = node_root(r->s.n), *n = r->s.n, *stop;
    n = r->s.n->first ? NULL : node_next_skip(r->s.n, root);
    if (r->s.n->first) {
        n = r->s.n->first;
        for (u32 i = 0; i < r->s.off && n; i++)
            n = n->next;
        if (!n)
            n = node_next_skip(r->s.n, root);
    }
    stop = r->e.n;
    if (r->e.n->first) {
        stop = r->e.n->first;
        for (u32 i = 0; i < r->e.off && stop; i++)
            stop = stop->next;
        if (!stop)
            stop = node_next_skip(r->e.n, root);
    }
    for (; n && n != stop; n = node_next(n, root))
        if (is_text(n))
            buf_puts(out, buf_str(&((Text*)n)->data));
    if (is_text(r->e.n))
        web_text_slice((Text*)r->e.n, 0, r->e.off, out);
}

WEB_OP(Range, toString) {
    Buf b = {0};
    web_range_text(R, &b);
    JSValue v = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return v;
}

/**
 * Return true if n is a CharacterData node.
 * @param n (const Node*)
 * @return (bool)
 */
static bool is_chars(const Node* n) {
    return n->type == NODE_TEXT || n->type == NODE_CDATA || n->type == NODE_COMMENT ||
           n->type == NODE_PI;
}

/**
 * Return true if n lies wholly between the points s and e.
 * @param n (const Node*)
 * @param s (Bound)
 * @param e (Bound)
 * @return (bool)
 */
static bool contained(const Node* n, Bound s, Bound e) {
    if (!n->parent)
        return false;
    return web_bound_cmp((Bound){(Node*)(uintptr_t)n, 0}, s) > 0 &&
           web_bound_cmp((Bound){(Node*)(uintptr_t)n, len_of(n)}, e) < 0;
}

/**
 * Implement deleteContents() and collapse r to the place where the contents were.
 * @param w (WCall*)
 * @param r (WebRange*)
 * @return (JSValue)
 */
JSValue web_range_delete(WCall* w, WebRange* r) {
    if (collapsed(r) || split(r))
        return JS_UNDEFINED;
    Bound s = r->s, e = r->e;
    if (s.n == e.n && is_chars(s.n)) {
        text_replace((Text*)s.n, s.off, e.off - s.off, S(""));
        return JS_UNDEFINED;
    }
    Node* node;
    u32 off;
    VEC(Node*) gone = {0};
    Node *root = node_root(s.n), *top = ancestor(r);
    for (Node* n = top; n;) {
        if (contained(n, s, e)) {
            vec_push(&gone, n);
            n = node_next_skip(n, top);
        } else {
            if (n != s.n && web_bound_cmp((Bound){n, 0}, e) >= 0)
                break;
            n = node_next(n, top);
        }
    }
    UNUSED(root);
    if (node_contains(s.n, e.n)) {
        node = s.n;
        off  = s.off;
    } else {
        Node* ref = s.n;
        while (ref->parent && !node_contains(ref->parent, e.n))
            ref = ref->parent;
        node = ref->parent;
        off  = node_index(ref) + 1;
    }
    if (is_chars(s.n))
        text_replace((Text*)s.n, s.off, SIZE_MAX, S(""));
    for (size_t i = 0; i < gone.n; i++)
        if (gone.p[i]->parent)
            node_remove(gone.p[i]);
    vec_free(&gone);
    if (is_chars(e.n))
        text_replace((Text*)e.n, 0, e.off, S(""));
    web_range_set(r, (Bound){node, off}, (Bound){node, off});
    web_flush_scripts(w->w);
    return JS_UNDEFINED;
}

WEB_OP(Range, deleteContents) { return web_range_delete(w, R); }

/**
 * DOM "extract" and "clone the contents". Recursion follows the partially contained chains, whose
 * depth the page controls: bounded.
 * @param w (Web*)
 * @param n (Node*)
 * @param off (u32)
 * @param count (u32)
 * @return (Node*)
 */
static Node* clone_chars(Web* w, Node* n, u32 off, u32 count) {
    Node* c = web_clone_node(w, n, n->doc, false, JS_NULL);
    Buf b   = {0};
    web_text_slice((Text*)n, off, count, &b);
    text_set((Text*)c, buf_str(&b));
    buf_free(&b);
    return c;
}

/**
 * Return the point at which the content of the range from s to e was, once it is gone.
 * @param s (Bound)
 * @param e (Bound)
 * @return (Bound)
 */
static Bound after_contents(Bound s, Bound e) {
    if (node_contains(s.n, e.n))
        return s;
    Node* ref = s.n;
    while (ref->parent && !node_contains(ref->parent, e.n))
        ref = ref->parent;
    return (Bound){ref->parent, node_index(ref) + 1};
}

/**
 * Return the child of top that contains n.
 * @param n (Node*)
 * @param top (const Node*)
 * @return (Node*)
 */
static Node* child_towards(Node* n, const Node* top) {
    while (n->parent != top)
        n = n->parent;
    return n;
}

/**
 * Append a copy of count units of the character data n to out; with extract n loses them.
 * @param w (Web*)
 * @param n (Node*)
 * @param off (u32)
 * @param count (u32)
 * @param extract (bool)
 * @param out (Node*)
 * @return (void)
 */
static void take_chars(Web* w, Node* n, u32 off, u32 count, bool extract, Node* out) {
    web_insert_node(w, out, clone_chars(w, n, off, count), NULL);
    if (extract)
        text_replace((Text*)n, off, count, S(""));
}

static bool contents(WCall* w, Bound s, Bound e, bool extract, Node* out, int depth);

/**
 * Take the part from s to e of a partially contained child into out, below a clone of the child
 * unless it is character data. False = threw.
 * @param w (WCall*)
 * @param child (Node*)
 * @param s (Bound)
 * @param e (Bound)
 * @param extract (bool)
 * @param out (Node*)
 * @param depth (int)
 * @return (bool)
 */
static bool partial(WCall* w, Node* child, Bound s, Bound e, bool extract, Node* out, int depth) {
    if (is_chars(child)) {
        take_chars(w->w, child, s.off, e.off - s.off, extract, out);
        return true;
    }
    Node* c = web_clone_node(w->w, child, child->doc, false, JS_NULL);
    web_insert_node(w->w, out, c, NULL);
    return contents(w, s, e, extract, c, depth + 1);
}

/**
 * Clone or, with extract, move what lies from s to e into out; false = threw.
 * @param w (WCall*)
 * @param s (Bound)
 * @param e (Bound)
 * @param extract (bool)
 * @param out (Node*)
 * @param depth (int)
 * @return (bool)
 */
static bool contents(WCall* w, Bound s, Bound e, bool extract, Node* out, int depth) {
    Web* web = w->w;
    if (s.n == e.n && s.off == e.off)
        return true;
    if (depth > 2000) {
        web_range_error(w, "Maximum call stack size exceeded");
        return false;
    }
    if (s.n == e.n && is_chars(s.n)) {
        take_chars(web, s.n, s.off, e.off - s.off, extract, out);
        return true;
    }
    Node* top = s.n;
    while (!node_contains(top, e.n))
        top = top->parent;

    Node* first   = node_contains(s.n, e.n) ? NULL : child_towards(s.n, top);
    Node* last    = node_contains(e.n, s.n) ? NULL : child_towards(e.n, top);
    VEC(Node*) in = {0};
    for (Node* c = first ? first->next : top->first; c; c = c->next)
        if (contained(c, s, e)) {
            if (c->type == NODE_DOCTYPE) {
                vec_free(&in);
                web_fail(w, "HierarchyRequestError", "A doctype was found within the range.");
                return false;
            }
            vec_push(&in, c);
        } else if (in.n || c == last)
            break;
    bool ok = !first || partial(w, first, s, (Bound){first, len_of(first)}, extract, out, depth);
    for (size_t i = 0; i < in.n && ok; i++) {
        Node* c = in.p[i];
        web_insert_node(web, out, extract ? c : web_clone_node(web, c, c->doc, true, JS_NULL),
                        NULL);
    }
    vec_free(&in);
    return ok && (!last || partial(w, last, (Bound){last, 0}, e, extract, out, depth));
}

/**
 * Implement cloneContents() and extractContents(): return the new fragment.
 * @param w (WCall*)
 * @param extract (bool)
 * @return (JSValue)
 */
static JSValue take_contents(WCall* w, bool extract) {
    Node* f    = fragment_new(R->s.n->doc);
    JSValue fj = web_wrap_node(w->w, f);
    if (split(R))
        return fj;
    Bound after = after_contents(R->s, R->e);
    if (!contents(w, R->s, R->e, extract, f, 0))
        return JS_EXCEPTION;
    if (extract)
        web_range_set(R, after, after);
    return fj;
}

WEB_OP(Range, extractContents) { return take_contents(w, true); }

WEB_OP(Range, cloneContents) { return take_contents(w, false); }

/**
 * Insert node at the start of r (DOM "insert"), so that a collapsed range then holds it.
 * @param w (WCall*)
 * @param r (WebRange*)
 * @param node (Node*)
 * @return (JSValue)
 */
static JSValue insert_node(WCall* w, WebRange* r, Node* node) {
    Bound s = r->s;
    if (s.n->type == NODE_PI || s.n->type == NODE_COMMENT || s.n->type == NODE_ATTR ||
        (is_text(s.n) && !s.n->parent) || s.n == node)
        return web_fail(w, "HierarchyRequestError", "This node type does not support this method.");
    Node* ref = is_text(s.n) ? s.n : s.n->first;
    if (!is_text(s.n))
        for (u32 i = 0; i < s.off && ref; i++)
            ref = ref->next;
    Node* parent    = ref ? ref->parent : s.n;
    const char* err = node->type == NODE_ATTR ? "HierarchyRequestError"
                                              : node_can_insert(parent, node, ref, NULL);
    if (err)
        return web_fail(w, err, "The new child element contains the parent.");
    if (is_text(s.n))
        ref = text_split((Text*)s.n, s.off);
    if (node == ref)
        ref = ref->next;
    if (node->parent)
        node_remove(node);
    u32 off = ref ? node_index(ref) : len_of(parent);
    off += node->type == NODE_FRAGMENT ? len_of(node) : 1;
    bool was = collapsed(r);
    if (!web_insert(w, parent, node, ref))
        return JS_EXCEPTION;
    if (was)
        web_range_set(r, r->s, (Bound){parent, off});
    return JS_UNDEFINED;
}

WEB_OP(Range, insertNode) { return insert_node(w, R, w->a[0].p); }

WEB_OP(Range, surroundContents) {
    WebRange* r = R;
    Node *np = w->a[0].p, *top = ancestor(r);
    for (Node* n = r->s.n; n && n != top; n = n->parent)
        if (!is_text(n))
            return web_fail(w, "InvalidStateError",
                            "The Range has partially selected a non-Text node.");
    for (Node* n = r->e.n; n && n != top; n = n->parent)
        if (!is_text(n))
            return web_fail(w, "InvalidStateError",
                            "The Range has partially selected a non-Text node.");
    if (np->type == NODE_DOCUMENT || np->type == NODE_DOCTYPE || np->type == NODE_FRAGMENT)
        return web_fail(w, "InvalidNodeTypeError",
                        "The node provided is of a type that cannot surround contents.");
    JSValue f = take_contents(w, true);
    if (js_is_exception(f))
        return f;
    if (np->first)
        web_replace_all(w->w, np, NULL);
    if (js_is_exception(insert_node(w, r, np)) || !web_insert(w, np, web_unwrap_node(f), NULL))
        return JS_EXCEPTION;
    if (!np->parent)
        return JS_UNDEFINED;
    u32 i = node_index(np);
    web_range_set(r, (Bound){np->parent, i}, (Bound){np->parent, i + 1});
    return JS_UNDEFINED;
}
