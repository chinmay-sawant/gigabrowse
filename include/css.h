#ifndef CSS_H
#define CSS_H
#include "dom.h"
#include "gfx.h"
#include "text.h"

typedef enum {
    LEN_AUTO,
    LEN_PX,
    LEN_PCT,
    LEN_CALC,
    LEN_NONE,
    LEN_NORMAL,
    LEN_MIN_CONTENT,
    LEN_MAX_CONTENT,
    LEN_FIT_CONTENT,
    LEN_STRETCH,
    LEN_CONTENT,
    LEN_FR
} LenKind;
typedef struct CalcNode CalcNode;

typedef struct Len {
    u8 kind;
    f32 v;
    f32 pct;
    const CalcNode* calc;
} Len;

f32 len_resolve(Len l, f32 basis);

/**
 * A CALC with calc and pct 1 is a calc-size() on a percentage: for layout like any other, but it
 * does not animate to and from keywords. calc-size(): `calc` beside a keyword is a calculation on
 * the size that the keyword gives. Beside PX: `v` is its value with percentages of nothing.
 * @param l (Len)
 * @return (bool)
 */
static inline bool len_sized(Len l) {
    return l.calc && l.kind != LEN_CALC &&
           !((l.kind == LEN_FIT_CONTENT || l.kind == LEN_STRETCH) && l.pct != -1);
}

/**
 * Report whether fit-content or stretch was given a length to work with.
 * @param l (Len)
 * @return (bool)
 */
static inline bool len_has_arg(Len l) {
    return (l.kind == LEN_FIT_CONTENT || l.kind == LEN_STRETCH) && (l.v != 0 || l.pct != -1);
}

f32 len_calc_size(Len l, f32 size, f32 basis);

/**
 * Report whether a length is `auto`.
 * @param l (Len)
 * @return (bool)
 */
static inline bool len_is_auto(Len l) { return l.kind == LEN_AUTO; }

/**
 * Report whether a length is a percentage or a calc(), so that it may need a basis.
 * @param l (Len)
 * @return (bool)
 */
static inline bool len_has_pct(Len l) { return l.kind == LEN_PCT || l.kind == LEN_CALC; }

typedef enum {
    DISP_NONE,
    DISP_CONTENTS,
    DISP_BLOCK,
    DISP_FLOW_ROOT,
    DISP_INLINE,
    DISP_INLINE_BLOCK,
    DISP_LIST_ITEM,
    DISP_FLEX,
    DISP_INLINE_FLEX,
    DISP_GRID,
    DISP_INLINE_GRID,
    DISP_TABLE,
    DISP_INLINE_TABLE,
    DISP_TABLE_ROW_GROUP,
    DISP_TABLE_HEADER_GROUP,
    DISP_TABLE_FOOTER_GROUP,
    DISP_TABLE_ROW,
    DISP_TABLE_CELL,
    DISP_TABLE_COLUMN,
    DISP_TABLE_COLUMN_GROUP,
    DISP_TABLE_CAPTION,
    DISP_RUBY,
    DISP_RUBY_TEXT
} Display;

typedef enum { POS_STATIC, POS_RELATIVE, POS_ABSOLUTE, POS_FIXED, POS_STICKY } Position;

typedef enum { FLOAT_NONE, FLOAT_LEFT, FLOAT_RIGHT } FloatKind;

typedef enum { OVF_VISIBLE, OVF_HIDDEN, OVF_CLIP, OVF_SCROLL, OVF_AUTO } Overflow;

typedef enum { VIS_VISIBLE, VIS_HIDDEN, VIS_COLLAPSE } Visibility;

typedef enum {
    BS_NONE,
    BS_HIDDEN,
    BS_DOTTED,
    BS_DASHED,
    BS_SOLID,
    BS_DOUBLE,
    BS_GROOVE,
    BS_RIDGE,
    BS_INSET,
    BS_OUTSET
} BorderStyle;

typedef enum { WS_NORMAL, WS_PRE, WS_NOWRAP, WS_PRE_WRAP, WS_PRE_LINE, WS_BREAK_SPACES } WhiteSpace;

typedef enum {
    TA_START,
    TA_END,
    TA_LEFT,
    TA_RIGHT,
    TA_CENTER,
    TA_JUSTIFY,
    TA_MATCH_PARENT,
    TA_WEBKIT_LEFT,
    TA_WEBKIT_CENTER,
    TA_WEBKIT_RIGHT
} TextAlign;

typedef enum {
    VA_BASELINE,
    VA_SUB,
    VA_SUPER,
    VA_TOP,
    VA_TEXT_TOP,
    VA_MIDDLE,
    VA_BOTTOM,
    VA_TEXT_BOTTOM,
    VA_LEN
} VAlign;

