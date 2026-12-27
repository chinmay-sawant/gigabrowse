#include "forms.h"
#include "geometry.h"
#include <math.h>

typedef struct Refl {
    WebObj o;
    JSValue owner;
    Atom a, alt;
} Refl;

/**
 * Mark the object that a reflecting SVG object belongs to.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void refl_trace(JSTracer* t, void* p) { js_trace(t, ((Refl*)p)->owner); }

/**
 * Create the SVG object of interface id that reflects attribute a of this element, else alt.
 * @param w (WCall*)
 * @param id (WebIfaceId)
 * @param a (Atom)
 * @param alt (Atom)
 * @return (JSValue)
 */
static JSValue refl(WCall* w, WebIfaceId id, Atom a, Atom alt) {
    Refl* r  = web_obj_new(w->w, id, sizeof *r);
    r->owner = w->this_val;
    r->a     = a;
    r->alt   = alt;
    return r->o.self;
}

#define R ((Refl*)w->self)

/**
 * Return the element behind an object, or NULL when there is none or it went with its document.
 * @param owner (JSValue) wrapper of the element, or 0
 * @return (Element*)
 */
static Element* el_of(JSValue owner) { return owner ? (Element*)web_unwrap_node(owner) : NULL; }

/**
 * Set the reflected attribute, if the element is still there.
 * @param r (const Refl*)
 * @param a (Atom) the name, or that of the fallback
 * @param v (Str)
 * @return (void)
 */
static void refl_set(const Refl* r, Atom a, Str v) {
    Element* e = el_of(r->owner);
    if (e)
        el_set(e, a, v);
}

/**
 * Return the reflected attribute value, or that of the fallback attribute if it is missing.
 * @param r (const Refl*)
 * @return (Str)
 */
static Str attr_of(const Refl* r) {
    const Element* e = el_of(r->owner);
    if (!e)
        return (Str){0};
    Str s = el_get(e, r->a);
    return s.p || !r->alt ? s : el_get(e, r->alt);
}

/**
 * Append v with at most six significant digits.
 * @param b (Buf*)
 * @param v (f64)
 * @return (void)
 */
static void put_num(Buf* b, f64 v) {
    char t[40];
    snprintf(t, sizeof t, "%.6g", fabs(v) < 1e-12 ? 0 : v);
    buf_puts(b, str_c(t));
}

/**
 * Return the index of the first character from i on that is not a digit.
 * @param s (Str)
 * @param i (size_t)
 * @return (size_t)
 */
static size_t skip_digits(Str s, size_t i) {
    while (i < s.n && ch_digit((u8)s.p[i]))
        i++;
    return i;
}

/**
 * Return the length of the number that s starts with, 0 if there is none.
 * @param s (Str)
 * @return (size_t)
 */
static size_t number_len(Str s) {
    size_t d = s.n && (s.p[0] == '+' || s.p[0] == '-');
    size_t i = skip_digits(s, d);
    if (i < s.n && s.p[i] == '.')
        i = skip_digits(s, i + 1);
    if (i == d || (i == d + 1 && s.p[d] == '.'))
        return 0;
    if (i < s.n && (s.p[i] == 'e' || s.p[i] == 'E')) {
        size_t e = i + 1;
        if (e < s.n && (s.p[e] == '-' || s.p[e] == '+'))
            e++;
        if (e < s.n && ch_digit((u8)s.p[e]))
            i = skip_digits(s, e);
    }
    return i;
}

/**
 * Take the next number, and the white space and commas before it, off the front of s.
 * @param s (Str*)
 * @param v (f64*)
 * @return (bool) false = there is none
 */
static bool take_num(Str* s, f64* v) {
    while (s->n && (ch_ws((u8)s->p[0]) || s->p[0] == ','))
        *s = str_sub(*s, 1, s->n);
    size_t i = number_len(*s);
    if (!i)
        return false;
    char t[64];
    size_t n = MIN(i, sizeof t - 1);
    memcpy(t, s->p, n);
    t[n] = 0;
    *v   = strtod(t, NULL);
    *s   = str_sub(*s, i, s->n);
    return isfinite(*v);
}

WEB_CLASS(SVGAnimatedString, .trace = refl_trace);

WEB_GET(SVGAnimatedString, baseVal) {
    Str s = attr_of(R);
    return web_str(w->w, s.p ? s : S(""));
}

WEB_SET(SVGAnimatedString, baseVal) {
    const Element* e = el_of(R->owner);
    Str s            = w->a[0].s;
    if (R->a == A_href && !web_trust_attr(w, e, 0, S("href"), w->a[0].trusted, &s))
        return JS_EXCEPTION;
    refl_set(R, e && R->alt && !el_has(e, R->a) && el_has(e, R->alt) ? R->alt : R->a, s);
    return JS_UNDEFINED;
}

WEB_GET(SVGAnimatedString, animVal) {
    Str s = attr_of(R);
    return web_str(w->w, s.p ? s : S(""));
}

WEB_GET(SVGElement, className) { return refl(w, WI_SVGAnimatedString, A_class, 0); }

WEB_GET(SVGURIReference, href) { return refl(w, WI_SVGAnimatedString, A_href, A_xlink_href); }

WEB_GET(SVGAElement, target) { return refl(w, WI_SVGAnimatedString, A_target, 0); }

/**
 * Return the nearest svg ancestor, or NULL; a foreignObject ends the search.
 * @param e (const Element*)
 * @return (Element*)
 */
static Element* owner_svg(const Element* e) {
    for (Node* n = e->n.parent; n && n->type == NODE_ELEMENT && ((Element*)n)->ns == NS_SVG &&
                                !el_is_svg(n, T_foreignObject);
         n = n->parent)
        if (el_is_svg(n, T_svg))
            return (Element*)n;
    return NULL;
}

WEB_GET(SVGElement, ownerSVGElement) {
    Element* s = owner_svg(ELEM);
    return web_wrap_node(w->w, s ? &s->n : NULL);
}

