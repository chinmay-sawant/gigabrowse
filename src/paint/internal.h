#ifndef PAINT_INTERNAL_H
#define PAINT_INTERNAL_H
#include "paint.h"
#include "css_props.h"
#include <math.h>

enum {
    PB_LAYER    = 1,
    PB_FLOAT    = 2,
    PB_ATOMIC   = 4,
    PB_INLINE   = 8,
    PB_DECOR    = 16,
    PB_CLIPS    = 32,
    PB_SPILL    = 64,
    PB_BLOCKS   = 128,
    PB_FLOATS   = 256,
    PB_FG       = 512,
    PB_OUTLINES = 1024,
    PB_ITEM     = 2048
};
typedef struct PClip PClip;
typedef struct Layer Layer;

typedef struct PBox {
    Box* b;
    f32 x, y;
    Rect ink;
    u32 end, last, prev;
    u16 flags;
    f32 line_over;
    Layer* layer;
    PClip* inside;
} PBox;

struct PClip {
    PClip* up;
    Box* b;
    int depth;
    bool rect;
    Rect r;
    u32 stamp;
    bool pass;
};

struct Layer {
    PBox* q;
    Layer* ctx;
    i32 z;
    bool real;
    Layer** kids;
    u32 nkids, capkids, nneg;
    PClip *clip, *base;
    Box* cont;
    int f0, f1;
    f32 ox, oy;
    PBox** scrollers;
    u32 nscrollers, capscrollers;
    bool blend_inside;
    u8 top;
    bool d3, in3d, planes, foreign, backdrop_inside;
    bool split;
    u8 to, bars_to;
};

typedef struct PTree {
    u32 version, n, stamp;
    Layer* root;
    Arena a;
    Box *vp, *html, *canvas;
    u8 late_to;
    PBox v[];
} PTree;

PTree* pt_tree(Layout* l);
Mat pt_translate(f32 x, f32 y);

/**
 * Return the paint record of a box; valid as long as the paint tree is.
 * @param b (const Box*)
 * @return (PBox*)
 */
static inline PBox* pt_box(const Box* b) { return b->paint; }

Mat pt_space(const PTree* t, const Box* b, const Box* root, f32 vsx, f32 vsy);
Mat pt_outer_space(const Box* b, const Box* root, f32 vsx, f32 vsy);

/**
 * Tell whether b is root or inside it; always true when root is NULL.
 * @param t (const PTree*)
 * @param b (const Box*)
 * @param root (const Box*)
 * @return (bool)
 */
static inline bool pt_within(const PTree* t, const Box* b, const Box* root) {
    return !root || (pt_box(b) >= pt_box(root) && pt_box(b) < t->v + pt_box(root)->end);
}

Mat pt_layer_space(const PTree* t, const Layer* l, const Box* root, f32 vsx, f32 vsy);
bool pt_used_overflow(const Box* b, bool* x, bool* y);
Rect pt_clip_rect(const Box* b, bool x, bool y);
bool pt_radii(const Box* b, f32 r[BOX_CORNERS]);
bool pt_scrollbar(const Box* b, int axis, Rect* track, Rect* thumb, bool* classic);
bool pt_turned(const Box* b);

/**
 * Tell whether view-transition-name is set: that makes a stacking context and a backdrop root.
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static inline bool pt_in_transition(const ComputedStyle* cs) {
    const Str name = style_text(cs, PROP_view_transition_name);
    return name.n && !str_eq(name, S("none"));
}

/**
 * Tell whether the visibility of b is `visible`.
 * @param b (const Box*)
 * @return (bool)
 */
static inline bool pt_visible(const Box* b) { return b->cs->visibility == VIS_VISIBLE; }

typedef struct Snap {
    f32 kx, ky, ex, ey;
} Snap;

enum { INK_SLOTS = 1024, NOWHERE = 255 };

