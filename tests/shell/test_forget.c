#define FAKE_ENGINE_NO_MAIN
#include "rows.h"
#include "../scratch.h"
#include "../../src/shell/shelf.h"
#include "../../src/shell/spaces.h"
#include <stdlib.h>

static char dir[] = "/tmp/cbforgetXXXXXX";

/**
 * Read a file of the profile.
 * @param name (const char*)
 * @param out (Buf*) empty when there is none
 * @return (void)
 */
static void slurp(const char* name, Buf* out) {
    out->n = 0;
    profile_read(&app.prof, name, out);
}

/**
 * Tell whether any file of the profile or of its backups has a text; keys and seals do not count.
 * @param s (const char*)
 * @return (bool)
 */
static bool anywhere(const char* s) {
    static const char* const in[] = {".", "backups"};
    bool yes                      = false;
    Buf b                         = {0};
    for (size_t i = 0; i < ARRAY_LEN(in); i++) {
        char path[300];
        snprintf(path, sizeof path, "%s/%s", dir, in[i]);
        OsDir* d = os_dir_open(path);
        for (const char* e; (e = os_dir_next(d));) {
            char name[300];
            OsStat st;
            snprintf(name, sizeof name, "%s/%s", path, e);
            if (!os_stat(name, &st) || !st.file)
                continue;
            snprintf(name, sizeof name, "%s/%s", in[i], e);
            slurp(name, &b);
            if (str_find(buf_str(&b), str_c(s)) >= 0) {
                yes = true;
                printf("  \"%s\" is in %s\n", s, name);
            }
        }
        os_dir_close(d);
    }
    buf_free(&b);
    return yes;
}

/**
 * Tell whether the archive's file has a text.
 * @param s (const char*)
 * @return (bool)
 */
static bool filed(const char* s) {
    Buf b = {0};
    slurp("archive", &b);
    bool yes = str_find(buf_str(&b), str_c(s)) >= 0;
    buf_free(&b);
    return yes;
}

/**
 * Open the profile and the windows of its session.
 * @return (Win*) the first one
 */
static Win* begin(void) {
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    win_resize(app.wins.p[0], 1200, 800, 2);
    settle(app.wins.p[0]);
    return app.wins.p[0];
}

/**
 * Quit and start again.
 * @return (Win*)
 */
static Win* restart(void) {
    app_save_session();
    app_free();
    return begin();
}

/**
 * Empty the window, the archive and the backups.
 * @param w (Win*)
 * @return (void)
 */
static void clean(Win* w) {
    start_over(w);
    archive_clear();
    backup_erase();
    profile_clear_history(&app.prof);
}

/**
 * Close a page that was opened for it.
 * @param w (Win*)
 * @param url (const char*)
 * @return (void)
 */
static void close_one(Win* w, const char* url) {
    win_close_tab(w, tabs_find(w, win_open(w, str_c(url), true, -1)));
}

/**
 * Find a tab by its address.
 * @param w (const Win*)
 * @param url (const char*)
 * @return (Tab*) NULL when there is none
 */
static Tab* tab_at(const Win* w, const char* url) {
    for (size_t i = 0; i < w->tabs.n; i++)
        if (!strcmp(w->tabs.p[i]->url, url))
            return w->tabs.p[i];
    return NULL;
}

/**
 * Make a copy of the session now.
 * @return (f64) when it was made
 */
static f64 copy_now(void) {
    BackupTimes v = {0};
    app_save_session();
    backup_times(&v);
    f64 when = v.n ? v.p[0] : 0;
    CHECK(v.n == 1);
    vec_free(&v);
    return when;
}

/**
 * Remove pages from the history of the profile and from what this test is about.
 * @param urls (const char* const*) up to a NULL
 * @param words (const char*) or NULL
 * @return (size_t) tabs that left the archive
 */
