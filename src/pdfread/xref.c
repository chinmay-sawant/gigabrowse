#include "internal.h"

/**
 * Make room for object numbers below n; false when that is absurd.
 * @param d (PdfFile*)
 * @param n (u64)
 * @return (bool)
 */
static bool reserve(PdfFile* d, u64 n) {
    if (n > MAX_OBJECTS)
        return false;
    if (n > d->nx) {
        u32 cap = (u32)MAX(n, MIN((u64)d->nx * 2, MAX_OBJECTS));
        d->x    = xreallocarray(d->x, cap, sizeof *d->x);
        memset(d->x + d->nx, 0, (cap - d->nx) * sizeof *d->x);
        d->nx = cap;
    }
    return true;
}

/**
 * Note where an object is, unless a newer section has said so.
 * @param d (PdfFile*)
 * @param num (u64)
 * @param type (u8)
 * @param at (u64)
 * @param gen (u32)
 * @return (void)
 */
static void add_entry(PdfFile* d, u64 num, u8 type, u64 at, u32 gen) {
    if (reserve(d, num + 1) && !d->x[num].type)
        d->x[num] = (XEnt){.at = at, .gen = gen, .type = type + 1};
}

/**
 * Start reading at an offset of the file.
 * @param d (PdfFile*)
 * @param at (u64)
 * @return (Lexer)
 */
static Lexer lexer_at(PdfFile* d, u64 at) {
    const u8* p = (const u8*)d->data.p;
    return (Lexer){.p = p + MIN(at, d->data.n), .end = p + d->data.n, .mem = &d->mem};
}

/**
 * Find a word at or after an offset, or -1.
 * @param s (Str)
 * @param from (size_t)
 * @param word (const char*)
 * @return (ptrdiff_t)
 */
static ptrdiff_t find_from(Str s, size_t from, const char* word) {
    size_t n = strlen(word);
    while (from + n <= s.n) {
        const char* q = memmem(s.p + from, s.n - from, word, n);
        return q ? q - s.p : -1;
    }
    return -1;
}

/**
 * Take the bytes after the word "stream": as many as Length says when "endstream" follows them.
 * @param d (PdfFile*)
 * @param l (Lexer*)
 * @param dict (Obj)
 * @return (Str)
 */
static Str stream_bytes(PdfFile* d, Lexer* l, Obj dict) {
    if (l->p < l->end && *l->p == '\r')
        l->p++;
    if (l->p < l->end && *l->p == '\n')
        l->p++;
    size_t at = (size_t)(l->p - (const u8*)d->data.p), left = d->data.n - at;
    Obj length = obj_raw(dict, "Length");
    if (length.kind == PO_REF)
        length = d->x && length.n < d->nx ? pdf_resolve(d, length) : (Obj){0};
    if (length.kind == PO_INT && length.i >= 0 && (u64)length.i <= left) {
        Lexer t = lexer_at(d, at + (u64)length.i);
        t.end   = MIN(t.end, t.p + 32);
        if (str_starts(obj_str(lex(&t)), S("endstream"))) {
            l->p += length.i;
            return str_n(d->data.p + at, (size_t)length.i);
        }
    }
    ptrdiff_t end = find_from(buf_str(&d->data), at, "endstream");
    if (end < 0)
        end = find_from(buf_str(&d->data), at, "endobj");
    size_t n = end < 0 ? left : (size_t)end - at;
    l->p += n;
    if (n && d->data.p[at + n - 1] == '\n')
        n--;
    if (n && d->data.p[at + n - 1] == '\r')
        n--;
    return str_n(d->data.p + at, n);
}

/**
 * Read "num gen obj ..." at an offset. False when something else is there.
 * @param d (PdfFile*)
 * @param at (u64)
 * @param want (i64)
 * @param crypt (bool)
 * @param out (Obj*)
 * @return (bool)
 */
