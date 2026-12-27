#include "internal.h"

WEB_GET(Node, nodeValue);
WEB_SET(Node, nodeValue);

/**
 * Tell whether c is NUL, ASCII whitespace or one of the characters in extra.
 * @param c (u8)
 * @param extra (const char*)
 * @return (bool)
 */
static bool bad_ch(u8 c, const char* extra) {
    return c == 0 || ch_ws(c) || (c < 0x80 && strchr(extra, c));
}

/**
 * Tell whether s is a valid namespace prefix (DOM).
 * @param s (Str)
 * @return (bool)
 */
bool web_valid_prefix(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (bad_ch((u8)s.p[i], "/>"))
            return false;
    return s.n > 0;
}

/**
 * Tell whether s is a valid attribute local name (DOM).
 * @param s (Str)
 * @return (bool)
 */
bool web_valid_attr_name(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (bad_ch((u8)s.p[i], "/=>"))
            return false;
    return s.n > 0;
}

/**
 * Tell whether s is a valid doctype name (DOM), which may be empty.
 * @param s (Str)
 * @return (bool)
 */
bool web_valid_doctype_name(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (bad_ch((u8)s.p[i], ">"))
            return false;
    return true;
}

/**
 * Tell whether s is a valid element local name (DOM).
 * @param s (Str)
 * @return (bool)
 */
bool web_valid_element_name(Str s) {
    if (!s.n)
        return false;
    u8 c = (u8)s.p[0];
    if (ch_alpha(c))
        return web_valid_prefix(s);
    if (c != ':' && c != '_' && c < 0x80)
        return false;
    for (size_t i = 1; i < s.n; i++) {
        c = (u8)s.p[i];
        if (c < 0x80 && !ch_alpha(c) && !ch_digit(c) && c != '-' && c != '.' && c != ':' &&
            c != '_')
            return false;
    }
    return true;
}

/**
 * DOM "validate and extract" a qualified name into *o; false: threw.
 * @param w (WCall*)
 * @param ns (const WVal*)
 * @param q (Str)
 * @param attr (bool)
 * @param o (WebQName*)
 * @return (bool)
 */
bool web_split_name(WCall* w, const WVal* ns, Str q, bool attr, WebQName* o) {
    Atom uri   = ns->kind == WT_UNDEF || !ns->s.n ? 0 : atom(ns->s);
    Str prefix = {0}, local = q;
    ptrdiff_t colon = str_find_ch(q, ':');
    if (colon >= 0) {
        prefix = str_sub(q, 0, (size_t)colon);
        local  = str_sub(q, (size_t)colon + 1, q.n);
        if (!web_valid_prefix(prefix))
            goto bad;
    }
    if (!(attr ? web_valid_attr_name(local) : web_valid_element_name(local)))
        goto bad;
    bool xmlns = str_eq(q, S("xmlns")) || str_eq(prefix, S("xmlns"));
    Str u      = uri ? atom_str(uri) : (Str){0};
    if ((prefix.p && !uri) || (str_eq(prefix, S("xml")) && !str_eq(u, ns_uri(NS_XML))) ||
        xmlns != str_eq(u, ns_uri(NS_XMLNS))) {
        web_fail(w, "NamespaceError",
                 "The namespace URI provided ('" STR_FMT
                 "') is not valid for the qualified name provided ('" STR_FMT "').",
                 STR_ARG(u.p ? u : S("")), STR_ARG(q));
        return false;
    }
    *o = (WebQName){
        .ns = uri, .prefix = prefix.p ? atom(prefix) : 0, .local = atom(local), .name = atom(q)};
    return true;
bad:
    web_fail(w, "InvalidCharacterError",
             "The qualified name provided ('" STR_FMT
             "') contains the invalid name-start character or is empty.",
             STR_ARG(q));
    return false;
}

/**
 * Return s in ASCII lowercase: s itself, or a copy in the arena of the call.
 * @param w (WCall*)
 * @param s (Str)
 * @return (Str)
 */
Str web_lower(WCall* w, Str s) {
    size_t i = 0;
    while (i < s.n && !(s.p[i] >= 'A' && s.p[i] <= 'Z'))
        i++;
    if (i == s.n)
        return s;
    char* p = arena_alloc(&w->ar, s.n + 1);
    for (size_t k = 0; k < s.n; k++)
        p[k] = (char)ch_lower(s.p[k]);
    return (Str){p, s.n};
}

/**
 * Tell whether e is an HTML element in an HTML document.
 * @param e (const Element*)
 * @return (bool)
 */
static bool html_in_html(const Element* e) { return e->ns == NS_HTML && e->n.doc->is_html; }

