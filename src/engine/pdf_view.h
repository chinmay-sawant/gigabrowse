#ifndef ENGINE_PDF_VIEW_H
#define ENGINE_PDF_VIEW_H
#include "controls.h"
#include "input.h"
#include "pdfread.h"

#define PDF_BAR 44.f
#define PDF_SIDE 200.f
#define PDF_GAP 12.f

typedef struct PdfInput {
    Element* e;
    PdfFieldKind kind;
    u32 id;
    Str on, was;
} PdfInput;

typedef struct PdfSlot {
    int page;
    Element *el, *canvas, *detail, *layer, *marks;
    Surface *s, *ds;
    f32 scale;
    Rect region;
    f32 dscale;
    bool filled;
    PdfText* text;
    VEC(PdfInput) inputs;
} PdfSlot;

typedef struct PdfThumb {
    int page;
    Element *el, *canvas;
    Surface* s;
} PdfThumb;

typedef enum { JOB_NONE, JOB_PAGE, JOB_DETAIL, JOB_THUMB } PdfJobKind;

typedef struct PdfJob {
    PdfJobKind kind;
    int page;
    PdfRender* r;
    Surface* s;
    Rect region;
    f32 scale;
    f64 since;
    bool shown;
} PdfJob;

typedef struct PdfHit {
    u32 from, to;
} PdfHit;

typedef struct PdfHits {
    VEC(PdfHit) v;
    bool seen;
    Str text;
} PdfHits;

typedef struct PdfFind {
    Buf text;
    bool match_case;
    PdfHits* pages;
    int left;
    int page, i;
    int seek;
    int from;
} PdfFind;

typedef enum { FIT_AUTO, FIT_WIDTH, FIT_PAGE, FIT_NONE } PdfFit;

typedef enum {
    PDF_B_SIDE,
    PDF_B_OUT,
    PDF_B_IN,
    PDF_B_FIT,
    PDF_B_TURN,
    PDF_B_PRINT,
    PDF_B_SAVE,
    PDF_B_PAGES,
    PDF_B_OUTLINE,
    PDF_B_OPEN,
    PDF_B_COUNT
} PdfButton;

typedef struct PdfView {
    PdfFile* doc;
    PdfStatus status;
    int n;
    f64* top;
    Element *heading, *body, *bar, *title, *mid, *number, *count, *percent, *side, *thumbs,
        *outline, *pages, *box, *password, *btn[PDF_B_COUNT];
    PdfFit fit;
    f32 zoom;
    int turn;
    bool side_open, bar_off, ticking;
    bool own;
    bool lost;
    VEC(Surface*) left;
    bool follow;
    f32 w, h, dpr, page_zoom;
    int current;
    VEC(PdfSlot*) slots;
    VEC(PdfThumb*) small;
    PdfJob job;
    PdfFind find;
} PdfView;

Element* pdf_add(View* v, Element* parent, Atom tag, const char* cls);
void pdf_place(View* v, Element* e, Rect r);
Mat pdf_page_mat(const PdfView* o, int page, f32 zoom);
void pdf_page_box(const PdfView* o, int page, f32 zoom, f32* w, f32* h);
Rect pdf_window(const View* v, const PdfSlot* s);
void pdf_goto(View* v, int page, f32 x, f32 y);
void pdf_take(View* v, Node* n);
void pdf_wake(View* v);

bool pdf_paint_step(View* v, f64 ms);
void pdf_job_drop(View* v);
void pdf_slot_free(View* v, PdfSlot* s);
void pdf_thumb_free(View* v, PdfThumb* t);
int pdf_view_sheets(const View* v);
void pdf_view_print(View* v, int page, Canvas* c, Rect into, f32 density);

void pdf_fill(View* v, PdfSlot* s);
void pdf_href(const PdfDest* to, Buf* out);
void pdf_poll(View* v);
void pdf_marks(View* v, PdfSlot* s);
bool pdf_find_step(View* v, f64 until);
void pdf_find_free(PdfView* o);
#endif
