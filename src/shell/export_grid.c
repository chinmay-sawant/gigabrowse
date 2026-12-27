#include "export.h"
#include "import.h"
#include "layout.h"
#include <stdio.h>

enum { GROUPS_DEEP = 8, KEY_MOST = 300 };

typedef struct GridReader {
    Grid* g;
    u32* until;
    u32 width;
    size_t group;
} GridReader;

/**
 * Tell whether an element has one of two roles.
 * @param e (const Element*)
 * @param a (Str)
 * @param b (Str)
 * @return (bool)
 */
static bool has_role(const Element* e, Str a, Str b) {
    const Str role = el_get(e, A_role);
    return role.n && (str_ieq(role, a) || str_ieq(role, b));
}

/**
 * Tell whether an element is a table, by its tag or by what it says to assistive technology.
 * @param e (const Element*)
 * @return (bool)
 */
bool grid_is_table(const Element* e) {
    return el_is(&e->n, T_table) || has_role(e, S("table"), S("grid")) ||
           has_role(e, S("treegrid"), S("treegrid"));
}

/**
 * Read a number from one of two attributes.
 * @param e (const Element*)
 * @param name (Atom)
 * @param aria (Atom)
 * @param most (u32)
 * @param none (u32) what it is without one
 * @return (u32)
 */
static u32 number(const Element* e, Atom name, Atom aria, u32 most, u32 none) {
    Str s = str_trim(el_get(e, el_has(e, name) ? name : aria));
    u32 v = 0;
    if (!s.n || !ch_digit(s.p[0]))
        return none;
    for (size_t i = 0; i < s.n && ch_digit(s.p[i]); i++)
        v = MIN(v * 10 + (u32)(s.p[i] - '0'), most);
    return v;
}

/**
 * Tell whether an element is a cell.
 * @param e (const Element*)
 * @param head (bool*) set: it is a heading
 * @return (bool)
 */
static bool is_cell(const Element* e, bool* head) {
    *head = el_is(&e->n, T_th) || has_role(e, S("columnheader"), S("rowheader"));
    return *head || el_is(&e->n, T_td) || has_role(e, S("cell"), S("gridcell"));
}

/**
 * Put a cell at the next free place of the last row.
 * @param r (GridReader*)
 * @param e (Element*)
 * @param head (bool)
 * @param col (u32*) where to look from; moved behind the cell
 * @return (void)
 */
static void add_cell(GridReader* r, Element* e, bool head, u32* col) {
    Grid* g       = r->g;
    const u32 row = g->rows - 1;
    while (*col < r->width && r->until[*col] > row)
        (*col)++;
    const u32 want = number(e, A_colspan, ATOM("aria-colspan"), 1000, 1);
    const u32 down = number(e, A_rowspan, ATOM("aria-rowspan"), 65534, 1);
    if (*col >= EXPORT_COLS_MOST)
        return;
    u32 cols = CLAMP(want, 1, EXPORT_COLS_MOST - *col);
    if (*col + cols > r->width) {
        r->until = xrealloc(r->until, (*col + cols) * sizeof *r->until);
        memset(r->until + r->width, 0, (*col + cols - r->width) * sizeof *r->until);
        r->width = *col + cols;
    }
    for (u32 i = 0; i < cols; i++)
        if (r->until[*col + i] > row)
            cols = i;
    const u32 rows = down ? down : EXPORT_CELLS_MOST;
    for (u32 i = 0; i < cols; i++)
        r->until[*col + i] = row + rows;
    vec_push(
        &g->v,
        ((GridCell){.row = row, .col = *col, .rows = rows, .cols = cols, .head = head, .e = e}));
    *col += cols;
    g->cols = MAX(g->cols, *col);
}

/**
 * Add a row with its cells.
 * @param r (GridReader*)
 * @param in (Element*)
 * @return (void)
 */
