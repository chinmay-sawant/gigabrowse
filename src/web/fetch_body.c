#include "fetch.h"

/**
 * Tracer of WebBody: error, stream and open promises.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void body_trace(JSTracer* t, void* p) {
    WebBody* b = p;
    js_trace(t, b->error);
    js_trace(t, b->stream);
    js_trace(t, b->pull);
    js_trace(t, b->wait);
}

/**
 * Free the bytes and the type of a collected body.
 * @param p (void*)
 * @return (void)
 */
static void body_free(void* p) {
    WebBody* b = p;
    buf_free(&b->buf);
    free((char*)b->type.p);
    if (b->feed)
        js_wasm_feed_end(b->feed, false);
}

/**
 * Make an empty, incomplete body on the JS heap; hold it by s.self.
 * @param w (Web*)
 * @return (WebBody*)
 */
WebBody* web_body_new(Web* w) { return web_state_new(w, sizeof(WebBody), body_trace, body_free); }

/**
 * Tell whether the body was read, "is disturbed" in the Fetch standard.
 * @param b (const WebBody*)
 * @return (bool)
 */
bool web_body_used(const WebBody* b) {
    return b->used || (b->stream && web_stream_disturbed(b->stream));
}

/**
 * Tell whether the body was read or its stream has a reader ("unusable").
 * @param b (const WebBody*)
 * @return (bool)
 */
bool web_body_unusable(const WebBody* b) {
    return web_body_used(b) || (b->stream && web_stream_locked(b->stream));
}

/**
 * Enqueue up to 1 MB of the waiting bytes in the stream; false when there was nothing to give.
 * @param w (Web*)
 * @param b (WebBody*)
 * @return (bool)
 */
static bool give(Web* w, WebBody* b) {
    if (b->given >= b->buf.n)
        return false;
    size_t n  = MIN(b->buf.n - b->given, (size_t)1 << 20);
    JSValue c = web_u8(w, str_n(b->buf.p + b->given, n));
    if (js_is_exception(c)) {
        web_readable_error(w, b->stream, web_take(w));
        return false;
    }
    b->given += n;
    if (b->given == b->buf.n)
        b->given = b->buf.n = 0;
    if (!web_readable_enqueue(w, b->stream, c))
        web_take(w);
    if (b->eaten && !b->complete)
        b->eaten(w, b->ud);
    return true;
}

/**
 * Pull algorithm of the body's stream: give bytes, close, fail, or return a promise to wait on.
 * @param w (Web*)
 * @param bv (JSValue)
 * @param ctl (JSValue)
 * @param u (JSValue)
 * @return (JSValue)
 */
static JSValue pull(Web* w, JSValue bv, JSValue ctl, JSValue u) {
    WebBody* b = OP(bv);
    if (!b->stream || give(w, b))
        return JS_UNDEFINED;
    if (b->error) {
        web_readable_error(w, b->stream, b->error);
        return JS_UNDEFINED;
    }
    if (b->complete) {
        web_readable_close(w, b->stream);
        return JS_UNDEFINED;
    }
    return b->pull = js_promise_new(w->cx);
}

/**
 * Cancel algorithm of the body's stream: drop the bytes and stop the network side.
 * @param w (Web*)
 * @param bv (JSValue)
 * @param reason (JSValue)
 * @param u (JSValue)
 * @return (JSValue)
 */
static JSValue cancel(Web* w, JSValue bv, JSValue reason, JSValue u) {
    WebBody* b = OP(bv);
    buf_free(&b->buf);
    b->given = 0;
    if (b->cancel && !b->complete) {
        b->complete = true;
        b->cancel(w, b->ud);
    }
    return JS_UNDEFINED;
}

/**
 * Return the ReadableStream of a body, made on first use; it is locked if the body was read.
 * @param w (Web*)
 * @param bv (JSValue)
 * @return (JSValue)
 */
JSValue web_body_stream(Web* w, JSValue bv) {
    WebBody* b = OP(bv);
    if (b->stream)
        return b->stream;
    bool used = b->used;
    b->stream = web_readable(w, pull, cancel, bv, 0, true);
    if (used) {
        JSValue r = web_readable_reader(w, b->stream);
        web_handled(w, web_readable_cancel(w, b->stream, JS_UNDEFINED));
        HOLD(r);
    } else if (b->error)
        web_readable_error(w, b->stream, b->error);
    return b->stream;
}

