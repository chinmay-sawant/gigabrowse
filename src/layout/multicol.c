#include "internal.h"

enum { MAX_COLUMNS = 1000, MAX_TRIES = 40 };

#define AGAIN 1e-3f

/**
 * Tell whether a box is a multi-column container.
 * @param b (const LBox*)
 * @return (bool)
 */
bool ly_is_multicol(const LBox* b) {
    return (b->b.kind == BOX_BLOCK || b->b.kind == BOX_TABLE_CELL ||
            b->b.kind == BOX_TABLE_CAPTION) &&
           !b->b.anonymous && !b->is_control && !b->b.is_replaced &&
           !el_is(b->b.node, T_fieldset) &&
           (b->ls->col_count > 0 || b->ls->col_width.kind == LEN_PX);
}

/**
 * Return the column gap; w is what percentages refer to, or INDEF.
 * @param b (const LBox*)
 * @param w (f32)
 * @return (f32)
 */
static f32 gap_of(const LBox* b, f32 w) {
    return b->ls->col_gap.kind == LEN_NORMAL ? b->ls->font_size : ly_gap(b->ls->col_gap, w);
}

/**
 * Return the number of columns, with their width in *cw (css-multicol 3.4).
 * @param b (const LBox*)
 * @param w (f32)
 * @param gap (f32)
 * @param cw (f32*)
 * @return (int)
 */
static int columns(const LBox* b, f32 w, f32 gap, f32* cw) {
    const ComputedStyle* s = b->ls;
    int n                  = s->col_count > 0 ? MIN(s->col_count, MAX_COLUMNS) : MAX_COLUMNS;
    if (s->col_width.kind == LEN_PX) {
        f32 fit = floorf((w + gap) / MAX(s->col_width.v + gap, 1e-3f) + 1e-4f);
        n       = fit < (f32)n ? MAX(1, (int)fit) : n;
    }
    *cw = MAX(0, (w - gap * (f32)(n - 1)) / (f32)n);
    return n;
}

/**
 * Return the intrinsic widths of a multi-column box from those of its content.
 * @param b (const LBox*)
 * @param m (MinMax)
 * @return (MinMax)
 */
MinMax ly_multicol_minmax(const LBox* b, MinMax m) {
    const ComputedStyle* s = b->ls;
    f32 n = (f32)CLAMP(s->col_count, 1, MAX_COLUMNS), gaps = gap_of(b, INDEF) * (n - 1);
    if (s->col_width.kind == LEN_PX)
        return (MinMax){MIN(m.min, s->col_width.v), MAX(m.max, s->col_width.v) * n + gaps};
    return (MinMax){m.min * n + gaps, m.max * n + gaps};
}

/**
 * Return the index of the column set that y of the strip lies in.
 * @param c (const Columns*)
 * @param y (f32)
 * @return (int)
 */
static int set_at(const Columns* c, f32 y) {
    int i = 0;
    while (i + 1 < c->n && y >= c->set[i + 1].y0 - 0.01f)
        i++;
    return i;
}

/**
 * Return the index of the column of a set that y of the strip lies in.
 * @param s (const ColSet*)
 * @param y (f32)
 * @return (int)
 */
static int column_at(const ColSet* s, f32 y) {
    return s->h > 0
               ? (int)fmaxf(fminf(floorf((y - s->y0) / s->h + 1e-4f), (f32)MAX(s->cols - 1, 0)), 0)
               : 0;
}

/**
 * Return how far what is at y of the strip moves to get into its column.
 * @param mc (const LBox*)
 * @param y (f32)
 * @return (Point)
 */
Point ly_strip_shift(const LBox* mc, f32 y) {
    const Columns* c = mc->cols;
    if (!c || !c->n)
        return (Point){0, 0};
    const ColSet* s = &c->set[set_at(c, y)];
    int k           = column_at(s, y);
    return (Point){(f32)k * (ly_rtl(mc) ? -c->stride : c->stride), s->out - s->y0 - (f32)k * s->h};
}

/**
 * Tell whether what begins at y of the strip is a spanner or in one: columns do not cut it.
 * @param mc (const LBox*)
 * @param y (f32)
 * @return (bool)
 */
bool ly_in_spanner(const LBox* mc, f32 y) {
    const Columns* c = mc->cols;
    return c && c->n && c->set[set_at(c, y)].span;
}

/**
 * The next part of [*y, end) of the strip that stands in one column, spanners left out: [*y, *z).
 * False when there is none.
 * @param mc (const LBox*)
 * @param y (f32*)
 * @param end (f32)
 * @param z (f32*)
 * @return (bool)
 */
