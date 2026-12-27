#include "cosmetic.h"
#include "window_priv.h"
#include "os.h"
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>

enum { LISTS_MAX = 64, SHEETS_MAX = 24 };

#define LIST_BYTES_MAX (32u << 20)

typedef struct SiteSheet {
    u64 key;
    Sheet* sheet;
} SiteSheet;

typedef VEC(FilterList) Files;

static struct {
    u64 seen;
    Files all;
    Filters* rules;
} g_read;

static struct {
    bool loaded, reading;
    pthread_t reader;
    char* page_url;
    FilterPage page;
    Sheet* common;
    VEC(SiteSheet) sites;
    int next_site;
} g_lists;

/**
 * Write the path of a file in the folder of lists.
 * @param out (char[PATH_MAX])
 * @param file (const char*) "" for the folder
 * @return (bool) false when the profile is not on disk
 */
bool lists_path(char out[PATH_MAX], const char* file) {
    const char* dir = app_home()->prof.dir;
    return dir && snprintf(out, PATH_MAX, "%s/filters%s%s", dir, *file ? "/" : "", file) < PATH_MAX;
}

/**
 * Free what was made from the rules, but not the list of files.
 * @return (void)
 */
static void rules_drop(void) {
    filters_free(g_read.rules);
    g_read.rules = NULL;
    sheet_unref(g_lists.common);
    g_lists.common = NULL;
    for (size_t i = 0; i < g_lists.sites.n; i++)
        sheet_unref(g_lists.sites.p[i].sheet);
    vec_free(&g_lists.sites);
    g_lists.next_site = 0;
    set_z(&g_lists.page_url, S(""));
    g_lists.page = (FilterPage){0};
}

/**
 * Free a list of files.
 * @param v (Files*)
 * @return (void)
 */
static void files_free(Files* v) {
    for (size_t i = 0; i < v->n; i++) {
        free(v->p[i].file);
        free(v->p[i].title);
    }
    vec_free(v);
}

/**
 * Forget the lists. The files stay.
 * @return (void)
 */
static void files_drop(void) {
    rules_drop();
    files_free(&g_read.all);
    g_lists.loaded = false;
}

/**
 * Order lists by file name, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_file(const void* a, const void* b) {
    return strcasecmp(((const FilterList*)a)->file, ((const FilterList*)b)->file);
}

/**
 * List the text files in the folder, sorted by name; all of them on.
 * @param out (Files*) empty
 * @return (u64) another number when a file has changed
 */
static u64 files_find(Files* out) {
    char path[PATH_MAX];
    u64 seen = 0;
    OsDir* d = lists_path(path, "") ? os_dir_open(path) : NULL;
    if (!d)
        return 0;
    for (const char* name; (name = os_dir_next(d)) && out->n < LISTS_MAX;) {
        OsStat st;
        if (name[0] == '.' || !str_ends(str_c(name), S(".txt")) || !lists_path(path, name) ||
            !os_stat(path, &st) || !st.file)
            continue;
        FilterList l = {.file = str_dupz(str_c(name)),
                        .when = floor(st.mtime / 1000) * 1000,
                        .on   = st.size <= LIST_BYTES_MAX};
        l.too_big    = !l.on;
        vec_push(out, l);
        seen += stable_hash(str_c(l.file)) ^ (u64)(st.mtime * 1000) ^ st.size << 32;
    }
    os_dir_close(d);
    if (out->n)
        qsort(out->p, out->n, sizeof *out->p, by_file);
    return seen;
}

/**
 * Turn off the lists that the file "off" names, one in a line.
 * @return (void)
 */
static void switches_load(void) {
    char path[PATH_MAX];
    Buf b = {0};
    if (lists_path(path, "off") && file_read(path, &b))
        for (size_t i = 0; i < g_read.all.n; i++) {
            Str rest = buf_str(&b), name = str_c(g_read.all.p[i].file);
            while (rest.n) {
                ptrdiff_t e = str_find_ch(rest, '\n');
                size_t n    = e < 0 ? rest.n : (size_t)e;
                if (str_eq(str_sub(rest, 0, n), name))
                    g_read.all.p[i].on = false;
                rest = str_sub(rest, n + 1, rest.n);
            }
        }
    buf_free(&b);
}

/**
 * Return the title that a list gives itself, else its file name.
 * @param text (Str)
 * @param file (const char*)
 * @return (char*) malloc'd
 */
