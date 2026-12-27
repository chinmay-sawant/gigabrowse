#ifndef PDFREAD_H
#define PDFREAD_H
#include "gfx.h"

typedef struct PdfFile PdfFile;

typedef enum { PDF_OK, PDF_DAMAGED, PDF_LOCKED } PdfStatus;

struct PdfElsewhere;
void pdf_set_elsewhere(const struct PdfElsewhere* e);

PdfFile* pdf_open(Buf* data, PdfStatus* status);
bool pdf_unlock(PdfFile* d, Str password);
void pdf_close(PdfFile* d);
Str pdf_bytes(const PdfFile* d);
Str pdf_title(PdfFile* d);
int pdf_page_count(const PdfFile* d);
void pdf_page_size(const PdfFile* d, int page, f32* w, f32* h);

typedef struct PdfRender PdfRender;
PdfRender* pdf_render_new(PdfFile* d, int page, Mat m, Surface* target);
bool pdf_render_step(PdfRender* r, f64 max_ms);
void pdf_render_free(PdfRender* r);

typedef struct PdfChar {
    u32 off;
    Rect r;
} PdfChar;

typedef struct PdfText {
    Buf text;
    PdfChar* c;
    int n;
} PdfText;

PdfText* pdf_text(PdfFile* d, int page);
void pdf_text_free(PdfText* t);

typedef struct PdfDest {
    int page;
    f32 x, y;
    Str uri;
} PdfDest;

typedef struct PdfLink {
    Rect r;
    PdfDest to;
} PdfLink;

int pdf_links(PdfFile* d, int page, PdfLink* out, int max);

typedef struct PdfOutline {
    Str title;
    int level;
    PdfDest to;
} PdfOutline;

int pdf_contents(PdfFile* d, const PdfOutline** out);

typedef enum { PDF_FIELD_TEXT, PDF_FIELD_CHECK, PDF_FIELD_RADIO, PDF_FIELD_CHOICE } PdfFieldKind;

typedef struct PdfField {
    PdfFieldKind kind;
    Rect r;
    u32 id;
    u32 widget;
    Str value;
    Str on;
    const Str* options;
    int noptions;
    int max_len;
    f32 size;
    int align;
    bool multiline, password, read_only, editable, list;
} PdfField;

int pdf_fields(PdfFile* d, int page, PdfField* out, int max);
void pdf_set_field(PdfFile* d, u32 id, Str value);
bool pdf_changed(const PdfFile* d);
bool pdf_save(PdfFile* d, Buf* out);

typedef struct PdfElsewhere {
    void* (*open)(Buf* data, PdfStatus* status);
    bool (*unlock)(void* d, Str password);
    void (*close)(void* d);
    Str (*bytes)(const void* d);
    Str (*title)(void* d);
    int (*pages)(const void* d);
    void (*size)(const void* d, int page, f32* w, f32* h);
    void* (*draw)(void* d, int page, Mat m, Surface* target);
    bool (*draw_step)(void* r, f64 max_ms);
    void (*draw_free)(void* r);
    void (*text)(void* d, int page, PdfText* out);
    int (*links)(void* d, int page, PdfLink* out, int max);
    int (*contents)(void* d, const PdfOutline** out);
    int (*fields)(void* d, int page, PdfField* out, int max);
    void (*set_field)(void* d, u32 id, Str value);
    bool (*changed)(const void* d);
    bool (*save)(void* d, Buf* out);
} PdfElsewhere;
#endif