static size_t remove_pages(const char* const* urls, const char* words) {
    HistEnt ents[4] = {0};
    HistList pages  = {0};
    Words q         = {0};
    size_t copies;
    for (int i = 0; urls[i]; i++) {
        ents[i].url = (char*)urls[i];
        vec_push(&pages, &ents[i]);
    }
    if (words)
        words_parse(&q, str_c(words));
    size_t n =
        traces_forget(&(Traces){.pages = &pages, .words = words ? &q : NULL}, false, &copies);
    if (words)
        words_free(&q);
    vec_free(&pages);
    CHECK(!copies);
    return n;
}

/**
 * Check that a page that is removed goes from tabs, folders, histories of tabs and backups, and
 * that Undo brings all of it back as it was.
 * @param w (Win*)
 * @return (void)
 */
static void single_pages(Win* w) {
    clean(w);
    close_one(w, "https://plain.example/");
    close_one(w, "https://secret.example/");
    Tab* t = win_open(w, S("https://secret.example/"), true, -1);
    win_navigate(w, S("https://after.example/"));
    settle(w);
    win_close_tab(w, tabs_find(w, t));
    Tab* in[3];
    open_pins(w, 2, in);
    in[2] = win_open(w, S("https://secret.example/"), false, -1);
    tab_pin(in[2], true);
    folder_add(w, S("Trip"), NULL, w->space, 0, false);
    for (int i = 0; i < 3; i++)
        folder_put(w, w->folders.list.p[0], in[i]);
    f64 when = copy_now();
    folder_delete(w, 0);
    settle(w);
    CHECK(archive_all()->n == 4 && filed("secret.example"));
    Buf before = {0}, now = {0}, copy = {0};
    slurp("archive", &before);
    CHECK(backup_text(when, &copy) && str_find(buf_str(&copy), S("secret.example")) >= 0);
    CHECK(remove_pages((const char* const[]){"https://secret.example/", NULL}, NULL) == 2);
    profile_clear_history(&app.prof);
    app_save_session();
    CHECK(archive_all()->n == 3 && !anywhere("secret.example"));
    CHECK(vec_last(&app.closed).folder && closed_tabs(&vec_last(&app.closed)) == 2);
    CHECK(app.closed.p[1].past.trail.n == 1 && app.closed.p[1].past.at == 0);
    traces_restore();
    slurp("archive", &now);
    CHECK_STR(buf_str(&now), buf_str(&before));
    now.n = 0;
    CHECK(backup_text(when, &now));
    CHECK_STR(buf_str(&now), buf_str(&copy));
    app.closed.p[0].title = (free(app.closed.p[0].title), str_dupz(S("A plain title")));
    CHECK(remove_pages((const char* const[]){NULL}, "plain") == 1 && !filed("plain.example"));
    traces_restore();
    CHECK(archive_all()->n == 4 && filed("plain.example"));
    buf_free(&before);
    buf_free(&now);
    buf_free(&copy);
}

/**
 * Check that clearing all of the history leaves nothing of what was closed or copied, also of files
 * that a crash has left.
 * @param w (Win*)
 * @return (void)
 */
static void everything(Win* w) {
    clean(w);
    close_one(w, "https://secret.example/");
    win_open(w, S("https://secret.example/open"), true, -1);
    copy_now();
    profile_write(&app.prof, "backups/session-77.tmp", S("t\thttps://secret.example/\n"));
    profile_write(&app.prof, "backups/session-7.unreadable-1", S("t\thttps://secret.example/\n"));
    profile_write(&app.prof, "archive.unreadable-1", S("t\thttps://secret.example/\n"));
    remove_pages((const char* const[]){"https://secret.example/", NULL}, NULL);
    win_open(w, S("https://other.example/"), true, -1);
    win_close_tab(w, tabs_find(w, tab_at(w, "https://secret.example/open")));
    CHECK(anywhere("secret.example"));
    app.erase_due = true;
    app_pump(1);
    app_save_session();
    CHECK(!anywhere("secret.example") && archive_all()->n == 0);
    traces_restore();
    CHECK(!anywhere("secret.example") && archive_all()->n == 0);
}

/**
 * Check that a view of two pages is one again after closing, from a folder of an earlier run and
 * from a backup, whole and by one of its tabs.
 * @param w (Win*)
 * @return (Win*)
 */
