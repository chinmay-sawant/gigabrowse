#include "canvas.h"
#include "fetch.h"
#define OFF ((OffCanvas*)w->self)

static const char ctx_key, off_key;

/**
 * Read the width and height attributes, 300 by 150 when missing or invalid.
 * @param e (const Element*)
 * @param w (u32*)
 * @param h (u32*)
 * @return (void)
 */
void canvas_dims(const Element* e, u32* w, u32* h) {
    static const u32 dflt[2] = {300, 150};
    Atom name[2]             = {A_width, A_height};
    u32* to[2]               = {w, h};
    for (int i = 0; i < 2; i++) {
        i64 v;
        *to[i] =
            web_parse_long(el_get(e, name[i]), &v) && v >= 0 && v <= INT32_MAX ? (u32)v : dflt[i];
    }
}

/**
 * Return the hidden slot for key on a canvas element, 0 inside when unset.
 * @param e (Element*)
 * @param key (const void*)
 * @return (JSValue*)
 */
static JSValue* el_slot(Element* e, const void* key) {
    return web_same(web_of_node(&e->n), &e->n, WI_HTMLCanvasElement, key);
}

/**
 * Return the context behind a wrapper of any context interface, or NULL.
 * @param v (JSValue)
 * @return (CanvasCtx*)
 */
static CanvasCtx* ctx_of_js(JSValue v) {
    WebIfaceId id = v ? web_iface_of(v) : WI_NONE;
    return id == WI_CanvasRenderingContext2D || id == WI_OffscreenCanvasRenderingContext2D ||
                   id == WI_ImageBitmapRenderingContext || id == WI_WebGLRenderingContext ||
                   id == WI_WebGL2RenderingContext || id == WI_GPUCanvasContext
               ? OP(v)
               : NULL;
}

/**
 * Return the context of an OffscreenCanvas, or NULL.
 * @param o (const OffCanvas*)
 * @return (CanvasCtx*)
 */
CanvasCtx* off_ctx(const OffCanvas* o) { return ctx_of_js(o->ctx); }

/**
 * Return the context shown by a canvas element, its own or a transferred one, or NULL.
 * @param e (Element*)
 * @return (CanvasCtx*)
 */
CanvasCtx* canvas_ctx(Element* e) {
    if (!nodex_get(&e->n))
        return NULL;
    CanvasCtx* c = ctx_of_js(*el_slot(e, &ctx_key));
    if (c)
        return c;
    JSValue o = *el_slot(e, &off_key);
    return o ? off_ctx(OP(o)) : NULL;
}

/**
 * Return the element that a context shows in, or NULL when it has none or that is gone.
 * @param c (const CanvasCtx*)
 * @return (Element*)
 */
Element* ctx_el(const CanvasCtx* c) {
    return (Element*)web_unwrap_node(c->placeholder ? c->placeholder : c->host);
}

/**
 * Make the page show surface s for the element; s stays owned by the context.
 * @param c (CanvasCtx*)
 * @param s (Surface*)
 * @return (void)
 */
static void show(CanvasCtx* c, Surface* s) {
    Element* e = ctx_el(c);
    if (!e)
        return;
    Web* w = web_of_node(&e->n);
    if (w && w->page && !w->dead)
        page_set_canvas(w->page, e, s);
    c->shown = e->n.doc;
}

/**
 * Ask for a repaint of the element after the bitmap changed.
 * @param c (CanvasCtx*)
 * @return (void)
 */
void ctx_drawn(CanvasCtx* c) {
    if (c->off && c->off->link)
        off_drawn(c->off);
    Element* e = ctx_el(c);
    if (!e)
        return;
    if (UNLIKELY(c->shown != e->n.doc))
        show(c, c->s);
    if (e->n.in_document)
        page_canvas_changed(c->o.w->page, e);
    if (UNLIKELY(c->captured))
        canvas_capture_soon(e);
}

