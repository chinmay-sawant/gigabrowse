#include "flat.h"

typedef struct Build {
    View* v;
    Flat* f;
    int flags;
    int want;
    bool any;
    int depth;
} Build;

/**
 * Write the line breaks that are due before the next content.
 * @param b (Build*)
 * @return (void)
 */
static void flush(Build* b) {
    if (b->any) {
        int have = 0;
        for (size_t i = b->f->text.n; i > 0 && b->f->text.p[i - 1] == '\n' && have < b->want; i--)
            have++;
        for (; have < b->want; have++)
            buf_putc(&b->f->text, '\n');
    }
    b->want = 0;
    b->any  = true;
}

/**
 * Append text and the segment that maps it to its node, joining it to the one before.
 * @param b (Build*)
 * @param n (Node*)
 * @param k (SegKind)
 * @param s (Str)
 * @param dom (u32)
 * @return (void)
 */
static void put_seg(Build* b, Node* n, SegKind k, Str s, u32 dom) {
    Flat* f = b->f;
    u32 at  = (u32)f->text.n;
    buf_puts(&f->text, s);
    Seg* l = f->segs.n ? &vec_last(&f->segs) : NULL;
    if (k == SEG_TEXT && l && l->n == n && l->at + l->len == at && l->dom + l->len == dom) {
        l->len += (u32)s.n;
        return;
    }
    vec_push(&f->segs, (Seg){n, at, (u32)s.n, dom, (u8)k});
}

/**
 * Append the rendered text of a text node.
 * @param b (Build*)
 * @param t (Text*)
 * @return (void)
 */
static void put_text(Build* b, Text* t) {
    Box* x  = box_of(&t->n);
    Str dom = buf_str(&t->data);
    if (!x || !x->text.n || (x->cs && x->cs->visibility != VIS_VISIBLE))
        return;
    if (!(b->flags & FLAT_FIND) && !selectable(&t->n))
        return;
    flush(b);
    Str s = x->text;
    if (s.n == 3 && !memcmp(s.p, "\xE2\x80\x8B", 3) && !dom.n)
        return;
    if (!x->text_map) {
        put_seg(b, &t->n, SEG_TEXT, s, 0);
        return;
    }
    size_t from = 0;
    for (size_t i = 1; i <= s.n; i++)
        if (i == s.n || x->text_map[i] != x->text_map[i - 1] + 1) {
            put_seg(b, &t->n, SEG_TEXT, str_sub(s, from, i), x->text_map[from]);
            from = i;
        }
    size_t rest = x->text_map[s.n - 1] + 1;
    while (rest < dom.n && ((u8)dom.p[rest] & 0xC0) == 0x80)
        rest++;
    bool ink = false;
    for (size_t i = rest; i < dom.n && !ink; i++)
        ink = !ch_ws((u8)dom.p[i]);
    if (!ink || !x->cs || x->cs->white_space == WS_PRE)
        return;
    for (size_t i = rest; i < dom.n;) {
        if (ch_ws((u8)dom.p[i])) {
            size_t k = i;
            while (k < dom.n && ch_ws((u8)dom.p[k]))
                k++;
            put_seg(b, &t->n, SEG_TEXT, S(" "), (u32)i);
            i = k;
            continue;
        }
        size_t k = i;
        while (k < dom.n && !ch_ws((u8)dom.p[k]))
            k++;
        put_seg(b, &t->n, SEG_TEXT, str_sub(dom, i, k), (u32)i);
        i = k;
    }
}

/**
 * Return the computed style of an element; NULL for other nodes.
 * @param n (const Node*)
 * @return (const ComputedStyle*)
 */
static const ComputedStyle* style_at(const Node* n) {
    return is_el(n) ? ((const Element*)n)->style : NULL;
}

/**
 * Tell whether a display value starts a new line of text.
 * @param d (u8)
 * @return (bool)
 */
static bool block_display(u8 d) {
    return d != DISP_INLINE && d != DISP_CONTENTS && d != DISP_INLINE_BLOCK &&
           d != DISP_INLINE_FLEX && d != DISP_INLINE_GRID && d != DISP_INLINE_TABLE &&
           d != DISP_RUBY && d != DISP_RUBY_TEXT && d != DISP_TABLE_CELL && d != DISP_NONE;
}

/**
 * Tell whether a node starts a new line of text; table cells count.
 * @param n (const Node*)
 * @return (bool)
 */
bool block_node(const Node* n) {
    const ComputedStyle* cs = style_at(n);
    return cs && (block_display(cs->display) || (cs->display == DISP_TABLE_CELL));
}

/**
 * Tell whether an element is one object for the caret, whatever is inside.
 * @param e (const Element*)
 * @return (bool)
 */
