#include "pdf.h"
#include "pdf_view.h"
#include "print.h"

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
