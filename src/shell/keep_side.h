#ifndef SHELL_KEEP_SIDE_H
#define SHELL_KEEP_SIDE_H
#include "keep_find.h"
#include "pages_priv.h"

void side_make(Library* l);
void side_fill(Library* l);
bool side_act(Library* l, Str act, Element* button);

void keeps_markdown(Str typed, bool texts, Buf* out, int* n);
void keeps_save_as(Win* w, Str typed);
#endif
