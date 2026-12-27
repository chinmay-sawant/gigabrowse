#include "far.h"
#include "pdf.h"

enum { PRINT_MS = 30000, SHEETS_MOST = 100000, SMALL = 128, FINE = 2 };

typedef enum { DO_BEGIN, DO_LOADING, DO_LAYOUT, DO_SHEET, DO_PAINT, DO_PDF, DO_END } Do;

/**
 * Ask the renderer for a step of printing.
 * @param p (Page*)
 * @param q (FmCall) without `what`
 * @param out (Buf*) or NULL
 * @return (u32) 0 also when it does not answer
 */
static u32 step(Page* p, FmCall q, Buf* out) {
    FmResult r = {0};
    q.what     = FAR_PRINT;
    return far_call(p, q, &r, out, PRINT_MS) ? r.a : 0;
}

/**
 * Do a step that needs the wishes of the user.
 * @param p (Page*)
 * @param what (Do)
 * @param set (const PrintSetup*)
 * @return (u32)
 */
static u32 with_setup(Page* p, Do what, const PrintSetup* set) {
    Buf b = {0};
    buf_put(&b, set, sizeof *set);
    buf_puts(&b, set->date);
    const u32 r = step(p, (FmCall){.a = what, .text = buf_str(&b)}, NULL);
    buf_free(&b);
    return r;
}

/**
 * page_print_begin of a page that is far.
 * @param p (Page*)
 * @param set (const PrintSetup*)
 * @return (bool)
 */
bool far_print_begin(Page* p, const PrintSetup* set) { return with_setup(p, DO_BEGIN, set); }

/**
 * page_print_loading.
 * @param p (Page*)
 * @return (bool)
 */
bool far_print_loading(Page* p) { return step(p, (FmCall){.a = DO_LOADING}, NULL); }

/**
 * page_print_layout.
 * @param p (Page*)
 * @param set (const PrintSetup*)
 * @return (int)
 */
int far_print_layout(Page* p, const PrintSetup* set) {
    const int n = (int)MIN(with_setup(p, DO_LAYOUT, set), (u32)SHEETS_MOST);
    if (p->far)
        p->far->sheets = n;
    return n;
}

/**
 * page_print_sheet.
 * @param p (Page*)
 * @param i (int)
 * @param w (f32*)
 * @param h (f32*)
 * @return (bool)
 */
bool far_print_sheet(Page* p, int i, f32* w, f32* h) {
    Buf b = {0};
    f32 side[2];
    bool ok = step(p, (FmCall){.a = DO_SHEET, .b = (u32)i}, &b) && b.n == sizeof side;
    if (ok)
        memcpy(side, b.p, sizeof side);
    buf_free(&b);
    ok = ok && side[0] > 0 && side[1] > 0 && side[0] < 1e5f && side[1] < 1e5f;
    if (ok) {
        *w = side[0];
        *h = side[1];
    }
    return ok;
}

/**
 * Paint a sheet, with the frames that have processes of their own.
 * @param p (Page*)
 * @param i (int)
 * @param target (Surface*)
 * @return (int) how many of these there are on it
 */
static int sheet_paint(Page* p, int i, Surface* target) {
    Buf b            = {0};
    int frames       = 0;
    const size_t row = (size_t)target->w * 4, all = row * (size_t)target->h;
    const u32 size = (u32)target->w << 16 | (u32)target->h;
    if (step(p, (FmCall){.a = DO_PAINT, .b = (u32)i, .c = size}, &b) && b.n >= all) {
        for (int y = 0; y < target->h; y++)
            memcpy(target->px + (size_t)y * (size_t)target->stride, b.p + (size_t)y * row, row);
        frames = p->far ? far_frames_still(p->far, str_sub(buf_str(&b), all, b.n), target) : 0;
    }
    buf_free(&b);
    return frames;
}

/**
 * page_print_paint.
 * @param p (Page*)
 * @param i (int)
 * @param target (Surface*)
 * @return (void)
 */
void far_print_paint(Page* p, int i, Surface* target) { sheet_paint(p, i, target); }

/**
 * Write a PDF file whose sheets are pictures: only the browser can put frames of other processes
 * into it.
 * @param p (Page*)
 * @param wanted (const bool*) for each sheet, or NULL
 * @param out (Buf*)
 * @return (bool)
 */
