#include "av.h"
#include "fetch.h"
#include "os.h"

/**
 * Wrap the bytes of take, which is emptied, in a buffer with one reference.
 * @param take (Buf*)
 * @return (Bytes*)
 */
Bytes* bytes_new(Buf* take) {
    Bytes* b = xcalloc(1, sizeof *b);
    b->refs  = 1;
    b->b     = *take;
    *take    = (Buf){0};
    return b;
}

/**
 * Add a reference, atomically since workers share these buffers, and return b.
 * @param b (Bytes*)
 * @return (Bytes*)
 */
Bytes* bytes_ref(Bytes* b) {
    __atomic_fetch_add(&b->refs, 1, __ATOMIC_RELAXED);
    return b;
}

/**
 * Drop a reference and free the buffer with the last one; NULL is allowed.
 * @param b (Bytes*)
 * @return (void)
 */
void bytes_unref(Bytes* b) {
    if (b && __atomic_sub_fetch(&b->refs, 1, __ATOMIC_ACQ_REL) == 0) {
        buf_free(&b->b);
        free(b);
    }
}

/**
 * Return a malloc'd copy of s that the caller frees.
 * @param s (Str)
 * @return (Str)
 */
static Str own(Str s) { return (Str){str_dupz(s), s.n}; }

/**
 * Release the byte reference and the strings of a collected Blob or File.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void blob_free(JSRuntime* rt, void* p) {
    WebBlob* b = p;
    bytes_unref(b->b);
    free((char*)b->type.p);
    free((char*)b->name.p);
}

static JSValue blob_clone(Web* to, void* self);
static bool blob_save(Web* w, void* self, Buf* out);
static JSValue blob_load(Web* to, WebIfaceId id, Str s);
WEB_CLASS(Blob, .finalize = blob_free, .clone = blob_clone, .save = blob_save, .load = blob_load);
WEB_CLASS(File, .finalize = blob_free, .clone = blob_clone, .save = blob_save, .load = blob_load);

/**
 * Set the byte range and type of a new blob; takes over one reference to data.
 * @param b (WebBlob*)
 * @param data (Bytes*)
 * @param off (size_t)
 * @param n (size_t)
 * @param type (Str)
 * @return (void)
 */
static void init(WebBlob* b, Bytes* data, size_t off, size_t n, Str type) {
    b->b    = data;
    b->off  = off;
    b->n    = n;
    b->type = own(type);
}

/**
 * Append the lowercased type, or leave "" when it has characters outside U+0020..U+007E.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void type_norm(Str s, Buf* out) {
    for (size_t i = 0; i < s.n; i++) {
        if ((u8)s.p[i] < 0x20 || (u8)s.p[i] > 0x7E) {
            out->n = 0;
            return;
        }
        buf_putc(out, (char)ch_lower(s.p[i]));
    }
}

/**
 * Create a Blob or File over n bytes of data at off; takes over one reference to data.
 * @param w (Web*)
 * @param file (bool)
 * @param data (Bytes*)
 * @param off (size_t)
 * @param n (size_t)
 * @param type (Str)
 * @param name (Str)
 * @param mtime (f64)
 * @return (JSValue)
 */
static JSValue make(Web* w, bool file, Bytes* data, size_t off, size_t n, Str type, Str name,
                    f64 mtime) {
    WebBlob* b = web_obj_new(w, file ? WI_File : WI_Blob, sizeof *b);
    init(b, data, off, n, type);
    b->file  = file;
    b->name  = own(name);
    b->mtime = mtime;
    return b->o.self;
}

/**
 * Create a Blob from the bytes of take, which is emptied; the type is normalized.
 * @param w (Web*)
 * @param take (Buf*)
 * @param type (Str)
 * @return (JSValue)
 */
JSValue web_blob(Web* w, Buf* take, Str type) {
    Buf t = {0};
    type_norm(type, &t);
    size_t n  = take->n;
    JSValue v = make(w, false, bytes_new(take), 0, n, buf_str(&t), S(""), 0);
    buf_free(&t);
    return v;
}

/**
 * Create a Blob like web_blob, but keep the type exactly as given.
 * @param w (Web*)
 * @param take (Buf*)
 * @param type (Str)
 * @return (JSValue)
 */
