#ifndef TEXT_INTERNAL_H
#define TEXT_INTERNAL_H
#include "text.h"

typedef struct Tab {
    const u8* p;
    u32 n;
} Tab;

/**
 * Read a byte at o; 0 out of range.
 * @param t (Tab)
 * @param o (u64)
 * @return (u8)
 */
static inline u8 t8(Tab t, u64 o) { return o < t.n ? t.p[o] : 0; }

/**
 * Read a big-endian u16 at o; 0 out of range.
 * @param t (Tab)
 * @param o (u64)
 * @return (u16)
 */
static inline u16 t16(Tab t, u64 o) { return o + 2 <= t.n ? (u16)(t.p[o] << 8 | t.p[o + 1]) : 0; }

/**
 * Read a big-endian signed 16-bit value at o; 0 out of range.
 * @param t (Tab)
 * @param o (u64)
 * @return (i16)
 */
static inline i16 ti16(Tab t, u64 o) { return (i16)t16(t, o); }

/**
 * Read a big-endian 24-bit value at o; 0 out of range.
 * @param t (Tab)
 * @param o (u64)
 * @return (u32)
 */
static inline u32 t24(Tab t, u64 o) {
    return o + 3 <= t.n ? (u32)t.p[o] << 16 | (u32)t.p[o + 1] << 8 | t.p[o + 2] : 0;
}

/**
 * Read a big-endian u32 at o; 0 out of range.
 * @param t (Tab)
 * @param o (u64)
 * @return (u32)
 */
static inline u32 t32(Tab t, u64 o) {
    return o + 4 <= t.n
               ? (u32)t.p[o] << 24 | (u32)t.p[o + 1] << 16 | (u32)t.p[o + 2] << 8 | t.p[o + 3]
               : 0;
}

/**
 * Tail of t from off; empty when off is out of range.
 * @param t (Tab)
 * @param off (u64)
 * @return (Tab)
 */
static inline Tab tsub(Tab t, u64 off) {
    return off < t.n ? (Tab){t.p + off, t.n - (u32)off} : (Tab){0};
}

/**
 * Exactly len bytes, or empty.
 * @param t (Tab)
 * @param off (u64)
 * @param len (u64)
 * @return (Tab)
 */
static inline Tab tcut(Tab t, u64 off, u64 len) {
    return off <= t.n && len <= t.n - off ? (Tab){t.p + off, (u32)len} : (Tab){0};
}

#define TAG(a, b, c, d) ((u32)(a) << 24 | (u32)(b) << 16 | (u32)(c) << 8 | (u32)(d))

typedef struct FontData {
    int refs;
    const u8* p;
    size_t n;
    bool mapped;
} FontData;

typedef struct VarStore {
    Tab t;
    f32* scalar;
    int nregions;
} VarStore;

typedef struct Axis {
    u32 tag;
    f32 min, def, max;
} Axis;

#define MAX_AXES 64

typedef struct BitmapEnt {
    u32 gid;
    int strike;
    Surface* s;
    Rect box;
} BitmapEnt;
typedef struct ShapePlan ShapePlan;

typedef struct LookupAccel {
    u64* cover;
} LookupAccel;

typedef struct CffInfo {
    Tab t;
    bool v2, ok, cid;
    u32 gsubrs, charstrings;
    u32 fdselect;
    int nfd;

    struct CffFd {
        u32 subrs;
        f32 scale;
        u16 vsindex;
    }* fd;

    f32 scale;
    VarStore vs;
} CffInfo;

typedef enum { SPACE_UNKNOWN, SPACE_INERT, SPACE_KERNS, SPACE_COMPLEX } SpaceKind;

struct Font {
    int refs;
    u32 uid;
    FontData* data;
    Font* base;
    VEC(Font*) instances;
    bool adjusted;
    FontAdjust adjust;
    Tab head, hhea, hmtx, maxp, cmap, name, os2, post, glyf, loca, cff, cff2, gsub, gpos, gdef,
        kern, morx, kerx, ankr, trak, fvar, avar, gvar, hvar, mvar, colr, cpal, sbix, cblc, cbdt,
        vhea, vmtx, vorg, hvgl, hvpm, feat, base_t;
    f32 upem;
    int nglyphs, nhm, nvm;
    bool loca32;
    Tab cm;
    int cm_fmt;
    Tab cm_uvs;
    bool cm_symbol, cm_mac;
    u32 cache_cp[512];
    u32 cache_gid[512];
    f32* adv;
    f32* vadv;
    Axis* axes;
    int naxes;
    bool ital_axis;
    i16* coords;
    f32 opsz;
    bool vars_ready;
    VarStore hvar_vs, mvar_vs, gdef_vs;
    CffInfo* cffi;
    char* family;
    int weight;
    bool italic;
    bool has_stat, emoji_scale, measured;
    f32 x_top, cap_top;
    f32 baselines[7];
    bool legacy_line;
    LookupAccel* accel[2];
    int naccel[2];
    VEC(ShapePlan*) plans;
    u8 space_kind;
    Tab sel_strike;
    VEC(BitmapEnt) bitmaps;
    bool (*draw)(void* ud, u32 gid, Path* out);
    void (*draw_drop)(void* ud);
    void* draw_ud;
    u16* gprops;
};

extern const FontSource* text_source;
FontData* fdata_from_file(const char* path);
FontData* fdata_new(u8* malloced, size_t n);
void fdata_unref(FontData* d);
Font* font_open(FontData* d, int index);
u32 font_next_uid(void);
int sfnt_num_faces(const u8* p, size_t n);
f32 font_adv_units(Font* f, u32 gid);
f32 font_vadv_units(Font* f, u32 gid);
u32 font_glyph_vs(Font* f, u32 cp, u32 vs);
f32 font_draw_size(Font* f, f32 size);
bool font_name(Font* f, int id, Buf* out);
void font_each_name(Font* f, void (*cb)(void* ctx, int id, Str utf8), void* ctx);
f32 font_stretch(Font* f);
bool font_has_color(Font* f);
void font_metrics_raw(Font* f, f32* asc, f32* desc, f32* gap);
bool font_extents(Font* f, u32 gid, Rect* r);