static bool object_at(PdfFile* d, u64 at, i64 want, bool crypt, Obj* out) {
    Lexer l = lexer_at(d, at);
    Obj num = lex(&l), gen = lex(&l);
    if (num.kind != PO_INT || gen.kind != PO_INT || (want >= 0 && num.i != want))
        return false;
    Obj word = lex(&l);
    if (!str_starts(obj_str(word), S("obj")))
        return false;
    l.p -= word.n - 3;
    if (crypt)
        l.d = d, l.num = (u32)num.i, l.gen = (u32)gen.i;
    Obj o = parse(&l, true);
    if (o.kind == PO_DICT) {
        Lexer back = l;
        if (obj_is(lex(&l), "stream")) {
            StreamObj* s = arena_new(&d->mem, StreamObj);
            s->dict      = arena_new(&d->mem, Obj);
            *s->dict     = o;
            s->num       = (u32)num.i;
            s->gen       = (u32)gen.i;
            s->raw       = stream_bytes(d, &l, o);
            o            = (Obj){.kind = PO_STREAM, .st = s};
        } else
            l = back;
    }
    if (o.kind == PO_WORD || o.kind == PO_END)
        o = (Obj){0};
    *out = o;
    return true;
}

/**
 * Read a cross-reference table after the word "xref", and its trailer into *t.
 * @param d (PdfFile*)
 * @param l (Lexer*)
 * @param t (Obj*)
 * @return (bool)
 */
static bool read_table(PdfFile* d, Lexer* l, Obj* t) {
    for (;;) {
        Obj first = lex(l);
        if (obj_is(first, "trailer")) {
            *t = parse(l, true);
            return t->kind == PO_DICT;
        }
        Obj count = lex(l);
        if (first.kind != PO_INT || count.kind != PO_INT || first.i < 0 || count.i < 0)
            return false;
        for (i64 i = 0; i < count.i; i++) {
            Lexer back = *l;
            Obj at = lex(l), gen = lex(l), how = lex(l);
            if (at.kind != PO_INT || gen.kind != PO_INT || how.kind != PO_WORD) {
                *l = back;
                break;
            }
            if (obj_is(how, "n") && at.i > 0)
                add_entry(d, (u64)first.i + (u64)i, 1, (u64)at.i, (u32)gen.i);
            else if (obj_is(how, "f"))
                add_entry(d, (u64)first.i + (u64)i, 0, 0, 0);
        }
    }
}

/**
 * Read a big-endian number of w bytes.
 * @param p (const u8*)
 * @param w (int)
 * @return (u64)
 */
static u64 be(const u8* p, int w) {
    u64 v = 0;
    while (w-- > 0)
        v = v << 8 | *p++;
    return v;
}

/**
 * Read a cross-reference stream; its dictionary is the trailer.
 * @param d (PdfFile*)
 * @param at (u64)
 * @param t (Obj*)
 * @return (bool)
 */
static bool read_xref_stream(PdfFile* d, u64 at, Obj* t) {
    Obj o;
    if (!object_at(d, at, -1, false, &o) || o.kind != PO_STREAM)
        return false;
    o.st->plain = true;
    f32 w[3];
    Obj wa = obj_raw(o, "W"), index = obj_raw(o, "Index");
    if (pdf_numbers(d, wa, w, 3) < 3)
        return false;
    int w0 = (int)CLAMP(w[0], -1, 9), w1 = (int)CLAMP(w[1], -1, 9), w2 = (int)CLAMP(w[2], -1, 9);
    if (w0 < 0 || w1 < 0 || w2 < 0 || w0 > 8 || w1 > 8 || w2 > 8 || !(w0 + w1 + w2))
        return false;
    Buf b = {0};
    pdf_decode(d, o, &b);
    const u8 *p = (const u8*)b.p, *end = p + b.n;
    u32 sections = index.kind == PO_ARRAY ? index.n / 2 : 1;
    for (u32 s = 0; s < sections; s++) {
        i64 first = index.kind == PO_ARRAY ? obj_int(index.v[2 * s], 0) : 0,
            count = index.kind == PO_ARRAY ? obj_int(index.v[2 * s + 1], 0)
                                           : obj_int(obj_raw(o, "Size"), 0);
        for (i64 i = 0; i < count && first >= 0 && end - p >= w0 + w1 + w2; i++) {
            u64 type = w0 ? be(p, w0) : 1, a = be(p + w0, w1), g = be(p + w0 + w1, w2);
            p += w0 + w1 + w2;
            if (type <= 2)
                add_entry(d, (u64)(first + i), (u8)type, a, (u32)g);
        }
    }
    buf_free(&b);
    *t = *o.st->dict;
    return true;
}

