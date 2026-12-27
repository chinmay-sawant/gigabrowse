#include "../dom/dom_int.h"

typedef enum { W_SIBLINGS, W_CLOSE, W_CLOSE_SHADOW } WorkKind;

typedef struct Work {
    WorkKind kind;
    const Node* n;
} Work;

typedef struct Ser {
    VEC(Work) work;
    Buf* out;
    bool serializable;
    Node* const* roots;
    size_t nroots;
} Ser;

/**
 * Tell whether an element is serialized without content and end tag.
 * @param e (const Element*)
 * @return (bool)
 */
static bool is_void(const Element* e) {
    if (e->ns != NS_HTML)
        return false;
    switch (e->tag) {
    case T_area:
    case T_base:
    case T_basefont:
    case T_bgsound:
    case T_br:
    case T_col:
    case T_embed:
    case T_frame:
    case T_hr:
    case T_img:
    case T_input:
    case T_keygen:
    case T_link:
    case T_meta:
    case T_param:
    case T_source:
    case T_track:
    case T_wbr:
        return true;
    }
    return false;
}

/**
 * Tell whether text below parent is serialized without escaping.
 * @param parent (const Node*)
 * @return (bool)
 */
static bool raw_text(const Node* parent) {
    if (!is_el(parent) || ((const Element*)parent)->ns != NS_HTML)
        return false;
    switch (((const Element*)parent)->tag) {
    case T_style:
    case T_script:
    case T_xmp:
    case T_iframe:
    case T_noembed:
    case T_noframes:
    case T_plaintext:
        return true;
    case T_noscript:
        return parent->doc->scripting;
    }
    return false;
}

/**
 * Append s with &, <, > and U+00A0 as references, and quotes too in an attribute.
 * @param out (Buf*)
 * @param s (Str)
 * @param attr (bool)
 * @return (void)
 */
static void escape(Buf* out, Str s, bool attr) {
    size_t from = 0;
    for (size_t i = 0; i < s.n; i++) {
        Str r;
        size_t len = 1;
        switch (s.p[i]) {
        case '&':
            r = S("&amp;");
            break;
        case '<':
            r = S("&lt;");
            break;
        case '>':
            r = S("&gt;");
            break;
        case '"':
            if (!attr)
                continue;
            r = S("&quot;");
            break;
        case '\xC2':
            if (i + 1 >= s.n || s.p[i + 1] != '\xA0')
                continue;
            r   = S("&nbsp;");
            len = 2;
            break;
        default:
            continue;
        }
        buf_put(out, s.p + from, i - from);
        buf_puts(out, r);
        i += len - 1;
        from = i + 1;
    }
    buf_put(out, s.p + from, s.n - from);
}

/**
 * Append the qualified tag name; the prefix only outside HTML, SVG and MathML.
 * @param out (Buf*)
 * @param e (const Element*)
 * @return (void)
 */
static void put_tag(Buf* out, const Element* e) {
    if (e->prefix && e->ns != NS_HTML && e->ns != NS_SVG && e->ns != NS_MATHML) {
        buf_puts(out, atom_str(e->prefix));
        buf_putc(out, ':');
    }
    buf_puts(out, atom_str(e->tag));
}

/**
 * Append a space and an attribute with its value escaped.
 * @param out (Buf*)
 * @param a (const Attr*)
 * @return (void)
 */
static void put_attr(Buf* out, const Attr* a) {
    buf_putc(out, ' ');
    switch (a->ns) {
    case NS_XML:
        buf_puts(out, S("xml:"));
        break;
    case NS_XLINK:
        buf_puts(out, S("xlink:"));
        break;
    case NS_XMLNS:
        if (!str_eq(atom_str(a->local), S("xmlns")))
            buf_puts(out, S("xmlns:"));
        break;
    default:
        break;
    }
    bool local = a->ns == NS_NONE || a->ns == NS_XML || a->ns == NS_XLINK || a->ns == NS_XMLNS;
    buf_puts(out, atom_str(local ? a->local : a->name));
    buf_puts(out, S("=\""));
    escape(out, a->value, true);
    buf_putc(out, '"');
}

/**
 * Tell whether a shadow root was asked for.
 * @param s (const Ser*)
 * @param shadow (const Node*)
 * @return (bool)
 */
static bool wants_shadow(const Ser* s, const Node* shadow) {
    if (!shadow)
        return false;
    if (s->serializable && ((const ShadowRoot*)shadow)->serializable)
        return true;
    for (size_t i = 0; i < s->nroots; i++)
        if (s->roots[i] == shadow)
            return true;
    return false;
}