WEB_GET(SVGElement, viewportElement) {
    Element* s = owner_svg(ELEM);
    return web_wrap_node(w->w, s ? &s->n : NULL);
}

WEB_OP(SVGSVGElement, getElementById) {
    for (Node* n = NODE->first; n; n = node_next(n, NODE))
        if (n->type == NODE_ELEMENT && w->a[0].s.n && str_eq(el_get((Element*)n, A_id), w->a[0].s))
            return web_wrap_node(w->w, n);
    return JS_NULL;
}

/**
 * What paint needs to know. false: e is not rendered.
 * @param e (Element*)
 * @param env (SvgEnv*)
 * @return (bool)
 */
static bool env_of(Element* e, SvgEnv* env) {
    Web* w = web_of_node(&e->n);
    if (!web_page_ready(w, &e->n))
        return false;
    *env          = (SvgEnv){.se = page_style(w->page), .fs = page_fonts(w->page)};
    Element *root = e, *up;
    while ((up = owner_svg(root)))
        root = up;
    if (!el_is_svg(&root->n, T_svg))
        return true;
    if (!root->n.box)
        return false;
    Rect r;
    if (web_client_rect(w, root, &r)) {
        Rect in       = box_content_rect(root->n.box);
        env->viewport = (Rect){r.x + in.x, r.y + in.y, in.w, in.h};
    }
    return true;
}

/**
 * Get the bounding client rect, stroke included, of an element inside an <svg>, which has no box.
 * @param e (Element*)
 * @param out (Rect*)
 * @return (bool)
 */
bool web_svg_rect(Element* e, Rect* out) {
    SvgEnv env;
    Rect r;
    Mat to_view;
    if (!env_of(e, &env) || !svg_bbox(e, &env, SVG_BOX_FILL | SVG_BOX_STROKE, &r) ||
        !svg_ctm(e, &env, true, &to_view))
        return false;
    *out = mat_rect(to_view, r);
    return true;
}

/**
 * Get the rect in the viewport of the characters from `from` to `to` of a text in an SVG <text>.
 * @param t (Text*)
 * @param from (u32)
 * @param to (u32)
 * @param out (Rect*)
 * @return (bool)
 */
bool web_svg_text_rect(Text* t, u32 from, u32 to, Rect* out) {
    Element* e = is_el(t->n.parent) ? (Element*)t->n.parent : NULL;
    if (!e || e->ns != NS_SVG)
        return false;
    if (!from && to >= t->data.n)
        return web_svg_rect(e, out);
    SvgEnv env;
    Mat to_view;
    int n           = 0;
    SvgChar* chars  = env_of(e, &env) ? svg_text_chars(e, &env, &n) : NULL;
    const bool good = chars && from < MIN(to, (u32)n) && svg_ctm(e, &env, true, &to_view);
    if (good) {
        Rect all = chars[from].extent;
        for (u32 i = from + 1; i < MIN(to, (u32)n); i++)
            all = rect_union(all, chars[i].extent);
        *out = mat_rect(to_view, all);
    }
    free(chars);
    return good;
}

WEB_OP(SVGGraphicsElement, getBBox) {
    const WVal* o = w->a[0].dict;
    int parts     = (o[WD_SVGBoundingBoxOptions_fill].b ? SVG_BOX_FILL : 0) |
                (o[WD_SVGBoundingBoxOptions_stroke].b ? SVG_BOX_STROKE : 0) |
                (o[WD_SVGBoundingBoxOptions_markers].b ? SVG_BOX_MARKERS : 0) |
                (o[WD_SVGBoundingBoxOptions_clipped].b ? SVG_BOX_CLIPPED : 0);
    SvgEnv env;
    Rect r = {0};
    if (!env_of(ELEM, &env) || !svg_bbox(ELEM, &env, parts, &r))
        r = (Rect){0};
    return web_rect_js(w->w, (f64)r.x, (f64)r.y, (f64)r.w, (f64)r.h);
}

/**
 * Implement getCTM() and getScreenCTM(): null for an element that is not rendered.
 * @param w (WCall*)
 * @param screen (bool)
 * @return (JSValue)
 */
static JSValue ctm(WCall* w, bool screen) {
    SvgEnv env;
    Mat m;
    return env_of(ELEM, &env) && svg_ctm(ELEM, &env, screen, &m) ? web_matrix_js(w->w, m) : JS_NULL;
}

WEB_OP(SVGGraphicsElement, getCTM) { return ctm(w, false); }

WEB_OP(SVGGraphicsElement, getScreenCTM) { return ctm(w, true); }

/**
 * A path has a length without being rendered. No engine for styles is in the answer when the window
 * has no page any more: then there are no shapes.
 * @param w (WCall*)
 * @param e (Element*)
 * @return (SvgEnv)
 */
static SvgEnv any_env(WCall* w, Element* e) {
    SvgEnv env;
    if (!env_of(e, &env))
        env = (SvgEnv){.se = w->w->page ? page_style(w->w->page) : NULL,
                       .fs = w->w->page ? page_fonts(w->w->page) : NULL};
    return env;
}

/**
 * Read the d attribute of a path that has no computed style; false for any other element.
 * @param e (Element*)
 * @param p (Path*)
 * @return (bool)
 */
static bool loose_path(Element* e, Path* p) {
    return !e->style && el_is_svg(&e->n, T_path) && (path_svg(p, el_get(e, A_d)), true);
}

WEB_OP(SVGGeometryElement, getTotalLength) {
    SvgEnv env = any_env(w, ELEM);
    Path own   = {0};
    f32 l = loose_path(ELEM, &own) ? path_length(&own) : env.se ? svg_total_length(ELEM, &env) : 0;
    path_free(&own);
    return js_number((f64)l);
}

