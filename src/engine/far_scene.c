#include "far.h"
#include "media.h"
#include "os.h"

enum { STREAK = 3, NEAR_MS = 50, WATCH_MS = 120, SIDE_MAX = 16384, PLACE_MAX = 10000000 };

/**
 * Return the numbers at the head of the memory.
 * @param f (const Far*) with memory
 * @return (SceneHead*)
 */
static SceneHead* head_of(const Far* f) {
    return (SceneHead*)(void*)(f->shared.p + f->scene.map.head);
}

/**
 * Let go of the pictures of what moves.
 * @param s (FarScene*)
 * @return (void)
 */
static void drop_parts(FarScene* s) {
    for (size_t i = 0; i < s->held.n; i++)
        media_frame_unref(s->held.p[i].f);
    vec_free(&s->held);
    vec_free(&s->parts);
}

/**
 * Forget the frames of a page, with the memory they are in.
 * @param f (Far*)
 * @return (void)
 */
void far_scene_drop(Far* f) {
    drop_parts(&f->scene);
    buf_free(&f->scene.copy);
    ipc_shm_free(&f->shared);
    f->scene = (FarScene){.told = f->scene.told};
    f->w = f->h = 0;
    f->any      = false;
    f->holes.n  = 0;
    f->p->sum.w = 0;
}

/**
 * Make memory for a view of a page.
 * @param f (Far*)
 * @param w (u32) px, 16384 at most
 * @param h (u32)
 * @return (bool) false: there is none
 */
bool far_scene_new(Far* f, u32 w, u32 h) {
    const SceneMap map = scene_map(w, h);
    IpcShm m;
    far_scene_drop(f);
    const bool framed = f->p->b->apart && map.framed <= SCENE_MOST;
    if (!ipc_shm_new(&m, framed ? map.framed : map.all, true))
        return false;
    f->shared    = m;
    f->w         = w;
    f->h         = h;
    f->scene.map = map;
    os_random(&f->scene.salt, sizeof f->scene.salt);
    atomic_store(&head_of(f)->parts, f->p->b->part_host && !f->p->parent);
    return true;
}

/**
 * Tell whether there is a frame that was not looked at, or not taken.
 * @param f (const Far*)
 * @return (bool)
 */
bool far_scene_news(const Far* f) {
    return f->w && (f->scene.pending || atomic_load(&head_of(f)->made) != f->scene.seen);
}

/**
 * Let the renderer write again: everything that is wanted of the last frame has been copied.
 * @param f (Far*)
 * @return (void)
 */
void far_scene_taken(Far* f) {
    FarScene* s = &f->scene;
    if (f->w && s->pending)
        atomic_store(&head_of(f)->taken, s->seen);
    s->pending = false;
    if (s->told)
        far_send(f, FM_PAINTED, &(FmNothing){0});
    s->told = false;
}

/**
 * Copy the picture of a part out of the room.
 * @param f (const Far*)
 * @param q (const ScenePart*) whose place was checked
 * @return (MediaFrame*) or NULL
 */
static MediaFrame* copy_picture(const Far* f, const ScenePart* q) {
    const PartHost* host = f->p->b->part_host;
    MediaFrame* k        = host->make((int)q->w, (int)q->h);
    for (u32 y = 0; k && y < q->h; y++)
        ipc_shm_read(&f->shared, f->scene.map.room + ((u64)q->at + (u64)y * q->w) * 4,
                     k->s->px + (size_t)y * (size_t)k->s->stride, (size_t)q->w * 4);
    if (k) {
        surface_freeze(k->s);
        host->done(k);
    }
    return k;
}

/**
 * Find a picture that is held.
 * @param s (const FarScene*)
 * @param number (u32)
 * @return (const FarPicture*) or NULL
 */
static const FarPicture* held(const FarScene* s, u32 number) {
    for (size_t i = 0; i < s->held.n; i++)
        if (s->held.p[i].number == number)
            return &s->held.p[i];
    return NULL;
}

/**
 * Read how a picture is put on the page.
 * @param f (const Far*)
 * @param q (const ScenePart*)
 * @param out (PagePart*) all but the picture
 * @return (bool) false: not at all
 */
