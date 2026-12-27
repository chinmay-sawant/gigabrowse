#include "export_ui.h"
#include "net.h"
#include "os.h"
#include <math.h>
#include <stdio.h>
#include <time.h>

#define WAIT_MS 60000.0
#define STEP_MS 5.0

enum { MESSAGE_MOST = 100 << 20, HEAD_LOOK = 64 << 10, URL_ROUND = 16 };

typedef struct Taking {
    ExportJob job;
    ExportWhat what;
    u32 ticket;
    int tab;
    Page* page;
    u32 doc;
    u32 from;
    char *path, *url, *title;
    bool here;
    Export got;
    Arena mem;
    size_t at;
    Buf out;
    f64 t0;
} Taking;

static Taking* taking;

/**
 * Append an address that was between marks, as copying a link gives it. Kinds that could run
 * something are left out, whoever wrote them.
 * @param url (Str)
 * @param from (Str) address of the page
 * @param out (Buf*)
 * @return (void)
 */
static void put_address(Str url, Str from, Buf* out) {
    static const char* const kinds[] = {"https://", "http://", "mailto:", "tel:", "ftp://"};
    Buf b                            = {0};
    address_tidy(url, &b);
    const Str tidy = buf_str(&b);
    bool fits      = str_starts(tidy, S("file:///")) && str_starts(from, S("file:///"));
    for (size_t i = 0; i < ARRAY_LEN(kinds); i++)
        fits = fits || str_starts(tidy, str_c(kinds[i]));
    if (fits)
        address_markdown(tidy, out);
    buf_free(&b);
}

/**
 * Append text without control characters.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void put_clean(Str s, Buf* out) {
    size_t from = 0;
    for (size_t i = 0; i < s.n; i++)
        if (((u8)s.p[i] < ' ' && s.p[i] != '\n' && s.p[i] != '\t') || s.p[i] == 0x7F) {
            buf_puts(out, str_sub(s, from, i));
            from = i + 1;
        }
    buf_puts(out, str_sub(s, from, s.n));
}

/**
 * Bring Markdown with marked addresses into the form that others get.
 * @param text (Str)
 * @param at (size_t*) where to go on
 * @param from (Str) address of the page
 * @param budget (f64) ms
 * @param out (Buf*)
 * @return (bool) false: there is more to do
 */
bool export_finish(Str text, size_t* at, Str from, f64 budget, Buf* out) {
    const f64 end = now_ms() + budget;
    for (int round = 1; *at < text.n; round++) {
        const char* p     = memchr(text.p + *at, URL_BEGINS, text.n - *at);
        const size_t mark = p ? (size_t)(p - text.p) : text.n;
        put_clean(str_sub(text, *at, mark), out);
        *at = mark;
        if (!p)
            break;
        const char* q     = memchr(p, URL_ENDS, text.n - mark);
        const size_t last = q ? (size_t)(q - text.p) : text.n;
        put_address(str_sub(text, mark + 1, last), from, out);
        *at = MIN(last + 1, text.n);
        if (round % URL_ROUND == 0 && now_ms() > end)
            break;
    }
    return *at >= text.n;
}

/**
 * Write what stands above a page in a file: its title unless the page has one itself, who wrote
 * it, its address and the day.
 * @param e (const Export*)
 * @param title (Str) of the page
 * @param url (Str)
 * @param out (Buf*)
 * @return (void)
 */
void export_head(const Export* e, Str title, Str url, Buf* out) {
    const Str look = str_sub(e->text, 0, HEAD_LOOK);
    const bool has = !e->article && (str_starts(look, S("# ")) || str_find(look, S("\n# ")) >= 0);
    title          = e->article && e->title.n ? e->title : title;
    if (!has && str_trim(title).n) {
        buf_puts(out, S("# "));
        line_escape(title, LINE_HEAD, out);
        buf_puts(out, S("\n\n"));
    }
    if (e->byline.n || e->date.n) {
        line_escape(e->byline.n ? e->byline : e->date, LINE_PARA, out);
        if (e->byline.n && e->date.n) {
            buf_puts(out, S(" \xC2\xB7 "));
            line_escape(e->date, LINE_PARA, out);
        }
        buf_puts(out, S("\n\n"));
    }
    char day[16];
    struct tm tm = {0};
    os_local_time((time_t)(wall_ms() / 1000), &tm);
    strftime(day, sizeof day, "%Y-%m-%d", &tm);
    buf_putc(out, '<');
    put_address(url, url, out);
    buf_puts(out, S(">\\\n"));
    buf_printf(out, tr("Saved on %s"), day);
    buf_puts(out, S("\n\n"));
}