JSValue web_blob_typed(Web* w, Buf* take, Str type) {
    size_t n = take->n;
    return make(w, false, bytes_new(take), 0, n, type, S(""), 0);
}

/**
 * Create a File from the bytes of take, which is emptied; mtime in ms since the epoch.
 * @param w (Web*)
 * @param take (Buf*)
 * @param type (Str)
 * @param name (Str)
 * @param mtime (f64)
 * @return (JSValue)
 */
JSValue web_file(Web* w, Buf* take, Str type, Str name, f64 mtime) {
    Buf t = {0};
    type_norm(type, &t);
    size_t n  = take->n;
    JSValue v = make(w, true, bytes_new(take), 0, n, buf_str(&t), name, mtime);
    buf_free(&t);
    return v;
}

/**
 * Create a Blob or File in another realm that shares the same bytes.
 * @param to (Web*)
 * @param self (void*)
 * @return (JSValue)
 */
static JSValue blob_clone(Web* to, void* self) {
    WebBlob* b = self;
    return make(to, b->file, bytes_ref(b->b), b->off, b->n, b->type, b->name, b->mtime);
}

/**
 * For other threads and for storage: lengths of type and name, the time, then these strings and the
 * bytes.
 * @param w (Web*)
 * @param self (void*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool blob_save(Web* w, void* self, Buf* out) {
    const WebBlob* b = self;
    size_t n[2]      = {b->type.n, b->name.n};
    UNUSED(w);
    buf_put(out, n, sizeof n);
    buf_put(out, &b->mtime, sizeof b->mtime);
    buf_puts(out, b->type);
    buf_puts(out, b->name);
    buf_puts(out, blob_bytes(b));
    return true;
}

/**
 * Rebuild a Blob or File from the bytes blob_save wrote; null when they are malformed.
 * @param to (Web*)
 * @param id (WebIfaceId)
 * @param s (Str)
 * @return (JSValue)
 */
static JSValue blob_load(Web* to, WebIfaceId id, Str s) {
    size_t n[2];
    f64 mtime;
    if (s.n < sizeof n + sizeof mtime)
        return JS_NULL;
    memcpy(n, s.p, sizeof n);
    memcpy(&mtime, s.p + sizeof n, sizeof mtime);
    s = str_sub(s, sizeof n + sizeof mtime, s.n);
    if (n[0] > s.n || n[1] > s.n - n[0])
        return JS_NULL;
    Buf b = {0};
    buf_puts(&b, str_sub(s, n[0] + n[1], s.n));
    size_t size = b.n;
    return make(to, id == WI_File, bytes_new(&b), 0, size, str_sub(s, 0, n[0]),
                str_sub(s, n[0], n[0] + n[1]), mtime);
}

/**
 * Create a File with the given name that shares the bytes of b.
 * @param w (Web*)
 * @param b (const WebBlob*)
 * @param name (Str)
 * @return (JSValue)
 */
JSValue web_blob_as_file(Web* w, const WebBlob* b, Str name) {
    return make(w, true, bytes_ref(b->b), b->off, b->n, b->type, name,
                b->file ? b->mtime : floor(wall_ms()));
}

/**
 * Return the bytes of an ArrayBuffer or view argument, borrowed; "" for anything else.
 * @param v (const WVal*)
 * @return (Str)
 */
Str web_buffer_arg(const WVal* v) {
    u8* p;
    size_t n;
    JSArrayType t;
    bool view;
    return js_buffer_bytes(v->v, &p, &n, &t, &view) && n ? str_n((char*)p, n) : S("");
}

/**
 * Append the bytes of all blob parts; native turns line ends in strings into "\n".
 * @param parts (const WSeq*)
 * @param native (bool)
 * @param out (Buf*)
 * @return (void)
 */
static void gather(const WSeq* parts, bool native, Buf* out) {
    for (u32 i = 0; i < parts->n; i++) {
        const WVal* v = &parts->v[i];
        if (v->kind == WT_IFACE)
            buf_puts(out, blob_bytes(v->p));
        else if (v->kind == WT_USV || v->kind == WT_STR) {
            if (!native) {
                buf_puts(out, v->s);
                continue;
            }
            for (size_t k = 0; k < v->s.n; k++) {
                char c = v->s.p[k];
                if (c == '\r') {
                    buf_putc(out, '\n');
                    if (k + 1 < v->s.n && v->s.p[k + 1] == '\n')
                        k++;
                } else
                    buf_putc(out, c);
            }
        } else
            buf_puts(out, web_buffer_arg(v));
    }
}

