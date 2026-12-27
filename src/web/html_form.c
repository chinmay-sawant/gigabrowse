#include "forms.h"
#include "fetch.h"

/**
 * Tell whether e is a "listed element", form-associated custom elements included.
 * @param e (const Element*)
 * @return (bool)
 */
bool web_is_listed(const Element* e) {
    if (e->ns != NS_HTML)
        return false;
    switch (e->tag) {
    case T_button:
    case T_fieldset:
    case T_input:
    case T_object:
    case T_output:
    case T_select:
    case T_textarea:
        return true;
    }
    return web_ce_is_face(e);
}

/**
 * Tell whether e belongs in form.elements: listed, owned by form, and no image button.
 * @param e (Element*)
 * @param form (const Element*)
 * @return (bool)
 */
static bool shown_in_elements(Element* e, const Element* form) {
    return web_is_listed(e) && !(e->tag == T_input && control_type(e) == CTL_IMAGE) &&
           web_form_owner(e) == form;
}

/**
 * Collect the controls of the form `me` in tree order, for form.elements.
 * @param c (struct Coll*)
 * @param me (Node*)
 * @param a (Atom)
 * @return (void)
 */
static void fill_elements(struct Coll* c, Node* me, Atom a) {
    Node* r = node_root(me);
    for (Node* n = r; n; n = node_next(n, r))
        if (is_el(n) && shown_in_elements((Element*)n, (Element*)me))
            web_coll_add(c, n);
}

/**
 * Tell whether e has name as its id or name attribute.
 * @param e (const Element*)
 * @param name (Atom)
 * @return (bool)
 */
static bool called(const Element* e, Atom name) {
    return e->id == name || str_eq(el_get(e, A_name), atom_str(name));
}

/**
 * Collect the controls of the form `me` with id or name a, for a RadioNodeList.
 * @param c (struct Coll*)
 * @param me (Node*)
 * @param a (Atom)
 * @return (void)
 */
static void fill_radio(struct Coll* c, Node* me, Atom a) {
    Node* r = node_root(me);
    for (Node* n = r; n; n = node_next(n, r))
        if (is_el(n) && called((Element*)n, a) && shown_in_elements((Element*)n, (Element*)me))
            web_coll_add(c, n);
}

/**
 * Collect the images of the form `me` with id or name a, for a RadioNodeList.
 * @param c (struct Coll*)
 * @param me (Node*)
 * @param a (Atom)
 * @return (void)
 */
static void fill_images(struct Coll* c, Node* me, Atom a) {
    Node* r = node_root(me);
    for (Node* n = r; n; n = node_next(n, r))
        if (el_is(n, T_img) && called((Element*)n, a) &&
            web_form_owner((Element*)n) == (Element*)me)
            web_coll_add(c, n);
}

/**
 * Return the live form.elements collection, the same object each time.
 * @param w (Web*)
 * @param form (Element*)
 * @return (JSValue)
 */
static JSValue elements(Web* w, Element* form) {
    static const char k;
    JSValue v = *web_same(w, form, WI_Element, &k);
    if (!v) {
        v = web_collection_fill(w, WI_HTMLFormControlsCollection, &form->n, fill_elements, 0);
        *web_same(w, form, WI_Element, &k) = v;
    }
    return v;
}

/**
 * Return the C object behind form.elements.
 * @param w (Web*)
 * @param form (Element*)
 * @return (void*)
 */
static void* elements_of(Web* w, Element* form) {
    return web_unwrap(elements(w, form), WI_HTMLFormControlsCollection);
}

/**
 * Tell whether an element has this id or name.
 * @param e (const Element*)
 * @param a (Atom) the name as an atom, 0 when no id has it
 * @param name (Str)
 * @return (bool)
 */
static bool is_named(const Element* e, Atom a, Str name) {
    return (a && e->id == a) || (e->attrs.n && str_eq(el_get(e, A_name), name));
}

/**
 * Tell whether any element in the tree of a form has this id or name.
 * @param form (Element*)
 * @param a (Atom) the name as an atom, 0 when no id has it
 * @param name (Str)
 * @param images (bool) look at <img> only
 * @return (bool)
 */
static bool any_named(Element* form, Atom a, Str name, bool images) {
    Node* top = node_root(&form->n);
    for (Node* n = top; n; n = node_next(n, top))
        if ((images ? el_is(n, T_img) : is_el(n)) && is_named((Element*)n, a, name))
            return true;
    return false;
}

/**
 * One element, or a live list of all that go by the name. JS_EMPTY when there is none.
 * @param w (Web*)
 * @param form (Element*)
 * @param name (Str)
 * @param images (bool)
 * @return (JSValue)
 */
