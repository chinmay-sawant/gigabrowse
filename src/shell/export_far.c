#include "export.h"

enum { INFO_MOST = 2000 };

/**
 * Tell whether a place in a document is behind another one.
 * @param a (DomPoint)
 * @param b (DomPoint) in the same tree
 * @return (bool)
 */
static bool comes_after(DomPoint a, DomPoint b) {
    if (a.node == b.node)
        return a.off > b.off;
    for (const Node* n = b.node; n; n = n->parent)
        if (n->parent == a.node)
            return a.off > node_index(n);
    for (const Node* n = a.node; n; n = n->parent)
        if (n->parent == b.node)
            return b.off <= node_index(n);
    return (node_compare_position(a.node, b.node) & 2) != 0;
}

/**
 * Find what is selected in a tab: in the document that has the keyboard, as copying does.
 * @param p (Page*)
 * @param out (ExportRange*)
 * @return (Document*) or NULL when nothing is
 */
static Document* selected(Page* p, ExportRange* out) {
    Page* in   = page_with_focus(p);
    DomPoint a = {0}, b = {0};
    in = in ? in : p;
    page_selection(in, &a, &b);
    if (!a.node || !b.node || (a.node == b.node && a.off == b.off) || a.node->doc != b.node->doc ||
        node_root(a.node) != node_root(b.node))
        return NULL;
    *out = comes_after(a, b) ? (ExportRange){b, a} : (ExportRange){a, b};
    return a.node->doc;
}

/**
 * Make one line of clean text of what stands above an article.
 * @param b (Buf*)
 * @return (Str) borrowed from it
 */
static Str one_line(Buf* b) {
    MdLine l = {0};
    line_text(&l, PIECE_TEXT, buf_str(b), 0, 0);
    b->n = 0;
    line_plain(&l, b);
    line_free(&l);
    return str_cut(buf_str(b), INFO_MOST);
}

/**
 * Read a page, its selection or a table of it.
 * @param p (Page*) the tab, not far
 * @param what (ExportWhat)
 * @param out (Export*) free with export_free
 * @return (void)
 */
void export_make(Page* p, ExportWhat what, Export* out) {
    ExportRange range;
    bool ok = false, much = false;
    *out = (Export){.what = what, .state = EXPORT_NOTHING};
    page_update_rendering(p);
    Document* d = page_document(p);
    if (what == EXPORT_TABLE) {
        Element* table = page_context_table(p);
        if (table) {
            grid_read(&out->grid, table);
            grid_texts(&out->grid, table->n.doc);
        }
        ok = out->grid.v.n > 0;
    } else if (what == EXPORT_SELECTION) {
        d  = selected(p, &range);
        ok = d && export_range(d, &range, &out->hold, &much);
    } else if (d) {
        out->article = export_article(d, what == EXPORT_ARTICLE, &out->info, &out->hold, &much);
        ok           = out->article || (!much && export_whole(d, &out->hold, &much));
    }
    out->state  = ok ? EXPORT_DONE : much ? EXPORT_MUCH : EXPORT_NOTHING;
    out->text   = buf_str(&out->hold);
    out->title  = one_line(&out->info.title);
    out->byline = one_line(&out->info.byline);
    out->date   = one_line(&out->info.date);
}

/**
 * Free what export_make or export_pack made.
 * @param e (Export*)
 * @return (void)
 */
void export_free(Export* e) {
    grid_free(&e->grid);
    art_info_free(&e->info);
    buf_free(&e->hold);
    *e = (Export){0};
}

/**
 * Tell whether the cells of a table that was read lie one behind the other within it.
 * @param g (const Grid*)
 * @return (bool)
 */
static bool fits(const Grid* g) {
    if (g->cols > EXPORT_COLS_MOST || (u64)g->rows * g->cols > EXPORT_CELLS_MOST ||
        g->heads > g->rows)
        return false;
    for (size_t i = 0; i < g->v.n; i++) {
        const GridCell *c = &g->v.p[i], *before = i ? c - 1 : NULL;
        if (!c->rows || !c->cols || c->row >= g->rows || c->rows > g->rows - c->row ||
            c->col >= g->cols || c->cols > g->cols - c->col)
            return false;
        if (before && (before->row > c->row ||
                       (before->row == c->row && before->col + before->cols > c->col)))
            return false;
    }
    return true;
}

/**
 * Write or read a table.
 * @param p (Pack*)
 * @param g (Grid*)
 * @return (void)
 */
static void pack_grid(Pack* p, Grid* g) {
    const u32 n = pack_u32(p, (u32)g->v.n, EXPORT_CELLS_MOST);
    PACK_NUM(p, g->rows, EXPORT_CELLS_MOST);
    PACK_NUM(p, g->cols, EXPORT_COLS_MOST);
    PACK_NUM(p, g->heads, EXPORT_CELLS_MOST);
    PACK_NUM(p, g->total, 1u << 30);
    PACK_FLAG(p, g->rtl);
    PACK_FLAG(p, g->much);
    for (u32 i = 0; i < n && !p->bad; i++) {
        if (!p->out)
            vec_push(&g->v, (GridCell){0});
        GridCell* c = &g->v.p[i];
        PACK_NUM(p, c->row, EXPORT_CELLS_MOST);
        PACK_NUM(p, c->col, EXPORT_COLS_MOST);
        PACK_NUM(p, c->rows, EXPORT_CELLS_MOST);
        PACK_NUM(p, c->cols, EXPORT_COLS_MOST);
        PACK_FLAG(p, c->head);
        pack_text(p, &c->text);
    }
    p->bad |= !p->out && !fits(g);
}

/**
 * Write what a page gave, or read it.
 * @param p (Pack*)
 * @param e (Export*)
 * @return (void)
 */
void export_pack(Pack* p, Export* e) {
    PACK_NUM(p, e->ticket, UINT32_MAX);
    PACK_NUM(p, e->what, EXPORT_KINDS - 1);
    PACK_NUM(p, e->state, EXPORT_STATES - 1);
    PACK_FLAG(p, e->article);
    pack_text(p, &e->title);
    pack_text(p, &e->byline);
    pack_text(p, &e->date);
    pack_text(p, &e->text);
    pack_grid(p, &e->grid);
}

/**
 * Write the question for a renderer.
 * @param ticket (u32)
 * @param what (ExportWhat)
 * @param out (Buf*)
 * @return (void)
 */
void export_ask(u32 ticket, ExportWhat what, Buf* out) {
    Pack p = {.out = out};
    pack_u32(&p, ticket, UINT32_MAX);
    pack_u32(&p, what, EXPORT_KINDS - 1);
}

/**
 * In a renderer: the browser wants something of a page.
 * @param p (Page*)
 * @param ask (Str)
 * @return (void)
 */
void export_asked(Page* p, Str ask) {
    Pack in               = {.in = ask};
    const u32 ticket      = pack_u32(&in, 0, UINT32_MAX);
    const ExportWhat what = (ExportWhat)pack_u32(&in, 0, EXPORT_KINDS - 1);
    if (in.bad)
        return;
    Export e;
    Buf b = {0};
    export_make(p, what, &e);
    e.ticket = ticket;
    export_pack(&(Pack){.out = &b}, &e);
    page_host_ask(p, HOST_EXPORT, buf_str(&b), NULL);
    buf_free(&b);
    export_free(&e);
}