#define BLOB ((WebBlob*)w->self)

/**
 * Create the object of a Blob or File constructor call; NULL when it threw.
 * @param w (WCall*)
 * @param parts (const WVal*)
 * @param type (Str)
 * @param native (bool)
 * @return (WebBlob*)
 */
static WebBlob* construct(WCall* w, const WVal* parts, Str type, bool native) {
    WebBlob* b = web_obj_new_ctor(w, sizeof *b);
    if (!b)
        return NULL;
    Buf data = {0}, t = {0};
    if (parts->has)
        gather(&parts->seq, native, &data);
    type_norm(type, &t);
    size_t n = data.n;
    init(b, bytes_new(&data), 0, n, buf_str(&t));
    buf_free(&t);
    return b;
}

WEB_CTOR(Blob) {
    WebBlob* b = construct(w, &w->a[0], w->a[1].dict[WD_BlobPropertyBag_type].s,
                           w->a[1].dict[WD_BlobPropertyBag_endings].e == WE_EndingType_native);
    return b ? b->o.self : JS_EXCEPTION;
}

WEB_CTOR(File) {
    const WVal* o = w->a[2].dict;
    WebBlob* b    = construct(w, &w->a[0], o[WD_FilePropertyBag_type].s,
                              o[WD_FilePropertyBag_endings].e == WE_EndingType_native);
    if (!b)
        return JS_EXCEPTION;
    b->file  = true;
    b->name  = own(w->a[1].s);
    b->mtime = o[WD_FilePropertyBag_lastModified].has ? (f64)o[WD_FilePropertyBag_lastModified].l
                                                      : floor(wall_ms());
    return b->o.self;
}

WEB_GET(Blob, size) { return js_number((f64)BLOB->n); }

WEB_GET(Blob, type) { return web_str(w->w, BLOB->type); }

WEB_GET(File, name) { return web_str(w->w, BLOB->name); }

WEB_GET(File, lastModified) { return js_number(BLOB->mtime); }

/**
 * Resolve a slice() position against size n: negative counts from the end, dflt when absent.
 * @param v (const WVal*)
 * @param n (size_t)
 * @param dflt (size_t)
 * @return (size_t)
 */
static size_t rel(const WVal* v, size_t n, size_t dflt) {
    if (!v->has)
        return dflt;
    return v->l < 0 ? (size_t)MAX((i64)n + v->l, 0) : (size_t)MIN((u64)v->l, (u64)n);
}

WEB_OP(Blob, slice) {
    WebBlob* b  = BLOB;
    size_t from = rel(&w->a[0], b->n, 0), to = rel(&w->a[1], b->n, b->n);
    Buf t = {0};
    if (w->a[2].has)
        type_norm(w->a[2].s, &t);
    JSValue v = make(w->w, false, bytes_ref(b->b), b->off + from, to > from ? to - from : 0,
                     buf_str(&t), S(""), 0);
    buf_free(&t);
    return v;
}

/**
 * Append s decoded as UTF-8, bad bytes as U+FFFD, with or without a leading BOM.
 * @param s (Str)
 * @param keep_bom (bool)
 * @param out (Buf*)
 * @return (void)
 */
static void decode(Str s, bool keep_bom, Buf* out) {
    EncDecoder* d = enc_decoder_new("UTF-8", false, keep_bom);
    enc_decode(d, s, true, out);
    enc_decoder_free(d);
}

/**
 * Append s as valid UTF-8, dropping a leading BOM ("UTF-8 decode").
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
void web_decode_utf8(Str s, Buf* out) { decode(s, false, out); }

/**
 * Append s as valid UTF-8, keeping a leading BOM ("UTF-8 decode without BOM").
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
void web_decode_utf8_keep(Str s, Buf* out) { decode(s, true, out); }

/**
 * Decode bytes as UTF-8 into a JS string.
 * @param w (Web*)
 * @param s (Str)
 * @return (JSValue)
 */
static JSValue text_of(Web* w, Str s) {
    Buf b = {0};
    web_decode_utf8(s, &b);
    JSValue v = web_str(w, buf_str(&b));
    buf_free(&b);
    return v;
}

