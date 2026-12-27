#include "../../src/shell/access.h"
#include "../../src/shell/ranges.h"
#include "../net/apart.h"
#include "../scratch.h"
#include "../test.h"
#include "file_server.h"
#include "net.h"
#include <errno.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>

#ifdef __APPLE__
#define IS_MAC 1
#else
#define IS_MAC 0
#endif

enum { FAST = 6 << 20 };

static const char* g_prof;
static int g_jar;

/**
 * Let the browser work until a download is no longer active, or has a number of bytes.
 * @param d (const Download*)
 * @param bytes (i64)
 * @return (void)
 */
static void run(const Download* d, i64 bytes) {
    for (f64 end = now_ms() + 90000; now_ms() < end && d->state == DL_ACTIVE && d->got < bytes;) {
        app_pump(1);
        os_sleep(1);
    }
}

/**
 * Let the browser work until a download has so many connections at once.
 * @param d (const Download*)
 * @param n (int)
 * @return (void)
 */
static void run_wide(const Download* d, int n) {
    for (f64 end = now_ms() + 20000; now_ms() < end && ranges_busy(d) < n;) {
        app_pump(1);
        os_sleep(1);
    }
    CHECK(ranges_busy(d) == n);
}

/**
 * Begin a download of the file.
 * @param mode (PartsMode)
 * @param rate (int)
 * @param path (const char*)
 * @return (Download*)
 */
static Download* begin(PartsMode mode, int rate, const char* path) {
    char url[100];
    for (int i = 0; i < 2000 && atomic_load(&g_files.open); i++) {
        app_pump(1);
        os_sleep(1);
        if (i == 500)
            net_forget_site(browser_net(app.b), S("127.0.0.1"));
    }
    atomic_store(&g_files.mode, mode);
    atomic_store(&g_files.rate, rate);
    atomic_store(&g_files.asked, 0);
    atomic_store(&g_files.ranges, 0);
    atomic_store(&g_files.most_open, 0);
    atomic_store(&g_files.hung, 0);
    atomic_store(&g_files.sent, 0);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/%s", g_files.port, path);
    Url u;
    if (g_files.cookie && url_parse(str_c(url), NULL, &u)) {
        cookies_set(browser_net(jar_browser(g_jar)), &u, str_c(g_files.cookie), true);
        url_free(&u);
    }
    app_download_from(g_jar, str_c(url), S(""), NULL, S(""), S(""));
    return vec_last(&app.prof.dls);
}

/**
 * Tell which version of the file is at a path.
 * @param path (const char*)
 * @return (int) -1: neither
 */
static int version_of(const char* path) {
    Buf b     = {0};
    int which = -1;
    if (file_read(path, &b) && b.n == FILE_SIZE)
        for (int i = 0; i < 2; i++)
            if (!memcmp(b.p, g_files.body[i], FILE_SIZE))
                which = i;
    buf_free(&b);
    return which;
}

/**
 * Check that a download ends well.
 * @param d (Download*)
 * @param version (int) the file that it must be
 * @return (void)
 */
static void ends(Download* d, int version) {
    run(d, INT64_MAX);
    CHECK(d->state == DL_DONE && d->got == FILE_SIZE && !d->ranges);
    if (d->state != DL_DONE) {
        fprintf(stderr, "state %d, got %lld, err %s\n", d->state, (long long)d->got, d->err);
        return;
    }
    CHECK(!os_exists(d->part) && version_of(d->path) == version);
    os_remove(d->path);
}

/**
 * Check that a big file comes over several connections, and one that is there soon over one.
 * @return (void)
 */