bool ly_strip_part(const LBox* mc, f32* y, f32 end, f32* z) {
    const Columns* c = mc->cols;
    for (int i = c && c->n ? set_at(c, *y) : INT_MAX; c && i < c->n; i++) {
        const ColSet* s = &c->set[i];
        *y              = MAX(*y, s->y0);
        if (*y >= end - 0.02f)
            return false;
        if (s->span)
            continue;
        int k     = column_at(s, *y);
        bool last = k >= s->cols - 1;
        *z        = !last ? s->y0 + (f32)(k + 1) * s->h : i + 1 < c->n ? s->end : INFINITY;
        *z        = MIN(*z, end);
        if (*z > *y + 0.02f)
            return true;
    }
    return false;
}

typedef struct Need {
    f32 h, more, tallest;
    int rows;
    bool even;
} Need;

struct Mc {
    Layout* L;
    LBox* b;
    Inner* in;
    f32 cx, cw, gap, out, limit;
    int ncols, nth;
    bool fill;
    Pages* pages;
    bool pour;
    bool late;
    Strut st;
    VEC(ColSet) set;
    VEC(Need) need;
    Arena mem;
};

/**
 * Return where the page ends that a set of columns is on.
 * @param m (const Mc*)
 * @param out (f32)
 * @return (f32)
 */
static f32 page_end(const Mc* m, f32 out) {
    const f32 y = m->in->sp->frag_y;
    return y + ly_page_end(m->pages, out - y);
}

/**
 * Return the row of columns that has y of the strip.
 * @param f (const Bfc*)
 * @param y (f32)
 * @return (ColRow)
 */
ColRow ly_col_row(const Bfc* f, f32 y) {
    const ColRow* r = f->rows;
    while (!r->last && y - f->frag_y >= r[1].y - 0.01f)
        r++;
    return *r;
}

/**
 * Return where the next row begins, for a thing at the top of a column that is only too short for
 * it on this page.
 * @param f (const Bfc*)
 * @param y (f32)
 * @param h (f32)
 * @return (f32) -INFINITY: it stays
 */
f32 ly_row_skip(const Bfc* f, f32 y, f32 h) {
    if (!f->rows)
        return -INFINITY;
    const ColRow r = ly_col_row(f, y);
    return r.last || h <= r.h + 0.01f || h > f->frag_h ? -INFINITY : f->frag_y + r.end;
}

/**
 * Note that columns higher by some amount would have kept a thing at y in its place.
 * @param f (Bfc*)
 * @param y (f32)
 * @param by (f32)
 * @return (void)
 */
void ly_short(Bfc* f, f32 y, f32 by) {
    if (!f->rows || ly_col_row(f, y).last)
        f->shortage = MIN(f->shortage, by);
}

/**
 * Plan the rows of a set that is too high for the page it begins on.
 * @param m (const Mc*)
 * @param q (Need*)
 * @param out (f32) where it begins
 * @param tall (f32) the length of the strip
 * @return (void)
 */
static void plan_rows(const Mc* m, Need* q, f32 out, f32 tall) {
    const f32 n = (f32)m->ncols;
    f32 end     = page_end(m, out);
    q->rows     = 1;
    while (q->rows < (m->pour ? 1 : 2) || tall > (end - out) * n) {
        tall = MAX(tall - (end - out) * n, 0);
        out  = end;
        end  = page_end(m, out);
        q->rows++;
    }
    q->h    = m->pour ? end - out : MIN(MAX(MAX(tall / n, q->tallest), 1), end - out);
    q->more = AGAIN;
}

/**
 * Lay out the rows of an open set.
 * @param m (Mc*)
 * @param f (Bfc*)
 * @param out (f32)
 * @return (void)
 */
static void open_rows(Mc* m, Bfc* f, f32 out) {
    const Need* q = &m->need.p[m->nth];
    ColRow* row   = arena_array(&m->mem, ColRow, q->rows);
    f32 y         = 0;
    for (int i = 1; i <= q->rows; i++) {
        const f32 end = page_end(m, out), room = end - out;
        const f32 h   = i == q->rows ? MIN(q->h, room) : room;
        const f32 top = y;
        y += h * (f32)m->ncols;
        row[i - 1] = (ColRow){top, y, h, out, room, i == q->rows};
        out        = end;
    }
    f->rows   = row;
    f->frag_h = ly_page_room(m->pages);
}

/**
 * Start a set of columns at y of the strip, as high as earlier passes found necessary.
 * @param m (Mc*)
 * @param f (Bfc*)
 * @param y (f32)
 * @return (void)
 */
