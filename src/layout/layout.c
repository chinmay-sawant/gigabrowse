#include "internal.h"

/**
 * Drop the boxes of a node that is freed or moved to another document.
 * @param ud (void*)
 * @param n (Node*)
 * @return (void)
 */
static void on_freed(void* ud, Node* n) {
    Layout* L = ud;
    if (!L->root)
        return;
    if (n->box && n->box != L->root) {
        LBox *b = n->box, *c = ly_container(b);
        LBox* under = LB(b->b.prev);
        if (b->next_piece)
            ly_box_free(L, b->next_piece);
        if (under && under->b.node == n && under->b.pseudo == PSEUDO_BACKDROP + 1)
            ly_box_free(L, under);
        if (c) {
            ly_lines_drop(c);
            c->ifc_dirty = true;
            ly_dirty(L, c);
        }
        ly_box_free(L, b);
        if (L->relinked)
            L->order.n = L->oofs.n = L->sticky.n = L->tables.n = 0;
        L->tree_changed = true;
    } else
        for (size_t i = 0; i < L->loose.n; i++)
            if (L->loose.p[i] == n) {
                L->relinked = true;
                while (L->root->b.first)
                    ly_box_free(L, LB(L->root->b.first));
                ly_lines_drop(L->root);
                ly_ifc_free(L->root);
                L->order.n = L->oofs.n = L->sticky.n = L->loose.n = 0;
                L->placed.n = L->kept.n = L->stale.n = 0;
                L->all                               = true;
                return;
            }
}

/**
 * Free all merged ::first-line and ::first-letter styles.
 * @param L (Layout*)
 * @return (void)
 */
void ly_merged_free(Layout* L) {
    for (size_t i = L->merged.n; i-- > 0;) {
        Merged* m = &L->merged.p[i];
        free(m->out);
        style_unref(m->cs);
        style_unref(m->block);
        style_unref(m->line);
    }
    vec_free(&L->merged);
    free(L->merged_at.head);
    L->merged_at = (Chains){0};
}

/**
 * Create a layout that observes d; everything is borrowed. Free it with layout_free().
 * @param d (Document*)
 * @param se (StyleEngine*)
 * @param fs (FontSet*)
 * @param h (const LayoutHooks*)
 * @return (Layout*)
 */
Layout* layout_new(Document* d, StyleEngine* se, FontSet* fs, const LayoutHooks* h) {
    Layout* L = xcalloc(1, sizeof *L);
    text_init();
    L->doc = d;
    L->se  = se;
    L->fs  = fs;
    if (h)
        L->hooks = *h;
    L->vw      = 1280;
    L->vh      = 720;
    L->sb_size = 15;
    L->all     = true;
    doc_observe(d, (DomObserver){.ud = L, .node_freed = on_freed, .moved_out = on_freed});
    return L;
}

/**
 * Free a layout with all its boxes; NULL is fine.
 * @param L (Layout*)
 * @return (void)
 */
void layout_free(Layout* L) {
    if (!L)
        return;
    doc_unobserve(L->doc, L);
    L->relinked = true;
    if (L->root)
        ly_box_free(L, L->root);
    for (size_t i = 0; i < L->nrot; i++) {
        free(L->rot[i].rot);
        style_unref(L->rot[i].base);
    }
    free(L->rot);
    free(L->rot_at.head);
    ly_merged_free(L);
    vec_free(&L->order);
    vec_free(&L->oofs);
    vec_free(&L->grafts);
    vec_free(&L->anchors);
    vec_free(&L->sticky);
    vec_free(&L->tables);
    vec_free(&L->placed);
    vec_free(&L->kept);
    vec_free(&L->stale);
    vec_free(&L->news);
    vec_free(&L->loose);
    ly_pages_free(L);
    vec_free(&L->turned);
    arena_free(&L->tmp);
    arena_free(&L->font_mem);
    free(L);
}

/**
 * Set the viewport size in px and whether scrollbars take room; marks what depends on it.
 * @param L (Layout*)
 * @param w (f32)
 * @param h (f32)
 * @param classic (bool)
 * @return (void)
 */
