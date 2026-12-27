#ifndef SHELL_HEADS_H
#define SHELL_HEADS_H
#include "base.h"

struct Page;
struct Net;

enum { HEADS_MAX = 64, HEADS_USUAL = 4, HEADS_MEMORY = 1024, HEADS_TOO_LARGE = 3 };

typedef struct HeadsWish {
    const char* program;
    const char* const* options;
    const char* const* files;
    const Str* urls;
    int noptions, nfiles, nurls;
    bool status;
    int jobs;
    f64 each_ms;
} HeadsWish;

int heads_run(const HeadsWish* w);

typedef struct HeadsOriginal {
    u64 id;
    Buf body;
} HeadsOriginal;

void heads_list(struct Page* p, bool assets, Buf* out);
void heads_keep(struct Net* n, HeadsOriginal* o);
void heads_limit(int mb);
#endif
