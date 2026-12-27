#include "keep_show.h"
#include <stdio.h>

enum { DEEPEST = 12, NODES_MOST = 60000, COLS_MOST = 64 };

typedef struct Show {
    int nodes;
    size_t work;
} Show;

typedef VEC(Str) Lines;

static void blocks(Show* s, Element* into, const Lines* v, size_t from, size_t to, int depth);

/**
 * Tell whether a backslash protects a character.
 * @param c (char)
 * @return (bool)
 */
static bool is_sign(char c) { return c > ' ' && c < 0x7f && !ch_alpha(c) && !ch_digit(c); }

/**
 * Append an element, unless there are too many.
 * @param s (Show*)
 * @param into (Element*)
 * @param tag (Atom)
 * @return (Element*) into when there are
 */
static Element* put(Show* s, Element* into, Atom tag) {
    return --s->nodes > 0 ? add(into, tag, NULL) : into;
}

/**
 * Append text with the backslashes taken away.
 * @param s (Show*)
 * @param into (Element*)
 * @param t (Str)
 * @return (void)
 */
static void put_text(Show* s, Element* into, Str t) {
    Buf b = {0};
    for (size_t i = 0; i < t.n; i++) {
        const bool sign = t.p[i] == '\\' && i + 1 < t.n && is_sign(t.p[i + 1]);
        i += sign;
        buf_putc(&b, t.p[i]);
    }
    if (b.n && --s->nodes > 0)
        node_append(&into->n, text_new(into->n.doc, buf_str(&b)));
    buf_free(&b);
}

/**
 * Find what closes something, over what a backslash protects.
 * @param s (Show*)
 * @param t (Str)
 * @param from (size_t)
 * @param end (Str)
 * @return (size_t) t.n when it is not there, or when enough was looked through
 */
static size_t closing(Show* s, Str t, size_t from, Str end) {
    for (size_t i = from; i + end.n <= t.n && s->work; i++, s->work--) {
        if (t.p[i] == '\\')
            i++;
        else if (str_starts(str_sub(t, i, t.n), end))
            return i;
    }
    return t.n;
}

/**
 * Tell whether an address may be a link in a page of ours.
 * @param url (Str)
 * @return (bool)
 */
static bool may_link(Str url) {
    return str_starts(url, S("https://")) || str_starts(url, S("http://")) ||
           str_starts(url, S("mailto:"));
}

/**
 * Take the backslashes out of an address and append it to a link.
 * @param a (Element*)
 * @param url (Str)
 * @return (void)
 */
static void set_href(Element* a, Str url) {
    Buf b = {0};
    for (size_t i = 0; i < url.n; i++) {
        i += url.p[i] == '\\' && i + 1 < url.n && is_sign(url.p[i + 1]);
        buf_putc(&b, url.p[i]);
    }
    el_set(a, A_href, buf_str(&b));
    buf_free(&b);
}

static void line(Show* s, Element* into, Str t, int depth);

/**
 * Append a link, or the words that stand for a picture.
 * @param s (Show*)
 * @param into (Element*)
 * @param t (Str) from its bracket on
 * @param picture (bool)
 * @param depth (int)
 * @return (size_t) bytes; 0: it is none
 */
static size_t put_link(Show* s, Element* into, Str t, bool picture, int depth) {
    size_t deep = 0, end = 0;
    for (size_t i = 0; i < t.n && !end && s->work; i++, s->work--) {
        if (t.p[i] == '\\')
            i++;
        else if (t.p[i] == '[')
            deep++;
        else if (t.p[i] == ']' && !--deep)
            end = i;
    }
    if (!end || end + 1 >= t.n || t.p[end + 1] != '(')
        return 0;
    const bool angle  = end + 2 < t.n && t.p[end + 2] == '<';
    const size_t from = end + 2 + angle, to = closing(s, t, from, angle ? S(">") : S(")"));
    if (to >= t.n || (angle && (to + 1 >= t.n || t.p[to + 1] != ')')))
        return 0;
    const Str words = str_sub(t, 1, end), url = str_sub(t, from, to);
    if (picture) {
        if (words.n)
            put_text(s, put(s, into, T_em), words);
    } else if (may_link(url)) {
        Element* a = put(s, into, T_a);
        if (a != into)
            set_href(a, url);
        line(s, a, words, depth + 1);
    } else
        line(s, into, words, depth + 1);
    return to + 1 + angle;
}

/**
 * Append what stands between two signs, if that is how a piece of a line begins.
 * @param s (Show*)
 * @param into (Element*)
 * @param t (Str)
 * @param depth (int)
 * @return (size_t) bytes; 0: it is none
 */