static bool place_of(const Far* f, const ScenePart* q, PagePart* out) {
    f32 v[11];
    memcpy(v, q->m, 6 * sizeof *v);
    memcpy(v + 6, &q->alpha, sizeof *v);
    memcpy(v + 7, q->clip, 4 * sizeof *v);
    for (size_t i = 0; i < ARRAY_LEN(v); i++)
        if (!(fabsf(v[i]) <= PLACE_MAX))
            return false;
    const Rect view = {0, 0, (f32)f->w, (f32)f->h};
    out->m          = (Mat){v[0], v[1], v[2], v[3], v[4], v[5]};
    out->alpha      = CLAMP(v[6], 0, 1);
    out->clip       = rect_intersect((Rect){v[7], v[8], v[9], v[10]}, view);
    return v[9] > 0 && v[10] > 0 && !rect_empty(out->clip);
}

/**
 * Take over what moves in a frame.
 * @param f (Far*)
 * @param b (const SceneBody*) a copy
 * @return (bool) false: no honest renderer says this
 */
static bool take_parts(Far* f, const SceneBody* b) {
    FarScene* s   = &f->scene;
    FarScene next = {0};
    u64 shown = 0, copied = 0;
    bool ok = b->nparts <= (f->p->b->part_host ? PAINT_PARTS : 0);
    for (u32 i = 0; ok && i < b->nparts; i++) {
        const ScenePart* q    = &b->part[i];
        const FarPicture* had = held(s, q->number);
        const u64 px          = (u64)q->w * q->h;
        PagePart n;
        shown += px;
        ok = q->w && q->h && q->w <= SIDE_MAX && q->h <= SIDE_MAX && shown <= s->map.room_px &&
             (!had || ((u32)had->f->w == q->w && (u32)had->f->h == q->h));
        if (ok && !had && !held(&next, q->number) && q->fresh) {
            copied += px;
            ok            = q->at + px <= s->map.room_px && copied <= s->map.room_px;
            MediaFrame* k = ok ? copy_picture(f, q) : NULL;
            if (k)
                vec_push(&next.held, ((FarPicture){q->number, k}));
        } else if (ok && had && !held(&next, q->number)) {
            vec_push(&next.held, ((FarPicture){q->number, media_frame_ref(had->f)}));
        }
        const FarPicture* k = ok ? held(&next, q->number) : NULL;
        if (!k || !place_of(f, q, &n))
            continue;
        n.f = k->f;
        vec_push(&next.parts, n);
    }
    if (!ok) {
        drop_parts(&next);
        return false;
    }
    drop_parts(s);
    memcpy(&s->held, &next.held, sizeof s->held);
    memcpy(&s->parts, &next.parts, sizeof s->parts);
    return true;
}

/**
 * Note where the document is scrolled to, also for its entry in the history.
 * @param f (Far*)
 * @param b (const SceneBody*)
 * @return (void)
 */
static void note_scroll(Far* f, const SceneBody* b) {
    Entry* e = page_entry(f->p);
    f->x     = far_real(b->x);
    f->y     = far_real(b->y);
    if (e->doc == f->p->v->id) {
        e->sx = f->x;
        e->sy = f->y;
    }
}

/**
 * Take over where frames of other processes lie in a picture, or else what the page consists of.
 * @param f (Far*)
 * @param b (const SceneBody*) a copy
 * @return (bool) false: no honest renderer says this
 */
static bool take_holes(Far* f, const SceneBody* b) {
    const FarScene* s = &f->scene;
    Buf holes         = {0};
    f->p->sum.w       = 0;
    if (b->holes > SCENE_HOLES || (b->holes && f->shared.n < s->map.framed))
        return false;
    if (b->holes) {
        buf_reserve(&holes, b->holes);
        ipc_shm_read(&f->shared, s->map.holes, holes.p, b->holes);
        holes.n = b->holes;
    }
    const bool ok = far_picture_new(f, buf_str(&holes));
    buf_free(&holes);
    return ok && (b->holes || canvas_sum_read(&f->p->sum, (const u8*)s->copy.p + sizeof *b,
                                              (int)f->w, (int)f->h, s->salt));
}

/**
 * Look at the frame that is there, if it is a new one. Its pixels stay where they are until
 * far_scene_taken().
 * @param f (Far*)
 * @return (void)
 */
