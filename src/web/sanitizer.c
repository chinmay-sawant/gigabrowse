#include "event.h"

typedef struct SName {
    Atom name, ns;
} SName;

typedef VEC(SName) SNames;

typedef struct SElem {
    SName n;
    bool has_attrs, has_removed;
    SNames attrs, removed;
} SElem;

typedef VEC(SElem) SElems;

typedef struct Config {
    bool has_elements, has_remove_elements, has_pis, has_remove_pis, has_attributes,
        has_remove_attributes, has_data;
    bool comments, data, js_urls;
    SElems elements;
    SNames remove_elements, replace, pis, remove_pis, attributes, remove_attributes;
} Config;

/**
 * Return true if two qualified names are equal.
 * @param a (SName)
 * @param b (SName)
 * @return (bool)
 */
static bool same(SName a, SName b) { return a.name == b.name && a.ns == b.ns; }

/**
 * Return the index of n in the list, or -1.
 * @param l (const SNames*)
 * @param n (SName)
 * @return (ptrdiff_t)
 */
static ptrdiff_t find(const SNames* l, SName n) {
    for (size_t i = 0; i < l->n; i++)
        if (same(l->p[i], n))
            return (ptrdiff_t)i;
    return -1;
}

/**
 * Return true if the list has n.
 * @param l (const SNames*)
 * @param n (SName)
 * @return (bool)
 */
static bool in(const SNames* l, SName n) { return find(l, n) >= 0; }

/**
 * Remove every n from the list; false if there was none.
 * @param l (SNames*)
 * @param n (SName)
 * @return (bool)
 */
static bool drop(SNames* l, SName n) {
    bool any = false;
    for (ptrdiff_t i; (i = find(l, n)) >= 0; any = true)
        vec_remove(l, (size_t)i);
    return any;
}

/**
 * Return true for a data-* attribute name without a namespace.
 * @param n (SName)
 * @return (bool)
 */
static bool is_data(SName n) { return !n.ns && str_starts(atom_str(n.name), S("data-")); }

/**
 * Remove the data-* names from the list; false if there were none.
 * @param l (SNames*)
 * @return (bool)
 */
static bool drop_data(SNames* l) {
    size_t k = 0, n = l->n;
    for (size_t i = 0; i < n; i++)
        if (!is_data(l->p[i]))
            l->p[k++] = l->p[i];
    l->n = k;
    return k < n;
}

/**
 * Return true if the list has a data-* name.
 * @param l (const SNames*)
 * @return (bool)
 */
static bool has_data_name(const SNames* l) {
    for (size_t i = 0; i < l->n; i++)
        if (is_data(l->p[i]))
            return true;
    return false;
}

/**
 * Remove duplicates from the list; the first of each stays in place.
 * @param l (SNames*)
 * @return (void)
 */
static void unique(SNames* l) {
    size_t k = 0;
    for (size_t i = 0; i < l->n; i++) {
        SName n  = l->p[i];
        size_t j = 0;
        while (j < k && !same(l->p[j], n))
            j++;
        if (j == k)
            l->p[k++] = n;
    }
    l->n = k;
}

/**
 * Return true if the list has a duplicate.
 * @param l (const SNames*)
 * @return (bool)
 */
static bool repeats(const SNames* l) {
    for (size_t i = 0; i < l->n; i++)
        for (size_t j = 0; j < i; j++)
            if (same(l->p[i], l->p[j]))
                return true;
    return false;
}

/**
 * Return true if two lists share a name.
 * @param a (const SNames*)
 * @param b (const SNames*)
 * @return (bool)
 */
static bool overlap(const SNames* a, const SNames* b) {
    for (size_t i = 0; i < a->n; i++)
        if (in(b, a->p[i]))
            return true;
    return false;
}

/**
 * Return the allowed element with this name, borrowed from c, or NULL.
 * @param c (const Config*)
 * @param n (SName)
 * @return (SElem*)
 */
static SElem* elem(const Config* c, SName n) {
    for (size_t i = 0; i < c->elements.n; i++)
        if (same(c->elements.p[i].n, n))
            return &c->elements.p[i];
    return NULL;
}

/**
 * Free the attribute lists of e.
 * @param e (SElem*)
 * @return (void)
 */
static void elem_free(SElem* e) {
    vec_free(&e->attrs);
    vec_free(&e->removed);
}

/**
 * Remove an element from the allowed ones; false if it was not there.
 * @param c (Config*)
 * @param n (SName)
 * @return (bool)
 */
static bool drop_elem(Config* c, SName n) {
    SElem* e = elem(c, n);
    if (!e)
        return false;
    elem_free(e);
    vec_remove(&c->elements, (size_t)(e - c->elements.p));
    return true;
}

/**
 * Free all lists of a configuration and reset it to empty.
 * @param c (Config*)
 * @return (void)
 */
static void config_free(Config* c) {
    for (size_t i = 0; i < c->elements.n; i++)
        elem_free(&c->elements.p[i]);
    vec_free(&c->elements);
    vec_free(&c->remove_elements);
    vec_free(&c->replace);
    vec_free(&c->pis);
    vec_free(&c->remove_pis);
    vec_free(&c->attributes);
    vec_free(&c->remove_attributes);
    *c = (Config){0};
}

/**
 * Return the atom of the URI of a namespace, 0 if it has none.
 * @param n (Namespace)
 * @return (Atom)
 */
static Atom ns_atom(Namespace n) {
    Str s = ns_uri(n);
    return s.n ? atom(s) : 0;
}

