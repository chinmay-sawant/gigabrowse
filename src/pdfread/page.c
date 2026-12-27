#include "internal.h"

#define MAX_PAGES 500000

/**
 * Look a key up in a node, or in the ones above it.
 * @param d (PdfFile*)
 * @param node (Obj)
 * @param key (const char*)
 * @return (Obj)
 */
Obj inherited(PdfFile* d, Obj node, const char* key) {
    for (int i = 0; i < MAX_NEST; i++) {
        Obj o = pdf_get(d, node, key);
        if (o.kind != PO_NULL)
            return o;
        node = pdf_get(d, node, "Parent");
        if (node.kind != PO_DICT)
            break;
    }
    return (Obj){0};
}

typedef struct Above {
    Obj resources, media, crop, rotate;
} Above;

/**
 * Read what a node says itself, over what the ones above it said.
 * @param d (PdfFile*)
 * @param node (Obj)
 * @param a (Above)
 * @return (Above)
 */
static Above take(PdfFile* d, Obj node, Above a) {
    Obj r = pdf_get(d, node, "Resources"), m = pdf_get(d, node, "MediaBox"),
        c = pdf_get(d, node, "CropBox"), t = pdf_get(d, node, "Rotate");
    return (Above){r.kind ? r : a.resources, m.kind ? m : a.media, c.kind ? c : a.crop,
                   t.kind ? t : a.rotate};
}

/**
 * Turn four numbers into a rectangle; false when it has no area.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param r (Rect*)
 * @return (bool)
 */
static bool box_of(PdfFile* d, Obj o, Rect* r) {
    f32 v[4];
    if (pdf_numbers(d, o, v, 4) < 4)
        return false;
    *r = (Rect){MIN(v[0], v[2]), MIN(v[1], v[3]), fabsf(v[2] - v[0]), fabsf(v[3] - v[1])};
    return isfinite(r->x + r->y + r->w + r->h) && r->w >= 1 && r->h >= 1;
}

/**
 * Add a page.
 * @param d (PdfFile*)
 * @param dict (Obj)
 * @param num (u32)
 * @param a (Above)
 * @return (void)
 */
static void add_page(PdfFile* d, Obj dict, u32 num, Above a) {
    PdfPage p  = {.dict = dict, .resources = a.resources, .num = num};
    Rect media = {0, 0, 612, 792}, crop;
    if (!box_of(d, a.media, &media))
        media = (Rect){0, 0, 612, 792};
    p.box = media;
    if (box_of(d, a.crop, &crop)) {
        crop = rect_intersect(crop, media);
        if (crop.w >= 1 && crop.h >= 1)
            p.box = crop;
    }
    int turn = obj_int(a.rotate, 0) % 360;
    p.rotate = turn < 0 ? (turn + 360) / 90 * 90 : turn / 90 * 90;
    p.unit   = (f32)obj_num(pdf_get(d, dict, "UserUnit"), 1);
    if (!(p.unit >= 0.01f && p.unit <= 1000))
        p.unit = 1;
    vec_push(&d->pages, p);
}

/**
 * Add the pages below a node of the tree. seen: a bit for every object number.
 * @param d (PdfFile*)
 * @param ref (Obj)
 * @param above (Above)
 * @param depth (int)
 * @param seen (u8*)
 * @return (void)
 */
static void walk(PdfFile* d, Obj ref, Above above, int depth, u8* seen) {
    u32 num = ref.kind == PO_REF ? ref.n : 0;
    if (depth > MAX_NEST || d->pages.n >= MAX_PAGES || num >= d->nx ||
        (num && seen[num / 8] >> (num & 7) & 1))
        return;
    seen[num / 8] |= (u8)(1u << (num & 7));
    Obj node = pdf_resolve(d, ref);
    if (node.kind != PO_DICT)
        return;
    Obj kids = pdf_get(d, node, "Kids");
    Above a  = take(d, node, above);
    if (kids.kind != PO_ARRAY) {
        if (!obj_is(pdf_get(d, node, "Type"), "Pages"))
            add_page(d, node, num, a);
        return;
    }
    for (u32 i = 0; i < kids.n; i++)
        walk(d, kids.v[i], a, depth + 1, seen);
}

