#ifndef SHELL_STANDINS_H
#define SHELL_STANDINS_H
#include "engine.h"

bool standin_known(Str name);
bool standin_file(Str name, Buf* out);
void standin_note(Page* p, Str url, Str name);
void standin_ran(Page* p, Str url);
void standins_left(u32 page);
#endif
