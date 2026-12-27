#ifndef CSS_INT_H
#define CSS_INT_H
#include "css.h"
#include "css_props.h"
#include "syntax.h"
#include "css_kw.h"

Str kw_str(u16 kw);
void css_init(void);

typedef enum {
    CAT_NUM,
    CAT_LEN,
    CAT_PCT,
    CAT_ANGLE,
    CAT_TIME,
    CAT_FREQ,
    CAT_RES,
    CAT_FLEX,
    CAT_COUNT
} Cat;

#define CSS_UNITS(X)                                                                               \
    X(px, LEN, 1)                                                                                  \
    X(cm, LEN, 96 / 2.54)                                                                          \
    X(mm, LEN, 96 / 25.4)                                                                          \
    X(q, LEN, 96 / 101.6)                                                                          \
    X(in, LEN, 96)                                                                                 \
    X(pt, LEN, 96 / 72.0)                                                                          \
    X(pc, LEN, 16)                                                                                 \
    X(em, LEN, 0)                                                                                  \
    X(rem, LEN, 0)                                                                                 \
    X(ex, LEN, 0)                                                                                  \
    X(rex, LEN, 0)                                                                                 \
    X(ch, LEN, 0)                                                                                  \
    X(rch, LEN, 0)                                                                                 \
    X(cap, LEN, 0)                                                                                 \
    X(rcap, LEN, 0)                                                                                \
    X(ic, LEN, 0)                                                                                  \
    X(ric, LEN, 0)                                                                                 \
    X(lh, LEN, 0)                                                                                  \
    X(rlh, LEN, 0)                                                                                 \
    X(vw, LEN, 0)                                                                                  \
    X(vh, LEN, 0)                                                                                  \
    X(vi, LEN, 0)                                                                                  \
    X(vb, LEN, 0)                                                                                  \
    X(vmin, LEN, 0)                                                                                \
    X(vmax, LEN, 0)                                                                                \
    X(svw, LEN, 0)                                                                                 \
    X(svh, LEN, 0)                                                                                 \
    X(svi, LEN, 0)                                                                                 \
    X(svb, LEN, 0)                                                                                 \
    X(svmin, LEN, 0)                                                                               \
    X(svmax, LEN, 0)                                                                               \
    X(lvw, LEN, 0)                                                                                 \
    X(lvh, LEN, 0)                                                                                 \
    X(lvi, LEN, 0)                                                                                 \
    X(lvb, LEN, 0)                                                                                 \
    X(lvmin, LEN, 0)                                                                               \
    X(lvmax, LEN, 0)                                                                               \
    X(dvw, LEN, 0)                                                                                 \
    X(dvh, LEN, 0)                                                                                 \
    X(dvi, LEN, 0)                                                                                 \
    X(dvb, LEN, 0)                                                                                 \
    X(dvmin, LEN, 0)                                                                               \
    X(dvmax, LEN, 0)                                                                               \
    X(cqw, LEN, 0)                                                                                 \
    X(cqh, LEN, 0)                                                                                 \
    X(cqi, LEN, 0)                                                                                 \
    X(cqb, LEN, 0)                                                                                 \
    X(cqmin, LEN, 0)                                                                               \
    X(cqmax, LEN, 0)                                                                               \
    X(deg, ANGLE, 1)                                                                               \
    X(grad, ANGLE, 0.9)                                                                            \
    X(rad, ANGLE, 57.29577951308232)                                                               \
    X(turn, ANGLE, 360)                                                                            \
    X(s, TIME, 1)                                                                                  \
    X(ms, TIME, 0.001)                                                                             \
    X(hz, FREQ, 1)                                                                                 \
    X(khz, FREQ, 1000)                                                                             \
    X(dppx, RES, 1) X(x, RES, 1) X(dpi, RES, 1 / 96.0) X(dpcm, RES, 2.54 / 96) X(fr, FLEX, 1)

enum {
    U_NUM,
    U_PCT,

#define X(u, c, f) U_##u,
    CSS_UNITS(X)
#undef X
        U_COUNT
};

typedef struct UnitDef {
    const char* name;
    u8 cat;
    f64 factor;
} UnitDef;

extern const UnitDef css_units[U_COUNT];
int unit_id(Str s);
u8 cat_unit(u8 cat);

