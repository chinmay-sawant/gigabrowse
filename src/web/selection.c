#include "range.h"

typedef struct Selection {
    WebObj o;
    JSValue range;
    bool backward, directionless;
    DomPoint a, f;
} Selection;

/**
 * Mark the range of a Selection.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void sel_trace(JSTracer* t, void* p) { js_trace(t, ((Selection*)p)->range); }

WEB_CLASS(Selection, .trace = sel_trace);
static const char sel_key;

/**
 * Return the live range of the selection, or NULL if it is empty.
 * @param s (Selection*)
 * @return (WebRange*)
 */
static WebRange* range_of(Selection* s) { return s->range ? web_unwrap(s->range, WI_Range) : NULL; }

/**
 * Return true if two points are the same node and offset.
 * @param a (DomPoint)
 * @param b (DomPoint)
 * @return (bool)
 */
static bool same(DomPoint a, DomPoint b) { return a.node == b.node && a.off == b.off; }

/**
 * Task: fire selectionchange at the document.
 * @param w (Web*)
 * @param data (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void changed_task(Web* w, JSValue data, void* ud) {
    w->sel_queued = false;
    if (w->doc)
        web_dispatch_simple(w, &w->doc->n, S("selectionchange"), (EventInit){0});
}

/**
 * Queue one selectionchange event, if anything listens to it.
 * @param w (Web*)
 * @return (void)
 */
static void changed(Web* w) {
    if (w->sel_queued || !web_has_listener(w, S("selectionchange")))
        return;
    w->sel_queued = true;
    web_post_task(w, changed_task, JS_UNDEFINED, NULL, 0);
}

/**
 * Get the anchor and the focus of the selection, both with a NULL node when it is empty.
 * @param s (Selection*)
 * @param anchor (Bound*)
 * @param focus (Bound*)
 * @return (void)
 */
static void ends(Selection* s, Bound* anchor, Bound* focus) {
    WebRange* r = range_of(s);
    *anchor = *focus = (Bound){0};
    if (r) {
        *anchor = s->backward ? r->e : r->s;
        *focus  = s->backward ? r->s : r->e;
    }
}

/**
 * Tell the page about the selection if it moved; one outside the document shows as none.
 * @param w (Web*)
 * @param s (Selection*)
 * @return (void)
 */
static void push(Web* w, Selection* s) {
    Bound a, f;
    ends(s, &a, &f);
    bool in     = a.n && a.n->in_document && a.n->doc == w->doc;
    DomPoint pa = in ? (DomPoint){a.n, a.off} : (DomPoint){0},
             pf = in ? (DomPoint){f.n, f.off} : (DomPoint){0};
    if (same(pa, s->a) && same(pf, s->f))
        return;
    s->a = pa;
    s->f = pf;
    if (w->page)
        page_set_selection(w->page, pa, pf);
}

/**
 * Point the selection at a new range between anchor a and focus f, which may be before a.
 * @param w (Web*)
 * @param s (Selection*)
 * @param a (Bound)
 * @param f (Bound)
 * @return (void)
 */
static void put(Web* w, Selection* s, Bound a, Bound f) {
    s->backward = web_bound_cmp(f, a) < 0;
    s->range    = web_range_new(w, s->backward ? f : a, s->backward ? a : f)->o.self;
}

/**
 * Takes over what the input code did, or tells the page what happened to our range.
 * @param w (Web*)
 * @param s (Selection*)
 * @return (void)
 */
static void sync(Web* w, Selection* s) {
    DomPoint a = {0}, f = {0};
    if (w->page)
        page_selection(w->page, &a, &f);
    if (same(a, s->a) && same(f, s->f)) {
        push(w, s);
        return;
    }
    s->a = a;
    s->f = f;
    Bound ra, rf;
    ends(s, &ra, &rf);
    if (ra.n == a.node && rf.n == f.node && ra.off == a.off && rf.off == f.off)
        return;
    if (!a.node || !f.node)
        s->range = 0;
    else
        put(w, s, (Bound){a.node, MIN(a.off, web_node_length(a.node))},
            (Bound){f.node, MIN(f.off, web_node_length(f.node))});
    changed(w);
}

