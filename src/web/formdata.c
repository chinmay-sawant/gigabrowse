#include "fetch.h"
#include "os.h"

JSValue web_blob_as_file(Web* w, const WebBlob* b, Str name);

/**
 * Tracer of FormData: the files in its entries.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void fd_trace(JSTracer* t, void* p) {
    WebFormData* f = p;
    for (size_t i = 0; i < f->e.n; i++)
        js_trace(t, f->e.p[i].file);
}

/**
 * Free the strings of an entry; its file belongs to the collector.
 * @param e (FormEntry*)
 * @return (void)
 */
static void entry_free(FormEntry* e) {
    free((char*)e->name.p);
    free((char*)e->value.p);
}

/**
 * Finalizer of FormData: free all entries.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void fd_free(JSRuntime* rt, void* p) {
    WebFormData* f = p;
    for (size_t i = 0; i < f->e.n; i++)
        entry_free(&f->e.p[i]);
    vec_free(&f->e);
}

/**
 * Return the value of an entry for script: a File or a string.
 * @param w (Web*)
 * @param e (const FormEntry*)
 * @return (JSValue)
 */
static JSValue entry_js(Web* w, const FormEntry* e) {
    return e->file ? e->file : web_str(w, e->value);
}

/**
 * Iterate FormData: give name and value of entry i; false past the end.
 * @param w (Web*)
 * @param p (void*)
 * @param i (u32)
 * @param k (JSValue*)
 * @param v (JSValue*)
 * @return (bool)
 */
static bool fd_pair(Web* w, void* p, u32 i, JSValue* k, JSValue* v) {
    WebFormData* f = p;
    if (i >= f->e.n)
        return false;
    *k = web_str(w, f->e.p[i].name);
    *v = entry_js(w, &f->e.p[i]);
    return true;
}

WEB_CLASS(FormData, .trace = fd_trace, .finalize = fd_free, .pair = fd_pair);

/**
 * Copy s with lone surrogates replaced (a USVString), NUL-terminated; the caller frees it.
 * @param s (Str)
 * @return (Str)
 */
static Str usv(Str s) {
    Buf b = {0};
    buf_puts(&b, s);
    web_usv(&b);
    buf_putc(&b, 0);
    return (Str){b.p, b.n - 1};
}

/**
 * Make an empty FormData object.
 * @param w (Web*)
 * @return (WebFormData*)
 */
WebFormData* web_formdata_new(Web* w) { return web_obj_new(w, WI_FormData, sizeof(WebFormData)); }

/**
 * Append a string entry; name and value are copied.
 * @param f (WebFormData*)
 * @param name (Str)
 * @param value (Str)
 * @return (void)
 */
void web_formdata_add(WebFormData* f, Str name, Str value) {
    vec_push(&f->e, (FormEntry){usv(name), usv(value), 0});
}

/**
 * Append a File entry; the name is copied.
 * @param f (WebFormData*)
 * @param name (Str)
 * @param file (JSValue)
 * @return (void)
 */
void web_formdata_add_file(WebFormData* f, Str name, JSValue file) {
    vec_push(&f->e, (FormEntry){usv(name), {0}, file});
}

#define FD ((WebFormData*)w->self)

WEB_CTOR(FormData) {
    Element *form = w->a[0].has ? w->a[0].p : NULL, *sub = w->a[1].has ? w->a[1].p : NULL;
    if (form && sub) {
        ControlType t = control_type(sub);
        if (t != CTL_SUBMIT && t != CTL_IMAGE)
            return web_type_error(w, "The specified element is not a submit button.");
        if (web_form_owner(sub) != form)
            return web_fail(w, "NotFoundError",
                            "The specified element is not owned by this form element.");
    }
    JSValue from = JS_UNDEFINED;
    if (form) {
        from = web_form_entries(w->w, form, sub);
        if (js_is_null(from))
            return web_fail(w, "InvalidStateError", "The form is constructing entry list.");
    }
    WebFormData* f = web_obj_new_ctor(w, sizeof *f);
    if (!f)
        return JS_EXCEPTION;
    WebFormData* g = form ? OP(from) : NULL;
    for (size_t i = 0; g && i < g->e.n; i++)
        if (g->e.p[i].file)
            web_formdata_add_file(f, g->e.p[i].name, g->e.p[i].file);
        else
            web_formdata_add(f, g->e.p[i].name, g->e.p[i].value);
    HOLD(from);
    return f->o.self;
}