/**
 * List the pages: from the tree, or all page objects of the file when the tree has none.
 * @param d (PdfFile*)
 * @return (void)
 */
void pages_load(PdfFile* d) {
    d->pages.n = 0;
    u32 n      = d->nx;
    u8* seen   = xcalloc(n / 8 + 1, 1);
    walk(d, obj_raw(pdf_get(d, d->trailer, "Root"), "Pages"), (Above){0}, 0, seen);
    free(seen);
    if (!d->pages.n && !d->repaired)
        xref_repair(d);
    for (u32 i = 1; !d->pages.n && i < 2; i++) {
        seen = xcalloc(d->nx / 8 + 1, 1);
        walk(d, obj_raw(pdf_get(d, d->trailer, "Root"), "Pages"), (Above){0}, 0, seen);
        free(seen);
    }
    for (u32 i = 1, all = d->pages.n ? 0 : d->nx; i < all && d->pages.n < MAX_PAGES; i++) {
        Obj o = pdf_object(d, i);
        if (o.kind != PO_DICT || !obj_is(pdf_get(d, o, "Type"), "Page"))
            continue;
        Above a = {inherited(d, o, "Resources"), inherited(d, o, "MediaBox"),
                   inherited(d, o, "CropBox"), inherited(d, o, "Rotate")};
        add_page(d, o, i, a);
    }
    free(d->page_at);
    d->page_at  = xcalloc((size_t)d->nx + 1, sizeof *d->page_at);
    d->npage_at = d->nx;
    for (size_t i = 0; i < d->pages.n; i++)
        if (d->pages.p[i].num < d->npage_at)
            d->page_at[d->pages.p[i].num] = (u32)i + 1;
}

/**
 * Return the index of the page with an object number, or -1.
 * @param d (const PdfFile*)
 * @param num (u32)
 * @return (int)
 */
int page_of_num(const PdfFile* d, u32 num) {
    return num && num < d->npage_at ? (int)d->page_at[num] - 1 : -1;
}

static const PdfElsewhere* g_elsewhere;

/**
 * Read documents elsewhere from now on; NULL: here.
 * @param e (const PdfElsewhere*)
 * @return (void)
 */
void pdf_set_elsewhere(const PdfElsewhere* e) { g_elsewhere = e; }

/**
 * Open a document; see pdfread.h.
 * @param data (Buf*)
 * @param status (PdfStatus*)
 * @return (PdfFile*)
 */
PdfFile* pdf_open(Buf* data, PdfStatus* status) {
    PdfFile* d = xcalloc(1, sizeof *d);
    if (g_elsewhere) {
        d->away  = g_elsewhere;
        d->there = d->away->open(data, status);
        if (d->there)
            return d;
        free(d);
        return NULL;
    }
    d->data = *data;
    *data   = (Buf){0};
    *status = PDF_OK;
    if (!xref_load(d))
        xref_repair(d);
    bool known = true;
    if (!d->crypt)
        known = crypt_open(d);
    if (d->crypt && known && !crypt_try(d, S(""))) {
        d->locked = true;
        *status   = PDF_LOCKED;
        return d;
    }
    if (known)
        pages_load(d);
    if (d->pages.n)
        return d;
    *status = PDF_DAMAGED;
    pdf_close(d);
    return NULL;
}

/**
 * Try a password on a locked document.
 * @param d (PdfFile*)
 * @param password (Str)
 * @return (bool)
 */
bool pdf_unlock(PdfFile* d, Str password) {
    if (d->away)
        return d->away->unlock(d->there, password);
    if (!d->locked)
        return true;
    if (!crypt_try(d, password))
        return false;
    d->locked = false;

    for (u32 i = 0; i < d->nx; i++)
        d->x[i].obj = NULL;
    objstms_free(d);
    pages_load(d);
    return true;
}

/**
 * Free a document.
 * @param d (PdfFile*)
 * @return (void)
 */
void pdf_close(PdfFile* d) {
    if (!d)
        return;
    if (d->away) {
        d->away->close(d->there);
        free(d);
        return;
    }
    for (size_t i = 0; i < d->fonts.n; i++)
        pdf_font_free(d->fonts.p[i]);
    vec_free(&d->fonts);
    images_free_all(d);
    objstms_free(d);
    vec_free(&d->pages);
    vec_free(&d->outline);
    vec_free(&d->fields);
    free(d->page_at);
    free(d->crypt);
    free(d->x);
    arena_free(&d->mem);
    buf_free(&d->data);
    free(d);
}

