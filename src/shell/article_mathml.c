#include "article.h"
#include <stdio.h>

#define MAX_PARTS 3000
#define MAX_DEPTH 60

typedef struct Setting {
    Document* d;
    int left;
    bool big;
} Setting;

typedef enum { OP_PLAIN, OP_REL, OP_BIN, OP_PUNCT, OP_LARGE, OP_FENCE, OP_NONE } OpKind;

static void set_row(Setting* m, Element* from, Element* to, bool small, int depth);
static void set_part(Setting* m, Element* e, Element* to, bool small, int depth);

/**
 * Append an element to the formula.
 * @param m (Setting*)
 * @param to (Element*)
 * @param tag (Atom)
 * @param cls (const char*) or NULL
 * @return (Element*)
 */
static Element* put(Setting* m, Element* to, Atom tag, const char* cls) {
    Element* e = el_new(m->d, NS_HTML, tag);
    if (cls)
        el_set(e, A_class, str_c(cls));
    node_append(&to->n, &e->n);
    return e;
}

/**
 * Return a child element by its place among the child elements.
 * @param e (Element*)
 * @param i (int)
 * @return (Element*) or NULL
 */
static Element* child(Element* e, int i) {
    for (Node* n = e->n.first; n; n = n->next)
        if (is_el(n) && i-- == 0)
            return (Element*)n;
    return NULL;
}

/**
 * Append the text of an element without the space around it.
 * @param e (Element*)
 * @param out (Buf*)
 * @return (void)
 */
static void token(Element* e, Buf* out) {
    Buf t = {0};
    node_text_content(&e->n, &t);
    buf_puts(out, str_trim(buf_str(&t)));
    buf_free(&t);
}

/**
 * Return the first character of a text, or 0 when it has none or more than one.
 * @param s (Str)
 * @return (u32)
 */
static u32 only_char(Str s) {
    const char *p = s.p, *end = s.p + s.n;
    u32 c = s.n ? utf8_next(&p, end) : 0;
    return p == end ? c : 0;
}

/**
 * Tell what kind of sign a character is, which decides the space around it.
 * @param c (u32)
 * @return (OpKind)
 */
static OpKind kind_of(u32 c) {
    static const struct {
        u32 from, to;
        OpKind kind;
    } table[] = {{'(', ')', OP_FENCE},       {'+', '+', OP_BIN},         {',', ',', OP_PUNCT},
                 {'-', '-', OP_BIN},         {':', ':', OP_REL},         {';', ';', OP_PUNCT},
                 {'<', '>', OP_REL},         {'[', '[', OP_FENCE},       {']', ']', OP_FENCE},
                 {'{', '}', OP_FENCE},       {0xB1, 0xB1, OP_BIN},       {0xD7, 0xD7, OP_BIN},
                 {0x2016, 0x2016, OP_FENCE}, {0x2061, 0x2064, OP_NONE},  {0x2190, 0x21FF, OP_REL},
                 {0x2208, 0x220D, OP_REL},   {0x220F, 0x2211, OP_LARGE}, {0x2212, 0x2214, OP_BIN},
                 {0x2217, 0x2219, OP_BIN},   {0x221D, 0x221D, OP_REL},   {0x2223, 0x2226, OP_REL},
                 {0x2227, 0x222A, OP_BIN},   {0x222B, 0x2233, OP_LARGE}, {0x2234, 0x228B, OP_REL},
                 {0x228C, 0x228E, OP_BIN},   {0x228F, 0x2292, OP_REL},   {0x2293, 0x22A1, OP_BIN},
                 {0x22A2, 0x22BF, OP_REL},   {0x22C0, 0x22C3, OP_LARGE}, {0x22C4, 0x22C7, OP_BIN},
                 {0x22C8, 0x22FF, OP_REL},   {0x2308, 0x230B, OP_FENCE}, {0x27E8, 0x27E9, OP_FENCE},
                 {0x27F0, 0x27FF, OP_REL},   {0x2A00, 0x2A06, OP_LARGE}, {0x2A7D, 0x2ABA, OP_REL}};

    for (size_t i = 0; i < ARRAY_LEN(table); i++)
        if (c >= table[i].from && c <= table[i].to)
            return table[i].kind;
    return OP_PLAIN;
}

/**
 * Tell whether a sign that can stand between two things has something before it.
 * @param op (Element*)
 * @return (bool)
 */
