#ifndef SELECTOR_UTIL_H
#define SELECTOR_UTIL_H
#include "../../src/css/selector.h"
#include "../test.h"

/**
 * XML-like markup without any HTML fix-ups: <div id=a class="x y">text<shadow>...</shadow></div>.
 * <shadow> attaches a shadow root to its parent, "svg:" and "x:" prefixes pick the SVG and an
 * unknown namespace.
 * @param d (Document*)
 * @param parent (Node*)
 * @param p (const char*)
 * @return (const char*)
 */
static inline const char* build_into(Document* d, Node* parent, const char* p) {
    while (*p) {
        if (*p != '<') {
            const char* e = strchr(p, '<');
            if (!e)
                e = p + strlen(p);
            node_append(parent, text_new(d, str_n(p, (size_t)(e - p))));
            p = e;
            continue;
        }
        if (p[1] == '/') {
            p = strchr(p, '>') + 1;
            return p;
        }
        if (p[1] == '!') {
            const char* e = strstr(p, "-->");
            node_append(parent, comment_new(d, S("c")));
            p = e + 3;
            continue;
        }
        const char* q = ++p;
        while (*q && !strchr(" />", *q))
            q++;
        Str name = str_n(p, (size_t)(q - p));
        Node* n;
        if (str_eq(name, S("shadow")))
            n = shadow_attach((Element*)parent, false);
        else {
            Namespace ns = NS_HTML;
            if (str_starts(name, S("svg:"))) {
                ns   = NS_SVG;
                name = str_sub(name, 4, name.n);
            } else if (str_starts(name, S("x:"))) {
                ns   = NS_MATHML;
                name = str_sub(name, 2, name.n);
            }
            n = &el_new(d, ns, atom(name))->n;
        }
        for (;;) {
            while (*q == ' ')
                q++;
            if (*q == '>' || *q == '/')
                break;
            const char *a = q, *v, *ve;
            while (!strchr("= />", *q))
                q++;
            Str an = str_n(a, (size_t)(q - a));
            v = ve = q;
            if (*q == '=') {
                q++;
                if (*q == '"') {
                    v = ++q;
                    while (*q != '"')
                        q++;
                    ve = q++;
                } else {
                    v = q;
                    while (!strchr(" >", *q) && !(q[0] == '/' && q[1] == '>'))
                        q++;
                    ve = q;
                }
            }
            if (n->type == NODE_ELEMENT)
                el_set((Element*)n, atom(an), str_n(v, (size_t)(ve - v)));
        }
        bool self = *q == '/';
        p         = strchr(q, '>') + 1;
        if (!n->is_shadow_root)
            node_append(parent, n);
        if (!self)
            p = build_into(d, n, p);
    }
    return p;
}

/**
 * Build a document from the small markup language of build_into().
 * @param markup (const char*)
 * @return (Document*)
 */
static inline Document* build(const char* markup) {
    Document* d = doc_new(true);
    build_into(d, &d->n, markup);
    return d;
}

/**
 * Return the first element with an id, looking into shadow trees too, or NULL.
 * @param root (Node*)
 * @param id (const char*)
 * @return (Element*)
 */
static inline Element* by_id(Node* root, const char* id) {
    Atom a = atom(str_c(id));
    for (Node* n = root; n; n = node_next(n, root)) {
        if (!is_el(n))
            continue;
        if (((Element*)n)->id == a)
            return (Element*)n;
        if (((Element*)n)->shadow) {
            Element* e = by_id(((Element*)n)->shadow, id);
            if (e)
                return e;
        }
    }
    return NULL;
}

/**
 * Append the id of a matched element to the Buf at ud, separated by spaces.
 * @param ud (void*)
 * @param e (Element*)
 * @return (void)
 */
static inline void ids_cb(void* ud, Element* e) {
    Buf* b = ud;
    if (b->n)
        buf_putc(b, ' ');
    buf_puts(b, e->id ? atom_str(e->id) : S("?"));
}

/**
 * Reads a JS string literal at *p into out (UTF-8). False if there is none, or if it is a template
 * with ${}.
 * @param p (const char**)
 * @param out (Buf*)
 * @return (bool)
 */
static inline bool js_string(const char** p, Buf* out) {
    const char* s = *p;
    char q        = *s;
    out->n        = 0;
    if (q != '"' && q != '\'' && q != '`')
        return false;
    for (s++; *s && *s != q; s++) {
        if (q == '`' && s[0] == '$' && s[1] == '{')
            return false;
        if (*s != '\\') {
            buf_putc(out, *s);
            continue;
        }
        s++;
        switch (*s) {
        case 'n':
            buf_putc(out, '\n');
            break;
        case 't':
            buf_putc(out, '\t');
            break;
        case 'r':
            buf_putc(out, '\r');
            break;
        case 'f':
            buf_putc(out, '\f');
            break;
        case 'u': {
            u32 cp  = 0;
            bool br = s[1] == '{';
            s += br ? 2 : 1;
            for (int i = 0; br ? *s != '}' : i < 4; i++, s++)
                cp = cp * 16 + (u32)ch_hex(*s);
            if (!br)
                s--;
            buf_put_cp(out, cp);
            break;
        }
        default:
            buf_putc(out, *s);
        }
    }
    if (*s != q)
        return false;
    *p = s + 1;
    return true;
}
#endif
