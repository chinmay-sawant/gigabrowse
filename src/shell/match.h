#ifndef SHELL_MATCH_H
#define SHELL_MATCH_H
#include "base.h"

#define WORDS_MAX 12

typedef struct Pairs {
    u64 bits[4];
} Pairs;

typedef struct Words {
    Buf text;
    Str w[WORDS_MAX];
    int n;
    Pairs pairs;
    Str site;
    Buf scratch, decoded;
} Words;

void words_fold(Str s, Buf* out);
void words_parse(Words* q, Str typed);
void words_free(Words* q);
void words_fold(Str s, Buf* out);
#define WORDS_BEST 10
f32 words_score(Words* q, Str title, Str url);
bool words_may(Words* q, Pairs* have, const char* title, const char* url);
bool words_next(const Words* q, Str s, size_t from, size_t* a, size_t* b);
#endif