/**
 * Resolve the promise a pull waits for, if there is one.
 * @param w (Web*)
 * @param b (WebBody*)
 * @return (void)
 */
static void resolve_pull(Web* w, WebBody* b) {
    JSValue p = b->pull;
    b->pull   = 0;
    if (p)
        js_resolve(w->cx, p, JS_UNDEFINED);
}

enum { AS_BUFFER, AS_BLOB, AS_BYTES, AS_FORM, AS_JSON, AS_TEXT };

/**
 * Append a pair of a form to a WebFormData, for url_form_parse.
 * @param form (void*)
 * @param name (Str)
 * @param value (Str)
 * @return (void)
 */
static void add_pair(void* form, Str name, Str value) { web_formdata_add(form, name, value); }

/**
 * Settle promise with bytes packaged as AS_*; type is the MIME type for blobs and form data.
 * @param w (Web*)
 * @param promise (JSValue)
 * @param as (int)
 * @param bytes (Str)
 * @param type (Str)
 * @return (void)
 */
static void package(Web* w, JSValue promise, int as, Str bytes, Str type) {
    JSContext* cx = w->cx;
    JSValue v     = JS_UNDEFINED;
    Buf t         = {0};
    switch (as) {
    case AS_BUFFER:
        v = js_arraybuffer(cx, bytes.n ? bytes.p : NULL, bytes.n);
        break;
    case AS_BYTES:
        v = web_u8(w, bytes);
        break;
    case AS_BLOB: {
        Buf c = {0};
        buf_puts(&c, bytes);
        v = web_blob_typed(w, &c, type);
        break;
    }
    case AS_TEXT:
        web_decode_utf8(bytes, &t);
        v = web_str(w, buf_str(&t));
        break;
    case AS_JSON:
        web_decode_utf8(bytes, &t);
        v = js_json_parse(cx, t.n ? buf_str(&t) : S(""));
        break;
    case AS_FORM: {
        MimeType m;
        WebFormData* f = web_formdata_new(w);
        bool ok        = false;
        v              = f->o.self;
        if (mime_parse(type, &m)) {
            Str bd = mime_param(&m, S("boundary"));
            if (str_eq(m.essence, S("multipart/form-data")) && bd.p)
                ok = web_multipart_decode(w, bytes, bd, f);
            else if (str_eq(m.essence, S("application/x-www-form-urlencoded"))) {
                ok = true;
                url_form_parse(bytes, add_pair, f);
            }
            mime_free(&m);
        }
        if (!ok) {
            js_throw_error(cx, JS_TYPE_ERROR, "Failed to fetch");
            v = JS_EXCEPTION;
        }
        break;
    }
    }
    buf_free(&t);
    if (js_is_exception(v))
        js_reject(cx, promise, web_take(w));
    else
        js_resolve(cx, promise, v);
}

/**
 * d for a body that is a stream: [promise, as, type]
 * @param w (Web*)
 * @param d (JSValue)
 * @param bytes (Str)
 * @return (void)
 */
static void drained(Web* w, JSValue d, Str bytes) {
    Arena a = {0};
    Str t   = arena_str(&a, js_str_atomic(w->cx, js_get_index(w->cx, d, 2)));
    package(w, js_get_index(w->cx, d, 0), js_as_int(js_get_index(w->cx, d, 1)), bytes, t);
    arena_free(&a);
}

/**
 * Reject the promise in d, [promise, as, type], because the stream failed.
 * @param w (Web*)
 * @param d (JSValue)
 * @param e (JSValue)
 * @return (void)
 */
static void drain_failed(Web* w, JSValue d, JSValue e) {
    js_reject(w->cx, js_get_index(w->cx, d, 0), e);
}

/**
 * "Consume body" as AS_* and return the promise; without a body it gives empty bytes.
 * @param w (Web*)
 * @param b (WebBody*)
 * @param as (int)
 * @param type (Str)
 * @return (JSValue)
 */
static JSValue consume(Web* w, WebBody* b, int as, Str type) {
    JSValue p = js_promise_new(w->cx);
    if (!b) {
        package(w, p, as, S(""), type);
        return p;
    }
    if (b->stream) {
        JSValue d[3] = {p, js_int(as), web_str(w, type)};
        web_read_all(w, b->stream, drained, drain_failed, js_array(w->cx, d, 3));
        return p;
    }
    b->used = true;
    if (b->error)
        js_reject(w->cx, p, b->error);
    else if (b->complete) {
        package(w, p, as, buf_str(&b->buf), type);
        buf_free(&b->buf);
    } else {
        b->wait = p;
        b->want = (u8)as;
        free((char*)b->type.p);
        b->type = (Str){str_dupz(type), type.n};
        if (b->eaten)
            b->eaten(w, b->ud);
    }
    return p;
}