typedef enum {
    CO_LEAF,
    CO_CHANNEL,
    CO_SUM,
    CO_PRODUCT,
    CO_NEGATE,
    CO_INVERT,
    CO_MIN,
    CO_MAX,
    CO_CLAMP,
    CO_ROUND,
    CO_MOD,
    CO_REM,
    CO_ABS,
    CO_SIGN,
    CO_SIN,
    CO_COS,
    CO_TAN,
    CO_ASIN,
    CO_ACOS,
    CO_ATAN,
    CO_ATAN2,
    CO_POW,
    CO_SQRT,
    CO_HYPOT,
    CO_LOG,
    CO_EXP,
    CO_NONE,
    CO_PROGRESS,
    CO_MIX,
    CO_RANDOM,
    CO_ANCHOR,
    CO_ANCHOR_SIZE,
    CO_SIBLING_INDEX,
    CO_SIBLING_COUNT
} CalcOp;

struct CalcNode {
    u8 op, unit;
    u16 kw;
    int n;
    f64 v;
    const CalcNode** k;
};

enum { UX_SIBLING_INDEX = U_COUNT, UX_SIBLING_COUNT, UX_RANDOM };

typedef struct CalcEnv {
    void* ud;
    bool (*unit)(void* ud, u8 unit, f64* px);
    bool (*channel)(void* ud, u16 kw, f64* v);
    bool (*anchor)(void* ud, const CalcNode* c, f64* px);
    bool has_basis;
    f64 basis;
    bool raw_pct;
    f64 zoom;
} CalcEnv;

const CalcNode* calc_simplify(const CalcNode* c, const CalcEnv* env, Arena* a);
bool calc_eval(const CalcNode* c, const CalcEnv* env, f64* out);
void calc_put(Buf* b, const CalcNode* c, bool computed);
const CalcNode* calc_copy(const CalcNode* c, Arena* a);
bool calc_is_math_fn(u16 kw);

typedef enum {
    VT_KW,
    VT_NUM,
    VT_PCT,
    VT_DIM,
    VT_CALC,
    VT_STR,
    VT_IDENT,
    VT_URL,
    VT_COLOR,
    VT_DELIM,
    VT_FN,
    VT_SEQ,
    VT_LIST,
    VT_COMMA,
    VT_URANGE,
    VT_WIDE,
    VT_RAW,
    VT_PENDING,
    VT_NATIVE
} ValType;
typedef struct ColorVal ColorVal;
typedef struct Val Val;

typedef struct UrlVal {
    Str raw, abs, mods;
} UrlVal;

typedef struct RawVal {
    Str text;
    const Tok* toks;
    int n;
    bool has_var;
    Str base_url;
} RawVal;

struct Val {
    u8 t, unit;
    u16 kw;
    u32 n;

    union {
        f64 num;
        const char* s;
        const Val** v;
        const CalcNode* calc;
        const ColorVal* col;
        const UrlVal* url;
        const RawVal* raw;
        const void* p;
    };
};

enum { CR_ANY, CR_NONNEG, CR_INT, CR_INT1, CR_01, CR_INT0 };

/**
 * Return the text of a string, identifier or delimiter value; borrowed from the value.
 * @param v (const Val*)
 * @return (Str)
 */
static inline Str val_str(const Val* v) { return (Str){v->s, v->n}; }

/**
 * Report whether a value is the given keyword; NULL is not.
 * @param v (const Val*)
 * @param kw (u16)
 * @return (bool)
 */
static inline bool val_kw(const Val* v, u16 kw) { return v && v->t == VT_KW && v->kw == kw; }

void val_put(Buf* b, const Val* v);
bool val_eq(const Val* a, const Val* b);
Str fn_name(u16 kw);
bool val_leads_with_comma(const Val* v);
bool val_no_names(const Val* v);
bool css_ident_sequence(Str s);
bool css_font_format_ok(const Val* format);
const Val* css_parse_families(Str text, Arena* a);

enum { PALETTES_MAX = 16 };

const Val* css_palette_mix(Arena* a, const Val* in, const Val** pal, const Val** pc, int n);
const Val* val_new_kw(Arena* a, u16 kw);
Val* val_new_num(Arena* a, f64 v);
Val* val_new_dim(Arena* a, f64 v, u8 unit);
Val* val_new_list(Arena* a, u8 type, u16 kw, const Val** v, int n);
#define VT_IS_LIST(t) ((t) >= VT_FN && (t) <= VT_COMMA)