void far_scene_look(Far* f) {
    FarScene* s = &f->scene;
    if (!f->w || f->pr->lost)
        return;
    const u32 made = atomic_load(&head_of(f)->made);
    if (made == s->seen)
        return;
    const f64 now = now_ms();
    s->streak     = now - s->news_at < NEAR_MS ? MIN(s->streak + 1, STREAK) : 0;
    s->news_at    = now;
    s->seen       = made;
    s->pending    = true;
    s->copy.n     = 0;
    buf_reserve(&s->copy, s->map.body_size);
    ipc_shm_read(&f->shared, s->map.body, s->copy.p, s->map.body_size);
    SceneBody b;
    memcpy(&b, s->copy.p, sizeof b);
    if (b.doc != f->doc) {
        far_scene_taken(f);
        return;
    }
    s->top = b.top;
    if (b.top > s->map.slack || !take_parts(f, &b) || !take_holes(f, &b)) {
        LOGW("engine", "a page described a picture that cannot be and was ended");
        f->pr->lost = true;
        f->p->sum.w = 0;
        s->top      = 0;
        net_nudge(f->p->b->net);
        return;
    }
    note_scroll(f, &b);
    f->any = true;
}

/**
 * Copy a part of the page as the last frame has it.
 * @param f (const Far*)
 * @param to (Surface*) for all of the view
 * @param r (Rect) px of it
 * @return (bool) false: the renderer is at work on the next frame, and what was copied may be
 *         some of each
 */
bool far_scene_copy(const Far* f, Surface* to, Rect r) {
    const int x0 = (int)CLAMP(r.x, 0, (f32)MIN((int)f->w, to->w)),
              y0 = (int)CLAMP(r.y, 0, (f32)MIN((int)f->h, to->h)),
              x1 = (int)CLAMP(ceilf(r.x + r.w), 0, (f32)MIN((int)f->w, to->w)),
              y1 = (int)CLAMP(ceilf(r.y + r.h), 0, (f32)MIN((int)f->h, to->h));
    for (int y = y0; x1 > x0 && y < y1; y++)
        ipc_shm_read(&f->shared, ((u64)(f->scene.top + (u32)y) * f->w + (u64)x0) * 4,
                     to->px + (size_t)y * (size_t)to->stride + x0, (size_t)(x1 - x0) * 4);
    atomic_thread_fence(memory_order_acquire);
    return f->scene.pending || atomic_load(&head_of(f)->begun) == f->scene.seen;
}

/**
 * Draw what moves on a page where the last frame has it.
 * @param f (const Far*)
 * @param to (Surface*) that shows the page
 * @return (void)
 */
void far_scene_draw_parts(const Far* f, Surface* to) {
    int n;
    const PagePart* v = far_scene_parts(f, &n);
    Canvas* c         = n ? canvas_new(to) : NULL;
    for (int i = 0; i < n; i++) {
        const Rect all = {0, 0, (f32)v[i].f->w, (f32)v[i].f->h};
        canvas_save(c);
        canvas_clip_rect(c, v[i].clip);
        canvas_concat(c, v[i].m);
        canvas_set_alpha(c, v[i].alpha);
        canvas_draw_image(c, v[i].f->s, all, all, true);
        canvas_restore(c);
    }
    if (c)
        canvas_free(c);
}

/**
 * Tell a renderer when the screen shows pictures.
 * @param f (Far*)
 * @param at (f64) now_ms()
 * @param every (f64) ms
 * @return (void)
 */
void far_scene_beat(Far* f, f64 at, f64 every) {
    u64 bits[2];
    if (!f->w)
        return;
    memcpy(bits, (const f64[]){at, every}, sizeof bits);
    atomic_store_explicit(&head_of(f)->beat_at, bits[0], memory_order_relaxed);
    atomic_store_explicit(&head_of(f)->beat, bits[1], memory_order_relaxed);
}

/**
 * Tell whether the host is to come again at the next beat, as frames of a page come without a word
 * while they follow each other.
 * @param p (Page*)
 * @return (bool)
 */
bool page_streams(Page* p) {
    Far* f = p->far;
    if (!f || p->dead || !f->w || f->pr->lost)
        return false;
    FarScene* s   = &f->scene;
    const bool on = s->streak >= STREAK && now_ms() - s->news_at < WATCH_MS;
    if (on != s->looks) {
        atomic_store(&head_of(f)->looks, on);
        s->looks = on;
        if (!on)
            return far_scene_news(f);
    }
    return on;
}

/**
 * Return what moves on a far page.
 * @param f (const Far*)
 * @param n (int*)
 * @return (const PagePart*)
 */
const PagePart* far_scene_parts(const Far* f, int* n) {
    *n = f->any ? (int)f->scene.parts.n : 0;
    return *n ? f->scene.parts.p : NULL;
}
