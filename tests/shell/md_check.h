#ifndef MD_CHECK_H
#define MD_CHECK_H
#include "../../src/shell/export.h"
#include "unicode.h"
#include <stdio.h>

typedef struct MdSeen {
    int html, indented, bare;
} MdSeen;

typedef VEC(Str) MdLines;

enum { MD_DEEP = 60 };

static inline void md_blocks(const MdLines* v, Buf* out, MdSeen* seen, int depth);

typedef struct MdSign {
    char c;
    size_t at, n;
    size_t was;
    bool opens, closes;
    Buf after, before;
} MdSign;

typedef struct MdText {
    Str s;
    Buf* out;
    MdSeen* seen;
    bool in_link;
    VEC(MdSign) signs;
    VEC(size_t) places;
} MdText;

/**
 * Write a character of text for HTML.
 * @param c (char)
 * @param out (Buf*)
 * @return (void)
 */
static inline void md_char(char c, Buf* out) {
    if (c == '<')
        buf_puts(out, S("&lt;"));
    else if (c == '&')
        buf_puts(out, S("&amp;"));
    else if (c == '"')
        buf_puts(out, S("&quot;"));
    else
        buf_putc(out, c);
}

/**
 * Tell what is at a side of a row of signs.
 * @param s (Str)
 * @param at (size_t)
 * @param before (bool) the character that ends there, else the one that begins there
 * @return (int) 0 space, 1 punctuation, 2 a letter
 */
static inline int md_side(Str s, size_t at, bool before) {
    if (before ? !at : at >= s.n)
        return 0;
    size_t from = before ? at - 1 : at;
    while (before && from && ((u8)s.p[from] & 0xC0) == 0x80)
        from--;
    const char* p = s.p + from;
    const u32 cp  = utf8_next(&p, s.p + s.n);
    if (cp <= ' ' || uc_white_space(cp))
        return 0;
    if (cp < 0x80)
        return ch_alpha((char)cp) || ch_digit((char)cp) ? 2 : 1;
    const char* const sets[] = {"P", "S"};
    for (int i = 0; i < 2; i++) {
        size_t n       = 0;
        const u32* set = uc_property_ranges(str_c(sets[i]), &n);
        for (size_t k = 0; k < n; k++)
            if (cp >= set[k * 2] && cp <= set[k * 2 + 1])
                return 1;
    }
    return 2;
}

/**
 * Note a row of signs of emphasis.
 * @param t (MdText*)
 * @param at (size_t)
 * @return (size_t) the place after it
 */
static inline size_t md_sign(MdText* t, size_t at) {
    size_t n = at;
    while (n < t->s.n && t->s.p[n] == t->s.p[at])
        n++;
    const int a = md_side(t->s, at, true), b = md_side(t->s, n, false);
    const bool left = b && (b == 2 || a != 2), right = a && (a == 2 || b != 2);
    const char c = t->s.p[at];
    MdSign g     = {.c = c, .at = at, .n = n - at, .was = n - at};
    g.opens      = left && (c != '_' || !right || a == 1);
    g.closes     = right && (c != '_' || !left || b == 1);
    vec_push(&t->signs, g);
    vec_push(&t->places, t->out->n);
    return n;
}

/**
 * Tell whether two rows of signs go together.
 * @param o (const MdSign*) the one before
 * @param c (const MdSign*)
 * @return (bool)
 */
static inline bool md_fits(const MdSign* o, const MdSign* c) {
    if (o->c != c->c || !o->opens || !o->n)
        return false;
    if (c->c == '~')
        return o->n == c->n && o->n <= 2;
    return !((o->closes || c->opens) && (o->was + c->was) % 3 == 0 && (o->was % 3 || c->was % 3));
}

/**
 * Write the text from the first sign on again, with the tags of all signs.
 * @param t (MdText*)
 * @param from (size_t)
 * @return (void)
 */
