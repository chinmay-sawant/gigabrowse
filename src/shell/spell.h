#ifndef SHELL_SPELL_H
#define SHELL_SPELL_H
#include "shell.h"

enum { SPELL_WORD = 64, SPELL_GUESSES = 5 };

typedef struct SpellSource {
    bool (*check)(u32 ticket, Str text);
    int (*guess)(Str word, char out[][SPELL_WORD], int max);
    void (*learn)(Str word);
    void (*ignore)(Str word);
} SpellSource;

extern const SpellSource spell_macos;
extern const SpellSource* spell_source;

void spell_ask(void* ud, u32 ticket, Str text);
void spell_answer(u32 ticket, const SpellSpan* bad, size_t n);
void spell_switch(bool on);

enum { SPELL_ITEMS = SPELL_GUESSES + 3 };

int spell_items(Str word, int first, MenuItem out[SPELL_ITEMS]);
void spell_run(Page* p, Str word, int item);
#endif