static const char* const safe_html[] = {"html",
                                        "head",
                                        "title",
                                        "body",
                                        "article",
                                        "section",
                                        "nav",
                                        "aside",
                                        "h1",
                                        "h2",
                                        "h3",
                                        "h4",
                                        "h5",
                                        "h6",
                                        "hgroup",
                                        "header",
                                        "footer",
                                        "address",
                                        "p",
                                        "hr",
                                        "pre",
                                        "blockquote cite",
                                        "ol reversed start type",
                                        "ul",
                                        "menu",
                                        "li value",
                                        "dl",
                                        "dt",
                                        "dd",
                                        "figure",
                                        "figcaption",
                                        "main",
                                        "search",
                                        "div",
                                        "a href hreflang type",
                                        "em",
                                        "strong",
                                        "small",
                                        "s",
                                        "cite",
                                        "q",
                                        "dfn title",
                                        "abbr title",
                                        "ruby",
                                        "rt",
                                        "rp",
                                        "data value",
                                        "time datetime",
                                        "code",
                                        "var",
                                        "samp",
                                        "kbd",
                                        "sub",
                                        "sup",
                                        "i",
                                        "b",
                                        "u",
                                        "mark",
                                        "bdi dir",
                                        "bdo dir",
                                        "span",
                                        "br",
                                        "wbr",
                                        "ins cite datetime",
                                        "del cite datetime",
                                        "table",
                                        "caption",
                                        "colgroup span",
                                        "col span",
                                        "tbody",
                                        "thead",
                                        "tfoot",
                                        "tr",
                                        "td colspan headers rowspan",
                                        "th abbr colspan headers rowspan scope"};
static const char* const safe_math[] = {"math",
                                        "merror",
                                        "mfrac",
                                        "mi",
                                        "mmultiscripts",
                                        "mn",
                                        ("mo fence form largeop lspace maxsize minsize "
                                         "movablelimits rspace separator stretchy symmetric"),
                                        "mover accent",
                                        "mpadded depth height lspace voffset width",
                                        "mphantom",
                                        "mprescripts",
                                        "mroot",
                                        "mrow",
                                        "ms",
                                        "mspace depth height width",
                                        "msqrt",
                                        "mstyle",
                                        "msub",
                                        "msubsup",
                                        "msup",
                                        "mtable",
                                        "mtd columnspan rowspan",
                                        "mtext",
                                        "mtr",
                                        "munder accentunder",
                                        "munderover accent accentunder",
                                        "semantics"};
static const char* const safe_svg[]  = {
    "svg height viewBox width x y",
    "circle cx cy pathLength r",
    "defs",
    "desc",
    "ellipse cx cy pathLength rx ry",
    "foreignObject height width x y",
    "g",
    "line pathLength x1 x2 y1 y2",
    "marker markerHeight markerUnits markerWidth orient preserveAspectRatio refX refY viewBox",
    "metadata",
    "path d pathLength",
    "polygon pathLength points",
    "polyline pathLength points",
    "rect height pathLength rx ry width x y",
    "text dx dy lengthAdjust rotate textLength x y",
    "textPath lengthAdjust method path side spacing startOffset textLength",
    "title",
    "tspan dx dy lengthAdjust rotate textLength x y"};
static const char safe_attributes[] =
    "alignment-baseline baseline-shift clip-path clip-rule color color-interpolation cursor dir "
    "direction display displaystyle dominant-baseline fill fill-opacity fill-rule font-family "
    "font-size font-size-adjust font-stretch font-style font-variant font-weight lang "
    "letter-spacing marker-end marker-mid marker-start mathbackground mathcolor mathsize opacity "
    "paint-order pointer-events scriptlevel "
    "shape-rendering stop-color stop-opacity stroke stroke-dasharray stroke-dashoffset "
    "stroke-linecap stroke-linejoin stroke-miterlimit stroke-opacity stroke-width text-anchor "
    "text-decoration text-overflow "
    "text-rendering title transform transform-origin unicode-bidi vector-effect visibility "
    "white-space word-spacing writing-mode";

/**
 * Cut the first word off *s, up to a space, and return it.
 * @param s (Str*)
 * @return (Str)
 */
static Str word(Str* s) {
    ptrdiff_t i = str_find_ch(*s, ' ');
    Str w       = i < 0 ? *s : str_sub(*s, 0, (size_t)i);
    *s          = i < 0 ? (Str){0} : str_sub(*s, (size_t)i + 1, s->n);
    return w;
}

/**
 * Append the space-separated words of s to out as names without a namespace.
 * @param out (SNames*)
 * @param s (Str)
 * @return (void)
 */
static void words(SNames* out, Str s) {
    while (s.n)
        vec_push(out, (SName){atom(word(&s)), 0});
}

/**
 * Allow the elements of a table whose rows are a name followed by its own attributes.
 * @param c (Config*)
 * @param list (const char* const*)
 * @param n (size_t)
 * @param ns (Namespace)
 * @return (void)
 */
static void allow_all(Config* c, const char* const* list, size_t n, Namespace ns) {
    for (size_t i = 0; i < n; i++) {
        Str s   = str_c(list[i]);
        SElem e = {.has_attrs = true};
        e.n     = (SName){atom(word(&s)), ns_atom(ns)};
        words(&e.attrs, s);
        vec_push(&c->elements, e);
    }
}

/**
 * Build the built-in safe default configuration; the caller frees it with config_free.
 * @return (Config)
 */
static Config default_config(void) {
    Config c = {.has_elements = true, .has_pis = true, .has_attributes = true, .has_data = true};
    allow_all(&c, safe_html, ARRAY_LEN(safe_html), NS_HTML);
    allow_all(&c, safe_math, ARRAY_LEN(safe_math), NS_MATHML);
    allow_all(&c, safe_svg, ARRAY_LEN(safe_svg), NS_SVG);
    words(&c.attributes, str_c(safe_attributes));
    return c;
}

