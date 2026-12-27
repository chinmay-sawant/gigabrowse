#include "internal.h"

/**
 * Parse an integer by the HTML rules; false without digits, saturates beyond 2^40.
 * @param s (Str)
 * @param out (i64*)
 * @return (bool)
 */
bool web_parse_long(Str s, i64* out) {
    size_t i = 0;
    while (i < s.n && ch_ws(s.p[i]))
        i++;
    bool neg = i < s.n && s.p[i] == '-';
    if (i < s.n && (s.p[i] == '-' || s.p[i] == '+'))
        i++;
    if (i == s.n || !ch_digit(s.p[i]))
        return false;
    i64 v = 0;
    for (; i < s.n && ch_digit(s.p[i]); i++)
        if (v < (i64)1 << 40)
            v = v * 10 + (s.p[i] - '0');
    *out = neg ? -v : v;
    return true;
}

/**
 * Return the index of the first character from i on that is not a digit.
 * @param s (Str)
 * @param i (size_t)
 * @return (size_t)
 */
static size_t skip_digits(Str s, size_t i) {
    while (i < s.n && ch_digit(s.p[i]))
        i++;
    return i;
}

/**
 * Return where the number that starts at i ends ("rules for parsing floating-point numbers").
 * @param s (Str)
 * @param i (size_t)
 * @return (size_t) 0 = there is no number
 */
static size_t double_end(Str s, size_t i) {
    if (i < s.n && (s.p[i] == '-' || s.p[i] == '+'))
        i++;
    size_t from = i;
    i           = skip_digits(s, i);
    if (i + 1 < s.n && s.p[i] == '.' && (ch_digit(s.p[i + 1]) || i > from))
        i = skip_digits(s, i + 1);
    if (i == from)
        return 0;
    if (i < s.n && (s.p[i] == 'e' || s.p[i] == 'E')) {
        size_t e = i + 1;
        if (e < s.n && (s.p[e] == '-' || s.p[e] == '+'))
            e++;
        if (e < s.n && ch_digit(s.p[e]))
            i = skip_digits(s, e);
    }
    return i;
}

/**
 * Parse a floating-point number by the HTML rules; false without digits or if not finite.
 * @param s (Str)
 * @param out (f64*)
 * @return (bool)
 */
bool web_parse_double(Str s, f64* out) {
    size_t start = 0;
    while (start < s.n && ch_ws(s.p[start]))
        start++;
    size_t i = double_end(s, start);
    if (!i)
        return false;
    char tmp[64], *z = i - start < sizeof tmp ? tmp : xmalloc(i - start + 1);
    memcpy(z, s.p + start, i - start);
    z[i - start] = 0;
    f64 v        = strtod(z, NULL);
    if (z != tmp)
        free(z);
    if (!isfinite(v))
        return false;
    *out = v == 0 ? 0 : v;
    return true;
}

#define REFERRER                                                                                   \
    "no-referrer no-referrer-when-downgrade same-origin origin strict-origin "                     \
    "origin-when-cross-origin strict-origin-when-cross-origin unsafe-url"
#define ENCTYPES "application/x-www-form-urlencoded multipart/form-data text/plain"

