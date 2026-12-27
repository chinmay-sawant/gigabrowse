#include "engine.h"
#include <math.h>

typedef struct Key {
    f64 off;
    Timing ease;
    u8 comp;
    const Val* v;
} Key;

typedef struct PropKeys {
    u16 prop;
    Atom custom;
    VEC(Key) k;
} PropKeys;

typedef VEC(StyleAnim*) AnimVec;

typedef struct KeyDecls {
    f64 off, given;
    Str ease_text;
    Timing ease;
    u8 comp;
    Decls* d;
    Str* names;
    int nnames;
} KeyDecls;

enum { PH_IDLE, PH_BEFORE, PH_ACTIVE, PH_AFTER };

enum { PEND_NONE, PEND_PLAY, PEND_PAUSE };

struct StyleAnim {
    int refs;
    StyleEngine* se;
    Element* e;
    int pseudo;
    Element* owner;
    int opseudo;
    struct AnimRec* rec;
    u8 kind;
    u32 order, place;
    Arena a;
    AnimTiming t;
    Timing ease;
    u8 composite;
    Arena ta, fa;
    bool own_play;
    u8 own_timing;
    u32 cont_gen;
    bool piles;
    bool own_keys, own_comp;
    bool loose, bare;
    u32 seq;
    Arena ea;
    bool still;
    void* user;
    f64 start, hold, rate;
    u8 pend;
    u8 phase;
    f64 iter;
    bool told;
    f64 shown;
    Atom name;
    Rule* rule;
    Sheet* sheet;
    Timing kf_ease;
    bool css_paused;
    VEC(KeyDecls) kf;
    u16 prop;
    Atom custom;
    const Val *from, *to, *back;
    f64 factor;
    Timing own_ease;
    f32 dur, delay;
    Arena ka;
    VEC(PropKeys) pk;
    bool ready;
    Arena out;
    ScrollClock clock;
    Arena da, ra[2];
    Str range[2];
    ClockReading read;
    bool named_keys;
};

typedef struct AnimRec {
    Element* e;
    int pseudo;
    struct AnimRec* next;
    bool tick;
    ComputedStyle* base;
    bool blockify;
    Match* ms;
    size_t nms;
    u32 gen;
    VEC(StyleAnim*) a;
    Arena va;

    struct {
        VEC(struct BaseVal {
            u16 prop;
            Atom custom;
            const Val* v;
        })
        v;
    } bv;
} AnimRec;

/**
 * Loose ones take part like those of script.
 * @param a (const StyleAnim*)
 * @return (u8)
 */
static u8 cls(const StyleAnim* a) { return a->loose ? ANIM_SCRIPT : a->kind; }

/**
 * Report whether script gave a CSS animation or transition another target than its owner.
 * @param a (const StyleAnim*)
 * @return (bool)
 */
static bool strays(const StyleAnim* a) {
    return cls(a) != ANIM_SCRIPT && (a->e != a->owner || a->pseudo != a->opseudo);
}

/**
 * Hash an element and pseudo-element for rec_slots; the caller masks it to the table size.
 * @param e (const Element*)
 * @param pseudo (int)
 * @return (u32)
 */
static u32 rec_hash(const Element* e, int pseudo) {
    return ((u32)((uintptr_t)e >> 4) + (u32)pseudo * 7) * 2654435761u >> 7;
}

/**
 * Look up the animation record of an element or its pseudo-element; NULL when it has none.
 * @param se (const StyleEngine*)
 * @param e (const Element*)
 * @param pseudo (int)
 * @return (AnimRec*)
 */
static AnimRec* rec_find(const StyleEngine* se, const Element* e, int pseudo) {
    if (!se->recs.n)
        return NULL;
    for (AnimRec* r = se->rec_slots[rec_hash(e, pseudo) & (se->rec_cap - 1)]; r; r = r->next)
        if (r->e == e && r->pseudo == pseudo)
            return r;
    return NULL;
}

/**
 * Return the animation record of an element or pseudo-element, creating it when missing.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param pseudo (int)
 * @return (AnimRec*)
 */
static AnimRec* rec_get(StyleEngine* se, Element* e, int pseudo) {
    AnimRec* r = rec_find(se, e, pseudo);
    if (r)
        return r;
    if (se->recs.n >= se->rec_cap) {
        se->rec_cap = MAX(64u, se->rec_cap * 2);
        free(se->rec_slots);
        se->rec_slots = xcalloc(se->rec_cap, sizeof *se->rec_slots);
        for (size_t i = 0; i < se->recs.n; i++) {
            AnimRec *o  = se->recs.p[i],
                    **s = &se->rec_slots[rec_hash(o->e, o->pseudo) & (se->rec_cap - 1)];
            o->next     = *s;
            *s          = o;
        }
    }
    r           = xcalloc(1, sizeof *r);
    r->e        = e;
    r->pseudo   = pseudo;
    AnimRec** s = &se->rec_slots[rec_hash(e, pseudo) & (se->rec_cap - 1)];
    r->next     = *s;
    *s          = r;
    vec_push(&se->recs, r);
    return r;
}

/**
 * Drop the cached underlying values and mark every animation's keyframes for recomputation.
 * @param r (AnimRec*)
 * @return (void)
 */
static void base_forget(AnimRec* r) {
    arena_free(&r->va);
    r->bv.v.n = 0;
    for (size_t i = 0; i < r->a.n; i++)
        r->a.p[i]->ready = false;
}

/**
 * Release the base style and everything derived from it; the animations stay attached.
 * @param r (AnimRec*)
 * @return (void)
 */
static void rec_unstyle(AnimRec* r) {
    style_unref(r->base);
    r->base = NULL;
    r->nms  = 0;
    r->tick = false;
    base_forget(r);
}

/**
 * Unlink and free a record whose animation list is already empty.
 * @param se (StyleEngine*)
 * @param r (AnimRec*)
 * @return (void)
 */
static void rec_free(StyleEngine* se, AnimRec* r) {
    AnimRec** s = &se->rec_slots[rec_hash(r->e, r->pseudo) & (se->rec_cap - 1)];
    while (*s != r)
        s = &(*s)->next;
    *s = r->next;
    for (size_t i = 0; i < se->recs.n; i++)
        if (se->recs.p[i] == r) {
            se->recs.p[i] = vec_last(&se->recs);
            se->recs.n--;
            break;
        }
    rec_unstyle(r);
    vec_free(&r->bv.v);
    vec_free(&r->a);
    free(r->ms);
    free(r);
}

/**
 * Create an idle animation with default timing, registered in the engine; the caller owns it.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param pseudo (int)
 * @param kind (AnimKind)
 * @return (StyleAnim*)
 */
static StyleAnim* anim_new(StyleEngine* se, Element* e, int pseudo, AnimKind kind) {
    StyleAnim* a = xcalloc(1, sizeof *a);
    *a           = (StyleAnim){.refs    = 1,
                               .se      = se,
                               .e       = e,
                               .pseudo  = pseudo,
                               .kind    = (u8)kind,
                               .order   = se->anim_seq + 1,
                               .seq     = ++se->anim_seq,
                               .owner   = kind == ANIM_SCRIPT ? NULL : e,
                               .opseudo = pseudo,
                               .start   = NAN,
                               .hold    = NAN,
                               .rate    = 1,
                               .shown   = NAN,
                               .ease    = {.v = {0, 0, 1, 1}},
                               .t       = {.iters = 1, .easing = S("linear")}};
    vec_push(&se->anims, a);
    return a;
}

/**
 * Free the computed keyframes of an animation; they are rebuilt when next needed.
 * @param a (StyleAnim*)
 * @return (void)
 */
static void keys_drop(StyleAnim* a) {
    for (size_t i = 0; i < a->pk.n; i++)
        vec_free(&a->pk.p[i].k);
    a->pk.n = 0;
    arena_free(&a->ka);
    a->ready = false;
}

/**
 * Free the declaration blocks of the keyframes script set, leaving the list empty.
 * @param a (StyleAnim*)
 * @return (void)
 */
static void kf_drop(StyleAnim* a) {
    for (size_t i = 0; i < a->kf.n; i++)
        decls_free(a->kf.p[i].d);
    a->kf.n = 0;
}

/**
 * Take a reference to an animation.
 * @param a (StyleAnim*)
 * @return (void)
 */
void style_anim_ref(StyleAnim* a) { a->refs++; }

/**
 * Drop a reference; the last one unregisters and frees the animation. NULL is ignored.
 * @param a (StyleAnim*)
 * @return (void)
 */
void style_anim_unref(StyleAnim* a) {
    if (!a || --a->refs)
        return;
    if (a->se)
        for (size_t i = 0; i < a->se->anims.n; i++)
            if (a->se->anims.p[i] == a) {
                a->se->anims.p[i] = vec_last(&a->se->anims);
                a->se->anims.n--;
                break;
            }
    keys_drop(a);
    vec_free(&a->pk);
    kf_drop(a);
    vec_free(&a->kf);
    if (a->sheet)
        sheet_unref(a->sheet);
    arena_free(&a->a);
    arena_free(&a->ta);
    arena_free(&a->fa);
    arena_free(&a->ea);
    arena_free(&a->out);
    arena_free(&a->da);
    arena_free(&a->ra[0]);
    arena_free(&a->ra[1]);
    free(a);
}

/**
 * Return the name of the property a transition animates, custom or built in.
 * @param a (const StyleAnim*)
 * @return (Str)
 */
static Str trans_name(const StyleAnim* a) {
    return a->custom ? atom_str(a->custom) : css_prop_name(a->prop);
}

/**
 * Composite order on one element. Transitions that started together go by name.
 * @param x (const StyleAnim*)
 * @param y (const StyleAnim*)
 * @return (int)
 */
static int by_order(const StyleAnim* x, const StyleAnim* y) {
    if (cls(x) != cls(y))
        return cls(x) - cls(y);
    if (x->order != y->order)
        return x->order < y->order ? -1 : 1;
    if (cls(x) != ANIM_TRANSITION)
        return 0;
    Str p = trans_name(x), q = trans_name(y);
    int c = memcmp(p.p, q.p, MIN(p.n, q.n));
    return c ? c : p.n < q.n ? -1 : p.n > q.n;
}

/**
 * Compare two animations in composite order of the document; needs places() to have run.
 * @param x (const StyleAnim*)
 * @param y (const StyleAnim*)
 * @return (int)
 */
static int by_place(const StyleAnim* x, const StyleAnim* y) {
    static const u8 rank[] = {1, 3, 2, 4};
    if (cls(x) != cls(y))
        return cls(x) - cls(y);
    if (cls(x) != ANIM_SCRIPT) {
        if (x->place != y->place)
            return x->place < y->place ? -1 : 1;
        int p = x->opseudo < 0 ? 0 : rank[x->opseudo & 3],
            q = y->opseudo < 0 ? 0 : rank[y->opseudo & 3];
        if (p != q)
            return p - q;
    }
    return by_order(x, y);
}

typedef struct Place {
    const Element* e;
    StyleAnim* a;
} Place;

/**
 * Order places by element address for qsort, so that equal elements are adjacent.
 * @param x (const void*)
 * @param y (const void*)
 * @return (int)
 */
static int cmp_place(const void* x, const void* y) {
    uintptr_t a = (uintptr_t)((const Place*)x)->e, b = (uintptr_t)((const Place*)y)->e;
    return a < b ? -1 : a > b;
}

/**
 * Numbers the elements of p[0..n) in tree order, a shadow tree right after its host: one walk,
 * however many there are.
 * @param se (StyleEngine*)
 * @param p (Place*)
 * @param n (size_t)
 * @return (void)
 */
static void places(StyleEngine* se, Place* p, size_t n) {
    bool one = true;
    for (size_t i = 0; i < n; i++) {
        p[i].a->place = 0;
        one &= p[i].e == p[0].e;
    }
    if (one)
        return;
    qsort(p, n, sizeof *p, cmp_place);
    u32 at = 0;
    for (Node* x = &se->doc->n; x;) {
        if (x->type == NODE_ELEMENT) {
            size_t lo = 0, hi = n;
            while (lo < hi) {
                size_t m = (lo + hi) / 2;
                if ((uintptr_t)p[m].e < (uintptr_t)x)
                    lo = m + 1;
                else
                    hi = m;
            }
            if (lo < n && (const Node*)p[lo].e == x)
                for (at++; lo < n && (const Node*)p[lo].e == x; lo++)
                    p[lo].a->place = at;
            const Element* e = (const Element*)x;
            if (e->shadow) {
                x = (Node*)e->shadow;
                continue;
            }
        }
        if (x->first) {
            x = x->first;
            continue;
        }
        while (x) {
            if (x->is_shadow_root) {
                x = &((ShadowRoot*)x)->host->n;
                if (x->first) {
                    x = x->first;
                    break;
                }
            }
            if (x->next) {
                x = x->next;
                break;
            }
            x = x->parent;
            if (x && x->type == NODE_DOCUMENT)
                x = NULL;
        }
    }
}

/**
 * Insert an animation into a record in composite order, taking over the caller's reference.
 * @param r (AnimRec*)
 * @param a (StyleAnim*)
 * @return (void)
 */
static void attach(AnimRec* r, StyleAnim* a) {
    if (a->se)
        a->se->untimed = true;
    size_t i = r->a.n;
    while (i && by_order(a, r->a.p[i - 1]) < 0)
        i--;
    vec_insert(&r->a, i, a);
    a->rec = r;
}

/**
 * Take an animation out of its record and release that reference; no-op when not attached.
 * @param a (StyleAnim*)
 * @return (void)
 */
static void detach(StyleAnim* a) {
    AnimRec* r = a->rec;
    if (!r)
        return;
    for (size_t i = 0; i < r->a.n; i++)
        if (r->a.p[i] == a) {
            vec_remove(&r->a, i);
            break;
        }
    a->rec = NULL;
    keys_drop(a);
    style_anim_unref(a);
}

/**
 * Detach a CSS animation or transition from its style rule: it now sorts by creation order.
 * @param a (StyleAnim*)
 * @return (void)
 */
static void loosen(StyleAnim* a) {
    if (!a->loose && a->kind != ANIM_SCRIPT) {
        a->loose = true;
        a->order = a->seq;
    }
}

/**
 * Schedule a restyle of a record's element: a cheap tick with a base style, else a full match.
 * @param se (StyleEngine*)
 * @param r (AnimRec*)
 * @return (void)
 */
