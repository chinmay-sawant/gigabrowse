#ifndef REGEXP_H
#define REGEXP_H
#include "base.h"
typedef struct Regexp Regexp;

enum {
    RE_GLOBAL    = 1,
    RE_ICASE     = 2,
    RE_MULTILINE = 4,
    RE_DOTALL    = 8,
    RE_UNICODE   = 16,
    RE_STICKY    = 32,
    RE_INDICES   = 64,
    RE_SETS      = 128
};

Regexp* re_compile(const u16* pat, size_t n, int flags, const char** err);
void re_free(Regexp* re);
int re_ngroups(const Regexp* re);
const u16* re_group_name(const Regexp* re, int i, size_t* n);
int re_exec(Regexp* re, const void* input, int width, size_t n, size_t start, i32* caps,
            bool (*interrupt)(void*), void* ud);
#endif
