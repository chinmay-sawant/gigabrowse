#ifndef SHELL_DRAGOUT_H
#define SHELL_DRAGOUT_H
#include "pick.h"

bool dragout_tabs(Win* w, f32 x, f32 y, Tabs* out);
void dragout_to(Win* w, Win* to);
Win* dragout_lender(void);
#endif