typedef enum {
    AL_AUTO,
    AL_NORMAL,
    AL_STRETCH,
    AL_START,
    AL_END,
    AL_CENTER,
    AL_FLEX_START,
    AL_FLEX_END,
    AL_SELF_START,
    AL_SELF_END,
    AL_LEFT,
    AL_RIGHT,
    AL_BASELINE,
    AL_LAST_BASELINE,
    AL_BETWEEN,
    AL_AROUND,
    AL_EVENLY,
    AL_ANCHOR_CENTER
} AlignKind;

typedef struct Align {
    u8 kind;
    bool safe, unsafe;
} Align;

enum { SIDE_TOP, SIDE_RIGHT, SIDE_BOTTOM, SIDE_LEFT };

typedef enum {
    CUR_AUTO,
    CUR_DEFAULT,
    CUR_NONE,
    CUR_CONTEXT_MENU,
    CUR_HELP,
    CUR_POINTER,
    CUR_PROGRESS,
    CUR_WAIT,
    CUR_CELL,
    CUR_CROSSHAIR,
    CUR_TEXT,
    CUR_VERTICAL_TEXT,
    CUR_ALIAS,
    CUR_COPY,
    CUR_MOVE,
    CUR_NO_DROP,
    CUR_NOT_ALLOWED,
    CUR_GRAB,
    CUR_GRABBING,
    CUR_E_RESIZE,
    CUR_N_RESIZE,
    CUR_NE_RESIZE,
    CUR_NW_RESIZE,
    CUR_S_RESIZE,
    CUR_SE_RESIZE,
    CUR_SW_RESIZE,
    CUR_W_RESIZE,
    CUR_EW_RESIZE,
    CUR_NS_RESIZE,
    CUR_NESW_RESIZE,
    CUR_NWSE_RESIZE,
    CUR_COL_RESIZE,
    CUR_ROW_RESIZE,
    CUR_ALL_SCROLL,
    CUR_ZOOM_IN,
    CUR_ZOOM_OUT
} CssCursor;

typedef struct CssImage {
    enum { IMG_NONE, IMG_URL, IMG_LINEAR, IMG_RADIAL, IMG_CONIC } kind;

    Str url;
    void* res;
    const struct ReplacedInfo* vector;
    f32 density;
    bool as_stored;
    f32 angle;
    bool to_corner;
    i8 cx, cy;
    u8 shape, extent;
    Len rx, ry, px, py;

    struct {
        Color c;
        Len pos;
        bool has_pos, is_hint;
    }* stops;

    int nstops;
    bool repeat;
    const struct ColorAbs* abs;
    u8 space, hue;
} CssImage;

Color css_image_mix(const CssImage* im, int i, int j, f32 t);

typedef struct BgLayer {
    CssImage img;
    Len pos_x, pos_y;
    Len size_w, size_h;
    u8 size_kw;
    u8 repeat_x, repeat_y;
    u8 clip, origin;
    u8 attach;
    u8 blend;
} BgLayer;

typedef struct Shadow {
    f32 x, y, blur, spread;
    Color c;
    bool inset, current;
} Shadow;

typedef struct Transform {
    enum {
        TF_TRANSLATE,
        TF_SCALE,
        TF_ROTATE,
        TF_SKEW,
        TF_MATRIX,
        TF_MATRIX3D,
        TF_PERSPECTIVE,
        TF_ROTATE3D
    } kind;

    Len lx, ly;
    f32 v[16];
} Transform;

typedef struct ClipPath {
    enum {
        CLIP_NONE,
        CLIP_INSET,
        CLIP_CIRCLE,
        CLIP_ELLIPSE,
        CLIP_POLYGON,
        CLIP_PATH,
        CLIP_URL,
        CLIP_SHAPE
    } kind;

    Len v[8];
    Len radii[8];
    Len* pts;
    int npts;
    bool evenodd;
    u8 radius_kw[2];
    Str str;
    f32 zoom;
    u8 box;
    const struct ShapeCmd* cmds;
    int ncmds;
    bool only_box;
} ClipPath;

typedef struct ShapeCmd {
    enum {
        SHAPE_MOVE,
        SHAPE_LINE,
        SHAPE_HLINE,
        SHAPE_VLINE,
        SHAPE_CURVE,
        SHAPE_SMOOTH,
        SHAPE_ARC,
        SHAPE_CLOSE
    } op;

    bool by, large, cw, one_radius;
    u8 nctl, from[2];
    Len v[6];
    Len r[2];
    f32 angle;
} ShapeCmd;

typedef struct Content {
    struct {
        enum {
            CT_STR,
            CT_ATTR,
            CT_IMAGE,
            CT_COUNTER,
            CT_COUNTERS,
            CT_OPEN_QUOTE,
            CT_CLOSE_QUOTE,
            CT_NO_OPEN_QUOTE,
            CT_NO_CLOSE_QUOTE
        } kind;

        Str s, sep;
        Atom name, list_style;
        CssImage img;
    }* items;

    int n;
    bool none;
    Str alt;
} Content;

