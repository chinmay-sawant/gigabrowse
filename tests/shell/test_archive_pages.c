#include "../../src/shell/pages_priv.h"
#include "../../src/shell/shelf.h"
#include "../test.h"
#include "../scratch.h"
#include <math.h>
#include <stdlib.h>
#include <unistd.h>

static Page* page;
static char dir[] = "/tmp/cbarcpXXXXXX";

/**
 * Build one of our own pages (PageHost.build_page).
 * @param ud (void*)
 * @param p (Page*)
 * @param d (Document*)
 * @param url (Str)
 * @param err (Str)
 * @return (bool)
 */
static bool build(void* ud, Page* p, Document* d, Str url, Str err) {
    return pages_build(&app.prof, p, d, url);
}

/**
 * Check the result of a script as text.
 * @param js (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void eval(const char* js, const char* want) {
    Buf b = {0};
    page_eval(page, str_c(js), &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Open a page of ours.
 * @param url (const char*)
 * @return (void)
 */
static void open_page(const char* url) {
    page_navigate(page, str_c(url));
    page_run(page, 3000);
}

/**
 * Click the nth element that a selector finds.
 * @param sel (const char*)
 * @param n (int)
 * @return (void)
 */
static void click(const char* sel, int n) {
    Buf b = {0};
    buf_printf(&b, "void document.querySelectorAll('%s')[%d].click()%c", sel, n, 0);
    eval(b.p, "undefined");
    buf_free(&b);
    page_run(page, 1000);
}

/**
 * Type a text into the search field.
 * @param s (const char*)
 * @return (void)
 */
static void search(const char* s) {
    eval("search.value='';void search.focus()", "undefined");
    KeyInfo k = {.key = str_c("a"), .code = str_c("KeyA")};
    page_key(page, &k, true);
    page_insert_text(page, *s ? str_c(s) : S(" "), false);
    page_key(page, &k, false);
    page_run(page, 1000);
}

/**
 * Press a key and let it go.
 * @param name (const char*)
 * @return (void)
 */
static void press(const char* name) {
    KeyInfo k = {.key = str_c(name), .code = str_c(name)};
    page_key(page, &k, true);
    page_key(page, &k, false);
    page_run(page, 1000);
}

#define TITLES "[...document.querySelectorAll('.row .name')].map(e=>e.textContent).join('|')"
#define HEADS "[...document.querySelectorAll('h2')].map(e=>e.textContent).join('|')"
#define SAID "toast.className.includes('on')?toast.firstChild.textContent:'-'"

/**
 * Close a tab that was never open, some hours ago.
 * @param url (const char*)
 * @param title (const char*)
 * @param space (int)
 * @param hours (f64)
 * @return (void)
 */
static void closed(const char* url, const char* title, int space, f64 hours) {
    time_shift(-hours * HOUR_MS, 0);
    remember_record(&(SessTab){
        .url = str_dupz(str_c(url)), .title = str_dupz(str_c(title)), .space = space, .mate = -1});
    time_shift(0, 0);
}

/**
 * Close a folder with two tabs, one of them in a folder in it.
 * @param name (const char*)
 * @return (void)
 */
static void closed_folder(const char* name) {
    ClosedFolder* f = xcalloc(1, sizeof *f);
    SessWin w       = {0};
    vec_push(&w.folders, (SessFolder){.name = str_dupz(str_c(name))});
    vec_push(&w.folders, (SessFolder){.name = str_dupz(S("Inner <b>")), .up = 1});
    vec_push(&w.tabs, (SessTab){.url    = str_dupz(S("https://oven.example/")),
                                .title  = str_dupz(S("Ovens")),
                                .pinned = true,
                                .folder = 1,
                                .mate   = -1});
    vec_push(&w.tabs, (SessTab){.url    = str_dupz(S("https://flour.example/")),
                                .title  = str_dupz(S("Flour")),
                                .pinned = true,
                                .folder = 2,
                                .mate   = -1});
    vec_push(&f->s, w);
    closed_push(
        (ClosedTab){.url = str_dupz(S("")), .title = str_dupz(str_c(name)), .at = -1, .folder = f});
}

