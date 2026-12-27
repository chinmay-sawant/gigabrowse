#include "cssom.h"
#include "cssc.h"

typedef enum { FS_UNLOADED, FS_LOADING, FS_LOADED, FS_ERROR } FaceStatus;

typedef struct Face {
    WebObj o;
    Sheet* sheet;
    Rule* rule;
    bool connected;
    Str family;
    u8 status;
    Font* data;
    JSValue loaded, error, set;
    bool open;
} Face;

typedef VEC(Face*) FaceVec;

typedef struct Wait {
    JSValue promise, faces;
} Wait;

typedef struct Fonts {
    WebTarget t;
    JSValue set;
    VEC(Face*) css, own;
    u32 sig;
    JSValue ready;
    bool ready_open, busy, later;
    FaceVec loading, done, failed;
    VEC(Wait) waits;
} Fonts;

#define FACE ((Face*)w->self)
#define FONTS ((Fonts*)w->self)

/**
 * Tracer of FontFace: promise, error and set.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void face_trace(JSTracer* t, void* p) {
    Face* f = p;
    js_trace(t, f->loaded);
    js_trace(t, f->error);
    js_trace(t, f->set);
}

/**
 * Finalizer of FontFace: release its sheet, family name and font data.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void face_finalize(JSRuntime* rt, void* p) {
    Face* f = p;
    sheet_unref(f->sheet);
    free((char*)f->family.p);
    if (f->data)
        font_unref(f->data);
}

WEB_CLASS(FontFace, .trace = face_trace, .finalize = face_finalize);

/**
 * Return the style engine of the window's page, or NULL when there is none any more.
 * @param w (Web*)
 * @return (StyleEngine*)
 */
static StyleEngine* engine(Web* w) { return !w->dead && w->page ? page_style(w->page) : NULL; }

/**
 * Make the DOMException a failing face rejects with.
 * @param w (Web*)
 * @param name (const char*)
 * @param msg (const char*)
 * @return (JSValue)
 */
static JSValue abort_error(Web* w, const char* name, const char* msg) {
    return web_dom_exception(w, str_c(name), str_c(msg));
}

/**
 * The id moves when the face is registered anew: always ask. 0: it is not registered.
 * @param se (StyleEngine*)
 * @param r (const Rule*)
 * @return (u32)
 */
static u32 face_id(StyleEngine* se, const Rule* r) {
    int n;
    const FontFaceReq* q = style_font_faces(se, &n);
    for (int i = 0; i < n; i++)
        if (style_face_rule(se, i) == r)
            return q[i].id;
    return 0;
}

/**
 * Parse v as descriptor name of the face's rule; false when it is empty or invalid.
 * @param f (Face*)
 * @param name (const char*)
 * @param v (Str)
 * @return (bool)
 */
static bool set_desc(Face* f, const char* name, Str v) {
    return str_trim(v).n && decls_set(rule_decls(f->rule), str_c(name), v, false);
}

/**
 * Return the serialized descriptor name of `this`, or dflt when it is not set.
 * @param w (WCall*)
 * @param name (const char*)
 * @param dflt (const char*)
 * @return (JSValue)
 */
static JSValue get_desc(WCall* w, const char* name, const char* dflt) {
    Buf b = {0};
    decls_get(rule_decls(FACE->rule), str_c(name), &b);
    JSValue v = web_str(w->w, b.n ? buf_str(&b) : str_c(dflt));
    buf_free(&b);
    return v;
}

/**
 * Marking the page dirty asks for a repaint only, and on a page at rest none may come before a
 * frame is due.
 * @param w (Web*)
 * @return (void)
 */
static void want_frame(Web* w) {
    w->fonts_due = true;
    if (w->page)
        page_mark_dirty(w->page);
}

/**
 * Tell the style engine and the page's fonts about changed descriptors of a script-made face.
 * @param f (Face*)
 * @return (void)
 */
static void reregister(Face* f) {
    StyleEngine* se = engine(f->o.w);
    if (!se || f->connected)
        return;
    if (f->set) {
        style_face_add(se, f->rule, true);
        if (f->data)
            fontset_set_font(page_fonts(f->o.w->page), face_id(se, f->rule), f->data);
        else if (f->status != FS_UNLOADED)
            page_font_load(f->o.w->page, face_id(se, f->rule));
    }
    want_frame(f->o.w);
}

