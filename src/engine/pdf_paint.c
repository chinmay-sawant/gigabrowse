#include "pdf_view.h"

enum { MAX_PIXELS = 12000000, PRINT_MS = 15000, SHOW_HALF = 200, THUMB_PX = 116 };

/**
 * Finds the nodes of a page.
 * @param o (const PdfView*)
 * @param page (int)
 * @return (PdfSlot*)
 */
static PdfSlot* slot_of(const PdfView* o, int page) {
    for (size_t i = 0; i < o->slots.n; i++)
        if (o->slots.p[i]->page == page)
            return o->slots.p[i];
    return NULL;
}

/**
 * Finds a small page.
 * @param o (const PdfView*)
 * @param page (int)
 * @return (PdfThumb*)
 */
static PdfThumb* thumb_of(const PdfView* o, int page) {
    for (size_t i = 0; i < o->small.n; i++)
        if (o->small.p[i]->page == page)
            return o->small.p[i];
    return NULL;
}

/**
 * Gives a canvas another picture and frees the one it had.
 * @param v (View*)
 * @param canvas (Element*)
 * @param had (Surface**)
 * @param s (Surface*)
 * @return (void)
 */
static void set_picture(View* v, Element* canvas, Surface** had, Surface* s) {
    if (canvas)
        page_set_canvas(v->p, canvas, s);
    if (*had && *had != s)
        surface_free(*had);
    *had = s;
}

/**
 * Gives up the drawing under way.
 * @param v (View*)
 * @return (void)
 */
void pdf_job_drop(View* v) {
    PdfJob* j = &v->pdf->job;
    if (j->kind == JOB_NONE)
        return;
    pdf_render_free(j->r);
    PdfSlot* s = j->shown ? slot_of(v->pdf, j->page) : NULL;
    if (s) {
        page_set_canvas(v->p, s->canvas, NULL);
        s->s = NULL;
    }
    surface_free(j->s);
    *j = (PdfJob){0};
}

/**
 * Takes a page out of the document, with its pictures.
 * @param v (View*)
 * @param s (PdfSlot*)
 * @return (void)
 */
void pdf_slot_free(View* v, PdfSlot* s) {
    PdfView* o = v->pdf;
    if (o->job.page == s->page && (o->job.kind == JOB_PAGE || o->job.kind == JOB_DETAIL))
        pdf_job_drop(v);
    set_picture(v, s->canvas, &s->s, NULL);
    set_picture(v, s->detail, &s->ds, NULL);
    if (s->el && s->el->n.parent)
        pdf_take(v, &s->el->n);
    pdf_text_free(s->text);
    for (size_t i = 0; i < s->inputs.n; i++) {
        free((char*)s->inputs.p[i].on.p);
        free((char*)s->inputs.p[i].was.p);
    }
    vec_free(&s->inputs);
    free(s);
}

/**
 * Takes a small page out of the sidebar.
 * @param v (View*)
 * @param t (PdfThumb*)
 * @return (void)
 */
void pdf_thumb_free(View* v, PdfThumb* t) {
    if (v->pdf->job.kind == JOB_THUMB && v->pdf->job.page == t->page)
        pdf_job_drop(v);
    set_picture(v, t->canvas, &t->s, NULL);
    if (t->el && t->el->n.parent)
        pdf_take(v, &t->el->n);
    free(t);
}

/**
 * Tells whether the viewer holds on to an element.
 * @param o (const PdfView*)
 * @param e (const Element*)
 * @return (bool)
 */
static bool held(const PdfView* o, const Element* e) {
    const Element* const all[] = {o->heading, o->body,  o->bar,     o->title,   o->mid,
                                  o->number,  o->count, o->percent, o->side,    o->thumbs,
                                  o->outline, o->pages, o->box,     o->password};
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        if (all[i] == e)
            return true;
    for (int i = 0; i < PDF_B_COUNT; i++)
        if (o->btn[i] == e)
            return true;
    for (size_t i = 0; i < o->small.n; i++)
        if (o->small.p[i]->el == e || o->small.p[i]->canvas == e)
            return true;
    for (size_t i = 0; i < o->slots.n; i++) {
        const PdfSlot* s = o->slots.p[i];
        if (s->el == e || s->canvas == e || s->detail == e || s->layer == e || s->marks == e)
            return true;
        for (size_t k = 0; k < s->inputs.n; k++)
            if (s->inputs.p[k].e == e)
                return true;
    }
    return false;
}

