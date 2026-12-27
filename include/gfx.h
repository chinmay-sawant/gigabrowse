#ifndef GFX_H
#define GFX_H
#include "base.h"
#include <math.h>

typedef struct Rect {
    f32 x, y, w, h;
} Rect;

typedef struct Point {
    f32 x, y;
} Point;

typedef struct Color {
    f32 r, g, b, a;
} Color;

typedef struct Mat {
    f32 a, b, c, d, e, f;
} Mat;

#define MAT_ID ((Mat){1, 0, 0, 1, 0, 0})
Mat mat_mul(Mat m, Mat n);
bool mat_invert(Mat m, Mat* out);
Point mat_apply(Mat m, f32 x, f32 y);
Rect mat_rect(Mat m, Rect r);

/**
 * Tell whether a rect has no area; NaN counts as empty.
 * @param r (Rect)
 * @return (bool)
 */
static inline bool rect_empty(Rect r) { return !(r.w > 0 && r.h > 0); }

/**
 * Round to whole device pixels. An edge that is meant to be on half a pixel may come out a little
 * less, depending on where the canvas begins: it goes up all the same, so that a picture kept of a
 * part of a page has the pixels of the page.
 * @param v (f32)
 * @return (f32)
 */
static inline f32 gfx_round(f32 v) { return floorf(v + 0.5f + 1 / 256.f); }

Rect rect_union(Rect a, Rect b);
Rect rect_intersect(Rect a, Rect b);

typedef enum { PATH_MOVE, PATH_LINE, PATH_QUAD, PATH_CUBIC, PATH_CLOSE } PathVerb;

typedef struct Path {
    VEC(u8) verbs;
    VEC(Point) pts;
} Path;

void path_move(Path* p, f32 x, f32 y);
void path_line(Path* p, f32 x, f32 y);
void path_quad(Path* p, f32 cx, f32 cy, f32 x, f32 y);
void path_cubic(Path* p, f32 c1x, f32 c1y, f32 c2x, f32 c2y, f32 x, f32 y);
void path_close(Path* p);
void path_rect(Path* p, Rect r);
void path_rrect(Path* p, Rect r, const f32 radii[8]);
void path_arc(Path* p, f32 cx, f32 cy, f32 rx, f32 ry, f32 rot, f32 a0, f32 a1, bool ccw);
bool path_svg(Path* p, Str d);
void path_append(Path* dst, const Path* src, Mat m);
void path_free(Path* p);
Rect path_bounds(const Path* p);
bool path_contains(const Path* p, f32 x, f32 y, bool evenodd);
f32 path_length(const Path* p);
bool path_point_at(const Path* p, f32 dist, Point* pt, f32* angle);

typedef struct Stroke {
    f32 width, miter;
    u8 cap, join;
    const f32* dash;
    int ndash;
    f32 dash_off;
} Stroke;

enum { CAP_BUTT, CAP_ROUND, CAP_SQUARE, JOIN_MITER = 0, JOIN_ROUND, JOIN_BEVEL };

void path_stroke(const Path* src, const Stroke* s, f32 scale, Path* out);

typedef struct Surface {
    u32* px;
    int w, h, stride;
    bool owns;
    bool frozen, inked;
    u8 held, frames;
    struct Surface* mip;
    struct Scaled* scaled;
    u64 sum;
    size_t mapped;
} Surface;

Surface* surface_new(int w, int h);
void surface_free(Surface* s);
void surface_spares_trim(f64 now);
f64 surface_spares_wake(void);
void surface_freeze(Surface* s);
void surface_prescale(const Surface* s, int w, int h);

typedef enum {
    BLEND_SRC_OVER,
    BLEND_SRC,
    BLEND_CLEAR,
    BLEND_DST_OVER,
    BLEND_SRC_IN,
    BLEND_DST_IN,
    BLEND_SRC_OUT,
    BLEND_DST_OUT,
    BLEND_SRC_ATOP,
    BLEND_DST_ATOP,
    BLEND_XOR,
    BLEND_PLUS,
    BLEND_MULTIPLY,
    BLEND_SCREEN,
    BLEND_OVERLAY,
    BLEND_DARKEN,
    BLEND_LIGHTEN,
    BLEND_COLOR_DODGE,
    BLEND_COLOR_BURN,
    BLEND_HARD_LIGHT,
    BLEND_SOFT_LIGHT,
    BLEND_DIFFERENCE,
    BLEND_EXCLUSION,
    BLEND_HUE,
    BLEND_SATURATION,
    BLEND_COLOR,
    BLEND_LUMINOSITY
} Blend;

