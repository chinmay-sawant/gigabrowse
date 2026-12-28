#include "release.h"
#include "os.h"
#include "window_priv.h"
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>

#define EARLY_MS 3e4
#define FRAMES_MAX 48
#define REPORTS_MAX 10
#define PATH_CAP 1024
#define SENT_END ".sent.txt"

#if __has_feature(address_sanitizer)
#define SANITIZED true
#else
#define SANITIZED false
#endif

bool release_restoring;
ReleaseInfo release_info;
CodeImage release_code[CODE_IMAGES_MAX];
_Atomic int release_ncode;

static struct {
    char dir[PATH_CAP];
    char raw[PATH_CAP];
    char build[33];
    pthread_t main;
    int died;
    bool report;
    f64 grown;
    const char* note;
    NetRequest* req;
    int status;
    char sending[40];
    bool over;
} g_crash;

/**
 * Name the library that an address is in.
 * @param at (uintptr_t)
 * @param offset (u64*) from its beginning, which is the same in every run
 * @return (const char*) or NULL
 */
const char* release_image(uintptr_t at, u64* offset) {
    for (int i = 0, n = atomic_load(&release_ncode); i < n; i++)
        if (at >= release_code[i].from && at < release_code[i].to) {
            *offset = at - release_code[i].from;
            return release_code[i].name;
        }
    return NULL;
}

typedef struct RawText {
    char p[4096];
    size_t n;
} RawText;

/**
 * Append a text.
 * @param l (RawText*)
 * @param s (const char*)
 * @return (void)
 */
static void put_text(RawText* l, const char* s) {
    while (*s && l->n < sizeof l->p)
        l->p[l->n++] = *s++;
}

/**
 * Append a number.
 * @param l (RawText*)
 * @param v (u64)
 * @param base (unsigned) 10 or 16
 * @return (void)
 */
static void put_num(RawText* l, u64 v, unsigned base) {
    char t[24];
    int n = 23;
    t[n]  = 0;
    do
        t[--n] = "0123456789abcdef"[v % base];
    while ((v /= base));
    put_text(l, t + n);
}

/**
 * Write down where the program dies, before the system deals with it.
 * @param sig (int)
 * @param null (bool) at the very beginning of memory
 * @param context (void*)
 * @return (void)
 */
static void on_death(int sig, bool null, void* context) {
    static RawText l;
    uintptr_t at[FRAMES_MAX];
    int fd = os_open(g_crash.raw, OS_WRITE | OS_CREATE | OS_EMPTY | OS_NOFOLLOW);
    put_text(&l, "signal ");
    put_num(&l, (u64)sig, 10);
    put_text(&l, pthread_equal(pthread_self(), g_crash.main) ? "\nmain 1" : "\nmain 0");
    put_text(&l, null ? "\nnull 1" : "\nnull 0");
    put_text(&l, "\nbuild ");
    put_text(&l, g_crash.build);
    put_text(&l, "\n");
    bool ok = fd >= 0 && os_write(fd, l.p, l.n);
    l.n     = 0;
    for (int i = 0, n = release_frames(context, at, FRAMES_MAX); i < n; i++) {
        u64 offset       = 0;
        const char* name = release_image(at[i], &offset);
        put_text(&l, "at ");
        put_num(&l, offset, 16);
        put_text(&l, " ");
        put_text(&l, name ? name : "?");
        put_text(&l, "\n");
    }
    if (ok && os_write(fd, l.p, l.n))
        os_close(fd);
}

/**
 * Write the path of a file in the folder of the reports.
 * @param out (char*) PATH_CAP bytes
 * @param name (const char*)
 * @return (void)
 */
static void path_of(char* out, const char* name) {
    snprintf(out, PATH_CAP, "%s/crashes/%s", g_crash.dir, name);
}

/**
 * Tell whether a name is one of a report, as crash_list gives them.
 * @param s (Str)
 * @return (bool)
 */
