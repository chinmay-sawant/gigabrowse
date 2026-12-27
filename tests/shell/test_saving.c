#define FAKE_ENGINE_NO_MAIN
#include "fake_engine.c"
#include "../../src/shell/window_priv.h"
#include "../test.h"
#include <math.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_dir[200];

/**
 * Return the path of a file in the profile; valid until the next call.
 * @param name (const char*)
 * @return (const char*)
 */
static const char* at(const char* name) {
    static char path[300];
    snprintf(path, sizeof path, "%s/%s", g_dir, name);
    return path;
}

/**
 * Tell whether a file of the profile has a text in it.
 * @param name (const char*)
 * @param text (const char*)
 * @return (bool)
 */
static bool holds(const char* name, const char* text) {
    Buf b    = {0};
    bool yes = file_read(at(name), &b) && str_find(buf_str(&b), str_c(text)) >= 0;
    buf_free(&b);
    return yes;
}

/**
 * Start with a window.
 * @return (Win*)
 */
static Win* begin(void) {
    bool busy;
    CHECK(app_init(g_dir, false, &busy));
    return win_new(NULL, true);
}

/**
 * Files that belong to somebody else after a restored backup are kept, each time.
 * @return (void)
 */
static void unreadable(void) {
    static const char* const names[] = {"bookmarks", "settings", "history"};
    for (int round = 0; round < 2; round++) {
        char text[40], aside[60];
        snprintf(text, sizeof text, "https://old.example/%d\tOld\n", round);
        for (size_t i = 0; i < ARRAY_LEN(names); i++)
            CHECK(file_write(at(names[i]), str_c(text)) && !chmod(at(names[i]), 0));
        Win* w = begin();
        saving_pump(now_ms());
        CHECK(str_find(str_c(w->toast.text), S("could not be read")) >= 0);
        CHECK(!strcmp(toast_act(w), "Show"));
        profile_mark_add(&app.prof, S("https://new.example/"), S("New"), -1);
        profile_visit(&app.prof, S("https://new.example/"), S("New"), true);
        profile_save_settings(&app.prof);
        app_free();
        CHECK(holds("bookmarks", "new.example") && !holds("bookmarks", "old.example"));
        CHECK(holds("history", "new.example"));
        for (size_t i = 0; i < ARRAY_LEN(names); i++) {
            snprintf(aside, sizeof aside, "%s.unreadable-%d", names[i], round + 1);
            CHECK(!chmod(at(aside), 0600) && holds(aside, text));
        }
    }
}

/**
 * What cannot be written is said once and written later.
 * @return (void)
 */
static void unwritable(void) {
    Win* w  = begin();
    f64 now = now_ms();
    CHECK(saving_pump(now) == INFINITY);
    unlink(at("history"));
    CHECK(!chmod(g_dir, 0500));
    profile_mark_add(&app.prof, S("https://late.example/"), S("Late"), -1);
    CHECK(!holds("bookmarks", "late.example"));
    profile_visit(&app.prof, S("https://missed.example/"), S("Missed"), true);
    f64 next = saving_pump(now);
    CHECK(next > now && next < now + 6e4);
    CHECK(str_find(str_c(w->toast.text), S("cannot be saved")) >= 0);
    win_toast(w, "something else", 0);
    CHECK(saving_pump(next) > next && !strcmp(w->toast.text, "something else"));
    CHECK(!chmod(g_dir, 0700) && saving_pump(next + 6e4) == INFINITY);
    CHECK(holds("bookmarks", "late.example") && holds("history", "missed.example"));
    app_free();
}

/**
 * Something that lies where the new file is written first, and cannot be deleted, does no harm.
 * @return (void)
 */
static void in_the_way(void) {
    CHECK(!mkdir(at("bookmarks.tmp"), 0700));
    begin();
    profile_mark_add(&app.prof, S("https://through.example/"), S("Through"), -1);
    CHECK(holds("bookmarks", "through.example") && access(at("bookmarks.tmp-1"), F_OK));
    app_free();
    CHECK(!rmdir(at("bookmarks.tmp")));
}

/**
 * A line of the history that was cut in half does not take the next one with it.
 * @return (void)
 */
static void half_a_line(void) {
    CHECK(
        file_write(at("history"), S("v\thttps://a.example/\t1700000000000\t1\nv\thttps://b.exa")));
    begin();
    profile_visit(&app.prof, S("https://c.example/"), S("C"), true);
    app_free();
    begin();
    CHECK(app.prof.hist.n >= 2 && holds("history", "\thttps://c.example/\t"));
    bool found = false;
    for (size_t i = 0; i < app.prof.hist.n; i++)
        found |= !strcmp(app.prof.hist.p[i]->url, "https://c.example/");
    CHECK(found);
    app_free();
}

/**
 * Run all.
 * @return (int)
 */
int main(void) {
    alarm(60);
    log_level = LOG_ERROR;
    snprintf(g_dir, sizeof g_dir, "/tmp/test_saving.XXXXXX");
    CHECK(mkdtemp(g_dir) != NULL);
    if (getuid()) {
        unreadable();
        unwritable();
    }
    in_the_way();
    half_a_line();
    file_remove_all(g_dir);
    TEST_DONE();
}