static Win* views(Win* w) {
    Tab* t[4];
    clean(w);
    open_pins(w, 3, t);
    CHECK(split_add(w, t[0], t[1], EDGE_RIGHT, false));
    folder_add(w, S("Trip"), NULL, w->space, 0, false);
    folder_put(w, w->folders.list.p[0], split_head(t[0]));
    folder_put(w, w->folders.list.p[0], t[2]);
    win_open(w, S("https://x.example/"), true, -1);
    settle(w);
    f64 when = copy_now();
    folder_delete(w, 0);
    w = restart();
    CHECK(archive_all()->n == 1 && closed_tabs(&app.closed.p[0]) == 3);
    archive_back(w, app.closed.p[0].id, -1, false, true);
    settle(w);
    Tab* a = tab_at(w, "https://a.example/");
    CHECK(a && split_count(a) == 2 && split_head(a)->folder && sound(w));
    start_over(w);
    Backup b = {0};
    int win = 0, at = -1;
    CHECK(backup_read(when, &b) && b.s.n == 1 && b.s.p[0].splits.n == 1);
    for (size_t i = 0; i < b.s.p[0].tabs.n; i++)
        at = strcmp(b.s.p[0].tabs.p[i].url, "https://b.example/") ? at : (int)i;
    CHECK(backup_restore(w, &b, (BackupPart){win, -1, -1, at}) == 2);
    settle(w);
    a = tab_at(w, "https://b.example/");
    CHECK(a && split_count(a) == 2 && tab_at(w, "https://a.example/") && sound(w));
    backup_free(&b);
    start_over(w);
    CHECK(backup_read(when, &b) && backup_restore(w, &b, (BackupPart){win, -1, 1, -1}) == 3);
    settle(w);
    a = tab_at(w, "https://a.example/");
    CHECK(a && split_count(a) == 2 && split_head(a)->folder && sound(w));
    backup_free(&b);
    return w;
}

/**
 * Check that a view that nobody has looked at goes as a whole, comes back as one, and stays as long
 * as one of its pages is in use.
 * @param w (Win*)
 * @return (void)
 */
static void unused_views(Win* w) {
    clean(w);
    Tab* a = win_open(w, S("https://a.example/"), true, -1);
    Tab* b = win_open(w, S("https://b.example/"), true, -1);
    CHECK(split_add(w, a, b, EDGE_RIGHT, false));
    win_open(w, S("https://x.example/"), true, -1);
    settle(w);
    app.prof.set.tidy_after = 1;
    time_shift(13 * HOUR_MS, 13 * HOUR_MS);
    b->seen = wall_ms() - HOUR_MS;
    shelf_look();
    app_pump(1);
    CHECK(tab_at(w, "https://a.example/") && archive_all()->n == 0);
    time_shift(26 * HOUR_MS, 26 * HOUR_MS);
    os_sleep(31);
    app_pump(1);
    shelf_look();
    app_pump(1);
    settle(w);
    CHECK(!tab_at(w, "https://a.example/") && !tab_at(w, "https://b.example/"));
    CHECK(archive_all()->n == 2 && w->toast.undo == 2);
    toast_undo(w);
    settle(w);
    a = tab_at(w, "https://a.example/");
    CHECK(a && split_count(a) == 2 && archive_all()->n == 0 && sound(w));
    app.prof.set.tidy_after = 0;
    time_shift(0, 0);
}

/**
 * Return the space of the one closed tab there is.
 * @return (int) -1 when there is not one
 */
static int last_space(void) { return archive_all()->n == 1 ? app.closed.p[0].space : -1; }

/**
 * Check a space with a lock: nothing of it is readable in a file, nothing of it is listed or comes
 * back while it is shut, and backups from before the lock are sealed too.
 * @param w (Win*)
 * @return (Win*)
 */