typedef struct G G;

enum { PF_QUIRK_LEN = 1, PF_QUIRK_COLOR = 2, PF_SVG = 4, PF_NO_TREE = 8, PF_TAINTED = 16 };

typedef struct PS {
    const Tok* t;
    int i, n;
    Arena* a;
    const char* src;
    Str base_url;
    u8 flags;
    int depth;
    Atom prop;
    Str written;
} PS;

/**
 * Return the next token without consuming it, or NULL at the end.
 * @param p (const PS*)
 * @return (const Tok*)
 */
static inline const Tok* ps_peek(const PS* p) { return p->i < p->n ? &p->t[p->i] : NULL; }

int css_range_named(Str s);
Str css_range_name(int range);

PS ps_enter(PS* p);
const G* grammar_compile(Str vds);
const G* grammar_compile_syntax(Str syntax, Arena* a);
bool grammar_match(const G* g, PS* p, const Val** out);
bool grammar_match_all(const G* g, PS* p, const Val** out);
void grammar_compile_rules(void);
void decls_init(void);
int grammar_kw_index(const G* g, u16 kw);
u16 grammar_kw_at(const G* g, int i);
bool parse_math(PS* p, u8 cat, bool pct, u16 range, const Val** out);
bool parse_calc_size_sum(PS* p, bool size_ok, const CalcNode** out);
const CalcNode* calc_size_node(Arena* a);
const CalcNode* calc_subst_size(const CalcNode* c, const CalcNode* by, Arena* a);
const CalcNode* calc_nest_size(const CalcNode* c, const CalcNode* by, Arena* a);
bool calc_has_size(const CalcNode* c);
bool calc_has_anchor(const CalcNode* c);
bool calc_needs_anchor(const CalcNode* c);
void calc_put_bare(Buf* b, const CalcNode* c);
const CalcNode* parse_calc_channels(PS* p, const u16* channels, int nch, bool angle_ok, Cat* cat);
bool parse_color(PS* p, const Val** out);
bool parse_position(PS* p, bool three_values, const Val** out);
const Val* image_check(const Val* v);
bool css_url_modifiers(PS* p, Str* out);
Str css_url_join(Str base, Str rel, Arena* a);
bool css_is_wide(u16 kw);
bool css_valid_custom_ident(u16 kw);

typedef enum {
    CS_SRGB_LEGACY,
    CS_HSL,
    CS_HWB,
    CS_LAB,
    CS_LCH,
    CS_OKLAB,
    CS_OKLCH,
    CS_SRGB,
    CS_SRGB_LINEAR,
    CS_P3,
    CS_P3_LINEAR,
    CS_A98,
    CS_PROPHOTO,
    CS_REC2020,
    CS_XYZ_D65,
    CS_XYZ_D50
} ColorSpace;

typedef struct ColorAbs {
    u8 space, none;
    f64 c[3], a;
} ColorAbs;

typedef enum {
    CK_ABS,
    CK_CURRENT,
    CK_SYSTEM,
    CK_LIGHT_DARK,
    CK_MIX,
    CK_RELATIVE,
    CK_EXPR,
    CK_ALPHA,
    CK_CONTRAST,
    CK_LAYERS
} ColorKind;

struct ColorVal {
    u8 kind, space, hue;
    bool legacy;
    u16 kw;
    ColorAbs abs;
    const ColorVal *a, *b;
    f64 pa, pb;
    const CalcNode* e[4];
    u8 ecat[4];
    bool has_pa, has_pb, has_alpha;
    const ColorVal** mix;
    f64* mixp;
    int nmix;
    const CalcNode *ca, *cb, **mixc;
    bool named;
    u8 math;
    u16 blend;
};

typedef struct ColorCtx {
    ColorAbs current;
    bool dark;
    const CalcEnv* env;
} ColorCtx;

ColorAbs color_resolve(const ColorVal* c, const ColorCtx* cx);
Color color_to_srgb(ColorAbs c);
ColorAbs color_convert(ColorAbs c, u8 space);
ColorAbs color_from_srgb(Color c);
ColorAbs color_mix(ColorAbs a, ColorAbs b, f64 t, u8 space, u8 hue);
void color_put_abs(Buf* b, ColorAbs c);
void color_put(Buf* b, const ColorVal* c);
Str color_name_at(int i);
bool color_eq(const ColorVal* a, const ColorVal* b);
bool color_interp_space(PS* p, u8* space, u8* hue);

