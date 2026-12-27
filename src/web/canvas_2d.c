#include "canvas.h"
#define CTX ((CanvasCtx*)w->self)
#define N(i) (w->a[i].d)

const CState cstate_default = {.m          = {1, 0, 0, 1, 0, 0},
                               .fill       = {.color = {0, 0, 0, 1}},
                               .stroke     = {.color = {0, 0, 0, 1}},
                               .alpha      = 1,
                               .line_width = 1,
                               .miter      = 10,
                               .shadow     = {0, 0, 0, 0},
                               .join       = WE_CanvasLineJoin_miter,
                               .baseline   = WE_CanvasTextBaseline_alphabetic,
                               .dir        = WE_CanvasDirection_inherit,
                               .stretch    = WE_CanvasFontStretch_normal,
                               .smooth     = true};

/**
 * Return a malloc'd copy of s; a NULL string stays NULL.
 * @param s (Str)
 * @return (Str)
 */
static Str dup(Str s) { return s.p ? (Str){str_dupz(s), s.n} : (Str){0}; }

/**
 * Free a malloc'd string and set it to NULL.
 * @param s (Str*)
 * @return (void)
 */
static void drop(Str* s) {
    free((char*)s->p);
    *s = (Str){0};
}

/**
 * Drop a reference to a shared filter; NULL is allowed.
 * @param f (CFilter*)
 * @return (void)
 */
static void filter_unref(CFilter* f) {
    if (f && !--f->refs) {
        style_unref(f->cs);
        free((char*)f->text.p);
        free(f);
    }
}

/**
 * Free what a drawing state owns.
 * @param s (CState*)
 * @return (void)
 */
static void state_drop(CState* s) {
    drop(&s->fill.text);
    drop(&s->stroke.text);
    drop(&s->letter_text);
    drop(&s->word_text);
    drop(&s->lang);
    free(s->dash);
    cfont_unref(s->font);
    filter_unref(s->filter);
}

/**
 * Copy a drawing state for save(); strings and dashes are duplicated, the rest shared.
 * @param s (const CState*)
 * @return (CState)
 */
static CState state_copy(const CState* s) {
    CState n      = *s;
    n.fill.text   = dup(s->fill.text);
    n.stroke.text = dup(s->stroke.text);
    n.letter_text = dup(s->letter_text);
    n.word_text   = dup(s->word_text);
    n.lang        = dup(s->lang);
    if (s->ndash) {
        n.dash = xreallocarray(NULL, (size_t)s->ndash, sizeof(f32));
        memcpy(n.dash, s->dash, (size_t)s->ndash * sizeof(f32));
    } else
        n.dash = NULL;
    if (n.font)
        n.font->refs++;
    if (n.filter)
        n.filter->refs++;
    return n;
}

/**
 * Free the current and all saved drawing states.
 * @param c (CanvasCtx*)
 * @return (void)
 */
static void states_drop(CanvasCtx* c) {
    state_drop(&c->st);
    for (size_t i = 0; i < c->stack.n; i++)
        state_drop(&c->stack.p[i]);
    c->stack.n = 0;
}

/**
 * Paint what a context has put off, before anyone looks at its bitmap or changes it.
 * @param c (CanvasCtx*) or NULL
 * @return (void)
 */
void ctx_sync(CanvasCtx* c) {
    if (c && c->is_gl)
        gl_sync(c);
    else if (c && c->is_gpu)
        gpu_sync(c);
    else if (c && canvas_deferred(c->cv))
        canvas_settle();
}

enum { FEW = 64, OFTEN = 4 };

/**
 * Bring the bitmap up to date for a script that reads pixels, and note if it keeps doing so.
 * @param c (CanvasCtx*)
 * @return (void)
 */
void ctx_read(CanvasCtx* c) {
    ctx_sync(c);
    c->reads = c->draws < FEW ? c->reads + 1 : 0;
    c->draws = 0;
}

/**
 * Get ready to draw. Large bitmaps are painted later, on several threads, unless script keeps
 * reading them.
 * @param c (CanvasCtx*)
 * @return (void)
 */
void ctx_begin(CanvasCtx* c) {
    c->draws++;
    if (canvas_deferred(c->cv))
        return;
    if (c->frequent || c->reads >= OFTEN || !canvas_defer(c->cv))
        canvas_settle_fluid();
}

/**
 * Return to the default state, an empty path and a fresh Canvas over the bitmap.
 * @param c (CanvasCtx*)
 * @return (void)
 */
void ctx2d_reset(CanvasCtx* c) {
    states_drop(c);
    c->st = cstate_default;
    cpath_reset(&c->path);
    c->path.pm = CMAT_ID;
    if (c->cv)
        canvas_free(c->cv);
    c->cv = canvas_new(c->s);
    if (c->opaque && c->s)
        canvas_clear(c->cv, (Color){0, 0, 0, 1});
}

/**
 * Make a new context a 2D one, in the default state.
 * @param c (CanvasCtx*)
 * @return (void)
 */
void ctx2d_init(CanvasCtx* c) {
    c->is2d = true;
    c->st   = cstate_default;
}

/**
 * Free states, path and Canvas, but not the bitmap.
 * @param c (CanvasCtx*)
 * @return (void)
 */
void ctx2d_free(CanvasCtx* c) {
    states_drop(c);
    vec_free(&c->stack);
    path_free(&c->path.p);
    if (c->cv)
        canvas_free(c->cv);
    c->cv = NULL;
}

/**
 * Mark the gradient or pattern objects a drawing state paints with.
 * @param t (JSTracer*)
 * @param s (CState*)
 * @return (void)
 */
static void trace_state(JSTracer* t, CState* s) {
    if (s->fill.obj)
        js_trace(t, s->fill.obj);
    if (s->stroke.obj)
        js_trace(t, s->stroke.obj);
}

/**
 * Mark the objects used by the current and all saved drawing states.
 * @param t (JSTracer*)
 * @param c (CanvasCtx*)
 * @return (void)
 */
void ctx2d_trace(JSTracer* t, CanvasCtx* c) {
    trace_state(t, &c->st);
    for (size_t i = 0; i < c->stack.n; i++)
        trace_state(t, &c->stack.p[i]);
}

WEB_GET(CanvasRenderingContext2D, canvas) { return CTX->host; }