static inline void md_put_tags(MdText* t, size_t from) {
    Buf all            = {0};
    size_t done        = from < t->places.n ? t->places.p[from] : t->out->n;
    const size_t begin = done;
    for (size_t k = from; k < t->signs.n; k++) {
        MdSign* g = &t->signs.p[k];
        buf_puts(&all, str_sub(buf_str(t->out), done, t->places.p[k]));
        done = t->places.p[k];
        buf_puts(&all, buf_str(&g->after));
        for (size_t i = 0; i < g->n; i++)
            buf_putc(&all, g->c);
        buf_puts(&all, buf_str(&g->before));
        buf_free(&g->after);
        buf_free(&g->before);
    }
    buf_puts(&all, str_sub(buf_str(t->out), done, t->out->n));
    t->out->n = begin;
    buf_puts(t->out, buf_str(&all));
    t->signs.n = t->places.n = from;
    buf_free(&all);
}

/**
 * Pair the signs of emphasis from one of them on, and put their tags in.
 * @param t (MdText*)
 * @param from (size_t) the first sign that counts
 * @return (void)
 */
static inline void md_pair(MdText* t, size_t from) {
    for (size_t k = from; k < t->signs.n; k++) {
        MdSign* c = &t->signs.p[k];
        for (size_t i = k; c->closes && c->n && i-- > from;) {
            MdSign* o = &t->signs.p[i];
            if (!md_fits(o, c))
                continue;
            const size_t n  = c->c == '~' ? c->n : o->n > 1 && c->n > 1 ? 2 : 1;
            const char* tag = c->c == '~' ? "del" : n == 2 ? "strong" : "em";
            Buf b           = {0};
            buf_printf(&b, "<%s>", tag);
            buf_puts(&b, buf_str(&o->before));
            buf_free(&o->before);
            o->before = b;
            buf_printf(&c->after, "</%s>", tag);
            o->n -= n;
            c->n -= n;
            for (size_t m = i + 1; m < k; m++)
                t->signs.p[m].opens = t->signs.p[m].closes = false;
            i = k;
        }
    }
    md_put_tags(t, from);
}

/**
 * Find the end of a row of backquotes that ends code.
 * @param s (Str)
 * @param at (size_t) of the row that begins it
 * @param n (size_t*) gets its length
 * @return (size_t) where the other row begins, or s.n
 */
static inline size_t md_code_end(Str s, size_t at, size_t* n) {
    size_t k = at;
    while (k < s.n && s.p[k] == '`')
        k++;
    *n = k - at;
    while (k < s.n) {
        size_t run = k;
        while (run < s.n && s.p[run] == '`')
            run++;
        if (run - k == *n)
            return k;
        k = run > k ? run : k + 1;
    }
    return s.n;
}

/**
 * Find the bracket that ends the text of a link, and its address.
 * @param s (Str)
 * @param at (size_t) of the opening bracket
 * @param close (size_t*) gets the place of the closing one
 * @param url (Str*)
 * @return (size_t) the place after the link; 0: there is none
 */
static inline size_t md_link_end(Str s, size_t at, size_t* close, Str* url) {
    int deep = 0;
    size_t i = at, n;
    for (; i < s.n; i++) {
        if (s.p[i] == '\\')
            i++;
        else if (s.p[i] == '`') {
            const size_t end = md_code_end(s, i, &n);
            i                = end < s.n ? end + n - 1 : i + n - 1;
        } else if (s.p[i] == '[')
            deep++;
        else if (s.p[i] == ']' && !--deep)
            break;
    }
    if (i + 1 >= s.n || s.p[i + 1] != '(')
        return 0;
    *close         = i;
    const size_t a = i + 2;
    int open       = 1;
    for (i = a; i < s.n && open; i++) {
        if ((u8)s.p[i] <= ' ')
            return 0;
        open += s.p[i] == '(' ? 1 : s.p[i] == ')' ? -1 : 0;
    }
    *url = str_sub(s, a, i - 1);
    return open ? 0 : i;
}

