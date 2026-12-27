#ifndef TEXT_H
#define TEXT_H
#include "gfx.h"
void text_init(void);
void text_find_fonts(void);

typedef struct FontSource {
    void* ud;
    bool (*index)(void* ud, Buf* out);
    const u8* (*file)(void* ud, const char* path, size_t* n);
} FontSource;

void text_set_source(const FontSource* s);
void text_index(Buf* out);
bool text_installed(Str path);
Font* font_load(Str data, int index);
Font* font_custom(int n, bool (*outline)(void* ud, u32 gid, Path* out), void (*drop)(void* ud),
                  void* ud);
void font_ref(Font* f);
void font_unref(Font* f);

typedef struct FontMetrics {
    f32 ascent, descent, line_gap, x_height, cap_height, underline_pos, underline_thick, strike_pos,
        strike_thick, zero_width, ideo_width;
} FontMetrics;

FontMetrics font_metrics(Font* f, f32 size);

typedef struct FontBaselines {
    f32 alphabetic, hanging, math, central, ideo_under, ideo_over, face_under, face_over;
} FontBaselines;

FontBaselines font_baselines(Font* f, f32 size);
Str font_family(Font* f);
int font_weight(Font* f);
bool font_italic(Font* f);
u32 font_glyph(Font* f, u32 cp);
f32 font_advance(Font* f, u32 gid, f32 size);
bool font_glyph_box(Font* f, u32 gid, Rect* r);
f32 font_vert_advance(Font* f, u32 gid, f32 size);
Font* font_local(Str name);
bool font_has_feature(Font* f, const char tag[4]);

typedef struct FontVariation {
    char tag[4];
    f32 value;
} FontVariation;

typedef struct FontFeature {
    char tag[4];
    u32 value;
} FontFeature;
typedef struct FontSet FontSet;
FontSet* fontset_new(void);
void fontset_free(FontSet* fs);
u32 fontset_add(FontSet* fs, Str family, int wmin, int wmax, f32 smin, f32 smax, int style,
                const u32* ranges, int nranges, Font* font);
void fontset_set_font(FontSet* fs, u32 id, Font* font);

typedef struct FontAdjust {
    f32 size, ascent, descent, line_gap;
} FontAdjust;

void fontset_set_adjust(FontSet* fs, u32 id, FontAdjust a);
void fontset_remove(FontSet* fs, u32 id);

typedef struct FontDesc {
    const Atom* families;
    int nfamilies;
    f32 size;
    int weight;
    f32 stretch;
    int style;
    Atom lang;
    const FontVariation* vars;
    int nvars;
    bool plain_size;
    u8 no_synthesis;
    u8 adjust_by;
    f32 adjust;
} FontDesc;

enum { FONT_BY_EX = 1, FONT_BY_CAP, FONT_BY_CH, FONT_BY_IC_WIDTH, FONT_BY_IC_HEIGHT };

typedef struct FontStack FontStack;
FontStack* fontstack_get(FontSet* fs, const FontDesc* d);
Font* fontstack_primary(FontStack* st);
Font* fontstack_for_cp(FontStack* st, u32 cp, u32 next_cp);
f32 fontstack_size(const FontStack* st);
u32 fontset_generation(const FontSet* fs);
bool fontset_needs(FontSet* fs, const FontDesc* d, u32 cp, u32* id);
int fontset_match(FontSet* fs, const FontDesc* d, u32 cp, u32* ids, int cap);

typedef struct ShapedGlyph {
    u32 gid;
    u32 cluster;
    f32 dx, dy, adv;
} ShapedGlyph;

typedef struct ShapedRun {
    Font* font;
    f32 size;
    f32 synth_bold, synth_skew;
    u8 level;
    u32 start, end;
    ShapedGlyph* g;
    int n;
    f32 width;
} ShapedRun;

typedef struct ShapeOpts {
    bool rtl;
    f32 letter_spacing, word_spacing;
    const FontFeature* features;
    int nfeatures;
    bool no_kerning, no_ligatures;
    Atom lang;
} ShapeOpts;

ShapedRun* text_shape(FontStack* st, Str text, const ShapeOpts* o, Arena* a, int* nruns);
f32 text_width(FontStack* st, Str text, const ShapeOpts* o);
#endif
