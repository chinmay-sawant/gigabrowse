#include "inspect_text.h"
#include <stdlib.h>
#include <string.h>

enum { DEEP = 60, LONG_LIST = 72 };

/**
 * Free a text.
 * @param t (IText*)
 * @return (void)
 */
void itext_free(IText* t) {
    free(t->text);
    vec_free(&t->lines);
    vec_free(&t->from);
    t->text = NULL;
}

/**
 * Take a text as it is, with spaces for tabs.
 * @param t (IText*) empty
 * @param s (Str)
 * @return (void)
 */
void itext_plain(IText* t, Str s) {
    Buf b = {0};
    vec_push(&t->lines, 0);
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] == '\t')
            buf_puts(&b, S("    "));
        else if (s.p[i] != '\r')
            buf_putc(&b, s.p[i] ? s.p[i] : ' ');
        if (s.p[i] == '\n')
            vec_push(&t->lines, (u32)b.n);
    }
    t->text = str_dupz(buf_str(&b));
    vec_push(&t->lines, (u32)b.n + 1);
    buf_free(&b);
}

/**
 * Return how many lines there are.
 * @param t (const IText*)
 * @return (int)
 */
int itext_count(const IText* t) { return t->lines.n ? (int)t->lines.n - 1 : 0; }

/**
 * Return a line.
 * @param t (const IText*)
 * @param line (int) from 0
 * @return (Str) without its end
 */
Str itext_at(const IText* t, int line) {
    if (line < 0 || line >= itext_count(t))
        return S("");
    const u32 from = t->lines.p[line];
    return (Str){t->text + from, t->lines.p[line + 1] - 1 - from};
}

/**
 * Return where a line begins in the file.
 * @param t (const IText*)
 * @param line (int)
 * @return (IPlace)
 */
IPlace itext_place(const IText* t, int line) {
    if (line >= 0 && (size_t)line < t->from.n)
        return t->from.p[line];
    return (IPlace){MAX(line, 0), 0};
}

/**
 * Find the line that has a place of the file in it.
 * @param t (const IText*)
 * @param p (IPlace)
 * @return (int)
 */
int itext_line_of(const IText* t, IPlace p) {
    size_t lo = 0, hi = t->from.n;
    if (!t->from.n)
        return p.line;
    while (hi - lo > 1) {
        const size_t mid = (lo + hi) / 2;
        const IPlace m   = t->from.p[mid];
        if (m.line < p.line || (m.line == p.line && m.col <= p.col))
            lo = mid;
        else
            hi = mid;
    }
    return (int)lo;
}

typedef struct Nice {
    IText* t;
    Str s;
    Buf out;
    size_t at;
    IPlace here;
    char open[DEEP];
    int depth, blocks;
    char last;
    bool word;
    bool begun;
    bool gap;
    bool head;
    int asks;
    bool css, loop;
} Nice;

/**
 * Go one character on in the file.
 * @param n (Nice*)
 * @return (void)
 */
static void step(Nice* n) {
    const u8 c = (u8)n->s.p[n->at++];
    if (c == '\n')
        n->here = (IPlace){n->here.line + 1, 0};
    else
        n->here.col += (c & 0xC0) != 0x80 ? 1 + (c >= 0xF0) : 0;
}

/**
 * End the line, unless it is empty.
 * @param n (Nice*)
 * @return (void)
 */
static void end_line(Nice* n) {
    if (!n->begun)
        return;
    buf_putc(&n->out, '\n');
    n->begun = false;
}

/**
 * Get ready to write at a place of the file: move a new line in, or leave a gap.
 * @param n (Nice*)
 * @param space (bool) a gap is wanted here
 * @return (void)
 */
static void ready(Nice* n, bool space) {
    if (!n->begun) {
        vec_push(&n->t->lines, (u32)n->out.n);
        vec_push(&n->t->from, n->here);
        for (int i = 0; i < MIN(n->blocks, DEEP); i++)
            buf_puts(&n->out, S("  "));
    } else if (space && n->out.n && n->out.p[n->out.n - 1] != ' ')
        buf_putc(&n->out, ' ');
    n->begun = true;
    n->gap   = false;
}

/**
 * Copy a stretch of the file. What is in a text over several lines keeps them.
 * @param n (Nice*)
 * @param to (size_t)
 * @return (void)
 */
static void copy_to(Nice* n, size_t to) {
    while (n->at < to && n->at < n->s.n) {
        const char c = n->s.p[n->at];
        if (c == '\t')
            buf_puts(&n->out, S("    "));
        else if (c != '\r')
            buf_putc(&n->out, c ? c : ' ');
        step(n);
        if (c == '\n') {
            vec_push(&n->t->lines, (u32)n->out.n);
            vec_push(&n->t->from, n->here);
        }
    }
}

/**
 * Return where a string or a template ends.
 * @param s (Str)
 * @param at (size_t) of its quote
 * @return (size_t) behind it
 */
