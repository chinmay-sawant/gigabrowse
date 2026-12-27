#include "far.h"
#include "input.h"
#include "media.h"

enum { MANY_PX = 1 << 18 };

#define SHARPER 1.25f

typedef struct Picture {
    const void* id;
    int pseudo;
    MediaFrame* f;
    CanvasSum shown;
    f32 scale;
    Rect at;
    bool used;
} Picture;

typedef struct Parts {
    PartTracks* tracks;
    u32 view;
    PaintPart v[PAINT_PARTS];
    int n, late;
    f64 again;
    VEC(Picture) pics;
    VEC(PagePart) out;
    CanvasSum now;
} Parts;

/**
 * Tell a browser how its host takes pictures of moving parts.
 * @param b (Browser*)
 * @param h (const PartHost*) or NULL
 * @return (void)
 */
void browser_parts(Browser* b, const PartHost* h) { b->part_host = h; }

/**
 * Free a picture and what is known about it.
 * @param k (Picture*)
 * @return (void)
 */
static void picture_free(Picture* k) {
    media_frame_unref(k->f);
    canvas_sum_free(&k->shown);
}

/**
 * Forget the moving parts of a tab.
 * @param p (Page*)
 * @return (void)
 */
void parts_drop(Page* p) {
    Parts* s = p->parts;
    if (!s)
        return;
    for (size_t i = 0; i < s->pics.n; i++)
        picture_free(&s->pics.p[i]);
    vec_free(&s->pics);
    vec_free(&s->out);
    canvas_sum_free(&s->now);
    part_tracks_free(s->tracks);
    free(s);
    p->parts = NULL;
}

/**
 * Return the parts of a tab as page_sum() left them.
 * @param p (Page*)
 * @param n (int*)
 * @return (const PagePart*)
 */
const PagePart* page_parts(Page* p, int* n) {
    if (p->far)
        return far_scene_parts(p->far, n);
    *n = p->parts ? (int)p->parts->out.n : 0;
    return *n ? p->parts->out.p : NULL;
}

/**
 * Return when a part has rested for so long that it is to be painted with the page again.
 * @param p (const Page*)
 * @return (f64) or INFINITY
 */
f64 parts_wake(const Page* p) { return p->parts && !p->hidden ? p->parts->again : INFINITY; }

/**
 * Have a tab painted again when a part of it has rested for long enough.
 * @param p (Page*)
 * @param now (f64)
 * @return (void)
 */
void parts_rest(Page* p, f64 now) {
    if (now < parts_wake(p))
        return;
    p->parts->again = INFINITY;
    page_mark_dirty(p);
}

/**
 * Return the part that is on top when something is drawn over the page.
 * @param p (const Page*)
 * @return (int) 0: the page, 1 + a part, or -1 when there are no parts
 */
int parts_late(const Page* p) { return p->parts && p->parts->n ? p->parts->late : -1; }

/**
 * Find where the focus ring, the caret and what lies on top of the page are drawn.
 * @param v (View*)
 * @param o (const PaintOpts*)
 * @param s (CanvasSum*) room for notes
 * @return (Rect) device px
 */
static Rect late_area(View* v, const PaintOpts* o, CanvasSum* s) {
    const f32 k = o->scale;
    Canvas* c   = canvas_new_sum(s, (int)ceilf(o->clip.w * k), (int)ceilf(o->clip.h * k));
    canvas_set_transform(c, (Mat){k, 0, 0, k, 0, 0});
    ui_overlay(v, c);
    canvas_free(c);
    Rect r = canvas_sum_area(s);
    if (o->focus || (o->caret_on && !rect_empty(o->caret))) {
        Rect f = o->focus ? box_page_rect(o->focus, true) : o->caret;
        f      = (Rect){(f.x - o->scroll_x - 6) * k, (f.y - o->scroll_y - 6) * k, (f.w + 12) * k,
                        (f.h + 12) * k};
        r      = rect_empty(r) ? f : rect_union(r, f);
    }
    return r;
}

/**
 * Find the moving parts of a tab that is up to date and about to be painted for its host.
 * @param p (Page*)
 * @return (void)
 */
void parts_plan(Page* p) {
    View* v = p->v;
    if (!p->b->part_host || !layout_root(v->l) || v->kind == DOC_PDF || v->pictures) {
        parts_drop(p);
        return;
    }
    if (p->parts && p->parts->view != v->id)
        parts_drop(p);
    if (!p->parts) {
        p->parts         = xcalloc(1, sizeof *p->parts);
        p->parts->tracks = part_tracks_new();
        p->parts->view   = v->id;
    }
    Parts* s      = p->parts;
    const int had = s->n;
    PaintHooks h;
    PaintOpts o;
    page_opts(v, &h, &o);
    const f64 now = p->b->paint_t;
    s->n          = paint_parts(v->l, &o, s->tracks, now, (Rect){0}, s->v, &s->late, &s->again);
    if (s->n) {
        const Rect late = late_area(v, &o, &s->now);
        if (!rect_empty(late))
            s->n = paint_parts(v->l, &o, s->tracks, now, late, s->v, &s->late, &s->again);
    }
    if (s->n != had)
        p->sum_rest = p->sum_skip = 0;
}

/**
 * Draw a part on a canvas of the size of its picture, and free that.
 * @param p (Page*)
 * @param i (int)
 * @param k (const Picture*)
 * @param c (Canvas*)
 * @return (void)
 */
