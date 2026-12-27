#include "internal.h"

#define MAX_CHARS (4u << 20)

typedef struct Collect {
    PdfText* t;
    size_t cap;
    Rect page;
    bool any;
    Point pen, at;
    f32 size;
    u32 last_cp;
} Collect;

/**
 * Add a character.
 * @param k (Collect*)
 * @param cp (const u32*)
 * @param n (int)
 * @param r (Rect)
 * @return (void)
 */
static void add(Collect* k, const u32* cp, int n, Rect r) {
    PdfText* t = k->t;
    if ((size_t)t->n == k->cap) {
        k->cap = k->cap ? k->cap * 2 : 256;
        t->c   = xreallocarray(t->c, k->cap, sizeof *t->c);
    }
    t->c[t->n++] = (PdfChar){(u32)t->text.n, r};
    for (int i = 0; i < n; i++)
        buf_put_cp(&t->text, cp[i] < 32 ? ' ' : cp[i]);
}

/**
 * Tell whether the text ends in white space already.
 * @param k (const Collect*)
 * @return (bool)
 */
static bool spaced(const Collect* k) {
    const Buf* b = &k->t->text;
    return !b->n || b->p[b->n - 1] == ' ' || b->p[b->n - 1] == '\n';
}

/**
 * Put a space or a line end between the last character and one that starts at p.
 * @param k (Collect*)
 * @param p (Point)
 * @param dx (f32)
 * @param dy (f32)
 * @param size (f32)
 * @return (void)
 */
static void separate(Collect* k, Point p, f32 dx, f32 dy, f32 size) {
    f32 gx = p.x - k->pen.x, gy = p.y - k->pen.y, along = gx * dx + gy * dy,
        across = fabsf(gx * dy - gy * dx), h = MAX(size, k->size);
    u32 space = ' ', line = '\n';
    if (across > 0.5f * h || along < -1.5f * h) {
        if (k->t->text.n && k->t->text.p[k->t->text.n - 1] != '\n') {
            add(k, &space, 1, (Rect){k->pen.x, k->pen.y, 0, 0});
            k->t->text.p[k->t->text.n - 1] = (char)line;
        }
    } else if (along > 0.18f * MIN(size, k->size) && !spaced(k))
        add(k, &space, 1,
            rect_union((Rect){k->pen.x, k->pen.y - 0.01f, 0.01f, 0.01f},
                       (Rect){p.x, p.y, 0.01f, 0.01f}));
}

/**
 * Take a character from the interpreter.
 * @param ud (void*)
 * @param c (const FontChar*)
 * @param m (Mat)
 * @param f (const PdfFont*)
 * @param advance (f32)
 * @return (void)
 */
static void sink(void* ud, const FontChar* c, Mat m, const PdfFont* f, f32 advance) {
    Collect* k = ud;
    if (!c->ncp || !c->cp[0] || c->cp[0] == CP_BAD || (u32)k->t->n >= MAX_CHARS)
        return;
    Rect em   = f->vertical ? (Rect){0, f->descent, MAX(advance, 0.01f), 1}
                            : (Rect){0, f->descent, MAX(advance, 0.01f), f->ascent - f->descent};
    Rect r    = mat_rect(m, em);
    f32 size  = hypotf(m.c, m.d);
    Point p   = mat_apply(m, 0, 0),
          end = f->vertical ? mat_apply(m, 0, f->default_w1) : mat_apply(m, advance, 0);
    f32 dx = f->vertical ? -m.c : m.a, dy = f->vertical ? -m.d : m.b, len = hypotf(dx, dy);
    if (!isfinite(r.x + r.y + r.w + r.h) || !(len > 0) || rect_empty(rect_intersect(r, k->page)))
        return;
    bool blank = c->cp[0] == ' ' || c->cp[0] == 0xa0;
    if (k->any && !blank && c->cp[0] == k->last_cp &&
        hypotf(p.x - k->at.x, p.y - k->at.y) < 0.1f * size)
        return;
    if (k->any)
        separate(k, p, dx / len, dy / len, size);
    if (!(blank && spaced(k)))
        add(k, c->cp, c->ncp, r);
    *k = (Collect){k->t, k->cap, k->page, true, end, p, size, c->cp[0]};
}

/**
 * Return the text of a page.
 * @param d (PdfFile*)
 * @param page (int)
 * @return (PdfText*)
 */
PdfText* pdf_text(PdfFile* d, int page) {
    PdfText* t = xcalloc(1, sizeof *t);
    Collect k  = {.t = t};
    if (d->away) {
        d->away->text(d->there, page, t);
        return t;
    }
    if (d->locked)
        return t;
    pdf_page_size(d, page, &k.page.w, &k.page.h);
    pdf_walk_text(d, page, sink, &k);
    return t;
}

/**
 * Free the text of a page.
 * @param t (PdfText*)
 * @return (void)
 */
void pdf_text_free(PdfText* t) {
    if (!t)
        return;
    buf_free(&t->text);
    free(t->c);
    free(t);
}