/**
 * Setter of a descriptor attribute: SyntaxError when the value does not parse.
 * @param w (WCall*)
 * @param name (const char*)
 * @return (JSValue)
 */
static JSValue change_desc(WCall* w, const char* name) {
    if (!set_desc(FACE, name, w->a[0].s))
        return web_fail(w, "SyntaxError", "Failed to set '%s' to '" STR_FMT "'.", name,
                        STR_ARG(w->a[0].s));
    if (FACE->connected)
        web_sheet_touched(FACE->o.w, NULL);
    else
        reregister(FACE);
    return JS_UNDEFINED;
}

#define FACE_DESC(attr, name, dflt)                                                                \
    WEB_GET(FontFace, attr) { return get_desc(w, name, dflt); }                                    \
    WEB_SET(FontFace, attr) { return change_desc(w, name); }
FACE_DESC(style, "font-style", "normal")
FACE_DESC(weight, "font-weight", "normal")
FACE_DESC(width, "font-stretch", "normal")
FACE_DESC(unicodeRange, "unicode-range", "U+0-10FFFF")
FACE_DESC(featureSettings, "font-feature-settings", "normal")
FACE_DESC(variationSettings, "font-variation-settings", "normal")
FACE_DESC(display, "font-display", "auto")
FACE_DESC(ascentOverride, "ascent-override", "normal")
FACE_DESC(descentOverride, "descent-override", "normal")
FACE_DESC(lineGapOverride, "line-gap-override", "normal")
FACE_DESC(sizeAdjust, "size-adjust", "100%")

/**
 * Set the family of a face from a plain name, which is quoted and escaped; false when refused.
 * @param f (Face*)
 * @param name (Str)
 * @return (bool)
 */
static bool put_family(Face* f, Str name) {
    Buf b = {0};
    buf_putc(&b, '"');
    for (size_t i = 0; i < name.n; i++) {
        u8 c = (u8)name.p[i];
        if (c == '"' || c == '\\') {
            buf_putc(&b, '\\');
            buf_putc(&b, (char)c);
        } else if (c < 0x20 || c == 0x7F)
            buf_printf(&b, "\\%x ", c);
        else
            buf_putc(&b, (char)c);
    }
    buf_putc(&b, '"');
    bool ok = set_desc(f, "font-family", buf_str(&b));
    buf_free(&b);
    if (ok) {
        free((char*)f->family.p);
        f->family = (Str){str_dupz(name), name.n};
    }
    return ok;
}

WEB_GET(FontFace, family) {
    if (!FACE->connected)
        return web_str(w->w, FACE->family);
    Buf b = {0}, o = {0};
    decls_get(rule_decls(FACE->rule), S("font-family"), &b);
    Str s = b.n ? buf_str(&b) : S("");
    if (s.n >= 2 && s.p[0] == '"') {
        s = str_sub(s, 1, s.n - 1);
        for (size_t i = 0; i < s.n; i++) {
            if (s.p[i] == '\\' && i + 1 < s.n)
                i++;
            buf_putc(&o, s.p[i]);
        }
        s = o.n ? buf_str(&o) : S("");
    }
    JSValue v = web_str(w->w, s);
    buf_free(&b);
    buf_free(&o);
    return v;
}

WEB_SET(FontFace, family) {
    if (!put_family(FACE, w->a[0].s))
        return web_fail(w, "SyntaxError", "The family name is not valid.");
    if (FACE->connected)
        web_sheet_touched(FACE->o.w, NULL);
    else
        reregister(FACE);
    return JS_UNDEFINED;
}

/**
 * Settle the `loaded` promise once the status is loaded or error.
 * @param f (Face*)
 * @return (void)
 */
static void face_settle(Face* f) {
    if (!f->open || f->status < FS_LOADED)
        return;
    f->open       = false;
    JSContext* cx = f->o.w->cx;
    if (f->status == FS_LOADED)
        js_resolve(cx, f->loaded, f->o.self);
    else
        js_reject(cx, f->loaded, f->error ? f->error : JS_UNDEFINED);
}

