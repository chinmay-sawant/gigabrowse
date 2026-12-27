#include "internal.h"
#include "unicode.h"

#define EPS 0.02f

typedef struct Piece {
    int item;
    u32 a, b;
    f32 w;
    int ib;
    bool hyphen, eol;
    u8 low;
    f32 head, tail;
    f32 lead, trail, gap;
    u32 gap_end;
    f32 x0, x1;
    int frag;
} Piece;

typedef struct IBox {
    LBox* box;
    ComputedStyle* cs;
    const FontInfo* fi;
    int parent, group, leaves, open_frag;
    f32 shift, up, down;
    f32 asc, desc;
    bool starts, ends, has_text, left_done;
} IBox;

typedef struct Group {
    f32 up, down;
    u8 align;
    bool any;
} Group;

typedef struct Pos {
    int item;
    u32 off;
} Pos;

typedef struct Cand {
    bool on, hyphen;
    size_t np, nfloats, npending;
    Piece cut;
    bool has_cut;
    f32 x, trail;
    Pos at;
} Cand;

typedef struct Breaker {
    VEC(Piece) p;
    VEC(int) pending;
    f32 x, trail;
    bool leaf, forced, overflow, hyphen, split;
    Pos next;
    Pos from, after;
    size_t np_after;
    Cand cand;
    size_t lead_n;
    int lead_item;
} Breaker;

typedef struct LineCtx {
    RunCtx* c;
    Ifc* f;
    f32 y, h, l, r, indent, strut, inset;
    f32 trim_a, trim_z;
    Breaker* k;
    int to;
    int placed;
    size_t nfloats;
    bool defer;
} LineCtx;

/**
 * Tell whether spaces of an item collapse and go away at line ends.
 * @param it (const Item*)
 * @return (bool)
 */
static bool collapses_space(const Item* it) {
    u8 w = it->box->force_pre ? WS_PRE : it->cs->white_space;
    return w == WS_NORMAL || w == WS_NOWRAP || w == WS_PRE_LINE;
}

/**
 * Tell whether spaces of an item do not count for the width at the end of a line.
 * @param it (const Item*)
 * @return (bool)
 */
static bool hangs(const Item* it) {
    return collapses_space(it) || (it->cs->white_space == WS_PRE_WRAP && !it->box->force_pre);
}

/**
 * Tell whether an item type is content a line may break before or after.
 * @param t (u8)
 * @return (bool)
 */
static bool is_leaf(u8 t) {
    return t == IT_TEXT || t == IT_TAB || t == IT_ATOMIC || t == IT_BR || t == IT_WBR;
}

/**
 * Resolve margins, borders and padding of an inline box; w is the basis of percentages.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param w (f32)
 * @return (void)
 */
static void inline_edges(Layout* L, LBox* b, f32 w) {
    ly_margins(b, w);
    ly_edges(L, b, w);
    if (!b->symbol || !b->b.first || b->b.first->kind != BOX_TEXT)
        return;

    const FontInfo* fi = ly_font(L, b->b.cs);
    ShapeOpts o;
    ly_shape_opts(b->b.cs, false, &o);
    f32 want = b->symbol == 1 ? floorf((floorf(fi->asc * 2 / 3) + 1) / 2) + fi->size + 1
                              : fi->size * 1.0594f,
        more = want - text_width(fi->st, LB(b->b.first)->gen_text, &o);
    if (ly_rtl(b))
        b->m.l += more;
    else
        b->m.r += more;
}

/**
 * Return margin, border and padding at the start or, without open, the end of an inline box.
 * @param b (const LBox*)
 * @param open (bool)
 * @return (f32)
 */
static f32 edge_width(const LBox* b, bool open) {
    bool left = open != (b->b.cs->direction == 1);
    return left ? b->m.l + b->bor.l + b->pad.l : b->m.r + b->bor.r + b->pad.r;
}

/**
 * box-decoration-break: clone: the box has its edges on every line.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool clones(const LBox* b) {
    return str_eq(style_text(b->b.cs, PROP_box_decoration_break), S("clone"));
}

/**
 * Return how far a tab at x reaches: to the next tab stop, at least half a zero.
 * @param L (Layout*)
 * @param b (const LBox*)
 * @param it (const Item*)
 * @param x (f32)
 * @return (f32)
 */
static f32 tab_width(Layout* L, const LBox* b, const Item* it, f32 x) {
    const FontInfo* fi = ly_font(L, b->b.cs);
    ShapeOpts o;
    ly_shape_opts(b->b.cs, false, &o);
    f32 sp = text_width(fi->st, S(" "), &o),
        t  = it->cs->tab_size_px ? it->cs->tab_size : it->cs->tab_size * sp;
    if (t <= 0)
        return 0;
    f32 next = (floorf(x / t + 1e-4f) + 1) * t;
    if (next - x < fi->zero / 2)
        next += t;
    return next - x;
}

/**
 * Shape text into L->tmp, or plain, if given, when the first font lacks its first glyph.
 * @param L (Layout*)
 * @param cs (const ComputedStyle*)
 * @param want (Str)
 * @param plain (Str)
 * @param n (int*)
 * @return (ShapedRun*)
 */
static ShapedRun* shape_mark(Layout* L, const ComputedStyle* cs, Str want, Str plain, int* n) {
    const FontInfo* fi = ly_font(L, cs);
    const char* p      = want.p;
    Font* f            = fontstack_primary(fi->st);
    ShapeOpts o;
    ly_shape_opts(cs, false, &o);
    const Str s  = !plain.n || font_glyph(f, utf8_next(&p, want.p + want.n)) ? want : plain;
    ShapedRun* r = text_shape(fi->st, s, &o, &L->tmp, n);
    if (cs->writing_mode)
        ly_stand_up(cs, r, *n, s);
    return r;
}

static bool quoted(Str s);
static Str mark_text(Layout* L, Str v);

/**
 * Shape the hyphen that ends a hyphenated line, into L->tmp.
 * @param L (Layout*)
 * @param cs (const ComputedStyle*)
 * @param n (int*)
 * @return (ShapedRun*)
 */
static ShapedRun* hyphen_run(Layout* L, const ComputedStyle* cs, int* n) {
    const Str own = style_text(cs, PROP_hyphenate_character);
    if (quoted(own))
        return shape_mark(L, cs, mark_text(L, own), (Str){0}, n);
    return shape_mark(L, cs, S("\xE2\x80\x90"), S("-"), n);
}

/**
 * Return the total width of n runs.
 * @param r (const ShapedRun*)
 * @param n (int)
 * @return (f32)
 */
static f32 runs_width(const ShapedRun* r, int n) {
    f32 w = 0;
    for (int i = 0; i < n; i++)
        w += r[i].width;
    return w;
}

/**
 * Return the width of the hyphen in a style.
 * @param L (Layout*)
 * @param cs (const ComputedStyle*)
 * @return (f32)
 */
static f32 hyphen_width(Layout* L, const ComputedStyle* cs) {
    int n;
    ShapedRun* r = hyphen_run(L, cs, &n);
    return runs_width(r, n);
}

/**
 * Without the white space at the end that goes away (spaces and U+1680) or, with `hang`, that hangs
 * (all space separators but NBSP).
 * @param f (const Ifc*)
 * @param a (u32)
 * @param b (u32)
 * @param hang (bool)
 * @return (u32)
 */
static u32 trim_end(const Ifc* f, u32 a, u32 b, bool hang) {
    const u8* s = (const u8*)f->text.p;
    for (; b > a; b--) {
        if (s[b - 1] == ' ')
            continue;
        if (b - a < 3 || s[b - 1] < 0x80 || s[b - 1] >= 0xC0)
            break;
        u32 cp = (u32)s[b - 3] << 16 | (u32)s[b - 2] << 8 | s[b - 1];
        if (cp != 0xE19A80 && !(hang && ly_space_utf8(cp)))
            break;
        b -= 2;
    }
    return b;
}

/**
 * May a line break between the leaf `prev` and the leaf item `it`? A space decides for itself; else
 * it is up to their common ancestor.
 * @param f (const Ifc*)
 * @param prev (const Item*)
 * @param it (const Item*)
 * @return (bool)
 */
static bool break_between(const Ifc* f, const Item* prev, const Item* it) {
    u32 end = prev->end;
    if (prev->type == IT_TEXT && end > prev->start && f->text.p[end - 1] == ' ') {
        if (!prev->wrap && !prev->soft)
            return false;
    } else if (!ly_wraps(it->lca->b.cs) || it->lca->force_pre)
        return false;
    for (u32 k = end; k <= it->start; k++)
        if (f->brk[k] == UC_BREAK_ALLOWED)
            return true;
    return false;
}

/**
 * Return the constraints of an annotation: w fixes its width, INDEF leaves it free.
 * @param c (const RunCtx*)
 * @param w (f32)
 * @return (Space)
 */
static Space ruby_space(const RunCtx* c, f32 w) {
    Space s   = ly_space(c->w, c->cbh);
    s.flags   = SP_SHRINK;
    s.avail_w = INFINITY;
    s.fix_w   = w;
    return s;
}

/**
 * The room an annotation needs beyond its base, for the intrinsic widths.
 * @param L (Layout*)
 * @param f (const Ifc*)
 * @param i (int)
 * @param depth (int)
 * @return (f32)
 */
static f32 ruby_more(Layout* L, const Ifc* f, int i, int depth) {
    f32 w = 0;
    for (int k = ly_ruby_base(f->items, i); k < i; k++) {
        const Item* it = &f->items[k];
        if (it->type == IT_TEXT)
            w += ly_adv(f, it, it->end);
        else if (it->type == IT_ATOMIC)
            w += ly_contrib(L, it->box, INDEF).max;
        else if (it->type == IT_RUBY && depth < 3)
            w += ruby_more(L, f, k, depth + 1);
    }
    return MAX(0, ly_contrib(L, f->items[i].box, INDEF).max - w);
}

/**
 * Return the constraints of an atomic inline box.
 * @param c (const RunCtx*)
 * @return (Space)
 */
static Space atomic_space(const RunCtx* c) {
    Space s   = ly_space(c->w, c->cbh);
    s.flags   = SP_SHRINK;
    s.quirk_h = c->quirk_h;
    return s;
}

/**
 * Set the left and right edge of a line of height h from the floats beside it.
 * @param x (LineCtx*)
 * @param h (f32)
 * @return (void)
 */
static void read_band(LineCtx* x, f32 h) {
    RunCtx* c = x->c;
    f32 l = c->bfc_x + c->x, r = l + c->w;
    ly_float_lines(c->bfc, c->bfc_y + x->y, h, &l, &r);
    x->l = l - c->bfc_x;
    x->r = MAX(l, r) - c->bfc_x;
}

/**
 * Place a float met in a line, or leave it pending for the space below the line.
 * @param x (LineCtx*)
 * @param i (int)
 * @return (void)
 */
static void line_float(LineCtx* x, int i) {
    RunCtx* c  = x->c;
    Breaker* k = x->k;
    LBox* b    = x->f->items[i].box;
    Rect r;
    if (i < x->placed)
        return;
    if (x->defer && k->leaf) {
        vec_push(&k->pending, i);
        return;
    }
    f32 room = k->leaf ? MAX(0, x->r - x->l - x->indent - (k->x - k->trail)) : INDEF;
    if (k->pending.n || !ly_place_float(c->l, b, c->bfc, c->bfc_x + c->x, c->w, c->bfc_y + x->y,
                                        c->cbh, c->quirk_h, room, &r)) {
        vec_push(&k->pending, i);
        return;
    }
    b->x = r.x + b->m.l - c->bfc_x;
    b->y = r.y + b->m.t - c->bfc_y;
    if (!k->leaf) {
        k->lead_n    = c->bfc->f.n;
        k->lead_item = i + 1;
    }
    read_band(x, x->h);
}

/**
 * Remember the state here as the last place where the line can break.
 * @param x (LineCtx*)
 * @param np (size_t)
 * @param at (Pos)
 * @return (void)
 */
static void set_cand(LineCtx* x, size_t np, Pos at) {
    Breaker* k = x->k;
    k->cand    = (Cand){.on       = true,
                        .np       = np,
                        .nfloats  = x->c->bfc->f.n,
                        .npending = k->pending.n,
                        .x        = k->x,
                        .trail    = k->trail,
                        .at       = at};
}

/**
 * End the line at the last place where it can break, undoing what came after.
 * @param x (LineCtx*)
 * @return (void)
 */
static void take_cand(LineCtx* x) {
    Breaker* k = x->k;
    Cand* d    = &k->cand;
    k->p.n     = d->np;
    if (d->has_cut)
        vec_push(&k->p, d->cut);
    k->x      = d->x;
    k->trail  = d->trail;
    k->next   = d->at;
    k->hyphen = d->hyphen;
    ly_float_rewind(x->c->bfc, d->nfloats);
    k->pending.n = d->npending;
}

/**
 * The largest grapheme boundary in (a, b] up to which text fits into `room`; at least one grapheme
 * when `one`.
 * @param f (const Ifc*)
 * @param it (const Item*)
 * @param a (u32)
 * @param b (u32)
 * @param room (f32)
 * @param one (bool)
 * @return (u32)
 */
static u32 fit_graphemes(const Ifc* f, const Item* it, u32 a, u32 b, f32 room, bool one) {
    f32 base = ly_adv(f, it, a);
    u32 best = a;
    Str s    = str_sub(f->text, 0, b);
    for (u32 q = a; q < b;) {
        q = (u32)uc_next_grapheme(s, q);
        if (ly_adv(f, it, q) - base > room + EPS && !(one && best == a))
            break;
        best = q;
    }
    return best;
}

/**
 * What negative margins right behind item i give back: its box may stick out by as much.
 * @param x (LineCtx*)
 * @param i (int)
 * @return (f32)
 */
static f32 give_back(LineCtx* x, int i) {
    f32 w = 0;
    for (i++; i < x->to && x->f->items[i].type == IT_CLOSE; i++) {
        inline_edges(x->c->l, x->f->items[i].box, x->c->w);
        if (!clones(x->f->items[i].box))
            w += edge_width(x->f->items[i].box, false);
    }
    return MIN(w, 0);
}

/**
 * The edges at both ends of the cloning boxes that a line starts in; those at its end are kept free
 * from the start.
 * @param x (LineCtx*)
 * @param b (const LBox*)
 * @return (f32)
 */
static f32 cloned_edges(LineCtx* x, const LBox* b) {
    f32 w = 0;
    for (LBox* p; b != x->c->b && b; b = p) {
        p = ly_parent(b);
        if (!clones(b))
            continue;
        inline_edges(x->c->l, (LBox*)(uintptr_t)b, x->c->w);
        w += edge_width(b, true) + edge_width(b, false);
    }
    return w;
}

/**
 * What text-spacing-trim takes from or gives back to the character a at the start of the line, and
 * to the one before `end` at its end.
 * @param f (const Ifc*)
 * @param it (const Item*)
 * @param a (u32)
 * @param from (Pos)
 * @return (f32)
 */
