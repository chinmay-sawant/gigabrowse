#ifndef SHELL_QUICK_COCOA_H
#define SHELL_QUICK_COCOA_H
#include "shell.h"
#include "objc.h"

#define QUICK_MASK (1UL << 7)

CGRect quick_frame(Win* w);
void quick_dress(id window);
void quick_show(Win* w, id window);
void quick_level(id window, bool key);
void quick_return(const Win* w);
bool quick_shortcut(Win* w, id event);
void quick_title(id item, Win* w);
void quick_sender(Buf* out);
void quick_begin(bool unseen);
#endif