/**
 * Reject handler that does nothing.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ignore(JSCall* c) { return JS_UNDEFINED; }

/**
 * Return the `loaded` promise, made on first use and settled at once if the outcome is known.
 * @param f (Face*)
 * @return (JSValue)
 */
static JSValue face_promise(Face* f) {
    if (f->loaded)
        return f->loaded;
    JSContext* cx = f->o.w->cx;
    f->loaded     = js_promise_new(cx);
    f->open       = true;
    js_promise_then(cx, f->loaded, JS_UNDEFINED, js_function(cx, S(""), ignore, 0, 0, NULL));
    face_settle(f);
    return f->loaded;
}

/**
 * Set the face to error and reject its promise with DOMException name.
 * @param f (Face*)
 * @param name (const char*)
 * @param msg (const char*)
 * @return (void)
 */
static void face_fail(Face* f, const char* name, const char* msg) {
    f->status = FS_ERROR;
    f->error  = abort_error(f->o.w, name, msg);
    face_settle(f);
}

WEB_GET(FontFace, status) {
    static const char* const n[] = {"unloaded", "loading", "loaded", "error"};
    return web_str(w->w, str_c(n[FACE->status & 3]));
}

WEB_GET(FontFace, loaded) { return face_promise(FACE); }

/**
 * Start loading an unloaded face; it fails at once when there is no page or usable source.
 * @param f (Face*)
 * @return (void)
 */
static void face_start(Face* f) {
    StyleEngine* se = engine(f->o.w);
    if (f->status != FS_UNLOADED)
        return;
    if (!se) {
        face_fail(f, "NetworkError", "The font cannot be loaded here.");
        return;
    }
    if (!f->connected && !f->set)
        style_face_add(se, f->rule, false);
    u32 id = face_id(se, f->rule);
    if (!id) {
        face_fail(f, "NetworkError", "A network error occurred.");
        return;
    }
    f->status = FS_LOADING;
    page_font_load(f->o.w->page, id);
    web_keep(f->o.w, f);
    want_frame(f->o.w);
}

WEB_OP(FontFace, load) {
    JSValue p = face_promise(FACE);
    face_start(FACE);
    web_fonts_tick(FACE->o.w);
    return p;
}

WEB_CTOR(FontFace) {
    if (!w->w->doc)
        return web_fail(w, "NotSupportedError", "Fonts cannot be made in workers.");
    Face* f = web_obj_new_ctor(w, sizeof *f);
    if (!f)
        return JS_EXCEPTION;
    f->sheet = sheet_new_font_face(w->w->doc->base_url, w->a[1].kind != WT_STR);
    f->rule  = sheet_rule(f->sheet, 0);
    if (!f->rule)
        return web_fail(w, "SyntaxError", "The font face cannot be made.");
    const WVal* d = w->a[2].dict;
    bool ok       = put_family(f, w->a[0].s);

    static const struct {
        u8 at;
        const char* name;
    } desc[] = {{WD_FontFaceDescriptors_style, "font-style"},
                {WD_FontFaceDescriptors_weight, "font-weight"},
                {WD_FontFaceDescriptors_stretch, "font-stretch"},
                {WD_FontFaceDescriptors_width, "font-stretch"},
                {WD_FontFaceDescriptors_unicodeRange, "unicode-range"},
                {WD_FontFaceDescriptors_featureSettings, "font-feature-settings"},
                {WD_FontFaceDescriptors_variationSettings, "font-variation-settings"},
                {WD_FontFaceDescriptors_display, "font-display"},
                {WD_FontFaceDescriptors_ascentOverride, "ascent-override"},
                {WD_FontFaceDescriptors_descentOverride, "descent-override"},
                {WD_FontFaceDescriptors_lineGapOverride, "line-gap-override"}};

    for (size_t i = 0; i < ARRAY_LEN(desc); i++)
        if (d[desc[i].at].has && d[desc[i].at].kind == WT_STR)
            ok &= set_desc(f, desc[i].name, d[desc[i].at].s);
    if (w->a[1].kind == WT_STR)
        ok &= set_desc(f, "src", w->a[1].s);
    else {
        u8* p;
        size_t n;
        JSArrayType t;
        bool view;
        if (js_buffer_bytes(w->a[1].v, &p, &n, &t, &view))
            f->data = font_load((Str){(char*)p, n}, 0);
        if (ok && f->data)
            f->status = FS_LOADED;
        else
            ok = false;
    }
    if (!ok)
        face_fail(f, "SyntaxError",
                  w->a[1].kind == WT_STR ? "The source or a descriptor is not valid."
                                         : "Could not decode the font data.");
    return f->o.self;
}