static f32 line_start_trim(const Ifc* f, const Item* it, u32 a, Pos from) {
    const u8 e = f->edge[a];
    if (!e)
        return 0;
    const f32 half     = it->cs->font_size / 2;
    const bool wrapped = (from.item || from.off) && a > 0 && f->text.p[a - 1] != '\n';
    if (e & EDGE_CUT_WRAPPED && wrapped)
        return e & EDGE_GROW_START ? 0 : -half;
    return e & EDGE_GROW_START ? half : e & EDGE_CUT_START ? -half : 0;
}

/**
 * Return what text-spacing-trim takes off the character that ends at end, 0 or negative.
 * @param f (const Ifc*)
 * @param it (const Item*)
 * @param end (u32)
 * @param over (bool)
 * @return (f32)
 */
static f32 line_end_trim(const Ifc* f, const Item* it, u32 end, bool over) {
    const u8 e = f->edge[end - 3];
    return e & EDGE_CUT_END || (over && e & EDGE_MAY_CUT_END) ? -it->cs->font_size / 2 : 0;
}

/**
 * Return the width a line has for its content.
 * @param x (const LineCtx*)
 * @return (f32)
 */
static f32 room_of(const LineCtx* x) { return x->r - x->l - x->indent - x->inset; }

/**
 * End a line that is too wide at its last break opportunity; false: it has none and overflows.
 * @param x (LineCtx*)
 * @return (bool)
 */
static bool break_back(LineCtx* x) {
    if (x->k->cand.on) {
        take_cand(x);
        return true;
    }
    x->k->overflow = true;
    return false;
}

/**
 * Add item i to the line as a leaf of width w.
 * @param x (LineCtx*)
 * @param i (int)
 * @param w (f32)
 * @return (void)
 */
static void add_leaf(LineCtx* x, int i, f32 w) {
    Breaker* k = x->k;
    vec_push(&k->p, (Piece){.item = i, .w = w});
    k->x += w;
    k->trail = 0;
    k->leaf  = true;
}

/**
 * Add the start or end edge of an inline box to the line; returns whether that ends the line.
 * @param x (LineCtx*)
 * @param i (int)
 * @return (bool)
 */
static bool add_edge(LineCtx* x, int i) {
    Breaker* k       = x->k;
    const Item* it   = &x->f->items[i];
    const bool start = it->type == IT_OPEN;
    inline_edges(x->c->l, it->box, x->c->w);
    f32 w = edge_width(it->box, start);
    vec_push(&k->p, (Piece){.item = i, .w = w});
    if (start) {
        k->x += w + (clones(it->box) ? edge_width(it->box, false) : 0);
        return false;
    }
    if (clones(it->box))
        w = 0;
    k->x += w;
    return k->x - k->trail > room_of(x) + EPS && w > 0 && break_back(x);
}

/**
 * End the line at the forced break i, together with the boxes that close right after it.
 * @param x (LineCtx*)
 * @param i (int)
 * @return (void)
 */
static void end_at_br(LineCtx* x, int i) {
    Breaker* k     = x->k;
    const Item* it = &x->f->items[i];
    vec_push(&k->p, (Piece){.item = i, .a = it->start, .b = it->end});

    for (i++; i < x->to && x->f->items[i].type == IT_CLOSE; i++) {
        LBox* o = x->f->items[i].box;
        inline_edges(x->c->l, o, x->c->w);
        vec_push(&k->p, (Piece){.item = i, .w = edge_width(o, false)});
        if (!clones(o))
            k->x += vec_last(&k->p).w;
    }
    k->leaf = k->forced = true;
    k->next             = (Pos){i, i < x->to ? x->f->items[i].start : 0};
}

/**
 * Lay out an atomic box and add it to the line; returns whether the line ended before it.
 * @param x (LineCtx*)
 * @param i (int)
 * @return (bool)
 */
static bool add_atomic_item(LineCtx* x, int i) {
    const Breaker* k = x->k;
    LBox* o          = x->f->items[i].box;
    Space s          = atomic_space(x->c);
    ly_layout(x->c->l, o, &s);
    const f32 w = o->m.l + ly_pw(o) + o->m.r, room = room_of(x) + EPS;
    if (k->x + w > room && k->x + w + give_back(x, i) > room && break_back(x))
        return true;
    add_leaf(x, i, w);
    return false;
}

/**
 * Add what a ruby annotation is wider than its base; returns whether the line ended before it.
 * @param x (LineCtx*)
 * @param i (int)
 * @return (bool)
 */
static bool add_ruby(LineCtx* x, int i) {
    const Breaker* k = x->k;
    LBox* o          = x->f->items[i].box;
    const int from   = ly_ruby_base(x->f->items, i);
    f32 w            = 0;
    for (size_t q = k->p.n; q-- > 0 && k->p.p[q].item >= from;)
        w += k->p.p[q].w;
    Space s = ruby_space(x->c, INDEF);

    ly_try(x->c->l, o, &s);
    w = MAX(0, o->m.l + ly_pw(o) + o->m.r - w);
    if (k->x + w > room_of(x) + EPS && w > 0 && break_back(x))
        return true;
    add_leaf(x, i, w);
    return false;
}

/**
 * Add a tab up to its tab stop; returns whether the line ended before it.
 * @param x (LineCtx*)
 * @param i (int)
 * @return (bool)
 */
static bool add_tab(LineCtx* x, int i) {
    Breaker* k      = x->k;
    const Item* it  = &x->f->items[i];
    const f32 w     = tab_width(x->c->l, x->c->b, it, k->x + x->indent);
    const bool hang = hangs(it);
    if (!hang && k->x + w > room_of(x) + EPS && k->cand.on) {
        take_cand(x);
        return true;
    }
    vec_push(&k->p, (Piece){.item = i, .a = it->start, .b = it->end, .w = w});
    k->x += w;
    k->trail = hang ? k->trail + w : 0;
    k->leaf  = true;
    return false;
}

typedef struct TextScan {
    const Item* it;
    int i;
    u32 a;
    f32 head, base;
    f32 x0, trail0;
    bool hang;
} TextScan;

/**
 * Return what is trimmed off the text when the line ends at p and is used wide, 0 or negative.
 * @param x (const LineCtx*)
 * @param s (const TextScan*)
 * @param p (u32)
 * @param used (f32)
 * @return (f32)
 */
static f32 end_trim(const LineCtx* x, const TextScan* s, u32 p, f32 used) {
    const Ifc* f = x->f;
    if (!f->edge || p < s->a + 3)
        return 0;
    const f32 room = room_of(x) + EPS, tail = line_end_trim(f, s->it, p, used > room);
    return used + tail > room && !(f->edge[p - 3] & EDGE_CUT_END) ? 0 : tail;
}

/**
 * End the line inside a word that is too wide, before byte t; false if all of it fits.
 * @param x (LineCtx*)
 * @param s (const TextScan*)
 * @param t (u32)
 * @return (bool)
 */
static bool cut_word(LineCtx* x, const TextScan* s, u32 t) {
    Breaker* k  = x->k;
    const u32 q = fit_graphemes(x->f, s->it, s->a, t, room_of(x) - s->x0, !k->leaf);
    if (q >= t)
        return false;
    if (q == s->a) {
        k->next = k->after;
        if (k->after.item == s->i)
            k->next.off = s->a;
        k->p.n = k->np_after;
    } else {
        vec_push(&k->p, (Piece){.item = s->i,
                                .a    = s->a,
                                .b    = q,
                                .w    = ly_adv(x->f, s->it, q) - s->base,
                                .head = s->head});
        k->x     = s->x0 + vec_last(&k->p).w;
        k->trail = 0;
        k->next  = (Pos){s->i, q};
        k->leaf  = true;
    }
    k->split = true;
    return true;
}

/**
 * Tell whether the text can break at p with a hyphen: after a soft one, or inside a word.
 * @param f (const Ifc*)
 * @param it (const Item*)
 * @param p (u32)
 * @return (bool)
 */
static bool breaks_with_hyphen(const Ifc* f, const Item* it, u32 p) {
    if (f->brk[p] == LY_BREAK_HYPHEN)
        return true;
    return it->shy && it->wrap && p >= 2 && (u8)f->text.p[p - 1] == 0xAD &&
           (u8)f->text.p[p - 2] == 0xC2 && f->brk[p] == UC_BREAK_ALLOWED;
}

/**
 * Make p, whose text without hanging spaces ends at t, the last break opportunity so far.
 * @param x (LineCtx*)
 * @param s (const TextScan*)
 * @param p (u32)
 * @param t (u32)
 * @param tail (f32)
 * @return (void)
 */
static void set_text_cand(LineCtx* x, const TextScan* s, u32 p, u32 t, f32 tail) {
    const Ifc* f   = x->f;
    Breaker* k     = x->k;
    const bool shy = breaks_with_hyphen(f, s->it, p), end = p == s->it->end;
    const f32 full = ly_adv(f, s->it, p) - s->base;
    k->x           = s->x0 + full;
    k->trail       = full - (ly_adv(f, s->it, t) - s->base) + (t == s->a ? s->trail0 : 0);
    set_cand(x, k->p.n, end ? (Pos){s->i + 1, 0} : (Pos){s->i, p});
    k->cand.has_cut = true;
    k->cand.hyphen  = shy;
    k->cand.cut     = (Piece){.item   = s->i,
                              .a      = s->a,
                              .b      = p,
                              .w      = full + tail,
                              .hyphen = shy,
                              .head   = s->head,
                              .tail   = tail};
    k->cand.x += tail;
    if (shy)
        k->cand.x += hyphen_width(x->c->l, s->it->cs);
    if (end)
        k->cand.on = s->i + 1 < x->to && !ly_ifc_empty(f, s->i + 1, x->to);
}

/**
 * Try the text up to the break opportunity or end of item p; returns whether the line is done.
 * @param x (LineCtx*)
 * @param s (const TextScan*)
 * @param p (u32)
 * @return (bool)
 */
static bool try_break(LineCtx* x, const TextScan* s, u32 p) {
    const Ifc* f   = x->f;
    Breaker* k     = x->k;
    const Item* it = s->it;
    const f32 room = room_of(x) + EPS;
    const bool end = p == it->end, shy = breaks_with_hyphen(f, it, p);
    const u32 t = s->hang ? trim_end(f, s->a, p, true) : p;

    f32 used       = t == s->a ? s->x0 - s->trail0 : s->x0 + ly_adv(f, it, t) - s->base;
    const f32 tail = t == p ? end_trim(x, s, p, used) : 0;
    used += tail;
    const bool over = used > room && (!end || used + give_back(x, s->i) > room);
    if (over && t > s->a) {
        if (k->cand.on) {
            take_cand(x);
            return true;
        }
        if (it->wrap && (it->cs->overflow_wrap || it->cs->word_break == 3) && cut_word(x, s, t))
            return true;
        k->overflow = true;
    }

    if (shy && (k->cand.on || it->cs->overflow_wrap) && used + hyphen_width(x->c->l, it->cs) > room)
        return false;
    if (end) {
        if (shy)
            set_text_cand(x, s, p, t, tail);
        return false;
    }
    set_text_cand(x, s, p, t, tail);
    if (over)
        take_cand(x);
    return over;
}

/**
 * Add item i, a text, from byte a on; returns whether the line ended before or inside it.
 * @param x (LineCtx*)
 * @param i (int)
 * @param a (u32)
 * @return (bool)
 */
static bool add_text(LineCtx* x, int i, u32 a) {
    const Ifc* f     = x->f;
    Breaker* k       = x->k;
    const Item* it   = &f->items[i];
    const u32 end    = it->end;
    const f32 head   = f->edge && !k->leaf ? line_start_trim(f, it, a, k->from) : 0;
    const TextScan s = {.it     = it,
                        .i      = i,
                        .a      = a,
                        .head   = head,
                        .base   = ly_adv(f, it, a) - head,
                        .x0     = k->x,
                        .trail0 = k->trail,
                        .hang   = hangs(it) || !it->wrap};
    for (u32 p = a + 1; p <= end; p++)
        if ((p == end || (ly_may_break(f->brk[p]) && it->wrap)) && try_break(x, &s, p))
            return true;
    const u32 t    = s.hang ? trim_end(f, a, end, true) : end;
    const f32 full = ly_adv(f, it, end) - s.base, used = s.x0 + full;

    const bool last = used > room_of(x) + EPS || (f->edge && ly_ifc_empty(f, i + 1, x->to));
    const f32 tail  = t == end && last ? end_trim(x, &s, end, used) : 0;
    vec_push(&k->p,
             (Piece){.item = i, .a = a, .b = end, .w = full + tail, .head = head, .tail = tail});
    k->x     = used + tail;
    k->trail = full - (ly_adv(f, it, t) - s.base) + (t == a ? s.trail0 : 0);
    k->leaf  = true;
    return false;
}

/**
 * Add item i to the line, a text from byte a on; returns whether the line is done.
 * @param x (LineCtx*)
 * @param i (int)
 * @param a (u32)
 * @return (bool)
 */
static bool add_item(LineCtx* x, int i, u32 a) {
    Breaker* k = x->k;
    switch (x->f->items[i].type) {
    case IT_OPEN:
    case IT_CLOSE:
        return add_edge(x, i);
    case IT_FLOAT:
        line_float(x, i);
        vec_push(&k->p, (Piece){.item = i});
        if (k->x - k->trail <= room_of(x) + EPS || !k->cand.on)
            return false;
        take_cand(x);
        return true;
    case IT_OOF:
        vec_push(&k->p, (Piece){.item = i});
        return false;
    case IT_WBR:
        vec_push(&k->p, (Piece){.item = i});
        k->leaf = true;
        return false;
    case IT_BR:
        end_at_br(x, i);
        return true;
    case IT_ATOMIC:
        return add_atomic_item(x, i);
    case IT_RUBY:
        return add_ruby(x, i);
    case IT_TAB:
        return add_tab(x, i);
    default:
        return add_text(x, i, a);
    }
}

/**
 * Fill k with the pieces of one line that starts at from, and set where the next one starts.
 * @param x (LineCtx*)
 * @param from (Pos)
 * @return (void)
 */
static void break_line(LineCtx* x, Pos from) {
    const Ifc* f = x->f;
    Breaker* k   = x->k;
    k->p.n = k->pending.n = 0;
    k->x = k->trail = 0;
    k->leaf = k->forced = k->overflow = k->hyphen = k->split = false;
    k->cand.on                                               = false;
    k->from = k->after = from;
    k->np_after        = 0;
    const Item* prev   = NULL;
    if (from.item < x->to) {
        const Item* it = &f->items[from.item];
        k->x           = cloned_edges(x, it->type == IT_CLOSE ? it->box : ly_parent(it->box));
    }
    for (int i = from.item; i < x->to; i++) {
        const Item* it = &f->items[i];
        const u32 a    = i == from.item && it->type == IT_TEXT ? from.off : it->start;
        if (is_leaf(it->type) && prev && break_between(f, prev, it)) {
            const int next = k->after.item;
            set_cand(x, k->np_after, (Pos){next, next == i ? a : f->items[next].start});
        }
        if (add_item(x, i, a))
            return;
        if (it->type == IT_WBR || it->type == IT_ATOMIC || it->type == IT_TAB ||
            it->type == IT_TEXT)
            prev = it;
        if (it->type == IT_OPEN)
            continue;
        k->after    = (Pos){i + 1, 0};
        k->np_after = k->p.n;
    }
    k->next = (Pos){x->to, 0};
}