WEB_OP(SVGGeometryElement, getPointAtLength) {
    SvgEnv env = any_env(w, ELEM);
    Point p;
    Path own = {0};
    bool ok  = loose_path(ELEM, &own) ? path_point_at(&own, MAX((f32)w->a[0].d, 0), &p, NULL)
                                      : env.se && svg_point_at(ELEM, &env, (f32)w->a[0].d, &p);
    path_free(&own);
    if (!ok)
        return web_fail(w, "InvalidStateError", "The element's path is empty.");
    return web_point_js(w->w, (f64)p.x, (f64)p.y);
}

WEB_OP(SVGGeometryElement, isPointInFill) {
    SvgEnv env    = any_env(w, ELEM);
    const WVal* p = w->a[0].dict;
    return js_bool(env.se && svg_in_fill(ELEM, &env, (f32)p[WD_DOMPointInit_x].d,
                                         (f32)p[WD_DOMPointInit_y].d));
}

WEB_OP(SVGGeometryElement, isPointInStroke) {
    SvgEnv env    = any_env(w, ELEM);
    const WVal* p = w->a[0].dict;
    return js_bool(env.se && svg_in_stroke(ELEM, &env, (f32)p[WD_DOMPointInit_x].d,
                                           (f32)p[WD_DOMPointInit_y].d));
}

WEB_OP(SVGSVGElement, createSVGPoint) { return web_point_js(w->w, 0, 0); }

WEB_OP(SVGSVGElement, createSVGRect) { return web_rect_js(w->w, 0, 0, 0, 0); }

WEB_OP(SVGSVGElement, createSVGMatrix) { return web_matrix_js(w->w, (Mat){1, 0, 0, 1, 0, 0}); }

WEB_OP(SVGSVGElement, suspendRedraw) { return js_int(1); }

WEB_OP(SVGSVGElement, unsuspendRedraw) { return JS_UNDEFINED; }

WEB_OP(SVGSVGElement, unsuspendRedrawAll) { return JS_UNDEFINED; }

WEB_OP(SVGSVGElement, forceRedraw) { return JS_UNDEFINED; }

/**
 * Return the laid out characters of this text element in *n; the caller frees them.
 * @param w (WCall*)
 * @param n (int*)
 * @return (SvgChar*)
 */
static SvgChar* chars_of(WCall* w, int* n) {
    SvgEnv env;
    *n = 0;
    return env_of(ELEM, &env) ? svg_text_chars(ELEM, &env, n) : NULL;
}

/**
 * Throw IndexSizeError for character i of n.
 * @param w (WCall*)
 * @param i (u32)
 * @param n (int)
 * @return (JSValue)
 */
static JSValue bad_index(WCall* w, u32 i, int n) {
    return web_fail(w, "IndexSizeError",
                    "The charnum provided (%u) is greater than the maximum bound (%d).", i, n);
}

WEB_OP(SVGTextContentElement, getNumberOfChars) {
    int n;
    free(chars_of(w, &n));
    return js_int(n);
}

WEB_OP(SVGTextContentElement, getComputedTextLength) {
    int n;
    SvgChar* c = chars_of(w, &n);
    f64 l      = 0;
    for (int i = 0; i < n; i++)
        l += (f64)c[i].advance;
    free(c);
    return js_number(l);
}

WEB_OP(SVGTextContentElement, getSubStringLength) {
    int n;
    SvgChar* c = chars_of(w, &n);
    u32 from = w->a[0].u, count = w->a[1].u;
    f64 l = 0;
    if (from < (u32)n)
        for (u32 i = from; i < (u32)n && i - from < count; i++)
            l += (f64)c[i].advance;
    free(c);
    return from >= (u32)n ? bad_index(w, from, n) : js_number(l);
}

/**
 * Answer for the character in argument 0: 0 start point, 1 end point, 2 extent, 3 rotation.
 * @param w (WCall*)
 * @param what (int)
 * @return (JSValue)
 */
static JSValue one_char(WCall* w, int what) {
    int n;
    SvgChar *all = chars_of(w, &n), c = {0};
    bool ok = w->a[0].u < (u32)n;
    if (ok)
        c = all[w->a[0].u];
    free(all);
    if (!ok)
        return bad_index(w, w->a[0].u, n);
    return what == 0   ? web_point_js(w->w, (f64)c.start.x, (f64)c.start.y)
           : what == 1 ? web_point_js(w->w, (f64)c.end.x, (f64)c.end.y)
           : what == 2 ? web_rect_js(w->w, (f64)c.extent.x, (f64)c.extent.y, (f64)c.extent.w,
                                     (f64)c.extent.h)
                       : js_number((f64)c.rotate);
}

WEB_OP(SVGTextContentElement, getStartPositionOfChar) { return one_char(w, 0); }

WEB_OP(SVGTextContentElement, getEndPositionOfChar) { return one_char(w, 1); }

WEB_OP(SVGTextContentElement, getExtentOfChar) { return one_char(w, 2); }

WEB_OP(SVGTextContentElement, getRotationOfChar) { return one_char(w, 3); }

enum { L_UNKNOWN, L_NUMBER, L_PERCENT, L_EM, L_EX, L_PX, L_CM, L_MM, L_IN, L_PT, L_PC };

static const char* const len_units[] = {"",   "",   "%",  "em", "ex", "px",
                                        "cm", "mm", "in", "pt", "pc"};

typedef struct SLen {
    WebObj o;
    JSValue owner;
    Atom a;
    bool ro;
    f64 v;
    u8 unit;
} SLen;

/**
 * Mark the object that an SVGLength belongs to.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void len_trace(JSTracer* t, void* p) { js_trace(t, ((SLen*)p)->owner); }

WEB_CLASS(SVGLength, .trace = len_trace);
#define L ((SLen*)w->self)

/**
 * Parse a number with an optional SVG unit; false if s is not a length.
 * @param s (Str)
 * @param v (f64*)
 * @param unit (u8*)
 * @return (bool)
 */