WEB_OP(Blob, text) { return web_resolved(w->w, text_of(w->w, blob_bytes(BLOB))); }

WEB_OP(Blob, arrayBuffer) {
    JSValue v = js_arraybuffer(w->w->cx, blob_bytes(BLOB).p, BLOB->n);
    return js_is_exception(v) ? v : web_resolved(w->w, v);
}

WEB_OP(Blob, bytes) {
    JSValue v = web_u8(w->w, blob_bytes(BLOB));
    return js_is_exception(v) ? v : web_resolved(w->w, v);
}

typedef struct BlobRead {
    WebState s;
    JSValue blob, stream;
    size_t at;
} BlobRead;

/**
 * Mark the blob being read and its stream.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void read_trace(JSTracer* t, void* p) {
    js_trace(t, ((BlobRead*)p)->blob);
    js_trace(t, ((BlobRead*)p)->stream);
}

/**
 * Pull callback of a blob stream: enqueue the next 64 KiB, or close at the end.
 * @param w (Web*)
 * @param d (JSValue)
 * @param ctl (JSValue)
 * @param u (JSValue)
 * @return (JSValue)
 */
static JSValue read_pull(Web* w, JSValue d, JSValue ctl, JSValue u) {
    BlobRead* r = OP(d);
    Str all = blob_bytes(OP(r->blob)), part = str_sub(all, r->at, r->at + 65536);
    if (!part.n) {
        web_readable_close(w, r->stream);
        return JS_UNDEFINED;
    }
    JSValue c = web_u8(w, part);
    if (js_is_exception(c))
        return c;
    r->at += part.n;
    return web_readable_enqueue(w, r->stream, c) ? JS_UNDEFINED : JS_EXCEPTION;
}

/**
 * Return a ReadableStream of the bytes of a Blob object.
 * @param w (Web*)
 * @param blob (JSValue)
 * @return (JSValue)
 */
JSValue web_blob_stream(Web* w, JSValue blob) {
    BlobRead* r = web_state_new(w, sizeof *r, read_trace, NULL);
    JSValue d   = r->s.self;
    r->blob     = blob;
    r->stream   = web_readable(w, read_pull, NULL, d, 0, true);
    return r->stream;
}

WEB_OP(Blob, stream) { return web_blob_stream(w->w, w->this_val); }

WEB_OP(Blob, textStream) { return web_text_stream(w->w, web_blob_stream(w->w, w->this_val)); }

typedef struct Files {
    WebObj o;
    VEC(JSValue) f;
} Files;

/**
 * Mark the File objects of a FileList.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void files_trace(JSTracer* t, void* p) {
    Files* l = p;
    for (size_t i = 0; i < l->f.n; i++)
        js_trace(t, l->f.p[i]);
}

/**
 * Free the array of a collected FileList.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void files_free(JSRuntime* rt, void* p) { vec_free(&((Files*)p)->f); }

/**
 * Return the number of files in the list.
 * @param w (Web*)
 * @param p (void*)
 * @return (u32)
 */
static u32 files_length(Web* w, void* p) { return (u32)((Files*)p)->f.n; }

/**
 * Return the i-th File, or JS_EMPTY past the end.
 * @param w (Web*)
 * @param p (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue files_item(Web* w, void* p, u32 i) {
    Files* l = p;
    return i < l->f.n ? l->f.p[i] : JS_EMPTY;
}

/**
 * Clone a FileList and its files into another realm.
 * @param to (Web*)
 * @param p (void*)
 * @return (JSValue)
 */
static JSValue files_clone(Web* to, void* p) {
    Files* l     = p;
    JSValue hold = js_array(to->cx, NULL, 0);
    for (size_t i = 0; i < l->f.n; i++)
        js_array_push(to->cx, hold, blob_clone(to, OP(l->f.p[i])));
    JSValue v = web_file_list(to, NULL, 0);
    for (size_t i = 0; i < l->f.n; i++)
        vec_push(&((Files*)OP(v))->f, js_get_index(to->cx, hold, (u32)i));
    return v;
}

static const WebLegacy files_legacy = {.length = files_length, .item = files_item};
WEB_CLASS(FileList, .trace = files_trace, .finalize = files_free, .legacy = &files_legacy,
          .clone = files_clone);