typedef enum { PK_ENUM, PK_LEN, PK_COLOR, PK_NUM, PK_PX, PK_INT, PK_CUSTOM, PK_TEXT } PropKind;

enum { PI_INHERITED = 1, PI_LOGICAL = 2, PI_POINTER = 4, PI_QUIRK_LEN = 8 };

typedef struct PropDef {
    const char *name, *grammar, *initial;
    u8 kind, flags, damage;

    struct {
        u16 off, size;
    } f[4];
} PropDef;

extern const PropDef css_props[PROP_LONGHANDS];
extern const Val* css_initial_val[PROP_LONGHANDS];
const G* prop_grammar(int prop);

/**
 * Report whether a property id is a shorthand.
 * @param p (int)
 * @return (bool)
 */
static inline bool prop_is_shorthand(int p) { return p >= PROP_LONGHANDS && p < PROP_COUNT; }

int shorthand_longhands(int sh, const u16** out);
int logical_to_physical(int prop, u8 writing_mode, u8 direction);

typedef struct DeclOut {
    u16 prop;
    const Val* v;
} DeclOut;

enum { MAX_LONGHANDS = 40 };

int prop_parse(int prop, PS* p, DeclOut out[MAX_LONGHANDS]);
bool shorthand_put(int sh, const Val* const* v, Buf* b);

typedef struct Decl {
    u16 prop;
    bool important;
    Atom custom;
    const Val* v;
} Decl;

enum { PROP_CUSTOM = PROP_COUNT };

struct Decls {
    VEC(Decl) d;
    Arena* a;
    Arena own;
    Rule* rule;
    Str base_url;
    u32 version, live;
    u32 at;
    u8 flags, kind;
    u8 takes;
    bool has_important, has_custom;
    bool touched;
};

Decls* decls_new(Arena* a, Str base_url, u8 parse_flags);
void decls_add_parsed(Decls* d, Syn* s);
bool decls_add_toks(Decls* d, int prop, const Tok* t, int n, bool important);
bool decls_set_toks(Decls* d, int prop, const Tok* t, int n, bool important);
void decls_finish(Decls* d);
Decls* decls_parse_flags(Str css, Str base, u8 parse_flags);
const Decl* decls_find(const Decls* d, int prop, Atom custom);
bool decls_put_prop(const Decls* d, int prop, Buf* b);

int css_page_box(Str name);

typedef struct Cond Cond;
Cond* cond_parse_media(Str s, Arena* a);
Cond* cond_parse_supports(Str s, Arena* a);
Cond* cond_parse_container(Str s, Arena* a, Atom* name);
Cond* cond_of_table(Arena* a, u32 media);
bool cond_media(const Cond* c, const MediaEnv* env);
bool cond_supports(const Cond* c);
void cond_put(Buf* b, const Cond* c);

typedef struct ContainerInfo {
    f32 w, h;
    bool has_w, has_h, has_scroll, rtl;
    u8 wm;
    ScrollState scroll;
    CalcEnv env;
    struct SubstCtx* sx;
} ContainerInfo;

bool cond_container(const Cond* c, const ContainerInfo* ci);
bool cond_unknown(const Cond* c);

enum { CN_INLINE = 1, CN_BLOCK = 2, CN_STYLE = 4, CN_SCROLL = 8 };

int cond_container_needs(const Cond* c);

struct Rule {
    u8 type;
    bool detached;
    Rule* parent;
    Sheet* sheet;
    VEC(Rule*) kids;
    Str prelude;
    Decls* decls;
    bool has_data;
    Selector* sel;
    bool scope_inner;
    Selector* sel2;
    Cond* cond;
    Atom name;

    struct ContAlt {
        Atom name;
        Cond* cond;
        int needs;
    }* alts;

    int nalts;
    Atom* names;
    int nnames;
    f32* keys;
    int nkeys;
    const u8* key_ranges;
    VEC(struct FeatureValue {
        u8 block;
        Atom name;
        u32* v;
        int n;
    })
    feats;
    Str url;
    int import_index;
    Sheet* import;
    Str media;
    bool has_layer, scoped;
    Str supports;
};