/**
 * Consume the body of a request or response as an ArrayBuffer: a promise, or JS_EXCEPTION when the
 * body has been read already.
 * @param w (Web*)
 * @param o (WebHasBody*)
 * @return (JSValue)
 */
JSValue web_body_buffer(Web* w, WebHasBody* o) {
    WebBody* b = o->body ? (WebBody*)OP(o->body) : NULL;
    if (b && web_body_unusable(b))
        return js_throw_error(w->cx, JS_TYPE_ERROR, "body stream already read");
    return consume(w, b, AS_BUFFER, S(""));
}

/**
 * Consume a body whose bytes are still coming as a WebAssembly module.
 * @param w (Web*)
 * @param o (WebHasBody*)
 * @param promise (JSValue) of the module or, when instantiate is set, the instance
 * @param instantiate (bool)
 * @param imports (JSValue)
 * @param who (const char*) starts error messages
 * @return (bool) false: nothing was done
 */
bool web_body_module(Web* w, WebHasBody* o, JSValue promise, bool instantiate, JSValue imports,
                     const char* who) {
    WebBody* b = o->body ? (WebBody*)OP(o->body) : NULL;
    if (!b || b->stream || b->complete || web_body_unusable(b))
        return false;
    b->feed = js_wasm_feed(w->cx, promise, instantiate, imports, who);
    if (!b->feed)
        return false;
    b->used = true;
    b->wait = promise;
    js_wasm_feed_put(b->feed, buf_str(&b->buf));
    buf_free(&b->buf);
    if (b->eaten)
        b->eaten(w, b->ud);
    return true;
}

/**
 * Append arrived bytes and serve a waiting pull; ignored once the body is complete.
 * @param w (Web*)
 * @param b (WebBody*)
 * @param chunk (Str)
 * @return (void)
 */
void web_body_push(Web* w, WebBody* b, Str chunk) {
    if (b->complete)
        return;
    if (b->feed) {
        js_wasm_feed_put(b->feed, chunk);
        return;
    }
    buf_puts(&b->buf, chunk);
    if (b->stream && b->pull && give(w, b))
        resolve_pull(w, b);
}

/**
 * End a body: error 0 means all arrived, else it fails its readers. The first call counts.
 * @param w (Web*)
 * @param b (WebBody*)
 * @param error (JSValue)
 * @return (void)
 */
void web_body_finish(Web* w, WebBody* b, JSValue error) {
    if (b->complete)
        return;
    b->complete = true;
    b->error    = error;
    if (error)
        buf_free(&b->buf);
    if (b->wait) {
        JSValue p = b->wait;
        b->wait   = 0;
        if (error)
            js_reject(w->cx, p, error);
        else if (!b->feed)
            package(w, p, b->want, buf_str(&b->buf), b->type);
        buf_free(&b->buf);
    }
    if (b->feed)
        js_wasm_feed_end(b->feed, !error);
    b->feed = NULL;
    if (!b->stream)
        return;
    if (error)
        web_readable_error(w, b->stream, error);
    else if (b->given >= b->buf.n)
        web_readable_close(w, b->stream);
    resolve_pull(w, b);
}

/**
 * "Extract a body" from a BodyInit that is not null; appends its Content-Type to type.
 * @param w (WCall*)
 * @param v (const WVal*)
 * @param type (Buf*)
 * @return (JSValue)
 */