static char* title_of(Str text, const char* file) {
    Str head = str_sub(text, 0, 4096), mark = S("! Title:");
    ptrdiff_t at = str_find(head, mark);
    if (at >= 0) {
        Str t       = str_sub(head, (size_t)at + mark.n, head.n);
        ptrdiff_t e = str_find_ch(t, '\n');
        t           = str_trim(str_sub(t, 0, e < 0 ? t.n : (size_t)e));
        bool clean  = t.n && t.n <= 80;
        for (size_t i = 0; i < t.n; i++)
            clean &= (u8)t.p[i] >= ' ';
        if (clean)
            return str_dupz(t);
    }
    Str name = str_c(file);
    return str_dupz(str_sub(name, 0, name.n - 4));
}

/**
 * Read a list: its title, and its rules when it is on, else only their number.
 * @param l (FilterList*)
 * @return (void)
 */
static void file_load(FilterList* l) {
    char path[PATH_MAX];
    Buf b = {0};
    if (!l->too_big && lists_path(path, l->file))
        file_read(path, &b);
    l->title            = title_of(buf_str(&b), l->file);
    Filters* into       = l->on ? g_read.rules : filters_new();
    const ListSource* s = lists_source_of(str_c(l->file));
    filters_trust(into, s && s->trusted);
    filters_refuse(into, s && s->group == LIST_COOKIES);
    l->rules = filters_add(into, buf_str(&b));
    if (!l->on)
        filters_free(into);
    buf_free(&b);
}

/**
 * Thread: read the lists that are on, into g_read.
 * @param unused (void*)
 * @return (void*) NULL
 */
static void* lists_read(void* unused) {
    (void)unused;
    g_read.seen  = files_find(&g_read.all);
    g_read.rules = filters_new();
    filters_add(g_read.rules, str_c(block_boxes));
    filters_add(g_read.rules, str_c(block_players));
    switches_load();
    for (size_t i = 0; i < g_read.all.n; i++)
        if (g_read.all.p[i].on)
            file_load(&g_read.all.p[i]);
    filters_build(g_read.rules);
    return NULL;
}

/**
 * Begin to read the lists, because a page will soon ask.
 * @return (void)
 */
void lists_expect(void) {
    if (g_lists.loaded || g_lists.reading)
        return;
    files_drop();
    g_lists.reading = !pthread_create(&g_lists.reader, NULL, lists_read, NULL);
}

/**
 * Read the lists unless that has been done.
 * @return (void)
 */
static void need(void) {
    if (g_lists.loaded)
        return;
    if (g_lists.reading)
        pthread_join(g_lists.reader, NULL);
    else {
        files_drop();
        lists_read(NULL);
    }
    g_lists.reading = false;
    g_lists.loaded  = true;
}

/**
 * Return the lists of the profile, having read them again if a file has changed.
 * @param n (int*)
 * @return (const FilterList*) borrowed until the next call of a lists_ function
 */
const FilterList* lists_all(int* n) {
    Files now = {0};
    need();
    g_lists.loaded = files_find(&now) == g_read.seen;
    files_free(&now);
    need();
    for (size_t i = 0; i < g_read.all.n; i++)
        if (!g_read.all.p[i].title)
            file_load(&g_read.all.p[i]);
    *n = (int)g_read.all.n;
    return g_read.all.p;
}

/**
 * Turn a list on or off, and remember it.
 * @param file (Str) name of its file
 * @param on (bool)
 * @return (void)
 */
void lists_switch(Str file, bool on) {
    need();
    Buf b = {0};
    char path[PATH_MAX];
    for (size_t i = 0; i < g_read.all.n; i++) {
        FilterList* l = &g_read.all.p[i];
        if (str_eq(str_c(l->file), file))
            l->on = on;
        if (!l->on && !l->too_big)
            buf_printf(&b, "%s\n", l->file);
    }
    if (lists_path(path, "off"))
        file_write(path, buf_str(&b));
    buf_free(&b);
    files_drop();
    block_rules_changed();
}

/**
 * Tell whether a list is not switched off; one that is not there yet is not.
 * @param file (Str)
 * @return (bool)
 */
bool lists_is_on(Str file) {
    need();
    for (size_t i = 0; i < g_read.all.n; i++)
        if (str_eq(str_c(g_read.all.p[i].file), file))
            return g_read.all.p[i].on;
    return true;
}