typedef struct Painter {
    PTree* t;
    Layout* l;
    Canvas* c;
    const PaintOpts* o;
    const PaintHooks* h;
    SvgEnv env;
    Mat base;
    const Box* root;
    const Layer* plane;
    f32 vsx, vsy;
    Mat m;
    Snap snap;
    Rect cull;
    int depth;
    const Layer* shot;
    bool routed;
    u8 pass;
    const Layer* lift;
    bool text_only;
    const Color* flat;
    VEC(GlyphPos) glyphs;
    VEC(u32) clusters;
    size_t nupright;
    f32 upright_mid;

    struct InkRun {
        Font* f;
        u32 gid;
        f32 y0, y1;
        f32 a, b;
    }* ink;

    struct TextStyle {
        const ComputedStyle* cs;
        f32 stroke;
        Color stroke_c;
        bool skip_ink, under, from_font, plain;
        EmphasisMark emph;
        Color emph_c;
    } ts;

    struct {
        const ComputedStyle* cs;
        Font* f;
        FontMetrics m;
    } fonts[8];

    u32 next_font;
} Painter;

/**
 * Snap an x of the layer space to the grid of device pixels.
 * @param p (const Painter*)
 * @param x (f32)
 * @return (f32)
 */
static inline f32 pt_sx(const Painter* p, f32 x) {
    return (gfx_round(x * p->snap.kx + p->snap.ex) - p->snap.ex) / p->snap.kx;
}

/**
 * Snap a y of the layer space to the grid of device pixels.
 * @param p (const Painter*)
 * @param y (f32)
 * @return (f32)
 */
static inline f32 pt_sy(const Painter* p, f32 y) {
    return (gfx_round(y * p->snap.ky + p->snap.ey) - p->snap.ey) / p->snap.ky;
}

/**
 * Snap the edges of a rectangle to the grid of device pixels.
 * @param p (const Painter*)
 * @param r (Rect)
 * @return (Rect)
 */
static inline Rect pt_snap(const Painter* p, Rect r) {
    f32 x = pt_sx(p, r.x), y = pt_sy(p, r.y);
    return (Rect){x, y, pt_sx(p, r.x + r.w) - x, pt_sy(p, r.y + r.h) - y};
}

void pt_set_space(Painter* p, Mat m);

/**
 * Return where the page begins on the canvas along an axis: on a whole pixel, to the last bit, when
 * it is scrolled by whole ones.
 * @param by (f32) CSS px
 * @param scale (f32)
 * @return (f32)
 */
static inline f32 pt_scrolled(f32 by, f32 scale) {
    const f32 px = -by * scale, whole = nearbyintf(px);
    return fabsf(px - whole) < 0.02f ? whole : px;
}

/**
 * Return the map from the document to device px, as it is scrolled.
 * @param o (const PaintOpts*)
 * @return (Mat)
 */
static inline Mat pt_page_base(const PaintOpts* o) {
    const f32 k = o->scale;
    return (Mat){k, 0, 0, k, pt_scrolled(o->scroll_x, k), pt_scrolled(o->scroll_y, k)};
}

/**
 * Move all sides of a rectangle outwards by d.
 * @param r (Rect)
 * @param d (f32)
 * @return (Rect)
 */
static inline Rect pt_grow(Rect r, f32 d) {
    return (Rect){r.x - d, r.y - d, r.w + 2 * d, r.h + 2 * d};
}

/**
 * Move a rectangle by x, y.
 * @param r (Rect)
 * @param x (f32)
 * @param y (f32)
 * @return (Rect)
 */
static inline Rect pt_at(Rect r, f32 x, f32 y) { return (Rect){r.x + x, r.y + y, r.w, r.h}; }

/**
 * Tell whether two rectangles overlap; touching edges do not count.
 * @param a (Rect)
 * @param b (Rect)
 * @return (bool)
 */
