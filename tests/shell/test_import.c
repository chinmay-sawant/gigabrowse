#define FAKE_ENGINE_NO_MAIN
#include "../scratch.h"
#include "fake_engine.c"
#include "../../src/shell/import.h"
#include "../test.h"
#include "sqlfile.h"

#define CHROME_TIME(ms) (((ms) + 11644473600000) * 1000)
#define T0 1700000000000

/**
 * Make a history as Chromium writes it: n pages, one of them hidden, one with a long address.
 * @param n (int)
 * @return (Buf)
 */
static Buf chromium_history(int n) {
    Db d;
    begin_db(&d);
    Buf deep = {0};
    buf_puts(&deep, S("https://deep.example/"));
    for (int i = 0; i < 3500; i++)
        buf_putc(&deep, (char)('a' + i % 26));
    buf_putc(&deep, 0);
    for (int i = 0; i < n; i++) {
        char url[64], title[32];
        snprintf(url, sizeof url, "https://h%d.example/", i);
        snprintf(title, sizeof title, "Page %03d", i);
        ROW(&d, NUL, TEXT(i == 1 ? deep.p : url), TEXT(title), INT(i + 1), INT(i % 2),
            INT(CHROME_TIME(T0 + i * 1000LL)), INT(i == 2));
    }
    buf_free(&deep);
    end_table(&d, "urls",
              "CREATE TABLE urls(id INTEGER PRIMARY KEY AUTOINCREMENT,url LONGVARCHAR,title "
              "LONGVARCHAR,visit_count INTEGER DEFAULT 0 NOT NULL,typed_count INTEGER DEFAULT 0 "
              "NOT NULL,last_visit_time INTEGER NOT NULL,hidden INTEGER DEFAULT 0 NOT NULL)");
    return end_db(&d);
}

/**
 * Make a places.sqlite with folders, a tag, a separator, a smart folder and a loop.
 * @return (Buf)
 */
static Buf gecko_places(void) {
    Db d;
    begin_db(&d);
    static const char* const urls[] = {"https://one.example/", "https://two.example/",
                                       "place:sort=8", "https://three.example/"};
    for (int i = 0; i < 4; i++)
        ROW(&d, NUL, TEXT(urls[i]), TEXT(i == 3 ? "Title of the page" : "x"), INT(i), INT(0),
            INT(0), INT((T0 + i) * 1000), TEXT("a, (b"));
    end_table(&d, "moz_places",
              "CREATE TABLE moz_places ( -- a comment, with (signs\n id INTEGER PRIMARY KEY, "
              "\"url\" LONGVARCHAR, [title] LONGVARCHAR, visit_count INTEGER DEFAULT (0), /* , */ "
              "hidden INTEGER DEFAULT 0 NOT NULL, typed INTEGER, last_visit_date INTEGER, "
              "extra TEXT DEFAULT 'a, b)', UNIQUE (url, title))");

    static const struct {
        int type, fk, parent, position;
        const char *title, *guid;
    } marks[] = {{2, 0, 0, 0, "", "root________"},
                 {2, 0, 1, 0, "menu", "menu________"},
                 {2, 0, 1, 1, "bar", "toolbar_____"},
                 {2, 0, 1, 2, "tags", "tags________"},
                 {1, 2, 2, 1, "Second", "e"},
                 {1, 1, 2, 0, "First", "f"},
                 {2, 0, 3, 0, "Folder", "g"},
                 {1, 4, 7, 0, NULL, "h"},
                 {2, 0, 4, 0, "a tag", "i"},
                 {1, 1, 9, 0, NULL, "j"},
                 {3, 0, 2, 2, NULL, "k"},
                 {1, 3, 2, 3, "Smart", "l"},
                 {2, 0, 13, 0, "in itself", "m"}};

    for (size_t i = 0; i < ARRAY_LEN(marks); i++)
        ROW(&d, NUL, INT(marks[i].type), marks[i].fk ? INT(marks[i].fk) : NUL, INT(marks[i].parent),
            INT(marks[i].position), marks[i].title ? TEXT(marks[i].title) : NUL,
            TEXT(marks[i].guid));
    end_table(&d, "moz_bookmarks",
              "CREATE TABLE moz_bookmarks (id INTEGER PRIMARY KEY, type INTEGER, fk INTEGER "
              "DEFAULT NULL, parent INTEGER, position INTEGER, title LONGVARCHAR, guid TEXT)");
    return end_db(&d);
}

/**
 * Make a history as Safari writes it.
 * @return (Buf)
 */
static Buf safari_history(void) {
    Db d;
    begin_db(&d);
    for (int i = 0; i < 3; i++)
        ROW(&d, NUL,
            TEXT(i ? i == 1 ? "https://b.example/" : "https://c.example/" : "https://a.example/"),
            NUL, INT(2 + i));
    end_table(&d, "history_items",
              "CREATE TABLE history_items (id INTEGER PRIMARY KEY AUTOINCREMENT,url TEXT NOT NULL "
              "UNIQUE,domain_expansion TEXT NULL,visit_count INTEGER NOT NULL)");
    ROW(&d, NUL, INT(1), REAL(721692800.5), TEXT("New title"));
    ROW(&d, NUL, INT(1), REAL(721692700.5), TEXT("Old title"));
    ROW(&d, NUL, INT(2), REAL(721692900.5), NUL);
    ROW(&d, NUL, INT(77), REAL(721692900.5), TEXT("of no page"));
    end_table(&d, "history_visits",
              "CREATE TABLE history_visits (id INTEGER PRIMARY KEY AUTOINCREMENT,history_item "
              "INTEGER NOT NULL REFERENCES history_items(id) ON DELETE CASCADE,visit_time REAL NOT "
              "NULL,title TEXT NULL)");
    return end_db(&d);
}