static void touch(StyleEngine* se, AnimRec* r) {
    if (!r || !r->e->n.in_document || !r->e->style)
        return;
    if (!r->base) {
        engine_mark(&r->e->n);
        return;
    }
    r->tick = se->ticking = true;
    for (Node* p = flat_parent(&r->e->n); p && !p->dirty_child_style; p = flat_parent(p))
        p->dirty_child_style = 1;
}

typedef struct Calc {
    u8 phase;
    f64 active, end, at, raw, progress, iter;
} Calc;

/**
 * Return the timing in effect. Without a duration, scrolling makes an animation fill its range.
 * @param a (const StyleAnim*)
 * @return (AnimTiming)
 */
static AnimTiming timing_of(const StyleAnim* a) {
    AnimTiming t = a->t;
    if (a->clock.kind && t.dur < 0) {
        t.dur   = t.iters > 0 && isfinite(t.iters) ? 1 / t.iters : 1;
        t.delay = t.end_delay = 0;
    }
    return t;
}

/**
 * Return how long an animation takes that scrolling drives; an endless one, one time.
 * @param a (const StyleAnim*)
 * @return (f64)
 */
static f64 length_of(const StyleAnim* a) {
    const AnimTiming t = timing_of(a);
    const f64 iters    = isinf(t.iters) ? 1 : t.iters;
    return MAX(0, t.delay + MAX(t.dur, 0) * iters + t.end_delay);
}

/**
 * Return the time of what drives an animation in seconds. Scrolling goes through the animation's
 * length from one end of its range to the other.
 * @param a (const StyleAnim*)
 * @return (f64) NAN: it is inactive
 */
static f64 clock_now(const StyleAnim* a) {
    return a->clock.kind ? a->read.at * length_of(a) : a->se->now;
}

/**
 * Return the start time at which scrolling and the animation go together.
 * @param a (const StyleAnim*)
 * @return (f64)
 */
static f64 aligned(const StyleAnim* a) { return a->rate < 0 ? length_of(a) : 0; }

/**
 * Return the current time in seconds of the timeline model; NaN when unresolved.
 * @param a (const StyleAnim*)
 * @return (f64)
 */
static f64 now_of(const StyleAnim* a) {
    return !isnan(a->hold)                         ? a->hold
           : isnan(a->start) || !a->se || a->still ? NAN
                                                   : (clock_now(a) - a->start) * a->rate;
}

/**
 * Return the phase at a time. An animation at the very end of its timeline is not over yet.
 * @param a (const StyleAnim*)
 * @param at (f64)
 * @param from (f64) the start of the active time
 * @param to (f64) its end
 * @return (u8) PH_*
 */
static u8 phase_at(const StyleAnim* a, f64 at, f64 from, f64 to) {
    if (at < from || (a->rate < 0 && at == from))
        return PH_BEFORE;
    const bool edge = a->clock.kind && a->read.edge;
    return at > to || (a->rate >= 0 && at == to && !edge) ? PH_AFTER : PH_ACTIVE;
}

/**
 * Compute phase, active time, iteration and eased progress at the current time (Web Animations 1).
 * @param a (const StyleAnim*)
 * @return (Calc)
 */
static Calc calc(const StyleAnim* a) {
    const AnimTiming own = timing_of(a), *t = &own;
    Calc c  = {.at = NAN, .raw = 0, .progress = NAN, .iter = NAN};
    f64 dur = MAX(t->dur, 0), local = now_of(a);
    c.active = dur == 0 || t->iters == 0 ? 0 : dur * t->iters;
    c.end    = MAX(0, t->delay + c.active + t->end_delay);
    if (isnan(local))
        return c;
    f64 ba = CLAMP(t->delay, 0, c.end), aa = CLAMP(t->delay + c.active, 0, c.end);
    c.phase = phase_at(a, local, ba, aa);
    c.raw   = CLAMP(local - t->delay, 0, c.active);
    if (c.phase == PH_ACTIVE || (c.phase == PH_BEFORE ? t->fill & 2 : t->fill & 1 && t->fill != 4))
        c.at = c.raw;
    if (t->fill == 4 && c.phase != PH_ACTIVE)
        c.at = NAN;
    if (isnan(c.at))
        return c;
    f64 all = (dur == 0 ? (c.phase == PH_BEFORE ? 0 : t->iters) : c.at / dur) + t->iter_start;
    f64 p   = isinf(all) ? fmod(t->iter_start, 1) : fmod(all, 1);
    if (p == 0 && c.phase != PH_BEFORE && c.at == c.active && t->iters != 0)
        p = 1;
    c.iter    = c.phase == PH_AFTER && isinf(t->iters) ? INFINITY
                : p == 1                               ? floor(all) - 1
                                                       : floor(all);
    bool back = t->dir == 1 ||
                (t->dir >= 2 && (isinf(c.iter) ? 0 : fmod(c.iter, 2)) == (t->dir == 2 ? 1 : 0));
    if (back)
        p = 1 - p;
    c.progress =
        timing_at(&a->ease, p, (c.phase == PH_BEFORE && !back) || (c.phase == PH_AFTER && back));
    return c;
}

/**
 * Return the play state by the rules of Web Animations 1: idle, paused, finished or running.
 * @param a (const StyleAnim*)
 * @return (AnimPlayState)
 */
static AnimPlayState state_of(const StyleAnim* a) {
    f64 t = now_of(a);
    if (isnan(t) && !a->pend && (!a->clock.kind || isnan(a->start)))
        return ANIM_IDLE;
    if (a->pend == PEND_PAUSE || (isnan(a->start) && a->pend != PEND_PLAY))
        return ANIM_PAUSED;
    if (!isnan(t) && ((a->rate > 0 && t >= calc(a).end) || (a->rate < 0 && t <= 0)))
        return ANIM_FINISHED;
    return ANIM_RUNNING;
}

/**
 * Queue an event for script, holding a reference to the animation until it is delivered.
 * @param a (StyleAnim*)
 * @param type (const char*)
 * @param elapsed (f64)
 * @return (void)
 */
static void say(StyleAnim* a, const char* type, f64 elapsed) {
    const bool own = cls(a) != ANIM_SCRIPT;
    AnimEvent ev   = {.target  = own ? a->owner : a->e,
                      .pseudo  = own ? a->opseudo : a->pseudo,
                      .type    = type,
                      .elapsed = (f32)elapsed,
                      .anim    = a};
    ev.name        = a->kind == ANIM_CSS          ? atom_str(a->name)
                     : a->kind == ANIM_TRANSITION ? trans_name(a)
                                                  : (Str){0};
    if (a->se) {
        vec_push(&a->se->events, ev);
        a->refs++;
    }
}

/**
 * "Update an animation's finished state."
 * @param a (StyleAnim*)
 * @param seek (bool)
 * @return (void)
 */
static void settle(StyleAnim* a, bool seek) {
    f64 end = calc(a).end, t = a->clock.kind             ? NAN
                               : seek || isnan(a->start) ? now_of(a)
                                                         : (a->se->now - a->start) * a->rate;
    if (!isnan(t) && !isnan(a->start) && !a->pend) {
        if (a->rate > 0 && t >= end)
            a->hold = seek ? t : end;
        else if (a->rate < 0 && t <= 0)
            a->hold = seek ? t : 0;
        else if (a->rate != 0) {
            if (seek && !isnan(a->hold))
                a->start = a->se->now - a->hold / a->rate;
            a->hold = NAN;
        }
    }
    if (a->clock.kind && !isnan(a->start) && !a->pend)
        a->hold = NAN;
    if (state_of(a) != ANIM_FINISHED)
        a->told = false;
    else if (!a->told && !a->pend) {
        a->told = true;
        say(a, "finish", end);
    }
}

/**
 * Return the elapsedTime of a start event: the part a negative delay skips, in seconds.
 * @param a (const StyleAnim*)
 * @param c (const Calc*)
 * @return (f64)
 */
static f64 base_elapsed(const StyleAnim* a, const Calc* c) {
    return MIN(MAX(-a->t.delay, 0), c->active);
}

/**
 * Events for going from the phase of the last tick to the current one.
 * @param a (StyleAnim*)
 * @param c (const Calc*)
 * @return (void)
 */
static void events_for(StyleAnim* a, const Calc* c) {
    if (a->loose)
        return;
    u8 was = a->phase, is = c->phase;
    f64 e0 = base_elapsed(a, c);
    if (a->kind == ANIM_TRANSITION) {
        if (was <= PH_BEFORE && is >= PH_ACTIVE)
            say(a, "transitionstart", e0);
        if (was == PH_AFTER && (is == PH_ACTIVE || is == PH_BEFORE))
            say(a, "transitionstart", c->active);
        if (was != PH_AFTER && is == PH_AFTER)
            say(a, "transitionend", c->active);
        if (was >= PH_ACTIVE && is == PH_BEFORE)
            say(a, "transitionend", 0);
    } else if (a->kind == ANIM_CSS) {
        if (was <= PH_BEFORE && is >= PH_ACTIVE)
            say(a, "animationstart", e0);
        if (was == PH_AFTER && (is == PH_ACTIVE || is == PH_BEFORE))
            say(a, "animationstart", c->active);
        if (was == PH_ACTIVE && is == PH_ACTIVE && c->iter != a->iter && !isnan(a->iter))
            say(a, "animationiteration",
                ((c->iter < a->iter ? c->iter + 1 : c->iter) - floor(a->t.iter_start)) *
                    MAX(a->t.dur, 0));
        if (was != PH_AFTER && is == PH_AFTER)
            say(a, "animationend", c->active);
        if (was >= PH_ACTIVE && is == PH_BEFORE)
            say(a, "animationend", 0);
    }
    a->phase = is;
    a->iter  = c->iter;
}

/**
 * Queue the cancel events of an animation that ends early and make it idle.
 * @param a (StyleAnim*)
 * @return (void)
 */
static void cancelled(StyleAnim* a) {
    Calc c = calc(a);
    if (cls(a) == ANIM_TRANSITION && c.phase != PH_AFTER && c.phase != PH_IDLE)
        say(a, "transitioncancel", c.phase == PH_BEFORE ? 0 : c.raw);
    if (cls(a) == ANIM_CSS && c.phase != PH_AFTER && c.phase != PH_IDLE && a->phase != PH_IDLE)
        say(a, "animationcancel", c.phase == PH_BEFORE ? 0 : c.raw);
    if (state_of(a) != ANIM_IDLE)
        say(a, "cancel", 0);
    a->start = a->hold = NAN;
    a->pend            = PEND_NONE;
    a->phase           = PH_IDLE;
    a->told            = false;
}

/**
 * Could it show anything, now or later?
 * @param a (const StyleAnim*)
 * @param c (const Calc*)
 * @return (bool)
 */
static bool relevant(const StyleAnim* a, const Calc* c) {
    AnimPlayState s = state_of(a);
    if (a->clock.kind && !a->bare && (cls(a) == ANIM_SCRIPT || isnan(a->read.at)))
        return !isnan(a->start) || !isnan(a->hold) || a->pend;
    return !a->bare && s != ANIM_IDLE &&
           (!isnan(c->progress) || (s != ANIM_FINISHED && c->phase != PH_AFTER) ||
            (a->rate < 0 && c->phase == PH_AFTER) || a->pend);
}

typedef struct Due {
    i64 t;
    size_t i;
    AnimEvent ev;
} Due;

/**
 * Order events by scheduled time, then composite order, then the order they were queued in.
 * @param p (const void*)
 * @param q (const void*)
 * @return (int)
 */
static int cmp_due(const void* p, const void* q) {
    const Due *x = p, *y = q;
    int c = x->t != y->t               ? (x->t < y->t ? -1 : 1)
            : x->ev.anim != y->ev.anim ? by_place(x->ev.anim, y->ev.anim)
                                       : 0;
    return c ? c : x->i < y->i ? -1 : x->i > y->i;
}

/**
 * Sort the events queued from index `first` on by time and composite order before dispatch.
 * @param se (StyleEngine*)
 * @param first (size_t)
 * @return (void)
 */
static void sort_events(StyleEngine* se, size_t first) {
    size_t n = se->events.n - first;
    if (n < 2)
        return;
    Due* d   = xcalloc(n, sizeof *d);
    Place* p = xcalloc(n, sizeof *p);
    for (size_t i = 0; i < n; i++) {
        AnimEvent* ev      = &se->events.p[first + i];
        const StyleAnim* a = ev->anim;
        f64 t              = ((f64)ev->elapsed + (*ev->type == 'f' ? 0 : a->t.delay)) /
                    (a->rate != 0 ? a->rate : 1) +
                (isnan(a->start) ? 0 : a->start);
        d[i] = (Due){(i64)CLAMP(floor(t * 1e5 + 0.5), -9e18, 9e18), i, *ev};
        if (i && d[i - 1].ev.anim == ev->anim)
            d[i].t = MAX(d[i].t, d[i - 1].t);
        p[i] = (Place){ev->target, ev->anim};
    }
    places(se, p, n);
    qsort(d, n, sizeof *d, cmp_due);
    for (size_t i = 0; i < n; i++)
        se->events.p[first + i] = d[i].ev;
    free(d);
    free(p);
}

/**
 * Report whether a frame is needed: an animation awaits its start time or events are queued.
 * @param se (const StyleEngine*)
 * @return (bool)
 */
bool style_wants_tick(const StyleEngine* se) { return se->untimed || se->event_at < se->events.n; }

/**
 * Look at what drives an animation; true when it is further along, or its named keyframes are
 * elsewhere.
 * @param se (StyleEngine*)
 * @param a (StyleAnim*)
 * @return (bool)
 */
static bool look(StyleEngine* se, StyleAnim* a) {
    const ClockReading was = a->read;
    if (!a->e && !a->clock.own)
        return false;
    clock_read(se, a->e, a->pseudo, &a->clock, &a->read);
    const bool keys = a->named_keys && (memcmp(was.from, a->read.from, sizeof was.from) != 0 ||
                                        memcmp(was.to, a->read.to, sizeof was.to) != 0 ||
                                        was.start != a->read.start || was.end != a->read.end);
    if (keys)
        a->ready = false;
    return keys || (was.at != a->read.at && !(isnan(was.at) && isnan(a->read.at)));
}

/**
 * Look at all scroll containers that drive animations after a layout.
 * @param se (StyleEngine*)
 * @return (bool) some animation has moved: style and layout are to be brought up to date again
 */
