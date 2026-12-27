#include "internal.h"
#include <time.h>

/**
 * Start a file.
 * @param info (const PdfInfo*)
 * @return (PdfDoc*)
 */
PdfDoc* pdf_new(const PdfInfo* info) {
    PdfDoc* d     = xcalloc(1, sizeof *d);
    d->info       = *info;
    d->info.title = arena_str(&d->a, info->title);
    d->info.lang  = arena_str(&d->a, info->lang);
    buf_puts(&d->file, S("%PDF-1.7\n%\xE2\xE3\xCF\xD3\n"));
    vec_push(&d->objs, (Obj){.packed = -1});
    text_init();
    sink_init(d);
    return d;
}

/**
 * Return the area of the current page in points.
 * @param d (const PdfDoc*)
 * @return (Rect)
 */
Rect page_box(const PdfDoc* d) {
    const PdfPage* p = &vec_last(&d->pages);
    return (Rect){0, 0, p->w * POINTS, p->h * POINTS};
}

/**
 * Note that the current page needs an object.
 * @param d (PdfDoc*)
 * @param kind (int)
 * @param obj (int)
 * @return (void)
 */
void page_use(PdfDoc* d, int kind, int obj) {
    PdfPage* p = &vec_last(&d->pages);
    for (size_t i = p->seen.n; i-- > 0;)
        if (p->seen.p[i] == obj)
            return;
    vec_push(&p->seen, obj);
    buf_printf(&p->used[kind], "/%c%d %d 0 R", "FXGH"[kind], obj, obj);
}

/**
 * Write what the current page has drawn.
 * @param d (PdfDoc*)
 * @return (void)
 */
static void page_end(PdfDoc* d) {
    if (!d->canvas)
        return;
    canvas_free(d->canvas);
    d->canvas  = NULL;
    PdfPage* p = &vec_last(&d->pages);
    Stream s   = vec_pop(&d->streams);
    for (size_t i = 0; i < s.levels.n; i++)
        if (s.levels.p[i].open)
            buf_puts(&s.b, S("Q "));
    obj_stream(d, p->contents, S(""), buf_str(&s.b));
    stream_free(&s);
    static const char* const names[] = {"Font", "XObject", "ExtGState", "Shading"};
    Buf b                            = {0};
    buf_puts(&b, S("<<"));
    for (int i = 0; i < USED_KINDS; i++) {
        if (p->used[i].n)
            buf_printf(&b, "/%s<<%.*s>>", names[i], STR_ARG(buf_str(&p->used[i])));
        buf_free(&p->used[i]);
    }
    buf_puts(&b, S(">>"));
    obj_put(d, p->resources, buf_str(&b));
    buf_free(&b);
    vec_free(&p->seen);
}

/**
 * Start a page.
 * @param d (PdfDoc*)
 * @param w (f32)
 * @param h (f32)
 * @return (Canvas*)
 */
Canvas* pdf_page(PdfDoc* d, f32 w, f32 h) {
    page_end(d);
    const f32 k = POINTS / PDF_UNITS;
    w           = CLAMP(w, 4.f, 19000.f);
    h           = CLAMP(h, 4.f, 19000.f);
    vec_push(
        &d->pages,
        (PdfPage){
            .obj = obj_new(d), .contents = obj_new(d), .resources = obj_new(d), .w = w, .h = h});
    vec_push(&d->streams, (Stream){.pen = {.width = 1, .miter = 10}});
    d->base   = (Mat){k, 0, 0, -k, 0, h * POINTS};
    d->canvas = canvas_new_sink(&d->sink, (int)ceilf(w * PDF_UNITS), (int)ceilf(h * PDF_UNITS));
    canvas_set_transform(d->canvas, (Mat){PDF_UNITS, 0, 0, PDF_UNITS, 0, 0});
    return d->canvas;
}

/**
 * Make an area of the current page a link to a URL.
 * @param d (PdfDoc*)
 * @param r (Rect)
 * @param url (Str)
 * @return (void)
 */
void pdf_link(PdfDoc* d, Rect r, Str url) {
    if (d->pages.n && !rect_empty(r))
        vec_push(&vec_last(&d->pages).links, (Mark){.r = r, .url = arena_str(&d->a, url)});
}

/**
 * Make an area of the current page a link to a place in the file.
 * @param d (PdfDoc*)
 * @param r (Rect)
 * @param page (int) from 0
 * @param y (f32)
 * @return (void)
 */