static const char chromium_marks[] =
    "{\"roots\":{\"bookmark_bar\":{\"children\":["
    "{\"type\":\"url\",\"name\":\"One \\u00e9 \\ud83d\\ude00\",\"url\":\"https://one.example\"},"
    "{\"type\":\"folder\",\"name\":\"F\",\"children\":["
    "{\"type\":\"url\",\"name\":\"\",\"url\":\"https://two.example/\"},"
    "{\"type\":\"url\",\"name\":\"js\",\"url\":\"javascript:alert(1)\"}]}]},"
    "\"other\":{\"children\":[{\"type\":\"url\",\"name\":\"Again\",\"url\":\"https://one.example/"
    "\"}]},\"trash\":{\"children\":[{\"type\":\"url\",\"name\":\"T\",\"url\":\"https://t.example/"
    "\"}]}},\"version\":1}";

#define ARC_TAB(id, parent, title, url)                                                            \
    "\"" id "\",{\"id\":\"" id "\",\"parentID\":\"" parent                                         \
    "\",\"childrenIds\":[],\"title\":null,\"data\":{\"tab\":{\"savedTitle\":\"" title              \
    "\",\"savedURL\":\"" url "\"}}},"

static const char arc_sidebar[] =
    "{\"version\":1,\"sidebar\":{\"containers\":[{\"global\":{}},{\"spaces\":["
    "\"S1\",{\"id\":\"S1\",\"title\":\"Home life\",\"containerIDs\":[\"unpinned\",\"U1\","
    "\"pinned\",\"P1\"],\"customInfo\":{\"windowTheme\":{\"primaryColorPalette\":{\"midTone\":"
    "{\"red\":0.2,\"green\":0.5,\"blue\":0.97}}}}},"
    "\"S2\",{\"id\":\"S2\",\"title\":\"Work\",\"newContainerIDs\":[{\"pinned\":{}},\"P2\"]}],"
    "\"items\":["
    "\"P1\",{\"id\":\"P1\",\"parentID\":null,\"childrenIds\":[\"b\",\"dir\",\"a\"],"
    "\"data\":{\"itemContainer\":{}}},"
    "\"dir\",{\"id\":\"dir\",\"parentID\":\"P1\",\"childrenIds\":[\"c\",\"P1\"],"
    "\"title\":\"Folder\",\"data\":{\"list\":{}}}," ARC_TAB("a", "P1", "A", "https://a.example/")
        ARC_TAB("b", "P1", "B", "https://b.example/") ARC_TAB("c", "dir", "C", "https://c.example/")
            ARC_TAB("today", "U1", "Today", "https://today.example/")
                ARC_TAB("w", "P2", "W", "https://w.example/") ARC_TAB("x", "P2", "X", "arc://boost")
                    ARC_TAB("fav", "TOP", "Fav",
                            "https://fav.example/") "\"end\"],\"topAppsContainerIDs\":[{"
                                                    "\"default\":true},\"TOP\"]}]}}";

static const char bookmark_file[] =
    "<!DOCTYPE NETSCAPE-Bookmark-file-1><META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; "
    "charset=UTF-8\"><TITLE>Bookmarks</TITLE><DL><p><DT><H3>Bar</H3><DL><p>"
    "<DT><A HREF=\"https://one.example/\" ICON=\"data:x\">One &amp;\n \xC3\xA9</A></DL><p>"
    "<DT><A HREF=\"https://two.example/\">Two</A><DT><A HREF=\"javascript:1\">J</A><DT><A>no</A>"
    "</DL>";

typedef struct PlistOut {
    Buf out;
    u32 at[2048];
    int n;
} PlistOut;

/**
 * Begin a value of a kind with n items and return its number.
 * @param l (PlistOut*)
 * @param kind (int)
 * @param n (size_t)
 * @return (int)
 */
static int pl_begin(PlistOut* l, int kind, size_t n) {
    l->at[l->n] = (u32)l->out.n;
    buf_putc(&l->out, (char)(kind << 4 | (n < 15 ? (int)n : 15)));
    if (n >= 15) {
        buf_putc(&l->out, 0x11);
        buf_putc(&l->out, (char)(n >> 8));
        buf_putc(&l->out, (char)n);
    }
    return l->n++;
}

/**
 * Write a string, in UTF-16 when it is not ASCII.
 * @param l (PlistOut*)
 * @param z (const char*)
 * @return (int)
 */
static int pl_text(PlistOut* l, const char* z) {
    u16 u[256];
    size_t n = utf8_to_utf16(str_c(z), u);
    bool all = n == strlen(z);
    int id   = pl_begin(l, all ? 5 : 6, n);
    for (size_t i = 0; i < n; i++) {
        if (!all)
            buf_putc(&l->out, (char)(u[i] >> 8));
        buf_putc(&l->out, (char)u[i]);
    }
    return id;
}

/**
 * Write an array (kind 10) or a dictionary (kind 13, its keys first).
 * @param l (PlistOut*)
 * @param kind (int)
 * @param n (int) items, or pairs
 * @param refs (const int*)
 * @return (int)
 */
static int pl_list(PlistOut* l, int kind, int n, const int* refs) {
    int id = pl_begin(l, kind, (size_t)n);
    for (int i = 0; i < (kind == 13 ? 2 * n : n); i++) {
        buf_putc(&l->out, (char)(refs[i] >> 8));
        buf_putc(&l->out, (char)refs[i]);
    }
    return id;
}

/**
 * Make a Bookmarks.plist with one bookmark below a number of folders.
 * @param depth (int)
 * @return (Buf)
 */
