#ifndef SHELL_CUT_H
#define SHELL_CUT_H
#include "base.h"

typedef struct Cut Cut;

Cut* cut_new(Str what);
void cut_put(Cut* c, Str in, bool end, Buf* out);
void cut_free(Cut* c);
#endif