static const struct {
    u8 ns;
    const char* name;
} unsafe_elements[] = {{NS_HTML, "embed"},  {NS_HTML, "frame"},  {NS_HTML, "iframe"},
                       {NS_HTML, "object"}, {NS_HTML, "script"}, {NS_SVG, "script"},
                       {NS_SVG, "use"}};

/**
 * Return true if the safe methods must remove this element whatever the configuration says.
 * @param n (SName)
 * @return (bool)
 */
static bool unsafe_element(SName n) {
    for (size_t i = 0; i < ARRAY_LEN(unsafe_elements); i++)
        if (n.ns == ns_atom(unsafe_elements[i].ns) &&
            str_eq(atom_str(n.name), str_c(unsafe_elements[i].name)))
            return true;
    return false;
}

/**
 * Every on* attribute that is a handler anywhere.
 * @param n (SName)
 * @return (bool)
 */
static bool unsafe_attribute(SName n) {
    return !n.ns && str_starts(atom_str(n.name), S("on")) && web_handler_known(atom_str(n.name));
}

/**
 * Read a name given as a string or as a {name, namespace} dictionary; dflt is for strings.
 * @param v (const WVal*)
 * @param name (int)
 * @param ns (int)
 * @param dflt (Namespace)
 * @return (SName)
 */
static SName named(const WVal* v, int name, int ns, Namespace dflt) {
    if (v->kind != WT_DICT)
        return (SName){atom(v->s), ns_atom(dflt)};
    const WVal* d = v->dict;
    return (SName){atom(d[name].s),
                   ns < 0 || d[ns].kind == WT_UNDEF || !d[ns].s.n ? 0 : atom(d[ns].s)};
}

/**
 * Append the sequence v to out and set *has; a missing member changes nothing.
 * @param v (const WVal*)
 * @param has (bool*)
 * @param out (SNames*)
 * @param name (int)
 * @param ns (int)
 * @param dflt (Namespace)
 * @return (void)
 */
static void read_names(const WVal* v, bool* has, SNames* out, int name, int ns, Namespace dflt) {
    if (!v->has)
        return;
    *has = true;
    for (u32 i = 0; i < v->seq.n; i++)
        vec_push(out, named(&v->seq.v[i], name, ns, dflt));
}

#define ATTR_NAME                                                                                  \
    WD_SanitizerAttributeNamespace_name, WD_SanitizerAttributeNamespace_namespace, NS_NONE
#define ELEM_NAME WD_SanitizerElementNamespace_name, WD_SanitizerElementNamespace_namespace, NS_HTML
#define PI_TARGET WD_SanitizerProcessingInstruction_target, -1, NS_NONE

/**
 * Read an allowed element, with its attribute lists if it is a dictionary; caller frees it.
 * @param v (const WVal*)
 * @return (SElem)
 */
static SElem read_elem(const WVal* v) {
    SElem e = {.n = named(v, WD_SanitizerElementNamespaceWithAttributes_name,
                          WD_SanitizerElementNamespaceWithAttributes_namespace, NS_HTML)};
    if (v->kind == WT_DICT) {
        read_names(&v->dict[WD_SanitizerElementNamespaceWithAttributes_attributes], &e.has_attrs,
                   &e.attrs, ATTR_NAME);
        read_names(&v->dict[WD_SanitizerElementNamespaceWithAttributes_removeAttributes],
                   &e.has_removed, &e.removed, ATTR_NAME);
    }
    return e;
}

/**
 * Return what is wrong with the lists of one allowed element, or NULL.
 * @param c (const Config*)
 * @param e (const SElem*)
 * @return (const char*)
 */
static const char* invalid_elem(const Config* c, const SElem* e) {
    if (elem(c, e->n) != e)
        return "'elements' names an element twice";
    if (in(&c->replace, e->n))
        return "an element is in both 'elements' and 'replaceWithChildrenElements'";
    if (repeats(&e->attrs) || repeats(&e->removed))
        return "an element's list names an attribute twice";
    if (!c->has_attributes) {
        if (e->has_attrs && e->has_removed)
            return "an element has both 'attributes' and 'removeAttributes'";
        if (overlap(&e->attrs, &c->remove_attributes) ||
            overlap(&e->removed, &c->remove_attributes))
            return "an element's list names an attribute that 'removeAttributes' already removes";
        return NULL;
    }
    if (overlap(&e->attrs, &c->attributes))
        return "an element allows an attribute that 'attributes' already allows";
    for (size_t i = 0; i < e->removed.n; i++)
        if (!in(&c->attributes, e->removed.p[i]))
            return "an element removes an attribute that is not in 'attributes'";
    if (c->data && has_data_name(&e->attrs))
        return "an element allows data attributes that 'dataAttributes' already allows";
    return NULL;
}

/**
 * Return true if one of the global lists has a duplicate.
 * @param c (const Config*)
 * @return (bool)
 */
static bool any_repeats(const Config* c) {
    return repeats(&c->remove_elements) || repeats(&c->replace) || repeats(&c->attributes) ||
           repeats(&c->remove_attributes) || repeats(&c->pis) || repeats(&c->remove_pis);
}

/**
 * Return what makes the configuration invalid ("valid" of the Sanitizer API), or NULL.
 * @param c (const Config*)
 * @return (const char*)
 */