static inline void md_inline(MdText* t, size_t at, size_t end);

/**
 * Write a link, a picture or the sign of a footnote.
 * @param t (MdText*)
 * @param at (size_t) of its bracket
 * @param pic (bool)
 * @return (size_t) the place after it; 0: it is none
 */
static inline size_t md_link(MdText* t, size_t at, bool pic) {
    const Str s  = t->s;
    size_t close = 0;
    Str url;
    if (!pic && at + 2 < s.n && s.p[at + 1] == '^') {
        size_t k = at + 2;
        while (k < s.n && ch_digit(s.p[k]))
            k++;
        if (k > at + 2 && k < s.n && s.p[k] == ']') {
            buf_printf(t->out, "<sup data-note=\"" STR_FMT "\"></sup>",
                       STR_ARG(str_sub(s, at + 2, k)));
            return k + 1;
        }
    }
    const size_t end = md_link_end(s, at, &close, &url);
    if (!end || (!pic && t->in_link))
        return 0;
    buf_puts(t->out, pic ? S("<img src=\"") : S("<a href=\""));
    for (size_t i = 0; i < url.n; i++)
        md_char(url.p[i], t->out);
    buf_puts(t->out, pic ? S("\" alt=\"") : S("\">"));
    if (pic) {
        for (size_t i = at + 1; i < close; i++) {
            i += s.p[i] == '\\' && i + 1 < close;
            md_char(s.p[i], t->out);
        }
        buf_puts(t->out, S("\">"));
        return end;
    }
    const size_t from = t->signs.n;
    t->in_link        = true;
    md_inline(t, at + 1, close);
    md_pair(t, from);
    t->in_link = false;
    buf_puts(t->out, S("</a>"));
    return end;
}

/**
 * Write what begins with "<": a tag that we use, an address, or a sign.
 * @param t (MdText*)
 * @param at (size_t)
 * @return (size_t) the place after it
 */
static inline size_t md_angle(MdText* t, size_t at) {
    static const char* const ours[] = {"<sub>", "</sub>", "<sup>", "</sup>", "<br>"};
    const Str rest                  = str_sub(t->s, at, t->s.n);
    for (size_t i = 0; i < ARRAY_LEN(ours); i++)
        if (str_starts(rest, str_c(ours[i]))) {
            buf_puts(t->out, str_c(ours[i]));
            return at + strlen(ours[i]);
        }
    size_t k = 1;
    while (k < rest.n && (u8)rest.p[k] > ' ' && rest.p[k] != '<' && rest.p[k] != '>')
        k++;
    const Str in  = str_sub(rest, 1, k);
    size_t scheme = 0;
    while (scheme < in.n && ch_alpha(in.p[scheme]))
        scheme++;
    if (k < rest.n && rest.p[k] == '>' && scheme > 1 && scheme < in.n && in.p[scheme] == ':') {
        buf_puts(t->out, S("<a href=\""));
        for (int turn = 0; turn < 2; turn++) {
            for (size_t i = 0; i < in.n; i++)
                md_char(in.p[i], t->out);
            buf_puts(t->out, turn ? S("</a>") : S("\">"));
        }
        return at + k + 1;
    }
    if (rest.n > 1 && (ch_alpha(rest.p[1]) || strchr("/!?", rest.p[1])))
        t->seen->html++;
    md_char('<', t->out);
    return at + 1;
}

/**
 * Tell whether text would become a link though nothing marks it as one.
 * @param s (Str)
 * @param at (size_t)
 * @return (bool)
 */
static inline bool md_is_bare(Str s, size_t at) {
    const Str rest    = str_sub(s, at, s.n);
    const bool begins = !at || (!ch_alpha(s.p[at - 1]) && !ch_digit(s.p[at - 1]));
    return begins && (str_starts(rest, S("http://")) || str_starts(rest, S("https://")) ||
                      str_starts(rest, S("ftp://")) || str_starts(rest, S("www.")));
}

