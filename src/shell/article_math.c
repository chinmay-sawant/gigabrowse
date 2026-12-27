#include "article.h"

#define MAX_SHAPES 4000
#define MAX_DEPTH 60

/**
 * Tell whether an element has only MathML in it that nothing beside it shows. Around it is mostly
 * hidden, for those who hear the page, and before MathJax has drawn it there is nothing else.
 * @param e (const Element*)
 * @return (bool)
 */
static bool lone_math(const Element* e) {
    const Element *math = el_first_child(&e->n), *next = as_el(e->n.next);
    return e->tag == T_span && math && math->ns == NS_MATHML && !el_next_sibling(math) &&
           !(next && (next->tag == T_img || art_is_formula(next)));
}

/**
 * Tell whether an element is a formula as a whole: of MathJax, of KaTeX or MathML.
 * @param e (const Element*)
 * @return (bool)
 */
bool art_is_formula(const Element* e) {
    if (e->ns == NS_MATHML)
        return e->tag == ATOM("math");
    if (e->ns != NS_HTML)
        return false;
    if (e->tag == ATOM("mjx-container"))
        return true;
    for (int i = 0; i < e->nclasses; i++)
        if (e->classes[i] == ATOM("katex") || e->classes[i] == ATOM("MathJax"))
            return true;
    return lone_math(e);
}

/**
 * Copy an attribute of a drawing. A color has to be that of the text: others could name an address.
 * @param from (const Element*)
 * @param to (Element*)
 * @param name (Atom)
 * @return (void)
 */
static void copy_plain(const Element* from, Element* to, Atom name) {
    Str v      = el_get(from, name);
    bool color = name == ATOM("fill") || name == ATOM("stroke");
    if (v.n && (!color || str_eq(v, S("currentColor")) || str_eq(v, S("none"))))
        el_set(to, name, v);
}

/**
 * Copy the shapes in an element of a drawing. A <use> becomes the path it stands for.
 * @param from (Element*)
 * @param to (Element*)
 * @param left (int*) shapes that may still be made
 * @param depth (int)
 * @return (void)
 */
static void copy_shapes(Element* from, Element* to, int* left, int depth) {
    const Atom tags[]  = {ATOM("g"), ATOM("path"), ATOM("rect"), ATOM("line"), ATOM("svg")};
    const Atom names[] = {ATOM("d"),      ATOM("transform"), ATOM("x"),    ATOM("y"),
                          ATOM("width"),  ATOM("height"),    ATOM("fill"), ATOM("stroke"),
                          ATOM("x1"),     ATOM("x2"),        ATOM("y1"),   ATOM("y2"),
                          ATOM("viewBox")};
    const Atom link    = ATOM("xlink:href");
    for (Node* n = from->n.first; n && depth < MAX_DEPTH; n = n->next) {
        Element* e = as_el(n);
        if (!e || e->ns != NS_SVG || --*left < 0)
            continue;
        const Element* shape = e;
        if (e->tag == ATOM("use")) {
            Str h = el_get(e, el_has(e, link) ? link : A_href);
            shape = h.n > 1 && h.p[0] == '#' ? doc_by_id(n->doc, atom(str_sub(h, 1, h.n))) : NULL;
            if (!shape || shape->ns != NS_SVG || shape->tag != ATOM("path"))
                continue;
        }
        bool known = false;
        for (size_t i = 0; i < ARRAY_LEN(tags); i++)
            known = known || shape->tag == tags[i];
        if (!known)
            continue;
        Element* c = el_new(to->n.doc, NS_SVG, shape->tag);
        for (size_t i = 0; i < ARRAY_LEN(names); i++) {
            copy_plain(shape, c, names[i]);
            if (shape != e)
                copy_plain(e, c, names[i]);
        }
        copy_shapes(e, c, left, depth + 1);
        node_append(&to->n, &c->n);
    }
}

/**
 * Return the first element inside another one with a tag, whatever its kind.
 * @param in (Element*)
 * @param tag (Atom)
 * @return (Element*) or NULL
 */
static Element* first_in(Element* in, Atom tag) {
    for (Node* n = in->n.first; n; n = node_next(n, &in->n))
        if (is_el(n) && ((Element*)n)->tag == tag)
            return (Element*)n;
    return NULL;
}

/**
 * Copy the drawing of a formula, which has its size in the unit of the text around it.
 * @param d (Document*)
 * @param svg (Element*)
 * @return (Element*)
 */
static Element* copy_drawing(Document* d, Element* svg) {
    const Str key = S("vertical-align:");
    Element* to   = el_new(d, NS_SVG, svg->tag);
    copy_plain(svg, to, A_width);
    copy_plain(svg, to, A_height);
    copy_plain(svg, to, ATOM("viewBox"));
    el_set(to, A_class, S("formula"));
    Str css      = el_get(svg, A_style);
    ptrdiff_t at = str_find(css, key);
    if (at >= 0) {
        Str v    = str_trim(str_sub(css, (size_t)at + key.n, css.n));
        size_t n = 0;
        while (n < v.n && (ch_alpha(v.p[n]) || ch_digit(v.p[n]) || v.p[n] == '.' || v.p[n] == '-'))
            n++;
        Buf b = {0};
        buf_puts(&b, key);
        buf_puts(&b, str_sub(v, 0, n));
        el_set(to, A_style, buf_str(&b));
        buf_free(&b);
    }
    int left = MAX_SHAPES;
    copy_shapes(svg, to, &left, 0);
    return to;
}

/**
 * Copy a formula. MathJax draws one only when it comes near the view: until then the MathML that it
 * is made from stands, hidden, just before the place of the drawing.
 * @param d (Document*) of the copy
 * @param e (Element*) for which art_is_formula is true
 * @return (Element*) NULL when there is nothing in it
 */
Element* art_formula(Document* d, Element* e) {
    Element* svg = first_in(e, ATOM("svg"));
    if (e->ns == NS_HTML && svg && svg->ns == NS_SVG && !svg->n.box == !e->n.box)
        return copy_drawing(d, svg);
    Element* math = e->ns == NS_MATHML ? e : first_in(e, ATOM("math"));
    if (!math && is_el(e->n.prev)) {
        Element* before = (Element*)e->n.prev;
        math            = before->ns == NS_MATHML ? before : first_in(before, ATOM("math"));
    }
    if (math && math->ns == NS_MATHML)
        return art_mathml(d, math);
    Buf t = {0};
    node_text_content(&e->n, &t);
    Str s      = str_trim(buf_str(&t));
    Element* c = s.n ? el_new(d, NS_HTML, T_em) : NULL;
    if (c)
        node_append(&c->n, text_new(d, s));
    buf_free(&t);
    return c;
}
