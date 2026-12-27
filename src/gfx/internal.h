#ifndef GFX_INTERNAL_H
#define GFX_INTERNAL_H
#include "gfx.h"
#include "simd.h"
#include <math.h>
#include <pthread.h>
#if defined(__ARM_NEON) && defined(__aarch64__) && !defined(GFX_NO_NEON)
#include <arm_neon.h>
#define GFX_NEON 1
#endif

typedef struct IRect {
    i32 x0, y0, x1, y1;
} IRect;

/**
 * Tell whether a pixel rect holds no pixels.
 * @param r (IRect)
 * @return (bool)
 */
static inline bool ir_empty(IRect r) { return r.x0 >= r.x1 || r.y0 >= r.y1; }

/**
 * Return the intersection of two pixel rects, possibly an inverted one that is empty.
 * @param a (IRect)
 * @param b (IRect)
 * @return (IRect)
 */
static inline IRect ir_and(IRect a, IRect b) {
    return (IRect){MAX(a.x0, b.x0), MAX(a.y0, b.y0), MIN(a.x1, b.x1), MIN(a.y1, b.y1)};
}

/**
 * Return a pixel rect moved by x, y; an empty one stays so.
 * @param r (IRect)
 * @param x (i32)
 * @param y (i32)
 * @return (IRect)
 */
static inline IRect ir_move(IRect r, i32 x, i32 y) {
    return (IRect){r.x0 + x, r.y0 + y, r.x1 + x, r.y1 + y};
}

/**
 * Return the bounds of two pixel rects; an empty one does not count.
 * @param a (IRect)
 * @param b (IRect)
 * @return (IRect)
 */
static inline IRect ir_or(IRect a, IRect b) {
    if (ir_empty(a))
        return b;
    if (ir_empty(b))
        return a;
    return (IRect){MIN(a.x0, b.x0), MIN(a.y0, b.y0), MAX(a.x1, b.x1), MAX(a.y1, b.y1)};
}

/**
 * Extend a pixel rect by x and y on both sides.
 * @param r (IRect)
 * @param x (i32)
 * @param y (i32)
 * @return (IRect)
 */
static inline IRect ir_grow(IRect r, i32 x, i32 y) {
    return (IRect){r.x0 - x, r.y0 - y, r.x1 + x, r.y1 + y};
}

#define COORD_MAX 1e9

/**
 * NaN maps to lo.
 * @param v (f64)
 * @param lo (f64)
 * @param hi (f64)
 * @return (f64)
 */
static inline f64 clampd(f64 v, f64 lo, f64 hi) { return v > lo ? (v < hi ? v : hi) : lo; }

/**
 * Round down to an integer, limited to +-COORD_MAX.
 * @param v (f64)
 * @return (i32)
 */
static inline i32 floor_i(f64 v) { return (i32)floor(clampd(v, -COORD_MAX, COORD_MAX)); }

/**
 * Round up to an integer, limited to +-COORD_MAX.
 * @param v (f64)
 * @return (i32)
 */
static inline i32 ceil_i(f64 v) { return (i32)ceil(clampd(v, -COORD_MAX, COORD_MAX)); }

typedef struct DMat {
    f64 a, b, c, d, e, f;
} DMat;

/**
 * Widen a matrix to double precision.
 * @param m (Mat)
 * @return (DMat)
 */
static inline DMat dmat(Mat m) { return (DMat){m.a, m.b, m.c, m.d, m.e, m.f}; }

DMat dmat_mul(DMat m, DMat n);
bool dmat_invert(DMat m, DMat* out);
f64 mat_max_scale(Mat m);

typedef struct DRect {
    f64 x0, y0, x1, y1;
} DRect;

DRect mat_drect(Mat m, Rect r);
IRect drect_out(DRect d);

bool path_is_rect(const Path* p, Rect* out);
bool rrect_radii(Rect r, const f32* radii, f32 out[8]);
void stroke_path_culled(const Path* src, const Stroke* s, f32 scale, const Rect* cull, Path* out);
int curve_steps(f64 dev, f64 tol);

typedef struct Edge {
    f64 x0, y0, x1, y1, slope;
    f32 dir;
    i32 next;
} Edge;