static Buf safari_marks(int depth) {
    static PlistOut l;
    l = (PlistOut){0};
    buf_puts(&l.out, S("bplist00"));
    int title = pl_text(&l, "title"), about = pl_text(&l, "URIDictionary"),
        link = pl_text(&l, "URLString"), kids = pl_text(&l, "Children"),
        name = pl_text(&l, "Ap\xC3\xBC"), url = pl_text(&l, "https://apple.example/");
    int in  = pl_list(&l, 13, 1, (int[]){title, name});
    int all = pl_list(&l, 13, 2, (int[]){link, about, url, in});
    for (int i = 0; i < depth; i++) {
        int list = pl_list(&l, 10, 1, &all);
        all      = pl_list(&l, 13, 1, (int[]){kids, list});
    }
    u64 tail[4] = {4ull << 8 | 2, (u64)l.n, (u64)all, l.out.n};
    for (int i = 0; i < l.n; i++)
        for (int k = 24; k >= 0; k -= 8)
            buf_putc(&l.out, (char)(l.at[i] >> k));
    for (int i = 0; i < 4; i++)
        for (int k = 56; k >= 0; k -= 8)
            buf_putc(&l.out, (char)(tail[i] >> k));
    return l.out;
}

/**
 * Check the JSON reader: values, escapes, and what it has to refuse.
 * @return (void)
 */
static void json(void) {
    Arena a       = {0};
    const Json* v = json_parse(
        &a, S("\xEF\xBB\xBF {\"a\": [1, -2.5e2, true, null], \"b\\n\": \"\\ud83d\\ude00\\/\"} "));
    const Json* l = json_get(v, "a");
    CHECK(l && l->child->number == 1 && l->child->next->number == -250);
    CHECK(l && l->child->next->next->type == JSON_BOOL && l->child->next->next->number == 1);
    CHECK(l && l->child->next->next->next->type == JSON_NULL);
    CHECK_STR(json_text(v, "b\n"), S("\xF0\x9F\x98\x80/"));
    CHECK(!json_text(v, "a").n && !json_get(v, "none") && !json_get(NULL, "a"));
    static const char* const bad[] = {
        "",        "{",         "[1,]",     "{\"a\"}",        "{\"a\":1,}",
        "\"\\x\"", "\"\\u12\"", "\"a\nb\"", "[1] 2",          "nul",
        "+1",      "0x",        "1e",       "\"open",         "[1 2]",
        "{1:2}",   "\"\\",      "tru e",    "{\"a\":1 \"b\"}"};
    for (size_t i = 0; i < ARRAY_LEN(bad); i++)
        CHECK(!json_parse(&a, str_c(bad[i])));
    Buf deep = {0};
    for (int i = 0; i < 100000; i++)
        buf_putc(&deep, '[');
    CHECK(!json_parse(&a, buf_str(&deep)));
    buf_free(&deep);
    arena_free(&a);
}

/**
 * Check a history in many pages: overflow, hidden pages, times, and the write-ahead log.
 * @return (void)
 */
static void database(void) {
    Buf db    = chromium_history(400);
    Import im = {0};
    CHECK(import_chromium_history(&im, buf_str(&db), (Str){0}));
    CHECK(im.hist.n == 399 && im.hist.p[0].last == T0 && im.hist.p[1].last == T0 + 1000);
    CHECK_STR(str_c(im.hist.p[0].url), S("https://h0.example/"));
    CHECK_STR(str_c(im.hist.p[398].title), S("Page 399"));
    CHECK(im.hist.p[1].visits == 2 && im.hist.p[1].typed == 1 && im.hist.p[0].typed == 0);
    CHECK(strlen(im.hist.p[1].url) == 3521 && im.hist.p[1].url[3520] == 'a' + 3499 % 26);
    import_sort_history(&im);
    CHECK_STR(str_c(im.hist.p[0].title), S("Page 399"));
    import_free(&im);

    Str all      = buf_str(&db);
    ptrdiff_t at = str_find(all, S("Page 007"));
    size_t page  = (size_t)at / PAGE;
    char now[PAGE], later[PAGE];
    memcpy(now, db.p + page * PAGE, PAGE);
    memcpy(now + (size_t)at % PAGE, "From log", 8);
    memcpy(later, now, PAGE);
    memcpy(later + (size_t)at % PAGE, "Not done", 8);
    Buf wal    = {0};
    u32 sum[2] = {0}, count = (u32)(db.n / PAGE);
    put_frame(&wal, sum, (u32)page + 1, count, now);
    put_frame(&wal, sum, (u32)page + 1, 0, later);
    im = (Import){0};
    CHECK(import_chromium_history(&im, all, buf_str(&wal)));
    CHECK(im.hist.n == 399);
    if (im.hist.n > 6)
        CHECK_STR(str_c(im.hist.p[6].title), S("From log"));
    import_free(&im);
    wal.p[60] ^= 1;
    im = (Import){0};
    CHECK(import_chromium_history(&im, all, buf_str(&wal)) && im.hist.n == 399);
    if (im.hist.n > 6)
        CHECK_STR(str_c(im.hist.p[6].title), S("Page 007"));
    import_free(&im);
    im = (Import){0};
    memset(db.p + page * PAGE, 0, PAGE);
    CHECK(!import_chromium_history(&im, all, (Str){0}));
    CHECK(im.hist.n > 350 && im.hist.n < 399);
    import_free(&im);
    CHECK(!import_chromium_history(&im, S("no database"), (Str){0}));
    CHECK(!import_gecko(&im, all, (Str){0}, true));
    import_free(&im);
    buf_free(&wal);
    buf_free(&db);
}

/**
 * Check what each kind of file becomes.
 * @return (void)
 */