static JSValue by_name(Web* w, Element* form, Str name, bool images) {
    Atom a = name.n ? atom_find(name) : 0;
    if (!name.n || !any_named(form, a, name, false))
        return JS_EMPTY;
    void* c   = elements_of(w, form);
    Node* one = NULL;
    int k     = 0;
    for (u32 i = 0, n = web_collection_length(c); i < n && k < 2; i++) {
        Node* e = web_collection_item(c, i);
        if (is_named((Element*)e, a, name) && !k++)
            one = e;
    }
    if (k == 1)
        return web_wrap_node(w, one);
    if (k)
        return web_collection_fill(w, WI_RadioNodeList, &form->n, fill_radio, atom(name));
    if (!images || !any_named(form, a, name, true))
        return JS_EMPTY;
    JSValue v = web_collection_fill(w, WI_RadioNodeList, &form->n, fill_images, atom(name));
    u32 n     = web_collection_length(web_unwrap(v, WI_RadioNodeList));
    return !n       ? JS_EMPTY
           : n == 1 ? web_wrap_node(w, web_collection_item(web_unwrap(v, WI_RadioNodeList), 0))
                    : v;
}

/**
 * Named getter of HTMLFormControlsCollection.
 * @param w (Web*)
 * @param self (void*)
 * @param name (Str)
 * @return (JSValue)
 */
static JSValue ctl_named(Web* w, void* self, Str name) {
    Node* f = web_coll_root(self);
    return f ? by_name(w, (Element*)f, name, false) : JS_EMPTY;
}

static const WebLegacy ctl_legacy = {
    .length = web_coll_length, .item = web_coll_item, .named = ctl_named, .names = web_coll_names};
WEB_CLASS(HTMLFormControlsCollection, .trace = web_coll_trace, .finalize = web_coll_finalize,
          .legacy = &ctl_legacy);

WEB_OP(HTMLFormControlsCollection, namedItem) {
    JSValue v = ctl_named(w->w, w->self, w->a[0].s);
    return v ? v : JS_NULL;
}

static const WebLegacy radio_legacy = {.length = web_coll_length, .item = web_coll_item};
WEB_CLASS(RadioNodeList, .trace = web_coll_trace, .finalize = web_coll_finalize,
          .legacy = &radio_legacy);

WEB_GET(RadioNodeList, value) {
    for (u32 i = 0, n = web_collection_length(w->self); i < n; i++) {
        Element* e = (Element*)web_collection_item(w->self, i);
        if (control_type(e) == CTL_RADIO && control_checked(e))
            return web_empty_str(w->w, control_value(e));
    }
    return web_str(w->w, S(""));
}

WEB_SET(RadioNodeList, value) {
    for (u32 i = 0, n = web_collection_length(w->self); i < n; i++) {
        Element* e = (Element*)web_collection_item(w->self, i);
        if (control_type(e) == CTL_RADIO && str_eq(control_value(e), w->a[0].s)) {
            control_set_checked(e, true, true);
            break;
        }
    }
    return JS_UNDEFINED;
}

static const char past_key;

/**
 * Return the number of controls in form.elements, for form.length.
 * @param w (Web*)
 * @param self (void*)
 * @return (u32)
 */
static u32 form_len(Web* w, void* self) { return web_collection_length(elements_of(w, self)); }

/**
 * Indexed getter of a form: control i or JS_EMPTY.
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue form_item(Web* w, void* self, u32 i) {
    Node* n = web_collection_item(elements_of(w, self), i);
    return n ? web_wrap_node(w, n) : JS_EMPTY;
}

/**
 * Named getter of a form: controls, images, then names its elements had before.
 * @param w (Web*)
 * @param self (void*)
 * @param name (Str)
 * @return (JSValue)
 */
static JSValue form_named(Web* w, void* self, Str name) {
    Element* f = self;
    JSValue v = by_name(w, f, name, true), past = *web_same(w, f, WI_Element, &past_key);
    if (!v) {
        if (!past)
            return JS_EMPTY;
        JSValue o = js_get(w->cx, past, name);
        Node* n   = js_is_object(o) ? web_unwrap_node(o) : NULL;
        return n && web_form_owner((Element*)n) == f ? o : JS_EMPTY;
    }
    if (web_unwrap_node(v)) {
        if (!past) {
            past                                   = js_object_proto(w->cx, JS_NULL);
            *web_same(w, f, WI_Element, &past_key) = past;
        }
        js_set(w->cx, past, name, v);
    }
    return v;
}

/**
 * Report ids and names of the form's controls and then its images to add, each once.
 * @param w (Web*)
 * @param self (void*)
 * @param add (WebNameSink)
 * @param ud (void*)
 * @return (void)
 */
static void form_names(Web* w, void* self, WebNameSink add, void* ud) {
    Element* f = self;
    Map seen   = {0};
    Node* r    = node_root(&f->n);
    for (int pass = 0; pass < 2; pass++)
        for (Node* n = r; n; n = node_next(n, r)) {
            Element* e = as_el(n);
            if (!e || !(pass ? el_is(n, T_img) && web_form_owner(e) == f : shown_in_elements(e, f)))
                continue;
            Str s[2] = {e->id ? atom_str(e->id) : (Str){0}, el_get(e, A_name)};
            for (int k = 0; k < 2; k++)
                if (s[k].n && !map_has(&seen, s[k])) {
                    map_set(&seen, s[k], f);
                    add(ud, s[k]);
                }
        }
    map_free(&seen);
}