static Win* locked(Win* w) {
    clean(w);
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Home"))});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Hush")), .color = 1});
    spaces_changed();
    close_one(w, "https://home.example/");
    space_select(w, 1);
    close_one(w, "https://secret.example/");
    win_open(w, S("https://secret.example/open"), true, -1);
    f64 when = copy_now();
    CHECK(anywhere("secret.example/open"));
    profile_clear_history(&app.prof);
    locks_set(w, 1, 5);
    app_save_session();
    CHECK(!anywhere("secret.example") && !anywhere("place\t"));
    locks_shut(1);
    space_select(w, 0);
    CHECK(archive_shows(&app.closed.p[0]) && !archive_shows(&app.closed.p[1]));
    CHECK(!archive_back(w, app.closed.p[1].id, -1, true, true));
    Backup b = {0};
    CHECK(backup_read(when, &b) && backup_locked(&b) && backup_hides(&b, 1) &&
          !backup_hides(&b, 0));
    backup_free(&b);
    Space* hush = &app.prof.set.spaces.p[1];
    char* was   = hush->name;
    hush->name  = str_dupz(S("Work"));
    CHECK(backup_read(when, &b) && backup_locked(&b) && backup_hides(&b, 1) &&
          !backup_hides(&b, 0));
    backup_free(&b);
    free(hush->name);
    hush->name = was;
    size_t n   = w->tabs.n;
    shelf_ask((ShelfTask){.what = TASK_BACKUP, .v = {-1, -1, -1, -1}, .when = when});
    app_pump(1);
    CHECK(app.wins.n == 1 && w->tabs.n == n);
    win_command(w, CMD_REOPEN);
    CHECK(tab_at(w, "https://home.example/") && archive_all()->n == 1);
    w = restart();
    CHECK(archive_all()->n == 1 && !archive_shows(&app.closed.p[0]));
    CHECK_STR(str_c(app.closed.p[0].url), S("https://secret.example/"));
    app.prof.set.spaces.p[1].open = true;
    CHECK(archive_shows(&app.closed.p[0]) && archive_back(w, app.closed.p[0].id, -1, true, true));
    Tab* t = tab_at(w, "https://secret.example/");
    CHECK(t && t->space == 1);
    tab_keep(w, t, day_end(wall_ms(), 0));
    win_open(w, S("https://z.example/"), true, -1);
    settle(w);
    locks_shut(1);
    space_select(w, 0);
    win_toast(w, "Nothing", 0);
    w->toast.undo = 0;
    time_shift(2 * DAY_MS, 2 * DAY_MS);
    os_sleep(31);
    app_pump(1);
    shelf_look();
    app_pump(1);
    CHECK(!tab_at(w, "https://secret.example/") && archive_all()->n == 1);
    CHECK(!strstr(w->toast.text, "archive") && !w->toast.undo && !filed("secret"));
    time_shift(0, 0);
    app.prof.set.spaces.p[1].open = true;
    locks_set(w, 1, 0);
    CHECK(filed("secret.example"));
    return w;
}

/**
 * Check that of the unused tabs behind a lock the one that comes back with the owner stays.
 * @param w (Win*) with two spaces
 * @return (void)
 */
static void behind_lock(Win* w) {
    clean(w);
    space_select(w, 1);
    win_open(w, S("https://other.example/"), true, -1);
    win_open(w, S("https://front.example/"), true, -1);
    while (w->tabs.n > 2)
        win_close_tab(w, 0);
    settle(w);
    locks_set(w, 1, 5);
    locks_shut(1);
    settle(w);
    CHECK(w->cover && app.wins.n == 1);
    app.prof.set.tidy_after = 1;
    for (int days = 2; days < 5; days += 2) {
        time_shift(days * DAY_MS, days * DAY_MS);
        os_sleep(31);
        app_pump(1);
        shelf_look();
        app_pump(1);
        CHECK(app.wins.n == 1 && w->tabs.n == 1 && tab_at(w, "https://front.example/"));
    }
    app.prof.set.tidy_after = 0;
    time_shift(0, 0);
    app.prof.set.spaces.p[1].open = true;
    locks_set(w, 1, 0);
    settle(w);
    space_select(w, 0);
}

/**
 * Check that what Undo brings back after a space was removed is in the space it was in.
 * @param w (Win*) with two spaces
 * @return (void)
 */
