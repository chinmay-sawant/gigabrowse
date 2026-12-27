#ifndef PDF_RENDER_H
#define PDF_RENDER_H
#include "internal.h"

#define MAX_FRAMES 32
#define MAX_CHILDREN 8
#define MAX_STATES 512
#define MAX_ARGS 64

typedef struct Ink {
    ColorSpace* cs;
    f32 c[MAX_COMPONENTS];
    Color color;
    Obj pattern;
} Ink;

typedef struct GState {
    Mat ctm;
    Ink fill, stroke;
    f32 fill_alpha, stroke_alpha;
    Blend blend;
    f32 width, miter;
    u8 cap, join;
    f32 dash[16];
    int ndash;
    f32 dash_off;
    PdfFont* font;
    f32 size, char_space, word_space, scale, leading, rise;
    int mode;
    bool masked;
    bool mask_own;
    u32 mask_id;
    Obj mask;
    Mat mask_ctm;
    Blend mask_blend;
} GState;

typedef struct Frame {
    Buf data;
    size_t at;
    Obj resources;
    size_t base;
    Mat ctm;
    bool layer;
    u32 num;
} Frame;

struct PdfRender {
    PdfFile* d;
    void* there;
    int page;
    Canvas* c;
    Surface* target;
    Rect all;
    GState gs;
    VEC(GState) stack;
    VEC(Frame) frames;
    Arena mem;
    Obj arg[MAX_ARGS];
    int nargs;
    Path path;
    f32 px, py;
    int clip;
    Mat tm, tlm;
    Path text_clip;
    bool colorless;
    u32 masks;
    int depth;
    VEC(ColorSpace*) spaces;
    VEC(bool) marks;
    int hidden;
    u32 next_annot;
    bool started;
    f64 spent;
    GlyphSink* sink;
    void* sink_ud;
};

typedef struct PdfRender Render;

void render_init(Render* r, PdfFile* d, Canvas* c, Rect all, Mat ctm);
void render_done(Render* r);
void render_child(Render* parent, Render* r, Canvas* c, Rect all, Mat ctm);
void render_run(Render* r);
bool push_stream(Render* r, Obj stream, Obj resources, bool layer);
void state_save(Render* r);
void state_restore(Render* r);
void state_ctm(Render* r);
void state_ink(Render* r, bool stroke);
void set_space(Render* r, Ink* ink, Obj o);
void ink_update(Ink* ink);
void ink_device(Render* r, Ink* ink, int n);
Obj resource(Render* r, const char* kind, Obj name);

void draw_xobject(Render* r, Obj name);
void draw_form(Render* r, Obj form, Mat m);
void draw_inline_image(Render* r, Obj dict, Str data);
void draw_annotation(Render* r, Obj ref);
void mask_open(Render* r, Obj mask);
void mask_close(Render* r);
void mask_flush(Render* r, Blend next);
void mask_change(Render* r, Obj mask);
void pattern_fill(Render* r, const Ink* ink, bool stroke);
bool content_hidden(Render* r, Obj oc);

void path_op(Render* r, const char* op);
void paint_path(Render* r, bool fill, bool stroke, bool evenodd);
void fill_with(Render* r, const Path* p, bool evenodd, const Ink* ink, bool stroke);
void stroke_with(Render* r, const Path* p);

void show_string(Render* r, Str s);
void show_array(Render* r, Obj a);
void text_end(Render* r);
#endif
