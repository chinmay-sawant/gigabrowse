#include "internal.h"

typedef struct WebIter {
    WebObj o;
    JSValue root, filter, ref_js, cur;
    Node *ref, *root_n, *run;
    u32 show;
    bool before, run_before, active, iter;
} WebIter;

/**
 * Mark the objects that a NodeIterator or TreeWalker holds.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void iter_trace(JSTracer* t, void* p) {
    WebIter* i = p;
    js_trace(t, i->root);
    js_trace(t, i->filter);
    js_trace(t, i->ref_js);
    js_trace(t, i->cur);
}

/**
 * Remove a dead NodeIterator from the list of its runtime.
 * @param jrt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void iter_finalize(JSRuntime* jrt, void* p) {
    WebRT* rt = web_rt(jrt);
    if (((WebIter*)p)->iter)
        VEC_UNLINK(&rt->iters, p);
}

WEB_CLASS(NodeIterator, .trace = iter_trace, .finalize = iter_finalize);
WEB_CLASS(TreeWalker, .trace = iter_trace, .finalize = iter_finalize);
WEB_EXPOSE(NodeFilter)

enum { ACCEPT = 1, REJECT = 2, SKIP = 3 };

/**
 * Create an iterator or walker from the arguments root, whatToShow and filter.
 * @param w (WCall*)
 * @param id (WebIfaceId)
 * @return (WebIter*)
 */
static WebIter* make(WCall* w, WebIfaceId id) {
    WebIter* i = web_obj_new(w->w, id, sizeof *i);
    i->root    = w->a[0].v;
    i->root_n  = w->a[0].p;
    i->show    = w->a[1].u;
    i->filter  = js_is_object(w->a[2].v) ? w->a[2].v : JS_NULL;
    return i;
}

WEB_OP(Document, createNodeIterator) {
    WebIter* i = make(w, WI_NodeIterator);
    i->ref     = i->root_n;
    i->ref_js  = i->root;
    i->before = i->iter = true;
    vec_push(&w->w->rt->iters, i);
    return i->o.self;
}

WEB_OP(Document, createTreeWalker) {
    WebIter* i = make(w, WI_TreeWalker);
    i->cur     = i->root;
    return i->o.self;
}

/**
 * -1: the filter threw.
 * @param w (WCall*)
 * @param it (WebIter*)
 * @param n (Node*)
 * @return (int)
 */
static int filter(WCall* w, WebIter* it, Node* n) {
    if (it->active) {
        web_fail(w, "InvalidStateError", "The filter is already running.");
        return -1;
    }
    if (!(it->show >> (n->type - 1) & 1))
        return SKIP;
    if (it->filter == JS_NULL)
        return ACCEPT;
    JSContext* cx = w->cx;
    JSValue fn = it->filter, that = JS_UNDEFINED, node = web_wrap_node(w->w, n);
    it->active = true;
    if (!js_is_function(fn)) {
        that = fn;
        fn   = js_get(cx, fn, S("acceptNode"));
        if (!js_is_exception(fn) && !js_is_function(fn))
            fn = js_throw_error(cx, JS_TYPE_ERROR, "The provided callback is not callable.");
    }
    JSValue r  = js_is_exception(fn) ? fn : js_call(cx, fn, that, 1, &node);
    it->active = false;
    f64 d;
    if (js_is_exception(r) || !js_to_number(cx, r, &d))
        return -1;
    return isfinite(d) ? (int)(u16)(i64)fmod(trunc(d), 65536) : 0;
}

#define IT ((WebIter*)w->self)

WEB_GET(NodeIterator, root) { return IT->root; }

WEB_GET(NodeIterator, referenceNode) { return IT->ref_js; }

WEB_GET(NodeIterator, pointerBeforeReferenceNode) { return js_bool(IT->before); }

WEB_GET(NodeIterator, whatToShow) { return js_number(IT->show); }

WEB_GET(NodeIterator, filter) { return IT->filter; }

WEB_OP(NodeIterator, detach) { return JS_UNDEFINED; }

/**
 * Move a NodeIterator to the next or previous accepted node; null at the end.
 * @param w (WCall*)
 * @param next (bool)
 * @return (JSValue)
 */