/**
 * An element leaves the document. When script took out one that the viewer holds, the viewer lets
 * go of all of them and stops: what they are and where they are is not its own any more. The
 * pictures live as long as the document, for the canvases that still show them.
 * @param v (View*)
 * @param e (const Element*)
 * @return (void)
 */
void pdf_view_went(View* v, const Element* e) {
    PdfView* o = v->pdf;
    if (o->own || o->lost || !held(o, e))
        return;
    PdfSlot* shown = o->job.shown ? slot_of(o, o->job.page) : NULL;
    if (shown)
        shown->s = NULL;
    if (o->job.kind != JOB_NONE) {
        pdf_render_free(o->job.r);
        vec_push(&o->left, o->job.s);
        o->job = (PdfJob){0};
    }
    pdf_find_free(o);
    for (size_t i = 0; i < o->slots.n; i++) {
        PdfSlot* s = o->slots.p[i];
        vec_push(&o->left, s->s);
        vec_push(&o->left, s->ds);
        s->s = s->ds = NULL;
        s->el = s->canvas = s->detail = NULL;
        pdf_slot_free(v, s);
    }
    for (size_t i = 0; i < o->small.n; i++) {
        PdfThumb* t = o->small.p[i];
        vec_push(&o->left, t->s);
        *t = (PdfThumb){.page = t->page};
        pdf_thumb_free(v, t);
    }
    o->slots.n = o->small.n = 0;
    o->heading = o->body = o->bar = o->title = o->mid = o->number = o->count = o->percent = NULL;
    o->side = o->thumbs = o->outline = o->pages = o->box = o->password = NULL;
    memset(o->btn, 0, sizeof o->btn);
    o->status = PDF_DAMAGED;
    o->lost   = true;
}

/**
 * Tells how many device pixels a point gets in the picture of a whole page.
 * @param o (const PdfView*)
 * @param page (int)
 * @return (f32)
 */
static f32 page_scale(const PdfView* o, int page) {
    f32 w, h;
    pdf_page_box(o, page, o->zoom, &w, &h);
    f32 px = w * h * o->dpr * o->dpr;
    return o->zoom * o->dpr * (px > MAX_PIXELS ? sqrtf(MAX_PIXELS / px) : 1);
}

/**
 * Tells whether a page is in the window.
 * @param v (const View*)
 * @param s (const PdfSlot*)
 * @return (bool)
 */
static bool in_sight(const View* v, const PdfSlot* s) { return !rect_empty(pdf_window(v, s)); }

/**
 * Tells which part of a page needs a sharp picture of its own; empty when none does.
 * @param v (const View*)
 * @param s (const PdfSlot*)
 * @return (Rect)
 */
static Rect detail_due(const View* v, const PdfSlot* s) {
    const PdfView* o = v->pdf;
    f32 full         = o->zoom * o->dpr;
    Rect see         = pdf_window(v, s);
    if (rect_empty(see) || page_scale(o, s->page) > full * 0.99f)
        return (Rect){0};
    Rect r = s->region;
    if (s->ds && s->dscale == full && r.x <= see.x + 0.5f && r.y <= see.y + 0.5f &&
        r.x + r.w >= see.x + see.w - 0.5f && r.y + r.h >= see.y + see.h - 0.5f)
        return (Rect){0};
    f32 w, h;
    pdf_page_box(o, s->page, o->zoom, &w, &h);
    Rect wide = {see.x - see.w * 0.2f, see.y - see.h * 0.2f, see.w * 1.4f, see.h * 1.4f};
    return rect_intersect(wide, (Rect){0, 0, w, h});
}

/**
 * Begins to draw. r: the part of the page, in CSS pixels at `zoom`; px: device pixels for one.
 * @param v (View*)
 * @param kind (PdfJobKind)
 * @param page (int)
 * @param zoom (f32)
 * @param r (Rect)
 * @param px (f32)
 * @param scale (f32)
 * @return (bool)
 */