bool style_timelines_moved(StyleEngine* se) {
    bool any = false;
    for (size_t i = 0; se->clocked && i < se->recs.n; i++) {
        AnimRec* r = se->recs.p[i];
        bool moved = false;
        for (size_t k = 0; k < r->a.n; k++)
            if (r->a.p[k]->clock.kind)
                moved |= look(se, r->a.p[k]);
        if (moved)
            touch(se, r);
        any |= moved;
    }
    se->untimed |= any;
    return any;
}

/**
 * Carry out a pending play or pause of an animation that scrolling drives.
 * @param a (StyleAnim*)
 * @return (void)
 */
static void settle_clocked(StyleAnim* a) {
    if (a->pend == PEND_PLAY) {
        a->start = aligned(a);
        a->hold  = NAN;
    }
    if (a->pend == PEND_PAUSE) {
        if (isnan(now_of(a)))
            return;
        a->hold  = now_of(a);
        a->start = NAN;
    }
    a->pend = PEND_NONE;
    settle(a, false);
}

/**
 * Carry out a pending play or pause at the time of this frame.
 * @param se (const StyleEngine*)
 * @param a (StyleAnim*)
 * @return (void)
 */
static void settle_pending(const StyleEngine* se, StyleAnim* a) {
    if (a->pend == PEND_PLAY && !isnan(a->hold)) {
        a->start = a->rate != 0 ? se->now - a->hold / a->rate : se->now;
        if (a->rate != 0)
            a->hold = NAN;
    }
    if (a->pend == PEND_PAUSE) {
        a->hold  = now_of(a);
        a->start = NAN;
    }
    a->pend = PEND_NONE;
    settle(a, false);
}

/**
 * Advance the animations of one target and drop those that are over; true while one is running.
 * @param se (StyleEngine*)
 * @param r (AnimRec*)
 * @return (bool)
 */
static bool tick_target(StyleEngine* se, AnimRec* r) {
    bool moved = false, run = false;
    for (size_t k = r->a.n; k-- > 0;) {
        StyleAnim* a = r->a.p[k];
        if (a->still)
            continue;
        if (a->clock.kind) {
            moved |= look(se, a);
            settle_clocked(a);
        } else
            settle_pending(se, a);
        Calc c = calc(a);
        events_for(a, &c);
        moved |= c.progress != a->shown && !(isnan(c.progress) && isnan(a->shown));
        run |= !a->clock.kind && state_of(a) == ANIM_RUNNING && a->rate != 0;
        const u8 k1 = cls(a);
        if (k1 == ANIM_TRANSITION ? c.phase == PH_AFTER : k1 == ANIM_SCRIPT && !relevant(a, &c)) {
            loosen(a);
            detach(a);
            moved = true;
        }
    }
    if (moved)
        touch(se, r);
    return run;
}

/**
 * Advance all animations to `now` and queue their events; true while any of them is running.
 * @param se (StyleEngine*)
 * @param now (f64)
 * @return (bool)
 */
bool style_tick(StyleEngine* se, f64 now) {
    se->untimed = false;
    bool run    = false;
    if (!(now <= se->now))
        se->now = now;
    size_t first = se->events.n;
    for (size_t i = se->recs.n; i-- > 0;) {
        AnimRec* r = se->recs.p[i];
        run |= tick_target(se, r);
        if (!r->a.n && !r->base)
            rec_free(se, r);
    }
    for (size_t i = 0; i < se->anims.n; i++) {
        StyleAnim* a = se->anims.p[i];
        if (a->rec || a->still || (isnan(a->start) && isnan(a->hold)))
            continue;
        if (a->clock.kind) {
            look(se, a);
            settle_clocked(a);
            continue;
        }
        settle_pending(se, a);
        if (cls(a) != ANIM_SCRIPT) {
            Calc c = calc(a);
            events_for(a, &c);
        }
        run |= state_of(a) == ANIM_RUNNING && a->rate != 0;
    }
    sort_events(se, first);
    return run;
}

/**
 * Take the next queued event; false when none is left. ev->anim lives until the next call.
 * @param se (StyleEngine*)
 * @param ev (AnimEvent*)
 * @return (bool)
 */
bool style_next_anim_event(StyleEngine* se, AnimEvent* ev) {
    static StyleAnim* last;
    style_anim_unref(last);
    last = NULL;
    while (se->event_at < se->events.n) {
        *ev  = se->events.p[se->event_at++];
        last = ev->anim;
        if (ev->target || last->user)
            return true;
        style_anim_unref(last);
        last = NULL;
    }
    se->events.n = se->event_at = 0;
    return false;
}

/**
 * Report whether keyframes and transitions may change a longhand at all.
 * @param p (int)
 * @return (bool)
 */
static bool animatable(int p) {
    return p != PROP_direction && p != PROP_interpolate_size && p != PROP_writing_mode &&
           p != PROP_will_change &&
           !(p >= PROP_transition_property && p <= PROP_animation_composition);
}

/**
 * Cascade a record's element again with animation and override declarations; the caller owns it.
 * @param se (StyleEngine*)
 * @param r (const AnimRec*)
 * @param parent (const ComputedStyle*)
 * @param anim (const Decls*)
 * @param over (const Decls*)
 * @return (ComputedStyle*)
 */
static ComputedStyle* cascade(StyleEngine* se, const AnimRec* r, const ComputedStyle* parent,
                              const Decls* anim, const Decls* over) {
    ComputedStyle* cs =
        engine_cascade(se, r->e, r->pseudo, r->ms, r->nms, parent, r->blockify, anim, over);
    if (r->base)
        cs_priv(cs)->pseudos = cs_priv(r->base)->pseudos;
    if (r->blockify)
        cs_priv(cs)->uses |= SU_BLOCKIFIED;
    return cs;
}

/**
 * Return the keyframe list of a property in an animation, appending an empty one when missing.
 * @param a (StyleAnim*)
 * @param prop (u16)
 * @param custom (Atom)
 * @return (PropKeys*)
 */
static PropKeys* keys_for(StyleAnim* a, u16 prop, Atom custom) {
    for (size_t i = 0; i < a->pk.n; i++)
        if (a->pk.p[i].prop == prop && a->pk.p[i].custom == custom)
            return &a->pk.p[i];
    if (a->pk.n == a->pk.cap) {
        size_t was = a->pk.cap;
        vec_reserve(&a->pk, a->pk.n + 1);
        memset(a->pk.p + was, 0, (a->pk.cap - was) * sizeof *a->pk.p);
    }
    PropKeys* k = &a->pk.p[a->pk.n++];
    k->prop     = prop;
    k->custom   = custom;
    k->k.n      = 0;
    return k;
}

/**
 * Add the declarations of one keyframe, computed in style `ks`, at each of its offsets.
 * @param se (StyleEngine*)
 * @param a (StyleAnim*)
 * @param ks (const ComputedStyle*)
 * @param d (const Decls*)
 * @param off (const f64*)
 * @param noff (int)
 * @param ease (const Timing*)
 * @param comp (u8)
 * @return (void)
 */
static void add_keys(StyleEngine* se, StyleAnim* a, const ComputedStyle* ks, const Decls* d,
                     const f64* off, int noff, const Timing* ease, u8 comp) {
    const Decl* x = d->d.p;
    if (a->kind == ANIM_CSS && !a->own_keys) {
        if (decls_find(d, PROP_animation_timing_function, 0) && ks->nanimations)
            ease = &ks->animations[0].tf;
        if (decls_find(d, PROP_animation_composition, 0) && ks->nanimations)
            comp = ks->animations[0].composition;
    }
    for (size_t i = 0; i < d->d.n; i++) {
        if (x[i].important || (x[i].prop >= PROP_LONGHANDS && x[i].prop != PROP_CUSTOM))
            continue;
        Atom custom = x[i].prop == PROP_CUSTOM ? x[i].custom : 0;
        int prop =
            custom ? PROP_CUSTOM : logical_to_physical(x[i].prop, ks->writing_mode, ks->direction);
        if (!custom && !animatable(prop))
            continue;
        const Val* v = val_of_style(se, ks, prop, custom, &a->ka);
        PropKeys* pk = keys_for(a, (u16)prop, custom);
        for (int o = 0; o < noff; o++) {
            Key k     = {off[o], timing_copy(ease, &a->ka), comp, v};
            size_t at = pk->k.n;
            while (at && pk->k.p[at - 1].off > k.off)
                at--;
            if (at && pk->k.p[at - 1].off == k.off && a->kind == ANIM_CSS && !a->own_keys)
                pk->k.p[at - 1] = k;
            else if (at && pk->k.p[at - 1].off == k.off && pk->k.p[at - 1].v == v)
                continue;
            else
                vec_insert(&pk->k, at, k);
        }
    }
}

/**
 * Compute an animation's keyframes per property and complete missing 0% and 100% ones.
 * @param se (StyleEngine*)
 * @param r (const AnimRec*)
 * @param a (StyleAnim*)
 * @param parent (const ComputedStyle*)
 * @return (void)
 */
static void keys_make(StyleEngine* se, const AnimRec* r, StyleAnim* a,
                      const ComputedStyle* parent) {
    keys_drop(a);
    a->ready = true;
    if (a->kind == ANIM_CSS && !a->own_keys)
        for (size_t i = 0; i < a->rule->kids.n; i++) {
            const Rule* k = a->rule->kids.p[i];
            if (k->type != RULE_KEYFRAME || !k->decls || !k->nkeys)
                continue;
            ComputedStyle* ks = cascade(se, r, parent, k->decls, NULL);
            f64 off[64];
            for (int at = 0; at < k->nkeys;) {
                int n = 0;
                for (; at < k->nkeys && n < 64; at++) {
                    const f64 key = (f64)k->keys[at];
                    const int in  = k->key_ranges ? k->key_ranges[at] : 0;
                    off[n]        = in ? clock_key(&a->read, in - 1, key) : key;
                    a->named_keys |= in > 0;
                    n += !isnan(off[n]);
                }
                if (n)
                    add_keys(se, a, ks, k->decls, off, n, &a->kf_ease, a->composite);
            }
            style_unref(ks);
        }
    else
        for (size_t i = 0; i < a->kf.n; i++) {
            const KeyDecls* k = &a->kf.p[i];
            ComputedStyle* ks = cascade(se, r, parent, k->d, NULL);
            add_keys(se, a, ks, k->d, &k->off, 1, &k->ease, k->comp == 3 ? a->composite : k->comp);
            style_unref(ks);
        }
    for (size_t i = 0; i < a->pk.n; i++) {
        PropKeys* pk = &a->pk.p[i];
        Timing dflt  = timing_copy(
            a->kind == ANIM_CSS && !a->own_keys ? &a->kf_ease : &(Timing){.v = {0, 0, 1, 1}},
            &a->ka);
        if (pk->k.p[0].off > 0)
            vec_insert(&pk->k, 0, (Key){0, dflt, 0, NULL});
        if (vec_last(&pk->k).off < 1)
            vec_push(&pk->k, (Key){1, dflt, 0, NULL});
    }
}

typedef struct Slot {
    u16 prop;
    Atom custom;
    const Val* v;
    bool over;
} Slot;

typedef struct Stack {
    VEC(Slot) s;
    u16 at[PROP_LONGHANDS];
} Stack;

/**
 * Find the value a property has in the effect stack so far; NULL when nothing animates it.
 * @param st (Stack*)
 * @param prop (u16)
 * @param custom (Atom)
 * @return (Slot*)
 */
static Slot* slot_of(Stack* st, u16 prop, Atom custom) {
    if (!custom)
        return st->at[prop] ? &st->s.p[st->at[prop] - 1] : NULL;
    for (size_t i = 0; i < st->s.n; i++)
        if (st->s.p[i].custom == custom)
            return &st->s.p[i];
    return NULL;
}

/**
 * Store the value of a property in the effect stack, replacing an earlier one.
 * @param st (Stack*)
 * @param prop (u16)
 * @param custom (Atom)
 * @param v (const Val*)
 * @param over (bool)
 * @return (void)
 */
static void slot_set(Stack* st, u16 prop, Atom custom, const Val* v, bool over) {
    Slot* s = slot_of(st, prop, custom);
    if (s) {
        s->v    = v;
        s->over = over;
        return;
    }
    vec_push(&st->s, (Slot){prop, custom, v, over});
    if (!custom)
        st->at[prop] = (u16)st->s.n;
}

/**
 * Return the unanimated value of a property, cached in the record until its base changes.
 * @param se (StyleEngine*)
 * @param r (AnimRec*)
 * @param prop (u16)
 * @param custom (Atom)
 * @return (const Val*)
 */
static const Val* base_value(StyleEngine* se, AnimRec* r, u16 prop, Atom custom) {
    for (size_t i = 0; i < r->bv.v.n; i++)
        if (r->bv.v.p[i].prop == prop && r->bv.v.p[i].custom == custom)
            return r->bv.v.p[i].v;
    const Val* v = val_of_style(se, r->base, prop, custom, &r->va);
    vec_push(&r->bv.v, (struct BaseVal){prop, custom, v});
    return v;
}

/**
 * Return a keyframe's value over the underlying one by its composite operation; may be NULL.
 * @param prop (int)
 * @param k (const Key*)
 * @param under (const Val*)
 * @param a (Arena*)
 * @return (const Val*)
 */
static const Val* keyed(int prop, const Key* k, const Val* under, Arena* a) {
    if (!k->v)
        return under;
    if (!k->comp || !under)
        return k->v;
    const Val* v = val_mix(prop, under, k->v, k->comp == 1 ? MIX_ADD : MIX_ACCUM, 1, a);
    return v ? v : k->v;
}

/**
 * iterationComposite: accumulate. v with the end of the animation piled on it once for every
 * iteration already done.
 * @param pk (const PropKeys*)
 * @param v (const Val*)
 * @param under (const Val*)
 * @param times (f64)
 * @param a (Arena*)
 * @return (const Val*)
 */
static const Val* piled(const PropKeys* pk, const Val* v, const Val* under, f64 times, Arena* a) {
    const Val* step = times > 0 ? keyed(pk->prop, &pk->k.p[pk->k.n - 1], under, a) : NULL;
    for (u64 n = (u64)MIN(times, 1e9); v && step && n; n >>= 1) {
        if (n & 1) {
            const Val* x = val_mix(pk->prop, v, step, MIX_ACCUM, 1, a);
            if (!x)
                return v;
            v = x;
        }
        if (n > 1)
            step = val_mix(pk->prop, step, step, MIX_ACCUM, 1, a);
    }
    return v;
}

