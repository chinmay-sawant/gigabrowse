#include "internal.h"
#include "xpath.h"

typedef struct Expr {
    WebObj o;
    XPathExpr* x;
} Expr;

/**
 * Free the compiled expression of a dead XPathExpression.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void expr_finalize(JSRuntime* rt, void* p) { xpath_free(((Expr*)p)->x); }

WEB_CLASS(XPathExpression, .finalize = expr_finalize);

typedef struct Result {
    WebObj o;
    int type;
    f64 number;
    bool boolean;
    JSValue string, nodes, doc;
    u32 at;
    u64 version;
} Result;

/**
 * Mark the string, nodes and document of an XPathResult.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void result_trace(JSTracer* t, void* p) {
    Result* r = p;
    js_trace(t, r->string);
    js_trace(t, r->nodes);
    js_trace(t, r->doc);
}

WEB_CLASS(XPathResult, .trace = result_trace);
#define RES ((Result*)w->self)

enum {
    ANY,
    NUMBER,
    STRING,
    BOOLEAN,
    UNORDERED_ITER,
    ORDERED_ITER,
    UNORDERED_SNAP,
    ORDERED_SNAP,
    ANY_NODE,
    FIRST_NODE
};

typedef struct NsCall {
    WCall* w;
    JSValue fn;
} NsCall;

/**
 * Resolve a prefix with the node or callback of the NsCall in ud; false if unknown or threw.
 * @param ud (void*)
 * @param prefix (Str)
 * @param uri (Atom*)
 * @return (bool)
 */
static bool lookup(void* ud, Str prefix, Atom* uri) {
    NsCall* c     = ud;
    JSContext* cx = c->w->cx;
    *uri          = 0;
    Node* n       = web_unwrap_node(c->fn);
    if (n) {
        *uri = web_lookup_ns(n, prefix);
        return *uri != 0;
    }
    if (js_has_exception(cx) || js_is_nullish(c->fn))
        return false;
    JSValue f = c->fn, that = JS_UNDEFINED, p = web_str(c->w->w, prefix);
    if (!js_is_function(f)) {
        that = f;
        f    = js_get(cx, f, S("lookupNamespaceURI"));
        if (js_is_exception(f))
            return false;
        if (!js_is_function(f)) {
            js_throw_error(cx, JS_TYPE_ERROR, "The provided callback is not callable.");
            return false;
        }
    }
    JSValue r = js_call(cx, f, that, 1, &p);
    if (js_is_exception(r) || js_is_nullish(r))
        return false;
    Str s = js_to_str(cx, r, &c->w->ar);
    if (!s.p)
        return false;
    *uri = s.n ? atom(s) : 0;
    return s.n > 0;
}

/**
 * Compile an expression, which the caller frees; NULL = threw.
 * @param w (WCall*)
 * @param src (Str)
 * @param resolver (JSValue)
 * @return (XPathExpr*)
 */
static XPathExpr* compile(WCall* w, Str src, JSValue resolver) {
    NsCall c        = {w, resolver};
    const char* exc = NULL;
    XPathExpr* x    = xpath_compile(src, lookup, &c, &exc);
    if (js_has_exception(w->cx)) {
        xpath_free(x);
        return NULL;
    }
    if (!x)
        web_fail(w, exc ? exc : "SyntaxError",
                 exc && !strcmp(exc, "NamespaceError")
                     ? "The string '" STR_FMT "' contains unresolvable namespaces."
                     : "The string '" STR_FMT "' is not a valid XPath expression.",
                 STR_ARG(src));
    return x;
}

/**
 * Return true if an expression can be evaluated at the node.
 * @param n (const Node*)
 * @return (bool)
 */
static bool can_be_context(const Node* n) {
    return n->type == NODE_ATTR || n->type == NODE_ELEMENT || is_text(n) ||
           n->type == NODE_COMMENT || n->type == NODE_PI || n->type == NODE_DOCUMENT ||
           n->type == NODE_FRAGMENT;
}

/**
 * Return the evaluator's form of a context node.
 * @param n (Node*)
 * @param lone (Attr*) storage for the copy of an attribute that is in no element
 * @return (XPathNode)
 */
static XPathNode context_at(Node* n, Attr* lone) {
    if (n->type != NODE_ATTR)
        return (XPathNode){n, NULL};
    AttrNode* a = (AttrNode*)n;
    if (a->owner)
        return (XPathNode){&a->owner->n, el_attr_ns(a->owner, a->ns_uri, a->local)};
    *lone = (Attr){.name   = a->name,
                   .local  = a->local,
                   .prefix = a->prefix,
                   .ns_uri = a->ns_uri,
                   .value  = a->value};
    return (XPathNode){NULL, lone};
}

/**
 * Return a JS array of the first max nodes of the value.
 * @param w (WCall*)
 * @param v (const XPathValue*)
 * @param max (size_t)
 * @param ctx (Node*) stands for the attribute that is in no element
 * @return (JSValue)
 */
static JSValue node_array(WCall* w, const XPathValue* v, size_t max, Node* ctx) {
    JSValue arr = js_array(w->cx, NULL, 0);
    for (size_t i = 0; i < v->nodes.n && i < max; i++) {
        const XPathNode* q = &v->nodes.p[i];
        js_array_push(w->cx, arr,
                      !q->attr  ? web_wrap_node(w->w, q->node)
                      : q->node ? web_wrap_attr(w->w, (Element*)q->node, (Attr*)q->attr)
                                : web_wrap_node(w->w, ctx));
    }
    return arr;
}

/**
 * Evaluate x at ctx and return an XPathResult of the type asked for, reuse if it is given.
 * @param w (WCall*)
 * @param x (const XPathExpr*)
 * @param ctx (Node*)
 * @param type (u32)
 * @param reuse (Result*)
 * @return (JSValue)
 */