static const char* invalid(const Config* c) {
    if (c->has_elements && c->has_remove_elements)
        return "'elements' and 'removeElements' cannot both be given";
    if (c->has_attributes && c->has_remove_attributes)
        return "'attributes' and 'removeAttributes' cannot both be given";
    if (c->has_pis && c->has_remove_pis)
        return "'processingInstructions' and 'removeProcessingInstructions' cannot both be given";
    if (any_repeats(c))
        return "a list names something twice";
    if (overlap(&c->replace, &c->remove_elements))
        return "an element is in both 'replaceWithChildrenElements' and 'removeElements'";
    if (in(&c->replace, (SName){T_html, ns_atom(NS_HTML)}))
        return "'replaceWithChildrenElements' cannot contain the html element";
    if (!c->has_attributes && c->has_data)
        return "'dataAttributes' needs 'attributes'";
    if (c->has_attributes && c->data && has_data_name(&c->attributes))
        return "'attributes' names data attributes that 'dataAttributes' already allows";
    const char* bad = NULL;
    for (size_t i = 0; i < c->elements.n && !bad; i++)
        bad = invalid_elem(c, &c->elements.p[i]);
    return bad;
}

/**
 * open: what the configuration does not mention - comments, processing instructions, data
 * attributes - is let through.
 * @param w (WCall*)
 * @param d (const WVal*)
 * @param open (bool)
 * @param c (Config*)
 * @return (bool)
 */
static bool read_config(WCall* w, const WVal* d, bool open, Config* c) {
    *c              = (Config){0};
    const WVal* els = &d[WD_SanitizerConfig_elements];
    if (els->has) {
        c->has_elements = true;
        for (u32 i = 0; i < els->seq.n; i++)
            vec_push(&c->elements, read_elem(&els->seq.v[i]));
    }
    bool replaces;
    read_names(&d[WD_SanitizerConfig_removeElements], &c->has_remove_elements, &c->remove_elements,
               ELEM_NAME);
    read_names(&d[WD_SanitizerConfig_replaceWithChildrenElements], &replaces, &c->replace,
               ELEM_NAME);
    read_names(&d[WD_SanitizerConfig_processingInstructions], &c->has_pis, &c->pis, PI_TARGET);
    read_names(&d[WD_SanitizerConfig_removeProcessingInstructions], &c->has_remove_pis,
               &c->remove_pis, PI_TARGET);
    read_names(&d[WD_SanitizerConfig_attributes], &c->has_attributes, &c->attributes, ATTR_NAME);
    read_names(&d[WD_SanitizerConfig_removeAttributes], &c->has_remove_attributes,
               &c->remove_attributes, ATTR_NAME);
    const WVal *com  = &d[WD_SanitizerConfig_comments],
               *data = &d[WD_SanitizerConfig_dataAttributes],
               *js   = &d[WD_SanitizerConfig_javascriptURLs];
    c->comments      = com->has ? com->b : open;
    c->js_urls       = js->has ? js->b : open;
    c->has_data      = data->has;
    c->data          = data->has && data->b;
    if (!c->has_elements && !c->has_remove_elements)
        c->has_remove_elements = true;
    if (!c->has_pis && !c->has_remove_pis)
        *(open ? &c->has_remove_pis : &c->has_pis) = true;
    if (!c->has_attributes && !c->has_remove_attributes)
        c->has_remove_attributes = true;
    if (c->has_attributes && !data->has) {
        c->has_data = true;
        c->data     = open;
    }
    const char* bad = invalid(c);
    if (!bad)
        return true;
    config_free(c);
    web_type_error(w, "Invalid sanitizer configuration: %s.", bad);
    return false;
}

typedef struct San {
    WebObj o;
    Config c;
} San;

/**
 * Free the configuration of a dead Sanitizer.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void san_free(JSRuntime* rt, void* p) { config_free(&((San*)p)->c); }

WEB_CLASS(Sanitizer, .trace = NULL, .finalize = san_free);

WEB_CTOR(Sanitizer) {
    Config c;
    if (w->a[0].kind == WT_DICT) {
        if (!read_config(w, w->a[0].dict, true, &c))
            return JS_EXCEPTION;
    } else
        c = default_config();
    San* s = web_obj_new_ctor(w, sizeof *s);
    if (!s) {
        config_free(&c);
        return JS_EXCEPTION;
    }
    s->c = c;
    return s->o.self;
}

#define CONF (&((San*)w->self)->c)

/**
 * Return the {name, namespace} object of a name.
 * @param w (Web*)
 * @param n (SName)
 * @return (JSValue)
 */
static JSValue name_object(Web* w, SName n) {
    JSValue o = js_object(w->cx);
    js_set(w->cx, o, S("name"), web_str(w, atom_str(n.name)));
    js_set(w->cx, o, S("namespace"), n.ns ? web_str(w, atom_str(n.ns)) : JS_NULL);
    return o;
}

/**
 * Compare names for qsort: by namespace, null first, then by local name.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_name(const void* a, const void* b) {
    const SName *x = a, *y = b;
    int d = x->ns == y->ns ? 0
            : !x->ns       ? -1
            : !y->ns       ? 1
                           : str_cmp(atom_str(x->ns), atom_str(y->ns));
    return d ? d : str_cmp(atom_str(x->name), atom_str(y->name));
}

/**
 * Compare allowed elements by name for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int elem_by_name(const void* a, const void* b) {
    return by_name(&((const SElem*)a)->n, &((const SElem*)b)->n);
}

/**
 * Set o[key] to the sorted list if it is present; pi makes {target} objects.
 * @param w (Web*)
 * @param o (JSValue)
 * @param key (Str)
 * @param has (bool)
 * @param l (SNames*)
 * @param pi (bool)
 * @return (void)
 */