static void undo_spaces(Win* w) {
    static const char* const url[] = {"https://undo.example/", NULL};
    clean(w);
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Last")), .color = 2});
    spaces_changed();
    space_select(w, 2);
    close_one(w, url[0]);
    CHECK(last_space() == 2 && remove_pages(url, NULL) == 1 && !archive_all()->n);
    archive_space_gone(1, 0);
    traces_restore();
    CHECK(last_space() == 1);
    space_select(w, 0);
    free(app.prof.set.spaces.p[2].name);
    app.prof.set.spaces.n = 2;
    spaces_changed();
}

/**
 * Check that a tab with sign-ins of its own gets them again after a restart, and that a space that
 * comes back from a backup does not get those of the others.
 * @param w (Win*) with two spaces
 * @return (void)
 */
static void sign_ins(Win* w) {
    clean(w);
    int jar                      = jar_new();
    app.prof.set.spaces.p[1].jar = jar;
    spaces_changed();
    jars_fit();
    space_select(w, 0);
    Tab* t = win_open(w, S("https://a.example/"), true, -1);
    tab_set_jar(t, jar);
    t->jar_own = true;
    CHECK(t->jar == jar && t->jar_own);
    space_select(w, 1);
    win_open(w, S("https://own.example/"), true, -1);
    f64 when = copy_now();
    space_select(w, 0);
    win_close_tab(w, tabs_find(w, t));
    w = restart();
    CHECK(archive_all()->n == 1 && app.closed.p[0].jar == jar && app.closed.p[0].jar_own);
    win_command(w, CMD_REOPEN);
    t = tab_at(w, "https://a.example/");
    CHECK(t && t->jar == jar && t->space == 0);
    free(app.prof.set.spaces.p[1].name);
    app.prof.set.spaces.p[1].name = str_dupz(S("Renamed"));
    spaces_changed();
    Backup b = {0};
    CHECK(backup_read(when, &b) && backup_restore(w, &b, (BackupPart){-1, 1, -1, -1}) == 1);
    CHECK(space_count() == 3 && space_jar(2) != jar && space_jar(2) != space_jar(0));
    backup_free(&b);
}

/**
 * Check that damaged files, also sealed ones, cost at most what is damaged: every byte of an entry
 * and of a backup is changed once.
 * @param w (Win*)
 * @return (void)
 */
static void damaged(Win* w) {
    static const char text[] =
        "backup\t1\nplace\t0\tHome\nplace\t9\tOwn\town\nw\t0\t0\t9\t9\t0\nspace\t1\n"
        "folder\t0\t0\t0\tF\nup\t1\nt\thttps://a.example/\tA\n+\t1\t0\t1\t0\t\nin\t1\n"
        "t\thttps://b.example/\tB\n+\t1\t0\t0\t0\t\nin\t1\nsplit\t0 1\tc1 1\nz\n";
    static const char junk[] = {'\t', '\n', '9', '-', 0, (char)0xff, 'z'};
    clean(w);
    f64 when = floor(wall_ms() / 1000) * 1000;
    for (size_t i = 0; i < sizeof text - 1; i++)
        for (size_t k = 0; k < sizeof junk; k++) {
            char bad[sizeof text];
            Backup b = {0};
            memcpy(bad, text, sizeof bad);
            bad[i] = junk[k];
            backup_put(when, (Str){bad, sizeof text - 1});
            if (backup_read(when, &b))
                backup_restore(w, &b, (BackupPart){0, -1, -1, 0});
            CHECK(sound(w));
            backup_free(&b);
            if (w->tabs.n > 40)
                start_over(w);
        }
}

/**
 * Run the tests on a profile of their own.
 * @return (int) 0 when all have passed
 */
int main(void) {
    if (!mkdtemp(dir))
        return 1;
    Win* w = begin();
    single_pages(w);
    everything(w);
    w = views(w);
    unused_views(w);
    w = locked(w);
    undo_spaces(w);
    behind_lock(w);
    sign_ins(w);
    damaged(app.wins.p[0]);
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
