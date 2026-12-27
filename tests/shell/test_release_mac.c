#include "../../src/shell/release.h"
#include "../test.h"
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <removefile.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_dir[200];

/**
 * Return the path of something in the test's folder; valid for the next three calls.
 * @param rel (const char*)
 * @return (const char*)
 */
static const char* at(const char* rel) {
    static char b[4][300];
    static int k;
    k = (k + 1) & 3;
    snprintf(b[k], sizeof b[k], "%s/%s", g_dir, rel);
    return b[k];
}

/**
 * Tell whether a file says something.
 * @param rel (const char*)
 * @param want (const char*)
 * @return (bool)
 */
static bool says(const char* rel, const char* want) {
    Buf b   = {0};
    bool ok = file_read(at(rel), &b) && str_eq(buf_str(&b), str_c(want));
    buf_free(&b);
    return ok;
}

/**
 * Moving a profile: once, whole, never over another one and never while it is in use.
 * @return (void)
 */
static void moving(void) {
    CHECK(folder_adopt(at("old"), at("new")) && access(at("new"), F_OK));
    mkdir(at("old"), 0700);
    CHECK(file_write(at("old/history"), S("mine")) && file_write(at("old/lock"), S("")));
    int fd = open(at("old/lock"), O_RDWR);
    CHECK(!flock(fd, LOCK_EX | LOCK_NB));
    CHECK(!folder_adopt(at("old"), at("new")) && says("old/history", "mine"));
    close(fd);
    mkdir(at("new"), 0700);
    CHECK(folder_adopt(at("old"), at("new")) && says("new/history", "mine"));
    CHECK(says("old/history", "mine"));
    CHECK(folder_adopt(at("old"), at("new")) && says("new/history", "mine"));
    unlink(at("old"));
    mkdir(at("old"), 0700);
    CHECK(file_write(at("old/history"), S("other")));
    CHECK(folder_adopt(at("old"), at("new")));
    CHECK(says("new/history", "mine") && says("old/history", "other"));
    mkdir(at("elsewhere"), 0700);
    CHECK(file_write(at("elsewhere/history"), S("far")) && !symlink(at("elsewhere"), at("linked")));
    CHECK(folder_adopt(at("linked"), at("follows")) && says("follows/history", "far"));
    mkdir(at("shut"), 0500);
    CHECK(!folder_adopt(at("old"), at("shut/new")) && says("old/history", "other"));
}

/**
 * The same with the folders that the application really has, in a home of the test.
 * @return (void)
 */
static void home(void) {
    if (!APP_FOLDER_WAS[0])
        return;
    char path[400];
    const char* const mine = at("home");
    mkdir(mine, 0700);
    setenv("HOME", mine, 1);
    CHECK(!strcmp(os_folder(OS_HOME), mine));
    if (strcmp(os_folder(OS_HOME), mine))
        return;
    static const char* const make[] = {"Library", "Library/Caches", "Library/Application Support",
                                       "Library/Caches/" APP_FOLDER_WAS,
                                       "Library/Application Support/" APP_FOLDER_WAS};
    for (size_t i = 0; i < ARRAY_LEN(make); i++) {
        snprintf(path, sizeof path, "home/%s", make[i]);
        CHECK(!mkdir(at(path), 0700));
    }
    CHECK(file_write(at("home/Library/Application Support/" APP_FOLDER_WAS "/session"),
                     S("w\t0\t0\t800\t600\t0\nt\tabout:history\tOne\n")));
    CHECK(file_write(at("home/Library/Application Support/" APP_FOLDER_WAS "/settings"),
                     S("restore\t1\n")));
    for (int i = 0; i < 2; i++) {
        bool busy;
        char* dir = profile_find_dir();
        CHECK(!strcmp(dir, at("home/Library/Application Support/" APP_FOLDER)));
        CHECK(app_init(dir, false, &busy));
        app_open_initial(NULL, 0);
        CHECK_STR(tab_url(win_tab(app_front())), S("about:history"));
        app_save_session();
        app_free();
        free(dir);
    }
    CHECK(!access(at("home/Library/Caches/" APP_FOLDER), F_OK));
}