/**
 * Write a page as it is saved, at once.
 * @param p (Page*) not far
 * @param out (Buf*)
 * @return (bool) it is the article of the page, not all of it
 */
bool export_dump(Page* p, Buf* out) {
    Export e;
    Buf title   = {0};
    size_t at   = 0;
    Document* d = page_document(p);
    export_make(p, EXPORT_PAGE, &e);
    for (Node* n = d ? doc_head(d) ? &doc_head(d)->n : NULL : NULL; n && !title.n;
         n       = node_next(n, NULL))
        if (el_is(n, T_title))
            node_text_content(n, &title);
    const Str url = page_url(p)->href;
    export_head(&e, buf_str(&title), url, out);
    export_finish(e.text, &at, url, INFINITY, out);
    const bool article = e.article;
    buf_free(&title);
    export_free(&e);
    return article;
}

/**
 * Tell whether there is a page of the web in a tab that can be taken along.
 * @param t (const Tab*) or NULL
 * @return (bool)
 */
bool export_can(const Tab* t) {
    return t && t->page && !t->failed && !t->print && is_web_url(str_c(t->url)) &&
           !page_pdf(t->page, NULL);
}

/**
 * Tell what a job reads.
 * @param job (ExportJob)
 * @return (ExportWhat)
 */
static ExportWhat reads(ExportJob job) {
    return job == EXPORT_COPY_TEXT                              ? EXPORT_SELECTION
           : job == EXPORT_COPY_PAGE || job == EXPORT_SAVE_PAGE ? EXPORT_PAGE
                                                                : EXPORT_TABLE;
}

/**
 * Tell whether a job ends in a file.
 * @param job (ExportJob)
 * @return (bool)
 */
static bool saves(ExportJob job) {
    return job == EXPORT_SAVE_PAGE || job == EXPORT_SAVE_CSV || job == EXPORT_SAVE_JSON;
}

/**
 * Forget what was being taken along.
 * @return (void)
 */
void export_end(void) {
    Taking* k = taking;
    taking    = NULL;
    if (!k)
        return;
    export_free(&k->got);
    arena_free(&k->mem);
    buf_free(&k->out);
    free(k->path);
    free(k->url);
    free(k->title);
    free(k);
}

/**
 * Ask for the file. The name proposed is the title of the page, without what would make a path or
 * a hidden file of it.
 * @param w (Win*)
 * @param t (const Tab*)
 * @param ext (const char*)
 * @return (char*) malloc'd, or NULL when the user wants none
 */
static char* ask_file(Win* w, const Tab* t, const char* ext) {
    Buf title = {0}, name = {0}, path = {0};
    MdLine l = {0};
    line_text(&l, PIECE_TEXT, str_c(t->title ? t->title : ""), 0, 0);
    line_plain(&l, &title);
    line_free(&l);
    for (size_t i = 0; i < title.n; i++)
        if (title.p[i] == '\\')
            title.p[i] = '-';
    Str s = str_cut(buf_str(&title), 110);
    while (s.n && (s.p[0] == '.' || s.p[0] == ' '))
        s = str_sub(s, 1, s.n);
    win_file_name(s, ext, &name);
    char* got = plat_save_panel(w, name.p, &path) ? str_dupz(buf_str(&path)) : NULL;
    buf_free(&title);
    buf_free(&name);
    buf_free(&path);
    return got;
}

/**
 * Begin to take something along.
 * @param w (Win*)
 * @param job (ExportJob)
 * @return (void)
 */
