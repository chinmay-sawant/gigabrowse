#include "internal.h"

#define MAX_OUTLINE 20000

/**
 * Look a name up in a name tree (7.9.6).
 * @param d (PdfFile*)
 * @param node (Obj)
 * @param name (Str)
 * @param depth (int)
 * @param budget (int*)
 * @return (Obj)
 */
static Obj name_tree(PdfFile* d, Obj node, Str name, int depth, int* budget) {
    Obj names = pdf_get(d, node, "Names"), kids = pdf_get(d, node, "Kids"),
        limits = pdf_get(d, node, "Limits");
    if (depth > 32 || --*budget < 0)
        return (Obj){0};
    if (limits.kind == PO_ARRAY && depth &&
        (str_cmp(name, obj_str(pdf_at(d, limits, 0))) < 0 ||
         str_cmp(name, obj_str(pdf_at(d, limits, 1))) > 0))
        return (Obj){0};
    for (u32 i = 0; names.kind == PO_ARRAY && i + 1 < names.n; i += 2)
        if (str_eq(obj_str(pdf_at(d, names, i)), name))
            return pdf_at(d, names, i + 1);
    for (u32 i = 0; kids.kind == PO_ARRAY && i < kids.n; i++) {
        Obj o = name_tree(d, kids.v[i], name, depth + 1, budget);
        if (o.kind != PO_NULL)
            return o;
    }
    return (Obj){0};
}

/**
 * Turn a destination with a name into the array it stands for.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @return (Obj)
 */
static Obj named_dest(PdfFile* d, Obj o) {
    if (o.kind != PO_NAME && o.kind != PO_STRING)
        return o;
    Obj root   = pdf_get(d, d->trailer, "Root");
    int budget = 100000;
    char z[256];
    Str name = obj_str(o);
    snprintf(z, sizeof z, STR_FMT, STR_ARG(str_sub(name, 0, 255)));
    o = pdf_get(d, pdf_get(d, root, "Dests"), z);
    if (o.kind == PO_NULL)
        o = name_tree(d, pdf_get(d, pdf_get(d, root, "Names"), "Dests"), name, 0, &budget);
    return o.kind == PO_DICT ? pdf_get(d, o, "D") : o;
}

/**
 * Read a destination (12.3.2).
 * @param d (PdfFile*)
 * @param o (Obj)
 * @return (PdfDest)
 */
static PdfDest read_dest(PdfFile* d, Obj o) {
    PdfDest to = {.page = -1, .x = NAN, .y = NAN};
    o          = named_dest(d, pdf_resolve(d, o));
    if (o.kind != PO_ARRAY || !o.n)
        return to;
    to.page = o.v[0].kind == PO_REF ? page_of_num(d, o.v[0].n) : obj_int(o.v[0], -1);
    if (to.page < 0 || (size_t)to.page >= d->pages.n) {
        to.page = -1;
        return to;
    }
    Obj how          = pdf_at(d, o, 1);
    int xi           = obj_is(how, "XYZ") || obj_is(how, "FitR") || obj_is(how, "FitV") ? 2 : 0,
        yi           = obj_is(how, "XYZ")                            ? 3
                       : obj_is(how, "FitR")                         ? 5
                       : obj_is(how, "FitH") || obj_is(how, "FitBH") ? 2
                                                                     : 0;
    const PdfPage* p = &d->pages.p[to.page];
    f64 x            = xi ? obj_num(pdf_at(d, o, (u32)xi), NAN) : NAN,
        y            = yi ? obj_num(pdf_at(d, o, (u32)yi), NAN) : NAN;
    Point at         = mat_apply(page_matrix(p), isnan(x) ? p->box.x : (f32)x,
                         isnan(y) ? p->box.y + p->box.h : (f32)y);
    if (!isnan(y) || p->rotate)
        to.y = at.y;
    if (!isnan(x) || p->rotate)
        to.x = at.x;
    return to;
}

/**
 * Return an address that may be opened from a document, else an empty string.
 * @param d (PdfFile*)
 * @param uri (Str)
 * @return (Str)
 */
