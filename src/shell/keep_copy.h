#ifndef SHELL_KEEP_COPY_H
#define SHELL_KEEP_COPY_H
#include "keeps.h"

enum { KEEP_TEXT_MOST = 1 << 20, KEEP_PIC_MOST = 40 << 10 };

typedef struct KeepCopy {
    Str title, byline, date;
    Str text;
    Str picture;
    bool article;
    bool cut;
    u64 space;
    Arena mem;
} KeepCopy;

bool keep_copy_write(Keeps* k, Keep* x, const KeepCopy* c);
bool keep_copy_read(const Keeps* k, const Keep* x, KeepCopy* out);
void keep_copy_free(KeepCopy* c);
void keep_copy_drop(const Keeps* k, Keep* x);
void keep_copies_found(Keeps* k);
u64 keep_copies_size(const Keeps* k, size_t* n);
void keep_copies_delete(Keeps* k);
bool keep_copy_load(const char* path, KeepCopy* out);
char* keep_copy_path(const Keeps* k, u64 file);
#endif