/**
 * Write code.
 * @param t (MdText*)
 * @param at (size_t) of its backquotes
 * @param end (size_t)
 * @return (size_t) the place after it, or after the backquotes when they begin none
 */
static inline size_t md_code(MdText* t, size_t at, size_t end) {
    size_t n          = 0;
    const size_t last = md_code_end(t->s, at, &n);
    if (last >= end) {
        for (size_t i = 0; i < n; i++)
            md_char('`', t->out);
        return at + n;
    }
    Str code = str_sub(t->s, at + n, last);
    if (code.n > 2 && code.p[0] == ' ' && code.p[code.n - 1] == ' ')
        code = str_sub(code, 1, code.n - 1);
    buf_puts(t->out, S("<code>"));
    for (size_t i = 0; i < code.n; i++)
        md_char(code.p[i], t->out);
    buf_puts(t->out, S("</code>"));
    return last + n;
}

/**
 * Write a character that stands for itself, and note it when it should not.
 * @param t (MdText*)
 * @param at (size_t)
 * @param end (size_t)
 * @return (void)
 */
static inline void md_plain(MdText* t, size_t at, size_t end) {
    const Str s = t->s;
    t->seen->bare += !t->in_link && md_is_bare(s, at);
    size_t k = at + 1;
    while (s.p[at] == '&' && k < end && (ch_alpha(s.p[k]) || ch_digit(s.p[k]) || s.p[k] == '#'))
        k++;
    t->seen->html += k > at + 1 && k < end && s.p[k] == ';';
    md_char(s.p[at], t->out);
}

/**
 * Write a part of a line.
 * @param t (MdText*)
 * @param at (size_t)
 * @param end (size_t)
 * @return (void)
 */
static inline void md_inline(MdText* t, size_t at, size_t end) {
    const Str s = t->s;
    while (at < end) {
        const char c = s.p[at], next = at + 1 < end ? s.p[at + 1] : 0;
        const size_t link = c == '['                  ? md_link(t, at, false)
                            : c == '!' && next == '[' ? md_link(t, at + 1, true)
                                                      : 0;
        if (link)
            at = link;
        else if (c == '\\' && next == '\n') {
            buf_puts(t->out, S("<br>"));
            at += 2;
        } else if (c == '\\' && next > ' ' && next < 0x7F && !ch_alpha(next) && !ch_digit(next)) {
            md_char(next, t->out);
            at += 2;
        } else if (c == '`')
            at = md_code(t, at, end);
        else if (c == '*' || c == '_' || c == '~')
            at = md_sign(t, at);
        else if (c == '<')
            at = md_angle(t, at);
        else
            md_plain(t, at++, end);
    }
}

/**
 * Write the text of a paragraph, heading or cell.
 * @param s (Str)
 * @param out (Buf*)
 * @param seen (MdSeen*)
 * @return (void)
 */
static inline void md_line(Str s, Buf* out, MdSeen* seen) {
    MdText t = {.s = s, .out = out, .seen = seen};
    md_inline(&t, 0, s.n);
    md_pair(&t, 0);
    vec_free(&t.signs);
    vec_free(&t.places);
}

/**
 * Count the spaces that a line begins with.
 * @param s (Str)
 * @return (size_t)
 */
static inline size_t md_indent(Str s) {
    size_t n = 0;
    while (n < s.n && s.p[n] == ' ')
        n++;
    return n;
}

/**
 * Read the marker of a list item.
 * @param s (Str)
 * @param sign (char*) '-', '*', '+', '.' or ')'
 * @param number (int*)
 * @return (size_t) where its text begins; 0: there is none
 */
