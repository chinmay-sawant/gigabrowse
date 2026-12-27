#ifndef SVG_INT_H
#define SVG_INT_H
#include "paint.h"
#include "css_props.h"
#include <math.h>

// clang-format off
#define SV_NAMES(X) X(switch_, "switch") X(xml_space, "xml:space") \
 X(fx, "fx") X(fy, "fy") X(fr, "fr") X(spreadMethod, "spreadMethod") X(patternUnits, "patternUnits") X(patternContentUnits, "patternContentUnits") X(patternTransform, "patternTransform") \
 X(clipPathUnits, "clipPathUnits") X(maskUnits, "maskUnits") X(maskContentUnits, "maskContentUnits") X(markerUnits, "markerUnits") X(markerWidth, "markerWidth") X(markerHeight, "markerHeight") \
 X(refX, "refX") X(refY, "refY") X(orient, "orient") X(pathLength, "pathLength") X(dx, "dx") X(dy, "dy") X(rotate, "rotate") X(textLength, "textLength") X(lengthAdjust, "lengthAdjust") \
 X(startOffset, "startOffset") X(side, "side") X(requiredExtensions, "requiredExtensions") X(systemLanguage, "systemLanguage") X(filterUnits, "filterUnits") X(primitiveUnits, "primitiveUnits") \
 X(feBlend, "feBlend") X(feColorMatrix, "feColorMatrix") X(feComponentTransfer, "feComponentTransfer") X(feComposite, "feComposite") X(feConvolveMatrix, "feConvolveMatrix") \
 X(feDiffuseLighting, "feDiffuseLighting") X(feDisplacementMap, "feDisplacementMap") X(feDistantLight, "feDistantLight") X(feDropShadow, "feDropShadow") X(feFlood, "feFlood") \
 X(feFuncA, "feFuncA") X(feFuncB, "feFuncB") X(feFuncG, "feFuncG") X(feFuncR, "feFuncR") X(feGaussianBlur, "feGaussianBlur") X(feImage, "feImage") X(feMerge, "feMerge") \
 X(feMergeNode, "feMergeNode") X(feMorphology, "feMorphology") X(feOffset, "feOffset") X(fePointLight, "fePointLight") X(feSpecularLighting, "feSpecularLighting") X(feSpotLight, "feSpotLight") \
 X(feTile, "feTile") X(feTurbulence, "feTurbulence") X(in, "in") X(in2, "in2") X(result, "result") X(stdDeviation, "stdDeviation") X(edgeMode, "edgeMode") X(mode, "mode") X(values, "values") \
 X(operator, "operator") X(k1, "k1") X(k2, "k2") X(k3, "k3") X(k4, "k4") X(tableValues, "tableValues") X(slope, "slope") X(intercept, "intercept") X(amplitude, "amplitude") X(exponent, "exponent") \
 X(order, "order") X(kernelMatrix, "kernelMatrix") X(divisor, "divisor") X(bias, "bias") X(targetX, "targetX") X(targetY, "targetY") X(preserveAlpha, "preserveAlpha") X(surfaceScale, "surfaceScale") \
 X(diffuseConstant, "diffuseConstant") X(specularConstant, "specularConstant") X(specularExponent, "specularExponent") X(azimuth, "azimuth") X(elevation, "elevation") X(z, "z") \
 X(pointsAtX, "pointsAtX") X(pointsAtY, "pointsAtY") X(pointsAtZ, "pointsAtZ") X(limitingConeAngle, "limitingConeAngle") X(radius, "radius") X(scale, "scale") X(xChannelSelector, "xChannelSelector") \
 X(yChannelSelector, "yChannelSelector") X(baseFrequency, "baseFrequency") X(numOctaves, "numOctaves") X(seed, "seed") X(stitchTiles, "stitchTiles")
// clang-format on

typedef struct SvNames {
#define X(id, s) Atom id;
    SV_NAMES(X)
#undef X
} SvNames;

extern SvNames sv_n;

typedef struct Active {
    const Element* e;
    const struct Active* up;
} Active;
typedef struct SvPaint SvPaint;