static bool name_ok(Str s) {
    if (s.n < 5 || s.n >= sizeof((CrashReport*)0)->name || !str_ends(s, S(".txt")))
        return false;
    for (size_t i = 0; i < s.n; i++)
        if (!ch_digit(s.p[i]) && !(s.p[i] >= 'a' && s.p[i] <= 'z') && s.p[i] != '-' &&
            (s.p[i] != '.' || !i))
            return false;
    return true;
}

/**
 * Say in words what a signal means.
 * @param sig (int)
 * @param null (bool) at the very beginning of memory
 * @return (const char*)
 */
static const char* meaning(int sig, bool null) {
    static const char* const words[] = {[OS_END_TRAP] = "reached a place that must not be reached",
                                        [OS_END_MEMORY] = "used memory it must not use",
                                        [OS_END_ABORT]  = "stopped itself, as something was wrong",
                                        [OS_END_MATHS]  = "a calculation that is not possible"};
    const OsEnd kind                 = os_death_kind(sig);
    return kind == OS_END_MEMORY && null ? "used memory through an empty pointer" : words[kind];
}

/**
 * Append a line of a report that says where the program was.
 * @param out (Buf*)
 * @param line (Str) "at OFFSET IMAGE"
 * @param same (bool) this program is the one that crashed
 * @return (void)
 */
static void put_place(Buf* out, Str line, bool same) {
    char image[40]            = "";
    unsigned long long offset = 0;
    char* z                   = str_dupz(line);
    if (sscanf(z, "at %llx %39[^\n]", &offset, image) == 2) {
        const char* f = same && !strcmp(image, "app") ? release_symbol(offset) : NULL;
        buf_printf(out, "  %s + 0x%llx%s%s\n", image, offset, f ? "  " : "", f ? f : "");
    }
    free(z);
}

/**
 * Make a report that people can read of what the signal left.
 * @param raw (Str)
 * @param day (time_t)
 * @param out (Buf*)
 * @return (void)
 */
static void write_report(Str raw, time_t day, Buf* out) {
    char system[64], date[32] = "", build[33] = "";
    int sig = 0, main = 0, null = 0;
    char* z = str_dupz(raw);
    struct tm tm;
    sscanf(z, "signal %d main %d null %d build %32s", &sig, &main, &null, build);
    free(z);
    os_local_time(day, &tm);
    strftime(date, sizeof date, "%Y-%m-%d", &tm);
    release_system(system, sizeof system);
    buf_printf(out, "%s %s stopped unexpectedly\n\nDay:      %s\nSystem:   %s\nBuild:    %s\n",
               APP_NAME, release_info.version, date, system, build);
    buf_printf(out, "Reason:   %s (signal %d)\nThread:   %s\n\nWhere it was in the program:\n",
               meaning(sig, null), sig, main ? "main" : "another one");
    for (size_t at = 0; at < raw.n;) {
        Str rest      = str_sub(raw, at, raw.n);
        ptrdiff_t end = str_find_ch(rest, '\n');
        if (end < 0)
            break;
        put_place(out, str_sub(rest, 0, (size_t)end), !strcmp(build, g_crash.build));
        at += (size_t)end + 1;
    }
}

/**
 * Order reports by name, which begins with the time, newest first.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int newest(const void* a, const void* b) {
    return strcmp(((const CrashReport*)b)->name, ((const CrashReport*)a)->name);
}

/**
 * List the reports, newest first; the caller frees the list.
 * @param out (CrashReports*)
 * @return (void)
 */
void crash_list(CrashReports* out) {
    char path[PATH_CAP];
    *out = (CrashReports){0};
    if (!g_crash.dir[0])
        return;
    path_of(path, "");
    OsDir* d = os_dir_open(path);
    for (const char* name; (name = os_dir_next(d));) {
        CrashReport r;
        if (!name_ok(str_c(name)))
            continue;
        snprintf(r.name, sizeof r.name, "%s", name);
        r.sent = str_ends(str_c(r.name), S(SENT_END));
        vec_push(out, r);
    }
    os_dir_close(d);
    if (out->n)
        qsort(out->p, out->n, sizeof *out->p, newest);
}

/**
 * Turn what the last run left into a report, and keep only the latest ones.
 * @return (bool) there was something
 */
