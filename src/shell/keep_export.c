#include "export.h"
#include "keep_copy.h"
#include "keep_side.h"
#include "marks.h"
#include "os.h"
#include "window_priv.h"
#include <stdio.h>
#include <time.h>

/**
 * Append a text as a quote.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void put_quote(Str s, Buf* out) {
    buf_puts(out, S("> "));
    Buf line = {0};
    for (size_t i = 0; i <= s.n; i++) {
        if (i < s.n && s.p[i] != '\n') {
            buf_putc(&line, s.p[i]);
            continue;
        }
        line_escape(buf_str(&line), LINE_PARA, out);
        buf_puts(out, i < s.n ? S("\n> ") : S("\n"));
        line.n = 0;
    }
    buf_free(&line);
}

/**
 * Append what is known about a page.
 * @param x (const Keep*)
 * @param texts (bool) with its copy
 * @param out (Buf*)
 * @return (void)
 */
static void put_known(const Keep* x, bool texts, Buf* out) {
    KeepCopy c;
    if (x->when > 0) {
        char day[16];
        struct tm tm = {0};
        os_local_time((time_t)(x->when / 1000), &tm);
        strftime(day, sizeof day, "%Y-%m-%d", &tm);
        buf_printf(out, "%s\n\n", day);
    }
    if (*x->note) {
        line_escape(str_c(x->note), LINE_PARA, out);
        buf_puts(out, S("\n\n"));
    }
    for (size_t i = 0; i < x->highs.n; i++) {
        put_quote(str_c(x->highs.p[i].text), out);
        buf_puts(out, S("\n"));
        if (*x->highs.p[i].note) {
            line_escape(str_c(x->highs.p[i].note), LINE_PARA, out);
            buf_puts(out, S("\n\n"));
        }
    }
    if (!texts || !x->copied || !keep_copy_read(keeps_all(), x, &c))
        return;
    buf_puts(out, S("---\n\n"));
    buf_puts(out, c.text);
    buf_puts(out, S("\n\n"));
    keep_copy_free(&c);
}

/**
 * Write what a search finds, or everything, as Markdown.
 * @param typed (Str) empty: all, in the order of the bookmarks
 * @param texts (bool)
 * @param out (Buf*)
 * @param n (int*) gets the number of pages
 * @return (void)
 */
void keeps_markdown(Str typed, bool texts, Buf* out, int* n) {
    KeepHits hits = {0};
    if (str_trim(typed).n)
        keeps_search(typed, SIZE_MAX, 0, &hits);
    else
        for (int i = 0; i < (int)app.prof.marks.n; i++) {
            const Str url = str_c(app.prof.marks.p[i].url);
            Keep* x       = keeps_find(keeps_all(), url);
            if (url.n && !keep_shut(x))
                vec_push(&hits, ((KeepHit){.mark = i, .keep = x}));
        }
    *n = (int)hits.n;
    for (size_t i = 0; i < hits.n; i++) {
        const Bookmark* m = &app.prof.marks.p[hits.p[i].mark];
        buf_puts(out, S("## "));
        line_escape(str_c(m->title), LINE_HEAD, out);
        buf_puts(out, S("\n\n"));
        address_markdown(str_c(m->url), out);
        buf_puts(out, S("\n\n"));
        if (hits.p[i].keep)
            put_known(hits.p[i].keep, texts, out);
    }
    keep_hits_free(&hits);
}

/**
 * Ask what is to be written and where to, and write it.
 * @param w (Win*)
 * @param typed (Str) the search on show; empty: everything
 * @return (void)
 */
void keeps_save_as(Win* w, Str typed) {
    enum { FILE_HTML = 1, FILE_NOTES, FILE_TEXTS };

    char* query            = str_dupz(typed);
    const MenuItem items[] = {
        {"Bookmarks File for Other Browsers\xE2\x80\xA6", FILE_HTML, false, false},
        {"Markdown With Notes and Highlights\xE2\x80\xA6", FILE_NOTES, false, false},
        {"Markdown With the Text of Copies\xE2\x80\xA6", FILE_TEXTS, false, false}};
    const int what = plat_menu(w, w->mx, w->my, items, ARRAY_LEN(items));
    Buf path = {0}, text = {0}, note = {0};
    int n = 0;
    if (what == FILE_HTML)
        marks_save_as(w);
    else if (what && plat_save_panel(w, "Bookmarks.md", &path)) {
        buf_putc(&path, 0);
        keeps_markdown(str_c(query), what == FILE_TEXTS, &text, &n);
        if (file_save(path.p, buf_str(&text)))
            buf_printf(&note,
                       trn((u64)n, "%d page saved as Markdown", "%d pages saved as Markdown"), n);
        else
            buf_puts(&note, tr_text(S("The file could not be saved")));
        buf_putc(&note, 0);
        win_toast(w, note.p, 0);
    }
    buf_free(&path);
    buf_free(&text);
    buf_free(&note);
    free(query);
}