static const struct Known {
    const char *iface, *attr, *values, *missing, *invalid;
} known[] = {
    {"HTMLElement", "dir", "ltr rtl auto", "", ""},
    {"HTMLElement", "enterkeyhint", "enter done go next previous search send", "", ""},
    {"HTMLElement", "inputmode", "none text tel url email numeric decimal search", "", ""},
    {NULL, "referrerpolicy", REFERRER, "", ""},
    {NULL, "crossorigin", "anonymous use-credentials", NULL, "anonymous"},
    {NULL, "loading", "lazy eager", "eager", "eager"},
    {NULL, "decoding", "sync async auto", "auto", "auto"},
    {NULL, "fetchpriority", "high low auto", "auto", "auto"},
    {"HTMLFormElement", "method", "get post dialog", "get", "get"},
    {"HTMLFormElement", "enctype", ENCTYPES, "application/x-www-form-urlencoded",
     "application/x-www-form-urlencoded"},
    {NULL, "formmethod", "get post dialog", "", "get"},
    {NULL, "formenctype", ENCTYPES, "", "application/x-www-form-urlencoded"},
    {NULL, "popovertargetaction", "toggle show hide", "toggle", "toggle"},
    {"HTMLInputElement", "type",
     "hidden text search tel url email password date month week time datetime-local number range "
     "color checkbox radio file submit image reset button",
     "text", "text"},
    {"HTMLTrackElement", "kind", "subtitles captions descriptions chapters metadata", "subtitles",
     "metadata"},
    {"HTMLTableCellElement", "scope", "row col rowgroup colgroup", "", ""},
    {"HTMLMediaElement", "preload", "none metadata auto =auto", "metadata", "metadata"},
    {"HTMLMarqueeElement", "behavior", "scroll slide alternate", "scroll", "scroll"},
    {"HTMLMarqueeElement", "direction", "left right up down", "left", "left"},
    {"HTMLTemplateElement", "shadowrootmode", "open closed", "", ""},
    {"HTMLLinkElement", "as",
     "audio document embed fetch font image manifest object report script sharedworker style track "
     "video worker xslt json",
     "", ""},
    {"Element", "aria-atomic", "true false =false", NULL, "false"},
    {"Element", "aria-autocomplete", "inline list both none", "none", "none"},
    {"Element", "aria-busy", "true false =false", "false", "false"},
    {"Element", "aria-checked", "true false mixed", NULL, NULL},
    {"Element", "aria-current", "page step location date time true false =false", "false", "true"},
    {"Element", "aria-disabled", "true false =false", "false", "false"},
    {"Element", "aria-expanded", "true false", NULL, NULL},
    {"Element", "aria-haspopup", "true false menu dialog listbox tree grid", NULL, "false"},
    {"Element", "aria-hidden", "true false =false", "false", "false"},
    {"Element", "aria-invalid", "true false spelling grammar =false", "false", "true"},
    {"Element", "aria-live", "polite assertive off", "off", "off"},
    {"Element", "aria-modal", "true false =false", "false", "false"},
    {"Element", "aria-multiline", "true false =false", "false", "false"},
    {"Element", "aria-multiselectable", "true false =false", "false", "false"},
    {"Element", "aria-orientation", "horizontal vertical", NULL, NULL},
    {"Element", "aria-pressed", "true false mixed", NULL, NULL},
    {"Element", "aria-readonly", "true false =false", "false", "false"},
    {"Element", "aria-required", "true false =false", "false", "false"},
    {"Element", "aria-selected", "true false", NULL, NULL},
    {"Element", "aria-sort", "ascending descending other none", "none", "none"},
};

/**
 * Return true if interface id is called name or inherits from the one that is.
 * @param id (WebIfaceId)
 * @param name (const char*)
 * @return (bool)
 */
static bool is_iface(WebIfaceId id, const char* name) {
    for (; id != WI_NONE; id = web_ifaces[id].parent)
        if (!strcmp(web_ifaces[id].name, name))
            return true;
    return false;
}

/**
 * Return the table row of an attribute limited to known values, NULL if it is not limited.
 * @param w (const WCall*)
 * @return (const struct Known*)
 */
static const struct Known* known_values(const WCall* w) {
    for (size_t i = 0; i < ARRAY_LEN(known); i++)
        if (!strcmp(known[i].attr, w->m->str) &&
            (!known[i].iface || !strcmp(known[i].iface, w->iface->name) ||
             is_iface((WebIfaceId)(w->iface - web_ifaces), known[i].iface)))
            return &known[i];
    return NULL;
}

/**
 * Return the canonical keyword for v, or the defaults of k for a missing or invalid value.
 * @param w (WCall*)
 * @param k (const struct Known*)
 * @param v (Str)
 * @return (JSValue)
 */
static JSValue limit(WCall* w, const struct Known* k, Str v) {
    if (!v.p)
        return k->missing ? web_str(w->w, str_c(k->missing)) : JS_NULL;
    for (const char* p = k->values; *p;) {
        size_t n       = strcspn(p, " ");
        const char* eq = memchr(p, '=', n);
        Str key = {p, eq ? (size_t)(eq - p) : n}, val = eq ? str_n(eq + 1, n - key.n - 1) : key;
        if (str_ieq(key, v))
            return web_str(w->w, val);
        p += n;
        while (*p == ' ')
            p++;
    }
    return k->invalid ? web_str(w->w, str_c(k->invalid)) : JS_NULL;
}

/**
 * Return the web_same key under which the element(s) of a reflected attribute are kept.
 * @param attr (Atom)
 * @param which (int)
 * @return (const void*)
 */