/**
 * Return the attribute name to look for: lowercase for HTML elements in HTML documents.
 * @param w (WCall*)
 * @param e (const Element*)
 * @param s (Str)
 * @return (Str)
 */
static Str attr_key(WCall* w, const Element* e, Str s) {
    return html_in_html(e) ? web_lower(w, s) : s;
}

/**
 * Find an attribute by qualified name as getAttribute does; NULL when there is none.
 * @param w (WCall*)
 * @param e (const Element*)
 * @param s (Str)
 * @return (Attr*)
 */
static Attr* find_attr(WCall* w, const Element* e, Str s) {
    Atom a = atom_find(attr_key(w, e, s));
    return a ? el_attr(e, a) : NULL;
}

/**
 * Return the atom of a namespace argument, 0 for null and "".
 * @param a (const WVal*)
 * @return (Atom)
 */
static Atom ns_arg(const WVal* a) { return a->kind == WT_UNDEF || !a->s.n ? 0 : atom(a->s); }

WEB_GET(Element, namespaceURI) {
    Atom a = web_el_ns(ELEM);
    return a ? web_atom(w->w, a) : JS_NULL;
}

WEB_GET(Element, prefix) { return ELEM->prefix ? web_atom(w->w, ELEM->prefix) : JS_NULL; }

WEB_GET(Element, localName) { return web_atom(w->w, ELEM->tag); }

WEB_GET(Element, tagName) { return web_tag_name(w->w, ELEM); }

/**
 * Return an attribute of `this` as a string, "" when it is missing.
 * @param w (WCall*)
 * @param a (Atom)
 * @return (JSValue)
 */
static JSValue get_str(WCall* w, Atom a) {
    Attr* x = el_attr_ns(ELEM, 0, a);
    return x ? web_str(w->w, x->value) : js_string(w->cx, S(""));
}

WEB_GET(Element, id) { return ELEM->id ? web_atom(w->w, ELEM->id) : js_string(w->cx, S("")); }