void layout_set_viewport(Layout* L, f32 w, f32 h, bool classic) {
    w = isfinite(w) ? CLAMP(w, 0, 1e6f) : 0;
    h = isfinite(h) ? CLAMP(h, 0, 1e6f) : 0;
    if (L->vw == w && L->vh == h && L->classic_sb == classic)
        return;
    if (L->root) {
        ly_dirty(L, L->root);
        ly_order(L);
        for (size_t i = 0; i < L->order.n; i++)
            if (L->classic_sb != classic || L->order.p[i]->orth)
                ly_dirty(L, L->order.p[i]);
    }
    L->vw         = w;
    L->vh         = h;
    L->classic_sb = classic;
}

/**
 * Return the viewport box, or NULL before the first layout.
 * @param L (Layout*)
 * @return (Box*)
 */
Box* layout_root(Layout* L) { return L->laid_out && L->root ? &L->root->b : NULL; }

/**
 * Return a number that changes when a box gets a style that names an image.
 * @param L (const Layout*)
 * @return (u32)
 */
u32 layout_images_version(const Layout* L) { return L->images_version; }

/**
 * Return a number that changes with the box tree and its geometry.
 * @param L (const Layout*)
 * @return (u32)
 */
u32 layout_version(const Layout* L) { return L->version; }

/**
 * Return one of the boxes that got a style or text since they were last asked for, each of which
 * comes once; NULL when that was all.
 * @param L (Layout*)
 * @return (Box*)
 */
Box* layout_next_new(Layout* L) {
    while (L->news_at < L->news.n) {
        LBox* b = L->news.p[L->news_at++];
        if (!b)
            continue;
        b->news = 0;
        return &b->b;
    }
    L->news_at = L->news.n = 0;
    return NULL;
}

/**
 * Return a number that changes when what paints in which order may have changed.
 * @param L (const Layout*)
 * @return (u32)
 */
u32 layout_tree_version(const Layout* L) { return L->tree_version; }

/**
 * Return the document that is laid out.
 * @param L (const Layout*)
 * @return (Document*)
 */
Document* layout_document(const Layout* L) { return L->doc; }

/**
 * Return the style engine in use.
 * @param L (const Layout*)
 * @return (StyleEngine*)
 */
StyleEngine* layout_styles(const Layout* L) { return L->se; }

/**
 * Return the font set in use.
 * @param L (const Layout*)
 * @return (FontSet*)
 */
FontSet* layout_fonts(const Layout* L) { return L->fs; }

/**
 * Return the box of a node, or NULL when it is not rendered.
 * @param n (Node*)
 * @return (Box*)
 */
Box* box_of(Node* n) { return n ? n->box : NULL; }

/**
 * Scrollbars of overflow: auto show up only after a first layout; adding one may need another
 * round. Taking one away is tried in the first round only, so that this ends.
 * @param L (Layout*)
 * @param round (int)
 * @return (bool)
 */
static bool scrollbars_changed(Layout* L, int round) {
    bool any = false;
    ly_order(L);
    for (size_t i = 0; i < L->order.n; i++) {
        LBox* b = L->order.p[i];
        if (!ly_is_scroller(b) || b->b.is_replaced || b->ls->scrollbar_width == 2)
            continue;
        u8 ox = b->wm ? b->ovf_y : b->ovf_x, oy = b->wm ? b->ovf_x : b->ovf_y;
        Rect p = box_padding_rect(&b->b), o = b->b.overflow;
        bool has_v = b->b.sb_w > 0, has_h = b->b.sb_h > 0;
        bool v = oy == OVF_AUTO &&
                 (ly_scrolls_up(b) ? o.y < p.y - 0.5f : o.y + o.h > p.y + p.h + 0.5f),
             h = ox == OVF_AUTO &&
                 (ly_scrolls_left(b) ? o.x < p.x - 0.5f : o.x + o.w > p.x + p.w + 0.5f);
        bool dirty = false;
        if (oy == OVF_AUTO && v != has_v && (v || round == 0) && !(b->ls->scrollbar_gutter & 1)) {
            b->b.sb_w = v ? 1 : 0;
            dirty     = true;
        }
        if (ox == OVF_AUTO && h != has_h && (h || round == 0)) {
            b->b.sb_h = h ? 1 : 0;
            dirty     = true;
        }
        if (dirty) {
            ly_dirty(L, b);
            any = true;
        }
    }
    return any;
}