void export_run(Win* w, ExportJob job) {
    static u32 last;
    Tab* t = win_tab(w);
    if (app.in_page || !export_can(t))
        return;
    const int id = t->id;
    char* path   = saves(job) ? ask_file(w, t,
                                       job == EXPORT_SAVE_PAGE  ? ".md"
                                         : job == EXPORT_SAVE_CSV ? ".csv"
                                                                  : ".json")
                              : NULL;
    t            = tab_with_id(id);
    if ((saves(job) && !path) || !export_can(t)) {
        free(path);
        return;
    }
    ExportWhat what = reads(job);
    Page* p         = what == EXPORT_PAGE ? tab_web_page(t) : t->page;
    what            = what == EXPORT_PAGE && t->reader ? EXPORT_ARTICLE : what;
    Page* asked     = what == EXPORT_SELECTION || what == EXPORT_TABLE ? page_with_keys(p) : p;
    export_end();
    taking  = xcalloc(1, sizeof *taking);
    *taking = (Taking){.job    = job,
                       .what   = what,
                       .ticket = ++last,
                       .tab    = id,
                       .page   = p,
                       .doc    = page_document_id(p),
                       .from   = page_serial(asked),
                       .path   = path,
                       .url    = str_dupz(str_c(t->url)),
                       .title  = str_dupz(str_c(t->title ? t->title : "")),
                       .t0     = now_ms()};
    if (page_is_far(p)) {
        Buf ask = {0};
        export_ask(last, what, &ask);
        page_host_call(asked, HOST_EXPORT, buf_str(&ask), false, NULL);
        buf_free(&ask);
    } else {
        PG(export_make(p, what, &taking->got));
        taking->here = true;
    }
    plat_wake();
}

/**
 * Take what a renderer says, if it was asked. Of what it says only the form is known so far.
 * @param ud (void*) Tab
 * @param from (Page*) whose renderer says it
 * @param what (HostTopic)
 * @param bytes (Str)
 * @param out (Buf*) not used
 * @return (void)
 */
void export_told(void* ud, Page* from, HostTopic what, Str bytes, Buf* out) {
    UNUSED(out);
    const Tab* t = ud;
    if (what != HOST_EXPORT || !taking || taking->here || taking->tab != t->id ||
        page_serial(from) != taking->from || bytes.n > MESSAGE_MOST)
        return;
    Export got = {0};
    Pack in    = {.in = bytes, .mem = &taking->mem};
    export_pack(&in, &got);
    if (in.bad || got.ticket != taking->ticket || got.what != taking->what ||
        got.text.n > EXPORT_TEXT_MOST) {
        export_free(&got);
        return;
    }
    taking->got  = got;
    taking->here = true;
    plat_wake();
}

/**
 * Write what is to be copied or saved, a while at a time.
 * @param k (Taking*)
 * @param html (Buf*) gets the other form of a table that is copied
 * @return (int) 1: done, 0: there is more to do, -1: it is too long
 */
static int make_text(Taking* k, Buf* html) {
    const Grid* g = &k->got.grid;
    if (k->job == EXPORT_SAVE_CSV)
        return grid_put_csv(g, &k->out) ? 1 : -1;
    if (k->job == EXPORT_SAVE_JSON)
        return grid_put_json(g, &k->out) ? 1 : -1;
    if (k->job == EXPORT_COPY_TABLE) {
        grid_put_tabs(g, &k->out);
        grid_put_html(g, html);
        return 1;
    }
    if (!k->at && k->job == EXPORT_SAVE_PAGE)
        export_head(&k->got, str_c(k->title), str_c(k->url), &k->out);
    else if (!k->at && k->got.article && k->got.title.n) {
        buf_puts(&k->out, S("# "));
        line_escape(k->got.title, LINE_HEAD, &k->out);
        buf_puts(&k->out, S("\n\n"));
    }
    return export_finish(k->got.text, &k->at, str_c(k->url), STEP_MS, &k->out);
}

/**
 * Say what was copied or saved, and of a table how much of it.
 * @param w (Win*)
 * @param k (const Taking*)
 * @return (void)
 */
