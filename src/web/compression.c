#include "fetch.h"
#include "image.h"

typedef struct Comp {
    WebObj o;
    JSValue ts;
    u8 fmt;
    Buf in;
    Inflater* z;
    bool ended;
} Comp;

enum { MAX_BLOWUP = 1 << 30 };

/**
 * Mark the transform stream.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void comp_trace(JSTracer* t, void* p) { js_trace(t, ((Comp*)p)->ts); }

/**
 * Free the collected input and the inflater.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void comp_free(JSRuntime* rt, void* p) {
    Comp* c = p;
    buf_free(&c->in);
    inflater_free(c->z);
}

WEB_CLASS(CompressionStream, .trace = comp_trace, .finalize = comp_free);
WEB_CLASS(DecompressionStream, .trace = comp_trace, .finalize = comp_free);

/**
 * Borrow the bytes of a chunk; throws a TypeError when it is not a buffer source.
 * @param w (Web*)
 * @param chunk (JSValue)
 * @param out (Str*)
 * @return (bool)
 */
static bool chunk_bytes(Web* w, JSValue chunk, Str* out) {
    u8* p;
    size_t n;
    JSArrayType t;
    bool view;
    if (!js_buffer_bytes(chunk, &p, &n, &t, &view)) {
        js_throw_error(w->cx, JS_TYPE_ERROR, "The chunk is not an ArrayBuffer or a view of one");
        return false;
    }
    *out = n ? str_n((char*)p, n) : S("");
    return true;
}

/**
 * Enqueue the output in pieces of 64 KiB and free b; undefined, or JS_EXCEPTION.
 * @param w (Web*)
 * @param ctl (JSValue)
 * @param b (Buf*)
 * @return (JSValue)
 */
static JSValue give(Web* w, JSValue ctl, Buf* b) {
    JSValue r = JS_UNDEFINED;
    for (size_t at = 0; at < b->n && !js_is_exception(r); at += 65536)
        if (!web_transform_enqueue(w, ctl, web_u8(w, str_n(b->p + at, MIN(b->n - at, 65536)))))
            r = JS_EXCEPTION;
    buf_free(b);
    return r;
}

/**
 * Transform callback of CompressionStream: collect the chunk.
 * @param w (Web*)
 * @param cv (JSValue)
 * @param chunk (JSValue)
 * @param ctl (JSValue)
 * @return (JSValue)
 */
static JSValue comp_chunk(Web* w, JSValue cv, JSValue chunk, JSValue ctl) {
    Str s;
    if (!chunk_bytes(w, chunk, &s))
        return JS_EXCEPTION;
    buf_puts(&((Comp*)OP(cv))->in, s);
    return JS_UNDEFINED;
}

/**
 * Flush callback of CompressionStream: compress all input and enqueue it.
 * @param w (Web*)
 * @param cv (JSValue)
 * @param ctl (JSValue)
 * @param u (JSValue)
 * @return (JSValue)
 */
static JSValue comp_flush(Web* w, JSValue cv, JSValue ctl, JSValue u) {
    Comp* c = OP(cv);
    Buf out = {0};
    Str in  = c->in.n ? buf_str(&c->in) : S("");
    if (c->fmt == WE_CompressionFormat_gzip)
        deflate_gzip(in, &out);
    else if (c->fmt == WE_CompressionFormat_deflate)
        deflate_zlib(in, &out);
    else
        deflate_raw(in, &out);
    buf_free(&c->in);
    return give(w, ctl, &out);
}

/**
 * Free b and throw a TypeError.
 * @param w (Web*)
 * @param b (Buf*)
 * @param why (const char*)
 * @return (JSValue)
 */
static JSValue bad(Web* w, Buf* b, const char* why) {
    buf_free(b);
    return js_throw_error(w->cx, JS_TYPE_ERROR, "%s", why);
}

/**
 * Transform callback of DecompressionStream: enqueue what the chunk decompresses to.
 * @param w (Web*)
 * @param cv (JSValue)
 * @param chunk (JSValue)
 * @param ctl (JSValue)
 * @return (JSValue)
 */
static JSValue de_chunk(Web* w, JSValue cv, JSValue chunk, JSValue ctl) {
    Comp* c = OP(cv);
    Str s;
    Buf out = {0};
    if (!chunk_bytes(w, chunk, &s))
        return JS_EXCEPTION;
    if (!c->z) {
        buf_puts(&c->in, s);
        return JS_UNDEFINED;
    }
    bool extra = false;
    int r      = inflater_feed(c->z, s, &out, &extra);
    if (r < 0)
        return bad(w, &out, "The compressed data was not valid.");
    c->ended  = r > 0;
    JSValue v = give(w, ctl, &out);
    if (extra && !js_is_exception(v))
        return bad(w, &out, "Junk found after end of compressed data.");
    return v;
}

/**
 * Flush callback of DecompressionStream: decode brotli input, or check for truncation.
 * @param w (Web*)
 * @param cv (JSValue)
 * @param ctl (JSValue)
 * @param u (JSValue)
 * @return (JSValue)
 */
static JSValue de_flush(Web* w, JSValue cv, JSValue ctl, JSValue u) {
    Comp* c = OP(cv);
    Buf out = {0};
    if (c->z)
        return c->ended ? JS_UNDEFINED : bad(w, &out, "Compressed input was truncated.");
    if (!brotli_decode(c->in.n ? buf_str(&c->in) : S(""), &out, MAX_BLOWUP))
        return bad(w, &out, "The compressed data was not valid.");
    return give(w, ctl, &out);
}

/**
 * Create the object of a CompressionStream or, with de, DecompressionStream constructor.
 * @param w (WCall*)
 * @param de (bool)
 * @return (JSValue)
 */
static JSValue comp_new(WCall* w, bool de) {
    u8 fmt = (u8)w->a[0].e;
    if (!de && fmt == WE_CompressionFormat_brotli)
        return web_type_error(w, "Compressing to brotli is not supported");
    Comp* c = web_obj_new_ctor(w, sizeof *c);
    if (!c)
        return JS_EXCEPTION;
    JSValue v = c->o.self;
    c->fmt    = fmt;
    if (de && fmt != WE_CompressionFormat_brotli)
        c->z = inflater_new(fmt == WE_CompressionFormat_gzip      ? INFLATE_GZIP
                            : fmt == WE_CompressionFormat_deflate ? INFLATE_ZLIB
                                                                  : INFLATE_RAW);
    c->ts = web_transform(w->w, de ? de_chunk : comp_chunk, de ? de_flush : comp_flush, NULL, v);
    return v;
}

WEB_CTOR(CompressionStream) { return comp_new(w, false); }

WEB_CTOR(DecompressionStream) { return comp_new(w, true); }