static size_t put_marked(Show* s, Element* into, Str t, int depth) {
    static const struct {
        const char *a, *b;
        u16 tag;
    } signs[] = {{"**", "**", T_strong}, {"~~", "~~", T_s},          {"*", "*", T_em},
                 {"_", "_", T_em},       {"<sub>", "</sub>", T_sub}, {"<sup>", "</sup>", T_sup}};

    for (size_t i = 0; i < ARRAY_LEN(signs); i++) {
        const Str a = str_c(signs[i].a), b = str_c(signs[i].b);
        if (!str_starts(t, a) || t.n <= a.n || ch_ws(t.p[a.n]))
            continue;
        size_t end = closing(s, t, a.n + 1, b);
        while (end + b.n < t.n && t.p[end + b.n] == b.p[0] && b.p[0] == '*')
            end++;
        if (end >= t.n)
            continue;
        line(s, put(s, into, signs[i].tag), str_sub(t, a.n, end), depth + 1);
        return end + b.n;
    }
    return 0;
}

/**
 * Append code, or an address that stands for itself.
 * @param s (Show*)
 * @param into (Element*)
 * @param t (Str) begins with ` or <
 * @return (size_t) bytes; 0: it is none
 */
static size_t put_literal(Show* s, Element* into, Str t) {
    if (str_starts(t, S("<br>"))) {
        put(s, into, T_br);
        return 4;
    }
    if (t.p[0] == '<') {
        const ptrdiff_t end = str_find_ch(t, '>');
        const Str url       = end > 0 ? str_sub(t, 1, (size_t)end) : S("");
        if (!may_link(url))
            return 0;
        Element* a = put(s, into, T_a);
        if (a != into)
            set_href(a, url);
        put_text(s, a, url);
        return (size_t)end + 1;
    }
    size_t n = 0;
    while (n < t.n && t.p[n] == '`')
        n++;
    for (size_t i = n; i < t.n; i++) {
        size_t m = 0;
        while (i + m < t.n && t.p[i + m] == '`')
            m++;
        if (m == n) {
            Str code = str_sub(t, n, i);
            if (code.n > 2 && code.p[0] == ' ' && code.p[code.n - 1] == ' ')
                code = str_sub(code, 1, code.n - 1);
            Element* e = put(s, into, T_code);
            if (code.n && --s->nodes > 0)
                node_append(&e->n, text_new(e->n.doc, code));
            return i + m;
        }
        i += m;
    }
    return 0;
}

/**
 * Append a line of text with its parts.
 * @param s (Show*)
 * @param into (Element*)
 * @param t (Str)
 * @param depth (int)
 * @return (void)
 */
static void line(Show* s, Element* into, Str t, int depth) {
    size_t from = 0;
    for (size_t i = 0; i < t.n && depth < DEEPEST; i++) {
        const char c   = t.p[i];
        const Str rest = str_sub(t, i, t.n);
        size_t n       = 0;
        if (c == '\\' && i + 1 < t.n && t.p[i + 1] == '\n') {
            put_text(s, into, str_sub(t, from, i));
            put(s, into, T_br);
            from = i + 2;
            i++;
            continue;
        }
        if (c == '\\') {
            i++;
            continue;
        }
        if (!strchr("*_~`<[!", c) || (c == '!' && !str_starts(rest, S("!["))))
            continue;
        put_text(s, into, str_sub(t, from, i));
        from = i;
        n    = c == '['               ? put_link(s, into, rest, false, depth)
               : c == '!'             ? put_link(s, into, str_sub(rest, 1, rest.n), true, depth)
               : c == '`' || c == '<' ? put_literal(s, into, rest)
                                      : 0;
        n += n && c == '!';
        if (!n && c != '[' && c != '!' && c != '`')
            n = put_marked(s, into, rest, depth);
        if (n) {
            from = i + n;
            i    = from - 1;
        } else
            while (i + 1 < t.n && t.p[i + 1] == c)
                i++;
    }
    put_text(s, into, str_sub(t, MIN(from, t.n), t.n));
}

/**
 * Count the spaces that a line begins with.
 * @param t (Str)
 * @return (size_t)
 */
static size_t indent_of(Str t) {
    size_t n = 0;
    while (n < t.n && t.p[n] == ' ')
        n++;
    return n;
}

/**
 * Tell whether a line begins an item of a list, and how wide its sign is.
 * @param t (Str) without its indentation
 * @param numbered (bool*)
 * @return (size_t) 0: it does not
 */