static bool begin(View* v, PdfJobKind kind, int page, f32 zoom, Rect r, f32 px, f32 scale) {
    PdfView* o = v->pdf;
    f32 x = floorf(r.x * px), y = floorf(r.y * px);
    Surface* s = surface_new(MAX((int)roundf(r.w * px), 1), MAX((int)roundf(r.h * px), 1));
    if (!s)
        return false;
    for (int i = 0; i < s->h; i++)
        memset(s->px + (size_t)i * (size_t)s->stride, 0xff, (size_t)s->w * 4);
    Mat m  = mat_mul((Mat){px, 0, 0, px, -x, -y}, pdf_page_mat(o, page, zoom));
    o->job = (PdfJob){.kind   = kind,
                      .page   = page,
                      .r      = pdf_render_new(o->doc, page, m, s),
                      .s      = s,
                      .region = {x / px, y / px, (f32)s->w / px, (f32)s->h / px},
                      .scale  = scale,
                      .since  = now_ms()};
    return true;
}

/**
 * Begins the picture of a whole page.
 * @param v (View*)
 * @param s (PdfSlot*)
 * @return (bool)
 */
static bool begin_page(View* v, PdfSlot* s) {
    PdfView* o = v->pdf;
    f32 w, h, k = page_scale(o, s->page);
    pdf_page_box(o, s->page, o->zoom, &w, &h);
    return begin(v, JOB_PAGE, s->page, o->zoom, (Rect){0, 0, w, h}, k / o->zoom, k);
}

/**
 * Begins a small page.
 * @param v (View*)
 * @param t (PdfThumb*)
 * @return (bool)
 */
static bool begin_thumb(View* v, PdfThumb* t) {
    const PdfView* o = v->pdf;
    f32 w, h;
    pdf_page_box(o, t->page, 1, &w, &h);
    f32 k = MIN((f32)THUMB_PX / w, 150.f / h);
    return begin(v, JOB_THUMB, t->page, k, (Rect){0, 0, w * k, h * k}, o->dpr, 1);
}

/**
 * Finds what to draw or fill in next; false when all is there.
 * @param v (View*)
 * @return (bool)
 */
static bool next_job(View* v) {
    PdfView* o = v->pdf;
    for (int near = 0; near < 2; near++) {
        for (size_t i = 0; i < o->slots.n; i++) {
            PdfSlot* s = o->slots.p[i];
            if (!near != in_sight(v, s))
                continue;
            if (!s->s || s->scale != page_scale(o, s->page))
                return begin_page(v, s);
            if (!s->filled) {
                pdf_fill(v, s);
                return true;
            }
            Rect r = detail_due(v, s);
            if (!rect_empty(r))
                return begin(v, JOB_DETAIL, s->page, o->zoom, r, o->dpr, o->zoom * o->dpr);
        }
        for (size_t i = 0; i < o->small.n && !near; i++)
            if (!o->small.p[i]->s)
                return begin_thumb(v, o->small.p[i]);
    }
    return false;
}

/**
 * Tells whether the drawing under way is of no use any more.
 * @param v (View*)
 * @return (bool)
 */
static bool stale(View* v) {
    const PdfView* o = v->pdf;
    const PdfJob* j  = &o->job;
    if (j->kind == JOB_THUMB)
        return !thumb_of(o, j->page);
    const PdfSlot* s = slot_of(o, j->page);
    if (!s)
        return true;
    if (j->kind == JOB_DETAIL)
        return j->scale != o->zoom * o->dpr ||
               rect_empty(rect_intersect(j->region, pdf_window(v, s)));
    if (j->scale != page_scale(o, j->page))
        return true;
    if (in_sight(v, s))
        return false;
    for (size_t i = 0; i < o->slots.n; i++)
        if (!o->slots.p[i]->s && in_sight(v, o->slots.p[i]))
            return true;
    return false;
}

/**
 * Shows a picture that is ready.
 * @param v (View*)
 * @return (void)
 */
