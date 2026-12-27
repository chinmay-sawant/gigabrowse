#include "canvas.h"
#include "fetch.h"
#include <pthread.h>
#include <stdatomic.h>

#define FRAME_GAP_MS 8.0

struct CanvasLink {
    atomic_int refs;
    WebInbox* home;
    CanvasCtx* seat;
    pthread_mutex_t mu;
    Surface *next, *spare;
    u32 w, h;
    bool clean, sent;
};

typedef struct Moved {
    WebIfaceId id;
    Surface* s;
    bool straight;
    CanvasLink* link;
    u64 w, h;
} Moved;

/**
 * Drop a reference to a link, on any thread; NULL is allowed.
 * @param p (void*)
 * @return (void)
 */
static void link_unref(void* p) {
    CanvasLink* l = p;
    if (!l || atomic_fetch_sub(&l->refs, 1) != 1)
        return;
    web_inbox_unref(l->home);
    if (l->next)
        surface_free(l->next);
    if (l->spare)
        surface_free(l->spare);
    pthread_mutex_destroy(&l->mu);
    free(l);
}

/**
 * An OffscreenCanvas is collected: its link goes, and with the element's side also the seat.
 * @param o (OffCanvas*)
 * @return (void)
 */
void off_unlink(OffCanvas* o) {
    if (o->link && o->seat)
        o->link->seat = NULL;
    link_unref(o->link);
    o->link = NULL;
}

/**
 * Make the link of a canvas that leaves the thread of its element. The old object stays with the
 * element and gets a context that shows what comes.
 * @param w (Web*)
 * @param o (OffCanvas*)
 * @return (CanvasLink*) with a reference for the canvas that goes
 */
static CanvasLink* link_new(Web* w, OffCanvas* o) {
    CanvasLink* l = xcalloc(1, sizeof *l);
    pthread_mutex_init(&l->mu, NULL);
    l->refs = 2;
    l->home = web_inbox_ref(web_inbox(w));
    l->seat = canvas_seat_new(w, o);
    o->link = l;
    o->seat = true;
    return l;
}

/**
 * Give the element the size that the canvas has got.
 * @param e (Element*)
 * @param w (u32)
 * @param h (u32)
 * @return (void)
 */
static void size_element(Element* e, u32 w, u32 h) {
    u32 now[2];
    canvas_dims(e, &now[0], &now[1]);
    const u32 want[2]  = {w, h};
    const Atom name[2] = {A_width, A_height};
    for (int i = 0; i < 2; i++)
        if (now[i] != want[i]) {
            char z[16];
            snprintf(z, sizeof z, "%u", want[i]);
            el_set(e, name[i], str_c(z));
        }
}

/**
 * Message to the element's window: show the picture that is there.
 * @param w (Web*)
 * @param p (void*) the link
 * @return (void)
 */
static void frame_come(Web* w, void* p) {
    CanvasLink* l = p;
    CanvasCtx* c  = w->dead ? NULL : l->seat;
    pthread_mutex_lock(&l->mu);
    Surface* s        = l->next;
    const u32 size[2] = {l->w, l->h};
    const bool clean  = l->clean;
    l->next           = NULL;
    l->sent           = false;
    pthread_mutex_unlock(&l->mu);
    if (c) {
        Element* e   = ctx_el(c);
        Surface* old = canvas_seat_show(c, s, clean);
        if (e)
            size_element(e, size[0], size[1]);
        s = old;
    }
    pthread_mutex_lock(&l->mu);
    Surface* drop = l->spare;
    l->spare      = s;
    pthread_mutex_unlock(&l->mu);
    if (drop)
        surface_free(drop);
    link_unref(l);
}

/**
 * Copy a picture, into a surface of the same size if there is one.
 * @param s (const Surface*)
 * @param into (Surface*) taken over; may be NULL
 * @return (Surface*)
 */
static Surface* copy_into(const Surface* s, Surface* into) {
    if (into && into->w == s->w && into->h == s->h && into->stride == s->stride) {
        memcpy(into->px, s->px, (size_t)s->stride * (size_t)s->h * 4);
        into->inked = s->inked;
        return into;
    }
    if (into)
        surface_free(into);
    return surface_copy(s, 0, 0, s->w, s->h);
}

/**
 * Take the picture of a context for its element. WebGL without preserveDrawingBuffer gives its
 * bitmap away and goes on in the one that is no longer shown; all others keep theirs.
 * @param c (CanvasCtx*)
 * @param into (Surface*) taken over; may be NULL
 * @return (Surface*) or NULL
 */
static Surface* picture_of(CanvasCtx* c, Surface* into) {
    const bool give = c->is_gl && gl_give(c);
    ctx_sync(c);
    Surface* s = c->s;
    if (give && s) {
        canvas_settle_fluid();
        if (into && (into->w != s->w || into->h != s->h)) {
            surface_free(into);
            into = NULL;
        }
        c->s = into;
        return s;
    }
    if (s)
        return copy_into(s, into);
    if (into)
        surface_free(into);
    return NULL;
}