/**
 * "Create an entry" from the arguments of append() or set(); a Blob becomes a File.
 * @param w (WCall*)
 * @return (FormEntry)
 */
static FormEntry entry_of(WCall* w) {
    FormEntry e = {.name = {str_dupz(w->a[0].s), w->a[0].s.n}};
    if (w->a[1].kind == WT_IFACE) {
        WebBlob* b = w->a[1].p;
        e.file     = b->file && !w->a[2].has ? w->a[1].v
                                             : web_blob_as_file(w->w, b,
                                                            w->a[2].has ? w->a[2].s
                                                                : b->file   ? b->name
                                                                            : S("blob"));
    } else
        e.value = (Str){str_dupz(w->a[1].s), w->a[1].s.n};
    return e;
}

/**
 * Remove the entries called name at index from and later.
 * @param f (WebFormData*)
 * @param from (size_t)
 * @param name (Str)
 * @return (void)
 */
static void drop(WebFormData* f, size_t from, Str name) {
    size_t n = from;
    for (size_t i = from; i < f->e.n; i++)
        if (str_eq(f->e.p[i].name, name))
            entry_free(&f->e.p[i]);
        else
            f->e.p[n++] = f->e.p[i];
    f->e.n = n;
}

WEB_OP(FormData, append) {
    FormEntry e = entry_of(w);
    vec_push(&FD->e, e);
    return JS_UNDEFINED;
}