typedef struct CounterOp {
    Atom name;
    i32 v;
    u8 rev;
} CounterOp;

typedef struct GridTrack {
    Len min, max;
    Atom* names;
    int nnames;
    bool is_subgrid;
} GridTrack;

typedef struct GridTemplate {
    GridTrack* tracks;
    int n;
    Atom* end_names;
    int nend;
    int auto_at, auto_n;
    bool auto_fit;
    bool subgrid;
    int auto_lead, auto_trail;
} GridTemplate;

typedef struct GridLine {
    u8 kind;
    i32 n;
    Atom name;
} GridLine;

typedef struct GridArea {
    Atom name;
    int r0, c0, r1, c1;
} GridArea;

typedef struct Timing {
    u8 kind;
    f32 v[4];
    int steps;
    u8 jump;

    struct {
        f32 x, y;
    }* pts;

    int npts;
} Timing;

typedef struct Transition {
    u16 prop;
    Atom custom;
    f32 dur, delay;
    Timing tf;
    bool discrete;
} Transition;

typedef struct Animation {
    Atom name;
    f32 dur, delay, iters;
    u8 dir, fill;
    bool paused;
    Timing tf;
    u8 composition;
} Animation;

typedef struct ComputedStyle {
    u32 refs;
    u8 display, orig_display, position, float_, clear, visibility, box_sizing;
    u8 overflow_x, overflow_y, isolation, contain, content_visibility, direction, writing_mode,
        unicode_bidi;
    Len width, height, min_w, min_h, max_w, max_h;
    Len margin[4], padding[4], inset[4];
    f32 border_w[4];
    u8 border_s[4];
    Color border_c[4];
    Len radius[8];
    f32 corner[4];
    f32 outline_w, outline_off;
    u8 outline_s;
    Color outline_c;
    u8 outline_is;
    bool z_auto;
    i32 z_index;
    f32 aspect_ratio;
    bool aspect_auto;
    u8 object_fit;
    Len object_x, object_y;
    Color color;
    const Atom* families;
    int nfamilies;
    f32 font_size;
    i32 font_weight;
    f32 font_stretch;
    u8 font_style, font_kerning, font_variant_caps, font_synthesis;
    const FontFeature* font_features;
    int nfont_features;
    const FontVariation* font_vars;
    int nfont_vars;
    f32 line_height;
    bool line_height_normal;
    f32 letter_spacing, word_spacing;
    Len text_indent;
    u8 text_align, text_align_last, text_transform, white_space, word_break, overflow_wrap,
        line_break, hyphens, text_overflow, text_wrap;
    f32 tab_size;
    bool tab_size_px;
    Atom lang;
    u8 text_rendering;
    u8 vertical_align;
    Len valign_len;
    u8 deco_line, deco_style;
    Color deco_color;
    f32 deco_thick, underline_off;
    bool underline_off_auto;
    const Shadow* text_shadow;
    int ntext_shadow;
    u8 list_position;
    Atom list_type;
    CssImage list_image;
    Str list_str;
    const Str* quotes;
    int nquotes;
    bool quotes_auto;
    Color bg_color;
    const BgLayer* bg;
    int nbg;
    const Shadow* box_shadow;
    int nbox_shadow;
    f32 opacity;
    u8 mix_blend;
    const Transform* transform;
    int ntransform;
    Len torigin_x, torigin_y;
    f32 torigin_z;
    Len perspective;
    bool preserve_3d, backface_hidden;
    const Transform* indiv_transform[3];
    const Filter* filter;
    int nfilter;
    const Filter* backdrop;
    int nbackdrop;
    ClipPath clip_path;
    const BgLayer* mask;
    int nmask;
    u8 mask_mode;
    CssImage border_image;
    f32 bi_slice[4];
    bool bi_fill;
    Len bi_width[4];
    f32 bi_outset[4];
    u8 bi_repeat[2];
    bool bi_slice_pct[4], bi_width_num[4];
    u8 image_rendering, cursor;
    bool pointer_events_none;
    u8 user_select, resize, appearance, touch_action, will_change;
    Color caret_color, accent_color;
    bool accent_auto, caret_auto;
    u8 color_scheme;
    u8 flex_dir, flex_wrap;
    bool flex_balance;
    i32 flex_lines;
    f32 flex_grow, flex_shrink;
    Len flex_basis;
    i32 order;
    Align align_items, align_self, align_content, justify_items, justify_self, justify_content;
    Len row_gap, col_gap;
    const GridTemplate *grid_rows, *grid_cols;
    const GridTrack *auto_rows, *auto_cols;
    int nauto_rows, nauto_cols;
    u8 grid_flow;
    bool lanes;
    u8 lanes_dir;
    u8 lanes_pack;
    Len fit_tolerance;
    const GridArea* areas;
    int nareas, area_rows, area_cols;
    GridLine row_start, row_end, col_start, col_end;
    u8 table_layout, border_collapse, caption_side, empty_cells;
    f32 border_spacing_x, border_spacing_y;
    i32 col_count;
    Len col_width;
    f32 col_rule_w;
    u8 col_rule_s;
    Color col_rule_c;
    u8 col_span_all, col_fill, break_before, break_after, break_inside;
    i32 orphans, widows;
    Content content;
    const CounterOp *cnt_reset, *cnt_inc, *cnt_set;
    int ncnt_reset, ncnt_inc, ncnt_set;
    i32 line_clamp;
    bool clamps;
    u8 fill_kind, stroke_kind;
    Color fill, stroke;
    Str fill_url, stroke_url;
    f32 fill_opacity, stroke_opacity;
    u8 fill_rule, clip_rule, stroke_cap, stroke_join, text_anchor, dominant_baseline;
    Len stroke_width, stroke_dashoff;
    f32 stroke_miter;
    const Len* stroke_dash;
    int nstroke_dash;
    Color stop_color;
    f32 stop_opacity;
    Color flood_color;
    f32 flood_opacity;
    bool flood_current;
    u8 scroll_behavior, overscroll_x, overscroll_y, scroll_snap_type, scroll_snap_align,
        scroll_snap_stop, scrollbar_width, overflow_anchor, scrollbar_gutter;
    Len scroll_margin[4], scroll_padding[4];
    const Transition* transitions;
    int ntransitions;
    const Animation* animations;
    int nanimations;
    u8 overlay;
    u8 container_type;
    bool container_scrolls;
    const Atom* container_names;
    int ncontainer_names;
    const Map* vars;
    void* priv;
    f32 line_height_num;
    u8 white_space_collapse, text_wrap_mode, text_wrap_style;
    u8 fv_ligatures, fv_position;
    u16 fv_numeric, fv_east_asian;
    int nfont_features_own;
    Color text_fill;
    bool text_fill_current;
    Len persp_x, persp_y;
    u8 transform_box;
    bool bi_outset_num[4];
    bool justify_legacy;
    u8 print_color_adjust;
    u8 box_orient;
    bool dark;
    bool author_box;
    f32 zoom;
    const struct ShapeOutside* shape_outside;
    const ClipPath* view_box;
    const ClipPath* border_shape;
    Len shape_margin;
    f32 shape_threshold;
    const struct Motion* motion;
    Len offset_distance, offset_x, offset_y, offset_anchor_x, offset_anchor_y;
    u8 offset_at;
    bool offset_anchored, offset_fixed;
    f32 offset_angle;
} ComputedStyle;