static JSValue step(WCall* w, bool next) {
    WebIter* it = IT;
    Node* n     = it->ref;
    if (it->active)
        return web_fail(w, "InvalidStateError", "The filter is already running.");
    if (!n)
        return JS_NULL;
    bool before = it->before;
    for (;;) {
        if (next) {
            if (before)
                before = false;
            else {
                n = node_next(n, it->root_n);
                if (!n)
                    return JS_NULL;
            }
        } else {
            if (!before)
                before = true;
            else {
                n = node_prev(n, it->root_n);
                if (!n)
                    return JS_NULL;
            }
        }
        JSValue hold   = web_wrap_node(w->w, n);
        it->run        = n;
        it->run_before = before;
        int r          = filter(w, it, n);
        n              = it->run;
        before         = it->run_before;
        it->run        = NULL;
        if (r < 0)
            return JS_EXCEPTION;
        if (!n)
            return JS_NULL;
        if (r == ACCEPT) {
            it->ref    = n;
            it->ref_js = web_wrap_node(w->w, n);
            it->before = before;
            return hold;
        }
    }
}

WEB_OP(NodeIterator, nextNode) { return step(w, true); }

WEB_OP(NodeIterator, previousNode) { return step(w, false); }

/**
 * Clear the iterator pointers to n, which is about to be freed.
 * @param rt (WebRT*)
 * @param n (Node*)
 * @return (void)
 */
void web_iters_node_gone(WebRT* rt, Node* n) {
    for (size_t i = 0; i < rt->iters.n; i++) {
        if (rt->iters.p[i]->ref == n)
            rt->iters.p[i]->ref = NULL;
        if (rt->iters.p[i]->run == n)
            rt->iters.p[i]->run = NULL;
        if (rt->iters.p[i]->root_n == n)
            rt->iters.p[i]->root_n = NULL;
    }
}

/**
 * n has just been removed: reference nodes inside it move out (the "NodeIterator pre-remove steps",
 * after the fact).
 * @param it (WebIter*)
 * @param at (Node*)
 * @param before (bool*)
 * @param n (Node*)
 * @param parent (Node*)
 * @param prev (Node*)
 * @param next (Node*)
 * @return (Node*)
 */
static Node* moved_out(WebIter* it, Node* at, bool* before, Node* n, Node* parent, Node* prev,
                       Node* next) {
    if (!at || !node_contains(n, at))
        return at;
    if (*before) {
        for (Node* p = parent; !next && p && p != it->root_n; p = p->parent)
            next = p->next;
        if (next)
            return next;
        *before = false;
    }
    if (!prev)
        return parent;
    while (prev->last)
        prev = prev->last;
    return prev;
}

/**
 * Run the NodeIterator pre-removing steps for n.
 * @param rt (WebRT*)
 * @param n (Node*)
 * @param parent (Node*)
 * @param prev (Node*)
 * @param next (Node*)
 * @return (void)
 */
void web_iters_removing(WebRT* rt, Node* n, Node* parent, Node* prev, Node* next) {
    for (size_t i = 0; i < rt->iters.n; i++) {
        WebIter* it = rt->iters.p[i];
        if (!it->root_n || node_contains(n, it->root_n))
            continue;
        Node* to = moved_out(it, it->ref, &it->before, n, parent, prev, next);
        if (to != it->ref) {
            it->ref    = to;
            Web* was   = web_world_set(rt, it->o.w);
            it->ref_js = web_wrap_node(web_of_node(to), to);
            rt->world  = was;
        }
        it->run = moved_out(it, it->run, &it->run_before, n, parent, prev, next);
    }
}

WEB_GET(TreeWalker, root) { return IT->root; }

WEB_GET(TreeWalker, whatToShow) { return js_number(IT->show); }

WEB_GET(TreeWalker, filter) { return IT->filter; }

WEB_GET(TreeWalker, currentNode) { return IT->cur; }

WEB_SET(TreeWalker, currentNode) {
    IT->cur = w->a[0].v;
    return JS_UNDEFINED;
}

#define CUR (web_unwrap_node(IT->cur))

/**
 * Make n the current node of the TreeWalker and return it.
 * @param w (WCall*)
 * @param n (Node*)
 * @return (JSValue)
 */