void pdf_link_to(PdfDoc* d, Rect r, int page, f32 y) {
    if (d->pages.n && !rect_empty(r))
        vec_push(&vec_last(&d->pages).links, (Mark){.r = r, .page = page, .y = y});
}

/**
 * Add a heading to the outline.
 * @param d (PdfDoc*)
 * @param level (int) 1 is the highest
 * @param title (Str)
 * @param page (int) from 0
 * @param y (f32)
 * @return (void)
 */
void pdf_outline(PdfDoc* d, int level, Str title, int page, f32 y) {
    vec_push(&d->heads, (Head){.level = level,
                               .page  = page,
                               .title = arena_str(&d->a, str_cut(title, 400)),
                               .y     = y});
}

/**
 * Append a place in the file.
 * @param d (const PdfDoc*)
 * @param b (Buf*)
 * @param page (int)
 * @param y (f32)
 * @return (void)
 */
static void put_dest(const PdfDoc* d, Buf* b, int page, f32 y) {
    const PdfPage* p = &d->pages.p[CLAMP(page, 0, (int)d->pages.n - 1)];
    buf_printf(b, "[%d 0 R/XYZ null ", p->obj);
    put_num(b, (p->h - y) * POINTS);
    buf_puts(b, S("null]"));
}

/**
 * Append a string of bytes.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void put_bytes(Buf* b, Str s) {
    buf_putc(b, '(');
    for (size_t i = 0; i < s.n; i++) {
        const u8 c = (u8)s.p[i];
        if (c == '(' || c == ')' || c == '\\')
            buf_printf(b, "\\%c", c);
        else if (c < 32 || c > 126)
            buf_printf(b, "\\%03o", c);
        else
            buf_putc(b, (char)c);
    }
    buf_putc(b, ')');
}

/**
 * Write a page with its links.
 * @param d (PdfDoc*)
 * @param p (PdfPage*)
 * @param parent (int)
 * @return (void)
 */
static void page_put(PdfDoc* d, PdfPage* p, int parent) {
    Buf b = {0};
    buf_printf(&b, "<</Type/Page/Parent %d 0 R/Contents %d 0 R/Resources %d 0 R/MediaBox[0 0 ",
               parent, p->contents, p->resources);
    put_num(&b, p->w * POINTS);
    put_num(&b, p->h * POINTS);
    buf_puts(&b, S("]/Group<</S/Transparency/CS/DeviceRGB>>"));
    if (p->links.n)
        buf_puts(&b, S("/Annots["));
    for (size_t i = 0; i < p->links.n; i++) {
        const Mark* l = &p->links.p[i];
        buf_puts(&b, S("<</Type/Annot/Subtype/Link/F 4/Border[0 0 0]/Rect["));
        put_nums(&b,
                 (f32[]){l->r.x * POINTS, (p->h - l->r.y - l->r.h) * POINTS,
                         (l->r.x + l->r.w) * POINTS, (p->h - l->r.y) * POINTS},
                 4);
        buf_putc(&b, ']');
        if (l->url.n) {
            buf_puts(&b, S("/A<</S/URI/URI"));
            put_bytes(&b, l->url);
            buf_puts(&b, S(">>>>"));
        } else {
            buf_puts(&b, S("/Dest"));
            put_dest(d, &b, l->page, l->y);
            buf_puts(&b, S(">>"));
        }
    }
    buf_puts(&b, p->links.n ? S("]>>") : S(">>"));
    obj_put(d, p->obj, buf_str(&b));
    buf_free(&b);
}

/**
 * Write the headings i to end that hang below one, and all below them.
 * @param d (PdfDoc*)
 * @param parent (int) object
 * @param dict (Buf*) gets where the children are
 * @param i (size_t)
 * @param end (size_t)
 * @return (void)
 */
static void heads_put(PdfDoc* d, int parent, Buf* dict, size_t i, size_t end) {
    int prev = 0, count = 0;
    const int first = d->heads.p[i].obj;
    while (i < end) {
        const Head* h = &d->heads.p[i];
        size_t next   = i + 1;
        while (next < end && d->heads.p[next].level > h->level)
            next++;
        Buf b = {0};
        buf_printf(&b, "<</Parent %d 0 R/Title", parent);
        obj_text(&b, h->title);
        buf_puts(&b, S("/Dest"));
        put_dest(d, &b, h->page, h->y);
        if (prev)
            buf_printf(&b, "/Prev %d 0 R", prev);
        if (next < end)
            buf_printf(&b, "/Next %d 0 R", d->heads.p[next].obj);
        if (next > i + 1)
            heads_put(d, h->obj, &b, i + 1, next);
        buf_puts(&b, S(">>"));
        obj_put(d, h->obj, buf_str(&b));
        buf_free(&b);
        prev = h->obj;
        i    = next;
        count++;
    }
    buf_printf(dict, "/First %d 0 R/Last %d 0 R/Count %d", first, prev, count);
}

