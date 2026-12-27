#ifndef SHELL_SAME_H
#define SHELL_SAME_H
#include "shell.h"

void same_touch(void);
void same_run(void);
Tab* same_take(Win* w, Tab* t);
bool same_take_view(Win* w, Tab** t);
void same_to_window(Win* w, const Tab* t);
void same_command(Win* w, int cmd);
Tab* same_here(Win* w, Tab* t);
Tab* same_home(Tab* t);
bool same_shared(const Win* w);
bool same_window(Win* w, Win* to);
void same_open(Win* w, const Tab* of, int i, bool take);
void same_closed(Tab* t);
void same_shown(const Win* w, int i);
bool same_leave(Win* w);
void same_unsee(const Tab* t);
void same_icon(const Tab* t);
void same_paint(Win* w, const Tab* t, Surface* out);
#endif