/**
 * Interpolate a property's keyframes at progress `t`; NULL when there is no underlying value.
 * @param pk (const PropKeys*)
 * @param t (f64)
 * @param under (const Val*)
 * @param times (f64)
 * @param a (Arena*)
 * @return (const Val*)
 */
static const Val* key_value(const PropKeys* pk, f64 t, const Val* under, f64 times, Arena* a) {
    const Key* k = pk->k.p;
    size_t n     = pk->k.n, i;
    if (n == 1)
        return piled(pk, keyed(pk->prop, &k[0], under, a), under, times, a);
    if (t < 0 && k[1].off == 0)
        return piled(pk, keyed(pk->prop, &k[0], under, a), under, times, a);
    if (t >= 1 && k[n - 2].off == 1)
        return piled(pk, keyed(pk->prop, &k[n - 1], under, a), under, times, a);
    for (i = n - 1; i > 0 && (k[i].off > t || k[i].off >= 1); i--) {
    }
    while (i + 2 < n && k[i + 1].off == k[i].off)
        i++;
    f64 span     = k[i + 1].off - k[i].off,
        p        = span > 0 ? timing_at(&k[i].ease, (t - k[i].off) / span, false) : 1;
    const Val *x = piled(pk, keyed(pk->prop, &k[i], under, a), under, times, a),
              *y = piled(pk, keyed(pk->prop, &k[i + 1], under, a), under, times, a);
    return x && y ? val_tween(pk->prop, x, y, p, a) : p < 0.5 ? x : y;
}

/**
 * Interpolate a transition at `progress`, flipping at 50% when an end has no value.
 * @param a (const StyleAnim*)
 * @param progress (f64)
 * @param ar (Arena*)
 * @return (const Val*)
 */
static const Val* trans_value(const StyleAnim* a, f64 progress, Arena* ar) {
    if (!a->from || !a->to)
        return progress < 0.5 ? a->from : a->to;
    return val_tween(a->custom ? PROP_CUSTOM : a->prop, a->from, a->to, progress, ar);
}

/**
 * Style with the effects of r's animations at the current time.
 * @param se (StyleEngine*)
 * @param r (AnimRec*)
 * @param parent (const ComputedStyle*)
 * @param transitions (bool)
 * @return (ComputedStyle*)
 */
static ComputedStyle* compose(StyleEngine* se, AnimRec* r, const ComputedStyle* parent,
                              bool transitions) {
    static Stack st;
    Arena* ar = &se->anim_tmp;
    st.s.n    = 0;
    memset(st.at, 0, sizeof st.at);
    for (size_t i = 0; i < r->a.n; i++) {
        StyleAnim* a    = r->a.p[i];
        const bool over = cls(a) == ANIM_TRANSITION;
        if (over && !transitions)
            continue;
        Calc c   = calc(a);
        a->shown = c.progress;
        if (isnan(c.progress) || a->bare)
            continue;
        if (a->kind == ANIM_TRANSITION && !a->own_keys) {
            slot_set(&st, a->prop, a->custom, trans_value(a, c.progress, ar), over);
            continue;
        }
        if (a->cont_gen != se->cont_gen) {
            a->cont_gen = se->cont_gen;
            a->ready    = false;
        }
        if (!a->ready)
            keys_make(se, r, a, parent);
        for (size_t k = 0; k < a->pk.n; k++) {
            const PropKeys* pk = &a->pk.p[k];
            const Slot* s      = slot_of(&st, pk->prop, pk->custom);
            const Val* v =
                key_value(pk, c.progress, s ? s->v : base_value(se, r, pk->prop, pk->custom),
                          a->piles && c.iter > 0 ? c.iter : 0, ar);
            slot_set(&st, pk->prop, pk->custom, v, over);
        }
    }
    Decls anim = {0}, over = {0};
    u8 hint = 0;
    for (size_t i = 0; i < st.s.n; i++) {
        const Slot* s = &st.s.p[i];
        const Val* v  = val_for_cascade(s->prop, s->custom, s->v, ar);
        if (!v)
            continue;
        Decls* d = s->over ? &over : &anim;
        vec_push(&d->d,
                 (Decl){.prop = s->custom ? PROP_CUSTOM : s->prop, .custom = s->custom, .v = v});
        if (s->prop == PROP_opacity || s->prop == PROP_filter || s->prop == PROP_backdrop_filter)
            hint |= 1 | 16;
        else if (s->prop == PROP_transform || s->prop == PROP_translate || s->prop == PROP_rotate ||
                 s->prop == PROP_scale)
            hint |= 1;
    }
    ComputedStyle* cs = cascade(se, r, parent, anim.d.n ? &anim : NULL, over.d.n ? &over : NULL);
    cs->will_change |= hint;
    vec_free(&anim.d);
    vec_free(&over.d);
    return cs;
}

static bool play(StyleAnim* a, const char** exc);
static bool pause(StyleAnim* a, const char** exc);

/**
 * Report whether animation-name names at least one animation.
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool names_any(const ComputedStyle* cs) {
    for (int i = 0; i < cs->nanimations; i++)
        if (cs->animations[i].name)
            return true;
    return false;
}

/**
 * Take the CSS animations of an element out of its record, last first, along with those to which
 * script gave another target.
 * @param se (StyleEngine*)
 * @param r (AnimRec*)
 * @param old (AnimVec*)
 * @return (void)
 */
static void take_css_animations(StyleEngine* se, AnimRec* r, AnimVec* old) {
    for (size_t i = r->a.n; i-- > 0;)
        if (cls(r->a.p[i]) == ANIM_CSS && !strays(r->a.p[i])) {
            vec_push(old, r->a.p[i]);
            vec_remove(&r->a, i);
        }
    for (size_t i = se->anims.n; se->strays && i-- > 0;) {
        StyleAnim* a = se->anims.p[i];
        if (cls(a) != ANIM_CSS || !strays(a) || a->owner != r->e || a->opseudo != r->pseudo)
            continue;
        a->refs++;
        if (a->rec)
            detach(a);
        size_t at = 0;
        while (at < old->n && old->p[at]->order > a->order)
            at++;
        vec_insert(old, at, a);
    }
}

/**
 * Set the timing of a CSS animation from its item in the style, except what script has set.
 * @param a (StyleAnim*)
 * @param x (const Animation*)
 * @return (void)
 */
static void css_timing(StyleAnim* a, const Animation* x) {
    const u8 own = a->own_timing;
    if (!(own & 1))
        a->t.delay = (f64)x->delay;
    if (!(own & 2))
        a->t.iters = x->iters < 0 ? INFINITY : (f64)x->iters;
    if (!(own & 4))
        a->t.dur = (f64)x->dur;
    if (!(own & 8))
        a->t.fill = x->fill;
    if (!(own & 16))
        a->t.dir = x->dir;
    if (!a->own_comp)
        a->composite = x->composition;
    arena_free(&a->ea);
    a->kf_ease = timing_copy(&x->tf, &a->ea);
}

/**
 * Give a CSS animation what its item in the style says that drives it.
 * @param se (StyleEngine*)
 * @param r (const AnimRec*)
 * @param a (StyleAnim*) its timing is set
 * @param i (int) the number of the item
 * @return (void)
 */
static void css_clock(StyleEngine* se, const AnimRec* r, StyleAnim* a, int i) {
    const bool was        = a->clock.kind != CLOCK_TIME;
    const ScrollClock old = a->clock, now = clock_of(r->base, i, &a->ea);
    a->clock      = old.own ? old : now;
    a->clock.from = a->range[0].n ? old.from : now.from;
    a->clock.to   = a->range[1].n ? old.to : now.to;
    const bool is = a->clock.kind != CLOCK_TIME;
    if (is != was) {
        const bool stands = a->css_paused;
        a->start          = is ? 0 : NAN;
        a->hold           = is ? NAN : 0;
        a->pend           = stands ? PEND_PAUSE : is ? PEND_NONE : PEND_PLAY;
        a->read.at        = NAN;
    }
    if (!is)
        return;
    se->clocked = true;
    if (a->t.dur <= 0 && !(a->own_timing & 4)) {
        a->t.dur   = a->t.iters > 0 && isfinite(a->t.iters) ? 1 / a->t.iters : 1;
        a->t.delay = 0;
    }
    look(se, a);
}

/**
 * Create the animation for an item of the style, or update the one it had before.
 * @param se (StyleEngine*)
 * @param r (AnimRec*)
 * @param a (StyleAnim*)
 * @param x (const Animation*)
 * @param rule (const Rule*)
 * @return (StyleAnim*)
 */
static StyleAnim* css_animation(StyleEngine* se, AnimRec* r, StyleAnim* a, const Animation* x,
                                const Rule* rule) {
    bool fresh = !a;
    if (fresh) {
        a             = anim_new(se, r->e, r->pseudo, ANIM_CSS);
        a->name       = x->name;
        a->hold       = 0;
        a->pend       = x->paused ? PEND_PAUSE : PEND_PLAY;
        a->css_paused = x->paused;
    }
    if (a->rule != rule) {
        if (a->sheet)
            sheet_unref(a->sheet);
        a->rule = (Rule*)(uintptr_t)rule;
        sheet_ref(a->sheet = rule->sheet);
        a->ready = false;
    }
    a->order = (u32)(x - r->base->animations);
    css_timing(a, x);
    css_clock(se, r, a, (int)a->order);
    if (!fresh && a->css_paused != x->paused) {
        a->css_paused = x->paused;
        if (!a->own_play) {
            if (x->paused)
                pause(a, NULL);
            else
                play(a, NULL);
        }
    }
    return a;
}

/**
 * Match an element's CSS animations to animation-name: create, update or cancel them.
 * @param se (StyleEngine*)
 * @param r (AnimRec*)
 * @return (void)
 */
static void css_animations(StyleEngine* se, AnimRec* r) {
    const ComputedStyle* cs = r->base;
    AnimVec old             = {0};
    take_css_animations(se, r, &old);
    for (int i = cs->display == DISP_NONE ? 0 : cs->nanimations; i-- > 0;) {
        const Animation* x = &cs->animations[i];
        const Rule* rule   = x->name ? engine_keyframes(se, r->e, x->name) : NULL;
        if (!rule)
            continue;
        StyleAnim* a = NULL;
        for (size_t k = 0; k < old.n && !a; k++)
            if (old.p[k]->name == x->name) {
                a = old.p[k];
                vec_remove(&old, k);
            }
        a = css_animation(se, r, a, x, rule);
        if (a->e == r->e && a->pseudo == r->pseudo)
            attach(r, a);
        else if (a->e) {
            AnimRec* o = rec_get(se, a->e, a->pseudo);
            attach(o, a);
            touch(se, o);
        } else
            style_anim_unref(a);
    }
    for (size_t i = old.n; i-- > 0;) {
        cancelled(old.p[i]);
        loosen(old.p[i]);
        old.p[i]->rec = NULL;
        keys_drop(old.p[i]);
        style_anim_unref(old.p[i]);
    }
    vec_free(&old);
}

/**
 * Report whether a transition's combined duration (duration plus delay) is over zero.
 * @param t (const Transition*)
 * @return (bool)
 */
static bool lasting(const Transition* t) { return MAX(t->dur, 0) + t->delay > 0; }

/**
 * Report whether a style has any transition with a positive combined duration.
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool moves_any(const ComputedStyle* cs) {
    for (int i = 0; i < cs->ntransitions; i++)
        if (lasting(&cs->transitions[i]))
            return true;
    return false;
}

/**
 * Find the running transition of a property in a record; NULL when there is none.
 * @param r (const AnimRec*)
 * @param prop (u16)
 * @param custom (Atom)
 * @return (StyleAnim*)
 */
static StyleAnim* trans_find(const AnimRec* r, u16 prop, Atom custom) {
    for (size_t i = 0; i < r->a.n && cls(r->a.p[i]) == ANIM_TRANSITION; i++)
        if (r->a.p[i]->prop == prop && r->a.p[i]->custom == custom)
            return r->a.p[i];
    return NULL;
}

/**
 * Report whether a transition's two ends can be interpolated rather than flipped.
 * @param t (const StyleAnim*)
 * @return (bool)
 */
static bool combines(const StyleAnim* t) {
    Arena tmp = {0};
    bool ok   = t->from && t->to &&
              val_mix(t->custom ? PROP_CUSTOM : t->prop, t->from, t->to, MIX_LERP, 0.5, &tmp);
    arena_free(&tmp);
    return ok;
}

/**
 * Takes the place of `run`, a transition of the same property, if there is one.
 * @param se (StyleEngine*)
 * @param r (AnimRec*)
 * @param t (const Transition*)
 * @param prop (u16)
 * @param custom (Atom)
 * @param before (const ComputedStyle*)
 * @param after (const ComputedStyle*)
 * @param run (StyleAnim*)
 * @return (void)
 */
static void trans_start(StyleEngine* se, AnimRec* r, const Transition* t, u16 prop, Atom custom,
                        const ComputedStyle* before, const ComputedStyle* after, StyleAnim* run) {
    StyleAnim* a = anim_new(se, r->e, r->pseudo, ANIM_TRANSITION);
    a->prop      = custom ? 0 : prop;
    a->custom    = custom;
    a->order     = se->trans_gen;
    a->to        = val_of_style(se, after, prop, custom, &a->a);
    a->factor    = 1;
    f64 dur = MAX((f64)t->dur, 0), delay = (f64)t->delay;
    if (run) {
        Calc c  = calc(run);
        f64 out = isnan(c.progress) ? 0 : c.progress;
        a->from = run->own_keys ? val_of_style(se, before, prop, custom, &a->a)
                                : val_clone(se, prop, custom, trans_value(run, out, &a->a), &a->a);
        if (val_same(run->back, a->to)) {
            a->factor = CLAMP(fabs(out * run->factor + (1 - run->factor)), 0, 1);
            a->back   = val_clone(se, prop, custom, run->to, &a->a);
            dur *= a->factor;
            if (delay < 0)
                delay *= a->factor;
        } else
            a->back = a->from;
    } else
        a->back = a->from = val_of_style(se, before, prop, custom, &a->a);
    bool ok = !val_same(a->from, a->to) && lasting(t) && (t->discrete || combines(a));
    if (ok) {
        a->dur   = t->dur;
        a->delay = t->delay;
        a->ease  = timing_copy(&t->tf, &a->a);
        a->t =
            (AnimTiming){.delay = delay, .dur = dur, .iters = 1, .fill = 2, .easing = S("linear")};
        a->hold = 0;
        a->pend = PEND_PLAY;
    }
    if (run) {
        cancelled(run);
        loosen(run);
        detach(run);
    }
    if (!ok) {
        style_anim_unref(a);
        return;
    }
    attach(r, a);
    Calc c = calc(a);
    say(a, "transitionrun", base_elapsed(a, &c));
}