/**
 * Create a FileList of n File objects.
 * @param w (Web*)
 * @param files (const JSValue*)
 * @param n (u32)
 * @return (JSValue)
 */
JSValue web_file_list(Web* w, const JSValue* files, u32 n) {
    Files* l = web_obj_new(w, WI_FileList, sizeof *l);
    for (u32 i = 0; i < n; i++)
        vec_push(&l->f, files[i]);
    return l->o.self;
}

WEB_GET(FileList, length) { return js_int((i32)files_length(w->w, w->self)); }

WEB_OP(FileList, item) {
    JSValue v = files_item(w->w, w->self, w->a[0].u);
    return v ? v : JS_NULL;
}

/**
 * Fire a ProgressEvent of the given type at target.
 * @param w (Web*)
 * @param target (JSValue)
 * @param type (const char*)
 * @param computable (bool)
 * @param loaded (f64)
 * @param total (f64)
 * @return (void)
 */
void web_progress(Web* w, JSValue target, const char* type, bool computable, f64 loaded,
                  f64 total) {
    WebEvent* e = web_event_new(w, WI_ProgressEvent, str_c(type), (EventInit){0});
    web_event_set(e, "lengthComputable", js_bool(computable));
    web_event_set(e, "loaded", js_number(loaded));
    web_event_set(e, "total", js_number(total));
    web_dispatch(w, target, e);
}

/**
 * Append s in padded standard base64.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
void web_base64(Str s, Buf* out) {
    static const char d[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    buf_reserve(out, s.n / 3 * 4 + 4);
    for (size_t i = 0; i < s.n; i += 3) {
        u32 v = (u32)(u8)s.p[i] << 16 | (i + 1 < s.n ? (u32)(u8)s.p[i + 1] << 8 : 0) |
                (i + 2 < s.n ? (u8)s.p[i + 2] : 0);
        buf_putc(out, d[v >> 18]);
        buf_putc(out, d[v >> 12 & 63]);
        buf_putc(out, i + 1 < s.n ? d[v >> 6 & 63] : '=');
        buf_putc(out, i + 2 < s.n ? d[v & 63] : '=');
    }
}

enum { READ_BUFFER, READ_BINARY, READ_TEXT, READ_URL };

typedef struct Reader {
    WebTarget t;
    u8 state, how;
    u32 run;
    JSValue result, error, blob;
    const char* enc;
} Reader;

/**
 * Mark the result, the error and the blob of a FileReader.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void reader_trace(JSTracer* t, void* p) {
    Reader* r = p;
    js_trace(t, r->result);
    js_trace(t, r->error);
    js_trace(t, r->blob);
}

WEB_CLASS(FileReader, .trace = reader_trace);
#define FR ((Reader*)w->self)

WEB_CTOR(FileReader) {
    Reader* r = web_obj_new_ctor(w, sizeof *r);
    return r ? r->t.o.self : JS_EXCEPTION;
}

WEB_GET(FileReader, readyState) { return js_int(FR->state); }

WEB_GET(FileReader, result) { return FR->result ? FR->result : JS_NULL; }

WEB_GET(FileReader, error) { return FR->error ? FR->error : JS_NULL; }

/**
 * Turn the blob into the result the read method asked for ("package data"); may throw.
 * @param w (Web*)
 * @param r (Reader*)
 * @return (JSValue)
 */
static JSValue package(Web* w, Reader* r) {
    WebBlob* b = OP(r->blob);
    Str s      = blob_bytes(b);
    Buf o      = {0};
    if (r->how == READ_BUFFER)
        return js_arraybuffer(w->cx, s.p, s.n);
    if (r->how == READ_BINARY)
        latin1_to_utf8((const u8*)s.p, s.n, &o);
    if (r->how == READ_URL) {
        buf_puts(&o, S("data:"));
        buf_puts(&o, b->type.n ? b->type : S("application/octet-stream"));
        buf_puts(&o, S(";base64,"));
        web_base64(s, &o);
    }
    if (r->how == READ_TEXT) {
        const char* enc = r->enc;
        if (!enc) {
            MimeType m;
            if (mime_parse(b->type, &m)) {
                Str c = mime_param(&m, S("charset"));
                if (c.p)
                    enc = enc_for_label(c);
                mime_free(&m);
            }
        }
        if (str_starts(s, S("\xEF\xBB\xBF")))
            enc = "UTF-8";
        else if (str_starts(s, S("\xFE\xFF")))
            enc = "UTF-16BE";
        else if (str_starts(s, S("\xFF\xFE")))
            enc = "UTF-16LE";
        EncDecoder* d = enc_decoder_new(enc ? enc : "UTF-8", false, false);
        enc_decode(d, s, true, &o);
        enc_decoder_free(d);
    }
    JSValue v = web_str(w, buf_str(&o));
    buf_free(&o);
    return v;
}