typedef struct Motion {
    ClipPath path;
    bool centred;
    u8 size;
    bool contain;
    f32 angle;
} Motion;

typedef struct ShapeOutside {
    ClipPath path;
    CssImage img;
} ShapeOutside;

typedef struct Sheet Sheet;
typedef struct Rule Rule;
typedef struct Decls Decls;

typedef enum { ORIGIN_UA, ORIGIN_USER, ORIGIN_AUTHOR } Origin;

Sheet* sheet_parse(Str css, Str base_url, Origin o);
void sheet_ref(Sheet* s);
void sheet_unref(Sheet* s);
bool sheet_next_import(Sheet* s, int i, Str* url, Str* media);
void sheet_set_import(Sheet* s, int i, Sheet* child);
void sheet_set_media(Sheet* s, Str media);
Str sheet_media(Sheet* s);
void sheet_set_disabled(Sheet* s, bool d);
bool sheet_disabled(const Sheet* s);

typedef enum {
    RULE_STYLE         = 1,
    RULE_IMPORT        = 3,
    RULE_MEDIA         = 4,
    RULE_FONT_FACE     = 5,
    RULE_PAGE          = 6,
    RULE_KEYFRAMES     = 7,
    RULE_KEYFRAME      = 8,
    RULE_MARGIN        = 9,
    RULE_NAMESPACE     = 10,
    RULE_COUNTER_STYLE = 11,
    RULE_SUPPORTS      = 12,
    RULE_LAYER_BLOCK   = 100,
    RULE_LAYER_STATEMENT,
    RULE_CONTAINER,
    RULE_PROPERTY,
    RULE_SCOPE,
    RULE_STARTING_STYLE,
    RULE_NESTED_DECLS,
    RULE_FONT_PALETTE_VALUES,
    RULE_VIEW_TRANSITION,
    RULE_POSITION_TRY,
    RULE_FONT_FEATURE_VALUES = 14
} RuleType;