static void several(void) {
    Download* d = begin(PARTS_GOOD, FAST / 2, "file.bin");
    run_wide(d, 4);
    DlBar bars[DL_BARS];
    CHECK(ranges_bars(d, bars) >= 2 && bars[0].from == 0);
    for (int i = 0; i + 1 < ranges_bars(d, bars); i++)
        CHECK(bars[i].from < bars[i].to && bars[i].to <= bars[i + 1].from);
    OsStat st;
    CHECK(os_stat(d->part, &st) && st.size > FILE_SIZE);
    CHECK(d->rate > 0 && !os_exists(d->path));
    ends(d, 0);
    CHECK(atomic_load(&g_files.most_open) == 4);
    CHECK(atomic_load(&g_files.asked) == atomic_load(&g_files.ranges) + 1);
    CHECK(atomic_load(&g_files.sent) < FILE_SIZE + FILE_SIZE / 3);
    ends(begin(PARTS_GOOD, 0, "file.bin"), 0);
    CHECK(atomic_load(&g_files.asked) == 1);
    atomic_store(&g_files.no_ranges, true);
    ends(begin(PARTS_GOOD, FAST, "file.bin"), 0);
    CHECK(atomic_load(&g_files.asked) == 1);
    atomic_store(&g_files.no_ranges, false);
    atomic_store(&g_files.by_date, true);
    ends(begin(PARTS_GOOD, FAST, "file.bin"), 0);
    CHECK(atomic_load(&g_files.ranges) >= 3);
    atomic_store(&g_files.by_date, false);
    d = begin(PARTS_GOOD, FAST, "moved.bin");
    ends(d, 0);
    CHECK(atomic_load(&g_files.ranges) >= 3);
}

/**
 * Check that the parts are asked for with the cookies of the sign-in, and two files of one server
 * have no more connections than one.
 * @return (void)
 */
static void with_cookies(void) {
    g_files.cookie = "who=me";
    atomic_store(&g_files.bare, 0);
    Download* a = begin(PARTS_GOOD, FAST / 4, "file.bin");
    app_download_from(g_jar, str_c(a->url), S(""), NULL, S(""), S(""));
    Download* b = vec_last(&app.prof.dls);
    for (int most = 0, i = 0; i < 3000; i++) {
        app_pump(1);
        os_sleep(1);
        int n = ranges_busy(a) + ranges_busy(b);
        CHECK(n <= 4);
        most = MAX(most, n);
        if (i == 2999)
            CHECK(most == 4);
    }
    atomic_store(&g_files.rate, 0);
    run(a, INT64_MAX);
    ends(b, 0);
    CHECK(a->state == DL_DONE && version_of(a->path) == 0);
    os_remove(a->path);
    CHECK(!atomic_load(&g_files.bare));
    g_jar          = 5;
    g_files.cookie = "who=else";
    ends(begin(PARTS_GOOD, FAST, "file.bin"), 0);
    CHECK(atomic_load(&g_files.ranges) >= 2 && !atomic_load(&g_files.bare));
    g_jar          = 0;
    g_files.cookie = NULL;
}

/**
 * Check what is read out of Content-Range, whatever it holds.
 * @return (void)
 */
static void content_ranges(void) {
    static const struct {
        const char* text;
        i64 from, to, total;
        bool ok;
    } is[] = {{"bytes 5-9/10", 5, 9, 10, true}, {"bytes */10", -1, -1, 10, true},
              {"bytes 5-9/*", 5, 9, -1, true},  {"bytes 5-9", 0, 0, 0, false},
              {"bytes 5/10", 0, 0, 0, false},   {"items 5-9/10", 0, 0, 0, false},
              {"bytes ", 0, 0, 0, false},       {"", 0, 0, 0, false}};

    i64 from, to, total;
    for (size_t i = 0; i < ARRAY_LEN(is); i++) {
        Headers h = {0};
        headers_add(&h, S("Content-Range"), str_c(is[i].text));
        bool ok = resume_range(&h, &from, &to, &total);
        CHECK(ok == is[i].ok);
        if (ok && is[i].ok)
            CHECK(from == is[i].from && to == is[i].to && total == is[i].total);
        headers_free(&h);
    }
    static const char* const bits[] = {"bytes ", "-", "/", "*", " ", "9", "99999999999999999999",
                                       "0",      "x", ","};
    u32 r                           = 1;
    for (int i = 0; i < 100000; i++) {
        Buf b     = {0};
        Headers h = {0};
        for (int k = 0; k < 7; k++) {
            r = r * 1664525 + 1013904223;
            buf_puts(&b, str_c(bits[(r >> 16) % (k ? ARRAY_LEN(bits) : 2)]));
        }
        headers_add(&h, S("Content-Range"), buf_str(&b));
        if (resume_range(&h, &from, &to, &total) && (from < -1 || to < -1 || total < -1))
            CHECK(!"a number below -1");
        headers_free(&h);
        buf_free(&b);
    }
}