/**
 * Read all sections, newest first. False when one is damaged.
 * @param d (PdfFile*)
 * @return (bool)
 */
static bool read_sections(PdfFile* d) {
    Str all      = buf_str(&d->data);
    size_t tail  = all.n > 2048 ? all.n - 2048 : 0;
    ptrdiff_t at = -1;
    for (ptrdiff_t q = (ptrdiff_t)tail - 1;
         (q = find_from(all, (size_t)(q + 1), "startxref")) >= 0;)
        at = q;
    if (at < 0)
        return false;
    Lexer l = lexer_at(d, (u64)at + 9);
    Obj off = lex(&l);
    u64 seen[1024];
    int nseen = 0;
    while (off.kind == PO_INT && off.i >= 0) {
        for (int i = 0; i < nseen; i++)
            if (seen[i] == (u64)off.i)
                return d->trailer.kind == PO_DICT;
        if (nseen == (int)ARRAY_LEN(seen))
            return false;
        seen[nseen++] = (u64)off.i;
        Obj t         = {0};
        l             = lexer_at(d, (u64)off.i);
        if (!(obj_is(lex(&l), "xref") ? read_table(d, &l, &t)
                                      : read_xref_stream(d, (u64)off.i, &t)))
            return false;
        if (d->trailer.kind != PO_DICT)
            d->trailer = t;
        Obj hybrid = obj_raw(t, "XRefStm"), ignored;
        if (hybrid.kind == PO_INT && hybrid.i >= 0)
            read_xref_stream(d, (u64)hybrid.i, &ignored);
        off = obj_raw(t, "Prev");
    }
    return nseen > 0;
}

/**
 * Forget every object that was read, after the table was made anew.
 * @param d (PdfFile*)
 * @return (void)
 */
static void forget(PdfFile* d) {
    for (u32 i = 0; i < d->nx; i++)
        d->x[i].obj = NULL;
}

/**
 * Load an object stream, with the numbers and offsets of its objects. NULL when it is none.
 * @param d (PdfFile*)
 * @param num (u32)
 * @return (ObjStm*)
 */
static ObjStm* load_objstm(PdfFile* d, u32 num) {
    for (size_t i = 0; i < d->objstms.n; i++)
        if (d->objstms.p[i]->num == num)
            return d->objstms.p[i];
    if (num >= d->nx || d->x[num].type != 2)
        return NULL;
    Obj o = pdf_object(d, num);
    if (o.kind != PO_STREAM)
        return NULL;
    ObjStm* s = xcalloc(1, sizeof *s);
    s->num    = num;
    vec_push(&d->objstms, s);
    pdf_decode(d, o, &s->data);
    int n    = obj_int(pdf_get(d, o, "N"), 0);
    s->first = (u32)MAX(0, obj_int(pdf_get(d, o, "First"), 0));
    if (n <= 0 || (size_t)n > s->data.n / 2)
        return s;
    s->index = xcalloc((size_t)n * 2, sizeof *s->index);
    Lexer l  = {.p = (const u8*)s->data.p, .end = (const u8*)s->data.p + s->data.n, .mem = &d->mem};
    for (; s->n < (u32)n; s->n++) {
        Obj a = lex(&l), b = lex(&l);
        if (a.kind != PO_INT || b.kind != PO_INT)
            break;
        s->index[2 * s->n]     = (u32)a.i;
        s->index[2 * s->n + 1] = (u32)b.i;
    }
    return s;
}

/**
 * Read an object from an object stream.
 * @param d (PdfFile*)
 * @param num (u32)
 * @param e (const XEnt*)
 * @param out (Obj*)
 * @return (bool)
 */
static bool object_in_stream(PdfFile* d, u32 num, const XEnt* e, Obj* out) {
    ObjStm* s = load_objstm(d, (u32)e->at);
    if (!s)
        return false;
    u32 i = e->gen;
    if (i >= s->n || s->index[2 * i] != num)
        for (i = 0; i < s->n && s->index[2 * i] != num;)
            i++;
    if (i >= s->n)
        return false;
    u64 at  = (u64)s->first + s->index[2 * i + 1];
    Lexer l = {.p   = (const u8*)s->data.p + MIN(at, s->data.n),
               .end = (const u8*)s->data.p + s->data.n,
               .mem = &d->mem};
    *out    = parse(&l, true);
    if (out->kind == PO_WORD || out->kind == PO_END)
        *out = (Obj){0};
    return true;
}