typedef struct Justify {
    f32 extra;
    u32 from, end;
    f32 head, tail;
} Justify;

typedef struct Build {
    LineCtx* x;
    VEC(IBox) ib;
    VEC(Group) g;
    VEC(Piece)
    leaf;
    int cur;
    int gaps;
    Justify just;
    f32 total, hung;
    f32 loose;
    f32 up, h;
    f32 cx;
    int line;
    int* order;
    u8 base_level;
    bool rtl, final, anno, justify;
} Build;

/**
 * Extend a group to hold a box reaching up and down from its baseline.
 * @param g (Group*)
 * @param up (f32)
 * @param down (f32)
 * @return (void)
 */
static void extend(Group* g, f32 up, f32 down) {
    if (!g->any) {
        g->up   = up;
        g->down = down;
        g->any  = true;
        return;
    }
    g->up   = MAX(g->up, up);
    g->down = MAX(g->down, down);
}

/**
 * Vertical text is centred on its baseline, unless all of it lies on its side.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool central(const LBox* b) { return b->wm && !text_sideways(b->b.cs); }

enum {
    BL_AUTO,
    BL_TEXT_BOTTOM,
    BL_ALPHABETIC,
    BL_IDEOGRAPHIC,
    BL_MIDDLE,
    BL_CENTRAL,
    BL_MATH,
    BL_HANGING,
    BL_TEXT_TOP
};

/**
 * Return the BL_* of a baseline keyword, BL_AUTO for others.
 * @param s (Str)
 * @return (int)
 */
static int baseline_named(Str s) {
    static const char* const names[] = {"baseline",     "text-bottom", "alphabetic",
                                        "ideographic",  "middle",      "central",
                                        "mathematical", "hanging",     "text-top"};
    for (size_t i = 1; i < ARRAY_LEN(names); i++)
        if (str_eq(s, str_c(names[i])))
            return (int)i;
    return str_eq(s, S("before-edge")) || str_eq(s, S("text-before-edge")) ? BL_TEXT_TOP
           : str_eq(s, S("after-edge")) || str_eq(s, S("text-after-edge")) ? BL_TEXT_BOTTOM
                                                                           : BL_AUTO;
}

/**
 * Return the BL_* that a style aligns its content by.
 * @param line (const LBox*)
 * @param cs (const ComputedStyle*)
 * @return (int)
 */
static int dominant(const LBox* line, const ComputedStyle* cs) {
    const int d = cs->dominant_baseline;
    return d > BL_AUTO && d <= BL_TEXT_TOP ? d : central(line) ? BL_CENTRAL : BL_ALPHABETIC;
}

/**
 * A baseline of a box's font, in px above what the line aligns by default.
 * @param b (const IBox*)
 * @param which (int)
 * @return (f32)
 */
static f32 font_line(const IBox* b, int which) {
    const FontBaselines t = font_baselines(fontstack_primary(b->fi->st), b->fi->size);
    const f32 origin      = b->asc - b->fi->asc;
    switch (which) {
    case BL_TEXT_BOTTOM:
        return -b->desc;
    case BL_IDEOGRAPHIC:
        return origin + t.ideo_under;
    case BL_MIDDLE:
        return origin + (t.alphabetic + b->fi->xh) / 2;
    case BL_CENTRAL:
        return origin + t.central;
    case BL_MATH:
        return origin + t.math;
    case BL_HANGING:
        return origin + t.hanging;
    case BL_TEXT_TOP:
        return b->asc;
    default:
        return origin + t.alphabetic;
    }
}

/**
 * The same of a box without text: its edges and its middle.
 * @param which (int)
 * @param up (f32)
 * @param down (f32)
 * @return (f32)
 */
static f32 edge_line(int which, f32 up, f32 down) {
    return which == BL_HANGING || which == BL_TEXT_TOP                     ? up
           : which == BL_MIDDLE || which == BL_CENTRAL || which == BL_MATH ? (up - down) / 2
                                                                           : -down;
}

/**
 * alignment-baseline and baseline-shift, where vertical-align is at its initial value. me: the
 * inline box; NULL for an atomic one, which has a baseline of its own if has_base.
 * @param line (const LBox*)
 * @param cs (const ComputedStyle*)
 * @param p (const IBox*)
 * @param me (const IBox*)
 * @param has_base (bool)
 * @param up (f32)
 * @param down (f32)
 * @param line_height (f32)
 * @return (f32)
 */
static f32 align_line(const LBox* line, const ComputedStyle* cs, const IBox* p, const IBox* me,
                      bool has_base, f32 up, f32 down, f32 line_height) {
    const Str a = style_text(cs, PROP_alignment_baseline), s = style_text(cs, PROP_baseline_shift);
    int which = a.n ? baseline_named(a) : BL_AUTO;
    f32 y     = 0;
    if (!me && which == BL_AUTO && has_base && p->cs->dominant_baseline == 0)
        y = 0;
    else if (!me || which != BL_AUTO || me->fi != p->fi) {
        if (which == BL_AUTO)
            which = dominant(line, p->cs);
        const f32 mine = me ? font_line(me, which)
                         : has_base && which == dominant(line, line->b.cs)
                             ? 0
                             : edge_line(which, up, down);
        y              = mine - font_line(p, which);
    }
    if (s.n && !str_eq(s, S("baseline"))) {
        if (str_eq(s, S("sub")))
            y += p->fi->size / 5 + 1;
        else if (str_eq(s, S("super")))
            y -= p->fi->size / 3 + 1;
        else {
            f32 v = 0;
            if (s.p[s.n - 1] == '%')
                v = strtof(s.p, NULL) * line_height / 100;
            else
                css_parse_length(s, cs->font_size, &v);
            y -= v;
        }
    }
    return y;
}

/**
 * Baseline of a box with the extent up/down, relative to the baseline of its parent (positive is
 * lower).
 * @param cs (const ComputedStyle*)
 * @param p (const IBox*)
 * @param up (f32)
 * @param down (f32)
 * @param line_height (f32)
 * @return (f32)
 */
static f32 valign(const ComputedStyle* cs, const IBox* p, f32 up, f32 down, f32 line_height) {
    switch (cs->vertical_align) {
    case VA_SUB:
        return p->fi->size / 5 + 1;
    case VA_SUPER:
        return -(p->fi->size / 3 + 1);
    case VA_TEXT_TOP:
        return up - p->asc;
    case VA_TEXT_BOTTOM:
        return p->desc - down;
    case VA_MIDDLE:
        return (up - down - p->fi->xh) / 2;
    case VA_LEN:
        return -len_resolve(cs->valign_len, line_height);
    default:
        return 0;
    }
}

enum { LINE_TOP = 1, LINE_BOTTOM, LINE_CENTER };

/**
 * Return the LINE_* of a style that aligns with the line box, 0 when with the parent.
 * @param cs (const ComputedStyle*)
 * @return (u8)
 */
static u8 line_aligned(const ComputedStyle* cs) {
    if (cs->vertical_align != VA_BASELINE)
        return cs->vertical_align == VA_TOP      ? LINE_TOP
               : cs->vertical_align == VA_BOTTOM ? LINE_BOTTOM
                                                 : 0;
    const Str s = style_text(cs, PROP_baseline_shift);
    return !s.n                     ? 0
           : str_eq(s, S("top"))    ? LINE_TOP
           : str_eq(s, S("bottom")) ? LINE_BOTTOM
           : str_eq(s, S("center")) ? LINE_CENTER
                                    : 0;
}

/**
 * Return the y of a group's baseline in a line at y, of height h, with its baseline up below.
 * @param g (const Group*)
 * @param y (f32)
 * @param up (f32)
 * @param h (f32)
 * @return (f32)
 */
static f32 group_base(const Group* g, f32 y, f32 up, f32 h) {
    switch (g->align) {
    case LINE_TOP:
        return y + g->up;
    case LINE_BOTTOM:
        return y + h - g->down;
    case LINE_CENTER:
        return y + (h - g->up - g->down) / 2 + g->up;
    default:
        return y + up;
    }
}

/**
 * Start a group of boxes aligned together; returns its index.
 * @param B (Build*)
 * @param align (u8)
 * @return (int)
 */
static int new_group(Build* B, u8 align) {
    vec_push(&B->g, (Group){.align = align});
    return (int)B->g.n - 1;
}

/**
 * Add an inline box to the line and compute its extent and baseline shift; returns its index.
 * @param B (Build*)
 * @param b (LBox*)
 * @param cs (ComputedStyle*)
 * @param parent (int)
 * @return (int)
 */
static int push_ibox(Build* B, LBox* b, ComputedStyle* cs, int parent) {
    Layout* L          = B->x->c->l;
    const FontInfo* fi = ly_font(L, cs);
    f32 lh = ly_line_height(L, cs), lead = floorf((lh - (fi->asc + fi->desc)) / 2);
    IBox n = {.box       = b,
              .cs        = cs,
              .fi        = fi,
              .parent    = parent,
              .asc       = fi->asc,
              .desc      = fi->desc,
              .open_frag = -1};
    if (central(B->x->c->b)) {
        const f32 mid = font_baselines(fontstack_primary(fi->st), fi->size).central;
        n.asc         = fi->asc - mid;
        n.desc        = fi->desc + mid;
    }
    n.up   = n.asc + lead;
    n.down = lh - n.up;
    if (parent >= 0) {
        const IBox* p    = &B->ib.p[parent];
        n.group          = p->group;
        const u8 to_line = line_aligned(cs);
        if (to_line)
            n.group = new_group(B, to_line);
        else
            n.shift = p->shift + (cs->vertical_align == VA_BASELINE
                                      ? align_line(B->x->c->b, cs, p, &n, true, n.up, n.down, lh)
                                      : valign(cs, p, n.up, n.down, lh));
    }
    vec_push(&B->ib, n);
    return (int)B->ib.n - 1;
}

/**
 * Tell whether a box has any margin, border or padding.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool has_edges(const LBox* b) {
    const Edges *m = &b->m, *p = &b->pad, *r = &b->bor;
    return m->l != 0 || m->r != 0 || p->l != 0 || p->r != 0 || p->t != 0 || p->b != 0 ||
           r->l != 0 || r->r != 0 || r->t != 0 || r->b != 0;
}

/**
 * Return the index of an inline box, adding it and its parents when the line starts in it.
 * @param B (Build*)
 * @param b (LBox*)
 * @return (int)
 */
static int enter(Build* B, LBox* b) {
    if (b == B->x->c->b)
        return 0;
    int parent = enter(B, ly_parent(b));
    for (size_t i = 0; i < B->ib.n; i++)
        if (B->ib.p[i].box == b)
            return (int)i;
    inline_edges(B->x->c->l, b, B->x->c->w);
    ComputedStyle* cs = b->b.cs;
    return push_ibox(B, b, cs, parent);
}

/**
 * In vertical-lr the side that lines call "over" is the block's end. While a line is built
 * everything is measured from the over side; at the end the line is turned around.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool flipped(const LBox* b) { return b->wm == 2; }

/**
 * Return the margin on the over side of a line.
 * @param b (const LBox*)
 * @param flip (bool)
 * @return (f32)
 */
static f32 over_margin(const LBox* b, bool flip) { return flip ? b->m.b : b->m.t; }

/**
 * Return the baseline of an atomic box from its border edge, NAN when it has none.
 * @param b (const LBox*)
 * @return (f32)
 */
static f32 own_baseline(const LBox* b) {
    if (b->orth || b->b.is_replaced)
        return NAN;
    if (b->b.kind == BOX_BLOCK && ly_is_scroller(b) &&
        !(b->is_control && !el_is(b->b.node, T_textarea)) &&
        !style_text(b->b.cs, PROP_baseline_source).n)
        return NAN;
    const Str s     = style_text(b->b.cs, PROP_baseline_source);
    const bool last = str_eq(s, S("last")) || (!str_eq(s, S("first")) &&
                                               (b->b.kind == BOX_BLOCK || b->b.kind == BOX_MARKER));
    const f32 base  = last ? b->base2 : b->base1;
    return ly_is_scroller(b) ? CLAMP(base, 0, ly_ph(b)) : base;
}

/**
 * Return the distance from the over margin edge to the baseline used in the lines of c.
 * @param b (const LBox*)
 * @param c (const LBox*)
 * @return (f32)
 */
static f32 atomic_baseline(const LBox* b, const LBox* c) {
    const f32 h = b->m.t + ly_ph(b) + b->m.b, base = own_baseline(b);
    if (isnan(base) && b->is_control && !central(c) && el_is(b->b.node, T_input))
        return h - over_margin(b, !flipped(c)) -
               (ly_ph(b) > 0 && str_ieq(el_get((Element*)b->b.node, A_type), S("color"))
                    ? b->bor.b + b->pad.b + 4
                    : 0);
    if (isnan(base))
        return central(c) ? h / 2 : h;
    return over_margin(b, flipped(c)) + (flipped(c) ? ly_ph(b) - base : base);
}

/**
 * Return the TRIM_* bits of text-box-trim, 0 for anonymous boxes.
 * @param b (const LBox*)
 * @return (int)
 */
int ly_box_trim(const LBox* b) {
    if (b->b.anonymous)
        return 0;
    const Str s = style_text(b->b.cs, PROP_text_box_trim);
    return s.n < 6                      ? 0
           : str_eq(s, S("trim-both"))  ? TRIM_START | TRIM_END
           : str_eq(s, S("trim-start")) ? TRIM_START
                                        : TRIM_END;
}

/**
 * How far the edges that text-box-edge names are from the alphabetic baseline.
 * @param cs (const ComputedStyle*)
 * @param fi (const FontInfo*)
 * @param over (f32*)
 * @param under (f32*)
 * @return (void)
 */
static void text_edges(const ComputedStyle* cs, const FontInfo* fi, f32* over, f32* under) {
    const Str s           = style_text(cs, PROP_text_box_edge);
    const ptrdiff_t sp    = str_find_ch(s, ' ');
    const Str a           = sp < 0 ? s : str_sub(s, 0, (size_t)sp),
              z           = sp < 0 ? s : str_sub(s, (size_t)sp + 1, s.n);
    const FontBaselines t = font_baselines(fontstack_primary(fi->st), fi->size);

    *over  = str_eq(a, S("ideographic"))       ? t.ideo_over
             : str_eq(a, S("ideographic-ink")) ? t.face_over
             : str_eq(a, S("ex"))              ? fi->xh
             : str_eq(a, S("cap")) ? font_metrics(fontstack_primary(fi->st), fi->size).cap_height
                                   : fi->asc;
    *under = str_eq(z, S("ideographic"))       ? -t.ideo_under
             : str_eq(z, S("ideographic-ink")) ? -t.face_under
             : str_eq(z, S("alphabetic"))      ? 0
                                               : fi->desc;
}