WEB_SET(Element, id) {
    el_set_ns(ELEM, 0, A_id, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(Element, className) { return get_str(w, A_class); }

WEB_SET(Element, className) {
    el_set_ns(ELEM, 0, A_class, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(Element, slot) { return get_str(w, A_slot); }

WEB_SET(Element, slot) {
    el_set_ns(ELEM, 0, A_slot, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(Element, classList) { return web_token_list(w->w, ELEM, A_class); }

WEB_OP(Element, hasAttributes) { return js_bool(ELEM->attrs.n); }

WEB_OP(Element, getAttributeNames) {
    JSValue a = js_array(w->cx, NULL, 0);
    for (size_t i = 0; i < ELEM->attrs.n; i++)
        js_array_push(w->cx, a, web_atom(w->w, ELEM->attrs.p[i].name));
    return a;
}

WEB_OP(Element, getAttribute) {
    Attr* a = find_attr(w, ELEM, w->a[0].s);
    return a ? web_str(w->w, a->value) : JS_NULL;
}

WEB_OP(Element, getAttributeNS) {
    Attr* a = el_attr_ns(ELEM, ns_arg(&w->a[0]), atom(w->a[1].s));
    return a ? web_str(w->w, a->value) : JS_NULL;
}

/**
 * Check an attribute name; false: threw an InvalidCharacterError.
 * @param w (WCall*)
 * @param s (Str)
 * @return (bool)
 */
static bool check_attr_name(WCall* w, Str s) {
    if (web_valid_attr_name(s))
        return true;
    web_fail(w, "InvalidCharacterError", "'" STR_FMT "' is not a valid attribute name.",
             STR_ARG(s));
    return false;
}

WEB_OP(Element, setAttribute) {
    if (!check_attr_name(w, w->a[0].s))
        return JS_EXCEPTION;
    Str name = attr_key(w, ELEM, w->a[0].s), value = w->a[1].s;
    if (!web_trust_attr(w, ELEM, 0, name, w->a[1].trusted, &value))
        return JS_EXCEPTION;
    el_set(ELEM, atom(name), value);
    web_flush_scripts(w->w);
    return JS_UNDEFINED;
}

WEB_OP(Element, setAttributeNS) {
    WebQName q;
    if (!web_split_name(w, &w->a[0], w->a[1].s, true, &q))
        return JS_EXCEPTION;
    Str value = w->a[2].s;
    if (!web_trust_attr(w, ELEM, q.ns, atom_str(q.local), w->a[2].trusted, &value))
        return JS_EXCEPTION;
    el_set_ns(ELEM, q.ns, q.name, value);
    web_flush_scripts(w->w);
    return JS_UNDEFINED;
}

WEB_OP(Element, removeAttribute) {
    Attr* a = find_attr(w, ELEM, w->a[0].s);
    if (a)
        el_remove_attr(ELEM, a->name);
    return JS_UNDEFINED;
}

WEB_OP(Element, removeAttributeNS) {
    el_remove_attr_ns(ELEM, ns_arg(&w->a[0]), atom(w->a[1].s));
    return JS_UNDEFINED;
}

WEB_OP(Element, toggleAttribute) {
    if (!check_attr_name(w, w->a[0].s))
        return JS_EXCEPTION;
    Atom n   = atom(attr_key(w, ELEM, w->a[0].s));
    bool has = el_has(ELEM, n), force = w->a[1].has;
    if (!has) {
        if (force && !w->a[1].b)
            return JS_FALSE;
        el_set(ELEM, n, S(""));
        web_flush_scripts(w->w);
        return JS_TRUE;
    }
    if (force && w->a[1].b)
        return JS_TRUE;
    el_remove_attr(ELEM, n);
    return JS_FALSE;
}

WEB_OP(Element, hasAttribute) { return js_bool(find_attr(w, ELEM, w->a[0].s)); }

WEB_OP(Element, hasAttributeNS) {
    return js_bool(el_attr_ns(ELEM, ns_arg(&w->a[0]), atom(w->a[1].s)));
}

WEB_OP(Element, getAttributeNode) {
    return web_wrap_attr(w->w, ELEM, find_attr(w, ELEM, w->a[0].s));
}

WEB_OP(Element, getAttributeNodeNS) {
    return web_wrap_attr(w->w, ELEM, el_attr_ns(ELEM, ns_arg(&w->a[0]), atom(w->a[1].s)));
}

#define ATTR ((AttrNode*)w->self)

/**
 * An Attr leaves its element with the value it had there: attribute removal calls back into wrap.c,
 * which does that.
 * @param w (WCall*)
 * @param e (Element*)
 * @param x (AttrNode*)
 * @return (JSValue)
 */
static JSValue set_attr_node(WCall* w, Element* e, AttrNode* x) {
    Str checked = arena_str(&w->ar, web_attr_value(x));
    if (!web_trust_attr_node(w, x, e, &checked))
        return JS_EXCEPTION;
    if (x->owner && x->owner != e)
        return web_fail(w, "InUseAttributeError",
                        "The node provided is an attribute node that is already an attribute of "
                        "another Element; attribute nodes must be explicitly cloned.");
    if (x->owner == e)
        return x->self;
    if (!str_eq(checked, x->value))
        web_attr_put(w->w, x, checked);
    Attr* old      = el_attr_ns(e, x->ns_uri, x->local);
    JSValue old_js = web_wrap_attr(w->w, e, old), me = web_wrap_node(w->w, &e->n);
    Str v    = x->value;
    x->value = (Str){0};
    if (old_js != JS_NULL) {
        AttrNode* o                  = (AttrNode*)web_unwrap_node(old_js);
        old                          = el_attr_ns(e, x->ns_uri, x->local);
        Str was                      = {str_dupz(old->value), old->value.n};
        old->wrapper                 = x;
        old->name                    = x->name;
        old->prefix                  = x->prefix;
        x->owner                     = e;
        x->owner_js                  = me;
        x->n.doc                     = e->n.doc;
        nodex(&e->n)->has_attr_nodes = true;
        el_set_ns(e, x->ns_uri, x->ns_uri ? x->name : x->local, v);
        o->owner    = NULL;
        o->owner_js = 0;
        o->value    = was;
    } else {
        x->owner                                = e;
        x->owner_js                             = me;
        x->n.doc                                = e->n.doc;
        nodex(&e->n)->has_attr_nodes            = true;
        web_rt(js_runtime(w->cx))->attr_to_link = x;
        if (x->ns_uri)
            el_set_ns(e, x->ns_uri, x->name, v);
        else
            el_set_ns(e, 0, x->local, v);
        web_rt(js_runtime(w->cx))->attr_to_link = NULL;
    }
    free((char*)v.p);
    web_flush_scripts(w->w);
    return old_js;
}

/**
 * Remove an Attr from its element and return it; throws when e is not its element.
 * @param w (WCall*)
 * @param e (Element*)
 * @param x (AttrNode*)
 * @return (JSValue)
 */
static JSValue remove_attr_node(WCall* w, Element* e, AttrNode* x) {
    if (x->owner != e)
        return web_fail(w, "NotFoundError", "The node provided is owned by another element.");
    el_remove_attr_ns(e, x->ns_uri, x->local);
    return x->self;
}

WEB_OP(Element, setAttributeNode) { return set_attr_node(w, ELEM, w->a[0].p); }

WEB_OP(Element, setAttributeNodeNS) { return set_attr_node(w, ELEM, w->a[0].p); }

WEB_OP(Element, removeAttributeNode) { return remove_attr_node(w, ELEM, w->a[0].p); }

WEB_GET(Attr, namespaceURI) { return ATTR->ns_uri ? web_atom(w->w, ATTR->ns_uri) : JS_NULL; }

WEB_GET(Attr, prefix) { return ATTR->prefix ? web_atom(w->w, ATTR->prefix) : JS_NULL; }

WEB_GET(Attr, localName) { return web_atom(w->w, ATTR->local); }

WEB_GET(Attr, name) { return web_atom(w->w, ATTR->name); }

WEB_GET(Attr, value) { return wi_Node_nodeValue_get(w); }

WEB_SET(Attr, value) {
    Str s = w->a[0].s;
    if (!web_trust_attr_node(w, ATTR, ATTR->owner, &s))
        return JS_EXCEPTION;
    web_attr_put(w->w, ATTR, s);
    web_flush_scripts(w->w);
    return JS_UNDEFINED;
}

WEB_GET(Attr, ownerElement) { return ATTR->owner ? web_wrap_node(w->w, &ATTR->owner->n) : JS_NULL; }

WEB_GET(Attr, specified) { return JS_TRUE; }

typedef struct AttrMap {
    WebObj o;
    JSValue el;
} AttrMap;

/**
 * Return the element of a NamedNodeMap.
 * @param self (void*)
 * @return (Element*)
 */
static Element* map_el(void* self) { return (Element*)web_unwrap_node(((AttrMap*)self)->el); }

/**
 * Mark the element of a NamedNodeMap.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void map_trace(JSTracer* t, void* p) { js_trace(t, ((AttrMap*)p)->el); }

/**
 * Return the number of attributes.
 * @param w (Web*)
 * @param self (void*)
 * @return (u32)
 */
static u32 map_length(Web* w, void* self) {
    Element* e = map_el(self);
    return e ? (u32)e->attrs.n : 0;
}

/**
 * Return the i-th Attr, or JS_EMPTY past the end.
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue map_item(Web* w, void* self, u32 i) {
    Element* e = map_el(self);
    return e && i < e->attrs.n ? web_wrap_attr(w, e, &e->attrs.p[i]) : JS_EMPTY;
}

/**
 * Names with capitals are not supported property names on HTML elements: getNamedItem finds them,
 * a["Foo"] does not.
 * @param e (const Element*)
 * @param s (Str)
 * @return (bool)
 */
static bool hidden_name(const Element* e, Str s) {
    if (html_in_html(e))
        for (size_t i = 0; i < s.n; i++)
            if (s.p[i] >= 'A' && s.p[i] <= 'Z')
                return true;
    return false;
}

/**
 * Return the Attr for map[name], or JS_EMPTY.
 * @param w (Web*)
 * @param self (void*)
 * @param name (Str)
 * @return (JSValue)
 */
static JSValue map_named(Web* w, void* self, Str name) {
    Element* e = map_el(self);
    Atom a     = e && !hidden_name(e, name) ? atom_find(name) : 0;
    Attr* x    = a ? el_attr(e, a) : NULL;
    return x ? web_wrap_attr(w, e, x) : JS_EMPTY;
}

/**
 * Pass the supported property names to add, each once.
 * @param w (Web*)
 * @param self (void*)
 * @param add (WebNameSink)
 * @param ud (void*)
 * @return (void)
 */
static void map_names(Web* w, void* self, WebNameSink add, void* ud) {
    Element* e = map_el(self);
    if (e)
        for (size_t i = 0; i < e->attrs.n; i++) {
            Str s    = atom_str(e->attrs.p[i].name);
            bool dup = hidden_name(e, s);
            for (size_t k = 0; k < i; k++)
                dup |= e->attrs.p[k].name == e->attrs.p[i].name;
            if (!dup)
                add(ud, s);
        }
}

static const WebLegacy map_legacy = {
    .length = map_length, .item = map_item, .named = map_named, .names = map_names};
WEB_CLASS(NamedNodeMap, .trace = map_trace, .legacy = &map_legacy);

WEB_GET(Element, attributes) {
    AttrMap* m = web_obj_new(w->w, WI_NamedNodeMap, sizeof *m);
    m->el      = w->this_val;
    return m->o.self;
}

#define MAP (map_el(w->self))
#define NEED_EL(e)                                                                                 \
    Element* e = MAP;                                                                              \
    if (!e)                                                                                        \
    return JS_NULL

WEB_GET(NamedNodeMap, length) { return js_int((i32)map_length(w->w, w->self)); }

WEB_OP(NamedNodeMap, item) {
    JSValue v = map_item(w->w, w->self, w->a[0].u);
    return v ? v : JS_NULL;
}

WEB_OP(NamedNodeMap, getNamedItem) {
    NEED_EL(e);
    return web_wrap_attr(w->w, e, find_attr(w, e, w->a[0].s));
}

WEB_OP(NamedNodeMap, getNamedItemNS) {
    NEED_EL(e);
    return web_wrap_attr(w->w, e, el_attr_ns(e, ns_arg(&w->a[0]), atom(w->a[1].s)));
}

WEB_OP(NamedNodeMap, setNamedItem) {
    NEED_EL(e);
    return set_attr_node(w, e, w->a[0].p);
}

WEB_OP(NamedNodeMap, setNamedItemNS) {
    NEED_EL(e);
    return set_attr_node(w, e, w->a[0].p);
}

/**
 * Remove attribute a and return its Attr; throws a NotFoundError when a is NULL.
 * @param w (WCall*)
 * @param e (Element*)
 * @param a (Attr*)
 * @param name (Str)
 * @return (JSValue)
 */
static JSValue remove_named(WCall* w, Element* e, Attr* a, Str name) {
    if (!a)
        return web_fail(w, "NotFoundError", "No item with name '" STR_FMT "' was found.",
                        STR_ARG(name));
    JSValue v   = web_wrap_attr(w->w, e, a);
    AttrNode* x = (AttrNode*)web_unwrap_node(v);
    el_remove_attr_ns(e, x->ns_uri, x->local);
    return v;
}

WEB_OP(NamedNodeMap, removeNamedItem) {
    NEED_EL(e);
    return remove_named(w, e, find_attr(w, e, w->a[0].s), w->a[0].s);
}

WEB_OP(NamedNodeMap, removeNamedItemNS) {
    NEED_EL(e);
    return remove_named(w, e, el_attr_ns(e, ns_arg(&w->a[0]), atom(w->a[1].s)), w->a[1].s);
}

typedef struct Tokens {
    WebObj o;
    JSValue el;
    Atom attr;
    Str parsed;
    u64 version;
    VEC(Atom) t;
    bool valid;
} Tokens;

/**
 * Mark the element of a DOMTokenList.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void tokens_trace(JSTracer* t, void* p) { js_trace(t, ((Tokens*)p)->el); }

/**
 * Free the tokens and the text they were parsed from.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void tokens_finalize(JSRuntime* rt, void* p) {
    Tokens* t = p;
    vec_free(&t->t);
    free((char*)t->parsed.p);
}

/**
 * Return the element of a DOMTokenList.
 * @param t (Tokens*)
 * @return (Element*)
 */
static Element* tokens_el(Tokens* t) { return (Element*)web_unwrap_node(t->el); }

/**
 * The token set, parsed again when the attribute's text changed.
 * @param self (void*)
 * @return (Tokens*)
 */
static Tokens* tokens(void* self) {
    Tokens* t  = self;
    Element* e = tokens_el(t);
    Attr* a    = e ? el_attr_ns(e, 0, t->attr) : NULL;
    Str v      = a ? a->value : S("");
    if (t->valid && str_eq(v, t->parsed))
        return t;
    free((char*)t->parsed.p);
    t->parsed = (Str){str_dupz(v), v.n};
    t->valid  = true;
    t->t.n    = 0;
    Map seen  = {0};
    for (size_t i = 0; i < v.n;) {
        while (i < v.n && ch_ws((u8)v.p[i]))
            i++;
        size_t s = i;
        while (i < v.n && !ch_ws((u8)v.p[i]))
            i++;
        if (i == s)
            break;
        Str k = str_n(v.p + s, i - s);
        if (t->t.n < 8) {
            Atom x   = atom(k);
            bool dup = false;
            for (size_t j = 0; j < t->t.n; j++)
                dup |= t->t.p[j] == x;
            if (dup)
                continue;
            vec_push(&t->t, x);
            if (t->t.n == 8)
                for (size_t j = 0; j < 8; j++)
                    map_set(&seen, atom_str(t->t.p[j]), t);
            continue;
        }
        if (map_has(&seen, k))
            continue;
        map_set(&seen, k, t);
        vec_push(&t->t, atom(k));
    }
    map_free(&seen);
    return t;
}

/**
 * Return the number of tokens.
 * @param w (Web*)
 * @param self (void*)
 * @return (u32)
 */
static u32 tokens_length(Web* w, void* self) { return (u32)tokens(self)->t.n; }

/**
 * Return the i-th token, or JS_EMPTY past the end.
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue tokens_item(Web* w, void* self, u32 i) {
    Tokens* t = tokens(self);
    return i < t->t.n ? web_atom(w, t->t.p[i]) : JS_EMPTY;
}

static const WebLegacy tokens_legacy = {.length = tokens_length, .item = tokens_item};
WEB_CLASS(DOMTokenList, .trace = tokens_trace, .finalize = tokens_finalize,
          .legacy = &tokens_legacy);

/**
 * Create a DOMTokenList over an attribute of e.
 * @param w (Web*)
 * @param e (Element*)
 * @param attr (Atom)
 * @return (JSValue)
 */
JSValue web_token_list(Web* w, Element* e, Atom attr) {
    Tokens* t = web_obj_new(w, WI_DOMTokenList, sizeof *t);
    t->el     = web_wrap_node(w, &e->n);
    t->attr   = attr;
    return t->o.self;
}

#define TOK ((Tokens*)w->self)

/**
 * Check that a token is neither empty nor contains whitespace; false: threw.
 * @param w (WCall*)
 * @param s (Str)
 * @return (bool)
 */
static bool token_ok(WCall* w, Str s) {
    if (!s.n) {
        web_fail(w, "SyntaxError", "The token provided must not be empty.");
        return false;
    }
    for (size_t i = 0; i < s.n; i++)
        if (ch_ws((u8)s.p[i])) {
            web_fail(w, "InvalidCharacterError",
                     "The token provided ('" STR_FMT
                     "') contains HTML space characters, which are not valid in tokens.",
                     STR_ARG(s));
            return false;
        }
    return true;
}

/**
 * Write the token set back to the attribute (DOM "update steps").
 * @param w (WCall*)
 * @param t (Tokens*)
 * @return (void)
 */
static void tokens_update(WCall* w, Tokens* t) {
    Element* e = tokens_el(t);
    t->valid   = false;
    if (!e || (!t->t.n && !el_attr_ns(e, 0, t->attr)))
        return;
    Buf b = {0};
    buf_puts(&b, S(""));
    for (size_t i = 0; i < t->t.n; i++) {
        if (i)
            buf_putc(&b, ' ');
        buf_puts(&b, atom_str(t->t.p[i]));
    }
    el_set_ns(e, 0, t->attr, b.p ? buf_str(&b) : S(""));
    buf_free(&b);
}

/**
 * Return the index of a token, or -1.
 * @param t (const Tokens*)
 * @param a (Atom)
 * @return (ptrdiff_t)
 */
static ptrdiff_t token_at(const Tokens* t, Atom a) {
    for (size_t i = 0; i < t->t.n; i++)
        if (t->t.p[i] == a)
            return (ptrdiff_t)i;
    return -1;
}

WEB_GET(DOMTokenList, length) { return js_int((i32)tokens(TOK)->t.n); }

WEB_OP(DOMTokenList, item) {
    JSValue v = tokens_item(w->w, TOK, w->a[0].u);
    return v ? v : JS_NULL;
}

WEB_OP(DOMTokenList, contains) {
    Atom a = atom_find(w->a[0].s);
    return js_bool(a && token_at(tokens(TOK), a) >= 0);
}

WEB_OP(DOMTokenList, add) {
    for (int i = 0; i < w->argc; i++)
        if (!token_ok(w, w->a[i].s))
            return JS_EXCEPTION;
    Tokens* t = tokens(TOK);
    for (int i = 0; i < w->argc; i++) {
        Atom a = atom(w->a[i].s);
        if (token_at(t, a) < 0)
            vec_push(&t->t, a);
    }
    tokens_update(w, t);
    return JS_UNDEFINED;
}

WEB_OP(DOMTokenList, remove) {
    for (int i = 0; i < w->argc; i++)
        if (!token_ok(w, w->a[i].s))
            return JS_EXCEPTION;
    Tokens* t = tokens(TOK);
    for (int i = 0; i < w->argc; i++) {
        ptrdiff_t k = token_at(t, atom(w->a[i].s));
        if (k >= 0)
            vec_remove(&t->t, (size_t)k);
    }
    tokens_update(w, t);
    return JS_UNDEFINED;
}

WEB_OP(DOMTokenList, toggle) {
    if (!token_ok(w, w->a[0].s))
        return JS_EXCEPTION;
    Tokens* t   = tokens(TOK);
    Atom a      = atom(w->a[0].s);
    ptrdiff_t k = token_at(t, a);
    bool force  = w->a[1].has;
    if (k >= 0) {
        if (force && w->a[1].b)
            return JS_TRUE;
        vec_remove(&t->t, (size_t)k);
        tokens_update(w, t);
        return JS_FALSE;
    }
    if (force && !w->a[1].b)
        return JS_FALSE;
    vec_push(&t->t, a);
    tokens_update(w, t);
    return JS_TRUE;
}

WEB_OP(DOMTokenList, replace) {
    for (int i = 0; i < 2; i++)
        if (!w->a[i].s.n)
            return web_fail(w, "SyntaxError", "The token provided must not be empty.");
    for (int i = 0; i < 2; i++)
        if (!token_ok(w, w->a[i].s))
            return JS_EXCEPTION;
    Tokens* t = tokens(TOK);
    Atom from = atom(w->a[0].s), to = atom(w->a[1].s);
    ptrdiff_t k = token_at(t, from), o = token_at(t, to);
    if (k < 0)
        return JS_FALSE;
    if (o < 0 || o == k)
        t->t.p[k] = to;
    else if (o < k)
        vec_remove(&t->t, (size_t)k);
    else {
        t->t.p[k] = to;
        vec_remove(&t->t, (size_t)o);
    }
    tokens_update(w, t);
    return JS_TRUE;
}

WEB_OP(DOMTokenList, supports) {
    static const struct {
        const char *tag, *attr, *values;
    } known[] = {
        {"link", "rel",
         " alternate dns-prefetch expect icon manifest modulepreload next pingback preconnect "
         "prefetch preload search stylesheet "},
        {"a", "rel", " noreferrer noopener opener "},
        {"area", "rel", " noreferrer noopener opener "},
        {"form", "rel", " noreferrer noopener opener "},
        {"iframe", "sandbox",
         " allow-downloads allow-forms allow-modals allow-orientation-lock allow-pointer-lock "
         "allow-popups allow-popups-to-escape-sandbox allow-presentation allow-same-origin "
         "allow-scripts allow-top-navigation allow-top-navigation-by-user-activation "
         "allow-top-navigation-to-custom-protocols "},
        {"script", "blocking", " render "},
        {"style", "blocking", " render "},
        {"link", "blocking", " render "}};

    Element* e = tokens_el(TOK);
    if (e)
        for (size_t i = 0; i < ARRAY_LEN(known); i++)
            if (str_eq(atom_str(e->tag), str_c(known[i].tag)) &&
                str_eq(atom_str(TOK->attr), str_c(known[i].attr))) {
                Str t   = web_lower(w, w->a[0].s);
                Str pad = arena_printf(&w->ar, " " STR_FMT " ", STR_ARG(t));
                return js_bool(str_find_ch(t, ' ') < 0 &&
                               str_find(str_c(known[i].values), pad) >= 0);
            }
    return web_type_error(w, "DOMTokenList has no supported tokens.");
}

WEB_GET(DOMTokenList, value) {
    Element* e = tokens_el(TOK);
    Attr* a    = e ? el_attr_ns(e, 0, TOK->attr) : NULL;
    return web_str(w->w, a ? a->value : S(""));
}

WEB_SET(DOMTokenList, value) {
    Element* e = tokens_el(TOK);
    if (e)
        el_set_ns(e, 0, TOK->attr, w->a[0].s);
    return JS_UNDEFINED;
}

/**
 * Tell whether attachShadow() is allowed on an element of this name.
 * @param e (const Element*)
 * @return (bool)
 */
bool web_valid_shadow_host(const Element* e) {
    if (e->ns != NS_HTML)
        return false;
    static const u16 ok[] = {T_article, T_aside, T_blockquote, T_body, T_div,     T_footer,
                             T_h1,      T_h2,    T_h3,         T_h4,   T_h5,      T_h6,
                             T_header,  T_main,  T_nav,        T_p,    T_section, T_span};
    for (size_t i = 0; i < ARRAY_LEN(ok); i++)
        if (e->tag == ok[i])
            return true;
    return web_valid_custom_name(atom_str(e->tag));
}

WEB_OP(Element, attachShadow) {
    const WVal* d = w->a[0].dict;
    Element* e    = ELEM;
    if (!web_valid_shadow_host(e))
        return web_fail(w, "NotSupportedError", "This element does not support attachShadow");
    if (web_ce_disables(e, "shadow"))
        return web_fail(w, "NotSupportedError",
                        "attachShadow() is disabled by disabledFeatures static field.");
    bool closed   = d[WD_ShadowRootInit_mode].e == WE_ShadowRootMode_closed;
    ShadowRoot* s = (ShadowRoot*)e->shadow;
    if (s) {
        if (!s->declarative || s->closed != closed)
            return web_fail(
                w, "NotSupportedError",
                "Shadow root cannot be created on a host which already hosts a shadow tree.");
        s->declarative = false;
        web_replace_all(w->w, &s->n, NULL);
        return web_wrap_node(w->w, &s->n);
    }
    s                  = (ShadowRoot*)shadow_attach(e, closed);
    s->delegates_focus = d[WD_ShadowRootInit_delegatesFocus].b;
    s->serializable    = d[WD_ShadowRootInit_serializable].b;
    s->clonable        = d[WD_ShadowRootInit_clonable].b;
    s->manual_slots    = d[WD_ShadowRootInit_slotAssignment].e == WE_SlotAssignmentMode_manual;
    if (d[WD_ShadowRootInit_customElementRegistry].has)
        nodex(&s->n)->registry = js_is_object(d[WD_ShadowRootInit_customElementRegistry].v)
                                     ? d[WD_ShadowRootInit_customElementRegistry].v
                                     : JS_NULL;
    return web_wrap_node(w->w, &s->n);
}

WEB_GET(Element, shadowRoot) {
    ShadowRoot* s = (ShadowRoot*)ELEM->shadow;
    return s && !s->closed ? web_wrap_node(w->w, &s->n) : JS_NULL;
}

#define SHADOW ((ShadowRoot*)w->self)

WEB_GET(ShadowRoot, mode) { return web_str(w->w, SHADOW->closed ? S("closed") : S("open")); }

WEB_GET(ShadowRoot, delegatesFocus) { return js_bool(SHADOW->delegates_focus); }

WEB_GET(ShadowRoot, serializable) { return js_bool(SHADOW->serializable); }

WEB_GET(ShadowRoot, clonable) { return js_bool(SHADOW->clonable); }

WEB_GET(ShadowRoot, slotAssignment) {
    return web_str(w->w, SHADOW->manual_slots ? S("manual") : S("named"));
}

WEB_GET(ShadowRoot, host) { return web_wrap_node(w->w, &SHADOW->host->n); }

WEB_GET(Slottable, assignedSlot) {
    Element* s = slot_assigned(NODE);
    if (!s)
        return JS_NULL;
    Node* r = node_root(&s->n);
    return r->is_shadow_root && ((ShadowRoot*)r)->closed ? JS_NULL : web_wrap_node(w->w, &s->n);
}

typedef VEC(Node*) NodeVec;

/**
 * Append the flattened slottables of a slot: assigned nodes, or else its children.
 * @param slot (Element*)
 * @param out (NodeVec*)
 * @param depth (int)
 * @return (void)
 */
static void flatten(Element* slot, NodeVec* out, int depth) {
    Node* n       = slot_first(slot);
    bool fallback = !n;
    if (fallback)
        n = slot->n.first;
    for (; n; n = fallback ? n->next : slot_next(n)) {
        if (!is_el(n) && !is_text(n))
            continue;
        if (el_is(n, T_slot) && node_root(n)->is_shadow_root && depth < 512)
            flatten((Element*)n, out, depth + 1);
        else
            vec_push(out, n);
    }
}

/**
 * Return the assigned nodes of the slot `this` as an array, only elements on request.
 * @param w (WCall*)
 * @param elements (bool)
 * @return (JSValue)
 */
static JSValue assigned(WCall* w, bool elements) {
    NodeVec v = {0};
    if (w->a[0].dict[WD_AssignedNodesOptions_flatten].b) {
        if (node_root(NODE)->is_shadow_root)
            flatten(ELEM, &v, 0);
    } else
        for (Node* n = slot_first(ELEM); n; n = slot_next(n))
            vec_push(&v, n);
    JSValue out = js_array(w->cx, NULL, 0);
    for (size_t i = 0; i < v.n; i++)
        if (!elements || is_el(v.p[i]))
            js_array_push(w->cx, out, web_wrap_node(w->w, v.p[i]));
    vec_free(&v);
    return out;
}

WEB_OP(HTMLSlotElement, assignedNodes) { return assigned(w, false); }

WEB_OP(HTMLSlotElement, assignedElements) { return assigned(w, true); }

WEB_OP(HTMLSlotElement, assign) {
    Node** v = arena_array(&w->ar, Node*, w->argc + 1);
    size_t n = 0;
    for (int i = 0; i < w->argc; i++) {
        bool dup = false;
        for (size_t k = 0; k < n; k++)
            dup |= v[k] == w->a[i].p;
        if (!dup)
            v[n++] = w->a[i].p;
    }
    slot_assign(ELEM, v, n);
    return JS_UNDEFINED;
}