/**
 * Replace the bitmap by s, which the context takes over, and free the old one.
 * @param c (CanvasCtx*)
 * @param s (Surface*)
 * @return (void)
 */
void ctx_put(CanvasCtx* c, Surface* s) {
    if (canvas_deferred(c->cv))
        canvas_settle();
    Surface* old = c->s;
    c->s         = s;
    if (s) {
        c->w = s->w;
        c->h = s->h;
    }
    show(c, s);
    if (old)
        surface_free(old);
}

/**
 * Give the context a transparent bitmap of w by h pixels and the default state.
 * @param c (CanvasCtx*)
 * @param w (int)
 * @param h (int)
 * @return (void)
 */
void ctx_resize(CanvasCtx* c, int w, int h) {
    if (c->is_gl) {
        gl_resized(c, w, h);
        return;
    }
    if (c->is_gpu) {
        gpu_resized(c, w, h);
        return;
    }
    ctx_sync(c);
    canvas_settle_fluid();
    c->clean = true;
    if (c->s && c->s->w == w && c->s->h == h && c->is2d)
        for (int y = 0; y < h; y++)
            memset(c->s->px + (size_t)y * (size_t)c->s->stride, 0, (size_t)w * 4);
    else {
        ctx_put(c, w > 0 && h > 0 && c->is2d ? surface_new(w, h) : NULL);
        c->w = w;
        c->h = h;
    }
    if (c->s)
        c->s->inked = false;
    if (c->is2d)
        ctx2d_reset(c);
    ctx_drawn(c);
}

/**
 * Hand the pixels to the caller and leave an empty bitmap; NULL when there are none.
 * @param c (CanvasCtx*)
 * @return (Surface*)
 */
Surface* ctx_take(CanvasCtx* c) {
    if (!c->s)
        return NULL;
    ctx_sync(c);
    canvas_settle_fluid();
    if (!c->is2d) {
        Surface* s = c->s;
        c->s       = NULL;
        if (c->is_gl)
            gl_taken(c);
        show(c, NULL);
        return s;
    }
    Surface* n = surface_new(c->s->w, c->s->h);
    if (!n)
        return NULL;
    Surface t = *n;
    *n        = *c->s;
    *c->s     = t;
    if (c->opaque)
        for (int y = 0; y < c->h; y++)
            for (int x = 0; x < c->w; x++)
                c->s->px[(size_t)y * (size_t)c->s->stride + (size_t)x] = 0xFF000000u;
    ctx_drawn(c);
    return n;
}

/**
 * Mark the canvas, the placeholder and what the 2D state refers to.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void ctx_trace(JSTracer* t, void* p) {
    CanvasCtx* c = p;
    if (c->host)
        js_trace(t, c->host);
    if (c->placeholder)
        js_trace(t, c->placeholder);
    if (c->is2d)
        ctx2d_trace(t, c);
}

/**
 * Free the drawing state and the bitmap of a collected context.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void ctx_finalize(JSRuntime* rt, void* p) {
    CanvasCtx* c = p;
    if (c->is2d)
        ctx2d_free(c);
    if (c->s)
        surface_free(c->s);
}

WEB_CLASS(CanvasRenderingContext2D, .trace = ctx_trace, .finalize = ctx_finalize);
WEB_CLASS(OffscreenCanvasRenderingContext2D, .trace = ctx_trace, .finalize = ctx_finalize);
WEB_CLASS(ImageBitmapRenderingContext, .trace = ctx_trace, .finalize = ctx_finalize);

/**
 * Return the index of an IDL dictionary in web_dicts by its name, or -1.
 * @param name (const char*)
 * @return (int)
 */
int canvas_dict(const char* name) {
    for (int i = 0; web_dicts[i].name; i++)
        if (!strcmp(web_dicts[i].name, name))
            return i;
    return -1;
}

/**
 * Tell whether a context draws with the graphics chip.
 * @param c (const CanvasCtx*)
 * @return (bool)
 */