typedef struct Run {
    i32 x, n;
    i32 a;
} Run;

typedef struct Raster {
    IRect clip;
    int w, h;
    bool bad;
    VEC(Edge) edges;
    i32* heads;
    f64* acc;
    u64* bits;
    u8* cov;
    size_t heads_cap, w_cap;
    VEC(Run) runs;
} Raster;

typedef void (*CovSink)(void* ctx, int y, int x, int n, const u8* cov, int a);
bool raster_begin(Raster* r, IRect clip);
void raster_path(Raster* r, const Path* p, Mat m);
void raster_end(Raster* r, bool evenodd, CovSink sink, void* ctx);
void raster_free(Raster* r);

typedef struct A8 {
    u8* p;
    int w, h, stride, ox, oy;
} A8;

void a8_sink(void* a8, int y, int x, int n, const u8* cov, int a);

/**
 * blend.c
 * @param v (u32)
 * @return (u32)
 */
static inline u32 div255(u32 v) {
    v += 128;
    return (v + (v >> 8)) >> 8;
}

u32 color_premul(Color c, f32 alpha);

/**
 * Multiply all channels of a pixel by a / 255 with rounding.
 * @param p (u32)
 * @param a (u32)
 * @return (u32)
 */
static inline u32 px_scale(u32 p, u32 a) {
    u32 rb = (p & 0xFF00FF) * a + 0x800080, ag = ((p >> 8) & 0xFF00FF) * a + 0x800080;
    rb = ((rb + ((rb >> 8) & 0xFF00FF)) >> 8) & 0xFF00FF;
    ag = (ag + ((ag >> 8) & 0xFF00FF)) & 0xFF00FF00;
    return rb | ag;
}

/**
 * Saturating, so sources that break the premultiplied invariant cannot carry between channels.
 * @param a (u32)
 * @param b (u32)
 * @return (u32)
 */
static inline u32 px_adds(u32 a, u32 b) {
    u32 rb = (a & 0xFF00FF) + (b & 0xFF00FF), ag = ((a >> 8) & 0xFF00FF) + ((b >> 8) & 0xFF00FF);
    rb |= 0x1000100 - ((rb >> 8) & 0xFF00FF);
    ag |= 0x1000100 - ((ag >> 8) & 0xFF00FF);
    return (rb & 0xFF00FF) | ((ag & 0xFF00FF) << 8);
}

/**
 * Composite the premultiplied pixel s source-over onto d.
 * @param d (u32)
 * @param s (u32)
 * @return (u32)
 */
static inline u32 px_over(u32 d, u32 s) { return px_adds(s, px_scale(d, 255 - (s >> 24))); }

#define SPAN_FNS(X)                                                                                \
    void solid_over##X(u32* d, int n, u32 s);                                                      \
    void solid_over_mask##X(u32* d, int n, u32 s, const u8* m);                                    \
    void span_over##X(u32* d, const u32* s, int n);                                                \
    void span_over_mask##X(u32* d, const u32* s, int n, const u8* m);                              \
    void span_scale##X(u32* out, const u32* s, int n, int a);                                      \
    void mask_mul##X(u8* out, const u8* a, const u8* b, int n);
SPAN_FNS()
SPAN_FNS(_c)

/**
 * Set n pixels to c.
 * @param d (u32*)
 * @param n (int)
 * @param c (u32)
 * @return (void)
 */
static inline void px_fill(u32* d, int n, u32 c) {
    for (int i = 0; i < n; i++)
        d[i] = c;
}

void blend_span(Blend mode, u32* d, const u32* s, int n, const u8* m, int a);

/**
 * Tell whether a transparent source still changes the destination in this mode.
 * @param b (Blend)
 * @return (bool)
 */
static inline bool blend_unbounded(Blend b) {
    return b == BLEND_SRC || b == BLEND_CLEAR || b == BLEND_SRC_IN || b == BLEND_DST_IN ||
           b == BLEND_SRC_OUT || b == BLEND_DST_ATOP;
}

typedef f32 f4 __attribute__((vector_size(16)));
typedef i32 i4 __attribute__((vector_size(16)));
typedef u8 b4 __attribute__((vector_size(4)));