typedef struct GradStop {
    f32 pos;
    Color c;
} GradStop;

typedef enum { PAINT_COLOR, PAINT_LINEAR, PAINT_RADIAL, PAINT_CONIC, PAINT_IMAGE } PaintKind;

typedef struct Paint {
    PaintKind kind;
    Color color;
    Point p0, p1;
    f32 r0, r1;
    const GradStop* stops;
    int nstops;
    bool repeat;
    const Surface* image;
    bool tile_x, tile_y;
    bool smooth;
    Mat xf;
} Paint;

/**
 * Return a paint of one colour.
 * @param c (Color)
 * @return (Paint)
 */
static inline Paint paint_color(Color c) {
    return (Paint){.kind = PAINT_COLOR, .color = c, .xf = MAT_ID};
}

typedef struct Filter {
    enum { FILTER_BLUR, FILTER_MATRIX, FILTER_DROP_SHADOW, FILTER_URL } kind;

    f32 v[20];
    Color color;
    Str url;
} Filter;

typedef struct Canvas Canvas;
Canvas* canvas_new(Surface* target);
Canvas* canvas_new_part(Surface* target, Rect r);
void canvas_anchor(Canvas* c, int x, int y);
void canvas_anchored(const Canvas* c, int* x, int* y);
bool canvas_draws(const Canvas* c);
Canvas* canvas_new_recorded(Surface* target);
Canvas* canvas_new_recorded_part(Surface* target, Rect r);
bool canvas_defer(Canvas* c);
void canvas_settle(void);
void canvas_settle_fluid(void);
bool canvas_deferred(const Canvas* c);
void canvas_free(Canvas* c);
void canvas_save(Canvas* c);
void canvas_restore(Canvas* c);
void canvas_set_transform(Canvas* c, Mat m);
void canvas_concat(Canvas* c, Mat m);
Mat canvas_transform(const Canvas* c);
Rect canvas_snap(const Canvas* c, Rect r);
void canvas_clip_rect(Canvas* c, Rect r);
void canvas_clip_path(Canvas* c, const Path* p, bool evenodd);
Rect canvas_clip_bounds(const Canvas* c);
Rect canvas_clip_whole(const Canvas* c);
Rect canvas_clip_device(const Canvas* c);
Rect canvas_layer_device(const Canvas* c);
void canvas_set_blend(Canvas* c, Blend b);
void canvas_set_alpha(Canvas* c, f32 a);
void canvas_clear(Canvas* c, Color col);
void canvas_fill_rect(Canvas* c, Rect r, const Paint* p);
void canvas_fill_path(Canvas* c, const Path* p, bool evenodd, const Paint* paint);
void canvas_stroke_path(Canvas* c, const Path* p, const Stroke* s, const Paint* paint);
void canvas_draw_image(Canvas* c, const Surface* img, Rect src, Rect dst, bool smooth);
void canvas_draw_warped(Canvas* c, const Surface* img, const f64 h[9], Rect dev);
void canvas_draw_path_shadow(Canvas* c, const Path* shape, f32 sigma, Color col, const Path* hole,
                             bool inset);
void canvas_draw_shadow(Canvas* c, Rect r, const f32 radii[8], f32 sigma, Color col,
                        const Path* hole, bool inset);
void canvas_push_layer(Canvas* c, Rect bounds, f32 opacity, Blend blend, const Filter* filters,
                       int nfilters);
void canvas_filter_reach(const Canvas* c, const Filter* f, int n, int* x, int* y);
void canvas_push_backdrop(Canvas* c, Rect bounds, const Filter* filters, int nfilters);
void canvas_draw_backdrop(Canvas* c, int up, Rect bounds, const Filter* filters, int nfilters);
Surface* canvas_copy_backdrop(Canvas* c, int up, Rect bounds, Rect* at);
void canvas_pop_layer(Canvas* c);
bool canvas_cut(Canvas* c, Rect r, Rect* at);
bool canvas_cut_keep(Canvas* c, Rect r, Surface* under, Rect* clip, f32* alpha);
bool canvas_cut_missed(const Canvas* c);
void canvas_pop_layer_masked(Canvas* c, const Surface* mask, Rect mask_dst, bool luminance);
void canvas_flush_layer(Canvas* c, const Surface* mask, Rect mask_dst, Blend next);
Rect canvas_layer_drawn(const Canvas* c);