static void put_names(Web* w, JSValue o, Str key, bool has, SNames* l, bool pi) {
    if (!has)
        return;
    if (l->n)
        qsort(l->p, l->n, sizeof *l->p, by_name);
    JSValue a = js_array(w->cx, NULL, 0);
    for (size_t i = 0; i < l->n; i++) {
        JSValue e = pi ? js_object(w->cx) : name_object(w, l->p[i]);
        if (pi)
            js_set(w->cx, e, S("target"), web_str(w, atom_str(l->p[i].name)));
        js_array_push(w->cx, a, e);
    }
    js_set(w->cx, o, key, a);
}

WEB_OP(Sanitizer, get) {
    Config* c = CONF;
    JSValue o = js_object(w->cx);
    if (c->has_elements) {
        if (c->elements.n)
            qsort(c->elements.p, c->elements.n, sizeof *c->elements.p, elem_by_name);
        JSValue a = js_array(w->cx, NULL, 0);
        for (size_t i = 0; i < c->elements.n; i++) {
            SElem* e  = &c->elements.p[i];
            JSValue x = name_object(w->w, e->n);
            put_names(w->w, x, S("attributes"), e->has_attrs, &e->attrs, false);
            put_names(w->w, x, S("removeAttributes"), e->has_removed || !e->has_attrs, &e->removed,
                      false);
            js_array_push(w->cx, a, x);
        }
        js_set(w->cx, o, S("elements"), a);
    }
    put_names(w->w, o, S("removeElements"), c->has_remove_elements, &c->remove_elements, false);
    put_names(w->w, o, S("replaceWithChildrenElements"), true, &c->replace, false);
    put_names(w->w, o, S("processingInstructions"), c->has_pis, &c->pis, true);
    put_names(w->w, o, S("removeProcessingInstructions"), c->has_remove_pis, &c->remove_pis, true);
    put_names(w->w, o, S("attributes"), c->has_attributes, &c->attributes, false);
    put_names(w->w, o, S("removeAttributes"), c->has_remove_attributes, &c->remove_attributes,
              false);
    js_set(w->cx, o, S("comments"), js_bool(c->comments));
    if (c->has_attributes)
        js_set(w->cx, o, S("dataAttributes"), js_bool(c->data));
    js_set(w->cx, o, S("javascriptURLs"), js_bool(c->js_urls));
    return o;
}

/**
 * Implement removeElement(): disallow n; false if that changes nothing.
 * @param c (Config*)
 * @param n (SName)
 * @return (bool)
 */
static bool remove_element(Config* c, SName n) {
    bool did = drop(&c->replace, n);
    if (c->has_elements)
        return drop_elem(c, n) || did;
    if (in(&c->remove_elements, n))
        return did;
    vec_push(&c->remove_elements, n);
    return true;
}

/**
 * Implement removeAttribute(): disallow n everywhere; false if that changes nothing.
 * @param c (Config*)
 * @param n (SName)
 * @return (bool)
 */
static bool remove_attribute(Config* c, SName n) {
    bool did = false;
    for (size_t i = 0; i < c->elements.n; i++) {
        SElem* e = &c->elements.p[i];
        did |= drop(&e->attrs, n);
        drop(&e->removed, n);
    }
    if (c->has_attributes)
        return drop(&c->attributes, n) || did;
    if (in(&c->remove_attributes, n))
        return false;
    vec_push(&c->remove_attributes, n);
    return true;
}

/**
 * Return true if two lists without duplicates have the same names in any order.
 * @param a (const SNames*)
 * @param b (const SNames*)
 * @return (bool)
 */
static bool same_list(const SNames* a, const SNames* b) {
    if (a->n != b->n)
        return false;
    for (size_t i = 0; i < a->n; i++)
        if (!in(b, a->p[i]))
            return false;
    return true;
}

WEB_OP(Sanitizer, allowElement) {
    Config* c = CONF;
    SElem e   = read_elem(&w->a[0]);
    if (!c->has_elements) {
        bool special = e.has_attrs || e.removed.n;
        elem_free(&e);
        if (special) {
            web_console_error(w->w,
                              S("Sanitizer.allowElement: attributes of single elements need a "
                                "configuration with 'elements'."),
                              S(""), 0);
            return JS_FALSE;
        }
        bool back = drop(&c->replace, e.n);
        return js_bool(drop(&c->remove_elements, e.n) || back);
    }
    bool did = drop(&c->replace, e.n);
    unique(&e.attrs);
    unique(&e.removed);
    if (c->has_attributes) {
        for (size_t i = 0; i < c->attributes.n; i++)
            drop(&e.attrs, c->attributes.p[i]);
        if (c->data)
            drop_data(&e.attrs);
        for (size_t i = e.removed.n; i-- > 0;)
            if (!in(&c->attributes, e.removed.p[i]))
                vec_remove(&e.removed, i);
    } else {
        if (e.has_attrs) {
            for (size_t i = 0; i < e.removed.n; i++)
                drop(&e.attrs, e.removed.p[i]);
            e.has_removed = false;
            e.removed.n   = 0;
        }
        for (size_t i = 0; i < c->remove_attributes.n; i++) {
            drop(&e.attrs, c->remove_attributes.p[i]);
            drop(&e.removed, c->remove_attributes.p[i]);
        }
    }
    SElem* old = elem(c, e.n);
    if (old && old->has_attrs == e.has_attrs && same_list(&old->attrs, &e.attrs) &&
        same_list(&old->removed, &e.removed)) {
        elem_free(&e);
        return js_bool(did);
    }
    if (old)
        drop_elem(c, e.n);
    vec_push(&c->elements, e);
    return JS_TRUE;
}