/**
 * Check what servers do to parts: the file is right all the same.
 * @return (void)
 */
static void bad_servers(void) {
    static const struct {
        PartsMode mode;
        int asked;
    } is[] = {{PARTS_IGNORED, 2},  {PARTS_CHANGED, 2}, {PARTS_OTHER, 2},
              {PARTS_NAMELESS, 2}, {PARTS_SHIFTED, 2}, {PARTS_OTHER_TOTAL, 2},
              {PARTS_NO_RANGE, 2}, {PARTS_PACKED, 2},  {PARTS_BACKWARDS, 2},
              {PARTS_BUSY, 2},     {PARTS_MOVED, 2},   {PARTS_CLOSED, 12},
              {PARTS_CAPPED, 20}};

    for (size_t i = 0; i < ARRAY_LEN(is); i++) {
        ends(begin(is[i].mode, FAST, "file.bin"), 0);
        int asked = atomic_load(&g_files.asked);
        if (asked < 2 || asked > is[i].asked)
            fprintf(stderr, "mode %d: asked %d times\n", is[i].mode, asked);
        CHECK(asked >= 2 && asked <= is[i].asked);
    }
}

/**
 * Check that a server which begins to do such things in the middle does not spoil the file either.
 * @return (void)
 */
static void turns_bad(void) {
    for (int mode = 1; mode < PARTS__N; mode++) {
        if (mode == PARTS_HANG || mode == PARTS_CAPPED)
            continue;
        Download* d = begin(PARTS_GOOD, FAST / 2, "file.bin");
        run(d, FILE_SIZE / 3);
        atomic_store(&g_files.mode, mode);
        atomic_store(&g_files.version, mode == PARTS_CHANGED);
        run(d, INT64_MAX);
        if (d->state == DL_STOPPED) {
            CHECK(!os_exists(d->path) && os_exists(d->part) && d->err);
            atomic_store(&g_files.mode, PARTS_GOOD);
            app_download_keep(d);
        }
        run(d, INT64_MAX);
        int got = version_of(d->path);
        if (d->state != DL_DONE || got < 0)
            fprintf(stderr, "mode %d: state %d, version %d\n", mode, d->state, got);
        CHECK(d->state == DL_DONE && got >= 0);
        os_remove(d->path);
        atomic_store(&g_files.version, 0);
    }
}

/**
 * Check that a part which hangs is asked for again, on another connection.
 * @return (void)
 */
static void hangs(void) {
    f64 begun = now_ms();
    ends(begin(PARTS_HANG, FAST / 2, "file.bin"), 0);
    CHECK(now_ms() - begun < 40000);
}

/**
 * Check that a server which does a different thing with every request spoils nothing.
 * @return (void)
 */
static void hostile(void) {
    for (int i = 0; i < 12; i++) {
        Download* d = begin(PARTS_ANY, FAST, "file.bin");
        for (int k = 0; k < 6; k++) {
            run(d, INT64_MAX);
            if (d->state != DL_STOPPED)
                break;
            CHECK(!os_exists(d->path));
            app_download_keep(d);
        }
        atomic_store(&g_files.mode, PARTS_GOOD);
        if (d->state == DL_STOPPED)
            app_download_keep(d);
        run(d, INT64_MAX);
        if (d->state == DL_FAILED) {
            CHECK(!os_exists(d->path) && !d->part);
            continue;
        }
        int is = version_of(d->path);
        if (d->state != DL_DONE || is < 0)
            fprintf(stderr, "state %d, version %d, %lld bytes, %s\n", d->state, is,
                    (long long)d->got, d->err ? d->err : "no error");
        CHECK(d->state == DL_DONE && is >= 0);
        os_remove(d->path);
    }
}

/**
 * Check that a paused file goes on where all of its parts stopped.
 * @return (void)
 */