static const WebLegacy form_legacy = {
    .length = form_len, .item = form_item, .named = form_named, .names = form_names};
WEB_CLASS(HTMLFormElement, .legacy = &form_legacy);

WEB_GET(HTMLFormElement, elements) { return elements(w->w, ELEM); }

WEB_GET(HTMLFormElement, length) { return js_number(form_len(w->w, ELEM)); }

/**
 * Read a chosen file into a File object; it is empty when the file cannot be read.
 * @param w (Web*)
 * @param f (const ControlFile*)
 * @return (JSValue)
 */
JSValue web_control_file(Web* w, const ControlFile* f) {
    Buf b   = {0};
    char* z = str_dupz(f->path);
    if (f->path.n && !file_read(z, &b))
        b.n = 0;
    if (!f->path.n)
        buf_puts(&b, f->bytes);
    free(z);
    return web_file(w, &b, f->type, f->name, f->mtime);
}

static const char files_key, files_sum_key;

/**
 * Hash the names, times and sizes of a control's files, to notice when they change.
 * @param c (const Control*)
 * @return (u32)
 */
static u32 files_sum(const Control* c) {
    u64 h = c->files.n;
    for (size_t i = 0; i < c->files.n; i++)
        h = h * 1000003 ^ str_hash(c->files.p[i].path.n ? c->files.p[i].path : c->files.p[i].name) ^
            (u64)c->files.p[i].mtime * 31 ^ c->files.p[i].size;
    return (u32)(h ^ h >> 32) >> 2;
}

/**
 * The control only knows paths. The FileList made of them lives as long as it still describes the
 * control's files.
 * @param w (Web*)
 * @param e (Element*)
 * @return (JSValue)
 */
JSValue web_input_files(Web* w, Element* e) {
    Control* c  = control_of(e);
    JSValue sum = js_number(files_sum(c)), have = *web_same(w, e, WI_Element, &files_key);
    if (have && *web_same(w, e, WI_Element, &files_sum_key) == sum)
        return have;
    JSValue *v = xcalloc(c->files.n + 1, sizeof *v), keep = js_array(w->cx, NULL, 0);
    u32 n = (u32)c->files.n;
    for (u32 i = 0; i < n; i++) {
        v[i] = web_control_file(w, &c->files.p[i]);
        js_array_push(w->cx, keep, v[i]);
    }
    JSValue l = web_file_list(w, v, n);
    free(v);
    *web_same(w, e, WI_Element, &files_key)     = l;
    *web_same(w, e, WI_Element, &files_sum_key) = sum;
    return l;
}

WEB_GET(HTMLInputElement, files) {
    return control_type(ELEM) == CTL_FILE ? web_input_files(w->w, ELEM) : JS_NULL;
}

WEB_SET(HTMLInputElement, files) {
    Element* e = ELEM;
    if (control_type(e) != CTL_FILE || !w->a[0].p)
        return JS_UNDEFINED;
    JSValue l = w->a[0].v;
    control_set_files(e, NULL, 0);
    Control* c = control_of(e);
    for (i64 i = 0, n = js_length(w->cx, l); i < n; i++) {
        WebBlob* b = web_unwrap(js_get_index(w->cx, l, (u32)i), WI_File);

        const Str bytes = b && w->w->home ? blob_bytes(b) : S("");
        if (b)
            vec_push(&c->files, (ControlFile){.path  = {str_dupz(S("")), 0},
                                              .name  = {str_dupz(b->name), b->name.n},
                                              .type  = {str_dupz(b->type), b->type.n},
                                              .bytes = {str_dupz(bytes), bytes.n},
                                              .mtime = b->mtime,
                                              .size  = b->n});
    }
    *web_same(w->w, e, WI_Element, &files_key)     = l;
    JSValue sum                                    = js_number(files_sum(c));
    *web_same(w->w, e, WI_Element, &files_sum_key) = sum;
    if (control_hooks.changed)
        control_hooks.changed(e);
    return JS_UNDEFINED;
}

/**
 * "Pick an encoding for the form": the first known one of accept-charset, else the document's.
 * @param form (Element*)
 * @return (const char*)
 */
static const char* form_charset(Element* form) {
    Str s = el_get(form, A_accept_charset);
    for (size_t i = 0; i < s.n;) {
        while (i < s.n && ch_ws(s.p[i]))
            i++;
        size_t f = i;
        while (i < s.n && !ch_ws(s.p[i]))
            i++;
        const char* enc = i > f ? enc_for_label(str_sub(s, f, i)) : NULL;
        if (enc)
            return !strncmp(enc, "UTF-16", 6) || !strcmp(enc, "replacement") ? "UTF-8" : enc;
    }
    const char* enc = s.n ? "UTF-8" : enc_for_label(form->n.doc->encoding);
    return !enc || !strncmp(enc, "UTF-16", 6) || !strcmp(enc, "replacement") ? "UTF-8" : enc;
}

static const char busy_key, firing_key, point_key;

