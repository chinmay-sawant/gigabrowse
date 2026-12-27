#ifndef SHELL_KEEP_INDEX_H
#define SHELL_KEEP_INDEX_H
#include "keep_copy.h"

enum { INDEX_WORD = 32, INDEX_TAIL = 64 };

typedef struct IndexHit {
    Keep* keep;
    f32 score;
} IndexHit;

typedef VEC(IndexHit) IndexHits;
typedef struct KeepIndex KeepIndex;

typedef void IndexWord(void* ud, Str word, bool pair);
void index_words(Str folded, IndexWord* add, void* ud);

void index_put(Keeps* k, const Keep* x, const KeepCopy* c);
void index_gone(Keeps* k, u64 file);
void index_find(Keeps* k, Str typed, IndexHits* out);
bool index_busy(const Keeps* k);
bool index_pump(Keeps* k, bool wait);
void index_drop(Keeps* k);
void index_close(Keeps* k);
#endif