static void draw_part(Page* p, int i, const Picture* k, Canvas* c) {
    View* v = p->v;
    PaintHooks h;
    PaintOpts o;
    page_opts(v, &h, &o);
    canvas_save(c);
    paint_page_part(v->l, c, &o, &p->parts->v[i], i, k->scale, k->at.x, k->at.y);
    canvas_restore(c);
    if (p->parts->late == i + 1) {
        canvas_set_transform(c, (Mat){o.scale, 0, 0, o.scale, -k->at.x, -k->at.y});
        ui_overlay(v, c);
    }
    canvas_free(c);
}

/**
 * Choose the resolution of a picture: that at which it is shown, and the same for a while when that
 * changes.
 * @param q (const PaintPart*)
 * @param was (f32) the one it has, or 0
 * @param least (f32) that of the page
 * @return (f32)
 */
static f32 scale_for(const PaintPart* q, f32 was, f32 least) {
    if (!q->id)
        return 1;
    const f32 want = CLAMP(MAX(hypotf(q->m.a, q->m.b), hypotf(q->m.c, q->m.d)), least, 4 * least);
    return was >= least && want <= was * SHARPER && was <= 2 * want ? was : want;
}

/**
 * Bring the picture of a part up to date.
 * @param p (Page*)
 * @param i (int)
 * @param k (Picture*)
 * @return (bool) false: there is no memory for it
 */
static bool picture_update(Page* p, int i, Picture* k) {
    Parts* s           = p->parts;
    const PaintPart* q = &s->v[i];
    const f32 scale    = scale_for(q, k->scale, p->dpr * p->zoom);
    const f32 x = floorf(q->ink.x * scale) - 1, y = floorf(q->ink.y * scale) - 1;
    Rect at = {x, y, ceilf((q->ink.x + q->ink.w) * scale) + 1 - x,
               ceilf((q->ink.y + q->ink.h) * scale) + 1 - y};
    if (!q->id)
        at = q->ink;
    const bool same = k->f && scale == k->scale && !memcmp(&at, &k->at, sizeof at);
    k->scale        = scale;
    k->at           = at;
    const int w = (int)at.w, h = (int)at.h;
    draw_part(p, i, k, canvas_new_sum(&s->now, w, h));
    const bool keep = same && canvas_sum_eq(&k->shown, &s->now);
    part_painted(s->tracks, q, !keep && k->f, p->b->paint_t);
    if (keep)
        return true;
    media_frame_unref(k->f);
    k->f = p->b->part_host->make(w, h);
    if (!k->f)
        return false;
    draw_part(p, i, k, w * h < MANY_PX ? canvas_new(k->f->s) : canvas_new_recorded(k->f->s));
    surface_freeze(k->f->s);
    p->b->part_host->done(k->f);
    canvas_sum_copy(&k->shown, &s->now);
    return true;
}

/**
 * Return the picture that a part had, or an empty new one. What stays is told apart by its order.
 * @param s (Parts*)
 * @param q (const PaintPart*)
 * @return (Picture*)
 */
static Picture* picture_of(Parts* s, const PaintPart* q) {
    for (size_t i = 0; i < s->pics.n; i++) {
        Picture* k = &s->pics.p[i];
        if (!k->used && k->id == q->id && k->pseudo == q->pseudo)
            return k;
    }
    vec_push(&s->pics, ((Picture){.id = q->id, .pseudo = q->pseudo}));
    return &vec_last(&s->pics);
}

/**
 * Return how a picture is put on the page. One that is only moved goes by whole pixels, as boxes do
 * in a painting.
 * @param q (const PaintPart*)
 * @param k (const Picture*)
 * @return (Mat)
 */
static Mat place_of(const PaintPart* q, const Picture* k) {
    Mat m = mat_mul(
        q->m, (Mat){1 / k->scale, 0, 0, 1 / k->scale, k->at.x / k->scale, k->at.y / k->scale});
    if (m.b == 0 && m.c == 0 && fabsf(m.a - 1) < 1e-4f && fabsf(m.d - 1) < 1e-4f)
        m = (Mat){1, 0, 0, 1, floorf(m.e + .5f), floorf(m.f + .5f)};
    return m;
}

/**
 * Bring the pictures of all moving parts of a tab up to date, and drop those of others.
 * @param p (Page*)
 * @return (void)
 */
void parts_paint(Page* p) {
    Parts* s = p->parts;
    if (!s)
        return;
    const bool cut = p->video_cut;
    p->video_cut   = false;
    s->out.n       = 0;
    for (int i = 0; i < s->n; i++) {
        const PaintPart* q = &s->v[i];
        Picture* k         = picture_of(s, q);
        k->used            = true;
        if (picture_update(p, i, k))
            vec_push(
                &s->out,
                ((PagePart){.f = k->f, .m = place_of(q, k), .alpha = q->alpha, .clip = q->clip}));
        else {
            part_tracks_pause(s->tracks, p->b->paint_t);
            page_mark_dirty(p);
        }
    }
    p->video_cut = cut;
    for (size_t i = s->pics.n; i-- > 0;) {
        if (!s->pics.p[i].used) {
            picture_free(&s->pics.p[i]);
            vec_remove(&s->pics, i);
        } else
            s->pics.p[i].used = false;
    }
}