WEB_GET(OffscreenCanvasRenderingContext2D, canvas) { return CTX->host; }

WEB_OP(CanvasState, save) {
    CanvasCtx* c = CTX;
    vec_push(&c->stack, state_copy(&c->st));
    canvas_save(c->cv);
    return JS_UNDEFINED;
}

WEB_OP(CanvasState, restore) {
    CanvasCtx* c = CTX;
    if (!c->stack.n)
        return JS_UNDEFINED;
    state_drop(&c->st);
    c->st = vec_pop(&c->stack);
    canvas_restore(c->cv);
    return JS_UNDEFINED;
}

WEB_OP(CanvasState, reset) {
    CanvasCtx* c = CTX;
    ctx_sync(c);
    canvas_settle_fluid();
    if (c->s)
        for (int y = 0; y < c->h; y++)
            memset(c->s->px + (size_t)y * (size_t)c->s->stride, 0, (size_t)c->w * 4);
    ctx2d_reset(c);
    ctx_drawn(c);
    return JS_UNDEFINED;
}

WEB_OP(CanvasState, isContextLost) { return JS_FALSE; }

WEB_OP(CanvasSettings, getContextAttributes) {
    CanvasCtx* c  = CTX;
    JSContext* cx = w->cx;
    JSValue o = js_object(cx), t = js_object(cx);
    js_set(cx, t, S("mode"), web_str(w->w, c->tone ? S("extended") : S("standard")));
    js_set(cx, o, S("alpha"), js_bool(!c->opaque));
    js_set(cx, o, S("colorSpace"),
           web_str(w->w,
                   str_c(c->cspace == WE_PredefinedColorSpace_display_p3 ? "display-p3" : "srgb")));
    js_set(cx, o, S("colorType"), web_str(w->w, S("unorm8")));
    js_set(cx, o, S("desynchronized"), js_bool(c->desync));
    js_set(cx, o, S("toneMapping"), t);
    js_set(cx, o, S("willReadFrequently"), js_bool(c->frequent));
    return o;
}

#define FINITE(n)                                                                                  \
    if (!finite_n(w->a, n))                                                                        \
    return JS_UNDEFINED

/**
 * Multiply the current transform by m; returns undefined.
 * @param c (CanvasCtx*)
 * @param m (CMat)
 * @return (JSValue)
 */
static JSValue concat(CanvasCtx* c, CMat m) {
    c->st.m = cm_mul(c->st.m, m);
    return JS_UNDEFINED;
}

WEB_OP(CanvasTransform, scale) {
    FINITE(2);
    return concat(CTX, (CMat){N(0), 0, 0, N(1), 0, 0});
}

WEB_OP(CanvasTransform, rotate) {
    FINITE(1);
    f64 s = sin(N(0)), k = cos(N(0));
    return concat(CTX, (CMat){k, s, -s, k, 0, 0});
}

WEB_OP(CanvasTransform, translate) {
    FINITE(2);
    return concat(CTX, (CMat){1, 0, 0, 1, N(0), N(1)});
}

WEB_OP(CanvasTransform, transform) {
    FINITE(6);
    return concat(CTX, (CMat){N(0), N(1), N(2), N(3), N(4), N(5)});
}

WEB_OP(CanvasTransform, resetTransform) {
    CTX->st.m = CMAT_ID;
    return JS_UNDEFINED;
}

WEB_OP(CanvasTransform, setTransform) {
    if (w->overload == 0) {
        FINITE(6);
        CTX->st.m = (CMat){N(0), N(1), N(2), N(3), N(4), N(5)};
        return JS_UNDEFINED;
    }
    bool ok;
    CMat m = canvas_mat_arg(w, &w->a[0], &ok);
    if (!ok)
        return JS_EXCEPTION;
    if (cm_finite(m))
        CTX->st.m = m;
    return JS_UNDEFINED;
}

WEB_OP(CanvasTransform, getTransform) {
    static int id = -2;
    if (id == -2) {
        id = -1;
        for (int i = 0; i < WI_COUNT; i++)
            if (!strcmp(web_ifaces[i].name, "DOMMatrix"))
                id = i;
    }
    if (id < 0)
        return web_fail(w, "NotSupportedError", "There is no DOMMatrix.");
    CMat m       = CTX->st.m;
    JSValue v[6] = {js_number(m.a), js_number(m.b), js_number(m.c),
                    js_number(m.d), js_number(m.e), js_number(m.f)},
            a    = js_array(w->cx, v, 6);
    return js_construct(w->cx, web_interface(w->w, (WebIfaceId)id), 1, &a);
}

static const struct {
    const char* name;
    u8 mode;
} comps[] = {{"source-over", BLEND_SRC_OVER},
             {"source-in", BLEND_SRC_IN},
             {"source-out", BLEND_SRC_OUT},
             {"source-atop", BLEND_SRC_ATOP},
             {"destination-over", BLEND_DST_OVER},
             {"destination-in", BLEND_DST_IN},
             {"destination-out", BLEND_DST_OUT},
             {"destination-atop", BLEND_DST_ATOP},
             {"lighter", BLEND_PLUS},
             {"copy", BLEND_SRC},
             {"xor", BLEND_XOR},
             {"multiply", BLEND_MULTIPLY},
             {"screen", BLEND_SCREEN},
             {"overlay", BLEND_OVERLAY},
             {"darken", BLEND_DARKEN},
             {"lighten", BLEND_LIGHTEN},
             {"color-dodge", BLEND_COLOR_DODGE},
             {"color-burn", BLEND_COLOR_BURN},
             {"hard-light", BLEND_HARD_LIGHT},
             {"soft-light", BLEND_SOFT_LIGHT},
             {"difference", BLEND_DIFFERENCE},
             {"exclusion", BLEND_EXCLUSION},
             {"hue", BLEND_HUE},
             {"saturation", BLEND_SATURATION},
             {"color", BLEND_COLOR},
             {"luminosity", BLEND_LUMINOSITY},
             {"clear", BLEND_CLEAR}};

WEB_GET(CanvasCompositing, globalAlpha) { return js_number(CTX->st.alpha); }

WEB_SET(CanvasCompositing, globalAlpha) {
    if (N(0) >= 0 && N(0) <= 1)
        CTX->st.alpha = N(0);
    return JS_UNDEFINED;
}