static bool gl_or_gpu(const CanvasCtx* c) { return c->is_gl || c->is_gpu; }

/**
 * The getContext algorithm. slot: where the context of this canvas is kept.
 * @param w (WCall*)
 * @param slot (JSValue*)
 * @param two_d (bool)
 * @param bitmap (bool)
 * @param id2d (WebIfaceId)
 * @param el (Element*)
 * @param off (OffCanvas*)
 * @param dw (u64)
 * @param dh (u64)
 * @return (JSValue)
 */
static JSValue get_context(WCall* w, JSValue* slot, bool two_d, bool bitmap, WebIfaceId id2d,
                           Element* el, OffCanvas* off, u64 dw, u64 dh) {
    CanvasCtx* c = ctx_of_js(*slot);
    if (!two_d && !bitmap)
        return JS_NULL;
    if (c)
        return c->is2d == two_d && !gl_or_gpu(c) ? *slot : JS_NULL;
    const WVal* d = NULL;
    WVal conv;
    if (two_d) {
        static int dict = -1;
        if (dict < 0)
            dict = canvas_dict("CanvasRenderingContext2DSettings");
        WebType t = {.kind = WT_DICT, .ref = (u16)dict};
        JSValue o = w->a[1].v;
        if (dict >= 0) {
            if (!web_convert(w, js_is_object(o) ? o : JS_UNDEFINED, &t, &conv, NULL))
                return JS_EXCEPTION;
            d = conv.dict;
        }
        *slot = el ? *el_slot(el, &ctx_key) : off->ctx;
        c     = ctx_of_js(*slot);
        if (el ? *el_slot(el, &off_key) != 0 : off->detached)
            return web_fail(w, "InvalidStateError", "The canvas was transferred.");
        if (c)
            return c->is2d ? *slot : JS_NULL;
    }
    c       = web_obj_new(w->w, two_d ? id2d : WI_ImageBitmapRenderingContext, sizeof *c);
    *slot   = c->o.self;
    c->host = w->this_val;
    c->off  = off;
    if (off && off->placeholder)
        c->placeholder = off->placeholder;
    c->clean        = true;
    Element* shower = ctx_el(c);
    c->captured     = shower && canvas_captured(shower);
    if (two_d) {
        ctx2d_init(c);
        if (d) {
            c->opaque        = !d[WD_CanvasRenderingContext2DSettings_alpha].b;
            c->desync        = d[WD_CanvasRenderingContext2DSettings_desynchronized].b;
            c->frequent      = d[WD_CanvasRenderingContext2DSettings_willReadFrequently].b;
            c->cspace        = (u8)d[WD_CanvasRenderingContext2DSettings_colorSpace].e;
            const WVal* tone = &d[WD_CanvasRenderingContext2DSettings_toneMapping];
            c->tone          = tone->has && tone->kind == WT_DICT
                                   ? (u8)tone->dict[WD_CanvasToneMapping_mode].e
                                   : 0;
        }
    }
    ctx_resize(c, (int)MIN(dw, INT32_MAX), (int)MIN(dh, INT32_MAX));
    return c->o.self;
}

/**
 * Return the WebGL context of a canvas, a new one if it has none yet.
 * @param w (WCall*)
 * @param slot (JSValue*) where the context of this canvas is kept
 * @param webgl2 (bool)
 * @param el (Element*)
 * @param off (OffCanvas*)
 * @param dw (u64)
 * @param dh (u64)
 * @return (JSValue)
 */
