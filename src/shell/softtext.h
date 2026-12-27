#ifndef SHELL_SOFTTEXT_H
#define SHELL_SOFTTEXT_H
#include "base.h"

typedef struct SoftChange {
    int drop;
    Str add;
    Str mark;
} SoftChange;

SoftChange soft_change(Str was, Str now, size_t from, size_t to);
#endif