static void paused(void) {
    OsStat st;
    Buf b       = {0};
    Download* d = begin(PARTS_GOOD, FAST / 2, "file.bin");
    CHECK(!dl_can_pause(d));
    run(d, FILE_SIZE / 2);
    CHECK(ranges_busy(d) > 1 && dl_can_pause(d));
    Win* w        = app_front();
    const HitId h = {H_DL_PAUSE, (int)app.prof.dls.n - 1};
    w->dl_open    = true;
    chrome_layout(w);
    Rect r = dl_rect(w, h);
    CHECK(chrome_hit(w, r.x + 5, r.y + 5).kind == H_DL_PAUSE);
    ax_name(w, h, &b);
    CHECK_STR(buf_str(&b), S("Pause file.bin"));
    b.n = 0;
    access_enter(w, h);
    access_type(w, S(" "));
    CHECK(access_at(w).kind == H_DL_ROW && rect_empty(dl_rect(w, h)));
    CHECK(d->state == DL_STOPPED && d->paused && !d->ranges && !d->req && !dl_waiting());
    held_hint(d, &b);
    CHECK_STR(buf_str(&b), S("Paused."));
    buf_free(&b);
    CHECK(os_stat(d->part, &st) && st.size == FILE_SIZE + 2 * MAP_SLOT);
    i64 got = d->got;
    CHECK(ranges_got(d->part, d->total, str_c(d->tag)) == got);
    CHECK(!ranges_got(d->part, d->total, S("\"v1\"")) && !ranges_got(d->part, 5, str_c(d->tag)));
    atomic_store(&g_files.sent, 0);
    app_download_keep(d);
    CHECK(d->state == DL_ACTIVE && !d->paused && d->got == got);
    ends(d, 0);
    CHECK(atomic_load(&g_files.sent) < FILE_SIZE);

    d = begin(PARTS_GOOD, FAST / 2, "file.bin");
    run(d, FILE_SIZE / 2);
    app_download_pause(d);
    atomic_store(&g_files.version, 1);
    app_download_keep(d);
    ends(d, 1);
    atomic_store(&g_files.version, 0);

    d = begin(PARTS_GOOD, FAST / 2, "file.bin");
    run(d, FILE_SIZE / 2);
    app_download_cancel(d);
    CHECK(d->state == DL_CANCELED && !d->part && !d->ranges);
}

/**
 * Check that a file over one connection is not whole either when the server says that it sends the
 * rest and sends less.
 * @return (void)
 */
static void short_rest(void) {
    Download* d = begin(PARTS_GOOD, FAST, "file.bin");
    d->single   = true;
    run(d, FILE_SIZE / 2);
    app_download_pause(d);
    i64 got = d->got;
    atomic_store(&g_files.mode, PARTS_DRIBBLE);
    app_download_keep(d);
    CHECK(d->state == DL_ACTIVE);
    run(d, INT64_MAX);
    CHECK(d->state == DL_STOPPED && d->got == got + 1 && !os_exists(d->path));
    atomic_store(&g_files.mode, PARTS_NAMELESS);
    app_download_keep(d);
    ends(d, 0);

    d         = begin(PARTS_GOOD, FAST, "file.bin");
    d->single = true;
    run(d, FILE_SIZE / 2);
    app_download_pause(d);
    atomic_store(&g_files.mode, PARTS_CAPPED);
    app_download_keep(d);
    d->single = true;
    ends(d, 0);
}

/**
 * Check that a network that goes away stops a file, and does so for good when it stays away.
 * @return (void)
 */
static void lost(void) {
    Download* d = begin(PARTS_GOOD, FAST / 2, "file.bin");
    run(d, FILE_SIZE / 2);
    atomic_store(&g_files.gone, true);
    run(d, INT64_MAX);
    CHECK(d->state == DL_STOPPED && d->err && !d->paused && dl_waiting());
    atomic_store(&g_files.gone, false);
    app_download_keep(d);
    ends(d, 0);
    d = begin(PARTS_GOOD, FAST / 2, "file.bin");
    run(d, FILE_SIZE / 2);
    atomic_store(&g_files.gone, true);
    for (f64 end = now_ms() + 700; now_ms() < end; os_sleep(1))
        app_pump(1);
    CHECK(d->state == DL_ACTIVE && !ranges_busy(d));
    atomic_store(&g_files.gone, false);
    ends(d, 0);
}