static void add_row(GridReader* r, Element* in) {
    Grid* g         = r->g;
    u32 col         = 0;
    const u32 wide  = g->cols;
    const size_t at = g->v.n;
    g->rows++;
    for (Node* n = flat_first(&in->n); n; n = flat_next(n)) {
        bool head;
        Element* e = as_el(n);
        if (e && is_cell(e, &head) && !export_hidden(e))
            add_cell(r, e, head, &col);
    }
    g->much = (u64)g->rows * g->cols > EXPORT_CELLS_MOST;
    if (g->much || g->v.n == at) {
        g->rows--;
        g->cols = wide;
        g->v.n  = at;
    }
}

/**
 * End a group of rows: no cell reaches out of it.
 * @param r (GridReader*)
 * @return (void)
 */
static void end_group(GridReader* r) {
    Grid* g = r->g;
    for (size_t i = r->group; i < g->v.n; i++)
        g->v.p[i].rows = MIN(g->v.p[i].rows, g->rows - g->v.p[i].row);
    for (u32 i = 0; i < r->width; i++)
        r->until[i] = 0;
    r->group = g->v.n;
}

/**
 * Add the rows in an element, in the order in which they show: headings first, sums last.
 * @param r (GridReader*)
 * @param in (Element*)
 * @param depth (int)
 * @return (void)
 */
static void add_rows(GridReader* r, Element* in, int depth) {
    const bool native = el_is(&in->n, T_table);
    for (int turn = 0; turn < (native ? 3 : 1); turn++)
        for (Node* n = flat_first(&in->n); n; n = flat_next(n)) {
            Element* e = as_el(n);
            if (!e || export_hidden(e))
                continue;
            const int when = el_is(n, T_thead) ? 0 : el_is(n, T_tfoot) ? 2 : 1;
            if (native && when != turn)
                continue;
            if (r->g->much)
                return;
            if (el_is(n, T_tr) || has_role(e, S("row"), S("row")))
                add_row(r, e);
            else if (grid_is_table(e) || depth >= GROUPS_DEEP || el_is(n, T_caption))
                continue;
            else if (el_is(n, T_thead) || el_is(n, T_tbody) || el_is(n, T_tfoot)) {
                end_group(r);
                add_rows(r, e, depth + 1);
                end_group(r);
                r->g->heads = turn == 0 ? r->g->rows : r->g->heads;
            } else if (!native)
                add_rows(r, e, depth + 1);
        }
}

/**
 * Count the rows on top that have only headings, where the table does not say it.
 * @param g (Grid*)
 * @return (void)
 */
static void find_heads(Grid* g) {
    size_t i = 0;
    while (g->heads < g->rows) {
        bool all = false;
        for (; i < g->v.n && g->v.p[i].row == g->heads; i++) {
            if (!g->v.p[i].head)
                return;
            all = true;
        }
        if (!all)
            return;
        g->heads++;
    }
    g->heads = MIN(g->heads, g->rows > 1 ? g->rows - 1 : g->rows);
}

/**
 * Read which cells a table has, and where they are.
 * @param g (Grid*) empty
 * @param table (Element*)
 * @return (void)
 */
void grid_read(Grid* g, Element* table) {
    GridReader r            = {.g = g};
    const ComputedStyle* cs = table->style;
    add_rows(&r, table, 0);
    end_group(&r);
    if (!g->heads)
        find_heads(g);
    const u32 said = number(table, ATOM("aria-rowcount"), 0, 1u << 30, 0);
    g->total       = said > g->rows ? said : 0;
    g->rtl         = cs && cs->direction == 1;
    free(r.until);
}

/**
 * Take the texts of the cells and the caption.
 * @param g (Grid*)
 * @param d (Document*)
 * @return (void)
 */