static JSValue get_webgl(WCall* w, JSValue* slot, bool webgl2, Element* el, OffCanvas* off, u64 dw,
                         u64 dh) {
    static int dict = -1;
    if (*slot)
        return web_iface_of(*slot) ==
                       (webgl2 ? WI_WebGL2RenderingContext : WI_WebGLRenderingContext)
                   ? *slot
                   : JS_NULL;
    if (dict < 0)
        dict = canvas_dict("WebGLContextAttributes");
    const WebType t = {.kind = WT_DICT, .ref = (u16)dict};
    WVal conv;
    if (!web_convert(w, js_is_object(w->a[1].v) ? w->a[1].v : JS_UNDEFINED, &t, &conv, NULL))
        return JS_EXCEPTION;
    *slot = el ? *el_slot(el, &ctx_key) : off->ctx;
    if (el ? *el_slot(el, &off_key) != 0 : off->detached)
        return web_fail(w, "InvalidStateError", "The canvas was transferred.");
    if (*slot)
        return JS_NULL;
    const JSValue made = gl_context_new(w, webgl2, conv.dict, off, dw, dh);
    if (!js_is_null(made))
        *slot = made;
    return made;
}

/**
 * Return the WebGPU context of a canvas, a new one if it has none yet.
 * @param w (WCall*)
 * @param slot (JSValue*) where the context of this canvas is kept
 * @param off (OffCanvas*)
 * @param dw (u64)
 * @param dh (u64)
 * @return (JSValue)
 */
static JSValue get_webgpu(WCall* w, JSValue* slot, OffCanvas* off, u64 dw, u64 dh) {
    if (*slot)
        return web_iface_of(*slot) == WI_GPUCanvasContext ? *slot : JS_NULL;
    if (!w->w->secure || !wg_on())
        return JS_NULL;
    return *slot = gpu_context_new(w, off, dw, dh);
}

/**
 * Give an OffscreenCanvas that goes to another thread a context which shows in its element what
 * comes from there.
 * @param w (Web*)
 * @param o (OffCanvas*)
 * @return (CanvasCtx*) owned by o
 */
CanvasCtx* canvas_seat_new(Web* w, OffCanvas* o) {
    CanvasCtx* c   = web_obj_new(w, WI_ImageBitmapRenderingContext, sizeof *c);
    o->ctx         = c->o.self;
    c->host        = o->t.o.self;
    c->placeholder = o->placeholder;
    c->clean       = true;
    return c;
}

/**
 * Show a picture that came from another thread.
 * @param c (CanvasCtx*) of canvas_seat_new
 * @param s (Surface*) taken over; may be NULL
 * @param clean (bool)
 * @return (Surface*) the one shown until now, the caller's from here on
 */
Surface* canvas_seat_show(CanvasCtx* c, Surface* s, bool clean) {
    canvas_settle_fluid();
    Surface* old = c->s;
    c->s         = NULL;
    c->clean     = clean;
    ctx_put(c, s);
    ctx_drawn(c);
    return old;
}

/**
 * Append s as JPEG, or PNG for every other type, and set *mime; false on failure.
 * @param s (const Surface*)
 * @param type (Str)
 * @param quality (const WVal*)
 * @param out (Buf*)
 * @param mime (const char**)
 * @return (bool)
 */
static bool encode_as(const Surface* s, Str type, const WVal* quality, Buf* out,
                      const char** mime) {
    f64 q = quality && js_is_number(quality->v) ? js_as_number(quality->v) : -1;
    if (str_ieq(type, S("image/jpeg"))) {
        *mime      = "image/jpeg";
        Surface* o = surface_copy(s, 0, 0, s->w, s->h);
        if (!o)
            return false;
        for (size_t i = 0, n = (size_t)o->stride * (size_t)o->h; i < n; i++)
            o->px[i] |= 0xFF000000u;
        bool ok = jpeg_encode(o, q >= 0 && q <= 1 ? (int)lround(q * 100) : 92, out);
        surface_free(o);
        return ok;
    }
    *mime = "image/png";
    return png_encode(s, out);
}

/**
 * Append a canvas as script may read it, encoded as by encode_as.
 * @param w (Web*)
 * @param s (const Surface*)
 * @param type (Str)
 * @param quality (const WVal*)
 * @param out (Buf*)
 * @param mime (const char**)
 * @return (bool)
 */
