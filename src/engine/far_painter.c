#include "far.h"
#include "input.h"
#include "media.h"

enum { SOON_MS = 2, LATE_MS = 40 };

#define MIDDLE 0.5
#define HOLD 0.65
#define DEAR 0.3
#define CHEAP 0.2

typedef struct RoomPicture {
    MediaFrame f;
    Surface s;
    FarView* v;
    u32 number, at, frame;
} RoomPicture;

static FarView* painting;

/**
 * Return the numbers at the head of the memory.
 * @param v (const FarView*) with memory
 * @return (SceneHead*)
 */
static SceneHead* head_of(const FarView* v) {
    return (SceneHead*)(void*)(v->shared.p + v->scene.map.head);
}

/**
 * MediaFrame.release.
 * @param f (MediaFrame*)
 * @return (void)
 */
static void picture_release(MediaFrame* f) {
    RoomPicture* k = (RoomPicture*)f;
    k->v->scene.live -= (u64)f->w * (u64)f->h;
    free(k);
}

/**
 * PartHost.make: a transparent picture in the room.
 * @param w (int)
 * @param h (int)
 * @return (MediaFrame*) NULL: it is full
 */
static MediaFrame* picture_make(int w, int h) {
    static u32 last;
    FarPainter* s = &painting->scene;
    const u64 px  = (u64)w * (u64)h;
    if (s->used + px > s->map.room_px || s->live + px > s->map.room_px)
        return NULL;
    RoomPicture* k = xcalloc(1, sizeof *k);
    k->s           = (Surface){.px     = (u32*)(void*)(painting->shared.p + s->map.room) + s->used,
                               .w      = w,
                               .h      = h,
                               .stride = w};
    k->f      = (MediaFrame){.refs = 1, .s = &k->s, .w = w, .h = h, .release = picture_release};
    k->v      = painting;
    k->number = ++last;
    k->at     = (u32)s->used;
    k->frame  = s->made + 1;
    memset(k->s.px, 0, px * 4);
    s->used += px;
    s->live += px;
    return &k->f;
}

/**
 * PartHost.done: the browser copies it with the frame.
 * @param f (MediaFrame*)
 * @return (void)
 */
static void picture_done(MediaFrame* f) {}

/**
 * Let go of the memory of a page.
 * @param v (FarView*)
 * @return (void)
 */
void far_painter_drop(FarView* v) {
    if (v->p)
        parts_drop(v->p);
    ipc_shm_free(&v->shared);
    v->scene  = (FarPainter){0};
    v->target = v->under = (Surface){0};
    v->shown.w           = 0;
}

/**
 * Have a page paint into other memory from now on.
 * @param v (FarView*)
 * @param w (u32)
 * @param h (u32)
 * @param m (IpcShm) taken
 * @return (void)
 */
void far_painter_into(FarView* v, u32 w, u32 h, IpcShm m) {
    far_painter_drop(v);
    v->shared    = m;
    v->scene.map = scene_map(w, h);
    v->dirty     = true;
    v->target    = (Surface){.px = (u32*)(void*)m.p, .w = (int)w, .h = (int)h, .stride = (int)w};
    v->under     = v->target;
    v->under.px  = m.n >= v->scene.map.framed ? (u32*)(void*)(m.p + v->scene.map.under) : NULL;
}

/**
 * Tell the browser of a frame.
 * @param v (FarView*)
 * @return (void)
 */
static void tell(FarView* v) {
    v->scene.told = true;
    far_child_send(v, FM_FRAME, &(FmNothing){0});
}

/**
 * Tell whether the browser still has to take the last frame. One that it does not find by itself
 * is announced after a while.
 * @param v (FarView*) with memory
 * @return (bool)
 */
bool far_painter_waits(FarView* v) {
    FarPainter* s = &v->scene;
    if (!s->sent || atomic_load(&head_of(v)->taken) == s->made) {
        s->sent = false;
        return false;
    }
    s->late |= v->dirty;
    if (!s->told && now_ms() - s->sent_at > LATE_MS)
        tell(v);
    return true;
}

