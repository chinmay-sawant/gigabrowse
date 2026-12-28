#ifndef SHELL_KEEP_FIND_H
#define SHELL_KEEP_FIND_H
#include "keeps.h"
#include "match.h"

typedef struct KeepQuery {
    Buf typed;
    Words words;
    Str site, in;
    int kind;
    f64 before, after;
    bool unread, noted, marked, copied;
    bool some;
    Buf hold;
} KeepQuery;

typedef enum { FOUND_NAME, FOUND_NOTE, FOUND_HIGH, FOUND_TEXT } FoundIn;

typedef struct KeepHit {
    int mark;
    Keep* keep;
    f32 score;
    FoundIn in;
    char* passage;
} KeepHit;

typedef VEC(KeepHit) KeepHits;

void keep_query_parse(KeepQuery* q, Str typed);
void keep_query_free(KeepQuery* q);
void keep_query_in(Buf* out, Str name);
bool keep_meets(const KeepQuery* q, int i, const Keep* x);
bool keep_unread(const Keep* x);
void keeps_search(Str typed, size_t most, size_t passages, KeepHits* out);
void keep_hits_free(KeepHits* h);
bool keep_passage(KeepQuery* q, KeepHit* h);
void keep_plain(Str markdown, Buf* out);
#endif