WEB_OP(Sanitizer, removeElement) {
    return js_bool(remove_element(CONF, named(&w->a[0], ELEM_NAME)));
}

WEB_OP(Sanitizer, replaceElementWithChildren) {
    Config* c = CONF;
    SName n   = named(&w->a[0], ELEM_NAME);
    if (same(n, (SName){T_html, ns_atom(NS_HTML)}))
        return JS_FALSE;
    bool did = drop(&c->remove_elements, n);
    did |= drop_elem(c, n);
    if (in(&c->replace, n))
        return js_bool(did);
    vec_push(&c->replace, n);
    return JS_TRUE;
}

WEB_OP(Sanitizer, allowProcessingInstruction) {
    Config* c = CONF;
    SName n   = named(&w->a[0], PI_TARGET);
    if (!c->has_pis)
        return js_bool(drop(&c->remove_pis, n));
    if (in(&c->pis, n))
        return JS_FALSE;
    vec_push(&c->pis, n);
    return JS_TRUE;
}

WEB_OP(Sanitizer, removeProcessingInstruction) {
    Config* c = CONF;
    SName n   = named(&w->a[0], PI_TARGET);
    if (c->has_pis)
        return js_bool(drop(&c->pis, n));
    if (in(&c->remove_pis, n))
        return JS_FALSE;
    vec_push(&c->remove_pis, n);
    return JS_TRUE;
}

WEB_OP(Sanitizer, allowAttribute) {
    Config* c = CONF;
    SName n   = named(&w->a[0], ATTR_NAME);
    if (!c->has_attributes)
        return js_bool(drop(&c->remove_attributes, n));
    if ((c->data && is_data(n)) || in(&c->attributes, n))
        return JS_FALSE;
    for (size_t i = 0; i < c->elements.n; i++)
        drop(&c->elements.p[i].attrs, n);
    vec_push(&c->attributes, n);
    return JS_TRUE;
}

WEB_OP(Sanitizer, removeAttribute) {
    return js_bool(remove_attribute(CONF, named(&w->a[0], ATTR_NAME)));
}

/**
 * Set a flag and return whether it changed, as a JS boolean.
 * @param f (bool*)
 * @param on (bool)
 * @return (JSValue)
 */
static JSValue set_flag(bool* f, bool on) {
    bool did = *f != on;
    *f       = on;
    return js_bool(did);
}

WEB_OP(Sanitizer, setComments) { return set_flag(&CONF->comments, w->a[0].b); }

WEB_OP(Sanitizer, setJavascriptURLs) { return set_flag(&CONF->js_urls, w->a[0].b); }

WEB_OP(Sanitizer, setDataAttributes) {
    Config* c = CONF;
    if (!c->has_attributes || c->data == w->a[0].b)
        return JS_FALSE;
    if (w->a[0].b) {
        drop_data(&c->attributes);
        for (size_t i = 0; i < c->elements.n; i++)
            drop_data(&c->elements.p[i].attrs);
    }
    c->data = w->a[0].b;
    return JS_TRUE;
}

/**
 * Disallow one event handler attribute; ud is {Config*, bool* changed}.
 * @param ud (void*)
 * @param name (Str)
 * @return (void)
 */
static void remove_handler(void* ud, Str name) {
    bool* did = ((void**)ud)[1];
    *did |= remove_attribute(((void**)ud)[0], (SName){atom(name), 0});
}

WEB_OP(Sanitizer, removeUnsafe) {
    Config* c  = CONF;
    bool did   = c->js_urls;
    c->js_urls = false;
    for (size_t i = 0; i < ARRAY_LEN(unsafe_elements); i++)
        did |= remove_element(
            c, (SName){atom(str_c(unsafe_elements[i].name)), ns_atom(unsafe_elements[i].ns)});
    void* ud[2] = {c, &did};
    web_handler_names(remove_handler, ud);
    return js_bool(did);
}

/**
 * Return true for a javascript: URL as the URL parser reads it, with stray blanks and tabs.
 * @param v (Str)
 * @return (bool)
 */
static bool script_url(Str v) {
    Str want = S("javascript:");
    size_t i = 0, k = 0;
    while (i < v.n && (u8)v.p[i] <= ' ')
        i++;
    for (; i < v.n && k < want.n; i++) {
        if (v.p[i] == '\t' || v.p[i] == '\n' || v.p[i] == '\r')
            continue;
        if ((v.p[i] | 32) != want.p[k] && v.p[i] != want.p[k])
            return false;
        k++;
    }
    return k == want.n;
}

/**
 * Return true if the value of attribute a on element e is a URL that e navigates to.
 * @param e (const Element*)
 * @param a (const Attr*)
 * @return (bool)
 */
static bool navigates(const Element* e, const Attr* a) {
    Str t = atom_str(e->tag), n = atom_str(a->local);
    bool xlink = a->ns == NS_XLINK, href = str_eq(n, S("href"));
    if (e->ns == NS_HTML)
        return !a->ns_uri &&
               ((href && (str_eq(t, S("a")) || str_eq(t, S("area")) || str_eq(t, S("base")))) ||
                (str_eq(n, S("action")) && str_eq(t, S("form"))) ||
                (str_eq(n, S("formaction")) && (str_eq(t, S("button")) || str_eq(t, S("input")))) ||
                (str_eq(n, S("src")) && (str_eq(t, S("iframe")) || str_eq(t, S("frame")))));
    if (e->ns == NS_MATHML)
        return href && (xlink || !a->ns_uri);
    return e->ns == NS_SVG && href && str_eq(t, S("a")) && (xlink || !a->ns_uri);
}

/**
 * Return true if a makes an SVG animation element change an href.
 * @param e (const Element*)
 * @param a (const Attr*)
 * @return (bool)
 */
