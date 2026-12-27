#include "far.h"

enum { NAME_MAX_BYTES = 1024, POLICY_MAX = 8192, SIDE_MAX = 32767 };

/**
 * Write or read a text of limited length. A longer one is left out, as half of it would mean
 * something else.
 * @param p (Pack*)
 * @param s (Str*)
 * @param most (size_t)
 * @return (void)
 */
static void text(Pack* p, Str* s, size_t most) {
    if (p->out && s->n > most)
        *s = S("");
    pack_text(p, s);
    p->bad |= s->n > most;
}

/**
 * Write or read a rectangle.
 * @param p (Pack*)
 * @param r (Rect*)
 * @return (void)
 */
static void rect(Pack* p, Rect* r) {
    r->x = pack_f32(p, r->x);
    r->y = pack_f32(p, r->y);
    r->w = pack_f32(p, r->w);
    r->h = pack_f32(p, r->h);
}

/**
 * Write or read a frame.
 * @param p (Pack*)
 * @param n (FarNode*)
 * @return (void)
 */
static void node(Pack* p, FarNode* n) {
    PACK_NUM(p, n->serial, UINT32_MAX);
    PACK_NUM(p, n->up, UINT32_MAX);
    PACK_NUM(p, n->child, UINT32_MAX);
    PACK_NUM(p, n->is, 15);
    PACK_FLAG(p, n->named);
    text(p, &n->name, NAME_MAX_BYTES);
    text(p, &n->origin, NAME_MAX_BYTES);
    text(p, &n->features, POLICY_MAX);
}

/**
 * Find a frame among those that were read, or the free place for it.
 * @param k (const FarKin*)
 * @param places (const u32*) of numbers in k->p, + 1
 * @param size (u32) a power of two
 * @param serial (u32)
 * @return (u32) an index in places
 */
static u32 place(const FarKin* k, const u32* places, u32 size, u32 serial) {
    u32 at = serial * 0x9E3779B1u & (size - 1);
    while (places[at] && k->p[places[at] - 1].serial != serial)
        at = (at + 1) & (size - 1);
    return at;
}

/**
 * Tell whether every frame is there once, and after the one around it, whose document is here.
 * @param p (const Pack*)
 * @param k (const FarKin*)
 * @return (bool)
 */
static bool in_order(const Pack* p, const FarKin* k) {
    u32 size = 4;
    while (size < 2 * k->n)
        size *= 2;
    u32* places = arena_array(p->mem, u32, size);
    memset(places, 0, size * sizeof *places);
    for (u32 i = 0; i < k->n; i++) {
        const FarNode* n = &k->p[i];
        const u32 up     = n->up ? places[place(k, places, size, n->up)] : 0,
                  at     = place(k, places, size, n->serial);
        if (!n->serial || places[at] || (n->up && (!up || k->p[up - 1].child)))
            return false;
        places[at] = i + 1;
    }
    return true;
}

/**
 * Write or read a page with its frames.
 * @param p (Pack*)
 * @param k (FarKin*)
 * @return (void)
 */
void far_pack_kin(Pack* p, FarKin* k) {
    PACK_NUM(p, k->number, UINT32_MAX);
    PACK_NUM(p, k->in.number, UINT32_MAX);
    PACK_NUM(p, k->in.serial, UINT32_MAX);
    PACK_NUM(p, k->is, 15);
    PACK_FLAG(p, k->fills);
    PACK_FLAG(p, k->bare);
    text(p, &k->origin, NAME_MAX_BYTES);
    text(p, &k->features, POLICY_MAX);
    text(p, &k->name, NAME_MAX_BYTES);
    text(p, &k->allow, POLICY_MAX);
    text(p, &k->src, POLICY_MAX);
    PACK_NUM(p, k->n, FAR_NODES_MAX);
    if (!p->out)
        k->p = arena_array(p->mem, FarNode, k->n + 1);
    for (u32 i = 0; i < k->n && !p->bad; i++) {
        if (!p->out)
            k->p[i] = (FarNode){0};
        node(p, &k->p[i]);
    }
    p->bad |= !p->out && !p->bad && !in_order(p, k);
}

/**
 * Write or read all pages of a tab.
 * @param p (Pack*)
 * @param k (FarKins*)
 * @return (void)
 */
void far_pack_kins(Pack* p, FarKins* k) {
    PACK_NUM(p, k->tab, UINT32_MAX);
    PACK_NUM(p, k->w, SIDE_MAX);
    PACK_NUM(p, k->h, SIDE_MAX);
    text(p, &k->bare, NAME_MAX_BYTES);
    PACK_NUM(p, k->n, FAR_KINS_MAX);
    if (!p->out)
        k->p = arena_array(p->mem, FarKin, k->n + 1);
    for (u32 i = 0; i < k->n && !p->bad; i++) {
        if (!p->out)
            k->p[i] = (FarKin){0};
        far_pack_kin(p, &k->p[i]);
    }
}

/**
 * Write or read the place of a frame.
 * @param p (Pack*)
 * @param b (FarBox*)
 * @return (void)
 */
void far_pack_box(Pack* p, FarBox* b) {
    PACK_NUM(p, b->w, SIDE_MAX);
    PACK_NUM(p, b->h, SIDE_MAX);
    b->zoom = pack_f32(p, b->zoom);
    PACK_FLAG(p, b->shown);
    PACK_FLAG(p, b->dark);
    rect(p, &b->seen);
    PACK_NUM(p, b->sandbox, UINT32_MAX);
    PACK_FLAG(p, b->fills);
    text(p, &b->name, NAME_MAX_BYTES);
    text(p, &b->allow, POLICY_MAX);
    text(p, &b->src, POLICY_MAX);
}

/**
 * Write or read which event goes to a frame, and where in it.
 * @param p (Pack*)
 * @param x (FarPass*)
 * @return (void)
 */
void far_pack_pass(Pack* p, FarPass* x) {
    PACK_NUM(p, x->event, UINT32_MAX);
    x->x = pack_f32(p, x->x);
    x->y = pack_f32(p, x->y);
}

/**
 * Write or read a message for a window.
 * @param p (Pack*)
 * @param x (FarPosted*)
 * @return (void)
 */
void far_pack_posted(Pack* p, FarPosted* x) {
    PACK_NUM(p, x->from.number, UINT32_MAX);
    PACK_NUM(p, x->from.serial, UINT32_MAX);
    pack_text(p, &x->origin);
    pack_text(p, &x->want);
    pack_bytes(p, &x->bytes);
}

/**
 * Write or read where frames lie in a picture.
 * @param p (Pack*)
 * @param h (FarHoles*)
 * @return (void)
 */
void far_pack_holes(Pack* p, FarHoles* h) {
    PACK_NUM(p, h->n, FAR_HOLES_MAX);
    if (!p->out)
        h->p = arena_array(p->mem, FarHole, h->n + 1);
    for (u32 i = 0; i < h->n && !p->bad; i++) {
        FarHole* x = &h->p[i];
        f32* m[]   = {&x->at.a, &x->at.b, &x->at.c, &x->at.d, &x->at.e, &x->at.f, &x->alpha};
        if (!p->out)
            *x = (FarHole){0};
        PACK_NUM(p, x->serial, UINT32_MAX);
        for (size_t k = 0; k < ARRAY_LEN(m); k++)
            *m[k] = pack_f32(p, *m[k]);
        rect(p, &x->clip);
        PACK_FLAG(p, x->over);
    }
}