static bool collect(void) {
    char path[PATH_CAP], name[40] = "";
    OsStat st;
    struct tm tm;
    Buf raw = {0}, text = {0};
    int fd  = os_open(g_crash.raw, OS_READ | OS_NOFOLLOW);
    bool ok = fd >= 0 && os_stat_fd(fd, &st) && st.file && st.size < 65536 &&
              file_read(g_crash.raw, &raw) && str_starts(buf_str(&raw), S("signal "));
    if (fd >= 0)
        os_close(fd);
    if (ok) {
        time_t day = (time_t)(st.mtime / 1000);
        os_local_time(day, &tm);
        strftime(name, sizeof name, "%Y%m%d-%H%M%S.txt", &tm);
        path_of(path, name);
        write_report(buf_str(&raw), day, &text);
        fd = os_open(path, OS_WRITE | OS_CREATE | OS_EMPTY);
        ok = fd >= 0 && os_write(fd, text.p, text.n);
        ok = fd >= 0 && os_close(fd) && ok;
    }
    os_remove(g_crash.raw);
    buf_free(&raw);
    buf_free(&text);
    CrashReports l;
    crash_list(&l);
    for (size_t i = REPORTS_MAX; i < l.n; i++)
        crash_drop(l.p[i].name);
    vec_free(&l);
    return ok;
}

/**
 * Read a report as it is on the disk, which is also what would be sent.
 * @param name (const char*)
 * @param out (Buf*)
 * @return (bool)
 */
bool crash_read(const char* name, Buf* out) {
    char path[PATH_CAP];
    if (!g_crash.dir[0] || !name_ok(str_c(name)))
        return false;
    path_of(path, name);
    return file_read(path, out);
}

/**
 * Delete a report.
 * @param name (const char*)
 * @return (void)
 */
void crash_drop(const char* name) {
    char path[PATH_CAP];
    if (!g_crash.dir[0] || !name_ok(str_c(name)))
        return;
    path_of(path, name);
    os_remove(path);
}

/**
 * Sending: keep the status.
 * @param ud (void*)
 * @param r (const NetResponse*)
 * @return (void)
 */
static void on_headers(void* ud, const NetResponse* r) { g_crash.status = r->raw_status; }

/**
 * Sending: an answer has nothing to say to us.
 * @param ud (void*)
 * @param s (Str)
 * @return (void)
 */
static void on_data(void* ud, Str s) {}

/**
 * Sending: note the end for crash_pump.
 * @param ud (void*)
 * @param err (const char*)
 * @return (void)
 */
static void on_done(void* ud, const char* err) {
    g_crash.req  = NULL;
    g_crash.over = true;
    if (err)
        g_crash.status = -1;
    plat_wake();
}

/**
 * Send one report to the makers of this build, word for word as about:crashes shows it.
 * @param name (const char*)
 * @return (void)
 */
void crash_send(const char* name) {
    Buf text  = {0};
    Headers h = {0};
    if (!release_info.crash_url[0] || g_crash.sending[0] || !crash_read(name, &text) ||
        str_ends(str_c(name), S(SENT_END))) {
        buf_free(&text);
        return;
    }
    snprintf(g_crash.sending, sizeof g_crash.sending, "%s", name);
    g_crash.note   = "Sending the report";
    g_crash.status = 0;
    g_crash.over   = false;
    headers_add(&h, S("Content-Type"), S("text/plain;charset=UTF-8"));
    NetFetch q      = {.method          = S("POST"),
                       .url             = str_c(release_info.crash_url),
                       .headers         = &h,
                       .body            = buf_str(&text),
                       .mode            = MODE_NO_CORS,
                       .cred            = CRED_OMIT,
                       .cache           = CACHE_NO_STORE,
                       .referrer_policy = S("no-referrer"),
                       .dest            = S("empty")};
    NetCallbacks cb = {.headers = on_headers, .data = on_data, .done = on_done};
    NetRequest* r   = net_fetch(browser_net(app.b), &q, &cb);
    if (!g_crash.over)
        g_crash.req = r;
    headers_free(&h);
    buf_free(&text);
}

/**
 * Note that a report has arrived, or not, and show it.
 * @return (void)
 */