/**
 * Tell whether justification may stretch around a character: CJK other than Hangul jamo.
 * @param c (u32)
 * @return (bool)
 */
static bool cjk(u32 c) {
    return (c >= 0x2E80 && c <= 0xA4CF && !(c >= 0x3130 && c <= 0x318F)) ||
           (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F) ||
           (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0x20000 && c <= 0x3FFFF);
}

/**
 * Tell whether justification stretches after the character at byte i.
 * @param t (const char*)
 * @param i (u32)
 * @param j (const Justify*)
 * @return (bool)
 */
static bool expands(const char* t, u32 i, const Justify* j) {
    if (i < j->from || i >= j->end)
        return false;
    const char *p = t + i, *e = t + j->end;
    u32 c = utf8_next(&p, e);
    if (c == ' ' || c == 0xA0)
        return true;
    if (p >= e)
        return false;
    u32 n = utf8_next(&p, e);
    return n != ' ' && n != 0xA0 && (cjk(c) || cjk(n));
}

/**
 * `text` is NULL for a hyphen or ellipsis: its glyphs do not belong to the Ifc and have to be kept.
 * @param s (LineSink*)
 * @param fr (Frag)
 * @param r (const ShapedRun*)
 * @param g0 (int)
 * @param n (int)
 * @param text (const char*)
 * @param j (const Justify*)
 * @return (void)
 */
static void emit_run(LineSink* s, Frag fr, const ShapedRun* r, int g0, int n, const char* text,
                     const Justify* j) {
    ShapedRun o = *r;
    o.g         = r->g + g0;
    o.n         = n;
    o.start     = fr.start;
    o.end       = fr.end;
    o.width     = 0;
    u32 own     = 0;
    if (j || !text) {
        own = (u32)s->glyphs.n + 1;
        for (int i = 0; i < n; i++) {
            ShapedGlyph g = o.g[i];
            if (j && j->extra > 0 && (i + 1 == n || o.g[i + 1].cluster != g.cluster) &&
                expands(text, g.cluster, j))
                g.adv += j->extra;
            if (j && !i) {
                g.adv += j->head;
                g.dx += j->head;
            }
            if (j && i + 1 == n)
                g.adv += j->tail;
            vec_push(&s->glyphs, g);
            o.width += g.adv;
        }
    } else
        for (int i = 0; i < n; i++)
            o.width += o.g[i].adv;
    vec_push(&s->runs, o);
    vec_push(&s->own, own);
    fr.run = (const ShapedRun*)(uintptr_t)s->runs.n;
    fr.r.w = o.width;
    vec_push(&s->frags, fr);
}

/**
 * Glyphs of r whose cluster lies in [a, b): clusters go up in ltr runs and down in rtl runs.
 * @param r (const ShapedRun*)
 * @param a (u32)
 * @param b (u32)
 * @param from (int*)
 * @param n (int*)
 * @return (void)
 */
static void slice(const ShapedRun* r, u32 a, u32 b, int* from, int* n) {
    bool rtl = r->level & 1;
    int lo = 0, hi = r->n;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (rtl ? r->g[m].cluster >= b : r->g[m].cluster < a)
            lo = m + 1;
        else
            hi = m;
    }
    *from = lo;
    hi    = r->n;
    int s = lo;
    while (s < hi) {
        int m = (s + hi) / 2;
        if (rtl ? r->g[m].cluster >= a : r->g[m].cluster < b)
            s = m + 1;
        else
            hi = m;
    }
    *n = s - lo;
}

/**
 * Emit the fragments of a text or tab piece, hyphen included, and move *cx past them.
 * @param B (Build*)
 * @param p (const Piece*)
 * @param cx (f32*)
 * @param base (f32)
 * @param j (Justify)
 * @param line (int)
 * @return (void)
 */
static void emit_text(Build* B, const Piece* p, f32* cx, f32 base, Justify j, int line) {
    RunCtx* c          = B->x->c;
    const Item* it     = &B->x->f->items[p->item];
    const FontInfo* fi = ly_font(c->l, it->cs);
    Frag fr            = {.kind     = FRAG_TEXT,
                          .box      = &it->box->b,
                          .baseline = base,
                          .line     = line,
                          .cs       = it->cs != it->box->b.cs ? it->cs : NULL};
    fr.r               = (Rect){*cx, base - fi->asc, 0, fi->asc + fi->desc};
    u32 a = p->a - it->start + it->box_off, b = p->b - it->start + it->box_off;
    bool rtl      = it->level & 1;
    ShapedRun* hy = NULL;
    int nhy       = 0;
    if (p->hyphen)
        hy = hyphen_run(c->l, it->cs, &nhy);
#define HYPHENS                                                                                    \
    do {                                                                                           \
        for (int h_ = 0; h_ < nhy; h_++) {                                                         \
            Frag q  = fr;                                                                          \
            q.r.x   = *cx;                                                                         \
            q.start = q.end = b;                                                                   \
            emit_run(c->out, q, &hy[h_], 0, hy[h_].n, NULL, NULL);                                 \
            *cx += vec_last(&c->out->frags).r.w;                                                   \
        }                                                                                          \
    } while (0)
    if (rtl)
        HYPHENS;
    if (it->type == IT_TAB) {
        fr.r.x   = *cx;
        fr.r.w   = p->w;
        fr.start = a;
        fr.end   = b;
        vec_push(&c->out->runs, (ShapedRun){.font  = fontstack_primary(fi->st),
                                            .size  = fi->size,
                                            .level = it->level,
                                            .start = a,
                                            .end   = b,
                                            .width = p->w});
        vec_push(&c->out->own, 0);
        fr.run = (const ShapedRun*)(uintptr_t)c->out->runs.n;
        vec_push(&c->out->frags, fr);
        *cx += p->w;
        return;
    }
    const u32 origin = it->start - it->box_off;
    const char* text = B->x->f->text.p + origin;
    j.from           = j.from > origin ? j.from - origin : 0;
    j.end            = j.end > origin ? j.end - origin : 0;
    for (int i = 0; i < it->nruns; i++) {
        const ShapedRun* r = &it->runs[i];
        u32 ra = MAX(a, r->start), rb = MIN(b, r->end);
        if (ra >= rb)
            continue;
        int from, n;
        slice(r, ra, rb, &from, &n);
        fr.start = ra;
        fr.end   = rb;
        fr.r.x   = *cx;
        j.head   = ra == a ? p->head : 0;
        j.tail   = rb == b ? p->tail : 0;
        emit_run(c->out, fr, r, from, n, text,
                 j.extra > 0 || j.head != 0 || j.tail != 0 ? &j : NULL);
        *cx += vec_last(&c->out->frags).r.w;
    }
    if (!rtl)
        HYPHENS;
#undef HYPHENS
}

/**
 * Tell whether inline box a is b or one of its ancestors.
 * @param B (const Build*)
 * @param a (int)
 * @param b (int)
 * @return (bool)
 */
static bool is_anc(const Build* B, int a, int b) {
    while (b > a)
        b = B->ib.p[b].parent;
    return a == b;
}

/**
 * Return the y of an inline box's baseline in a line at y of height h.
 * @param B (const Build*)
 * @param ib (int)
 * @param y (f32)
 * @param up (f32)
 * @param h (f32)
 * @return (f32)
 */
static f32 baseline_of(const Build* B, int ib, f32 y, f32 up, f32 h) {
    const IBox* b  = &B->ib.p[ib];
    const Group* g = &B->g.p[b->group];
    return group_base(g, y, up, h) + b->shift;
}

/**
 * Start the fragment of an inline box at *cx and move *cx past its left edge if it has one.
 * @param B (Build*)
 * @param i (int)
 * @param cx (f32*)
 * @param line (int)
 * @param y (f32)
 * @param up (f32)
 * @param h (f32)
 * @return (void)
 */
static void open_frag(Build* B, int i, f32* cx, int line, f32 y, f32 up, f32 h) {
    IBox* b     = &B->ib.p[i];
    LineSink* s = B->x->c->out;
    bool ltr = b->cs->direction != 1, first = false;
    f32 base = baseline_of(B, i, y, up, h);
    if (!b->left_done) {
        b->left_done = true;
        first        = (ltr ? b->starts : b->ends) || clones(b->box);
    }
    if (first)
        *cx += b->box->m.l;
    Frag f         = {.kind     = FRAG_INLINE,
                      .box      = &b->box->b,
                      .baseline = base,
                      .line     = line,
                      .cs       = b->cs != b->box->b.cs ? b->cs : NULL};
    const int trim = ly_box_trim(b->box);
    f32 cut_over = 0, cut_under = 0;
    if (trim) {
        text_edges(b->cs, b->fi, &cut_over, &cut_under);
        const bool flip = flipped(B->x->c->b);
        cut_over        = trim & (flip ? TRIM_END : TRIM_START) ? b->fi->asc - cut_over : 0;
        cut_under       = trim & (flip ? TRIM_START : TRIM_END) ? b->fi->desc - cut_under : 0;
    }
    f.r = (Rect){
        *cx,
        base + cut_over - b->asc -
            (flipped(B->x->c->b) ? b->box->pad.b + b->box->bor.b : b->box->pad.t + b->box->bor.t),
        0, b->fi->asc + b->fi->desc + ly_edge_h(b->box) - cut_over - cut_under};
    if (ltr)
        f.first = first;
    else
        f.last = first;
    if (first)
        *cx += b->box->bor.l + b->box->pad.l;
    vec_push(&s->frags, f);
    b->open_frag = (int)s->frags.n - 1;
}

/**
 * End the open fragment of an inline box, right edge included if it has one there.
 * @param B (Build*)
 * @param i (int)
 * @param cx (f32*)
 * @return (void)
 */
static void close_frag(Build* B, int i, f32* cx) {
    IBox* b   = &B->ib.p[i];
    Frag* f   = &B->x->c->out->frags.p[b->open_frag];
    bool ltr  = b->cs->direction != 1,
         edge = b->leaves == 0 && ((ltr ? b->ends : b->starts) || clones(b->box));
    if (edge)
        *cx += b->box->bor.r + b->box->pad.r;
    f->r.w = *cx - f->r.x;
    if (ltr)
        f->last = edge;
    else
        f->first = edge;
    if (edge)
        *cx += b->box->m.r;
    b->open_frag = -1;
}

/**
 * Return the alignment of a line: 0 left, 1 center, 2 right, 3 justify.
 * @param b (const LBox*)
 * @param last (bool)
 * @param rtl (bool)
 * @return (u8)
 */
static u8 align_of(const LBox* b, bool last, bool rtl) {
    static const u8 lasts[] = {255,      TA_START,  TA_END,     TA_LEFT,
                               TA_RIGHT, TA_CENTER, TA_JUSTIFY, TA_MATCH_PARENT};
    u8 ta = b->b.cs->text_align, tl = b->b.cs->text_align_last;
    if (last) {
        if (tl && tl < ARRAY_LEN(lasts))
            ta = lasts[tl];
        else if (ta == TA_JUSTIFY)
            ta = TA_START;
    }
    switch (ta) {
    case TA_START:
        return rtl ? 2 : 0;
    case TA_END:
        return rtl ? 0 : 2;
    case TA_RIGHT:
    case TA_WEBKIT_RIGHT:
        return 2;
    case TA_CENTER:
    case TA_WEBKIT_CENTER:
        return 1;
    case TA_JUSTIFY:
        return 3;
    default:
        return 0;
    }
}

/**
 * Return the number of places in bytes a..b that justification stretches.
 * @param f (const Ifc*)
 * @param a (u32)
 * @param b (u32)
 * @param j (const Justify*)
 * @return (int)
 */
static int count_gaps(const Ifc* f, u32 a, u32 b, const Justify* j) {
    int n = 0;
    for (u32 i = a; i < b; i++)
        if (((u8)f->text.p[i] & 0xC0) != 0x80)
            n += expands(f->text.p, i, j);
    return n;
}

/**
 * Takes the glyph cluster at one end off a text frag.
 * @param s (LineSink*)
 * @param f (Frag*)
 * @param run (ShapedRun*)
 * @param left (bool)
 * @return (void)
 */
static void drop_cluster(LineSink* s, Frag* f, ShapedRun* run, bool left) {
    u32* own             = &s->own.p[(uintptr_t)f->run - 1];
    const ShapedGlyph* g = *own ? s->glyphs.p + *own - 1 : run->g;
    const u32 c          = g[left ? 0 : run->n - 1].cluster;
    while (run->n && g[left ? 0 : run->n - 1].cluster == c) {
        f32 adv = g[left ? 0 : run->n - 1].adv;
        if (left) {
            f->r.x += adv;
            g++;
            run->g++;
            if (*own)
                ++*own;
        }
        f->r.w -= adv;
        run->width -= adv;
        run->n--;
    }
    if (left == (run->level & 1))
        f->end = MIN(f->end, c);
    else
        f->start = run->n ? MAX(f->start, g[left ? 0 : run->n - 1].cluster) : f->end;
}

/**
 * The text of a string as style_text() gives it. Line breaks count as spaces: a mark never makes a
 * line.
 * @param L (Layout*)
 * @param v (Str)
 * @return (Str)
 */
static Str mark_text(Layout* L, Str v) {
    Buf b = {0};
    for (size_t i = 1; i + 1 < v.n; i++) {
        u32 c = (u8)v.p[i];
        if (c >= 0x80) {
            buf_putc(&b, (char)c);
            continue;
        }
        if (c == '\\' && i + 2 < v.n) {
            c = (u8)v.p[++i];
            if (ch_hex((int)c) >= 0) {
                c = 0;
                for (int k = 0; k < 6 && i + 1 < v.n && ch_hex((u8)v.p[i]) >= 0; k++, i++)
                    c = c * 16 + (u32)ch_hex((u8)v.p[i]);
                if (i + 1 >= v.n || v.p[i] != ' ')
                    i--;
            }
        }
        if (!ch_ws((int)c) && c != 0x0B && c != 0x85 && c != 0x2028 && c != 0x2029)
            buf_put_cp(&b, c);
        else if (b.n && b.p[b.n - 1] != ' ')
            buf_putc(&b, ' ');
    }
    Str r = arena_str(&L->tmp, buf_str(&b));
    buf_free(&b);
    return r;
}

/**
 * The runs of a mark in visual order.
 * @param L (Layout*)
 * @param cs (const ComputedStyle*)
 * @param s (Str)
 * @param n (int*)
 * @return (ShapedRun*)
 */