static bool has_left(Element* op) {
    Node* n = op->n.prev;
    while (n && !is_el(n))
        n = n->prev;
    if (!n || ((Element*)n)->tag != ATOM("mo"))
        return n != NULL;
    Buf t = {0};
    token((Element*)n, &t);
    bool closes = t.n == 1 && str_find_ch(S(")]}|!"), t.p[0]) >= 0;
    buf_free(&t);
    return closes;
}

/**
 * Return how high the highest thing in an element is, in half lines.
 * @param in (Element*)
 * @param big (bool) fractions count too
 * @return (int) 0 when it is of the usual height
 */
static int height_in(Element* in, bool big) {
    int most = 0, seen = 0;
    for (Node* n = &in->n; n && seen < 60; n = node_next(n, &in->n), seen++) {
        Element* e = as_el(n);
        if (e && big && e->tag == ATOM("mfrac"))
            most = MAX(most, 4);
        if (!e || e->tag != ATOM("mtable"))
            continue;
        int rows = 0;
        for (Node* r = n->first; r; r = r->next)
            rows += is_el(r);
        most = MAX(most, CLAMP(rows, 1, 8) * 2);
    }
    return most;
}

/**
 * Tell which way a bracket faces.
 * @param c (u32)
 * @return (int) 1 for one that opens, -1 for one that closes, 0 for any other sign
 */
static int facing(u32 c) {
    if (c == '(' || c == '[' || c == '{' || c == 0x27E8 || c == 0x2308 || c == 0x230A)
        return 1;
    return c == ')' || c == ']' || c == '}' || c == 0x27E9 || c == 0x2309 || c == 0x230B ? -1 : 0;
}

/**
 * Return how high a bracket has to be for what is between it and its partner, in half lines.
 * @param op (Element*)
 * @param sign (u32)
 * @param big (bool)
 * @return (int) 0 for the usual height
 */
static int height_between(Element* op, u32 sign, bool big) {
    bool closes = facing(sign) < 0 || (sign == '|' && has_left(op));
    int most = 0, depth = 0, seen = 0;
    for (Node* n = closes ? op->n.prev : op->n.next; n && seen < 40;
         n       = closes ? n->prev : n->next, seen++) {
        Element* e = as_el(n);
        if (!e)
            continue;
        if (e->tag == ATOM("mo")) {
            Buf t = {0};
            token(e, &t);
            u32 c = only_char(buf_str(&t));
            buf_free(&t);
            depth += closes ? -facing(c) : facing(c);
            if (depth < 0 || (sign == '|' && c == '|'))
                break;
        }
        most = MAX(most, height_in(e, big));
    }
    return most;
}

/**
 * Set a sign with the space that it needs.
 * @param m (Setting*)
 * @param e (Element*) an <mo>
 * @param to (Element*)
 * @param small (bool) in an exponent or index
 * @return (void)
 */
static void set_op(Setting* m, Element* e, Element* to, bool small) {
    static const char* const classes[] = {NULL, "rel", "bin", "pun", "large", "fence", NULL};
    Buf t                              = {0};
    token(e, &t);
    u32 c     = only_char(buf_str(&t));
    OpKind k  = c ? kind_of(c) : OP_PLAIN;
    int high  = k == OP_FENCE && !small ? height_between(e, c, m->big) : 0;
    bool open = k == OP_NONE || !t.n;
    if ((k == OP_BIN && !has_left(e)) || (small && k != OP_LARGE) || (k == OP_LARGE && !m->big) ||
        (k == OP_FENCE && !high))
        k = OP_PLAIN;
    if (!open) {
        Element* o = k == OP_PLAIN ? to : put(m, to, T_span, classes[k]);
        node_append(&o->n, text_new(m->d, c == '-' ? S("\xE2\x88\x92") : buf_str(&t)));
        if (high) {
            char css[32];
            snprintf(css, sizeof css, "font-size:%d.%dem", high * 6 / 10, high * 6 % 10);
            el_set(o, A_style, str_c(css));
        }
    }
    buf_free(&t);
}

/**
 * Set a name, number or text. A name of one letter is slanted.
 * @param m (Setting*)
 * @param e (Element*)
 * @param to (Element*)
 * @return (void)
 */
static void set_token(Setting* m, Element* e, Element* to) {
    Buf t = {0};
    token(e, &t);
    Str kind   = el_get(e, ATOM("mathvariant"));
    bool name  = e->tag == ATOM("mi");
    u32 letter = only_char(buf_str(&t));
    if (str_find(kind, S("bold")) >= 0)
        to = put(m, to, T_b, NULL);
    if (name && letter && (!kind.n || str_find(kind, S("italic")) >= 0))
        to = put(m, to, T_i, letter == 'f' ? "lean" : NULL);
    else if (name && !letter && !el_has(e, ATOM("data-mjx-texclass")))
        to = put(m, to, T_span, "fn");
    if (t.n)
        node_append(&to->n, text_new(m->d, buf_str(&t)));
    buf_free(&t);
}

