#include "fingers.h"
#include <math.h>

#define SLOP 9.f
#define HOLD_MS 420.
#define STEEP 2.2f
#define APART 24.f

typedef enum { IDLE, PRESSED, PANNING, HELD, PINCHING, SPENT } State;

/**
 * Return which of the fingers has an id.
 * @param f (const Fingers*)
 * @param id (int)
 * @return (int) -1 when it is not followed
 */
static int which(const Fingers* f, int id) {
    for (int i = 0; i < f->n; i++)
        if (f->at[i].id == id)
            return i;
    return -1;
}

/**
 * Return how far two fingers are apart.
 * @param f (const Fingers*)
 * @return (f32)
 */
static f32 distance(const Fingers* f) {
    return MAX(APART, hypotf(f->at[0].x - f->at[1].x, f->at[0].y - f->at[1].y));
}

/**
 * End what goes on: the fingers were lifted, or there is another one.
 * @param f (Fingers*)
 * @param dropped (bool) lifted, not taken away by the system
 * @param t (f64)
 * @param out (FingerSink*)
 * @param ud (void*)
 * @return (void)
 */
static void finish(Fingers* f, bool dropped, f64 t, FingerSink* out, void* ud) {
    const f32 x = f->at[0].x, y = f->at[0].y;
    if (f->state == PANNING)
        out(ud, &(FingerEvent){FG_PAN_END, x, y, 0, 0, t});
    else if (f->state == HELD)
        out(ud, &(FingerEvent){dropped ? FG_DROP : FG_CANCEL, x, y, 0, 0, t});
    else if (f->state == PINCHING)
        out(ud, &(FingerEvent){FG_PINCH_END, x, y, 0, 0, t});
}

/**
 * Put another finger down.
 * @param f (Fingers*)
 * @param id (int)
 * @param x (f32)
 * @param y (f32)
 * @param t (f64)
 * @param out (FingerSink*)
 * @param ud (void*)
 * @return (void)
 */
static void put_down(Fingers* f, int id, f32 x, f32 y, f64 t, FingerSink* out, void* ud) {
    if (which(f, id) >= 0 || f->n == (int)ARRAY_LEN(f->at))
        return;
    f->at[f->n].id  = id;
    f->at[f->n].x   = x;
    f->at[f->n++].y = y;
    if (f->n == 1) {
        f->state = PRESSED;
        f->x0    = x;
        f->y0    = y;
        f->since = t;
        f->pans  = FINGER_ACROSS | FINGER_ALONG;
        out(ud, &(FingerEvent){FG_TOUCH, x, y, 0, 0, t});
    } else if (f->state == PRESSED || f->state == PANNING) {
        finish(f, true, t, out, ud);
        f->state = PINCHING;
        f->apart = distance(f);
    }
}

/**
 * Follow a finger that is down.
 * @param f (Fingers*)
 * @param i (int)
 * @param x (f32)
 * @param y (f32)
 * @param t (f64)
 * @param out (FingerSink*)
 * @param ud (void*)
 * @return (void)
 */
static void move(Fingers* f, int i, f32 x, f32 y, f64 t, FingerSink* out, void* ud) {
    f32 dx = f->at[i].x - x, dy = f->at[i].y - y;
    if (f->state == HELD && i > 0)
        return;
    if (f->state == PRESSED) {
        dx = f->x0 - x;
        dy = f->y0 - y;
        if (hypotf(dx, dy) < SLOP)
            return;
        if (!(f->pans & (fabsf(dx) > fabsf(dy) ? FINGER_ACROSS : FINGER_ALONG))) {
            f->state = HELD;
            out(ud, &(FingerEvent){FG_GRAB, f->x0, f->y0, 0, 0, t});
            f->at[i].x = x;
            f->at[i].y = y;
            out(ud, &(FingerEvent){FG_DRAG, x, y, 0, 0, t});
            return;
        }
        f->state  = PANNING;
        f->across = fabsf(dx) > fabsf(dy) * STEEP;
        f->along  = fabsf(dy) > fabsf(dx) * STEEP;

        const f32 rest = 1 - SLOP / hypotf(dx, dy);
        dx *= rest;
        dy *= rest;
    }
    f->at[i].x = x;
    f->at[i].y = y;
    if (f->state == PANNING)
        out(ud, &(FingerEvent){FG_PAN, f->x0, f->y0, f->along ? 0 : dx, f->across ? 0 : dy, t});
    else if (f->state == HELD)
        out(ud, &(FingerEvent){FG_DRAG, x, y, 0, 0, t});
    else if (f->state == PINCHING)
        out(ud, &(FingerEvent){FG_PINCH, (f->at[0].x + f->at[1].x) / 2,
                               (f->at[0].y + f->at[1].y) / 2, distance(f) / f->apart, 0, t});
}

/**
 * Tell what the fingers mean after one of them has done something.
 * @param f (Fingers*)
 * @param act (FingerAct) FINGER_CANCEL is about all of them
 * @param id (int)
 * @param x (f32)
 * @param y (f32)
 * @param t (f64)
 * @param out (FingerSink*)
 * @param ud (void*)
 * @return (void)
 */
void fingers_touch(Fingers* f, FingerAct act, int id, f32 x, f32 y, f64 t, FingerSink* out,
                   void* ud) {
    if (act == FINGER_DOWN) {
        put_down(f, id, x, y, t, out, ud);
        return;
    }
    if (act == FINGER_CANCEL) {
        finish(f, false, t, out, ud);
        *f = (Fingers){0};
        return;
    }
    const int i = which(f, id);
    if (i < 0)
        return;
    if (act == FINGER_MOVE) {
        move(f, i, x, y, t, out, ud);
        return;
    }
    if (f->state == PRESSED)
        out(ud, &(FingerEvent){FG_TAP, f->x0, f->y0, 0, 0, t});
    else
        finish(f, true, t, out, ud);
    f->state = SPENT;
    f->at[i] = f->at[f->n - 1];
    if (!--f->n)
        *f = (Fingers){0};
}

/**
 * Notice a finger that has rested long enough for a long press.
 * @param f (Fingers*)
 * @param now (f64)
 * @param out (FingerSink*)
 * @param ud (void*)
 * @return (f64) when to call again
 */
f64 fingers_tick(Fingers* f, f64 now, FingerSink* out, void* ud) {
    if (f->state != PRESSED)
        return INFINITY;
    if (now < f->since + HOLD_MS)
        return f->since + HOLD_MS;
    f->state = HELD;
    out(ud, &(FingerEvent){FG_HOLD, f->x0, f->y0, 0, 0, now});
    return INFINITY;
}