static bool animates_link(const Element* e, const Attr* a) {
    Str t = atom_str(e->tag);
    return e->ns == NS_SVG && !a->ns_uri && str_eq(atom_str(a->local), S("attributeName")) &&
           (str_eq(t, S("animate")) || str_eq(t, S("animateTransform")) || str_eq(t, S("set"))) &&
           (str_eq(a->value, S("href")) || str_eq(a->value, S("xlink:href")));
}

/**
 * Decide if attribute a of e stays; local is the entry of e among the allowed elements.
 * @param c (const Config*)
 * @param local (const SElem*)
 * @param e (const Element*)
 * @param a (const Attr*)
 * @param safe (bool)
 * @return (bool)
 */
static bool keep_attr(const Config* c, const SElem* local, const Element* e, const Attr* a,
                      bool safe) {
    SName n = {a->local, a->ns_uri};
    if (safe && unsafe_attribute(n))
        return false;
    if (local && in(&local->removed, n))
        return false;
    if (c->has_attributes) {
        if (!in(&c->attributes, n) && !(local && in(&local->attrs, n)) && !(c->data && is_data(n)))
            return false;
    } else if ((local && local->has_attrs && !in(&local->attrs, n)) || in(&c->remove_attributes, n))
        return false;
    return !(safe || !c->js_urls) ||
           !((navigates(e, a) && script_url(a->value)) || animates_link(e, a));
}

/**
 * Remove what c does not allow below top; iterative, for markup nests deeper than the C stack.
 * @param c (const Config*)
 * @param top (Node*)
 * @param safe (bool)
 * @return (void)
 */
static void sanitize(const Config* c, Node* top, bool safe) {
    VEC(Node*)
    work = {0};
    vec_push(&work, top);
    while (work.n) {
        Node* p = work.p[--work.n];
        for (Node *n = p->first, *next; n; n = next) {
            next = n->next;
            if (n->type == NODE_COMMENT) {
                if (!c->comments)
                    node_remove(n);
                continue;
            }
            if (n->type == NODE_PI) {
                SName t = {atom(((ProcInst*)n)->target), 0};
                if (c->has_pis ? !in(&c->pis, t) : in(&c->remove_pis, t))
                    node_remove(n);
                continue;
            }
            if (!is_el(n))
                continue;
            Element* e  = (Element*)n;
            SName name  = {e->tag, e->ns == NS_OTHER ? e->ns_other : ns_atom(e->ns)};
            bool unsafe = safe && unsafe_element(name);
            if (!unsafe && in(&c->replace, name)) {
                Node* first = n->first;
                for (Node* k; (k = n->first);)
                    node_insert(p, k, n);
                node_remove(n);
                if (first)
                    next = first;
                continue;
            }
            const SElem* local = elem(c, name);
            if (unsafe || (c->has_elements ? !local : in(&c->remove_elements, name))) {
                node_remove(n);
                continue;
            }
            for (size_t i = e->attrs.n; i-- > 0;)
                if (!keep_attr(c, local, e, &e->attrs.p[i], safe))
                    el_remove_attr_ns(e, e->attrs.p[i].ns_uri, e->attrs.p[i].local);
            if (e->content)
                vec_push(&work, e->content);
            if (e->shadow)
                vec_push(&work, e->shadow);
            vec_push(&work, n);
        }
    }
    vec_free(&work);
}

typedef struct Chosen {
    Config own;
    const Config* c;
} Chosen;

/**
 * Resolve the sanitizer option into out, whose c is NULL for no sanitizing; false = threw.
 * @param w (WCall*)
 * @param options (const WVal*)
 * @param at (int)
 * @param safe (bool)
 * @param out (Chosen*)
 * @return (bool)
 */
static bool choose(WCall* w, const WVal* options, int at, bool safe, Chosen* out) {
    const WVal* v = options->kind == WT_DICT ? &options->dict[at] : NULL;
    *out          = (Chosen){0};
    if (v && v->kind == WT_DICT) {
        if (!read_config(w, v->dict, !safe, &out->own))
            return false;
    } else if (v && v->kind == WT_IFACE && v->p) {
        out->c = &((San*)v->p)->c;
        return true;
    } else if (safe || (v && v->has && v->kind != WT_UNDEF))
        out->own = default_config();
    else
        return true;
    out->c = &out->own;
    return true;
}

/**
 * Sanitize the tree below top with the sanitizer in options; false = threw.
 * @param w (WCall*)
 * @param top (Node*)
 * @param options (const WVal*)
 * @param safe (bool)
 * @return (bool)
 */
bool web_sanitize(WCall* w, Node* top, const WVal* options, bool safe) {
    Chosen ch;
    if (!choose(w, options,
                safe ? (int)WD_SetHTMLOptions_sanitizer : (int)WD_ParseHTMLUnsafeOptions_sanitizer,
                safe, &ch))
        return false;
    if (ch.c)
        sanitize(ch.c, top, safe);
    config_free(&ch.own);
    return true;
}

typedef enum { AT_SET, AT_APPEND, AT_PREPEND, AT_BEFORE, AT_AFTER, AT_REPLACE } Where;

/**
 * Return true for an HTML or SVG script element.
 * @param n (const Node*)
 * @return (bool)
 */
static bool is_script(const Node* n) { return el_is(n, T_script) || el_is_svg(n, T_script); }

/**
 * Throw HierarchyRequestError: HTML cannot be inserted there.
 * @param w (WCall*)
 * @param what (const char*)
 * @return (JSValue)
 */
static JSValue wrong_place(WCall* w, const char* what) {
    return web_fail(w, "HierarchyRequestError", "HTML cannot be inserted %s.", what);
}