/**
 * Tracer of FontFaceSet: the Set, promises, and every face it lists or reports about.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void fonts_trace(JSTracer* t, void* p) {
    Fonts* s = p;
    js_trace(t, s->set);
    js_trace(t, s->ready);
    for (size_t i = 0; i < s->css.n; i++)
        js_trace(t, s->css.p[i]->o.self);
    for (size_t i = 0; i < s->own.n; i++)
        js_trace(t, s->own.p[i]->o.self);
    for (size_t i = 0; i < s->loading.n; i++)
        js_trace(t, s->loading.p[i]->o.self);
    for (size_t i = 0; i < s->done.n; i++)
        js_trace(t, s->done.p[i]->o.self);
    for (size_t i = 0; i < s->failed.n; i++)
        js_trace(t, s->failed.p[i]->o.self);
    for (size_t i = 0; i < s->waits.n; i++) {
        js_trace(t, s->waits.p[i].promise);
        js_trace(t, s->waits.p[i].faces);
    }
}

/**
 * Finalizer of FontFaceSet: free its lists.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void fonts_finalize(JSRuntime* rt, void* p) {
    Fonts* s = p;
    vec_free(&s->css);
    vec_free(&s->own);
    vec_free(&s->loading);
    vec_free(&s->done);
    vec_free(&s->failed);
    vec_free(&s->waits);
}

/**
 * Call the method op of the backing Set with v; an exception is dropped.
 * @param s (Fonts*)
 * @param op (const char*)
 * @param v (JSValue)
 * @return (void)
 */
static void set_op(Fonts* s, const char* op, JSValue v) {
    JSContext* cx = s->t.o.w->cx;
    js_call(cx, js_get(cx, s->set, str_c(op)), s->set, 1, &v);
    if (js_has_exception(cx))
        js_take_exception(cx);
}

/**
 * Tell whether a rule's face belongs to script by now, which adds and removes it by itself.
 * @param s (const Fonts*)
 * @param r (const Rule*)
 * @return (bool)
 */
static bool is_scripts(const Fonts* s, const Rule* r) {
    const Web* w = s->t.o.w;
    for (size_t k = 0; k < s->own.n; k++)
        if (s->own.p[k]->rule == r)
            return true;
    for (size_t k = 0; k < w->keep.n; k++)
        if (w->keep.p[k]->iface == WI_FontFace && !((Face*)w->keep.p[k])->connected &&
            ((Face*)w->keep.p[k])->rule == r)
            return true;
    return false;
}

/**
 * Return the FontFace of an @font-face rule, the present one if there is one.
 * @param s (Fonts*)
 * @param r (Rule*)
 * @param from (size_t*) where to look first: mostly the order stays, so after the last hit
 * @return (Face*)
 */
static Face* face_of_rule(Fonts* s, Rule* r, size_t* from) {
    for (size_t k = 0; k < s->css.n; k++) {
        size_t at = (*from + k) % s->css.n;
        if (s->css.p[at] && s->css.p[at]->rule == r) {
            *from = at + 1;
            return s->css.p[at];
        }
    }
    Face* f  = web_obj_new(s->t.o.w, WI_FontFace, sizeof *f);
    f->rule  = r;
    f->sheet = rule_sheet(r);
    sheet_ref(f->sheet);
    f->connected = true;
    return f;
}

/**
 * Brings the faces of the page's rules up to date. The Set lists them first.
 * @param s (Fonts*)
 * @return (void)
 */