static void formats(void) {
    Import im = {0};
    CHECK(import_chromium_marks(&im, str_c(chromium_marks)) && im.marks.n == 3 && im.other == 1);
    CHECK(im.marks.p[1].folder && !strcmp(im.dirs.p[im.marks.p[1].folder - 1].name, "F"));
    CHECK_STR(str_c(im.marks.p[0].url), S("https://one.example/"));
    CHECK_STR(str_c(im.marks.p[0].title), S("One \xC3\xA9 \xF0\x9F\x98\x80"));
    CHECK(!import_chromium_marks(&im, S("[]")));
    import_free(&im);

    im     = (Import){0};
    Buf db = gecko_places();
    CHECK(import_gecko(&im, buf_str(&db), (Str){0}, true) && im.marks.n == 3 && !im.other);
    if (im.marks.n == 3) {
        CHECK_STR(str_c(im.marks.p[0].title), S("First"));
        CHECK_STR(str_c(im.marks.p[1].url), S("https://two.example/"));
        CHECK_STR(str_c(im.marks.p[2].title), S("Title of the page"));
    }
    CHECK(im.dirs.n == 2 && im.marks.p[0].folder == 1 && im.marks.p[2].folder == 2);
    if (im.dirs.n == 2) {
        CHECK_STR(str_c(im.dirs.p[0].name), S("Bookmarks Menu"));
        CHECK_STR(str_c(im.dirs.p[1].name), S("Folder"));
        CHECK(!im.dirs.p[1].up);
    }
    CHECK(im.hist.n == 2 && im.hist.p[0].last == T0 + 1 && im.hist.p[0].visits == 1);
    import_free(&im);
    buf_free(&db);

    im = (Import){0};
    db = safari_history();
    CHECK(import_safari_history(&im, buf_str(&db), (Str){0}) && im.hist.n == 2);
    if (im.hist.n == 2) {
        CHECK_STR(str_c(im.hist.p[0].title), S("New title"));
        CHECK(im.hist.p[0].last == 1700000000500 && im.hist.p[1].visits == 3);
    }
    import_free(&im);
    buf_free(&db);

    im     = (Import){0};
    Buf pl = safari_marks(3);
    CHECK(import_safari_marks(&im, buf_str(&pl)) && im.marks.n == 1);
    if (im.marks.n)
        CHECK_STR(str_c(im.marks.p[0].title), S("Ap\xC3\xBC"));
    import_free(&im);
    CHECK(!import_safari_marks(&im, S("<plist/>")) && !import_safari_marks(&im, S("bplist00")));
    buf_free(&pl);

    im = (Import){0};
    CHECK(import_html(&im, str_c(bookmark_file)) && im.marks.n == 2 && im.other == 1);
    CHECK(im.dirs.n == 1 && im.marks.p[0].folder == 1 && !im.marks.p[1].folder);
    CHECK_STR(str_c(im.marks.p[0].title), S("One &  \xC3\xA9"));
    CHECK(!import_html(&im, S("just text")));
    import_free(&im);
}

/**
 * Check that spaces, folders and favorites of Arc come in their order, once each.
 * @return (void)
 */
static void arc(void) {
    Import im = {0};
    CHECK(import_arc_sidebar(&im, str_c(arc_sidebar)));
    static const char* const want[] = {"Fav", "B", "C", "A", "W"};
    CHECK(im.tabs.n == ARRAY_LEN(want) && im.other == 1 && im.spaces.n == 2);
    CHECK(im.unpinned == 1);
    for (size_t i = 0; i < im.tabs.n && i < ARRAY_LEN(want); i++)
        CHECK_STR(str_c(im.tabs.p[i].title), str_c(want[i]));
    CHECK(im.spaces.n == 2 && im.tabs.p[0].space == 0 && im.tabs.p[im.tabs.n - 1].space == 1);
    CHECK(im.spaces.p[0].color == 1);
    for (size_t i = 0; i < im.tabs.n; i++)
        CHECK(im.tabs.p[i].fav == !i);
    CHECK(im.folders.n == 1 && str_eq(str_c(im.folders.p[0].name), S("Folder")));
    for (size_t i = 0; i < im.tabs.n; i++)
        CHECK(im.tabs.p[i].folder == (i == 2));
    CHECK_STR(str_c(im.spaces.p[1].name), S("Work"));
    import_free(&im);
}

/**
 * Check that items which all claim the same id are gone through once, not once for each.
 * @return (void)
 */
static void arc_claims(void) {
    Buf b = {0};
    buf_puts(&b, S("{\"sidebar\":{\"containers\":[{\"spaces\":[{\"containerIDs\":[\"pinned\","
                   "\"P\"]}],\"items\":["));
    for (int i = 0; i < 20000; i++)
        buf_puts(&b, S("{\"id\":\"x\",\"parentID\":\"P\"},{\"id\":\"y\",\"parentID\":\"x\"},"));
    buf_puts(&b, S("0]}]}}"));
    Import im = {0};
    f64 t     = cpu_ms();
    CHECK(import_arc_sidebar(&im, buf_str(&b)) && im.spaces.n == 1 && !im.tabs.n);
    CHECK(cpu_ms() - t < 1000);
    import_free(&im);
    buf_free(&b);
}

/**
 * Check that a folder in a folder stays in it, and that the next one starts anew.
 * @return (void)
 */
static void arc_folders(void) {
    Import im = {0};
    CHECK(import_arc_sidebar(
        &im,
        S("{\"sidebar\":{\"containers\":[{\"spaces\":[{\"containerIDs\":[\"pinned\",\"P\"]}],"
          "\"items\":[{\"id\":\"f\",\"parentID\":\"P\",\"title\":\"Outer\",\"data\":{\"list\":{}}},"
          "{\"id\":\"g\",\"parentID\":\"f\",\"title\":\"Inner\",\"data\":{\"list\":{}}},"
          "{\"parentID\":\"g\",\"data\":{\"tab\":{\"savedURL\":\"https://one.example/\"}}},"
          "{\"parentID\":\"f\",\"data\":{\"tab\":{\"savedURL\":\"https://two.example/\"}}},"
          "{\"id\":\"h\",\"parentID\":\"P\",\"data\":{\"list\":{}}},"
          "{\"parentID\":\"h\",\"data\":{\"tab\":{\"savedURL\":\"https://three.example/\"}}},"
          "{\"parentID\":\"P\",\"data\":{\"tab\":{\"savedURL\":\"https://four.example/"
          "\"}}}]}]}}")));
    static const size_t want[] = {2, 1, 3, 0};
    CHECK(im.folders.n == 3 && im.tabs.n == 4);
    CHECK(!im.folders.p[0].up && im.folders.p[1].up == 1 && !im.folders.p[2].up);
    CHECK(im.folders.p[1].at == 0 && im.folders.p[2].at == 2);
    for (size_t i = 0; i < im.tabs.n && i < 4; i++)
        CHECK(im.tabs.p[i].folder == want[i]);
    import_free(&im);
}

