#include "dev.h"
#include "aria.h"
#include "layout.h"
#include <stdio.h>
#include <stdlib.h>

enum { STOPS_MAX = 1000 };

typedef struct Marks {
    DevMark* p;
    int n, cap;
} Marks;

/**
 * Add a mark.
 * @param m (Marks*)
 * @param kind (DevMarkKind)
 * @param r (Rect) in the view of the tab
 * @param number (int)
 * @return (void)
 */
static void add(Marks* m, DevMarkKind kind, Rect r, int number) {
    if (m->n < m->cap)
        m->p[m->n++] = (DevMark){.r = r, .kind = kind, .n = number};
}

/**
 * Share free room out between the tracks of a grid.
 * @param how (u8) AlignKind
 * @param room (f32) what the tracks leave
 * @param n (int) how many there are
 * @param gap (f32*) grows by what goes between them
 * @return (f32) what goes before the first
 */
static f32 share_room(u8 how, f32 room, int n, f32* gap) {
    if (room <= 0 && (how == AL_BETWEEN || how == AL_AROUND || how == AL_EVENLY))
        return 0;
    switch (how) {
    case AL_CENTER:
        return room / 2;
    case AL_END:
    case AL_FLEX_END:
    case AL_RIGHT:
        return room;
    case AL_BETWEEN:
        *gap += n > 1 ? room / (f32)(n - 1) : 0;
        return 0;
    case AL_AROUND:
        *gap += room / (f32)n;
        return room / (f32)n / 2;
    case AL_EVENLY:
        *gap += room / (f32)(n + 1);
        return room / (f32)(n + 1);
    default:
        return 0;
    }
}

typedef struct Tracks {
    const f32* size;
    int n;
    f32 gap;
    u8 how;
    bool up;
    bool back;
} Tracks;

/**
 * Add the tracks of a grid in one direction: a box for each, and the gaps between them.
 * @param m (Marks*)
 * @param c (Rect) the content of the grid
 * @param t (Tracks)
 * @return (void)
 */
static void add_tracks(Marks* m, Rect c, Tracks t) {
    f32 all = 0;
    for (int i = 0; i < t.n; i++)
        all += t.size[i] + (i ? t.gap : 0);
    const f32 full = t.up ? c.w : c.h;
    f32 gap        = t.gap;
    f32 at         = t.n ? share_room(t.how, full - all, t.n, &gap) : 0;
    for (int i = 0; i < t.n; i++) {
        const f32 wide = t.size[i], x = t.back ? full - at - wide : at;
        add(m, MARK_TRACK, t.up ? (Rect){c.x + x, c.y, wide, c.h} : (Rect){c.x, c.y + x, c.w, wide},
            i + 1);
        if (i + 1 < t.n && gap > 0) {
            const f32 g = t.back ? x - gap : at + wide;
            add(m, MARK_GAP, t.up ? (Rect){c.x + g, c.y, gap, c.h} : (Rect){c.x, c.y + g, c.w, gap},
                0);
        }
        at += wide + gap;
    }
}

/**
 * Add the marks of a grid or a flexible box.
 * @param t (const Tab*)
 * @param n (Node*)
 * @param m (Marks*)
 * @return (void)
 */
static void add_inside(const Tab* t, Node* n, Marks* m) {
    DevBox b;
    Page* p = is_el(n) && dev_box(t, n, &b) ? dev_page_with(t, n->doc) : NULL;
    if (!p || !page_style(p) || !page_layout(p))
        return;
    const ComputedStyle* cs = style_of(page_style(p), (Element*)n);
    if (cs->display == DISP_FLEX || cs->display == DISP_INLINE_FLEX) {
        for (Node* k = n->first; k; k = k->next)
            if (is_el(k) && dev_box(t, k, &b))
                add(m, MARK_ITEM, b.border, 0);
        return;
    }
    if ((cs->display != DISP_GRID && cs->display != DISP_INLINE_GRID) || cs->lanes ||
        cs->writing_mode)
        return;
    Arena a      = {0};
    UsedValues u = {0};
    layout_used_values(page_layout(p), (Element*)n, &u, &a);
    if (u.grid_cols)
        add_tracks(m, b.content,
                   (Tracks){.size = u.grid_cols,
                            .n    = u.ngrid_cols,
                            .gap  = len_resolve(cs->col_gap, b.content.w),
                            .how  = cs->justify_content.kind,
                            .up   = true,
                            .back = cs->direction != 0});
    if (u.grid_rows)
        add_tracks(m, b.content,
                   (Tracks){.size = u.grid_rows,
                            .n    = u.ngrid_rows,
                            .gap  = len_resolve(cs->row_gap, b.content.h),
                            .how  = cs->align_content.kind});
    arena_free(&a);
}

/**
 * List what is to be drawn over a page now.
 * @param t (const Tab*) its page is here
 * @param lit (Node*) the element that is pointed out, or NULL
 * @param stops (bool) the stops of the Tab key too
 * @param out (DevMark*)
 * @param cap (int)
 * @return (int) how many there are, at most cap
 */
int dev_marks(const Tab* t, Node* lit, bool stops, DevMark* out, int cap) {
    Marks m = {.p = out, .cap = cap};
    if (lit)
        add_inside(t, lit, &m);
    if (!stops || !t->page || !page_document(t->page))
        return m.n;
    Element** l = xcalloc(STOPS_MAX, sizeof *l);
    int* ids    = xcalloc(STOPS_MAX, sizeof *ids);
    const int n = page_tab_stops(t->page, l, STOPS_MAX);
    for (int i = 0; i < n; i++)
        ids[i] = dev_node_id(&l[i]->n);
    for (int i = 0; i < n; i++) {
        Node* e = dev_node(ids[i]);
        DevBox b;
        if (e && dev_box(t, e, &b))
            add(&m, MARK_STOP, b.border, i + 1);
    }
    free(ids);
    free(l);
    return m.n;
}

/**
 * Accessibility.getTabOrder, which is ours: the stops of the Tab key.
 * @param c (DevCall*)
 * @return (void)
 */
static void tab_order(DevCall* c) {
    Element** l = xcalloc(STOPS_MAX, sizeof *l);
    const int n = page_tab_stops(c->t->page, l, STOPS_MAX);
    buf_puts(&c->out, S("{\"stops\":["));
    for (int i = 0; i < n; i++) {
        Buf name = {0}, label = {0};
        aria_name(l[i], &name);
        dev_put(&c->out, "%r{'nodeId':%d,'role':%z,'name':%s,'label':%s,'tabindex':%s}",
                i ? S(",") : S(""), dev_push_node(c, &l[i]->n), aria_role_name(aria_role(l[i])),
                str_cut(buf_str(&name), 200), dev_node_label(&l[i]->n, &label),
                el_get(l[i], A_tabindex));
        buf_free(&name);
        buf_free(&label);
    }
    buf_puts(&c->out, S("]}"));
    free(l);
}

const DevMethod dev_marks_methods[] = {{"Accessibility.getTabOrder", tab_order}, {0}};
