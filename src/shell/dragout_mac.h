#ifndef SHELL_DRAGOUT_MAC_H
#define SHELL_DRAGOUT_MAC_H
#include "dragout.h"
#include "objc.h"

#define DRAGOUT_TYPE "local.browser.tab"

id surface_image(const Surface* s, f64 w, f64 h);
id dragout_items(const Tabs* v, bool chosen);
bool dragout_start(Win* w, id view, id event, f32 x, f32 y);
unsigned long dragout_over(Win* to, f32 x, f32 y);
bool dragout_land(Win* to, f32 x, f32 y);
void dragout_methods(Class view);
#endif