typedef bool ReadFn(Import* im, Str s);

/**
 * Read a history with a log in front of it: both are parts of one input.
 * @param im (Import*)
 * @param s (Str)
 * @return (bool)
 */
static bool with_wal(Import* im, Str s) {
    size_t at = MIN(s.n, (size_t)32 + 24 + PAGE);
    return import_chromium_history(im, str_sub(s, at, s.n), str_sub(s, 0, at));
}

/**
 * Read a places.sqlite with history.
 * @param im (Import*)
 * @param s (Str)
 * @return (bool)
 */
static bool places(Import* im, Str s) { return import_gecko(im, s, (Str){0}, true); }

/**
 * Read a History.db.
 * @param im (Import*)
 * @param s (Str)
 * @return (bool)
 */
static bool visits(Import* im, Str s) { return import_safari_history(im, s, (Str){0}); }

/**
 * Read an input many times with some bytes changed, cut off or copied; nothing may break.
 * @param read (ReadFn*)
 * @param good (Str)
 * @param times (int)
 * @return (void)
 */
static void fuzz(ReadFn* read, Str good, int times) {
    f64 slowest = 0;
    for (int i = 0; i < times; i++) {
        size_t n = rand() % 8 ? good.n : (size_t)rand() % (good.n + 1);
        char* z  = xmalloc(n + !n);
        memcpy(z, good.p, n);
        for (int k = rand() % 12; k >= 0 && n > 8; k--) {
            size_t at   = (size_t)rand() % (rand() % 3 ? n : MIN(n, (size_t)400));
            size_t some = (size_t)rand() % 8;
            if (rand() % 3)
                z[at] = (char)(rand() % 2 ? rand() : (rand() % 3) * 127);
            else
                memmove(z + at, z + (size_t)rand() % (at + 1), MIN(some, n - at));
        }
        f64 t     = cpu_ms();
        Import im = {0};
        read(&im, str_n(z, n));
        import_free(&im);
        slowest = MAX(slowest, cpu_ms() - t);
        free(z);
    }
    CHECK(slowest < 2000);
}

/**
 * Feed damaged files to every reader.
 * @return (void)
 */
static void damaged(void) {
    char* seed  = getenv("SEED");
    char* times = getenv("FUZZ");
    int n       = times ? atoi(times) : 1500;
    srand(seed ? (unsigned)atoi(seed) : 7);
    Buf db = chromium_history(60), log = {0}, pl = safari_marks(4), pg = gecko_places(),
        sh     = safari_history();
    u32 sum[2] = {0};
    put_frame(&log, sum, 2, (u32)(db.n / PAGE), db.p + PAGE);
    buf_puts(&log, buf_str(&db));
    fuzz(with_wal, buf_str(&log), n);
    fuzz(places, buf_str(&pg), n);
    fuzz(visits, buf_str(&sh), n);
    fuzz(import_safari_marks, buf_str(&pl), n);
    fuzz(import_chromium_marks, str_c(chromium_marks), n);
    fuzz(import_arc_sidebar, str_c(arc_sidebar), n);
    fuzz(import_html, str_c(bookmark_file), n);
    buf_free(&db);
    buf_free(&log);
    buf_free(&pl);
    buf_free(&pg);
    buf_free(&sh);
}

/**
 * Write a file in the home folder of the test, making its folders.
 * @param home (const char*)
 * @param from (const char*) the browser in whose folder it is, or NULL
 * @param name (const char*)
 * @param data (Str)
 * @return (void)
 */
static void put_file(const char* home, const char* from, const char* name, Str data) {
    char path[1024];
    if (from)
        snprintf(path, sizeof path, "%s/%s/%s", home, os_app_folder(from), name);
    else
        snprintf(path, sizeof path, "%s/%s", home, name);
    for (char* at = path + 3; *at; at++)
        if (*at == '/') {
            *at = 0;
            os_make_dir(path);
            *at = '/';
        }
    CHECK(file_write(path, data));
}

/**
 * Return the number of the browser with a name.
 * @param name (const char*)
 * @return (int)
 */
static int source(const char* name) {
    int i = 0;
    while (import_source(i) && strcmp(import_source(i), name))
        i++;
    CHECK(import_source(i) != NULL);
    return i;
}

/**
 * Build a page and return its markup.
 * @param url (Str)
 * @return (Buf)
 */
static Buf markup(Str url) {
    Document* d = doc_new(true);
    Buf b       = {0};
    CHECK(pages_build(&app.prof, NULL, d, url));
    html_serialize(&d->n, false, &b);
    doc_free(d);
    return b;
}

/**
 * Count the bookmarks of the profile without the folders they are in.
 * @return (int)
 */
static int links(void) {
    int n = 0;
    for (size_t i = 0; i < app.prof.marks.n; i++)
        n += app.prof.marks.p[i].url[0] != 0;
    return n;
}

/**
 * Check that the page offers what is there, and imports for its own links only.
 * @param home (const char*)
 * @return (void)
 */
