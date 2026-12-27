#ifndef SHELL_FINGERS_H
#define SHELL_FINGERS_H
#include "base.h"

typedef enum { FINGER_DOWN, FINGER_MOVE, FINGER_UP, FINGER_CANCEL } FingerAct;

typedef enum {
    FG_TOUCH,
    FG_TAP,
    FG_HOLD,
    FG_DRAG,
    FG_DROP,
    FG_CANCEL,
    FG_PAN,
    FG_PAN_END,
    FG_PINCH,
    FG_PINCH_END,
    FG_GRAB
} FingerKind;

enum { FINGER_ACROSS = 1, FINGER_ALONG = 2 };

typedef struct FingerEvent {
    FingerKind kind;
    f32 x, y, dx, dy;
    f64 t;
} FingerEvent;

typedef struct Fingers {
    u8 state;
    bool across, along;
    u8 pans;
    int n;

    struct {
        int id;
        f32 x, y;
    } at[2];

    f32 x0, y0, apart;
    f64 since;
} Fingers;

typedef void FingerSink(void* ud, const FingerEvent* e);

void fingers_touch(Fingers* f, FingerAct act, int id, f32 x, f32 y, f64 t, FingerSink* out,
                   void* ud);
f64 fingers_tick(Fingers* f, f64 now, FingerSink* out, void* ud);
#endif