WEB_OP(FormData, delete) {
    drop(FD, 0, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_OP(FormData, get) {
    for (size_t i = 0; i < FD->e.n; i++)
        if (str_eq(FD->e.p[i].name, w->a[0].s))
            return entry_js(w->w, &FD->e.p[i]);
    return JS_NULL;
}

WEB_OP(FormData, getAll) {
    JSValue a = js_array(w->w->cx, NULL, 0);
    for (size_t i = 0; i < FD->e.n; i++)
        if (str_eq(FD->e.p[i].name, w->a[0].s))
            js_array_push(w->w->cx, a, entry_js(w->w, &FD->e.p[i]));
    return a;
}

WEB_OP(FormData, has) {
    for (size_t i = 0; i < FD->e.n; i++)
        if (str_eq(FD->e.p[i].name, w->a[0].s))
            return JS_TRUE;
    return JS_FALSE;
}

WEB_OP(FormData, set) {
    WebFormData* f = FD;
    FormEntry e    = entry_of(w);
    for (size_t i = 0; i < f->e.n; i++)
        if (str_eq(f->e.p[i].name, e.name)) {
            entry_free(&f->e.p[i]);
            f->e.p[i] = e;
            drop(f, i + 1, e.name);
            return JS_UNDEFINED;
        }
    vec_push(&f->e, e);
    return JS_UNDEFINED;
}

/**
 * Append s with every CR, LF and CR LF turned into CR LF.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
void web_put_crlf(Str s, Buf* out) {
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] == '\r') {
            buf_puts(out, S("\r\n"));
            if (i + 1 < s.n && s.p[i + 1] == '\n')
                i++;
        } else if (s.p[i] == '\n')
            buf_puts(out, S("\r\n"));
        else
            buf_putc(out, s.p[i]);
    }
}

/**
 * Append s in the given charset; what it cannot hold becomes a numeric character reference.
 * @param charset (const char*)
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void encode(const char* charset, Str s, Buf* out) {
    if (!s.n)
        return;
    if (!strcmp(charset, "UTF-8"))
        buf_puts(out, s);
    else
        enc_encode(charset, s, true, out);
}

/**
 * Append s in charset for a quoted name: CR, LF and the quote are percent-encoded.
 * @param charset (const char*)
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void quoted(const char* charset, Str s, Buf* out) {
    Buf t = {0};
    encode(charset, s, &t);
    for (size_t i = 0; i < t.n; i++)
        if (t.p[i] == '\n')
            buf_puts(out, S("%0A"));
        else if (t.p[i] == '\r')
            buf_puts(out, S("%0D"));
        else if (t.p[i] == '"')
            buf_puts(out, S("%22"));
        else
            buf_putc(out, t.p[i]);
    buf_free(&t);
}

/**
 * Append f as multipart/form-data to out, and the random boundary it uses to boundary.
 * @param f (WebFormData*)
 * @param charset (const char*)
 * @param out (Buf*)
 * @param boundary (Buf*)
 * @return (void)
 */
void web_multipart_encode(WebFormData* f, const char* charset, Buf* out, Buf* boundary) {
    static const char abc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789AB";
    u8 r[16];
    os_random(r, sizeof r);
    buf_puts(boundary, S("----WebKitFormBoundary"));
    for (int i = 0; i < 16; i++)
        buf_putc(boundary, abc[r[i] & 63]);
    Str bd = buf_str(boundary);
    for (size_t i = 0; i < f->e.n; i++) {
        FormEntry* e = &f->e.p[i];
        Buf t        = {0};
        buf_printf(out, "--" STR_FMT "\r\nContent-Disposition: form-data; name=\"", STR_ARG(bd));
        web_put_crlf(e->name, &t);
        quoted(charset, buf_str(&t), out);
        buf_putc(out, '"');
        t.n = 0;
        if (e->file) {
            WebBlob* b = OP(e->file);
            buf_puts(out, S("; filename=\""));
            quoted(charset, b->name, out);
            buf_puts(out, S("\"\r\nContent-Type: "));
            buf_puts(out, b->type.n ? b->type : S("application/octet-stream"));
            buf_puts(out, S("\r\n\r\n"));
            buf_puts(out, blob_bytes(b));
        } else {
            buf_puts(out, S("\r\n\r\n"));
            web_put_crlf(e->value, &t);
            encode(charset, buf_str(&t), out);
        }
        buf_puts(out, S("\r\n"));
        buf_free(&t);
    }
    buf_printf(out, "--" STR_FMT "--\r\n", STR_ARG(bd));
}

/**
 * name="..." or filename="..." at *s; the escapes the encoder makes are undone.
 * @param s (Str*)
 * @param key (const char*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool take_param(Str* s, const char* key, Buf* out) {
    Str t = *s, k = str_c(key);
    if (!str_starts(t, k))
        return false;
    t = str_sub(t, k.n, t.n);
    if (!t.n || t.p[0] != '"')
        return false;
    size_t e = 1;
    while (e < t.n && t.p[e] != '"' && t.p[e] != '\r' && t.p[e] != '\n')
        e++;
    if (e == t.n || t.p[e] != '"')
        return false;
    Buf raw = {0};
    for (size_t i = 1; i < e; i++) {
        Str at = str_sub(t, i, i + 3);
        if (str_eq(at, S("%0A")) || str_eq(at, S("%0a"))) {
            buf_putc(&raw, '\n');
            i += 2;
        } else if (str_eq(at, S("%0D")) || str_eq(at, S("%0d"))) {
            buf_putc(&raw, '\r');
            i += 2;
        } else if (str_eq(at, S("%22"))) {
            buf_putc(&raw, '"');
            i += 2;
        } else
            buf_putc(&raw, t.p[i]);
    }
    EncDecoder* d = enc_decoder_new("UTF-8", false, true);
    enc_decode(d, buf_str(&raw), true, out);
    enc_decoder_free(d);
    buf_free(&raw);
    *s = str_sub(t, e + 1, t.n);
    return true;
}

typedef struct Part {
    Buf name, filename, type;
    bool has_name, has_file;
} Part;

/**
 * Free the buffers of a part.
 * @param p (Part*)
 * @return (void)
 */
static void part_free(Part* p) {
    buf_free(&p->name);
    buf_free(&p->filename);
    buf_free(&p->type);
}

/**
 * Read a Content-Disposition header of a part; false unless it is form-data.
 * @param p (Part*)
 * @param v (Str)
 * @return (bool)
 */
static bool part_disposition(Part* p, Str v) {
    if (!str_ieq(str_sub(v, 0, 9), S("form-data")))
        return false;
    v         = str_sub(v, 9, v.n);
    p->name.n = p->filename.n = 0;
    while (v.n && (v.p[0] == ';' || v.p[0] == ' ' || v.p[0] == '\t')) {
        while (v.n && (v.p[0] == ';' || v.p[0] == ' ' || v.p[0] == '\t'))
            v = str_sub(v, 1, v.n);
        if (take_param(&v, "name=", &p->name))
            p->has_name = true;
        else if (take_param(&v, "filename=", &p->filename))
            p->has_file = true;
        else {
            ptrdiff_t n = str_find_ch(v, ';');
            v           = n < 0 ? S("") : str_sub(v, (size_t)n, v.n);
        }
    }
    return true;
}

/**
 * Read the headers of a part, moving *in past the empty line; false when malformed or nameless.
 * @param p (Part*)
 * @param in (Str*)
 * @return (bool)
 */
static bool part_headers(Part* p, Str* in) {
    for (;;) {
        ptrdiff_t e = str_find(*in, S("\r\n"));
        if (e < 0)
            return false;
        Str l = str_sub(*in, 0, (size_t)e);
        *in   = str_sub(*in, (size_t)e + 2, in->n);
        if (!l.n)
            return p->has_name;
        ptrdiff_t c = str_find_ch(l, ':');
        if (c <= 0)
            return false;
        Str k = http_trim(str_sub(l, 0, (size_t)c)), v = http_trim(str_sub(l, (size_t)c + 1, l.n));
        if (str_ieq(k, S("content-type"))) {
            p->type.n = 0;
            buf_puts(&p->type, v);
        }
        if (str_ieq(k, S("content-disposition")) && !part_disposition(p, v))
            return false;
    }
}

/**
 * Append the entry a part stands for: a File if it has a filename, else its body as UTF-8 text.
 * @param w (Web*)
 * @param f (WebFormData*)
 * @param p (Part*)
 * @param body (Str)
 * @return (void)
 */
static void part_add(Web* w, WebFormData* f, Part* p, Str body) {
    Buf b = {0};
    if (p->has_file) {
        buf_puts(&b, body);
        web_formdata_add_file(f, buf_str(&p->name),
                              web_file(w, &b, p->type.n ? buf_str(&p->type) : S("text/plain"),
                                       buf_str(&p->filename), floor(wall_ms())));
        return;
    }
    web_decode_utf8(body, &b);
    web_formdata_add(f, p->name.n ? buf_str(&p->name) : S(""), b.n ? buf_str(&b) : S(""));
    buf_free(&b);
}

/**
 * Parse multipart/form-data into f; false when malformed, with the parts so far added.
 * @param w (Web*)
 * @param in (Str)
 * @param boundary (Str)
 * @param f (WebFormData*)
 * @return (bool)
 */
bool web_multipart_decode(Web* w, Str in, Str boundary, WebFormData* f) {
    Buf dash = {0}, end = {0};
    buf_puts(&dash, S("--"));
    buf_puts(&dash, boundary);
    buf_puts(&end, S("\r\n"));
    buf_puts(&end, buf_str(&dash));
    bool ok = false;
    while (str_starts(in, S("\r\n")))
        in = str_sub(in, 2, in.n);
    while (str_starts(in, buf_str(&dash))) {
        in = str_sub(in, dash.n, in.n);
        if (str_starts(in, S("--"))) {
            in = str_sub(in, 2, in.n);
            while (str_starts(in, S("\r\n")))
                in = str_sub(in, 2, in.n);
            ok = !in.n;
            break;
        }
        while (in.n && (in.p[0] == ' ' || in.p[0] == '\t'))
            in = str_sub(in, 1, in.n);
        if (!str_starts(in, S("\r\n")))
            break;
        in          = str_sub(in, 2, in.n);
        Part p      = {0};
        ptrdiff_t e = -1;
        if (part_headers(&p, &in))
            e = str_starts(in, buf_str(&dash)) ? 0 : str_find(in, buf_str(&end));
        if (e >= 0) {
            part_add(w, f, &p, str_sub(in, 0, (size_t)e));
            in = str_sub(in, (size_t)e + (str_starts(in, buf_str(&dash)) ? 0 : 2), in.n);
        }
        part_free(&p);
        if (e < 0)
            break;
    }
    buf_free(&dash);
    buf_free(&end);
    return ok;
}