static void page(const char* home) {
    CHECK(!import_installed(source("Chrome")) && !import_installed(-1) && !import_installed(99));
    Buf b = markup(S("about:newtab"));
    CHECK(str_find(buf_str(&b), S("about:import")) > 0);
    buf_free(&b);
    b = markup(S("about:import"));
    CHECK(str_find(buf_str(&b), S("what\">Chrome")) < 0 &&
          str_find(buf_str(&b), S("Choose File")) > 0);
    buf_free(&b);
    put_file(home, "Chrome", "Default/Bookmarks", str_c(chromium_marks));
    put_file(home, "Chrome", "Profile 2/Bookmarks",
             S("{\"roots\":{\"other\":{\"children\":[{\"type\":\"url\",\"name\":\"P2\",\"url\":"
               "\"https://p2.example/\"}]}}}"));
    put_file(home, "Chrome", "Profile 2/AccountBookmarks",
             S("{\"roots\":{\"other\":{\"children\":[{\"type\":\"url\",\"name\":\"A\",\"url\":"
               "\"https://account.example/\"}]}}}"));
    put_file(home, "Chrome", "System Profile/Bookmarks", S("not read"));
    Buf db = chromium_history(30);
    put_file(home, "Chrome", "Default/History", buf_str(&db));
    buf_free(&db);
    b            = markup(S("about:import"));
    ptrdiff_t at = str_find(buf_str(&b), S("?t="));
    CHECK(str_find(buf_str(&b), S("Chrome")) > 0 && at > 0 && !app.prof.marks.n);
    CHECK(str_find(buf_str(&b), S("aria-label=\"Import from ")) > 0);
    char bad[128], good[128];
    int from = source("Chrome");
    snprintf(bad, sizeof bad, "about:import?t=%032d&from=%d&history=1", 0, from);
    snprintf(good, sizeof good, "about:import%.35s&from=%d&history=1", b.p + at, from);
    buf_free(&b);
    b = markup(str_c(bad));
    CHECK(!app.prof.marks.n && !app.prof.hist.n);
    buf_free(&b);
    b = markup(str_c(good));
    CHECK(links() == 4 && app.prof.marks.n == 6 && app.prof.hist.n == 29);
    CHECK(str_find(buf_str(&b), S("show=1&amp;history=1")) > 0);
    CHECK(str_find(buf_str(&b), S("4 added, 1 duplicate skipped")) > 0 &&
          str_find(buf_str(&b), S("29 added")) > 0 &&
          str_find(buf_str(&b), S("1 that is not a web address")) > 0);
    CHECK_STR(str_c(app.prof.marks.p[4].title), S("P2"));
    buf_free(&b);
    b = markup(str_c(good));
    CHECK(str_find(buf_str(&b), S("duplicate")) < 0);
    buf_free(&b);
    ImportReport r = import_run(&app.prof, from, true);
    CHECK(r.state == IMPORT_DONE && !r.marks.added && r.marks.known == 5 && !r.pages.added &&
          r.pages.known == 29 && links() == 4 && app.prof.hist.n == 29);
}

/**
 * Check bookmarks of Safari: found, protected and damaged.
 * @param home (const char*)
 * @param marks (Str) its file
 * @return (void)
 */
static void safari(const char* home, Str marks) {
    put_file(home, "Safari", "Bookmarks.plist", marks);
    ImportReport r = import_run(&app.prof, source("Safari"), true);
    CHECK(r.state == IMPORT_DONE && r.marks.added == 1 && !r.damaged);
    char path[1024];
    snprintf(path, sizeof path, "%s/%s/Bookmarks.plist", home, os_app_folder("Safari"));
    if (scratch_lock(path, true))
        CHECK(import_run(&app.prof, source("Safari"), true).state == IMPORT_DENIED);
    scratch_lock(path, false);
    put_file(home, "Safari", "Bookmarks.plist", S("bplist00 but no more"));
    r = import_run(&app.prof, source("Safari"), false);
    CHECK(r.state == IMPORT_NOTHING && r.damaged);
}

/**
 * Check the other browsers: found, empty, protected, damaged, and a file that was chosen.
 * @param home (const char*)
 * @return (void)
 */
static void others(const char* home) {
    Buf db = gecko_places(), pl = safari_marks(2);
    put_file(home, "Zen", "Profiles/x.Default/places.sqlite", buf_str(&db));
    ImportReport r = import_run(&app.prof, source("Zen"), false);
    CHECK(r.state == IMPORT_DONE && r.marks.added == 1 && r.marks.known == 2 && !r.pages.added);
    if (os_app_folder("Safari"))
        safari(home, buf_str(&pl));
    put_file(home, "Vivaldi", "Local State", S("{}"));
    r = import_run(&app.prof, source("Vivaldi"), true);
    CHECK(r.state == IMPORT_NOTHING && !r.damaged);
    char path[1024];
    put_file(home, NULL, "saved.html", str_c(bookmark_file));
    snprintf(path, sizeof path, "%s/saved.html", home);
    r = import_file(&app.prof, str_c(path));
    CHECK(r.state == IMPORT_DONE && r.marks.known == 2 && r.other == 1);
    CHECK(import_file(&app.prof, S("/nowhere/at/all.html")).state == IMPORT_NOTHING);
    CHECK(!os_exists("/dev/null") || import_file(&app.prof, S("/dev/null")).damaged);
    CHECK(import_choose(&app.prof).state == IMPORT_CANCELED);
    buf_free(&db);
    buf_free(&pl);
}

/**
 * Check that Control-Tab offers a tab opened here behind the others before those that were brought.
 * @param w (Win*)
 * @param active (const Tab*)
 * @return (void)
 */
static void after_ours(Win* w, const Tab* active) {
    Tab* link = win_open(w, S("https://link.example/"), false, -1);
    switch_step(w, 1, false);
    CHECK(w->sw.n == 6 && w->sw.ids[0] == active->id && w->sw.ids[1] == link->id &&
          w->sw.ids[2] == w->tabs.p[0]->id);
    switch_end(w, false);
    win_close_tab(w, tabs_find(w, link));
}

/**
 * Tell whether there is one folder, closed, with one tab, the third one.
 * @param w (Win*)
 * @return (bool)
 */
static bool one_folder(Win* w) {
    if (w->folders.list.n != 1 || w->tabs.n < 3)
        return false;
    const Folder* f = w->folders.list.p[0];
    chrome_layout(w);
    return f->n == 1 && f->shut && w->tabs.p[2]->folder == f && str_eq(str_c(f->name), S("Folder"));
}

#define ARC "StorableSidebar.json"

/**
 * Check that spaces of Arc for which there is no room leave their tabs in the last one.
 * @param home (const char*)
 * @param w (Win*) with the two spaces of arc_sidebar
 * @return (void)
 */