JSValue web_body_extract(WCall* w, const WVal* v, Buf* type) {
    Web* me = w->w;
    if (v->kind == WT_IFACE && web_unwrap(v->v, WI_ReadableStream)) {
        if (web_stream_disturbed(v->v) || web_stream_locked(v->v))
            return web_type_error(w, "ReadableStream is locked or disturbed");
        WebBody* b     = web_body_new(me);
        b->stream      = v->v;
        b->from_stream = b->complete = true;
        return b->s.self;
    }
    WebBody* b  = web_body_new(me);
    JSValue bv  = b->s.self;
    b->complete = true;
    if (v->kind == WT_IFACE) {
        WebBlob* blob  = web_unwrap(v->v, WI_Blob);
        WebFormData* f = web_unwrap(v->v, WI_FormData);
        UrlParams* p   = web_unwrap(v->v, WI_URLSearchParams);
        if (blob) {
            buf_puts(&b->buf, blob_bytes(blob));
            buf_puts(type, blob->type);
        }
        if (f) {
            Buf bd = {0};
            web_multipart_encode(f, "UTF-8", &b->buf, &bd);
            buf_puts(type, S("multipart/form-data; boundary="));
            buf_puts(type, buf_str(&bd));
            buf_free(&bd);
        }
        if (p) {
            web_params_string(p, &b->buf);
            buf_puts(type, S("application/x-www-form-urlencoded;charset=UTF-8"));
        }
    } else if (v->kind == WT_USV || v->kind == WT_STR) {
        buf_puts(&b->buf, v->s);
        buf_puts(type, S("text/plain;charset=UTF-8"));
    } else
        buf_puts(&b->buf, web_buffer_arg(v));
    return bv;
}

/**
 * "Clone a body": *slot gets one branch and the other is returned; JS_EXCEPTION when it threw.
 * @param w (Web*)
 * @param slot (JSValue*)
 * @return (JSValue)
 */
JSValue web_body_clone(Web* w, JSValue* slot) {
    WebBody* b = OP(*slot);
    if (!b->stream && b->complete && !b->error) {
        WebBody* n  = web_body_new(w);
        n->complete = true;
        buf_puts(&n->buf, buf_str(&b->buf));
        return n->s.self;
    }
    JSValue out[2] = {0}, r[2];
    if (!web_readable_tee(w, web_body_stream(w, *slot), true, out))
        return JS_EXCEPTION;
    for (int i = 0; i < 2; i++) {
        WebBody* n     = web_body_new(w);
        r[i]           = n->s.self;
        n->stream      = out[i];
        n->complete    = true;
        n->from_stream = b->from_stream;
    }
    *slot = r[0];
    return r[1];
}

#define HAS ((WebHasBody*)w->self)
#define BODY (HAS->body ? (WebBody*)OP(HAS->body) : NULL)

WEB_GET(Body, body) { return HAS->body ? web_body_stream(w->w, HAS->body) : JS_NULL; }

WEB_GET(Body, bodyUsed) { return js_bool(HAS->body && web_body_used(BODY)); }

/**
 * Read the body of `this` as AS_* and return the promise; throws when the body is unusable.
 * @param w (WCall*)
 * @param as (int)
 * @return (JSValue)
 */
static JSValue take(WCall* w, int as) {
    WebBody* b = BODY;
    if (b && b->error && b->complete && !b->stream) {
        b->used   = true;
        JSValue p = js_promise_new(w->cx);
        js_reject(w->cx, p, b->error);
        return p;
    }
    if (b && web_body_unusable(b))
        return web_type_error(w, web_body_used(b) ? "body stream already read"
                                                  : "body stream is locked");
    Buf t = {0};
    MimeType m;
    if ((as == AS_BLOB || as == AS_FORM) &&
        headers_extract_mime(&((WebHeaders*)OP(HAS->headers))->h, &m)) {
        mime_serialize(&m, &t);
        mime_free(&m);
    }
    JSValue p = consume(w->w, b, as, t.n ? buf_str(&t) : S(""));
    buf_free(&t);
    return p;
}

WEB_OP(Body, arrayBuffer) { return take(w, AS_BUFFER); }

WEB_OP(Body, blob) { return take(w, AS_BLOB); }

WEB_OP(Body, bytes) { return take(w, AS_BYTES); }

WEB_OP(Body, formData) { return take(w, AS_FORM); }

WEB_OP(Body, json) { return take(w, AS_JSON); }

WEB_OP(Body, text) { return take(w, AS_TEXT); }

WEB_OP(Body, textStream) {
    WebBody* b = BODY;
    if (b && web_body_unusable(b))
        return web_type_error(w, web_body_used(b) ? "body stream already read"
                                                  : "body stream is locked");
    JSValue s;
    if (b)
        s = web_body_stream(w->w, HAS->body);
    else {
        s = web_readable(w->w, NULL, NULL, 0, 0, true);
        web_readable_close(w->w, s);
    }
    return web_text_stream(w->w, s);
}