static size_t string_end(Str s, size_t at) {
    const char quote = s.p[at++];
    int depth        = 0;
    while (at < s.n) {
        const char c = s.p[at];
        if (c == '\\')
            at++;
        else if (quote == '`' && c == '$' && at + 1 < s.n && s.p[at + 1] == '{') {
            depth++;
            at++;
        } else if (depth && c == '{')
            depth++;
        else if (depth && c == '}')
            depth--;
        else if (!depth && c == quote)
            return at + 1;
        else if (quote != '`' && c == '\n')
            return at;
        at++;
    }
    return s.n;
}

/**
 * Return where a regular expression ends.
 * @param s (Str)
 * @param at (size_t) of its slash
 * @return (size_t) behind it and its flags; at: it is none
 */
static size_t regexp_end(Str s, size_t at) {
    bool set = false;
    for (size_t i = at + 1; i < s.n && s.p[i] != '\n'; i++) {
        if (s.p[i] == '\\')
            i++;
        else if (s.p[i] == '[')
            set = true;
        else if (s.p[i] == ']')
            set = false;
        else if (s.p[i] == '/' && !set) {
            for (i++; i < s.n && ch_alpha(s.p[i]);)
                i++;
            return i;
        }
    }
    return at;
}

/**
 * Tell whether a character is part of a word.
 * @param c (char)
 * @return (bool)
 */
static bool in_word(char c) {
    return ch_alpha(c) || ch_digit(c) || c == '_' || c == '$' || c == '#' || (u8)c >= 0x80;
}

/**
 * Copy a word. After some a slash begins a regular expression.
 * @param n (Nice*)
 * @return (void)
 */
static void take_word(Nice* n) {
    static const char* const before[] = {"return", "typeof", "case", "in", "of",   "delete",
                                         "void",   "throw",  "new",  "do", "else", "instanceof"};
    size_t end                        = n->at;
    while (end < n->s.n && (in_word(n->s.p[end]) || (n->css && n->s.p[end] == '-')))
        end++;
    const Str word = str_sub(n->s, n->at, end);
    ready(n, n->gap || (n->last == '}' && !n->css) || n->last == ')');
    copy_to(n, end);
    n->word = true;
    for (size_t i = 0; i < ARRAY_LEN(before); i++)
        n->word &= !str_eq(word, str_c(before[i]));
    n->loop |= str_eq(word, S("for"));
    n->head = str_eq(word, S("if")) || str_eq(word, S("for")) || str_eq(word, S("while")) ||
              str_eq(word, S("switch")) || str_eq(word, S("catch"));
    n->last = 'a';
}

/**
 * Tell whether the braces that begin here have nothing in them.
 * @param n (const Nice*)
 * @return (size_t) behind them, or 0
 */
static size_t empty_braces(const Nice* n) {
    size_t i = n->at + 1;
    while (i < n->s.n && strchr(" \t\r\n", n->s.p[i]))
        i++;
    return i < n->s.n && n->s.p[i] == '}' ? i + 1 : 0;
}

/**
 * Copy an opening bracket.
 * @param n (Nice*)
 * @param c (char)
 * @return (void)
 */
static void take_open(Nice* n, char c) {
    const size_t none = c == '{' ? empty_braces(n) : 0;
    ready(n, c == '{' ? n->last != '(' && n->last != '[' && n->last != '!'
                      : (n->gap && !n->word) || (n->head && !n->css));
    n->head = false;
    copy_to(n, none ? none : n->at + 1);
    if (none) {
        n->last = '}';
        n->word = true;
        return;
    }
    if (n->depth < DEEP)
        n->open[n->depth] = c;
    n->depth++;
    n->word = false;
    n->last = c;
    if (c == '{') {
        n->blocks++;
        end_line(n);
    }
}

/**
 * Copy a closing bracket. After a brace a line ends, unless the statement goes on.
 * @param n (Nice*)
 * @param c (char)
 * @return (void)
 */
static void take_close(Nice* n, char c) {
    n->depth -= n->depth > 0;
    if (c == '}') {
        end_line(n);
        n->blocks -= n->blocks > 0;
    } else if (c == ')')
        n->loop = false;
    ready(n, false);
    copy_to(n, n->at + 1);
    n->last = c;
    n->word = true;
    if (c != '}')
        return;
    size_t next = n->at;
    while (next < n->s.n && strchr(" \t\r\n", n->s.p[next]))
        next++;
    const Str rest = str_sub(n->s, next, n->s.n);
    if (n->css || !(rest.n && strchr(",;).]:?(=&|", rest.p[0])))
        if (n->css || !(str_starts(rest, S("else")) || str_starts(rest, S("catch")) ||
                        str_starts(rest, S("finally")) || str_starts(rest, S("while"))))
            end_line(n);
}

/**
 * Return where a sign ends: an operator can have several characters.
 * @param n (const Nice*)
 * @return (size_t)
 */