/**
 * Start, reverse, keep or end one property's transition after a style change (CSS Transitions 1).
 * @param se (StyleEngine*)
 * @param r (AnimRec*)
 * @param t (const Transition*)
 * @param prop (u16)
 * @param custom (Atom)
 * @param before (const ComputedStyle*)
 * @param after (const ComputedStyle*)
 * @param parent (const ComputedStyle*)
 * @param moves (bool)
 * @return (void)
 */
static void consider(StyleEngine* se, AnimRec* r, const Transition* t, u16 prop, Atom custom,
                     const ComputedStyle* before, const ComputedStyle* after,
                     const ComputedStyle* parent, bool moves) {
    StyleAnim* run = trans_find(r, custom ? 0 : prop, custom);
    if (run) {
        Calc c = calc(run);
        if (c.phase == PH_AFTER) {
            events_for(run, &c);
            Arena tmp       = {0};
            const bool same = val_same(run->to, val_of_style(se, after, prop, custom, &tmp));
            arena_free(&tmp);
            if (same)
                return;
            loosen(run);
            detach(run);
            run = NULL;
        }
    }
    if (run) {
        Arena tmp     = {0};
        const Val* to = val_of_style(se, after, prop, custom, &tmp);
        bool same     = val_same(run->to, to);
        arena_free(&tmp);
        if (!same)
            trans_start(se, r, t, prop, custom, before, after, run);
        return;
    }
    if (!lasting(t) || se->still)
        return;
    if (!custom) {
        if (style_prop_eq(before, after, prop))
            return;
        if (moves && parent && css_props[prop].flags & PI_INHERITED &&
            style_prop_eq(after, parent, prop))
            return;
    }
    trans_start(se, r, t, prop, custom, before, after, NULL);
}

/**
 * Append the names in a variable set and its bases to a list without duplicates, at most 256.
 * @param s (const VarSet*)
 * @param list (Atom**)
 * @param n (size_t*)
 * @param cap (size_t*)
 * @return (void)
 */
static void custom_names(const VarSet* s, Atom** list, size_t* n, size_t* cap) {
    for (; s; s = s->base)
        for (u32 i = 0; i < s->cap; i++) {
            Atom a   = s->ents[i].name;
            bool dup = !a;
            for (size_t k = 0; k < *n && !dup; k++)
                dup = (*list)[k] == a;
            if (dup || *n >= 256)
                continue;
            if (*n == *cap) {
                *cap  = MAX(16, *cap * 2);
                *list = xreallocarray(*list, *cap, sizeof(Atom));
            }
            (*list)[(*n)++] = a;
        }
}

/**
 * Report whether a custom property has the same text, or is missing, in both styles.
 * @param se (StyleEngine*)
 * @param a (const ComputedStyle*)
 * @param b (const ComputedStyle*)
 * @param name (Atom)
 * @return (bool)
 */
static bool var_same(StyleEngine* se, const ComputedStyle* a, const ComputedStyle* b, Atom name) {
    Str x = {0}, y = {0};
    bool p = style_var(se, a, atom_str(name), &x), q = style_var(se, b, atom_str(name), &y);
    return p == q && str_eq(x, y);
}

/**
 * Find the item of transition-property that applies to each longhand: the last that names it.
 * Returns the last `all`, or -1.
 * @param cs (const ComputedStyle*)
 * @param which (i16[PROP_FIRST_LOGICAL])
 * @return (int)
 */
static int transition_items(const ComputedStyle* cs, i16 which[PROP_FIRST_LOGICAL]) {
    int all = -1;
    memset(which, -1, PROP_FIRST_LOGICAL * sizeof *which);
    for (int i = 0; i < cs->ntransitions; i++) {
        const Transition* t = &cs->transitions[i];
        if (t->prop == 0xFFFF || t->prop == PROP_all) {
            all = i;
            for (int p = 0; p < PROP_FIRST_LOGICAL; p++)
                which[p] = (i16)i;
            continue;
        }
        if (t->prop == 0xFFFE)
            continue;
        const u16 one[1] = {t->prop}, *l = one;
        int n = prop_is_shorthand(t->prop) ? shorthand_longhands(t->prop, &l) : 1;
        for (int k = 0; k < n; k++) {
            int p = logical_to_physical(l[k], cs->writing_mode, cs->direction);
            if (p < PROP_FIRST_LOGICAL)
                which[p] = (i16)i;
        }
    }
    return all;
}

/**
 * Cancel running transitions that the style no longer asks for; note the properties of the rest.
 * @param r (AnimRec*)
 * @param cs (const ComputedStyle*)
 * @param which (const i16*)
 * @param all (int)
 * @param look (u64*)
 * @return (void)
 */
static void drop_transitions(AnimRec* r, const ComputedStyle* cs, const i16* which, int all,
                             u64* look) {
    if (!r->a.n || cls(r->a.p[0]) != ANIM_TRANSITION)
        return;
    for (size_t i = r->a.n; i-- > 0;) {
        StyleAnim* a = r->a.p[i];
        if (cls(a) != ANIM_TRANSITION)
            continue;
        bool keep = !a->custom ? which[a->prop] >= 0 : all >= 0;
        for (int k = 0; k < cs->ntransitions && !keep; k++)
            keep = a->custom && cs->transitions[k].custom == a->custom;
        if (!keep) {
            cancelled(a);
            loosen(a);
            detach(a);
        } else if (!a->custom)
            look[a->prop / 64] |= 1ull << (a->prop % 64);
    }
}

/**
 * Update the transitions of custom properties: those named, and with `all` those that differ.
 * @param se (StyleEngine*)
 * @param r (AnimRec*)
 * @param before (const ComputedStyle*)
 * @param after (const ComputedStyle*)
 * @param parent (const ComputedStyle*)
 * @param moves (bool)
 * @param all (int)
 * @return (void)
 */
static void custom_transitions(StyleEngine* se, AnimRec* r, const ComputedStyle* before,
                               const ComputedStyle* after, const ComputedStyle* parent, bool moves,
                               int all) {
    Atom* names = NULL;
    size_t n = 0, cap = 0;
    if (all >= 0 && !varset_eq(cs_priv(before)->vars, cs_priv(after)->vars)) {
        custom_names(cs_priv(after)->vars, &names, &n, &cap);
        custom_names(cs_priv(before)->vars, &names, &n, &cap);
    }
    for (int i = 0; i < after->ntransitions; i++)
        if (after->transitions[i].custom &&
            str_starts(atom_str(after->transitions[i].custom), S("--"))) {
            Atom a   = after->transitions[i].custom;
            bool dup = false;
            for (size_t k = 0; k < n; k++)
                dup |= names[k] == a;
            if (dup)
                continue;
            if (n == cap) {
                cap   = MAX(16, cap * 2);
                names = xreallocarray(names, cap, sizeof(Atom));
            }
            names[n++] = a;
        }
    for (size_t k = 0; k < n; k++) {
        int by = all;
        for (int i = 0; i < after->ntransitions; i++)
            if (after->transitions[i].custom == names[k] || (i > by && i == all))
                by = i;
        if (by < 0 || (!trans_find(r, 0, names[k]) && var_same(se, before, after, names[k])))
            continue;
        const PropReg* reg = engine_registered(se, names[k]);
        if (moves && parent && (!reg || reg->inherits) && var_same(se, after, parent, names[k]))
            continue;
        consider(se, r, &after->transitions[by], PROP_CUSTOM, names[k], before, after, parent,
                 moves);
    }
    free(names);
}

/**
 * Update all transitions of an element for a change from style `before` to `after`.
 * @param se (StyleEngine*)
 * @param r (AnimRec*)
 * @param before (const ComputedStyle*)
 * @param after (const ComputedStyle*)
 * @param parent (const ComputedStyle*)
 * @param moves (bool)
 * @return (void)
 */
static void transitions(StyleEngine* se, AnimRec* r, const ComputedStyle* before,
                        const ComputedStyle* after, const ComputedStyle* parent, bool moves) {
    static i16 which[PROP_FIRST_LOGICAL];
    u64 look[(PROP_FIRST_LOGICAL + 63) / 64] = {0};
    const int all                            = transition_items(after, which);
    se->trans_gen                            = ++se->anim_seq;
    drop_transitions(r, after, which, all, look);
    style_changed(before, after, look);
    for (size_t w = 0; after->ntransitions && w < ARRAY_LEN(look); w++)
        for (u64 m = look[w]; m; m &= m - 1) {
            int p = (int)(w * 64) + __builtin_ctzll(m);
            if (which[p] >= 0 && animatable(p))
                consider(se, r, &after->transitions[which[p]], (u16)p, 0, before, after, parent,
                         moves);
        }
    custom_transitions(se, r, before, after, parent, moves, all);
}

/**
 * Report whether any style sheet in use has an @starting-style rule.
 * @param se (const StyleEngine*)
 * @return (bool)
 */
static bool starting_rules(const StyleEngine* se) {
    for (size_t i = 0; i < se->indexes.n; i++)
        if (se->indexes.p[i]->has_starting)
            return true;
    return false;
}

/**
 * The style an element that was not there a moment ago is taken to come from. NULL without
 * @starting-style.
 * @param se (StyleEngine*)
 * @param r (const AnimRec*)
 * @param parent (const ComputedStyle*)
 * @return (ComputedStyle*)
 */
static ComputedStyle* starting_style(StyleEngine* se, const AnimRec* r,
                                     const ComputedStyle* parent) {
    VEC(Match) keep = {0}, ms = {0};
    memcpy(&keep, &se->m, sizeof keep);
    memset(&se->m, 0, sizeof se->m);
    engine_match(se, r->e, (u8)(r->pseudo + 1), true, NULL);
    for (size_t i = 0; i < r->nms; i++)
        vec_push(&ms, r->ms[i]);
    size_t was = ms.n;
    for (size_t i = 0; i < se->m.n; i++) {
        if (se->m.p[i].k1 >> 57 != (u64)(r->pseudo + 1))
            continue;
        size_t at = ms.n;
        while (at && match_before(&se->m.p[i], &ms.p[at - 1]))
            at--;
        vec_insert(&ms, at, se->m.p[i]);
    }
    vec_free(&se->m);
    memcpy(&se->m, &keep, sizeof keep);
    ComputedStyle* cs = ms.n > was ? engine_cascade(se, r->e, r->pseudo, ms.p, ms.n, parent,
                                                    r->blockify, NULL, NULL)
                                   : NULL;
    vec_free(&ms);
    return cs;
}

/**
 * Note an element that a transition of `overlay` keeps in the top layer, or does no longer.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param pseudo (int)
 * @return (void)
 */
static void note_leaving(StyleEngine* se, Element* e, int pseudo) {
    if (pseudo < 0 && !(e->state & EL_LEAVING) == anim_stays_on_top(se, e))
        vec_push(&se->leaving, e);
}

/**
 * Tell whether a transition keeps an element in the top layer that has been taken out of it.
 * @param se (const StyleEngine*)
 * @param e (const Element*)
 * @return (bool)
 */
bool anim_stays_on_top(const StyleEngine* se, const Element* e) {
    const AnimRec* r = e->state & EL_TOP_LAYER ? NULL : rec_find(se, e, -1);
    return r && trans_find(r, PROP_overlay, 0);
}

/**
 * Report whether a record has a transition, or with false any other kind of animation.
 * @param r (const AnimRec*)
 * @param transitions (bool)
 * @return (bool)
 */
static bool has_kind(const AnimRec* r, bool transitions) {
    for (size_t i = 0; i < r->a.n; i++)
        if ((cls(r->a.p[i]) == ANIM_TRANSITION) == transitions)
            return true;
    return false;
}

/**
 * Cancel all transitions of an element that is not shown any more.
 * @param r (AnimRec*)
 * @return (void)
 */
static void cancel_transitions(AnimRec* r) {
    for (size_t i = r->a.n; i-- > 0;)
        if (cls(r->a.p[i]) == ANIM_TRANSITION) {
            cancelled(r->a.p[i]);
            loosen(r->a.p[i]);
            detach(r->a.p[i]);
        }
}

/**
 * Return the style that new transitions start from when the last animation has ended since `old`
 * was made. With others still running nothing is known: the declarations may have been edited in
 * place.
 * @param r (const AnimRec*) or NULL
 * @param old (ComputedStyle*) or NULL
 * @return (ComputedStyle*) old where that is as good
 */
static ComputedStyle* moved_on(const AnimRec* r, ComputedStyle* old) {
    return old && r && r->tick && r->base && !r->a.n ? r->base : old;
}

/**
 * Apply animations to a new base style; takes over `base` and returns the style to use.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param pseudo (int)
 * @param old (ComputedStyle*)
 * @param base (ComputedStyle*)
 * @param parent (ComputedStyle*)
 * @param blockify (bool)
 * @param ms (const Match*)
 * @param n (size_t)
 * @param why (Why)
 * @param parent_moves (bool)
 * @return (ComputedStyle*)
 */
ComputedStyle* anim_restyle(StyleEngine* se, Element* e, int pseudo, ComputedStyle* old,
                            ComputedStyle* base, ComputedStyle* parent, bool blockify,
                            const Match* ms, size_t n, Why why, bool parent_moves) {
    AnimRec* r  = rec_find(se, e, pseudo);
    bool enters = (!old || old->display == DISP_NONE) && base->display != DISP_NONE;
    bool start  = why == WHY_CHANGE && enters && moves_any(base) && starting_rules(se),
         trans  = why == WHY_CHANGE && old && old != base && !enters && moves_any(base);
    if (!r && !names_any(base) && !start && !trans) {
        note_leaving(se, e, pseudo);
        return base;
    }
    ComputedStyle* now = moved_on(r, old);
    if (now)
        style_ref(now);
    if (!r)
        r = rec_get(se, e, pseudo);
    if (r->base != base) {
        base_forget(r);
        style_unref(r->base);
        style_ref(base);
        r->base = base;
    }
    r->ms = xreallocarray(r->ms, MAX(n, 1), sizeof *r->ms);
    if (n)
        memcpy(r->ms, ms, n * sizeof *ms);
    r->nms      = n;
    r->gen      = se->match_gen;
    r->blockify = blockify;
    r->tick     = false;
    if (why == WHY_CHANGE && (names_any(base) || has_kind(r, false)))
        css_animations(se, r);
    ComputedStyle* after = base;
    if (has_kind(r, false)) {
        after = compose(se, r, parent, false);
        style_unref(base);
    }
    if (why == WHY_CHANGE) {
        ComputedStyle* before = start ? starting_style(se, r, parent) : now;
        if (before && (start ? before->display != DISP_NONE : !enters))
            transitions(se, r, before, after, parent, parent_moves);
        if (start)
            style_unref(before);
        if (after->display == DISP_NONE && !trans_find(r, PROP_display, 0))
            cancel_transitions(r);
    }
    if (has_kind(r, true)) {
        style_unref(after);
        after = compose(se, r, parent, true);
    }
    style_unref(now);
    note_leaving(se, e, pseudo);
    if (!r->a.n)
        rec_free(se, r);
    return after;
}

