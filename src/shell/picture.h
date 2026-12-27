#ifndef SHELL_PICTURE_H
#define SHELL_PICTURE_H
#include "window_priv.h"

typedef enum {
    PC_BAR,
    PC_VISIBLE,
    PC_WHOLE,
    PC_AREA,
    PC_COPY,
    PC_SAVE,
    PC_CLOSE,
    PC__N
} PictureControl;

bool picture_can(const Tab* t);
void picture_open(Win* w);
void picture_press(Win* w, int i);
bool picture_covers(const Win* w);
bool picture_down(Win* w, f32 x, f32 y, int button);
bool picture_drag(Win* w, f32 x, f32 y);
bool picture_up(Win* w);
bool picture_key(Win* w, const KeyInfo* k, bool dn);
bool picture_edit(Win* w, Str cmd);
void picture_frame(Win* w);
f64 picture_pump(f64 now);
void picture_end(void);
void picture_gone(const Win* w);

void picture_layout(Win* w);
Rect picture_rect(const Win* w, int i);
HitId picture_hit(const Win* w, f32 x, f32 y);
Rect picture_drawn(const Win* w);
void picture_paint(Win* w, Canvas* c, const Theme* t);
bool picture_chosen(int i);
void picture_name(int i, Buf* out);

bool share_can(const Tab* t);
void share_page(Win* w);
#endif