static ShapedRun* shape_text(Layout* L, const ComputedStyle* cs, Str s, int* n) {
    if (str_eq(s, S("\xE2\x80\xA6")))
        return shape_mark(L, cs, s, S("..."), n);
    *n = 0;
    if (!s.n)
        return NULL;
    const int base = cs->direction == 1;
    if (!base && !ly_has_rtl(s))
        return shape_mark(L, cs, s, (Str){0}, n);
    u8* lv = arena_alloc(&L->tmp, s.n + 1);
    uc_bidi_levels(s, base, lv);
    u32 at[65];
    int parts = 0;
    for (u32 i = 0; i < s.n; i++)
        if (!i || (lv[i] != lv[i - 1] && parts < 64))
            at[parts++] = i;
    at[parts] = (u32)s.n;
    int order[64], hi = 0;
    for (int i = 0; i < parts; i++) {
        order[i] = i;
        hi       = MAX(hi, lv[at[i]]);
    }
    for (int q = hi; q > 0; q--)
        for (int i = 0; i < parts; i++) {
            int j = i;
            while (j < parts && lv[at[order[j]]] >= q)
                j++;
            for (int a = i, b = j - 1; a < b; a++, b--) {
                int t    = order[a];
                order[a] = order[b];
                order[b] = t;
            }
            if (j > i)
                i = j;
        }
    VEC(ShapedRun) all = {0};
    for (int i = 0; i < parts; i++) {
        ShapeOpts o;
        int k;
        ly_shape_opts(cs, lv[at[order[i]]] & 1, &o);
        ShapedRun* r = text_shape(ly_font(L, cs)->st, str_sub(s, at[order[i]], at[order[i] + 1]),
                                  &o, &L->tmp, &k);
        for (int q = 0; q < k; q++)
            vec_push(&all, r[q]);
    }
    ShapedRun* r = arena_array(&L->tmp, ShapedRun, all.n + 1);
    if (all.n)
        memcpy(r, all.p, all.n * sizeof *r);
    *n = (int)all.n;
    vec_free(&all);
    return r;
}

/**
 * Tell whether a property value is a string.
 * @param s (Str)
 * @return (bool)
 */
static bool quoted(Str s) { return s.n >= 2 && (s.p[0] == '"' || s.p[0] == '\''); }

/**
 * What a clamped line ends with; empty for nothing.
 * @param c (const RunCtx*)
 * @return (Str)
 */
static Str block_mark(const RunCtx* c) {
    if (!c->bfc->collapse)
        return S("\xE2\x80\xA6");
    const Str v = style_text(c->b->b.cs, PROP_block_ellipsis);
    return quoted(v)                             ? mark_text(c->l, v)
           : !v.n || str_eq(v, S("no-ellipsis")) ? (Str){0}
                                                 : S("\xE2\x80\xA6");
}

/**
 * text-overflow applies to the lines of anonymous blocks in the box as well.
 * @param b (const LBox*)
 * @return (bool)
 */
static bool cuts_overflow(const LBox* b) {
    while (b->b.anonymous && b->b.kind == BOX_BLOCK && !b->b.establishes_bfc && ly_parent(b))
        b = ly_parent(b);
    return b->ls->text_overflow == 1 && b->ovf_x != OVF_VISIBLE;
}

/**
 * text-overflow, and the "…" of a clamped line: hides what reaches past the edge and puts the
 * ellipsis there. The first character or box of the line stays in any case (css-overflow-3 5.1),
 * and may get clipped.
 * @param B (Build*)
 * @param n (Line*)
 * @param always (bool)
 * @param rtl (bool)
 * @return (void)
 */
static void ellipsize(Build* B, Line* n, bool always, bool rtl) {
    RunCtx* c   = B->x->c;
    LineSink* s = c->out;
    const f32 l = B->x->l, r = B->x->r;
    if (!always && (rtl ? n->x >= l - EPS : n->x + n->w <= r + EPS))
        return;
    ComputedStyle* cs = B->ib.p[0].cs;
    int nr;
    Str mark = S("\xE2\x80\xA6");
    if (always)
        mark = block_mark(c);
    if (!always || !mark.n) {
        const LBox* q = c->b;
        while (q->b.anonymous && ly_parent(q))
            q = ly_parent(q);
        const Str v = style_text(q->ls, PROP_text_overflow);
        if (always && !cuts_overflow(c->b))
            return;
        mark = quoted(v) ? mark_text(c->l, v) : S("\xE2\x80\xA6");
    }
    ShapedRun* e = shape_text(c->l, cs, mark, &nr);
    const f32 ew = runs_width(e, nr), edge = rtl ? l + ew : r - ew;
    const size_t from = (size_t)n->frag0, count = s->frags.n - from;
    f32 at    = rtl ? n->x + n->w : n->x;
    bool some = false;
    for (size_t k = 0; k < count; k++) {
        Frag* f = &s->frags.p[rtl ? from + count - 1 - k : from + k];
        if (f->kind == FRAG_INLINE)
            continue;
        ShapedRun* run = f->kind == FRAG_TEXT && f->run ? &s->runs.p[(uintptr_t)f->run - 1] : NULL;
#define OUT (rtl ? f->r.x < edge - EPS : f->r.x + f->r.w > edge + EPS)
        if (OUT) {
            if (run)
                while (run->n && OUT) {
                    const u32* own       = &s->own.p[(uintptr_t)f->run - 1];
                    const ShapedGlyph* g = *own ? s->glyphs.p + *own - 1 : run->g;
                    if (!some && g[0].cluster == g[run->n - 1].cluster)
                        break;
                    drop_cluster(s, f, run, rtl);
                }
            if (some && (!run || !run->n)) {
                f->line = -1;
                continue;
            }
        }
#undef OUT
        if (f->r.w > 0 || run)
            some = true;
        at = rtl ? f->r.x : f->r.x + f->r.w;
    }
    size_t w = from;
    for (size_t i = from; i < s->frags.n; i++)
        if (s->frags.p[i].line >= 0)
            s->frags.p[w++] = s->frags.p[i];
    s->frags.n         = w;
    const FontInfo* fi = B->ib.p[0].fi;
    f32 base           = n->baseline + fi->asc - B->ib.p[0].asc;
    if (rtl)
        at -= ew;
    for (int i = 0; i < nr; i++) {
        Frag f = {.kind     = FRAG_ELLIPSIS,
                  .box      = &c->b->b,
                  .baseline = base,
                  .r        = {at, base - fi->asc, 0, fi->asc + fi->desc},
                  .line     = (int)s->lines.n,
                  .cs       = cs != c->b->b.cs ? cs : NULL};
        emit_run(s, f, &e[i], 0, e[i].n, NULL, NULL);
        at += vec_last(&s->frags).r.w;
    }
}

/**
 * Room that ruby-align gives before a text, between its characters and after it.
 * @param cs (const ComputedStyle*)
 * @param room (f32)
 * @param gaps (int)
 * @param lead (f32*)
 * @param gap (f32*)
 * @param trail (f32*)
 * @return (void)
 */
static void ruby_align(const ComputedStyle* cs, f32 room, int gaps, f32* lead, f32* gap,
                       f32* trail) {
    const Str a = style_text(cs, PROP_ruby_align);
    *lead = *gap = *trail = 0;
    if (str_ieq(a, S("start")))
        *trail = room;
    else if (str_ieq(a, S("center")) || !gaps)
        *lead = *trail = room / 2;
    else if (str_ieq(a, S("space-between")))
        *gap = room / (f32)gaps;
    else {
        *gap  = room / (f32)(gaps + 1);
        *lead = *trail = *gap / 2;
    }
}

/**
 * Return the height of the emphasis marks of a text on one side of it, 0 without any there.
 * @param B (Build*)
 * @param it (const Item*)
 * @param under (bool)
 * @return (f32)
 */
static f32 marks_height(Build* B, const Item* it, bool under) {
    EmphasisMark em;
    return it->type == IT_TEXT && layout_emphasis(B->x->c->l, it->cs, &em) && em.under == under
               ? em.asc + em.desc
               : 0;
}

/**
 * Compute how far a leaf reaches above and below the baseline of box ib; false: it does not count.
 * @param B (const Build*)
 * @param it (const Item*)
 * @param p (const Piece*)
 * @param ib (const IBox*)
 * @param up (f32*)
 * @param down (f32*)
 * @return (bool)
 */
static bool base_extent(const Build* B, const Item* it, const Piece* p, const IBox* ib, f32* up,
                        f32* down) {
    const IBox* t = &B->ib.p[p->ib];
    const LBox* o = it->box;
    f32 u = t->asc, d = t->desc, sh = t->shift - ib->shift;
    if (it->type == IT_ATOMIC) {
        u  = atomic_baseline(o, B->x->c->b);
        d  = o->m.t + ly_ph(o) + o->m.b - u;
        sh = o->sx - ib->shift;
    } else if (it->type == IT_RUBY) {
        u = o->sx;
        d = o->sy;
    } else if (it->type != IT_TEXT)
        return false;
    *up   = u - sh;
    *down = d + sh;
    return true;
}

/**
 * Compute how far the annotation at p[i] of a line reaches and the room it gives its base.
 * @param B (Build*)
 * @param p (Piece*)
 * @param i (size_t)
 * @param dry (bool)
 * @return (void)
 */
static void ruby_line(Build* B, Piece* p, size_t i, bool dry) {
    const Ifc* f     = B->x->f;
    LBox* o          = f->items[p[i].item].box;
    const int from   = ly_ruby_base(f->items, p[i].item);
    const IBox* ib   = &B->ib.p[p[i].ib];
    const f32 h      = o->m.t + ly_ph(o) + o->m.b;
    const bool under = str_find(style_text(o->b.cs, PROP_ruby_position), S("under")) >= 0;
    size_t a         = i;
    f32 up = ib->asc, down = ib->desc, w = 0, marks = 0;
    while (a > 0 && (p[a - 1].item >= from || p[a - 1].item < 0))
        a--;
    Justify all = {0};
    int gaps    = 0;
    for (size_t q = a; q < i; q++) {
        if (p[q].item < 0)
            continue;
        const Item* it = &f->items[p[q].item];
        f32 u, d;
        if (!base_extent(B, it, &p[q], ib, &u, &d))
            continue;
        up    = MAX(up, u);
        down  = MAX(down, d);
        marks = MAX(marks, marks_height(B, it, under));
        if (it->type == IT_TEXT) {
            if (!all.end)
                all.from = p[q].a;
            all.end = p[q].b;
        }
    }
    o->sx = up + (under ? 0 : h);
    o->sy = down + (under ? h : 0);
    extend(&B->g.p[ib->group], o->sx + (under ? 0 : marks) - ib->shift,
           o->sy + (under ? marks : 0) + ib->shift);
    if (dry || p[i].w <= 0 || a == i)
        return;
    for (size_t q = a; q < i; q++)
        if (p[q].item >= 0 && f->items[p[q].item].type == IT_TEXT)
            gaps += count_gaps(f, p[q].a, p[q].b, &all);
    f32 lead, gap, trail;
    w = p[i].w;
    ruby_align(ib->cs, w, gaps, &lead, &gap, &trail);
    while (a < i && p[a].item < 0)
        a++;
    if (a == i)
        return;
    p[a].lead += lead;
    p[i].trail += trail;
    for (size_t q = a; q < i; q++)
        if (p[q].item >= 0 && f->items[p[q].item].type == IT_TEXT) {
            p[q].gap += gap;
            p[q].gap_end = all.end;
        }
}

/**
 * Add n to the number of leaves still to come in an inline box and in all around it.
 * @param B (Build*)
 * @param ib (int)
 * @param n (int)
 * @return (void)
 */
static void count_leaves(Build* B, int ib, int n) {
    for (; ib >= 0; ib = B->ib.p[ib].parent)
        B->ib.p[ib].leaves += n;
}

/**
 * Take the spaces at the end of a line out of its pieces, or mark them as hanging.
 * @param B (Build*)
 * @return (void)
 */
static void hang_spaces(Build* B) {
    const Ifc* f = B->x->f;
    Breaker* k   = B->x->k;
    for (size_t i = k->p.n; i-- > 0;) {
        Piece* p       = &k->p.p[i];
        const Item* it = &f->items[p->item];
        if (it->type == IT_BR || it->type == IT_OPEN || it->type == IT_CLOSE ||
            it->type == IT_FLOAT || it->type == IT_OOF || it->type == IT_WBR)
            continue;
        if (!is_leaf(it->type) || it->type == IT_ATOMIC || !hangs(it))
            break;
        if (it->type == IT_TAB) {
            *(B->final ? &B->loose : &B->hung) += p->w;
            p->eol = true;
            continue;
        }
        if (collapses_space(it)) {
            u32 t = trim_end(f, p->a, p->b, false);
            p->w -= ly_adv(f, it, p->b) - ly_adv(f, it, t);
            p->b = t;
        }
        u32 t = trim_end(f, p->a, p->b, true);
        f32 w = ly_adv(f, it, p->b) - ly_adv(f, it, t);
        *(B->final && !collapses_space(it) ? &B->loose : &B->hung) += w;
        if (t == p->a) {
            p->eol = true;
            continue;
        }
        if (w > 0 && f->bidi && it->level != B->base_level) {
            Piece cut = {.item = p->item, .a = t, .b = p->b, .w = w, .eol = true};
            p->b      = t;
            p->w -= w;
            vec_push(&k->p, cut);
            memmove(&k->p.p[i + 2], &k->p.p[i + 1], (k->p.n - i - 2) * sizeof cut);
            k->p.p[i + 1] = cut;
        }
        break;
    }
}

/**
 * Set the range of the text that justification may stretch.
 * @param B (Build*)
 * @return (void)
 */
static void justify_range(Build* B) {
    const Ifc* f     = B->x->f;
    const Breaker* k = B->x->k;
    for (size_t i = 0; i < k->p.n; i++) {
        const Piece* p = &k->p.p[i];
        const Item* it = &f->items[p->item];
        if (it->type == IT_TAB)
            B->just.from = it->end;
        if (is_leaf(it->type) && it->type != IT_BR && !p->eol)
            B->just.end = it->type != IT_TEXT      ? it->end
                          : B->hung + B->loose > 0 ? trim_end(f, p->a, p->b, true)
                                                   : p->b;
    }
}

/**
 * Align an atomic box and extend its group by it; keeps the shift and the group in sx, sy.
 * @param B (Build*)
 * @param o (LBox*)
 * @return (void)
 */
static void add_atomic(Build* B, LBox* o) {
    Layout* L     = B->x->c->l;
    const LBox* b = B->x->c->b;
    f32 up = atomic_baseline(o, b), down = o->m.t + ly_ph(o) + o->m.b - up;
    const u8 to_line = line_aligned(o->b.cs);
    const IBox* ib   = &B->ib.p[B->cur];
    int g            = ib->group;
    f32 sh           = 0;
    if (to_line)
        g = new_group(B, to_line);
    else if (o->b.cs->vertical_align == VA_BASELINE)
        sh = ib->shift + align_line(b, o->b.cs, ib, NULL, o->is_control || !isnan(own_baseline(o)),
                                    up, down, ly_line_height(L, o->b.cs));
    else
        sh = ib->shift + valign(o->b.cs, ib, up, down, ly_line_height(L, o->b.cs));
    extend(&B->g.p[g], up - sh, down + sh);
    o->sx = sh;
    o->sy = (f32)g;
}

/**
 * Extend the group of a text by its emphasis marks and by its fallback fonts, and count its gaps.
 * @param B (Build*)
 * @param it (const Item*)
 * @param p (const Piece*)
 * @return (void)
 */