static inline bool pt_meets(Rect a, Rect b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

/**
 * Tell whether a rectangle is on another page than the one that is painted. Rectangles are snapped
 * to pixels, so one may seem to reach over an edge a little.
 * @param p (const Painter*)
 * @param r (Rect)
 * @return (bool)
 */
static inline bool pt_off_page(const Painter* p, Rect r) {
    if (!p->o || !p->o->paged)
        return false;
    const Rect on = mat_rect(p->m, r), page = p->o->clip;
    const f32 slack = 0.6f / p->o->scale;
    return on.y >= page.y + page.h - slack ||
           (on.y < page.y - slack && on.y + on.h <= page.y + slack);
}

/**
 * Tell whether a colour is not fully transparent.
 * @param c (Color)
 * @return (bool)
 */
static inline bool pt_seen(Color c) { return c.a > 0; }

void pt_canvas_background(Painter* p);
bool pt_shape_path(const Box* b, const ComputedStyle* cs, Rect bb, Path* out);
Rect pt_ref_box(const Layer* L);
const Box* pt_owner(const Frag* f, const Box* cont);
void pt_subtree(Painter* p, PBox* q, f32 x, f32 y);

typedef struct Plane {
    const Layer* l;
    f64 h[9];
    f64 z;
    bool affine;
    Mat m;
} Plane;

typedef struct Planes {
    VEC(Plane) v;
} Planes;

void pt_classify_3d(Layer* l);
void pt_planes(const PTree* t, const Layer* l, const Box* root, f32 vsx, f32 vsy, Planes* out);
bool pt_unproject(const Plane* k, f32 x, f32 y, Point* out);
void pt_paint_3d(Painter* p, const Layer* l);
Rect pt_text_ink(const ComputedStyle* s, Rect r);
Rect pt_ink_bare(const Painter* p, const Layer* l, const Box* root, int depth);
Rect pt_ink(const Painter* p, const Layer* l, const Box* root, int depth);
void pt_plane_layer(Painter* p, const Layer* l);

typedef struct PlanePicture {
    Surface* s;
    u64 key;
    bool own;
} PlanePicture;

bool pt_plane_picture(const Painter* p, const Layer* l, Mat base, int w, int h, bool whole,
                      PlanePicture* out);
bool pt_plane_fits(f64 w, f64 h);
int pt_plane_level(const Box* b, int need);
void pt_layer(Painter* p, const Layer* l);
void pt_paint_as(Painter* p, Canvas* c, const PaintOpts* o, bool late);
bool pt_shown_elsewhere(const Painter* p, const Layer* l);

enum { PT_THUMB = 16 };

typedef struct BoxGeom {
    Rect border, whole;
    f32 bt, br, bb, bl, pt, pr, pb, pl;
    f32 rad[BOX_CORNERS];
    bool round, cut_l, cut_r;
    f32 x, y;
    const Box* cont;
    f32 cx, cy;
} BoxGeom;

BoxGeom pt_geom(const Painter* p, const Box* b, Rect r, bool left, bool right);

/**
 * Return the padding box of a box geometry, snapped like its border box.
 * @param g (const BoxGeom*)
 * @return (Rect)
 */
static inline Rect pt_pad(const BoxGeom* g) {
    return (Rect){g->border.x + g->bl, g->border.y + g->bt, MAX(0, g->border.w - g->bl - g->br),
                  MAX(0, g->border.h - g->bt - g->bb)};
}

/**
 * Return the content box of a box geometry, never of negative size.
 * @param g (const BoxGeom*)
 * @return (Rect)
 */
static inline Rect pt_con(const BoxGeom* g) {
    Rect r = pt_pad(g);
    return (Rect){r.x + g->pl, r.y + g->pt, MAX(0, r.w - g->pl - g->pr),
                  MAX(0, r.h - g->pt - g->pb)};
}

void pt_decorate(Painter* p, const Box* b, const ComputedStyle* cs, const BoxGeom* g,
                 bool background);
void pt_shadow(Painter* p, const ComputedStyle* cs, const BoxGeom* g, bool inset);
void pt_replaced(Painter* p, const Box* b, const BoxGeom* g);
void pt_outline(Painter* p, const Box* b, const ComputedStyle* cs, Rect r);
void pt_fill_box(Painter* p, const BoxGeom* g, u8 box, const Paint* pt);
void pt_clip_mask(Painter* p, const Box* b, const ComputedStyle* cs, const BoxGeom* g, u8 clip);

/**
 * Return the width of one device pixel in units of the layer space.
 * @param p (const Painter*)
 * @return (f32)
 */
static inline f32 pt_dpx(const Painter* p) { return 1 / p->snap.kx; }

/**
 * border.c
 * @param clip (u8)
 * @return (bool)
 */
static inline bool pt_masked_clip(u8 clip) { return clip == 3 || clip == 8 || clip == 9; }

void pt_layers_in(Painter* p, PBox* q);
void pt_borders(Painter* p, const ComputedStyle* cs, const BoxGeom* g);
Color pt_focus_color(const ComputedStyle* cs);

/**
 * Tell whether the browser's own drawing should be that of the dark color scheme.
 * @param c (const Canvas*)
 * @param cs (const ComputedStyle*) or NULL
 * @return (bool)
 */
static inline bool pt_dark(const Canvas* c, const ComputedStyle* cs) {
    return canvas_tone(c) != TONE_NONE || (cs && cs->dark);
}

void pt_box_path(Path* out, const BoxGeom* g, u8 box);
bool pt_scrolls_along(const BgLayer* l, const Box* b);
Rect pt_content_box(const Box* b, Rect r);
void pt_ring(Painter* p, Rect outer, const f32 rad[BOX_CORNERS], const f32 w[4], const u8 style[4],
             const Color col[4]);
void pt_ring_out(Painter* p, Rect outer, const f32 rad[BOX_CORNERS], const f32 w[4],
                 const u8 style[4], const Color col[4], f32 dx, f32 dy);
bool pt_border_image(Painter* p, const Box* b, const ComputedStyle* cs, const BoxGeom* g);
void pt_dash_along(Painter* p, const Path* q, f32 w, bool dots, Color c);
bool pt_bshape_edge(const Painter* p, const Box* b, Rect bb, bool inner, Path* out);
Rect pt_bshape_bounds(const Box* b, Rect bb);
bool pt_bshape_clip(const Painter* p, const Box* b, Rect bb, Path* out);
bool pt_bshape_decorate(Painter* p, const Box* b, const ComputedStyle* cs, const BoxGeom* g,
                        bool background);
bool pt_bshape_mask(Painter* p, const Box* b, const BoxGeom* g);
bool pt_bshape_outline(Painter* p, const Box* b, const ComputedStyle* cs, Rect r, f32 w, f32 off);
bool pt_shape_edge(const Box* b, const ComputedStyle* cs, const ClipPath* cp, Rect bb, Path* out);
void pt_bg_layers(Painter* p, const BgLayer* l, int n, const Box* b, const ComputedStyle* cs,
                  const BoxGeom* g, const Rect* clip, bool mask);
Surface* pt_image(Painter* p, const CssImage* im, f32 w, f32 h, bool* own);
bool pt_image_size(Painter* p, const CssImage* im, f32* w, f32* h, f32* ratio);
bool pt_gradient(const CssImage* im, f32 w, f32 h, Arena* a, Paint* out);
void pt_draw_css_image(Painter* p, const CssImage* im, Rect dst, bool smooth);

/**
 * table.c
 * @param b (const Box*)
 * @return (bool)
 */
static inline bool pt_collapsed(const Box* b) {
    return (b->kind == BOX_TABLE_CELL || b->kind == BOX_TABLE) && b->cs->border_collapse;
}

/**
 * Tell whether empty-cells hides the borders and background of this table cell.
 * @param b (const Box*)
 * @return (bool)
 */
static inline bool pt_hidden_cell(const Box* b) {
    return b->kind == BOX_TABLE_CELL && b->cs->empty_cells == 1 && !b->cs->border_collapse &&
           !b->first;
}

void pt_table_columns(Painter* p, const Box* t, f32 x, f32 y);
void pt_column_rules(Painter* p, const Box* b, f32 x, f32 y);
void pt_table_edges(Painter* p, const Box* t, f32 x, f32 y);
void pt_text(Painter* p, const Box* cont, const Frag* f, f32 x, f32 y);
const Surface* pt_kept(const Painter* p, const Layer* l, Rect* at);
void pt_layer_content(Painter* p, const Layer* L, Mat m);

#endif
