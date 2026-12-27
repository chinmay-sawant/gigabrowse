#ifndef SHELL_EXPORT_H
#define SHELL_EXPORT_H
#include "article.h"
#include "engine.h"
#include "pack.h"

enum { EXPORT_TEXT_MOST = 32 << 20, EXPORT_CELLS_MOST = 2 << 20, EXPORT_COLS_MOST = 4096 };

#define URL_BEGINS '\1'
#define URL_ENDS '\2'

enum { MD_BOLD = 1, MD_ITALIC = 2, MD_STRIKE = 4, MD_SUB = 8, MD_SUP = 16 };

typedef enum { PIECE_TEXT, PIECE_CODE, PIECE_RAW, PIECE_PIC, PIECE_BREAK } PieceKind;

typedef struct Piece {
    u8 kind, style;
    u8 outer;
    u32 link;
    u32 at, n;
    u32 src;
} Piece;

typedef struct MdLine {
    VEC(Piece) v;
    Buf text;
    VEC(Str) urls;
    bool space, broke;
    u32 last;
} MdLine;

typedef enum { LINE_PARA, LINE_HEAD, LINE_CELL } LineForm;

u32 line_url(MdLine* l, Str url);
void line_text(MdLine* l, PieceKind kind, Str s, u8 style, u32 link);
void line_raw(MdLine* l, Str s, u8 style, u32 link);
void line_box(MdLine* l, bool on);
void line_pic(MdLine* l, Str alt, u32 src, u32 link);
void line_break(MdLine* l);
bool line_empty(const MdLine* l);
void line_put(MdLine* l, LineForm form, Buf* out);
void line_plain(MdLine* l, Buf* out);
void line_free(MdLine* l);
void line_escape(Str s, LineForm form, Buf* out);

typedef struct ExportRange {
    DomPoint a, b;
} ExportRange;

bool export_article(Document* d, bool asked, ArtInfo* info, Buf* out, bool* much);
bool export_whole(Document* d, Buf* out, bool* much);
bool export_range(Document* d, const ExportRange* r, Buf* out, bool* much);
bool export_hidden(const Element* e);
void export_without_fields(bool on);

typedef struct GridCell {
    Str text;
    u32 row, col, rows, cols;
    bool head;
    Element* e;
} GridCell;

typedef struct Grid {
    Arena mem;
    VEC(GridCell) v;
    u32 rows, cols;
    u32 heads;
    u32 total;
    bool rtl, much;
    Str caption;
} Grid;

bool grid_is_table(const Element* e);
void grid_read(Grid* g, Element* table);
void grid_texts(Grid* g, Document* d);
void grid_free(Grid* g);

typedef struct GridWalk {
    const Grid* g;
    size_t next;
    int* at;
    u32* until;
} GridWalk;

void grid_walk(GridWalk* w, const Grid* g);
void grid_row(GridWalk* w, u32 row);
void grid_walk_free(GridWalk* w);
bool grid_put_csv(const Grid* g, Buf* out);
bool grid_put_json(const Grid* g, Buf* out);
void grid_put_tabs(const Grid* g, Buf* out);
void grid_put_html(const Grid* g, Buf* out);
void cell_text(Document* d, Element* cell, Buf* out);

typedef enum {
    EXPORT_PAGE,
    EXPORT_ARTICLE,
    EXPORT_SELECTION,
    EXPORT_TABLE,
    EXPORT_KINDS
} ExportWhat;

typedef enum { EXPORT_DONE, EXPORT_NOTHING, EXPORT_MUCH, EXPORT_STATES } ExportState;

typedef struct Export {
    u32 ticket;
    ExportWhat what;
    ExportState state;
    bool article;
    Str title, byline, date;
    Str text;
    Grid grid;
    Buf hold;
    ArtInfo info;
} Export;

void export_make(Page* p, ExportWhat what, Export* out);
void export_pack(Pack* p, Export* e);
void export_free(Export* e);
void export_asked(Page* p, Str ask);
void export_ask(u32 ticket, ExportWhat what, Buf* out);

bool export_finish(Str text, size_t* at, Str from, f64 budget, Buf* out);
void export_head(const Export* e, Str title, Str url, Buf* out);
bool export_dump(Page* p, Buf* out);
#endif