static Str safe_uri(PdfFile* d, Str uri) {
    static const char* const ok[] = {"http://", "https://", "mailto:"};
    uri                           = str_trim(uri);
    if (uri.n > 1 << 16)
        return (Str){0};
    for (size_t i = 0; i < ARRAY_LEN(ok); i++)
        if (str_ieq(str_sub(uri, 0, strlen(ok[i])), str_c(ok[i])))
            return arena_str(&d->mem, uri);
    if (str_starts(uri, S("www.")))
        return arena_printf(&d->mem, "http://" STR_FMT, STR_ARG(uri));
    return (Str){0};
}

/**
 * Read where a link or an entry of the outline goes. here: the page it is on.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param here (int)
 * @return (PdfDest)
 */
static PdfDest read_action(PdfFile* d, Obj o, int here) {
    PdfDest to = {.page = -1, .x = NAN, .y = NAN};
    Obj dest = pdf_get(d, o, "Dest"), a = pdf_get(d, o, "A"), s = pdf_get(d, a, "S");
    if (dest.kind != PO_NULL)
        return read_dest(d, dest);
    if (a.kind == PO_ARRAY)
        return read_dest(d, a);
    if (obj_is(s, "GoTo"))
        return read_dest(d, pdf_get(d, a, "D"));
    if (obj_is(s, "URI"))
        to.uri = safe_uri(d, obj_str(pdf_get(d, a, "URI")));
    if (!obj_is(s, "Named"))
        return to;
    Obj n    = pdf_get(d, a, "N");
    int last = (int)d->pages.n - 1;
    to.page  = obj_is(n, "NextPage")    ? MIN(here + 1, last)
               : obj_is(n, "PrevPage")  ? MAX(here - 1, 0)
               : obj_is(n, "FirstPage") ? 0
               : obj_is(n, "LastPage")  ? last
                                        : -1;
    return to;
}

/**
 * Return the annotations of a page.
 * @param d (PdfFile*)
 * @param page (int)
 * @return (Obj)
 */
static Obj annots(PdfFile* d, int page) {
    if (d->locked || page < 0 || (size_t)page >= d->pages.n)
        return (Obj){0};
    Obj o = pdf_get(d, d->pages.p[page].dict, "Annots");
    return o.kind == PO_ARRAY ? o : (Obj){0};
}

/**
 * List the links of a page that go somewhere.
 * @param d (PdfFile*)
 * @param page (int)
 * @param out (PdfLink*)
 * @param max (int)
 * @return (int)
 */
int pdf_links(PdfFile* d, int page, PdfLink* out, int max) {
    if (d->away)
        return d->away->links(d->there, page, out, max);
    Obj all = annots(d, page);
    int n   = 0;
    for (u32 i = 0; i < all.n && n < max; i++) {
        Obj a = pdf_at(d, all, i);
        Rect r;
        if (!obj_is(pdf_get(d, a, "Subtype"), "Link") || !pdf_rect(d, a, "Rect", &r))
            continue;
        PdfDest to = read_action(d, a, page);
        if (to.page >= 0 || to.uri.n)
            out[n++] = (PdfLink){mat_rect(page_matrix(&d->pages.p[page]), r), to};
    }
    return n;
}

/**
 * Copy a text string into the document's memory as UTF-8, on one line unless lines are kept.
 * @param d (PdfFile*)
 * @param s (Str)
 * @param lines (bool)
 * @return (Str)
 */
static Str keep_text(PdfFile* d, Str s, bool lines) {
    Buf b = {0};
    pdf_text_string(str_sub(s, 0, 1 << 20), &b);
    for (size_t i = 0; i < b.n; i++) {
        if (b.p[i] == '\r')
            b.p[i] = '\n';
        if ((u8)b.p[i] < 32 && !(lines && b.p[i] == '\n'))
            b.p[i] = ' ';
    }
    Str t = arena_str(&d->mem, buf_str(&b));
    buf_free(&b);
    return t;
}