typedef struct {
    Node *parent, *before;
    Element* context;
} Spot;

/**
 * Find where new nodes go. The spec has no parsing context for some places: they are errors.
 * @param n (Node*)
 * @param at (Where)
 * @param s (Spot*) without a parent there is nothing to do
 * @return (const char*) what is wrong with the place, or NULL
 */
static const char* find_spot(Node* n, Where at, Spot* s) {
    if (at <= AT_PREPEND) {
        *s = (Spot){n, NULL, n->is_shadow_root ? ((ShadowRoot*)n)->host : (Element*)n};
        if (at != AT_SET && el_is(n, T_html))
            return "into an html element";
        if (el_is(n, T_template) && ((Element*)n)->content)
            s->parent = ((Element*)n)->content;
        if (at == AT_PREPEND)
            s->before = s->parent->first;
        return NULL;
    }
    Node* parent = n->parent;
    *s           = (Spot){parent, at == AT_BEFORE ? n : n->next, NULL};
    if (!parent)
        return NULL;
    s->context = is_el(parent) ? (Element*)parent : node_host(parent);
    if (!s->context)
        return "next to a node whose parent is not an element";
    if (el_is(parent, T_html))
        return "next to the head or body of an html element";
    if (el_is(parent, T_template))
        return "next to a child of a template element";
    return NULL;
}

/**
 * Let the scripts of a parsed fragment run once they are inserted.
 * @param w (Web*)
 * @param f (Node*)
 * @return (void)
 */
static void enable_scripts(Web* w, Node* f) {
    for (Node* s = f; s; s = node_walk(s, f, false))
        if (is_script(s)) {
            s->already_started    = s->parser_inserted;
            s->parser_inserted    = 0;
            nodex(s)->force_async = true;
            web_trust_script(w, s);
        }
}

/**
 * Implement setHTML() and its relatives: parse argument 0, sanitize it, insert it at the place.
 * @param w (WCall*)
 * @param at (Where)
 * @param safe (bool)
 * @return (JSValue)
 */
static JSValue put_html(WCall* w, Where at, bool safe) {
    Node* n = NODE;
    Spot spot;
    const char* bad = find_spot(n, at, &spot);
    if (bad)
        return wrong_place(w, bad);
    if (!spot.parent)
        return JS_UNDEFINED;
    if (safe && is_script(&spot.context->n))
        return JS_UNDEFINED;
    const WVal* opt = w->a[1].kind == WT_DICT ? w->a[1].dict : NULL;
    Chosen ch;
    if (!choose(w, &w->a[1],
                safe ? (int)WD_SetHTMLOptions_sanitizer : (int)WD_SetHTMLUnsafeOptions_sanitizer,
                safe, &ch))
        return JS_EXCEPTION;
    Document *d = n->doc, *view = d->template_owner ? d->template_owner : d;
    Node* f = html_parse_fragment(d, spot.context, w->a[0].s.p ? w->a[0].s : S(""),
                                  web_may_run_scripts(view), true);
    if (ch.c)
        sanitize(ch.c, f, safe);
    config_free(&ch.own);
    if (!safe && opt && opt[WD_SetHTMLUnsafeOptions_runScripts].b)
        enable_scripts(w->w, f);
    if (at == AT_SET) {
        web_replace_all(w->w, spot.parent, f);
        return JS_UNDEFINED;
    }
    bool ok = at == AT_REPLACE ? web_replace(w, spot.parent, f, n)
                               : web_insert(w, spot.parent, f, spot.before);
    return ok ? JS_UNDEFINED : JS_EXCEPTION;
}

WEB_OP(Element, setHTML) { return put_html(w, AT_SET, true); }

WEB_OP(Element, setHTMLUnsafe) { return put_html(w, AT_SET, false); }

WEB_OP(Element, appendHTML) { return put_html(w, AT_APPEND, true); }

WEB_OP(Element, appendHTMLUnsafe) { return put_html(w, AT_APPEND, false); }

WEB_OP(Element, prependHTML) { return put_html(w, AT_PREPEND, true); }

WEB_OP(Element, prependHTMLUnsafe) { return put_html(w, AT_PREPEND, false); }

WEB_OP(ShadowRoot, setHTML) { return put_html(w, AT_SET, true); }

WEB_OP(ShadowRoot, setHTMLUnsafe) { return put_html(w, AT_SET, false); }

WEB_OP(ShadowRoot, appendHTML) { return put_html(w, AT_APPEND, true); }

WEB_OP(ShadowRoot, appendHTMLUnsafe) { return put_html(w, AT_APPEND, false); }

WEB_OP(ShadowRoot, prependHTML) { return put_html(w, AT_PREPEND, true); }

WEB_OP(ShadowRoot, prependHTMLUnsafe) { return put_html(w, AT_PREPEND, false); }

WEB_OP(NonDocumentTypeChildNode, beforeHTML) { return put_html(w, AT_BEFORE, true); }

WEB_OP(NonDocumentTypeChildNode, beforeHTMLUnsafe) { return put_html(w, AT_BEFORE, false); }

WEB_OP(NonDocumentTypeChildNode, afterHTML) { return put_html(w, AT_AFTER, true); }

WEB_OP(NonDocumentTypeChildNode, afterHTMLUnsafe) { return put_html(w, AT_AFTER, false); }

WEB_OP(NonDocumentTypeChildNode, replaceWithHTML) { return put_html(w, AT_REPLACE, true); }

WEB_OP(NonDocumentTypeChildNode, replaceWithHTMLUnsafe) { return put_html(w, AT_REPLACE, false); }