/**
 * Set a letter with a sign right above it as one character where the font can do that, and draw a
 * bar above anything longer.
 * @param m (Setting*)
 * @param e (Element*) an <mover> with two parts
 * @param to (Element*)
 * @param small (bool)
 * @param depth (int)
 * @return (bool) false when it has to be stacked
 */
static bool set_accent(Setting* m, Element* e, Element* to, bool small, int depth) {
    static const u32 marks[][2] = {
        {'^', 0x302},     {0x2C6, 0x302},  {'~', 0x303},    {0x2DC, 0x303}, {0x223C, 0x303},
        {0xAF, 0x304},    {0x2015, 0x304}, {0x203E, 0x304}, {'_', 0x304},   {0x2192, 0x20D7},
        {0x20D7, 0x20D7}, {0x2D9, 0x307},  {'.', 0x307},    {0xA8, 0x308},  {0x2C7, 0x30C}};
    Element *base = child(e, 0), *over = child(e, 1);
    Buf t = {0}, o = {0};
    token(base, &t);
    token(over, &o);
    u32 mark = 0, sign = only_char(buf_str(&o));
    for (size_t i = 0; i < ARRAY_LEN(marks) && !mark; i++)
        mark = marks[i][0] == sign ? marks[i][1] : 0;
    if (sign >= 0x300 && sign < 0x370)
        mark = sign;
    u32 letter = only_char(buf_str(&t));
    bool bar   = mark == 0x304 || mark == 0x305;
    if (mark && letter) {
        buf_put_cp(&t, mark);
        node_append(&put(m, to, T_i, letter == 'f' ? "lean" : NULL)->n,
                    text_new(m->d, buf_str(&t)));
    } else if (bar && base)
        set_part(m, base, put(m, to, T_span, "bar-over"), small, depth);
    buf_free(&t);
    buf_free(&o);
    return mark && (letter || bar);
}

/**
 * Set something with an exponent, an index, or both, or with limits, which stand above and below a
 * large sign in a formula on its own line.
 * @param m (Setting*)
 * @param e (Element*)
 * @param to (Element*)
 * @param small (bool)
 * @param depth (int)
 * @return (void)
 */
static void set_scripts(Setting* m, Element* e, Element* to, bool small, int depth) {
    Element* base = child(e, 0);
    bool under    = e->tag == ATOM("munder") || e->tag == ATOM("munderover");
    bool stacked  = under || e->tag == ATOM("mover");
    bool lone     = e->tag == ATOM("msup") || e->tag == ATOM("mover");
    Element* low  = lone ? NULL : child(e, 1);
    Element* high = lone ? child(e, 1) : child(e, 2);
    if (!base || (!low && !high))
        return;
    if (e->tag == ATOM("mover") && set_accent(m, e, to, small, depth))
        return;
    if (stacked && (m->big || base->tag != ATOM("mo"))) {
        Element* col = put(m, to, T_span, "col");
        if (high)
            set_part(m, high, put(m, col, T_span, "lim"), true, depth);
        set_part(m, base, put(m, col, T_span, NULL), small, depth);
        if (low)
            set_part(m, low, put(m, col, T_span, "lim"), true, depth);
        return;
    }
    set_part(m, base, to, small, depth);
    if (low && high) {
        Element* both = put(m, to, T_span, base->tag == ATOM("mo") ? "both far" : "both");
        set_part(m, high, put(m, both, T_span, NULL), true, depth);
        set_part(m, low, put(m, both, T_span, NULL), true, depth);
    } else
        set_part(m, low ? low : high, put(m, to, low ? T_sub : T_sup, NULL), true, depth);
}

/**
 * Set a table: a matrix, the cases of a definition, or lines that belong together.
 * @param m (Setting*)
 * @param e (Element*) an <mtable>
 * @param to (Element*)
 * @param small (bool)
 * @param depth (int)
 * @return (void)
 */
static void set_grid(Setting* m, Element* e, Element* to, bool small, int depth) {
    Element* grid = put(m, to, T_span, "grid");
    for (Node* r = e->n.first; r; r = r->next) {
        if (!is_el(r) || m->left <= 0)
            continue;
        Element* line = put(m, grid, T_span, "gr");
        for (Node* c = r->first; c; c = c->next)
            if (is_el(c))
                set_row(m, (Element*)c, put(m, line, T_span, "gc"), small, depth + 1);
    }
}