/**
 * Task after drawing: send the element a copy of the picture.
 * @param w (Web*)
 * @param self (JSValue) the OffscreenCanvas
 * @param ud (void*)
 * @return (void)
 */
static void send_frame(Web* w, JSValue self, void* ud) {
    OffCanvas* o  = OP(self);
    CanvasCtx* c  = off_ctx(o);
    CanvasLink* l = o->link;
    UNUSED(w);
    UNUSED(ud);
    o->due = false;
    if (!l || !c || o->seat)
        return;
    o->sent_at = now_ms();
    pthread_mutex_lock(&l->mu);
    Surface* into = l->spare;
    l->spare      = NULL;
    pthread_mutex_unlock(&l->mu);
    Surface* s = picture_of(c, into);
    pthread_mutex_lock(&l->mu);
    Surface *late = l->next, *drop = l->spare;
    l->spare   = late ? late : drop;
    l->next    = s;
    l->w       = (u32)MIN(o->w, INT32_MAX);
    l->h       = (u32)MIN(o->h, INT32_MAX);
    l->clean   = c->clean;
    bool first = !l->sent;
    l->sent    = true;
    pthread_mutex_unlock(&l->mu);
    if (late && drop)
        surface_free(drop);
    if (!first)
        return;
    atomic_fetch_add(&l->refs, 1);
    web_inbox_post(l->home, 0, frame_come, link_unref, l);
}

/**
 * The bitmap of a canvas changed whose element is in another thread.
 * @param o (OffCanvas*)
 * @return (void)
 */
void off_drawn(OffCanvas* o) {
    if (o->due || o->seat)
        return;
    o->due = true;
    web_post_task(o->t.o.w, send_frame, o->t.o.self, NULL,
                  MAX(o->sent_at + FRAME_GAP_MS - now_ms(), 0));
}

/**
 * Tell whether v is of a kind that web_move_out takes.
 * @param v (JSValue)
 * @return (bool)
 */
bool web_moves(JSValue v) {
    const WebIfaceId id = web_iface_of(v);
    return id == WI_OffscreenCanvas || id == WI_ImageBitmap;
}

/**
 * Tell why v cannot be transferred now, by throwing.
 * @param w (WCall*)
 * @param v (JSValue) for which web_moves is true
 * @return (bool) false: threw
 */
bool web_move_check(WCall* w, JSValue v) {
    if (web_iface_of(v) == WI_ImageBitmap) {
        const ImageBitmap* b = OP(v);
        if (b->s && b->clean)
            return true;
        web_fail(w, "DataCloneError",
                 b->s ? "Non-origin-clean ImageBitmap cannot be transferred."
                      : "An ImageBitmap is detached and cannot be transferred.");
        return false;
    }
    const OffCanvas* o = OP(v);
    if (o->detached)
        web_fail(w, "DataCloneError", "An OffscreenCanvas could not be cloned: it is detached.");
    else if (o->ctx)
        web_fail(w, "InvalidStateError",
                 "An OffscreenCanvas could not be transferred because it has a rendering context.");
    return !o->detached && !o->ctx;
}

/**
 * Detach v from this thread.
 * @param w (WCall*)
 * @param v (JSValue)
 * @return (void*) for web_move_in or web_move_drop; NULL: threw
 */
void* web_move_out(WCall* w, JSValue v) {
    if (!web_move_check(w, v))
        return NULL;
    Moved* m = xcalloc(1, sizeof *m);
    m->id    = web_iface_of(v);
    if (m->id == WI_ImageBitmap) {
        ImageBitmap* b = OP(v);
        canvas_settle();
        m->straight = b->straight;
        m->s        = image_bitmap_take(b, true);
        return m;
    }
    OffCanvas* o = OP(v);
    m->w         = o->w;
    m->h         = o->h;
    if (o->placeholder)
        m->link = link_new(w->w, o);
    else {
        m->link = o->link;
        o->link = NULL;
    }
    o->w = o->h = 0;
    o->detached = true;
    return m;
}

/**
 * Make the successor of a transferred object.
 * @param to (Web*)
 * @param token (void*) of web_move_out; freed
 * @return (JSValue)
 */
JSValue web_move_in(Web* to, void* token) {
    Moved* m = token;
    JSValue r;
    if (m->id == WI_ImageBitmap) {
        ImageBitmap* b = image_bitmap_new(to, m->s, true);
        b->straight    = m->straight;
        r              = b->o.self;
    } else {
        OffCanvas* o = web_obj_new(to, WI_OffscreenCanvas, sizeof *o);
        o->w         = m->w;
        o->h         = m->h;
        o->link      = m->link;
        r            = o->t.o.self;
    }
    free(m);
    return r;
}

/**
 * Free a transferred object that never arrived.
 * @param token (void*)
 * @return (void)
 */
void web_move_drop(void* token) {
    Moved* m = token;
    if (m->s)
        surface_free(m->s);
    link_unref(m->link);
    free(m);
}