void grid_texts(Grid* g, Document* d) {
    size_t all = 0;
    Buf b      = {0};
    for (size_t i = 0; i < g->v.n; i++) {
        b.n = 0;
        if (all < EXPORT_TEXT_MOST)
            cell_text(d, g->v.p[i].e, &b);
        else
            g->much = true;
        g->v.p[i].text = arena_str(&g->mem, buf_str(&b));
        all += b.n;
    }
    buf_free(&b);
}

/**
 * Free a grid.
 * @param g (Grid*)
 * @return (void)
 */
void grid_free(Grid* g) {
    vec_free(&g->v);
    arena_free(&g->mem);
    *g = (Grid){0};
}

/**
 * Begin to go through the rows.
 * @param w (GridWalk*)
 * @param g (const Grid*)
 * @return (void)
 */
void grid_walk(GridWalk* w, const Grid* g) {
    *w = (GridWalk){.g     = g,
                    .at    = xcalloc(g->cols + 1, sizeof *w->at),
                    .until = xcalloc(g->cols + 1, sizeof *w->until)};
}

/**
 * Find the cells of a row.
 * @param w (GridWalk*)
 * @param row (u32) the one after the last call
 * @return (void)
 */
void grid_row(GridWalk* w, u32 row) {
    const Grid* g = w->g;
    for (u32 i = 0; i < g->cols; i++)
        if (w->until[i] <= row)
            w->at[i] = -1;
    for (; w->next < g->v.n && g->v.p[w->next].row <= row; w->next++) {
        const GridCell* c = &g->v.p[w->next];
        for (u32 i = c->col; i < c->col + c->cols && i < g->cols; i++) {
            w->at[i]    = (int)w->next;
            w->until[i] = c->row + c->rows;
        }
    }
}

/**
 * End going through the rows.
 * @param w (GridWalk*)
 * @return (void)
 */
void grid_walk_free(GridWalk* w) {
    free(w->at);
    free(w->until);
}

/**
 * Tell whether a text that begins with a sign is a number, as "-1,234.50 %" or "+3.2e5" are.
 * @param s (Str)
 * @return (bool)
 */
static bool is_number(Str s) {
    size_t i = 1, digits = 0;
    while (i < s.n && (s.p[i] == ' ' || s.p[i] == '$'))
        i++;
    if (i + 2 < s.n && (!memcmp(s.p + i, "\xE2\x82\xAC", 3) || !memcmp(s.p + i, "\xE2\x82\xB9", 3)))
        i += 3;
    else if (i + 1 < s.n && (!memcmp(s.p + i, "\xC2\xA3", 2) || !memcmp(s.p + i, "\xC2\xA5", 2)))
        i += 2;
    for (; i < s.n && (ch_digit(s.p[i]) || strchr(" .,'", s.p[i])); i++)
        digits += ch_digit(s.p[i]);
    if (digits && i + 1 < s.n && (s.p[i] == 'e' || s.p[i] == 'E')) {
        i += s.p[i + 1] == '-' || s.p[i + 1] == '+' ? 2 : 1;
        while (i < s.n && ch_digit(s.p[i]))
            i++;
    }
    while (i < s.n && (s.p[i] == ' ' || s.p[i] == '%'))
        i++;
    return digits && i == s.n;
}

/**
 * Tell whether a spreadsheet would run a cell as a formula, which can read other cells and send
 * them away. An apostrophe before it makes it text there. Numbers with a sign stay as they are:
 * they are what tables are made of, and one that is text no longer adds up. So does a sign alone,
 * which tables have for "nothing".
 * @param s (Str)
 * @return (bool)
 */
static bool is_formula(Str s) {
    static const char* const wide[] = {"\xEF\xBC\x9D", "\xEF\xBC\x8B", "\xEF\xBC\x8D",
                                       "\xEF\xBC\xA0"};
    if (s.n < 2)
        return false;
    if (s.p[0] == '=' || s.p[0] == '@')
        return true;
    for (size_t i = 0; i < ARRAY_LEN(wide); i++)
        if (str_starts(s, str_c(wide[i])))
            return true;
    return (s.p[0] == '+' || s.p[0] == '-') && !is_number(s);
}

