#ifndef LAYOUT_H
#define LAYOUT_H
#include "css.h"

typedef enum {
    BOX_BLOCK,
    BOX_INLINE,
    BOX_TEXT,
    BOX_BR,
    BOX_REPLACED,
    BOX_FLEX,
    BOX_GRID,
    BOX_TABLE,
    BOX_TABLE_WRAPPER,
    BOX_TABLE_SECTION,
    BOX_TABLE_ROW,
    BOX_TABLE_CELL,
    BOX_TABLE_COL,
    BOX_TABLE_CAPTION,
    BOX_MARKER,
    BOX_SVG_ROOT,
    BOX_VIEWPORT
} BoxKind;
typedef struct Box Box;

typedef struct Frag {
    enum { FRAG_TEXT, FRAG_INLINE, FRAG_ATOMIC, FRAG_ELLIPSIS, FRAG_BLOCK } kind;

    Box* box;
    Rect r;
    f32 baseline;
    const ShapedRun* run;
    u32 start, end;
    bool first, last;
    int line;
    ComputedStyle* cs;
    f32 marks;
} Frag;

typedef struct Line {
    f32 y, h, baseline, x, w;
    int frag0, nfrags;
    bool hard_break;
    u32 start_box_off;
} Line;

struct Box {
    u8 kind;
    bool anonymous, is_inline_level, establishes_bfc, has_inline_children, is_replaced, oof,
        is_float, needs_layout, child_needs_layout;
    u8 pseudo;
    ComputedStyle* cs;
    Node* node;
    Box *parent, *first, *next, *last, *prev;
    Box* cb;
    f32 x, y, w, h;
    f32 mt, mr, mb, ml, pt, pr, pb, pl, bt, br, bb, bl;
    f32 baseline, last_baseline;
    f32 scroll_x, scroll_y;
    Rect overflow;
    f32 sb_w, sb_h;
    Str text;
    Atom* resv_;
    const u32* text_map;
    Line* lines;
    int nlines;
    Frag* frags;
    int nfrags;
    f32 intrinsic_w, intrinsic_h, intrinsic_ratio;
    bool has_iw, has_ih;
    void* ext;
    void* paint;
    struct BoxSlices* slices;
    bool unseen;
    bool lines_moved;
};

typedef struct ReplacedInfo {
    bool has_w, has_h;
    f32 w, h, ratio;
} ReplacedInfo;
struct FloatShape;

typedef struct LayoutHooks {
    void* ud;
    bool (*replaced)(void* ud, Element* e, ReplacedInfo* out);
    f32 (*scroll)(void* ud, Element* e, int axis);
    bool (*control_text)(void* ud, Element* e, Str* text, bool* placeholder);
    void (*resized)(void* ud, Element* e, f32 w, f32 h);
    bool (*float_shape)(void* ud, struct FloatShape* s);
    f32 (*slider)(void* ud, Element* e);
    Element* (*invoker)(void* ud, Element* e);
    void (*snapper)(void* ud, Element* e);
} LayoutHooks;

f32 slider_attr_value(const Element* e);

typedef struct FloatShape {
    const ComputedStyle* cs;
    f32 avail, w, h, margin[4], border[4], padding[4];
    bool columns;
    int n;
    f32 step, *lo, *hi;
} FloatShape;
typedef struct Layout Layout;
Layout* layout_new(Document* d, StyleEngine* se, FontSet* fs, const LayoutHooks* h);
void layout_free(Layout* l);
void layout_set_poll(Layout* l, bool (*stop)(void* ud), void* ud);
bool layout_stopped(const Layout* l);
void layout_set_viewport(Layout* l, f32 w, f32 h, bool classic_scrollbars);

typedef struct LayoutPages {
    void* ud;
    bool rtl;
    f32 (*size)(void* ud, int index, Atom name, bool blank, f32* w);
} LayoutPages;

typedef struct LayoutPage {
    f32 top, h, w;
    Atom name;
    bool blank;
} LayoutPage;

void layout_set_pages(Layout* l, const LayoutPages* of);
int layout_page_count(const Layout* l);
LayoutPage layout_page(const Layout* l, int i);
Rect layout_page_rect(const Layout* l, int i);
f32 layout_block_start(const Layout* l, Rect r);
f32 layout_block_end(const Layout* l, Rect r);

typedef struct PageCopy {
    Rect from;
    f32 down;
} PageCopy;

int layout_page_copies(const Layout* l, int i, PageCopy* out, int cap);
bool layout_scroll_span(const Layout* l, const TimelineQuery* q, ScrollSpan* o);
f64 layout_scroll_shift(const Layout* l, const TimelineQuery* q, f64 at);
bool layout_outdated(const Layout* l);
void layout_keep_options(Layout* l);
bool layout_update(Layout* l);
Box* layout_root(Layout* l);
Box* box_of(Node* n);
Rect box_page_rect(Box* b, bool with_transforms);
Rect box_rect_in(Box* b, const Box* s, bool tf);
bool box_moves_with(const Box* b, const Box* s);
bool box_follows_scroll(const Box* b, int axis);
u8 box_stuck_sides(const Box* b);
Mat box_transform(Box* b);
void node_client_rects(Layout* l, Node* n, void (*cb)(void*, Rect), void* ud);
void text_range_rects(Layout* l, Text* t, u32 off16_a, u32 off16_b, void (*cb)(void*, Rect),
                      void* ud);