static void text_extent(Build* B, const Item* it, const Piece* p) {
    const IBox* ib = &B->ib.p[B->cur];
    Group* g       = &B->g.p[ib->group];
    EmphasisMark em;
    if (layout_emphasis(B->x->c->l, it->cs, &em)) {
        const f32 need = em.asc + em.desc;
        extend(g, (em.under ? 0 : need) + ib->asc - ib->shift,
               (em.under ? need : 0) + ib->desc + ib->shift);
    }
    if (B->justify)
        B->gaps += count_gaps(B->x->f, p->a, p->b, &B->just);
    if (!it->cs->line_height_normal || ly_parent(it->box)->symbol)
        return;
    const bool centred = central(B->x->c->b);
    for (int r = 0; r < it->nruns; r++) {
        const ShapedRun* run = &it->runs[r];
        if (run->font == fontstack_primary(ib->fi->st))
            continue;
        const FontMetrics m = font_metrics(run->font, run->size);
        const f32 gap       = roundf(m.line_gap),
                  up        = roundf(m.ascent) -
                       (centred ? font_baselines(run->font, run->size).central : 0) +
                       floorf(gap / 2);
        extend(g, up - ib->shift, roundf(m.ascent) + roundf(m.descent) + gap - up + ib->shift);
    }
}

/**
 * Turn the pieces into leaves of a tree of inline boxes, aligning each and adding up the width.
 * @param B (Build*)
 * @return (void)
 */
static void read_pieces(Build* B) {
    const Breaker* k = B->x->k;
    u8 low           = 255;
    for (size_t i = 0; i < k->p.n; i++) {
        Piece p        = k->p.p[i];
        const Item* it = &B->x->f->items[p.item];
        B->total += p.w;
        if ((it->type == IT_OPEN || it->type == IT_CLOSE) &&
            (it->cs->unicode_bidi == 2 || it->cs->unicode_bidi >= 4))
            low = MIN(low, it->level);
        switch (it->type) {
        case IT_OPEN:
            B->cur                 = push_ibox(B, it->box, it->cs, B->cur);
            B->ib.p[B->cur].starts = true;
            continue;
        case IT_CLOSE: {
            IBox* ib = &B->ib.p[B->cur];
            ib->ends = true;
            if (!ib->leaves) {
                vec_push(&B->leaf, (Piece){.item = -1, .ib = B->cur, .low = low});
                low = 255;
                count_leaves(B, B->cur, 1);
            }
            B->cur = ib->parent;
            continue;
        }
        case IT_FLOAT:
            continue;
        case IT_ATOMIC:
            add_atomic(B, it->box);
            break;
        case IT_TEXT:
            if (p.a >= p.b && !p.hyphen)
                continue;
            B->ib.p[B->cur].has_text = true;
            text_extent(B, it, &p);
            break;
        case IT_TAB:
        case IT_BR:
            B->ib.p[B->cur].has_text = true;
            break;
        default:
            break;
        }
        p.ib  = B->cur;
        p.low = low;
        low   = 255;
        vec_push(&B->leaf, p);
        count_leaves(B, B->cur, 1);
    }
}

/**
 * Close the boxes that go on in the next line: cloned edges, and a leaf for those without one.
 * @param B (Build*)
 * @return (void)
 */
static void end_pieces(Build* B) {
    for (int q = B->cur; q > 0; q = B->ib.p[q].parent)
        if (clones(B->ib.p[q].box))
            B->total += edge_width(B->ib.p[q].box, false);
    for (int q = B->cur; q > 0; q = B->ib.p[q].parent)
        if (!B->ib.p[q].leaves) {
            vec_push(&B->leaf, (Piece){.item = -1, .ib = q, .low = 255});
            count_leaves(B, q, 1);
        }
}

/**
 * Compute the height of the line and its baseline from the extents of all groups.
 * @param B (Build*)
 * @return (void)
 */
static void line_extent(Build* B) {
    const Layout* L  = B->x->c->l;
    const bool quirk = L->quirks || L->limited_quirks;
    for (size_t i = 0; i < B->ib.n; i++) {
        const IBox* ib = &B->ib.p[i];

        if (quirk && !ib->has_text && !(i && has_edges(ib->box)))
            continue;
        extend(&B->g.p[ib->group], ib->up - ib->shift, ib->down + ib->shift);
    }
    const Group* root = &B->g.p[0];
    f32 up = root->any ? root->up : 0, down = root->any ? root->down : 0, h = up + down;
    for (size_t i = 1; i < B->g.n; i++) {
        const Group* g = &B->g.p[i];
        if (g->up + g->down <= h)
            continue;
        f32 more_h = g->up + g->down - h;
        up += g->align == LINE_BOTTOM ? more_h : g->align == LINE_CENTER ? more_h / 2 : 0;
        h += more_h;
    }
    B->up = up;
    B->h  = h;
}

/**
 * Set how much text-box-trim takes off both sides of this line, 0 where nothing is trimmed.
 * @param B (const Build*)
 * @return (void)
 */
static void trim_line(const Build* B) {
    LineCtx* x      = B->x;
    const RunCtx* c = x->c;
    x->trim_a = x->trim_z = 0;
    if (!(c->trim_a || c->trim_z) || !B->g.p[0].any)
        return;
    const IBox* root = &B->ib.p[0];
    const f32 base   = B->up + root->fi->asc - root->asc;
    f32 over, under;
    text_edges(root->cs, root->fi, &over, &under);
    over      = base - over;
    under     = B->h - base - under;
    x->trim_a = flipped(c->b) ? under : over;
    x->trim_z = flipped(c->b) ? over : under;
}

/**
 * Align the content in the line; returns the Line and leaves in cx where the content starts.
 * @param B (Build*)
 * @return (Line)
 */
static Line align_pieces(Build* B) {
    const LineCtx* x = B->x;
    const Breaker* k = x->k;
    const LBox* b    = x->c->b;
    const f32 avail  = x->r - x->l - x->indent;
    B->hung += CLAMP(B->total - B->hung - avail, 0, B->loose);
    f32 content = B->total - B->hung;
    if (k->hyphen)
        for (size_t i = B->leaf.n; i-- > 0;)
            if (B->leaf.p[i].item >= 0 && B->leaf.p[i].hyphen) {
                content += hyphen_width(x->c->l, x->f->items[B->leaf.p[i].item].cs);
                break;
            }
    u8 al    = align_of(b, B->final, B->rtl);
    f32 room = avail - content, lead = 0, trail = 0;
    if (B->anno && room > 0) {
        ruby_align(b->b.cs, room, B->gaps, &lead, &B->just.extra, &trail);
        content += (f32)B->gaps * B->just.extra;
        room = 0;
        al   = 0;
    }
    if (al == 3) {
        if (B->gaps && room > 0) {
            B->just.extra = room / (f32)B->gaps;
            content       = avail;
            room          = 0;
        }
        al = B->rtl ? 2 : 0;
    }
    f32 cx = x->l + (B->rtl ? 0 : x->indent) + lead;
    if (room > 0)
        cx += al == 1 ? room / 2 : al == 2 ? room : 0;
    else if (B->rtl)
        cx += room;
    B->cx = B->rtl && B->hung > 0 ? cx - B->hung : cx;
    return (Line){.y             = x->y,
                  .h             = B->h,
                  .baseline      = x->y + B->up,
                  .x             = cx,
                  .w             = content,
                  .frag0         = (int)x->c->out->frags.n,
                  .hard_break    = k->forced,
                  .start_box_off = k->p.n ? k->p.p[0].a : 0};
}

/**
 * Return the bidi level that leaf i is ordered by; before is that of the leaf before it.
 * @param B (const Build*)
 * @param i (size_t)
 * @param before (u8)
 * @return (u8)
 */
static u8 leaf_level(const Build* B, size_t i, u8 before) {
    const Piece* p = &B->leaf.p[i];
    if (p->item < 0)
        return before;
    const Item* it = &B->x->f->items[p->item];
    if (i && it->type == IT_RUBY)
        return before;
    return p->eol || it->type == IT_BR || it->type == IT_OOF ? B->base_level : it->level;
}

/**
 * Put the leaves in visual order (UAX#9 L2); order stays NULL when nothing can change.
 * @param B (Build*)
 * @return (void)
 */
static void visual_order(Build* B) {
    const size_t n = B->leaf.n;
    if (!B->x->f->bidi || n <= 1)
        return;
    int* order = B->order = xreallocarray(NULL, n, sizeof *order);
    u8 *lv = xmalloc(n), hi = 0, lo = 255;
    for (size_t i = 0; i < n; i++) {
        order[i] = (int)i;
        lv[i]    = leaf_level(B, i, i ? lv[i - 1] : B->base_level);
        hi       = MAX(hi, lv[i]);
        if (lv[i] & 1)
            lo = MIN(lo, lv[i]);
        if (B->leaf.p[i].low & 1)
            lo = MIN(lo, B->leaf.p[i].low);
    }
    for (int q = hi; q >= lo && lo != 255; q--)
        for (size_t i = 0; i < n;) {
            if (lv[i] < q) {
                i++;
                continue;
            }
            size_t j = i + 1;
            while (j < n && lv[j] >= q && B->leaf.p[j].low >= q)
                j++;
            for (size_t m = i, z = j - 1; m < z; m++, z--) {
                int t    = order[m];
                order[m] = order[z];
                order[z] = t;
            }
            i = j;
        }
    free(lv);
}

/**
 * Emit the fragment of a leaf at cx and move cx past it.
 * @param B (Build*)
 * @param p (Piece*)
 * @return (void)
 */
static void emit_leaf(Build* B, Piece* p) {
    const LineCtx* x = B->x;
    const RunCtx* c  = x->c;
    LineSink* s      = c->out;
    const Item* it   = &x->f->items[p->item];
    const IBox* ib   = &B->ib.p[p->ib];
    LBox* o          = it->box;
    const bool back  = it->level & 1;
    p->x0            = B->cx;
    B->cx += back ? p->trail : p->lead;
    const f32 base = baseline_of(B, p->ib, x->y, B->up, B->h) + ib->fi->asc - ib->asc;
    switch (it->type) {
    case IT_TEXT:
    case IT_TAB:
        p->frag = (int)s->frags.n;
        emit_text(B, p, &B->cx, base,
                  p->gap > 0 ? (Justify){.extra = p->gap, .from = p->a, .end = p->gap_end}
                             : B->just,
                  B->line);
        break;
    case IT_BR:
        if (o->b.kind == BOX_BR)
            vec_push(&s->frags,
                     (Frag){.kind     = FRAG_TEXT,
                            .box      = &o->b,
                            .r        = {B->cx, base - ib->fi->asc, 0, ib->fi->asc + ib->fi->desc},
                            .baseline = base,
                            .line     = B->line});
        break;
    case IT_ATOMIC: {
        const f32 bl = group_base(&B->g.p[(int)o->sy], x->y, B->up, B->h) + o->sx;
        o->x         = B->cx + o->m.l;
        o->y         = bl - atomic_baseline(o, c->b) + over_margin(o, flipped(c->b));
        vec_push(&s->frags, (Frag){.kind     = FRAG_ATOMIC,
                                   .box      = &o->b,
                                   .r        = {o->x, o->y, ly_pw(o), ly_ph(o)},
                                   .baseline = bl,
                                   .line     = B->line});
        B->cx += p->w;
        break;
    }
    case IT_OOF: {
        const bool inl  = ly_inline_before_oof(o),
                   lead = ly_ifc_empty(x->f, x->k->p.p[0].item, p->item);
        o->salign_x     = B->rtl ? 2 : 0;
        o->salign_y     = 0;
        o->sx           = inl ? B->cx : B->rtl ? c->x + c->w : c->x;
        o->sy           = inl || lead ? x->y : x->y + B->h;
        break;
    }
    case IT_RUBY:
        if (p->w > 0 && p->lead + p->trail <= 0)
            B->cx += p->w;
        p->frag = (int)s->frags.n;
        vec_push(&s->frags, (Frag){.kind = FRAG_ATOMIC, .box = &o->b, .line = B->line});
        break;
    default:
        break;
    }
    B->cx += back ? p->lead : p->trail;
    p->x1 = B->cx;
}

/**
 * Emit all leaves in visual order, opening and closing the inline boxes around them.
 * @param B (Build*)
 * @return (void)
 */
static void emit_leaves(Build* B) {
    int top = 0;
    for (size_t v = 0; v < B->leaf.n; v++) {
        Piece* p = &B->leaf.p[B->order ? B->order[v] : (int)v];
        while (!is_anc(B, top, p->ib)) {
            close_frag(B, top, &B->cx);
            top = B->ib.p[top].parent;
        }
        while (top != p->ib) {
            int z = p->ib;
            while (B->ib.p[z].parent != top)
                z = B->ib.p[z].parent;
            open_frag(B, z, &B->cx, B->line, B->x->y, B->up, B->h);
            top = z;
        }
        count_leaves(B, p->ib, -1);
        if (p->item >= 0)
            emit_leaf(B, p);
    }
    while (top > 0) {
        close_frag(B, top, &B->cx);
        top = B->ib.p[top].parent;
    }
}

/**
 * Move the emphasis marks of a piece of text out by h, for an annotation between them and it.
 * @param s (LineSink*)
 * @param t (const Piece*)
 * @param it (const Item*)
 * @param h (f32)
 * @return (void)
 */
static void lift_marks(LineSink* s, const Piece* t, const Item* it, f32 h) {
    const u32 a = t->a - it->start + it->box_off, b = t->b - it->start + it->box_off;
    for (size_t i = (size_t)t->frag; i < s->frags.n; i++) {
        Frag* f = &s->frags.p[i];
        if (f->kind != FRAG_TEXT || f->box != &it->box->b || f->start < a || f->end > b)
            return;
        f->marks += h;
    }
}

/**
 * Lay out the ruby annotations of the line over what their bases came to cover.
 * @param B (Build*)
 * @return (void)
 */
static void place_annotations(Build* B) {
    const LineCtx* x = B->x;
    const LBox* b    = x->c->b;
    const Item* its  = x->f->items;
    for (size_t i = 0; i < B->leaf.n; i++) {
        const Piece* p = &B->leaf.p[i];
        if (p->item < 0 || its[p->item].type != IT_RUBY)
            continue;
        LBox* o        = its[p->item].box;
        const int from = ly_ruby_base(its, p->item);
        f32 l = p->x0, r = p->x1;
        for (size_t q = i; q-- > 0 && (B->leaf.p[q].item >= from || B->leaf.p[q].item < 0);)
            if (B->leaf.p[q].item >= 0) {
                l = MIN(l, B->leaf.p[q].x0);
                r = MAX(r, B->leaf.p[q].x1);
            }
        const f32 bl = baseline_of(B, p->ib, x->y, B->up, B->h), ht = o->m.t + ly_ph(o) + o->m.b;
        const bool under = str_find(style_text(o->b.cs, PROP_ruby_position), S("under")) >= 0;
        Space sp         = ruby_space(x->c, MAX(r - l - o->m.l - o->m.r, ly_pw(o)));
        ly_layout(x->c->l, o, &sp);
        o->x        = l + o->m.l;
        o->y        = (under ? bl + o->sy - ht : bl - o->sx) + over_margin(o, flipped(b));
        Frag* f     = &x->c->out->frags.p[p->frag];
        f->r        = (Rect){o->x, o->y, ly_pw(o), ly_ph(o)};
        f->baseline = bl;
        for (size_t q = i; q-- > 0 && (B->leaf.p[q].item >= from || B->leaf.p[q].item < 0);) {
            const Piece* t = &B->leaf.p[q];
            if (t->item >= 0 && marks_height(B, &its[t->item], under) > 0)
                lift_marks(x->c->out, t, &its[t->item], ht);
        }
    }
}