static void open_set(Mc* m, Bfc* f, f32 y) {
    while (m->need.n <= (size_t)m->nth)
        vec_push(&m->need, (Need){0});
    f32 out = m->out + strut_sum(m->st), room = MAX(0, m->limit - (out - ly_cy(m->b)));
    if (m->pages) {
        const f32 end = page_end(m, out), line = 2 * ly_line_height(m->L, m->b->b.cs);
        if (end - out < line && end - out < ly_page_room(m->pages) / 2) {
            m->late |= !m->set.n;
            out = end;
        }
    }
    f->rows     = NULL;
    f->frag_y   = y;
    f->frag_h   = f->dry ? 0 : m->fill ? room : MIN(m->need.p[m->nth].h, room);
    f->shortage = INFINITY;
    f->tallest  = 0;
    f->cuts.n   = 0;
    vec_push(&m->set,
             (ColSet){.y0 = y, .end = y, .out = out, .cols = 1, .h = f->frag_h, .room = room});
    if (m->need.p[m->nth].rows)
        open_rows(m, f, out);
}

/**
 * The height to begin balancing with: every column as full as the next, with the breaks that are
 * left over going to the tallest parts between forced breaks. The real height is this or a little
 * more, as not everything can be cut.
 * @param f (const Bfc*)
 * @param y (f32)
 * @param end (f32)
 * @param ncols (int)
 * @return (f32)
 */
static f32 even_height(const Bfc* f, f32 y, f32 end, int ncols) {
    size_t n   = MIN(f->cuts.n + 1, (size_t)MAX_COLUMNS);
    int* extra = xcalloc(n, sizeof *extra);
    f32 h      = 0;
    for (int left = ncols - (int)n;; left--) {
        size_t best = 0;
        h           = 0;
        for (size_t i = 0; i < n; i++) {
            f32 a = i ? f->cuts.p[i - 1] : y, z = i + 1 < n ? f->cuts.p[i] : end,
                part = (z - a) / (f32)(extra[i] + 1);
            if (part > h) {
                h    = part;
                best = i;
            }
        }
        if (left <= 0)
            break;
        extra[best]++;
    }
    free(extra);
    return MAX(h, f->tallest);
}

/**
 * Turn the rows of the open set into sets, up to the one the content stops in, which stays open.
 * @param m (Mc*)
 * @param f (const Bfc*)
 * @param last (f32)
 * @return (int) how many there are
 */
static int close_rows(Mc* m, const Bfc* f, f32 last) {
    const ColRow* r = f->rows;
    const f32 from  = f->frag_y;
    for (int n = 1;; r++, n++) {
        ColSet* s = &vec_last(&m->set);
        *s = (ColSet){.y0 = from + r->y, .end = from + r->y, .out = r->out, .cols = 1, .h = r->h};
        s->room = r->room;
        if (r->last || last <= from + r->end + 0.01f)
            return n;
        s->end  = from + r->end;
        s->used = s->rule = r->h;
        s->cols           = m->ncols;
        vec_push(&m->set, (ColSet){0});
    }
}

/**
 * Find out how much higher the last columns must be, as there are too many of them.
 * @param m (const Mc*)
 * @param f (const Bfc*)
 * @param s (const ColSet*)
 * @param tall (f32) the length of the strip in them
 * @param q (Need*)
 * @return (void)
 */
static void ask_more(const Mc* m, const Bfc* f, const ColSet* s, f32 tall, Need* q) {
    const f32 n = (f32)m->ncols;
    q->more     = isfinite(f->shortage) ? MAX(f->shortage, 0.02f) : MAX(s->h * 0.05f, 1);
    if (q->rows)
        q->more = MAX(q->more, tall / n - s->h);
    if (!m->pages)
        return;
    const f32 room = page_end(m, s->out) - s->out;
    if (q->rows && s->h >= room - 0.01f) {
        q->rows++;
        q->h    = m->pour ? INFINITY : MAX(tall / n - room, 1);
        q->more = AGAIN;
    } else if (!q->rows && s->h + q->more > room)
        plan_rows(m, q, s->out, tall);
}

/**
 * last, end: where the content stops, without and with its last margin. Returns the strip position
 * below.
 * @param m (Mc*)
 * @param f (Bfc*)
 * @param last (f32)
 * @param end (f32)
 * @return (f32)
 */