static inline size_t md_marker(Str s, char* sign, int* number) {
    const size_t in = md_indent(s);
    size_t n        = in;
    *number         = 0;
    while (n < s.n && ch_digit(s.p[n]) && n < in + 9)
        *number = *number * 10 + (s.p[n++] - '0');
    const bool dot = n > in && n < s.n && (s.p[n] == '.' || s.p[n] == ')');
    if (in > 3 || (!dot && (n > in || n >= s.n || !strchr("-*+", s.p[n]))))
        return 0;
    *sign = s.p[n++];
    if (n == s.n)
        return n + 1;
    return s.p[n] != ' ' ? 0 : n + 1 < s.n && s.p[n + 1] == ' ' ? n + 1 : n + 1;
}

/**
 * Tell whether a line is a rule.
 * @param s (Str)
 * @return (bool)
 */
static inline bool md_is_rule(Str s) {
    size_t n = 0;
    char c   = 0;
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] == ' ')
            continue;
        if (!strchr("-*_", s.p[i]) || (c && c != s.p[i]))
            return false;
        c = s.p[i];
        n++;
    }
    return n >= 3;
}

/**
 * Tell whether a line begins a block of code: behind its signs there are no more of them.
 * @param s (Str)
 * @return (bool)
 */
static inline bool md_is_fence(Str s) {
    size_t n = 0;
    while (n < s.n && s.p[n] == '`')
        n++;
    return n > 2 && str_find_ch(str_sub(s, n, s.n), '`') < 0;
}

/**
 * Tell whether a line begins a block that ends a paragraph.
 * @param s (Str)
 * @return (bool)
 */
static inline bool md_begins(Str s) {
    char sign;
    int number;
    size_t n = 0;
    if (md_indent(s) > 3)
        return false;
    s = str_sub(s, md_indent(s), s.n);
    while (n < s.n && s.p[n] == '#')
        n++;
    const size_t mark = md_marker(s, &sign, &number);
    return (n && n < 7 && (n == s.n || s.p[n] == ' ')) || md_is_fence(s) ||
           str_starts(s, S("~~~")) || (s.n && s.p[0] == '>') || md_is_rule(s) ||
           (mark && mark <= s.n && (strchr("-*+", sign) || number == 1));
}

/**
 * Read the items of a list.
 * @param v (const MdLines*)
 * @param i (size_t) its first line
 * @param out (Buf*)
 * @param seen (MdSeen*)
 * @param depth (int)
 * @return (size_t) the line after it
 */
static inline size_t md_list(const MdLines* v, size_t i, Buf* out, MdSeen* seen, int depth) {
    char sign, other;
    int number, n;
    md_marker(v->p[i], &sign, &number);
    const bool bullets = strchr("-*+", sign) != NULL;
    if (bullets)
        buf_puts(out, S("<ul>"));
    else
        buf_printf(out, "<ol start=\"%d\">", number);
    while (i < v->n) {
        const size_t in = md_marker(v->p[i], &other, &n);
        if (!in || other != sign || md_is_rule(v->p[i]))
            break;
        MdLines item = {0};
        vec_push(&item, str_sub(v->p[i], in, v->p[i].n));
        for (i++; i < v->n; i++) {
            const Str s = v->p[i];
            if (s.n && md_indent(s) < in)
                break;
            vec_push(&item, str_sub(s, in, s.n));
        }
        while (item.n && !vec_last(&item).n)
            item.n--;
        if (item.n && (str_starts(item.p[0], S("[ ] ")) || str_starts(item.p[0], S("[x] ")))) {
            buf_puts(out,
                     item.p[0].p[1] == 'x' ? S("<li data-box=\"1\">") : S("<li data-box=\"0\">"));
            item.p[0] = str_sub(item.p[0], 4, item.p[0].n);
        } else
            buf_puts(out, S("<li>"));
        md_blocks(&item, out, seen, depth + 1);
        buf_puts(out, S("</li>"));
        vec_free(&item);
    }
    buf_puts(out, bullets ? S("</ul>") : S("</ol>"));
    return i;
}

/**
 * Write a row of a table.
 * @param s (Str)
 * @param tag (const char*)
 * @param out (Buf*)
 * @param seen (MdSeen*)
 * @return (int) how many cells it has
 */