static void too_many_spaces(const char* home, Win* w) {
    Buf many = {0};
    buf_puts(&many, S("{\"sidebar\":{\"containers\":[{\"items\":["));
    for (int i = 0; i < 12; i++)
        buf_printf(&many,
                   "{\"id\":\"t%d\",\"parentID\":\"p%d\",\"data\":{\"tab\":{\"savedURL\":"
                   "\"https://t%d.example/\"}}},",
                   i, i, i);
    buf_puts(&many, S("0],\"spaces\":["));
    for (int i = 0; i < 12; i++)
        buf_printf(&many, "{\"title\":\"N%d\",\"containerIDs\":[\"pinned\",\"p%d\"]},", i, i);
    buf_puts(&many, S("0]}]}}"));
    put_file(home, "Arc", ARC, buf_str(&many));
    buf_free(&many);
    ImportReport r = import_run(&app.prof, source("Arc"), false);
    CHECK(r.spaces.added == 7 && r.no_room == 5 && r.tabs.added == 12);
    CHECK(space_count() == SPACE_MAX);
    size_t last = 0;
    for (size_t i = 0; i < w->tabs.n; i++)
        last += w->tabs.p[i]->space == SPACE_MAX - 1;
    CHECK(last == 6 && w->active < (int)w->tabs.n && win_tab(w) == w->tabs.p[w->active]);
}

/**
 * Import from Arc as a press on its row does and tell whether the page then offers the keys of Arc.
 * @return (bool)
 */
static bool offers_sidebar_keys(void) {
    Buf b        = markup(S("about:import"));
    ptrdiff_t at = str_find(buf_str(&b), S("?t="));
    CHECK(at > 0);
    char go[128];
    snprintf(go, sizeof go, "about:import%.35s&from=%d&history=0", b.p + at, source("Arc"));
    buf_free(&b);
    b = markup(str_c(go));
    CHECK(str_find(buf_str(&b), S("Imported From Arc")) > 0);
    bool there = str_find(buf_str(&b), S("Use Sidebar Keys")) > 0;
    buf_free(&b);
    return there;
}

/**
 * Check that favorites for which there is no room are pinned in the first space of the import.
 * @param home (const char*)
 * @param w (Win*)
 * @return (void)
 */
static void too_many_favs(const char* home, Win* w) {
    Buf many    = {0};
    size_t room = FAV_MAX - app.prof.set.favs.n;
    buf_puts(&many, S("{\"sidebar\":{\"containers\":[{\"items\":["));
    for (int i = 0; i < FAV_MAX + 3; i++)
        buf_printf(&many,
                   "{\"parentID\":\"T\",\"data\":{\"tab\":{\"savedURL\":"
                   "\"https://top%d.example/\"}}},",
                   i);
    buf_puts(&many, S("0],\"topAppsContainerIDs\":[\"T\"],\"spaces\":[{\"title\":\"Work\"}]}]}}"));
    put_file(home, "Arc", ARC, buf_str(&many));
    buf_free(&many);
    ImportReport r = import_run(&app.prof, source("Arc"), false);
    CHECK(r.favs.added == room && r.tabs.added == FAV_MAX + 3 - room);
    CHECK(app.prof.set.favs.n == FAV_MAX && favs_count(w, false) == FAV_MAX);
    int in = 0;
    for (size_t i = 0; i < w->tabs.n; i++)
        in += w->tabs.p[i]->space == 1 && w->tabs.p[i]->pinned;
    CHECK(in == 1 + FAV_MAX + 3 - (int)room);
    while (app.prof.set.favs.n > 1)
        fav_cut(&app.prof.set, 1);
    favs_fit();
    for (size_t i = w->tabs.n; i-- > 0;)
        if (str_starts(str_c(w->tabs.p[i]->url), S("https://top")))
            win_close_tab(w, (int)i);
}

/**
 * Check that what another window has is not brought again.
 * @param source (int) Arc
 * @return (void)
 */
static void elsewhere(int source) {
    Win* second    = win_new(NULL, true);
    app.front      = second;
    ImportReport r = import_run(&app.prof, source, false);
    CHECK(!r.tabs.added && r.tabs.known == 4 && r.favs.known == 1 && second->tabs.n == 2);
    CHECK(offers_sidebar_keys() && app.prof.set.keys_asked && !offers_sidebar_keys());
    win_free(second);
}

/**
 * Check that the spaces and pinned tabs of Arc become ours, once.
 * @param home (const char*)
 * @return (void)
 */
static void sidebar(const char* home) {
    Win* w         = app.wins.p[0];
    Tab* active    = win_tab(w);
    int arc_source = source("Arc");
    put_file(home, "Arc", ARC, str_c(arc_sidebar));
    CHECK(import_has_spaces(arc_source) && !import_has_spaces(source("Zen")));
    ImportReport r = import_run(&app.prof, arc_source, true);
    CHECK(r.state == IMPORT_DONE && r.spaces.added == 2 && r.tabs.added == 4 && r.other == 1);
    CHECK(r.favs.added == 1 && r.unpinned == 1);
    CHECK(space_count() == 2 && w->tabs.n == 6 && win_tab(w) == active && active->space == 0);
    CHECK_STR(space_name(0), S("Home life"));
    CHECK(tabs_count(w, true) == 3 && w->tabs.p[4]->space == 1 && w->tabs.p[4]->pinned);
    CHECK_STR(str_c(w->tabs.p[0]->home), S("https://fav.example/"));
    CHECK(!w->tabs.p[0]->page && w->tabs.p[0]->fav);
    CHECK(app.prof.set.favs.n == 1 && app.prof.set.favs.p[0].jar == -1);
    CHECK(one_folder(w));
    after_ours(w, active);
    r = import_run(&app.prof, arc_source, false);
    CHECK(!r.spaces.added && r.spaces.known == 2 && !r.tabs.added && r.tabs.known == 4);
    CHECK(!r.favs.added && r.favs.known == 1 && app.prof.set.favs.n == 1);
    CHECK(w->tabs.n == 6 && space_count() == 2 && one_folder(w));
    elsewhere(arc_source);
    app.front = w;
    space_select(w, 1);
    CHECK_STR(str_c(win_tab(w)->url), S("https://w.example/"));
    space_select(w, 0);
    too_many_favs(home, w);
    too_many_spaces(home, w);
}