/**
 * Read when the screen of the browser showed a picture last.
 * @param v (const FarView*) with memory
 * @param every (f64*) ms between two of them, 0: there is no beat
 * @return (f64) now_ms() of it
 */
static f64 beat_of(const FarView* v, f64* every) {
    f64 at[2];
    const u64 bits[2] = {atomic_load_explicit(&head_of(v)->beat_at, memory_order_relaxed),
                         atomic_load_explicit(&head_of(v)->beat, memory_order_relaxed)};
    memcpy(at, bits, sizeof at);
    *every = at[1];
    return at[0];
}

/**
 * Tell whether painting has to wait for a frame that is due: the browser has just taken the one
 * before, and what is there to be painted would keep the next one waiting for a whole beat.
 * @param v (const FarView*) with memory
 * @return (f64) until when, now_ms(); 0: it has not to
 */
static f64 held_until(const FarView* v) {
    f64 every;
    const f64 end = beat_of(v, &every) + every * HOLD;
    return every > 0 && now_ms() < end && page_next_wake(v->p) < end ? end : 0;
}

/**
 * Tell whether the frame that was kept waiting by the one before is to be left out.
 * @param v (FarView*)
 * @return (bool)
 */
bool far_painter_holds(FarView* v) {
    FarPainter* s = &v->scene;
    if (!v->target.px || far_painter_waits(v))
        return false;
    s->late = s->late && held_until(v) > 0;
    return s->late;
}

/**
 * Tell when there is something to do about the frames of a page. One that was announced is
 * answered; else the browser takes it at the next beat of its screen.
 * @param v (const FarView*)
 * @return (f64) now_ms(), or INFINITY
 */
f64 far_painter_wake(const FarView* v) {
    const FarPainter* s = &v->scene;
    f64 every;
    if (!v->target.px || !v->p)
        return INFINITY;
    if (!s->sent)
        return s->late ? held_until(v) : INFINITY;
    if (s->told)
        return INFINITY;
    if (!v->dirty && !page_needs_paint(v->p))
        return s->sent_at + LATE_MS + 1;
    const f64 at = beat_of(v, &every) + every + 1;
    return every > 0 && at > now_ms() ? at : now_ms() + SOON_MS;
}

/**
 * Keep to the beat of the screen of the browser.
 * @param v (FarView*)
 * @return (void)
 */
void far_painter_beat(FarView* v) {
    f64 every;
    if (!v->target.px)
        return;
    const f64 at = beat_of(v, &every);
    if (!(every > 0))
        return;
    v->scene.dear = v->p->cost > every * (v->scene.dear ? CHEAP : DEAR);
    page_set_beat(v->p, v->scene.dear ? at : at + every * MIDDLE, every);
}

/**
 * Move the pixels of the view by whole rows to another place in the memory.
 * @param v (FarView*)
 * @param dx (int) how far the document has scrolled since
 * @param dy (int)
 * @param to (u32) the row where the view begins from now on
 * @return (void)
 */
static void move_rows(FarView* v, int dx, int dy, u32 to) {
    const int w = v->target.w - abs(dx), h = v->target.h - abs(dy), wide = v->target.w;
    u32* all        = (u32*)(void*)v->shared.p;
    const u32* from = all + ((size_t)v->scene.top + (size_t)MAX(dy, 0)) * (size_t)wide + MAX(dx, 0);
    u32* into       = all + ((size_t)to + (size_t)MAX(-dy, 0)) * (size_t)wide + MAX(-dx, 0);
    for (int i = 0; i < h; i++) {
        const size_t row = (size_t)(into < from ? i : h - 1 - i) * (size_t)wide;
        memmove(into + row, from + row, (size_t)w * 4);
    }
}

/**
 * Bring what is still in sight of the last frame to where it belongs after scrolling. Up and down
 * the view moves over the memory, and pixels are moved only when it comes to an end of that.
 * @param v (FarView*)
 * @param now (const CanvasSum*) or NULL
 * @return (bool) false: that would not help
 */