int sheet_nrules(Sheet* s);
Rule* sheet_rule(Sheet* s, int i);
int sheet_insert_rule(Sheet* s, Str text, int index, const char** exc);
bool sheet_delete_rule(Sheet* s, int i, const char** exc);
RuleType rule_type(Rule* r);
int rule_nchildren(Rule* r);
Rule* rule_child(Rule* r, int i);
Rule* rule_parent(Rule* r);
Sheet* rule_sheet(Rule* r);
int rule_insert(Rule* r, Str text, int i, const char** exc);
bool rule_remove(Rule* r, int i, const char** exc);
int rule_nconditions(Rule* r);
Str rule_condition_at(Rule* r, int i, Buf* query);
int rule_nfeatures(Rule* r);
Str rule_feature(Rule* r, int i, int* block, const u32** values, int* n);
void rule_feature_set(Rule* r, int block, Str name, const u32* values, int n);
void rule_text(Rule* r, Buf* out);
void rule_prelude(Rule* r, Buf* out);
bool rule_set_prelude(Rule* r, Str s);
Decls* rule_decls(Rule* r);
Decls* decls_parse(Str css, Str base_url);
void decls_free(Decls* d);
int decls_count(const Decls* d);
Str decls_name(const Decls* d, int i);
void decls_get(const Decls* d, Str prop, Buf* out);
bool decls_important(const Decls* d, Str prop);
bool decls_set(Decls* d, Str prop, Str value, bool important);
u32 decls_version(const Decls* d);
bool decls_remove(Decls* d, Str prop);
void decls_text(const Decls* d, Buf* out);
void decls_set_text(Decls* d, Str css);

int css_prop_id(Str name);
Str css_prop_name(int id);
int css_prop_count(void);
bool css_supports(Str prop, Str value);
bool css_supports_condition(Str cond);

typedef struct Selector Selector;
Selector* selector_parse(Str s, bool nested, bool forgiving);
void selector_free(Selector* s);
bool selector_matches(const Selector* s, Element* e, Node* scope);
Element* selector_query(const Selector* s, Node* root);
void selector_query_all(const Selector* s, Node* root, void (*cb)(void*, Element*), void* ud);
void selector_text(const Selector* s, Buf* out);

typedef struct MediaEnv {
    f32 width, height, dpr;
    bool dark, reduced_motion, print, hover, fine_pointer;
    f32 page_zoom;
    f32 device_w, device_h;
    u8 page_scheme;
    f32 text_scale;
    bool more_contrast, forced;
} MediaEnv;
typedef struct StyleEngine StyleEngine;

enum { SCROLLER_NEAREST, SCROLLER_ROOT, SCROLLER_SELF };

enum { SCROLL_BLOCK, SCROLL_INLINE, SCROLL_X, SCROLL_Y };

typedef struct TimelineQuery {
    Element* e;
    int pseudo;
    u8 scroller, axis;
    bool view;
} TimelineQuery;

typedef struct ScrollSpan {
    f64 at, max;
    f64 port;
    f64 pad[2];
    f64 from, size;
    bool sticky;
    Element* source;
} ScrollSpan;

typedef struct ScrollState {
    u8 stuck, snapped, scrollable, scrolled;
} ScrollState;

typedef struct StyleHooks {
    void* ud;
    bool (*container_size)(void* ud, Element* e, f32* w, f32* h);
    ScrollState (*scroll_state)(void* ud, Element* e);
    f32 (*anim_time)(void* ud);
    bool (*timeline)(void* ud, const TimelineQuery* q, ScrollSpan* out);
    f64 (*timeline_shift)(void* ud, const TimelineQuery* q, f64 at);
    bool (*inline_ok)(void* ud, Element* e, Str text);
} StyleHooks;

StyleEngine* style_engine_new(Document* d, FontSet* fonts, const StyleHooks* h);
void style_engine_free(StyleEngine* se);
void style_set_env(StyleEngine* se, const MediaEnv* env);
void style_set_sheets(StyleEngine* se, Node* scope, Sheet** sheets, int n);
void style_set_common(StyleEngine* se, Sheet* s);

enum { PAGE_BOXES = 16, PAGE_PORTRAIT = 1, PAGE_LANDSCAPE };

typedef struct PageQuery {
    Atom name;
    bool first, left, blank;
} PageQuery;

typedef struct PageStyle {
    ComputedStyle* cs;
    u8 margins;
    ComputedStyle* boxes[PAGE_BOXES];
    f32 w, h;
    u8 lies;
    int turn;
} PageStyle;

void style_page(StyleEngine* se, const PageQuery* q, PageStyle* out);
void style_page_free(PageStyle* p);
ComputedStyle* style_blank(StyleEngine* se, const ComputedStyle* parent);