static bool encode(Web* w, const Surface* s, Str type, const WVal* quality, Buf* out,
                   const char** mime) {
    Surface* own = surface_masked(w, s, 0, 0, s->w, s->h);
    bool ok      = encode_as(own ? own : s, type, quality, out, mime);
    surface_free(own);
    return ok;
}

/**
 * Create a Blob through the global constructor; null when script broke or removed it.
 * @param w (Web*)
 * @param bytes (Str)
 * @param type (Str)
 * @return (JSValue)
 */
JSValue canvas_new_blob(Web* w, Str bytes, Str type) {
    JSContext* cx = w->cx;
    JSValue f     = js_get(cx, js_global(cx), S("Blob"));
    if (!js_is_constructor(f))
        return JS_NULL;
    JSValue part = js_arraybuffer(cx, bytes.p, bytes.n), o = js_object(cx),
            a[2] = {js_array(cx, &part, 1), o};
    js_set(cx, o, S("type"), web_str(w, type));
    JSValue b = js_construct(cx, f, 2, a);
    if (js_is_exception(b)) {
        js_take_exception(cx);
        return JS_NULL;
    }
    return b;
}

/**
 * Borrow the bytes of a Blob or File; false when v is neither.
 * @param v (JSValue)
 * @param bytes (Str*)
 * @return (bool)
 */
bool canvas_blob_bytes(JSValue v, Str* bytes) {
    WebIfaceId id = web_iface_of(v);
    if (id == WI_NONE ||
        (strcmp(web_ifaces[id].name, "Blob") && strcmp(web_ifaces[id].name, "File")))
        return false;
    *bytes = blob_bytes(OP(v));
    return true;
}

/**
 * Return the pixels to export or NULL; a blank bitmap made for it is in *own, to be freed.
 * @param e (Element*)
 * @param own (Surface**)
 * @return (Surface*)
 */
static Surface* element_bitmap(Element* e, Surface** own) {
    CanvasCtx* c = canvas_ctx(e);
    u32 cw, ch;
    *own = NULL;
    ctx_sync(c);
    if (c && c->s)
        return c->s;
    canvas_dims(e, &cw, &ch);
    if (!cw || !ch || cw > 32767 || ch > 32767 || (c && c->is2d))
        return NULL;
    return *own = surface_new((int)cw, (int)ch);
}

static const char* const tainted = "Tainted canvases may not be exported.";

WEB_OP(HTMLCanvasElement, toDataURL) {
    CanvasCtx* c = canvas_ctx(ELEM);
    if (c && !c->clean)
        return web_fail(w, "SecurityError", "%s", tainted);
    Surface *own, *s = element_bitmap(ELEM, &own);
    Buf b = {0}, o = {0};
    const char* mime;
    if (!s || !encode(w->w, s, w->a[0].s, &w->a[1], &b, &mime))
        buf_puts(&o, S("data:,"));
    else {
        buf_printf(&o, "data:%s;base64,", mime);
        web_base64(buf_str(&b), &o);
    }
    JSValue r = web_str(w->w, buf_str(&o));
    if (own)
        surface_free(own);
    buf_free(&b);
    buf_free(&o);
    return r;
}

/**
 * Task of toBlob(): call the callback d[0] with the blob d[1].
 * @param w (Web*)
 * @param d (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void blob_ready(Web* w, JSValue d, void* ud) {
    JSValue blob = js_get_index(w->cx, d, 1), fn = js_get_index(w->cx, d, 0);
    web_enter(w);
    web_call_report(w, fn, JS_UNDEFINED, 1, &blob);
    web_leave(w);
}

WEB_OP(HTMLCanvasElement, toBlob) {
    CanvasCtx* c = canvas_ctx(ELEM);
    if (c && !c->clean)
        return web_fail(w, "SecurityError", "%s", tainted);
    Surface *own, *s = element_bitmap(ELEM, &own);
    Buf b = {0};
    const char* mime;
    JSValue two[2] = {w->a[0].v, JS_NULL};
    if (s && encode(w->w, s, w->a[1].s, &w->a[2], &b, &mime))
        two[1] = canvas_new_blob(w->w, buf_str(&b), str_c(mime));
    if (own)
        surface_free(own);
    buf_free(&b);
    web_post_task(w->w, blob_ready, js_array(w->cx, two, 2), NULL, 0);
    return JS_UNDEFINED;
}

/**
 * Return the width (i = 0) or height (i = 1) of the canvas element.
 * @param w (WCall*)
 * @param i (int)
 * @return (JSValue)
 */