/**
 * Tell whether the credits have a row whose text mentions something.
 * @param word (const char*)
 * @return (bool)
 */
static bool credited(const char* word) {
    for (int i = 0; i < ncredits; i++)
        if (str_find(str_c(credits[i].what), str_c(word)) >= 0 ||
            str_find(str_c(credits[i].use), str_c(word)) >= 0)
            return true;
    return false;
}

/**
 * Check one source file: tables that a tool has made come from somewhere, and that has a credit.
 * @param path (const char*)
 * @return (int) 1 when it is such a file
 */
static int audit(const char* path) {
    static const struct {
        const char *tool, *credit;
    } known[] = {{"gen_idna", "Public Suffix List"},
                 {"gen_unicode", "Unicode data"},
                 {"gen_text", "Unicode data"},
                 {"gen_uca", "CLDR"},
                 {"gen_cldr", "CLDR"},
                 {"gen_tznames", "time zones"},
                 {"gen_tzdata", "tz database"},
                 {"gen_counter_styles", "Counter Styles"},
                 {"gen_html_entities", "HTML and Encoding"},
                 {"gen_encoding", "HTML and Encoding"},
                 {"gen_idl", "web interfaces"},
                 {"gen_vp8_tables", "RFC 6386"},
                 {"gen_av1_tables", "AV1"},
                 {"gen_brotli_tables", "RFC 7932"},
                 {"gen_popular", "Majestic Million"},
                 {"gen_hyphen", "Hyphenation patterns"},
                 {"gen_sync_words", "BIP 39"},
                 {"gen_num", NULL}};

    Buf b = {0};
    CHECK(file_read(path, &b));
    Str head  = str_sub(buf_str(&b), 0, 300);
    bool made = str_find(head, S("enerated by tools/")) >= 0, found = false;
    for (size_t i = 0; i < ARRAY_LEN(known) && made; i++)
        if (str_find(head, str_c(known[i].tool)) >= 0) {
            found = true;
            CHECK(!known[i].credit || credited(known[i].credit));
        }
    if (made && !found)
        fprintf(stderr, "%s: say in src/shell/credits.c where its data is from\n", path);
    CHECK(!made || found);
    buf_free(&b);
    return made;
}

/**
 * Check all sources, and that each row of the credits has the text of its licence.
 * @return (void)
 */
static void sources(void) {
    char path[600];
    int made = 0;
    DIR* d   = opendir("src");
    for (struct dirent* m; d && (m = readdir(d));) {
        snprintf(path, sizeof path, "src/%s", m->d_name);
        DIR* f = m->d_name[0] == '.' ? NULL : opendir(path);
        for (struct dirent* e; f && (e = readdir(f));)
            if (str_ends(str_c(e->d_name), S(".c")) || str_ends(str_c(e->d_name), S(".h"))) {
                snprintf(path, sizeof path, "src/%.200s/%.300s", m->d_name, e->d_name);
                made += audit(path);
            }
        if (f)
            closedir(f);
    }
    if (d)
        closedir(d);
    CHECK(made >= 12);
    for (int i = 0; i < ncredits; i++) {
        bool found = false;
        for (int k = 0; k < ncredit_texts; k++)
            found |= !strcmp(credits[i].licence, credit_texts[k].name) &&
                     strlen(credit_texts[k].text) > 200;
        CHECK(found && str_starts(str_c(credits[i].url), S("https://")));
    }
}

/**
 * Open a page of the browser and return its text.
 * @param url (const char*)
 * @param out (Buf*)
 * @return (void)
 */
static void page_text(const char* url, Buf* out) {
    win_navigate(app_front(), str_c(url));
    for (int i = 0; i < 30; i++)
        app_pump(20);
    out->n = 0;
    page_eval(win_tab(app_front())->page, S("document.body.innerText"), out);
}

/**
 * A button far down in the settings does not take the user back to the top; another page does.
 * @param b (Buf*)
 * @return (void)
 */