typedef struct SourceSize {
    f32 w, h;
    u8 fit;
} SourceSize;

bool css_source_size(Str sizes, const MediaEnv* env, bool auto_ok, SourceSize* out);
bool media_matches(Str query, const MediaEnv* env);
void media_serialize(Str query, Buf* out);

enum { DAMAGE_NONE = 0, DAMAGE_PAINT = 1, DAMAGE_LAYOUT = 2, DAMAGE_TREE = 4 };

bool style_prop_eq(const ComputedStyle* a, const ComputedStyle* b, int prop);
bool style_same_but(const ComputedStyle* a, const ComputedStyle* b, const u16* props, int n);
void style_matches(StyleEngine* se, Element* e, int pseudo,
                   void (*fn)(void* ud, const Decls* d, Origin o, bool inline_), void* ud);
Rule* decls_rule(const Decls* d);
u32 sheet_version(const Sheet* s);
Str sheet_source(const Sheet* s);
Str rule_source(const Rule* r);
void sheet_print(Sheet* s, Buf* out, void (*block)(void* ud, Decls* d, Buf* out), void* ud);
int style_update(StyleEngine* se);
void style_invalidate_all(StyleEngine* se);
ComputedStyle* style_of(StyleEngine* se, Element* e);

enum {
    PSEUDO_BEFORE,
    PSEUDO_AFTER,
    PSEUDO_MARKER,
    PSEUDO_BACKDROP,
    PSEUDO_FIRST_LINE,
    PSEUDO_FIRST_LETTER,
    PSEUDO_PLACEHOLDER,
    PSEUDO_SELECTION,
    PSEUDO_FILE_BUTTON,
    PSEUDO_SCROLLBAR,
    PSEUDO_SLIDER_TRACK = 36,
    PSEUDO_SLIDER_THUMB
};

ComputedStyle* style_of_instance(StyleEngine* se, Element* e, ComputedStyle* parent);
ComputedStyle* style_of_pseudo(StyleEngine* se, Element* e, int pseudo);
ComputedStyle* style_of_highlight(StyleEngine* se, Element* e, Atom name);
ComputedStyle* style_anonymous(const ComputedStyle* parent, Display d);
bool style_var(StyleEngine* se, const ComputedStyle* cs, Str name, Str* out);
Str style_text(const ComputedStyle* cs, int prop);

bool style_uses_pseudo(const StyleEngine* se, int pseudo);
void style_ref(ComputedStyle* cs);
void style_unref(ComputedStyle* cs);

typedef struct UsedValues {
    bool has_box, inset_only;
    f32 width, height, margin[4], padding[4], inset[4];
    const f32 *grid_cols, *grid_rows;
    int ngrid_cols, ngrid_rows, grid_lead[2], grid_reps[2], grid_sub[2];
    Mat transform;
    f32 origin_x, origin_y;
} UsedValues;

bool style_serialize(StyleEngine* se, const ComputedStyle* cs, Str prop, const UsedValues* used,
                     Buf* out);
void font_desc_of(const ComputedStyle* cs, FontDesc* out);

typedef struct FontFaceReq {
    u32 id;
    Str* urls;
    bool* is_local;
    int n;
    Str display;
} FontFaceReq;

const FontFaceReq* style_font_faces(StyleEngine* se, int* n);
bool style_uses_font_metrics(const ComputedStyle* cs);
bool style_tick(StyleEngine* se, f64 now);
bool style_timelines_moved(StyleEngine* se);
bool style_wants_tick(const StyleEngine* se);
typedef struct StyleAnim StyleAnim;

typedef struct AnimEvent {
    Element* target;
    int pseudo;
    const char* type;
    Str name;
    f32 elapsed;
    StyleAnim* anim;
} AnimEvent;

bool style_next_anim_event(StyleEngine* se, AnimEvent* ev);
bool css_parse_color(Str s, Color current, Color* out);
bool css_parse_legacy_color(Str s, Color* out);
void css_serialize_color(Color c, Buf* out);
bool css_parse_font_shorthand(Str s, const ComputedStyle* parent, ComputedStyle** out);
bool css_parse_font_in(Str s, const ComputedStyle* parent, const ComputedStyle* root,
                       ComputedStyle** out);
bool css_parse_transform(Str s, Mat* out);
bool css_parse_length(Str s, f32 em, f32* px);

void css_control_color(Str s, bool alpha, bool p3, Buf* out);
bool css_parse_color_text(Str s, Color current, Color* out, Buf* text);
bool css_parse_filter(Str s, const ComputedStyle* parent, ComputedStyle** out);
Sheet* sheet_parse_q(Str css, Str base_url, Origin o, bool quirks);
void sheet_set_owner(Sheet* s, Element* owner);
Decls* style_inline(StyleEngine* se, Element* e);
void style_inline_changed(StyleEngine* se, Element* e);
bool style_register_property(StyleEngine* se, Str name, Str syntax, bool inherits,
                             const Str* initial, const char** exc);