static bool pdf_of_pictures(Page* p, const bool* wanted, Buf* out) {
    const PdfInfo info = {.title = page_title(p), .lang = S(""), .created = wall_ms()};
    PdfDoc* d          = pdf_new(&info);
    bool ok            = true;
    for (int i = 0; ok && p->far && i < p->far->sheets; i++) {
        f32 w, h;
        if (wanted && !wanted[i])
            continue;
        Surface* s = page_print_sheet(p, i, &w, &h)
                         ? surface_new((int)MIN(w * FINE, 8000), (int)MIN(h * FINE, 8000))
                         : NULL;
        ok         = s != NULL;
        if (!s)
            break;
        sheet_paint(p, i, s);
        canvas_draw_image(pdf_page(d, w, h), s, (Rect){0, 0, (f32)s->w, (f32)s->h},
                          (Rect){0, 0, w, h}, true);
        surface_free(s);
    }
    pdf_finish(d, out);
    return ok;
}

/**
 * Tell whether frames of other processes are to be seen on the sheets that are wanted.
 * @param p (Page*)
 * @param wanted (const bool*)
 * @return (bool)
 */
static bool has_frames(Page* p, const bool* wanted) {
    bool any   = false;
    Surface* s = far_has_frames(p) ? surface_new(SMALL, SMALL) : NULL;
    for (int i = 0; s && p->far && !any && i < p->far->sheets; i++)
        any = (!wanted || wanted[i]) && sheet_paint(p, i, s) > 0;
    surface_free(s);
    return any;
}

/**
 * page_print_pdf.
 * @param p (Page*)
 * @param wanted (const bool*) for each sheet, or NULL
 * @param out (Buf*)
 * @return (bool)
 */
bool far_print_pdf(Page* p, const bool* wanted, Buf* out) {
    Buf b = {0};
    if (has_frames(p, wanted))
        return pdf_of_pictures(p, wanted, out);
    for (int i = 0; wanted && p->far && i < p->far->sheets; i++)
        buf_putc(&b, wanted[i] ? '1' : '0');
    const bool ok = step(p, (FmCall){.a = DO_PDF, .text = buf_str(&b)}, out);
    buf_free(&b);
    return ok && out->n;
}

/**
 * page_print_end.
 * @param p (Page*)
 * @return (void)
 */
void far_print_end(Page* p) { step(p, (FmCall){.a = DO_END}, NULL); }

/**
 * Give the picture of a sheet.
 * @param p (Page*)
 * @param q (const FmCall*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool picture(Page* p, const FmCall* q, Buf* out) {
    Surface* s = surface_new((int)(q->c >> 16), (int)(q->c & 0xffff));
    if (!s)
        return false;
    away_begin(NULL);
    page_print_paint(p, (int)q->b, s);
    away_still(s, out);
    surface_free(s);
    return true;
}

/**
 * Do a step of printing for the browser.
 * @param p (Page*)
 * @param q (const FmCall*)
 * @param bytes (Str)
 * @param out (Buf*)
 * @return (u32)
 */
u32 far_print_called(Page* p, const FmCall* q, Str bytes, Buf* out) {
    static Buf date;
    PrintSetup set = {0};
    if ((q->a == DO_BEGIN || q->a == DO_LAYOUT) && bytes.n >= sizeof set) {
        memcpy(&set, bytes.p, sizeof set);
        date.n = 0;
        buf_puts(&date, str_sub(bytes, sizeof set, bytes.n));
        set.date = buf_str(&date);
    }
    switch ((Do)q->a) {
    case DO_BEGIN:
        return page_print_begin(p, &set);
    case DO_LOADING:
        net_poll(p->b->net);
        return page_print_loading(p);
    case DO_LAYOUT:
        return (u32)MAX(page_print_layout(p, &set), 0);
    case DO_SHEET: {
        f32 side[2]   = {0};
        const bool is = page_print_sheet(p, (int)q->b, &side[0], &side[1]);
        buf_put(out, side, sizeof side);
        return is;
    }
    case DO_PAINT:
        return picture(p, q, out);
    case DO_PDF: {
        bool* wanted = bytes.n ? xcalloc(bytes.n, sizeof *wanted) : NULL;
        for (size_t i = 0; i < bytes.n; i++)
            wanted[i] = bytes.p[i] == '1';
        const bool ok = page_print_pdf(p, wanted, out);
        free(wanted);
        return ok;
    }
    case DO_END:
        page_print_end(p);
        break;
    }
    return 0;
}