static bool opaque(const Element* e) {
    if (e->ns == NS_SVG && e->tag == T_svg)
        return true;
    if (e->ns != NS_HTML)
        return false;
    switch (e->tag) {
    case T_input:
    case T_textarea:
    case T_select:
    case T_img:
    case T_iframe:
    case T_video:
    case T_audio:
    case T_canvas:
    case T_object:
    case T_embed:
    case T_meter:
    case T_progress:
        return true;
    default:
        return false;
    }
}

/**
 * Append the character that stands for an element whose content is no text of the flat.
 * @param b (Build*)
 * @param n (Node*)
 * @param block (bool)
 * @return (void)
 */
static void put_object(Build* b, Node* n, bool block) {
    if (block)
        b->want = MAX(b->want, 1);
    flush(b);
    put_seg(b, n, SEG_OBJECT, S(OBJ_CHAR), 0);
    if (block)
        b->want = 1;
}

/**
 * Tell whether another table cell comes before one in its row.
 * @param cell (const Node*)
 * @return (bool)
 */
static bool has_cell_before(const Node* cell) {
    for (Node* s = cell->prev; s; s = s->prev)
        if (is_el(s) && style_at(s) && style_at(s)->display == DISP_TABLE_CELL)
            return true;
    return false;
}

/**
 * Get how many line breaks an element puts before and after its text; a cell to be copied puts a
 * tab before it instead.
 * @param b (Build*)
 * @param n (Node*)
 * @param cs (const ComputedStyle*)
 * @return (int)
 */
static int gap_around(Build* b, Node* n, const ComputedStyle* cs) {
    bool copy = b->flags & FLAT_COPY;
    int gap   = block_display(cs->display) ? copy && el_is(n, T_p) ? 2 : 1 : 0;
    if (cs->display == DISP_TABLE_CELL) {
        if (!copy)
            gap = 1;
        else if (b->any && !b->want && has_cell_before(n))
            buf_putc(&b->f->text, '\t');
    }
    if (cs->float_ || cs->position == POS_ABSOLUTE || cs->position == POS_FIXED)
        gap = MAX(gap, 1);
    return gap;
}

static void walk(Build* b, Node* n);

/**
 * Append the text of an element, if it is rendered, with the line breaks around it.
 * @param b (Build*)
 * @param e (Element*)
 * @return (void)
 */
static void walk_element(Build* b, Element* e) {
    Node* n                 = &e->n;
    const ComputedStyle* cs = e->style;
    if (!cs || cs->display == DISP_NONE)
        return;
    if (e->ns == NS_HTML && e->tag == T_br) {
        if (box_of(n)) {
            flush(b);
            put_seg(b, n, SEG_BR, S("\n"), 0);
        }
        return;
    }
    bool island = b->flags & FLAT_EDIT && b->depth && e->ns == NS_HTML &&
                  str_ieq(el_get(e, A_contenteditable), S("false"));
    if (island || opaque(e)) {
        if ((island || box_of(n)) && !(b->flags & FLAT_FIND))
            put_object(b, n, block_display(cs->display));
        return;
    }
    if (b->depth > 2000)
        return;
    int gap = gap_around(b, n, cs);
    b->want = MAX(b->want, gap);
    b->depth++;
    for (Node* c = flat_first(n); c; c = flat_next(c))
        walk(b, c);
    b->depth--;
    b->want = MAX(b->want, gap);
}

/**
 * Append the text of a subtree in flat tree order.
 * @param b (Build*)
 * @param n (Node*)
 * @return (void)
 */
static void walk(Build* b, Node* n) {
    if (is_text(n))
        put_text(b, as_text(n));
    else if (is_el(n))
        walk_element(b, (Element*)n);
    else
        for (Node* c = n->first; c; c = c->next)
            walk(b, c);
}

/**
 * Write the rendered text below root into f; flags are FLAT_ values.
 * @param v (View*)
 * @param root (Node*)
 * @param flags (int)
 * @param f (Flat*)
 * @return (void)
 */
void flat_build(View* v, Node* root, int flags, Flat* f) {
    f->text.n = 0;
    f->segs.n = 0;
    Build b   = {.v = v, .f = f, .flags = flags};
    walk(&b, root);
}

/**
 * Free the text and segments.
 * @param f (Flat*)
 * @return (void)
 */
void flat_free(Flat* f) {
    buf_free(&f->text);
    vec_free(&f->segs);
}

/**
 * Return the first segment that ends after offset at.
 * @param f (const Flat*)
 * @param at (u32)
 * @return (size_t)
 */