/**
 * Check that a nameless space with pinned tabs becomes Home, and that the Home of Arc joins it.
 * @param home (const char*)
 * @return (void)
 */
static void home_space(const char* home) {
    Win* w = app.wins.p[0];
    tabs_place(w, win_tab(w), true, 0);
    put_file(home, "Arc", ARC,
             S("{\"sidebar\":{\"containers\":[{\"items\":[{\"id\":\"t\",\"parentID\":\"p\","
               "\"data\":{\"tab\":{\"savedURL\":\"https://t.example/\"}}}],\"spaces\":[{\"title\":"
               "\"home\",\"containerIDs\":[\"pinned\",\"p\"]},{\"title\":\"Work\"}]}]}}"));
    ImportReport r = import_run(&app.prof, source("Arc"), false);
    CHECK(r.spaces.added == 1 && r.spaces.known == 1 && r.tabs.added == 1 && space_count() == 2);
    CHECK_STR(space_name(0), S("Home"));
    CHECK(tabs_count(w, true) == 2 && w->tabs.p[1]->space == 0);
}

/**
 * Check that a space with nothing but a folder becomes Home too, and that a folder which is there
 * takes the new tabs of its name.
 * @param home (const char*)
 * @return (void)
 */
static void folder_space(const char* home) {
    Win* w = app.wins.p[0];
    folder_new(w, NULL);
    win_edit(w, "insertNewline");
    Buf b = {0};
    buf_puts(&b,
             S("{\"sidebar\":{\"containers\":[{\"spaces\":[{\"title\":\"Home\",\"containerIDs\":"
               "[\"pinned\",\"P\"]}],\"items\":[{\"id\":\"n\",\"parentID\":\"P\",\"title\":"
               "\"New Folder\",\"data\":{\"list\":{}}},{\"parentID\":\"n\",\"data\":{\"tab\":"
               "{\"savedURL\":\"https://n.example/\"}}},"));
    for (int i = 0; i < 990; i++)
        buf_printf(
            &b,
            "{\"id\":\"f%d\",\"parentID\":\"P\",\"title\":\"F%d\",\"data\":{\"list\":{}}},"
            "{\"parentID\":\"f%d\",\"data\":{\"tab\":{\"savedURL\":\"https://t%d.example/\"}}},",
            i / 4, i / 4, i / 4, i);
    buf_puts(&b, S("0]}]}}"));
    put_file(home, "Arc", ARC, buf_str(&b));
    buf_free(&b);
    ImportReport r = import_run(&app.prof, source("Arc"), false);
    CHECK(r.spaces.known == 1 && !r.spaces.added && r.tabs.added == 991 && space_count() == 1);
    CHECK_STR(space_name(0), S("Home"));
    CHECK(w->folders.list.n == 249 && w->folders.list.p[0]->n == 1);
    Folder* last = NULL;
    size_t runs  = 0;
    for (size_t i = 0; i < w->tabs.n; i++) {
        runs += w->tabs.p[i]->folder && w->tabs.p[i]->folder != last;
        last = w->tabs.p[i]->folder;
    }
    CHECK(runs == 249);
}

/**
 * Check that a full history keeps the latest pages, whoever visited them.
 * @return (void)
 */
static void full_history(void) {
    Import im = {0};
    char url[64];
    for (int i = 0; i < 25000; i++) {
        snprintf(url, sizeof url, "https://many.example/%d", i);
        vec_push(&im.hist,
                 (HistEnt){.url = str_dupz(str_c(url)), .title = str_dupz(S("")), .last = T0 + i});
    }
    import_sort_history(&im);
    CHECK(im.hist.n == IMPORT_PAGES && im.older && im.hist.p[0].last == T0 + 24999);
    profile_visit(&app.prof, S("https://mine.example/"), S("Mine"), true);
    size_t known = 0, added = profile_add_history(&app.prof, im.hist.p, im.hist.n, &known);
    CHECK(added < IMPORT_PAGES && added > IMPORT_PAGES - 40 && !known);
    CHECK(app.prof.hist.n == IMPORT_PAGES &&
          map_has(&app.prof.hist_ix, S("https://mine.example/")));
    import_free(&im);
}

/**
 * Test the readers alone, then with an application in a home folder of its own.
 * @return (int)
 */
int main(void) {
    json();
    database();
    formats();
    arc();
    arc_claims();
    arc_folders();
    damaged();
    ScratchPath home, dir;
    if (!scratch_new(home, "cbimp"))
        return 1;
    snprintf(dir, sizeof dir, "%s/profile", home);
    setenv("HOME", home, 1);
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    win_resize(app.wins.p[0], 1200, 800, 2);
    if (os_app_folder("Chrome")) {
        page(home);
        others(home);
    }
    if (!os_app_folder("Arc")) {
        app_free();
        scratch_free(home);
        TEST_DONE();
    }
    sidebar(home);
    full_history();
    app_save_session();
    app_free();
    CHECK(app_init(dir, false, &busy));
    CHECK(links() == (os_app_folder("Safari") ? 6 : 5) && app.prof.hist.n == IMPORT_PAGES);
    CHECK(app.prof.set.spaces.n == SPACE_MAX);
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    CHECK(one_folder(w));
    CHECK(w->tabs.n == 18 && w->tabs.p[1]->pinned && !w->tabs.p[1]->page &&
          w->tabs.p[1]->seen < win_tab(w)->seen - 1e6);
    app_free();
    snprintf(dir, sizeof dir, "%s/second", home);
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    home_space(home);
    app_free();
    snprintf(dir, sizeof dir, "%s/third", home);
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    folder_space(home);
    app_free();
    scratch_free(home);
    TEST_DONE();
}