static JSValue found(WCall* w, Node* n) { return IT->cur = web_wrap_node(w->w, n); }

WEB_OP(TreeWalker, parentNode) {
    Node* n = CUR;
    while (n && n != IT->root_n) {
        n = n->parent;
        if (!n)
            break;
        int r = filter(w, IT, n);
        if (r < 0)
            return JS_EXCEPTION;
        if (r == ACCEPT)
            return found(w, n);
    }
    return JS_NULL;
}

/**
 * Implement firstChild() and lastChild() of TreeWalker ("traverse children").
 * @param w (WCall*)
 * @param first (bool)
 * @return (JSValue)
 */
static JSValue children(WCall* w, bool first) {
    Node *cur = CUR, *n = cur ? (first ? cur->first : cur->last) : NULL;
    while (n) {
        int r = filter(w, IT, n);
        if (r < 0)
            return JS_EXCEPTION;
        if (r == ACCEPT)
            return found(w, n);
        if (r == SKIP) {
            Node* c = first ? n->first : n->last;
            if (c) {
                n = c;
                continue;
            }
        }
        while (n) {
            Node* s = first ? n->next : n->prev;
            if (s) {
                n = s;
                break;
            }
            Node* p = n->parent;
            if (!p || p == IT->root_n || p == cur)
                return JS_NULL;
            n = p;
        }
    }
    return JS_NULL;
}

WEB_OP(TreeWalker, firstChild) { return children(w, true); }

WEB_OP(TreeWalker, lastChild) { return children(w, false); }

/**
 * Implement nextSibling() and previousSibling() of TreeWalker ("traverse siblings").
 * @param w (WCall*)
 * @param next (bool)
 * @return (JSValue)
 */
static JSValue siblings(WCall* w, bool next) {
    Node* n = CUR;
    if (!n || n == IT->root_n)
        return JS_NULL;
    for (;;) {
        Node* s = next ? n->next : n->prev;
        while (s) {
            n     = s;
            int r = filter(w, IT, n);
            if (r < 0)
                return JS_EXCEPTION;
            if (r == ACCEPT)
                return found(w, n);
            s = next ? n->first : n->last;
            if (r == REJECT || !s)
                s = next ? n->next : n->prev;
        }
        n = n->parent;
        if (!n || n == IT->root_n)
            return JS_NULL;
        int r = filter(w, IT, n);
        if (r < 0)
            return JS_EXCEPTION;
        if (r == ACCEPT)
            return JS_NULL;
    }
}

WEB_OP(TreeWalker, nextSibling) { return siblings(w, true); }

WEB_OP(TreeWalker, previousSibling) { return siblings(w, false); }

WEB_OP(TreeWalker, previousNode) {
    Node* n = CUR;
    while (n && n != IT->root_n) {
        Node* s = n->prev;
        while (s) {
            n     = s;
            int r = filter(w, IT, n);
            if (r < 0)
                return JS_EXCEPTION;
            while (r != REJECT && n->last) {
                n = n->last;
                r = filter(w, IT, n);
                if (r < 0)
                    return JS_EXCEPTION;
            }
            if (r == ACCEPT)
                return found(w, n);
            s = n->prev;
        }
        if (n == IT->root_n || !n->parent)
            return JS_NULL;
        n     = n->parent;
        int r = filter(w, IT, n);
        if (r < 0)
            return JS_EXCEPTION;
        if (r == ACCEPT)
            return found(w, n);
    }
    return JS_NULL;
}

WEB_OP(TreeWalker, nextNode) {
    Node* n = CUR;
    int r   = ACCEPT;
    while (n) {
        while (r != REJECT && n->first) {
            n = n->first;
            r = filter(w, IT, n);
            if (r < 0)
                return JS_EXCEPTION;
            if (r == ACCEPT)
                return found(w, n);
        }
        Node* s = NULL;
        for (Node* t = n; t; t = t->parent) {
            if (t == IT->root_n)
                return JS_NULL;
            if (t->next) {
                s = t->next;
                break;
            }
        }
        if (!s)
            return JS_NULL;
        n = s;
        r = filter(w, IT, n);
        if (r < 0)
            return JS_EXCEPTION;
        if (r == ACCEPT)
            return found(w, n);
    }
    return JS_NULL;
}