static JSValue dim_get(WCall* w, int i) {
    u32 d[2];
    canvas_dims(ELEM, &d[0], &d[1]);
    return js_number(d[i]);
}

/**
 * Set the width or height attribute; throws after transferControlToOffscreen().
 * @param w (WCall*)
 * @param a (Atom)
 * @return (JSValue)
 */
static JSValue dim_set(WCall* w, Atom a) {
    if (*el_slot(ELEM, &off_key))
        return web_fail(w, "InvalidStateError",
                        "Cannot resize canvas after call to transferControlToOffscreen().");
    char z[16];
    u32 v = w->a[0].u;
    if (v > INT32_MAX)
        v = a == A_width ? 300 : 150;
    snprintf(z, sizeof z, "%u", v);
    el_set(ELEM, a, str_c(z));
    return JS_UNDEFINED;
}

WEB_GET(HTMLCanvasElement, width) { return dim_get(w, 0); }

WEB_SET(HTMLCanvasElement, width) { return dim_set(w, A_width); }

WEB_GET(HTMLCanvasElement, height) { return dim_get(w, 1); }

WEB_SET(HTMLCanvasElement, height) { return dim_set(w, A_height); }

/**
 * width or height was set, to whatever value: the bitmap starts over.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
void web_canvas_resized(Web* w, Element* e) {
    if (!nodex_get(&e->n))
        return;
    CanvasCtx* c = ctx_of_js(*el_slot(e, &ctx_key));
    u32 cw, ch;
    if (!c)
        return;
    canvas_dims(e, &cw, &ch);
    ctx_resize(c, (int)cw, (int)ch);
}

WEB_OP(HTMLCanvasElement, getContext) {
    if (*el_slot(ELEM, &off_key))
        return web_fail(
            w, "InvalidStateError",
            "Cannot get context from a canvas that has transferred its control to offscreen.");
    u32 cw, ch;
    canvas_dims(ELEM, &cw, &ch);
    JSValue slot = *el_slot(ELEM, &ctx_key), was = slot;
    const Str id      = w->a[0].s;
    const bool webgl2 = str_eq(id, S("webgl2"));
    JSValue r         = webgl2 || str_eq(id, S("webgl")) || str_eq(id, S("experimental-webgl"))
                            ? get_webgl(w, &slot, webgl2, ELEM, NULL, cw, ch)
                        : str_eq(id, S("webgpu"))
                            ? get_webgpu(w, &slot, NULL, cw, ch)
                            : get_context(w, &slot, str_eq(w->a[0].s, S("2d")),
                                          str_eq(w->a[0].s, S("bitmaprenderer")),
                                          WI_CanvasRenderingContext2D, ELEM, NULL, cw, ch);
    if (slot != was)
        *el_slot(ELEM, &ctx_key) = slot;
    return r;
}

WEB_OP(HTMLCanvasElement, transferControlToOffscreen) {
    if (*el_slot(ELEM, &off_key))
        return web_fail(w, "InvalidStateError",
                        "Cannot transfer control from a canvas for more than one time.");
    if (*el_slot(ELEM, &ctx_key))
        return web_fail(w, "InvalidStateError",
                        "Cannot transfer control from a canvas that has a rendering context.");
    u32 cw, ch;
    canvas_dims(ELEM, &cw, &ch);
    OffCanvas* o             = web_obj_new(w->w, WI_OffscreenCanvas, sizeof *o);
    JSValue self             = o->t.o.self;
    o->w                     = cw;
    o->h                     = ch;
    o->placeholder           = w->this_val;
    *el_slot(ELEM, &off_key) = self;
    return self;
}

/**
 * Mark the context and the placeholder element of an OffscreenCanvas.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void off_trace(JSTracer* t, void* p) {
    OffCanvas* o = p;
    if (o->ctx)
        js_trace(t, o->ctx);
    if (o->placeholder)
        js_trace(t, o->placeholder);
}

/**
 * Transfer an OffscreenCanvas to another realm; check only asks whether that is possible.
 * @param to (Web*)
 * @param p (void*)
 * @param check (bool)
 * @return (JSValue)
 */