/**
 * Add the entries of one level of the outline and those below them.
 * @param d (PdfFile*)
 * @param ref (Obj) the first one
 * @param seen (u8*) by number, so that a ring ends
 * @param level (int)
 * @return (void)
 */
static void walk_outline(PdfFile* d, Obj ref, u8* seen, int level) {
    for (Obj item; d->outline.n < MAX_OUTLINE; ref = obj_raw(item, "Next")) {
        if (ref.kind == PO_REF && (ref.n >= d->nx || seen[ref.n]++))
            return;
        item = pdf_resolve(d, ref);
        if (item.kind != PO_DICT)
            return;
        Str title =
            str_trim(keep_text(d, str_sub(obj_str(pdf_get(d, item, "Title")), 0, 1000), false));
        PdfOutline e = {.title = title, .level = level, .to = read_action(d, item, 0)};
        vec_push(&d->outline, e);
        if (level < 16)
            walk_outline(d, obj_raw(item, "First"), seen, level + 1);
    }
}

/**
 * List the outline of the document.
 * @param d (PdfFile*)
 * @param out (const PdfOutline**)
 * @return (int)
 */
int pdf_contents(PdfFile* d, const PdfOutline** out) {
    if (d->away)
        return d->away->contents(d->there, out);
    if (!d->outline_ready && !d->locked) {
        d->outline_ready = true;
        u8* seen         = xcalloc((size_t)d->nx + 1, 1);
        walk_outline(d, obj_raw(pdf_get(d, pdf_get(d, d->trailer, "Root"), "Outlines"), "First"),
                     seen, 0);
        free(seen);
    }
    *out = d->outline.p;
    return (int)d->outline.n;
}

/**
 * Find the dictionary that says what kind of field a widget belongs to, and its number.
 * @param d (PdfFile*)
 * @param ref (Obj)
 * @param id (u32*)
 * @return (Obj)
 */
static Obj field_of(PdfFile* d, Obj ref, u32* id) {
    Obj node = ref;
    for (int i = 0; i < MAX_NEST; i++) {
        Obj o = pdf_resolve(d, node), up = obj_raw(o, "Parent");
        if (obj_raw(o, "T").kind != PO_NULL || up.kind != PO_REF) {
            *id = node.kind == PO_REF ? node.n : 0;
            return o;
        }
        node = up;
    }
    return (Obj){0};
}

/**
 * Find the name of the state that turns a button on.
 * @param d (PdfFile*)
 * @param widget (Obj)
 * @return (Str)
 */
static Str on_state(PdfFile* d, Obj widget) {
    Obj n = pdf_get(d, pdf_get(d, widget, "AP"), "N");
    for (u32 i = 0; n.kind == PO_DICT && i < n.n; i++)
        if (!obj_is(n.v[2 * i], "Off"))
            return obj_str(n.v[2 * i]);
    return S("Yes");
}

/**
 * Read the options of a choice field: what is shown of each.
 * @param d (PdfFile*)
 * @param field (Obj)
 * @param f (PdfField*)
 * @return (void)
 */
static void read_options(PdfFile* d, Obj field, PdfField* f) {
    Obj opt = inherited(d, field, "Opt");
    if (opt.kind != PO_ARRAY || opt.n > 10000)
        return;
    Str* v = arena_array(&d->mem, Str, opt.n + 1);
    for (u32 i = 0; i < opt.n; i++) {
        Obj o = pdf_at(d, opt, i);
        v[i]  = keep_text(d, obj_str(o.kind == PO_ARRAY ? pdf_at(d, o, 1) : o), false);
    }
    f->options  = v;
    f->noptions = (int)opt.n;
}

/**
 * Read the size of the text from a default appearance string: the number before Tf.
 * @param d (PdfFile*)
 * @param da (Str)
 * @return (f32)
 */