static void sent(void) {
    char from[PATH_CAP], to[PATH_CAP], name[48];
    bool ok = g_crash.status >= 200 && g_crash.status < 300;
    snprintf(name, sizeof name, "%.*s" SENT_END, (int)strlen(g_crash.sending) - 4, g_crash.sending);
    path_of(from, g_crash.sending);
    path_of(to, name);
    if (ok)
        os_rename(from, to);
    g_crash.note       = ok ? "The report was sent. Thank you." : "The report could not be sent.";
    g_crash.over       = false;
    g_crash.sending[0] = 0;
    EACH_TAB(t) {
        if (t->page && str_starts(str_c(t->url), S("about:crashes")))
            PG(page_reload(t->page, false));
    }
}

/**
 * Tell how sending a report went.
 * @return (const char*) empty when none was sent in this run
 */
const char* crash_note(void) { return g_crash.note ? g_crash.note : ""; }

/**
 * Write the file that exists while the browser runs.
 * @param died (int) runs in a row that have died young, should this one end now
 * @return (void)
 */
static void mark(int died) {
    char path[PATH_CAP], text[16];
    snprintf(path, sizeof path, "%s/running", g_crash.dir);
    snprintf(text, sizeof text, "%d\n", died);
    file_write(path, str_c(text));
}

/**
 * Begin a run: find out how the last one ended, and have a crash of this one written down.
 * @param dir (const char*) the profile, which is locked by now; NULL: nothing is kept
 * @return (void)
 */
void crash_begin(const char* dir) {
    char path[PATH_CAP];
    Buf b          = {0};
    g_crash.died   = 0;
    g_crash.report = false;
    g_crash.dir[0] = 0;
    if (!dir || strlen(dir) > PATH_CAP - 100)
        return;
    snprintf(g_crash.dir, sizeof g_crash.dir, "%s", dir);
    snprintf(path, sizeof path, "%s/running", dir);
    if (file_read(path, &b)) {
        buf_putc(&b, 0);
        g_crash.died      = CLAMP(atoi(b.p), 0, 1000);
        release_restoring = true;
    }
    buf_free(&b);
    path_of(path, "");
    os_make_dir(path);
    path_of(g_crash.raw, "raw");
    release_build(g_crash.build);
    g_crash.report = collect();
    g_crash.main   = pthread_self();
    g_crash.grown  = now_ms() + EARLY_MS;
    mark(g_crash.died + 1);
    if (SANITIZED)
        return;
    release_images();
    os_death_watch(on_death);
}

/**
 * Tell whether the last two runs died young.
 * @return (bool)
 */
bool crash_careful(void) { return g_crash.died >= 2; }

/**
 * Do not hold it against this version that a newer one has died; its reports are kept.
 * @return (void)
 */
void crash_forgive(void) {
    if (!g_crash.dir[0])
        return;
    g_crash.died   = 0;
    g_crash.report = false;
    mark(1);
}

/**
 * Tell the user of a crash, once the windows are there again.
 * @return (void)
 */
void crash_tabs_are_back(void) {
    if (g_crash.report && !crash_careful() && app_front())
        win_toast(app_front(), "The browser stopped unexpectedly. Your tabs are back", UNDO_CRASH);
}

/**
 * Do what is due.
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 crash_pump(f64 now) {
    if (app.prof.incognito)
        return INFINITY;
    if (g_crash.over)
        sent();
    if (!g_crash.dir[0] || !g_crash.grown)
        return now + 1e9;
    if (now < g_crash.grown)
        return g_crash.grown;
    g_crash.grown = 0;
    mark(0);
    return now + 1e9;
}

/**
 * End a run as it should end.
 * @return (void)
 */
void crash_end(void) {
    char path[PATH_CAP];
    if (g_crash.req)
        net_cancel(g_crash.req);
    g_crash.req        = NULL;
    g_crash.over       = false;
    g_crash.sending[0] = 0;
    g_crash.note       = NULL;
    if (!g_crash.dir[0])
        return;
    snprintf(path, sizeof path, "%s/running", g_crash.dir);
    os_remove(path);
    g_crash.dir[0] = 0;
    os_death_watch(NULL);
}
