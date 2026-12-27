#include "input.h"

enum { MAX_HIGHLIGHT_WALK = 1 << 20 };

typedef struct Collect {
    View* v;
    u32 order, walked;
} Collect;

/**
 * Return the node before which a boundary point at n, offset off lies, NULL for the end.
 * @param n (Node*)
 * @param off (u32)
 * @param root (Node*)
 * @return (Node*)
 */
static Node* node_at(Node* n, u32 off, Node* root) {
    Node* c = n->first;
    while (c && off--)
        c = c->next;
    return c ? c : node_next_skip(n, root);
}

/**
 * WebHighlightFn: add the texts of a range.
 * @param ud (void*)
 * @param name (Str)
 * @param from (Node*)
 * @param from_offset (u32)
 * @param to (Node*)
 * @param to_offset (u32)
 * @return (void)
 */
static void add_range(void* ud, Str name, Node* from, u32 from_offset, Node* to, u32 to_offset) {
    Collect* c = ud;
    Node* root = node_root(from);
    Node* n    = is_text(from) ? from : node_at(from, from_offset, root);
    Node* stop = is_text(to) ? node_next_skip(to, root) : node_at(to, to_offset, root);
    Atom id    = atom(name);
    c->order++;
    for (; n && n != stop && c->walked < MAX_HIGHLIGHT_WALK; n = node_next(n, root)) {
        c->walked++;
        if (!is_text(n) || !n->box)
            continue;
        Str s = buf_str(&((Text*)n)->data);
        u32 a = n == from ? (u32)utf16_to_bytes(s, from_offset) : 0;
        u32 b = n == to ? (u32)utf16_to_bytes(s, to_offset) : (u32)s.n;
        if (a < b)
            vec_push(&c->v->highlighted, ((Highlighted){n, a, b, c->order, id}));
    }
}

/**
 * qsort order: by text node, then by paint order.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_text(const void* a, const void* b) {
    const Highlighted *x = a, *y = b;
    if (x->text != y->text)
        return x->text < y->text ? -1 : 1;
    return (x->order > y->order) - (x->order < y->order);
}

/**
 * Find out what the custom highlights of a document cover, for highlights_of.
 * @param v (View*)
 * @return (void)
 */
void highlights_collect(View* v) {
    v->highlighted.n = 0;
    if (!v->web)
        return;
    Collect c = {.v = v};
    web_highlights_each(v->web, add_range, &c);
    if (v->highlighted.n > 1)
        qsort(v->highlighted.p, v->highlighted.n, sizeof *v->highlighted.p, by_text);
}

/**
 * Paint hook: store the highlighted parts of a text box, the topmost last; returns how many.
 * @param ud (void*)
 * @param text (Box*)
 * @param out (PaintMark*)
 * @param max (int)
 * @return (int)
 */
int highlights_of(void* ud, Box* text, PaintMark* out, int max) {
    View* v = ud;
    if (!v->highlighted.n || !text->node || text->anonymous || !is_text(text->node))
        return 0;
    size_t lo = 0, hi = v->highlighted.n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (v->highlighted.p[mid].text < text->node)
            lo = mid + 1;
        else
            hi = mid;
    }
    int n = 0;
    for (; n < max && lo < v->highlighted.n && v->highlighted.p[lo].text == text->node; lo++) {
        const Highlighted* h = &v->highlighted.p[lo];
        PaintMark m          = {map_find(text, h->from), map_find(text, h->to), h->name};
        if (m.from < m.to)
            out[n++] = m;
    }
    return n;
}