static size_t sign_end(const Nice* n) {
    static const char ops[] = "=<>&|?+-*/%^";
    const Str s             = n->s;
    size_t end              = n->at + 1;
    if (n->css || !strchr(ops, s.p[n->at]))
        return end;
    while (end < s.n && s.p[end] && s.p[end] != '/' && (strchr(ops, s.p[end]) || s.p[end] == '!'))
        end++;
    return end;
}

/**
 * End the line behind a comma or a semicolon where that reads best, or leave a gap.
 * @param n (Nice*)
 * @param c (char)
 * @param in_ (char) the bracket around it
 * @return (void)
 */
static void after_mark(Nice* n, char c, char in_) {
    const bool longish = n->out.n - vec_last(&n->t->lines) > LONG_LIST && !n->css;
    if (c == ';' ? !(n->loop && in_ == '(') : c == ',' && !n->css && (in_ == '{' || longish))
        end_line(n);
    else if (c != ':' || in_ == '{')
        buf_putc(&n->out, ' ');
}

/**
 * Copy a sign: an operator, a comma, a semicolon.
 * @param n (Nice*)
 * @param c (char)
 * @return (void)
 */
static void take_sign(Nice* n, char c) {
    const char in_    = n->depth && n->depth <= DEEP ? n->open[n->depth - 1] : '{';
    const size_t end  = sign_end(n);
    const Str sign    = str_sub(n->s, n->at, end);
    const bool ends   = c == ':' && n->asks > 0 && !n->css;
    const bool mark   = !ends && (c == ',' || c == ';' || c == ':');
    const bool lone   = str_eq(sign, S("++")) || str_eq(sign, S("--"));
    const bool op     = !n->css && !mark && c != '.' && c != '!' && c != '~' && c != '@';
    const bool spaced = op && n->word && !lone && !str_eq(sign, S("?."));
    ready(n, spaced || (n->css && n->gap && !mark));
    copy_to(n, end);
    n->last = c;
    n->word = lone && n->word;
    n->asks = c == ';' ? 0 : n->asks + str_eq(sign, S("?")) - ends;
    if (mark)
        after_mark(n, c, in_);
    else if (spaced)
        buf_putc(&n->out, ' ');
}

/**
 * Copy a comment.
 * @param n (Nice*)
 * @return (bool) false: there is none
 */
static bool take_comment(Nice* n) {
    const Str rest = str_sub(n->s, n->at, n->s.n);
    if (!n->css && str_starts(rest, S("//"))) {
        const ptrdiff_t nl = str_find_ch(rest, '\n');
        ready(n, true);
        copy_to(n, nl < 0 ? n->s.n : n->at + (size_t)nl);
        end_line(n);
        return true;
    }
    if (!str_starts(rest, S("/*")))
        return false;
    const ptrdiff_t end = str_find(rest, S("*/"));
    ready(n, true);
    copy_to(n, end < 0 ? n->s.n : n->at + (size_t)end + 2);
    n->gap = true;
    return true;
}

/**
 * Go over white space. A statement can end with its line, without a semicolon.
 * @param n (Nice*)
 * @param c (char)
 * @return (void)
 */
static void take_gap(Nice* n, char c) {
    const bool block = !n->depth || (n->depth <= DEEP && n->open[n->depth - 1] == '{');
    if (c == '\n' && !n->css && n->begun && (n->word || n->last == '}') && block)
        end_line(n);
    n->gap = true;
    step(n);
}

/**
 * Copy what is to stay as it is: a string, a template, a regular expression.
 * @param n (Nice*)
 * @param c (char)
 * @return (bool) false: there is none
 */
static bool take_whole(Nice* n, char c) {
    const bool text  = c == '"' || c == '\'' || (c == '`' && !n->css);
    const size_t end = text                              ? string_end(n->s, n->at)
                       : c == '/' && !n->css && !n->word ? regexp_end(n->s, n->at)
                                                         : n->at;
    if (end <= n->at)
        return false;
    ready(n, n->gap && n->last != '(');
    copy_to(n, end);
    n->word = true;
    n->last = c;
    return true;
}

/**
 * Lay a script or a style sheet out anew.
 * @param t (IText*) empty
 * @param s (Str)
 * @param css (bool)
 * @return (void)
 */
void itext_nice(IText* t, Str s, bool css) {
    Nice n = {.t = t, .s = s, .css = css};
    while (n.at < s.n) {
        const char c = s.p[n.at];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            take_gap(&n, c);
        else if (take_comment(&n) || take_whole(&n, c))
            continue;
        else if (in_word(c))
            take_word(&n);
        else if (c == '(' || c == '[' || c == '{')
            take_open(&n, c);
        else if (c == ')' || c == ']' || c == '}')
            take_close(&n, c);
        else
            take_sign(&n, c);
    }
    end_line(&n);
    if (!t->lines.n) {
        vec_push(&t->lines, 0);
        vec_push(&t->from, ((IPlace){0, 0}));
        buf_putc(&n.out, '\n');
    }
    vec_push(&t->lines, (u32)n.out.n);
    t->text = str_dupz(buf_str(&n.out));
    buf_free(&n.out);
}