static void fonts_sync(Fonts* s) {
    Web* w        = s->t.o.w;
    JSContext* cx = w->cx;
    if (!s->set)
        s->set = js_map_new(cx, true);
    if (engine(w))
        page_update_style(w->page);
    StyleEngine* se = engine(w);
    if (!se)
        return;
    int n;
    const FontFaceReq* q = style_font_faces(se, &n);
    u32 sig              = 2166136261u;
    for (int i = 0; i < n; i++)
        sig = (sig ^ q[i].id) * 16777619u;
    if (sig == s->sig)
        return;
    s->sig          = sig;
    VEC(Face*) next = {0};
    size_t from     = 0;
    JSValue hold    = js_array(cx, NULL, 0);
    for (int i = 0; i < n; i++) {
        Rule* r = style_face_rule(se, i);
        if (!r || !rule_sheet(r) || is_scripts(s, r))
            continue;
        Face* f = face_of_rule(s, r, &from);
        js_array_push(cx, hold, f->o.self);
        vec_push(&next, f);
        style_font_faces(se, &n);
    }
    if (s->css.n || next.n) {
        JSValue none = JS_UNDEFINED;
        js_call(cx, js_get(cx, s->set, S("clear")), s->set, 0, &none);
        for (size_t i = 0; i < next.n; i++)
            set_op(s, "add", next.p[i]->o.self);
        for (size_t i = 0; i < s->own.n; i++)
            set_op(s, "add", s->own.p[i]->o.self);
    }
    vec_free(&s->css);
    memcpy(&s->css, &next, sizeof next);
    __asm__ volatile("" : : "r"(hold));
}

/**
 * Give the backing Set of a FontFaceSet, up to date with the page's rules.
 * @param self (void*)
 * @return (JSValue*)
 */
static JSValue* fonts_set(void* self) {
    fonts_sync(self);
    return &((Fonts*)self)->set;
}

WEB_CLASS(FontFaceSet, .trace = fonts_trace, .finalize = fonts_finalize, .backing = fonts_set);
WEB_EXPOSE(FontFaceSetLoadEvent)
static const char fonts_key;

WEB_GET(FontFaceSource, fonts) {
    if (!web_is_a(w->iface - web_ifaces, WI_Node))
        return JS_UNDEFINED;
    Web* x     = web_of_node(NODE);
    JSValue at = *web_same(x, NODE, WI_Node, &fonts_key);
    if (at)
        return at;
    Fonts* s                                = web_obj_new(x, WI_FontFaceSet, sizeof *s);
    *web_same(x, NODE, WI_Node, &fonts_key) = s->t.o.self;
    return s->t.o.self;
}

/**
 * Tell whether f is among the n faces at p.
 * @param p (Face* const*)
 * @param n (size_t)
 * @param f (const Face*)
 * @return (bool)
 */
static bool has_face(Face* const* p, size_t n, const Face* f) {
    for (size_t i = 0; i < n; i++)
        if (p[i] == f)
            return true;
    return false;
}

WEB_OP(FontFaceSet, add) {
    Fonts* s = FONTS;
    Face* f  = w->a[0].p;
    fonts_sync(s);
    if (has_face(s->own.p, s->own.n, f) || has_face(s->css.p, s->css.n, f))
        return w->this_val;
    if (f->connected)
        return web_fail(w, "InvalidModificationError", "Cannot add a CSS-connected FontFace.");
    vec_push(&s->own, f);
    f->set = s->t.o.self;
    set_op(s, "add", f->o.self);
    if (f->status != FS_ERROR)
        reregister(f);
    return w->this_val;
}

/**
 * Remove script-added face i from the set; a load under way goes on without it.
 * @param s (Fonts*)
 * @param i (size_t)
 * @return (void)
 */
static void take_out(Fonts* s, size_t i) {
    Face* f         = s->own.p[i];
    StyleEngine* se = engine(s->t.o.w);
    vec_remove(&s->own, i);
    set_op(s, "delete", f->o.self);
    f->set = 0;
    if (se && f->status == FS_LOADING) {
        style_face_add(se, f->rule, false);
        page_font_load(s->t.o.w->page, face_id(se, f->rule));
    } else if (se)
        style_face_remove(se, f->rule);
    if (se)
        want_frame(s->t.o.w);
}