static JSValue off_transfer(Web* to, void* p, bool check) {
    OffCanvas* o = p;
    if (check)
        return !o->detached && !o->ctx ? JS_TRUE : 0;
    OffCanvas* n   = web_obj_new(to, WI_OffscreenCanvas, sizeof *n);
    JSValue self   = n->t.o.self;
    n->w           = o->w;
    n->h           = o->h;
    n->placeholder = o->placeholder;
    n->link        = o->link;
    o->link        = NULL;
    Element* e     = n->placeholder ? (Element*)web_unwrap_node(n->placeholder) : NULL;
    if (e)
        *el_slot(e, &off_key) = self;
    o->placeholder = 0;
    o->w = o->h = 0;
    o->detached = true;
    return self;
}

/**
 * Finalizer of OffscreenCanvas.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void off_finalize(JSRuntime* rt, void* p) { off_unlink(p); }

WEB_CLASS(OffscreenCanvas, .trace = off_trace, .transfer = off_transfer, .finalize = off_finalize);

WEB_CTOR(OffscreenCanvas) {
    OffCanvas* o = web_obj_new_ctor(w, sizeof *o);
    if (!o)
        return JS_EXCEPTION;
    o->w = w->a[0].ul;
    o->h = w->a[1].ul;
    return o->t.o.self;
}

/**
 * Set one side of an OffscreenCanvas, which clears its bitmap.
 * @param w (WCall*)
 * @param side (u64*)
 * @return (JSValue)
 */
static JSValue off_resize(WCall* w, u64* side) {
    *side        = w->a[0].ul;
    CanvasCtx* c = off_ctx(OFF);
    if (c)
        ctx_resize(c, (int)MIN(OFF->w, INT32_MAX), (int)MIN(OFF->h, INT32_MAX));
    return JS_UNDEFINED;
}

WEB_GET(OffscreenCanvas, width) { return js_number((f64)OFF->w); }

WEB_SET(OffscreenCanvas, width) { return off_resize(w, &OFF->w); }

WEB_GET(OffscreenCanvas, height) { return js_number((f64)OFF->h); }

WEB_SET(OffscreenCanvas, height) { return off_resize(w, &OFF->h); }

WEB_OP(OffscreenCanvas, getContext) {
    if (OFF->detached)
        return web_fail(w, "InvalidStateError", "OffscreenCanvas object is detached.");
    i32 k             = w->a[0].e;
    const bool webgl2 = k == WE_OffscreenRenderingContextId_webgl2;
    JSValue slot = OFF->ctx, was = slot;
    const bool any_gl = webgl2 || k == WE_OffscreenRenderingContextId_webgl;
    JSValue r;
    if (any_gl)
        r = get_webgl(w, &slot, webgl2, NULL, OFF, OFF->w, OFF->h);
    else if (k == WE_OffscreenRenderingContextId_webgpu)
        r = get_webgpu(w, &slot, OFF, OFF->w, OFF->h);
    else
        r = get_context(w, &slot, k == WE_OffscreenRenderingContextId_2d,
                        k == WE_OffscreenRenderingContextId_bitmaprenderer,
                        WI_OffscreenCanvasRenderingContext2D, NULL, OFF, OFF->w, OFF->h);
    if (slot != was)
        OFF->ctx = slot;
    return r;
}