/**
 * Return an object by number; null when it is missing. The first damaged one sets off a repair.
 * @param d (PdfFile*)
 * @param num (u32)
 * @return (Obj)
 */
Obj pdf_object(PdfFile* d, u32 num) {
    if (num >= d->nx || d->x[num].busy || d->x[num].type < 2)
        return (Obj){0};
    if (d->x[num].obj)
        return *d->x[num].obj;
    XEnt e         = d->x[num];
    d->x[num].busy = true;
    Obj o          = {0};
    bool ok = e.type == 2 ? object_at(d, e.at, num, true, &o) : object_in_stream(d, num, &e, &o);
    d->x[num].busy = false;
    if (!ok && !d->repaired) {
        xref_repair(d);
        return pdf_object(d, num);
    }
    d->x[num].obj  = arena_new(&d->mem, Obj);
    *d->x[num].obj = o;
    return o;
}

/**
 * Follow references until something else is found.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @return (Obj)
 */
Obj pdf_resolve(PdfFile* d, Obj o) {
    for (int i = 0; o.kind == PO_REF; i++) {
        if (i == 32)
            return (Obj){0};
        o = pdf_object(d, o.n);
    }
    return o;
}

/**
 * Look up a key and follow references.
 * @param d (PdfFile*)
 * @param dict (Obj)
 * @param key (const char*)
 * @return (Obj)
 */
Obj pdf_get(PdfFile* d, Obj dict, const char* key) {
    return pdf_resolve(d, obj_raw(pdf_resolve(d, dict), key));
}

/**
 * Return an item of an array and follow references; null outside of it.
 * @param d (PdfFile*)
 * @param array (Obj)
 * @param i (u32)
 * @return (Obj)
 */
Obj pdf_at(PdfFile* d, Obj array, u32 i) {
    return array.kind == PO_ARRAY && i < array.n ? pdf_resolve(d, array.v[i]) : (Obj){0};
}

/**
 * Copy up to max numbers of an array and return how many there were.
 * @param d (PdfFile*)
 * @param array (Obj)
 * @param out (f32*)
 * @param max (int)
 * @return (int)
 */
int pdf_numbers(PdfFile* d, Obj array, f32* out, int max) {
    array = pdf_resolve(d, array);
    int n = array.kind == PO_ARRAY ? (int)MIN(array.n, (u32)max) : 0;
    for (int i = 0; i < n; i++)
        out[i] = (f32)obj_num(pdf_at(d, array, (u32)i), 0);
    return n;
}

/**
 * Take over what a trailer found in the repair knows.
 * @param d (PdfFile*)
 * @param t (Obj)
 * @return (void)
 */
static void merge_trailer(PdfFile* d, Obj t) {
    static const char* const keys[] = {"Root", "Encrypt", "ID", "Info"};
    if (t.kind != PO_DICT)
        return;
    Obj* v = arena_array(&d->mem, Obj, 2 * ARRAY_LEN(keys));
    u32 n  = 0;
    for (size_t i = 0; i < ARRAY_LEN(keys); i++) {
        Obj o = obj_raw(t, keys[i]);
        if (o.kind == PO_NULL)
            o = obj_raw(d->trailer, keys[i]);
        if (o.kind != PO_NULL) {
            v[2 * n]     = obj_name(keys[i]);
            v[2 * n + 1] = o;
            n++;
        }
    }
    d->trailer = (Obj){.kind = PO_DICT, .n = n, .v = v};
}

/**
 * Tell whether "num gen obj" ends at p, the place of "obj", and where it starts.
 * @param all (Str)
 * @param p (size_t)
 * @param num (u64*)
 * @param start (size_t*)
 * @return (bool)
 */
static bool object_head(Str all, size_t p, u64* num, size_t* start) {
    size_t i = p;
    u64 v[2] = {0, 0};
    for (int k = 0; k < 2; k++) {
        size_t space = i;
        while (i > 0 && ch_ws(all.p[i - 1]))
            i--;
        if (i == space && k)
            return false;
        size_t end = i;
        u64 place  = 1;
        while (i > 0 && ch_digit(all.p[i - 1]) && end - i < 10) {
            v[k] += (u64)(all.p[--i] - '0') * place;
            place *= 10;
        }
        if (i == end)
            return false;
    }
    *num   = v[1];
    *start = i;
    return true;
}