static void stays(Buf* b) {
    static const char press[] =
        "const s=[...document.querySelectorAll('a')].find(a=>a.textContent=='After 30 Minutes');"
        "s.scrollIntoView();scrollY>50&&(s.click(),1)";
    f32 x, was, y;
    Page* p = win_tab(app_front())->page;
    b->n    = 0;
    page_eval(p, str_c(press), b);
    CHECK_STR(buf_str(b), S("1"));
    page_scroll_pos(p, &x, &was);
    for (int i = 0; i < 30; i++)
        app_pump(20);
    page_scroll_pos(p, &x, &y);
    CHECK(app.prof.set.sleep == 1 && was > 50 && fabsf(y - was) < 1);
    page_text("about:credits", b);
    page_scroll_pos(p, &x, &y);
    CHECK(y == 0);
    page_scroll_to(p, 0, 33, false);
    page_go(p, -1);
    for (int i = 0; i < 30; i++)
        app_pump(20);
    page_scroll_pos(p, &x, &y);
    CHECK_STR(tab_url(win_tab(app_front())), S("about:settings"));
    CHECK(fabsf(y - was) < 1);
    page_text("about:settings", b);
}

/**
 * The pages, in a build without and with servers.
 * @return (void)
 */
static void pages(void) {
    bool busy;
    Buf b = {0};
    CHECK(app_init(at("profile"), false, &busy));
    release_load();
    app_open_initial(NULL, 0);
    page_text("about:credits", &b);
    static const char* const words[] = {"OpenSSL", "Public Suffix List", "Unicode, Inc.",
                                        "Mozilla Public License", "TERMS AND CONDITIONS"};
    for (size_t i = 0; i < ARRAY_LEN(words); i++)
        CHECK(str_find(buf_str(&b), str_c(words[i])) >= 0);
    page_text("about:privacy", &b);
    CHECK(str_find(buf_str(&b), S("names no server for updates")) > 0);
    CHECK(str_find(buf_str(&b), S("none is ever sent")) > 0);
    page_text("about:settings", &b);
    CHECK(str_find(buf_str(&b), S("Look for updates")) < 0);
    CHECK(str_find(buf_str(&b), S("Default browser")) < 0);
    page_text("about:welcome?step=4", &b);
    CHECK(str_find(buf_str(&b), S("Two keys to know first")) >= 0);
    snprintf(release_info.bundle, sizeof release_info.bundle, "%s", at("Test.app"));
    snprintf(release_info.update_url, sizeof release_info.update_url,
             "https://updates.example/notice");
    snprintf(release_info.crash_url, sizeof release_info.crash_url, "https://reports.example/");
    release_info.has_key = true;
    page_text("about:privacy", &b);
    CHECK(str_find(buf_str(&b), S("updates.example is asked once a day")) > 0);
    CHECK(str_find(buf_str(&b), S("send it to reports.example")) > 0);
    page_text("about:settings", &b);
    CHECK(str_find(buf_str(&b), S("Look for updates")) > 0);
    CHECK(str_find(buf_str(&b), S("Default browser")) > 0);
    stays(&b);
    page_text("about:settings?updates=1&default=1&update=check&t=0123", &b);
    CHECK(app.prof.set.updates == UPDATES_UNASKED);
    app.prof.set.updates = UPDATES_BY_HAND;
    profile_save_settings(&app.prof);
    app_free();
    CHECK(app_init(at("profile"), false, &busy) && app.prof.set.updates == UPDATES_BY_HAND);
    app_free();
    buf_free(&b);
}

/**
 * Test what a release needs besides updates and crash reports.
 * @return (int)
 */
int main(void) {
    alarm(120);
    snprintf(g_dir, sizeof g_dir, "/tmp/test_release.XXXXXX");
    CHECK(mkdtemp(g_dir) != NULL);
    moving();
    home();
    sources();
    pages();
    chmod(at("shut"), 0700);
    removefile(g_dir, NULL, REMOVEFILE_RECURSIVE);
    TEST_DONE();
}