static size_t item_sign(Str t, bool* numbered) {
    size_t n  = 0;
    *numbered = false;
    if (t.n && (t.p[0] == '-' || t.p[0] == '*' || t.p[0] == '+'))
        n = 1;
    else {
        while (n < t.n && n < 9 && ch_digit(t.p[n]))
            n++;
        if (!n || n >= t.n || (t.p[n] != '.' && t.p[n] != ')'))
            return 0;
        n++;
        *numbered = true;
    }
    return n == t.n ? n : t.p[n] == ' ' ? n + 1 : 0;
}

/**
 * Append a heading if a line is one.
 * @param s (Show*)
 * @param into (Element*)
 * @param t (Str)
 * @return (bool)
 */
static bool put_heading(Show* s, Element* into, Str t) {
    static const u16 tags[] = {T_h2, T_h2, T_h3, T_h4, T_h5, T_h6};
    size_t n                = 0;
    while (n < t.n && t.p[n] == '#')
        n++;
    if (!n || n > 6 || (n < t.n && t.p[n] != ' '))
        return false;
    line(s, put(s, into, tags[n - 1]), str_trim(str_sub(t, n, t.n)), 0);
    return true;
}

/**
 * Append a block of code.
 * @param s (Show*)
 * @param into (Element*)
 * @param v (const Lines*)
 * @param at (size_t) the line with the sign
 * @param to (size_t)
 * @return (size_t) the line after it
 */
static size_t put_code(Show* s, Element* into, const Lines* v, size_t at, size_t to) {
    size_t n = 0;
    while (n < v->p[at].n && v->p[at].p[n] == v->p[at].p[0])
        n++;
    const Str fence = str_sub(v->p[at], 0, n);
    Buf b           = {0};
    for (at++; at < to; at++) {
        if (str_starts(v->p[at], fence) && !str_trim(str_sub(v->p[at], n, v->p[at].n)).n)
            break;
        buf_puts(&b, v->p[at]);
        buf_putc(&b, '\n');
    }
    Element* pre = put(s, into, T_pre);
    if (b.n && --s->nodes > 0)
        node_append(&pre->n, text_new(pre->n.doc, buf_str(&b)));
    buf_free(&b);
    return MIN(at + 1, to);
}

/**
 * Append a row of a table.
 * @param s (Show*)
 * @param table (Element*)
 * @param t (Str)
 * @param tag (Atom) of its cells
 * @return (void)
 */
static void put_cells(Show* s, Element* table, Str t, Atom tag) {
    Element* tr = put(s, table, T_tr);
    t           = str_trim(t);
    size_t at   = 1;
    for (int n = 0; at < t.n && n < COLS_MOST; n++) {
        const size_t end = closing(s, t, at, S("|"));
        line(s, put(s, tr, tag), str_trim(str_sub(t, at, end)), 0);
        at = end + 1;
    }
}

/**
 * Append a table.
 * @param s (Show*)
 * @param into (Element*)
 * @param v (const Lines*)
 * @param at (size_t) its first line; the second has the lines below the headings
 * @param to (size_t)
 * @return (size_t) the line after it
 */
static size_t put_table(Show* s, Element* into, const Lines* v, size_t at, size_t to) {
    Element* table = put(s, into, T_table);
    if (s->nodes > 0)
        el_set(table, A_class, S("cells"));
    Element* body = put(s, table, T_tbody);
    put_cells(s, body, v->p[at], T_th);
    for (at += 2; at < to && v->p[at].n && v->p[at].p[0] == '|'; at++)
        put_cells(s, body, v->p[at], T_td);
    return at;
}

/**
 * Append a quote or an item: the lines that belong to it are blocks of their own.
 * @param s (Show*)
 * @param into (Element*)
 * @param v (const Lines*)
 * @param at (size_t)
 * @param to (size_t)
 * @param cut (size_t) an item: bytes that the lines after the first are further in; 0: a quote
 * @param first (size_t) an item: bytes of its sign with what stands before it
 * @param depth (int)
 * @return (size_t) the line after it
 */
static size_t put_inner(Show* s, Element* into, const Lines* v, size_t at, size_t to, size_t cut,
                        size_t first, int depth) {
    Lines in = {0};
    if (cut)
        vec_push(&in, str_sub(v->p[at], MIN(first, v->p[at].n), v->p[at].n));
    for (at += cut > 0; at < to; at++) {
        const Str t = v->p[at];
        if (!cut) {
            if (!t.n || t.p[0] != '>')
                break;
            vec_push(&in, str_sub(t, MIN(t.n, t.n > 1 && t.p[1] == ' ' ? 2 : 1), t.n));
        } else if (t.n && indent_of(t) < cut)
            break;
        else
            vec_push(&in, str_sub(t, MIN(cut, t.n), t.n));
    }
    blocks(s, into, &in, 0, in.n, depth + 1);
    vec_free(&in);
    return at;
}

