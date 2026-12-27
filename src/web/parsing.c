#include "event.h"

/**
 * The fragment parsing algorithm of innerHTML and its kind; the *HTML() methods are in sanitizer.c.
 * Trusted Types wrap nothing here: they are stringified by the binding. NULL = threw.
 * @param w (WCall*)
 * @param context (Element*)
 * @param html (Str)
 * @return (Node*)
 */
static Node* parse_fragment(WCall* w, Element* context, Str html) {
    Document* d = context->n.doc;
    if (d->is_html) {
        Document* view = d->template_owner ? d->template_owner : d;
        return html_parse_fragment(d, context, html, web_may_run_scripts(view), false);
    }
    Str err = {0};
    Node* f = xml_parse_fragment(d, context, html, &err);
    if (!f)
        web_fail(w, "SyntaxError",
                 "The provided markup is invalid XML, and therefore cannot be inserted into an XML "
                 "document.");
    free((char*)err.p);
    return f;
}

/**
 * Return the string argument v as markup, an empty string when it holds none.
 * @param v (const WVal*)
 * @return (Str)
 */
static Str markup(const WVal* v) { return v->s.p ? v->s : S(""); }

/**
 * Return the element whose rules parse markup for n: the host of a shadow root, else n itself.
 * @param n (Node*)
 * @return (Element*)
 */
static Element* context_of(Node* n) {
    return n->is_shadow_root ? ((ShadowRoot*)n)->host : (Element*)n;
}

/**
 * Return the node whose children innerHTML means: the content of a template element, else n.
 * @param n (Node*)
 * @return (Node*)
 */
static Node* target_of(Node* n) {
    return el_is(n, T_template) && ((Element*)n)->content ? ((Element*)n)->content : n;
}

/**
 * Implement the innerHTML getter; throws InvalidStateError when XML cannot be serialized.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue inner_get(WCall* w) {
    Buf b   = {0};
    bool ok = true;
    if (NODE->doc->is_html)
        html_serialize(NODE, false, &b);
    else
        ok = xml_serialize(target_of(NODE), false, true, &b);
    JSValue v = ok ? web_str(w->w, b.n ? buf_str(&b) : S(""))
                   : web_fail(w, "InvalidStateError", "The XML serialization is not well-formed.");
    buf_free(&b);
    return v;
}

/**
 * Implement the innerHTML setter: replace all children by the parsed argument 0.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue inner_set(WCall* w) {
    Node* n = NODE;
    Str s   = markup(&w->a[0]);

    bool plain = n->doc->is_html && !n->is_shadow_root && ((Element*)n)->ns == NS_HTML &&
                 ((Element*)n)->tag == T_div;
    for (size_t i = 0; i < s.n && plain; i++)
        plain = s.p[i] != '<' && s.p[i] != '&' && s.p[i] != '\r' && s.p[i] != 0;
    if (plain) {
        web_set_text_content(w->w, n, s);
        return JS_UNDEFINED;
    }
    Node* f = parse_fragment(w, context_of(n), s);
    if (!f)
        return JS_EXCEPTION;
    web_replace_all(w->w, target_of(n), f);
    return JS_UNDEFINED;
}

WEB_GET(Element, innerHTML) { return inner_get(w); }

WEB_SET(Element, innerHTML) { return inner_set(w); }

WEB_GET(ShadowRoot, innerHTML) { return inner_get(w); }

WEB_SET(ShadowRoot, innerHTML) { return inner_set(w); }

WEB_GET(Element, outerHTML) {
    Buf b   = {0};
    bool ok = true;
    if (NODE->doc->is_html)
        html_serialize(NODE, true, &b);
    else
        ok = xml_serialize(NODE, true, true, &b);
    JSValue v = ok ? web_str(w->w, buf_str(&b))
                   : web_fail(w, "InvalidStateError", "The XML serialization is not well-formed.");
    buf_free(&b);
    return v;
}

/**
 * Create the detached HTML body element that is the parsing context inside a fragment.
 * @param n (Node*)
 * @return (Element*)
 */