/**
 * Return the Selection object of w, created at the first use.
 * @param w (Web*)
 * @return (Selection*)
 */
static Selection* selection(Web* w) {
    JSValue v = *web_same(w, w, WI_Window, &sel_key);
    if (v)
        return web_unwrap(v, WI_Selection);
    Selection* s                         = web_obj_new(w, WI_Selection, sizeof *s);
    *web_same(w, w, WI_Window, &sel_key) = s->o.self;
    return s;
}

/**
 * Take over a selection made by the user, if script has the object or listens for changes.
 * @param w (Web*)
 * @return (void)
 */
void web_selection_sync(Web* w) {
    if (!w->doc)
        return;
    JSValue v = *web_same(w, w, WI_Window, &sel_key);
    if (v || web_has_listener(w, S("selectionchange")))
        sync(w, selection(w));
}

WEB_OP(Window, getSelection) { return w->w->doc ? selection(w->w)->o.self : JS_NULL; }

WEB_OP(Document, getSelection) {
    Web* dw = web_of_node(NODE);
    return dw && dw->doc == DOC ? selection(dw)->o.self : JS_NULL;
}

#define SEL ((Selection*)w->self)

/**
 * Return this Selection after taking over what the user selected.
 * @param w (WCall*)
 * @return (Selection*)
 */
static Selection* cur(WCall* w) {
    sync(w->w, SEL);
    return SEL;
}

/**
 * Publish a change made by script: to the page and as a selectionchange event.
 * @param w (WCall*)
 * @return (void)
 */
static void done(WCall* w) {
    push(w->w, SEL);
    changed(w->w);
}

/**
 * Return true if n is in the document of this window.
 * @param w (WCall*)
 * @param n (Node*)
 * @return (bool)
 */
static bool visible(WCall* w, Node* n) { return n->in_document && n->doc == w->w->doc; }

/**
 * Implement anchorNode and focusNode: null outside the document.
 * @param w (WCall*)
 * @param focus (bool)
 * @return (JSValue)
 */
static JSValue point_node(WCall* w, bool focus) {
    Bound a, f;
    ends(cur(w), &a, &f);
    Node* n = focus ? f.n : a.n;
    return n && visible(w, n) ? web_wrap_node(w->w, n) : JS_NULL;
}

/**
 * Implement anchorOffset and focusOffset: 0 outside the document.
 * @param w (WCall*)
 * @param focus (bool)
 * @return (JSValue)
 */
static JSValue point_off(WCall* w, bool focus) {
    Bound a, f;
    ends(cur(w), &a, &f);
    Bound b = focus ? f : a;
    return js_number(b.n && visible(w, b.n) ? b.off : 0);
}

WEB_GET(Selection, anchorNode) { return point_node(w, false); }

WEB_GET(Selection, focusNode) { return point_node(w, true); }

WEB_GET(Selection, anchorOffset) { return point_off(w, false); }

WEB_GET(Selection, focusOffset) { return point_off(w, true); }

/**
 * Return true if the selection has a range in the document.
 * @param w (WCall*)
 * @return (bool)
 */
static bool any(WCall* w) {
    WebRange* r = range_of(cur(w));
    return r && r->s.n && visible(w, r->s.n);
}

/**
 * Return true if the range is collapsed.
 * @param r (const WebRange*)
 * @return (bool)
 */
static bool empty(const WebRange* r) { return r->s.n == r->e.n && r->s.off == r->e.off; }

WEB_GET(Selection, isCollapsed) { return js_bool(!any(w) || empty(range_of(SEL))); }

WEB_GET(Selection, rangeCount) { return js_int(any(w)); }

WEB_GET(Selection, type) {
    return web_str(w->w, !any(w) ? S("None") : empty(range_of(SEL)) ? S("Caret") : S("Range"));
}

WEB_GET(Selection, direction) {
    return web_str(w->w, !any(w) || empty(range_of(SEL)) || SEL->directionless ? S("none")
                         : SEL->backward                                       ? S("backward")
                                                                               : S("forward"));
}