/**
 * Write a cell of CSV.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void csv_cell(Str s, Buf* out) {
    const bool guard = is_formula(s);
    bool quote       = guard || (s.n && (s.p[0] == ' ' || s.p[s.n - 1] == ' '));
    for (size_t i = 0; i < s.n && !quote; i++)
        quote = strchr(",;\"\n\t", s.p[i]) != NULL;
    if (quote)
        buf_putc(out, '"');
    if (guard)
        buf_putc(out, '\'');
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] == '"')
            buf_putc(out, '"');
        buf_putc(out, s.p[i]);
    }
    if (quote)
        buf_putc(out, '"');
}

/**
 * Write a table as CSV (RFC 4180), with the mark by which Excel knows UTF-8. A cell that spans
 * several places is in each of them, so that every row says all it has when they are sorted.
 * @param g (const Grid*)
 * @param out (Buf*)
 * @return (bool) false: it is too long, and not all there
 */
bool grid_put_csv(const Grid* g, Buf* out) {
    GridWalk w;
    grid_walk(&w, g);
    buf_puts(out, S("\xEF\xBB\xBF"));
    u32 row = 0;
    for (; row < g->rows && out->n < EXPORT_TEXT_MOST; row++) {
        grid_row(&w, row);
        for (u32 col = 0; col < g->cols; col++) {
            if (col)
                buf_putc(out, ',');
            csv_cell(w.at[col] < 0 ? S("") : g->v.p[w.at[col]].text, out);
        }
        buf_puts(out, S("\r\n"));
    }
    grid_walk_free(&w);
    return row == g->rows;
}

/**
 * Write a table as text with tabs, which programs without HTML paste into cells.
 * @param g (const Grid*)
 * @param out (Buf*)
 * @return (void)
 */
void grid_put_tabs(const Grid* g, Buf* out) {
    GridWalk w;
    grid_walk(&w, g);
    for (u32 row = 0; row < g->rows; row++) {
        grid_row(&w, row);
        for (u32 col = 0; col < g->cols; col++) {
            const GridCell* c = w.at[col] < 0 ? NULL : &g->v.p[w.at[col]];
            if (col)
                buf_putc(out, '\t');
            if (!c || c->row != row || c->col != col)
                continue;
            if (is_formula(c->text))
                buf_putc(out, '\'');
            for (size_t i = 0; i < c->text.n; i++)
                buf_putc(out, c->text.p[i] == '\n' || c->text.p[i] == '\t' ? ' ' : c->text.p[i]);
        }
        buf_putc(out, '\n');
    }
    grid_walk_free(&w);
}

/**
 * Write a text for HTML.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void html_text(Str s, Buf* out) {
    for (size_t i = 0; i < s.n; i++)
        if (s.p[i] == '<')
            buf_puts(out, S("&lt;"));
        else if (s.p[i] == '>')
            buf_puts(out, S("&gt;"));
        else if (s.p[i] == '&')
            buf_puts(out, S("&amp;"));
        else if (s.p[i] == '\n')
            buf_puts(out, S("<br>"));
        else
            buf_putc(out, s.p[i]);
}

/**
 * Write a table as HTML: its texts, headings and spans.
 * @param g (const Grid*)
 * @param out (Buf*)
 * @return (void)
 */
