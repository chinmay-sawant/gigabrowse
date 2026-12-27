#ifndef SHELL_LAYERS_H
#define SHELL_LAYERS_H
#include "shell.h"

typedef struct Behind {
    Theme theme;
    Rect ring;
    Color color;
} Behind;

typedef struct Layers {
    Surface* s[L__N];
    Rect at[L__N];
    f32 a[L__N];
    int tab[L__N];
    CanvasSum has[L__N];
    bool shown[L__N], drawing;
    Behind behind;
} Layers;

bool layer_veiled(Win* w, LayerId l, Color* ground);
const CanvasSum* layer_sum(Win* w, LayerId l, int pw, int ph);
void layer_paint(Win* w, LayerId l, Rect r, Surface* out, CanvasSum* shown);
void layers_ground(Win* w, Canvas* c);
Rect layer_cut(Win* w, LayerId l, const Surface* s, Canvas* c);
f32 layer_scale(const Win* w, const Tab* t);
f32 layer_dpr(Win* w, LayerId l);
f32 layer_shrunk(Win* w, LayerId l);
void layer_draw(Win* w, LayerId l, const Surface* s, Rect at, Canvas* c);
void layer_compose(Win* w, LayerId l, const Surface* s, Canvas* c);
bool layers_draw(Win* w, Layers* k, Rect* damage);
bool layers_draw_one(Win* w, Layers* k, LayerId l, Rect* damage);
void layers_compose(Win* w, const Layers* k, Surface* out, Rect of);
void layers_last_frame(const Layers* k, Tab* t, void (*use)(Tab* t, const Surface* s));
void layers_free(Layers* k);
#endif