/**
 * Append a File entry to the entry list.
 * @param w (Web*)
 * @param fd (WebFormData*)
 * @param name (Str)
 * @param file (JSValue)
 * @return (void)
 */
static void put_file(Web* w, WebFormData* fd, Str name, JSValue file) {
    web_formdata_add_file(fd, name, file);
}

/**
 * Append the coordinates of the click on an image button, as name.x and name.y.
 * @param w (Web*)
 * @param fd (WebFormData*)
 * @param e (Element*)
 * @param name (Str)
 * @return (void)
 */
static void append_point(Web* w, WebFormData* fd, Element* e, Str name) {
    JSValue p = *web_state(w, e, &point_key);
    u32 xy    = p && js_is_number(p) ? (u32)js_as_number(p) : 0;
    for (int i = 0; i < 2; i++) {
        Buf k = {0}, v = {0};
        if (name.n) {
            buf_puts(&k, name);
            buf_putc(&k, '.');
        }
        buf_putc(&k, i ? 'y' : 'x');
        buf_printf(&v, "%u", i ? xy & 0x7FFF : xy >> 15);
        web_formdata_add(fd, buf_str(&k), buf_str(&v));
        buf_free(&k);
        buf_free(&v);
    }
}

/**
 * Append the "submission value" of a form-associated custom element: entries, a file or a string.
 * @param w (Web*)
 * @param fd (WebFormData*)
 * @param e (Element*)
 * @param name (Str)
 * @return (void)
 */
static void append_custom(Web* w, WebFormData* fd, Element* e, Str name) {
    WebInternals* in  = web_internals(e);
    JSValue v         = in ? in->value : 0;
    WebFormData* many = v ? web_unwrap(v, WI_FormData) : NULL;
    if (many) {
        for (size_t i = 0; i < many->e.n; i++) {
            FormEntry* x = &many->e.p[i];
            if (x->file)
                web_formdata_add_file(fd, x->name, x->file);
            else
                web_formdata_add(fd, x->name, x->value);
        }
        return;
    }
    if (!name.n || !v || js_is_nullish(v))
        return;
    if (web_unwrap(v, WI_File)) {
        web_formdata_add_file(fd, name, v);
        return;
    }
    if (js_is_string(v)) {
        Buf b = {0};
        buf_puts(&b, js_str_atomic(w->cx, v));
        web_formdata_add(fd, name, b.n ? buf_str(&b) : S(""));
        buf_free(&b);
    }
}

/**
 * Append the files of a file input, or one empty file when none is chosen.
 * @param w (Web*)
 * @param fd (WebFormData*)
 * @param e (Element*)
 * @param name (Str)
 * @return (void)
 */
static void append_files(Web* w, WebFormData* fd, Element* e, Str name) {
    JSValue l = web_input_files(w, e);
    i64 n     = js_length(w->cx, l);
    for (i64 i = 0; i < n; i++)
        put_file(w, fd, name, js_get_index(w->cx, l, (u32)i));
    if (n <= 0) {
        Buf none = {0};
        put_file(w, fd, name, web_file(w, &none, S("application/octet-stream"), S(""), wall_ms()));
    }
}

/**
 * Tell whether a control has no place in the entry list: disabled, unchecked, another button...
 * @param e (Element*)
 * @param t (ControlType)
 * @param submitter (Element*)
 * @return (bool)
 */
static bool left_out(Element* e, ControlType t, Element* submitter) {
    if (!web_is_submittable(e) || web_el_disabled(e))
        return true;
    for (Node* p = e->n.parent; p; p = p->parent)
        if (el_is(p, T_datalist))
            return true;
    if ((t == CTL_SUBMIT || t == CTL_IMAGE || t == CTL_RESET || t == CTL_BUTTON) && e != submitter)
        return true;
    return (t == CTL_CHECKBOX || t == CTL_RADIO) && !control_checked(e);
}

/**
 * Append what control e adds to the entry list of its form, by the steps of the standard.
 * @param w (Web*)
 * @param fd (WebFormData*)
 * @param e (Element*)
 * @param submitter (Element*)
 * @param charset (const char*)
 * @return (void)
 */
static void append_control(Web* w, WebFormData* fd, Element* e, Element* submitter,
                           const char* charset) {
    ControlType t = control_type(e);
    if (left_out(e, t, submitter))
        return;
    Str name = el_get(e, A_name);
    if (t == CTL_IMAGE) {
        append_point(w, fd, e, name);
        return;
    }
    if (t == CTL_NONE) {
        append_custom(w, fd, e, name);
        return;
    }
    if (!name.n)
        return;
    if (t == CTL_SELECT) {
        for (Element* o = select_next(e, NULL); o; o = select_next(e, o))
            if (option_selected(o) && !option_disabled(o))
                web_formdata_add(fd, name, control_value(o));
    } else if (t == CTL_FILE)
        append_files(w, fd, e, name);
    else if (t == CTL_HIDDEN && str_ieq(name, S("_charset_")))
        web_formdata_add(fd, name, str_c(charset));
    else
        web_formdata_add(fd, name, control_value(e));
    Str dn = el_get(e, ATOM("dirname"));
    if (dn.n && (t == CTL_TEXTAREA || t == CTL_HIDDEN || (t >= CTL_TEXT && t <= CTL_PASSWORD) ||
                 t == CTL_SUBMIT))
        web_formdata_add(fd, dn, sel_dir_is_rtl(e) ? S("rtl") : S("ltr"));
}

