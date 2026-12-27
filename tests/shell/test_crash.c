#include "../../src/shell/release.h"
#include "../test.h"
#include "../scratch.h"
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static char g_dir[200];

/**
 * Crash in a function with a name, some calls deep.
 * @param how (int) a signal; 0: write to an address that is not there
 * @return (int)
 */
__attribute__((noinline)) int crash_here(int how) {
    if (how)
        raise(how);
    else
        *(volatile int*)8 = 1;
    return how + 1;
}

/**
 * Run a browser that ends badly, as far as the profile is concerned.
 * @param how (int) a signal; 0: a bad address; -1: it is killed; -2: it ends well
 * @return (int) the signal that ended it
 */
static int run_once(int how) {
    int st    = 0;
    pid_t pid = fork();
    if (!pid) {
        crash_begin(g_dir);
        if (how == -1)
            kill(getpid(), SIGKILL);
        if (how == -2) {
            crash_end();
            _exit(0);
        }
        _exit(crash_here(how));
    }
    CHECK(waitpid(pid, &st, 0) == pid);
    return WIFSIGNALED(st) ? WTERMSIG(st) : 0;
}

/**
 * Tell whether a file is in the profile.
 * @param name (const char*)
 * @return (bool)
 */
static bool there(const char* name) {
    char path[300];
    snprintf(path, sizeof path, "%s/%s", g_dir, name);
    return !access(path, F_OK);
}

/**
 * Write what a signal leaves, for builds with a sanitizer, which has its own handlers.
 * @param text (const char*)
 * @return (void)
 */
static void leave_raw(const char* text) {
    char path[300];
    snprintf(path, sizeof path, "%s/crashes", g_dir);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/crashes/raw", g_dir);
    CHECK(file_write(path, str_c(text)));
}

/**
 * The report of a real crash.
 * @return (void)
 */
static void report(void) {
    CrashReports l;
    Buf b = {0};
#if __has_feature(address_sanitizer)
    leave_raw("signal 11\nmain 1\nnull 1\nbuild 00\nat 1f0 app\nat 20 libsystem_c.dylib\n");
#else
    CHECK(run_once(0) == SIGSEGV && there("running") && there("crashes/raw"));
#endif
    crash_begin(g_dir);
    crash_list(&l);
    CHECK(l.n == 1 && !l.p[0].sent && !there("crashes/raw"));
    CHECK(l.n && crash_read(l.p[0].name, &b));
    Str s = buf_str(&b);
    CHECK(str_find(s, S("used memory through an empty pointer")) > 0);
    CHECK(str_find(s, S("Thread:   main")) > 0);
#ifdef __APPLE__
    CHECK(str_find(s, S("  app + 0x")) > 0);
#endif
    CHECK(str_find(s, S("/")) < 0);
    CHECK(str_find(s, str_c(getenv("USER") ? getenv("USER") : "?user?")) < 0);
#if !__has_feature(address_sanitizer) && defined(__APPLE__)
    CHECK(str_find(s, S("crash_here")) > 0 && str_find(s, S("run_once")) > 0);
#endif
    CHECK(!crash_read("../settings", &b) && !crash_read("../a.txt", &b) && !crash_read("", &b));
    crash_drop("../running");
    CHECK(there("running"));
    release_load();
    crash_send(l.p[0].name);
    CHECK(!crash_note()[0]);
    crash_drop(l.p[0].name);
    vec_free(&l);
    crash_list(&l);
    CHECK(!l.n);
    vec_free(&l);
    buf_free(&b);
    crash_end();
    CHECK(!there("running"));
}

/**
 * Damaged leftovers, and the number of reports.
 * @return (void)
 */
static void leftovers(void) {
    static const char* const raw[] = {
        "", "signal", "signal x\n", "signal 11\nat zz\nat 1 \n",
        "signal 11\nmain 1\nnull 0\nbuild 1\nat 1 "
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
        "\n%s%n"};
    CrashReports l;
    char path[300];
    for (size_t i = 0; i < ARRAY_LEN(raw); i++) {
        leave_raw(raw[i]);
        crash_begin(g_dir);
        CHECK(!there("crashes/raw"));
        crash_end();
    }
    for (int i = 0; i < 20; i++) {
        snprintf(path, sizeof path, "%s/crashes/202601%02d-000000.txt", g_dir, i + 10);
        CHECK(file_write(path, S("a report\n")));
    }
    crash_begin(g_dir);
    crash_list(&l);
    CHECK(l.n == 10 && strcmp(l.p[0].name, l.p[9].name) > 0);
    for (size_t i = 0; i < l.n; i++)
        crash_drop(l.p[i].name);
    vec_free(&l);
    crash_end();
}