static void finish(View* v) {
    PdfView* o = v->pdf;
    PdfJob j   = o->job;
    pdf_render_free(j.r);
    o->job = (PdfJob){0};
    surface_freeze(j.s);
    PdfSlot* s = slot_of(o, j.page);
    if (j.kind == JOB_THUMB) {
        PdfThumb* t = thumb_of(o, j.page);
        set_picture(v, t->canvas, &t->s, j.s);
    } else if (j.kind == JOB_PAGE) {
        set_picture(v, s->canvas, &s->s, j.s);
        s->scale = j.scale;
        if (s->detail && s->dscale != o->zoom * o->dpr) {
            set_picture(v, s->detail, &s->ds, NULL);
            pdf_take(v, &s->detail->n);
            s->detail = NULL;
        }
    } else {
        if (!s->detail) {
            s->detail = pdf_add(v, NULL, T_canvas, NULL);
            node_insert(&s->el->n, &s->detail->n, &s->layer->n);
        }
        pdf_place(v, s->detail, j.region);
        set_picture(v, s->detail, &s->ds, j.s);
        s->region = j.region;
        s->dscale = j.scale;
    }
    v->force = true;
}

/**
 * Goes on drawing for at most ms; false when nothing is left to do.
 * @param v (View*)
 * @param ms (f64)
 * @return (bool)
 */
bool pdf_paint_step(View* v, f64 ms) {
    PdfView* o = v->pdf;
    PdfJob* j  = &o->job;
    if (o->status != PDF_OK)
        return false;
    if (j->kind != JOB_NONE && stale(v))
        pdf_job_drop(v);
    if (j->kind == JOB_NONE)
        return next_job(v);
    if (pdf_render_step(j->r, ms)) {
        finish(v);
        return true;
    }
    PdfSlot* s = j->kind == JOB_PAGE ? slot_of(o, j->page) : NULL;
    if (s && !s->s && now_ms() - j->since > SHOW_HALF) {
        page_set_canvas(v->p, s->canvas, j->s);
        j->shown = true;
        s->s     = j->s;
        s->scale = 0;
        j->since = now_ms();
    } else if (j->shown && now_ms() - j->since > SHOW_HALF) {
        page_canvas_changed(v->p, s->canvas);
        j->since = now_ms();
    }
    return true;
}

/**
 * Counts the pages of the file that a document shows, 0 when it shows none.
 * @param v (const View*)
 * @return (int)
 */
int pdf_view_sheets(const View* v) { return v->pdf && v->pdf->status == PDF_OK ? v->pdf->n : 0; }

/**
 * Draws a page as large as fits into a rectangle, in its middle and no larger than it is, at once.
 * density: pixels for one unit of the canvas.
 * @param v (View*)
 * @param page (int)
 * @param c (Canvas*)
 * @param into (Rect)
 * @param density (f32)
 * @return (void)
 */
void pdf_view_print(View* v, int page, Canvas* c, Rect into, f32 density) {
    PdfView* o = v->pdf;
    if (page < 0 || page >= pdf_view_sheets(v) || rect_empty(into))
        return;
    f32 w, h;
    pdf_page_size(o->doc, page, &w, &h);
    if (o->turn & 1) {
        f32 t = w;
        w     = h;
        h     = t;
    }
    pdf_poll(v);
    f32 zoom   = MIN(96 / 72.f, MIN(into.w / w, into.h / h));
    f32 px     = MIN(density, sqrtf(MAX_PIXELS / (w * h)) / zoom);
    Rect at    = {into.x + (into.w - w * zoom) / 2, into.y + (into.h - h * zoom) / 2, w * zoom,
                  h * zoom};
    Surface* s = surface_new(MAX((int)(at.w * px), 1), MAX((int)(at.h * px), 1));
    if (!s)
        return;
    memset(s->px, 0xff, (size_t)s->h * (size_t)s->stride * 4);
    PdfRender* r = pdf_render_new(o->doc, page, pdf_page_mat(o, page, zoom * px), s);
    for (const f64 end = now_ms() + PRINT_MS; !pdf_render_step(r, 1000) && now_ms() < end;)
        ;
    pdf_render_free(r);
    canvas_draw_image(c, s, (Rect){0, 0, (f32)s->w, (f32)s->h}, at, true);
    surface_free(s);
}
