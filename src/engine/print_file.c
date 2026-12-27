#include "pdf.h"
#include "pdf_view.h"
#include "print.h"

#define PAPER_DOTS (300 / 96.f)

/**
 * Work out the sheets for the paper that is chosen.
 * @param pr (struct Print*)
 * @return (void)
 */
void print_file_lay(struct Print* pr) {
    const PdfView* o = pr->v->pdf;
    const f32 less = MIN(pr->set.w, pr->set.h), more = MAX(pr->set.w, pr->set.h);
    print_sheets_free(pr);
    for (int i = 0; i < pdf_view_sheets(pr->v); i++) {
        f32 w, h;
        pdf_page_box(o, i, 1, &w, &h);
        const bool wide = w > h;
        vec_push(&pr->sheets, ((PrintSheet){.w = wide ? more : less, .h = wide ? less : more}));
    }
    pr->laid = true;
}

/**
 * Paint a sheet.
 * @param pr (struct Print*)
 * @param i (int)
 * @param c (Canvas*) in CSS pixels of the paper
 * @param density (f32) pixels for one of them
 * @return (void)
 */
void print_file_paint(struct Print* pr, int i, Canvas* c, f32 density) {
    const PrintSheet* s = &pr->sheets.p[i];
    pdf_view_print(pr->v, i, c, (Rect){0, 0, s->w, s->h}, density);
}

/**
 * Append sheets as a PDF file.
 * @param pr (struct Print*)
 * @param wanted (const bool*) for each sheet, NULL: all
 * @param out (Buf*)
 * @return (bool) false when none is wanted
 */
bool print_file_pdf(struct Print* pr, const bool* wanted, Buf* out) {
    const PdfInfo info = {.title = page_title(pr->v->p), .created = wall_ms()};
    PdfDoc* d          = NULL;
    for (int i = 0; i < (int)pr->sheets.n; i++) {
        if (wanted && !wanted[i])
            continue;
        d = d ? d : pdf_new(&info);
        print_file_paint(pr, i, pdf_page(d, pr->sheets.p[i].w, pr->sheets.p[i].h), PAPER_DOTS);
    }
    if (d)
        pdf_finish(d, out);
    return d != NULL;
}