static JSValue evaluate(WCall* w, const XPathExpr* x, Node* ctx, u32 type, Result* reuse) {
    if (type > FIRST_NODE)
        return web_fail(w, "NotSupportedError", "The result type %u is not supported.", type);
    if (!can_be_context(ctx))
        return web_fail(w, "NotSupportedError",
                        "The node provided is not valid context node type.");
    Attr lone    = {0};
    XPathValue v = {0};
    if (!xpath_eval_in(x, context_at(ctx, &lone), ctx->doc, &v))
        return web_fail(w, "SyntaxError",
                        "The expression refers to a variable, and none are defined.");
    if (type == ANY)
        type = v.type == XPATH_NODESET ? UNORDERED_ITER : (u32)v.type;
    if (type >= UNORDERED_ITER && v.type != XPATH_NODESET) {
        xpath_value_free(&v);
        return web_type_error(
            w,
            "The result is not a node set, and therefore cannot be converted to the desired type.");
    }
    Result* r = reuse ? reuse : web_obj_new(w->w, WI_XPathResult, sizeof *r);
    r->type   = (int)type;
    r->at     = 0;
    r->nodes = r->string = 0;
    r->doc               = web_wrap_node(w->w, &ctx->doc->n);
    r->version           = ctx->doc->version;
    if (type == NUMBER)
        r->number = xpath_to_number(&v);
    else if (type == BOOLEAN)
        r->boolean = xpath_to_boolean(&v);
    else if (type == STRING) {
        Buf b = {0};
        xpath_to_string(&v, &b);
        r->string = web_str(w->w, b.n ? buf_str(&b) : S(""));
        buf_free(&b);
    } else
        r->nodes = node_array(w, &v, type >= ANY_NODE ? 1 : SIZE_MAX, ctx);
    xpath_value_free(&v);
    return r->o.self;
}

typedef struct Evaluator {
    WebObj o;
} Evaluator;

WEB_CLASS(XPathEvaluator, .trace = NULL);

WEB_CTOR(XPathEvaluator) {
    Evaluator* e = web_obj_new_ctor(w, sizeof *e);
    return e ? e->o.self : JS_EXCEPTION;
}

WEB_OP(XPathEvaluatorBase, createExpression) {
    XPathExpr* x = compile(w, w->a[0].s, w->a[1].v);
    if (!x)
        return JS_EXCEPTION;
    Expr* e = web_obj_new(w->w, WI_XPathExpression, sizeof *e);
    e->x    = x;
    return e->o.self;
}

WEB_OP(XPathEvaluatorBase, createNSResolver) { return w->a[0].v; }

WEB_OP(XPathEvaluatorBase, evaluate) {
    XPathExpr* x = compile(w, w->a[0].s, w->a[2].v);
    if (!x)
        return JS_EXCEPTION;
    JSValue r = evaluate(w, x, w->a[1].p, w->a[3].u, w->a[4].p);
    xpath_free(x);
    return r;
}

WEB_OP(XPathExpression, evaluate) {
    return evaluate(w, ((Expr*)w->self)->x, w->a[0].p, w->a[1].u, w->a[2].p);
}

/**
 * Throw the TypeError for a result of another type.
 * @param w (WCall*)
 * @param what (const char*)
 * @return (JSValue)
 */
static JSValue bad_type(WCall* w, const char* what) {
    return web_type_error(w, "The result type is not %s.", what);
}

WEB_GET(XPathResult, resultType) { return js_int(RES->type); }

WEB_GET(XPathResult, numberValue) {
    return RES->type == NUMBER ? js_number(RES->number) : bad_type(w, "a number");
}

WEB_GET(XPathResult, stringValue) {
    return RES->type == STRING ? RES->string : bad_type(w, "a string");
}

WEB_GET(XPathResult, booleanValue) {
    return RES->type == BOOLEAN ? js_bool(RES->boolean) : bad_type(w, "a boolean");
}

WEB_GET(XPathResult, singleNodeValue) {
    return RES->type < ANY_NODE           ? bad_type(w, "a single node")
           : js_length(w->cx, RES->nodes) ? js_get_index(w->cx, RES->nodes, 0)
                                          : JS_NULL;
}

/**
 * Return true if the document changed since an iterator result was made.
 * @param r (Result*)
 * @return (bool)
 */
static bool stale(Result* r) {
    return (r->type == UNORDERED_ITER || r->type == ORDERED_ITER) &&
           ((Document*)web_unwrap_node(r->doc))->version != r->version;
}

WEB_GET(XPathResult, invalidIteratorState) { return js_bool(stale(RES)); }

WEB_GET(XPathResult, snapshotLength) {
    return RES->type == UNORDERED_SNAP || RES->type == ORDERED_SNAP
               ? js_number((f64)js_length(w->cx, RES->nodes))
               : bad_type(w, "a snapshot");
}

WEB_OP(XPathResult, iterateNext) {
    if (RES->type != UNORDERED_ITER && RES->type != ORDERED_ITER)
        return bad_type(w, "an iterator");
    if (stale(RES))
        return web_fail(w, "InvalidStateError",
                        "The document has mutated since the result was returned.");
    return RES->at < js_length(w->cx, RES->nodes) ? js_get_index(w->cx, RES->nodes, RES->at++)
                                                  : JS_NULL;
}

WEB_OP(XPathResult, snapshotItem) {
    if (RES->type != UNORDERED_SNAP && RES->type != ORDERED_SNAP)
        return bad_type(w, "a snapshot");
    return w->a[0].u < js_length(w->cx, RES->nodes) ? js_get_index(w->cx, RES->nodes, w->a[0].u)
                                                    : JS_NULL;
}