static const void* slot_key(Atom attr, int which) {
    return (const void*)(uintptr_t)((u64)attr * 4 + 1 + (u64)which);
}

enum { EXPLICIT, CACHED };

/**
 * Return the first element with this id in the tree of root, or NULL.
 * @param root (Node*)
 * @param id (Str)
 * @return (Element*)
 */
static Element* by_id(Node* root, Str id) {
    Atom a = id.n ? atom_find(id) : 0;
    if (!a)
        return NULL;
    if (root->type == NODE_DOCUMENT)
        return doc_by_id((Document*)root, a);
    for (Node* n = root; n; n = node_next(n, root))
        if (is_el(n) && ((Element*)n)->id == a)
            return (Element*)n;
    return NULL;
}

/**
 * Return true if target is a descendant of one of the shadow-including ancestors of e.
 * @param e (Element*)
 * @param target (Node*)
 * @return (bool)
 */
static bool in_scope(Element* e, Node* target) {
    Node* r = node_root(target);
    for (Node* at = node_root(&e->n); at;
         at       = at->is_shadow_root ? node_root(&((ShadowRoot*)at)->host->n) : NULL)
        if (at == r)
            return true;
    return false;
}

/**
 * Return the wrapper of e, or null if e is not of the interface that the attribute wants.
 * @param w (WCall*)
 * @param e (Element*)
 * @return (JSValue)
 */
static JSValue fits(WCall* w, Element* e) {
    const WebType* t = w->m->type;
    if (t->kind == WT_IFACE && t->ref != WI_NONE && !web_is_a(web_node_iface(&e->n), t->ref))
        return JS_NULL;
    return web_wrap_node(w->w, &e->n);
}

/**
 * Get the attr-associated element: the one set from script if in scope, else the one by ID.
 * @param w (WCall*)
 * @param e (Element*)
 * @param attr (Atom)
 * @return (JSValue)
 */
static JSValue get_element(WCall* w, Element* e, Atom attr) {
    JSValue ex = *web_same(w->w, e, WI_Element, slot_key(attr, EXPLICIT));
    if (ex) {
        Node* t = web_unwrap_node(ex);
        return t && in_scope(e, t) ? ex : JS_NULL;
    }
    Str id     = el_get(e, attr);
    Element* t = by_id(node_root(&e->n), id);
    return t ? fits(w, t) : JS_NULL;
}

/**
 * Get the attr-associated elements as a frozen array, the same one while nothing changed.
 * @param w (WCall*)
 * @param e (Element*)
 * @param attr (Atom)
 * @return (JSValue)
 */
static JSValue get_elements(WCall* w, Element* e, Atom attr) {
    JSContext* cx = w->cx;
    JSValue ex    = *web_same(w->w, e, WI_Element, slot_key(attr, EXPLICIT)),
            now   = js_array(cx, NULL, 0);
    Str ids       = el_get(e, attr);
    if (ex) {
        for (i64 i = 0, n = js_length(cx, ex); i < n; i++) {
            JSValue v = js_get_index(cx, ex, (u32)i);
            Node* t   = web_unwrap_node(v);
            if (t && in_scope(e, t))
                js_array_push(cx, now, v);
        }
    } else if (!ids.p)
        return JS_NULL;
    else
        for (size_t i = 0; i < ids.n;) {
            while (i < ids.n && ch_ws(ids.p[i]))
                i++;
            size_t s = i;
            while (i < ids.n && !ch_ws(ids.p[i]))
                i++;
            Element* t = i > s ? by_id(node_root(&e->n), str_sub(ids, s, i)) : NULL;
            if (t)
                js_array_push(cx, now, web_wrap_node(w->w, &t->n));
        }
    JSValue old = *web_same(w->w, e, WI_Element, slot_key(attr, CACHED));
    if (old) {
        i64 n = js_length(cx, now), k = 0;
        if (js_length(cx, old) == n)
            while (k < n && js_get_index(cx, old, (u32)k) == js_get_index(cx, now, (u32)k))
                k++;
        else
            k = -1;
        if (k == n)
            return old;
    }
    now                                                           = web_frozen(w->w, now);
    return *web_same(w->w, e, WI_Element, slot_key(attr, CACHED)) = now;
}

