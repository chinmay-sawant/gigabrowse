#ifndef PAINT_H
#define PAINT_H
#include "layout.h"
typedef struct SvgDoc SvgDoc;

#define SMALL_PICTURE 40

typedef struct PaintMark {
    u32 from, to;
    Atom name;
} PaintMark;

typedef struct ControlLook ControlLook;

typedef struct PaintHooks {
    void* ud;
    void (*replaced)(void* ud, Element* e, Canvas* c, Rect content);
    bool (*control)(void* ud, Element* e, Box* b, Canvas* c, Rect border_box);
    void (*control_look)(void* ud, Element* e, const Box* b, ControlLook* out);
    Surface* (*image)(void* ud, const CssImage* img, f32* w, f32* h, f32* ratio);
    bool (*selection)(void* ud, Box* text, u32* a, u32* b);
    f32 (*scrollbar)(void* ud, Box* b, int axis, bool* hot);
    SvgDoc* (*vector)(void* ud, const CssImage* img);
    SvgDoc* (*external)(void* ud, Str url);
    int (*highlights)(void* ud, Box* text, PaintMark* out, int max);
    bool (*instead)(void* ud, Box* text, Canvas* c, Rect at, Color ink);
} PaintHooks;

typedef struct PaintOpts {
    const PaintHooks* hooks;
    f32 scale;
    Rect clip;
    f32 scroll_x, scroll_y;
    bool caret_on;
    Rect caret;
    Color caret_color;
    Box* focus;
    bool darken;
    bool paged;
    bool spare;
    bool apart;
} PaintOpts;

typedef struct PaintPart {
    const void* id;
    int pseudo;
    Rect ink;
    Mat m;
    f32 alpha;
    Rect clip;
    const struct Layer* layer;
} PaintPart;

enum { PAINT_PARTS = 64 };

typedef struct PartTracks PartTracks;

int paint_parts(Layout* l, const PaintOpts* o, PartTracks* t, f64 now, Rect late,
                PaintPart out[PAINT_PARTS], int* late_part, f64* again);
void paint_page_part(Layout* l, Canvas* c, const PaintOpts* o, const PaintPart* part, int i,
                     f32 scale, f32 x, f32 y);
PartTracks* part_tracks_new(void);
void part_tracks_free(PartTracks* t);
void part_tracks_pause(PartTracks* t, f64 now);
void part_painted(PartTracks* t, const PaintPart* part, bool again, f64 now);

f64 paint_kept_wake(void);
bool paint_kept_trim(f64 now);
void paint_trim(f64 now);
void paint_page(Layout* l, Canvas* c, const PaintOpts* o);

typedef struct ElementShot {
    f32 w, h;
    Mat m;
    Rect ink;
} ElementShot;

bool paint_shot_of(Layout* l, const Element* e, const PaintOpts* o, ElementShot* out);
void paint_shot(Layout* l, Canvas* c, const Element* e, const PaintOpts* o);
void paint_named(Layout* l, void (*each)(void* ud, Element* e), void* ud);
bool paint_float_shape(const PaintHooks* h, struct FloatShape* s);
void paint_invalidate(Layout* l, Box* b);

typedef struct Hit {
    Node* node;
    Box* box;
    f32 x, y;
    Element* scrollbar;
    int scrollbar_axis;
} Hit;

Hit hit_test(Layout* l, f32 page_x, f32 page_y);
void hit_test_all(Layout* l, f32 page_x, f32 page_y, void (*cb)(void*, Element*), void* ud);
bool paint_scrollbar(Box* b, int axis, Rect* track, Rect* thumb, bool* classic);
void svg_paint(Element* svg, StyleEngine* se, FontSet* fs, Canvas* c, Rect viewport);
bool svg_size(Element* svg, ReplacedInfo* out);
Str svg_href(const Element* e);
Surface* svg_render_image(Str source, f32 w, f32 h, f32 scale);
bool svg_image_size(Str source, ReplacedInfo* out);

size_t svg_images_forget(void);

SvgDoc* svg_doc_new(Str source, Str fragment);
void svg_doc_free(SvgDoc* d);
SvgDoc* svg_doc_lend(SvgDoc* d);
Element* svg_doc_root(SvgDoc* d);
bool svg_doc_size(SvgDoc* d, ReplacedInfo* out);
void svg_doc_paint(SvgDoc* d, Canvas* c, Rect dst);
Surface* svg_doc_raster(SvgDoc* d, int pw, int ph, f32 w, f32 h, Tone tone, bool* own);