/**
 * Tell whether a file of the profile has a text.
 * @param name (const char*)
 * @param s (const char*)
 * @return (bool)
 */
static bool has(const char* name, const char* s) {
    Buf b    = {0};
    bool yes = profile_read(&app.prof, name, &b) && str_find(buf_str(&b), str_c(s)) >= 0;
    buf_free(&b);
    return yes;
}

/**
 * Check the list by day and by space, folders that unfold, and the search.
 * @return (void)
 */
static void lists(void) {
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Home"))});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Work")), .color = 1});
    closed("https://old.example/", "Old", 1, 24 * 40);
    closed("https://b.example/<i>", "B <script>", 0, 24 * 40);
    closed("https://c.example/", "", 1, 0);
    closed("about:settings", "Settings", 0, 0);
    closed_folder("Kitchen");
    open_page("about:archive");
    eval(TITLES, "Kitchen|c.example|B <script>|Old");
    eval("document.querySelectorAll('script,.row i,.row b').length", "0");
    click(".row .name", 0);
    eval(TITLES, "Kitchen|Ovens|Flour|c.example|B <script>|Old");
    eval("document.querySelectorAll('.part .in')[0].textContent", "Inner <b>");
    closed("https://d.example/", "D", 0, 0);
    archive_refresh(page);
    eval(TITLES, "D|Kitchen|Ovens|Flour|c.example|B <script>|Old");
    click(".row .name", 1);
    eval(TITLES, "D|Kitchen|c.example|B <script>|Old");
    click("#tools .seg button", 0);
    eval(HEADS, "Home|Work");
    eval(TITLES, "D|Kitchen|B <script>|c.example|Old");
    search("flour");
    eval(TITLES, "Kitchen|Flour");
    search("example work");
    eval(TITLES, "");
    eval("list.textContent", "Nothing in the archive matches.");
    search("site:old.example");
    eval(TITLES, "Old");
    eval("found.textContent", "1 foundRemove It");
    search("");
    click("#tools .seg button", 0);
    eval(TITLES, "D|Kitchen|c.example|B <script>|Old");
}

/**
 * Check choosing rows, bringing back, removing, and Undo.
 * @return (void)
 */
static void choosing(void) {
    click(".pick input", 1);
    click(".pick input", 2);
    eval("found.firstChild.textContent", "2 chosen");
    click("[data-do=back-chosen]", 0);
    CHECK(app.shelf.tasks.n == 2 && app.shelf.tasks.p[0].what == TASK_BACK &&
          !app.shelf.tasks.p[0].show);
    eval("found.textContent", "");
    app.shelf.tasks.n = 0;
    click(".row [data-do=back]", 0);
    CHECK(app.shelf.tasks.n == 1 && app.shelf.tasks.p[0].show &&
          app.shelf.tasks.p[0].v[0] == vec_last(&app.closed).id);
    app.shelf.tasks.n = 0;
    click(".pick input", 0);
    click(".pick input", 3);
    click("[data-do=del-chosen]", 0);
    eval(TITLES, "Kitchen|c.example|Old");
    eval(SAID, "Removed 2 entries");
    CHECK(!has("archive", "b.example") && !has("archive", "//d.example"));
    click("#toast button", 0);
    eval(TITLES, "D|Kitchen|c.example|B <script>|Old");
    CHECK(has("archive", "b.example"));
    click(".row .name", 1);
    eval("void document.querySelectorAll('.part .name')[1].focus()", "undefined");
    press("Delete");
    eval(TITLES, "D|Kitchen|Ovens|c.example|B <script>|Old");
    eval(SAID, "Removed \xE2\x80\x9C"
               "Flour\xE2\x80\x9D");
    CHECK(!has("archive", "flour.example"));
    click("#toast button", 0);
    CHECK(has("archive", "flour.example"));
    eval("[...document.querySelectorAll('.row .name')].filter(e=>e.textContent=='Flour').length",
         "1");
    click("[data-do=all]", 1);
    eval("found.firstChild.textContent", "2 chosen");
    click("[data-do=none]", 0);
    click("[data-do=day]", 1);
    eval(SAID, "Removed 2 entries");
    CHECK(!has("archive", "old.example"));
    click("[data-do=everything]", 0);
    eval("list.textContent", "Tabs and folders you close will be listed here.");
    CHECK(!has("archive", "example"));
    click("#toast button", 0);
    CHECK(has("archive", "old.example") && has("archive", "c.example"));
}