/**
 * Task: fire "loadstart" unless the read was aborted or replaced meanwhile.
 * @param w (Web*)
 * @param rv (JSValue)
 * @param run (void*)
 * @return (void)
 */
static void read_begin(Web* w, JSValue rv, void* run) {
    Reader* r = OP(rv);
    if (r->state == 1 && r->run == (u32)(uintptr_t)run)
        web_progress(w, rv, "loadstart", true, 0, (f64)((WebBlob*)OP(r->blob))->n);
}

/**
 * Task: finish the read with progress, load or error, and loadend events.
 * @param w (Web*)
 * @param rv (JSValue)
 * @param run (void*)
 * @return (void)
 */
static void read_end(Web* w, JSValue rv, void* run) {
    Reader* r = OP(rv);
    if (r->state != 1 || r->run != (u32)(uintptr_t)run)
        return;
    f64 n = (f64)((WebBlob*)OP(r->blob))->n;
    if (n)
        web_progress(w, rv, "progress", true, n, n);
    if (r->state != 1 || r->run != (u32)(uintptr_t)run)
        return;
    JSValue v = package(w, r);
    r->state  = 2;
    bool ok   = !js_is_exception(v);
    if (ok)
        r->result = v;
    else {
        web_take(w);
        r->error = web_dom_exception(w, S("NotReadableError"), S("The file could not be read"));
    }
    web_progress(w, rv, ok ? "load" : "error", true, n, n);
    if (r->state != 1)
        web_progress(w, rv, "loadend", true, n, n);
    if (r->state != 1)
        web_unkeep(w, r);
}

/**
 * Start a FileReader read of the first argument; throws while another one is running.
 * @param w (WCall*)
 * @param how (u8)
 * @return (JSValue)
 */
static JSValue begin(WCall* w, u8 how) {
    Reader* r = FR;
    if (r->state == 1)
        return web_fail(w, "InvalidStateError", "The object is already busy reading Blobs.");
    r->state  = 1;
    r->how    = how;
    r->result = r->error = 0;
    r->blob              = w->a[0].v;
    r->enc               = NULL;
    if (how == READ_TEXT && w->a[1].has)
        r->enc = enc_for_label(w->a[1].s);
    r->run++;
    web_keep(w->w, r);
    web_post_task(w->w, read_begin, w->this_val, (void*)(uintptr_t)r->run, 0);
    web_post_task(w->w, read_end, w->this_val, (void*)(uintptr_t)r->run, 0);
    return JS_UNDEFINED;
}

WEB_OP(FileReader, readAsArrayBuffer) { return begin(w, READ_BUFFER); }

WEB_OP(FileReader, readAsBinaryString) { return begin(w, READ_BINARY); }

WEB_OP(FileReader, readAsText) { return begin(w, READ_TEXT); }

WEB_OP(FileReader, readAsDataURL) { return begin(w, READ_URL); }

WEB_OP(FileReader, abort) {
    Reader* r = FR;
    r->result = 0;
    if (r->state != 1)
        return JS_UNDEFINED;
    r->state = 2;
    r->run++;
    r->error = web_dom_exception(w->w, S("AbortError"), S("The user aborted a request."));
    web_progress(w->w, w->this_val, "abort", false, 0, 0);
    if (r->state != 1)
        web_progress(w->w, w->this_val, "loadend", false, 0, 0);
    if (r->state != 1)
        web_unkeep(w->w, r);
    return JS_UNDEFINED;
}

typedef struct BlobUrl {
    Web* w;
    Bytes* b;
    size_t off, n;
    Str type;
    f64 revoked;
    u64 owner;
    Str key;
} BlobUrl;

static Map urls;
static pthread_mutex_t urls_mu = PTHREAD_MUTEX_INITIALIZER;