/**
 * Recompose the animated style without matching; NULL when the element needs a full restyle.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param pseudo (int)
 * @param parent (ComputedStyle*)
 * @param blockify (bool)
 * @return (ComputedStyle*)
 */
ComputedStyle* anim_frame(StyleEngine* se, Element* e, int pseudo, ComputedStyle* parent,
                          bool blockify) {
    AnimRec* r = rec_find(se, e, pseudo);
    if (!r || !r->base || r->gen != se->match_gen || r->blockify != blockify)
        return NULL;
    r->tick = false;
    note_leaving(se, e, pseudo);
    if (r->a.n)
        return compose(se, r, parent, true);
    ComputedStyle* cs = r->base;
    style_ref(cs);
    rec_free(se, r);
    return cs;
}

/**
 * Report whether an element's style moves in this frame; pseudo -2 asks for all its boxes.
 * @param se (StyleEngine*)
 * @param e (const Element*)
 * @param pseudo (int)
 * @return (bool)
 */
bool anim_ticking(StyleEngine* se, const Element* e, int pseudo) {
    if (!se->ticking)
        return false;
    if (pseudo > -2) {
        const AnimRec* r = rec_find(se, e, pseudo);
        return r && r->tick;
    }
    for (int p = -1; p < 4; p++)
        if (anim_ticking(se, e, p))
            return true;
    return false;
}

/**
 * Report whether any animation or transition is in effect on the element itself.
 * @param se (StyleEngine*)
 * @param e (const Element*)
 * @return (bool)
 */
bool anim_moving(StyleEngine* se, const Element* e) {
    const AnimRec* r = rec_find(se, e, -1);
    return r && r->a.n;
}

/**
 * Cancel the CSS animations of a box that is no longer rendered; pseudo -2 means all boxes.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param pseudo (int)
 * @return (void)
 */
void anim_unrendered(StyleEngine* se, Element* e, int pseudo) {
    for (size_t i = se->anims.n; se->strays && i-- > 0;) {
        StyleAnim* a = se->anims.p[i];
        if (!strays(a) || a->owner != e || (pseudo > -2 && a->opseudo != pseudo))
            continue;
        AnimRec* r = a->rec;
        a->refs++;
        cancelled(a);
        loosen(a);
        if (r) {
            detach(a);
            touch(se, r);
        }
        style_anim_unref(a);
    }
    if (pseudo < 0 && e->state & EL_LEAVING)
        vec_push(&se->leaving, e);
    for (int p = pseudo == -2 ? -1 : pseudo; p < (pseudo == -2 ? 4 : pseudo + 1); p++) {
        AnimRec* r = rec_find(se, e, p);
        if (!r)
            continue;
        for (size_t i = r->a.n; i-- > 0;)
            if (cls(r->a.p[i]) != ANIM_SCRIPT && !strays(r->a.p[i])) {
                cancelled(r->a.p[i]);
                loosen(r->a.p[i]);
                detach(r->a.p[i]);
            }
        rec_unstyle(r);
        if (!r->a.n)
            rec_free(se, r);
    }
}

/**
 * Clear every reference to an element that is about to be freed, detaching its animations.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @return (void)
 */
void anim_forget(StyleEngine* se, Element* e) {
    if (!se->anims.n && !se->recs.n)
        return;
    for (int p = -1; p < 4; p++) {
        AnimRec* r = rec_find(se, e, p);
        if (!r)
            continue;
        while (r->a.n)
            detach(vec_last(&r->a));
        rec_free(se, r);
    }
    for (size_t i = 0; i < se->anims.n; i++) {
        StyleAnim* a = se->anims.p[i];
        if (a->e == e)
            a->e = NULL;
        if (a->clock.of == e)
            a->clock.of = NULL;
        if (a->owner == e) {
            loosen(a);
            a->owner = NULL;
        }
    }
    for (size_t i = se->event_at; i < se->events.n; i++)
        if (se->events.p[i].target == e)
            se->events.p[i].target = NULL;
}

/**
 * Free all animation state of an engine; animations script still holds become inert.
 * @param se (StyleEngine*)
 * @return (void)
 */
void anim_free(StyleEngine* se) {
    while (se->recs.n) {
        AnimRec* r = vec_last(&se->recs);
        while (r->a.n)
            detach(vec_last(&r->a));
        rec_free(se, r);
    }
    for (size_t i = se->event_at; i < se->events.n; i++)
        style_anim_unref(se->events.p[i].anim);
    for (size_t i = 0; i < se->anims.n; i++) {
        se->anims.p[i]->e = se->anims.p[i]->owner = NULL;
        se->anims.p[i]->se                        = NULL;
    }
    vec_free(&se->events);
    vec_free(&se->anims);
    vec_free(&se->recs);
    free(se->rec_slots);
    arena_free(&se->anim_tmp);
}

/**
 * Return the time of the last tick in seconds, the current time of the document timeline.
 * @param se (const StyleEngine*)
 * @return (f64)
 */
f64 style_now(const StyleEngine* se) { return se->now; }

/**
 * Set the script-side object of an animation; the engine only stores the pointer.
 * @param a (StyleAnim*)
 * @param user (void*)
 * @return (void)
 */
void style_anim_set_user(StyleAnim* a, void* user) { a->user = user; }

/**
 * Return the pointer set by style_anim_set_user(), or NULL.
 * @param a (const StyleAnim*)
 * @return (void*)
 */
void* style_anim_user(const StyleAnim* a) { return a->user; }

/**
 * Report whether the animation is attached to an element and takes part in its style.
 * @param a (const StyleAnim*)
 * @return (bool)
 */
bool style_anim_in_effect(const StyleAnim* a) { return a->rec != NULL; }

/**
 * Store the DOM exception name when the caller wants one, and return false.
 * @param exc (const char**)
 * @param name (const char*)
 * @return (bool)
 */
static bool refuse(const char** exc, const char* name) {
    if (exc)
        *exc = name;
    return false;
}

/**
 * Join or leave the target's effect stack, and show the result.
 * @param a (StyleAnim*)
 * @return (void)
 */
static void refresh(StyleAnim* a) {
    if (a->se)
        a->se->untimed = true;
    if (!a->se || !a->e)
        return;
    Calc c    = calc(a);
    bool want = relevant(a, &c);
    if (want && !a->rec) {
        AnimRec* r = rec_get(a->se, a->e, a->pseudo);
        a->refs++;
        attach(r, a);
        if (a->e->style)
            engine_mark(&a->e->n);
        return;
    }
    AnimRec* r = a->rec;
    if (!want && r &&
        (cls(a) == ANIM_SCRIPT || (cls(a) == ANIM_TRANSITION && state_of(a) == ANIM_IDLE))) {
        loosen(a);
        detach(a);
    }
    if (r)
        touch(a->se, r);
}

/**
 * Move an animation to another element or pseudo-element (-1 for none); restyles both.
 * @param a (StyleAnim*)
 * @param e (Element*)
 * @param pseudo (int)
 * @return (void)
 */
void style_anim_set_target(StyleAnim* a, Element* e, int pseudo) {
    if (a->e == e && a->pseudo == pseudo)
        return;
    AnimRec* r = a->rec;
    if (r) {
        a->refs++;
        detach(a);
        if (a->se)
            touch(a->se, r);
    }
    a->e      = e;
    a->pseudo = pseudo;
    a->shown  = NAN;
    if (a->se && strays(a))
        a->se->strays = true;
    refresh(a);
    if (r)
        style_anim_unref(a);
}

/**
 * Set the effect's composite operation: 0 replace, 1 add, 2 accumulate.
 * @param a (StyleAnim*)
 * @param composite (u8)
 * @return (void)
 */
void style_anim_set_composite(StyleAnim* a, u8 composite) {
    a->composite = MIN(composite, 2);
    a->own_comp  = true;
    keys_drop(a);
    refresh(a);
}

/**
 * Set whether each iteration builds on the end of the previous one.
 * @param a (StyleAnim*)
 * @param on (bool)
 * @return (void)
 */
void style_anim_set_accumulates(StyleAnim* a, bool on) {
    a->piles = on;
    refresh(a);
}

/**
 * Connect the animation to the document timeline, or leave it without an active one.
 * @param a (StyleAnim*)
 * @param active (bool)
 * @return (void)
 */
void style_anim_set_timeline(StyleAnim* a, bool active) {
    if (a->still == !active)
        return;
    const Calc was = calc(a);
    if (!isnan(a->start))
        a->hold = NAN;
    a->still = !active;
    if (cls(a) != ANIM_SCRIPT && isnan(now_of(a)) && a->phase != PH_IDLE) {
        if (was.phase != PH_AFTER && was.phase != PH_IDLE)
            say(a, cls(a) == ANIM_CSS ? "animationcancel" : "transitioncancel",
                was.phase == PH_BEFORE ? 0 : was.raw);
        a->phase = PH_IDLE;
    }
    settle(a, false);
    refresh(a);
}

/**
 * Let scrolling drive an animation, or time again. Whoever plays goes on playing, and whoever is
 * paused stays where it is in proportion.
 * @param a (StyleAnim*)
 * @param d (const AnimDriver*) NULL: time
 * @return (void)
 */
void style_anim_drive(StyleAnim* a, const AnimDriver* d) {
    if (!a->se)
        return;
    const AnimPlayState was = state_of(a);
    const bool clocked      = a->clock.kind != CLOCK_TIME;
    const f64 end = clocked ? length_of(a) : calc(a).end, now = now_of(a),
              share        = end > 0 && isfinite(end) ? now / end : 0;
    const ScrollPoint from = a->clock.from, to = a->clock.to;
    arena_free(&a->da);
    a->still      = false;
    a->clock      = d ? clock_from(d, &a->da) : (ScrollClock){.own = true, .to.at.share = 1};
    a->clock.from = a->range[0].n || a->kind == ANIM_CSS ? from : a->clock.from;
    a->clock.to   = a->range[1].n || a->kind == ANIM_CSS ? to : a->clock.to;
    a->read       = (ClockReading){.at = NAN};
    a->ready      = false;
    if (!d && !clocked)
        return refresh(a);
    if (d) {
        a->se->clocked = true;
        look(a->se, a);
    }
    if (was != ANIM_IDLE) {
        const bool stands = was == ANIM_PAUSED;
        a->hold =
            !d || stands ? (isnan(share) ? 0 : share * (d ? length_of(a) : calc(a).end)) : NAN;
        a->start = !d || stands ? NAN : aligned(a);
        a->pend  = stands ? PEND_NONE : PEND_PLAY;
        a->told  = false;
    }
    refresh(a);
}

/**
 * Tell what the style lets drive an animation.
 * @param a (StyleAnim*)
 * @param out (AnimDriver*)
 * @return (bool) false: time does, or script says what
 */
bool style_anim_driver(StyleAnim* a, AnimDriver* out) {
    *out = (AnimDriver){0};
    if (!a->se || !a->clock.kind || a->clock.own)
        return false;
    clock_driver(a->se, a->e, a->pseudo, &a->clock, out);
    return true;
}

/**
 * Set where in its timeline an animation starts or ends.
 * @param a (StyleAnim*)
 * @param end (bool)
 * @param text (Str) as in CSS
 * @return (bool) false: that is no such place
 */
bool style_anim_set_range(StyleAnim* a, bool end, Str text) {
    Arena mine = {0};
    ScrollPoint p;
    const f32 em = a->e && a->e->style ? ((const ComputedStyle*)a->e->style)->font_size : 16;
    if (!clock_point(text, end, em, &mine, &p)) {
        arena_free(&mine);
        return false;
    }
    a->range[end] = arena_str(&mine, text);
    arena_free(&a->ra[end]);
    a->ra[end]                             = mine;
    *(end ? &a->clock.to : &a->clock.from) = p;
    if (a->se && a->clock.kind)
        look(a->se, a);
    refresh(a);
    return true;
}

/**
 * Return where in its timeline an animation starts or ends, as in CSS.
 * @param a (const StyleAnim*)
 * @param end (bool)
 * @return (Str)
 */
Str style_anim_range(const StyleAnim* a, bool end) {
    if (a->range[end].n)
        return a->range[end];
    const Str s = a->kind == ANIM_CSS && a->rec && a->rec->base
                      ? clock_range_text(a->rec->base, (int)a->order, end)
                      : (Str){0};
    return s.n ? s : S("normal");
}

/**
 * Give `to` what drives `from`, which time drives from then on.
 * @param to (StyleAnim*)
 * @param from (StyleAnim*)
 * @return (void)
 */
static void take_clock(StyleAnim* to, StyleAnim* from) {
    arena_free(&to->da);
    to->clock   = from->clock;
    to->read    = from->read;
    to->da      = from->da;
    from->clock = (ScrollClock){0};
    from->da    = (Arena){0};
    for (int i = 0; i < 2; i++) {
        arena_free(&to->ra[i]);
        to->ra[i]      = from->ra[i];
        to->range[i]   = from->range[i];
        from->ra[i]    = (Arena){0};
        from->range[i] = (Str){0};
    }
}

/**
 * Give `to` the timing and playback state of script animation `from`, which becomes idle.
 * @param to (StyleAnim*)
 * @param from (StyleAnim*)
 * @return (void)
 */
void style_anim_take(StyleAnim* to, StyleAnim* from) {
    if (to->kind != ANIM_SCRIPT || from->kind != ANIM_SCRIPT || !to->se || to->se != from->se)
        return;
    AnimRec* r = to->rec;
    if (r) {
        to->refs++;
        detach(to);
        touch(to->se, r);
        style_anim_unref(to);
    }
    to->start = from->start;
    to->hold  = from->hold;
    to->rate  = from->rate;
    to->pend  = from->pend;
    to->still = from->still;
    to->told  = from->told;
    to->order = from->order;
    take_clock(to, from);
    from->start = from->hold = NAN;
    from->pend               = PEND_NONE;
    from->told               = false;
    from->rate               = 1;
    refresh(from);
    settle(to, false);
    refresh(to);
}