/**
 * Check that clearing a time in the history does the same to the archive and to backups, and that
 * Undo brings the tabs back with the pages.
 * @return (void)
 */
static void clearing(void) {
    archive_clear();
    app.shelf.copied = 0;
    closed("https://long.example/", "Long ago", 0, 24 * 3);
    closed("https://now.example/", "Now", 0, .1);
    backup_offer(S("w\t0\t0\t9\t9\t0\nt\thttps://now.example/\tNow\n"), HOUR_MS);
    BackupTimes v = {0};
    backup_times(&v);
    CHECK(v.n == 1);
    profile_visit(&app.prof, S("https://now.example/"), S("Now"), false);
    open_page("about:history");
    click("[data-do=hour]", 0);
    eval(SAID, "Removed 1 page, 1 closed tab and 1 backup");
    v.n = 0;
    backup_times(&v);
    CHECK(!v.n && archive_all()->n == 1 && !has("archive", "now.example"));
    click("#toast button", 0);
    CHECK(archive_all()->n == 2 && has("archive", "now.example") && app.prof.hist.n == 1);
    backup_times(&v);
    CHECK(v.n == 1);
    char name[60];
    snprintf(name, sizeof name, "backups/session-%.0f", v.p[0] / 1000);
    CHECK(has(name, "now.example"));
    open_page("about:history");
    click("[data-do=del]", 0);
    eval(SAID, "Removed \xE2\x80\x9CNow\xE2\x80\x9D and 1 closed tab");
    CHECK(archive_all()->n == 1 && !has("archive", "now.example") && !has(name, "now.example"));
    click("#toast button", 0);
    CHECK(archive_all()->n == 2 && has("archive", "now.example") && has(name, "now.example"));
    vec_free(&v);
    backup_erase();
}

/**
 * Check a long list: rows come while it is scrolled, all of a day can be chosen and removed.
 * @return (void)
 */
static void many(void) {
    archive_clear();
    for (int i = 0; i < 1000; i++) {
        char url[60], title[30];
        snprintf(url, sizeof url, "https://many.example/%d", i);
        snprintf(title, sizeof title, "Row %d", i);
        remember_record(
            &(SessTab){.url = str_dupz(str_c(url)), .title = str_dupz(str_c(title)), .mate = -1});
    }
    f64 t = cpu_ms();
    open_page("about:archive");
    f64 opened = cpu_ms() - t;
    eval("document.querySelectorAll('.row').length", "120");
    t = cpu_ms();
    search("row 77");
    f64 found = cpu_ms() - t;
    eval("document.querySelectorAll('.row').length+' '+found.firstChild.textContent",
         "19 19 found");
    printf("1000 closed tabs: page %.1f ms, search %.1f ms of processor time\n", opened, found);
    search("");
    click("[data-do=all]", 0);
    eval("found.firstChild.textContent", "1,000 chosen");
    click("[data-do=none]", 0);
    click("[data-do=day]", 0);
    eval(SAID, "Removed 1,000 entries");
    CHECK(!archive_all()->n && !has("archive", "many"));
}

/**
 * Check the page of the backups and what its links ask for; an address without our mark does
 * nothing.
 * @return (void)
 */