bool style_containers_changed(StyleEngine* se);
bool style_scroll_states_changed(StyleEngine* se);
bool style_flow_changed(StyleEngine* se);
void style_state_changed(StyleEngine* se, Element* e);
void style_counter(StyleEngine* se, Element* e, Atom style, i32 value, bool marker, Buf* out);

typedef enum { ANIM_TRANSITION, ANIM_CSS, ANIM_SCRIPT } AnimKind;

typedef enum { ANIM_IDLE, ANIM_RUNNING, ANIM_PAUSED, ANIM_FINISHED } AnimPlayState;

typedef struct AnimTiming {
    f64 delay, end_delay, iter_start, iters, dur;
    u8 fill, dir;
    Str easing;
} AnimTiming;

typedef struct AnimKeyframe {
    f64 offset, computed;
    Str easing;
    u8 composite;
    const Str *props, *values;
    int n;
} AnimKeyframe;

typedef struct AnimInfo {
    AnimKind kind;
    Element* target;
    int pseudo;
    Str name;
    AnimPlayState state;
    bool pending;
    u8 composite;
    bool accumulates;
    f64 start, current, rate, end, active_dur, progress, iteration;
    f64 whole;
    f64 from, to;
} AnimInfo;

typedef struct AnimDriver {
    Element* e;
    bool view;
    u8 axis;
    Str inset;
} AnimDriver;

typedef struct DriverReading {
    f64 at;
    f64 from, to;
    Element* source;
} DriverReading;

StyleAnim* style_anim_new(StyleEngine* se, Element* target, int pseudo, const AnimKeyframe* k,
                          int n, const AnimTiming* t, u8 composite, const char** exc);
void style_anim_ref(StyleAnim* a);
void style_anim_unref(StyleAnim* a);
void style_anim_info(const StyleAnim* a, AnimInfo* out);
bool style_anim_play(StyleAnim* a, const char** exc);
bool style_anim_pause(StyleAnim* a, const char** exc);
bool style_anim_reverse(StyleAnim* a, const char** exc);
bool style_anim_finish(StyleAnim* a, const char** exc);
void style_anim_cancel(StyleAnim* a);
bool style_anim_set_current(StyleAnim* a, f64 t, const char** exc);
void style_anim_set_start(StyleAnim* a, f64 t);
void style_anim_set_rate(StyleAnim* a, f64 r);
void style_anim_timing(const StyleAnim* a, AnimTiming* out);
bool style_anim_set_timing(StyleAnim* a, const AnimTiming* t, const char** exc);
int style_anim_keyframes(StyleAnim* a, const AnimKeyframe** out);
bool style_anim_set_keyframes(StyleAnim* a, const AnimKeyframe* k, int n, const char** exc);
void style_anim_commit(StyleAnim* a);
int style_anims(StyleEngine* se, Element* e, bool subtree, StyleAnim** out, int cap);
f64 style_now(const StyleEngine* se);
void style_anim_set_user(StyleAnim* a, void* user);
void* style_anim_user(const StyleAnim* a);
bool style_anim_in_effect(const StyleAnim* a);
void style_anim_set_target(StyleAnim* a, Element* e, int pseudo);
void style_anim_set_composite(StyleAnim* a, u8 composite);
void style_anim_set_accumulates(StyleAnim* a, bool on);
void style_anim_set_timeline(StyleAnim* a, bool active);
void style_anim_drive(StyleAnim* a, const AnimDriver* d);
bool style_anim_driver(StyleAnim* a, AnimDriver* out);
bool style_anim_set_range(StyleAnim* a, bool end, Str text);
Str style_anim_range(const StyleAnim* a, bool end);
bool style_inset_ok(Str text);
DriverReading style_driver_read(StyleEngine* se, const AnimDriver* d);
StyleAnim* style_anim_swap(StyleAnim* a, StyleAnim* src);
void style_anim_take(StyleAnim* to, StyleAnim* from);

Str css_prop_alias(int i);
int css_prop_longhands(void);
void css_escape_ident(Str s, Buf* out);
void style_custom_names(const ComputedStyle* cs, void (*each)(void* ud, Str name), void* ud);
bool style_uses_containers(StyleEngine* se);
ComputedStyle* style_of_pseudo_any(StyleEngine* se, Element* e, int pseudo);

typedef enum {
    RF_NAME,
    RF_URL,
    RF_MEDIA,
    RF_SUPPORTS,
    RF_LAYER,
    RF_QUERY,
    RF_START,
    RF_END,
    RF_SYNTAX,
    RF_INITIAL
} RuleField;