static Element* body_context(Node* n) { return el_new(n->doc, NS_HTML, T_body); }

WEB_SET(Element, outerHTML) {
    Node *n = NODE, *p = n->parent;
    if (!p)
        return JS_UNDEFINED;
    if (p->type == NODE_DOCUMENT)
        return web_fail(
            w, "NoModificationAllowedError",
            "This element's parent is of type '#document', which is not an element node.");
    Node* f = parse_fragment(w, p->type == NODE_FRAGMENT ? body_context(p) : (Element*)p,
                             markup(&w->a[0]));
    if (!f)
        return JS_EXCEPTION;
    return web_replace(w, p, f, n) ? JS_UNDEFINED : JS_EXCEPTION;
}

WEB_OP(Element, insertAdjacentHTML) {
    Node *n = NODE, *p, *before;
    if (!web_adjacent(w, w->a[0].s, &p, &before))
        return JS_EXCEPTION;
    if (!p || p->type == NODE_DOCUMENT)
        return web_fail(w, "NoModificationAllowedError", "The element has no parent.");
    Element* ctx = is_el(p) ? (Element*)p : NULL;
    if (!ctx || (n->doc->is_html && el_is(&ctx->n, T_html)))
        ctx = body_context(n);
    Node* f = parse_fragment(w, ctx, markup(&w->a[1]));
    return f && web_insert(w, p, f, before) ? JS_UNDEFINED : JS_EXCEPTION;
}

/**
 * Implement getHTML(): serialize the children of this node with the shadow roots asked for.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue get_html(WCall* w) {
    const WVal* o = w->a[0].dict;
    WSeq roots    = o[WD_GetHTMLOptions_shadowRoots].seq;
    Node** r      = arena_array(&w->ar, Node*, roots.n + 1);
    for (u32 i = 0; i < roots.n; i++)
        r[i] = roots.v[i].p;
    Buf b = {0};
    html_serialize_shadow(NODE, false, o[WD_GetHTMLOptions_serializableShadowRoots].b, r, roots.n,
                          &b);
    JSValue v = web_str(w->w, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    return v;
}

WEB_OP(Element, getHTML) { return get_html(w); }

WEB_OP(ShadowRoot, getHTML) { return get_html(w); }

WEB_OP(Range, createContextualFragment) {
    Node* n = web_unwrap_node(js_get(w->cx, w->this_val, S("startContainer")));
    if (!n)
        return web_fail(w, "InvalidStateError", "The range is detached.");
    Element* ctx = is_el(n)                                                      ? (Element*)n
                   : is_text(n) || n->type == NODE_COMMENT || n->type == NODE_PI ? as_el(n->parent)
                   : n->is_shadow_root ? ((ShadowRoot*)n)->host
                                       : NULL;
    if (!ctx || (n->doc->is_html && el_is(&ctx->n, T_html)))
        ctx = body_context(n);
    Node* f = parse_fragment(w, ctx, markup(&w->a[0]));
    if (!f)
        return JS_EXCEPTION;
    for (Node* c = f; c; c = node_next(c, f))
        if (el_is(c, T_script) || el_is_svg(c, T_script)) {
            c->already_started    = c->parser_inserted;
            c->parser_inserted    = 0;
            nodex(c)->force_async = true;
            web_trust_script(w->w, c);
        }
    if (!n->doc->is_html)
        for (Node* c = f->first; c;) {
            Node *next = c->next, *k = c->first;
            if (el_is(c, T_html) || el_is(c, T_head) || el_is(c, T_body)) {
                if (k)
                    next = k;
                while ((k = c->first))
                    node_insert(f, k, c);
                node_remove(c);
            }
            c = next;
        }
    return web_wrap_node(w->w, f);
}

/**
 * Replace the owned string at *at by a copy of v and free the old one.
 * @param at (Str*)
 * @param v (Str)
 * @return (void)
 */
static void put(Str* at, Str v) {
    free((char*)at->p);
    *at = (Str){str_dupz(v), v.n};
}