/**
 * Run the "play an animation" steps; false with InvalidStateError when played back from infinity.
 * @param a (StyleAnim*)
 * @param exc (const char**)
 * @return (bool)
 */
static bool play(StyleAnim* a, const char** exc) {
    f64 t = now_of(a), end = calc(a).end;
    if (a->rate >= 0 && (isnan(t) || t < 0 || t >= end))
        a->hold = 0;
    else if (a->rate < 0 && (isnan(t) || t <= 0 || t > end)) {
        if (isinf(end))
            return refuse(exc, "InvalidStateError");
        a->hold = end;
    } else if (isnan(a->hold) && a->pend != PEND_PAUSE)
        return true;
    else
        a->hold = t;
    a->start = NAN;
    a->pend  = PEND_PLAY;
    a->told  = false;
    refresh(a);
    return true;
}

/**
 * Run the "pause an animation" steps; false with InvalidStateError when the end is infinite.
 * @param a (StyleAnim*)
 * @param exc (const char**)
 * @return (bool)
 */
static bool pause(StyleAnim* a, const char** exc) {
    if (state_of(a) == ANIM_PAUSED)
        return true;
    if (isnan(now_of(a))) {
        f64 end = calc(a).end;
        if (a->rate < 0 && isinf(end))
            return refuse(exc, "InvalidStateError");
        a->hold = a->rate < 0 ? end : 0;
    }
    a->pend = PEND_PAUSE;
    refresh(a);
    return true;
}

/**
 * Play for script: animation-play-state no longer applies afterwards. See play() for failure.
 * @param a (StyleAnim*)
 * @param exc (const char**)
 * @return (bool)
 */
bool style_anim_play(StyleAnim* a, const char** exc) {
    bool ok = play(a, exc);
    a->own_play |= ok;
    return ok;
}

/**
 * Pause for script: animation-play-state no longer applies afterwards. See pause().
 * @param a (StyleAnim*)
 * @param exc (const char**)
 * @return (bool)
 */
bool style_anim_pause(StyleAnim* a, const char** exc) {
    bool ok = pause(a, exc);
    a->own_play |= ok;
    return ok;
}

/**
 * Set the playback rate, keeping the current time; a rate that is not finite becomes 1.
 * @param a (StyleAnim*)
 * @param r (f64)
 * @return (void)
 */
void style_anim_set_rate(StyleAnim* a, f64 r) {
    const f64 t     = now_of(a);
    const bool back = (r < 0) != (a->rate < 0);
    a->rate         = isfinite(r) ? r : 1;
    if (a->clock.kind && a->se && isnan(a->hold) && !isnan(a->start)) {
        a->start = back ? aligned(a) : a->start;
        settle(a, true);
        refresh(a);
        return;
    }
    if (!isnan(t) && a->se)
        style_anim_set_current(a, t, NULL);
}

/**
 * Reverse the playback direction and play; false with InvalidStateError when impossible.
 * @param a (StyleAnim*)
 * @param exc (const char**)
 * @return (bool)
 */
bool style_anim_reverse(StyleAnim* a, const char** exc) {
    if (!a->se)
        return refuse(exc, "InvalidStateError");
    if (a->rate > 0 && isinf(calc(a).end) && isnan(now_of(a)))
        return refuse(exc, "InvalidStateError");
    f64 t   = now_of(a);
    a->rate = -a->rate;
    if (!isnan(t)) {
        a->hold  = t;
        a->start = NAN;
        a->pend  = PEND_PLAY;
    }
    const bool ran = state_of(a) == ANIM_RUNNING;
    if (!play(a, exc)) {
        a->rate = -a->rate;
        return false;
    }
    a->own_play |= !ran;
    refresh(a);
    return true;
}

/**
 * Jump to the end in the playback direction; false with InvalidStateError when it has none.
 * @param a (StyleAnim*)
 * @param exc (const char**)
 * @return (bool)
 */
bool style_anim_finish(StyleAnim* a, const char** exc) {
    f64 end = calc(a).end;
    if (!a->se || a->rate == 0 || (a->rate > 0 && isinf(end)))
        return refuse(exc, "InvalidStateError");
    f64 t    = a->rate > 0 ? end : 0;
    a->hold  = t;
    a->start = clock_now(a) - t / a->rate;
    a->pend  = PEND_NONE;
    settle(a, true);
    refresh(a);
    return true;
}

/**
 * Cancel the animation for script: queue its cancel events and make it idle.
 * @param a (StyleAnim*)
 * @return (void)
 */
void style_anim_cancel(StyleAnim* a) {
    if (state_of(a) != ANIM_IDLE)
        cancelled(a);
    a->own_play = true;
    a->start = a->hold = NAN;
    refresh(a);
}

/**
 * Seek to a time in seconds; false with TypeError when NaN replaces a resolved time.
 * @param a (StyleAnim*)
 * @param t (f64)
 * @param exc (const char**)
 * @return (bool)
 */
bool style_anim_set_current(StyleAnim* a, f64 t, const char** exc) {
    if (isnan(t))
        return isnan(now_of(a)) ? true : refuse(exc, "TypeError");
    if (!a->se)
        return refuse(exc, "InvalidStateError");
    if (!isnan(a->hold) || isnan(a->start) || a->rate == 0)
        a->hold = t;
    else
        a->start = clock_now(a) - t / a->rate;
    if (a->pend == PEND_PAUSE) {
        a->hold  = t;
        a->start = NAN;
        a->pend  = PEND_NONE;
    }
    settle(a, true);
    refresh(a);
    return true;
}

/**
 * Set the start time in timeline seconds; NaN holds the animation at its current time.
 * @param a (StyleAnim*)
 * @param t (f64)
 * @return (void)
 */
void style_anim_set_start(StyleAnim* a, f64 t) {
    if (!a->se)
        return;
    f64 was          = now_of(a);
    const bool stood = state_of(a) == ANIM_PAUSED;
    a->start         = t;
    a->pend          = PEND_NONE;
    if (isnan(t))
        a->hold = was;
    else if (a->rate != 0)
        a->hold = NAN;
    settle(a, true);
    a->own_play |= stood != (state_of(a) == ANIM_PAUSED);
    refresh(a);
}

/**
 * Fill `o` with the state script can read; its strings live as long as the animation.
 * @param a (const StyleAnim*)
 * @param o (AnimInfo*)
 * @return (void)
 */
void style_anim_info(const StyleAnim* a, AnimInfo* o) {
    Calc c = calc(a);
    *o     = (AnimInfo){.kind        = (AnimKind)a->kind,
                        .target      = a->e,
                        .pseudo      = a->pseudo,
                        .state       = state_of(a),
                        .pending     = a->pend != PEND_NONE,
                        .composite   = a->composite,
                        .accumulates = a->piles,
                        .start       = a->start,
                        .current     = now_of(a),
                        .rate        = a->rate,
                        .end         = c.end,
                        .active_dur  = c.active,
                        .progress    = c.progress,
                        .iteration   = c.iter};
    if (a->clock.kind) {
        const ClockReading* r = &a->read;
        const f64 all         = r->to[0] - r->from[0];
        const bool on         = !isnan(r->at) && all > 0;
        o->whole              = length_of(a);
        if (a->rate < 0 ? o->current < 0 : o->current > o->whole)
            o->current = a->rate < 0 ? 0 : o->whole;
        o->from = on ? (r->start - r->from[0]) / all : 0;
        o->to   = on ? (r->end - r->from[0]) / all : 1;
    }
    o->name = a->kind == ANIM_CSS          ? atom_str(a->name)
              : a->kind == ANIM_TRANSITION ? trans_name(a)
                                           : (Str){0};
}

/**
 * Copy the timing properties; the easing text belongs to the animation.
 * @param a (const StyleAnim*)
 * @param o (AnimTiming*)
 * @return (void)
 */
void style_anim_timing(const StyleAnim* a, AnimTiming* o) { *o = a->t; }

/**
 * Replace the timing; false with TypeError, and no change, when a value is out of range.
 * @param a (StyleAnim*)
 * @param t (const AnimTiming*)
 * @param exc (const char**)
 * @return (bool)
 */
bool style_anim_set_timing(StyleAnim* a, const AnimTiming* t, const char** exc) {
    Timing ease;
    Str text;
    if (!isfinite(t->delay) || !isfinite(t->end_delay) || !(t->iter_start >= 0) ||
        isinf(t->iter_start) || !(t->iters >= 0) || isnan(t->dur) || t->fill > 4 || t->dir > 3)
        return refuse(exc, "TypeError");
    Arena ta = {0};
    if (!css_parse_easing(t->easing.n ? t->easing : S("linear"), &ta, &ease, &text)) {
        arena_free(&ta);
        return refuse(exc, "TypeError");
    }
    arena_free(&a->ta);
    a->ta = ta;
    a->own_timing |=
        (u8)((t->delay != a->t.delay) | (t->iters != a->t.iters) << 1 | (t->dur != a->t.dur) << 2 |
             (t->fill != a->t.fill) << 3 | (t->dir != a->t.dir) << 4);
    a->t        = *t;
    a->t.easing = text;
    a->ease     = ease;
    if (a->se) {
        if (a->rec)
            settle(a, false);
        refresh(a);
    }
    return true;
}

/**
 * Set the properties of a keyframe, shorthands of more longhands first, and note their names.
 * @param d (KeyDecls*)
 * @param k (const AnimKeyframe*)
 * @param a (Arena*)
 * @return (void)
 */
static void set_key_props(KeyDecls* d, const AnimKeyframe* k, Arena* a) {
    d->names  = arena_array(a, Str, k->n + 1);
    int *wide = arena_array(a, int, k->n + 1), most = 0;
    for (int p = 0; p < k->n; p++) {
        const u16* l;
        int id  = css_prop_id(k->props[p]);
        wide[p] = id >= PROP_LONGHANDS ? shorthand_longhands(id, &l) : 1;
        most    = MAX(most, wide[p]);
    }
    while (most > 0) {
        int next = 0;
        for (int p = 0; p < k->n; p++) {
            if (wide[p] < most)
                next = MAX(next, wide[p]);
            else if (wide[p] == most && decls_set(d->d, k->props[p], k->values[p], false))
                d->names[d->nnames++] = arena_str(a, k->props[p]);
        }
        most = next;
    }
}

/**
 * Give keyframes without an offset one, evenly spaced between their neighbours.
 * @param k (KeyDecls*)
 * @param n (size_t)
 * @return (void)
 */
static void space_offsets(KeyDecls* k, size_t n) {
    if (n && isnan(k[n - 1].off))
        k[n - 1].off = 1;
    if (n > 1 && isnan(k[0].off))
        k[0].off = 0;
    for (size_t i = 1; i + 1 < n; i++)
        if (isnan(k[i].off)) {
            size_t j = i;
            while (isnan(k[j].off))
                j++;
            f64 from = k[i - 1].off, step = (k[j].off - from) / (f64)(j - i + 1);
            for (size_t m = i; m < j; m++)
                k[m].off = from + step * (f64)(m - i + 1);
        }
}

/**
 * Replace the keyframes, spacing missing offsets evenly; false and unchanged on bad input.
 * @param a (StyleAnim*)
 * @param k (const AnimKeyframe*)
 * @param n (int)
 * @param exc (const char**)
 * @return (bool)
 */
bool style_anim_set_keyframes(StyleAnim* a, const AnimKeyframe* k, int n, const char** exc) {
    if (n > 100000)
        return refuse(exc, "NotSupportedError");
    f64 last        = 0;
    VEC(KeyDecls) v = {0};
    bool ok         = true;
    Arena fa        = {0};
    for (int i = 0; ok && i < n; i++) {
        KeyDecls d = {.given = k[i].offset, .off = k[i].offset, .comp = k[i].composite};
        if (!isnan(d.off)) {
            ok   = d.off >= last && d.off <= 1;
            last = d.off;
        }
        ok =
            ok && k[i].composite <= 3 &&
            css_parse_easing(k[i].easing.n ? k[i].easing : S("linear"), &fa, &d.ease, &d.ease_text);
        if (!ok)
            break;
        d.d = decls_parse((Str){"", 0}, a->se ? a->se->doc->base_url : (Str){0});
        set_key_props(&d, &k[i], &fa);
        vec_push(&v, d);
    }
    if (!ok) {
        for (size_t i = 0; i < v.n; i++)
            decls_free(v.p[i].d);
        vec_free(&v);
        arena_free(&fa);
        return refuse(exc, "TypeError");
    }
    space_offsets(v.p, v.n);
    a->own_keys = true;
    kf_drop(a);
    arena_free(&a->fa);
    a->fa = fa;
    vec_free(&a->kf);
    memcpy(&a->kf, &v, sizeof v);
    keys_drop(a);
    refresh(a);
    return true;
}

/**
 * Create a script animation, not yet playing; NULL with the exception name on bad input.
 * @param se (StyleEngine*)
 * @param target (Element*)
 * @param pseudo (int)
 * @param k (const AnimKeyframe*)
 * @param n (int)
 * @param t (const AnimTiming*)
 * @param composite (u8)
 * @param exc (const char**)
 * @return (StyleAnim*)
 */
StyleAnim* style_anim_new(StyleEngine* se, Element* target, int pseudo, const AnimKeyframe* k,
                          int n, const AnimTiming* t, u8 composite, const char** exc) {
    if (pseudo < -1 || pseudo > 3) {
        refuse(exc, "NotSupportedError");
        return NULL;
    }
    StyleAnim* a = anim_new(se, target, pseudo, ANIM_SCRIPT);
    a->composite = MIN(composite, 2);
    if (style_anim_set_timing(a, t, exc) && style_anim_set_keyframes(a, k, n, exc))
        return a;
    style_anim_unref(a);
    return NULL;
}

/**
 * List the declarations of a keyframe as names and values in arena `a`, setting k->n.
 * @param d (const Decls*)
 * @param names (const Str*)
 * @param n (int)
 * @param a (Arena*)
 * @param k (AnimKeyframe*)
 * @return (void)
 */