bool rule_field(Rule* r, RuleField f, Buf* out);
bool rule_property_inherits(Rule* r);
Sheet* rule_import(Rule* r);
void rule_set_import_media(Rule* r, Str media);
Str rule_layer_name(Rule* r, int i);
bool rule_condition_true(Rule* r, const MediaEnv* env);
int rule_find_key(Rule* keyframes, Str keys);
void sheet_replace(Sheet* s, Str css);
void sheet_set_href(Sheet* s, Str url);
Str sheet_href(const Sheet* s);
void sheet_set_foreign(Sheet* s, bool foreign);
bool sheet_foreign(const Sheet* s);
Rule* sheet_owner_rule(Sheet* s);
const MediaEnv* style_env(StyleEngine* se);
void style_face_add(StyleEngine* se, Rule* r, bool use);
void style_face_remove(StyleEngine* se, Rule* r);
Rule* style_face_rule(StyleEngine* se, int i);
bool css_parse_matrix(Str s, f64 m[16], bool* flat);

typedef enum {
    SEL_Q_CHECKED,
    SEL_Q_INDETERMINATE,
    SEL_Q_DEFAULT,
    SEL_Q_PLACEHOLDER_SHOWN,
    SEL_Q_READ_WRITE,
    SEL_Q_VALID,
    SEL_Q_INVALID,
    SEL_Q_IN_RANGE,
    SEL_Q_OUT_OF_RANGE,
    SEL_Q_USER_VALID,
    SEL_Q_USER_INVALID,
    SEL_Q_PLAYING,
    SEL_Q_PAUSED,
    SEL_Q_SEEKING,
    SEL_Q_BUFFERING,
    SEL_Q_STALLED,
    SEL_Q_MUTED,
    SEL_Q_VOLUME_LOCKED
} SelQuery;

typedef struct SelHooks {
    void* ud;
    int (*query)(void* ud, const Element* e, SelQuery q);
    bool (*form_value)(void* ud, const Element* e, Str* out);
    bool (*custom_state)(void* ud, const Element* e, Atom state);
    Str (*document_language)(void* ud, const Document* d);
} SelHooks;

void style_transition_gone(StyleEngine* se, Element* root);
bool style_transition_across(StyleEngine* se, Buf* types);
void style_transition_changed(StyleEngine* se);
Element* style_transition_find(Document* d, Str s, bool* valid);
ComputedStyle* style_transition_any(StyleEngine* se, Str s);
Atom css_next_ident(Str s, size_t* at);
void style_transition_name(const Element* e, Buf* out);
void sel_set_hooks(const SelHooks* h);
bool sel_is_disabled(const Element* e);
bool sel_dir_is_rtl(Element* e);

typedef enum {
    ANCHOR_INSIDE,
    ANCHOR_OUTSIDE,
    ANCHOR_LEFT,
    ANCHOR_RIGHT,
    ANCHOR_TOP,
    ANCHOR_BOTTOM,
    ANCHOR_START,
    ANCHOR_END,
    ANCHOR_SELF_START,
    ANCHOR_SELF_END,
    ANCHOR_CENTER,
    ANCHOR_PCT
} AnchorSide;

typedef enum {
    ANCHOR_WIDTH,
    ANCHOR_HEIGHT,
    ANCHOR_BLOCK,
    ANCHOR_INLINE,
    ANCHOR_SELF_BLOCK,
    ANCHOR_SELF_INLINE,
    ANCHOR_SAME
} AnchorDim;

typedef struct AnchorQuery {
    bool size;
    Atom name;
    u8 side;
    f32 pct;
} AnchorQuery;

typedef bool (*AnchorAsk)(void* ud, const AnchorQuery* q, f32* px);
bool len_has_anchor(Len l);
bool len_with_anchors(Len l, f32 basis, AnchorAsk ask, void* ud, f32* px);

typedef struct AreaFlow {
    u8 wm;
    bool rtl;
} AreaFlow;

typedef struct AreaCells {
    u8 lo[2], hi[2];
} AreaCells;

int css_flow_side(AreaFlow f, bool inline_axis, bool end);
bool css_area_cells(Str text, AreaFlow cb, AreaFlow self, AreaCells* out);

typedef enum { TRY_FLIP_BLOCK, TRY_FLIP_INLINE, TRY_FLIP_START, TRY_FLIP_X, TRY_FLIP_Y } TryTactic;

enum { TRY_TACTICS = 5 };

typedef struct PositionTry {
    Str name, area;
    u8 ntactics, tactics[TRY_TACTICS];
} PositionTry;

int css_position_tries(Str text, PositionTry* out, int cap);
bool css_prop_places(Str name);
u32 style_tries_version(const StyleEngine* se);
ComputedStyle* style_of_try(StyleEngine* se, Element* e, int pseudo, Str name);
#endif