/**
 * Index the objects in the object streams found, for numbers that nothing else has.
 * @param d (PdfFile*)
 * @return (void)
 */
static void repair_objstms(PdfFile* d) {
    u32 n = d->nx;
    for (u32 i = 0; i < n; i++) {
        if (d->x[i].type != 2)
            continue;
        Lexer l = lexer_at(d, d->x[i].at);
        l.end   = MIN(l.end, l.p + 400);
        Str s   = str_n((const char*)l.p, (size_t)(l.end - l.p));
        if (str_find(s, S("ObjStm")) < 0)
            continue;
        ObjStm* o = load_objstm(d, i);
        for (u32 k = 0; o && k < o->n; k++)
            add_entry(d, o->index[2 * k], 2, i, k);
    }
}

/**
 * Look for the catalog among all objects when no trailer names it.
 * @param d (PdfFile*)
 * @return (void)
 */
static void find_root(PdfFile* d) {
    if (obj_is(pdf_get(d, pdf_get(d, d->trailer, "Root"), "Type"), "Catalog") ||
        pdf_get(d, pdf_get(d, d->trailer, "Root"), "Pages").kind == PO_DICT)
        return;
    for (u32 i = 0; i < d->nx; i++)
        if (d->x[i].type >= 2 && obj_is(pdf_get(d, pdf_object(d, i), "Type"), "Catalog")) {
            Obj* v = arena_array(&d->mem, Obj, 2);
            v[0]   = obj_name("Root");
            v[1]   = (Obj){.kind = PO_REF, .n = i};
            merge_trailer(d, (Obj){.kind = PO_DICT, .n = 1, .v = v});
        }
}

/**
 * Make the table anew from the objects in the file, the last one of a number winning.
 * @param d (PdfFile*)
 * @return (void)
 */
void xref_repair(PdfFile* d) {
    if (d->repaired)
        return;
    d->repaired = true;
    Str all     = buf_str(&d->data);
    memset(d->x, 0, d->nx * sizeof *d->x);
    for (size_t p = 0; p + 3 <= all.n;) {
        ptrdiff_t q = find_from(all, p, "obj");
        if (q < 0)
            break;
        u64 num;
        size_t start;
        if ((!q || all.p[q - 1] != 'd') && object_head(all, (size_t)q, &num, &start) &&
            reserve(d, num + 1))
            d->x[num] = (XEnt){.at = start, .type = 2};
        p = (size_t)q + 3;
    }
    for (ptrdiff_t q = -1; (q = find_from(all, (size_t)(q + 1), "trailer")) >= 0;) {
        Lexer l = lexer_at(d, (u64)q + 7);
        merge_trailer(d, parse(&l, true));
    }
    for (u32 i = 0; i < d->nx; i++) {
        Obj o;
        Str head = str_sub(all, d->x[i].at, d->x[i].at + 300);
        if (d->x[i].type == 2 && str_find(head, S("/XRef")) >= 0 &&
            object_at(d, d->x[i].at, i, false, &o) && o.kind == PO_STREAM)
            merge_trailer(d, *o.st->dict);
    }
    forget(d);
    if (!d->crypt)
        crypt_open(d);
    repair_objstms(d);
    find_root(d);
}

/**
 * Read the cross-reference data, repairing it when needed. False when there is no object at all.
 * @param d (PdfFile*)
 * @return (bool)
 */
bool xref_load(PdfFile* d) {
    if (!read_sections(d) || obj_raw(d->trailer, "Root").kind == PO_NULL)
        xref_repair(d);
    return d->nx > 0;
}

/**
 * Drop the decoded object streams.
 * @param d (PdfFile*)
 * @return (void)
 */
void objstms_free(PdfFile* d) {
    for (size_t i = 0; i < d->objstms.n; i++) {
        buf_free(&d->objstms.p[i]->data);
        free(d->objstms.p[i]->index);
        free(d->objstms.p[i]);
    }
    vec_free(&d->objstms);
}
