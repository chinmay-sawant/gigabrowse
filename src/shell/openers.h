#ifndef SHELL_OPENERS_H
#define SHELL_OPENERS_H
#include "shell.h"

typedef struct Opener {
    char name[100];
    char path[1024];
} Opener;

int plat_openers(Opener* out, int max);
void plat_open_in(const Opener* with, const char* url);
#endif