/**
 * Remove a blob URL and its byte reference from the table; the caller holds the lock.
 * @param url (Str)
 * @return (void)
 */
static void drop_url(Str url) {
    BlobUrl* u = map_get(&urls, url);
    if (!u)
        return;
    map_del(&urls, url);
    bytes_unref(u->b);
    free((char*)u->type.p);
    free((char*)u->key.p);
    free(u);
}

enum { GRACE_MS = 3000, GRACE_MAX = 32 << 20 };

/**
 * Drop the URLs revoked more than GRACE_MS ago; the caller holds the lock.
 * @return (void)
 */
static void sweep(void) {
    f64 now = now_ms();
    for (size_t i = 0; i < urls.cap;) {
        BlobUrl* u = urls.ents[i].used ? urls.ents[i].val : NULL;
        if (!u || !u->revoked || now - u->revoked < GRACE_MS) {
            i++;
            continue;
        }
        Str key = own(urls.ents[i].key);
        drop_url(key);
        free((char*)key.p);
        i = 0;
    }
}

/**
 * Tell whether a blob URL, fragment ignored, exists and has not been revoked.
 * @param url (Str)
 * @return (bool)
 */
bool web_blob_url_live(Str url) {
    ptrdiff_t h = str_find_ch(url, '#');
    pthread_mutex_lock(&urls_mu);
    BlobUrl* u = map_get(&urls, h < 0 ? url : str_sub(url, 0, (size_t)h));
    bool live  = u && !u->revoked;
    pthread_mutex_unlock(&urls_mu);
    return live;
}

/**
 * Tell whether two storage keys are of one browser and below pages of one site. Without a site
 * there, nothing but the same page will do.
 * @param a (Str)
 * @param b (Str)
 * @return (bool)
 */
static bool same_partition(Str a, Str b) {
    if (str_eq(a, b))
        return true;
    Buf x = {0}, y = {0};
    net_keep_host(a, &x);
    net_keep_host(b, &y);
    bool same = x.n && str_eq(buf_str(&x), buf_str(&y));
    if (same && str_eq(buf_str(&x), S("null")))
        same = str_eq(str_sub(a, (size_t)str_find_ch(a, '^'), a.n),
                      str_sub(b, (size_t)str_find_ch(b, '^'), b.n));
    buf_free(&x);
    buf_free(&y);
    return same && net_key_serial(&a) == net_key_serial(&b);
}

/**
 * Return false for a blob URL that is not for w: one made below the page of another site, or by a
 * different opaque origin, all of which are spelled blob:null/.
 * @param w (Web*)
 * @param url (Str)
 * @return (bool)
 */
bool web_blob_url_mine(Web* w, Str url) {
    if (!str_starts(url, S("blob:")))
        return true;
    Buf key = {0};
    web_storage_key(w, &key);
    ptrdiff_t h = str_find_ch(url, '#');
    pthread_mutex_lock(&urls_mu);
    BlobUrl* u = map_get(&urls, h < 0 ? url : str_sub(url, 0, (size_t)h));
    bool mine  = !u || (str_starts(url, S("blob:null/")) ? u->owner == web_blob_owner(w)
                                                         : same_partition(u->key, buf_str(&key)));
    pthread_mutex_unlock(&urls_mu);
    buf_free(&key);
    return mine;
}

/**
 * Append the bytes and type behind a blob URL; false when there is none. Thread-safe.
 * @param url (Str)
 * @param body (Buf*)
 * @param type (Buf*)
 * @return (bool)
 */
bool web_blob_url_get(Str url, Buf* body, Buf* type) {
    pthread_mutex_lock(&urls_mu);
    BlobUrl* u = map_get(&urls, url);
    if (u && u->n)
        buf_put(body, u->b->b.p + u->off, u->n);
    if (u)
        buf_puts(type, u->type);
    pthread_mutex_unlock(&urls_mu);
    return u;
}

/**
 * Adapt web_blob_url_get to the resolver callback of the network layer.
 * @param ud (void*)
 * @param url (Str)
 * @param body (Buf*)
 * @param type (Buf*)
 * @return (bool)
 */
static bool resolver(void* ud, Str url, Buf* body, Buf* type) {
    return web_blob_url_get(url, body, type);
}

/**
 * Drop all blob URLs a realm created, when it goes away.
 * @param w (Web*)
 * @return (void)
 */