static inline int md_row(Str s, const char* tag, Buf* out, MdSeen* seen) {
    int cells = 0;
    Buf cell  = {0};
    buf_puts(out, S("<tr>"));
    for (size_t i = 1; i < s.n; i++) {
        if (s.p[i] == '\\' && i + 1 < s.n) {
            if (s.p[i + 1] != '|')
                buf_putc(&cell, '\\');
            buf_putc(&cell, s.p[++i]);
            continue;
        }
        if (s.p[i] != '|') {
            buf_putc(&cell, s.p[i]);
            continue;
        }
        buf_printf(out, "<%s>", tag);
        md_line(str_trim(buf_str(&cell)), out, seen);
        buf_printf(out, "</%s>", tag);
        cell.n = 0;
        cells++;
    }
    CHECK(!str_trim(buf_str(&cell)).n);
    buf_puts(out, S("</tr>"));
    buf_free(&cell);
    return cells;
}

/**
 * Read a table, if one begins at a line.
 * @param v (const MdLines*)
 * @param i (size_t)
 * @param out (Buf*)
 * @param seen (MdSeen*)
 * @return (size_t) the line after it; i: there is none
 */
static inline size_t md_table(const MdLines* v, size_t i, Buf* out, MdSeen* seen) {
    if (i + 1 >= v->n || !str_starts(v->p[i], S("|")) || !str_starts(v->p[i + 1], S("| ")))
        return i;
    const Str rule = v->p[i + 1];
    for (size_t k = 0; k < rule.n; k++)
        if (!strchr("|-: ", rule.p[k]))
            return i;
    buf_puts(out, S("<table>"));
    const int cells = md_row(v->p[i], "th", out, seen);
    for (i += 2; i < v->n && str_starts(v->p[i], S("|")); i++)
        CHECK(md_row(v->p[i], "td", out, seen) == cells);
    buf_puts(out, S("</table>"));
    return i;
}

/**
 * Read a block of code between fences.
 * @param v (const MdLines*)
 * @param i (size_t)
 * @param out (Buf*)
 * @return (size_t) the line after it
 */
static inline size_t md_fence(const MdLines* v, size_t i, Buf* out) {
    size_t n = 0;
    while (n < v->p[i].n && v->p[i].p[n] == '`')
        n++;
    buf_printf(out, "<pre data-lang=\"" STR_FMT "\">", STR_ARG(str_sub(v->p[i], n, v->p[i].n)));
    buf_putc(out, '\n');
    for (i++; i < v->n; i++) {
        size_t k = 0;
        while (k < v->p[i].n && v->p[i].p[k] == '`')
            k++;
        if (k >= n && k == v->p[i].n)
            break;
        for (k = 0; k < v->p[i].n; k++)
            md_char(v->p[i].p[k], out);
        buf_putc(out, '\n');
    }
    buf_puts(out, S("</pre>"));
    return i + 1;
}

/**
 * Take the lines of a quote or a footnote and read them.
 * @param v (const MdLines*)
 * @param i (size_t)
 * @param out (Buf*)
 * @param seen (MdSeen*)
 * @param depth (int)
 * @return (size_t) the line after it
 */
static inline size_t md_inner(const MdLines* v, size_t i, Buf* out, MdSeen* seen, int depth) {
    MdLines in = {0};
    if (v->p[i].p[0] == '>') {
        for (; i < v->n && v->p[i].n && v->p[i].p[0] == '>'; i++)
            vec_push(&in,
                     str_sub(v->p[i], v->p[i].n > 1 && v->p[i].p[1] == ' ' ? 2 : 1, v->p[i].n));
        buf_puts(out, S("<blockquote>"));
        md_blocks(&in, out, seen, depth + 1);
        buf_puts(out, S("</blockquote>"));
    } else {
        const size_t end = (size_t)str_find(v->p[i], S("]: "));
        buf_printf(out, "<aside data-note=\"" STR_FMT "\">", STR_ARG(str_sub(v->p[i], 2, end)));
        vec_push(&in, str_sub(v->p[i], end + 3, v->p[i].n));
        for (i++; i < v->n && (!v->p[i].n || md_indent(v->p[i]) >= 4); i++)
            vec_push(&in, str_sub(v->p[i], 4, v->p[i].n));
        md_blocks(&in, out, seen, depth + 1);
        buf_puts(out, S("</aside>"));
    }
    vec_free(&in);
    return i;
}