static f32 close_set(Mc* m, Bfc* f, f32 last, f32 end) {
    Need* q        = &m->need.p[m->nth];
    last           = MAX(MAX(last, ly_float_bottom(f)), vec_last(&m->set).y0);
    const int rows = f->rows ? close_rows(m, f, last) : 0;
    ColSet* s      = &vec_last(&m->set);
    end            = MAX(end, last);
    const f32 tall = last - s->y0;
    q->more        = 0;
    if (f->dry) {
        q->h       = even_height(f, s->y0, last, m->ncols);
        q->tallest = f->tallest;
        if (m->pages && (m->pour || q->h > page_end(m, s->out) - s->out))
            plan_rows(m, q, s->out, tall);
    } else if (tall > 0 && s->h > 0) {
        s->cols = (int)fmaxf(fminf(ceilf(tall / s->h - 1e-3f), 100000), 1);
        if (!m->fill && s->cols > m->ncols && (q->rows || s->h < s->room - 0.01f))
            ask_more(m, f, s, tall, q);
        else if (rows > 1 && !q->even && !m->pour) {
            q->rows = rows;
            q->h    = MAX(tall / (f32)m->ncols, q->tallest);
            q->even = true;
            q->more = AGAIN;
        }
    }
    s->end  = last;
    s->used = s->rule = s->cols > 1 ? s->h
                        : s->h > 0  ? MIN(end - s->y0, MAX(s->h, tall))
                                    : end - s->y0;
    if (s->used > 0) {
        m->out = s->out + s->used;
        m->st  = (Strut){0};
    }
    return MAX(end, s->y0 + (f32)s->cols * s->h) + 16;
}

/**
 * Tell whether a child is a column-span: all box.
 * @param c (const LBox*)
 * @return (bool)
 */
bool ly_spans(const LBox* c) {
    return c->ps->col_span_all && c->is_block_level && !c->b.oof && !c->b.is_float &&
           !c->b.anonymous && c->b.kind != BOX_MARKER;
}

/**
 * Close the columns, lay out a spanner at *x, *y and open new ones; returns the y to go on at.
 * @param f (Bfc*)
 * @param c (LBox*)
 * @param last (f32)
 * @param end (f32)
 * @param x (f32*)
 * @param y (f32*)
 * @return (f32)
 */
f32 ly_spanner(Bfc* f, LBox* c, f32 last, f32 end, f32* x, f32* y) {
    Mc* m     = f->mc;
    LBox* b   = m->b;
    f->pushed = true;
    f32 at    = close_set(m, f, last, end);
    Space sp  = ly_space(m->in->w, m->in->h);
    ly_layout(m->L, c, &sp);
    m->st = strut_add(m->st, c->m.t);
    m->out += strut_sum(m->st);
    if (m->pages && ly_ph(c) <= ly_page_room(m->pages) && m->out + ly_ph(c) > page_end(m, m->out))
        m->out = page_end(m, m->out);
    f32 room = m->in->w - ly_pw(c) - c->m.l - c->m.r;
    bool al = len_is_auto(c->ps->margin[SIDE_LEFT]), ar = len_is_auto(c->ps->margin[SIDE_RIGHT]);
    if (room > 0 && (al || ar)) {
        if (al)
            c->m.l = ar ? room / 2 : room;
        if (ar)
            c->m.r = room - (al ? c->m.l : 0);
    }
    *x = ly_rtl(b) ? ly_cx(b) + m->in->w - c->m.r - ly_pw(c) : ly_cx(b) + c->m.l;
    *y = at;
    vec_push(&m->set, (ColSet){.y0   = at,
                               .end  = at + ly_ph(c),
                               .out  = m->out,
                               .used = ly_ph(c),
                               .cols = 1,
                               .span = true});
    m->nth++;
    m->out += ly_ph(c);
    m->st = strut_add((Strut){0}, c->m.b);
    at += ly_ph(c) + 16;
    open_set(m, f, at);
    return at;
}

/**
 * Record the state of the columns, for ly_mc_rewind().
 * @param f (const Bfc*)
 * @return (McMark)
 */
McMark ly_mc_mark(const Bfc* f) {
    McMark k = {.frag_h = f->frag_h, .frag_y = f->frag_y, .shortage = f->shortage, .rows = f->rows};
    if (f->mc) {
        k.nsets = f->mc->set.n;
        k.nth   = f->mc->nth;
        k.out   = f->mc->out;
        k.st    = f->mc->st;
        k.top   = vec_last(&f->mc->set);
    }
    return k;
}

/**
 * Return the number of column sets so far, 0 outside of columns.
 * @param f (const Bfc*)
 * @return (size_t)
 */
size_t ly_mc_sets(const Bfc* f) { return f->mc ? f->mc->set.n : 0; }

/**
 * Go back to a recorded state of the columns, if sets were added since.
 * @param f (Bfc*)
 * @param k (const McMark*)
 * @return (void)
 */