WEB_OP(FontFaceSet, delete) {
    Fonts* s = FONTS;
    for (size_t i = 0; i < s->own.n; i++)
        if (s->own.p[i] == w->a[0].p) {
            take_out(s, i);
            return JS_TRUE;
        }
    return JS_FALSE;
}

WEB_OP(FontFaceSet, clear) {
    while (FONTS->own.n)
        take_out(FONTS, FONTS->own.n - 1);
    return JS_UNDEFINED;
}

WEB_GET(FontFaceSet, status) { return web_str(w->w, FONTS->busy ? S("loading") : S("loaded")); }

/**
 * Tell whether the document is parsed; `ready` must not resolve before.
 * @param w (Web*)
 * @return (bool)
 */
static bool settled(Web* w) { return !w->page || !str_eq(page_ready_state(w->page), S("loading")); }

WEB_GET(FontFaceSet, ready) {
    Fonts* s = FONTS;
    Web* x   = s->t.o.w;
    if (s->ready)
        return s->ready;
    s->ready      = js_promise_new(x->cx);
    s->ready_open = true;
    web_keep(x, s);
    if (x->page && !x->dead)
        want_frame(x);
    else {
        s->ready_open = false;
        js_resolve(x->cx, s->ready, s->t.o.self);
    }
    return s->ready;
}

/**
 * "Find the matching font faces": 0 for a syntax error. Appends to out without repeating any.
 * @param w (WCall*)
 * @param s (Fonts*)
 * @param font (Str)
 * @param text (Str)
 * @param out (FaceVec*)
 * @return (bool)
 */
static bool matching(WCall* w, Fonts* s, Str font, Str text, FaceVec* out) {
    Web* x            = s->t.o.w;
    StyleEngine* se   = engine(x);
    ComputedStyle* cs = NULL;
    if (!css_parse_font_shorthand(font, NULL, &cs)) {
        if (cs)
            style_unref(cs);
        web_fail(w, "SyntaxError", "Could not resolve '" STR_FMT "' as a font.", STR_ARG(font));
        return false;
    }
    fonts_sync(s);
    if (se) {
        FontDesc d;
        font_desc_of(cs, &d);
        u32 ids[64], last = 0, seen = 0;
        int n;
        const FontFaceReq* q = style_font_faces(se, &n);
        for (const char *p = text.p, *end = p + text.n; p < end && seen < 10000; seen++) {
            u32 cp = utf8_next(&p, end);
            int c  = cp == last ? 0 : fontset_match(page_fonts(x->page), &d, cp, ids, 64);
            last   = cp;
            for (int k = 0; k < c; k++)
                for (int i = 0; i < n; i++)
                    if (q[i].id == ids[k]) {
                        const Rule* r = style_face_rule(se, i);
                        Face* f       = NULL;
                        for (size_t m = 0; m < s->css.n && !f; m++)
                            if (s->css.p[m]->rule == r)
                                f = s->css.p[m];
                        for (size_t m = 0; m < s->own.n && !f; m++)
                            if (s->own.p[m]->rule == r)
                                f = s->own.p[m];
                        if (f && !has_face(out->p, out->n, f))
                            vec_push(out, f);
                        break;
                    }
        }
    }
    style_unref(cs);
    return true;
}

/**
 * Take over the load state of the face from the page's fonts, and settle its promise.
 * @param f (Face*)
 * @return (void)
 */
static void face_look(Face* f) {
    StyleEngine* se = engine(f->o.w);
    if (!se || f->status >= FS_LOADED)
        return;
    u32 id = face_id(se, f->rule);
    int st = id ? page_font_state(f->o.w->page, id) : f->status == FS_LOADING ? 3 : 0;
    if (st == 1)
        f->status = FS_LOADING;
    else if (st == 2) {
        f->status = FS_LOADED;
        face_settle(f);
    } else if (st == 3)
        face_fail(f, "NetworkError", "A network error occurred.");
}

WEB_OP(FontFaceSet, check) {
    FaceVec v = {0};
    if (!matching(w, FONTS, w->a[0].s, w->a[1].s, &v))
        return JS_EXCEPTION;
    bool ok = true;
    for (size_t i = 0; i < v.n; i++) {
        face_look(v.p[i]);
        ok &= v.p[i]->status == FS_LOADED;
    }
    vec_free(&v);
    return js_bool(ok);
}