/**
 * Write a heading.
 * @param s (Str)
 * @param out (Buf*)
 * @param seen (MdSeen*)
 * @return (void)
 */
static inline void md_heading(Str s, Buf* out, MdSeen* seen) {
    int level = 0;
    while ((size_t)level < s.n && s.p[level] == '#')
        level++;
    s        = str_trim(str_sub(s, (size_t)level, s.n));
    size_t n = s.n;
    while (n && s.p[n - 1] == '#')
        n--;
    if (n < s.n && (!n || s.p[n - 1] == ' '))
        s = str_trim(str_sub(s, 0, n));
    buf_printf(out, "<h%d>", level);
    md_line(s, out, seen);
    buf_printf(out, "</h%d>", level);
}

/**
 * Read lines as blocks.
 * @param v (const MdLines*)
 * @param out (Buf*)
 * @param seen (MdSeen*)
 * @param depth (int)
 * @return (void)
 */
static inline void md_blocks(const MdLines* v, Buf* out, MdSeen* seen, int depth) {
    char sign;
    int number;
    for (size_t i = 0; i < v->n && depth < MD_DEEP;) {
        const Str s = v->p[i];
        if (!str_trim(s).n) {
            i++;
            continue;
        }
        const size_t table = md_table(v, i, out, seen);
        if (table > i)
            i = table;
        else if (md_is_fence(s))
            i = md_fence(v, i, out);
        else if (s.p[0] == '#' && md_begins(s)) {
            md_heading(s, out, seen);
            i++;
        } else if (md_is_rule(s)) {
            buf_puts(out, S("<hr>"));
            i++;
        } else if (s.p[0] == '>' || (str_starts(s, S("[^")) && str_find(s, S("]: ")) > 0))
            i = md_inner(v, i, out, seen, depth);
        else if (md_marker(s, &sign, &number))
            i = md_list(v, i, out, seen, depth);
        else {
            Buf para = {0};
            seen->indented += md_indent(s) > 3;
            for (; i < v->n && str_trim(v->p[i]).n && (!para.n || !md_begins(v->p[i])); i++) {
                if (para.n)
                    buf_putc(&para, '\n');
                buf_puts(&para, str_trim(v->p[i]));
            }
            buf_puts(out, S("<p>"));
            md_line(buf_str(&para), out, seen);
            buf_puts(out, S("</p>"));
            buf_free(&para);
        }
    }
}

/**
 * Read Markdown.
 * @param md (Str)
 * @param out (Buf*) gets HTML
 * @return (MdSeen)
 */
static inline MdSeen md_read(Str md, Buf* out) {
    MdLines v   = {0};
    MdSeen seen = {0};
    for (size_t i = 0; i < md.n;) {
        const char* nl   = memchr(md.p + i, '\n', md.n - i);
        const size_t end = nl ? (size_t)(nl - md.p) : md.n;
        vec_push(&v, str_sub(md, i, end));
        i = end + 1;
    }
    md_blocks(&v, out, &seen, 0);
    vec_free(&v);
    return seen;
}

/**
 * Make an empty document that has an address.
 * @return (Document*)
 */
static inline Document* md_document(void) {
    const Str url = S("https://a.example/");
    Document* d   = doc_new(true);
    free((char*)d->url.p);
    free((char*)d->base_url.p);
    d->url      = str_n(str_dupz(url), url.n);
    d->base_url = str_n(str_dupz(url), url.n);
    return d;
}
#endif