WEB_GET(CanvasCompositing, globalCompositeOperation) {
    return web_str(w->w, str_c(comps[CTX->st.comp].name));
}

WEB_SET(CanvasCompositing, globalCompositeOperation) {
    for (size_t i = 0; i < ARRAY_LEN(comps); i++)
        if (str_eq(w->a[0].s, str_c(comps[i].name)))
            CTX->st.comp = (u8)i;
    return JS_UNDEFINED;
}

WEB_GET(CanvasImageSmoothing, imageSmoothingEnabled) { return js_bool(CTX->st.smooth); }

WEB_SET(CanvasImageSmoothing, imageSmoothingEnabled) {
    CTX->st.smooth = w->a[0].b;
    return JS_UNDEFINED;
}

#define ENUM_ATTR(I, name, field, E)                                                               \
    WEB_GET(I, name) { return web_str(w->w, str_c(enum_text(#E, CTX->st.field))); }                \
    WEB_SET(I, name) {                                                                             \
        CTX->st.field = (u8)w->a[0].e;                                                             \
        return JS_UNDEFINED;                                                                       \
    }

/**
 * Return the string for value v of an IDL enum that must exist.
 * @param type (const char*)
 * @param v (int)
 * @return (const char*)
 */
static const char* enum_text(const char* type, int v) {
    for (int i = 0;; i++)
        if (!strcmp(web_enums[i].name, type))
            return web_enums[i].v[v];
}
ENUM_ATTR(CanvasImageSmoothing, imageSmoothingQuality, quality, ImageSmoothingQuality)

/**
 * Return the up to date computed style of el, borrowed; NULL when it has none.
 * @param w (Web*)
 * @param el (Element*)
 * @return (ComputedStyle*)
 */
ComputedStyle* canvas_style(Web* w, Element* el) {
    if (!el || !w->page || !el->n.in_document || w->doc != el->n.doc)
        return NULL;
    page_update_style(w->page);
    StyleEngine* se = w->dead ? NULL : page_style(w->page);
    return se ? style_of(se, el) : NULL;
}

/**
 * Parse #rgb or #rrggbb without the CSS parser; false for anything else.
 * @param s (Str)
 * @param out (Color*)
 * @return (bool)
 */
static bool hex_color(Str s, Color* out) {
    int v[8];
    if (s.p[0] != '#' || (s.n != 7 && s.n != 4))
        return false;
    for (size_t i = 1; i < s.n; i++)
        if ((v[i - 1] = ch_hex(s.p[i])) < 0)
            return false;
    if (s.n == 4)
        *out = (Color){(f32)(v[0] * 17) / 255, (f32)(v[1] * 17) / 255, (f32)(v[2] * 17) / 255, 1};
    else
        *out = (Color){(f32)(v[0] * 16 + v[1]) / 255, (f32)(v[2] * 16 + v[3]) / 255,
                       (f32)(v[4] * 16 + v[5]) / 255, 1};
    return true;
}

/**
 * text, may be NULL: malloc'd serialization of colours that are not plain sRGB. Scripts set the
 * same few strings over and over: they are remembered.
 * @param w (Web*)
 * @param el (Element*)
 * @param s (Str)
 * @param out (Color*)
 * @param text (Str*)
 * @return (bool)
 */
static bool parse_color(Web* w, Element* el, Str s, Color* out, Str* text) {
    static _Thread_local struct {
        char s[40];
        u8 n;
        Color c;
    } seen[256];

    if (s.n && hex_color(s, out))
        return true;
    u64 h = 14695981039346656037ull;
    for (size_t i = 0; i < s.n && i < 40; i++)
        h = (h ^ (u8)s.p[i]) * 1099511628211ull;
    size_t k = (h ^ h >> 32) % ARRAY_LEN(seen);
    if (s.n && s.n == seen[k].n && !memcmp(seen[k].s, s.p, s.n)) {
        *out = seen[k].c;
        return true;
    }
    Color cur    = {0, 0, 0, 1};
    bool has_cur = false;
    for (size_t i = 0; i + 12 <= s.n; i++)
        if (str_ieq(str_sub(s, i, i + 12), S("currentcolor")))
            has_cur = true;
    if (has_cur) {
        ComputedStyle* cs = canvas_style(w, el);
        if (cs)
            cur = cs->color;
    }
    Buf b      = {0};
    bool ok    = css_parse_color_text(s, cur, out, &b);
    bool plain = str_starts(buf_str(&b), S("rgb"));
    if (ok && plain && !has_cur && s.n && s.n <= sizeof seen[k].s) {
        memcpy(seen[k].s, s.p, s.n);
        seen[k].n = (u8)s.n;
        seen[k].c = *out;
    }
    if (ok && !plain && text)
        *text = dup(buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Parse a CSS color, taking currentcolor from el; false when it is invalid.
 * @param w (Web*)
 * @param el (Element*)
 * @param s (Str)
 * @param out (Color*)
 * @return (bool)
 */
bool canvas_color(Web* w, Element* el, Str s, Color* out) {
    return parse_color(w, el, s, out, NULL);
}

/**
 * Serialize a color as canvas does: text when given, #rrggbb when opaque, else rgba().
 * @param w (Web*)
 * @param c (Color)
 * @param text (Str)
 * @return (JSValue)
 */
static JSValue color_js(Web* w, Color c, Str text) {
    if (text.p)
        return web_str(w, text);
    if (c.a >= 1) {
        char z[8];
        snprintf(z, sizeof z, "#%02x%02x%02x", (int)lroundf(CLAMP(c.r, 0, 1) * 255),
                 (int)lroundf(CLAMP(c.g, 0, 1) * 255), (int)lroundf(CLAMP(c.b, 0, 1) * 255));
        return web_str(w, str_c(z));
    }
    Buf b = {0};
    css_serialize_color(c, &b);
    JSValue v = web_str(w, buf_str(&b));
    buf_free(&b);
    return v;
}

/**
 * Return a fill or stroke style as script sees it: an object or a color string.
 * @param w (WCall*)
 * @param p (const CPaint*)
 * @return (JSValue)
 */
static JSValue get_style(WCall* w, const CPaint* p) {
    return p->obj ? p->obj : color_js(w->w, p->color, p->text);
}

/**
 * Set a fill or stroke style from the argument; an invalid color changes nothing.
 * @param w (WCall*)
 * @param p (CPaint*)
 * @return (JSValue)
 */
static JSValue set_style(WCall* w, CPaint* p) {
    const WVal* v = &w->a[0];
    CPaint n      = {0};
    if (v->kind == WT_IFACE) {
        WebObj* o = v->p;
        n.obj     = v->v;
        if (o->iface == WI_CanvasGradient)
            n.grad = (CGradient*)o;
        else {
            n.pat = (CPattern*)o;
            if (!n.pat->clean)
                CTX->clean = false;
        }
    } else if (!parse_color(w->w, ctx_el(CTX), v->s, &n.color, &n.text))
        return JS_UNDEFINED;
    if (p->text.p)
        free((char*)p->text.p);
    *p = n;
    return JS_UNDEFINED;
}

WEB_GET(CanvasFillStrokeStyles, fillStyle) { return get_style(w, &CTX->st.fill); }

WEB_SET(CanvasFillStrokeStyles, fillStyle) { return set_style(w, &CTX->st.fill); }

WEB_GET(CanvasFillStrokeStyles, strokeStyle) { return get_style(w, &CTX->st.stroke); }

WEB_SET(CanvasFillStrokeStyles, strokeStyle) { return set_style(w, &CTX->st.stroke); }

/**
 * Convert an sRGB color, alpha ignored, to Oklab.
 * @param c (Color)
 * @param o (f32[3])
 * @return (void)
 */
static void to_oklab(Color c, f32 o[3]) {
    f32 r = srgb_to_linear(c.r), g = srgb_to_linear(c.g), b = srgb_to_linear(c.b);
    f32 l = cbrtf(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b),
        m = cbrtf(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b),
        s = cbrtf(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
    o[0]  = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
    o[1]  = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
    o[2]  = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;
}

/**
 * Convert an Oklab color to sRGB with alpha a, without clipping to the gamut.
 * @param o (const f32[3])
 * @param a (f32)
 * @return (Color)
 */
static Color of_oklab(const f32 o[3], f32 a) {
    f32 l = o[0] + 0.3963377774f * o[1] + 0.2158037573f * o[2],
        m = o[0] - 0.1055613458f * o[1] - 0.0638541728f * o[2],
        s = o[0] - 0.0894841775f * o[1] - 1.2914855480f * o[2];
    l     = l * l * l;
    m     = m * m * m;
    s     = s * s * s;
    return (Color){linear_to_srgb(4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s),
                   linear_to_srgb(-1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s),
                   linear_to_srgb(-0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s), a};
}

/**
 * Build g->fine from the stops, with 31 more between two where gfx would interpolate otherwise.
 * @param g (CGradient*)
 * @return (void)
 */
static void gradient_stops(CGradient* g) {
    g->fine.n = 0;
    g->ready  = true;
    for (size_t i = 0; i < g->stops.n; i++) {
        GradStop b = g->stops.p[i];
        if (i) {
            GradStop a = g->stops.p[i - 1];
            f32 la[3], lb[3];
            if (g->perceptual) {
                to_oklab(a.c, la);
                to_oklab(b.c, lb);
            }
            if ((g->perceptual || a.c.a != b.c.a) && b.pos > a.pos && g->fine.n < 4096)
                for (int k = 1; k < 32; k++) {
                    f32 t = (f32)k / 32, u = 1 - t, al = a.c.a * u + b.c.a * t;
                    Color c;
                    if (g->perceptual) {
                        f32 q[3];
                        for (int j = 0; j < 3; j++)
                            q[j] = al > 0 ? (la[j] * a.c.a * u + lb[j] * b.c.a * t) / al : 0;
                        c = of_oklab(q, al);
                    } else
                        c = (Color){a.c.r * u + b.c.r * t, a.c.g * u + b.c.g * t,
                                    a.c.b * u + b.c.b * t, al};
                    vec_push(&g->fine, (GradStop){a.pos * u + b.pos * t, c});
                }
        }
        vec_push(&g->fine, b);
    }
}

/**
 * Turn a style into a gfx paint in user space; false when it paints nothing.
 * @param c (CanvasCtx*)
 * @param p (const CPaint*)
 * @param out (Paint*)
 * @return (bool)
 */
bool ctx_paint(CanvasCtx* c, const CPaint* p, Paint* out) {
    if (LIKELY(!p->obj)) {
        *out = paint_color(p->color);
        return true;
    }
    if (p->grad) {
        const CGradient* g = p->grad;
        if (!g->ready)
            gradient_stops(p->grad);
        *out = (Paint){.kind   = g->kind,
                       .p0     = g->p0,
                       .p1     = g->p1,
                       .r0     = g->r0,
                       .r1     = g->r1,
                       .stops  = g->fine.p,
                       .nstops = (int)g->fine.n,
                       .xf     = MAT_ID};
        return g->fine.n > 0;
    }
    const CPattern* t = p->pat;
    if (!t->s)
        return false;
    if (c->s)
        c->s->inked |= t->s->inked;
    CMat m = cm_mul(t->m, (CMat){1 / t->scale_x, 0, 0, 1 / t->scale_y, 0, 0});
    *out   = (Paint){.kind   = PAINT_IMAGE,
                     .image  = t->s,
                     .tile_x = t->rx,
                     .tile_y = t->ry,
                     .smooth = c->st.smooth,
                     .xf     = cm_f(m)};
    return cm_finite(m);
}

/**
 * Free the color stops of a collected gradient.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void gradient_finalize(JSRuntime* rt, void* p) {
    vec_free(&((CGradient*)p)->stops);
    vec_free(&((CGradient*)p)->fine);
}

WEB_CLASS(CanvasGradient, .finalize = gradient_finalize);

/**
 * Create a CanvasGradient of the given kind, without stops.
 * @param w (WCall*)
 * @param k (PaintKind)
 * @return (CGradient*)
 */
static CGradient* gradient(WCall* w, PaintKind k) {
    CGradient* g = web_obj_new(w->w, WI_CanvasGradient, sizeof *g);
    g->kind      = k;
    return g;
}

WEB_OP(CanvasFillStrokeStyles, createLinearGradient) {
    CGradient* g = gradient(w, PAINT_LINEAR);
    g->p0        = (Point){(f32)N(0), (f32)N(1)};
    g->p1        = (Point){(f32)N(2), (f32)N(3)};
    return g->o.self;
}

WEB_OP(CanvasFillStrokeStyles, createRadialGradient) {
    if (N(2) < 0 || N(5) < 0)
        return web_fail(w, "IndexSizeError", "The %s provided is less than 0.",
                        N(2) < 0 ? "r0" : "r1");
    CGradient* g = gradient(w, PAINT_RADIAL);
    g->p0        = (Point){(f32)N(0), (f32)N(1)};
    g->r0        = (f32)N(2);
    g->p1        = (Point){(f32)N(3), (f32)N(4)};
    g->r1        = (f32)N(5);
    return g->o.self;
}

WEB_OP(CanvasFillStrokeStyles, createConicGradient) {
    CGradient* g = gradient(w, PAINT_CONIC);
    g->p0 = g->p1 = (Point){(f32)N(1), (f32)N(2)};
    g->r0         = (f32)(fmod(N(0), 2 * M_PI) + M_PI / 2);
    return g->o.self;
}

WEB_OP(CanvasGradient, addColorStop) {
    CGradient* g = w->self;
    f64 at       = N(0);
    Color c;
    if (at < 0 || at > 1)
        return web_fail(w, "IndexSizeError",
                        "The provided value (%g) is outside the range (0.0, 1.0).", at);
    Str text = {0};
    if (!parse_color(w->w, NULL, w->a[1].s, &c, &text))
        return web_fail(w, "SyntaxError",
                        "The value provided ('" STR_FMT "') could not be parsed as a color.",
                        STR_ARG(w->a[1].s));
    if (text.p) {
        g->perceptual = true;
        free((char*)text.p);
    }
    g->ready = false;
    size_t i = g->stops.n;
    while (i && g->stops.p[i - 1].pos > (f32)at)
        i--;
    vec_insert(&g->stops, i, (GradStop){(f32)at, c});
    return JS_UNDEFINED;
}

#define NUM_ATTR(I, name, field, ok)                                                               \
    WEB_GET(I, name) { return js_number(CTX->st.field); }                                          \
    WEB_SET(I, name) {                                                                             \
        f64 v = N(0);                                                                              \
        if (isfinite(v) && (ok))                                                                   \
            CTX->st.field = v;                                                                     \
        return JS_UNDEFINED;                                                                       \
    }
NUM_ATTR(CanvasShadowStyles, shadowOffsetX, sox, true)
NUM_ATTR(CanvasShadowStyles, shadowOffsetY, soy, true)
NUM_ATTR(CanvasShadowStyles, shadowBlur, blur, v >= 0)

WEB_GET(CanvasShadowStyles, shadowColor) { return color_js(w->w, CTX->st.shadow, (Str){0}); }

WEB_SET(CanvasShadowStyles, shadowColor) {
    Color c;
    if (canvas_color(w->w, ctx_el(CTX), w->a[0].s, &c))
        CTX->st.shadow = c;
    return JS_UNDEFINED;
}

WEB_GET(CanvasFilters, filter) {
    return web_str(w->w, CTX->st.filter ? CTX->st.filter->text : S("none"));
}

WEB_SET(CanvasFilters, filter) {
    CanvasCtx* c = CTX;
    Str s        = w->a[0].s;
    ComputedStyle* cs;
    if (str_eq(str_trim(s), S("none"))) {
        filter_unref(c->st.filter);
        c->st.filter = NULL;
        return JS_UNDEFINED;
    }
    if (!css_parse_filter(s, c->st.font ? c->st.font->cs : canvas_style(w->w, ctx_el(c)), &cs))
        return JS_UNDEFINED;
    filter_unref(c->st.filter);
    c->st.filter = NULL;
    if (!cs->nfilter) {
        style_unref(cs);
        return JS_UNDEFINED;
    }
    CFilter* f   = xcalloc(1, sizeof *f);
    *f           = (CFilter){1, cs, dup(s)};
    c->st.filter = f;
    return JS_UNDEFINED;
}

/**
 * Tell whether a mode also changes pixels of the clip region the source does not cover.
 * @param b (Blend)
 * @return (bool)
 */
static bool whole_clip(Blend b) {
    return b == BLEND_SRC || b == BLEND_SRC_IN || b == BLEND_SRC_OUT || b == BLEND_DST_IN ||
           b == BLEND_DST_ATOP || b == BLEND_CLEAR;
}

/**
 * Return r enlarged by d on every side.
 * @param r (Rect)
 * @param d (f32)
 * @return (Rect)
 */
static Rect grown(Rect r, f32 d) { return (Rect){r.x - d, r.y - d, r.w + 2 * d, r.h + 2 * d}; }

/**
 * A canvas without alpha is opaque black below everything: put back what the drawing took away.
 * @param c (CanvasCtx*)
 * @return (void)
 */
static void seal(CanvasCtx* c) {
    if (!c->s)
        return;
    ctx_sync(c);
    for (int y = 0; y < c->h; y++) {
        u32* p = c->s->px + (size_t)y * (size_t)c->s->stride;
        for (int x = 0; x < c->w; x++)
            p[x] |= 0xFF000000u;
    }
}

/**
 * Draw the shadow of a source: the source in the shadow's colour, blurred and moved.
 * @param c (CanvasCtx*)
 * @param dev (Rect)
 * @param fn (CDrawFn)
 * @param ud (void*)
 * @return (void)
 */
static void draw_shadow(CanvasCtx* c, Rect dev, CDrawFn fn, void* ud) {
    const CState* st = &c->st;
    Blend mode       = comps[st->comp].mode;
    Canvas* cv       = c->cv;
    const Filter* f  = st->filter ? st->filter->cs->filter : NULL;
    int nf           = st->filter ? st->filter->cs->nfilter : 0;
    Filter sh[2]     = {{.kind = FILTER_MATRIX}, {.kind = FILTER_BLUR}};
    sh[0].v[4]       = st->shadow.r;
    sh[0].v[9]       = st->shadow.g;
    sh[0].v[14]      = st->shadow.b;
    sh[0].v[18]      = st->shadow.a;
    sh[1].v[0] = sh[1].v[1] = (f32)(st->blur / 2);
    Rect b                  = {dev.x + (f32)st->sox, dev.y + (f32)st->soy, dev.w, dev.h};
    if (nf || whole_clip(mode))
        b = grown(ctx_rect(c), (f32)MIN(st->blur * 2, 4000) + 1);
    canvas_push_layer(cv, b, 1, mode, sh, st->blur > 0 ? 2 : 1);
    if (nf)
        canvas_push_layer(cv, b, 1, BLEND_SRC_OVER, f, nf);
    canvas_set_alpha(cv, (f32)st->alpha);
    fn(c, (CMat){1, 0, 0, 1, st->sox, st->soy}, ud);
    if (nf)
        canvas_pop_layer(cv);
    canvas_set_transform(cv, MAT_ID);
    canvas_pop_layer(cv);
}

/**
 * Draw a source, and its shadow first, with filter, alpha and compositing of the state.
 * @param c (CanvasCtx*)
 * @param dev (Rect)
 * @param fn (CDrawFn)
 * @param ud (void*)
 * @return (void)
 */
void ctx_draw(CanvasCtx* c, Rect dev, CDrawFn fn, void* ud) {
    const CState* st = &c->st;
    Blend mode       = comps[st->comp].mode;
    bool shadow      = st->shadow.a > 0 && (st->blur > 0 || st->sox != 0 || st->soy != 0),
         whole       = whole_clip(mode);
    Canvas* cv       = c->cv;
    ctx_begin(c);
    if (LIKELY(!shadow && !whole && !st->filter)) {
        canvas_set_blend(cv, mode);
        canvas_set_alpha(cv, (f32)st->alpha);
        fn(c, CMAT_ID, ud);
    } else {
        const Filter* f = st->filter ? st->filter->cs->filter : NULL;
        int nf          = st->filter ? st->filter->cs->nfilter : 0;
        Rect all        = ctx_rect(c);
        dev             = isfinite(dev.x) && isfinite(dev.y) && isfinite(dev.w) && isfinite(dev.h)
                              ? grown(dev, 2)
                              : grown(all, 1e4f);
        canvas_set_transform(cv, MAT_ID);
        canvas_set_blend(cv, BLEND_SRC_OVER);
        canvas_set_alpha(cv, 1);
        if (shadow)
            draw_shadow(c, dev, fn, ud);
        canvas_set_transform(cv, MAT_ID);
        bool layer = nf || whole;
        if (layer)
            canvas_push_layer(cv, whole ? all : dev, 1, mode, f, nf);
        else
            canvas_set_blend(cv, mode);
        canvas_set_alpha(cv, (f32)st->alpha);
        fn(c, CMAT_ID, ud);
        if (layer)
            canvas_pop_layer(cv);
    }
    if (c->opaque && mode != BLEND_SRC_OVER)
        seal(c);
    ctx_drawn(c);
}

/**
 * pm: space of the points. The paint lives in the user space of the call.
 * @param c (CanvasCtx*)
 * @param base (CMat)
 * @param pm (CMat)
 * @param p (const Path*)
 * @param evenodd (bool)
 * @param s (const Stroke*)
 * @param style (const CPaint*)
 * @return (void)
 */
static void paint_path(CanvasCtx* c, CMat base, CMat pm, const Path* p, bool evenodd,
                       const Stroke* s, const CPaint* style) {
    Paint k;
    CMat inv, m = cm_mul(base, pm);
    if (!cm_finite(m) || !ctx_paint(c, style, &k))
        return;
    if (k.kind != PAINT_COLOR && !cm_eq(pm, c->st.m)) {
        if (!cm_invert(pm, &inv))
            return;
        k.xf = mat_mul(cm_f(cm_mul(inv, c->st.m)), k.xf);
    }
    canvas_set_transform(c->cv, cm_f(m));
    if (s)
        canvas_stroke_path(c->cv, p, s, &k);
    else
        canvas_fill_path(c->cv, p, evenodd, &k);
}

/**
 * Translate the line styles of the state into a gfx Stroke that borrows the dash list.
 * @param c (const CanvasCtx*)
 * @param s (Stroke*)
 * @return (void)
 */
void ctx_stroke_of(const CanvasCtx* c, Stroke* s) {
    static const u8 caps[]  = {CAP_BUTT, CAP_ROUND, CAP_SQUARE},
                    joins[] = {JOIN_ROUND, JOIN_BEVEL, JOIN_MITER};
    *s                      = (Stroke){.width    = (f32)c->st.line_width,
                                       .miter    = (f32)c->st.miter,
                                       .cap      = caps[c->st.cap],
                                       .join     = joins[c->st.join],
                                       .dash     = c->st.dash,
                                       .ndash    = c->st.ndash,
                                       .dash_off = (f32)c->st.dash_off};
}

/**
 * CDrawFn that paints a ShapeOp.
 * @param c (CanvasCtx*)
 * @param base (CMat)
 * @param ud (void*)
 * @return (void)
 */
static void draw_shape(CanvasCtx* c, CMat base, void* ud) {
    const ShapeOp* o = ud;
    paint_path(c, base, o->pm, o->p, o->evenodd, o->stroke, o->style);
}

/**
 * Fill or stroke a path with the full drawing model of ctx_draw.
 * @param c (CanvasCtx*)
 * @param o (const ShapeOp*)
 * @return (void)
 */
void ctx_shape(CanvasCtx* c, const ShapeOp* o) {
    Rect b = {0};
    for (size_t i = 0; c->s && !c->s->inked && i < o->p->verbs.n; i++)
        c->s->inked = o->p->verbs.p[i] == PATH_QUAD || o->p->verbs.p[i] == PATH_CUBIC;
    if (c->st.filter || c->st.shadow.a > 0) {
        b = path_bounds(o->p);
        if (o->stroke)
            b = grown(b, o->stroke->width *
                             MAX(o->stroke->join == JOIN_MITER ? o->stroke->miter : 1, 1.5f));
        b = mat_rect(cm_f(o->pm), b);
    }
    ctx_draw(c, b, draw_shape, (void*)o);
}

/**
 * Fill a path whose points are in the space of pm; returns undefined.
 * @param c (CanvasCtx*)
 * @param p (const CPath*)
 * @param pm (CMat)
 * @param evenodd (bool)
 * @return (JSValue)
 */
static JSValue fill(CanvasCtx* c, const CPath* p, CMat pm, bool evenodd) {
    if (p->p.verbs.n || whole_clip(comps[c->st.comp].mode))
        ctx_shape(c, &(ShapeOp){&p->p, pm, evenodd, NULL, &c->st.fill});
    return JS_UNDEFINED;
}

/**
 * Unlike SVG, canvas strokes nothing for lines without a length, not even caps. False: p has none,
 * out is not made.
 * @param p (const Path*)
 * @param out (Path*)
 * @return (bool)
 */
static bool prune(const Path* p, Path* out) {
    static const u8 np[] = {1, 1, 2, 3, 0};
    bool any             = false;
    for (int pass = 0; pass < 2; pass++) {
        Point start = {0, 0}, cur = {0, 0};
        bool drawn = false, open = false;
        for (size_t i = 0, k = 0; i < p->verbs.n; k += np[p->verbs.p[i++]]) {
            int v = p->verbs.p[i], n = np[v];
            const Point* q = p->pts.p + k;
            if (v == PATH_MOVE) {
                start = cur = q[0];
                drawn = open = false;
                continue;
            }
            if (v == PATH_CLOSE) {
                if (!drawn)
                    any = true;
                else if (pass)
                    path_close(out);
                cur   = start;
                drawn = open = false;
                continue;
            }
            bool zero = true;
            for (int j = 0; j < n; j++)
                zero &= q[j].x == cur.x && q[j].y == cur.y;
            if (zero) {
                any = true;
                continue;
            }
            if (pass) {
                if (!open)
                    path_move(out, cur.x, cur.y);
                if (n == 1)
                    path_line(out, q[0].x, q[0].y);
                else if (n == 2)
                    path_quad(out, q[0].x, q[0].y, q[1].x, q[1].y);
                else
                    path_cubic(out, q[0].x, q[0].y, q[1].x, q[1].y, q[2].x, q[2].y);
            }
            open = drawn = true;
            cur          = q[n - 1];
        }
        if (!any)
            return false;
    }
    return true;
}

/**
 * Stroke a path in user space, leaving out segments without a length.
 * @param c (CanvasCtx*)
 * @param p (const Path*)
 * @param s (const Stroke*)
 * @return (void)
 */
static void stroke_shape(CanvasCtx* c, const Path* p, const Stroke* s) {
    Path q = {0};
    if (prune(p, &q))
        p = &q;
    if (p->verbs.n)
        ctx_shape(c, &(ShapeOp){p, c->st.m, false, s, &c->st.stroke});
    path_free(&q);
}

/**
 * Stroke a path whose points are in the space of pm; returns undefined.
 * @param c (CanvasCtx*)
 * @param p (const CPath*)
 * @param pm (CMat)
 * @return (JSValue)
 */
static JSValue stroke(CanvasCtx* c, const CPath* p, CMat pm) {
    Stroke s;
    CMat inv;
    Path q = {0};
    if (!cm_invert(c->st.m, &inv))
        return JS_UNDEFINED;
    ctx_stroke_of(c, &s);
    if (cm_eq(pm, c->st.m))
        stroke_shape(c, &p->p, &s);
    else {
        path_append(&q, &p->p, cm_f(cm_mul(inv, pm)));
        stroke_shape(c, &q, &s);
        path_free(&q);
    }
    return JS_UNDEFINED;
}

WEB_OP(CanvasDrawPath, beginPath) {
    cpath_reset(&CTX->path);
    return JS_UNDEFINED;
}

#define PATH_OF(k)                                                                                 \
    const CPath* p  = w->overload ? &((Path2D*)w->a[0].p)->path : &CTX->path;                      \
    CMat pm         = w->overload ? CTX->st.m : p->pm;                                             \
    const WVal* arg = &w->a[w->overload ? 1 : 0];                                                  \
    UNUSED(arg)

WEB_OP(CanvasDrawPath, fill) {
    PATH_OF();
    return fill(CTX, p, pm, arg->e == WE_CanvasFillRule_evenodd);
}

WEB_OP(CanvasDrawPath, stroke) {
    PATH_OF();
    return stroke(CTX, p, pm);
}

WEB_OP(CanvasDrawPath, clip) {
    PATH_OF();
    canvas_set_transform(CTX->cv, cm_f(pm));
    if (p->p.verbs.n)
        canvas_clip_path(CTX->cv, &p->p, arg->e == WE_CanvasFillRule_evenodd);
    else
        canvas_clip_rect(CTX->cv, (Rect){0, 0, 0, 0});
    return JS_UNDEFINED;
}

/**
 * x, y are canvas pixels, whatever the transform.
 * @param pm (CMat)
 * @param x (f64)
 * @param y (f64)
 * @param o (Point*)
 * @return (bool)
 */
static bool to_path_space(CMat pm, f64 x, f64 y, Point* o) {
    CMat i;
    if (!isfinite(x) || !isfinite(y) || !cm_invert(pm, &i))
        return false;
    *o = (Point){(f32)(i.a * x + i.c * y + i.e), (f32)(i.b * x + i.d * y + i.f)};
    return true;
}

WEB_OP(CanvasDrawPath, isPointInPath) {
    PATH_OF();
    Point q;
    return js_bool(p->p.verbs.n && to_path_space(pm, arg[0].d, arg[1].d, &q) &&
                   path_contains(&p->p, q.x, q.y, arg[2].e == WE_CanvasFillRule_evenodd));
}

WEB_OP(CanvasDrawPath, isPointInStroke) {
    PATH_OF();
    CanvasCtx* c = CTX;
    Point q;
    CMat inv;
    Stroke s;
    if (!p->p.verbs.n || !to_path_space(c->st.m, arg[0].d, arg[1].d, &q) ||
        !cm_invert(c->st.m, &inv))
        return JS_FALSE;
    Path u = {0}, out = {0};
    path_append(&u, &p->p, cm_eq(pm, c->st.m) ? MAT_ID : cm_f(cm_mul(inv, pm)));
    ctx_stroke_of(c, &s);
    path_stroke(&u, &s, (f32)MAX(1, sqrt(fabs(c->st.m.a * c->st.m.d - c->st.m.b * c->st.m.c))),
                &out);
    bool in = path_contains(&out, q.x, q.y, false);
    path_free(&u);
    path_free(&out);
    return js_bool(in);
}

WEB_OP(CanvasUserInterface, drawFocusIfNeeded) {
    PATH_OF();
    CanvasCtx* c = CTX;
    Element* e   = arg->p;
    Element* own = ctx_el(c);
    if (!own || !p->p.verbs.n || !node_contains(&own->n, &e->n) || page_focused(w->w->page) != e)
        return JS_UNDEFINED;
    CPaint ring    = {.color = {0.06f, 0.38f, 0.98f, 1}};
    CState keep    = c->st;
    c->st.shadow.a = 0;
    c->st.filter   = NULL;
    c->st.alpha    = 1;
    c->st.comp     = 0;
    ctx_shape(c, &(ShapeOp){&p->p, pm, false, &(Stroke){.width = 3, .miter = 4, .join = JOIN_ROUND},
                            &ring});
    c->st = keep;
    return JS_UNDEFINED;
}

/**
 * CDrawFn that fills the Rect behind ud with the fill style.
 * @param c (CanvasCtx*)
 * @param base (CMat)
 * @param ud (void*)
 * @return (void)
 */
static void draw_rect(CanvasCtx* c, CMat base, void* ud) {
    Paint k;
    CMat m = cm_mul(base, c->st.m);
    if (!cm_finite(m) || !ctx_paint(c, &c->st.fill, &k))
        return;
    canvas_set_transform(c->cv, cm_f(m));
    canvas_fill_rect(c->cv, *(const Rect*)ud, &k);
}

/**
 * Return the rectangle with a non-negative size that covers the same area.
 * @param x (f64)
 * @param y (f64)
 * @param rw (f64)
 * @param rh (f64)
 * @return (Rect)
 */
static Rect norm(f64 x, f64 y, f64 rw, f64 rh) {
    return (Rect){(f32)MIN(x, x + rw), (f32)MIN(y, y + rh), (f32)fabs(rw), (f32)fabs(rh)};
}

WEB_OP(CanvasRect, fillRect) {
    FINITE(4);
    CanvasCtx* c = CTX;
    Rect r       = norm(N(0), N(1), N(2), N(3));
    if (rect_empty(r) && !whole_clip(comps[c->st.comp].mode))
        return JS_UNDEFINED;
    ctx_draw(c, mat_rect(cm_f(c->st.m), r), draw_rect, &r);
    return JS_UNDEFINED;
}

WEB_OP(CanvasRect, clearRect) {
    FINITE(4);
    CanvasCtx* c = CTX;
    Rect r       = norm(N(0), N(1), N(2), N(3));
    if (rect_empty(r))
        return JS_UNDEFINED;
    Paint k = paint_color((Color){0, 0, 0, c->opaque ? 1 : 0});
    ctx_begin(c);
    canvas_set_transform(c->cv, cm_f(c->st.m));
    canvas_set_blend(c->cv, BLEND_SRC);
    canvas_set_alpha(c->cv, 1);
    canvas_fill_rect(c->cv, r, &k);
    ctx_drawn(c);
    return JS_UNDEFINED;
}

WEB_OP(CanvasRect, strokeRect) {
    FINITE(4);
    CanvasCtx* c = CTX;
    f64 x = N(0), y = N(1), rw = N(2), rh = N(3);
    Stroke s;
    Path p = {0};
    CMat inv;
    if ((rw == 0 && rh == 0) || !cm_invert(c->st.m, &inv))
        return JS_UNDEFINED;
    path_move(&p, (f32)x, (f32)y);
    path_line(&p, (f32)(x + rw), (f32)y);
    path_line(&p, (f32)(x + rw), (f32)(y + rh));
    path_line(&p, (f32)x, (f32)(y + rh));
    path_close(&p);
    ctx_stroke_of(c, &s);
    stroke_shape(c, &p, &s);
    path_free(&p);
    return JS_UNDEFINED;
}

NUM_ATTR(CanvasPathDrawingStyles, lineWidth, line_width, v > 0)
NUM_ATTR(CanvasPathDrawingStyles, miterLimit, miter, v > 0)
NUM_ATTR(CanvasPathDrawingStyles, lineDashOffset, dash_off, true)
ENUM_ATTR(CanvasPathDrawingStyles, lineCap, cap, CanvasLineCap)
ENUM_ATTR(CanvasPathDrawingStyles, lineJoin, join, CanvasLineJoin)

WEB_OP(CanvasPathDrawingStyles, setLineDash) {
    CState* s = &CTX->st;
    WSeq q    = w->a[0].seq;
    if (q.n > 1u << 20)
        return JS_UNDEFINED;
    for (u32 i = 0; i < q.n; i++)
        if (!isfinite(q.v[i].d) || q.v[i].d < 0)
            return JS_UNDEFINED;
    int n  = (int)(q.n & 1 ? q.n * 2 : q.n);
    f32* d = n ? xreallocarray(NULL, (size_t)n, sizeof *d) : NULL;
    for (int i = 0; i < n; i++)
        d[i] = (f32)q.v[(u32)i % q.n].d;
    free(s->dash);
    s->dash  = d;
    s->ndash = n;
    return JS_UNDEFINED;
}

WEB_OP(CanvasPathDrawingStyles, getLineDash) {
    JSValue a = js_array(w->cx, NULL, 0);
    for (int i = 0; i < CTX->st.ndash; i++)
        js_array_push(w->cx, a, js_number(CTX->st.dash[i]));
    return a;
}

ENUM_ATTR(CanvasTextDrawingStyles, textAlign, align, CanvasTextAlign)
ENUM_ATTR(CanvasTextDrawingStyles, textBaseline, baseline, CanvasTextBaseline)
ENUM_ATTR(CanvasTextDrawingStyles, direction, dir, CanvasDirection)
ENUM_ATTR(CanvasTextDrawingStyles, fontKerning, kerning, CanvasFontKerning)
ENUM_ATTR(CanvasTextDrawingStyles, fontStretch, stretch, CanvasFontStretch)
ENUM_ATTR(CanvasTextDrawingStyles, fontVariantCaps, caps, CanvasFontVariantCaps)
ENUM_ATTR(CanvasTextDrawingStyles, textRendering, rendering, CanvasTextRendering)