static bool len_parse(Str s, f64* v, u8* unit) {
    s = str_trim(s);
    if (!take_num(&s, v))
        return false;
    if (!s.n) {
        *unit = L_NUMBER;
        return true;
    }
    for (int i = L_PERCENT; i <= L_PC; i++)
        if (str_ieq(s, str_c(len_units[i]))) {
            *unit = (u8)i;
            return true;
        }
    return false;
}

/**
 * Read the length from its attribute; an invalid one is 0, or 100% for the size of an svg.
 * @param l (SLen*)
 * @return (void)
 */
static void len_load(SLen* l) {
    const Element* e = el_of(l->owner);
    if (!e)
        return;
    if (len_parse(el_get(e, l->a), &l->v, &l->unit))
        return;
    l->v    = 0;
    l->unit = L_NUMBER;
    if (el_is_svg(&e->n, T_svg) && (l->a == A_width || l->a == A_height)) {
        l->v    = 100;
        l->unit = L_PERCENT;
    }
}

/**
 * Write the length back to its attribute, if it reflects one.
 * @param l (SLen*)
 * @return (void)
 */
static void len_store(SLen* l) {
    Element* e = el_of(l->owner);
    if (!e)
        return;
    Buf b = {0};
    put_num(&b, l->v);
    buf_puts(&b, str_c(len_units[l->unit]));
    el_set(e, l->a, buf_str(&b));
    buf_free(&b);
}

/**
 * Read the viewBox of e into v; false if it is missing or invalid.
 * @param e (const Element*)
 * @param v (f64[4])
 * @return (bool)
 */
static bool view_box(const Element* e, f64 v[4]) {
    Str s = el_get(e, ATOM("viewBox"));
    for (int i = 0; i < 4; i++)
        if (!take_num(&s, &v[i]))
            return false;
    return v[2] >= 0 && v[3] >= 0;
}

/**
 * The size percentages refer to: of the viewport around e, across, down or the mean of both.
 * @param l (const SLen*)
 * @return (f64)
 */
static f64 percent_of(const SLen* l) {
    Element* e = el_of(l->owner);
    if (!e)
        return 0;
    Element* s = owner_svg(e);
    f64 b[4]   = {0}, vw, vh;
    f32 cw = 0, ch = 0;
    Str n  = atom_str(l->a);
    char c = n.n ? n.p[n.n - 1] : 0;
    if (s && view_box(s, b)) {
        vw = b[2];
        vh = b[3];
    } else {
        web_content_size(web_of_node(&e->n), s ? s : e, &cw, &ch);
        vw = (f64)cw;
        vh = (f64)ch;
    }
    bool down   = l->a == A_height || c == 'y' || c == 'Y' || (n.n == 2 && n.p[0] == 'y'),
         across = l->a == A_width || c == 'x' || c == 'X' || (n.n == 2 && n.p[0] == 'x');
    return down ? vh : across ? vw : sqrt((vw * vw + vh * vh) / 2);
}

/**
 * Return the user units (px) in one unit of the length.
 * @param l (const SLen*)
 * @param unit (int)
 * @return (f64)
 */
static f64 unit_px(const SLen* l, int unit) {
    const Element* e        = el_of(l->owner);
    const ComputedStyle* cs = e ? e->style : NULL;
    f64 em                  = cs ? (f64)cs->font_size : 16;
    switch (unit) {
    case L_PERCENT:
        return percent_of(l) / 100;
    case L_EM:
        return em;
    case L_EX:
        return em / 2;
    case L_CM:
        return 96 / 2.54;
    case L_MM:
        return 96 / 25.4;
    case L_IN:
        return 96;
    case L_PT:
        return 96.0 / 72;
    case L_PC:
        return 16;
    default:
        return 1;
    }
}

/**
 * Throw NoModificationAllowedError.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue read_only(WCall* w) {
    return web_fail(w, "NoModificationAllowedError", "The attribute is read-only.");
}

WEB_GET(SVGLength, unitType) {
    len_load(L);
    return js_int(L->unit);
}

WEB_GET(SVGLength, value) {
    len_load(L);
    return js_number((f64)(f32)(L->v * unit_px(L, L->unit)));
}

WEB_SET(SVGLength, value) {
    if (L->ro)
        return read_only(w);
    len_load(L);
    f64 k = unit_px(L, L->unit);
    if (k == 0) {
        L->unit = L_NUMBER;
        k       = 1;
    }
    L->v = w->a[0].d / k;
    len_store(L);
    return JS_UNDEFINED;
}

WEB_GET(SVGLength, valueInSpecifiedUnits) {
    len_load(L);
    return js_number((f64)(f32)L->v);
}

WEB_SET(SVGLength, valueInSpecifiedUnits) {
    if (L->ro)
        return read_only(w);
    len_load(L);
    L->v = w->a[0].d;
    len_store(L);
    return JS_UNDEFINED;
}

WEB_GET(SVGLength, valueAsString) {
    len_load(L);
    Buf b = {0};
    put_num(&b, L->v);
    buf_puts(&b, str_c(len_units[L->unit]));
    JSValue v = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return v;
}

WEB_SET(SVGLength, valueAsString) {
    f64 v;
    u8 u;
    if (L->ro)
        return read_only(w);
    if (!len_parse(w->a[0].s, &v, &u))
        return web_fail(w, "SyntaxError", "The value provided ('" STR_FMT "') is invalid.",
                        STR_ARG(w->a[0].s));
    L->v    = v;
    L->unit = u;
    len_store(L);
    return JS_UNDEFINED;
}

WEB_OP(SVGLength, newValueSpecifiedUnits) {
    if (L->ro)
        return read_only(w);
    if (w->a[0].u < L_NUMBER || w->a[0].u > L_PC)
        return web_fail(w, "NotSupportedError",
                        "Cannot set value with unknown or invalid units (%u).", w->a[0].u);
    L->unit = (u8)w->a[0].u;
    L->v    = w->a[1].d;
    len_store(L);
    return JS_UNDEFINED;
}

WEB_OP(SVGLength, convertToSpecifiedUnits) {
    if (L->ro)
        return read_only(w);
    if (w->a[0].u < L_NUMBER || w->a[0].u > L_PC)
        return web_fail(w, "NotSupportedError", "Cannot convert to unknown or invalid units (%u).",
                        w->a[0].u);
    len_load(L);
    f64 k = unit_px(L, (int)w->a[0].u);
    if (k == 0)
        return web_fail(w, "NotSupportedError", "The length has no reference for this unit.");
    L->v    = L->v * unit_px(L, L->unit) / k;
    L->unit = (u8)w->a[0].u;
    len_store(L);
    return JS_UNDEFINED;
}

WEB_OP(SVGSVGElement, createSVGLength) {
    SLen* l = web_obj_new(w->w, WI_SVGLength, sizeof *l);
    l->unit = L_NUMBER;
    return l->o.self;
}

WEB_CLASS(SVGAnimatedLength, .trace = refl_trace);

/**
 * Create the baseVal or animVal (ro) SVGLength of this SVGAnimatedLength.
 * @param w (WCall*)
 * @param ro (bool)
 * @return (JSValue)
 */