static void backups(void) {
    char name[60], url[90];
    f64 when = floor(wall_ms() / 1000) * 1000;
    CHECK(profile_write(&app.prof, "backups/nothing", S("x")));
    snprintf(name, sizeof name, "backups/session-%.0f", when / 1000);
    CHECK(profile_write(&app.prof, name,
                        S("backup\t1\nplace\t0\tHome\nplace\t1\tWork\nw\t0\t0\t9\t9\t0\n"
                          "folder\t1\t0\t0\tTrip\nfolder\t1\t0\t0\tHotels\nup\t1\n"
                          "t\thttps://a.example/\t<b>A</b>\n+\t1\t1\t-1\t0\t\nin\t2\n"
                          "t\thttps://b.example/\tB\n+\t0\t0\t-1\t0\t\nz\n")));
    open_page("about:backups");
    eval("document.querySelectorAll('.copy').length+document.querySelector('.copy .sub')."
         "textContent",
         "1One window, 2 spaces, 2 folders, 2 tabs");
    click(".copy a", 0);
    eval(HEADS, "Homeone tab|Workone tab");
    eval("[...document.querySelectorAll('.copy .what')].map(e=>e.firstChild.data).join('|')",
         "B|Trip|Hotels|<b>A</b>");
    click(".copy .does", 2);
    CHECK(app.shelf.tasks.n == 1 && app.shelf.tasks.p[0].what == TASK_BACKUP &&
          app.shelf.tasks.p[0].when == when && app.shelf.tasks.p[0].v[2] == 2 &&
          app.shelf.tasks.p[0].v[0] == 0);
    app.shelf.tasks.n = 0;
    snprintf(url, sizeof url, "about:backups?t=1&back=-1+-1+-1+-1&at=%.0f", when / 1000);
    open_page(url);
    snprintf(url, sizeof url, "about:backups?delete=%.0f", when / 1000);
    open_page(url);
    CHECK(!app.shelf.tasks.n && has(name, "a.example"));
    open_page("about:backups?at=1");
    eval("document.querySelector('.dim').textContent",
         "There is no such backup, or it cannot be read.");
    open_page("about:backups");
    click(".copy .does", 1);
    CHECK(!has(name, "a.example"));
    eval("document.querySelectorAll('.copy').length", "0");
}

/**
 * Check the settings, and what is said when there is no archive.
 * @return (void)
 */
static void settings(void) {
    open_page("about:settings");
    click("#archive .seg a", 1);
    CHECK(app.prof.set.archive == ARCHIVE_30 && has("settings", "archive\t1"));
    click("#tidy .seg a", 0);
    CHECK(app.prof.set.tidy_after == 1 && has("settings", "tidy-after\t1"));
    click("#archive .seg a", 0);
    CHECK(app.prof.set.archive == ARCHIVE_30 && app.shelf.tasks.n == 1 &&
          app.shelf.tasks.p[0].what == TASK_NEVER);
    app.shelf.tasks.n    = 0;
    app.prof.set.archive = ARCHIVE_NEVER;
    archive_clear();
    open_page("about:archive");
    eval("list.textContent", "Tabs you close are not kept. Change This");
    closed("https://e.example/", "E", 0, 0);
    archive_refresh(page);
    eval(TITLES, "E");
    CHECK(!has("archive", "e.example"));
}

/**
 * Run the tests on a profile of their own.
 * @return (int) 0 when all have passed
 */
int main(void) {
    bool busy;
    if (!mkdtemp(dir))
        return 1;
    CHECK(profile_open(&app.prof, dir, &busy));
    app.b = browser_new(&(BrowserConfig){0});
    page  = page_new(app.b, &(PageHost){.build_page = build}, 900, 700, 1);
    lists();
    choosing();
    clearing();
    many();
    backups();
    settings();
    page_free(page);
    browser_free(app.b);
    app.b = NULL;
    shelf_free();
    profile_close(&app.prof);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