/**
 * Make the poll function known.
 * @param L (Layout*)
 * @param stop (bool (*)(void* ud)) NULL: a layout always runs to its end
 * @param ud (void*)
 * @return (void)
 */
void layout_set_poll(Layout* L, bool (*stop)(void* ud), void* ud) {
    L->poll    = stop;
    L->poll_ud = ud;
}

/**
 * Tell whether a layout was ended early, so that there are no boxes.
 * @param L (const Layout*)
 * @return (bool)
 */
bool layout_stopped(const Layout* L) { return L->stopped; }

/**
 * Free the boxes of a layout that was ended early, as half of them have no place.
 * @param L (Layout*)
 * @return (void)
 */
static void drop_boxes(Layout* L) {
    L->relinked = true;
    if (L->root)
        ly_box_free(L, L->root);
    L->root    = NULL;
    L->order.n = L->oofs.n = L->sticky.n = L->tables.n = L->turned.n = L->loose.n = 0;
    L->placed.n = L->kept.n = L->stale.n = 0;
    L->laid_out = L->moved = false;
    L->version++;
    L->tree_version++;
}

/**
 * Lay everything out, again as long as scrollbars come or go.
 * @param L (Layout*)
 * @return (void)
 */
static void lay_out(Layout* L) {
    ly_tables(L);
    for (int round = 0; round < 4; round++) {
        L->gen++;
        ly_settle(L, L->root);
        L->gen++;
        Space sp = ly_space(L->root->wm ? L->vh : L->vw, L->root->wm ? L->vw : L->vh);
        sp.fix_w = sp.cbw;
        ly_pages_begin(L, &sp);
        ly_layout(L, L->root, &sp);
        if (L->stopped)
            return;
        ly_pages_settle(L);
        ly_commit(L);
        L->laid_out = true;
        if (!L->classic_sb || !scrollbars_changed(L, round))
            return;
    }
}

/**
 * Tell whether scrolling moved an anchor since the last layout, so that boxes stand elsewhere.
 * @param L (const Layout*)
 * @return (bool)
 */
bool layout_outdated(const Layout* L) { return L->moved; }

/**
 * Bring boxes and geometry up to date with the DOM; false when no layout was needed.
 * @param L (Layout*)
 * @return (bool)
 */
bool layout_update(Layout* L) {
    if (L->stopped)
        return false;
    Node* d    = &L->doc->n;
    u32 fg     = L->fs ? fontset_generation(L->fs) : 0;
    bool first = !L->laid_out, fonts = fg != L->font_gen;
    if (fonts || L->nfonts > 4096) {
        memset(L->fonts, 0, sizeof L->fonts);
        arena_free(&L->font_mem);
        L->nfonts = 0;
    }
    if (fonts) {
        L->font_gen = fg;
        ly_order(L);
        for (size_t i = 0; i < L->order.n; i++) {
            LBox* b      = L->order.p[i];
            b->ifc_dirty = true;
            ly_dirty(L, b);
            ly_box_news(L, b);
        }
    }
    bool tree    = L->all || L->tree_changed || d->dirty_tree || d->dirty_child_tree;
    bool work    = first || fonts || tree || d->dirty_layout || d->dirty_child_layout;
    L->in_update = true;
    ly_build(L);
    ly_new_options(L);
    work |= L->moved || L->dirty;
    work     = !ly_turned(L, work);
    L->moved = false;
    if (work)
        lay_out(L);
    if (!L->merged_live)
        L->merged_live = L->merged.n;
    L->in_update = false;
    arena_free(&L->tmp);
    if (L->stopped)
        drop_boxes(L);
    return work;
}