/**
 * Turn a finished line upside down, for vertical-lr.
 * @param s (LineSink*)
 * @param n (Line*)
 * @return (void)
 */
static void flip_line(LineSink* s, Line* n) {
    const f32 z = 2 * n->y + n->h;
    for (size_t i = (size_t)n->frag0; i < s->frags.n; i++) {
        Frag* q     = &s->frags.p[i];
        q->r.y      = z - q->r.y - q->r.h;
        q->baseline = z - q->baseline;
        if (q->kind == FRAG_ATOMIC)
            LB(q->box)->y = q->r.y;
    }
    n->baseline = z - n->baseline;
}

/**
 * Append the measured line and its fragments to the sink; more: a clamp cuts the text after it.
 * @param B (Build*)
 * @param more (bool)
 * @return (void)
 */
static void emit_line(Build* B, bool more) {
    const LineCtx* x = B->x;
    LBox* b          = x->c->b;
    LineSink* s      = x->c->out;
    B->line          = (int)s->lines.n;
    Line ln          = align_pieces(B);
    visual_order(B);
    if (x->f == b->ifc1 && ln.w > 0) {
        const IBox* r = &B->ib.p[0];
        vec_push(&s->frags,
                 (Frag){.kind     = FRAG_INLINE,
                        .box      = &b->b,
                        .baseline = ln.baseline,
                        .line     = B->line,
                        .cs       = r->cs,
                        .r        = {ln.x, ln.baseline - r->asc, ln.w, r->fi->asc + r->fi->desc},
                        .first    = true,
                        .last     = true});
    }
    emit_leaves(B);
    place_annotations(B);
    if (more || cuts_overflow(b))
        ellipsize(B, &ln, more, B->rtl);
    ln.nfrags = (int)s->frags.n - ln.frag0;
    if (flipped(b))
        flip_line(s, &ln);
    vec_push(&s->lines, ln);
}

/**
 * Make room above the baseline of the first line of a list item for a picture that is its marker.
 * @param B (Build*)
 * @return (void)
 */
static void marker_extent(Build* B) {
    RunCtx* c = B->x->c;
    LBox* m   = c->first && c->b->outside_marker ? LB(c->b->b.first) : NULL;
    while (m && m->b.kind != BOX_MARKER)
        m = LB(m->b.next);
    if (!m || !m->b.first || !m->b.first->is_replaced)
        return;
    Space sp   = ly_space(c->w, INDEF);
    sp.avail_w = INFINITY;
    ly_layout(c->l, m, &sp);
    extend(&B->g.p[0], isnan(m->base1) ? m->h : m->base1, 0);
}

/**
 * Turn the pieces of a line into a Line at x->y, or with dry only measure; returns its height.
 * @param x (LineCtx*)
 * @param last (bool)
 * @param more (bool)
 * @param dry (bool)
 * @return (f32)
 */
static f32 build_line(LineCtx* x, bool last, bool more, bool dry) {
    LBox* b      = x->c->b;
    const Ifc* f = x->f;
    Breaker* k   = x->k;
    Build B      = {.x = x, .final = last || k->forced};
    vec_push(&B.g, (Group){0});
    push_ibox(&B, b, f == b->ifc1 ? ly_first_line_style(x->c->l, b) : b->b.cs, -1);

    B.base_level =
        b->b.cs->unicode_bidi == 5 && k->p.n ? f->items[k->p.p[0].item].para : f->base_level;
    B.rtl = B.base_level & 1;
    hang_spaces(&B);
    if (k->p.n) {
        const Item* it = &f->items[k->p.p[0].item];
        B.cur          = enter(&B, it->type == IT_CLOSE ? it->box : ly_parent(it->box));
    }
    for (int q = B.cur; q > 0; q = B.ib.p[q].parent)
        if (clones(B.ib.p[q].box))
            B.total += edge_width(B.ib.p[q].box, true);
    B.anno = b->b.cs->display == DISP_RUBY_TEXT &&
             !str_ieq(style_text(b->b.cs, PROP_ruby_align), S("start"));
    B.justify = !dry && (B.anno || align_of(b, B.final, B.rtl) == 3);
    if (B.justify)
        justify_range(&B);
    read_pieces(&B);
    for (size_t i = 0; i < B.leaf.n; i++)
        if (B.leaf.p[i].item >= 0 && f->items[B.leaf.p[i].item].type == IT_RUBY)
            ruby_line(&B, B.leaf.p, i, dry);
    end_pieces(&B);
    marker_extent(&B);
    line_extent(&B);
    trim_line(&B);
    if (!dry)
        emit_line(&B, more);
    free(B.order);
    vec_free(&B.leaf);
    vec_free(&B.ib);
    vec_free(&B.g);
    return B.h;
}

/**
 * A box in lines that a clamp leaves out: nothing of an earlier layout may stay to be found.
 * @param b (LBox*)
 * @return (void)
 */
void ly_hide(LBox* b) {
    for (LBox* c = b; c; c = c->b.oof && c != b ? ly_walk_skip(c, b) : ly_walk(c, b)) {
        c->cut = !c->b.oof || c == b;
        if (c->b.oof && c != b)
            continue;
        ly_lines_drop(c);
        ly_touch(c);
        c->valid     = false;
        c->ifc_dirty = true;
        c->x = c->y = c->sx = c->sy = c->w = c->h = 0;
        c->salign_x = c->salign_y = 0;
        c->m = c->pad = c->bor = c->sb = (Edges){0};
        c->base1 = c->base2 = NAN;
        for (int i = 0; i < c->nmeasured; i++)
            c->measured[i].intact = false;
    }
}

typedef struct Tally {
    int max, n, bad;
    Pos end;
} Tally;

/**
 * Return the width of an ellipsis mark.
 * @param L (Layout*)
 * @param cs (const ComputedStyle*)
 * @param mark (Str)
 * @return (f32)
 */
static f32 mark_width(Layout* L, const ComputedStyle* cs, Str mark) {
    int n;
    ShapedRun* r = shape_text(L, cs, mark, &n);
    return runs_width(r, n);
}

static f32 balance(RunCtx* c, Pos from, int to, f32 y);

/**
 * Go below the next float when the line does not fit beside the ones here; false if there is none.
 * @param x (LineCtx*)
 * @return (bool)
 */
static bool go_below_float(LineCtx* x) {
    const RunCtx* c = x->c;
    if (x->l <= c->x + EPS && x->r >= c->x + c->w - EPS)
        return false;
    f32 l = c->bfc_x + c->x, r = l + c->w,
        next = ly_float_lines(c->bfc, c->bfc_y + x->y, 0.01f, &l, &r);
    if (!isfinite(next) || next - c->bfc_y <= x->y + 0.001f)
        return false;
    x->nfloats = x->k->lead_n;
    x->placed  = MAX(x->placed, x->k->lead_item);
    ly_float_rewind(c->bfc, x->nfloats);
    x->y = next - c->bfc_y;
    return true;
}

/**
 * Break the line that starts at at, where its height leaves room for it beside the floats.
 * @param x (LineCtx*)
 * @param at (Pos)
 * @return (void)
 */
static void fit_line(LineCtx* x, Pos at) {
    const RunCtx* c = x->c;
    Breaker* k      = x->k;
    f32 h           = x->strut;
    bool lower      = false;
    x->nfloats = k->lead_n = c->bfc->f.n;
    k->lead_item           = 0;
    x->defer               = false;
    for (int tries = 0; tries < 10000; tries++) {
        x->h = h;
        read_band(x, h);
        const f32 l0 = x->l, r0 = x->r;
        break_line(x, at);
        if (k->overflow && !x->defer && c->bfc->f.n > k->lead_n) {
            x->defer = true;
            ly_float_rewind(c->bfc, k->lead_n);
            x->placed = MAX(x->placed, k->lead_item);
            continue;
        }
        if (k->overflow && go_below_float(x)) {
            h = x->strut;
            continue;
        }
        if (!ly_float_active(c->bfc, c->bfc_y + x->y))
            return;
        const f32 real = build_line(x, false, false, true);
        if (real <= h + EPS && (lower || real >= h - EPS || h <= x->strut))
            return;
        lower |= real < h;
        read_band(x, real);
        if (x->l <= l0 + EPS && x->r >= r0 - EPS && x->l >= l0 - EPS && x->r <= r0 + EPS)
            return;
        h = real;
        ly_float_rewind(c->bfc, x->nfloats);
    }
}

/**
 * Tell whether nothing after the broken line makes another line.
 * @param x (const LineCtx*)
 * @return (bool)
 */
static bool is_last_line(const LineCtx* x) {
    const Pos next = x->k->next;
    if (next.item >= x->to)
        return true;
    const Item* it = &x->f->items[next.item];
    return !(it->type == IT_TEXT && next.off > it->start) && ly_ifc_empty(x->f, next.item, x->to);
}

/**
 * Give what is left, which makes no line, to this line, and end there.
 * @param x (LineCtx*)
 * @return (void)
 */
static void take_rest(LineCtx* x) {
    Breaker* k = x->k;
    for (int i = k->next.item; i < x->to; i++) {
        const Item* it = &x->f->items[i];
        if (it->type == IT_FLOAT)
            vec_push(&k->pending, i);
        if (it->type == IT_OPEN || it->type == IT_CLOSE)
            inline_edges(x->c->l, it->box, x->c->w);
        if (it->type == IT_OOF && k->forced)
            continue;
        vec_push(&k->p, (Piece){.item = i});
    }
    k->next = (Pos){x->to, 0};
}

/**
 * Return how far the line moves down to where the fragmentation container has room, 0: it stays.
 * @param x (LineCtx*)
 * @param cut (bool)
 * @return (f32)
 */
static f32 frag_push(LineCtx* x, bool cut) {
    const RunCtx* c = x->c;
    if (c->bfc->frag_h <= 0 && !c->bfc->dry)
        return 0;
    const f32 at_y = c->bfc_y + x->y,
              push = ly_frag_push(c->bfc, at_y, build_line(x, false, false, true));
    if (cut && c->bfc->frag_h > 0 && !ly_frag_top(c->bfc, at_y))
        return ly_frag_next(c->bfc, at_y) - at_y;
    return push;
}

/**
 * Break the clamped line again where it leaves no room for the mark at its end.
 * @param x (LineCtx*)
 * @param at (Pos)
 * @return (void)
 */
static void make_room_for_mark(LineCtx* x, Pos at) {
    const RunCtx* c  = x->c;
    const Breaker* k = x->k;
    const f32 w = mark_width(c->l, c->b->b.cs, block_mark(c)), inset = x->inset;
    if (w <= 0 || k->x - k->trail + w <= room_of(x) + EPS)
        return;
    x->inset += w;
    break_line(x, at);
    x->inset = inset;
}

/**
 * Count a line that was only measured; returns whether counting ends with it.
 * @param t (Tally*)
 * @param x (const LineCtx*)
 * @param marked (bool)
 * @return (bool)
 */
static bool tally_line(Tally* t, const LineCtx* x, bool marked) {
    const RunCtx* c  = x->c;
    const Breaker* k = x->k;
    t->bad += k->split || k->overflow;
    if (marked && k->x - k->trail + mark_width(c->l, c->b->b.cs, block_mark(c)) > room_of(x) + EPS)
        t->bad++;
    t->end = k->next;
    return ++t->n > t->max || k->forced;
}

/**
 * Place the floats that the line pushed down below it.
 * @param x (const LineCtx*)
 * @return (void)
 */
static void place_pending(const LineCtx* x) {
    const RunCtx* c = x->c;
    for (size_t i = 0; i < x->k->pending.n; i++) {
        LBox* o = x->f->items[x->k->pending.p[i]].box;
        Rect r;
        ly_place_float(c->l, o, c->bfc, c->bfc_x + c->x, c->w, c->bfc_y + x->y, c->cbh, c->quirk_h,
                       INDEF, &r);
        o->x = r.x + o->m.l - c->bfc_x;
        o->y = r.y + o->m.t - c->bfc_y;
    }
}

/**
 * Move below the floats that a br with clear, the last item before end, asks to clear.
 * @param x (LineCtx*)
 * @param end (int)
 * @return (void)
 */
static void clear_after_br(LineCtx* x, int end) {
    const Item* brk = &x->f->items[end - 1];
    while (brk > x->f->items && brk->type == IT_CLOSE)
        brk--;
    if (brk->type == IT_BR && brk->box->b.kind == BOX_BR && brk->box->ps->clear)
        x->y = MAX(x->y, ly_float_clear(x->c->bfc, brk->box->ps->clear) - x->c->bfc_y);
}

/**
 * Set the static position of the out-of-flow boxes from item from on to the line that would come.
 * @param x (const LineCtx*)
 * @param from (int)
 * @return (void)
 */
static void place_static(const LineCtx* x, int from) {
    const RunCtx* c = x->c;
    const bool rtl  = ly_rtl(c->b);
    for (int i = from; i < x->to; i++) {
        if (x->f->items[i].type != IT_OOF)
            continue;
        LBox* o     = x->f->items[i].box;
        o->sx       = rtl ? c->x + c->w : c->x;
        o->sy       = x->y;
        o->salign_x = rtl ? 2 : 0;
        o->salign_y = 0;
    }
}

/**
 * Return where the next line starts, always behind at, whatever the text says.
 * @param x (const LineCtx*)
 * @param at (Pos)
 * @return (Pos)
 */
static Pos next_start(const LineCtx* x, Pos at) {
    const Item* items = x->c->ifc->items;
    const Pos n       = x->k->next;
    if (n.item == at.item && n.off <= at.off)
        return (Pos){at.item + 1, at.item + 1 < x->to ? items[at.item + 1].start : 0};
    if (n.item > at.item && n.item < x->to && n.off < items[n.item].start)
        return (Pos){n.item, items[n.item].start};
    return n;
}

/**
 * Hide the boxes from item from on, which come after a clamp.
 * @param x (const LineCtx*)
 * @param from (int)
 * @return (void)
 */
static void hide_rest(const LineCtx* x, int from) {
    for (int i = from; i < x->to; i++) {
        const Item* it = &x->c->ifc->items[i];
        LBox* o        = it->box;
        if (it->type == IT_ATOMIC || it->type == IT_FLOAT || it->type == IT_RUBY)
            ly_hide(o);
        if (it->type == IT_OOF) {
            o->sx       = x->c->x;
            o->sy       = x->y;
            o->salign_x = o->salign_y = 0;
        }
    }
}