/**
 * Parse src as the MIME type given into a new document that has no window; never NULL.
 * @param w (Web*)
 * @param src (Str)
 * @param type (Str)
 * @param declarative (bool)
 * @return (Document*)
 */
static Document* parse_document(Web* w, Str src, Str type, bool declarative) {
    bool html   = str_eq(type, S("text/html"));
    Document* d = web_doc_new(w, html);
    put(&d->content_type, type);
    if (w->doc)
        put(&d->url, w->doc->url);
    d->no_declarative_shadow = !declarative;
    d->is_xhtml              = str_eq(type, S("application/xhtml+xml"));
    if (html)
        html_parse(d, src, false);
    else {
        Str err = {0};
        xml_parse(d, src, &err);
        free((char*)err.p);
    }
    web_update_base(d);
    return d;
}

typedef struct Plain {
    WebObj o;
} Plain;

WEB_CLASS(DOMParser, .trace = NULL);

WEB_CTOR(DOMParser) {
    Plain* p = web_obj_new_ctor(w, sizeof *p);
    return p ? p->o.self : JS_EXCEPTION;
}

WEB_OP(DOMParser, parseFromString) {
    Web* own = ((Plain*)w->self)->o.w;
    return web_wrap_node(
        own, &parse_document(own, markup(&w->a[0]),
                             str_c(web_enums[w->m->sigs[0].args[1].t->ref].v[w->a[1].e]), false)
                  ->n);
}

/**
 * Implement Document.parseHTML() and parseHTMLUnsafe(): parse argument 0, then sanitize it.
 * @param w (WCall*)
 * @param safe (bool)
 * @return (JSValue)
 */
static JSValue parse_html(WCall* w, bool safe) {
    Document* d  = parse_document(w->w, markup(&w->a[0]), S("text/html"), true);
    JSValue self = web_wrap_node(w->w, &d->n);
    if (!web_sanitize(w, &d->n, &w->a[1], safe))
        return JS_EXCEPTION;
    put(&d->url, S("about:blank"));
    web_update_base(d);
    return self;
}

WEB_OP(Document, parseHTMLUnsafe) { return parse_html(w, false); }

WEB_OP(Document, parseHTML) { return parse_html(w, true); }

WEB_CLASS(XMLSerializer, .trace = NULL);

WEB_CTOR(XMLSerializer) {
    Plain* p = web_obj_new_ctor(w, sizeof *p);
    return p ? p->o.self : JS_EXCEPTION;
}

WEB_OP(XMLSerializer, serializeToString) {
    Node* n = w->a[0].p;
    if (n->type == NODE_ATTR)
        return web_str(w->w, S(""));
    Buf b     = {0};
    bool ok   = xml_serialize(n, true, false, &b);
    JSValue v = ok ? web_str(w->w, b.n ? buf_str(&b) : S(""))
                   : web_type_error(w, "The node provided cannot be serialized.");
    buf_free(&b);
    return v;
}

typedef struct PiAttr {
    Str name, value;
} PiAttr;

typedef struct PiList {
    Arena* ar;
    VEC(PiAttr) v;
} PiList;

/**
 * Append a pseudo-attribute to the PiList in ud, copied into its arena.
 * @param ud (void*)
 * @param name (Str)
 * @param value (Str)
 * @return (void)
 */
static void pi_add(void* ud, Str name, Str value) {
    PiList* l = ud;
    vec_push(&l->v, (PiAttr){arena_str(l->ar, name), arena_str(l->ar, value)});
}

/**
 * Return the pseudo-attributes of this processing instruction, none when its data is malformed.
 * @param w (WCall*)
 * @return (PiList)
 */
static PiList pi_read(WCall* w) {
    PiList l = {.ar = &w->ar};
    if (!pi_attrs((ProcInst*)NODE, pi_add, &l))
        l.v.n = 0;
    return l;
}

/**
 * Return the index of the pseudo-attribute with this name, or -1.
 * @param l (const PiList*)
 * @param name (Str)
 * @return (ptrdiff_t)
 */
static ptrdiff_t pi_find(const PiList* l, Str name) {
    for (size_t i = 0; i < l->v.n; i++)
        if (str_eq(l->v.p[i].name, name))
            return (ptrdiff_t)i;
    return -1;
}