typedef struct CanvasSum {
    int w, h;
    int nx, ny;
    u64* tiles;
    VEC(Rect) whole;
    int ox, oy;
} CanvasSum;

enum { CANVAS_SUM_RECTS = 8 };

Canvas* canvas_new_sum(CanvasSum* s, int w, int h);
bool surface_stands_in(Surface* s, const Canvas* c, Rect r, const Paint* p);
Canvas* canvas_new_sum_at(CanvasSum* s, int w, int h, int ox, int oy);
u64 canvas_sum_key(const CanvasSum* s);
bool canvas_sum_eq(const CanvasSum* a, const CanvasSum* b);
int canvas_sum_diff(const CanvasSum* was, const CanvasSum* now, Rect out[CANVAS_SUM_RECTS]);
void canvas_sum_each(const CanvasSum* was, const CanvasSum* now, void (*part)(void* ud, Rect r),
                     void* ud);
void canvas_sum_copy(CanvasSum* to, const CanvasSum* from);
void canvas_sum_free(CanvasSum* s);
size_t canvas_sum_room(int w, int h);
void canvas_sum_write(const CanvasSum* s, u8* to);
bool canvas_sum_read(CanvasSum* s, const u8* from, int w, int h, u64 salt);
Rect canvas_sum_area(const CanvasSum* s);
bool canvas_notes(const Canvas* c);
u64 canvas_name(u64 h, const void* data, size_t n);
bool canvas_expect(Canvas* c, Rect r);
bool canvas_note(Canvas* c, Rect r, bool inside, u64 what);

typedef struct Font Font;

typedef struct GlyphPos {
    u32 gid;
    f32 x, y;
} GlyphPos;

void canvas_draw_glyphs(Canvas* c, Font* font, f32 size, const GlyphPos* g, int n,
                        const Paint* paint, f32 synth_bold, f32 synth_skew);
void gfx_drop_font(Font* font);

typedef struct GlyphSource {
    bool (*outline)(Font* f, u32 gid, Path* out);
    int (*color_layers)(Font* f, u32 gid, u32* gids, Color* cols, bool* use_fg, int max);
    Surface* (*bitmap)(Font* f, u32 gid, f32 size, Rect* box_em);
} GlyphSource;

void gfx_set_glyph_source(const GlyphSource* s);
const GlyphSource* gfx_glyph_source(void);
void canvas_set_plain_text(Canvas* c, bool on);

typedef enum { TONE_NONE, TONE_KEEP, TONE_GROUND, TONE_INK, TONE_ICON, TONE_LINE } Tone;

Color tone_color(Tone tone, Color c);
void canvas_set_tone(Canvas* c, Tone tone);
Tone canvas_tone(const Canvas* c);
Tone canvas_retone(Canvas* c, Tone tone);
Tone canvas_tone_ink(Canvas* c, Rect r);

typedef struct GlyphText {
    Str text;
    const u32* cluster;
    size_t stride;
    u32 end;
} GlyphText;

typedef struct CanvasSink {
    void* ud;
    void (*save)(void* ud);
    void (*restore)(void* ud);
    void (*clip)(void* ud, const Path* p, Mat m, bool evenodd);
    void (*fill)(void* ud, const Path* p, Mat m, bool evenodd, const Paint* paint, Mat paint_m,
                 f32 alpha, Blend blend);
    void (*stroke)(void* ud, const Path* p, Mat m, const Stroke* s, const Paint* paint, f32 alpha,
                   Blend blend);
    void (*image)(void* ud, const Surface* s, Rect src, Rect dst, Mat m, bool smooth, f32 alpha,
                  Blend blend);
    void (*glyphs)(void* ud, Font* f, f32 size, const GlyphPos* g, int n, const Paint* paint,
                   f32 bold, f32 skew, Mat m, f32 alpha, Blend blend, const GlyphText* text);
    void (*push)(void* ud, f32 opacity, Blend blend);
    void (*pop)(void* ud, const Surface* mask, Rect dst, Mat m, bool luminance);
} CanvasSink;

Canvas* canvas_new_sink(const CanvasSink* sink, int w, int h);
void canvas_note_text(Canvas* c, GlyphText text);
void gfx_font_smoothing(bool on);
#endif