struct SvgDoc {
    Document* d;
    StyleEngine* se;
    FontSet* fs;
    Element* root;
    Sheet** sheets;
    int nsheets;
    Rect view;
    bool has_view;
    Str view_par;
    Arena a;
    int lent;
    u64 id;
};

typedef struct Shared {
    Arena a;
    i64 budget, pixels;

    struct InstStyle {
        const Element* e;
        const ComputedStyle* parent;
        ComputedStyle* cs;
    }* inst;

    u32 ninst, inst_cap;
} Shared;

typedef enum { MODE_PAINT, MODE_CLIP } PaintMode;

typedef struct Cx {
    Shared* sh;
    const SvgEnv* env;
    StyleEngine* se;
    FontSet* fs;
    Document* doc;
    Canvas* c;
    Mat base;
    Mat m;
    f32 vw, vh;
    const Active* active;
    int depth;
    bool inst, counted;
    PaintMode mode;
    f32 alpha;
    const struct CtxPaint* ctx;
    const Color* flat;
} Cx;

enum { SV_MAX_DEPTH = 400 };

enum { SV_BOX_FIXED = 16 };

bool cx_init(Cx* cx, Shared* sh, const SvgEnv* env, Element* e);
void shared_free(Shared* sh);
bool sv_spend(Cx* cx);
bool sv_active(const Cx* cx, const Element* e);
const ComputedStyle* sv_style(Cx* cx, Element* e, const ComputedStyle* parent);
Element* sv_ref(Cx* cx, const Element* from, Str url);
Str sv_href(const Element* e);
bool sv_num(const char** p, const char* e, f32* out);
int sv_nums(Str s, f32* out, int max);

enum { AX_X, AX_Y, AX_D };

f32 sv_basis(const Cx* cx, int axis);
bool sv_len(const Cx* cx, const ComputedStyle* cs, Str s, f32 basis, f32* out);
f32 sv_attr_len(const Cx* cx, const ComputedStyle* cs, const Element* e, Atom name, f32 basis,
                f32 dflt);
f32 sv_attr_num(const Element* e, Atom name, f32 dflt);
f32 sv_prop(const Cx* cx, const ComputedStyle* cs, int prop, int axis);
f32 sv_size(const Cx* cx, Len l, int axis, f32 dflt);
bool sv_keyword(const Element* e, Atom name, const char* v);
bool sv_transform_attr(Str s, Mat* out);
bool sv_view_box(Str s, Rect* out);
Mat sv_fit(Rect vb, Str par, f32 w, f32 h, bool* slice);
Mat sv_css_transform(Cx* cx, Element* e, const ComputedStyle* cs);
bool sv_has_transform(const ComputedStyle* cs);
bool sv_shape(const Cx* cx, const Element* e, const ComputedStyle* cs, Path* out);
bool sv_is_shape(const Element* e);
bool sv_conditions(const Element* e);
bool sv_rendered(const Element* e);
Element* sv_switch_pick(Element* e);
bool sv_stroke_of(const Cx* cx, const Element* e, const ComputedStyle* cs, const Path* p,
                  Stroke* s);
bool sv_non_scaling(const ComputedStyle* cs);
void sv_stroke_outline(const Cx* cx, const Element* e, const ComputedStyle* cs, const Path* p,
                       Path* out);

typedef struct Frame {
    Mat m;
    f32 vw, vh;
    Rect clip;
    bool clipped;
} Frame;

bool sv_viewport(const Cx* cx, const Element* e, const ComputedStyle* cs, const Element* use,
                 const ComputedStyle* use_cs, Frame* f);
Element* sv_use_target(Cx* cx, Element* use, const ComputedStyle* cs, Cx* in, Active* slot,
                       const ComputedStyle** tcs, Mat* m);
bool sv_bounds(Cx* cx, Element* e, const ComputedStyle* cs, int parts, Mat m, Rect* acc);
bool sv_bbox(Cx* cx, Element* e, const ComputedStyle* cs, int parts, Rect* out);
void rect_join(Rect* acc, Rect r);
Str sv_css_url(Cx* cx, Str text);
Mat sv_bbox_mat(Rect b);
Mat mat_translate(f32 x, f32 y);
bool mat_ok(Mat m);