/**
 * Append a list.
 * @param s (Show*)
 * @param into (Element*)
 * @param v (const Lines*)
 * @param at (size_t)
 * @param to (size_t)
 * @param depth (int)
 * @return (size_t) the line after it
 */
static size_t put_list(Show* s, Element* into, const Lines* v, size_t at, size_t to, int depth) {
    bool numbered, same;
    item_sign(v->p[at], &numbered);
    Element* list = put(s, into, numbered ? T_ol : T_ul);
    if (numbered && v->p[at].p[0] != '1' && s->nodes > 0) {
        char n[16];
        snprintf(n, sizeof n, "%d", atoi(v->p[at].p));
        el_set(list, A_start, str_c(n));
    }
    while (at < to) {
        const size_t sign = item_sign(v->p[at], &same);
        if (!sign || same != numbered)
            break;
        at = put_inner(s, put(s, list, T_li), v, at, to, sign, sign, depth);
        while (at < to && !v->p[at].n)
            at++;
    }
    return at;
}

/**
 * Tell whether a line begins something else than a paragraph.
 * @param t (Str)
 * @return (bool)
 */
static bool begins(Str t) {
    bool numbered;
    return !t.n || t.p[0] == '#' || t.p[0] == '>' || t.p[0] == '|' || str_starts(t, S("```")) ||
           str_starts(t, S("~~~")) || item_sign(t, &numbered);
}

/**
 * Append a paragraph: the lines up to the next empty one.
 * @param s (Show*)
 * @param into (Element*)
 * @param v (const Lines*)
 * @param at (size_t)
 * @param to (size_t)
 * @return (size_t) the line after it
 */
static size_t put_para(Show* s, Element* into, const Lines* v, size_t at, size_t to) {
    Buf b = {0};
    buf_puts(&b, v->p[at]);
    for (at++; at < to && !begins(v->p[at]); at++) {
        buf_putc(&b, '\n');
        buf_puts(&b, v->p[at]);
    }
    line(s, put(s, into, T_p), str_trim(buf_str(&b)), 0);
    buf_free(&b);
    return at;
}

/**
 * Append the blocks that some lines make.
 * @param s (Show*)
 * @param into (Element*)
 * @param v (const Lines*)
 * @param from (size_t)
 * @param to (size_t)
 * @param depth (int)
 * @return (void)
 */
static void blocks(Show* s, Element* into, const Lines* v, size_t from, size_t to, int depth) {
    for (size_t at = from; at < to && s->nodes > 0;) {
        const Str t = v->p[at];
        bool numbered;
        if (!str_trim(t).n)
            at++;
        else if (depth >= DEEPEST)
            at = put_para(s, into, v, at, to);
        else if (str_starts(t, S("```")) || str_starts(t, S("~~~")))
            at = put_code(s, into, v, at, to);
        else if (str_eq(str_trim(t), S("---")) || str_eq(str_trim(t), S("***"))) {
            put(s, into, T_hr);
            at++;
        } else if (t.p[0] == '#' && put_heading(s, into, t))
            at++;
        else if (t.p[0] == '>')
            at = put_inner(s, put(s, into, T_blockquote), v, at, to, 0, 0, depth);
        else if (item_sign(t, &numbered))
            at = put_list(s, into, v, at, to, depth);
        else if (t.p[0] == '|' && at + 1 < to && str_starts(v->p[at + 1], S("|")))
            at = put_table(s, into, v, at, to);
        else
            at = put_para(s, into, v, at, to);
    }
}

/**
 * Show Markdown.
 * @param into (Element*) gets the blocks
 * @param markdown (Str)
 * @return (void)
 */
void markdown_show(Element* into, Str markdown) {
    Show s  = {.nodes = NODES_MOST, .work = 32 * markdown.n + 4096};
    Lines v = {0};
    for (size_t at = 0; at < markdown.n;) {
        const ptrdiff_t len = str_find_ch(str_sub(markdown, at, markdown.n), '\n');
        const size_t end    = len < 0 ? markdown.n : at + (size_t)len;
        vec_push(&v, str_sub(markdown, at, end));
        at = end + 1;
    }
    blocks(&s, into, &v, 0, v.n, 0);
    vec_free(&v);
}