/**
 * Return a vector with v in all four lanes.
 * @param v (f32)
 * @return (f4)
 */
static inline f4 f4_1(f32 v) { return (f4){v, v, v, v}; }

/**
 * Convert a BGRA8 pixel to floats of 0..1.
 * @param p (u32)
 * @return (f4)
 */
static inline f4 f4_load(u32 p) {
    b4 b;
    memcpy(&b, &p, 4);
    return __builtin_convertvector(b, f4) * (1 / 255.f);
}

/**
 * Take each lane from a where the mask m is set, else from b.
 * @param m (i4)
 * @param a (f4)
 * @param b (f4)
 * @return (f4)
 */
static inline f4 f4_sel(i4 m, f4 a, f4 b) { return (f4)((m & (i4)a) | (~m & (i4)b)); }

/**
 * Return the smaller of a and b in each lane.
 * @param a (f4)
 * @param b (f4)
 * @return (f4)
 */
static inline f4 f4_min(f4 a, f4 b) { return f4_sel(a < b, a, b); }

/**
 * Return the larger of a and b in each lane.
 * @param a (f4)
 * @param b (f4)
 * @return (f4)
 */
static inline f4 f4_max(f4 a, f4 b) { return f4_sel(a > b, a, b); }

typedef struct Scaled Scaled;

typedef struct Shader {
    enum { SH_NONE, SH_SOLID, SH_LINEAR, SH_RADIAL, SH_CONIC, SH_COPY, SH_IMAGE } kind;

    u32 solid;
    int alpha;
    bool opaque;
    DMat inv;
    struct GradSeg* seg;
    int nseg, last;
    bool repeat;
    f64 t0, period;
    bool concentric, linear_radius;
    f64 cdx, cdy, qa, r0, dr;
    const Surface* img;
    bool tile_x, tile_y, clamp, smooth;
    f64 u0, v0, u1, v1;
    i32 ox, oy;
    Surface* own;
    Scaled* scaled;
    u32* tmp;
    int tmp_cap, row_x, row_n;
} Shader;

typedef struct Extent {
    IRect area, whole;
} Extent;

bool shader_init(Shader* s, const Paint* p, Mat ctm, f32 alpha, Extent e);

typedef struct ImageMode {
    bool tile_x, tile_y, clamp, smooth;
} ImageMode;

bool shader_init_image(Shader* s, const Surface* img, Rect src, Mat img_to_dev, ImageMode mode,
                       f32 alpha, Extent e);
void shader_init_copy(Shader* s, const Surface* img, int ox, int oy, f32 alpha);
const u32* shader_span(Shader* s, int x, int y, int n);
bool shader_store(Shader* s, int x, int y, int n, u32* d);
void shader_free(Shader* s);

enum { HELD = 1, HELD_FREED = 2 };

Surface* image_resample(const Surface* img, DRect src, const f64 k[4], IRect dev);
Scaled* image_scaled(const Surface* img, const Surface* level, DRect src, const f64 k[4], IRect dev,
                     IRect need, bool early, const Surface** out);
void scaled_done(Scaled* s);
const Surface* image_mip(const Surface* img, int level, Surface** own);

#define SIGMA_MAX 532.f

enum { SPAN_CHUNK = 256 };

int blur_extent(f32 sigma);
void blur_rgba(u32* px, int stride, IRect at, IRect need, f32 sx, f32 sy);
void blur_a8(u8* px, int stride, IRect at, IRect need, f32 sx, f32 sy);
void color_matrix(u32* px, int n, const f32 m[20]);

typedef struct ClipMask {
    int refs;
    IRect r;
    u8* m;
    i32* solid;
} ClipMask;

typedef struct State {
    Mat ctm;
    IRect clip;
    ClipMask* mask;
    Blend blend;
    f32 alpha;
    bool plain_text;
    Tone tone;
    bool unsure;
    bool soft, drew, clipped;
    i32 op;
    IRect whole;
    u64 clip_sum;
    IRect sure, home;
} State;

typedef struct Layer {
    Surface* s;
    int ox, oy;
    i32 op;
    IRect area, dirty, out;
    size_t base, cap;
    f32 opacity;
    Blend blend;
    Filter* filters;
    int nfilters;
    size_t fold;
    u64 sum;
    IRect seen;
    IRect reach;
    size_t light;
} Layer;

