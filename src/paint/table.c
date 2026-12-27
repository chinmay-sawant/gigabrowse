#include "internal.h"

/**
 * css-tables 3.7: the background of a column or column group shows in the cells that start there,
 * but is positioned in the whole.
 * @param p (Painter*)
 * @param col (const Box*)
 * @param x (f32)
 * @param y (f32)
 * @param cell (Rect)
 * @return (void)
 */
static void behind_cell(Painter* p, const Box* col, f32 x, f32 y, Rect cell) {
    if (!pt_visible(col) || (!pt_seen(col->cs->bg_color) && !col->cs->nbg && !col->cs->nbox_shadow))
        return;
    for (const Box* q = col; q->kind != BOX_TABLE; q = q->parent) {
        x += q->x;
        y += q->y;
    }
    BoxGeom g = pt_geom(p, col, (Rect){x, y, col->w, col->h}, true, true);
    canvas_save(p->c);
    canvas_clip_rect(p->c, cell);
    pt_decorate(p, col, col->cs, &g, true);
    canvas_restore(p->c);
}

/**
 * Paint the backgrounds of columns and column groups behind the cells of the table t at x, y.
 * @param p (Painter*)
 * @param t (const Box*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void pt_table_columns(Painter* p, const Box* t, f32 x, f32 y) {
    const TableParts* m = t->ext;
    if (!m || p->text_only)
        return;
    for (int i = 0; i < m->ncells; i++) {
        const Box *c = m->cells[i].cell, *col = m->cells[i].col;
        f32 cx = x, cy = y;
        for (const Box* q = c; q != t && q; q = q->parent) {
            cx += q->x;
            cy += q->y;
        }
        const Rect r = pt_snap(p, (Rect){cx, cy, c->w, c->h});
        if (rect_empty(r) || !pt_meets(p->cull, r) || pt_hidden_cell(c))
            continue;
        if (col->parent->kind == BOX_TABLE_COL)
            behind_cell(p, col->parent, x, y, r);
        behind_cell(p, col, x, y, r);
    }
}

/**
 * Paint the collapsed borders of the table t at x, y; inset and outset as ridge and groove.
 * @param p (Painter*)
 * @param t (const Box*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void pt_table_edges(Painter* p, const Box* t, f32 x, f32 y) {
    const TableParts* m = t->ext;
    static const f32 square[BOX_CORNERS];
    if (!m || p->text_only)
        return;
    for (int i = 0; i < m->nedges; i++) {
        const TableEdge* e      = &m->edges[i];
        const ComputedStyle* cs = e->from->cs;
        const Rect r            = pt_snap(p, pt_at(e->r, x, y));
        if (rect_empty(r) || !pt_meets(p->cull, r) || cs->visibility != VIS_VISIBLE)
            continue;
        u8 s = cs->border_s[e->side];
        if (s == BS_INSET)
            s = BS_RIDGE;
        else if (s == BS_OUTSET)
            s = BS_GROOVE;
        const int at = e->vertical ? SIDE_LEFT : SIDE_TOP;
        f32 w[4]     = {0};
        u8 st[4]     = {0};
        Color c[4]   = {0};
        w[at]        = e->vertical ? r.w : r.h;
        st[at]       = s;
        c[at]        = cs->border_c[e->side];
        pt_ring(p, r, square, w, st, c);
    }
}

/**
 * Paint the lines between the columns of a multicol box at x, y.
 * @param p (Painter*)
 * @param b (const Box*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void pt_column_rules(Painter* p, const Box* b, f32 x, f32 y) {
    static const f32 square[BOX_CORNERS];
    const ColumnRules* m    = b->ext;
    const ComputedStyle* cs = b->cs;
    if (!pt_seen(cs->col_rule_c))
        return;
    for (int i = 0; i < m->n; i++) {
        const Rect r = pt_snap(p, pt_at(m->r[i], x, y));
        if (rect_empty(r) || !pt_meets(p->cull, r))
            continue;
        const int at = cs->writing_mode == 0 ? SIDE_LEFT : SIDE_TOP;
        f32 w[4]     = {0};
        u8 st[4]     = {0};
        Color c[4]   = {0};
        w[at]        = at == SIDE_LEFT ? r.w : r.h;
        st[at]       = cs->col_rule_s == BS_INSET    ? BS_RIDGE
                       : cs->col_rule_s == BS_OUTSET ? BS_GROOVE
                                                     : cs->col_rule_s;
        c[at]        = cs->col_rule_c;
        pt_ring(p, r, square, w, st, c);
    }
}