/**
 * Set a fraction; one within a line of text is smaller.
 * @param m (Setting*)
 * @param e (Element*) an <mfrac> with two parts
 * @param to (Element*)
 * @param small (bool)
 * @param depth (int)
 * @return (void)
 */
static void set_fraction(Setting* m, Element* e, Element* to, bool small, int depth) {
    Str thick  = el_get(e, ATOM("linethickness"));
    bool bar   = !thick.n || thick.p[0] != '0';
    Element* f = put(m, to, T_span, small || !m->big ? "col frac less" : "col frac");
    set_part(m, child(e, 0), put(m, f, T_span, NULL), small, depth);
    set_part(m, child(e, 1), put(m, f, T_span, bar ? "bar-over" : NULL), small, depth);
}

/**
 * Set a root.
 * @param m (Setting*)
 * @param e (Element*) an <msqrt> or <mroot>
 * @param to (Element*)
 * @param small (bool)
 * @param depth (int)
 * @return (void)
 */
static void set_root(Setting* m, Element* e, Element* to, bool small, int depth) {
    bool nth = e->tag == ATOM("mroot") && child(e, 1);
    if (nth)
        set_part(m, child(e, 1), put(m, to, T_sup, NULL), true, depth);
    node_append(&to->n, text_new(m->d, S("\xE2\x88\x9A")));
    Element* in = put(m, to, T_span, "bar-over");
    if (nth)
        set_part(m, child(e, 0), in, small, depth);
    else
        set_row(m, e, in, small, depth);
}

/**
 * Tell whether a part has one of the names.
 * @param e (const Element*)
 * @param names (const char* const*) ends with NULL
 * @return (bool)
 */
static bool is_one(const Element* e, const char* const* names) {
    for (; *names; names++)
        if (str_eq(atom_str(e->tag), str_c(*names)))
            return true;
    return false;
}

/**
 * Set one part of a formula.
 * @param m (Setting*)
 * @param e (Element*)
 * @param to (Element*)
 * @param small (bool) in an exponent or index
 * @param depth (int)
 * @return (void)
 */
static void set_part(Setting* m, Element* e, Element* to, bool small, int depth) {
    static const char* const unseen[]  = {"annotation", "annotation-xml", "mphantom", NULL};
    static const char* const tokens[]  = {"mi", "mn", "mtext", "ms", NULL};
    static const char* const scripts[] = {"msup",   "msub",       "msubsup", "mover",
                                          "munder", "munderover", NULL};
    static const char* const roots[]   = {"msqrt", "mroot", NULL};
    if (depth > MAX_DEPTH || --m->left < 0 || is_one(e, unseen))
        return;
    if (e->tag == ATOM("mo"))
        set_op(m, e, to, small);
    else if (is_one(e, tokens))
        set_token(m, e, to);
    else if (e->tag == ATOM("mspace")) {
        if (!small && !str_starts(el_get(e, A_width), S("-")))
            node_append(&to->n, text_new(m->d, S("\xE2\x80\x82")));
    } else if (is_one(e, scripts))
        set_scripts(m, e, to, small, depth + 1);
    else if (e->tag == ATOM("mfrac") && child(e, 1))
        set_fraction(m, e, to, small, depth + 1);
    else if (is_one(e, roots))
        set_root(m, e, to, small, depth + 1);
    else if (e->tag == ATOM("mtable"))
        set_grid(m, e, to, small, depth);
    else
        set_row(m, e, to, small, depth + 1);
}

/**
 * Set all parts in an element one after the other.
 * @param m (Setting*)
 * @param from (Element*)
 * @param to (Element*)
 * @param small (bool)
 * @param depth (int)
 * @return (void)
 */
static void set_row(Setting* m, Element* from, Element* to, bool small, int depth) {
    for (Node* n = from->n.first; n; n = n->next)
        if (is_el(n))
            set_part(m, (Element*)n, to, small, depth);
}

/**
 * Set a formula.
 * @param d (Document*) of the result
 * @param math (Element*) the <math>
 * @return (Element*)
 */
Element* art_mathml(Document* d, Element* math) {
    bool big    = str_eq(el_get(math, ATOM("display")), S("block"));
    Setting m   = {.d = d, .left = MAX_PARTS, .big = big};
    Element* to = el_new(d, NS_HTML, T_span);
    el_set(to, A_class, big ? S("mx big") : S("mx"));
    set_row(&m, math, to, false, 0);
    return to;
}