void web_blob_urls_drop(Web* w) {
    pthread_mutex_lock(&urls_mu);
    VEC(Str) mine = {0};
    for (size_t i = 0; i < urls.cap; i++)
        if (urls.ents[i].used && urls.ents[i].val && ((BlobUrl*)urls.ents[i].val)->w == w)
            vec_push(&mine, own(urls.ents[i].key));
    for (size_t i = 0; i < mine.n; i++) {
        drop_url(mine.p[i]);
        free((char*)mine.p[i].p);
    }
    vec_free(&mine);
    pthread_mutex_unlock(&urls_mu);
}

/**
 * Let the network layer of this realm load blob URLs.
 * @param w (Web*)
 * @return (void)
 */
void web_blob_urls_init(Web* w) {
    Net* net = web_net(w);
    if (net)
        net_set_blob_resolver(net, resolver, NULL);
}

/**
 * Appends a new blob: URL.
 * @param w (Web*)
 * @param u (Buf*)
 * @return (void)
 */
static void new_url(Web* w, Buf* u) {
    web_blob_urls_init(w);
    u8 r[16];
    os_random(r, sizeof r);
    r[6] = (r[6] & 15) | 64;
    r[8] = (r[8] & 63) | 128;
    buf_puts(u, S("blob:"));
    web_origin(w, u);
    buf_putc(u, '/');
    for (int i = 0; i < 16; i++)
        buf_printf(u, "%s%02x", i == 4 || i == 6 || i == 8 || i == 10 ? "-" : "", r[i]);
}

/**
 * Registers a part of some bytes, which gets a reference, and appends its new blob URL.
 * @param w (Web*)
 * @param b (Bytes*)
 * @param off (size_t)
 * @param n (size_t)
 * @param type (Str)
 * @param u (Buf*)
 * @return (void)
 */
static void register_url(Web* w, Bytes* b, size_t off, size_t n, Str type, Buf* u) {
    new_url(w, u);
    BlobUrl* x = xcalloc(1, sizeof *x);
    Buf key    = {0};
    web_storage_key(w, &key);
    *x = (BlobUrl){w, bytes_ref(b), off, n, own(type), 0, web_blob_owner(w), own(buf_str(&key))};
    buf_free(&key);
    pthread_mutex_lock(&urls_mu);
    sweep();
    map_set(&urls, buf_str(u), x);
    pthread_mutex_unlock(&urls_mu);
}

/**
 * Makes a blob URL for some bytes, which it takes. It lives as long as the realm.
 * @param w (Web*)
 * @param take (Buf*)
 * @param type (Str)
 * @param url (Buf*)
 * @return (void)
 */
void web_blob_url(Web* w, Buf* take, Str type, Buf* url) {
    Bytes* b = bytes_new(take);
    register_url(w, b, 0, b->b.n, type, url);
    bytes_unref(b);
}

WEB_OP(URL, createObjectURL) {
    WebBlob* b = web_unwrap(w->a[0].v, WI_Blob);
    Buf u      = {0};
    if (b)
        register_url(w->w, b->b, b->off, b->n, b->type, &u);
    else {
        new_url(w->w, &u);
        av_source_url(w, w->a[0].v, buf_str(&u));
    }
    JSValue v = web_str(w->w, buf_str(&u));
    buf_free(&u);
    return v;
}

WEB_OP(URL, revokeObjectURL) {
    Url u;
    if (!url_parse(w->a[0].s, NULL, &u))
        return JS_UNDEFINED;
    if (!w->w->worker)
        av_source_revoke(u.href);
    Buf mine = {0}, its = {0};
    web_origin(w->w, &mine);
    url_origin(&u, &its);
    pthread_mutex_lock(&urls_mu);
    BlobUrl* x = map_get(&urls, u.href);
    bool same  = str_eq(buf_str(&mine), buf_str(&its)) && !str_eq(buf_str(&its), S("null"));
    if (x && (same || x->owner == web_blob_owner(w->w))) {
        if (x->n > GRACE_MAX)
            drop_url(u.href);
        else if (!x->revoked)
            x->revoked = now_ms();
    }
    sweep();
    pthread_mutex_unlock(&urls_mu);
    buf_free(&mine);
    buf_free(&its);
    url_free(&u);
    return JS_UNDEFINED;
}
