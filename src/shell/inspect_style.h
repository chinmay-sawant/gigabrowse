#ifndef INSPECT_STYLE_H
#define INSPECT_STYLE_H
#include "inspect.h"

enum { ISTATES = 6 };

void istyle_look(Inspect* v);
void istyle_rows(Inspect* v);
void istyle_press(Win* w, Inspect* v, const IRow* r, IPart on, int clicks);
void istyle_forget_values(Inspect* v);

typedef enum {
    IVIEW_STYLES,
    IVIEW_COMPUTED,
    IVIEW_BOX,
    IVIEW_LISTENERS,
    IVIEW_ACCESS,
    IVIEW__N
} IView;

void ifacts_look(Inspect* v);
void ifacts_rows(Inspect* v);
void ifacts_paint(Win* w, Canvas* c, const Theme* t, const Inspect* v);
void ifacts_press(Inspect* v, const IRow* r);
void ifacts_stops(Inspect* v, bool on);
void imenu_node(Win* w, Inspect* v, f32 x, f32 y);
void imenu_clean(Str s, Buf* out);
void imenu_selector(const INode* n, Buf* out);
bool istyle_done(Inspect* v, Str text);
#endif