static f32 text_size(PdfFile* d, Str da) {
    Arena mem = {0};
    Lexer l   = {.p = (const u8*)da.p, .end = (const u8*)da.p + da.n, .mem = &mem};
    f32 last = 0, size = 0;
    for (Obj o; (o = lex(&l)).kind != PO_END;) {
        if (obj_is(o, "Tf"))
            size = last;
        last = (f32)obj_num(o, 0);
    }
    arena_free(&mem);
    return CLAMP(size, 0, 1000);
}

/**
 * Tell the kind of a field from its type and flags.
 * @param btn (bool)
 * @param ch (bool)
 * @param flags (int)
 * @return (PdfFieldKind)
 */
static PdfFieldKind kind_of(bool btn, bool ch, int flags) {
    if (btn)
        return flags & 1 << 15 ? PDF_FIELD_RADIO : PDF_FIELD_CHECK;
    return ch ? PDF_FIELD_CHOICE : PDF_FIELD_TEXT;
}

/**
 * Read one widget. False when it is nothing that can be filled in.
 * @param d (PdfFile*)
 * @param ref (Obj)
 * @param f (PdfField*)
 * @return (bool)
 */
static bool read_field(PdfFile* d, Obj ref, PdfField* f) {
    Obj w      = pdf_resolve(d, ref);
    int hidden = obj_int(pdf_get(d, w, "F"), 0) & (2 | 32);
    if (!obj_is(pdf_get(d, w, "Subtype"), "Widget") || hidden || !pdf_rect(d, w, "Rect", &f->r))
        return false;
    Obj field = field_of(d, ref, &f->id), type = inherited(d, w, "FT"), v = inherited(d, w, "V");
    int flags = obj_int(inherited(d, w, "Ff"), 0);
    bool btn = obj_is(type, "Btn"), ch = obj_is(type, "Ch");
    f->widget = ref.kind == PO_REF ? ref.n : 0;
    if (field.kind != PO_DICT || !f->id || !f->widget || (btn && flags & 1 << 16) ||
        !(btn || ch || obj_is(type, "Tx")))
        return false;
    v            = field_value(d, f->id, v);
    f->kind      = kind_of(btn, ch, flags);
    f->read_only = flags & 1;
    f->multiline = f->kind == PDF_FIELD_TEXT && flags & 1 << 12;
    f->password  = f->kind == PDF_FIELD_TEXT && flags & 1 << 13;
    f->editable  = ch && flags & 1 << 18;
    f->list      = ch && !(flags & 1 << 17);
    f->align     = obj_int(inherited(d, w, "Q"), 0);
    f->max_len   = MAX(0, obj_int(inherited(d, w, "MaxLen"), 0));
    f->size      = text_size(d, obj_str(inherited(d, w, "DA")));
    if (btn) {
        f->on = arena_str(&d->mem, on_state(d, w));
        if (!field_changed(d, f->id) && obj_raw(w, "AS").kind == PO_NAME)
            v = pdf_get(d, w, "AS");
        f->value = arena_str(&d->mem, obj_str(v));
        return true;
    }
    if (v.kind == PO_ARRAY)
        v = pdf_at(d, v, 0);
    Buf text = {0};
    if (v.kind == PO_STREAM)
        pdf_decode(d, v, &text);
    f->value = keep_text(d, v.kind == PO_STREAM ? buf_str(&text) : obj_str(v), f->multiline);
    buf_free(&text);
    if (ch)
        read_options(d, w, f);
    return true;
}

/**
 * List the fields of a page.
 * @param d (PdfFile*)
 * @param page (int)
 * @param out (PdfField*)
 * @param max (int)
 * @return (int)
 */
int pdf_fields(PdfFile* d, int page, PdfField* out, int max) {
    if (d->away)
        return d->away->fields(d->there, page, out, max);
    Obj all = annots(d, page);
    int n   = 0;
    for (u32 i = 0; i < all.n && n < max; i++) {
        PdfField f = {0};
        if (!read_field(d, all.v[i], &f))
            continue;
        f.r      = mat_rect(page_matrix(&d->pages.p[page]), f.r);
        out[n++] = f;
    }
    return n;
}