/**
 * Return the file as it came.
 * @param d (const PdfFile*)
 * @return (Str)
 */
Str pdf_bytes(const PdfFile* d) { return d->away ? d->away->bytes(d->there) : buf_str(&d->data); }

/**
 * Return the number of pages.
 * @param d (const PdfFile*)
 * @return (int)
 */
int pdf_page_count(const PdfFile* d) {
    return d->away ? d->away->pages(d->there) : (int)d->pages.n;
}

/**
 * Tell the size of a page as it is shown.
 * @param d (const PdfFile*)
 * @param page (int)
 * @param w (f32*)
 * @param h (f32*)
 * @return (void)
 */
void pdf_page_size(const PdfFile* d, int page, f32* w, f32* h) {
    *w = 612;
    *h = 792;
    if (page < 0 || page >= pdf_page_count(d))
        return;
    if (d->away) {
        d->away->size(d->there, page, w, h);
        return;
    }
    const PdfPage* p = &d->pages.p[page];
    f32 a = CLAMP(p->box.w * p->unit, 1, 14400), b = CLAMP(p->box.h * p->unit, 1, 14400);
    *w = p->rotate % 180 ? b : a;
    *h = p->rotate % 180 ? a : b;
}

static const u16 doc_low[8]   = {0x2d8, 0x2c7, 0x2c6, 0x2d9, 0x2dd, 0x2db, 0x2da, 0x2dc};
static const u16 doc_high[33] = {
    0x2022, 0x2020, 0x2021, 0x2026, 0x2014, 0x2013, 0x192,  0x2044, 0x2039, 0x203a, 0x2212,
    0x2030, 0x201e, 0x201c, 0x201d, 0x2018, 0x2019, 0x201a, 0x2122, 0xfb01, 0xfb02, 0x141,
    0x152,  0x160,  0x178,  0x17d,  0x131,  0x142,  0x153,  0x161,  0x17e,  0xfffd, 0x20ac};

/**
 * Append a text string as UTF-8 (7.9.2.2).
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
void pdf_text_string(Str s, Buf* out) {
    const u8* p = (const u8*)s.p;
    if (s.n >= 2 && ((p[0] == 0xfe && p[1] == 0xff) || (p[0] == 0xff && p[1] == 0xfe))) {
        bool little = p[0] == 0xff;
        size_t n    = s.n / 2 - 1;
        u16* u      = xreallocarray(NULL, n + 1, sizeof *u);
        for (size_t i = 0; i < n; i++)
            u[i] = little ? (u16)(p[2 * i + 2] | p[2 * i + 3] << 8)
                          : (u16)(p[2 * i + 2] << 8 | p[2 * i + 3]);
        utf16_to_utf8(u, n, out);
        free(u);
        return;
    }
    if (str_starts(s, S("\xef\xbb\xbf"))) {
        const char *q = s.p + 3, *end = s.p + s.n;
        while (q < end)
            buf_put_cp(out, utf8_next(&q, end));
        return;
    }
    for (size_t i = 0; i < s.n; i++)
        buf_put_cp(out, p[i] >= 0x18 && p[i] < 0x20    ? doc_low[p[i] - 0x18]
                        : p[i] >= 0x80 && p[i] <= 0xa0 ? doc_high[p[i] - 0x80]
                                                       : p[i]);
}

/**
 * Return the title that the document gives itself.
 * @param d (PdfFile*)
 * @return (Str)
 */
Str pdf_title(PdfFile* d) {
    if (d->away)
        return d->away->title(d->there);
    if (d->title_ready || d->locked)
        return d->title;
    Buf b          = {0};
    d->title_ready = true;
    pdf_text_string(str_sub(obj_str(pdf_get(d, pdf_get(d, d->trailer, "Info"), "Title")), 0, 1024),
                    &b);
    for (size_t i = 0; i < b.n; i++)
        if ((u8)b.p[i] < 32)
            b.p[i] = ' ';
    d->title = arena_str(&d->mem, str_trim(buf_str(&b)));
    buf_free(&b);
    return d->title;
}
