#include "internal.h"

/**
 * Free the lists of a formatting context.
 * @param f (Bfc*)
 * @return (void)
 */
void ly_bfc_free(Bfc* f) {
    vec_free(&f->f);
    vec_free(&f->cuts);
}

/**
 * Forget all but the first n floats.
 * @param f (Bfc*)
 * @param n (size_t)
 * @return (void)
 */
void ly_float_rewind(Bfc* f, size_t n) {
    if (n >= f->f.n)
        return;
    f->f.n  = n;
    f->skip = MIN(f->skip, n);
}

/**
 * Return the y below the floats that clear names (1 left, 2 right), -INFINITY when none.
 * @param f (const Bfc*)
 * @param clear (int)
 * @return (f32)
 */
f32 ly_float_clear(const Bfc* f, int clear) {
    if (!f->f.n)
        return -INFINITY;
    const FloatBox* z = &vec_last(&f->f);
    f32 y             = -INFINITY;
    if (clear & 1)
        y = z->max_l;
    if (clear & 2)
        y = MAX(y, z->max_r);
    return y;
}

/**
 * Return the y below all floats, -INFINITY when there are none.
 * @param f (const Bfc*)
 * @return (f32)
 */
f32 ly_float_bottom(const Bfc* f) { return ly_float_clear(f, 3); }

/**
 * Tell whether a float reaches below y.
 * @param f (Bfc*)
 * @param y (f32)
 * @return (bool)
 */
bool ly_float_active(Bfc* f, f32 y) { return ly_float_bottom(f) > y; }

/**
 * Return a number for the floats that reach below y, as seen from (x, y): 0 when there is none, 1
 * when they are too many or have shapes, else a hash of where they are.
 * @param f (const Bfc*)
 * @param x (f32)
 * @param y (f32)
 * @return (u64)
 */
u64 ly_floats_near(const Bfc* f, f32 x, f32 y) {
    enum { MOST = 16 };

    f32 at[MOST * 5];
    size_t n = 0;
    for (size_t i = f->f.n; i-- > 0;) {
        const FloatBox* b = &f->f.p[i];
        if (MAX(b->max_l, b->max_r) <= y)
            break;
        if (b->b <= y)
            continue;
        if (b->rows || n == MOST * 5 || f->f.n - i > MOST * 4)
            return 1;
        const f32 one[5] = {b->l - x, b->t - y, b->r - x, b->b - y, b->left};
        memcpy(at + n, one, sizeof one);
        n += 5;
    }
    return n ? str_hash((Str){(const char*)at, n * sizeof *at}) | 2 : 0;
}

/**
 * Add a float with this margin box; rows, its shape or NULL, must outlive the context.
 * @param f (Bfc*)
 * @param r (Rect)
 * @param left (bool)
 * @param rows (const FloatRows*)
 * @return (void)
 */
void ly_float_put(Bfc* f, Rect r, bool left, const FloatRows* rows) {
    FloatBox b = {.l     = r.x,
                  .t     = r.y,
                  .r     = r.x + r.w,
                  .b     = r.y + r.h,
                  .left  = left,
                  .max_l = -INFINITY,
                  .max_r = -INFINITY,
                  .top   = r.y,
                  .rows  = rows};
    if (f->f.n) {
        const FloatBox* z = &vec_last(&f->f);
        b.max_l           = z->max_l;
        b.max_r           = z->max_r;
        b.top             = MAX(z->top, b.top);
    }
    if (left)
        b.max_l = MAX(b.max_l, b.b);
    else
        b.max_r = MAX(b.max_r, b.b);
    vec_push(&f->f, b);
}

/**
 * How far the shape of b reaches over [y, y+h); 0 when it is not there. next: the y of the strip
 * after y.
 * @param b (const FloatBox*)
 * @param y (f32)
 * @param h (f32)
 * @param next (f32*)
 * @return (f32)
 */
static f32 reach(const FloatBox* b, f32 y, f32 h, f32* next) {
    const FloatRows* s = b->rows;
    const int from     = MAX(0, (int)floorf((y - b->t) / s->step + 1e-3f)),
              to       = MIN(s->n, MAX(from + 1, (int)ceilf((y + h - b->t) / s->step - 1e-3f)));
    f32 w              = 0;
    for (int i = from; i < to; i++)
        w = MAX(w, s->reach[i]);
    *next = MIN(b->b, b->t + (f32)(from + 1) * s->step);
    return MIN(w, b->r - b->l);
}

/**
 * Narrow l and r to what floats leave free over [y, y+h); returns where that may change next.
 * @param f (Bfc*)
 * @param y (f32)
 * @param h (f32)
 * @param l (f32*)
 * @param r (f32*)
 * @param shapes (bool)
 * @return (f32)
 */