/**
 * Write the outline.
 * @param d (PdfDoc*)
 * @return (int) its object, 0: there is none
 */
static int outline_put(PdfDoc* d) {
    if (!d->heads.n)
        return 0;
    const int n = obj_new(d);
    Buf b       = {0};
    for (size_t i = 0; i < d->heads.n; i++)
        d->heads.p[i].obj = obj_new(d);
    buf_puts(&b, S("<</Type/Outlines"));
    heads_put(d, n, &b, 0, d->heads.n);
    buf_puts(&b, S(">>"));
    obj_put(d, n, buf_str(&b));
    buf_free(&b);
    return n;
}

/**
 * Write title and date.
 * @param d (PdfDoc*)
 * @return (int)
 */
static int info_put(PdfDoc* d) {
    const int n = obj_new(d);
    Buf b       = {0};
    buf_puts(&b, S("<<"));
    if (d->info.title.n) {
        buf_puts(&b, S("/Title"));
        obj_text(&b, d->info.title);
    }
    if (d->info.created > 0) {
        const time_t t = (time_t)(d->info.created / 1000);
        struct tm tm;
        if (gmtime_r(&t, &tm))
            buf_printf(&b, "/CreationDate(D:%04d%02d%02d%02d%02d%02dZ)", tm.tm_year + 1900,
                       tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    }
    buf_puts(&b, S(">>"));
    obj_put(d, n, buf_str(&b));
    buf_free(&b);
    return n;
}

/**
 * End the last page, write the file and free everything.
 * @param d (PdfDoc*)
 * @param out (Buf*)
 * @return (void)
 */
void pdf_finish(PdfDoc* d, Buf* out) {
    if (!d->pages.n)
        pdf_page(d, 794, 1123);
    page_end(d);
    const int tree = obj_new(d), catalog = obj_new(d);
    Buf b = {0};
    buf_printf(&b, "<</Type/Pages/Count %zu/Kids[", d->pages.n);
    for (size_t i = 0; i < d->pages.n; i++) {
        page_put(d, &d->pages.p[i], tree);
        buf_printf(&b, "%d 0 R ", d->pages.p[i].obj);
    }
    buf_puts(&b, S("]>>"));
    obj_put(d, tree, buf_str(&b));
    for (size_t i = 0; i < d->fonts.n; i++)
        font_put(d, d->fonts.p[i]);
    const int outline = outline_put(d);
    b.n               = 0;
    buf_printf(&b, "<</Type/Catalog/Pages %d 0 R", tree);
    if (outline)
        buf_printf(&b, "/Outlines %d 0 R", outline);
    if (d->info.lang.n) {
        buf_puts(&b, S("/Lang"));
        put_bytes(&b, d->info.lang);
    }
    if (d->info.title.n)
        buf_puts(&b, S("/ViewerPreferences<</DisplayDocTitle true>>"));
    buf_puts(&b, S(">>"));
    obj_put(d, catalog, buf_str(&b));
    buf_free(&b);
    obj_end(d, catalog, info_put(d));
    buf_puts(out, buf_str(&d->file));
    pdf_free(d);
}

/**
 * Free a file that is not wanted any more.
 * @param d (PdfDoc*)
 * @return (void)
 */
void pdf_free(PdfDoc* d) {
    if (!d)
        return;
    if (d->canvas)
        canvas_free(d->canvas);
    for (size_t i = 0; i < d->pages.n; i++) {
        PdfPage* p = &d->pages.p[i];
        vec_free(&p->links);
        vec_free(&p->seen);
        for (int k = 0; k < USED_KINDS; k++)
            buf_free(&p->used[k]);
    }
    for (size_t i = 0; i < d->streams.n; i++)
        stream_free(&d->streams.p[i]);
    for (size_t i = 0; i < d->fonts.n; i++)
        font_free(d->fonts.p[i]);
    buf_free(&d->file);
    buf_free(&d->pack);
    vec_free(&d->objs);
    vec_free(&d->waiting);
    vec_free(&d->waiting_at);
    vec_free(&d->pages);
    vec_free(&d->streams);
    vec_free(&d->fonts);
    vec_free(&d->images);
    vec_free(&d->states);
    vec_free(&d->heads);
    arena_free(&d->a);
    free(d);
}