static bool slide(FarView* v, const CanvasSum* now) {
    FarPainter* s = &v->scene;
    if (!now || v->shown.w != now->w || v->shown.h != now->h)
        return false;
    const int dx = now->ox - v->shown.ox, dy = now->oy - v->shown.oy, w = now->w - abs(dx),
              h = now->h - abs(dy);
    if ((!dx && !dy) || w <= 0 || h <= 0 || (f64)w * h < 0.5 * now->w * now->h)
        return false;
    const i64 top = (i64)s->top + dy;
    if (dx || top < 0 || top > s->map.slack) {
        const u32 to = !s->map.slack ? 0 : dx && !dy ? s->top : dy > 0 ? 0 : s->map.slack;
        move_rows(v, dx, dy, to);
        s->top = to;
    } else {
        s->top = (u32)top;
    }
    v->target.px = (u32*)(void*)v->shared.p + (size_t)s->top * (size_t)v->target.stride;
    return true;
}

/**
 * Write down what moves.
 * @param v (const FarView*)
 * @param b (SceneBody*)
 * @return (void)
 */
static void list_parts(const FarView* v, SceneBody* b) {
    int n;
    const PagePart* q = page_parts(v->p, &n);
    b->nparts         = (u32)n;
    for (int i = 0; i < n; i++) {
        const RoomPicture* k = (const RoomPicture*)q[i].f;
        ScenePart* o         = &b->part[i];
        *o                   = (ScenePart){.number = k->number,
                                           .fresh  = k->frame == v->scene.made + 1,
                                           .at     = k->at,
                                           .w      = (u32)k->f.w,
                                           .h      = (u32)k->f.h};
        memcpy(o->m, &q[i].m, sizeof o->m);
        memcpy(&o->alpha, &q[i].alpha, sizeof o->alpha);
        memcpy(o->clip, &q[i].clip, sizeof o->clip);
    }
}

/**
 * Paint the frame of a page that is up for it, and hand it to the browser.
 * @param v (FarView*) with memory whose last frame was taken
 * @return (void)
 */
void far_painter_paint(FarView* v) {
    static const PartHost host = {.make = picture_make, .done = picture_done};
    FarPainter* s              = &v->scene;
    SceneHead* head            = head_of(v);
    SceneBody b                = {.doc = v->doc};
    const bool framed          = away_any(v->p);
    Buf holes                  = {0};
    f32 x, y;
    atomic_store(&head->begun, s->made + 1);
    atomic_thread_fence(memory_order_seq_cst);
    painting = v;
    s->used  = 0;
    browser_parts(v->p->b, atomic_load(&head->parts) && !framed ? &host : NULL);
    if (framed)
        away_begin(v);
    const CanvasSum* sum = page_sum(v->p, v->target.w, v->target.h);
    if (!framed && slide(v, sum))
        page_paint_slid(v->p, &v->target, &v->shown);
    else
        page_paint_over(v->p, &v->target, &v->shown);
    browser_parts(v->p->b, NULL);
    page_scroll_pos(v->p, &x, &y);
    b.x   = far_bits(x);
    b.y   = far_bits(y);
    b.top = s->top;
    if (framed && v->under.px)
        away_holes(v, &holes);
    b.holes = holes.n <= SCENE_HOLES ? (u32)holes.n : 0;
    list_parts(v, &b);
    memcpy(v->shared.p + s->map.body, &b, sizeof b);
    if (b.holes)
        memcpy(v->shared.p + s->map.holes, holes.p, b.holes);
    else
        canvas_sum_write(sum, v->shared.p + s->map.sum);
    buf_free(&holes);
    v->dirty   = false;
    s->sent    = true;
    s->sent_at = now_ms();
    s->told = s->late = false;
    atomic_store(&head->made, ++s->made);
    if (!atomic_load(&head->looks))
        tell(v);
}
