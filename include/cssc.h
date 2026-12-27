#ifndef CSSC_H
#define CSSC_H
#include "css.h"
#include "css_kw.h"
#include "css_props.h"

typedef enum {
    CV_END,
    CV_KW,
    CV_NUM,
    CV_PCT,
    CV_DIM,
    CV_IDENT,
    CV_STR,
    CV_FN,
    CV_CLOSE,
    CV_COMMA,
    CV_DELIM,
    CV_HEX,
    CV_URL
} CValType;

#define CSSC_UNITS(X)                                                                              \
    X(px) X(em) X(rem) X(ch) X(ex) X(lh) X(vw) X(vh) X(vmin) X(vmax) X(deg) X(turn) X(s) X(ms) X(fr)

enum {

#define X(u) CU_##u,
    CSSC_UNITS(X)
#undef X
        CU_COUNT
};

typedef struct CVal {
    u8 t, unit;
    u16 kw;
    const char* s;
    f64 num;
} CVal;

#define KW(k) {.t = CV_KW, .kw = KW_##k}
#define NUM(x) {.t = CV_NUM, .num = (x)}
#define PCT(x) {.t = CV_PCT, .num = (x)}
#define DIM(x, u) {.t = CV_DIM, .unit = CU_##u, .num = (x)}
#define PX(x) DIM(x, px)
#define EM(x) DIM(x, em)
#define FR(x) DIM(x, fr)
#define IDENT(z) {.t = CV_IDENT, .s = z}
#define STR(z) {.t = CV_STR, .s = z}
#define URL(z) {.t = CV_URL, .s = z}
#define COMMA {.t = CV_COMMA}
#define SLASH {.t = CV_DELIM, .s = "/"}
#define MINUS {.t = CV_DELIM, .s = "-"}
#define PLUS {.t = CV_DELIM, .s = "+"}
#define TIMES {.t = CV_DELIM, .s = "*"}
#define FN(k, ...)                                                                                 \
    {.t = CV_FN, .kw = KW_##k}, __VA_ARGS__, { .t = CV_CLOSE }
#define RGB(hex) {.t = CV_HEX, .num = (hex)}
#define RGBA(r, g, b, a) FN(rgba, NUM(r), COMMA, NUM(g), COMMA, NUM(b), COMMA, NUM(a))
#define LIGHT_DARK(...) FN(light_dark, __VA_ARGS__)

typedef struct CDecl {
    u16 prop;
    bool important;
    const CVal* v;
} CDecl;

#define D(p, ...)                                                                                  \
    {                                                                                              \
        PROP_##p, false, (const CVal[]) { __VA_ARGS__, {0} }                                       \
    }
#define DI(p, ...)                                                                                 \
    {                                                                                              \
        PROP_##p, true, (const CVal[]) { __VA_ARGS__, {0} }                                        \
    }

typedef enum {
    CS_END,
    CS_OR,
    CS_DESC,
    CS_CHILD,
    CS_ADJ,
    CS_SIB,
    CS_ANY,
    CS_TAG,
    CS_TAGS,
    CS_ID,
    CS_CLASS,
    CS_ATTR,
    CS_STATE,
    CS_NTH,
    CS_IS,
    CS_WHERE,
    CS_NOT,
    CS_PE,
    CS_NEST
} CSelType;

#define CSSC_STATES(X)                                                                             \
    X(root, ROOT)                                                                                  \
    X(scope, SCOPE)                                                                                \
    X(empty, EMPTY)                                                                                \
    X(first_child, FIRST_CHILD)                                                                    \
    X(last_child, LAST_CHILD)                                                                      \
    X(only_child, ONLY_CHILD)                                                                      \
    X(first_of_type, FIRST_OF_TYPE)                                                                \
    X(last_of_type, LAST_OF_TYPE)                                                                  \
    X(link, LINK)                                                                                  \
    X(any_link, ANY_LINK)                                                                          \
    X(visited, VISITED)                                                                            \
    X(hover, HOVER)                                                                                \
    X(active, ACTIVE)                                                                              \
    X(focus, FOCUS)                                                                                \
    X(focus_visible, FOCUS_VISIBLE)                                                                \
    X(focus_within, FOCUS_WITHIN)                                                                  \
    X(target, TARGET)                                                                              \
    X(fullscreen, FULLSCREEN)                                                                      \
    X(modal, MODAL)                                                                                \
    X(top_dialog, TOP_DIALOG)                                                                      \
    X(popover_open, POPOVER_OPEN)                                                                  \
    X(autofill, AUTOFILL)                                                                          \
    X(open, OPEN)                                                                                  \
    X(enabled, ENABLED)                                                                            \
    X(disabled, DISABLED)                                                                          \
    X(read_only, READ_ONLY)                                                                        \
    X(placeholder_shown, PLACEHOLDER_SHOWN)                                                        \
    X(checked, CHECKED) X(indeterminate, INDETERMINATE) X(invalid, INVALID) X(required, REQUIRED)
#define CSSC_PSEUDO_ELEMENTS(X)                                                                    \
    X(before, BEFORE)                                                                              \
    X(after, AFTER)                                                                                \
    X(marker, MARKER)                                                                              \
    X(backdrop, BACKDROP)                                                                          \
    X(first_line, FIRST_LINE)                                                                      \
    X(first_letter, FIRST_LETTER)                                                                  \
    X(placeholder, PLACEHOLDER)                                                                    \
    X(selection, SELECTION)                                                                        \
    X(file_selector_button, FILE_BUTTON)                                                           \
    X(details_content, DETAILS_CONTENT)                                                            \
    X(slider_track, SLIDER_TRACK)                                                                  \
    X(slider_thumb, SLIDER_THUMB)                                                                  \
    X(view_transition, VIEW_TRANSITION)                                                            \
    X(view_transition_group, VT_GROUP)                                                             \
    X(view_transition_image_pair, VT_IMAGE_PAIR)                                                   \
    X(view_transition_old, VT_OLD)                                                                 \
    X(view_transition_new, VT_NEW)

enum {

#define X(n, u) CSTATE_##n,
    CSSC_STATES(X)
#undef X
        CSTATE_COUNT
};

enum {

#define X(n, u) CPE_##n,
    CSSC_PSEUDO_ELEMENTS(X)
#undef X
        CPE_COUNT
};
typedef struct CSel CSel;

struct CSel {
    u8 t, sub;
    char flag;
    u8 ns;
    Atom atom;
    const char *name, *val;
    const CSel* list;
    const u16* tags;
    i16 a, b;
};

#define SEL(...)                                                                                   \
    (const CSel[]) { __VA_ARGS__, {0} }
#define OR {.t = CS_OR}
#define DESC {.t = CS_DESC}
#define CHILD {.t = CS_CHILD}
#define ADJ {.t = CS_ADJ}
#define SIB {.t = CS_SIB}
#define ANY {.t = CS_ANY}
#define TAG(x) {.t = CS_TAG, .atom = T_##x}
#define TAGN(z) {.t = CS_TAG, .name = z}
#define NTAG(n, z) {.t = CS_TAG, .ns = n, .name = z}

#define NANY(n) {.t = CS_ANY, .ns = n}
#define TAGS(...) {.t = CS_TAGS, .tags = (const u16[]){__VA_ARGS__, 0}}

#define NTAGS(n, ...) {.t = CS_TAGS, .ns = n, .tags = (const u16[]){__VA_ARGS__, 0}}
#define ID(z) {.t = CS_ID, .name = z}
#define CLASS(z) {.t = CS_CLASS, .name = z}
#define ATTR(x) {.t = CS_ATTR, .atom = A_##x}
#define ATTR_EQ(x, v) {.t = CS_ATTR, .sub = '=', .atom = A_##x, .val = v}
#define ATTR_I(x, v) {.t = CS_ATTR, .sub = '=', .flag = 'i', .atom = A_##x, .val = v}
#define ATTRN(z) {.t = CS_ATTR, .name = z}
#define ATTRN_I(z, v) {.t = CS_ATTR, .sub = '=', .flag = 'i', .name = z, .val = v}
#define IS_(x) {.t = CS_STATE, .sub = CSTATE_##x}
#define NTH_CHILD(p, q) {.t = CS_NTH, .a = p, .b = q}
#define IS(...) {.t = CS_IS, .list = SEL(__VA_ARGS__)}
#define WHERE(...) {.t = CS_WHERE, .list = SEL(__VA_ARGS__)}
#define NOT(...) {.t = CS_NOT, .list = SEL(__VA_ARGS__)}
#define PE(x) {.t = CS_PE, .sub = CPE_##x}

enum { CM_DARK = 1, CM_LIGHT = 2, CM_PRINT = 4, CM_SCREEN = 8, CM_REDUCED_MOTION = 16 };

#define CM_MIN_W(px) ((u32)(px) << 8)
#define CM_MAX_W(px) ((u32)(px) << 20)

typedef struct CRule {
    const CSel* sel;
    const CDecl* decls;
    u32 media;
    u8 ns;
    const char* prefix;
} CRule;

#define R(s, ...)                                                                                  \
    {                                                                                              \
        .sel = s, .decls = (const CDecl[]) { __VA_ARGS__, {0} }                                    \
    }
#define M(m, s, ...)                                                                               \
    {                                                                                              \
        .media = (m), .sel = s, .decls = (const CDecl[]) { __VA_ARGS__, {0} }                      \
    }
#define NAMESPACE(p, n) {.ns = n, .prefix = p}

Sheet* sheet_from_table(const CRule* rules, int n, Origin o);
void sheet_add_table(Sheet* s, const CRule* rules, int n);
bool decls_put(Decls* d, int prop, const CVal* v);

typedef struct CKeyframe {
    f32 at;
    const CDecl* decls;
} CKeyframe;

void sheet_add_keyframes(Sheet* s, Atom name, const CKeyframe* k, int n);
void style_transition_part(StyleEngine* se, const Element* e, const CDecl* d, const CDecl* from);
Sheet* sheet_new_font_face(Str base_url, bool has_data);
ComputedStyle* style_from_table(const CDecl* d);
void style_inline_table(StyleEngine* se, Element* e, const CDecl* d);
#endif