/**
 * Return what the rules need to know about a page; the last one asked about is kept.
 * @param url (Str)
 * @return (const FilterPage*)
 */
static const FilterPage* page_at(Str url) {
    if (!g_lists.page_url || !str_eq(str_c(g_lists.page_url), url)) {
        set_z(&g_lists.page_url, url);
        filters_page(g_read.rules, url, &g_lists.page);
    }
    return &g_lists.page;
}

/**
 * Ask the lists about a request of a page.
 * @param page (Str) address of the top page
 * @param url (Str)
 * @param dest (Str)
 * @return (int) 1 refuse, -1 an exception lets it pass, 0 no rule knows it
 */
int lists_ask(Str page, Str url, Str dest) {
    need();
    FilterAnswer a = filters_ask(g_read.rules, page_at(page), url, dest);
    return a == FILTER_BLOCK ? 1 : a == FILTER_ALLOW ? -1 : 0;
}

/**
 * Return the name of what stands in for a file that the lists refuse.
 * @param page (Str)
 * @param url (Str)
 * @param dest (Str)
 * @return (Str) borrowed from the rules, empty when nothing does
 */
Str lists_standin(Str page, Str url, Str dest) {
    need();
    return filters_redirect(g_read.rules, page_at(page), url, dest);
}

/**
 * Write an address without the parameters that the lists take away.
 * @param page (Str)
 * @param url (Str)
 * @param dest (Str)
 * @param out (Buf*) empty
 * @return (bool) false when it stays as it is
 */
bool lists_params(Str page, Str url, Str dest, Buf* out) {
    need();
    return filters_params(g_read.rules, page_at(page), url, dest, out);
}

/**
 * Report the policies that the lists add to a document.
 * @param page (Str)
 * @param url (Str)
 * @param dest (Str)
 * @param each (void (*)(void* ud, bool csp, Str value))
 * @param ud (void*)
 * @return (void)
 */
void lists_policies(Str page, Str url, Str dest, void (*each)(void* ud, bool csp, Str value),
                    void* ud) {
    need();
    filters_policies(g_read.rules, page_at(page), url, dest, each, ud);
}

/**
 * Report what the lists change in the body of an answer.
 * @param page (Str)
 * @param url (Str)
 * @param dest (Str)
 * @param each (void (*)(void* ud, bool cut, Str value))
 * @param ud (void*)
 * @return (void)
 */
void lists_edits(Str page, Str url, Str dest, void (*each)(void* ud, bool cut, Str value),
                 void* ud) {
    need();
    filters_edits(g_read.rules, page_at(page), url, dest, each, ud);
}

/**
 * Report the rules of a kind about the elements of a page.
 * @param page (Str)
 * @param kind (HideKind)
 * @param each (void (*)(void* ud, Str text)) must not ask the lists
 * @param ud (void*)
 * @return (void)
 */
void lists_each(Str page, HideKind kind, void (*each)(void* ud, Str text), void* ud) {
    need();
    filters_hide(g_read.rules, page_at(page), kind, each, ud);
}

typedef struct Selectors {
    Buf text;
    bool check;
} Selectors;

/**
 * Append a selector to a list in a style sheet.
 * @param ud (void*) Selectors
 * @param s (Str)
 * @return (void)
 */
static void selector_put(void* ud, Str s) {
    Selectors* l = ud;
    Selector* x  = l->check ? selector_parse(s, false, false) : NULL;
    if (l->check && !x)
        return;
    selector_free(x);
    if (l->text.n)
        buf_putc(&l->text, ',');
    buf_puts(&l->text, s);
}

/**
 * Append a style rule to a sheet.
 * @param ud (void*) Buf
 * @param s (Str)
 * @return (void)
 */
static void style_put(void* ud, Str s) { buf_puts(ud, s); }

/**
 * Make a sheet that hides what the rules name. One selector that the engine does not understand
 * voids the rule, so then they are tried one by one; the public lists need no such second round.
 * @param p (const FilterPage*) NULL: what every site hides
 * @return (Sheet*) or NULL when there is nothing to hide
 */