void sv_children(Cx* cx, Element* e, const ComputedStyle* cs);
void sv_element(Cx* cx, Element* e, const ComputedStyle* cs);
void sv_concat(Cx* cx, Mat m);
Surface* sv_offscreen(Cx* cx, Rect dev, Canvas** c);
void sv_retarget(Cx* cx, Canvas* c, Mat user_to_px);

void svg_paint_view(Element* svg, const SvgEnv* env, Canvas* c, const Rect* view, Str par);

struct SvPaint {
    Paint p;
    f32 alpha;
    Surface* own;
    Element* vector;
    Mat vm;
    f32 vw, vh;
};

typedef struct CtxPaint {
    Element* e;
    const ComputedStyle* cs;
    Rect bbox;
    Mat m;
    const struct CtxPaint* up;
} CtxPaint;

bool sv_paint_of(Cx* cx, Element* e, const ComputedStyle* cs, bool stroke, const Rect* bbox,
                 Rect area, bool allow_vector, SvPaint* out);
void sv_paint_vector(Cx* cx, const SvPaint* p);
void sv_paint_free(SvPaint* p);

bool sv_clip_simple(Cx* cx, const Element* clip, Rect bbox, Path* out, bool* evenodd);
Element* sv_mask_element(Cx* cx, Element* e, const BgLayer* l);
bool sv_mask_luminance(Cx* cx, const ComputedStyle* cs, int i, Element* mask, bool* linear);
void sv_clip_paint(Cx* cx, Element* clip, Rect bbox);
bool sv_clip_hit(Cx* cx, Element* e, const ComputedStyle* cs, f32 x, f32 y);
Rect sv_ref_box(Cx* cx, Element* e, const ComputedStyle* cs, u8 box);
bool sv_mask_paint(Cx* cx, Element* mask, const ComputedStyle* ms, Rect bbox);
Element* sv_mask_ref(Cx* cx, Element* e, const ComputedStyle* cs, bool* layers);
void sv_mask_layers(Cx* cx, Element* e, const ComputedStyle* cs, Rect bbox, Rect dev);
typedef struct Fx Fx;
Fx* sv_fx_begin(Cx* cx, Element* e, const ComputedStyle* cs, const Rect* box, bool foldable,
                bool css_box);
void sv_fx_end(Cx* cx, Fx* fx);

typedef struct FilterLayer FilterLayer;
FilterLayer* sv_filter_begin(Cx* cx, Element* e, const ComputedStyle* cs, Rect bbox,
                             Rect paint_box);
void sv_filter_end(FilterLayer* f, Cx* outer, Canvas* dst);
bool sv_filter_valid(Cx* cx, Element* e, const ComputedStyle* cs);

void sv_convert(Surface* s, bool to_linear);

typedef struct TextLayout TextLayout;
TextLayout* sv_text(Cx* cx, Element* e, const ComputedStyle* cs);
void sv_text_paint(Cx* cx, TextLayout* t);
void sv_text_bounds(Cx* cx, TextLayout* t, int parts, Mat m, Rect* acc);
Element* sv_text_hit(Cx* cx, TextLayout* t, f32 x, f32 y);
SvgChar* sv_text_chars(Cx* cx, TextLayout* t, const Element* e, int* n);

Surface* sv_image(Cx* cx, const ComputedStyle* cs, Str url, f32 tw, f32 th, f32* w, f32* h);
bool sv_image_size(Cx* cx, const ComputedStyle* cs, Str url, f32* w, f32* h);
void sv_image_paint(Cx* cx, Element* e, const ComputedStyle* cs);
bool sv_image_rect(const Cx* cx, Element* e, const ComputedStyle* cs, Rect* out);

typedef void (*MarkerFn)(void* ud, Cx* cx, Element* marker, const ComputedStyle* mcs,
                         const Frame* f);
void sv_markers(Cx* cx, Element* e, const ComputedStyle* cs, const Path* p, MarkerFn fn, void* ud);
bool sv_has_markers(const Element* e, const ComputedStyle* cs);
#endif