WEB_OP(FontFaceSet, load) {
    Fonts* s      = FONTS;
    JSContext* cx = s->t.o.w->cx;
    FaceVec v     = {0};
    if (!matching(w, s, w->a[0].s, w->a[1].s, &v))
        return JS_EXCEPTION;
    JSValue all = js_array(cx, NULL, 0), p = js_promise_new(cx);
    for (size_t i = 0; i < v.n; i++)
        js_array_push(cx, all, v.p[i]->o.self);
    for (size_t i = 0; i < v.n; i++) {
        face_look(v.p[i]);
        face_start(v.p[i]);
    }
    vec_push(&s->waits, ((Wait){p, all}));
    web_keep(s->t.o.w, s);
    vec_free(&v);
    if (!s->t.o.w->dead && s->t.o.w->page)
        want_frame(s->t.o.w);
    web_fonts_tick(s->t.o.w);
    return p;
}

/**
 * Dispatch a FontFaceSetLoadEvent of this type at the set; v may be NULL for no faces.
 * @param s (Fonts*)
 * @param type (const char*)
 * @param v (const FaceVec*)
 * @return (void)
 */
static void fire(Fonts* s, const char* type, const FaceVec* v) {
    Web* w    = s->t.o.w;
    JSValue a = js_array(w->cx, NULL, 0);
    for (size_t i = 0; v && i < v->n; i++)
        js_array_push(w->cx, a, v->p[i]->o.self);
    WebEvent* e = web_event_new(w, WI_FontFaceSetLoadEvent, str_c(type), (EventInit){0});
    web_event_set(e, "fontfaces", web_frozen(w, a));
    web_dispatch(w, s->t.o.self, e);
}

/**
 * Task: dispatch `loading` at the FontFaceSet in data.
 * @param w (Web*)
 * @param data (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void fire_loading(Web* w, JSValue data, void* ud) {
    Fonts* s = web_unwrap(data, WI_FontFaceSet);
    if (s && !w->dead)
        fire(s, "loading", NULL);
}

/**
 * Task: dispatch `loadingdone`, then `loadingerror` if some failed; data: [set, loaded, failed].
 * @param w (Web*)
 * @param data (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void fire_done(Web* w, JSValue data, void* ud) {
    Fonts* s = web_unwrap(js_get_index(w->cx, data, 0), WI_FontFaceSet);
    if (!s || w->dead)
        return;
    for (int k = 0; k < 2; k++) {
        JSValue a = js_get_index(w->cx, data, (u32)k + 1);
        FaceVec v = {0};
        for (i64 i = 0, n = js_length(w->cx, a); i < n; i++)
            vec_push(&v, (Face*)web_unwrap(js_get_index(w->cx, a, (u32)i), WI_FontFace));
        if (!k || v.n)
            fire(s, k ? "loadingerror" : "loadingdone", &v);
        vec_free(&v);
        if (w->dead)
            return;
    }
}

/**
 * Make a JS array of the FontFace objects in v.
 * @param w (Web*)
 * @param v (const FaceVec*)
 * @return (JSValue)
 */
static JSValue face_array(Web* w, const FaceVec* v) {
    JSValue a = js_array(w->cx, NULL, 0);
    for (size_t i = 0; i < v->n; i++)
        js_array_push(w->cx, a, v->p[i]->o.self);
    return a;
}

/**
 * Task: check the fonts again and ask for a frame, while the document is being parsed.
 * @param w (Web*)
 * @param data (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void look_again(Web* w, JSValue data, void* ud) {
    Fonts* s = web_unwrap(data, WI_FontFaceSet);
    if (s)
        s->later = false;
    if (s && !w->dead) {
        if (w->page)
            page_mark_dirty(w->page);
        web_fonts_tick(w);
    }
}

/**
 * Start to load the listed faces that need it: note them, and fire `loading` for the first.
 * @param s (Fonts*)
 * @return (void)
 */
