#ifndef SHELL_PRINT_H
#define SHELL_PRINT_H
#include "printer.h"
#include "shell.h"

typedef enum {
    PF_PLACE,
    PF_PAGES,
    PF_COPIES,
    PF_SIDES,
    PF_PAPER,
    PF_TURN,
    PF_SCALE,
    PF_FIT,
    PF_MARGINS,
    PF_TOP,
    PF_RIGHT,
    PF_BOTTOM,
    PF_LEFT,
    PF_HEADERS,
    PF_GROUNDS,
    PF__N
} PrintField;

typedef struct SheetView {
    Element *el, *box;
    Surface* pic;
    f32 w, h;
} SheetView;

typedef enum { PRINT_NOTHING, PRINT_CANCEL, PRINT_GO } PrintWant;

typedef struct Printing {
    App* of_app;
    Tab* t;
    Page *under, *of;
    Page* page;
    Document* doc;
    bool modal;
    bool ready;
    bool stale;
    bool seen;
    f64 came;
    f64 until;
    f64 relay;
    u8 want;
    int then;
    PrintSetup set;
    char date[64];
    Buf range;
    bool bad;
    int copies, place;
    int nwanted, left;
    bool writing;
    Buf to, pdf;
    VEC(SheetView) sheets;
    VEC(bool) wanted;
    PrinterList printers;
    Element *field[PF__N], *desk, *count, *go, *own, *only_paper, *trouble, *fields;
    f32 fitted;
} Printing;

typedef struct Paper {
    const char* name;
    f32 w, h;
    bool inches;
} Paper;

bool print_build(Printing* q, Page* pg, Document* d);
void print_sheets_made(Printing* q);
void print_marks(Printing* q);
void print_draw(Printing* q);
void print_clear(Printing* q);
void print_offer(Printing* q);
const Paper* print_paper(void);
bool print_range(Str s, int n, bool* out);
void print_wish(Printing* q, PrintWant want);
void print_save(Printing* q, const char* path);
const PrinterOps* print_ops(void);
#endif
