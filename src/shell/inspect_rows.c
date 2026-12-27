#include "inspect.h"

const TextStyle T_CODE = {12, 400, true};

enum { ROWS_MAX = 100000, CUT = 600 };

/**
 * Append a line to a list.
 * @param l (IList*)
 * @param kind (IRowKind)
 * @param at (void*)
 * @param depth (int)
 * @return (IRow*) valid until the next one; one that is not shown when there are too many
 */
IRow* irow_add(IList* l, IRowKind kind, void* at, int depth) {
    static IRow spare;
    const IRow r = {
        .kind = (u8)kind, .fold = -1, .box = -1, .indent = 14 * (f32)MIN(depth, 40), .at = at};
    if (l->rows.n >= ROWS_MAX) {
        spare = r;
        return &spare;
    }
    vec_push(&l->rows, r);
    return &vec_last(&l->rows);
}

/**
 * Append a text to a line, cut where nobody would read on.
 * @param r (IRow*)
 * @param s (Str) of the arena of the rows, or one that lives as long
 * @param tone (Ink)
 * @return (void)
 */
void irow_text(IRow* r, Str s, Ink tone) {
    if (s.n && r->nruns < ARRAY_LEN(r->run))
        r->run[r->nruns++] = (IRun){.s = str_cut(s, CUT), .tone = (u8)tone};
}

/**
 * Append a line that only says something.
 * @param l (IList*)
 * @param s (const char*)
 * @param tone (Ink)
 * @return (IRow*)
 */
IRow* irow_note(IList* l, const char* s, Ink tone) {
    IRow* r  = irow_add(l, IR_NOTE, NULL, 0);
    r->plain = true;
    irow_text(r, str_c(s), tone);
    return r;
}

/**
 * Tell whether a text has another one in it, whatever the case; an empty one is in all.
 * @param s (Str)
 * @param what (Str)
 * @return (bool)
 */
bool itext_has(Str s, Str what) {
    for (size_t i = 0; i + what.n <= s.n; i++)
        if (str_ieq(str_sub(s, i, i + what.n), what))
            return true;
    return false;
}

/**
 * Put a text on one line, its white space drawn together.
 * @param a (Arena*)
 * @param s (Str)
 * @return (Str)
 */
Str itext_line(Arena* a, Str s) {
    Buf b    = {0};
    bool gap = false;
    s        = str_trim(s);
    for (size_t i = 0; i < s.n && b.n < CUT; i++) {
        const bool white = s.p[i] == ' ' || s.p[i] == '\n' || s.p[i] == '\t' || s.p[i] == '\r';
        if (white && gap)
            continue;
        buf_putc(&b, white ? ' ' : s.p[i]);
        gap = white;
    }
    Str out = arena_str(a, buf_str(&b));
    buf_free(&b);
    return out;
}

/**
 * Return the part of an address that tells files apart: the file, or the host.
 * @param url (Str)
 * @return (Str)
 */
Str itext_name(Str url) {
    size_t end = 0, from = 0;
    if (str_starts(url, S("data:")))
        return str_cut(url, 40);
    while (end < url.n && url.p[end] != '?' && url.p[end] != '#')
        end++;
    for (size_t i = 0; i + 1 < end; i++)
        if (url.p[i] == '/')
            from = i + 1;
    return str_sub(url, from, url.n);
}

/**
 * Append a text line by line.
 * @param l (IList*)
 * @param s (Str)
 * @param pairs (bool) "name: value" in two tones
 * @return (void)
 */
void irow_lines(IList* l, Str s, bool pairs) {
    while (s.n) {
        ptrdiff_t nl = str_find_ch(s, '\n'), colon;
        Str line     = nl < 0 ? s : str_sub(s, 0, (size_t)nl);
        s            = nl < 0 ? S("") : str_sub(s, (size_t)nl + 1, s.n);
        IRow* r      = irow_add(l, IR_NOTE, NULL, pairs);
        colon        = pairs && line.n ? str_find_ch(str_sub(line, 1, line.n), ':') + 1 : 0;
        if (colon > 0)
            irow_text(r, str_sub(line, 0, (size_t)colon), INK_NAME);
        irow_text(r, str_sub(line, (size_t)MAX(colon, 0), line.n), INK_TEXT);
    }
}

/**
 * Make all lines of the panel in front anew.
 * @param v (Inspect*)
 * @return (void)
 */
void inspect_rows(Inspect* v) {
    v->stale       = false;
    v->left.rows.n = v->right.rows.n = 0;
    v->left.sel                      = v->left.sel == -2 ? -2 : -1;
    arena_free(&v->rows);
    v->rows = (Arena){0};
    inspect_panel(v->pane)->rows(v);
}