static void note_loading(Fonts* s) {
    Web* w = s->t.o.w;
    for (int k = 0; k < 2; k++)
        for (size_t i = 0; i < (k ? s->own.n : s->css.n); i++) {
            Face* f = k ? s->own.p[i] : s->css.p[i];
            face_look(f);
            if (f->status != FS_LOADING || has_face(s->loading.p, s->loading.n, f))
                continue;
            vec_push(&s->loading, f);
            if (s->busy)
                continue;
            s->busy = true;
            web_keep(w, s);
            if (!s->ready_open && s->ready)
                s->ready = 0;
            web_post_task(w, fire_loading, s->t.o.self, NULL, 0);
        }
}

/**
 * Settle the promises of load() calls whose faces have all loaded, or one of them has failed.
 * @param s (Fonts*)
 * @return (void)
 */
static void settle_waits(Fonts* s) {
    JSContext* cx = s->t.o.w->cx;
    for (size_t i = 0; i < s->waits.n; i++) {
        Wait x    = s->waits.p[i];
        bool open = false;
        Face* bad = NULL;
        for (i64 k = 0, n = js_length(cx, x.faces); k < n; k++) {
            Face* f = web_unwrap(js_get_index(cx, x.faces, (u32)k), WI_FontFace);
            if (!f)
                continue;
            if (f->status == FS_ERROR && !bad)
                bad = f;
            open |= f->status < FS_LOADED;
        }
        if (!bad && open)
            continue;
        vec_remove(&s->waits, i);
        i--;
        if (bad)
            js_reject(cx, x.promise, bad->error ? bad->error : JS_UNDEFINED);
        else
            js_resolve(cx, x.promise, x.faces);
    }
}

/**
 * "Switch the FontFaceSet to loading or loaded": follow all faces, settle promises, post events.
 * @param s (Fonts*)
 * @return (void)
 */
static void fonts_look(Fonts* s) {
    Web* w = s->t.o.w;
    fonts_sync(s);
    note_loading(s);
    for (size_t i = s->loading.n; i-- > 0;) {
        Face* f = s->loading.p[i];
        face_look(f);
        if (f->status == FS_LOADING)
            continue;
        vec_remove(&s->loading, i);
        if (f->status == FS_LOADED)
            vec_push(&s->done, f);
        else
            vec_push(&s->failed, f);
    }
    settle_waits(s);
    if (!s->loading.n && settled(w)) {
        if (s->busy) {
            s->busy      = false;
            JSValue d[3] = {s->t.o.self, face_array(w, &s->done), face_array(w, &s->failed)};
            web_post_task(w, fire_done, js_array(w->cx, d, 3), NULL, 0);
            s->done.n = s->failed.n = 0;
        }
        if (s->ready_open) {
            s->ready_open = false;
            js_resolve(w->cx, s->ready, s->t.o.self);
        }
        if (!s->waits.n)
            web_unkeep(w, s);
    } else if (!s->loading.n && !s->later && (s->ready_open || s->busy)) {
        s->later = true;
        web_post_task(w, look_again, s->t.o.self, NULL, 16);
    }
}

/**
 * Follow the faces that load on their own, then the document's FontFaceSet if it was used.
 * @param w (Web*)
 * @return (void)
 */
static void fonts_tick(Web* w) {
    for (size_t i = w->keep.n; i-- > 0;)
        if (i < w->keep.n && w->keep.p[i]->iface == WI_FontFace) {
            Face* f = (Face*)w->keep.p[i];
            face_look(f);
            if (f->status < FS_LOADED)
                continue;
            web_unkeep(w, f);
            if (!f->connected && !f->set && engine(w))
                style_face_remove(engine(w), f->rule);
        }
    if (!nodex_get(&w->doc->n))
        return;
    Fonts* s = web_unwrap(*web_same(w, w->doc, WI_Node, &fonts_key), WI_FontFaceSet);
    if (s)
        fonts_look(s);
}

/**
 * Bring FontFace objects and document.fonts up to date with what the page has loaded.
 * @param w (Web*)
 * @return (void)
 */
void web_own_fonts_tick(Web* w) {
    if (w->dead || !w->page || !w->doc)
        return;
    w->fonts_due = false;
    web_enter(w);
    fonts_tick(w);
    web_leave(w);
}
