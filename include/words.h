#ifndef WORDS_H
#define WORDS_H
#include "base.h"
#include <time.h>

typedef struct Language {
    const char *tag, *name;
    bool rtl, checked;
} Language;

enum { LANGUAGES = 8 };

extern const Language words_languages[LANGUAGES];

void words_use(Str tags);
void words_for_phone(bool phone);
const Language* words_language(void);
void words_here(const char* literal);

const char* tr(const char* english) __attribute__((format_arg(1)));
const char* trn(u64 n, const char* one, const char* other)
    __attribute__((format_arg(2), format_arg(3)));
Str tr_text(Str s);

void words_count(Buf* b, u64 n);
size_t words_time(char* out, size_t cap, const char* form, const struct tm* at)
    __attribute__((format(strftime, 3, 0)));

#endif
