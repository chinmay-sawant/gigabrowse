#ifndef INSPECT_TEXT_H
#define INSPECT_TEXT_H
#include "base.h"

typedef struct IPlace {
    int line, col;
} IPlace;

typedef struct IText {
    char* text;
    VEC(u32) lines;
    VEC(IPlace) from;
} IText;

void itext_plain(IText* t, Str s);
void itext_nice(IText* t, Str s, bool css);
void itext_free(IText* t);
int itext_count(const IText* t);
Str itext_at(const IText* t, int line);
IPlace itext_place(const IText* t, int line);
int itext_line_of(const IText* t, IPlace p);

typedef struct IMap IMap;

IMap* imap_parse(Str json);
void imap_free(IMap* m);
int imap_files(const IMap* m);
Str imap_name(const IMap* m, int file);
Str imap_text(const IMap* m, int file);
bool imap_to(const IMap* m, IPlace script, int* file, IPlace* out);
bool imap_from(const IMap* m, int file, int line, IPlace* out);
#endif