WEB_OP(Selection, getRangeAt) {
    if (!any(w) || w->a[0].u)
        return web_fail(w, "IndexSizeError", "%u is not a valid index.", w->a[0].u);
    return SEL->range;
}

WEB_OP(Selection, addRange) {
    WebRange* r = w->a[0].p;
    if (!visible(w, r->s.n) || any(w))
        return JS_UNDEFINED;
    SEL->range    = r->o.self;
    SEL->backward = false;
    done(w);
    return JS_UNDEFINED;
}

WEB_OP(Selection, removeRange) {
    cur(w);
    if (SEL->range != w->a[0].v)
        return web_fail(w, "NotFoundError", "The given range isn't in document.");
    SEL->range = 0;
    done(w);
    return JS_UNDEFINED;
}

WEB_OP(Selection, removeAllRanges) {
    if (range_of(cur(w))) {
        SEL->range = 0;
        done(w);
    }
    return JS_UNDEFINED;
}

WEB_OP(Selection, empty) { return wi_Selection_removeAllRanges(w); }

/**
 * Check a boundary point given by script; throws and returns false if it cannot be one.
 * @param w (WCall*)
 * @param n (Node*)
 * @param off (u32)
 * @return (bool)
 */
static bool good(WCall* w, Node* n, u32 off) {
    if (n->type == NODE_DOCTYPE) {
        web_fail(w, "InvalidNodeTypeError", "the node provided is a DocumentType.");
        return false;
    }
    if (off > web_node_length(n)) {
        web_fail(w, "IndexSizeError", "The offset %u is larger than the node's length (%u).", off,
                 web_node_length(n));
        return false;
    }
    return true;
}

WEB_OP(Selection, collapse) {
    Node* n = w->a[0].p;
    if (!n)
        return wi_Selection_removeAllRanges(w);
    if (!good(w, n, w->a[1].u))
        return JS_EXCEPTION;
    if (!visible(w, n))
        return JS_UNDEFINED;
    cur(w);
    put(w->w, SEL, (Bound){n, w->a[1].u}, (Bound){n, w->a[1].u});
    done(w);
    return JS_UNDEFINED;
}

WEB_OP(Selection, setPosition) { return wi_Selection_collapse(w); }

/**
 * Implement collapseToStart() and collapseToEnd(); throws InvalidStateError without a range.
 * @param w (WCall*)
 * @param end (bool)
 * @return (JSValue)
 */
static JSValue collapse_to(WCall* w, bool end) {
    if (!any(w))
        return web_fail(w, "InvalidStateError", "there is no selection.");
    WebRange* r = range_of(SEL);
    Bound b     = end ? r->e : r->s;
    put(w->w, SEL, b, b);
    done(w);
    return JS_UNDEFINED;
}

WEB_OP(Selection, collapseToStart) { return collapse_to(w, false); }

WEB_OP(Selection, collapseToEnd) { return collapse_to(w, true); }

WEB_OP(Selection, extend) {
    Node* n = w->a[0].p;
    if (!visible(w, n))
        return JS_UNDEFINED;
    if (!any(w))
        return web_fail(w, "InvalidStateError", "This Selection object doesn't have any Ranges.");
    if (!good(w, n, w->a[1].u))
        return JS_EXCEPTION;
    Bound a, f, to = {n, w->a[1].u};
    ends(SEL, &a, &f);
    put(w->w, SEL, node_root(a.n) == node_root(n) ? a : to, to);
    done(w);
    return JS_UNDEFINED;
}

WEB_OP(Selection, setBaseAndExtent) {
    Node *a = w->a[0].p, *f = w->a[2].p;
    if (!good(w, a, w->a[1].u) || !good(w, f, w->a[3].u))
        return JS_EXCEPTION;
    if (!visible(w, a) || !visible(w, f))
        return JS_UNDEFINED;
    cur(w);
    put(w->w, SEL, (Bound){a, w->a[1].u}, (Bound){f, w->a[3].u});
    done(w);
    return JS_UNDEFINED;
}