/**
 * The content attribute was written: that wins over an element set from script.
 * @param w (Web*)
 * @param e (Element*)
 * @param attr (Atom)
 * @return (void)
 */
void web_reflect_attr_changed(Web* w, Element* e, Atom attr) {
    NodeX* x = nodex_get(&e->n);
    if (x)
        for (size_t i = 0; i < x->same.n; i++)
            if (x->same.p[i].key == slot_key(attr, EXPLICIT))
                x->same.p[i].v = 0;
}

/**
 * Set the attr-associated element or elements from argument 0; null removes the attribute.
 * @param w (WCall*)
 * @param e (Element*)
 * @param attr (Atom)
 * @return (JSValue)
 */
static JSValue set_elements(WCall* w, Element* e, Atom attr) {
    const WVal* a = &w->a[0];
    if (a->kind == WT_UNDEF) {
        el_remove_attr(e, attr);
        web_reflect_attr_changed(w->w, e, attr);
        return JS_UNDEFINED;
    }
    JSValue v = a->v;
    if (w->m->rk == WR_ELEMENTS) {
        v = js_array(w->cx, NULL, 0);
        for (u32 i = 0; i < a->seq.n; i++)
            js_array_push(w->cx, v, a->seq.v[i].v);
    }
    el_set(e, attr, S(""));
    *web_same(w->w, e, WI_Element, slot_key(attr, EXPLICIT)) = v;
    return JS_UNDEFINED;
}

/**
 * Return the value stored for an ARIA attribute of ElementInternals, null if it was never set.
 * @param w (WCall*)
 * @param attr (Atom)
 * @return (JSValue)
 */
static JSValue internals_get(WCall* w, Atom attr) {
    JSValue v = *web_same(w->w, w->self, WI_ElementInternals, slot_key(attr, EXPLICIT));
    return v ? v : JS_NULL;
}

/**
 * Return the value of an unsigned long attribute that is missing or invalid.
 * @param m (const WebMember*)
 * @return (f64)
 */
static f64 ulong_default(const WebMember* m) {
    if (m->rflags & WRF_RANGE)
        return m->num3;
    if (m->rflags & WRF_DEFAULT)
        return m->num;
    return m->rflags & (WRF_POSITIVE | WRF_FALLBACK) ? 1 : 0;
}

/**
 * Get an attribute that reflects a number (WR_LONG, WR_ULONG or WR_DOUBLE).
 * @param m (const WebMember*)
 * @param a (const Attr*) NULL = missing
 * @return (f64)
 */
static f64 get_number(const WebMember* m, const Attr* a) {
    i64 n = 0;
    f64 d;
    if (m->rk == WR_DOUBLE) {
        if (a && web_parse_double(a->value, &d) && !(m->rflags & WRF_POSITIVE && d <= 0))
            return d;
        return m->rflags & WRF_DEFAULT ? m->num : 0;
    }
    bool ok = a && web_parse_long(a->value, &n);
    if (m->rk == WR_LONG) {
        if (ok && n >= INT32_MIN && n <= INT32_MAX && !(m->rflags & WRF_NONNEG && n < 0))
            return (f64)n;
        return m->rflags & WRF_DEFAULT ? m->num : m->rflags & WRF_NONNEG ? -1 : 0;
    }
    if (!ok || n < 0)
        return ulong_default(m);
    if (m->rflags & WRF_RANGE)
        return CLAMP((f64)n, m->num, m->num2);
    bool bad = n > INT32_MAX || (m->rflags & (WRF_POSITIVE | WRF_FALLBACK) && !n);
    return bad ? ulong_default(m) : (f64)n;
}

/**
 * Get an attribute that reflects a URL: its value resolved against the document.
 * @param w (Web*)
 * @param e (Element*)
 * @param a (const Attr*) NULL = missing
 * @return (JSValue)
 */