/**
 * "Construct the entry list" as a FormData and fire formdata; null while already under way.
 * @param w (Web*)
 * @param form (Element*)
 * @param submitter (Element*)
 * @return (JSValue)
 */
JSValue web_form_entries(Web* w, Element* form, Element* submitter) {
    if (*web_state(w, form, &busy_key))
        return JS_NULL;
    JSValue fj                     = web_wrap_node(w, &form->n),
            sj                     = submitter ? web_wrap_node(w, &submitter->n) : JS_NULL;
    *web_state(w, form, &busy_key) = JS_TRUE;
    WebFormData* fd                = web_formdata_new(w);
    JSValue v                      = fd->o.self;
    const char* charset            = form_charset(form);
    Node* r                        = node_root(&form->n);
    for (Node* n = r; n; n = node_next(n, r))
        if (is_el(n) && web_is_submittable((Element*)n) && web_form_owner((Element*)n) == form)
            append_control(w, fd, (Element*)n, submitter, charset);
    WebEvent* ev = web_event_new(w, WI_FormDataEvent, S("formdata"), (EventInit){.bubbles = true});
    web_event_set(ev, "formData", v);
    web_dispatch(w, fj, ev);
    *web_state(w, form, &busy_key) = 0;
    HOLD(sj);
    return v;
}

/**
 * Tell whether byte c is escaped in application/x-www-form-urlencoded.
 * @param c (u8)
 * @return (bool)
 */
static bool form_set(u8 c) {
    return !(ch_alpha(c) || ch_digit(c) || c == '*' || c == '-' || c == '.' || c == '_');
}

/**
 * Return what a text encoding sends for an entry: its value, or the name of its file.
 * @param x (const FormEntry*)
 * @return (Str)
 */
static Str entry_text(const FormEntry* x) {
    WebBlob* b = x->file ? web_unwrap(x->file, WI_File) : NULL;
    return b ? b->name : x->value;
}

/**
 * Append the entries as application/x-www-form-urlencoded.
 * @param fd (WebFormData*)
 * @param charset (const char*)
 * @param out (Buf*)
 * @return (void)
 */
static void urlencoded(WebFormData* fd, const char* charset, Buf* out) {
    for (size_t i = 0; i < fd->e.n; i++) {
        Buf k = {0}, v = {0};
        web_put_crlf(fd->e.p[i].name, &k);
        web_put_crlf(entry_text(&fd->e.p[i]), &v);
        if (i)
            buf_putc(out, '&');
        if (k.n)
            enc_percent_encode(charset, buf_str(&k), form_set, true, out);
        buf_putc(out, '=');
        if (v.n)
            enc_percent_encode(charset, buf_str(&v), form_set, true, out);
        buf_free(&k);
        buf_free(&v);
    }
}

/**
 * Append the entries as text/plain, a name=value line each.
 * @param fd (WebFormData*)
 * @param charset (const char*)
 * @param out (Buf*)
 * @return (void)
 */
static void plain_text(WebFormData* fd, const char* charset, Buf* out) {
    Buf t = {0};
    for (size_t i = 0; i < fd->e.n; i++) {
        web_put_crlf(fd->e.p[i].name, &t);
        buf_putc(&t, '=');
        web_put_crlf(entry_text(&fd->e.p[i]), &t);
        buf_puts(&t, S("\r\n"));
    }
    if (t.n)
        enc_encode(charset, buf_str(&t), true, out);
    buf_free(&t);
}

/**
 * Return a form attribute, which the submit button may override by its form* attribute.
 * @param submitter (Element*)
 * @param name (const char*)
 * @param form (Element*)
 * @param own (Atom)
 * @return (Str)
 */
static Str from_submitter(Element* submitter, const char* name, Element* form, Atom own) {
    Str v = submitter ? el_get(submitter, atom(str_c(name))) : (Str){0};
    return v.p ? v : el_get(form, own);
}

/**
 * Return the nearest <dialog> around form if it is open, else NULL.
 * @param form (Element*)
 * @return (Element*)
 */
static Element* open_dialog(Element* form) {
    for (Node* n = form->n.parent; n; n = n->parent)
        if (el_is(n, T_dialog))
            return el_has((Element*)n, A_open) ? (Element*)n : NULL;
    return NULL;
}

typedef struct Plan {
    Str method, url, ctype, body, target;
    u32 how;
    u32 id;
    bool user;
} Plan;

static const char plan_key, plan_data, plan_by;

/**
 * Free a planned navigation and its strings.
 * @param p (Plan*)
 * @return (void)
 */
static void plan_free(Plan* p) {
    free((char*)p->url.p);
    free((char*)p->ctype.p);
    free((char*)p->body.p);
    free((char*)p->target.p);
    free(p);
}