static size_t seg_from(const Flat* f, u32 at) {
    size_t lo = 0, hi = f->segs.n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (f->segs.p[m].at + f->segs.p[m].len > at)
            hi = m;
        else
            lo = m + 1;
    }
    return lo;
}

/**
 * Tree order of a segment's node against a place between two children.
 * @param n (const Node*)
 * @param p (DomPoint)
 * @return (bool)
 */
static bool node_before(const Node* n, DomPoint p) {
    const Node* c = p.node->first;
    for (u32 i = 0; c && i < p.off; i++)
        c = c->next;
    if (c)
        return n != c && !node_contains(c, n) && node_compare_position(n, c) & 4;
    return node_contains(p.node, n) || node_compare_position(n, p.node) & 4;
}

/**
 * Return the text offset of a DOM point; end prefers the end of what comes before it.
 * @param f (const Flat*)
 * @param p (DomPoint)
 * @param end (bool)
 * @return (u32)
 */
u32 flat_of(const Flat* f, DomPoint p, bool end) {
    if (!p.node || !f->segs.n)
        return 0;
    if (is_text(p.node)) {
        size_t byte = utf16_to_bytes(buf_str(&as_text(p.node)->data), p.off);
        bool seen   = false;
        u32 last    = 0;
        for (size_t i = 0; i < f->segs.n; i++) {
            const Seg* s = &f->segs.p[i];
            if (s->n != p.node) {
                if (seen)
                    break;
                continue;
            }
            if (byte < s->dom || (end && seen && byte == s->dom))
                return seen ? last : s->at;
            seen = true;
            last = s->at + s->len;
            if (byte <= s->dom + s->len && (end || byte < s->dom + s->len))
                return s->at + (u32)(byte - s->dom);
        }
        if (seen)
            return last;
        size_t lo = 0, hi = f->segs.n;
        while (lo < hi) {
            size_t m = (lo + hi) / 2;
            if (node_compare_position(f->segs.p[m].n, p.node) & 4)
                lo = m + 1;
            else
                hi = m;
        }
        return lo < f->segs.n ? f->segs.p[lo].at : (u32)f->text.n;
    }
    size_t lo = 0, hi = f->segs.n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (node_before(f->segs.p[m].n, p))
            lo = m + 1;
        else
            hi = m;
    }
    bool inner = lo > 0 && node_contains(p.node, f->segs.p[lo - 1].n),
         next  = lo < f->segs.n && node_contains(p.node, f->segs.p[lo].n);
    if (lo == f->segs.n || (inner && (!next || end)))
        return lo ? f->segs.p[lo - 1].at + f->segs.p[lo - 1].len : 0;
    return f->segs.p[lo].at;
}

/**
 * Return the place at a text offset, null inside an object; end prefers the text before.
 * @param f (const Flat*)
 * @param at (u32)
 * @param end (bool)
 * @return (FlatPlace)
 */
FlatPlace flat_place(const Flat* f, u32 at, bool end) {
    size_t i     = seg_from(f, at);
    const Seg *a = i > 0 && f->segs.p[i - 1].at + f->segs.p[i - 1].len == at ? &f->segs.p[i - 1]
                                                                             : NULL,
              *b = NULL;
    if (i < f->segs.n && f->segs.p[i].at <= at) {
        b = &f->segs.p[i];
        if (b->at < at)
            return b->kind == SEG_TEXT ? (FlatPlace){b->n, b->dom + (at - b->at), false}
                                       : (FlatPlace){0};
    }
    bool left = a && a->kind == SEG_TEXT, right = b && b->kind == SEG_TEXT;
    if (left && (end || !right))
        return (FlatPlace){a->n, a->dom + a->len, false};
    if (right)
        return (FlatPlace){b->n, b->dom, false};
    if (b)
        return (FlatPlace){b->n->parent, node_index(b->n), true};
    if (a && a->kind != SEG_BR)
        return (FlatPlace){a->n->parent, node_index(a->n) + 1, true};
    return (FlatPlace){0};
}

/**
 * Turn a place into a DOM point.
 * @param p (FlatPlace)
 * @return (DomPoint)
 */
DomPoint flat_place_point(FlatPlace p) {
    if (!p.n || p.child)
        return (DomPoint){p.n, p.at};
    return (DomPoint){p.n, off16(buf_str(&as_text(p.n)->data), p.at)};
}

/**
 * Return the DOM point at a text offset, null inside an object; end prefers the text before.
 * @param f (const Flat*)
 * @param at (u32)
 * @param end (bool)
 * @return (DomPoint)
 */
DomPoint flat_point(const Flat* f, u32 at, bool end) {
    return flat_place_point(flat_place(f, at, end));
}
