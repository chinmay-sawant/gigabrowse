#include "fetch.h"

typedef struct Piped {
    WebObj o;
    JSValue ts;
} Piped;

WEB_GET(GenericTransformStream, readable) {
    return web_transform_side(((Piped*)w->self)->ts, false);
}

WEB_GET(GenericTransformStream, writable) {
    return web_transform_side(((Piped*)w->self)->ts, true);
}

typedef struct Dec {
    Piped p;
    const char* enc;
    bool fatal, bom;
    EncDecoder* d;
} Dec;

/**
 * Mark the transform stream of a stream object.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void dec_trace(JSTracer* t, void* p) { js_trace(t, ((Piped*)p)->ts); }

/**
 * Free the decoder of a stream that did not end.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void dec_free(JSRuntime* rt, void* p) {
    Dec* d = p;
    if (d->d)
        enc_decoder_free(d->d);
}

WEB_CLASS(TextDecoder, .trace = dec_trace, .finalize = dec_free);
WEB_CLASS(TextDecoderStream, .trace = dec_trace, .finalize = dec_free);
#define DEC ((Dec*)w->self)

/**
 * Construct a TextDecoder or TextDecoderStream; throws for an unknown label.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue dec_new(WCall* w) {
    const char* e = enc_for_label(w->a[0].s);
    if (!e || !strcasecmp(e, "replacement"))
        return web_range_error(w, "The encoding label provided ('" STR_FMT "') is invalid.",
                               STR_ARG(w->a[0].s));
    Dec* d = web_obj_new_ctor(w, sizeof *d);
    if (!d)
        return JS_EXCEPTION;
    d->enc   = e;
    d->fatal = w->a[1].dict[WD_TextDecoderOptions_fatal].b;
    d->bom   = w->a[1].dict[WD_TextDecoderOptions_ignoreBOM].b;
    return d->p.o.self;
}

/**
 * false: malformed input and the decoder is fatal
 * @param d (Dec*)
 * @param in (Str)
 * @param flush (bool)
 * @param out (Buf*)
 * @return (bool)
 */
static bool dec_run(Dec* d, Str in, bool flush, Buf* out) {
    if (!d->d)
        d->d = enc_decoder_new(d->enc, d->fatal, d->bom);
    bool ok = enc_decode(d->d, in, flush, out);
    if (flush || !ok) {
        enc_decoder_free(d->d);
        d->d = NULL;
    }
    return ok;
}

WEB_CTOR(TextDecoder) { return dec_new(w); }

WEB_OP(TextDecoder, decode) {
    Buf b     = {0};
    Str in    = w->a[0].has ? web_buffer_arg(&w->a[0]) : S("");
    bool ok   = dec_run(DEC, in, !w->a[1].dict[WD_TextDecodeOptions_stream].b, &b);
    JSValue v = ok ? web_str(w->w, b.n ? buf_str(&b) : S(""))
                   : web_type_error(w, "The encoded data was not valid for encoding %s", DEC->enc);
    buf_free(&b);
    return v;
}

WEB_GET(TextDecoderCommon, encoding) {
    Buf b = {0};
    for (const char* p = DEC->enc; *p; p++)
        buf_putc(&b, (char)ch_lower(*p));
    JSValue v = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return v;
}

WEB_GET(TextDecoderCommon, fatal) { return js_bool(DEC->fatal); }

WEB_GET(TextDecoderCommon, ignoreBOM) { return js_bool(DEC->bom); }

/**
 * Decode a chunk and enqueue the text; throws when it is malformed and fatal is set.
 * @param w (Web*)
 * @param dv (JSValue)
 * @param ctl (JSValue)
 * @param in (Str)
 * @param flush (bool)
 * @return (JSValue)
 */
static JSValue dec_step(Web* w, JSValue dv, JSValue ctl, Str in, bool flush) {
    Buf b     = {0};
    bool ok   = dec_run(OP(dv), in, flush, &b);
    JSValue r = JS_UNDEFINED;
    if (!ok)
        r = js_throw_error(w->cx, JS_TYPE_ERROR, "The encoded data was not valid.");
    else if (b.n && !web_transform_enqueue(w, ctl, web_str(w, buf_str(&b))))
        r = JS_EXCEPTION;
    buf_free(&b);
    return r;
}

/**
 * Transform callback of TextDecoderStream: decode a buffer source.
 * @param w (Web*)
 * @param dv (JSValue)
 * @param chunk (JSValue)
 * @param ctl (JSValue)
 * @return (JSValue)
 */
static JSValue dec_chunk(Web* w, JSValue dv, JSValue chunk, JSValue ctl) {
    u8* p;
    size_t n;
    JSArrayType t;
    bool view;
    if (!js_buffer_bytes(chunk, &p, &n, &t, &view))
        return js_throw_error(w->cx, JS_TYPE_ERROR,
                              "The chunk is not an ArrayBuffer or a view of one");
    return dec_step(w, dv, ctl, n ? str_n((char*)p, n) : S(""), false);
}

/**
 * Flush callback of TextDecoderStream: decode what is left.
 * @param w (Web*)
 * @param dv (JSValue)
 * @param ctl (JSValue)
 * @param u (JSValue)
 * @return (JSValue)
 */