/**
 * Check that a full disk stops a file without a loss of what is there.
 * @return (void)
 */
static void full_disk(void) {
    struct rlimit was, tight;
    Download* d = begin(PARTS_GOOD, FAST / 2, "file.bin");
    run(d, FILE_SIZE / 2);
    getrlimit(RLIMIT_FSIZE, &was);
    tight          = was;
    tight.rlim_cur = 1 << 20;
    setrlimit(RLIMIT_FSIZE, &tight);
    run(d, INT64_MAX);
    setrlimit(RLIMIT_FSIZE, &was);
    CHECK(d->state == DL_STOPPED && d->err && !os_exists(d->path));
    if (d->err)
        CHECK_STR(str_c(d->err), str_c(strerror(EFBIG)));
    app_download_keep(d);
    ends(d, 0);
}

/**
 * Open the profile and a window.
 * @return (void)
 */
static void open_browser(void) {
    bool is_busy;
    CHECK(app_init(g_prof, false, &is_busy));
    app_open_initial((const Str[]){S("about:blank")}, 1);
}

/**
 * Check that the parts outlast the end of the browser and a crash, also one that spoils what was
 * written about them.
 * @return (void)
 */
static void next_start(void) {
    char list[700], part[1000];
    Buf was = {0}, half = {0};
    snprintf(list, sizeof list, "%s/downloads", g_prof);
    Download* d = begin(PARTS_GOOD, FAST / 8, "file.bin");
    run(d, FILE_SIZE / 2);
    snprintf(part, sizeof part, "%s", d->part);
    CHECK(ranges_busy(d) > 1 && file_read(list, &was) && file_read(part, &half));
    i64 at_crash = ranges_got(part, FILE_SIZE, S("\"v0\"")), got = d->got;
    CHECK(at_crash > FILE_SIZE / 8 && at_crash <= got);
    app_free();
    open_browser();
    d = vec_last(&app.prof.dls);
    CHECK(d->state == DL_STOPPED && d->got >= got && d->got < FILE_SIZE && app_front()->dl_open);
    atomic_store(&g_files.rate, 0);
    app_download_keep(d);
    ends(d, 0);
    for (int i = 0; i < 3; i++) {
        app_free();
        CHECK(file_write(list, buf_str(&was)) && file_write(part, buf_str(&half)));
        for (int k = 0; k < 2 && i; k++) {
            int fd = os_open(part, OS_WRITE);
            if (k < i)
                CHECK(os_write_at(fd, "?", 1, FILE_SIZE + (u64)k * MAP_SLOT + 30));
            os_close(fd);
        }
        open_browser();
        d = vec_last(&app.prof.dls);
        CHECK(d->state == DL_STOPPED && (i == 2 ? !d->got : d->got > 0 && d->got <= at_crash));
        app_download_keep(d);
        ends(d, 0);
    }
    buf_free(&was);
    buf_free(&half);
}

/**
 * Check that a private window leaves nothing of an unfinished file, wherever it was.
 * @param downloads (const char*)
 * @return (void)
 */
static void in_private(const char* downloads) {
    private_window(S("about:blank"));
    app_enter(app_private());
    Download* d = begin(PARTS_GOOD, FAST / 2, "file.bin");
    run(d, FILE_SIZE / 2);
    CHECK(ranges_busy(d) > 1 && !str_starts(str_c(d->part), str_c(downloads)));
    char* part = str_dupz(str_c(d->part));
    while (app_private() && app.wins.n)
        win_free(vec_last(&app.wins));
    for (int i = 0; i < 200 && app_private(); i++) {
        apps_pump(1);
        os_sleep(1);
    }
    app_enter(app_home());
    CHECK(!app_private() && !os_exists(part));
    free(part);
    OsDir* dir = os_dir_open(downloads);
    for (const char* n; (n = os_dir_next(dir));)
        CHECK(!strstr(n, ".download"));
    os_dir_close(dir);
}

