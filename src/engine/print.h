#ifndef ENGINE_PRINT_H
#define ENGINE_PRINT_H
#include "internal.h"

typedef struct PrintSheet {
    bool known, blank;
    Atom name;
    PageStyle st;
    f32 w, h;
    Rect box;
    Rect area;
    int page, pages;
    const CounterOp* count;
    int ncount;
} PrintSheet;

struct Print {
    View* v;
    PrintSetup set;
    Str date;
    bool file;
    bool laid, held;
    f32 scale;
    f32 w, h;
    Atom first;
    f32 sx, sy;
    bool scrolled;
    VEC(PrintSheet) sheets;
    Arena mem;
};

void print_file_lay(struct Print* pr);
void print_file_paint(struct Print* pr, int i, Canvas* c, f32 density);
bool print_file_pdf(struct Print* pr, const bool* wanted, Buf* out);
PrintSheet* print_sheet(struct Print* pr, int i, Atom name, bool blank);
void print_sheets_free(struct Print* pr);
void print_count(struct Print* pr, int n);
void print_furniture(struct Print* pr, int i, Canvas* c);
f32 print_no_scrollbar(void* ud, Box* b, int axis, bool* hot);
#endif