static Sheet* sheet_make(const FilterPage* p) {
    Buf styles = {0};
    Sheet* out = NULL;
    if (p)
        filters_hide(g_read.rules, p, HIDE_STYLE, style_put, &styles);
    Sheet* own      = sheet_parse(buf_str(&styles), S(""), ORIGIN_USER);
    const int extra = sheet_nrules(own);
    for (int check = 0; check < 2 && !out; check++) {
        Selectors l = {.check = check != 0};
        if (!p)
            filters_hide(g_read.rules, NULL, HIDE_PLAIN, selector_put, &l);
        if (p)
            filters_hide(g_read.rules, p, HIDE_PLAIN, selector_put, &l);
        if (!l.text.n)
            break;
        buf_puts(&l.text, S("{display:none!important}"));
        buf_puts(&l.text, buf_str(&styles));
        out = sheet_parse(buf_str(&l.text), S(""), ORIGIN_USER);
        buf_free(&l.text);
        if (sheet_nrules(out) <= extra) {
            sheet_unref(out);
            out = NULL;
        }
    }
    buf_free(&styles);
    if (!out && extra)
        return own;
    sheet_unref(own);
    return out;
}

/**
 * Return the sheet with the selectors that hold on every site, made when it is first needed.
 * @param page (Str)
 * @return (Sheet*) borrowed; NULL when the page is an exception
 */
Sheet* lists_common_sheet(Str page) {
    need();
    if (page_at(page)->hide_no_generic)
        return NULL;
    if (!g_lists.common)
        g_lists.common = sheet_make(NULL);
    return g_lists.common;
}

/**
 * Return the sheet with what else is to be hidden on a page.
 * @param page (Str)
 * @return (Sheet*) borrowed; NULL when there is nothing
 */
Sheet* lists_site_sheet(Str page) {
    need();
    const FilterPage* p = page_at(page);
    u64 key = str_hash(url_host_of(page)) * 4 + p->hide_nothing * 2u + p->hide_no_generic;
    for (size_t i = 0; i < g_lists.sites.n; i++)
        if (g_lists.sites.p[i].key == key)
            return g_lists.sites.p[i].sheet;
    SiteSheet s = {key, sheet_make(p)};
    if (g_lists.sites.n < SHEETS_MAX)
        vec_push(&g_lists.sites, s);
    else {
        SiteSheet* old = &g_lists.sites.p[g_lists.next_site++ % SHEETS_MAX];
        sheet_unref(old->sheet);
        *old = s;
    }
    return s.sheet;
}

/**
 * Put a list that came from the network in place of the old one.
 * @param file (const char*)
 * @param text (Str)
 * @return (bool) false when it is not a filter list or cannot be written
 */
bool lists_accept(const char* file, Str text) {
    char part[PATH_MAX], path[PATH_MAX], dir[PATH_MAX];
    if (!lists_plausible(lists_source_of(str_c(file)), text) || !lists_path(path, file) ||
        !lists_path(dir, "") || !lists_path(part, "update.part"))
        return false;
    if (g_lists.reading)
        need();
    os_make_dir(dir);
    if (!file_write(part, text) || !os_rename(part, path)) {
        os_remove(part);
        return false;
    }
    g_lists.loaded = false;
    return true;
}

/**
 * Save the rules that the user has written himself, and use them from now on.
 * @param rules (Str) empty: there are none any more
 * @return (bool) false when they cannot be written; those before stay
 */
bool lists_write_own(Str rules) {
    char path[PATH_MAX], dir[PATH_MAX];
    if (!lists_path(dir, "") || !lists_path(path, OWN_RULES))
        return false;
    need();
    if (rules.n ? !os_make_dir(dir) || !file_write(path, rules)
                : os_exists(path) && !os_remove(path))
        return false;
    files_drop();
    block_rules_changed();
    return true;
}

/**
 * Show the lists again in every tab that has the settings open.
 * @return (void)
 */
void settings_reload(void) {
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++) {
            Tab* t = app.wins.p[i]->tabs.p[k];
            if (t->page && str_starts(str_c(t->url), S("about:settings")))
                PG(page_reload(t->page, false));
        }
}

/**
 * Show the folder of the lists in the Finder.
 * @return (void)
 */
void lists_reveal(void) {
    char path[PATH_MAX];
    if (lists_path(path, "") && os_make_dir(path))
        plat_reveal(path);
}

/**
 * Stop an update and forget the lists, before the profile is closed.
 * @return (void)
 */
void lists_free(void) {
    lists_stop();
    if (g_lists.reading)
        need();
    files_drop();
    free(g_lists.page_url);
    memset(&g_lists, 0, sizeof g_lists);
}