void ly_mc_rewind(Bfc* f, const McMark* k) {
    if (!f->mc || f->mc->set.n == k->nsets)
        return;
    f->mc->set.n          = k->nsets;
    f->mc->nth            = k->nth;
    vec_last(&f->mc->set) = k->top;
    f->mc->out            = k->out;
    f->mc->st             = k->st;
    f->frag_h             = k->frag_h;
    f->frag_y             = k->frag_y;
    f->rows               = k->rows;
    f->shortage           = k->shortage;
}

/**
 * Move the baselines of a multi-column box from the strip to its columns.
 * @param b (LBox*)
 * @return (void)
 */
static void baselines(LBox* b) {
    if (!isnan(b->base1))
        b->base1 += ly_strip_shift(b, b->base1).y;
    if (!isnan(b->base2))
        b->base2 += ly_strip_shift(b, b->base2).y;
    EACH_CHILD (c, b) {
        if (c->b.oof || c->orth || c->b.kind != BOX_BLOCK || c->b.is_float)
            continue;
        const f32 lo = c->y + c->base1, hi = c->y + c->base2;
        if (!isnan(lo) && !isnan(b->base1))
            b->base1 = MIN(b->base1, lo + ly_strip_shift(b, lo).y);
        if (!isnan(hi) && !isnan(b->base2))
            b->base2 = MAX(b->base2, hi + ly_strip_shift(b, hi).y);
    }
}

/**
 * Lay out a multi-column box, flowing its content until the columns are balanced.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param in (Inner*)
 * @return (void)
 */
void ly_multicol_layout(Layout* L, LBox* b, Inner* in) {
    Mc m          = {.L = L, .b = b, .in = in, .gap = gap_of(b, in->w)};
    LineSink sink = {0};
    const f32 top = ly_cy(b);
    m.ncols       = columns(b, in->w, m.gap, &m.cw);
    m.cx          = ly_cx(b) + (ly_rtl(b) ? in->w - m.cw : 0);
    m.limit       = is_def(in->h)           ? in->h
                    : is_def(in->sp->fix_h) ? MAX(0, in->sp->fix_h - ly_edge_h(b) - ly_sb_h(b))
                                            : in->max_h;
    m.fill        = b->ls->col_fill == 1 && isfinite(m.limit);
    m.pages       = in->sp->frag_h > 0 && !isfinite(m.limit) ? in->sp->pages : NULL;
    m.pour        = m.pages && b->ls->col_fill == 1;
    b->top        = strut_add((Strut){0}, b->m.t);
    b->bottom     = strut_add((Strut){0}, b->m.b);
    for (int i = 0; i <= MAX_TRIES; i++) {
        Bfc f = {.dry = i == 0, .mc = &m};
        f32 last;
        sink.lines.n = sink.frags.n = sink.runs.n = sink.glyphs.n = sink.own.n = 0;
        m.set.n                                                                = 0;
        m.nth                                                                  = 0;
        m.late                                                                 = false;
        m.out                                                                  = top;
        m.st                                                                   = (Strut){0};
        b->base1 = b->base2 = NAN;
        open_set(&m, &f, top);
        f32 end = ly_flow_part(L, b, in, &f, m.cx, m.cw, top, &sink, &last);
        close_set(&m, &f, last, end);
        ly_bfc_free(&f);
        bool again = i == 0;
        for (int k = 0; k <= m.nth; k++)
            if (m.need.p[k].more > 0) {
                Need* q = &m.need.p[k];
                q->h += i > 12 ? MAX(q->more, q->h * 0.08f) : q->more;
                again = true;
            }
        if (!again)
            break;
    }
    m.out += strut_sum(m.st);
    in->content_h = MAX(0, m.out - top);
    if (is_def(in->h))
        for (size_t k = m.set.n; k-- > 0;)
            if (m.set.p[k].used > 0) {
                ColSet* s = &m.set.p[k];
                if (!s->span)
                    s->rule = MAX(s->used, in->h - (s->out - top));
                break;
            }
    ly_lines_finish(b, &sink);
    free(b->cols);
    b->cols         = xcalloc(1, sizeof *b->cols + m.set.n * sizeof(ColSet));
    b->cols->n      = (int)m.set.n;
    b->cols->stride = m.cw + m.gap;
    b->cols->width  = m.cw;
    memcpy(b->cols->set, m.set.p, m.set.n * sizeof(ColSet));
    vec_free(&m.set);
    vec_free(&m.need);
    arena_free(&m.mem);
    if (L->pages)
        b->lead_push = m.late;
    baselines(b);
}