static JSValue dec_flush(Web* w, JSValue dv, JSValue ctl, JSValue u) {
    return dec_step(w, dv, ctl, S(""), true);
}

WEB_CTOR(TextDecoderStream) {
    JSValue v = dec_new(w);
    if (js_is_exception(v))
        return v;
    JSValue ts          = web_transform(w->w, dec_chunk, dec_flush, NULL, v);
    ((Piped*)OP(v))->ts = ts;
    return v;
}

/**
 * Pipe a byte stream through a UTF-8 decoder and return the readable side.
 * @param w (Web*)
 * @param readable (JSValue)
 * @return (JSValue)
 */
JSValue web_text_stream(Web* w, JSValue readable) {
    if (js_is_exception(readable))
        return readable;
    Dec* d    = web_obj_new(w, WI_TextDecoderStream, sizeof *d);
    JSValue v = d->p.o.self, ts;
    d->enc    = enc_for_label(S("utf-8"));
    d->p.ts = ts = web_transform(w, dec_chunk, dec_flush, NULL, v);
    web_handled(w, web_stream_pipe(w, readable, web_transform_side(ts, true)));
    return web_transform_side(ts, false);
}

typedef struct Enc {
    Piped p;
    u16 high;
} Enc;

WEB_CLASS(TextEncoder);
WEB_CLASS(TextEncoderStream, .trace = dec_trace);

WEB_CTOR(TextEncoder) {
    Enc* e = web_obj_new_ctor(w, sizeof *e);
    return e ? e->p.o.self : JS_EXCEPTION;
}

WEB_GET(TextEncoderCommon, encoding) { return web_str(w->w, S("utf-8")); }

WEB_OP(TextEncoder, encode) { return web_u8(w->w, w->a[0].has && w->a[0].s.p ? w->a[0].s : S("")); }

WEB_OP(TextEncoder, encodeInto) {
    u8* p;
    size_t n, wrote = 0, read = 0;
    JSArrayType t;
    bool view;
    Str s = w->a[0].s;
    if (!js_buffer_bytes(w->a[1].v, &p, &n, &t, &view))
        n = 0;
    while (wrote < s.n) {
        u8 c     = (u8)s.p[wrote];
        size_t k = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        if (k > n - wrote || k > s.n - wrote)
            break;
        memcpy(p + wrote, s.p + wrote, k);
        wrote += k;
        read += k == 4 ? 2 : 1;
    }
    JSValue o = js_object(w->cx);
    js_define(w->cx, o, S("read"), js_number((f64)read), JS_WEC);
    js_define(w->cx, o, S("written"), js_number((f64)wrote), JS_WEC);
    return o;
}

/**
 * Transform callback of TextEncoderStream: a trailing high surrogate waits in e->high.
 * @param w (Web*)
 * @param ev (JSValue)
 * @param chunk (JSValue)
 * @param ctl (JSValue)
 * @return (JSValue)
 */
static JSValue enc_chunk(Web* w, JSValue ev, JSValue chunk, JSValue ctl) {
    Enc* e     = OP(ev);
    JSValue sv = js_to_string(w->cx, chunk);
    if (js_is_exception(sv))
        return sv;
    Str s = js_str_atomic(w->cx, sv);
    if (!s.n)
        return JS_UNDEFINED;
    Buf b         = {0};
    const char *p = s.p, *end = s.p + s.n;
    char t[4];
    while (p < end) {
        u32 c = utf8_next(&p, end);
        if (e->high) {
            u32 h   = e->high;
            e->high = 0;
            if (c >= 0xDC00 && c <= 0xDFFF)
                c = 0x10000 + ((h - 0xD800) << 10) + (c - 0xDC00);
            else
                buf_puts(&b, S("\xEF\xBF\xBD"));
        }
        if (c >= 0xD800 && c <= 0xDBFF) {
            e->high = (u16)c;
            continue;
        }
        if (c >= 0xDC00 && c <= 0xDFFF)
            c = 0xFFFD;
        buf_put(&b, t, (size_t)utf8_put(t, c));
    }
    HOLD(sv);
    JSValue r =
        b.n && !web_transform_enqueue(w, ctl, web_u8(w, buf_str(&b))) ? JS_EXCEPTION : JS_UNDEFINED;
    buf_free(&b);
    return r;
}

/**
 * Flush callback of TextEncoderStream: U+FFFD for a surrogate left alone.
 * @param w (Web*)
 * @param ev (JSValue)
 * @param ctl (JSValue)
 * @param u (JSValue)
 * @return (JSValue)
 */
static JSValue enc_flush(Web* w, JSValue ev, JSValue ctl, JSValue u) {
    return ((Enc*)OP(ev))->high && !web_transform_enqueue(w, ctl, web_u8(w, S("\xEF\xBF\xBD")))
               ? JS_EXCEPTION
               : JS_UNDEFINED;
}

WEB_CTOR(TextEncoderStream) {
    Enc* e = web_obj_new_ctor(w, sizeof *e);
    if (!e)
        return JS_EXCEPTION;
    JSValue v = e->p.o.self;
    e->p.ts   = web_transform(w->w, enc_chunk, enc_flush, NULL, v);
    return v;
}