/**
 * Copy s into a NUL-terminated string that the caller frees.
 * @param s (Str)
 * @return (Str)
 */
static Str keep(Str s) { return (Str){str_dupz(s), s.n}; }

/**
 * Task: navigate as planned, unless the form has planned another submission since.
 * @param w (Web*)
 * @param form (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void plan_run(Web* w, JSValue form, void* ud) {
    Plan* p     = ud;
    Node* f     = web_unwrap_node(form);
    JSValue now = f ? *web_state(w, f, &plan_key) : 0;
    if (w->page && now && js_as_number(now) == p->id) {
        w->navigate_form = str_eq(p->method, S("POST")) ? *web_state(w, f, &plan_data) : 0;
        w->navigate_by   = *web_state(w, f, &plan_by);
        w->navigate_user = p->user;
        page_submit_how(w->page, p->method, p->url, p->ctype, p->body, p->target, p->how);
        w->navigate_form = w->navigate_by = 0;
        w->navigate_user                  = false;
    }
    plan_free(p);
}

/**
 * Submit a form with method="dialog": close the dialog it is in, with the submitter's value.
 * @param w (Web*)
 * @param form (Element*)
 * @param submitter (Element*) may be NULL
 * @return (void)
 */
static void submit_dialog(Web* w, Element* form, Element* submitter) {
    Element* d = open_dialog(form);
    if (!d)
        return;
    Buf r    = {0};
    bool has = submitter != NULL;
    if (submitter && control_type(submitter) == CTL_IMAGE) {
        JSValue p = *web_state(w, submitter, &point_key);
        u32 xy    = p ? (u32)js_as_number(p) : 0;
        buf_printf(&r, "%u,%u", xy >> 15, xy & 0x7FFF);
    } else if (submitter) {
        has = el_has(submitter, A_value);
        buf_puts(&r, el_get(submitter, A_value));
    }
    web_dialog_submit(w, d, r.n ? buf_str(&r) : S(""), has, submitter);
    buf_free(&r);
}

/**
 * Parse the URL that a form submits to; false when it is invalid.
 * @param form (Element*)
 * @param submitter (Element*) may be NULL
 * @param u (Url*) for the caller to free
 * @return (bool)
 */
static bool action_url(Element* form, Element* submitter, Url* u) {
    Str act = from_submitter(submitter, "formaction", form, A_action);
    Buf url = {0};
    bool ok = true;
    if (act.n)
        ok = web_resolve_url(form->n.doc, act, &url);
    else
        buf_puts(&url, form->n.doc->url);
    ok = ok && url_parse(buf_str(&url), NULL, u);
    buf_free(&url);
    return ok;
}

/**
 * Return the target of a form submission, borrowed; the first <base> has a say without one.
 * @param form (Element*)
 * @param submitter (Element*) may be NULL
 * @return (Str) p NULL when nothing sets it
 */
static Str submit_target(Element* form, Element* submitter) {
    Str target = from_submitter(submitter, "formtarget", form, A_target);
    if (!target.p)
        for (Node* n = form->n.doc->n.first; n && !target.p; n = node_next(n, &form->n.doc->n))
            if (el_is(n, T_base))
                target = el_get((Element*)n, A_target);
    return target;
}

/**
 * Encode the entry list as a POST body in the form's enctype.
 * @param fd (WebFormData*)
 * @param enc (Str)
 * @param charset (const char*)
 * @param body (Buf*)
 * @param ctype (Buf*) the Content-Type header for it
 * @return (void)
 */
static void encode_body(WebFormData* fd, Str enc, const char* charset, Buf* body, Buf* ctype) {
    if (str_ieq(enc, S("multipart/form-data"))) {
        Buf b = {0};
        web_multipart_encode(fd, charset, body, &b);
        buf_puts(ctype, S("multipart/form-data; boundary="));
        buf_puts(ctype, buf_str(&b));
        buf_free(&b);
    } else if (str_ieq(enc, S("text/plain"))) {
        plain_text(fd, charset, body);
        buf_puts(ctype, S("text/plain"));
    } else {
        urlencoded(fd, charset, body);
        buf_puts(ctype, S("application/x-www-form-urlencoded"));
    }
}

/**
 * Return what rel and target ask of a new window.
 * @param rel (Str)
 * @param target (Str)
 * @return (u32) SUBMIT_NOOPENER and SUBMIT_NOREFERRER
 */
static u32 window_flags(Str rel, Str target) {
    const bool noreferrer = str_has_word(rel, S("noreferrer"));
    const bool noopener   = noreferrer || str_has_word(rel, S("noopener")) ||
                          (str_ieq(target, S("_blank")) && !str_has_word(rel, S("opener")));
    return (noopener ? SUBMIT_NOOPENER : 0) | (noreferrer ? SUBMIT_NOREFERRER : 0);
}

/**
 * Tell whether a GET submission to u puts the entry list into its query.
 * @param u (const Url*)
 * @return (bool)
 */
