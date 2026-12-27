#ifndef PDF_INTERNAL_H
#define PDF_INTERNAL_H
#include "image.h"
#include "pdf.h"
#include "text.h"
#include <math.h>

#define POINTS 0.75f

typedef struct Obj {
    size_t at;
    int packed;
} Obj;

typedef struct Pen {
    u32 fill, line;
    int gs;
    f32 width, miter;
    u8 cap, join, mode;
    u64 dash;
    int font;
    f32 font_size, bold;
} Pen;

typedef struct Level {
    bool open;
    size_t clips;
    Pen was;
} Level;

typedef struct Stream {
    Buf b, clips;
    VEC(Level) levels;
    Pen pen;
    f32 opacity;
    Blend blend;
    bool veil;
} Stream;

typedef struct PdfGlyph {
    u32 gid;
    f32 adv;
    Str text;
} PdfGlyph;

typedef struct PdfFont {
    const Font* f;
    int obj;
    VEC(PdfGlyph) glyphs;
    VEC(Str) code;
    Map cids;
    f32 box[4];
    Str name;
} PdfFont;

typedef struct PdfImage {
    u64 hash;
    int w, h, obj, orientation;
    bool smooth, veil;
    f32 part;
} PdfImage;

typedef struct PdfState {
    f32 alpha;
    Blend blend;
    int mask;
    bool inverse;
    int obj;
} PdfState;

typedef struct Mark {
    Rect r;
    Str url;
    int page;
    f32 y;
} Mark;

typedef struct PdfPage {
    int obj;
    f32 w, h;
    VEC(Mark) links;
    Buf used[4];
    VEC(int) seen;
    int contents, resources;
} PdfPage;

typedef struct Head {
    int level, page, obj;
    Str title;
    f32 y;
} Head;

struct PdfDoc {
    PdfInfo info;
    Buf file, pack;
    VEC(Obj) objs;
    VEC(int) waiting;
    VEC(size_t) waiting_at;
    VEC(PdfPage) pages;
    VEC(Stream) streams;
    VEC(PdfFont*) fonts;
    VEC(PdfImage) images;
    VEC(PdfState) states;
    VEC(Head) heads;
    Arena a;
    CanvasSink sink;
    Canvas* canvas;
    Mat base;
};

enum { USED_FONT, USED_OBJECT, USED_STATE, USED_SHADING, USED_KINDS };

int obj_new(PdfDoc* d);
void obj_put(PdfDoc* d, int n, Str dict);
void obj_stream(PdfDoc* d, int n, Str dict, Str data);
void obj_stream_raw(PdfDoc* d, int n, Str dict, Str data);
void obj_text(Buf* b, Str s);
void obj_end(PdfDoc* d, int catalog, int info);
void put_num(Buf* b, f32 v);
void put_fine(Buf* b, f32 v);
void put_nums(Buf* b, const f32* v, int n);

void page_use(PdfDoc* d, int kind, int obj);
Stream* stream_top(PdfDoc* d);
void stream_free(Stream* s);
void sink_init(PdfDoc* d);
void cut(PdfDoc* d, const Path* p, Mat m, bool evenodd);

int form_put(PdfDoc* d, Str content, Rect box, const char* cs);
Rect page_box(const PdfDoc* d);

void grad_fill(PdfDoc* d, const Path* p, Mat m, bool evenodd, const Paint* paint, Mat paint_m,
               f32 alpha, Blend blend);

PdfImage image_put(PdfDoc* d, const Surface* s, bool smooth, f32 width);

PdfFont* font_of(PdfDoc* d, const Font* f);
u32 font_cid(PdfDoc* d, PdfFont* pf, u32 gid, Str text);
void font_put(PdfDoc* d, PdfFont* pf);
void font_free(PdfFont* pf);

void pen_state(PdfDoc* d, f32 alpha, Blend blend, int mask, bool inverse);
Blend veil_blend(PdfDoc* d, Blend blend);
void put_path(Buf* b, const Path* p, Mat m);
void put_mat(Buf* b, Mat m);
#endif
