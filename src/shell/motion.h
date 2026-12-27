#ifndef SHELL_MOTION_H
#define SHELL_MOTION_H
#include "shell.h"

typedef enum {
    MOTION_GLOW,
    MOTION_LEAVE,
    MOTION_ENTER,
    MOTION_FOLD,
    MOTION_SLIDE,
    MOTION_LINE,
    MOTION__N
} MotionKind;

extern const f32 motion_ms[MOTION__N];
extern const f32 motion_spring_ms;

f32 motion_dt(const Win* w, f64 now);
f32 motion_share(MotionKind kind, f32 dt);
bool motion_to(f32* v, f32 to, f32 k, f32 near);
bool motion_go(f32* v, f32 to, MotionKind kind, f32 dt, f32 near);
bool motion_fade(f32* v, f32 to, MotionKind kind, f32 dt);
bool motion_spring(f32* v, f32* speed, f32 to, f32 dt);

f32 glow_of(const Win* w, u8 kind, int i);
f32 glow_pressed(const Win* w, u8 kind, int i);
bool glow_animate(Win* w, f32 dt);
void glow_settle(Win* w);

typedef struct LayerLook {
    Rect r;
    f32 a;
    bool going;
} LayerLook;

LayerLook motion_look(Win* w, LayerId l);
bool layers_animate(Win* w, f32 dt);

void ghost_leave(Win* w, int i);
void ghosts_paint(Win* w, Canvas* c);
bool ghosts_animate(Win* w, f32 dt);
void ghosts_drop(Win* w);
#endif