WEB_OP(Selection, selectAllChildren) {
    Node* n = w->a[0].p;
    if (!good(w, n, 0))
        return JS_EXCEPTION;
    if (!visible(w, n))
        return JS_UNDEFINED;
    cur(w);
    u32 k = 0;
    for (Node* c = n->first; c; c = c->next)
        k++;
    put(w->w, SEL, (Bound){n, 0}, (Bound){n, k});
    done(w);
    return JS_UNDEFINED;
}

WEB_OP(Selection, deleteFromDocument) {
    return any(w) ? web_range_delete(w, range_of(SEL)) : JS_UNDEFINED;
}

WEB_OP(Selection, containsNode) {
    Node* n = w->a[0].p;
    if (!any(w) || node_root(n) != node_root(range_of(SEL)->s.n))
        return JS_FALSE;
    WebRange* r = range_of(SEL);
    if (!n->parent)
        return js_bool(w->a[1].b);
    u32 i = node_index(n), k = web_node_length(n);
    if (w->a[1].b)
        return js_bool(web_bound_cmp((Bound){n->parent, i}, r->e) < 0 &&
                       web_bound_cmp((Bound){n->parent, i + 1}, r->s) > 0);
    return js_bool(web_bound_cmp((Bound){n, 0}, r->s) >= 0 &&
                   web_bound_cmp((Bound){n, k}, r->e) <= 0);
}

WEB_OP(Selection, getComposedRanges) {
    if (!range_of(cur(w)))
        return js_array(w->cx, NULL, 0);
    WebRange *r = range_of(SEL), *s = web_obj_new(w->w, WI_StaticRange, sizeof *s);
    WSeq known = w->a[0].dict[WD_GetComposedRangesOptions_shadowRoots].seq;
    Bound b[2] = {r->s, r->e};
    for (int i = 0; i < 2; i++)
        for (;;) {
            Node* root = node_root(b[i].n);
            if (!root->is_shadow_root)
                break;
            bool ok = false;
            for (u32 k = 0; k < known.n; k++)
                for (Node* x = known.v[k].p; x && !ok;
                     x       = x->is_shadow_root ? node_root(&node_host(x)->n) : NULL)
                    ok = x == root;
            if (ok)
                break;
            Node* h = &node_host(root)->n;
            b[i]    = (Bound){h->parent ? h->parent : h, h->parent ? node_index(h) + (u32)i : 0};
        }
    web_range_set(s, b[0], b[1]);
    JSValue v = s->o.self;
    return js_array(w->cx, &v, 1);
}

WEB_OP(Selection, toString) {
    Buf b = {0};
    if (any(w)) {
        WebRange* r   = range_of(SEL);
        Element* f    = w->w->page ? page_focused(w->w->page) : NULL;
        ControlType t = f && f->n.doc == w->w->doc && empty(r) ? control_type(f) : CTL_NONE;
        if (t != CTL_PASSWORD && control_is_text(t)) {
            u32 from = 0, to = 0;
            control_range(f, &from, &to, NULL);
            Arena ar = {0};
            Str v    = control_value(f);
            size_t n = utf8_to_utf16_len(v);
            u16* u   = arena_alloc(&ar, (n + 1) * sizeof *u);
            utf8_to_utf16(v, u);
            if (from < to && to <= n)
                utf16_to_utf8(u + from, to - from, &b);
            arena_free(&ar);
        } else if (w->w->page)
            page_selection_text(w->w->page, (DomPoint){r->s.n, r->s.off},
                                (DomPoint){r->e.n, r->e.off}, &b);
        else
            web_range_text(r, &b);
    }
    JSValue v = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return v;
}

WEB_OP(Selection, modify) {
    if (!any(w) || !w->w->page)
        return JS_UNDEFINED;
    bool extend = str_ieq(w->a[0].s, S("extend"));
    if (!extend && !str_ieq(w->a[0].s, S("move")))
        return JS_UNDEFINED;
    if (page_modify_selection(w->w->page, extend, w->a[1].s, w->a[2].s))
        sync(w->w, SEL);
    return JS_UNDEFINED;
}