struct Sheet {
    int refs;
    u8 origin;
    bool disabled, quirks;
    bool foreign;
    Arena a;
    Str base_url;
    Str href;
    Str source;
    Rule root;
    Str media_text;
    Cond* media;
    Arena media_arena;
    VEC(Rule*) imports;
    VEC(Rule*) dead;
    VEC(StyleEngine*) engines;
    Rule* owner;

    struct {
        VEC(Atom) prefix;
        VEC(Atom) uri;
        bool has_default;
        Atom default_uri;
    } ns;

    u32 version;
    u32 remade;
    Element* owner_el;
    struct SheetRules* flat;
    u32 indexed;
    struct RuleIndex* index;
};

void rule_head(Rule* r, Buf* b);
void sheet_changed(Sheet* s);
void engine_sheet_changed(StyleEngine* se);
void sheet_rules_unref(struct SheetRules* f);
Sheet* css_ua_sheet(bool quirks);
Sheet* sheet_new(Origin o, bool quirks);
struct CSel;
struct CDecl;
struct CVal;
Selector* sel_of_table(const struct CSel* s, const Sheet* sh, Selector* parent);
void decls_of_table(Decls* d, const struct CDecl* v);

typedef struct PropText {
    struct PropText* next;
    u16 prop;
    Str text;
} PropText;

typedef struct InhData {
    u32 refs;
    Arena a;
    struct InhData* base;
    PropText* texts;
} InhData;

typedef struct VarVal {
    Str text;
    u64 hash;
    bool tainted;
} VarVal;

typedef struct VarEnt {
    Atom name;
    const VarVal* v;
} VarEnt;

typedef struct VarSet {
    u32 refs, n, cap;
    VarEnt* ents;
    struct VarSet* base;
    int depth;
    Arena a;
} VarSet;

void varset_unref(VarSet* s);
bool varset_eq(const VarSet* a, const VarSet* b);
void varset_unify(VarSet* old, VarSet** now);
const VarEnt* varset_find(const VarSet* s, Atom name);

ComputedStyle* style_pool_get(void);
void style_pool_put(ComputedStyle* cs);

typedef struct StylePriv {
    Arena a;
    InhData* inh;
    VarSet* vars;
    ComputedStyle* held;
    PropText* texts;
    u8 bg_len[9], mask_len[8], trans_len[5], anim_len[9];
    f32 kw_size;
    bool fixed_size;
    u16 uses;
    u64 inherits;
    u64 pseudos;
} StylePriv;

enum {
    SU_VIEWPORT         = 1,
    SU_CONTAINER        = 2,
    SU_FONT_METRICS     = 4,
    SU_ROOT_FONT        = 8,
    SU_EXPLICIT_INHERIT = 16,
    SU_ATTR             = 32,
    SU_BLOCKIFIED       = 64,
    SU_SIBLINGS         = 128,
    SU_FROM_PARENT      = 256
};

/**
 * Return the part of a computed style that only src/css knows.
 * @param cs (const ComputedStyle*)
 * @return (StylePriv*)
 */
static inline StylePriv* cs_priv(const ComputedStyle* cs) { return cs->priv; }

typedef struct Winner {
    const Val* v;
    u32 order;
    u16 as;
    const Decls* from;
} Winner;

typedef struct ComputeIn {
    StyleEngine* se;
    Element* el;
    int pseudo;
    const ComputedStyle* parent;
    const ComputedStyle* root;
    const Winner* win;
    const u64* set;
    const Decl* const* customs;
    int ncustoms;
    bool blockify;
} ComputeIn;

#define ANY_PROP (~0ull)

/**
 * Return the bit that stands for a property, and some others, in a set.
 * @param prop (int)
 * @return (u64)
 */
static inline u64 prop_bit(int prop) { return 1ull << (prop % 64); }

ComputedStyle* style_compute(const ComputeIn* in);
const ComputedStyle* style_initial(void);
int style_diff(const ComputedStyle* a, const ComputedStyle* b, bool* inherited_changed, u64* moved);
bool style_same(const ComputedStyle* a, const ComputedStyle* b, bool compared);
void style_changed(const ComputedStyle* a, const ComputedStyle* b,
                   u64 look[(PROP_FIRST_LOGICAL + 63) / 64]);