static bool takes_query(const Url* u) {
    return str_starts(u->scheme, S("http")) || str_eq(u->scheme, S("data")) ||
           str_eq(u->scheme, S("file")) || str_eq(u->scheme, S("mailto")) ||
           (str_eq(u->scheme, S("about")) && !str_starts(u->href, S("about:blank")));
}

/**
 * Submit without validation or a submit event: close a dialog or plan the navigation.
 * @param w (Web*)
 * @param form (Element*)
 * @param submitter (Element*)
 * @return (void)
 */
static void send_form(Web* w, Element* form, Element* submitter) {
    if (!form->n.in_document || !w->page || w->doc != form->n.doc)
        return;
    JSValue data = web_form_entries(w, form, submitter);
    if (js_is_null(data) || w->dead || !w->page || !form->n.in_document)
        return;
    WebFormData* fd = web_unwrap(data, WI_FormData);
    Str method      = from_submitter(submitter, "formmethod", form, A_method);
    if (str_ieq(method, S("dialog"))) {
        submit_dialog(w, form, submitter);
        return;
    }
    const char* charset = form_charset(form);
    Url u;
    if (!action_url(form, submitter, &u))
        return;
    Buf body = {0}, ctype = {0};
    bool post = str_ieq(method, S("post")), web = str_starts(u.scheme, S("http"));
    if (post && web)
        encode_body(fd, from_submitter(submitter, "formenctype", form, A_enctype), charset, &body,
                    &ctype);
    else if (!post && takes_query(&u)) {
        Buf q = {0};
        urlencoded(fd, charset, &q);
        url_set(&u, URL_SEARCH, q.n ? buf_str(&q) : S("?"));
        buf_free(&q);
    }
    static _Thread_local u32 plans;
    Str rel = el_get(form, A_rel), target = submit_target(form, submitter);
    Plan* p    = xcalloc(1, sizeof *p);
    *p         = (Plan){post && web ? S("POST") : S("GET"),      keep(u.href),
                keep(ctype.n ? buf_str(&ctype) : S("")), keep(body.n ? buf_str(&body) : S("")),
                keep(target.p ? target : S("")),         .id = ++plans};
    p->how     = window_flags(rel, target) | (page_incomplete(w->page) ? SUBMIT_REPLACE : 0);
    p->user    = w->rt->user_submits;
    JSValue fj = web_wrap_node(w, &form->n);
    *web_state(w, form, &plan_key)  = js_number(p->id);
    *web_state(w, form, &plan_data) = data;
    *web_state(w, form, &plan_by)   = web_outermost(w, submitter ? submitter : form);
    web_post_task(w, plan_run, fj, p, 0);
    HOLD(data);
    url_free(&u);
    buf_free(&body);
    buf_free(&ctype);
}

/**
 * "Submit" a form as the user would: validate, fire submit, then send it unless cancelled.
 * @param w (Web*)
 * @param form (Element*)
 * @param submitter (Element*)
 * @return (void)
 */
void web_form_submit(Web* w, Element* form, Element* submitter) {
    if (!form->n.in_document || *web_state(w, form, &firing_key) || *web_state(w, form, &busy_key))
        return;
    JSValue fj                       = web_wrap_node(w, &form->n),
            sj                       = submitter ? web_wrap_node(w, &submitter->n) : JS_NULL;
    *web_state(w, form, &firing_key) = JS_TRUE;
    Node* r                          = node_root(&form->n);
    for (Node* n = r; n; n = node_next(n, r))
        if (is_el(n) && control_type((Element*)n) != CTL_NONE &&
            control_type((Element*)n) != CTL_OPTION && web_form_owner((Element*)n) == form) {
            Control* c = control_of((Element*)n);
            if (!c->touched) {
                c->touched = true;
                if (control_hooks.changed)
                    control_hooks.changed((Element*)n);
            }
        }
    bool go = el_has(form, A_novalidate) ||
              (submitter && el_has(submitter, ATOM("formnovalidate"))) ||
              web_form_validate(w, form, true);
    if (go && !w->dead) {
        WebEvent* ev =
            web_event_new(w, WI_SubmitEvent, S("submit"),
                          (EventInit){.bubbles = true, .cancelable = true, .composed = true});
        web_event_set(ev, "submitter", sj);
        go = web_dispatch(w, fj, ev);
    }
    if (w->dead)
        return;
    *web_state(w, form, &firing_key) = 0;
    if (go)
        send_form(w, form, submitter);
    HOLD(fj);
    HOLD(sj);
}

void web_output_reset(Web* w, Element* e);

/**
 * "Reset" a form: fire reset and, unless cancelled, reset all its listed elements.
 * @param w (Web*)
 * @param form (Element*)
 * @return (void)
 */