/**
 * Build the broken line, or with dry measure it, and move y below it less what text-box-trim cuts.
 * @param x (LineCtx*)
 * @param last (bool)
 * @param clamped (bool)
 * @param dry (bool)
 * @return (void)
 */
static void add_line(LineCtx* x, bool last, bool clamped, bool dry) {
    RunCtx* c       = x->c;
    const bool more = clamped && !last;
    if (c->trim_a && !dry) {
        build_line(x, last, more, true);
        x->y -= x->trim_a;
    }
    x->y += build_line(x, last, more, dry);
    if (c->trim_z && !dry && (last || clamped))
        x->y -= x->trim_z;
    if (!dry)
        c->trim_a = false;
}

/**
 * Count the finished line in its block formatting context, for widows, orphans and line-clamp.
 * @param x (const LineCtx*)
 * @param dry (bool)
 * @return (void)
 */
static void count_line(const LineCtx* x, bool dry) {
    Bfc* bfc    = x->c->bfc;
    const f32 y = x->c->bfc_y + x->y;
    if (!dry) {
        bfc->lines++;
        if (y <= bfc->limit + EPS && bfc->fit == bfc->lines - 1)
            bfc->fit++;
    }
    if (bfc->clamp && --bfc->clamp == 0) {
        bfc->clamped = true;
        bfc->clamp_y = y;
    }
}

/**
 * Lay out lines beside the floats, or with t only count them; returns the y below them.
 * @param c (RunCtx*)
 * @param from (Pos)
 * @param to (int)
 * @param y (f32)
 * @param inset (f32)
 * @param t (Tally*)
 * @return (f32)
 */
static f32 run_lines(RunCtx* c, Pos from, int to, f32 y, f32 inset, Tally* t) {
    int nlines      = 0;
    int kept        = 0;
    const LBox* b   = c->b;
    Breaker k       = {.forced = true};
    LineCtx x       = {.c = c, .y = y, .k = &k, .to = to, .inset = inset};
    Pos at          = from;
    const bool even = !t && b->b.cs->text_wrap == 2 && c->bfc->frag_h <= 0;
    c->bfc->pushed |= b->b.cs->text_wrap == 2;
    while (at.item < to && !c->bfc->clamped) {
        if (even && k.forced)
            x.inset = balance(c, at, to, x.y);
        x.f      = c->first && b->first_line ? ly_ifc(c->l, c->b, true) : c->ifc;
        x.indent = c->first ? len_resolve(b->ls->text_indent, c->w) : 0;
        x.strut  = ly_line_height(c->l, b->b.cs);
        x.placed = kept;
        kept     = 0;
        fit_line(&x, at);
        bool last       = is_last_line(&x);
        const int after = last && k.forced ? k.next.item : to;
        if (last)
            take_rest(&x);
        const f32 push = frag_push(&x, !t && c->cut > 0 && nlines == c->cut);
        if (push > 0) {
            if (c->first && !t)
                c->b->lead_push = true;
            ly_float_rewind(c->bfc, x.nfloats);
            kept = x.placed;
            x.y += push;
            continue;
        }
        nlines++;
        const bool clamped = c->bfc->clamp == 1;
        if (clamped && c->bfc->collapse) {
            make_room_for_mark(&x, at);
            last = false;
        }
        add_line(&x, last, clamped, t != NULL);
        if (t && tally_line(t, &x, clamped && !last))
            break;
        place_pending(&x);
        if (k.forced)
            clear_after_br(&x, last ? after : k.next.item);
        place_static(&x, after);
        count_line(&x, t != NULL);
        c->first = false;
        at       = next_start(&x, at);
    }
    if (!t)
        hide_rest(&x, at.item);
    vec_free(&k.p);
    vec_free(&k.pending);
    return x.y;
}

enum { BALANCE_MAX = 10 };

/**
 * Return how much narrower the lines up to a forced break can be without getting more.
 * @param c (RunCtx*)
 * @param from (Pos)
 * @param to (int)
 * @param y (f32)
 * @return (f32)
 */
static f32 balance(RunCtx* c, Pos from, int to, f32 y) {
    const Bfc s = *c->bfc;
    bool first  = c->first;
    size_t nf   = c->bfc->f.n;
    Tally want  = {.max = BALANCE_MAX};
#define COUNT(inset, t)                                                                            \
    do {                                                                                           \
        run_lines(c, from, to, y, inset, t);                                                       \
        ly_float_rewind(c->bfc, nf);                                                               \
        c->first        = first;                                                                   \
        c->bfc->clamp   = s.clamp;                                                                 \
        c->bfc->clamped = s.clamped;                                                               \
        c->bfc->clamp_y = s.clamp_y;                                                               \
    } while (0)
    COUNT(0, &want);
    if (want.n < 2 || want.n > BALANCE_MAX)
        return 0;
    f32 lo = 0, hi = c->w;
    while (hi - lo > 0.5f) {
        f32 mid = (lo + hi) / 2;
        Tally t = {.max = want.n};
        COUNT(mid, &t);
        bool same = t.n <= want.n && t.bad <= want.bad &&
                    (t.end.item > want.end.item ||
                     (t.end.item == want.end.item && t.end.off >= want.end.off));
        if (same)
            lo = mid;
        else
            hi = mid;
    }
#undef COUNT
    return lo;
}

/**
 * Lay out the items from..to as lines from y down; returns the y below the last one.
 * @param c (RunCtx*)
 * @param from (int)
 * @param to (int)
 * @param y (f32)
 * @return (f32)
 */
f32 ly_run_lines(RunCtx* c, int from, int to, f32 y) {
    return run_lines(c, (Pos){from, c->ifc->items[from].start}, to, y, 0, NULL);
}

/**
 * Free the lines and fragments of a box.
 * @param b (LBox*)
 * @return (void)
 */
void ly_lines_drop(LBox* b) {
    if (b->b.frags && b->b.frags != b->lfrags)
        free(b->b.frags);
    free(b->lineblob);
    b->lineblob = NULL;
    b->lfrags   = NULL;
    b->b.frags  = NULL;
    if (b->b.lines != b->own_lines)
        free(b->b.lines);
    b->b.lines = b->own_lines = NULL;
    b->b.nlines = b->b.nfrags = 0;
}

/**
 * Move what a sink collected into the box as one allocation, and free the sink.
 * @param b (LBox*)
 * @param s (LineSink*)
 * @return (void)
 */
void ly_lines_finish(LBox* b, LineSink* s) {
    ly_lines_drop(b);
    size_t a = s->lines.n * sizeof(Line), f = s->frags.n * sizeof(Frag),
           r = s->runs.n * sizeof(ShapedRun), g = s->glyphs.n * sizeof(ShapedGlyph);
    if (s->lines.n) {
        char* m = b->lineblob = xmalloc(a + f + r + g + 32);
        b->lfrags             = (Frag*)(void*)m;
        ShapedRun* runs       = (ShapedRun*)(void*)(m + f);
        ShapedGlyph* gl       = (ShapedGlyph*)(void*)(m + f + r);
        b->b.lines = b->own_lines = (Line*)(void*)(m + f + r + g);
        if (f)
            memcpy(b->lfrags, s->frags.p, f);
        if (r)
            memcpy(runs, s->runs.p, r);
        if (g)
            memcpy(gl, s->glyphs.p, g);
        memcpy(b->b.lines, s->lines.p, a);
        for (size_t i = 0; i < s->runs.n; i++)
            if (s->own.p[i])
                runs[i].g = gl + s->own.p[i] - 1;
        for (size_t i = 0; i < s->frags.n; i++)
            if (b->lfrags[i].run)
                b->lfrags[i].run = &runs[(uintptr_t)b->lfrags[i].run - 1];
        b->b.nlines = (int)s->lines.n;
        b->b.nfrags = (int)s->frags.n;
        b->b.frags  = b->lfrags;
    }
    vec_free(&s->lines);
    vec_free(&s->frags);
    vec_free(&s->runs);
    vec_free(&s->glyphs);
    vec_free(&s->own);
}

typedef struct Widths {
    MinMax m;
    f32 line, trail;
    f32 kept;
    f32 word, wtrail;
    f32 fl, fr;
} Widths;

/**
 * End the unbreakable part that is being measured.
 * @param s (Widths*)
 * @return (void)
 */
static void end_word(Widths* s) {
    s->m.min = MAX(s->m.min, s->word - s->wtrail);
    s->word = s->wtrail = 0;
}

/**
 * End the line that is being measured, and the floats beside it.
 * @param s (Widths*)
 * @return (void)
 */
static void end_line(Widths* s) {
    end_word(s);
    s->m.max = MAX(s->m.max, s->line - s->trail + s->kept + s->fl + s->fr);
    s->line = s->trail = s->kept = 0;
    s->fl = s->fr = 0;
}

/**
 * Add something that no line can break in: line in the widest case, word in the narrowest.
 * @param s (Widths*)
 * @param line (f32)
 * @param word (f32)
 * @return (void)
 */
static void add_solid(Widths* s, f32 line, f32 word) {
    s->line += line;
    s->word += word;
    s->trail = s->wtrail = s->kept = 0;
}

/**
 * Add the contribution of a float beside the line. One that its margin pulls out of the container
 * takes no room, and gives none to the line either.
 * @param s (Widths*)
 * @param o (const LBox*)
 * @param k (MinMax)
 * @return (void)
 */
static void add_float(Widths* s, const LBox* o, MinMax k) {
    const u8 cl = o->ps->clear;
    s->m.min    = MAX(s->m.min, k.min);
    if (cl) {
        s->m.max = MAX(s->m.max, s->line - s->trail + s->fl + s->fr);
        if (cl & 1)
            s->fl = 0;
        if (cl & 2)
            s->fr = 0;
    }
    *(o->ps->float_ == FLOAT_LEFT ? &s->fl : &s->fr) += MAX(0, k.max);
}

/**
 * Return the width of the widest grapheme of a text; hang: spaces do not count.
 * @param f (const Ifc*)
 * @param it (const Item*)
 * @param hang (bool)
 * @return (f32)
 */
static f32 widest_grapheme(const Ifc* f, const Item* it, bool hang) {
    const Str s = str_sub(f->text, 0, it->end);
    f32 w       = 0;
    for (u32 q = it->start; q < it->end;) {
        const u32 z = (u32)uc_next_grapheme(s, q);
        if (f->text.p[q] != ' ' || !hang)
            w = MAX(w, ly_adv(f, it, z) - ly_adv(f, it, q));
        q = z;
    }
    return w;
}

/**
 * Add a text to the sums, word by word.
 * @param L (Layout*)
 * @param f (const Ifc*)
 * @param it (const Item*)
 * @param s (Widths*)
 * @return (void)
 */
static void add_words(Layout* L, const Ifc* f, const Item* it, Widths* s) {
    const bool hang = hangs(it),
               any  = it->wrap && (it->cs->overflow_wrap == 2 || it->cs->word_break == 3);
    if (any)
        s->m.min = MAX(s->m.min, widest_grapheme(f, it, hang));
    for (u32 a = it->start, p = a + 1; p <= it->end; p++) {
        const bool last = p == it->end;
        if (!last && !(it->wrap && ly_may_break(f->brk[p])))
            continue;
        const u32 t  = hang ? trim_end(f, a, p, true) : p;
        const f32 w  = ly_adv(f, it, p) - ly_adv(f, it, a),
                  tw = w - (ly_adv(f, it, t) - ly_adv(f, it, a));
        s->wtrail    = any ? 0 : t == a ? s->wtrail + tw : tw;
        s->word      = any ? 0 : s->word + w;
        if (!last) {
            if (breaks_with_hyphen(f, it, p))
                s->word += hyphen_width(L, it->cs);
            end_word(s);
        }
        a = p;
    }
    const u32 t    = hang ? trim_end(f, it->start, it->end, true) : it->end;
    const f32 full = ly_adv(f, it, it->end), tw = full - ly_adv(f, it, t);
    s->line += full;
    if (t > it->start)
        s->kept = 0;
    if (hang && !collapses_space(it))
        s->kept += tw;
    s->trail = t == it->start ? s->trail + tw : tw;
}

/**
 * Return the width of one edge of an inline box with percentages as 0; its edges stay as they are.
 * @param L (Layout*)
 * @param o (LBox*)
 * @param start (bool)
 * @return (f32)
 */
static f32 intrinsic_edge(Layout* L, LBox* o, bool start) {
    const Edges m = o->m, pad = o->pad, bor = o->bor;
    inline_edges(L, o, 0);
    const f32 w = edge_width(o, start);
    o->m        = m;
    o->pad      = pad;
    o->bor      = bor;
    return w;
}

/**
 * Return the min- and max-content width of the inline content of a box.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param h (f32)
 * @return (MinMax)
 */
MinMax ly_ifc_minmax(Layout* L, LBox* b, f32 h) {
    const Ifc* f     = ly_ifc(L, b, false);
    const Item* prev = NULL;
    Widths s         = {0};
    s.line = s.word = b->ls->text_indent.kind == LEN_PX ? b->ls->text_indent.v : 0;
    for (int i = 0; i < f->n; i++) {
        const Item* it = &f->items[i];
        if (is_leaf(it->type) && prev && break_between(f, prev, it))
            end_word(&s);
        switch (it->type) {
        case IT_OPEN:
        case IT_CLOSE: {
            const f32 w = intrinsic_edge(L, it->box, it->type == IT_OPEN);
            s.line += w;
            s.word += w;
            break;
        }
        case IT_FLOAT:
            add_float(&s, it->box, ly_contrib(L, it->box, h));
            break;
        case IT_BLOCK: {
            end_line(&s);
            const MinMax k = ly_contrib(L, it->box, h);
            s.m.min        = MAX(s.m.min, k.min);
            s.m.max        = MAX(s.m.max, k.max);
            prev           = NULL;
            break;
        }
        case IT_BR:
            end_line(&s);
            prev = NULL;
            break;
        case IT_ATOMIC: {
            const MinMax k = ly_contrib(L, it->box, h);
            add_solid(&s, k.max, k.min);
            prev = it;
            break;
        }
        case IT_RUBY: {
            const f32 w = ruby_more(L, f, i, 0);
            add_solid(&s, w, w);
            break;
        }
        case IT_TAB: {
            const f32 w = tab_width(L, b, it, s.line);
            if (hangs(it)) {
                s.line += w;
                s.word += w;
                s.trail += w;
                s.wtrail += w;
                s.kept += w;
            } else
                add_solid(&s, w, w);
            prev = it;
            break;
        }
        case IT_WBR:
            prev = it;
            break;
        case IT_TEXT:
            add_words(L, f, it, &s);
            prev = it;
            break;
        default:
            break;
        }
    }
    end_line(&s);
    MinMax m = s.m;
    if (isnan(m.max) || m.max < m.min)
        m.max = m.min;

    if (m.max > 0)
        m.max = ceilf(m.max * 64 - 0.01f) / 64;
    if (m.min > 0)
        m.min = ceilf(m.min * 64 - 0.01f) / 64;
    m.max = MAX(m.max, m.min);
    return m;
}