static void list_decls(const Decls* d, const Str* names, int n, Arena* a, AnimKeyframe* k) {
    Str *p = arena_array(a, Str, n + 1), *v = arena_array(a, Str, n + 1);
    for (int i = 0; i < n; i++) {
        Str name = names ? names[i] : decls_name(d, i);
        if (str_starts(name, S("animation-")))
            continue;
        Buf b = {0};
        decls_get(d, name, &b);
        p[k->n]   = arena_str(a, name);
        v[k->n++] = arena_str(a, buf_str(&b));
        buf_free(&b);
    }
    k->props  = p;
    k->values = v;
}

typedef struct CssFrame {
    AnimKeyframe k;
    VEC(Str) names, vals;
} CssFrame;

typedef struct CssFrames {
    VEC(CssFrame) f;
    VEC(Str) all;
    Arena* a;
} CssFrames;

/**
 * Find or insert the computed keyframe with this offset, easing and composite operation.
 * @param fs (CssFrames*)
 * @param off (f64)
 * @param ease (Str)
 * @param comp (u8)
 * @param make_comp0 (bool)
 * @return (CssFrame*)
 */
static CssFrame* css_frame(CssFrames* fs, f64 off, Str ease, u8 comp, bool make_comp0) {
    size_t at = 0;
    for (; at < fs->f.n && fs->f.p[at].k.offset <= off; at++) {
        const AnimKeyframe* k = &fs->f.p[at].k;
        if (k->offset == off && str_eq(k->easing, ease) && k->composite == comp)
            return &fs->f.p[at];
    }
    CssFrame f = {
        .k = {.offset = off, .computed = off, .easing = ease, .composite = make_comp0 ? 0 : comp}};
    vec_insert(&fs->f, at, f);
    return &fs->f.p[at];
}

/**
 * Serialize one property into a keyframe, removing it from others at the same offset.
 * @param fs (CssFrames*)
 * @param f (CssFrame*)
 * @param se (StyleEngine*)
 * @param cs (const ComputedStyle*)
 * @param name (Str)
 * @return (void)
 */
static void css_frame_add(CssFrames* fs, CssFrame* f, StyleEngine* se, const ComputedStyle* cs,
                          Str name) {
    for (size_t i = 0; i < fs->f.n; i++) {
        CssFrame* o = &fs->f.p[i];
        if (o->k.offset == f->k.offset)
            for (size_t j = o->names.n; j-- > 0;)
                if (str_eq(o->names.p[j], name)) {
                    vec_remove(&o->names, j);
                    vec_remove(&o->vals, j);
                }
    }
    Buf b = {0};
    style_serialize(se, cs, name, NULL, &b);
    vec_push(&f->names, name);
    vec_push(&f->vals, arena_str(fs->a, buf_str(&b)));
    buf_free(&b);
}

/**
 * Add a property to the end keyframes that leave it out, with its value without the animation.
 * @param fs (CssFrames*)
 * @param a (const StyleAnim*)
 * @param name (Str)
 * @param ease (Str)
 * @return (void)
 */
static void css_frames_fill(CssFrames* fs, const StyleAnim* a, Str name, Str ease) {
    for (int end = 0; end < 2; end++) {
        bool have   = false;
        CssFrame* f = NULL;
        for (size_t i = 0; i < fs->f.n && !have; i++) {
            CssFrame* x = &fs->f.p[i];
            if (x->k.offset != end)
                continue;
            for (size_t j = 0; j < x->names.n; j++)
                have |= str_eq(x->names.p[j], name);
            if (!f && str_eq(x->k.easing, ease) && (x->k.composite == 3 || x->k.composite == 0))
                f = x;
        }
        if (!have)
            css_frame_add(fs, f ? f : css_frame(fs, end, ease, 3, true), a->se, a->rec->base, name);
    }
}

/**
 * Copy the frames and their property lists into the arena, and free the originals.
 * @param fs (CssFrames*)
 * @return (AnimKeyframe*)
 */
static AnimKeyframe* css_frames_take(CssFrames* fs) {
    AnimKeyframe* k = arena_array(fs->a, AnimKeyframe, fs->f.n + 1);
    for (size_t i = 0; i < fs->f.n; i++) {
        CssFrame* f = &fs->f.p[i];
        Str* p      = arena_array(fs->a, Str, f->names.n * 2 + 1);
        for (size_t j = 0; j < f->names.n; j++) {
            p[j]              = f->names.p[j];
            p[f->names.n + j] = f->vals.p[j];
        }
        k[i]        = f->k;
        k[i].props  = p;
        k[i].values = p + f->names.n;
        k[i].n      = (int)f->names.n;
        vec_free(&f->names);
        vec_free(&f->vals);
    }
    vec_free(&fs->f);
    return k;
}

/**
 * Add the frames of one keyframe rule, one for each of its offsets, and note its properties.
 * @param fs (CssFrames*)
 * @param a (const StyleAnim*)
 * @param k (const Rule*)
 * @param parent (ComputedStyle*)
 * @param ease (Str)
 * @return (void)
 */
static void css_frames_rule(CssFrames* fs, const StyleAnim* a, const Rule* k, ComputedStyle* parent,
                            Str ease) {
    ComputedStyle* ks = cascade(a->se, a->rec, parent, k->decls, NULL);
    u8 comp           = 3;
    if (decls_find(k->decls, PROP_animation_timing_function, 0) && ks->nanimations) {
        Buf b = {0};
        style_put_timing(&b, &ks->animations[0].tf);
        ease = arena_str(fs->a, buf_str(&b));
        buf_free(&b);
    }
    if (decls_find(k->decls, PROP_animation_composition, 0) && ks->nanimations)
        comp = ks->animations[0].composition;
    for (int o = 0; o < k->nkeys; o++) {
        css_frame(fs, (f64)k->keys[o], ease, comp, false);
        for (size_t j = 0; j < k->decls->d.n; j++) {
            const Decl* d = &k->decls->d.p[j];
            if (d->important || d->prop >= PROP_LONGHANDS)
                continue;
            const int p = logical_to_physical(d->prop, ks->writing_mode, ks->direction);
            if (!animatable(p))
                continue;
            const Str name = css_prop_name(p);
            css_frame_add(fs, css_frame(fs, (f64)k->keys[o], ease, comp, false), a->se, ks, name);
            bool seen = false;
            for (size_t m = 0; m < fs->all.n && !seen; m++)
                seen = str_eq(fs->all.p[m], name);
            if (!seen)
                vec_push(&fs->all, name);
        }
    }
    style_unref(ks);
}

/**
 * List the computed keyframes of a CSS animation in a->out; returns the count.
 * @param a (StyleAnim*)
 * @param out (AnimKeyframe**)
 * @param fill (bool)
 * @return (int)
 */
static int css_frames(StyleAnim* a, AnimKeyframe** out, bool fill) {
    AnimRec* r = a->rec;
    if (!a->se || !r || !r->base)
        return 0;
    const Node* up        = a->pseudo >= 0 ? &a->e->n : flat_parent(&a->e->n);
    ComputedStyle* parent = up && up->type == NODE_ELEMENT ? ((const Element*)up)->style : NULL;
    CssFrames fs          = {.a = &a->out};
    Buf b                 = {0};
    style_put_timing(&b, &a->kf_ease);
    const Str ease = arena_str(&a->out, buf_str(&b));
    buf_free(&b);
    for (size_t i = 0; i < a->rule->kids.n; i++) {
        const Rule* k = a->rule->kids.p[i];
        if (k->type == RULE_KEYFRAME && k->decls && k->nkeys)
            css_frames_rule(&fs, a, k, parent, ease);
    }
    for (size_t m = 0; fill && m < fs.all.n; m++)
        css_frames_fill(&fs, a, fs.all.p[m], ease);
    const int n = fs.all.n ? (int)fs.f.n : 0;
    *out        = css_frames_take(&fs);
    vec_free(&fs.all);
    return n;
}

/**
 * List the keyframes for getKeyframes(); `*out` stays valid until the next call.
 * @param a (StyleAnim*)
 * @param out (const AnimKeyframe**)
 * @return (int)
 */
int style_anim_keyframes(StyleAnim* a, const AnimKeyframe** out) {
    arena_free(&a->out);
    AnimKeyframe* k = NULL;
    int n           = 0;
    *out            = NULL;
    if (a->kind == ANIM_SCRIPT || a->own_keys) {
        k = arena_array(&a->out, AnimKeyframe, a->kf.n + 1);
        for (size_t i = 0; i < a->kf.n; i++) {
            const KeyDecls* d = &a->kf.p[i];
            k[n]              = (AnimKeyframe){.offset    = d->given,
                                               .computed  = d->off,
                                               .easing    = d->ease_text,
                                               .composite = d->comp};
            list_decls(d->d, d->names, d->nnames, &a->out, &k[n++]);
        }
    } else if (a->kind == ANIM_CSS && a->rule) {
        n = css_frames(a, &k, true);
    } else if (a->kind == ANIM_TRANSITION) {
        AnimInfo in;
        style_anim_info(a, &in);
        n = 2;
        k = arena_array(&a->out, AnimKeyframe, 2);
        for (int i = 0; i < 2; i++) {
            const Val* v = val_for_cascade(a->prop, a->custom, i ? a->to : a->from, &a->out);
            Buf b        = {0};
            if (v && v->t == VT_NATIVE) {
                f64 m[16];
                transform_matrix(v->p, (int)v->n, 0, 0, m);
                buf_puts(&b, v->n ? S("matrix3d(") : S("none"));
                for (int j = 0; j < 16 && v->n; j++) {
                    if (j)
                        buf_puts(&b, S(", "));
                    css_put_num(&b, m[j]);
                }
                if (v->n)
                    buf_putc(&b, ')');
            } else if (v)
                val_put(&b, v);
            Str* t = arena_array(&a->out, Str, 2);
            t[0]   = in.name;
            t[1]   = arena_str(&a->out, buf_str(&b));
            buf_free(&b);
            k[i] = (AnimKeyframe){.offset    = i,
                                  .computed  = i,
                                  .easing    = S("linear"),
                                  .composite = 3,
                                  .props     = t,
                                  .values    = t + 1,
                                  .n         = 1};
        }
    }
    *out = k;
    return n;
}

/**
 * animation.effect = x for a CSS animation or transition: it goes on with what `src` holds, or with
 * nothing. Returns what it had, as an animation of script.
 * @param a (StyleAnim*)
 * @param src (StyleAnim*)
 * @return (StyleAnim*)
 */
StyleAnim* style_anim_swap(StyleAnim* a, StyleAnim* src) {
    if (!a->se || a->kind == ANIM_SCRIPT)
        return NULL;
    const AnimKeyframe* k = NULL;
    AnimKeyframe* own     = NULL;
    arena_free(&a->out);
    const int n = a->bare                               ? 0
                  : a->kind == ANIM_CSS && !a->own_keys ? css_frames(a, &own, false)
                                                        : style_anim_keyframes(a, &k);
    if (own)
        k = own;
    StyleAnim* old =
        a->bare ? NULL : style_anim_new(a->se, a->e, a->pseudo, k, n, &a->t, a->composite, NULL);
    AnimRec* r = a->rec;
    a->refs++;
    if (r) {
        detach(a);
        touch(a->se, r);
    }
    a->own_timing = 31;
    a->own_keys = a->own_comp = true;
    a->bare                   = !src;
    a->shown                  = NAN;
    kf_drop(a);
    keys_drop(a);
    a->e            = src ? src->e : a->owner;
    a->pseudo       = src ? src->pseudo : a->opseudo;
    AnimTiming none = {.easing = S("linear")};
    style_anim_set_timing(a, src ? &src->t : &none, NULL);
    if (src) {
        const int m  = style_anim_keyframes(src, &k);
        a->composite = src->composite;
        a->piles     = src->piles;
        style_anim_set_keyframes(a, k, m, NULL);
    }
    if (strays(a))
        a->se->strays = true;
    if (!a->rec && a->e && cls(a) != ANIM_SCRIPT) {
        AnimRec* o = rec_get(a->se, a->e, a->pseudo);
        a->refs++;
        attach(o, a);
        touch(a->se, o);
        if (a->e->style)
            engine_mark(&a->e->n);
    }
    a->se->untimed = true;
    settle(a, false);
    style_anim_unref(a);
    return old;
}

/**
 * Write the animated values into the target's style attribute, as commitStyles() does.
 * @param a (StyleAnim*)
 * @return (void)
 */
void style_anim_commit(StyleAnim* a) {
    if (!a->se || !a->e || a->pseudo >= 0)
        return;
    const ComputedStyle* cs = style_of(a->se, a->e);
    if (!cs || !a->rec)
        return;
    Decls* d = style_inline(a->se, a->e);
    for (size_t i = 0; i < a->pk.n; i++) {
        Buf b    = {0};
        Str name = a->pk.p[i].custom ? atom_str(a->pk.p[i].custom) : css_prop_name(a->pk.p[i].prop);
        style_serialize(a->se, cs, name, NULL, &b);
        decls_set(d, name, buf_str(&b), false);
        buf_free(&b);
    }
    style_inline_changed(a->se, a->e);
}

/**
 * Order places by composite order for qsort.
 * @param x (const void*)
 * @param y (const void*)
 * @return (int)
 */
static int cmp_listed(const void* x, const void* y) {
    return by_place(((const Place*)x)->a, ((const Place*)y)->a);
}

/**
 * List up to `cap` relevant animations in composite order; returns how many there are.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param subtree (bool)
 * @param out (StyleAnim**)
 * @param cap (int)
 * @return (int)
 */
int style_anims(StyleEngine* se, Element* e, bool subtree, StyleAnim** out, int cap) {
    if (e ? e->n.in_document : true) {
        if (se->tree->ix || se->all || se->doc->n.dirty_child_style)
            style_update(se);
    }
    VEC(Place) v = {0};
    for (size_t i = 0; i < se->anims.n; i++) {
        StyleAnim* a = se->anims.p[i];
        Calc c       = calc(a);
        if (!a->rec || !a->e || !relevant(a, &c))
            continue;
        bool in = !e ? a->e->n.in_document : a->e == e && (a->pseudo < 0 || subtree);
        for (const Node* p = a->e->n.parent; p && !in && subtree && e; p = p->parent)
            in = p == &e->n;
        if (in)
            vec_push(&v, (Place){cls(a) != ANIM_SCRIPT && a->owner ? a->owner : a->e, a});
    }
    if (cap > 0 && v.n) {
        places(se, v.p, v.n);
        qsort(v.p, v.n, sizeof *v.p, cmp_listed);
        for (size_t i = 0; i < v.n && i < (size_t)cap; i++)
            out[i] = v.p[i].a;
    }
    int n = (int)v.n;
    vec_free(&v);
    return n;
}