void web_form_reset(Web* w, Element* form) {
    static const char k;
    if (*web_same(w, form, WI_Element, &k))
        return;
    JSValue fj = web_wrap_node(w, &form->n), list = js_array(w->cx, NULL, 0);
    *web_same(w, form, WI_Element, &k) = JS_TRUE;
    bool go = web_fire(w, fj, S("reset"), (EventInit){.bubbles = true, .cancelable = true});
    *web_same(w, form, WI_Element, &k) = 0;
    if (!go || w->dead)
        return;
    Node* r = node_root(&form->n);
    for (Node* n = r; n; n = node_next(n, r))
        if (is_el(n) && web_is_listed((Element*)n) && web_form_owner((Element*)n) == form)
            js_array_push(w->cx, list, web_wrap_node(w, n));
    web_ce_push(w->rt);
    for (u32 i = 0, n = (u32)js_length(w->cx, list); i < n; i++) {
        Element* e = (Element*)web_unwrap_node(js_get_index(w->cx, list, i));
        if (el_is(&e->n, T_output))
            web_output_reset(w, e);
        else if (web_ce_is_face(e))
            web_ce_form(e, "formResetCallback", 0, NULL);
        else if (control_type(e) != CTL_NONE) {
            control_reset(e);
            if (w->page && e->n.in_document)
                page_control_text_changed(w->page, e);
        }
    }
    web_ce_pop(w->rt);
}

/**
 * Where an image button was hit, relative to its top left corner; packed in a number until the
 * entry list is made.
 * @param w (Web*)
 * @param e (Element*)
 * @param m (const MouseInfo*)
 * @return (void)
 */
void web_image_button_hit(Web* w, Element* e, const MouseInfo* m) {
    i32 x = 0, y = 0;
    if (m && w->page && e->n.in_document) {
        page_update_rendering(w->page);
        Box* b = box_of(&e->n);
        if (b) {
            Rect r = box_page_rect(b, true);
            f32 sx, sy;
            page_scroll_pos(w->page, &sx, &sy);
            x = (i32)(m->x + sx - r.x);
            y = (i32)(m->y + sy - r.y);
        }
    }
    JSValue v                    = js_int(CLAMP(x, 0, 0x7FFF) << 15 | CLAMP(y, 0, 0x7FFF));
    *web_state(w, e, &point_key) = v;
}

WEB_OP(HTMLFormElement, submit) {
    if (!*web_state(w->w, ELEM, &busy_key))
        send_form(w->w, ELEM, NULL);
    return JS_UNDEFINED;
}

WEB_OP(HTMLFormElement, requestSubmit) {
    Element* s = w->a[0].p;
    if (s) {
        ControlType t = control_type(s);
        if (t != CTL_SUBMIT && t != CTL_IMAGE)
            return web_type_error(w, "The specified element is not a submit button.");
        if (web_form_owner(s) != ELEM)
            return web_fail(w, "NotFoundError",
                            "The specified element is not owned by this form element.");
    }
    web_form_submit(w->w, ELEM, s);
    return JS_UNDEFINED;
}

WEB_OP(HTMLFormElement, reset) {
    web_form_reset(w->w, ELEM);
    return JS_UNDEFINED;
}

/**
 * Submit a form without a submit button, because the engine saw Enter in a text field.
 * @param p (Page*)
 * @param form (Element*)
 * @return (void)
 */
static void hook_submit(Page* p, Element* form) {
    Web* w = page_web(p);
    if (w) {
        web_enter(w);
        w->rt->user_submits = true;
        web_form_submit(w, form, NULL);
        w->rt->user_submits = false;
        web_leave(w);
    }
}

/**
 * Tell whether e has the custom state s, for :state().
 * @param e (const Element*)
 * @param s (Atom)
 * @return (bool)
 */
static bool hook_state(const Element* e, Atom s) { return web_custom_state(e, atom_str(s)); }

/**
 * Tell whether the document is in design mode.
 * @param d (Document*)
 * @return (bool)
 */
static bool hook_design(Document* d) { return web_doc(d)->design_mode; }

JSValue web_transfer_new(Page* p, const DataItem* items, int n, bool writable);
bool web_transfer_get(JSValue t, int i, DataItem* out);
void web_transfer_effect(JSValue t, Str* drop, Str* allowed);
JSValue web_transfer_for(Page* p, JSValue t, TransferMode mode);
void web_transfer_back(JSValue t, JSValue used);

/**
 * Install the callbacks through which the engine asks src/web about forms.
 * @param rt (WebRT*)
 * @return (void)
 */
void web_install_control_hooks(WebRT* rt) {
    control_hooks.form_owner      = web_form_owner;
    control_hooks.query           = web_control_query;
    control_hooks.complaint       = web_complaint;
    control_hooks.custom_state    = hook_state;
    control_hooks.design_mode     = hook_design;
    control_hooks.submit          = hook_submit;
    control_hooks.light_dismiss   = web_light_dismiss;
    control_hooks.invoker         = web_popover_invoker;
    control_hooks.close_request   = web_dialog_close_request;
    control_hooks.transfer_new    = web_transfer_new;
    control_hooks.transfer_get    = web_transfer_get;
    control_hooks.transfer_effect = web_transfer_effect;
    control_hooks.transfer_for    = web_transfer_for;
    control_hooks.transfer_back   = web_transfer_back;
    rt->form_submit               = web_form_submit;
    rt->form_reset                = web_form_reset;
}
