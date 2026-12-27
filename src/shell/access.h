#ifndef SHELL_ACCESS_H
#define SHELL_ACCESS_H
#include "shell.h"

void access_list(Win* w, u8 kind, HitIds* out);
void access_bar(Win* w, int pane, HitIds* out);
void access_close(Win* w, int i);
int row_id(const Win* w, HitId h);
int row_index(const Win* w, u8 kind, int id);
void access_resize(Win* w, HitId h, int by);
#endif
