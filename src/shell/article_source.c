#include "article.h"

#define TEX_MOST 8000

/**
 * Tell whether a word can be the name of a programming language, and says more than that there is
 * none.
 * @param s (Str)
 * @return (bool)
 */
static bool is_language(Str s) {
    static const char* const none[] = {"none",        "text",      "plain", "plaintext",
                                       "nohighlight", "highlight", "txt",   "default",
                                       "notranslate", "undefined", "auto"};
    if (!s.n || s.n > 20 || !ch_alpha(s.p[0]))
        return false;
    for (size_t i = 0; i < s.n; i++)
        if (!ch_alpha(s.p[i]) && !ch_digit(s.p[i]) && !strchr("+#-_.", s.p[i]))
            return false;
    for (size_t i = 0; i < ARRAY_LEN(none); i++)
        if (str_ieq(s, str_c(none[i])))
            return false;
    return true;
}

/**
 * Find the language in the classes and attributes of one element.
 * @param e (const Element*)
 * @return (Str) borrowed, or empty
 */
static Str names_language(const Element* e) {
    static const char* const starts[] = {"language-", "lang-", "highlight-source-", "highlight-",
                                         "brush:"};
    const Atom attrs[]                = {ATOM("data-lang"), ATOM("data-language")};
    for (size_t i = 0; i < ARRAY_LEN(attrs); i++)
        if (is_language(el_get(e, attrs[i])))
            return el_get(e, attrs[i]);
    bool coded = false;
    for (int i = 0; i < e->nclasses; i++) {
        const Str c = atom_str(e->classes[i]);
        for (size_t k = 0; k < ARRAY_LEN(starts); k++) {
            const Str at = str_c(starts[k]);
            if (str_starts(c, at) && is_language(str_sub(c, at.n, c.n)))
                return str_sub(c, at.n, c.n);
        }
        if (coded && is_language(c))
            return c;
        coded = coded || str_eq(c, S("sourceCode")) || str_eq(c, S("hljs"));
    }
    return S("");
}

/**
 * Return the language that a block of code is said to be in: by itself, the code in it, or what is
 * right around it.
 * @param pre (const Element*)
 * @return (Str) borrowed from the document; empty when nothing says so
 */
Str art_language(const Element* pre) {
    enum { AROUND = 3 };

    Str s = names_language(pre);
    for (const Element* c = el_first_child(&pre->n); c && !s.n; c = el_next_sibling(c))
        if (c->tag == T_code)
            s = names_language(c);
    const Node* up = pre->n.parent;
    for (int i = 0; i < AROUND && !s.n && is_el(up); i++, up = up->parent)
        s = names_language((const Element*)up);
    return s;
}

/**
 * Append TeX without what MediaWiki puts around it, on one line.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void put_tex(Str s, Buf* out) {
    static const char* const wraps[] = {"{\\displaystyle", "{\\textstyle"};
    s                                = str_trim(s);
    for (size_t i = 0; i < ARRAY_LEN(wraps); i++)
        if (str_starts(s, str_c(wraps[i])) && s.p[s.n - 1] == '}')
            s = str_trim(str_sub(s, strlen(wraps[i]), s.n - 1));
    for (size_t i = 0; i < s.n; i++)
        if (!ch_ws(s.p[i]))
            buf_putc(out, s.p[i]);
        else if (!ch_ws(s.p[i - 1]))
            buf_putc(out, ' ');
}

/**
 * Tell whether an element holds TeX: the annotation of MathML, or the script of MathJax 2.
 * @param e (const Element*)
 * @return (bool)
 */
static bool holds_tex(const Element* e) {
    if (e->tag == ATOM("annotation"))
        return str_eq(el_get(e, ATOM("encoding")), S("application/x-tex"));
    return e->tag == T_script && str_starts(el_get(e, A_type), S("math/tex"));
}

/**
 * Find TeX in an element.
 * @param in (Element*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool tex_inside(Element* in, Buf* out) {
    const Atom alt = ATOM("alttext");
    for (Node* n = &in->n; n; n = node_next(n, &in->n)) {
        if (!is_el(n))
            continue;
        const Element* e = (const Element*)n;
        Buf text         = {0};
        if (holds_tex(e))
            node_text_content(n, &text);
        else if (e->ns == NS_MATHML && str_find_ch(el_get(e, alt), '\\') >= 0)
            buf_puts(&text, el_get(e, alt));
        const bool some = str_trim(buf_str(&text)).n && text.n <= TEX_MOST;
        if (some)
            put_tex(buf_str(&text), out);
        buf_free(&text);
        if (some)
            return true;
    }
    return false;
}

/**
 * Tell whether a formula stands on a line of its own.
 * @param e (const Element*)
 * @return (bool)
 */
static bool stands_alone(const Element* e) {
    const Element* up = is_el(e->n.parent) ? (const Element*)e->n.parent : NULL;
    return str_eq(el_get(e, ATOM("display")), S("block")) ||
           str_eq(el_get(e, ATOM("display")), S("true")) ||
           el_has_class(e, ATOM("MathJax_Display")) ||
           el_has_class(e, ATOM("mwe-math-fallback-image-display")) ||
           (up &&
            (el_has_class(up, ATOM("katex-display")) || el_has_class(up, ATOM("MathJax_Display"))));
}

/**
 * Append the TeX that a formula is made from.
 * @param e (Element*) one for which art_is_formula is true, or a picture
 * @param block (bool*) set when it stands on a line of its own
 * @param out (Buf*)
 * @return (bool) false when the page does not have it
 */
bool art_tex(Element* e, bool* block, Buf* out) {
    static const char* const drawn[] = {"mwe", "latex", "tex", NULL};
    *block                           = stands_alone(e);
    if (el_is(&e->n, T_img)) {
        const Str alt = str_trim(el_get(e, A_alt));
        if (!alt.n || alt.n > TEX_MOST || !art_words(e, drawn))
            return false;
        put_tex(alt, out);
        return true;
    }
    if (tex_inside(e, out))
        return true;
    for (const Node* n = &e->n; is_el(n); n = n->parent) {
        const Element* after = el_next_sibling((const Element*)n);
        if (after && after->tag == T_script && holds_tex(after))
            return tex_inside((Element*)after, out);
        if (n != &e->n)
            break;
    }
    return false;
}