/**
 * Two runs that die young make the third one careful; a good run in between does not count.
 * @return (void)
 */
static void in_a_row(void) {
    CHECK(run_once(-1) == SIGKILL);
    crash_begin(g_dir);
    CHECK(!crash_careful() && release_restoring);
    crash_end();
    CHECK(run_once(-1) == SIGKILL && run_once(-1) == SIGKILL);
    CHECK(run_once(-2) == 0);
    crash_begin(g_dir);
    CHECK(!crash_careful());
    crash_end();
    CHECK(run_once(-1) == SIGKILL && run_once(-1) == SIGKILL);
    crash_begin(g_dir);
    CHECK(crash_careful());
    CHECK(crash_pump(now_ms() + 1) < now_ms() + 31e3);
    crash_pump(now_ms() + 31e3);
    char path[300];
    Buf b = {0};
    snprintf(path, sizeof path, "%s/running", g_dir);
    CHECK(file_read(path, &b) && str_eq(buf_str(&b), S("0\n")));
    buf_free(&b);
    crash_end();
    static const char* const marks[] = {"", "-5", "99999999999999999999", "x"};
    for (size_t i = 0; i < ARRAY_LEN(marks); i++) {
        CHECK(file_write(path, str_c(marks[i])));
        crash_begin(g_dir);
        crash_end();
    }
}

/**
 * The tabs after one crash, and after the second.
 * @return (void)
 */
static void tabs(void) {
    bool busy;
    char path[300];
    release_restoring = false;
    snprintf(path, sizeof path, "%s/session", g_dir);
    CHECK(file_write(path, S("w\t0\t0\t800\t600\t1\nt\tabout:history\tOne\nt\tabout:version\tTwo\n"
                             "w\t0\t0\t700\t600\t0\nt\tabout:downloads\tThree\n")));
    snprintf(path, sizeof path, "%s/settings", g_dir);
    CHECK(file_write(path, S("restore\t0\n")));
    leave_raw("signal 11\nmain 1\nnull 0\nbuild 00\nat 1f0 app\n");
    snprintf(path, sizeof path, "%s/running", g_dir);
    CHECK(file_write(path, S("1\n")));
    CHECK(app_init(g_dir, false, &busy));
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 2 && app.wins.p[0]->tabs.n == 2);
    CHECK(app.wins.p[0]->tabs.p[1]->page && !app.wins.p[0]->tabs.p[0]->page);
    CHECK(app_front()->toast.undo == UNDO_CRASH && app_front()->toast.text);
    toast_undo(app_front());
    CHECK_STR(tab_url(win_tab(app_front())), S("about:crashes"));
    for (int i = 0; i < 50; i++)
        app_pump(20);
    CHECK_STR(page_title(win_tab(app_front())->page), S("Crash Reports"));
    app_free();
    release_restoring = false;
    CHECK(file_write(path, S("2\n")));
    CHECK(app_init(g_dir, false, &busy));
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 2 && app.wins.p[0]->tabs.n == 3);
    CHECK_STR(tab_url(win_tab(app.wins.p[0])), S("about:crashes"));
    CHECK_STR(tab_url(win_tab(app.wins.p[1])), S("about:newtab"));
    CHECK(!app.wins.p[0]->tabs.p[0]->page && !app.wins.p[0]->tabs.p[1]->page);
    CHECK(!app.wins.p[1]->tabs.p[0]->page && !app_front()->toast.text);
    app_save_session();
    app_free();
    CHECK(file_write(path, S("3\n")));
    CHECK(app_init(g_dir, false, &busy));
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 2 && app.wins.p[0]->tabs.n == 3);
    app_free();
    release_restoring = false;
    CHECK(app_init(g_dir, false, &busy));
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 1 && app.wins.p[0]->tabs.n == 1);
    app_free();
}

/**
 * Test what is done about crashes.
 * @return (int)
 */
int main(void) {
    alarm(120);
    snprintf(g_dir, sizeof g_dir, "/tmp/test_crash.XXXXXX");
    CHECK(mkdtemp(g_dir) != NULL);
    report();
    leftovers();
    in_a_row();
    tabs();
    CHECK(scratch_free(g_dir));
    TEST_DONE();
}