bool style_put_prop(const ComputedStyle* cs, int prop, const UsedValues* u, Buf* b);
const PropText* style_text_of(const ComputedStyle* cs, int prop);

typedef struct UnitEnv {
    f64 zoom;
    StyleEngine* se;
    Element* el;
    const ComputedStyle *font, *root;
    f32 root_size;
    u16* uses;
    u8 wm;
    bool self;
    bool upright;
} UnitEnv;

CalcEnv unit_env(UnitEnv* u);
bool css_parse_easing(Str s, Arena* a, Timing* out, Str* text);
void transform_matrix(const Transform* t, int n, f32 w, f32 h, f64 m[16]);

typedef struct SubstCtx {
    const VarSet *vars, *parent;
    Element* el;
    StyleEngine* se;
    int depth;
    size_t budget;
    struct VarResolver* resolver;
    const struct AttrUse* attrs;
    bool tainted, looped, no_random;
    u16* uses;
    const CalcEnv* env;
    const ColorCtx* cx;
} SubstCtx;

bool subst_text(SubstCtx* sx, const RawVal* raw, Buf* out);

/**
 * Report whether a token starts a substitution function: var(), env(), attr(), if() and so on.
 * @param t (const Tok*)
 * @return (bool)
 */
static inline bool is_subst(const Tok* t) {
    return t->type == TK_FUNC && (t->kw == KW_var || t->kw == KW_env || t->kw == KW_attr ||
                                  t->kw == KW_if || t->kw == KW_ident || t->kw == KW_inherit);
}

bool raw_syntax_ok(const Tok* t, int n);
bool style_query_prop(SubstCtx* sx, Atom name, const RawVal* want);
int style_query_cmp(SubstCtx* sx, const RawVal* a, const RawVal* b);
struct Cond* cond_parse_if(Str s, Arena* a);
RawVal* raw_new(Arena* a, Str text, const Tok* toks, int n, bool has_var, Str base_url);
RawVal* raw_parse(Arena* a, Str text, Str base_url);
bool css_raw_ok(const Tok* t, int n);
bool css_syntax_ok(Str syntax);
bool css_property_initial_ok(Str syntax, Str initial, Str base_url);
void engine_late_wide(const RawVal* raw, u16 kw);
size_t engine_nlate(void);
VarSet* vars_compute(StyleEngine* se, Element* el, VarSet* parent, const Decl* const* customs,
                     int n, u16* uses, const CalcEnv* env, const ColorCtx* cx);
void vars_cache(bool on);
void vars_cache_clear(StyleEngine* se);
void vars_compute_registered(StyleEngine* se, VarSet** vs, VarSet* parent,
                             const Decl* const* customs, int n, const CalcEnv* env,
                             const ColorCtx* cx);
Atom counter_name(Str s);
i64 val_int(const Val* v);
void put_len(Buf* b, Len l);
void val_put_computed(Buf* b, const Val* v, const CalcEnv* env, const ColorCtx* cx);

typedef struct PropReg {
    Atom name;
    const G* syntax;
    bool universal, inherits;
    const Val* initial;
    const VarVal* initial_text;
    Str syntax_text;
} PropReg;

const PropReg* engine_registered(StyleEngine* se, Atom name);
const PropReg* engine_registered_at(StyleEngine* se, int i);
const MediaEnv* engine_env(StyleEngine* se);
void engine_counts_siblings(StyleEngine* se);
FontSet* engine_fonts(StyleEngine* se);
Document* engine_doc(StyleEngine* se);
bool engine_container_size(StyleEngine* se, Element* e, f32* w, f32* h);
Element* engine_unit_container(StyleEngine* se, Element* e, int needs, bool self);
Element* engine_container_for(StyleEngine* se, Element* e, int axis_needs, Atom name, bool self);
const Val* val_of_len(Arena* a, Len l);
bool style_transform_same(const ComputedStyle* a, const ComputedStyle* b);
int css_alternates(StyleEngine* se, Element* e, const ComputedStyle* cs, const Val* v,
                   FontFeature* f, int cap);
bool css_is_alternate(const FontFeature* f);
bool css_parse_area(PS* p, const Val** out);
bool css_parse_try(PS* p, const Val** out);
const Val* css_area_computed(const Val* v, Arena* a);
#endif