static f32 band(Bfc* f, f32 y, f32 h, f32* l, f32* r, bool shapes) {
    f32 next = INFINITY;
    if (y < f->skip_y)
        f->skip = 0;
    f->skip_y = y;
    while (f->skip < f->f.n && f->f.p[f->skip].b <= y)
        f->skip++;
    for (size_t i = f->skip; i < f->f.n; i++) {
        const FloatBox* b = &f->f.p[i];
        if (b->b <= y || b->r <= b->l)
            continue;
        if (b->t >= y + h && (b->t > y || b->b <= b->t)) {
            if (b->top >= y + h)
                break;
            continue;
        }
        f32 below = b->b, x = b->left ? b->r : b->l;
        if (shapes && b->rows) {
            const f32 w = reach(b, y, h, &below);
            next        = MIN(next, below);
            if (!(w > 0))
                continue;
            x = b->left ? b->l + w : b->r - w;
        }
        if (b->left ? x > *l : x < *r)
            *(b->left ? l : r) = x;
        next = MIN(next, below);
    }
    return next;
}

/**
 * Narrow l and r by the margin boxes of floats over [y, y+h); returns where it may get wider.
 * @param f (Bfc*)
 * @param y (f32)
 * @param h (f32)
 * @param l (f32*)
 * @param r (f32*)
 * @return (f32)
 */
f32 ly_float_band(Bfc* f, f32 y, f32 h, f32* l, f32* r) { return band(f, y, h, l, r, false); }

/**
 * Narrow l and r for a line box, by shape-outside where a float has one.
 * @param f (Bfc*)
 * @param y (f32)
 * @param h (f32)
 * @param l (f32*)
 * @param r (f32*)
 * @return (f32)
 */
f32 ly_float_lines(Bfc* f, f32 y, f32 h, f32* l, f32* r) { return band(f, y, h, l, r, true); }

/**
 * Shape-outside of the float c, whose margin box is w by h in the axes of its parent. The result is
 * kept: placing a float is often tried more than once.
 * @param L (Layout*)
 * @param c (LBox*)
 * @param cbw (f32)
 * @param w (f32)
 * @param h (f32)
 * @return (const FloatRows*)
 */
const FloatRows* ly_float_rows(Layout* L, LBox* c, f32 cbw, f32 w, f32 h) {
    enum { MAX_ROWS = 1024 };

    const ComputedStyle* cs = c->b.cs;
    const bool left         = c->ps->float_ == FLOAT_LEFT;
    if (!cs->shape_outside || !L->hooks.float_shape || !(w > 0) || !(h > 0))
        return NULL;
    const bool image = !cs->shape_outside->path.kind;
    FloatRows* o     = c->rows;
    if (o && !image && o->cs == cs && o->cbw == cbw && o->w == w && o->h == h && o->left == left &&
        !memcmp(&o->m, &c->m, sizeof o->m))
        return o;
    const u8 wm = ly_parent(c)->wm;
    const int n = (int)CLAMP(ceilf(h - 1e-3f), 1, MAX_ROWS);
    f32 *lo = xmalloc((size_t)n * 2 * sizeof *lo), *hi = lo + n;
    for (int i = 0; i < n; i++) {
        lo[i] = INFINITY;
        hi[i] = -INFINITY;
    }
    FloatShape s  = {.cs      = cs,
                     .avail   = cbw,
                     .w       = wm ? h : w,
                     .h       = wm ? w : h,
                     .columns = wm != 0,
                     .n       = n,
                     .step    = h / (f32)n,
                     .lo      = lo,
                     .hi      = hi};
    const Edges m = ly_physical(c->m, wm), b = ly_physical(c->bor, c->wm),
                p = ly_physical(c->pad, c->wm);
    memcpy(s.margin, &m, sizeof m);
    memcpy(s.border, &b, sizeof b);
    memcpy(s.padding, &p, sizeof p);
    if (L->hooks.float_shape(L->hooks.ud, &s)) {
        o  = xrealloc(o, sizeof *o + (size_t)n * sizeof *o->reach);
        *o = (FloatRows){
            .cbw = cbw, .w = w, .h = h, .step = s.step, .m = c->m, .cs = cs, .left = left, .n = n};
        for (int i = 0; i < n; i++) {
            const int k    = wm == 1 ? n - 1 - i : i;
            const bool far = (wm == 3) == left;
            o->reach[i] = !(hi[k] >= lo[k]) ? 0 : MAX(0, ceilf((far ? w - lo[k] : hi[k]) - 0.01f));
        }
        c->rows = o;
    } else {
        free(o);
        c->rows = o = NULL;
    }
    free(lo);
    return o;
}

/**
 * Return how far a thing of height h at y must move down so that no column cut goes through it.
 * @param f (Bfc*)
 * @param y (f32)
 * @param h (f32)
 * @return (f32)
 */
f32 ly_frag_push(Bfc* f, f32 y, f32 h) {
    f->tallest = MAX(f->tallest, h);
    f->deep    = MAX(f->deep, y + h);
    if (f->frag_h <= 0)
        return 0;
    const f32 end = ly_frag_next(f, y);
    if (y + h <= end + 0.01f)
        return 0;
    f->pushed = true;
    ly_short(f, y, y + h - end);
    if (ly_frag_top(f, y))
        return MAX(ly_row_skip(f, y, h) - y, 0);
    f->fragmented = true;
    return end - y;
}