typedef struct PoolBuf {
    u32* px;
    size_t cap, mapped;
} PoolBuf;

typedef struct Recorder Recorder;

typedef struct SharedMask {
    pthread_mutex_t lock;
    IRect area;
    A8 a;
    bool ready;
} SharedMask;

struct Canvas {
    Recorder* rec;
    SharedMask* shared;
    VEC(State) states;
    VEC(Layer) layers;
    Raster ras;
    PoolBuf pool[4];
    u8* covbuf;
    int covbuf_cap;
    const CanvasSink* sink;
    size_t detour;
    f32 detour_scale;
    GlyphText text;
    CanvasSum* sum;
    int ax, ay;
    IRect cut;
    bool cut_missed;
    VEC(IRect) light;
};

typedef struct Blit {
    Canvas* c;
    Shader sh;
    Surface* s;
    int ox, oy;
    IRect clip, whole;
    const ClipMask* mask;
    Blend blend;
} Blit;

/**
 * Return the current drawing state; valid until the next save or layer push.
 * @param c (const Canvas*)
 * @return (State*)
 */
static inline State* cv_state(const Canvas* c) { return &c->states.p[c->states.n - 1]; }

/**
 * Return who takes the drawing now, or NULL when it goes to pixels.
 * @param c (const Canvas*)
 * @return (const CanvasSink*)
 */
static inline const CanvasSink* cv_sink(const Canvas* c) { return c->detour ? NULL : c->sink; }

void sink_clip(Canvas* c, const Path* p, Mat m, bool evenodd, bool invert);
void sink_fill(Canvas* c, const Path* p, Mat m, bool evenodd, const Paint* paint);
void sink_stroke(Canvas* c, const Path* p, const Stroke* s, const Paint* paint);
void sink_shadow(Canvas* c, const Path* shape, f32 sigma, Color col, const Path* hole, bool inset);
void sink_push(Canvas* c, Rect bounds, f32 opacity, Blend blend, const Filter* f, int nf);
void sink_landed(Canvas* c, const Layer* l);
void sink_glyphs(Canvas* c, Font* font, f32 size, const GlyphPos* g, int n, const Paint* paint,
                 f32 bold, f32 skew);
void sink_pop(Canvas* c, const Surface* mask, Rect dst, bool luminance);

/**
 * Return the current layer, the canvas target at the bottom; valid until the next push.
 * @param c (const Canvas*)
 * @return (Layer*)
 */
static inline Layer* cv_layer(const Canvas* c) { return &c->layers.p[c->layers.n - 1]; }

/**
 * Return the extent for shaders of a started blit.
 * @param b (const Blit*)
 * @return (Extent)
 */
static inline Extent blit_extent(const Blit* b) { return (Extent){b->clip, b->whole}; }

bool blit_begin(Blit* b, Canvas* c, IRect area);
u32* px_new(size_t n, size_t* mapped);
void px_free(u32* px, size_t mapped);
void blit_run(void* b, int y, int x, int n, const u8* cov, int a);
void blit_clipped(Blit* b, int y, int x, int n, int a);
void blit_mask(Blit* b, int y, int x, int n, const u8* cov);
void cv_clip_path(Canvas* c, const Path* p, Mat m, bool evenodd, bool invert);
IRect path_dev_bounds(const Path* p, Mat m);
void cv_fill_path(Canvas* c, const Path* p, Mat m, bool evenodd, const Paint* paint);

typedef struct Toned {
    Paint p;
    GradStop* stops;
} Toned;

enum { TONE_COLS = 7, TONE_ROWS = 3, TONE_LOOKS = TONE_COLS * TONE_ROWS };

void tone_look(IRect at, int i, i32 px[2]);
bool tone_light(Tone tone, Color c);
Tone cv_rect_tone(const Canvas* c, Rect r);
const Paint* toned_paint(Tone tone, const Paint* p, Toned* t);
void toned_free(Toned* t);
u32 layer_pixel(const Layer* l, int x, int y);