/**
 * Schedule the children of a node, a requested shadow root as a template before them.
 * @param s (Ser*)
 * @param n (const Node*)
 * @return (void)
 */
static void inner(Ser* s, const Node* n) {
    const Element* e = is_el(n) ? (const Element*)n : NULL;
    if (e && is_void(e))
        return;
    const Node* first = e && e->content ? e->content->first : n->first;
    if (first)
        vec_push(&s->work, (Work){W_SIBLINGS, first});
    if (!e || !wants_shadow(s, e->shadow))
        return;
    const ShadowRoot* r = (const ShadowRoot*)e->shadow;
    buf_puts(s->out, r->closed ? S("<template shadowrootmode=\"closed\"")
                               : S("<template shadowrootmode=\"open\""));
    if (r->delegates_focus)
        buf_puts(s->out, S(" shadowrootdelegatesfocus=\"\""));
    if (r->serializable)
        buf_puts(s->out, S(" shadowrootserializable=\"\""));
    if (r->manual_slots)
        buf_puts(s->out, S(" shadowrootslotassignment=\"manual\""));
    if (r->clonable)
        buf_puts(s->out, S(" shadowrootclonable=\"\""));
    buf_putc(s->out, '>');
    vec_push(&s->work, (Work){W_CLOSE_SHADOW, NULL});
    if (r->n.first)
        vec_push(&s->work, (Work){W_SIBLINGS, r->n.first});
}

/**
 * Append the markup of one node and schedule its children.
 * @param s (Ser*)
 * @param n (const Node*)
 * @return (void)
 */
static void node(Ser* s, const Node* n) {
    Buf* out = s->out;
    switch (n->type) {
    case NODE_ELEMENT: {
        const Element* e = (const Element*)n;
        buf_putc(out, '<');
        put_tag(out, e);
        for (size_t i = 0; i < e->attrs.n; i++)
            put_attr(out, &e->attrs.p[i]);
        buf_putc(out, '>');
        if (is_void(e))
            break;
        vec_push(&s->work, (Work){W_CLOSE, n});
        inner(s, n);
        break;
    }
    case NODE_TEXT:
    case NODE_CDATA: {
        Str d = buf_str(&((const Text*)n)->data);
        if (raw_text(n->parent))
            buf_puts(out, d);
        else
            escape(out, d, false);
        break;
    }
    case NODE_COMMENT:
        buf_puts(out, S("<!--"));
        buf_puts(out, buf_str(&((const Text*)n)->data));
        buf_puts(out, S("-->"));
        break;
    case NODE_PI:
        buf_puts(out, S("<?"));
        buf_puts(out, ((const ProcInst*)n)->target);
        buf_putc(out, ' ');
        buf_puts(out, buf_str(&((const Text*)n)->data));
        buf_puts(out, S("?>"));
        break;
    case NODE_DOCTYPE:
        buf_puts(out, S("<!DOCTYPE "));
        buf_puts(out, ((const Doctype*)n)->name);
        buf_putc(out, '>');
        break;
    default:
        inner(s, n);
        break;
    }
}

/**
 * Append the markup of n, or of its children, with the given shadow roots.
 * @param n (const Node*)
 * @param outer (bool)
 * @param serializable (bool)
 * @param roots (Node* const*)
 * @param nroots (size_t)
 * @param out (Buf*)
 * @return (void)
 */
void html_serialize_shadow(const Node* n, bool outer, bool serializable, Node* const* roots,
                           size_t nroots, Buf* out) {
    Ser s = {.out = out, .serializable = serializable, .roots = roots, .nroots = nroots};
    if (outer)
        node(&s, n);
    else
        inner(&s, n);
    while (s.work.n) {
        Work w = vec_pop(&s.work);
        switch (w.kind) {
        case W_SIBLINGS:
            if (w.n->next)
                vec_push(&s.work, (Work){W_SIBLINGS, w.n->next});
            node(&s, w.n);
            break;
        case W_CLOSE:
            buf_puts(out, S("</"));
            put_tag(out, (const Element*)w.n);
            buf_putc(out, '>');
            break;
        case W_CLOSE_SHADOW:
            buf_puts(out, S("</template>"));
            break;
        }
    }
    vec_free(&s.work);
}

/**
 * Append the markup of n, or of its children, without shadow roots.
 * @param n (const Node*)
 * @param outer (bool)
 * @param out (Buf*)
 * @return (void)
 */
void html_serialize(const Node* n, bool outer, Buf* out) {
    html_serialize_shadow(n, outer, false, NULL, 0, out);
}