/**
 * Replace the data of this processing instruction by the serialized list, values escaped.
 * @param w (WCall*)
 * @param l (PiList*)
 * @return (void)
 */
static void pi_write(WCall* w, PiList* l) {
    Buf b = {0};
    for (size_t i = 0; i < l->v.n; i++) {
        if (i)
            buf_putc(&b, ' ');
        buf_puts(&b, l->v.p[i].name);
        buf_puts(&b, S("=\""));
        for (size_t k = 0; k < l->v.p[i].value.n; k++)
            switch (l->v.p[i].value.p[k]) {
            case '&':
                buf_puts(&b, S("&amp;"));
                break;
            case '"':
                buf_puts(&b, S("&quot;"));
                break;
            case '<':
                buf_puts(&b, S("&lt;"));
                break;
            case '>':
                buf_puts(&b, S("&gt;"));
                break;
            default:
                buf_putc(&b, l->v.p[i].value.p[k]);
            }
        buf_putc(&b, '"');
    }
    text_replace((Text*)NODE, 0, SIZE_MAX, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
}

#define PI_DONE(r)                                                                                 \
    do {                                                                                           \
        JSValue r_ = (r);                                                                          \
        vec_free(&l.v);                                                                            \
        return r_;                                                                                 \
    } while (0)

WEB_OP(ProcessingInstruction, hasAttributes) {
    PiList l = pi_read(w);
    PI_DONE(js_bool(l.v.n));
}

WEB_OP(ProcessingInstruction, hasAttribute) {
    PiList l = pi_read(w);
    PI_DONE(js_bool(pi_find(&l, w->a[0].s) >= 0));
}

WEB_OP(ProcessingInstruction, getAttribute) {
    PiList l    = pi_read(w);
    ptrdiff_t i = pi_find(&l, w->a[0].s);
    PI_DONE(i < 0 ? JS_NULL : web_str(w->w, l.v.p[i].value));
}

WEB_OP(ProcessingInstruction, getAttributeNames) {
    PiList l  = pi_read(w);
    JSValue a = js_array(w->cx, NULL, 0);
    for (size_t i = 0; i < l.v.n; i++)
        js_array_push(w->cx, a, web_str(w->w, l.v.p[i].name));
    PI_DONE(a);
}

#define PI_NAME(value)                                                                             \
    if (!pi_attr_valid(w->a[0].s, value))                                                          \
    return web_fail(w, "InvalidCharacterError",                                                    \
                    "'" STR_FMT "' or its value is not valid in a processing instruction.",        \
                    STR_ARG(w->a[0].s))

WEB_OP(ProcessingInstruction, setAttribute) {
    PI_NAME(w->a[1].s);
    PiList l    = pi_read(w);
    ptrdiff_t i = pi_find(&l, w->a[0].s);
    if (i < 0)
        vec_push(&l.v, (PiAttr){w->a[0].s, w->a[1].s});
    else
        l.v.p[i].value = w->a[1].s;
    pi_write(w, &l);
    PI_DONE(JS_UNDEFINED);
}

WEB_OP(ProcessingInstruction, removeAttribute) {
    PiList l    = pi_read(w);
    ptrdiff_t i = pi_find(&l, w->a[0].s);
    if (i >= 0) {
        vec_remove(&l.v, (size_t)i);
        pi_write(w, &l);
    }
    PI_DONE(JS_UNDEFINED);
}

WEB_OP(ProcessingInstruction, toggleAttribute) {
    PI_NAME(S(""));
    PiList l    = pi_read(w);
    ptrdiff_t i = pi_find(&l, w->a[0].s);
    bool on     = w->a[1].has ? w->a[1].b : i < 0;
    if (on && i < 0) {
        vec_push(&l.v, (PiAttr){w->a[0].s, S("")});
        pi_write(w, &l);
    }
    if (!on && i >= 0) {
        vec_remove(&l.v, (size_t)i);
        pi_write(w, &l);
    }
    PI_DONE(js_bool(on));
}