void var_init_axes(Font* f);
Font* font_instance(Font* f, const u32* tags, const f32* vals, int n);
Font* font_adjusted(Font* f, FontAdjust a);
void vs_init(VarStore* vs, Tab t, const i16* coords, int naxes);
void vs_free(VarStore* vs);
f32 vs_delta(const VarStore* vs, u32 outer, u32 inner);
f32 vs_region_scalars(const VarStore* vs, u32 outer, f32* out, int max, int* n);
void var_prepare(Font* f);
f32 var_hadvance(Font* f, u32 gid, bool* ok);
f32 var_metric(Font* f, u32 tag);
bool gvar_apply(Font* f, u32 gid, const f32* ox, const f32* oy, int n, const u16* ends, int ncont,
                f32* dx, f32* dy);

bool glyf_outline(Font* f, u32 gid, Path* out);
bool glyf_phantom_adv(Font* f, u32 gid, f32* adv);
bool cff_init(Font* f);
void cff_free(Font* f);
bool cff_outline(Font* f, u32 gid, Path* out);
bool hvgl_outline(Font* f, u32 gid, Path* out);
bool font_outline(Font* f, u32 gid, Path* out);
int font_color_layers(Font* f, u32 gid, u32* gids, Color* cols, bool* use_fg, int max);
Surface* font_bitmap(Font* f, u32 gid, f32 size, Rect* box_em);

u8* woff_decode(Str in, size_t* n);

typedef struct StackEnt {
    Font* font;
    f32 synth_bold, synth_skew;
    const u32* ranges;
    int nranges;
    u32 face_id;
} StackEnt;

int stack_find(FontStack* st, const u32* cps, int n);
bool font_covers(Font* f, u32 cp);
const StackEnt* stack_ent(const FontStack* st, int i);
struct WordCache** stack_words(FontStack* st);

typedef struct WordCache WordCache;
bool cp_ignorable(u32 cp);
bool cp_space_like(u32 cp);
u8 cp_flags(u32 cp);
void wordcache_free(WordCache* w);
void plan_free(ShapePlan* p);
void font_free_shaping(Font* f);

enum { GP_BASE = 2, GP_LIG = 4, GP_MARK = 8 };

enum {
    GF_SUBST     = 1,
    GF_LIGATED   = 2,
    GF_MULT      = 4,
    GF_IGNORABLE = 8,
    GF_HIDDEN    = 16,
    GF_ZWJ       = 32,
    GF_ZWNJ      = 64
};

typedef struct GInfo {
    u32 cp, gid, cluster, mask;
    u16 props;
    u8 flags, lig_id, lig_comp, lig_n;
    u8 syl, cat, pos, ccc;
} GInfo;

typedef struct GPosn {
    f32 xa, ya, xo, yo;
    i32 attach;
    u8 attach_kind;
} GPosn;

typedef struct GBuf {
    Font* f;
    GInfo* g;
    int n, cap;
    GPosn* pos;
    bool rtl;
    int max_len;
    i64 ops;
    u8 lig_serial;
} GBuf;

void gbuf_insert(GBuf* b, int at, int count);
void gbuf_delete(GBuf* b, int at, int count);
void gbuf_reverse(GBuf* b, int from, int to);
void gbuf_merge(GBuf* b, int from, int to);

typedef struct PlanLookup {
    u16 index, value;
    u8 stage;
    bool auto_zwnj, auto_zwj, per_syl;
    u32 mask;
} PlanLookup;

typedef struct OtLookups {
    VEC(PlanLookup) l;
} OtLookups;

#define FEAT_MANUAL_ZWNJ 1
#define FEAT_MANUAL_ZWJ 2
#define FEAT_PER_SYL 4
u32 ot_select_langsys(Font* f, int which, const u32* scripts, int ns, u32 lang, u32* chosen);
bool ot_find_feature(Font* f, int which, u32 langsys, u32 tag, u32* feat_off);
u32 ot_required_feature(Font* f, int which, u32 langsys, u32* tag);
void ot_collect(Font* f, int which, u32 feat_off, u32 mask, u16 value, u8 stage, int flags,
                OtLookups* out);
void ot_finish(OtLookups* l);
void ot_apply(GBuf* b, int which, const PlanLookup* l);
void ot_set_props(GBuf* b, int from, int to);
bool ot_would_substitute(Font* f, const OtLookups* l, u32 mask, const u32* gids, int n,
                         bool zero_context);
bool ot_lookup_touches(Font* f, int which, int lookup, u32 gid, bool* complex);
bool ot_has_glyph_classes(Font* f);

typedef struct AatSetting {
    u16 type, sel;
} AatSetting;

void aat_morx(GBuf* b, const AatSetting* set, int nset);
bool aat_kerx(GBuf* b);
bool aat_kern(GBuf* b);
f32 aat_trak(Font* f, f32 size_px);
bool aat_kern_touches(Font* f, u32 gid, bool* complex);
bool aat_morx_touches(Font* f, u32 gid);
bool aat_kern_has(Font* f, bool cross);

typedef enum { SH_DEFAULT, SH_ARABIC, SH_HEBREW, SH_THAI, SH_INDIC, SH_USE, SH_HANGUL } ShaperKind;

u16 ucd_indic(u32 cp);
#endif