static void say(Win* w, const Taking* k) {
    const Grid* g  = &k->got.grid;
    const int rows = (int)(g->heads < g->rows ? g->rows - g->heads : g->rows);
    const int all  = (int)MAX(g->total, g->heads) - (int)(g->heads < g->rows ? g->heads : 0);
    char text[300];
    if (reads(k->job) != EXPORT_TABLE) {
        win_toast(w,
                  k->job == EXPORT_COPY_TEXT ? "Selection copied as Markdown"
                  : k->job == EXPORT_COPY_PAGE
                      ? (k->got.article ? "Article copied as Markdown, without the rest of the page"
                                        : "Whole page copied as Markdown")
                      : (k->got.article ? "Article saved as Markdown, without the rest of the page"
                                        : "Whole page saved as Markdown"),
                  0);
        return;
    }
    if (g->total)
        snprintf(text, sizeof text,
                 saves(k->job) ? tr("Saved %d of %d rows: the page has not loaded the others")
                               : tr("Copied %d of %d rows: the page has not loaded the others"),
                 rows, MAX(all, rows));
    else if (g->much)
        snprintf(text, sizeof text,
                 saves(k->job) ? tr("The table is very large. Only its first %d rows were saved")
                               : tr("The table is very large. Only its first %d rows were copied"),
                 rows);
    else
        snprintf(text, sizeof text,
                 saves(k->job)
                     ? trn((u64)rows, "Table with %d row saved", "Table with %d rows saved")
                     : trn((u64)rows, "Table with %d row copied", "Table with %d rows copied"),
                 rows);
    win_toast(w, text, 0);
}

/**
 * Hand over what is ready, or say why there is nothing.
 * @param w (Win*)
 * @param k (Taking*)
 * @return (bool) false: it goes on
 */
static bool deliver(Win* w, Taking* k) {
    if (k->got.state != EXPORT_DONE) {
        const ExportWhat what = reads(k->job);
        win_toast(w,
                  k->got.state == EXPORT_MUCH ? "This is too long to be taken along at once"
                  : what == EXPORT_SELECTION  ? "No text is selected"
                  : what == EXPORT_TABLE      ? "There is nothing in this table"
                                              : "There is no text on this page",
                  0);
        return true;
    }
    Buf html       = {0};
    const int made = make_text(k, &html);
    bool ok        = true;
    if (!made)
        return false;
    if (made < 0)
        win_toast(w, "This is too long to be taken along at once", 0);
    else if (saves(k->job))
        ok = file_save(k->path, buf_str(&k->out));
    else if (k->job == EXPORT_COPY_TABLE)
        plat_clip_table(buf_str(&k->out), buf_str(&html));
    else
        plat_clip_write(buf_str(&k->out));
    buf_free(&html);
    if (!ok)
        win_toast(w, "The file could not be saved", 0);
    else if (made > 0)
        say(w, k);
    return true;
}

/**
 * Find the window with the tab that something is taken from, and make its App the one at work.
 * @param t (Tab**) set to the tab
 * @return (Win*) or NULL
 */
static Win* window_of(Tab** t) {
    EACH_APP(a) {
        for (size_t i = 0; i < a->wins.n; i++) {
            Win* w = a->wins.p[i];
            for (size_t k = 0; k <= w->tabs.n; k++) {
                *t = k < w->tabs.n ? w->tabs.p[k] : w->peek;
                if (*t && (*t)->id == taking->tab) {
                    app_enter(a);
                    return w;
                }
            }
        }
    }
    return NULL;
}

/**
 * Go on with what is being taken along.
 * @param now (f64)
 * @return (f64) when to come again; INFINITY when nothing is to do
 */
f64 export_pump(f64 now) {
    if (!taking)
        return INFINITY;
    KEEP_APP;
    Tab* t  = NULL;
    Win* w  = window_of(&t);
    Page* p = w && t->page ? reads(taking->job) == EXPORT_PAGE ? tab_web_page(t) : t->page : NULL;
    const bool same = p && p == taking->page && page_document_id(p) == taking->doc;
    if (w && !taking->here && same && now - taking->t0 < WAIT_MS)
        return MIN(now + 1000, taking->t0 + WAIT_MS);
    if (w && !taking->here)
        win_toast(w, "The page has not answered", 0);
    if (w && taking->here && !deliver(w, taking))
        return now;
    export_end();
    return INFINITY;
}
