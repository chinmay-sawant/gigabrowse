#ifndef PDF_H
#define PDF_H
#include "gfx.h"

#define PDF_UNITS 4

typedef struct PdfDoc PdfDoc;

typedef struct PdfInfo {
    Str title, lang;
    f64 created;
    Str (*jpeg)(void* ud, const Surface* s);
    bool (*lossy)(void* ud, const Surface* s);
    void* ud;
} PdfInfo;

PdfDoc* pdf_new(const PdfInfo* info);
Canvas* pdf_page(PdfDoc* d, f32 w, f32 h);
void pdf_link(PdfDoc* d, Rect r, Str url);
void pdf_link_to(PdfDoc* d, Rect r, int page, f32 y);
void pdf_outline(PdfDoc* d, int level, Str title, int page, f32 y);
void pdf_finish(PdfDoc* d, Buf* out);
void pdf_free(PdfDoc* d);
#endif