typedef struct SvgHooks {
    void* ud;
    Surface* (*image)(void* ud, const CssImage* img, f32* w, f32* h, f32* ratio);
    SvgDoc* (*external)(void* ud, Str url);
    void (*foreign)(void* ud, Element* fo, Canvas* c, Rect box);
} SvgHooks;

typedef struct SvgEnv {
    StyleEngine* se;
    FontSet* fs;
    const SvgHooks* hooks;
    Rect viewport;
    bool clipped;
} SvgEnv;

void svg_paint_env(Element* svg, const SvgEnv* env, Canvas* c);
Element* svg_hit(Element* svg, const SvgEnv* env, f32 x, f32 y, void (*all)(void* ud, Element* e),
                 void* ud);
typedef struct SvgGroup SvgGroup;
SvgGroup* svg_group_begin(Element* e, const ComputedStyle* cs, const SvgEnv* env, Canvas* c,
                          Rect box, Canvas** inner);
void svg_group_end(SvgGroup* g);
bool svg_mask_layer(Element* e, const ComputedStyle* cs, const SvgEnv* env, Surface* s, Mat m,
                    Rect box, int i);
bool svg_mask_luminance(const ComputedStyle* cs, int i);
void surface_luminance_to_alpha(Surface* s);

enum { SVG_BOX_FILL = 1, SVG_BOX_STROKE = 2, SVG_BOX_MARKERS = 4, SVG_BOX_CLIPPED = 8 };

bool svg_bbox(Element* e, const SvgEnv* env, int parts, Rect* out);
bool svg_ctm(Element* e, const SvgEnv* env, bool screen, Mat* out);
bool svg_shape_path(Element* e, const SvgEnv* env, Path* out);
f32 svg_total_length(Element* e, const SvgEnv* env);
bool svg_point_at(Element* e, const SvgEnv* env, f32 dist, Point* out);
bool svg_in_fill(Element* e, const SvgEnv* env, f32 x, f32 y);
bool svg_in_stroke(Element* e, const SvgEnv* env, f32 x, f32 y);

typedef struct SvgChar {
    Point start, end;
    Rect extent;
    f32 rotate, advance;
} SvgChar;

SvgChar* svg_text_chars(Element* e, const SvgEnv* env, int* n);

Rect paint_view_box(const ComputedStyle* cs, f32 w, f32 h);
Rect paint_whole_of(Rect part, Rect d, f32 w, f32 h);

void paint_scrollbar_part(Canvas* c, const Box* b, int axis, Rect track, Rect thumb, bool classic,
                          bool hot, f32 alpha);
void paint_focus_ring(Canvas* c, Rect r, const f32 radii[8], const ComputedStyle* cs);

enum {
    LOOK_DISABLED = 1,
    LOOK_HOVER    = 2,
    LOOK_ACTIVE   = 4,
    LOOK_CHECKED  = 8,
    LOOK_MIXED    = 16,
    LOOK_NO_ARROW = 32
};

typedef struct ControlLook {
    u32 state;
    f32 value;
    u8 level;
    Color color;
    f64 time;
} ControlLook;

bool paint_control(Canvas* c, const Element* e, const Box* b, Rect border_box,
                   const ControlLook* look);
bool paint_has_inside(const Element* e, const ComputedStyle* cs);
void paint_control_inside(Canvas* c, const Element* e, const Box* b, Rect border_box,
                          const ControlLook* look);
void paint_control_look(const Element* e, const Box* b, ControlLook* out);
void paint_checkbox(Canvas* c, Rect r, const ComputedStyle* cs, u32 state);
void paint_radio(Canvas* c, Rect r, const ComputedStyle* cs, u32 state);
void paint_button(Canvas* c, Rect r, const ComputedStyle* cs, u32 state);
void paint_field(Canvas* c, Rect r, const ComputedStyle* cs, u32 state);
void paint_select_arrow(Canvas* c, Rect border_box, const ComputedStyle* cs, u32 state);
void paint_progress(Canvas* c, Rect r, const ComputedStyle* cs, f32 value, f64 time, bool vertical);
void paint_meter(Canvas* c, Rect r, const ComputedStyle* cs, f32 value, u8 level, bool vertical);
#endif