typedef struct GlyphRef {
    const A8* mask;
    const Surface* px;
    i32 x, y;
    u32 solid;
    bool colored;
} GlyphRef;

void glyph_refs_draw(Canvas* c, const GlyphRef* v, size_t n, IRect box, const Paint* paint);
void glyph_hold(int by);

enum { SUM_TILE = 32 };

u64 sum_mix(u64 h, u64 w);
void sum_size(CanvasSum* s, int w, int h, int ox, int oy);
u64 sum_bytes(u64 h, const void* data, size_t n);
u64 sum_mat(u64 h, const CanvasSum* s, Mat m);
u64 sum_surface(u64 h, const Surface* s);
u64 sum_path(u64 h, const Path* p);
u64 sum_paint(u64 h, const Paint* p);
u64 sum_filters(u64 h, const Filter* f, int n);

enum { SUM_WHOLE = 1, SUM_LIGHT = 2 };

int sum_how(const Canvas* c, const Paint* p, Tone tone);
void sum_draw(Canvas* c, IRect area, u64 what, int how);
void sum_fill(Canvas* c, DRect d, u64 what, int how);
void sum_tone(Canvas* c, IRect at);
void light_note(Canvas* c, IRect r, int how);
bool light_layer(const Canvas* c, const Layer* l);
bool light_maybe(const Canvas* c, IRect at);
void sum_layer(Canvas* c, const Layer* l, u64 what, bool masked);
void sum_backdrop(Canvas* c, IRect box, u64 what);
bool sum_bounds_get(u64 key, IRect* r, bool* colors);
void sum_bounds_put(u64 key, IRect r, bool colors);

enum {
    SUM_CLEAR = 1,
    SUM_RECT,
    SUM_PATH,
    SUM_STROKE,
    SUM_IMAGE,
    SUM_GLYPHS,
    SUM_SHADOW,
    SUM_PATH_SHADOW,
    SUM_CLIP,
    SUM_LAYER,
    SUM_BACKDROP,
    SUM_COPY,
    SUM_NAMED
};

void filter_sigma(Mat ctm, f32 sx, f32 sy, f32* dx, f32* dy);
bool filter_fills(const Filter* f);
void filter_outset(const Filter* f, int n, Mat ctm, int* ox, int* oy);
void filter_surface(Surface* s, int ox, int oy, IRect* region, IRect need, const Filter* f, int n,
                    Mat ctm);
void backdrop_draw(Canvas* c, const Surface* s, int ox, int oy, IRect box, const Filter* f, int n);
void layer_read(const Layer* l, IRect r, Surface* t, int x, int y);

typedef void (*ParFn)(void* ctx, int i);
void par_run(int n, ParFn f, void* ctx);
int par_width(void);

void rec_save(Canvas* c);
void rec_restore(Canvas* c);
void rec_clip_px(Canvas* c);
void rec_clip_path(Canvas* c, const Path* p, Mat m, bool evenodd);
i32 rec_push(Canvas* c, Rect bounds, const Layer* l);
void rec_pop(Canvas* c, const Surface* mask, Rect dst, bool luminance);
void rec_clear(Canvas* c, Color col);
void rec_rect(Canvas* c, Rect r, const Paint* p);
void rec_path(Canvas* c, const Path* p, Mat m, bool evenodd, const Paint* paint);
void rec_image(Canvas* c, const Surface* img, Rect src, Rect dst, bool smooth, IRect box);
void rec_glyphs(Canvas* c, const GlyphRef* v, size_t n, IRect box, const Paint* paint);

typedef struct ShadowArgs {
    const Path* shape;
    const Path* hole;
    Rect r;
    f32 radii[8], sigma;
    Color col;
    bool inset;
} ShadowArgs;

void cv_look(Canvas* c, size_t layer, IRect r);
void rec_shadow(Canvas* c, const ShadowArgs* a, IRect box);
void rec_backdrop(Canvas* c, size_t layer, IRect box, IRect want, const Filter* f, int n);
Surface* rec_read(Canvas* c, size_t layer, IRect r);
void rec_play(Canvas* c);
u32 rec_pixel(const Canvas* c, size_t layer, int x, int y);
void rec_free(Canvas* c);
bool rec_clips(Canvas* c);
#endif
