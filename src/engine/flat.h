#ifndef ENGINE_FLAT_H
#define ENGINE_FLAT_H
#include "input.h"

typedef enum { SEG_TEXT, SEG_BR, SEG_OBJECT } SegKind;

typedef struct Seg {
    Node* n;
    u32 at, len, dom;
    u8 kind;
} Seg;

typedef struct Flat {
    Buf text;
    VEC(Seg) segs;
} Flat;

typedef struct FlatPlace {
    Node* n;
    u32 at;
    bool child;
} FlatPlace;

enum { FLAT_COPY = 1, FLAT_FIND = 2, FLAT_EDIT = 4 };

void flat_build(View* v, Node* root, int flags, Flat* f);
void flat_free(Flat* f);
u32 flat_of(const Flat* f, DomPoint p, bool end);
FlatPlace flat_place(const Flat* f, u32 at, bool end);
DomPoint flat_place_point(FlatPlace p);
DomPoint flat_point(const Flat* f, u32 at, bool end);
#define OBJ_CHAR "\xEF\xBF\xBC"
#endif
