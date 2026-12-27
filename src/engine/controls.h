#ifndef ENGINE_CONTROLS_H
#define ENGINE_CONTROLS_H
#include "engine.h"
extern int control_quiet;
Str control_shown(Element* e);
void control_edited(Element* e, Str text);
bool control_has_placeholder(ControlType t);
Element* control_form(Element* e);
Element* radio_next(Element* radio, bool forward);
bool valid_number(Str s, f64* out);
void number_put(f64 v, Buf* out);

typedef struct NumLimits {
    f64 min, max, step, base;
    bool has_min, has_max;
} NumLimits;

NumLimits control_limits(const Element* e);
f64 number_snap(const NumLimits* l, f64 v);
#endif