void grid_put_html(const Grid* g, Buf* out) {
    size_t at = 0;
    buf_printf(out, "<meta charset=\"utf-8\"><table%s>", g->rtl ? " dir=\"rtl\"" : "");
    for (u32 row = 0; row < g->rows; row++) {
        buf_puts(out, S("<tr>"));
        for (; at < g->v.n && g->v.p[at].row == row; at++) {
            const GridCell* c = &g->v.p[at];
            buf_puts(out, c->head ? S("<th") : S("<td"));
            if (c->cols > 1)
                buf_printf(out, " colspan=\"%u\"", c->cols);
            if (c->rows > 1)
                buf_printf(out, " rowspan=\"%u\"", c->rows);
            buf_putc(out, '>');
            if (is_formula(c->text))
                buf_putc(out, '\'');
            html_text(c->text, out);
            buf_puts(out, c->head ? S("</th>") : S("</td>"));
        }
        buf_puts(out, S("</tr>"));
    }
    buf_puts(out, S("</table>"));
}

/**
 * Make the names of the columns, each another one, from the rows of headings.
 * @param g (const Grid*)
 * @param w (GridWalk*) at the first row; moved behind the headings
 * @param mem (Arena*)
 * @return (Str*) malloc'd
 */
static Str* column_names(const Grid* g, GridWalk* w, Arena* mem) {
    Str* names = xcalloc(g->cols + 1, sizeof *names);
    int* last  = xcalloc(g->cols + 1, sizeof *last);
    Map used   = {0};
    Buf b      = {0};
    for (u32 row = 0; row < g->heads; row++) {
        grid_row(w, row);
        for (u32 col = 0; col < g->cols; col++) {
            const int at = w->at[col];
            if (at < 0 || at + 1 == last[col] || !g->v.p[at].text.n || names[col].n > KEY_MOST)
                continue;
            const Str text = str_cut(g->v.p[at].text, KEY_MOST);
            names[col]     = names[col].n ? arena_printf(mem, STR_FMT " / " STR_FMT,
                                                         STR_ARG(names[col]), STR_ARG(text))
                                          : text;
            last[col]      = at + 1;
        }
    }
    for (u32 col = 0; col < g->cols; col++) {
        const Str name = names[col].n ? names[col] : arena_printf(mem, "column_%u", col + 1);
        b.n            = 0;
        buf_puts(&b, name);
        for (size_t n = 2; map_has(&used, buf_str(&b)); n++) {
            const size_t before = (size_t)(uintptr_t)map_get(&used, name);
            n                   = MAX(n, before + 1);
            map_set(&used, name, (void*)(uintptr_t)n);
            b.n = 0;
            buf_printf(&b, STR_FMT " (%zu)", STR_ARG(name), n);
        }
        names[col] = arena_str(mem, buf_str(&b));
        map_set(&used, names[col], (void*)1);
    }
    free(last);
    map_free(&used);
    buf_free(&b);
    return names;
}

/**
 * Write a table as JSON, a row a line: objects named by the headings, or lists where there are
 * none. All values are texts, just as the page has them; "007" and "1,5" are not made into numbers.
 * @param g (const Grid*)
 * @param out (Buf*)
 * @return (bool) false: it is too long, and not all there
 */
bool grid_put_json(const Grid* g, Buf* out) {
    GridWalk w;
    Arena mem = {0};
    grid_walk(&w, g);
    const bool named = g->heads && g->heads < g->rows;
    Str* names       = named ? column_names(g, &w, &mem) : NULL;
    buf_putc(out, '[');
    u32 row = named ? g->heads : 0;
    for (; row < g->rows && out->n < EXPORT_TEXT_MOST; row++) {
        grid_row(&w, row);
        buf_puts(out, row == (named ? g->heads : 0) ? S("\n  ") : S(",\n  "));
        buf_putc(out, named ? '{' : '[');
        for (u32 col = 0; col < g->cols; col++) {
            if (col)
                buf_puts(out, S(", "));
            if (named) {
                json_quote(out, names[col]);
                buf_puts(out, S(": "));
            }
            json_quote(out, w.at[col] < 0 ? S("") : g->v.p[w.at[col]].text);
        }
        buf_putc(out, named ? '}' : ']');
    }
    buf_puts(out, S("\n]\n"));
    free(names);
    arena_free(&mem);
    grid_walk_free(&w);
    return row == g->rows;
}
