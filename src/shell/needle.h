#ifndef SHELL_NEEDLE_H
#define SHELL_NEEDLE_H
#include "regexp.h"

typedef struct Needle {
    Regexp* re;
    char* text;
    bool other;
    bool every;
    bool dead;
} Needle;

void needle_set(Needle* n, Str s, bool with_not);
bool needle_empty(const Needle* n);
bool needle_in(Needle* n, Str text);
bool needle_replace(Needle* n, Str text, Str with, Buf* out);
void needle_free(Needle* n);
#endif