static JSValue get_url(Web* w, Element* e, const Attr* a) {
    if (!a)
        return web_str(w, S(""));
    Buf b = {0};
    web_resolve_url(e->n.doc, a->value, &b);
    JSValue r = web_str(w, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    return r;
}

/**
 * Get the IDL attribute w->m that reflects a content attribute, by its kind and limits.
 * @param w (WCall*)
 * @return (JSValue)
 */
JSValue web_reflect_get(WCall* w) {
    Atom attr = atom(str_c(w->m->str));
    if (web_iface_of(w->this_val) == WI_ElementInternals)
        return internals_get(w, attr);
    Element* e         = ELEM;
    const WebMember* m = w->m;
    Attr* a            = el_attr_ns(e, 0, attr);
    switch (m->rk) {
    case WR_STR:
    case WR_NSTR: {
        const struct Known* k = known_values(w);
        if (k)
            return limit(w, k, a ? a->value : (Str){0});
        return a ? web_str(w->w, a->value) : m->rk == WR_NSTR ? JS_NULL : web_str(w->w, S(""));
    }
    case WR_URL:
        return get_url(w->w, e, a);
    case WR_BOOL:
        return js_bool(a);
    case WR_LONG:
    case WR_ULONG:
    case WR_DOUBLE:
        return js_number(get_number(m, a));
    case WR_TOKENS:
        return web_token_list(w->w, e, attr);
    case WR_ELEMENT:
        return get_element(w, e, attr);
    case WR_ELEMENTS:
        return get_elements(w, e, attr);
    }
    return JS_UNDEFINED;
}

/**
 * Set the content attribute to the JavaScript string form of v.
 * @param w (WCall*)
 * @param attr (Atom)
 * @param v (f64)
 * @return (void)
 */
static void set_number(WCall* w, Atom attr, f64 v) {
    JSValue s = js_to_string(w->cx, js_number(v));
    Buf b     = {0};
    buf_puts(&b, js_str_atomic(w->cx, s));
    el_set_ns(ELEM, 0, attr, buf_str(&b));
    buf_free(&b);
}

/**
 * Set a reflecting attribute of ElementInternals: the value is kept on the object.
 * @param w (WCall*)
 * @param attr (Atom)
 * @return (void)
 */
static void internals_set(WCall* w, Atom attr) {
    const WVal* a = &w->a[0];
    JSValue v     = a->kind == WT_UNDEF       ? 0
                    : w->m->rk == WR_ELEMENTS ? web_frozen(w->w, web_js(w->w, a, w->m->type))
                    : w->m->rk == WR_NSTR     ? web_str(w->w, a->s)
                                              : a->v;
    *web_same(w->w, w->self, WI_ElementInternals, slot_key(attr, EXPLICIT)) = v;
}

/**
 * Set an attribute that reflects an unsigned long.
 * @param w (WCall*)
 * @param attr (Atom)
 * @return (JSValue)
 */
static JSValue set_ulong(WCall* w, Atom attr) {
    const WebMember* m = w->m;
    u32 u              = w->a[0].u;
    if (m->rflags & WRF_POSITIVE && !u)
        return web_fail(w, "IndexSizeError", "The value provided is 0, which is an invalid value.");
    set_number(w, attr, u > INT32_MAX || (m->rflags & WRF_FALLBACK && !u) ? ulong_default(m) : u);
    return JS_UNDEFINED;
}

/**
 * Set the content attribute that w->m reflects; throws IndexSizeError outside its limits.
 * @param w (WCall*)
 * @return (JSValue)
 */
JSValue web_reflect_set(WCall* w) {
    Atom attr          = atom(str_c(w->m->str));
    const WVal* a      = &w->a[0];
    const WebMember* m = w->m;
    if (web_iface_of(w->this_val) == WI_ElementInternals) {
        internals_set(w, attr);
        return JS_UNDEFINED;
    }
    Element* e = ELEM;
    switch (m->rk) {
    case WR_NSTR:
        if (a->kind == WT_UNDEF) {
            el_remove_attr_ns(e, 0, attr);
            break;
        }
    case WR_STR:
    case WR_URL:
        el_set_ns(e, 0, attr, a->s);
        break;
    case WR_BOOL:
        if (a->b)
            el_set_ns(e, 0, attr, S(""));
        else
            el_remove_attr_ns(e, 0, attr);
        break;
    case WR_LONG:
        if (m->rflags & WRF_NONNEG && a->i < 0)
            return web_fail(w, "IndexSizeError", "The value provided (%d) is negative.", a->i);
        set_number(w, attr, a->i);
        break;
    case WR_ULONG:
        return set_ulong(w, attr);
    case WR_DOUBLE:
        if (!(m->rflags & WRF_POSITIVE && a->d <= 0))
            set_number(w, attr, a->d);
        break;
    case WR_ELEMENT:
    case WR_ELEMENTS:
        return set_elements(w, e, attr);
    }
    return JS_UNDEFINED;
}