/**
 * Tell how long the file takes with one connection and with several.
 * @param name (const char*)
 * @param rate (int) of each connection
 * @param shared (int) of all together
 * @return (void)
 */
static void measure(const char* name, int rate, int shared) {
    f64 took[2][5];
    atomic_store(&g_files.shared, shared);
    for (int i = 0; i < 5; i++)
        for (int many = 0; many < 2; many++) {
            Download* d = begin(PARTS_GOOD, rate, "file.bin");
            d->single   = !many;
            f64 begun   = now_ms();
            run(d, INT64_MAX);
            f64 t = now_ms() - begun;
            CHECK(d->state == DL_DONE && version_of(d->path) == 0);
            os_remove(d->path);
            int k = i;
            for (; k > 0 && took[many][k - 1] > t; k--)
                took[many][k] = took[many][k - 1];
            took[many][k] = t;
        }
    atomic_store(&g_files.shared, 0);
    printf("%-34s one: %6.0f ms (%.0f to %.0f)   several: %6.0f ms (%.0f to %.0f)\n", name,
           took[0][2], took[0][0], took[0][4], took[1][2], took[1][0], took[1][4]);
}

enum { PARTS = 5 + IS_MAC, MEASURE = 90, SERVE };

/**
 * Run some of the tests, with a server and a profile of their own.
 * @param part (int)
 * @return (int)
 */
static int run_part(int part) {
    ScratchPath dir;
    char home[700], prof[700], p[800];
    if (!scratch_new(dir, "cbrg"))
        return 1;
    snprintf(home, sizeof home, "%s/home", dir);
    snprintf(prof, sizeof prof, "%s/profile", dir);
    snprintf(p, sizeof p, "%s/Downloads", home);
    os_make_dir(home);
    os_make_dir(p);
    setenv("HOME", home, 1);
    g_prof = prof;
    apart_begin();
    CHECK(files_start());
    open_browser();
    if (part == SERVE) {
        printf("http://127.0.0.1:%d/file.bin, 700 KB/s on each connection\n", g_files.port);
        fflush(stdout);
        atomic_store(&g_files.rate, 700 << 10);
        for (int c; (c = getchar()) != EOF;)
            ;
    } else if (part == MEASURE) {
        measure("2 MB/s for each connection", 2 << 20, 0);
        measure("6 MB/s for each connection", 6 << 20, 0);
        measure("6 MB/s for all together", 0, 6 << 20);
        measure("no limit", 0, 0);
    } else if (part == 0) {
        several();
        with_cookies();
        in_private(p);
        hangs();
    } else if (part == 1) {
        content_ranges();
        bad_servers();
    } else if (part == 2) {
        turns_bad();
    } else if (part == 3) {
        hostile();
    } else if (part == 5) {
        several();
        paused();
        lost();
        with_cookies();
    } else {
        paused();
        short_rest();
        lost();
        full_disk();
        next_start();
    }
    app_free();
    atomic_store(&g_files.stop, true);
    CHECK(scratch_free(dir));
    printf("part %d: ", part);
    TEST_DONE();
}

/**
 * Run the tests, which mostly wait for a slow server, beside each other.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGXFSZ, SIG_IGN);
    if (argc > 1)
        return run_part(!strcmp(argv[1], "measure") ? MEASURE
                        : !strcmp(argv[1], "serve") ? SERVE
                                                    : atoi(argv[1]));
    for (int i = 0; i < PARTS; i++) {
        pid_t child = fork();
        if (!child) {
            char n[8];
            snprintf(n, sizeof n, "%d", i);
            if (i == 5)
                setenv("NET_APART", "1", 1);
            execv(argv[0], (char*[]){argv[0], n, NULL});
            _exit(1);
        }
        CHECK(child > 0);
    }
    for (int i = 0, how; i < PARTS; i++)
        CHECK(wait(&how) > 0 && WIFEXITED(how) && !WEXITSTATUS(how));
    TEST_DONE();
}