static JSValue len_js(WCall* w, bool ro) {
    SLen* l  = web_obj_new(w->w, WI_SVGLength, sizeof *l);
    l->owner = R->owner;
    l->a     = R->a;
    l->ro    = ro;
    return l->o.self;
}

WEB_GET(SVGAnimatedLength, baseVal) { return len_js(w, false); }

WEB_GET(SVGAnimatedLength, animVal) { return len_js(w, true); }

#define LEN(I, m)                                                                                  \
    WEB_GET(I, m) { return refl(w, WI_SVGAnimatedLength, ATOM(#m), 0); }
LEN(SVGSVGElement, x)
LEN(SVGSVGElement, y)
LEN(SVGSVGElement, width)
LEN(SVGSVGElement, height)
LEN(SVGUseElement, x)
LEN(SVGUseElement, y)
LEN(SVGUseElement, width)
LEN(SVGUseElement, height)
LEN(SVGRectElement, x)
LEN(SVGRectElement, y)
LEN(SVGRectElement, width)
LEN(SVGRectElement, height)
LEN(SVGRectElement, rx)
LEN(SVGRectElement, ry)
LEN(SVGCircleElement, cx)
LEN(SVGCircleElement, cy)
LEN(SVGCircleElement, r)
LEN(SVGEllipseElement, cx)
LEN(SVGEllipseElement, cy)
LEN(SVGEllipseElement, rx)
LEN(SVGEllipseElement, ry)
LEN(SVGLineElement, x1)
LEN(SVGLineElement, y1)
LEN(SVGLineElement, x2)
LEN(SVGLineElement, y2)
LEN(SVGImageElement, x)
LEN(SVGImageElement, y)
LEN(SVGImageElement, width)
LEN(SVGImageElement, height)
LEN(SVGForeignObjectElement, x)
LEN(SVGForeignObjectElement, y)
LEN(SVGForeignObjectElement, width)
LEN(SVGForeignObjectElement, height)

WEB_CLASS(SVGAnimatedNumber, .trace = refl_trace);

/**
 * Return the reflected number, a percentage as a fraction and 0 if missing.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue number_of(WCall* w) {
    Str s   = attr_of(R);
    f64 v   = 0;
    bool pc = s.n && take_num(&s, &v) && s.n && s.p[0] == '%';
    return js_number((f64)(f32)(pc ? v / 100 : v));
}

WEB_GET(SVGAnimatedNumber, baseVal) { return number_of(w); }

WEB_GET(SVGAnimatedNumber, animVal) { return number_of(w); }

WEB_SET(SVGAnimatedNumber, baseVal) {
    Buf b = {0};
    put_num(&b, w->a[0].d);
    refl_set(R, R->a, buf_str(&b));
    buf_free(&b);
    return JS_UNDEFINED;
}

WEB_GET(SVGGeometryElement, pathLength) {
    return refl(w, WI_SVGAnimatedNumber, ATOM("pathLength"), 0);
}

WEB_GET(SVGStopElement, offset) { return refl(w, WI_SVGAnimatedNumber, ATOM("offset"), 0); }

WEB_CLASS(SVGAnimatedRect, .trace = refl_trace);

/**
 * Write a rectangle changed by script back to the viewBox attribute.
 * @param g (GeoObj*)
 * @return (void)
 */
static void view_box_changed(GeoObj* g) {
    Refl* r = web_unwrap(g->owner, WI_SVGAnimatedRect);
    Buf b   = {0};
    for (int i = 0; i < 4; i++) {
        if (i)
            buf_putc(&b, ' ');
        put_num(&b, g->v[i]);
    }
    if (r)
        refl_set(r, r->a, buf_str(&b));
    buf_free(&b);
}

/**
 * Return baseVal or animVal (ro) of the viewBox as a DOMRect, null if it is invalid.
 * @param w (WCall*)
 * @param ro (bool)
 * @return (JSValue)
 */
static JSValue box_js(WCall* w, bool ro) {
    f64 v[4]         = {0};
    const Element* e = el_of(R->owner);
    if (!e || !el_has(e, R->a) || !view_box(e, v))
        return JS_NULL;
    GeoObj* g  = web_geo_new(w->w, WI_DOMRect, v);
    g->owner   = R->o.self;
    g->frozen  = ro;
    g->changed = view_box_changed;
    return g->o.self;
}

WEB_GET(SVGAnimatedRect, baseVal) { return box_js(w, false); }

WEB_GET(SVGAnimatedRect, animVal) { return box_js(w, true); }

WEB_GET(SVGFitToViewBox, viewBox) { return refl(w, WI_SVGAnimatedRect, ATOM("viewBox"), 0); }

enum { ST_UNKNOWN, ST_MATRIX, ST_TRANSLATE, ST_SCALE, ST_ROTATE, ST_SKEWX, ST_SKEWY };

static const char* const tf_names[] = {"",       "matrix", "translate", "scale",
                                       "rotate", "skewX",  "skewY"};

typedef struct Tf {
    u8 type;
    f64 a[6];
    int n;
} Tf;

typedef struct TfList {
    VEC(Tf) v;
} TfList;

/**
 * Parse an SVG transform list into out; false on the first mistake.
 * @param s (Str)
 * @param out (TfList*)
 * @return (bool)
 */
static bool tf_parse(Str s, TfList* out) {
    for (;;) {
        while (s.n && (ch_ws((u8)s.p[0]) || s.p[0] == ','))
            s = str_sub(s, 1, s.n);
        if (!s.n)
            return true;
        ptrdiff_t k = str_find_ch(s, '(');
        Tf t        = {0};
        for (int i = ST_MATRIX; k > 0 && i <= ST_SKEWY; i++)
            if (str_eq(str_trim(str_sub(s, 0, (size_t)k)), str_c(tf_names[i])))
                t.type = (u8)i;
        if (!t.type)
            return false;
        s = str_sub(s, (size_t)k + 1, s.n);
        while (t.n < 6 && take_num(&s, &t.a[t.n]))
            t.n++;
        while (s.n && ch_ws((u8)s.p[0]))
            s = str_sub(s, 1, s.n);
        if (!s.n || s.p[0] != ')')
            return false;
        s = str_sub(s, 1, s.n);
        if (!(t.type == ST_MATRIX   ? t.n == 6
              : t.type <= ST_SCALE  ? t.n == 1 || t.n == 2
              : t.type == ST_ROTATE ? t.n == 1 || t.n == 3
                                    : t.n == 1))
            return false;
        vec_push(&out->v, t);
    }
}

/**
 * Return the matrix of one transform.
 * @param t (const Tf*)
 * @return (Mat)
 */
static Mat tf_mat(const Tf* t) {
    f64 r = t->a[0] * M_PI / 180, c = cos(r), s = sin(r);
    switch (t->type) {
    case ST_MATRIX:
        return (Mat){(f32)t->a[0], (f32)t->a[1], (f32)t->a[2],
                     (f32)t->a[3], (f32)t->a[4], (f32)t->a[5]};
    case ST_TRANSLATE:
        return (Mat){1, 0, 0, 1, (f32)t->a[0], (f32)(t->n > 1 ? t->a[1] : 0)};
    case ST_SCALE:
        return (Mat){(f32)t->a[0], 0, 0, (f32)(t->n > 1 ? t->a[1] : t->a[0]), 0, 0};
    case ST_ROTATE: {
        f64 x = t->n > 1 ? t->a[1] : 0, y = t->n > 1 ? t->a[2] : 0;
        return (Mat){
            (f32)c, (f32)s, (f32)-s, (f32)c, (f32)(x - c * x + s * y), (f32)(y - s * x - c * y)};
    }
    case ST_SKEWX:
        return (Mat){1, 0, (f32)tan(r), 1, 0, 0};
    case ST_SKEWY:
        return (Mat){1, (f32)tan(r), 0, 1, 0, 0};
    default:
        return (Mat){1, 0, 0, 1, 0, 0};
    }
}

/**
 * Parse the transform attribute, empty if it has a mistake; the caller frees the list.
 * @param r (const Refl*)
 * @return (TfList)
 */
static TfList tf_load(const Refl* r) {
    TfList l = {0};
    if (!tf_parse(attr_of(r), &l))
        l.v.n = 0;
    return l;
}

/**
 * Write a transform list back to its attribute.
 * @param r (const Refl*)
 * @param l (const TfList*)
 * @return (void)
 */
static void tf_store(const Refl* r, const TfList* l) {
    Buf b = {0};
    for (size_t i = 0; i < l->v.n; i++) {
        const Tf* t = &l->v.p[i];
        buf_printf(&b, "%s%s(", i ? " " : "", tf_names[t->type]);
        for (int k = 0; k < t->n; k++) {
            if (k)
                buf_puts(&b, S(", "));
            put_num(&b, t->a[k]);
        }
        buf_putc(&b, ')');
    }
    refl_set(r, r->a, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
}

typedef struct TfObj {
    WebObj o;
    JSValue list;
    u32 at;
    Tf t;
} TfObj;

/**
 * Mark the list that an SVGTransform belongs to.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void tfobj_trace(JSTracer* t, void* p) { js_trace(t, ((TfObj*)p)->list); }

WEB_CLASS(SVGTransform, .trace = tfobj_trace);
#define T ((TfObj*)w->self)

/**
 * Create the SVGTransform for item at of list; list 0 makes a free one.
 * @param w (Web*)
 * @param t (const Tf*)
 * @param list (JSValue)
 * @param at (u32)
 * @return (JSValue)
 */
static JSValue tf_js(Web* w, const Tf* t, JSValue list, u32 at) {
    TfObj* o = web_obj_new(w, WI_SVGTransform, sizeof *o);
    o->t     = *t;
    o->list  = list;
    o->at    = at;
    return o->o.self;
}

/**
 * Set this SVGTransform to t and write it back to the list that it belongs to.
 * @param w (WCall*)
 * @param t (Tf)
 * @return (JSValue)
 */
static JSValue tf_changed(WCall* w, Tf t) {
    T->t    = t;
    Refl* r = T->list ? web_unwrap(T->list, WI_SVGTransformList) : NULL;
    if (!r)
        return JS_UNDEFINED;
    TfList l = tf_load(r);
    if (T->at < l.v.n) {
        l.v.p[T->at] = t;
        tf_store(r, &l);
    }
    vec_free(&l.v);
    return JS_UNDEFINED;
}

/**
 * Return the transform of type matrix for m.
 * @param m (Mat)
 * @return (Tf)
 */
static Tf tf_of_mat(Mat m) {
    return (Tf){ST_MATRIX, {(f64)m.a, (f64)m.b, (f64)m.c, (f64)m.d, (f64)m.e, (f64)m.f}, 6};
}

/**
 * Return the matrix transform of a DOMMatrix2DInit; m11 and the like win over a to f.
 * @param d (const WVal*)
 * @return (Tf)
 */
static Tf tf_of_dict(const WVal* d) {
    static const u8 k[6][2] = {{WD_DOMMatrix2DInit_m11, WD_DOMMatrix2DInit_a},
                               {WD_DOMMatrix2DInit_m12, WD_DOMMatrix2DInit_b},
                               {WD_DOMMatrix2DInit_m21, WD_DOMMatrix2DInit_c},
                               {WD_DOMMatrix2DInit_m22, WD_DOMMatrix2DInit_d},
                               {WD_DOMMatrix2DInit_m41, WD_DOMMatrix2DInit_e},
                               {WD_DOMMatrix2DInit_m42, WD_DOMMatrix2DInit_f}};
    Tf t                    = {ST_MATRIX, {1, 0, 0, 1, 0, 0}, 6};
    for (int i = 0; i < 6; i++)
        if (d[k[i][0]].has)
            t.a[i] = d[k[i][0]].d;
        else if (d[k[i][1]].has)
            t.a[i] = d[k[i][1]].d;
    return t;
}

WEB_GET(SVGTransform, type) { return js_int(T->t.type); }

WEB_GET(SVGTransform, angle) { return js_number(T->t.type >= ST_ROTATE ? T->t.a[0] : 0); }

WEB_GET(SVGTransform, matrix) { return web_matrix_js(w->w, tf_mat(&T->t)); }

WEB_OP(SVGTransform, setMatrix) { return tf_changed(w, tf_of_dict(w->a[0].dict)); }

WEB_OP(SVGTransform, setTranslate) {
    return tf_changed(w, (Tf){ST_TRANSLATE, {w->a[0].d, w->a[1].d}, 2});
}

WEB_OP(SVGTransform, setScale) { return tf_changed(w, (Tf){ST_SCALE, {w->a[0].d, w->a[1].d}, 2}); }

WEB_OP(SVGTransform, setRotate) {
    return tf_changed(w, (Tf){ST_ROTATE,
                              {w->a[0].d, w->a[1].d, w->a[2].d},
                              w->a[1].d != 0 || w->a[2].d != 0 ? 3 : 1});
}

WEB_OP(SVGTransform, setSkewX) { return tf_changed(w, (Tf){ST_SKEWX, {w->a[0].d}, 1}); }

WEB_OP(SVGTransform, setSkewY) { return tf_changed(w, (Tf){ST_SKEWY, {w->a[0].d}, 1}); }

WEB_OP(SVGSVGElement, createSVGTransform) {
    return tf_js(w->w, &(Tf){ST_MATRIX, {1, 0, 0, 1, 0, 0}, 6}, 0, 0);
}

WEB_OP(SVGSVGElement, createSVGTransformFromMatrix) {
    Tf t = tf_of_dict(w->a[0].dict);
    return tf_js(w->w, &t, 0, 0);
}

/**
 * A list is a Refl of its attribute; alt = 1: read-only (animVal).
 * @param w (Web*)
 * @param self (void*)
 * @return (u32)
 */
static u32 tfl_length(Web* w, void* self) {
    TfList l = tf_load(self);
    u32 n    = (u32)l.v.n;
    vec_free(&l.v);
    return n;
}

/**
 * Indexed getter of SVGTransformList: JS_EMPTY past the end.
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue tfl_item(Web* w, void* self, u32 i) {
    TfList l  = tf_load(self);
    JSValue v = i < l.v.n ? tf_js(w, &l.v.p[i], ((WebObj*)self)->self, i) : JS_EMPTY;
    vec_free(&l.v);
    return v;
}

static const WebLegacy tfl_legacy = {.length = tfl_length, .item = tfl_item};
WEB_CLASS(SVGTransformList, .trace = refl_trace, .legacy = &tfl_legacy);
WEB_CLASS(SVGAnimatedTransformList, .trace = refl_trace);

/**
 * Create the baseVal or animVal (ro) list of this SVGAnimatedTransformList.
 * @param w (WCall*)
 * @param ro (bool)
 * @return (JSValue)
 */
static JSValue tfl_js(WCall* w, bool ro) {
    Refl* r  = web_obj_new(w->w, WI_SVGTransformList, sizeof *r);
    r->owner = R->owner;
    r->a     = R->a;
    r->alt   = ro;
    return r->o.self;
}

WEB_GET(SVGAnimatedTransformList, baseVal) { return tfl_js(w, false); }

WEB_GET(SVGAnimatedTransformList, animVal) { return tfl_js(w, true); }

WEB_GET(SVGGraphicsElement, transform) {
    return refl(w, WI_SVGAnimatedTransformList, ATOM("transform"), 0);
}

WEB_GET(SVGGradientElement, gradientTransform) {
    return refl(w, WI_SVGAnimatedTransformList, ATOM("gradientTransform"), 0);
}

WEB_GET(SVGPatternElement, patternTransform) {
    return refl(w, WI_SVGAnimatedTransformList, ATOM("patternTransform"), 0);
}

WEB_GET(SVGTransformList, length) { return js_number(tfl_length(w->w, w->self)); }

WEB_GET(SVGTransformList, numberOfItems) { return js_number(tfl_length(w->w, w->self)); }

/**
 * Throw IndexSizeError for index i of n items.
 * @param w (WCall*)
 * @param i (u32)
 * @param n (size_t)
 * @return (JSValue)
 */
static JSValue tfl_bad(WCall* w, u32 i, size_t n) {
    return web_fail(w, "IndexSizeError",
                    "The index provided (%u) is greater than or equal to the maximum bound (%zu).",
                    i, n);
}

WEB_OP(SVGTransformList, getItem) {
    JSValue v = tfl_item(w->w, w->self, w->a[0].u);
    return v ? v : tfl_bad(w, w->a[0].u, tfl_length(w->w, w->self));
}

WEB_OP(SVGTransformList, clear) {
    if (R->alt)
        return read_only(w);
    tf_store(R, &(TfList){0});
    return JS_UNDEFINED;
}

/**
 * how: 0 only item, 1 before index, 2 instead of index, 3 at the end. The new item joins the list,
 * or a copy of it when it is in one already.
 * @param w (WCall*)
 * @param how (int)
 * @return (JSValue)
 */
static JSValue tfl_put(WCall* w, int how) {
    if (R->alt)
        return read_only(w);
    TfObj* o  = w->a[0].p;
    TfList l  = tf_load(R);
    size_t at = how == 0 ? 0 : how == 3 ? l.v.n : MIN((size_t)w->a[1].u, l.v.n);
    if (how == 2 && at >= l.v.n) {
        size_t n = l.v.n;
        vec_free(&l.v);
        return tfl_bad(w, w->a[1].u, n);
    }
    if (how == 0)
        l.v.n = 0;
    if (how != 2) {
        vec_push(&l.v, o->t);
        memmove(l.v.p + at + 1, l.v.p + at, (l.v.n - at - 1) * sizeof *l.v.p);
    }
    l.v.p[at] = o->t;
    tf_store(R, &l);
    vec_free(&l.v);
    if (o->list)
        return tf_js(w->w, &o->t, R->o.self, (u32)at);
    o->list = R->o.self;
    o->at   = (u32)at;
    return o->o.self;
}

WEB_OP(SVGTransformList, initialize) { return tfl_put(w, 0); }

WEB_OP(SVGTransformList, insertItemBefore) { return tfl_put(w, 1); }

WEB_OP(SVGTransformList, replaceItem) { return tfl_put(w, 2); }

WEB_OP(SVGTransformList, appendItem) { return tfl_put(w, 3); }

WEB_OP(SVGTransformList, removeItem) {
    if (R->alt)
        return read_only(w);
    TfList l = tf_load(R);
    u32 i    = w->a[0].u;
    if (i >= l.v.n) {
        size_t n = l.v.n;
        vec_free(&l.v);
        return tfl_bad(w, i, n);
    }
    JSValue v = tf_js(w->w, &l.v.p[i], 0, 0);
    vec_remove(&l.v, i);
    tf_store(R, &l);
    vec_free(&l.v);
    return v;
}

WEB_OP(SVGTransformList, createSVGTransformFromMatrix) {
    Tf t = tf_of_dict(w->a[0].dict);
    return tf_js(w->w, &t, 0, 0);
}

WEB_OP(SVGTransformList, consolidate) {
    if (R->alt)
        return read_only(w);
    TfList l = tf_load(R);
    if (!l.v.n) {
        vec_free(&l.v);
        return JS_NULL;
    }
    Mat m = tf_mat(&l.v.p[0]);
    for (size_t i = 1; i < l.v.n; i++)
        m = mat_mul(m, tf_mat(&l.v.p[i]));
    if (l.v.n > 1) {
        l.v.n    = 1;
        l.v.p[0] = tf_of_mat(m);
        tf_store(R, &l);
    }
    JSValue v = tf_js(w->w, &l.v.p[0], R->o.self, 0);
    vec_free(&l.v);
    return v;
}

static const struct EnumAttr {
    const char *attr, *v[3];
    u8 initial;
} enum_attrs[] = {{"gradientUnits", {"userSpaceOnUse", "objectBoundingBox"}, 2},
                  {"spreadMethod", {"pad", "reflect", "repeat"}, 1},
                  {"patternUnits", {"userSpaceOnUse", "objectBoundingBox"}, 2},
                  {"patternContentUnits", {"userSpaceOnUse", "objectBoundingBox"}, 1},
                  {"lengthAdjust", {"spacing", "spacingAndGlyphs"}, 1},
                  {"markerUnits", {"userSpaceOnUse", "strokeWidth"}, 2}};

WEB_CLASS(SVGAnimatedEnumeration, .trace = refl_trace);

/**
 * Return the SVG constant of the reflected keyword, the initial one if it is unknown.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue enum_value(WCall* w) {
    const struct EnumAttr* t = &enum_attrs[R->alt];
    Str s                    = attr_of(&(Refl){.owner = R->owner, .a = R->a});
    for (int i = 0; i < 3; i++)
        if (t->v[i] && str_eq(s, str_c(t->v[i])))
            return js_int(i + 1);
    return js_int(t->initial);
}

WEB_GET(SVGAnimatedEnumeration, baseVal) { return enum_value(w); }

WEB_GET(SVGAnimatedEnumeration, animVal) { return enum_value(w); }

WEB_SET(SVGAnimatedEnumeration, baseVal) {
    const struct EnumAttr* t = &enum_attrs[R->alt];
    u32 v                    = (u32)w->a[0].i;
    if (v < 1 || v > 3 || !t->v[v - 1])
        return web_type_error(w, "The enumeration value provided is %u, which is not settable.", v);
    refl_set(R, R->a, str_c(t->v[v - 1]));
    return JS_UNDEFINED;
}

/**
 * Create the SVGAnimatedEnumeration of row i of the attribute table.
 * @param w (WCall*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue enum_js(WCall* w, u32 i) {
    return refl(w, WI_SVGAnimatedEnumeration, atom(str_c(enum_attrs[i].attr)), i);
}

WEB_GET(SVGGradientElement, gradientUnits) { return enum_js(w, 0); }

WEB_GET(SVGGradientElement, spreadMethod) { return enum_js(w, 1); }

WEB_GET(SVGPatternElement, patternUnits) { return enum_js(w, 2); }

WEB_GET(SVGPatternElement, patternContentUnits) { return enum_js(w, 3); }

WEB_GET(SVGTextContentElement, lengthAdjust) { return enum_js(w, 4); }

WEB_GET(SVGMarkerElement, markerUnits) { return enum_js(w, 5); }
WEB_EXPOSE(SVGUnitTypes)