WEB_OP(OffscreenCanvas, transferToImageBitmap) {
    if (OFF->detached)
        return web_fail(w, "InvalidStateError",
                        "Cannot transfer an ImageBitmap from a detached OffscreenCanvas");
    CanvasCtx* c = off_ctx(OFF);
    if (!c)
        return web_fail(w, "InvalidStateError",
                        "Cannot transfer an ImageBitmap from an OffscreenCanvas with no context");
    ctx_sync(c);
    if (!c->is2d && !c->s && OFF->w && OFF->h && OFF->w <= 32767 && OFF->h <= 32767)
        return SELF(image_bitmap_new(w->w, surface_new((int)OFF->w, (int)OFF->h), true));
    bool clean = c->clean;
    Surface* s = ctx_take(c);
    if (!s)
        return web_fail(w, "InvalidStateError", "ImageBitmap construction failed");
    return SELF(image_bitmap_new(w->w, s, clean));
}

/**
 * Task of convertToBlob(): resolve promise d[0] with blob d[1], or reject when it is null.
 * @param w (Web*)
 * @param d (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void convert_done(Web* w, JSValue d, void* ud) {
    JSValue p = js_get_index(w->cx, d, 0), v = js_get_index(w->cx, d, 1);
    web_enter(w);
    if (js_is_null(v))
        js_reject(w->cx, p,
                  web_dom_exception(w, S("EncodingError"),
                                    S("Encoding of the source image has failed.")));
    else
        js_resolve(w->cx, p, v);
    web_leave(w);
}

WEB_OP(OffscreenCanvas, convertToBlob) {
    if (OFF->detached)
        return web_fail(w, "InvalidStateError", "OffscreenCanvas object is detached.");
    CanvasCtx* c = off_ctx(OFF);
    if (c && !c->clean)
        return web_fail(w, "SecurityError", "%s", tainted);
    if (!OFF->w || !OFF->h)
        return web_fail(w, "IndexSizeError", "The size of the OffscreenCanvas is zero.");
    if (!c)
        return web_fail(w, "InvalidStateError", "OffscreenCanvas object has no rendering contexts");
    const WVal *opt = w->a[0].dict, *q = &opt[WD_ImageEncodeOptions_quality];
    WVal quality = {.v = q->has ? js_number(q->d) : JS_UNDEFINED};
    Buf b        = {0};
    const char* mime;
    ctx_sync(c);
    JSValue two[2] = {js_promise_new(w->cx), JS_NULL};
    Surface *own   = c->s ? NULL : surface_new((int)MIN(OFF->w, 40000), (int)MIN(OFF->h, 40000)),
            *s     = c->s ? c->s : own;
    if (s && encode(w->w, s, opt[WD_ImageEncodeOptions_type].s, &quality, &b, &mime))
        two[1] = canvas_new_blob(w->w, buf_str(&b), str_c(mime));
    if (own)
        surface_free(own);
    buf_free(&b);
    web_post_task(w->w, convert_done, js_array(w->cx, two, 2), NULL, 0);
    return two[0];
}

WEB_GET(ImageBitmapRenderingContext, canvas) { return ((CanvasCtx*)w->self)->host; }

WEB_OP(ImageBitmapRenderingContext, transferFromImageBitmap) {
    CanvasCtx* c   = w->self;
    ImageBitmap* b = w->a[0].p;
    if (!b) {
        ctx_put(c, NULL);
        c->clean = true;
        ctx_drawn(c);
        return JS_UNDEFINED;
    }
    if (!b->s)
        return web_fail(w, "InvalidStateError", "The input ImageBitmap has been detached");
    c->clean   = b->clean;
    Surface* s = image_bitmap_take(b, false);
    ctx_put(c, s);
    ctx_drawn(c);
    return JS_UNDEFINED;
}