void text_byte_rects(Layout* l, Text* t, size_t a, size_t b, void (*cb)(void*, Rect), void* ud);
bool text_seen(Layout* l, Text* t, Rect seen, size_t* a, size_t* b);
Rect box_padding_rect(Box* b);
Rect box_content_rect(Box* b);
Rect box_clip_edge(const Box* b);
void box_set_scroll(Box* b, f32 x, f32 y);
void box_scroll_range(Box* b, f32* max_x, f32* max_y);
Rect box_scroll_area(Box* b);
void box_overflow_range(Box* b, f32* max_x, f32* max_y);
bool box_is_scroller(const Box* b);
bool layout_caret_from_point(Layout* l, f32 px, f32 py, Text** t, u32* off16);
Rect layout_caret_rect(Layout* l, Node* n, u32 off16);
bool layout_control_caret_from_point(Layout* l, Element* control, f32 px, f32 py, u32* off16);
void layout_used_values(Layout* l, Element* e, UsedValues* out, Arena* a);
void layout_used_values_of(Layout* l, Element* e, int pseudo, UsedValues* out, Arena* a);
void layout_dump(Layout* l, Buf* out);

typedef struct TableEdge {
    Rect r;
    const Box* from;
    u8 side;
    bool vertical;
} TableEdge;

typedef struct TableColCell {
    const Box *cell, *col;
} TableColCell;

typedef struct TableCopies {
    const Box* b;
    const f32* down;
    int n;
} TableCopies;

typedef struct TableParts {
    const TableEdge* edges;
    int nedges;
    const TableColCell* cells;
    int ncells;
    TableCopies heads, feet;
} TableParts;

bool text_sideways(const ComputedStyle* cs);
bool text_stands(const ComputedStyle* cs, u32 cp);

typedef struct EmphasisMark {
    u32 cp, gid;
    Font* f;
    bool under;
    f32 size, asc, desc;
} EmphasisMark;

bool layout_emphasis(Layout* l, const ComputedStyle* cs, EmphasisMark* out);
bool clip_shape_path(const ClipPath* cp, Rect box, Path* out);

enum { BOX_CORNERS = 12 };

/**
 * Layout or paint containment, which internal table boxes but cells do not have, nor inline ones.
 * @param b (const Box*)
 * @return (bool)
 */
static inline bool box_is_contained(const Box* b) {
    return b->kind != BOX_INLINE && b->kind != BOX_TEXT && !b->anonymous && b->kind != BOX_TABLE &&
           b->kind != BOX_TABLE_SECTION && b->kind != BOX_TABLE_ROW && b->kind != BOX_TABLE_COL &&
           ((b->cs->contain & (4 | 16) && b->cs->display != DISP_RUBY_TEXT) ||
            b->cs->content_visibility);
}

/**
 * Tell whether `content-visibility: hidden` hides what is inside a box: only where size containment
 * applies, which tables and their parts, cells included, are not.
 * @param b (const Box*)
 * @return (bool)
 */
static inline bool box_skips_contents(const Box* b) {
    return b->cs->content_visibility == 2 && b->kind != BOX_INLINE && b->kind != BOX_TABLE &&
           b->kind != BOX_TABLE_WRAPPER && b->kind != BOX_TABLE_SECTION &&
           b->kind != BOX_TABLE_ROW && b->kind != BOX_TABLE_COL && b->kind != BOX_TABLE_CELL;
}

bool box_radii(const ComputedStyle* cs, f32 w, f32 h, f32 r[BOX_CORNERS]);
void box_path(Path* out, Rect border, const f32 rad[BOX_CORNERS], const f32 in[4]);
void box_grown_radii(Rect box, const f32 rad[BOX_CORNERS], const f32 in[4], f32 out[8]);
bool box_shaped(const f32 rad[BOX_CORNERS]);
void box_inner_radii(const f32 r[BOX_CORNERS], f32 t, f32 ri, f32 bo, f32 l, f32 out[BOX_CORNERS]);
bool box_shape_path(const ComputedStyle* cs, const ClipPath* cp, Rect bb, const f32 in[4],
                    Path* out);
bool motion_transform(const Element* e, const ComputedStyle* cs, Rect area,
                      const f32 rad[BOX_CORNERS], const f32 in[4], f32 w, f32 h, Point origin,
                      Mat* out);
extern bool (*motion_url)(const Element* from, Str url, Path* out);

typedef struct BoxSlice {
    Rect full, clip;
} BoxSlice;

typedef struct BoxSlices {
    int n;
    BoxSlice s[];
} BoxSlices;

typedef struct ColumnRules {
    int n;
    Rect r[];
} ColumnRules;

u32 layout_images_version(const Layout* l);
Box* layout_next_new(Layout* l);
u32 layout_version(const Layout* l);
u32 layout_tree_version(const Layout* l);
bool box_transform3d(const Box* b, f64 m[16]);
Document* layout_document(const Layout* l);
StyleEngine* layout_styles(const Layout* l);
FontSet* layout_fonts(const Layout* l);
#endif
